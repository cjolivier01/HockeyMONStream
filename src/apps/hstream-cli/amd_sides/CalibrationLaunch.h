#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_tracker.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a launch that may calibrate, before the application claims its game.
//
// A launch that calibrates writes its game before the first AMD side is asked: the application's
// configurator, as on NVIDIA, publishes the calibration as pending under a new owner, deletes the files of
// a generation that is pending already and drops a saved output of another rotation, and only then are
// the models prepared and the graph's bins built. A side that refuses there, for something the launch's
// own settings showed, leaves a game without the calibration it had. And which launch calibrates is not
// the start-up's to know: a game whose files are newer than what was made from them is found stale by the
// configurator alone. So for every line the start-up opens, what an AMD side can refuse that is a function
// of the resolved launch is asked here first, and what the AMD launcher checks before it drops anything is
// checked here as it checks it. A launch that passes can still fail behind the claim for what no reading
// of its settings shows (the device's memory, a decoder, a tool that fails while it runs); its game is
// then left pending, and the next launch calibrates it.
//
// What the start-up cannot do is mirror the application's configurator and parsers for whatever a line may
// hold, and it does not try. For a launch it SEES calibrate, what the line may name is a closed table
// (kOpenCalibrationSettings), and on the desktop's main window's two lines that window's own table beside it
// (WindowCalibration.h), each of whose settings is read before the claim as the application reads it:
// nothing else reaches the parsers or a side from such a line. What the saved
// game holds that the configurator decides by is read with the stitching library's own readers where it
// publishes one, and said by name where it does not (the functions below say which). And the kinds of
// calibration no launch of the one application has shown to finish are refused by name: a changed choice
// on a line that does not make the calibration again by its own word, a saved frame plan without its
// retained frames that records no clock of a scan that wrapped, a prompt on a calibration that has no owner
// (PromptLaunch.h), a solve that could not replace the game's saved output. A solve from what a game saves
// for one (a frame plan with its retained frames, or without them where it records the wrapped scan's clock,
// and manual control points) is opened where the stitcher's own preconditions hold, asked before the
// claim (units 30e and 30i, SavedSolveInputsRefused).
//
// One rule, asked twice. Where a side reads the pipeline's document, its rule is asked as it is, of the
// pipeline as the application will have shaped it when the side is asked (PipelinesOf): model
// preparation's steps (ModelSteps.h). Where a side is handed the application's parsed settings, its rule
// is a function here that the side calls (SourceCountRefused, SourceRefused, TrackerRefused), and the
// start-up asks that function of the same settings read from the document as the application's parsers
// read them (SourcesRefusedIn, TrackerRefusedIn); amd_calibration_launch_test holds each reading to the
// application's own parser on one document.
//
// The pipeline the start-up shapes is the AMD launcher's reading of the layers; the one a side is handed
// is the configurator's. What the configurator writes into a section after the claim that a rule here
// reads: the stitcher's flag, from `stitching.enabled` (taken as on here: with no stitcher nothing is
// calibrated and nothing written before the sources' side refuses); a camera's correction, from the
// cameras' saved flips (which give one the AMD source takes); the cameras' playlists (whose rule stays the
// builder's own). No option of a line the start-up opens overrides a section's device.
//
// A launch that TURNS the saved output writes its game too (unit 30c, TurnedLaunch.h): the configurator
// drops the saved rink mask, the stitched still and the scoreboard's corners of another rotation, whether
// the launch then makes a mask or not. What the start-up sees of the turn is a member of what it sees of
// the calibration (SeenCalibration), and such a launch is asked everything a launch that calibrates is.
// docs/gpu-backend-one-application-plan.md, units 30a and 30c.
namespace hm::application::amd {

// The settings a launch that calibrates may name: one line a key, with why.
//
// THE TABLE IS CLOSED for a launch the start-up sees calibrate (SeeCalibration), a forced one included, and
// for one it sees turn the saved output, which writes its game as a calibration does (unit 30c):
// every leaf of the launch's own rank, its options and its overlay, is one of these keys or, on a line of
// the desktop's main window (one that calibrates, one that only turns the saved output, and the recipe of
// the job the window exports), one of that window's table (WindowCalibration.h), or the launch is
// refused by name before its game is claimed (CalibrationNamesOutsideItsTable). A launch that calibrates
// writes its game before the application's parsers and the first AMD side read what its line named, and
// what they make of a key cannot be mirrored here for whatever a line may hold: a section's switch or type
// that the application applies after it has enabled the sections by type, a side's property, a spelling a
// parser does not take. So nothing reaches them from a calibrating line that a launch for real has not
// shown. The table names LEAVES: a key below one of these is no key of the table (where a setting is a map
// by its nature, the filtering, the table names its two switches and nothing else of it). And it closes the
// VALUES too: each key's value is read before the claim as the application reads it
// (CalibrationValueDoesNotRead). A unit that calibrates a line with one more setting named adds its line
// here, its reader there, its row to amd_calibration_launch_test, and a launch for real with the game
// listed before and after.
//
// A line the start-up sees PLAY may name what a playback line may (kOpenPlaybackSettings and everything
// outside the calibration's settings: the merged units' rule) and these keys beside (CalibratingLineMayName):
// the set's own line is played on a calibrated game with every key it calibrated it with. What that leaves:
// a game only the configurator finds stale, on a line that names a key outside this table, is calibrated
// with that key named, and what the parsers or a side make of it is then said behind the claim.
//
// The first seven: the six the AMD launcher's own test line names (AmdOnePassCalibrationTest.py, `launch`)
// and the reference its fresh game's launch names. The eighth is the count as the application takes it:
// the launcher's line names the stitcher's own key, which the application's configurator, as on NVIDIA,
// writes over with `stitching.calibration_frame_count`, so a line both programs solve alike names both
// with one number (FrameCountReadTwoWays refuses the line they would read as two). The next five are
// what the calibration's cases name beside those on a line that calibrates (AmdCalibrationCases.py): three
// more of the launcher's test line, the test rule's own model cache, and the sound device of the case
// that calibrates under a preview. The two after those are the two settings `--stitch-rotate-degrees` writes
// in both programs' option tables (unit 30c, turned::kRotationOptionSettings): a line that turns the saved
// output, or calibrates at a rotation, names the rotation by that option or by these two keys and by no
// other spelling; a line that plays keeps every spelling the playback's table opens. The one after them is
// the job's own switch of its recording, which the line of a managed run names beside `telemetry.enabled`
// (ClipLengthTest.py; unit 30b).
//
// The nine after it are what the Stitching Experiments dialog names on the line of a candidate's solve
// beside its count (unit 30e; StitchingExperimentDialog.cpp, base_arguments). Six are constants of the
// desktop's source, which are open at the one value that source writes and at no other (kDesktopConstants,
// DesktopConstantIsAnother). The selection's method is a choice of the calibration: its value is read by the
// library's preparation of the choices with the matcher's and the filters', and compared with the saved
// calibration's as they are (ChoiceIsNotTheSavedCalibrations). The blend's two are the launch's that
// renders, read as the configurator reads them before it writes anything of a calibration.
//
// The last three are what the exported job's line names (unit 31j). The first of them is the switch of the
// recorded sound: the exporter writes it itself for a game that saves no recipe (hstream-job/main.cpp), and
// a saved recipe names it for the recorded sound. A calibration's pass has no audio branch whatever it
// says: the application switches every `hmaudio*` section off in a pass's pipeline after everything of the
// launch (configure_rink_mask_preparation_pipeline, down to use_only_fake_sink), and PipelinesOf shapes a
// pass so. In the graph that plays it is the setting it is on a line that plays, and the sinks' side is
// asked for the instance's audio there (ArchiveLaunch.h). The job's case `mask_passes` is its launch for
// real. The other two are the stitched archive's filter and bitrate, two settings of that archive's own
// sink that a job's recipe names (a job that turns the saved output writes its game, so its line is held to
// this table): a pass has that sink switched off, and the graph that plays reads both where the stitched
// archive is among the line's sinks, once the game is written. So each value is read before the claim as
// the application reads it there (CalibrationValueDoesNotRead): the filter's name by the application's own
// function for it, and the bitrate as a whole number above nought that an int holds. The job's case
// `turned_stitched` is their launch for real: its recipe names both, and `turned_program`'s names neither.
inline constexpr OpenSetting kOpenCalibrationSettings[] = {
    {"stitching.control_point_matcher", "which matcher finds the control points of the solve this launch makes"},
    {"stitching.control_point_filtering.epipolar_ransac", "a filter of the control points of that solve"},
    {"stitching.control_point_filtering.homography_consistency", "a filter of the control points of that solve"},
    {"pipeline.hmstitcher.calibration-frame-count",
     "how many frame pairs that solve takes, as the AMD launcher reads it"},
    {"stitching.calibration_frame_count", "how many frame pairs that solve takes, as the application reads it"},
    {"stitching.max_output_width", "the canvas width that solve's maps are made for"},
    {"stitching.rink_mask_frame_time", "the frame the rink mask this launch makes is of"},
    {"stitching.stitch_frame_time", "the reference frame of that solve"},
    {"telemetry.enabled", "whether the launch records the play tracker's database, which the set's line switches off"},
    {"pipeline.hmplaycropper.show-scoreboard",
     "whether Program's picture draws the scoreboard, which the set's line switches off: a board in use is asked "
     "of every Program launch"},
    {"pipeline.primary-gie.config-file",
     "the detector's inference file, which model preparation's request reads by its name (DetectorRequest.h)"},
    {"runtime.amd.model_cache.directory",
     "where the compiled detector is kept: the calibration's test rule names a cache of its own"},
    {"pipeline.hmaudio.alsa-dest-device",
     "the sound device of a preview: the case that calibrates under one plays to a device that plays nothing"},
    {"stitching.post_stitch_rotate_degrees",
     "the rotation of the stitched output the launch makes its rink mask for, or drops the saved one for: the "
     "first setting `--stitch-rotate-degrees` writes"},
    {"pipeline.hmstitcher.post-stitch-rotate-degrees",
     "that rotation by the stitcher's own key: the second setting `--stitch-rotate-degrees` writes"},
    {"hstream_ui.job.capture_telemetry",
     "whether a managed run records the play tracker's database, by the job's own switch: the application's "
     "configurator reads it for a managed run, and the AMD launcher's resolver of a launch's recording too"},
    {"pipeline.streammux.batch-size", "the mux's batch, the first of six settings the desktop writes itself"},
    {"pipeline.streammux.sync-inputs", "whether the mux orders its inputs by time, which the desktop writes"},
    {"pipeline.streammux.batched-push-timeout", "how long the mux waits for a batch, which the desktop writes"},
    {"pipeline.streammux.frame-num-reset-on-stream-reset",
     "whether the mux counts frames anew at a stream's reset, which the desktop writes"},
    {"pipeline.streammux.frame-num-reset-on-eos",
     "whether the mux counts frames anew at a stream's end, which the desktop writes"},
    {"pipeline.hmstitcher.show", "the stitcher's own preview, which the desktop's lines switch off"},
    {"stitching.control_point_selection", "how the control points of the solve this launch makes are selected"},
    {"stitching.blend_mode", "the stitcher's blend, a choice of the launch that renders"},
    {"stitching.blend_feather_fraction", "the alpha blend's width, with the blend"},
    {"pipeline.hmaudio.enable",
     "the switch of the recorded sound, which the exported job's line names: a calibration's pass has no audio "
     "branch whatever it says, and the graph that plays takes it as a line that plays does; on a line that "
     "calibrates without the job's flag the window's table holds the line's own word to 1 as well "
     "(WindowCalibration.h)"},
    {"pipeline.sink5.interpolation-method",
     "the stitched archive's resize filter, which a job's recipe names for the AMD launcher's sake: where that "
     "archive is among the line's sinks, CalibrationValueDoesNotRead reads its name as the application does"},
    {"pipeline.sink5.bitrate",
     "the stitched archive's bitrate, which a job's recipe names beside its filter: where that archive is among "
     "the line's sinks, CalibrationValueDoesNotRead reads a whole number above nought, as the application does"},
};

// A setting the desktop writes at one value itself, and that value as its source has it. The six are one
// statement of the Stitching Experiments dialog (StitchingExperimentDialog.cpp, kStitchedPreviewOptions), on
// every line the dialog makes, and one of the main window (HStreamWindow.cpp,
// kStitchedPreviewPipelineOptions), on a stitched stage's line and with a calibration pending;
// amd_calibration_launch_test reads both from those files and holds this table to them, key by key and value
// by value. No launch of the one application has shown another value of one: on AMD the mux's five are read by
// the application's parser and given to the cameras' mux where a seek replaces the sources, and the
// stitcher's own preview at anything but nought asks for a sink no AMD side builds.
struct ConstantSetting {
  const char* key;
  const char* value;
};
inline constexpr ConstantSetting kDesktopConstants[] = {
    {"pipeline.streammux.batch-size", "2"},
    {"pipeline.streammux.sync-inputs", "0"},
    {"pipeline.streammux.batched-push-timeout", "2147483647"},
    {"pipeline.streammux.frame-num-reset-on-stream-reset", "0"},
    {"pipeline.streammux.frame-num-reset-on-eos", "0"},
    {"pipeline.hmstitcher.show", "0"},
};

// Why a resolved launch is not opened for the value its options or its overlay give one of the desktop's
// constants, as the words of a refusal; nothing where each it names holds the constant's value. For a launch
// the start-up sees calibrate, or turn the saved output with nothing calibrated (unit 30c), which `calibrates`
// says, all six are asked: the table of such a launch is closed, and it
// closes the values. For a line it sees play the stitcher's own preview alone is asked, which such a line
// names by this table (CalibratingLineMayName): the mux's five are outside the calibration's settings and a
// playing line names them as it names any such setting.
// A value is compared as the text the document holds, which is the text the line wrote.
std::optional<std::string> DesktopConstantIsAnother(const ProgramLaunch& launch, bool calibrates);

// Whether a line the start-up sees play may name the setting at `path`, a dotted path as the
// configuration's ranks hold it: what a playback line may name (PlaybackMayName), and what
// kOpenCalibrationSettings opens beside.
bool CalibratingLineMayName(const std::string& path);

// Why a resolved launch the start-up sees play is not opened for a setting its options or its overlay
// name; nothing where they name none it may not. "calibrating: the launch's options or overlay name KEY,
// ..." with the first such key, as LaunchNamesTheCalibration says it of a playback line.
std::optional<std::string> CalibratingLineNamesMore(const ProgramLaunch& launch);

// The settings of the calibration that the stitching benchmark's line may name, as the application's
// configurator has them (Configurator::prepare_stitching_benchmark): what the benchmark varies of how saved
// maps are rendered. And its refusal of any other, as it stands there. amd_calibration_launch_test reads
// configurator.cpp and holds the list and the sentence to that function.
inline constexpr const char* kStitchingBenchmarkVaries[] = {
    "stitching.enabled",
    "stitching.blend_mode",
    "stitching.blend_feather_fraction",
    "stitching.use_cuda_pano_n",
    "pipeline.hmstitcher.show",
    "pipeline.hmstitcher.stitch-compute-precision",
    "pipeline.hmstitcher.gpu-id",
    "pipeline.hmstitcher.num-output-buffers",
};
inline constexpr char kStitchingBenchmarkOverrides[] =
    "The stitching benchmark cannot override a calibration setting: ";

// Why the stitching benchmark's line (`--benchmark-stitching-only`) is not opened for a setting of the
// calibration its options or its overlay name, as the words of a refusal; nothing where they name none but
// what the benchmark varies. The benchmark plays saved maps: the configurator turns down every other
// setting of the calibration at the launch's own rank, once the game is claimed and before it writes
// anything. A line that plays may name the closed table's keys (CalibratingLineNamesMore), and this line
// plays, so without this question a key of that table would be opened here and turned down there. Said
// here first, in the configurator's words, with the first such key in the ranks' order. A key outside both
// tables is CalibratingLineNamesMore's, asked before this.
std::optional<std::string> StitchingBenchmarkOverridesTheCalibration(const ProgramLaunch& launch);

// Whether a launch the start-up sees calibrate may name the setting at `path`: a key of
// kOpenCalibrationSettings itself, and nothing else. A key below one is none: the options and the overlay
// can make a map of any key, and what reads a table key reads one value.
bool CalibrationMayName(const std::string& path);

// Why a resolved launch the start-up sees calibrate is not opened for a setting its options or its overlay
// name; nothing where every leaf of the launch's own rank is in the table. "calibrating: the launch's
// options or overlay name KEY, ..." with the first key that is not. A line the desktop's main window writes,
// Program's or the panorama's, may name the window's settings that are no calibration's as well, which stand
// in a table of their own with the line each is written on (unit 30i; WindowCalibration.h,
// kWindowCalibrationSettings). A line that only retains a frame plan's frames is none of the window's, and
// names the closed table's keys alone. `turns_alone` says that the launch calibrates nothing and turns the
// saved output (unit 30c): "turning the stitched output: ..." then, with both tables too: the window's
// Stitching Calibration mode with its Rotation control moved is such a line (unit 30n). An exported job's
// line (`line.job`) has both tables as well: the recipe the window saves for a job names its settings.
struct CalibratingLine;
std::optional<std::string> CalibrationNamesOutsideItsTable(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool turns_alone = false);

// What a line that may calibrate asks for, of what the AMD launcher's parser read of it.
struct CalibratingLine {
  // The stage's flag: the stitched panorama alone, with none of Program's stages in any graph.
  bool calibration_only = false;
  // Such a line that makes the rink mask too (`--stitching-calibration-with-ice-mask`).
  bool with_mask = false;
  // The launch calibrates whatever the game holds (`--force-reconfigure`).
  bool forced = false;
  // The line's sinks, by the names its option takes.
  std::set<std::string> sinks;
  // The time of the solve's reference frame, where the line names one (`--stitch-frame-time`), as it is
  // written there.
  std::optional<std::string> reference;
  // Where the launch plays from, in nanoseconds, where the line names it (`--start-time`).
  std::optional<uint64_t> start_ns;
  // The owner the line names for the calibration (`--clean-expected-invalidation-id`), where it names one.
  std::optional<std::string> owner;
  // The line is a benchmark's, the stitching benchmark's (`--benchmark-stitching-only`) or the detection
  // benchmark's (`--benchmark-detection`), which plays a saved calibration: the application shapes its graph
  // with a function of its own.
  bool benchmark = false;
  // That benchmark is the detection benchmark, whose shaping is the stitching benchmark's with the detector
  // on every frame.
  bool detection = false;
  // The line is a player scan's (unit 31f, ScanLaunch.h): Program's line by its words, which the
  // application plays as the panorama's stage with the detector on every picture and the game's saved rink
  // mask required, into one sink that discards. It shapes that graph with a function of its own after
  // everything of the launch (configure_stitching_player_scan_pipeline), replays no recording in it, and
  // ends the launch where the game would have to be calibrated first: a scan makes neither an alignment nor
  // a mask, so the start-up reads its game as Program's line's and refuses what it sees calibrate.
  bool scan = false;
  // The line is a materialization's (unit 31f, ScanLaunch.h): the panorama's line with
  // `--stitching-materialize-selected-frames` under a calibration's owner, which the application plays as a
  // stitcher that retains the frames of the game's saved frame plan, hands nothing on and ends, shaped by a
  // function of its own (configure_selected_frame_materialization_pipeline). It solves nothing. For this
  // line alone a game that saves a frame plan without its retained frames is opened where the start-up sees
  // the launch solve: retaining them is what the line is for, and the stitcher's own preconditions are asked
  // before, with what the plan's clock asks of the launch (scan::MaterializationNotRun).
  bool materializes = false;
  // The line asks for the source's pace (`--render-realtime`).
  bool paced = false;
  // The line is an exported job's (`--encode-job`, unit 31g). A job that calibrates and is opened (unit 31j)
  // may name the window's table's keys beside the closed table's (unit 30n): the recipe the desktop's main
  // window saves for a job names the window's settings, and a job of that recipe has made its rink mask in
  // passes of their own. The one key both tables hold, the sound's switch, is the closed table's there: 0 or
  // 1 of the line's own word, so the window's constant is not asked of a job's line. Everything else of the
  // window's table is asked of it as of any line (WindowCalibration.h, WindowCalibrationNotOpened).
  bool job = false;

