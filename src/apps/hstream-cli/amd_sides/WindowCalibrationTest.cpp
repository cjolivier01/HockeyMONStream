// What the start-up reads of the desktop's main window's settings on a launch it sees calibrate
// (WindowCalibration.h): the second table of such a launch, beside the closed one; its constant at the one
// value the window writes; each playing setting as the application reads it; the statements of the
// configurator that the tone's reader and the scoreboard's write a second time; and where the closed table's
// questions ask it, of a launch that calibrates and of one that only turns the saved output.
//
// The game is this test's own and holds nothing but the chapters the test makes for the precision's question,
// with ffmpeg: no GPU is asked, no launch is made, and nothing asked here writes below the test's root.
// docs/gpu-backend-one-application-plan.md, unit 30i.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/media/TestMp4.h"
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

// The directory of the structural file, as the start-up names it: the configuration's.
fs::path Structural() {
  const auto configs = hm::baseline_config::resolve_root();
  return configs.ok() ? *configs : fs::path();
}

std::string NotOpened(
    const std::vector<std::string>& options,
    bool program = true,
    bool forced = false,
    bool stitched_archive = false) {
  return Asked(options, [&](const amd::ProgramLaunch& launch) {
    return amd::WindowCalibrationNotOpened(launch, program, forced, stitched_archive, Structural());
  });
}

// A chapter of a camera with a video track of eight or of ten bits, made with ffmpeg: H.264, whose header
// states its depth, or another codec, whose header states none.
void Chapter(const fs::path& file, bool ten_bits, const char* codec = "libx264") {
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=c=gray:s=64x64:r=25:d=0.2",
       "-c:v",
       codec,
       "-pix_fmt",
       ten_bits ? "yuv420p10le" : "yuv420p",
       "-y",
       file.string()});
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
    // One key is a line of both tables: the sound's switch, which the closed table holds as 0 or 1 of the
    // line's own word, the one rule asked of an exported job's line (unit 31j).
    Expect(
        amd::CalibrationMayName(key) == (key == "pipeline.hmaudio.enable"),
        "the closed table holds the sound's switch and no other key of this table: " + key);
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
  // The refusal names the tables the line has: both on a line of the window's, the closed one alone on a
  // line that only retains a frame plan's frames.
  const auto refused = [](const std::string& key, bool two_tables = true) {
    return "calibrating: the launch's options or overlay name " + key + ", and a launch that calibrates game " +
        (two_tables ? "names only the settings its two tables open (kOpenCalibrationSettings, "
                      "kWindowCalibrationSettings)"
                    : "names only the settings its table opens (kOpenCalibrationSettings)");
  };
  Row(outside(named, program), "nothing", "Program's line that names every key of the window's table");
  Row(outside(of_both, panorama), "nothing", "the panorama's line that names every key of both lines");
  Row(outside({"rink.camera.zoom_in_aggressiveness=50"}, panorama),
      refused("rink.camera.zoom_in_aggressiveness"),
      "the panorama's line that names a setting of Program's stages");
  Row(outside({"video_out.tone.exposure=0.5"}, retains),
      refused("video_out.tone.exposure", /*two_tables=*/false),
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
  // A null is none to the application's reader of the pace; on the panorama's line nothing else reads it
  // before the claim.
  std::ofstream(settings) << "playback: {realtime: ~}\n";
  for (const bool program : {true, false})
    Row(NotOpened({}, program),
        std::string(kUnread) + "playback.realtime is no boolean",
        "a pace the game's settings make null");

  // The tone's other three places. The desktop's control is the canonical key by the time a launch is
  // resolved: the controls' normalization writes it there, the exposure from its hundredths (so the reader's
  // own place for the control, with its hundredths, is reached by no resolved launch). The stitcher's own
  // property and the cropper's change places with the stitch's precision, so that a value either order
  // takes is read.
  fs::remove(settings);
  const std::string control = "hstream_ui.camera_controls.", stitchers = "pipeline.hmstitcher.properties.",
                    croppers = "pipeline.hmplaycropper.properties.";
  Row(NotOpened({control + "Exposure_x100=130"}), "nothing", "the desktop's exposure at 130 hundredths");
  Row(NotOpened({control + "Exposure_x100=131"}),
      kUnread + exposure + " must be from 0 through 1.3",
      "the desktop's exposure at 131 hundredths, under the canonical key's name");
  Row(NotOpened({control + "Bring_Up_Shadows=101"}),
      kUnread + lift + " must be from 0 through 100",
      "the desktop's shadow lift, which is no hundredths, under the canonical key's name");
  Row(NotOpened({control + "Bring_Up_Shadows=100"}), "nothing", "the desktop's shadow lift at its bound");
  for (const char* word : {"true", "false", "yes"})
    Row(NotOpened({control + "Lift_Shadow_Black_Point=" + word}),
        "nothing",
        std::string("the desktop's black point at ") + word + ", a YAML boolean");
  Row(NotOpened({stitchers + "exposure=1.31"}),
      kUnread + stitchers + "exposure must be from 0 through 1.3",
      "the stitcher's own exposure past its bound");
  Row(NotOpened({croppers + "exposure=1.31"}),
      kUnread + croppers + "exposure must be from 0 through 1.3",
      "the cropper's own exposure past its bound");
  Row(NotOpened({stitchers + "exposure=0.5", croppers + "exposure=1.31"}),
      kUnread + croppers + "exposure must be from 0 through 1.3",
      "the cropper's own past its bound beside the stitcher's in bounds: the order of eight bits takes it");
  Row(NotOpened({stitchers + "exposure=1.31", croppers + "exposure=0.5"}),
      kUnread + stitchers + "exposure must be from 0 through 1.3",
      "the stitcher's own past its bound beside the cropper's in bounds: the order of ten bits takes it");
  Row(NotOpened({stitchers + "exposure=0.5", croppers + "exposure=0.4", control + "Exposure_x100=90"}),
      "nothing",
      "all three places in bounds");
  Row(NotOpened({exposure + "=0.5", control + "Exposure_x100=999", croppers + "exposure=9"}),
      "nothing",
      "the canonical key stands above the other three places of one layer");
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
  // Two tiles are one batch of two: a batch size a layer names at another value is the configurator's next
  // refusal.
  const std::string batch = "pipeline.primary-gie.batch-size";
  Row(NotOpened({tiling + "=1", batch + "=2"}), "nothing", "the tiling on with a batch of two named");
  Row(NotOpened({tiling + "=1", batch + "=1"}),
      std::string(kUnread) + "Two-tile inference requires primary-gie.batch-size=2",
      "the tiling on with a batch of one named");
  Row(NotOpened({tiling + "=0", batch + "=1"}), "nothing", "the tiling off with a batch of one named");
}

