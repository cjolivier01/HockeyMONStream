#include "hstream/src/libs/gpu/Resample.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#if !defined(HSTREAM_USE_HIP)
#include <npp.h>
#endif

// The two kernels against the same arithmetic done on the host, byte for
// byte: over many shapes, and then for results worked out by hand, which hold
// the kernels and the host's arithmetic together to what the functions are
// said to do. A build that has NPP runs NPP on the same inputs as well and
// holds the kernels to it.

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
  Buffer(Buffer&& other) noexcept : data(other.data) {
    other.data = nullptr;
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

// Every transfer goes through the stream the kernels run on, so that each is
// in its place among them: an upload from ordinary host memory on another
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

// A kernel was taken and has run: its launch succeeded, and so did the stream
// with it on. A kernel that reads or writes where it may not fails here,
// under its own name, and not at whatever transfer comes next.
void Ran(cudaError_t status, const char* what, cudaStream_t stream) {
  Gpu(status, what);
  Gpu(cudaStreamSynchronize(stream), what);
}

// What every byte of an output holds before a call. What a call has no
// business writing still holds it afterwards.
constexpr uint8_t kBeside = 0xA5;

// An image of four bytes a pixel, on the host and on the GPU, with rows longer
// than their pixels need.
struct Picture {
  int width, height;
  size_t pitch;
  std::vector<uint8_t> host;
  Buffer device;
  Picture(int width, int height, size_t beside)
      : width(width),
        height(height),
        pitch(static_cast<size_t>(width) * 4 + beside),
        host(pitch * height, kBeside),
        device(host.size()) {}
  uint8_t* At(int x, int y) {
    return &host[static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4];
  }
  const uint8_t* At(int x, int y) const {
    return &host[static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4];
  }
  void Upload(cudaStream_t stream) const {
    Up(device.data, host.data(), host.size(), stream);
  }
  Image Input() const {
    return Image{device.data, nullptr, pitch, 0, width, height, PixelFormat::kRgba8};
  }
  PackedRgb Output() const {
    return PackedRgb{device.data, pitch, width, height, PixelFormat::kRgba8};
  }
};

uint32_t Mixed(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

// Noise in all four channels: neighbours that differ by anything, so that a
// place a thousandth of a sample off shows in the codes.
void Noise(Picture& picture, uint32_t seed) {
  for (int y = 0; y < picture.height; ++y)
    for (int x = 0; x < picture.width; ++x) {
      const uint32_t value =
          Mixed(static_cast<uint32_t>(x) * 0x9E3779B1U + static_cast<uint32_t>(y) * 0x85EBCA77U + seed);
      std::memcpy(picture.At(x, y), &value, 4);
    }
}

// A picture with the same code in all four channels of a pixel, from rows of
// codes.
Picture Gray(const std::vector<std::vector<int>>& rows, size_t beside) {
  Picture picture(static_cast<int>(rows[0].size()), static_cast<int>(rows.size()), beside);
  for (int y = 0; y < picture.height; ++y)
    for (int x = 0; x < picture.width; ++x)
      std::memset(picture.At(x, y), rows[y][x], 4);
  return picture;
}

// ---- The same arithmetic on the host --------------------------------------
//
// Single precision, with std::fmaf where the kernels have fmaf and nowhere
// else, so that it is the same operations in the same order.

struct Taps {
  int first, second;
  float weight;
};
Taps Around(float place, int first, int last) {
  const float whole = std::floor(place);
  const int at = first + static_cast<int>(whole);
  return {at, std::min(at + 1, last), place - whole};
}
void Sample(const Picture& source, Taps across, Taps down, uint8_t* pixel) {
  const float x = across.weight, y = down.weight;
  for (int channel = 0; channel < 4; ++channel) {
    const float a = source.At(across.first, down.first)[channel], b = source.At(across.second, down.first)[channel];
    const float c = source.At(across.first, down.second)[channel], d = source.At(across.second, down.second)[channel];
    const float upper = std::fmaf(a, 1 - x, b * x), lower = std::fmaf(c, 1 - x, d * x);
    pixel[channel] = static_cast<uint8_t>(std::fmaf(upper, 1 - y, lower * y) + .5f);
  }
}
// The samples around the place of destination sample `at`, or none where the
// place is, as a float, past the source rectangle.
bool ResizeTaps(int at, int image, int first, int size, int target, Taps* taps) {
  const float scale = static_cast<float>(size) / static_cast<float>(target);
  const float offset = .5f * scale - .5f;
  const float place = std::max(std::fmaf(static_cast<float>(at), scale, offset), 0.f);
  if (!(place < static_cast<float>(size)))
    return false;
  *taps = Around(place, first, image - 1);
  return true;
}

// The bytes a resize leaves in a buffer of the target's shape that held
// kBeside everywhere.
std::vector<uint8_t> ResizedOnTheHost(const Picture& source, Rect from, const Picture& target, Rect to) {
  std::vector<uint8_t> bytes(target.host.size(), kBeside);
  Taps across, down;
  for (int y = 0; y < to.height; ++y) {
    if (!ResizeTaps(y, source.height, from.y, from.height, to.height, &down))
      continue;
    for (int x = 0; x < to.width; ++x)
      if (ResizeTaps(x, source.width, from.x, from.width, to.width, &across))
        Sample(
            source,
            across,
            down,
            &bytes[static_cast<size_t>(to.y + y) * target.pitch + static_cast<size_t>(to.x + x) * 4]);
  }
  return bytes;
}

std::vector<uint8_t> WarpedOnTheHost(const Picture& source, const double matrix[2][3], const Picture& target) {
  std::vector<uint8_t> bytes(target.host.size(), kBeside);
  const float a = static_cast<float>(matrix[0][0]), b = static_cast<float>(matrix[0][1]);
  const float c = static_cast<float>(matrix[0][2]), d = static_cast<float>(matrix[1][0]);
  const float e = static_cast<float>(matrix[1][1]), f = static_cast<float>(matrix[1][2]);
  const float right = static_cast<float>(source.width - 1), bottom = static_cast<float>(source.height - 1);
  for (int y = 0; y < source.height; ++y)
    for (int x = 0; x < source.width; ++x) {
      const float across = std::fmaf(a, static_cast<float>(x), b * static_cast<float>(y)) + c;
      const float down = std::fmaf(d, static_cast<float>(x), e * static_cast<float>(y)) + f;
      if (across >= 0 && across <= right && down >= 0 && down <= bottom)
        Sample(
            source,
            Around(across, 0, source.width - 1),
            Around(down, 0, source.height - 1),
            &bytes[static_cast<size_t>(y) * target.pitch + static_cast<size_t>(x) * 4]);
    }
  return bytes;
}

std::vector<uint8_t> Downloaded(const Picture& target, cudaStream_t stream) {
  std::vector<uint8_t> bytes(target.host.size());
  Down(bytes.data(), target.device.data, bytes.size(), stream);
  return bytes;
}
// Where a byte of a buffer of the target's shape is.
std::string Where(const Picture& target, size_t byte) {
  const size_t y = byte / target.pitch, in_row = byte % target.pitch;
  if (in_row >= static_cast<size_t>(target.width) * 4)
    return "row " + std::to_string(y) + ", byte " + std::to_string(in_row) + ", beside the pixels";
  return "pixel " + std::to_string(in_row / 4) + "," + std::to_string(y) + " channel " + std::to_string(in_row % 4);
}

// ---- NPP, where there is one ----------------------------------------------

// How far the kernels' codes are from NPP's, over everything compared.
struct Against {
  long long codes = 0, differing = 0, over_one = 0, over_two = 0;
};

#if !defined(HSTREAM_USE_HIP)
NppStreamContext Context(cudaStream_t stream) {
  NppStreamContext context;
  std::memset(&context, 0, sizeof(context));
  cudaDeviceProp properties;
  Gpu(cudaGetDevice(&context.nCudaDeviceId), "device");
  Gpu(cudaGetDeviceProperties(&properties, context.nCudaDeviceId), "device");
  Gpu(cudaDeviceGetAttribute(
          &context.nCudaDevAttrComputeCapabilityMajor, cudaDevAttrComputeCapabilityMajor, context.nCudaDeviceId),
      "device");
  Gpu(cudaDeviceGetAttribute(
          &context.nCudaDevAttrComputeCapabilityMinor, cudaDevAttrComputeCapabilityMinor, context.nCudaDeviceId),
      "device");
  Gpu(cudaStreamGetFlags(stream, &context.nStreamFlags), "stream");
  context.hStream = stream;
  context.nMultiProcessorCount = properties.multiProcessorCount;
  context.nMaxThreadsPerMultiProcessor = properties.maxThreadsPerMultiProcessor;
  context.nMaxThreadsPerBlock = properties.maxThreadsPerBlock;
  context.nSharedMemPerBlock = properties.sharedMemPerBlock;
  return context;
}

std::vector<uint8_t> ResizedByNpp(
    const Picture& source,
    Rect from,
    const Picture& target,
    Rect to,
    cudaStream_t stream) {
  Fill(target.device.data, kBeside, target.host.size(), stream);
  const NppStatus status = nppiResize_8u_C4R_Ctx(
      static_cast<const Npp8u*>(source.device.data),
      static_cast<int>(source.pitch),
      NppiSize{source.width, source.height},
      NppiRect{from.x, from.y, from.width, from.height},
      static_cast<Npp8u*>(target.device.data),
      static_cast<int>(target.pitch),
      NppiSize{target.width, target.height},
      NppiRect{to.x, to.y, to.width, to.height},
      NPPI_INTER_LINEAR,
      Context(stream));
  Check(status >= NPP_SUCCESS, "NPP's resize answered " + std::to_string(status));
  return Downloaded(target, stream);
}
std::vector<uint8_t> WarpedByNpp(
    const Picture& source,
    const double matrix[2][3],
    const Picture& target,
    cudaStream_t stream) {
  Fill(target.device.data, kBeside, target.host.size(), stream);
  const NppiRect whole{0, 0, source.width, source.height};
  const NppStatus status = nppiWarpAffineBack_8u_C4R_Ctx(
      static_cast<const Npp8u*>(source.device.data),
      NppiSize{source.width, source.height},
      static_cast<int>(source.pitch),
      whole,
      static_cast<Npp8u*>(target.device.data),
      static_cast<int>(target.pitch),
      whole,
      matrix,
      NPPI_INTER_LINEAR,
      Context(stream));
  Check(status >= NPP_SUCCESS, "NPP's back-warp answered " + std::to_string(status));
  return Downloaded(target, stream);
}

// Every byte of the pixels counts, those neither wrote included; the bytes
// beside the pixels have to be as they were.
void Compare(
    const std::vector<uint8_t>& kernel,
    const std::vector<uint8_t>& npp,
    const Picture& target,
    const std::string& what,
    Against* against) {
  for (size_t byte = 0; byte < kernel.size(); ++byte) {
    if (byte % target.pitch >= static_cast<size_t>(target.width) * 4) {
      Check(npp[byte] == kBeside, what + ": NPP wrote " + Where(target, byte));
      continue;
    }
    const int difference = std::abs(static_cast<int>(kernel[byte]) - static_cast<int>(npp[byte]));
    ++against->codes;
    against->differing += difference != 0;
    against->over_one += difference > 1;
    against->over_two += difference > 2;
  }
}

// NPP places the samples of a resize as the kernel does from version 13.2.
// Before that it took sample i from i * s where it reduces. Which of the two
// this NPP does is read off a reduction to a half, where the first gives the
// mean of four and the second the first of the four.
bool NppResizesAsTheKernel(cudaStream_t stream) {
  const Picture source = Gray({{10, 30, 50, 90}, {20, 40, 60, 102}}, 12);
  const Picture target(2, 1, 20);
  source.Upload(stream);
  const auto bytes = ResizedByNpp(source, {0, 0, 4, 2}, target, {0, 0, 2, 1}, stream);
  const int first = bytes[0], second = bytes[4];
  Check(
      (first == 25 && second == 76) || (first == 10 && second == 50),
      "NPP reduces to a half by a rule this test does not know: " + std::to_string(first) + " and " +
          std::to_string(second));
  return first == 25;
}

// Every result of the kernels below is compared with NPP's for the same call:
// each back-warp, and each resize where this NPP places the samples as the
// kernel does.
bool g_npp_resizes_as_the_kernel = false;
Against g_resizes_against_npp, g_warps_against_npp;
#endif

// ---- The kernels ----------------------------------------------------------

std::vector<uint8_t> Resized(const Picture& source, Rect from, const Picture& target, Rect to, cudaStream_t stream) {
  Fill(target.device.data, kBeside, target.host.size(), stream);
  Ran(ResizeBilinear(source.Input(), from, target.Output(), to, stream), "the resize", stream);
  auto bytes = Downloaded(target, stream);
#if !defined(HSTREAM_USE_HIP)
  if (g_npp_resizes_as_the_kernel)
    Compare(bytes, ResizedByNpp(source, from, target, to, stream), target, "a resize", &g_resizes_against_npp);
#endif
  return bytes;
}
std::vector<uint8_t> Warped(
    const Picture& source,
    const double matrix[2][3],
    const Picture& target,
    cudaStream_t stream) {
  Fill(target.device.data, kBeside, target.host.size(), stream);
  Ran(WarpAffineBack(source.Input(), matrix, target.Output(), stream), "the back-warp", stream);
  auto bytes = Downloaded(target, stream);
#if !defined(HSTREAM_USE_HIP)
  Compare(bytes, WarpedByNpp(source, matrix, target, stream), target, "a back-warp", &g_warps_against_npp);
#endif
  return bytes;
}

void Same(
    const std::vector<uint8_t>& expected,
    const std::vector<uint8_t>& actual,
    const Picture& target,
    const std::string& what) {
  if (expected == actual)
    return;
  size_t first = 0, differing = 0;
  for (size_t byte = expected.size(); byte-- > 0;)
    if (expected[byte] != actual[byte]) {
      first = byte;
      ++differing;
    }
  Check(
      false,
      what + ": " + std::to_string(differing) + " bytes are not as on the host, the first at " + Where(target, first) +
          ": " + std::to_string(actual[first]) + " for " + std::to_string(expected[first]));
}

// One code of a result worked out by hand.
void Code(
    const std::vector<uint8_t>& bytes,
    const Picture& target,
    int x,
    int y,
    int channel,
    int expected,
    const std::string& what) {
  const int actual = bytes[static_cast<size_t>(y) * target.pitch + static_cast<size_t>(x) * 4 + channel];
  Check(
      actual == expected,
      what + ": pixel " + std::to_string(x) + "," + std::to_string(y) + " channel " + std::to_string(channel) + " is " +
          std::to_string(actual) + " for " + std::to_string(expected));
}
// A pixel whose four channels all hold one code.
void Pixel(
    const std::vector<uint8_t>& bytes,
    const Picture& target,
    int x,
    int y,
    int expected,
    const std::string& what) {
  for (int channel = 0; channel < 4; ++channel)
    Code(bytes, target, x, y, channel, expected, what);
}
// Rows of pixels of one code each, and everything beside them left alone.
void Rows(
    const std::vector<uint8_t>& bytes,
    const Picture& target,
    const std::vector<std::vector<int>>& rows,
    const std::string& what) {
  for (int y = 0; y < target.height; ++y) {
    for (int x = 0; x < target.width; ++x)
      Pixel(bytes, target, x, y, rows[y][x], what);
    for (size_t byte = static_cast<size_t>(target.width) * 4; byte < target.pitch; ++byte)
      Check(bytes[y * target.pitch + byte] == kBeside, what + ": a byte beside the pixels of row " + std::to_string(y));
  }
}

// The matrix the stitcher makes for a rotation about the middle of an image.
struct Matrix {
  double m[2][3];
};
Matrix Rotation(double degrees, int width, int height) {
  const double radians = -degrees * M_PI / 180.0;
  const double cos_angle = std::cos(radians), sin_angle = std::sin(radians);
  const double cx = (static_cast<double>(width) - 1.0) / 2.0, cy = (static_cast<double>(height) - 1.0) / 2.0;
  return {{
      {cos_angle, sin_angle, (1.0 - cos_angle) * cx - sin_angle * cy},
      {-sin_angle, cos_angle, sin_angle * cx + (1.0 - cos_angle) * cy},
  }};
}

// ---- Many shapes, against the host and against NPP ------------------------

// What was compared with the host, and a checksum of the bytes the kernels
// gave: the same on every host and GPU if they all give the same bytes.
struct Totals {
  int shapes = 0;
  long long codes = 0;
  uint64_t sum = 1469598103934665603ULL;
  void Add(const std::vector<uint8_t>& bytes, long long written) {
    ++shapes;
    codes += written;
    for (const uint8_t byte : bytes)
      sum = (sum ^ byte) * 1099511628211ULL;
  }
};

void ResizeShape(
    const std::string& what,
    int width,
    int height,
    Rect from,
    int target_width,
    int target_height,
    Rect to,
    cudaStream_t stream,
    Totals* totals) {
  Picture source(width, height, 12);
  const Picture target(target_width, target_height, 20);
  Noise(source, 1000 + totals->shapes);
  source.Upload(stream);
  const auto actual = Resized(source, from, target, to, stream);
  Same(ResizedOnTheHost(source, from, target, to), actual, target, "resize, " + what);
  totals->Add(actual, static_cast<long long>(to.width) * to.height * 4);
}
void Resize(
    const std::string& what,
    int width,
    int height,
    int target_width,
    int target_height,
    cudaStream_t stream,
    Totals* totals) {
  ResizeShape(
      what,
      width,
      height,
      {0, 0, width, height},
      target_width,
      target_height,
      {0, 0, target_width, target_height},
      stream,
      totals);
}

void WarpShape(
    const std::string& what,
    int width,
    int height,
    const Matrix& matrix,
    cudaStream_t stream,
    Totals* totals) {
  Picture source(width, height, 12);
  const Picture target(width, height, 20);
  Noise(source, 2000 + totals->shapes);
  source.Upload(stream);
  const auto actual = Warped(source, matrix.m, target, stream);
  Same(WarpedOnTheHost(source, matrix.m, target), actual, target, "back-warp, " + what);
  totals->Add(actual, static_cast<long long>(width) * height * 4);
}

void Shapes(cudaStream_t stream) {
  Totals resizes, warps;

  // Each shape is several blocks of the kernels each way, with the last one
  // partial, or is one of the small and odd shapes the rules have cases for.
  Resize("to the same size", 70, 38, 70, 38, stream, &resizes);
  Resize("to a half", 70, 38, 35, 19, stream, &resizes);
  Resize("down by an odd ratio", 70, 38, 47, 29, stream, &resizes);
  Resize("up by an odd ratio", 70, 38, 111, 59, stream, &resizes);
  Resize("across only", 70, 38, 47, 38, stream, &resizes);
  Resize("down only", 70, 38, 70, 61, stream, &resizes);
  Resize("to one pixel", 70, 38, 1, 1, stream, &resizes);
  Resize("to one row", 70, 38, 33, 1, stream, &resizes);
  Resize("to one column", 70, 38, 1, 29, stream, &resizes);
  Resize("from two by two", 2, 2, 17, 9, stream, &resizes);
  Resize("steeply down", 4096, 38, 7, 38, stream, &resizes);
  Resize("steeply up", 7, 38, 4096, 38, stream, &resizes);
  ResizeShape("rectangles", 70, 38, {9, 5, 50, 28}, 64, 40, {3, 2, 37, 31}, stream, &resizes);
  ResizeShape("rectangles, up", 70, 38, {9, 5, 20, 11}, 164, 140, {3, 2, 137, 131}, stream, &resizes);
  ResizeShape("a rectangle at the image's end", 70, 38, {50, 27, 20, 11}, 64, 40, {27, 9, 37, 31}, stream, &resizes);
  ResizeShape("two by two of many", 70, 38, {31, 17, 2, 2}, 17, 9, {0, 0, 17, 9}, stream, &resizes);
  ResizeShape("the last two by two", 70, 38, {68, 36, 2, 2}, 17, 9, {0, 0, 17, 9}, stream, &resizes);
  // Sizes at which the place of one column, and of two rows, falls almost
  // half-way between two floats, so that how the offset is formed decides it.
  Resize("a near tie across", 1001, 4, 2999, 300, stream, &resizes);
  Resize("near ties down", 4, 703, 300, 1687, stream, &resizes);
  // The sizes of the display copy and of a canvas.
  Resize("a display copy at a half", 3840, 2160, 1920, 1080, stream, &resizes);
  Resize("a display copy at three quarters", 3841, 2161, 2880, 1620, stream, &resizes);
  Resize("up to an odd size", 1920, 1080, 2999, 1687, stream, &resizes);
  ResizeShape(
      "rectangles of a canvas",
      8192,
      2304,
      {1000, 200, 5001, 1503},
      1920,
      1080,
      {100, 50, 1601, 907},
      stream,
      &resizes);
  // So wide that places have no fractions, and that the last one is past the
  // image as a float.
  Resize("the widest", 16271641, 2, 16642186, 1, stream, &resizes);

  for (const double degrees : {1.7, -0.6, 7.3, 0.01, 45.0, 90.0, 180.0, -90.0, 33.3})
    WarpShape("a turn by " + std::to_string(degrees), 70, 38, Rotation(degrees, 70, 38), stream, &warps);
  for (const double shift : {.25, .5, .75, -.25, -.5, 1.0, 2.5}) {
    WarpShape("a shift across by " + std::to_string(shift), 37, 21, {{{1, 0, shift}, {0, 1, 0}}}, stream, &warps);
    WarpShape("a shift down by " + std::to_string(shift), 37, 21, {{{1, 0, 0}, {0, 1, shift}}}, stream, &warps);
  }
  WarpShape("as it is", 37, 21, {{{1, 0, 0}, {0, 1, 0}}}, stream, &warps);
  WarpShape("to a half", 37, 21, {{{.5, 0, 0}, {0, .5, 0}}}, stream, &warps);
  WarpShape("to twice", 37, 21, {{{2, 0, 0}, {0, 2, 0}}}, stream, &warps);
  WarpShape("turned over", 37, 21, {{{-1, 0, 36}, {0, -1, 20}}}, stream, &warps);
  WarpShape("a shear", 37, 21, {{{0.83, 0.11, 3.7}, {-0.07, 1.21, -1.3}}}, stream, &warps);
  WarpShape("two by two", 2, 2, {{{1, 0, .5}, {0, 1, .25}}}, stream, &warps);
  WarpShape("everything outside", 37, 21, {{{1, 0, 100}, {0, 1, 0}}}, stream, &warps);
  WarpShape(
      "a coefficient that is no number",
      37,
      21,
      {{{std::numeric_limits<double>::quiet_NaN(), 0, 0}, {0, 1, 0}}},
      stream,
      &warps);
  WarpShape("a coefficient past any float", 37, 21, {{{1, 0, 1e300}, {0, 1, 0}}}, stream, &warps);
  // The stitcher's: a canvas turned by a little, and turned over.
  WarpShape("so wide that places have no fractions", 8388616, 2, {{{1, 0, .5}, {0, 1, 0}}}, stream, &warps);
  WarpShape("a canvas turned by 1.7", 8192, 2304, Rotation(1.7, 8192, 2304), stream, &warps);
  WarpShape("a canvas turned by -0.6", 8192, 2304, Rotation(-0.6, 8192, 2304), stream, &warps);
  WarpShape("a canvas turned over", 8192, 2304, Rotation(180, 8192, 2304), stream, &warps);
  WarpShape("a picture turned by 2.3", 3840, 2160, Rotation(2.3, 3840, 2160), stream, &warps);
  WarpShape("a picture sheared", 3840, 2160, {{{0.83, 0.11, 13.7}, {-0.07, 1.21, -5.3}}}, stream, &warps);

  std::cout << "resize: " << resizes.shapes << " shapes, " << resizes.codes
            << " codes, all as on the host; checksum of the bytes " << std::hex << resizes.sum << std::dec << "\n";
  std::cout << "back-warp: " << warps.shapes << " shapes, " << warps.codes
            << " codes, all as on the host; checksum of the bytes " << std::hex << warps.sum << std::dec << "\n";
}

// ---- Results worked out by hand -------------------------------------------

void ResizeByHand(cudaStream_t stream) {
  {
    // To a half: sample i is taken from 2 i + 1/2, half-way between two
    // samples, and likewise down, so each code is the mean of four. 100 / 4 is
    // 25, and 302 / 4 is 75.5, which goes up.
    const Picture source = Gray({{10, 30, 50, 90}, {20, 40, 60, 102}}, 12);
    const Picture target(2, 1, 20);
    source.Upload(stream);
    Rows(Resized(source, {0, 0, 4, 2}, target, {0, 0, 2, 1}, stream), target, {{25, 76}}, "a resize to a half");
  }
  {
    // To the same size the scale is 1 and the offset 0: every sample is its
    // own place, and the picture is copied. Each channel has its own noise,
    // so a channel taken for another shows.
    Picture source(5, 3, 12);
    const Picture target(5, 3, 20);
    Noise(source, 7);
    source.Upload(stream);
    const auto bytes = Resized(source, {0, 0, 5, 3}, target, {0, 0, 5, 3}, stream);
    for (int y = 0; y < 3; ++y)
      for (int x = 0; x < 5; ++x)
        for (int channel = 0; channel < 4; ++channel)
          Code(bytes, target, x, y, channel, source.At(x, y)[channel], "a resize to the same size");
  }
  {
    // To twice across: the scale is 1/2 and the offset -1/4, so the places are
    // -1/4, 1/4, 3/4 and 5/4. The first is before the image and stays on its
    // first sample; the last is past its last sample and stays on that. The
    // two between are a quarter and three quarters of the way from 0 to 100.
    const Picture source = Gray({{0, 100}, {0, 100}}, 12);
    const Picture target(4, 2, 20);
    source.Upload(stream);
    Rows(
        Resized(source, {0, 0, 2, 2}, target, {0, 0, 4, 2}, stream),
        target,
        {{0, 25, 75, 100}, {0, 25, 75, 100}},
        "a resize to twice across");
  }
  {
    // The same from the first two columns of three. The last place, 5/4, is
    // past the rectangle's last sample and on the image still, so it is a
    // quarter of the way from 20 to the 200 beyond the rectangle: 65. The
    // others: 10; 12.5, which goes up to 13; 17.5, which goes up to 18.
    const Picture source = Gray({{10, 20, 200}, {10, 20, 200}}, 12);
    const Picture target(4, 2, 20);
    source.Upload(stream);
    Rows(
        Resized(source, {0, 0, 2, 2}, target, {0, 0, 4, 2}, stream),
        target,
        {{10, 13, 18, 65}, {10, 13, 18, 65}},
        "a resize of a rectangle with more of the image after it");
    // And from the last two columns of three: the first place, -1/4, stays on
    // the rectangle's first sample and takes nothing from the 200 before it,
    // and the last, 5/4, is past the image and stays on its last sample.
    const Picture before = Gray({{200, 10, 20}, {200, 10, 20}}, 12);
    before.Upload(stream);
    Rows(
        Resized(before, {1, 0, 2, 2}, target, {0, 0, 4, 2}, stream),
        target,
        {{10, 13, 18, 20}, {10, 13, 18, 20}},
        "a resize of a rectangle with more of the image before it");
  }
  {
    // A destination rectangle inside its image: only it is written. The mean
    // of four again, into the pixel at 1,1 of three by three.
    const Picture source = Gray({{10, 30}, {20, 40}}, 12);
    const Picture target(3, 3, 20);
    source.Upload(stream);
    const auto bytes = Resized(source, {0, 0, 2, 2}, target, {1, 1, 1, 1}, stream);
    for (size_t byte = 0; byte < bytes.size(); ++byte) {
      const bool written = byte / target.pitch == 1 && byte % target.pitch >= 4 && byte % target.pitch < 8;
      Check(
          bytes[byte] == (written ? 25 : kBeside),
          "a resize into a rectangle of one pixel: " + Where(target, byte) + " is " + std::to_string(bytes[byte]));
    }
  }
  {
    // 1001 columns to 2999. The scale is the float nearest 1001 / 2999, the
    // offset the float nearest half of it less a half, and the place of
    // column 2568 the float nearest 2568 times the one plus the other: 856
    // and 207/256. Formed as (2568 + 1/2) times the scale less a half it would
    // be one float further, 856 and 13249/16384. Across a step from 0 to 81
    // between columns 856 and 857 the first gives 81 * 207 / 256 = 65.496,
    // which is 65, and the second 65.501, which is 66; across a step to 243,
    // 196.488 and 196.503, which are 196 and 197. NPP gives 65 and 196.
    for (const auto& [step, code] : {std::pair{81, 65}, std::pair{243, 196}}) {
      Picture source(1001, 2, 12);
      const Picture target(2999, 2, 20);
      for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 1001; ++x)
          std::memset(source.At(x, y), x <= 856 ? 0 : step, 4);
      source.Upload(stream);
      const auto bytes = Resized(source, {0, 0, 1001, 2}, target, {0, 0, 2999, 2}, stream);
      for (int y = 0; y < 2; ++y)
        Pixel(
            bytes, target, 2568, y, code, "a resize of 1001 columns to 2999, across a step to " + std::to_string(step));
    }
  }
}

void WarpByHand(cudaStream_t stream) {
  const double as_it_is[2][3] = {{1, 0, 0}, {0, 1, 0}};
  {
    // As it is: every place is its own pixel, the first and the last of each
    // direction included, and the picture is copied.
    Picture source(5, 3, 12);
    const Picture target(5, 3, 20);
    Noise(source, 9);
    source.Upload(stream);
    const auto bytes = Warped(source, as_it_is, target, stream);
    for (int y = 0; y < 3; ++y)
      for (int x = 0; x < 5; ++x)
        for (int channel = 0; channel < 4; ++channel)
          Code(bytes, target, x, y, channel, source.At(x, y)[channel], "a back-warp of a picture as it is");
  }
  {
    // A quarter of a pixel across: pixel x is a quarter of the way from x to
    // x + 1. The last place is past the last sample, and that pixel is left.
    // 25.25 is 25; 85.75 is 86; 80.
    const Picture source = Gray({{0, 101, 40, 200}, {0, 101, 40, 200}}, 12);
    const Picture target(4, 2, 20);
    source.Upload(stream);
    const double quarter[2][3] = {{1, 0, .25}, {0, 1, 0}};
    const std::vector<int> row{25, 86, 80, kBeside};
    Rows(Warped(source, quarter, target, stream), target, {row, row}, "a back-warp a quarter of a pixel across");
    // Half a pixel: 50.5 goes up to 51; 70.5 to 71; 120.
    const double half[2][3] = {{1, 0, .5}, {0, 1, 0}};
    const std::vector<int> halves{51, 71, 120, kBeside};
    Rows(Warped(source, half, target, stream), target, {halves, halves}, "a back-warp half a pixel across");
    // A quarter the other way: the first place is before the first sample.
    // 75.75 is 76; 55.25 is 55; 160.
    const double back[2][3] = {{1, 0, -.25}, {0, 1, 0}};
    const std::vector<int> backs{kBeside, 76, 55, 160};
    Rows(Warped(source, back, target, stream), target, {backs, backs}, "a back-warp a quarter of a pixel back");
    // A quarter down: the last row is left, and the first is all of the one
    // row there is to mix, since both rows are alike.
    const double down[2][3] = {{1, 0, 0}, {0, 1, .25}};
    const std::vector<int> kept{0, 101, 40, 200}, left(4, kBeside);
    Rows(Warped(source, down, target, stream), target, {kept, left}, "a back-warp a quarter of a pixel down");
  }
  {
    // A place is a float. The last column of twelve is at 11, where floats
    // are 0.00000095 apart: 11 and 0.0000004 is 11 and on the image, 11 and
    // 0.0000006 is the next float and off it. A place before 0 by anything is
    // off it.
    Picture source(12, 2, 12);
    const Picture target(12, 2, 20);
    Noise(source, 10);
    source.Upload(stream);
    const auto shifted = [&](double shift) {
      const double matrix[2][3] = {{1, 0, shift}, {0, 1, 0}};
      return Warped(source, matrix, target, stream);
    };
    const auto on = shifted(4e-7), off = shifted(6e-7), before = shifted(-1e-12);
    for (int y = 0; y < 2; ++y)
      for (int channel = 0; channel < 4; ++channel) {
        Code(on, target, 11, y, channel, source.At(11, y)[channel], "a back-warp to within a float of the last sample");
        Code(off, target, 11, y, channel, kBeside, "a back-warp to a float past the last sample");
        Code(before, target, 0, y, channel, kBeside, "a back-warp to just before the first sample");
        Code(before, target, 1, y, channel, source.At(1, y)[channel], "a back-warp to just before a sample");
      }
  }
  {
    // Turned over, as the stitcher makes it: the cosine is -1 and the sine
    // 1.2e-16, which in single precision moves no place. Every pixel is
    // written, from the pixel opposite it.
    Picture source(7, 4, 12);
    const Picture target(7, 4, 20);
    Noise(source, 11);
    source.Upload(stream);
    const auto bytes = Warped(source, Rotation(180, 7, 4).m, target, stream);
    for (int y = 0; y < 4; ++y)
      for (int x = 0; x < 7; ++x)
        for (int channel = 0; channel < 4; ++channel)
          Code(bytes, target, x, y, channel, source.At(6 - x, 3 - y)[channel], "a back-warp of a picture turned over");
  }
  {
    // A quarter turn of six by four about its middle, (2.5, 1.5): pixel
    // (x, y) is taken from (4 - y, x - 1), which is on the image for x from 1
    // to 4. The first and the last column are left.
    Picture source(6, 4, 12);
    const Picture target(6, 4, 20);
    Noise(source, 12);
    source.Upload(stream);
    const auto bytes = Warped(source, Rotation(90, 6, 4).m, target, stream);
    for (int y = 0; y < 4; ++y)
      for (int x = 0; x < 6; ++x)
        for (int channel = 0; channel < 4; ++channel)
          Code(
              bytes,
              target,
              x,
              y,
              channel,
              x >= 1 && x <= 4 ? source.At(4 - y, x - 1)[channel] : kBeside,
              "a back-warp of a picture turned by a quarter");
  }
  {
    // One row up, into three rows of a buffer of four: row y is taken from
    // row y - 1, so the first row is left. A fourth row would be taken from
    // the third; there is none, and what lies after the image is left too.
    Picture source(4, 3, 12);
    const Picture target(4, 4, 20);
    Noise(source, 15);
    source.Upload(stream);
    Fill(target.device.data, kBeside, target.host.size(), stream);
    const double up[2][3] = {{1, 0, 0}, {0, 1, -1}};
    Ran(WarpAffineBack(
            source.Input(), up, PackedRgb{target.device.data, target.pitch, 4, 3, PixelFormat::kRgba8}, stream),
        "the back-warp",
        stream);
    const auto bytes = Downloaded(target, stream);
    for (size_t byte = 0; byte < bytes.size(); ++byte) {
      const size_t y = byte / target.pitch, in_row = byte % target.pitch;
      const bool written = (y == 1 || y == 2) && in_row < 16;
      Check(
          bytes[byte] ==
              (written ? source.At(static_cast<int>(in_row / 4), static_cast<int>(y) - 1)[in_row % 4] : kBeside),
          "a back-warp one row up: " + Where(target, byte) + " is " + std::to_string(bytes[byte]));
    }
  }
  {
    // A place under nothing by 2 to the -140th, which is less than the least
    // float that has all its digits. It is under nothing all the same: the
    // first column is left, and for the same down the first row. Every other
    // place is its own pixel, since so little moves no other float. A GPU
    // that took such a float for nothing would write that column and row.
    Picture source(5, 3, 12);
    const Picture target(5, 3, 20);
    Noise(source, 16);
    source.Upload(stream);
    const double across[2][3] = {{1, 0, -0x1p-140}, {0, 1, 0}}, down[2][3] = {{1, 0, 0}, {0, 1, -0x1p-140}};
    const auto columns = Warped(source, across, target, stream), rows = Warped(source, down, target, stream);
    for (int y = 0; y < 3; ++y)
      for (int x = 0; x < 5; ++x)
        for (int channel = 0; channel < 4; ++channel) {
          Code(
              columns,
              target,
              x,
              y,
              channel,
              x == 0 ? kBeside : source.At(x, y)[channel],
              "a back-warp to a place just under nothing across");
          Code(
              rows,
              target,
              x,
              y,
              channel,
              y == 0 ? kBeside : source.At(x, y)[channel],
              "a back-warp to a place just under nothing down");
        }
  }
  {
    // A coefficient that is no number: no place is on the image, the call
    // succeeds, and nothing is written.
    Picture source(5, 3, 12);
    const Picture target(5, 3, 20);
    Noise(source, 13);
    source.Upload(stream);
    const double matrix[2][3] = {{1, 0, std::numeric_limits<double>::quiet_NaN()}, {0, 1, 0}};
    const auto bytes = Warped(source, matrix, target, stream);
    Check(
        bytes == std::vector<uint8_t>(bytes.size(), kBeside),
        "a back-warp by a coefficient that is no number wrote something");
  }
}

// ---- Images wider than a float has fractions for, and taller than a grid ---

// A buffer of pixels on the GPU alone, written and read a few pixels at a
// time.
struct Sparse {
  int width, height;
  size_t pitch;
  Buffer device;
  cudaStream_t stream;
  Sparse(int width, int height, int fill, cudaStream_t stream)
      : width(width), height(height), pitch(static_cast<size_t>(width) * 4), device(pitch * height), stream(stream) {
    Fill(device.data, fill, pitch * height, stream);
  }
  void* At(int x, int y) const {
    return static_cast<uint8_t*>(device.data) + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4;
  }
  void Set(int x, int y, int code) const {
    const std::array<uint8_t, 4> pixel{
        static_cast<uint8_t>(code), static_cast<uint8_t>(code), static_cast<uint8_t>(code), static_cast<uint8_t>(code)};
    Up(At(x, y), pixel.data(), 4, stream);
    // The pixel is on its way from a temporary: wait for it.
    Gpu(cudaStreamSynchronize(stream), "synchronize");
  }
  void Holds(int x, int y, int code, const std::string& what) const {
    std::array<uint8_t, 4> pixel;
    Down(pixel.data(), At(x, y), 4, stream);
    for (int channel = 0; channel < 4; ++channel)
      Check(
          pixel[channel] == code,
          what + ": pixel " + std::to_string(x) + "," + std::to_string(y) + " channel " + std::to_string(channel) +
              " is " + std::to_string(pixel[channel]) + " for " + std::to_string(code));
  }
  Image Input() const {
    return Image{device.data, nullptr, pitch, 0, width, height, PixelFormat::kRgba8};
  }
  PackedRgb Output() const {
    return PackedRgb{device.data, pitch, width, height, PixelFormat::kRgba8};
  }
};

void Wide(cudaStream_t stream) {
  // A float has no fraction from 8,388,608 on. A place is a float, so a place
  // that far across is a whole sample, the even one of the two it lies
  // between where it lies half-way. That is NPP's arithmetic too.
  constexpr int kPast = 1 << 23;
  {
    // To a half, from 8,388,616 columns. Column i reads 2 i + 1/2. Column
    // 2,000,000 is the mean of 4,000,000 and 4,000,001: 60 and 100 make 80.
    // Column 4,194,305 reads 8,388,610 and a half, which as a float is
    // 8,388,610: that sample alone, 60, and nothing of the 100 after it.
    const Sparse source(kPast + 8, 2, 0, stream), target(kPast / 2 + 4, 1, kBeside, stream);
    for (int y = 0; y < 2; ++y) {
      source.Set(4000000, y, 60);
      source.Set(4000001, y, 100);
      source.Set(kPast + 2, y, 60);
      source.Set(kPast + 3, y, 100);
    }
    Ran(ResizeBilinear(source.Input(), {0, 0, source.width, 2}, target.Output(), {0, 0, target.width, 1}, stream),
        "the resize",
        stream);
    target.Holds(2000000, 0, 80, "a resize of a wide image to a half");
    target.Holds(kPast / 2 + 1, 0, 60, "a resize of a wide image to a half, past where a float has fractions");
    target.Holds(kPast / 2 + 3, 0, 0, "a resize of a wide image to a half, at its end");
  }
  {
    // 16,271,641 columns to 16,642,186, from a rectangle that starts at the
    // image's fourth column and ends one column before the image does. The
    // scale is a float, a little over the ratio, and so far across a place is
    // a whole number. Counted from the rectangle's first sample, the last
    // column but two comes out on 16,271,639, the last but one on 16,271,640,
    // which is the rectangle's last sample, and the last on 16,271,641: a
    // sample past the rectangle. NPP writes nothing for that column, and it is
    // left, though the image has a sample there, 200.
    constexpr int kFrom = 16271641, kTo = 16642186, kStart = 3;
    const Sparse source(kStart + kFrom + 1, 2, 0, stream), target(kTo, 2, kBeside, stream);
    source.Set(kStart + kFrom - 2, 0, 40);
    source.Set(kStart + kFrom - 1, 0, 70);
    source.Set(kStart + kFrom, 0, 200);
    source.Set(0, 1, 200);
    source.Set(kStart, 1, 90);
    Ran(ResizeBilinear(source.Input(), {kStart, 0, kFrom, 2}, target.Output(), {0, 0, kTo, 2}, stream),
        "the resize",
        stream);
    target.Holds(kTo - 3, 0, 40, "a resize so wide that its last place is past the rectangle, two columns before");
    target.Holds(kTo - 2, 0, 70, "a resize so wide that its last place is past the rectangle, one column before");
    target.Holds(kTo - 1, 0, kBeside, "a resize so wide that its last place is past the rectangle");
    target.Holds(0, 1, 90, "a resize from a rectangle that starts inside a wide image, at its first column");
  }
  {
    // Half a pixel across, 8,388,616 columns. Pixel 4,000,000 is the mean of
    // itself and the next: 80. Pixel 8,388,608 reads 8,388,608 and a half,
    // which is 8,388,608: itself, 60. Pixel 8,388,609 reads 8,388,609 and a
    // half, which is 8,388,610: the next, 100, and nothing of itself, 20. The
    // last pixel reads 8,388,615 and a half, which is 8,388,616 and past the
    // image: it is left.
    const Sparse source(kPast + 8, 2, 0, stream), target(kPast + 8, 2, kBeside, stream);
    for (int y = 0; y < 2; ++y) {
      source.Set(4000000, y, 60);
      source.Set(4000001, y, 100);
      source.Set(kPast, y, 60);
      source.Set(kPast + 1, y, 20);
      source.Set(kPast + 2, y, 100);
    }
    const double half[2][3] = {{1, 0, .5}, {0, 1, 0}};
    Ran(WarpAffineBack(source.Input(), half, target.Output(), stream), "the back-warp", stream);
    for (int y = 0; y < 2; ++y) {
      target.Holds(4000000, y, 80, "a back-warp of a wide image half a pixel across");
      target.Holds(kPast, y, 60, "a back-warp of a wide image, at the first place with no fraction");
      target.Holds(kPast + 1, y, 100, "a back-warp of a wide image, at a place that goes to the next sample");
      target.Holds(kPast + 6, y, 0, "a back-warp of a wide image, at its last pixel but one");
      target.Holds(kPast + 7, y, kBeside, "a back-warp of a wide image, at its last pixel");
    }
  }
}

void Tall(cudaStream_t stream) {
  // A grid of the kernels has 65,535 blocks of 16 rows down at the most:
  // 1,048,560 rows. Each thread goes on to the rows a whole grid further.
  constexpr int kPass = 16 * 65535, kRows = kPass + 18;
  {
    // To a half down, from 2,097,156 rows: row j is the mean of rows 2 j and
    // 2 j + 1. The rows on both sides of the first pass's end, and the last.
    const Sparse source(2, kRows * 2, 0, stream), target(2, kRows, kBeside, stream);
    const std::array<int, 5> rows{0, kPass - 1, kPass, kPass + 1, kRows - 1};
    for (size_t i = 0; i < rows.size(); ++i)
      for (int x = 0; x < 2; ++x) {
        source.Set(x, rows[i] * 2, 40 + 20 * static_cast<int>(i));
        source.Set(x, rows[i] * 2 + 1, 60 + 20 * static_cast<int>(i));
      }
    Ran(ResizeBilinear(source.Input(), {0, 0, 2, source.height}, target.Output(), {0, 0, 2, target.height}, stream),
        "the resize",
        stream);
    for (size_t i = 0; i < rows.size(); ++i)
      for (int x = 0; x < 2; ++x)
        target.Holds(x, rows[i], 50 + 20 * static_cast<int>(i), "a resize of a tall image to a half");
    target.Holds(1, kPass - 2, 0, "a resize of a tall image to a half, between the rows set");
    target.Holds(1, kPass + 2, 0, "a resize of a tall image to a half, between the rows set");
  }
  {
    // 16,271,641 rows to 16,642,186, as the widest resize across: from a
    // rectangle that starts at the image's fourth row and ends one row before
    // the image does. The last row but two is taken from the rectangle's last
    // row but one, 40, the last but one from its last, 70, and the place of
    // the last is a row past the rectangle: it is left, though the image has
    // a row there, 200.
    constexpr int kFrom = 16271641, kTo = 16642186, kStart = 3;
    const Sparse source(2, kStart + kFrom + 1, 0, stream), target(2, kTo, kBeside, stream);
    for (int x = 0; x < 2; ++x) {
      source.Set(x, kStart + kFrom - 2, 40);
      source.Set(x, kStart + kFrom - 1, 70);
      source.Set(x, kStart + kFrom, 200);
    }
    Ran(ResizeBilinear(source.Input(), {0, kStart, 2, kFrom}, target.Output(), {0, 0, 2, kTo}, stream),
        "the resize",
        stream);
    for (int x = 0; x < 2; ++x) {
      target.Holds(x, kTo - 3, 40, "a resize so tall that its last place is past the rectangle, two rows before");
      target.Holds(x, kTo - 2, 70, "a resize so tall that its last place is past the rectangle, one row before");
      target.Holds(x, kTo - 1, kBeside, "a resize so tall that its last place is past the rectangle");
    }
  }
  {
    // A quarter of a pixel down, 1,048,578 rows: row y is a quarter of the
    // way from y to y + 1, and the last row is left. Row 1,048,560 is the
    // first of the second pass.
    const Sparse source(2, kRows, 0, stream), target(2, kRows, kBeside, stream);
    for (int x = 0; x < 2; ++x) {
      source.Set(x, kPass - 1, 40);
      source.Set(x, kPass, 80);
      source.Set(x, kPass + 1, 120);
      source.Set(x, kRows - 2, 40);
      source.Set(x, kRows - 1, 80);
    }
    const double quarter[2][3] = {{1, 0, 0}, {0, 1, .25}};
    Ran(WarpAffineBack(source.Input(), quarter, target.Output(), stream), "the back-warp", stream);
    for (int x = 0; x < 2; ++x) {
      target.Holds(x, kPass - 2, 10, "a back-warp of a tall image, before the first pass's end");
      target.Holds(x, kPass - 1, 50, "a back-warp of a tall image, at the first pass's end");
      target.Holds(x, kPass, 90, "a back-warp of a tall image, at the second pass's start");
      target.Holds(x, kPass + 1, 90, "a back-warp of a tall image, in the second pass");
      target.Holds(x, kRows - 2, 50, "a back-warp of a tall image, at its last row but one");
      target.Holds(x, kRows - 1, kBeside, "a back-warp of a tall image, at its last row");
    }
  }
}

// ---- What neither takes ---------------------------------------------------

void Refusals(cudaStream_t stream) {
  Picture source(8, 6, 12);
  const Picture target(8, 6, 20), small(1, 6, 12), flat(8, 1, 12);
  Noise(source, 14);
  source.Upload(stream);
  Fill(target.device.data, kBeside, target.host.size(), stream);
  const Rect whole{0, 0, 8, 6};
  const double as_it_is[2][3] = {{1, 0, 0}, {0, 1, 0}};
  int refused = 0;

  // Each is the call that follows with one thing changed, so that it is that
  // thing which is refused.
  Ran(ResizeBilinear(source.Input(), whole, target.Output(), whole, stream), "the resize", stream);
  Ran(WarpAffineBack(source.Input(), as_it_is, target.Output(), stream), "the back-warp", stream);
  Fill(target.device.data, kBeside, target.host.size(), stream);

  const auto resize = [&](Image input, Rect from, PackedRgb output, Rect to, const char* what) {
    Check(
        ResizeBilinear(input, from, output, to, stream) == cudaErrorInvalidValue,
        std::string("the resize took ") + what);
    ++refused;
  };
  const auto warp = [&](Image input, const double matrix[2][3], PackedRgb output, const char* what) {
    Check(
        WarpAffineBack(input, matrix, output, stream) == cudaErrorInvalidValue,
        std::string("the back-warp took ") + what);
    ++refused;
  };
  const auto input = [&](auto change) {
    Image image = source.Input();
    change(image);
    return image;
  };
  const auto output = [&](auto change) {
    PackedRgb packed = target.Output();
    change(packed);
    return packed;
  };

  for (const auto format :
       {PixelFormat::kRgb10A2, PixelFormat::kRgba16Float, PixelFormat::kRgb8, PixelFormat::kGray8}) {
    resize(
        input([&](Image& i) { i.format = format; }), whole, target.Output(), whole, "an input that is not four bytes");
    warp(input([&](Image& i) { i.format = format; }), as_it_is, target.Output(), "an input that is not four bytes");
  }
  resize(
      source.Input(),
      whole,
      output([](PackedRgb& o) { o.format = PixelFormat::kRgb10A2; }),
      whole,
      "an output of ten bits");
  warp(
      source.Input(),
      as_it_is,
      output([](PackedRgb& o) { o.format = PixelFormat::kRgb10A2; }),
      "an output of ten bits");
  resize(input([](Image& i) { i.plane0 = nullptr; }), whole, target.Output(), whole, "an input with no pixels");
  warp(input([](Image& i) { i.plane0 = nullptr; }), as_it_is, target.Output(), "an input with no pixels");
  resize(source.Input(), whole, output([](PackedRgb& o) { o.data = nullptr; }), whole, "an output with no pixels");
  warp(source.Input(), as_it_is, output([](PackedRgb& o) { o.data = nullptr; }), "an output with no pixels");
  resize(input([](Image& i) { i.pitch0 = 28; }), whole, target.Output(), whole, "input rows shorter than their pixels");
  warp(input([](Image& i) { i.pitch0 = 28; }), as_it_is, target.Output(), "input rows shorter than their pixels");
  resize(
      source.Input(),
      whole,
      output([](PackedRgb& o) { o.pitch = 28; }),
      whole,
      "output rows shorter than their pixels");
  warp(source.Input(), as_it_is, output([](PackedRgb& o) { o.pitch = 28; }), "output rows shorter than their pixels");
  resize(input([](Image& i) { i.width = 0; }), whole, target.Output(), whole, "an input of no width");
  resize(source.Input(), whole, output([](PackedRgb& o) { o.height = 0; }), whole, "an output of no height");

  // Rectangles that are not on their image, or are nothing, and a source
  // rectangle of one sample one way, which NPP refuses.
  const std::pair<Rect, const char*> rectangles[] = {
      {{-1, 0, 8, 6}, "a rectangle that starts before the image across"},
      {{0, -1, 8, 6}, "a rectangle that starts before the image down"},
      {{1, 0, 8, 6}, "a rectangle that ends after the image across"},
      {{0, 1, 8, 6}, "a rectangle that ends after the image down"},
      {{0, 0, 9, 6}, "a rectangle wider than the image"},
      {{0, 0, 8, 7}, "a rectangle taller than the image"},
      {{0, 0, 0, 6}, "a rectangle of no width"},
      {{0, 0, 8, 0}, "a rectangle of no height"},
      {{0, 0, -8, 6}, "a rectangle of less than no width"},
      {{8, 0, 1, 6}, "a rectangle past the image"},
      {{0, 0, std::numeric_limits<int>::max(), 6}, "a rectangle of the widest there is"},
      {{2, 0, std::numeric_limits<int>::max(), 6}, "a rectangle whose end is past any number"},
      {{0, 0, 8, std::numeric_limits<int>::max()}, "a rectangle of the tallest there is"},
      {{0, 2, 8, std::numeric_limits<int>::max()}, "a rectangle whose end is below any number"},
  };
  for (const auto& [rectangle, what] : rectangles) {
    resize(source.Input(), rectangle, target.Output(), whole, what);
    resize(source.Input(), whole, target.Output(), rectangle, what);
  }
  resize(source.Input(), {3, 0, 1, 6}, target.Output(), whole, "a source rectangle one sample wide");
  resize(source.Input(), {0, 3, 8, 1}, target.Output(), whole, "a source rectangle one sample high");
  // The destination may be one sample either way.
  Ran(ResizeBilinear(source.Input(), whole, target.Output(), {3, 2, 1, 1}, stream), "the resize to one pixel", stream);

  // A back-warp is between two images of one size, of two samples or more
  // each way, and has a matrix.
  warp(source.Input(), as_it_is, output([](PackedRgb& o) { o.width = 7; }), "an output narrower than the input");
  warp(source.Input(), as_it_is, output([](PackedRgb& o) { o.height = 5; }), "an output shorter than the input");
  warp(input([](Image& i) { i.width = 7; }), as_it_is, target.Output(), "an input narrower than the output");
  warp(
      small.Input(),
      as_it_is,
      PackedRgb{target.device.data, target.pitch, 1, 6, PixelFormat::kRgba8},
      "an image one sample wide");
  warp(
      flat.Input(),
      as_it_is,
      PackedRgb{target.device.data, target.pitch, 8, 1, PixelFormat::kRgba8},
      "an image one sample high");
  warp(source.Input(), nullptr, target.Output(), "no matrix");

  // The output on the input, and on part of it.
  resize(
      source.Input(),
      whole,
      PackedRgb{source.device.data, source.pitch, 8, 6, PixelFormat::kRgba8},
      whole,
      "its input for its output");
  warp(
      source.Input(),
      as_it_is,
      PackedRgb{source.device.data, source.pitch, 8, 6, PixelFormat::kRgba8},
      "its input for its output");
  const PackedRgb part{
      static_cast<uint8_t*>(source.device.data) + 3 * source.pitch, source.pitch, 8, 3, PixelFormat::kRgba8};
  resize(source.Input(), whole, part, {0, 0, 8, 3}, "an output on the last rows of its input");
  const Image rows = input([&](Image& i) { i.height = 3; });
  warp(
      rows,
      as_it_is,
      PackedRgb{static_cast<uint8_t*>(source.device.data) + 2 * source.pitch, source.pitch, 8, 3, PixelFormat::kRgba8},
      "an output on the last row of its input");
  // An output that starts before its input and ends in it: rows 2 to 4 for
  // an input of rows 3 to 5.
  const Image last_rows = input([&](Image& i) {
    i.plane0 = static_cast<const uint8_t*>(source.device.data) + 3 * source.pitch;
    i.height = 3;
  });
  const PackedRgb middle{
      static_cast<uint8_t*>(source.device.data) + 2 * source.pitch, source.pitch, 8, 3, PixelFormat::kRgba8};
  resize(last_rows, {0, 0, 8, 3}, middle, {0, 0, 8, 3}, "an output that ends in its input");
  warp(last_rows, as_it_is, middle, "an output that ends in its input");
  // And beside it, which both take: the first three rows to the last three.
  Ran(ResizeBilinear(rows, {0, 0, 8, 3}, part, {0, 0, 8, 3}, stream), "the resize to the rows after its input", stream);
  Ran(WarpAffineBack(rows, as_it_is, part, stream), "the back-warp to the rows after its input", stream);

  // Nothing that was refused wrote anything: the output holds what the one
  // call to it that was taken left.
  const auto bytes = Downloaded(target, stream);
  for (size_t byte = 0; byte < bytes.size(); ++byte) {
    const bool written = byte / target.pitch == 2 && byte % target.pitch >= 12 && byte % target.pitch < 16;
    Check(written || bytes[byte] == kBeside, "a call that was refused wrote " + Where(target, byte));
  }
  std::cout << "refused: " << refused << " calls\n";
}

#if !defined(HSTREAM_USE_HIP)
// How far the kernels were from NPP, over every call above that went through
// Resized or Warped: the shapes and the results worked out by hand.
void AgainstNpp() {
  const NppLibraryVersion* version = nppGetLibVersion();
  const std::string npp = "NPP " + std::to_string(version->major) + "." + std::to_string(version->minor) + "." +
      std::to_string(version->build);
  const auto report = [&npp](const char* what, const Against& against) {
    std::cout << what << " against " << npp << ": " << against.codes << " bytes of pixels, " << against.differing
              << " differ, " << against.over_one << " by more than one, " << against.over_two << " by more than two\n";
    // The measure the design sets: within one for 99.9% of samples, and none
    // further than two.
    Check(
        against.over_one * 1000 <= against.codes && against.over_two == 0,
        std::string(what) + " is further from NPP than the design allows");
  };
  if (g_npp_resizes_as_the_kernel)
    report("resize", g_resizes_against_npp);
  else
    std::cout << "resize: " << npp << " places the samples of a reduction by its earlier rule, which is not the "
              << "kernel's; not compared with it\n";
  report("back-warp", g_warps_against_npp);
}
#endif

} // namespace

int main() {
  const Stream stream;
#if !defined(HSTREAM_USE_HIP)
  g_npp_resizes_as_the_kernel = NppResizesAsTheKernel(stream.value);
#endif
  ResizeByHand(stream.value);
  WarpByHand(stream.value);
  Wide(stream.value);
  Tall(stream.value);
  Refusals(stream.value);
  Shapes(stream.value);
#if !defined(HSTREAM_USE_HIP)
  AgainstNpp();
#endif
  return 0;
}
