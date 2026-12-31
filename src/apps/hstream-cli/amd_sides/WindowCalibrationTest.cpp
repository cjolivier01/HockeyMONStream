// What the start-up reads of the desktop's main window's settings on a launch it sees calibrate
// (WindowCalibration.h): the second table of such a launch, beside the closed one; its constant at the one
// value the window writes; each playing setting as the application reads it; the statements of the
// configurator that the tone's reader writes a second time; and where the closed table's questions ask it.
//
// The game is this test's own and holds nothing: no GPU is asked, no launch is made, and nothing asked
// here writes below the test's root.
// docs/gpu-backend-one-application-plan.md, unit 30i.
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/WindowCalibration.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checked << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

std::string Said(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("nothing");
}

bool Begins(const std::string& text, const std::string& with) {
  return text.rfind(with, 0) == 0;
}

const char kUnread[] = "calibrating with a setting that does not read: ";
const char kNoBoard[] = "pipeline.hmplaycropper.show-scoreboard=0";

// The launch of the test's game with these options, as the start-up resolves it.
absl::StatusOr<amd::ProgramLaunch> Resolved(std::vector<std::string> options) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = "game";
  options.push_back(kNoBoard);
  launch.options = std::move(options);
  return amd::ResolveProgramLaunch(launch);
}

// What a question says of the launch with these options; "unresolved: ..." where the launch does not resolve.
template <class Question>
std::string Asked(const std::vector<std::string>& options, const Question& question) {
  const auto launch = Resolved(options);
  if (!launch.ok())
    return "unresolved: " + std::string(launch.status().message());
  return Said(question(*launch));
}

std::string NotOpened(const std::vector<std::string>& options, bool program = true, bool forced = false) {
  return Asked(options, [&](const amd::ProgramLaunch& launch) {
    return amd::WindowCalibrationNotOpened(launch, program, forced);
  });
}

void Row(const std::string& got, const std::string& expected, const std::string& what) {
  Expect(got == expected, what + ": " + got);
}

// The table: its keys are leaves no other table of a calibrating launch holds, a playing line may name each
// as it names any setting outside the calibration's, and a launch that calibrates may name each on the line
// the window writes it on: Program's, and the panorama's for the settings of both.
void TheTable() {
  amd::CalibratingLine program, panorama, retains;
  panorama.calibration_only = true;
  retains.calibration_only = true;
  retains.materializes = true;
  std::set<std::string> keys;
  std::vector<std::string> named, of_both;
  for (const amd::WindowSetting& setting : amd::kWindowCalibrationSettings) {
    const std::string key = setting.key;
    const bool both = setting.lines == amd::WindowLines::kBoth;
    Expect(keys.insert(key).second, "the table names a key once: " + key);
    Expect(amd::WindowCalibrationMayName(key, /*program=*/true), "Program's line that calibrates may name " + key);
    Expect(
        amd::WindowCalibrationMayName(key, /*program=*/false) == both,
        std::string(both ? "the panorama's line may name " : "the panorama's line may not name ") + key);
    for (const bool line : {true, false}) {
      Expect(!amd::WindowCalibrationMayName(key + ".below", line), "and no key below " + key);
      Expect(!amd::WindowCalibrationMayName(key.substr(0, key.rfind('.')), line), "nor the map above " + key);
    }
    Expect(!amd::CalibrationMayName(key), "the closed table does not hold " + key);
    // A playing setting is outside the calibration's settings, and a line that plays names it freely. The
    // calibration's own are another table's on such a line.
    if (setting.kind != amd::WindowSettingKind::kCalibrations)
      Expect(amd::CalibratingLineMayName(key), "a line that plays may name " + key);
    Expect(
        (setting.kind == amd::WindowSettingKind::kConstant) == (setting.value != nullptr),
        "a constant has its value and a playing setting none: " + key);
    Expect(setting.why && *setting.why, "the table says why " + key + " is no setting of a calibration");
    named.push_back(key + "=" + (setting.value ? setting.value : "0"));
    if (both)
      of_both.push_back(named.back());
  }
  // The settings the window writes on both of its lines: the sound's constant, the outputs' label, the pace,
  // the tone's three, the memory profile, and the calibration's own three.
  Expect(of_both.size() == 10, "ten settings are of both lines: " + std::to_string(of_both.size()));
  const auto outside = [](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    return Asked(
        options, [&](const amd::ProgramLaunch& launch) { return amd::CalibrationNamesOutsideItsTable(launch, line); });
  };
  const auto refused = [](const std::string& key) {
    return "calibrating: the launch's options or overlay name " + key +
        ", and a launch that calibrates game names only the settings its table opens (kOpenCalibrationSettings)";
  };
  Row(outside(named, program), "nothing", "Program's line that names every key of the window's table");
  Row(outside(of_both, panorama), "nothing", "the panorama's line that names every key of both lines");
  Row(outside({"rink.camera.zoom_in_aggressiveness=50"}, panorama),
      refused("rink.camera.zoom_in_aggressiveness"),
      "the panorama's line that names a setting of Program's stages");
  Row(outside({"video_out.tone.exposure=0.5"}, retains),
      refused("video_out.tone.exposure"),
      "a line that only retains a frame plan's frames is none of the window's");
  Row(outside({"rink.camera.fixed_edge_rotation_angle=1"}, program),
      refused("rink.camera.fixed_edge_rotation_angle"),
      "a key of neither table");
}

