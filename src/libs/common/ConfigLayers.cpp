#include "hstream/src/libs/common/ConfigLayers.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <string_view>

#include "absl/strings/str_split.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/RuntimeControlConfig.h"

namespace hm::config {
namespace {
constexpr std::array<const char*, 4> kFrameCountPaths{
    "pipeline.hmstitcher.calibration-frame-count",
    "pipeline.hmstitcher.calibration_frame_count",
    "hstream_ui.stitching_calibration.frame_count",
    "stitching.calibration_frame_count"};
constexpr std::array<const char*, 2> kControlPointPaths{
    "hstream_ui.stitching_calibration.control_points",
    "stitching.control_point_limit"};

YAML::Node MergeRaw(const YAML::Node& base, const YAML::Node& overlay, bool warn_if_key_not_in_dest) {
  if (!overlay.IsMap()) {
    return base;
  }
  if (!base.IsMap()) {
    return overlay;
  }
  YAML::Node result = base;
  for (const auto& pair : overlay) {
    const std::string& key = pair.first.as<std::string>();

    // Check if key exists in base
    if (warn_if_key_not_in_dest && !base[key]) {
      std::cerr << "Warning: Key '" << key << "' in overlay does not exist in base config\n";
    }

    // If both are maps, recursively merge
    if (key != "input_cameras" && key != "input_start_times" && pair.second.IsMap() && base[key].IsDefined() &&
        base[key].IsMap()) {
      result[key] = MergeRaw(base[key], pair.second, warn_if_key_not_in_dest);
    } else {
      result[key] = pair.second;
    }
  }

  return result;
}

absl::StatusOr<size_t> ReadFrameCount(const YAML::Node& values, const char* path) {
  const auto selected = get_node(values, path);
  if (!selected || !selected->IsScalar())
    return absl::InvalidArgumentError(std::string("Missing scalar ") + path);
  try {
    const auto count = selected->as<size_t>();
    if (count < 1 || count > 64)
      return absl::InvalidArgumentError(std::string(path) + " must be in the range 1..64");
    return count;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string(path) + ": " + error.what());
  }
}

} // namespace
YAML::Node MergeNodes(const YAML::Node& base, const YAML::Node& overlay, bool warn_if_key_not_in_dest) {
  // Existing runtime callers retain handles into base while applying options.
  // Normalize without detaching those handles; immutable callers clone base.
  const auto normalized_overlay = NormalizeRuntimeControlLayer(overlay);
  NormalizeRuntimeControlLayerInPlace(base);
  return MergeRaw(base, normalized_overlay, warn_if_key_not_in_dest);
}

void RecordLeafRanks(const YAML::Node& input, const std::string& prefix, int rank, LeafRanks& ranks) {
  const YAML::Node overlay = prefix.empty() ? NormalizeRuntimeControlLayer(input) : input;
  if (!overlay.IsMap() || (prefix == "stitching.input_cameras" || prefix == "stitching.input_start_times")) {
    if (!prefix.empty())
      ranks[prefix] = rank;
    return;
  }
  if (overlay.size() == 0 && !prefix.empty()) {
    ranks[prefix] = rank;
    return;
  }
  for (const auto& entry : overlay) {
    const std::string key = entry.first.as<std::string>();
    const std::string path = prefix.empty() ? key : prefix + "." + key;
    RecordLeafRanks(entry.second, path, rank, ranks);
  }
}

bool NamesCalibrationSetting(const std::string& path) {
  const auto within = [](std::string_view key, std::string_view root) {
    return key == root || (key.size() > root.size() && key[root.size()] == '.' && key.substr(0, root.size()) == root);
  };
  for (const char* setting : kCalibrationSettings) {
    if (within(path, setting) || within(setting, path))
      return true;
  }
  return false;
}

bool IsStitchingCleanupOption(const std::string& path) {
  return path == "hstream_ui.stitching_calibration.status" ||
      path == "hstream_ui.stitching_calibration.invalidation_id" ||
      path == "hstream_ui.stitching_calibration.artifacts_invalidated" ||
      path == "runtime.amd.playback_start_seconds" || path == "hstream_ui.playback_start_time" ||
      std::find(kFrameCountPaths.begin(), kFrameCountPaths.end(), path) != kFrameCountPaths.end() ||
      std::find(kControlPointPaths.begin(), kControlPointPaths.end(), path) != kControlPointPaths.end();
}

