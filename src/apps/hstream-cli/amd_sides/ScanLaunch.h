#pragma once

#include <optional>
#include <string>

#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of the two lines of Stitching Experiments' player scan, before the application
// claims a game: the scan's own line, and the line that only retains the frames a scan selected.
//
// THE SCAN: `--stitching-player-scan-output=REPORT` with its sampling interval, the number of pairs to select
// and a search duration in whole seconds, on a line that is otherwise Program's into the sink that discards,
// and for a scan that starts at a calibration reference and wraps to Playback start, those two times. The
// application plays it as the panorama's stage with the detector on every picture it is given, the saved
// rink mask required, and one sink that discards (StitchingCalibrationMode.h,
// configure_stitching_player_scan_pipeline). It writes its report and nothing else, and calibrates nothing.
//
// - BOTH NUMBERS ARE NAMED. A line that leaves out the interval or the count is two scans: the AMD launcher
//   takes the missing one from the launch's settings, and the application has a number of its own for each.
//   Such a line is no line. The desktop names both.
// - THE CALIBRATION'S THREE VARIABLES ARE NOT READ. A scan belongs to no calibration run: the application
//   takes the three out of its environment before anything reads them, as the launcher's scan does
//   (kCalibrationVariables), so the start-up asks nothing of them on a scan's line.
// - WHAT ITS OPTIONS MAY NAME is what a line that plays may (CalibrationLaunch.h, CalibratingLineMayName:
//   a playback's settings and the table of a line that may calibrate), and the two keys the desktop puts on
//   its scan's line besides: the stitcher's `show`, which the scan's shaping writes after the options
//   whatever they say, and the control points' selection, where the launch resolves it to the one the saved
//   calibration was made with, by the library's two readers. Another selection is another calibration,
//   which a scan does not make. What a key of that table then asks of the saved game (another matcher,
//   another count, another canvas) is asked of a scan's line as of any line that plays.
// - A GAME THAT WOULD BE CALIBRATED FIRST IS NOT SCANNED. The application ends such a scan in a sentence of
//   its own (kScanNeedsACalibration), but only once its configurator has had the game, which by then has
//   published it as pending or removed what was stale. So where the start-up sees the launch calibrate, as
//   it reads Program's line of the same game, or the saved maps are of another canvas than the launch asks
//   for, the scan is refused before the claim, by the game's name and with that sentence. A game only the
//   configurator finds stale is the application's own to end, behind its writes, as on NVIDIA.
// - WHERE IT STARTS IS SAID ONCE: by `--start-time`, or by the pair of a calibration reference and Playback
//   start, from which the scan wraps. A line with neither, or with both, is no line: no launch has shown
//   the two programs' scans to read one alike.
// - A RECORDING IS READ AND NOT REPLAYED. The application reads a replay's selection and the planned camera's
//   switch on every line and ends a launch where one does not read; a scan runs the detector itself, so a
//   selection that reads is passed over, as the launcher's scan passes it over.
// - THE MODEL CACHE IS ON. A scan's report names what was compiled by the program's key in the model cache: a
//   launch whose settings turn the cache off is refused in the launcher's sentence, before the claim, and the
//   scan's graph refuses a detector without a key again (ScanGraph.h).
//
// HOW A SIDE KNOWS THAT A GRAPH IS A SCAN'S: by the pipeline's document as the application's own shaping
// leaves it (IsAScansPipeline). No side is told the launch's options.
//
// THE MATERIALIZATION: `--stitching-materialize-selected-frames` with the calibration's owner on the line
// (`--clean-expected-invalidation-id`), which the application runs as the panorama's stage with a stitcher
// that captures the pairs of the game's saved frame plan as they pass, retains them, hands nothing on and
// ends. The stitcher's own preconditions (gst-videoprep/stitcher/stitcher.cpp, where a stitcher is prepared
// for its caps) are asked here first, of the game's saved settings as they were read: the owner the stitcher
// reads from the environment is the line's, no view edit is pending, the calibration is pending under that
// owner, and the game saves a frame plan. And what the application's configurator would do to that plan
// behind the claim: a frame count of the line's own rank that is not the plan's number of pairs replaces
// the plan and deletes the calibration's files, and another reference than the plan's fails once the game
// is written. So the line names the plan's count, by one key, and where it names a reference, the plan's.
// The line is read from there on as the panorama's line of a calibration under its owner is, with every
// question such a line is asked (CalibrationLaunch.h), and with one opening: a game that saves a frame plan
// without its retained frames, which no other launch that solves is opened for, is what this line is for
// (CalibratingLine::materializes). It solves nothing; the solve from the frames it retained is another
// launch's. The stitcher's two sentences (kMaterializationNeedsASelection, kMaterializationNeedsAPlan) are
// held to the stitcher's source by no test of this package: the stitcher's package gives its source to no
// other; the materialization's launch on a Radeon holds what the stitcher says of a game it takes.
// docs/gpu-backend-one-application-plan.md, unit 31f.
namespace hm::application::amd::scan {

// The options of a scan's line, by their long names, beside a playback's (Startup.cpp): three that both
// option tables take a value for, and two that both take a number for. The two tables do not read a number
// alike (the application's reads it in whatever base it spells), so each is held to decimal digits with no
// nought before them, as the progress screen's numbers are. A time that begins with a dash is written
// `--name=value`, as the desktop writes it.
inline constexpr const char* kScanValues[] = {
    "stitching-player-scan-output",
    "stitching-player-scan-reference",
    "stitching-player-scan-playback-start"};
inline constexpr const char* kScanNumbers[] = {
    "stitching-player-scan-interval-ms",
    "stitching-player-scan-frame-count"};

// The materialization's flag, which both tables take bare, and the two options of a calibration's run its
// line holds besides, which both take a value for. The launcher's parser has turned down a materialization's
// line without an owner or with an empty one, with another sink than the one that discards, and with a scan,
// a mask, a forced calibration, a cleanup, the desktop's windows or a picture shown: what the application's
// own test of such a line refuses.
inline constexpr char kMaterializationFlag[] = "stitching-materialize-selected-frames";
inline constexpr const char* kMaterializationValues[] = {"clean-expected-invalidation-id", "stitch-frame-time"};

// The variables of a calibration's run that a scan's launch takes out of its environment before anything
// reads them (PipelineApp.cpp; the launcher's scan in AmdPipelineApp.cpp). amd_scan_text_test holds the
// three to both sources.
inline constexpr const char* kCalibrationVariables[] = {
    "HSTREAM_CALIBRATION_PENDING",
    "HSTREAM_CALIBRATION_START_STAGE",
    "HSTREAM_CALIBRATION_INVALIDATION_ID"};

// The sentence the application ends a scan with whose game it would have to calibrate first
// (PipelineApp.cpp), and the AMD launcher's scan too; amd_scan_text_test holds it to both sources.
inline constexpr char kScanNeedsACalibration[] = "Player frame scanning requires a completed baseline calibration";

// The two sentences the stitcher ends a materialization with that it is not prepared for (stitcher.cpp),
// written here a second time.
inline constexpr char kMaterializationNeedsASelection[] =
    "Selected-frame materialization requires a pending one-pass selection";
inline constexpr char kMaterializationNeedsAPlan[] = "Selected-frame materialization requires a frozen frame plan";

// Whether the launcher's reading of a command line is a scan's line that both programs read as one scan:
// the report is named, both numbers are named, and the line's one sink discards. The launcher's parser has
// turned down everything else the application's own test of a scan's line refuses (the stage's flag, a
// forced calibration, a cleanup, a calibration's owner or reference on the line, the desktop's windows, a
// duration that is no whole second or out of range) and what cannot mean anything to a scan (a clip's end,
// a required replay, a benchmark).
bool IsOneScan(const hm::program::AmdPipelineOptions& launch);

// Whether a pipeline's document is a scan's as the application's shaping leaves it: the detector and the
// mask are on, the mask is the one section that says it requires the saved mask
// (`ds-fieldmask.require-existing-mask`, which only the scan's shaping writes), neither the tracker, the
// play tracker nor the cropper is on, and the one sink that is on discards. `pipeline` is the document's
// `pipeline` map; false for anything else.
bool IsAScansPipeline(const YAML::Node& pipeline);

// A copy of a pipeline's document as the application shapes it for a scan, by the application's own
// function: what a side would be handed of a launch whose line is a scan's.
YAML::Node ShapedForAScan(const YAML::Node& pipeline);

// Whether the words of a line the start-up read as a playback line's (its IsAPlaybackLine) are a scan's
// line's and nothing else, and say where the scan starts once. The options, by their long names: the game,
// the sources, the sinks, where the launch starts, its search's seconds, the launch's options and overlay,
// the structural file, and the scan's own five (kScanValues, kScanNumbers). Not a label, which names an
// output a scan does not have; not the progress screen's, a window's or a clip's end: no launch of a scan
// has shown one. `launch` is the launcher's reading of the same words.
bool IsAScansLine(int argc, char* argv[], const hm::program::AmdPipelineOptions& launch);

// The same for a materialization's line: the game, the sources, the sinks, where the launch starts, a time
// limit, the launch's options and overlay, the structural file, the materialization's flag and the two
// options of a calibration's run its line holds (kMaterializationValues). `launch` is the launcher's reading
// of the same words, which has the flag, the panorama's stage and the calibration's owner.
bool IsAMaterializationsLine(int argc, char* argv[], const hm::program::AmdPipelineOptions& launch);

// Whether a scan's line's options and overlay may name the setting at `path`, a dotted path as the ranks
// hold it: what a line that plays may, and the stitcher's `show` and the control points' selection.
bool ScanLineMayName(const std::string& path);

// Why the one application does not scan a game it would have to calibrate first, as the words of a refusal
// that hold the application's own sentence (kScanNeedsACalibration); nothing where the game is one a scan
// reads as far as the start-up sees. `calibrates` and `why` are what the start-up saw of the calibration
// Program's line of the same launch would make (CalibrationLaunch.h, SeenCalibration): that it would, and
// in a few words why. Where it sees none, the saved maps are asked: of another canvas width than the
// launch's settings ask for, by the AMD launcher's own comparison (ProgramLaunch.h,
// SavedMapsAreOfAnotherCanvas).
std::optional<std::string> ScanNeedsACalibration(const ProgramLaunch& launch, bool calibrates, const std::string& why);

// Why the one application does not run the scan of a resolved launch, as the words of a refusal; nothing
// where it runs it. "calibrating: ..." for a setting of the calibration's that the line's options or overlay
// name and a scan's line may not, and for a control points' selection that is not the saved calibration's;
// "a player scan the application refuses once the game is claimed: ..." with the reader's words for a
// replay's selection or a planned camera's switch that does not read; "a player scan the AMD launcher
// refuses: ..." with the launcher's sentence where the launch's settings turn the model cache off, and with
// the resolver's words where `runtime.amd` does not resolve. Whether the game is one the scan can read at
// all (a completed calibration with its mask, of the launch's canvas and rotation) is asked beside this.
std::optional<std::string> ScanNotRun(const ProgramLaunch& launch);

// Why the one application does not run the materialization of a resolved launch, as the words of a refusal;
// nothing where it runs it. `line` is the launcher's reading of the command line and `owner` the value of
// HSTREAM_CALIBRATION_INVALIDATION_ID in the launch's environment, null where it is not set.
// "a materialization whose owner ..." where the stitcher's owner is not the line's; "a materialization the
// stitcher refuses: ..." with the stitcher's sentence or the library's words for a view edit that is
// pending, a calibration that is not pending under the owner, and a game without a frozen frame plan;
// "a materialization whose frame count ..." where the line names no count of its own rank, names it by two
// keys, or names one that does not read; "calibrating: ..." where the count is not the plan's number of
// pairs; and "a materialization whose reference ..." with the library's words where the line's reference is
// not the one the plan fixes.
std::optional<std::string> MaterializationNotRun(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& line,
    const char* owner);

} // namespace hm::application::amd::scan
