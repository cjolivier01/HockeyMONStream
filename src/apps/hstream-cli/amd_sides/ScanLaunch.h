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
// - THE STITCHED OUTPUT IS NOT TURNED. A scan's line is asked none of Program's questions, so the launcher's
//   admission, which refuses a turned output on Program's line, is not asked of it; nor does the launcher's
//   own scan ask it. No launch of the one application has scanned a turned output, and its scan would say
//   the angle as its stitcher is given it, a float, where the launcher's scan says the number its resolver
//   read: two reports for an angle a float does not hold. So a launch whose settings resolve a rotation
//   that is not nought, whichever layer names it, is refused before the claim in the admission's own
//   sentence (kProgramNeedsAnUnturnedOutput), until a later unit opens that scan. The part that plays a
//   turned output (unit 30c) plays it on Program's line and on the panorama's, and scans none. With that
//   part a launch of another rotation than the saved output's is one the start-up sees calibrate, because
//   the mask is made again for the turned output; a scan's line is asked for its rotation ahead of that
//   (ScanOfATurnedOutput), so a scan at a rotation is told of the rotation, which no calibration would
//   mend, and only a scan at nought of a game whose saved output is turned is told that the game would be
//   calibrated first. The resolver reads a nought written `-0.0` as nought, and the scan's graph says a
//   nought as the resolver does (ScanGraph.h).
// - WHAT THE TWO PROGRAMS READ IN TWO PLACES IS NOT NAMED. The application's rink filter takes the field
//   mask's two ratios from the mask's own section, where the configurator puts `ice_boundaries` unless a
//   layer names the section's property, and the launcher's scan takes `ice_boundaries` alone. The
//   application's detector takes the component its section names, and the launcher's the inference file's.
//   A launch in which any layer names one of the three (kReadInTwoPlaces) would be two reports: it is
//   refused by the key's name. The bundled structural file names the component the bundled inference files
//   name, and neither ratio.
//
// HOW A SIDE KNOWS THAT A GRAPH IS A SCAN'S: by the pipeline's document as the application's own shaping
// leaves it (IsAScansPipeline). No side is told the launch's options.
//
// THE MATERIALIZATION: `--stitching-materialize-selected-frames` with the calibration's owner on the line
// (`--clean-expected-invalidation-id`), which the application runs as the panorama's stage with a stitcher that
// retains the frames of the game's saved frame plan, hands nothing on and ends. A stitcher has two ways to
// those frames, by the plan's clock (stitcher.cpp, where it loads a plan). For the plan of a scan that wrapped
// from a reference to Playback start, which names its clock (kWrappedScanClock) and is what every scan of the
// present desktop leaves, it captures one pair as it passes and reads the plan's stills from the recordings,
// each by a seek to its keyframe. For a plan that names no clock, of a scan from a start time, it takes the
// plan's pairs from the stream as they pass, through a source that is fed until its selector is complete (unit
// 31h opens that line). Its selector holds the first pair it is shown to the plan's first, so the stream of
// such a launch has to begin where the plan's scan began, the plan's anchor (`context.decode_anchor_ns`): the
// application begins a graph that calibrates at the calibration's reference, or for a reference of nought where
// the launch plays from, and the stitching library holds such a plan's reference to its anchor. A launch whose
// stream would begin elsewhere is refused by name before the claim: an anchor that is no number, a reference
// that is not the anchor, and for an anchor at the recording's beginning a launch that plays from anywhere
// else. The stitcher's own preconditions (gst-videoprep/stitcher/stitcher.cpp, where a stitcher is prepared for
// its caps) are asked here first, of the game's saved settings as they were read: the owner the stitcher reads
// from the environment is the line's, no view edit is pending, the calibration is pending under that owner, the
// game saves a frame plan, and the plan's clock is one the stitcher knows. And what the application's
// configurator would do to that plan behind the claim: a frame count of the line's own rank that is not the
// plan's number of pairs replaces the plan and deletes the calibration's files, and another reference than the
// plan's fails once the game is written. So the line names the plan's count, by one key, and where it names a
// reference, the plan's.
// The line is read from there on as the panorama's line of a calibration under its owner is, with every
// question such a line is asked (CalibrationLaunch.h), and with one opening: a game that saves a frame plan
// without its retained frames, which no other launch that solves is opened for, is what this line is for
// (CalibratingLine::materializes). It solves nothing; the solve from the frames it retained is another
// launch's. The stitcher's three sentences (kMaterializationNeedsASelection, kMaterializationNeedsAPlan,
// kMaterializationNeedsAKnownClock) are held to the stitcher's source by no test of this package: the
// stitcher's package gives its source to no other; the materialization's launch on a Radeon holds what the
// stitcher says of a game it takes.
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
// and the one it ends a frame plan with whose clock it does not know, written here a second time.
inline constexpr char kMaterializationNeedsASelection[] =
    "Selected-frame materialization requires a pending one-pass selection";
inline constexpr char kMaterializationNeedsAPlan[] = "Selected-frame materialization requires a frozen frame plan";
inline constexpr char kMaterializationNeedsAKnownClock[] = "Unsupported selected-frame scan clock";

// The clock a frame plan names where its scan wrapped from a reference to Playback start (PlayerFrameScan.cpp,
// `context.scan_clock`). A plan of a scan from a start time names none.
inline constexpr char kWrappedScanClock[] = "wrapped-elapsed-v1";

