// What the AMD start-up reads of a launch that may calibrate, before the application claims its game
// (CalibrationLaunch.h): the table of what such a line may name, the pipelines the launch can make as the
// application shapes them, the sides' rules asked of those, and the AMD launcher's checks before its drop.
// Nothing here writes anything. One question opens a recording, to read its chapters' headers: where a
// calibration's frames are (CalibrationFrameOutsideRecording). It reads a chapter's length with the
// application's own reader (RecordingLength.h, unit 30j: as many chapters as its places need, from each
// camera's first on), which is OpenCV's capture with no backend named: no plugin is loaded while OpenCV's
// FFmpeg opens a chapter, and for one it does not open OpenCV tries its other backends, of which the
// system's build has GStreamer's, in this process and before the claim.
// docs/gpu-backend-one-application-plan.md, units 30a, 30c and 30j.
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/strings/str_format.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/media/CutFrameOffset.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramBlendSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
#include "src/apps/hstream-cli/DetectionBenchmark.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/PromptLaunch.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLength.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RinkFramingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardLaunch.h"
#include "src/apps/hstream-cli/amd_sides/StitchPrecision.h"
#include "src/apps/hstream-cli/amd_sides/ViewEditLaunch.h"
#include "src/apps/hstream-cli/amd_sides/WindowCalibration.h"

namespace hm::application::amd {
namespace {

constexpr char kSourcesBuilder[] = "create_multi_source_bin";
constexpr char kTrackerBuilder[] = "create_tracking_bin";
// The stitched archive among a line's sinks, by its word.
constexpr char kStitchedArchive[] = "ENCODE_STITCHED_FILE";
// The three lines of the closed table that an exported job's line names (unit 31j), whose values are read
// as far as the application would end a launch for them (CalibrationValueDoesNotRead).
constexpr std::string_view kOfAJobsLine[] = {
    "pipeline.hmaudio.enable",
    "pipeline.sink5.interpolation-method",
    "pipeline.sink5.bitrate"};

// Whether `text` begins with `with`. A key of a map that is no scalar has no text, and begins with nothing.
bool Begins(std::string_view text, std::string_view with) {
  return text.substr(0, with.size()) == with;
}

// Whether one of the game's mapping files is there, by the stitching library's own list of a generation's
// files: the six whose names begin with `mapping_`. The configurator's canvas check asks for a new
// generation, and drops the saved output for it, only while one of them exists.
bool AMappingFileIsLeft(const std::filesystem::path& game) {
  const std::filesystem::path state = hm::game_storage::StateDirectory(game);
  for (const std::string& name : hm::stitching::required_stitch_artifact_names()) {
    std::error_code failed;
    if (Begins(name, "mapping_") && std::filesystem::exists(state / name, failed) && !failed)
      return true;
  }
  return false;
}

// Whether `path` is the key `root` or a key below it.
bool IsOrBelow(std::string_view path, std::string_view root) {
  return Begins(path, root) && (path.size() == root.size() || path[root.size()] == '.');
}

// Whether a section's switch is on, as model preparation reads one (Models.cpp): 0 and 1, or a YAML
// boolean; nothing is off; a switch that is neither counts as on, and so does 1, which is no YAML boolean.
bool On(const YAML::Node& flag) {
  if (!flag || flag.IsNull())
    return false;
  if (flag.Scalar() == "0")
    return false;
  try {
    return flag.as<bool>();
  } catch (...) {
    return true;
  }
}

// The rank of the leaves a launch names itself, by its options and its overlay (hm::config::RecordLeafRanks).
constexpr int kLaunchRank = 3;

// The control points' selection, a key of the closed table that a materialization's line does not name.
constexpr char kControlPointSelection[] = "stitching.control_point_selection";

// Whether the launch's own leaves name the setting at `path`.
bool TheLaunchNames(const hm::config::ProgramConfiguration& launch, const std::string& path) {
  const auto rank = launch.ranks.find(path);
  return rank != launch.ranks.end() && rank->second >= kLaunchRank;
}

// The pipeline of a benchmark's line as the application leaves it once everything of the launch is applied,
// as far as its sinks and its timer go: a copy of `pipeline` shaped by the stitching benchmark's function
// (hm::pipeline_internal::configure_stitching_benchmark_pipeline, which the detection benchmark's calls
// whole, after the line's options). What that function sets, no setting of the launch has a say in. With
// `scan`, the same of a player scan's line (unit 31f), by the application's function for a scan
// (configure_stitching_player_scan_pipeline).
YAML::Node AsTheBenchmarkShapes(const YAML::Node& pipeline, bool scan = false) {
  YAML::Node shaped = YAML::Clone(pipeline);
  if (scan)
    hm::pipeline_internal::configure_stitching_player_scan_pipeline(shaped);
  else
    hm::pipeline_internal::configure_stitching_benchmark_pipeline(shaped);
  return shaped;
}

// Whether that shaping leaves the pipeline's sinks its own, whatever the launch's settings say of one: every
// `sink*` section off but `sink0`, which is on and discards.
bool BenchmarkSwitchesItsSinks(const YAML::Node& pipeline, bool scan = false) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return false;
  const YAML::Node shaped = AsTheBenchmarkShapes(pipeline, scan);
  bool discards = false;
  for (const auto& entry : shaped) {
    const std::string& name = entry.first.Scalar();
    const YAML::Node section = entry.second;
    if (!Begins(name, "sink") || !section.IsMap())
      continue;
    const bool on = On(section["enable"]);
    if (name == "sink0")
      discards = on && hm::get_node_value(section, "type", 0) == static_cast<int>(NV_DS_SINK_FAKE);
    else if (on)
      return false;
  }
  return discards;
}

// Switches the `prefix` sections of a pipeline on where their `type` is one of `types` and off where it is
// another, as Configurator::enable_sections does for a line's sources and sinks: a section without a type
// is left as it is, and so is every section where the line names no type.
void EnableByType(YAML::Node pipeline, const std::string& prefix, const std::set<int>& types) {
  if (types.empty())
    return;
  for (auto entry : pipeline) {
    if (!Begins(entry.first.Scalar(), prefix))
      continue;
    YAML::Node section = entry.second;
    constexpr int kNone = std::numeric_limits<int>::max();
    const int type = hm::get_node_value(section, "type", kNone);
    if (type == kNone)
      continue;
    section["enable"] = types.count(type) ? "1" : "0";
  }
}

// A key of a source's section as the application's parser of that section finds its setting: by the
// name as it is written, or with its dashes as underscores (hm::utils::set_config_from_yaml).
bool Names(std::string key, std::string_view setting) {
  std::replace(key.begin(), key.end(), '-', '_');
  return key == setting;
}

// A value as the application's parsers read a number: converted, or left as it was where it is none.
template <typename Number>
void Read(const YAML::Node& value, Number* target) {
  try {
    *target = value.as<Number>();
  } catch (const std::exception&) {
  }
}

// The words a side's status is said in by the start-up.
std::string Said(const absl::Status& status) {
  return std::string(status.message());
}

} // namespace

bool CalibratingLineMayName(const std::string& path) {
  return PlaybackMayName(path) ||
      std::any_of(
             std::begin(kOpenCalibrationSettings), std::end(kOpenCalibrationSettings), [&](const OpenSetting& open) {
               return IsOrBelow(path, open.key);
             });
}

std::optional<std::string> CalibratingLineNamesMore(const ProgramLaunch& launch) {
  // The leaves of the launch's own rank, as LaunchNamesTheCalibration reads them.
  for (const auto& [path, rank] : launch.configuration.ranks) {
    if (rank >= kLaunchRank && !CalibratingLineMayName(path))
      return "calibrating: the launch's options or overlay name " + path +
          ", a setting the stitching's calibration of " + launch.game.filename().string() +
          " is made from, and a line that may calibrate names only those its table opens";
  }
  return std::nullopt;
}

std::optional<std::string> StitchingBenchmarkOverridesTheCalibration(const ProgramLaunch& launch) {
  // The leaves of the launch's own rank, in their order, as the configurator's loop reads them.
  for (const auto& [path, rank] : launch.configuration.ranks) {
    if (rank < kLaunchRank || !hm::config::NamesCalibrationSetting(path))
      continue;
    if (std::any_of(
            std::begin(kStitchingBenchmarkVaries), std::end(kStitchingBenchmarkVaries), [&](const char* varied) {
              return path == varied;
            }))
      continue;
    return "a launch the application's configurator refuses: " + std::string(kStitchingBenchmarkOverrides) + path;
  }
  return std::nullopt;
}

bool CalibrationMayName(const std::string& path) {
  return std::any_of(
      std::begin(kOpenCalibrationSettings), std::end(kOpenCalibrationSettings), [&](const OpenSetting& open) {
        return path == open.key;
      });
}

std::optional<std::string> CalibrationNamesOutsideItsTable(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool turns_alone) {
  // The desktop's main window's settings that are no calibration's stand in a table of their own
  // (WindowCalibration.h), for the lines that window writes: Program's and the panorama's where they
  // calibrate, the same where they only turn the saved output (Stitching Calibration mode with the Rotation
  // control moved; unit 30n), and the recipe the window saves for an exported job (units 31j and 30n). A line
  // that only retains a frame plan's frames is no line of the window's, and names the closed table's keys
  // alone.
  const bool windows = !line.materializes;
  // A line of the window's has two tables, and the refusal names both.
  const char* tables = windows ? " names only the settings its two tables open (kOpenCalibrationSettings, "
                                 "kWindowCalibrationSettings)"
                               : " names only the settings its table opens (kOpenCalibrationSettings)";
  for (const auto& [path, rank] : launch.configuration.ranks) {
    if (rank < kLaunchRank || CalibrationMayName(path) ||
        (windows && WindowCalibrationMayName(path, !line.calibration_only)))
      continue;
    if (turns_alone)
      return "turning the stitched output: the launch's options or overlay name " + path +
          ", and a launch that turns the saved output of " + launch.game.filename().string() + tables;
    return "calibrating: the launch's options or overlay name " + path + ", and a launch that calibrates " +
        launch.game.filename().string() + tables;
  }
  return std::nullopt;
}

