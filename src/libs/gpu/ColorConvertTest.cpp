#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

// The two conversions against a reference computed here from the standards'
// own definitions, in the codes of each format, for every matrix, range,
// siting and pair of formats: each output code may differ from the
// reference's by one. Then some results worked out by hand, which hold the
// reference and the kernels together to the standards and to the sitings.

namespace {
using namespace hm::gpu;

// A check that fails ends the test there. A kernel that ran on what it should
// have refused may never end, and waiting for it on the way out would hide
// the failure behind a time limit.
void Check(bool valid, const std::string& message) {
  if (valid)
    return;
  std::cerr << message << std::endl;
  std::_Exit(1);
}
void Gpu(cudaError_t status, const char* what) {
  Check(status == cudaSuccess, std::string(what) + " failed: " + cudaGetErrorString(status));
}
struct Buffer {
  void* data{};
  explicit Buffer(size_t bytes) {
    Gpu(hm::gpu::AllocateDeviceReady(&data, bytes), "allocation");
  }
  ~Buffer() {
    (void)hm::gpu::FreeDeviceReady(data);
  }
};
struct Stream {
  cudaStream_t value{};
  Stream() {
    Gpu(cudaStreamCreateWithFlags(&value, cudaStreamNonBlocking), "stream");
  }
  ~Stream() {
    (void)cudaStreamSynchronize(value);
    (void)cudaStreamDestroy(value);
  }
};

// Every transfer goes through the stream the conversions run on, so that each
// is in its place among them: an upload from ordinary host memory on another
// stream may still be on its way when a kernel on this one starts.
void Up(void* device, const void* host, size_t bytes, cudaStream_t stream) {
  Gpu(cudaMemcpyAsync(device, host, bytes, cudaMemcpyHostToDevice, stream), "upload");
}
void Fill(void* device, int value, size_t bytes, cudaStream_t stream) {
  Gpu(cudaMemsetAsync(device, value, bytes, stream), "upload");
}
// Waits for the stream, so that the host has the bytes when this returns.
void Down(void* host, const void* device, size_t bytes, cudaStream_t stream) {
  Gpu(cudaMemcpyAsync(host, device, bytes, cudaMemcpyDeviceToHost, stream), "download");
  Gpu(cudaStreamSynchronize(stream), "synchronize");
}

constexpr uint8_t kBeside = 0xA5;

struct Colorimetry {
  const char* name;
  double kr, kb;
  bool full;
};
const Colorimetry kColorimetries[] = {
    {"BT.601 limited", .299, .114, false},
    {"BT.601 full", .299, .114, true},
    {"BT.709 limited", .2126, .0722, false},
    {"BT.709 full", .2126, .0722, true},
    {"BT.2020 limited", .2627, .0593, false},
    {"BT.2020 full", .2627, .0593, true},
};
const ChromaSiting kSitings[] = {{false, false}, {true, false}, {false, true}, {true, true}};
std::string Name(ChromaSiting siting) {
  return std::string(siting.horizontal_cosited ? "co-sited" : "centred") + " across, " +
      (siting.vertical_cosited ? "co-sited" : "centred") + " down";
}

// The codes of one format: how many there are, and where the legal range of
// luma and of chroma lies among them.
struct Codes {
  double top, luma_low, luma_span, chroma_mid, chroma_span;
};
Codes CodesOf(bool ten_bit, bool full) {
  const double factor = ten_bit ? 4 : 1, top = ten_bit ? 1023 : 255;
  return full ? Codes{top, 0, top, 128 * factor, top}
              : Codes{top, 16 * factor, 219 * factor, 128 * factor, 224 * factor};
}
double Rounded(double value, double top) {
  return std::floor(std::min(std::max(value, 0.0), top) + .5);
}

// A 4:2:0 image on the host: two planes of codes.
struct Planes {
  int width, height;
  bool ten_bit;
  std::vector<double> y, u, v; // u and v are width / 2 by height / 2
  double U(int i, int j) const {
    return u[j * (width / 2) + i];
  }
  double V(int i, int j) const {
    return v[j * (width / 2) + i];
  }
};
// A packed RGB image on the host: three codes a pixel.
struct Pixels {
  int width, height;
  bool ten_bit;
  std::vector<std::array<double, 3>> rgb;
};

// What the caller of the kernels supplies for an input in a matrix and range,
// as the callers that take them from caps do.
Image Describe(
    const Planes& planes,
    const Colorimetry& color,
    const void* y,
    size_t y_pitch,
    const void* uv,
    size_t uv_pitch) {
  Image image{
      y, uv, y_pitch, uv_pitch, planes.width, planes.height, planes.ten_bit ? PixelFormat::kP010 : PixelFormat::kNv12};
  const double codes = planes.ten_bit ? 1023 : 255, factor = planes.ten_bit ? 4 : 1, kg = 1 - color.kr - color.kb;
  double chroma_scale;
  if (color.full) {
    image.y_offset = 0;
    image.y_scale = 1;
    chroma_scale = 1;
  } else {
    image.y_offset = 16 * factor * 255 / codes;
    image.y_scale = codes / (219 * factor);
    chroma_scale = codes / (224 * factor);
  }
  image.uv_offset = 128 * factor * 255 / codes;
  image.r_v = 2 * (1 - color.kr) * chroma_scale;
  image.b_u = 2 * (1 - color.kb) * chroma_scale;
  image.g_u = -2 * color.kb * (1 - color.kb) / kg * chroma_scale;
  image.g_v = -2 * color.kr * (1 - color.kr) / kg * chroma_scale;
  return image;
}
YuvEncoding Encode(const Colorimetry& color, bool ten_bit) {
  const Codes codes = CodesOf(ten_bit, color.full);
  YuvEncoding encoding{};
  encoding.kr = color.kr;
  encoding.kb = color.kb;
  encoding.y_offset = codes.luma_low;
  encoding.y_range = codes.luma_span;
  encoding.uv_offset = codes.chroma_mid;
  encoding.uv_range = codes.chroma_span;
  return encoding;
}

// The reference, 4:2:0 to RGB. A chroma sample i sits at luma position 2i
// where it is co-sited and at 2i + 1/2 where it is centred, so luma sample
// `at` is at chroma position at / 2 or (at - 1/2) / 2, between two chroma
// samples, and takes of each by its distance from the other. Past the first
// or the last chroma sample, that sample stands.
double Between(const Planes& planes, bool u, double across, double down) {
  const int width = planes.width / 2, height = planes.height / 2;
  const double left = std::floor(across), top = std::floor(down);
  const auto at = [&](double i, double j) {
    const int x = std::min(std::max(static_cast<int>(i), 0), width - 1),
              y = std::min(std::max(static_cast<int>(j), 0), height - 1);
    return u ? planes.U(x, y) : planes.V(x, y);
  };
  const double right_share = across - left, bottom_share = down - top;
  return (at(left, top) * (1 - right_share) + at(left + 1, top) * right_share) * (1 - bottom_share) +
      (at(left, top + 1) * (1 - right_share) + at(left + 1, top + 1) * right_share) * bottom_share;
}
Pixels ToRgb(const Planes& planes, const Colorimetry& color, ChromaSiting siting, bool ten_bit_output) {
  const Codes codes = CodesOf(planes.ten_bit, color.full);
  const double kg = 1 - color.kr - color.kb, top = ten_bit_output ? 1023 : 255;
  Pixels pixels{planes.width, planes.height, ten_bit_output, {}};
  pixels.rgb.resize(planes.width * planes.height);
  for (int y = 0; y < planes.height; ++y)
    for (int x = 0; x < planes.width; ++x) {
      const double across = siting.horizontal_cosited ? x / 2.0 : (x - .5) / 2,
                   down = siting.vertical_cosited ? y / 2.0 : (y - .5) / 2;
      const double luma = (planes.y[y * planes.width + x] - codes.luma_low) / codes.luma_span;
      const double pb = (Between(planes, true, across, down) - codes.chroma_mid) / codes.chroma_span;
      const double pr = (Between(planes, false, across, down) - codes.chroma_mid) / codes.chroma_span;
      const double red = luma + 2 * (1 - color.kr) * pr, blue = luma + 2 * (1 - color.kb) * pb;
      const double green = (luma - color.kr * red - color.kb * blue) / kg;
      pixels.rgb[y * planes.width + x] = {Rounded(red * top, top), Rounded(green * top, top), Rounded(blue * top, top)};
    }
  return pixels;
}

// The reference, RGB to 4:2:0. The chroma of every pixel, then for each
// chroma sample the pixels around its place: in a direction where it sits
// half-way between two pixels, those two alike; where it sits on a pixel,
// that one twice and its neighbours once. Before the first pixel, the first
// stands.
Planes ToYuv(const Pixels& pixels, const Colorimetry& color, ChromaSiting siting, bool ten_bit_output) {
  const Codes codes = CodesOf(ten_bit_output, color.full);
  const double kg = 1 - color.kr - color.kb, top = pixels.ten_bit ? 1023 : 255;
  const int width = pixels.width, height = pixels.height;
  std::vector<double> pb(width * height), pr(width * height);
  Planes planes{width, height, ten_bit_output, {}, {}, {}};
  planes.y.resize(width * height);
  planes.u.resize(width / 2 * (height / 2));
  planes.v.resize(width / 2 * (height / 2));
  for (int index = 0; index < width * height; ++index) {
    const double red = pixels.rgb[index][0] / top, green = pixels.rgb[index][1] / top,
                 blue = pixels.rgb[index][2] / top;
    const double luma = color.kr * red + kg * green + color.kb * blue;
    planes.y[index] = Rounded(codes.luma_low + codes.luma_span * luma, codes.top);
    pb[index] = (blue - luma) / (2 * (1 - color.kb));
    pr[index] = (red - luma) / (2 * (1 - color.kr));
  }
  // The pixels of one direction that a chroma sample takes, and how much of each.
  const auto shares = [](int sample, bool cosited) {
    std::vector<std::pair<int, double>> taken;
    if (cosited)
      taken = {{std::max(2 * sample - 1, 0), .25}, {2 * sample, .5}, {2 * sample + 1, .25}};
    else
      taken = {{2 * sample, .5}, {2 * sample + 1, .5}};
    return taken;
  };
  for (int j = 0; j < height / 2; ++j)
    for (int i = 0; i < width / 2; ++i) {
      double u = 0, v = 0;
      for (const auto& [y, down] : shares(j, siting.vertical_cosited))
        for (const auto& [x, across] : shares(i, siting.horizontal_cosited)) {
          u += down * across * pb[y * width + x];
          v += down * across * pr[y * width + x];
        }
      planes.u[j * (width / 2) + i] = Rounded(codes.chroma_mid + codes.chroma_span * u, codes.top);
      planes.v[j * (width / 2) + i] = Rounded(codes.chroma_mid + codes.chroma_span * v, codes.top);
    }
  return planes;
}

// Codes that change from sample to sample, the same every run.
struct Sequence {
  uint32_t state;
  double Next(double top) {
    state = state * 1664525u + 1013904223u;
    return std::floor((state >> 8) / double(1u << 24) * (top + 1));
  }
};
Planes SomePlanes(int width, int height, bool ten_bit, uint32_t seed) {
  Sequence sequence{seed};
  const double top = ten_bit ? 1023 : 255;
  Planes planes{width, height, ten_bit, {}, {}, {}};
  for (int index = 0; index < width * height; ++index)
    planes.y.push_back(sequence.Next(top));
  for (int index = 0; index < width / 2 * (height / 2); ++index) {
    planes.u.push_back(sequence.Next(top));
    planes.v.push_back(sequence.Next(top));
  }
  return planes;
}
Pixels SomePixels(int width, int height, bool ten_bit, uint32_t seed) {
  Sequence sequence{seed};
  const double top = ten_bit ? 1023 : 255;
  Pixels pixels{width, height, ten_bit, {}};
  for (int index = 0; index < width * height; ++index)
    pixels.rgb.push_back({sequence.Next(top), sequence.Next(top), sequence.Next(top)});
  return pixels;
}

// Host bytes of a plane of codes, each row followed by bytes that are not samples.
std::vector<uint8_t> Bytes(const std::vector<double>& codes, int width, int height, bool ten_bit, size_t pitch) {
  std::vector<uint8_t> bytes(pitch * height, kBeside);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const auto code = static_cast<uint16_t>(codes[y * width + x]);
      if (ten_bit) {
        const uint16_t stored = code << 6;
        std::memcpy(&bytes[y * pitch + x * 2], &stored, 2);
      } else {
        bytes[y * pitch + x] = static_cast<uint8_t>(code);
      }
    }
  return bytes;
}
std::vector<double> Interleaved(const Planes& planes) {
  std::vector<double> codes;
  for (size_t index = 0; index < planes.u.size(); ++index) {
    codes.push_back(planes.u[index]);
    codes.push_back(planes.v[index]);
  }
  return codes;
}
std::vector<uint8_t> Bytes(const Pixels& pixels, size_t pitch, bool bgr) {
  std::vector<uint8_t> bytes(pitch * pixels.height, kBeside);
  for (int y = 0; y < pixels.height; ++y)
    for (int x = 0; x < pixels.width; ++x) {
      const auto& rgb = pixels.rgb[y * pixels.width + x];
      uint32_t packed;
      if (pixels.ten_bit)
        // Alpha changes from pixel to pixel: the conversion must not read it.
        packed = uint32_t(rgb[bgr ? 2 : 0]) | uint32_t(rgb[1]) << 10 | uint32_t(rgb[bgr ? 0 : 2]) << 20 |
            uint32_t((x + y) % 4) << 30;
      else
        packed = uint32_t(rgb[0]) | uint32_t(rgb[1]) << 8 | uint32_t(rgb[2]) << 16 | uint32_t((x * 37 + y) % 256) << 24;
      std::memcpy(&bytes[y * pitch + x * 4], &packed, 4);
    }
  return bytes;
}

