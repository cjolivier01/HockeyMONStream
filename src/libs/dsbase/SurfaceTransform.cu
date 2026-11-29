#include "hstream/src/libs/dsbase/SurfaceTransform.h"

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
    bool ten_bit) {
  const int x = blockIdx.x * blockDim.x + threadIdx.x;
  const int y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= to_width || y >= to_height)
    return;
  // Pixel centres: target (x + 0.5) maps to source (x + 0.5) * scale.
  const float sx = (x + 0.5f) * from_width / to_width - 0.5f;
  const float sy = (y + 0.5f) * from_height / to_height - 0.5f;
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
      store(result, ten_bit);
}
} // namespace

cudaError_t ResamplePacked4(
    const TransformImage& source,
    const TransformRect& from,
    const TransformImage& target,
    const TransformRect& to,
    TransformFilter filter,
    bool ten_bit,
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
  resample<<<grid, block, 0, stream>>>(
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
      ten_bit);
  return cudaGetLastError();
}

} // namespace hm::dsbase
