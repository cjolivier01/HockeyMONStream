#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/draw_display/PlayerOverlays.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/VaProgramOutput.h"
#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void Check(bool pass, const std::string& message) {
  if (!pass)
    throw std::runtime_error(message);
}
void Hip(hipError_t result) {
  Check(result == hipSuccess, hipGetErrorString(result));
}
// What the code under test prints through GLib while this lives: g_print's
// lines in `out`, g_printerr's in `err`.
struct Printed {
  static std::string& Out() {
    static std::string text;
    return text;
  }
  static std::string& Err() {
    static std::string text;
    return text;
  }
  GPrintFunc out = g_set_print_handler([](const gchar* text) { Out() += text; });
  GPrintFunc err = g_set_printerr_handler([](const gchar* text) { Err() += text; });
  Printed() {
    Out().clear();
    Err().clear();
  }
  ~Printed() {
    g_set_print_handler(out);
    g_set_printerr_handler(err);
  }
};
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

// A dark grey 640x360 picture, far from white, and a VA surface of one of the
// two formats that it is converted to and read back from.
struct GreyPicture {
  static constexpr int kWidth = 640, kHeight = 360;
  // Both planes as the surface holds them, the luma rows and then the chroma
  // rows, and the luma in eight-bit levels.
  struct Planes {
    std::vector<uint8_t> bytes;
    std::vector<int> luma;
  };
  Stream worker;
  const bool ten;
  const size_t sample, row;
  GstVideoInfo info{};
  GstVideoColorimetry rgb{};
  std::unique_ptr<hm::gpu::VaOutputPool> pool;
  std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> dest{nullptr, gst_buffer_unref};
  std::unique_ptr<NvBufSurface, decltype(&NvBufSurfaceDestroy)> src{nullptr, NvBufSurfaceDestroy};

  explicit GreyPicture(bool ten_bit) : ten(ten_bit), sample(ten_bit ? 2 : 1), row(kWidth * (ten_bit ? 2 : 1)) {
    Check(
        gst_video_info_set_format(&info, ten ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, kWidth, kHeight),
        "VA info");
    info.fps_n = 30;
    info.fps_d = 1;
    info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "VA color");
    auto made = hm::gpu::VaOutputPool::Create(0, info, 1);
    Check(made.ok(), made.status().ToString());
    pool = std::move(*made);
    auto acquired = pool->Acquire();
    Check(acquired.ok(), acquired.status().ToString());
    dest.reset(*acquired);
    rgb = GstVideoColorimetry{
        GST_VIDEO_COLOR_RANGE_0_255, GST_VIDEO_COLOR_MATRIX_RGB, info.colorimetry.transfer, info.colorimetry.primaries};
    NvBufSurfaceCreateParams params{};
    params.width = kWidth;
    params.height = kHeight;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    NvBufSurface* allocated = nullptr;
    Check(!NvBufSurfaceCreate(&allocated, 1, &params), "allocate HIP input");
    src.reset(allocated);
    src->numFilled = 1;
    const std::vector<uint32_t> grey(kWidth * kHeight, 0xff404040u);
    const auto& entry = src->surfaceList[0];
    Hip(hipMemcpy2D(entry.dataPtr, entry.pitch, grey.data(), kWidth * 4, kWidth * 4, kHeight, hipMemcpyHostToDevice));
  }

  // Converts the picture, with the rink map where one is given, lets `draw`
  // add to the surface on the same stream, completes it and reads it back.
  // `under` draws before the brand mark and the map, and `mark` is the mark.
  Planes Convert(
      hm::playcropper::VaArchiveRinkMap* rink_map = nullptr,
      const hm::draw_display::RinkMapFrame* drawn = nullptr,
      const std::function<void(hm::gpu::VaHipFrame&)>& draw = {},
      const std::function<absl::Status(const hm::playcropper::YuvOutput&)>& under = {},
      hm::playcropper::VaArchiveWatermark* mark = nullptr) {
    auto written = hm::playcropper::ConvertToVaSinkSurface(
        *src, rgb, dest.get(), info, hm::gpu::RgbResizeFilter::kNearest, worker.stream, mark, rink_map, drawn, under);
    Check(written.ok(), written.status().ToString());
    if (draw)
      draw(**written);
    Check((*written)->Complete().ok(), "complete the conversion and what was drawn on it");
    written->reset();
    auto read = hm::gpu::VaHipFrame::Import(dest.get(), worker.stream, hm::gpu::VaHipFrame::Access::kRead);
    Check(read.ok(), read.status().ToString());
    const auto& y = (*read)->plane(0);
    const auto& uv = (*read)->plane(1);
    Planes out;
    out.bytes.resize(row * (kHeight + kHeight / 2));
    Hip(hipMemcpy2D(out.bytes.data(), row, y.data, y.pitch, row, kHeight, hipMemcpyDeviceToHost));
    Hip(hipMemcpy2D(out.bytes.data() + row * kHeight, row, uv.data, uv.pitch, row, kHeight / 2, hipMemcpyDeviceToHost));
    Check((*read)->Complete().ok(), "complete the readback");
    out.luma.resize(kWidth * kHeight);
    for (size_t i = 0; i < out.luma.size(); ++i)
      out.luma[i] = ten ? out.bytes[2 * i + 1] : out.bytes[i];
    return out;
  }
};