struct Tally {
  long samples = 0, off_by_one = 0;
};
// Holds one code to the reference's, within one. `part` and the two numbers
// say which code it is.
void Hold(double actual, double expected, const std::string& what, const char* part, int x, int y, Tally* tally) {
  ++tally->samples;
  if (actual != expected)
    ++tally->off_by_one;
  if (std::fabs(actual - expected) > 1)
    Check(
        false,
        what + ", " + part + " " + std::to_string(x) + "," + std::to_string(y) + ": " + std::to_string(actual) +
            ", and the reference has " + std::to_string(expected));
}
void Untouched(const std::vector<uint8_t>& bytes, size_t pitch, size_t row, int height, const std::string& what) {
  for (int y = 0; y < height; ++y)
    for (size_t x = row; x < pitch; ++x)
      Check(bytes[y * pitch + x] == kBeside, what + ": a byte beside row " + std::to_string(y) + " was written");
}

// Runs the first conversion on the GPU and gives back the output's bytes.
std::vector<uint8_t> RunToRgb(
    const Planes& planes,
    const Colorimetry& color,
    ChromaSiting siting,
    bool ten_bit_output,
    size_t pitch,
    cudaStream_t stream,
    bool bgr = false) {
  // The two planes have rows of different lengths, so that one taken for the other shows.
  const size_t sample = planes.ten_bit ? 2 : 1;
  const size_t y_pitch = planes.width * sample + 6 * sample, uv_pitch = planes.width * sample + 14 * sample;
  const auto y = Bytes(planes.y, planes.width, planes.height, planes.ten_bit, y_pitch);
  const auto uv = Bytes(Interleaved(planes), planes.width, planes.height / 2, planes.ten_bit, uv_pitch);
  std::vector<uint8_t> output(pitch * planes.height, kBeside);
  Buffer device_y(y.size()), device_uv(uv.size()), device_output(output.size());
  Up(device_y.data, y.data(), y.size(), stream);
  Up(device_uv.data, uv.data(), uv.size(), stream);
  Up(device_output.data, output.data(), output.size(), stream);
  const Image input = Describe(planes, color, device_y.data, y_pitch, device_uv.data, uv_pitch);
  const PackedRgb target{
      device_output.data,
      pitch,
      planes.width,
      planes.height,
      bgr                  ? PixelFormat::kBgr10A2
          : ten_bit_output ? PixelFormat::kRgb10A2
                           : PixelFormat::kRgba8};
  Gpu(ConvertYuv420ToRgb(input, siting, target, stream), "4:2:0 to RGB");
  Down(output.data(), device_output.data, output.size(), stream);
  return output;
}
std::array<double, 4> Unpacked(const std::vector<uint8_t>& bytes, size_t pitch, int x, int y, bool ten_bit) {
  uint32_t packed;
  std::memcpy(&packed, &bytes[y * pitch + x * 4], 4);
  if (ten_bit)
    return {double(packed & 1023), double(packed >> 10 & 1023), double(packed >> 20 & 1023), double(packed >> 30)};
  return {double(packed & 255), double(packed >> 8 & 255), double(packed >> 16 & 255), double(packed >> 24)};
}

