#include "hstream/src/libs/common/GstVideoColorValidation.h"

#include <cstring>

namespace hm {
namespace {
template <typename Enum>
bool known(const Enum& field, GEnumClass* values) {
  // gst_video_colorimetry_from_string accepts arbitrary integer codes. Reading
  // an out-of-range value as a C++ enum is undefined, even for a comparison.
  gint code;
  static_assert(sizeof(code) == sizeof(field));
  std::memcpy(&code, &field, sizeof(code));
  return code > 0 && g_enum_get_value(values, code);
}
} // namespace

bool valid_video_colorimetry(const GstVideoColorimetry& color) {
  // Pin GStreamer's built-in enum classes once for caps and per-frame callers.
  static auto* ranges = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_COLOR_RANGE));
  static auto* matrices = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_COLOR_MATRIX));
  static auto* transfers = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_TRANSFER_FUNCTION));
  static auto* primaries = G_ENUM_CLASS(g_type_class_ref(GST_TYPE_VIDEO_COLOR_PRIMARIES));
  return known(color.range, ranges) && known(color.matrix, matrices) && known(color.transfer, transfers) &&
      known(color.primaries, primaries);
}
} // namespace hm
