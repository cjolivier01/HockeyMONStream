#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a calibration's prompts, before the application claims its game.
//
// A calibration can stop for its operator three times: for the rink's leveling, for the crop, and for the
// review of the ice mask, which is painted. The stitching library asks each where one variable of the
// environment says 1, prints a record that names a directory, and waits there for an answer's file with no
// deadline (ConfigureStitching.cpp: wait_for_rink_leveling_selection, wait_for_crop_selection,
// paint_detected_rink_mask). A desktop sets the variables as its switches say, shows a dialog for each
// record and writes the file. Everything of a prompt is the shared stitcher's and the library's own work, on
// the stitcher's worker, inside a calibration phase: no AMD side takes part, and the source's one wait
// against a clock stands meanwhile (WaitReasons.h).
//
// What is the start-up's to know is the owner. The library answers a leveling and a crop only for a
// calibration that has one: a solve under one of those variables and under no owner ends where the prompt
// would be asked, behind the game's writes ("Interactive rink leveling requires a reserved stitching calibration
// generation", "Interactive cropping requires a reserved calibration generation"). So a launch the start-up
// sees calibrate under a prompt's variable is opened where its calibration has an owner, and refused by name
// before the game is claimed where it has none, whichever of the three variables asks. The AMD launcher
// reserves an owner for every calibration and plays such a launch.
//
// Which calibration has an owner is the application's configurator's to decide, as on NVIDIA, once it holds
// the game (Configurator::complete_configuration: the owner its line names, a pending calibration's own, a
// new one it stages for a forced line of a game that had one, the one its reconciliation of a line's
// reference publishes, the one its claim stages for a first capture whose reference is not the recording's
// beginning, a complete calibration's own where it calibrates again). OwnerOf is that decision on plain
// inputs, and ReadCalibrationOwnership reads the inputs with the library's readers, without a lock.
// docs/gpu-backend-one-application-plan.md, unit 30f.
namespace hm::application::amd {

// The three variables, by the prompt each asks for.
inline constexpr char kLevelingPromptVariable[] = "HSTREAM_RINK_LEVELING_FLOW";
inline constexpr char kCropPromptVariable[] = "HSTREAM_PROJECTION_CROP_FLOW";
inline constexpr char kPaintPromptVariable[] = "HSTREAM_RINK_MASK_PAINT_FLOW";

// Whether a variable's value asks for its prompt: the stitching library takes each for the request where
// its value is exactly `1` (interactive_rink_leveling_requested, rink_mask_review_requested, and the crop's
// own test). Nothing, an empty value and every other text ask for none.
bool PromptVariableAsks(const char* value);

// Which prompts the environment asks for.
struct PromptsAsked {
  bool leveling = false;
  bool crop = false;
  bool paint = false;

  bool Any() const {
    return leveling || crop || paint;
  }
};

// Those of three values, each a variable's or nothing where the variable is not set.
PromptsAsked PromptsTheVariablesAskFor(const char* leveling, const char* crop, const char* paint);
// Those of the process's environment.
PromptsAsked PromptsTheEnvironmentAsksFor();

// What of a launch decides which prompts its calibration is asked.
struct PromptedCalibration {
  // The alignment is made.
  bool solves = false;
  // A rink mask is made.
  bool masks = false;
  // A saved request frames the saved alignment again (a view edit).
  bool reframes = false;
  // The mapping is Hugin's (`stitching.mapping_backend: nona`): the leveling and the crop are asked of no
  // other.
  bool nona = false;
  // The framing crops by the picture's content (`stitching.projection_framing.auto_crop`): such a solve
  // analyzes the ice before it crops, and that analysis is reviewed.
  bool automatic_crop = false;
  // The saved state asks for the review of a view edit (`hstream_ui.stitching_calibration.review_pending`):
  // a reframe asks its leveling and its crop only under it.
  bool review_pending = false;
};

// The prompts a calibration is asked, in the order it asks them.
struct LaunchPrompts {
  // The rink's leveling: `HSTREAM_RINK_LEVELING status=ready directory-hex=HEX`, answered by
  // `.rink-leveling-response` in that directory (`skip`, or `use YAW PITCH ROLL`).
  bool leveling = false;
  // The crop: `HSTREAM_PROJECTION_CROP status=ready directory-hex=HEX`, answered by
  // `.projection-crop-response` (`use AUTO LEFT RIGHT TOP BOTTOM`). None where the solve finds the
  // geometry reviewed already, which nothing knows before the solve.
  bool crop = false;
  // The ice a solve or a reframe finds before it crops by the content:
  // `HSTREAM_RINK_MASK_PAINT status=ready directory-hex=HEX`, answered by `.rink-mask-paint-response`
  // (`keep`, or strokes). An operator who answers the crop with the automatic one is asked it as well.
  bool ice_before_crop = false;
  // The review of the rink mask that is made: the same record and answer, in a directory of the mask's own.
  bool mask = false;