struct YuvBytes {
  std::vector<uint8_t> y, uv;
  size_t y_pitch, uv_pitch;
};
struct Resize {
  int width, height;
  RgbResizeFilter filter;
};
YuvBytes RunToYuv(
    const Pixels& pixels,
    const Colorimetry& color,
    ChromaSiting siting,
    bool ten_bit_output,
    cudaStream_t stream,
    std::optional<Resize> resize = std::nullopt,
    bool bgr = false) {
  const int width = resize ? resize->width : pixels.width, height = resize ? resize->height : pixels.height;
  const size_t pitch = pixels.width * 4 + 12, sample = ten_bit_output ? 2 : 1;
  const auto input_bytes = Bytes(pixels, pitch, bgr);
  YuvBytes output{{}, {}, width * sample + 10 * sample, width * sample + 4 * sample};
  output.y.assign(output.y_pitch * height, kBeside);
  output.uv.assign(output.uv_pitch * (height / 2), kBeside);
  Buffer device_input(input_bytes.size()), device_y(output.y.size()), device_uv(output.uv.size());
  Up(device_input.data, input_bytes.data(), input_bytes.size(), stream);
  Up(device_y.data, output.y.data(), output.y.size(), stream);
  Up(device_uv.data, output.uv.data(), output.uv.size(), stream);
  const Image input{
      device_input.data,
      nullptr,
      pitch,
      0,
      pixels.width,
      pixels.height,
      bgr                  ? PixelFormat::kBgr10A2
          : pixels.ten_bit ? PixelFormat::kRgb10A2
                           : PixelFormat::kRgba8};
  const Yuv420 target{
      device_y.data,
      device_uv.data,
      output.y_pitch,
      output.uv_pitch,
      width,
      height,
      ten_bit_output ? PixelFormat::kP010 : PixelFormat::kNv12,
      Encode(color, ten_bit_output)};
  if (resize)
    Gpu(ScaleRgbToCenteredYuv420(input, target, resize->filter, stream), "resize to 4:2:0");
  else
    Gpu(ConvertRgbToYuv420(input, target, siting, stream), "RGB to 4:2:0");
  Down(output.y.data(), device_y.data, output.y.size(), stream);
  Down(output.uv.data(), device_uv.data, output.uv.size(), stream);
  return output;
}
double Sample(const std::vector<uint8_t>& bytes, size_t pitch, int x, int y, bool ten_bit) {
  if (!ten_bit)
    return bytes[y * pitch + x];
  uint16_t stored;
  std::memcpy(&stored, &bytes[y * pitch + x * 2], 2);
  Check((stored & 63) == 0, "a 10-bit sample has bits below its ten");
  return stored >> 6;
}

