#include "hstream/src/libs/stitching/PlayerFrameOverlap.h"

#include "hstream/src/libs/stitching/RemapTiff.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

namespace hm::stitching {
namespace {
constexpr uint16_t kUnmapped = 65535;
absl::Status invalid(const std::string& message) {
  return absl::FailedPreconditionError("Player overlap: " + message);
}
absl::StatusOr<cv::Size> mask_size(cv::Size canvas, size_t maximum) {
  auto status = ValidateRemapSize(canvas);
  if (!status.ok())
    return status;
  if (maximum == 0 || maximum > 2048)
    return invalid("mask dimension limit must be in [1, 2048]");
  const double scale = std::min(1.0, static_cast<double>(maximum) / std::max(canvas.width, canvas.height));
  return cv::Size(
      std::max(1, static_cast<int>(std::ceil(canvas.width * scale))),
      std::max(1, static_cast<int>(std::ceil(canvas.height * scale))));
}

// Each reduced cell is valid only if its entire native-camera footprint is valid.
// An unmapped pixel marks every reduced cell it intersects, so small holes cannot
// disappear as they can with nearest-neighbor mask resizing.
class ValidityReducer {
 public:
  ValidityReducer(RemapPlacement placement, cv::Size native, cv::Size reduced)
      : placement_(placement), native_(native), mask_(reduced, CV_8UC1, cv::Scalar(255)) {
    for (int y = 0; y < mask_.rows; ++y) {
      auto* row = mask_.ptr<uint8_t>(y);
      const double top = static_cast<double>(y) * native.height / mask_.rows;
      const double bottom = static_cast<double>(y + 1) * native.height / mask_.rows;
      for (int x = 0; x < mask_.cols; ++x) {
        const double left = static_cast<double>(x) * native.width / mask_.cols;
        const double right = static_cast<double>(x + 1) * native.width / mask_.cols;
        if (left < placement.position.x || top < placement.position.y ||
            right > placement.position.x + placement.size.width ||
            bottom > placement.position.y + placement.size.height)
          row[x] = 0;
      }
    }
  }

  void invalid_pixel(int x, int y) {
    const double left = (placement_.position.x + x) * mask_.cols / native_.width;
    const double top = (placement_.position.y + y) * mask_.rows / native_.height;
    const double right = (placement_.position.x + x + 1) * mask_.cols / native_.width;
    const double bottom = (placement_.position.y + y + 1) * mask_.rows / native_.height;
    const int x0 = std::clamp(static_cast<int>(std::floor(left)), 0, mask_.cols);
    const int x1 = std::clamp(static_cast<int>(std::ceil(right)), 0, mask_.cols);
    const int y0 = std::clamp(static_cast<int>(std::floor(top)), 0, mask_.rows);
    const int y1 = std::clamp(static_cast<int>(std::ceil(bottom)), 0, mask_.rows);
    for (int yy = y0; yy < y1; ++yy)
      std::fill(mask_.ptr<uint8_t>(yy) + x0, mask_.ptr<uint8_t>(yy) + x1, 0);
  }

  const cv::Mat& mask() const {
    return mask_;
  }

