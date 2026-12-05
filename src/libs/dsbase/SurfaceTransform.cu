#include "hstream/src/libs/dsbase/SurfaceTransform.h"
#include "hstream/src/libs/gpu/PackedInterpolation.cuh"

namespace hm::dsbase {
namespace {
struct Pixel {
  float channel[4];
};

__device__ Pixel load(const unsigned char* data, uint32_t pitch, int x, int y, bool ten_bit) {
  const uint32_t word = *reinterpret_cast<const uint32_t*>(data + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4);
  Pixel pixel;
  if (ten_bit) {
    pixel.channel[0] = word & 1023u;
    pixel.channel[1] = (word >> 10) & 1023u;
    pixel.channel[2] = (word >> 20) & 1023u;
    pixel.channel[3] = word >> 30;
  } else {
    pixel.channel[0] = word & 255u;
    pixel.channel[1] = (word >> 8) & 255u;
    pixel.channel[2] = (word >> 16) & 255u;
    pixel.channel[3] = word >> 24;
  }
  return pixel;
}

__device__ uint32_t store(const Pixel& pixel, bool ten_bit) {
  const float colour = ten_bit ? 1023.f : 255.f;
  const float alpha = ten_bit ? 3.f : 255.f;
  uint32_t value[4];
  for (int i = 0; i < 4; ++i) {
    const float limit = i == 3 ? alpha : colour;
    value[i] = static_cast<uint32_t>(fminf(fmaxf(pixel.channel[i] + 0.5f, 0.f), limit));
  }
  return ten_bit ? value[0] | (value[1] << 10) | (value[2] << 20) | (value[3] << 30)
                 : value[0] | (value[1] << 8) | (value[2] << 16) | (value[3] << 24);
}

// Express source-pixel edges in units of 1 / destination_extent. All
// boundary and weight arithmetic is exact even for non-integral scale ratios.
struct Footprint {
  uint64_t begin;
  uint64_t end;
  uint32_t units;
  uint32_t first;
  uint32_t last;

  __device__ Footprint(uint32_t coordinate, uint32_t source_extent, uint32_t destination_extent)
      : begin(static_cast<uint64_t>(coordinate) * source_extent),
        end(begin + source_extent),
        units(destination_extent),
        first(begin / units),
        last((end - 1) / units) {}