// Every matrix, range, siting and pair of formats, against the reference.
void AgainstTheReference(cudaStream_t stream) {
  // Several blocks of sixteen each way, in luma and in chroma, where chroma
  // down has two, and the last block of each row and column not a whole one.
  constexpr int kWidth = 70, kHeight = 38;
  constexpr const char* kComponents[] = {"red at", "green at", "blue at"};
  Tally to_rgb, to_yuv;
  uint32_t seed = 1;
  for (const auto& color : kColorimetries)
    for (const auto siting : kSitings)
      for (const bool ten_bit_input : {false, true})
        for (const bool ten_bit_output : {false, true}) {
          const std::string what = std::string(color.name) + ", " + Name(siting) + ", " + (ten_bit_input ? "10" : "8") +
              " bits to " + (ten_bit_output ? "10" : "8");
          const std::string to_rgb_what = "4:2:0 to RGB, " + what, to_yuv_what = "RGB to 4:2:0, " + what;
          {
            const Planes planes = SomePlanes(kWidth, kHeight, ten_bit_input, seed++);
            const Pixels expected = ToRgb(planes, color, siting, ten_bit_output);
            const size_t pitch = kWidth * 4 + 20;
            const auto bytes = RunToRgb(planes, color, siting, ten_bit_output, pitch, stream);
            if (ten_bit_output) {
              const auto bgr = RunToRgb(planes, color, siting, true, pitch, stream, true);
              for (int y = 0; y < kHeight; ++y)
                for (int x = 0; x < kWidth; ++x) {
                  auto expected_bgr = Unpacked(bytes, pitch, x, y, true);
                  std::swap(expected_bgr[0], expected_bgr[2]);
                  Check(Unpacked(bgr, pitch, x, y, true) == expected_bgr, "BGR10A2 output channel order");
                }
              Untouched(bgr, pitch, kWidth * 4, kHeight, "4:2:0 to BGR10A2");
            }
            for (int y = 0; y < kHeight; ++y)
              for (int x = 0; x < kWidth; ++x) {
                const auto actual = Unpacked(bytes, pitch, x, y, ten_bit_output);
                for (int component = 0; component < 3; ++component)
                  Hold(
                      actual[component],
                      expected.rgb[y * kWidth + x][component],
                      to_rgb_what,
                      kComponents[component],
                      x,
                      y,
                      &to_rgb);
                if (actual[3] != (ten_bit_output ? 3 : 255))
                  Check(false, to_rgb_what + ": a pixel is not opaque");
              }
            Untouched(bytes, pitch, kWidth * 4, kHeight, "4:2:0 to RGB, " + what);
          }
          {
            const Pixels pixels = SomePixels(kWidth, kHeight, ten_bit_input, seed++);
            const Planes expected = ToYuv(pixels, color, siting, ten_bit_output);
            const auto bytes = RunToYuv(pixels, color, siting, ten_bit_output, stream);
            if (ten_bit_input) {
              const auto bgr = RunToYuv(pixels, color, siting, ten_bit_output, stream, std::nullopt, true);
              Check(bgr.y == bytes.y && bgr.uv == bytes.uv, "BGR10A2 input must preserve luma and chroma");
            }
            const size_t sample = ten_bit_output ? 2 : 1;
            for (int y = 0; y < kHeight; ++y)
              for (int x = 0; x < kWidth; ++x)
                Hold(
                    Sample(bytes.y, bytes.y_pitch, x, y, ten_bit_output),
                    expected.y[y * kWidth + x],
                    to_yuv_what,
                    "luma at",
                    x,
                    y,
                    &to_yuv);
            for (int j = 0; j < kHeight / 2; ++j)
              for (int i = 0; i < kWidth / 2; ++i) {
                Hold(
                    Sample(bytes.uv, bytes.uv_pitch, i * 2, j, ten_bit_output),
                    expected.U(i, j),
                    to_yuv_what,
                    "Cb at",
                    i,
                    j,
                    &to_yuv);
                Hold(
                    Sample(bytes.uv, bytes.uv_pitch, i * 2 + 1, j, ten_bit_output),
                    expected.V(i, j),
                    to_yuv_what,
                    "Cr at",
                    i,
                    j,
                    &to_yuv);
              }
            Untouched(bytes.y, bytes.y_pitch, kWidth * sample, kHeight, "RGB to 4:2:0, luma, " + what);
            Untouched(bytes.uv, bytes.uv_pitch, kWidth * sample, kHeight / 2, "RGB to 4:2:0, chroma, " + what);
          }
        }
  std::cout << "4:2:0 to RGB: " << to_rgb.samples << " codes, " << to_rgb.off_by_one << " one off the reference\n"
            << "RGB to 4:2:0: " << to_yuv.samples << " codes, " << to_yuv.off_by_one << " one off the reference\n";
}

// One-dimensional reference weights, in source pixel-edge coordinates.
double Coverage(int source, int input_size, int output, int output_size, RgbResizeFilter filter) {
  const double step = double(input_size) / output_size;
  const double begin = output * step, end = (output + 1) * step;
  const double center = .5 * (begin + end);
  switch (filter) {
    case RgbResizeFilter::kNearest:
      return source == static_cast<int>(center);
    case RgbResizeFilter::kBilinear:
      return std::max(0., 1. - std::abs(source - std::clamp(center - .5, 0., double(input_size - 1))));
    case RgbResizeFilter::kArea:
      return std::max(0., std::min(end, source + 1.) - std::max(begin, double(source))) / step;
    case RgbResizeFilter::kCubic:
    case RgbResizeFilter::kLanczos:
      return hm::gpu::testing::InterpolationWeight(
          filter == RgbResizeFilter::kLanczos, source, input_size, output, output_size);
  }
  return 0.;
}

