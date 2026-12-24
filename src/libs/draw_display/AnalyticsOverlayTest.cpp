#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

std::atomic<uint64_t> allocations{0};
void* operator new(size_t size) {
  ++allocations;
  if (void* p = std::malloc(size ? size : 1))
    return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
  std::free(p);
}
void operator delete(void* p, size_t) noexcept {
  std::free(p);
}

namespace a = hm::draw_display::analytics;
namespace {
void Check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}
void Cuda(cudaError_t error) {
  if (error != cudaSuccess)
    throw std::runtime_error(cudaGetErrorString(error));
}
struct Stream {
  cudaStream_t value{};
  Stream() {
    Cuda(cudaStreamCreateWithFlags(&value, cudaStreamNonBlocking));
  }
  ~Stream() {
    cudaStreamSynchronize(value);
    cudaStreamDestroy(value);
  }
};
struct Image {
  uint8_t* allocation{};
  a::ImageView view;
  std::vector<uint8_t> original;
  Image(unsigned width, unsigned height, a::PixelFormat format) {
    view = {nullptr, size_t(width + 19) * 4, width, height, format};
    original.resize(view.pitch * height + 512, 0xa5);
    Cuda(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&allocation), original.size()));
    view.data = allocation + 256;
    for (unsigned y = 0; y < height; ++y) {
      for (unsigned x = 0; x < width; ++x) {
        const uint32_t pixel = format == a::PixelFormat::kRgba8
            ? ((x * 13U + 17) & 255) | (((y * 7U + 11) & 255) << 8) | (83U << 16) | (((x + y) % 4 * 85U) << 24)
            : ((x * 13U + 17) & 1023) | (((y * 7U + 11) & 1023) << 10) | (317U << 20) | (((x + y) % 4) << 30);
        std::memcpy(original.data() + 256 + y * view.pitch + x * 4, &pixel, 4);
      }
    }
  }
  ~Image() {
    hm::gpu::FreeDeviceReady(allocation);
  }
  void Reset(cudaStream_t stream) {
    Cuda(cudaMemcpyAsync(allocation, original.data(), original.size(), cudaMemcpyHostToDevice, stream));
  }
  std::vector<uint8_t> Read(cudaStream_t stream) {
    std::vector<uint8_t> result(original.size());
    Cuda(cudaMemcpyAsync(result.data(), allocation, result.size(), cudaMemcpyDeviceToHost, stream));
    Cuda(cudaStreamSynchronize(stream));
    return result;
  }
};
float Coverage(const a::detail::Command& c, float x, float y) {
  using a::detail::Kind;
  if (c.kind == Kind::kLine || c.kind == Kind::kDisc) {
    float t = 0;
    const float dx = c.x1 - c.x0, dy = c.y1 - c.y0;
    if (c.kind == Kind::kLine && dx * dx + dy * dy > 0)
      t = std::clamp(((x - c.x0) * dx + (y - c.y0) * dy) / (dx * dx + dy * dy), 0.0F, 1.0F);
    return std::clamp(c.radius + 0.5F - std::hypot(x - c.x0 - t * dx, y - c.y0 - t * dy), 0.0F, 1.0F);
  }
  if (x < c.x0 || x >= c.x1 || y < c.y0 || y >= c.y1)
    return 0;
  if (c.kind == Kind::kRectangle)
    return x < c.x0 + c.radius || x >= c.x1 - c.radius || y < c.y0 + c.radius || y >= c.y1 - c.radius;
  return c.kind == Kind::kFill ? 1 : 0;
}
std::array<unsigned, 4> Channels(uint32_t pixel, bool packed) {
  if (packed)
    return {pixel & 1023U, (pixel >> 10) & 1023U, (pixel >> 20) & 1023U, pixel >> 30};
  return {pixel & 255U, (pixel >> 8) & 255U, (pixel >> 16) & 255U, pixel >> 24};
}
std::array<float, 4> SampleSprite(const a::CommandList& commands, const a::detail::Command& c, float x, float y) {
  if (x < c.x0 || x >= c.x1 || y < c.y0 || y >= c.y1)
    return {};
  const auto& sprite = commands.images()[c.glyph];
  const int width = c.x2, height = c.y2;
  const float u = (x - c.x0) * width / (c.x1 - c.x0) - .5F;
  const float v = (y - c.y0) * height / (c.y1 - c.y0) - .5F;
  const int ix = std::floor(u), iy = std::floor(v);
  const float fx = u - ix, fy = v - iy;
  std::array<float, 4> value{};
  for (int j = 0; j < 2; ++j) {
    for (int i = 0; i < 2; ++i) {
      const int sx = ix + i, sy = iy + j;
      if (sx < 0 || sx >= width || sy < 0 || sy >= height)
        continue;
      const auto* pixel = sprite.rgba + (sy * width + sx) * 4;
      const float alpha = pixel[3] / 255.0F, weight = alpha * (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
      for (int channel = 0; channel < 3; ++channel)
        value[channel] += pixel[channel] / 255.0F * weight;
      value[3] += weight;
    }
  }
  if (value[3] > 0)
    for (int channel = 0; channel < 3; ++channel)
      value[channel] /= value[3];
  return value;
}
void CheckPixels(const Image& image, const a::CommandList& commands, const std::vector<uint8_t>& actual) {
  const bool packed = image.view.format == a::PixelFormat::kRgb10A2;
  const float color_max = packed ? 1023 : 255, alpha_max = packed ? 3 : 255;
  for (unsigned y = 0; y < image.view.height; ++y) {
    for (unsigned x = 0; x < image.view.width; ++x) {
      const size_t at = 256 + y * image.view.pitch + x * 4;
      uint32_t old, pixel;
      std::memcpy(&old, image.original.data() + at, 4);
      std::memcpy(&pixel, actual.data() + at, 4);
      const auto in = Channels(old, packed), out = Channels(pixel, packed);
      float value[4] = {in[0] / color_max, in[1] / color_max, in[2] / color_max, in[3] / alpha_max};
      for (size_t i = 0; i < commands.size(); ++i) {
        const auto& c = commands.data()[i];
        float foreground[3] = {c.color.red, c.color.green, c.color.blue}, alpha = 0;
        if (c.kind == a::detail::Kind::kImage) {
          const auto ink = SampleSprite(commands, c, x + 0.5F, y + 0.5F);
          std::copy_n(ink.begin(), 3, foreground);
          alpha = ink[3];
        } else {
          alpha = c.color.alpha * Coverage(c, x + 0.5F, y + 0.5F);
        }
        if (alpha <= 0)
          continue;
        const float retained = value[3] * (1 - alpha), next_alpha = alpha + retained;
        for (int channel = 0; channel < 3; ++channel)
          value[channel] = (foreground[channel] * alpha + value[channel] * retained) / next_alpha;
        value[3] = next_alpha;
      }
      for (int c = 0; c < 4; ++c) {
        const int wanted = std::lround(std::clamp(value[c], 0.0F, 1.0F) * (c == 3 ? alpha_max : color_max));
        if (std::abs(static_cast<int>(out[c]) - wanted) > 1)
          throw std::runtime_error("CPU/GPU pixel mismatch at " + std::to_string(x) + "," + std::to_string(y));
      }
    }
    const size_t padding = 256 + y * image.view.pitch + image.view.width * 4;
    Check(
        std::equal(
            actual.begin() + padding,
            actual.begin() + 256 + (y + 1) * image.view.pitch,
            image.original.begin() + padding),
        "row pitch padding was overwritten");
  }
  Check(std::equal(actual.begin(), actual.begin() + 256, image.original.begin()), "leading guard overwritten");
  Check(std::equal(actual.end() - 256, actual.end(), image.original.end() - 256), "trailing guard overwritten");
}
void EmptyAndCommandBounds() {
  const uint64_t before = allocations.load();
  {
    a::Compositor compositor;
    a::CommandList commands;
    for (int i = 0; i < 100; ++i) {
      Check(commands.AddLine(0, 0, 30, 30, 2, {1, 0, 0, 0}), "alpha-zero command rejected");
      Check(commands.AddText(0, 0, 20, "87 skating", {1, 1, 1, 0}), "alpha-zero text rejected");
      Check(compositor.Render({}, commands, nullptr).status == a::RenderStatus::kOk, "empty invalid surface rejected");
      commands.Clear();
    }
    const auto& c = compositor.counters();
    Check(
        c.raster_launches == 0 && c.device_allocations == 0 && c.host_allocations == 0 && c.event_creations == 0 &&
            c.h2d_calls == 0 && c.h2d_bytes == 0 && c.empty_renders == 100,
        "empty GPU work");
  }
  Check(allocations.load() == before, "empty constructor/render allocated CPU memory");
  a::CommandList limited(2, 1);
  Check(!limited.AddText(0, 0, 24, "87", {1, 1, 1, 1}) && limited.empty(), "glyph cap was not atomic");
  Check(limited.AddLine(0, 0, 10, 10, 1, {1, 0, 0, 1}), "first priority command missing");
  Check(!limited.AddText(0, 0, 24, "87", {1, 1, 1, 1}) && limited.size() == 1, "text command cap changed prefix");
  Check(limited.AddDisc(10, 10, 2, {0, 1, 0, 1}) && !limited.AddDisc(20, 20, 2, {0, 0, 1, 1}), "command cap ignored");
  Check(!limited.AddText(0, 0, 24, "\n", {1, 1, 1, 1}), "control glyph accepted");
  Check(!limited.AddDisc(NAN, 10, 1, {1, 1, 1, 1}), "nonfinite command accepted");
  a::CommandList triangles;
  Check(!triangles.AddTriangle(0, 0, 1, 1, 2, 2, {1, 0, 0, 1}), "degenerate triangle accepted");
  Check(!triangles.AddTriangle(0, 0, 2, 0, NAN, 2, {1, 0, 0, 1}), "nonfinite triangle accepted");
  a::CommandList sprites;
  auto sprite = std::make_shared<std::vector<uint8_t>>(a::kMaximumImageSide * a::kMaximumImageSide * 4, 255);
  std::weak_ptr<const std::vector<uint8_t>> retained = sprite;
  for (int i = 0; i < a::kMaximumImages; ++i)
    Check(sprites.AddImage(0, 0, 1, 1, {sprite->data(), 128, 128, sprite}), "valid sprite rejected");
  Check(!sprites.AddImage(0, 0, 1, 1, {sprite->data(), 128, 128, sprite}), "sprite count cap ignored");
  Check(!sprites.AddImage(0, 0, 1, 1, {nullptr, 1, 1, sprite}), "null sprite pixels accepted");
  Check(!sprites.AddImage(0, 0, 1, 1, {sprite->data(), 129, 128, sprite}), "oversize sprite accepted");
  sprites.Clear();
  sprite.reset();
  Check(retained.expired() && sprites.images().empty(), "clear retained sprite ownership");
  std::cout << "empty_path cpu_allocations=0 device_allocations=0 uploads=0 launches=0\n";
}
void TriangleAndMappedPixels() {
  Stream stream;
  Image image(32, 24, a::PixelFormat::kRgba8);
  a::CommandList triangles;
  // Two opposite-winding triangles share a diagonal through pixel centers.
  // Their union must be one translucent rectangle, with no crack/double blend.
  Check(triangles.AddTriangle(8, 6, 24, 6, 24, 18, {1, 0, 0, .5F}), "triangle rejected");
  Check(triangles.AddTriangle(8, 6, 8, 18, 24, 18, {1, 0, 0, .5F}), "reversed triangle rejected");
  a::CommandList rectangle;
  rectangle.AddFill(8, 6, 24, 18, {1, 0, 0, .5F});
  for (float scale : {1.0F, 2.0F, .5F}) {
    image.Reset(stream.value);
    a::Compositor renderer;
    Check(
        renderer.RenderMapped(image.view, 32 * scale, 24 * scale, triangles, stream.value).launched,
        "mapped triangles suppressed");
    const auto actual = image.Read(stream.value);
    image.Reset(stream.value);
    a::Compositor reference;
    Check(
        reference.RenderMapped(image.view, 32 * scale, 24 * scale, rectangle, stream.value).launched,
        "mapped rectangle suppressed");
    Check(actual == image.Read(stream.value), "triangles cracked or blended a shared edge twice");
  }
  a::Compositor invalid;
  Check(
      invalid.RenderMapped(image.view, NAN, 24, triangles, stream.value).status == a::RenderStatus::kInvalidArgument,
      "nonfinite source extent accepted");
  Check(
      invalid.RenderMapped(image.view, 32, 0, triangles, stream.value).status == a::RenderStatus::kInvalidArgument,
      "zero source extent accepted");
  std::cout << "triangles shared_edge_once=1 winding_independent=1 mapped_extents=3\n";
}
void PixelTests() {
  Stream stream;
  for (const auto format : {a::PixelFormat::kRgba8, a::PixelFormat::kRgb10A2}) {
    Image image(67, 53, format);
    a::Compositor compositor;
    a::CommandList commands;
    commands.AddFill(-20, -20, 20.2F, 15.3F, {0.4F, 0.7F, 0.3F, 0.35F});
    commands.AddLine(-100, -100, 100, 100, 3.5F, {1, 0, 0, 0.65F});
    commands.AddLine(10, 40, 66, 0, 1.2F, {0, 1, 0, 0.45F});
    commands.AddDisc(31.3F, 28.7F, 14.5F, {0, 0, 1, 0.6F});
    commands.AddRectangle(20, 15, 80, 45, 3, {0.8F, 0.2F, 0.7F, 0.5F});
    commands.AddLine(10.5F, 8.5F, 10.5F, 8.5F, 5, {1, 1, 0, 1});
    commands.AddRectangle(-40, -40, 100, 100, 1, {1, 0, 1, 1}); // entirely off-screen border
    auto sprite = std::make_shared<std::vector<uint8_t>>(
        std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 255, 255, 255, 255, 0});
    Check(commands.AddImage(24, 4, 34, 14, {sprite->data(), 2, 2, sprite}), "sprite rejected");
    auto second_sprite = std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{0, 0, 255, 255});
    Check(commands.AddImage(34, 4, 44, 14, {second_sprite->data(), 1, 1, second_sprite}), "second sprite rejected");
    image.Reset(stream.value);
    auto first = compositor.Render(image.view, commands, stream.value);
    Check(first.status == a::RenderStatus::kOk && first.launched, "pixel render failed");
    auto result = image.Read(stream.value);
    CheckPixels(image, commands, result);
    image.Reset(stream.value);
    auto second = compositor.Render(image.view, commands, stream.value);
    Check(second.launched && image.Read(stream.value) == result, "overlap order is nondeterministic");
    image.Reset(stream.value);
    const auto third = compositor.Render(image.view, commands, stream.value);
    Check(
        third.upload_bytes == second.upload_bytes && image.Read(stream.value) == result, "third sprite slot differed");
    image.Reset(stream.value);
    const auto fourth = compositor.Render(image.view, commands, stream.value);
    Check(
        fourth.upload_bytes + 20 == third.upload_bytes && image.Read(stream.value) == result,
        "unchanged sprite was uploaded again");
    const auto before = compositor.counters();
    a::CommandList offscreen;
    offscreen.AddDisc(-100, -100, 1, {1, 1, 1, 1});
    Check(!compositor.Render(image.view, offscreen, stream.value).launched, "offscreen raster launched");
    Check(compositor.counters().h2d_calls == before.h2d_calls, "offscreen command uploaded");
    Stream other;
    Check(
        compositor.Render(image.view, commands, other.value).status == a::RenderStatus::kInvalidArgument,
        "cross-stream reuse accepted");
    Cuda(cudaStreamSynchronize(stream.value));
  }
  std::cout << "pixel_tests rgba8/rgb10a2 pitch clipping guard overlap source_over deterministic passed\n";
}
void SpriteCacheIdentity() {
  Stream stream;
  Image image(8, 8, a::PixelFormat::kRgba8);
  auto pixels =
      std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255});
  a::Compositor compositor;
  const auto draw = [&](const uint8_t* rgba, uint32_t width) {
    a::CommandList commands;
    Check(commands.AddImage(0, 0, width, 1, {rgba, width, 1, pixels}), "cache sprite rejected");
    Check(compositor.Render(image.view, commands, stream.value).launched, "cache sprite render failed");
    return image.Read(stream.value);
  };
  const auto red = draw(pixels->data(), 1);
  Check(red[256] == 255 && red[257] == 0 && red[258] == 0, "initial cache sprite changed");
  const auto green = draw(pixels->data() + 4, 1);
  Check(green[256] == 0 && green[257] == 255 && green[258] == 0, "same-owner sprite pointer was cached");
  const auto wide = draw(pixels->data() + 4, 2);
  Check(wide[256] == 0 && wide[257] == 255 && wide[258] == 0, "resized sprite changed its first pixel");
  Check(wide[260] == 0 && wide[261] == 0 && wide[262] == 255, "same-owner sprite dimensions were cached");
}
void MissingFontSpriteUpload() {
  Stream stream;
  Image image(16, 16, a::PixelFormat::kRgba8);
  image.Reset(stream.value);
  auto pixels =
      std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255});
  a::Compositor compositor({}, "/not-present/hstream-test-font.ttf");
  a::CommandList commands;
  for (int i = 0; i < 6; ++i) {
    commands.Clear();
    const uint32_t width = i % 2 + 1;
    Check(commands.AddImage(0, 0, width, 1, {pixels->data(), width, 1, pixels}), "missing-font sprite rejected");
    Check(commands.AddText(0, 4, 10, "1", {1, 1, 1, 1}), "missing-font text rejected");
    Check(
        compositor.Render(image.view, commands, stream.value).status == a::RenderStatus::kFontUnavailable,
        "missing font did not suppress changing sprites");
  }
  Check(compositor.counters().h2d_calls == 0, "missing font uploaded sprite or command bytes");
  Check(image.Read(stream.value) == image.original, "missing font changed output pixels");
}
void EncoderFormatTests() {
  Stream stream;
  for (auto format : {a::PixelFormat::kI420, a::PixelFormat::kP010, a::PixelFormat::kNv12}) {
    const bool ten_bit = format == a::PixelFormat::kP010;
    const bool split_uv = format == a::PixelFormat::kI420;
    constexpr unsigned width = 64, height = 32;
    const size_t y_pitch = width * (ten_bit ? 2U : 1U) + 16;
    const size_t uv_width = split_uv ? width / 2U : width * (ten_bit ? 2U : 1U);
    const size_t uv_pitch = uv_width + 16;
    const size_t y_bytes = y_pitch * height;
    const size_t uv_bytes = uv_pitch * (height / 2);
    const size_t bytes = y_bytes + uv_bytes * (split_uv ? 2U : 1U);
    std::vector<uint8_t> original(bytes, 0xa5);
    for (unsigned y = 0; y < height; ++y)
      for (unsigned x = 0; x < width; ++x) {
        if (ten_bit) {
          const uint16_t value = 64U << 6;
          std::memcpy(original.data() + y * y_pitch + x * 2, &value, 2);
        } else {
          original[y * y_pitch + x] = 16;
        }
      }
    for (unsigned y = 0; y < height / 2; ++y)
      for (unsigned x = 0; x < width / 2; ++x) {
        if (ten_bit) {
          const uint16_t value = 512U << 6;
          std::memcpy(original.data() + y_bytes + y * uv_pitch + x * 4, &value, 2);
          std::memcpy(original.data() + y_bytes + y * uv_pitch + x * 4 + 2, &value, 2);
        } else if (!split_uv) {
          original[y_bytes + y * uv_pitch + 2 * x] = 128;
          original[y_bytes + y * uv_pitch + 2 * x + 1] = 128;
        } else {
          original[y_bytes + y * uv_pitch + x] = 128;
          original[y_bytes + uv_bytes + y * uv_pitch + x] = 128;
        }
      }
    uint8_t* device = nullptr;
    Cuda(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&device), bytes));
    Cuda(cudaMemcpyAsync(device, original.data(), bytes, cudaMemcpyHostToDevice, stream.value));
    a::ImageView image{device, y_pitch, width, height, format};
    image.chroma = device + y_bytes;
    image.chroma_pitch = uv_pitch;
    if (split_uv) {
      image.chroma_v = device + y_bytes + uv_bytes;
      image.chroma_v_pitch = uv_pitch;
    }
    a::CommandList commands;
    auto red = std::make_shared<std::vector<uint8_t>>(16 * 8 * 4, 255);
    for (size_t i = 0; i < red->size(); i += 4)
      (*red)[i + 1] = (*red)[i + 2] = 0;
    Check(commands.AddImage(4, 4, 20, 12, {red->data(), 16, 8, red}), "encoder sprite fixture failed");
    a::Compositor compositor;
    if (format == a::PixelFormat::kNv12) {
      auto truncated = image;
      truncated.chroma_pitch = width - 1;
      Check(
          compositor.Render(truncated, commands, stream.value).status == a::RenderStatus::kInvalidArgument,
          "NV12 UV row must contain both components");
    }
    Check(
        compositor.Render(image, commands, stream.value).status == a::RenderStatus::kOk,
        "encoder format watermark render failed");
    std::vector<uint8_t> actual(bytes);
    Cuda(cudaMemcpyAsync(actual.data(), device, bytes, cudaMemcpyDeviceToHost, stream.value));
    Cuda(cudaStreamSynchronize(stream.value));
    hm::gpu::FreeDeviceReady(device);
    Check(actual[0] == original[0], "encoder watermark modified a pixel outside its rectangle");
    const auto luma = [&](const std::vector<uint8_t>& data) {
      const size_t at = 4 * y_pitch + 4 * (ten_bit ? 2U : 1U);
      if (!ten_bit)
        return unsigned(data[at]);
      uint16_t value;
      std::memcpy(&value, data.data() + at, 2);
      return unsigned(value >> 6);
    };
    Check(
        luma(actual) != luma(original),
        ("encoder watermark did not modify luma: actual=" + std::to_string(luma(actual)) +
         " original=" + std::to_string(luma(original)))
            .c_str());
    Check(
        actual
                [y_bytes + 2 * uv_pitch +
                 (split_uv      ? 2U
                      : ten_bit ? 8U
                                : 4U)] !=
            original
                [y_bytes + 2 * uv_pitch +
                 (split_uv      ? 2U
                      : ten_bit ? 8U
                                : 4U)],
        "encoder watermark did not modify chroma");
    if (format == a::PixelFormat::kNv12) {
      for (unsigned y = 0; y < height / 2; ++y)
        for (size_t x = 0; x < uv_pitch; ++x) {
          const size_t index = y_bytes + y * uv_pitch + x;
          const bool marked = y >= 2 && y < 6 && x >= 4 && x < 20;
          Check(
              actual[index] == (marked ? (x % 2 ? 240 : 102) : original[index]),
              "Incorrect interleaved NV12 chroma or row padding");
        }
    }
    for (unsigned y = 0; y < height; ++y)
      Check(
          std::equal(
              actual.begin() + y * y_pitch + width * (ten_bit ? 2U : 1U),
              actual.begin() + (y + 1) * y_pitch,
              original.begin() + y * y_pitch + width * (ten_bit ? 2U : 1U)),
          "encoder watermark overwrote row padding");
  }
  std::cout << "encoder_formats i420/nv12/p010 sparse watermark passed\n";
}
// Independent code-value checks on explicit P010 matrix/range. Readback is
// confined to this small synthetic test, never the preview implementation.
void ExplicitYuvTests() {
  Stream stream;
  constexpr unsigned width = 16, height = 16, pitch = 40;
  constexpr size_t bytes = pitch * height * 3 / 2;
  uint8_t* device = nullptr;
  Cuda(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&device), bytes));
  a::ImageView image{device, pitch, width, height, a::PixelFormat::kP010};
  image.chroma = device + pitch * height;
  image.chroma_pitch = pitch;
  image.explicit_yuv_encoding = true;
  a::Compositor compositor;
  for (const auto weights :
       {std::array<float, 2>{.2126F, .0722F},
        std::array<float, 2>{.299F, .114F},
        std::array<float, 2>{.2627F, .0593F}}) {
    for (const bool full : {false, true}) {
      image.yuv_encoding = {
          weights[0], weights[1], full ? 0.F : 64.F, full ? 1023.F : 876.F, 512.F, full ? 1023.F : 896.F};
      for (const auto rgb : {a::Color{1, 0, 0, 1}, a::Color{0, 1, 0, 1}, a::Color{0, 0, 1, 1}}) {
        std::vector<uint8_t> original(bytes, 0xa5), actual(bytes);
        for (unsigned y = 0; y < height + height / 2; ++y) {
          for (unsigned x = 0; x < width; ++x) {
            const uint16_t value = (y < height ? 200 : 512) << 6;
            std::memcpy(original.data() + y * pitch + x * 2, &value, 2);
          }
        }
        Cuda(cudaMemcpyAsync(device, original.data(), bytes, cudaMemcpyHostToDevice, stream.value));
        a::CommandList commands;
        commands.AddFill(3, 3, 9, 9, rgb); // Includes partially covered chroma blocks.
        Check(compositor.Render(image, commands, stream.value).launched, "explicit YUV overlay failed");
        Cuda(cudaMemcpyAsync(actual.data(), device, bytes, cudaMemcpyDeviceToHost, stream.value));
        Cuda(cudaStreamSynchronize(stream.value));
        const auto code = [&](unsigned row, unsigned x) {
          uint16_t value;
          std::memcpy(&value, actual.data() + row * pitch + x * 2, 2);
          Check(!(value & 63), "P010 low bits changed");
          return value >> 6;
        };
        const double luma = weights[0] * rgb.red + (1.0 - weights[0] - weights[1]) * rgb.green + weights[1] * rgb.blue;
        const double target_y = (full ? 0 : 64) + (full ? 1023 : 876) * luma;
        const double target_u = 512 + (full ? 1023 : 896) * (rgb.blue - luma) / (2 * (1 - weights[1]));
        const double target_v = 512 + (full ? 1023 : 896) * (rgb.red - luma) / (2 * (1 - weights[0]));
        for (unsigned y = 0; y < height; ++y)
          for (unsigned x = 0; x < width; ++x) {
            const auto expected = x >= 3 && x < 9 && y >= 3 && y < 9 ? std::lround(target_y) : 200;
            Check(std::abs(code(y, x) - expected) <= 1, "explicit YUV luma differs");
          }
        for (unsigned y = 0; y < height; y += 2)
          for (unsigned x = 0; x < width; x += 2) {
            unsigned covered = 0;
            for (unsigned j = 0; j < 2; ++j)
              for (unsigned i = 0; i < 2; ++i)
                covered += x + i >= 3 && x + i < 9 && y + j >= 3 && y + j < 9;
            const double alpha = covered / 4.0;
            Check(
                std::abs(code(height + y / 2, x) - std::lround(512 * (1 - alpha) + target_u * alpha)) <= 1 &&
                    std::abs(code(height + y / 2, x + 1) - std::lround(512 * (1 - alpha) + target_v * alpha)) <= 1,
                "explicit YUV chroma differs");
          }
        for (unsigned row = 0; row < height + height / 2; ++row)
          Check(
              std::equal(
                  actual.begin() + row * pitch + width * 2,
                  actual.begin() + (row + 1) * pitch,
                  original.begin() + row * pitch + width * 2),
              "explicit YUV padding changed");
      }
    }
  }
  a::CommandList commands;
  commands.AddFill(0, 0, 4, 4, {1, 1, 1, 1});
  image.yuv_encoding.y_range = -1;
  Check(
      compositor.Render(image, commands, stream.value).status == a::RenderStatus::kInvalidArgument,
      "invalid explicit colorimetry accepted");
  Cuda(cudaStreamSynchronize(stream.value));
  Cuda(hm::gpu::FreeDeviceReady(device));
}

