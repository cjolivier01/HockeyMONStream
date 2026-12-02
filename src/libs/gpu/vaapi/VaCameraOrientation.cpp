#include "hstream/src/libs/gpu/vaapi/VaCameraOrientation.h"

#include <gst/video/gstvideoaffinetransformationmeta.h>

namespace hm::gpu {
std::optional<media::DisplayTransform> CameraOrientation(GstBuffer* buffer) {
  if (!buffer)
    return std::nullopt;
  gpointer state = nullptr;
  const auto api = GST_VIDEO_AFFINE_TRANSFORMATION_META_API_TYPE;
  const auto* meta = gst_buffer_iterate_meta_filtered(buffer, &state, api);
  if (!meta)
    return media::DisplayTransform{};
  if (gst_buffer_iterate_meta_filtered(buffer, &state, api))
    return std::nullopt;
  const auto& m = reinterpret_cast<const GstVideoAffineTransformationMeta*>(meta)->matrix;
  for (int i : {2, 3, 6, 7, 8, 9, 11, 12, 13, 14})
    if (m[i] != 0.f)
      return std::nullopt;
  if (m[10] != 1.f || m[15] != 1.f)
    return std::nullopt;
  const auto unit = [](float x) { return x == 1.f || x == -1.f; };
  if (m[1] == 0.f && m[4] == 0.f && unit(m[0]) && unit(m[5]))
    return media::DisplayTransform{false, {m[0] < 0.f, m[5] < 0.f}};
  // GStreamer's positive Y points up. Transposing image axes negates both
  // off-diagonal coefficients of the camera's centred-coordinate matrix.
  if (m[0] == 0.f && m[5] == 0.f && unit(m[1]) && unit(m[4]))
    return media::DisplayTransform{true, {m[4] > 0.f, m[1] > 0.f}};
  return std::nullopt;
}
} // namespace hm::gpu
