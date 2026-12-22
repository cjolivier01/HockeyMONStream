#include "hstream/src/libs/scoreboard/Scoreboard.h"
#include "ScoreboardCuda.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/scoreboard/ScoreboardRectangle.h"

#include "cupano/pano/cudaMat.h"
#include "cupano/utils/showImage.h"

#include "jetson-utils/cuda/cudaOverlay.h"
#include "jetson-utils/cuda/cudaWarp.h"

#include <opencv2/imgproc.hpp>
#include "absl/synchronization/mutex.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <stdexcept>
#include <type_traits>

#ifndef HSTREAM_USE_HIP
#include <cuda_runtime.h>
#endif

namespace hm {
namespace scoreboard {

namespace {

cv::Mat inversePerspectiveMatrix(const cv::Mat& perspective_matrix) {
  cv::Mat inverse_matrix;
  if (!cv::invert(perspective_matrix, inverse_matrix)) {
    throw std::runtime_error("Scoreboard: perspective matrix is not invertible.");
  }
  if (inverse_matrix.type() != CV_32F) {
    inverse_matrix.convertTo(inverse_matrix, CV_32F);
  }
  return inverse_matrix;
}

int cvDepth(CudaPixelType pixel_type) {
  return CV_MAT_DEPTH(cudaPixelTypeToCvType(pixel_type));
}

} // namespace

/**
 * @brief Computes the Euclidean distance between two points.
 */
template <typename T_pixel>
float Scoreboard<T_pixel>::pointDistance(const cv::Point2f& pt0, const cv::Point2f& pt1) {
  return cv::norm(pt0 - pt1);
}

/**
 * @brief Orders four points in clockwise order starting from the top-left.
 */
template <typename T_pixel>
std::vector<cv::Point2f> Scoreboard<T_pixel>::orderPointsClockwise(const std::vector<cv::Point2f>& pts) {
  if (pts.size() != 4) {
    throw std::runtime_error("orderPointsClockwise: exactly 4 points are required.");
  }

  std::vector<cv::Point2f> ordered(4);
  std::vector<float> sumPts, diffPts;
  for (const auto& pt : pts) {
    sumPts.push_back(pt.x + pt.y);
    diffPts.push_back(pt.x - pt.y);
  }

  // Top-left has the smallest sum.
  int tlIdx = std::min_element(sumPts.begin(), sumPts.end()) - sumPts.begin();
  // Bottom-right has the largest sum.
  int brIdx = std::max_element(sumPts.begin(), sumPts.end()) - sumPts.begin();
  // Top-right has the smallest difference.
  int trIdx = std::min_element(diffPts.begin(), diffPts.end()) - diffPts.begin();
  // Bottom-left has the largest difference.
  int blIdx = std::max_element(diffPts.begin(), diffPts.end()) - diffPts.begin();

  ordered[0] = pts[tlIdx];
  ordered[1] = pts[trIdx];
  ordered[2] = pts[brIdx];
  ordered[3] = pts[blIdx];

  return ordered;
}

/**
 * @brief Constructs a Scoreboard object.
 */
template <typename T_pixel>
Scoreboard<T_pixel>::Scoreboard(
    const std::vector<cv::Point2f>& srcPts,
    int destWidth,
    int destHeight,
    bool autoAspect,
    const cv::Rect* clipBox,
    Orientation flip)
    : destWidth_(destWidth), destHeight_(destHeight) {
  if (srcPts.size() != 4) {
    throw std::runtime_error("Scoreboard: exactly 4 source points required.");
  }

  // Order the points in clockwise order.
  // srcPts_ = orderPointsClockwise(srcPts);
  srcPts_ = srcPts;

  // Adjust the source points if a clipping rectangle is provided.
  if (clipBox != nullptr) {
    for (auto& pt : srcPts_) {
      pt.x -= clipBox->x;
      pt.y -= clipBox->y;
    }
  }

  for (const auto& point : srcPts_) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x < 0 || point.y < 0 || point.x > INT_MAX / 2 ||
        point.y > INT_MAX / 2)
      throw std::invalid_argument("Scoreboard source points must be finite panorama coordinates.");
  }
  if (destWidth < 2 || destHeight < 2 || !cv::isContourConvex(srcPts_) || cv::contourArea(srcPts_) < 1)
    throw std::invalid_argument("Scoreboard requires positive dimensions and a convex quadrilateral.");
  // Include the boundary pixels. Copying this ROI preserves the original
  // samples; only the perspective warp interpolates them.
  bboxSrc_ = cv::boundingRect(srcPts_);
  // Fractional edge coordinates need their upper bilinear neighbors too.
  for (const auto& point : srcPts_) {
    bboxSrc_.width = std::max(bboxSrc_.width, int(std::ceil(point.x)) - bboxSrc_.x + 1);
    bboxSrc_.height = std::max(bboxSrc_.height, int(std::ceil(point.y)) - bboxSrc_.y + 1);
  }
  for (auto& point : srcPts_) {
    point.x -= bboxSrc_.x;
    point.y -= bboxSrc_.y;
  }

