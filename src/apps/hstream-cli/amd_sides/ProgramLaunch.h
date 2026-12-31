#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a Program launch before the application claims its game: the launch as
// the AMD launcher would resolve it, read without writing anything.
//
// The launcher's own loader (program/ProgramLaunchConfig.h) is not read-only: it makes the account's first
// preferences, takes the game's configuration lock, which leaves a lock's file in a game that had none,
// and repairs and publishes the game's settings where a frame selection needs it. A launch that is refused
// must leave its game and its account as they were, so the start-up resolves with the loader's own public
// pieces instead, in the loader's order: the baseline, the account's settings as they stand, the game's
// settings read once and bounded with no lock, the structural file, the launch's options and its overlay,
// through hm::config::ResolveProgramConfiguration. For a game the launcher would play, the configuration
// is the one the loader resolves; amd_program_launch_test holds that on a copy of a game. One difference:
// in an account that has no preferences yet the loader's has the first-run file's `paths.output-root`,
// which nothing asked here reads.
//
// The reading says whether the one application plays the launch: Program of a saved game, into the
// launcher's shared graph's stages. What would make the launcher calibrate first (a game with no rink
// mask, maps of another canvas, a mask of another time or of another rotation) was refused by name until
// the one application calibrated on AMD. From unit 30a the start-up decides a calibration by its own
// reading (CalibrationLaunch.h) and asks of this file what holds whatever the calibration's state:
// ProgramNotPlayedWhateverItsCalibration and the questions of the archives, the preview, the rotation and
// an authorization left behind. The functions that say what the launcher would calibrate first are kept
// as the reading of what the AMD launcher would play of the line, and the rule of a line that only plays
// as what the wider rule is held against; each says so. Refused by name whatever the calibration's state
// is a launch that replays a recording, one the launcher's
// admission refuses, one that asks for what the launcher's shared graph plays and the one application has
// not been shown to play yet (a rotated stitched output), one that needs the scoreboard's selector, and one
// whose scoreboard is in use at all: no launch of the one application has played a scoreboard. A launch's
// diagnostic drawings are played (unit 28): the players' boxes, the play tracker's drawing and the
// cropper's play tracking. A camera framed by the rink map and a detector that passes frames by are played
// (unit 31b): the launcher's admission bounds the detector's interval, and what the launcher refuses of a
// framed launch is refused in its words (RinkFramingLaunch.h).
// docs/gpu-backend-one-application-plan.md, units 25, 28, 30a and 31b.
namespace hm::application::amd {

// A Program launch as the start-up resolved it.
struct ProgramLaunch {
  // The game's directory, as the application will name it.
  std::filesystem::path game;
  // The game's saved settings as they were read.
  YAML::Node saved;
  // The baseline with the account's settings over it: what a game's own preference stands on.
  YAML::Node lower;
  // What the launcher's loader resolves for the launch.
  hm::config::ProgramConfiguration configuration;
  // The launch as the application's configurator resolves it (unit 30a). A calibration writes the choices
  // its launch made into the game's settings where the game's own layer says otherwise, marked as generated
  // (`hstream_ui.generated_stitching_backend_choices`, `generated_control_point_filtering` and the others
  // of hm::stitching::RestoreCalibrationBackendChoices: the matcher, the mapping, the projection, the
  // filtering, the selection, the resolution, the provider, the rink's context and the mask's time). The
  // configurator takes them back out of the game's settings before it merges the layers, for every launch
  // (Configurator::load_config); the launcher's loader for a launch that calibrates and not for one that
  // plays, which `configuration` follows. So `configuration` can hold a choice no layer of this launch
  // names, and the configurator decides by the one the layers give. This is the same resolution over the
  // game's settings with those choices taken back, kept where the game holds one. What the start-up reads
  // of a calibration's choices it reads there (Restored; CalibrationLaunch.h).
  std::optional<hm::config::ProgramConfiguration> restored;