// The window's constant, at the one value its source writes.
void TheConstant() {
  const auto constant = [](const std::vector<std::string>& options) {
    return Asked(options, [](const amd::ProgramLaunch& launch) { return amd::WindowConstantIsAnother(launch); });
  };
  const auto another = [](const std::string& value) {
    return "a constant of the desktop's lines at another value: the launch's options or overlay name "
           "pipeline.hmaudio.enable at " +
        value + ", and a line names it at 1 alone";
  };
  Row(constant({}), "nothing", "a line that does not name the sound's switch");
  Row(constant({"pipeline.hmaudio.enable=1"}), "nothing", "the sound's switch as the window writes it");
  Row(constant({"pipeline.hmaudio.enable=0"}), another("0"), "the sound switched off");
  Row(constant({"pipeline.hmaudio.enable=true"}), another("true"), "the switch in another spelling");
  Row(NotOpened({"pipeline.hmaudio.enable=0"}), another("0"), "and through the table's one question");
}

// The outputs' label, which the window names on every line: one value the label's own normalizer takes,
// whichever layer holds it, and on either line.
void TheLabel(const fs::path& settings) {
  const std::string label = "output.label=";
  for (const char* text : {"", "a", "first period", "first-period_2", "A1"})
    for (const bool program : {true, false})
      Row(NotOpened({label + text}, program), "nothing", std::string("the label '") + text + "'");
  Row(NotOpened({label + "p/1"}),
      std::string(kUnread) + "Output label accepts only ASCII letters, numbers, spaces, hyphens and underscores",
      "a label with a character no label has");
  Row(NotOpened({label + std::string(65, 'a')}),
      std::string(kUnread) + "Output label must fit 64 filename characters",
      "a label of sixty-five characters");
  Row(NotOpened({label + std::string(64, 'a')}), "nothing", "a label of sixty-four");
  Row(NotOpened({label + "--"}),
      std::string(kUnread) + "Output label must contain a letter or number",
      "a label of separators alone");
  Row(NotOpened({"output.label.below=1"}),
      std::string(kUnread) + "output.label is a map where the application reads one value",
      "a label that an option makes a map");
  Row(NotOpened({"output.label=~"}),
      std::string(kUnread) + "Output label accepts only ASCII letters, numbers, spaces, hyphens and underscores",
      "a tilde by an option is the text of a tilde, which no label has");
  // The game's own settings: read there too, because the configurator gives the publication the resolved one.
  std::ofstream(settings) << "output: {label: \"no/label\"}\n";
  Row(NotOpened({}),
      std::string(kUnread) + "Output label accepts only ASCII letters, numbers, spaces, hyphens and underscores",
      "a label of the game's own settings that does not read");
  Row(NotOpened({label + "evening"}), "nothing", "and the line's own label over it");
  std::ofstream(settings) << "output: {label: ~}\n";
  Row(NotOpened({}), "nothing", "a label the game's own settings make null, which the application reads as a text");
  std::error_code ignored;
  fs::remove(settings, ignored);
}

