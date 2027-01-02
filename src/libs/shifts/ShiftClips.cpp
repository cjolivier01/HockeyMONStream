#include "hstream/src/libs/shifts/ShiftClips.h"

#include <algorithm>
#include <cstdio>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftReview.h"

namespace hm::shifts {
namespace {
// What is cut for a shift, or to join two: game time.
struct Piece {
  int64_t start = 0, end = 0;
  int clip = -1; // the clip it is of; -1 for what joins two clips
};

// A stay with its edges moved to the play, where they lie in a stoppage and the stay has play inside it.
Span TrimToPlay(Span stay, const std::vector<Span>& play) {
  const Span *first = nullptr, *last = nullptr;
  for (const Span& stretch : play)
    if (stretch.start_ms < stay.end_ms && stretch.end_ms > stay.start_ms) {
      if (!first)
        first = &stretch;
      last = &stretch;
    }
  if (!first)
    return stay;
  // The first stretch that shares time with the stay begins after the stay does: the stay begins in a
  // stoppage, and that stretch's puck drop is the first inside it. Likewise the last whistle.
  return {std::max(stay.start_ms, first->start_ms), std::min(stay.end_ms, last->end_ms)};
}

// A span without the stoppages inside it that are longer than the settings let one be: each is cut down to
// the tail after its whistle and the lead-in before the next puck drop, which the caller adds.
std::vector<Span> WithoutLongStoppages(Span span, const std::vector<Span>& play, const VideoSettings& settings) {
  std::vector<Span> parts;
  for (size_t i = 0; i + 1 < play.size(); ++i) {
    const int64_t whistle = play[i].end_ms, drop = play[i + 1].start_ms;
    if (span.start_ms < whistle && drop < span.end_ms && drop - whistle > settings.maximum_stoppage_ms &&
        whistle + settings.tail_ms < drop - settings.lead_in_ms) {
      parts.push_back({span.start_ms, whistle});
      span.start_ms = drop;
    }
  }
  parts.push_back(span);
  return parts;
}

// The end of the last span of a set that ends at or before a time, and the start of the first that begins at
// or after one.
std::optional<int64_t> EndAtOrBefore(const std::vector<Span>& set, int64_t at) {
  std::optional<int64_t> end;
  for (const Span& span : set)
    if (span.end_ms <= at)
      end = span.end_ms;
  return end;
}
std::optional<int64_t> StartAtOrAfter(const std::vector<Span>& set, int64_t at) {
  for (const Span& span : set)
    if (span.start_ms >= at)
      return span.start_ms;
  return std::nullopt;
}

// HH:MM:SS of a time at or after zero, with as many digits for the hours as they need.
std::string ClockOf(int64_t ms) {
  char text[40];
  const long long seconds = static_cast<long long>(std::max<int64_t>(ms, 0) / 1000);
  std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return text;
}

// One field of what the plan's hash is taken over: its length, a colon, its bytes.
void Field(std::string* text, const std::string& value) {
  *text += std::to_string(value.size()) + ":" + value + "\n";
}
} // namespace

bool InPlayersVideo(const EffectiveShift& shift, const VideoSettings& settings) {
  switch (shift.state) {
    case ShiftState::kDropped:
      return false;
    case ShiftState::kAdded:
    case ShiftState::kConfirmed:
      return true;
    case ShiftState::kEdited:
      // A person who lengthened a shift has looked at it.
      if (shift.said_on_ms > 0)
        return true;
      break;
    case ShiftState::kDetected:
    case ShiftState::kImported:
      break;
  }
  return (settings.include_inferred || !shift.inferred) && shift.confidence >= settings.minimum_confidence;
}

LeftOut WhyLeftOut(const EffectiveShift& shift, const VideoSettings& settings) {
  if (InPlayersVideo(shift, settings))
    return LeftOut::kInVideo;
  if (shift.state == ShiftState::kDropped)
    return LeftOut::kDropped;
  // What is left failed the last line of `InPlayersVideo`: a shift without a read where a video takes none,
  // or one that is less sure than a video takes. The read is said first: a person can confirm either, and
  // a shift no read supports is a guess however sure its number.
  return !settings.include_inferred && shift.inferred ? LeftOut::kNoRead : LeftOut::kUnsure;
}

const char* LeftOutName(LeftOut why) {
  switch (why) {
    case LeftOut::kDropped:
      return "dropped";
    case LeftOut::kNoRead:
      return "no-read";
    case LeftOut::kUnsure:
      return "unsure";
    case LeftOut::kInVideo:
      break;
  }
  return "";
}

ClipPlan PlanClips(
    const EffectivePlayer& player,
    const ShiftList& list,
    const VideoSettings& settings,
    Inclusion inclusion,
    const ArchiveTimes& archive,
    const ReviewSettings& review) {
  static const std::vector<Span> kNoPlay;
  const bool stays = list.bounds == "stay";
  const std::vector<Span>& play = list.play ? *list.play : kNoPlay;
  ClipPlan plan;
  plan.shifts = player.shifts.size();

  std::vector<Piece> pieces;
  std::vector<Clip> clips;
  // What is shown of a stay: its span with its edges moved to the play, and the period its play begins in.
  const auto core_of = [&](Clip* clip) {
    Span core{clip->stay_start_ms, clip->stay_end_ms};
    if (stays && settings.trim_to_play)
      core = TrimToPlay(core, play);
    for (const Period& period : list.periods)
      if (clip->period == 0 && period.start_ms < core.end_ms && period.end_ms > core.start_ms)
        clip->period = static_cast<int>(period.number);
    return core;
  };
  // What is cut of it for the next clip: nothing of the player's off-time, and no long stoppage. False where
  // that leaves nothing.
  const auto cut_for_next_clip = [&](const Span& core) {
    std::vector<Span> parts{core};
    for (const Span& off : player.off_time)
      RemoveSpan(&parts, off.start_ms, off.end_ms);
    const size_t first_piece = pieces.size();
    for (const Span& part : parts)
      for (Span cut : stays ? WithoutLongStoppages(part, play, settings) : std::vector<Span>{part}) {
        if (stays) {
          // A lead-in and a tail stop at the edge of the player's off-time.
          cut.start_ms = std::max(
              cut.start_ms - settings.lead_in_ms, EndAtOrBefore(player.off_time, cut.start_ms).value_or(INT64_MIN));
          cut.end_ms =
              std::min(cut.end_ms + settings.tail_ms, StartAtOrAfter(player.off_time, cut.end_ms).value_or(INT64_MAX));
        }
        pieces.push_back({cut.start_ms, cut.end_ms, static_cast<int>(clips.size())});
      }
    return pieces.size() > first_piece;
  };
  // Of the shifts taken so far: where the last of their stays ends, and where what is cut for them ends.
  bool any = false;
  int64_t stays_end = INT64_MIN, pieces_end = INT64_MIN;
  for (const EffectiveShift& shift : player.shifts) {
    if (shift.state == ShiftState::kDropped) {
      ++plan.dropped;
      continue;
    }
    const bool taken = inclusion == Inclusion::kAll ||
        (inclusion == Inclusion::kCertain ? InPlayersVideo(shift, settings) : ForReview(shift, settings, review));
    if (!taken) {
      ++plan.not_taken;
      continue;
    }
    Clip clip;
    clip.shift = shift.number;
    clip.state = shift.state;
    clip.confidence = shift.confidence;
    clip.stay_start_ms = shift.start_ms;
    clip.stay_end_ms = shift.end_ms;
    const size_t first_piece = pieces.size();
    if (!cut_for_next_clip(core_of(&clip))) {
      // All of it is time a person removed, which a list whose shifts overlap can come to: there is nothing
      // of it to show, and it is counted with the shifts he dropped.
      ++plan.dropped;
      continue;
    }
    // Two stays this close are one stay that was found in two parts, unless he sat out a whole stretch of
    // play between them. What lies between the two clips is then shown too, but never time a person removed.
    const int64_t joins_from = pieces_end, joins_to = pieces[first_piece].start;
    if (stays && any && shift.start_ms - stays_end < settings.merge_gap_ms && joins_from < joins_to) {
      bool sat_out = false;
      for (const Span& stretch : play)
        sat_out = sat_out || (stretch.start_ms >= stays_end && stretch.end_ms <= shift.start_ms);
      if (!sat_out && CoveredOf(player.off_time, joins_from, joins_to) == 0)
        pieces.push_back({joins_from, joins_to, -1});
    }
    for (size_t i = first_piece; i < pieces.size(); ++i)
      pieces_end = std::max(pieces_end, pieces[i].end);
    stays_end = std::max(stays_end, shift.end_ms);
    any = true;
    clips.push_back(clip);
  }
  // A review file also shows the candidates nobody has answered: where the time nobody is named for mostly
  // is. Each is cut as a stay is and joined to nothing.
  const Player* listed = inclusion == Inclusion::kUncertain ? ListedPlayer(list, player) : nullptr;
  for (const NumberedCandidate& open : listed ? OpenCandidates(*listed, player) : std::vector<NumberedCandidate>{}) {
    ++plan.candidates;
    Clip clip;
    clip.candidate = open.number;
    clip.confidence = open.candidate->confidence;
    clip.stay_start_ms = open.candidate->start_ms;
    clip.stay_end_ms = open.candidate->end_ms;
    // One whose play lies wholly in time a person removed has nothing to show.
    if (cut_for_next_clip(core_of(&clip)))
      clips.push_back(clip);
  }

  // Ranges that touch or overlap are one range; each is cut off where the archive's pictures begin and end.
  std::vector<Span> ranges;
  std::vector<Piece> sorted = pieces;
  std::stable_sort(
      sorted.begin(), sorted.end(), [](const Piece& left, const Piece& right) { return left.start < right.start; });
  for (const Piece& piece : sorted) {
    if (!ranges.empty() && piece.start <= ranges.back().end_ms)
      ranges.back().end_ms = std::max(ranges.back().end_ms, piece.end);
    else
      ranges.push_back({piece.start, piece.end});
  }
  for (const Span& range : ranges) {
    ClipRange cut;
    cut.start_ms = std::max(range.start_ms, archive.first_ms);
    cut.end_ms = std::min(range.end_ms, archive.end_ms);
    if (cut.start_ms >= cut.end_ms)
      continue;
    cut.not_before_ms = EndAtOrBefore(player.off_time, cut.start_ms);
    cut.not_after_ms = StartAtOrAfter(player.off_time, cut.end_ms);
    plan.ranges.push_back(cut);
  }

  // A clip begins where the first of its pieces that the archive has pictures of begins.
  for (size_t number = 0; number < clips.size(); ++number) {
    Clip clip = clips[number];
    bool shown = false;
    for (const Piece& piece : pieces) {
      if (piece.clip != static_cast<int>(number))
        continue;
      const int64_t from = std::max(piece.start, archive.first_ms), to = std::min(piece.end, archive.end_ms);
      if (from >= to)
        continue;
      if (!shown)
        clip.start_ms = from;
      shown = true;
      clip.length_ms += to - from;
    }
    if (!shown) {
      ++plan.outside;
      continue;
    }
    while (clip.range + 1 < plan.ranges.size() && plan.ranges[clip.range].end_ms <= clip.start_ms)
      ++clip.range;
    clip.title = clip.candidate > 0 ? "Candidate c" + std::to_string(clip.candidate)
                                    : "Shift " + std::to_string(clip.shift) + " of " + std::to_string(plan.shifts);
    if (clip.period > 0)
      clip.title += " \xC2\xB7 Period " + std::to_string(clip.period);
    if (inclusion == Inclusion::kUncertain) {
      // A review file's titles say where to look in the archive and how sure the shift is.
      char confidence[16];
      std::snprintf(confidence, sizeof(confidence), "%.2f", clip.confidence);
      clip.title += " \xC2\xB7 " + ClockOf(clip.start_ms - archive.start_ms) + " \xC2\xB7 " + confidence;
    }
    plan.clips.push_back(std::move(clip));
  }
  // The clips stand by where each begins, a shift before a candidate that begins with it. Shifts alone stand
  // so already.
  std::stable_sort(plan.clips.begin(), plan.clips.end(), [](const Clip& left, const Clip& right) {
    return left.start_ms < right.start_ms;
  });
  return plan;
}

std::string PlanSha256(
    const std::string& archive_name,
    int64_t archive_size,
    int64_t archive_start_ms,
    const std::vector<Span>& ranges,
    const std::vector<Clip>& clips) {
  // A range begins on the picture a decoder can start on before it: a cut that began them otherwise would be
  // another cut, and would say so here.
  std::string text = "hstream-shift-video-plan-v1\nranges begin on IDR pictures\n";
  Field(&text, archive_name);
  Field(&text, std::to_string(archive_size));
  Field(&text, std::to_string(archive_start_ms));
  Field(&text, std::to_string(ranges.size()));
  for (const Span& range : ranges)
    Field(&text, std::to_string(range.start_ms) + " " + std::to_string(range.end_ms));
  Field(&text, std::to_string(clips.size()));
  for (const Clip& clip : clips) {
    Field(&text, std::to_string(clip.start_ms));
    Field(&text, clip.title);
  }
  return json::Sha256Hex(text);
}

} // namespace hm::shifts