  // The launch as the configurator resolves it: `restored` where the game holds a generated choice, and
  // `configuration` itself where it holds none.
  const hm::config::ProgramConfiguration& Restored() const {
    return restored ? *restored : configuration;
  }
  // The layers below the line (unit 30g): the same resolution over the game's settings as they are saved,
  // with neither the line's options nor its overlay. The application's configurator compares a launch with
  // them, and not with the saved maps, where it decides whether a calibration that is complete is framed
  // again (ViewEditLaunch.h). Resolved where the line has options or an overlay and the game saves its
  // calibration as complete: nothing reads it of another game, and a line with neither is its own layers.
  std::optional<hm::config::ProgramConfiguration> below;
  // The layers below the line: `below`, and `configuration` itself for a line with no options and no overlay.
  const hm::config::ProgramConfiguration& BelowTheLine() const {
    return below ? *below : configuration;
  }

  // The settings the line's `--options` name: the leaves of the options' own layer, made and recorded as the
  // resolver makes and records it (hm::set_node_value for each key, which drops an empty component, so that
  // `pipeline..sink5.enable` is `pipeline.sink5.enable`; hm::config::RecordLeafRanks). A key is held here as
  // the setting it is, never as it is written. The launch's own rank is these and the leaves of its
  // overlay, and the application takes the two at different times: the overlay before it switches the
  // line's sources and sinks by their types, the options after (PipelineApp.cpp; CalibrationLaunch.h,
  // LineNamesItsSinksOrSources).
  std::set<std::string> option_keys;

