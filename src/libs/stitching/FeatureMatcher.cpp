#include "hstream/src/libs/stitching/FeatureMatcher.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <tuple>
#include <utility>

#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/imgproc.hpp>

#include "absl/status/status.h"

namespace hm::stitching {
namespace {

absl::Status validate_source_image(const cv::Mat& image, const char* side) {
  if (image.empty() || image.channels() != 3 || (image.depth() != CV_8U && image.depth() != CV_16U)) {
    return absl::InvalidArgumentError(std::string(side) + " feature image must be non-empty 8-bit or 16-bit BGR");
  }
  return absl::OkStatus();
}

float bgr_channel_to_unit_float(const cv::Mat& image, int y, int x, int channel) {
  if (image.depth() == CV_16U) {
    return static_cast<float>(image.ptr<cv::Vec3w>(y)[x][channel]) / 65535.0f;
  }
  return static_cast<float>(image.ptr<cv::Vec3b>(y)[x][channel]) / 255.0f;
}

cv::Point2f restore_feature_point(cv::Point2f point, cv::Size source, cv::Size resized) {
  if (source == resized)
    return point;
  return {
      (point.x + 0.5f) * source.width / resized.width - 0.5f,
      (point.y + 0.5f) * source.height / resized.height - 0.5f,
  };
}

cv::Size long_edge_size(cv::Size source, int maximum_dimension) {
  const double scale = static_cast<double>(maximum_dimension) / std::max(source.width, source.height);
  return {
      std::max(1, static_cast<int>(source.width * scale)),
      std::max(1, static_cast<int>(source.height * scale)),
  };
}

cv::Mat reference_superpoint_image(const cv::Mat& source, cv::Size resized_size) {
  // LightGlue's extractor uses Kornia's Gaussian antialias filter followed by
  // bilinear resizing on floats. Resizing integer BGR with INTER_AREA changes
  // weak ice features before the detector ever sees them. Grayscale is linear,
  // so do it first to bound the temporary storage to one float plane per camera.
  cv::Mat gray(source.rows, source.cols, CV_32FC1);
  for (int y = 0; y < source.rows; ++y) {
    float* row = gray.ptr<float>(y);
    for (int x = 0; x < source.cols; ++x)
      row[x] = 0.299f * bgr_channel_to_unit_float(source, y, x, 2) +
          0.587f * bgr_channel_to_unit_float(source, y, x, 1) + 0.114f * bgr_channel_to_unit_float(source, y, x, 0);
  }
  const double factor_x = static_cast<double>(source.cols) / resized_size.width;
  const double factor_y = static_cast<double>(source.rows) / resized_size.height;
  if (std::max(factor_x, factor_y) > 1.0) {
    const double sigma_x = std::max((factor_x - 1.0) / 2.0, 0.001);
    const double sigma_y = std::max((factor_y - 1.0) / 2.0, 0.001);
    const auto kernel_size = [](double sigma) { return static_cast<int>(std::max(4.0 * sigma, 3.0)) | 1; };
    cv::GaussianBlur(
        gray, gray, {kernel_size(sigma_x), kernel_size(sigma_y)}, sigma_x, sigma_y, cv::BORDER_REFLECT_101);
  }
  cv::resize(gray, gray, resized_size, 0.0, 0.0, cv::INTER_LINEAR);
  return gray;
}

absl::StatusOr<FeaturePairInput> prepare_feature_pair(
    const cv::Mat& left_bgr,
    const cv::Mat& right_bgr,
    int input_channels,
    cv::Size tensor_size,
    bool resize_to_fit,
    int maximum_dimension = 0) {
  auto status = validate_source_image(left_bgr, "Left");
  if (!status.ok())
    return status;
  status = validate_source_image(right_bgr, "Right");
  if (!status.ok())
    return status;
  if (input_channels != 1 && input_channels != 3) {
    return absl::InvalidArgumentError("Feature matcher input channel count must be 1 or 3");
  }

  FeaturePairInput result;
  result.source_sizes[0] = left_bgr.size();
  result.source_sizes[1] = right_bgr.size();
  result.tensor_size = tensor_size;
  const size_t image_plane = static_cast<size_t>(tensor_size.height) * tensor_size.width;
  result.tensor.assign(2 * static_cast<size_t>(input_channels) * image_plane, 0.0f);
  const cv::Mat* images[] = {&left_bgr, &right_bgr};
  for (int image_index = 0; image_index < 2; ++image_index) {
    const cv::Mat& source = *images[image_index];
    cv::Mat resized = source;
    if (maximum_dimension > 0) {
      resized = reference_superpoint_image(source, long_edge_size(source.size(), maximum_dimension));
    } else if (resize_to_fit) {
      const double scale = std::min(
          static_cast<double>(tensor_size.width) / source.cols, static_cast<double>(tensor_size.height) / source.rows);
      const int width = std::max(32, static_cast<int>(std::round(source.cols * scale)));
      const int height = std::max(32, static_cast<int>(std::round(source.rows * scale)));
      cv::resize(source, resized, {width, height}, 0.0, 0.0, cv::INTER_AREA);
    }
    const int width = resized.cols;
    const int height = resized.rows;
    if (width > tensor_size.width || height > tensor_size.height) {
      return absl::InternalError("Feature image exceeded its ONNX canvas");
    }
    result.resized_sizes[image_index] = {width, height};
    const size_t image_base = static_cast<size_t>(image_index) * input_channels * image_plane;
    if (maximum_dimension > 0) {
      for (int y = 0; y < height; ++y)
        std::copy_n(
            resized.ptr<float>(y),
            width,
            result.tensor.data() + image_base + static_cast<size_t>(y) * tensor_size.width);
      continue;
    }
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const float blue = bgr_channel_to_unit_float(resized, y, x, 0);
        const float green = bgr_channel_to_unit_float(resized, y, x, 1);
        const float red = bgr_channel_to_unit_float(resized, y, x, 2);
        if (input_channels == 1) {
          result.tensor[image_base + static_cast<size_t>(y) * tensor_size.width + x] =
              0.299f * red + 0.587f * green + 0.114f * blue;
          continue;
        }
        result.tensor
            [image_base + static_cast<size_t>(0) * image_plane + static_cast<size_t>(y) * tensor_size.width + x] = red;
        result.tensor
            [image_base + static_cast<size_t>(1) * image_plane + static_cast<size_t>(y) * tensor_size.width + x] =
            green;
        result.tensor
            [image_base + static_cast<size_t>(2) * image_plane + static_cast<size_t>(y) * tensor_size.width + x] = blue;
      }
    }
  }
  return result;
}

cv::Mat grayscale_u8(const cv::Mat& bgr) {
  cv::Mat gray;
  cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
  if (gray.depth() == CV_16U) {
    cv::Mat converted;
    gray.convertTo(converted, CV_8U, 255.0 / 65535.0);
    return converted;
  }
  return gray;
}

