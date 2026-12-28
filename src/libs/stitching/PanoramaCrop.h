#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <optional>

#include <opencv2/core.hpp>

#include "absl/status/statusor.h"

namespace hm::stitching {

struct PanoramaCropEvidence {
  // Saved operator edits in preview coordinates. The saved coverage makes
  // erasures authoritative while permitting detection outside an older crop.
  cv::Mat ice;
  cv::Mat coverage;
  std::optional<cv::Rect2d> scoreboard;
  cv::Mat brush_edits;
  cv::Mat playback_brush_edits;
};

struct PanoramaCropContent {
  cv::Mat ice;
  std::optional<cv::Rect2d> scoreboard;
  bool reviewed_ice{false};
  // Brush overrides in preview coordinates, independent of the inferred mask.
  // 0 leaves the sampled result, 1 erases, and 2 adds ice.
  cv::Mat brush_edits;
};

// Runs once on a bounded uncropped still. Either detector may fail independently.
absl::StatusOr<PanoramaCropContent> DetectPanoramaCropContent(
    const cv::Mat& preview,
    const PanoramaCropEvidence& evidence = {},
    const std::function<bool()>& cancelled = {},
    bool preview_only = false);

struct PanoramaCropMargins {
  double horizontal;
  double vertical; // Headroom only.
};

// Read the two fractions for the next Auto crop. The state directory is the
// game's _hockeymon directory, or empty for a preview without a game.
absl::StatusOr<PanoramaCropMargins> LoadPanoramaCropMargins(const std::filesystem::path& state);

// Returns integer [left, right, top, bottom] edges in the full PTO canvas.
std::array<int, 4> PanoramaCropBounds(
    const PanoramaCropContent& content,
    cv::Size preview,
    cv::Size canvas,
    PanoramaCropMargins margins);

std::array<double, 4> NormalizedPanoramaCrop(const std::array<int, 4>& bounds, cv::Size canvas);

} // namespace hm::stitching
