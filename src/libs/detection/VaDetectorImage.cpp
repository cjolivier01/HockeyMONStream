#include "hstream/src/libs/detection/VaDetectorImage.h"

#include "hstream/src/libs/gpu/vaapi/YuvDecodeColor.h"

namespace hm::detection {
absl::StatusOr<Image> DescribeVaDetectorImage(const gpu::VaHipFrame& frame, const GstVideoInfo& info) {
  if (frame.width() != static_cast<unsigned>(info.width) || frame.height() != static_cast<unsigned>(info.height))
    return absl::InvalidArgumentError("VA detector caps and imported geometry differ");
  if (info.colorimetry.transfer == GST_VIDEO_TRANSFER_SMPTE2084 ||
      info.colorimetry.transfer == GST_VIDEO_TRANSFER_ARIB_STD_B67)
    return absl::UnimplementedError("Tone-map HDR before SDR detector preprocessing");
  const auto& y = frame.plane(0);
  Image image{y.data, nullptr, y.pitch, 0, info.width, info.height, PixelFormat::kRgba8, 0, 0, 0, 0, 0, 0, 0};
  if (frame.format() == gpu::VaHipFrame::Format::kRgba8) {
    if (GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_RGBA)
      return absl::InvalidArgumentError("VA detector caps and imported pixel format differ");
    return image;
  }
  if (frame.format() != gpu::VaHipFrame::Format::kNv12 && frame.format() != gpu::VaHipFrame::Format::kP010)
    return absl::UnimplementedError("Unsupported VA detector pixel format");
  const bool ten_bit = frame.format() == gpu::VaHipFrame::Format::kP010;
  if (GST_VIDEO_INFO_FORMAT(&info) != (ten_bit ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12))
    return absl::InvalidArgumentError("VA detector caps and imported pixel format differ");
  image.format = ten_bit ? PixelFormat::kP010 : PixelFormat::kNv12;
  const auto& uv = frame.plane(1);
  image.plane1 = uv.data;
  image.pitch1 = uv.pitch;
  const auto status = gpu::SetYuvDecodeColor(image, info.colorimetry);
  if (!status.ok())
    return status;
  return image;
}
} // namespace hm::detection
