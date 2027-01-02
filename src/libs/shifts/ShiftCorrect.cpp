#include "hstream/src/libs/shifts/ShiftCorrect.h"

#include <cstdio>
#include <utility>

#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
std::string Name(const PlayerKey& player) {
  return player.side + ":" + player.number;
}

bool Same(const PlayerKey& left, const PlayerKey& right) {
  return left.side == right.side && left.number == right.number;
}

// A length in seconds and milliseconds: `59.000 s`.
std::string Length(int64_t ms) {
  return std::to_string(ms / 1000) + "." + std::to_string(1000 + ms % 1000).substr(1) + " s";
}

std::string FromTo(const Span& span) {
  return "from " + FormatTime(span.start_ms) + " to " + FormatTime(span.end_ms);
}

// `shift 5` or `candidate c3`.
std::string Word(const ShiftHandle& handle) {
  return (handle.candidate ? "candidate c" : "shift ") + std::to_string(handle.number);
}

// The numbers some rows have, as a person reads them: `2, 4 and 6`.
std::string Numbers(const std::vector<VideoClip>& rows, bool candidates) {
  std::string text;
  for (size_t i = 0; i < rows.size(); ++i)
    text += (i == 0                     ? ""
                 : i + 1 == rows.size() ? " and "
                                        : ", ") +
        std::string(candidates ? "c" : "") + std::to_string(rows[i].shift);
  return text;
}

Statement Say(StatementKind kind, const PlayerKey& player, const Span& span, const std::string& created_utc) {
  Statement statement;
  statement.kind = kind;
  statement.side = player.side;
  statement.number = player.number;
  statement.start_ms = span.start_ms;
  statement.end_ms = span.end_ms;
  statement.created_utc = created_utc;
  return statement;
}

// The row of a sidecar that holds a number; null where none does.
const VideoClip* RowOf(const VideoSidecar& sidecar, const ShiftHandle& handle) {
  for (const VideoClip& row : handle.candidate ? sidecar.candidates : sidecar.clips)
    if (row.shift == handle.number)
      return &row;
  return nullptr;
}

// The span a number names, through the video the person looked at.
absl::StatusOr<Span> SpanInVideo(const PublishedVideo& video, const ShiftHandle& handle) {
  if (const VideoClip* row = RowOf(video.sidecar, handle))
    return Span{row->stay_start_ms, row->stay_end_ms};
  const std::vector<VideoClip>& rows = handle.candidate ? video.sidecar.candidates : video.sidecar.clips;
  const char* kind = handle.candidate ? "candidate" : "shift";
  return absl::InvalidArgumentError(
      video.file_name + " holds no " + Word(handle) + ": it holds " +
      (rows.empty() ? std::string("no ") + kind
                    : std::string(kind) + (rows.size() == 1 ? " " : "s ") + Numbers(rows, handle.candidate)));
}

// The span a number names in the list as it stands, which the newest video of the player that holds that
// number has to agree with: the number is what a person read off a screen.
absl::StatusOr<Span> SpanInList(const PlayerKey& key, const ShiftHandle& handle, const CorrectionContext& context) {
  const EffectivePlayer* player = FindPlayer(*context.effective, key);
  if (!player)
    return absl::NotFoundError("the list " + context.list_name + " holds no player " + Name(key));
  const Player* listed = ListedPlayer(*context.list, *player);
  const size_t count = handle.candidate ? (listed ? listed->candidates.size() : 0) : player->shifts.size();
  if (handle.number < 1 || static_cast<size_t>(handle.number) > count)
    return absl::InvalidArgumentError(
        Name(key) + " has no " + Word(handle) + " in the list " + context.list_name + ": he has " +
        std::to_string(count) +
        (handle.candidate ? (count == 1 ? " candidate" : " candidates") : (count == 1 ? " shift" : " shifts")));
  const size_t at = static_cast<size_t>(handle.number) - 1;
  const Span span = handle.candidate ? Span{listed->candidates[at].start_ms, listed->candidates[at].end_ms}
                                     : Span{player->shifts[at].start_ms, player->shifts[at].end_ms};
  for (size_t i = context.videos->size(); i-- > 0;) {
    const PublishedVideo& video = (*context.videos)[i];
    if (video.sidecar.side != key.side || video.sidecar.number != key.number)
      continue;
    const VideoClip* row = RowOf(video.sidecar, handle);
    if (!row)
      continue;
    if (row->stay_start_ms != span.start_ms || row->stay_end_ms != span.end_ms)
      return absl::FailedPreconditionError(
          Word(handle) + " of " + Name(key) + " is " + FromTo(span) + " of the game in the list " + context.list_name +
          " and " + FromTo({row->stay_start_ms, row->stay_end_ms}) + " in " + video.file_name +
          ", the newest video of his that holds a " + Word(handle) +
          ": the list changed since that video was cut. Name the video you watched with --video, or cut it again");
    break;
  }
  return span;
}