cv::Size aligned_loftr_size(cv::Size source) {
  const double scale = std::min(
      1.0, static_cast<double>(FeatureMatcher::kLoFTRMaximumDimension) / std::max(source.width, source.height));
  const int intermediate_width = std::max(1, static_cast<int>(source.width * scale));
  const int intermediate_height = std::max(1, static_cast<int>(source.height * scale));
  return {
      std::max(
          FeatureMatcher::kLoFTRDimensionAlignment,
          intermediate_width / FeatureMatcher::kLoFTRDimensionAlignment * FeatureMatcher::kLoFTRDimensionAlignment),
      std::max(
          FeatureMatcher::kLoFTRDimensionAlignment,
          intermediate_height / FeatureMatcher::kLoFTRDimensionAlignment * FeatureMatcher::kLoFTRDimensionAlignment),
  };
}

absl::Status validate_preprocessing_metadata(const FeaturePairInput& input) {
  if (input.tensor_size.width <= 0 || input.tensor_size.height <= 0) {
    return absl::InvalidArgumentError("Feature preprocessing tensor size is invalid");
  }
  for (int image_index = 0; image_index < 2; ++image_index) {
    if (input.source_sizes[image_index].width <= 0 || input.source_sizes[image_index].height <= 0 ||
        input.resized_sizes[image_index].width <= 0 || input.resized_sizes[image_index].height <= 0 ||
        input.resized_sizes[image_index].width > input.tensor_size.width ||
        input.resized_sizes[image_index].height > input.tensor_size.height) {
      return absl::InvalidArgumentError("Feature preprocessing metadata is invalid");
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<FeatureMatchResult> finish_matches(
    std::vector<FeatureMatch> accepted,
    cv::Size left_source_size,
    size_t max_control_points) {
  if (accepted.empty())
    return absl::NotFoundError("Feature matcher produced no usable matches");
  auto selected = FeatureMatcher::SelectControlPoints(accepted, left_source_size, max_control_points);
  if (!selected.ok())
    return selected.status();
  FeatureMatchResult result;
  result.accepted_match_count = accepted.size();
  result.accepted = std::move(accepted);
  result.selected = std::move(*selected);
  return result;
}

struct OneWayBinaryMatch {
  int query{-1};
  int train{-1};
  int distance{0};
};

std::vector<OneWayBinaryMatch> ratio_matches(const cv::Mat& query, const cv::Mat& train, float ratio) {
  if (query.empty() || train.empty())
    return {};
  cv::BFMatcher matcher(cv::NORM_HAMMING, false);
  std::vector<std::vector<cv::DMatch>> neighbors;
  matcher.knnMatch(query, train, neighbors, 2);
  std::vector<OneWayBinaryMatch> accepted;
  accepted.reserve(neighbors.size());
  for (size_t query_index = 0; query_index < neighbors.size(); ++query_index) {
    if (neighbors[query_index].empty())
      continue;
    const cv::DMatch& best = neighbors[query_index][0];
    const float second_distance = neighbors[query_index].size() > 1
        ? neighbors[query_index][1].distance
        : static_cast<float>(std::numeric_limits<int>::max());
    if (second_distance > 0.0f && best.distance < ratio * second_distance) {
      accepted.push_back({static_cast<int>(query_index), best.trainIdx, static_cast<int>(std::lround(best.distance))});
    }
  }
  return accepted;
}

void retain_strongest_keypoints(std::vector<cv::KeyPoint>* keypoints, size_t maximum) {
  std::stable_sort(keypoints->begin(), keypoints->end(), [](const cv::KeyPoint& left, const cv::KeyPoint& right) {
    return std::make_tuple(-left.response, left.pt.y, left.pt.x, left.size, left.angle, left.octave, left.class_id) <
        std::make_tuple(-right.response, right.pt.y, right.pt.x, right.size, right.angle, right.octave, right.class_id);
  });
  if (keypoints->size() > maximum)
    keypoints->resize(maximum);
}

struct AkazeFeatures {
  std::vector<cv::KeyPoint> keypoints;
  cv::Mat descriptors;
  cv::Size source_size;
  cv::Size detector_size;
  std::optional<cv::Matx33d> camera_matrix;
  std::optional<cv::Vec4d> distortion;
};

absl::Status validate_lens_calibration(const FisheyeLensCalibration& calibration) {
  if (calibration.resolution.width <= 0 || calibration.resolution.height <= 0 || !std::isfinite(calibration.fx) ||
      !std::isfinite(calibration.fy) || !std::isfinite(calibration.cx) || !std::isfinite(calibration.cy) ||
      calibration.fx <= 0.0 || calibration.fy <= 0.0) {
    return absl::InvalidArgumentError("AKAZE fisheye calibration has invalid camera intrinsics");
  }
  for (double coefficient : calibration.distortion) {
    if (!std::isfinite(coefficient))
      return absl::InvalidArgumentError("AKAZE fisheye calibration has a non-finite distortion coefficient");
  }
  return absl::OkStatus();
}

absl::StatusOr<AkazeFeatures> detect_akaze(
    const cv::Mat& source,
    bool left_camera,
    const std::optional<FisheyeLensCalibration>& calibration,
    const std::optional<FeatureMatchQuality>& quality) {
  AkazeFeatures result;
  result.source_size = source.size();
  cv::Mat gray = grayscale_u8(source);
  const double scale =
      std::min(1.0, static_cast<double>(FeatureMatcher::kAkazeMaximumDimension) / std::max(gray.cols, gray.rows));
  result.detector_size = {
      std::max(1, static_cast<int>(std::round(gray.cols * scale))),
      std::max(1, static_cast<int>(std::round(gray.rows * scale))),
  };
  if (result.detector_size != gray.size()) {
    cv::resize(gray, gray, result.detector_size, 0.0, 0.0, cv::INTER_AREA);
  }
  if (calibration.has_value()) {
    auto calibration_status = validate_lens_calibration(*calibration);
    if (!calibration_status.ok())
      return calibration_status;
    const double scale_x = static_cast<double>(result.detector_size.width) / calibration->resolution.width;
    const double scale_y = static_cast<double>(result.detector_size.height) / calibration->resolution.height;
    result.camera_matrix = cv::Matx33d(
        calibration->fx * scale_x,
        0.0,
        calibration->cx * scale_x,
        0.0,
        calibration->fy * scale_y,
        calibration->cy * scale_y,
        0.0,
        0.0,
        1.0);
    result.distortion = cv::Vec4d(
        calibration->distortion[0], calibration->distortion[1], calibration->distortion[2], calibration->distortion[3]);
    cv::Mat map_x;
    cv::Mat map_y;
    cv::fisheye::initUndistortRectifyMap(
        *result.camera_matrix,
        *result.distortion,
        cv::Matx33d::eye(),
        *result.camera_matrix,
        result.detector_size,
        CV_32FC1,
        map_x,
        map_y);
    cv::Mat undistorted;
    cv::remap(gray, undistorted, map_x, map_y, cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    gray = std::move(undistorted);
  }
  cv::Mat detection_mask(result.detector_size, CV_8UC1, cv::Scalar::all(0));
  constexpr double kDetectionYMinimum = 0.05;
  constexpr double kDetectionYMaximum = 0.95;
  const int x_begin = left_camera ? result.detector_size.width / 2 : 0;
  const int x_end = left_camera ? result.detector_size.width : (result.detector_size.width + 1) / 2;
  const int y_begin = static_cast<int>(std::floor(kDetectionYMinimum * result.detector_size.height));
  const int y_end = static_cast<int>(std::ceil(kDetectionYMaximum * result.detector_size.height));
  detection_mask(cv::Rect(x_begin, y_begin, x_end - x_begin, y_end - y_begin)).setTo(cv::Scalar::all(255));
  auto detector = cv::AKAZE::create(
      cv::AKAZE::DESCRIPTOR_MLDB,
      0,
      3,
      quality ? quality->akaze_response_floor : FeatureMatcher::kAkazeThreshold,
      4,
      4,
      cv::KAZE::DIFF_PM_G2);
  detector->detect(gray, result.keypoints, detection_mask);
  if (quality) {
    auto selected = SelectDistributedKeypoints(
        std::move(result.keypoints),
        result.detector_size,
        FeatureMatcher::kAkazeMaximumKeypoints,
        quality->akaze_response_floor);
    if (!selected.ok())
      return selected.status();
    result.keypoints = std::move(*selected);
  } else {
    retain_strongest_keypoints(&result.keypoints, FeatureMatcher::kAkazeMaximumKeypoints);
  }
  if (!result.keypoints.empty())
    detector->compute(gray, result.keypoints, result.descriptors);
  return result;
}

cv::Point2f akaze_rectified_source_point(const AkazeFeatures& features, const cv::Point2f& detector_point) {
  return {
      detector_point.x * features.source_size.width / features.detector_size.width,
      detector_point.y * features.source_size.height / features.detector_size.height,
  };
}

} // namespace

FeatureMatcher::FeatureMatcher(
    ControlPointMatcher matcher,
    std::unique_ptr<hm::onnx::Session> session,
    int input_channels,
    size_t sparse_keypoints_per_image,
    bool sparse_keypoints_are_float,
    AkazeMatchingCalibration akaze_calibration)
    : matcher_(matcher),
      session_(std::move(session)),
      input_channels_(input_channels),
      sparse_keypoints_per_image_(sparse_keypoints_per_image),
      sparse_keypoints_are_float_(sparse_keypoints_are_float),
      akaze_calibration_(std::move(akaze_calibration)) {}

absl::StatusOr<std::unique_ptr<FeatureMatcher>> FeatureMatcher::Create(
    const std::string& model_path,
    ControlPointMatcher matcher,
    AkazeMatchingCalibration akaze_calibration,
    ControlPointResolution resolution,
    hm::onnx::ExecutionProvider provider,
    const std::string& profile_prefix,
    const hm::onnx::CpuFallbackOptions& cpu_fallback,
    ControlPointFiltering filtering,
    ControlPointSelection selection) {
  std::optional<FeatureMatchQuality> quality;
  if (selection == ControlPointSelection::kQualityCoverage) {
    auto loaded = LoadFeatureMatchQuality();
    if (!loaded.ok())
      return loaded.status();
    quality = *loaded;
  }
  std::clog << "Match selection=" << ControlPointSelectionName(selection) << '\n';
  if (matcher == ControlPointMatcher::kAkazeHamming) {
    if (akaze_calibration.left.has_value() != akaze_calibration.right.has_value()) {
      return absl::InvalidArgumentError("AKAZE lens calibration must contain both cameras or neither camera");
    }
    if (akaze_calibration.left.has_value()) {
      auto status = validate_lens_calibration(*akaze_calibration.left);
      if (!status.ok())
        return status;
      status = validate_lens_calibration(*akaze_calibration.right);
      if (!status.ok())
        return status;
    }
    auto result = std::unique_ptr<FeatureMatcher>(
        new FeatureMatcher(matcher, {}, 0, kKeypointsPerImage, false, std::move(akaze_calibration)));
    result->filtering_ = filtering;
    result->quality_ = quality;
    return result;
  }
  if (model_path.empty()) {
    return absl::InvalidArgumentError(
        std::string("Native control-point matcher ") + ControlPointMatcherName(matcher) + " requires an ONNX model");
  }

  absl::StatusOr<std::unique_ptr<hm::onnx::Session>> session = absl::InternalError("Unknown feature matcher");
  int input_channels = 0;
  switch (matcher) {
    case ControlPointMatcher::kSuperPointLightGlue:
      input_channels = 1;
      session = hm::onnx::Session::Create(
          model_path,
          {
              {"images", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, input_channels, -1, -1}},
              {"image_sizes", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {2, 4}},
          },
          {
              {"keypoints", ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, {-1, kSuperPointKeypointsPerImage, 2}},
              {"matches", ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, {-1, 3}},
              {"mscores", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1}},
          },
          // Full-resolution activations are large; release temporary buffers instead of retaining arena blocks.
          /*use_cpu_memory_arena=*/false,
          provider,
          profile_prefix,
          cpu_fallback);
      break;
    case ControlPointMatcher::kDeDoDeLightGlue:
      input_channels = 3;
      session = hm::onnx::Session::Create(
          model_path,
          {{"images", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {2, input_channels, kInputHeight, kInputWidth}}},
          {
              {"keypoints", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {2, kKeypointsPerImage, 2}},
              {"matches0", ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, {1, kKeypointsPerImage}},
              {"matching_scores0", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {1, kKeypointsPerImage}},
          },
          /*use_cpu_memory_arena=*/false,
          provider,
          profile_prefix,
          cpu_fallback);
      break;
    case ControlPointMatcher::kLoFTR:
      input_channels = 1;
      session = hm::onnx::Session::Create(
          model_path,
          {
              {"image0", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {1, 1, -1, -1}},
              {"image1", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {1, 1, -1, -1}},
          },
          {
              {"mkpts0_f", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, 2}},
              {"mkpts1_f", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, 2}},
              {"mconf", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1}},
          },
          /*use_cpu_memory_arena=*/false,
          provider,
          profile_prefix,
          cpu_fallback);
      break;
    case ControlPointMatcher::kAkazeHamming:
      break;
  }
  if (!session.ok())
    return session.status();
  const size_t keypoints_per_image =
      matcher == ControlPointMatcher::kSuperPointLightGlue ? kSuperPointKeypointsPerImage : kKeypointsPerImage;
  auto result = std::unique_ptr<FeatureMatcher>(
      new FeatureMatcher(matcher, std::move(*session), input_channels, keypoints_per_image));
  result->quality_ = quality;
  result->resolution_ = resolution;
  result->filtering_ = filtering;
  std::clog << "Control-point matcher " << ControlPointMatcherName(matcher)
            << " execution provider=" << hm::onnx::ExecutionProviderName(result->session_->execution_provider())
            << '\n';
  return result;
}