void SinkResize(cudaStream_t stream) {
  Tally tally;
  for (bool ten_in : {false, true}) {
    const auto input = SomePixels(13, 9, ten_in, 1209);
    for (const auto filter :
         {RgbResizeFilter::kNearest,
          RgbResizeFilter::kBilinear,
          RgbResizeFilter::kArea,
          RgbResizeFilter::kCubic,
          RgbResizeFilter::kLanczos}) {
      // A reduction in both axes, then a reduction in x and enlargement in y.
      for (const int height : {4, 14}) {
        const Resize resize{8, height, filter};
        Pixels reference{resize.width, height, ten_in, {}};
        for (int y = 0; y < height; ++y) {
          for (int x = 0; x < resize.width; ++x) {
            std::array<double, 3> pixel{};
            for (int j = 0; j < input.height; ++j) {
              const double wy = Coverage(j, input.height, y, height, filter);
              for (int i = 0; i < input.width; ++i) {
                const double weight = wy * Coverage(i, input.width, x, resize.width, filter);
                for (int c = 0; c < 3; ++c)
                  pixel[c] += input.rgb[j * input.width + i][c] * weight;
              }
            }
            for (auto& channel : pixel)
              channel = std::clamp(channel, 0., ten_in ? 1023. : 255.);
            reference.rgb.push_back(pixel);
          }
        }
        for (bool ten_out : {false, true}) {
          const auto& color = kColorimetries[ten_out ? 5 : 0];
          const auto expected = ToYuv(reference, color, {}, ten_out);
          const auto bytes = RunToYuv(input, color, {}, ten_out, stream, resize);
          if (ten_in) {
            const auto bgr = RunToYuv(input, color, {}, ten_out, stream, resize, true);
            Check(bgr.y == bytes.y && bgr.uv == bytes.uv, "Resizing BGR10A2 must preserve luma and chroma");
          }
          for (int y = 0; y < height; ++y)
            for (int x = 0; x < resize.width; ++x)
              Hold(
                  Sample(bytes.y, bytes.y_pitch, x, y, ten_out),
                  expected.y[y * resize.width + x],
                  "scaled RGB",
                  "Y",
                  x,
                  y,
                  &tally);
          for (int j = 0; j < height / 2; ++j)
            for (int i = 0; i < resize.width / 2; ++i) {
              Hold(
                  Sample(bytes.uv, bytes.uv_pitch, i * 2, j, ten_out),
                  expected.U(i, j),
                  "scaled RGB",
                  "Cb",
                  i,
                  j,
                  &tally);
              Hold(
                  Sample(bytes.uv, bytes.uv_pitch, i * 2 + 1, j, ten_out),
                  expected.V(i, j),
                  "scaled RGB",
                  "Cr",
                  i,
                  j,
                  &tally);
            }
          const size_t row = resize.width * (ten_out ? 2 : 1);
          Untouched(bytes.y, bytes.y_pitch, row, height, "scaled Y padding");
          Untouched(bytes.uv, bytes.uv_pitch, row, height / 2, "scaled UV padding");
        }
      }
    }
  }
}

// One colour over the whole image, both ways, to the codes the standards give.
void Flat(
    const Colorimetry& color,
    bool ten_bit,
    std::array<double, 3> rgb,
    std::array<double, 3> yuv,
    bool exact_back,
    cudaStream_t stream) {
  constexpr int kWidth = 4, kHeight = 4;
  const std::string what = std::string(color.name) + (ten_bit ? ", 10 bits" : ", 8 bits");
  for (const auto siting : kSitings) {
    Pixels pixels{kWidth, kHeight, ten_bit, std::vector<std::array<double, 3>>(kWidth * kHeight, rgb)};
    const auto encoded = RunToYuv(pixels, color, siting, ten_bit, stream);
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x)
        Check(Sample(encoded.y, encoded.y_pitch, x, y, ten_bit) == yuv[0], "a flat colour's luma, " + what);
    for (int j = 0; j < kHeight / 2; ++j)
      for (int i = 0; i < kWidth / 2; ++i)
        Check(
            Sample(encoded.uv, encoded.uv_pitch, i * 2, j, ten_bit) == yuv[1] &&
                Sample(encoded.uv, encoded.uv_pitch, i * 2 + 1, j, ten_bit) == yuv[2],
            "a flat colour's chroma, " + what);
    Planes planes{
        kWidth,
        kHeight,
        ten_bit,
        std::vector<double>(kWidth * kHeight, yuv[0]),
        std::vector<double>(4, yuv[1]),
        std::vector<double>(4, yuv[2])};
    const size_t pitch = kWidth * 4 + 8;
    const auto decoded = RunToRgb(planes, color, siting, ten_bit, pitch, stream);
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x) {
        const auto actual = Unpacked(decoded, pitch, x, y, ten_bit);
        for (int component = 0; component < 3; ++component)
          Check(
              exact_back ? actual[component] == rgb[component]
                         : std::fabs(actual[component] - rgb[component]) <= (ten_bit ? 4 : 1),
              "a flat colour back from 4:2:0, " + what + ": " + std::to_string(actual[component]) + " for " +
                  std::to_string(rgb[component]));
      }
  }
}

// A step in chroma, to results worked out by hand for each siting.
void Sitings(cudaStream_t stream) {
  const Colorimetry full{"BT.709 full", .2126, .0722, true}, limited{"BT.709 limited", .2126, .0722, false};
  // Four luma samples across, all 128, over two chroma samples: Cb 108 then
  // 148, Cr 128. Blue is 128 + 1.8556 (Cb - 128). Centred, the four luma
  // samples sit at chroma positions -1/4, 1/4, 3/4 and 5/4 and take Cb 108,
  // 118, 138 and 148. Co-sited they sit at 0, 1/2, 1 and 3/2 and take 108,
  // 128, 148 and 148.
  Planes planes{4, 2, false, std::vector<double>(8, 128), {108, 148}, {128, 128}};
  const std::array<double, 4> centred{91, 109, 147, 165}, cosited{91, 128, 165, 165};
  for (const auto siting : kSitings) {
    const size_t pitch = 16 + 4;
    const auto bytes = RunToRgb(planes, full, siting, false, pitch, stream);
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 4; ++x)
        Check(
            Unpacked(bytes, pitch, x, y, false)[2] == (siting.horizontal_cosited ? cosited : centred)[x],
            "blue across a step in Cb, " + Name(siting) + ", column " + std::to_string(x));
  }
  // The same step down: two luma samples across and four down, over two
  // chroma samples one above the other.
  planes = Planes{2, 4, false, std::vector<double>(8, 128), {108, 148}, {128, 128}};
  for (const auto siting : kSitings) {
    const size_t pitch = 8 + 4;
    const auto bytes = RunToRgb(planes, full, siting, false, pitch, stream);
    for (int y = 0; y < 4; ++y)
      for (int x = 0; x < 2; ++x)
        Check(
            Unpacked(bytes, pitch, x, y, false)[2] == (siting.vertical_cosited ? cosited : centred)[y],
            "blue down a step in Cb, " + Name(siting) + ", row " + std::to_string(y));
  }
  // Two black pixels then two blue ones, in limited BT.709, where blue's Cb is
  // 240 and black's 128. Centred, the first chroma sample is the mean of the
  // two black pixels and the second of the two blue: 128 and 240. Co-sited,
  // the second sits on the first blue pixel and takes it twice, the blue
  // after it once and the black before it once: 128 + 112 * 3/4 = 212.
  Pixels pixels{4, 2, false, {}};
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 4; ++x)
      pixels.rgb.push_back({0, 0, x < 2 ? 0.0 : 255.0});
  for (const auto siting : kSitings) {
    const auto bytes = RunToYuv(pixels, limited, siting, false, stream);
    Check(Sample(bytes.uv, bytes.uv_pitch, 0, 0, false) == 128, "Cb before a step to blue, " + Name(siting));
    Check(
        Sample(bytes.uv, bytes.uv_pitch, 2, 0, false) == (siting.horizontal_cosited ? 212 : 240),
        "Cb at a step to blue, " + Name(siting));
  }
  // The same step down: two black rows then two blue.
  pixels = Pixels{2, 4, false, {}};
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 2; ++x)
      pixels.rgb.push_back({0, 0, y < 2 ? 0.0 : 255.0});
  for (const auto siting : kSitings) {
    const auto bytes = RunToYuv(pixels, limited, siting, false, stream);
    Check(Sample(bytes.uv, bytes.uv_pitch, 0, 0, false) == 128, "Cb above a step to blue, " + Name(siting));
    Check(
        Sample(bytes.uv, bytes.uv_pitch, 0, 1, false) == (siting.vertical_cosited ? 212 : 240),
        "Cb at a step down to blue, " + Name(siting));
  }
}

