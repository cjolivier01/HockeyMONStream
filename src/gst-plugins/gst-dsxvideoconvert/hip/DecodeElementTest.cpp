#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/gstvideoaffinetransformationmeta.h>
#include <gst/video/video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "nvbufsurface.h"

namespace {
void fill(GstBuffer* input, hipStream_t stream, bool ten, bool invert = false) {
  auto imported = hm::gpu::VaHipFrame::Import(input, stream, hm::gpu::VaHipFrame::Access::kWrite);
  g_assert_true(imported.ok());
  for (unsigned i = 0; i < 2; ++i) {
    const auto& plane = (*imported)->plane(i);
    if (ten) {
      const uint16_t sample = (i == 0 ? (invert ? 64 : 940) : 512) << 6;
      std::vector<uint16_t> data(plane.row_bytes / 2 * plane.height, sample);
      g_assert_cmpint(
          hipMemcpy2D(
              plane.data,
              plane.pitch,
              data.data(),
              plane.row_bytes,
              plane.row_bytes,
              plane.height,
              hipMemcpyHostToDevice),
          ==,
          hipSuccess);
    } else {
      g_assert_cmpint(
          hipMemset2DAsync(plane.data, plane.pitch, i == 0 ? (invert ? 235 : 16) : 128, plane.row_bytes, plane.height, stream),
          ==,
          hipSuccess);
    }
  }
  g_assert_true((*imported)->Complete().ok());
}

void verify(GstSample* sample, const GstVideoInfo& source, bool ten) {
  const auto* caps = gst_sample_get_caps(sample);
  g_assert_true(gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:NVMM"));
  GstVideoInfo result{};
  g_assert_true(gst_video_info_from_caps(&result, caps));
  g_assert_cmpint(GST_VIDEO_INFO_FORMAT(&result), ==, ten ? GST_VIDEO_FORMAT_RGB10A2_LE : GST_VIDEO_FORMAT_RGBA);
  g_assert_cmpint(result.colorimetry.transfer, ==, source.colorimetry.transfer);
  g_assert_cmpint(result.colorimetry.primaries, ==, source.colorimetry.primaries);
  g_assert_cmpint(result.colorimetry.matrix, ==, GST_VIDEO_COLOR_MATRIX_RGB);
  g_assert_cmpint(result.colorimetry.range, ==, GST_VIDEO_COLOR_RANGE_0_255);
  g_assert_false(gst_structure_has_field(gst_caps_get_structure(caps, 0), "chroma-site"));
  auto* buffer = gst_sample_get_buffer(sample);
  const auto color = hm::packed_frame_color(buffer);
  g_assert_true(color.has_value());
  g_assert_true(gst_video_colorimetry_is_equal(&*color, &result.colorimetry));
  g_assert_null(gst_buffer_get_parent_buffer_meta(buffer));
  auto sequence = hm::decoded_frame_sequence(buffer);
  g_assert_true(sequence.has_value());
  g_assert_cmpuint(sequence->sequence, ==, ten ? 12 : 11);
  GstMapInfo map = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
  g_assert_cmpuint(map.size, ==, sizeof(NvBufSurface));
  const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
  g_assert_cmpuint(surface->batchSize, ==, 1);
  g_assert_cmpuint(surface->numFilled, ==, 1);
  const auto& out = surface->surfaceList[0];
  g_assert_cmpuint(out.width, ==, source.width);
  g_assert_cmpuint(out.height, ==, source.height);
  std::vector<uint32_t> pixels(out.width * out.height);
  g_assert_cmpint(
      hipMemcpy2D(
          pixels.data(), out.width * 4, out.dataPtr, out.pitch, out.width * 4, out.height, hipMemcpyDeviceToHost),
      ==,
      hipSuccess);
  for (const auto p : pixels)
    g_assert_cmphex(p, ==, ten ? 0xffffffffu : 0xff000000u);
  gst_buffer_unmap(buffer, &map);
}

GstVideoInfo video_info(bool ten) {
  GstVideoInfo info{};
  g_assert_true(gst_video_info_set_format(
      &info, ten ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, ten ? 100 : 66, ten ? 32 : 16));
  info.fps_n = 30;
  info.fps_d = 1;
  info.chroma_site = ten ? GST_VIDEO_CHROMA_SITE_MPEG2 : GST_VIDEO_CHROMA_SITE_JPEG;
  g_assert_true(gst_video_colorimetry_from_string(&info.colorimetry, ten ? "bt2020" : "bt601"));
  return info;
}

void check_mux(hipStream_t stream) {
  GError* error = nullptr;
  GstElement* pipe = gst_parse_launch(
      "appsrc name=left format=time ! dsxvideoconvert output-buffers=2 ! mux.sink_0 "
      "appsrc name=right format=time ! dsxvideoconvert output-buffers=2 ! mux.sink_1 "
      "hstreamlosslessmux name=mux batch-size=2 sync-inputs=false ! hstreambatchdemux name=demux "
      "demux.src_0 ! appsink name=first async=false sync=false enable-last-sample=false "
      "demux.src_1 ! appsink name=second async=false sync=false enable-last-sample=false",
      &error);
  g_assert_no_error(error);
  GstElement* mux = gst_bin_get_by_name(GST_BIN(pipe), "mux");
  GstPad* mux_src = gst_element_get_static_pad(mux, "src");
  std::array<std::unique_ptr<hm::gpu::VaOutputPool>, 2> pools;
  std::array<GstMemory*, 2> original{};
  std::array<void*, 2> batched_pixels{};
  gst_pad_add_probe(mux_src, GST_PAD_PROBE_TYPE_BUFFER, [](GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& pixels = *static_cast<std::array<void*, 2>*>(data);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    GstMapInfo map = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
    const auto* batch = reinterpret_cast<const NvBufSurface*>(map.data);
    g_assert_cmpuint(batch->numFilled, ==, 2);
    for (guint i = 0; i < batch->numFilled; ++i) {
      const auto& entry = batch->surfaceList[i];
      const bool ten = entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
      g_assert_true(ten || entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA);
      g_assert_cmpuint(entry.width, ==, ten ? 100 : 66);
      g_assert_cmpuint(entry.height, ==, ten ? 32 : 16);
      pixels[ten] = entry.dataPtr;
    }
    g_assert_nonnull(pixels[0]);
    g_assert_nonnull(pixels[1]);
    gst_buffer_unmap(buffer, &map);
    return GST_PAD_PROBE_OK;
  }, &batched_pixels, nullptr);
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (bool ten : {false, true}) {
    auto info = video_info(ten);
    auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
    g_assert_true(pool.ok());
    GstElement* source = gst_bin_get_by_name(GST_BIN(pipe), ten ? "right" : "left");
    gst_app_src_set_caps(GST_APP_SRC(source), (*pool)->caps());
    auto buffer = (*pool)->Acquire();
    g_assert_true(buffer.ok());
    original[ten] = gst_buffer_peek_memory(*buffer, 0);
    pools[ten] = std::move(*pool);
    fill(*buffer, stream, ten);
    GST_BUFFER_PTS(*buffer) = 0;
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), *buffer), ==, GST_FLOW_OK);
    if (!ten) {
      // Start the second camera only after the mux advertises camera zero's
      // negotiated caps (including its different dimensions and batch size).
      const auto until = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
      while (!gst_pad_has_current_caps(mux_src) && g_get_monotonic_time() < until)
        g_usleep(1000);
      g_assert_true(gst_pad_has_current_caps(mux_src));
    }
    gst_object_unref(source);
  }
  std::array<GstSample*, 2> delivered{};
  for (size_t i = 0; i < delivered.size(); ++i) {
    auto* sink = gst_bin_get_by_name(GST_BIN(pipe), i == 0 ? "first" : "second");
    delivered[i] = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
    g_assert_nonnull(delivered[i]);
    gst_object_unref(sink);
  }
  // Each demux child still owns its packed pixels and their original mux
  // batch. Reacquire both single-slot VA pools before releasing either child.
  for (size_t i = 0; i < pools.size(); ++i) {
    const auto slot = pools[i]->Acquire();
    g_assert_true(slot.ok());
    g_assert_true(gst_buffer_peek_memory(*slot, 0) == original[i]);
    fill(*slot, stream, i == 1, true);
    gst_buffer_unref(*slot);
  }
  for (size_t i = 0; i < delivered.size(); ++i) {
    auto* view = gst_sample_get_buffer(delivered[i]);
    GstMapInfo map = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(view, &map, GST_MAP_READ));
    const auto* frame = reinterpret_cast<const NvBufSurface*>(map.data);
    g_assert_cmpuint(frame->numFilled, ==, 1);
    g_assert_true(frame->surfaceList[0].dataPtr == batched_pixels[i]);
    uint32_t pixel{};
    g_assert_cmpint(hipMemcpy(&pixel, frame->surfaceList[0].dataPtr, sizeof(pixel), hipMemcpyDeviceToHost), ==,
                    hipSuccess);
    g_assert_cmphex(pixel, ==, i == 0 ? 0xff000000u : 0xffffffffu);
    gst_buffer_unmap(view, &map);
    gst_sample_unref(delivered[i]);
  }
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(mux_src);
  gst_object_unref(mux);
  gst_object_unref(pipe);
}