absl::StatusOr<std::unique_ptr<FeatureMatcher>> FeatureMatcher::CreateLegacyAlikedParity(
    const std::string& model_path) {
  auto session = hm::onnx::Session::Create(
      model_path,
      {{"images", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, 3, -1, -1}}},
      {
          {"keypoints", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, kLegacyAlikedKeypointsPerImage, 2}},
          {"matches", ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, {-1, 3}},
          {"mscores", ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1}},
      });
  if (!session.ok())
    return session.status();
  auto result = std::unique_ptr<FeatureMatcher>(new FeatureMatcher(
      ControlPointMatcher::kSuperPointLightGlue, std::move(*session), 3, kLegacyAlikedKeypointsPerImage, true));
  result->filtering_ = {false, false};
  return result;
}

absl::StatusOr<FeaturePairInput> FeatureMatcher::Prepare(const cv::Mat& left_bgr, const cv::Mat& right_bgr) {
  return prepare_feature_pair(left_bgr, right_bgr, 3, {kInputWidth, kInputHeight}, true);
}

absl::StatusOr<FeaturePairInput> FeatureMatcher::PrepareSuperPoint(
    const cv::Mat& left_bgr,
    const cv::Mat& right_bgr,
    ControlPointResolution resolution) {
  if (resolution == ControlPointResolution::k2K)
    return prepare_feature_pair(left_bgr, right_bgr, 1, {kSuperPointReducedWidth, kSuperPointReducedHeight}, true);
  // The batch shares a canvas, but each image retains its original pixels and coordinates.
  const auto align_up = [](int dimension) {
    return (static_cast<int64_t>(std::max(kSuperPointMinimumDimension, dimension)) + kSuperPointDimensionAlignment -
            1) /
        kSuperPointDimensionAlignment * kSuperPointDimensionAlignment;
  };
  if (resolution == ControlPointResolution::k1K) {
    auto status = validate_source_image(left_bgr, "Left");
    if (!status.ok())
      return status;
    status = validate_source_image(right_bgr, "Right");
    if (!status.ok())
      return status;
    const cv::Size left = long_edge_size(left_bgr.size(), kSuperPointReferenceMaximumDimension);
    const cv::Size right = long_edge_size(right_bgr.size(), kSuperPointReferenceMaximumDimension);
    const cv::Size canvas(
        static_cast<int>(align_up(std::max(left.width, right.width))),
        static_cast<int>(align_up(std::max(left.height, right.height))));
    return prepare_feature_pair(left_bgr, right_bgr, 1, canvas, true, kSuperPointReferenceMaximumDimension);
  }
  const int64_t width = align_up(std::max(left_bgr.cols, right_bgr.cols));
  const int64_t height = align_up(std::max(left_bgr.rows, right_bgr.rows));
  if (width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max())
    return absl::OutOfRangeError("SuperPoint canvas dimensions exceed OpenCV limits");
  return prepare_feature_pair(left_bgr, right_bgr, 1, {static_cast<int>(width), static_cast<int>(height)}, false);
}

