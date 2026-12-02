#pragma once

#include "hstream/src/libs/gpu/vaapi/VaStereoSourcePump.h"

namespace hm::program {

struct VaStereoSourceConfig {
  struct Camera {
    media::FrameFlip correction;
    int display_width, display_height;
  };
  std::array<Camera, 2> cameras;
  unsigned gpu_id, queued_pairs, converter_buffers;
};

// One replaceable source chain. Its src pad carries a lossless batch of two
// packed surfaces. The pipeline owner stops the bin before detaching it.
class VaStereoSourceBin {
 public:
  static absl::StatusOr<std::unique_ptr<VaStereoSourceBin>> Create(const VaStereoSourceConfig& config);

  // Borrowed. Adding the bin to a pipeline gives the pipeline its own ref.
  GstElement* element() const {
    return bin_.get();
  }
  gpu::VaStereoSourcePump& pump() const {
    return *pump_;
  }

 private:
  using Bin = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
  VaStereoSourceBin(Bin bin, std::unique_ptr<gpu::VaStereoSourcePump> pump)
      : bin_(std::move(bin)), pump_(std::move(pump)) {}
  Bin bin_;
  std::unique_ptr<gpu::VaStereoSourcePump> pump_;
};

} // namespace hm::program
