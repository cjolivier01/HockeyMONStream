#pragma once

#include <array>

#include "cupano/cuda/cudaTypes.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"

namespace hm::stitcher {

bool isRgb10A2ColorFormat(NvBufSurfaceColorFormat format);

cudaError_t unpackRgb10A2ToHalf4(
    const NvBufSurfaceParams* input,
    half4* output,
    size_t output_pitch,
    cudaStream_t stream);

// Four corners of a convex region of a conversion's output, in order around it, x then y. They are
// output pixel coordinates, after the rotation the conversion applies, and a pixel's centre is at
// its integer coordinates. The conversions below leave that region ungraded.
using UngradedQuad = std::array<std::array<float, 2>, 4>;

// How far outside the quad a pixel is still left ungraded: each edge is moved out by this many
// pixels. A bilinear read at the quad's border takes the pixel beyond it and a bicubic one the
// next as well, and what reads the quad must find no graded pixel among them.
constexpr float kUngradedQuadMarginPixels = 2.0f;

// Whether the corners are finite and turn the same way at each of them. The conversions refuse
// any other quad.
bool isConvexQuad(const UngradedQuad& quad);

// Both conversions take an optional quad. A pixel whose centre is inside it, grown by the margin
// above, is converted with no shadow lift, no black-point toe and no exposure gain: byte for byte
// what the same call gives with a zero lift and a zero exposure. Without a quad every pixel is
// graded.
cudaError_t convertHalf4ToRgba8(
    const half4* input,
    size_t input_pitch,
    int input_width,
    int input_height,
    NvBufSurfaceParams* output,
    double rotation_degrees,
    float shadow_lift_percent,
    bool lift_shadow_black_point,
    float exposure,
    cudaStream_t stream,
    const UngradedQuad* ungraded = nullptr);

cudaError_t convertHalf4ToBgr10A2(
    const half4* input,
    size_t input_pitch,
    int input_width,
    int input_height,
    NvBufSurfaceParams* output,
    double rotation_degrees,
    float shadow_lift_percent,
    bool lift_shadow_black_point,
    float exposure,
    cudaStream_t stream,
    const UngradedQuad* ungraded = nullptr);

// Calibration must observe the stitched image before user-facing tone controls.
cudaError_t convertHalf4ToCalibrationRgba8(
    const half4* input,
    size_t input_pitch,
    int input_width,
    int input_height,
    NvBufSurfaceParams* output,
    double rotation_degrees,
    cudaStream_t stream);

} // namespace hm::stitcher
