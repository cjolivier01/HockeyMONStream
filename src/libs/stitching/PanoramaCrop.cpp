#include "hstream/src/libs/stitching/PanoramaCrop.h"

#include <algorithm>
#include <cmath>
#include <iostream>

#include <opencv2/imgproc.hpp>

#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/ScoreboardProposal.h"

namespace hm::stitching {
namespace {

constexpr int kPanoramaCropMargin = 100;

absl::StatusOr<cv::Mat> DetectIce(const cv::Mat& preview, const std::function<bool()>& cancelled, bool preview_only) {
  const auto path = rink_model_path();
  if (!path.ok())
    return path.status();
  auto provider = hm::onnx::ExecutionProvider::kCpu;
#ifndef HSTREAM_PANORAMA_CROP_CPU_ONLY
  if (!preview_only) {
    const auto providers = Ort::GetAvailableProviders();
    if (std::find(providers.begin(), providers.end(), "CUDAExecutionProvider") != providers.end())
      provider = hm::onnx::ExecutionProvider::kCuda;
  }
#else
  (void)preview_only;
#endif
  auto model = RinkSegmentation::Create(path->string(), {}, provider);
  if (!model.ok())
    return model.status();
  auto profile = (*model)->Infer(preview, RinkSegmentation::kHockeyMomInferenceScale, cancelled);
  if (!profile.ok())
    return profile.status();
  return profile->combined_mask;
}

absl::StatusOr<std::optional<cv::Rect2d>> DetectScoreboard(
    const cv::Mat& preview,
    const std::function<bool()>& cancelled,
    bool preview_only) {
  const auto proposal = SuggestScoreboard(preview, preview.size(), cancelled, preview_only);
  if (!proposal.ok())
    return proposal.status();
  if (!*proposal)
    return std::nullopt;
  const auto& corners = (**proposal).corners;
  return cv::Rect2d(cv::boundingRect(std::vector<cv::Point2f>(corners.begin(), corners.end())));
}

} // namespace

absl::StatusOr<PanoramaCropContent> DetectPanoramaCropContent(
    const cv::Mat& preview,
    const PanoramaCropEvidence& evidence,
    const std::function<bool()>& cancelled,
    bool preview_only) {
  const auto check_cancelled = [&] { return cancelled && cancelled(); };
  if (check_cancelled())
    return absl::CancelledError("Panorama crop cancelled");
  if (preview.empty() || preview.type() != CV_8UC3 || std::max(preview.cols, preview.rows) > 1600)
    return absl::InvalidArgumentError("Panorama crop requires a bounded color preview");

  PanoramaCropContent content;
  content.ice = cv::Mat::zeros(preview.size(), CV_8U);
  content.scoreboard = evidence.scoreboard;
  content.brush_edits = evidence.brush_edits.clone();
  const bool has_review = evidence.ice.size() == preview.size() && evidence.ice.type() == CV_8UC1 &&
      evidence.coverage.size() == preview.size() && evidence.coverage.type() == CV_8UC1;
  if (!has_review || size_t(cv::countNonZero(evidence.coverage)) != preview.total()) {
    const auto ice = DetectIce(preview, cancelled, preview_only);
    if (absl::IsCancelled(ice.status()))
      return ice.status();
    if (ice.ok())
      content.ice = *ice;
    else
      std::clog << "Panorama crop ice detection unavailable: " << ice.status() << '\n';
  }
  const bool has_brush = content.brush_edits.size() == preview.size() && content.brush_edits.type() == CV_8UC1;
  if (has_brush) {
    content.ice.setTo(0, content.brush_edits == 1);
    content.ice.setTo(255, content.brush_edits == 2);
  }
  if (has_review) {
    evidence.ice.copyTo(content.ice, evidence.coverage);
    if (has_brush) {
      // A newer output review can reverse an earlier stroke. Keep that choice
      // in the brush artifact as well as the crop extent for later inference.
      const cv::Mat reviewed_strokes = (content.brush_edits != 0) & evidence.coverage;
      content.brush_edits.setTo(1, reviewed_strokes & (evidence.ice == 0));
      content.brush_edits.setTo(2, reviewed_strokes & (evidence.ice != 0));
    }
    content.reviewed_ice = true;
  }
  if (evidence.playback_brush_edits.size() == preview.size() && evidence.playback_brush_edits.type() == CV_8UC1) {
    if (!has_brush)
      content.brush_edits = cv::Mat::zeros(preview.size(), CV_8UC1);
    const cv::Mat erased = evidence.playback_brush_edits == 1;
    const cv::Mat painted = evidence.playback_brush_edits == 2;
    content.brush_edits.setTo(1, erased);
    content.brush_edits.setTo(2, painted);
    content.ice.setTo(0, erased);
    content.ice.setTo(255, painted);
    content.reviewed_ice = true;
  }
  if (check_cancelled())
    return absl::CancelledError("Panorama crop cancelled");
  if (!content.scoreboard) {
    const auto scoreboard = DetectScoreboard(preview, cancelled, preview_only);
    if (absl::IsCancelled(scoreboard.status()))
      return scoreboard.status();
    if (scoreboard.ok())
      content.scoreboard = *scoreboard;
    else
      std::clog << "Panorama crop scoreboard detection unavailable: " << scoreboard.status() << '\n';
  }
  if (check_cancelled())
    return absl::CancelledError("Panorama crop cancelled");
  return content;
}

std::array<int, 4> PanoramaCropBounds(const PanoramaCropContent& content, cv::Size preview, cv::Size canvas) {
  const cv::Rect2d available(0, 0, preview.width, preview.height);
  cv::Rect2d bounds;
  if (!content.ice.empty() && content.ice.type() == CV_8UC1 && content.ice.size() == preview)
    bounds = cv::boundingRect(content.ice);
  if (content.scoreboard) {
    const auto scoreboard = *content.scoreboard & available;
    bounds = bounds | scoreboard;
  }
  if (bounds.empty())
    return {0, canvas.width, 0, canvas.height};
  const double x_scale = double(canvas.width) / preview.width;
  const double y_scale = double(canvas.height) / preview.height;
  return {
      std::max(0, int(std::floor(bounds.x * x_scale)) - kPanoramaCropMargin),
      std::min(canvas.width, int(std::ceil((bounds.x + bounds.width) * x_scale)) + kPanoramaCropMargin),
      std::max(0, int(std::floor(bounds.y * y_scale)) - kPanoramaCropMargin),
      std::min(canvas.height, int(std::ceil((bounds.y + bounds.height) * y_scale)) + kPanoramaCropMargin)};
}

std::array<double, 4> NormalizedPanoramaCrop(const std::array<int, 4>& bounds, cv::Size canvas) {
  return {
      double(bounds[0]) / canvas.width,
      double(bounds[1]) / canvas.width,
      double(bounds[2]) / canvas.height,
      double(bounds[3]) / canvas.height};
}

} // namespace hm::stitching
