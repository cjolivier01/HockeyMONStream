#include "hstream/src/libs/draw_display/DrawDisplayMeta.h"

#include <iostream>
#include <stdexcept>
#include <string>

// The display-metadata renderer and a mark without a pixel of area. No GPU is
// used: a box the renderer is given without an image is refused before any work.
namespace {

void expect(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}

NvOSD_RectParams rect(float left, float top, float width, float height) {
  NvOSD_RectParams params{};
  params.left = left;
  params.top = top;
  params.width = width;
  params.height = height;
  params.border_width = 1;
  return params;
}

cudaError_t draw(void* image, const NvOSD_RectParams& params, float scale) {
  return hm::draw_display::cudaDraw(image, 64, 64, IMAGE_RGBA8, params, scale, nullptr);
}

} // namespace

int main() {
  try {
    // Never read or written: a box without area returns before the renderer.
    unsigned char image[4] = {};
    // A strip clipped at the picture's edge to less than a pixel.
    expect(draw(image, rect(0, 10, 0.4F, 40), 1.0F) == cudaError_t::cudaSuccess, "a sliver is not an error");
    expect(draw(image, rect(10, 0, 40, 0.4F), 1.0F) == cudaError_t::cudaSuccess, "a flat sliver is not an error");
    // A mark a pixel and a half wide has no pixel of its own at half scale.
    expect(
        draw(image, rect(2, 10, 1.5F, 40), 0.5F) == cudaError_t::cudaSuccess,
        "a mark scaled to nothing is not an error");
    expect(draw(image, rect(10, 10, 0, 0), 1.0F) == cudaError_t::cudaSuccess, "an empty mark is not an error");
    // A box with area goes to the renderer, which refuses to draw without an image.
    expect(draw(nullptr, rect(2, 2, 10, 10), 1.0F) != cudaError_t::cudaSuccess, "a box with area reaches the renderer");
    expect(
        draw(nullptr, rect(2, 10, 3, 40), 0.5F) != cudaError_t::cudaSuccess,
        "so does one that keeps a pixel at half scale");
    // The renderer swaps the edges of a box given the other way round, so that one reaches it too.
    expect(
        draw(nullptr, rect(20, 20, -10, -10), 1.0F) != cudaError_t::cudaSuccess,
        "a box with its edges the other way round reaches the renderer");
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "display metadata drawing tests passed\n";
  return 0;
}
