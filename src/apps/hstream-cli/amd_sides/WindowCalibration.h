// What the start-up reads of the desktop's main window's settings on a launch it sees calibrate, before the
// game is claimed.
//
// The main window writes some seventy settings on every line it makes (HStreamWindow::pipelineArguments),
// whether the game has still to be calibrated or not. A launch the start-up sees calibrate names the keys
// of one closed table and nothing else (CalibrationLaunch.h, kOpenCalibrationSettings): the calibration's
// own settings, each read before the claim as the application reads it. This is the second table of such a
// launch, kWindowCalibrationSettings: the window's settings that are no calibration's, each with its kind.
//
//   - A constant is written by the window's source at one value, and is open at that value alone
//     (WindowConstantIsAnother). The Stitching Experiments dialog's and the window's six of one statement
//     are the closed table's own (CalibrationLaunch.h, kDesktopConstants); this table holds the window's
//     others.
//   - A playing setting is read by the graph that plays, once the calibration is made: by no pass of a
//     calibration, by no choice the configurator saves and by nothing the calibration leaves in the game.
//     It is open at every value its reader takes (WindowSettingDoesNotRead), which is the application's
//     own reader of it. Two are held closer by questions every Program launch is asked: the player
//     analytics' models to off, by the AMD launcher's admission; and a camera framed by the rink map to a
//     launch that leaves its alignment as it is, because a reviewed rink map is the map of the alignment it
//     was made on (RinkFramingLaunch.h, RinkFramingOverANewAlignment): framed, a launch that makes its mask
//     again is played and one that makes its alignment is refused by the game's name.
//   - A calibration's own setting that the window names on every line: how the cameras are synchronized,
//     the stitch's precision, and which renderer makes the maps. Each has a rule of its own
//     (SynchronizationNotOpened, PrecisionNotOpened, RendererNotOpened), and is open at the values a
//     launch of the one application has calibrated with (kSynchronizedBy, kRenderedBy; ten bits).
//
// Why a reader, where nothing of the calibration reads the value. The application's configurator reads a
// launch's settings in two groups around the first thing it writes of a calibration
// (Configurator::complete_configuration): before it the canonical mapping, the memory profile, the
// detector's tiling, the rink framing and the play tracker's file; after it the cameras' synchronization,
// the sound, and the stitch's precision with the tone; the application reads the pace before and the
// replay behind. A value of the second group that does not read ends the launch with the game written:
// published as pending, its files removed. So the tone's three are read here of every launch the start-up
// sees calibrate, whichever layer holds them, and not only where the line names one.
//
// The tone is no setting of a calibration: the stitcher captures the frame a rink mask keeps before the
// tone, and converts the mask's own picture from the untoned canvas (stitcher.cpp, GenerateOutput).
// docs/gpu-backend-one-application-plan.md, unit 30i.
#pragma once

#include <optional>
#include <string>

#include "hstream/src/libs/stitching/ImuSynchronization.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

