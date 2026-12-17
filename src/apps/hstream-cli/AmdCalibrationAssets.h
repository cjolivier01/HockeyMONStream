#pragma once

#include <filesystem>
#include <functional>

#include <yaml-cpp/yaml.h>

#include "absl/status/statusor.h"

namespace hm::program {
// Look up the cameras that made a retained panorama or an explicitly saved view.
absl::StatusOr<bool> ReuseAmdCalibrationCameras(const YAML::Node& reserved_game, bool reuse_maps);

// A saved view can be rendered without either model. Unresolved cameras
// need the rink model for orientation, and a new ice mask also needs it.
absl::Status PrepareAmdCalibrationAssets(
    const std::filesystem::path& application,
    const YAML::Node& effective,
    const YAML::Node& reserved_game,
    bool reuse_cameras,
    bool make_mask,
    const std::function<bool()>& cancelled);
} // namespace hm::program
