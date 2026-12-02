#pragma once

#include <gst/video/video.h>

#include "absl/status/status.h"
#include "hstream/src/libs/gpu/Image.h"

namespace hm::gpu {
// ColorConvert and detector preprocessing both consume YUV in 0..255 units.
inline absl::Status SetYuvDecodeColor(Image& image, const GstVideoColorimetry& color) {
  const bool ten_bit = image.format == PixelFormat::kP010;
  double kr, kb;
  if (!gst_video_color_matrix_get_Kr_Kb(color.matrix, &kr, &kb))
    return absl::InvalidArgumentError("YUV input requires negotiated YUV color matrix");
  const double kg = 1 - kr - kb;
  const float codes = ten_bit ? 1023.f : 255.f;
  const float factor = ten_bit ? 4.f : 1.f;
  float chroma_scale;
  if (color.range == GST_VIDEO_COLOR_RANGE_16_235) {
    image.y_offset = 16 * factor * 255 / codes;
    image.uv_offset = 128 * factor * 255 / codes;
    image.y_scale = codes / (219 * factor);
    chroma_scale = codes / (224 * factor);
  } else if (color.range == GST_VIDEO_COLOR_RANGE_0_255) {
    image.y_offset = 0;
    image.uv_offset = 128 * factor * 255 / codes;
    image.y_scale = 1;
    chroma_scale = 1;
  } else
    return absl::InvalidArgumentError("YUV input requires negotiated YUV range");
  image.r_v = 2 * (1 - kr) * chroma_scale;
  image.b_u = 2 * (1 - kb) * chroma_scale;
  image.g_u = -2 * kb * (1 - kb) / kg * chroma_scale;
  image.g_v = -2 * kr * (1 - kr) / kg * chroma_scale;
  return absl::OkStatus();
}
} // namespace hm::gpu
