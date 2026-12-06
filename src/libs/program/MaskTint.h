#pragma once

#include <cstddef>
#include <cstdint>

#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::program {
// One coverage value for each pixel, 0 for none and 255 for all, on the
// device.
struct MaskImage {
  const uint8_t* data;
  size_t pitch;
  int width, height;
};

// Where a picture's point lies in the mask, in pixels of each: the point
// (x, y) of the picture is at origin + x * across + y * down in the mask. A
// pixel's own place is its centre.
struct MaskPlacement {
  float origin_x, origin_y, across_x, across_y, down_x, down_y;
};

// Blends one colour over a 4:2:0 picture where the mask covers it, on the
// caller's stream. A luma sample takes the mask between the four mask pixels
// nearest its place, and none beyond the mask's edge. A fully covered sample
// moves `opacity` of the way to the colour. A chroma sample moves by the mean
// of its four luma samples' share. red, green and blue are 0 to 1, in the
// picture's own encoding. The picture is kNv12 or kP010 with even sides, and
// the mask must stay as it is until the stream has completed.
cudaError_t TintYuv420ByMask(
    const gpu::Yuv420& picture,
    const MaskImage& mask,
    const MaskPlacement& placement,
    float red,
    float green,
    float blue,
    float opacity,
    cudaStream_t stream);
} // namespace hm::program
