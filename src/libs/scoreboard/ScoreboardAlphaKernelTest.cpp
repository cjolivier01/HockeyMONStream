#include "ScoreboardCuda.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <array>
#include <cstddef>
#include <iostream>

// The two alpha kernels of the scoreboard overlay, on whichever GPU backend
// this is built for. The image is three pixels wide in rows of sixteen bytes,
// so that each row ends in four bytes that are not pixels and that no kernel
// may touch.

namespace {

constexpr int kWidth = 3;
constexpr int kHeight = 2;
constexpr size_t kPitch = 16;
constexpr unsigned char kBeside = 0xA5;

using Image = std::array<unsigned char, kPitch * kHeight>;

// Two rows of three RGBA pixels, each followed by the four bytes beside it.
Image image(const std::array<std::array<unsigned char, 4>, kWidth * kHeight>& pixels) {
  Image bytes{};
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x)
      for (int channel = 0; channel < 4; ++channel)
        bytes[y * kPitch + x * 4 + channel] = pixels[y * kWidth + x][channel];
    for (size_t beside = kWidth * 4; beside < kPitch; ++beside)
      bytes[y * kPitch + beside] = kBeside;
  }
  return bytes;
}

bool check(cudaError_t result, const char* operation) {
  if (result == cudaSuccess)
    return true;
  std::cerr << operation << ": " << cudaGetErrorString(result) << '\n';
  return false;
}

bool same(const Image& actual, const Image& expected, const char* what) {
  if (actual == expected)
    return true;
  std::cerr << what << ":";
  for (size_t index = 0; index < actual.size(); ++index)
    if (actual[index] != expected[index])
      std::cerr << " byte " << index << " is " << static_cast<int>(actual[index]) << ", not "
                << static_cast<int>(expected[index]) << ";";
  std::cerr << '\n';
  return false;
}

using Kernel = cudaError_t (*)(uchar4*, size_t, int, int, cudaStream_t);

// Uploads `before`, runs one kernel over it and compares what comes back with `after`.
bool run(
    Kernel kernel,
    const Image& before,
    const Image& after,
    uchar4* device,
    cudaStream_t stream,
    const char* what) {
  Image actual{};
  return check(cudaMemcpyAsync(device, before.data(), before.size(), cudaMemcpyHostToDevice, stream), "upload") &&
      check(kernel(device, kPitch, kWidth, kHeight, stream), what) &&
      check(cudaMemcpyAsync(actual.data(), device, actual.size(), cudaMemcpyDeviceToHost, stream), "download") &&
      check(cudaStreamSynchronize(stream), "synchronize") && same(actual, after, what);
}

bool refused(cudaError_t result, const char* what) {
  if (result == cudaErrorInvalidValue)
    return true;
  std::cerr << what << " was not refused as an invalid value\n";
  return false;
}

} // namespace

int main() {
  using hm::scoreboard::make_scoreboard_opaque;
  using hm::scoreboard::unpremultiply_scoreboard;

  void* memory = nullptr;
  cudaStream_t stream = nullptr;
  bool okay = check(hm::gpu::AllocateDeviceReady(&memory, kPitch * kHeight), "allocation") &&
      check(cudaStreamCreate(&stream), "stream");
  auto* device = static_cast<uchar4*>(memory);

  // Every pixel becomes opaque, and no colour changes.
  okay = okay &&
      run(make_scoreboard_opaque,
          image(
              {{{220, 180, 100, 0},
                {20, 40, 60, 7},
                {255, 255, 255, 255},
                {0, 0, 0, 0},
                {1, 2, 3, 128},
                {9, 8, 7, 200}}}),
          image(
              {{{220, 180, 100, 255},
                {20, 40, 60, 255},
                {255, 255, 255, 255},
                {0, 0, 0, 255},
                {1, 2, 3, 255},
                {9, 8, 7, 255}}}),
          device,
          stream,
          "make opaque");

  // A colour that was multiplied by its alpha is divided by it again, rounded to
  // the nearest and held to 255: (100 * 255 + 64) / 128 is 199, and at an alpha
  // of 100 the three of the fifth pixel would be 510, 383 and 306. A pixel that
  // is opaque or fully transparent is left as it is, whatever its colour, and
  // one at 254 is not: (128 * 255 + 127) / 254 is 129. No alpha changes.
  okay = okay &&
      run(unpremultiply_scoreboard,
          image(
              {{{100, 75, 50, 128},
                {0, 0, 200, 255},
                {1, 2, 3, 0},
                {60, 30, 10, 64},
                {200, 150, 120, 100},
                {128, 200, 100, 254}}}),
          image(
              {{{199, 149, 100, 128},
                {0, 0, 200, 255},
                {1, 2, 3, 0},
                {239, 120, 40, 64},
                {255, 255, 255, 100},
                {129, 201, 100, 254}}}),
          device,
          stream,
          "restore straight alpha");

  // An image that cannot be one is refused before anything is launched.
  if (okay) {
    for (const Kernel kernel : {Kernel{make_scoreboard_opaque}, Kernel{unpremultiply_scoreboard}}) {
      okay = refused(kernel(nullptr, kPitch, kWidth, kHeight, stream), "an image at no address") && okay;
      okay = refused(kernel(device, kPitch, 0, kHeight, stream), "an image of no width") && okay;
      okay = refused(kernel(device, kPitch, kWidth, 0, stream), "an image of no height") && okay;
      okay = refused(kernel(device, kWidth * 4 - 1, kWidth, kHeight, stream), "rows shorter than their pixels") && okay;
    }
  }

  if (stream)
    cudaStreamDestroy(stream);
  if (memory)
    hm::gpu::FreeDeviceReady(memory);
  return okay ? 0 : 1;
}
