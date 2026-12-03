#include "hstream/src/libs/gpu/ColorConvert.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "hstream/src/libs/gpu/ImageSampling.cuh"
#include "hstream/src/libs/gpu/PackedInterpolation.cuh"

namespace hm::gpu {
namespace {

// A code of a 4:2:0 plane in 8-bit video units, which is what an Image's
// coefficients are in.
__device__ float Code(const void* plane, size_t pitch, int x, int y, bool ten_bit) {
  const auto* row = static_cast<const uint8_t*>(plane) + static_cast<size_t>(y) * pitch;
  return ten_bit ? (reinterpret_cast<const uint16_t*>(row)[x] >> 6) * (255.f / 1023) : row[x];
}

// One direction of the chroma that belongs to luma sample `at`: the two
// chroma samples around its place, and how far it is from the first of them
// in chroma samples. A co-sited chroma sample i sits on luma sample 2i, a
// centred one half a sample after it. So the first luma sample of pair i is
// on chroma sample i where chroma is co-sited and a quarter before it where
// it is centred, and the second is half-way to the next or a quarter after.
// The place is kept in whole numbers: as a float it would lose its quarters
// in an image wider than a float has digits for.
struct Taps {
  int first, second;
  float weight;
};
__device__ Taps ChromaTaps(int at, int count, bool cosited) {
  const int pair = at / 2;
  const bool second = at % 2;
  const int first = cosited || second ? pair : pair - 1;
  const float weight = cosited ? (second ? .5f : 0.f) : (second ? .25f : .75f);
  return {max(first, 0), min(first + 1, count - 1), weight};
}

// The most blocks a grid may have down. A taller image is covered by each
// thread taking the rows that are a whole grid apart.
constexpr int kMostBlocksDown = 65535;

// Filtering is channel-independent. Keep samples in storage order until
// applying the RGB matrix, including after the multi-tap resize.
__device__ float3 RgbOrder(float3 channels, PixelFormat format) {
  return format == PixelFormat::kBgr10A2 ? make_float3(channels.z, channels.y, channels.x) : channels;
}

// One pixel of the output.
__device__ void RgbPixel(
    const Image& input,
    ChromaSiting siting,
    const PackedRgb& output,
    int x,
    int y,
    int dx,
    int dy) {
  const bool ten_bit = input.format == PixelFormat::kP010;
  const Taps across = ChromaTaps(x, input.width / 2, siting.horizontal_cosited);
  const Taps down = ChromaTaps(y, input.height / 2, siting.vertical_cosited);
  float chroma[2];
  for (int component = 0; component < 2; ++component)
    chroma[component] = Mix(Code(input.plane1, input.pitch1, across.first * 2 + component, down.first, ten_bit),
                            Code(input.plane1, input.pitch1, across.second * 2 + component, down.first, ten_bit),
                            Code(input.plane1, input.pitch1, across.first * 2 + component, down.second, ten_bit),
                            Code(input.plane1, input.pitch1, across.second * 2 + component, down.second, ten_bit),
                            across.weight,
                            down.weight) -
        input.uv_offset;
  const float luma = (Code(input.plane0, input.pitch0, x, y, ten_bit) - input.y_offset) * input.y_scale;
  const float rgb[3] = {
      luma + input.r_v * chroma[1],
      luma + input.g_u * chroma[0] + input.g_v * chroma[1],
      luma + input.b_u * chroma[0],
  };
  auto* row = static_cast<uint8_t*>(output.data) + static_cast<size_t>(dy) * output.pitch;
  if (output.format == PixelFormat::kRgba8) {
    auto* pixel = row + static_cast<size_t>(dx) * 4;
    for (int component = 0; component < 3; ++component)
      pixel[component] = static_cast<uint8_t>(Clamp(rgb[component] + .5f, 0, 255));
    pixel[3] = 255;
  } else {
    uint32_t packed = 3u << 30;
    for (int component = 0; component < 3; ++component) {
      const int shift = 10 * (output.format == PixelFormat::kBgr10A2 ? 2 - component : component);
      packed |= static_cast<uint32_t>(Clamp(rgb[component] * (1023.f / 255) + .5f, 0, 1023)) << shift;
    }
    reinterpret_cast<uint32_t*>(row)[dx] = packed;
  }
}

__global__ void ToRgb(Image input, ChromaSiting siting, PackedRgb output) {
  const int x = blockIdx.x * blockDim.x + threadIdx.x;
  if (x >= input.width)
    return;
  for (int y = blockIdx.y * blockDim.y + threadIdx.y; y < input.height; y += gridDim.y * blockDim.y)
    RgbPixel(input, siting, output, x, y, x, y);
}

#ifdef HSTREAM_USE_HIP
__global__ void ToOrientedRgb(Image input, ChromaSiting siting, PackedRgb output, media::DisplayTransform display) {
  const int dx = blockIdx.x * blockDim.x + threadIdx.x;
  if (dx >= output.width)
    return;
  const int u = display.flip.horizontal ? output.width - 1 - dx : dx;
  for (int dy = blockIdx.y * blockDim.y + threadIdx.y; dy < output.height; dy += gridDim.y * blockDim.y) {
    const int v = display.flip.vertical ? output.height - 1 - dy : dy;
    RgbPixel(input, siting, output, display.transpose ? v : u, display.transpose ? u : v, dx, dy);
  }
}
#endif

// The colour of an input pixel, each component from 0 to 1.
__device__ float3 PackedChannels(const Image& input, int x, int y) {
  const auto* row = static_cast<const uint8_t*>(input.plane0) + static_cast<size_t>(y) * input.pitch0;
  if (input.format == PixelFormat::kRgba8) {
    const auto* pixel = row + static_cast<size_t>(x) * 4;
    return make_float3(pixel[0] / 255.f, pixel[1] / 255.f, pixel[2] / 255.f);
  }
  const uint32_t packed = reinterpret_cast<const uint32_t*>(row)[x];
  return make_float3((packed & 1023) / 1023.f, ((packed >> 10) & 1023) / 1023.f, ((packed >> 20) & 1023) / 1023.f);
}

__device__ float Luma(const YuvEncoding& color, float3 rgb) {
  return color.kr * rgb.x + (1 - color.kr - color.kb) * rgb.y + color.kb * rgb.z;
}

__device__ void Store(void* plane, size_t pitch, int x, int y, float value, bool ten_bit) {
  auto* row = static_cast<uint8_t*>(plane) + static_cast<size_t>(y) * pitch;
  const auto code = static_cast<unsigned>(Clamp(value + .5f, 0, ten_bit ? 1023 : 255));
  if (ten_bit)
    reinterpret_cast<uint16_t*>(row)[x] = code << 6;
  else
    row[x] = code;
}

// One chroma sample and the four luma samples it belongs to.
__device__ void YuvBlock(const Image& input, const Yuv420& output, ChromaSiting siting, int across, int down) {
  const bool ten_bit = output.format == PixelFormat::kP010;
  const YuvEncoding color = output.color;
  for (int j = 0; j < 2; ++j)
    for (int i = 0; i < 2; ++i)
      Store(
          output.y,
          output.y_pitch,
          across * 2 + i,
          down * 2 + j,
          color.y_offset +
              color.y_range * Luma(color, RgbOrder(PackedChannels(input, across * 2 + i, down * 2 + j), input.format)),
          ten_bit);
  // The pixels around the chroma sample's place. Where it sits on a pixel
  // those are that pixel and its two neighbours, weighted 1, 2, 1; where it
  // sits half-way between two, those two alike.
  const int columns = siting.horizontal_cosited ? 3 : 2, rows = siting.vertical_cosited ? 3 : 2;
  float u = 0, v = 0;
  for (int j = 0; j < rows; ++j) {
    const int y = max(down * 2 + j - (siting.vertical_cosited ? 1 : 0), 0);
    const float weight_down = siting.vertical_cosited && j != 1 ? .25f : .5f;
    for (int i = 0; i < columns; ++i) {
      const int x = max(across * 2 + i - (siting.horizontal_cosited ? 1 : 0), 0);
      const float weight = weight_down * (siting.horizontal_cosited && i != 1 ? .25f : .5f);
      const float3 rgb = RgbOrder(PackedChannels(input, x, y), input.format);
      const float luma = Luma(color, rgb);
      u += weight * (rgb.z - luma) / (2 * (1 - color.kb));
      v += weight * (rgb.x - luma) / (2 * (1 - color.kr));
    }
  }
  Store(output.uv, output.uv_pitch, across * 2, down, color.uv_offset + color.uv_range * u, ten_bit);
  Store(output.uv, output.uv_pitch, across * 2 + 1, down, color.uv_offset + color.uv_range * v, ten_bit);
}

__global__ void ToYuv(Image input, Yuv420 output, ChromaSiting siting) {
  const int across = blockIdx.x * blockDim.x + threadIdx.x;
  if (across >= input.width / 2)
    return;
  for (int down = blockIdx.y * blockDim.y + threadIdx.y; down < input.height / 2; down += gridDim.y * blockDim.y)
    YuvBlock(input, output, siting, across, down);
}

// All edges of a footprint are integers in units of 1/output_size.
struct AreaAxis {
  int64_t begin, end;
  int first, last, units;
  __device__ AreaAxis(int pixel, int input_size, int output_size)
      : begin(static_cast<int64_t>(pixel) * input_size),
        end(begin + input_size),
        first(begin / output_size),
        last((end - 1) / output_size),
        units(output_size) {}
  __device__ uint64_t Weight(int sample) const {
    const int64_t a = static_cast<int64_t>(sample) * units, b = a + units;
    return (end < b ? end : b) - (begin > a ? begin : a);
  }
};

__device__ float3 AreaRgb(const Image& input, int x, int y, int width, int height) {
  const AreaAxis across(x, input.width, width), down(y, input.height, height);
  const unsigned bits = input.format == PixelFormat::kRgba8 ? 8 : 10;
  const unsigned mask = (1u << bits) - 1;
  uint64_t sums[3]{};
  for (int j = down.first; j <= down.last; ++j) {
    const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(input.plane0) + j * input.pitch0);
    const uint64_t wy = down.Weight(j);
    for (int i = across.first; i <= across.last; ++i) {
      const uint64_t weight = wy * across.Weight(i);
      const uint32_t word = row[i];
      for (unsigned c = 0; c < 3; ++c)
        sums[c] += ((word >> (bits * c)) & mask) * weight;
    }
  }
  // Valid image extents are each below 2^24, so even a ten-bit code
  // accumulated over the whole input fits in a uint64_t.
  const float scale = 1.f / (static_cast<uint64_t>(input.width) * input.height * mask);
  return make_float3(sums[0] * scale, sums[1] * scale, sums[2] * scale);
}

template <RgbResizeFilter Filter>
__device__ float3 ScaledRgb(const Image& input, int x, int y, int width, int height) {
  if (input.width == width && input.height == height)
    return PackedChannels(input, x, y);
  if constexpr (Filter == RgbResizeFilter::kCubic || Filter == RgbResizeFilter::kLanczos) {
    const bool ten = input.format != PixelFormat::kRgba8;
    const auto value = InterpolatePacked<Filter == RgbResizeFilter::kLanczos>(
        input.plane0, input.pitch0, input.width, input.height, x, y, width, height, ten);
    const float scale = ten ? 1.f / 1023 : 1.f / 255;
    return make_float3(Clamp(value.x * scale, 0, 1), Clamp(value.y * scale, 0, 1), Clamp(value.z * scale, 0, 1));
  }
  if constexpr (Filter == RgbResizeFilter::kArea)
    return AreaRgb(input, x, y, width, height);
  // At large extents a float can lose half a pixel. The numerator fits
  // exactly in a double for every dimension that ValidateImage accepts.
  const double sx = (x + .5) * input.width / width;
  const double sy = (y + .5) * input.height / height;
  if constexpr (Filter == RgbResizeFilter::kNearest)
    return PackedChannels(
        input, min(static_cast<int>(sx), input.width - 1), min(static_cast<int>(sy), input.height - 1));
  const double fx = fmin(fmax(sx - .5, 0.), double(input.width - 1));
  const double fy = fmin(fmax(sy - .5, 0.), double(input.height - 1));
  const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
  const int x1 = min(x0 + 1, input.width - 1), y1 = min(y0 + 1, input.height - 1);
  const auto a = PackedChannels(input, x0, y0), b = PackedChannels(input, x1, y0), c = PackedChannels(input, x0, y1),
             d = PackedChannels(input, x1, y1);
  return make_float3(
      Mix(a.x, b.x, c.x, d.x, fx - x0, fy - y0),
      Mix(a.y, b.y, c.y, d.y, fx - x0, fy - y0),
      Mix(a.z, b.z, c.z, d.z, fx - x0, fy - y0));
}

template <RgbResizeFilter Filter>
__global__ void ScaleToYuv(Image input, Yuv420 output) {
  const int x = (blockIdx.x * blockDim.x + threadIdx.x) * 2;
  const bool ten = output.format == PixelFormat::kP010;
  if (x >= output.width)
    return;
  for (int y = 2 * (blockIdx.y * blockDim.y + threadIdx.y); y < output.height; y += 2 * gridDim.y * blockDim.y) {
    float blue = 0, red = 0;
    for (int j = 0; j < 2; ++j) {
      for (int i = 0; i < 2; ++i) {
        const auto rgb = RgbOrder(ScaledRgb<Filter>(input, x + i, y + j, output.width, output.height), input.format);
        const float luma = Luma(output.color, rgb);
        Store(output.y, output.y_pitch, x + i, y + j, output.color.y_offset + output.color.y_range * luma, ten);
        blue += rgb.z - luma;
        red += rgb.x - luma;
      }
    }
    Store(
        output.uv,
        output.uv_pitch,
        x,
        y / 2,
        output.color.uv_offset + output.color.uv_range * blue / (8 * (1 - output.color.kb)),
        ten);
    Store(
        output.uv,
        output.uv_pitch,
        x + 1,
        y / 2,
        output.color.uv_offset + output.color.uv_range * red / (8 * (1 - output.color.kr)),
        ten);
  }
}

bool Overlap(const void* a, size_t a_size, const void* b, size_t b_size) {
  const auto a_start = reinterpret_cast<uintptr_t>(a), b_start = reinterpret_cast<uintptr_t>(b);
  return a_start < b_start + b_size && b_start < a_start + a_size;
}

bool Packed(PixelFormat format) {
  return format == PixelFormat::kRgba8 || format == PixelFormat::kRgb10A2 || format == PixelFormat::kBgr10A2;
}

bool Subsampled(PixelFormat format) {
  return format == PixelFormat::kNv12 || format == PixelFormat::kP010;
}

bool Valid(const YuvEncoding& color) {
  return std::isfinite(color.kr) && std::isfinite(color.kb) && std::isfinite(color.y_offset) &&
      std::isfinite(color.y_range) && std::isfinite(color.uv_offset) && std::isfinite(color.uv_range) && color.kr > 0 &&
      color.kb > 0 && color.kr + color.kb < 1 && color.y_range > 0 && color.uv_range > 0;
}

// Whether a packed image and a 4:2:0 image of the same size share any bytes.
bool Overlap(const Image& packed, const Image& planes) {
  const size_t bytes = packed.pitch0 * packed.height;
  return Overlap(packed.plane0, bytes, planes.plane0, planes.pitch0 * planes.height) ||
      Overlap(packed.plane0, bytes, planes.plane1, planes.pitch1 * (planes.height / 2));
}

} // namespace

