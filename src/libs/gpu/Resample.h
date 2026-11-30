#pragma once

#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::gpu {

// What NPP's two bilinear functions for images of four 8-bit channels do, for
// a build that has no NPP: nppiResize_8u_C4R_Ctx and
// nppiWarpAffineBack_8u_C4R_Ctx with NPPI_INTER_LINEAR. They follow NPP's
// arithmetic and not only its rule: single precision throughout, with a
// multiply and an add made one operation where NPP makes them one. Each such
// operation is written out, so the output is the same bytes whichever
// compiler builds this and whichever GPU runs it.
//
// Both take kRgba8, for any image of four bytes a pixel: the four channels
// are treated alike, the fourth included. A sample is taken from the four
// around its place, by its distance from each, and the result is rounded to
// the nearest code, a half going up. Input and output must not overlap and
// must stay alive until the stream has run the call, also when submission
// fails. No allocation, no synchronisation, no readback.

// A rectangle of an image, in pixels.
struct Rect {
  int x, y, width, height;
};

// A rectangle of the input resized onto a rectangle of the output, as NPP
// does it from version 13.2. Before that NPP placed the samples otherwise.
//
// Sample i of the destination rectangle, counted from the rectangle's first,
// is taken from i * s + (s / 2 - 1 / 2) samples after the source rectangle's
// first, where s is the source rectangle's size over the destination's. That
// puts the centre of each destination sample on the same point of the picture
// as the place it reads. A place before the rectangle's first sample is taken
// as that sample. Past the rectangle's last sample a place goes on by less
// than one sample, half a sample at the most before the float is rounded,
// and so takes from the one sample after the rectangle where the image has
// one, and from the last sample alone where it has none. NPP does both.
//
// Nothing but the destination rectangle is written, and every sample of it
// is, with one exception that NPP has too. A place is a float, and in a
// source rectangle of millions of samples a side the place of the last
// destination sample can come out one whole sample past the rectangle. That
// destination sample is left as it was. It cannot happen in a source
// rectangle of 4,194,304 samples a side or fewer.
//
// The source rectangle has to be two samples or more each way, as for NPP.
cudaError_t ResizeBilinear(
    const Image& input,
    Rect source,
    const PackedRgb& output,
    Rect destination,
    cudaStream_t stream);

// Each pixel (x, y) of the output taken from the place
// (m[0][0] x + m[0][1] y + m[0][2], m[1][0] x + m[1][1] y + m[1][2]) of the
// input, which is of the same size, as every version of NPP tried does it.
//
// The coefficients are taken as single precision. A pixel is written where
// its place is on the image, from the first sample to the last each way and
// those included; every other pixel is left as it was. A place that is no
// number, as coefficients that are not finite give, is on nothing. The image
// has to be two samples or more each way, as for NPP.
cudaError_t WarpAffineBack(const Image& input, const double matrix[2][3], const PackedRgb& output, cudaStream_t stream);

} // namespace hm::gpu