  // A launch of Program makes the rink mask; one of the panorama alone where it is asked for it.
  bool MakesMask() const {
    return !calibration_only || with_mask;
  }
};

// Why a launch the start-up sees calibrate is not opened for the VALUE of a setting of the table, as the
// words of a refusal ("calibrating with a setting that does not read: ..."); nothing where each reads.
//
// The table closes what a calibrating line may name, and a name is not a value: the application reads each
// of these settings once the game is written, and a value its reader does not take ends the launch there.
// A filter spelled `1`, which is no YAML boolean, on a line of another reference: the game is published as
// pending under a new owner before the stitching library's preparation of the choices refuses the filter.
// A reference that is no time on a forced line of a game without an owner: the forced clean removes the
// calibration before the claim reads the reference; and one that is a time to the claim's reader and none
// to the application's strict one (`5`) ends the launch behind the clean and the claim's new capture. A map
// or a list where the application's parser of a section reads a text: that parser has no handler, and the
// process ends with the game claimed. So each key's value in the document the configurator resolves is read
// here first, with the application's own reader where the library publishes it and in that reader's words:
//   - every key but the exported job's three, which are read as far as the application would end a launch
//     for them (below): one value, no map and no list, whichever layer made it one;
//   - the matcher and the two filters, with every other choice of the calibration from whichever layer:
//     hm::stitching::PrepareCalibrationBackendChoices, the library's own preparation that the configurator
//     calls (Configurator::persist_effective_stitching_backend_choices), on copies;
//   - the reference, where the line names none (the line's own is the launch's then, and the start-up has
//     read it as a time), with BOTH readers the application reads it with: the claim's,
//     hm::stitching::private_stitch_frame_time, whose grammar is the mask's time's (`5`, `1:30`, a fraction
//     of one to three digits; for a text that is no time it says the words of that grammar, so the key is
//     said before them), and the application's own strict one, which it asks once the configurator has
//     cleaned and claimed (PipelineApp.cpp, configured_stitch_frame_time: `[-]HH:MM:SS` with an optional
//     `.mmm` and nothing else; calibration::ReferenceTime is that read word for word);
//   - the count by both keys: hm::stitching::saved_or_environment_stitching_calibration_frame_count, and
//     the AMD launcher's hm::program::ResolveCalibrationFrameCount for the stitcher's own key;
//   - the canvas width: hm::program::ResolveCalibrationMaxWidth, which reads the canonical key and the
//     stitcher's spellings as the configurator's own mapping does (that mapping is no function the start-up
//     can call);
//   - the mask's time: hm::stitching::read_rink_mask_frame_time;
//   - the three switches (`telemetry.enabled`, the cropper's `show-scoreboard`, the job's
//     `capture_telemetry`): 0, 1 or a YAML boolean, as the configurator and the launcher's resolvers read
//     a switch;
//   - the switch of the recorded sound (`pipeline.hmaudio.enable`, unit 31j), where the launch's own options
//     or overlay name it: 0 or 1, the two numbers the exporter and the desktop write. The application's
//     parser of the audio's section reads the key as a whole number and keeps what it had for anything else,
//     a map or a list too (parse_hmaudio_yaml, set_config_from_yaml, which prints the error and goes on);
//     the AMD launcher's resolver reads 0, 1 or a YAML boolean (hm::program::ResolveProgramAudioConfig). One
//     of the two numbers is what both read alike. No value of the key ends a launch behind a write, so a
//     lower layer's is asked nothing: a launch that calibrates over a game's or an account's boolean goes on;
//   - the stitched archive's filter and bitrate (`pipeline.sink5.interpolation-method`, `pipeline.sink5.bitrate`,
//     unit 31j), where the stitched archive is among the line's sinks, whichever layer names them: the
//     application's parser reads no key of a sink that is switched off, and ends the launch for these two of
//     one that is on, behind the game's writes. The filter is a name hm::interpolation_method_from_string
//     knows, which is the parser's own test (parse_sink_yaml ends the parse for any other text). The bitrate
//     is what the parser's `as<gint>()` reads, a whole number an int holds, and above nought: a bitrate that
//     a layer names is the archive's own, and the sinks' side refuses one that is not (ArchiveSettings.cpp).
//     A map or a list at either is refused there too. Where the stitched archive is not among the line's
//     sinks neither key is read by anybody, and neither is asked;
//   - the detector's file, the model cache's directory and the sound device are texts: any one value;
//   - the rotation's two keys: hm::program::ResolveCalibrationRotation, which reads each value as the
//     configurator's own reader does (Configurator's effective_stitch_output_rotation: one finite number,
//     nothing for a null) and takes the stitcher's key before the canonical one in a layer, as the
//     configurator's mapping does; amd_turned_launch_test holds the angle to the configurator's own on the
//     same game. One text the two read apart: an option's `null` or `~`, a null to the resolver and a text
//     that is no number to the configurator, which keeps an option's value as text: refused in the
//     configurator's words (turned::RotationOptionIsNoNumber);
//   - the selection's method (unit 30e): with the matcher's and the filters', in the library's preparation
//     of the choices above, which reads it with hm::stitching::read_control_point_selection;
//   - the blend's two: hm::program::ResolveProgramBlendSettings over the launch's layers and
//     hm::stitching::ParseBlendMode of the mode it gives, which is the configurator's own mapping of the blend
//     (Configurator::apply_supported_baseline_mappings: it ends a launch whose mode the live stitcher does
//     not run, before anything of a calibration is written);
//   - the desktop's six constants: one value each; which value is DesktopConstantIsAnother's to say.
std::optional<std::string> CalibrationValueDoesNotRead(const ProgramLaunch& launch, const CalibratingLine& line);

// One pipeline the application makes for a launch: what it is, and the `pipeline` of the launch's document
// as the application has shaped it when the first AMD side is asked about it.
struct LaunchPipeline {
  std::string what;
  YAML::Node pipeline;
  // The launch replays a recording's detections in this pipeline: its tracker tracks them, with the
  // detector's section off (ReplayTracker.h).
  bool tracks_a_recording = false;
};

// The pipelines a launch can make, of copies of `document`'s `pipeline`, each shaped by the application's
// own rules; `document` is not written.
//
// "the launch's own graph": the sources enabled where their `type` is the line's (a playlist of recorded
// chapters) and switched off where it is another, the sinks likewise by the line's sinks, as
// Configurator::enable_sections does both; the stitcher's flag on (above); and for a line of the panorama
// alone, Program's stages off by the application's own configure_stitching_calibration_pipeline
// (StitchingCalibrationMode.h), or, for the stitching benchmark's line, by its
// configure_stitching_benchmark_pipeline, which leaves the cameras, the stitcher and one sink that discards
// and sets the sample's timed remake and its loop to nought, or, for the detection benchmark's, by its
// configure_detection_benchmark_pipeline (DetectionBenchmark.h), which is that function and the detector on
// every frame. It is the graph the launch plays, and the one
// that calibrates where the mask is of the first frame or none is made. Where Program's line replays a
// recording (`telemetry.reuse.mode`), the application switches the detector's section off once it has
// opened the recording, and the tracker's too for a replay of tracks (PipelineApp.cpp, behind
// TelemetryReplay::Open): so does this, before the sides are asked. There the application also puts the
// recording's detector interval in the section's place, which nothing knows before the recording is
// opened: with the section off no side reads an interval, the launch's included. A selection that does not
// read shapes nothing: it is the playing line's to refuse (ProgramLaunch.h). kReplayShapingStatements names
// the application's statements, and amd_calibration_launch_test holds each to standing once in
// PipelineApp.cpp: a change of a listed statement is seen, and a statement the application adds beside one
// is not.
//
// "a pass of a mask of a selected time": that pipeline shaped further by the application's own
// configure_rink_mask_preparation_pipeline, where the line makes a mask and the launch's
// `stitching.rink_mask_frame_time` names a time: a launch that calibrates then makes its alignment and its
// mask in passes of their own, each with the cameras, the stitcher and one sink that discards.
//
// An error where the document has no pipeline, a sink of the line is no type's name, or the mask's time
// does not read.
absl::StatusOr<std::vector<LaunchPipeline>> PipelinesOf(const YAML::Node& document, const CalibratingLine& line);

// The same of a resolved launch: of the launch's document as the configurator resolves it
// (ProgramLaunch::restored), for the mask's time. A player scan's line (`scan`) has one pipeline, the launch's
// own graph as the application's shaping of a scan's line leaves it: no recording is replayed in it and no
// pass of a mask is made for it. A materialization's line (`materializes`) has one too, shaped by the
// application's function for a materialization: the cameras, a stitcher that only retains the plan's frames,
// and one sink that discards.
//
// THE APPLICATION'S ORDER. The application applies the launch's overlay, then switches the line's sources
// and sinks by their types, then loads the own file of each such section that is on, then applies the
// line's options (PipelineApp.cpp: Configurator::apply_settings_overlay, enable_sections for each,
// load_sub_configs, apply_config_options). A setting of the launch's own that would leave those sections
// other than this document switched by type is refused before this is asked (LineNamesItsSinksOrSources).
// What is left of the launch's own there is the overlay's switch of a section that has a type, which the
// application writes over as the switching here does. So what a rule reads of a source or a sink here is
// what the application's parser is handed.
// What is not shaped here: the own `config-file` of a source's or a sink's section that a layer below the
// launch's brings, which the application expands into sections of their own: those are the application's
// to read.
absl::StatusOr<std::vector<LaunchPipeline>> PipelinesOf(const ProgramLaunch& launch, const CalibratingLine& line);

// Why a launch is not opened for a sink or a source that a setting of its own names, as the words of a
// refusal; nothing where the line's sinks and sources are named by its two options alone. For EVERY line
// the start-up opens, a playing one first of all.
//
// The start-up reads a line's sinks and sources from `--enable-sinks` and `--enable-sources`, and so does the
// AMD launcher: its outputs are the line's sinks whatever a section's switch says (it reads a sink's section
// only for the settings of an output the line names), and it plays such a line. The application switches the
// pipeline's `sink*` and `source*` sections by those two (Configurator::enable_sections: a section is on
// where its `type` is one of the line's and off where it is another; one without a type is left as it is)
// AFTER it has applied the launch's overlay and BEFORE it applies the line's options. So a setting of the
// launch's own can make a sink or a source that no reading of the start-up saw:
// `--options=pipeline.sink5.enable=1` switches an archive on beside whatever the line names, with no word
// from the sinks' side. Refused by name, each with the reason:
//   - an OPTION that names the `enable` or the `type` of such a section: it stands as it is written;
//   - the OVERLAY's `type` of such a section: it decides which sections the line's two options switch;
//   - the OVERLAY's `enable` of such a section that has no `type`: the two options do not switch it. One
//     of a section that has a type is written over by the switching and is not refused;
//   - the OVERLAY's `config-file` of such a section: the application loads it once the sections are
//     switched, and it brings sections of its own. An option's is applied after that and loads nothing;
//   - from either, the two settings that bring sources of another kind:
//     `pipeline.application.use-nvmultiurisrcbin` and a source section's `csv-file-path`.
// Which leaves are the options' is ProgramLaunch::option_keys, the leaves of the options' own layer as the
// resolver makes it: a key is compared as the setting it is, never as it is written
// (`pipeline..sink5.enable`, `.pipeline.sink5.enable` and `pipeline.sink5.enable.` are
// `pipeline.sink5.enable` to the resolver and to the application alike, whose setter drops an empty
// component). The rest of the launch's own rank is the overlay's. Every other question of the start-up
// about what a line names reads the paths of the resolver's ranks or the document's values, which are the
// settings too. A layer below the launch's own is no concern of this: it is in the document before the
// sections are switched, and the start-up shapes the same document (PipelinesOf).
// `benchmark` says that the line is a benchmark's, the stitching benchmark's or the detection benchmark's,
// whose shaping goes through the stitching benchmark's whole: where the application's own shaping of that
// line leaves every sink off but one that discards, a sink's `enable` and `type` are not asked, whichever
// of the options and the overlay names them: the shaping sets both after everything of the launch
// (PipelineMadeAgainOnATimer has the function and how it is asked). Nothing else of a sink is the
// shaping's: the overlay's `config-file` of a sink is loaded before it and is asked as on any line. The
// line's sources are asked as any line's. `scan` says the same of a player scan's line (unit 31f), whose
// shaping is the application's function for a scan; a materialization's line is asked the same way too: its
// own function goes through the scan's whole (StitchingCalibrationMode.h), as the detection benchmark's goes
// through the stitching benchmark's, and leaves of the sinks and the timer what the scan's leaves, which
// amd_calibration_launch_test holds.
std::optional<std::string> LineNamesItsSinksOrSources(
    const ProgramLaunch& launch,
    bool benchmark = false,
    bool scan = false);

// Why a launch whose line says `--show` is not opened for a sink that word switches on, as the words of a
// refusal; nothing where it switches on none the line's sinks do not name.
//
// The application takes `--show` for "the render sink is on": once it has made everything else of the
// launch's pipeline it switches on every `sink*` section of a render type, and adds one where the pipeline
// has none (configurator.cpp, ensure_render_sink_with_scale, at the end of
// Configurator::complete_configuration). A render type is one of two: the one the line's `RENDER` names,
// which `--enable-sinks` has switched on already, and the DRM sink's. The AMD launcher's parser takes
// `--show` only with `RENDER` among the line's sinks, and a line it turns down is no line here; so with the
// word the pipeline is the one without it, unless a layer below the launch's own has a section of the DRM
// sink's type, which the word would switch on and the sinks' side refuses by name once the game is claimed.
// The one structural file a line may name has no such section. Asked of a line that says the word.
std::optional<std::string> ShowSwitchesAnotherSink(const ProgramLaunch& launch);

// Why a resolved launch is not opened for two of its options, as the words of a refusal ("options that the
// two programs apply in two orders: ..."); nothing where no two of them meet. For EVERY line the start-up
// opens.
//
// The AMD launcher's resolver, which the start-up reads a launch with, applies a line's option groups in
// the line's order and, inside a group, its items in the order of their keys
// (hm::config::ResolveProgramConfiguration). The application puts every item of every group into one map
// by its key as written and applies that map in the order of the keys (PipelineApp.cpp,
// apply_pipeline_options; Configurator::apply_config_options). Where two items name settings that do not
// meet, the order decides nothing and both programs read one document. Where two keys that are written
// differently name ONE setting (`a.b` and `a..b`), or one names a setting BELOW the other's (`a.b` and
// `a.b.c`: the later one replaces what the earlier one set, a value by a map or a map by a value), the two
// orders can give two documents: `--options=pipeline.hmaudio.alsa-dest-device.x=1
// --options=pipeline.hmaudio.alsa-dest-device=null` is one value to the resolver, the second group's, and
// a map to the application, whose order of keys puts the longer key last. So a line whose options hold
// two such keys is refused by name, whatever their groups and values: no reading of the start-up is then
// of another document than the application's. The same key written the same way twice is no such pair:
// both programs take the later group's value.
std::optional<std::string> LineOptionsNameOneSettingTwice(const ProgramLaunch& launch);

// The application's statements that PipelinesOf writes a second time for a recording's replay, as they
// stand in PipelineApp.cpp: which launch replays, the detector's section switched off and its interval
// replaced, and the tracker's section switched off for a replay of tracks.
inline constexpr const char* kReplayShapingStatements[] = {
    "if (replay_selection.mode != hm::recording::ReplayMode::kOff && !stitching_calibration_only_ &&",
    "config[\"pipeline\"][\"primary-gie\"][\"enable\"] = 0;",
    "config[\"pipeline\"][\"primary-gie\"][\"interval\"] = app_ctx->telemetry_replay->detector_interval();",
    "if (replay_selection.mode == hm::recording::ReplayMode::kTracks)",
    "config[\"pipeline\"][\"tracker\"][\"enable\"] = 0;",
};

// The application's sentence for a recording's replay on a launch of Program whose game is still to be
// calibrated, and its two statements as they stand in PipelineApp.cpp: the test, asked in every pass once the
// configurator has written, and the sentence. CalibrationOfALaterPart says the sentence before the claim.
inline constexpr char kReplayNeedsCalibration[] =
    "Historical telemetry requires completed, unchanged stitching calibration";
inline constexpr const char* kReplayRefusalStatements[] = {
    "if (app_ctx->configurator().stitching_calibration_required() || app_ctx->configurator().rink_mask_required())",
    "\"Historical telemetry requires completed, unchanged stitching calibration\");",
};

// The rules of the sources' builder for the application's parsed settings, which the builder asks of what
// it is handed. Each refuses with the builder's name (create_multi_source_bin) and is OK where the AMD
// source plays it.
//
// How many sources a launch has: the two cameras, no more and no fewer.
absl::Status SourceCountRefused(unsigned count);
// One camera's source: a recording that plays in a loop, a live source, smart recording, a dewarper, and
// a camera correction that is no flip. Whether the source is a playlist of recorded chapters at all is the
// builder's own to say first: the playlists are the configurator's, made once the game is claimed.
absl::Status SourceRefused(const NvDsSourceConfig& source);

// The rule of the tracker's builder for the tracker as the application parsed it (create_tracking_bin),
// which the builder asks of what it is handed: appearance reassociation, an input handed over as a tensor,
// sub-batches.
absl::Status TrackerRefused(const NvDsTrackerConfig& tracker);

// Those rules asked of a pipeline's document: the settings they read, read as the application's parsers
// read them, and handed to the same functions.
//
// The sources: each `source*` section is read into the place the application's parser fills (a section
// that is switched off leaves what it named in the place the next one is read into); `dewarperN` is the
// Nth enabled source's; `tests.file-loop` makes every source loop. Then the count, then the two cameras in
// their order. A value the parser would not read is left as the parser leaves it.
absl::Status SourcesRefusedIn(const YAML::Node& pipeline);
// The tracker, where its section is on: tracking without the detector (which the builder's side says where
// the detector's section is off), then TrackerRefused. OK where the tracker is off. A pipeline that tracks a
// recording's detections (`tracks_a_recording`) has no detector and needs none: the builder reads the
// recording there (ReplayTracker.h), and what the recording says is asked where the recording is read
// (RecordingLaunch.h).
absl::Status TrackerRefusedIn(const YAML::Node& pipeline, bool tracks_a_recording = false);

// What an AMD side would refuse of one pipeline of a launch once the game is claimed, asked of the
// launch's resolved `document` and that `pipeline` before it: nothing where no side would; else the first
// refusal, in the side's own words. `config_directory` is where the document's file names start, the
// structural file's directory, and `tracks_a_recording` what PipelinesOf says of the pipeline: its tracker
// tracks a recording's detections.
//
// In the order the application asks its sides. Model preparation's steps (ModelSteps.h), each the side's
// own function: `runtime.amd` resolves; every section of the graph names the launch's one device; no
// section but the detector's runs a model; where the cropper is on, the launcher's box for Program reads
// (ProgramSize.h); and where the detector is on, its request reads, its interval is its section's
// (DetectorInterval.h: the section's own number is the launcher's admission's to bound, which Program's
// line is asked elsewhere), and MIOpen can keep its kernels. Then the builders' rules: the sources
// (SourcesRefusedIn) and the tracker (TrackerRefusedIn).
//
// Not asked here, each by its name. What a check of the start-up's own asks: the archives
// (ProgramArchivesNotWritten), the scoreboard's forms, and of a replay everything but the shape it gives
// the pipeline (RecordingLaunch.h). What needs the game claimed: the cameras' playlists, and what a
// recording holds. What the application's own parser of a pipeline's section does not take (a tracker's
// switch that is a word, a dewarper's name with no number): that parser ends the launch, and the readings
// here say nothing of such a value. What only the machine answers: the compile and an inference file the
// compile's own reading refuses, the graph's plugins, the VA plugin, a chapter's header, the device's
// memory.
std::optional<std::string> SidesRefuse(
    const YAML::Node& document,
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory,
    bool tracks_a_recording = false);

// What the AMD launcher turns a calibrating launch down for before it drops anything of the game, asked
// with the launcher's own functions and said in its words ("a launch the AMD launcher refuses: ...");
// nothing where it goes on.
//   - The rotation resolves (hm::program::ResolveCalibrationRotation), for every line.
//   - The angle: a mask is made only for a rotation NVIDIA names (hm::program::ValidateMaskRotation),
//     asked where the line makes a mask and the saved output is not of the launch's rotation already, or
//     the launch is forced. From unit 30c the start-up refuses an angle that six digits do not hold on
//     every line, in the application's own words and before this is asked (turned::AngleNotNamed): the
//     launcher plays its panorama at such an angle, and the application's stitcher is given six digits.
//   - The mask's limits: a mask of a selected time keeps the frame it is made from, within byte limits
//     that are the launch's own settings (hm::stitching::ReadRinkMaskInputLimits).
// The places of the reference pair and of the mask's frame in the recording are not asked here, where no
// recording is opened: CalibrationFrameOutsideRecording asks them, for a game whose cameras are saved.
std::optional<std::string> LauncherTurnsDown(const ProgramLaunch& launch, const CalibratingLine& line);

// Why a launch is not opened for the number of frame pairs its calibration is solved from, as the words of a
// refusal; nothing where both programs take one number. The AMD launcher resolves the count by layers, and
// in a layer the stitcher's own key (`pipeline.hmstitcher.calibration-frame-count`) wins
// (hm::program::ResolveCalibrationFrameCount). The application's configurator, as on NVIDIA, takes it from
// the game's saved calibration or from `stitching.calibration_frame_count`
// (hm::stitching::saved_or_environment_stitching_calibration_frame_count), writes that over the stitcher's
// key, and reads a line's own key only against a saved frame plan. A line the two would solve from another
// number of pairs is refused, by both numbers: a launch the application played would have calibrated
// otherwise than its line says, without a word. So is a count the application's reader refuses (a saved
// one that conflicts with the settings'). For a launch the start-up sees solving.
std::optional<std::string> FrameCountReadTwoWays(const ProgramLaunch& launch);

// Why a launch that calibrates is not opened for one of the two variables a desktop sets for a calibration
// (HM_MAX_CONTROL_POINTS, HM_STITCH_CALIBRATION_FRAME_COUNT), in the AMD launcher's words; nothing where
// each is unset or is the number the launch's settings give. Both programs end a calibrating launch whose
// environment names another number, the application once it holds the game. For a launch the start-up sees
// calibrating.
std::optional<std::string> CalibrationVariablesConflict(const ProgramLaunch& launch);

// Why a solve of this process would not begin, as the words of a refusal; nothing where it would: a tool
// of Hugin's that every solve of the launch's settings runs is not found, by the stitching library's own
// rule for each (an executable its variable names, else the tool in /usr/bin, else on the PATH:
// hm::stitching::HuginProject::ResolveExecutable). Every solve runs `pto_gen`. With the mapping the baseline
// has (`stitching.mapping_backend: nona`) it also runs `autooptimiser` and `pano_modify`, and then renders:
// with the in-process renderer (`stitching.canvas_renderer: native`) through `pano_trafo`; with Hugin's own,
// and for a framing that crops by the content whatever renderer is named, through `nona` and `enblend`.
//
// Not asked, because nothing knows it before the solve: `nona` and `enblend` where the in-process renderer
// declines a view; a tool that is there and fails. For a launch the start-up sees solving.
std::optional<std::string> SolveToolMissing(const YAML::Node& document);

// Why a solve of this process would not begin for its matcher's model, as the words of a refusal; nothing
// where the library has the model or names an asset for it. Where a launch looks for control points the
// application asks the stitching library which asset the matcher's graph is, for the provider the settings
// resolve and for the processor beside the GPU (PipelineApp.cpp, behind complete_configuration;
// hm::stitching::feature_matcher_asset_to_ensure), and the library's answer is a status that needs no
// network. AKAZE has no model. SuperPoint with LightGlue and LoFTR have an asset, which the application then
// verifies in the account's store or fetches: nothing is refused for them here, and a fetch that fails ends
// the launch behind the game's writes. DeDoDe with LightGlue has no asset: a model that is not in the store
// ends the launch there by the library's own status ("Missing native calibration model ..."), and so does
// any matcher whose model a variable names (HM_NATIVE_MODEL_DIR and each matcher's own) where the named
// file is not there. On a forced line that is behind the forced clean, which has removed the saved
// calibration. Said here first, in the library's words. For a launch the start-up sees solving.
// kMatcherModelStatements names the application's two statements this follows, and
// amd_calibration_launch_test holds each to standing once in the application's source.
std::optional<std::string> SolveMatcherModelMissing(const YAML::Node& document);
inline constexpr const char* kMatcherModelStatements[] = {
    "if (!stitching_materialize_selected_frames_ && app_ctx->configurator().stitching_matcher_model_required()) {",
    "HM_ASSIGN_OR_RETURN(matcher_asset, hm::stitching::feature_matcher_asset_to_ensure(matcher, model_provider));",
};

// Why a solve of this process, or a view edit (`reframes`), would not begin for one of the stitching
// library's four diagnostic switches, as the words of a refusal; nothing where each is unset or one of its
// values. A solve with the mapping the baseline has and the in-process renderer, and a reframe with that
// renderer, refuse, where they begin and so behind the game's writes (the calibration reserved; for a view
// edit the configurator stages, the request staged under a new owner with its view), a value of
// HM_STITCH_ARTIFACT_FORMAT, HM_STITCH_VALIDATE_STAGED_FILES, HM_STITCH_HANDOFF or HM_STITCH_VERIFY_HANDOFF
// that they do not know (HuginProject.cpp, refuse_unknown_render_switches, which ConfigureOnce and Reframe
// call). Asked here with the library's own two readers
// (hm::stitching::PanoramaArtifactFormatFromEnvironment, HuginProject::DiagnosticSwitch) and said in their
// words, for a launch the start-up sees solving or framing again. A solve or a reframe whose renderer is
// Hugin's, and a solve whose mapping is another, read none of the four, and neither does this.
std::optional<std::string> SolveSwitchUnknown(const YAML::Node& document, bool reframes = false);

// What the start-up sees, before the game is claimed, of the calibration a launch makes: by the game's saved
// state as it reads it without a lock, by the line and by the environment. It is a reading and no promise:
// the application's configurator decides once it holds the game, and it alone finds a game stale (a file
// of the alignment older than what it was made from).
struct SeenCalibration {
  // The alignment is made: the solve's stages run.
  bool solves = false;
  // A rink mask is made.
  bool masks = false;
  // The saved alignment is framed again (unit 30g, ViewEditLaunch.h): a saved request to do so is played,
  // or the configurator stages one itself on a calibration that is complete, for a view that is not the
  // one the layers below the line give (the width a line names, at the maps' own width too) or for saved
  // maps of other limits than the launch's. No stage of a solve runs; a mask is made where the line makes one.
  bool reframes = false;
  // The saved maps are of another canvas width than the launch's settings ask for.
  bool other_canvas = false;
  // The launch makes the alignment for that width alone: on a game that saves no state of its calibration
  // the configurator stages no request, finds the maps not the launch's and solves.
  bool solves_for_the_canvas = false;
  // On a calibration that is complete whose maps are of another width: the choice of the solve that is not
  // the layers' own (LaunchAgainstItsLayers::other_solve). The configurator then stages no view edit, and
  // the stitcher would make the alignment again from its input: a solve, which stays a later part's.
  std::string other_solve;
  // The application calibrates in the graph the launch asks for, which it then keeps or makes again, and
  // not in passes of their own before that graph: every calibration but one whose mask is of a selected
  // time, and a completion a desktop asks for of a game that needs none.
  bool in_its_own_graph = false;
  // Why the launch calibrates, in a few words; empty where nothing shows that it does.
  std::string why;
  // The alignment is made and the application's configurator takes the game's saved output out of its
  // document first, the scoreboard's corners with it, before it configures the graph the launch asks for.
  // By its code it does so in four places, and the start-up says so of three, where its own reason for the
  // solve is that place's: the clean of a forced line, made unless the line names an owner under which the
  // calibration is pending with its files marked as removed already; the cleanup of a calibration that is
  // pending under its owner with its files not yet removed; and its canvas check, which asks for a new
  // generation where a file of the alignment is missing and one of the six mapping files is left
  // (SolveCannotReplaceTheSavedOutput has the same test). A launch of each has shown it, by the page the
  // cropper of the graph made again then opens (ScoreboardLaunch.h). The fourth is its rotation rule, which
  // it asks of every launch that may calibrate and which takes the output's name and the corners out of the
  // document for a launch at another rotation than the saved output's: no launch has played a new
  // alignment that also turns, and this member says nothing of that rule (`turns` leaves it as it was).
  // Every other solve is said to leave the document its corners: shown of a game with none of its mapping
  // files left, whose cropper was handed them and asked nobody (shown_to_keep_the_saved_output); and said
  // of what no launch has played, whatever the configurator would make of it: a game without saved
  // cameras, a line whose reference is another time, a calibration pending from a stage with its files
  // marked as removed or under no owner, a status that is neither pending nor complete, saved maps of
  // another canvas width, and a new alignment on a launch that also turns.
  bool retires_the_saved_output_first = false;
  // The alignment is made with the saved output left in the configurator's document, in the one form of such
  // a launch that a launch has shown: a calibration saved as complete under an owner, a file of its
  // alignment missing and none of the six mapping files left, at the game's own reference and the saved
  // maps' own canvas width, on a launch that does not turn the saved output. Launched so with a rink mask
  // of the first frame, the application handed the cropper of each graph the corners of the output it
  // replaced and asked nobody. Of every other solve that is said to leave the document its corners no
  // launch has been made, and the configurator's code takes the saved output out first for some of them: a
  // refusal over such corners says which of the two its launch is.
  bool shown_to_keep_the_saved_output = false;
  // The line names a reference that is another time than the game's: the application's configurator then
  // saves a pending calibration under a new owner, whatever else the launch is (CountIsNotTheSavedGames).
  bool another_reference = false;
  // The launch turns the saved output (unit 30c): its rotation is not the one the game's saved rink mask,
  // stitched still and scoreboard corners are of, by the configurator's own rule, which drops them once the
  // game is claimed (turned::SeeTurn). A line that makes a mask then makes it (`masks`); the panorama's line
  // without one makes nothing and has written its game all the same.
  bool turns = false;
  // What the reading of the turn saw: the launch's angle, the game's record and its saved output's rotation.
  turned::Seen turn;