  bool Any() const {
    return leveling || crop || ice_before_crop || mask;
  }
};

// Which prompts a calibration is asked, of what the environment asks for and what the launch makes: the
// leveling and the crop of a solve whose mapping is Hugin's, and of a reframe under the saved review alone;
// the ice before a crop by the content, of a solve or a reframe whose mapping is Hugin's; the mask's review
// wherever a mask is made.
LaunchPrompts PromptsOf(const PromptsAsked& asked, const PromptedCalibration& made);

// Reads what decides it of a resolved launch and of what the start-up sees it make: the mapping and the
// framing's crop from the launch as the configurator resolves it (ProgramLaunch::Restored), with the
// stitching library's readers, and the review's flag from the saved state as the library reads it. A mapping
// or a framing that does not read asks for nothing here: the launch's settings are refused where they are
// read (CalibrationValueDoesNotRead).
PromptedCalibration ReadPromptedCalibration(const ProgramLaunch& launch, const SeenCalibration& seen);

// Who owns the calibration a launch makes, as the application's configurator decides it.
enum class CalibrationOwner {
  // Nobody: the stitcher is given no owner.
  kNone,
  // The one the configurator's reconciliation publishes the calibration under for a line's reference that
  // is another time than the game's: a new one, or the one the line names where the saved calibration is
  // bound to no reference.
  kTheReferenceEdits,
  // The owner the line names (`--clean-expected-invalidation-id`), which is the saved calibration's: the
  // start-up refuses another.
  kTheLines,
  // A new one, which the configurator stages for a forced line of a game whose saved calibration had one.
  kANewOneForAForcedLine,
  // The saved calibration's own, pending: the configurator resumes it.
  kThePendingCalibrations,
  // The saved calibration's own, complete: the configurator's claim takes it where the launch calibrates
  // again.
  kTheCompleteCalibrations,
  // A new one, which the configurator's claim stages for a first capture whose reference is not the
  // recording's beginning and that the game's own settings do not hold.
  kANewOneForItsReference,
};

// What decides it.
struct CalibrationOwnership {
  // The owner and the status of the saved calibration (`hstream_ui.stitching_calibration.invalidation_id`,
  // `.status`); empty where the game saves none.
  std::string saved_owner;
  std::string saved_status;
  // The line names an owner.
  bool line_names_an_owner = false;
  // The line forces the calibration (`--force-reconfigure`).
  bool forced = false;
  // The line names a reference that is another time than the game's.
  bool another_reference = false;
  // The launch makes the alignment: it captures its frames.
  bool solves = false;
  // The game's own settings hold a reference (`stitching.stitch_frame_time`).
  bool saved_reference = false;
  // The launch's reference in nanoseconds, the line's first; nothing where it does not read.
  std::optional<int64_t> reference_ns;
};

// The owner, in the configurator's order: the one a line's other reference is published under; the line's;
// a new one for a forced line of a game that had one; a pending calibration's own; a complete one's own;
// else, for a solve of a game that saves no owner and no reference, a new one where the reference is not
// the recording's beginning; else none. A saved calibration that is neither pending nor complete gives none
// by itself.
CalibrationOwner OwnerOf(const CalibrationOwnership& ownership);

// The owner in a few words, for a test's row: no refusal says them.
const char* Said(CalibrationOwner owner);

// Reads what decides it of a resolved launch, its line and what the start-up sees of its calibration, with
// the readers the configurator has each from. A saved state that does not read is the start-up's reading of
// the calibration to refuse (SeeCalibration), before this is asked: here it gives no owner.
CalibrationOwnership ReadCalibrationOwnership(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// Why a calibration under a prompt's variable is not opened, as the words of a refusal; nothing where no
// variable asks or the calibration has an owner. "calibrating with a prompt and no owner: VARIABLES ask for
// it, and GAME would be calibrated (WHY) under no owner: ..." with what the stitching library would say of
// the first prompt it refuses, where the launch would be asked one it refuses.
std::optional<std::string> PromptWithoutAnOwner(
    const PromptsAsked& asked,
    const LaunchPrompts& prompts,
    CalibrationOwner owner,
    const std::string& game,
    const std::string& why);

// Why a launch that is asked its leveling or its crop, or the ice before a crop by the content, is not opened
// for a tool its solve then runs, as the words of a refusal; nothing where the launch is asked none of the
// three or both tools are found.
//
// An operator answers with a geometry of the operator's own. A crop answered with the automatic one is a crop
// by the picture's content, which Hugin's own nona and enblend render whatever renderer the settings name;
// and angles or a crop the in-process renderer declines go to the same two (HuginProject.cpp, where a staged
// project is rendered). A launch whose own framing crops by the content is rendered by the two whatever its
// operator answers, behind the ice's review where that is asked. A solve that finds one of them missing ends
// there, behind the game's writes and behind its operator's answers. So both are looked for before the game
// is claimed, by the stitching library's rule for a tool (kPromptedTools): "calibrating with a prompt
// without Hugin's tools: ...". The tools every solve of the launch's settings runs are SolveToolMissing's,
// which asks for these two as well where the launch's framing crops by the content.
std::optional<std::string> PromptedToolMissing(const LaunchPrompts& prompts);

// A tool, by the variable that names its program and the name the stitching library looks for it by where
// the variable is not set (HuginProject::ResolveExecutable: the variable, else /usr/bin, else the PATH).
struct NamedTool {
  const char* variable;
  const char* name;
};

// The two tools a prompted launch is asked for.
inline constexpr NamedTool kPromptedTools[] = {{"HM_NONA", "nona"}, {"HM_ENBLEND", "enblend"}};

// Why the first of `tools` that is not found is not: `refused`, the library's words for the tool, and
// `why` behind them; "REFUSED a tool cannot be looked for: ..." where the look itself fails, at a directory
// of the PATH that cannot be searched; nothing where each is found.
std::optional<std::string> ToolNotFound(
    const std::vector<NamedTool>& tools,
    const std::string& refused,
    const std::string& why);

// What the start-up asks of a resolved launch it sees calibrate, under the environment's variables: the
// owner's refusal, of what the launch makes and who owns it, and then the tools'. Nothing where the start-up
// sees no calibration: a line that plays is asked for no prompt, whatever the variables say, because no
// calibration runs. (A desktop sets the crop's variable on its lines while the crop's switch is on.) What the
// start-up cannot see it cannot refuse: a game it reads as complete and only the configurator finds stale
// is calibrated once the game is claimed, under the saved calibration's owner where it has one and under
// none where it has not, and under none a solve ends at the leveling or the crop it may not ask.
std::optional<std::string> PromptedCalibrationNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

} // namespace hm::application::amd