cudaError_t ConvertYuv420ToRgb(const Image& input, ChromaSiting siting, const PackedRgb& output, cudaStream_t stream) {
  const Image destination{output.data, nullptr, output.pitch, 0, output.width, output.height, output.format};
  if (!Subsampled(input.format) || !Packed(output.format) || !ValidateImage(input) || !ValidateImage(destination) ||
      input.width != output.width || input.height != output.height || Overlap(destination, input))
    return cudaErrorInvalidValue;
  const dim3 block(16, 16), grid((input.width + 15) / 16, std::min((input.height + 15) / 16, kMostBlocksDown));
  ToRgb<<<grid, block, 0, stream>>>(input, siting, output);
  return cudaGetLastError();
}

#ifdef HSTREAM_USE_HIP
cudaError_t ConvertOrientedYuv420ToRgb(
    const Image& input,
    ChromaSiting siting,
    const PackedRgb& output,
    media::DisplayTransform display,
    cudaStream_t stream) {
  if (!display.transpose && !display.flip.enabled())
    return ConvertYuv420ToRgb(input, siting, output, stream);
  const Image destination{output.data, nullptr, output.pitch, 0, output.width, output.height, output.format};
  if (!Subsampled(input.format) || !Packed(output.format) || !ValidateImage(input) || !ValidateImage(destination) ||
      output.width != (display.transpose ? input.height : input.width) ||
      output.height != (display.transpose ? input.width : input.height) || Overlap(destination, input))
    return cudaErrorInvalidValue;
  const dim3 block(16, 16), grid((output.width + 15) / 16, std::min((output.height + 15) / 16, kMostBlocksDown));
  ToOrientedRgb<<<grid, block, 0, stream>>>(input, siting, output, display);
  return cudaGetLastError();
}
#endif