namespace hm::application::amd {

enum class WindowSettingKind {
  // One value, which the window's source writes.
  kConstant,
  // A setting of the graph that plays.
  kPlaying,
  // A setting of the calibration's own, by a rule of its own.
  kCalibrations,
};

// Which of the window's two lines names a setting: both, or Program's alone. The window writes the settings
// of Program's stages only where its line is Program's (HStreamWindow::pipelineArguments, under
// `if (!calibration_only)`), and the panorama's line, Stitching Calibration mode, has none of those stages.
enum class WindowLines {
  kBoth,
  kProgram,
};

// One setting of the main window's line that a launch the start-up sees calibrate may name: the leaf, its
// kind, which of the window's lines names it, a constant's value as the window's source writes it, and why it
// is no setting of a calibration.
struct WindowSetting {
  const char* key;
  WindowSettingKind kind;
  WindowLines lines;
  const char* value;
  const char* why;
};

inline constexpr WindowSetting kWindowCalibrationSettings[] = {
    {"pipeline.hmaudio.enable",
     WindowSettingKind::kConstant,
     WindowLines::kBoth,
     "1",
     "the launch's sound, which the window switches on for every line: a pass of a calibration writes none, and "
     "the cameras are synchronized from their own tracks"},
    {"output.label",
     WindowSettingKind::kPlaying,
     WindowLines::kBoth,
     nullptr,
     "the label the launch's outputs are published under, which the window names on every line with `--output-label=` "
     "(the launcher's parser makes the key of that word): a calibration publishes its files under no label"},
    {"playback.realtime",
     WindowSettingKind::kPlaying,
     WindowLines::kBoth,
     nullptr,
     "whether the graph that plays keeps the recording's pace: a pass of a calibration is not paced"},
    {"video_out.tone.shadow_lift_percent",
     WindowSettingKind::kPlaying,
     WindowLines::kBoth,
     nullptr,
     "the tone's shadow lift: the frame a rink mask keeps and the mask's picture are taken before the tone"},
    {"video_out.tone.lift_shadow_black_point",
     WindowSettingKind::kPlaying,
     WindowLines::kBoth,
     nullptr,
     "the tone's black point"},
    {"video_out.tone.exposure", WindowSettingKind::kPlaying, WindowLines::kBoth, nullptr, "the tone's exposure"},
    {"rink.tracking.cam_ignore_referees",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "whom the camera's policy passes over: the play tracker's, which no pass of a calibration has"},
    {"rink.tracking.cam_ignore_goalies",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same policy"},
    {"rink.tracking.cam_ignore_largest",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same policy"},
    {"rink.tracking.cam_ignore_largest_count",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same policy"},
    {"rink.tracking.cam_ignore_oversized",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same policy"},
    {"rink.tracking.cam_oversized_percent",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same policy"},
    {"rink.camera.follower_box_scale_width",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "how wide the camera frames the play: the play tracker's"},
    {"rink.camera.follower_box_scale_height",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "how high it frames the play"},
    {"rink.camera.zoom_in_aggressiveness",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "how readily the camera zooms in"},
    {"pipeline.primary-gie.tiled-inference.enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "whether the detector reads two tiles of a frame: model preparation's request reads it (DetectorRequest.h), "
     "and no pass of a calibration has a detector"},
    {"pipeline.primary-gie.model-engine-file",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the path of another backend's compiled detector, which the window names beside a changed inference file: "
     "no AMD side reads it"},
    {"runtime.gpu_memory_profile",
     WindowSettingKind::kPlaying,
     WindowLines::kBoth,
     nullptr,
     "the session's memory profile, which sizes the graph's buffers and workspaces and no map: one of the "
     "three words the configurator takes (MemoryProfileNotOpened)"},
    {"pipeline.ds-playtracker.private-properties.rink-camera-enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "whether the camera is framed by the rink map: played behind a mask made again, and refused on a launch that "
     "makes its alignment (RinkFramingLaunch.h)"},
    {"pipeline.ds-playtracker.private-properties.rink-camera-anticipate",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "an adjustment of that framing"},
    {"pipeline.ds-playtracker.private-properties.rink-camera-frame-goals",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "an adjustment of that framing"},
    {"pipeline.ds-playtracker.private-properties.rink-camera-adaptive-zoom",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "an adjustment of that framing"},
    {"pipeline.player-analytics.pose.enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a model of the player analytics: off by the AMD launcher's admission, which Program's line is asked"},
    {"pipeline.player-analytics.jersey.enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same, off"},
    {"pipeline.player-analytics.action.enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same, off"},
    {"team.enabled", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "the same, off"},
    {"pipeline.player-analytics.team.enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same, off"},
    {"pipeline.tracker.reid-enable",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the tracker's own model: the same, off"},
    {"plot.plot_pose",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a drawing of the picture that plays"},
    {"pipeline.player-analytics.draw-pose",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same drawing"},
    {"pipeline.player-analytics.pose.continuous-drawing",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same drawing"},
    {"plot.plot_jersey_numbers",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a drawing of the picture that plays"},
    {"pipeline.player-analytics.draw-jerseys",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same drawing"},
    {"plot.plot_actions",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a drawing of the picture that plays"},
    {"pipeline.player-analytics.draw-actions",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same drawing"},
    {"plot.plot_teams",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a drawing of the picture that plays"},
    {"pipeline.player-analytics.draw-teams",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same drawing"},
    {"plot.plot_individual_player_tracking",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the players' boxes"},
    {"pipeline.hmplaycropper.plot-player-tracking",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the players' boxes"},
    {"telemetry.reuse.mode",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "whether the launch replays a recording: off on a launch that calibrates, by the questions every line is "
     "asked (CalibrationOfALaterPart, PanoramaLineReadsNoRecording)"},
    {"telemetry.reuse.database",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the recording a replay reads"},
    {"telemetry.reuse.run_id",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the run of that recording"},
    {"rink.camera.look_ahead.enabled",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "a camera planned over a replay"},
    {"pipeline.ds-playtracker.private-properties.telemetry-db-dir",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "where the play tracker of the graph that plays writes its database, which no pass of a calibration has: what "
     "the launch records is read by the question every Program line is asked (RecordingLaunch.h)"},
    {"pipeline.ds-playtracker.private-properties.telemetry-game-id",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the game's name in that database"},
    {"game.home_is_dark",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "which sweater is Home's, for the colours of the rink map on a picture that plays: no setting of a "
     "calibration"},
    {"pipeline.player-analytics.home-is-dark",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same, under the analytics' own key, which the window writes beside it"},
    {"stitching.sync_method",
     WindowSettingKind::kCalibrations,
     WindowLines::kBoth,
     nullptr,
     "how the two cameras are synchronized, where the launch synchronizes them: SynchronizationNotOpened"},
    {"pipeline.hmstitcher.properties.high-bit-depth",
     WindowSettingKind::kCalibrations,
     WindowLines::kBoth,
     nullptr,
     "the stitch's precision, at which a calibration's stills and the frame its rink mask keeps are made: "
     "PrecisionNotOpened"},
    {"stitching.canvas_renderer",
     WindowSettingKind::kCalibrations,
     WindowLines::kBoth,
     nullptr,
     "which renderer makes the maps of the calibration this launch makes: RendererNotOpened"},
};

// Whether a launch the start-up sees calibrate may name the setting at `path` by this table: a line of it,
// exactly, that the window writes on the launch's line: Program's (`program`) or the panorama's. A key below
// one of them is none.
bool WindowCalibrationMayName(const std::string& path, bool program);

// Why a resolved launch is not opened for the value its options or its overlay give one of the table's
// constants, as the words of a refusal; nothing where each it names holds the constant's value. The value is
// compared as the text the document holds, which is the text the line wrote.
std::optional<std::string> WindowConstantIsAnother(const ProgramLaunch& launch);

// The statements of Configurator::configure_source_bit_depth that the tone's reader below writes a second
// time: the three settings with their bounds, the four places a value can stand with the order they are
// taken in, and how a value is read. amd_window_calibration_test holds each to standing once in
// configurator.cpp.
inline constexpr const char* kToneStatements[] = {
    "{\"Bring_Up_Shadows\", \"shadow-lift\", 0.0, 100.0, false, false},",
    "{\"Lift_Shadow_Black_Point\", \"shadow-lift-black-point\", 0.0, 1.0, true, false},",
    "{\"Exposure_x100\", \"exposure\", 0.0, 1.3, false, true},",
    "add_candidate(tone_key, 4, false);",
    "add_candidate(ui_path, 3, true);",
    "add_candidate(stitcher_path, high_bit_depth ? 2 : 1, false);",
    "add_candidate(cropper_path, high_bit_depth ? 1 : 2, false);",
    "(candidate.rank == selected->rank && candidate.priority > selected->priority)) {",
    "return absl::InvalidArgumentError(selected->path + \" must be true, false, 1, or 0\");",
    "if (selected->ui_value && spec.ui_hundredths)",
    "if (!std::isfinite(value) || value < spec.minimum || value > spec.maximum) {",
};

// Why the tone of a resolved launch does not read, in the configurator's words; nothing where its three
// settings read. As Configurator::configure_source_bit_depth reads them once the game is written: for each
// of the three the value that stands highest among the canonical key, the desktop's control, the
// stitcher's property and the cropper's (by the layer that wrote it, then by that order; the last two
// change places with the stitch's precision, so both orders are read), a number inside its bounds or a
// switch spelled true, false, 1 or 0.
std::optional<std::string> ToneDoesNotRead(const ProgramLaunch& launch);

// Why a resolved launch that the start-up sees calibrate is not opened for a value of this table's playing
// settings, as the words of a refusal ("calibrating with a setting that does not read: ..."); nothing where
// each reads. Read as the application reads each, of the document the configurator resolves:
//   - the outputs' label, of every such launch: one value that hm::output_label::Normalize takes as text,
//     in its words, as Configurator::complete_configuration gives it to the publication first of all. (The
//     word `--output-label=` is normalized by the parser; the key by an option is not.)
//   - the pace: a YAML boolean (PipelineApp.cpp, where the playback's settings are resolved);
//   - the tone: ToneDoesNotRead, of every such launch;
//   - the camera's and the tracking's nine, where the launch names one and Program's graph is the launch's
//     (`program`): the shared mapping itself (hm::tracking::ResolveProgramCameraConfig), over the play
//     tracker's file the launch names, found as the AMD launcher's loader finds it;
//   - the detector's tiling, where the launch names it: hm::detection::ReadTileInferenceSettings, of the
//     detector's section;
//   - the other backend's compiled detector, where the launch names it: one value;
//   - a drawing's switch, where the launch names it: a YAML boolean, as the configurator's mapping reads
//     the four it maps;
//   - the play tracker's database and the game's name in it, where the launch names one: one value each,
//     which the question every Program line is asked of its recording then reads (RecordingLaunch.h);
//   - which sweater is Home's, where the launch names it under either of the window's two keys: `null`, `~`,
//     `1`, `0` or a YAML boolean, as the configurator's mapping reads it, in its words.
// The player analytics' models, the replay's settings and the planned camera are read by the questions
// every Program line is asked before this one (ProgramLaunch.h, ProgramNotPlayedWhateverItsCalibration).
std::optional<std::string> WindowSettingDoesNotRead(const ProgramLaunch& launch, bool program);

// Why a launch the start-up sees calibrate is not opened for the session's memory profile, where its options
// or its overlay name it; nothing where they name none, or one of the three profiles. Read as
// Configurator::apply_gpu_memory_profile reads the launch's word: lower case, `_` for `-`, `low-memory` for
// `low`, `full` and `normal` for `standard`; any other word is refused as that function refuses it, once the
// game is claimed and before it writes. The profile sizes the graph's buffers and the stitcher's workspace
// and no map: `low` gives the stitcher the compact workspace, `standard` the structural one, and `auto` the
// one of the two that the device's memory selects. No device is asked here. The desktop names the key only
// where its operator chose a profile.
std::optional<std::string> MemoryProfileNotOpened(const ProgramLaunch& launch);

// The methods a launch that synchronizes its cameras is opened for: all three. Nothing of an AMD side is in
// a method: the shared configurator asks the stitching library (calculate_stitching_synchronization), and
// what it answers goes into the arithmetic every method shares. What was played, each in a launch for real:
// by the sound, a launch that calibrated and played; by the automatic method, which asks the cameras' motion
// sensors first and takes the sound where they give no offset, a launch that took the sound and calibrated
// and played; by the sensors alone, a launch that ended in the library's words for its game (IMU correlation
// is weak or constant; use audio or record shared rig movement), with the game claimed by nobody and no
// calibration begun, as the AMD launcher ends the same line. What was not: a game whose sensors give an
// offset. No kept recording has the shared rig movement that takes.
inline constexpr hm::stitching::SynchronizationMethod kSynchronizedBy[] = {
    hm::stitching::SynchronizationMethod::kAudio,
    hm::stitching::SynchronizationMethod::kImu,
    hm::stitching::SynchronizationMethod::kAuto,
};

// Why a launch the start-up sees calibrate is not opened for the method its cameras are synchronized by
// (`stitching.sync_method`), as the words of a refusal; nothing where it is.
//   - The value reads, as hm::stitching::GatherCalibrationPlaylists reads it once the game is written: a
//     scalar that hm::stitching::parse_synchronization_method takes. Whichever layer holds it.
//   - Where the launch synchronizes the cameras, the method is the calibration's own: one of kSynchronizedBy
//     is open, and another is refused by name until a launch has synchronized by it. A launch synchronizes
//     where it is forced (`forced`), where the game saves no offset for one of its cameras, or where the
//     cameras' saved starts are not the ones the offsets were made for (CalibrationPlaylists.cpp: `force ||
//     resynchronize`). Playlists that change under a pending calibration are found only once the game is
//     claimed. What cannot be asked before the claim: whether two recordings' sensors give an offset. The
//     automatic method chooses between them and the sound once the game is written, and a launch that
//     names the sensors alone ends there, in the library's words, where they give none.
//   - Where it does not, the method is read and not used, but for a game whose generated camera roles
//     expire, which the configurator then infers and synchronizes again: a method the line names has to be
//     the one the launch resolves without its word (the game's, else the account's, else the baseline's).
std::optional<std::string> SynchronizationNotOpened(const ProgramLaunch& launch, bool forced);

// Why a launch the start-up sees calibrate is not opened for the precision of its stitch, as the words of a
// refusal; nothing where the calibration is made at ten bits.
//
// The application makes a calibration at the precision its mode gives: the stills of a solve and the frame
// a rink mask keeps are of the sources' format, which Configurator::configure_source_bit_depth sets once
// the game is written. The AMD launcher calibrates at ten bits whatever the key says
// (program/AmdCalibrationGraph.cpp). So a launch is opened where the mode gives ten bits, and refused by
// name where it gives eight, whichever layer holds the mode: the line's word, the game's own settings or the
// account's. (A line that PLAYS at the eight bits its game's own settings give is opened: WindowLine.h.)
//   - The mode is read by the configurator's rule with the functions a line that plays is read by
//     (WindowLine.h: ChooseStitchPrecision, ReadStitchPrecisionMode; the configurator's statements they write
//     a second time are held there, kStitchPrecisionStatements): of the stitcher's key and the desktop's
//     control, the one of the higher rank, the stitcher's own where they tie; `auto`, `true`, `1`, `false`
//     or `0` in any case; `auto` where no layer holds either.
//   - `auto`: ten bits where every chapter of the game's cameras says ten bits or more in its header
//     (hm::stitching::ReadCameraTrackFormat). The chapters are the saved cameras' (`game.videos`), and for a
//     game that saves none the ones the stitching library finds in its directory
//     (hm::stitching::get_available_videos, which reads the directory and writes nothing). A chapter whose
//     header says fewer than ten bits is refused by its name.
//   - NOT ASKED: a chapter whose header does not read, or gives no depth. The configurator settles such a
//     chapter with a decoder once the game is claimed, and cameras that then decode at eight bits make the
//     calibration at eight: nothing here knows it before. The header of an H.264 or HEVC chapter gives the
//     depth.
std::optional<std::string> PrecisionNotOpened(const ProgramLaunch& launch);

// The renderers a launch of the one application has rendered a calibration's maps with, each in a launch for
// real that calibrated and played: the in-process renderer, and Hugin's own, which renders with nona and
// enblend.
inline constexpr hm::stitching::CanvasRenderer kRenderedBy[] = {
    hm::stitching::CanvasRenderer::kNative,
    hm::stitching::CanvasRenderer::kHugin,
};

// Why a launch the start-up sees calibrate is not opened for the renderer of its maps
// (`stitching.canvas_renderer`), as the words of a refusal; nothing where it is one of kRenderedBy.
// Read with the AMD launcher's resolver (hm::program::ResolveCalibrationCanvasRenderer: the canonical key
// and the stitcher's own by the layer that wrote each), which is the configurator's rule. The tools Hugin's
// renderer runs are asked of every solve before this (CalibrationLaunch.h, SolveToolMissing).
std::optional<std::string> RendererNotOpened(const ProgramLaunch& launch);

// What a launch the start-up sees calibrate is refused for of the window's settings: a constant at another
// value; a playing setting that does not read and the memory profile; then the calibration's own three.
// Asked behind the closed table's own values (CalibrationLaunch.h,
// CalibrationValueDoesNotRead). `program` says that Program's graph is the launch's, `forced` that the line
// says `--force-reconfigure`.
std::optional<std::string> WindowCalibrationNotOpened(const ProgramLaunch& launch, bool program, bool forced);

} // namespace hm::application::amd