// The session's memory profile, where the launch names it: one of the three words, in the spellings the
// configurator takes.
void TheProfile(const fs::path& settings) {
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
  // The launch's own word alone is asked: the configurator takes the profile from the account's settings or
  // from the launch, and a game's own settings are not its to give.
  std::ofstream(settings) << "runtime: {gpu_memory_profile: tiny}\n";
  Row(asked({}), "nothing", "a profile the game's own settings name is no launch's word");
  Row(asked({profile + "=tiny"}), tiny, "and the launch's own word over it is asked");
  std::error_code ignored;
  fs::remove(settings, ignored);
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
  // Whether the launch synchronizes, asked with another method on the line than the layers under it give
  // (the baseline's is the sound): opened where the launch synchronizes its cameras, refused in the kept
  // offsets' sentence where it keeps them.
  const std::string kept =
      "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
      "overlay name stitching.sync_method as imu and game resolves audio without it: the application takes a game's "
      "generated camera roles for expired where the method is not the one they were made with";
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25}}}\n";
  Row(asked({method + "=imu"}), "nothing", "one camera's offset alone: the launch synchronizes, by the line's method");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {right: 0}}}\n";
  Row(asked({method + "=imu"}), "nothing", "the other camera's offset alone: the launch synchronizes");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}}}\n";
  Row(asked({method + "=imu"}), kept, "both offsets: the launch keeps them, and another method is refused");
  // The cameras' starts are not the ones the saved offsets were made for: the launch synchronizes.
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}, input_start_times: "
                             "{left.mp4: 1.5}}}\nstitching: {input_start_times: {left.mp4: 2.5}}\n";
  Row(asked({method + "=imu"}),
      "nothing",
      "other starts than the saved offsets were made for: the launch synchronizes");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}, input_start_times: "
                             "{left.mp4: 1.5}}}\nstitching: {input_start_times: {left.mp4: 1.5}}\n";
  Row(asked({method + "=imu"}), kept, "the starts the saved offsets were made for: the launch keeps them");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}}}\nstitching: "
                             "{input_start_times: {left.mp4: 2.5}}\n";
  Row(asked({method + "=imu"}), "nothing", "a start where the offsets were made for none: the launch synchronizes");
  std::ofstream(settings) << "game: {stitching: {frame_offsets: {left: 1.25, right: 0}}}\nstitching: "
                             "{input_start_times: {left.mp4: 0}}\n";
  Row(asked({method + "=imu"}), kept, "a start of nought is no start: the launch keeps the offsets");
  Expect(
      Begins(
          asked({"stitching.input_start_times=5"}),
          std::string(kUnread) + "Camera start times must be a map of at most two source recordings"),
      "starts that are no map do not read: " + asked({"stitching.input_start_times=5"}));
  // A method a layer sets to null is none: the launch is refused as the library's reader would end it.
  std::ofstream(settings) << "stitching: {sync_method: ~}\n";
  Row(asked({}), std::string(kUnread) + "stitching.sync_method is not set", "a method the game's settings make null");
  Row(asked({}, true), std::string(kUnread) + "stitching.sync_method is not set", "and on a forced line");
  Row(asked({method + "=audio"}), "nothing", "which the line's own method stands above");
  // The offsets under the older key, which the configurator copies where the game's own key holds no map:
  // such a game keeps its offsets, and another method by the line is refused as over the game's own key.
  std::ofstream(settings) << "stitching: {frame_offsets: {left: 1.25, right: 0}}\n";
  Row(asked({method + "=audio"}), "nothing", "offsets under the older key, and the method the launch resolves");
  Row(asked({method + "=imu"}),
      "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
      "overlay name stitching.sync_method as imu and game resolves audio without it: the application takes a game's "
      "generated camera roles for expired where the method is not the one they were made with",
      "another method by the line over offsets under the older key");
  // The game's own key is a map with one camera's offset: the older key is not looked at, and the launch
  // synchronizes.
  std::ofstream(settings)
      << "game: {stitching: {frame_offsets: {left: 1.25}}}\nstitching: {frame_offsets: {left: 1.25, right: 0}}\n";
  Row(asked({method + "=imu"}), "nothing", "one offset under the game's own key, both under the older one");
  std::error_code ignored;
  fs::remove(settings, ignored);
}

