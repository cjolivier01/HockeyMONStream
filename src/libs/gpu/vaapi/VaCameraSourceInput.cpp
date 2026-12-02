#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"

#include <gst/video/gstvideoaffinetransformationmeta.h>
#include <gst/video/gstvideometa.h>

#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"

namespace hm::gpu {
namespace {
using Buffer = std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)>;

// Copy only a header and the decoder's video layout. Duplicating arbitrary
// GstMemory through gst_buffer_copy can fall back to copying pixels if the
// memory has an exclusive writer. Holding another shared exclusive reference
// across the append prevents that fallback.
absl::StatusOr<Buffer> CameraHeader(GstBuffer* input) {
  GstVideoMeta* layout = gst_buffer_get_video_meta(input);
  if (!layout || !layout->meta.info->transform_func || !gst_buffer_n_memory(input))
    return absl::InvalidArgumentError("Missing VA video layout or memory");
  Buffer header(gst_buffer_new(), gst_buffer_unref);
  for (guint i = 0; i < gst_buffer_n_memory(input); ++i) {
    GstMemory* memory = gst_buffer_peek_memory(input, i);
    if (GST_MEMORY_IS_NO_SHARE(memory) || !gst_memory_lock(memory, GST_LOCK_FLAG_EXCLUSIVE))
      return absl::FailedPreconditionError("Decoder surface still has a writer or cannot be shared");
    gst_buffer_append_memory(header.get(), gst_memory_ref(memory));
    gst_memory_unlock(memory, GST_LOCK_FLAG_EXCLUSIVE);
  }
  GstMetaTransformCopy copy{FALSE, 0, gst_buffer_get_size(input)};
  if (!layout->meta.info->transform_func(header.get(), &layout->meta, input, _gst_meta_transform_copy, &copy) ||
      !gst_buffer_add_parent_buffer_meta(header.get(), input))
    return absl::InternalError("Cannot keep the decoded layout and surface owner");
  gst_buffer_copy_into(header.get(), input, GST_BUFFER_COPY_FLAGS, 0, -1);
  return header;
}

void SetOrientation(GstVideoAffineTransformationMeta* meta, media::DisplayTransform display) {
  // GStreamer uses centred coordinates with positive Y up. Transposing the
  // displayed image (Y down) exchanges and negates both matrix axes.
  const float sx = display.flip.horizontal ? -1.f : 1.f;
  const float sy = display.flip.vertical ? -1.f : 1.f;
  meta->matrix[0] = display.transpose ? 0.f : sx;
  meta->matrix[1] = display.transpose ? -sy : 0.f;
  meta->matrix[4] = display.transpose ? -sx : 0.f;
  meta->matrix[5] = display.transpose ? 0.f : sy;
}
} // namespace

absl::StatusOr<VaCameraSourceInput::Sample> VaCameraSourceInput::Prepare(
    const VaVideoFrame& frame,
    uint64_t sequence,
    GstClockTime pts,
    GstClockTime duration) {
  if (!frame.sample || !frame.source_uri || !GST_CLOCK_TIME_IS_VALID(frame.source_pts) ||
      !GST_CLOCK_TIME_IS_VALID(pts) || !GST_CLOCK_TIME_IS_VALID(duration) || !duration)
    return absl::InvalidArgumentError("A camera sample needs its physical chapter, timestamp and pair clock");

  auto* input = gst_sample_get_buffer(frame.sample.get());
  auto* caps = gst_sample_get_caps(frame.sample.get());
  if (!input || !caps || !gst_caps_is_fixed(caps) ||
      !gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:DMABuf"))
    return absl::InvalidArgumentError("Camera source requires fixed DMA-BUF caps");
  const auto display = frame.display.corrected(correction_);
  int width = 0, height = 0;
  const auto* fields = gst_caps_get_structure(caps, 0);
  if (!gst_structure_get_int(fields, "width", &width) || !gst_structure_get_int(fields, "height", &height) ||
      width <= 0 || height <= 0 || (display.transpose ? height : width) != display_width_ ||
      (display.transpose ? width : height) != display_height_)
    return absl::FailedPreconditionError("Displayed camera dimensions differ from the saved calibration");

  if (!input_caps_ || transposed_ != display.transpose ||
      (caps != input_caps_.get() && !gst_caps_is_equal(caps, input_caps_.get()))) {
    input_caps_.reset(gst_caps_ref(caps));
    transposed_ = display.transpose;
    output_caps_.reset(gst_caps_copy(caps));
    gst_caps_set_simple(output_caps_.get(), kDisplayTransposed, G_TYPE_BOOLEAN, transposed_, nullptr);
  }
  auto header = CameraHeader(input);
  if (!header.ok())
    return header.status();
  auto* buffer = header->get();
  auto* affine = gst_buffer_add_video_affine_transformation_meta(buffer);
  if (!affine || !hm::add_decoded_frame_sequence_meta(buffer, camera_, sequence, frame.source_uri, frame.source_pts))
    return absl::InternalError("Cannot attach camera orientation or decoded sequence");
  SetOrientation(affine, display);
  GST_BUFFER_PTS(buffer) = pts;
  GST_BUFFER_DTS(buffer) = GST_CLOCK_TIME_NONE;
  GST_BUFFER_DURATION(buffer) = duration;
  return Sample(gst_sample_new(buffer, output_caps_.get(), nullptr, nullptr), gst_sample_unref);
}
} // namespace hm::gpu
