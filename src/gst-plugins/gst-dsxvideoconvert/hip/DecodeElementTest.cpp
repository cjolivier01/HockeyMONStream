#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>

#include <cstdint>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "nvbufsurface.h"

namespace {
void fill(GstBuffer* input, hipStream_t stream, bool ten) {
  auto imported = hm::gpu::VaHipFrame::Import(input, stream, hm::gpu::VaHipFrame::Access::kWrite);
  g_assert_true(imported.ok());
  for (unsigned i = 0; i < 2; ++i) {
    const auto& plane = (*imported)->plane(i);
    if (ten) {
      const uint16_t sample = (i == 0 ? 940 : 512) << 6;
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
          hipMemset2DAsync(plane.data, plane.pitch, i == 0 ? 16 : 128, plane.row_bytes, plane.height, stream),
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
      "hstreamlosslessmux name=mux batch-size=2 sync-inputs=false ! appsink name=sink sync=false enable-last-sample=false",
      &error);
  g_assert_no_error(error);
  GstElement* mux = gst_bin_get_by_name(GST_BIN(pipe), "mux");
  GstPad* mux_src = gst_element_get_static_pad(mux, "src");
  GstElement* sink = gst_bin_get_by_name(GST_BIN(pipe), "sink");
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (bool ten : {false, true}) {
    auto info = video_info(ten);
    auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
    g_assert_true(pool.ok());
    GstElement* source = gst_bin_get_by_name(GST_BIN(pipe), ten ? "right" : "left");
    gst_app_src_set_caps(GST_APP_SRC(source), (*pool)->caps());
    auto buffer = (*pool)->Acquire();
    g_assert_true(buffer.ok());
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
  GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
  g_assert_nonnull(sample);
  GstMapInfo map = GST_MAP_INFO_INIT;
  auto* buffer = gst_sample_get_buffer(sample);
  g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
  const auto* batch = reinterpret_cast<const NvBufSurface*>(map.data);
  g_assert_cmpuint(batch->numFilled, ==, 2);
  bool saw_rgba = false, saw_rgb10 = false;
  for (guint i = 0; i < batch->numFilled; ++i) {
    const auto& entry = batch->surfaceList[i];
    if (entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA && entry.width == 66 && entry.height == 16)
      saw_rgba = true;
    if (entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 && entry.width == 100 && entry.height == 32)
      saw_rgb10 = true;
  }
  g_assert_true(saw_rgba && saw_rgb10);
  gst_buffer_unmap(buffer, &map);
  gst_sample_unref(sample);
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(mux_src);
  gst_object_unref(mux);
  gst_object_unref(sink);
  gst_object_unref(pipe);
}

void check_camera_input(hipStream_t stream, bool transposed, bool flipped) {
  const auto info = video_info(false);
  auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
  g_assert_true(pool.ok());
  const auto input = (*pool)->Acquire();
  g_assert_true(input.ok());
  fill(*input, stream, false);
  hm::gpu::VaVideoFrame frame;
  frame.sample.reset(gst_sample_new(*input, (*pool)->caps(), nullptr, nullptr));
  gst_buffer_unref(*input);
  frame.source_uri = g_quark_from_static_string("file:///camera.mp4");
  frame.source_pts = 0;
  frame.display = {transposed, {flipped, false}};
  hm::gpu::VaCameraSourceInput camera(
      0, {}, transposed ? info.height : info.width, transposed ? info.width : info.height);
  const auto sample = camera.Prepare(frame, 0, 0, GST_SECOND / 30);
  g_assert_true(sample.ok());
  GError* parse = nullptr;
  auto* pipe = gst_parse_launch("appsrc name=source format=time ! dsxvideoconvert output-buffers=1 ! fakesink", &parse);
  g_assert_no_error(parse);
  auto* appsrc = GST_APP_SRC(gst_bin_get_by_name(GST_BIN(pipe), "source"));
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint(gst_app_src_push_sample(appsrc, sample->get()), ==, GST_FLOW_OK);
  gst_app_src_end_of_stream(appsrc);
  auto* bus = gst_element_get_bus(pipe);
  auto* terminal =
      gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
  g_assert_nonnull(terminal);
  g_assert_cmpint(GST_MESSAGE_TYPE(terminal), ==, flipped || transposed ? GST_MESSAGE_ERROR : GST_MESSAGE_EOS);
  gst_message_unref(terminal);
  gst_object_unref(bus);
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(appsrc);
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
  check_camera_input(stream, false, false);
  check_camera_input(stream, false, true);
  check_camera_input(stream, true, false);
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
  const int rc = hm::gpu::va_import_testing::UnderEachMode(run);
  gst_object_unref(plugin);
  return rc;
}
