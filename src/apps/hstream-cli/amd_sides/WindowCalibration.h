// What the start-up reads of the desktop's main window's settings on a launch it sees calibrate, before the
// game is claimed.
//
// The main window names its settings on every line it makes (HStreamWindow::pipelineArguments), whether the
// game has still to be calibrated or not: a Play of a new game names 51 in Program's mode and 18 in Stitching
// Calibration mode. A launch the start-up sees calibrate names the keys of a closed table
// (CalibrationLaunch.h, kOpenCalibrationSettings): the calibration's own settings, each read before the
// claim as the application reads it. On the window's two lines it may name the keys of this second table
// beside them, kWindowCalibrationSettings: the window's settings that are no calibration's, each with its
// kind.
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
//     (SynchronizationNotOpened, PrecisionNotOpened, RendererNotOpened). The renderers are the two a launch
//     of the one application has calibrated with (kRenderedBy). The methods are all three (kSynchronizedBy):
//     a launch has calibrated by the sound and by the automatic method, and the one launch by the sensors
//     alone ended in the stitching library's refusal for its recordings. The precision is each mode, eight
//     bits as ten.
//
// Why a reader, where nothing of the calibration reads the value. The application's configurator reads a
// launch's settings in two groups around the first thing it writes of a calibration
// (Configurator::complete_configuration): before it the canonical mapping, the memory profile, the
// detector's tiling, the rink framing and the play tracker's file; after it the cameras' synchronization,
// the sound, and the stitch's precision with the tone; the application reads the pace before and the
// replay behind. A value of the second group that does not read ends the launch with the game written:
// published as pending, its files removed. So the tone's three are read here of every launch the start-up
// sees calibrate, whichever layer holds them, and not only where the line names one. The tone's own
// properties of the stitcher and of the cropper change places with the stitch's precision, and both orders
// are read: a cropper's own value out of bounds refuses a launch whose stitcher's own, the one a ten-bit
// stitch reads, is in bounds. The window writes the canonical keys, which stand above both.
// One exception to the two groups is left. On a line that names another reference than the game's
// (`--stitch-frame-time`), the configurator publishes the game as pending where it reconciles the reference,
// before it completes the configuration: there a value that the completion reads first (the label, the
// memory profile, the detector's tiling, the rink framing, the play tracker's file), given by a layer under
// the line's and not reading, ends the launch behind that write. What the canonical mapping reads does not:
// the application applies the mapping once ahead of that reconciliation (PipelineApp.cpp,
// Configurator::apply_supported_baseline_mappings), where a value that does not read ends the launch with
// nothing written. Of the first group this table reads what the line names, and the detector's tiling with
// the batch's size a layer names; such a line is written by hand.
//
// The tone is no setting of a calibration: the stitcher captures the frame a rink mask keeps before the
// tone, and converts the mask's own picture from the untoned canvas (stitcher.cpp, GenerateOutput).
// docs/gpu-backend-one-application-plan.md, unit 30i.
#pragma once