// The sentence the AMD launcher's admission refuses a turned stitched output with on Program's line
// (program/AmdProgramAdmission.cpp), in which a scan of a turned output is refused. amd_scan_launch_test
// holds it to what the admission says.
inline constexpr char kProgramNeedsAnUnturnedOutput[] =
    "AMD Program currently requires unrotated saved output geometry";

// The settings the two AMD programs read in two places for a scan, each with what the two read: a launch in
// which a layer names one is refused by the key's name.
struct ReadInTwoPlaces {
  const char* key;
  const char* why;
};
inline constexpr ReadInTwoPlaces kReadInTwoPlaces[] = {
    {"pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio",
     "the application's rink filter takes the field mask's own property and the AMD launcher's scan "
     "ice_boundaries.raise_bbox_center_by_height_ratio alone"},
    {"pipeline.ds-fieldmask.properties.lower-bbox-bottom-by-height-ratio",
     "the application's rink filter takes the field mask's own property and the AMD launcher's scan "
     "ice_boundaries.lower_bbox_bottom_by_height_ratio alone"},
    {"pipeline.primary-gie.gie-unique-id",
     "the application's detector takes the component its section names and the AMD launcher's scan the "
     "inference file's"}};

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
// hold it: what a line that plays may (CalibratingLineMayName), the stitcher's `show` and the control
// points' selection among it since unit 30e, but for a key below the selection, which is one value.
bool ScanLineMayName(const std::string& path);

// Why the one application does not scan a game it would have to calibrate first, as the words of a refusal
// that hold the application's own sentence (kScanNeedsACalibration); nothing where the game is one a scan
// reads as far as the start-up sees. `calibrates` and `why` are what the start-up saw of the calibration
// Program's line of the same launch would make (CalibrationLaunch.h, SeenCalibration): that it would, and
// in a few words why. Where it sees none, the saved maps are asked: of another canvas width than the
// launch's settings ask for, by the AMD launcher's own comparison (ProgramLaunch.h,
// SavedMapsAreOfAnotherCanvas).
std::optional<std::string> ScanNeedsACalibration(const ProgramLaunch& launch, bool calibrates, const std::string& why);

// Why the one application does not scan a launch for its stitched output's rotation, as the words of a
// refusal; nothing for a rotation of nought. "a player scan of a turned stitched output, which the one
// application does not scan yet: ..." with the admission's sentence where the rotation resolves to anything
// else, and "a player scan the AMD launcher refuses: ..." with the resolver's words where it does not
// resolve. A part of ScanNotRun, where it stands among a scan's own questions, and asked by the start-up
// ahead of ScanNeedsACalibration: a launch that turns the saved output would be calibrated first (unit
// 30c), and a scan at a rotation is refused by the rotation's name.
std::optional<std::string> ScanOfATurnedOutput(const ProgramLaunch& launch);

// Why the one application does not run the scan of a resolved launch, as the words of a refusal; nothing
// where it runs it. "calibrating: ..." for a setting of the calibration's that the line's options or overlay
// name and a scan's line may not, and for a control points' selection that is not the saved calibration's;
// "a player scan whose settings name KEY, which the two AMD programs read in two places: ..." for a key of
// kReadInTwoPlaces that any layer names; "a player scan of a turned stitched output, which the one
// application does not scan yet: ..." with the admission's sentence where the launch's rotation resolves to
// anything but nought; "a player scan the application refuses once the game is claimed: ..." with the
// reader's words for a replay's selection or a planned camera's switch that does not read; "a player scan
// the AMD launcher refuses: ..." with the launcher's sentence where the launch's settings turn the model
// cache off, and with the resolver's words where the rotation or `runtime.amd` does not resolve. Whether the
// game is one the scan can read at all (a completed calibration with its mask, of the launch's canvas and
// of its saved output's rotation) is asked beside this.
std::optional<std::string> ScanNotRun(const ProgramLaunch& launch);

// Why the one application does not run the materialization of a resolved launch, as the words of a refusal;
// nothing where it runs it. `line` is the launcher's reading of the command line and `owner` the value of
// HSTREAM_CALIBRATION_INVALIDATION_ID in the launch's environment, null where it is not set.
// "a materialization whose owner ..." where the stitcher's owner is not the line's; "a materialization the
// stitcher refuses: ..." with the stitcher's sentence or the library's words for a view edit that is
// pending, a calibration that is not pending under the owner, a game without a frozen frame plan, and a
// plan whose clock the stitcher does not know;
// "a materialization whose frame count ..." where the line names no count of its own rank, names it by two
// keys, or names one that does not read; "calibrating: ..." where the count is not the plan's number of
// pairs; "a materialization whose reference ..." with the library's words where the line's reference is
// not the one the plan fixes; and for a plan that names no scan clock, whose pairs the stitcher takes from
// the stream (unit 31h), "a materialization whose frame plan does not say where its scan began: ...",
// "a materialization whose reference is not where its frame plan's scan began: ..." and "a materialization
// whose stream does not begin where its frame plan's scan began: ...".
std::optional<std::string> MaterializationNotRun(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& line,
    const char* owner);

} // namespace hm::application::amd::scan