// An image wider than a float has digits for, where a place worked out in
// float would lose its quarters. Its last two chroma samples make the step of
// Sitings, and its last four pixels have to come out as the four do there.
void Wide(cudaStream_t stream) {
  constexpr int kWidth = (1 << 23) + 4, kHeight = 2;
  const Colorimetry full{"BT.709 full", .2126, .0722, true};
  const size_t pitch = static_cast<size_t>(kWidth) * 4;
  std::vector<uint8_t> chroma(kWidth);
  for (int sample = 0; sample < kWidth / 2; ++sample) {
    chroma[sample * 2] = 108;
    chroma[sample * 2 + 1] = 128;
  }
  chroma[kWidth - 2] = 148;
  Buffer luma(static_cast<size_t>(kWidth) * kHeight), device_chroma(kWidth), output(pitch * kHeight);
  Fill(luma.data, 128, static_cast<size_t>(kWidth) * kHeight, stream);
  Up(device_chroma.data, chroma.data(), chroma.size(), stream);
  const Planes shape{kWidth, kHeight, false, {}, {}, {}};
  const Image input = Describe(shape, full, luma.data, kWidth, device_chroma.data, kWidth);
  const PackedRgb target{output.data, pitch, kWidth, kHeight, PixelFormat::kRgba8};
  const std::array<double, 4> centred{91, 109, 147, 165}, cosited{91, 128, 165, 165};
  for (const auto siting : kSitings) {
    // Nothing the conversion writes here is nothing, so a pixel left alone shows.
    Fill(output.data, 0, pitch * kHeight, stream);
    Gpu(ConvertYuv420ToRgb(input, siting, target, stream), "4:2:0 to RGB");
    for (int y = 0; y < kHeight; ++y) {
      std::array<uint8_t, 16> last;
      const auto* row = static_cast<const uint8_t*>(output.data) + y * pitch;
      Down(last.data(), row + static_cast<size_t>(kWidth - 4) * 4, last.size(), stream);
      for (int x = 0; x < 4; ++x)
        Check(
            last[x * 4 + 2] == (siting.horizontal_cosited ? cosited : centred)[x],
            "blue across a step in Cb at the end of a wide image, " + Name(siting) + ", column " + std::to_string(x));
    }
  }
}

// Images taller than a grid of the kernels has blocks: 65,535 of sixteen rows
// is 1,048,560 rows, of luma on the way to RGB and of chroma on the way back.
// The step of Sitings is at the bottom, where only a second pass over the
// rows reaches, and the rows on both sides of where the first pass ends have
// to be written too.
void Tall(cudaStream_t stream) {
  constexpr int kWidth = 2, kRows = 16 * 65535 + 18;
  const Colorimetry full{"BT.709 full", .2126, .0722, true}, limited{"BT.709 limited", .2126, .0722, false};
  {
    // To RGB: every chroma row has Cb 108 but the last, which has 148.
    constexpr int kHeight = kRows;
    const size_t pitch = kWidth * 4;
    std::vector<uint8_t> chroma(static_cast<size_t>(kWidth) * (kHeight / 2));
    for (size_t sample = 0; sample < chroma.size() / 2; ++sample) {
      chroma[sample * 2] = 108;
      chroma[sample * 2 + 1] = 128;
    }
    chroma[chroma.size() - 2] = 148;
    Buffer luma(static_cast<size_t>(kWidth) * kHeight), device_chroma(chroma.size()), output(pitch * kHeight);
    Fill(luma.data, 128, static_cast<size_t>(kWidth) * kHeight, stream);
    Up(device_chroma.data, chroma.data(), chroma.size(), stream);
    const Planes shape{kWidth, kHeight, false, {}, {}, {}};
    const Image input = Describe(shape, full, luma.data, kWidth, device_chroma.data, kWidth);
    const PackedRgb target{output.data, pitch, kWidth, kHeight, PixelFormat::kRgba8};
    const std::array<double, 4> centred{91, 109, 147, 165}, cosited{91, 128, 165, 165};
    for (const auto siting : kSitings) {
      Fill(output.data, 0, pitch * kHeight, stream);
      Gpu(ConvertYuv420ToRgb(input, siting, target, stream), "4:2:0 to RGB");
      const auto blue = [&](int y) {
        std::array<uint8_t, 4> pixel;
        Down(pixel.data(), static_cast<const uint8_t*>(output.data) + y * pitch + 4, pixel.size(), stream);
        return pixel[2];
      };
      for (const int y : {0, 16 * 65535 - 1, 16 * 65535})
        Check(blue(y) == 91, "blue down a tall image, " + Name(siting) + ", row " + std::to_string(y));
      for (int row = 0; row < 4; ++row)
        Check(
            blue(kHeight - 4 + row) == (siting.vertical_cosited ? cosited : centred)[row],
            "blue down a step in Cb at the end of a tall image, " + Name(siting) + ", row " + std::to_string(row));
    }
  }
  {
    // To 4:2:0: black but for the last two rows, which are blue.
    constexpr int kHeight = kRows * 2;
    const size_t pitch = kWidth * 4;
    std::vector<uint8_t> pixels(pitch * kHeight);
    for (size_t pixel = 0; pixel < pixels.size() / 4; ++pixel)
      pixels[pixel * 4 + 3] = 255;
    for (size_t pixel = pixels.size() / 4 - 2 * kWidth; pixel < pixels.size() / 4; ++pixel)
      pixels[pixel * 4 + 2] = 255;
    Buffer device_pixels(pixels.size()), luma(static_cast<size_t>(kWidth) * kHeight),
        chroma(static_cast<size_t>(kWidth) * kRows);
    Up(device_pixels.data, pixels.data(), pixels.size(), stream);
    const Image input{device_pixels.data, nullptr, pitch, 0, kWidth, kHeight, PixelFormat::kRgba8};
    const Yuv420 target{
        luma.data, chroma.data, kWidth, kWidth, kWidth, kHeight, PixelFormat::kNv12, Encode(limited, false)};
    for (const auto siting : kSitings) {
      Fill(luma.data, 0, static_cast<size_t>(kWidth) * kHeight, stream);
      Fill(chroma.data, 0, static_cast<size_t>(kWidth) * kRows, stream);
      Gpu(ConvertRgbToYuv420(input, target, siting, stream), "RGB to 4:2:0");
      const auto sample = [&](const Buffer& plane, int row) {
        std::array<uint8_t, 2> samples;
        Down(
            samples.data(),
            static_cast<const uint8_t*>(plane.data) + static_cast<size_t>(row) * kWidth,
            samples.size(),
            stream);
        return samples[0];
      };
      for (const int row : {0, 16 * 65535 - 1, 16 * 65535, kRows - 2}) {
        Check(sample(chroma, row) == 128, "Cb down a tall image, " + Name(siting) + ", row " + std::to_string(row));
        Check(sample(luma, row * 2) == 16, "a flat colour's luma down a tall image, " + Name(siting));
      }
      Check(
          sample(chroma, kRows - 1) == (siting.vertical_cosited ? 212 : 240),
          "Cb at a step down to blue at the end of a tall image, " + Name(siting));
      Check(sample(luma, kHeight - 1) == 32, "a flat colour's luma at the end of a tall image, " + Name(siting));
    }
  }
}

