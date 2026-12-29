#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "hstream/src/libs/stitching/Orientation.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

namespace hm::stitching {
// Whether the saved generated Left/Right roles were inferred from exactly the
// sources the game has now, and its saved offsets are the ones synchronization
// then gave, by its game.stitching.source_identity record. A game without a
// record, or whose record no longer matches, is not current: it behaves as it
// did before the record existed. `rink_model` is the name the record gives
// the model; a start with no name for it has no record.
bool saved_camera_roles_are_current(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const VideosDict& discovered,
    const std::filesystem::path& game_dir,
    const std::string& rink_model);
// What gather_stitching_videos decides: whether saved generated roles, and the
// offsets saved with them, are dropped and inferred again. They are when they
// would expire (refresh_generated_camera_roles) and no record vouches for them
// (saved_camera_roles_are_current).
bool generated_camera_roles_expired(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const VideosDict& discovered,
    const std::filesystem::path& game_dir,
    const std::string& rink_model);

// Import only the independently published orientation assignments into both layers.
absl::Status ImportCalibrationOrientation(
    const std::filesystem::path& game,
    const std::string& generation,
    YAML::Node& effective,
    YAML::Node& saved);

YAML::Node ensure_game_frame_offsets_node(YAML::Node& config);

// The native configurator and the AMD calibration runner both preserve their
// own configuration layers. Only the generated source fields enter saved.
struct CalibrationPlaylistConfig {
  YAML::Node& effective;
  YAML::Node& saved;
  const std::string& generation;
  // Without a writer, all discovery including orientation stays in memory.
  std::function<absl::Status()> persist;
  std::function<bool()> cancelled;
  std::function<absl::StatusOr<RinkOrientationInference>()> create_rink_inference;
  // Calibration may publish only to its pending generation. The NVIDIA
  // Program path also uses these playlists after that generation completes.
  bool require_pending = false;
  // Both offsets came from this launch, including values equal to previously saved offsets.
  bool launch_frame_offsets = false;
};

absl::Status GatherCalibrationPlaylists(
    const std::filesystem::path& game,
    bool force,
    const CalibrationPlaylistConfig& config,
    std::vector<std::string>& left,
    std::vector<std::string>& right,
    YAML::Node& offsets);
} // namespace hm::stitching
