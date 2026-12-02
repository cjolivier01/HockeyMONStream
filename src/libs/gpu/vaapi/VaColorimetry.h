#pragma once

#include <gst/video/video.h>

namespace hm::gpu {
// Numeric colorimetry strings can contain values outside GStreamer's enums.
inline bool KnownColorValue(GType type, int value) {
  auto* values = G_ENUM_CLASS(g_type_class_ref(type));
  const bool known = value != 0 && g_enum_get_value(values, value) != nullptr;
  g_type_class_unref(values);
  return known;
}
} // namespace hm::gpu
