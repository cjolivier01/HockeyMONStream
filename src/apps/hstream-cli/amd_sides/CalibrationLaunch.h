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
// docs/gpu-backend-one-application-plan.md, unit 30a.
namespace hm::application::amd {

// The settings of the calibration that a line that may calibrate may name, beside what a playback line may
// (kOpenPlaybackSettings): one line a key, with why, as there. A unit that plays such a line with one more
// of the calibration's settings named adds its line here, its row to amd_calibration_launch_test, and a
// launch for real with the game listed before and after.
//
// The first seven: the six the AMD launcher's own test line names (AmdOnePassCalibrationTest.py, `launch`)
// and the reference its fresh game's launch names.
inline constexpr OpenSetting kOpenCalibrationSettings[] = {
    {"stitching.control_point_matcher", "which matcher finds the control points of the solve this launch makes"},
    {"stitching.control_point_filtering.epipolar_ransac", "a filter of the control points of that solve"},
    {"stitching.control_point_filtering.homography_consistency", "a filter of the control points of that solve"},
    {"pipeline.hmstitcher.calibration-frame-count", "how many frame pairs that solve takes"},
    {"stitching.max_output_width", "the canvas width that solve's maps are made for"},
    {"stitching.rink_mask_frame_time", "the frame the rink mask this launch makes is of"},
    {"stitching.stitch_frame_time", "the reference frame of that solve"},
};

// Whether a line that may calibrate may name the setting at `path`, a dotted path as the configuration's
// ranks hold it: what a playback line may name (PlaybackMayName), and inside the calibration's settings
// what kOpenCalibrationSettings opens too.
bool CalibratingLineMayName(const std::string& path);

// Why a resolved launch that may calibrate is not opened for a setting its options or its overlay name;
// nothing where they name none it may not. "calibrating: the launch's options or overlay name KEY, ..."
// with the first such key, as LaunchNamesTheCalibration says it of a playback line.
std::optional<std::string> CalibratingLineNamesMore(const ProgramLaunch& launch);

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

  // A launch of Program makes the rink mask; one of the panorama alone where it is asked for it.
  bool MakesMask() const {
    return !calibration_only || with_mask;
  }
};

// One pipeline the application makes for a launch: what it is, and the `pipeline` of the launch's document
// as the application has shaped it when the first AMD side is asked about it.
struct LaunchPipeline {
  std::string what;
  YAML::Node pipeline;
};

// The pipelines a launch can make, of copies of `document`'s `pipeline`, each shaped by the application's
// own rules; `document` is not written.
//
// "the launch's own graph": the sources enabled where their `type` is the line's (a playlist of recorded
// chapters) and switched off where it is another, the sinks likewise by the line's sinks, as
// Configurator::enable_sections does both; the stitcher's flag on (above); and for a line of the panorama
// alone, Program's stages off by the application's own configure_stitching_calibration_pipeline
// (StitchingCalibrationMode.h). It is the graph the launch plays, and the one that calibrates where the
// mask is of the first frame or none is made.
//
// "a pass of a mask of a selected time": that pipeline shaped further by the application's own
// configure_rink_mask_preparation_pipeline, where the line makes a mask and the launch's
// `stitching.rink_mask_frame_time` names a time: a launch that calibrates then makes its alignment and its
// mask in passes of their own, each with the cameras, the stitcher and one sink that discards.
//
// An error where the document has no pipeline, a sink of the line is no type's name, or the mask's time
// does not read.
absl::StatusOr<std::vector<LaunchPipeline>> PipelinesOf(const YAML::Node& document, const CalibratingLine& line);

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

// The rule of the tracker's builder for the tracker as the application parsed it (create_tracking_bin):
// appearance reassociation, an input handed over as a tensor, sub-batches.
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
// the detector's section is off), then TrackerRefused. OK where the tracker is off.
absl::Status TrackerRefusedIn(const YAML::Node& pipeline);

// What an AMD side would refuse of one pipeline of a launch once the game is claimed, asked of the
// launch's resolved `document` and that `pipeline` before it: nothing where no side would; else the first
// refusal, in the side's own words. `config_directory` is where the document's file names start, the
// structural file's directory.
//
// In the order the application asks its sides. Model preparation's steps (ModelSteps.h), each the side's
// own function: `runtime.amd` resolves; every section of the graph names the launch's one device; no
// section but the detector's runs a model; where the cropper is on, the launcher's box for Program reads
// (ProgramSize.h); and where the detector is on, its request reads, it reads every frame, and MIOpen can
// keep its kernels. Then the builders' rules: the sources (SourcesRefusedIn) and the tracker
// (TrackerRefusedIn).
//
// Not asked here, each by its name. What a check of the start-up's own asks: the archives
// (ProgramArchivesNotWritten), the scoreboard's forms, a replay. What needs the game claimed: the cameras'
// playlists. What only the machine answers: the compile and an inference file the compile's own reading
// refuses, the graph's plugins, the VA plugin, a chapter's header, the device's memory.
std::optional<std::string> SidesRefuse(
    const YAML::Node& document,
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory);

// What the AMD launcher turns a calibrating launch down for before it drops anything of the game, asked
// with the launcher's own functions and said in its words ("a launch the AMD launcher refuses: ...");
// nothing where it goes on.
//   - The rotation resolves (hm::program::ResolveCalibrationRotation), for every line.
//   - The angle: a mask is made only for a rotation NVIDIA names (hm::program::ValidateMaskRotation),
//     asked where the line makes a mask and the saved output is not of the launch's rotation already, or
//     the launch is forced.
//   - The mask's limits: a mask of a selected time keeps the frame it is made from, within byte limits
//     that are the launch's own settings (hm::stitching::ReadRinkMaskInputLimits).
// The positions of the reference pair and of the mask's frame are not asked here: the launcher plans them
// from the cameras' synchronized length, which a new game has only once it is claimed and synchronized,
// and which any game's cameras have to be opened for.
std::optional<std::string> LauncherTurnsDown(const ProgramLaunch& launch, const CalibratingLine& line);

// Why a solve of this process would not begin, as the words of a refusal; nothing where it would: the
// first tool every solve runs, Hugin's `pto_gen`, found by the stitching library's own rule (an executable
// HM_PTO_GEN names, else the tool in /usr/bin, else on the PATH). For a launch the start-up sees solving.
// Which of Hugin's other tools a solve runs (`autooptimiser`, `pano_modify`, `pano_trafo`, `nona`,
// `enblend`) the stitching library decides as it goes, by the mapping, the view, the renderer and what the
// in-process renderer declines: one of those that is missing fails the solve behind the claim.
std::optional<std::string> SolveToolMissing();

// Why a resolved launch that may calibrate is not opened, of everything above that every such line is
// asked; nothing where it is: what its options and overlay name (CalibratingLineNamesMore), the launcher's
// checks before its drop (LauncherTurnsDown), and what an AMD side would refuse of each pipeline the
// launch can make (PipelinesOf, SidesRefuse), under "what an AMD side refuses once the game is claimed
// (WHICH PIPELINE): ".
std::optional<std::string> CalibratingLaunchNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const std::filesystem::path& config_directory);

} // namespace hm::application::amd