unsigned luma_code(unsigned x, unsigned y, bool ten) {
  // Each coded axis contributes differently. All codes lie in the limited
  // range passed by the test caps, including non-eight-bit codes on P010.
  return ten ? 64 + (9 * x + 17 * y) % 877 : 16 + (3 * x + 7 * y) % 220;
}

template <class Sample>
void fill_pattern(GstBuffer* buffer, unsigned width, unsigned height, hipStream_t stream) {
  constexpr bool ten = sizeof(Sample) == 2;
  auto frame = hm::gpu::VaHipFrame::Import(buffer, stream, hm::gpu::VaHipFrame::Access::kWrite);
  g_assert_true(frame.ok());
  const unsigned shift = ten ? 6 : 0;
  std::vector<Sample> y(width * height);
  std::vector<Sample> uv(width * height / 2);
  const int midpoint = ten ? 512 : 128, step = ten ? 12 : 3;
  for (int row = 0; row < static_cast<int>(height / 2); ++row) {
    for (int pair = 0; pair < static_cast<int>(width / 2); ++pair) {
      uv[row * width + 2 * pair] = (midpoint + step * (pair - 13)) << shift;
      uv[row * width + 2 * pair + 1] = (midpoint + step * (13 - row)) << shift;
    }
  }
  for (unsigned row = 0; row < height; ++row)
    for (unsigned x = 0; x < width; ++x)
      y[row * width + x] = luma_code(x, row, ten) << shift;
  for (int n = 0; n < 2; ++n) {
    const auto& plane = (*frame)->plane(n);
    g_assert_cmpint(
        hipMemcpy2DAsync(
            plane.data,
            plane.pitch,
            n ? uv.data() : y.data(),
            width * sizeof(Sample),
            width * sizeof(Sample),
            plane.height,
            hipMemcpyHostToDevice,
            stream),
        ==,
        hipSuccess);
  }
  g_assert_true((*frame)->Complete().ok());
}

