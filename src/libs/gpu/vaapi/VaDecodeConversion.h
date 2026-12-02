#pragma once

#include <gst/video/video.h>
#include <nvbufsurface.h>

#include "absl/status/statusor.h"
#include "hstream/src/libs/gpu/ColorConvert.h"

namespace hm::gpu {

// Negotiated conversion of a single progressive, linear VA NV12 or P010
// surface into a dsbase allocation of the same size.
class VaDecodeConversion {
 public:
  static absl::StatusOr<VaDecodeConversion> FromCaps(const GstCaps* caps);

  // Publish these values in the RGB output caps. RGBA surface format enums
  // alone cannot represent all input primaries and transfer functions.
  GstVideoColorimetry rgb_colorimetry() const {
    return rgb_colorimetry_;
  }

  // The caller holds the exclusive, one-entry output on the stream's current
  // HIP device. A successful call completes all pixel writes on that stream
  // before marking the surface filled and releasing the imported frame.
  absl::Status Convert(GstBuffer* input, NvBufSurface& output, hipStream_t stream) const;

 private:
  VaDecodeConversion() = default;
  Image image_{};
  ChromaSiting siting_{};
  GstVideoColorimetry rgb_colorimetry_{};
};

} // namespace hm::gpu
