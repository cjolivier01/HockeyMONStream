#pragma once

#include <cstddef>

#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"
#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/media/DisplayTransform.h"
#endif

namespace hm::gpu {

// Where the chroma samples of a 4:2:0 image sit among the luma samples. In
// each direction a chroma sample belongs to two luma samples: it sits on the
// first of them, co-sited, or half-way between the two. Both false is the
// centred siting of JPEG and MPEG-1; horizontal alone is MPEG-2's, which
// H.264 and HEVC use unless they say otherwise; both true is the top-left
// siting.
struct ChromaSiting {
  bool horizontal_cosited;
  bool vertical_cosited;
};

// A 4:2:0 image to write, kNv12 or kP010, with the matrix and range to encode
// it in. P010 keeps its ten bits in the high bits of sixteen.
struct Yuv420 {
  void* y;
  void* uv;
  size_t y_pitch, uv_pitch;
  int width, height;
  PixelFormat format;
  YuvEncoding color;
};

// kNv12 or kP010 to packed RGB of the same size. Luma is taken at each pixel.
// Chroma is taken at the pixel's place between the two chroma samples around
// it in each direction, by its distance from each, with the samples at an
// edge standing for what would lie beyond it. The matrix and range are the
// input descriptor's. Each component is rounded to the nearest code of the
// output and held to its range; alpha is opaque.
//
// Every output pixel is written and row padding is untouched. Input and
// output must not overlap and must stay alive until the stream has run this,
// also when submission fails. No allocation, no synchronisation, no readback.
// This is a matrix conversion and not one between transfer functions or
// primaries.
cudaError_t ConvertYuv420ToRgb(const Image& input, ChromaSiting siting, const PackedRgb& output, cudaStream_t stream);

#ifdef HSTREAM_USE_HIP
// Apply the camera's display orientation while reconstructing chroma on the
// original coded axes. A transpose exchanges the output dimensions.
cudaError_t ConvertOrientedYuv420ToRgb(
    const Image& input,
    ChromaSiting siting,
    const PackedRgb& output,
    media::DisplayTransform display,
    cudaStream_t stream);
#endif

// RGBA8, RGB10A2 or BGR10A2 to a 4:2:0 image of the same size, which has to be even
// in both directions. Luma is computed at each pixel. Each chroma sample is
// the chroma of the pixels around its place: in a direction where it sits
// half-way between two pixels, the mean of the two; where it sits on a pixel,
// that pixel twice and its two neighbours once, with the pixel at an edge
// standing for the one beyond it. Alpha is not read. Each code is rounded to
// the nearest and held to its range.
//
// Every sample of both planes is written and row padding is untouched. The
// same rules of overlap, lifetime, allocation and readback hold as above, and
// the two output planes must not overlap each other.
cudaError_t ConvertRgbToYuv420(const Image& input, const Yuv420& output, ChromaSiting siting, cudaStream_t stream);

// Resize the whole packed image and convert it directly to the sink's
// centered-chroma YUV surface. Nearest and bilinear align pixel centers
// and extend the edge pixels. Area takes the exact source footprint of each
// output pixel, including fractional source pixels. Cubic uses four-point
// Lagrange interpolation, Lanczos uses a normalized six-tap window, and
// both extend boundary pixels and clip RGB before conversion.
enum class RgbResizeFilter { kNearest, kBilinear, kArea, kCubic, kLanczos };
cudaError_t ScaleRgbToCenteredYuv420(
    const Image& input,
    const Yuv420& output,
    RgbResizeFilter filter,
    cudaStream_t stream);

} // namespace hm::gpu
