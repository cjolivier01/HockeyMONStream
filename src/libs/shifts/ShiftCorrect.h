#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

// What a person's one command says of a game's shifts, as the statements it appends to the game's
// corrections. A number is resolved to its span of game time when the command runs, through what the person
// looked at, and the span is what is stored: a later detection that numbers the shifts otherwise cannot turn
// a correction to another shift. Nothing here reads or writes a file. docs/shift-videos.md has the commands.
namespace hm::shifts {

// A shift or a candidate as a person names one: `5` is the player's shift 5, `c3` his candidate 3, the
// numbers `list` and a video's chapters show.
struct ShiftHandle {
  bool candidate = false;
  int64_t number = 0;
};
// nullopt for anything else: no digit, a zero, a sign, more than six digits.
std::optional<ShiftHandle> ParseShiftHandle(std::string_view text);

// A span as a person types one: `A-B`, two times written [[H:]MM:]SS[.mmm], B after A. nullopt for anything
// else.
std::optional<Span> ParseTimeSpan(std::string_view text);

enum class CorrectionVerb {
  kConfirm, // it is him: `on` over the shift, or over the candidate
  kDrop, // it is not him: `off` of scope shift over the shift; of scope span over a candidate
  kGive, // it is another player: that for the one, `on` for the other
  kOn, // he was on the ice from A to B
  kOff, // he was not on the ice from A to B: `off` of scope span
  kSameAs, // the shifts another player's video holds are his too: one `on` each
};

struct CorrectionRequest {
  CorrectionVerb verb = CorrectionVerb::kConfirm;
  // Whose shifts. With a video the player is the video's, numbers are the ones its sidecar holds, and times
  // are positions in it; without one the player is named, a number is his in the list as it stands, and
  // times are positions in the list's own archive, where the list names one and states where it begins
  // (`ArchiveOriginMs`, by which `list --player` prints where his shifts and candidates begin). Any other list
  // takes game time only.
  const PublishedVideo* video = nullptr;
  PlayerKey player;
  ShiftHandle handle; // confirm, drop, give
  PlayerKey other; // give: who gets it; same-as: whose shifts
  Span typed; // on, off: A and B as they were typed, in milliseconds
  bool game_clock = false; // on, off: A and B are game time, whatever else is named
  std::string created_utc; // the statements'
};

// What a correction is made against. The caller keeps all of it while the plan is made.
struct CorrectionContext {
  const ShiftList* list = nullptr;
  std::string list_name; // without `.json`
  const EffectiveList* effective = nullptr; // the list with the game's corrections as they stand
  // The game's videos, the oldest first, as `ListVideos` gives them: where a number is taken through the list,
  // the newest video of the player that holds that number has to hold the same span.
  const std::vector<PublishedVideo>* videos = nullptr;
  const VideoSettings* video = nullptr; // which shifts a player's video holds, for same-as
};

struct PlannedCorrection {
  // The statements of the one action, in the order they are appended.
  std::vector<Statement> statements;
  // What the command resolved and what it says of it, on one line.
  std::string said;
  // Whom the statements speak of.
  std::vector<PlayerKey> players;
};
// InvalidArgument where a number or a time is none the video or the list holds, with what it holds;
// NotFound for a player the list does not hold; FailedPrecondition where a number taken through the list
// is another span in the newest video of the player that holds that number, with both spans, and where
// there is nothing to take over.
absl::StatusOr<PlannedCorrection> PlanCorrection(const CorrectionRequest& request, const CorrectionContext& context);

// What a statement says, for a person: `home:71 on the ice from 00:46:57.000 to 00:48:09.000`.
std::string DescribeStatement(const Statement& statement);

} // namespace hm::shifts
