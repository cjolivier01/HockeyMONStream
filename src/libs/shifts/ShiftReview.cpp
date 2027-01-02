#include "hstream/src/libs/shifts/ShiftReview.h"

#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

#include "hstream/src/libs/shifts/ShiftClips.h"

namespace hm::shifts {
namespace {
bool Stands(const EffectiveShift& shift) {
  return shift.state != ShiftState::kDropped;
}

// What two players are ordered by: home before away, then the number as text.
std::pair<bool, std::string> Place(const EffectivePlayer& player) {
  return {player.side == "away", player.number};
}

PlayerKey KeyOf(const EffectivePlayer& player) {
  return {player.side, player.number};
}

// A roster's player of a number; null where the side's roster has none.
const RosterPlayer* Listed(const std::vector<RosterPlayer>& side, const std::string& number) {
  for (const RosterPlayer& player : side)
    if (player.number == number)
      return &player;
  return nullptr;
}
} // namespace

bool ForReview(const EffectiveShift& shift, const VideoSettings& video, const ReviewSettings& review) {
  switch (shift.state) {
    case ShiftState::kDropped:
    case ShiftState::kAdded:
    case ShiftState::kConfirmed:
      return false;
    case ShiftState::kEdited:
      // A person who lengthened a shift has looked at it.
      if (shift.said_on_ms > 0)
        return false;
      break;
    case ShiftState::kDetected:
    case ShiftState::kImported:
      break;
  }
  return !InPlayersVideo(shift, video) || shift.inferred || shift.confidence < review.below;
}

std::vector<NumberedCandidate> OpenCandidates(const Player& listed, const EffectivePlayer& player) {
  // The time somebody has spoken of, or that a shift holds anyway.
  std::vector<Span> answered = player.off_time;
  for (const EffectiveShift& shift : player.shifts)
    if (Stands(shift))
      AddSpan(&answered, shift.start_ms, shift.end_ms);
  std::vector<NumberedCandidate> open;
  for (size_t i = 0; i < listed.candidates.size(); ++i) {
    const Candidate& candidate = listed.candidates[i];
    if (2 * CoveredOf(answered, candidate.start_ms, candidate.end_ms) < candidate.end_ms - candidate.start_ms)
      open.push_back({static_cast<int>(i) + 1, &candidate});
  }
  return open;
}

const char* CandidateAnswerName(CandidateAnswer answer) {
  switch (answer) {
    case CandidateAnswer::kDropped:
      return "dropped";
    case CandidateAnswer::kGiven:
      return "given";
    case CandidateAnswer::kConfirmed:
      break;
  }
  return "confirmed";
}

std::vector<AnsweredCandidate> AnsweredCandidates(
    const Player& listed,
    const EffectivePlayer& player,
    const Corrections& corrections) {
  // The time somebody has spoken of, or that a shift holds anyway: as `OpenCandidates` has it.
  std::vector<Span> standing, spoken = player.off_time;
  for (const EffectiveShift& shift : player.shifts)
    if (Stands(shift)) {
      AddSpan(&standing, shift.start_ms, shift.end_ms);
      AddSpan(&spoken, shift.start_ms, shift.end_ms);
    }
  std::vector<AnsweredCandidate> answered;
  for (size_t i = 0; i < listed.candidates.size(); ++i) {
    const Candidate& candidate = listed.candidates[i];
    if (2 * CoveredOf(spoken, candidate.start_ms, candidate.end_ms) < candidate.end_ms - candidate.start_ms)
      continue;
    const bool no = CoveredOf(player.off_time, candidate.start_ms, candidate.end_ms) >=
        CoveredOf(standing, candidate.start_ms, candidate.end_ms);
    // The newest statement of his that says so of the candidate's time.
    const Statement* said = nullptr;
    for (const Statement& statement : corrections.statements)
      if (!statement.undone && statement.side == player.side && statement.number == player.number &&
          (statement.kind == StatementKind::kOn) != no && statement.start_ms < candidate.end_ms &&
          statement.end_ms > candidate.start_ms)
        said = &statement;
    if (!said)
      continue;
    AnsweredCandidate row;
    row.candidate = {static_cast<int>(i) + 1, &candidate};
    row.answer = no ? CandidateAnswer::kDropped : CandidateAnswer::kConfirmed;
    row.action = said->action;
    // Given: the same action says of another player that he was on for the very span.
    if (no)
      for (const Statement& statement : corrections.statements)
        if (!statement.undone && statement.action == said->action && statement.kind == StatementKind::kOn &&
            statement.start_ms == said->start_ms && statement.end_ms == said->end_ms &&
            (statement.side != player.side || statement.number != player.number)) {
          row.answer = CandidateAnswer::kGiven;
          row.given_to = {statement.side, statement.number};
        }
    answered.push_back(row);
  }
  return answered;
}

const Player* ListedPlayer(const ShiftList& list, const EffectivePlayer& player) {
  for (const Player& listed : list.players)
    if (listed.side == player.side && listed.number == player.number)
      return &listed;
  return nullptr;
}

std::vector<ShiftToReview> ShiftsToReview(
    const EffectiveList& effective,
    const VideoSettings& video,
    const ReviewSettings& review) {
  std::vector<ShiftToReview> shifts;
  for (const EffectivePlayer& player : effective.players)
    for (const EffectiveShift& shift : player.shifts)
      if (ForReview(shift, video, review))
        shifts.push_back({&player, &shift});
  std::stable_sort(shifts.begin(), shifts.end(), [](const ShiftToReview& left, const ShiftToReview& right) {
    return std::tuple{left.shift->confidence, left.shift->start_ms, Place(*left.player)} <
        std::tuple{right.shift->confidence, right.shift->start_ms, Place(*right.player)};
  });
  return shifts;
}

std::vector<CandidateToReview> CandidatesToReview(const ShiftList& list, const EffectiveList& effective) {
  std::vector<CandidateToReview> candidates;
  for (const EffectivePlayer& player : effective.players)
    if (const Player* listed = ListedPlayer(list, player))
      for (const NumberedCandidate& candidate : OpenCandidates(*listed, player)) {
        // In a list that carries play, a candidate with none of it gives nobody time on the ice.
        const Span span{candidate.candidate->start_ms, candidate.candidate->end_ms};
        candidates.push_back({&player, candidate, !list.play || PlayedMilliseconds({span}, *list.play) > 0});
      }
  const auto order = [](const CandidateToReview& row) {
    return std::tuple{
        !row.in_play, -row.candidate.candidate->confidence, row.candidate.candidate->start_ms, Place(*row.player)};
  };
  std::stable_sort(
      candidates.begin(), candidates.end(), [&](const CandidateToReview& left, const CandidateToReview& right) {
        return order(left) < order(right);
      });
  return candidates;
}

PlayerSummary Summarize(
    const EffectivePlayer& player,
    const ShiftList& list,
    const VideoSettings& video,
    const ReviewSettings& review) {
  PlayerSummary summary;
  summary.shifts = player.shifts.size();
  std::vector<Span> standing, read;
  for (const EffectiveShift& shift : player.shifts) {
    if (!Stands(shift)) {
      ++summary.dropped;
      continue;
    }
    standing.push_back({shift.start_ms, shift.end_ms});
    if (shift.inferred)
      ++summary.unread;
    else
      read.push_back({shift.start_ms, shift.end_ms});
    if (InPlayersVideo(shift, video))
      ++summary.in_video;
    else
      ++summary.uncertain;
    summary.to_review += ForReview(shift, video, review);
  }
  summary.on_ice_ms = CoveredMilliseconds(standing);
  summary.read_ms = CoveredMilliseconds(read);
  if (list.play)
    summary.in_play_ms = PlayedMilliseconds(standing, *list.play);
  if (const Player* listed = ListedPlayer(list, player))
    summary.candidates = OpenCandidates(*listed, player).size();
  return summary;
}

const char* MadeWithName(MadeWith made) {
  switch (made) {
    case MadeWith::kSame:
      return "same";
    case MadeWith::kOther:
      return "other";
    case MadeWith::kUnknown:
      break;
  }
  return "unknown";
}

ListChecks::Made MadeWithOf(const ShiftList& list, const ListMadeNow& now) {
  ListChecks::Made made;
  if (!list.source.generator)
    return made;
  const Generator& recorded = *list.source.generator;
  // Unknown where either side says nothing: a list that records too little is not an old one.
  const auto compared = [](bool both_say, bool same) {
    return !both_say ? MadeWith::kUnknown : same ? MadeWith::kSame : MadeWith::kOther;
  };
  made.solver = compared(!recorded.revision.empty() && !now.solver.empty(), recorded.revision == now.solver);
  made.settings = compared(
      !recorded.parameters_sha256.empty() && !now.parameters_sha256.empty(),
      recorded.parameters_sha256 == now.parameters_sha256);
  made.scanner = compared(recorded.scanner.has_value() && now.scanner.has_value(), recorded.scanner == now.scanner);
  return made;
}

ListChecks CheckList(
    const ShiftList& list,
    const EffectiveList& effective,
    const Roster* roster,
    const VideoSettings& video,
    const ReviewSettings& review,
    const ListMadeNow* now) {
  ListChecks checks;
  if (now)
    checks.made_with = MadeWithOf(list, *now);
  if (list.source.archive && list.source.archive->pairing == "asserted")
    checks.asserted_archive = list.source.archive->name;
  checks.roster_changed = roster && list.source.generator && !list.source.generator->roster_sha256.empty() &&
      list.source.generator->roster_sha256 != RosterSha256(*roster);
  const auto is_goalie = [&](const EffectivePlayer& player) {
    const RosterPlayer* listed = roster ? Listed(roster->side(player.side), player.number) : nullptr;
    return player.role == "goalie" || (listed && listed->goalie);
  };
  const auto has_shift = [](const EffectivePlayer& player) {
    return std::any_of(player.shifts.begin(), player.shifts.end(), Stands);
  };

  if (roster)
    for (const char* side : {"home", "away"}) {
      const std::vector<RosterPlayer>& listed = roster->side(side);
      // A side without players says nothing of who played: its numbers are taken from what was read.
      if (listed.empty())
        continue;
      for (const RosterPlayer& player : listed) {
        const EffectivePlayer* found = FindPlayer(effective, {side, player.number});
        const bool plays = found && has_shift(*found);
        if (player.dressed && !player.goalie && !plays)
          checks.without_shift.push_back({side, player.number});
        if (!player.dressed && plays)
          checks.not_dressed_with_shift.push_back({side, player.number});
      }
      for (const EffectivePlayer& player : effective.players)
        if (player.side == side && has_shift(player) && !Listed(listed, player.number))
          checks.not_on_roster.push_back(KeyOf(player));
    }

  for (const char* side : {"home", "away"}) {
    // Where each skater's shift begins and ends, and how many are on between two such times.
    std::vector<std::pair<int64_t, int>> edges;
    for (const EffectivePlayer& player : effective.players)
      if (player.side == side && !is_goalie(player))
        for (const EffectiveShift& shift : player.shifts)
          if (Stands(shift)) {
            edges.emplace_back(shift.start_ms, 1);
            edges.emplace_back(shift.end_ms, -1);
          }
    // At one time a shift's end stands before another's start: who leaves as another comes is not on with him.
    std::sort(edges.begin(), edges.end());
    ListChecks::Crowded crowded;
    crowded.side = side;
    std::vector<Span> stretches;
    int on = 0;
    for (size_t i = 0; i + 1 < edges.size(); ++i) {
      on += edges[i].second;
      const Span between{edges[i].first, edges[i + 1].first};
      if (on <= kSkatersOnTheIce || between.start_ms >= between.end_ms)
        continue;
      // Counted in play where the list carries play: in a stoppage a change is under way.
      std::vector<Span> counted;
      if (list.play) {
        for (const Span& stretch : *list.play) {
          const Span shared{std::max(between.start_ms, stretch.start_ms), std::min(between.end_ms, stretch.end_ms)};
          if (shared.start_ms < shared.end_ms)
            counted.push_back(shared);
        }
      } else {
        counted.push_back(between);
      }
      for (const Span& span : counted) {
        AddSpan(&stretches, span.start_ms, span.end_ms);
        crowded.most = std::max(crowded.most, on);
      }
    }
    for (const Span& stretch : stretches) {
      ++crowded.stretches;
      crowded.total_ms += stretch.end_ms - stretch.start_ms;
      if (stretch.end_ms - stretch.start_ms > crowded.longest.end_ms - crowded.longest.start_ms)
        crowded.longest = stretch;
    }
    if (crowded.stretches > 0)
      checks.crowded.push_back(crowded);
  }

  for (const EffectivePlayer& player : effective.players) {
    if (is_goalie(player))
      continue;
    const EffectiveShift* before = nullptr;
    for (const EffectiveShift& shift : player.shifts) {
      if (!Stands(shift))
        continue;
      if (before && shift.start_ms >= before->end_ms && shift.start_ms - before->end_ms < video.merge_gap_ms)
        checks.back_soon.push_back({KeyOf(player), before->number, shift.number, shift.start_ms - before->end_ms});
      if (shift.end_ms - shift.start_ms >= review.long_shift_ms)
        checks.long_shifts.push_back({KeyOf(player), shift.number, shift.end_ms - shift.start_ms});
      before = &shift;
    }
  }
  return checks;
}

bool SameShifts(const EffectiveList& left, const EffectiveList& right) {
  const auto shape = [](const EffectiveList& list) {
    std::set<std::tuple<std::string, std::string, int, int64_t, int64_t, int, int64_t>> shifts;
    std::set<std::tuple<std::string, std::string, int64_t, int64_t>> off;
    for (const EffectivePlayer& player : list.players) {
      for (const EffectiveShift& shift : player.shifts)
        shifts.emplace(
            player.side,
            player.number,
            shift.number,
            shift.start_ms,
            shift.end_ms,
            static_cast<int>(shift.state),
            shift.said_on_ms);
      for (const Span& span : player.off_time)
        off.emplace(player.side, player.number, span.start_ms, span.end_ms);
    }
    return std::pair{shifts, off};
  };
  return shape(left) == shape(right);
}

} // namespace hm::shifts
