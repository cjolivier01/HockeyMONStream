#include "hstream/src/libs/common/PackedFrameColor.h"

#include <memory>

namespace {
using Buffer = std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)>;
Buffer NewBuffer() {
  return Buffer(gst_buffer_new(), gst_buffer_unref);
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  auto input = NewBuffer(), carrier = NewBuffer(), demuxed = NewBuffer();
  const GstVideoColorimetry rgb{
      GST_VIDEO_COLOR_RANGE_0_255,
      GST_VIDEO_COLOR_MATRIX_RGB,
      GST_VIDEO_TRANSFER_SMPTE2084,
      GST_VIDEO_COLOR_PRIMARIES_BT2020};
  const GstVideoColorimetry sdr{
      GST_VIDEO_COLOR_RANGE_0_255,
      GST_VIDEO_COLOR_MATRIX_RGB,
      GST_VIDEO_TRANSFER_BT709,
      GST_VIDEO_COLOR_PRIMARIES_BT709};
  GstVideoColorimetry malformed{};
  g_assert_true(gst_video_colorimetry_from_string(&malformed, "1:1:99:-44"));
  g_assert_false(hm::set_packed_frame_color(input.get(), malformed));
  g_assert_false(hm::packed_frame_color(input.get()).has_value());
  g_assert_true(hm::set_packed_frame_color(input.get(), rgb));
  g_assert_true(hm::set_packed_frame_color(input.get(), rgb));
  g_assert_false(hm::set_packed_frame_color(input.get(), sdr));
  g_assert_true(gst_buffer_copy_into(carrier.get(), input.get(), GST_BUFFER_COPY_META, 0, -1));
  input.reset();
  g_assert_cmpuint(gst_buffer_n_memory(carrier.get()), ==, 0);
  g_assert_true(gst_buffer_copy_into(demuxed.get(), carrier.get(), GST_BUFFER_COPY_META, 0, -1));
  auto* source = gst_buffer_get_custom_meta(carrier.get(), "GstHmPackedFrameColorV1");
  gst_structure_set(gst_custom_meta_get_structure(source), "transfer", G_TYPE_INT, 9999, nullptr);
  g_assert_false(hm::packed_frame_color(carrier.get()).has_value());
  gst_structure_set(
      gst_custom_meta_get_structure(source),
      "transfer",
      G_TYPE_INT,
      int(rgb.transfer),
      "primaries",
      G_TYPE_INT,
      -99,
      nullptr);
  g_assert_false(hm::packed_frame_color(carrier.get()).has_value());
  carrier.reset();
  auto color = hm::packed_frame_color(demuxed.get());
  g_assert_true(color && gst_video_colorimetry_is_equal(&*color, &rgb));
  g_assert_nonnull(gst_buffer_add_custom_meta(demuxed.get(), "GstHmPackedFrameColorV1"));
  g_assert_false(hm::packed_frame_color(demuxed.get()).has_value());
  auto shared = NewBuffer();
  gst_buffer_ref(shared.get());
  g_assert_false(hm::set_packed_frame_color(shared.get(), rgb));
  gst_buffer_unref(shared.get());
  return 0;
}
