#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include "hstream/src/libs/onnx/OnnxSession.h"

namespace hm::stitching {
struct ScoreboardProposal {
  std::array<cv::Point, 4> corners;
  double score{0};
};

enum class ScoreboardSearch { kPanorama, kPanoramaAndHalves };

// The source columns seen by the model, in original panorama coordinates.
struct ScoreboardViewProposal {
  ScoreboardProposal polygon;
  cv::Range columns;
};

cv::Mat DecodeScoreboardPreview(const cv::Mat& encoded, cv::Size original);

// Both modes share the verified asset and one ONNX session per search.
absl::StatusOr<std::optional<ScoreboardProposal>> SuggestScoreboard(
    const cv::Mat& bgr,
    cv::Size original,
    const std::function<bool()>& cancelled = {},
    bool preview_only = false,
    ScoreboardSearch search = ScoreboardSearch::kPanorama);

absl::StatusOr<std::optional<ScoreboardProposal>> InferScoreboard(
    const std::string& model_path,
    const cv::Mat& bgr,
    cv::Size original,
    hm::onnx::ExecutionProvider provider,
    const std::function<bool()>& cancelled = {},
    ScoreboardSearch search = ScoreboardSearch::kPanorama);

std::optional<ScoreboardViewProposal> ChooseScoreboardProposal(const std::vector<ScoreboardViewProposal>& candidates);

absl::StatusOr<std::vector<ScoreboardViewProposal>> ScoreboardViewProposals(
    const float* classes,
    size_t class_count,
    const float* masks,
    size_t mask_count,
    cv::Size resized,
    cv::Size original,
    cv::Range columns);
} // namespace hm::stitching
