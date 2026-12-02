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

// Maps a destination pixel to the unrotated destination grid. The flips
// apply to its axes after the optional transpose.
struct TransformOrientation {
  bool transpose;
  bool reverse_x;
  bool reverse_y;
};

enum class TransformFilter { kNearest, kBilinear, kArea, kCubic, kLanczos };

// Packed 10:10:10:2 pixels are interpolated per channel, eight-bit ones per
// byte. The rectangles must lie inside their images and be non-empty. The
// work is queued on `stream`.
cudaError_t ResamplePacked4(
    const TransformImage& source,
    const TransformRect& from,
    const TransformImage& target,
    const TransformRect& to,
    TransformFilter filter,
    TransformOrientation orientation,
    bool ten_bit,
    bool output_ten_bit,
    cudaStream_t stream);

} // namespace hm::dsbase
