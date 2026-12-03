#pragma once

#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>

#include <algorithm>
#include <filesystem>

namespace hm::gpu::test {
// Software encodes the synthetic recording so an encoder error cannot
// corrupt both sides of a hardware round trip. Luma varies by frame. Two
// different starting values distinguish the cameras in a stereo graph.
inline void WriteMain10Camera(
    const std::filesystem::path& recording,
    int width,
    int height,
    int fps,
    int frames,
    int initial_luma,
    GstVideoColorPrimaries primaries = GST_VIDEO_COLOR_PRIMARIES_BT2020) {
  g_assert_true(primaries == GST_VIDEO_COLOR_PRIMARIES_BT2020 || primaries == GST_VIDEO_COLOR_PRIMARIES_BT709);
  const bool rec709 = primaries == GST_VIDEO_COLOR_PRIMARIES_BT709;
  GError* error{};
  auto* graph = gst_parse_launch(
      "appsrc name=camera format=time ! x265enc name=encoder speed-preset=ultrafast tune=zerolatency "
      "! h265parse ! mp4mux ! filesink name=output",
      &error);
  g_assert_no_error(error);
  auto* encoder = gst_bin_get_by_name(GST_BIN(graph), "encoder");
  g_object_set(
      encoder,
      "option-string",
      rec709 ? "pools=none:frame-threads=1:chromaloc=0:colorprim=1:transfer=1:colormatrix=1"
             : "pools=none:frame-threads=1:chromaloc=0:colorprim=9:transfer=14:colormatrix=9",
      nullptr);
  gst_object_unref(encoder);
  auto* input = gst_bin_get_by_name(GST_BIN(graph), "camera");
  auto* output = gst_bin_get_by_name(GST_BIN(graph), "output");
  g_object_set(output, "location", recording.c_str(), nullptr);
  GstVideoInfo info{};
  g_assert_true(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420_10LE, width, height));
  info.fps_n = fps;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_MPEG2;
  g_assert_true(gst_video_colorimetry_from_string(&info.colorimetry, rec709 ? "bt709" : "bt2020-10"));
  GstCaps* caps = gst_video_info_to_caps(&info);
  gst_app_src_set_caps(GST_APP_SRC(input), caps);
  gst_caps_unref(caps);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (int n = 0; n < frames; ++n) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, info.size, nullptr);
    GstVideoFrame image{};
    g_assert_true(gst_video_frame_map(&image, &info, buffer, GST_MAP_WRITE));
    const int code[] = {4 * (initial_luma + 6 * (n % 8)), 4 * 97, 4 * 192};
    for (unsigned c = 0; c < 3; ++c) {
      auto* row = GST_VIDEO_FRAME_COMP_DATA(&image, c);
      for (int y = 0; y < GST_VIDEO_FRAME_COMP_HEIGHT(&image, c); ++y) {
        std::fill_n(reinterpret_cast<uint16_t*>(row), GST_VIDEO_FRAME_COMP_WIDTH(&image, c), code[c]);
        row += GST_VIDEO_FRAME_COMP_STRIDE(&image, c);
      }
    }
    gst_video_frame_unmap(&image);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(n, GST_SECOND, fps);
    GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(n + 1, GST_SECOND, fps) - GST_BUFFER_PTS(buffer);
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(input), buffer), ==, GST_FLOW_OK);
  }
  gst_app_src_end_of_stream(GST_APP_SRC(input));
  auto* bus = gst_element_get_bus(graph);
  auto* message = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  g_assert_nonnull(message);
  g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
  gst_message_unref(message);
  gst_element_set_state(graph, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(output);
  gst_object_unref(input);
  gst_object_unref(graph);
}
} // namespace hm::gpu::test
