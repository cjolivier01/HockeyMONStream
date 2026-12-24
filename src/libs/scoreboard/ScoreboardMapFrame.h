#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <yaml-cpp/yaml.h>
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/ScoreboardSelector.h"

namespace hm::scoreboard {
using LayoutFrameSources = std::map<std::string, std::vector<std::string>>;
// A worker with frozen media must pass descriptor paths for both ordered playlists.
absl::Status CheckMappedLayoutSources(
    const std::filesystem::path& game,
    const stitching::ScoreboardSelector::CanvasInspection& canvas,
    int64_t max_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled,
    const LayoutFrameSources* authorized_sources = nullptr,
    int64_t playback_start_ns = 0);
absl::StatusOr<cv::Mat> ReadMappedLayoutCrop(
    const std::filesystem::path& game,
    const std::string& generation,
    const cv::Rect& region,
    const YAML::Node& game_config,
    int64_t max_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled,
    const LayoutFrameSources* authorized_sources,
    int64_t playback_start_ns = 0);
} // namespace hm::scoreboard
