#include "hstream/src/libs/shifts/EffectiveShifts.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace hm::shifts {
namespace {
// A shift while the statements are applied.
struct Working {
  int64_t start = 0, end = 0;
  bool dropped = false;
  // The list's shift it still is, by its place among the player's shifts in the list; -1 once a statement
  // changed its span, and for a shift a statement made.
  int origin = -1;
};

struct WorkingPlayer {
  const Player* listed = nullptr; // null for a player only statements name
  std::string side, number;
  std::vector<Working> shifts;
  std::vector<Span> said_on, off_time;
};

int64_t Overlap(const Working& shift, int64_t start, int64_t end) {
  return std::max<int64_t>(0, std::min(shift.end, end) - std::max(shift.start, start));
}

// Whether so much of a length is at least the share of it.
bool Covers(int64_t covered, int64_t length, double share) {
  return static_cast<double>(covered) >= share * static_cast<double>(length);
}

// The shifts as they are compared before and after a statement: by span, the dropped apart from the rest.
std::vector<std::tuple<int64_t, int64_t, bool>> Shape(const std::vector<Working>& shifts) {
  std::vector<std::tuple<int64_t, int64_t, bool>> shape;
  for (const Working& shift : shifts)
    shape.emplace_back(shift.start, shift.end, shift.dropped);
  std::sort(shape.begin(), shape.end());
  return shape;
}

void ApplyOn(const Statement& statement, const CorrectionSettings& settings, WorkingPlayer* player) {
  const int64_t start = statement.start_ms, end = statement.end_ms;
  Working made{start, end, false, -1};
  std::vector<Working> rest;
  size_t joined = 0;
  Working last;
  for (const Working& shift : player->shifts) {
    const int64_t length = shift.end - shift.start, covered = Overlap(shift, start, end);
    // A shift that stands is joined where the span touches it; a dropped one is taken back where the span
    // speaks for enough of it.
    const bool take = shift.dropped ? covered > 0 && Covers(covered, length, settings.drop_share)
                                    : shift.start <= end && start <= shift.end;
    if (!take) {
      rest.push_back(shift);
      continue;
    }
    made.start = std::min(made.start, shift.start);
    made.end = std::max(made.end, shift.end);
    // A dropped shift is taken back whole: all of it leaves the off-time, also what the span does not reach.
    if (shift.dropped)
      RemoveSpan(&player->off_time, shift.start, shift.end);
    last = shift;
    ++joined;
  }
  // A span inside one shift leaves that shift what it was: the list's own, where it was that before.
  if (joined == 1 && last.start == made.start && last.end == made.end)
    made.origin = last.origin;
  rest.push_back(made);
  player->shifts = std::move(rest);
  AddSpan(&player->said_on, start, end);
  // Of the off-time the statement takes back its own span, and nothing else of a standing shift it is joined
  // with: such a shift can lie over a dropped one, whose whole is off-time, and joining it says nothing of that.
  RemoveSpan(&player->off_time, start, end);
}

void ApplyOff(const Statement& statement, const CorrectionSettings& settings, WorkingPlayer* player) {
  const int64_t start = statement.start_ms, end = statement.end_ms;
  std::vector<Working> left;
  for (Working shift : player->shifts) {
    const int64_t length = shift.end - shift.start, covered = Overlap(shift, start, end);
    if (shift.dropped || covered == 0) {
      left.push_back(shift);
      continue;
    }
    if (statement.kind == StatementKind::kOffShift && Covers(covered, length, settings.drop_share)) {
      // Dropped whole: all of it leaves the ice, also what the span did not reach.
      shift.dropped = true;
      left.push_back(shift);
      RemoveSpan(&player->said_on, shift.start, shift.end);
      AddSpan(&player->off_time, shift.start, shift.end);
      continue;
    }
    for (const auto& [from, to] : {std::pair{shift.start, start}, std::pair{end, shift.end}}) {
      if (from >= to)
        continue;
      // A short piece is two detections disagreeing about one boundary, unless a person spoke for it.
      if (to - from >= settings.minimum_piece_ms || 2 * CoveredOf(player->said_on, from, to) >= to - from)
        left.push_back(Working{from, to, false, -1});
      else
        RemoveSpan(&player->said_on, from, to);
    }
  }
  player->shifts = std::move(left);
  RemoveSpan(&player->said_on, start, end);
  AddSpan(&player->off_time, start, end);
}

EffectivePlayer Finish(WorkingPlayer* player, bool detected) {
  EffectivePlayer result;
  result.side = player->side;
  result.number = player->number;
  if (player->listed)
    result.role = player->listed->role;
  // In game order. Of two that begin together a dropped one stands first, so that what a person says inside
  // a dropped shift does not move its number.
  std::stable_sort(player->shifts.begin(), player->shifts.end(), [](const Working& left, const Working& right) {
    return std::tuple{left.start, !left.dropped, left.end} < std::tuple{right.start, !right.dropped, right.end};
  });
  for (const Working& shift : player->shifts) {
    EffectiveShift made;
    made.number = static_cast<int>(result.shifts.size()) + 1;
    made.start_ms = shift.start;
    made.end_ms = shift.end;
    // The list's shifts it stands for: itself where no statement changed it, else every one it overlaps.
    std::vector<const Shift*> sources;
    if (shift.origin >= 0) {
      sources.push_back(&player->listed->shifts[static_cast<size_t>(shift.origin)]);
    } else if (player->listed) {
      for (const Shift& listed : player->listed->shifts)
        if (std::min(listed.end_ms, shift.end) > std::max(listed.start_ms, shift.start))
          sources.push_back(&listed);
    }
    const int64_t said_on = shift.dropped ? 0 : CoveredOf(player->said_on, shift.start, shift.end);
    made.said_on_ms = said_on;
    if (shift.dropped)
      made.state = ShiftState::kDropped;
    else if (sources.empty())
      made.state = ShiftState::kAdded;
    else if (2 * said_on >= shift.end - shift.start)
      made.state = ShiftState::kConfirmed;
    else if (shift.origin >= 0)
      made.state = detected ? ShiftState::kDetected : ShiftState::kImported;
    else
      made.state = ShiftState::kEdited;
    if (!sources.empty()) {
      made.inferred = true;
      for (const Shift* source : sources) {
        made.confidence = std::min(made.confidence, source->confidence);
        made.inferred = made.inferred && source->inferred;
        if (source->reads)
          made.reads = made.reads.value_or(0) + *source->reads;
      }
    }
    result.shifts.push_back(made);
  }
  result.off_time = std::move(player->off_time);
  return result;
}
} // namespace