  // Adjust output dimensions based on the source aspect ratio if autoAspect is true.
  if (autoAspect) {
    float wTop = pointDistance(srcPts_[0], srcPts_[1]);
    float wBottom = pointDistance(srcPts_[3], srcPts_[2]); // bottom-left to bottom-right
    float hLeft = pointDistance(srcPts_[0], srcPts_[3]);
    float hRight = pointDistance(srcPts_[1], srcPts_[2]);
    float wAvg = (wTop + wBottom) / 2.0f;
    float hAvg = (hLeft + hRight) / 2.0f;
    float aspectRatio = wAvg / hAvg;
    const double destWidthNew = std::trunc(double(destHeight_) * aspectRatio);
    const double destHeightNew = std::trunc(double(destWidth_) / aspectRatio);
    // Choose the adjustment that causes the least relative change.
    if (std::fabs(destWidth_ - destWidthNew) / float(destWidth_) <
        std::fabs(destHeight_ - destHeightNew) / float(destHeight_)) {
      if (!std::isfinite(destWidthNew) || destWidthNew < 2 || destWidthNew > INT_MAX)
        throw std::invalid_argument("Invalid aspect-adjusted scoreboard width");
      destWidth_ = static_cast<int>(destWidthNew);
    } else {
      if (!std::isfinite(destHeightNew) || destHeightNew < 2 || destHeightNew > INT_MAX)
        throw std::invalid_argument("Invalid aspect-adjusted scoreboard height");
      destHeight_ = static_cast<int>(destHeightNew);
    }
  }

  const auto dstPts = RectangleCorners(destWidth_, destHeight_, flip);

  // Map the original crop directly to the final, scaled destination rectangle.
  perspectiveMatrix_ = cv::getPerspectiveTransform(srcPts_, dstPts);
  if (perspectiveMatrix_.type() == CV_64F) {
    perspectiveMatrix_.convertTo(perspectiveMatrix_, CV_32F);
  }
  // The warp kernels need the inverse, and the matrix never changes after
  // construction, so invert it once instead of on every rewarp.
  inversePerspectiveMatrix_ = inversePerspectiveMatrix(perspectiveMatrix_);
}

/**
 * @brief Applies the perspective warp transformation to the input image.
 */
template <typename T_pixel>
cv::Mat Scoreboard<T_pixel>::forward_cv(const cv::Mat& inputImage) {
  cv::Mat warped;
  cv::warpPerspective(
      inputImage(bboxSrc_), warped, perspectiveMatrix_, cv::Size(destWidth_, destHeight_), cv::INTER_LINEAR);
  return warped;
}

template <typename T_pixel>
absl::Status Scoreboard<T_pixel>::forward_prod(
    const surface::Surface source_surface,
    const surface::Surface dest_surface,
    bool rewarp,
    cudaStream_t stream,
    Position position) {
  return forward_prod_at(
      source_surface, dest_surface, rewarp, stream, HorizontalOffset(position, dest_surface.width(), destWidth_));
}

