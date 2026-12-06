#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

// The rink map on an archive's VA picture: its panel in the upper right
// corner for a frame the map belongs to, with the tracked player on it, and
// nothing for a frame of another calibration.
void RinkMap(bool ten) {
  using hm::gpu::RgbResizeFilter;
  Stream worker;
  GstVideoInfo info{};
  constexpr int kWidth = 640, kHeight = 360;
  Check(
      gst_video_info_set_format(&info, ten ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, kWidth, kHeight),
      "VA info");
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
  // A dark grey picture of the output's own size, far from the map's white ground.
  NvBufSurfaceCreateParams params{};
  params.width = kWidth;
  params.height = kHeight;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  NvBufSurface* allocated = nullptr;
  Check(!NvBufSurfaceCreate(&allocated, 1, &params), "allocate HIP input");
  std::unique_ptr<NvBufSurface, decltype(&NvBufSurfaceDestroy)> src(allocated, NvBufSurfaceDestroy);
  src->numFilled = 1;
  const std::vector<uint32_t> grey(kWidth * kHeight, 0xff404040u);
  const auto& entry = src->surfaceList[0];
  Hip(hipMemcpy2DAsync(
      entry.dataPtr, entry.pitch, grey.data(), kWidth * 4, kWidth * 4, kHeight, hipMemcpyHostToDevice, worker.stream));

  // A prepared map that puts every ray at centre ice, and a frame of its
  // calibration with one tracked player.
  auto map = std::make_shared<hm::stitching::PlaybackRinkMap>();
  map->hugin_generation = "fixture\n";
  map->fit.state = hm::stitching::RinkMapState::kReady;
  map->fit.plane_to_ray = cv::Matx33d(0, -1, 19, -1, 0, -3, 0, 0, -7);
  map->columns = map->rows = 2;
  map->rays.assign(4, *hm::stitching::RinkPointToRay(map->fit, {0, 0}));
  hm::draw_display::RinkMapFrame frame;
  frame.generation = *hm::stitching::stitched_output_generation_id(map->hugin_generation, 0, 1600, 1200);
  frame.stitched_width = 1600;
  frame.stitched_height = 1200;
  frame.coordinate_width = 800;
  frame.coordinate_height = 600;
  frame.have_tracks = true;
  frame.players.push_back({350, 100, 100, 200, {.2F, .4F, .7F, 1}, 22, false});
  hm::playcropper::VaArchiveRinkMap drawer(map, hm::draw_display::RinkMiniMapPreferences("compact", "upper-right"));

  // The converted picture: both planes as the surface holds them, the luma
  // rows and then the chroma rows, and the luma in eight-bit levels.
  struct Picture {
    std::vector<uint8_t> bytes;
    std::vector<int> luma;
  };
  const size_t sample = ten ? 2 : 1, row = kWidth * sample;
  const auto picture = [&](hm::playcropper::VaArchiveRinkMap* rink_map, const hm::draw_display::RinkMapFrame* drawn) {
    auto written = hm::playcropper::ConvertToVaSinkSurface(
        *src, rgb, dest.get(), info, RgbResizeFilter::kNearest, worker.stream, nullptr, rink_map, drawn);
    Check(written.ok(), written.status().ToString());
    Check((*written)->Complete().ok(), "complete the conversion and the rink map");
    written->reset();
    auto read = hm::gpu::VaHipFrame::Import(dest.get(), worker.stream, hm::gpu::VaHipFrame::Access::kRead);
    Check(read.ok(), read.status().ToString());
    const auto& y = (*read)->plane(0);
    const auto& uv = (*read)->plane(1);
    Picture out;
    out.bytes.resize(row * (kHeight + kHeight / 2));
    Hip(hipMemcpy2D(out.bytes.data(), row, y.data, y.pitch, row, kHeight, hipMemcpyDeviceToHost));
    Hip(hipMemcpy2D(out.bytes.data() + row * kHeight, row, uv.data, uv.pitch, row, kHeight / 2, hipMemcpyDeviceToHost));
    Check((*read)->Complete().ok(), "complete the readback");
    out.luma.resize(kWidth * kHeight);
    for (size_t i = 0; i < out.luma.size(); ++i)
      out.luma[i] = ten ? out.bytes[2 * i + 1] : out.bytes[i];
    return out;
  };
  const auto plain = picture(nullptr, nullptr);
  const auto mapped = picture(&drawer, &frame);
  // The panel, as RinkMiniMap places the compact map at the upper right.
  const double rink_width = std::min(
      {kWidth * .29 * .75,
       kHeight * .25 * .75 * map->layout.length / map->layout.width,
       kWidth * 400.0 / 448,
       kHeight * 400 / (400 * map->layout.width / map->layout.length + 80)});
  const double scale = rink_width / 400, margin = 12 * scale;
  const double left = kWidth - rink_width - 3 * margin, right = kWidth - margin;
  const double rink_height = rink_width * map->layout.width / map->layout.length;
  const double top = margin, bottom = top + rink_height + 44 * scale + margin;
  // Whether the two pictures hold the same bytes at an offset.
  const auto same = [&](size_t offset, size_t size) {
    return std::equal(
        mapped.bytes.begin() + offset, mapped.bytes.begin() + offset + size, plain.bytes.begin() + offset);
  };
  int outside = 0, inside = 0, white = 0;
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      // One pixel of slack at the panel's edges, where a pixel is covered in part.
      if (x < left - 1 || x > right + 1 || y < top - 1 || y > bottom + 1) {
        outside += !same(y * row + x * sample, sample);
      } else if (x > left + 1 && x < right - 1 && y > top + 1 && y < bottom - 1) {
        ++inside;
        white += mapped.luma[size_t(y) * kWidth + x] > 190;
      }
    }
  // A chroma sample belongs to a square of four pixels. It is outside when
  // the whole square is.
  for (int y = 0; y < kHeight / 2; ++y)
    for (int x = 0; x < kWidth / 2; ++x)
      if (2 * x + 1 < left - 1 || 2 * x > right + 1 || 2 * y + 1 < top - 1 || 2 * y > bottom + 1)
        outside += !same(row * kHeight + y * row + x * 2 * sample, 2 * sample);
  Check(outside == 0, "the rink map changed the picture outside its panel: " + std::to_string(outside));
  // Its ground is nearly white, and its lines, its text and the player are not.
  Check(
      inside > 1000 && white * 10 > inside * 7 && white < inside,
      "the rink map's panel is not drawn: " + std::to_string(white) + " of " + std::to_string(inside));
  // The player stands at centre ice, where the fixture's map puts every ray.
  // The same frame without the player differs there, and nowhere else on the
  // rink. The footer below the rink counts the tracks and is left out.
  auto unoccupied = frame;
  unoccupied.players.clear();
  const auto empty = picture(&drawer, &unoccupied);
  const double centre_x = kWidth - 2 * margin - rink_width / 2, centre_y = top + 24 * scale + rink_height / 2;
  int player = 0, elsewhere = 0;
  for (int y = 0; y < top + 24 * scale + rink_height; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const size_t i = size_t(y) * kWidth + x;
      const bool changed = std::abs(mapped.luma[i] - empty.luma[i]) > 20;
      (std::abs(x - centre_x) <= 4 && std::abs(y - centre_y) <= 4 ? player : elsewhere) += changed;
    }
  Check(
      player >= 4 && elsewhere == 0,
      "the tracked player is not drawn at its place: " + std::to_string(player) + " samples there, " +
          std::to_string(elsewhere) + " elsewhere");
  // A frame of another calibration is left as it was, in both planes.
  auto stale = frame;
  stale.generation = "another calibration";
  Check(picture(&drawer, &stale).bytes == plain.bytes, "a frame of another calibration was drawn on");
  Check(picture(&drawer, &frame).bytes == mapped.bytes, "the rink map did not come back for its own calibration");
  // The map is drawn for a frame: one without the other is a caller's error.
  Check(
      !hm::playcropper::ConvertToVaSinkSurface(
           *src, rgb, dest.get(), info, RgbResizeFilter::kNearest, worker.stream, nullptr, &drawer, nullptr)
              .ok() &&
          !hm::playcropper::ConvertToVaSinkSurface(
               *src, rgb, dest.get(), info, RgbResizeFilter::kNearest, worker.stream, nullptr, nullptr, &frame)
               .ok(),
      "a rink map without its frame, or a frame without its map, was accepted");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    return hm::gpu::va_import_testing::UnderEachMode([] {
      Test(false);
      Test(true);
      RinkMap(false);
      RinkMap(true);
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
