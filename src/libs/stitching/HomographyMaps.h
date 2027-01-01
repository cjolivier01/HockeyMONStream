#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/FeatureMatcher.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "opencv2/core.hpp"

namespace hm::stitching {

struct HomographyMapResult {
  size_t source_canvas_width{0};
  size_t source_canvas_height{0};
  int canvas_width{0};
  int canvas_height{0};
  bool max_output_width_applied{false};
  bool max_canvas_dimension_applied{false};
  size_t inlier_count{0};
  std::vector<double> right_to_left_homography;
  std::vector<unsigned char> inlier_mask;
};

// A pinhole panorama needs broad support for a single projective mapping.
// Returns an empty set when the automatic matches cannot establish one.
std::vector<FeatureMatch> PinholeFitInliers(
    const std::vector<FeatureMatch>& matches,
    cv::Size left_size,
    cv::Size right_size);

absl::StatusOr<HomographyMapResult> CreateOpenCvMappingFiles(
    const std::filesystem::path& directory,
    const cv::Mat& left_bgr,
    const cv::Mat& right_bgr,
    const std::vector<FeatureMatch>& matches,
    MappingBackend backend,
    const std::optional<size_t>& max_canvas_dimension = std::nullopt,
    const std::optional<size_t>& max_output_width = std::nullopt,
    const AkazeMatchingCalibration& lens_calibration = {});

} // namespace hm::stitching
