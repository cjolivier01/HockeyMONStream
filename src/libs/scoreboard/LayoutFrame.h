#pragma once

#include "hstream/src/libs/media/VideoStill.h"

#include <yaml-cpp/yaml.h>
#include <filesystem>
#include <map>

namespace hm::scoreboard {

// A private web job may read only its explicitly authorized original media.
// Empty inputs admit calibration stills only. Local desktop requests omit this
// argument and resolve the saved game sources.
struct LayoutFrameProgramInputs {
  std::map<std::string, std::vector<std::string>> sources;
  int single_width = 0, single_height = 0;
};

enum class LayoutFrameOrigin { kRinkMask, kPlaybackStart, kLive, kScoreboardCamera };

// One editor image. Coordinates are normalized against the returned, oriented
// board rectangle. Recorded camera time spans the original, ordered chapters.
absl::StatusOr<media::VideoStill> ReadLayoutFrame(
    const std::filesystem::path& game_directory,
    const YAML::Node& scoreboard,
    int64_t camera_time_ns,
    const std::function<bool()>& cancelled,
    const LayoutFrameProgramInputs* program_inputs = nullptr,
    std::optional<int64_t> playback_start_ns = {},
    LayoutFrameOrigin* origin = nullptr);
} // namespace hm::scoreboard
