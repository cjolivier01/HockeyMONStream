#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::config {
using LeafRanks = std::map<std::string, int>;

// Native configuration merge semantics: maps recurse except complete input_cameras/input_start_times
// snapshots, which replace atomically. Other overlay values
// replace leaves. Like YAML::Node assignment, returned nodes may alias inputs.
// Clone documents at an ownership boundary before calling this primitive.
YAML::Node MergeNodes(const YAML::Node& base, const YAML::Node& overlay, bool warn_if_key_not_in_dest);
void RecordLeafRanks(const YAML::Node& overlay, const std::string& prefix, int rank, LeafRanks& ranks);

bool IsCalibrationSamplingOption(const std::string& path);
bool HasExplicitControlPointLimit(const LeafRanks& ranks);

// The launch can use either native spelling, UI bookkeeping or the canonical count, in that order.
// Without a launch setting, the worker takes the canonical count from the merged persistent layers.
absl::StatusOr<std::optional<size_t>> ExplicitCalibrationFrameCount(const YAML::Node& values, const LeafRanks& ranks);
absl::StatusOr<size_t> EffectiveCalibrationFrameCount(const YAML::Node& values, const LeafRanks& ranks);

// Older UI saves omitted the canonical count when it was four, while retaining
// game-local calibration bookkeeping. Keep that saved count above new defaults.
void RestoreGameCalibrationFrameCount(YAML::Node& effective, const YAML::Node& game, LeafRanks& ranks, int game_rank);

struct ReferenceRoots {
  std::filesystem::path application, baseline, game, user, working;
};
// Relative files resolve first in the directory belonging to their explicit
// layer (launch=working, game, user, or application for structural defaults),
// followed by the native compatibility search order. Absolute paths stand alone.
absl::StatusOr<std::filesystem::path> ResolveReference(
    const std::filesystem::path& configured,
    int rank,
    const ReferenceRoots& roots,
    const std::string& key);

struct ProgramConfiguration {
  YAML::Node values;
  LeafRanks ranks;
  // Independent snapshots in precedence order for mappings with aliases.
  // Native structural defaults share the first layer with the baseline;
  // the settings overlay and all option groups share one launch rank.
  std::vector<YAML::Node> layers;
};

// A caller that imports legacy persistent settings may adapt the merged
// document immediately after each user/game layer, before launch overrides.
using PersistentLayerTransform = void (*)(YAML::Node& merged, const YAML::Node& layer);

// Immutable input snapshots. Baseline -> user -> game, then native application
// structural underlay in pipeline, then the optional run-only settings overlay
// followed by CLI --options groups. Every group uses
// first-wins duplicate keys, while later groups override earlier groups, as in
// the NVIDIA CLI. Native file resolution and canonical camera mapping follow
// this merge and use the returned leaf ranks.
absl::StatusOr<ProgramConfiguration> ResolveProgramConfiguration(
    const YAML::Node& baseline,
    const YAML::Node& user,
    const YAML::Node& game,
    const YAML::Node& native_app,
    const std::vector<std::string>& option_groups,
    const YAML::Node* settings_overlay = nullptr,
    PersistentLayerTransform after_persistent_layer = nullptr);
} // namespace hm::config
