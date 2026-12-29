// What the AMD start-up reads of a launch that may calibrate, before the application claims its game
// (CalibrationLaunch.h): the table of what such a line may name, the pipelines the launch can make as the
// application shapes them, the sides' rules asked of those, and the AMD launcher's checks before its drop.
// Nothing here writes anything or loads a plugin. One question opens a recording, to read its chapters'
// headers: where a calibration's frames are (CalibrationFrameOutsideRecording).
// docs/gpu-backend-one-application-plan.md, unit 30a.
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
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/media/CutFrameOffset.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "src/apps/hstream-cli/ChapterLengths.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {

constexpr char kSourcesBuilder[] = "create_multi_source_bin";
constexpr char kTrackerBuilder[] = "create_tracking_bin";

// Whether `text` begins with `with`. A key of a map that is no scalar has no text, and begins with nothing.
bool Begins(std::string_view text, std::string_view with) {
  return text.substr(0, with.size()) == with;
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
  // below nought is no place: as an unsigned one it is past every place.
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

absl::Status TrackerRefusedIn(const YAML::Node& pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return absl::OkStatus();
  const YAML::Node section = pipeline["tracker"];
  if (!section.IsDefined() || !section.IsMap() || !On(section["enable"]))
    return absl::OkStatus();
  if (const YAML::Node detector = pipeline["primary-gie"];
      !detector.IsDefined() || !detector.IsMap() || !On(detector["enable"]))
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

std::optional<std::string> SolveToolMissing(const YAML::Node& document) {
  const auto missing = [](const char* variable, const char* tool) -> std::optional<std::string> {
    const auto found = hm::stitching::HuginProject::ResolveExecutable(variable, tool);
    if (found.ok())
      return std::nullopt;
    return "calibrating without Hugin's tools: " + std::string(found.status().message());
  };
  if (const auto none = missing("HM_PTO_GEN", "pto_gen"))
    return none;
  try {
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
    if (*renderer == hm::stitching::CanvasRenderer::kNative)
      return missing("HM_PANO_TRAFO", "pano_trafo");
    for (const auto& [variable, tool] : {std::pair{"HM_NONA", "nona"}, std::pair{"HM_ENBLEND", "enblend"}})
      if (const auto none = missing(variable, tool))
        return none;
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
    const auto time = hm::stitching::read_rink_mask_frame_time(launch.configuration.values);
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
    for (const auto* read : {&status, &from, &mask_status})
      if (!read->ok())
        return read->status();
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
    if (line.forced) {
      solve("--force-reconfigure");
    } else {
      const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
      if (!inputs.ok())
        return inputs.status();
      if (!inputs->has_sources) {
        solve("no saved cameras");
      } else if (!inputs->has_alignment) {
        solve("a file of the alignment is missing");
      } else if (another_reference) {
        solve("the line's reference is another time than the calibration's (--stitch-frame-time)");
      } else if (*status == "pending" && *from != "rink-mask") {
        solve("the calibration is pending from the stage " + (from->empty() ? std::string("input") : *from));
      } else if (stated && *status != "pending" && *status != "complete") {
        // A game without a saved state has no status and is calibrated by its files.
        solve("status " + (status->empty() ? std::string("none") : *status));
      } else if (makes_mask) {
        if (*status == "pending") {
          mask("the rink mask is pending");
        } else if (!inputs->has_mask) {
          mask("no saved rink mask");
        } else if (*mask_status == "pending" || *mask_status == "omitted") {
          mask("the rink mask is " + *mask_status);
        } else {
          const auto current = SavedMaskIsTheLaunchs(launch);
          if (!current.ok())
            return current.status();
          if (!*current)
            mask("the saved rink mask is of another frame time");
        }
      }
    }
    // A mask of a selected time is made in passes of their own, and so is the alignment before it.
    const bool passes = seen.masks && *time != "auto";
    seen.in_its_own_graph = seen.solves || seen.masks ? !passes : completion_asked;
    if (seen.why.empty() && completion_asked)
      seen.why = "a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)";
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
  return seen;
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

std::optional<std::string> CalibrationOfALaterPart(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    bool writes_or_shows,
    bool managed) {
  const std::string name = launch.game.filename().string();
  try {
    // A saved request to frame the alignment again, or a calibration left pending at that stage.
    if (hm::stitching::HasStitchingReframeIntent(launch.saved) ||
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "canvas")
      return "calibrating: the saved stitching calibration of " + name + " is not complete (a view edit is pending)";
    // Saved maps of another canvas width, where the alignment is kept: the configurator would publish a
    // request to frame it again. A launch that makes the alignment makes its canvas.
    if (!seen.solves) {
      hm::program::ProgramLaunchConfig read;
      read.game = launch.game;
      read.configuration = launch.configuration;
      const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(read);
      if (canvas.ok() && !*canvas)
        return "calibrating: the AMD launcher would calibrate " + name + " before it plays " +
            (line.calibration_only ? "its stitched panorama" : "Program") +
            " (the saved maps are of another canvas width)";
    }
    if (!seen.Calibrates())
      return std::nullopt;
    if (seen.in_its_own_graph && writes_or_shows)
      return "calibrating in the graph that plays, with an archive or a preview on it: " + name +
          " would be calibrated in the launch's own graph (" + seen.why + ")";
    if (managed)
      return "calibrating in a managed run: " + name + " would be calibrated before the run that is published (" +
          seen.why + ")";
    if (!line.calibration_only) {
      // A recording's replay on a launch that calibrates. What does not read is the playing line's question's.
      const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
      if (replay.ok() && replay->mode != hm::recording::ReplayMode::kOff)
        return "calibrating before a recording's replay: " + name +
            " would be calibrated before the launch that replays (" + seen.why + ")";
    }
    if (!line.calibration_only && seen.solves) {
      // A new alignment is a new stitched output, and the corners a game has saved are of the output it
      // replaces: the configurator retires them, and a launch that draws or reads the board then asks for
      // them at its first picture. Whether the launch draws or reads a board is the launcher's own question,
      // asked of the launch with the saved corners and without them: a game without corners is refused by
      // that question's own words, as on a line that plays.
      const auto with = hm::program::ProgramScoreboardUnselected(launch.configuration);
      if (!with.ok())
        return "a Program launch the AMD launcher refuses: " + std::string(with.status().message());
      if (!*with) {
        // A copy of the document of its own: an assignment to the copied handle would give the launch's own
        // document the copy's content, and what is taken out below would be gone from the launch.
        hm::config::ProgramConfiguration bare = launch.configuration;
        bare.values.reset(YAML::Clone(launch.configuration.values));
        // In a resolved document neither section is left empty by this, so neither is taken away.
        hm::remove_yaml_key_path(bare.values, {"rink", "scoreboard", "perspective_polygon"});
        hm::remove_yaml_key_path(bare.values, {"pipeline", "hmplaycropper", "scoreboard-perspective-polygon"});
        // The same question reads the same settings: one that does not answer without the corners is taken
        // for one that asks for them.
        if (hm::program::ProgramScoreboardUnselected(bare).value_or(true))
          return "selecting the scoreboard's corners: the launch draws or reads a scoreboard, and the new alignment "
                 "of " +
              name + " retires the corners the game has saved (" + seen.why + ")";
      }
    }
  } catch (const std::exception& error) {
    return "a launch the AMD launcher refuses: Program startup configuration: " + std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> KeptGraphNotPlayed(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen,
    bool paced,
    uint64_t start_ns) {
  if (line.calibration_only || !seen.in_its_own_graph)
    return std::nullopt;
  try {
    calibration::Graph graph;
    graph.paced = paced;
    graph.preparing = true;
    graph.start_ns = start_ns;
    if (line.reference) {
      graph.reference_ns = hm::stitch_frame_time_to_nanoseconds(*line.reference);
    } else {
      const auto reference = calibration::ReferenceTime(launch.configuration.values);
      if (!reference.ok())
        return "a launch whose settings do not resolve: " + std::string(reference.status().message());
      graph.reference_ns = *reference;
    }
    if (calibration::RecordOf(graph) != calibration::Record::kKept)
      return std::nullopt;
  } catch (const std::exception& error) {
    return "a launch whose settings do not resolve: " + std::string(error.what());
  }
  return std::string(calibration::kKeptGraphNotPlayed) + " (" + launch.game.filename().string() +
      " would be calibrated in the launch's own graph, which is kept where the launch plays unpaced from the " +
      "recording's beginning: " + seen.why + ")";
}

std::optional<std::string> CalibrationFrameOutsideRecording(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (!seen.Calibrates() || line.forced)
    return std::nullopt;
  const auto seconds_of = [](double seconds) { return absl::StrFormat("%.3f s", seconds); };
  try {
    const YAML::Node& document = launch.configuration.values;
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
    // The reference, as the application has it: the line's, else the settings'. And the time of a mask
    // that is made, where it is a selected one.
    int64_t reference_ns;
    std::string reference_text;
    if (line.reference) {
      reference_ns = hm::stitch_frame_time_to_nanoseconds(*line.reference);
      reference_text = "--stitch-frame-time " + *line.reference;
    } else {
      const auto reference = calibration::ReferenceTime(document);
      if (!reference.ok())
        return std::nullopt;
      reference_ns = *reference;
      reference_text =
          "stitching.stitch_frame_time " + hm::get_node_value(document, "stitching.stitch_frame_time", std::string());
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
    // The frame of a mask of a selected time (the same function, for the mask's pass).
    if (mask_ns) {
      uint64_t duration = GST_CLOCK_TIME_NONE;
      for (const Camera& camera : cameras) {
        uint64_t total_ns = 0;
        for (const std::string& file : camera.files) {
          const hm::application::ChapterLength info = hm::application::RecordedChapterLength(file);
          if (info.fps <= 0.0 || info.frame_count == 0)
            return std::nullopt;
          const double seconds = static_cast<double>(info.frame_count) / info.fps;
          if (!std::isfinite(seconds) || seconds <= 0.0)
            return std::nullopt;
          total_ns += static_cast<uint64_t>(seconds * static_cast<double>(GST_SECOND));
        }
        duration = std::min(duration, total_ns > camera.offset_ns ? total_ns - camera.offset_ns : 0);
      }
      const auto place = hm::stitching::ResolveRinkMaskFrameTime(*mask_ns, duration);
      if (!place.ok())
        return "a calibration whose rink mask's frame is outside the recording: " +
            std::string(place.status().message()) + " (stitching.rink_mask_frame_time " + mask_text + ", in the " +
            seconds_of(double(duration) / GST_SECOND) + of_the_game;
    }
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return std::nullopt;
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
