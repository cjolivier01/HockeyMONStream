#include "hstream/src/libs/program/MaskTint.h"

#include <cmath>

namespace hm::program {
namespace {
// The colour as the picture's planes hold it, in their native code units.
struct Codes {
  float y, u, v;
};

// The mask at a place given in mask pixels, 0 to 1. A mask pixel's value
// stands at its centre, and there is nothing beyond the mask's edge.
__device__ float Coverage(const MaskImage& mask, float x, float y) {
  const float u = x - .5f, v = y - .5f;
  const int x0 = static_cast<int>(floorf(u)), y0 = static_cast<int>(floorf(v));
  const float fx = u - x0, fy = v - y0;
  float sum = 0;
  for (int j = 0; j < 2; ++j)
    for (int i = 0; i < 2; ++i) {
      const int column = x0 + i, row = y0 + j;
      if (column < 0 || row < 0 || column >= mask.width || row >= mask.height)
        continue;
      sum += (i ? fx : 1 - fx) * (j ? fy : 1 - fy) * mask.data[static_cast<size_t>(row) * mask.pitch + column];
    }
  return sum * (1.f / 255);
}

// Moves one stored sample `share` of the way to a code.
__device__ void Blend(void* plane, size_t pitch, int x, int y, float code, float share, bool ten_bit) {
  auto* row = static_cast<uint8_t*>(plane) + static_cast<size_t>(y) * pitch;
  const float limit = ten_bit ? 1023 : 255;
  const float was = ten_bit ? reinterpret_cast<const uint16_t*>(row)[x] >> 6 : row[x];
  const auto now = static_cast<unsigned>(fminf(fmaxf(was + share * (code - was) + .5f, 0), limit));
  if (ten_bit)
    reinterpret_cast<uint16_t*>(row)[x] = now << 6;
  else
    row[x] = now;
}

// One chroma sample and the four luma samples it belongs to.
__global__ void Tint(gpu::Yuv420 picture, MaskImage mask, MaskPlacement at, Codes colour, float opacity) {
  const int across = blockIdx.x * blockDim.x + threadIdx.x;
  if (across >= picture.width / 2)
    return;
  const bool ten_bit = picture.format == gpu::PixelFormat::kP010;
  for (int down = blockIdx.y * blockDim.y + threadIdx.y; down < picture.height / 2; down += gridDim.y * blockDim.y) {
    float covered = 0;
    for (int j = 0; j < 2; ++j)
      for (int i = 0; i < 2; ++i) {
        const int x = across * 2 + i, y = down * 2 + j;
        const float px = x + .5f, py = y + .5f;
        const float share =
            opacity *
            Coverage(
                mask, at.origin_x + px * at.across_x + py * at.down_x, at.origin_y + px * at.across_y + py * at.down_y);
        if (share > 0)
          Blend(picture.y, picture.y_pitch, x, y, colour.y, share, ten_bit);
        covered += share;
      }
    covered *= .25f;
    if (covered > 0) {
      Blend(picture.uv, picture.uv_pitch, across * 2, down, colour.u, covered, ten_bit);
      Blend(picture.uv, picture.uv_pitch, across * 2 + 1, down, colour.v, covered, ten_bit);
    }
  }
}
} // namespace

cudaError_t TintYuv420ByMask(
    const gpu::Yuv420& picture,
    const MaskImage& mask,
    const MaskPlacement& placement,
    float red,
    float green,
    float blue,
    float opacity,
    cudaStream_t stream) {
  const auto unit = [](float value) { return std::isfinite(value) && value >= 0 && value <= 1; };
  const auto& color = picture.color;
  const bool encoded = std::isfinite(color.kr) && std::isfinite(color.kb) && color.kr > 0 && color.kb > 0 &&
      color.kr + color.kb < 1 && std::isfinite(color.y_offset) && std::isfinite(color.uv_offset) &&
      std::isfinite(color.y_range) && std::isfinite(color.uv_range) && color.y_range > 0 && color.uv_range > 0;
  const bool placed = std::isfinite(placement.origin_x) && std::isfinite(placement.origin_y) &&
      std::isfinite(placement.across_x) && std::isfinite(placement.across_y) && std::isfinite(placement.down_x) &&
      std::isfinite(placement.down_y);
  if ((picture.format != gpu::PixelFormat::kNv12 && picture.format != gpu::PixelFormat::kP010) || !picture.y ||
      !picture.uv || picture.width < 2 || picture.height < 2 || picture.width % 2 || picture.height % 2 || !mask.data ||
      mask.width < 1 || mask.height < 1 || mask.pitch < static_cast<size_t>(mask.width) || !encoded || !placed ||
      !unit(red) || !unit(green) || !unit(blue) || !unit(opacity))
    return cudaErrorInvalidValue;
  const float luma = color.kr * red + (1 - color.kr - color.kb) * green + color.kb * blue;
  const Codes colour{
      color.y_offset + color.y_range * luma,
      color.uv_offset + color.uv_range * (blue - luma) / (2 * (1 - color.kb)),
      color.uv_offset + color.uv_range * (red - luma) / (2 * (1 - color.kr))};
  const dim3 block(16, 16), grid((picture.width / 2 + 15) / 16, (picture.height / 2 + 15) / 16);
  Tint<<<grid, block, 0, stream>>>(picture, mask, placement, colour, opacity);
  return cudaGetLastError();
}
} // namespace hm::program
