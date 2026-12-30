#pragma once

#include <filesystem>
#include <functional>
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

// The settings a stitching calibration is made from, as dotted paths: each names itself and every key
// below it. What the configurator compares a launch with before it keeps a saved calibration, and what
// holds the calibration's state.
inline constexpr const char* kCalibrationSettings[] = {
    "stitching",
    "hstream_ui",
    "game.videos",
    "game.stitching",
    "video_in.projection",
    "video_in.rotate_degrees",
    "pipeline.hmstitcher",
};

// A whole section also names any calibration setting below it.
bool NamesCalibrationSetting(const std::string& path);

bool IsStitchingCleanupOption(const std::string& path);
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

// A play-tracker file that a desktop save wrote from a game's settings, where the file cannot be read. The
// settings then go back to what that save recorded as the file's base. `generated` is the file's name as the
// game states it. `base` is the reference that takes its place, empty where the inherited configuration does.
// `unavailable_base` is a recorded base that is a full path and cannot be read either.
struct GeneratedPlaytrackerFallback {
  std::string generated, base, unavailable_base;
};
// The one sentence for it: the desktop's log at load, a launch's output, and the web service's run log.
std::string GeneratedPlaytrackerNotice(const GeneratedPlaytrackerFallback& fallback);
// Rewrites `game`, a game's saved settings in memory, where pipeline.ds-playtracker.config-file names a file
// that `readable` cannot read and the settings' own record says a save generated it:
// hstream_ui.generated_runtime_keys lists the key, and hstream_ui.generated_runtime_values still holds that
// name for it, or holds nothing, as older saves left it. The name becomes hstream_ui.playtracker_config_base.
// It is removed, so that the layers below supply the file, where that base is null, absent or empty, and where
// it is a full path that cannot be read, which then stops being the recorded base. Nothing else is generated:
// an operator's own reference, a name put in the generated one's place and a relative base all stay as written
// and fail as before when they are missing, and an empty name, which names no file, is left as it is.
// `readable` answers for a reference of the game's layer. The saved file is the caller's: a launch gives this
// the copy it merges and never the one it saves back from, and a save gives it what it is about to write.
std::optional<GeneratedPlaytrackerFallback> RestoreUnreadableGeneratedPlaytracker(
    YAML::Node& game,
    const std::function<bool(const std::string&)>& readable);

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