 private:
  RemapPlacement placement_;
  cv::Size native_;
  cv::Mat mask_;
};

absl::Status read_remap_validity(
    const std::filesystem::path& path,
    cv::Size expected,
    int source_dimension,
    ValidityReducer* reducer) {
  return VisitRemapTiff(path, expected, cv::Rect({}, expected), [&](const uint16_t* values, int count, int x, int y) {
    for (int i = 0; i < count; ++i)
      if (values[i] == kUnmapped || values[i] >= source_dimension)
        reducer->invalid_pixel(x + i, y);
  });
}

absl::StatusOr<cv::Mat> rotate_validity(const cv::Mat& mask, cv::Size canvas, double rotation) {
  if (!std::isfinite(rotation) || std::abs(rotation) > 360)
    return invalid("invalid post-stitch rotation");
  if (std::abs(rotation) < 1e-6)
    return mask.clone();
  cv::Mat result(mask.size(), CV_8UC1, cv::Scalar(0));
  const double radians = -rotation * std::acos(-1.0) / 180;
  const double c = std::cos(radians), s = std::sin(radians);
  const double cx = (canvas.width - 1.0) / 2, cy = (canvas.height - 1.0) / 2;
  for (int y = 0; y < result.rows; ++y) {
    auto* row = result.ptr<uint8_t>(y);
    for (int x = 0; x < result.cols; ++x) {
      const double output_x = (x + 0.5) * canvas.width / mask.cols - 0.5;
      const double output_y = (y + 0.5) * canvas.height / mask.rows - 0.5;
      // Exact WarpAffineBack convention from StitcherPriv::apply_post_stitch_rotation.
      const double input_x = c * output_x + s * output_y + (1 - c) * cx - s * cy;
      const double input_y = -s * output_x + c * output_y + s * cx + (1 - c) * cy;
      double mx = (input_x + 0.5) * mask.cols / canvas.width - 0.5;
      double my = (input_y + 0.5) * mask.rows / canvas.height - 0.5;
      // Remove roundoff at exact rotations without rounding interpolated boundaries.
      if (std::abs(mx - std::round(mx)) < 1e-9)
        mx = std::round(mx);
      if (std::abs(my - std::round(my)) < 1e-9)
        my = std::round(my);
      const int x0 = static_cast<int>(std::floor(mx)), y0 = static_cast<int>(std::floor(my));
      const int x1 = static_cast<int>(std::ceil(mx)), y1 = static_cast<int>(std::ceil(my));
      if (x0 >= 0 && y0 >= 0 && x1 < mask.cols && y1 < mask.rows && mask.at<uint8_t>(y0, x0) &&
          mask.at<uint8_t>(y0, x1) && mask.at<uint8_t>(y1, x0) && mask.at<uint8_t>(y1, x1))
        row[x] = 255;
    }
  }
  return result;
}

absl::Status validate_sources(const std::array<cv::Size, 2>& sources) {
  for (const auto& source : sources) {
    if (source.width <= 0 || source.height <= 0 || source.width >= kUnmapped || source.height >= kUnmapped)
      return invalid("invalid raw camera dimensions");
  }
  return absl::OkStatus();
}
} // namespace

absl::StatusOr<PlayerFrameOverlap> BuildPlayerFrameOverlap(
    const std::array<PlayerFrameRemap, 2>& maps,
    cv::Size effective_canvas,
    double post_stitch_rotation_degrees,
    size_t maximum_mask_dimension) {
  auto status = validate_sources({maps[0].source_size, maps[1].source_size});
  if (!status.ok())
    return status;
  std::array<RemapPlacement, 2> placements;
  for (size_t camera = 0; camera < 2; ++camera) {
    if (maps[camera].x.empty() || maps[camera].x.type() != CV_16UC1 || maps[camera].y.type() != CV_16UC1 ||
        maps[camera].x.size() != maps[camera].y.size())
      return invalid("invalid X/Y remap planes");
    placements[camera] = {maps[camera].placement, maps[camera].x.size()};
  }
  auto native = NormalizeRemapPlacements(&placements);
  if (!native.ok())
    return native.status();
  auto reduced = mask_size(effective_canvas, maximum_mask_dimension);
  if (!reduced.ok())
    return reduced.status();
  if (effective_canvas.width > native->width || effective_canvas.height > native->height ||
      std::abs(static_cast<double>(effective_canvas.width) * native->height / native->width - effective_canvas.height) >
          1.01)
    return invalid("effective canvas must be a proportional capped native canvas");
  cv::Mat shared(*reduced, CV_8UC1, cv::Scalar(255));
  for (size_t camera = 0; camera < 2; ++camera) {
    ValidityReducer reducer(placements[camera], *native, *reduced);
    for (int y = 0; y < maps[camera].x.rows; ++y) {
      const auto* xs = maps[camera].x.ptr<uint16_t>(y);
      const auto* ys = maps[camera].y.ptr<uint16_t>(y);
      for (int x = 0; x < maps[camera].x.cols; ++x) {
        if (xs[x] == kUnmapped || ys[x] == kUnmapped || xs[x] >= maps[camera].source_size.width ||
            ys[x] >= maps[camera].source_size.height)
          reducer.invalid_pixel(x, y);
      }
    }
    cv::bitwise_and(shared, reducer.mask(), shared);
  }
  auto rotated = rotate_validity(shared, effective_canvas, post_stitch_rotation_degrees);
  if (!rotated.ok())
    return rotated.status();
  return PlayerFrameOverlap{std::move(*rotated), effective_canvas, {}, {}};
}

absl::StatusOr<PlayerFrameOverlap> LoadPlayerFrameOverlap(
    const std::filesystem::path& game_directory,
    const std::array<cv::Size, 2>& source_sizes,
    size_t max_output_width,
    double post_stitch_rotation_degrees,
    size_t maximum_mask_dimension) {
  auto status = validate_sources(source_sizes);
  if (!status.ok())
    return status;
  auto artifacts = lock_stitching_artifacts_for_load(game_directory.string(), max_output_width);
  if (!artifacts.ok())
    return artifacts.status();
  if (!artifacts->artifact_lock || !artifacts->load_snapshot || !artifacts->content_validated)
    return invalid("analysis requires preexisting validated calibration artifacts");
  const auto& directory = artifacts->load_snapshot->directory();
  std::array<RemapPlacement, 2> placements;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto placement = ReadRemapPlacement(directory / (camera == 0 ? "mapping_0000.tif" : "mapping_0001.tif"));
    if (!placement.ok())
      return placement.status();
    placements[camera] = *placement;
  }
  auto native = NormalizeRemapPlacements(&placements);
  if (!native.ok())
    return native.status();
  if (artifacts->canvas_size.width != static_cast<size_t>(native->width) ||
      artifacts->canvas_size.height != static_cast<size_t>(native->height))
    return invalid(
        "mapping canvas " + std::to_string(native->width) + "x" + std::to_string(native->height) +
        " differs from its validated effective canvas " + std::to_string(artifacts->canvas_size.width) + "x" +
        std::to_string(artifacts->canvas_size.height));
  auto reduced = mask_size(*native, maximum_mask_dimension);
  if (!reduced.ok())
    return reduced.status();
  cv::Mat shared(*reduced, CV_8UC1, cv::Scalar(255));
  for (size_t camera = 0; camera < 2; ++camera) {
    ValidityReducer reducer(placements[camera], *native, *reduced);
    const std::string prefix = camera == 0 ? "mapping_0000" : "mapping_0001";
    status = read_remap_validity(
        directory / (prefix + "_x.tif"), placements[camera].size, source_sizes[camera].width, &reducer);
    if (!status.ok())
      return status;
    status = read_remap_validity(
        directory / (prefix + "_y.tif"), placements[camera].size, source_sizes[camera].height, &reducer);
    if (!status.ok())
      return status;
    cv::bitwise_and(shared, reducer.mask(), shared);
  }
  auto rotated = rotate_validity(shared, *native, post_stitch_rotation_degrees);
  if (!rotated.ok())
    return rotated.status();
  status = artifacts->load_snapshot->verify();
  if (!status.ok())
    return status;
  return PlayerFrameOverlap{std::move(*rotated), *native, artifacts->generation_id, artifacts->artifact_revision};
}

} // namespace hm::stitching