// The stitch's precision. A calibration is made at the precision the mode gives, eight bits as ten, and the
// question of every line has been asked before this one (StitchPrecision.h). Left to this table's question:
// the stitched archive on a launch that calibrates a game that saves no cameras yet, under the automatic
// mode, whose chapters are found in the game's directory and read by their headers.
void ThePrecision(const fs::path& settings, const fs::path& game) {
  const std::string mode = "pipeline.hmstitcher.properties.high-bit-depth";
  const auto asked = [](const std::vector<std::string>& options, bool stitched_archive) {
    return Asked(
        options, [&](const amd::ProgramLaunch& launch) { return amd::PrecisionNotOpened(launch, stitched_archive); });
  };
  const auto eight = [&](const std::string& chapter) {
    return "a stitched archive from a panorama that is not the stitcher's ten-bit one (" + mode +
        "=auto stitches at the cameras' eight bits: " + chapter +
        " has 8 bits a sample, and game saves no cameras yet)";
  };
  // A game whose cameras are not found: nothing is known, with the archive or without.
  for (const bool archive : {true, false})
    Row(asked({}, archive), "nothing", "the baseline's mode on a game whose cameras are not found");
  // Each mode without the stitched archive: a calibration at eight bits plays.
  for (const char* word : {"1", "true", "TRUE", "auto", "Auto", "0", "false", "False"})
    Row(asked({mode + "=" + word}, false), "nothing", std::string("the mode ") + word);
  // Two cameras of eight bits in the game's directory, which its settings do not save.
  const fs::path left = game / "GX010107.MP4", right = game / "GX010106.MP4";
  Chapter(left, false);
  Chapter(right, false);
  Row(asked({}, false), "nothing", "eight-bit cameras without the stitched archive: the calibration is made at eight");
  const std::string refused = asked({}, true);
  Expect(
      refused == eight(left.filename().string()) || refused == eight(right.filename().string()),
      "eight-bit cameras with the stitched archive, by a chapter's name: " + refused);
  Row(NotOpened({}, true, false, true), refused, "and through the table's one question");
  Row(NotOpened({}, true, false, false), "nothing", "which says nothing of a line without the archive");
  // Without the stitched archive no chapter is opened for the question, and none is looked for: with the
  // game's chapters replaced by pipes nobody writes, at which a reader of a header would wait, the question
  // answers.
  {
    std::error_code gone;
    fs::remove(left, gone);
    fs::remove(right, gone);
    Expect(mkfifo(left.c_str(), 0600) == 0 && mkfifo(right.c_str(), 0600) == 0, "the chapters are made pipes");
    for (const bool through_the_table : {false, true}) {
      auto answer = std::async(
          std::launch::async, [&] { return through_the_table ? NotOpened({}, true, false, false) : asked({}, false); });
      const bool at_once = answer.wait_for(std::chrono::seconds(30)) == std::future_status::ready;
      if (!at_once)
        // A reader waits at a pipe: it is let go, so that the test ends.
        for (const fs::path& pipe : {left, right}) {
          const int writer = open(pipe.c_str(), O_WRONLY | O_NONBLOCK);
          if (writer >= 0)
            close(writer);
        }
      Expect(
          at_once && answer.get() == "nothing",
          std::string("a launch without the stitched archive opens no chapter") +
              (through_the_table ? ", through the table's one question" : ""));
    }
    fs::remove(left, gone);
    fs::remove(right, gone);
    Chapter(left, false);
    Chapter(right, false);
  }
  // A forced mode is the question's of every line: ten bits over those cameras is opened, and eight bits
  // with the archive is refused there, not here.
  for (const char* word : {"1", "true", "0", "false"})
    Row(asked({mode + "=" + word}, true), "nothing", std::string("the forced mode ") + word + " with the archive");
  // One camera of ten bits beside one of eight: refused by the eight-bit chapter's name.
  Chapter(left, true);
  Row(asked({}, true), eight(right.filename().string()), "one camera of eight bits beside one of ten");
  // Both of ten bits: opened.
  Chapter(right, true);
  Row(asked({}, true), "nothing", "ten-bit cameras with the stitched archive");
  // A chapter whose header states no depth is the configurator's to settle, once the game is claimed.
  Chapter(right, false, "mpeg4");
  Row(asked({}, true), "nothing", "a chapter whose header states no depth");
  // Cameras the game saves were read by the question of every line: nothing is read for them here.
  Chapter(left, false);
  Chapter(right, false);
  std::ofstream(settings)
      << "game: {videos: {left: [GX010107.MP4], right: [GX010106.MP4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n";
  Row(asked({}, true), "nothing", "eight-bit cameras the game saves are the other question's");
  std::error_code ignored;
  fs::remove(settings, ignored);
  fs::remove(left, ignored);
  fs::remove(right, ignored);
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
void TheDatabaseAndTheSide(const fs::path& settings) {
  const std::string properties = "pipeline.ds-playtracker.private-properties.";
  const std::string directory = properties + "telemetry-db-dir", name = properties + "telemetry-game-id";
  Row(NotOpened({directory + "=/somewhere/output/game", name + "=game"}),
      "nothing",
      "the database's directory and the game's name in it");
  // The directory is the recording's question's, which the start-up asks first, and not this table's. The
  // name is read as the parser makes a private property's text: a map's or a list's is what YAML writes of
  // it, which the parser takes where it holds neither character.
  Row(NotOpened({directory + ".below=1"}), "nothing", "a directory that an option makes a map is not asked here");
  Row(NotOpened({name + ".below=1"}), "nothing", "a game's name that an option makes a map of plain words");
  // On Program's line the launcher's resolver reads the name as one text and refuses a map, which is the
  // recording's question's to say, before this one; the panorama's line asks no resolver, and the parser's
  // text of the map holds the semicolon.
  Row(NotOpened({name + ".below=a;b"}),
      "nothing",
      "a game's name that an option makes a map with a semicolon in it, on Program's line");
  Row(NotOpened({name + ".below=a;b"}, false),
      kUnread + name +
          ": Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch records "
          "nothing, so the play tracker's parser reads the name as it stands)",
      "the same map on the panorama's line");
  // The game's name where the launch records nothing: the parser of the play tracker's private properties
  // reads it as it stands, on every pipeline, and refuses `=` and `;` in a value.
  const std::string parsers = kUnread + name +
      ": Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch records "
      "nothing, so the play tracker's parser reads the name as it stands)";
  Row(NotOpened({name + "=evening game"}), "nothing", "a plain name on a launch that records nothing");
  Row(NotOpened({name + "=g;h"}), parsers, "a name with a semicolon on a launch that names no directory");
  Row(NotOpened({name + "=g;h"}, false), parsers, "and on the panorama's line, whose pipelines the parser reads too");
  // Where a recording is made the launcher's resolver has held the name before this question is asked, in
  // its own words (the recording's question of every Program line): nothing is said here.
  Row(NotOpened({directory + "=/somewhere/output/game", name + "=g;h"}),
      "nothing",
      "a name with a semicolon where a recording is made is the recording's question's");
  // A desktop's launch whose own layer switches the recording off records nothing, whatever directory is
  // named: the name reaches the parser.
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "0", 1);
  Row(NotOpened({"hstream_ui.job.capture_telemetry=false", directory + "=/somewhere/output/game", name + "=g;h"}),
      parsers,
      "a desktop's launch with its recording switched off and a name with a semicolon");
  Row(NotOpened({"hstream_ui.job.capture_telemetry=false", directory + "=/somewhere/output/game", name + "=game"}),
      "nothing",
      "the same launch with a plain name");
  unsetenv("HSTREAM_UI_PARENT_PID");
  unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  // A managed run with its recording off records nothing, and nothing puts the game's own name in the
  // name's place: the name reaches the parser. With the recording on the run has the game's own name, which
  // the launcher's resolver and the configurator put there.
  const fs::path manifest = settings.parent_path().parent_path().parent_path() / "window-manifest.yaml";
  std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  Row(NotOpened({"hstream_ui.job.capture_telemetry=false", name + "=g;h"}),
      parsers,
      "a managed run with its recording off and a name with a semicolon");
  Row(NotOpened({"hstream_ui.job.capture_telemetry=true", name + "=g;h"}),
      "nothing",
      "a managed run that records has the game's own name in that name's place");
  unsetenv("HSTREAM_JOB_MANIFEST");
  std::error_code gone;
  fs::remove(manifest, gone);
  // Whichever layer holds the name: an equals sign, which no option's value can hold, in the game's settings.
  std::ofstream(settings) << "pipeline: {ds-playtracker: {private-properties: {telemetry-game-id: \"a=b\"}}}\n";
  for (const bool program : {true, false})
    Row(NotOpened({}, program), parsers, "a name with an equals sign in the game's own settings");
  Row(NotOpened({name + "=game"}), "nothing", "which the line's own plain name stands above");
  std::error_code ignored;
  fs::remove(settings, ignored);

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
void TheRest(const fs::path& settings, const fs::path& root) {
  const std::string engine = "pipeline.primary-gie.model-engine-file";
  Row(NotOpened({engine + "=/somewhere/model.engine"}),
      "nothing",
      "the other backend's compiled detector, by a path that is not there");
  Row(NotOpened({engine + "=model.engine"}), "nothing", "a path beside the structural file that is not there");
  // A path whose resolution fails otherwise than for a file that is not there ends the detector's parser.
  const auto unresolved = [&](const std::string& path) {
    return kUnread + engine + " is a path the detector's parser does not resolve (" + path +
        "): Could not parse model-engine-file in primary-gie";
  };
  Row(NotOpened({engine + "=/dev/null/x.engine"}),
      unresolved("/dev/null/x.engine"),
      "a path through a component that is no directory");
  const fs::path loop = root / "loop";
  std::error_code ignored;
  fs::remove(loop, ignored);
  fs::create_symlink(loop, loop);
  Row(NotOpened({engine + "=" + (loop / "x.engine").string()}),
      unresolved((loop / "x.engine").string()),
      "a path through a link that loops");
  fs::remove(loop, ignored);
  const fs::path there = root / "there.engine";
  std::ofstream(there) << "an engine\n";
  Row(NotOpened({engine + "=" + there.string()}), "nothing", "a path that is there");
  Row(NotOpened({engine + "=/dev/null/x.engine"}, false),
      "nothing",
      "the panorama's line has no detector's section on");
  Row(NotOpened({engine + ".below=1"}),
      kUnread + engine + " is a map where the application reads one value",
      "a path that an option makes a map");
  // Whichever layer holds the path: the detector's parser reads the resolved one.
  std::ofstream(settings) << "pipeline: {primary-gie: {model-engine-file: /dev/null/x.engine}}\n";
  Row(NotOpened({}), unresolved("/dev/null/x.engine"), "a path in the game's own settings that does not resolve");
  Row(NotOpened({}, false), "nothing", "which the panorama's line does not read");
  Row(NotOpened({engine + "=" + there.string()}), "nothing", "and the line's own path stands above it");
  std::ofstream(settings) << "pipeline: {primary-gie: {model-engine-file: [a, b]}}\n";
  Row(NotOpened({}),
      kUnread + engine + " is a list where the application reads one value",
      "a list in the game's own settings");
  fs::remove(settings, ignored);
  fs::remove(there, ignored);

  // The drawings' eleven switches: a YAML boolean each; the analytics' own five are read by the analytics'
  // reader where the line names them, which takes 1 and 0 too.
  struct Drawing {
    const char* key;
    bool of_the_analytics;
  };
  for (const Drawing& drawing :
       {Drawing{"plot.plot_pose", false},
        Drawing{"pipeline.player-analytics.draw-pose", true},
        Drawing{"pipeline.player-analytics.pose.continuous-drawing", true},
        Drawing{"plot.plot_jersey_numbers", false},
        Drawing{"pipeline.player-analytics.draw-jerseys", true},
        Drawing{"plot.plot_actions", false},
        Drawing{"pipeline.player-analytics.draw-actions", true},
        Drawing{"plot.plot_teams", false},
        Drawing{"pipeline.player-analytics.draw-teams", true},
        Drawing{"plot.plot_individual_player_tracking", false},
        Drawing{"pipeline.hmplaycropper.plot-player-tracking", false}}) {
    const std::string key = drawing.key;
    for (const char* word : {"true", "false"})
      Row(NotOpened({key + "=" + word}), "nothing", key + " at " + word);
    Row(NotOpened({key + "=perhaps"}), kUnread + key + " is no boolean", key + " at a word that is no boolean");
    for (const char* digit : {"1", "0"})
      Row(NotOpened({key + "=" + digit}),
          drawing.of_the_analytics ? std::string("nothing") : kUnread + key + " is no boolean",
          key + " at " + digit +
              (drawing.of_the_analytics ? ", which the analytics' reader takes" : ", which the mapping does not take"));
  }
}

// Where it is asked: by the closed table's questions of a launch the start-up sees calibrate, behind the
// table's own values and before anything of the launch's pipelines.
// The scoreboard's settings (unit 30n): Keep timeline's word, which the window writes on every Program Play
// without an archive, and each control of the board the operator can move, as the configurator's mapping
// reads them. `layouts` is the configuration's directory of bundled layouts, which holds one, `vallco`.
void TheScoreboard(const fs::path& settings, const fs::path& layouts) {
  const std::string board = "rink.scoreboard.";
  const std::string record = board + "readings.record", rate = board + "readings.per_second";
  const std::string layout = board + "readings.layout", display = board + "display";
  const std::string scale = board + "scoreboard_scale", position = board + "position";
  const std::string home = board + "teams.home.", away = board + "teams.away.";
  Row(NotOpened({record + "=false"}), "nothing", "Keep timeline's word as the window writes it without an archive");
  Row(NotOpened({record + "=true"}), "nothing", "Keep timeline's word with an archive");
  Row(NotOpened({record + "=maybe"}),
      kUnread + record + " must be a boolean",
      "Keep timeline's word that is no boolean");
  Row(NotOpened(
          {scale + "=1.25",
           board + "flip_horizontal=true",
           board + "flip_vertical=true",
           position + "=upper-right",
           display + "=both",
           layout + "=vallco",
           rate + "=5",
           home + "name=Sharks",
           home + "color=#006D75",
           home + "icon=",
           away + "name=Ducks (B)",
           away + "color=#F47A38",
           away + "icon=",
           record + "=false"}),
      "nothing",
      "every control of the board moved, at values the readers take");
  Row(NotOpened({rate + "=1000"}), "nothing", "the fastest rate");
  for (const char* unread : {"0", "1001", "2.5", "fast", "-1"})
    Row(NotOpened({rate + "=" + unread}),
        kUnread + rate + " must be a whole number from 1 to 1000",
        std::string("a rate that is none: ") + unread);
  for (const char* word : {"real", "none"})
    Row(NotOpened({display + "=" + word}), "nothing", std::string("the display: ") + word);
  Row(NotOpened({display + "=sideways"}),
      std::string(kUnread) + "Scoreboard display must be real, generated, both, or none",
      "a display that is none of the four");
  // The generated graphic needs a layout to read the board with, and its two sides.
  Row(NotOpened({display + "=generated"}),
      std::string(kUnread) + "A generated scoreboard requires rink.scoreboard.readings.layout",
      "the generated graphic with no layout");
  Row(NotOpened({display + "=generated", layout + "=vallco"}),
      "nothing",
      "the generated graphic, the baseline's sides");
  Row(NotOpened({layout + "=no-such-layout"}),
      std::string(kUnread) + "Missing scoreboard layout file " + (layouts / "no-such-layout.json").string(),
      "a bundled layout that is not there");
  Row(NotOpened({layout + "=../vallco"}),
      std::string(kUnread) + "Use a bundled scoreboard layout name or absolute JSON path",
      "a layout that is neither a name nor an absolute path");
  Row(NotOpened({layout + "=" + (layouts / "vallco.json").string()}), "nothing", "a layout by its absolute path");
  Row(NotOpened({layout + "=file://" + (layouts / "vallco.json").string()}),
      "nothing",
      "a layout as the window writes a path: a local URI");
  Row(NotOpened({layout + "=file://elsewhere" + (layouts / "vallco.json").string()}),
      std::string(kUnread) + "Expected a local absolute scoreboard layout URI",
      "a layout on another host");
  Row(NotOpened({display + "=both", layout + "=vallco", home + "name=-Sharks"}),
      kUnread + board +
          "teams.home.name must be 1 to 24 ASCII characters, starting with a letter or digit, using letters, "
          "digits or [ .&'()-], with no trailing space",
      "a side's name the graphic does not take");
  Row(NotOpened({display + "=both", layout + "=vallco", away + "color=orange"}),
      kUnread + board + "teams.away.color must be #RRGGBB",
      "a side's colour that is no colour");
  Row(NotOpened({display + "=both", layout + "=vallco", away + "icon=not base64!"}),
      kUnread + board + "teams.away.icon must be unpadded base64url PNG data",
      "a side's logo that is no such data");
  // A side is read for the generated graphic alone: the arena's board shows none.
  Row(NotOpened({home + "name=-Sharks"}), "nothing", "a side's name with the arena's board, which shows none");
  // The scale, the position and the flips, by the configurator's own statements.
  const std::string unscaled = std::string(kUnread) + "Scoreboard scale must be finite and positive";
  Row(NotOpened({scale + "=0.5"}), "nothing", "a smaller board");
  for (const char* size : {"0", "-1", "inf", "nan", "big"})
    Row(NotOpened({scale + "=" + size}), unscaled, std::string("a scale that is none: ") + size);
  Row(NotOpened({scale + ".below=1"}), unscaled, "a scale that an option makes a map");
  for (const char* place : {"upper-left", "upper-center", "upper-right"})
    Row(NotOpened({position + "=" + place}), "nothing", std::string("the position: ") + place);
  const std::string unplaced =
      std::string(kUnread) + "Scoreboard position must be upper-left, upper-center or upper-right";
  Row(NotOpened({position + "=lower-left"}), unplaced, "a position that is none of the three");
  Row(NotOpened({position + "=Upper-Left"}), unplaced, "a position in another spelling");
  for (const char* axis : {"flip_horizontal", "flip_vertical"}) {
    Row(NotOpened({board + axis + "=false"}), "nothing", std::string("a flip left as it is: ") + axis);
    Row(NotOpened({board + axis + "=sideways"}),
        kUnread + board + axis + " requires a boolean",
        std::string("a flip that is no boolean: ") + axis);
  }
  // The cropper's own keys are none of the window's, and a line that calibrates may not name one; where a
  // lower layer holds one, it is read with the canonical key, by the layer that wrote each. The game's own
  // file stands under the line's word: the line's scale is the launch's, and the game's is not read.
  std::ofstream(settings) << "pipeline: {hmplaycropper: {scoreboard-scale: 0}}\n";
  Row(NotOpened({scale + "=1.5"}), "nothing", "the line's scale over a cropper's own that the game's file holds");
  Row(NotOpened({record + "=false"}), unscaled, "the game's cropper's scale that is none, on a line of the board's");
  Row(NotOpened({}), "nothing", "and not on a line that names nothing of the board: the mapping refuses it unwritten");
  std::ofstream(settings) << "pipeline: {hmplaycropper: {private-properties: {scoreboard_position: middle}}}\n";
  Row(NotOpened({record + "=false"}), unplaced, "the game's cropper's position that is none");
  Row(NotOpened({position + "=upper-center"}), "nothing", "the line's position above it");
  std::ofstream(settings) << "rink: {scoreboard: {flip_vertical: sideways}}\n";
  Row(NotOpened({record + "=false"}),
      kUnread + board + "flip_vertical requires a boolean",
      "the game's flip that is no boolean");
  // Two of the scale's seven keys in one layer: the later of the list is the launch's, as the mapping takes it.
  std::ofstream(settings) << "rink: {scoreboard: {scoreboard_scale: 1.5}}\n"
                          << "pipeline: {hmplaycropper: {scoreboard-scale: 0}}\n";
  Row(NotOpened({record + "=false"}), unscaled, "the game's two scales, the later of them none");
  std::ofstream(settings) << "rink: {scoreboard: {scoreboard_scale: 0}}\n"
                          << "pipeline: {hmplaycropper: {scoreboard-scale: 1.5}}\n";
  Row(NotOpened({record + "=false"}), "nothing", "the game's two scales, the earlier of them none and passed over");
  // Two of the position's seven in one layer: each is read where it stands as high as the ones before it.
  std::ofstream(settings) << "rink: {scoreboard: {position: upper-left}}\n"
                          << "pipeline: {hmplaycropper: {scoreboard-position: middle}}\n";
  Row(NotOpened({record + "=false"}), unplaced, "the game's two positions, the later of them none");
  // A key of the board's own in the game's file that does not read, on a line that names nothing of the
  // board: the reader is asked where the launch's own layer names a key of the board, and not for a layer
  // under it, whose value the mapping refuses with nothing written.
  std::ofstream(settings) << "rink: {scoreboard: {scoreboard_scale: 0}}\n";
  Row(NotOpened({}), "nothing", "the game's own scale that is none, on a line that names nothing of the board");
  Row(NotOpened({record + "=false"}), unscaled, "and on a line of the board's");
  // A null is the baseline's value, for the scale and for a flip, and the first position.
  std::ofstream(settings) << "rink: {scoreboard: {scoreboard_scale: ~, flip_horizontal: ~, position: ~}}\n";
  Row(NotOpened({record + "=false"}), "nothing", "a game that sets the scale, a flip and the position to null");
  std::error_code ignored;
  fs::remove(settings, ignored);
  // The panorama's line has no cropper: the window writes none of these there, and the reader is not asked.
  Row(NotOpened({scale + "=0"}, /*program=*/false), "nothing", "a scale on the panorama's line is not this reader's");
  // The reader itself, of a launch that names nothing: the baseline's board reads.
  Row(Asked({}, [](const amd::ProgramLaunch& launch) { return amd::ScoreboardSettingsDoNotRead(launch); }),
      "nothing",
      "the baseline's scoreboard");
}

// The configurator's statements that the scoreboard's reader writes a second time, each standing once.
void TheScoreboardsStatements(const char* configurator) {
  std::ifstream file(configurator);
  const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  Expect(!source.empty(), "the configurator's source is read");
  for (const char* statement : amd::kScoreboardPlacementStatements) {
    size_t count = 0;
    for (size_t at = source.find(statement); at != std::string::npos; at = source.find(statement, at + 1))
      ++count;
    Expect(count == 1, std::string("the configurator states once: ") + statement + " (" + std::to_string(count) + ")");
  }
}

void WhereItIsAsked(const fs::path& settings) {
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
  // A launch that only turns the saved output (unit 30c) is asked the window's readers too (unit 30n), in a
  // turn's words: the configurator drops the saved mask, the still and the corners of such a launch before
  // it reads the tone, so a tone of the game's own settings that does not read would end it with the game
  // written. The keys of the window's table are its to name; the window's constant is not asked of it.
  const auto turning = [&](const std::vector<std::string>& options) {
    return Asked(options, [&](const amd::ProgramLaunch& launch) {
      return amd::CalibratingLaunchNotOpened(launch, program, *configs, /*calibrates=*/false, /*turns_alone=*/true);
    });
  };
  const std::string turned = "turning the stitched output with a setting that does not read: ";
  std::ofstream(settings) << "video_out: {tone: {exposure: 2}}\n";
  Row(opened({}, true),
      kUnread + exposure + " must be from 0 through 1.3",
      "a tone in the game's settings, calibrating");
  Row(turning({}), turned + exposure + " must be from 0 through 1.3", "a tone in the game's settings, turning alone");
  std::error_code ignored;
  fs::remove(settings, ignored);
  const std::string turns_well =
      turning({exposure + "=0.5", "playback.realtime=false", "output.label=", "pipeline.hmaudio.enable=1"});
  Expect(
      !mine(turns_well) && !Begins(turns_well, turned) && !Begins(turns_well, "turning the stitched output: "),
      "a launch that only turns and names the window's settings is refused for none of them: " + turns_well);
  Row(turning({exposure + "=1.31"}),
      turned + exposure + " must be from 0 through 1.3",
      "a tone on the line that does not read, turning alone");
  // The window's constant is not asked of a launch that only turns: the sound's switch there is the closed
  // table's, 0 or 1 of the line's own word, as it was before the window's table was such a launch's. A word
  // that is no switch is the closed table's reader's to refuse, in its own sentence.
  for (const char* value : {"0", "1"}) {
    const std::string sound = turning({std::string("pipeline.hmaudio.enable=") + value});
    Expect(
        !mine(sound) && !Begins(sound, turned) && !Begins(sound, "turning the stitched output: "),
        std::string("the sound's switch at ") + value + ", turning alone, is refused for nothing: " + sound);
  }
  Row(turning({"pipeline.hmaudio.enable=true"}),
      std::string(kUnread) + "pipeline.hmaudio.enable is no switch of the recorded sound: it reads as 0 or 1",
      "the sound's switch by a word that is none, turning alone");
  Row(turning({"runtime.gpu_memory_profile=tiny"}),
      turned + "runtime.gpu_memory_profile must be auto, low, or standard (got 'tiny')",
      "a memory profile that is none, turning alone");
  Row(turning({"stitching.canvas_renderer=cairo"}),
      turned + "stitching.canvas_renderer must be \"native\" or \"hugin\", not \"cairo\"",
      "a renderer that is none, turning alone");
  // The two values the application's parsers refuse, on a launch that only turns: in a turn's words.
  Row(turning({"pipeline.primary-gie.model-engine-file=/dev/null/x.engine"}),
      turned +
          "pipeline.primary-gie.model-engine-file is a path the detector's parser does not resolve "
          "(/dev/null/x.engine): Could not parse model-engine-file in primary-gie",
      "an engine's path that does not resolve, turning alone");
  Row(turning({"pipeline.ds-playtracker.private-properties.telemetry-game-id=g;h"}),
      turned +
          "pipeline.ds-playtracker.private-properties.telemetry-game-id: Private plugin property value for "
          "'telemetry-game-id' must not contain '=' or ';' (the launch records nothing, so the play tracker's parser "
          "reads the name as it stands)",
      "a game's name the parser refuses, turning alone");
  Row(turning({"rink.camera.fixed_edge_rotation_angle=1"}),
      "turning the stitched output: the launch's options or overlay name rink.camera.fixed_edge_rotation_angle, and "
      "a launch that turns the saved output of game names only the settings its two tables open "
      "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
      "a key of neither table, turning alone");
  // The method and the precision of a launch that only turns are the playing window's rule's, behind this
  // question: another method than the saved game's is not refused here.
  const std::string another_method = turning({"stitching.sync_method=imu"});
  Expect(
      !mine(another_method) && !Begins(another_method, turned) &&
          another_method.find("synchroniz") == std::string::npos,
      "another method on a launch that only turns is not this question's: " + another_method);
  // That the method such a launch resolves reads is asked of it, whichever layer holds it: the configurator
  // gathers the game's playlists behind the turn's drop. A word that is none of the three in the game's own
  // settings, and a value that is no word, are refused in a turn's words; a launch that calibrates is asked
  // by its own question of the method.
  const std::string method = "stitching.sync_method";
  std::ofstream(settings) << "stitching: {sync_method: radio}\n";
  Row(turning({}),
      turned + method + " must be audio, imu, or auto; got: radio",
      "a synchronization method in the game's settings that is none, turning alone");
  Row(opened({}, true),
      std::string(kUnread) + method + " must be audio, imu, or auto; got: radio",
      "the same game, calibrating");
  std::ofstream(settings) << "stitching: {sync_method: [audio, imu]}\n";
  Row(turning({}), turned + method + " is not set", "a synchronization method that is a list, turning alone");
  fs::remove(settings, ignored);
  Row(Asked({}, [](const amd::ProgramLaunch& launch) { return amd::SynchronizationDoesNotRead(launch); }),
      "nothing",
      "the baseline's method reads");
  for (const char* word : {"audio", "imu", "auto"})
    Row(Asked(
            {method + "=" + word},
            [](const amd::ProgramLaunch& launch) { return amd::SynchronizationDoesNotRead(launch); }),
        "nothing",
        std::string("the method ") + word + " reads");
  // The two values the application's parsers refuse behind the calibration's writes, through that question.
  Row(opened({"pipeline.primary-gie.model-engine-file=/dev/null/x.engine"}, true),
      std::string(kUnread) +
          "pipeline.primary-gie.model-engine-file is a path the detector's parser does not resolve "
          "(/dev/null/x.engine): Could not parse model-engine-file in primary-gie",
      "an engine's path that does not resolve, on a launch that calibrates");
  Row(opened({"pipeline.ds-playtracker.private-properties.telemetry-game-id=g;h"}, true),
      std::string(kUnread) +
          "pipeline.ds-playtracker.private-properties.telemetry-game-id: Private plugin property value for "
          "'telemetry-game-id' must not contain '=' or ';' (the launch records nothing, so the play tracker's parser "
          "reads the name as it stands)",
      "a game's name the parser refuses, on a launch that calibrates");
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
  // One bundled scoreboard layout, from beside the baseline the test was given.
  const fs::path layouts = configs / "scoreboard-layouts";
  fs::create_directories(layouts);
  fs::copy_file(fs::path(argv[1]).parent_path() / "scoreboard-layouts" / "vallco.json", layouts / "vallco.json");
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
  TheProfile(settings);
  TheFraming();
  TheMethod(settings);
  ThePrecision(settings, games / "game");
  TheRenderer();
  TheDatabaseAndTheSide(settings);
  TheRest(settings, root);
  TheScoreboard(settings, layouts);
  TheScoreboardsStatements(argv[6]);
  WhereItIsAsked(settings);

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
