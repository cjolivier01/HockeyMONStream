#include "hstream/src/libs/draw_display/cudaDrawText.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <array>
#include <cstddef>
#include <iostream>
#include <vector>

namespace {

constexpr int kWidth = 23;
constexpr int kHeight = 21;
constexpr int kGlyphWidth = 19;
constexpr int kGlyphHeight = 18;
constexpr size_t kGuardBytes = 32;
constexpr size_t kImageBytes = kWidth * kHeight * 4;
constexpr size_t kAllocationBytes = kImageBytes + 2 * kGuardBytes;
constexpr uchar4 kColor{17, 83, 201, 47};

bool check(cudaError_t result, const char* operation) {
  if (result == cudaSuccess)
    return true;
  std::cerr << operation << ": " << cudaGetErrorString(result) << '\n';
  return false;
}

struct Case {
  int x;
  int y;
  float threshold;
};

// Use a non-blocking caller-owned stream for uploads, drawing and readback.
// Pixel readback belongs only to this test, never to the drawing path.
bool run(const Case& test, unsigned char* device, unsigned char* glyphDevice, cudaStream_t stream) {
  std::vector<unsigned char> before(kAllocationBytes, 0xA5);
  for (size_t index = 0; index < kImageBytes; ++index)
    before[kGuardBytes + index] = static_cast<unsigned char>((index * 13 + 9) % 256);
  std::array<unsigned char, kGlyphWidth * kGlyphHeight> glyph{};
  constexpr std::array<unsigned char, 8> levels{0, 1, 63, 127, 128, 129, 254, 255};
  for (size_t index = 0; index < glyph.size(); ++index)
    glyph[index] = levels[(index * 3 + index / kGlyphWidth) % levels.size()];

  auto expected = before;
  // Work from destination pixels, including every untouched pixel. The glyph
  // exceeds one CUDA/HIP block in both dimensions and the image is asymmetric.
  const std::array<unsigned char, 4> color{kColor.x, kColor.y, kColor.z, kColor.w};
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const int gx = x - test.x;
      const int gy = y - test.y;
      if (gx < 0 || gx >= kGlyphWidth || gy < 0 || gy >= kGlyphHeight || glyph[gy * kGlyphWidth + gx] <= test.threshold)
        continue;
      for (size_t channel = 0; channel < color.size(); ++channel)
        expected[kGuardBytes + (y * kWidth + x) * 4 + channel] = color[channel];
    }
  }

  std::vector<unsigned char> actual(kAllocationBytes);
  std::array<unsigned char, kGlyphWidth * kGlyphHeight> glyphAfter{};
  const bool okay = check(
                        cudaMemcpyAsync(device, before.data(), before.size(), cudaMemcpyHostToDevice, stream),
                        "image upload") &&
      check(cudaMemcpyAsync(glyphDevice, glyph.data(), glyph.size(), cudaMemcpyHostToDevice, stream), "glyph upload") &&
      check(hm::draw_display::drawGlyph(
                reinterpret_cast<uchar4*>(device + kGuardBytes),
                kWidth,
                kHeight,
                glyphDevice,
                kGlyphWidth,
                kGlyphHeight,
                test.x,
                test.y,
                kColor,
                test.threshold,
                stream),
            "draw") &&
      check(cudaMemcpyAsync(actual.data(), device, actual.size(), cudaMemcpyDeviceToHost, stream), "image download") &&
      check(cudaMemcpyAsync(glyphAfter.data(), glyphDevice, glyphAfter.size(), cudaMemcpyDeviceToHost, stream),
            "glyph download");
  const bool synchronized = check(cudaStreamSynchronize(stream), "synchronize");
  if (!okay || !synchronized)
    return false;
  if (actual == expected && glyphAfter == glyph)
    return true;
  std::cerr << "Glyph at " << test.x << ',' << test.y << " threshold " << test.threshold
            << " changed unexpected pixels, guards or glyph input\n";
  for (size_t index = 0; index < actual.size(); ++index) {
    if (actual[index] != expected[index]) {
      std::cerr << "First differing image byte " << index << ": " << static_cast<int>(actual[index]) << ", expected "
                << static_cast<int>(expected[index]) << '\n';
      break;
    }
  }
  return false;
}

} // namespace

int main() {
  void* image = nullptr;
  void* glyph = nullptr;
  cudaStream_t stream = nullptr;
  bool okay = check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking), "stream") &&
      check(hm::gpu::AllocateDeviceReady(&image, kAllocationBytes), "image allocation") &&
      check(hm::gpu::AllocateDeviceReady(&glyph, kGlyphWidth * kGlyphHeight), "glyph allocation");
  if (okay) {
    // Threshold equality stays transparent; fractional thresholds, all-on and
    // all-off values retain the same rule. Clip each edge and reject fully
    // off-image glyphs without altering the allocation's guard bytes.
    constexpr Case cases[] = {
        {2, 1, 128},
        {2, 1, 127.5f},
        {2, 1, -1},
        {2, 1, 255},
        {-3, -2, 0},
        {18, 16, 128},
        {-kGlyphWidth, 0, -1},
        {0, -kGlyphHeight, -1},
        {kWidth, 0, -1},
        {0, kHeight, -1},
    };
    for (const auto& test : cases)
      okay = run(test, static_cast<unsigned char*>(image), static_cast<unsigned char*>(glyph), stream) && okay;
  }
  if (stream)
    okay = check(cudaStreamDestroy(stream), "destroy stream") && okay;
  if (glyph)
    okay = check(hm::gpu::FreeDeviceReady(glyph), "free glyph") && okay;
  if (image)
    okay = check(hm::gpu::FreeDeviceReady(image), "free image") && okay;
  return okay ? 0 : 1;
}
