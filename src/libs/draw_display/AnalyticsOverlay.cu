#include "hstream/src/libs/draw_display/AnalyticsOverlayInternal.h"

#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::draw_display::analytics::detail {
namespace {
__device__ float Clamp(float x) {
  return fminf(1.0F, fmaxf(0.0F, x));
}
__device__ bool InsideEdge(float ax, float ay, float bx, float by, float x, float y) {
  const float edge = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
  return edge > 0 || (edge == 0 && (by < ay || (by == ay && bx > ax)));
}
__device__ float Coverage(const Command& c, float x, float y, const uint8_t* atlas) {
  if (c.kind == Kind::kTriangle)
    return InsideEdge(c.x0, c.y0, c.x1, c.y1, x, y) && InsideEdge(c.x1, c.y1, c.x2, c.y2, x, y) &&
        InsideEdge(c.x2, c.y2, c.x0, c.y0, x, y);
  if (c.kind == Kind::kLine) {
    const float dx = c.x1 - c.x0, dy = c.y1 - c.y0;
    const float length2 = dx * dx + dy * dy;
    const float u = length2 > 0 ? Clamp(((x - c.x0) * dx + (y - c.y0) * dy) / length2) : 0;
    const float px = x - c.x0 - u * dx, py = y - c.y0 - u * dy;
    return Clamp(c.radius + 0.5F - sqrtf(px * px + py * py));
  }
  if (c.kind == Kind::kDisc) {
    const float dx = x - c.x0, dy = y - c.y0;
    return Clamp(c.radius + 0.5F - sqrtf(dx * dx + dy * dy));
  }
  if (x < c.x0 || x >= c.x1 || y < c.y0 || y >= c.y1)
    return 0;
  if (c.kind == Kind::kRectangle)
    return x < c.x0 + c.radius || x >= c.x1 - c.radius || y < c.y0 + c.radius || y >= c.y1 - c.radius;
  if (c.kind == Kind::kFill)
    return 1;
  if (!atlas)
    return 0;
  // Bilinear atlas sampling confined to this glyph's cell, never a neighbor.
  const float u = (x - c.x0) * kGlyphWidth / (c.x1 - c.x0) - 0.5F;
  const float v = (y - c.y0) * kGlyphHeight / (c.y1 - c.y0) - 0.5F;
  const int ix = static_cast<int>(floorf(u)), iy = static_cast<int>(floorf(v));
  const float fx = u - ix, fy = v - iy;
  const int ox = (c.glyph % kAtlasColumns) * kGlyphWidth, oy = (c.glyph / kAtlasColumns) * kGlyphHeight;
  float coverage = 0;
  for (int j = 0; j < 2; ++j)
    for (int i = 0; i < 2; ++i) {
      const int sx = ix + i, sy = iy + j;
      if (sx >= 0 && sx < kGlyphWidth && sy >= 0 && sy < kGlyphHeight)
        coverage += atlas[(oy + sy) * kAtlasWidth + ox + sx] * (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
    }
  return coverage / 255.0F;
}

__device__ float4 SampleSprite(const Command& c, float x, float y, const uint8_t* sprites) {
  if (!sprites || x < c.x0 || x >= c.x1 || y < c.y0 || y >= c.y1)
    return make_float4(0, 0, 0, 0);
  const int width = static_cast<int>(c.x2), height = static_cast<int>(c.y2);
  const float u = (x - c.x0) * width / (c.x1 - c.x0) - 0.5F;
  const float v = (y - c.y0) * height / (c.y1 - c.y0) - 0.5F;
  const int ix = static_cast<int>(floorf(u)), iy = static_cast<int>(floorf(v));
  const float fx = u - ix, fy = v - iy;
  float4 value = make_float4(0, 0, 0, 0);
  for (int j = 0; j < 2; ++j) {
    for (int i = 0; i < 2; ++i) {
      const int sx = ix + i, sy = iy + j;
      if (sx < 0 || sx >= width || sy < 0 || sy >= height)
        continue;
      const auto* pixel = sprites + c.reserved + (sy * width + sx) * 4;
      const float alpha = pixel[3] / 255.0F;
      const float weight = alpha * (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
      value.x += pixel[0] / 255.0F * weight;
      value.y += pixel[1] / 255.0F * weight;
      value.z += pixel[2] / 255.0F * weight;
      value.w += weight;
    }
  }
  if (value.w > 0) {
    value.x /= value.w;
    value.y /= value.w;
    value.z /= value.w;
  }
  return value;
}

template <bool Packed>
__device__ float4 Read(const uint32_t pixel) {
  if constexpr (Packed)
    return make_float4(
        (pixel & 1023U) / 1023.0F,
        ((pixel >> 10) & 1023U) / 1023.0F,
        ((pixel >> 20) & 1023U) / 1023.0F,
        (pixel >> 30) / 3.0F);
  return make_float4(
      (pixel & 255U) / 255.0F, ((pixel >> 8) & 255U) / 255.0F, ((pixel >> 16) & 255U) / 255.0F, (pixel >> 24) / 255.0F);
}
__device__ uint32_t Quantize(float value, unsigned maximum) {
  return static_cast<uint32_t>(floorf(Clamp(value) * maximum + 0.5F));
}
template <bool Packed>
__device__ uint32_t Write(float4 value) {
  if constexpr (Packed)
    return Quantize(value.x, 1023) | (Quantize(value.y, 1023) << 10) | (Quantize(value.z, 1023) << 20) |
        (Quantize(value.w, 3) << 30);
  return Quantize(value.x, 255) | (Quantize(value.y, 255) << 8) | (Quantize(value.z, 255) << 16) |
      (Quantize(value.w, 255) << 24);
}
template <bool Packed>
__global__ void Draw(
    ImageView image,
    const Command* commands,
    const Tile* tiles,
    const uint32_t* references,
    const uint8_t* atlas,
    const uint8_t* sprites,
    float units_x,
    float units_y) {
  const Tile tile = tiles[blockIdx.x];
  const uint32_t x = tile.x * kTileSize + threadIdx.x;
  const uint32_t y = tile.y * kTileSize + threadIdx.y;
  if (x >= image.width || y >= image.height)
    return;
  auto* pixel = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(image.data) + y * image.pitch) + x;
  bool touched = false;
  float4 value{};
  for (uint32_t i = 0; i < tile.reference_count; ++i) {
    const Command c = commands[references[tile.first_reference + i]];
    const float4 ink = c.kind == Kind::kImage
        ? SampleSprite(c, (x + 0.5F) * units_x, (y + 0.5F) * units_y, sprites)
        : make_float4(c.color.red, c.color.green, c.color.blue, c.color.alpha);
    const float alpha = c.kind == Kind::kImage
        ? ink.w
        : c.color.alpha * Coverage(c, (x + 0.5F) * units_x, (y + 0.5F) * units_y, atlas);
    if (!(alpha > 0))
      continue;
    if (!touched) {
      value = Read<Packed>(*pixel);
      touched = true;
    }
    // Straight-alpha source-over. Opaque video remains opaque; packed 2-bit
    // alpha is decoded/encoded independently of all three 10-bit channels.
    const float old_alpha = value.w * (1 - alpha);
    const float next_alpha = alpha + old_alpha;
    value.x = (ink.x * alpha + value.x * old_alpha) / next_alpha;
    value.y = (ink.y * alpha + value.y * old_alpha) / next_alpha;
    value.z = (ink.z * alpha + value.z * old_alpha) / next_alpha;
    value.w = next_alpha;
  }
  if (touched)
    *pixel = Write<Packed>(value);
}

// Encoder outputs use 4:2:0 chroma. One thread owns a 2x2 luma group and its
// chroma sample, avoiding concurrent UV writes at glyph edges. Only active
// watermark tiles launch; there is no full-frame pass or readback.
template <bool TenBit, bool Nv12 = false>
__global__ void Draw420(
    ImageView image,
    const Command* commands,
    const Tile* tiles,
    const uint32_t* references,
    const uint8_t* atlas,
    const uint8_t* sprites,
    float units_x,
    float units_y) {
  const Tile tile = tiles[blockIdx.x];
  const uint32_t x = tile.x * kTileSize + threadIdx.x * 2;
  const uint32_t y = tile.y * kTileSize + threadIdx.y * 2;
  if (x + 1 >= image.width || y + 1 >= image.height)
    return;
  const float code_scale = TenBit ? 4.0F : 1.0F;
  const auto color = image.explicit_yuv_encoding
      ? image.yuv_encoding
      : gpu::YuvEncoding{0.2126F, 0.0722F, 16 * code_scale, 219 * code_scale, 128 * code_scale, 224 * code_scale};
  const float storage_scale = TenBit ? 64.0F : 1.0F;
  float luma[4];
  for (int j = 0; j < 2; ++j) {
    auto* row = static_cast<uint8_t*>(image.data) + (y + j) * image.pitch;
    for (int i = 0; i < 2; ++i) {
      if constexpr (TenBit)
        luma[j * 2 + i] = reinterpret_cast<uint16_t*>(row)[x + i] / storage_scale;
      else
        luma[j * 2 + i] = row[x + i];
    }
  }
  float u, v;
  if constexpr (TenBit) {
    const auto* uv =
        reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch) + x;
    u = uv[0] / storage_scale;
    v = uv[1] / storage_scale;
  } else if constexpr (Nv12) {
    const auto* uv = static_cast<const uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch + x;
    u = uv[0];
    v = uv[1];
  } else {
    u = (static_cast<const uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch)[x / 2];
    v = (static_cast<const uint8_t*>(image.chroma_v) + (y / 2) * image.chroma_v_pitch)[x / 2];
  }
  bool touched = false;
  for (uint32_t reference = 0; reference < tile.reference_count; ++reference) {
    const Command c = commands[references[tile.first_reference + reference]];
    const float red = c.color.red, green = c.color.green, blue = c.color.blue;
    const float y_linear = color.kr * red + (1 - color.kr - color.kb) * green + color.kb * blue;
    const float target_y = color.y_offset + color.y_range * y_linear;
    float target_u = color.uv_offset + color.uv_range * (blue - y_linear) / (2 * (1 - color.kb));
    float target_v = color.uv_offset + color.uv_range * (red - y_linear) / (2 * (1 - color.kr));
    float alpha_sum = 0.0F, weighted_u = 0.0F, weighted_v = 0.0F;
    if (c.kind == Kind::kImage) {
      for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
          const float4 ink = SampleSprite(c, (x + i + 0.5F) * units_x, (y + j + 0.5F) * units_y, sprites);
          const float ink_y = color.kr * ink.x + (1 - color.kr - color.kb) * ink.y + color.kb * ink.z;
          const float ink_u = color.uv_offset + color.uv_range * (ink.z - ink_y) / (2 * (1 - color.kb));
          const float ink_v = color.uv_offset + color.uv_range * (ink.x - ink_y) / (2 * (1 - color.kr));
          luma[j * 2 + i] = luma[j * 2 + i] * (1.0F - ink.w) + (color.y_offset + color.y_range * ink_y) * ink.w;
          weighted_u += ink_u * ink.w;
          weighted_v += ink_v * ink.w;
          alpha_sum += ink.w;
        }
    } else {
      for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
          const float alpha = c.color.alpha * Coverage(c, (x + i + 0.5F) * units_x, (y + j + 0.5F) * units_y, atlas);
          luma[j * 2 + i] = luma[j * 2 + i] * (1.0F - alpha) + target_y * alpha;
          alpha_sum += alpha;
        }
    }
    if (alpha_sum > 0.0F) {
      if (c.kind == Kind::kImage) {
        target_u = weighted_u / alpha_sum;
        target_v = weighted_v / alpha_sum;
      }
      const float chroma_alpha = alpha_sum * 0.25F;
      u = u * (1.0F - chroma_alpha) + target_u * chroma_alpha;
      v = v * (1.0F - chroma_alpha) + target_v * chroma_alpha;
      touched = true;
    }
  }
  if (!touched)
    return;
  for (int j = 0; j < 2; ++j) {
    auto* row = static_cast<uint8_t*>(image.data) + (y + j) * image.pitch;
    for (int i = 0; i < 2; ++i) {
      if constexpr (TenBit)
        reinterpret_cast<uint16_t*>(row)[x + i] =
            static_cast<uint16_t>(fminf(1023.0F, fmaxf(0.0F, floorf(luma[j * 2 + i] + 0.5F)))) << 6;
      else
        row[x + i] = static_cast<uint8_t>(fminf(255.0F, fmaxf(0.0F, floorf(luma[j * 2 + i] + 0.5F))));
    }
  }
  if constexpr (TenBit) {
    auto* uv = reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch) + x;
    uv[0] = static_cast<uint16_t>(fminf(1023.0F, fmaxf(0.0F, floorf(u + 0.5F)))) << 6;
    uv[1] = static_cast<uint16_t>(fminf(1023.0F, fmaxf(0.0F, floorf(v + 0.5F)))) << 6;
  } else if constexpr (Nv12) {
    auto* uv = static_cast<uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch + x;
    uv[0] = static_cast<uint8_t>(fminf(255.0F, fmaxf(0.0F, floorf(u + 0.5F))));
    uv[1] = static_cast<uint8_t>(fminf(255.0F, fmaxf(0.0F, floorf(v + 0.5F))));
  } else {
    (static_cast<uint8_t*>(image.chroma) + (y / 2) * image.chroma_pitch)[x / 2] =
        static_cast<uint8_t>(fminf(255.0F, fmaxf(0.0F, floorf(u + 0.5F))));
    (static_cast<uint8_t*>(image.chroma_v) + (y / 2) * image.chroma_v_pitch)[x / 2] =
        static_cast<uint8_t>(fminf(255.0F, fmaxf(0.0F, floorf(v + 0.5F))));
  }
}
} // namespace