// The rink map on an archive's VA picture: its panel in the upper right
// corner for a frame the map belongs to, with the tracked player on it, and
// nothing for a frame of another calibration.
void RinkMap(bool ten) {
  GreyPicture grey(ten);
  constexpr int kWidth = GreyPicture::kWidth, kHeight = GreyPicture::kHeight;
  const size_t sample = grey.sample, row = grey.row;
  const auto picture = [&](hm::playcropper::VaArchiveRinkMap* rink_map, const hm::draw_display::RinkMapFrame* drawn) {
    return grey.Convert(rink_map, drawn);
  };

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
           *grey.src,
           grey.rgb,
           grey.dest.get(),
           grey.info,
           hm::gpu::RgbResizeFilter::kNearest,
           grey.worker.stream,
           nullptr,
           &drawer,
           nullptr)
              .ok() &&
          !hm::playcropper::ConvertToVaSinkSurface(
               *grey.src,
               grey.rgb,
               grey.dest.get(),
               grey.info,
               hm::gpu::RgbResizeFilter::kNearest,
               grey.worker.stream,
               nullptr,
               nullptr,
               &frame)
               .ok(),
      "a rink map without its frame, or a frame without its map, was accepted");
}

// The preview's player boxes: each frozen player's box where the cropper's
// transform puts it, in its colour, an ignored player's in grey under its
// label, and nothing on a frame that lacks the players or the transform.
void PlayerBoxes(bool ten) {
  GreyPicture grey(ten);
  constexpr int kWidth = GreyPicture::kWidth, kHeight = GreyPicture::kHeight;
  // A crop of a 1600x900 panorama, from (160, 90) and 1280x720, shown at
  // 640x360: a panorama point (x, y) lands at ((x - 160) / 2, (y - 90) / 2).
  // The boxes' corners are chosen to land on pixel centres, so each one-pixel
  // stroke covers whole pixels.
  hm::preview_overlay::PlayCropperTransform transform;
  transform.input_width = transform.metadata_width = 1600;
  transform.input_height = transform.metadata_height = 900;
  transform.crop_left = 160;
  transform.crop_top = 90;
  transform.crop_width = 1280;
  transform.crop_height = 720;
  transform.output_width = kWidth;
  transform.output_height = kHeight;
  // One tracked player in yellow, at (361..561, 291..691) of the panorama,
  // and one the camera ignores, at (961..1161, 491..771).
  hm::preview_overlay::OverlaySnapshot snapshot;
  snapshot.coordinate_width = 1600;
  snapshot.coordinate_height = 900;
  hm::preview_overlay::PlayerRect player;
  player.rect.left = 361;
  player.rect.top = 291;
  player.rect.width = 200;
  player.rect.height = 400;
  player.rect.border_width = 2;
  player.rect.border_color = {1, 1, 0, 1};
  player.track_id = 7;
  snapshot.player_rects.push_back(player);
  player.rect.left = 961;
  player.rect.top = 491;
  player.rect.width = 200;
  player.rect.height = 280;
  player.track_id = 8;
  player.ignored = true;
  snapshot.player_rects.push_back(player);
  // The pixels the outlines' strokes cover, as left, top, right, bottom.
  const float outlines[2][4] = {{100, 100, 200, 300}, {400, 200, 500, 340}};

  struct Batch {
    NvDsBatchMeta* batch = nvds_create_batch_meta(1);
    ~Batch() {
      nvds_destroy_batch_meta(batch);
    }
    NvDsFrameMeta* Frame() {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      Check(frame, "acquire frame metadata");
      nvds_add_frame_meta_to_batch(batch, frame);
      return frame;
    }
  };
  hm::playcropper::VaPreviewLayers boxes;
  const auto boxed = [&](const NvDsFrameMeta* frame) {
    return grey.Convert(nullptr, nullptr, [&](hm::gpu::VaHipFrame& surface) {
      const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
      Check(output.ok(), output.status().ToString());
      const auto drawn = boxes.Draw(*output, frame, grey.worker.stream, true, false);
      Check(drawn.ok(), drawn.ToString());
    });
  };
  const auto plain = grey.Convert();
  Batch whole;
  auto* frame = whole.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(frame, transform), "attach the cropper's transform");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(frame, snapshot), "attach the players");
  const auto drawn = boxed(frame);
  const auto changed = [&](int x, int y) {
    const size_t i = size_t(y) * kWidth + x;
    return std::abs(drawn.luma[i] - plain.luma[i]) > 20;
  };
  // Each side of each outline is drawn: its middle differs from the plain picture.
  for (const auto& o : outlines) {
    const int left = int(o[0]), top = int(o[1]), right = int(o[2]), bottom = int(o[3]);
    Check(
        changed((left + right) / 2, top) && changed((left + right) / 2, bottom) && changed(left, (top + bottom) / 2) &&
            changed(right, (top + bottom) / 2),
        "a player's box is not drawn where the transform puts it");
    Check(!changed((left + right) / 2, (top + bottom) / 2), "a player's box is filled");
  }
  // The tracked player's outline is its yellow, far brighter than the grey
  // picture, and the ignored player's is grey, a little brighter. Yellow has
  // little blue: its first chroma sample is far below the neutral 128, where
  // white's and grey's stay.
  const auto level = [&](int x, int y) { return drawn.luma[size_t(y) * kWidth + x]; };
  const auto chroma = [&](int x, int y, int component) {
    const size_t at = grey.row * kHeight + size_t(y / 2) * grey.row + (size_t(x / 2) * 2 + component) * grey.sample;
    return int(grey.ten ? drawn.bytes[at + 1] : drawn.bytes[at]);
  };
  Check(level(150, 100) > 180 && level(450, 200) > 100 && level(450, 200) < 160, "a box is not in its colour");
  Check(
      chroma(150, 100, 0) < 100,
      "the tracked player's box is not its track's yellow: " + std::to_string(chroma(150, 100, 0)));
  Check(
      std::abs(chroma(450, 200, 0) - 128) <= 8 && std::abs(chroma(450, 200, 1) - 128) <= 8,
      "the ignored player's box is not grey: " + std::to_string(chroma(450, 200, 0)) + ", " +
          std::to_string(chroma(450, 200, 1)));
  // Nothing else changes: only within three pixels of an outline, and in the
  // row of the ignored player's label above its box.
  int stray = 0, label = 0;
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      if (!changed(x, y))
        continue;
      bool expected = false;
      for (const auto& o : outlines) {
        const bool inside = x >= o[0] - 3 && x <= o[2] + 3 && y >= o[1] - 3 && y <= o[3] + 3;
        const bool interior = x > o[0] + 3 && x < o[2] - 3 && y > o[1] + 3 && y < o[3] - 3;
        expected |= inside && !interior;
      }
      const bool in_label = x >= 396 && x <= 520 && y >= 180 && y < 200;
      label += in_label && !expected;
      stray += !expected && !in_label;
    }
  Check(stray == 0, "player boxes changed the picture elsewhere: " + std::to_string(stray));
  Check(label > 20, "the ignored player has no label: " + std::to_string(label));
  // A frame without the players, and one without the transform, are left as they were.
  Batch partial;
  auto* without_players = partial.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(without_players, transform), "attach the transform alone");
  auto* without_transform = partial.Frame();
  Check(
      hm::preview_overlay::add_prepared_overlay_snapshot_meta(without_transform, snapshot), "attach the players alone");
  Check(
      boxed(without_players).bytes == plain.bytes && boxed(without_transform).bytes == plain.bytes,
      "a frame without its players or its transform was drawn on");
  Check(boxed(frame).bytes == drawn.bytes, "the boxes did not come back");

  // The Stitched preview's picture is the whole panorama. A 1280x720 one
  // shown at 640x360 puts a point (x, y) at (x / 2, y / 2), so these two
  // players land on the outlines above, and the picture is the same one. The
  // frame has the players and no transform of the cropper's.
  const auto scaled = [&](const NvDsFrameMeta* frame) {
    return grey.Convert(nullptr, nullptr, [&](hm::gpu::VaHipFrame& surface) {
      const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
      Check(output.ok(), output.status().ToString());
      const auto drawn = boxes.Draw(*output, frame, grey.worker.stream, true, false, std::make_pair(1280, 720));
      Check(drawn.ok(), drawn.ToString());
    });
  };
  const auto place = [](hm::preview_overlay::OverlaySnapshot& players, float scale) {
    players.coordinate_width = 1280 * scale;
    players.coordinate_height = 720 * scale;
    players.player_rects[0].rect.left = players.player_rects[0].rect.top = 201 * scale;
    players.player_rects[0].rect.width = 200 * scale;
    players.player_rects[0].rect.height = 400 * scale;
    players.player_rects[1].rect.left = 801 * scale;
    players.player_rects[1].rect.top = 401 * scale;
    players.player_rects[1].rect.width = 200 * scale;
    players.player_rects[1].rect.height = 280 * scale;
  };
  Batch panorama;
  auto stitched = snapshot;
  place(stitched, 1);
  auto* tracked = panorama.Frame();
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(tracked, stitched), "attach the panorama's players");
  Check(scaled(tracked).bytes == drawn.bytes, "the whole panorama's boxes are not where its scale puts them");
  // The players' coordinates are in the space the snapshot names, which need
  // not be the panorama's size.
  place(stitched, 2);
  auto* doubled = panorama.Frame();
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(doubled, stitched), "attach the doubled players");
  Check(scaled(doubled).bytes == drawn.bytes, "the players' own coordinate space was not scaled to the panorama");
  // The cropper's transform is not this picture's: with it on the frame the
  // boxes are still the whole panorama's. A frame without players is left.
  Check(hm::preview_overlay::add_playcropper_transform_meta(doubled, transform), "attach a transform to the panorama");
  Check(scaled(doubled).bytes == drawn.bytes, "the whole panorama's boxes followed the cropper's transform");
  Check(scaled(without_players).bytes == plain.bytes, "a panorama frame without players was drawn on");

  // The cropper says in its transform which player layers it drew on the
  // Program picture. Boxes it drew are not drawn again there.
  namespace layer = hm::draw_display::analytics;
  auto carried = transform;
  carried.baked_player_layers = layer::kPlayerBoxes | layer::kPose;
  Batch program;
  auto* with_boxes = program.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(with_boxes, carried), "attach a transform with boxes");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(with_boxes, snapshot), "attach its players");
  Check(boxed(with_boxes).bytes == plain.bytes, "the Players layer drew boxes the cropper had drawn");
  // Another layer the cropper drew leaves the boxes to the Players layer.
  carried.baked_player_layers = layer::kPose;
  auto* with_pose = program.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(with_pose, carried), "attach a transform with poses");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(with_pose, snapshot), "attach its players");
  Check(boxed(with_pose).bytes == drawn.bytes, "the cropper's pose layer took the Players layer's boxes away");
  // The whole panorama is not the cropper's picture, and keeps its boxes.
  carried.baked_player_layers = layer::kPlayerBoxes;
  auto* seen_whole = program.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(seen_whole, carried), "attach a transform to the whole");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(seen_whole, stitched), "attach the whole's players");
  Check(scaled(seen_whole).bytes == drawn.bytes, "the whole panorama lost its boxes to the cropper's");
}

