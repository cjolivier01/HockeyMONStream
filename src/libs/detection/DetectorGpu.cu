#include "hstream/src/libs/detection/DetectorGpu.h"
#include "hstream/src/libs/gpu/ImageSampling.cuh"

#include <cmath>
#include <limits>

namespace hm::detection {
namespace {
using gpu::Clamp;
using gpu::Mix;
using gpu::Pixel;
template <bool NativeNearest>
__global__ void Preprocess(Image image, DetectionTile tile, Letterbox box, float* output) {
  const unsigned x = blockIdx.x * blockDim.x + threadIdx.x;
  const unsigned y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= static_cast<unsigned>(box.width) || y >= static_cast<unsigned>(box.height))
    return;
  float3 rgb = make_float3(0, 0, 0);
  // The native RGB conversion leaves an incomplete trailing pair unwritten.
  // Fill that edge with the same black as the padding. Sampling and box
  // projection still use the nominal resize dimensions.
  const int sampled_width = NativeNearest ? (box.resized_width & ~1) : box.resized_width;
  const int sampled_height = NativeNearest ? (box.resized_height & ~1) : box.resized_height;
  if (x >= box.left && y >= box.top && x < box.left + sampled_width && y < box.top + sampled_height) {
    if constexpr (NativeNearest) {
      // nvinfer's GPU RGB preprocessing samples from the origin of the
      // resized region. Its coordinate step is rounded to float first.
      const float step_x = float(tile.width) / box.resized_width;
      const float step_y = float(tile.height) / box.resized_height;
      const int px = tile.left + min(int((x - box.left) * step_x), tile.width - 1);
      const int py = tile.top + min(int((y - box.top) * step_y), tile.height - 1);
      if (image.format != PixelFormat::kRgba8) {
        const auto* row = static_cast<const uint8_t*>(image.plane0) + size_t(py) * image.pitch0;
        const uint32_t pixel = reinterpret_cast<const uint32_t*>(row)[px];
        const auto low = (pixel >> 2) & 255u, green = (pixel >> 12) & 255u, high = (pixel >> 22) & 255u;
        rgb = image.format == PixelFormat::kBgr10A2 ? make_float3(high, green, low) : make_float3(low, green, high);
      } else {
        const auto pixel = Pixel(image, px, py);
        rgb = make_float3(pixel.x, pixel.y, pixel.z);
      }
    } else {
      const float sx =
          tile.left + Clamp((x - box.left + .5f) * tile.width / box.resized_width - .5f, 0, tile.width - 1);
      const float sy =
          tile.top + Clamp((y - box.top + .5f) * tile.height / box.resized_height - .5f, 0, tile.height - 1);
      const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
      const int x1 = min(x0 + 1, tile.left + tile.width - 1), y1 = min(y0 + 1, tile.top + tile.height - 1);
      const auto a = Pixel(image, x0, y0), b = Pixel(image, x1, y0), c = Pixel(image, x0, y1), d = Pixel(image, x1, y1);
      const float dx = sx - x0, dy = sy - y0;
      rgb = make_float3(
          Mix(a.x, b.x, c.x, d.x, dx, dy), Mix(a.y, b.y, c.y, d.y, dx, dy), Mix(a.z, b.z, c.z, d.z, dx, dy));
    }
  }
  const size_t size = static_cast<size_t>(box.width) * box.height;
  const size_t index = static_cast<size_t>(y) * box.width + x;
  output[index] = rgb.x * box.scale;
  output[index + size] = rgb.y * box.scale;
  output[index + 2 * size] = rgb.z * box.scale;
}
__global__ void Filter(
    const float* predictions,
    uint32_t rows,
    int classes,
    float threshold,
    int width,
    int height,
    Proposal* proposals,
    uint32_t* count) {
  const uint32_t i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= rows)
    return;
  const float* p = predictions + static_cast<size_t>(i) * 6;
  for (int j = 0; j < 6; ++j)
    if (!isfinite(p[j]))
      return;
  if (p[4] < threshold || p[4] > 1 || p[5] < 0 || p[5] >= classes || floorf(p[5]) != p[5])
    return;
  Proposal box{
      Clamp(p[0], 0, width),
      Clamp(p[1], 0, height),
      Clamp(p[2], 0, width),
      Clamp(p[3], 0, height),
      p[4],
      static_cast<int>(p[5]),
      i};
  if (box.right - box.left < 1 || box.bottom - box.top < 1)
    return;
  proposals[atomicAdd(count, 1u)] = box;
}
} // namespace