// The pace and the tone, read of the document the configurator resolves, whichever layer holds the value.
void ThePaceAndTheTone(const fs::path& settings) {
  Row(NotOpened({}), "nothing", "a launch at the baseline's values");
  for (const char* pace : {"true", "false"})
    Row(NotOpened({std::string("playback.realtime=") + pace}), "nothing", std::string("the pace at ") + pace);
  for (const char* pace : {"1", "maybe"})
    Row(NotOpened({std::string("playback.realtime=") + pace}),
        std::string(kUnread) + "playback.realtime is no boolean",
        std::string("the pace at ") + pace + ", which the application's reader does not take");

  const std::string lift = "video_out.tone.shadow_lift_percent", black = "video_out.tone.lift_shadow_black_point",
                    exposure = "video_out.tone.exposure";
  for (const std::string& option :
       {lift + "=0",
        lift + "=100",
        lift + "=12.5",
        exposure + "=0",
        exposure + "=1.3",
        black + "=true",
        black + "=TRUE",
        black + "=false",
        black + "=1",
        black + "=0"})
    Row(NotOpened({option}), "nothing", "the tone at " + option);
  Row(NotOpened({lift + "=101"}), kUnread + lift + " must be from 0 through 100", "a shadow lift past its bound");
  Row(NotOpened({lift + "=-1"}), kUnread + lift + " must be from 0 through 100", "a shadow lift below nought");
  Row(NotOpened({exposure + "=1.31"}),
      kUnread + exposure + " must be from 0 through 1.3",
      "an exposure past its bound");
  Row(NotOpened({black + "=yes"}), kUnread + black + " must be true, false, 1, or 0", "a black point spelled yes");
  Expect(
      Begins(NotOpened({exposure + "=bright"}), std::string(kUnread) + "Invalid " + exposure + ": "),
      "an exposure that is no number: " + NotOpened({exposure + "=bright"}));
  Row(NotOpened({exposure + "=1.31"}, false),
      kUnread + exposure + " must be from 0 through 1.3",
      "and on the panorama's line");
  Row(Asked({exposure + "=1.31"}, [](const amd::ProgramLaunch& launch) { return amd::ToneDoesNotRead(launch); }),
      exposure + " must be from 0 through 1.3",
      "the tone's own question says the configurator's words");

  // A value the game's own settings hold, on a line that names none: the configurator reads it once the game
  // is written.
  std::ofstream(settings) << "video_out: {tone: {exposure: 2}}\n";
  Row(NotOpened({}), kUnread + exposure + " must be from 0 through 1.3", "an exposure in the game's settings");
  Row(NotOpened({exposure + "=0.5"}), "nothing", "which the line's own value stands above");
  std::ofstream(settings) << "playback: {realtime: sometimes}\n";
  Row(NotOpened({}), std::string(kUnread) + "playback.realtime is no boolean", "a pace in the game's settings");
  std::error_code ignored;
  fs::remove(settings, ignored);
}

