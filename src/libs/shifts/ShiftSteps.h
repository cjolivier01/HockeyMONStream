#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

// A change of a game's shift documents as one step: a correction of a list, the undo and the redo of one, and
// an edit of the roster. A step is the look for an owner of the game, the shift lock, the documents read
// under it, the change made against what was read, the one save, and the game's inventory refreshed.
// `hstream-shifts correct` and `hstream-shifts roster` are each one step. A program that shows a person the
// game first hands the step what its table was drawn from, and the step refuses where the game has changed
// since: a word said of an older table is never applied to a newer list. docs/shift-videos.md has the
// commands.
namespace hm::shifts {

// How a step waits, stops and says what a person should read meanwhile.
struct StepHow {
  // How long a busy game admission is asked again: `AdmissionPatience`.
  std::chrono::milliseconds patience{0};
  // For the shift lock. `cancelled` is also asked once more before the step writes.
  Waiting waiting;
  // Given what the person should read, a sentence at a time, when the step comes to it: that a clock is taken
  // on trust. A step that is refused afterwards has said it all the same. Empty: nobody is told.
  std::function<void(const std::string& note)> note;
};

enum class StepOutcome {
  kSaved, // the document is written
  kNothingToDo, // the game says that already: nothing is written
  kPlanned, // the step was asked to write nothing: it has said what it would write
};

// ---- A correction -----------------------------------------------------------------------------------------

struct CorrectionStep {
  std::filesystem::path game;
  // Which list: one by its name, or the detection of a run; with neither, the game's choice (`ChooseList`).
  // Neither counts where `drawn_from` names the list.
  std::string list;
  std::optional<int64_t> run;
  // What the caller's table was drawn from: the list it shows, by its name, with the game's corrections as
  // they were loaded. Under the lock the step reads both again and is refused, with nothing written, where
  // either is no longer what this was read from. The step edits what it read itself: this is only compared,
  // and serves the next step as it served this one until a step saves. Null for a caller that shows nothing
  // before it asks, as a command does: the step then works on what the game holds when it has the lock.
  const ShownList* drawn_from = nullptr;

  enum class Action {
    kVerb, // one of a person's six words: `request`
    kUndo, // takes back the newest action of which a statement is applied
    kRedo, // brings back the action that was undone last
    kStatements, // the statements `statements` plans: a sheet's
  };
  Action action = Action::kVerb;
  // kVerb: what the person said. Its number or time is resolved against the list the step reads.
  CorrectionRequest request;
  // kStatements: the statements of one action, planned by the caller against the list as the step read it
  // under the lock, with what is said of them. What it refuses is the step's answer.
  std::function<absl::StatusOr<PlannedCorrection>(const ShownList& shown)> statements;
  // False: nothing is written. The step says what it would write, and refuses what the save would refuse of
  // the document before it writes.
  bool apply = true;
};

struct CorrectionStepResult {
  StepOutcome outcome = StepOutcome::kSaved;
  // What the step resolved and what it says of it, each line with its line end: a verb's or a sheet's line
  // (`PlannedCorrection::said`), or the action that was taken back or brought back with its statements, a
  // line each.
  std::string said;
  // Whom the statements speak of, each once, in the order they are first named.
  std::vector<PlayerKey> players;
  // The list the step worked on, and its shifts before the step and after it.
  ListName chosen;
  ShiftList list;
  EffectiveList before, after;
  // The game's videos as the step found them under the lock, the oldest first.
  std::vector<PublishedVideo> videos;
  // What failed after the corrections had their name, a sentence each: the flush of their directory, the
  // refresh of the game's inventory. The corrections are saved all the same, and the caller fails.
  std::vector<std::string> failed_after;
};

// One step. Aborted where an operation owns the game or its admission stays busy, where another shift command
// holds the lock and `how.waiting.wait` is false, and where the list or the corrections changed since
// `drawn_from` was read: the corrections' in the words of a competing save ("Another editor saved these
// corrections. Reopen before saving."). Cancelled for a stop while the lock is waited for or before the save.
// NotFound where the game has no such list, or nothing to take back or bring back. Whatever the plan refuses
// (`PlanCorrection`, `statements`) and whatever the save refuses of the document. A step that is refused has
// written nothing, and where the game had no private state and no list it has none afterwards.
absl::StatusOr<CorrectionStepResult> RunCorrectionStep(
    const CorrectionStep& step,
    const CorrectionSettings& correct,
    const VideoSettings& video,
    const StepHow& how);

// ---- An edit of the roster --------------------------------------------------------------------------------

struct RosterStep {
  std::filesystem::path game;
  // The roster the caller's table was drawn from, as it was loaded. The step is refused, with nothing written,
  // where the game's roster is no longer what this was read from, in the words of a competing save ("Another
  // editor saved this roster. Reopen before saving."). This is only compared. Null for a caller that shows
  // nothing before it asks, as a command does.
  const LoadedRoster* drawn_from = nullptr;

  // The edit, made in this order.
  // Which side is the owner's.
  std::optional<std::string> own;
  // Another game's roster, whose own players become this game's own players, whichever side they are on
  // here; and how a refusal names that game. This is only read: the step copies the players from a tree of
  // its own, so what it marks of them (a side typed over them, what another source calls one) is marked in
  // this game's roster alone, and the roster handed here serves the next step as it was loaded.
  const LoadedRoster* copy_from = nullptr;
  std::string copy_from_name;
  // The players of a side, as they were typed (`ParseRosterSide`).
  std::vector<std::pair<std::string, std::vector<RosterPlayer>>> sides;
  // Under which number another source lists a player (`SetRosterKnownAs`), of the sides as this step leaves
  // them.
  struct KnownAs {
    std::string source;
    PlayerKey player;
    std::string other; // empty: the entry is taken away
  };
  std::vector<KnownAs> known_as;
};

struct RosterStepResult {
  StepOutcome outcome = StepOutcome::kSaved;
  // The roster as it was saved; as the game holds it where nothing was to do.
  Roster roster;
  // What failed after the roster had its name, a sentence each: the flush of its directory, the refresh of
  // the game's inventory. The roster is saved all the same, and the caller fails.
  std::vector<std::string> failed_after;
};

// One step. Aborted as for a correction, with the roster in the place of the corrections; Cancelled for a
// stop while the lock is waited for or before the save. FailedPrecondition where the other game's players
// have no own side to go to here; whatever the edit refuses (`CopyRosterOwnSide`, `SetRosterKnownAs`) and
// whatever the save refuses of the document. InvalidArgument, by the other game's name, where the tree of
// `copy_from` does not read back as it prints, as a tree that a caller built with arrays deeper than a
// document may hold them does not. The edit is tried before the lock is taken, on the roster as it stands
// then, and made again under the lock, each time with the other game's players as `copy_from` was loaded: a
// step that is refused for its edit leaves a game without private state as it was.
absl::StatusOr<RosterStepResult> RunRosterStep(const RosterStep& step, const StepHow& how);

} // namespace hm::shifts