absl::StatusOr<FeaturePairInput> FeatureMatcher::PrepareLoFTR(const cv::Mat& left_bgr, const cv::Mat& right_bgr) {
  auto status = validate_source_image(left_bgr, "Left");
  if (!status.ok())
    return status;
  status = validate_source_image(right_bgr, "Right");
  if (!status.ok())
    return status;

  FeaturePairInput result;
  result.source_sizes[0] = left_bgr.size();
  result.source_sizes[1] = right_bgr.size();
  result.resized_sizes[0] = aligned_loftr_size(left_bgr.size());
  result.resized_sizes[1] = aligned_loftr_size(right_bgr.size());
  result.tensor_size = {
      std::max(result.resized_sizes[0].width, result.resized_sizes[1].width),
      std::max(result.resized_sizes[0].height, result.resized_sizes[1].height),
  };
  const size_t image_plane = static_cast<size_t>(result.tensor_size.width) * result.tensor_size.height;
  result.tensor.assign(2 * image_plane, 0.0f);
  const cv::Mat* images[] = {&left_bgr, &right_bgr};
  for (int image_index = 0; image_index < 2; ++image_index) {
    cv::Mat gray = grayscale_u8(*images[image_index]);
    cv::resize(gray, gray, result.resized_sizes[image_index], 0.0, 0.0, cv::INTER_AREA);
    const size_t image_base = static_cast<size_t>(image_index) * image_plane;
    for (int y = 0; y < gray.rows; ++y) {
      const uchar* row = gray.ptr<uchar>(y);
      float* output = result.tensor.data() + image_base + static_cast<size_t>(y) * result.tensor_size.width;
      for (int x = 0; x < gray.cols; ++x)
        output[x] = static_cast<float>(row[x]) / 255.0f;
    }
  }
  return result;
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::Postprocess(
    const FeaturePairInput& input,
    const float* keypoints,
    size_t keypoint_count,
    const int64_t* matches,
    size_t match_value_count,
    const float* scores,
    size_t score_count,
    size_t max_control_points,
    float minimum_score) {
  return PostprocessSparse(
      input,
      keypoints,
      keypoint_count,
      matches,
      match_value_count,
      scores,
      score_count,
      max_control_points,
      kSuperPointKeypointsPerImage,
      minimum_score);
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::PostprocessSparse(
    const FeaturePairInput& input,
    const float* keypoints,
    size_t keypoint_count,
    const int64_t* matches,
    size_t match_value_count,
    const float* scores,
    size_t score_count,
    size_t max_control_points,
    size_t keypoints_per_image,
    float minimum_score) {
  if (keypoints_per_image == 0 || keypoints_per_image > static_cast<size_t>(std::numeric_limits<int>::max()))
    return absl::InvalidArgumentError("Feature matcher keypoint capacity is invalid");
  const size_t expected_keypoints = static_cast<size_t>(2) * keypoints_per_image * 2;
  if (keypoints == nullptr || keypoint_count != expected_keypoints) {
    return absl::InvalidArgumentError("Feature matcher keypoints violate the frozen output contract");
  }
  if (match_value_count % 3 != 0 || match_value_count / 3 != score_count ||
      (score_count > 0 && (matches == nullptr || scores == nullptr))) {
    return absl::InvalidArgumentError("LightGlue matches and scores have inconsistent shapes");
  }
  if (max_control_points == 0) {
    return absl::InvalidArgumentError("Maximum control point count must be positive");
  }
  auto metadata_status = validate_preprocessing_metadata(input);
  if (!metadata_status.ok())
    return metadata_status;

  std::vector<FeatureMatch> accepted;
  accepted.reserve(score_count);
  for (size_t match_index = 0; match_index < score_count; ++match_index) {
    const int64_t pair = matches[match_index * 3];
    const int64_t left_index = matches[match_index * 3 + 1];
    const int64_t right_index = matches[match_index * 3 + 2];
    if (pair != 0 || left_index < 0 || left_index >= static_cast<int64_t>(keypoints_per_image) || right_index < 0 ||
        right_index >= static_cast<int64_t>(keypoints_per_image)) {
      return absl::OutOfRangeError("LightGlue returned an invalid pair or keypoint index");
    }
    const float score = scores[match_index];
    if (!std::isfinite(score))
      return absl::InvalidArgumentError("LightGlue returned a non-finite score");
    if (!(score > minimum_score))
      continue;
    const float* left = keypoints + static_cast<size_t>(left_index) * 2;
    const float* right = keypoints + (keypoints_per_image + right_index) * 2;
    if (!std::isfinite(left[0]) || !std::isfinite(left[1]) || !std::isfinite(right[0]) || !std::isfinite(right[1])) {
      return absl::InvalidArgumentError("Feature matcher returned a non-finite keypoint");
    }
    if (left[0] < 0.0f || left[1] < 0.0f || right[0] < 0.0f || right[1] < 0.0f ||
        left[0] >= input.resized_sizes[0].width || left[1] >= input.resized_sizes[0].height ||
        right[0] >= input.resized_sizes[1].width || right[1] >= input.resized_sizes[1].height) {
      // Matches in a zero-padded region are not valid source coordinates.
      continue;
    }
    accepted.push_back({
        restore_feature_point({left[0], left[1]}, input.source_sizes[0], input.resized_sizes[0]),
        restore_feature_point({right[0], right[1]}, input.source_sizes[1], input.resized_sizes[1]),
        score,
        static_cast<int>(left_index),
        static_cast<int>(right_index),
    });
  }
  if (accepted.empty())
    return absl::NotFoundError("Feature matcher produced no usable matches");

  auto selected = SelectControlPoints(accepted, input.source_sizes[0], max_control_points);
  if (!selected.ok())
    return selected.status();
  FeatureMatchResult result;
  result.accepted_match_count = accepted.size();
  result.accepted = std::move(accepted);
  result.selected = std::move(*selected);
  return result;
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::PostprocessDeDoDe(
    const FeaturePairInput& input,
    const float* keypoints,
    size_t keypoint_count,
    const int64_t* matches,
    size_t match_count,
    const float* scores,
    size_t score_count,
    size_t max_control_points,
    float minimum_score) {
  constexpr size_t expected_keypoints = static_cast<size_t>(2) * kKeypointsPerImage * 2;
  if (keypoints == nullptr || keypoint_count != expected_keypoints || matches == nullptr ||
      match_count != kKeypointsPerImage || scores == nullptr || score_count != kKeypointsPerImage) {
    return absl::InvalidArgumentError("DeDoDe + LightGlue outputs violate the frozen contract");
  }
  if (max_control_points == 0)
    return absl::InvalidArgumentError("Maximum control point count must be positive");
  auto metadata_status = validate_preprocessing_metadata(input);
  if (!metadata_status.ok())
    return metadata_status;

  std::vector<FeatureMatch> accepted;
  accepted.reserve(kKeypointsPerImage);
  for (int left_index = 0; left_index < kKeypointsPerImage; ++left_index) {
    const int64_t right_index = matches[left_index];
    const float score = scores[left_index];
    if (right_index < -1 || right_index >= kKeypointsPerImage)
      return absl::OutOfRangeError("DeDoDe + LightGlue returned an invalid keypoint index");
    if (!std::isfinite(score))
      return absl::InvalidArgumentError("DeDoDe + LightGlue returned a non-finite score");
    if (right_index < 0 || !(score > minimum_score))
      continue;
    const float* left = keypoints + static_cast<size_t>(left_index) * 2;
    const float* right = keypoints + (static_cast<size_t>(kKeypointsPerImage) + right_index) * 2;
    if (!std::isfinite(left[0]) || !std::isfinite(left[1]) || !std::isfinite(right[0]) || !std::isfinite(right[1]))
      return absl::InvalidArgumentError("DeDoDe + LightGlue returned a non-finite keypoint");
    if (left[0] < 0.0f || left[1] < 0.0f || right[0] < 0.0f || right[1] < 0.0f ||
        left[0] >= input.resized_sizes[0].width || left[1] >= input.resized_sizes[0].height ||
        right[0] >= input.resized_sizes[1].width || right[1] >= input.resized_sizes[1].height) {
      continue;
    }
    accepted.push_back({
        {left[0] * input.source_sizes[0].width / input.resized_sizes[0].width,
         left[1] * input.source_sizes[0].height / input.resized_sizes[0].height},
        {right[0] * input.source_sizes[1].width / input.resized_sizes[1].width,
         right[1] * input.source_sizes[1].height / input.resized_sizes[1].height},
        score,
        left_index,
        static_cast<int>(right_index),
    });
  }
  return finish_matches(std::move(accepted), input.source_sizes[0], max_control_points);
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::PostprocessLoFTR(
    const FeaturePairInput& input,
    const float* left_keypoints,
    size_t left_keypoint_count,
    const float* right_keypoints,
    size_t right_keypoint_count,
    const float* scores,
    size_t score_count,
    size_t max_control_points,
    float minimum_score) {
  if (left_keypoint_count != score_count * 2 || right_keypoint_count != score_count * 2 ||
      (score_count > 0 && (left_keypoints == nullptr || right_keypoints == nullptr || scores == nullptr))) {
    return absl::InvalidArgumentError("LoFTR keypoints and scores have inconsistent shapes");
  }
  if (max_control_points == 0)
    return absl::InvalidArgumentError("Maximum control point count must be positive");
  auto metadata_status = validate_preprocessing_metadata(input);
  if (!metadata_status.ok())
    return metadata_status;

  std::vector<FeatureMatch> accepted;
  accepted.reserve(score_count);
  for (size_t index = 0; index < score_count; ++index) {
    const float* left = left_keypoints + index * 2;
    const float* right = right_keypoints + index * 2;
    const float score = scores[index];
    if (!std::isfinite(left[0]) || !std::isfinite(left[1]) || !std::isfinite(right[0]) || !std::isfinite(right[1]) ||
        !std::isfinite(score)) {
      return absl::InvalidArgumentError("LoFTR returned a non-finite match");
    }
    if (!(score > minimum_score) || left[0] < 0.0f || left[1] < 0.0f || right[0] < 0.0f || right[1] < 0.0f ||
        left[0] >= input.resized_sizes[0].width || left[1] >= input.resized_sizes[0].height ||
        right[0] >= input.resized_sizes[1].width || right[1] >= input.resized_sizes[1].height) {
      continue;
    }
    accepted.push_back({
        {left[0] * input.source_sizes[0].width / input.resized_sizes[0].width,
         left[1] * input.source_sizes[0].height / input.resized_sizes[0].height},
        {right[0] * input.source_sizes[1].width / input.resized_sizes[1].width,
         right[1] * input.source_sizes[1].height / input.resized_sizes[1].height},
        score,
        static_cast<int>(index),
        static_cast<int>(index),
    });
  }
  return finish_matches(std::move(accepted), input.source_sizes[0], max_control_points);
}

absl::StatusOr<std::vector<FeatureMatch>> FeatureMatcher::SelectControlPoints(
    const std::vector<FeatureMatch>& accepted,
    cv::Size left_source_size,
    size_t max_control_points) {
  if (max_control_points == 0) {
    return absl::InvalidArgumentError("Maximum control point count must be positive");
  }
  if (left_source_size.width <= 0 || left_source_size.height <= 0) {
    return absl::InvalidArgumentError("Feature match selection source size is invalid");
  }
  if (accepted.empty()) {
    return absl::NotFoundError("Feature matcher produced no usable matches");
  }

  // Balance occupied height bands before their horizontal cells. Giving every
  // cell equal weight lets a wide, textured wall consume the budget while
  // near-side matches occupy fewer columns. Keep score ranking within a cell
  // and a total final order so model-row permutations cannot change the PTO.
  constexpr size_t grid_columns = 16;
  constexpr size_t grid_rows = 9;
  std::array<std::array<std::vector<size_t>, grid_columns>, grid_rows> cells;
  for (size_t index = 0; index < accepted.size(); ++index) {
    const double normalized_x =
        std::clamp(static_cast<double>(accepted[index].left.x) / left_source_size.width, 0.0, 1.0);
    const double normalized_y =
        std::clamp(static_cast<double>(accepted[index].left.y) / left_source_size.height, 0.0, 1.0);
    const size_t column = std::min(grid_columns - 1, static_cast<size_t>(normalized_x * grid_columns));
    const size_t row = std::min(grid_rows - 1, static_cast<size_t>(normalized_y * grid_rows));
    cells[row][column].push_back(index);
  }
  const auto ranked = [&](size_t lhs, size_t rhs) {
    const FeatureMatch& left = accepted[lhs];
    const FeatureMatch& right = accepted[rhs];
    const auto key = [](const FeatureMatch& match) {
      return std::make_tuple(
          -match.score, match.left.y, match.left.x, match.right.y, match.right.x, match.left_index, match.right_index);
    };
    return key(left) < key(right);
  };
  const size_t selection_count = std::min(max_control_points, accepted.size());
  const auto interleave = [](const auto& groups, size_t limit) {
    std::vector<size_t> occupied;
    size_t total = 0;
    for (size_t index = 0; index < groups.size(); ++index) {
      if (!groups[index].empty()) {
        occupied.push_back(index);
        total += groups[index].size();
      }
    }
    limit = std::min(limit, total);
    std::vector<size_t> indices;
    indices.reserve(limit);
    for (size_t rank = 0; indices.size() < limit; ++rank) {
      // Visit opposite occupied edges alternately, so a partial round covers
      // both ends instead of stopping in the upper/left part of the image.
      for (size_t slot = 0; slot < occupied.size() && indices.size() < limit; ++slot) {
        const size_t index = slot % 2 == 0 ? slot / 2 : occupied.size() - 1 - slot / 2;
        const auto& group = groups[occupied[index]];
        if (rank < group.size())
          indices.push_back(group[rank]);
      }
    }
    return indices;
  };
  std::array<std::vector<size_t>, grid_rows> rows;
  for (size_t row = 0; row < grid_rows; ++row) {
    for (auto& cell : cells[row])
      std::sort(cell.begin(), cell.end(), ranked);
    rows[row] = interleave(cells[row], selection_count);
  }
  auto selected_indices = interleave(rows, selection_count);
  std::sort(selected_indices.begin(), selected_indices.end(), [&](size_t lhs, size_t rhs) {
    const FeatureMatch& left = accepted[lhs];
    const FeatureMatch& right = accepted[rhs];
    const auto key = [](const FeatureMatch& match) {
      return std::make_tuple(
          match.left.y, match.left.x, match.right.y, match.right.x, match.left_index, match.right_index, -match.score);
    };
    return key(left) < key(right);
  });
  std::vector<FeatureMatch> selected;
  selected.reserve(selection_count);
  for (size_t index : selected_indices)
    selected.push_back(accepted[index]);
  return selected;
}

bool FeatureMatcher::InfersConcurrently(ControlPointMatcher matcher, ControlPointFiltering filtering) {
  return matcher == ControlPointMatcher::kAkazeHamming && !filtering.epipolar_ransac &&
      !filtering.homography_consistency;
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::Infer(
    const cv::Mat& left_bgr,
    const cv::Mat& right_bgr,
    size_t max_control_points,
    const std::function<void()>& inference_complete,
    const std::function<bool()>& is_cancelled) const {
  if (is_cancelled && is_cancelled()) {
    return absl::CancelledError("Feature matching cancelled before preprocessing");
  }
  if (matcher_ == ControlPointMatcher::kAkazeHamming) {
    return InferAkaze(left_bgr, right_bgr, max_control_points, inference_complete, is_cancelled);
  }
  if (!session_)
    return absl::FailedPreconditionError("Feature matcher has no inference session");

  auto input = matcher_ == ControlPointMatcher::kLoFTR ? PrepareLoFTR(left_bgr, right_bgr)
      : input_channels_ == 1                           ? PrepareSuperPoint(left_bgr, right_bgr, resolution_)
                                                       : Prepare(left_bgr, right_bgr);
  if (!input.ok())
    return input.status();
  absl::StatusOr<std::vector<hm::onnx::Tensor>> outputs = absl::InternalError("Unknown feature matcher");
  if (matcher_ == ControlPointMatcher::kLoFTR) {
    const size_t image_plane = static_cast<size_t>(input->tensor_size.width) * input->tensor_size.height;
    const std::vector<int64_t> shape = {1, 1, input->tensor_size.height, input->tensor_size.width};
    outputs = session_->RunFloatInputs(
        {
            {"image0", shape, input->tensor.data(), image_plane},
            {"image1", shape, input->tensor.data() + image_plane, image_plane},
        },
        is_cancelled);
  } else if (matcher_ == ControlPointMatcher::kSuperPointLightGlue && input_channels_ == 1) {
    // LightGlue normalizes restored source-image coordinates, independently for
    // each camera. Supplying the actual sizes avoids treating batch padding as
    // part of the image and preserves the reference extractor's pixel centers.
    const std::array<float, 8> image_sizes = {
        static_cast<float>(input->source_sizes[0].width),
        static_cast<float>(input->source_sizes[0].height),
        static_cast<float>(input->resized_sizes[0].width),
        static_cast<float>(input->resized_sizes[0].height),
        static_cast<float>(input->source_sizes[1].width),
        static_cast<float>(input->source_sizes[1].height),
        static_cast<float>(input->resized_sizes[1].width),
        static_cast<float>(input->resized_sizes[1].height),
    };
    outputs = session_->RunFloatInputs(
        {
            {"images",
             {2, input_channels_, input->tensor_size.height, input->tensor_size.width},
             input->tensor.data(),
             input->tensor.size()},
            {"image_sizes", {2, 4}, image_sizes.data(), image_sizes.size()},
        },
        is_cancelled);
  } else {
    outputs = session_->RunFloat(
        "images",
        {2, input_channels_, input->tensor_size.height, input->tensor_size.width},
        input->tensor.data(),
        input->tensor.size(),
        is_cancelled);
  }
  if (!outputs.ok())
    return outputs.status();
  if (outputs->size() != 3)
    return absl::InternalError("Feature model returned an unexpected output count");
  if (inference_complete)
    inference_complete();

  auto first_count = outputs->at(0).element_count();
  auto second_count = outputs->at(1).element_count();
  auto score_count = outputs->at(2).element_count();
  if (!first_count.ok())
    return first_count.status();
  if (!second_count.ok())
    return second_count.status();
  if (!score_count.ok())
    return score_count.status();
  auto scores = outputs->at(2).float_data();
  if (!scores.ok())
    return scores.status();

  const float minimum_score = quality_ ? quality_->MinimumScore(matcher_) : kMinimumScore;
  const auto filter = [&](absl::StatusOr<FeatureMatchResult> matches) -> absl::StatusOr<FeatureMatchResult> {
    if (!matches.ok())
      return matches.status();
    return FilterMatches(std::move(*matches), *input, max_control_points, filtering_, matcher_);
  };
  if (matcher_ == ControlPointMatcher::kLoFTR) {
    auto left_keypoints = outputs->at(0).float_data();
    auto right_keypoints = outputs->at(1).float_data();
    if (!left_keypoints.ok())
      return left_keypoints.status();
    if (!right_keypoints.ok())
      return right_keypoints.status();
    return filter(PostprocessLoFTR(
        *input,
        *left_keypoints,
        *first_count,
        *right_keypoints,
        *second_count,
        *scores,
        *score_count,
        max_control_points,
        minimum_score));
  }

  auto matches = outputs->at(1).int64_data();
  if (!matches.ok())
    return matches.status();
  if (matcher_ == ControlPointMatcher::kDeDoDeLightGlue) {
    auto keypoints = outputs->at(0).float_data();
    if (!keypoints.ok())
      return keypoints.status();
    return filter(PostprocessDeDoDe(
        *input,
        *keypoints,
        *first_count,
        *matches,
        *second_count,
        *scores,
        *score_count,
        max_control_points,
        minimum_score));
  }

  if (sparse_keypoints_are_float_) {
    auto keypoints = outputs->at(0).float_data();
    if (!keypoints.ok())
      return keypoints.status();
    return filter(PostprocessSparse(
        *input,
        *keypoints,
        *first_count,
        *matches,
        *second_count,
        *scores,
        *score_count,
        max_control_points,
        sparse_keypoints_per_image_,
        minimum_score));
  }
  auto keypoints = outputs->at(0).int64_data();
  if (!keypoints.ok())
    return keypoints.status();
  std::vector<float> keypoint_values(*first_count);
  for (size_t index = 0; index < *first_count; ++index)
    keypoint_values[index] = static_cast<float>((*keypoints)[index]);
  return filter(PostprocessSparse(
      *input,
      keypoint_values.data(),
      keypoint_values.size(),
      *matches,
      *second_count,
      *scores,
      *score_count,
      max_control_points,
      sparse_keypoints_per_image_,
      minimum_score));
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::InferAkaze(
    const cv::Mat& left_bgr,
    const cv::Mat& right_bgr,
    size_t max_control_points,
    const std::function<void()>& inference_complete,
    const std::function<bool()>& is_cancelled) const {
  if (max_control_points == 0)
    return absl::InvalidArgumentError("Maximum control point count must be positive");
  auto status = validate_source_image(left_bgr, "Left");
  if (!status.ok())
    return status;
  status = validate_source_image(right_bgr, "Right");
  if (!status.ok())
    return status;
  auto left = detect_akaze(left_bgr, true, akaze_calibration_.left, quality_);
  if (!left.ok())
    return left.status();
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("AKAZE feature matching cancelled after left-image detection");
  auto right = detect_akaze(right_bgr, false, akaze_calibration_.right, quality_);
  if (!right.ok())
    return right.status();
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("AKAZE feature matching cancelled after right-image detection");
  if (left->descriptors.empty() || right->descriptors.empty())
    return absl::NotFoundError("AKAZE produced no usable M-LDB descriptors");

  std::vector<OneWayBinaryMatch> forward;
  std::vector<int> right_to_left(right->keypoints.size(), -1);
  if (quality_) {
    auto matches = MatchQualityBinaryDescriptors(
        left->descriptors, right->descriptors, kAkazeLoweRatio, quality_->akaze_max_hamming_fraction);
    if (!matches.ok())
      return matches.status();
    for (const auto& match : *matches) {
      forward.push_back({match.queryIdx, match.trainIdx, static_cast<int>(match.distance)});
      right_to_left[match.trainIdx] = match.queryIdx;
    }
  } else {
    forward = ratio_matches(left->descriptors, right->descriptors, kAkazeLoweRatio);
    const auto backward = ratio_matches(right->descriptors, left->descriptors, kAkazeLoweRatio);
    for (const auto& match : backward) {
      if (match.query >= 0 && static_cast<size_t>(match.query) < right_to_left.size())
        right_to_left[match.query] = match.train;
    }
  }
  const float descriptor_bits = static_cast<float>(left->descriptors.cols * 8);
  struct CandidateMatch {
    cv::Point2f left;
    cv::Point2f right;
    float score;
    int left_index;
    int right_index;
  };
  std::vector<CandidateMatch> candidates;
  candidates.reserve(forward.size());
  for (const auto& match : forward) {
    if (match.train < 0 || static_cast<size_t>(match.train) >= right_to_left.size() ||
        right_to_left[match.train] != match.query) {
      continue;
    }
    const cv::Point2f left_point = left->keypoints[match.query].pt;
    const cv::Point2f right_point = right->keypoints[match.train].pt;
    const float left_x = left_point.x / left->detector_size.width;
    const float right_x = right_point.x / right->detector_size.width;
    const float left_y = left_point.y / left->detector_size.height;
    const float right_y = right_point.y / right->detector_size.height;
    if (left_x < 0.5f || right_x > 0.5f || left_y < 0.2f || left_y > 0.8f || right_y < 0.2f || right_y > 0.8f ||
        std::abs(left_y - right_y) > 0.08f) {
      continue;
    }
    candidates.push_back({
        left_point,
        right_point,
        1.0f - static_cast<float>(match.distance) / descriptor_bits,
        match.query,
        match.train,
    });
  }
  std::vector<cv::Point2f> left_points;
  std::vector<cv::Point2f> right_points;
  left_points.reserve(candidates.size());
  right_points.reserve(candidates.size());
  for (const CandidateMatch& candidate : candidates) {
    left_points.push_back(candidate.left);
    right_points.push_back(candidate.right);
  }
  const auto inliers = FindGeometricInliers(left_points, right_points, filtering_, "AKAZE");
  if (!inliers.ok())
    return inliers.status();
  std::vector<FeatureMatch> accepted;
  accepted.reserve(inliers->size());
  for (size_t index : *inliers) {
    const CandidateMatch& candidate = candidates[index];
    accepted.push_back({
        akaze_rectified_source_point(*left, candidate.left),
        akaze_rectified_source_point(*right, candidate.right),
        candidate.score,
        candidate.left_index,
        candidate.right_index,
    });
  }
  std::stable_sort(
      accepted.begin(), accepted.end(), [](const FeatureMatch& left_match, const FeatureMatch& right_match) {
        return std::make_tuple(-left_match.score, left_match.left_index, left_match.right_index) <
            std::make_tuple(-right_match.score, right_match.left_index, right_match.right_index);
      });
  if (inference_complete)
    inference_complete();
  return finish_matches(std::move(accepted), left_bgr.size(), max_control_points);
}

absl::StatusOr<FeatureMatchResult> FeatureMatcher::FilterMatches(
    FeatureMatchResult matches,
    const FeaturePairInput& input,
    size_t max_control_points,
    ControlPointFiltering filtering,
    ControlPointMatcher matcher) {
  if (!filtering.epipolar_ransac && !filtering.homography_consistency)
    return matches;
  const auto metadata = validate_preprocessing_metadata(input);
  if (!metadata.ok())
    return metadata;
  const auto detector_point = [&](cv::Point2f point, size_t side) {
    const auto source = input.source_sizes[side];
    const auto detector = input.resized_sizes[side];
    const float offset = matcher == ControlPointMatcher::kSuperPointLightGlue ? 0.5f : 0.0f;
    return cv::Point2f(
        (point.x + offset) * detector.width / source.width - offset,
        (point.y + offset) * detector.height / source.height - offset);
  };
  std::vector<cv::Point2f> left, right;
  for (const auto& match : matches.accepted) {
    left.push_back(detector_point(match.left, 0));
    right.push_back(detector_point(match.right, 1));
  }
  const auto inliers = FindGeometricInliers(left, right, filtering, ControlPointMatcherName(matcher));
  if (!inliers.ok())
    return inliers.status();
  std::vector<FeatureMatch> accepted;
  for (size_t index : *inliers)
    accepted.push_back(matches.accepted[index]);
  return finish_matches(std::move(accepted), input.source_sizes[0], max_control_points);
}

absl::StatusOr<std::vector<size_t>> FeatureMatcher::FindGeometricInliers(
    const std::vector<cv::Point2f>& left,
    const std::vector<cv::Point2f>& right,
    ControlPointFiltering filtering,
    const std::string& matcher_name) {
  if (left.size() != right.size())
    return absl::InvalidArgumentError(matcher_name + " geometric filtering requires paired coordinates");
  if (filtering.epipolar_ransac && left.size() < 8)
    return absl::NotFoundError(matcher_name + " produced fewer than eight matches for epipolar filtering");
  for (size_t i = 0; i < left.size(); ++i) {
    if (!std::isfinite(left[i].x) || !std::isfinite(left[i].y) || !std::isfinite(right[i].x) ||
        !std::isfinite(right[i].y))
      return absl::InvalidArgumentError(matcher_name + " geometric filtering requires finite coordinates");
  }
  cv::Mat inlier_mask(static_cast<int>(left.size()), 1, CV_8U, cv::Scalar(1));
  if (filtering.epipolar_ransac) {
    const cv::Mat fundamental = cv::findFundamentalMat(left, right, cv::FM_RANSAC, 1.0, 0.99, 2000, inlier_mask);
    if (fundamental.empty() || inlier_mask.total() != left.size())
      return absl::NotFoundError(matcher_name + " could not estimate a fundamental matrix for matches");
    const size_t rejected = left.size() - cv::countNonZero(inlier_mask);
    if (rejected != 0)
      std::cerr << "WARNING: " << matcher_name << " epipolar RANSAC filtered " << rejected << " of " << left.size()
                << " candidate matches (threshold=1 detector pixel)\n";
  }

  cv::Mat mapping, inverse;
  if (filtering.homography_consistency && left.size() >= 16) {
    // Distant rink landmarks often agree on a projective mapping. A false
    // match can nevertheless sit exactly on a fitted epipolar line. Require
    // strong support before using this extra constraint: raw lens distortion
    // and parallax need not admit one homography. Fit at 8 detector pixels,
    // but reject only gross (>32px) contradictions in either direction.
    cv::Mat mapping_inliers;
    mapping = cv::findHomography(left, right, cv::USAC_MAGSAC, 8.0, mapping_inliers, 2000, 0.99);
    if (mapping.empty() || mapping_inliers.total() != left.size() ||
        cv::countNonZero(mapping_inliers) < 0.8 * left.size() || !cv::checkRange(mapping) ||
        cv::invert(mapping, inverse) == 0 || !cv::checkRange(inverse)) {
      mapping.release();
    }
  }
  constexpr double kMaxProjectionError = 32.0;
  const auto projection_error = [](const cv::Mat& transform, const cv::Point2f& from, const cv::Point2f& to) {
    const cv::Matx33d matrix(transform);
    const cv::Vec3d projected = matrix * cv::Vec3d(from.x, from.y, 1);
    if (std::abs(projected[2]) < 1e-12)
      return std::numeric_limits<double>::infinity();
    const double error = std::hypot(projected[0] / projected[2] - to.x, projected[1] / projected[2] - to.y);
    return std::isfinite(error) ? error : std::numeric_limits<double>::infinity();
  };
  std::vector<size_t> result;
  size_t rejected = 0;
  for (size_t i = 0; i < left.size(); ++i) {
    if (!inlier_mask.ptr<unsigned char>()[i])
      continue;
    if (!mapping.empty()) {
      const double forward_error = projection_error(mapping, left[i], right[i]);
      const double reverse_error = projection_error(inverse, right[i], left[i]);
      if (forward_error > kMaxProjectionError || reverse_error > kMaxProjectionError) {
        ++rejected;
        std::cerr << "WARNING: " << matcher_name << " homography consistency check filtered candidate index " << i
                  << " (zero-based): left=" << left[i] << " right=" << right[i]
                  << "; projection misses forward=" << forward_error << " reverse=" << reverse_error
                  << " (limit=" << kMaxProjectionError << "; coordinates and distances in detector pixels)\n";
        continue;
      }
    }
    result.push_back(i);
  }
  if (rejected != 0)
    std::cerr << "WARNING: " << matcher_name << " homography consistency check filtered " << rejected << " of "
              << result.size() + rejected << " input matches from " << left.size() << " candidates in this frame pair; "
              << result.size() << " matches remain before spatial capping\n";
  if ((filtering.epipolar_ransac || filtering.homography_consistency) && result.size() < 6)
    return absl::NotFoundError(matcher_name + " geometric filtering retained fewer than six matches");
  return result;
}

} // namespace hm::stitching