  __device__ uint64_t overlap(uint32_t index) const {
    const uint64_t low = static_cast<uint64_t>(index) * units;
    const uint64_t high = low + units;
    return (end < high ? end : high) - (begin > low ? begin : low);
  }
};

struct SamplingPoint {
  int x, y;
  int width, height;
};

template <bool Oriented>
__device__ SamplingPoint sample_point(int x, int y, int width, int height, TransformOrientation orientation) {
  SamplingPoint p{x, y, width, height};
  if constexpr (Oriented) {
    if (orientation.transpose)
      p = {y, x, height, width};
    if (orientation.reverse_x)
      p.x = p.width - 1 - p.x;
    if (orientation.reverse_y)
      p.y = p.height - 1 - p.y;
  }
  return p;
}

// The SDK changes precision by shifting RGB by two bits and carrying the
// low two alpha bits in either direction. Apply it after resampling. A
// blue-first ten-bit word also puts its first and third channels in each
// other's place on its way to eight-bit RGBA.
template <bool Repack>
__device__ uint32_t output_word(uint32_t word, bool ten_bit, bool blue_first) {
  if constexpr (!Repack)
    return word;
  if (ten_bit) {
    const uint32_t first = (word >> 2) & 0x000000ffu, third = (word >> 22) & 0x000000ffu;
    return (blue_first ? third | (first << 16) : first | (third << 16)) | ((word >> 4) & 0x0000ff00u) |
        ((word >> 6) & 0x03000000u);
  }
  return ((word & 0x000000ffu) << 2) | ((word & 0x0000ff00u) << 4) | ((word & 0x03ff0000u) << 6);
}

template <bool TenBit, bool Oriented, bool Repack>
__global__ void area(
    TransformImage source,
    TransformRect from,
    TransformImage target,
    TransformRect to,
    TransformOrientation orientation,
    bool blue_first) {
  const unsigned x = blockIdx.x * blockDim.x + threadIdx.x;
  const unsigned y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= to.width || y >= to.height)
    return;
  const auto p = sample_point<Oriented>(x, y, to.width, to.height, orientation);
  const Footprint horizontal(p.x, from.width, p.width);
  const Footprint vertical(p.y, from.height, p.height);
  const auto* base = static_cast<const unsigned char*>(source.data);
  uint64_t sums[4]{};
  constexpr unsigned bits = TenBit ? 10 : 8;
  constexpr unsigned mask = (1u << bits) - 1;
  for (unsigned sy = vertical.first; sy <= vertical.last; ++sy) {
    const auto* row = reinterpret_cast<const uint32_t*>(base + static_cast<size_t>(from.top + sy) * source.pitch);
    const uint64_t height = vertical.overlap(sy);
    for (unsigned sx = horizontal.first; sx <= horizontal.last; ++sx) {
      const auto weight = height * horizontal.overlap(sx);
      const uint32_t word = row[from.left + sx];
      for (unsigned c = 0; c < 4; ++c)
        sums[c] += ((word >> (bits * c)) & mask) * weight;
    }
  }
  // One output footprint has width from.width and height from.height in
  // these units. A valid packed surface fits the SDK's 32-bit dataSize.
  const uint64_t total = static_cast<uint64_t>(from.width) * from.height;
  uint32_t result = 0;
  for (unsigned c = 0; c < 4; ++c)
    result |= static_cast<uint32_t>((sums[c] + total / 2) / total) << (bits * c);
  auto* row = static_cast<unsigned char*>(target.data) + static_cast<size_t>(to.top + y) * target.pitch;
  reinterpret_cast<uint32_t*>(row)[to.left + x] = output_word<Repack>(result, TenBit, blue_first);
}

template <bool Lanczos>
__global__ void interpolate(
    TransformImage source,
    TransformRect from,
    TransformImage target,
    TransformRect to,
    TransformOrientation orientation,
    bool ten,
    bool change_depth,
    bool blue_first) {
  const unsigned x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= to.width || y >= to.height)
    return;
  const auto p = sample_point<true>(x, y, to.width, to.height, orientation);
  const auto* begin = static_cast<const unsigned char*>(source.data) + static_cast<size_t>(from.top) * source.pitch +
      static_cast<size_t>(from.left) * 4;
  const auto rgb =
      gpu::InterpolatePacked<Lanczos>(begin, source.pitch, from.width, from.height, p.x, p.y, p.width, p.height, ten);
  const auto word = store(Pixel{{rgb.x, rgb.y, rgb.z, rgb.w}}, ten);
  auto* row = static_cast<unsigned char*>(target.data) + static_cast<size_t>(to.top + y) * target.pitch;
  reinterpret_cast<uint32_t*>(row)[to.left + x] = change_depth ? output_word<true>(word, ten, blue_first) : word;
}

