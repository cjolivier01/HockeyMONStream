#include "hstream/src/libs/common/PackedFrameColor.h"

namespace hm {
namespace {
constexpr char kName[] = "GstHmPackedFrameColorV1";
const GstMetaInfo* ColorInfo() {
  // Both the plugin and the executable may link this translation unit. Only
  // the GStreamer registry lock is shared across their local initializers.
  // The default custom-meta transform and its lifetime belong to GStreamer.
  static const GstMetaInfo* info = [] {
    auto* registry = gst_registry_get();
    GST_OBJECT_LOCK(registry);
    const auto* existing = gst_meta_get_info(kName);
    static const gchar* tags[] = {nullptr};
    if (!existing)
      existing = gst_meta_register_custom(kName, tags, nullptr, nullptr, nullptr);
    GST_OBJECT_UNLOCK(registry);
    return existing && gst_meta_info_is_custom(existing) ? existing : nullptr;
  }();
  return info;
}

bool Valid(const GstVideoColorimetry& color) {
  // These built-in enum types are process-wide and static. Pin each class
  // once, instead of taking and dropping a type-class reference per frame.
  static auto* transfers = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_TRANSFER_FUNCTION));
  static auto* primaries = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_COLOR_PRIMARIES));
  return color.range == GST_VIDEO_COLOR_RANGE_0_255 && color.matrix == GST_VIDEO_COLOR_MATRIX_RGB &&
      color.transfer != GST_VIDEO_TRANSFER_UNKNOWN && color.primaries != GST_VIDEO_COLOR_PRIMARIES_UNKNOWN &&
      g_enum_get_value(transfers, color.transfer) && g_enum_get_value(primaries, color.primaries);
}
} // namespace

std::optional<GstVideoColorimetry> packed_frame_color(GstBuffer* buffer) {
  const auto* info = ColorInfo();
  if (!buffer || !info)
    return std::nullopt;
  gpointer state = nullptr;
  auto* meta = gst_buffer_iterate_meta_filtered(buffer, &state, info->api);
  if (!meta || meta->info != info || gst_buffer_iterate_meta_filtered(buffer, &state, info->api))
    return std::nullopt;
  const auto* fields = gst_custom_meta_get_structure(reinterpret_cast<GstCustomMeta*>(meta));
  gint transfer, primaries;
  if (!gst_structure_get_int(fields, "transfer", &transfer) || !gst_structure_get_int(fields, "primaries", &primaries))
    return std::nullopt;
  GstVideoColorimetry color{
      GST_VIDEO_COLOR_RANGE_0_255,
      GST_VIDEO_COLOR_MATRIX_RGB,
      static_cast<GstVideoTransferFunction>(transfer),
      static_cast<GstVideoColorPrimaries>(primaries)};
  return Valid(color) ? std::optional<GstVideoColorimetry>(color) : std::nullopt;
}

bool set_packed_frame_color(GstBuffer* buffer, const GstVideoColorimetry& color) {
  if (!buffer || !gst_buffer_is_writable(buffer) || !Valid(color))
    return false;
  const auto* info = ColorInfo();
  if (!info)
    return false;
  if (gst_buffer_get_meta(buffer, info->api)) {
    const auto existing = packed_frame_color(buffer);
    return existing && gst_video_colorimetry_is_equal(&*existing, &color);
  }
  auto* meta = reinterpret_cast<GstCustomMeta*>(gst_buffer_add_meta(buffer, info, nullptr));
  if (!meta)
    return false;
  gst_structure_set(
      gst_custom_meta_get_structure(meta),
      "transfer",
      G_TYPE_INT,
      static_cast<int>(color.transfer),
      "primaries",
      G_TYPE_INT,
      static_cast<int>(color.primaries),
      nullptr);
  return true;
}
} // namespace hm