// The Play layer: the play tracker's own drawing, through the cropper's
// transform and on the whole panorama.
void PlayLayer(bool ten) {
  GreyPicture grey(ten);
  constexpr int kWidth = GreyPicture::kWidth, kHeight = GreyPicture::kHeight;
  // The crop of PlayerBoxes: a panorama point (x, y) lands at
  // ((x - 160) / 2, (y - 90) / 2), and a width of one is half a pixel here.
  hm::preview_overlay::PlayCropperTransform transform;
  transform.input_width = transform.metadata_width = 1600;
  transform.input_height = transform.metadata_height = 900;
  transform.crop_left = 160;
  transform.crop_top = 90;
  transform.crop_width = 1280;
  transform.crop_height = 720;
  transform.output_width = kWidth;
  transform.output_height = kHeight;
  // Each shape is given in picture pixels and placed in a panorama that a
  // scale and an offset map to them.
  const auto shapes = [](float scale, float left, float top) {
    const auto x = [&](float pixel) { return (pixel + 0.5F) * scale + left; };
    const auto y = [&](float pixel) { return (pixel + 0.5F) * scale + top; };
    hm::preview_overlay::OverlaySnapshot snapshot;
    // A rectangle over pixels (100..200, 100..200): a cyan border four wide
    // and a ground of half-clear black.
    NvOSD_RectParams rect{};
    rect.left = x(100);
    rect.top = y(100);
    rect.width = 100 * scale;
    rect.height = 100 * scale;
    rect.border_width = 4;
    rect.border_color = {0, 1, 1, 1};
    rect.has_bg_color = 1;
    rect.bg_color = {0, 0, 0, 0.5};
    snapshot.play_rects.push_back(rect);
    // A green line four wide along row 60, from column 300 to 400.
    NvOSD_LineParams line{};
    line.x1 = static_cast<unsigned>(x(300));
    line.y1 = static_cast<unsigned>(y(60));
    line.x2 = static_cast<unsigned>(x(400));
    line.y2 = static_cast<unsigned>(y(60));
    line.line_width = 4;
    line.line_color = {0, 1, 0, 1};
    snapshot.play_lines.push_back(line);
    // A white arrow eight wide along row 200, from column 300 to its head at 400.
    NvOSD_ArrowParams arrow{};
    arrow.x1 = static_cast<unsigned>(x(300));
    arrow.y1 = static_cast<unsigned>(y(200));
    arrow.x2 = static_cast<unsigned>(x(400));
    arrow.y2 = static_cast<unsigned>(y(200));
    arrow.arrow_width = 8;
    arrow.arrow_head = END_HEAD;
    arrow.arrow_color = {1, 1, 1, 1};
    snapshot.play_arrows.push_back(arrow);
    // A yellow circle of radius fifty around (520, 250), without a ground.
    NvOSD_CircleParams circle{};
    circle.xc = static_cast<unsigned>(x(520));
    circle.yc = static_cast<unsigned>(y(250));
    circle.radius = static_cast<unsigned>(50 * scale);
    circle.circle_color = {1, 1, 0, 1};
    snapshot.play_circles.push_back(circle);
    // One tracked player, which the Play layer alone must not draw.
    hm::preview_overlay::PlayerRect player;
    player.rect.left = x(40);
    player.rect.top = y(280);
    player.rect.width = 40 * scale;
    player.rect.height = 60 * scale;
    player.rect.border_width = 2;
    player.rect.border_color = {1, 1, 0, 1};
    player.track_id = 7;
    snapshot.player_rects.push_back(player);
    return snapshot;
  };
  struct Batch {
    NvDsBatchMeta* batch = nvds_create_batch_meta(1);
    ~Batch() {
      nvds_destroy_batch_meta(batch);
    }
    NvDsFrameMeta* Frame() {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      Check(frame, "acquire frame metadata");
      nvds_add_frame_meta_to_batch(batch, frame);
      return frame;
    }
  };
  hm::playcropper::VaPreviewLayers layers;
  const auto draw =
      [&](const NvDsFrameMeta* frame, bool players, bool play, std::optional<std::pair<int, int>> panorama) {
        return grey.Convert(nullptr, nullptr, [&](hm::gpu::VaHipFrame& surface) {
          const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
          Check(output.ok(), output.status().ToString());
          const auto drawn = layers.Draw(*output, frame, grey.worker.stream, players, play, panorama);
          Check(drawn.ok(), drawn.ToString());
        });
      };
  const auto plain = grey.Convert();
  Batch cropped;
  auto* frame = cropped.Frame();
  auto snapshot = shapes(2, 160, 90);
  snapshot.coordinate_width = 1600;
  snapshot.coordinate_height = 900;
  Check(hm::preview_overlay::add_playcropper_transform_meta(frame, transform), "attach the cropper's transform");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(frame, snapshot), "attach the play tracker's drawing");
  const auto drawn = draw(frame, false, true, std::nullopt);
  const auto level = [&](const GreyPicture::Planes& picture, int x, int y) {
    return picture.luma[size_t(y) * kWidth + x];
  };
  const auto changed = [&](int x, int y) { return std::abs(level(drawn, x, y) - level(plain, x, y)) > 20; };
  // The rectangle: each side of its border is bright, and its ground is
  // darker than the picture inside and unchanged outside.
  Check(
      level(drawn, 150, 100) > 150 && level(drawn, 150, 200) > 150 && level(drawn, 100, 150) > 150 &&
          level(drawn, 200, 150) > 150,
      "the Play layer's rectangle has no border");
  Check(
      changed(150, 150) && level(drawn, 150, 150) < level(plain, 150, 150) && !changed(150, 90) && !changed(90, 150),
      "the Play layer's rectangle has no ground, or one outside it");
  // The line: bright along its row, two pixels wide and no more.
  Check(
      level(drawn, 350, 60) > 130 && !changed(350, 56) && !changed(350, 64), "the Play layer's line is not on its row");
  Check(!changed(290, 60) && !changed(410, 60), "the Play layer's line runs past its ends");
  // The arrow: a shaft four pixels wide, and a head that is wider where it
  // starts, sixteen pixels before the tip, and narrows to the tip.
  Check(
      level(drawn, 340, 200) > 200 && !changed(340, 196) && !changed(340, 204), "the Play layer's arrow has no shaft");
  Check(
      changed(388, 195) && changed(388, 205) && !changed(398, 195) && !changed(398, 205) &&
          level(drawn, 398, 200) > 200,
      "the Play layer's arrow has no head toward its end");
  Check(
      !changed(300, 195) && !changed(300, 205) && !changed(292, 200) && !changed(312, 195) && !changed(312, 205),
      "the Play layer's arrow has a head at its start");
  {
    // The same arrow with a head at both ends covers the last two of those
    // places, so they tell a head at the start from none.
    Batch headed;
    auto* both_ends = headed.Frame();
    auto two = shapes(2, 160, 90);
    two.coordinate_width = 1600;
    two.coordinate_height = 900;
    two.play_arrows[0].arrow_head = BOTH_HEAD;
    Check(hm::preview_overlay::add_playcropper_transform_meta(both_ends, transform), "attach the cropper's transform");
    Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(both_ends, two), "attach an arrow with two heads");
    const auto doubled = draw(both_ends, false, true, std::nullopt);
    const auto differs = [&](int x, int y) { return std::abs(level(doubled, x, y) - level(plain, x, y)) > 20; };
    Check(
        differs(312, 195) && differs(312, 205) && differs(388, 195) && differs(388, 205),
        "an arrow with a head at both ends does not have both");
  }
  // The circle: its outline at the four compass points, and nothing inside.
  Check(
      changed(570, 250) && changed(470, 250) && changed(520, 200) && changed(520, 300) && !changed(520, 250) &&
          !changed(540, 250),
      "the Play layer's circle is not an outline of its radius");
  // The player is the other layer's.
  Check(!changed(40, 310) && !changed(60, 280), "the Play layer drew a player's box");
  const auto both = draw(frame, true, true, std::nullopt);
  Check(
      std::abs(level(both, 40, 310) - level(plain, 40, 310)) > 20 && level(both, 350, 60) > 130,
      "both layers together do not show a player's box and the play tracker's line");
  Check(draw(frame, false, false, std::nullopt).bytes == plain.bytes, "neither layer drew on the picture");
  Check(draw(frame, false, true, std::nullopt).bytes == drawn.bytes, "the Play layer did not come back");
  // The whole panorama: the same shapes placed for a 1280x720 panorama at
  // half scale land on the same pixels, so the picture is the same one.
  Batch panorama;
  auto* whole = panorama.Frame();
  auto scaled = shapes(2, 0, 0);
  scaled.coordinate_width = 1280;
  scaled.coordinate_height = 720;
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(whole, scaled), "attach the panorama's drawing");
  Check(
      draw(whole, false, true, std::make_pair(1280, 720)).bytes == drawn.bytes,
      "the whole panorama's Play layer is not where its scale puts it");
  // A drawing the command list cannot hold is not drawn in part. Ninety
  // circles with a ground are 8460 shapes, more than its 8192: the picture
  // has neither layer, and the preview says so once. The next picture's
  // drawing fits, is drawn, and that is said too.
  Batch crowded;
  auto* many = crowded.Frame();
  auto crowd = shapes(2, 160, 90);
  crowd.coordinate_width = 1600;
  crowd.coordinate_height = 900;
  crowd.play_circles[0].has_bg_color = 1;
  crowd.play_circles[0].bg_color = {0, 0, 1, 1};
  crowd.play_circles.resize(90, crowd.play_circles[0]);
  Check(hm::preview_overlay::add_playcropper_transform_meta(many, transform), "attach the cropper's transform");
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(many, crowd), "attach a drawing that is too large");
  {
    Printed printed;
    Check(
        draw(many, true, true, std::nullopt).bytes == plain.bytes,
        "a drawing larger than the command list was drawn in part");
    Check(
        draw(many, true, true, std::nullopt).bytes == plain.bytes,
        "a second drawing larger than the command list was drawn in part");
    Check(draw(frame, false, true, std::nullopt).bytes == drawn.bytes, "the Play layer did not come back after it");
    Check(
        Printed::Err() ==
            "HSTREAM_PREVIEW_OVERLAY status=suppressed reason=capacity\n"
            "HSTREAM_PREVIEW_OVERLAY status=drawn reason=ok\n",
        "a drawing that was too large was not said once, and its end once: " + Printed::Err());
  }
  // Labels. Two hundred ignored players carry 1400 letters, more than the
  // list's 1024. Where their boxes lie outside the crop no label is made, and
  // the picture is the one with both layers. Where they lie inside it the
  // labels do not fit, and the picture has neither layer.
  const auto ignored = [&](float left, float top) {
    auto snapshot = shapes(2, 160, 90);
    snapshot.coordinate_width = 1600;
    snapshot.coordinate_height = 900;
    hm::preview_overlay::PlayerRect player;
    player.rect.left = left;
    player.rect.top = top;
    player.rect.width = 20;
    player.rect.height = 20;
    player.rect.border_width = 2;
    player.rect.border_color = {1, 1, 0, 1};
    player.ignored = true;
    for (int i = 0; i < 200; ++i) {
      player.track_id = 100 + i;
      snapshot.player_rects.push_back(player);
    }
    return snapshot;
  };
  {
    Printed printed;
    Batch outside;
    auto* off_crop = outside.Frame();
    Check(hm::preview_overlay::add_playcropper_transform_meta(off_crop, transform), "attach the cropper's transform");
    Check(
        hm::preview_overlay::add_prepared_overlay_snapshot_meta(off_crop, ignored(10, 10)),
        "attach players outside the crop");
    Check(
        draw(off_crop, true, true, std::nullopt).bytes == both.bytes,
        "labels that are not drawn took the drawing's room");
    Check(Printed::Err().empty(), "a drawing that fits was said to be left out: " + Printed::Err());
    Batch inside;
    auto* in_crop = inside.Frame();
    Check(hm::preview_overlay::add_playcropper_transform_meta(in_crop, transform), "attach the cropper's transform");
    Check(
        hm::preview_overlay::add_prepared_overlay_snapshot_meta(in_crop, ignored(600, 400)),
        "attach players inside the crop");
    Check(
        draw(in_crop, true, true, std::nullopt).bytes == plain.bytes,
        "a drawing whose labels do not fit was drawn in part");
    Check(
        Printed::Err() == "HSTREAM_PREVIEW_OVERLAY status=suppressed reason=capacity\n",
        "labels that do not fit were not said: " + Printed::Err());
  }
}

