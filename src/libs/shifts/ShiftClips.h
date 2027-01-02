#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"

// What a player's video shows: which of his shifts it holds, and the ranges of game time that are cut for
// them. Nothing here reads a file. docs/shift-videos.md has the rules with what each is for.
//
// In a list of clips (`bounds: clip`) each interval is what is cut, as it stands. In a list of stays:
//   1. With `trim_to_play`, in a list that carries play, an edge of the stay that lies in a stoppage moves to
//      the play: the start to the first puck drop inside the stay, the end to the last whistle inside it. An
//      edge that lies in play stays, and so does a stay with no play inside it.
//   2. The clip runs from the lead-in before that start to the tail after that end.
//   3. A stoppage inside it that is longer than `maximum_stoppage_ms` is cut down to the tail after its
//      whistle and the lead-in before the next puck drop.
//   4. Two shifts of the video whose stays lie closer than `merge_gap_ms` are cut as one range, the time
//      between their clips shown, unless a whole stretch of play lies between the stays: he sat that one out.
//      Ranges that touch or overlap are one range.
//   5. No range enters the player's off-time, the time a person removed: a lead-in and a tail stop at its
//      edge, and nothing is joined across it.
//   6. A range is cut off where the archive's pictures begin and end. A shift with no picture in the archive
//      is left out and counted.
//   7. Each shift has one title, "Shift 5 of 14 · Period 2": its number in the player's list, where a dropped
//      shift keeps its place, of all his shifts, and the period its play begins in where the list has periods.
//
// A review file holds the shifts a person is shown to look at (`ForReview`) and, beside them, the player's
// candidates that nobody has answered (`OpenCandidates`), each cut as a stay is: with rules 1, 2, 3, 5 and 6,
// and joined to nothing.
namespace hm::shifts {

// Which of a player's shifts a video holds. A dropped shift is in none.
enum class Inclusion {
  kCertain, // a player's video: the shifts `InPlayersVideo` takes
  kAll, // those and the uncertain ones
  // A review file: the shifts that are for review (`ForReview`) and the open candidates. A shift is for review
  // where nobody spoke for it or dropped it, and a player's video leaves it out, it is less sure than
  // `shifts.review.below`, or no read supports it.
  kUncertain,
};

// Whether a player's video holds a shift, by its state. Added or confirmed: always. Edited: always where `on`
// statements speak for some of it (`said_on_ms` above 0), however it came to be edited, by a cut as well as
// by an `on`. An edited shift they speak for none of, and a detected or an imported one whatever was said
// inside it: where it is not inferred, unless `include_inferred` takes those too, and its confidence is at
// least `minimum_confidence`. Dropped: never.
bool InPlayersVideo(const EffectiveShift& shift, const VideoSettings& settings);

// The archive a video is cut from, on the game's clock.
struct ArchiveTimes {
  int64_t start_ms = 0; // game time of the archive's position zero
  int64_t first_ms = 0, end_ms = 0; // game time from which, and up to which, it has pictures
};

struct ClipRange {
  int64_t start_ms = 0, end_ms = 0; // game time; the end is not part of it
  // The end of the player's off-time before the range and the start of his off-time after it, where he has
  // one: whatever is cut for the range has to lie between the two.
  std::optional<int64_t> not_before_ms, not_after_ms;
};

// What a video shows of one shift, or what a review file shows of one candidate.
struct Clip {
  int shift = 0; // the shift's number in the player's list; 0 for a candidate
  int candidate = 0; // the candidate's number among the player's candidates in the list; 0 for a shift
  ShiftState state = ShiftState::kDetected;
  double confidence = 1;
  int64_t stay_start_ms = 0, stay_end_ms = 0; // the shift as the list and the statements have it, or the candidate
  // What is cut for it alone, without what joins it to a neighbour: its pieces in game time, ascending and
  // apart, each inside one range. A stay has more than one where a long stoppage or the player's off-time is
  // cut out of it, and then its pieces can lie in more than one range.
  std::vector<Span> pieces;
  int64_t start_ms = 0; // where what is shown of it begins, game time: the start of its first piece
  int64_t length_ms = 0; // how much is cut for it alone: the lengths of its pieces together
  size_t range = 0; // the range that holds `start_ms`
  int period = 0; // the period its play begins in; 0 where the list has none for it
  std::string title;
};

struct ClipPlan {
  std::vector<ClipRange> ranges; // ascending and apart
  // One a shift the video holds, in the order of the player's shifts. A review file's also has one a candidate
  // it shows, and its clips stand by where each begins: another order than the shifts' where two stays overlap
  // and the later one's clip begins first.
  std::vector<Clip> clips;
  // All of the player's shifts, and why one is not in the video: a person dropped it or removed all of its
  // time, the inclusion that was asked for leaves it out, or the archive has no picture of it.
  size_t shifts = 0, dropped = 0, not_taken = 0, outside = 0;
  // The player's open candidates, which a review file shows. One the archive has no picture of counts in
  // `outside` too.
  size_t candidates = 0;
};

// A clip's title, "Shift 5 of 14 · Period 2": its shift's number of the player's `shifts`, and its period
// where it has one. The titles of a review file, `Inclusion::kUncertain`, also say where the clip begins in
// the archive, by its `start_ms`, and how sure the shift is: "Shift 5 of 14 · Period 2 · 00:13:32 · 0.41". A
// candidate's is "Candidate c3 · Period 2 · 00:41:07 · 0.38": `c3` is what a correction names it by.
// `PlanClips` titles each clip; whoever moves a clip's start afterwards titles it again.
std::string ClipTitle(const Clip& clip, size_t shifts, Inclusion inclusion, const ArchiveTimes& archive);

// `review` says which shifts are for review; the other two inclusions do not read it.
ClipPlan PlanClips(
    const EffectivePlayer& player,
    const ShiftList& list,
    const VideoSettings& settings,
    Inclusion inclusion,
    const ArchiveTimes& archive,
    const ReviewSettings& review);

// What tells one cut of a player's video from another: the SHA-256 over the archive's name, size and start,
// the ranges asked of the cut, in game time, and each clip's start and title. Two exports with the same hash
// would write the same video.
std::string PlanSha256(
    const std::string& archive_name,
    int64_t archive_size,
    int64_t archive_start_ms,
    const std::vector<Span>& ranges,
    const std::vector<Clip>& clips);

} // namespace hm::shifts