template <typename T_pixel>
absl::Status Scoreboard<T_pixel>::forward_prod_at(
    const surface::Surface source_surface,
    const surface::Surface dest_surface,
    bool rewarp,
    cudaStream_t stream,
    int left) {
  absl::MutexLock lk(&mu_);
  if (size_t(bboxSrc_.x) + bboxSrc_.width > source_surface.width() ||
      size_t(bboxSrc_.y) + bboxSrc_.height > source_surface.height() || left < 0 ||
      size_t(left) + destWidth_ > dest_surface.width() || size_t(destHeight_) > dest_surface.height())
    return absl::InvalidArgumentError("Scoreboard exceeds source or destination dimensions");
  if (!warped_image_) {
    rewarp = true;
    working_image_ = std::make_unique<hm::CudaMat<T_pixel>>(/*B=*/1, bboxSrc_.width, bboxSrc_.height);
    warped_image_ = std::make_unique<hm::CudaMat<T_pixel>>(/*B=*/1, destWidth_, destHeight_);
  }

  if (rewarp) {
    assert(source_surface.bytes_per_pixel() == sizeof(T_pixel));
    assert(source_surface.pitch() % source_surface.bytes_per_pixel() == 0);
    assert(working_image_);

    const auto* source = source_surface.dataptr<const unsigned char*>() + size_t(bboxSrc_.y) * source_surface.pitch() +
        bboxSrc_.x * sizeof(T_pixel);
    cudaError_t cuerr = cudaMemcpy2DAsync(
        working_image_->data(),
        working_image_->pitch(),
        source,
        source_surface.pitch(),
        bboxSrc_.width * sizeof(T_pixel),
        bboxSrc_.height,
        cudaMemcpyDeviceToDevice,
        stream);
    if (cuerr != cudaSuccess)
      return absl::InternalError(TO_STRING("Scoreboard ROI copy failed: " << cudaGetErrorString(cuerr)));

    if constexpr (std::is_same_v<T_pixel, uchar4>) {
      cuerr = make_scoreboard_opaque(
          working_image_->data(), working_image_->pitch(), working_image_->width(), working_image_->height(), stream);
      if (cuerr != cudaSuccess) {
        return absl::InternalError(TO_STRING("Scoreboard alpha preparation failed: " << cudaGetErrorString(cuerr)));
      }
    }

    static const float border[] = {0, 0, 0, 0};
    assert(perspectiveMatrix_.type() == CV_32F && perspectiveMatrix_.rows == 3 && perspectiveMatrix_.cols == 3);
    cuerr = warpPerspectiveCudaRaw(
        working_image_->data_raw(),
        working_image_->pitch(),
        working_image_->width(),
        working_image_->height(),
        warped_image_->data_raw(),
        warped_image_->pitch(),
        warped_image_->width(),
        warped_image_->height(),
        inversePerspectiveMatrix_.ptr<float>(),
        cvDepth(working_image_->cuda_pixel_type()),
        working_image_->channels(),
        cv::INTER_LINEAR,
        cv::BORDER_CONSTANT,
        &border[0],
        stream);
    if (cuerr != cudaSuccess) {
      return absl::InternalError(TO_STRING("Scoreboard warpPerspectiveCudaRaw failed: " << cudaGetErrorString(cuerr)));
    }
    if constexpr (std::is_same_v<T_pixel, uchar4>) {
      cuerr = unpremultiply_scoreboard(
          warped_image_->data(), warped_image_->pitch(), warped_image_->width(), warped_image_->height(), stream);
      if (cuerr != cudaSuccess) {
        return absl::InternalError(TO_STRING("Scoreboard edge alpha correction failed: " << cudaGetErrorString(cuerr)));
      }
    }
  }

  assert(dest_surface.bytes_per_pixel() == sizeof(T_pixel));

  cudaError_t cuErr = cudaOverlayPitch<T_pixel>(
      warped_image_->data(),
      destWidth_,
      destHeight_,
      warped_image_->pitch(),
      dest_surface.dataptr<T_pixel*>(),
      dest_surface.width(),
      dest_surface.height(),
      dest_surface.pitch(),
      /*x=*/left,
      /*y=*/0,
      stream);
  if (cuErr != cudaSuccess) {
    return absl::InternalError(TO_STRING("Scoreboard cudaOverlayPitch failed: " << cudaGetErrorString(cuErr)));
  }
  // SHOW_IMAGE(&hm::cudaMat<uchar4>(dest_surface));
  return absl::OkStatus();
}

template <typename T_pixel>
cv::Mat Scoreboard<T_pixel>::forward_cuda(const cv::Mat& inputImage) {
  cudaError_t cuErr = cudaSetDevice(0);
  (void)cuErr;
  cudaStream_t stream;
  cuErr = cudaStreamCreate(&stream);
  (void)cuErr;

  hm::CudaMat<T_pixel> full_image(inputImage);
  hm::CudaMat<T_pixel> source_crop(inputImage(bboxSrc_).clone());

  absl::MutexLock lk(&mu_);
  if (!warped_image_) {
    warped_image_ = std::make_unique<hm::CudaMat<T_pixel>>(/*B=*/1, destWidth_, destHeight_);
  }

  static const float border[] = {0, 0, 0, 0};
  assert(perspectiveMatrix_.type() == CV_32F && perspectiveMatrix_.rows == 3 && perspectiveMatrix_.cols == 3);
  cuErr = warpPerspectiveCudaRaw(
      source_crop.data_raw(),
      source_crop.pitch(),
      source_crop.width(),
      source_crop.height(),
      warped_image_->data_raw(),
      warped_image_->pitch(),
      warped_image_->width(),
      warped_image_->height(),
      inversePerspectiveMatrix_.ptr<float>(),
      cvDepth(full_image.cuda_pixel_type()),
      full_image.channels(),
      cv::INTER_LINEAR,
      cv::BORDER_CONSTANT,
      &border[0],
      stream);
  (void)cuErr;
  cuErr = cudaOverlayPitch<T_pixel>(
      warped_image_->data(),
      warped_image_->width(),
      warped_image_->height(),
      warped_image_->pitch(),
      full_image.data(),
      full_image.width(),
      full_image.height(),
      full_image.pitch(),
      /*x=*/0,
      /*y=*/0,
      stream);
  (void)cuErr;

  SHOW_IMAGE(&full_image);

  cudaStreamDestroy(stream);
  return full_image.download();
}

template class Scoreboard<uchar3>;
template class Scoreboard<uchar4>;

} // namespace scoreboard
} // namespace hm