cudaError_t ConvertRgbToYuv420(const Image& input, const Yuv420& output, ChromaSiting siting, cudaStream_t stream) {
  const Image destination{
      output.y, output.uv, output.y_pitch, output.uv_pitch, output.width, output.height, output.format};
  if (!Packed(input.format) || !Subsampled(output.format) || !ValidateImage(input) || !ValidateImage(destination) ||
      !Valid(output.color) || input.width != output.width || input.height != output.height ||
      Overlap(input, destination) ||
      Overlap(output.y, output.y_pitch * output.height, output.uv, output.uv_pitch * (output.height / 2)))
    return cudaErrorInvalidValue;
  const dim3 block(16, 16), grid((input.width / 2 + 15) / 16, std::min((input.height / 2 + 15) / 16, kMostBlocksDown));
  ToYuv<<<grid, block, 0, stream>>>(input, output, siting);
  return cudaGetLastError();
}

cudaError_t ScaleRgbToCenteredYuv420(
    const Image& input,
    const Yuv420& output,
    RgbResizeFilter filter,
    cudaStream_t stream) {
  const Image destination{
      output.y, output.uv, output.y_pitch, output.uv_pitch, output.width, output.height, output.format};
  if (!Packed(input.format) || !Subsampled(output.format) || !ValidateImage(input) || !ValidateImage(destination) ||
      !Valid(output.color) || Overlap(input, destination) ||
      Overlap(output.y, output.y_pitch * output.height, output.uv, output.uv_pitch * (output.height / 2)))
    return cudaErrorInvalidValue;
  const dim3 block(16, 16),
      grid((output.width / 2 + 15) / 16, std::min((output.height / 2 + 15) / 16, kMostBlocksDown));
  switch (filter) {
    case RgbResizeFilter::kNearest:
      ScaleToYuv<RgbResizeFilter::kNearest><<<grid, block, 0, stream>>>(input, output);
      break;
    case RgbResizeFilter::kBilinear:
      ScaleToYuv<RgbResizeFilter::kBilinear><<<grid, block, 0, stream>>>(input, output);
      break;
    case RgbResizeFilter::kCubic:
      ScaleToYuv<RgbResizeFilter::kCubic><<<grid, block, 0, stream>>>(input, output);
      break;
    case RgbResizeFilter::kLanczos:
      ScaleToYuv<RgbResizeFilter::kLanczos><<<grid, block, 0, stream>>>(input, output);
      break;
    case RgbResizeFilter::kArea:
      ScaleToYuv<RgbResizeFilter::kArea><<<grid, block, 0, stream>>>(input, output);
      break;
    default:
      return cudaErrorInvalidValue;
  }
  return cudaGetLastError();
}

} // namespace hm::gpu
