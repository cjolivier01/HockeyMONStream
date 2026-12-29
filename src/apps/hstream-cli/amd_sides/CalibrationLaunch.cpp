// What the AMD start-up reads of a launch that may calibrate, before the application claims its game
// (CalibrationLaunch.h): the table of what such a line may name, the pipelines the launch can make as the
// application shapes them, the sides' rules asked of those, and the AMD launcher's checks before its drop.
// Nothing here writes anything, loads a plugin or opens a recording.
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <string_view>

#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {

constexpr char kSourcesBuilder[] = "create_multi_source_bin";
constexpr char kTrackerBuilder[] = "create_tracking_bin";

// Whether `path` is the key `root` or a key below it.
bool IsOrBelow(std::string_view path, std::string_view root) {
  return path.size() >= root.size() && path.substr(0, root.size()) == root &&
      (path.size() == root.size() || path[root.size()] == '.');
}

// Whether a section's switch is on, as model preparation reads one (Models.cpp): 0 and 1, or a YAML
// boolean; nothing is off; a switch that is neither counts as on.
bool On(const YAML::Node& flag) {
  if (!flag || flag.IsNull())
    return false;
  if (flag.IsScalar() && (flag.Scalar() == "0" || flag.Scalar() == "1"))
    return flag.Scalar() == "1";
  try {
    return flag.as<bool>();
  } catch (...) {
    return true;
  }
}

// Switches the `prefix` sections of a pipeline on where their `type` is one of `types` and off where it is
// another, as Configurator::enable_sections does for a line's sources and sinks: a section without a type
// is left as it is, and so is every section where the line names no type.
void EnableByType(YAML::Node pipeline, const std::string& prefix, const std::set<int>& types) {
  if (types.empty())
    return;
  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || entry.first.Scalar().rfind(prefix, 0) != 0)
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
  constexpr int kLaunchRank = 3;
  for (const auto& [path, rank] : launch.configuration.ranks) {
    if (rank >= kLaunchRank && !CalibratingLineMayName(path))
      return "calibrating: the launch's options or overlay name " + path +
          ", a setting the stitching's calibration of " + launch.game.filename().string() +
          " is made from, and a line that may calibrate names only those its table opens";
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
    if (line.calibration_only)
      hm::pipeline_internal::configure_stitching_calibration_pipeline(own, line.with_mask);
    pipelines.push_back({"the launch's own graph", own});
    if (line.MakesMask()) {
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
  std::vector<NvDsSourceConfig> places(1);
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || entry.first.Scalar().rfind("source", 0) != 0 || !entry.second.IsMap())
      continue;
    NvDsSourceConfig& place = places.back();
    for (const auto& item : entry.second) {
      if (!item.first.IsScalar())
        continue;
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
  // `dewarperN` is read into the Nth place, whatever is there.
  for (const auto& entry : pipeline) {
    static constexpr std::string_view kDewarper = "dewarper";
    if (!entry.first.IsScalar() || entry.first.Scalar().rfind(kDewarper, 0) != 0 || !entry.second.IsMap())
      continue;
    const std::string number = entry.first.Scalar().substr(kDewarper.size());
    if (number.empty() || number.find_first_not_of("0123456789") != std::string::npos || number.size() > 3)
      continue;
    const unsigned at = static_cast<unsigned>(std::stoi(number));
    if (at < count)
      Read(entry.second["enable"], &places[at].dewarper_config.enable);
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

absl::Status TrackerRefusedIn(const YAML::Node& pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return absl::OkStatus();
  const YAML::Node section = pipeline["tracker"];
  if (!section.IsDefined() || !section.IsMap() || !On(section["enable"]))
    return absl::OkStatus();
  if (const YAML::Node detector = pipeline["primary-gie"];
      !detector.IsDefined() || !detector.IsMap() || !On(detector["enable"]))
    return Unsupported(kTrackerBuilder, "tracking without the detector");
  // As parse_tracker_yaml reads the three: the appearance switch as a boolean, else as 0 or 1.
  NvDsTrackerConfig tracker{};
  std::string batches;
  if (const YAML::Node reid = section["reid-enable"]; reid.IsDefined()) {
    try {
      tracker.reid_enable = reid.as<bool>();
    } catch (const std::exception&) {
      Read(reid, &tracker.reid_enable);
    }
  }
  Read(section["input-tensor-meta"], &tracker.input_tensor_meta);
  Read(section["sub-batches"], &batches);
  tracker.sub_batches = batches.data();
  return TrackerRefused(tracker);
}

std::optional<std::string> SidesRefuse(
    const YAML::Node& document,
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory) {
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
      if (const absl::Status every = models::ReadsEveryFrame(**detector); !every.ok())
        return Said(every);
      if (const absl::Status cache = RequireMiopenKernelCache(); !cache.ok())
        return Said(cache);
    }
    if (const absl::Status sources = SourcesRefusedIn(pipeline); !sources.ok())
      return Said(sources);
    if (const absl::Status tracker = TrackerRefusedIn(pipeline); !tracker.ok())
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
    const auto time = hm::stitching::read_rink_mask_frame_time(launch.configuration.values);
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

std::optional<std::string> SolveToolMissing() {
  const auto found = hm::stitching::HuginProject::ResolveExecutable("HM_PTO_GEN", "pto_gen");
  if (found.ok())
    return std::nullopt;
  return "calibrating without Hugin's tools: " + std::string(found.status().message());
}

std::optional<std::string> CalibratingLaunchNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const std::filesystem::path& config_directory) {
  if (const auto named = CalibratingLineNamesMore(launch))
    return named;
  if (const auto turned_down = LauncherTurnsDown(launch, line))
    return turned_down;
  const auto pipelines = PipelinesOf(launch.configuration.values, line);
  if (!pipelines.ok())
    return "a launch whose settings do not resolve: " + std::string(pipelines.status().message());
  for (const LaunchPipeline& made : *pipelines) {
    if (const auto refused = SidesRefuse(launch.configuration.values, made.pipeline, config_directory))
      return "what an AMD side refuses once the game is claimed (" + made.what + "): " + *refused;
  }
  return std::nullopt;
}

} // namespace hm::application::amd
