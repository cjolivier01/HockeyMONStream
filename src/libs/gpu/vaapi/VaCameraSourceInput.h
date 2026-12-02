#pragma once

#include "hstream/src/libs/gpu/vaapi/VaVideoReader.h"

namespace hm::gpu {
// Prepares one camera's appsrc samples in pair-clock time. Coded dimensions
// stay on the VA caps. The converter consumes the orientation on the header.
class VaCameraSourceInput {
 public:
  VaCameraSourceInput(guint camera, media::FrameFlip correction, int display_width, int display_height)
      : camera_(camera), correction_(correction), display_width_(display_width), display_height_(display_height) {}
  using Sample = std::unique_ptr<GstSample, decltype(&gst_sample_unref)>;
  absl::StatusOr<Sample> Prepare(const VaVideoFrame& frame, uint64_t sequence, GstClockTime pts, GstClockTime duration);

 private:
  guint camera_;
  media::FrameFlip correction_;
  int display_width_, display_height_;
  std::unique_ptr<GstCaps, decltype(&gst_caps_unref)> input_caps_{nullptr, gst_caps_unref};
  std::unique_ptr<GstCaps, decltype(&gst_caps_unref)> output_caps_{nullptr, gst_caps_unref};
  bool transposed_ = false;
};

inline constexpr char kDisplayTransposed[] = "hstream-display-transposed";
} // namespace hm::gpu