// How sure the list is of what stands at a span: of the shift of the player that has exactly it, or of the
// candidate; nothing where the list has neither any more.
std::string Sureness(
    const PlayerKey& key,
    const ShiftHandle& handle,
    const Span& span,
    const CorrectionContext& context) {
  const EffectivePlayer* player = FindPlayer(*context.effective, key);
  std::optional<double> confidence;
  if (player && !handle.candidate) {
    for (const EffectiveShift& shift : player->shifts)
      if (shift.start_ms == span.start_ms && shift.end_ms == span.end_ms)
        confidence = shift.confidence;
  } else if (player) {
    if (const Player* listed = ListedPlayer(*context.list, *player))
      for (const Candidate& candidate : listed->candidates)
        if (candidate.start_ms == span.start_ms && candidate.end_ms == span.end_ms)
          confidence = candidate.confidence;
  }
  if (!confidence)
    return {};
  char text[32];
  std::snprintf(text, sizeof(text), ", confidence %.2f", *confidence);
  return text;
}

// The game time of a span typed as positions in a video: both ends in one of its ranges.
absl::StatusOr<Span> GameSpanInVideo(const PublishedVideo& video, const Span& typed) {
  for (const VideoRange& range : video.sidecar.ranges) {
    const int64_t end = range.at_ms + (range.end_ms - range.start_ms);
    if (typed.start_ms < range.at_ms || typed.start_ms >= end)
      continue;
    if (typed.end_ms > end)
      return absl::InvalidArgumentError(
          FormatTime(typed.start_ms) + " and " + FormatTime(typed.end_ms) + " lie in two ranges of " + video.file_name +
          ", which shows other time between them: say a span inside one range, " + FormatTime(range.at_ms) + " to " +
          FormatTime(end) + ", or give game time with --clock game");
    return Span{range.start_ms + (typed.start_ms - range.at_ms), range.start_ms + (typed.end_ms - range.at_ms)};
  }
  return absl::InvalidArgumentError(
      FormatTime(typed.start_ms) + " is no position in " + video.file_name + ", which is " +
      FormatTime(video.sidecar.duration_ms) + " long");
}
} // namespace

std::optional<ShiftHandle> ParseShiftHandle(std::string_view text) {
  ShiftHandle handle;
  if (!text.empty() && text[0] == 'c') {
    handle.candidate = true;
    text.remove_prefix(1);
  }
  if (text.empty() || text.size() > 6)
    return std::nullopt;
  for (const char digit : text) {
    if (digit < '0' || digit > '9')
      return std::nullopt;
    handle.number = handle.number * 10 + (digit - '0');
  }
  if (handle.number == 0)
    return std::nullopt;
  return handle;
}

std::optional<Span> ParseTimeSpan(std::string_view text) {
  // A time holds no hyphen, so the one hyphen parts the two.
  const size_t hyphen = text.find('-');
  if (hyphen == std::string_view::npos)
    return std::nullopt;
  const auto start = ParseTime(text.substr(0, hyphen)), end = ParseTime(text.substr(hyphen + 1));
  if (!start || !end || *start >= *end)
    return std::nullopt;
  return Span{*start, *end};
}

