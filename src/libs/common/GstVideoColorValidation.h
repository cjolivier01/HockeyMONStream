#pragma once

#include <gst/video/video.h>

namespace hm {
// Validate all four fields before using colorimetry supplied by C parsers.
bool valid_video_colorimetry(const GstVideoColorimetry& color);
} // namespace hm