void check_oriented_pixels(
    GstSample* sample,
    const GstVideoInfo& input,
    bool ten,
    hm::media::DisplayTransform display,
    guint64 sequence) {
  const unsigned width = display.transpose ? input.height : input.width;
  const unsigned height = display.transpose ? input.width : input.height;
  GstVideoInfo output{};
  g_assert_true(gst_video_info_from_caps(&output, gst_sample_get_caps(sample)));
  g_assert_cmpuint(output.width, ==, width);
  g_assert_cmpuint(output.height, ==, height);
  g_assert_cmpint(output.par_n, ==, 3);
  g_assert_cmpint(output.par_d, ==, 2);
  GstBuffer* buffer = gst_sample_get_buffer(sample);
  g_assert_null(gst_buffer_get_video_affine_transformation_meta(buffer));
  const auto meta = hm::decoded_frame_sequence(buffer);
  g_assert_true(meta.has_value());
  g_assert_cmpuint(meta->source_id, ==, 1);
  g_assert_cmpuint(meta->sequence, ==, sequence);
  g_assert_cmpuint(meta->source_pts, ==, (sequence + 10) * GST_SECOND);
  g_assert_cmpuint(GST_BUFFER_PTS(buffer), ==, sequence * GST_SECOND);
  const auto color = hm::packed_frame_color(buffer);
  g_assert_true(color && gst_video_colorimetry_is_equal(&*color, &output.colorimetry));
  GstMapInfo map = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
  const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
  g_assert_cmpuint(surface->numFilled, ==, 1);
  const auto& entry = surface->surfaceList[0];
  std::vector<uint32_t> pixels(width * height);
  g_assert_cmpint(
      hipMemcpy2D(pixels.data(), width * 4, entry.dataPtr, entry.pitch, width * 4, height, hipMemcpyDeviceToHost),
      ==,
      hipSuccess);
  gst_buffer_unmap(buffer, &map);
  // Map each source sample forward. The GPU runs at an output pixel and
  // reconstructs chroma at that pixel's inverse-mapped coded position.
  const unsigned bits = ten ? 10 : 8;
  const unsigned mask = (1u << bits) - 1;
  for (int y = 0; y < input.height; ++y) {
    for (int x = 0; x < input.width; ++x) {
      const unsigned tx = display.transpose ? y : x, ty = display.transpose ? x : y;
      const unsigned dx = display.flip.horizontal ? width - 1 - tx : tx;
      const unsigned dy = display.flip.vertical ? height - 1 - ty : ty;
      const auto pixel = pixels[dy * width + dx];
      const double luma = (luma_code(x, y, ten) - (ten ? 64 : 16)) / double(ten ? 876 : 219);
      // The input has a linear Cb ramp in coded X and a Cr ramp in coded Y.
      // Subsampled chroma is centred on both NV12 axes, and cosited on P010 X.
      const double cx = std::clamp(x * .5 - (ten ? 0. : .25), 0., input.width * .5 - 1);
      const double cy = std::clamp(y * .5 - .25, 0., input.height * .5 - 1);
      const double cb = (cx - 13) * 3 / 224, cr = (13 - cy) * 3 / 224;
      const double kr = ten ? .2627 : .299, kb = ten ? .0593 : .114;
      const double r = luma + 2 * (1 - kr) * cr, b = luma + 2 * (1 - kb) * cb;
      const double channels[] = {r, (luma - kr * r - kb * b) / (1 - kr - kb), b};
      for (unsigned c = 0; c < 3; ++c) {
        const auto expected = std::lround(mask * std::clamp(channels[c], 0., 1.));
        g_assert_cmpint(std::abs(static_cast<long>((pixel >> (c * bits)) & mask) - expected), <=, 1);
      }
      g_assert_cmpuint(pixel >> (3 * bits), ==, ten ? 3 : 255);
    }
  }
}

