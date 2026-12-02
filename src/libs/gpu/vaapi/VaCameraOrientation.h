#pragma once

#include <gst/gst.h>
#include <optional>

#include "hstream/src/libs/media/DisplayTransform.h"

namespace hm::gpu {
// The input caps describe coded dimensions. A camera source announces a
// transposition here before its first buffer with the new display geometry.
inline constexpr char kDisplayTransposed[] = "hstream-display-transposed";
// A header with no matrix is identity. Ambiguous or non-orthogonal matrices
// cannot describe the single crop-free camera transform.
std::optional<media::DisplayTransform> CameraOrientation(GstBuffer* buffer);
} // namespace hm::gpu