std::optional<std::string> DesktopConstantIsAnother(const ProgramLaunch& launch, bool calibrates) {
  try {
    for (const ConstantSetting& constant : kDesktopConstants) {
      // On a line that plays the mux's five are settings outside the calibration's, named as any such one is.
      if (!calibrates && std::string_view(constant.key) != "pipeline.hmstitcher.show")
        continue;
      if (!TheLaunchNames(launch.configuration, constant.key))
        continue;
      const auto value = get_node(launch.configuration.values, constant.key);
      if (value && value->IsDefined() && value->IsScalar() && value->Scalar() == constant.value)
        continue;
      return "a constant of the desktop's lines at another value: the launch's options or overlay name " +
          std::string(constant.key) +
          (value && value->IsDefined() && value->IsScalar() ? " at " + value->Scalar() : " with no one value") +
          ", and a line names it at " + constant.value + " alone";
    }
  } catch (const std::exception& error) {
    return std::string("a launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> CalibrationValueDoesNotRead(const ProgramLaunch& launch, const CalibratingLine& line) {
  const auto unread = [](const std::string& what) { return "calibrating with a setting that does not read: " + what; };
  try {
    // As the configurator resolves the launch; the launcher's two resolvers below read the launcher's.
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    const YAML::Node& document = resolved.values;
    // Each key of the table holds one value: a map or a list there is nothing a reader takes, and the
    // application's parser of a section reads a text with no handler. Of the exported job's three (unit 31j)
    // that is asked here where the launch's own options or overlay name the key, and of a lower layer below,
    // as far as the application would end a launch for it: a value of a lower layer that the application's
    // parser takes or passes over refuses no launch.
    for (const OpenSetting& open : kOpenCalibrationSettings) {
      if (std::find(std::begin(kOfAJobsLine), std::end(kOfAJobsLine), std::string_view(open.key)) !=
              std::end(kOfAJobsLine) &&
          !TheLaunchNames(launch.configuration, open.key))
        continue;
      const auto value = get_node(document, open.key);
      if (value && value->IsDefined() && (value->IsMap() || value->IsSequence()))
        return unread(
            std::string(open.key) + " is " + (value->IsMap() ? "a map" : "a list") +
            " where the application reads one value");
    }
    // The calibration's choices, the matcher and the filtering among them: the stitching library's own
    // preparation of them, which the configurator calls once the game is written, here on copies.
    {
      YAML::Node effective = YAML::Clone(document), game = YAML::Clone(launch.saved);
      const bool restored = hm::stitching::RestoreCalibrationBackendChoices(game);
      const auto prepared = hm::stitching::PrepareCalibrationBackendChoices(
          effective, launch.lower, game, launch.saved, resolved.ranks, restored, /*reserve_generation=*/false);
      if (!prepared.ok())
        return unread(std::string(prepared.status().message()));
    }
    // The reference the settings resolve, where the line names none: the line's own is the launch's then,
    // and the start-up has read it.
    if (!line.reference) {
      if (const auto reference = hm::stitching::private_stitch_frame_time(document); !reference.ok()) {
        // For a text that is no time the reader passes on the words of the grammar it shares with the
        // mask's time, which name that time: the key is said before them.
        static constexpr std::string_view kKey = "stitching.stitch_frame_time";
        const std::string words(reference.status().message());
        return unread(words.find(kKey) != std::string::npos ? words : std::string(kKey) + ": " + words);
      }
      // The application reads the key a second time once the game is written, with its strict reader, which
      // takes `[-]HH:MM:SS` with an optional `.mmm` and nothing else (PipelineApp.cpp,
      // configured_stitch_frame_time; the record's side has that read word for word). `5` is five seconds to
      // the first reader and no time to this one.
      if (const auto strict = calibration::ReferenceTime(document); !strict.ok())
        return unread(std::string(strict.status().message()));
    }
    // The count, as the application reads it and as the AMD launcher resolves the stitcher's own key.
    if (const auto count = hm::stitching::saved_or_environment_stitching_calibration_frame_count(document); !count.ok())
      return unread(std::string(count.status().message()));
    if (const auto count = hm::program::ResolveCalibrationFrameCount(launch.configuration); !count.ok())
      return unread(std::string(count.status().message()));
    // The canvas width and the mask's time.
    if (const auto width = hm::program::ResolveCalibrationMaxWidth(launch.configuration); !width.ok())
      return unread(std::string(width.status().message()));
    if (const auto time = hm::stitching::read_rink_mask_frame_time(document); !time.ok())
      return unread(std::string(time.status().message()));
    // The three switches, as the configurator and the launcher's resolvers read one: 0, 1 or a boolean.
    for (const char* key :
         {"telemetry.enabled", "pipeline.hmplaycropper.show-scoreboard", "hstream_ui.job.capture_telemetry"}) {
      const auto value = get_node(document, key);
      if (!value || !value->IsDefined() || value->IsNull())
        continue;
      bool reads = value->IsScalar() && (value->Scalar() == "0" || value->Scalar() == "1");
      if (!reads) {
        try {
          (void)value->as<bool>();
          reads = true;
        } catch (const YAML::Exception&) {
        }
      }
      if (!reads)
        return unread(std::string(key) + " is no switch: it reads as 0, 1 or a boolean");
    }
    // The switch of the recorded sound (unit 31j), where the launch's own options or overlay name it: 0 and
    // 1, which the exporter and the desktop write, are what the two programs read alike. The application's
    // parser of the audio's section reads a whole number, and says and passes over anything else, a map or a
    // list too, so no value ends a launch behind a write; the launcher's resolver reads 0, 1 or a boolean. A
    // lower layer's value is therefore asked nothing here: a launch that calibrates over a game's or an
    // account's boolean goes on, as it did before the key was a line of the table.
    if (TheLaunchNames(launch.configuration, "pipeline.hmaudio.enable")) {
      if (const auto value = get_node(document, "pipeline.hmaudio.enable"); value && value->IsDefined() &&
          !value->IsNull() && !(value->IsScalar() && (value->Scalar() == "0" || value->Scalar() == "1")))
        return unread("pipeline.hmaudio.enable is no switch of the recorded sound: it reads as 0 or 1");
    }
    // The stitched archive's filter and bitrate (unit 31j), where that archive is among the line's sinks. The
    // application's parser of a sink's section reads no key of a sink that is switched off, and of one that is
    // on it reads these two once the game is written (deepstream_sink_yaml.cpp, parse_sink_yaml): the filter by
    // its name, with the application's own function for it, and it ends the parse for a text that is no
    // filter's; the bitrate as a whole number (`as<gint>()`, which throws for a text and for a number no int
    // holds). A bitrate that a layer names is the archive's own: the configurator takes it for explicit and
    // leaves the cameras' bits a pixel out (configurator.cpp, `native_bitrate_is_fixed`), and the sinks' side
    // then refuses one that is not above nought (ArchiveSettings.cpp). The structural file names neither key.
    // Both are asked of the launch's merged value, whichever layer names it: the parser ends the launch for a
    // lower layer's as for the line's own. Where the stitched archive is not among the line's sinks neither
    // is read by anybody, and neither is asked.
    if (line.sinks.count(kStitchedArchive) != 0) {
      for (const char* key : {"pipeline.sink5.interpolation-method", "pipeline.sink5.bitrate"})
        if (const auto value = get_node(document, key);
            value && value->IsDefined() && (value->IsMap() || value->IsSequence()))
          return unread(
              std::string(key) + " is " + (value->IsMap() ? "a map" : "a list") +
              " where the application reads one value");
      if (const auto value = get_node(document, "pipeline.sink5.interpolation-method"); value && value->IsDefined() &&
          !value->IsNull() && !hm::interpolation_method_from_string(value->as<std::string>()))
        return unread(
            "pipeline.sink5.interpolation-method is no filter's name (" + value->as<std::string>() +
            "): the application reads default, nearest, bilinear, algo1 to algo4, cubic or bicubic, super, lanczos, "
            "nicest, or 0 to 6");
      if (const auto value = get_node(document, "pipeline.sink5.bitrate");
          value && value->IsDefined() && !value->IsNull()) {
        std::optional<int> bits;
        try {
          bits = value->as<int>();
        } catch (const YAML::Exception&) {
        }
        if (!bits || *bits <= 0)
          return unread(
              "pipeline.sink5.bitrate is no bitrate of the stitched archive (" + value->as<std::string>() +
              "): the application reads a whole number above nought that an int holds");
      }
    }
    // The rotation, by the two keys its option writes: the launcher's resolver reads each value as the
    // configurator's own reader does, one finite number, but for an option's text that is one of YAML's
    // nulls, which is nothing to the resolver and a text that is no number to the configurator.
    if (const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration); !rotation.ok())
      return unread(std::string(rotation.status().message()));
    if (const auto text = turned::RotationOptionIsNoNumber(launch))
      return unread(*text);
    // The blend, as the configurator maps it: the launcher's resolver over the launch's saved layers and its
    // own, and the mode it gives as the live stitcher takes one.
    if (launch.configuration.layers.size() >= 3) {
      const auto blend = hm::program::ResolveProgramBlendSettings(
          {launch.configuration.layers[0], launch.configuration.layers[1], launch.configuration.layers[2]},
          launch.configuration.values,
          launch.configuration.ranks);
      if (!blend.ok())
        return unread(std::string(blend.status().message()));
      if (const auto mode = hm::stitching::ParseBlendMode(blend->settings.mode); !mode.ok())
        return unread(std::string(mode.status().message()));
    }
  } catch (const std::exception& error) {
    return unread(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> ShowSwitchesAnotherSink(const ProgramLaunch& launch) {
  try {
    const YAML::Node pipeline = launch.configuration.values["pipeline"];
    if (!pipeline.IsDefined() || !pipeline.IsMap())
      return std::nullopt;
    for (const auto& entry : pipeline) {
      const std::string& section = entry.first.Scalar();
      const YAML::Node sink = entry.second;
      if (!Begins(section, "sink") || !sink.IsMap())
        continue;
      // A section's type as the configurator reads it there: a number, nought where it has none.
      if (hm::get_node_value(sink, "type", 0) == hm::sink_schema::kRenderDrm)
        return "a sink that --show would switch on: pipeline." + section +
            " is a render sink of the type the line's RENDER does not name, and the application's --show switches "
            "on every section of a render type";
    }
  } catch (const std::exception& error) {
    return std::string("a launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> LineOptionsNameOneSettingTwice(const ProgramLaunch& launch) {
  for (auto one = launch.option_settings.begin(); one != launch.option_settings.end(); ++one) {
    // A key of dots alone sets nothing, in either program.
    if (one->second.empty())
      continue;
    for (auto other = std::next(one); other != launch.option_settings.end(); ++other) {
      if (other->second.empty())
        continue;
      if (IsOrBelow(one->second, other->second) || IsOrBelow(other->second, one->second))
        return "options that the two programs apply in two orders: the line's options name " + one->first + " and " +
            other->first +
            ", of which one is the other's setting or a setting below it; the AMD launcher applies "
            "a line's option groups in the line's order and the application applies every option "
            "in the order of its key, so the two would not read one document";
    }
  }
  return std::nullopt;
}

std::optional<std::string> LineNamesItsSinksOrSources(const ProgramLaunch& launch, bool benchmark, bool scan) {
  const auto refusal = [](const std::string& path, bool by_option, const char* why) {
    return "a sink or a source that a setting of the launch's own names: the launch's " +
        std::string(by_option ? "options name " : "overlay names ") + path +
        ", and a line's sinks and sources are named by --enable-sinks and --enable-sources alone (" + why + ")";
  };
  static constexpr std::string_view kPipeline = "pipeline.";
  try {
    // A benchmark's sinks are the application's own to switch, after everything of the launch:
    // asked of the launch's document as the application's function leaves it. A leaf is the options' where
    // it is, or stands below, a leaf of the options' own layer (ProgramLaunch::option_keys, the settings the
    // options are and not the keys as written); else it is the overlay's.
    const bool own_sinks =
        (benchmark || scan) && BenchmarkSwitchesItsSinks(launch.configuration.values["pipeline"], scan);
    for (const auto& [path, rank] : launch.configuration.ranks) {
      if (rank < kLaunchRank || !Begins(path, kPipeline))
        continue;
      const size_t dot = path.find('.', kPipeline.size());
      if (dot == std::string::npos)
        continue;
      const std::string section = path.substr(kPipeline.size(), dot - kPipeline.size());
      // The section's own key that the leaf is, or is below.
      const std::string key = path.substr(dot + 1, path.find('.', dot + 1) - dot - 1);
      const bool by_option =
          std::any_of(launch.option_keys.begin(), launch.option_keys.end(), [&](const std::string& option) {
            return IsOrBelow(path, option);
          });
      if (section == "application" && Names(key, "use_nvmultiurisrcbin"))
        return refusal(path, by_option, "the setting brings sources of another kind than the recorded cameras");
      const bool source = Begins(section, "source");
      if (!source && !Begins(section, "sink"))
        continue;
      if (source && key == "csv-file-path")
        return refusal(path, by_option, "the setting brings sources from a list of its own");
      // On a benchmark's line a sink's switch and type are the shaping function's, which sets
      // them after everything of the launch. Nothing else of a sink is: its own file is loaded before.
      const bool shaped = !source && own_sinks && (key == "enable" || key == "type");
      if (shaped)
        continue;
      if (by_option) {
        if (key == "enable" || key == "type")
          return refusal(
              path,
              true,
              "the application applies an option after it has switched those sections by the two, so the "
              "section would be as the option says");
        continue;
      }
      if (key == "type")
        return refusal(
            path,
            false,
            "the application switches the sections by their types once the overlay is applied, so the line's "
            "two options would switch other sections");
      if (Names(key, "config_file"))
        return refusal(
            path,
            false,
            "the application loads a section's own file once the sections are switched, and it brings sections "
            "of its own");
      if (key == "enable") {
        const auto type = get_node(launch.configuration.values, std::string(kPipeline) + section + ".type");
        if (!type || !type->IsDefined() || type->IsNull())
          return refusal(
              path,
              false,
              "the section has no type, so the line's two options do not switch it and the overlay's switch "
              "stands");
      }
    }
  } catch (const std::exception& error) {
    return "a launch whose settings do not resolve: " + std::string(error.what());
  }
  return std::nullopt;
}

absl::StatusOr<std::vector<LaunchPipeline>> PipelinesOf(const YAML::Node& document, const CalibratingLine& line) {
  try {
    const YAML::Node resolved = document["pipeline"];
    if (!resolved.IsDefined() || !resolved.IsMap())
      return absl::InvalidArgumentError("The launch's settings hold no pipeline");
    std::set<int> sinks;
    for (const std::string& name : line.sinks) {
      const auto type = hm::sink_type_from_string(name);
      if (!type)
        return absl::InvalidArgumentError("The line's sink " + name + " is no sink type's name");
      sinks.insert(static_cast<int>(*type));
    }
    std::vector<LaunchPipeline> pipelines;
    YAML::Node own = YAML::Clone(resolved);
    EnableByType(own, "source", {static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE)});
    EnableByType(own, "sink", sinks);
    if (own["hmstitcher"].IsMap())
      own["hmstitcher"]["enable"] = 1;
    if (line.calibration_only) {
      if (line.benchmark && line.detection)
        hm::pipeline_internal::configure_detection_benchmark_pipeline(own);
      else if (line.benchmark)
        hm::pipeline_internal::configure_stitching_benchmark_pipeline(own);
      else
        hm::pipeline_internal::configure_stitching_calibration_pipeline(own, line.with_mask);
      // A materialization's line (unit 31f): the application shapes the panorama's stage further, with its
      // own function for a materialization, after everything of the launch.
      if (line.materializes)
        hm::pipeline_internal::configure_selected_frame_materialization_pipeline(own);
    }
    // A player scan's line (unit 31f): the panorama's stage with the detector on every picture and the saved
    // mask required, by the application's own function for a scan.
    if (line.scan)
      hm::pipeline_internal::configure_stitching_player_scan_pipeline(own);
    // A recording's replay is Program's line's, and the application shapes the graph for it once it has
    // opened the recording: the detector off, and the tracker too where the recording's tracks are replayed.
    // A scan's line replays none: it runs the detector itself.
    bool tracks_a_recording = false;
    if (!line.calibration_only && !line.scan) {
      const auto replay = hm::recording::ReadReplaySelection(document);
      if (replay.ok() && replay->mode != hm::recording::ReplayMode::kOff) {
        own["primary-gie"]["enable"] = 0;
        if (replay->mode == hm::recording::ReplayMode::kTracks)
          own["tracker"]["enable"] = 0;
        else
          tracks_a_recording = true;
      }
    }
    pipelines.push_back({"the launch's own graph", own, tracks_a_recording});
    // A scan makes no mask, and so no pass of one.
    if (line.MakesMask() && !line.scan) {
      const auto time = hm::stitching::read_rink_mask_frame_time(document);
      if (!time.ok())
        return time.status();
      if (*time != "auto") {
        YAML::Node pass = YAML::Clone(own);
        hm::pipeline_internal::configure_rink_mask_preparation_pipeline(pass, true);
        pipelines.push_back({"a pass of a mask of a selected time", pass});
      }
    }
    return pipelines;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("The launch's pipeline does not read: ") + error.what());
  }
}

absl::StatusOr<std::vector<LaunchPipeline>> PipelinesOf(const ProgramLaunch& launch, const CalibratingLine& line) {
  return PipelinesOf(launch.Restored().values, line);
}

absl::Status SourceCountRefused(unsigned count) {
  if (count != 2)
    return Unsupported(kSourcesBuilder, ("a launch of " + std::to_string(count) + " sources").c_str());
  return absl::OkStatus();
}

absl::Status SourceRefused(const NvDsSourceConfig& source) {
  if (source.loop || source.uri_list_loop)
    return Unsupported(kSourcesBuilder, "a recording that plays in a loop");
  if (source.live_source)
    return Unsupported(kSourcesBuilder, "a live source");
  if (source.smart_record)
    return Unsupported(kSourcesBuilder, "smart recording");
  if (source.dewarper_config.enable)
    return Unsupported(kSourcesBuilder, "a dewarper");
  if (source.camera_input_flip != 0 && source.camera_input_flip != 2 && source.camera_input_flip != 4 &&
      source.camera_input_flip != 6)
    return Unsupported(
        kSourcesBuilder,
        ("the camera correction " + std::to_string(source.camera_input_flip) + " of a source").c_str());
  return absl::OkStatus();
}

absl::Status TrackerRefused(const NvDsTrackerConfig& tracker) {
  if (tracker.reid_enable)
    return Unsupported(kTrackerBuilder, "appearance reassociation (reid-enable)");
  if (tracker.input_tensor_meta)
    return Unsupported(kTrackerBuilder, "a tracker that is handed its input as a tensor (input-tensor-meta)");
  if (tracker.sub_batches && *tracker.sub_batches)
    return Unsupported(kTrackerBuilder, "tracking in sub-batches (sub-batches)");
  return absl::OkStatus();
}

absl::Status SourcesRefusedIn(const YAML::Node& pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return absl::OkStatus();
  // The places the application's parser fills (parse_config_yaml): a source's section is read into the
  // place after the last enabled one, and that place is the next section's too where this one is off.
  // A section that is no map names nothing, and neither does a key of one that is no scalar.
  std::vector<NvDsSourceConfig> places(1);
  for (const auto& entry : pipeline) {
    if (!Begins(entry.first.Scalar(), "source") || !entry.second.IsMap())
      continue;
    NvDsSourceConfig& place = places.back();
    for (const auto& item : entry.second) {
      const std::string& key = item.first.Scalar();
      if (Names(key, "enable"))
        Read(item.second, &place.enable);
      else if (Names(key, "uri_list_loop"))
        Read(item.second, &place.uri_list_loop);
      else if (Names(key, "smart_record"))
        Read(item.second, &place.smart_record);
      else if (Names(key, "camera_input_flip"))
        Read(item.second, &place.camera_input_flip);
    }
    if (place.enable)
      places.emplace_back();
  }
  const unsigned count = static_cast<unsigned>(places.size() - 1);
  // `dewarperN` is read into the Nth place, whatever is there. N is what the application's parser makes of
  // the name's rest (std::stoi: the number it begins with). A rest that begins with none ends the
  // application's parse, which is not a side's to say: nothing is read of such a section here. A number
  // below nought is no place: as an unsigned one it is past every place. The place after the last enabled
  // source is no camera's either, and nothing below reads it: a dewarper of that number is left unread here,
  // and one that were read into it would change no answer.
  for (const auto& entry : pipeline) {
    static constexpr std::string_view kDewarper = "dewarper";
    if (!Begins(entry.first.Scalar(), kDewarper))
      continue;
    try {
      const unsigned at = static_cast<unsigned>(std::stoi(entry.first.Scalar().substr(kDewarper.size())));
      if (at < count)
        Read(entry.second["enable"], &places[at].dewarper_config.enable);
    } catch (const std::exception&) {
      // No number, or a section that holds no settings: nothing is read.
    }
  }
  // A launch whose `tests.file-loop` is on tells every source to loop (create_pipeline).
  int loops = 0;
  if (const YAML::Node tests = pipeline["tests"]; tests.IsDefined() && tests.IsMap())
    Read(tests["file-loop"], &loops);
  if (const absl::Status counted = SourceCountRefused(count); !counted.ok())
    return counted;
  for (unsigned camera = 0; camera < 2; ++camera) {
    if (loops)
      places[camera].loop = TRUE;
    if (const absl::Status refused = SourceRefused(places[camera]); !refused.ok())
      return refused;
  }
  return absl::OkStatus();
}

absl::Status TrackerRefusedIn(const YAML::Node& pipeline, bool tracks_a_recording) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return absl::OkStatus();
  const YAML::Node section = pipeline["tracker"];
  if (!section.IsDefined() || !section.IsMap() || !On(section["enable"]))
    return absl::OkStatus();
  if (const YAML::Node detector = pipeline["primary-gie"];
      !tracks_a_recording && (!detector.IsDefined() || !detector.IsMap() || !On(detector["enable"])))
    return Unsupported(kTrackerBuilder, "tracking without the detector");
  // As parse_tracker_yaml reads the three: the appearance switch as a boolean, else as 0 or 1; a section
  // that names none reads as neither.
  NvDsTrackerConfig tracker{};
  std::string batches;
  const YAML::Node reid = section["reid-enable"];
  try {
    tracker.reid_enable = reid.as<bool>();
  } catch (const std::exception&) {
    Read(reid, &tracker.reid_enable);
  }
  Read(section["input-tensor-meta"], &tracker.input_tensor_meta);
  Read(section["sub-batches"], &batches);
  tracker.sub_batches = batches.data();
  return TrackerRefused(tracker);
}

std::optional<std::string> SidesRefuse(
    const YAML::Node& document,
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory,
    bool tracks_a_recording) {
  try {
    const auto settings = hm::program::ResolveAmdProgramSettings(document);
    if (!settings.ok())
      return Said(settings.status());
    if (const absl::Status one = models::OneDevice(pipeline, settings->gpu_id); !one.ok())
      return Said(one);
    if (const absl::Status none = models::NoOtherModel(pipeline, false); !none.ok())
      return Said(none);
    if (pipeline.IsMap()) {
      if (const YAML::Node cropper = pipeline["hmplaycropper"];
          cropper.IsDefined() && cropper.IsMap() && On(cropper["enable"])) {
        if (const auto box = LauncherProgramBox(document); !box.ok())
          return Said(box.status());
      }
    }
    const auto detector = models::DetectorOf(pipeline, config_directory);
    if (!detector.ok())
      return Said(detector.status());
    if (*detector) {
      if (const absl::Status sections = models::IntervalIsTheSections(**detector); !sections.ok())
        return Said(sections);
      if (const absl::Status cache = RequireMiopenKernelCache(); !cache.ok())
        return Said(cache);
    }
    if (const absl::Status sources = SourcesRefusedIn(pipeline); !sources.ok())
      return Said(sources);
    if (const absl::Status tracker = TrackerRefusedIn(pipeline, tracks_a_recording); !tracker.ok())
      return Said(tracker);
  } catch (const std::exception& error) {
    return std::string("The launch's pipeline does not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> LauncherTurnsDown(const ProgramLaunch& launch, const CalibratingLine& line) {
  const auto refused = [](const absl::Status& status) {
    return "a launch the AMD launcher refuses: " + std::string(status.message());
  };
  try {
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return refused(rotation.status());
    if (!line.MakesMask())
      return std::nullopt;
    if (line.forced || hm::program::SavedOutputRotation(launch.saved) != *rotation) {
      if (const absl::Status named = hm::program::ValidateMaskRotation(*rotation); !named.ok())
        return refused(named);
    }
    // The mask's time as a launch that calibrates resolves it: the launcher's loader, like the application's
    // configurator, takes a time an earlier launch generated into the game's settings back first.
    const auto time = hm::stitching::read_rink_mask_frame_time(launch.Restored().values);
    if (!time.ok())
      return refused(time.status());
    if (*time != "auto") {
      if (const auto limits = hm::stitching::ReadRinkMaskInputLimits(launch.configuration.values); !limits.ok())
        return refused(limits.status());
    }
  } catch (const std::exception& error) {
    return refused(absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what()));
  }
  return std::nullopt;
}

std::optional<std::string> SolveToolMissing(const YAML::Node& document) {
  const auto missing = [](const char* variable, const char* tool) -> std::optional<std::string> {
    const auto found = hm::stitching::HuginProject::ResolveExecutable(variable, tool);
    if (found.ok())
      return std::nullopt;
    return "calibrating without Hugin's tools: " + std::string(found.status().message());
  };
  try {
    if (const auto none = missing("HM_PTO_GEN", "pto_gen"))
      return none;
    const auto backend =
        hm::stitching::ParseMappingBackend(hm::get_node_value(document, "stitching.mapping_backend", std::string()));
    // A mapping that does not read is the solve's own to refuse, in its words.
    if (!backend.ok() || *backend != hm::stitching::MappingBackend::kNona)
      return std::nullopt;
    for (const auto& [variable, tool] :
         {std::pair{"HM_AUTOOPTIMISER", "autooptimiser"}, std::pair{"HM_PANO_MODIFY", "pano_modify"}})
      if (const auto none = missing(variable, tool))
        return none;
    const auto renderer = hm::stitching::read_canvas_renderer(document);
    if (!renderer.ok())
      return std::nullopt;
    // A framing that crops by the content is rendered by nona and enblend whatever renderer is named: the
    // in-process renderer is never asked for it. A framing that does not read is the solve's own to refuse.
    const auto framing = hm::stitching::read_stitch_projection_framing(document);
    const bool by_the_content = framing.ok() && framing->auto_crop;
    if (*renderer == hm::stitching::CanvasRenderer::kNative && !by_the_content)
      return missing("HM_PANO_TRAFO", "pano_trafo");
    for (const auto& [variable, tool] : {std::pair{"HM_NONA", "nona"}, std::pair{"HM_ENBLEND", "enblend"}})
      if (const auto none = missing(variable, tool))
        return none;
  } catch (const std::filesystem::filesystem_error& error) {
    // The look for a tool can itself fail, at a directory of the PATH that cannot be searched: the solve
    // would fail at the same look.
    return "calibrating without Hugin's tools: a tool cannot be looked for: " + std::string(error.what());
  } catch (const std::exception&) {
    // Settings the solve cannot read are the solve's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> SolveMatcherModelMissing(const YAML::Node& document) {
  try {
    // The matcher and the provider as the application resolves them where a solve is due, and the graphs it
    // then asks the library for: the provider's, and the processor's beside it where the provider is the GPU.
    const auto matcher = hm::stitching::resolve_control_point_matcher(document);
    const auto provider = hm::stitching::read_control_point_execution_provider(document);
    // A matcher or a provider that does not read is the solve's own to refuse, in its words.
    if (!matcher.ok() || !provider.ok())
      return std::nullopt;
    std::vector<hm::onnx::ExecutionProvider> providers{*provider};
    if (*provider == hm::onnx::ExecutionProvider::kCuda)
      providers.push_back(hm::onnx::ExecutionProvider::kCpu);
    for (const auto model_provider : providers) {
      const auto asset = hm::stitching::feature_matcher_asset_to_ensure(*matcher, model_provider);
      if (!asset.ok())
        return "calibrating with a matcher whose model is not there: " + std::string(asset.status().message());
    }
  } catch (const std::exception&) {
    // Settings the solve cannot read are the solve's to refuse.
  }
  return std::nullopt;
}

namespace {

// Why the configurator would not play a saved rink mask that is there and is of the launch's frame time
// `time`, in a few words; nothing where it would, as far as this reads. The stitching library's conditions
// that can be read without its locks (the header has which, and what is not read): the review the
// environment asks for, the record of the mask's frame, the stitched output the settings name, and the
// frame a mask of a selected time keeps.
std::optional<std::string> SavedMaskIsNotPlayed(const ProgramLaunch& launch, const std::string& time) {
  try {
    const YAML::Node& saved = launch.saved;
    const YAML::Node none(YAML::NodeType::Undefined);
    const YAML::Node rink = saved.IsMap() ? saved["rink"] : none;
    const YAML::Node frame = rink.IsDefined() && rink.IsMap() ? rink["mask_frame"] : none;
    // The review of an ice mask, the library's first condition: where the environment asks for it (the
    // library takes the variable for the request where its value is 1) a saved mask that is not marked
    // reviewed is not played. The mark is a boolean of the frame's record, and none where the record is
    // none, is no map or holds no boolean.
    if (const char* review = std::getenv("HSTREAM_RINK_MASK_PAINT_FLOW"); review && std::string_view(review) == "1") {
      if (!frame.IsDefined() || !frame.IsMap() || !frame["manually_reviewed"].as<bool>(false))
        return "the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review "
               "(rink.mask_frame.manually_reviewed)";
    }
    if (frame.IsDefined() && !frame.IsMap())
      return "the record of the saved rink mask's frame is no map (rink.mask_frame)";
    if (time != "auto") {
      // A mask of a selected time: when in the recording its frame was, and each camera's frame.
      const YAML::Node at = frame.IsDefined() ? frame["recording_time_ns"] : none;
      const YAML::Node sources = frame.IsDefined() ? frame["sources"] : none;
      if (!at.IsDefined() || !at.IsScalar() || at.as<uint64_t>() == std::numeric_limits<uint64_t>::max() ||
          !sources.IsDefined() || !sources.IsSequence() || sources.size() != 2)
        return "the saved rink mask has no record of the frame it was made from (rink.mask_frame)";
      for (const auto& source : sources) {
        if (!source.IsMap() || !source["video"] || !source["video"].IsScalar() ||
            source["video"].as<std::string>().empty() || !source["seconds"] || !source["seconds"].IsScalar() ||
            !std::isfinite(source["seconds"].as<double>()) || source["seconds"].as<double>() < 0)
          return "the saved rink mask's record of its cameras' frames does not read (rink.mask_frame.sources)";
      }
    }
    const YAML::Node output = rink.IsDefined() && rink.IsMap() ? rink["stitched_output_generation"] : none;
    if (!output.IsDefined() || !output.IsScalar())
      return "the game's settings name no stitched output for the saved rink mask (rink.stitched_output_generation)";
    if (time != "auto") {
      // The frame the mask was made from is kept, for the mask a rotation makes again.
      const YAML::Node kept = frame["input_id"];
      if (!kept.IsDefined() || !kept.IsScalar())
        return "the saved rink mask names no kept frame (rink.mask_frame.input_id)";
      const auto there = hm::stitching::RinkMaskInputFilesAvailable(launch.game, kept.as<std::string>());
      if (!there.ok() || !*there)
        return "the frame the saved rink mask was made from is not kept (rink-mask-input)";
    }
  } catch (const YAML::Exception&) {
    return "the record of the saved rink mask does not read (rink.mask_frame)";
  }
  return std::nullopt;
}

// Why a launch turns the saved output, in a few words, by what the reading of the turn saw.
std::string WhyItTurns(const turned::Seen& turn) {
  const std::string to = turned::Degrees(turn.angle.configured);
  if (turn.turn == turned::Turn::kDropsByName)
    return "the saved output is rotated by " + (turn.saved ? turned::Degrees(*turn.saved) : std::string("another")) +
        " degrees and the launch's by " + to;
  return "the game's record of the rotation its rink mask was made for is " +
      (turn.record ? "of " + turned::Degrees(*turn.record) + " degrees" : std::string("none")) +
      " and the launch's stitched output is rotated by " + to;
}

} // namespace

std::optional<std::string> SolveSwitchUnknown(const YAML::Node& document, bool reframes) {
  const std::string refused =
      std::string(reframes ? "a view edit" : "a solve") + " the stitching library refuses where it begins: ";
  try {
    const auto backend =
        hm::stitching::ParseMappingBackend(hm::get_node_value(document, "stitching.mapping_backend", std::string()));
    const auto renderer = hm::stitching::read_canvas_renderer(document);
    // A mapping or a renderer that does not read is the solve's own to refuse; another reads no switch.
    if (!backend.ok() || *backend != hm::stitching::MappingBackend::kNona || !renderer.ok() ||
        *renderer != hm::stitching::CanvasRenderer::kNative)
      return std::nullopt;
    if (const auto format = hm::stitching::PanoramaArtifactFormatFromEnvironment(); !format.ok())
      return refused + std::string(format.status().message());
    for (const char* name : {"HM_STITCH_VALIDATE_STAGED_FILES", "HM_STITCH_HANDOFF", "HM_STITCH_VERIFY_HANDOFF"}) {
      if (const auto value = hm::stitching::HuginProject::DiagnosticSwitch(name, false); !value.ok())
        return refused + std::string(value.status().message());
    }
  } catch (const std::exception&) {
    // Settings the solve cannot read are the solve's to refuse.
  }
  return std::nullopt;
}

absl::StatusOr<SeenCalibration> SeeCalibration(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool completion_asked) {
  SeenCalibration seen;
  try {
    const bool makes_mask = line.MakesMask();
    // The mask's time as the configurator resolves it: one an earlier launch generated into the game's
    // settings is taken back first.
    const auto time = hm::stitching::read_rink_mask_frame_time(launch.Restored().values);
    if (!time.ok())
      return time.status();
    const auto solve = [&](const std::string& why) {
      seen.solves = true;
      seen.masks = makes_mask;
      seen.why = why;
    };
    const auto mask = [&](const std::string& why) {
      seen.masks = true;
      seen.why = why;
    };
    // A reframe: no stage of a solve, and a mask where the line makes one.
    const auto reframe = [&](const std::string& why) {
      seen.reframes = true;
      seen.masks = makes_mask;
      seen.why = why;
    };
    // Whether the saved maps are of another canvas width than the launch asks for.
    {
      hm::program::ProgramLaunchConfig read;
      read.game = launch.game;
      read.configuration = launch.configuration;
      const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(read);
      seen.other_canvas = canvas.ok() && !*canvas;
    }
    // The saved state of a calibration, where the game has one: a desktop and the AMD launcher write it,
    // under an owner. The application, as on NVIDIA, writes none for a first solve of its own whose line
    // names no owner and whose reference is the recording's beginning: such a game's calibration is its
    // files.
    const auto state = get_node(launch.saved, "hstream_ui.stitching_calibration");
    if (state && !state->IsNull() && !state->IsMap())
      return absl::InvalidArgumentError("hstream_ui.stitching_calibration must be a map");
    const bool stated = state && state->IsMap();
    const auto text = [&](const char* key) -> absl::StatusOr<std::string> {
      if (!stated)
        return std::string();
      const YAML::Node value = (*state)[key];
      if (!value.IsDefined() || value.IsNull())
        return std::string();
      if (!value.IsScalar())
        return absl::InvalidArgumentError(std::string("hstream_ui.stitching_calibration.") + key + " must be text");
      return value.as<std::string>();
    };
    const auto status = text("status"), from = text("stale_from"), mask_status = text("rink_mask_status");
    const auto owner = text("invalidation_id");
    for (const auto* read : {&status, &from, &mask_status, &owner})
      if (!read->ok())
        return read->status();
    // Whether a pending generation's files are marked as removed already, as the configurator reads the
    // mark: 0, 1 or a YAML boolean; no mark is none.
    bool cleaned = false;
    if (stated) {
      if (const YAML::Node mark = (*state)["artifacts_invalidated"]; mark.IsDefined()) {
        try {
          const std::string word = mark.IsScalar() ? mark.Scalar() : std::string();
          cleaned = word == "0" || word == "1" ? word == "1" : mark.as<bool>();
        } catch (const YAML::Exception&) {
          return absl::InvalidArgumentError("hstream_ui.stitching_calibration.artifacts_invalidated must be a boolean");
        }
      }
    }
    // Whether the line names a reference that is another time than the game's, with the readers the
    // configurator has the game's time from: the reference a saved calibration is bound to, which the
    // checked reader gives in the spelling of the game's own key where the game has one, having refused a
    // key at another time than the bound one; else the game's own key; else the layers below the game.
    bool another_reference = false;
    if (line.reference) {
      const int64_t asked = hm::stitch_frame_time_to_nanoseconds(*line.reference);
      const auto below = hm::stitching::private_stitch_frame_time(launch.lower);
      if (!below.ok())
        return below.status();
      const auto bound = hm::stitching::checked_stitch_frame_reference(launch.saved);
      if (!bound.ok())
        return bound.status();
      int64_t has = *below;
      if (*bound) {
        // The checked reader has parsed it.
        has = hm::stitching::ParseCalibrationFrameTime(**bound).value();
      } else if (get_node(launch.saved, "stitching.stitch_frame_time")) {
        const auto own = hm::stitching::private_stitch_frame_time(launch.saved);
        if (!own.ok())
          return own.status();
        has = *own;
      }
      another_reference = has != asked;
    }
    seen.another_reference = another_reference;
    if (line.forced) {
      solve("--force-reconfigure");
      // The configurator cleans for a forced line unless the files are marked as removed already, which it
      // reads of a calibration that is pending under the owner the line names: a desktop's launch behind its
      // own cleanup. Without that clean its document keeps what the game's file holds.
      seen.retires_the_saved_output_first = !(line.owner && !line.owner->empty() && *status == "pending" && cleaned);
    } else {
      const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
      if (!inputs.ok())
        return inputs.status();
      // What the configurator makes of the launch against the layers below its line, on a calibration saved as
      // complete (ViewEditLaunch.h): asked before the game's files, as the configurator asks it. A line of
      // another reference is a calibration from its input before that.
      const bool requested = hm::stitching::HasStitchingReframeIntent(launch.saved);
      LaunchAgainstItsLayers compared;
      ViewOfALaunch view = ViewOfALaunch::kPlayed;
      if (*status == "complete" && !another_reference && !requested) {
        compared = CompareLaunchWithItsLayers(launch);
        if (compared.read)
          view = ViewTheConfiguratorMakes(compared, seen.other_canvas);
      }
      if (requested) {
        // A saved request to frame the alignment again: whether it is this launch's to play, and that its
        // alignment is there, is asked where a later part's calibrations are (CalibrationOfALaterPart).
        reframe("a view edit is pending: the saved request to frame the alignment again");
      } else if (view == ViewOfALaunch::kFramedAgain) {
        // The configurator stages a view edit itself. Whether the saved calibration is a source of one, and
        // that its files are there, is asked where a later part's calibrations are.
        if (compared.other_view)
          reframe("a view edit the configurator stages: " + *compared.other_view);
        else if (compared.width != compared.own_width)
          reframe(
              "a view edit the configurator stages: the width limit: the launch's " + std::to_string(compared.width) +
              ", the layers' " + std::to_string(compared.own_width));
        else
          reframe("a view edit the configurator stages: the saved maps are of other limits than the launch's");
      } else if (!inputs->has_sources) {
        solve("no saved cameras");
      } else if (!inputs->has_alignment) {
        solve("a file of the alignment is missing");
        // The configurator's canvas check drops the saved output for a generation it cannot use while a
        // mapping file is left, and asks nothing of a game that has none.
        seen.retires_the_saved_output_first = AMappingFileIsLeft(launch.game);
        // With none left, of a calibration saved as complete under an owner, at the game's own reference and
        // the saved maps' own canvas width: the form a launch has shown to keep the saved output in the
        // configurator's document. A turn takes that back, below.
        seen.shown_to_keep_the_saved_output = !seen.retires_the_saved_output_first && *status == "complete" &&
            !owner->empty() && !another_reference && !seen.other_canvas;
      } else if (another_reference) {
        solve("the line's reference is another time than the calibration's (--stitch-frame-time)");
      } else if (*status == "pending" && !owner->empty() && !cleaned) {
        // Whatever its stage: the configurator removes the files of a pending generation that has an owner
        // and no mark, and makes its alignment again.
        solve(
            "the calibration is pending under its owner and its files are not yet removed (stage " +
            (from->empty() ? std::string("input") : *from) + ")");
        // That cleanup takes the saved output out of the configurator's document.
        seen.retires_the_saved_output_first = true;
      } else if (*status == "pending" && *from != "rink-mask") {
        solve("the calibration is pending from the stage " + (from->empty() ? std::string("input") : *from));
      } else if (stated && *status != "pending" && *status != "complete") {
        // A game without a saved state has no status and is calibrated by its files.
        solve("status " + (status->empty() ? std::string("none") : *status));
      } else if (seen.other_canvas && stated) {
        // A calibration that is complete whose maps are not the launch's and for which no view edit is
        // staged: a choice of the solve is not the layers' own (or the settings did not read), and the
        // stitcher would make the alignment again from its input.
        if (compared.other_solve)
          seen.other_solve = *compared.other_solve;
        solve("the saved maps are of another canvas width than the launch asks for");
      } else if (seen.other_canvas && !stated) {
        // A game that saves no state: the configurator stages nothing, and the maps are not the launch's.
        seen.solves_for_the_canvas = true;
        solve("the saved maps are of another canvas width than the launch asks for");
      } else if (makes_mask) {
        // By the mask's file and its time, as the configurator decides it: what the saved state says of
        // the mask beside a mask that is there does not make one (the header has the two ways it comes).
        if (!inputs->has_mask) {
          mask("no saved rink mask");
        } else {
          const auto current = SavedMaskIsTheLaunchs(launch);
          if (!current.ok())
            return current.status();
          if (!*current)
            mask("the saved rink mask is of another frame time");
          else if (const auto unplayed = SavedMaskIsNotPlayed(launch, *time))
            mask(*unplayed);
        }
      }
    }
    // The turn (unit 30c): the launch's rotation against the game's record and its saved output's name, by
    // the configurator's rule. The saved mask of another rotation is dropped once the game is claimed, so a
    // line that makes a mask makes it, alone where nothing above calibrates; a line that makes none has
    // written its game all the same.
    const auto turn = turned::SeeTurn(launch);
    if (!turn.ok())
      return turn.status();
    seen.turn = *turn;
    seen.turns = turn->Drops();
    // A new alignment on a launch that also turns is none a launch has shown. By the code it is a fourth place
    // where the configurator takes the saved output out of its document first: its rotation rule, which it
    // asks of every launch that may calibrate, drops the output's name and the corners. No launch has played
    // one, so nothing is opened for it: what the start-up says the configurator retires first is left as it
    // was, and such a launch stays refused over four real corners, as one no launch has played.
    if (seen.turns)
      seen.shown_to_keep_the_saved_output = false;
    if (seen.turns) {
      const std::string why = WhyItTurns(*turn);
      if (makes_mask && !seen.solves && !seen.masks)
        mask(why);
      else if (seen.why.empty())
        seen.why = why;
    }
    // A saved output of another rotation that a rotation in progress keeps: the configurator leaves it, and
    // its mask with it, to the process that authorized it. That mask is not the launch's output's: the
    // configurator's mask preflight compares the saved output's whole name with the launch's, so a line that
    // makes a mask is asked for one, and its claim marks the saved state's mask pending before the pass.
    // The launch makes a mask, then, and writes its game: it is refused for the rotation in progress.
    if (turn->kept_for_a_rotation_in_progress && makes_mask && !seen.solves && !seen.masks)
      mask(
          "the saved output is rotated by " + turned::Degrees(turn->saved.value()) +
          " degrees, kept for a rotation in progress, and the launch's by " + turned::Degrees(turn->angle.configured));
    // A mask of a selected time is made in passes of their own, and so is the alignment before it.
    const bool passes = seen.masks && *time != "auto";
    seen.in_its_own_graph = seen.solves || seen.masks || seen.reframes ? !passes : completion_asked;
    if (seen.why.empty() && completion_asked)
      seen.why = "a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)";
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
  return seen;
}

std::optional<std::string> SolveCannotReplaceTheSavedOutput(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (!seen.solves || line.forced)
    return std::nullopt;
  try {
    // A solve under an owner replaces what the game saved: the saved state's, the one the configurator
    // publishes for a line's reference that is another time, and the one its claim stages for a reference
    // that is neither the recording's beginning nor the game's own saved key.
    if (!hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.invalidation_id", std::string()).empty() ||
        seen.another_reference)
      return std::nullopt;
    if (!get_node(launch.saved, "stitching.stitch_frame_time")) {
      const auto reference = line.reference
          ? absl::StatusOr<int64_t>(hm::stitch_frame_time_to_nanoseconds(*line.reference))
          : hm::stitching::private_stitch_frame_time(launch.configuration.values);
      if (!reference.ok() || *reference != 0)
        return std::nullopt;
    }
    const auto output = get_node(launch.saved, "rink.stitched_output_generation");
    if (!output || output->IsNull())
      return std::nullopt;
    if (AMappingFileIsLeft(launch.game))
      return std::nullopt;
    return "calibrating a game whose saved output the solve could not replace: " + launch.game.filename().string() +
        " has none of its mapping files left and its settings still name a stitched output "
        "(rink.stitched_output_generation) under no owner: the application's configurator would make the alignment "
        "again with nothing removed (" +
        seen.why + "), and the rink mask of that alignment could not be published";
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> PipelineMadeAgainOnATimer(const ProgramLaunch& launch, bool benchmark, bool scan) {
  try {
    // A benchmark's line, and a player scan's: the timer as the application's own shaping of that line
    // leaves it, in a document of its own.
    const YAML::Node& values = launch.configuration.values;
    YAML::Node shaped(YAML::NodeType::Map);
    const bool reshaped =
        (benchmark || scan) && values.IsMap() && values["pipeline"].IsDefined() && values["pipeline"].IsMap();
    if (reshaped)
      shaped["pipeline"] = AsTheBenchmarkShapes(values["pipeline"], scan);
    const auto timer = get_node(reshaped ? shaped : values, "pipeline.tests.pipeline-recreate-sec");
    if (!timer || !timer->IsDefined())
      return std::nullopt;
    // Nought, as the application's parser reads the number, asks for none; anything else is refused, a
    // value that parser does not read included.
    try {
      if (timer->as<int>() == 0)
        return std::nullopt;
    } catch (const YAML::Exception&) {
    }
    return "a pipeline that is made again on a timer (pipeline.tests.pipeline-recreate-sec " +
        (timer->IsScalar() ? timer->Scalar() : std::string("that is no number")) +
        "): the application would destroy its pipeline and make it again while " + launch.game.filename().string() +
        " plays, which no launch of the one application has done";
  } catch (const std::exception& error) {
    return "a launch whose settings do not resolve: " + std::string(error.what());
  }
}

std::optional<std::string> PanoramaLineReadsNoRecording(const ProgramLaunch& launch) {
  try {
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return "a launch the application refuses once the game is claimed: " + std::string(replay.status().message());
    const auto plans = hm::tracking::ResolveLookAheadLaunch(
        launch.configuration.values, /*program_graph=*/false, /*replays_tracks=*/false);
    if (!plans.ok())
      return "a launch the application refuses once the game is claimed: " + std::string(plans.status().message());
  } catch (const std::exception& error) {
    return "a launch whose settings do not resolve: " + std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> FrameCountReadTwoWays(const ProgramLaunch& launch) {
  const auto refused = [](const absl::Status& status) {
    return "a launch the AMD launcher refuses: " + std::string(status.message());
  };
  try {
    const auto launchers = hm::program::ResolveCalibrationFrameCount(launch.configuration);
    if (!launchers.ok())
      return refused(launchers.status());
    const auto applications =
        hm::stitching::saved_or_environment_stitching_calibration_frame_count(launch.configuration.values);
    if (!applications.ok())
      return "a calibration's frame count that does not read: " + std::string(applications.status().message());
    if (*launchers != *applications)
      return "a calibration's frame count that the two programs read differently: the AMD launcher takes " +
          std::to_string(*launchers) + " and the application " + std::to_string(*applications) +
          " (the application takes the count from stitching.calibration_frame_count or the game's saved one, " +
          "and the stitcher's own key only against a saved frame plan)";
  } catch (const std::exception& error) {
    return refused(absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what()));
  }
  return std::nullopt;
}

std::optional<std::string> CalibrationVariablesConflict(const ProgramLaunch& launch) {
  const auto refused = [](const absl::Status& status) {
    return "a launch the AMD launcher refuses: " + std::string(status.message());
  };
  try {
    const auto count = hm::program::ResolveCalibrationFrameCount(launch.configuration);
    if (!count.ok())
      return refused(count.status());
    const auto points = hm::stitching::read_control_point_limit(launch.configuration.values);
    if (!points.ok())
      return refused(points.status());
    const struct {
      const char* name;
      unsigned long long count;
    } variables[] = {
        {"HM_MAX_CONTROL_POINTS", static_cast<unsigned long long>(*points)},
        {"HM_STITCH_CALIBRATION_FRAME_COUNT", static_cast<unsigned long long>(*count)}};
    for (const auto& variable : variables) {
      const char* set = std::getenv(variable.name);
      if (!set || !*set)
        continue;
      // A number is digits alone, which is then all of what is read.
      const bool digits = std::all_of(set, set + std::strlen(set), [](unsigned char c) { return std::isdigit(c); });
      if (!digits || std::strtoull(set, nullptr, 10) != variable.count)
        return refused(
            absl::InvalidArgumentError(std::string(variable.name) + " conflicts with the calibration settings"));
    }
  } catch (const std::exception& error) {
    return refused(absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what()));
  }
  return std::nullopt;
}

std::optional<std::string> SavedSolveInputsRefused(const ProgramLaunch& launch, const SeenCalibration& seen) {
  if (!seen.solves)
    return std::nullopt;
  const std::string name = launch.game.filename().string();
  static constexpr char kManual[] = "manual control points";
  static constexpr char kPlan[] = "a saved frame plan";
  static constexpr char kRetained[] = "retained frame inputs";
  const auto refused = [&](const char* from, const absl::Status& status) {
    return std::string("a solve from ") + from + " that the stitcher refuses where it starts: " + name + ": " +
        std::string(status.message());
  };
  try {
    // The game's file as the stitcher finds it where it starts: the saved one with the calibration's choices
    // as the library's preparation leaves them, which the configurator publishes before any graph is made.
    YAML::Node effective = YAML::Clone(launch.Restored().values), written = YAML::Clone(launch.saved);
    const bool restored = hm::stitching::RestoreCalibrationBackendChoices(written);
    const auto prepared = hm::stitching::PrepareCalibrationBackendChoices(
        effective,
        launch.lower,
        written,
        launch.saved,
        launch.Restored().ranks,
        restored,
        /*reserve_generation=*/false);
    // Choices that do not read are CalibrationValueDoesNotRead's to say.
    if (!prepared.ok())
      return std::nullopt;
    const YAML::Node game = written;
    const YAML::Node stitching = game["stitching"];
    if (!stitching.IsDefined() || !stitching.IsMap())
      return std::nullopt;
    // The count the configurator gives the stitcher; one that does not read is CountIsNotTheSavedGames's.
    const auto count = hm::stitching::saved_or_environment_stitching_calibration_frame_count(launch.Restored().values);
    if (!count.ok())
      return std::nullopt;
    const auto manual = hm::stitching::manual_control_point_fingerprint(game);
    if (!manual.ok())
      return refused(kManual, manual.status());
    if (!manual->empty()) {
      const auto saved = hm::stitching::LoadCalibrationMatches(launch.game, *manual, /*verify_images=*/false);
      if (!saved.ok())
        return refused(kManual, saved.status());
      if (!saved->manual)
        return refused(
            kManual, absl::FailedPreconditionError("Manual match reference identifies an automatic snapshot"));
      if (const absl::Status inputs = hm::stitching::ValidateCalibrationMatchInputs(*saved, game, launch.game, *count);
          !inputs.ok())
        return refused(kManual, inputs);
      const auto selection = hm::stitching::player_frame_selection_fingerprint(game);
      if (!selection.ok())
        return refused(kManual, selection.status());
      if (saved->selection_fingerprint != *selection)
        return refused(
            kManual, absl::FailedPreconditionError("Edited matches belong to a different selected frame plan"));
      return std::nullopt;
    }
    const YAML::Node marker = stitching["calibration_frame_inputs_fingerprint"];
    if (marker.IsDefined() && !marker.IsNull() && !marker.IsScalar())
      return refused(
          kRetained, absl::InvalidArgumentError("Selected-frame input cache reference must be a fingerprint"));
    const std::string required = marker.IsDefined() && !marker.IsNull() ? marker.as<std::string>() : std::string();
    const YAML::Node selection = stitching["calibration_frame_selection"];
    if (!selection.IsDefined() || selection.IsNull()) {
      if (!required.empty())
        return refused(
            kRetained,
            absl::FailedPreconditionError("Selected-frame input cache reference has no matching frame plan"));
      return std::nullopt;
    }
    const auto plan = hm::stitching::ParsePlayerFrameSelectionPlan(selection);
    if (!plan.ok())
      return refused(kPlan, plan.status());
    if (const absl::Status sources = hm::stitching::validate_player_frame_selection_sources(game); !sources.ok())
      return refused(kPlan, sources);
    if (plan->selected.size() != *count)
      return refused(
          kPlan,
          absl::FailedPreconditionError("Selected-frame plan count differs from requested calibration-frame-count"));
    if (!required.empty() && required != plan->fingerprint)
      return refused(
          kPlan, absl::FailedPreconditionError("Selected-frame input cache reference differs from the frame plan"));
    // The store's inspection: the bundle's manifest and its thumbnails. The stitcher's own load hashes every
    // still as well, which is seconds, and is left to it.
    const auto retained = hm::stitching::LoadPlayerFrameInputs(
        launch.game, *plan, hm::stitching::PlayerFrameInputValidation::kInspection);
    if (!retained.ok())
      return refused(kPlan, retained.status());
    if (!*retained && !required.empty())
      return refused(
          kPlan,
          absl::FailedPreconditionError("The selected frame inputs were previously retained but are now missing"));
    if (*retained) {
      if ((*retained)->images.size() != plan->selected.size())
        return refused(kPlan, absl::FailedPreconditionError("Selected-frame input cache has an incomplete pair set"));
      return std::nullopt;
    }
    // A plan without its retained frames. One that records the scan's clock is the plan of a scan whose
    // pairs are places in the recordings (unit 30i): the stitcher captures one pair, and where it solves it
    // plans the plan's stills as inputs that are read when the solve wants them, each from its recording at
    // the pair's own source time, by ffmpeg (StitcherPriv::solve_calibration, which asks
    // hm::stitching::EndRelativeCalibrationInputs). A clock the stitcher does not know ends the launch in its
    // words. That planning is asked here first, by the library's own function, of the game's file as the
    // stitcher finds it and with the stitcher's count: it decodes nothing and writes nothing. What it
    // refuses would end the launch once the game is claimed and written: ffmpeg that is not on PATH, a PNG
    // compression level outside 0 to 9, and cameras' flips that do not read or fit two recordings. (A count
    // that is not the plan's is the stitcher's own test above, which comes first there too.) A still's
    // decode itself cannot be asked: it ends the launch behind the claim.
    if (const auto clock = plan->context.find("scan_clock"); clock != plan->context.end()) {
      if (clock->second != scan::kWrappedScanClock)
        return refused(kPlan, absl::FailedPreconditionError("Unsupported selected-frame scan clock"));
      const auto planned = hm::stitching::EndRelativeCalibrationInputs(launch.game, game, *count, [] { return false; });
      if (!planned.ok())
        return refused(kPlan, planned.status());
      return std::nullopt;
    }
    // A plan without the scan's clock: the stitcher takes the plan's pairs from the stream, by each camera
    // frame's decoded identity.
    return "calibrating a game that saves a frame plan without its retained frames: " + name +
        " saves the frame pairs its calibration is solved from (stitching.calibration_frame_selection) and no "
        "bundle of them, and the launch makes the alignment (" +
        seen.why +
        "); the stitcher would take the plan's pairs from the stream, which no launch of the one application "
        "has shown";
  } catch (const std::exception& error) {
    return "a launch the AMD launcher refuses: Program startup configuration: " + std::string(error.what());
  }
}

std::optional<std::string> ViewEditInputsNotRetained(const ProgramLaunch& launch) {
  try {
    const auto record =
        hm::stitching::HuginProject::ReadCanvasProvenanceAtDirectory(hm::game_storage::StateDirectory(launch.game));
    // A record that does not read is the maps' own questions' to refuse; one that names no plan asks none.
    if (!record.ok() || !record->has_value() || (**record).calibration_frame_selection_fingerprint.empty())
      return std::nullopt;
    const YAML::Node& document = launch.BelowTheLine().values;
    const auto selection = get_node(document, "stitching.calibration_frame_selection");
    const auto plan =
        hm::stitching::ParsePlayerFrameSelectionPlan(selection ? *selection : YAML::Node(YAML::NodeType::Undefined));
    if (!plan.ok())
      return std::string(plan.status().message());
    if (plan->fingerprint != (**record).calibration_frame_selection_fingerprint)
      return std::string("Reframe selected input identity changed");
    const auto marker = get_node(document, "stitching.calibration_frame_inputs_fingerprint");
    if (marker && marker->IsScalar() && !marker->Scalar().empty() && marker->Scalar() != plan->fingerprint)
      return std::string("Reframe retained input reference does not match the selected plan");
    const auto retained = hm::stitching::LoadPlayerFrameInputs(
        launch.game, *plan, hm::stitching::PlayerFrameInputValidation::kInspection);
    if (!retained.ok())
      return std::string(retained.status().message());
    if (!*retained)
      return std::string("Reframe requires the complete retained selected PNG bundle");
  } catch (const std::exception& error) {
    return std::string("Program startup configuration: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> CalibrationOfALaterPart(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    bool managed) {
  const std::string name = launch.game.filename().string();
  try {
    // A view edit (unit 30g, ViewEditLaunch.h). A saved request to frame the alignment again is played
    // where it is this launch's and its alignment is there; a calibration left pending at the stage that
    // frames with no request is no launch's yet.
    if (hm::stitching::HasStitchingReframeIntent(launch.saved)) {
      if (auto refused = SavedViewEditNotOpened(
              launch, line, seen.another_reference, TheLaunchNames(launch.configuration, "stitching.max_output_width")))
        return refused;
      // A forced line cancels the request and makes the alignment again whole: its files are a solve's.
      const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
      if (!line.forced && (!inputs.ok() || !inputs->has_sources || !inputs->has_alignment))
        return "calibrating a game whose view edit is pending: " + name +
            " saves a request to frame its alignment again, and " +
            (inputs.ok() ? std::string("its saved cameras or a file of that alignment are missing")
                         : std::string(inputs.status().message()));
      // An alignment that was solved from a frame plan is framed again only where the plan's frames are kept.
      if (!line.forced)
        if (const auto retained = ViewEditInputsNotRetained(launch))
          return "calibrating a game whose view edit is pending: " + name +
              " saves a request to frame its alignment again, and " + *retained;
    } else if (
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "canvas") {
      return "calibrating: the saved stitching calibration of " + name +
          " is not complete (it is pending from the stage that frames, with no request to frame its alignment again)";
    } else if (seen.reframes) {
      // A view edit the configurator stages itself (ViewEditLaunch.h): the saved calibration has to be a
      // source of one, with its files there, the launch's settings ones the library frames, and a reframe's
      // tools there. A launch that names no width over maps a limit narrowed frames the whole canvas.
      const std::string head = "calibrating for a view that is not the game's own: the saved alignment of " + name +
          " would be framed again (" + seen.why + "), and ";
      const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
      if (!inputs.ok() || !inputs->has_sources || !inputs->has_alignment)
        return head +
            (inputs.ok() ? std::string("its saved cameras or a file of that alignment are missing")
                         : std::string(inputs.status().message()));
      if (const auto none = CompleteCalibrationIsNoSource(launch.saved))
        return head + *none;
      const ViewEditSettings settings = ReadViewEditSettings(launch.Restored().values);
      if (const auto unframed = ViewEditNotFramed(settings))
        return head + *unframed;
      // An alignment that was solved from a frame plan is framed again only where the plan's frames are kept:
      // asked of a launch that frames again as a plan's frames are asked of one that solves.
      if (const auto retained = ViewEditInputsNotRetained(launch))
        return head + *retained;
      if (auto tool = ViewEditToolMissing(settings))
        return tool;
    }
    if (seen.other_canvas && !seen.reframes && !seen.solves_for_the_canvas &&
        (!line.forced || seen.another_reference)) {
      // A launch that makes its alignment again for another reason than a forced line's word: no launch has
      // made a calibration at another canvas than the saved one's on such a line
      // (ChoiceIsNotTheSavedCalibrations has the rule), and the launch one of whose choices of the solve is
      // not the layers' own: a solve, not a view edit. A forced line makes the alignment again at the
      // launch's width (unit 30e): its clean removes the saved output first. A line whose reference is
      // another time than the game's does not, and a forced line of another reference is such a line: there
      // the configurator publishes a request to frame the saved alignment again beside the pending
      // calibration, and the launch solves, frames the alignment again in a pass of its own, makes the mask
      // in a third, and ends there by the application's count of preparation passes, with nothing played.
      return "calibrating: the AMD launcher would calibrate " + name + " before it plays " +
          (line.calibration_only ? "its stitched panorama" : "Program") +
          " (the saved maps are of another canvas width)" +
          (seen.other_solve.empty()
               ? std::string()
               : ": a choice of the solve is not the one the layers below the line give (" + seen.other_solve +
                   "), so the configurator stages no view edit and the stitcher would make the alignment again "
                   "from its input, under an owner it reserves: a solve, not a view edit");
    }
    // A saved frame plan. The configurator removes the plan for a count of the command line's rank that is
    // not the plan's number of pairs, and refuses a reference by the line that is another time than the
    // game's: the first is refused by name, the second in the configurator's words, with the claim's own
    // refusal first where the saved calibration is bound to a reference under the owner the line names.
    if (const auto plan = get_node(launch.saved, "stitching.calibration_frame_selection"); plan && !plan->IsNull()) {
      // The last of the count's spellings, in the configurator's order, that the launch's own leaves name.
      std::optional<std::pair<std::string, YAML::Node>> named;
      for (const char* path :
           {"stitching.calibration_frame_count",
            "hstream_ui.stitching_calibration.frame_count",
            "pipeline.hmstitcher.calibration_frame_count",
            "pipeline.hmstitcher.calibration-frame-count"}) {
        if (!TheLaunchNames(launch.configuration, path))
          continue;
        if (const auto value = get_node(launch.configuration.values, path))
          named = std::pair<std::string, YAML::Node>(path, *value);
      }
      if (named) {
        YAML::Node only;
        only["stitching"]["calibration_frame_count"] = YAML::Clone(named->second);
        const auto asked = hm::stitching::persisted_stitching_calibration_frame_count(only);
        const YAML::Node selected = plan->IsMap() ? (*plan)["selected"] : YAML::Node();
        const size_t planned = selected.IsDefined() && selected.IsSequence() ? selected.size() : 0;
        // A count that does not read is taken for another: the configurator ends such a launch.
        if (!asked.ok() || *asked != planned)
          return "calibrating a game that saves a frame plan: " + name +
              " saves the frame pairs its calibration is solved from (stitching.calibration_frame_selection), and "
              "the line names " +
              (asked.ok() ? std::to_string(*asked) + " frame pairs" : "a frame count") + " (" + named->first +
              ") and the plan holds " + std::to_string(planned) +
              "; for another count the application's configurator removes the plan";
      }
      if (seen.another_reference) {
        const std::string status =
            hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.status", std::string());
        if (line.reference && line.owner && status != "complete") {
          const auto bound = hm::stitching::checked_stitch_frame_reference(launch.saved);
          if (bound.ok() && *bound)
            return "a launch the application's configurator refuses: Stitch-frame time differs from the reserved "
                   "calibration reference";
        }
        return std::string("a launch the application's configurator refuses: ") + kPlanFixesTheReference;
      }
    }
    // Manual control points on a line whose reference is another time than the game's. An edited match set
    // belongs to the reference it was made at, which its source context holds. For such a line the
    // configurator publishes the game as pending from the input stage at the line's reference and keeps the
    // matches (Configurator::reconcile_stitch_frame_time_override: only a frame plan stops it), cleans that
    // pending generation, and the stitcher then refuses the set of the game's file as it stands by then. The
    // launch would leave the game pending under a new owner, with no maps. The preconditions below are asked
    // of the saved file, whose reference is the set's own, and do not see it.
    if (seen.another_reference) {
      const auto manual = hm::stitching::manual_control_point_fingerprint(launch.saved);
      if (manual.ok() && !manual->empty())
        return "calibrating a game that saves manual control points at another reference: " + name +
            " saves the matches its calibration is solved from (stitching.manual_control_points), and the line's "
            "reference is another time than the game's (--stitch-frame-time): the application's configurator "
            "keeps the matches for the calibration it publishes at the line's reference, and the stitcher "
            "refuses matches that were edited at another";
    }
    // What the game saves for a solve: manual control points, a frame plan with its retained frames, the
    // fingerprint of retained frame inputs. The stitcher reads them from the game's own file where it
    // starts, once the game is written, and its preconditions are asked here first (SavedSolveInputsRefused).
    // A materialization's line retains a plan's frames and solves nothing (unit 31f): a plan without its
    // retained frames is what that line is for, and its own question has asked the stitcher's preconditions.
    // What a game saves beside a plan stays refused for it: manual control points take no plan's frames, and
    // frames that are retained already have nothing left to retain.
    if (seen.solves && line.materializes) {
      const auto manual = hm::stitching::manual_control_point_fingerprint(launch.saved);
      if (!manual.ok() || !manual->empty())
        return "calibrating a game that saves manual control points: " + name +
            " saves the matches its calibration is solved from (stitching.manual_control_points" +
            (manual.ok() ? std::string() : ": " + std::string(manual.status().message())) +
            "), and the line only retains the frames of a frame plan";
      if (const auto inputs = get_node(launch.saved, "stitching.calibration_frame_inputs_fingerprint");
          inputs && !inputs->IsNull())
        return "calibrating a game that saves the fingerprint of its frame inputs: " + name +
            " names the retained frames its calibration is solved from "
            "(stitching.calibration_frame_inputs_fingerprint), and the line only retains the frames of a frame "
            "plan: they are retained already";
    } else if (seen.solves) {
      if (const auto inputs = SavedSolveInputsRefused(launch, seen))
        return inputs;
    }
    if (!seen.Calibrates())
      return std::nullopt;
    // The prompts of a calibration: its leveling, its crop and its ice mask's review, each asked where its
    // variable is 1. Played on a calibration that has an owner, with the two tools an answer can call for;
    // refused by name where it has none (PromptLaunch.h).
    if (auto refused = PromptedCalibrationNotOpened(launch, line, seen))
      return refused;
    // A view framed again under outputs and under a manifest is played (unit 30g's second part), as a solve
    // is (unit 30b). With a mask of a selected time the view is framed and the mask made in two passes into
    // nothing, and the outputs are the third graph's alone. With the first frame's mask it is framed in the
    // launch's own graph: where the application makes that graph again its outputs are closed and the second
    // graph's are the launch's (CalibrationRecord.h, OutputsOf). Where it keeps that graph, a view framed
    // again and a calibration that is asked a prompt are played under a preview alone (unit 30m's second
    // part) and stay refused with an archive on the line or in a managed run, by a question of its own
    // (ViewEditOrPromptOnAKeptGraph, which the start-up asks behind this one; the outputs of a kept graph
    // are otherwise that graph's own since unit 30m): no launch has played either in such a graph there.
    // A view framed again on a launch that turns the saved output (unit 30c). The configurator asks its
    // rotation rule only of a launch that finds no request to frame again, and the request it stages itself
    // stands in its document by then: the turn is left to the request's passes, whose commit drops the
    // saved output with its mask. No launch of the one application has framed a view at another rotation
    // than its saved output's.
    if (seen.reframes && seen.turns)
      return "framing a saved alignment again on a launch that turns the saved output: " + name +
          " would be framed again (" + seen.why + "), and " + WhyItTurns(seen.turn) +
          "; no launch of the one application has framed a view at another rotation than its saved output's";
    // A camera framed by the rink map behind a view framed again: the reviewed map is of the view the launch
    // replaces, and no load of it succeeds on such a launch (RinkFramingLaunch.h). Final, as the same camera
    // on a launch that makes its alignment is (unit 30b, which the start-up asks of a solve): the map has to
    // be reviewed again on the view that is framed.
    if (seen.reframes && !line.calibration_only)
      if (auto framed = RinkFramingOverAViewFramedAgain(launch, seen.why))
        return framed;
    // A prompt beside what unit 30b opens is played too (unit 30g's second part): a calibration that is asked
    // a prompt in the line's own graph under an archive or a preview, where the operator answers while the
    // retired graph's outputs stand closed, and one in a managed run, where the operator answers under the
    // run's finalizer.
    // A managed run of the panorama's line. Without the job's flag the line writes no archive and records
    // nothing, so a run of it has nothing to publish, and the start-up takes it under a manifest for no line
    // before it asks. With the flag it is the stitched-only job (unit 31g): the panorama's line makes no rink
    // mask, so such a job that calibrates makes its alignment or calibrates in the graph it asks for, and is
    // refused by the job's name before this is asked.
    if (managed && line.calibration_only)
      return "calibrating in a managed run: " + name + " would be calibrated before the run that is published (" +
          seen.why + ")";
    if (!line.calibration_only && seen.turns) {
      // A turn before a recording's replay, in the turn's own name: the recording is of the output the launch
      // leaves, whatever a later part opens of a calibration before a replay. A selection that does not read
      // is the playing line's question's.
      if (const auto replayed = turned::TurnBeforeAReplay(launch, seen.turn); replayed.ok() && *replayed)
        return **replayed;
    }
    if (!line.calibration_only) {
      // A recording's replay on a launch of Program that calibrates: no part's to open. The application
      // refuses it once it holds the game and its configurator has written, and the AMD launcher before it
      // reserves a calibration; said here first, in the application's sentence. What does not read is the
      // playing line's question's.
      const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
      if (replay.ok() && replay->mode != hm::recording::ReplayMode::kOff)
        return std::string("a launch the application refuses once the game is claimed: ") + kReplayNeedsCalibration +
            " (" + name + " would be calibrated first: " + seen.why + ")";
    }
    // A view framed again is a new stitched output: its commit retires the corners the game has saved, in
    // the game's file (it sets them to null, the four zeros that switch a board off among them:
    // hm::stitching::reframe_stitching). WHERE THE VIEW IS FRAMED IN PASSES the graph that plays is configured
    // behind that commit, and a Program that draws or reads a board finds none at its first picture, whatever
    // the game's file held. Unit 30d plays a board without corners behind a new alignment, into the sink that
    // discards: the selector's page, the four zeros saved, and the run that asks nobody. Behind a view edit
    // unit 30n plays the selector's page, by the desktop's main window's line of a saved request, which is
    // framed in passes: such a launch goes on to the scoreboard's own question, which asks it as a launch
    // that retires its corners. A launch with nobody to ask, prompts disabled or a detached run, was played
    // behind a new alignment alone: behind a view edit it stays refused by name. Asked with that unit's
    // reading of the launch without its corners (ScoreboardLaunch.h); settings a resolver refuses are that
    // unit's to refuse, in its words, of the same launch without its corners, and the board's own camera
    // behind a view edit is unit 31i's, in a sentence of its own (ScoreboardCameraLaunch.h).
    //
    // Such a board may have corners the edit does not retire: four points, not all nought, that the
    // launch's own layer names, which stands over the game's file (unit 30d's CornersTheLaunchNames). The
    // configurator hands them to the cropper in every graph it makes, and they are of the stitched output
    // the launch leaves: nothing holds them to the one it makes. Refused in that unit's wording for a view
    // edit, which says what is wrong with them: the calibration's closed table refuses the same line behind
    // this question, by the key's name alone, the board drawn or not (CalibrationNamesOutsideItsTable: the
    // corners' keys are no line of the table). Corners of the account's settings are under the game's file,
    // where the commit writes none: such a board is asked for like the game's own. A board that the
    // cropper's own switch turns off, with no reading layout in use, is drawn nowhere, and this question
    // says nothing of it: what reads four real corners with the board off, where the view is framed in the
    // launch's own graph, is asked behind this question (CornersOfTheViewReplaced).
    //
    // WHERE THE VIEW IS FRAMED IN THE GRAPH THE LAUNCH ASKS FOR (a rink mask of the first frame, or none: no
    // pass of its own) the corners the launch resolves at its start are not retired for that graph's
    // cropper: the configurator hands the cropper the corners of the launch's document
    // (Configurator::apply_scoreboard_perspective), the two places that take a stale output's corners out of
    // that document are passed over for a request to frame a view again, a graph made again is built from
    // the same document, and no frame of a view framed again carries corners. Four real points there, the
    // game's own or a lower layer's, are of the view the launch replaces: the cropper asks nobody and draws
    // or reads the board at them on the new view, and where they lie outside it the launch ends at its first
    // picture, its view edit committed (a launch of each has shown it, by a kept graph and by a graph made
    // again: no page). Refused by name. In passes of their own the graph that plays is configured from the
    // layers read again, behind the commit that retired the corners, and asks. Where the launch resolves no
    // four real points (a null, nothing, or the four zeros, whichever layer) the cropper of the launch's own
    // graph is handed none and asks at its first picture, in the graph the application keeps as in the one it
    // makes again: the view edit's cases play both.
    if (seen.reframes && !line.calibration_only) {
      const auto use = ReadScoreboardUseWithoutCorners(launch);
      if (use.ok() && !use->camera && use->unselected) {
        if (const auto key = CornersTheLaunchNames(launch))
          return DrawnAtCornersOfTheOutputLeft("a view edit", *key, "the view framed again", name, seen.why);
        if (seen.in_its_own_graph && ResolvesRealCorners(launch))
          return "selecting the scoreboard's corners behind a view framed again in the launch's own graph: " + name +
              " would be framed again in the graph the launch asks for (" + seen.why +
              "), and the cropper of that graph is handed, at the launch, the corners the launch's settings "
              "hold for the view it replaces: it would ask nobody, and draw or read the scoreboard at them; "
              "frame the view with a rink mask of a selected time, which is made in passes, or from settings "
              "that hold no corners";
        const FirstPicture at_the_picture = AtTheFirstPicture(use->read, ReadSelectorEnvironment()).does;
        if (at_the_picture == FirstPicture::kSavesTheZeros || at_the_picture == FirstPicture::kAsksNobody)
          return "a scoreboard without corners behind a view framed again, with nobody to ask: the launch draws or "
                 "reads a scoreboard, and Program of " +
              name + " would find no corners for it at its first picture once its view is framed again (" +
              seen.why +
              "); no launch of the one application has played that with prompts disabled or in a detached run";
      }
    }
  } catch (const std::exception& error) {
    return "a launch the AMD launcher refuses: Program startup configuration: " + std::string(error.what());
  }
  return std::nullopt;
}

// The calibration's reference as the application's configurator leaves it (CalibrationLaunch.h).
absl::StatusOr<YAML::Node> ReferenceAsConfigured(const ProgramLaunch& launch) {
  static constexpr char kKey[] = "stitching.stitch_frame_time";
  const hm::config::ProgramConfiguration& resolved = launch.Restored();
  const auto bound = hm::stitching::checked_stitch_frame_reference(launch.saved);
  if (!bound.ok())
    return bound.status();
  YAML::Node document(YAML::NodeType::Map);
  if (*bound && !TheLaunchNames(resolved, kKey)) {
    document["stitching"]["stitch_frame_time"] = **bound;
    return document;
  }
  if (const auto layered = get_node(resolved.values, kKey))
    document["stitching"]["stitch_frame_time"] = YAML::Clone(*layered);
  return document;
}

bool TheCalibrationKeepsItsGraph(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (!seen.in_its_own_graph)
    return false;
  // The pace: the line's own word, else the settings' as the application reads it. What does not read as a
  // YAML boolean is no pace.
  bool paced = line.paced;
  if (!paced) {
    try {
      const auto realtime = get_node(launch.configuration.values, "playback.realtime");
      paced = realtime && realtime->as<bool>();
    } catch (const std::exception&) {
    }
  }
  // The start: the line's, else the settings'. One that does not resolve is not known to be after the
  // recording's beginning.
  uint64_t start_ns = 0;
  if (line.start_ns) {
    start_ns = *line.start_ns;
  } else if (const auto start = hm::program::ResolveProgramPlaybackStart(launch.configuration); start.ok()) {
    start_ns = *start;
  }
  // The reference: the line's, else the one the configurator leaves in the document it loads, which is the
  // saved claim's where the calibration has one and the layers' where it has none (ReferenceAsConfigured).
  int64_t reference_ns = 0;
  try {
    if (line.reference) {
      reference_ns = hm::stitch_frame_time_to_nanoseconds(*line.reference);
    } else if (const auto configured = ReferenceAsConfigured(launch); configured.ok()) {
      if (const auto reference = calibration::ReferenceTime(*configured); reference.ok())
        reference_ns = *reference;
    }
  } catch (const std::exception&) {
  }
  // The application's own rule, asked as it asks it of a stage with one pipeline that calibrates and has not
  // been made again (CalibrationRecord.cpp, RecordOf).
  return hm::pipeline_internal::stitch_frame_rewind_candidates(start_ns, reference_ns, {{true, false, false}}, paced)
      .empty();
}

std::optional<std::string> ScaledWindowOnAKeptGraph(const ProgramLaunch& launch, bool scaled, bool kept) {
  if (!scaled || !kept)
    return std::nullopt;
  return "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the "
         "application keeps: " +
      launch.game.filename().string() + " would be calibrated in the launch's own graph, with the scaled window on it";
}

std::optional<std::string> ViewEditOrPromptOnAKeptGraph(
    const ProgramLaunch& launch,
    const SeenCalibration& seen,
    bool archived_or_managed,
    bool kept,
    bool under_outputs) {
  if (!kept || (!archived_or_managed && !under_outputs))
    return std::nullopt;
  const std::string name = launch.game.filename().string();
  const auto prompted = [&] {
    return PromptsOf(PromptsTheEnvironmentAsksFor(), ReadPromptedCalibration(launch, seen)).Any();
  };
  if (archived_or_managed) {
    const char* outputs = ", with an archive on it or in a managed run: ";
    if (seen.reframes)
      return std::string("framing a saved alignment again in a graph the application keeps") + outputs + name +
          " would be framed again (" + seen.why +
          ") in the launch's own graph, which then goes on playing with its outputs";
    if (prompted())
      return std::string("calibrating with a prompt in a graph the application keeps") + outputs + name +
          " would be calibrated in the launch's own graph (" + seen.why +
          ") and asked its operator's answer there, and the graph then goes on playing with its outputs";
    return std::nullopt;
  }
  // Under a preview alone. What the second part of unit 30m plays there calibrates at the rotation its game
  // has, and the games it makes an alignment of hold no corners of their scoreboard.
  if (!prompted())
    return std::nullopt;
  // A turn in a kept graph. A view framed again on a launch that turns was refused before this is asked.
  if (seen.turns) {
    const std::string turn = WhyItTurns(seen.turn);
    return "calibrating with a prompt on a launch that turns the saved output in a graph the application keeps, "
           "under a preview: " +
        name + " would be calibrated in the launch's own graph (" + (seen.why == turn ? turn : seen.why + "; " + turn) +
        ") and asked its operator's answer there; no launch has played one";
  }
  // A new alignment in a kept graph, where the launch's settings hold four real corners of its scoreboard:
  // the configurator does not take the saved output out of its document before every new alignment, and
  // which it does is not asked here.
  if (seen.solves && ResolvesRealCorners(launch))
    return "calibrating with a prompt on a launch that makes its alignment in a graph the application keeps, "
           "under a preview, where the launch's settings hold four real corners of its scoreboard: " +
        name + " would be calibrated in the launch's own graph (" + seen.why +
        ") and asked its operator's answer there; the cropper and the stitcher of that graph may be handed "
        "corners of the output the launch replaces, which new alignments retire them first is not asked here, "
        "and no launch has played one";
  return std::nullopt;
}

std::optional<std::string> CornersOfTheViewReplaced(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    const std::optional<std::string>& layout_frame) {
  if (!seen.reframes || !seen.in_its_own_graph || !ResolvesRealCorners(launch))
    return std::nullopt;
  const std::string framed = launch.game.filename().string() +
      " would be framed again in the graph the launch asks for (" + seen.why + "), and the ";
  // The cropper's picture for the layout's editor, on Program's line: the application takes the variable for
  // a request where its value begins with `/`.
  if (!line.calibration_only && layout_frame && !layout_frame->empty() && layout_frame->front() == '/')
    return "the picture a paused run keeps for the scoreboard's layout behind a view framed again in the launch's "
           "own graph: " +
        framed +
        "cropper of that graph is handed, at the launch, the corners the launch's settings hold for the view it "
        "replaces: a pause would keep the picture inside them, of the view the launch frames; frame the view "
        "with a rink mask of a selected time, which is made in passes, or from settings that hold no corners";
  // The stitcher's untoned corners: a reading layout in use, and a stitch that tones its panorama, which a
  // ten-bit one does. The depth is asked last: under `auto` it reads the cameras' headers.
  if (!ReadsWithALayout(launch))
    return std::nullopt;
  const auto precision = PrecisionOfTheLaunch(launch);
  if (precision.ok() && precision->ten_bits && !*precision->ten_bits)
    return std::nullopt;
  return "leaving the corners of the view a launch replaces untoned on the view it frames: " + framed +
      "stitcher of that graph is given, at the launch, the corners the launch's settings hold for the view it "
      "replaces, to leave untoned for the reader of its scoreboard: their region of the new view would stay "
      "untoned; frame the view with a rink mask of a selected time, which is made in passes, or from settings "
      "that hold no corners";
}

std::optional<std::string> CalibrationFrameOutsideRecording(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (!seen.Calibrates() || line.forced)
    return std::nullopt;
  const auto seconds_of = [](double seconds) { return absl::StrFormat("%.3f s", seconds); };
  try {
    // As the configurator resolves the launch: the mask's time is one of the choices it takes back first.
    const YAML::Node& document = launch.Restored().values;
    const auto saved = hm::program::HasSavedProgramCalibrationSources(launch.saved);
    if (!saved.ok() || !*saved)
      return std::nullopt;
    // Source starts other than the ones the saved offsets were made for: the cameras are synchronized
    // again (GatherCalibrationPlaylists).
    const auto asked =
        hm::stitching::ReadCameraSourceStarts(get_node(document, "stitching.input_start_times").value_or(YAML::Node()));
    const auto made = hm::stitching::ReadCameraSourceStarts(
        get_node(document, "game.stitching.input_start_times").value_or(YAML::Node()));
    if (!asked.ok() || !made.ok() || *asked != *made)
      return std::nullopt;
    // The reference, as the application has it: the line's, else the one the configurator leaves in the
    // document it loads, which is the saved claim's where the calibration has one and the layers' where it
    // has none (ReferenceAsConfigured). And the time of a mask that is made, where it is a selected one.
    int64_t reference_ns;
    std::string reference_text;
    if (line.reference) {
      reference_ns = hm::stitch_frame_time_to_nanoseconds(*line.reference);
      reference_text = "--stitch-frame-time " + *line.reference;
    } else {
      const auto configured = ReferenceAsConfigured(launch);
      if (!configured.ok())
        return std::nullopt;
      const auto reference = calibration::ReferenceTime(*configured);
      if (!reference.ok())
        return std::nullopt;
      reference_ns = *reference;
      reference_text = "stitching.stitch_frame_time " +
          hm::get_node_value(*configured, "stitching.stitch_frame_time", std::string());
    }
    std::optional<int64_t> mask_ns;
    std::string mask_text;
    if (seen.masks) {
      const auto selection = hm::stitching::read_rink_mask_frame_time(document);
      if (!selection.ok())
        return std::nullopt;
      // The reader gives the time as it has parsed it; an automatic mask has none.
      mask_ns = hm::stitching::ParseRinkMaskFrameTime(*selection).value();
      mask_text = *selection;
    }
    // The cameras as the game saves them, which the question above has found there: each one's chapters,
    // and its offset cut at the rate of its first chapter, as the configurator cuts it. A chapter that does
    // not read says nothing here, at its header or at its length below.
    struct Camera {
      std::vector<std::string> files;
      uint64_t offset_ns;
    };
    std::vector<Camera> cameras;
    YAML::Node copy = YAML::Clone(launch.saved);
    const YAML::Node offsets = hm::stitching::ensure_game_frame_offsets_node(copy);
    for (const std::string side : {"left", "right"}) {
      std::vector<std::string> files;
      const YAML::Node chapters = get_node(launch.saved, "game.videos." + side).value();
      for (const auto& chapter : chapters)
        files.push_back((launch.game / chapter.Scalar()).string());
      const auto format = hm::stitching::ReadCameraTrackFormat(files.at(0));
      if (!format.ok())
        return std::nullopt;
      const auto cut =
          hm::media::CutFrameOffset(hm::get_node_value<double>(offsets, side, 0.0), format->fps_n, format->fps_d);
      if (!cut)
        return std::nullopt;
      cameras.push_back({std::move(files), *cut});
    }
    const std::string of_the_game =
        " that the saved cameras of " + launch.game.filename().string() + " have behind their saved offsets)";
    // The reference pair of a reference from the end (PipelineApplication::configureInstances).
    if (reference_ns < 0) {
      double duration = std::numeric_limits<double>::max(), interval = 0;
      bool read = true;
      for (const Camera& camera : cameras) {
        const auto recording = hm::stitching::CameraRecordingWindowAt(
            camera.files, double(camera.offset_ns) / GST_SECOND, std::numeric_limits<double>::max());
        if (!recording.ok()) {
          read = false;
          break;
        }
        duration = std::min(duration, recording->duration_seconds);
        interval = std::max(interval, 1.0 / recording->fps);
      }
      if (read) {
        const double reference = duration + double(reference_ns) / GST_SECOND;
        if (reference < 0 || reference >= duration || duration < interval)
          return "a calibration whose reference frame is outside the recording: First calibration frame is "
                 "outside the synchronized recording (" +
              reference_text + ", counted from the end of the " + seconds_of(duration) + of_the_game;
      }
    }
    // The cameras' common length behind their offsets, as the chapters' frames give it and the application
    // remembers them, read as far as a place below needs it (RecordingLength.h): a place is inside once the
    // chapters read so far pass it by a second, from each camera's first chapter on, and the whole length,
    // which is nothing where a chapter does not read, is read only where they do not, for the test and the
    // words as they were.
    std::vector<RecordedCamera> recorded;
    for (const Camera& camera : cameras)
      recorded.push_back({camera.files, camera.offset_ns});
    RecordingLength recording(std::move(recorded));
    // Where a pipeline that calibrates is put for a reference that is not counted from the end: at the
    // reference, or where the launch plays from if the reference is the recording's beginning. Certain to
    // have no pair at or past the chapters' length (the header has why).
    if (reference_ns >= 0 && (seen.solves || seen.in_its_own_graph)) {
      uint64_t start_ns = 0;
      std::string start_text = "--start-time";
      if (line.start_ns) {
        start_ns = *line.start_ns;
      } else {
        const auto output = hm::program::ResolveProgramOutputConfig(launch.configuration);
        if (!output.ok())
          return std::nullopt;
        start_ns = output->start_ns;
        start_text = "playback.start_seconds";
      }
      const uint64_t place = hm::pipeline_internal::stitch_frame_initial_position(start_ns, reference_ns, true, false);
      if (!recording.CertainlyPasses(place)) {
        const auto duration = recording.Whole();
        if (!duration)
          return std::nullopt;
        if (place >= *duration)
          return "a calibration whose reference frame is outside the recording: First calibration frame is "
                 "outside the synchronized recording (" +
              (reference_ns != 0
                   ? reference_text
                   : "the launch's start, " + start_text + " at " + seconds_of(double(start_ns) / GST_SECOND) +
                       ", where a calibration whose reference is the recording's beginning takes "
                       "its first pair") +
              ", at or past the end of the " + seconds_of(double(*duration) / GST_SECOND) + of_the_game;
      }
    }
    // The frame of a mask of a selected time (the same function, for the mask's pass). A time is inside a
    // recording that passes its size, counted from either end (hm::stitching::ResolveRinkMaskFrameTime).
    if (mask_ns) {
      const uint64_t size = *mask_ns < 0 ? uint64_t(-(*mask_ns + 1)) + 1 : uint64_t(*mask_ns);
      if (!recording.CertainlyPasses(size)) {
        const auto chapters = recording.Whole();
        if (!chapters)
          return std::nullopt;
        const uint64_t duration = *chapters;
        const auto place = hm::stitching::ResolveRinkMaskFrameTime(*mask_ns, duration);
        if (!place.ok())
          return "a calibration whose rink mask's frame is outside the recording: " +
              std::string(place.status().message()) + " (stitching.rink_mask_frame_time " + mask_text + ", in the " +
              seconds_of(double(duration) / GST_SECOND) + of_the_game;
      }
    }
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> ChoiceIsNotTheSavedCalibrations(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  const auto shown = [](const hm::stitching::ControlPointFiltering& filtering) {
    return std::string("{epipolar-ransac=") + (filtering.epipolar_ransac ? "true" : "false") +
        ", homography-consistency=" + (filtering.homography_consistency ? "true" : "false") + "}";
  };
  try {
    // As the configurator resolves the launch: a choice an earlier calibration generated into the game's
    // settings is taken back first, and the layers then give the launch's.
    const YAML::Node& document = launch.Restored().values;
    const std::string name = launch.game.filename().string();
    // The launch's own: a matcher or a filtering that does not read is the solve's to refuse.
    const auto named = get_node(document, "stitching.control_point_matcher");
    const auto matcher =
        hm::stitching::ParseControlPointMatcher(named && named->IsScalar() ? named->Scalar() : std::string());
    const auto filtering = hm::stitching::read_control_point_filtering(document);
    if (!matcher.ok() || !filtering.ok())
      return std::nullopt;
    // The selection's method the launch's layers resolve. The library writes it into the game's file
    // wherever it is not the one the saved calibration was made with, so that both the claim's validation
    // and the comparison with the canvas record see it.
    const auto selection = hm::stitching::read_control_point_selection(document);
    if (!selection.ok())
      return std::nullopt;
    const std::string status =
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.status", std::string());
    const bool pending = status == "pending";
    // Two lines put the game under a new owner before anything reads its saved claim: a forced line that
    // names no owner stages a new capture, and a line whose reference is another time than the game's
    // publishes the game as pending. What the saved claim holds is nothing to either.
    const bool new_owner = (line.forced && !line.owner) || seen.another_reference;
    // The stitching benchmark's line plays the saved maps and makes nothing: the configurator neither writes
    // the launch's choices into the game there nor reserves them, and the library reads a complete game's
    // method that names none as the saved calibration's own. So the method is not compared on that line, and
    // no claim is validated for it. A line that names the method there is the benchmark's own rule's to
    // refuse (StitchingBenchmarkOverridesTheCalibration).
    const bool stitching_benchmark = line.benchmark && !line.detection;
    // A COMPLETE GAME'S METHOD THAT DOES NOT READ. The library reads a complete game's method from the game's
    // own setting, else from the claim of the saved owner, else from a view request's record, and takes the
    // method of then where none of them has one (hm::stitching::read_saved_control_point_selection). The
    // application reads it so of every complete game once the game is claimed: the configurator for the
    // view it compares the launch with (Configurator::complete_configuration), the library's preparation of
    // the launch's choices, and the comparison of the saved maps' record. A claim whose method is null or no
    // method's name ends the launch there. Said here first, in the library's words.
    if (status == "complete" && !new_owner) {
      if (const auto reads = hm::stitching::read_saved_control_point_selection(launch.saved); !reads.ok())
        return "a launch the application's configurator refuses: " + std::string(reads.status().message());
    }
    // The saved calibration's own: the claim of the saved state's owner, else the canvas record.
    std::optional<hm::stitching::ControlPointMatcher> saved_matcher;
    std::optional<hm::stitching::ControlPointFiltering> saved_filtering;
    std::optional<hm::stitching::ControlPointSelection> saved_selection;
    // Whether the saved calibration's claim records the method itself. One from before the method was
    // recorded was reserved with the method of then, and the library takes it so; but it does not hold a
    // launch to that method: it records the launch's own in such a claim (the selection's rule below).
    bool selection_recorded = true;
    bool claimed = false;
    const auto owner = get_node(launch.saved, "hstream_ui.stitching_calibration.invalidation_id");
    const auto claim = get_node(launch.saved, "hstream_ui.stitching_calibration.backend_generation");
    const auto claimant =
        get_node(launch.saved, "hstream_ui.stitching_calibration.backend_generation.invalidation_id");
    if (owner && owner->IsScalar() && !owner->Scalar().empty() && claim && claim->IsMap() && claimant &&
        claimant->IsScalar() && claimant->Scalar() == owner->Scalar()) {
      claimed = true;
      const YAML::Node reserved = (*claim)["control_point_matcher"];
      if (reserved.IsDefined() && reserved.IsScalar()) {
        const auto parsed = hm::stitching::ParseControlPointMatcher(reserved.Scalar());
        if (parsed.ok())
          saved_matcher = *parsed;
      }
      const YAML::Node filters = (*claim)["control_point_filtering"];
      if (filters.IsDefined() && filters.IsMap()) {
        const YAML::Node epipolar = filters["epipolar_ransac"], homography = filters["homography_consistency"];
        if (epipolar.IsDefined() && epipolar.IsScalar() && homography.IsDefined() && homography.IsScalar())
          saved_filtering = hm::stitching::ControlPointFiltering{epipolar.as<bool>(), homography.as<bool>()};
      }
      // A claim from before the selection's method was recorded was reserved with the method of then, as the
      // library's own validation of a claim takes it; a method that is null is none to the library's
      // reservation, which records a launch's own in its place. A claim that names no matcher is no whole
      // claim, and has no method to compare either.
      const YAML::Node method = (*claim)["control_point_selection"];
      const bool no_method = !method.IsDefined() || method.IsNull();
      if (method.IsDefined() && method.IsScalar()) {
        const auto parsed = hm::stitching::ParseControlPointSelection(method.Scalar());
        if (parsed.ok())
          saved_selection = *parsed;
      } else if (saved_matcher && no_method) {
        saved_selection = hm::stitching::ControlPointSelection::kLegacy;
        selection_recorded = false;
      }
      // A CLAIM'S METHOD THAT DOES NOT READ, where the launch's choices are reserved under the claim's owner
      // again: for a pending calibration, for a solve the start-up sees (a complete game's capture is bound
      // to its owner), and on a line that names that owner. The library's reservation validates the claim
      // there and reads the claim's own method, which ends the launch once the game is claimed. Said here
      // first, in the library's words.
      if (!no_method && !new_owner && !stitching_benchmark &&
          (line.owner ? *line.owner == owner->Scalar() : (pending || seen.solves))) {
        YAML::Node claimed_method;
        claimed_method["stitching"]["control_point_selection"] = YAML::Clone(method);
        if (const auto reads = hm::stitching::read_control_point_selection(claimed_method); !reads.ok())
          return "a launch the application's configurator refuses: " + std::string(reads.status().message());
      }
    } else {
      const auto record = hm::stitching::HuginProject::ReadCanvasProvenanceAtDirectory(
          hm::game_storage::StateDirectory(launch.game));
      if (!record.ok() || !*record || !(*record)->control_point_matcher)
        return std::nullopt;
      saved_matcher = *(*record)->control_point_matcher;
      saved_filtering = (*record)->control_point_filtering.value_or(
          hm::stitching::LegacyControlPointFiltering(*saved_matcher));
      saved_selection = (*record)->control_point_selection.value_or(hm::stitching::ControlPointSelection::kLegacy);
    }
    // A calibration made from manual control points has no filtering and no selection's method to compare.
    const auto manual = get_node(document, "stitching.manual_control_points");
    if (manual && !manual->IsNull()) {
      saved_filtering.reset();
      saved_selection.reset();
    }
    if (stitching_benchmark)
      saved_selection.reset();
    // What a line names to play the saved calibration as it is, or to make a pending one with the method it
    // was reserved or begun with, where one setting does that: the selection's method, which the library
    // writes into the game's file for a launch whose layers resolve another.
    std::string asked, saved, remedy;
    bool selection_differs = false;
    if (saved_matcher && *saved_matcher != *matcher) {
      asked = std::string("the matcher ") + hm::stitching::ControlPointMatcherName(*matcher);
      saved = std::string("the matcher ") + hm::stitching::ControlPointMatcherName(*saved_matcher);
    } else if (saved_filtering && *saved_filtering != *filtering) {
      asked = "the control points' filtering " + shown(*filtering);
      saved = "the control points' filtering " + shown(*saved_filtering);
    } else if (saved_selection && *saved_selection != *selection) {
      asked = std::string("the control points' selection ") + hm::stitching::ControlPointSelectionName(*selection);
      saved =
          std::string("the control points' selection ") + hm::stitching::ControlPointSelectionName(*saved_selection);
      remedy = std::string("; a line that names stitching.control_point_selection=") +
          hm::stitching::ControlPointSelectionName(*saved_selection) +
          (pending ? " makes the pending calibration with that method" : " plays the saved calibration as it is");
      selection_differs = true;
    } else {
      return std::nullopt;
    }
    // A line whose reference is another time than the game's, forced or not: the configurator reserves the
    // launch's choices under a new owner there and supersedes nothing, but the launch plays nothing. One that
    // was not forced solved at the new reference, framed the alignment again in a pass of its own, made its
    // mask in a third pass, and ended there by the application's count of preparation passes (a launch
    // showed it, at the saved maps' canvas width). The forcing word does not reach the pass that frames
    // again, and no launch has played a forced line of another reference: it is refused with the other.
    if (seen.another_reference)
      return "calibrating again at another reference with another choice than the saved calibration's: the launch "
             "asks for " +
          asked + " and the saved calibration of " + name + (claimed ? " was reserved with " : " was made with ") +
          saved +
          ": on such a line the application solves, frames the alignment again in a pass of its own, makes the "
          "mask in a third pass, and its count of preparation passes then ends the launch";
    // A forced line of the game's own reference. One that names no owner: its clean removes the saved output
    // first, and the configurator reserves the launch's choices under a new owner. The launch makes the
    // calibration again with its own choices (unit 30e). A forced line that names the saved calibration's
    // owner is not such a line: the configurator stages a new owner only where the line names none, so it
    // reserves the line's choices under the named owner, and the library refuses them there wherever that
    // owner's claim records another choice, once the game is claimed and before the forced clean: nothing of
    // the game is removed. Said here first, in those words. Where the library does not refuse, the forced
    // clean runs under the named owner and the calibration is made with the launch's choices: a claim that
    // records no method takes the launch's, and where the saved owner has no claim there is none to reserve
    // against. (An owner that is not the saved calibration's is SavedCalibrationBindsAnother's to refuse.)
    if (line.forced) {
      const bool reserved_against =
          claimed && line.owner && *line.owner == owner->Scalar() && (selection_recorded || !selection_differs);
      if (!reserved_against)
        return std::nullopt;
      return "a launch the application's configurator refuses: Stitching backend choices were superseded for "
             "this calibration generation (the launch asks for " +
          asked + " and the saved calibration of " + name + " was reserved with " + saved + ")";
    }
    // A claim that records no method, and a launch that resolves another than the method of then. The
    // configurator does not refuse that launch: the library records the launch's method in such a claim,
    // and the calibration is made again with it, or its pending solve goes on with it. On a line that is
    // not forced no launch of the one application has made a calibration again for another choice: refused
    // in words of its own, which say what the configurator would do.
    if (claimed && selection_differs && !selection_recorded)
      return "calibrating for a selection's method the saved calibration does not record: the launch asks for " +
          asked + ", and the saved calibration of " + name + " was reserved before the method was recorded, with " +
          saved + ": the application's configurator would record the launch's method under that reservation, and " +
          (pending ? "the pending calibration would be made with it" : "the calibration would be made again with it") +
          remedy;
    if (claimed)
      return "a launch the application's configurator refuses: Stitching backend choices were superseded for "
             "this calibration generation (the launch asks for " +
          asked + " and the saved calibration of " + name + " was reserved with " + saved + remedy + ")";
    // Without a claim the configurator makes the alignment again. Its rink mask is published only where
    // the game's saved output is not another complete one, or its calibration is pending.
    const auto output = get_node(launch.saved, "rink.stitched_output_generation");
    const std::string why = output && !output->IsNull() && !pending
        ? "the alignment made again could not publish its rink mask, because the game's saved output is "
          "complete and its calibration is not pending"
        : "no launch of the one application has made a calibration again for another choice";
    return "calibrating again for another choice of the calibration: the launch asks for " + asked +
        " and the saved calibration of " + name + " was made with " + saved + ", by its canvas record: " + why + remedy;
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> CountIsNotTheSavedGames(
    const ProgramLaunch& launch,
    const CalibratingLine&,
    const SeenCalibration& seen) {
  try {
    const YAML::Node& document = launch.configuration.values;
    const std::string name = launch.game.filename().string();
    // What the configurator reads for every launch that has a stitcher.
    const auto reads = hm::stitching::saved_or_environment_stitching_calibration_frame_count(document);
    if (!reads.ok())
      return "a calibration's frame count that does not read: " + std::string(reads.status().message());
    // The launch's own count, by the canonical key as the settings resolve it, read as the configurator
    // reads a count it compares.
    const auto count_of = [](const YAML::Node& value) {
      YAML::Node only;
      only["stitching"]["calibration_frame_count"] = YAML::Clone(value);
      return hm::stitching::persisted_stitching_calibration_frame_count(only);
    };
    // A reference by the line that is another time than the game's: the count the configurator then saves.
    if (seen.another_reference) {
      const auto saved = hm::stitching::saved_or_environment_stitching_calibration_frame_count(launch.saved);
      const auto own = get_node(document, "stitching.calibration_frame_count");
      if (saved.ok() && own) {
        const auto asked = count_of(*own);
        if (asked.ok() && *asked != *saved) {
          const char* environment = std::getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
          const std::string from =
              get_node(launch.saved, "hstream_ui.stitching_calibration.frame_count") ? "the game's saved calibration"
              : get_node(launch.saved, "stitching.calibration_frame_count")
                  ? "the game's own stitching.calibration_frame_count"
                  : environment && *environment ? "HM_STITCH_CALIBRATION_FRAME_COUNT" : "the baseline";
          return "a calibration's frame count that a reference by the line would save as another: for a "
                 "reference that is another time than the game's, the application's configurator saves a "
                 "pending calibration of " +
              std::to_string(*saved) + " frame pairs for " + name + " (" + from + ") and the launch asks for " +
              std::to_string(*asked) + " (stitching.calibration_frame_count as its settings resolve it)";
        }
      }
    }
  } catch (const std::exception& error) {
    return "a launch the AMD launcher refuses: Program startup configuration: " + std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> SavedCalibrationBindsAnother(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  const auto refused = [](const absl::Status& status) {
    return "a launch the application's configurator refuses: " + std::string(status.message());
  };
  try {
    const std::string owner =
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.invalidation_id", std::string());
    const std::string status =
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.status", std::string());
    // The owner on a forced line: the forced clean runs under it, for a calibration that is pending alone.
    if (line.forced && line.owner) {
      const absl::Status pending = hm::stitching::validate_pending_stitching_invalidation(launch.saved, *line.owner);
      if (!pending.ok())
        return refused(pending);
    }
    // The owner on a line whose reference is another time than the one a calibration that is not complete
    // is bound to.
    if (line.reference && line.owner && seen.another_reference && status != "complete") {
      const auto bound = hm::stitching::checked_stitch_frame_reference(launch.saved);
      if (bound.ok() && *bound)
        return refused(absl::AbortedError("Stitch-frame time differs from the reserved calibration reference"));
    }
    // The launch's reference: the line's first, as the configurator sets its document to it before it reads
    // anything, and else the one the configurator leaves in the document it loads, which is the saved
    // claim's where the calibration has one and the layers' where it has none (ReferenceAsConfigured). A
    // game the library's checked reader refuses is refused at that load, in the reader's words.
    std::optional<int64_t> reference;
    if (line.reference) {
      reference = hm::stitch_frame_time_to_nanoseconds(*line.reference);
    } else {
      const auto configured = ReferenceAsConfigured(launch);
      if (!configured.ok())
        return refused(configured.status());
      if (const auto resolved = hm::stitching::private_stitch_frame_time(*configured); resolved.ok())
        reference = *resolved;
    }
    // The game's own reference, on a launch that captures without an owner.
    if (seen.solves && !seen.another_reference && owner.empty() &&
        get_node(launch.saved, "stitching.stitch_frame_time")) {
      const auto own = hm::stitching::private_stitch_frame_time(launch.saved);
      if (own.ok() && reference && *own != *reference)
        return refused(
            absl::FailedPreconditionError(
                "The calibration reference differs from the saved game. Use --stitch-frame-time to replace it."));
    }
    // What a capture under the saved claim is bound to: its reference and its playback start. The library
    // binds a calibration that is pending, but for one that waits for its mask alone with its files marked
    // as removed; a complete one that captures again is marked pending by the configurator first.
    const std::string claimant = hm::get_node_value(
        launch.saved, "hstream_ui.stitching_calibration.backend_generation.invalidation_id", std::string());
    const bool captures_again = status == "complete" && seen.solves;
    // A forced line stages a new owner, which is bound to nothing yet, unless it names the saved one: then
    // the capture is the claim's.
    const bool new_owner = line.forced && !line.owner;
    if (!owner.empty() && claimant == owner && !new_owner && !seen.another_reference &&
        (status == "pending" || captures_again) && reference) {
      uint64_t start_ns = 0;
      if (line.start_ns) {
        start_ns = *line.start_ns;
      } else {
        const auto output = hm::program::ResolveProgramOutputConfig(launch.configuration);
        if (!output.ok())
          return std::nullopt;
        start_ns = output->start_ns;
      }
      YAML::Node game = YAML::Clone(launch.saved);
      if (captures_again) {
        // As the configurator marks a complete calibration whose input it captures again.
        YAML::Node calibration = game["hstream_ui"]["stitching_calibration"];
        calibration["status"] = "pending";
        calibration["rink_mask_status"] = "pending";
        calibration["stale_from"] = "input";
        calibration["artifacts_invalidated"] = true;
      }
      if (const absl::Status bound = hm::stitching::bind_stitching_capture_reference(game, owner, *reference, start_ns);
          !bound.ok())
        return refused(bound);
    }
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> CalibratingLaunchNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const std::filesystem::path& config_directory,
    bool calibrates,
    bool turns_alone) {
  // What the line names: the closed table for a launch the start-up sees calibrate or turn the saved output,
  // with the value of each of its keys as the application reads it; the wider rule of a line that plays for
  // one it does not. And its sinks and sources by its two options alone, whatever the line: what is shaped
  // below is then what the application shapes.
  // A player scan's line was asked what it names by its own rule (ScanLaunch.h).
  const bool writes = calibrates || turns_alone;
  if (!line.scan)
    if (const auto named =
            writes ? CalibrationNamesOutsideItsTable(launch, line, turns_alone) : CalibratingLineNamesMore(launch))
      return named;
  // A materialization's line (unit 31f) retains a plan's frames and solves nothing. The control points'
  // selection is a key of the closed table for a line that solves (unit 30e); no launch has retained a plan's
  // frames with the key named, and that line stays refused it by name, as it was before the table had the key.
  if (line.materializes && TheLaunchNames(launch.configuration, kControlPointSelection))
    return std::string("calibrating: the launch's options or overlay name ") + kControlPointSelection +
        ", how a solve selects its control points, and a line that only retains a frame plan's frames solves "
        "nothing: the line without the key retains them";
  // The stitching benchmark's line names of the calibration only what the benchmark varies: the configurator
  // turns down any other setting of it, once the game is claimed and before it writes.
  if (line.benchmark && !line.detection)
    if (const auto overridden = StitchingBenchmarkOverridesTheCalibration(launch))
      return overridden;
  if (writes)
    if (const auto unread = CalibrationValueDoesNotRead(launch, line))
      return unread;
  // The main window's settings of a launch that calibrates that are no calibration's: its constants at
  // their one value, and each playing setting as the application reads it (WindowCalibration.h). A launch
  // that only turns the saved output is asked the readers too (unit 30n): the configurator drops the saved
  // mask, the still and the corners of such a launch before it reads the second group of its settings, the
  // tone among them, so a value there that does not read would end the launch with the game written. It is
  // not asked the constant: the sound's switch on a turn is the closed table's, 0 or 1, read above.
  const bool turns_a_playback = turns_alone && !line.benchmark && !line.scan && !line.materializes;
  if (calibrates || turns_a_playback) {
    if (const auto window = WindowCalibrationNotOpened(
            launch,
            !line.calibration_only,
            line.forced,
            /*stitched_archive=*/line.sinks.count("ENCODE_STITCHED_FILE") != 0,
            config_directory,
            line.job,
            /*turns=*/!calibrates))
      return window;
  } else if (!line.benchmark && !line.scan && !line.materializes) {
    // Two of those settings are refused by the application's own parsers whatever the launch does, behind the
    // claim: asked of a line that plays too.
    if (const auto parsers = ParsersRefuse(launch, !line.calibration_only, config_directory))
      return "a setting the application's parser refuses: " + *parsers;
  }
  // The desktop's constants at the one value its source writes: all six on a line that calibrates or turns
  // the saved output, which is given the closed table as a calibrating one is (unit 30c), the stitcher's own
  // preview on a line that plays.
  if (const auto constant = DesktopConstantIsAnother(launch, writes))
    return constant;
  if (const auto switched = LineNamesItsSinksOrSources(launch, line.benchmark, line.scan || line.materializes))
    return switched;
  if (const auto turned_down = LauncherTurnsDown(launch, line))
    return turned_down;
  const auto pipelines = PipelinesOf(launch, line);
  if (!pipelines.ok())
    return "a launch whose settings do not resolve: " + std::string(pipelines.status().message());
  for (const LaunchPipeline& made : *pipelines) {
    if (const auto refused =
            SidesRefuse(launch.Restored().values, made.pipeline, config_directory, made.tracks_a_recording))
      return "what an AMD side refuses once the game is claimed (" + made.what + "): " + *refused;
  }
  return std::nullopt;
}

} // namespace hm::application::amd