cudaError_t PreprocessDetector(const Image& image, const Letterbox& box, float* tensor, cudaStream_t stream) {
  return PreprocessDetectorTile(image, {0, 0, image.width, image.height}, box, tensor, stream);
}

template <bool NativeNearest>
static cudaError_t SubmitTile(
    const Image& image,
    const DetectionTile& tile,
    const Letterbox& box,
    float* tensor,
    cudaStream_t stream) {
  if (!gpu::ValidateImage(image) || !tensor || box.width <= 0 || box.height <= 0 || box.resized_width <= 0 ||
      box.resized_height <= 0 || box.left < 0 || box.top < 0 || box.left > box.width - box.resized_width ||
      box.top > box.height - box.resized_height || !std::isfinite(box.scale) || box.scale <= 0 ||
      (image.format != PixelFormat::kRgba8 && image.format != PixelFormat::kRgb10A2 &&
       image.format != PixelFormat::kBgr10A2 && image.format != PixelFormat::kNv12 &&
       image.format != PixelFormat::kP010 && image.format != PixelFormat::kRgba16Float) ||
      static_cast<size_t>(box.width) > std::numeric_limits<size_t>::max() / box.height / (3 * sizeof(float)))
    return cudaErrorInvalidValue;
  if (tile.left < 0 || tile.top < 0 || tile.width <= 0 || tile.height <= 0 || tile.left > image.width - tile.width ||
      tile.top > image.height - tile.height)
    return cudaErrorInvalidValue;
  const dim3 block(16, 16),
      grid((static_cast<unsigned>(box.width) + 15) / 16, (static_cast<unsigned>(box.height) + 15) / 16);
  if constexpr (NativeNearest) {
    if (image.format != PixelFormat::kRgba8 && image.format != PixelFormat::kRgb10A2 &&
        image.format != PixelFormat::kBgr10A2)
      return cudaErrorInvalidValue;
  }
  Preprocess<NativeNearest><<<grid, block, 0, stream>>>(image, tile, box, tensor);
  return cudaGetLastError();
}

cudaError_t PreprocessDetectorTile(
    const Image& image,
    const DetectionTile& tile,
    const Letterbox& box,
    float* tensor,
    cudaStream_t stream) {
  return SubmitTile<false>(image, tile, box, tensor, stream);
}

cudaError_t PreprocessPrimaryDetectorTile(
    const Image& image,
    const DetectionTile& tile,
    const Letterbox& box,
    float* tensor,
    cudaStream_t stream) {
  return SubmitTile<true>(image, tile, box, tensor, stream);
}

cudaError_t FilterDetectorProposals(
    const float* predictions,
    uint32_t rows,
    int classes,
    float threshold,
    int network_width,
    int network_height,
    Proposal* proposals,
    uint32_t* count,
    cudaStream_t stream) {
  if (!predictions || !rows || rows > std::numeric_limits<uint32_t>::max() - 255 || classes <= 0 ||
      !std::isfinite(threshold) || threshold < 0 || threshold > 1 || network_width <= 0 || network_height <= 0 ||
      !proposals || !count)
    return cudaErrorInvalidValue;
  auto status = cudaMemsetAsync(count, 0, sizeof(*count), stream);
  if (status != cudaSuccess)
    return status;
  Filter<<<(rows + 255) / 256, 256, 0, stream>>>(
      predictions, rows, classes, threshold, network_width, network_height, proposals, count);
  return cudaGetLastError();
}
} // namespace hm::detection
