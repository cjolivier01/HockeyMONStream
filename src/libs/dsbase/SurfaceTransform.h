#pragma once

// The kernel behind the AMD NvBufSurfTransform: one four-byte-per-pixel
// surface resampled into a rectangle of another.

#include <cstdint>

#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::dsbase {

struct TransformImage {
  void* data;
  uint32_t pitch;
  uint32_t width;
  uint32_t height;
};

struct TransformRect {
  uint32_t left;
  uint32_t top;
  uint32_t width;
  uint32_t height;
};

enum class TransformFilter { kNearest, kBilinear, kArea };

// Packed 10:10:10:2 pixels are interpolated per channel, eight-bit ones per
// byte. The rectangles must lie inside their images and be non-empty. The
// work is queued on `stream`.
cudaError_t ResamplePacked4(
    const TransformImage& source,
    const TransformRect& from,
    const TransformImage& target,
    const TransformRect& to,
    TransformFilter filter,
    bool ten_bit,
    cudaStream_t stream);

} // namespace hm::dsbase