// An encoding that asks for codes its format does not have gets the nearest
// that it has. White with a luma range of 300 over an offset of 16 would be
// 316 of 255, and 1164 of 1023 with a range of 1100 over 64. Red with no
// chroma offset would have a Cb below nothing.
void HeldToRange(cudaStream_t stream) {
  constexpr int kWidth = 4, kHeight = 2;
  const ChromaSiting siting{};
  for (const bool ten_bit : {false, true}) {
    const double top = ten_bit ? 1023 : 255;
    Buffer input(kWidth * 4 * kHeight), luma(kWidth * 2 * kHeight), chroma(kWidth * 2 * kHeight);
    const Image source{input.data, nullptr, kWidth * 4, 0, kWidth, kHeight, PixelFormat::kRgba8};
    Yuv420 target{
        luma.data,
        chroma.data,
        kWidth * 2,
        kWidth * 2,
        kWidth,
        kHeight,
        ten_bit ? PixelFormat::kP010 : PixelFormat::kNv12,
        Encode(kColorimetries[2], ten_bit)};
    const auto encoded = [&](std::array<uint8_t, 4> pixel) {
      std::vector<uint8_t> pixels;
      for (int index = 0; index < kWidth * kHeight; ++index)
        pixels.insert(pixels.end(), pixel.begin(), pixel.end());
      Up(input.data, pixels.data(), pixels.size(), stream);
      Gpu(ConvertRgbToYuv420(source, target, siting, stream), "RGB to 4:2:0");
      YuvBytes bytes{
          std::vector<uint8_t>(kWidth * 2 * kHeight),
          std::vector<uint8_t>(kWidth * 2 * kHeight),
          kWidth * 2,
          kWidth * 2};
      Down(bytes.y.data(), luma.data, bytes.y.size(), stream);
      Down(bytes.uv.data(), chroma.data, bytes.uv.size(), stream);
      return bytes;
    };
    target.color.y_range = ten_bit ? 1100 : 300;
    auto bytes = encoded({255, 255, 255, 255});
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x)
        Check(
            Sample(bytes.y, bytes.y_pitch, x, y, ten_bit) == top,
            std::string("a flat colour's luma above the codes of ") + (ten_bit ? "10 bits" : "8 bits"));
    target.color = Encode(kColorimetries[2], ten_bit);
    target.color.uv_offset = 0;
    bytes = encoded({255, 0, 0, 255});
    for (int i = 0; i < kWidth / 2; ++i)
      Check(
          Sample(bytes.uv, bytes.uv_pitch, i * 2, 0, ten_bit) == 0,
          std::string("a flat colour's Cb below the codes of ") + (ten_bit ? "10 bits" : "8 bits"));
  }
}