#include <filesystem>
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
     "the cameras are synchronized from their own tracks; the closed table holds the key too, as 0 or 1 of an "
     "exported job's own word, and this constant is not asked of a job's line or of a launch that only turns the "
     "saved output (CalibrationLaunch.h)"},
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
    // The scoreboard's settings, which the window writes in Program's mode: Keep timeline's word on every Play
    // that writes no archive of a game whose settings keep a timeline, and each control of the board where the
    // operator moved it (HStreamWindow::pipelineArguments). The cropper of the graph that plays draws and reads
    // the board; no pass of a calibration has a cropper.
    {"rink.scoreboard.readings.record",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "Keep timeline: whether the run keeps the board's readings as a timeline beside its archives, which the "
     "window writes as `false` on every Play without an archive: the graph that plays reads the board"},
    {"rink.scoreboard.readings.per_second",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "how many readings of the board a second the graph that plays publishes"},
    {"rink.scoreboard.readings.layout",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the layout the board is read with"},
    {"rink.scoreboard.display",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "which board Program shows: the arena's, the generated graphic, both or none"},
    {"rink.scoreboard.scoreboard_scale",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the size the cropper draws the board at"},
    {"rink.scoreboard.position",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "where on Program's picture the cropper draws the board"},
    {"rink.scoreboard.flip_horizontal",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "whether the cropper mirrors the board"},
    {"rink.scoreboard.flip_vertical",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the same, upside down"},
    {"rink.scoreboard.teams.home.name",
     WindowSettingKind::kPlaying,
     WindowLines::kProgram,
     nullptr,
     "the generated graphic's sides, which the window names where that graphic is selected: Home's name"},
    {"rink.scoreboard.teams.home.color", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "its colour"},
    {"rink.scoreboard.teams.home.icon", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "its logo"},
    {"rink.scoreboard.teams.away.name", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "Away's name"},
    {"rink.scoreboard.teams.away.color", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "its colour"},
    {"rink.scoreboard.teams.away.icon", WindowSettingKind::kPlaying, WindowLines::kProgram, nullptr, "its logo"},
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

// The statements of Configurator::apply_scoreboard_perspective that the scoreboard's reader below writes a
// second time: where the scale, the position and the two flips are taken from and how each is read.
// amd_window_calibration_test holds each to standing once in configurator.cpp.
inline constexpr const char* kScoreboardPlacementStatements[] = {
    "const auto readings = scoreboard::ResolveReadingSettings(config_);",
    "for (const char* path : hm::scoreboard::kScalePaths) {",
    "if (rank >= scale_rank) {",
    "const auto baseline = get_node(recording_config_layers_, \"baseline.rink.scoreboard.scoreboard_scale\");",
    "return absl::InvalidArgumentError(\"Scoreboard scale reset requires its baseline value\");",
    "if (!scale.IsScalar())",
    "if (!std::isfinite(value) || value <= 0)",
    "for (const char* path : hm::scoreboard::kPositionPaths) {",
    "if (rank < position_rank)",
    "if (!value->IsNull() && (!value->IsScalar() || !hm::scoreboard::ParsePosition(value->Scalar())))",
    "return absl::InvalidArgumentError(\"Scoreboard position must be upper-left, upper-center or upper-right\");",
    "for (const std::string axis : {\"horizontal\", \"vertical\"}) {",
    "const std::string path = \"rink.scoreboard.flip_\" + axis;",
    "value = get_node(recording_config_layers_, \"baseline.\" + path);",
    "if (!value || !value->IsScalar())",
    "cropper[\"private-properties\"][\"scoreboard-flip-\" + axis] = value->as<bool>() ? \"1\" : \"0\";",
};

// Why the scoreboard's settings of a resolved launch do not read, in the configurator's words; nothing where
// they read. As Configurator::apply_scoreboard_perspective reads them, which is one of the mappings the
// configurator completes a configuration with first, ahead of what it writes of a calibration:
//   - the readings', the display's and the sides' settings by the library's own reader, which the
//     configurator asks (hm::scoreboard::ResolveReadingSettings): the display one of four words, the rate a
//     whole number from 1 to 1000, Keep timeline's switch and the readings' log booleans, the timeline's
//     bound, a layout that is the rink's default, a managed one of the game's catalog, a bundled one by its
//     name or a file by its absolute path, read and parsed, and the two sides of a generated graphic;
//   - the scale: the value that stands highest among the canonical key and the cropper's six (by the layer
//     that wrote it, and among equals the later of hm::scoreboard::kScalePaths), the baseline's where that
//     is null: one value, a number that is finite and above nought;
//   - the position: each of the canonical key and the cropper's six that stands at least as high as the
//     ones before it (hm::scoreboard::kPositionPaths): null, or one of the three words
//     hm::scoreboard::ParsePosition takes;
//   - the two flips: the canonical key's value, the baseline's where it is null: a YAML boolean.
// The AMD launcher's own resolvers are asked of the same launch by the scoreboard's question, which the
// start-up asks of every Program line before the tables (ScoreboardLaunch.h): a value both refuse is
// refused there first, in the launcher's words.
std::optional<std::string> ScoreboardSettingsDoNotRead(const ProgramLaunch& launch);

// What the application's own parsers refuse of two settings of this table, as the words of a refusal without
// their beginning; nothing where the parsers take both. Whichever layer holds the value, because the parsers
// read the document the configurator resolves; and asked of every line the start-up opens for Program or for
// the panorama, one that plays too (CalibratingLaunchNotOpened): the parsers end a launch that plays behind
// the claim, with nothing of its game written unless the configurator found the game stale, and a launch
// that calibrates or turns the saved output with the game written.
//   - `pipeline.primary-gie.model-engine-file`, where Program's graph is the launch's (`program`): one value,
//     and a path the detector's parser resolves (parse_gie_yaml, with getAbsoluteFilePathYaml, which is asked
//     here, against `structural_directory`, the directory of the structural file). A path that does not
//     exist resolves. One whose resolution fails otherwise (a component that is no directory, a directory
//     that may not be searched, a link that loops, a name too long) ends the parser of the first pipeline
//     whose detector is on. No AMD side reads the path: it names NVIDIA's compiled detector.
//   - `pipeline.ds-playtracker.private-properties.telemetry-game-id`: where the launch records nothing, a
//     text without `=`, `;` or a NUL, in the words of the parser of the play tracker's private properties
//     (append_plugin_private_properties_from_yaml), which reads them on every pipeline, a calibration's
//     pass among them. The text is made as that parser makes it: a scalar's own, and of a map or a list
//     what YAML writes of it. Where a recording is made the launcher's resolver has held the name to such a text
//     before this, or, in a managed run, put the game's own in its place
//     (program/ProgramTelemetryConfig.cpp), as the configurator does: a launch of no kind that names no
//     directory, a desktop's launch whose own layer switches the recording off and a managed run with the
//     recording off record nothing.
// The two parsers' statements are held by no test: a change of what
// append_plugin_private_properties_from_yaml refuses of a private property's value, or of how parse_gie_yaml
// resolves the engine's path, is made here in the same change.
std::optional<std::string> ParsersRefuse(
    const ProgramLaunch& launch,
    bool program,
    const std::filesystem::path& structural_directory);

// Why a resolved launch that the start-up sees calibrate is not opened for a value of this table's playing
// settings, as the words of a refusal ("calibrating with a setting that does not read: ..."); nothing where
// each reads. Read as the application reads each, of the document the configurator resolves:
//   - the outputs' label, of every such launch: one value that hm::output_label::Normalize takes as text,
//     in its words, as Configurator::complete_configuration gives it to the publication first of all. (The
//     word `--output-label=` is normalized by the parser; the key by an option is not.)
//   - the pace: a YAML boolean (PipelineApp.cpp, where the playback's settings are resolved); a null is
//     none there;
//   - the tone: ToneDoesNotRead, of every such launch;
//   - the camera's and the tracking's nine, where the launch names one and Program's graph is the launch's
//     (`program`): the shared mapping itself (hm::tracking::ResolveProgramCameraConfig), over the play
//     tracker's file the launch names, found as the AMD launcher's loader finds it;
//   - the detector's tiling, where the launch names it: hm::detection::ReadTileInferenceSettings, of the
//     detector's section; and, with the tiling on, the configurator's next statement: a batch's size that a
//     layer names at another value than 2 is refused in its words ("Two-tile inference requires
//     primary-gie.batch-size=2");
//   - the other backend's compiled detector and the game's name in the play tracker's database, whichever
//     layer holds them: as the application's own parsers read them (ParsersRefuse);
//   - a drawing's switch, where the launch names it: a YAML boolean for a canonical one and for the
//     cropper's own, as the configurator's mapping reads the canonical ones; and for the analytics' own five,
//     which the mapping leaves as the line wrote them, the analytics' reader's rule, which takes 1 and 0 too
//     (player_analytics/Config.cpp);
//   - NOT the play tracker's database: what the launch records is the question's that every Program line is
//     asked of its recording before this one (RecordingLaunch.h), with the launcher's own resolver;
//   - which sweater is Home's, where the launch names it under either of the window's two keys: `null`, `~`,
//     `1`, `0` or a YAML boolean, as the configurator's mapping reads it, in its words.
// The player analytics' models, the replay's settings and the planned camera are read by the questions
// every Program line is asked before this one (ProgramLaunch.h, ProgramNotPlayedWhateverItsCalibration).
std::optional<std::string> WindowSettingDoesNotRead(
    const ProgramLaunch& launch,
    bool program,
    const std::filesystem::path& structural_directory);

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
// is weak or constant; use audio or record shared rig movement) with status 9, before a calibration had
// begun and with no record of one. The AMD launcher ends the same line in the same words another way: with
// status 1 and the record of a calibration that failed, because it has reserved its calibration when it
// synchronizes the cameras, and on a line that names no owner it leaves the game pending under the owner it
// reserved. What was not played: a game whose sensors give an offset. No kept recording has the shared rig
// movement that takes.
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
//     where it is forced (`forced`), where the game saves no offset for one of its cameras (under the game's
//     own key, or under the older key `stitching.frame_offsets` where the game's own holds no map, as the
//     configurator copies it), or where the cameras' saved starts are not the ones the offsets were made for
//     (CalibrationPlaylists.cpp: `force || resynchronize`). Playlists that change under a pending calibration
//     are found only once the game is claimed. What cannot be asked before the claim: whether two
//     recordings' sensors give an offset. The automatic method chooses between them and the sound once the
//     game is written, and a launch that names the sensors alone ends there, in the library's words, where
//     they give none. On a forced line of
//     a calibrated game that end stands behind the forced clean (the shared configurator's order, NVIDIA's
//     too): the game has lost its calibration by then, and the next launch calibrates it. The window's own
//     Restart Stage has cleaned before it launches.
//   - Where it does not, the method is read and not used, but for a game whose generated camera roles
//     expire, which the configurator then infers and synchronizes again: a method the line names has to be
//     the one the launch resolves without its word (the game's, else the account's, else the baseline's).
std::optional<std::string> SynchronizationNotOpened(const ProgramLaunch& launch, bool forced);

// Why the synchronization method a launch resolves does not read, whichever layer holds it, as the words of
// a refusal; nothing where it is one of the three words. The stitching library's own reading where it
// gathers a game's playlists (hm::stitching::GatherCalibrationPlaylists): a value that is no scalar is not
// set, and a word is one of `audio`, `imu` and `auto`. Asked of a launch that only turns the saved output:
// the configurator gathers the playlists behind the turn's drop of the saved rink mask, the stitched still
// and the scoreboard's corners, and a word that is none of the three ends the launch there with the three
// gone. Whether a method the line names is the one the game's cameras were synchronized by is not asked
// here: that is the rule of a line that plays.
std::optional<std::string> SynchronizationDoesNotRead(const ProgramLaunch& launch);

// Why a launch the start-up sees calibrate is not opened for the precision of its stitch, as the words of a
// refusal; nothing where it is.
//
// The application makes a calibration at the precision its mode gives: the stills of a solve and the frame
// a rink mask keeps are of the sources' format, which Configurator::configure_source_bit_depth sets once
// the game is written. The AMD launcher calibrates at ten bits whatever the key says
// (program/AmdCalibrationGraph.cpp). A calibration at eight bits plays: a mask made again at eight bits and
// an alignment of eight-bit cameras by unit 30k's launches, and an alignment at eight bits by the desktop's
// box on the window's line by this unit's. So a launch is opened at each mode, and the precision's question
// of every line (StitchPrecision.h, PrecisionNotPlayed), which is asked before this one, has refused what
// it refuses of any launch: a mode that names none, the switch under another name, and the stitched archive
// at eight bits where the precision is known before the claim, which is a forced mode and the automatic one
// over cameras the game saves.
//
// One launch is left to this question: the stitched archive (`stitched_archive`: it is among the line's
// sinks) on a launch that calibrates a game that saves no cameras yet, under the automatic mode. It is what
// that question lists as left behind the claim (StitchPrecision.h: cameras whose depth is not known there
// with the stitched archive), closed for this one launch: that question reads the saved cameras alone, the
// configurator finds such a game's chapters once the game is claimed, and the sinks' side then refuses an
// eight-bit panorama behind the calibration. So the chapters are found here as the configurator will find
// them (hm::stitching::get_available_videos, which reads the game's directory and writes nothing), and a
// chapter whose header says fewer than ten bits (hm::stitching::ReadCameraTrackFormat) refuses the launch in
// the sinks' side's words, with the chapter's name: "a stitched archive from a panorama that is not the
// stitcher's ten-bit one (...)". Without the stitched archive nothing is asked, no chapter is looked for and
// none is opened. The AMD launcher stitches such a game at ten bits and writes the archive.
//   - NOT ASKED: a chapter whose header does not read, or gives no depth. The configurator settles such a
//     chapter with a decoder once the game is claimed, and cameras that then decode at eight bits end the
//     launch at the stitched archive's first panorama, behind the calibration: nothing here knows it
//     before. The header of an H.264 or HEVC chapter gives the depth.
std::optional<std::string> PrecisionNotOpened(const ProgramLaunch& launch, bool stitched_archive);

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
// says `--force-reconfigure`, `stitched_archive` that the stitched archive is among the line's sinks, and
// `structural_directory` is the directory of the structural file the launch reads.
//
// `job` says that the line is an exported job's, which calibrates and is opened (unit 31j, JobLaunch.h). The
// recipe the window saves for a job names this table's keys as its other lines do (unit 30n), and the one
// key both tables hold, the sound's switch, is the closed table's there: 0 or 1 of the line's own word, so
// the constant is not asked. Everything else here is asked of a job's line as of any: each of those
// questions only refuses, some for a value a lower layer holds, and keeps a job from ending behind the claim
// with its game written.
//
// `turns` says that the launch only turns the saved output and calibrates nothing (unit 30c; the window's
// Stitching Calibration mode with its Rotation control moved). The application's configurator drops the
// saved rink mask, the stitched still and the scoreboard's corners of such a launch where it finds the
// rotation changed, and reads the second group of the launch's settings behind that: the tone's three
// among them. So every playing setting and the memory profile are asked of it as of a launch that
// calibrates, in the words of a turn ("turning the stitched output with a setting that does not read:
// ..."). That is a reason for the readers and none for the constant, which is not asked of it: the sound's
// switch on a launch that only turns stays the closed table's, 0 or 1 of the line's own word, as it was
// before the window's table was such a launch's. The renderer's question is asked of it in the same words.
// Of the method and the precision, such a launch keeps its calibration, and what its line names of the two
// is the question of a line that plays (WindowLine.h, WindowLineNotPlayed), which the start-up asks behind
// this one; that the method the launch resolves reads, whichever layer holds it, is asked here
// (SynchronizationDoesNotRead), because the configurator reads it behind the drop.
std::optional<std::string> WindowCalibrationNotOpened(
    const ProgramLaunch& launch,
    bool program,
    bool forced,
    bool stitched_archive,
    const std::filesystem::path& structural_directory,
    bool job = false,
    bool turns = false);

} // namespace hm::application::amd
