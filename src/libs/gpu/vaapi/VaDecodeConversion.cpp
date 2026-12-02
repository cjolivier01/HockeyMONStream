#include "hstream/src/libs/gpu/vaapi/VaDecodeConversion.h"

#include <gst/video/video-info-dma.h>

#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/YuvDecodeColor.h"

namespace hm::gpu {
namespace {
// Numeric colorimetry strings can contain values outside GStreamer's enums.
bool KnownColorValue(GType type, int value) {
  auto* values = G_ENUM_CLASS(g_type_class_ref(type));
  const bool known = value != 0 && g_enum_get_value(values, value) != nullptr;
  g_type_class_unref(values);
  return known;
}
} // namespace

absl::StatusOr<VaDecodeConversion> VaDecodeConversion::FromCaps(const GstCaps* caps) {
  if (!caps || !gst_caps_is_fixed(caps) || !gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:DMABuf"))
    return absl::InvalidArgumentError("VA conversion requires fixed DMA-BUF caps");

  const GstStructure* fields = gst_caps_get_structure(caps, 0);
  GstVideoInfoDmaDrm dma{};
  if (g_strcmp0(gst_structure_get_string(fields, "format"), "DMA_DRM") != 0 ||
      !gst_video_info_dma_drm_from_caps(&dma, caps) || dma.drm_modifier != 0 ||
      dma.vinfo.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE || dma.vinfo.width <= 0 ||
      dma.vinfo.height <= 0 || ((dma.vinfo.width | dma.vinfo.height) & 1))
    return absl::InvalidArgumentError("Expected progressive even-sized linear DMA_DRM input");
  VaDecodeConversion result;
  const auto format = GST_VIDEO_INFO_FORMAT(&dma.vinfo);
  if (format != GST_VIDEO_FORMAT_NV12 && format != GST_VIDEO_FORMAT_P010_10LE)
    return absl::InvalidArgumentError("VA conversion supports NV12 and P010");
  result.image_.width = dma.vinfo.width;
  result.image_.height = dma.vinfo.height;
  result.image_.format = format == GST_VIDEO_FORMAT_NV12 ? PixelFormat::kNv12 : PixelFormat::kP010;

  // GstVideoInfo can infer colorimetry and chroma site from image size. Use
  // the actual negotiated fields, including the original transfer function.
  GstVideoColorimetry color{};
  const char* color_name = gst_structure_get_string(fields, "colorimetry");
  if (!color_name || !gst_video_colorimetry_from_string(&color, color_name) ||
      color.matrix == GST_VIDEO_COLOR_MATRIX_RGB || !KnownColorValue(GST_TYPE_VIDEO_COLOR_PRIMARIES, color.primaries) ||
      !KnownColorValue(GST_TYPE_VIDEO_TRANSFER_FUNCTION, color.transfer))
    return absl::InvalidArgumentError("VA conversion needs explicit YUV colorimetry");
  const auto color_status = SetYuvDecodeColor(result.image_, color);
  if (!color_status.ok())
    return color_status;
  result.rgb_colorimetry_ = {GST_VIDEO_COLOR_RANGE_0_255, GST_VIDEO_COLOR_MATRIX_RGB, color.transfer, color.primaries};

  const char* site_name = gst_structure_get_string(fields, "chroma-site");
  const auto site = site_name ? gst_video_chroma_site_from_string(site_name) : GST_VIDEO_CHROMA_SITE_UNKNOWN;
  switch (site) {
    case GST_VIDEO_CHROMA_SITE_NONE:
    case GST_VIDEO_CHROMA_SITE_H_COSITED:
    case GST_VIDEO_CHROMA_SITE_V_COSITED:
    case GST_VIDEO_CHROMA_SITE_COSITED:
      result.siting_ = {bool(site & GST_VIDEO_CHROMA_SITE_H_COSITED), bool(site & GST_VIDEO_CHROMA_SITE_V_COSITED)};
      break;
    default:
      return absl::InvalidArgumentError("VA conversion needs explicit, non-alternating chroma siting");
  }
  return result;
}

absl::Status VaDecodeConversion::Convert(GstBuffer* input, NvBufSurface& output, hipStream_t stream) const {
  output.numFilled = 0;
  if (output.batchSize != 1 || !output.surfaceList || output.memType != NVBUF_MEM_CUDA_DEVICE)
    return absl::InvalidArgumentError("Expected one HIP device surface");
  const auto& entry = output.surfaceList[0];
  const auto& planes = entry.planeParams;
  const uint64_t row_bytes = static_cast<uint64_t>(image_.width) * 4;
  const uint64_t extent = static_cast<uint64_t>(entry.pitch) * (image_.height - 1) + row_bytes;
  if (!entry.dataPtr || entry.layout != NVBUF_LAYOUT_PITCH || entry.width != static_cast<unsigned>(image_.width) ||
      entry.height != static_cast<unsigned>(image_.height) || entry.pitch < row_bytes || planes.num_planes != 1 ||
      planes.offset[0] || planes.pitch[0] != entry.pitch || planes.width[0] != entry.width ||
      planes.height[0] != entry.height || planes.bytesPerPix[0] != 4 || extent > planes.psize[0] ||
      planes.psize[0] > entry.dataSize)
    return absl::InvalidArgumentError("Invalid packed RGB output geometry or pitch");
  PixelFormat format;
  switch (entry.colorFormat) {
    case NVBUF_COLOR_FORMAT_RGBA:
      format = PixelFormat::kRgba8;
      break;
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020:
      format = PixelFormat::kRgb10A2;
      break;
    default:
      return absl::InvalidArgumentError("Output must be RGBA or packed RGB10A2");
  }
  auto imported = VaHipFrame::Import(input, stream, VaHipFrame::Access::kRead);
  if (!imported.ok())
    return imported.status();
  auto& frame = **imported;
  const auto expected = image_.format == PixelFormat::kNv12 ? VaHipFrame::Format::kNv12 : VaHipFrame::Format::kP010;
  if (frame.device() != static_cast<int>(output.gpuId) || frame.format() != expected || frame.width() != entry.width ||
      frame.height() != entry.height || frame.plane_count() != 2)
    return absl::InvalidArgumentError("VA input disagrees with the negotiated format, geometry or output device");
  Image image = image_;
  image.plane0 = frame.plane(0).data;
  image.plane1 = frame.plane(1).data;
  image.pitch0 = frame.plane(0).pitch;
  image.pitch1 = frame.plane(1).pitch;
  const PackedRgb packed{entry.dataPtr, entry.pitch, image.width, image.height, format};
  const auto submitted = ConvertYuv420ToRgb(image, siting_, packed, stream);
  if (submitted != hipSuccess)
    return absl::InternalError(hipGetErrorString(submitted));
  const auto finished = frame.Complete();
  if (finished.ok())
    output.numFilled = 1;
  return finished;
}

} // namespace hm::gpu