// The statements of the configurator that the tone's reader writes a second time: each stands once.
void TheTonesStatements(const char* configurator) {
  std::ifstream input(configurator, std::ios::binary);
  const std::string source((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  Expect(!source.empty(), std::string("the configurator's source is read: ") + configurator);
  const auto once = [&](const char* statement) {
    size_t count = 0;
    for (size_t at = source.find(statement); at != std::string::npos; at = source.find(statement, at + 1))
      ++count;
    Expect(count == 1, std::string("the configurator states once: ") + statement + " (" + std::to_string(count) + ")");
  };
  for (const char* statement : amd::kToneStatements)
    once(statement);
}

// The camera's and the tracking's nine, by the shared mapping, where the launch names one on Program's line.
void TheCamera(const fs::path& settings) {
  const std::string zoom = "rink.camera.zoom_in_aggressiveness", count = "rink.tracking.cam_ignore_largest_count",
                    referees = "rink.tracking.cam_ignore_referees";
  Row(NotOpened(
          {referees + "=true",
           "rink.tracking.cam_ignore_goalies=false",
           "rink.tracking.cam_ignore_largest=true",
           count + "=2",
           "rink.tracking.cam_ignore_oversized=false",
           "rink.tracking.cam_oversized_percent=150",
           "rink.camera.follower_box_scale_width=1.25",
           "rink.camera.follower_box_scale_height=1.25",
           zoom + "=50"}),
      "nothing",
      "the camera's nine at values the mapping takes");
  Row(NotOpened({zoom + "=101"}), kUnread + zoom + " must be from 0 through 100", "a zoom past its bound");
  Row(NotOpened({count + "=-1"}),
      std::string(kUnread) + "Player size count and percentage must be nonnegative",
      "a count below nought");
  Expect(
      Begins(NotOpened({referees + "=maybe"}), std::string(kUnread) + "Invalid " + referees + ": "),
      "a switch that is no boolean: " + NotOpened({referees + "=maybe"}));
  Row(NotOpened({zoom + "=101"}, false), "nothing", "the panorama's line has no camera to ask");
  // Not named by the line: the configurator's mapping reads it before it writes anything of a calibration.
  std::ofstream(settings) << "rink: {camera: {zoom_in_aggressiveness: 101}}\n";
  Row(NotOpened({}), "nothing", "a zoom in the game's settings, on a line that names none of the nine");
  std::error_code ignored;
  fs::remove(settings, ignored);
}

// The detector's tiling, where the launch names it.
void TheTiling() {
  const std::string tiling = "pipeline.primary-gie.tiled-inference.enable";
  for (const char* value : {"0", "1"})
    Row(NotOpened({tiling + "=" + value}), "nothing", std::string("the tiling at ") + value);
  Row(NotOpened({tiling + "=2"}), std::string(kUnread) + "tiled-inference.enable must be 0 or 1", "the tiling at 2");
  Expect(
      Begins(NotOpened({tiling + "=maybe"}), std::string(kUnread) + "Invalid tiled-inference configuration: "),
      "a tiling that is no number: " + NotOpened({tiling + "=maybe"}));
}

// The session's memory profile, where the launch names it: one of the three words, in the spellings the
// configurator takes.
void TheProfile() {
  const std::string profile = "runtime.gpu_memory_profile";
  const auto asked = [](const std::vector<std::string>& options) {
    return Asked(options, [](const amd::ProgramLaunch& launch) { return amd::MemoryProfileNotOpened(launch); });
  };
  Row(asked({}), "nothing", "a line that names no profile");
  for (const char* word :
       {"auto", "AUTO", "standard", "Standard", "normal", "full", "low", "Low", "low-memory", "low_memory"})
    Row(asked({profile + "=" + word}), "nothing", std::string("the profile ") + word);
  const std::string tiny = kUnread + profile + " must be auto, low, or standard (got 'tiny')";
  Row(asked({profile + "=tiny"}), tiny, "a profile that is none");
  Row(NotOpened({profile + "=tiny"}), tiny, "and through the table's one question");
  Row(NotOpened({profile + "=low"}), "nothing", "the low profile through the table's one question");
}

// A camera framed by the rink map is no question of this table: the start-up asks it of every Program launch
// that makes its alignment (RinkFramingLaunch.h), and a launch that makes its mask again plays it.
void TheFraming() {
  const std::string properties = "pipeline.ds-playtracker.private-properties.";
  Row(NotOpened({properties + "rink-camera-enable=0", properties + "rink-camera-anticipate=1"}),
      "nothing",
      "framing off");
  Row(NotOpened({properties + "rink-camera-enable=1"}), "nothing", "framing on, with the baseline's adjustment");
  Row(NotOpened({properties + "rink-camera-enable=1", properties + "rink-camera-frame-goals=1"}),
      "nothing",
      "framing on, with another adjustment");
  Row(NotOpened({properties + "rink-camera-enable=1"}, false), "nothing", "the panorama's line frames no camera");
}

// How the cameras are synchronized.
void TheMethod(const fs::path& settings) {
  const std::string method = "stitching.sync_method";
  const auto asked = [](const std::vector<std::string>& options, bool forced = false) {
    return Asked(
        options, [&](const amd::ProgramLaunch& launch) { return amd::SynchronizationNotOpened(launch, forced); });
  };
  const std::string radio = std::string(kUnread) + "stitching.sync_method must be audio, imu, or auto; got: radio";
  // A game that saves no offsets: the launch synchronizes, by whichever of the three methods.
  Row(asked({}), "nothing", "the baseline's method on a game without offsets");
  for (const char* name : {"audio", "imu", "auto"})
    Row(asked({method + "=" + name}), "nothing", std::string(name) + " by the line, on a launch that synchronizes");
  Row(asked({method + "=radio"}), radio, "a method that is none");
  // A game that keeps its offsets: the method is read, and a named one is the launch's without it.
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}}}\n";
  Row(asked({}), "nothing", "a game that keeps its offsets");
  Row(asked({method + "=audio"}), "nothing", "the method the launch resolves without the line's word");
  Row(asked({method + "=imu"}),
      "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
      "overlay name stitching.sync_method as imu and game resolves audio without it: the application takes a game's "
      "generated camera roles for expired where the method is not the one they were made with",
      "another method by the line, on a launch that keeps the offsets");
  Row(asked({method + "=imu"}, true), "nothing", "and on a forced line, which synchronizes by it");
  Row(asked({method + "=auto"}, true), "nothing", "the automatic method on a forced line");
  Row(asked({method + "=radio"}), radio, "a method that is none is refused there too");
  std::ofstream(settings)
      << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}}}\nstitching: {sync_method: imu}\n";
  Row(asked({}), "nothing", "a game whose own method is imu, with its offsets kept");
  Row(asked({method + "=imu"}), "nothing", "which the line names as it is");
  Row(asked({method + "=audio"}),
      "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
      "overlay name stitching.sync_method as audio and game resolves imu without it: the application takes a game's "
      "generated camera roles for expired where the method is not the one they were made with",
      "and the sound by the line is then another method than the game's");
  Row(asked({}, true), "nothing", "a forced line of that game synchronizes by its method");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25}}}\nstitching: {sync_method: imu}\n";
  Row(asked({}), "nothing", "one camera's offset alone is none: the launch synchronizes, by the game's method");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25}}}\nstitching: {sync_method: auto}\n";
  Row(asked({}), "nothing", "and by the automatic method where the game's own is that");
  std::error_code ignored;
  fs::remove(settings, ignored);
}

