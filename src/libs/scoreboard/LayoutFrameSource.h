#pragma once

#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/LayoutFrame.h"
#include "hstream/src/libs/stitching/ScoreboardSelector.h"

#include <opencv2/core/mat.hpp>

namespace hm::scoreboard {

struct LayoutCameraSource {
  std::string source;
  bool live;
  int64_t chapter_start_ns;
};

// Probe only the chapters needed to reach the selected camera time.
absl::StatusOr<LayoutCameraSource> SelectLayoutCameraSource(
    const std::filesystem::path& game,
    const YAML::Node& camera,
    int64_t time_ns,
    int width,
    int height,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled);

struct LayoutFrameCrop {
  cv::Mat rgba;
  std::array<std::array<float, 2>, 4> polygon;
  int64_t time_ns = 0;
};

absl::StatusOr<std::array<std::array<float, 2>, 4>> SelectedLayoutPolygon(
    const std::optional<stitching::ScoreboardSelector::Polygon>& saved,
    const YAML::Node& scoreboard,
    int width,
    int height);

absl::StatusOr<int64_t> LayoutGameTime(
    const stitching::ScoreboardSelector::CanvasInspection& canvas,
    std::optional<int64_t> playback_start_ns);
absl::StatusOr<media::VideoStillSize> ProbeSingleLayoutSource(
    const std::filesystem::path& game,
    const stitching::ScoreboardSelector::CanvasInspection& canvas,
    int64_t game_time_ns,
    int64_t max_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled);
absl::Status CheckLayoutPanoramaTiff(const stitching::ScoreboardSelector::CanvasInspection& canvas);

// Reconstruct a private crop when the generation has no saved s.png.
absl::StatusOr<LayoutFrameCrop> MakeLayoutFrameCrop(
    const std::filesystem::path& game,
    const stitching::ScoreboardSelector::CanvasInspection& canvas,
    const std::array<std::array<float, 2>, 4>& polygon,
    const LayoutFrameProgramInputs* inputs,
    int limit,
    int64_t max_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled,
    int64_t game_time_ns = 0);

} // namespace hm::scoreboard