bool HasExplicitControlPointLimit(const LeafRanks& ranks) {
  return std::any_of(kControlPointPaths.begin(), kControlPointPaths.end(), [&](const char* path) {
    const auto rank = ranks.find(path);
    return rank != ranks.end() && rank->second == 3;
  });
}

absl::StatusOr<std::optional<size_t>> ExplicitCalibrationFrameCount(const YAML::Node& values, const LeafRanks& ranks) {
  for (const char* path : kFrameCountPaths) {
    const auto rank = ranks.find(path);
    if (rank != ranks.end() && rank->second == 3)
      return ReadFrameCount(values, path);
  }
  return std::nullopt;
}

absl::StatusOr<size_t> EffectiveCalibrationFrameCount(const YAML::Node& values, const LeafRanks& ranks) {
  const auto requested = ExplicitCalibrationFrameCount(values, ranks);
  if (!requested.ok())
    return requested.status();
  if (*requested)
    return **requested;
  return ReadFrameCount(values, "stitching.calibration_frame_count");
}

void RestoreGameCalibrationFrameCount(YAML::Node& effective, const YAML::Node& game, LeafRanks& ranks, int game_rank) {
  if (get_node(game, "stitching.calibration_frame_count"))
    return;
  const auto count = get_node(game, "hstream_ui.stitching_calibration.frame_count");
  if (!count)
    return;
  effective["stitching"]["calibration_frame_count"] = YAML::Clone(*count);
  ranks["stitching.calibration_frame_count"] = game_rank;
}

absl::StatusOr<std::filesystem::path> ResolveReference(
    const std::filesystem::path& configured,
    int rank,
    const ReferenceRoots& roots,
    const std::string& key) {
  namespace fs = std::filesystem;
  std::vector<fs::path> candidates;
  if (configured.is_absolute()) {
    candidates.push_back(configured);
  } else {
    const auto append = [&](const fs::path& root) {
      if (root.empty())
        return;
      const auto candidate = root / configured;
      if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end())
        candidates.push_back(candidate);
    };
    if (rank == 3)
      append(roots.working);
    else if (rank == 2)
      append(roots.game);
    else if (rank == 1)
      append(roots.user);
    else {
      append(roots.application);
      append(roots.baseline);
    }
    append(roots.application);
    append(roots.baseline);
    append(roots.game);
    append(roots.working);
    append(roots.working / "configs");
  }
  for (const auto& candidate : candidates) {
    std::error_code error;
    if (fs::is_regular_file(candidate, error) && !error)
      return candidate;
  }
  std::string searched;
  for (const auto& candidate : candidates) {
    if (!searched.empty())
      searched += ", ";
    searched += candidate.string();
  }
  return absl::NotFoundError("Could not locate " + key + "; searched: " + searched);
}

std::string GeneratedPlaytrackerNotice(const GeneratedPlaytrackerFallback& fallback) {
  std::string notice =
      "Play-tracker file " + fallback.generated + " cannot be read. A save generated it from this game's settings";
  if (!fallback.unavailable_base.empty())
    notice += ", and its recorded base " + fallback.unavailable_base + " is not available either";
  return notice +
      (fallback.base.empty() ? ", so the inherited play-tracker configuration is used instead."
                             : ", so its recorded base " + fallback.base + " is used instead.");
}