// The Rink layer: the ice mask as a green tint, through the cropper's
// transform, turned, and on the whole panorama.
void RinkLayer(bool ten) {
  GreyPicture grey(ten);
  constexpr int kWidth = GreyPicture::kWidth, kHeight = GreyPicture::kHeight;
  const size_t sample = grey.sample, row = grey.row;
  // A mask that covers the canvas left of a column and nothing right of it.
  const auto mask = [](uint32_t canvas_width, uint32_t canvas_height, uint32_t width, uint32_t height, uint32_t edge) {
    auto image = std::make_shared<hm::gpu_preview::RinkMaskImage>();
    image->canvas_width = canvas_width;
    image->canvas_height = canvas_height;
    image->width = width;
    image->height = height;
    image->alpha.assign(size_t(width) * height, 0);
    for (uint32_t y = 0; y < height; ++y)
      for (uint32_t x = 0; x < edge; ++x)
        image->alpha[size_t(y) * width + x] = 255;
    return std::shared_ptr<const hm::gpu_preview::RinkMaskImage>(image);
  };
  struct Batch {
    NvDsBatchMeta* batch = nvds_create_batch_meta(1);
    ~Batch() {
      nvds_destroy_batch_meta(batch);
    }
    NvDsFrameMeta* Frame() {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      Check(frame, "acquire frame metadata");
      nvds_add_frame_meta_to_batch(batch, frame);
      return frame;
    }
  };
  const auto tinted = [&](const std::shared_ptr<const hm::gpu_preview::RinkMaskImage>& image,
                          const NvDsFrameMeta* frame,
                          std::optional<std::pair<int, int>> panorama) {
    // The drawer lives across the conversion, whose stream it draws on.
    hm::playcropper::VaPreviewRinkMask tint(image);
    return grey.Convert(nullptr, nullptr, [&](hm::gpu::VaHipFrame& surface) {
      const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
      Check(output.ok(), output.status().ToString());
      const auto drawn = tint.Draw(*output, frame, grey.worker.stream, panorama);
      Check(drawn.ok(), drawn.ToString());
    });
  };
  const auto plain = grey.Convert();
  // The grey picture is luma 71 with neutral chroma. Green at 28% over it is
  // luma 99, with both chroma samples drawn toward green's.
  const int tint_luma = 99;
  const auto chroma = [&](const GreyPicture::Planes& picture, int x, int y, int component) {
    const size_t at = row * kHeight + size_t(y / 2) * row + (size_t(x / 2) * 2 + component) * sample;
    return int(picture.bytes[at + (ten ? 1 : 0)]);
  };
  // Every pixel is tinted on one side of a column and as it was on the other.
  // The column itself and its neighbours hold the mask's edge and are skipped.
  const auto side = [&](const GreyPicture::Planes& picture, int column, bool tinted_left, const std::string& what) {
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x) {
        if (std::abs(x - column) <= 2)
          continue;
        const size_t i = size_t(y) * kWidth + x;
        if ((x < column) == tinted_left) {
          Check(std::abs(picture.luma[i] - tint_luma) <= 1, what + ": a covered pixel is not tinted");
          Check(
              chroma(picture, x, y, 0) < chroma(plain, x, y, 0) - 15 &&
                  chroma(picture, x, y, 1) < chroma(plain, x, y, 1) - 15,
              what + ": a covered pixel's colour is not drawn toward green");
        } else {
          Check(picture.luma[i] == plain.luma[i], what + ": a pixel off the mask changed");
          Check(
              chroma(picture, x, y, 0) == chroma(plain, x, y, 0) && chroma(picture, x, y, 1) == chroma(plain, x, y, 1),
              what + ": a pixel's colour off the mask changed");
        }
      }
  };
  // The crop of the other layers: a 1600x900 canvas, from (160, 90) and
  // 1280x720, shown at 640x360. The canvas left of column 640 is the picture
  // left of column 240.
  hm::preview_overlay::PlayCropperTransform transform;
  transform.input_width = transform.metadata_width = 1600;
  transform.input_height = transform.metadata_height = 900;
  transform.crop_left = 160;
  transform.crop_top = 90;
  transform.crop_width = 1280;
  transform.crop_height = 720;
  transform.output_width = kWidth;
  transform.output_height = kHeight;
  Batch batch;
  auto* cropped = batch.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(cropped, transform), "attach the cropper's transform");
  side(tinted(mask(1600, 900, 1600, 900, 640), cropped, std::nullopt), 240, true, "cropped");
  // The same mask at half its size covers the same canvas.
  side(tinted(mask(1600, 900, 800, 450, 320), cropped, std::nullopt), 240, true, "cropped, at half size");
  // Turned half way round about the crop's centre, the canvas left of column
  // 640 is the picture right of column 400.
  auto turned_transform = transform;
  turned_transform.angle_degrees = 180;
  turned_transform.anchor_x = 800;
  turned_transform.anchor_y = 450;
  auto* turned = batch.Frame();
  Check(hm::preview_overlay::add_playcropper_transform_meta(turned, turned_transform), "attach the turned transform");
  side(tinted(mask(1600, 900, 1600, 900, 640), turned, std::nullopt), 400, false, "turned");
  // The whole panorama: a 1280x720 canvas at half scale, tinted left of
  // column 320. A transform on the frame is not this picture's.
  side(tinted(mask(1280, 720, 1280, 720, 640), cropped, std::make_pair(1280, 720)), 320, true, "the whole panorama");
  // A frame without the cropper's transform is left as it is, and so is a
  // picture whose canvas is not the mask's.
  auto* bare = batch.Frame();
  Check(
      tinted(mask(1600, 900, 1600, 900, 640), bare, std::nullopt).bytes == plain.bytes,
      "a frame without its transform was tinted");
  Check(
      tinted(mask(1280, 720, 1280, 720, 640), cropped, std::nullopt).bytes == plain.bytes &&
          tinted(mask(1600, 900, 1600, 900, 640), cropped, std::make_pair(1280, 720)).bytes == plain.bytes,
      "a picture of another canvas than the mask's was tinted");
  // A device that cannot take the mask. The picture has no tint and the
  // failure is said, once. The device is asked again when the first
  // failure's two seconds are over, and no sooner; it fails again, which is
  // not said again, and is then left alone for four seconds. After those it
  // takes the mask: the picture is tinted, and the preview says that it has
  // the mask. The failures are the runtime's own, of an allocation it cannot
  // make, and the conversions after them must not find the runtime's error.
  {
    const std::string record = "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=/game/_hockeymon/rink_mask_0.png";
    int asked = 0;
    auto now = std::chrono::steady_clock::now();
    Printed printed;
    hm::playcropper::VaPreviewRinkMask::Seams seams;
    seams.allocate = [&](void** device, size_t bytes) {
      return ++asked <= 2 ? hm::gpu::AllocateDeviceReady(device, size_t(1) << 46)
                          : hm::gpu::AllocateDeviceReady(device, bytes);
    };
    seams.now = [&] { return now; };
    hm::playcropper::VaPreviewRinkMask tint(mask(1600, 900, 1600, 900, 640), record, seams);
    const auto convert = [&] {
      return grey.Convert(nullptr, nullptr, [&](hm::gpu::VaHipFrame& surface) {
        const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
        Check(output.ok(), output.status().ToString());
        const auto drawn = tint.Draw(*output, cropped, grey.worker.stream, std::nullopt);
        Check(drawn.ok(), drawn.ToString());
      });
    };
    const std::string failed = record + " status=texture-upload-failed retry=2s\n";
    Check(convert().bytes == plain.bytes && asked == 1, "a picture was tinted without the mask on the device");
    now += std::chrono::milliseconds(1999);
    Check(convert().bytes == plain.bytes && asked == 1, "the device was asked again before the failure's delay");
    now += std::chrono::milliseconds(1);
    Check(convert().bytes == plain.bytes && asked == 2, "the device was not asked again after the failure's delay");
    now += std::chrono::milliseconds(3999);
    Check(convert().bytes == plain.bytes && asked == 2, "the device was asked again before the second delay");
    Check(
        Printed::Out() == failed && Printed::Err().empty(),
        "a mask the device could not take was not said once: " + Printed::Out() + Printed::Err());
    now += std::chrono::milliseconds(1);
    side(convert(), 240, true, "after the device took the mask");
    side(convert(), 240, true, "with the mask on the device");
    Check(
        asked == 3 && Printed::Out() == failed + record + " status=loaded\n" && Printed::Err().empty(),
        "the preview did not say once that it has the mask: " + Printed::Out() + Printed::Err());
  }
}
} // namespace

