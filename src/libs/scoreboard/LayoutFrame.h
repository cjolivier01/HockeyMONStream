#pragma once

#include "hstream/src/libs/media/VideoStill.h"

#include <yaml-cpp/yaml.h>
#include <filesystem>

namespace hm::scoreboard {

// One editor image. Coordinates are normalized against the returned, oriented
// board rectangle. Recorded camera time spans the original, ordered chapters.
absl::StatusOr<media::VideoStill> ReadLayoutFrame(
    const std::filesystem::path& game_directory,
    const YAML::Node& scoreboard,
    int64_t camera_time_ns,
    const std::function<bool()>& cancelled);
} // namespace hm::scoreboard