void check_camera_chapters(hipStream_t stream, bool ten) {
  GError* parse = nullptr;
  auto* pipe = gst_parse_launch(
      "appsrc name=source format=time ! dsxvideoconvert output-buffers=2 ! "
      "appsink name=sink sync=false enable-last-sample=false wait-on-eos=false",
      &parse);
  g_assert_no_error(parse);
  auto* source = GST_APP_SRC(gst_bin_get_by_name(GST_BIN(pipe), "source"));
  auto* sink = GST_APP_SINK(gst_bin_get_by_name(GST_BIN(pipe), "sink"));
  auto* requested = gst_caps_from_string("video/x-raw(memory:NVMM),width=66,height=32,pixel-aspect-ratio=3/2");
  gst_caps_set_simple(requested, "format", G_TYPE_STRING, ten ? "RGB10A2_LE" : "RGBA", nullptr);
  gst_app_sink_set_caps(sink, requested);
  gst_caps_unref(requested);
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  hm::gpu::VaCameraSourceInput camera(1, {}, 66, 32);
  for (unsigned n = 0; n < 8; ++n) {
    const hm::media::DisplayTransform display{bool(n & 1), {bool(n & 2), bool(n & 4)}};
    auto info = video_info(ten);
    g_assert_true(gst_video_info_set_format(
        &info,
        ten ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12,
        display.transpose ? 32 : 66,
        display.transpose ? 66 : 32));
    info.fps_n = 30;
    info.fps_d = 1;
    info.par_n = display.transpose ? 2 : 3;
    info.par_d = display.transpose ? 3 : 2;
    info.chroma_site = ten ? GST_VIDEO_CHROMA_SITE_MPEG2 : GST_VIDEO_CHROMA_SITE_JPEG;
    g_assert_true(gst_video_colorimetry_from_string(&info.colorimetry, ten ? "bt2020" : "bt601"));
    auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
    g_assert_true(pool.ok());
    const auto input = (*pool)->Acquire();
    g_assert_true(input.ok());
    if (ten)
      fill_pattern<uint16_t>(*input, info.width, info.height, stream);
    else
      fill_pattern<uint8_t>(*input, info.width, info.height, stream);
    hm::gpu::VaVideoFrame frame;
    frame.sample.reset(gst_sample_new(*input, (*pool)->caps(), nullptr, nullptr));
    gst_buffer_unref(*input);
    frame.source_uri = g_quark_from_static_string("file:///orientation.mp4");
    frame.source_pts = (n + 10) * GST_SECOND;
    frame.display = display;
    const auto sample = camera.Prepare(frame, n, n * GST_SECOND, GST_SECOND);
    g_assert_true(sample.ok());
    g_assert_cmpint(gst_app_src_push_sample(source, sample->get()), ==, GST_FLOW_OK);
    auto* output = gst_app_sink_try_pull_sample(sink, 5 * GST_SECOND);
    g_assert_nonnull(output);
    check_oriented_pixels(output, info, ten, display, n);
    gst_sample_unref(output);
  }
  gst_app_src_end_of_stream(source);
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(source);
  gst_object_unref(sink);
  gst_object_unref(pipe);
}