absl::StatusOr<PlannedCorrection> PlanCorrection(const CorrectionRequest& request, const CorrectionContext& context) {
  const PlayerKey player =
      request.video ? PlayerKey{request.video->sidecar.side, request.video->sidecar.number} : request.player;
  const std::string& stamp = request.created_utc;
  PlannedCorrection plan;
  plan.players.push_back(player);

  switch (request.verb) {
    case CorrectionVerb::kConfirm:
    case CorrectionVerb::kDrop:
    case CorrectionVerb::kGive: {
      const auto span =
          request.video ? SpanInVideo(*request.video, request.handle) : SpanInList(player, request.handle, context);
      if (!span.ok())
        return span.status();
      plan.said = Word(request.handle) + " of " +
          (request.video ? request.video->file_name + ": " + Name(player) + " "
                         : Name(player) + " in the list " + context.list_name + ": ") +
          FromTo(*span) + " of the game, " + Length(span->end_ms - span->start_ms) +
          Sureness(player, request.handle, *span, context) + ": ";
      // "Not him" is said of a shift that was found; of a candidate, which is no shift, it is said of its time.
      const StatementKind off = request.handle.candidate ? StatementKind::kOffSpan : StatementKind::kOffShift;
      if (request.verb == CorrectionVerb::kConfirm) {
        plan.statements.push_back(Say(StatementKind::kOn, player, *span, stamp));
        plan.said += "confirmed";
      } else if (request.verb == CorrectionVerb::kDrop) {
        plan.statements.push_back(Say(off, player, *span, stamp));
        plan.said += request.handle.candidate ? "not his" : "dropped";
      } else {
        if (Same(player, request.other))
          return absl::InvalidArgumentError(
              Name(player) + " is the player the " + Word(request.handle) + " is of already");
        plan.statements.push_back(Say(off, player, *span, stamp));
        plan.statements.push_back(Say(StatementKind::kOn, request.other, *span, stamp));
        plan.players.push_back(request.other);
        plan.said += "given to " + Name(request.other);
      }
      return plan;
    }
    case CorrectionVerb::kOn:
    case CorrectionVerb::kOff: {
      Span span = request.typed;
      if (!request.game_clock && request.video) {
        const auto in_game = GameSpanInVideo(*request.video, request.typed);
        if (!in_game.ok())
          return in_game.status();
        span = *in_game;
      } else if (!request.game_clock) {
        // What a player shows while the list's own archive plays: the clock `list --player` prints this list's
        // shifts and candidates on, by the rule it prints them by. A list whose shifts it prints in game time
        // takes game time only, and has to be told so, also one that states where its run begins and names no
        // archive: a typed time is not counted from a run's origin.
        const std::optional<int64_t> origin = ArchiveOriginMs(*context.list);
        if (!origin && context.list->source.archive)
          return absl::InvalidArgumentError(
              "the list " + context.list_name + " does not say where its archive " +
              context.list->source.archive->name +
              " begins, so the times can be no positions in it: give game time with --clock game");
        if (!origin)
          return absl::InvalidArgumentError(
              "the list " + context.list_name +
              " names no archive whose positions the times could be: give game time with --clock game");
        span = {*origin + request.typed.start_ms, *origin + request.typed.end_ms};
      }
      if (span.end_ms > kMaximumTimeMs)
        return absl::InvalidArgumentError(
            FormatTime(span.end_ms) + " of the game lies past the day a game's time is held to");
      const bool on = request.verb == CorrectionVerb::kOn;
      plan.statements.push_back(Say(on ? StatementKind::kOn : StatementKind::kOffSpan, player, span, stamp));
      plan.said = Name(player) + (on ? " on the ice " : " not on the ice ") + FromTo(span) + " of the game, " +
          Length(span.end_ms - span.start_ms);
      return plan;
    }
    case CorrectionVerb::kSameAs: {
      if (Same(player, request.other))
        return absl::InvalidArgumentError(Name(player) + " has his own shifts already");
      const EffectivePlayer* model = FindPlayer(*context.effective, request.other);
      if (!model)
        return absl::NotFoundError("the list " + context.list_name + " holds no player " + Name(request.other));
      for (const EffectiveShift& shift : model->shifts)
        if (InPlayersVideo(shift, *context.video))
          plan.statements.push_back(Say(StatementKind::kOn, player, {shift.start_ms, shift.end_ms}, stamp));
      if (plan.statements.empty())
        return absl::FailedPreconditionError(
            Name(request.other) + " has no shift a video of his holds: there is nothing to take over");
      plan.said = Name(player) + " on the ice for the " + std::to_string(plan.statements.size()) +
          (plan.statements.size() == 1 ? " shift" : " shifts") + " a video of " + Name(request.other) + " holds";
      return plan;
    }
  }
  return absl::InternalError("a correction of a kind nobody wrote");
}

std::string DescribeStatement(const Statement& statement) {
  const std::string who = statement.side + ":" + statement.number;
  const std::string when = FromTo({statement.start_ms, statement.end_ms});
  switch (statement.kind) {
    case StatementKind::kOn:
      return who + " on the ice " + when;
    case StatementKind::kOffSpan:
      return who + " not on the ice " + when;
    case StatementKind::kOffShift:
      break;
  }
  return who + ": the shift found " + when + " is not his";
}

} // namespace hm::shifts