template <bool Oriented, bool Repack>
__global__ void resample(
    const unsigned char* source,
    uint32_t source_pitch,
    int from_left,
    int from_top,
    int from_width,
    int from_height,
    unsigned char* target,
    uint32_t target_pitch,
    int to_left,
    int to_top,
    int to_width,
    int to_height,
    bool bilinear,
    bool ten_bit,
    bool blue_first,
    TransformOrientation orientation) {
  const int x = blockIdx.x * blockDim.x + threadIdx.x;
  const int y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= to_width || y >= to_height)
    return;
  // Pixel centres: target (x + 0.5) maps to source (x + 0.5) * scale.
  const auto p = sample_point<Oriented>(x, y, to_width, to_height, orientation);
  const float sx = (p.x + 0.5f) * from_width / p.width - 0.5f;
  const float sy = (p.y + 0.5f) * from_height / p.height - 0.5f;
  Pixel result;
  if (bilinear) {
    const int x0 = static_cast<int>(floorf(sx));
    const int y0 = static_cast<int>(floorf(sy));
    const float fx = sx - x0;
    const float fy = sy - y0;
    for (int i = 0; i < 4; ++i)
      result.channel[i] = 0.f;
    for (int j = 0; j < 2; ++j)
      for (int i = 0; i < 2; ++i) {
        const int px = from_left + max(0, min(from_width - 1, x0 + i));
        const int py = from_top + max(0, min(from_height - 1, y0 + j));
        const Pixel sample = load(source, source_pitch, px, py, ten_bit);
        const float weight = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
        for (int c = 0; c < 4; ++c)
          result.channel[c] += sample.channel[c] * weight;
      }
  } else {
    const int px = from_left + max(0, min(from_width - 1, static_cast<int>(floorf(sx + 0.5f))));
    const int py = from_top + max(0, min(from_height - 1, static_cast<int>(floorf(sy + 0.5f))));
    result = load(source, source_pitch, px, py, ten_bit);
  }
  *reinterpret_cast<uint32_t*>(
      target + static_cast<size_t>(to_top + y) * target_pitch + static_cast<size_t>(to_left + x) * 4) =
      output_word<Repack>(store(result, ten_bit), ten_bit, blue_first);
}
template <bool Oriented, bool Repack>
cudaError_t launch(
    const TransformImage& source,
    const TransformRect& from,
    const TransformImage& target,
    const TransformRect& to,
    TransformFilter filter,
    TransformOrientation orientation,
    bool ten_bit,
    bool blue_first,
    cudaStream_t stream) {
  if (!source.data || !target.data || from.width == 0 || from.height == 0 || to.width == 0 || to.height == 0 ||
      from.left + from.width > source.width || from.top + from.height > source.height ||
      to.left + to.width > target.width || to.top + to.height > target.height)
    return cudaErrorInvalidValue;
  const dim3 block(16, 16);
  const dim3 grid((to.width + block.x - 1) / block.x, (to.height + block.y - 1) / block.y);
  // A launch reports through the thread's last error, which still holds
  // whatever failed before this call, an allocation for example. Clear it, or
  // that failure would be reported as this launch's.
  (void)cudaGetLastError();
  if (filter == TransformFilter::kCubic || filter == TransformFilter::kLanczos) {
    if (filter == TransformFilter::kCubic)
      interpolate<false><<<grid, block, 0, stream>>>(
          source, from, target, to, orientation, ten_bit, Repack, blue_first);
    else
      interpolate<true><<<grid, block, 0, stream>>>(source, from, target, to, orientation, ten_bit, Repack, blue_first);
    return cudaGetLastError();
  }
  if (filter == TransformFilter::kArea) {
    if (ten_bit)
      area<true, Oriented, Repack><<<grid, block, 0, stream>>>(source, from, target, to, orientation, blue_first);
    else
      area<false, Oriented, Repack><<<grid, block, 0, stream>>>(source, from, target, to, orientation, blue_first);
    return cudaGetLastError();
  }
  resample<Oriented, Repack><<<grid, block, 0, stream>>>(
      static_cast<const unsigned char*>(source.data),
      source.pitch,
      from.left,
      from.top,
      from.width,
      from.height,
      static_cast<unsigned char*>(target.data),
      target.pitch,
      to.left,
      to.top,
      to.width,
      to.height,
      filter == TransformFilter::kBilinear,
      ten_bit,
      blue_first,
      orientation);
  return cudaGetLastError();
}
} // namespace

cudaError_t ResamplePacked4(
    const TransformImage& source,
    const TransformRect& from,
    const TransformImage& target,
    const TransformRect& to,
    TransformFilter filter,
    TransformOrientation orientation,
    bool ten_bit,
    bool output_ten_bit,
    bool blue_first,
    cudaStream_t stream) {
  // Only a ten-bit source on its way to eight bits changes its channels' places.
  if (blue_first && (!ten_bit || output_ten_bit))
    return cudaErrorInvalidValue;
  // The usual no-flip kernel has no orientation tests in its pixel loop.
  if (orientation.transpose || orientation.reverse_x || orientation.reverse_y) {
    if (ten_bit != output_ten_bit)
      return launch<true, true>(source, from, target, to, filter, orientation, ten_bit, blue_first, stream);
    return launch<true, false>(source, from, target, to, filter, orientation, ten_bit, false, stream);
  }
  if (ten_bit != output_ten_bit)
    return launch<false, true>(source, from, target, to, filter, orientation, ten_bit, blue_first, stream);
  return launch<false, false>(source, from, target, to, filter, orientation, ten_bit, false, stream);
}

} // namespace hm::dsbase