// The stitch's precision.
void ThePrecision(const fs::path& settings) {
  const std::string mode = "pipeline.hmstitcher.properties.high-bit-depth";
  const auto asked = [](const std::vector<std::string>& options) {
    return Asked(options, [](const amd::ProgramLaunch& launch) { return amd::PrecisionNotOpened(launch); });
  };
  const auto off = [](const std::string& path) {
    return "calibrating at eight bits: " + path +
        " switches the stitch's ten bits off, and the application makes a calibration's stills and the frame its "
        "rink mask keeps at the stitch's precision; the AMD launcher calibrates at ten bits whatever the key says";
  };
  Row(asked({}), "nothing", "the baseline's mode on a game whose cameras are not found");
  for (const char* word : {"1", "true", "TRUE", "auto", "Auto"})
    Row(asked({mode + "=" + word}), "nothing", std::string("the mode ") + word);
  for (const char* word : {"0", "false", "False"})
    Row(asked({mode + "=" + word}), off(mode), std::string("the mode ") + word);
  Row(asked({mode + "=maybe"}), kUnread + mode + " must be auto, true, false, 1, or 0", "a mode that is none");
  // The desktop's control in the game's settings stands above the baseline's key, and below the line's.
  const std::string control = "hstream_ui.camera_controls.Use_10_Bit_Grading";
  std::ofstream(settings) << "hstream_ui: {camera_controls: {Use_10_Bit_Grading: false}}\n";
  Row(asked({}), off(control), "the desktop's control off in the game's settings");
  Row(asked({mode + "=1"}), "nothing", "which the line's own mode stands above");
  std::ofstream(settings) << "hstream_ui: {camera_controls: {Use_10_Bit_Grading: [1]}}\n";
  Row(asked({}), kUnread + control + " must be auto or a boolean", "a control that is a list");
  // The automatic mode, of chapters whose headers do not read: the configurator's to settle.
  std::ofstream(settings) << "game: {videos: {left: [left.mp4], right: [right.mp4]}}\n";
  Row(asked({}), "nothing", "the automatic mode over chapters whose headers say nothing");
  std::error_code ignored;
  fs::remove(settings, ignored);
  Row(NotOpened({mode + "=0"}), off(mode), "through the table's one question");
}

// The renderer of the maps.
void TheRenderer() {
  const std::string renderer = "stitching.canvas_renderer";
  const auto asked = [](const std::vector<std::string>& options) {
    return Asked(options, [](const amd::ProgramLaunch& launch) { return amd::RendererNotOpened(launch); });
  };
  Row(asked({}), "nothing", "the baseline's renderer");
  for (const char* word : {"native", "Native", "hugin", "HUGIN"})
    Row(asked({renderer + "=" + word}), "nothing", std::string("the renderer ") + word);
  Row(asked({renderer + "=cairo"}),
      std::string(kUnread) + "stitching.canvas_renderer must be \"native\" or \"hugin\", not \"cairo\"",
      "a renderer that is none");
}

// The play tracker's database and which sweater is Home's, as the window writes them on Program's line.
void TheDatabaseAndTheSide() {
  const std::string properties = "pipeline.ds-playtracker.private-properties.";
  Row(NotOpened({properties + "telemetry-db-dir=/somewhere/output/game", properties + "telemetry-game-id=game"}),
      "nothing",
      "the database's directory and the game's name in it");
  const std::string side = "game.home_is_dark", second = "pipeline.player-analytics.home-is-dark";
  for (const char* word : {"true", "false", "1", "0", "null", "~"})
    Row(NotOpened({side + "=" + word, second + "=" + word}), "nothing", std::string("Home's sweater at ") + word);
  Expect(
      Begins(NotOpened({side + "=dark"}), std::string(kUnread) + "Invalid game.home_is_dark: "),
      "a side that is no boolean: " + NotOpened({side + "=dark"}));
  Expect(
      Begins(NotOpened({second + "=dark"}), std::string(kUnread) + "Invalid game.home_is_dark: "),
      "the same under the analytics' key, in the configurator's words: " + NotOpened({second + "=dark"}));
}

