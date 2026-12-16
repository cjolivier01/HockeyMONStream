#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "cupano/pano/cudaPano.h"
#include "cupano/pano/cudaPanoN.h"
#include "hstream/src/libs/stitching/PanoStitcherMasks.h"

namespace hm::stitching {

// One of hm-cupano's two stitchers for a pair of cameras, behind the calls the
// stitcher stages of both GPU backends make. CudaStitchPano is written for
// exactly two cameras. CudaStitchPanoN takes two to eight and blends them with
// the cudaBlendN kernels; here it is given the same two. stitching.use_cuda_pano_n
// says which one a run builds. Both take the same control masks, blend
// settings and workspace choices and give a canvas of the same size. Wherever
// a camera covers it their pictures are identical under a hard seam and within
// one 8-bit step under a soft blend. Where none does, the N-camera stitcher's
// Laplacian blend leaves colour in pixels beside a camera's edge that the
// two-camera one leaves black (pano_stitcher_test).
template <typename T_pipeline, typename T_compute>
class PanoStitcher {
 public:
  using TwoCamera = hm::pano::cuda::CudaStitchPano<T_pipeline, T_compute>;
  using NCamera = hm::pano::cuda::CudaStitchPanoN<T_pipeline, T_compute>;

  // The arguments after the first are the two-camera stitcher's, in its order.
  PanoStitcher(
      bool use_cuda_pano_n,
      int batch_size,
      hm::pano::BlendSettings blend,
      const hm::pano::ControlMasks& control_masks,
      bool quiet,
      int max_output_width,
      bool compact_workspace) {
    if (use_cuda_pano_n) {
      n_camera_ = std::make_unique<NCamera>(
          batch_size, blend, ControlMasksForN(control_masks), quiet, max_output_width, compact_workspace);
    } else {
      two_camera_ =
          std::make_unique<TwoCamera>(batch_size, blend, control_masks, quiet, max_output_width, compact_workspace);
    }
  }

  // Takes over a two-camera stitcher its caller prepared.
  explicit PanoStitcher(TwoCamera&& stitcher) : two_camera_(std::make_unique<TwoCamera>(std::move(stitcher))) {}

  bool uses_cuda_pano_n() const {
    return n_camera_ != nullptr;
  }
  // The hm-cupano class this holds, for a log line or a benchmark's record.
  const char* class_name() const {
    return PanoStitcherClassName(uses_cuda_pano_n());
  }
  // Read only once status() is ok, as with either stitcher.
  int canvas_width() const {
    return n_camera_ ? n_camera_->canvas_width() : two_camera_->canvas_width();
  }
  int canvas_height() const {
    return n_camera_ ? n_camera_->canvas_height() : two_camera_->canvas_height();
  }
  CudaStatus status() const {
    return n_camera_ ? n_camera_->status() : two_camera_->status();
  }

  // The two-camera stitcher's process(), with its rules for the canvas, a
  // borrowed output and packed RGB10A2 frames. Both stitchers have them.
  template <typename T_input = T_pipeline>
  CudaStatusOr<std::unique_ptr<hm::CudaMat<T_pipeline>>> process(
      const hm::CudaMat<T_input>& left,
      const hm::CudaMat<T_input>& right,
      cudaStream_t stream,
      std::unique_ptr<hm::CudaMat<T_pipeline>>&& canvas,
      bool borrow_workspace_output = false) {
    if (two_camera_)
      return two_camera_->process(left, right, stream, std::move(canvas), borrow_workspace_output);
    const std::vector<const hm::CudaMat<T_input>*> cameras{&left, &right};
    return n_camera_->process(cameras, stream, std::move(canvas), borrow_workspace_output);
  }

 private:
  std::unique_ptr<TwoCamera> two_camera_;
  std::unique_ptr<NCamera> n_camera_;
};

} // namespace hm::stitching
