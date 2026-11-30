#include "hstream/src/libs/gpu/Resample.h"

#include <algorithm>
#include <cstdint>

// Which multiplies and adds are one operation is NPP's arithmetic: it decides
// the last bit of a place and so, now and then, a code. So no compiler may
// choose. Every multiply of floats in a kernel here either is the multiply of
// an fmaf or goes into an fmaf as what is added, and nothing is left for a
// compiler to join. Floats under the least one that has all its digits are
// kept as they are, as NPP keeps them; the build asks the HIP compiler for
// that by name, since what it does by default depends on the GPU.

namespace hm::gpu {
namespace {

// The most blocks a grid may have down. A taller image is covered by each
// thread taking the rows that are a whole grid apart.
constexpr int kMostBlocksDown = 65535;

// One direction of a place: the two samples around it, and how far it is from
// the first of them.
struct Taps {
  int first, second;
  float weight;
};

// `place` is counted from sample `first` and is not negative; `last` is the
// last sample there is.
__device__ Taps Around(float place, int first, int last) {
  const float whole = floorf(place);
  const int at = first + static_cast<int>(whole);
  return {at, min(at + 1, last), place - whole};
}

// One output pixel: each channel from the four samples around its place.
__device__ void Sample(const uint8_t* image, size_t pitch, Taps across, Taps down, uint8_t* pixel) {
  const uint8_t* top = image + static_cast<size_t>(down.first) * pitch;
  const uint8_t* bottom = image + static_cast<size_t>(down.second) * pitch;
  const size_t left = static_cast<size_t>(across.first) * 4, right = static_cast<size_t>(across.second) * 4;
  const float x = across.weight, y = down.weight;
  for (int channel = 0; channel < 4; ++channel) {
    const float a = top[left + channel], b = top[right + channel];
    const float c = bottom[left + channel], d = bottom[right + channel];
    const float upper = fmaf(a, 1 - x, b * x), lower = fmaf(c, 1 - x, d * x);
    pixel[channel] = static_cast<uint8_t>(fmaf(upper, 1 - y, lower * y) + .5f);
  }
}

// One direction of a resize: the place of destination sample i is
// i * scale + offset samples after `first`, the source rectangle's first, and
// never before it. `extent` is the rectangle's size and `last` the image's
// last sample.
struct Axis {
  float scale, offset, extent;
  int first, last;
};

// The samples around the place of destination sample `at`, or none. Worked
// out exactly, a place is always inside the rectangle's extent. As a float,
// in a rectangle of millions of samples, the last one can come out on the
// extent itself, a sample past the rectangle; NPP writes nothing for such a
// sample, and neither does this. It also keeps every read on the image.
__device__ bool ResizeTaps(int at, Axis axis, Taps* taps) {
  const float place = fmaxf(fmaf(static_cast<float>(at), axis.scale, axis.offset), 0.f);
  if (!(place < axis.extent))
    return false;
  *taps = Around(place, axis.first, axis.last);
  return true;
}

// `target` is the first pixel of the destination rectangle, and the width and
// the height are the rectangle's.
__global__ void Resize(
    const uint8_t* image,
    size_t pitch,
    Axis across,
    Axis down,
    uint8_t* target,
    size_t target_pitch,
    int width,
    int height) {
  const int x = blockIdx.x * blockDim.x + threadIdx.x;
  Taps columns, rows;
  if (x >= width || !ResizeTaps(x, across, &columns))
    return;
  for (int y = blockIdx.y * blockDim.y + threadIdx.y; y < height; y += gridDim.y * blockDim.y)
    if (ResizeTaps(y, down, &rows))
      Sample(image, pitch, columns, rows, target + static_cast<size_t>(y) * target_pitch + static_cast<size_t>(x) * 4);
}

struct Affine {
  float a, b, c, d, e, f;
};

__global__ void Warp(
    const uint8_t* image,
    size_t pitch,
    Affine m,
    uint8_t* target,
    size_t target_pitch,
    int width,
    int height) {
  const int x = blockIdx.x * blockDim.x + threadIdx.x;
  if (x >= width)
    return;
  const float right = static_cast<float>(width - 1), bottom = static_cast<float>(height - 1);
  for (int y = blockIdx.y * blockDim.y + threadIdx.y; y < height; y += gridDim.y * blockDim.y) {
    const float across = fmaf(m.a, static_cast<float>(x), m.b * static_cast<float>(y)) + m.c;
    const float down = fmaf(m.d, static_cast<float>(x), m.e * static_cast<float>(y)) + m.f;
    // Written so that a place that is no number is on nothing.
    if (across >= 0 && across <= right && down >= 0 && down <= bottom)
      Sample(
          image,
          pitch,
          Around(across, 0, width - 1),
          Around(down, 0, height - 1),
          target + static_cast<size_t>(y) * target_pitch + static_cast<size_t>(x) * 4);
  }
}

bool Overlap(const void* a, size_t a_size, const void* b, size_t b_size) {
  const auto a_start = reinterpret_cast<uintptr_t>(a), b_start = reinterpret_cast<uintptr_t>(b);
  return a_start < b_start + b_size && b_start < a_start + a_size;
}

// Two images of four 8-bit channels that share no bytes.
bool Valid(const Image& input, const PackedRgb& output) {
  const Image destination{output.data, nullptr, output.pitch, 0, output.width, output.height, output.format};
  return input.format == PixelFormat::kRgba8 && output.format == PixelFormat::kRgba8 && ValidateImage(input) &&
      ValidateImage(destination) &&
      !Overlap(input.plane0, input.pitch0 * input.height, output.data, output.pitch * output.height);
}

bool Within(Rect rect, int width, int height) {
  return rect.x >= 0 && rect.y >= 0 && rect.width > 0 && rect.height > 0 && rect.width <= width - rect.x &&
      rect.height <= height - rect.y;
}

// The scale by a division in single precision and the offset from it in
// single precision, as NPP has them. Half the scale is exact, so the offset
// is the same float whether or not a compiler makes one operation of it.
Axis ResizeAxis(int image, int first, int size, int target) {
  const float scale = static_cast<float>(size) / static_cast<float>(target);
  return {scale, .5f * scale - .5f, static_cast<float>(size), first, image - 1};
}

dim3 Grid(int width, int height) {
  return dim3((width + 15) / 16, std::min((height + 15) / 16, kMostBlocksDown));
}

} // namespace

cudaError_t ResizeBilinear(
    const Image& input,
    Rect source,
    const PackedRgb& output,
    Rect destination,
    cudaStream_t stream) {
  if (!Valid(input, output) || !Within(source, input.width, input.height) ||
      !Within(destination, output.width, output.height) || source.width < 2 || source.height < 2)
    return cudaErrorInvalidValue;
  Resize<<<Grid(destination.width, destination.height), dim3(16, 16), 0, stream>>>(
      static_cast<const uint8_t*>(input.plane0),
      input.pitch0,
      ResizeAxis(input.width, source.x, source.width, destination.width),
      ResizeAxis(input.height, source.y, source.height, destination.height),
      static_cast<uint8_t*>(output.data) + static_cast<size_t>(destination.y) * output.pitch +
          static_cast<size_t>(destination.x) * 4,
      output.pitch,
      destination.width,
      destination.height);
  return cudaGetLastError();
}

cudaError_t WarpAffineBack(
    const Image& input,
    const double matrix[2][3],
    const PackedRgb& output,
    cudaStream_t stream) {
  if (!matrix || !Valid(input, output) || input.width != output.width || input.height != output.height ||
      input.width < 2 || input.height < 2)
    return cudaErrorInvalidValue;
  const Affine m{
      static_cast<float>(matrix[0][0]),
      static_cast<float>(matrix[0][1]),
      static_cast<float>(matrix[0][2]),
      static_cast<float>(matrix[1][0]),
      static_cast<float>(matrix[1][1]),
      static_cast<float>(matrix[1][2]),
  };
  Warp<<<Grid(input.width, input.height), dim3(16, 16), 0, stream>>>(
      static_cast<const uint8_t*>(input.plane0),
      input.pitch0,
      m,
      static_cast<uint8_t*>(output.data),
      output.pitch,
      input.width,
      input.height);
  return cudaGetLastError();
}

} // namespace hm::gpu