int run() {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* conv = gst_element_factory_make("dsxvideoconvert", nullptr);
  GstElement* resample = gst_element_factory_make("dsxvideoconvert", nullptr);
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_assert_nonnull(conv);
  g_object_set(resample, "output-buffers", 2U, "disable-passthrough", TRUE, nullptr);
  g_object_set(source, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(conv, "output-buffers", 2U, nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, "wait-on-eos", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), source, conv, resample, sink, nullptr);
  g_assert_true(gst_element_link_many(source, conv, resample, sink, nullptr));
  g_assert_cmpint(gst_element_set_state(pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  hipStream_t stream = nullptr;
  g_assert_cmpint(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking), ==, hipSuccess);
  GstSample* retained = nullptr;
  GstVideoInfo first{};
  for (bool ten : {false, true}) {
    const auto info = video_info(ten);
    auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
    g_assert_true(pool.ok());
    gst_app_src_set_caps(GST_APP_SRC(source), (*pool)->caps());
    const auto input = (*pool)->Acquire();
    g_assert_true(input.ok());
    fill(*input, stream, ten);
    GST_BUFFER_PTS(*input) = ten ? GST_SECOND : 0;
    g_assert_true(hm::add_decoded_frame_sequence_meta(*input, 0, ten ? 12 : 11));
    auto* parent = gst_buffer_new();
    gst_buffer_add_parent_buffer_meta(*input, parent);
    gst_buffer_unref(parent);
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), *input), ==, GST_FLOW_OK);
    GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
    if (!sample) {
      GstBus* bus = gst_element_get_bus(pipeline);
      GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
      if (message) {
        GError* error = nullptr;
        gchar* debug = nullptr;
        gst_message_parse_error(message, &error, &debug);
        g_error("VA converter: %s (%s)", error->message, debug);
      }
      g_error("timed out pulling converted VA frame");
    }
    verify(sample, info, ten);
    // Conversion released the input before publishing the HIP surface.
    const auto reused = (*pool)->Acquire();
    g_assert_true(reused.ok());
    gst_buffer_unref(*reused);
    if (!ten) {
      retained = sample;
      first = info;
    } else {
      gst_sample_unref(sample);
      verify(retained, first, false);
      gst_sample_unref(retained);
    }
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  check_mux(stream);
  check_camera_chapters(stream, false);
  check_camera_chapters(stream, true);
  g_assert_cmpint(hipStreamDestroy(stream), ==, hipSuccess);
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 2);
  GError* error = nullptr;
  auto* plugin = gst_plugin_load_file(argv[1], &error);
  g_assert_no_error(error);
  g_assert_nonnull(plugin);
  g_assert_true(register_hstream_lossless_nvstreammux());
  g_assert_true(register_hstream_batch_demux());
  const int rc = hm::gpu::va_import_testing::UnderEachMode(run);
  gst_object_unref(plugin);
  return rc;
}
