#pragma once

#include <gst/video/video.h>
#include <optional>

namespace hm {
// Full-range packed RGB after color conversion. The GPU surface's format
// records its packing; the source's transfer function and primaries travel
// with the frame, including through the SDK mux's metadata copy.
bool is_packed_frame_color_meta(const GstMeta* meta);
bool set_packed_frame_color(GstBuffer* buffer, const GstVideoColorimetry& color);
std::optional<GstVideoColorimetry> packed_frame_color(GstBuffer* buffer);
} // namespace hm