  // Each key of the line's options as it is written, with the setting it is: the written key's components
  // that are not empty, joined again (OptionSetting). Two programs apply a line's options in two orders
  // (CalibrationLaunch.h, LineOptionsNameOneSettingTwice), which is told from the written keys.
  std::map<std::string, std::string> option_settings;
};

// The setting a key of `--options` is, as hm::set_node_value takes it: the key's components between its
// dots, the empty ones dropped, joined by one dot each. Nothing for a key of dots alone, which sets nothing.
std::string OptionSetting(const std::string& written);

// Resolves a Program launch of the launcher's reading of the command line, writing nothing. An error
// where a layer cannot be read or the layers do not resolve, in the loader's words where it has them.
absl::StatusOr<ProgramLaunch> ResolveProgramLaunch(const hm::program::AmdPipelineOptions& options);

// Why the one application does not play a resolved Program launch, as the words of a refusal; nothing
// where it plays it. "calibrating: ..." where the launcher would calibrate first, with the reason; "a
// Program launch the AMD launcher refuses: ..." with the launcher's own words where the launcher would end
// the launch (a record of the maps that does not read, a rotation its settings do not resolve); the
// admission's sentence, under "what the AMD launcher's admission refuses: " or, for what only the one
// application does not play yet, under "what the one application does not play yet: "; a replay; the
// scoreboard's selector; a scoreboard in use, under "what the one application does not play yet: ", by
// its form: the scoreboard's own camera, a reading layout in use, saved corners at which the board is
// drawn (the launcher's resolvers say which: hm::scoreboard::ResolveReadingSettings, which reads the
// layout's file, and hm::program::ResolveProgramScoreboardConfig; four corners at nought with no layout
// are no scoreboard); and "sizing Program as the AMD launcher does: ..." where the launcher's size of
// Program, by its own resolver and the launch's layers, is not the one the application's step gives from
// the resolved document (ProgramSize.h). Last, what the launcher's resolver refuses of the rink map's settings
// (`output.rink-map`), in the launcher's words: the launcher resolves them for every Program launch, whatever
// its sinks and with the map off too, so every Program line is asked it: here, and by the start-up's reading below.
//
// `into_archives` says that the line writes archives (unit 26). Two forms of a scoreboard in use are played
// there, each and both: a reading layout in use, and saved corners at which the board is drawn. A run that
// writes an archive keeps the readings' timeline, in the application's own lines, and the launches that
// play the two are the timeline's managed run and the comparison of such a line's archive with the AMD
// launcher's. Into the sink that discards both stay refused, and the scoreboard's own camera stays refused
// on every line.
//
// From unit 30a the start-up does not ask this: it is kept as the reading of what the AMD launcher would
// play of the same line, which amd_program_launch_test holds to the launcher's own loader and the tests
// hold the one application's readings against.
std::optional<std::string> ProgramLaunchNotPlayed(const ProgramLaunch& launch, bool into_archives = false);

// Whether the game's saved rink mask is the one the launch asks for: of the frame time the launch's settings
// name. The launcher's loader decides this before it chooses the launch's stages (ProgramLaunchConfig.cpp,
// CachedMaskMatchesLaunch), and this is that decision. An error where a time does not read.
absl::StatusOr<bool> SavedMaskIsTheLaunchs(const ProgramLaunch& launch);

// The two halves of that reading (unit 30a). The start-up, which opens a launch that calibrates first, asks
// the second. The first it does not ask, its own reading of a calibration being SeeCalibration
// (CalibrationLaunch.h): that half is kept, under ProgramLaunchNotPlayed, as the reading of when the AMD
// launcher would calibrate the same line, which the tests hold to the launcher's own loader.
//
// Why the AMD launcher would calibrate the game before it plays Program, in a few words: no saved cameras,
// a file of the alignment missing, no saved rink mask, a calibration or a mask that is pending or omitted,
// maps of another canvas width, a mask of another frame time or of another rotation. Nothing where the
// launcher would play at once. An error, in the launcher's words, where the launcher itself would end the
// launch: a record of the maps that does not read, a rotation its settings do not resolve.
absl::StatusOr<std::optional<std::string>> WhyProgramCalibratesFirst(const ProgramLaunch& launch);
// What is refused of a Program launch whatever the state of its calibration: a replay, what the launcher's
// admission refuses, what the one application does not play yet, the scoreboard's selector, a scoreboard in
// use, Program's size and the rink map's settings. ProgramLaunchNotPlayed is "calibrating: ...", and then this.
std::optional<std::string> ProgramNotPlayedWhateverItsCalibration(const ProgramLaunch& launch, bool into_archives);

// Why a resolved launch of either playback line, the stitched panorama's or Program's, is not opened for its
// rotation of the stitched output; nothing where it is.
//
// The application's configurator, as on NVIDIA, takes a game's rink mask, stitched still and scoreboard
// corners for stale at a launch whose rotation is not the one they were saved for, by the saved output's
// name or by its own record of the rotation the last mask was made for, and drops them, with the settings
// still saying complete (Configurator::invalidate_rotation_dependent_cache_if_needed). The AMD launcher
// plays a stitched playback at any rotation and leaves the game as a playback leaves it, and for Program
// it makes the mask again under a calibration it reserves. Until the one application turns an output on AMD
// (unit 30c), a launch the configurator would drop a game's saved output for is refused before the game is
// claimed, whichever layer names the rotation: an option, an overlay, the account's settings or the game's
// own (a playback line names none). "turning the stitched output: ..." with the launch's rotation and what the game
// holds against it; where the launcher itself ends a launch for its rotation (a key of the stitcher's own that names
// another angle), "a launch the AMD launcher refuses: ..." with the launcher's words.
//
// The readers are the launcher's: ResolveCalibrationRotation for the launch's angle, which is the angle the
// configurator resolves, and MaskRotationRecordIsStale and SavedOutputIsOfAnotherRotation for the two
// halves of the configurator's rule. The configurator keeps a saved output of another rotation in two
// cases this does not tell apart: while a rotation of a running game is authorized, and an output of the
// six digits its stitcher is given for an angle of more. Both are refused here.
std::optional<std::string> LaunchTurnsTheSavedOutput(const ProgramLaunch& launch);

// Whether a resolved stitched playback is of a game whose saved maps are of another canvas than the
// launch's, as the words of a refusal; nothing where they are the launch's.
//
// ProgramLaunchNotPlayed says the same of Program's line. A stitched playback of such a game is the same
// game: the AMD launcher makes the calibration again for it from the saved matches, and the application's
// configurator asks for the saved alignment to be framed again, which the one application for AMD does not
// do yet (a view edit, unit 30g). The reading is the launcher's own of the maps' record
// (hm::program::SavedProgramCanvasMatchesLaunch), which reads the width whichever layer names it: an
// account's settings name it where a line cannot. "calibrating: ..." where the record reads and is of
// another canvas. Nothing for a record that does not read: such a game is one the configurator takes for
// stale.
//
// From unit 30a the start-up does not ask this (CalibrationOfALaterPart of CalibrationLaunch.h refuses
// either line for such maps where the alignment is kept): it is kept as the reading of what the AMD
// launcher would do with the same line, which amd_program_launch_test holds.
std::optional<std::string> SavedMapsAreOfAnotherCanvas(const ProgramLaunch& launch);

// Why a resolved launch of either playback line is not opened for a rotation of the stitched output that
// the game's saved settings hold as authorized and unfinished; nothing where they hold none.
//
// A rotation during Play is authorized in the game's settings first (`rink.stitched_output_pending_generation`,
// `rink.stitched_output_pending_authorization_id`), and a run that ends before it is published or taken
// back leaves the authorization there. The application's configurator, as on NVIDIA, settles it when it
// loads the game (Configurator::load_private_config, reconcile_inactive_live_stitched_output_authorization):
// it publishes into the game. No launch of the one application for AMD has played that, so such a game is
// refused before it is claimed, until unit 30c: "finishing a rotation of the stitched output: ..." with the
// key the saved settings hold. The test is the configurator's own: a `rink` that holds either key, whatever
// its value, or a `rink` that is no map.
std::optional<std::string> SavedRotationLeftAuthorized(const ProgramLaunch& launch);

// Why a resolved launch of either playback line is not opened for a setting its options or its overlay
// name; nothing where they name none of them.
//
// The application's configurator, as on NVIDIA, decides what a launch does to a game's stitching
// calibration by the launch's settings: a frame count of the command line's rank that is not the saved
// frame plan's replaces the plan, and the cleanup that follows deletes the calibration's files
// (Configurator::reconcile_selected_frame_count_override); another view (the projection, its parameters,
// the framing, the width) publishes a request to frame the saved alignment again; another calibration
// choice (the matcher, the selection, the cameras' optics and starts, the mapping, and the others the
// calibration's claim holds) publishes the game as pending; another bit depth of the stitcher marks the
// rink mask pending. Until the one application calibrated on AMD (unit 30a), each of those ended in a
// refusal after the game was written.
//
// A playback line's options and overlay therefore name no setting the calibration is made from
// (kCalibrationSettings): every key under `stitching`, under `hstream_ui` and under `pipeline.hmstitcher`,
// and `game.videos`, `game.stitching`, `video_in.projection` and `video_in.rotate_degrees`, the solve's
// other inputs. What a playback reads among them stays open, by a table that says why
// (kOpenPlaybackSettings). The rule is by what is named and not by what
// changes: the configurator decides by a setting's rank as well as by its value (the frame count's rule
// reads only values of the command line's rank, and a stitcher's own key of a higher rank outranks the
// canonical one), so a key named with the value it already has can change the outcome. A line that names
// none of them gives the configurator the values and the ranks of the line without options, which is the
// line the gate plays. What is named is read as the configurator reads it: the leaves of the command
// line's rank (hm::config::RecordLeafRanks), so a legacy spelling that names a playback's setting
// (`hstream_ui.playback_start_time`) is that setting. "calibrating: the launch's options or overlay name
// KEY, ..." with the first such key.
//
// It does not see a game that is stale with no option named. One whose files are newer than what was made
// from them: the configurator invalidates it, and the application calibrates it once the game is claimed.
// And one for which a lower layer names a setting of the view that the game does not name itself: the
// configurator asks for the saved alignment to be framed again. Of those the canvas width is refused
// before the claim, by the saved maps (CalibrationOfALaterPart of CalibrationLaunch.h); the others are not
// looked for. A choice the game names itself is the game's: another matcher in the account's settings
// changes nothing for it.
//
// From unit 30a the start-up does not ask this but the wider rule of a line that may calibrate, which
// every line it opens is (CalibratingLineNamesMore of CalibrationLaunch.h: this rule's table and what
// kOpenCalibrationSettings opens beside it): it is kept as the rule of a line that only plays, which
// amd_program_launch_test holds and amd_calibration_launch_test holds the wider rule against.
std::optional<std::string> LaunchNamesTheCalibration(const ProgramLaunch& launch);

using hm::config::kCalibrationSettings;

// One setting among them that a playback line's options and overlay may name: the key, with every key
// below it, and why it is open.
struct OpenSetting {
  const char* key;
  const char* why;
};

// The rotation's reason, for each spelling hm::program::ResolveCalibrationRotation reads.
inline constexpr char kRotationIsDecided[] =
    "the stitched output's rotation, which LaunchTurnsTheSavedOutput decides by the launch's resolved angle";

// The open settings, one line each. The rule the start-up asks reads this table (CalibrationLaunch.h,
// CalibratingLineMayName, through PlaybackMayName), LaunchNamesTheCalibration reads it, and so does
// amd_program_launch_test, which asks for a row of its own for every line: a unit that plays a line with
// a setting of the calibration's named opens it with one line here and one row there, and says which of
// its launches plays it.
inline constexpr OpenSetting kOpenPlaybackSettings[] = {
    {"stitching.blend_mode",
     "the stitcher's blend, a choice of the launch that renders: no calibration's identity holds it"},
    {"stitching.blend_feather_fraction", "the alpha blend's width, with the blend"},
    {"stitching.use_cuda_pano_n", "which of the two stitchers a launch builds: no calibration's identity holds it"},
    {"stitching.canvas_renderer", "the renderer of the next calibration's maps: a playback does not read it"},
    {"stitching.post_stitch_rotate_degrees", kRotationIsDecided},
    {"stitching.stitch_rotate_degrees", kRotationIsDecided},
    {"stitching.stitch-rotate-degrees", kRotationIsDecided},
    {"game.stitching.post_stitch_rotate_degrees", kRotationIsDecided},
    {"game.stitching.stitch_rotate_degrees", kRotationIsDecided},
    {"game.stitching.stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.post-stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.post_stitch_rotate_degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.properties.post-stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.properties.post_stitch_rotate_degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.properties.stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.properties.stitch_rotate_degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.private-properties.post_stitch_rotate_degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.private-properties.stitch-rotate-degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.private-properties.stitch_rotate_degrees", kRotationIsDecided},
    {"pipeline.hmstitcher.gpu-id", "the stitcher's device, which model preparation holds to the launch's one device"},
    {"pipeline.hmstitcher.num-output-buffers", "how many output buffers the stitcher keeps as it plays"},
    // Unit 26, whose managed runs play it (clip_length_one_test's managed cases): the exporter and the
    // desktop put the key on every line they write (hstream-job/main.cpp, HStreamWindow.cpp). The
    // application's configure_job_telemetry and the launcher's ProgramTelemetryConfig read it, and nothing
    // of a calibration does. Every other key of `hstream_ui`, the saved job's others among them, stays
    // refused on a line until the unit that plays it.
    {"hstream_ui.job.capture_telemetry",
     "the job's telemetry choice, which the exporter and the desktop put on every line: no calibration reads it"},
    // Unit 28, whose capture plays it (amd_preview_capture_one_test): asked so, the stitcher says on each
    // frame which two camera frames it is of, and a preview's capture names them in its receipt. The AMD
    // launcher asks its stitcher itself; an NVIDIA launch names the property on its line, and a launch of
    // the one application does as that one does. The stitcher reads it as it plays, and no calibration's
    // identity holds it. Every other private property of the stitcher stays refused on a line.
    {"pipeline.hmstitcher.private-properties.emit-frame-pair-meta",
     "whether the stitcher says each frame's two camera frames, which a capture's receipt names: no calibration "
     "reads it"},
    // Unit 30h, whose literal lines play them (amd_window_line_one_test): the two settings of the calibration
    // that the desktop's main window names on every line it writes (HStreamWindow.cpp). For another method
    // the configurator can synchronize a game's cameras again, and for another precision it makes a rink mask
    // of a selected time again. So neither is open for whatever it holds: on a line the start-up sees play,
    // a question of its own holds each to what the launch resolves without the line's word for it
    // (WindowLine.h, WindowLineNotPlayed). Another method is refused there by name. Of the precision, where
    // the operator moved it: eight bits by the line's own word is refused on every line, which no launch of
    // the application has stitched at; ten bits is opened where nothing compares it (the panorama alone, a
    // mask of the first frame, a game that names no kept frame) or the frame the game's rink mask keeps is of
    // ten bits, and refused over a frame kept at eight.
    {"stitching.sync_method",
     "the cameras' synchronization method, which the desktop names on every line: WindowLineNotPlayed holds it to "
     "the method the launch resolves without the line's word"},
    {"pipeline.hmstitcher.properties.high-bit-depth",
     "the stitcher's precision, which the desktop names on every line: WindowLineNotPlayed holds its mode to the "
     "one the launch resolves without the line's word, or else its precision to ten bits and to the frame the "
     "rink mask keeps"},
};

// Whether a playback line's options and overlay may name the setting at `path`, a dotted path as the
// ranks hold it: everything outside kCalibrationSettings, and inside them what kOpenPlaybackSettings
// opens. A key that holds one of the calibration's settings below it (`pipeline`, `game`) names all of
// them and is not open.
//
// The rink mask's frame time is not among the open ones, though the start-up's reading of a calibration
// decides by it for Program (CalibrationLaunch.h, SeeCalibration): on a stitched playback, which has no
// mask stage, the configurator writes a time the line names into the game's settings, as a generated one,
// where it is not the time the game resolves to by itself. A line that may calibrate may name it
// (kOpenCalibrationSettings).
bool PlaybackMayName(const std::string& path);

// Why the one application does not write the archives of a resolved Program launch it plays, as the words
// of a refusal; nothing where it writes them (unit 26). `sinks` are the line's, by the names its option takes.
//
// The rink map on an archive is drawn (unit 31b, ArchiveRinkMap.h): each archive's output is given the map,
// as the launcher's is. Settings of it that the launcher's resolver refuses are refused before this is asked,
// for every line (ProgramLaunchNotPlayed).
//
// A container or a profile that a layer above the baseline names for the sink of one of the line's
// archives and that the AMD outputs do not write: a container other than MP4, and a profile other than
// Main 10 for an HEVC archive or High for an H.264 one. The launcher refuses both by the key's rank and asks
// no profile of its mobile copy, and neither does this. The stitched archive is HEVC; the Program archive
// and the 4K copy are H.264 where their sink names it, HEVC otherwise, and either where the launch prefers
// H.264 (`video_out.prefer_h264`), which the configurator settles on the device. The structural file's own
// values of the two fields are no layer's: the outputs write MP4, Main 10 and High whatever they are.
//
// The launcher's own bitrate, `runtime.amd.output.bitrate_kbps` (unit 31b, ArchiveBitrate.h): where a layer
// above the baseline names the key and the line has the Program archive or the 4K copy, the launcher's own
// resolver of its archives is asked what it writes that archive at. What it refuses of the line is refused
// in its words; where the key decides the bitrate, the number is kept for the sinks' side, which writes the
// archive at it. A line on which no layer names the key is not asked about.
std::optional<std::string> ProgramArchivesNotWritten(const ProgramLaunch& launch, const std::set<std::string>& sinks);

// Why the one application does not show the preview of a resolved Program launch whose line has the render
// sink, as the words of a refusal; nothing where it shows it (unit 28).
//
// A render sink's own size, clock or lateness: `width`, `height`, `sync` or `qos` of a render sink's section
// that a layer above the baseline names. An NVIDIA launch sizes the window its sink opens by the first two,
// keeps the paced clock at a sink only where `sync` is on, and has the sink drop a late picture by `qos`. The
// AMD preview's picture has the size `desktop_preview` allows, it keeps the source's pace where the launch
// asks for normal speed and nowhere else, and what it does with a late picture is its own sink's rule: a
// launch that names one of the four would be shown otherwise than it asks, without a word. The AMD launcher
// reads none of them and plays such a launch; this refuses it by name. The structural file's own values are
// no layer's. The section's other keys name NVIDIA's device, its memory and its display plane
// (`gpu-id`, `nvbuf-memory-type`, `color-range`, `conn-id`, `plane-id`, `set-mode`) or the instance's one
// source (`source-id`, `link-to-demux`), and are passed over: an AMD launch has one device
// (runtime.amd.gpu_id), one source, and draws into the desktop's window or into none.
std::optional<std::string> ProgramPreviewNotShown(const ProgramLaunch& launch);

} // namespace hm::application::amd