// The other backend's compiled detector, and a drawing's switch.
void TheRest() {
  const std::string engine = "pipeline.primary-gie.model-engine-file";
  Row(NotOpened({engine + "=/somewhere/model.engine"}),
      "nothing",
      "the other backend's compiled detector, by its path");
  for (const char* drawing :
       {"plot.plot_pose",
        "pipeline.player-analytics.draw-pose",
        "pipeline.player-analytics.pose.continuous-drawing",
        "plot.plot_individual_player_tracking",
        "pipeline.hmplaycropper.plot-player-tracking"}) {
    for (const char* word : {"true", "false"})
      Row(NotOpened({std::string(drawing) + "=" + word}), "nothing", std::string(drawing) + " at " + word);
    Row(NotOpened({std::string(drawing) + "=perhaps"}),
        std::string(kUnread) + drawing + " is no boolean",
        std::string(drawing) + " at a word that is no boolean");
  }
}

// Where it is asked: by the closed table's questions of a launch the start-up sees calibrate, behind the
// table's own values and before anything of the launch's pipelines.
void WhereItIsAsked() {
  const auto configs = hm::baseline_config::resolve_root();
  Expect(configs.ok(), "the configuration's directory is found");
  if (!configs.ok())
    return;
  amd::CalibratingLine program;
  program.sinks = {"FAKE"};
  const auto opened = [&](const std::vector<std::string>& options, bool calibrates) {
    return Asked(options, [&](const amd::ProgramLaunch& launch) {
      return amd::CalibratingLaunchNotOpened(launch, program, *configs, calibrates);
    });
  };
  const std::string exposure = "video_out.tone.exposure";
  const std::string constant = "a constant of the desktop's lines at another value: ";
  const auto mine = [&](const std::string& said) { return Begins(said, kUnread) || Begins(said, constant); };
  const std::string good = opened({exposure + "=0.5", "playback.realtime=false", "pipeline.hmaudio.enable=1"}, true);
  Expect(!mine(good), "a launch that calibrates and names the window's settings is refused for none of them: " + good);
  Row(opened({exposure + "=1.31"}, true),
      kUnread + exposure + " must be from 0 through 1.3",
      "a tone that does not read, on a launch that calibrates");
  Row(opened({"pipeline.hmaudio.enable=0"}, true),
      constant + "the launch's options or overlay name pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
      "the sound switched off, on a launch that calibrates");
  const std::string playing = opened({exposure + "=1.31"}, false);
  Expect(!mine(playing), "a line that plays is not asked, its game is not written: " + playing);
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 7) {
    std::cout << "expected the baseline, the application's file, the camera's, two inference files and the "
                 "configurator's source"
              << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-window-calibration-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const fs::path configs = root / "configs", games = root / "games", home = root / "home";
  const fs::path state = games / "game" / "_hockeymon", settings = state / "config.yaml";
  for (const fs::path& directory : {configs, state, home, root / "tmp", root / "miopen"})
    fs::create_directories(directory);
  for (int index = 1; index < 6; ++index)
    fs::copy_file(argv[index], configs / fs::path(argv[index]).filename());
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_CONFIG_HOME", (home / "config").c_str(), 1);
  setenv("XDG_STATE_HOME", (home / "state").c_str(), 1);
  setenv("XDG_CACHE_HOME", (home / "cache").c_str(), 1);
  setenv("TMPDIR", (root / "tmp").c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "miopen").c_str(), 1);
  // A managed reader makes no first-run preferences in the home.
  setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
  gst_init(nullptr, nullptr);

  TheTable();
  TheConstant();
  TheLabel(settings);
  ThePaceAndTheTone(settings);
  TheTonesStatements(argv[6]);
  TheCamera(settings);
  TheTiling();
  TheProfile();
  TheFraming();
  TheMethod(settings);
  ThePrecision(settings);
  TheRenderer();
  TheDatabaseAndTheSide();
  TheRest();
  WhereItIsAsked();

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