// A preview's diagnostic layers lie under the mini-map, and under the brand
// mark where the conversion draws it, as on the panorama: a shape of the play
// tracker's that covers either does not hide it. Program's mark comes with
// the cropper's picture and is not this drawing's.
void LayersUnder(bool ten) {
  GreyPicture grey(ten);
  constexpr int kWidth = GreyPicture::kWidth, kHeight = GreyPicture::kHeight;
  struct Batch {
    NvDsBatchMeta* batch = nvds_create_batch_meta(1);
    ~Batch() {
      nvds_destroy_batch_meta(batch);
    }
    NvDsFrameMeta* Frame() {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      Check(frame, "acquire frame metadata");
      nvds_add_frame_meta_to_batch(batch, frame);
      return frame;
    }
  };
  // Two opaque white rectangles on a picture that is the whole panorama: one
  // over the lower right, where the brand mark is, and one over the upper
  // right, where the compact map is.
  hm::preview_overlay::OverlaySnapshot snapshot;
  snapshot.coordinate_width = kWidth;
  snapshot.coordinate_height = kHeight;
  for (const float top : {0.0F, 240.0F}) {
    NvOSD_RectParams rect{};
    rect.left = 280;
    rect.top = top;
    rect.width = 360;
    rect.height = 120;
    rect.border_width = 2;
    rect.border_color = {1, 1, 1, 1};
    rect.has_bg_color = 1;
    rect.bg_color = {1, 1, 1, 1};
    snapshot.play_rects.push_back(rect);
  }
  Batch batch;
  auto* shapes = batch.Frame();
  Check(hm::preview_overlay::add_prepared_overlay_snapshot_meta(shapes, snapshot), "attach the play tracker's drawing");
  hm::playcropper::VaPreviewLayers layers;
  const auto panorama = std::make_pair(kWidth, kHeight);
  const auto under = [&](const hm::playcropper::YuvOutput& picture) {
    return layers.Draw(picture, shapes, grey.worker.stream, false, true, panorama);
  };
  // The same shapes drawn after everything else, which hides what they cover.
  const auto over = [&](hm::gpu::VaHipFrame& surface) {
    const auto output = hm::playcropper::DescribeVaProgramOutput(surface, grey.info);
    Check(output.ok(), output.status().ToString());
    const auto drawn = layers.Draw(*output, shapes, grey.worker.stream, false, true, panorama);
    Check(drawn.ok(), drawn.ToString());
  };
  // How many luma samples of two pictures differ, inside a rectangle and
  // outside it. The chroma is left out: a shape drawn over the mark leaves a
  // level of the mark's red in a few chroma samples.
  const auto differing =
      [&](const GreyPicture::Planes& one, const GreyPicture::Planes& other, int left, int top, int right, int bottom) {
        std::pair<int, int> count{0, 0};
        for (int y = 0; y < kHeight; ++y)
          for (int x = 0; x < kWidth; ++x)
            if (one.luma[size_t(y) * kWidth + x] != other.luma[size_t(y) * kWidth + x])
              ++(x >= left && x < right && y >= top && y < bottom ? count.first : count.second);
        return count;
      };
  const auto ground = grey.Convert(nullptr, nullptr, {}, under);

  // The brand mark, in its rectangle at the lower right.
  hm::playcropper::VaArchiveWatermark mark;
  const auto marked = grey.Convert(nullptr, nullptr, {}, under, &mark);
  const auto mark_seen = differing(marked, ground, 280, 240, kWidth, kHeight);
  Check(
      mark_seen.first > 200 && mark_seen.second == 0,
      "the brand mark is not drawn over the layers: " + std::to_string(mark_seen.first) + " samples of it, " +
          std::to_string(mark_seen.second) + " elsewhere");
  // Preview density is independent of the mandatory mark's reference size.
  // On this 640x360 target, a 1280x720 reference halves both glyph dimensions.
  hm::playcropper::VaArchiveWatermark preview_mark(nullptr, std::make_pair(1280U, 720U));
  const auto preview_marked = grey.Convert(nullptr, nullptr, {}, under, &preview_mark);
  const auto preview_seen = differing(preview_marked, ground, 464, 304, kWidth, kHeight);
  Check(
      preview_seen.first > 50 && preview_seen.second == 0 && preview_seen.first < mark_seen.first,
      "preview watermark did not use its independent reference geometry");
  // The same shapes drawn after the mark hide it: no luma sample tells that
  // picture from the one without the mark. So the count above tells the order.
  const auto mark_hidden = differing(grey.Convert(nullptr, nullptr, over, {}, &mark), ground, 0, 0, kWidth, kHeight);
  Check(
      mark_hidden.first == 0,
      "shapes drawn after the brand mark do not hide it, so this case would not tell the order: " +
          std::to_string(mark_hidden.first));

  // The mini-map's panel, at the upper right.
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
  hm::playcropper::VaArchiveRinkMap drawer(map, hm::draw_display::RinkMiniMapPreferences("compact", "upper-right"));
  const auto mapped = grey.Convert(&drawer, &frame, {}, under);
  const auto map_seen = differing(mapped, ground, 280, 0, kWidth, 120);
  Check(
      map_seen.first > 200 && map_seen.second == 0,
      "the mini-map is not drawn over the layers: " + std::to_string(map_seen.first) + " samples of it, " +
          std::to_string(map_seen.second) + " elsewhere");
  const auto map_hidden = differing(grey.Convert(&drawer, &frame, over), ground, 0, 0, kWidth, kHeight);
  Check(
      map_hidden.first == 0,
      "shapes drawn after the mini-map do not hide it, so this case would not tell the order: " +
          std::to_string(map_hidden.first));
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    return hm::gpu::va_import_testing::UnderEachMode([] {
      Test(false);
      Test(true);
      RinkMap(false);
      RinkMap(true);
      PlayerBoxes(false);
      PlayerBoxes(true);
      PlayLayer(false);
      PlayLayer(true);
      RinkLayer(false);
      RinkLayer(true);
      LayersUnder(false);
      LayersUnder(true);
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