std::optional<GeneratedPlaytrackerFallback> RestoreUnreadableGeneratedPlaytracker(
    YAML::Node& game,
    const std::function<bool(const std::string&)>& readable) {
  constexpr const char* kFile = "pipeline.ds-playtracker.config-file";
  if (!game.IsMap())
    return std::nullopt;
  const auto file = get_node(game, kFile);
  const auto listed = get_node(game, "hstream_ui.generated_runtime_keys");
  // An empty text names no file: there is nothing a save could have generated, and nothing to say.
  if (!file || !file->IsScalar() || file->Scalar().empty() || !listed || !listed->IsSequence())
    return std::nullopt;
  const auto is_file = [&](const YAML::Node& key) { return key.IsScalar() && key.Scalar() == kFile; };
  if (std::none_of(listed->begin(), listed->end(), is_file))
    return std::nullopt;
  GeneratedPlaytrackerFallback fallback{file->Scalar(), {}, {}};
  // The save recorded what it wrote as YAML::Dump prints it, under the dotted key as one name. Indexing a const
  // node inserts nothing into the settings.
  if (const auto records = get_node(game, "hstream_ui.generated_runtime_values"); records && records->IsMap()) {
    const YAML::Node& values = *records;
    const YAML::Node record = values[kFile];
    if (record.IsDefined() &&
        (!record.IsScalar() || (record.Scalar() != YAML::Dump(*file) && record.Scalar() != fallback.generated)))
      return std::nullopt;
  }
  // A null base, an absent one and an empty one all say that the file was made from the inherited configuration.
  const auto base = get_node(game, "hstream_ui.playtracker_config_base");
  const bool has_base = base && !base->IsNull() && !(base->IsScalar() && base->Scalar().empty());
  if ((has_base && !base->IsScalar()) || readable(fallback.generated))
    return std::nullopt;
  if (has_base && std::filesystem::path(base->Scalar()).is_absolute() && !readable(base->Scalar())) {
    fallback.unavailable_base = base->Scalar();
    game["hstream_ui"]["playtracker_config_base"] = YAML::Node(YAML::NodeType::Null);
  } else if (has_base) {
    fallback.base = base->Scalar();
  }
  if (!has_base || !fallback.unavailable_base.empty())
    remove_yaml_key_path(game, {"pipeline", "ds-playtracker", "config-file"});
  else
    game["pipeline"]["ds-playtracker"]["config-file"] = YAML::Clone(*base);
  return fallback;
}

absl::StatusOr<ProgramConfiguration> ResolveProgramConfiguration(
    const YAML::Node& baseline,
    const YAML::Node& user,
    const YAML::Node& game,
    const YAML::Node& native_app,
    const std::vector<std::string>& option_groups,
    const YAML::Node* settings_overlay,
    PersistentLayerTransform after_persistent_layer) {
  if (!baseline.IsMap() || !user.IsMap() || !game.IsMap() || !native_app.IsMap() ||
      (settings_overlay && !settings_overlay->IsMap()))
    return absl::InvalidArgumentError("Program configuration layers must be YAML maps");
  try {
    ProgramConfiguration result{YAML::Clone(baseline), {}, {}};
    YAML::Node defaults = YAML::Clone(baseline);
    defaults["pipeline"] = MergeNodes(YAML::Clone(native_app), defaults["pipeline"], false);
    result.layers = {defaults, YAML::Clone(user), YAML::Clone(game)};
    result.values = MergeNodes(result.values, YAML::Clone(user), false);
    if (after_persistent_layer)
      after_persistent_layer(result.values, user);
    RecordLeafRanks(user, {}, 1, result.ranks);
    result.values = MergeNodes(result.values, YAML::Clone(game), false);
    if (after_persistent_layer)
      after_persistent_layer(result.values, game);
    RecordLeafRanks(game, {}, 2, result.ranks);
    RestoreGameCalibrationFrameCount(result.values, game, result.ranks, 2);
    result.values["pipeline"] = MergeNodes(YAML::Clone(native_app), result.values["pipeline"], false);
    if (settings_overlay) {
      result.values = MergeNodes(result.values, YAML::Clone(*settings_overlay), false);
      RecordLeafRanks(*settings_overlay, {}, 3, result.ranks);
    }
    YAML::Node layer(YAML::NodeType::Map);
    for (const auto& group : option_groups) {
      std::map<std::string, std::string> options;
      for (const auto item : absl::StrSplit(group, ',')) {
        const std::vector<std::string> pair = absl::StrSplit(item, '=');
        if (pair.size() != 2 || pair[0].empty())
          return absl::InvalidArgumentError("Pipeline options require key=value: " + std::string(item));
        options.emplace(pair[0], pair[1]);
      }
      for (const auto& [path, value] : options) {
        layer = hm::set_node_value(layer, path, value);
      }
    }
    result.values = MergeNodes(result.values, layer, false);
    RecordLeafRanks(layer, {}, 3, result.ranks);
    // Settings and --options form one launch rank. Normalize each input first
    // so a CLI runtime-control alias can replace the corresponding file setting.
    result.layers.push_back(
        settings_overlay ? MergeNodes(YAML::Clone(*settings_overlay), layer, false)
                         : NormalizeRuntimeControlLayer(layer));
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot resolve Program configuration: ") + error.what());
  }
}
} // namespace hm::config