void CapacityAndText() {
  Stream stream;
  Image image(128, 96, a::PixelFormat::kRgba8);
  a::CommandList full;
  full.AddFill(0, 0, 128, 96, {1, 0, 0, 1});
  for (const a::Limits limits :
       {a::Limits{1, a::kMaximumTileReferences, a::kMaximumUploadBytes},
        a::Limits{a::kMaximumActiveTiles, 1, a::kMaximumUploadBytes},
        a::Limits{a::kMaximumActiveTiles, a::kMaximumTileReferences, 1}}) {
    a::Compositor compositor(limits);
    image.Reset(stream.value);
    Check(compositor.Render(image.view, full, stream.value).status == a::RenderStatus::kCapacity, "capacity accepted");
    Check(image.Read(stream.value) == image.original, "suppressed overlay mutated video");
    Check(compositor.counters().device_allocations == 0 && compositor.counters().h2d_calls == 0, "overflow GPU work");
  }
  a::CommandList text;
  text.AddText(3, -3, 48, "87", {1, 0, 0, 1});
  text.AddText(0, 50, 24, "skating", {0, 1, 0, 1});
  std::vector<float> glyph_reference;
  size_t atlas_bytes = 0;
  for (const auto format : {a::PixelFormat::kRgba8, a::PixelFormat::kRgb10A2}) {
    const bool packed = format == a::PixelFormat::kRgb10A2;
    Image text_image(128, 96, format);
    const uint32_t black = packed ? 0xc0000000U : 0xff000000U;
    for (unsigned y = 0; y < text_image.view.height; ++y)
      for (unsigned x = 0; x < text_image.view.width; ++x)
        std::memcpy(text_image.original.data() + 256 + y * text_image.view.pitch + x * 4, &black, 4);
    a::Compositor compositor;
    text_image.Reset(stream.value);
    auto first = compositor.Render(text_image.view, text, stream.value);
    Check(
        first.launched && first.glyph_upload_bytes > 0 && first.glyph_upload_bytes <= a::kMaximumAtlasBytes,
        "bounded glyph atlas did not initialize");
    atlas_bytes = first.glyph_upload_bytes;
    const auto pixels = text_image.Read(stream.value);
    size_t changed = 0, reference_index = 0;
    for (unsigned y = 0; y < text_image.view.height; ++y) {
      for (unsigned x = 0; x < text_image.view.width; ++x) {
        uint32_t pixel;
        std::memcpy(&pixel, pixels.data() + 256 + y * text_image.view.pitch + x * 4, 4);
        changed += pixel != black;
        const auto channels = Channels(pixel, packed);
        Check(channels[3] == (packed ? 3U : 255U) && channels[2] == 0, "glyph alpha or channel packing changed");
        for (int channel = 0; channel < 3; ++channel) {
          const float normalized = channels[channel] / (packed ? 1023.0F : 255.0F);
          if (!packed)
            glyph_reference.push_back(normalized);
          else
            Check(
                std::abs(normalized - glyph_reference[reference_index++]) < 0.003F,
                "RGBA8/RGB10A2 glyph coverage or colors differ");
        }
        if (x >= 112 || y >= 74)
          Check(pixel == black, "glyph escaped its destination rectangle");
      }
      const size_t padding = 256 + y * text_image.view.pitch + text_image.view.width * 4;
      Check(
          std::equal(
              pixels.begin() + padding,
              pixels.begin() + 256 + (y + 1) * text_image.view.pitch,
              text_image.original.begin() + padding),
          "glyph overwrote row padding");
    }
    Check(changed > 300, "glyph atlas did not draw visible text");
    Check(
        std::equal(pixels.begin(), pixels.begin() + 256, text_image.original.begin()) &&
            std::equal(pixels.end() - 256, pixels.end(), text_image.original.end() - 256),
        "glyph overwrote allocation guards");
    text_image.Reset(stream.value);
    auto second = compositor.Render(text_image.view, text, stream.value);
    Check(
        second.launched && second.glyph_upload_bytes == 0 && text_image.Read(stream.value) == pixels,
        "glyph cache changed");
    Cuda(cudaStreamSynchronize(stream.value));
  }
  std::cout << "capacity_tests commands glyphs tiles refs bytes passed; paired_format_glyphs=1 glyph_atlas_bytes="
            << atlas_bytes << '\n';
}
void BusyOwnership() {
  Stream stream;
  Image image(64, 64, a::PixelFormat::kRgba8);
  a::Compositor compositor;
  a::CommandList commands;
  commands.AddFill(0, 0, 64, 64, {1, 0, 0, 1});
  image.Reset(stream.value);
  for (int i = 0; i < 3; ++i) {
    Check(compositor.Render(image.view, commands, stream.value).launched, "slot warmup failed");
    Cuda(cudaStreamSynchronize(stream.value));
  }
  const auto before = compositor.counters();
  std::atomic_bool release{false};
  Cuda(cudaLaunchHostFunc(
      stream.value,
      +[](void* p) {
        while (!static_cast<std::atomic_bool*>(p)->load(std::memory_order_acquire))
          std::this_thread::yield();
      },
      &release));
  std::array<a::RenderResult, 4> results;
  for (auto& result : results)
    result = compositor.Render(image.view, commands, stream.value);
  commands.Clear(); // in-flight H2D must retain the old command bytes
  commands.AddFill(0, 0, 64, 64, {0, 1, 0, 1});
  release.store(true, std::memory_order_release);
  auto pixels = image.Read(stream.value);
  for (int i = 0; i < 3; ++i)
    Check(results[i].launched, "available pinned slot not used");
  Check(results[3].status == a::RenderStatus::kBusy && !results[3].launched, "busy slot overwritten");
  Check(pixels[256] == 255 && pixels[257] == 0, "caller command mutation reached in-flight GPU upload");
  Check(
      compositor.counters().device_allocations == before.device_allocations &&
          compositor.counters().host_allocations == before.host_allocations,
      "warm path allocated");
  // playcropper answers kBusy by synchronizing and rendering again. Nothing
  // reaches that today - hmstitcher emits one frame per batch - but its fence
  // spans the batch on x86, so a wider one would. Keep the property the retry
  // assumes honest: a ring that reported kBusy has to become usable once its
  // slots retire.
  Cuda(cudaStreamSynchronize(stream.value));
  const auto retried = compositor.Render(image.view, commands, stream.value);
  Check(retried.status == a::RenderStatus::kOk && retried.launched, "retired slots were not reused after kBusy");
  Cuda(cudaStreamSynchronize(stream.value));
  std::cout << "async_ownership busy_suppression=1 command_reuse_safe=1 warm_allocations=0 busy_retry_recovers=1\n";
}
void People(a::CommandList* commands, unsigned width, unsigned height) {
  constexpr float joints[17][2] = {
      {.5F, .07F},
      {.45F, .06F},
      {.55F, .06F},
      {.4F, .08F},
      {.6F, .08F},
      {.3F, .25F},
      {.7F, .25F},
      {.15F, .4F},
      {.85F, .4F},
      {.05F, .55F},
      {.95F, .55F},
      {.35F, .55F},
      {.65F, .55F},
      {.3F, .75F},
      {.7F, .75F},
      {.25F, .97F},
      {.75F, .97F}};
  constexpr int edges[][2] = {
      {0, 1},
      {0, 2},
      {1, 3},
      {2, 4},
      {5, 6},
      {5, 7},
      {7, 9},
      {6, 8},
      {8, 10},
      {5, 11},
      {6, 12},
      {11, 12},
      {11, 13},
      {13, 15},
      {12, 14},
      {14, 16},
      {0, 5},
      {0, 6},
      {3, 5}};
  const float scale = width / 1920.0F;
  for (int person = 0; person < 32; ++person) {
    const float left = (person % 8) * width / 8.0F + 30 * scale;
    const float top = (person / 8) * height / 4.0F + 10 * scale;
    const float w = 110 * scale, h = 190 * scale;
    const a::Color color{
        (person % 3) == 0 ? .9F : .2F, (person % 3) == 1 ? .8F : .2F, (person % 3) == 2 ? .9F : .2F, 1};
    commands->AddRectangle(left, top, left + w, top + h, 2 * scale, color);
    for (const auto& edge : edges)
      commands->AddLine(
          left + joints[edge[0]][0] * w,
          top + joints[edge[0]][1] * h,
          left + joints[edge[1]][0] * w,
          top + joints[edge[1]][1] * h,
          2.5F * scale,
          color);
    for (const auto& joint : joints)
      commands->AddDisc(left + joint[0] * w, top + joint[1] * h, 3 * scale, color);
    commands->AddText(left, top + h, 20 * scale, "87 skating", color);
  }
  Check(commands->rejected() == 0, "32-player fixture overflowed commands");
}
float Percentile(std::vector<float> values, float q) {
  std::sort(values.begin(), values.end());
  return values[static_cast<size_t>(q * (values.size() - 1))];
}
void Benchmark(unsigned width, unsigned height, a::PixelFormat format) {
  Stream stream;
  Image image(width, height, format);
  a::Compositor compositor;
  a::CommandList commands;
  People(&commands, width, height);
  a::TimingEvents timing;
  Cuda(cudaEventCreate(&timing.before_upload));
  Cuda(cudaEventCreate(&timing.before_raster));
  Cuda(cudaEventCreate(&timing.after_raster));
  image.Reset(stream.value);
  const auto warm_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  for (int i = 0; i < 8 || std::chrono::steady_clock::now() < warm_until; ++i) {
    Check(compositor.Render(image.view, commands, stream.value).launched, "fixture warmup failed");
    Cuda(cudaStreamSynchronize(stream.value));
  }
  const auto before = compositor.counters();
  std::vector<float> raster, upload_and_raster, cpu, build, wall;
  a::RenderResult result;
  for (int i = 0; i < 200; ++i) {
    const uint64_t allocations_before = allocations.load();
    const auto frame_start = std::chrono::steady_clock::now();
    commands.Clear();
    People(&commands, width, height);
    const auto start = std::chrono::steady_clock::now();
    result = compositor.Render(image.view, commands, stream.value, &timing);
    const auto stop = std::chrono::steady_clock::now();
    Check(allocations.load() == allocations_before, "warmed command building/binning allocated CPU memory");
    Check(result.launched && result.glyph_upload_bytes == 0, "warmed fixture suppressed or reuploaded glyphs");
    Cuda(cudaEventSynchronize(timing.after_raster));
    const auto complete = std::chrono::steady_clock::now();
    float kernel_ms, total_ms;
    Cuda(cudaEventElapsedTime(&kernel_ms, timing.before_raster, timing.after_raster));
    Cuda(cudaEventElapsedTime(&total_ms, timing.before_upload, timing.after_raster));
    raster.push_back(kernel_ms * 1000);
    upload_and_raster.push_back(total_ms * 1000);
    cpu.push_back(std::chrono::duration<float, std::micro>(stop - start).count());
    build.push_back(std::chrono::duration<float, std::micro>(start - frame_start).count());
    wall.push_back(std::chrono::duration<float, std::micro>(complete - frame_start).count());
  }
  const auto& after = compositor.counters();
  Check(
      after.device_allocations == before.device_allocations && after.host_allocations == before.host_allocations,
      "benchmark allocated on warm path");
  Check(
      after.h2d_calls - before.h2d_calls == 200 && after.raster_launches - before.raster_launches == 200,
      "expected one upload and kernel per frame");
  std::cout << "benchmark width=" << width << " height=" << height
            << " format=" << (format == a::PixelFormat::kRgba8 ? "rgba8" : "rgb10a2")
            << " players=32 commands=" << result.commands << " active_tiles=" << result.active_tiles
            << " refs=" << result.tile_references << " upload_bytes=" << result.upload_bytes
            << " atlas_bytes=" << after.glyph_upload_bytes
            << " warmed_allocations=0 warmed_cpu_allocations=0 kernel_us_p50=" << Percentile(raster, .5F)
            << " kernel_us_p95=" << Percentile(raster, .95F)
            << " upload_kernel_us_p50=" << Percentile(upload_and_raster, .5F)
            << " cpu_build_us_p50=" << Percentile(build, .5F) << " cpu_bin_submit_us_p50=" << Percentile(cpu, .5F)
            << " completion_wall_us_p50=" << Percentile(wall, .5F)
            << " completion_wall_us_p95=" << Percentile(wall, .95F) << " device_bytes=" << after.device_bytes
            << " pinned_bytes=" << after.pinned_host_bytes << '\n';
  Cuda(cudaEventDestroy(timing.before_upload));
  Cuda(cudaEventDestroy(timing.before_raster));
  Cuda(cudaEventDestroy(timing.after_raster));
  Cuda(cudaStreamSynchronize(stream.value));
}
} // namespace
int main(int argc, char** argv) {
  try {
    EmptyAndCommandBounds();
    if (argc == 2 && std::string(argv[1]) == "--cpu-only")
      return 0;
    PixelTests();
    SpriteCacheIdentity();
    MissingFontSpriteUpload();
    TriangleAndMappedPixels();
    EncoderFormatTests();
    ExplicitYuvTests();
    CapacityAndText();
    BusyOwnership();
    if (argc == 2 && std::string(argv[1]) == "--benchmark")
      for (auto format : {a::PixelFormat::kRgba8, a::PixelFormat::kRgb10A2}) {
        Benchmark(1920, 1080, format);
        Benchmark(3840, 2160, format);
      }
    std::cout << "Analytics overlay checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