  bool Calibrates() const {
    return solves || masks || reframes || in_its_own_graph;
  }
  // The launch writes its game before the first AMD side is asked: it calibrates, or it turns.
  bool Writes() const {
    return Calibrates() || turns;
  }
};

// Reads it. `completion_asked` is the desktop's word for a calibration it left pending
// (HSTREAM_CALIBRATION_PENDING=1), under which the application calibrates in its own graph whatever the
// game holds. An error where the saved state, the mask's time or the turn does not read.
//
// A game's calibration is its files first: the saved cameras with their offsets and the alignment's files
// (hm::program::InspectSavedProgramCalibrationInputs). The state a desktop or the AMD launcher saves beside
// them (`hstream_ui.stitching_calibration`) is read where the game has one; the application, as on NVIDIA,
// saves none for a first solve of its own, so a game without one is not thereby uncalibrated.
// The alignment is made for `--force-reconfigure`, for a game without its saved cameras or short of a file
// of its alignment, for a reference the line names that is another time than the one the game's
// calibration has, for a saved state that is pending under an owner and whose files are not yet removed,
// for one that is pending from another stage than the mask's, and for one that is neither pending nor
// complete.
//
// A PENDING STATE UNDER AN OWNER. The configurator removes the files of every pending generation that has an
// owner and is not marked as cleaned (`artifacts_invalidated` not true), whatever its stage, and makes its
// alignment again: from its input, or from its control points on where the stage is `features`
// (Configurator::complete_configuration: `auto_clean_pending_invalidation` asks for no stage, and the stage
// only says how much is removed). A program leaves that state: the planner writes `artifacts_invalidated`
// false exactly where it plans a cleanup and keeps the saved stage, so a preset saved on a game that was
// pending from its mask, or a Play that ends between the publication and its cleanup, leaves `pending`,
// `rink-mask` and no mark under the owner. Such a state is a solve here. With the mark (a desktop's claim for
// a mask alone, the configurator's own) the stage decides: another stage than the mask's is a solve, and the
// mask's is decided by the mask, below. The flag is read as the configurator reads it: 0, 1 or a YAML
// boolean.
//
// THE MASK. Else, where the line makes a mask, the mask alone is made where the configurator would not
// play the saved one. Its test is the stitching library's (ConfigureStitching.cpp, the visit of a current
// field mask, and Configurator::setup_stitcher_and_masks for the frame a timed mask keeps), which runs
// under the library's locks and with the alignment's identity. What of it can be read without a lock and
// without writing is read here, a second time, and amd_calibration_launch_test has a row for each:
//   - the mask's file is there (the launcher's reader: a regular file that is not empty);
//   - where the environment asks for the review of an ice mask (HSTREAM_RINK_MASK_PAINT_FLOW at exactly 1,
//     the library's own test, rink_mask_review_requested), the mask is marked reviewed
//     (`rink.mask_frame.manually_reviewed`, a boolean of the frame's record; none where the record is
//     none, is no map or holds no boolean). It is the library's first condition ("Detect the ice mask for
//     manual review"), and the configurator's question of a line that makes a mask passes through it
//     (is_field_mask_configured_for_stitching_config loads the mask with the review required): a saved
//     mask that is not marked is made again under the review's prompt. So a launch that makes a mask under
//     that variable, of a game whose mask is not marked, is seen to calibrate here, on Program's line and
//     on the panorama's with its mask alike: the mask is made again under the review where the calibration
//     has an owner, and the launch is refused by name where it has none (PromptLaunch.h). The AMD launcher
//     reads the same mark in Program's path, where it opens the review of the saved mask itself before it
//     plays, with no calibration (hm::stitching::review_saved_field_mask). A line that makes no mask is not
//     asked;
//   - it is of the launch's frame time: the record of its frame (`rink.mask_frame`) is a map where there
//     is one, and its `selection` is the time the launch resolves (SavedMaskIsTheLaunchs; a mask made
//     before the frame was recorded is the automatic one);
//   - a mask of a selected time has the record of the frame it was made from: `recording_time_ns`, a
//     number that is not the largest, and `sources`, two entries that each name a `video` and a second
//     that is finite and not negative;
//   - the game's settings name the stitched output the mask is of (`rink.stitched_output_generation`, as
//     text);
//   - a mask of a selected time keeps the frame it was made from, for the mask a rotation makes again:
//     the record names it (`input_id`) and its files are there (hm::stitching::RinkMaskInputFilesAvailable,
//     the library's own, which opens no lock and writes nothing).
// NOT read here: that the output's name and the kept frame are of the alignment the game holds NOW. The
// library resolves that identity under its lock, with a pass over the maps where their sidecar does not
// bind them; a game whose alignment was made again without its output is seen as a playback here, its mask
// is made behind the claim, and that mask's publication is refused with the game as it was, by every launch
// that makes its mask until one with `--force-reconfigure`. A solver's choice changed under the start-up's
// sight leaves such a game where the game has no owner (ChoiceIsNotTheSavedCalibrations). Nor the kept
// frame's own bytes and precision, and the mask's canvas.
// What the saved state says of the mask (`rink_mask_status`) decides nothing, as in the configurator: a
// completion a desktop asks for of a complete calibration leaves `rink_mask_status: pending` and
// `artifacts_invalidated: true` in the game with the mask as it was (Configurator::complete_configuration,
// claim_runtime_calibration), which nothing clears, and the application plays that mask. The AMD launcher
// goes by the saved state there and makes the mask again.
//
// The mask's time is the one the configurator resolves (ProgramLaunch::restored): a time an earlier launch
// generated into the game's settings is taken back first.
//
// The reference: the application's configurator publishes the calibration as pending from its input where
// the line's time is another than the game's (Configurator::reconcile_stitch_frame_time_override). Which
// time the game has is read with the stitching library's readers, as the configurator reads it: the
// reference a saved calibration is bound to (checked_stitch_frame_reference), else the game's own
// `stitching.stitch_frame_time`, else the one of the layers below the game (private_stitch_frame_time).
//
// THE TURN (unit 30c). The launch's rotation of the stitched output is read against the game's record of
// the rotation its mask was made for and against its saved output's own name, by the configurator's rule
// (turned::SeeTurn, which amd_turned_launch_test holds to the configurator's own function row by row). A
// launch that turns has its saved mask dropped once the game is claimed: where the line makes a mask and
// nothing above made one, the mask alone is made, as for a game that has none, in passes of its own where
// it is of a selected time; where the line makes none (the panorama alone), nothing is calibrated, and
// `turns` says that the game is written all the same. `why` then says why it turns.
absl::StatusOr<SeenCalibration> SeeCalibration(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool completion_asked);

// Why a solve is not opened on a game whose saved output it could not replace, as the words of a refusal;
// nothing where the solve can publish its rink mask.
//
// The stitching library replaces a saved stitched output that is complete only for a calibration that is
// pending under an owner (ConfigureStitching.cpp: "Cannot replace a completed stitched-output generation
// outside a pending calibration epoch"). A solve without an owner therefore finishes only where the saved
// output is out of the way first, and the configurator drops it where the saved maps fail its check
// (Configurator::invalidate_canvas_dependent_cache_if_needed). That check asks for a new generation only
// while a mapping file is left (check_canvas_constraint_locked_impl: `requires_regeneration` is whether one
// of the six exists): a game with none keeps its saved output, its alignment is made again with nothing
// removed, the new alignment's mask cannot be published, and every later launch ends the same way. So
// refused here: a launch the start-up sees solve, not forced (a forced clean removes the output), on a
// game whose saved state names no owner, whose settings name a stitched output
// (`rink.stitched_output_generation`) and which has none of its mapping files left (the six names of
// hm::stitching::required_stitch_artifact_names that begin with `mapping_`). The solve has no owner where
// the line's reference is not another time than the game's (the configurator publishes that one under a
// new owner) and the launch's reference is the recording's beginning or the game's own saved key (else the
// configurator's claim stages a new owner for it: Configurator::complete_configuration,
// claim_runtime_calibration).
std::optional<std::string> SolveCannotReplaceTheSavedOutput(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// Why a launch is not opened for a pipeline that is made again on a timer, as the words of a refusal; nothing
// where the launch asks for none. The application's own parser takes `pipeline.tests.pipeline-recreate-sec`,
// the sample application's test setting, and where it is not nought the application destroys its pipeline
// every so many seconds and makes it again (PipelineApp.cpp, createMainLoop). No launch of the one
// application has played that, no side is asked about a pipeline that is made a second time on a timer, and
// what model preparation keeps for one pipeline (the detector's check, a replay's count, the panorama's
// copy) is kept once. So a launch whose settings resolve the key to anything but the number nought is
// refused by name, on every line, whichever layer names it, until a unit plays a timed remake. The AMD
// launcher does not read the key and plays such a line.
//
// A BENCHMARK'S LINE (`benchmark`) is asked of its document as the application's own function leaves it,
// here and in LineNamesItsSinksOrSources: the application shapes that line's pipeline after the line's
// options (hm::pipeline_internal::configure_stitching_benchmark_pipeline, through use_only_fake_sink: every
// `sink*` and `hmaudio*` section off, one sink that discards, the timed remake and the loop at nought), so
// what it sets no setting of the launch has a say in. The start-up shapes its copy of the document with that
// function itself: nothing of it is written a second time, and a change of the function changes the answers
// here. The detection benchmark's own function (configure_detection_benchmark_pipeline) calls that one
// whole and then switches the detector on: of the sinks and the timer it leaves what that one leaves, which
// amd_calibration_launch_test holds.
//
// A PLAYER SCAN'S LINE (`scan`, unit 31f) is asked the same way, of its document as the application's
// function for a scan leaves it (hm::pipeline_internal::configure_stitching_player_scan_pipeline, which
// goes through use_only_fake_sink too and is called after the line's options).
std::optional<std::string> PipelineMadeAgainOnATimer(
    const ProgramLaunch& launch,
    bool benchmark = false,
    bool scan = false);

// Why the panorama's line is not opened for what it says of a recording, as the words of a refusal; nothing
// where the application reads it. Once the game is claimed the application reads the replay's selection and
// the planned camera's launch of EVERY line, the panorama's included, and ends the launch where one does
// not read (PipelineApp.cpp: hm::recording::ReadReplaySelection, hm::tracking::ResolveLookAheadLaunch, the
// second asked as of a graph that is not Program's and replays no tracks). Program's line is asked both by
// its own questions (RecordingLaunch.h); this is the panorama's, in the readers' words.
std::optional<std::string> PanoramaLineReadsNoRecording(const ProgramLaunch& launch);

// Why a launch is not opened for the calibration the start-up sees it make, as the words of a refusal;
// nothing where it is opened. A bullet that names a part (30c, a later part of 30d) is that part's of the
// plan's unit 30; what a saved frame plan and a manual set are refused for is no later part's, and a bullet
// that is final says so:
//   - a view edit that is not this launch's to play (unit 30g opens the one that is; ViewEditLaunch.h): a
//     saved request on a line of another reference or on one that names the canvas width; a request that
//     does not read, whose owner is not the launch's, whose settings the library would not frame, or one of
//     whose tools is missing; a request whose alignment's files are not there; and a calibration pending
//     from the stage `canvas` with no request. A forced line of a game with a request is no view edit: the
//     configurator cancels the request and the launch is a forced solve's;
//   - a view edit the configurator would stage itself (a view that is not the layers' below the line, or
//     saved maps of other limits than the launch's, on a calibration that is complete: ViewEditLaunch.h,
//     LaunchAgainstItsLayers) where the saved calibration is no source of one as far as the start-up reads
//     (CompleteCalibrationIsNoSource), where a file of its alignment is missing, where the launch's settings
//     are ones the library does not frame, and where a tool is missing;
//   - a view edit on a launch that turns the saved output (no part's yet; a row of the cutover's gate): the
//     configurator asks its rotation rule only of a launch that finds no request to frame again, so the turn
//     is left to the request's passes, whose commit drops the saved output; the AMD launcher plays that,
//     and no launch of the one application has framed a view at another rotation than its saved output's;
//   - a camera framed by the rink map behind a view framed again (final; RinkFramingLaunch.h): the reviewed
//     map is of the view the launch replaces;
//   - a scoreboard that would find no corners behind a view framed again, on a launch with nobody to ask
//     (prompts disabled, or a detached run): a view framed again is a new stitched output, the commit of its
//     passes retires the corners the game has saved, the four zeros that switch a board off among them, and
//     the launch's cropper finds none at its first picture. Unit 30d plays that behind a new alignment: the
//     selector's page, the four zeros saved, and the run that asks nobody. Behind a view edit unit 30n plays
//     the page, by the desktop's main window's line of a saved request, and such a launch goes on to the
//     scoreboard's own question; the two answers with nobody to ask are played behind no view edit and stay
//     refused. Where the launch's
//     own layer names corners (its overlay: a comma ends an option's value), which are not the game's and
//     would be drawn at on the view the launch leaves, the refusal is that unit's for such corners, in its
//     wording for a view edit ("drawing a scoreboard at corners of the output a view edit leaves: ..."),
//     and is final: the calibration's closed table refuses the same line behind it, by the key's name
//     (CalibrationNamesOutsideItsTable), the board drawn or not. Asked last, behind the replay's question;
//   - saved maps that do not fit the launch's limits on a launch that makes its alignment again for another
//     reason than a forced line's word: a pending calibration, a missing file, and a launch one of whose
//     choices of the solve is not the layers' own, for which the configurator stages no view edit and the
//     stitcher makes the alignment again from its input under an owner it reserves: A SOLVE, NOT A VIEW
//     EDIT (two launches showed it as far as the optimizer). A forced line makes the calibration again at
//     the launch's width (unit 30e): its clean removes the saved output first. On a line whose reference is
//     another time than the game's, a forced one among them, the configurator publishes a request to frame
//     the saved alignment again beside the pending calibration: a launch of the one application solved at
//     the new reference, framed the alignment again in a pass of its own and ended with status 10 ("Rink
//     mask preparation did not produce a reusable mask") once its third pass had made the mask: the
//     application ends a launch whose preparation takes three passes. On a game that saves no state the
//     launch makes the alignment again at that width (SeenCalibration::solves_for_the_canvas);
//   - A SAVED FRAME PLAN (`stitching.calibration_frame_selection`) on a line that names a frame count of
//     the command line's rank that is not the plan's number of pairs, or a reference that is another time
//     than the game's. For another count the configurator removes the plan and publishes the game as
//     pending (Configurator::reconcile_selected_frame_count_override): refused by name. Another reference
//     it refuses before it writes (Configurator::reconcile_stitch_frame_time_override): said here first in
//     its words (kPlanFixesTheReference), behind the claim's own refusal where the saved calibration is
//     bound to a reference under the owner the line names (SavedCalibrationBindsAnother has that rule).
//     Asked of every line the start-up opens, a playing one included: neither is a solve the start-up
//     sees. Of the count's four spellings the last one in the configurator's order that the line names
//     counts, as there.
//   - MANUAL CONTROL POINTS (`stitching.manual_control_points`) on a line whose reference is another time
//     than the game's. An edited match set belongs to the reference it was made at. For such a line the
//     configurator publishes the game as pending from the input stage at the line's reference and keeps
//     the matches (Configurator::reconcile_stitch_frame_time_override: only a frame plan stops it), cleans
//     that pending generation, and the stitcher then refuses the set of the game's file as it stands by
//     then: the game would be left pending under a new owner, with no maps. Refused by name. With a plan
//     beside the set the plan's refusal above is said first.
//   - What a game saves for a solve, on a launch that solves: SavedSolveInputsRefused, below. A
//     materialization's line (unit 31f: `line.materializes`) retains a plan's frames and solves nothing: it
//     is not asked that. A plan without its retained frames is what that line is for; manual control
//     points and frames that are retained already stay refused for it, by name; and the plan's count and
//     reference are asked of it as of any line.
//   - a prompt of a calibration that has no owner (final; PromptLaunch.h): a launch that calibrates with
//     HSTREAM_RINK_LEVELING_FLOW, HSTREAM_PROJECTION_CROP_FLOW or HSTREAM_RINK_MASK_PAINT_FLOW asking for a
//     prompt, which the stitching library takes each to do where its value is 1, and whose stitcher the
//     application's configurator would give no owner. The library answers a leveling and a crop only for a
//     calibration that has one, and the solve would end at its prompt after the game is written; the AMD
//     launcher reserves an owner for every calibration. Under an owner the launch is opened: the solve and
//     the mask's making wait for their operator's answer with no deadline, on the stitcher's worker. Such a
//     launch that is asked its leveling or its crop is also asked for Hugin's nona and enblend, which an
//     answer can call for. Under the ice mask's variable a saved mask that is not marked reviewed is one
//     the launch makes again (SeeCalibration, the mask), under the review's prompt; the AMD launcher opens
//     the review of the saved mask before it plays, with no calibration.
//   - NO PART'S, AND NOT TO BE OPENED: a recording's replay on a launch of Program that calibrates, with or
//     without a camera planned over it. A replay is played on a game whose calibration is complete
//     (RecordingLaunch.h). Over one that is still to be made the application ends the launch, in every
//     pass, once it holds the game and its configurator has written (kReplayRefusalStatements), and the AMD
//     launcher ends it before it reserves a calibration, in a sentence of its own. So the start-up says the
//     application's sentence (kReplayNeedsCalibration) before the claim, with the game and why it would be
//     calibrated. A game only the configurator finds stale meets the same sentence behind the claim. A
//     selection that does not read is the playing line's to refuse, in the launcher's words.
// And of a launch that turns the saved output (`seen.turns`, unit 30c), on Program's line, two things in
// the turn's own name, each asked with the turn's reading (TurnedLaunch.h):
//   - a recording's replay: a recording's detections and tracks are of the output the launch leaves. This
//     stays refused whatever a later part opens of a calibration before a replay, so it is asked first;
//   - a scoreboard that is drawn or read at corners of the stitched output (30d): the configurator retires
//     the corners with the output they were chosen on, and the launch's cropper would ask for them at its
//     first picture. A launch that also makes its alignment is asked by the solve's question above.
//
// OPENED (units 30b, 30g and 30m), and so asked nothing here: an archive or a preview on a launch that
// calibrates in the graph it asks for, and a managed run of Program's line that calibrates; a view framed
// again under either (with a mask of a selected time in two passes into nothing, the outputs the third
// graph's alone); and a calibration that is asked a prompt under either. Where the application retires that
// graph for the calibration and makes it again, the outputs of the first one are closed and those of the
// second are the launch's (CalibrationRecord.h, OutputsOf). Where it keeps the graph (a launch that is not
// paced, with its start and its reference at the recording's beginning), the outputs are that graph's own
// since unit 30m: a stitcher that made the alignment there says its caps a second time, with its canvas's
// size, and the sides hand them on behind the batch demux, which makes nothing of them by itself
// (LaterCaps.h). On such a graph a view framed again and a calibration that is asked a prompt are played
// into the sink that discards and under a preview alone (unit 30m's second part), and STAY REFUSED with an
// archive on the line or in a managed run: no launch has played either there. That refusal is a question of
// its own, which the start-up asks behind this one (ViewEditOrPromptOnAKeptGraph, below), and rows of
// amd_playing_sides_test hold it for the two. What a line's outputs ask of its settings is asked of every Program line,
// a calibrating one included, by the questions of the outputs themselves (Startup.cpp).
// `managed` says that the launch is a managed run (HSTREAM_JOB_MANIFEST): refused of the panorama's line.
// Without the job's flag that line writes no archive and records nothing, so that a run of it has nothing
// to publish, and the start-up takes it under a manifest for no line before it asks this. With the flag it
// is the stitched-only job (JobLaunch.h, unit 31g), whose run publishes its archive. The panorama's line
// makes no rink mask, so a stitched-only job the start-up sees calibrate makes its alignment or calibrates
// in the graph it asks for, and is refused by the job's own name before this is asked (JobNotPlayedYet):
// the sentence here is said of no line.
std::optional<std::string> CalibrationOfALaterPart(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    bool managed = false);

// The configurator's refusal of a line's reference that is another time than the one a game with a saved
// frame plan has, as it stands in configurator.cpp (Configurator::reconcile_stitch_frame_time_override):
// amd_calibration_launch_test holds it to standing there once.
inline constexpr char kPlanFixesTheReference[] =
    "The saved player-rich frames fix the reference time. Restore that time or explicitly change the frame count "
    "to replace the selection; the saved frames have been preserved.";

// Why a launch that makes the alignment is not opened for what the game saves for a solve, as the words of a
// refusal; nothing where the game saves none of it, and nothing where the stitcher would take what it saves.
//
// A game can save what its calibration is solved from: MANUAL CONTROL POINTS
// (`stitching.manual_control_points`: an edited match set with its retained frames), A FRAME PLAN
// (`stitching.calibration_frame_selection`) and THE FINGERPRINT OF ITS RETAINED FRAME INPUTS
// (`stitching.calibration_frame_inputs_fingerprint`). The stitcher reads them from the game's own file
// where it starts, once the game is written, and a precondition that fails ends the launch there
// (stitcher.cpp, StitcherPriv::initialize_calibration_frame_selection). Its preconditions are asked here
// first, in its order and its words, each with the stitching library's own reader:
//   - a manual set: the reference reads (hm::stitching::manual_control_point_fingerprint), the set loads
//     (hm::stitching::LoadCalibrationMatches), is an edited one, belongs to the game's cameras, their
//     synchronization, the reference, the count and the matcher
//     (hm::stitching::ValidateCalibrationMatchInputs), and to the saved plan
//     (hm::stitching::player_frame_selection_fingerprint);
//   - the fingerprint of retained inputs: one value, and a plan beside it;
//   - a plan: it parses (hm::stitching::ParsePlayerFrameSelectionPlan), its recordings and their context
//     are the game's (hm::stitching::validate_player_frame_selection_sources), its number of pairs is the
//     count the configurator gives the stitcher, the fingerprint beside it is its own, and its retained
//     frames are there and whole (hm::stitching::LoadPlayerFrameInputs).
// Eight of those are tests the stitcher states itself, between its calls of the library, and are written
// here a second time with its words: that a set is an edited one and of the saved plan, that the fingerprint
// is one value, has a plan and is the plan's, that the plan's count is the stitcher's, and that the frames
// a fingerprint names are there and whole. No test holds them to the stitcher's source, which is the shared
// plugin's, in a package whose build file names no source by itself; the rows of amd_calibration_launch_test
// hold seven of them here, on a plan and a set the library's own writers made. The eighth, that the frames
// are whole, cannot be met through the library's loader, which returns the plan's count of pairs or an
// error.
//
// THE FILE IT IS ASKED OF. The stitcher reads the game's file after the configurator has published the
// launch's choices into it, and a manual set is bound to the matcher that file names then. So the readers
// are given the saved file with the calibration's choices as the library's preparation leaves them
// (hm::stitching::PrepareCalibrationBackendChoices, on copies), and the count is the one the configurator
// writes into the stitcher's own key (hm::stitching::saved_or_environment_stitching_calibration_frame_count
// of the document it resolves), not the line's. The saved file holds the game's own reference: what the
// configurator makes of the file for a line whose reference is another time is not asked here, and a
// manual set on such a line is CalibrationOfALaterPart's to refuse before this is asked. A fingerprint of
// retained inputs without a plan is refused here on every line that solves, such a line among them: the
// configurator keeps it there too, and the stitcher refuses it whatever the reference.
//
// WHAT IS NOT ASKED. The stitcher loads a manual set and a plan's retained frames with every still's bytes
// verified (the matches' images, and the store's full validation, which hashes every PNG: 0.37 s for two
// pairs in a launch). Here the set is loaded without its images and the store is asked for its inspection
// validation (hm::stitching::PlayerFrameInputValidation::kInspection: the bundle's manifest and its
// thumbnails), so a still that was changed or removed since it was retained ends the launch behind the
// claim. A game whose own file spells its reference in a way the stitcher's strict reader does not take ends
// there too ("Invalid first calibration frame"), with a plan as without one.
//
// A PLAN WITHOUT ITS RETAINED FRAMES is another solve, by the clock the plan records (unit 30i). The plan of
// a scan that wrapped names its clock (scan::kWrappedScanClock), which is what every scan of the present
// desktop leaves: the stitcher captures one pair and plans the plan's stills as inputs it reads from the
// recordings where the solve wants them, each by ffmpeg at the pair's own source time; the solve then retains
// the frames, so the next solve of the same selection is the solve from retained frames above. That is the
// Stitching Experiments dialog's own first solve of a Players candidate, and it is opened: the stitcher's
// planning is asked before the claim with the library's own function
// (hm::stitching::EndRelativeCalibrationInputs, which decodes nothing), of the game's file as the stitcher
// finds it and with its count, and what it refuses is said in its words: ffmpeg that is not on PATH, a PNG
// compression level outside 0 to 9, cameras' flips that do not read. A clock the stitcher does not know is
// refused in the stitcher's sentence. What cannot be asked is a still's decode: one that fails ends the
// launch behind the claim, with the game written. A plan that names NO clock stays refused by name: the
// stitcher then takes the plan's pairs from the stream, by each camera frame's decoded identity, which no
// launch of the one application has shown.
std::optional<std::string> SavedSolveInputsRefused(const ProgramLaunch& launch, const SeenCalibration& seen);

// A VIEW FRAMED AGAIN asks a plan's retained frames too (unit 30g). The stitching library frames an
// alignment that was solved from a saved frame plan only where the game keeps the plan's bundle: its staging
// of a request and its validation of a saved one ask for it once the configurator has the game
// (StitchingReframe.cpp, validate_selected_inputs), and a launch they refuse ends there. Why they would
// refuse, in the library's words; nothing where the saved maps' record names no plan, and nothing where the
// bundle is there. In the library's order: the record's plan; the game's own, which has to read and be the
// record's; the fingerprint of the retained frames, which has to be the plan's where the game names one;
// the bundle. The plan is read from the layers below the line, which is the document the configurator
// stages from, and the bundle by the store's inspection, as a solve's is; the representative pair's two
// hashes are the library's to compare behind the claim.
std::optional<std::string> ViewEditInputsNotRetained(const ProgramLaunch& launch);

// The calibration's reference of a launch whose line names none, as the application's configurator leaves it
// in the document it has loaded: a document that holds `stitching.stitch_frame_time` alone, or nothing of it
// where neither a layer nor a claim names one. Where the saved calibration's claim is bound to a reference,
// the configurator writes that one over the layers when it loads the game, in the spelling the library's
// checked reader gives it (Configurator::load_config, hm::stitching::checked_stitch_frame_reference); the
// launch's own options and overlay are applied behind the game's load and still say theirs over it. So the
// order is the launch's own leaves, then the claim, then the layers. The checked reader is asked of every
// launch, as the load asks it, and where it refuses the game its refusal is the answer: the configurator
// ends the launch there, for a claim's reference that does not read or the game's own key at another time
// than the claim's. Two questions read the reference so: where a calibration's frames are in the recording
// (CalibrationFrameOutsideRecording), and what the saved calibration binds a launch to
// (SavedCalibrationBindsAnother), and whether the application keeps the graph a launch calibrates in
// (TheCalibrationKeepsItsGraph).
absl::StatusOr<YAML::Node> ReferenceAsConfigured(const ProgramLaunch& launch);

// Whether the application keeps the graph a launch calibrates in, and goes on playing in it: a launch the
// start-up sees calibrate in the graph it asks for (SeenCalibration::in_its_own_graph) that is not paced,
// plays from the recording's beginning and has its calibration's reference there
// (hm::pipeline_internal::stitch_frame_rewind_candidates, which the application asks with its start, its
// reference and its pace). Any other graph that calibrates is made again once its calibration is complete.
//
// The outputs of a kept graph are that graph's own since unit 30m, and nothing is refused for them here: the
// question unit 30b asked of them (OutputsOnAGraphTheCalibrationKeeps) is gone. Five things of a kept graph
// are still refused by name, each by a question of its own, because no launch has played them: under an
// output the scoreboard's page at such a graph's first picture (ScoreboardLaunch.h,
// ScoreboardLine::kept_under_outputs); with an archive on the line or in a managed run the layout's variable
// (ScoreboardLine::kept_archived_or_managed), a view framed again and a calibration that is asked a prompt
// (ViewEditOrPromptOnAKeptGraph, below); and the panorama's own window, scaled (ScaledWindowOnAKeptGraph,
// below). Under a preview alone, which is the stitched monitor on the panorama's line and Program's preview on
// Program's, the second part of unit 30m plays the three, of a launch that does not turn the saved output:
// on one that turns, the layout's variable and a prompt stay refused under a preview too, each in a
// sentence of its own (LayoutFrameNotKept, ViewEditOrPromptOnAKeptGraph). This says which graph they are
// asked of.
//
// The three facts are read as the application reads them (PipelineApp.cpp):
//   - the pace: the line's `--render-realtime`, or `playback.realtime` of the launch's settings where it
//     reads as a YAML boolean. An opened line that calibrates in the graph it asks for is no exported
//     job's (such a job is refused by the job's name before this is asked: JobLaunch.h, units 31g and 31j),
//     has no headless render and is no benchmark's, which is what else the application asks there;
//   - the start: the line's `--start-time`, else `playback.start_seconds` of the launch's settings
//     (hm::program::ResolveProgramPlaybackStart, whose arithmetic is the application's);
//   - the reference: the line's `--stitch-frame-time`, else `stitching.stitch_frame_time` as the
//     configurator leaves it in the document it loads (ReferenceAsConfigured).
// A fact that does not read takes no graph out of the kept kind: only a pace, a start or a reference that
// is read, and is one for which the application makes the graph again, says that the graph is not kept.
//
// What the start-up does not see calibrate is not a kept graph here: a game only the configurator finds
// stale reaches the sides on a kept graph (CalibrationRecord.h), and so does a launch that the start-up
// sees calibrate in passes and the application calibrates in the line's graph: a mask of a selected time
// that is owed, where a layer below the line sets the stitcher's own `calibrate-field-mask` to 0.
bool TheCalibrationKeepsItsGraph(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// The panorama's own window, scaled (`--show-scaled` with a ratio above nought on the panorama's line with
// the render sink: unit 31h, LaunchForms.h), on a launch that calibrates in a graph the application keeps:
// refused by name, in words of its own; nothing for any other launch. The window has the size the
// configurator writes the render sink for the ratio, which the stitched monitor takes in place of the size a
// preview is fitted to (ArchiveLaunch.h). Unit 31h's launches of it play a game that needs nothing made,
// and unit 30m's launches of a kept graph's monitor name no ratio: no launch has shown the scaled window on
// a graph that calibrates and goes on playing. On a graph the application makes again the window is the
// second graph's, and the line goes on as unit 31h left it. `scaled` is whether the line asks for the
// window; `kept` is what TheCalibrationKeepsItsGraph answers for the launch.
std::optional<std::string> ScaledWindowOnAKeptGraph(const ProgramLaunch& launch, bool scaled, bool kept);

// Why a launch that frames a saved alignment again, or that calibrates while a prompt's variable asks for
// its prompt, is not opened on a graph the application keeps with an archive on the line or in a managed
// run, as the words of a refusal; nothing for any other launch.
//
// The second part of unit 30g plays both under outputs where the graph that calibrated is retired and made
// again, and where the calibration is made in passes: the view is framed, or the operator answers, while no
// output of the launch is open. On a kept graph the outputs are the graph's own from its start and the graph
// goes on playing. Into the sink that discards both are played there (the view edit's case
// `view_width_kept`, the prompts' `desk_kept`), and under a preview alone since the second part of unit 30m:
// on the panorama's line under the stitched monitor (the window's line of a new game in its calibration
// mode, and its Restart Stage; the prompts' `monitor_kept_graph`; the view edit's `view_monitor_kept`) and
// on Program's line under its preview (the window's `kept_program`, the view edit's
// `view_width_kept_preview`). The operator answers, or the view is framed, while the shown channel has no
// picture yet; its first picture stands behind the last prompt. No launch has framed a view again or
// answered a prompt in a kept graph that writes an archive, alone or beside a preview, or in a managed run:
//   "framing a saved alignment again in a graph the application keeps, with an archive on it or in a managed
//    run: GAME would be framed again (WHY) in the launch's own graph, which then goes on playing with its
//    outputs"
//   "calibrating with a prompt in a graph the application keeps, with an archive on it or in a managed run:
//    GAME would be calibrated in the launch's own graph (WHY) and asked its operator's answer there, and the
//    graph then goes on playing with its outputs"
// A view framed again is said first: a view under its review is asked prompts too. `archived_or_managed`:
// the line has an archive (the stitched-only job's among them) or shows a preview in a managed run; `kept`
// is what TheCalibrationKeepsItsGraph answers for the launch. The prompts are the environment's, as
// PromptedCalibrationNotOpened reads them (PromptLaunch.h, PromptsOf of what the launch makes).
//
// `under_outputs`: the launch writes an archive or shows a preview. Where the two sentences above do not
// answer such a launch, so under a preview alone, two calibrations that are asked a prompt in a kept graph
// stay refused, each in a sentence of its own, because what the second part of unit 30m plays under a preview
// is neither: its launches calibrate at the rotation their game has, a new game's at nought, and the games
// they make an alignment of hold no corners of their scoreboard.
//
// A launch that turns the saved output (`seen.turns`, unit 30c):
//   "calibrating with a prompt on a launch that turns the saved output in a graph the application keeps,
//    under a preview: GAME would be calibrated in the launch's own graph (WHY) and asked its operator's
//    answer there; no launch has played one"
// WHY is what the start-up saw the launch make and, where that is not the turn itself, why it turns. Such a
// launch is a forced line at another rotation than the game's record, the first calibration of a game at
// any rotation but nought, and a turn's mask of the first frame under the ice mask's review. A view framed
// again on a launch that turns is refused before this is asked (CalibrationOfALaterPart). Into the sink
// that discards, and where the graph is made again, a turn under a prompt goes on as before.
//
// A launch that makes its alignment (`seen.solves`) where its settings resolve four real corners of its
// scoreboard (ScoreboardLaunch.h, ResolvesRealCorners), whatever the board's use:
//   "calibrating with a prompt on a launch that makes its alignment in a graph the application keeps, under
//    a preview, where the launch's settings hold four real corners of its scoreboard: GAME would be calibrated
//    in the launch's own graph (WHY) and asked its operator's answer there; the cropper and the stitcher of
//    that graph may be handed corners of the output the launch replaces, which new alignments retire them
//    first is not asked here, and no launch has played one"
// The configurator does not take the saved output, and the corners chosen on it, out of its document before
// every new alignment; which it does is the reading of the unit that plays a board behind a new alignment
// (unit 30d), and is not written here a second time. A game that is new, one whose corners nobody chose and
// one that holds the four zeros resolve none, and are what the second part of unit 30m plays. A calibration
// that makes a rink mask alone keeps its output and the corners chosen on it, and is asked nothing.
std::optional<std::string> ViewEditOrPromptOnAKeptGraph(
    const ProgramLaunch& launch,
    const SeenCalibration& seen,
    bool archived_or_managed,
    bool kept,
    bool under_outputs = false);

// Why a launch that frames a saved alignment again in the graph it asks for is not opened for the corners of
// the view it replaces, as the words of a refusal; nothing for any other launch.
//
// A view framed again in the launch's own graph (a rink mask of the first frame, or none: no pass of its own),
// kept or made again, is framed in a graph the configurator made from the launch's document as it stood at
// the launch, and the two places that take a stale output's corners out of that document are passed over for
// a request to frame a view again (CalibrationOfALaterPart has the reading, for the cropper of a board in
// use). Where the launch resolves four real corners (ScoreboardLaunch.h, ResolvesRealCorners) they are of the
// view the launch replaces, and they are read with the board off and on the panorama's line too:
//
// THE CROPPER'S PICTURE FOR THE LAYOUT'S EDITOR, on Program's line. Under the layout's variable the cropper
// keeps, at a pause, the stitched picture inside its corners, whether it draws or reads the board or not
// (PlayCropperPriv: `layout_frame_` and no board camera). A launch has shown it: a view framed again in a
// kept graph under Program's preview, the board off, over four real corners in the game's file, said
// `HSTREAM_SCOREBOARD_LAYOUT_READY source=stitched` behind the restart's record, and its pause kept a picture
// of the replaced view's corners on the view it had framed, 201 by 101. `layout_frame` is the variable as it
// is set (ReadLayoutFrameVariable); the application takes it for a request where its value begins with `/`:
//   "the picture a paused run keeps for the scoreboard's layout behind a view framed again in the launch's
//    own graph: GAME would be framed again in the graph the launch asks for (WHY), and the cropper of that
//    graph is handed, at the launch, the corners the launch's settings hold for the view it replaces: a
//    pause would keep the picture inside them, of the view the launch frames; frame the view with a rink
//    mask of a selected time, which is made in passes, or from settings that hold no corners"
// A board in use there was answered before this is asked, by unit 30n's sentence (CalibrationOfALaterPart).
// Where the game's settings hold no corners a pause keeps the cropper's sentence ("Select the scoreboard
// corners ...") and no picture, which is what the view edit's cases play.
//
// THE STITCHER'S UNTONED CORNERS, on either line. Where a reading layout is in use and the stitch is ten-bit
// the configurator gives the stitcher the launch's corners to leave untoned for the reader
// (Configurator::configure_source_bit_depth; `stitcher_leaves_scoreboard_untoned()` is true only with a
// layout in use), in a stage that only stitches as well, and a graph made again is built from the same
// document. The view framed again would keep their region untoned, where no board is:
//   "leaving the corners of the view a launch replaces untoned on the view it frames: GAME would be framed
//    again in the graph the launch asks for (WHY), and the stitcher of that graph is given, at the launch,
//    the corners the launch's settings hold for the view it replaces, to leave untoned for the reader of its
//    scoreboard: their region of the new view would stay untoned; frame the view with a rink mask of a
//    selected time, which is made in passes, or from settings that hold no corners"
// On Program's line the board of such a launch is read, and unit 30n's sentence of the cropper answers it
// first (CalibrationOfALaterPart); this one is reached on the panorama's line. An eight-bit stitch tones
// nothing and goes on; a depth the start-up cannot read before the game is claimed (`auto` over cameras
// whose headers give none) is taken for ten bits. Refused by reading: no launch was made to show it.
// With the layout's variable alone, and no reading layout, the stitcher is given no corners at a launch:
// on the panorama's line the layout's picture is the stitcher's own, which holds its corners with the name
// of the output they were chosen on and keeps a sentence, and no picture, of a frame of another
// (PausedLayoutFrame::ConfigureStitched). Such a launch goes on: the desktop's saved view edit in its
// Stitching Calibration mode, of a game whose corners were chosen.
//
// Both close, for the graph that is made again, what units 30g's second part and 30n open there, and for
// the kept graph what the second part of unit 30m would have opened; the view edit's cases of all three
// play games whose files hold no corners.
std::optional<std::string> CornersOfTheViewReplaced(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    const std::optional<std::string>& layout_frame);

// Why a launch the start-up sees calibrate is not opened for a frame its calibration is made from, as the
// words of a refusal; nothing where the frames are in the recording, and nothing where that cannot be known
// before the game is claimed.
//
// The application places two frames by the synchronized recording's length once it holds the game
// (PipelineApplication::configureInstances): the reference pair of a calibration whose reference is
// counted from the recording's end, and the frame a rink mask of a selected time is made from, in the
// mask's own pass. A frame outside the recording ends the launch there: behind the claim, and the mask's
// behind an alignment that was made first. The AMD launcher plans both before it drops anything of the game
// (hm::program::PlanCalibrationPositions).
//
// A third place is no statement of the application's: where a pipeline that calibrates is put for a
// reference that is NOT counted from the end. It is put at the reference, or where the launch plays from
// if the reference is the recording's beginning (hm::pipeline_internal::stitch_frame_initial_position,
// which is called here), and the AMD source has no pair at or past its length: it refuses a place past it
// and ends a start at it, or behind its last pair, as a failure (VaStereoVideo::Seek,
// VaStereoSourceElement). By then the configurator has published the game as pending for a line whose
// reference is another time than the game's, and has removed what the calibration had. So a place that is
// CERTAIN to have no pair is refused here, in the launcher's words: one at or past the cameras' common
// length as the chapters' frames give it, `min over the cameras of (frames - offset) * period`, the length
// the mask's branch below reads. The source's own length is that number or within half a frame's period of
// it on either side (its first pair is at the first frame of camera 0 at or after its offset, and the
// other camera's frame is that one less the offsets' rounded difference: media::PlanStereoFrames), and it
// has a pair only up to one period before its length; so no pair the source would play is refused, and
// what lies between its last pair and that number stays the source's to place. Asked where the launch
// makes its alignment or calibrates in the graph it asks for; a pass that only makes a mask of a selected
// time is put at the mask's frame.
//
// Asked where the game's saved settings hold its cameras and their offsets
// (hm::program::HasSavedProgramCalibrationSources) and the launch calibrates with them: not under
// `--force-reconfigure` and not where the launch's source starts are other than the ones the saved offsets
// were made for, because the cameras are then synchronized again. The cameras and their offsets are read
// from the saved game itself. The reference is the line's, else the one the configurator leaves in the
// document it loads: the saved claim's where the calibration has one, else the layers'. The recording is
// read with the application's own readers, and what one of them remembers of a chapter it remembers for the
// process, so that the application's own ask behind the claim opens that chapter no second time:
//   - the header of each camera's first chapter (hm::stitching::ReadCameraTrackFormat, which remembers
//     it), for the rate the camera's offset is cut at (hm::media::CutFrameOffset, which is the
//     configurator's statement), from the offsets the configurator would take
//     (hm::stitching::ensure_game_frame_offsets_node, on a copy of the saved game);
//   - for the reference, the window each camera has from its offset on
//     (hm::stitching::CameraRecordingWindowAt), which is not remembered: a launch with a reference from
//     the end opens its chapters' containers a second time;
//   - for the mask, and for a reference that is not counted from the end, each chapter's length as the
//     application remembers it (hm::application::RecordedChapterLength), and for the mask
//     hm::stitching::ResolveRinkMaskFrameTime: a launch whose reference is from the beginning opens no
//     container that the application's own ask of the chapters' lengths would not open, and that ask then
//     finds them remembered where it names a chapter by the path it is asked by here (RecordingLength.h has
//     the condition). The chapters are read only as far as the place needs them (RecordingLength.h,
//     unit 30j): a place is inside once the chapters read so far, from each camera's first on, pass it by a
//     second, and every chapter is read only where they do not, for the test and the words as they were.
//     The reference counted from the end keeps its window's reader, whose number is not the frames' sum.
// A chapter that does not read says nothing here, at its header or at its length: the application says it,
// and no other reader is given such a file. Where the first chapters decide, a later chapter is not read,
// and one that would not read is not met: the place is inside, where the question said nothing before.
// The two tests over those readings are the application's own statements, written a second time, here and
// in RecordingLength.cpp: kCalibrationFrameStatements names them, and amd_calibration_launch_test holds
// each to standing once in PipelineApp.cpp, so that a change of a listed statement, here or there, is seen.
// A statement the application adds beside one is not: the list holds what it names.
//
// Not asked: the frames of a new game, of a forced calibration and of other source starts, whose cameras are
// found or synchronized only once the game is claimed (a place past the shorter camera's whole length is
// outside whatever the offsets come to, and is not asked either); and those of a game the configurator finds stale.
std::optional<std::string> CalibrationFrameOutsideRecording(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// The application's statements that CalibrationFrameOutsideRecording writes a second time, as they stand in
// PipelineApp.cpp: the reference's place and its test, a chapter's length in nanoseconds, a camera's length
// less its offset, and the mask's place.
inline constexpr const char* kCalibrationFrameStatements[] = {
    "double(hmstitcher_source_offset_ns(app->config.hmsticher_config, index)) / GST_SECOND,",
    "duration = std::min(duration, recording.duration_seconds);",
    "interval = std::max(interval, 1.0 / recording.fps);",
    "const double reference = duration + double(stitch_frame_time_ns_) / GST_SECOND;",
    "if (reference < 0 || reference >= duration || duration < interval)",
    "return absl::OutOfRangeError(\"First calibration frame is outside the synchronized recording\");",
    "if (info.fps <= 0.0 || info.frame_count == 0) {",
    "const double seconds = static_cast<double>(info.frame_count) / info.fps;",
    "if (!std::isfinite(seconds) || seconds <= 0.0) {",
    "return static_cast<uint64_t>(seconds * static_cast<double>(GST_SECOND));",
    "total_ns += duration_ns;",
    "return duration_ns > offset_ns ? duration_ns - offset_ns : 0;",
    "subtract_duration_ns(source_duration, hmstitcher_source_offset_ns(app->config.hmsticher_config, index)));",
    "HM_ASSIGN_OR_RETURN(rink_mask_position_ns_, hm::stitching::ResolveRinkMaskFrameTime(*offset, duration));",
};

// Why a launch is not opened for a choice of the calibration that is not the saved calibration's own, as
// the words of a refusal; nothing where the launch's choices are the saved ones, and nothing where the game
// saves no calibration to compare with (a new game, a cleaned one).
//
// No solve is opened that a changed choice asks for on a line that does not make the calibration again by
// its own word. The choices compared are the three a line may name (kOpenCalibrationSettings): the matcher
// (`stitching.control_point_matcher`), the control points' geometric filtering
// (`stitching.control_point_filtering`) and, from unit 30e, the selection's method
// (`stitching.control_point_selection`).
//
// THE LAUNCH'S OWN are read as the configurator resolves them (ProgramLaunch::Restored). A calibration
// writes the choices of its launch into the game's settings where the game's own layer reads otherwise,
// marked as generated, and the configurator takes them back before it merges the layers
// (hm::stitching::RestoreCalibrationBackendChoices, on a copy here): for a line that names no filter after
// a calibration that named one, the configurator resolves the layers' filtering, not the calibration's, and
// so does this. It then writes the choices it resolved into the game's document, where its library reads
// them (hm::stitching::PrepareCalibrationBackendChoices); amd_calibration_launch_test holds this reading
// to the document that function writes, on copies.
//
// THE SAVED CALIBRATION'S OWN are read from the claim, where the saved state has one of its owner
// (`hstream_ui.stitching_calibration.backend_generation` with the state's `invalidation_id`: its
// `control_point_matcher`, `control_point_filtering` and `control_point_selection`), and else from the
// canvas record of the game's maps (HuginProject::ReadCanvasProvenanceAtDirectory of the state directory,
// read without a lock: its matcher, its filtering or, where an older record has none, the filtering that
// matcher had then, LegacyControlPointFiltering, and its selection's method, each as the library's own
// comparison takes it). A claim or a record from before the selection's method was recorded was made with
// the method of then (`legacy`), as the library's validation of a claim and its comparison with a record
// both take it; a claim that names no matcher is no whole claim and has no method to compare.
// A calibration made from manual control points has no filtering and no selection's method
// to compare (the library's comparison leaves both out), and neither has a claim from before the filters
// were recorded a filtering. Where a claim and its record hold other choices, which no writer leaves and a
// file made by hand can, this goes by the claim.
//
// THE LAUNCH'S SELECTION is the method its layers resolve, as its matcher and filtering are. The library
// writes that method into the game's file wherever it is not the one the saved calibration was made with,
// a complete calibration's included (hm::stitching::materialize_control_point_selection: a launch of the
// baseline's method "can still override a completed historical game"), so the claim's validation and the
// comparison with the canvas record both see it. A game calibrated before the method was recorded is
// therefore made again by a launch that names none, and such a launch is refused here as one that changes
// any other choice is; a launch that names that game's own method (`legacy`) plays it, and the refusal of
// another method says so: its words name the line that plays the saved calibration as it is. That line
// writes the method into the game's file, marked as generated, as the configurator does for any choice a
// launch names that the game's own layer does not; it changes no calibration.
//
// A SAVED METHOD THAT DOES NOT READ ends a launch once the game is claimed, and is refused here first, in
// the library's words. A complete game's method is the game's own setting, else its claim's, else a view
// request's record (hm::stitching::read_saved_control_point_selection): the configurator reads it so for
// the view it compares the launch with, the library's preparation of the launch's choices reads it, and so
// does the comparison of the saved maps' record. A claim's method that is null or no method's name fails
// there, on every line but the two that put the game under a new owner first: a forced line that names no
// owner, and a line whose reference is another time than the game's. And where the launch's choices are
// reserved under the claim's owner again (a pending calibration, a line that names that owner, a line the
// start-up sees solve), the library validates the claim and reads the claim's own method; a null there is
// none, which the reservation replaces with the launch's.
//
// WHAT IS SAID. For a line that is not forced and whose reference is the game's own, what the configurator
// does with another choice, each shown by a launch (the plan's section, unit 30a):
//   - where the saved state holds a claim of its owner, it refuses the launch once the game is claimed and
//     its settings are written: "Stitching backend choices were superseded for this calibration
//     generation". Said here first, in those words, with both values. One claim it does not refuse: a
//     claim from before the selection's method was recorded, where the launch resolves another method than
//     the one of then. The library records the launch's method in such a claim
//     (hm::stitching::reserve_stitching_backend_generation_in_config), and the calibration is made again
//     with it, or its pending solve goes on with it. That launch is refused here by name, in words of its
//     own that say so, with the line that plays the saved calibration as it is;
//   - where the game has no such claim (a first solve of the application's own saves no state), it finds
//     the saved maps in need of regeneration and makes the alignment again with nothing removed, and the
//     rink mask of that alignment cannot be published: the stitching library replaces a saved output that
//     is complete only for a calibration that is pending (ConfigureStitching.cpp, "Cannot replace a
//     completed stitched-output generation outside a pending calibration epoch"). The pass's source then
//     waits out its time, and the game is left with the new alignment and the old mask. Refused here by
//     name.
// For a forced line that names no owner, and for a line whose reference is another time than the game's,
// the configurator reserves the launch's choices under a new owner and supersedes nothing, and a forced
// clean removes the saved output first: neither sentence above is true there.
//   - A FORCED LINE THAT NAMES NO OWNER makes the calibration again with its own choices, and is opened
//     (unit 30e, with a launch: another matcher, one filter off, the selection's other method, and another
//     canvas width). A matcher other than the baseline's runs a model, which the solve reads from the
//     account's model store: a model that is not there is asked for behind the claim, and the start-up does
//     not look for it.
//   - A FORCED LINE THAT NAMES THE SAVED CALIBRATION'S OWNER makes the calibration under that owner. The
//     configurator stages a new owner only where the line names none (Configurator::complete_configuration),
//     so it reserves the line's choices under the named owner, and wherever that owner's claim records
//     another choice the library refuses them, once the game is claimed and before the forced clean, with
//     nothing of the game removed. Said here first, in those words. Where the library does not refuse (a
//     claim that records no method takes the launch's; a saved owner without a claim has none to reserve
//     against), the forced clean runs under the named owner and the calibration is made with the launch's
//     choices.
//   - A LINE OF ANOTHER REFERENCE with another choice is refused by name, a forced one too: it is asked
//     before the forced line's own rule. A launch of the line that is not forced, by the one application at
//     the saved maps' canvas width, solved at the new reference, then ran a pass that framed the saved
//     alignment again ("Reusing saved alignment to generate the edited view"), then the mask's, which made
//     the mask ("Ice surface calibration is ready"), and ended with status 10 at the application's count
//     of three preparation passes ("Rink mask preparation did not produce a reusable mask"), with nothing
//     played. Which of the choices brings the view's pass is not found; with the saved calibration's own
//     choices such a line solves and plays. The forcing word does not reach the pass that frames again
//     (the application gives it to the first configuration alone), and no launch has played the forced
//     line.
//   - THE STITCHING BENCHMARK'S LINE is not asked for the method. It plays the saved maps and makes
//     nothing: the configurator neither writes the launch's choices nor reserves them there, and the
//     library reads a complete game's method that names none as the saved calibration's own, so a game
//     from before the method was recorded is played by that line. A line that names the method there is
//     turned down by the benchmark's own rule (StitchingBenchmarkOverridesTheCalibration).
// `line` and `seen` say which launch it is.
//
// The canvas is asked by CalibrationOfALaterPart, with the launcher's own comparison of the saved maps'
// width, and is opened on a forced line alone; the count is CountIsNotTheSavedGames's.
//
// WHAT IS NOT COMPARED, and cannot be asked. The stitching library decides whether a game's maps have to be
// made again by its own comparison of the game's settings with the canvas record
// (check_stitch_algorithm_provenance_compatibility, ConfigureStitching.cpp): the manual control points, the
// frame plan, the selection's method, the filtering, the matcher, a SuperPoint resolution, the cameras'
// optics, the AKAZE lens profile, the mapping, the projection with its parameters and framing, and the
// recordings' geometry. That function is declared in no header and reads the game's file under the
// artifact lock, so the start-up cannot ask it, and it is not written a second time here. No line the
// start-up opens can name one of those but the matcher, the filtering and the selection's method (the table
// of a launch that calibrates is closed, and a playback's line names no setting of the calibration but its
// table's).
// What can change one after a game was calibrated: A LOWER LAYER (the account's settings or the baseline:
// the selection's method, a lens profile of the baseline's catalogue, the projection), and THE GAME ITSELF
// (a key of its settings file changed without the planner, the AKAZE lens profile its cameras resolve to,
// a recording of another geometry in a camera's place). Such a game is the shared configurator's to find,
// as a stale game is, and its end is the shared path's, by the kind of the choice and of the game:
//   - a SOLVER's choice on a game WITHOUT an owner: the alignment is made again with nothing removed, and
//     the new alignment's rink mask is refused its publication. The game is then left with an alignment
//     its saved output is not of, and every later launch that makes its mask ends the same way ("Field mask
//     does not match the current stitched-output generation"), the line that matches the new maps
//     included, until a launch with `--force-reconfigure`; the panorama's line without its mask makes none;
//   - a solver's choice on a game UNDER an owner: the configurator writes the launch's choices into the
//     game's settings as generated ones and then refuses the launch against the claim ("Stitching backend
//     choices were superseded for this calibration generation"). By then the game's settings and its
//     inventory have other bytes; the calibration's files are as they were, and so is the maps' identity;
//   - a VIEW's choice (the projection, its parameters, its framing, the width) on a game whose saved
//     state is complete: the configurator compares the launch with the layers below its line, the game's
//     own file as it is saved among them, and where the two differ, or the canvas record's limits are not
//     the launch's, it publishes a view edit (Configurator::complete_configuration: the game pending from
//     `canvas` under a new owner) and frames the alignment again. Since unit 30g this is no end behind the
//     claim: the start-up asks the same comparison of the launch's layers (ViewEditLaunch.h,
//     CompareLaunchWithItsLayers), sees the view framed again (SeenCalibration::reframes) and asks the
//     launch as a view edit, which is opened where that unit opens one and refused by name where it does
//     not (CalibrationOfALaterPart). What it cannot read of that comparison is the cameras' optics as the
//     configurator resolves them from the recordings. A view's choice that the game's own file holds no
//     other value for (a game whose calibration generated none into it) is the launch's and its layers'
//     alike: no view edit is staged for it, and the library's comparison with the canvas record meets it
//     as it meets a solver's choice, the two ends above (read from the code; no launch was made of it).
std::optional<std::string> ChoiceIsNotTheSavedCalibrations(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// Why a launch is not opened for the number of frame pairs its calibration is solved from, against what the
// saved game holds, as the words of a refusal; nothing where the game's count is the launch's.
//
// A saved frame plan's count is CalibrationOfALaterPart's.
//   - A reference by the line that is another time than the game's (`seen.another_reference`): the
//     configurator saves a pending calibration whose frame count is the SAVED GAME's, whatever the launch
//     asks for (Configurator::reconcile_stitch_frame_time_override, with
//     hm::stitching::saved_or_environment_stitching_calibration_frame_count of the game's saved settings
//     alone: the saved state's count, else the game's own `stitching.calibration_frame_count`, else
//     HM_STITCH_CALIBRATION_FRAME_COUNT, else the baseline's). The launch's own count
//     (`stitching.calibration_frame_count` as its settings resolve it) is then another, and the configurator
//     refuses the launch for the two, with the game already published as pending. Refused here with both
//     numbers and where each comes from. A line whose reference is the game's own is not asked: the
//     configurator saves nothing for it.
//   - A count the application's own reader refuses, a saved one that conflicts with the settings'
//     (hm::stitching::saved_or_environment_stitching_calibration_frame_count of the resolved document): the
//     configurator reads it for every launch that has a stitcher, so it is said for every line, in the
//     words FrameCountReadTwoWays says it for a solve.
std::optional<std::string> CountIsNotTheSavedGames(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// Why a launch is not opened for what the saved calibration binds a launch to, as the words of a refusal;
// nothing where the launch is what the saved game holds it to. Each is a refusal of the application's
// configurator once the game is claimed, in the stitching library's words, read from the code (the plan's
// section has the lines); said here first, with the library's own readers:
// The launch's reference is the line's where the line names one, as the configurator sets its document to
// it before it reads anything (Configurator::reconcile_stitch_frame_time_override), and else the one the
// configurator leaves in the document it loads: what the launch's own options or overlay name; else the
// reference the saved calibration's claim is bound to, which the configurator writes over the layers when it
// loads the game; else what the layers say. So a calibration that is pending under its claim is resumed at
// the claim's reference, whatever a layer below names.
//   - THE GAME'S LOAD. The configurator asks the library's checked reader for the bound reference of every
//     launch (Configurator::load_config, hm::stitching::checked_stitch_frame_reference) and ends the launch
//     where the reader refuses the game: the game's own `stitching.stitch_frame_time` at another time than
//     its claim's ("Stitch-frame time differs from the reserved calibration reference"), or a claim's
//     reference that is no time. Said here of every line that names no reference, a line that plays too; of
//     a line that names one the start-up's sight says it (SeeCalibration).
//   - THE CAPTURE'S REFERENCE AND PLAYBACK START. A claim records where its capture began and at which
//     reference (`backend_generation.playback_start_ns`, `.stitch_frame_time`), and the configurator binds
//     a launch that captures under that claim to both (hm::stitching::bind_stitching_capture_reference:
//     "Playback start differs from the reserved calibration inputs", "Stitch-frame time differs from the
//     reserved calibration reference"): a calibration that is pending under its owner and solved (every
//     stage but the mask's, and the mask's too where its files are not yet removed: SeeCalibration), and a
//     complete one that has to capture again (a file of the alignment is missing). The library's function
//     is called on a copy of the saved game, marked as the configurator marks a complete calibration it
//     captures again, with the launch's reference and start. Not asked of a forced launch that names no
//     owner, which stages a new one (a forced line that names the saved owner stages none, and its capture
//     is the claim's), nor of a line whose reference is another time, which the configurator publishes
//     under a new owner.
//   - THE OWNER ON A FORCED LINE. `--force-reconfigure` with the owner the line names: the configurator
//     stages no new capture and cleans under that owner, which the library refuses for a calibration that
//     is not pending (hm::stitching::validate_pending_stitching_invalidation: "Stitching invalidation was
//     superseded"), after the launch's choices were published.
//   - THE OWNER ON A LINE THAT NAMES ANOTHER REFERENCE, where the saved calibration is bound to a reference
//     and is not complete: "Stitch-frame time differs from the reserved calibration reference"
//     (Configurator::reconcile_stitch_frame_time_override).
//   - THE GAME'S OWN REFERENCE. A game without an owner whose own settings hold
//     `stitching.stitch_frame_time`, on a launch that captures and whose reference is another time (an
//     option names the key and the line names none; a line's own reference that is another time is
//     published under an owner and is not this, and one that is the game's own is the launch's):
//     "The calibration reference differs from the saved game. Use --stitch-frame-time to replace it."
//     (Configurator::complete_configuration, claim_runtime_calibration). Under `--force-reconfigure` that
//     refusal comes after the forced clean has removed the calibration's files, so it is asked of a forced
//     line too.
std::optional<std::string> SavedCalibrationBindsAnother(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

// Why a resolved launch that may calibrate is not opened, of everything above that every such line is asked;
// nothing where it is: what its options and overlay name (the closed table where the start-up sees the launch
// calibrate, `calibrates`, or turn the saved output with nothing calibrated, `turns_alone`:
// CalibrationNamesOutsideItsTable, and the values of its keys:
// CalibrationValueDoesNotRead; the wider rule of a line that plays where it does neither:
// CalibratingLineNamesMore; then the main window's settings that are no calibration's, of a launch that
// calibrates and of one that only turns the saved output: WindowCalibrationNotOpened, and of a line that
// plays the two of them the application's parsers refuse: ParsersRefuse; then the desktop's constants at
// their one value: DesktopConstantIsAnother; and
// no sink and no source, whatever the line: LineNamesItsSinksOrSources), the
// launcher's checks before its drop (LauncherTurnsDown), and what an AMD side would refuse of each pipeline
// the launch can make, as the application shapes it (PipelinesOf of the launch, SidesRefuse), under "what an
// AMD side refuses once the game is claimed (WHICH PIPELINE): ". A player scan's line (`line.scan`) is asked
// what it names by a rule of its own, before this (ScanLaunch.h, ScanNotRun): a playing line's, less a key
// below the selection's method; everything else here is asked of it as of any line. A materialization's line
// (`line.materializes`) is refused the control points' selection by name, a key the table has for a line that
// solves: that line solves nothing, and no launch has retained a plan's frames with the key named.
std::optional<std::string> CalibratingLaunchNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const std::filesystem::path& config_directory,
    bool calibrates = false,
    bool turns_alone = false);

} // namespace hm::application::amd
