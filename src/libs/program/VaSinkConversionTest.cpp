#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/VaSinkConversion.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool pass, const std::string& message) {
  if (!pass)
    throw std::runtime_error(message);
}
void Hip(hipError_t result) {
  Check(result == hipSuccess, hipGetErrorString(result));
}
struct Stream {
  hipStream_t stream{};
  Stream() {
    Hip(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking));
  }
  ~Stream() {
    (void)hipStreamDestroy(stream);
  }
};

void Test(bool ten) {
  using hm::gpu::RgbResizeFilter;
  Stream worker;
  GstVideoInfo info{};
  Check(gst_video_info_set_format(&info, ten ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, 32, 16), "VA info");
  info.fps_n = 30;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "VA color");
  auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
  Check(pool.ok(), pool.status().ToString());
  auto acquired = (*pool)->Acquire();
  Check(acquired.ok(), acquired.status().ToString());
  std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> dest(*acquired, gst_buffer_unref);
  const GstVideoColorimetry rgb{
      GST_VIDEO_COLOR_RANGE_0_255, GST_VIDEO_COLOR_MATRIX_RGB, info.colorimetry.transfer, info.colorimetry.primaries};

  NvBufSurfaceCreateParams params{};
  params.width = 67;
  params.height = 33;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  params.colorFormat = ten ? NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
  NvBufSurface* allocated = nullptr;
  Check(!NvBufSurfaceCreate(&allocated, 1, &params), "allocate HIP input");
  std::unique_ptr<NvBufSurface, decltype(&NvBufSurfaceDestroy)> src(allocated, NvBufSurfaceDestroy);
  const std::vector<uint32_t> red(params.width * params.height, ten ? 1023 : 255);
  const auto& entry = src->surfaceList[0];
  Hip(hipMemcpy2DAsync(
      entry.dataPtr,
      entry.pitch,
      red.data(),
      params.width * 4,
      params.width * 4,
      params.height,
      hipMemcpyHostToDevice,
      worker.stream));
  auto submit = [&](const GstVideoColorimetry& color) {
    return hm::playcropper::ConvertToVaSinkSurface(
        *src, color, dest.get(), info, RgbResizeFilter::kArea, worker.stream);
  };
  Check(!submit(rgb).ok(), "reject an unfilled surface");
  src->numFilled = 1;
  auto other = rgb;
  other.transfer = GST_VIDEO_TRANSFER_SRGB;
  Check(!submit(other).ok(), "reject transfer mismatch");
  gst_buffer_ref(dest.get());
  Check(!submit(rgb).ok(), "reject a shared VA output");
  gst_buffer_unref(dest.get());
  {
    auto imported = submit(rgb);
    Check(imported.ok(), imported.status().ToString());
    Check(!gst_buffer_is_writable(dest.get()), "retain VA owner across conversion and overlay");
    // The first sample is an overlay; submission on this stream must follow
    // all writes from the converter, and be covered by the same fence.
    Hip(hipMemsetAsync((*imported)->plane(0).data, 0, ten ? 2 : 1, worker.stream));
    Check((*imported)->Complete().ok(), "complete conversion and overlay");
  }
  Check(gst_buffer_is_writable(dest.get()), "release import before VA consumer");
  auto final = hm::gpu::VaHipFrame::Import(dest.get(), worker.stream, hm::gpu::VaHipFrame::Access::kRead);
  Check(final.ok(), final.status().ToString());
  for (int plane = 0; plane < 2; ++plane) {
    const size_t row = info.width * (ten ? 2 : 1);
    const auto& pixels = (*final)->plane(plane);
    std::vector<uint8_t> bytes(row * pixels.height);
    Hip(hipMemcpy2D(bytes.data(), row, pixels.data, pixels.pitch, row, pixels.height, hipMemcpyDeviceToHost));
    for (size_t i = 0; i < pixels.height * info.width; ++i) {
      const unsigned code = ten ? (bytes[i * 2] | (bytes[i * 2 + 1] << 8)) >> 6 : bytes[i];
      // BT.709 limited red, plus the overwrite of the first luma sample.
      const unsigned expected = plane ? (i % 2 ? (ten ? 960 : 240) : (ten ? 409 : 102)) : (i ? (ten ? 250 : 63) : 0);
      Check(code == expected, "scaled VA sink value or overlay differs");
    }
  }
  Check((*final)->Complete().ok(), "complete read");
  final->reset();
  // A two-axis impulse image makes the archive filters distinguishable at
  // fractional offsets and at the clamped edges of the real VA surface.
  const unsigned bits = ten ? 10 : 8, scale = ten ? 4 : 1;
  std::vector<uint32_t> impulses(params.width * params.height);
  for (unsigned y = 0; y < params.height; ++y)
    for (unsigned x = 0; x < params.width; ++x) {
      const unsigned value = scale *
          (100 +
           (x == 0        ? 42
                : x == 19 ? 64
                          : 0) +
           (y == params.height - 1 ? 27
                : y == 11          ? 45
                                   : 0));
      impulses[y * params.width + x] = value | (value << bits) | (value << (2 * bits));
    }
  Hip(hipMemcpy2DAsync(
      entry.dataPtr,
      entry.pitch,
      impulses.data(),
      params.width * 4,
      params.width * 4,
      params.height,
      hipMemcpyHostToDevice,
      worker.stream));
  for (bool lanczos : {false, true}) {
    const auto method = hm::program::ParseArchiveInterpolation(lanczos ? "algo-3" : "bicubic");
    Check(method.has_value(), "parse configured archive method");
    const auto filter = hm::playcropper::VaArchiveFilter(*method);
    Check(filter.ok(), filter.status().ToString());
    auto written = hm::playcropper::ConvertToVaSinkSurface(*src, rgb, dest.get(), info, *filter, worker.stream);
    Check(written.ok(), written.status().ToString());
    Check((*written)->Complete().ok(), "finish archive filter");
    written->reset();
    auto read = hm::gpu::VaHipFrame::Import(dest.get(), worker.stream, hm::gpu::VaHipFrame::Access::kRead);
    Check(read.ok(), read.status().ToString());
    for (unsigned plane = 0; plane < 2; ++plane) {
      const auto& pixels = (*read)->plane(plane);
      const auto row = info.width * (ten ? 2u : 1u);
      std::vector<uint8_t> bytes(row * pixels.height);
      Hip(hipMemcpy2D(bytes.data(), row, pixels.data, pixels.pitch, row, pixels.height, hipMemcpyDeviceToHost));
      for (unsigned y = 0; y < pixels.height; ++y)
        for (int x = 0; x < info.width; ++x) {
          const size_t i = y * info.width + x;
          const int got = ten ? (bytes[2 * i] | (bytes[2 * i + 1] << 8)) >> 6 : bytes[i];
          const auto weight = [lanczos](int s, int size, int p, int target) {
            return hm::gpu::testing::InterpolationWeight(lanczos, s, size, p, target);
          };
          const auto gray = scale *
              (100 + 42 * weight(0, params.width, x, info.width) + 64 * weight(19, params.width, x, info.width) +
               27 * weight(params.height - 1, params.height, y, info.height) +
               45 * weight(11, params.height, y, info.height));
          const long expected =
              plane ? 128 * scale : std::lround(16 * scale + 219 * scale * gray / (ten ? 1023. : 255.));
          Check(std::abs(got - expected) <= 1, "archive filter VA sample differs from CPU reference");
        }
    }
    Check((*read)->Complete().ok(), "finish filtered VA check");
  }
  hm::playcropper::VaArchiveWatermark mark;
  for (int reuse = 0; reuse < 2; ++reuse) {
    auto marked = hm::playcropper::ConvertToVaSinkSurface(
        *src, rgb, dest.get(), info, RgbResizeFilter::kArea, worker.stream, &mark);
    Check(marked.ok(), marked.status().ToString());
    Check((*marked)->Complete().ok(), "complete stitched archive mark");
    marked->reset();
    auto read = hm::gpu::VaHipFrame::Import(dest.get(), worker.stream, hm::gpu::VaHipFrame::Access::kRead);
    Check(read.ok(), read.status().ToString());
    const auto& uv = (*read)->plane(1);
    const size_t row = info.width * (ten ? 2u : 1u);
    std::vector<uint8_t> pixels(row * uv.height);
    Hip(hipMemcpy2D(pixels.data(), row, uv.data, uv.pitch, row, uv.height, hipMemcpyDeviceToHost));
    int colored = 0;
    for (unsigned y = 0; y < uv.height; ++y) {
      const auto code = [&](int x) {
        const size_t offset = y * row + x * (ten ? 2u : 1u);
        return ten ? (pixels[offset] | (pixels[offset + 1] << 8)) >> 6 : int(pixels[offset]);
      };
      for (int x = 0; x < info.width; x += 2) {
        const int u = code(x), v = code(x + 1);
        if (y < 2)
          Check(u == int(128 * scale) && v == int(128 * scale), "mark escaped its bottom-right rectangle");
        if (u < int(128 * scale) && v > int(129 * scale))
          ++colored;
      }
    }
    Check(colored > 2, "no red archive glyph pixels on VA surface");
    Check((*read)->Complete().ok(), "complete marked VA readback");
  }
  hm::playcropper::VaArchiveWatermark missing("/no-such-hstream-watermark-font.ttf");
  const auto failed = hm::playcropper::ConvertToVaSinkSurface(
      *src, rgb, dest.get(), info, RgbResizeFilter::kArea, worker.stream, &missing);
  Check(
      !failed.ok() && failed.status().message().find("font") != std::string::npos,
      "an archive with a missing mark reached the encoder");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    return hm::gpu::va_import_testing::UnderEachMode([] {
      Test(false);
      Test(true);
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
