#pragma once

#include <array>
#include <filesystem>
#include <functional>

#include <opencv2/core.hpp>
#include "absl/status/statusor.h"

namespace hm::stitching {
struct RemapPlacement {
  cv::Point2d position;
  cv::Size size;
};
absl::Status ValidateRemapSize(cv::Size size);
absl::StatusOr<RemapPlacement> ReadRemapPlacement(const std::filesystem::path& path);
// Subtracts the common origin in the same float arithmetic as the live stitcher.
absl::StatusOr<cv::Size> NormalizeRemapPlacements(std::array<RemapPlacement, 2>* placements);
// Coordinates passed to visit are relative to the TIFF's top-left pixel.
absl::Status VisitRemapTiff(
    const std::filesystem::path& file,
    cv::Size expected,
    cv::Rect region,
    const std::function<void(const uint16_t*, int count, int x, int y)>& visit,
    const std::function<bool()>& cancelled = {});
} // namespace hm::stitching
