#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up reads of a launch's scoreboard before the application claims its game. Nothing here
// writes anything, takes a lock or starts a program.
//
// A scoreboard asks no seam: the application's own lines give the shared cropper and stitcher what they
// need, and the cropper opens the selector itself, at the first picture of a launch that draws or reads a
// board without corners and when a running game asks for it. What is the start-up's is the rule of units 24
// to 30a: a launch that would end behind the claim for something its own settings and environment show is
// refused before it. For a scoreboard that is a launch that would end at its first picture:
// - a layout in use on a game without corners with nobody to ask (`HM_NO_SCOREBOARD=1`, or a detached run,
//   `HSTREAM_PROGRAM_BATCH=1`): the cropper ends that run where it would ask, in its own sentence;
// - a page the selector cannot serve: a bind host it turns down (`HM_SCOREBOARD_BIND_HOST`, with
//   `HM_SCOREBOARD_ALLOW_REMOTE` and `HM_SCOREBOARD_PUBLIC_HOST`), in the selector's sentences.
// Everything else of a selection is played, but for an exported job behind a calibration (below): an
// attended launch opens the page; with nobody to ask and no
// layout the cropper saves the four zeros that switch the scoreboard off (`HM_NO_SCOREBOARD=1`) or asks
// nobody and saves nothing (a detached run). The page behind a calibration is played into the sink that
// discards, under a preview, beside an archive and into archives alone: where the calibration is
// made in passes of their own the page is the playing graph's, and where the line's own graph calibrates
// the application makes that graph again and the page is the cropper's of the graph that replaces it, or,
// from the recording's beginning and not paced, keeps it, and that graph's own cropper asks. Behind a turn
// of the saved output (unit 30c) the page is played on the same sets of sinks: the turned output's rink mask
// is made first, in passes or in the line's own graph, and the page is the playing graph's. Two pages stay
// refused by name, because no launch has played either: the page behind a calibration in a managed run, but
// under a preview behind a calibration made in passes, which the window's first Play of a new game is and
// unit 30n's launches of the window's line play, and which a turn's mask of a selected time is too: the
// desktop's Play with an export on behind a Rotation control that was moved, which the scoreboard's case
// turn_page_managed plays through the finalizer. The desktop's Play into archives alone is a managed run
// too and stays refused, as does a managed run that calibrates in the graph it asks for; and, where the
// launch writes an archive or shows a preview, the page of a
// graph the application keeps (unit 30m), which is played into the sink that discards alone. A kept
// graph's outputs are that graph's own since unit 30m, and until then unit 30b's question of such a graph
// refused these launches ahead of this one. The layout's variable on a kept graph is refused by name where
// the launch writes an archive or is a managed run, and where it turns the saved output there, and is
// otherwise kept under a preview alone (LayoutFrameNotKept). One
// launch that asks nobody is refused too: an exported job whose board is drawn and would have no corners
// behind a calibration, run detached or with prompts disabled (unit 31j plays both of a game that plays, and
// no job behind a calibration).
//
// A new alignment that is made in the graph the launch asks for (a rink mask of the first frame), over four
// real corners of the launch's settings, the game's own or a lower layer's, is refused by name unless the
// application's configurator takes the saved output out of its document first. The start-up sees a solve,
// which retires the game's corners when it publishes, and would read the launch as one that asks at its
// first picture. The configurator hands the cropper of that graph the corners of the document it has
// loaded, and the graph made again is built from the same document: what decides is what the configurator
// has taken out of it by then. By its code it does so in four places, and
// SeenCalibration::retires_the_saved_output_first (CalibrationLaunch.h) says so of three:
//   - the clean of a forced line, made unless the line names an owner under which the calibration is
//     pending with its files marked as removed already;
//   - the cleanup of a calibration that is pending under its owner with its files not yet removed;
//   - its canvas check, which asks for a new generation where a file of the alignment is missing and one
//     of the six mapping files is left.
// Those three are opened, and a launch of each has shown its one page, of a game under a saved owner with
// four real corners and a rink mask of the first frame: the cropper of the graph made again asked. The
// fourth is the configurator's rotation rule, which it asks of every launch that may calibrate: for a
// launch at another rotation than the saved output's it takes the output's name and the corners out of
// its document. Nothing is opened by that rule here: no launch has played a new alignment that also turns
// over four real corners, and it is refused with the forms below that no launch has played. A new
// alignment that is made in passes (a rink mask of a selected time) is opened as it was, whatever the
// game's files: the graph that plays is configured behind the solve, and a launch of a game without its
// six mapping files has shown its page too. The forced line is one that is typed with no owner. The desktop's
// Restart Stage is another line: forced under the owner the window has just published the game pending
// under, with its files marked as removed, which is the form excepted above, and it resolves no corners,
// because the shared planner, the window and the window's cleanup each write them null before it launches
// (corners a hand's edit left under an alias of the cropper's key survive those writes).
// Every other new alignment in the launch's own graph over four real corners is refused. One is shown
// (ScoreboardLine::shown_to_keep_the_saved_output): a game whose calibration is saved as complete under an
// owner with none of its six mapping files left, launched at the game's own reference and the saved maps'
// own canvas width, where the configurator cleans for no forcing word and no pending owner, the launch
// does not turn and its canvas check asks nothing. The cropper of the line's own graph, and of the graph
// made again, asked nobody, and each loaded the corners of the output the launch replaced; with corners
// outside the new output the launch ended at its first picture with its alignment committed. Of that form
// the refusal says that the cropper "is handed" the corners. The others are refused because no launch has
// played them, whatever the configurator's code would make of each, and of them the refusal says that the
// cropper "may be handed" the corners and that no launch has played such an alignment: a game without saved
// cameras; a line whose reference is another time than the calibration's; a calibration pending from a
// stage with its files marked as removed, or under no owner; a calibration pending under its owner that
// also lacks every mapping file; a saved status that is neither pending nor complete; saved maps of another
// canvas width; a game that saves no state, or no owner, without its mapping files; a forced line that
// names the owner of a calibration pending with its files marked as removed; and a new alignment on a
// launch that also turns the saved output, which by the code is the fourth place above. The AMD launcher
// removes what depends on the alignment first, solves and asks, which its launch of the game without its
// mapping files has shown. The scoreboard's case alignment_over_corners
// (AmdScoreboardCases.py) plays the four that are opened and holds the refused one, by either program.
// The configurator's statements this goes by are listed below (kSavedOutputRetiredFirstStatements) and
// held to its source; the library's canvas check, which asks for a new generation only while a mapping
// file is left, is held by no test, as for SolveCannotReplaceTheSavedOutput.
//
// The board's own drawing and reading are not the only readers of those corners: the configurator writes
// them into the cropper's section whatever the board's use. Two more take them from there, and each is
// refused by name under the same rule of what the configurator takes out first, in the words the same two
// have behind a view framed again in the launch's own graph (CalibrationLaunch.h, CornersOfTheViewReplaced)
// but for what is made:
//   - the cropper's picture for the layout's editor, on Program's line, where the scoreboard layout's
//     variable is a request (the desktop sets it for every launch) and the board is neither drawn nor read:
//     a pause of the process would keep the picture inside the old corners, on the new output ("the picture
//     a paused run keeps for the scoreboard's layout behind a new alignment made in the launch's own graph:
//     ..."). The application without this refusal keeps that picture: a launch has shown it behind a new
//     alignment with the graph made again (the plan's section for unit 30d), as one has behind a view framed
//     again in a graph the application keeps (unit 30m's second part).
//   - the stitcher's untoned region, on either line, where a reading layout is in use, the board is read in
//     the panorama and the stitch is in high bit depth: the configurator gives the stitcher the same
//     corners, to leave untoned for the reader (Configurator::configure_source_bit_depth), and the stitcher
//     keeps that region for the rotation the corners were given under, not for the output they were chosen
//     on ("leaving the corners of the output a launch replaces untoned on the output it makes: ..."). By
//     reading: no launch has shown the region. On Program's line a launch with a reading layout reads its
//     board, and the sentence of a board in use is said first; the panorama's line, which has no cropper and
//     whose stitcher is given the corners all the same, comes to this one. An eight-bit stitch tones in the
//     cropper, behind the reader, and goes on; a depth the start-up cannot read before the claim is asked as
//     ten bits is, and the sentence then says that the stitcher is given the corners "where the stitch is of
//     ten bits". The layout's variable alone gives the stitcher nothing at the launch
//     (Configurator::stitcher_leaves_scoreboard_untoned is a reading layout in use and the flag the
//     variable also sets).
// Each of the three sentences says "is handed" or "is given" of the one form a launch has shown, and "may be
// handed" or "may be given", with "no launch has played such an alignment over four real corners", of
// every other.
// Four real corners are read, for the board in use and for these two, by the corners' place alone
// (ResolvesRealCorners), whatever else of the board resolves; with the board's own camera there are none.
//
// Not asked: what the cropper refuses where it builds a board drawn at saved corners, at its first picture
// (PlayCropperPriv::RenderScoreboard). The two sizes, scaled, are the launcher's resolver's too, and the
// start-up asks them through it. Behind them the scoreboard's own class adjusts one side to the corners'
// aspect in its constructor and refuses a side under two pixels ("Cannot build the scoreboard perspective
// transform: Invalid aspect-adjusted scoreboard height", or "... width"), the cropper refuses an adjusted
// board larger than Program's picture ("Aspect-adjusted scoreboard must fit within the output"), and where
// the generated graphic is shown beside the board the library's plan is made against the stitched
// picture's size. A launch one of those refuses ends at its first picture with the game claimed. The
// library has no function made for asking the first two, and the stitched picture's size is not known
// before the claim; the AMD launcher's default runner asks its plan at its launch. The plan of the board's
// own camera, which is made from the camera's region and Program's size alone, is asked
// (ScoreboardCameraLaunch.h, CameraPlanNotMade).
//
// The cropper's and the selector's tests are written here a second time. The selector's stand, each once,
// in ScoreboardSelector.cpp: kSelectorFirstPictureStatements names them, and amd_scoreboard_launch_test
// holds each to standing once there, so that a change of a listed statement, here or there, is seen; a
// statement added beside one is not: the list holds what it names. The cropper's
// (PlayCropperPriv::EnsureScoreboardPerspectiveConfigured, where a picture has no corners: the two
// variables, each at exactly `1`; a run that has a reader ends there in the cropper's sentence; a detached
// run asks nobody; then the selector is asked) are held by no test: the cropper's package gives a test of
// another package no source to read. A change of those statements of the cropper is made here in the same
// change, and the scoreboard's cases show the cropper's own answer by a launch.
//
// The picture a paused run keeps for the layout's editor (`HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR`): with the
// variable the application pauses its pipeline at a pause of the process and keeps the board of the frame
// its preview presents. A launch is opened with it where its value is an absolute path of a directory, on a
// line the start-up sees play and on one it sees calibrate (the desktop sets the variable for
// every native launch, a new game's among them), a launch that frames a saved alignment again among the
// latter (unit 30g's second part plays its cases with the variable, as the desktop sets it). A launch that
// turns the saved output is opened with it too, Program's line, which makes its mask again, as the
// panorama's, which makes none: the desktop's Play with its Rotation control moved is such a launch. A
// turn retires the game's corners, so on Program's line a pause behind it keeps a description that says the
// corners are to be selected, and no picture, until they are chosen on the turned output; where the game's
// board is its own camera the pause keeps the camera's, as on any line (unit 31i). Any other value of the
// variable is
// refused, though the application takes one that does not begin with `/` for no request at all.
//
// The directory the readings' timeline is written to is the configurator's to resolve once the game is
// claimed, for a launch that reads a board and for one the editor may give a layout: it is asked here first,
// with the configurator's own two functions.
//
// The board's own camera is read by ScoreboardCameraLaunch.h (unit 31i): it needs no corners and asks no
// page, and what would end its launch behind the claim is asked there. The panorama's line, which draws and
// reads no board, is opened with the camera's switch on.
// docs/gpu-backend-one-application-plan.md, unit 30d.
namespace hm::application::amd {

// What a resolved Program launch does with a scoreboard, by the AMD launcher's own resolvers
// (hm::scoreboard::ResolveReadingSettings, hm::program::ResolveProgramScoreboardConfig for the shared
// cropper, hm::program::ProgramScoreboardUnselected).
struct ScoreboardUse {
  // The board's own camera supplies the picture (`rink.scoreboard.camera.enabled`): it needs no corners.
  bool camera = false;
  // A reading layout is in use, whatever the corners.
  bool read = false;
  // The launch draws or reads a board, and its cropper finds no corners for it: the cropper asks at its
  // first picture. The configurator hands the cropper the corners the launch resolves where they are four
  // points that are not all nought, the game's or a layer's. For anything else, a null and the four zeros
  // among it, whichever layer it is of, it hands none, and a cropper without corners reads the game's own
  // file at its first picture: four points there are drawn at, the four zeros there switch the board off,
  // and a file with neither is asked for. So a launch asks where it resolves no four points that are not
  // all nought and the game's own file holds none: a null by a layer over a game with corners asks nobody,
  // and the zeros by a layer over a game without corners ask.
  bool unselected = false;
};

// The use of a resolved launch; an error, in the launcher's words, where a resolver refuses its settings:
// the readings', Program's size, which the board's placement is resolved against, and the board's own.
absl::StatusOr<ScoreboardUse> ReadScoreboardUse(const ProgramLaunch& launch);

// Whether the game's own file holds corners as the cropper reads them there
// (PlayCropperPriv::LoadScoreboardPerspectiveFromConfig): `rink.scoreboard.perspective_polygon` a sequence
// of four, the four zeros among them.
bool GameHoldsCorners(const ProgramLaunch& launch);

// Whether the launch's settings resolve four points of its scoreboard that are not all nought, the game's
// own or a layer's, WHATEVER THE BOARD'S USE AND WHATEVER ELSE OF THE BOARD RESOLVES: the one reader of "the
// launch resolves four real points". The configurator writes such corners into the cropper's section of
// every graph it configures from the launch's document, with no look at the board's switch or at the output
// the game names (Configurator::apply_scoreboard_perspective), and the stitcher is given them from there, to
// leave untoned, where a reading layout is in use and the stitch is ten-bit, on the panorama's line too
// (Configurator::configure_source_bit_depth). They are corners of the stitched output the game had when
// they were chosen.
//
// The launcher's resolver of a board is not asked for it: that resolver answers nothing of a board that is
// neither drawn nor read unless it is asked as for the layout's capture, and it refuses, behind its reading
// of the corners, four real points of a game that names no saved output (`rink.stitched_output_generation`)
// and a filter, a scale or a position it does not take. On Program's line Program's admission says such a
// refusal of a board in use (ProgramLaunch.h); of a board that is off, and on the panorama's line, nothing
// does. Every sentence that refuses a launch for such corners goes by this reader, the two of a board in use
// among them (behind a view framed again and behind a new alignment, in the launch's own graph), which went
// by a member of the use that needed that resolver's answer until unit 30d's fourth part. So this reads
// the corners' place itself, by that resolver's selection (hm::program::ResolveProgramScoreboardConfig): the
// canonical key `rink.scoreboard.perspective_polygon`, then the cropper's own `scoreboard-perspective-polygon`,
// typed or in one of its two groups, under either spelling; the highest layer's, and within one layer the
// last of that order. Real is four [x, y] points, or the cropper's text of eight numbers, that are not all
// nought. False for a null, for the four zeros and for a value that is neither form, and false where the
// board's own camera supplies the picture (`rink.scoreboard.camera.enabled`), which needs no corners of the
// panorama. amd_scoreboard_launch_test holds it to the resolver on every document the resolver resolves.
bool ResolvesRealCorners(const ProgramLaunch& launch);

// Whether a reading layout is in use (`rink.scoreboard.readings`: a layout's name that is not empty), as
// ScoreboardUse::read says it, asked where the board's other settings need not resolve. False where the
// reading settings do not resolve.
bool ReadsWithALayout(const ProgramLaunch& launch);

// The corners a launch's own layer names, for a launch that makes a new stitched output: the key that names
// them, the cropper's own or the canonical one, where the line's options or overlay name four points that
// are not all nought; nothing where they name none. A new alignment, a turn of the saved output and a view
// framed again write the game's own file: the canonical key null and the cropper's key gone. The
// configurator hands a cropper the corners of the highest layer that names them
// (Configurator::apply_scoreboard_perspective): the cropper's own key where its layer is at least the
// canonical key's, else the canonical key's four points. The game's null stands over everything the
// account's settings name, under either key, and not over the launch's own layer: its overlay, since a
// comma ends an option's value. Such corners are of no stitched output the launch makes, and what the
// application does with them goes by the graph the calibration is made in. Behind passes of their own the
// graph that plays is configured from the layers read again (PipelineApplication::replace_stage_contexts):
// its cropper is handed the line's corners, nobody is asked, and the board is drawn at them. Where the
// graph the line asks for calibrates, a new game's cropper has them from the start; and where the
// configurator itself retires the game's corners for that graph (a forced launch, a stale game, another
// rotation than the saved mask's), it takes both keys out of the document it has loaded, the line's among
// them (remove_rotation_dependent_rink_cache_keys), and that launch's cropper asks. The start-up tells
// none of those apart: a launch that makes a new output names no corners of its own. The reading goes by
// the layer that names the key: the points are not compared with the game's, and the game's own four, named
// again by the launch's overlay, are the line's. The cropper's key holds the corners as text, eight numbers
// between commas (scoreboard/ScoreboardPolygon.h); the canonical key holds four pairs.
std::optional<std::string> CornersTheLaunchNames(const ProgramLaunch& launch);

// The words of the refusal for such corners, one wording for whatever makes the new output: `leaves` names
// it as what leaves the output ("a new alignment", "a turn", "a view edit"), `key` is the key that names the
// corners, `retiring` what retires the game's own ("the new alignment"), and `why` what the start-up saw of
// it, where it says.
std::string DrawnAtCornersOfTheOutputLeft(
    const std::string& leaves,
    const std::string& key,
    const std::string& retiring,
    const std::string& game,
    const std::string& why = {});

// What the application's configurator reads of the camera's settings on every line, whatever the launch
// does with a board (Configurator::apply_scoreboard_perspective, for every pipeline that has the cropper's
// section): `rink.scoreboard.camera` a map whose `enabled` is a scalar, read as a boolean; and, where the
// layout's variable asks for a paused run's picture (`editor`: PausedLayoutFrame::Requested),
// `preview_max_dimension` read as a whole number. The two reads stand in no handler there: a value that
// does not read ends the process with the game claimed. Why such a launch is not opened, as the words of a
// refusal; nothing where the three read.
std::optional<std::string> CameraSettingsNotRead(const ProgramLaunch& launch, bool editor);

// The configurator's statements that CameraSettingsNotRead writes a second time, as they stand in
// configurator.cpp.
inline constexpr const char* kCameraSettingsStatements[] = {
    "if (!camera || !camera->IsMap() || !(*camera)[\"enabled\"].IsScalar())",
    "return absl::InvalidArgumentError(\"Effective baseline is missing rink.scoreboard.camera.enabled\");",
    "(*camera)[\"preview_max_dimension\"].as<int>();",
    "if ((*camera)[\"enabled\"].as<bool>()) {",
};

// The configurator's statements that the refusal of a new alignment over corners the cropper is handed goes
// by, as they stand in configurator.cpp: where it takes the saved output out of its document before it
// hands the cropper the document's corners (the owner a forced line reserves, the mark that says the files
// are removed already, the clean of a pending owner and of a forced line, the keys either takes out; the
// canvas check, which stands behind them, and what it asks the library), and the hand-over itself.
// SeenCalibration::retires_the_saved_output_first (CalibrationLaunch.h) says the same of a launch before the
// claim. amd_scoreboard_launch_test holds each to standing once, so that a change of a listed statement,
// here or there, is seen; a statement added beside one is not.
inline constexpr const char* kSavedOutputRetiredFirstStatements[] = {
    "if (force && !clean_requested && may_calibrate && clean_expected_invalidation_id.empty() && "
    "!previous_owner.empty()) {",
    "resume_pending_invalidation ? loaded_invalidation_id : clean_expected_invalidation_id;",
    "stitching_artifacts_precleaned = current_artifacts_invalidated;",
    "const bool auto_clean_pending_invalidation = may_calibrate && loaded_status == \"pending\" &&",
    "!effective_invalidation_id.empty() && !stitching_artifacts_precleaned && !reframe_requested;",
    "clean_requested || auto_clean_pending_invalidation || (force && !stitching_artifacts_precleaned);",
    "if (has_cleanup_owner && should_clean_stitching) {",
    "remove_control_point_dependent_stitching_cache_keys(config_);",
    "remove_cleanable_stitching_cache_keys(config_);",
    "if (may_calibrate && !reframe_requested) {",
    "HM_RETURN_IF_ERROR(invalidate_canvas_dependent_cache_if_needed(game_dir));",
    "regeneration_check, stitching::lock_canvas_regeneration_check(game_dir.string(), max_output_width));",
    "if (!regeneration_check.requires_regeneration) {",
    "HM_RETURN_IF_ERROR(apply_scoreboard_perspective(pipeline));",
};

// The configurator's statements that the refusal of a new alignment over corners the stitcher is given goes
// by, as they stand in configurator.cpp: a reading layout in use, the flag of a high-bit stitch that reads
// its board in the panorama, and the corners of the cropper's section given to the stitcher.
inline constexpr const char* kStitcherGivenCornersStatements[] = {
    "scoreboard_readings_enabled_ = !readings->profile.empty();",
    "if (high_bit_depth && (scoreboard_readings_enabled_ || scoreboard::PausedLayoutFrame::Requested())) {",
    "stitcher_leaves_scoreboard_untoned_ = !(camera && camera->IsMap() && "
    "(*camera)[\"enabled\"].as<bool>(false));",
    "if (stitcher_leaves_scoreboard_untoned())",
    "ungraded_corners = launch_scoreboard_corners(cropper);",
    "stitcher[\"private-properties\"][ungraded_key] = ungraded_corners;",
};

// And the one of configurator.h that makes it a reading layout in use: the layout's variable sets the flag
// and gives the stitcher nothing at the launch.
inline constexpr const char* kStitcherLeavesUntonedStatements[] = {
    "return scoreboard_readings_enabled_ && stitcher_leaves_scoreboard_untoned_;",
};

// The same launch without the corners it has, as a new alignment or a turn of the stitched output leaves
// it: the configurator retires the corners a game has saved with the output they were chosen on, and the
// Program that follows asks for them at its first picture. The document is the launch's with the corners'
// canonical key and the cropper's own taken out, a copy: the launch's own is left as it was.
absl::StatusOr<ScoreboardUse> ReadScoreboardUseWithoutCorners(const ProgramLaunch& launch);
hm::config::ProgramConfiguration WithoutCorners(const ProgramLaunch& launch);

// Who answers a selection and where its page is served: the environment as the cropper and the selector
// read it.
struct SelectorEnvironment {
  // `HM_NO_SCOREBOARD` is `1`: nobody is asked at a first picture.
  bool prompts_disabled = false;
  // `HSTREAM_PROGRAM_BATCH` is `1`: a detached run.
  bool detached = false;
  // `HM_SCOREBOARD_BIND_HOST`, `HM_SCOREBOARD_ALLOW_REMOTE` and `HM_SCOREBOARD_PUBLIC_HOST`, each as it is
  // set; nothing where it is not.
  std::optional<std::string> bind_host, allow_remote, public_host;
};
SelectorEnvironment ReadSelectorEnvironment();

// What a run does at the first picture of a launch that draws or reads a board at corners nobody has chosen.
enum class FirstPicture {
  // The selector's page opens, and the run waits for its operator.
  kAsks,
  // Nobody is asked: the four zeros that switch the scoreboard off are saved, and the run plays on.
  kSavesTheZeros,
  // Nobody is asked and nothing is saved: a detached run plays on without a scoreboard.
  kAsksNobody,
  // The run ends there, with `sentence`: the cropper's or the selector's own.
  kEnds,
};
struct FirstPictureAnswer {
  FirstPicture does = FirstPicture::kAsks;
  std::string sentence;
};
// `read`: a reading layout is in use.
FirstPictureAnswer AtTheFirstPicture(bool read, const SelectorEnvironment& environment);

// The selector's statements that AtTheFirstPicture writes a second time, as they stand in
// ScoreboardSelector.cpp.
inline constexpr const char* kSelectorFirstPictureStatements[] = {
    "if (const char* disabled = std::getenv(\"HM_NO_SCOREBOARD\");",
    "!explicit_request && disabled != nullptr && std::string(disabled) == \"1\") {",
    "return Save(game_dir, {});",
    "if (const char* configured = std::getenv(\"HM_SCOREBOARD_BIND_HOST\"); configured != nullptr && *configured "
    "!= '\\0') {",
    "if (bind_host != \"127.0.0.1\" && bind_host != \"0.0.0.0\") {",
    "return absl::InvalidArgumentError(\"HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0\");",
    "if (bind_host != \"127.0.0.1\") {",
    "const char* allow = std::getenv(\"HM_SCOREBOARD_ALLOW_REMOTE\");",
    "if (allow == nullptr || std::string(allow) != \"1\") {",
    "return absl::PermissionDeniedError(\"Non-loopback scoreboard binding requires "
    "HM_SCOREBOARD_ALLOW_REMOTE=1\");",
    "if (bind_host == \"0.0.0.0\") {",
    "const char* configured_public_host = std::getenv(\"HM_SCOREBOARD_PUBLIC_HOST\");",
    "if (configured_public_host == nullptr || !valid_public_host(configured_public_host)) {",
    "\"Remote scoreboard binding requires a valid, non-loopback HM_SCOREBOARD_PUBLIC_HOST hostname or IPv4 "
    "address\");",
    "if (host.empty() || host.size() > 253 || host == \"0.0.0.0\" || host == \"127.0.0.1\" || host == "
    "\"localhost\" ||",
    "host.front() == '.' || host.back() == '.') {",
    "if (label_length == 0 || label_length > 63 || label_starts_with_hyphen || previous == '-')",
    "} else if (std::isalnum(character) || character == '-') {",
    "label_starts_with_hyphen = character == '-';",
    "return label_length > 0 && label_length <= 63 && !label_starts_with_hyphen && previous != '-';",
};

// Why a launch is not opened for what it would do at its first picture, as the words of a refusal; nothing
// where its board has corners, where it draws and reads none, and where the selector opens, saves the zeros
// or asks nobody. "a launch that would end at its first picture: ..." with the game, and the cropper's or
// the selector's sentence.
std::optional<std::string> FirstPictureEndsTheLaunch(
    const ScoreboardUse& use,
    const SelectorEnvironment& environment,
    const std::string& game);

// The layout's variable as it is set: its value, or nothing where it is not set.
std::optional<std::string> ReadLayoutFrameVariable();

// Why a launch with the layout's variable is not opened, as the words of a refusal; nothing where the
// variable is not set, and nothing where its value is an absolute path of a directory. A launch that frames
// a saved alignment again (unit 30g) and one that turns the saved output (unit 30c) are asked nothing more
// here. (One launch that frames a view again is refused the variable before this is asked: Program's line
// that frames the view in the graph it asks for over four real corners, whose cropper would keep the picture
// inside the corners of the view the launch replaces. CalibrationLaunch.h, CornersOfTheViewReplaced.)
// `kept_archived_or_managed`: the start-up sees the launch calibrate in a graph the application keeps, with
// an archive on the line or in a managed run (unit 30m, ScoreboardLine::kept_archived_or_managed): refused in
// a sentence of its own. Under the variable a pause of the process asks each pipeline that plays to wait
// before the process is stopped (PipelineApp.cpp). A kept graph plays before its first picture, because no
// sink of the sinks' bin waits for one (ArchiveSinks.h), and the pause is the pipeline's while the graph
// still calibrates: the second part of unit 30m plays that pause and the one in the playback behind it,
// under the stitched monitor and under Program's preview. With an archive on the line, or in a managed run,
// the pause would be the pipeline's the same way, and no launch has paused such a graph: the variable stays
// refused there until one has. Where the line's own graph calibrates and is made again, and behind a
// calibration's passes, the variable is kept, as into the sink that discards.
// `kept_turned_under_a_preview`: the start-up sees the launch turn the saved output in a graph the
// application keeps, with an archive or a preview on it (ScoreboardLine::kept_under_outputs and turns
// together): Program's line, or the panorama's with its mask, at another rotation where
// the mask is of the first frame, and the panorama alone at another rotation with a completion asked.
// Refused in a sentence of its own, which is reached under a preview alone, the one before it answering an
// archive and a managed run. The launches that play the variable on a turn (unit 30d's third change) turn
// where the mask is made in passes or none is made, and the launches that pause a kept graph (unit 30m's
// second part) solve or make a mask alone: no launch has paused a kept graph that turns.
// `kept_alignment_over_corners`: the start-up sees the launch make its alignment in a graph the application
// keeps, under a preview, and the launch's settings resolve four real corners of its scoreboard
// (ResolvesRealCorners). The cropper and the stitcher of that graph may be handed corners of the output the
// launch replaces: the configurator does not take the saved output out of its document before every new
// alignment, and which it does is not asked here. Refused in a sentence of its own: the launches that pause a
// kept graph behind a new alignment are of games that hold no corners. The desktop's Restart Stage of a game
// whose corners were chosen is one of them: the window takes the corners out of the game's file before it
// launches (unit 30d's fourth part; the window's calibrating case kept_restart_corners). A calibration that
// makes a rink mask alone keeps its output and its corners, and is not this.
std::optional<std::string> LayoutFrameNotKept(
    const std::optional<std::string>& variable,
    bool kept_archived_or_managed = false,
    bool kept_turned_under_a_preview = false,
    bool kept_alignment_over_corners = false);

// Why the directory a launch's readings' timeline is written to does not resolve, as the words of a
// refusal; nothing where it resolves and where the launch keeps none. The configurator resolves it once the
// game is claimed, on either line, for a launch whose settings have a reading layout in use and for one the
// layout's editor may give a layout (`editor`: PausedLayoutFrame::Requested), where
// `rink.scoreboard.readings.record` is on: hm::user_config::output_root of the launch's document, and
// hm::game_storage::ConfineWorkDirectory of that root's directory for the game, or of a managed run's
// working directory. Both are asked here, the second only of a game that has its state directory: for a
// game without one it would make it. Nothing where the reading settings do not resolve: that refusal is the
// caller's to say, in the words of its line.
std::optional<std::string> TimelineDirectoryNotResolved(const ProgramLaunch& launch, bool editor);

// The configurator's statements that TimelineDirectoryNotResolved writes a second time, as they stand in
// configurator.cpp.
inline constexpr const char* kTimelineDirectoryStatements[] = {
    "const bool editor = scoreboard::PausedLayoutFrame::Requested();",
    "if ((scoreboard_readings_enabled_ || editor) && readings->record_timeline && !game_id_.empty()) {",
    "resolved_game_dir(), managed_work.empty() ? (*root / game_id_).string() : managed_work.string()));",
};

// What a line asks of a scoreboard beside its settings.
struct ScoreboardLine {
  // The line is the panorama's: a stitched playback has no cropper, draws no board and opens no selector.
  bool calibration_only = false;
  // The start-up sees the launch calibrate.
  bool calibrates = false;
  // The start-up sees the launch make its alignment, frame it again (unit 30g) or turn the saved output
  // (unit 30c): the corners the game has saved are retired with the output they were chosen on, and the
  // launch is asked as one without them.
  bool retires_corners = false;
  // The launch is a managed run's: its environment names a manifest. Under a manifest the selector's page
  // behind a calibration is played under a preview, behind a calibration made in passes (unit 30n), a turn
  // of the saved output whose rink mask is of a selected time among them, and on no other launch.
  bool managed = false;
  // The line has the render sink: a preview, with a channel shown or none.
  bool preview = false;
  // The start-up sees the launch calibrate in passes of their own (a rink mask of a selected time: the
  // alignment, or a view framed again, in passes ahead of the mask's), and not in the graph the line asks
  // for.
  bool in_passes = false;
  // The start-up sees the launch turn the saved output (unit 30c), whatever else it does: Program's line,
  // which makes the mask again for the turned output, and the panorama's, which makes none.
  bool turns = false;
  // The board's own camera's three (unit 31i, ScoreboardCameraLaunch.h). The launch writes an archive or
  // shows a preview: a camera behind a calibration is refused there in the sentence of a calibration under
  // outputs.
  bool outputs = false;
  // Where the launch plays from, in nanoseconds, where the line names it (`--start-time`): a camera's
  // recording has to reach it.
  std::optional<uint64_t> start_ns;
  // The start-up sees the launch frame a saved alignment again (unit 30g): no launch has played a camera
  // behind a view edit.
  bool reframes = false;
  // The start-up sees the launch make its alignment: a new game's, a forced line's, a pending calibration's,
  // one whose files are short. The layout's variable is asked by it on a kept graph under a preview, where
  // the launch's settings hold four real corners (unit 30m's second part, LayoutFrameNotKept).
  bool solves = false;
  // The start-up sees the launch calibrate in the graph it asks for, which the application keeps and goes
  // on playing in (CalibrationLaunch.h, TheCalibrationKeepsItsGraph), and the launch writes an archive or
  // shows a preview. The outputs of such a graph are that graph's own since unit 30m, and the launches that
  // showed it draw and read no board: the selector's page at a kept graph's first picture under an output
  // no launch has played, and it is refused by name here.
  bool kept_under_outputs = false;
  // The line holds the job's flag (`--encode-job`, JobLaunch.h). No launch with the flag has played a first
  // picture without corners behind a calibration, whoever is or is not there to ask.
  bool job = false;
  // A kept graph with an archive on the line, the stitched-only job's among them, or under a preview in a
  // managed run: the layout's variable there is refused by name (LayoutFrameNotKept). Under a preview alone
  // the variable is kept on a kept graph (unit 30m's second part).
  bool kept_archived_or_managed = false;
  // The start-up sees the launch make its alignment in the graph it asks for, and in no pass of its own
  // (CalibrationLaunch.h, SeenCalibration::solves and in_its_own_graph): the cropper of that graph is
  // handed, at the launch, the corners the configurator's document holds then.
  bool solves_in_its_own_graph = false;
  // The configurator takes the saved output out of its document ahead of that alignment, the corners with
  // it (SeenCalibration::retires_the_saved_output_first): the cropper is handed none, and asks.
  bool retires_the_saved_output_first = false;
  // Why the launch calibrates, in the start-up's few words (SeenCalibration::why): said in that refusal.
  std::string why;
  // The launch is of the one form a launch has shown to hand the cropper the corners of the output it
  // replaces (SeenCalibration::shown_to_keep_the_saved_output): the refusals over such corners say "is
  // handed" of it. Of every other form they say that the corners may be handed and that no launch has played
  // one: for some of those the configurator's code takes the saved output out first.
  bool shown_to_keep_the_saved_output = false;
};

// Why a resolved launch of either playback line is not opened for its scoreboard, as the words of a
// refusal; nothing where it is. Program's line, in this order: what the launcher's resolvers refuse of the
// scoreboard's settings, the board's own camera's among them, in the launcher's words ("a Program launch
// the AMD launcher refuses: ..."); what would end a launch whose board is its own camera behind the claim,
// and a camera no launch has played (ScoreboardCameraLaunch.h, ScoreboardCameraNotOpened); corners the
// launch's own layer names on a launch
// that makes its alignment or turns the saved output ("drawing a scoreboard at corners of the output a new
// alignment leaves: ...", "... a turn leaves: ..."), which nothing holds to the output the launch makes
// (CornersTheLaunchNames); a new alignment made in the graph the launch asks for over four real corners of
// the launch's settings, the game's own or a lower layer's ("selecting the scoreboard's corners behind a
// new alignment made in the launch's own graph: ..."), whose cropper is handed them at the launch and asks
// nobody; the same alignment over those corners with the board neither drawn nor read, where the layout's
// variable is a request ("the picture a paused run keeps for the scoreboard's layout behind a new alignment
// made in the launch's own graph: ...") or a reading layout is in use and the stitcher is given them to
// leave untoned ("leaving the corners of the output a launch replaces untoned on the output it makes:
// ..."); a launch that would end at its first picture, a board read with a layout with
// nobody to ask among them; an exported job whose board is drawn and has no corners behind a calibration,
// run detached or with prompts disabled ("an encode job whose scoreboard has no corners behind a
// calibration, with nobody to ask (--encode-job with VARIABLE=1): ..."), which no launch with the job's flag
// has played; that sentence and the managed run's below say "behind a turn of the saved output" and "once the
// turned output's rink mask is made" of a launch that turns, which makes that mask and calibrates nothing
// else; the selector's page behind
// a calibration that is made in a graph the application keeps, where the launch writes an archive or shows a
// preview ("selecting the scoreboard's corners behind a calibration made in a graph the application keeps,
// with an archive or a preview on the launch: ..."), which no launch has played (unit 30m); the selector's
// page behind a calibration in a managed run ("selecting the scoreboard's corners behind a calibration in a
// managed run: ..."), but where the line has the render sink and the calibration is made in passes, which
// unit 30n's launches play, and the scoreboard's case turn_page_managed behind a turn; the sentence ends
// with which of the two it refuses, a launch with no preview or one that calibrates in the graph it asks
// for: behind a calibration, a turn of the saved output among them, the page is played on every set of
// sinks of a launch that is no managed run, where the graph that calibrated is made again or the
// calibration is made in passes; the layout's variable; and the
// timeline's directory. The panorama's line has no cropper, draws no board and opens no selector, and the
// configurator reads its reading settings all the same: reading settings that do not resolve ("a launch the
// application refuses once the game is claimed: ..."), the stitcher's untoned corners behind a new alignment
// made in the launch's own graph, in the sentence above, the layout's variable, and the timeline's directory.
std::optional<std::string> ScoreboardLaunchNotOpened(const ProgramLaunch& launch, const ScoreboardLine& line);

// Whether a launch that is opened asks for its corners at its first picture: Program's line, a board that
// is drawn or read at corners nobody has chosen, as the line leaves them, and a selector that opens its
// page there. The selection's watch is told (SelectionWatch.h). No where a reading does not resolve: such
// a launch is not opened.
bool AsksAtTheFirstPicture(const ProgramLaunch& launch, const ScoreboardLine& line);

} // namespace hm::application::amd
