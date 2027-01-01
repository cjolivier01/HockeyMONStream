// What the start-up reads of a launch that may calibrate before a game is claimed (CalibrationLaunch.h):
// the table of what such a line may name; the pipelines a launch can make, held to the configurator's own
// switch of a line's sources and sinks; the builders' rules, each asked of the application's parse of a
// document and of the start-up's reading of the same document; what the sides refuse of a resolved launch;
// and the AMD launcher's checks before its drop.
//
// The game is this test's own, of files that hold nothing: no GPU is asked, no launch is made, and nothing
// asked here writes below the test's root, or into the launch it is asked of: each question is asked through
// `asking`, which holds the launch's documents to the same text before and after. One part reads media:
// where a calibration's frames are in the recording is asked of two cameras this test makes with FFmpeg, a
// fifth of a second a chapter.
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gst/gst.h>
#include <opencv2/imgcodecs.hpp>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramBlendSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
#include "src/apps/hstream-cli/ChapterLengths.h"
#include "src/apps/hstream-cli/DetectionBenchmark.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ViewEditLaunch.h"
#include "src/apps/hstream-cli/deepstream_app.h"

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
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checked << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

std::string Said(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("nothing");
}

std::string Said(const absl::Status& status) {
  return status.ok() ? std::string("nothing") : std::string(status.message());
}

// "The AMD application does not yet support WHAT (FUNCTION)".
std::string Sources(const std::string& what) {
  return amd::UnsupportedText("create_multi_source_bin", what.c_str());
}
std::string Tracker(const std::string& what) {
  return amd::UnsupportedText("create_tracking_bin", what.c_str());
}

// Every entry below a directory: its name, its kind, and for a file its size, its time and its bytes.
// Two listings are equal where nothing was made, removed or written.
std::string Listing(const fs::path& root) {
  std::map<std::string, std::string> entries;
  std::error_code error;
  for (fs::recursive_directory_iterator entry(root, fs::directory_options::skip_permission_denied, error), end;
       !error && entry != end;
       entry.increment(error)) {
    struct stat info{};
    if (lstat(entry->path().c_str(), &info) != 0)
      continue;
    std::string line = S_ISDIR(info.st_mode) ? "directory" : S_ISLNK(info.st_mode) ? "link" : "file";
    if (S_ISREG(info.st_mode)) {
      line += " " + std::to_string(info.st_size) + " " + std::to_string(info.st_mtim.tv_sec) + "." +
          std::to_string(info.st_mtim.tv_nsec);
      uint64_t hash = 1469598103934665603ull;
      std::ifstream input(entry->path(), std::ios::binary);
      char buffer[1 << 16];
      while (input.read(buffer, sizeof buffer) || input.gcount())
        for (std::streamsize index = 0; index < input.gcount(); ++index)
          hash = (hash ^ static_cast<unsigned char>(buffer[index])) * 1099511628211ull;
      line += " " + std::to_string(hash);
    }
    entries[entry->path().lexically_relative(root).string()] = line;
  }
  std::string listing;
  for (const auto& [name, line] : entries)
    listing += name + ": " + line + "\n";
  return listing;
}

hm::program::AmdPipelineOptions Launch(const std::string& game, const std::vector<std::string>& options = {}) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = game;
  launch.options = options;
  return launch;
}

// A launch of the game as it resolves, with one of its parts edited afterwards: what no layer resolves to
// and a reader still has to refuse. Nothing where the game does not resolve.
std::optional<amd::ProgramLaunch> Edited(const std::function<void(amd::ProgramLaunch&)>& edit) {
  auto launch = amd::ResolveProgramLaunch(Launch("game"));
  if (!launch.ok()) {
    Expect(false, "the game resolves: " + launch.status().ToString());
    return std::nullopt;
  }
  // Each part a handle of its own: an assignment to a handle would write through to what it stands for.
  launch->configuration.values.reset(YAML::Clone(launch->configuration.values));
  launch->saved.reset(YAML::Clone(launch->saved));
  launch->lower.reset(YAML::Clone(launch->lower));
  edit(*launch);
  return *launch;
}

// The start-up's questions as this test asks them. A question reads: the launch's settings with their
// layers, the saved game and the layers below it are the same text after each ask as before it, and so is
// a document or a pipeline a question is handed by itself.
namespace asking {
std::string Text(const YAML::Node& node) {
  return node.IsDefined() ? YAML::Dump(node) : std::string("(not there)");
}

std::string Documents(const amd::ProgramLaunch& launch) {
  std::string all =
      Text(launch.configuration.values) + "\n--- saved\n" + Text(launch.saved) + "\n--- below\n" + Text(launch.lower);
  for (const YAML::Node& layer : launch.configuration.layers)
    all += "\n--- layer\n" + Text(layer);
  // The launch as the configurator resolves it, where the game holds a generated choice.
  if (launch.restored) {
    all += "\n--- restored\n" + Text(launch.restored->values);
    for (const YAML::Node& layer : launch.restored->layers)
      all += "\n--- layer\n" + Text(layer);
  }
  return all;
}

template <typename Ask>
auto OfALaunch(const amd::ProgramLaunch& launch, const char* question, Ask ask) {
  const std::string before = Documents(launch);
  auto answer = ask();
  Expect(Documents(launch) == before, std::string(question) + " leaves the launch's documents as they were");
  return answer;
}

template <typename Ask>
auto OfNodes(std::initializer_list<const YAML::Node*> nodes, const char* question, Ask ask) {
  std::string before;
  for (const YAML::Node* node : nodes)
    before += Text(*node) + "\n---\n";
  auto answer = ask();
  std::string after;
  for (const YAML::Node* node : nodes)
    after += Text(*node) + "\n---\n";
  Expect(after == before, std::string(question) + " leaves what it is handed as it was");
  return answer;
}

absl::StatusOr<amd::SeenCalibration> SeeCalibration(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    bool completion_asked) {
  return OfALaunch(launch, "SeeCalibration", [&] { return amd::SeeCalibration(launch, line, completion_asked); });
}
std::optional<std::string> LauncherTurnsDown(const amd::ProgramLaunch& launch, const amd::CalibratingLine& line) {
  return OfALaunch(launch, "LauncherTurnsDown", [&] { return amd::LauncherTurnsDown(launch, line); });
}
std::optional<std::string> CalibratingLaunchNotOpened(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const fs::path& config_directory) {
  return OfALaunch(launch, "CalibratingLaunchNotOpened", [&] {
    return amd::CalibratingLaunchNotOpened(launch, line, config_directory);
  });
}
std::optional<std::string> CalibrationOfALaterPart(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const amd::SeenCalibration& seen,
    bool managed) {
  return OfALaunch(
      launch, "CalibrationOfALaterPart", [&] { return amd::CalibrationOfALaterPart(launch, line, seen, managed); });
}
bool TheCalibrationKeepsItsGraph(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const amd::SeenCalibration& seen) {
  return OfALaunch(launch, "TheCalibrationKeepsItsGraph", [&] {
    return amd::TheCalibrationKeepsItsGraph(launch, line, seen);
  });
}
std::optional<std::string> FrameCountReadTwoWays(const amd::ProgramLaunch& launch) {
  return OfALaunch(launch, "FrameCountReadTwoWays", [&] { return amd::FrameCountReadTwoWays(launch); });
}
std::optional<std::string> CalibrationVariablesConflict(const amd::ProgramLaunch& launch) {
  return OfALaunch(launch, "CalibrationVariablesConflict", [&] { return amd::CalibrationVariablesConflict(launch); });
}
std::optional<std::string> CalibrationFrameOutsideRecording(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const amd::SeenCalibration& seen) {
  return OfALaunch(launch, "CalibrationFrameOutsideRecording", [&] {
    return amd::CalibrationFrameOutsideRecording(launch, line, seen);
  });
}
std::optional<std::string> CalibratingLineNamesMore(const amd::ProgramLaunch& launch) {
  return OfALaunch(launch, "CalibratingLineNamesMore", [&] { return amd::CalibratingLineNamesMore(launch); });
}
absl::StatusOr<std::vector<amd::LaunchPipeline>> PipelinesOf(
    const YAML::Node& document,
    const amd::CalibratingLine& line) {
  return OfNodes({&document}, "PipelinesOf", [&] { return amd::PipelinesOf(document, line); });
}
std::optional<std::string> SidesRefuse(
    const YAML::Node& document,
    const YAML::Node& pipeline,
    const fs::path& config_directory,
    bool tracks_a_recording = false) {
  return OfNodes({&document, &pipeline}, "SidesRefuse", [&] {
    return amd::SidesRefuse(document, pipeline, config_directory, tracks_a_recording);
  });
}
std::optional<std::string> SolveToolMissing(const YAML::Node& document) {
  return OfNodes({&document}, "SolveToolMissing", [&] { return amd::SolveToolMissing(document); });
}
absl::Status SourcesRefusedIn(const YAML::Node& pipeline) {
  return OfNodes({&pipeline}, "SourcesRefusedIn", [&] { return amd::SourcesRefusedIn(pipeline); });
}
absl::Status TrackerRefusedIn(const YAML::Node& pipeline, bool tracks_a_recording = false) {
  return OfNodes({&pipeline}, "TrackerRefusedIn", [&] { return amd::TrackerRefusedIn(pipeline, tracks_a_recording); });
}
} // namespace asking

// The lines this test asks about.
amd::CalibratingLine Program(std::set<std::string> sinks = {"FAKE"}) {
  amd::CalibratingLine line;
  line.sinks = std::move(sinks);
  return line;
}
amd::CalibratingLine Panorama(bool with_mask = false) {
  amd::CalibratingLine line;
  line.calibration_only = true;
  line.with_mask = with_mask;
  line.sinks = {"FAKE"};
  return line;
}

// A section's switch as text, "none" where the section has none.
std::string Switch(const YAML::Node& pipeline, const std::string& section) {
  const YAML::Node value = pipeline[section]["enable"];
  return value.IsDefined() ? value.as<std::string>() : std::string("none");
}

// The table: what a line that may calibrate may name.
// The frame a mask of a selected time keeps, as the stitching library's store holds one: a directory of the
// frame's name with its manifest, its picture and the store's mark (RinkMaskInputStore.cpp). The files hold
// nothing: what is asked of them here is that they are there.
constexpr char kKeptFrame[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
void KeepAFrame(const fs::path& state, const std::string& name) {
  const fs::path kept = state / "rink-mask-input" / name;
  fs::create_directories(kept);
  std::ofstream(kept / "manifest.yaml") << "a manifest";
  std::ofstream(kept / "input.tiff") << "a frame";
  std::ofstream(kept / ".rink-mask-input") << "hstream-rink-mask-input-v1\n";
}

void TheTable() {
  // The calibration's own settings the table opens, and what else the calibration's cases name on a line
  // that calibrates.
  const std::set<std::string> calibrations{
      "stitching.control_point_matcher",
      "stitching.control_point_filtering.epipolar_ransac",
      "stitching.control_point_filtering.homography_consistency",
      "pipeline.hmstitcher.calibration-frame-count",
      "stitching.calibration_frame_count",
      "stitching.max_output_width",
      "stitching.rink_mask_frame_time",
      "stitching.stitch_frame_time",
      // The dialog's two of the calibration's own settings (unit 30e).
      "pipeline.hmstitcher.show",
      "stitching.control_point_selection"};
  const std::set<std::string> others{
      "telemetry.enabled",
      "pipeline.hmplaycropper.show-scoreboard",
      "pipeline.primary-gie.config-file",
      "runtime.amd.model_cache.directory",
      "pipeline.hmaudio.alsa-dest-device",
      "hstream_ui.job.capture_telemetry",
      // The switch of the recorded sound, which the exported job's line names, and the stitched archive's
      // filter and bitrate, which a job's recipe names (unit 31j).
      "pipeline.hmaudio.enable",
      "pipeline.sink5.interpolation-method",
      "pipeline.sink5.bitrate"};
  // The two settings the rotation's option writes (unit 30c): of the calibration's own settings, and open
  // on a playback's line too, which names the rotation by every spelling its table has.
  const std::set<std::string> rotations(
      std::begin(amd::turned::kRotationOptionSettings), std::end(amd::turned::kRotationOptionSettings));
  Expect(rotations.size() == 2, "the rotation's option writes two settings");
  // What else the Stitching Experiments dialog names on the line of a candidate's solve (unit 30e): the mux's
  // five constants and the blend's two. A playback line names each of them by its own rule: the mux's are
  // outside the calibration's settings, and the blend's two are lines of the playback's own table.
  const std::set<std::string> dialogs{
      "pipeline.streammux.batch-size",
      "pipeline.streammux.sync-inputs",
      "pipeline.streammux.batched-push-timeout",
      "pipeline.streammux.frame-num-reset-on-stream-reset",
      "pipeline.streammux.frame-num-reset-on-eos",
      "stitching.blend_mode",
      "stitching.blend_feather_fraction"};
  std::set<std::string> keys;
  for (const amd::OpenSetting& open : amd::kOpenCalibrationSettings) {
    const std::string key = open.key;
    Expect(keys.insert(key).second, key + " is in the table once");
    Expect(std::string(open.why).size() > 10, key + " says why it is open");
    Expect(
        calibrations.count(key) + others.count(key) + rotations.count(key) + dialogs.count(key) == 1,
        key + " is one of the twenty-eight");
    // The closed table of a launch that calibrates, and the wider rule of a line that plays.
    Expect(amd::CalibrationMayName(key), "a launch that calibrates may name " + key);
    // The table names leaves: a key below one of its keys is none of it, and neither is a key that only
    // begins like one.
    Expect(!amd::CalibrationMayName(key + ".below"), "and no key below " + key);
    Expect(!amd::CalibrationMayName(key + "s"), "nor a key that begins like " + key);
    Expect(amd::CalibratingLineMayName(key), "a line that plays may name " + key);
    Expect(amd::CalibratingLineMayName(key + ".below"), "and a key below " + key);
    // Of the calibration's own settings a playback line names none but by this table; the others it names
    // anyway.
    Expect(
        amd::PlaybackMayName(key) == (calibrations.count(key) == 0),
        (calibrations.count(key) ? "a playback line may not name " : "a playback line may name ") + key);
  }
  Expect(
      keys.size() == 28,
      "the table has the seven of the AMD launcher's test line, the count as the application reads it, the "
      "five others the calibration's cases name, the job's switch of a managed run's line, the two the "
      "rotation's option writes, the nine of the dialog's line and the three of the exported job's line: " +
          std::to_string(keys.size()));
  // The desktop's constants are lines of the table, each once, with the value the desktop's source writes.
  {
    std::set<std::string> constants;
    for (const amd::ConstantSetting& constant : amd::kDesktopConstants) {
      Expect(constants.insert(constant.key).second, std::string(constant.key) + " is a constant once");
      Expect(keys.count(constant.key) == 1, std::string(constant.key) + " is a line of the table");
      Expect(std::string(constant.value).size() > 0, std::string(constant.key) + " has its value");
    }
    Expect(constants.size() == 6, "the desktop's six constants: " + std::to_string(constants.size()));
  }
  // A line that plays may name what a playback line may, and anything outside the calibration's settings.
  for (const amd::OpenSetting& open : amd::kOpenPlaybackSettings) {
    Expect(amd::CalibratingLineMayName(open.key), std::string("what a playback line may name: ") + open.key);
    // The table of a launch that calibrates is closed: a playback's setting is not thereby in it. Five
    // are, by lines of the table's own: the blend's two, the job's switch of its recording, which a managed
    // run's line names, and of the rotation's sixteen spellings the two the option writes.
    const bool named = dialogs.count(open.key) == 1 || others.count(open.key) == 1 || rotations.count(open.key) == 1;
    Expect(
        amd::CalibrationMayName(open.key) == named,
        std::string(named ? "a launch that calibrates may name " : "a launch that calibrates may not name ") + open.key);
  }
  for (const char* key : {"playback.start_seconds", "video_out.output_width", "pipeline.source1.enable"})
    Expect(amd::CalibratingLineMayName(key), std::string("a setting outside the calibration's: ") + key);
  // Every other setting of the calibration stays closed for both: a key beside each of the desktop's four
  // that is not one of them (two of the four are lines of the playback's table since unit 30h, and two of
  // the calibration's since unit 30e), a key that holds open ones below it, and a key that holds the
  // calibration's settings below it.
  for (const char* key :
       {"stitching.control_point_selections",
        "stitching.control_point_filtering",
        "stitching.control_point_resolution",
        "stitching.mapping_backend",
        "stitching.rink_mask_input.max_raw_bytes",
        "stitching.input_cameras",
        "pipeline.hmstitcher.shows",
        "pipeline.hmstitcher.properties.high_bit_depth",
        "pipeline.hmstitcher.calibration-frame-counts",
        "pipeline.hmstitcher.private-properties.calibration-frame-count",
        "hstream_ui.stitching_calibration.status",
        "hstream_ui.stitching_calibration.control_points",
        "game.videos.left",
        "game.stitching.frame_offsets.left",
        "video_in.projection",
        "video_in.rotate_degrees",
        "stitching",
        "pipeline.hmstitcher",
        "pipeline",
        "game"}) {
    Expect(!amd::CalibratingLineMayName(key), std::string("a line that plays may not name ") + key);
    Expect(!amd::CalibrationMayName(key), std::string("nor a launch that calibrates: ") + key);
  }
  // What a launch that calibrates may not name and a line that plays may: every key outside the table. A
  // section's switch and type, a side's property, a parser's own key, a playback's setting; and a key that
  // holds one of the table's below it.
  for (const char* key :
       {"pipeline.source1.enable",
        "pipeline.source2.enable",
        "pipeline.sink2.enable",
        "pipeline.sink0.type",
        "pipeline.sink0.source-id",
        "pipeline.tracker.enable",
        "pipeline.tracker.input-tensor-meta",
        "pipeline.primary-gie.enable",
        "pipeline.primary-gie.interval",
        "pipeline.tests.file-loop",
        "pipeline.ds-fieldmask.properties.foo",
        "pipeline.application.use-nvmultiurisrcbin",
        "pipeline.source.csv-file-path",
        "pipeline.hmplaycropper.enable",
        "pipeline.hmaudio.source-id",
        "telemetry.reuse.mode",
        "playback.start_seconds",
        "video_out.output_width",
        "runtime.amd.gpu_id",
        "runtime.amd.model_cache",
        "pipeline.primary-gie",
        "pipeline.hmaudio",
        "telemetry",
        "runtime"})
    Expect(!amd::CalibrationMayName(key), std::string("a launch that calibrates may not name ") + key);
}

// A launch that turns the saved output (unit 30c, TurnedLaunch.h): what the start-up sees of it as a member
// of what it sees of the calibration, and what it is asked in the turn's own name.
void TheTurn(const fs::path& settings, const fs::path& configs, const YAML::Node& saved) {
  // A reading as text: what is made, whether in the launch's own graph, whether the launch turns and
  // writes, and why.
  const auto told = [](const absl::StatusOr<amd::SeenCalibration>& seen) {
    if (!seen.ok())
      return "error: " + std::string(seen.status().message());
    return std::string(seen->solves ? "solves " : "") + (seen->masks ? "masks " : "") +
        (seen->in_its_own_graph ? "own " : "") + (seen->turns ? "turns " : "") + (seen->Writes() ? "writes " : "") +
        "[" + seen->why + "]";
  };
  const auto see = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? told(asking::SeeCalibration(*launch, line, false))
                       : "unresolved: " + launch.status().ToString();
  };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const auto output_of = [](double degrees) {
    const auto name =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", degrees, 2048, 1024);
    return name.ok() ? *name : std::string();
  };
  const std::string turn = "stitching.post_stitch_rotate_degrees=1.5";
  const std::string first_frame = "stitching.rink_mask_frame_time=auto";
  const std::string by_record =
      "the game's record of the rotation its rink mask was made for is none and the launch's stitched output is "
      "rotated by 1.5";

  // The game as it is saved has no record and no rotation: an unrotated launch turns nothing.
  for (const auto& line : {Program(), Panorama(), Panorama(true)})
    row(see({}, line), "[]", "an unrotated launch of a game without a rotation");
  // A rotated launch turns it. A line that makes a mask makes the mask alone, in passes of its own where the
  // mask is of a selected time and in the launch's own graph where it is the first frame's; the panorama
  // alone makes nothing, and has written its game all the same.
  row(see({turn}, Program()), "masks turns writes [" + by_record + "]", "Program at another rotation");
  row(see({turn}, Panorama(true)), "masks turns writes [" + by_record + "]", "the panorama with its mask");
  row(see({turn}, Panorama()), "turns writes [" + by_record + "]", "the panorama alone at another rotation");
  // The mask's time decides the graph by the time that is saved and asked for: with the first frame's, on a
  // game whose saved mask is of a selected time, the mask is made for its time first, and the turn has its
  // reason no longer.
  row(see({turn, first_frame}, Program()),
      "masks own turns writes [the saved rink mask is of another frame time]",
      "a turn with a mask of the first frame over a timed one");
  // A launch that makes its alignment turns too, by the rule: the solve's reason stands.
  {
    amd::CalibratingLine forced = Program();
    forced.forced = true;
    row(see({turn}, forced), "solves masks turns writes [--force-reconfigure]", "a forced launch at another rotation");
  }
  // A game whose mask was made for a rotation, by its record and its saved output's name: a launch of that
  // rotation plays, one without it turns by the record, and one of another rotation turns by the record too.
  {
    YAML::Node rotated = YAML::Clone(saved);
    rotated["stitching"]["post_stitch_rotate_degrees"] = 1.5;
    rotated["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 1.5;
    rotated["rink"]["stitched_output_generation"] = output_of(1.5);
    write(rotated);
    row(see({}, Program()), "[]", "a game of a rotation, played at it");
    row(see({"stitching.post_stitch_rotate_degrees=0"}, Program()),
        "masks turns writes [the game's record of the rotation its rink mask was made for is of 1.5 degrees and the "
        "launch's stitched output is rotated by 0]",
        "the same game with the rotation taken back");
    // The record agrees and the saved output's own name does not: the name decides, and says both angles.
    rotated["rink"]["stitched_output_generation"] = output_of(5.);
    write(rotated);
    row(see({}, Panorama()),
        "turns writes [the saved output is rotated by 5 degrees and the launch's by 1.5]",
        "a saved output of another rotation than its record's");
    write(saved);
  }
  // A record that is no number ends the reading: the configurator would end the launch on it.
  {
    YAML::Node unread = YAML::Clone(saved);
    unread["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = "sideways";
    write(unread);
    const std::string said = see({}, Program());
    Expect(said.rfind("error: ", 0) == 0, "a record that is no number is the reading's error: " + said);
    write(saved);
  }

  // What a launch that turns is asked in the turn's own name, on Program's line.
  const auto later = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return std::optional<std::string>("unresolved: " + launch.status().ToString());
    const auto seen = asking::SeeCalibration(*launch, line, false);
    if (!seen.ok())
      return std::optional<std::string>("unseen: " + std::string(seen.status().message()));
    return asking::CalibrationOfALaterPart(*launch, line, *seen, false);
  };
  const std::string hidden = "pipeline.hmplaycropper.show-scoreboard=0";
  Expect(
      !later({turn, hidden}, Program()),
      "a turn with the board off is opened: " + Said(later({turn, hidden}, Program())));
  Expect(!later({turn}, Panorama()), "the panorama alone at another rotation is opened");
  {
    // A board that is drawn at corners: the turn retires them, and the cropper asks for them again at its
    // first picture. That is the scoreboard's own question, asked of the launch without the corners
    // (ScoreboardLaunch.h, unit 30d), and nothing of this one.
    YAML::Node cornered = YAML::Clone(saved);
    cornered["rink"]["scoreboard"]["perspective_polygon"] =
        YAML::Load("[[100, 50], [400, 50], [400, 150], [100, 150]]");
    write(cornered);
    const auto said = later({turn}, Program());
    Expect(!said, "a turn of a game whose board is drawn at saved corners is not refused here: " + Said(said));
    Expect(!later({turn, hidden}, Program()), "the same game with the board switched off by the launch");
    Expect(!later({}, Program()), "and at the saved rotation, where nothing is retired");
    write(saved);
  }
  {
    // A replay: refused in the turn's own name, ahead of the refusal of a calibration before a replay.
    const auto said = later({turn, hidden, "telemetry.reuse.mode=tracks"}, Program());
    Expect(
        said &&
            said->rfind(
                "turning the stitched output before a recording's replay: the launch's rotation is 1.5 degrees, the "
                "saved output of game would be dropped for it, and a recording's tracks are of the output the "
                "recording was made on",
                0) == 0,
        "a turn before a replay of tracks: " + Said(said));
    const auto plain = later({"stitching.rink_mask_frame_time=-2", hidden, "telemetry.reuse.mode=tracks"}, Program());
    Expect(
        plain &&
            plain->rfind(
                "a launch the application refuses once the game is claimed: Historical telemetry requires completed, "
                "unchanged stitching calibration (game would be calibrated first: ",
                0) == 0,
        "a mask alone before a replay keeps the calibration's refusal: " + Said(plain));
  }

  // The closed table, in the turn's own name where the launch calibrates nothing; and the rotation's value,
  // read as the configurator's own reader reads it.
  const auto named = [&](const std::vector<std::string>& options, bool turns_alone) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? amd::CalibrationNamesOutsideItsTable(*launch, Panorama(), turns_alone)
                       : std::optional<std::string>("unresolved: " + launch.status().ToString());
  };
  Expect(!named({turn}, true), "a turn names the rotation by the option's first setting");
  Expect(
      !named({"pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"}, true),
      "a turn names the rotation by the option's second setting");
  // Which of the two stitchers a launch builds: a setting a line that plays may name, and none of either
  // table. A launch that only turns has the window's table beside the closed one (unit 30n), and the refusal
  // names both.
  const std::string built = "stitching.use_cuda_pano_n=true";
  Expect(
      named({turn, built}, true) ==
          std::string(
              "turning the stitched output: the launch's options or overlay name stitching.use_cuda_pano_n, and a "
              "launch that turns the saved output of game names only the settings its two tables open "
              "(kOpenCalibrationSettings, kWindowCalibrationSettings)"),
      "a turn that names a setting outside the tables: " + Said(named({turn, built}, true)));
  // The window's settings on a launch that only turns: Stitching Calibration mode with the Rotation control
  // moved names the label, the pace, the tone and the sound's switch beside the rotation.
  Expect(
      !named(
          {turn,
           "output.label=",
           "playback.realtime=false",
           "video_out.tone.exposure=0",
           "stitching.sync_method=audio",
           "pipeline.hmstitcher.properties.high-bit-depth=auto",
           "stitching.canvas_renderer=native",
           "pipeline.hmaudio.enable=1"},
          true),
      "a turn that names the window's settings of both lines: " +
          Said(named({turn, "output.label=", "playback.realtime=false", "pipeline.hmaudio.enable=1"}, true)));
  Expect(
      named({"stitching.stitch_rotate_degrees=1.5"}, false) ==
          std::string(
              "calibrating: the launch's options or overlay name stitching.stitch_rotate_degrees, and a launch that "
              "calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
              "kWindowCalibrationSettings)"),
      "another spelling of the rotation on a launch that calibrates: " +
          Said(named({"stitching.stitch_rotate_degrees=1.5"}, false)));
  const auto valued = [&](const std::vector<std::string>& options) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? amd::CalibrationValueDoesNotRead(*launch, Panorama())
                       : std::optional<std::string>("unresolved: " + launch.status().ToString());
  };
  Expect(!valued({turn}), "a rotation that is a number reads: " + Said(valued({turn})));
  // The sound's switch on a launch that only turns is this table's to read, 0 or 1 of the line's own word
  // (unit 31j): the window's constant is not asked of a turn (WindowCalibration.h), so these are the
  // values such a launch may name, and a word that is no switch is refused in this reader's sentence.
  for (const char* value : {"0", "1"}) {
    const auto sound = valued({turn, std::string("pipeline.hmaudio.enable=") + value});
    Expect(!sound, std::string("a turn with the sound's switch at ") + value + " reads: " + Said(sound));
    Expect(
        !named({turn, std::string("pipeline.hmaudio.enable=") + value}, true),
        std::string("and names a key of its tables, at ") + value);
  }
  Expect(
      Said(valued({turn, "pipeline.hmaudio.enable=true"})) ==
          "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the recorded "
          "sound: it reads as 0 or 1",
      "a turn with the sound's switch by a word that is none: " + Said(valued({turn, "pipeline.hmaudio.enable=true"})));
  for (const char* unread :
       {"stitching.post_stitch_rotate_degrees=sideways",
        "pipeline.hmstitcher.post-stitch-rotate-degrees=sideways",
        "stitching.post_stitch_rotate_degrees=.inf",
        "stitching.post_stitch_rotate_degrees.x=1"}) {
    const auto said = valued({unread});
    Expect(
        said && said->rfind("calibrating with a setting that does not read: ", 0) == 0,
        std::string("a rotation that does not read: ") + unread + ": " + Said(said));
  }
  // An option's `null` or `~` at either of the two keys: a rotation that is cleared to the launcher's
  // resolver, and a text that is no number to the configurator, which keeps an option's value as text and
  // ends the launch behind the claim. Refused in the configurator's words; nought reads.
  for (const char* key : {"stitching.post_stitch_rotate_degrees", "pipeline.hmstitcher.post-stitch-rotate-degrees"}) {
    for (const char* text : {"null", "~"}) {
      const std::string said = Said(valued({std::string(key) + "=" + text}));
      Expect(
          said.rfind("calibrating with a setting that does not read: Invalid " + std::string(key) + ": ", 0) == 0 &&
              said.find("bad conversion") != std::string::npos,
          std::string("an option's ") + text + " at " + key + " is no number to the application: " + said);
    }
    Expect(
        !valued({std::string(key) + "=0"}),
        std::string("an option's nought at ") + key + " reads: " + Said(valued({std::string(key) + "=0"})));
  }
  // The whole question of a launch that only turns: its table and its values, then everything a line is asked.
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {turn}));
    Expect(launch.ok(), "the turned launch resolves");
    if (launch.ok()) {
      const auto opened = asking::OfALaunch(*launch, "CalibratingLaunchNotOpened", [&] {
        return amd::CalibratingLaunchNotOpened(*launch, Panorama(), configs, false, true);
      });
      Expect(!opened, "a launch that only turns is opened: " + Said(opened));
    }
    const auto outside = amd::ResolveProgramLaunch(Launch("game", {turn, built}));
    if (outside.ok()) {
      const auto refused = amd::CalibratingLaunchNotOpened(*outside, Panorama(), configs, false, true);
      Expect(
          refused && refused->rfind("turning the stitched output: the launch's options or overlay name ", 0) == 0,
          "and refused in the turn's name for a setting outside the table: " + Said(refused));
      const auto played = amd::CalibratingLaunchNotOpened(*outside, Panorama(), configs, false, false);
      Expect(!played, "which a line that plays may name: " + Said(played));
    }
    // A line that only turns is given the closed table, so it is held to the desktop's constants at the one
    // value the desktop's source writes, as a line that calibrates is (unit 30e): the mux's batch size at
    // another value is refused in the constant's sentence, and at its own value the launch is opened. A line
    // that plays names the mux's settings as any setting outside the calibration's.
    const auto batched = [&](const char* size, bool turns_alone) {
      const auto launch =
          amd::ResolveProgramLaunch(Launch("game", {turn, std::string("pipeline.streammux.batch-size=") + size}));
      return launch.ok() ? amd::CalibratingLaunchNotOpened(*launch, Panorama(), configs, false, turns_alone)
                         : std::optional<std::string>("unresolved: " + launch.status().ToString());
    };
    Expect(
        Said(batched("3", true)) ==
            "a constant of the desktop's lines at another value: the launch's options or overlay name "
            "pipeline.streammux.batch-size at 3, and a line names it at 2 alone",
        "a launch that only turns names a constant of the desktop's lines at another value: " +
            Said(batched("3", true)));
    Expect(!batched("2", true), "and at its one value it is opened: " + Said(batched("2", true)));
    const std::string playing = Said(batched("3", false));
    Expect(
        playing.find("a constant of the desktop's lines at another value") == std::string::npos,
        "a line that plays is not held to the mux's constants: " + playing);
  }
}

// The builders' rules for the application's parsed settings, by themselves.
void TheRules() {
  Expect(amd::SourceCountRefused(2).ok(), "two sources are the two cameras");
  for (const unsigned count : {0u, 1u, 3u, 4u})
    Expect(
        Said(amd::SourceCountRefused(count)) == Sources("a launch of " + std::to_string(count) + " sources"),
        "a launch of " + std::to_string(count) + " sources: " + Said(amd::SourceCountRefused(count)));
  NvDsSourceConfig source{};
  Expect(amd::SourceRefused(source).ok(), "a source that names nothing is played");
  source.live_source = TRUE;
  Expect(Said(amd::SourceRefused(source)) == Sources("a live source"), "a live source");
  source.loop = TRUE;
  Expect(Said(amd::SourceRefused(source)) == Sources("a recording that plays in a loop"), "a loop is said first");
  source = NvDsSourceConfig{};
  source.smart_record = 2;
  source.dewarper_config.enable = TRUE;
  source.camera_input_flip = 3;
  Expect(Said(amd::SourceRefused(source)) == Sources("smart recording"), "smart recording before a dewarper");
  source.smart_record = 0;
  Expect(Said(amd::SourceRefused(source)) == Sources("a dewarper"), "a dewarper before a correction");
  source.dewarper_config.enable = FALSE;
  for (const int flip : {0, 2, 4, 6}) {
    source.camera_input_flip = flip;
    Expect(amd::SourceRefused(source).ok(), "the correction " + std::to_string(flip) + " is a flip");
  }
  for (const int flip : {-1, 1, 3, 5, 7, 8}) {
    source.camera_input_flip = flip;
    Expect(
        Said(amd::SourceRefused(source)) == Sources("the camera correction " + std::to_string(flip) + " of a source"),
        "the correction " + std::to_string(flip) + " is none: " + Said(amd::SourceRefused(source)));
  }
  NvDsTrackerConfig tracker{};
  char batches[] = "0,1;2,3", none[] = "";
  Expect(amd::TrackerRefused(tracker).ok(), "a tracker that names nothing is built");
  tracker.sub_batches = none;
  Expect(amd::TrackerRefused(tracker).ok(), "and one whose sub-batches are empty");
  tracker.sub_batches = batches;
  Expect(Said(amd::TrackerRefused(tracker)) == Tracker("tracking in sub-batches (sub-batches)"), "sub-batches");
  tracker.input_tensor_meta = TRUE;
  Expect(
      Said(amd::TrackerRefused(tracker)) ==
          Tracker("a tracker that is handed its input as a tensor (input-tensor-meta)"),
      "a tensor before sub-batches");
  tracker.reid_enable = TRUE;
  Expect(
      Said(amd::TrackerRefused(tracker)) == Tracker("appearance reassociation (reid-enable)"),
      "appearance reassociation first");
}

// The two cameras of a small pipeline, with what `more` adds. Each camera has a recording, as the
// configurator gives it one, so that the application's parser takes the document.
YAML::Node Cameras(const std::string& more = "") {
  return YAML::Load(
      "application: {enable-perf-measurement: 0}\n"
      "source0: {enable: 1, type: 3, num-sources: 1, source-id: 0, uri: 'file:///tmp/left.mp4'}\n"
      "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, uri: 'file:///tmp/right.mp4'}\n" +
      more);
}

// What the sources' builder says of a document as the application hands it one: the application's own
// parse of the document, the loop its pipeline's maker tells every source of (create_pipeline: where the
// launch's `tests.file-loop` is on), then the builder's rules for the count and for the two cameras.
absl::Status ApplicationsSources(const YAML::Node& pipeline) {
  auto parsed = std::make_unique<NvDsConfig>();
  if (!parse_config_yaml(pipeline, parsed.get(), "/tmp"))
    return absl::InternalError("the application's parser did not take the document");
  if (parsed->file_loop)
    for (guint index = 0; index < parsed->num_source_sub_bins; ++index)
      parsed->multi_source_config[index].loop = TRUE;
  if (const absl::Status counted = amd::SourceCountRefused(parsed->num_source_sub_bins); !counted.ok())
    return counted;
  for (guint camera = 0; camera < 2; ++camera)
    if (const absl::Status refused = amd::SourceRefused(parsed->multi_source_config[camera]); !refused.ok())
      return refused;
  return absl::OkStatus();
}

// One document: the builder's answer for the application's parse of it and the start-up's reading of it
// are one answer, and it is `expected` (empty: the sources are played).
void SourcesOf(const std::string& what, const YAML::Node& pipeline, const std::string& expected) {
  const absl::Status applications = ApplicationsSources(pipeline);
  const absl::Status startups = asking::SourcesRefusedIn(pipeline);
  Expect(
      applications.code() == startups.code() && applications.message() == startups.message(),
      what + ": the start-up's reading says what the builder says of the application's parse: " + Said(startups) +
          " | " + Said(applications));
  Expect(
      expected.empty() ? startups.ok() : Said(startups) == Sources(expected),
      what + ": " + (expected.empty() ? std::string("played") : expected) + ", and it says " + Said(startups));
}

void TheSources() {
  SourcesOf("two cameras", Cameras(), "");
  SourcesOf("a launch that loops", Cameras("tests: {file-loop: 1}\n"), "a recording that plays in a loop");
  SourcesOf("a launch that does not", Cameras("tests: {file-loop: 0}\n"), "");
  for (const char* camera : {"source0", "source1"}) {
    const auto with = [&](const std::string& key, const std::string& value) {
      YAML::Node pipeline = Cameras();
      pipeline[camera][key] = value;
      return pipeline;
    };
    const std::string of = std::string(" of ") + camera;
    SourcesOf("a playlist that loops" + of, with("uri-list-loop", "1"), "a recording that plays in a loop");
    SourcesOf("the same key with underscores" + of, with("uri_list_loop", "1"), "a recording that plays in a loop");
    SourcesOf("a playlist that does not loop" + of, with("uri-list-loop", "0"), "");
    // The parser reads a number there and leaves a word unread.
    SourcesOf("a loop that is no number" + of, with("uri-list-loop", "true"), "");
    SourcesOf("smart recording" + of, with("smart-record", "1"), "smart recording");
    SourcesOf("smart recording of another kind" + of, with("smart-record", "2"), "smart recording");
    SourcesOf("no smart recording" + of, with("smart-record", "0"), "");
    for (const int flip : {0, 2, 4, 6})
      SourcesOf("the flip " + std::to_string(flip) + of, with("camera-input-flip", std::to_string(flip)), "");
    for (const int flip : {1, 3, 5, 7})
      SourcesOf(
          "the correction " + std::to_string(flip) + of,
          with("camera-input-flip", std::to_string(flip)),
          "the camera correction " + std::to_string(flip) + " of a source");
    SourcesOf(
        "the same key with underscores, a correction" + of,
        with("camera_input_flip", "5"),
        "the camera correction 5 of a source");
  }
  // A dewarper is a source's by the number in its section's name.
  SourcesOf("the first camera's dewarper", Cameras("dewarper0: {enable: 1}\n"), "a dewarper");
  SourcesOf("the second camera's dewarper", Cameras("dewarper1: {enable: 1}\n"), "a dewarper");
  SourcesOf("a dewarper that is off", Cameras("dewarper0: {enable: 0}\ndewarper1: {enable: 0}\n"), "");
  // Each camera's dewarper is its own: one that is on beside one that is off, either way round.
  SourcesOf(
      "the first camera's dewarper on and the second's off",
      Cameras("dewarper0: {enable: 1}\ndewarper1: {enable: 0}\n"),
      "a dewarper");
  SourcesOf(
      "the first camera's dewarper off and the second's on",
      Cameras("dewarper0: {enable: 0}\ndewarper1: {enable: 1}\n"),
      "a dewarper");
  SourcesOf("a dewarper of no camera", Cameras("dewarper2: {enable: 1}\n"), "");
  // Only a section whose name begins with the word is a dewarper's, whatever number stands where a
  // dewarper's would.
  SourcesOf("a section of another name with a camera's number there", Cameras("sections0: {enable: 1}\n"), "");
  // The number in a dewarper's name is what the application's parser makes of the name's rest: the number
  // it begins with, of any length.
  SourcesOf("the first camera's dewarper, by four digits", Cameras("dewarper0000: {enable: 1}\n"), "a dewarper");
  SourcesOf("the second camera's, by a number and a letter", Cameras("dewarper1x: {enable: 1}\n"), "a dewarper");
  SourcesOf("no camera's, by a number and a letter", Cameras("dewarper2x: {enable: 1}\n"), "");
  // A rest that begins with no number ends the application's own parse of the document (its std::stoi
  // throws), so the two readings are not compared: the start-up's reads nothing of such a section.
  Expect(
      asking::SourcesRefusedIn(Cameras("dewarper: {enable: 1}\n")).ok(),
      "a dewarper's section with no number: the start-up's reading says nothing");
  Expect(
      asking::SourcesRefusedIn(Cameras("dewarperx: {enable: 1}\n")).ok(),
      "a dewarper named by a letter: the start-up's reading says nothing");
  // A third source that is switched off is no camera of the launch, whatever it names.
  SourcesOf(
      "a third source that is off, with a correction that is none",
      Cameras("source2: {enable: 0, type: 3, num-sources: 1, source-id: 2, camera-input-flip: 3}\n"),
      "");
  // The first camera is asked first, and of a camera the loop first.
  SourcesOf(
      "the first camera's refusal is said", Cameras("dewarper0: {enable: 1}\ntests: {file-loop: 0}\n"), "a dewarper");
  {
    YAML::Node pipeline = Cameras();
    pipeline["source0"]["camera-input-flip"] = 1;
    pipeline["source1"]["smart-record"] = 1;
    SourcesOf(
        "a correction of the first camera before the second's recording",
        pipeline,
        "the camera correction 1 of a source");
    pipeline["source1"]["uri-list-loop"] = 1;
    SourcesOf("and still, where the second loops", pipeline, "the camera correction 1 of a source");
    pipeline["tests"]["file-loop"] = 1;
    SourcesOf("a launch that loops is said of the first camera", pipeline, "a recording that plays in a loop");
  }
  // How many sources: the sections that are on.
  SourcesOf(
      "a third source",
      Cameras("source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/third.mp4'}\n"),
      "a launch of 3 sources");
  SourcesOf(
      "a third source that is off",
      Cameras("source2: {enable: 0, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/third.mp4'}\n"),
      "");
  {
    YAML::Node pipeline = Cameras();
    pipeline["source1"]["enable"] = 0;
    SourcesOf("one camera", pipeline, "a launch of 1 sources");
    pipeline["source0"]["enable"] = 0;
    SourcesOf("no camera", pipeline, "a launch of 0 sources");
  }
  // A section that is off leaves what it named in the place the next section is read into: the parser's
  // own way with a source that is off, which the start-up's reading follows.
  SourcesOf(
      "what a source that is off named is the next one's",
      YAML::Load(
          "application: {enable-perf-measurement: 0}\n"
          "source0: {enable: 0, type: 3, num-sources: 1, source-id: 0, smart-record: 1}\n"
          "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, uri: 'file:///tmp/left.mp4'}\n"
          "source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/right.mp4'}\n"),
      "smart recording");
  SourcesOf(
      "and not where the next one names it again",
      YAML::Load(
          "application: {enable-perf-measurement: 0}\n"
          "source0: {enable: 0, type: 3, num-sources: 1, source-id: 0, smart-record: 1}\n"
          "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, smart-record: 0, uri: 'file:///tmp/left.mp4'}\n"
          "source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/right.mp4'}\n"),
      "");
  Expect(asking::SourcesRefusedIn(YAML::Node()).ok(), "no pipeline: nothing to ask");
  {
    const YAML::Node none = YAML::Load("{}");
    Expect(asking::SourcesRefusedIn(none["pipeline"]).ok(), "a document without a pipeline: nothing to ask");
    Expect(asking::SourcesRefusedIn(YAML::Load("5")).ok(), "a pipeline that is a number: nothing to ask");
  }
  // Shapes that are no section: the start-up's reading reads nothing of them. The application's parser is
  // not asked here: what it makes of such a document is its own to say, behind the claim.
  for (const auto& [what, more] : std::vector<std::pair<std::string, std::string>>{
           {"a source's section that is a number", "source9: 5\n"},
           {"a source's section that is a list", "source9: [1, 2]\n"},
           {"a key of a source's section that is a list", "source9:\n  ? [a, b]\n  : 1\n"},
           {"a dewarper's section that is a number", "dewarper0: 5\n"},
           {"a dewarper's section that is a list", "dewarper0: [1]\n"},
           {"a dewarper of a camera past every place", "dewarper999999: {enable: 1}\n"},
           {"a dewarper of a camera below nought", "dewarper-1: {enable: 1}\n"},
           {"tests that is a number", "tests: 5\n"},
           {"tests that is a list", "tests: [1]\n"}}) {
    const absl::Status said = asking::SourcesRefusedIn(Cameras(more));
    Expect(said.ok(), what + ": the start-up's reading says nothing: " + Said(said));
  }
}

// One tracker's section: the builder's answer for the application's parse of it and the start-up's
// reading of it, with the detector on beside it, are one answer, and it is `expected`.
void TrackerOf(const std::string& what, const std::string& section, const std::string& expected) {
  const YAML::Node pipeline = YAML::Load("primary-gie: {enable: 1}\ntracker: " + section + "\n");
  NvDsTrackerConfig parsed{};
  absl::Status applications = absl::OkStatus();
  if (!parse_tracker_yaml(&parsed, pipeline["tracker"], "/tmp"))
    applications = absl::InternalError("the application's parser did not take the section");
  else if (parsed.enable)
    applications = amd::TrackerRefused(parsed);
  const absl::Status startups = asking::TrackerRefusedIn(pipeline);
  Expect(
      applications.code() == startups.code() && applications.message() == startups.message(),
      what + ": the start-up's reading says what the builder says of the application's parse: " + Said(startups) +
          " | " + Said(applications));
  Expect(
      expected.empty() ? startups.ok() : Said(startups) == Tracker(expected),
      what + ": " + (expected.empty() ? std::string("built") : expected) + ", and it says " + Said(startups));
}

void TheTracker() {
  const std::string appearance = "appearance reassociation (reid-enable)";
  TrackerOf("a tracker", "{enable: 1}", "");
  TrackerOf("appearance reassociation as 1", "{enable: 1, reid-enable: 1}", appearance);
  TrackerOf("as true", "{enable: 1, reid-enable: true}", appearance);
  TrackerOf("as 0", "{enable: 1, reid-enable: 0}", "");
  TrackerOf("as false", "{enable: 1, reid-enable: false}", "");
  TrackerOf(
      "an input handed over as a tensor",
      "{enable: 1, input-tensor-meta: 1}",
      "a tracker that is handed its input as a tensor (input-tensor-meta)");
  TrackerOf("no such input", "{enable: 1, input-tensor-meta: 0}", "");
  TrackerOf("sub-batches", "{enable: 1, sub-batches: '0,1;2,3'}", "tracking in sub-batches (sub-batches)");
  TrackerOf("no sub-batches", "{enable: 1, sub-batches: ''}", "");
  TrackerOf("the first of two is said", "{enable: 1, sub-batches: '0;1', reid-enable: 1}", appearance);
  // A tracker that is off is not built, whatever it names; and one whose section has no switch is off.
  TrackerOf("a tracker that is off", "{enable: 0, reid-enable: 1, input-tensor-meta: 1}", "");
  TrackerOf("a tracker's section with no switch", "{reid-enable: 1, input-tensor-meta: 1}", "");
  // Tracking without the detector is the builder's side's own line (Graph.cpp), said before the rules.
  const std::string without = Tracker("tracking without the detector");
  Expect(
      Said(asking::TrackerRefusedIn(YAML::Load("tracker: {enable: 1}\n"))) == without,
      "a tracker and no detector's section");
  Expect(
      Said(asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1, reid-enable: 1}\n"))) ==
          without,
      "a tracker and a detector that is off, said before the tracker's own");
  Expect(
      asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 0}\n")).ok(),
      "neither: nothing to build");
  Expect(asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 1}\n")).ok(), "no tracker's section");
  // A graph that tracks a recording's detections has no detector and needs none: the builder reads the
  // recording there (ReplayTracker.h). The tracker's own rule is asked of it as of any tracker.
  Expect(
      asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1}\n"), true).ok(),
      "a tracker of a recording's detections beside a detector that is off");
  Expect(asking::TrackerRefusedIn(YAML::Load("tracker: {enable: 1}\n"), true).ok(), "and beside no detector's section");
  Expect(
      Said(
          asking::TrackerRefusedIn(
              YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1, reid-enable: 1}\n"), true)) ==
          Tracker(appearance),
      "the tracker of a recording's detections is asked its own rule");
  Expect(
      asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 0, reid-enable: 1}\n"), true)
          .ok(),
      "and nothing where it is off");
  // What is no pipeline and no section; and a switch that is null, which is off as model preparation reads
  // it (the application's parser does not take such a section, so the two readings are not compared).
  {
    const YAML::Node none = YAML::Load("{}");
    Expect(asking::TrackerRefusedIn(none["pipeline"]).ok(), "a document without a pipeline: nothing to build");
    Expect(asking::TrackerRefusedIn(YAML::Load("5")).ok(), "a pipeline that is a number: nothing to build");
    Expect(
        asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 1}\ntracker: 5\n")).ok(),
        "a tracker's section that is a number is no tracker");
    Expect(
        Said(asking::TrackerRefusedIn(YAML::Load("primary-gie: 5\ntracker: {enable: 1}\n"))) == without,
        "a detector's section that is a number is no detector");
    Expect(
        asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 1}\ntracker: {enable: ~, reid-enable: 1}\n")).ok(),
        "a tracker whose switch is null is off");
    Expect(
        Said(asking::TrackerRefusedIn(YAML::Load("primary-gie: {enable: ~}\ntracker: {enable: 1}\n"))) == without,
        "a detector whose switch is null is off");
  }
}

// A context whose configurator has loaded the baseline and the game `name`, as the application loads one.
std::shared_ptr<HmApp> Context(const std::string& name) {
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cout << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  return context;
}

// The pipelines of a resolved launch, and their names.
std::vector<amd::LaunchPipeline> Pipelines(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const std::string& what) {
  const std::string before = YAML::Dump(launch.configuration.values);
  auto made = asking::PipelinesOf(launch.configuration.values, line);
  Expect(made.ok(), what + ": the pipelines are made: " + made.status().ToString());
  Expect(YAML::Dump(launch.configuration.values) == before, what + ": the launch's document is not written");
  return made.ok() ? *made : std::vector<amd::LaunchPipeline>();
}

void TheShaping(const fs::path& configs) {
  const std::string own = "the launch's own graph", pass = "a pass of a mask of a selected time";
  // A document of the test's own. A section is switched by its type: a source that is the recorded cameras'
  // is on and another is off; a sink is on where the line names its type; a section without a type is left as
  // it is; a line that names no sink leaves every sink as it is; and no stitcher's section is made.
  {
    const std::string cameras = std::to_string(static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE));
    const std::string discards = std::to_string(static_cast<int>(NV_DS_SINK_FAKE));
    const YAML::Node document = YAML::Load(
        "stitching: {rink_mask_frame_time: auto}\npipeline:\n  source0: {enable: 0, type: " + cameras +
        "}\n  source1: {enable: 1, type: 99}\n  source2: {enable: 1}\n  sink0: {enable: 0, type: " + discards +
        "}\n  sink1: {enable: 1, type: 98}\n  sink2: {enable: 1}\n");
    const auto switches = [](const YAML::Node& graph) {
      std::string all;
      for (const char* name : {"source0", "source1", "source2", "sink0", "sink1", "sink2"})
        all += Switch(graph, name) + " ";
      return all + (graph["hmstitcher"].IsDefined() ? "stitcher" : "no stitcher");
    };
    const auto named = asking::PipelinesOf(document, Program());
    Expect(named.ok() && named->size() == 1, "the test's document is shaped: " + named.status().ToString());
    if (named.ok() && named->size() == 1)
      Expect(
          switches((*named)[0].pipeline) == "1 0 1 1 0 1 no stitcher",
          "a line that names the sink that discards: " + switches((*named)[0].pipeline));
    const auto unnamed = asking::PipelinesOf(document, Program({}));
    Expect(unnamed.ok() && unnamed->size() == 1, "and on a line that names no sink: " + unnamed.status().ToString());
    if (unnamed.ok() && unnamed->size() == 1)
      Expect(
          switches((*unnamed)[0].pipeline) == "1 0 1 0 1 1 no stitcher",
          "a line that names no sink leaves the sinks as they are: " + switches((*unnamed)[0].pipeline));
    // A pipeline that is no map, a mask's time that does not read where a mask is made, and not where none is.
    Expect(
        Said(asking::PipelinesOf(YAML::Load("pipeline: 5\n"), Program()).status()) ==
            "The launch's settings hold no pipeline",
        "a pipeline that is no map");
    Expect(
        Said(asking::PipelinesOf(YAML::Load("{}"), Program()).status()) == "The launch's settings hold no pipeline",
        "a document without a pipeline");
    const YAML::Node untimed = YAML::Load("stitching: {rink_mask_frame_time: soon}\npipeline: {sink0: {enable: 1}}\n");
    Expect(!asking::PipelinesOf(untimed, Program()).ok(), "a mask's time that does not read, where a mask is made");
    Expect(asking::PipelinesOf(untimed, Panorama()).ok(), "and where none is made it is not read");
    // A section's type that is no number is no document the shaping reads.
    const auto untyped = asking::PipelinesOf(
        YAML::Load("stitching: {rink_mask_frame_time: auto}\npipeline: {sink0: {enable: 1, type: word}}\n"), Program());
    Expect(
        !untyped.ok() && untyped.status().message().rfind("The launch's pipeline does not read: ", 0) == 0,
        "a sink's type that is a word: " + Said(untyped.status()));
  }
  // The stitching benchmark's line is shaped by the application's own function for it: the cameras, the
  // stitcher and one sink that discards, whatever the document's sinks are, and nothing that loops; the
  // panorama's line leaves the sinks as their types say.
  {
    const std::string cameras = std::to_string(static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE));
    const std::string discards = std::to_string(static_cast<int>(NV_DS_SINK_FAKE));
    const YAML::Node document = YAML::Load(
        "stitching: {rink_mask_frame_time: auto}\npipeline:\n  source0: {enable: 0, type: " + cameras +
        "}\n  sink0: {enable: 0, type: 98}\n  sink1: {enable: 0, type: " + discards +
        "}\n  hmstitcher: {enable: 0}\n  tests: {file-loop: 1, pipeline-recreate-sec: 5}\n");
    const auto shaped = [&](bool benchmark) {
      amd::CalibratingLine line = Panorama();
      line.benchmark = benchmark;
      const auto made = asking::PipelinesOf(document, line);
      if (!made.ok() || made->size() != 1)
        return "not one pipeline: " + made.status().ToString();
      const YAML::Node& graph = made->front().pipeline;
      return Switch(graph, "source0") + " " + Switch(graph, "sink0") + " " + Switch(graph, "sink1") + " loop " +
          graph["tests"]["file-loop"].as<std::string>() + " timer " +
          graph["tests"]["pipeline-recreate-sec"].as<std::string>();
    };
    Expect(shaped(false) == "1 0 1 loop 1 timer 5", "the panorama's line, by its sinks' types: " + shaped(false));
    Expect(
        shaped(true) == "1 1 0 loop 0 timer 0", "the stitching benchmark's line, by its own shaping: " + shaped(true));
    // The detection benchmark's line is shaped by the application's own function for it, which is the stitching
    // benchmark's and the detector on every frame: the same cameras, sink and timer, and a detector that the
    // stitching benchmark's line switches off.
    const YAML::Node detecting = YAML::Load(
        "stitching: {rink_mask_frame_time: auto}\npipeline:\n  source0: {enable: 0, type: " + cameras +
        "}\n  sink0: {enable: 0, type: 98}\n  sink1: {enable: 0, type: " + discards +
        "}\n  hmstitcher: {enable: 0}\n  primary-gie: {enable: 0, interval: 4}\n"
        "  tests: {file-loop: 1, pipeline-recreate-sec: 5}\n");
    const auto benchmarked = [&](bool detection) {
      amd::CalibratingLine line = Panorama();
      line.benchmark = true;
      line.detection = detection;
      const auto made = asking::PipelinesOf(detecting, line);
      if (!made.ok() || made->size() != 1)
        return "not one pipeline: " + made.status().ToString();
      const YAML::Node& graph = made->front().pipeline;
      return Switch(graph, "source0") + " " + Switch(graph, "sink0") + " " + Switch(graph, "sink1") + " detector " +
          Switch(graph, "primary-gie") + " every " + graph["primary-gie"]["interval"].as<std::string>() + " timer " +
          graph["tests"]["pipeline-recreate-sec"].as<std::string>();
    };
    Expect(
        benchmarked(false) == "1 1 0 detector 0 every 4 timer 0",
        "the stitching benchmark's line switches the detector off: " + benchmarked(false));
    Expect(
        benchmarked(true) == "1 1 0 detector 1 every 0 timer 0",
        "the detection benchmark's line, by its own shaping: " + benchmarked(true));
    // What the start-up asks of a benchmark's sinks and of its timer it asks of the pipeline as the stitching
    // benchmark's function leaves it, for either benchmark: the detection benchmark's function leaves the
    // sinks and the tests' section as that one does.
    {
      YAML::Node stitching = YAML::Clone(detecting["pipeline"]), detection = YAML::Clone(detecting["pipeline"]);
      hm::pipeline_internal::configure_stitching_benchmark_pipeline(stitching);
      hm::pipeline_internal::configure_detection_benchmark_pipeline(detection);
      for (const char* section : {"sink0", "sink1", "tests", "source0", "hmstitcher"})
        Expect(
            YAML::Dump(stitching[section]) == YAML::Dump(detection[section]),
            std::string("the detection benchmark's shaping leaves ") + section + " as the stitching benchmark's does");
      Expect(
          YAML::Dump(stitching["primary-gie"]) != YAML::Dump(detection["primary-gie"]),
          "and differs from it in the detector's section");
    }
  }
  // A recording's replay, as the application shapes the graph once it has opened the recording: on
  // Program's line the detector's section is off, and the tracker's too where the recording's tracks are
  // replayed; where its detections are, the graph tracks them. A section the document does not have is
  // made, as the application makes it. The panorama's line replays nothing, and neither does a mode that
  // is off or a selection that does not read.
  {
    const std::string both = "{primary-gie: {enable: 1}, tracker: {enable: 1}}";
    const std::string detections = "{mode: detections, database: a.db, run_id: ''}";
    const std::string tracks = "{mode: tracks, database: a.db, run_id: run}";
    const auto shaped = [](const std::string& reuse, const std::string& sections, const amd::CalibratingLine& line) {
      const auto made = asking::PipelinesOf(
          YAML::Load(
              "stitching: {rink_mask_frame_time: auto}\ntelemetry: {reuse: " + reuse + "}\npipeline: " + sections +
              "\n"),
          line);
      if (!made.ok() || made->size() != 1)
        return "not one pipeline: " + made.status().ToString();
      const amd::LaunchPipeline& graph = made->front();
      const auto section = [&](const char* name) {
        return graph.pipeline[name].IsDefined() ? Switch(graph.pipeline, name) : std::string("no section");
      };
      return section("primary-gie") + " " + section("tracker") +
          (graph.tracks_a_recording ? ", tracks a recording" : "");
    };
    Expect(
        shaped(detections, both, Program()) == "0 1, tracks a recording",
        "a replay of detections: the detector is off and the tracker tracks the recording: " +
            shaped(detections, both, Program()));
    Expect(
        shaped(tracks, both, Program()) == "0 0",
        "a replay of tracks: the detector and the tracker are off: " + shaped(tracks, both, Program()));
    Expect(
        shaped("{mode: 'off', database: '', run_id: ''}", both, Program()) == "1 1",
        "a mode that is off shapes nothing: " + shaped("{mode: 'off', database: '', run_id: ''}", both, Program()));
    Expect(
        shaped("{mode: sometimes, database: a.db, run_id: ''}", both, Program()) == "1 1",
        "a mode that is none shapes nothing");
    Expect(
        shaped("{mode: detections}", both, Program()) == "1 1",
        "a selection without its database shapes nothing: " + shaped("{mode: detections}", both, Program()));
    Expect(
        shaped("{mode: tracks, database: '', run_id: run}", both, Program()) == "1 1",
        "a run named with no database shapes nothing");
    Expect(
        shaped(detections, "{sink0: {enable: 1}}", Program()) == "0 no section, tracks a recording",
        "a detector's section the document does not have is made, off, and no tracker's: " +
            shaped(detections, "{sink0: {enable: 1}}", Program()));
    Expect(
        shaped(tracks, "{sink0: {enable: 1}}", Program()) == "0 0",
        "and the tracker's too for a replay of tracks: " + shaped(tracks, "{sink0: {enable: 1}}", Program()));
    // The panorama's line: the application replays nothing on it, and its stages are off by the stage's
    // own shaping.
    Expect(
        shaped(detections, both, Panorama()) == "0 0",
        "the panorama's line replays nothing: " + shaped(detections, both, Panorama()));
    Expect(shaped(detections, both, Panorama(true)) == "0 0", "with its mask neither");
    // A detector's section that is a number cannot be switched: no document the shaping reads, as the
    // application's own statement does not write it.
    const auto number = asking::PipelinesOf(
        YAML::Load(
            "stitching: {rink_mask_frame_time: auto}\ntelemetry: {reuse: " + detections +
            "}\npipeline: {primary-gie: 5}\n"),
        Program());
    Expect(
        !number.ok() && number.status().message().rfind("The launch's pipeline does not read: ", 0) == 0,
        "a detector's section that is a number, under a replay: " + Said(number.status()));
    // The pass of a mask of a selected time, which a launch that replays never makes (the application
    // refuses a replay on a launch that calibrates): it tracks nothing.
    const auto passes = asking::PipelinesOf(
        YAML::Load(
            "stitching: {rink_mask_frame_time: '-00:00:01'}\ntelemetry: {reuse: " + detections +
            "}\npipeline: " + both + "\n"),
        Program());
    Expect(passes.ok() && passes->size() == 2, "a replay beside a mask of a selected time: " + Said(passes.status()));
    if (passes.ok() && passes->size() == 2)
      Expect(
          passes->front().tracks_a_recording && !passes->back().tracks_a_recording &&
              Switch(passes->back().pipeline, "primary-gie") == "0" &&
              Switch(passes->back().pipeline, "tracker") == "0",
          "the pass has no detector and no tracker, and tracks nothing");
  }
  const auto timed = amd::ResolveProgramLaunch(Launch("game"));
  const auto first = amd::ResolveProgramLaunch(Launch("game", {"stitching.rink_mask_frame_time=auto"}));
  Expect(
      timed.ok() && first.ok(), "the test's game resolves: " + timed.status().ToString() + first.status().ToString());
  if (!timed.ok() || !first.ok())
    return;

  // Program into the sink that discards, the baseline's mask of a selected time.
  {
    const auto made = Pipelines(*timed, Program(), "Program into the sink that discards");
    Expect(made.size() == 2 && made[0].what == own && made[1].what == pass, "its own graph and a pass");
    if (made.size() == 2) {
      const YAML::Node graph = made[0].pipeline, prepared = made[1].pipeline;
      Expect(Switch(graph, "source0") == "1" && Switch(graph, "source1") == "1", "the two cameras are on");
      for (const char* other : {"source2", "source7", "source8"})
        Expect(Switch(graph, other) == "0", std::string(other) + " is off");
      for (const auto& entry : graph) {
        const std::string name = entry.first.as<std::string>();
        if (name.rfind("sink", 0) == 0)
          Expect(
              Switch(graph, name) == (entry.second["type"].as<int>() == NV_DS_SINK_FAKE ? "1" : "0"),
              name + " is on where it discards: " + Switch(graph, name));
      }
      Expect(Switch(graph, "hmstitcher") == "1", "the stitcher is in the graph");
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(graph, stage) == "1", std::string("Program's ") + stage + " is on: " + Switch(graph, stage));
      // The pass, as the application's own shaping leaves it: the cameras, the stitcher and one sink.
      Expect(Switch(prepared, "source0") == "1" && Switch(prepared, "source1") == "1", "the pass has the cameras");
      Expect(Switch(prepared, "hmstitcher") == "1", "and the stitcher");
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(prepared, stage) == "0", std::string("the pass has no ") + stage);
      int sinks = 0;
      for (const auto& entry : prepared)
        if (entry.first.as<std::string>().rfind("sink", 0) == 0 &&
            Switch(prepared, entry.first.as<std::string>()) == "1")
          ++sinks;
      Expect(sinks == 1 && prepared["sink0"]["type"].as<int>() == NV_DS_SINK_FAKE, "and one sink, which discards");
      Expect(
          prepared["hmstitcher"]["private-properties"]["mask-preparation"].as<int>() == 1,
          "the pass is marked as the application marks it");
    }
  }
  // A first-frame mask: the launch's own graph calibrates, and no pass is made.
  Expect(Pipelines(*first, Program(), "a first-frame mask").size() == 1, "a first-frame mask makes no pass");
  // The panorama alone: Program's stages are off in its own graph; a pass only where it makes the mask.
  {
    const auto made = Pipelines(*timed, Panorama(), "the panorama alone");
    Expect(made.size() == 1, "the panorama alone makes no mask and no pass");
    if (!made.empty()) {
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(made[0].pipeline, stage) == "0", std::string("the panorama alone has no ") + stage);
      Expect(
          Switch(made[0].pipeline, "source0") == "1" && Switch(made[0].pipeline, "hmstitcher") == "1",
          "it has the cameras and the stitcher");
      Expect(
          made[0].pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 0,
          "and makes no mask");
    }
    const auto masked = Pipelines(*timed, Panorama(true), "the panorama with its mask");
    Expect(masked.size() == 2, "the panorama with a mask of a selected time makes a pass");
    if (!masked.empty())
      Expect(
          masked[0].pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 1,
          "its own graph makes the mask");
    Expect(
        Pipelines(*first, Panorama(true), "the panorama with a first-frame mask").size() == 1,
        "and none where the mask is of the first frame");
  }
  // Into archives: the sinks of the line's types, and the pass still has its one sink that discards.
  {
    const std::set<std::string> archives{"ENCODE_FILE", "ENCODE_STITCHED_FILE"};
    const auto made = Pipelines(*timed, Program(archives), "Program into archives");
    Expect(made.size() == 2, "Program into archives with a mask of a selected time makes a pass");
    if (made.size() == 2) {
      int on = 0;
      for (const auto& entry : made[0].pipeline) {
        const std::string name = entry.first.as<std::string>();
        if (name.rfind("sink", 0) != 0)
          continue;
        const int type = entry.second["type"].as<int>();
        const bool archive = type == NV_DS_SINK_ENCODE_FILE || type == NV_DS_SINK_ENCODE_STITCHED_FILE;
        Expect(Switch(made[0].pipeline, name) == (archive ? "1" : "0"), name + " is on where it is one of the two");
        on += archive;
      }
      Expect(on >= 2, "both archives have a section: " + std::to_string(on));
      Expect(Switch(made[1].pipeline, "sink0") == "1", "the pass discards");
    }
    // The pass of a line into archives whose recorded sound is on, as an exported job's is: every sink but
    // the one that discards is off in the pass, and every section of the sound, by the application's own
    // shaping (configure_rink_mask_preparation_pipeline, down to use_only_fake_sink).
    const auto sounding = amd::ResolveProgramLaunch(Launch("game", {"pipeline.hmaudio.enable=1"}));
    Expect(sounding.ok(), "the game resolves with the recorded sound on: " + sounding.status().ToString());
    if (sounding.ok()) {
      const auto heard = Pipelines(*sounding, Program(archives), "Program into archives with the recorded sound");
      Expect(heard.size() == 2, "it makes a pass");
      if (heard.size() == 2) {
        int sinks_on = 0, sounds = 0, sounds_on = 0;
        for (const auto& entry : heard[0].pipeline) {
          const std::string name = entry.first.as<std::string>();
          sinks_on += name.rfind("sink", 0) == 0 && Switch(heard[0].pipeline, name) == "1";
          sounds_on += name.rfind("hmaudio", 0) == 0 && Switch(heard[0].pipeline, name) == "1";
        }
        Expect(
            sinks_on >= 2 && sounds_on >= 1,
            "the line's own graph has its archives and its sound on: " + std::to_string(sinks_on) + ", " +
                std::to_string(sounds_on));
        for (const auto& entry : heard[1].pipeline) {
          const std::string name = entry.first.as<std::string>();
          if (name.rfind("sink", 0) == 0 && name != "sink0")
            Expect(
                Switch(heard[1].pipeline, name) == "0",
                "the pass has " + name + " off: " + Switch(heard[1].pipeline, name));
          if (name.rfind("hmaudio", 0) == 0) {
            ++sounds;
            Expect(
                Switch(heard[1].pipeline, name) == "0",
                "the pass has " + name + " off: " + Switch(heard[1].pipeline, name));
          }
        }
        Expect(Switch(heard[1].pipeline, "sink0") == "1", "and its one sink discards");
        Expect(sounds >= 1, "the pass's pipeline has a section of the sound to hold: " + std::to_string(sounds));
      }
    }
  }
  // What is no line and no document.
  {
    const auto unknown = asking::PipelinesOf(timed->configuration.values, Program({"FAKE", "NO-SUCH-SINK"}));
    Expect(
        !unknown.ok() && unknown.status().message() == "The line's sink NO-SUCH-SINK is no sink type's name",
        "a sink that is no type's name: " + unknown.status().ToString());
    const auto none = asking::PipelinesOf(YAML::Load("stitching: {rink_mask_frame_time: auto}\n"), Program());
    Expect(
        !none.ok() && none.status().message() == "The launch's settings hold no pipeline",
        "a document without a pipeline: " + none.status().ToString());
  }
  // Held to the configurator: its own switch of a line's sources and sinks, on the same pipeline.
  for (const std::set<std::string>& sinks :
       {std::set<std::string>{"FAKE"}, std::set<std::string>{"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"}}) {
    std::string named;
    std::set<NvDsSinkType> types;
    for (const std::string& name : sinks) {
      named += (named.empty() ? "" : ",") + name;
      types.insert(*hm::sink_type_from_string(name));
    }
    const auto context = Context("game");
    YAML::Node theirs = context->configurator().config();
    theirs["pipeline"] = YAML::Clone(first->configuration.values["pipeline"]);
    context->configurator().enable_sections(
        "source", "type", std::set<NvDsSourceType>{NV_DS_SOURCE_URI_MULTIPLE}, /*disable_others=*/true, "source-id");
    context->configurator().enable_sections("sink", "type", types, /*disable_others=*/true, "sink-id");
    const auto made = Pipelines(*first, Program(sinks), "the configurator's switch (" + named + ")");
    if (made.empty())
      continue;
    int sections = 0;
    for (const auto& entry : theirs["pipeline"]) {
      const std::string name = entry.first.as<std::string>();
      if (name.rfind("source", 0) != 0 && name.rfind("sink", 0) != 0)
        continue;
      ++sections;
      Expect(
          Switch(theirs["pipeline"], name) == Switch(made[0].pipeline, name),
          named + ": " + name + " is switched as the configurator switches it: " + Switch(made[0].pipeline, name) +
              " | " + Switch(theirs["pipeline"], name));
    }
    Expect(sections >= 10, "the structural file's sources and sinks were compared: " + std::to_string(sections));
  }
  (void)configs;
}

// What the sides refuse of a resolved launch, each asked of the launch's own graph and of a pass.
void TheSides(const fs::path& configs, const fs::path& root) {
  const std::string own = "the launch's own graph", pass = "a pass of a mask of a selected time";
  const std::string claimed = "what an AMD side refuses once the game is claimed (";
  // What the whole question says of a launch with `options`, on `line`; nothing below the root is written.
  const auto asked = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const std::string before = Listing(root);
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    std::optional<std::string> said = launch.ok() ? asking::CalibratingLaunchNotOpened(*launch, line, configs)
                                                  : std::optional<std::string>(launch.status().ToString());
    Expect(Listing(root) == before, "the question writes nothing (" + (options.empty() ? "" : options.front()) + ")");
    return said;
  };
  const auto side = [&](const std::string& which, const std::string& words) { return claimed + which + "): " + words; };

  // The launcher's own test line, on a game that names none of it: opened on each line.
  const std::vector<std::string> test_line{
      "stitching.control_point_matcher=akaze-hamming",
      "stitching.control_point_filtering.epipolar_ransac=true",
      "stitching.control_point_filtering.homography_consistency=true",
      "pipeline.hmstitcher.calibration-frame-count=1",
      "stitching.max_output_width=2048",
      "stitching.rink_mask_frame_time=-00:00:01",
      "telemetry.enabled=0",
      "pipeline.hmplaycropper.show-scoreboard=0",
      "pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml"};
  for (const auto& line : {Program(), Panorama(), Panorama(true), Program({"ENCODE_FILE"})})
    Expect(!asked(test_line, line), "the AMD launcher's test line is opened: " + Said(asked(test_line, line)));
  Expect(!asked({}, Program()), "and a line that names nothing: " + Said(asked({}, Program())));
  // THE LINES THE VIEW EDIT'S AND THE PROMPTS' CASES PLAY ON A CARD (unit 30g's second part), each with the
  // options its case writes, in the line's order, and with its sinks, asked as of a launch the start-up
  // sees calibrate: a launch that frames a saved view again is one, and so is a calibration under its
  // prompts. The closed table and the desktop's window's table (unit 30i) hold every key at a value both
  // take, and no parser of the application's refuses one: none of these lines is a refused launch for what
  // it names.
  {
    const auto calibrating = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      return launch.ok()
          ? Said(
                asking::OfALaunch(
                    *launch,
                    "CalibratingLaunchNotOpened",
                    [&] { return amd::CalibratingLaunchNotOpened(*launch, line, configs, /*calibrates=*/true); }))
          : "unresolved: " + launch.status().ToString();
    };
    const auto with = [](std::vector<std::string> options, const std::vector<std::string>& more) {
      options.insert(options.end(), more.begin(), more.end());
      return options;
    };
    const auto row = [&](const std::string& said, const std::string& expected, const std::string& what) {
      Expect(said == expected, what + ": " + said);
    };
    const std::string detector = "pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml";
    const std::string sound = "pipeline.hmaudio.alsa-dest-device=hstream_null";
    const std::vector<std::string> records{"telemetry.enabled=1", "hstream_ui.job.capture_telemetry=true"};
    // The line a staged request is played by (AmdViewEditCases.py, view_line), under outputs.
    const std::vector<std::string> view_line{
        "telemetry.enabled=0", "pipeline.hmplaycropper.show-scoreboard=0", detector, sound};
    // The base's line at another width with a mask of the first frame (base_line), under outputs.
    const std::vector<std::string> base_line{
        "stitching.control_point_matcher=akaze-hamming",
        "pipeline.hmstitcher.calibration-frame-count=1",
        "stitching.max_output_width=1536",
        "stitching.rink_mask_frame_time=auto",
        "telemetry.enabled=0",
        "pipeline.hmplaycropper.show-scoreboard=0",
        detector,
        "stitching.calibration_frame_count=1"};
    // The launcher's test line as the prompts' cases write it (Case.line).
    const std::vector<std::string> desk_line = with(test_line, {"stitching.calibration_frame_count=1"});
    const amd::CalibratingLine outputs = Program({"ENCODE_FILE", "ENCODE_STITCHED_FILE", "RENDER"});
    amd::CalibratingLine monitor = Panorama(true);
    monitor.sinks = {"RENDER"};
    const struct {
      const char* cases;
      std::vector<std::string> options;
      amd::CalibratingLine line;
    } played[] = {
        {"view_saved_outputs and view_saved_managed", view_line, outputs},
        {"view_own_managed_recording", with(with(base_line, records), {sound}), outputs},
        {"monitor_own_graph", with(desk_line, {"stitching.rink_mask_frame_time=auto", sound}), monitor},
        {"desk_telemetry_managed", with(desk_line, records), Program()},
        {"desk_managed", with(desk_line, {sound}), Program({"RENDER", "ENCODE_FILE"})},
        {"desk_managed_recording", with(with(desk_line, {sound}), records), Program({"RENDER", "ENCODE_FILE"})},
    };
    for (const auto& line : played)
      row(calibrating(line.options, line.line),
          "nothing",
          std::string("the line of ") + line.cases + " names what both tables open and no parser refuses");
    // The same question refuses such a line for one key more, so the rows above are no empty ones.
    row(calibrating(with(view_line, {"pipeline.hmaudio.enable=0"}), outputs),
        "a constant of the desktop's lines at another value: the launch's options or overlay name "
        "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
        "and with the sound switched off beside them the window's constant answers");
  }
  {
    auto with_reference = test_line;
    with_reference.push_back("stitching.stitch_frame_time=00:00:30");
    Expect(!asked(with_reference, Program()), "and with the reference: " + Said(asked(with_reference, Program())));
    // The playback's rule refuses that line, by its first such key; this one's table opens it.
    const auto launch = amd::ResolveProgramLaunch(Launch("game", test_line));
    Expect(
        launch.ok() && amd::LaunchNamesTheCalibration(*launch).has_value() &&
            !asking::CalibratingLineNamesMore(*launch),
        "the playback's rule refuses the test line and the table opens it");
  }
  // A setting of the calibration that the table does not open.
  Expect(
      Said(asked({"stitching.mapping_backend=nona"}, Program())) ==
          "calibrating: the launch's options or overlay name stitching.mapping_backend, a setting the stitching's "
          "calibration of game is made from, and a line that may calibrate names only those its table opens",
      "a setting the table does not open: " + Said(asked({"stitching.mapping_backend=nona"}, Program())));

  // Program's size is the launcher's own box of it, asked where the cropper is in the graph: on Program's
  // line and not on the panorama's, and not where the line switches the cropper off. The switch reads as
  // model preparation reads a section's: 0 and 1, a boolean, and anything else as on.
  {
    const std::string odd = "video_out.output_width=7";
    const std::string words = side(own, "video_out.output_width is not a positive even number");
    Expect(
        Said(asked({odd}, Program())) == words,
        "a width that is odd, with the cropper: " + Said(asked({odd}, Program())));
    Expect(!asked({odd}, Panorama()), "the panorama's graph has no cropper: " + Said(asked({odd}, Panorama())));
    for (const char* off : {"0", "false"}) {
      const auto said = asked({odd, std::string("pipeline.hmplaycropper.enable=") + off}, Program());
      Expect(!said, std::string("the cropper switched off as ") + off + ": " + Said(said));
    }
    for (const char* on : {"1", "true", "maybe"}) {
      const auto said = asked({odd, std::string("pipeline.hmplaycropper.enable=") + on}, Program());
      Expect(Said(said) == words, std::string("the cropper switched on as ") + on + ": " + Said(said));
    }
    // The switch is read here as model preparation reads it for the one device's rule, which this file
    // writes a second time: where the cropper is in the graph for its device, it is there for its box.
    for (const char* value : {"0", "false", "1", "true", "maybe"}) {
      const std::string flag = std::string("pipeline.hmplaycropper.enable=") + value;
      const bool boxed = asked({odd, flag}, Program()).has_value();
      const bool placed = asked({"pipeline.hmplaycropper.gpu-id=1", flag}, Program()).has_value();
      Expect(
          boxed == placed,
          std::string("the cropper's switch as ") + value + " is read alike for its box and for its device");
    }
  }
  // The launch's one device is the one its settings name, and every section of the graph has to name it: a
  // launch on another device than the sections' is refused by model preparation's own rule, in its words.
  {
    const std::vector<std::string> another{"runtime.amd.gpu_id=1"};
    const auto launch = amd::ResolveProgramLaunch(Launch("game", another));
    const auto pipelines = launch.ok() ? amd::PipelinesOf(*launch, Program())
                                       : absl::StatusOr<std::vector<amd::LaunchPipeline>>(launch.status());
    Expect(pipelines.ok() && !pipelines->empty(), "a launch on the second device is shaped");
    if (pipelines.ok() && !pipelines->empty()) {
      const absl::Status one = amd::models::OneDevice(pipelines->front().pipeline, 1);
      const absl::Status nought = amd::models::OneDevice(pipelines->front().pipeline, 0);
      Expect(!one.ok() && nought.ok(), "the structural file's sections name the first device: " + Said(one));
      Expect(
          Said(asked(another, Program())) == side(own, Said(one)),
          "a launch on another device than its sections name: " + Said(asked(another, Program())));
    }
  }
  // A pipeline that is no map: the sides are asked nothing of it.
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    Expect(
        launch.ok() && !asking::SidesRefuse(launch->configuration.values, YAML::Load("5"), configs),
        "a pipeline that is a number: the sides are asked nothing");
  }
  // A pipeline without a cropper's section, and one whose cropper's section is a number: no cropper is in
  // the graph, its box is not asked for, and what is asked after it is asked as of any pipeline.
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
    if (launch.ok()) {
      const auto pipelines = asking::PipelinesOf(launch->configuration.values, Program());
      Expect(pipelines.ok() && !pipelines->empty(), "the launch makes a pipeline: " + pipelines.status().ToString());
      if (pipelines.ok()) {
        for (const amd::LaunchPipeline& made : *pipelines) {
          YAML::Node without = YAML::Clone(made.pipeline);
          Expect(without.remove("hmplaycropper"), "the pipeline had a cropper's section (" + made.what + ")");
          const auto none = asking::SidesRefuse(launch->configuration.values, without, configs);
          Expect(!none, "a pipeline without a cropper's section (" + made.what + "): " + Said(none));
          YAML::Node number = YAML::Clone(made.pipeline);
          number["hmplaycropper"] = 5;
          const auto five = asking::SidesRefuse(launch->configuration.values, number, configs);
          Expect(!five, "a pipeline whose cropper's section is a number (" + made.what + "): " + Said(five));
        }
      }
    }
  }
  // The whole question says the launcher's refusal and a line that does not shape, each in its words.
  {
    const fs::path settings = root / "games" / "game" / "_hockeymon" / "config.yaml";
    const YAML::Node saved = YAML::LoadFile(settings.string());
    YAML::Node limited = YAML::Clone(saved);
    limited["stitching"]["rink_mask_input"]["max_raw_bytes"] = 0;
    std::ofstream(settings) << limited << '\n';
    Expect(
        Said(asked({}, Program())) ==
            "a launch the AMD launcher refuses: stitching.rink_mask_input requires positive byte limits",
        "the launcher's refusal, through the whole question: " + Said(asked({}, Program())));
    std::ofstream(settings) << saved << '\n';
    Expect(
        Said(asked({}, Program({"FAKE", "NO-SUCH-SINK"}))) ==
            "a launch whose settings do not resolve: The line's sink NO-SUCH-SINK is no sink type's name",
        "a line's sink that is no type, through the whole question: " +
            Said(asked({}, Program({"FAKE", "NO-SUCH-SINK"}))));
  }
  // Settings of `runtime.amd` that do not resolve are refused in the resolver's words.
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {"runtime.amd.gpu_id=many"}));
    const auto said = asked({"runtime.amd.gpu_id=many"}, Program());
    Expect(
        launch.ok() && said && said->rfind(claimed + own + "): ", 0) == 0 &&
            said->size() > (claimed + own + "): ").size(),
        "a device that is no number: " + Said(said));
  }

  // One device. A section the graph has names another: the mux in every graph; a sink where it is on.
  const std::string device =
      " and runtime.amd.gpu_id is 0: an AMD launch runs on one device (hm::application::PrepareModels)";
  Expect(
      Said(asked({"pipeline.streammux.gpu-id=1"}, Program())) == side(own, "pipeline.streammux.gpu-id is 1" + device),
      "the mux on another device: " + Said(asked({"pipeline.streammux.gpu-id=1"}, Program())));
  Expect(
      Said(asked({"pipeline.hmstitcher.gpu-id=1"}, Panorama())) ==
          side(own, "pipeline.hmstitcher.gpu-id is 1" + device),
      "the stitcher on another device: " + Said(asked({"pipeline.hmstitcher.gpu-id=1"}, Panorama())));
  Expect(
      Said(asked({"pipeline.sink0.gpu-id=1"}, Program())) == side(own, "pipeline.sink0.gpu-id is 1" + device),
      "the sink that discards on another device: " + Said(asked({"pipeline.sink0.gpu-id=1"}, Program())));
  // Into an archive the launch's own graph has no such sink, and the pass of its timed mask has: a launch
  // that calibrates would be refused there, behind the claim.
  Expect(
      Said(asked({"pipeline.sink0.gpu-id=1"}, Program({"ENCODE_FILE"}))) ==
          side(pass, "pipeline.sink0.gpu-id is 1" + device),
      "the pass's sink on another device: " + Said(asked({"pipeline.sink0.gpu-id=1"}, Program({"ENCODE_FILE"}))));
  Expect(
      !asked({"pipeline.sink0.gpu-id=1", "stitching.rink_mask_frame_time=auto"}, Program({"ENCODE_FILE"})),
      "and no pass is asked about where the mask is of the first frame");
  Expect(
      Said(asked({"pipeline.ds-playtracker.gpu-id=1"}, Program())) ==
          side(own, "pipeline.ds-playtracker.gpu-id is 1" + device),
      "a stage of Program on another device");
  Expect(!asked({"pipeline.ds-playtracker.gpu-id=1"}, Panorama()), "which the panorama alone does not have");

  // No other model.
  const std::string secondary =
      amd::UnsupportedText("hm::application::PrepareModels", "preparing the models of secondary-gie0");
  Expect(
      Said(asked({"pipeline.secondary-gie0.enable=1"}, Program())) == side(own, secondary),
      "a secondary model: " + Said(asked({"pipeline.secondary-gie0.enable=1"}, Program())));
  Expect(!asked({"pipeline.secondary-gie0.enable=1"}, Panorama()), "which the panorama alone switches off");

  // The detector: a request the AMD detector does not take, an interval that only its inference file names,
  // and MIOpen's kernels.
  Expect(
      Said(asked({"pipeline.primary-gie.input-tensor-meta=1"}, Program())) ==
          side(
              own,
              amd::UnsupportedText(
                  "hm::application::PrepareModels",
                  "a detector that is handed its input as a tensor (input-tensor-meta)")),
      "a detector's request that is refused: " + Said(asked({"pipeline.primary-gie.input-tensor-meta=1"}, Program())));
  // The section's own interval is the launch's (unit 31b): the sides refuse nothing of it. Where the section
  // names none, the inference file's is in force, and one that is not 0 is refused by the file's name.
  Expect(
      !asked({"pipeline.primary-gie.interval=2"}, Program()),
      "a detector that passes frames by, by its section: " +
          Said(asked({"pipeline.primary-gie.interval=2"}, Program())));
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
    if (launch.ok()) {
      const auto pipelines = asking::PipelinesOf(launch->configuration.values, Program());
      Expect(pipelines.ok() && !pipelines->empty(), "the launch makes a pipeline: " + pipelines.status().ToString());
      if (pipelines.ok() && !pipelines->empty()) {
        // The launch's own graph, its detector's section without an interval and with an inference file
        // that names one: the launch's file, with the number in its `property`.
        YAML::Node pipeline = YAML::Clone(pipelines->front().pipeline);
        const auto own_detector = amd::models::DetectorOf(pipeline, configs);
        Expect(
            own_detector.ok() && *own_detector,
            "the launch's own graph has a detector: " + own_detector.status().ToString());
        if (own_detector.ok() && *own_detector) {
          YAML::Node inference = YAML::LoadFile((**own_detector).inference_file.string());
          inference["property"]["interval"] = 2;
          const fs::path passing = configs / "inference-with-an-interval.yaml";
          std::ofstream(passing) << inference << '\n';
          pipeline["primary-gie"].remove("interval");
          pipeline["primary-gie"]["config-file"] = passing.string();
          const auto named = amd::models::DetectorOf(pipeline, configs);
          Expect(named.ok() && *named, "the section with the other file reads: " + named.status().ToString());
          if (named.ok() && *named) {
            const auto said = asking::SidesRefuse(launch->configuration.values, pipeline, configs);
            Expect(
                Said(said) ==
                    amd::UnsupportedText(
                        "hm::application::PrepareModels",
                        ("an interval that only the detector's inference file names (interval of " +
                         (**named).inference_file.string() + " is 2)")
                            .c_str()),
                "an interval that only the inference file names: " + Said(said));
            pipeline["primary-gie"]["interval"] = 2;
            const auto sections = asking::SidesRefuse(launch->configuration.values, pipeline, configs);
            Expect(!sections, "the same file under a section that names its own interval: " + Said(sections));
          }
          fs::remove(passing);
        }
      }
    }
  }
  {
    const std::string kept = std::getenv("MIOPEN_CUSTOM_CACHE_DIR");
    setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "a~b").c_str(), 1);
    const auto said = asked({}, Program());
    Expect(
        said && said->rfind(side(own, ""), 0) == 0 && said->find("MIOPEN_CUSTOM_CACHE_DIR") != std::string::npos,
        "a kernel cache MIOpen does not take: " + Said(said));
    Expect(!asked({}, Panorama()), "which a launch without a detector does not need");
    setenv("MIOPEN_CUSTOM_CACHE_DIR", kept.c_str(), 1);
  }

  // The sources' and the tracker's builders.
  Expect(
      Said(asked({"pipeline.source1.smart-record=1"}, Program())) == side(own, Sources("smart recording")),
      "smart recording: " + Said(asked({"pipeline.source1.smart-record=1"}, Program())));
  Expect(
      Said(asked({"pipeline.source0.camera-input-flip=3"}, Panorama())) ==
          side(own, Sources("the camera correction 3 of a source")),
      "a correction that is no flip: " + Said(asked({"pipeline.source0.camera-input-flip=3"}, Panorama())));
  Expect(
      Said(asked({"pipeline.dewarper0.enable=1"}, Program())) == side(own, Sources("a dewarper")),
      "a dewarper: " + Said(asked({"pipeline.dewarper0.enable=1"}, Program())));
  Expect(
      Said(asked({"pipeline.tests.file-loop=1"}, Program())) == side(own, Sources("a recording that plays in a loop")),
      "a launch that loops: " + Said(asked({"pipeline.tests.file-loop=1"}, Program())));
  // A source the line gives the cameras' type: the line's sources are named by --enable-sources alone, and
  // the option is refused by its name before a side is asked (the block of a line's sinks and sources, below).
  Expect(
      Said(asked({"pipeline.source2.type=3"}, Program()))
              .rfind(
                  "a sink or a source that a setting of the launch's own names: the launch's options name "
                  "pipeline.source2.type, ",
                  0) == 0,
      "a source the line gives the cameras' type: " + Said(asked({"pipeline.source2.type=3"}, Program())));
  Expect(
      Said(asked({"pipeline.tracker.input-tensor-meta=1"}, Program())) ==
          side(own, Tracker("a tracker that is handed its input as a tensor (input-tensor-meta)")),
      "a tracker's input as a tensor: " + Said(asked({"pipeline.tracker.input-tensor-meta=1"}, Program())));
  Expect(!asked({"pipeline.tracker.input-tensor-meta=1"}, Panorama()), "which the panorama alone does not build");
  Expect(
      Said(asked({"pipeline.primary-gie.enable=0"}, Program())) == side(own, Tracker("tracking without the detector")),
      "tracking without the detector: " + Said(asked({"pipeline.primary-gie.enable=0"}, Program())));

  // A recording's replay. The application switches the detector's section off once it has opened the
  // recording, and for a replay of tracks the tracker's: what a side would say of a detector or a tracker
  // the launch does not build is not said, and the tracker of a recording's detections is asked its own
  // rule and for no detector.
  {
    const std::vector<std::string> detections{"telemetry.reuse.mode=detections", "telemetry.reuse.database=a.db"};
    const std::vector<std::string> tracks{
        "telemetry.reuse.mode=tracks", "telemetry.reuse.database=a.db", "telemetry.reuse.run_id=run"};
    const auto and_also = [](std::vector<std::string> options, const std::string& more) {
      options.push_back(more);
      return options;
    };
    for (const auto& [replay, what] :
         {std::pair<std::vector<std::string>, std::string>{detections, "a replay of detections"},
          {tracks, "a replay of tracks"}}) {
      Expect(!asked(replay, Program()), what + " is opened: " + Said(asked(replay, Program())));
      // What the detector's side refuses of a launch that detects for itself.
      for (const char* request :
           {"pipeline.primary-gie.input-tensor-meta=1",
            "pipeline.primary-gie.interval=2",
            "pipeline.primary-gie.interval=-1",
            "pipeline.primary-gie.enable=0"}) {
        const auto said = asked(and_also(replay, request), Program());
        Expect(!said, what + " beside " + request + ": the launch builds no detector: " + Said(said));
      }
      // MIOpen's kernels are the detector's: a launch that compiles none needs no cache for them.
      const std::string kept = std::getenv("MIOPEN_CUSTOM_CACHE_DIR");
      setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "a~b").c_str(), 1);
      Expect(!asked(replay, Program()), what + " needs no kernel cache: " + Said(asked(replay, Program())));
      setenv("MIOPEN_CUSTOM_CACHE_DIR", kept.c_str(), 1);
      // What is asked of every graph is asked of this one.
      Expect(
          Said(asked(and_also(replay, "pipeline.source1.smart-record=1"), Program())) ==
              side(own, Sources("smart recording")),
          what + " beside smart recording");
    }
    const std::string tensor = "pipeline.tracker.input-tensor-meta=1";
    Expect(
        Said(asked(and_also(detections, tensor), Program())) ==
            side(own, Tracker("a tracker that is handed its input as a tensor (input-tensor-meta)")),
        "the tracker of a recording's detections is asked its own rule: " +
            Said(asked(and_also(detections, tensor), Program())));
    Expect(
        !asked(and_also(tracks, tensor), Program()),
        "a replay of tracks builds no tracker: " + Said(asked(and_also(tracks, tensor), Program())));
    // The panorama's line replays nothing, and its graph is as it is without the selection.
    Expect(!asked(detections, Panorama()), "the panorama's line beside a replay's selection");
  }

  // THE CLOSED TABLE of a launch the start-up sees calibrate: every leaf of the launch's own rank is in the
  // table, or the launch is refused by the first that is not, whatever a side would make of it.
  {
    const auto calibrating = [&](const std::vector<std::string>& options,
                                 const amd::CalibratingLine& line,
                                 const fs::path& overlay = {}) {
      const std::string before = Listing(root);
      auto read = Launch("game", options);
      read.settings_overlay = overlay.string();
      const auto launch = amd::ResolveProgramLaunch(read);
      std::optional<std::string> said = launch.ok()
          ? asking::OfALaunch(
                *launch,
                "CalibratingLaunchNotOpened",
                [&] { return amd::CalibratingLaunchNotOpened(*launch, line, configs, /*calibrates=*/true); })
          : std::optional<std::string>(launch.status().ToString());
      Expect(Listing(root) == before, "the question writes nothing (" + (options.empty() ? "" : options.front()) + ")");
      return said;
    };
    const auto outside = [](const std::string& key) {
      return "calibrating: the launch's options or overlay name " + key +
          ", and a launch that calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
          "kWindowCalibrationSettings)";
    };
    for (const auto& line : {Program(), Panorama(), Panorama(true)})
      Expect(
          !calibrating(test_line, line),
          "the AMD launcher's test line calibrates: " + Said(calibrating(test_line, line)));
    Expect(!calibrating({}, Program()), "and a line that names nothing: " + Said(calibrating({}, Program())));
    {
      // Every key of the table on one line: the cases' own, with the test rule's cache and a preview's device.
      auto whole = test_line;
      for (const std::string& more : std::vector<std::string>{
               "stitching.calibration_frame_count=1",
               "stitching.stitch_frame_time=00:00:30",
               "pipeline.hmaudio.alsa-dest-device=hstream_null",
               "hstream_ui.job.capture_telemetry=0",
               "runtime.amd.model_cache.directory=" + (root / "models").string()})
        whole.push_back(more);
      Expect(
          !calibrating(whole, Program()), "every key of the table on one line: " + Said(calibrating(whole, Program())));
    }
    {
      // The Stitching Experiments dialog's nine keys together on one line, as its line of a candidate's solve
      // names them beside the count: the six constants at their one value in one option, the selection's
      // method, and the blend with the alpha blend's width in one option. The whole question is asked.
      const std::vector<std::string> dialogs{
          "pipeline.streammux.batch-size=2,pipeline.streammux.sync-inputs=0,"
          "pipeline.streammux.batched-push-timeout=2147483647,pipeline.streammux.frame-num-reset-on-stream-reset=0,"
          "pipeline.streammux.frame-num-reset-on-eos=0,pipeline.hmstitcher.show=0",
          "stitching.control_point_selection=legacy",
          "stitching.blend_mode=alpha,stitching.blend_feather_fraction=0.05",
          "pipeline.hmstitcher.calibration-frame-count=1",
          "pipeline.hmplaycropper.show-scoreboard=0"};
      for (const auto& line : {Panorama(), Program()})
        Expect(
            !calibrating(dialogs, line),
            "the dialog's nine keys together on one line: " + Said(calibrating(dialogs, line)));
      auto laplacian = dialogs;
      laplacian[2] = "stitching.blend_mode=laplacian";
      Expect(
          !calibrating(laplacian, Panorama()),
          "and with the mode the dialog's selector starts at: " + Said(calibrating(laplacian, Panorama())));
    }
    // What a line that plays may name, and a launch that calibrates may not: said by the key, and before
    // any side is asked about what the key does.
    for (const auto& [option, key] :
         {std::pair<const char*, const char*>{"pipeline.source1.enable=0", "pipeline.source1.enable"},
          {"pipeline.source2.enable=1", "pipeline.source2.enable"},
          {"pipeline.sink2.enable=1", "pipeline.sink2.enable"},
          {"pipeline.sink0.type=3", "pipeline.sink0.type"},
          {"pipeline.sink0.source-id=1", "pipeline.sink0.source-id"},
          {"pipeline.tracker.enable=true", "pipeline.tracker.enable"},
          {"pipeline.primary-gie.enable=true", "pipeline.primary-gie.enable"},
          {"pipeline.tests.file-loop=true", "pipeline.tests.file-loop"},
          {"pipeline.ds-fieldmask.properties.foo=1", "pipeline.ds-fieldmask.properties.foo"},
          {"pipeline.application.use-nvmultiurisrcbin=1", "pipeline.application.use-nvmultiurisrcbin"},
          {"pipeline.source.csv-file-path=/tmp/cameras.csv", "pipeline.source.csv-file-path"},
          {"video_out.output_width=7", "video_out.output_width"},
          {"playback.start_seconds=5", "playback.start_seconds"},
          {"hstream_ui.job.arguments=x", "hstream_ui.job.arguments"},
          {"stitching.control_point_resolution=1k", "stitching.control_point_resolution"}}) {
      const auto said = calibrating({option}, Program());
      Expect(Said(said) == outside(key), std::string("a launch that calibrates and ") + option + ": " + Said(said));
    }
    {
      // Three keys the closed table leaves outside and the window's table opens (unit 30i,
      // WindowCalibration.h): a recording's replay is the playing line's and CalibrationOfALaterPart's to
      // answer, whatever its mode says; the synchronization and the renderer are opened at the values a
      // launch has calibrated with, and a value that does not read is refused in the reader's words. This
      // game keeps its cameras' offsets, so the method a line names is the one it resolves without the word.
      const auto replay = calibrating({"telemetry.reuse.mode=bogus"}, Program());
      Expect(!replay, "a launch that calibrates and a replay's mode: " + Said(replay));
      const auto by_sound = calibrating({"stitching.sync_method=audio"}, Program());
      Expect(!by_sound, "a launch that calibrates and the synchronization by sound: " + Said(by_sound));
      for (const char* method : {"imu", "auto"}) {
        const auto said = calibrating({std::string("stitching.sync_method=") + method}, Program());
        Expect(
            Said(said) ==
                std::string(
                    "naming another synchronization method on a launch that keeps the cameras' offsets: the "
                    "launch's options or overlay name stitching.sync_method as ") +
                    method +
                    " and game resolves audio without it: the application takes a game's generated camera roles "
                    "for expired where the method is not the one they were made with",
            std::string("a launch that keeps its offsets and the synchronization by ") + method + ": " + Said(said));
      }
      const auto radio = calibrating({"stitching.sync_method=radio"}, Program());
      Expect(
          Said(radio) ==
              "calibrating with a setting that does not read: stitching.sync_method must be audio, imu, or auto; "
              "got: radio",
          "a launch that calibrates and a method that is none: " + Said(radio));
      for (const char* renderer : {"native", "hugin"}) {
        const auto said = calibrating({std::string("stitching.canvas_renderer=") + renderer}, Program());
        Expect(!said, std::string("a launch that calibrates and the renderer ") + renderer + ": " + Said(said));
      }
      const auto cairo = calibrating({"stitching.canvas_renderer=cairo"}, Program());
      Expect(
          Said(cairo) ==
              "calibrating with a setting that does not read: stitching.canvas_renderer must be \"native\" or "
              "\"hugin\", not \"cairo\"",
          "a launch that calibrates and a renderer that is none: " + Said(cairo));
    }
    {
      // Beside the table's own keys the first key outside it is said, in the ranks' order.
      auto more = test_line;
      more.push_back("pipeline.tracker.enable=true");
      Expect(
          Said(calibrating(more, Program())) == outside("pipeline.tracker.enable"),
          "the test line and one key outside the table: " + Said(calibrating(more, Program())));
      // And by the overlay, which is of the launch's own rank too.
      const fs::path overlay = root / "calibrating-overlay.yaml";
      std::ofstream(overlay) << "pipeline:\n  source1:\n    enable: 0\n";
      const auto launch = amd::ResolveProgramLaunch([&] {
        auto read = Launch("game");
        read.settings_overlay = overlay.string();
        return read;
      }());
      if (launch.ok()) {
        Expect(
            Said(amd::CalibrationNamesOutsideItsTable(*launch, Program())) == outside("pipeline.source1.enable"),
            "a key outside the table by the launch's overlay: " +
                Said(amd::CalibrationNamesOutsideItsTable(*launch, Program())));
        Expect(
            !asking::CalibratingLineNamesMore(*launch),
            "which a line that plays may name: " + Said(asking::CalibratingLineNamesMore(*launch)));
      } else {
        // An overlay the loader does not take is no row of this rule.
        std::cout << "the overlay of this row does not resolve: " << launch.status() << std::endl;
      }
      fs::remove(overlay);
      // The scoreboard's corners are no line of the table, under either key: a launch that calibrates and
      // whose overlay names them is refused by the key's name, whatever it does with a board. (Behind a view
      // edit of a board in use the later part's question says first what is wrong with them:
      // CalibrationOfALaterPart.)
      for (const auto& [text, key] : std::vector<std::pair<std::string, std::string>>{
               {"rink:\n  scoreboard:\n    perspective_polygon: [[10, 10], [100, 10], [100, 60], [10, 60]]\n",
                "rink.scoreboard.perspective_polygon"},
               {"pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"10,10,100,10,100,60,10,60\"\n",
                "pipeline.hmplaycropper.scoreboard-perspective-polygon"}}) {
        std::ofstream(overlay) << text;
        const auto cornered = amd::ResolveProgramLaunch([&] {
          auto read = Launch("game", {"pipeline.hmplaycropper.show-scoreboard=0"});
          read.settings_overlay = overlay.string();
          return read;
        }());
        fs::remove(overlay);
        const std::string said =
            cornered.ok() ? Said(amd::CalibrationNamesOutsideItsTable(*cornered, Program())) : "unresolved";
        Expect(
            said == outside(key),
            "the scoreboard's corners by the launch's overlay are outside both tables, the board switched off (" + key +
                "): " + said);
      }
    }
    // THE TABLE'S VALUES (CalibrationValueDoesNotRead): a name is not a value. Each key's value is read as
    // the application reads it once the game is written, in the reader's words.
    {
      const std::string unread = "calibrating with a setting that does not read: ";
      const auto plain = amd::ResolveProgramLaunch(Launch("game"));
      Expect(plain.ok(), "the game resolves for the values' rows");
      // No key below a table key, by an option: said as a key outside the table.
      for (const amd::OpenSetting& open : amd::kOpenCalibrationSettings) {
        const std::string below = std::string(open.key) + ".x";
        Expect(
            Said(calibrating({below + "=1"}, Program())) == outside(below),
            "a key below " + std::string(open.key) + ": " + Said(calibrating({below + "=1"}, Program())));
      }
      // A list or a map at a table key, by the overlay: nothing the application reads there. An empty map
      // is a leaf of the launch's own rank at the key itself.
      const fs::path overlay = root / "values-overlay.yaml";
      const auto nested = [](const std::string& key, const std::string& value) {
        std::string text, close;
        size_t at = 0;
        for (size_t dot; (dot = key.find('.', at)) != std::string::npos; at = dot + 1) {
          text += "{" + key.substr(at, dot - at) + ": ";
          close += "}";
        }
        return text + "{" + key.substr(at) + ": " + value + "}" + close + "\n";
      };
      for (const amd::OpenSetting& open : amd::kOpenCalibrationSettings) {
        for (const auto& [value, kind] : {std::pair<const char*, const char*>{"[1]", "a list"}, {"{}", "a map"}}) {
          std::ofstream(overlay) << nested(open.key, value);
          const std::string said = Said(calibrating({}, Program(), overlay));
          // The launch may not resolve with such a value: the loader's own refusal is said then, earlier.
          Expect(
              said == unread + open.key + " is " + kind + " where the application reads one value" ||
                  said.rfind("INVALID_ARGUMENT: ", 0) == 0,
              std::string(open.key) + " as " + kind + " by the overlay: " + said);
        }
      }
      fs::remove(overlay);
      // A value of the wrong kind, by an option, in the words of the reader the application reads it with.
      const auto worded = [&](const absl::Status& status) { return unread + std::string(status.message()); };
      const auto with = [&](const std::string& option) {
        const auto launch = amd::ResolveProgramLaunch(Launch("game", {option}));
        Expect(launch.ok(), "a launch with " + option + " resolves: " + launch.status().ToString());
        return launch.ok() ? std::optional<amd::ProgramLaunch>(*launch) : std::nullopt;
      };
      const auto value_row = [&](const std::string& option, const std::string& expected) {
        const std::string said = Said(calibrating({option}, Program()));
        Expect(said == expected && said.size() > unread.size(), "a launch that calibrates and " + option + ": " + said);
        // The same option on a line that plays is not asked for its value.
        const std::string playing = Said(asked({option}, Program()));
        Expect(playing.rfind(unread, 0) != 0, "which a line that plays is not asked: " + playing);
      };
      if (const auto launch = with("stitching.control_point_matcher=none-such"))
        value_row(
            "stitching.control_point_matcher=none-such",
            worded(hm::stitching::ParseControlPointMatcher("none-such").status()));
      for (const char* filter : {"epipolar_ransac", "homography_consistency"}) {
        // The natural spelling of a switch that is no YAML boolean.
        const std::string option = std::string("stitching.control_point_filtering.") + filter + "=1";
        if (const auto launch = with(option))
          value_row(option, worded(hm::stitching::read_control_point_filtering(launch->Restored().values).status()));
      }
      if (const auto launch = with("stitching.calibration_frame_count=many"))
        value_row(
            "stitching.calibration_frame_count=many",
            worded(
                hm::stitching::saved_or_environment_stitching_calibration_frame_count(launch->Restored().values)
                    .status()));
      if (const auto launch = with("pipeline.hmstitcher.calibration-frame-count=many"))
        value_row(
            "pipeline.hmstitcher.calibration-frame-count=many",
            worded(hm::program::ResolveCalibrationFrameCount(launch->configuration).status()));
      if (const auto launch = with("stitching.max_output_width=wide"))
        value_row(
            "stitching.max_output_width=wide",
            worded(hm::program::ResolveCalibrationMaxWidth(launch->configuration).status()));
      // The reference's reader says the mask's time for a text that is no time: the key stands before its words.
      if (const auto launch = with("stitching.stitch_frame_time=no-time")) {
        const auto reference = hm::stitching::private_stitch_frame_time(launch->Restored().values);
        Expect(
            !reference.ok() && reference.status().message().find("stitching.stitch_frame_time") == std::string::npos,
            "the library's words for a reference that is no time name no key: " + reference.status().ToString());
        value_row(
            "stitching.stitch_frame_time=no-time",
            unread + "stitching.stitch_frame_time: " + std::string(reference.status().message()));
      }
      // The reference is read twice by the application: by the claim's reader, whose grammar is the mask's
      // time's, and by its own strict one once the game is cleaned and claimed. A time of the first grammar
      // that the strict reader does not take is refused in the strict reader's words.
      for (const char* loose : {"5", "1:30", "00:00:05.5", "0:00:05", "-1"}) {
        const std::string option = std::string("stitching.stitch_frame_time=") + loose;
        if (const auto launch = with(option)) {
          const auto claims = hm::stitching::private_stitch_frame_time(launch->Restored().values);
          const auto strict = amd::calibration::ReferenceTime(launch->Restored().values);
          Expect(
              claims.ok() && !strict.ok(),
              std::string("the claim's reader takes ") + loose +
                  " and the strict one does not: " + claims.status().ToString() + " | " + strict.status().ToString());
          value_row(option, worded(strict.status()));
        }
      }
      for (const char* key :
           {"telemetry.enabled", "pipeline.hmplaycropper.show-scoreboard", "hstream_ui.job.capture_telemetry"})
        value_row(std::string(key) + "=maybe", unread + key + " is no switch: it reads as 0, 1 or a boolean");
      // The switch of the recorded sound (unit 31j): 0 or 1, which the application's parser of the audio's
      // section and the launcher's resolver read alike; a boolean's spelling and any other number are not.
      for (const char* value : {"true", "false", "2", "on", "maybe"})
        value_row(
            std::string("pipeline.hmaudio.enable=") + value,
            unread + "pipeline.hmaudio.enable is no switch of the recorded sound: it reads as 0 or 1");
      // The stitched archive's filter and bitrate (unit 31j), where that archive is among the line's sinks: the
      // filter's name by the application's own function for it, and the bitrate a whole number above nought
      // that an int holds, which is what the application's parser and its sinks' side take between them. On a
      // line without that archive the parser reads no key of its sink, and neither value is asked.
      {
        const amd::CalibratingLine stitched = Program({"ENCODE_FILE", "ENCODE_STITCHED_FILE"});
        const auto sink_row = [&](const std::string& option, const std::string& expected) {
          const std::string said = Said(calibrating({option}, stitched));
          Expect(said == expected, "a launch that calibrates into the stitched archive and " + option + ": " + said);
          const std::string without = Said(calibrating({option}, Program({"ENCODE_FILE"})));
          Expect(without.rfind(unread, 0) != 0, "which a line without the stitched archive is not asked: " + without);
        };
        for (const char* filter : {"none-such", "7", "-1", "Cubic2"})
          sink_row(
              std::string("pipeline.sink5.interpolation-method=") + filter,
              unread + "pipeline.sink5.interpolation-method is no filter's name (" + filter +
                  "): the application reads default, nearest, bilinear, algo1 to algo4, cubic or bicubic, super, "
                  "lanczos, nicest, or 0 to 6");
        for (const char* bits : {"fast", "0", "-5", "3000000000", "1.5"})
          sink_row(
              std::string("pipeline.sink5.bitrate=") + bits,
              unread + "pipeline.sink5.bitrate is no bitrate of the stitched archive (" + bits +
                  "): the application reads a whole number above nought that an int holds");
        for (const char* good :
             {"pipeline.sink5.interpolation-method=default",
              "pipeline.sink5.interpolation-method=algo2",
              "pipeline.sink5.interpolation-method=6",
              "pipeline.sink5.bitrate=40000000"}) {
          const std::string said = Said(calibrating({good}, stitched));
          Expect(
              said.rfind(unread, 0) != 0,
              std::string("a value the application reads is not refused: ") + good + ": " + said);
        }
      }
      // A lower layer's value of the exported job's three keys (unit 31j) is asked as far as the application
      // would end a launch for it. The sound's switch: the application's parser says and passes over what is
      // no whole number, so a launch that calibrates over an account's boolean, text, map or list goes on,
      // as it did before the key was a line of the table; the line's own word is held to 0 or 1. The
      // stitched archive's filter and bitrate: the parser ends the launch for a lower layer's as for the
      // line's own, where that archive is among the line's sinks, and reads neither where it is not.
      {
        const fs::path account = fs::path(std::getenv("HOME")) / ".hstream" / "hstream.yaml";
        fs::create_directories(account.parent_path());
        const amd::CalibratingLine stitched = Program({"ENCODE_FILE", "ENCODE_STITCHED_FILE"});
        for (const char* sound : {"true", "false", "maybe", "2", "{a: 1}", "[1]"}) {
          std::ofstream(account) << "pipeline: {hmaudio: {enable: " << sound << "}}\n";
          const bool boolean = std::string(sound) == "true" || std::string(sound) == "false";
          for (const auto& line : {Program(), Program({"ENCODE_FILE"}), stitched}) {
            const std::string said = Said(calibrating({}, line));
            // A boolean is what the launcher's resolver takes too: the launch goes on, whole. Any other
            // value is asked nothing by the values' reader, whatever else is asked of the launch.
            Expect(
                boolean ? said == "nothing" : said.rfind(unread, 0) != 0,
                std::string("a launch that calibrates over an account's sound switch of ") + sound + ": " + said);
          }
          // The line's own word beside it is the launch's, and is read.
          Expect(
              !calibrating({"pipeline.hmaudio.enable=1"}, Program()),
              std::string("the line's own 1 over an account's ") + sound + ": " +
                  Said(calibrating({"pipeline.hmaudio.enable=1"}, Program())));
          Expect(
              Said(calibrating({"pipeline.hmaudio.enable=true"}, Program())) ==
                  unread + "pipeline.hmaudio.enable is no switch of the recorded sound: it reads as 0 or 1",
              std::string("the line's own boolean over an account's ") + sound);
        }
        const auto by_the_account = [&](const std::string& settings, const std::string& expected) {
          std::ofstream(account) << settings;
          const std::string said = Said(calibrating({}, stitched));
          Expect(said == expected, "a launch into the stitched archive over an account's " + settings + ": " + said);
          const std::string without = Said(calibrating({}, Program({"ENCODE_FILE"})));
          Expect(
              without.rfind(unread, 0) != 0,
              "which a line without the stitched archive is not asked (" + settings + "): " + without);
        };
        by_the_account(
            "pipeline: {sink5: {interpolation-method: none-such}}\n",
            unread +
                "pipeline.sink5.interpolation-method is no filter's name (none-such): the application reads default, "
                "nearest, bilinear, algo1 to algo4, cubic or bicubic, super, lanczos, nicest, or 0 to 6");
        by_the_account(
            "pipeline: {sink5: {bitrate: 0}}\n",
            unread +
                "pipeline.sink5.bitrate is no bitrate of the stitched archive (0): the application reads a whole "
                "number above nought that an int holds");
        by_the_account(
            "pipeline: {sink5: {bitrate: {a: 1}}}\n",
            unread + "pipeline.sink5.bitrate is a map where the application reads one value");
        by_the_account(
            "pipeline: {sink5: {interpolation-method: [cubic]}}\n",
            unread + "pipeline.sink5.interpolation-method is a list where the application reads one value");
        std::ofstream(account) << "pipeline: {sink5: {interpolation-method: cubic, bitrate: 40000000}}\n";
        Expect(
            !calibrating({}, stitched),
            "an account's filter and bitrate that read: " + Said(calibrating({}, stitched)));
        fs::remove(account);
      }
      // The blend, which the Stitching Experiments dialog names on every line it makes: a mode the live
      // stitcher does not run and an alpha blend's width outside its bounds, each in the words of the reader
      // that refuses it, which are the configurator's.
      const auto blend = [&](const amd::ProgramLaunch& launch) {
        const auto& layers = launch.configuration.layers;
        const auto resolved = hm::program::ResolveProgramBlendSettings(
            {layers[0], layers[1], layers[2]}, launch.configuration.values, launch.configuration.ranks);
        return resolved.ok() ? hm::stitching::ParseBlendMode(resolved->settings.mode).status() : resolved.status();
      };
      for (const char* option :
           {"stitching.blend_mode=multiblend", "stitching.blend_mode=alpha,stitching.blend_feather_fraction=2"})
        if (const auto launch = with(option)) {
          Expect(!blend(*launch).ok(), std::string("the blend's reader refuses ") + option);
          value_row(option, worded(blend(*launch)));
        }
      Expect(
          Said(calibrating({"stitching.blend_mode=multiblend"}, Program()))
                  .find("blend mode must be laplacian, alpha or gpu-hard-seam") != std::string::npos,
          "a mode the live stitcher does not run: " +
              Said(calibrating({"stitching.blend_mode=multiblend"}, Program())));
      Expect(
          Said(calibrating({"stitching.blend_mode=alpha,stitching.blend_feather_fraction=2"}, Program())) ==
              unread + "Seam feather fraction must be a number in [0, 1]",
          "an alpha blend's width outside its bounds: " +
              Said(calibrating({"stitching.blend_mode=alpha,stitching.blend_feather_fraction=2"}, Program())));
      for (const char* option :
           {"stitching.blend_mode=laplacian",
            "stitching.blend_mode=gpu-hard-seam",
            "stitching.blend_mode=alpha,stitching.blend_feather_fraction=0.05"})
        Expect(
            !calibrating({option}, Program()),
            std::string("a blend that reads: ") + option + ": " + Said(calibrating({option}, Program())));
      // What reads: the switches by each spelling, and the three texts by any one value.
      for (const char* option :
           {"telemetry.enabled=0",
            "telemetry.enabled=1",
            "telemetry.enabled=true",
            "telemetry.enabled=false",
            "pipeline.hmplaycropper.show-scoreboard=0",
            "pipeline.hmplaycropper.show-scoreboard=false",
            "hstream_ui.job.capture_telemetry=0",
            "hstream_ui.job.capture_telemetry=true",
            "pipeline.hmaudio.alsa-dest-device=1",
            "pipeline.hmaudio.alsa-dest-device=hstream_null",
            "pipeline.hmaudio.enable=1",
            "pipeline.sink5.interpolation-method=default",
            "pipeline.sink5.bitrate=40000000",
            "stitching.control_point_filtering.epipolar_ransac=false",
            "stitching.calibration_frame_count=2",
            "stitching.max_output_width=2048",
            "stitching.stitch_frame_time=00:00:30",
            "stitching.stitch_frame_time=00:00:05.500"})
        Expect(
            !calibrating({option}, Program()),
            std::string("a value that reads (") + option + "): " + Said(calibrating({option}, Program())));
      // The sound's switch stands in both tables, and each rule is asked where its table is. The closed
      // table's reader takes 0 and 1 of the line's own word. The window's table holds it as its one constant
      // (unit 30i), which a launch that calibrates is asked behind the closed table's values where its line
      // is not an exported job's: switched off there it is that constant at another value. A job's line may
      // name the window's table's other keys (unit 30n) and is still asked the closed table's rule alone for
      // this one key (unit 31j): it goes on at 0, with the window's settings beside it too.
      if (const auto launch = with("pipeline.hmaudio.enable=0")) {
        Expect(
            !amd::CalibrationValueDoesNotRead(*launch, Program()),
            "the closed table's reader takes the sound's switch at nought: " +
                Said(amd::CalibrationValueDoesNotRead(*launch, Program())));
        Expect(
            Said(calibrating({"pipeline.hmaudio.enable=0"}, Program())) ==
                "a constant of the desktop's lines at another value: the launch's options or overlay name "
                "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
            "a launch that calibrates with the sound switched off: " +
                Said(calibrating({"pipeline.hmaudio.enable=0"}, Program())));
        amd::CalibratingLine a_job = Program();
        a_job.job = true;
        Expect(
            !calibrating({"pipeline.hmaudio.enable=0"}, a_job),
            "a job's line with the sound switched off goes on: " +
                Said(calibrating({"pipeline.hmaudio.enable=0"}, a_job)));
        const std::vector<std::string> windows_and_off = {
            "video_out.tone.exposure=0", "playback.realtime=false", "pipeline.hmaudio.enable=0"};
        Expect(
            !calibrating(windows_and_off, a_job),
            "a job's line with the window's settings and the sound switched off goes on: " +
                Said(calibrating(windows_and_off, a_job)));
        Expect(
            Said(calibrating(windows_and_off, Program())) ==
                "a constant of the desktop's lines at another value: the launch's options or overlay name "
                "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
            "and the same line without the flag is held to the window's constant: " +
                Said(calibrating(windows_and_off, Program())));
      }
      // The window's table is opened by name for a line that calibrates, and for a job's line too (unit 30n):
      // the recipe the desktop's main window saves for a job names the window's settings. A key of neither
      // table on a job's line is refused with both tables' names.
      {
        amd::CalibratingLine a_job = Program();
        a_job.job = true;
        const std::string key = "video_out.tone.exposure";
        Expect(
            !calibrating({key + "=0"}, Program()),
            "a line that calibrates names a setting of the window's table: " +
                Said(calibrating({key + "=0"}, Program())));
        Expect(
            !calibrating({key + "=0"}, a_job), "a job's line that names it: " + Said(calibrating({key + "=0"}, a_job)));
        Expect(
            Said(calibrating({key + "=1.31"}, a_job)) ==
                "calibrating with a setting that does not read: " + key + " must be from 0 through 1.3",
            "a job's line with a tone that does not read: " + Said(calibrating({key + "=1.31"}, a_job)));
        const std::string neither = "rink.camera.fixed_edge_rotation_angle";
        Expect(
            Said(calibrating({neither + "=1"}, a_job)) ==
                "calibrating: the launch's options or overlay name " + neither +
                    ", and a launch that calibrates game names only the settings its two tables open "
                    "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
            "a job's line that names a key of neither table: " + Said(calibrating({neither + "=1"}, a_job)));
        Expect(
            !calibrating({"pipeline.hmaudio.enable=1"}, a_job),
            "a job's line with the sound's switch at 1: " + Said(calibrating({"pipeline.hmaudio.enable=1"}, a_job)));
      }
      // A mask's time that does not read is said where the launch's settings are first read, and here too.
      {
        const auto launch = with("stitching.rink_mask_frame_time=soon");
        const std::string said = Said(calibrating({"stitching.rink_mask_frame_time=soon"}, Program()));
        Expect(said != "nothing", "a mask's time that does not read: " + said);
      }
      // The three lines of the review, each on a launch the start-up sees calibrate.
      {
        // A filter that does not read, on a line whose reference is another time: the configurator would
        // publish the game as pending before the library's preparation refuses the filter.
        amd::CalibratingLine referenced = Program();
        referenced.reference = "00:00:05";
        const std::string option = "stitching.control_point_filtering.epipolar_ransac=1";
        const auto launch = with(option);
        const std::string said = Said(calibrating({option}, referenced));
        Expect(
            launch && said == worded(hm::stitching::read_control_point_filtering(launch->Restored().values).status()),
            "a filter spelled 1 on a line of another reference: " + said);
        // The line's own reference is the launch's: a reference of the settings that is no time is not read.
        Expect(
            !calibrating({"stitching.stitch_frame_time=no-time"}, referenced),
            "a reference by an option beside the line's own is not the launch's: " +
                Said(calibrating({"stitching.stitch_frame_time=no-time"}, referenced)));
        // A table key made a map, on a forced line.
        amd::CalibratingLine forced = Program();
        forced.forced = true;
        Expect(
            Said(calibrating({"pipeline.hmaudio.alsa-dest-device.x=1"}, forced)) ==
                outside("pipeline.hmaudio.alsa-dest-device.x"),
            "the sound device made a map on a forced line: " +
                Said(calibrating({"pipeline.hmaudio.alsa-dest-device.x=1"}, forced)));
        // The settings' reference that is no time, on a forced line: in the reader's words, which name the
        // mask's time for such a text, behind the key.
        const auto untimed = with("stitching.stitch_frame_time=no-time");
        Expect(
            untimed &&
                Said(calibrating({"stitching.stitch_frame_time=no-time"}, forced)) ==
                    unread + "stitching.stitch_frame_time: " +
                        std::string(
                            hm::stitching::private_stitch_frame_time(untimed->Restored().values).status().message()),
            "a reference that is no time on a forced line: " +
                Said(calibrating({"stitching.stitch_frame_time=no-time"}, forced)));
      }
      // A choice of a lower layer that does not read is said in the library's words too: the game's own.
      {
        const fs::path settings = root / "games" / "game" / "_hockeymon" / "config.yaml";
        std::string before;
        {
          std::ifstream input(settings, std::ios::binary);
          before.assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        }
        YAML::Node game = YAML::Load(before);
        game["stitching"]["mapping_backend"] = YAML::Load("[nona]");
        std::ofstream(settings) << game;
        const std::string said = Said(calibrating({}, Program()));
        Expect(
            said == unread + "stitching.mapping_backend must be a scalar value",
            "a mapping that is a list in the game's own settings: " + said);
        std::ofstream(settings, std::ios::binary) << before;
        // A mask's time an earlier launch generated into the game's settings is taken back before the
        // launch is read, as the configurator takes it back. One that no longer reads (a hand's edit of the
        // game's file) is so not the launch's value: the layers' is read.
        YAML::Node timed = YAML::Load(before);
        timed["stitching"]["rink_mask_frame_time"] = "soon";
        timed["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "soon";
        std::ofstream(settings) << timed;
        const auto launch = amd::ResolveProgramLaunch(Launch("game"));
        Expect(
            launch.ok() && launch->restored.has_value() &&
                !hm::stitching::read_rink_mask_frame_time(launch->configuration.values).ok() &&
                hm::stitching::read_rink_mask_frame_time(launch->Restored().values).ok(),
            "the playing resolution keeps a generated mask's time that does not read, and the configurator's "
            "takes it back");
        if (launch.ok()) {
          Expect(
              !amd::CalibrationValueDoesNotRead(*launch, Program()),
              "the values are read of the launch as the configurator resolves it: " +
                  Said(amd::CalibrationValueDoesNotRead(*launch, Program())));
          // The launcher's own checks read the mask's time of that launch too.
          Expect(
              !asking::LauncherTurnsDown(*launch, Program()),
              "the launcher's checks read the mask's time as the configurator resolves it: " +
                  Said(asking::LauncherTurnsDown(*launch, Program())));
        }
        // The launch as the configurator resolves it holds the line's overlay, as the playing resolution does.
        {
          const fs::path laid = root / "restored-overlay.yaml";
          std::ofstream(laid) << "stitching: {rink_mask_frame_time: auto}\n";
          auto read = Launch("game");
          read.settings_overlay = laid.string();
          const auto over = amd::ResolveProgramLaunch(read);
          Expect(
              over.ok() && over->restored.has_value() &&
                  hm::stitching::read_rink_mask_frame_time(over->Restored().values).value_or("none") == "auto",
              "the launch as the configurator resolves it holds the line's overlay: " +
                  (over.ok() ? hm::stitching::read_rink_mask_frame_time(over->Restored().values).value_or("none")
                             : over.status().ToString()));
          fs::remove(laid);
        }
        std::ofstream(settings, std::ios::binary) << before;
      }
      // What the document holds as null. A switch that is null is none, and the readers take their default.
      // A reference that is null is no scalar to the claim's reader, whose words name the key themselves and
      // are said as they are.
      if (plain.ok()) {
        const auto with_null = [&](const std::string& key) {
          amd::ProgramLaunch launch = *plain;
          launch.configuration.values = YAML::Clone(plain->configuration.values);
          launch.restored.reset();
          std::vector<YAML::Node> path{launch.configuration.values};
          size_t at = 0;
          for (size_t dot; (dot = key.find('.', at)) != std::string::npos; at = dot + 1)
            path.push_back(path.back()[key.substr(at, dot - at)]);
          path.back()[key.substr(at)] = YAML::Node();
          return launch;
        };
        for (const char* key : {"telemetry.enabled", "pipeline.hmplaycropper.show-scoreboard"}) {
          const auto launch = with_null(key);
          const auto held = hm::get_node(launch.configuration.values, key);
          Expect(held && held->IsNull(), std::string("the document holds ") + key + " as null");
          Expect(
              !amd::CalibrationValueDoesNotRead(launch, Program()),
              std::string(key) +
                  " that is null is no switch to read: " + Said(amd::CalibrationValueDoesNotRead(launch, Program())));
        }
        const auto launch = with_null("stitching.stitch_frame_time");
        const auto reference = hm::stitching::private_stitch_frame_time(launch.configuration.values);
        Expect(
            !reference.ok() && reference.status().message().find("stitching.stitch_frame_time") != std::string::npos,
            "the claim's reader names the key for a reference that is no scalar: " + reference.status().ToString());
        Expect(
            Said(amd::CalibrationValueDoesNotRead(launch, Program())) == worded(reference.status()),
            "a reference that is null, in the reader's words as they are: " +
                Said(amd::CalibrationValueDoesNotRead(launch, Program())));
      }
    }
    // The same keys on a line the start-up sees play are the wider rule's: a side says what it makes of one.
    Expect(
        Said(asked({"video_out.output_width=7"}, Program())) ==
            side(own, "video_out.output_width is not a positive even number"),
        "a width that is odd, on a line that plays: the side's own words");
  }

  // TWO OPTIONS THAT NAME ONE SETTING (LineOptionsNameOneSettingTwice). The launcher's resolver applies a
  // line's option groups in the line's order; the application applies every option in the order of its key.
  // Two keys that are one setting, or a setting and one below it, can so make two documents of one line.
  {
    // The setting a written key is: what the library's setter makes of it.
    for (const char* written :
         {"a.b.c", "a..b.c", ".a.b.c", "a.b.c.", "..a...b..c..", "a", "a.", ".a", ".", "...", "", "a b.c d"}) {
      const YAML::Node made = hm::set_node_value(YAML::Node(YAML::NodeType::Map), written, "1");
      hm::config::LeafRanks leaves;
      hm::config::RecordLeafRanks(made, {}, 3, leaves);
      const std::string setting = leaves.empty() ? std::string() : leaves.begin()->first;
      Expect(
          leaves.size() <= 1 && amd::OptionSetting(written) == setting,
          std::string("the setting of the key `") + written + "` is the setter's: " + amd::OptionSetting(written) +
              " and " + setting);
    }
    const auto twice = [&](const std::vector<std::string>& groups) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", groups));
      if (!launch.ok())
        return "unresolved: " + launch.status().ToString();
      return Said(asking::OfALaunch(*launch, "LineOptionsNameOneSettingTwice", [&] {
        return amd::LineOptionsNameOneSettingTwice(*launch);
      }));
    };
    const auto two_orders = [](const std::string& one, const std::string& other) {
      return "options that the two programs apply in two orders: the line's options name " + one + " and " + other +
          ", of which one is the other's setting or a setting below it; the AMD launcher applies a line's option "
          "groups in the line's order and the application applies every option in the order of its key, so the "
          "two would not read one document";
    };
    const auto row = [&](const std::string& said, const std::string& expected, const std::string& what) {
      Expect(said == expected, what + ": " + said);
    };
    row(twice({}), "nothing", "a line without options");
    row(twice(test_line), "nothing", "the AMD launcher's test line");
    const std::string device = "pipeline.hmaudio.alsa-dest-device";
    // A setting and one below it, in two groups: the resolver's document has the later group's, a value; the
    // application's order of keys puts the longer key last, a map where its parser of the section reads a text.
    row(twice({device + ".x=1", device + "=null"}),
        two_orders(device, device + ".x"),
        "a value over a map, in two groups");
    row(twice({device + "=null", device + ".x=1"}), two_orders(device, device + ".x"), "the same in the other order");
    row(twice({device + "=null," + device + ".x=1"}), two_orders(device, device + ".x"), "and in one group");
    // The setting below, written so that its key sorts before the other's: found whichever of the two is first.
    row(twice({"pipeline.hmaudio..alsa-dest-device.x=1", device + "=null"}),
        two_orders("pipeline.hmaudio..alsa-dest-device.x", device),
        "a setting below another whose key sorts first");
    {
      // What the two orders make of the first line: the resolver's document holds a value there, and every
      // option applied in the order of its key holds a map.
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {device + ".x=1", device + "=null"}));
      const auto resolved = launch.ok() ? hm::get_node(launch->configuration.values, device) : std::nullopt;
      YAML::Node by_key(YAML::NodeType::Map);
      for (const auto& [written, value] : std::map<std::string, std::string>{{device + ".x", "1"}, {device, "null"}})
        by_key = hm::set_node_value(by_key, written, value);
      const auto ordered = hm::get_node(by_key, device);
      Expect(
          resolved && resolved->IsScalar() && ordered && ordered->IsMap(),
          "the line's order gives a value at the sound device and the keys' order a map");
    }
    // Two keys that are one setting, written differently, with two values.
    row(twice({"stitching.calibration_frame_count=2", "stitching..calibration_frame_count=4"}),
        two_orders("stitching..calibration_frame_count", "stitching.calibration_frame_count"),
        "one setting by two spellings");
    row(twice({"telemetry.enabled.=0,telemetry.enabled=1"}),
        two_orders("telemetry.enabled", "telemetry.enabled."),
        "and in one group");
    // The same key written the same way in two groups: both programs take the later group's.
    row(twice({"telemetry.enabled=0", "telemetry.enabled=1"}), "nothing", "one key twice, written alike");
    // Settings that do not meet, a key that only begins like another, and a key of dots alone.
    row(twice(
            {"stitching.control_point_filtering.epipolar_ransac=true",
             "stitching.control_point_filtering.homography_consistency=true"}),
        "nothing",
        "two settings of one map");
    row(twice({"pipeline.hmaudio.alsa-dest-device=null", "pipeline.hmaudio.alsa-dest-device-2=x"}),
        "nothing",
        "a key that only begins like another");
    row(twice({"...=1", "telemetry.enabled=0"}), "nothing", "a key of dots alone sets nothing");
  }

  // A LINE'S SINKS AND SOURCES ARE NAMED BY ITS TWO OPTIONS ALONE. The application applies the launch's
  // overlay, then switches the `sink*` and `source*` sections by the line's two options, then applies the
  // line's other options: a setting of the launch's own that would leave those sections other than the
  // document switched by type is refused by its name, for every line.
  {
    const int recorded = static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE);
    const auto plain = amd::ResolveProgramLaunch(Launch("game"));
    std::vector<std::string> cameras, other_sources, archives;
    std::string discards;
    if (plain.ok()) {
      for (const auto& entry : plain->configuration.values["pipeline"]) {
        const std::string name = entry.first.Scalar();
        if (!entry.second.IsMap() || !entry.second["type"].IsDefined())
          continue;
        const int type = entry.second["type"].as<int>(-1);
        if (name.rfind("source", 0) == 0)
          (type == recorded ? cameras : other_sources).push_back(name);
        else if (name.rfind("sink", 0) == 0 && type == static_cast<int>(NV_DS_SINK_FAKE))
          discards = name;
        else if (name.rfind("sink", 0) == 0)
          archives.push_back(name);
      }
    }
    Expect(
        cameras.size() == 2 && !discards.empty() && !archives.empty(),
        "the structural file has the two cameras' sources, the sink that discards and others: " +
            std::to_string(cameras.size()) + " " + discards + " " + std::to_string(archives.size()));
    const std::string after =
        "the application applies an option after it has switched those sections by the two, so "
        "the section would be as the option says";
    const std::string other_sections =
        "the application switches the sections by their types once the overlay is "
        "applied, so the line's two options would switch other sections";
    const std::string own_file =
        "the application loads a section's own file once the sections are switched, and it "
        "brings sections of its own";
    const std::string untyped =
        "the section has no type, so the line's two options do not switch it and the "
        "overlay's switch stands";
    const std::string another_kind = "the setting brings sources of another kind than the recorded cameras";
    const std::string a_list = "the setting brings sources from a list of its own";
    const auto switched = [](const std::string& key, bool by_option, const std::string& why) {
      return "a sink or a source that a setting of the launch's own names: the launch's " +
          std::string(by_option ? "options name " : "overlay names ") + key +
          ", and a line's sinks and sources are named by --enable-sinks and --enable-sources alone (" + why + ")";
    };
    // The question of a launch with these options and this overlay's text, on the benchmark's line or not.
    const fs::path overlay = root / "sinks-overlay.yaml";
    const auto named =
        [&](const std::vector<std::string>& options, const std::string& laid = {}, bool benchmark = false) {
          auto read = Launch("game", options);
          if (!laid.empty()) {
            std::ofstream(overlay) << laid;
            read.settings_overlay = overlay.string();
          }
          const auto launch = amd::ResolveProgramLaunch(read);
          std::string said = launch.ok() ? Said(
                                               asking::OfALaunch(
                                                   *launch,
                                                   "LineNamesItsSinksOrSources",
                                                   [&] { return amd::LineNamesItsSinksOrSources(*launch, benchmark); }))
                                         : "unresolved: " + launch.status().ToString();
          fs::remove(overlay);
          return said;
        };
    const auto row = [&](const std::string& said, const std::string& expected, const std::string& what) {
      Expect(said == expected, what + ": " + said);
    };
    row(named({}), "nothing", "a line that names nothing");
    row(named(test_line), "nothing", "the AMD launcher's test line");
    if (cameras.size() == 2 && !discards.empty() && !archives.empty()) {
      const std::string first = cameras[0], second = cameras[1], archive = archives[0];
      const auto at = [](const std::string& section, const char* key) { return "pipeline." + section + "." + key; };
      // By an option: a section's switch or its type stands as the option writes it.
      row(named({at(archive, "enable") + "=1"}),
          switched(at(archive, "enable"), true, after),
          "an archive switched on");
      row(named({at(discards, "enable") + "=0"}), switched(at(discards, "enable"), true, after), "the line's sink off");
      row(named({at(discards, "type") + "=3"}), switched(at(discards, "type"), true, after), "the line's sink retyped");
      row(named({at(second, "enable") + "=0"}), switched(at(second, "enable"), true, after), "a camera switched off");
      row(named({at(second, "type") + "=1"}), switched(at(second, "type"), true, after), "a camera retyped");
      row(named({"pipeline.source9.enable=1"}),
          switched("pipeline.source9.enable", true, after),
          "a source the line makes");
      row(named({"pipeline.sink9.type=3", "pipeline.sink9.enable=1"}),
          switched("pipeline.sink9.enable", true, after),
          "a sink the line makes: the first such key in the ranks' order");
      // A key below a section's switch is that switch: the option makes a map of it, which is no switch the
      // line's two options wrote.
      row(named({"pipeline.sink9.enable.x=1"}),
          switched("pipeline.sink9.enable.x", true, after),
          "a key below a sink's switch");
      if (!other_sources.empty())
        row(named({at(other_sources[0], "enable") + "=1"}),
            switched(at(other_sources[0], "enable"), true, after),
            "a source of another type switched on");
      // An option beside the test line's own: said whatever else the line names.
      {
        auto more = test_line;
        more.push_back(at(archive, "enable") + "=1");
        row(named(more), switched(at(archive, "enable"), true, after), "the test line and an archive switched on");
      }
      // What an option may name of such a section: everything but its switch and its type.
      row(named({at(discards, "sync") + "=0", at(first, "smart-record") + "=0"}), "nothing", "other keys of them");
      row(named({at(archive, "config-file") + "=other.yaml"}), "nothing", "an option's file, which is not loaded");
      // A section that only begins like one, and a key above a section.
      row(named({"pipeline.streammux.enable=1", "pipeline.hmaudio.enable=0"}), "nothing", "another section's switch");
      row(named({"pipeline.sinks=1"}), "nothing", "a key of the pipeline that is no section's");
      // The two settings that bring sources of another kind, by either spelling the parser takes.
      row(named({"pipeline.application.use-nvmultiurisrcbin=1"}),
          switched("pipeline.application.use-nvmultiurisrcbin", true, another_kind),
          "the sources of nvmultiurisrcbin");
      row(named({"pipeline.application.use_nvmultiurisrcbin=0"}),
          switched("pipeline.application.use_nvmultiurisrcbin", true, another_kind),
          "by its other spelling, whatever its value");
      row(named({"pipeline.source.csv-file-path=/tmp/cameras.csv"}),
          switched("pipeline.source.csv-file-path", true, a_list),
          "a list of sources");
      row(named({at(first, "csv-file-path") + "=/tmp/cameras.csv"}),
          switched(at(first, "csv-file-path"), true, a_list),
          "which any source's section brings");
      row(named({at(discards, "csv-file-path") + "=x"}), "nothing", "and no sink's");
      // BY THE OVERLAY, which the application applies before it switches the sections.
      const auto laid = [](const std::string& section, const std::string& settings) {
        return "pipeline:\n  " + section + ": {" + settings + "}\n";
      };
      row(named({}, laid(archive, "type: " + std::to_string(static_cast<int>(NV_DS_SINK_FAKE)))),
          switched(at(archive, "type"), false, other_sections),
          "the overlay gives an archive the line's sink's type");
      row(named({}, laid(second, "type: 1")),
          switched(at(second, "type"), false, other_sections),
          "the overlay retypes a camera");
      row(named({}, laid(archive, "enable: 1")), "nothing", "the overlay's switch of a section that has a type");
      row(named({}, laid(second, "enable: 0")), "nothing", "and of a camera: the switching writes both over");
      row(named({}, laid("sink9", "enable: 1")),
          switched("pipeline.sink9.enable", false, untyped),
          "the overlay's switch of a section it makes without a type");
      row(named({}, laid("source9", "enable: 1, uri: 'file:///x'")),
          switched("pipeline.source9.enable", false, untyped),
          "and of a source it makes");
      row(named({}, laid("sink9", "enable: 1, type: 3")),
          switched("pipeline.sink9.type", false, other_sections),
          "one it makes with a type is refused for the type");
      row(named({}, laid(first, "config-file: other.yaml")),
          switched(at(first, "config-file"), false, own_file),
          "the overlay's file of a camera's section");
      row(named({}, laid(discards, "config_file: other.yaml")),
          switched(at(discards, "config_file"), false, own_file),
          "and of a sink's, by its other spelling");
      row(named({}, laid(discards, "sync: 0")), "nothing", "another key of a sink by the overlay");
      row(named({}, "pipeline:\n  application: {use-nvmultiurisrcbin: 1}\n"),
          switched("pipeline.application.use-nvmultiurisrcbin", false, another_kind),
          "nvmultiurisrcbin by the overlay");
      // An option and the overlay name one key: the option's is what stands.
      row(named({at(archive, "enable") + "=1"}, laid(archive, "enable: 0")),
          switched(at(archive, "enable"), true, after),
          "a switch by both is the option's");
      // A KEY AS IT IS WRITTEN is not the setting. The resolver's setter and the application's drop an empty
      // component of a key, so each of these spellings is the archive's switch, and the camera's: the leaf is
      // the options' by the setting it is, and is refused as the plain spelling is.
      const auto spelled = [](const std::string& section, const char* key) {
        return std::vector<std::string>{
            "pipeline.." + section + "." + key,
            ".pipeline." + section + "." + key,
            "pipeline." + section + "." + key + ".",
            "pipeline." + section + ".." + key,
            "..pipeline.." + section + ".." + key + ".."};
      };
      for (const std::string& written : spelled(archive, "enable"))
        row(named({written + "=1"}),
            switched(at(archive, "enable"), true, after),
            "an archive switched on by the key " + written);
      for (const std::string& written : spelled(second, "enable"))
        row(named({written + "=0"}),
            switched(at(second, "enable"), true, after),
            "a camera switched off by the key " + written);
      for (const std::string& written : spelled(discards, "type"))
        row(named({written + "=3"}),
            switched(at(discards, "type"), true, after),
            "the line's sink retyped by the key " + written);
      // And beside the overlay's switch of the same section, which by itself is written over: the option's
      // stands, however its key is spelled.
      row(named({"pipeline.." + archive + ".enable=1"}, laid(archive, "enable: 0")),
          switched(at(archive, "enable"), true, after),
          "a switch by the overlay and by an option whose key has an empty component is the option's");
      // The stitching benchmark's line: a sink's switch and type are the application's own to set, after
      // everything of the launch. Its sources are not, and nothing else of a sink is: a sink's own file by
      // the overlay is loaded before the shaping, and is asked as on any line.
      row(named({at(archive, "enable") + "=1"}, {}, true), "nothing", "the benchmark's line and a sink's switch");
      row(named({}, laid(archive, "type: 1"), true), "nothing", "and a sink's type by the overlay");
      row(named({}, laid("sink9", "enable: 1"), true),
          "nothing",
          "and the overlay's switch of a sink without a type: the shaping switches every sink");
      row(named({at(second, "enable") + "=0"}, {}, true),
          switched(at(second, "enable"), true, after),
          "the benchmark's line and a camera switched off");
      row(named({}, laid(discards, "config-file: none.yaml"), true),
          switched(at(discards, "config-file"), false, own_file),
          "the benchmark's line and the overlay's file of the sink that discards");
      row(named({}, laid(archive, "config_file: none.yaml"), true),
          switched(at(archive, "config_file"), false, own_file),
          "and of another sink, by the other spelling");
      row(named({}, laid(first, "config-file: none.yaml"), true),
          switched(at(first, "config-file"), false, own_file),
          "and of a camera's section");
      // A layer below the launch's own is in the document before the sections are switched: not asked.
      {
        const fs::path settings = root / "games" / "game" / "_hockeymon" / "config.yaml";
        std::string before;
        {
          std::ifstream input(settings, std::ios::binary);
          before.assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        }
        YAML::Node game = YAML::Load(before);
        game["pipeline"][archive]["enable"] = 1;
        std::ofstream(settings) << game;
        row(named({}), "nothing", "a sink's switch by the game's own settings");
        // Nor is its type, which only the launch's own overlay is asked for: the game's is the type the
        // sections are switched by.
        game["pipeline"][archive]["type"] = plain->configuration.values["pipeline"][archive]["type"].as<int>();
        std::ofstream(settings) << game;
        row(named({}), "nothing", "a sink's type by the game's own settings");
        // The stitching benchmark's shaping leaves the stitcher and the cameras as the document has them: a
        // section that is on and is no sink does not make the sinks the launch's to switch.
        YAML::Node stitched = YAML::Load(before);
        stitched["pipeline"]["hmstitcher"]["enable"] = 1;
        stitched["pipeline"][first]["enable"] = 1;
        std::ofstream(settings) << stitched;
        row(named({at(archive, "enable") + "=1"}, {}, true),
            "nothing",
            "the benchmark's line and a sink's switch, the stitcher and a camera on by the game's settings");
        std::ofstream(settings, std::ios::binary) << before;
      }
      // What the stitching benchmark's shaping is asked of need not be a pipeline of sections: a launch whose
      // document has none, and one whose sink's section is a number, are asked as any line and say nothing.
      {
        amd::ProgramLaunch bare = *plain;
        bare.configuration.values = YAML::Load("{}");
        bare.restored.reset();
        row(Said(amd::LineNamesItsSinksOrSources(bare, true)), "nothing", "the benchmark's line of no pipeline");
        amd::ProgramLaunch odd = *plain;
        odd.configuration.values = YAML::Clone(plain->configuration.values);
        odd.restored.reset();
        odd.configuration.values["pipeline"]["sink9"] = 7;
        row(Said(amd::LineNamesItsSinksOrSources(odd, true)),
            "nothing",
            "the benchmark's line and a sink's section that is a number");
      }
      // A key of another top-level section is no sink's and no source's, whatever it looks like from its
      // ninth letter on.
      row(named({"sections.sink5.type=3", "sections.source1.enable=0"}), "nothing", "a key outside the pipeline");

      // What is shaped is then the document switched by type, as the application has it.
      const auto shaped = [&](const std::string& laid_over) -> std::optional<YAML::Node> {
        auto read = Launch("game");
        if (!laid_over.empty()) {
          std::ofstream(overlay) << laid_over;
          read.settings_overlay = overlay.string();
        }
        const auto launch = amd::ResolveProgramLaunch(read);
        fs::remove(overlay);
        if (!launch.ok())
          return std::nullopt;
        const auto made =
            asking::OfALaunch(*launch, "PipelinesOf", [&] { return amd::PipelinesOf(*launch, Program()); });
        if (!made.ok() || made->empty())
          return std::nullopt;
        return made->front().pipeline;
      };
      const auto is = [&](const std::string& laid_over, const std::string& section, const std::string& on) {
        const auto graph = shaped(laid_over);
        return graph && Switch(*graph, section) == on;
      };
      Expect(is({}, first, "1") && is({}, second, "1"), "by type alone both cameras are on");
      Expect(is({}, discards, "1") && is({}, archive, "0"), "and of the sinks the line's alone");
      Expect(
          is(laid(archive, "enable: 1"), archive, "0") && is(laid(second, "enable: 0"), second, "1"),
          "the overlay's switch of a section that has a type is written over by the type");
      // Through the whole question of a line that plays, said before any side is asked.
      row(Said(asked({at(second, "enable") + "=0"}, Program())),
          switched(at(second, "enable"), true, after),
          "a camera switched off on a line that plays");
      row(Said(asked({at(archive, "enable") + "=1"}, Panorama())),
          switched(at(archive, "enable"), true, after),
          "an archive switched on beside the panorama");
    }
  }
}

// The AMD launcher's checks before its drop.
void TheLaunchersChecks(const fs::path& settings, const YAML::Node& saved) {
  const std::string refuses = "a launch the AMD launcher refuses: ";
  const auto turned_down = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? asking::LauncherTurnsDown(*launch, line)
                       : std::optional<std::string>(launch.status().ToString());
  };
  Expect(!turned_down({}, Program()), "a launch that names nothing goes on: " + Said(turned_down({}, Program())));
  // A rotation named where the stitcher would not be given it: the resolver's refusal, for every line.
  const std::vector<std::string> dropped{"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=17"};
  for (const auto& line : {Program(), Panorama(), Panorama(true)}) {
    const auto said = turned_down(dropped, line);
    Expect(
        said && said->rfind(refuses + "Set the stitched output's rotation with ", 0) == 0,
        "a rotation the stitcher would not be given: " + Said(said));
  }
  // The angle: one NVIDIA does not name, where a mask is made.
  const double angle = 17.123456789;
  const std::vector<std::string> unnamed{"stitching.post_stitch_rotate_degrees=17.123456789"};
  const std::string words = refuses + std::string(hm::program::ValidateMaskRotation(angle).message());
  Expect(!hm::program::ValidateMaskRotation(angle).ok(), "the launcher names no such angle");
  Expect(
      Said(turned_down(unnamed, Program())) == words,
      "an angle NVIDIA does not name: " + Said(turned_down(unnamed, Program())));
  Expect(Said(turned_down(unnamed, Panorama(true))) == words, "and for the panorama with its mask");
  Expect(!turned_down(unnamed, Panorama()), "and not where no mask is made");
  Expect(!turned_down({"stitching.post_stitch_rotate_degrees=17.5"}, Program()), "an angle of six digits goes on");
  {
    amd::CalibratingLine forced = Program();
    forced.forced = true;
    Expect(Said(turned_down(unnamed, forced)) == words, "a forced launch is asked whatever the game holds");
    // A game whose saved output is of that angle: no mask is made again for the angle, so it is not asked;
    // and a forced launch, which makes one, is asked.
    YAML::Node turned = YAML::Clone(saved);
    const auto output =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", angle, 2048, 1024);
    Expect(output.ok(), "an output of that angle has a name: " + output.status().ToString());
    if (output.ok()) {
      turned["rink"]["stitched_output_generation"] = *output;
      std::ofstream(settings) << turned << '\n';
      Expect(
          !turned_down(unnamed, Program()),
          "the saved output is of the launch's angle: " + Said(turned_down(unnamed, Program())));
      Expect(Said(turned_down(unnamed, forced)) == words, "and a forced launch of that game is asked all the same");
      std::ofstream(settings) << saved << '\n';
    }
  }
  // A document that holds what no layer resolves to, a mask's time that is none: the reader's own words.
  {
    auto launch = amd::ResolveProgramLaunch(Launch("game"));
    Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
    if (launch.ok()) {
      launch->configuration.values.reset(YAML::Clone(launch->configuration.values));
      launch->configuration.values["stitching"]["rink_mask_frame_time"] = "soon";
      const auto time = hm::stitching::read_rink_mask_frame_time(launch->configuration.values);
      const auto said = asking::LauncherTurnsDown(*launch, Program());
      Expect(
          !time.ok() && Said(said) == refuses + std::string(time.status().message()),
          "a mask's time that is no time, in the reader's words: " + Said(said));
      Expect(!asking::LauncherTurnsDown(*launch, Panorama()), "and not where no mask is made");
    }
  }
  // The mask's limits, for a mask of a selected time: the game's own settings name one no pass takes.
  {
    YAML::Node limited = YAML::Clone(saved);
    limited["stitching"]["rink_mask_input"]["max_raw_bytes"] = 0;
    std::ofstream(settings) << limited << '\n';
    const std::string limits = refuses + "stitching.rink_mask_input requires positive byte limits";
    Expect(Said(turned_down({}, Program())) == limits, "limits no pass takes: " + Said(turned_down({}, Program())));
    Expect(Said(turned_down({}, Panorama(true))) == limits, "and for the panorama with its mask");
    Expect(!turned_down({}, Panorama()), "and not where no mask is made");
    Expect(
        !turned_down({"stitching.rink_mask_frame_time=auto"}, Program()),
        "and not for a mask of the first frame, which keeps no frame");
    std::ofstream(settings) << saved << '\n';
    Expect(!turned_down({}, Program()), "the game's own limits again");
  }
  // A mask's time that does not read, where a mask is made.
  {
    const auto said = turned_down({"stitching.rink_mask_frame_time=soon"}, Program());
    Expect(
        said &&
            (said->rfind(refuses + "Rink mask frame time must be auto", 0) == 0 ||
             said->find("Rink mask frame time") != std::string::npos),
        "a mask's time that is no time: " + Said(said));
    Expect(!turned_down({"stitching.rink_mask_frame_time=soon"}, Panorama()), "and not where no mask is made");
  }
}

// The tools every solve of a launch's settings runs, each found by the stitching library's rule.
void TheTools(const fs::path& root) {
  struct Tool {
    const char* variable;
    // Whether a solve runs it: with the baseline's mapping and the in-process renderer, with that mapping
    // and Hugin's renderer, and with a mapping that is not Hugin's.
    bool native, hugin, other;
  };
  static constexpr Tool kTools[] = {
      {"HM_PTO_GEN", true, true, true},
      {"HM_AUTOOPTIMISER", true, true, false},
      {"HM_PANO_MODIFY", true, true, false},
      {"HM_PANO_TRAFO", true, false, false},
      {"HM_NONA", false, true, false},
      {"HM_ENBLEND", false, true, false},
  };
  std::map<std::string, std::optional<std::string>> kept;
  for (const Tool& tool : kTools) {
    const char* value = std::getenv(tool.variable);
    kept[tool.variable] = value ? std::optional<std::string>(value) : std::nullopt;
  }
  const fs::path program = root / "a-tool", none = root / "no-tool";
  std::ofstream(program) << "#!/bin/sh\nexit 0\n";
  std::ofstream(none) << "#!/bin/sh\nexit 0\n";
  chmod(program.c_str(), 0755);
  chmod(none.c_str(), 0644);
  const auto document = [](const std::string& mapping, const std::string& renderer) {
    YAML::Node made;
    made["stitching"]["mapping_backend"] = mapping;
    made["stitching"]["canvas_renderer"] = renderer;
    return made;
  };
  const std::string nona = hm::stitching::MappingBackendName(hm::stitching::MappingBackend::kNona);
  const std::string magsac = hm::stitching::MappingBackendName(hm::stitching::MappingBackend::kOpenCvMagsac);
  const YAML::Node native = document(nona, "native"), hugin = document(nona, "hugin"),
                   other = document(magsac, "native");
  for (const Tool& tool : kTools)
    setenv(tool.variable, program.c_str(), 1);
  for (const YAML::Node& launch : {native, hugin, other})
    Expect(!asking::SolveToolMissing(launch), "every tool is found: " + Said(asking::SolveToolMissing(launch)));
  for (const Tool& tool : kTools) {
    setenv(tool.variable, none.c_str(), 1);
    const std::string words =
        std::string("calibrating without Hugin's tools: ") + tool.variable + " is not executable: " + none.string();
    const struct {
      const YAML::Node& launch;
      bool runs;
      const char* what;
    } rows[] = {
        {native, tool.native, "the in-process renderer"},
        {hugin, tool.hugin, "Hugin's renderer"},
        {other, tool.other, "a mapping that is not Hugin's"}};
    for (const auto& row : rows) {
      const auto said = asking::SolveToolMissing(row.launch);
      Expect(
          row.runs ? Said(said) == words : !said,
          std::string(tool.variable) + " that is no program, with " + row.what + ": " + Said(said));
    }
    setenv(tool.variable, program.c_str(), 1);
  }
  // A tool whose variable is not set is found by its name, in /usr/bin or else on the PATH: each of the
  // six by the name the stitching library runs it under.
  {
    const fs::path by_name = root / "tools-by-name";
    fs::create_directories(by_name);
    for (const char* tool : {"pto_gen", "autooptimiser", "pano_modify", "pano_trafo", "nona", "enblend"}) {
      std::ofstream(by_name / tool) << "#!/bin/sh\nexit 0\n";
      chmod((by_name / tool).c_str(), 0755);
    }
    const char* searched = std::getenv("PATH");
    const std::string before = searched ? searched : "";
    setenv("PATH", (by_name.string() + ":" + before).c_str(), 1);
    for (const Tool& tool : kTools) {
      unsetenv(tool.variable);
      for (const YAML::Node& launch : {native, hugin, other})
        Expect(
            !asking::SolveToolMissing(launch),
            std::string(tool.variable) +
                " not set: the tool is found by its name: " + Said(asking::SolveToolMissing(launch)));
      setenv(tool.variable, program.c_str(), 1);
    }
    setenv("PATH", before.c_str(), 1);
  }
  // A framing that crops by the content is rendered by nona and enblend whatever renderer is named, and the
  // in-process renderer's tool is not run for it.
  for (const char* renderer : {"native", "hugin"}) {
    YAML::Node cropped = document(nona, renderer);
    cropped["stitching"]["projection_framing"]["auto_crop"] = true;
    const std::string under = std::string(", a crop by the content under the renderer ") + renderer;
    Expect(
        !asking::SolveToolMissing(cropped),
        "every tool is found" + under + ": " + Said(asking::SolveToolMissing(cropped)));
    for (const char* variable : {"HM_NONA", "HM_ENBLEND"}) {
      setenv(variable, none.c_str(), 1);
      const auto said = asking::SolveToolMissing(cropped);
      Expect(
          Said(said) ==
              std::string("calibrating without Hugin's tools: ") + variable + " is not executable: " + none.string(),
          std::string(variable) + " that is no program" + under + ": " + Said(said));
      setenv(variable, program.c_str(), 1);
    }
    setenv("HM_PANO_TRAFO", none.c_str(), 1);
    Expect(
        !asking::SolveToolMissing(cropped),
        "HM_PANO_TRAFO that is no program" + under +
            ": the in-process renderer is not asked for such a crop: " + Said(asking::SolveToolMissing(cropped)));
    setenv("HM_PANO_TRAFO", program.c_str(), 1);
  }
  // A framing that does not read is the solve's own to refuse: the renderer's tools are asked as without one.
  {
    YAML::Node unread = document(nona, "native");
    unread["stitching"]["projection_framing"] = "a word";
    setenv("HM_NONA", none.c_str(), 1);
    Expect(!asking::SolveToolMissing(unread), "a framing that does not read asks for no tool of a crop");
    setenv("HM_NONA", program.c_str(), 1);
    setenv("HM_PANO_TRAFO", none.c_str(), 1);
    Expect(
        asking::SolveToolMissing(unread).has_value(),
        "a framing that does not read: the in-process renderer's tool is asked");
    setenv("HM_PANO_TRAFO", program.c_str(), 1);
  }
  // A mapping or a renderer that does not read is the solve's own to refuse: the first tool is still asked.
  Expect(!asking::SolveToolMissing(document("no-such-mapping", "native")), "a mapping that is none");
  Expect(!asking::SolveToolMissing(document(nona, "no-such-renderer")), "a renderer that is none");
  setenv("HM_PTO_GEN", none.c_str(), 1);
  Expect(
      asking::SolveToolMissing(document("no-such-mapping", "native")).has_value(),
      "the first tool, whatever the mapping");
  for (const auto& [variable, value] : kept) {
    if (value)
      setenv(variable.c_str(), value->c_str(), 1);
    else
      unsetenv(variable.c_str());
  }

  // The stitching library's four diagnostic switches (SolveSwitchUnknown): a value a solve does not know is
  // refused where the solve begins, by the mapping the baseline has with the in-process renderer and by no
  // other; said in the library's own readers' words.
  {
    const std::string refused = "a solve the stitching library refuses where it begins: ";
    const auto unknown = [](const YAML::Node& launch) {
      return Said(asking::OfNodes({&launch}, "SolveSwitchUnknown", [&] { return amd::SolveSwitchUnknown(launch); }));
    };
    const char* const switches[] = {
        "HM_STITCH_ARTIFACT_FORMAT",
        "HM_STITCH_VALIDATE_STAGED_FILES",
        "HM_STITCH_HANDOFF",
        "HM_STITCH_VERIFY_HANDOFF"};
    for (const char* name : switches)
      unsetenv(name);
    for (const YAML::Node& launch : {native, hugin, other})
      Expect(unknown(launch) == "nothing", "no switch is set: " + unknown(launch));
    for (const char* name : switches) {
      setenv(name, "maybe", 1);
      // What the library's own reader says of the value.
      const bool format = std::string(name) == "HM_STITCH_ARTIFACT_FORMAT";
      const absl::Status says = format ? hm::stitching::PanoramaArtifactFormatFromEnvironment().status()
                                       : hm::stitching::HuginProject::DiagnosticSwitch(name, false).status();
      Expect(!says.ok(), std::string("the library refuses ") + name + "=maybe");
      Expect(
          unknown(native) == refused + std::string(says.message()),
          std::string(name) + " at a value the solve does not know: " + unknown(native));
      Expect(unknown(hugin) == "nothing", std::string(name) + ": a solve that Hugin renders reads no switch");
      Expect(unknown(other) == "nothing", std::string(name) + ": nor one of another mapping");
      Expect(
          unknown(document("no-such-mapping", "native")) == "nothing" &&
              unknown(document(nona, "no-such-renderer")) == "nothing",
          std::string(name) + ": a mapping or a renderer that does not read is the solve's own to refuse");
      for (const char* known : {format ? "classic" : "0", format ? "compact" : "1", ""}) {
        setenv(name, known, 1);
        Expect(unknown(native) == "nothing", std::string(name) + " as `" + known + "` is a value: " + unknown(native));
      }
      unsetenv(name);
    }
  }
}

// What the start-up sees of the calibration a launch makes, and what of it is a later part's, is not
// played yet, or is refused for how the two programs read it.
// A maps' record that names the frame plan its alignment was solved from (`plan`, sixty-four hexadecimal
// digits, or `none`), in the first form of the record that holds one: maps of the whole canvas, 2048 by 1024,
// under no limit, as the fixture's own record has them.
std::string RecordOfAPlan(const std::string& plan) {
  return "version=10\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\nmapping-backend=nona\nprojection=general-panini\n"
         "projection-parameters=100,0,0\nprojection-auto-fov=1\nprojection-horizontal-fov=195\n"
         "projection-auto-canvas=1\nprojection-auto-crop=0\ncamera-configuration=auto\n"
         "camera-horizontal-fov=125\ncamera-vertical-fov=70\ncontrol-point-matcher=akaze-hamming\n"
         "akaze-calibration-fingerprint=absent\nprojection-rotation-0=0\nprojection-rotation-1=0\n"
         "projection-rotation-2=0\nprojection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\n"
         "projection-crop-3=1\ncontrol-point-resolution=2k\ncalibration-frame-selection=" +
      plan + "\ncalibration-frame-diagnostics=representative=0;pooled=0;accepted=10\n";
}

void TheSight(const fs::path& settings, const fs::path& state, const fs::path& home, const YAML::Node& saved) {
  // A reading as text: what is made, whether in the launch's own graph, and why.
  const auto told = [](const absl::StatusOr<amd::SeenCalibration>& seen) {
    if (!seen.ok())
      return "error: " + std::string(seen.status().message());
    return std::string(seen->solves ? "solves " : "") + (seen->reframes ? "reframes " : "") +
        (seen->masks ? "masks " : "") + (seen->in_its_own_graph ? "own " : "") + "[" + seen->why + "]";
  };
  const auto see = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line, bool asked = false) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? told(asking::SeeCalibration(*launch, line, asked))
                       : "unresolved: " + launch.status().ToString();
  };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  // Of a solve the start-up sees: whether the configurator takes the saved output out of its document ahead
  // of it, the scoreboard's corners with it (SeenCalibration::retires_the_saved_output_first).
  const auto first = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    const auto seen = asking::SeeCalibration(*launch, line, false);
    if (!seen.ok())
      return "error: " + std::string(seen.status().message());
    return std::string(!seen->solves ? "no solve" : seen->retires_the_saved_output_first ? "retires" : "keeps");
  };
  // Of a solve that is said to leave the document its corners: whether it is of the one form a launch has
  // shown to (SeenCalibration::shown_to_keep_the_saved_output).
  const auto shown = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    const auto seen = asking::SeeCalibration(*launch, line, false);
    if (!seen.ok())
      return "error: " + std::string(seen.status().message());
    if (!seen->solves)
      return std::string("no solve");
    return std::string(seen->retires_the_saved_output_first ? "retires" : "keeps") +
        (seen->shown_to_keep_the_saved_output ? ", shown" : ", not shown");
  };
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  // The game with its saved state changed: `status`, `stale_from`, the mask's status and the mark that the
  // generation's files are removed (`artifacts_invalidated`), each left out where it is empty.
  const auto stated = [&](const std::string& status,
                          const std::string& from,
                          const std::string& mask,
                          const std::string& removed = "") {
    YAML::Node game = YAML::Clone(saved);
    YAML::Node calibration = game["hstream_ui"]["stitching_calibration"];
    for (const auto& [key, value] :
         {std::pair<std::string, std::string>{"status", status},
          {"stale_from", from},
          {"rink_mask_status", mask},
          {"artifacts_invalidated", removed}}) {
      if (value.empty())
        calibration.remove(key);
      else
        calibration[key] = value;
    }
    return game;
  };
  // The same without its owner.
  const auto unowned = [](YAML::Node game) {
    game["hstream_ui"]["stitching_calibration"].remove("invalidation_id");
    return game;
  };
  const auto unmarked = [](const std::string& stage) {
    return "the calibration is pending under its owner and its files are not yet removed (stage " + stage + ")";
  };
  const auto forced = [](amd::CalibratingLine line) {
    line.forced = true;
    return line;
  };
  const auto named = [](amd::CalibratingLine line, const std::string& reference) {
    line.reference = reference;
    return line;
  };
  const std::string first_frame = "stitching.rink_mask_frame_time=auto";
  const std::string other_time = "the saved rink mask is of another frame time";

  // The game as it is saved: nothing is made, whatever the line.
  for (const auto& line : {Program(), Panorama(), Panorama(true)})
    row(see({}, line), "[]", "a calibrated game calibrates nothing");
  // A forced launch makes the alignment, and the mask where the line makes one: in passes of their own
  // where the mask is of a selected time, in the launch's own graph else.
  row(see({}, forced(Program())), "solves masks [--force-reconfigure]", "a forced Program launch");
  row(see({}, forced(Panorama())), "solves own [--force-reconfigure]", "a forced launch of the panorama alone");
  row(see({}, forced(Panorama(true))), "solves masks [--force-reconfigure]", "a forced panorama with its mask");
  row(see({first_frame}, forced(Program())),
      "solves masks own [--force-reconfigure]",
      "a forced Program launch with a mask of the first frame");
  // A forced line's clean takes the saved output out first; a game that calibrates nothing has no solve.
  row(first({first_frame}, forced(Program())), "retires", "a forced launch retires the saved output first");
  row(first({}, Program()), "no solve", "a calibrated game has no solve to retire for");
  // A mask's time that an earlier launch generated into the game's settings is not the launch's: the
  // configurator takes it back before it resolves the launch, so what is seen, and the graphs the launch can
  // make, are of the layers' time. Here the generated time is the first frame's and the layers' a selected one.
  {
    YAML::Node generated = YAML::Clone(saved);
    generated["stitching"]["rink_mask_frame_time"] = "auto";
    generated["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "auto";
    write(generated);
    row(see({}, forced(Program())),
        "solves masks [--force-reconfigure]",
        "a generated first-frame time is taken back: a forced launch calibrates in passes");
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    Expect(launch.ok() && launch->restored.has_value(), "the game with a generated mask's time is resolved twice");
    if (launch.ok()) {
      const auto graphs =
          asking::OfALaunch(*launch, "PipelinesOf", [&] { return amd::PipelinesOf(*launch, Program()); });
      Expect(
          graphs.ok() && graphs->size() == 2,
          "and its graphs are the launch's own and a pass of a mask of a selected time: " +
              (graphs.ok() ? std::to_string(graphs->size()) : graphs.status().ToString()));
    }
    write(saved);
  }
  // A completion a desktop asks for, of a game that needs none: in the launch's own graph.
  row(see({}, Program(), true),
      "own [a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)]",
      "a completion asked of a calibrated game");
  row(see({}, forced(Program()), true),
      "solves masks [--force-reconfigure]",
      "a completion asked of a launch that solves in passes is made in the passes");
  // A mask of another frame time than the saved one's: the mask alone.
  row(see({"stitching.rink_mask_frame_time=-2"}, Program()), "masks [" + other_time + "]", "a mask of another time");
  row(see({first_frame}, Program()), "masks own [" + other_time + "]", "a mask of the first frame over a timed one");
  row(see({first_frame}, Panorama()), "[]", "the panorama alone makes no mask, whatever its time");
  row(see({first_frame}, Panorama(true)), "masks own [" + other_time + "]", "the panorama with its mask does");
  // The saved state, where the game has one.
  //
  // PENDING UNDER ITS OWNER, ITS FILES NOT MARKED AS REMOVED: the configurator removes the generation's
  // files whatever its stage and makes its alignment again, from its input, or from its control points on
  // where the stage is `features`. Each fixture writes the state its row names: an owner (the fixture's game
  // has one), `pending`, the stage, and no mark.
  write(stated("pending", "input", "pending"));
  row(see({}, Program()), "solves masks [" + unmarked("input") + "]", "pending from the input, no mark");
  row(first({}, Program()), "retires", "a pending calibration under its owner is cleaned first");
  row(see({}, Panorama()), "solves own [" + unmarked("input") + "]", "and for the panorama");
  write(stated("pending", "features", "pending"));
  row(see({}, Program()), "solves masks [" + unmarked("features") + "]", "from the features, no mark");
  write(stated("pending", "", "pending"));
  row(see({}, Program()), "solves masks [" + unmarked("input") + "]", "pending, no stage named, no mark");
  write(stated("pending", "rink-mask", "pending"));
  row(see({}, Program()),
      "solves masks [" + unmarked("rink-mask") + "]",
      "pending from the mask's stage with no mark, the mask's file there: the calibration is removed whole");
  row(see({}, Panorama()), "solves own [" + unmarked("rink-mask") + "]", "and for the panorama alone");
  row(see({}, Panorama(true)), "solves masks [" + unmarked("rink-mask") + "]", "and for the panorama with its mask");
  // The mark as the configurator reads it: 0 and 1, a YAML boolean, and nothing else.
  for (const char* none : {"false", "0", "no"}) {
    write(stated("pending", "rink-mask", "pending", none));
    row(see({}, Program()),
        "solves masks [" + unmarked("rink-mask") + "]",
        std::string("the mark written as ") + none + " is no mark");
  }
  write(stated("pending", "rink-mask", "pending", "maybe"));
  row(see({}, Program()),
      "error: hstream_ui.stitching_calibration.artifacts_invalidated must be a boolean",
      "a mark that is no boolean does not read");
  {
    YAML::Node listed = stated("pending", "rink-mask", "pending");
    listed["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = YAML::Load("[true]");
    write(listed);
    row(see({}, Program()),
        "error: hstream_ui.stitching_calibration.artifacts_invalidated must be a boolean",
        "nor one that is a list");
  }
  // WITH THE MARK (a desktop's claim, the configurator's own) the stage decides: another stage than the
  // mask's is a solve.
  write(stated("pending", "input", "pending", "true"));
  row(see({}, Program()), "solves masks [the calibration is pending from the stage input]", "pending from the input");
  row(see({}, Panorama()), "solves own [the calibration is pending from the stage input]", "and for the panorama");
  // With the mark nothing is cleaned ahead of that solve. And a forced line's clean is not made where the
  // line names an owner under which the calibration is pending with its files marked as removed, which is a
  // desktop's launch behind its own cleanup; a forced line that names no owner reserves a new one, and cleans.
  row(first({}, Program()), "keeps", "a pending calibration whose files are marked as removed is not cleaned first");
  {
    amd::CalibratingLine owned = forced(Program());
    owned.owner = "an-owner";
    row(first({first_frame}, owned), "keeps", "a forced line that names the owner of a cleaned pending calibration");
    row(first({first_frame}, forced(Program())), "retires", "a forced line that names no owner, of the same game");
    owned.owner = "";
    row(first({first_frame}, owned), "retires", "a forced line whose owner is the empty word names none");
    write(stated("pending", "input", "pending"));
    owned.owner = "an-owner";
    row(first({first_frame}, owned), "retires", "a forced line that names the owner of a pending one, unmarked");
    // The mark is a pending calibration's: the configurator reads it of no other status, so a forced line that
    // names the owner of a calibration saved as complete is cleaned for, whatever mark its state carries.
    write(stated("complete", "", "complete", "true"));
    row(first({first_frame}, owned),
        "retires",
        "a forced line that names the owner of a complete calibration whose state carries the mark");
    write(stated("pending", "input", "pending", "true"));
  }
  write(stated("pending", "features", "pending", "true"));
  row(see({}, Program()), "solves masks [the calibration is pending from the stage features]", "from the features");
  write(stated("pending", "", "pending", "true"));
  row(see({}, Program()), "solves masks [the calibration is pending from the stage input]", "pending, no stage named");
  // And the mask's stage is decided by the mask: what the saved state says of the mask beside a mask that is
  // there and is the launch's makes none, and the configurator plays it.
  for (const char* marked : {"true", "1", "yes"}) {
    write(stated("pending", "rink-mask", "pending", marked));
    row(see({}, Program()),
        "[]",
        std::string("pending from the mask's stage, marked as ") + marked + ", the mask's file there: played");
  }
  write(stated("pending", "rink-mask", "complete", "true"));
  row(see({}, Program()), "[]", "whatever the mask's own status says");
  write(stated("pending", "rink-mask", "pending", "true"));
  row(see({}, Panorama()), "[]", "the panorama alone makes no mask");
  row(see({}, Panorama(true)), "[]", "and the panorama with its mask plays the one that is there");
  row(see({}, Program(), true),
      "own [a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)]",
      "a completion a desktop asks for of such a game is one in the launch's own graph");
  {
    // With the mask's file gone, as a desktop that marked the game leaves it, the mask is made.
    const fs::path mask = state / "rink_mask_0.png";
    fs::remove(mask);
    row(see({}, Program()),
        "masks [no saved rink mask]",
        "pending from the mask's stage, marked, the mask's file gone");
    row(see({}, Panorama(true)), "masks [no saved rink mask]", "and for the panorama with its mask");
    std::ofstream(mask) << "a mask";
  }
  // A PENDING STATE WITHOUT AN OWNER has no generation the configurator could remove: its stage decides,
  // with the mark and without.
  write(unowned(stated("pending", "rink-mask", "pending")));
  row(see({}, Program()), "[]", "pending from the mask's stage under no owner, no mark: the mask decides");
  write(unowned(stated("pending", "input", "pending")));
  row(see({}, Program()),
      "solves masks [the calibration is pending from the stage input]",
      "pending from the input under no owner");
  write(stated("failed", "", "complete"));
  row(see({}, Program()), "solves masks [status failed]", "a calibration that failed");
  write(stated("", "", "complete"));
  row(see({}, Program()), "solves masks [status none]", "a saved state without a status");
  // What a completion a desktop asked for leaves in a complete calibration: the mask's status pending, the
  // mask as it was. The configurator plays the mask it finds.
  write(stated("complete", "", "pending"));
  row(see({}, Program()), "[]", "a complete calibration whose mask's status is pending, the mask there");
  write(stated("complete", "", "omitted"));
  row(see({}, Program()), "[]", "and one whose mask's status is omitted, the mask there");
  row(see({}, Panorama()), "[]", "neither is the panorama's to make");
  // THE MASK'S OTHER CONDITIONS, each by itself on the calibrated game: where the configurator would not
  // play the saved mask, the mask alone is made. A mask of a selected time has the time of its frame and
  // each camera's frame, the settings name the stitched output it is of, and the frame it was made from is
  // kept in the store.
  write(saved);
  {
    const auto with = [&](const std::function<void(YAML::Node)>& edit) {
      YAML::Node game = YAML::Clone(saved);
      edit(game["rink"]);
      write(game);
    };
    const std::string no_record =
        "masks [the saved rink mask has no record of the frame it was made from (rink.mask_frame)]";
    const std::string no_cameras =
        "masks [the saved rink mask's record of its cameras' frames does not read (rink.mask_frame.sources)]";
    const std::string unread = "masks [the record of the saved rink mask does not read (rink.mask_frame)]";
    const std::string no_output =
        "masks [the game's settings name no stitched output for the saved rink mask (rink.stitched_output_generation)]";
    const std::string no_name = "masks [the saved rink mask names no kept frame (rink.mask_frame.input_id)]";
    const std::string not_kept = "masks [the frame the saved rink mask was made from is not kept (rink-mask-input)]";
    row(see({}, Program()), "[]", "the game as it is saved plays its mask");
    // THE REVIEW the environment asks for, the library's first condition: with the variable at exactly 1 a
    // saved mask that is not marked reviewed is not played, on either line that makes a mask.
    {
      const std::string unreviewed =
          "masks [the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review "
          "(rink.mask_frame.manually_reviewed)]";
      setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
      row(see({}, Program()), unreviewed, "the review asked, the mask not marked: Program's line");
      row(see({}, Panorama(true)), unreviewed, "and the panorama's line with its mask");
      row(see({}, Panorama()), "[]", "which the panorama alone does not ask");
      // The mark as the library's visit reads it: a boolean of the frame's record, none where it is none.
      for (const char* mark : {"true", "yes", "on", "True"}) {
        const std::string text = mark;
        with([&](YAML::Node rink) { rink["mask_frame"]["manually_reviewed"] = YAML::Load(text); });
        row(see({}, Program()), "[]", "a mask marked " + text + " is played under the review's variable");
        row(see({}, Panorama(true)), "[]", "and by the panorama's line with its mask");
      }
      for (const char* mark : {"false", "0", "1", "reviewed", "[true]", "{a: true}", "~"}) {
        const std::string text = mark;
        with([&](YAML::Node rink) { rink["mask_frame"]["manually_reviewed"] = YAML::Load(text); });
        row(see({}, Program()), unreviewed, "a mark of " + text + " is no mark");
      }
      // The variable as the library reads it: exactly 1.
      write(saved);
      for (const char* other : {"0", "", "true", "yes", "2", "01", " 1"}) {
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", other, 1);
        row(see({}, Program()), "[]", std::string("the variable as `") + other + "` asks for no review");
      }
      unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
      row(see({}, Program()), "[]", "no review asked, the mask not marked");
    }
    with([](YAML::Node rink) { rink["mask_frame"].remove("recording_time_ns"); });
    row(see({}, Program()), no_record, "a timed mask without the time of its frame");
    row(see({}, Panorama(true)), no_record, "and for the panorama with its mask");
    row(see({}, Panorama()), "[]", "which the panorama alone does not ask");
    with([](YAML::Node rink) { rink["mask_frame"]["recording_time_ns"] = "18446744073709551615"; });
    row(see({}, Program()), no_record, "a time that is the largest number");
    with([](YAML::Node rink) { rink["mask_frame"]["recording_time_ns"] = YAML::Load("[1]"); });
    row(see({}, Program()), no_record, "a time that is a list");
    with([](YAML::Node rink) { rink["mask_frame"]["recording_time_ns"] = "soon"; });
    row(see({}, Program()), unread, "a time that is a word");
    with([](YAML::Node rink) { rink["mask_frame"].remove("sources"); });
    row(see({}, Program()), no_record, "no cameras' frames");
    with([](YAML::Node rink) { rink["mask_frame"]["sources"] = YAML::Load("[{video: left.mp4, seconds: 0.1}]"); });
    row(see({}, Program()), no_record, "one camera's frame");
    with([](YAML::Node rink) { rink["mask_frame"]["sources"] = YAML::Load("{video: left.mp4}"); });
    row(see({}, Program()), no_record, "cameras' frames that are no list");
    for (const auto& [source, what] :
         {std::pair<const char*, const char*>{"5", "a camera's frame that is a number"},
          {"{seconds: 0.1}", "one without its recording"},
          {"{video: '', seconds: 0.1}", "one whose recording has no name"},
          {"{video: [left.mp4], seconds: 0.1}", "one whose recording is a list"},
          {"{video: left.mp4}", "one without its second"},
          {"{video: left.mp4, seconds: -0.1}", "one at a second below nought"},
          {"{video: left.mp4, seconds: .inf}", "one at no finite second"}}) {
      const std::string entry = source;
      with([&](YAML::Node rink) { rink["mask_frame"]["sources"][1] = YAML::Load(entry); });
      row(see({}, Program()), no_cameras, what);
    }
    with([](YAML::Node rink) { rink["mask_frame"]["sources"][1] = YAML::Load("{video: right.mp4, seconds: 0}"); });
    row(see({}, Program()), "[]", "a camera's frame at second nought is a frame");
    with([](YAML::Node rink) { rink["mask_frame"]["sources"][1]["seconds"] = "soon"; });
    row(see({}, Program()), unread, "one at a second that is a word");
    with([](YAML::Node rink) { rink.remove("stitched_output_generation"); });
    row(see({}, Program()), no_output, "no stitched output named");
    with([](YAML::Node rink) { rink["stitched_output_generation"] = YAML::Load("[an output]"); });
    row(see({}, Program()), no_output, "an output's name that is a list");
    with([](YAML::Node rink) { rink["stitched_output_generation"] = YAML::Node(); });
    row(see({}, Program()), no_output, "an output's name that is null");
    with([](YAML::Node rink) { rink["mask_frame"].remove("input_id"); });
    row(see({}, Program()), no_name, "no kept frame named");
    with([](YAML::Node rink) { rink["mask_frame"]["input_id"] = YAML::Load("[a]"); });
    row(see({}, Program()), no_name, "a kept frame's name that is a list");
    with([](YAML::Node rink) { rink["mask_frame"]["input_id"] = "no-such-name"; });
    row(see({}, Program()), not_kept, "a name the store does not take");
    with([](YAML::Node rink) { rink["mask_frame"]["input_id"] = std::string(64, 'b'); });
    row(see({}, Program()), not_kept, "a frame that is not in the store");
    write(saved);
    for (const char* file : {"input.tiff", "manifest.yaml"}) {
      const fs::path kept = state / "rink-mask-input" / kKeptFrame / file;
      fs::rename(kept, kept.string() + ".kept");
      row(see({}, Program()), not_kept, std::string("the kept frame without its ") + file);
      fs::rename(kept.string() + ".kept", kept);
    }
    {
      const fs::path mark = state / "rink-mask-input" / kKeptFrame / ".rink-mask-input";
      std::ofstream(mark) << "another store's";
      row(see({}, Program()), not_kept, "a kept frame without the store's mark");
      std::ofstream(mark) << "hstream-rink-mask-input-v1\n";
    }
    row(see({}, Program()), "[]", "the game as it was saved plays its mask again");
    // A mask of the first frame has no frame's time and keeps no frame: its record is its selection, and
    // the output it is of is named.
    {
      YAML::Node first = YAML::Clone(saved);
      first["stitching"]["rink_mask_frame_time"] = "auto";
      first["rink"]["mask_frame"] = YAML::Load("{selection: auto}");
      write(first);
      row(see({}, Program()), "[]", "a first-frame mask with its selection and its output is played");
      first["rink"].remove("mask_frame");
      write(first);
      row(see({}, Program()), "[]", "and one made before its frame was recorded");
      first["rink"]["mask_frame"] = YAML::Load("[1]");
      write(first);
      row(see({}, Program()),
          "masks own [the record of the saved rink mask's frame is no map (rink.mask_frame)]",
          "a record of the frame that is a list");
      first["rink"]["mask_frame"] = YAML::Load("{selection: auto}");
      first["rink"].remove("stitched_output_generation");
      write(first);
      row(see({}, Program()),
          "masks own [the game's settings name no stitched output for the saved rink mask "
          "(rink.stitched_output_generation)]",
          "a first-frame mask without its output's name is made in the launch's own graph");
    }
    write(saved);
  }
  {
    YAML::Node list = YAML::Clone(saved);
    list["hstream_ui"]["stitching_calibration"]["status"] = YAML::Load("[complete]");
    write(list);
    row(see({}, Program()),
        "error: hstream_ui.stitching_calibration.status must be text",
        "a status that is a list does not read");
  }
  // THE FORM A LAUNCH HAS SHOWN to keep the saved output in the configurator's document
  // (shown_to_keep_the_saved_output): a calibration saved as complete under an owner, none of its six mapping
  // files left, at the game's own reference and the saved maps' own canvas width, on a launch that does not
  // turn the saved output. Every other solve that is not said to retire first is one no launch has played:
  // on a launch that also turns, for which the configurator's rotation rule takes the saved output out by the
  // code; on a line of another reference; of a calibration that is pending, marked or not; of one that saves
  // no owner.
  {
    const std::vector<std::string> maps{
        "mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"};
    write(saved);
    row(shown({}, Program()), "no solve", "a calibrated game with all its files has no solve to show");
    fs::rename(state / maps[0], state / (maps[0] + ".kept"));
    row(shown({}, Program()),
        "retires, not shown",
        "one mapping file missing of six is retired first, and is not the form");
    for (std::size_t index = 1; index < maps.size(); ++index)
      fs::rename(state / maps[index], state / (maps[index] + ".kept"));
    row(shown({}, Program()), "keeps, shown", "complete under its owner, none of the six mapping files left");
    row(shown({first_frame}, Program()), "keeps, shown", "the same with a rink mask of the first frame");
    row(shown({}, Panorama()), "keeps, shown", "and on the panorama's line");
    row(shown({"stitching.post_stitch_rotate_degrees=1.5"}, Program()),
        "keeps, not shown",
        "the same on a launch that also turns the saved output");
    row(shown({}, named(Program(), "00:00:05")), "keeps, not shown", "the same on a line of another reference");
    write(unowned(YAML::Clone(saved)));
    row(shown({}, Program()), "keeps, not shown", "the same of a calibration that saves no owner");
    write(stated("pending", "input", "pending"));
    row(shown({}, Program()), "keeps, not shown", "the same of a calibration pending under its owner, unmarked");
    write(stated("pending", "input", "pending", "true"));
    row(shown({}, Program()), "keeps, not shown", "the same of a pending calibration that carries the mark");
    write(stated("failed", "", "complete"));
    row(shown({}, Program()), "keeps, not shown", "the same of a status that is neither pending nor complete");
    for (const std::string& name : maps)
      fs::rename(state / (name + ".kept"), state / name);
    write(saved);
    // With every file there the other solves are none a launch has shown either.
    row(shown({}, named(Program(), "00:00:05")), "keeps, not shown", "a line's other reference over all the files");
  }
  // A game without a saved state is calibrated by its files, as the application leaves one it calibrated
  // without an owner.
  {
    YAML::Node unstated = YAML::Clone(saved);
    unstated.remove("hstream_ui");
    write(unstated);
    for (const auto& line : {Program(), Panorama(), Panorama(true)})
      row(see({}, line), "[]", "a game with its files and no saved state calibrates nothing");
    fs::rename(state / "rink_mask_0.png", state / "rink_mask_0.kept");
    row(see({}, Program()), "masks [no saved rink mask]", "the same game without its mask");
    row(see({}, Panorama()), "[]", "which the panorama alone does not make");
    fs::rename(state / "rink_mask_0.kept", state / "rink_mask_0.png");
    fs::rename(state / "seam_file.png", state / "seam_file.kept");
    row(see({}, Program()), "solves masks [a file of the alignment is missing]", "without a file of its alignment");
    row(see({}, Panorama()), "solves own [a file of the alignment is missing]", "and for the panorama");
    // The configurator's canvas check asks for a new generation, and drops the saved output for it, only
    // while a mapping file is left: with the six gone nothing is retired ahead of the solve.
    row(first({}, Program()), "retires", "a file of the alignment missing while the mapping files are there");
    fs::rename(state / "seam_file.kept", state / "seam_file.png");
    const std::vector<std::string> maps{
        "mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"};
    fs::rename(state / maps[0], state / (maps[0] + ".kept"));
    row(first({}, Program()), "retires", "one mapping file missing of six");
    for (std::size_t index = 1; index < maps.size(); ++index)
      fs::rename(state / maps[index], state / (maps[index] + ".kept"));
    row(see({}, Program()), "solves masks [a file of the alignment is missing]", "without its six mapping files");
    row(first({}, Program()), "keeps", "none of the six mapping files left: nothing is retired first");
    for (const std::string& name : maps)
      fs::rename(state / (name + ".kept"), state / name);
    YAML::Node uncounted = YAML::Clone(unstated);
    uncounted["game"]["stitching"].remove("frame_offsets");
    write(uncounted);
    row(see({}, Program()), "solves masks [no saved cameras]", "without its cameras' offsets");
    row(first({}, Program()), "keeps", "a game without its saved cameras: no launch has shown what is retired");
    write(YAML::Load("{}"));
    row(see({}, Program()), "solves masks [no saved cameras]", "a game whose settings hold nothing");
  }
  // The saved state's shape: one that is no map does not read, on a forced line too, which asks nothing
  // else of the game; one that is null is none; and a status that is null is no status.
  {
    YAML::Node scalar = YAML::Clone(saved);
    scalar["hstream_ui"]["stitching_calibration"] = "none";
    write(scalar);
    row(see({}, forced(Program())),
        "error: hstream_ui.stitching_calibration must be a map",
        "a saved state that is no map, on a forced line");
    YAML::Node null = YAML::Clone(saved);
    null["hstream_ui"]["stitching_calibration"] = YAML::Node();
    write(null);
    row(see({}, Program()), "[]", "a saved state that is null is none");
    YAML::Node unsaid = YAML::Clone(saved);
    unsaid["hstream_ui"]["stitching_calibration"]["status"] = YAML::Node();
    write(unsaid);
    row(see({}, Program()), "solves masks [status none]", "a status that is null is no status");
    write(saved);
  }
  // A mask's time that does not read.
  {
    const std::string unread = see({"stitching.rink_mask_frame_time=soon"}, Program());
    Expect(
        unread.rfind("error: Rink mask frame time must be auto", 0) == 0 || unread.rfind("unresolved: ", 0) == 0,
        "a mask's time that is no time does not read: " + unread);
  }
  // What no layer resolves to, each in its reader's words: a mask's time that is none; a saved mask's time
  // that is a list, where the launch's own is a time; a reference of the line that is no time; and, for a
  // line that names a reference, a time of the layers below the game and one of the game's that is none.
  write(saved);
  {
    const auto unread = [&](const std::function<void(amd::ProgramLaunch&)>& edit, const amd::CalibratingLine& line) {
      const auto launch = Edited(edit);
      return launch ? told(asking::SeeCalibration(*launch, line, false)) : std::string("unresolved");
    };
    const auto none = hm::stitching::ParseRinkMaskFrameTime("soon");
    row(unread(
            [](amd::ProgramLaunch& launch) {
              launch.configuration.values["stitching"]["rink_mask_frame_time"] = "soon";
            },
            Program()),
        "error: " + std::string(none.status().message()),
        "a mask's time that is no time");
    row(unread(
            [](amd::ProgramLaunch& launch) {
              launch.configuration.values["stitching"]["rink_mask_frame_time"] = "soon";
            },
            Panorama()),
        "error: " + std::string(none.status().message()),
        "and on a line that makes no mask");
    row(unread(
            [](amd::ProgramLaunch& launch) { launch.saved["stitching"]["rink_mask_frame_time"] = YAML::Load("[1]"); },
            Program()),
        "error: stitching.rink_mask_frame_time must be a time, auto or null",
        "a saved mask's time that is a list");
    row(see({}, named(Program(), "soon")),
        "error: Program startup configuration: Expected HH:MM:SS or HH:MM:SS.mmm: soon",
        "a reference of the line that is no time");
    const YAML::Node untimed = YAML::Load("stitching: {stitch_frame_time: soon}");
    const auto no_time = hm::stitching::private_stitch_frame_time(untimed);
    Expect(!no_time.ok() && !none.ok(), "the stitching library reads no time of the word");
    row(unread(
            [&](amd::ProgramLaunch& launch) { launch.lower.reset(YAML::Clone(untimed)); },
            named(Program(), "00:00:05")),
        "error: " + std::string(no_time.status().message()),
        "a time of the layers below the game that is none");
    row(unread(
            [](amd::ProgramLaunch& launch) { launch.saved["stitching"]["stitch_frame_time"] = "soon"; },
            named(Program(), "00:00:05")),
        "error: " + std::string(no_time.status().message()),
        "a time of the game's own that is none");
  }
  // A reference the line names: another time than the game's is a solve; the game's own is none. The game's
  // time is the layers' below it (the baseline's beginning) until the game saves one.
  write(saved);
  const std::string another = "the line's reference is another time than the calibration's (--stitch-frame-time)";
  row(see({}, named(Program(), "00:00:05")), "solves masks [" + another + "]", "a reference the game does not have");
  row(see({}, named(Panorama(), "00:00:05.000")), "solves own [" + another + "]", "and for the panorama");
  row(first({}, named(Program(), "00:00:05")),
      "keeps",
      "a line's other reference: no launch has shown what is retired");
  row(see({}, named(Program(), "00:00:00")), "[]", "the reference the layers below the game give");
  row(see({}, named(Program(), "00:00:00.000")), "[]", "the same time spelled otherwise");
  {
    YAML::Node timed = YAML::Clone(saved);
    timed["stitching"]["stitch_frame_time"] = "00:00:05";
    write(timed);
    row(see({}, named(Program(), "00:00:05")), "[]", "the reference the game saved");
    row(see({}, named(Program(), "00:00:00")), "solves masks [" + another + "]", "the beginning, over a saved one");
    row(see({}, Program()), "[]", "and a line that names none");
    // A time of the game's that is none does not read.
    timed["stitching"]["stitch_frame_time"] = "soon";
    write(timed);
    {
      const std::string unread = see({}, named(Program(), "00:00:05"));
      Expect(
          unread.rfind("error: ", 0) == 0 || unread.rfind("unresolved: ", 0) == 0,
          "a saved reference that is no time does not read: " + unread);
    }
    write(saved);
  }
  // The reference a saved calibration is bound to (its claim's, under the calibration's own owner) decides
  // alone where it is the line's; else the game's own key is the game's time, and else the bound one.
  {
    YAML::Node bound = YAML::Clone(saved);
    bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "solve";
    bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = "00:00:30";
    write(bound);
    row(see({}, named(Program(), "00:00:30")), "[]", "the reference the calibration is bound to");
    row(see({}, named(Program(), "00:00:30.000")), "[]", "spelled otherwise");
    row(see({}, named(Program(), "00:00:10")), "solves masks [" + another + "]", "another than the bound one");
    row(see({}, named(Program(), "00:00:00")), "solves masks [" + another + "]", "the beginning, over a bound one");
    row(see({}, Program()), "[]", "a bound calibration and a line that names none");
    // The game's own key beside it, the same time: the bound one still decides for its own time, and the
    // game's key for another.
    bound["stitching"]["stitch_frame_time"] = "00:00:30";
    write(bound);
    row(see({}, named(Program(), "00:00:30")), "[]", "the bound reference, which the game's key repeats");
    row(see({}, named(Program(), "00:00:10")), "solves masks [" + another + "]", "another than both");
    // The game's key at another time than the bound one: the stitching library's own refusal.
    bound["stitching"]["stitch_frame_time"] = "00:00:05";
    write(bound);
    row(see({}, named(Program(), "00:00:05")),
        "error: Stitch-frame time differs from the reserved calibration reference",
        "a game's key that is not the bound reference");
    // A claim of another owner binds nothing: the game's time is the layers' below it.
    YAML::Node others = YAML::Clone(saved);
    others["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "another";
    others["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = "00:00:30";
    write(others);
    row(see({}, named(Program(), "00:00:00")), "[]", "a claim of another owner binds no reference");
    row(see({}, named(Program(), "00:00:30")), "solves masks [" + another + "]", "and its time is another");
    write(saved);
  }
  // The layers below the game: the account's settings name the time of a game that names none.
  {
    const fs::path account = home / ".hstream" / "hstream.yaml";
    fs::create_directories(account.parent_path());
    std::ofstream(account) << "stitching: {stitch_frame_time: '00:00:30'}\n";
    row(see({}, named(Program(), "00:00:30")), "[]", "the reference the account's settings give");
    row(see({}, named(Program(), "00:00:00")), "solves masks [" + another + "]", "the beginning, over the account's");
    fs::remove(account);
  }

  // What is a later part's of the unit.
  const auto later = [&](const std::vector<std::string>& options,
                         const amd::CalibratingLine& line,
                         bool asked = false,
                         bool managed = false) -> std::string {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    const auto seen = asking::SeeCalibration(*launch, line, asked);
    if (!seen.ok())
      return "unseen: " + std::string(seen.status().message());
    return Said(asking::CalibrationOfALaterPart(*launch, line, *seen, managed));
  };
  // The fixture's game switches its scoreboard off, and a launch of the baseline draws one. These rows name
  // the launch's own switch: until unit 30d a line that solves was refused here for the corners it retires.
  const std::string undrawn = "pipeline.hmplaycropper.show-scoreboard=0";
  row(later({}, Program()), "nothing", "a calibrated game into the sink that discards");
  row(later({}, Program({"ENCODE_FILE"})), "nothing", "a calibrated game into an archive");
  row(later({undrawn}, forced(Program())), "nothing", "a forced launch into the sink that discards");
  row(later({undrawn}, forced(Program({"ENCODE_FILE"}))), "nothing", "a forced launch in passes, into an archive");
  // An archive or a preview on a launch that calibrates in the graph it asks for (unit 30b): the question
  // says nothing of it, whichever way the launch calibrates there.
  row(later({first_frame}, Program({"ENCODE_FILE"})), "nothing", "a mask of the first frame, into an archive");
  row(later({first_frame}, Program()), "nothing", "the same into the sink that discards");
  row(later({undrawn, first_frame}, forced(Program({"RENDER"}))),
      "nothing",
      "a forced launch with a mask of the first frame, into a preview");
  row(later({}, Program({"ENCODE_FILE"}), true), "nothing", "a completion asked of a calibrated game, into an archive");
  {
    amd::CalibratingLine monitor = forced(Panorama());
    monitor.sinks = {"RENDER"};
    row(later({undrawn}, monitor), "nothing", "a forced panorama under the monitor");
  }
  // A managed run of Program's line that calibrates, in passes or in its own graph (unit 30b): nothing. Of
  // the panorama's line it is refused: that line writes no archive and records nothing.
  row(later({"stitching.rink_mask_frame_time=-2"}, Program({"ENCODE_FILE"}), false, true),
      "nothing",
      "a managed run whose mask is made again, in passes, into an archive");
  row(later({first_frame}, Program({"ENCODE_FILE"}), false, true),
      "nothing",
      "a managed run whose mask is made again in the launch's own graph");
  row(later({undrawn}, forced(Program({"ENCODE_FILE"})), false, true),
      "nothing",
      "a managed run of a forced calibration of Program");
  row(later({undrawn}, forced(Panorama()), false, true),
      "calibrating in a managed run: game would be calibrated before the run that is published (--force-reconfigure)",
      "a managed run of a forced calibration of the panorama");
  row(later({}, Panorama(), false, true), "nothing", "a managed run of a calibrated game's panorama");
  row(later({}, Program({"ENCODE_FILE"}), false, true), "nothing", "a managed run of a calibrated game");
  // A recording's replay on a launch of Program that calibrates, in passes or in its own graph, is refused
  // in the application's own sentence; not on one that calibrates nothing, not where the replay is switched
  // off, and not on the panorama's line, which replays nothing. A selection that does not read is the
  // playing line's question to refuse.
  {
    const std::string again = "stitching.rink_mask_frame_time=-2";
    const std::string replays =
        "a launch the application refuses once the game is claimed: Historical telemetry requires completed, "
        "unchanged stitching calibration (game would be calibrated first: ";
    Expect(
        replays.find(amd::kReplayNeedsCalibration) != std::string::npos,
        "the refusal holds the application's sentence");
    row(later({again, "telemetry.reuse.mode=tracks"}, Program()),
        replays + other_time + ")",
        "a replay of tracks on a launch whose mask is made again");
    row(later({again, "telemetry.reuse.mode=detections"}, Program()),
        replays + other_time + ")",
        "a replay of detections on the same");
    row(later({undrawn, "telemetry.reuse.mode=tracks"}, forced(Program())),
        replays + "--force-reconfigure)",
        "a replay on a forced launch");
    row(later({first_frame, "telemetry.reuse.mode=tracks", "rink.camera.look_ahead.enabled=true"}, Program()),
        replays + other_time + ")",
        "a camera planned over a replay, on a launch that calibrates in its own graph");
    row(later({"telemetry.reuse.mode=tracks"}, Program()), "nothing", "a replay on a calibrated game");
    row(later({again, "telemetry.reuse.mode=off"}, Program()), "nothing", "a replay that is switched off");
    row(later({undrawn, "telemetry.reuse.mode=tracks"}, forced(Panorama())),
        "nothing",
        "the panorama's line replays nothing");
    row(later({again, "telemetry.reuse.mode=perhaps"}, Program()),
        "nothing",
        "a selection that does not read is the playing line's to refuse");
    // Under outputs and in a managed run the same sentence: nothing is said before it.
    row(later({again, "telemetry.reuse.mode=tracks"}, Program({"ENCODE_FILE"}), false, true),
        replays + other_time + ")",
        "a managed run that replays and calibrates");
    row(later({first_frame, "telemetry.reuse.mode=tracks"}, Program({"RENDER"})),
        replays + other_time + ")",
        "a replay on a launch that calibrates in its own graph under a preview");
  }
  // Whether the application keeps the graph a launch calibrates in (unit 30m, TheCalibrationKeepsItsGraph): a
  // launch that calibrates in the graph it asks for, is not paced, plays from the recording's beginning and has
  // its calibration's reference there. Each of the three, read as the application reads it, takes the graph
  // out of that kind; a line that calibrates nothing or in passes keeps none. The sinks decide nothing of it:
  // what is asked of a kept graph under an output is the asker's to add (ScoreboardLaunch.h).
  {
    const auto keeps = [&](const std::vector<std::string>& options,
                           const amd::CalibratingLine& line,
                           bool asked = false) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok())
        return "unresolved: " + launch.status().ToString();
      const auto seen = asking::SeeCalibration(*launch, line, asked);
      if (!seen.ok())
        return "unseen: " + std::string(seen.status().message());
      return asking::TheCalibrationKeepsItsGraph(*launch, line, *seen) ? "kept" : "not kept";
    };
    const auto from = [](amd::CalibratingLine line, uint64_t start_ns) {
      line.start_ns = start_ns;
      return line;
    };
    const auto paced = [](amd::CalibratingLine line) {
      line.paced = true;
      return line;
    };
    const amd::CalibratingLine archive = Program({"ENCODE_FILE"});
    row(keeps({first_frame}, archive), "kept", "a mask of the first frame, into an archive");
    row(keeps({first_frame}, Program({"RENDER"})), "kept", "the same under a preview");
    row(keeps({first_frame}, Program()), "kept", "the same into the sink that discards: the sinks decide nothing");
    row(keeps({}, archive), "not kept", "a calibrated game, which calibrates nothing");
    row(keeps({"stitching.rink_mask_frame_time=-2"}, archive), "not kept", "a mask made again in passes");
    row(keeps({undrawn}, forced(archive)), "not kept", "a forced launch in passes");
    row(keeps({undrawn, first_frame}, forced(archive)), "kept", "a forced launch with a mask of the first frame");
    row(keeps({}, archive, true), "kept", "a completion asked of a calibrated game");
    // The start: the line's, else the settings'.
    row(keeps({first_frame}, from(archive, 0)), "kept", "a start the line names, the beginning");
    row(keeps({first_frame}, from(archive, 1)), "not kept", "a start one nanosecond after the beginning");
    row(keeps({first_frame, "playback.start_seconds=2"}, archive), "not kept", "a start the settings name");
    row(keeps({first_frame, "playback.start_seconds=2"}, from(archive, 0)),
        "kept",
        "the line's start, the beginning, over the settings'");
    // The pace: the line's word, else the settings' where it reads as a YAML boolean.
    row(keeps({first_frame}, paced(Program({"RENDER"}))), "not kept", "a paced launch");
    row(keeps({first_frame, "playback.realtime=true"}, archive), "not kept", "a pace the settings name");
    row(keeps({first_frame, "playback.realtime=false"}, archive), "kept", "no pace by the settings");
    row(keeps({first_frame, "playback.realtime=1"}, archive), "kept", "a pace the application does not read as one");
    // The reference: the line's, else the settings'. A reference the line names that is another time than
    // the game's makes the alignment again, in the launch's own graph.
    row(keeps({undrawn, first_frame}, named(archive, "00:00:05")), "not kept", "a reference after the beginning");
    row(keeps({undrawn, first_frame}, named(archive, "-00:00:05")), "not kept", "a reference from the end");
    row(keeps({first_frame}, named(archive, "00:00:00")), "kept", "the line's reference, the beginning");
    row(keeps({first_frame, "stitching.stitch_frame_time=00:00:05"}, archive),
        "not kept",
        "a reference the settings name");
    row(keeps({first_frame, "stitching.stitch_frame_time=00:00:05"}, named(archive, "00:00:00")),
        "kept",
        "the line's reference, the beginning, over the settings'");
    // The panorama's line.
    {
      amd::CalibratingLine monitor = forced(Panorama());
      monitor.sinks = {"RENDER"};
      row(keeps({undrawn}, monitor), "kept", "a forced panorama under the monitor");
      row(keeps({undrawn}, paced(monitor)), "not kept", "the same at the source's pace");
      row(keeps({undrawn}, from(monitor, 1000000000)), "not kept", "the same from a second in");
    }
    // The panorama's own window, scaled (unit 31h), is refused by name on a kept graph and on no other: the
    // question takes the two answers and names the game.
    {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {undrawn}));
      Expect(launch.ok(), "the launch of the scaled window's rows resolves");
      if (launch.ok()) {
        const auto scaled = [&](bool asks, bool kept) {
          return amd::ScaledWindowOnAKeptGraph(*launch, asks, kept).value_or("nothing");
        };
        row(scaled(true, true),
            "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the "
            "application keeps: game would be calibrated in the launch's own graph, with the scaled window on it",
            "a scaled window on a kept graph");
        row(scaled(true, false), "nothing", "a scaled window on a graph that is not kept");
        row(scaled(false, true), "nothing", "a kept graph without the scaled window");
        row(scaled(false, false), "nothing", "neither");
      }
    }
    // A view framed again, and a calibration that is asked a prompt, on a kept graph with an archive on the line
    // or in a managed run (unit 30m, ViewEditOrPromptOnAKeptGraph): each is refused by its own name there, and
    // nothing is said of any other launch. The second part of unit 30g plays both under outputs where the graph
    // is made again, and the second part of unit 30m on a kept graph under a preview alone, for which the
    // start-up asks with the second word false. What the launch makes is what the start-up saw of it, a reading
    // made up here; the prompts are the environment's.
    {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {undrawn}));
      Expect(launch.ok(), "the launch of the rows of a view or a prompt on a kept graph resolves");
      if (launch.ok()) {
        amd::SeenCalibration framed;
        framed.reframes = framed.in_its_own_graph = true;
        framed.why = "a view edit";
        amd::SeenCalibration masked;
        masked.masks = masked.in_its_own_graph = true;
        masked.why = "no saved rink mask";
        const auto on_a_kept_graph = [&](const amd::SeenCalibration& seen, bool archived_or_managed, bool kept) {
          return amd::ViewEditOrPromptOnAKeptGraph(*launch, seen, archived_or_managed, kept).value_or("nothing");
        };
        const std::string outputs =
            " in a graph the application keeps, with an archive on it or in a managed run: game would be ";
        const std::string view = "framing a saved alignment again" + outputs +
            "framed again (a view edit) in the launch's own graph, which then goes on playing with its outputs";
        const std::string prompt = "calibrating with a prompt" + outputs +
            "calibrated in the launch's own graph (no saved rink mask) and asked its operator's answer there, and "
            "the graph then goes on playing with its outputs";
        for (const char* variable :
             {"HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_PROJECTION_CROP_FLOW", "HSTREAM_RINK_MASK_PAINT_FLOW"})
          unsetenv(variable);
        row(on_a_kept_graph(framed, true, true), view, "a view framed again with an archive, on a kept graph");
        row(on_a_kept_graph(framed, false, true),
            "nothing",
            "a view framed again on a kept graph with no archive and no manifest: a preview alone, or no output");
        row(on_a_kept_graph(framed, true, false), "nothing", "a view framed again with an archive, made again");
        // A calibration that is asked no prompt: the outputs of its kept graph are that graph's own.
        row(on_a_kept_graph(masked, true, true), "nothing", "a mask made with an archive on a kept graph, no prompt");
        // The ice mask's review, which a launch that makes a mask is asked where the variable is 1.
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
        row(on_a_kept_graph(masked, true, true), prompt, "a mask under its review, with an archive on a kept graph");
        row(on_a_kept_graph(masked, false, true),
            "nothing",
            "a mask under its review on a kept graph with no archive and no manifest: a preview alone, or no output");
        row(on_a_kept_graph(masked, true, false), "nothing", "a mask under its review, the graph made again");
        // A view framed again that makes its mask too is asked the mask's review: the view's sentence is said
        // ahead of the prompt's, which the same reading without its view is told.
        amd::SeenCalibration framed_and_masked = framed;
        framed_and_masked.masks = true;
        row(on_a_kept_graph(framed_and_masked, true, true), view, "a view framed again is said ahead of a prompt");
        amd::SeenCalibration masked_as_framed = framed_and_masked;
        masked_as_framed.reframes = false;
        row(on_a_kept_graph(masked_as_framed, true, true),
            "calibrating with a prompt" + outputs +
                "calibrated in the launch's own graph (a view edit) and asked its operator's answer there, and "
                "the graph then goes on playing with its outputs",
            "the same reading without its view is asked the prompt: the row above holds the order");
        // A variable that asks for nothing, and a launch that makes nothing the variable's prompt is asked of.
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "0", 1);
        row(on_a_kept_graph(masked, true, true), "nothing", "the review's variable at a value that asks for nothing");
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
        amd::SeenCalibration completes;
        completes.in_its_own_graph = true;
        completes.why = "a completion";
        row(on_a_kept_graph(completes, true, true), "nothing", "a completion, which makes no mask, under the variable");
        // A launch that turns the saved output in a kept graph, under an output (the fifth word): asked a
        // prompt under a preview alone it is refused in a sentence of its own, which names why it turns once;
        // with an archive on the line or in a managed run the kept graph's sentence answers; and a launch
        // that is asked no prompt, or whose graph is made again, or that has no output, is told nothing.
        const auto turned = [&](const amd::SeenCalibration& seen, bool archived_or_managed, bool kept) {
          return amd::ViewEditOrPromptOnAKeptGraph(*launch, seen, archived_or_managed, kept, true).value_or("nothing");
        };
        amd::SeenCalibration turns = masked;
        turns.turns = true;
        turns.turn.turn = amd::turned::Turn::kDropsByRecord;
        turns.turn.angle.configured = 1.5;
        const std::string why_it_turns =
            "the game's record of the rotation its rink mask was made for is none and the launch's stitched output is "
            "rotated by 1.5";
        const std::string turned_head =
            "calibrating with a prompt on a launch that turns the saved output in a graph the application keeps, "
            "under a preview: game would be calibrated in the launch's own graph (";
        const std::string turned_tail = ") and asked its operator's answer there; no launch has played one";
        row(turned(turns, false, true),
            turned_head + "no saved rink mask; " + why_it_turns + turned_tail,
            "a mask under its review on a turn in a kept graph under a preview: what it makes, and why it turns");
        turns.why = why_it_turns;
        row(turned(turns, false, true),
            turned_head + why_it_turns + turned_tail,
            "the same where the turn alone makes the mask: its reason once");
        row(turned(turns, true, true),
            "calibrating with a prompt" + outputs + "calibrated in the launch's own graph (" + why_it_turns +
                ") and asked its operator's answer there, and the graph then goes on playing with its outputs",
            "a turn under its review with an archive on a kept graph: the kept graph's sentence");
        row(turned(turns, false, false), "nothing", "a turn under its review where the graph is made again");
        row(on_a_kept_graph(turns, false, true), "nothing", "a turn under its review with no output on its graph");
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "0", 1);
        row(turned(turns, false, true), "nothing", "a turn in a kept graph under a preview that is asked no prompt");
        // A launch that makes its alignment in a kept graph under a preview (the fifth word), where its settings
        // resolve four real corners of its scoreboard, whatever the board's use: asked a prompt it is refused
        // in a sentence of its own. The games the second part of unit 30m makes an alignment of under a
        // preview hold none: a game without corners, and one with the four zeros, are told nothing, and so is
        // a mask made alone, which keeps its output and its corners.
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
        amd::SeenCalibration solved = masked;
        solved.solves = true;
        solved.why = "--force-reconfigure";
        const auto of_the_game = [&](const char* corners, bool named) {
          YAML::Node game = YAML::Clone(saved);
          game["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(corners);
          if (named)
            game["rink"]["stitched_output_generation"] = "an-output";
          else
            game["rink"].remove("stitched_output_generation");
          write(game);
          return amd::ResolveProgramLaunch(Launch("game", {undrawn}));
        };
        const auto over = [&](const char* corners,
                              const amd::SeenCalibration& seen,
                              bool archived_or_managed = false,
                              bool kept = true,
                              bool under_outputs = true,
                              bool named = true) {
          const auto cornered = of_the_game(corners, named);
          if (!cornered.ok())
            return "unresolved: " + cornered.status().ToString();
          return amd::ViewEditOrPromptOnAKeptGraph(*cornered, seen, archived_or_managed, kept, under_outputs)
              .value_or("nothing");
        };
        const char* real = "[[100, 50], [400, 50], [400, 150], [100, 150]]";
        const std::string over_corners =
            "calibrating with a prompt on a launch that makes its alignment in a graph the application keeps, under "
            "a preview, where the launch's settings hold four real corners of its scoreboard: game would be "
            "calibrated in the launch's own graph (--force-reconfigure) and asked its operator's answer there; the "
            "cropper and the stitcher of that graph may be handed corners of the output the launch replaces, which "
            "new alignments retire them first is not asked here, and no launch has played one";
        row(over(real, solved),
            over_corners,
            "a new alignment under a prompt over four real corners, kept under a preview");
        row(over(real, solved, false, true, true, /*named=*/false),
            over_corners,
            "the same where the game names no saved output: the corners alone decide");
        row(over("~", solved), "nothing", "a new alignment under a prompt over no corners, kept under a preview");
        row(over("[[0, 0], [0, 0], [0, 0], [0, 0]]", solved), "nothing", "the same over the four zeros");
        row(over(real, masked), "nothing", "a mask alone under its review over four real corners: it keeps its output");
        row(over(real, solved, true),
            "calibrating with a prompt" + outputs +
                "calibrated in the launch's own graph (--force-reconfigure) and asked its operator's answer there, and "
                "the graph then goes on playing with its outputs",
            "a new alignment over four real corners with an archive: the kept graph's sentence");
        row(over(real, solved, false, false),
            "nothing",
            "a new alignment over four real corners, the graph made again");
        row(over(real, solved, false, true, false), "nothing", "the same with no output on its graph");
        amd::SeenCalibration solved_turn = solved;
        solved_turn.turns = true;
        solved_turn.turn = turns.turn;
        row(over(real, solved_turn),
            turned_head + "--force-reconfigure; " + why_it_turns + turned_tail,
            "a new alignment over four real corners on a turn: the turn's sentence first");
        setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "0", 1);
        row(over(real, solved), "nothing", "a new alignment over four real corners that is asked no prompt");
        unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
        write(saved);
      }
    }
    // A view framed again in the graph the launch asks for, over four real corners of the view it replaces
    // (CornersOfTheViewReplaced). On Program's line under the layout's variable the cropper keeps its picture
    // inside them, whatever the board's use. On either line the stitcher is given them to leave untoned where
    // a reading layout is in use and the stitch is ten-bit. Nothing without real corners, with neither the
    // variable nor a layout, under the variable alone on the panorama's line, for an eight-bit stitch, where
    // the view is framed in passes, and for a launch that frames no view again.
    {
      const fs::path layout = home / "reader-of-the-view.json";
      std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                            << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
      const std::string read = "rink.scoreboard.readings.layout=" + layout.string();
      const std::string eight = "pipeline.hmstitcher.properties.high-bit-depth=0";
      const std::string ten = "pipeline.hmstitcher.properties.high-bit-depth=1";
      amd::SeenCalibration framed;
      framed.reframes = framed.in_its_own_graph = true;
      framed.why = "a view edit";
      amd::SeenCalibration in_passes = framed;
      in_passes.in_its_own_graph = false;
      amd::SeenCalibration solved;
      solved.solves = solved.in_its_own_graph = true;
      solved.why = "--force-reconfigure";
      const auto replaced = [&](const char* corners,
                                const std::vector<std::string>& options,
                                const amd::SeenCalibration& seen,
                                const amd::CalibratingLine& line,
                                const std::optional<std::string>& variable,
                                bool named = true) {
        YAML::Node game = YAML::Clone(saved);
        game["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(corners);
        if (named)
          game["rink"]["stitched_output_generation"] = "an-output";
        else
          game["rink"].remove("stitched_output_generation");
        write(game);
        const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
        if (!launch.ok())
          return "unresolved: " + launch.status().ToString();
        return amd::CornersOfTheViewReplaced(*launch, line, seen, variable).value_or("nothing");
      };
      // The stitcher's corners, with no variable: asked of the panorama's line, where that sentence is reached.
      const auto untoned = [&](const char* corners,
                               const std::vector<std::string>& options,
                               const amd::SeenCalibration& seen,
                               bool named = true) {
        return replaced(corners, options, seen, Panorama(), std::nullopt, named);
      };
      const char* real = "[[100, 50], [400, 50], [400, 150], [100, 150]]";
      const std::string left_untoned =
          "leaving the corners of the view a launch replaces untoned on the view it frames: game would be framed "
          "again in the graph the launch asks for (a view edit), and the stitcher of that graph is given, at the "
          "launch, the corners the launch's settings hold for the view it replaces, to leave untoned for the reader "
          "of its scoreboard: their region of the new view would stay untoned; frame the view with a rink mask of a "
          "selected time, which is made in passes, or from settings that hold no corners";
      // The fixture's cameras are files that hold nothing: under the baseline's `auto` their depth is not known
      // before the game is claimed, which is taken for ten bits.
      row(untoned(real, {undrawn, read}, framed),
          left_untoned,
          "a layout in use over four real corners, a depth not known");
      row(untoned(real, {undrawn, read, ten}, framed), left_untoned, "the same at ten bits by the launch's word");
      row(untoned(real, {undrawn, read, eight}, framed), "nothing", "the same at eight bits: nothing is toned");
      row(untoned(real, {undrawn, read}, framed, /*named=*/false),
          left_untoned,
          "a layout in use over four real corners of a game that names no saved output");
      row(untoned(real, {undrawn}, framed), "nothing", "four real corners and no layout: the stitcher is given none");
      row(untoned("~", {undrawn, read}, framed), "nothing", "a layout in use over no corners");
      row(untoned("[[0, 0], [0, 0], [0, 0], [0, 0]]", {undrawn, read}, framed),
          "nothing",
          "a layout in use over the four zeros");
      row(untoned(real, {undrawn, read}, in_passes), "nothing", "a view framed in passes of its own");
      row(untoned(real, {undrawn, read}, solved), "nothing", "a launch that frames no view again");
      // The board's own camera supplies the picture: neither reader takes corners of the panorama.
      const std::string filmed = "rink.scoreboard.camera.enabled=true";
      row(untoned(real, {undrawn, read, filmed}, framed),
          "nothing",
          "a layout in use over four real corners with the board's own camera");
      row(replaced(real, {undrawn, filmed}, framed, Program(), home.string()),
          "nothing",
          "the layout's variable over four real corners with the board's own camera");
      row(replaced(real, {undrawn, read}, framed, Program(), std::nullopt),
          left_untoned,
          "the stitcher's sentence on Program's line too, where the cropper's is not asked first");
      // The cropper's picture under the layout's variable, on Program's line, the board off or not.
      const std::string directory = home.string();
      const std::string kept_inside =
          "the picture a paused run keeps for the scoreboard's layout behind a view framed again in the launch's own "
          "graph: game would be framed again in the graph the launch asks for (a view edit), and the cropper of that "
          "graph is handed, at the launch, the corners the launch's settings hold for the view it replaces: a pause "
          "would keep the picture inside them, of the view the launch frames; frame the view with a rink mask of a "
          "selected time, which is made in passes, or from settings that hold no corners";
      row(replaced(real, {undrawn}, framed, Program(), directory),
          kept_inside,
          "the layout's variable over four real corners on Program's line, the board off");
      row(replaced(real, {}, framed, Program(), directory),
          kept_inside,
          "the same with the board as the launch has it");
      row(replaced(real, {undrawn}, framed, Program({"RENDER"}), directory), kept_inside, "the same under a preview");
      row(replaced(real, {undrawn}, framed, Program(), directory, /*named=*/false),
          kept_inside,
          "the same where the game names no saved output: the corners alone decide");
      row(replaced(real, {undrawn, read}, framed, Program(), directory),
          kept_inside,
          "with a layout in use as well the cropper's picture is said first");
      row(replaced(real, {undrawn}, framed, Panorama(), directory),
          "nothing",
          "the layout's variable alone on the panorama's line: the stitcher is given no corners at the launch");
      row(replaced(real, {undrawn, read}, framed, Panorama(), directory),
          left_untoned,
          "on the panorama's line with a layout in use the stitcher's sentence answers, the variable set or not");
      row(replaced(real, {undrawn}, framed, Program(), std::nullopt),
          "nothing",
          "four real corners, no variable, no layout");
      row(replaced(real, {undrawn}, framed, Program(), std::string("frames")),
          "nothing",
          "a value of the variable that the application takes for no request");
      row(replaced(real, {undrawn}, framed, Program(), std::string()), "nothing", "the variable set to nothing");
      row(replaced("~", {undrawn}, framed, Program(), directory), "nothing", "the layout's variable over no corners");
      row(replaced("[[0, 0], [0, 0], [0, 0], [0, 0]]", {undrawn}, framed, Program(), directory),
          "nothing",
          "the layout's variable over the four zeros");
      row(replaced(real, {undrawn}, in_passes, Program(), directory),
          "nothing",
          "the variable behind a view framed in passes");
      row(replaced(real, {undrawn}, solved, Program(), directory),
          "nothing",
          "the variable on a launch that frames no view again: the new alignment's own question");
      write(saved);
    }
  }
  // A view edit (unit 30g). A saved request that does not read is refused by name, and a forced line plays
  // no request: the configurator cancels it, and the launch is a forced solve's. A calibration pending from
  // the stage that frames with no request is no launch's.
  {
    YAML::Node requested = YAML::Clone(saved);
    requested["hstream_ui"]["stitching_calibration"]["reframe"]["requested"] = true;
    write(requested);
    row(later({}, Program()),
        "calibrating a game whose view edit is pending: game saves a request to frame its alignment again "
        "(hstream_ui.stitching_calibration.reframe), and the request does not read: Invalid or unsupported stitching "
        "reframe intent",
        "a saved request that does not read");
    row(later({undrawn}, forced(Panorama())), "nothing", "which a forced launch cancels and does not play");
    write(stated("pending", "canvas", "pending"));
    row(later({}, Program()),
        "calibrating: the saved stitching calibration of game is not complete (it is pending from the stage that "
        "frames, with no request to frame its alignment again)",
        "a calibration pending from the stage that frames, with no request");
    write(saved);
  }
  // Another canvas width, by the account's settings. The fixture's calibration names no selection of its
  // control points, so it was made with the old one, which is not the launch's: the configurator stages no
  // view edit for it and the stitcher would solve. With the claim of the solve that made it, which names the
  // selection, the configurator stages a view edit, for which the saved calibration has to be a source, the
  // launch's settings ones the library frames, and a reframe's tools there.
  {
    const fs::path account = home / ".hstream" / "hstream.yaml";
    fs::create_directories(account.parent_path());
    std::ofstream(account) << "stitching: {max_output_width: 1024}\n";
    const std::string solved =
        " (the saved maps are of another canvas width): a choice of the solve is not the one the layers below the line "
        "give (the control points' selection: the launch's quality-coverage, the layers' legacy), so the configurator "
        "stages no view edit and the stitcher would make the alignment again from its input, under an owner it "
        "reserves: a solve, not a view edit";
    row(later({}, Program()),
        "calibrating: the AMD launcher would calibrate game before it plays Program" + solved,
        "a narrower canvas for Program, on a calibration made with another selection: a solve, not a view edit");
    row(later({}, Panorama()),
        "calibrating: the AMD launcher would calibrate game before it plays its stitched panorama" + solved,
        "and for the panorama");
    // A forced line makes the alignment again at the launch's width: its clean removes the saved output
    // first. A line whose reference is another time than the game's does not: the configurator publishes the
    // request to frame the saved alignment again beside the pending calibration, and the launch then solves,
    // frames again, makes its mask and ends at the application's count of preparation passes. A line that
    // names the game's own reference is asked as one that names none.
    row(later({undrawn}, forced(Program())), "nothing", "a forced line makes its alignment at that width");
    row(later({undrawn}, named(Program(), "00:00:05")),
        "calibrating: the AMD launcher would calibrate game before it plays Program (the saved maps are of "
        "another canvas width)",
        "a line that names another reference is refused for the width");
    row(later({undrawn}, named(Program(), "00:00:00")),
        "calibrating: the AMD launcher would calibrate game before it plays Program" + solved,
        "a line that names the game's own reference is refused as one that names none");
    // A forced line whose reference is another time is a line of another reference too: the forcing word
    // does not reach the pass that frames again. One that names the game's own reference is a forced line.
    row(later({undrawn}, named(forced(Program()), "00:00:05")),
        "calibrating: the AMD launcher would calibrate game before it plays Program (the saved maps are of "
        "another canvas width)",
        "a forced line of another reference is refused for the width");
    row(later({undrawn}, named(forced(Panorama()), "00:00:05")),
        "calibrating: the AMD launcher would calibrate game before it plays its stitched panorama (the saved maps "
        "are of another canvas width)",
        "and the panorama's forced line of another reference");
    row(later({undrawn}, named(forced(Program()), "00:00:00")),
        "nothing",
        "a forced line that names the game's own reference makes its alignment at that width");
    // The same calibration with its claim: a view edit the configurator stages.
    const std::string framed =
        "calibrating for a view that is not the game's own: the saved alignment of game would be framed again (a view "
        "edit the configurator stages: the saved maps are of other limits than the launch's), and ";
    YAML::Node claimed = YAML::Clone(saved);
    YAML::Node calibration = claimed["hstream_ui"]["stitching_calibration"];
    calibration["backend_generation"] =
        YAML::Load("{invalidation_id: solve, control_point_selection: quality-coverage}");
    write(claimed);
    row(later({}, Program()),
        framed + "Reframe requires the saved positive control-point budget and frame count",
        "a calibration that saves neither of its solve's two numbers is no source of a view edit");
    calibration["control_points"] = 1500;
    calibration["frame_count"] = 1;
    write(claimed);
    const char* tools[] = {"HM_PANO_MODIFY", "HM_PANO_TRAFO", "HM_NONA", "HM_ENBLEND"};
    std::map<std::string, std::optional<std::string>> kept;
    for (const char* tool : tools) {
      const char* value = std::getenv(tool);
      kept[tool] = value ? std::optional<std::string>(value) : std::nullopt;
      setenv(tool, "/bin/sh", 1);
    }
    row(later({undrawn}, Program()), "nothing", "a view edit the configurator stages of a source, its tools there");
    row(later({}, Panorama()), "nothing", "and on the panorama's line");
    // A view framed again is a new stitched output, as a new alignment is: the corners the game has saved are
    // retired, the four at nought among them, and a launch that draws or reads the board would find none at
    // its first picture. Unit 30d plays that behind a new alignment, and unit 30n the selector's page behind a
    // view edit: a launch that asks its operator goes on to the scoreboard's own question. With nobody to ask,
    // prompts disabled or a detached run, it stays refused by name behind a view edit.
    row(later({}, Program()), "nothing", "a view edit of Program's line on a game whose board asks for its corners");
    for (const char* variable : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(variable, "1", 1);
      row(later({}, Program()),
          "a scoreboard without corners behind a view framed again, with nobody to ask: the launch draws or reads a "
          "scoreboard, and Program of game would find no corners for it at its first picture once its view is "
          "framed again (a view edit the configurator stages: the saved maps are of other limits than the "
          "launch's); no launch of the one application has played that with prompts disabled or in a detached run",
          std::string("a view edit of that game with nobody to ask: ") + variable);
      row(later({undrawn}, Program()), "nothing", std::string("and with the board hidden: ") + variable);
      unsetenv(variable);
    }
    // A view edit on a launch that turns the saved output (unit 30c): the configurator leaves the turn to the
    // request's passes, whose commit drops the saved output, and no launch of the one application has framed
    // a view at another rotation than its saved output's.
    {
      const std::string turned =
          "framing a saved alignment again on a launch that turns the saved output: game would be framed again (a "
          "view edit the configurator stages: the saved maps are of other limits than the launch's), and the game's "
          "record of the rotation its rink mask was made for is none and the launch's stitched output is rotated by "
          "1.5; no launch of the one application has framed a view at another rotation than its saved output's";
      row(later({undrawn, "stitching.post_stitch_rotate_degrees=1.5"}, Program()),
          turned,
          "a view edit on a launch that turns the saved output");
      row(later({"stitching.post_stitch_rotate_degrees=1.5"}, Panorama()), turned, "and on the panorama's line");
    }
    // A camera framed by the rink map behind a view framed again: the reviewed map is of the view the launch
    // replaces, and no load of it succeeds on such a launch. The panorama's line frames nothing.
    {
      YAML::Node framing = YAML::Clone(claimed);
      framing["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"] = 1;
      write(framing);
      row(later({undrawn}, Program()),
          "a camera framed by the rink map on a launch that frames its alignment again: the reviewed rink map of "
          "game is of the view the launch replaces (a view edit the configurator stages: the saved maps are of "
          "other limits than the launch's), and rink-aware framing could not start behind the view edit",
          "a view edit of a game whose settings frame the camera by the rink map");
      row(later({}, Panorama()), "nothing", "and the panorama's line of that game, which frames nothing");
      write(claimed);
    }
    // Under outputs and under a manifest a view edit is played (the unit's second part), in passes and in the
    // launch's own graph: an output on a graph the calibration keeps is the next question's. The board is
    // asked there as into the sink that discards. The rows below are asked with prompts disabled, where a
    // board that would be asked for is refused by that name (unit 30n): a launch that asks its operator goes
    // on, as a launch that draws no board does, and would not tell the two apart.
    const std::string no_corners =
        "a scoreboard without corners behind a view framed again, with nobody to ask: the launch draws or reads a "
        "scoreboard, and Program of game would find no corners for it at its first picture once its view is framed "
        "again (a view edit the configurator stages: the saved maps are of other limits than the launch's); no "
        "launch of the one application has played that with prompts disabled or in a detached run";
    setenv("HM_NO_SCOREBOARD", "1", 1);
    row(later({undrawn}, Program({"ENCODE_FILE"})), "nothing", "a view edit in passes, into an archive");
    row(later({undrawn}, Program({"RENDER", "ENCODE_FILE"})), "nothing", "and under a preview beside it");
    row(later({undrawn}, Program(), false, true), "nothing", "a view edit in a managed run");
    row(later({undrawn}, Program({"ENCODE_FILE"}), false, true), "nothing", "and into the run's archive");
    row(later({first_frame, undrawn}, Program({"RENDER"})),
        "nothing",
        "a view edit in the launch's own graph, under a preview");
    {
      amd::CalibratingLine monitor = Panorama(true);
      monitor.sinks = {"RENDER"};
      row(later({}, monitor), "nothing", "a view edit on the panorama's line under the stitched monitor");
    }
    row(later({}, Program({"ENCODE_FILE"})), no_corners, "the board is asked under an archive too");
    row(later({first_frame}, Program({"RENDER"})), no_corners, "and in the launch's own graph");
    // Corners the edit does not retire: four points that the launch's own layer names, here its overlay (a
    // line's option cannot hold them: a comma ends an option's value). The commit writes none into the
    // game's own file, which stands under the line's layer: the configurator hands the cropper the line's,
    // and they are of the output the launch leaves. Whatever the game's own file holds.
    {
      const fs::path overlay = home / "corners-overlay.yaml";
      const auto laid = [&](const std::string& text,
                            const std::vector<std::string>& options,
                            const amd::CalibratingLine& line) -> std::string {
        std::ofstream(overlay) << text;
        auto read = Launch("game", options);
        read.settings_overlay = overlay.string();
        const auto launch = amd::ResolveProgramLaunch(read);
        fs::remove(overlay);
        if (!launch.ok())
          return "unresolved: " + launch.status().ToString();
        const auto seen = asking::SeeCalibration(*launch, line, false);
        if (!seen.ok())
          return "unseen: " + std::string(seen.status().message());
        return Said(asking::CalibrationOfALaterPart(*launch, line, *seen, false));
      };
      const auto of_another_output = [](const std::string& key) {
        return "drawing a scoreboard at corners of the output a view edit leaves: the launch's options or overlay "
               "name them (" +
            key +
            "); the view framed again retires the corners of game's own file (a view edit the configurator stages: "
            "the saved maps are of other limits than the launch's) and leaves the line's, and nothing holds those to "
            "the stitched output the launch makes";
      };
      const std::string croppers_key = "pipeline.hmplaycropper.scoreboard-perspective-polygon";
      const std::string canonical_key = "rink.scoreboard.perspective_polygon";
      const std::string croppers =
          "pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"10,10,100,10,100,60,10,60\"\n";
      const std::string canonical =
          "rink:\n  scoreboard:\n    perspective_polygon: [[10, 10], [100, 10], [100, 60], [10, 60]]\n";
      row(laid(croppers, {}, Program()),
          of_another_output(croppers_key),
          "a view edit of a launch whose overlay gives the cropper its corners");
      row(laid(canonical, {}, Program()),
          of_another_output(canonical_key),
          "and one whose overlay names them by the canonical key");
      row(laid(croppers, {}, Program({"ENCODE_FILE"})), of_another_output(croppers_key), "the same under an archive");
      row(laid(croppers, {}, Panorama()), "nothing", "the panorama's line draws no board");
      row(laid(croppers, {undrawn}, Program()),
          "nothing",
          "with the board switched off beside them the corners are drawn nowhere");
      row(laid(canonical, {undrawn}, Program()), "nothing", "by either key");
      // The cropper's own key of the line stands over the canonical one, whatever it holds: the four at
      // nought there hand the cropper none, and the board is asked for.
      const std::string nought_over =
          canonical + "pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"0,0,0,0,0,0,0,0\"\n";
      row(laid(nought_over, {}, Program()),
          no_corners,
          "the overlay's four at nought under the cropper's key, over its canonical corners");
      row(laid("rink:\n  scoreboard:\n    perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]\n", {}, Program()),
          no_corners,
          "the overlay's four at nought alone");
      // Four at nought are every coordinate at nought. One coordinate at nought, or all but one, are corners.
      row(laid(
              "pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"0,10,100,10,100,60,10,60\"\n",
              {},
              Program()),
          of_another_output(croppers_key),
          "the overlay's corners with one coordinate at nought, under the cropper's key");
      row(laid(
              "rink:\n  scoreboard:\n    perspective_polygon: [[10, 0], [100, 10], [100, 60], [10, 60]]\n",
              {},
              Program()),
          of_another_output(canonical_key),
          "and under the canonical key");
      row(laid(
              "pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"0,0,0,0,0,0,0,60\"\n", {}, Program()),
          of_another_output(croppers_key),
          "and with every coordinate but one at nought");
      // What the line names that is no four points is no corners a cropper draws at: the board is asked for.
      for (const char* text :
           {"10,10,100,10,100,60,10",
            "10,10,100,10,100,60,10,60,5",
            "10,10,100,10,100,60,10,x",
            "10,10,100,10,100,60,10,60x"})
        row(laid(
                "pipeline:\n  hmplaycropper:\n    scoreboard-perspective-polygon: \"" + std::string(text) + "\"\n",
                {},
                Program()),
            no_corners,
            "the overlay's text under the cropper's key that is no eight numbers (" + std::string(text) + ")");
      for (const char* points :
           {"[[10, 10], [100, 10], [100, 60]]",
            "[[10, 10], [100, 10], [100, 60], [10, 60], [5, 5]]",
            "[[10, 10], [100, 10], [100, 60], [10, 60, 5]]"})
        row(laid("rink:\n  scoreboard:\n    perspective_polygon: " + std::string(points) + "\n", {}, Program()),
            no_corners,
            "the overlay's canonical corners that are no four pairs (" + std::string(points) + ")");
      // The line's corners stand whatever the game's own file holds, the same four among it.
      YAML::Node cornered = YAML::Clone(claimed);
      cornered["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[10, 10], [100, 10], [100, 60], [10, 60]]");
      write(cornered);
      row(laid(canonical, {}, Program()),
          of_another_output(canonical_key),
          "an overlay that names the corners the game's own file holds");
      row(later({}, Program()), no_corners, "the game's own corners alone are retired, and asked for");
      write(claimed);
      // The account's settings are under the game's file, where the commit writes that there are none: its
      // corners, under either key, are not handed to a cropper behind the edit, and the board is asked for.
      // On a game whose own file names none, so that the launch resolves the account's.
      YAML::Node unnamed = YAML::Clone(claimed);
      unnamed["rink"]["scoreboard"].remove("perspective_polygon");
      write(unnamed);
      row(later({}, Program()), no_corners, "a view edit of a game whose own file names no corners");
      std::ofstream(account)
          << "stitching: {max_output_width: 1024}\n"
             "rink: {scoreboard: {perspective_polygon: [[10, 10], [100, 10], [100, 60], [10, 60]]}}\n";
      row(later({}, Program()), no_corners, "a view edit of a launch whose account's settings name corners");
      std::ofstream(account)
          << "stitching: {max_output_width: 1024}\n"
             "pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '10,10,100,10,100,60,10,60'}}\n";
      row(later({}, Program()), no_corners, "and by the cropper's key there");
      row(later({undrawn}, Program()), "nothing", "and with the board switched off by the line");
      write(claimed);
      std::ofstream(account) << "stitching: {max_output_width: 1024}\n";
    }
    unsetenv("HM_NO_SCOREBOARD");
    row(later({first_frame, undrawn}, Program()),
        "nothing",
        "a view edit in the launch's own graph, into the sink that discards");
    row(later({"telemetry.reuse.mode=tracks"}, Program()),
        "a launch the application refuses once the game is claimed: Historical telemetry requires completed, "
        "unchanged stitching calibration (game would be calibrated first: a view edit the configurator stages: the "
        "saved maps are of other limits than the launch's)",
        "a view edit before a recording's replay");
    setenv("HM_PANO_MODIFY", "/no/such/tool", 1);
    row(later({}, Program()),
        "framing a saved alignment again without Hugin's tools: HM_PANO_MODIFY is not executable: /no/such/tool",
        "a view edit the configurator stages where pano_modify is not there");
    setenv("HM_PANO_MODIFY", "/bin/sh", 1);
    // A file of the alignment that is missing: the configurator would stage the edit and fail at its source.
    {
      const fs::path seam = settings.parent_path() / "seam_file.png";
      fs::rename(seam, seam.string() + ".away");
      row(later({}, Program()),
          framed + "its saved cameras or a file of that alignment are missing",
          "a view edit the configurator stages of a calibration that has lost a file");
      fs::rename(seam.string() + ".away", seam);
    }
    // A mapping the library does not frame.
    {
      YAML::Node other = YAML::Clone(claimed);
      other["stitching"]["mapping_backend"] = "opencv-magsac";
      write(other);
      row(later({}, Program()),
          framed + "Reframing requires an optimized NONA alignment; explicitly recalibrate to change the solver",
          "a view edit the configurator stages under a mapping that has none");
      write(claimed);
    }
    // The whole canvas: maps made under a limit, and a launch that names none.
    fs::remove(account);
    {
      const fs::path record = settings.parent_path() / hm::stitching::kStitchCanvasProvenanceArtifact;
      std::string before;
      {
        std::ifstream read(record);
        before.assign(std::istreambuf_iterator<char>(read), std::istreambuf_iterator<char>());
      }
      // Maps made under a limit that did not narrow them (2048 over a source canvas of 2048): the record
      // names that limit, the launch names none, and the configurator frames again for the record's number
      // alone. The canvas is the whole one already, so the launch is opened.
      std::string limited = before;
      const std::string none = "max-output-width=0\n";
      const size_t at = limited.find(none);
      Expect(at != std::string::npos, "the fixture's record names no width limit");
      if (at != std::string::npos)
        limited.replace(at, none.size(), "max-output-width=2048\n");
      std::ofstream(record) << limited;
      row(later({undrawn}, Program()),
          "nothing",
          "no width by the line over maps made under a limit that did not narrow them: a view edit, opened");
      row(later({"stitching.max_output_width=2048", undrawn}, Program()),
          "nothing",
          "the maps' own width by the line, which the game's layers do not name: a view edit, opened");
      row(later({"stitching.max_output_width=1536", undrawn}, Program()),
          "nothing",
          "another width by the line: opened");
      setenv("HM_PANO_TRAFO", "/no/such/tool", 1);
      row(later({"stitching.max_output_width=2048"}, Program()),
          "framing a saved alignment again without Hugin's tools: HM_PANO_TRAFO is not executable: /no/such/tool",
          "the maps' own width by the line where the in-process renderer's tool is not there");
      setenv("HM_PANO_TRAFO", "/bin/sh", 1);
      // Maps a limit narrowed (1024 of 2048), and a launch that names none: the whole canvas, framed again.
      std::ofstream(record) << "version=2\nmax-output-width=1024\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
                               "source-canvas-height=1024\ncanvas-width=1024\ncanvas-height=512\n"
                               "max-output-width-applied=1\nmax-canvas-dimension-applied=0\n";
      row(later({undrawn}, Program()), "nothing", "a view edit to no width limit, over maps a limit narrowed");
      row(later({}, Panorama()), "nothing", "and on the panorama's line");
      row(later({"stitching.max_output_width=1024", undrawn}, Program()),
          "nothing",
          "the narrowed maps' own width by the line: a view edit, opened");
      row(later({"stitching.max_output_width=1536", undrawn}, Program()),
          "nothing",
          "another width than the narrowed maps': a view edit, opened");
      std::ofstream(record) << before;
      // An alignment that was solved from a frame plan is framed again only where the game keeps the plan's
      // frames (ViewEditInputsNotRetained; amd_calibration_launch_test's rows of a solve's saved inputs hold
      // the question on a plan the library made). Here the record names a plan and the game's settings
      // none: the library's staging would refuse the source once the configurator has the game.
      const std::vector<std::string> narrower{"stitching.max_output_width=1536", undrawn};
      row(later(narrower, Program()), "nothing", "a view edit by the line's width, the record naming no plan");
      std::ofstream(record) << RecordOfAPlan("none");
      row(later(narrower, Program()), "nothing", "the same over a record of the form that names a plan");
      std::ofstream(record) << RecordOfAPlan(std::string(64, 'a'));
      {
        const std::string said = later(narrower, Program());
        Expect(
            said.rfind(
                "calibrating for a view that is not the game's own: the saved alignment of game would be "
                "framed again (a view edit the configurator stages: ",
                0) == 0 &&
                said.find("), and Player frame selection: invalid plan YAML: expected a map") != std::string::npos,
            "a view edit the configurator stages of an alignment solved from a plan the game does not keep: " + said);
      }
      // A SAVED REQUEST that reads, pending under its owner, which asks for a width of 1536.
      YAML::Node requested = YAML::Clone(claimed);
      // The game's own settings name the width by then: the configurator writes the view it stages.
      requested["stitching"]["max_output_width"] = 1536;
      {
        YAML::Node state_of = requested["hstream_ui"]["stitching_calibration"];
        state_of["status"] = "pending";
        state_of["stale_from"] = "canvas";
        state_of["invalidation_id"] = "view";
        YAML::Node request = state_of["reframe"];
        request["version"] = 1;
        request["source_generation"] = "generation";
        request["source_owner"] = "solve";
        request["desired_owner"] = "view";
        request["source_diagnostics"] = "";
        request["source_solver"]["matcher"] = "akaze-hamming";
        request["source_view"]["projection"] = "general-panini";
        request["source_backend_generation"]["invalidation_id"] = "solve";
        request["desired_view"]["projection"] = "general-panini";
        request["desired_view"]["max_output_width"] = 1536;
        request["source_image_sha256"].push_back(std::string(64, 'b'));
        request["source_image_sha256"].push_back(std::string(64, 'b'));
      }
      write(requested);
      const std::string pending =
          "calibrating a game whose view edit is pending: game saves a request to frame its "
          "alignment again";
      {
        // The same record still names a plan: the library's validation of the request would refuse it.
        const std::string said = later({undrawn}, Program());
        Expect(
            said == pending + ", and Player frame selection: invalid plan YAML: expected a map",
            "a saved request of an alignment solved from a plan the game does not keep: " + said);
        row(later({undrawn}, forced(Program())), "nothing", "which a forced line, playing no request, is not asked");
      }
      std::ofstream(record) << before;
      row(later({undrawn}, Program()), "nothing", "a saved request that reads, its alignment's files there");
      // The request's own width by the line is the request's own line: opened. Another width is refused.
      row(later(narrower, Program()), "nothing", "a saved request on a line that names the width it asks for");
      row(later({"stitching.max_output_width=1024", undrawn}, Program()),
          pending +
              " (hstream_ui.stitching_calibration.reframe), and the launch's options or overlay name another canvas "
              "width than the request's (stitching.max_output_width: 1024, the request's 1536), for which the "
              "configurator would stage the request again: a saved request is played as it was saved",
          "a saved request on a line that names another width");
      // A file of the request's alignment that is not there.
      {
        const fs::path seam = settings.parent_path() / "seam_file.png";
        fs::rename(seam, seam.string() + ".away");
        row(later({undrawn}, Program()),
            pending + ", and its saved cameras or a file of that alignment are missing",
            "a saved request one file of whose alignment is not there");
        row(later({undrawn}, forced(Program())), "nothing", "which a forced line is not asked either");
        fs::rename(seam.string() + ".away", seam);
      }
      write(claimed);
    }
    for (const char* tool : tools) {
      if (kept[tool])
        setenv(tool, kept[tool]->c_str(), 1);
      else
        unsetenv(tool);
    }
    write(saved);
  }
  // The scoreboard is no later part's (unit 30d): a launch of Program that makes the alignment retires the
  // corners the game has saved, the four at nought among them, and what the launch then does at its first
  // picture is the scoreboard's own question, asked of the launch without those corners
  // (ScoreboardLaunch.h, which amd_scoreboard_launch_test holds). This question says nothing of a board.
  row(later({}, forced(Program())), "nothing", "a forced launch of a game whose board is switched off");
  row(later({}, forced(Panorama())), "nothing", "the panorama alone draws no board");
  row(later({"stitching.rink_mask_frame_time=-2"}, Program()), "nothing", "a mask alone retires no corners");
  {
    YAML::Node drawn = YAML::Clone(saved);
    drawn["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[100, 50], [400, 50], [400, 150], [100, 150]]");
    drawn["rink"]["stitched_output_generation"] = "an-output";
    write(drawn);
    row(later({}, forced(Program())), "nothing", "a forced launch of a game whose board is drawn at its corners");
    // A game that has no corners.
    YAML::Node unselected = YAML::Clone(saved);
    unselected["rink"]["scoreboard"].remove("perspective_polygon");
    write(unselected);
    row(later({}, forced(Program())), "nothing", "a forced launch of a game that has no corners");
    write(saved);
  }
  // A saved stage that is a list is no stage the question reads.
  {
    const auto launch = Edited([](amd::ProgramLaunch& edited) {
      edited.saved["hstream_ui"]["stitching_calibration"]["stale_from"] = YAML::Load("[canvas]");
    });
    const auto said = launch ? asking::CalibrationOfALaterPart(*launch, Program(), amd::SeenCalibration(), false)
                             : std::optional<std::string>();
    Expect(
        said && said->rfind("a launch the AMD launcher refuses: Program startup configuration: ", 0) == 0,
        "a saved stage that is a list: " + Said(said));
  }

  // The number of frame pairs a solve takes, as each program reads it.
  const auto counted = [&](const std::vector<std::string>& options) -> std::string {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? Said(asking::FrameCountReadTwoWays(*launch)) : "unresolved: " + launch.status().ToString();
  };
  const auto two = [](int launchers, int applications) {
    return "a calibration's frame count that the two programs read differently: the AMD launcher takes " +
        std::to_string(launchers) + " and the application " + std::to_string(applications) +
        " (the application takes the count from stitching.calibration_frame_count or the game's saved one, and the "
        "stitcher's own key only against a saved frame plan)";
  };
  row(counted({}), "nothing", "a line that names no count");
  row(counted({"stitching.calibration_frame_count=2"}), "nothing", "the count by the key both read");
  row(counted({"pipeline.hmstitcher.calibration-frame-count=1"}), two(1, 4), "the count by the stitcher's own key");
  row(counted({"pipeline.hmstitcher.calibration-frame-count=1,stitching.calibration_frame_count=1"}),
      "nothing",
      "both keys with one number");
  row(counted({"pipeline.hmstitcher.calibration-frame-count=1,stitching.calibration_frame_count=2"}),
      two(1, 2),
      "both keys with two numbers");

  // The two variables a desktop sets for a calibration.
  const auto variables = [&]() -> std::string {
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    return launch.ok() ? Said(asking::CalibrationVariablesConflict(*launch))
                       : "unresolved: " + launch.status().ToString();
  };
  const std::string refuses = "a launch the AMD launcher refuses: ";
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  row(variables(), "nothing", "neither variable set");
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "4", 1);
  row(variables(), "nothing", "the count the settings give");
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "", 1);
  row(variables(), "nothing", "a variable set to nothing");
  for (const char* value : {"7", "04x", "-4", " 4"}) {
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", value, 1);
    row(variables(),
        refuses + "HM_STITCH_CALIBRATION_FRAME_COUNT conflicts with the calibration settings",
        std::string("the count's variable as [") + value + "]");
  }
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  {
    const auto launch = amd::ResolveProgramLaunch(Launch("game"));
    const auto points =
        launch.ok() ? hm::stitching::read_control_point_limit(launch->configuration.values) : absl::StatusOr<int>(0);
    Expect(launch.ok() && points.ok() && *points > 1, "the settings give a limit of control points");
    if (points.ok()) {
      setenv("HM_MAX_CONTROL_POINTS", std::to_string(*points).c_str(), 1);
      row(variables(), "nothing", "the limit the settings give");
      setenv("HM_MAX_CONTROL_POINTS", std::to_string(*points - 1).c_str(), 1);
      row(variables(),
          refuses + "HM_MAX_CONTROL_POINTS conflicts with the calibration settings",
          "another limit of control points");
    }
    unsetenv("HM_MAX_CONTROL_POINTS");
  }
  // Counts that no layer resolves to, each in its reader's words.
  {
    const auto uncounted = Edited([](amd::ProgramLaunch& edited) {
      edited.configuration.values["stitching"]["calibration_frame_count"] = "many";
    });
    if (uncounted) {
      const auto launchers = hm::program::ResolveCalibrationFrameCount(uncounted->configuration);
      Expect(!launchers.ok(), "the launcher reads no count of a word");
      row(Said(asking::FrameCountReadTwoWays(*uncounted)),
          refuses + std::string(launchers.status().message()),
          "a count that is a word, where the two readings are compared");
      row(Said(asking::CalibrationVariablesConflict(*uncounted)),
          refuses + std::string(launchers.status().message()),
          "a count that is a word, where the variables are asked");
    }
    const auto unsaved = Edited([](amd::ProgramLaunch& edited) {
      edited.configuration.values["hstream_ui"]["stitching_calibration"]["frame_count"] = "many";
    });
    if (unsaved) {
      const auto launchers = hm::program::ResolveCalibrationFrameCount(unsaved->configuration);
      const auto applications =
          hm::stitching::saved_or_environment_stitching_calibration_frame_count(unsaved->configuration.values);
      Expect(
          launchers.ok() && !applications.ok(),
          "a saved count that is a word: the launcher's reader passes it by and the application's does not read it");
      row(Said(asking::FrameCountReadTwoWays(*unsaved)),
          "a calibration's frame count that does not read: " + std::string(applications.status().message()),
          "a saved count that is a word");
    }
    const auto unlimited = Edited(
        [](amd::ProgramLaunch& edited) { edited.configuration.values["stitching"]["control_point_limit"] = "many"; });
    if (unlimited) {
      const auto points = hm::stitching::read_control_point_limit(unlimited->configuration.values);
      Expect(!points.ok(), "no limit of control points is read of a word");
      row(Said(asking::CalibrationVariablesConflict(*unlimited)),
          refuses + std::string(points.status().message()),
          "a limit of control points that is a word");
    }
  }
  // A view edit (unit 30g): the saved alignment is framed again, with no stage of a solve; a mask is made
  // where the line makes one, and the panorama's line, which makes none, frames in its own graph.
  {
    const std::string request = "a view edit is pending: the saved request to frame the alignment again";
    YAML::Node requested = YAML::Clone(saved);
    requested["hstream_ui"]["stitching_calibration"]["reframe"]["requested"] = true;
    write(requested);
    row(see({}, Program()), "reframes masks [" + request + "]", "a saved request on Program's line");
    row(see({}, Panorama()), "reframes own [" + request + "]", "a saved request on the panorama's line");
    row(see({}, Panorama(true)), "reframes masks [" + request + "]", "and on the panorama's line with its mask");
    row(see({first_frame}, Program()),
        "reframes masks own [" + request + "]",
        "a saved request with a first-frame mask");
    row(see({}, forced(Program())), "solves masks [--force-reconfigure]", "a forced line makes the alignment again");
    // A view the configurator stages itself: the fixture's calibration with the claim of its solve, which
    // names the control points' selection.
    YAML::Node claimed = YAML::Clone(saved);
    claimed["hstream_ui"]["stitching_calibration"]["backend_generation"] =
        YAML::Load("{invalidation_id: solve, control_point_selection: quality-coverage}");
    write(claimed);
    row(see({}, Program()), "[]", "the layers' own view over maps of it: nothing is seen");
    row(see({"stitching.max_output_width=2048"}, Program()),
        "reframes masks [a view edit the configurator stages: the width limit: the launch's 2048, the layers' 0]",
        "a width by the line that the layers do not name");
    row(see({"stitching.max_output_width=2048"}, Panorama()),
        "reframes own [a view edit the configurator stages: the width limit: the launch's 2048, the layers' 0]",
        "the same on the panorama's line");
    const fs::path account = home / ".hstream" / "hstream.yaml";
    fs::create_directories(account.parent_path());
    std::ofstream(account) << "stitching: {max_output_width: 1024}\n";
    row(see({}, Program()),
        "reframes masks [a view edit the configurator stages: the saved maps are of other limits than the launch's]",
        "the account's width over maps of none");
    row(see({"stitching.control_point_filtering.epipolar_ransac=true"}, Program()),
        "solves masks [the saved maps are of another canvas width than the launch asks for]",
        "with a filter that is not the layers' own: a solve, not a view edit");
    // Without the claim the calibration was made with the old selection: a solve.
    write(saved);
    row(see({}, Program()),
        "solves masks [the saved maps are of another canvas width than the launch asks for]",
        "the account's width on a calibration made with another selection");
    fs::remove(account);
    // A width by the line that the maps fit: nothing is staged for another solve, and the maps are reused.
    row(see({"stitching.max_output_width=2048"}, Program()),
        "[]",
        "a width by the line on such a calibration, which the maps fit: nothing is seen");
    row(see({"stitching.max_output_width=1024"}, Program()),
        "solves masks [the saved maps are of another canvas width than the launch asks for]",
        "a narrower width by the line on such a calibration");
    row(first({"stitching.max_output_width=1024"}, Program()),
        "keeps",
        "maps of another canvas width: no launch has shown what is retired");
    // The same width over the game without its six mapping files is none a launch has shown either: the one
    // that was shown was launched at the saved maps' own width.
    {
      const std::vector<std::string> maps{
          "mapping_0000.tif",
          "mapping_0000_x.tif",
          "mapping_0000_y.tif",
          "mapping_0001.tif",
          "mapping_0001_x.tif",
          "mapping_0001_y.tif"};
      for (const std::string& name : maps)
        fs::rename(state / name, state / (name + ".kept"));
      row(shown({}, Program()), "keeps, shown", "without its six mapping files, at the saved maps' own width");
      row(shown({"stitching.max_output_width=1024"}, Program()),
          "keeps, not shown",
          "without its six mapping files, at a narrower width than the saved maps'");
      for (const std::string& name : maps)
        fs::rename(state / (name + ".kept"), state / name);
    }
  }
  write(saved);
}

} // namespace

// A launch against the layers below its line (ViewEditLaunch.h, unit 30g), held row by row to the configurator's
// own function: hm::stitching::PrepareStitchingReframeIntentLocked, asked as Configurator::complete_configuration
// asks it of a calibration that is saved as complete: the layers below the line with the game's file over them,
// the saved calibration's selection and the layers' own width, against the launch's document with its width,
// under the game's two locks. The function says "no view edit" with `false`, and with its flag where the solve's
// choices differ; where it goes on to stage one it holds the saved calibration to be a source of one, which
// this fixture's metadata-only files are not, so "it stages" is `true` or a failure of that hold.
void TheLayersBelowTheLine(
    const fs::path& settings,
    const fs::path& state,
    const fs::path& home,
    const YAML::Node& saved) {
  const fs::path game = state.parent_path();
  const fs::path record = state / hm::stitching::kStitchCanvasProvenanceArtifact;
  const fs::path account = home / ".hstream" / "hstream.yaml";
  std::string kept_record;
  {
    std::ifstream before(record);
    kept_record.assign(std::istreambuf_iterator<char>(before), std::istreambuf_iterator<char>());
  }
  // The maps' record in the fixture's own form, for the width limit `width` the maps were made under: a
  // limit below the source canvas's 2048 narrowed them, any other left them as they were.
  const auto recorded = [&](int width) {
    const bool narrowed = width > 0 && width < 2048;
    std::ofstream(record) << "version=2\nmax-output-width=" << width
                          << "\nmax-canvas-dimension=0\nsource-canvas-width=2048\nsource-canvas-height=1024\n"
                             "canvas-width="
                          << (narrowed ? width : 2048) << "\ncanvas-height=" << (narrowed ? width / 2 : 1024)
                          << "\nmax-output-width-applied=" << (narrowed ? 1 : 0)
                          << "\nmax-canvas-dimension-applied=0\n";
  };
  const auto made = [](amd::ViewOfALaunch view) -> std::string {
    switch (view) {
      case amd::ViewOfALaunch::kPlayed:
        return "played";
      case amd::ViewOfALaunch::kFramedAgain:
        return "framed again";
      case amd::ViewOfALaunch::kSolvedAgain:
        return "solved again";
      case amd::ViewOfALaunch::kOtherSolveSameMaps:
        return "another solve, the same maps";
    }
    return "?";
  };
  // The fixture's calibration with the claim of the solve that made it, which names the control points'
  // selection: a calibration that names none was made with the old one.
  YAML::Node claimed = YAML::Clone(saved);
  claimed["hstream_ui"]["stitching_calibration"]["backend_generation"] =
      YAML::Load("{invalidation_id: solve, control_point_selection: quality-coverage}");
  struct Row {
    const char* what;
    // What the game's settings name beside the fixture's, the account's settings, the line's options, the
    // width limit the saved maps were made under, and what the configurator then makes of the launch.
    const char* own;
    const char* accounts;
    std::vector<std::string> options;
    int maps;
    const char* expected;
    bool claim = true;
  };
  const std::string on =
      "stitching.control_point_filtering.epipolar_ransac=true,"
      "stitching.control_point_filtering.homography_consistency=true";
  const std::vector<Row> rows{
      {"nothing named anywhere, maps of no limit", "{}", "", {}, 0, "played"},
      {"a width by the line where no layer names one, the maps' own",
       "{}",
       "",
       {"stitching.max_output_width=2048"},
       2048,
       "framed again"},
      {"a width by the line where no layer names one, other maps",
       "{}",
       "",
       {"stitching.max_output_width=1536"},
       2048,
       "framed again"},
      {"no width by the line over maps made under one", "{}", "", {}, 2048, "framed again"},
      {"the account's width, the launch's own, over maps of none",
       "{}",
       "stitching: {max_output_width: 1024}\n",
       {},
       0,
       "framed again"},
      {"the account's width over maps of it", "{}", "stitching: {max_output_width: 1024}\n", {}, 1024, "played"},
      {"the game's own width, by the line too, over maps of it",
       "{stitching: {max_output_width: 2048}}",
       "",
       {"stitching.max_output_width=2048"},
       2048,
       "played"},
      {"the game's own width over other maps", "{stitching: {max_output_width: 2048}}", "", {}, 1024, "framed again"},
      {"another width by the line than the game's own",
       "{stitching: {max_output_width: 2048}}",
       "",
       {"stitching.max_output_width=1536"},
       2048,
       "framed again"},
      {"the line's two filters where the layers give none, the maps' own width",
       "{}",
       "",
       {on},
       0,
       "another solve, the same maps"},
      {"the line's two filters and another width: a solve, not a view edit",
       "{}",
       "",
       {on + ",stitching.max_output_width=1536"},
       2048,
       "solved again"},
      {"the line's two filters where the game's own settings name them",
       "{stitching: {control_point_filtering: {epipolar_ransac: true, homography_consistency: true}}}",
       "",
       {on + ",stitching.max_output_width=1536"},
       2048,
       "framed again"},
      {"another matcher by the line",
       "{}",
       "",
       {"stitching.control_point_matcher=superpoint-lightglue"},
       0,
       "another solve, the same maps"},
      {"a filter a calibration generated into the game's settings, on a line that names none",
       "{stitching: {control_point_filtering: {epipolar_ransac: true, homography_consistency: false}}, hstream_ui: "
       "{generated_control_point_filtering: {generated: {epipolar_ransac: true, homography_consistency: false}}}}",
       "",
       {},
       0,
       "another solve, the same maps"},
      {"a calibration that names no selection, and so was made with the old one",
       "{}",
       "",
       {},
       0,
       "another solve, the same maps",
       false},
      {"the same with a width by the line over other maps",
       "{}",
       "",
       {"stitching.max_output_width=1536"},
       2048,
       "solved again",
       false},
  };
  for (const Row& row : rows) {
    YAML::Node own = YAML::Clone(row.claim ? claimed : saved);
    const YAML::Node more = YAML::Load(row.own);
    for (const auto& section : more)
      for (const auto& entry : section.second)
        own[section.first.as<std::string>()][entry.first.as<std::string>()] = entry.second;
    std::ofstream(settings) << own << '\n';
    fs::create_directories(account.parent_path());
    if (*row.accounts)
      std::ofstream(account) << row.accounts;
    else
      fs::remove(account);
    recorded(row.maps);
    const std::string what = std::string("the layers below the line: ") + row.what;
    const auto launch = amd::ResolveProgramLaunch(Launch("game", row.options));
    if (!launch.ok()) {
      Expect(false, what + ": unresolved: " + launch.status().ToString());
      continue;
    }
    // The start-up's reading.
    const amd::LaunchAgainstItsLayers compared = amd::CompareLaunchWithItsLayers(*launch);
    hm::program::ProgramLaunchConfig as_the_launcher;
    as_the_launcher.game = launch->game;
    as_the_launcher.configuration = launch->configuration;
    const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(as_the_launcher);
    Expect(compared.read, what + ": the launch reads against its layers");
    Expect(canvas.ok(), what + ": the maps' record reads: " + canvas.status().ToString());
    if (!compared.read || !canvas.ok())
      continue;
    const std::string mine = made(amd::ViewTheConfiguratorMakes(compared, !*canvas));
    Expect(mine == row.expected, what + ": the start-up reads " + mine + ", expected " + row.expected);
    // The configurator's function, on the two documents the configurator gives it.
    auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game);
    auto transaction = hm::stitching::GameConfigTransactionLock::Acquire(game);
    Expect(artifacts.ok() && transaction.ok(), what + ": the game's two locks");
    if (!artifacts.ok() || !transaction.ok())
      continue;
    const auto published = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(game);
    Expect(
        published.ok() && published->has_value() && (**published).max_output_width == static_cast<size_t>(row.maps),
        what + ": the maps' record reads as the library reads it");
    YAML::Node latest = YAML::LoadFile(settings.string());
    YAML::Node before = hm::config::MergeNodes(YAML::Clone(launch->lower), YAML::Clone(latest), false);
    const auto selection = hm::stitching::read_saved_control_point_selection(latest);
    Expect(selection.ok(), what + ": the saved calibration's selection reads");
    if (!selection.ok())
      continue;
    before["stitching"]["control_point_selection"] = hm::stitching::ControlPointSelectionName(*selection);
    before["stitching"]["max_output_width"] = compared.own_width;
    YAML::Node desired = YAML::Clone(launch->Restored().values);
    desired["stitching"]["max_output_width"] = compared.width;
    bool another_solve = false;
    const auto staged =
        hm::stitching::PrepareStitchingReframeIntentLocked(game, before, desired, "a-view", latest, &another_solve);
    const bool stages = !staged.ok() || *staged;
    const std::string library = stages ? "framed again" : another_solve ? "another solve" : "played";
    const std::string expected =
        std::string(row.expected) == "solved again" || std::string(row.expected) == "another solve, the same maps"
        ? "another solve"
        : row.expected;
    Expect(
        library == expected,
        what + ": the configurator's function says " + library +
            (staged.ok() ? std::string() : " (" + std::string(staged.status().message()) + ")") + ", expected " +
            expected);
    // Where it goes on to stage, what stops it on this fixture is its hold on the source, never the documents.
    if (!staged.ok())
      Expect(
          std::string(staged.status().message()).find("Cannot prepare stitching reframe") == std::string::npos &&
              std::string(staged.status().message()).find("must be a map") == std::string::npos,
          what +
              ": the function was stopped by the source, not by a document: " + std::string(staged.status().message()));
  }
  // The game, its record and the account as they were.
  std::ofstream(settings) << saved << '\n';
  std::ofstream(record) << kept_record;
  fs::remove(account);
}

// A choice of the calibration that is not the saved calibration's own (ChoiceIsNotTheSavedCalibrations): the
// matcher and the control points' filtering of the launch against the claim of the saved state's owner, or,
// where the game has none, against the canvas record of its maps.
// A solve that could not replace the output the game has saved (SolveCannotReplaceTheSavedOutput): a game
// under no owner whose settings name a stitched output and that has none of its mapping files left.
void TheSavedOutput(const fs::path& settings, const fs::path& state, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto forced = [](amd::CalibratingLine line) {
    line.forced = true;
    return line;
  };
  const auto named = [](amd::CalibratingLine line, const std::string& reference) {
    line.reference = reference;
    return line;
  };
  amd::SeenCalibration plays, solves, another;
  solves.solves = true;
  solves.why = "a file of the alignment is missing";
  another.solves = another.another_reference = true;
  const auto kept =
      [&](const std::vector<std::string>& options, const amd::CalibratingLine& line, const amd::SeenCalibration& seen) {
        const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
        if (!launch.ok())
          return "unresolved: " + launch.status().ToString();
        return Said(asking::OfALaunch(*launch, "SolveCannotReplaceTheSavedOutput", [&] {
          return amd::SolveCannotReplaceTheSavedOutput(*launch, line, seen);
        }));
      };
  const std::string refused =
      "calibrating a game whose saved output the solve could not replace: game has none of its mapping files left "
      "and its settings still name a stitched output (rink.stitched_output_generation) under no owner: the "
      "application's configurator would make the alignment again with nothing removed (a file of the alignment is "
      "missing), and the rink mask of that alignment could not be published";
  // The mapping files, by the library's own list.
  std::vector<std::string> maps;
  for (const std::string& name : hm::stitching::required_stitch_artifact_names())
    if (name.rfind("mapping_", 0) == 0)
      maps.push_back(name);
  Expect(maps.size() == 6, "the library's list of a generation's files has six mapping files");
  const auto without = [&](size_t count) {
    for (size_t index = 0; index < count; ++index)
      fs::rename(state / maps[index], state / (maps[index] + ".kept"));
  };
  const auto back = [&] {
    for (const std::string& name : maps)
      if (fs::exists(state / (name + ".kept")))
        fs::rename(state / (name + ".kept"), state / name);
  };
  YAML::Node bare = YAML::Clone(saved);
  bare["hstream_ui"].remove("stitching_calibration");
  write(bare);
  row(kept({}, Program(), solves), "nothing", "a game under no owner that has its maps: the saved output is dropped");
  for (size_t gone = 1; gone < maps.size(); ++gone) {
    without(gone);
    row(kept({}, Program(), solves), "nothing", std::to_string(gone) + " of the six maps gone: one is left");
    back();
  }
  without(maps.size());
  row(kept({}, Program(), solves), refused, "every mapping file gone, under no owner");
  row(kept({}, Panorama(), solves), refused, "and on the panorama's line, whose solve leaves the same game");
  row(kept({}, forced(Program()), solves), "nothing", "a forced launch removes the saved output first");
  row(kept({}, Program(), plays), "nothing", "a launch that makes no alignment");
  // The solve has an owner where the configurator publishes or stages one for the launch's reference.
  row(kept({}, named(Program(), "00:00:05"), another),
      "nothing",
      "a reference by the line that is another time is published under a new owner");
  row(kept({"stitching.stitch_frame_time=00:00:05"}, Program(), solves),
      "nothing",
      "a reference of the settings that is not the beginning: the configurator's claim stages an owner");
  row(kept({}, named(Program(), "00:00:00"), solves), refused, "the line's own reference, the beginning");
  row(kept({"stitching.stitch_frame_time=00:00:05"}, named(Program(), "00:00:00"), solves),
      refused,
      "the line's reference comes first, as the configurator sets its document to it");
  {
    // A game that saves a reference of its own stages none, whatever the time.
    YAML::Node timed = YAML::Clone(bare);
    timed["stitching"]["stitch_frame_time"] = "00:00:05";
    write(timed);
    row(kept({}, Program(), solves), refused, "a game that saves its own reference");
    // The beginning named by the line is another time than that game's: published under a new owner.
    row(kept({}, named(Program(), "00:00:00"), another),
        "nothing",
        "the beginning by the line, on a game whose own reference is another time");
    // No stitched output named: the solve has nothing to replace.
    YAML::Node unnamed = YAML::Clone(bare);
    unnamed["rink"].remove("stitched_output_generation");
    write(unnamed);
    row(kept({}, Program(), solves), "nothing", "a game whose settings name no stitched output");
    unnamed["rink"]["stitched_output_generation"] = YAML::Node();
    write(unnamed);
    row(kept({}, Program(), solves), "nothing", "and one whose output's name is null");
    write(YAML::Load("{}"));
    row(kept({}, Program(), solves), "nothing", "a game whose settings hold nothing");
  }
  // Under an owner the solve replaces what the game saved.
  write(saved);
  row(kept({}, Program(), solves), "nothing", "a game under an owner, every mapping file gone");
  back();
  write(saved);
}

// A saved frame plan, whole, and a calibration's prompts (CalibrationOfALaterPart).
void ThePlansAndThePrompts(const fs::path& settings, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  write(saved);
  amd::SeenCalibration plays, solves, renamed, masks;
  solves.solves = true;
  solves.why = "--force-reconfigure";
  // The line's reference alone, where nothing else shows a solve.
  renamed.another_reference = true;
  masks.masks = true;
  masks.why = "no saved rink mask";
  // What is said of a launch on the game with a plan of `pairs` pairs put into its saved settings (none
  // where `pairs` is below nought): the loader reads a plan whole, and what is asked here is that the game
  // saves one and how many pairs it holds.
  const std::string no_board = "pipeline.hmplaycropper.show-scoreboard=0";
  const auto later = [&](std::vector<std::string> options, const amd::SeenCalibration& seen, int pairs) {
    options.push_back(no_board);
    auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    if (pairs >= 0) {
      YAML::Node plan = launch->saved["stitching"]["calibration_frame_selection"];
      plan["selected"] = YAML::Node(YAML::NodeType::Sequence);
      for (int pair = 0; pair < pairs; ++pair)
        plan["selected"].push_back("a pair");
    }
    return Said(amd::CalibrationOfALaterPart(*launch, Program(), seen, false));
  };
  const auto planned = [](const std::string& what) {
    return "calibrating a game that saves a frame plan: game saves the frame pairs its calibration is solved from "
           "(stitching.calibration_frame_selection), and " +
        what + "; for another count the application's configurator removes the plan";
  };
  const auto counts = [&](const std::string& said, const std::string& key, int holds) {
    return planned("the line names " + said + " (" + key + ") and the plan holds " + std::to_string(holds));
  };
  const std::string one = "stitching.calibration_frame_count=1", two = "stitching.calibration_frame_count=2";
  const std::string own_one = "pipeline.hmstitcher.calibration-frame-count=1";
  // A game without a plan is asked none of it.
  for (const auto* seen : {&plays, &solves, &renamed, &masks})
    row(later({one}, *seen, -1), "nothing", "a game that saves no plan");
  // A plan of two pairs.
  row(later({}, plays, 2), "nothing", "a saved plan, on a line that plays and names no count");
  row(later({}, masks, 2), "nothing", "and on one that makes a mask alone");
  {
    // A count the game's own settings name is no count of the line's: only the launch's own leaves are asked.
    YAML::Node counted = YAML::Clone(saved);
    counted["stitching"]["calibration_frame_count"] = 3;
    write(counted);
    row(later({}, plays, 2), "nothing", "a saved plan, and another count by the game's own settings");
    write(saved);
  }
  row(later({two}, plays, 2), "nothing", "the plan's own number by the line");
  row(later({one}, plays, 2), counts("1 frame pairs", "stitching.calibration_frame_count", 2), "another number");
  row(later({own_one}, plays, 2),
      counts("1 frame pairs", "pipeline.hmstitcher.calibration-frame-count", 2),
      "and by the stitcher's own key");
  row(later({two, own_one}, plays, 2),
      counts("1 frame pairs", "pipeline.hmstitcher.calibration-frame-count", 2),
      "the stitcher's own key counts over the canonical one, as in the configurator");
  row(later({"stitching.calibration_frame_count=many"}, plays, 2),
      counts("a frame count", "stitching.calibration_frame_count", 2),
      "a count that does not read is taken for another");
  // Another count is said of a launch that solves too, before anything of its solve: the configurator
  // removes the plan first.
  row(later({one}, solves, 2),
      counts("1 frame pairs", "stitching.calibration_frame_count", 2),
      "another number on a launch that solves");
  // A reference by the line that is another time: the configurator's own refusal, in its words.
  const std::string fixed =
      std::string("a launch the application's configurator refuses: ") + amd::kPlanFixesTheReference;
  row(later({}, renamed, 2), fixed, "a reference by the line that is another time");
  row(later({two}, renamed, 2), fixed, "whatever the plan's own count by the line");
  {
    // Behind the claim's own refusal, where the saved calibration is bound to a reference, is not complete
    // and the line names its owner.
    YAML::Node bound = YAML::Clone(saved);
    YAML::Node calibration = bound["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "pending";
    calibration["backend_generation"]["invalidation_id"] = "solve";
    calibration["backend_generation"]["stitch_frame_time"] = "00:00:00";
    calibration["backend_generation"]["playback_start_ns"] = 0;
    write(bound);
    const auto of_a_line = [&](bool owner) {
      auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
      if (!launch.ok())
        return "unresolved: " + launch.status().ToString();
      launch->saved["stitching"]["calibration_frame_selection"]["selected"].push_back("a pair");
      amd::CalibratingLine line = Program();
      line.reference = "00:00:05";
      if (owner)
        line.owner = "solve";
      return Said(amd::CalibrationOfALaterPart(*launch, line, renamed, false));
    };
    row(of_a_line(true),
        "a launch the application's configurator refuses: Stitch-frame time differs from the reserved calibration "
        "reference",
        "the claim's refusal comes first where the line names the bound calibration's owner");
    row(of_a_line(false), fixed, "and the plan's where the line names no owner");
    write(saved);
  }
  // A plan that holds no pairs, or whose pairs are no list, holds none.
  row(later({}, plays, 0), "nothing", "an empty plan and no count");
  row(later({one}, plays, 0), counts("1 frame pairs", "stitching.calibration_frame_count", 0), "an empty plan");
  {
    auto launch = amd::ResolveProgramLaunch(Launch("game", {one, no_board}));
    if (launch.ok()) {
      launch->saved["stitching"]["calibration_frame_selection"] = "a plan";
      row(Said(amd::CalibrationOfALaterPart(*launch, Program(), plays, false)),
          counts("1 frame pairs", "stitching.calibration_frame_count", 0),
          "a plan that is no map holds no pairs");
      launch->saved["stitching"]["calibration_frame_selection"] = YAML::Node();
      row(Said(amd::CalibrationOfALaterPart(*launch, Program(), solves, false)),
          "nothing",
          "a plan that is null is none");
    } else {
      Expect(false, "the game resolves: " + launch.status().ToString());
    }
  }
  // A plan that does not parse, on a launch that solves. In the game's file alone it is the stitcher's to
  // refuse, in the library's words; where the launch's layers hold it too, as they do for a game's own
  // file, the library's preparation of the choices reads it first and the values' question says it.
  {
    const std::string said = later({}, solves, 2);
    Expect(
        said.rfind(
            "a solve from a saved frame plan that the stitcher refuses where it starts: game: Player frame", 0) == 0,
        "a plan that does not parse, on a launch that solves: " + said);
  }
  {
    auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
    if (launch.ok()) {
      launch->saved["stitching"]["calibration_frame_selection"]["selected"].push_back("a pair");
      launch->configuration.values["stitching"]["calibration_frame_selection"]["selected"].push_back("a pair");
      const std::string said = Said(amd::CalibrationValueDoesNotRead(*launch, Program()));
      Expect(
          said.rfind("calibrating with a setting that does not read: Player frame selection", 0) == 0,
          "and is said by the values' question: " + said);
    } else {
      Expect(false, "the game resolves: " + launch.status().ToString());
    }
  }

  // The prompts: a variable the stitching library takes for the request, on a launch that calibrates. A
  // calibration that has an owner is opened, with the two tools an answer can call for; one that has none is
  // refused by name, whichever variable asks (PromptLaunch.h; amd_prompt_launch_test has each question's
  // rows). The fixture's game saves its calibration under an owner; `unowned` is that game as the application
  // leaves one it calibrated itself, with no saved state.
  const auto prompted =
      [&](const amd::SeenCalibration& seen, bool managed = false, const amd::CalibratingLine& line = Program()) {
        const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
        return launch.ok() ? Said(amd::CalibrationOfALaterPart(*launch, line, seen, managed))
                           : "unresolved: " + launch.status().ToString();
      };
  YAML::Node unowned = YAML::Clone(saved);
  unowned["hstream_ui"].remove("stitching_calibration");
  const auto no_owner = [](const std::string& variable, const std::string& why, const std::string& ends) {
    return "calibrating with a prompt and no owner: " + variable + " asks for it, and game would be calibrated (" +
        why + ") under no owner: " + ends + "; the AMD launcher reserves an owner for every calibration";
  };
  const std::string unplayed =
      "a prompt is answered for a calibration that has an owner, and no launch of the one application has played "
      "one that has none";
  const auto ends_at = [](const char* sentence) {
    return std::string("the solve would end at its prompt with the game written (") + sentence + ")";
  };
  // A prompt beside what unit 30b opens is played (unit 30g's second part): a calibration that is asked one in
  // the line's own graph under an archive, and one in a managed run, are asked nothing here.
  // The two tools an answer can call for, each named by its variable: a program every host has, and put back.
  std::map<std::string, std::optional<std::string>> tools;
  for (const char* tool : {"HM_NONA", "HM_ENBLEND"}) {
    const char* value = std::getenv(tool);
    tools[tool] = value ? std::optional<std::string>(value) : std::nullopt;
    setenv(tool, "/bin/sh", 1);
  }
  const struct {
    const char* variable;
    // What a solve of a game without an owner would end with under it.
    std::string of_a_solve;
  } prompts[] = {
      {"HSTREAM_RINK_LEVELING_FLOW",
       ends_at("Interactive rink leveling requires a reserved stitching calibration generation")},
      {"HSTREAM_PROJECTION_CROP_FLOW", ends_at("Interactive cropping requires a reserved calibration generation")},
      {"HSTREAM_RINK_MASK_PAINT_FLOW", unplayed}};
  for (const auto& prompt : prompts) {
    const std::string name = prompt.variable;
    amd::SeenCalibration own = solves;
    own.in_its_own_graph = true;
    setenv(prompt.variable, "1", 1);
    row(prompted(solves), "nothing", name + " on a launch that solves, under the saved calibration's owner");
    row(prompted(masks), "nothing", "and on one that makes a mask");
    row(prompted(plays), "nothing", "a launch that plays is asked for no prompt");
    // Under an archive and under a preview in the line's own graph, and in a managed run, a calibration that
    // is asked a prompt is played: the leveling and the crop are asked of a solve, and the review of a mask
    // that is made. The question learns of an output from the line alone, so these rows' lines name one.
    amd::SeenCalibration own_and_masks = own;
    own_and_masks.masks = true;
    for (const char* output : {"ENCODE_FILE", "RENDER"}) {
      const amd::CalibratingLine under = Program({output});
      row(prompted(own, false, under), "nothing", name + " in the line's own graph, on a line with " + output);
      row(prompted(own_and_masks, false, under), "nothing", "and where a mask is made too, whichever variable asks");
    }
    row(prompted(own, false, Program({"RENDER", "ENCODE_FILE"})), "nothing", "and with a preview beside an archive");
    row(prompted(solves, true), "nothing", name + " in a managed run");
    row(prompted(masks, true), "nothing", "and of a mask alone there");
    row(prompted(own, true, Program({"ENCODE_FILE"})), "nothing", "and in the line's own graph there, into an archive");
    write(unowned);
    row(prompted(solves),
        no_owner(name, "--force-reconfigure", prompt.of_a_solve),
        name + " on a solve of a game that saves no owner");
    row(prompted(masks), no_owner(name, "no saved rink mask", unplayed), "and on a mask alone of such a game");
    row(prompted(plays), "nothing", "a launch that plays such a game is asked for no prompt");
    row(prompted(own),
        no_owner(name, "--force-reconfigure", prompt.of_a_solve),
        "the owner is said in the line's own graph too");
    for (const char* other : {"0", "", "true", "yes", "2"}) {
      setenv(prompt.variable, other, 1);
      row(prompted(solves), "nothing", name + " as `" + other + "` asks for nothing");
    }
    unsetenv(prompt.variable);
    row(prompted(solves), "nothing", name + " not set");
    write(saved);
  }
  {
    // A launch that is asked its leveling or its crop is asked for the two tools; the game's own settings
    // file is no program.
    const std::string missing =
        "calibrating with a prompt without Hugin's tools: HM_ENBLEND is not executable: " + settings.string() +
        " (an operator's answer can ask for the crop by the content, or for a geometry the in-process renderer "
        "declines, and nona and enblend render both)";
    setenv("HM_ENBLEND", settings.c_str(), 1);
    for (const char* variable : {"HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_PROJECTION_CROP_FLOW"}) {
      setenv(variable, "1", 1);
      row(prompted(solves), missing, std::string(variable) + " on a solve under its owner, with a tool missing");
      row(prompted(masks), "nothing", "a mask alone is asked no geometry, and no tool");
      write(unowned);
      row(prompted(solves).rfind("calibrating with a prompt and no owner: ", 0) == 0 ? "the owner" : "another",
          "the owner",
          "the owner is asked before the tools");
      write(saved);
      unsetenv(variable);
    }
    setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
    row(prompted(solves), "nothing", "the paint's variable alone on a solve asks for no tool");
    unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
    row(prompted(solves), "nothing", "no variable: no tool is asked for");
    setenv("HM_ENBLEND", "/bin/sh", 1);
  }

  // THE REVIEW OF A SAVED ICE MASK: with the variable of the mask's review at exactly 1, a saved mask that is
  // not marked reviewed is one the launch makes again (SeeCalibration), under the review's prompt: opened
  // where the calibration has an owner, on Program's line and on the panorama's with its mask, and refused by
  // name where it has none. The AMD launcher opens the review of the saved mask on Program's line there,
  // with no calibration.
  {
    const std::string unreviewed = no_owner(
        "HSTREAM_RINK_MASK_PAINT_FLOW",
        "the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review "
        "(rink.mask_frame.manually_reviewed)",
        unplayed);
    // What the start-up sees of the game with `mark` put into its mask's record as it is written (nothing
    // where empty), under an owner or with no saved state, and what the later part's question says of that.
    const auto reviewed = [&](const std::string& mark, const amd::CalibratingLine& line, bool owned = true) {
      YAML::Node game = YAML::Clone(owned ? saved : unowned);
      if (!mark.empty())
        game["rink"]["mask_frame"]["manually_reviewed"] = YAML::Load(mark);
      write(game);
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
      if (!launch.ok())
        return "unresolved: " + launch.status().ToString();
      const auto seen = amd::SeeCalibration(*launch, line, false);
      if (!seen.ok())
        return "unseen: " + seen.status().ToString();
      return Said(asking::OfALaunch(*launch, "CalibrationOfALaterPart", [&] {
        return amd::CalibrationOfALaterPart(*launch, line, *seen, false);
      }));
    };
    // The variable at 1 or not, the mask marked or not, the calibration owned or not; on each line that
    // makes a mask.
    setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
    row(reviewed("", Program()), "nothing", "the review asked, the mask not marked, under an owner: Program's line");
    row(reviewed("", Panorama(true)), "nothing", "and the panorama's line with its mask");
    row(reviewed("", Program(), false), unreviewed, "the same of a game that saves no owner: Program's line");
    row(reviewed("", Panorama(true), false), unreviewed, "and the panorama's line with its mask");
    row(reviewed("", Panorama()), "nothing", "the panorama alone makes no mask and is not asked");
    row(reviewed("", Panorama(), false), "nothing", "whoever owns its calibration");
    row(reviewed("true", Program()), "nothing", "the review asked, the mask marked reviewed");
    row(reviewed("true", Panorama(true)), "nothing", "and for the panorama's line with its mask");
    row(reviewed("true", Program(), false), "nothing", "a marked mask of a game that saves no owner is played");
    unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
    row(reviewed("", Program()), "nothing", "no review asked, the mask not marked");
    row(reviewed("", Program(), false), "nothing", "and of a game that saves no owner");
    row(reviewed("true", Program()), "nothing", "no review asked, the mask marked reviewed");
    setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "0", 1);
    row(reviewed("", Program()), "nothing", "the variable at another value, the mask not marked");
    row(reviewed("", Panorama(true)), "nothing", "and for the panorama's line with its mask");
    row(reviewed("", Program(), false), "nothing", "and of a game that saves no owner");
    unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
  }
  for (const auto& [tool, value] : tools) {
    if (value)
      setenv(tool.c_str(), value->c_str(), 1);
    else
      unsetenv(tool.c_str());
  }
  write(saved);
}

// What the panorama's line says of a recording (PanoramaLineReadsNoRecording): the two readers the
// application asks of every line, held to their own words.
void ThePanoramasRecording(const fs::path& settings, const YAML::Node& saved) {
  std::ofstream(settings) << saved << '\n';
  const std::string refused = "a launch the application refuses once the game is claimed: ";
  for (const auto& options :
       {std::vector<std::string>{},
        {"telemetry.reuse.mode=bogus"},
        {"telemetry.reuse.mode=tracks"},
        {"telemetry.reuse.mode=detections"},
        {"rink.camera.look_ahead.enabled=true"},
        {"rink.camera.look_ahead.enabled=maybe"}}) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    const std::string what = options.empty() ? "a line that names nothing" : options.front();
    if (!launch.ok()) {
      Expect(false, "the game resolves (" + what + "): " + launch.status().ToString());
      continue;
    }
    // What the application's two readers say of the same settings.
    std::string expected = "nothing";
    const auto replay = hm::recording::ReadReplaySelection(launch->configuration.values);
    if (!replay.ok()) {
      expected = refused + std::string(replay.status().message());
    } else if (const auto plans = hm::tracking::ResolveLookAheadLaunch(launch->configuration.values, false, false);
               !plans.ok()) {
      expected = refused + std::string(plans.status().message());
    }
    const std::string said = Said(asking::OfALaunch(*launch, "PanoramaLineReadsNoRecording", [&] {
      return amd::PanoramaLineReadsNoRecording(*launch);
    }));
    Expect(said == expected, "the panorama's line and " + what + ": " + said);
    if (what == "telemetry.reuse.mode=bogus")
      Expect(said != "nothing", "a selection that does not read is refused: " + said);
    if (what == "a line that names nothing" || what == "telemetry.reuse.mode=tracks")
      Expect(said == "nothing", what + " is read: " + said);
  }
  // The sample application's timed remake of its pipeline (PipelineMadeAgainOnATimer): refused where the
  // key resolves to anything but the number nought.
  const auto remade = [&](const std::vector<std::string>& options) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok()
        ? Said(
              asking::OfALaunch(
                  *launch, "PipelineMadeAgainOnATimer", [&] { return amd::PipelineMadeAgainOnATimer(*launch); }))
        : "unresolved: " + launch.status().ToString();
  };
  const auto timer = [](const std::string& value) {
    return "a pipeline that is made again on a timer (pipeline.tests.pipeline-recreate-sec " + value +
        "): the application would destroy its pipeline and make it again while game plays, which no launch of the "
        "one application has done";
  };
  Expect(remade({}) == "nothing", "a launch that names no timer: " + remade({}));
  for (const char* none : {"0", "00", "-0"})
    Expect(
        remade({std::string("pipeline.tests.pipeline-recreate-sec=") + none}) == "nothing",
        std::string("a timer of ") + none + " is none");
  for (const char* some : {"5", "1", "-1", "soon", "0.5"}) {
    const std::string said = remade({std::string("pipeline.tests.pipeline-recreate-sec=") + some});
    Expect(said == timer(some), std::string("a timer of ") + some + ": " + said);
  }
  // The stitching benchmark's line is asked of its pipeline as the application's own function leaves it
  // once everything of the launch is applied, and that function sets the timer to nought (TheShaping has
  // what it makes of a pipeline that asks for the remake): whatever names the key, the benchmark's launch
  // asks for no remake.
  const auto benchmarked = [&](const std::vector<std::string>& options) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? Said(
                             asking::OfALaunch(
                                 *launch,
                                 "PipelineMadeAgainOnATimer",
                                 [&] { return amd::PipelineMadeAgainOnATimer(*launch, /*benchmark=*/true); }))
                       : "unresolved: " + launch.status().ToString();
  };
  for (const char* some : {"5", "soon"}) {
    const std::string option = std::string("pipeline.tests.pipeline-recreate-sec=") + some;
    Expect(benchmarked({option}) == "nothing", "the benchmark's line and a timer of " + std::string(some));
    Expect(remade({option}) == timer(some), "which any other line is refused for");
  }
  {
    // A layer of settings can name it too: the game's own.
    YAML::Node layered = YAML::Clone(saved);
    layered["pipeline"]["tests"]["pipeline-recreate-sec"] = 7;
    std::ofstream(settings) << layered << '\n';
    Expect(remade({}) == timer("7"), "a timer the game's own settings name: " + remade({}));
    Expect(remade({"pipeline.tests.pipeline-recreate-sec=0"}) == "nothing", "which the line's option takes back");
    Expect(benchmarked({}) == "nothing", "and which the benchmark's line is not asked for");
    std::ofstream(settings) << saved << '\n';
  }
}

void TheChoices(const fs::path& settings, const fs::path& state, const YAML::Node& fixture) {
  // The fixture's claims and records are of a calibration from before the selection's method was recorded,
  // which was made with the method of then. Its game names that method, so that a launch that names no
  // other asks for the one the calibration has, and the rows of the matcher and the filtering read as they
  // did; the method has its own rows below.
  YAML::Node named = YAML::Clone(fixture);
  named["stitching"]["control_point_selection"] = "legacy";
  const YAML::Node saved = named;
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  // A line that is not forced, of the game's own reference; and the same choices on a forced line and on
  // one whose reference is another time.
  amd::SeenCalibration playing, renamed;
  renamed.solves = renamed.another_reference = true;
  const auto asks =
      [&](const std::vector<std::string>& options, const amd::CalibratingLine& line, const amd::SeenCalibration& seen) {
        const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
        if (!launch.ok())
          return "unresolved: " + launch.status().ToString();
        return Said(asking::OfALaunch(*launch, "ChoiceIsNotTheSavedCalibrations", [&] {
          return amd::ChoiceIsNotTheSavedCalibrations(*launch, line, seen);
        }));
      };
  const auto choice = [&](const std::vector<std::string>& options) { return asks(options, Program(), playing); };
  const auto forced_choice = [&](const std::vector<std::string>& options) {
    amd::CalibratingLine line = Program();
    line.forced = true;
    amd::SeenCalibration solves;
    solves.solves = true;
    return asks(options, line, solves);
  };
  const auto renamed_choice = [&](const std::vector<std::string>& options) {
    amd::CalibratingLine line = Program();
    line.reference = "00:00:05";
    return asks(options, line, renamed);
  };
  // A forced line that names an owner: the saved calibration's, which is `solve` in every game of this
  // function, or another.
  const auto forced_owned_by = [&](const std::string& owner, const std::vector<std::string>& options) {
    amd::CalibratingLine line = Program();
    line.forced = true;
    line.owner = owner;
    amd::SeenCalibration solves;
    solves.solves = true;
    return asks(options, line, solves);
  };
  const auto forced_owned = [&](const std::vector<std::string>& options) { return forced_owned_by("solve", options); };
  // A line that is not forced and names the saved owner, and a line the start-up sees solve.
  const auto owned_choice = [&](const std::vector<std::string>& options) {
    amd::CalibratingLine line = Program();
    line.owner = "solve";
    return asks(options, line, playing);
  };
  const auto solving_choice = [&](const std::vector<std::string>& options) {
    amd::SeenCalibration solves;
    solves.solves = true;
    return asks(options, Program(), solves);
  };
  const fs::path record = state / hm::stitching::kStitchCanvasProvenanceArtifact;
  std::string legacy;
  {
    std::ifstream input(record);
    legacy.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }
  const std::string on = "stitching.control_point_filtering.epipolar_ransac=true";
  const std::string both_on = on + ",stitching.control_point_filtering.homography_consistency=true";
  const std::string loftr = "stitching.control_point_matcher=loftr";
  const auto filters = [](bool epipolar, bool homography) {
    return std::string("the control points' filtering {epipolar-ransac=") + (epipolar ? "true" : "false") +
        ", homography-consistency=" + (homography ? "true" : "false") + "}";
  };

  // The game as the fixture saves it: a state without a claim, and a record that names no matcher.
  row(choice({}), "nothing", "a game whose canvas record names no matcher has nothing to compare");
  row(choice({both_on}), "nothing", "whatever the line names");
  row(choice({loftr}), "nothing", "another matcher included");

  // A claim of the saved state's owner.
  const auto claimed = [&](const std::string& owner, const std::string& claimant, bool epipolar, bool homography) {
    YAML::Node game = YAML::Clone(saved);
    YAML::Node calibration = game["hstream_ui"]["stitching_calibration"];
    calibration["invalidation_id"] = owner;
    YAML::Node claim = calibration["backend_generation"];
    claim["invalidation_id"] = claimant;
    claim["control_point_matcher"] = "akaze-hamming";
    claim["control_point_filtering"]["epipolar_ransac"] = epipolar;
    claim["control_point_filtering"]["homography_consistency"] = homography;
    return game;
  };
  const auto superseded = [](const std::string& asked, const std::string& reserved) {
    return "a launch the application's configurator refuses: Stitching backend choices were superseded for this "
           "calibration generation (the launch asks for " +
        asked + " and the saved calibration of game was reserved with " + reserved + ")";
  };
  write(claimed("solve", "solve", true, true));
  row(choice({both_on}), "nothing", "the claim's own filtering");
  row(choice({on}),
      superseded(filters(true, false), filters(true, true)),
      "one filter of the claim's two, the other the baseline's");
  row(choice({}),
      superseded(filters(false, false), filters(true, true)),
      "a line that names neither asks for the baseline's, which is not the claim's");
  row(choice({both_on, loftr}),
      superseded("the matcher loftr", "the matcher akaze-hamming"),
      "another matcher, said before the filtering");
  // On a forced line the configurator reserves the launch's choices under a new owner, behind a clean that
  // removes the saved output: the launch makes the calibration again with them. On a line whose reference is
  // another time it reserves them too, and the launch does not end well: refused by name.
  const auto renamed_with = [](const std::string& asked, const std::string& with, const std::string& had) {
    return "calibrating again at another reference with another choice than the saved calibration's: the launch "
           "asks for " +
        asked + " and the saved calibration of game " + with + " " + had +
        ": on such a line the application solves, frames the alignment again in a pass of its own, makes the "
        "mask in a third pass, and its count of preparation passes then ends the launch";
  };
  // A forced line whose reference is another time than the game's: a line of another reference, asked before
  // the forced line's own rule.
  const auto forced_renamed_choice = [&](const std::vector<std::string>& options) {
    amd::CalibratingLine line = Program();
    line.forced = true;
    line.reference = "00:00:05";
    return asks(options, line, renamed);
  };
  // The two benchmarks' lines, which play: the stitching benchmark's and the detection benchmark's.
  const auto benchmark_choice = [&](const std::vector<std::string>& options, bool detection) {
    amd::CalibratingLine line = Panorama();
    line.benchmark = true;
    line.detection = detection;
    return asks(options, line, playing);
  };
  row(forced_choice({on}), "nothing", "a forced line with another filtering than the claim's");
  row(forced_renamed_choice({on}),
      renamed_with(filters(true, false), "was reserved with", filters(true, true)),
      "a forced line of another reference with another filtering than the claim's");
  row(forced_renamed_choice({both_on, loftr}),
      renamed_with("the matcher loftr", "was reserved with", "the matcher akaze-hamming"),
      "and with another matcher");
  row(forced_renamed_choice({both_on}), "nothing", "a forced line of another reference with the claim's own choices");
  row(renamed_choice({on}),
      renamed_with(filters(true, false), "was reserved with", filters(true, true)),
      "a line of another reference with another filtering than the claim's");
  row(forced_choice({both_on, loftr}), "nothing", "a forced line with another matcher");
  row(forced_choice({on, loftr}), "nothing", "and with another matcher and another filtering");
  row(renamed_choice({both_on, loftr}),
      renamed_with("the matcher loftr", "was reserved with", "the matcher akaze-hamming"),
      "a line of another reference with another matcher");
  row(forced_choice({both_on}), "nothing", "a forced line with the claim's own choices");
  row(renamed_choice({both_on}), "nothing", "and a line of another reference with them");
  write(claimed("solve", "solve", false, false));
  row(choice({}), "nothing", "a claim of the baseline's filtering and a line that names none");
  row(choice({on}), superseded(filters(true, false), filters(false, false)), "and a filter the claim has not");
  // A claim whose two filters differ: each is read for itself.
  write(claimed("solve", "solve", true, false));
  row(choice({on}), "nothing", "a claim of one filter and a line that names that one");
  row(choice({both_on}),
      superseded(filters(true, true), filters(true, false)),
      "and a line that names both: the claim's two are said each as it is");
  // A claim of another owner than the saved state's is no claim of this calibration: the record decides.
  write(claimed("solve", "another", true, true));
  row(choice({}), "nothing", "a claim of another owner, and a record that names no matcher");
  {
    // A claim from before the filters were recorded has none to compare; its matcher is compared.
    YAML::Node game = claimed("solve", "solve", true, true);
    game["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("control_point_filtering");
    write(game);
    row(choice({}), "nothing", "a claim without a filtering");
    row(choice({loftr}), superseded("the matcher loftr", "the matcher akaze-hamming"), "its matcher still counts");
    // Manual control points pass the filters by.
    YAML::Node manual = claimed("solve", "solve", true, true);
    manual["stitching"]["manual_control_points"] = "sha256:points";
    write(manual);
    row(choice({}), "nothing", "a calibration from manual control points has no filtering to compare");
  }

  // The selection's method (unit 30e), and a forced line that names the saved owner, against a whole claim: one
  // the library's own reservation makes for the game's choices
  // (hm::stitching::reserve_stitching_backend_generation_in_config), with its method as the reservation
  // records it, set to another, or taken out, as a claim from before the method was recorded has none. The
  // launch's method is the one its layers resolve; the game names none of its own.
  {
    const std::string coverage = "stitching.control_point_selection=quality-coverage";
    const std::string then_method = "stitching.control_point_selection=legacy";
    // The launch's choices as the library's preparation gives them for a reservation, and the game's document
    // as it leaves it.
    const auto prepared_for = [&](const std::vector<std::string>& options,
                                  YAML::Node* document) -> std::optional<hm::stitching::StitchingBackendChoices> {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      Expect(launch.ok(), "the game resolves for a reservation: " + launch.status().ToString());
      if (!launch.ok())
        return std::nullopt;
      YAML::Node effective = YAML::Clone(launch->Restored().values), written = YAML::Clone(launch->saved);
      const bool restored = hm::stitching::RestoreCalibrationBackendChoices(written);
      const auto prepared = hm::stitching::PrepareCalibrationBackendChoices(
          effective,
          launch->lower,
          written,
          launch->saved,
          launch->Restored().ranks,
          restored,
          /*reserve_generation=*/true);
      Expect(prepared.ok() && *prepared, "the launch's choices are prepared: " + prepared.status().ToString());
      *document = written;
      return prepared.ok() ? *prepared : std::nullopt;
    };
    // The fixture's game, which names no method of its own, with a whole claim of its saved owner. The claim
    // records `method`; or none, where `method` is null; or a null, where it is "~".
    const auto reserved_with = [&](const char* method) {
      YAML::Node game = YAML::Clone(fixture);
      game["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
      game["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
      write(game);
      YAML::Node document;
      const auto own = prepared_for({}, &document);
      if (!own)
        return game;
      const absl::Status reserved =
          hm::stitching::reserve_stitching_backend_generation_in_config(document, "solve", *own);
      Expect(reserved.ok(), "a claim of the saved owner is reserved: " + reserved.ToString());
      YAML::Node claim = document["hstream_ui"]["stitching_calibration"]["backend_generation"];
      Expect(
          claim["control_point_matcher"].IsDefined() && claim["control_point_selection"].IsDefined() &&
              claim["mapping_backend"].IsDefined() && claim["projection_parameters"].IsDefined() &&
              claim["projection_framing"].IsDefined(),
          "the library's reservation records the matcher, the method and the rest of a whole claim");
      if (!method)
        claim.remove("control_point_selection");
      else if (std::string(method) == "~")
        claim["control_point_selection"] = YAML::Node(YAML::NodeType::Null);
      else
        claim["control_point_selection"] = method;
      document["stitching"].remove("control_point_selection");
      document["hstream_ui"].remove("generated_control_point_selection");
      return document;
    };
    // What the library's reservation answers the launch with these options, of the game as it stands, and the
    // method the claim records behind it.
    const auto reservation = [&](const std::vector<std::string>& options, std::string* recorded) {
      YAML::Node document;
      const auto asked = prepared_for(options, &document);
      if (!asked)
        return std::string("unprepared");
      const absl::Status taken =
          hm::stitching::reserve_stitching_backend_generation_in_config(document, "solve", *asked);
      const YAML::Node method =
          document["hstream_ui"]["stitching_calibration"]["backend_generation"]["control_point_selection"];
      *recorded = method.IsDefined() && method.IsScalar() ? method.Scalar() : std::string("none");
      return taken.ok() ? std::string("taken") : std::string(taken.message());
    };
    // What the library's preparation of the launch's choices answers, of the game as it stands.
    const auto preparation = [&](const std::vector<std::string>& options) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok())
        return std::string("unresolved");
      YAML::Node effective = YAML::Clone(launch->Restored().values), written = YAML::Clone(launch->saved);
      const bool restored = hm::stitching::RestoreCalibrationBackendChoices(written);
      const auto prepared = hm::stitching::PrepareCalibrationBackendChoices(
          effective,
          launch->lower,
          written,
          launch->saved,
          launch->Restored().ranks,
          restored,
          /*reserve_generation=*/true);
      return prepared.ok() ? std::string("prepared") : std::string(prepared.status().message());
    };
    const std::string library = "Stitching backend choices were superseded for this calibration generation: ";
    // The configurator's words with the remedy: the line that plays the saved calibration as it is.
    const auto methods = [&](const std::string& asked, const std::string& reserved) {
      return superseded(
          "the control points' selection " + asked,
          "the control points' selection " + reserved + "; a line that names stitching.control_point_selection=" +
              reserved + " plays the saved calibration as it is");
    };
    // The words for a claim that records no method.
    const auto unrecorded = [](bool pending) {
      return std::string(
                 "calibrating for a selection's method the saved calibration does not record: the launch asks for "
                 "the control points' selection quality-coverage, and the saved calibration of game was reserved "
                 "before the method was recorded, with the control points' selection legacy: the application's "
                 "configurator would record the launch's method under that reservation, and ") +
          (pending ? "the pending calibration would be made with it; a line that names "
                     "stitching.control_point_selection=legacy makes the pending calibration with that method"
                   : "the calibration would be made again with it; a line that names "
                     "stitching.control_point_selection=legacy plays the saved calibration as it is");
    };
    std::string recorded;

    // A CLAIM THAT RECORDS NO METHOD, from before the method was recorded. The library takes it for the
    // method of then, and records a launch's own method in it: the configurator does not refuse that launch,
    // the calibration is made again with the launch's method. Refused here in words of its own.
    write(reserved_with(nullptr));
    row(choice({}), unrecorded(false), "a claim that records no method, and a line that names none");
    row(choice({coverage}), unrecorded(false), "the baseline's method by the line");
    row(choice({then_method}), "nothing", "the method of then by the line, which plays the saved calibration");
    row(reservation({}, &recorded), "taken", "the library's reservation takes the launch's method for such a claim");
    row(recorded, "quality-coverage", "and records it there");
    row(reservation({then_method}, &recorded), "taken", "as it takes the method of then");
    row(forced_choice({}), "nothing", "a forced line that names no owner makes the calibration again with it");
    row(forced_owned({}),
        "nothing",
        "a forced line that names the saved owner: its claim takes the launch's method, and nothing is refused");
    row(renamed_choice({}),
        renamed_with(
            "the control points' selection quality-coverage",
            "was reserved with",
            "the control points' selection legacy"),
        "and a line of another reference is refused for it by name");
    row(forced_renamed_choice({}),
        renamed_with(
            "the control points' selection quality-coverage",
            "was reserved with",
            "the control points' selection legacy"),
        "a forced one too");
    // The stitching benchmark's line is not asked for the method: the configurator writes and reserves nothing
    // there, and the library reads such a game's method as the saved calibration's own. The detection
    // benchmark's line is asked as any line that plays.
    row(benchmark_choice({}, false),
        "nothing",
        "the stitching benchmark's line of a game whose claim records no method");
    row(benchmark_choice({}, true), unrecorded(false), "the detection benchmark's line of that game");
    {
      // The same claim of a calibration that is pending: its solve would go on with the launch's method.
      YAML::Node pending = reserved_with(nullptr);
      pending["hstream_ui"]["stitching_calibration"]["status"] = "pending";
      write(pending);
      row(choice({}), unrecorded(true), "a pending calibration whose claim records no method");
      row(choice({then_method}), "nothing", "which the line that names the method of then makes with that method");
      row(reservation({}, &recorded), "taken", "the library's reservation takes the launch's method for it too");
      row(recorded, "quality-coverage", "and records it there");
    }

    // A METHOD THAT DOES NOT READ. The library reads a complete game's method from the game's own setting,
    // else from the claim of the saved owner, and the application reads it so of every complete game once
    // the game is claimed: a claim's method that is null or no method's name ends the launch there. Refused
    // before the claim in the library's words, on every line but the two that put the game under a new owner
    // first.
    const std::string refuses = "a launch the application's configurator refuses: ";
    const std::string no_name = "stitching.control_point_selection must be legacy or quality-coverage: ";
    for (const char* held : {"~", "bogus"}) {
      const std::string words = no_name + (std::string(held) == "~" ? "null" : held);
      const std::string what = std::string(" (the claim's method ") + held + ")";
      write(reserved_with(held));
      row(choice({}), refuses + words, "a complete game whose claim's method does not read" + what);
      row(preparation({}), words, "the library's preparation ends that launch in those words" + what);
      row(choice({then_method}), refuses + words, "whatever method the line names" + what);
      row(forced_owned({}), refuses + words, "and on a forced line that names the saved owner" + what);
      row(forced_choice({}), "nothing", "a forced line that names no owner stages a new capture first" + what);
    }
    // A line of another reference publishes the game pending under a new owner first: a null is then no
    // method, and another word is not read.
    write(reserved_with("~"));
    row(renamed_choice({}),
        renamed_with(
            "the control points' selection quality-coverage",
            "was reserved with",
            "the control points' selection legacy"),
        "a line of another reference on a game whose claim's method is null");
    write(reserved_with("bogus"));
    row(renamed_choice({}), "nothing", "and on one whose claim's method is no method's name");
    {
      // A game that names a method of its own: the library reads that one, and the claim's only where the
      // launch's choices are reserved under the claim's owner again.
      YAML::Node own = reserved_with("bogus");
      own["stitching"]["control_point_selection"] = "quality-coverage";
      write(own);
      row(choice({}), "nothing", "a complete game that names its own method, on a line that plays");
      row(preparation({}), "prepared", "the library's preparation reads the game's own method");
      row(owned_choice({}), refuses + no_name + "bogus", "the same game on a line that names the claim's owner");
      row(solving_choice({}), refuses + no_name + "bogus", "and on a line the start-up sees solve");
      row(reservation({}, &recorded),
          no_name + "bogus",
          "the library's reservation under that owner ends the launch in those words");
      // A null there is no method to the reservation, which records the launch's own in its place.
      YAML::Node none = reserved_with("~");
      none["stitching"]["control_point_selection"] = "quality-coverage";
      write(none);
      row(choice({}), unrecorded(false), "a claim whose method is null, on a game that names its own method");
      row(reservation({}, &recorded), "taken", "the library's reservation takes the launch's method for it");
      row(recorded, "quality-coverage", "and records it in the null's place");
    }
    {
      // A pending calibration: the launch's choices are reserved under its owner again on every line that
      // does not stage a new one.
      YAML::Node pending = reserved_with("bogus");
      pending["hstream_ui"]["stitching_calibration"]["status"] = "pending";
      write(pending);
      row(choice({}), refuses + no_name + "bogus", "a pending calibration whose claim's method does not read");
      row(reservation({}, &recorded),
          no_name + "bogus",
          "the library's reservation under its owner ends that launch in those words");
      row(forced_choice({}), "nothing", "a forced line that names no owner stages a new capture first");
    }

    // A CLAIM THAT RECORDS THE METHOD OF THEN: the library refuses a launch of another method, and the
    // configurator's words are said.
    write(reserved_with("legacy"));
    row(choice({}), methods("quality-coverage", "legacy"), "a claim that records the method of then");
    row(benchmark_choice({}, false), "nothing", "the stitching benchmark's line is not asked for the method");
    row(benchmark_choice({loftr}, false),
        superseded("the matcher loftr", "the matcher akaze-hamming"),
        "and is asked for the matcher, as before");
    row(reservation({}, &recorded),
        library + "selection expected quality-coverage, reserved legacy;",
        "the library's reservation refuses the launch's method for such a claim");
    row(recorded, "legacy", "and leaves the claim's own");
    row(choice({then_method}), "nothing", "which the line names to play the game");
    row(forced_choice({}), "nothing", "a forced line that names no owner");
    // A forced line that names the saved owner: the configurator reserves the line's choices under that owner,
    // and the library refuses them against its claim. A forced line never plays the saved calibration as it
    // is, so its words name no line that does.
    row(forced_owned({}),
        superseded("the control points' selection quality-coverage", "the control points' selection legacy"),
        "a forced line that names the saved owner, with another method than its claim records");
    row(forced_owned({then_method}), "nothing", "and with the claim's own method");
    row(forced_owned_by("another", {}),
        "nothing",
        "a forced line that names another owner than the saved one is another question's to refuse");

    // A CLAIM THAT RECORDS THE BASELINE'S METHOD, and the other choices against a whole claim.
    write(reserved_with("quality-coverage"));
    row(choice({}), "nothing", "a claim of the baseline's method, and a line that names none");
    row(choice({then_method}), methods("legacy", "quality-coverage"), "the method of then by the line");
    row(forced_owned({}), "nothing", "a forced line that names the saved owner, with the claim's own choices");
    row(forced_owned({loftr}),
        superseded("the matcher loftr", "the matcher akaze-hamming"),
        "a forced line that names the saved owner, with another matcher than its claim records");
    row(reservation({loftr}, &recorded),
        library + "matcher expected loftr, reserved akaze-hamming;",
        "which the library's reservation refuses under that owner");
    row(forced_owned({on}), superseded(filters(true, false), filters(false, false)), "and with another filtering");
    row(forced_choice({loftr}), "nothing", "a forced line that names no owner, with another matcher");
    row(forced_owned_by("another", {loftr}), "nothing", "and one that names another owner than the saved one");
    {
      // Manual control points have no method to compare.
      YAML::Node manual = reserved_with("quality-coverage");
      manual["stitching"]["manual_control_points"] = "sha256:points";
      write(manual);
      row(choice({then_method}), "nothing", "a calibration from manual control points has no method to compare");
    }
    {
      // A claim that names no matcher is no whole claim: it has no method either.
      YAML::Node partial = claimed("solve", "solve", true, true);
      partial["stitching"].remove("control_point_selection");
      partial["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("control_point_matcher");
      write(partial);
      row(choice({both_on}), "nothing", "a claim that names no matcher has no method to compare");
    }
  }

  // No claim: the canvas record of the game's maps. One of the first that names a matcher has no filtering
  // of its own, and the library takes the one that matcher had then. First on a game whose settings name no
  // stitched output.
  YAML::Node outputless = YAML::Clone(saved);
  outputless["rink"].remove("stitched_output_generation");
  write(outputless);
  std::ofstream(record)
      << "version=6\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\nmapping-backend=nona\nprojection=general-panini\n"
         "projection-parameters=100,0,0\nprojection-auto-fov=1\nprojection-horizontal-fov=195\n"
         "projection-auto-canvas=1\nprojection-auto-crop=0\ncontrol-point-matcher=akaze-hamming\n"
         "akaze-calibration-fingerprint=absent\n";
  const auto read = hm::stitching::HuginProject::ReadCanvasProvenanceAtDirectory(state);
  Expect(
      read.ok() && *read && (*read)->control_point_matcher &&
          *(*read)->control_point_matcher == hm::stitching::ControlPointMatcher::kAkazeHamming &&
          !(*read)->control_point_filtering,
      "the record of this section reads: a matcher and no filtering of its own");
  const auto then = hm::stitching::LegacyControlPointFiltering(hm::stitching::ControlPointMatcher::kAkazeHamming);
  const std::string as_then = std::string("stitching.control_point_filtering.epipolar_ransac=") +
      (then.epipolar_ransac ? "true" : "false") + ",stitching.control_point_filtering.homography_consistency=" +
      (then.homography_consistency ? "true" : "false");
  const std::string not_then = std::string("stitching.control_point_filtering.epipolar_ransac=") +
      (then.epipolar_ransac ? "false" : "true") + ",stitching.control_point_filtering.homography_consistency=" +
      (then.homography_consistency ? "true" : "false");
  const auto again = [](const std::string& asked, const std::string& made, const std::string& why) {
    return "calibrating again for another choice of the calibration: the launch asks for " + asked +
        " and the saved calibration of game was made with " + made + ", by its canvas record: " + why;
  };
  const std::string no_mask = "the alignment made again could not publish its rink mask, because the game's saved "
                              "output is complete and its calibration is not pending";
  const std::string not_shown = "no launch of the one application has made a calibration again for another choice";
  row(choice({as_then}), "nothing", "the record's matcher and the filtering it had then");
  row(choice({as_then, loftr}),
      again("the matcher loftr", "the matcher akaze-hamming", not_shown),
      "another matcher than the record's, on a game without a saved output");
  row(choice({not_then}),
      again(filters(!then.epipolar_ransac, then.homography_consistency),
            filters(then.epipolar_ransac, then.homography_consistency),
            not_shown),
      "another filtering than the record's");
  {
    // The selection's method against the record: one from before the method was recorded was made with the
    // method of then, and the words name the line that plays the calibration as it is.
    const std::string coverage = "stitching.control_point_selection=quality-coverage";
    row(choice({as_then, coverage}),
        again("the control points' selection quality-coverage", "the control points' selection legacy", not_shown) +
            "; a line that names stitching.control_point_selection=legacy plays the saved calibration as it is",
        "another method than the record's");
    row(forced_choice({as_then, coverage}), "nothing", "which a forced line makes the calibration again with");
  }
  // A forced line against the record: made again with the launch's choices. A line of another reference:
  // refused by name.
  row(forced_choice({not_then}), "nothing", "a forced line with another filtering than the record's");
  row(renamed_choice({as_then, loftr}),
      renamed_with("the matcher loftr", "was made with", "the matcher akaze-hamming"),
      "a line of another reference with another matcher than the record's");
  row(renamed_choice({as_then}), "nothing", "a line of another reference with the record's own choices");
  row(forced_choice({as_then, loftr}), "nothing", "and a forced line with another matcher");
  row(forced_choice({as_then}), "nothing", "a forced line with the record's own choices");
  row(forced_renamed_choice({as_then, loftr}),
      renamed_with("the matcher loftr", "was made with", "the matcher akaze-hamming"),
      "a forced line of another reference with another matcher than the record's");
  row(forced_renamed_choice({as_then}), "nothing", "and with the record's own choices");
  {
    // The record's method on the stitching benchmark's line: not compared.
    const std::string coverage = "stitching.control_point_selection=quality-coverage";
    row(benchmark_choice({as_then, coverage}, false),
        "nothing",
        "the stitching benchmark's line and the record's method");
  }
  row(forced_owned({as_then, loftr}),
      "nothing",
      "a forced line that names the saved owner, which has no claim: there is none to reserve against");
  {
    // The game's saved output: complete, and the calibration not pending.
    YAML::Node output = YAML::Clone(saved);
    output["rink"]["stitched_output_generation"] = "an-output";
    write(output);
    row(choice({not_then}),
        again(filters(!then.epipolar_ransac, then.homography_consistency),
              filters(then.epipolar_ransac, then.homography_consistency),
              no_mask),
        "and with a saved output: the mask could not be published");
    output["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    write(output);
    row(choice({not_then}),
        again(filters(!then.epipolar_ransac, then.homography_consistency),
              filters(then.epipolar_ransac, then.homography_consistency),
              not_shown),
        "a pending calibration could publish it, and no launch has shown that");
  }
  // A CHOICE AN EARLIER LAUNCH GENERATED INTO THE GAME'S SETTINGS. A calibration writes the choices of its
  // launch into the game where the game's own layer says otherwise, marked as generated, and the
  // configurator takes them back before it merges the layers: what it resolves for a line that names none
  // is the layers' own, not the calibration's. The game here holds a generated matcher and a generated
  // filtering, the record's own, as the launch that calibrated it left them.
  {
    YAML::Node generated = YAML::Clone(saved);
    generated["stitching"]["control_point_matcher"] = "akaze-hamming";
    generated["stitching"]["mapping_backend"] = "nona";
    generated["stitching"]["projection"] = "general-panini";
    generated["stitching"]["run_autooptimizer"] = true;
    generated["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[100, 0, 0]");
    generated["stitching"]["projection_framing"] =
        YAML::Load("{auto_fov: true, horizontal_fov: 195, auto_canvas: true, auto_crop: false, crop: [0, 1, 0, 1]}");
    generated["hstream_ui"]["generated_stitching_backend_choices"] = YAML::Load(
        "{control_point_matcher: akaze-hamming, mapping_backend: nona, projection: general-panini, "
        "run_autooptimizer: true, projection_parameters: [100, 0, 0], projection_framing: {auto_fov: true, "
        "horizontal_fov: 195, auto_canvas: true, auto_crop: false, crop: [0, 1, 0, 1]}}");
    generated["stitching"]["control_point_filtering"]["epipolar_ransac"] = then.epipolar_ransac;
    generated["stitching"]["control_point_filtering"]["homography_consistency"] = then.homography_consistency;
    generated["hstream_ui"]["generated_control_point_filtering"]["generated"] =
        YAML::Clone(generated["stitching"]["control_point_filtering"]);
    {
      // The fixture is what its comment says: the library takes both back out of the game's settings.
      YAML::Node copy = YAML::Clone(generated);
      const bool restored = hm::stitching::RestoreCalibrationBackendChoices(copy);
      Expect(
          restored && !copy["stitching"]["control_point_filtering"].IsDefined() &&
              !copy["stitching"]["control_point_matcher"].IsDefined() &&
              !copy["hstream_ui"]["generated_control_point_filtering"].IsDefined() &&
              !copy["hstream_ui"]["generated_stitching_backend_choices"].IsDefined(),
          "the game holds a generated matcher and a generated filtering, which the library takes back");
    }
    write(generated);
    const auto baseline = hm::baseline_config::load();
    const auto layers = baseline.ok() ? hm::stitching::read_control_point_filtering(baseline->values)
                                      : absl::StatusOr<hm::stitching::ControlPointFiltering>(baseline.status());
    Expect(layers.ok() && *layers != then, "the baseline's filtering is not the one the record's matcher had then");
    if (layers.ok()) {
      row(choice({}),
          again(
              filters(layers->epipolar_ransac, layers->homography_consistency),
              filters(then.epipolar_ransac, then.homography_consistency),
              no_mask),
          "a line that names no filter, after a calibration that named one: the layers give the baseline's");
      const auto launch = amd::ResolveProgramLaunch(Launch("game"));
      Expect(
          launch.ok() && launch->restored.has_value() &&
              hm::stitching::read_control_point_filtering(launch->configuration.values).value_or(*layers) == then &&
              hm::stitching::read_control_point_filtering(launch->Restored().values).value_or(then) == *layers,
          "the launcher's playing resolution keeps the generated filtering, and the configurator's takes it back");
    }
    row(choice({as_then}), "nothing", "the calibration's own filtering named again by the line");
    row(choice({as_then, loftr}),
        again("the matcher loftr", "the matcher akaze-hamming", no_mask),
        "another matcher by the line");
    // A generated matcher that is not the layers': a line that names none asks for the layers' matcher.
    YAML::Node other = YAML::Clone(generated);
    other["stitching"]["control_point_matcher"] = "loftr";
    other["hstream_ui"]["generated_stitching_backend_choices"]["control_point_matcher"] = "loftr";
    write(other);
    {
      YAML::Node copy = YAML::Clone(other);
      Expect(
          hm::stitching::RestoreCalibrationBackendChoices(copy) &&
              !copy["stitching"]["control_point_matcher"].IsDefined(),
          "a generated matcher that is another than the layers' is taken back too");
    }
    row(choice({as_then}), "nothing", "the layers' matcher is the record's: the generated one decides nothing");
    {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {as_then}));
      const auto of = [](const YAML::Node& document) {
        return hm::get_node_value(document, "stitching.control_point_matcher", std::string());
      };
      Expect(
          launch.ok() && of(launch->configuration.values) == "loftr" && of(launch->Restored().values) != "loftr",
          "the playing resolution keeps the generated matcher, and the configurator's has the layers'");
    }
    // THE READING HELD TO THE DOCUMENT THE CONFIGURATOR WRITES. The configurator writes the choices it
    // resolved into the game's document, where its library reads them when it compares with the record
    // (hm::stitching::PrepareCalibrationBackendChoices, here on copies). The matcher and the filtering that
    // document holds are the ones the start-up reads of the launch: on the game with a generated matcher
    // and filtering, on the one whose generated matcher is another, and on the game as the fixture saves it.
    const auto baseline_now = hm::baseline_config::load();
    const auto shown = [&](const hm::stitching::ControlPointMatcher matcher,
                           const hm::stitching::ControlPointFiltering& filtering) {
      return std::string(hm::stitching::ControlPointMatcherName(matcher)) + " " +
          filters(filtering.epipolar_ransac, filtering.homography_consistency);
    };
    const auto written = [&](const std::vector<std::string>& options) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok() || !baseline_now.ok())
        return "unresolved";
      YAML::Node effective = YAML::Clone(launch->Restored().values), game = YAML::Clone(launch->saved);
      const bool restored = hm::stitching::RestoreCalibrationBackendChoices(game);
      const auto prepared = hm::stitching::PrepareCalibrationBackendChoices(
          effective, launch->lower, game, launch->saved, launch->Restored().ranks, restored, false);
      if (!prepared.ok())
        return "not prepared: " + std::string(prepared.status().message());
      const auto matcher = hm::stitching::resolve_control_point_matcher(game, baseline_now->values);
      const auto filtering = hm::stitching::read_control_point_filtering(game);
      return matcher.ok() && filtering.ok() ? shown(*matcher, *filtering) : std::string("does not read");
    };
    const auto read = [&](const std::vector<std::string>& options) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok())
        return "unresolved";
      const YAML::Node& document = launch->Restored().values;
      const auto named = hm::get_node(document, "stitching.control_point_matcher");
      const auto matcher =
          hm::stitching::ParseControlPointMatcher(named && named->IsScalar() ? named->Scalar() : std::string());
      const auto filtering = hm::stitching::read_control_point_filtering(document);
      return matcher.ok() && filtering.ok() ? shown(*matcher, *filtering) : std::string("does not read");
    };
    for (const YAML::Node& game : {generated, other, saved}) {
      write(game);
      for (const auto& options : {std::vector<std::string>{}, {as_then}, {not_then}, {loftr}, {both_on, loftr}}) {
        const std::string by_library = written(options), by_start_up = read(options);
        Expect(
            by_library == by_start_up && by_library.find(' ') != std::string::npos,
            "the document the configurator writes holds the choices the start-up reads (" +
                (options.empty() ? std::string("no option") : options.front()) + "): " + by_library + " / " +
                by_start_up);
      }
    }
    // A game that holds no generated choice is resolved once.
    write(saved);
    const auto plain = amd::ResolveProgramLaunch(Launch("game"));
    Expect(plain.ok() && !plain->restored.has_value(), "a game without a generated choice is resolved once");
  }
  // A game without its record has nothing to compare, and neither has one whose record does not read.
  write(saved);
  fs::remove(record);
  row(choice({not_then, loftr}), "nothing", "a game without a canvas record");
  std::ofstream(record) << "version=6\n";
  row(choice({not_then, loftr}), "nothing", "a record that does not read");
  // A matcher or a filtering of the launch that does not read is the solve's to refuse.
  std::ofstream(record) << legacy;
  write(claimed("solve", "solve", true, true));
  row(choice({"stitching.control_point_matcher=none-such"}), "nothing", "a matcher that is none");
  write(saved);
}

// The number of frame pairs against what the saved game holds (CountIsNotTheSavedGames).
void TheCounts(const fs::path& settings, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  amd::SeenCalibration plays, another;
  another.solves = another.another_reference = true;
  const auto count = [&](const std::vector<std::string>& options, const amd::SeenCalibration& seen) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? Said(amd::CountIsNotTheSavedGames(*launch, Program(), seen))
                       : "unresolved: " + launch.status().ToString();
  };
  const std::string one = "stitching.calibration_frame_count=1";
  const std::string own_one = "pipeline.hmstitcher.calibration-frame-count=1";
  const auto baseline = hm::baseline_config::load();
  const size_t shipped = baseline.ok() ? baseline->values["stitching"]["calibration_frame_count"].as<size_t>() : 0;
  Expect(shipped > 1, "the baseline's count is more than one pair: " + std::to_string(shipped));
  const auto saves = [&](size_t saved_count, const std::string& from, size_t asked) {
    return "a calibration's frame count that a reference by the line would save as another: for a reference that "
           "is another time than the game's, the application's configurator saves a pending calibration of " +
        std::to_string(saved_count) + " frame pairs for game (" + from + ") and the launch asks for " +
        std::to_string(asked) + " (stitching.calibration_frame_count as its settings resolve it)";
  };

  // The game as the fixture saves it: no count of its own.
  row(count({}, plays), "nothing", "a line that names no count, on a game that saves none");
  row(count({one}, plays), "nothing", "a count by the line where nothing is saved for it");
  // A reference by the line that is another time: the configurator saves the game's count, here the
  // baseline's, whatever the launch asks for.
  row(count({}, another), "nothing", "a reference by the line and the baseline's count both ways");
  row(count({one}, another), saves(shipped, "the baseline", 1), "a reference by the line and a count by the line");
  row(count({own_one}, another), "nothing", "the stitcher's own key is not the count the two are compared by");
  row(count({"stitching.calibration_frame_count=" + std::to_string(shipped)}, another),
      "nothing",
      "the baseline's count named by the line");
  row(count({one}, plays), "nothing", "a line of the game's own reference is not asked: nothing is saved for it");
  {
    YAML::Node counted = YAML::Clone(saved);
    counted["stitching"]["calibration_frame_count"] = 2;
    write(counted);
    row(count({}, another), "nothing", "the game's own count, and a line that names none");
    row(count({one}, another),
        saves(2, "the game's own stitching.calibration_frame_count", 1),
        "the game's own count against the line's");
    counted["hstream_ui"]["stitching_calibration"]["frame_count"] = 2;
    write(counted);
    row(count({}, another), "nothing", "the saved calibration's count, the game's own beside it");
    // A saved calibration's count and another by the line: the application's reader refuses the two, and
    // the configurator reads the count for every launch that has a stitcher.
    counted["stitching"].remove("calibration_frame_count");
    counted["hstream_ui"]["stitching_calibration"]["frame_count"] = 2;
    write(counted);
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {one}));
    if (launch.ok()) {
      const auto reads =
          hm::stitching::saved_or_environment_stitching_calibration_frame_count(launch->configuration.values);
      Expect(!reads.ok(), "a saved calibration's count and another by the line do not read");
      row(Said(amd::CountIsNotTheSavedGames(*launch, Program(), plays)),
          "a calibration's frame count that does not read: " + std::string(reads.status().message()),
          "said for a line that only plays, as the configurator reads it for every launch");
    } else {
      Expect(false, "the game resolves: " + launch.status().ToString());
    }
    row(count({}, plays), "nothing", "the saved calibration's count and a line that names none");
    counted["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
    write(counted);
    row(count({one}, another), "nothing", "the saved calibration's count is the line's");
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
    write(saved);
    row(count({one}, another), saves(3, "HM_STITCH_CALIBRATION_FRAME_COUNT", 1), "the variable's count, saved");
    unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  }
  write(saved);
}

// What the saved calibration binds a launch to (SavedCalibrationBindsAnother): each refusal is the stitching
// library's own, and the rows hold the words to the library's functions.
void TheBindings(const fs::path& settings, const fs::path& game, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& document) { std::ofstream(settings) << document << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto binds = [&](const std::vector<std::string>& options,
                         const amd::CalibratingLine& line,
                         const amd::SeenCalibration& seen) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? Said(amd::SavedCalibrationBindsAnother(*launch, line, seen))
                       : "unresolved: " + launch.status().ToString();
  };
  const auto refuses = [](const std::string& words) {
    return "a launch the application's configurator refuses: " + words;
  };
  const auto owned = [](amd::CalibratingLine line, const std::string& owner) {
    line.owner = owner;
    return line;
  };
  const auto forced = [](amd::CalibratingLine line) {
    line.forced = true;
    return line;
  };
  const auto named = [](amd::CalibratingLine line, const std::string& reference) {
    line.reference = reference;
    return line;
  };
  const auto started = [](amd::CalibratingLine line, uint64_t start_ns) {
    line.start_ns = start_ns;
    return line;
  };
  amd::SeenCalibration plays, solves, another;
  solves.solves = true;
  another.solves = another.another_reference = true;
  // The game with its saved state's scalars set, and a claim of its owner where one is named.
  const auto stated = [&](const std::string& status, const std::string& from, const YAML::Node& claim) {
    YAML::Node document = YAML::Clone(saved);
    YAML::Node calibration = document["hstream_ui"]["stitching_calibration"];
    calibration["status"] = status;
    if (!from.empty())
      calibration["stale_from"] = from;
    if (claim.IsDefined() && !claim.IsNull())
      calibration["backend_generation"] = YAML::Clone(claim);
    return document;
  };
  const YAML::Node none;
  const uint64_t minute = 60000000000ull;

  // The game as the fixture saves it: complete, under an owner, with no claim.
  row(binds({}, Program(), plays), "nothing", "a line that plays a complete calibration");
  row(binds({}, Program(), solves), "nothing", "a state without a claim binds no capture");

  // The owner on a forced line: the forced clean runs under it, for a pending calibration alone.
  {
    const auto pending = hm::stitching::validate_pending_stitching_invalidation(saved, "solve");
    Expect(!pending.ok(), "the library refuses the owner of a complete calibration as a pending one");
    row(binds({}, owned(forced(Program()), "solve"), solves),
        refuses(std::string(pending.message())),
        "a forced line with the owner of a complete calibration");
    row(binds({}, forced(Program()), solves), "nothing", "a forced line that names no owner");
    row(binds({}, owned(Program(), "solve"), plays), "nothing", "the owner on a line that is not forced");
    write(stated("pending", "input", none));
    row(binds({}, owned(forced(Program()), "solve"), solves), "nothing", "and of a calibration that is pending");
    write(saved);
  }

  // A claim's capture: its reference and where it began.
  {
    YAML::Node claim;
    claim["invalidation_id"] = "solve";
    claim["stitch_frame_time"] = "00:00:00";
    claim["playback_start_ns"] = minute;
    const auto bound = [&](const YAML::Node& document, uint64_t start_ns) {
      YAML::Node copy = YAML::Clone(document);
      return hm::stitching::bind_stitching_capture_reference(copy, "solve", 0, start_ns);
    };
    const YAML::Node pending = stated("pending", "input", claim);
    Expect(bound(pending, minute).ok(), "the library binds a pending capture at its own start");
    const auto elsewhere = bound(pending, minute + 1000000000);
    Expect(!elsewhere.ok(), "and refuses another start");
    write(pending);
    row(binds({}, started(Program(), minute), solves), "nothing", "a pending calibration resumed at its start");
    row(binds({}, started(Program(), minute + 1000000000), solves),
        refuses(std::string(elsewhere.message())),
        "and at another start");
    row(binds({"playback.start_seconds=61"}, Program(), solves),
        refuses(std::string(elsewhere.message())),
        "another start by the settings, where the line names none");
    row(binds({}, started(forced(Program()), minute + 1000000000), solves),
        "nothing",
        "a forced line stages a new owner, which is bound to nothing yet");
    // A forced line that names the saved owner stages none: the capture is the claim's.
    row(binds({}, started(owned(forced(Program()), "solve"), minute + 1000000000), solves),
        refuses(std::string(elsewhere.message())),
        "a forced line that names the owner of a pending calibration, at another start than its claim's");
    row(binds({}, started(owned(forced(Program()), "solve"), minute), solves),
        "nothing",
        "and at the claim's own start");
    row(binds({}, started(Program(), minute + 1000000000), another),
        "nothing",
        "and so does a line whose reference is another time");
    write(stated("pending", "features", claim));
    row(binds({}, started(Program(), minute + 1000000000), solves),
        refuses(std::string(elsewhere.message())),
        "a calibration pending from its features is resumed under its claim too");
    // Pending from its mask: with its files marked as removed it waits for its mask alone and captures no
    // input; without the mark the configurator removes it whole and captures again, under the claim.
    {
      YAML::Node marked = stated("pending", "rink-mask", claim);
      marked["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
      write(marked);
      row(binds({}, started(Program(), minute + 1000000000), plays),
          "nothing",
          "a calibration pending from its mask, marked: no input is captured");
      row(binds({}, started(Program(), minute + 1000000000), solves),
          "nothing",
          "whatever the start-up sees: the library binds no capture to it");
      write(stated("pending", "rink-mask", claim));
      row(binds({}, started(Program(), minute + 1000000000), solves),
          refuses(std::string(elsewhere.message())),
          "pending from its mask with no mark: captured again under its claim, at another start");
      row(binds({}, started(Program(), minute), solves), "nothing", "and at its own");
    }
    // A complete calibration that has to capture again.
    write(stated("complete", "", claim));
    row(binds({}, started(Program(), minute + 1000000000), solves),
        refuses(std::string(elsewhere.message())),
        "a complete calibration whose input is captured again, at another start");
    row(binds({}, started(Program(), minute), solves), "nothing", "and at its own");
    row(binds({}, started(Program(), minute + 1000000000), plays), "nothing", "one that is played captures nothing");
    // A claim of another owner than the saved state's binds nothing: the configurator reserves first.
    YAML::Node others = YAML::Clone(claim);
    others["invalidation_id"] = "another";
    write(stated("pending", "input", others));
    row(binds({}, started(Program(), minute + 1000000000), solves), "nothing", "a claim of another owner");
    // The reference the claim is bound to, against the launch's settings.
    YAML::Node later = YAML::Clone(claim);
    later["stitch_frame_time"] = "00:00:05";
    later.remove("playback_start_ns");
    const YAML::Node timed = stated("pending", "input", later);
    const auto other_reference = bound(timed, minute);
    Expect(!other_reference.ok(), "the library refuses another reference than the claim's");
    write(timed);
    // A line that names no reference resumes it at the claim's: the configurator writes the bound reference
    // over the layers when it loads the game, so the capture's reference is the claim's own, whatever the
    // layers say (TheClaimsReference holds that to the configurator's load). The launch's own option stands
    // over the claim, and another time by it is the library's refusal.
    row(binds({}, started(Program(), minute), solves),
        "nothing",
        "a pending calibration bound to a reference no layer names: resumed at the claim's");
    row(binds({"stitching.stitch_frame_time=00:00:20"}, started(Program(), minute), solves),
        refuses(std::string(other_reference.message())),
        "another reference by the launch's own option, over the claim's");
    row(binds({"stitching.stitch_frame_time=00:00:05"}, started(Program(), minute), solves),
        "nothing",
        "the claim's own reference by the launch's option");
    // The game's own key at another time than its claim's: the library's checked reader refuses the game, the
    // configurator ends every launch of it where it loads the game, and the reader's words are said here,
    // of a line that plays too.
    {
      YAML::Node torn = YAML::Clone(timed);
      torn["stitching"]["stitch_frame_time"] = "00:00:10";
      const auto checked = hm::stitching::checked_stitch_frame_reference(torn);
      Expect(!checked.ok(), "the library's checked reader refuses a game whose own reference is not its claim's");
      write(torn);
      row(binds({}, started(Program(), minute), solves),
          refuses(std::string(checked.status().message())),
          "a game whose own reference is another time than its claim's");
      row(binds({}, Program(), plays),
          refuses(std::string(checked.status().message())),
          "and on a line the start-up sees play: the game's load is every launch's");
      write(timed);
    }
    // The bound reference restated on the line is the launch's, whatever the layers name.
    row(binds({}, started(named(Program(), "00:00:05"), minute), solves),
        "nothing",
        "the bound reference restated on the line");
    row(binds({"stitching.stitch_frame_time=00:00:20"}, started(named(Program(), "00:00:05"), minute), solves),
        "nothing",
        "and beside another the layers name: the line's comes first");
    // The owner on a line that names another reference than the one a calibration that is not complete is
    // bound to.
    row(binds({}, owned(named(Program(), "00:00:10"), "solve"), another),
        refuses("Stitch-frame time differs from the reserved calibration reference"),
        "the owner on a line of another reference, on a pending calibration bound to one");
    row(binds({}, named(Program(), "00:00:10"), another),
        "nothing",
        "without the owner the configurator publishes the reference under a new one");
    write(stated("complete", "", later));
    row(binds({}, owned(named(Program(), "00:00:10"), "solve"), another),
        "nothing",
        "on a complete calibration the same line supersedes it");
    // And on a pending calibration that is bound to no reference there is none to differ from.
    write(stated("pending", "input", none));
    row(binds({}, owned(named(Program(), "00:00:10"), "solve"), another),
        "nothing",
        "the owner on a line of another reference, on a pending calibration bound to none");
    write(saved);
  }

  // The game's own reference, on a launch that captures without an owner.
  {
    YAML::Node own = YAML::Clone(saved);
    own["hstream_ui"].remove("stitching_calibration");
    own["stitching"]["stitch_frame_time"] = "00:00:05";
    write(own);
    const std::string differs =
        refuses("The calibration reference differs from the saved game. Use --stitch-frame-time to replace it.");
    const std::string other = "stitching.stitch_frame_time=00:00:10";
    row(binds({}, Program(), solves), "nothing", "the game's own reference and a line that names none");
    row(binds({other}, Program(), solves), differs, "another reference by an option, on a launch that captures");
    row(binds({other}, forced(Program()), solves), differs, "and under a forced line, where the clean came first");
    row(binds({other}, Program(), plays), "nothing", "a launch that captures nothing reads no reference");
    row(binds({other}, named(Program(), "00:00:10"), another),
        "nothing",
        "the line's own reference is published under an owner");
    // The line's reference comes first, as the configurator sets its document to it: the game's own time by
    // the line, beside another by an option, is the game's own.
    row(binds({other}, named(Program(), "00:00:05"), solves),
        "nothing",
        "the game's own reference by the line, beside another by an option: the line's is the launch's");
    row(binds({}, named(Program(), "00:00:05.000"), solves), "nothing", "and spelled otherwise");
    row(binds({"stitching.stitch_frame_time=00:00:05.000"}, Program(), solves),
        "nothing",
        "the game's own time spelled otherwise");
    write(saved);
    row(binds({other}, Program(), solves), "nothing", "a game under an owner is not asked this");
    YAML::Node bare = YAML::Clone(saved);
    bare["hstream_ui"].remove("stitching_calibration");
    write(bare);
    row(binds({other}, Program(), solves), "nothing", "a game that saves no reference of its own takes the launch's");
    write(saved);
  }

  write(saved);
}

// Where a calibration's frames are in the recording (CalibrationFrameOutsideRecording). The game's cameras
// are made here: the left of two chapters and the right of one, each chapter five frames at 25 a second;
// with the left's saved offset of a frame and a quarter the cameras have 0.35 s and 0.2 s behind their
// offsets, so the synchronized recording is a fifth of a second.
void TheFrames(const fs::path& settings, const fs::path& game, const YAML::Node& saved) {
  for (const auto& [name, color] :
       {std::pair{"left.mp4", "red"}, std::pair{"left-2.mp4", "green"}, std::pair{"right.mp4", "blue"}})
    hm::media::test::Chapter(game / name, color, "0");
  YAML::Node cameras = YAML::Clone(saved);
  cameras["game"]["videos"]["left"].push_back("left-2.mp4");
  const auto write = [&](const YAML::Node& document) { std::ofstream(settings) << document << '\n'; };
  write(cameras);
  const auto outside =
      [&](const std::vector<std::string>& options, const amd::CalibratingLine& line, const amd::SeenCalibration& seen) {
        const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
        return launch.ok() ? Said(asking::CalibrationFrameOutsideRecording(*launch, line, seen))
                           : "unresolved: " + launch.status().ToString();
      };
  // The same of the game as it resolves, with a part of the launch edited afterwards.
  const auto outside_of = [&](const std::function<void(amd::ProgramLaunch&)>& edit,
                              const amd::CalibratingLine& line,
                              const amd::SeenCalibration& seen) {
    const auto launch = Edited(edit);
    return launch ? Said(asking::CalibrationFrameOutsideRecording(*launch, line, seen)) : std::string("unresolved");
  };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto named = [](amd::CalibratingLine line, const std::string& reference) {
    line.reference = reference;
    return line;
  };
  amd::SeenCalibration solves, masks, completes, plays;
  solves.solves = solves.masks = true;
  masks.masks = true;
  completes.in_its_own_graph = true;
  const std::string first_frame = "stitching.rink_mask_frame_time=auto";
  const std::string of_the_game = " that the saved cameras of game have behind their saved offsets)";
  const auto reference_outside = [&](const std::string& named_by) {
    return "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
           "synchronized recording (" +
        named_by + ", counted from the end of the 0.200 s" + of_the_game;
  };
  const auto mask_outside = [&](const std::string& time) {
    return "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
           "synchronized recording (stitching.rink_mask_frame_time " +
        time + ", in the 0.200 s" + of_the_game;
  };

  // The reference, counted from the recording's end.
  row(outside({first_frame}, named(Program(), "-00:00:00.100"), solves),
      "nothing",
      "a reference a tenth of a second before the end is in the recording");
  row(outside({first_frame}, named(Program(), "-00:00:01"), solves),
      reference_outside("--stitch-frame-time -00:00:01"),
      "a reference a second before the end of a fifth of a second");
  row(outside({first_frame}, named(Program(), "-00:00:01"), masks),
      reference_outside("--stitch-frame-time -00:00:01"),
      "and where the mask alone is made: the application places the reference for every calibration");
  row(outside({first_frame}, named(Program(), "-00:00:01"), completes),
      reference_outside("--stitch-frame-time -00:00:01"),
      "and for a completion in the launch's own graph");
  row(outside({first_frame}, named(Panorama(), "-00:00:01"), solves),
      reference_outside("--stitch-frame-time -00:00:01"),
      "and on the panorama's line");
  row(outside({first_frame}, named(Program(), "-00:00:01"), plays),
      "nothing",
      "a launch that calibrates nothing places no frame");
  // The reference, counted from the recording's beginning: where a pipeline that calibrates is put. The
  // chapters' frames give the cameras a fifth of a second behind their offsets.
  const auto place_outside = [&](const std::string& named_by) {
    return "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
           "synchronized recording (" +
        named_by + ", at or past the end of the 0.200 s" + of_the_game;
  };
  const auto started = [](amd::CalibratingLine line, uint64_t start_ns) {
    line.start_ns = start_ns;
    return line;
  };
  const std::string first_pair =
      ", where a calibration whose reference is the recording's beginning takes its first pair";
  row(outside({first_frame}, named(Program(), "00:00:00.100"), solves),
      "nothing",
      "a reference a tenth of a second from the beginning is in the recording");
  row(outside({first_frame}, named(Program(), "00:00:00.199"), solves),
      "nothing",
      "and one behind the last pair and before the length is the source's own to place");
  row(outside({first_frame}, named(Program(), "00:00:00.200"), solves),
      place_outside("--stitch-frame-time 00:00:00.200"),
      "a reference at the recording's length has no pair");
  row(outside({first_frame}, named(Program(), "00:00:01"), solves),
      place_outside("--stitch-frame-time 00:00:01"),
      "and one past it");
  row(outside({first_frame}, named(Panorama(), "00:00:01"), solves),
      place_outside("--stitch-frame-time 00:00:01"),
      "and on the panorama's line");
  row(outside({first_frame}, named(Program(), "00:00:01"), completes),
      place_outside("--stitch-frame-time 00:00:01"),
      "and for a calibration in the launch's own graph");
  row(outside({"stitching.rink_mask_frame_time=-0.1"}, named(Program(), "00:00:01"), masks),
      "nothing",
      "a pass that only makes a mask of a selected time is put at the mask's frame");
  row(outside({first_frame}, named(Program(), "00:00:01"), plays),
      "nothing",
      "a launch that calibrates nothing is put nowhere for it");
  // A reference at the recording's beginning: the first pair is where the launch plays from.
  row(outside({first_frame}, started(Program(), 100000000), solves),
      "nothing",
      "a start a tenth of a second in, with the reference at the beginning");
  row(outside({first_frame}, started(Program(), 200000000), solves),
      place_outside("the launch's start, --start-time at 0.200 s" + first_pair),
      "a start at the recording's length");
  row(outside({first_frame}, started(named(Program(), "00:00:00"), 5000000000), solves),
      place_outside("the launch's start, --start-time at 5.000 s" + first_pair),
      "and with the beginning named by the line");
  row(outside({first_frame}, started(named(Program(), "00:00:00.100"), 5000000000), solves),
      "nothing",
      "a reference in the recording is the place, whatever the start");
  row(outside({first_frame, "playback.start_seconds=1"}, Program(), solves),
      place_outside("the launch's start, playback.start_seconds at 1.000 s" + first_pair),
      "the settings' start, where the line names none");
  {
    amd::CalibratingLine forced = named(Program(), "00:00:01");
    forced.forced = true;
    row(outside({first_frame}, forced, solves), "nothing", "a forced calibration synchronizes again");
  }
  {
    // The settings' reference, where the line names none.
    YAML::Node referred = YAML::Clone(cameras);
    referred["stitching"]["stitch_frame_time"] = "-00:00:01";
    write(referred);
    row(outside({first_frame}, Program(), solves),
        reference_outside("stitching.stitch_frame_time -00:00:01"),
        "the settings' reference from the end");
    row(outside({first_frame}, named(Program(), "-00:00:00.100"), solves),
        "nothing",
        "the line's reference stands before the settings'");
    write(cameras);
  }
  {
    // The reference of a saved claim. The configurator writes the reference a saved calibration's claim is
    // bound to over the layers when it loads the game, and the application places its frames for that one:
    // a claim and a lower layer that say two things, both ways, and the launch's own option over a claim.
    const fs::path account = fs::path(std::getenv("HOME")) / ".hstream" / "hstream.yaml";
    fs::create_directories(account.parent_path());
    const auto claimed = [&](const char* time) {
      YAML::Node bound = YAML::Clone(cameras);
      bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "solve";
      bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = time;
      write(bound);
    };
    const auto layered = [&](const char* time) {
      std::ofstream(account) << "stitching: {stitch_frame_time: '" << time << "'}\n";
    };
    claimed("00:00:01");
    row(outside({first_frame}, Program(), solves),
        place_outside("stitching.stitch_frame_time 00:00:01"),
        "a claim bound to a reference past the recording, where no layer names one");
    row(outside({first_frame}, named(Program(), "00:00:00.100"), solves),
        "nothing",
        "the line's reference stands before the claim's");
    row(outside({first_frame, "stitching.stitch_frame_time=00:00:00.100"}, Program(), solves),
        "nothing",
        "and so does the launch's own option, which the application applies behind the game's load");
    claimed("00:00:00.100");
    layered("00:00:01");
    row(outside({first_frame}, Program(), solves),
        "nothing",
        "a claim bound to a reference in the recording, under an account that names one past it");
    claimed("-00:00:01");
    row(outside({first_frame}, Program(), solves),
        reference_outside("stitching.stitch_frame_time -00:00:01"),
        "a claim bound to a reference from the end that is outside, under that account");
    write(cameras);
    row(outside({first_frame}, Program(), solves),
        place_outside("stitching.stitch_frame_time 00:00:01"),
        "no claim: the account's reference past the recording is the one");
    claimed("00:00:01");
    layered("00:00:00.100");
    row(outside({first_frame}, Program(), solves),
        place_outside("stitching.stitch_frame_time 00:00:01"),
        "a claim bound to a reference past the recording, under an account that names one in it");
    std::error_code gone;
    fs::remove(account, gone);
    write(cameras);
  }

  {
    // A mask's time an earlier launch generated into the game's settings is taken back first: the frame that
    // is placed is the layers' time's, a second before the end, and not the generated first frame.
    YAML::Node generated = YAML::Clone(cameras);
    generated["stitching"]["rink_mask_frame_time"] = "auto";
    generated["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "auto";
    write(generated);
    row(outside({}, Program(), masks),
        mask_outside("-00:00:01"),
        "a generated first-frame time is taken back: the layers' time is placed");
    write(cameras);
  }

  // The frame of a mask of a selected time.
  row(outside({"stitching.rink_mask_frame_time=-0.1"}, Program(), masks), "nothing", "a mask a tenth before the end");
  row(outside({"stitching.rink_mask_frame_time=0.1"}, Program(), masks), "nothing", "a mask a tenth after the start");
  row(outside({"stitching.rink_mask_frame_time=-1"}, Program(), masks),
      mask_outside("-00:00:01"),
      "a mask a second before the end");
  row(outside({"stitching.rink_mask_frame_time=1"}, Program(), solves),
      mask_outside("00:00:01"),
      "a mask a second after the start");
  row(outside({"stitching.rink_mask_frame_time=0.2"}, Program(), masks),
      mask_outside("00:00:00.200"),
      "a mask at the recording's very end has no frame");
  row(outside({}, Program(), masks), mask_outside("-00:00:01"), "the baseline's mask, a second before the end");
  {
    amd::SeenCalibration alignment;
    alignment.solves = true;
    row(outside({"stitching.rink_mask_frame_time=-1"}, Panorama(), alignment),
        "nothing",
        "a launch that makes no mask places none");
  }
  row(outside({"stitching.rink_mask_frame_time=-1"}, named(Program(), "-00:00:01"), solves),
      reference_outside("--stitch-frame-time -00:00:01"),
      "the reference is asked before the mask");

  // What is not asked, because the cameras are found or synchronized again: a forced calibration, other
  // source starts than the ones the offsets were made for, and a game without its saved cameras.
  {
    amd::CalibratingLine forced = named(Program(), "-00:00:01");
    forced.forced = true;
    row(outside({}, forced, solves), "nothing", "a forced calibration synchronizes again");
    YAML::Node started = YAML::Clone(cameras);
    started["stitching"]["input_start_times"]["left.mp4"] = 0.04;
    write(started);
    row(outside({}, Program(), masks), "nothing", "other source starts than the offsets were made for");
    started["game"]["stitching"]["input_start_times"]["left.mp4"] = 0.04;
    write(started);
    row(outside({}, Program(), masks), mask_outside("-00:00:01"), "the source starts the offsets were made for");
    YAML::Node unsynchronized = YAML::Clone(cameras);
    unsynchronized["game"]["stitching"].remove("frame_offsets");
    write(unsynchronized);
    row(outside({}, Program(), masks), "nothing", "a game without saved offsets");
    write(cameras);
    // Saved cameras that do not read as cameras: offsets that are a number, and an offset below nought,
    // which the configurator refuses.
    row(outside_of(
            [](amd::ProgramLaunch& launch) { launch.saved["game"]["stitching"]["frame_offsets"] = 5; },
            Program(),
            masks),
        "nothing",
        "saved offsets that are a number");
    row(outside_of(
            [](amd::ProgramLaunch& launch) { launch.saved["game"]["stitching"]["frame_offsets"]["left"] = -3; },
            Program(),
            masks),
        "nothing",
        "a saved offset below nought");
    // An offset past the clock is the configurator's to refuse where it cuts it (media/CutFrameOffset.h):
    // nothing is said of the frames behind it, where the game's mask is outside the recording as it stands.
    row(outside({}, Program(), masks), mask_outside("-00:00:01"), "the game's mask with its offsets as they are");
    row(outside_of(
            [](amd::ProgramLaunch& launch) { launch.saved["game"]["stitching"]["frame_offsets"]["left"] = 1e13; },
            Program(),
            masks),
        "nothing",
        "a saved offset past the clock");
    // Settings that do not read are another question's to refuse: the source starts, the settings'
    // reference, and the mask's time.
    row(outside_of(
            [](amd::ProgramLaunch& launch) { launch.configuration.values["stitching"]["input_start_times"] = 5; },
            Program(),
            masks),
        "nothing",
        "source starts of the launch that are a number");
    row(outside_of(
            [](amd::ProgramLaunch& launch) {
              launch.configuration.values["game"]["stitching"]["input_start_times"] = 5;
            },
            Program(),
            masks),
        "nothing",
        "source starts of the offsets that are a number");
    row(outside_of(
            [](amd::ProgramLaunch& launch) { launch.configuration.values["stitching"]["stitch_frame_time"] = "soon"; },
            Program(),
            masks),
        "nothing",
        "a reference of the settings that is no time");
    row(outside_of(
            [](amd::ProgramLaunch& launch) {
              launch.configuration.values["stitching"]["rink_mask_frame_time"] = YAML::Load("[1]");
            },
            Program(),
            masks),
        "nothing",
        "a mask's time that is a list");
  }
  // A chapter that does not read says nothing: the application says it. A camera's later chapter, at its
  // length for the mask and at its window for the reference; and a camera's first chapter, at its header.
  {
    std::ofstream(game / "left-2.mp4", std::ios::trunc) << "no recording";
    row(outside({}, Program(), masks), "nothing", "a chapter that is no recording");
    row(outside({first_frame}, named(Program(), "-00:00:01"), solves), "nothing", "and for the reference");
    fs::remove(game / "left-2.mp4");
    row(outside({}, Program(), masks), "nothing", "a chapter that is not there");
    row(outside({first_frame}, named(Program(), "-00:00:01"), solves), "nothing", "and for the reference");
    hm::media::test::Chapter(game / "left-2.mp4", "green", "0");
    std::ofstream(game / "right.mp4", std::ios::trunc) << "no recording";
    row(outside({}, Program(), masks), "nothing", "a camera's first chapter that is no recording");
    row(outside({first_frame}, named(Program(), "-00:00:01"), solves), "nothing", "and for the reference");
    fs::remove(game / "right.mp4");
    hm::media::test::Chapter(game / "right.mp4", "blue", "0");
    fs::remove(game / "left-2.mp4");
  }
  // The offsets count: with the right camera's offset of four frames it has a frame of 0.04 s behind it.
  {
    hm::media::test::Chapter(game / "left-2.mp4", "green", "0");
    YAML::Node late = YAML::Clone(cameras);
    late["game"]["stitching"]["frame_offsets"]["right"] = 4;
    write(late);
    row(outside({"stitching.rink_mask_frame_time=0.1"}, Program(), masks),
        "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
        "synchronized recording (stitching.rink_mask_frame_time 00:00:00.100, in the 0.040 s" +
            of_the_game,
        "a mask a tenth after the start of a camera that has 0.04 s behind its offset");
    row(outside({"stitching.rink_mask_frame_time=0.02"}, Program(), masks), "nothing", "and one inside those");
    // Half a frame behind the offset is no frame: a reference from the end is outside it, wherever it falls.
    late["game"]["stitching"]["frame_offsets"]["right"] = 4.5;
    write(late);
    row(outside({first_frame}, named(Program(), "-00:00:00.010"), solves),
        "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
        "synchronized recording (--stitch-frame-time -00:00:00.010, counted from the end of the 0.020 s" +
            of_the_game,
        "a reference inside a recording that is shorter than a frame");
    // An offset past the camera's end leaves nothing: no mask's time is in it, the beginning neither, and
    // the stitching library says so of a recording that is empty.
    late["game"]["stitching"]["frame_offsets"]["right"] = 10;
    write(late);
    for (const auto& [time, said] : {std::pair<std::string, std::string>{"0.1", "00:00:00.100"}, {"0", "00:00:00"}})
      row(outside({"stitching.rink_mask_frame_time=" + time}, Program(), masks),
          "a calibration whose rink mask's frame is outside the recording: Rink mask frame time requires a known, "
          "nonempty synchronized recording (stitching.rink_mask_frame_time " +
              said + ", in the 0.000 s" + of_the_game,
          "a mask at " + time + " s of a camera whose offset is past its end");
    // A chapter of one frame is a twenty-fifth of a second.
    late["game"]["stitching"]["frame_offsets"]["right"] = 0;
    write(late);
    fs::remove(game / "right.mp4");
    hm::media::test::Ffmpeg(
        {"-f",
         "lavfi",
         "-i",
         "color=c=blue:s=384x192:r=25:d=0.04",
         "-c:v",
         "libx264",
         "-pix_fmt",
         "yuv420p",
         (game / "right.mp4").string()});
    row(outside({"stitching.rink_mask_frame_time=0.1"}, Program(), masks),
        "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
        "synchronized recording (stitching.rink_mask_frame_time 00:00:00.100, in the 0.040 s" +
            of_the_game,
        "a mask a tenth after the start of a camera of one frame");
    row(outside({"stitching.rink_mask_frame_time=0.02"}, Program(), masks), "nothing", "and one inside that frame");
  }
  for (const char* name : {"left.mp4", "left-2.mp4", "right.mp4"})
    fs::remove(game / name);
  write(saved);
}

// The chapters are read as far as a place needs them (RecordingLength.h, unit 30j): the rows above are of a
// recording of a fifth of a second, where no place is passed by a second and every chapter is read, as
// before. Here the left camera has three chapters of three seconds and the right two; with the left's saved
// offset the cameras have 8.95 s and 6 s behind their offsets, so the synchronized recording is six
// seconds. What is counted is how often the application's reader was asked for a chapter around each
// question (hm::application::RecordedChapterReads): a chapter it has read is remembered for the process.
void TheFramesAsFarAsNeeded(const fs::path& settings, const fs::path& game, const YAML::Node& saved) {
  const auto chapter = [&](const char* name, const char* color) {
    hm::media::test::Ffmpeg(
        {"-f",
         "lavfi",
         "-i",
         std::string("color=c=") + color + ":s=384x192:r=25:d=3",
         "-f",
         "lavfi",
         "-i",
         "anullsrc=r=48000:cl=stereo:d=3",
         "-map",
         "0:v",
         "-map",
         "1:a",
         "-c:v",
         "libx264",
         "-bf",
         "2",
         "-pix_fmt",
         "yuv420p",
         "-c:a",
         "aac",
         (game / name).string()});
  };
  chapter("long-left-1.mp4", "red");
  chapter("long-left-2.mp4", "green");
  chapter("long-left-3.mp4", "white");
  chapter("long-right-1.mp4", "blue");
  chapter("long-right-2.mp4", "yellow");
  const auto write = [&](const YAML::Node& document) { std::ofstream(settings) << document << '\n'; };
  const auto cameras_of = [&](const std::vector<std::string>& left, const std::vector<std::string>& right) {
    YAML::Node cameras = YAML::Clone(saved);
    cameras["game"]["videos"]["left"] = left;
    cameras["game"]["videos"]["right"] = right;
    return cameras;
  };
  write(
      cameras_of({"long-left-1.mp4", "long-left-2.mp4", "long-left-3.mp4"}, {"long-right-1.mp4", "long-right-2.mp4"}));
  amd::SeenCalibration solves, masks;
  solves.solves = solves.masks = true;
  masks.masks = true;
  const std::string first_frame = "stitching.rink_mask_frame_time=auto";
  // One question: what it says, and how many chapters the application's reader was asked for meanwhile.
  const auto row = [&](const std::vector<std::string>& options,
                       const std::optional<std::string>& reference,
                       const amd::SeenCalibration& seen,
                       const std::string& expected,
                       size_t reads,
                       const std::string& what,
                       const std::optional<uint64_t>& start_ns = std::nullopt) {
    amd::CalibratingLine line = Program();
    line.reference = reference;
    line.start_ns = start_ns;
    const size_t before = hm::application::RecordedChapterReads();
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    const std::string got = launch.ok() ? Said(asking::CalibrationFrameOutsideRecording(*launch, line, seen))
                                        : "unresolved: " + launch.status().ToString();
    const size_t read = hm::application::RecordedChapterReads() - before;
    Expect(got == expected, what + ": " + got);
    Expect(read == reads, what + ": " + std::to_string(read) + " chapters were read, not " + std::to_string(reads));
  };
  // A reference a tenth of a second in: the first chapter of each camera passes it by a second.
  row({first_frame}, "00:00:00.100", solves, "nothing", 2, "a reference a tenth of a second in");
  row({first_frame}, "00:00:00.100", solves, "nothing", 0, "asked again, from what is remembered");
  // The baseline's mask, a second before the end: a recording of two seconds and more holds it.
  row({}, std::nullopt, masks, "nothing", 0, "the baseline's mask, a second before the end, by the same two chapters");
  row({"stitching.rink_mask_frame_time=1.5"}, std::nullopt, masks, "nothing", 0, "a mask a second and a half in");
  // A place behind the first chapters: each camera's second chapter, and not the left's third.
  row({first_frame}, "00:00:04", solves, "nothing", 2, "a reference four seconds in reads the second chapters");
  row({"stitching.rink_mask_frame_time=-4.5"},
      std::nullopt,
      masks,
      "nothing",
      0,
      "a mask four and a half seconds before the end");
  // Within a second of the end, and past it: the last chapter is read, and the whole length answers, in the
  // words it had.
  row({first_frame},
      "00:00:05.500",
      solves,
      "nothing",
      1,
      "a reference half a second before the end reads the last chapter");
  row({first_frame},
      "00:00:07",
      solves,
      "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
      "synchronized recording (--stitch-frame-time 00:00:07, at or past the end of the 6.000 s that the saved "
      "cameras of game have behind their saved offsets)",
      0,
      "a reference past the end, in the whole length's words");
  row({"stitching.rink_mask_frame_time=-6.5"},
      std::nullopt,
      masks,
      "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
      "synchronized recording (stitching.rink_mask_frame_time -00:00:06.500, in the 6.000 s that the saved cameras of "
      "game have behind their saved offsets)",
      0,
      "a mask before the beginning");
  row({"stitching.rink_mask_frame_time=-6"},
      std::nullopt,
      masks,
      "nothing",
      0,
      "a mask at the very beginning, counted from the end");
  // Three more refusals that the first chapters could have decided wrongly, each in the words it had: a
  // mask's time counted from the beginning that is past the end; a start past the end with the reference at
  // the recording's beginning, where the place is the launch's start; and a mask before the beginning behind
  // a reference the first chapters decide, so that both of one launch's questions are asked.
  row({"stitching.rink_mask_frame_time=7"},
      std::nullopt,
      masks,
      "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
      "synchronized recording (stitching.rink_mask_frame_time 00:00:07, in the 6.000 s that the saved cameras of "
      "game have behind their saved offsets)",
      0,
      "a mask past the end, counted from the beginning");
  row({first_frame},
      "00:00:00",
      solves,
      "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
      "synchronized recording (the launch's start, --start-time at 7.000 s, where a calibration whose reference is "
      "the recording's beginning takes its first pair, at or past the end of the 6.000 s that the saved cameras of "
      "game have behind their saved offsets)",
      0,
      "a start past the end, with the reference at the recording's beginning",
      7'000'000'000);
  row({"stitching.rink_mask_frame_time=-6.5"},
      "00:00:00.100",
      solves,
      "a calibration whose rink mask's frame is outside the recording: Rink mask frame time is outside the "
      "synchronized recording (stitching.rink_mask_frame_time -00:00:06.500, in the 6.000 s that the saved cameras of "
      "game have behind their saved offsets)",
      0,
      "a mask before the beginning, behind a reference the first chapters decide");
  // A launch that frames a saved view again (unit 30g) reaches the question too, and is asked what its line
  // makes: the place of a graph that calibrates where it is played, and the frame of a mask of a selected
  // time. On the same chapters under other names, which the process has not read: a view framed again that
  // makes neither is asked nothing; one whose line makes the baseline's mask reads the first chapter of each
  // camera; one in its own graph, with its reference four seconds in, the two second chapters.
  const std::vector<std::string> again = {"left-1", "left-2", "left-3", "right-1", "right-2"};
  for (const std::string& name : again)
    fs::copy_file(game / ("long-" + name + ".mp4"), game / ("again-" + name + ".mp4"));
  write(cameras_of(
      {"again-left-1.mp4", "again-left-2.mp4", "again-left-3.mp4"}, {"again-right-1.mp4", "again-right-2.mp4"}));
  amd::SeenCalibration framed, framed_with_mask, framed_where_played;
  framed.reframes = true;
  framed_with_mask.reframes = framed_with_mask.masks = true;
  framed_where_played.reframes = framed_where_played.in_its_own_graph = true;
  row({first_frame}, "00:00:04", framed, "nothing", 0, "a view framed again that makes neither is asked nothing");
  row({}, std::nullopt, framed_with_mask, "nothing", 2, "a view framed again, with the baseline's mask");
  row({first_frame},
      "00:00:04",
      framed_where_played,
      "nothing",
      2,
      "a view framed again in its own graph, a reference four seconds in");
  for (const std::string& name : again)
    fs::remove(game / ("again-" + name + ".mp4"));
  // A later chapter that does not read is not met where the first chapters decide; where it has to be read
  // the question says nothing, as before, and the reader is asked for it each time.
  std::ofstream(game / "long-broken.mp4", std::ios::trunc) << "no recording";
  write(cameras_of({"long-left-1.mp4", "long-broken.mp4"}, {"long-right-1.mp4"}));
  row({first_frame},
      "00:00:00.100",
      solves,
      "nothing",
      0,
      "a later chapter that is no recording is not read for a place the first decide");
  row({}, std::nullopt, masks, "nothing", 0, "nor for the baseline's mask");
  row({first_frame}, "00:00:02.500", solves, "nothing", 1, "where it has to be read, nothing is said");
  row({first_frame},
      "00:00:09",
      solves,
      "nothing",
      1,
      "nor of a place past everything, which only the whole length could refuse");
  for (const char* name :
       {"long-left-1.mp4",
        "long-left-2.mp4",
        "long-left-3.mp4",
        "long-right-1.mp4",
        "long-right-2.mp4",
        "long-broken.mp4"})
    fs::remove(game / name);
  write(saved);
}

// What a game saves for a solve (SavedSolveInputsRefused): a frame plan with its retained frames, the
// fingerprint of those, and manual control points with theirs, each made here with the stitching library's
// own writers on the fixture's game, so that the question's readers read what a desktop leaves.
void TheSavedSolveInputs(const fs::path& settings, const fs::path& game, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& document) { std::ofstream(settings) << document << '\n'; };
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  amd::SeenCalibration plays, solves, masks;
  solves.solves = true;
  solves.why = "--force-reconfigure";
  masks.masks = true;
  const std::string no_board = "pipeline.hmplaycropper.show-scoreboard=0";
  const auto asked = [&](const std::vector<std::string>& options, const amd::SeenCalibration& seen) {
    std::vector<std::string> all = options;
    all.push_back(no_board);
    const auto launch = amd::ResolveProgramLaunch(Launch("game", all));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(asking::OfALaunch(*launch, "SavedSolveInputsRefused", [&] {
      return amd::SavedSolveInputsRefused(*launch, seen);
    }));
  };
  const auto refused = [](const char* from, const std::string& words) {
    return std::string("a solve from ") + from + " that the stitcher refuses where it starts: game: " + words;
  };
  static constexpr char kPlan[] = "a saved frame plan", kManual[] = "manual control points";
  static constexpr char kRetained[] = "retained frame inputs";
  // The cameras' recordings, which a plan binds by their size and time.
  for (const char* name : {"left.mp4", "right.mp4"})
    std::ofstream(game / name) << "a recording's bytes: " << name;
  // A game that saves a count of two pairs, with the fixture's calibration.
  YAML::Node counted = YAML::Clone(saved);
  counted["hstream_ui"]["stitching_calibration"]["frame_count"] = 2;
  write(counted);
  row(asked({}, solves), "nothing", "a game that saves nothing for a solve");

  // A PLAN of two pairs, bound to the game's recordings and to the context the library reads of its settings.
  hm::stitching::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 2;
  const uint64_t anchor = 10 * hm::stitching::kPlayerFrameSecond;
  const auto context = hm::stitching::player_frame_source_context(counted, anchor);
  Expect(context.ok(), "the game's source context reads: " + Said(context.status()));
  if (!context.ok())
    return;
  plan.context = {
      {"source_context", *context},
      {"decode_anchor_ns", std::to_string(anchor)},
      {"baseline_generation", "baseline"},
      {"output_generation", "output"},
      {"detector_identity", "detector"},
      {"rink_mask_sha256", "mask-content"},
      {"rink_mask_revision", "output:authority"},
      {"fieldmask_settings", "center=-0.1;bottom=0.1"},
      {"output_rotation_degrees", "0.000000"}};
  for (const char* name : {"left.mp4", "right.mp4"}) {
    const auto bound = hm::stitching::BindPlayerFrameSource(game / name);
    Expect(bound.ok(), std::string("a recording is bound: ") + name + ": " + Said(bound.status()));
    if (!bound.ok())
      return;
    plan.sources.push_back(*bound);
  }
  for (uint64_t index = 0; index < 2; ++index) {
    hm::stitching::PlayerFrameObservation observation;
    observation.pair.timeline_pts_ns = anchor + index * 2 * hm::stitching::kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      observation.pair.cameras[camera] = {
          plan.sources[camera].path,
          observation.pair.timeline_pts_ns + camera * 123,
          static_cast<uint32_t>(camera),
          300 + index * 60};
    if (index > 0) {
      observation.eligible_people = 1;
      observation.size_band_counts[0] = 1;
      observation.coverage = {7};
      observation.quality = 0.9;
    }
    plan.selected.push_back(observation);
  }
  const auto fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(plan);
  Expect(fingerprint.ok(), "the plan has its fingerprint: " + Said(fingerprint.status()));
  if (!fingerprint.ok())
    return;
  plan.fingerprint = *fingerprint;
  Expect(hm::stitching::ValidatePlayerFrameSelectionPlan(plan).ok(), "the plan is one the library takes");
  // Its retained frames: two pairs of stills, published by the store.
  const fs::path stills = game / "stills";
  fs::create_directories(stills);
  std::vector<std::array<fs::path, 2>> images(2);
  for (size_t index = 0; index < images.size(); ++index)
    for (size_t camera = 0; camera < 2; ++camera) {
      images[index][camera] = stills / (std::to_string(index) + "-" + std::to_string(camera) + ".png");
      const cv::Mat image(48, 1536, CV_8UC3, cv::Scalar(19 + camera, 70 + index, 151));
      Expect(
          cv::imwrite(images[index][camera].string(), image, {cv::IMWRITE_PNG_COMPRESSION, 0}), "a still is written");
    }
  const absl::Status published = hm::stitching::PublishPlayerFrameInputs(game, plan, images);
  Expect(published.ok(), "the plan's frames are retained: " + Said(published));
  if (!published.ok())
    return;
  const fs::path bundle = game / "_hockeymon" / "player-frame-inputs" / plan.fingerprint;
  // What the game's settings then hold, with the plan, and with the fingerprint of its retained frames
  // where `marked`.
  const auto with_plan = [&](bool marked, int count = 2) {
    YAML::Node document = YAML::Clone(saved);
    document["hstream_ui"]["stitching_calibration"]["frame_count"] = count;
    document["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
    if (marked)
      document["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
    return document;
  };
  write(with_plan(true));
  const std::string before = Listing(game);
  row(asked({}, solves), "nothing", "a plan with its retained frames and their fingerprint");
  Expect(Listing(game) == before, "and the question left the game as it was");
  for (const auto* seen : {&plays, &masks})
    row(asked({}, *seen), "nothing", "a launch that makes no alignment is not asked");
  write(with_plan(false));
  row(asked({}, solves), "nothing", "a plan with its retained frames and no fingerprint beside it");
  // The count the configurator gives the stitcher is the saved game's, not the plan's.
  write(with_plan(true, 3));
  row(asked({}, solves),
      refused(kPlan, "Selected-frame plan count differs from requested calibration-frame-count"),
      "a plan of two pairs and a saved count of three");
  // The fingerprint beside the plan.
  {
    YAML::Node other = with_plan(true);
    other["stitching"]["calibration_frame_inputs_fingerprint"] = std::string(64, 'a');
    write(other);
    row(asked({}, solves),
        refused(kPlan, "Selected-frame input cache reference differs from the frame plan"),
        "a fingerprint that is not the plan's");
    other["stitching"]["calibration_frame_inputs_fingerprint"] = YAML::Load("[a, b]");
    write(other);
    row(asked({}, solves),
        refused(kRetained, "Selected-frame input cache reference must be a fingerprint"),
        "a fingerprint that is a list");
    other["stitching"].remove("calibration_frame_selection");
    other["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
    write(other);
    row(asked({}, solves),
        refused(kRetained, "Selected-frame input cache reference has no matching frame plan"),
        "a fingerprint and no plan");
    other["stitching"]["calibration_frame_inputs_fingerprint"] = YAML::Node();
    write(other);
    row(asked({}, solves), "nothing", "a fingerprint that is null is none");
  }
  // The retained frames gone: refused in the stitcher's words where the game names them, and by name where
  // it does not, because the stitcher would then take the plan's pairs from the stream.
  {
    const fs::path aside = game / "_hockeymon" / "player-frame-inputs-aside";
    fs::rename(bundle, aside);
    write(with_plan(true));
    row(asked({}, solves),
        refused(kPlan, "The selected frame inputs were previously retained but are now missing"),
        "the frames a fingerprint names are gone");
    write(with_plan(false));
    row(asked({}, solves),
        "calibrating a game that saves a frame plan without its retained frames: game saves the frame pairs its "
        "calibration is solved from (stitching.calibration_frame_selection) and no bundle of them, and the launch "
        "makes the alignment (--force-reconfigure); the stitcher would take the plan's pairs from the stream, which "
        "no launch of the one application has shown",
        "a plan without its retained frames");
    fs::rename(aside, bundle);
  }
  // THE PLAN OF A SCAN THAT WRAPPED, without its retained frames (unit 30i). Such a plan records the scan's
  // clock: the stitcher plans its stills as inputs it reads from the recordings where the solve wants them,
  // and that planning is asked first, with the library's own function. `ffmpeg` here is a file of the
  // test's own, on a PATH of the test's own.
  {
    const fs::path tools = game.parent_path().parent_path() / "lazy-tools";
    const fs::path no_tools = game.parent_path().parent_path() / "lazy-no-tools";
    fs::create_directories(tools);
    fs::create_directories(no_tools);
    {
      std::ofstream(tools / "ffmpeg") << "#!/bin/sh\nexit 0\n";
    }
    fs::permissions(tools / "ffmpeg", fs::perms::owner_all);
    const char* const path = std::getenv("PATH");
    const std::string kept_path = path ? path : "";
    setenv("PATH", tools.c_str(), 1);
    const auto of_a_scan = [&](const char* clock) {
      hm::stitching::PlayerFrameSelectionPlan scanned = plan;
      scanned.context["scan_clock"] = clock;
      scanned.context["scan_reference_ns"] = std::to_string(anchor);
      scanned.context["scan_recording_duration_ns"] = "600000000000";
      scanned.context["scan_playback_start_ns"] = "0";
      scanned.fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(scanned).value();
      return scanned;
    };
    const hm::stitching::PlayerFrameSelectionPlan wrapped = of_a_scan("wrapped-elapsed-v1");
    Expect(
        hm::stitching::ValidatePlayerFrameSelectionPlan(wrapped).ok(),
        "the wrapped scan's plan is one the library takes");
    const auto scanned = [&](const hm::stitching::PlayerFrameSelectionPlan& of, int count = 2) {
      YAML::Node document = YAML::Clone(saved);
      document["hstream_ui"]["stitching_calibration"]["frame_count"] = count;
      document["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(of);
      return document;
    };
    write(scanned(wrapped));
    const std::string as_it_was = Listing(game);
    row(asked({}, solves), "nothing", "the plan of a scan that wrapped, without its retained frames");
    Expect(Listing(game) == as_it_was, "and the planning left the game as it was");
    for (const auto* seen : {&plays, &masks})
      row(asked({}, *seen), "nothing", "a launch that makes no alignment is not asked for its planning");
    write(scanned(of_a_scan("another-clock")));
    row(asked({}, solves),
        refused(kPlan, "Unsupported selected-frame scan clock"),
        "a plan whose clock the stitcher does not know");
    // ffmpeg, which reads the stills, is not on PATH.
    write(scanned(wrapped));
    setenv("PATH", no_tools.c_str(), 1);
    row(asked({}, solves),
        refused(kPlan, "End-relative calibration requires ffmpeg"),
        "the wrapped scan's plan where ffmpeg is not on PATH");
    setenv("PATH", tools.c_str(), 1);
    // The stills' PNG compression level, which the planning reads from the game's own settings.
    {
      YAML::Node level = scanned(wrapped);
      level["stitching"]["calibration_png_compression_level"] = 10;
      write(level);
      row(asked({}, solves),
          refused(kPlan, "stitching.calibration_png_compression_level must be between 0 and 9"),
          "a PNG compression level of ten");
    }
    // A count that is not the plan's: the stitcher's own test, which comes before its planning there too.
    write(scanned(wrapped, 3));
    row(asked({}, solves),
        refused(kPlan, "Selected-frame plan count differs from requested calibration-frame-count"),
        "the wrapped scan's plan of two pairs and a saved count of three");
    // The cameras' flips. The planning gives each still its camera's flip, by the prescription that fits the
    // camera's recording. A plan binds the flips and the chapters in its source context, so each plan here
    // is one of the game as it is flipped.
    {
      const auto planned_for = [&](YAML::Node document) {
        const auto of_it = hm::stitching::player_frame_source_context(document, anchor);
        Expect(of_it.ok(), "the flipped game's source context reads: " + Said(of_it.status()));
        hm::stitching::PlayerFrameSelectionPlan its = wrapped;
        if (of_it.ok())
          its.context["source_context"] = *of_it;
        its.fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(its).value();
        document["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(its);
        return document;
      };
      hm::stitching::StitchInputCameras cameras;
      for (const char* source : {"left.mp4", "right.mp4"}) {
        cameras[source].horizontal_fov = 120;
        cameras[source].vertical_fov = 70;
      }
      cameras["left.mp4"].flip.horizontal = true;
      YAML::Node flipped = scanned(wrapped);
      flipped["stitching"]["input_cameras"] = hm::stitching::WriteStitchInputCameras(cameras, false);
      write(planned_for(flipped));
      row(asked({}, solves), "nothing", "the wrapped scan's plan of a game that flips a camera");
      // Two prescriptions that fit one camera's recording, each with a flip: the planning's own refusal, which
      // the library's function says of the game's file, and which the launch is refused in before the claim
      // (by this question, or where the launch is resolved).
      hm::stitching::StitchInputCameras one_playlist;
      one_playlist["left.mp4"] = cameras["left.mp4"];
      one_playlist["left-2.mp4"] = cameras["left.mp4"];
      one_playlist["left-2.mp4"].flip.vertical = true;
      std::ofstream(game / "left-2.mp4") << "a second chapter's bytes";
      YAML::Node twice = scanned(wrapped);
      twice["game"]["videos"]["left"].push_back("left-2.mp4");
      twice["stitching"]["input_cameras"] = hm::stitching::WriteStitchInputCameras(one_playlist, false);
      const YAML::Node ambiguous = planned_for(twice);
      static constexpr char kTwoFit[] = "Multiple camera prescriptions match one recording";
      const auto planned = hm::stitching::EndRelativeCalibrationInputs(game, ambiguous, 2, [] { return false; });
      Expect(
          !planned.ok() && planned.status().message() == kTwoFit,
          "the library's planning of two flipped prescriptions that fit one camera's recording: " +
              Said(planned.status()));
      write(ambiguous);
      const std::string said = asked({}, solves);
      Expect(
          said == refused(kPlan, kTwoFit) ||
              (said.rfind("unresolved: ", 0) == 0 && said.find(kTwoFit) != std::string::npos),
          "two flipped prescriptions that fit one camera's recording, on a launch that solves: " + said);
      fs::remove(game / "left-2.mp4");
    }
    setenv("PATH", kept_path.c_str(), 1);
  }
  // A VIEW FRAMED AGAIN asks the plan's retained frames too (ViewEditInputsNotRetained): by the plan the
  // maps' record names, in the library's words for each test of its staging.
  {
    const fs::path record = game / "_hockeymon" / hm::stitching::kStitchCanvasProvenanceArtifact;
    std::string kept;
    {
      std::ifstream input(record);
      kept.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    Expect(!kept.empty(), "the fixture's game has its maps' record");
    const auto framed = [&]() -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
      if (!launch.ok())
        return "unresolved: " + launch.status().ToString();
      return Said(asking::OfALaunch(*launch, "ViewEditInputsNotRetained", [&] {
        return amd::ViewEditInputsNotRetained(*launch);
      }));
    };
    write(with_plan(true));
    row(framed(), "nothing", "a record that names no plan asks for no frames");
    std::ofstream(record) << RecordOfAPlan("none");
    row(framed(), "nothing", "nor does one of the form that names a plan, naming none");
    std::ofstream(record) << RecordOfAPlan(plan.fingerprint);
    row(framed(), "nothing", "the record's plan, which is the game's, with its retained frames");
    write(with_plan(false));
    row(framed(), "nothing", "and with no fingerprint beside the plan");
    {
      YAML::Node other = with_plan(true);
      other["stitching"]["calibration_frame_inputs_fingerprint"] = std::string(64, 'a');
      write(other);
      row(framed(),
          "Reframe retained input reference does not match the selected plan",
          "a view edit where the fingerprint beside the plan is not the plan's");
      other["stitching"].remove("calibration_frame_selection");
      write(other);
      row(framed(),
          "Player frame selection: invalid plan YAML: expected a map",
          "a view edit where the record names a plan and the game's settings none");
    }
    write(with_plan(true));
    std::ofstream(record) << RecordOfAPlan(std::string(64, 'c'));
    row(framed(), "Reframe selected input identity changed", "a view edit where the record's plan is not the game's");
    std::ofstream(record) << RecordOfAPlan(plan.fingerprint);
    const fs::path aside = game / "_hockeymon" / "player-frame-inputs-aside";
    fs::rename(bundle, aside);
    const std::string listed = Listing(game);
    row(framed(),
        "Reframe requires the complete retained selected PNG bundle",
        "a view edit where the plan's frames are gone, their fingerprint named");
    Expect(Listing(game) == listed, "and the question left the game as it was");
    write(with_plan(false));
    row(framed(),
        "Reframe requires the complete retained selected PNG bundle",
        "a view edit where the plan's frames are gone, no fingerprint named");
    fs::rename(aside, bundle);
    // A bundle that is there and does not load: a thumbnail of it was changed, and the store's inspection
    // reads the thumbnails. The store's own words, and neither "nothing" nor the sentence of a bundle that
    // is not there.
    {
      const fs::path thumbnail = bundle / "left_0.jpg";
      std::string picture;
      {
        std::ifstream input(thumbnail, std::ios::binary);
        picture.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
      }
      Expect(!picture.empty(), "the bundle has its first thumbnail for the view edit's row: " + thumbnail.string());
      if (!picture.empty()) {
        fs::permissions(thumbnail, fs::perms::owner_write, fs::perm_options::add);
        std::ofstream(thumbnail, std::ios::binary | std::ios::trunc) << "another picture";
        write(with_plan(true));
        const std::string said = framed();
        Expect(
            !said.empty() && said != "nothing" && said != "Reframe requires the complete retained selected PNG bundle",
            "a view edit where a thumbnail of the plan's bundle was changed is the store's to refuse: " + said);
        std::ofstream(thumbnail, std::ios::binary | std::ios::trunc) << picture;
      }
    }
    std::ofstream(record) << kept;
    write(with_plan(true));
  }
  // A thumbnail of the bundle changed: the store's inspection reads the thumbnails.
  {
    const fs::path thumbnail = bundle / "left_0.jpg";
    std::string kept;
    {
      std::ifstream input(thumbnail, std::ios::binary);
      kept.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    Expect(!kept.empty(), "the bundle has its first thumbnail: " + thumbnail.string());
    if (!kept.empty()) {
      fs::permissions(thumbnail, fs::perms::owner_write, fs::perm_options::add);
      std::ofstream(thumbnail, std::ios::binary | std::ios::trunc) << "another picture";
      write(with_plan(true));
      const std::string said = asked({}, solves);
      Expect(
          said.rfind(refused(kPlan, ""), 0) == 0 && said.size() > refused(kPlan, "").size(),
          "a thumbnail that was changed is the store's to refuse: " + said);
      std::ofstream(thumbnail, std::ios::binary | std::ios::trunc) << kept;
      row(asked({}, solves), "nothing", "and the bundle as it was is taken again");
    }
  }
  // A recording that is no longer the one the plan binds.
  {
    write(with_plan(true));
    const auto written = fs::last_write_time(game / "left.mp4");
    std::ofstream(game / "left.mp4", std::ios::app) << " and more";
    row(asked({}, solves),
        refused(kPlan, "Player-selection source changed: " + (game / "left.mp4").string()),
        "a recording that changed since the plan was made");
    // Put back as the plan binds it: its bytes and its time.
    std::ofstream(game / "left.mp4", std::ios::trunc) << "a recording's bytes: left.mp4";
    fs::last_write_time(game / "left.mp4", written);
    row(asked({}, solves), "nothing", "and the recording as it was is taken again");
  }

  // MANUAL CONTROL POINTS: an automatic set of two pairs, and an edited one over it.
  write(counted);
  hm::stitching::CalibrationMatchSet automatic;
  const auto sources = hm::stitching::CalibrationMatchSourceContext(counted, game);
  Expect(sources.ok(), "the matches' source context reads: " + Said(sources.status()));
  if (!sources.ok())
    return;
  automatic.source_context = *sources;
  automatic.matcher = hm::stitching::ControlPointMatcher::kAkazeHamming;
  for (size_t pair = 0; pair < 2; ++pair) {
    hm::stitching::CalibrationMatchFrame frame;
    for (size_t camera = 0; camera < 2; ++camera) {
      frame.images[camera] = stills / ("match-" + std::to_string(pair) + "-" + std::to_string(camera) + ".png");
      frame.sizes[camera] = {200, 160};
      frame.source_paths[camera] = camera ? "right.mp4" : "left.mp4";
      frame.source_seconds[camera] = 3 + pair + camera * 0.25;
      Expect(
          cv::imwrite(frame.images[camera].string(), cv::Mat(160, 200, CV_8UC3, cv::Scalar(10 + pair, 20, 30))),
          "a matched still is written");
    }
    frame.matches = {{{25.25f, 30.5f}, {27.75f, 31.25f}, 0.9f}, {{65.5f, 90.25f}, {70.5f, 95.25f}, 0.7f}};
    automatic.frames.push_back(std::move(frame));
  }
  const auto original = hm::stitching::PublishCalibrationMatches(game, automatic);
  Expect(original.ok(), "an automatic set is published: " + Said(original.status()));
  if (!original.ok())
    return;
  auto edited = hm::stitching::LoadCalibrationMatches(game, *original);
  Expect(edited.ok(), "and loads: " + Said(edited.status()));
  if (!edited.ok())
    return;
  edited->manual = true;
  edited->automatic_fingerprint = *original;
  edited->frames[0].matches.erase(edited->frames[0].matches.begin());
  const auto manual = hm::stitching::PublishCalibrationMatches(game, *edited);
  Expect(manual.ok(), "an edited set is published: " + Said(manual.status()));
  if (!manual.ok())
    return;
  const auto with_matches = [&](const std::string& set, int count = 2) {
    YAML::Node document = YAML::Clone(saved);
    document["hstream_ui"]["stitching_calibration"]["frame_count"] = count;
    document["stitching"]["manual_control_points"] = set;
    return document;
  };
  write(with_matches(*manual));
  const std::string held = Listing(game);
  row(asked({}, solves), "nothing", "an edited set of the game's own cameras, count and matcher");
  Expect(Listing(game) == held, "and the question left the game as it was");
  for (const auto* seen : {&plays, &masks})
    row(asked({}, *seen), "nothing", "a manual set on a launch that makes no alignment");
  write(with_matches(*original));
  row(asked({}, solves),
      refused(kManual, "Manual match reference identifies an automatic snapshot"),
      "a reference to the automatic set");
  write(with_matches(*manual, 3));
  row(asked({}, solves),
      refused(
          kManual,
          "Edited matches belong to different camera sources, synchronization, reference time or frame count; create "
          "a new automatic candidate"),
      "an edited set of two pairs and a saved count of three");
  // The matcher is the launch's as the configurator writes it into the game's file: a line that names
  // another is refused for the set, though the saved file names none.
  write(with_matches(*manual));
  row(asked({"stitching.control_point_matcher=loftr"}, solves),
      refused(kManual, "Edited matches belong to a different feature matcher"),
      "another matcher by the line than the edited set's");
  row(asked({"stitching.control_point_matcher=akaze-hamming"}, solves), "nothing", "and the set's own by the line");
  // A set that is not there, and a reference that does not read: the library's words.
  {
    write(with_matches(std::string(64, 'b')));
    const std::string said = asked({}, solves);
    Expect(
        said.rfind(refused(kManual, ""), 0) == 0 && said.size() > refused(kManual, "").size(),
        "a set that is not in the game's store is the library's to refuse: " + said);
    // A reference that does not read is read by the library's preparation of the choices first, which the
    // question of the values says: nothing is said here.
    const auto unread = [&] {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
      return launch.ok() ? Said(amd::CalibrationValueDoesNotRead(*launch, Program()))
                         : "unresolved: " + launch.status().ToString();
    };
    write(with_matches("short"));
    row(asked({}, solves), "nothing", "a reference to a manual set that is no fingerprint says nothing here");
    row(unread(),
        "calibrating with a setting that does not read: Invalid manual control-point fingerprint",
        "and is the values' question's to say");
    YAML::Node listed = with_matches("x");
    listed["stitching"]["manual_control_points"] = YAML::Load("[" + *manual + "]");
    write(listed);
    row(asked({}, solves), "nothing", "a reference that is a list says nothing here");
    row(unread(),
        "calibrating with a setting that does not read: Manual control points must identify a saved match set",
        "and is the values' question's to say");
  }
  // An edited set made of no plan's frames, in a game that saves a plan: the set speaks first, as in the
  // stitcher, and belongs to another selection.
  {
    YAML::Node both = with_plan(true);
    both["stitching"]["manual_control_points"] = *manual;
    write(both);
    const std::string said = asked({}, solves);
    Expect(
        said.rfind(refused(kManual, ""), 0) == 0,
        "an edited set and a plan it was not made from: the set's rule speaks: " + said);
  }

  // Through CalibrationOfALaterPart, which asks it for a launch that solves.
  {
    write(with_plan(true, 3));
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
    Expect(launch.ok(), "the game resolves");
    if (launch.ok()) {
      row(Said(amd::CalibrationOfALaterPart(*launch, Program(), solves, false)),
          refused(kPlan, "Selected-frame plan count differs from requested calibration-frame-count"),
          "a launch that solves is asked through the later part's question");
      row(Said(amd::CalibrationOfALaterPart(*launch, Program(), plays, false)), "nothing", "and one that plays is not");
    }
  }
  // A LINE WHOSE REFERENCE IS ANOTHER TIME THAN THE GAME'S, on a game that saves an edited set: the
  // configurator would publish the game as pending at the line's reference and keep the matches, which the
  // stitcher then refuses for that reference. Refused by name through the later part's question, on Program's
  // line and on the panorama's, as the start-up itself sees each; the stitcher's preconditions, asked of the
  // saved file, say nothing of it. The same lines at the game's own reference solve.
  {
    write(with_matches(*manual));
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {no_board}));
    Expect(launch.ok(), "the game with its edited set resolves");
    if (launch.ok()) {
      const std::string words =
          "calibrating a game that saves manual control points at another reference: game saves the matches its "
          "calibration is solved from (stitching.manual_control_points), and the line's reference is another time "
          "than the game's (--stitch-frame-time): the application's configurator keeps the matches for the "
          "calibration it publishes at the line's reference, and the stitcher refuses matches that were edited at "
          "another";
      for (amd::CalibratingLine line : {Program(), Panorama()}) {
        const std::string which = line.calibration_only ? "the panorama's line" : "Program's line";
        row(Said(amd::CalibrationOfALaterPart(*launch, line, solves, false)),
            "nothing",
            which + " that solves from the edited set at the game's own reference");
        line.reference = "00:00:30";
        const auto seen = amd::SeeCalibration(*launch, line, false);
        Expect(seen.ok(), which + " of another reference is seen: " + Said(seen.status()));
        if (!seen.ok())
          continue;
        Expect(
            seen->solves && seen->another_reference, which + " of another reference solves, by the start-up's sight");
        row(Said(amd::CalibrationOfALaterPart(*launch, line, *seen, false)),
            words,
            which + " of another reference, on a game that saves an edited set");
        row(Said(amd::SavedSolveInputsRefused(*launch, *seen)),
            "nothing",
            which + ": the stitcher's preconditions are asked of the saved file, whose reference is the set's");
      }
    }
    // The fingerprint of retained inputs alone, with no plan and no set: the configurator keeps it on such a
    // line too, and the stitcher refuses it whatever the reference. Refused on every line that solves.
    YAML::Node marked = YAML::Clone(counted);
    marked["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
    write(marked);
    const auto alone = amd::ResolveProgramLaunch(Launch("game", {no_board}));
    Expect(alone.ok(), "the game with a fingerprint alone resolves");
    if (alone.ok()) {
      amd::CalibratingLine line = Panorama();
      line.reference = "00:00:30";
      const auto seen = amd::SeeCalibration(*alone, line, false);
      Expect(seen.ok() && seen->another_reference, "a line of another reference is seen on it");
      if (seen.ok())
        row(Said(amd::CalibrationOfALaterPart(*alone, line, *seen, false)),
            refused(kRetained, "Selected-frame input cache reference has no matching frame plan"),
            "a fingerprint and no plan, on a line of another reference");
    }
  }
  write(saved);
  std::error_code ignored;
  for (const char* name : {"left.mp4", "right.mp4"})
    fs::remove(game / name, ignored);
  fs::remove_all(stills, ignored);
  for (const char* store : {"player-frame-inputs", "calibration-matches"}) {
    for (fs::recursive_directory_iterator entry(game / "_hockeymon" / store, ignored), end; entry != end;
         entry.increment(ignored))
      fs::permissions(entry->path(), fs::perms::owner_all, fs::perm_options::add, ignored);
    fs::remove_all(game / "_hockeymon" / store, ignored);
  }
}

// The desktop's constants at their one value (DesktopConstantIsAnother), and what `--show` would switch on
// (ShowSwitchesAnotherSink).
void TheDesktopsLines(const fs::path& settings, const YAML::Node& saved) {
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto constant = [&](const std::vector<std::string>& options, bool calibrates) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(asking::OfALaunch(*launch, "DesktopConstantIsAnother", [&] {
      return amd::DesktopConstantIsAnother(*launch, calibrates);
    }));
  };
  const auto another = [](const std::string& key, const std::string& at, const std::string& value) {
    return "a constant of the desktop's lines at another value: the launch's options or overlay name " + key + at +
        ", and a line names it at " + value + " alone";
  };
  // The dialog's own statement, as one option group.
  std::string all;
  for (const amd::ConstantSetting& setting : amd::kDesktopConstants)
    all += (all.empty() ? "" : ",") + std::string(setting.key) + "=" + setting.value;
  row(constant({all}, true), "nothing", "the six at the desktop's values, on a launch that calibrates");
  row(constant({all}, false), "nothing", "and on a line that plays");
  row(constant({}, true), "nothing", "a line that names none of them");
  for (const amd::ConstantSetting& setting : amd::kDesktopConstants) {
    const std::string key = setting.key, value = setting.value;
    const std::string other = value == "0" ? "1" : "3";
    row(constant({key + "=" + other}, true),
        another(key, " at " + other, value),
        key + " at another value, on a launch that calibrates");
    // On a line that plays the mux's five are settings like any other; the stitcher's own preview is not.
    row(constant({key + "=" + other}, false),
        key == "pipeline.hmstitcher.show" ? another(key, " at " + other, value) : "nothing",
        key + " at another value, on a line that plays");
    // A spelling that is another text is another value: the constant is compared as it is written.
    row(constant({key + "=0" + value}, true), another(key, " at 0" + value, value), key + " spelled another way");
  }
  {
    // A layer below the launch's own that holds another value is not the line's naming.
    YAML::Node layered = YAML::Clone(saved);
    layered["pipeline"]["streammux"]["batch-size"] = 4;
    std::ofstream(settings) << layered << '\n';
    row(constant({}, true), "nothing", "another value in the game's own settings is not the line's");
    row(constant({"pipeline.streammux.batch-size=2"}, true), "nothing", "which the line names at the constant");
    std::ofstream(settings) << saved << '\n';
  }

  {
    // A constant the launch names with a value that is no one text, as an overlay's list gives it.
    const auto listed = Edited([](amd::ProgramLaunch& edited) {
      edited.configuration.values["pipeline"]["hmstitcher"]["show"] = YAML::Load("[0]");
      edited.configuration.ranks["pipeline.hmstitcher.show"] = 3;
    });
    if (listed) {
      row(Said(amd::DesktopConstantIsAnother(*listed, false)),
          another("pipeline.hmstitcher.show", " with no one value", "0"),
          "the stitcher's own preview named as a list, on a line that plays");
      row(Said(amd::DesktopConstantIsAnother(*listed, true)),
          another("pipeline.hmstitcher.show", " with no one value", "0"),
          "and on a launch that calibrates");
    }
  }

  // `--show`: a section of the DRM sink's type, which the word would switch on.
  const auto shows = [&](const YAML::Node& game) {
    std::ofstream(settings) << game << '\n';
    const auto launch = amd::ResolveProgramLaunch(Launch("game", {}));
    std::ofstream(settings) << saved << '\n';
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(
        asking::OfALaunch(*launch, "ShowSwitchesAnotherSink", [&] { return amd::ShowSwitchesAnotherSink(*launch); }));
  };
  row(shows(saved), "nothing", "the one structural file has no sink of the DRM sink's type");
  {
    YAML::Node drm = YAML::Clone(saved);
    drm["pipeline"]["sink9"]["type"] = hm::sink_schema::kRenderDrm;
    drm["pipeline"]["sink9"]["enable"] = 0;
    row(shows(drm),
        "a sink that --show would switch on: pipeline.sink9 is a render sink of the type the line's RENDER does not "
        "name, and the application's --show switches on every section of a render type",
        "a section of the DRM sink's type in a layer below the launch's");
    YAML::Node render = YAML::Clone(saved);
    render["pipeline"]["sink9"]["type"] = hm::sink_schema::kRender;
    render["pipeline"]["sink9"]["enable"] = 0;
    row(shows(render), "nothing", "a second section of the type RENDER names is one the line's sinks switch on");
    YAML::Node other = YAML::Clone(saved);
    other["pipeline"]["sink9"]["type"] = static_cast<int>(NV_DS_SINK_FAKE);
    row(shows(other), "nothing", "a section of another type is not the word's");
  }
}

// The statements of other sources that the start-up's questions write a second time or hold a table to: the
// configurator's refusal of another reference for a game with a frame plan, and the Stitching Experiments
// dialog's constants.
void TheOtherStatements(const char* configurator, const char* dialog, const char* window) {
  const auto read = [](const char* source) {
    std::ifstream file(source);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  };
  // The configurator's sentence stands, as two literals one after the other, in the function that reconciles
  // a line's reference with the game's: once there.
  const std::string configuring = read(configurator);
  Expect(!configuring.empty(), std::string("the configurator's source is read: ") + configurator);
  {
    const size_t from = configuring.find("absl::StatusOr<bool> Configurator::reconcile_stitch_frame_time_override(");
    const size_t to = configuring.find("absl::Status Configurator::reconcile_selected_frame_count_override(");
    Expect(
        from != std::string::npos && to != std::string::npos && from < to,
        "the configurator's reconciliation of a line's reference is found");
    if (from != std::string::npos && to != std::string::npos && from < to) {
      const std::string function = configuring.substr(from, to - from);
      const std::string opens = "\"The saved player-rich frames fix the reference time.";
      const size_t at = function.find(opens);
      Expect(at != std::string::npos, "its refusal of another reference for a game with a frame plan is there");
      if (at != std::string::npos) {
        const size_t end = function.find(");", at);
        std::string literals;
        bool inside = false;
        for (size_t index = at; index < end && index < function.size(); ++index) {
          if (function[index] == '"')
            inside = !inside;
          else if (inside)
            literals += function[index];
        }
        Expect(literals == amd::kPlanFixesTheReference, "and reads as the start-up says it: " + literals);
        Expect(function.find(opens, at + 1) == std::string::npos, "it stands in that function once");
      }
    }
  }
  // The stitching benchmark's rule (Configurator::prepare_stitching_benchmark): it asks the launch's own rank
  // and the library's question of a calibration's setting, passes over the settings the start-up's list
  // holds, in its order, and its sentence stands there once.
  {
    const size_t from = configuring.find("absl::Status Configurator::prepare_stitching_benchmark() {");
    const size_t to = configuring.find("absl::Status Configurator::apply_settings_overlay(");
    Expect(
        from != std::string::npos && to != std::string::npos && from < to,
        "the configurator's rule of the stitching benchmark is found");
    if (from != std::string::npos && to != std::string::npos && from < to) {
      const std::string function = configuring.substr(from, to - from);
      Expect(
          function.find("if (rank < 3 || !hm::config::NamesCalibrationSetting(path))") != std::string::npos,
          "it asks the launch's own rank and the library's question");
      const std::string sentence = std::string("\"") + amd::kStitchingBenchmarkOverrides + "\"";
      const size_t at = function.find(sentence);
      Expect(
          at != std::string::npos && function.find(sentence, at + 1) == std::string::npos,
          "its refusal stands there once: " + sentence);
      std::string passed, varied;
      const std::string comparison = "path == \"";
      for (size_t next = function.find(comparison); next != std::string::npos;
           next = function.find(comparison, next + 1)) {
        const size_t begins = next + comparison.size();
        passed += function.substr(begins, function.find('"', begins) - begins) + " ";
      }
      for (const char* setting : amd::kStitchingBenchmarkVaries)
        varied += std::string(setting) + " ";
      Expect(passed == varied, "what it passes over is the start-up's list, in its order: " + passed);
    }
  }
  // The desktop's constants: one statement of the dialog's source and one of the main window's, the literals
  // of each of which are the table's keys and values in its order.
  const std::string dialogs = read(dialog);
  Expect(!dialogs.empty(), std::string("the dialog's source is read: ") + dialog);
  const std::string windows = read(window);
  Expect(!windows.empty(), std::string("the main window's source is read: ") + window);
  std::string expected;
  for (const amd::ConstantSetting& setting : amd::kDesktopConstants)
    expected += (expected.empty() ? "" : ",") + std::string(setting.key) + "=" + setting.value;
  const auto constants_of = [&](const std::string& code, const std::string& name, const char* whose) {
    const size_t at = code.find(name);
    Expect(
        at != std::string::npos && code.find(name, at + 1) == std::string::npos,
        std::string(whose) + " statement of its constants stands once");
    if (at == std::string::npos)
      return;
    const size_t end = code.find(';', at);
    std::string literals;
    bool inside = false;
    for (size_t index = at + name.size(); index < end && index < code.size(); ++index) {
      if (code[index] == '"')
        inside = !inside;
      else if (inside)
        literals += code[index];
    }
    Expect(
        literals == expected,
        std::string(whose) + " constants are the table's, key by key and value by value: " + literals);
  };
  constants_of(dialogs, "constexpr char kStitchedPreviewOptions[] =", "the dialog's");
  constants_of(windows, "constexpr char kStitchedPreviewPipelineOptions[] =", "the main window's");
  {
    // The dialog names the selection's method and the count beside them, and the blend where it has one:
    // each a line of the closed table.
    for (const char* option :
         {"--options=stitching.control_point_selection=%1",
          "--options=pipeline.hmstitcher.calibration-frame-count=%1",
          "stitching.blend_mode=%1",
          "stitching.blend_feather_fraction=%1"}) {
      Expect(dialogs.find(option) != std::string::npos, std::string("the dialog names ") + option);
      const std::string key = std::string(option).substr(
          std::string(option).rfind("--options=") == 0 ? 10 : 0,
          std::string(option).find("=%1") - (std::string(option).rfind("--options=") == 0 ? 10 : 0));
      Expect(amd::CalibrationMayName(key), "which a launch that calibrates may name: " + key);
    }
  }
}

// The application's statements that the questions above write a second time (the places of a calibration's
// frames, and the shape of a graph that replays a recording) stand, each once, in the application's source:
// a change of one is then a change of the other.
void TheApplicationsStatements(const char* source) {
  std::ifstream file(source);
  const std::string code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  Expect(!code.empty(), std::string("the application's source is read: ") + source);
  const auto stands_once = [&](const char* statement) {
    const size_t first = code.find(statement);
    Expect(
        first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
        std::string("the application's statement stands once: ") + statement);
  };
  for (const char* statement : amd::kCalibrationFrameStatements)
    stands_once(statement);
  for (const char* statement : amd::kReplayShapingStatements)
    stands_once(statement);
  for (const char* statement : amd::kMatcherModelStatements)
    stands_once(statement);
  // The refusal of a replay over a game that is still to be calibrated: the application's test and its
  // sentence, which the start-up says before the claim.
  for (const char* statement : amd::kReplayRefusalStatements)
    stands_once(statement);
  Expect(
      std::string(amd::kReplayRefusalStatements[1]) == "\"" + std::string(amd::kReplayNeedsCalibration) + "\");",
      "the sentence the start-up says is the one of the application's statement");
}

// Documents no layer resolves to, as the launch's settings, as the saved game and as the layers below it,
// and a pipeline with a section of an odd shape: each question answers, in a reader's words or with
// nothing, and none ends the program. Four of the questions end in a catch that no document here reaches,
// because each of their readers answers by a status: the catch is there so that what a reader lets through
// is a refusal before the claim. A reader that begins to throw is seen here, by the catch's words, and its
// row can then be written.
void TheShapes(const fs::path& configs) {
  const std::vector<std::string> shapes{
      "5",
      "[1]",
      "~",
      "{}",
      "{stitching: 5}",
      "{stitching: [1]}",
      "{pipeline: 5}",
      "{pipeline: {hmstitcher: 5}}",
      "{pipeline: {hmstitcher: {private-properties: 5}}}",
      "{pipeline: {hmstitcher: {properties: [1]}}}",
      "{hstream_ui: 5}",
      "{hstream_ui: {stitching_calibration: 5}}",
      "{runtime: 5}",
      "{runtime: {amd: 5}}",
      "{rink: 5}",
      "{game: 5}"};
  const std::string launchers_catch = "a launch the AMD launcher refuses: Program startup configuration: ";
  const std::string sides_catch = "The launch's pipeline does not read: ";
  amd::CalibratingLine forced = Program();
  forced.forced = true;
  for (const std::string& shape : shapes) {
    for (const std::string part : {"the settings", "the saved game", "the layers below"}) {
      const auto launch = Edited([&](amd::ProgramLaunch& edited) {
        if (part == "the settings")
          edited.configuration.values.reset(YAML::Load(shape));
        else if (part == "the saved game")
          edited.saved.reset(YAML::Load(shape));
        else
          edited.lower.reset(YAML::Load(shape));
      });
      if (!launch)
        continue;
      const std::string of = part + " as " + shape;
      for (const auto& [question, said] : std::vector<std::pair<std::string, std::string>>{
               {"the launcher's checks", Said(asking::LauncherTurnsDown(*launch, Program()))},
               {"the launcher's checks of a forced line", Said(asking::LauncherTurnsDown(*launch, forced))},
               {"the two counts of frames", Said(asking::FrameCountReadTwoWays(*launch))},
               {"the two variables", Said(asking::CalibrationVariablesConflict(*launch))}})
        Expect(said.rfind(launchers_catch, 0) != 0, question + " of " + of + " answer by a reader: " + said);
      // These answer too; what each says of such a document is its readers' own.
      (void)asking::SeeCalibration(*launch, Program(), false);
      (void)asking::SolveToolMissing(launch->configuration.values);
      (void)asking::CalibratingLineNamesMore(*launch);
      (void)asking::PipelinesOf(launch->configuration.values, Program());
    }
  }
  const auto launch = amd::ResolveProgramLaunch(Launch("game"));
  Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
  if (!launch.ok())
    return;
  const auto pipelines = asking::PipelinesOf(launch->configuration.values, Program());
  Expect(pipelines.ok() && !pipelines->empty(), "the launch makes a pipeline: " + pipelines.status().ToString());
  if (!pipelines.ok() || pipelines->empty())
    return;
  for (const auto& [section, shape] : std::vector<std::pair<std::string, std::string>>{
           {"hmplaycropper", "{enable: [1]}"},
           {"hmplaycropper", "{enable: {a: 1}}"},
           {"primary-gie", "{enable: 1, config-file: [1]}"},
           {"primary-gie", "{enable: [1]}"},
           {"primary-gie", "{enable: 1, config-file: 5, interval: [1]}"},
           {"tracker", "{enable: 1, sub-batches: [1]}"},
           {"tracker", "{enable: [1]}"},
           {"tracker", "{enable: 1, reid-enable: [1]}"},
           {"source0", "{enable: [1]}"},
           {"source0", "{enable: 1, camera-input-flip: [1]}"},
           {"tests", "{file-loop: [1]}"},
           {"dewarper0", "{enable: [1]}"},
           {"streammux", "{gpu-id: [1]}"},
           {"player-analytics", "{pose: {enable: [1]}}"},
           {"secondary-gie0", "{enable: [1]}"}}) {
    YAML::Node pipeline = YAML::Clone(pipelines->back().pipeline);
    pipeline[section] = YAML::Load(shape);
    const std::string said = Said(asking::SidesRefuse(launch->configuration.values, pipeline, configs));
    Expect(
        said.rfind(sides_catch, 0) != 0,
        "the sides of a pipeline whose " + section + " is " + shape + " answer by a reader: " + said);
  }
  for (const std::string& shape : shapes) {
    const YAML::Node document = YAML::Load(shape);
    const std::string said = Said(asking::SidesRefuse(document, pipelines->back().pipeline, configs));
    Expect(said.rfind(sides_catch, 0) != 0, "the sides of settings that are " + shape + " answer by a reader: " + said);
  }
}

// The stitching benchmark's line names of the calibration only what the benchmark varies
// (StitchingBenchmarkOverridesTheCalibration): the configurator's own rule, said before the claim.
void TheBenchmarksRule(const fs::path& configs) {
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const auto overrides = [&](const std::vector<std::string>& options) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(asking::OfALaunch(*launch, "StitchingBenchmarkOverridesTheCalibration", [&] {
      return amd::StitchingBenchmarkOverridesTheCalibration(*launch);
    }));
  };
  const auto refused = [](const std::string& key) {
    return "a launch the application's configurator refuses: The stitching benchmark cannot override a calibration "
           "setting: " +
        key;
  };
  row(overrides({}), "nothing", "a line that names nothing");
  // What the benchmark varies of how saved maps are rendered, each named.
  for (const char* option :
       {"stitching.enabled=true",
        "stitching.blend_mode=alpha",
        "stitching.blend_feather_fraction=0.05",
        "stitching.use_cuda_pano_n=true",
        "pipeline.hmstitcher.show=0",
        "pipeline.hmstitcher.stitch-compute-precision=fp16",
        "pipeline.hmstitcher.gpu-id=0",
        "pipeline.hmstitcher.num-output-buffers=2"})
    row(overrides({option}), "nothing", std::string("what the benchmark varies: ") + option);
  // A setting that is none of the calibration's.
  for (const char* option :
       {"telemetry.enabled=0", "pipeline.streammux.batch-size=2", "pipeline.hmaudio.alsa-dest-device=hstream_null"})
    row(overrides({option}), "nothing", std::string("a setting that is none of the calibration's: ") + option);
  // Every other setting of the calibration, the closed table's among them: the selection's method, which a
  // line that plays names to play a game from before the method was recorded, and the rest.
  for (const auto& [option, key] :
       {std::pair<const char*, const char*>{
            "stitching.control_point_selection=legacy", "stitching.control_point_selection"},
        {"stitching.control_point_matcher=loftr", "stitching.control_point_matcher"},
        {"stitching.control_point_filtering.epipolar_ransac=true", "stitching.control_point_filtering.epipolar_ransac"},
        {"stitching.max_output_width=2048", "stitching.max_output_width"},
        {"stitching.calibration_frame_count=2", "stitching.calibration_frame_count"},
        {"pipeline.hmstitcher.calibration-frame-count=2", "pipeline.hmstitcher.calibration-frame-count"},
        {"stitching.stitch_frame_time=00:00:05", "stitching.stitch_frame_time"},
        {"stitching.rink_mask_frame_time=auto", "stitching.rink_mask_frame_time"}})
    row(overrides({option}), refused(key), std::string("a setting of the calibration: ") + option);
  row(overrides({"stitching.max_output_width=2048", "stitching.control_point_matcher=loftr"}),
      refused("stitching.control_point_matcher"),
      "the first of two in the keys' order");
  row(overrides({"stitching.blend_mode=alpha", "stitching.max_output_width=2048"}),
      refused("stitching.max_output_width"),
      "one the benchmark varies beside one it does not");

  // The whole question asks it of the stitching benchmark's line alone, behind what a line that plays may
  // name: not of the detection benchmark's line, whose configurator has no such rule, and not of a line
  // that plays.
  const auto whole = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(asking::OfALaunch(*launch, "CalibratingLaunchNotOpened", [&] {
      return amd::CalibratingLaunchNotOpened(*launch, line, configs, /*calibrates=*/false);
    }));
  };
  amd::CalibratingLine stitching = Panorama(), detection = Panorama();
  stitching.benchmark = true;
  detection.benchmark = detection.detection = true;
  const std::string method = "stitching.control_point_selection=legacy";
  const std::string rule = "The stitching benchmark cannot override a calibration setting";
  row(whole({method}, stitching),
      refused("stitching.control_point_selection"),
      "the stitching benchmark's line that names the selection's method");
  Expect(
      whole({"stitching.blend_mode=alpha"}, stitching).find(rule) == std::string::npos,
      "the stitching benchmark's line with a blend is not the rule's: " +
          whole({"stitching.blend_mode=alpha"}, stitching));
  Expect(
      whole({method}, detection).find(rule) == std::string::npos,
      "the detection benchmark's line takes the method: " + whole({method}, detection));
  Expect(
      whole({method}, Panorama()).find(rule) == std::string::npos,
      "and so does a line that plays: " + whole({method}, Panorama()));
  row(whole({"stitching.mapping_backend=nona"}, stitching),
      "calibrating: the launch's options or overlay name stitching.mapping_backend, a setting the stitching's "
      "calibration of game is made from, and a line that may calibrate names only those its table opens",
      "a key outside the tables is the playing line's rule's, said first");
}

// A solve's matcher's model (SolveMatcherModelMissing): the stitching library's own answer for the graph of
// the launch's matcher, by the provider the settings resolve and by the processor beside the GPU.
void TheMatchersModel(const fs::path& home, const fs::path& root) {
  const auto row = [&](const std::string& got, const std::string& expected, const std::string& what) {
    Expect(got == expected, what + ": " + got);
  };
  const std::string refusing = "calibrating with a matcher whose model is not there: ";
  const auto asked = [&](const std::string& matcher, const std::string& provider = {}) {
    std::vector<std::string> options{"stitching.control_point_matcher=" + matcher};
    if (!provider.empty())
      options.push_back("stitching.control_point_execution_provider=" + provider);
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    return Said(amd::SolveMatcherModelMissing(launch->Restored().values));
  };
  // What the library answers for a matcher's graph by a provider, as the application asks it.
  const auto library = [](hm::stitching::ControlPointMatcher matcher, hm::onnx::ExecutionProvider provider) {
    const auto asset = hm::stitching::feature_matcher_asset_to_ensure(matcher, provider);
    return asset.ok() ? std::string() : std::string(asset.status().message());
  };
  const auto dedode = hm::stitching::ControlPointMatcher::kDeDoDeLightGlue;
  const auto superpoint = hm::stitching::ControlPointMatcher::kSuperPointLightGlue;
  const auto loftr = hm::stitching::ControlPointMatcher::kLoFTR;
  const auto gpu = hm::onnx::ExecutionProvider::kCuda, processor = hm::onnx::ExecutionProvider::kCpu;
  for (const char* variable :
       {"HM_NATIVE_MODEL_DIR",
        "HM_PACKAGED_NATIVE_MODEL_DIR",
        "HM_DEDODE_LIGHTGLUE_ONNX_MODEL",
        "HM_FEATURE_MATCHER_ONNX_MODEL",
        "HM_FEATURE_MATCHER_CUDA_ONNX_MODEL",
        "HM_FEATURE_MATCHER_CPU_ONNX_MODEL",
        "HM_LOFTR_ONNX_MODEL"})
    unsetenv(variable);
  // The test's home holds no model. DeDoDe with LightGlue has no asset: its model is never fetched.
  const fs::path stored = home / ".hstream" / "models" / "dedode-lightglue-lc4v2-bupright-f8bd053e44d57a77.onnx";
  const std::string missing = "Missing native calibration model " + stored.string() +
      "; export or provide the model locally and set HM_DEDODE_LIGHTGLUE_ONNX_MODEL/HM_NATIVE_MODEL_DIR";
  row(library(dedode, gpu), missing, "the library's answer for DeDoDe with LightGlue in a home without the model");
  row(asked("dedode-lightglue"), refusing + missing, "DeDoDe with LightGlue, whose model is not in the store");
  row(asked("dedode-lightglue", "cpu"), refusing + missing, "and by the processor's graph, which is the same file");
  // AKAZE has no model; the other two have an asset, which the application verifies or fetches.
  row(asked("akaze-hamming"), "nothing", "AKAZE has no model");
  row(asked("superpoint-lightglue"), "nothing", "SuperPoint with LightGlue has an asset");
  row(asked("loftr"), "nothing", "LoFTR has an asset");
  // The model in the store, and one that is empty.
  fs::create_directories(stored.parent_path());
  std::ofstream(stored) << "a model";
  row(asked("dedode-lightglue"), "nothing", "DeDoDe with LightGlue whose model is in the store");
  std::ofstream(stored, std::ios::trunc).close();
  row(asked("dedode-lightglue"),
      refusing + "Native calibration model is empty: " + stored.string(),
      "a model in the store that is empty");
  fs::remove(stored);
  // A directory the environment names for the models: every matcher's graph is then asked for there, the
  // fetched ones' too, by each provider in the application's order.
  const fs::path models = root / "named-models";
  fs::create_directories(models);
  setenv("HM_NATIVE_MODEL_DIR", models.c_str(), 1);
  row(asked("loftr"), refusing + library(loftr, gpu), "LoFTR where a directory is named and holds no model");
  Expect(!library(loftr, gpu).empty(), "which the library refuses: " + library(loftr, gpu));
  row(asked("superpoint-lightglue"),
      refusing + library(superpoint, gpu),
      "SuperPoint with LightGlue there: the GPU's graph is asked first");
  std::ofstream(models / "superpoint-lightglue-cuda-k2048-59460a88dac888ad.onnx") << "a model";
  Expect(library(superpoint, gpu).empty(), "the GPU's graph is there: " + library(superpoint, gpu));
  Expect(!library(superpoint, processor).empty(), "and the processor's is not");
  row(asked("superpoint-lightglue"),
      refusing + library(superpoint, processor),
      "the processor's graph is asked beside the GPU's");
  row(asked("superpoint-lightglue", "cpu"),
      refusing + library(superpoint, processor),
      "and alone where the settings name the processor");
  std::ofstream(models / "superpoint-lightglue-k2048-d63a61e3b1667c0b.onnx") << "a model";
  row(asked("superpoint-lightglue"), "nothing", "both graphs there");
  row(asked("akaze-hamming"), "nothing", "AKAZE has no model there either");
  unsetenv("HM_NATIVE_MODEL_DIR");
  // A matcher that does not read is the solve's own to refuse.
  YAML::Node unread;
  unread["stitching"]["control_point_matcher"] = "no-such-matcher";
  row(Said(amd::SolveMatcherModelMissing(unread)), "nothing", "a matcher that is none");
}

// ---- A player scan's line (unit 31f) ----

// The line's shaping as the start-up asks it of a scan's line (CalibratingLine::scan): one pipeline, the
// launch's own graph as the application's function for a scan leaves it, with no replay shaped into it and
// no pass of a mask; its sinks and its timer the shaping's own, as a benchmark's are; and what it names
// asked elsewhere, by the scan's own rule.
void TheScansLine(const fs::path& configs) {
  amd::CalibratingLine scans = Program();
  scans.scan = true;
  const auto launch = amd::ResolveProgramLaunch(Launch("game"));
  Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
  if (!launch.ok())
    return;
  // The game's mask is of a selected time: Program's line of it has a pass of its own beside its graph.
  const auto programs = asking::PipelinesOf(launch->configuration.values, Program());
  const auto scanned = asking::PipelinesOf(launch->configuration.values, scans);
  Expect(
      programs.ok() && programs->size() == 2 && programs->back().what == "a pass of a mask of a selected time",
      "Program's line of the game has its graph and a pass of the mask");
  Expect(
      scanned.ok() && scanned->size() == 1 && scanned->front().what == "the launch's own graph" &&
          !scanned->front().tracks_a_recording,
      "a scan's line has one pipeline, the launch's own graph: " + scanned.status().ToString());
  if (programs.ok() && !programs->empty() && scanned.ok() && !scanned->empty()) {
    const YAML::Node pipeline = scanned->front().pipeline;
    Expect(hm::application::amd::scan::IsAScansPipeline(pipeline), "and that pipeline is a scan's");
    Expect(
        !hm::application::amd::scan::IsAScansPipeline(programs->front().pipeline), "which Program's own graph is not");
    // It is Program's own graph with the application's function for a scan applied, and nothing else.
    YAML::Node shaped = YAML::Clone(programs->front().pipeline);
    hm::pipeline_internal::configure_stitching_player_scan_pipeline(shaped);
    Expect(YAML::Dump(shaped) == YAML::Dump(pipeline), "it is Program's graph as the application shapes a scan's");
    Expect(
        Switch(pipeline, "primary-gie") == "1" && Switch(pipeline, "ds-fieldmask") == "1" &&
            Switch(pipeline, "tracker") == "0" && Switch(pipeline, "ds-playtracker") == "0" &&
            Switch(pipeline, "hmplaycropper") == "0",
        "the detector and the mask on, and nothing behind them");
    // No side refuses it, of the game as it is.
    Expect(
        Said(asking::SidesRefuse(launch->configuration.values, pipeline, configs)) == "nothing",
        "no side refuses a scan's pipeline: " +
            Said(asking::SidesRefuse(launch->configuration.values, pipeline, configs)));
  }
  Expect(
      Said(asking::CalibratingLaunchNotOpened(*launch, scans, configs)) == "nothing",
      "a scan's line of the game is opened: " + Said(asking::CalibratingLaunchNotOpened(*launch, scans, configs)));

  // A recording's replay: Program's graph gets the detector switched off for it, and a scan's does not.
  {
    const auto replays = amd::ResolveProgramLaunch(Launch("game", {"telemetry.reuse.mode=detections"}));
    Expect(replays.ok(), "the game resolves with a replay selected: " + replays.status().ToString());
    if (replays.ok()) {
      const auto programs_replay = asking::PipelinesOf(replays->configuration.values, Program());
      const auto scans_replay = asking::PipelinesOf(replays->configuration.values, scans);
      Expect(
          programs_replay.ok() && !programs_replay->empty() &&
              Switch(programs_replay->front().pipeline, "primary-gie") == "0" &&
              programs_replay->front().tracks_a_recording,
          "Program's graph replays the recording's detections");
      Expect(
          scans_replay.ok() && scans_replay->size() == 1 &&
              Switch(scans_replay->front().pipeline, "primary-gie") == "1" &&
              !scans_replay->front().tracks_a_recording &&
              hm::application::amd::scan::IsAScansPipeline(scans_replay->front().pipeline),
          "a scan's graph runs the detector itself");
    }
  }

  // The sinks and the timer are the shaping's on a scan's line, as on a benchmark's: what the launch says
  // of a sink's switch or type, and of the timed remake, the application's function writes over.
  struct Row {
    const char* what;
    std::vector<std::string> options;
    // Whether the question refuses the options on a line that is not shaped, and on a scan's.
    bool plain, scan;
  };
  for (const Row& row : {
           Row{"an archive's sink switched on by an option", {"pipeline.sink5.enable=1"}, true, false},
           Row{"a sink's type by an option", {"pipeline.sink0.type=4"}, true, false},
           Row{"a source's switch by an option", {"pipeline.source0.enable=0"}, true, true},
           Row{"sources from a list of their own", {"pipeline.source0.csv-file-path=x.csv"}, true, true},
           Row{"no setting of a sink or a source", {"stitching.blend_mode=alpha"}, false, false},
       }) {
    const auto named = amd::ResolveProgramLaunch(Launch("game", row.options));
    Expect(named.ok(), std::string(row.what) + ": the game resolves: " + named.status().ToString());
    if (!named.ok())
      continue;
    const std::string plain = Said(amd::LineNamesItsSinksOrSources(*named));
    const std::string of_a_scan = Said(amd::LineNamesItsSinksOrSources(*named, /*benchmark=*/false, /*scan=*/true));
    Expect((plain != "nothing") == row.plain, std::string(row.what) + ", on a line that is not shaped: " + plain);
    Expect((of_a_scan != "nothing") == row.scan, std::string(row.what) + ", on a scan's line: " + of_a_scan);
  }
  {
    const auto timed = amd::ResolveProgramLaunch(Launch("game", {"pipeline.tests.pipeline-recreate-sec=5"}));
    Expect(timed.ok(), "the game resolves with a timed remake: " + timed.status().ToString());
    if (timed.ok()) {
      Expect(
          Said(amd::PipelineMadeAgainOnATimer(*timed)) != "nothing", "a timed remake is refused on a line that plays");
      Expect(
          Said(amd::PipelineMadeAgainOnATimer(*timed, /*benchmark=*/false, /*scan=*/true)) == "nothing",
          "and is the shaping's to set to nought on a scan's line: " +
              Said(amd::PipelineMadeAgainOnATimer(*timed, false, true)));
    }
  }
  // The stitcher's show, which the desktop puts on a scan's line: this question does not ask a scan's line
  // what it names, which the scan's own rule does before it (ScanLaunch.h). A line that plays names the show
  // at the desktop's value too (unit 30e), so Program's line is opened as well.
  {
    const auto shown = amd::ResolveProgramLaunch(Launch("game", {"pipeline.hmstitcher.show=0"}));
    Expect(shown.ok(), "the game resolves with the stitcher's show named: " + shown.status().ToString());
    if (shown.ok()) {
      Expect(
          Said(asking::CalibratingLaunchNotOpened(*shown, scans, configs)) == "nothing",
          "a scan's line that names the stitcher's show is opened here: " +
              Said(asking::CalibratingLaunchNotOpened(*shown, scans, configs)));
      Expect(
          Said(asking::CalibratingLaunchNotOpened(*shown, Program(), configs)) == "nothing",
          "and so is Program's line that names it: " +
              Said(asking::CalibratingLaunchNotOpened(*shown, Program(), configs)));
      Expect(
          !hm::application::amd::scan::ScanNotRun(*shown), "and the scan's own rule opens the name on a scan's line");
    }
  }
}

// A materialization's line (CalibratingLine::materializes): the panorama's line of a calibration under its
// owner whose stitcher only retains the frames of the game's saved plan. One pipeline, shaped by the
// application's function for a materialization; its sinks and its timer what the scan's shaping leaves; and a
// game that saves a frame plan without its retained frames opened for it where the start-up sees the launch
// solve, and for no other line.
void TheMaterializationsLine(const fs::path& configs) {
  amd::CalibratingLine materializes = Panorama();
  materializes.materializes = true;
  materializes.owner = "solve";
  const auto launch = amd::ResolveProgramLaunch(Launch("game"));
  Expect(launch.ok(), "the game resolves: " + launch.status().ToString());
  if (!launch.ok())
    return;
  const auto panoramas = asking::PipelinesOf(launch->configuration.values, Panorama());
  const auto retained = asking::PipelinesOf(launch->configuration.values, materializes);
  Expect(
      retained.ok() && retained->size() == 1 && retained->front().what == "the launch's own graph",
      "a materialization's line has one pipeline, the launch's own graph: " + retained.status().ToString());
  if (panoramas.ok() && !panoramas->empty() && retained.ok() && !retained->empty()) {
    const YAML::Node pipeline = retained->front().pipeline;
    // The panorama's own graph with the application's function for a materialization applied.
    YAML::Node shaped = YAML::Clone(panoramas->front().pipeline);
    hm::pipeline_internal::configure_selected_frame_materialization_pipeline(shaped);
    Expect(YAML::Dump(shaped) == YAML::Dump(pipeline), "it is the panorama's graph as the application shapes it");
    YAML::Node document;
    document["pipeline"] = pipeline;
    const auto retains = amd::calibration::RetainsFrames(document);
    Expect(retains.ok() && *retains, "its stitcher only retains the plan's frames");
    Expect(
        Switch(pipeline, "primary-gie") == "0" && Switch(pipeline, "ds-fieldmask") == "0" &&
            Switch(pipeline, "tracker") == "0" && Switch(pipeline, "hmplaycropper") == "0" &&
            !hm::application::amd::scan::IsAScansPipeline(pipeline),
        "no stage behind the stitcher is on, and it is no scan's pipeline");
    // Its sinks and its timer are what the scan's shaping leaves: the two questions that are asked with the
    // scan's function stand for a materialization's line too.
    YAML::Node scanned = YAML::Clone(panoramas->front().pipeline);
    hm::pipeline_internal::configure_stitching_player_scan_pipeline(scanned);
    bool same = true;
    for (const auto& entry : pipeline) {
      const std::string name = entry.first.Scalar();
      if (name.rfind("sink", 0) == 0 || name.rfind("hmaudio", 0) == 0 || name == "tests")
        same = same && YAML::Dump(entry.second) == YAML::Dump(scanned[name]);
    }
    Expect(same, "the materialization's function leaves of the sinks and the timer what the scan's leaves");
    Expect(
        Said(asking::SidesRefuse(launch->configuration.values, pipeline, configs)) == "nothing",
        "no side refuses a materialization's pipeline: " +
            Said(asking::SidesRefuse(launch->configuration.values, pipeline, configs)));
  }

  // A sink's switch that an option names: the application's function for a materialization writes the sinks
  // after the options, as a scan's does, so the question of a line's sinks is asked of the line as shaped. (A
  // launch the start-up sees calibrate, as it sees every materialization, is refused such a name before
  // that question, by the calibration's table; asked here of a line it does not see calibrate.)
  {
    const auto named = amd::ResolveProgramLaunch(Launch("game", {"pipeline.sink5.enable=1"}));
    Expect(named.ok(), "the game resolves with an archive's sink switched on: " + named.status().ToString());
    if (named.ok()) {
      const std::string of_the_panorama = Said(asking::CalibratingLaunchNotOpened(*named, Panorama(), configs));
      const std::string of_a_materialization = Said(asking::CalibratingLaunchNotOpened(*named, materializes, configs));
      Expect(
          of_the_panorama.rfind("a sink or a source that a setting of the launch's own names: ", 0) == 0,
          "the panorama's line whose option switches an archive's sink on is refused for it: " + of_the_panorama);
      Expect(
          of_a_materialization == "nothing",
          "a materialization's line is not, its shaping writes the sinks: " + of_a_materialization);
    }
  }

  // The control points' selection is a key of the closed table for a line that solves (unit 30e). A
  // materialization's line solves nothing and stays refused the key, by name and with the line to write.
  {
    const auto selecting = amd::ResolveProgramLaunch(Launch("game", {"stitching.control_point_selection=legacy"}));
    Expect(selecting.ok(), "the game resolves with the selection named: " + selecting.status().ToString());
    if (selecting.ok()) {
      const auto asked = [&](const amd::CalibratingLine& line) {
        return Said(asking::OfALaunch(*selecting, "CalibratingLaunchNotOpened", [&] {
          return amd::CalibratingLaunchNotOpened(*selecting, line, configs, /*calibrates=*/true);
        }));
      };
      Expect(
          asked(materializes) ==
              "calibrating: the launch's options or overlay name stitching.control_point_selection, how a solve "
              "selects its control points, and a line that only retains a frame plan's frames solves nothing: the "
              "line without the key retains them",
          "a materialization's line that names the selection: " + asked(materializes));
      Expect(
          asked(Panorama()).find("stitching.control_point_selection") == std::string::npos,
          "the panorama's line that calibrates names it by the table: " + asked(Panorama()));
    }
  }
  // The main window's settings that are no calibration's stand in a table of their own, for the lines that
  // window writes (unit 30i). A materialization's line is none of them: the tone by its word is a key outside
  // its table, and the panorama's line that calibrates may name it.
  {
    const auto toned = amd::ResolveProgramLaunch(Launch("game", {"video_out.tone.exposure=0.5"}));
    Expect(toned.ok(), "the game resolves with the tone named: " + toned.status().ToString());
    if (toned.ok()) {
      const auto asked = [&](const amd::CalibratingLine& line) {
        return Said(asking::OfALaunch(*toned, "CalibratingLaunchNotOpened", [&] {
          return amd::CalibratingLaunchNotOpened(*toned, line, configs, /*calibrates=*/true);
        }));
      };
      Expect(
          asked(materializes) ==
              "calibrating: the launch's options or overlay name video_out.tone.exposure, and a launch that "
              "calibrates game names only the settings its table opens (kOpenCalibrationSettings)",
          "a materialization's line that names a setting of the window's table: " + asked(materializes));
      Expect(
          asked(Panorama()).find("video_out.tone.exposure") == std::string::npos,
          "the panorama's line that calibrates names it by the window's table: " + asked(Panorama()));
    }
  }

  // A SAVED FRAME PLAN on a launch the start-up sees solve: a line that solves is asked the stitcher's own
  // preconditions for it (unit 30e), and a materialization's line, which retains the plan's frames and solves
  // nothing, is not. The plan's count and reference stay asked of it.
  amd::SeenCalibration solves, renamed;
  solves.solves = true;
  solves.why = "the calibration is pending under its owner and its files are not yet removed (stage input)";
  renamed.another_reference = true;
  const auto later =
      [&](std::vector<std::string> options, const amd::CalibratingLine& line, const amd::SeenCalibration& seen) {
        auto planned = amd::ResolveProgramLaunch(Launch("game", options));
        if (!planned.ok())
          return "unresolved: " + planned.status().ToString();
        YAML::Node plan = planned->saved["stitching"]["calibration_frame_selection"];
        plan["selected"] = YAML::Node(YAML::NodeType::Sequence);
        for (int pair = 0; pair < 2; ++pair)
          plan["selected"].push_back("a pair");
        return Said(amd::CalibrationOfALaterPart(*planned, line, seen, false));
      };
  const std::string plans =
      "calibrating a game that saves a frame plan: game saves the frame pairs its calibration is solved from "
      "(stitching.calibration_frame_selection), and ";
  const std::string own_two = "pipeline.hmstitcher.calibration-frame-count=2";
  // The panorama's line that solves is asked the stitcher's own preconditions (unit 30e); this plan's two
  // entries are no pairs, so the library's reader of a plan refuses it.
  Expect(
      later({own_two}, Panorama(), solves)
              .rfind("a solve from a saved frame plan that the stitcher refuses where it starts: game: ", 0) == 0,
      "the panorama's line that solves, on a game with a plan that does not read: " +
          later({own_two}, Panorama(), solves));
  Expect(
      later({own_two}, materializes, solves) == "nothing",
      "a materialization's line of the same game, with the plan's count: " + later({own_two}, materializes, solves));
  Expect(
      later({}, materializes, solves) == "nothing",
      "and with no count of the line's: " + later({}, materializes, solves));
  Expect(
      later({"pipeline.hmstitcher.calibration-frame-count=3"}, materializes, solves) ==
          plans +
              "the line names 3 frame pairs (pipeline.hmstitcher.calibration-frame-count) and the plan holds 2; "
              "for another count the application's configurator removes the plan",
      "a materialization's line with another count than the plan's stays refused: " +
          later({"pipeline.hmstitcher.calibration-frame-count=3"}, materializes, solves));
  Expect(
      later({own_two}, materializes, renamed) ==
          std::string("a launch the application's configurator refuses: ") + amd::kPlanFixesTheReference,
      "and so does one whose reference is another time: " + later({own_two}, materializes, renamed));
  // What the game saves beside a plan for a solve stays refused for a materialization too: its frames are
  // retained already.
  {
    auto kept = amd::ResolveProgramLaunch(Launch("game", {own_two}));
    Expect(kept.ok(), "the game resolves: " + kept.status().ToString());
    if (kept.ok()) {
      kept->saved["stitching"]["calibration_frame_inputs_fingerprint"] = std::string(64, 'a');
      const std::string said = Said(amd::CalibrationOfALaterPart(*kept, materializes, solves, false));
      Expect(
          said.rfind("calibrating a game that saves the fingerprint of its frame inputs: ", 0) == 0,
          "a materialization of a game whose frames are retained already: " + said);
    }
  }
}

// The reference a saved calibration's claim is bound to (ReferenceAsConfigured). The application's
// configurator writes the claim's reference over the layers when it loads the game, and reads its
// calibration's reference from what the document then holds. Each row gives the game a claim, the account a
// reference, or both, asks the start-up's reader, then loads the application's own configurator for the same
// game and reads the document that load leaves as the application reads it. The two are one time.
void TheClaimsReference(const fs::path& settings, const fs::path& home, const YAML::Node& saved) {
  const auto write = [&](const YAML::Node& game) { std::ofstream(settings) << game << '\n'; };
  const fs::path account = home / ".hstream" / "hstream.yaml";
  fs::create_directories(account.parent_path());
  const auto bind = [&](const char* claimed, const char* layered) {
    YAML::Node bound = YAML::Clone(saved);
    if (claimed) {
      bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "solve";
      bound["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = claimed;
    }
    write(bound);
    std::error_code gone;
    fs::remove(account, gone);
    if (layered)
      std::ofstream(account) << "stitching: {stitch_frame_time: '" << layered << "'}\n";
  };
  // The start-up's reader, as a time; what it refuses, as words.
  const auto reads = [&](const std::vector<std::string>& options) -> std::string {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    if (!launch.ok())
      return "unresolved: " + launch.status().ToString();
    const auto configured = amd::ReferenceAsConfigured(*launch);
    if (!configured.ok())
      return "unread: " + std::string(configured.status().message());
    const auto reference = amd::calibration::ReferenceTime(*configured);
    return reference.ok() ? std::to_string(*reference) + " ns" : "unread: " + std::string(reference.status().message());
  };
  const std::string beginning = "0 ns";
  const std::string ten_minutes = "600000000000 ns";
  struct Row {
    const char* claimed;
    const char* layered;
    bool beginning;
    const char* what;
  };
  for (const Row& row :
       {Row{"00:00:00", "00:10:00", true, "a claim bound to the beginning under an account that names ten minutes"},
        Row{"00:10:00", nullptr, false, "a claim bound to ten minutes where no layer names a reference"},
        Row{"00:10:00", "00:00:00", false, "a claim bound to ten minutes under an account that names the beginning"},
        Row{"00:00:00", nullptr, true, "a claim bound to the beginning where no layer names a reference"},
        Row{nullptr, "00:10:00", false, "no claim, and an account that names ten minutes"},
        Row{nullptr, nullptr, true, "no claim, and no layer that names a reference"}}) {
    bind(row.claimed, row.layered);
    const std::string ours = reads({});
    Expect(
        ours == (row.beginning ? beginning : ten_minutes),
        std::string(row.what) + ": the start-up reads the reference at " +
            (row.beginning ? "the beginning" : "ten minutes") + ": " + ours);
    // The application's side: the document its configurator has loaded, read as the application reads it
    // (PipelineApp.cpp, configured_stitch_frame_time, which calibration::ReferenceTime is word for word).
    const auto context = Context("game");
    const auto theirs = amd::calibration::ReferenceTime(context->configurator().config());
    Expect(
        theirs.ok() && std::to_string(*theirs) + " ns" == ours,
        std::string(row.what) + ": the document the application's configurator loads holds the same reference: " +
            (theirs.ok() ? std::to_string(*theirs) + " ns" : std::string(theirs.status().message())));
  }
  // The launch's own option stands over the claim: the application applies a line's options behind the
  // game's load (PipelineApp.cpp, apply_config_options behind load_config).
  bind("00:00:00", nullptr);
  Expect(
      reads({"stitching.stitch_frame_time=00:00:05"}) == "5000000000 ns",
      "the launch's own reference over a claim bound to the beginning");
  bind("00:10:00", nullptr);
  Expect(
      reads({"stitching.stitch_frame_time=00:00:00"}) == beginning,
      "the launch's own reference, the beginning, over a claim bound to ten minutes");

  // What the saved calibration binds a launch to reads the same reference (SavedCalibrationBindsAnother). A
  // calibration that is pending under its claim is resumed at the claim's reference, whatever the layers
  // below name: that is the reference the configurator's document holds when the library binds the capture.
  // Each row: the start-up's answer, the reference the application's own load of the game leaves, and the
  // library's answer to a capture at that reference.
  {
    amd::SeenCalibration solves;
    solves.solves = true;
    const auto pending = [&](const char* claimed, const char* layered, const char* own) {
      YAML::Node game = YAML::Clone(saved);
      YAML::Node calibration = game["hstream_ui"]["stitching_calibration"];
      calibration["status"] = "pending";
      calibration["stale_from"] = "input";
      calibration["backend_generation"]["invalidation_id"] = "solve";
      calibration["backend_generation"]["stitch_frame_time"] = claimed;
      if (own)
        game["stitching"]["stitch_frame_time"] = own;
      write(game);
      std::error_code gone;
      fs::remove(account, gone);
      if (layered)
        std::ofstream(account) << "stitching: {stitch_frame_time: '" << layered << "'}\n";
      return game;
    };
    const auto binds = [&]() -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", {}));
      return launch.ok() ? Said(amd::SavedCalibrationBindsAnother(*launch, Program(), solves))
                         : "unresolved: " + launch.status().ToString();
    };
    struct Bound {
      const char* claimed;
      const char* layered;
      int64_t reference_ns;
      const char* what;
    };
    const int64_t ten_minutes = 600 * int64_t{1000000000};
    for (const Bound& row :
         {Bound{"00:00:00", "00:10:00", 0, "pending under a claim bound to the beginning, the account at ten minutes"},
          Bound{"00:10:00", "00:00:00", ten_minutes, "pending under a claim bound to ten minutes, the account at 0"},
          Bound{"00:10:00", nullptr, ten_minutes, "pending under a claim bound to ten minutes, no layer"}}) {
      const YAML::Node game = pending(row.claimed, row.layered, nullptr);
      const std::string said = binds();
      Expect(said == "nothing", std::string(row.what) + ": resumed at the claim's reference: " + said);
      auto context = std::make_shared<HmApp>("game", "", 0);
      const absl::Status loaded = context->load_config();
      Expect(loaded.ok(), std::string(row.what) + ": the application loads the game: " + loaded.ToString());
      if (!loaded.ok())
        continue;
      const auto theirs = amd::calibration::ReferenceTime(context->configurator().config());
      Expect(
          theirs.ok() && *theirs == row.reference_ns,
          std::string(row.what) + ": the document the configurator loads holds the claim's reference: " +
              (theirs.ok() ? std::to_string(*theirs) + " ns" : std::string(theirs.status().message())));
      YAML::Node copy = YAML::Clone(game);
      const absl::Status captured =
          hm::stitching::bind_stitching_capture_reference(copy, "solve", theirs.ok() ? *theirs : -1, 0);
      Expect(captured.ok(), std::string(row.what) + ": and the library binds a capture at it: " + captured.ToString());
      // At the layers' reference, which the configurator's document does not hold, the library would refuse.
      if (row.layered) {
        YAML::Node other = YAML::Clone(game);
        const absl::Status layered =
            hm::stitching::bind_stitching_capture_reference(other, "solve", row.reference_ns == 0 ? ten_minutes : 0, 0);
        Expect(
            layered.message() == "Stitch-frame time differs from the reserved calibration reference",
            std::string(row.what) +
                ": a capture at the account's reference is what the library refuses: " + layered.ToString());
      }
    }
    // The game's own key at another time than its claim's: the application's load of the game ends there, in
    // the checked reader's words, and the start-up says them first.
    pending("00:10:00", nullptr, "00:00:05");
    const std::string torn = binds();
    auto context = std::make_shared<HmApp>("game", "", 0);
    const absl::Status loaded = context->load_config();
    Expect(
        !loaded.ok() &&
            std::string(loaded.message()).find("Stitch-frame time differs from the reserved calibration reference") !=
                std::string::npos,
        "the application does not load a game whose own reference is not its claim's: " + loaded.ToString());
    Expect(
        torn ==
            "a launch the application's configurator refuses: Stitch-frame time differs from the reserved "
            "calibration reference",
        "and the start-up says the reader's words of it: " + torn);
  }
  std::error_code gone;
  fs::remove(account, gone);
  write(saved);
}

int main(int argc, char** argv) {
  if (argc != 10) {
    std::cout << "expected the baseline, the application's file, the camera's, two inference files, the "
                 "application's source, the configurator's, the experiments dialog's and the main window's"
              << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-calibration-launch-" + std::to_string(getpid()));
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

  // A calibrated game as the loader's own test makes one: saved cameras, the alignment's files, the maps'
  // record and a rink mask of the baseline's time, with what a calibration saves of such a mask: the record
  // of the frame it was made from, the stitched output it is of, and the frame it keeps.
  const YAML::Node saved = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 1.25, right: 0}}}\n"
      "rink: {mask_frame: {selection: '-00:00:01', recording_time_ns: 100000000,"
      " sources: [{video: left.mp4, seconds: 0.1}, {video: right.mp4, seconds: 0.1}], input_id: " +
      std::string(kKeptFrame) +
      "},"
      " stitched_output_generation: the fixture's output,"
      " scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}\n"
      "hstream_ui: {stitching_calibration: {status: complete, rink_mask_status: complete, invalidation_id: solve}}\n");
  for (const auto& name : hm::stitching::required_stitch_artifact_names())
    std::ofstream(state / name) << "metadata-only fixture";
  std::ofstream(state / "seam_file.png") << "seam";
  std::ofstream(state / hm::stitching::kStitchCanvasProvenanceArtifact)
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\n";
  std::ofstream(state / "rink_mask_0.png") << "a mask";
  KeepAFrame(state, kKeptFrame);
  std::ofstream(settings) << saved << '\n';

  TheTable();
  TheRules();
  TheSources();
  TheTracker();
  TheLaunchersChecks(settings, saved);
  TheSight(settings, state, home, saved);
  TheLayersBelowTheLine(settings, state, home, saved);
  TheTurn(settings, configs, saved);
  TheSavedOutput(settings, state, saved);
  ThePlansAndThePrompts(settings, saved);
  TheSavedSolveInputs(settings, games / "game", saved);
  TheDesktopsLines(settings, saved);
  ThePanoramasRecording(settings, saved);
  TheChoices(settings, state, saved);
  TheBenchmarksRule(configs);
  TheMatchersModel(home, root);
  TheCounts(settings, saved);
  TheBindings(settings, games / "game", saved);
  TheFrames(settings, games / "game", saved);
  TheFramesAsFarAsNeeded(settings, games / "game", saved);
  TheApplicationsStatements(argv[6]);
  TheOtherStatements(argv[7], argv[8], argv[9]);
  TheTools(root);
  TheSides(configs, root);
  TheShapes(configs);
  TheScansLine(configs);
  TheMaterializationsLine(configs);
  // Last: a context's configurator is loaded here, which the readings above do without.
  TheShaping(configs);
  TheClaimsReference(settings, home, saved);

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
