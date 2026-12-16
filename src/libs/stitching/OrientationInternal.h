#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>

#include <opencv2/core.hpp>
#include <yaml-cpp/yaml.h>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/media/DisplayTransform.h"

namespace hm::stitching::orientation_internal {

using VideoChapterMap = std::map<int, std::string>;

absl::StatusOr<cv::Mat> read_orientation_frame(
    const std::string& file,
    double start_seconds,
    media::DisplayTransform display);

// Persists an already-resolved camera ordering. Runtime Program launches may
// legitimately add this derived mapping while retaining a completed stitching
// generation owner; a different generation ID must still fence the write.
absl::Status save_orientation_config(
    const std::filesystem::path& game_dir,
    const VideoChapterMap& left,
    const VideoChapterMap& right,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled = {},
    bool require_pending = false,
    YAML::Node* staged_config = nullptr);

} // namespace hm::stitching::orientation_internal
