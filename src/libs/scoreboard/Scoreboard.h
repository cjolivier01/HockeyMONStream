#pragma once

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/common/Status.h"
#endif
#include "cupano/pano/cudaMat.h"
#include "hstream/src/libs/common/Surface.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"

#include <memory>
#include <vector>

namespace hm {
namespace scoreboard {

/**
 * @brief A class for applying perspective transforms to scoreboard images.
 *
 * This class orders the source points, computes a perspective transform matrix,
 * and applies the transform to a given image to extract the scoreboard region.
 */
template <typename T_pixel>
class Scoreboard {
 public:
  /**
   * @brief Constructs a Scoreboard object.
   *
   * @param srcPts Four source points ordered top-left, top-right, bottom-right, bottom-left.
   * @param destWidth Desired output width.
   * @param destHeight Desired output height.
   * @param autoAspect If true, adjusts the output dimensions based on the source aspect ratio.
   * @param clipBox Optional pointer to a clipping rectangle; if provided, it is subtracted from the source points.
   */
  Scoreboard(
      const std::vector<cv::Point2f>& srcPts,
      int destWidth,
      int destHeight,
      bool autoAspect = true,
      const cv::Rect* clipBox = nullptr,
      Orientation flip = {});

  /**
   * @brief Applies the perspective warp transformation to the input image.
   *
   * Maps original source pixels directly to the final output dimensions.
   *
   * @param inputImage The input image.
   * @return cv::Mat The warped image.
   */
  cv::Mat forward_cv(const cv::Mat& inputImage);
  cv::Mat forward_cuda(const cv::Mat& inputImage);
  absl::Status forward_prod(
      const surface::Surface source_surface,
      const surface::Surface dest_surface,
      bool rewarp,
      cudaStream_t stream,
      Position position = Position::kUpperLeft);
  absl::Status forward_prod_at(
      const surface::Surface source_surface,
      const surface::Surface dest_surface,
      bool rewarp,
      cudaStream_t stream,
      int left);

  /**
   * @brief Gets the final output width.
   *
   * @return int The width of the warped image.
   */
  int getWidth() const;

  /**
   * @brief Gets the final output height.
   *
   * @return int The height of the warped image.
   */
  int getHeight() const;

 private:
  /**
   * @brief Orders four points in clockwise order starting from the top-left.
   *
   * This method uses the sum and difference of coordinates to determine the order.
   *
   * @param pts Vector of four points.
   * @return std::vector<cv::Point2f> The points in clockwise order.
   */
  static std::vector<cv::Point2f> orderPointsClockwise(const std::vector<cv::Point2f>& pts);

  /**
   * @brief Computes the Euclidean distance between two points.
   *
   * @param pt0 First point.
   * @param pt1 Second point.
   * @return float The Euclidean distance.
   */
  static float pointDistance(const cv::Point2f& pt0, const cv::Point2f& pt1);

  absl::Mutex mu_;
  std::vector<cv::Point2f> srcPts_; ///< Source points in clockwise order.
  cv::Rect bboxSrc_; ///< Bounding box of the source points.
  int destWidth_{0}; ///< Final output width.
  int destHeight_{0}; ///< Final output height.
  cv::Mat perspectiveMatrix_; ///< Perspective transformation matrix.
  cv::Mat inversePerspectiveMatrix_; ///< Inverse of perspectiveMatrix_, precomputed for the warp kernels.
  std::unique_ptr<hm::CudaMat<T_pixel>> working_image_ ABSL_GUARDED_BY(mu_);
  std::unique_ptr<hm::CudaMat<T_pixel>> warped_image_ ABSL_GUARDED_BY(mu_);
};

/**
 * @brief Gets the final output width.
 */
template <typename T_pixel>
inline int Scoreboard<T_pixel>::getWidth() const {
  return destWidth_;
}

/**
 * @brief Gets the final output height.
 */
template <typename T_pixel>
inline int Scoreboard<T_pixel>::getHeight() const {
  return destHeight_;
}

} // namespace scoreboard
} // namespace hm