// What neither conversion may take.
void Refusals(cudaStream_t stream) {
  constexpr int kWidth = 8, kHeight = 4;
  const Colorimetry color = kColorimetries[2];
  Buffer planes(kWidth * 2 * kHeight * 2), packed(kWidth * 4 * kHeight * 2);
  auto* bytes = static_cast<uint8_t*>(planes.data);
  Planes shape{kWidth, kHeight, false, {}, {}, {}};
  const Image yuv = Describe(shape, color, bytes, kWidth, bytes + kWidth * kHeight, kWidth);
  const PackedRgb rgb{packed.data, kWidth * 4, kWidth, kHeight, PixelFormat::kRgba8};
  const ChromaSiting siting{};
  const auto refused = [&](cudaError_t status, const char* what) {
    Check(status == cudaErrorInvalidValue, std::string(what) + " was not refused as an invalid value");
  };
  Gpu(ConvertYuv420ToRgb(yuv, siting, rgb, stream), "an image that may be converted");
  {
    Image wrong = yuv;
    wrong.format = PixelFormat::kRgba8;
    wrong.pitch0 = kWidth * 4;
    refused(ConvertYuv420ToRgb(wrong, siting, rgb, stream), "RGB given as 4:2:0");
    wrong = yuv;
    wrong.width = kWidth - 1;
    refused(ConvertYuv420ToRgb(wrong, siting, rgb, stream), "4:2:0 of an odd width");
    wrong = yuv;
    wrong.plane1 = nullptr;
    refused(ConvertYuv420ToRgb(wrong, siting, rgb, stream), "4:2:0 with no chroma plane");
    wrong = yuv;
    wrong.r_v = NAN;
    refused(ConvertYuv420ToRgb(wrong, siting, rgb, stream), "a coefficient that is no number");
    PackedRgb target = rgb;
    target.format = PixelFormat::kNv12;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "4:2:0 asked for as RGB");
    target = rgb;
    target.format = PixelFormat::kRgb8;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an RGB format this does not write");
    target = rgb;
    target.width = kWidth - 2;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an output of another width");
    target = rgb;
    target.height = kHeight - 2;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an output of another height");
    target = rgb;
    target.data = nullptr;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an output at no address");
    target = rgb;
    target.pitch = kWidth * 4 - 4;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "rows shorter than their pixels");
    target = rgb;
    target.data = bytes + kWidth * kHeight;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an output that shares bytes with the chroma");
    target.data = bytes;
    refused(ConvertYuv420ToRgb(yuv, siting, target, stream), "an output that shares bytes with the luma");
  }
  const Image source{packed.data, nullptr, kWidth * 4, 0, kWidth, kHeight, PixelFormat::kRgba8};
  const Yuv420 planes_out{
      bytes, bytes + kWidth * kHeight, kWidth, kWidth, kWidth, kHeight, PixelFormat::kNv12, Encode(color, false)};
  Gpu(ConvertRgbToYuv420(source, planes_out, siting, stream), "an image that may be converted");
  {
    refused(ConvertRgbToYuv420(yuv, planes_out, siting, stream), "4:2:0 given as RGB");
    Image wrong = source;
    wrong.format = PixelFormat::kRgb8;
    refused(ConvertRgbToYuv420(wrong, planes_out, siting, stream), "an RGB format this does not read");
    wrong = source;
    wrong.width = kWidth - 1;
    Yuv420 target = planes_out;
    target.width = kWidth - 1;
    refused(ConvertRgbToYuv420(wrong, target, siting, stream), "an odd width");
    wrong = source;
    wrong.height = kHeight - 1;
    target = planes_out;
    target.height = kHeight - 1;
    refused(ConvertRgbToYuv420(wrong, target, siting, stream), "an odd height");
    target = planes_out;
    target.width = kWidth - 2;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "an output of another width");
    target = planes_out;
    target.format = PixelFormat::kRgba8;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "RGB asked for as 4:2:0");
    // The same in rows long enough for packed RGB, which makes it an image of
    // that format, with room for both planes side by side.
    Buffer wide(kWidth * 4 * kHeight * 2);
    target.y = wide.data;
    target.uv = static_cast<uint8_t*>(wide.data) + kWidth * 4 * kHeight;
    target.y_pitch = target.uv_pitch = kWidth * 4;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "RGB asked for as 4:2:0, in rows long enough for it");
    target = planes_out;
    target.uv = nullptr;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "an output with no chroma plane");
    target = planes_out;
    target.color.kr = 0;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "a matrix with no red");
    target = planes_out;
    target.color.kb = 1 - target.color.kr;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "a matrix with no green");
    target = planes_out;
    target.color.y_range = 0;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "a luma range of nothing");
    target = planes_out;
    target.color.uv_range = -224;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "a chroma range below nothing");
    target = planes_out;
    target.color.uv_offset = NAN;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "an offset that is no number");
    target = planes_out;
    target.uv = bytes + kWidth;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "chroma that shares bytes with luma");
    target = planes_out;
    target.y = packed.data;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "luma that shares bytes with the input");
    target = planes_out;
    target.uv = static_cast<uint8_t*>(packed.data) + kWidth * 4;
    refused(ConvertRgbToYuv420(source, target, siting, stream), "chroma that shares bytes with the input");
  }
  Gpu(cudaStreamSynchronize(stream), "synchronize");
}

} // namespace

int main() {
  Stream stream;
  AgainstTheReference(stream.value);
  SinkResize(stream.value);
  const Colorimetry bt709{"BT.709 limited", .2126, .0722, false}, bt709_full{"BT.709 full", .2126, .0722, true};
  // White, black and a grey, which every matrix puts on the same codes, and
  // BT.709's three primaries as the standard's tables have them.
  for (const auto& color : kColorimetries) {
    if (color.full) {
      Flat(color, false, {255, 255, 255}, {255, 128, 128}, true, stream.value);
      Flat(color, false, {0, 0, 0}, {0, 128, 128}, true, stream.value);
      Flat(color, true, {1023, 1023, 1023}, {1023, 512, 512}, true, stream.value);
    } else {
      Flat(color, false, {255, 255, 255}, {235, 128, 128}, true, stream.value);
      Flat(color, false, {0, 0, 0}, {16, 128, 128}, true, stream.value);
      Flat(color, true, {1023, 1023, 1023}, {940, 512, 512}, true, stream.value);
      Flat(color, true, {0, 0, 0}, {64, 512, 512}, true, stream.value);
    }
  }
  Flat(bt709, false, {255, 0, 0}, {63, 102, 240}, false, stream.value);
  Flat(bt709, false, {0, 255, 0}, {173, 42, 26}, false, stream.value);
  Flat(bt709, false, {0, 0, 255}, {32, 240, 118}, false, stream.value);
  Flat(bt709, true, {1023, 0, 0}, {250, 409, 960}, false, stream.value);
  Flat(bt709, true, {0, 1023, 0}, {691, 167, 105}, false, stream.value);
  Flat(bt709, true, {0, 0, 1023}, {127, 960, 471}, false, stream.value);
  Flat(bt709_full, false, {128, 128, 128}, {128, 128, 128}, true, stream.value);
  // Two greys that come back as they went only if codes are rounded to the
  // nearest: 125 of luma is 126.92 of 255, and 503 is 512.67 of 1023.
  Flat(bt709, false, {127, 127, 127}, {125, 128, 128}, true, stream.value);
  Flat(bt709, true, {513, 513, 513}, {503, 512, 512}, true, stream.value);
  // And one high enough to show ten bits taken for 1024 codes: 900 of luma is
  // 976.29 of 1023.
  Flat(bt709, true, {976, 976, 976}, {900, 512, 512}, true, stream.value);
  HeldToRange(stream.value);
  Sitings(stream.value);
  Wide(stream.value);
  Tall(stream.value);
  Refusals(stream.value);
  return 0;
}