cudaError_t Raster(
    const ImageView& image,
    const Command* commands,
    const Tile* tiles,
    const uint32_t* references,
    uint32_t tile_count,
    const uint8_t* atlas,
    const uint8_t* sprites,
    float units_x,
    float units_y,
    cudaStream_t stream) {
  const dim3 threads(kTileSize, kTileSize);
  if (image.format == PixelFormat::kP010)
    Draw420<true><<<tile_count, dim3(kTileSize / 2, kTileSize / 2), 0, stream>>>(
        image, commands, tiles, references, atlas, sprites, units_x, units_y);
  else if (image.format == PixelFormat::kI420)
    Draw420<false><<<tile_count, dim3(kTileSize / 2, kTileSize / 2), 0, stream>>>(
        image, commands, tiles, references, atlas, sprites, units_x, units_y);
  else if (image.format == PixelFormat::kNv12)
    Draw420<false, true><<<tile_count, dim3(kTileSize / 2, kTileSize / 2), 0, stream>>>(
        image, commands, tiles, references, atlas, sprites, units_x, units_y);
  else if (image.format == PixelFormat::kRgb10A2)
    Draw<true><<<tile_count, threads, 0, stream>>>(image, commands, tiles, references, atlas, sprites, units_x, units_y);
  else
    Draw<false><<<tile_count, threads, 0, stream>>>(image, commands, tiles, references, atlas, sprites, units_x, units_y);
  return cudaGetLastError();
}
} // namespace hm::draw_display::analytics::detail