const char* ShiftStateName(ShiftState state) {
  switch (state) {
    case ShiftState::kDetected:
      return "detected";
    case ShiftState::kImported:
      return "imported";
    case ShiftState::kAdded:
      return "added";
    case ShiftState::kConfirmed:
      return "confirmed";
    case ShiftState::kEdited:
      return "edited";
    case ShiftState::kDropped:
      return "dropped";
  }
  return "";
}

void AddSpan(std::vector<Span>* set, int64_t start_ms, int64_t end_ms) {
  if (start_ms >= end_ms)
    return;
  std::vector<Span> joined;
  bool placed = false;
  for (const Span& span : *set) {
    if (span.end_ms < start_ms) {
      joined.push_back(span);
    } else if (span.start_ms > end_ms) {
      if (!placed)
        joined.push_back({start_ms, end_ms});
      placed = true;
      joined.push_back(span);
    } else {
      start_ms = std::min(start_ms, span.start_ms);
      end_ms = std::max(end_ms, span.end_ms);
    }
  }
  if (!placed)
    joined.push_back({start_ms, end_ms});
  *set = std::move(joined);
}

void RemoveSpan(std::vector<Span>* set, int64_t start_ms, int64_t end_ms) {
  if (start_ms >= end_ms)
    return;
  std::vector<Span> left;
  for (const Span& span : *set) {
    if (span.end_ms <= start_ms || span.start_ms >= end_ms) {
      left.push_back(span);
      continue;
    }
    if (span.start_ms < start_ms)
      left.push_back({span.start_ms, start_ms});
    if (span.end_ms > end_ms)
      left.push_back({end_ms, span.end_ms});
  }
  *set = std::move(left);
}

int64_t CoveredOf(const std::vector<Span>& set, int64_t start_ms, int64_t end_ms) {
  int64_t covered = 0;
  for (const Span& span : set)
    covered += std::max<int64_t>(0, std::min(span.end_ms, end_ms) - std::max(span.start_ms, start_ms));
  return covered;
}

EffectiveList EffectiveShifts(
    const ShiftList& list,
    const Corrections& corrections,
    const CorrectionSettings& settings) {
  // The list's players in their order, then whoever only a statement names, in the order of the file.
  std::vector<WorkingPlayer> players;
  std::map<std::pair<std::string, std::string>, size_t> places;
  for (const Player& listed : list.players) {
    WorkingPlayer player;
    player.listed = &listed;
    player.side = listed.side;
    player.number = listed.number;
    for (size_t i = 0; i < listed.shifts.size(); ++i)
      player.shifts.push_back({listed.shifts[i].start_ms, listed.shifts[i].end_ms, false, static_cast<int>(i)});
    places.emplace(std::pair{listed.side, listed.number}, players.size());
    players.push_back(std::move(player));
  }
  const size_t listed_players = players.size();

  EffectiveList effective;
  for (const Statement& statement : corrections.statements) {
    if (statement.undone) {
      effective.statements.push_back(StatementEffect::kUndone);
      continue;
    }
    const auto [place, is_new] = places.emplace(std::pair{statement.side, statement.number}, players.size());
    if (is_new) {
      WorkingPlayer player;
      player.side = statement.side;
      player.number = statement.number;
      players.push_back(std::move(player));
    }
    WorkingPlayer* player = &players[place->second];
    const auto before = Shape(player->shifts);
    if (statement.kind == StatementKind::kOn)
      ApplyOn(statement, settings, player);
    else
      ApplyOff(statement, settings, player);
    effective.statements.push_back(
        Shape(player->shifts) == before ? StatementEffect::kSatisfied : StatementEffect::kChanged);
  }

  const bool detected = list.source.kind == "detected";
  for (size_t i = 0; i < listed_players; ++i)
    effective.players.push_back(Finish(&players[i], detected));
  // A player only statements name is one where they gave him a shift.
  std::vector<EffectivePlayer> named;
  for (size_t i = listed_players; i < players.size(); ++i)
    if (!players[i].shifts.empty())
      named.push_back(Finish(&players[i], detected));
  std::sort(named.begin(), named.end(), [](const EffectivePlayer& left, const EffectivePlayer& right) {
    return std::pair{left.side == "away", left.number} < std::pair{right.side == "away", right.number};
  });
  for (EffectivePlayer& player : named)
    effective.players.push_back(std::move(player));
  return effective;
}

const EffectivePlayer* FindPlayer(const EffectiveList& effective, const PlayerKey& key) {
  for (const EffectivePlayer& player : effective.players)
    if (player.side == key.side && player.number == key.number)
      return &player;
  return nullptr;
}

} // namespace hm::shifts
