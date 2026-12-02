#include "hstream/src/libs/program/VaSinkConversion.h"

#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/gpu/vaapi/PackedHipSurface.h"
#include "hstream/src/libs/program/VaProgramOutput.h"

namespace hm::playcropper {
absl::StatusOr<gpu::RgbResizeFilter> VaArchiveFilter(program::ArchiveInterpolation method) {
  using Method = program::ArchiveInterpolation;
  using Filter = gpu::RgbResizeFilter;
  switch (method) {
    case Method::kNicest:
      g_printerr("AMD archive interpolation algo4 (nicest) selects nearest sampling\n");
      return Filter::kNearest;
    case Method::kDefault:
    case Method::kNearest:
      return Filter::kNearest;
    case Method::kBilinear:
      return Filter::kBilinear;
    case Method::kSuper:
      return Filter::kArea;
    case Method::kCubic:
      return Filter::kCubic;
    case Method::kLanczos:
      return Filter::kLanczos;
  }
  return absl::InvalidArgumentError("Unknown archive interpolation method");
}

absl::StatusOr<std::unique_ptr<gpu::VaHipFrame>> ConvertToVaSinkSurface(
    const NvBufSurface& input,
    const GstVideoColorimetry& rgb,
    GstBuffer* output,
    const GstVideoInfo& info,
    gpu::RgbResizeFilter filter,
    hipStream_t stream) {
  if (input.numFilled != 1)
    return absl::InvalidArgumentError("Expected one filled HIP surface");
  if (!valid_video_colorimetry(rgb) || !valid_video_colorimetry(info.colorimetry) ||
      rgb.matrix != GST_VIDEO_COLOR_MATRIX_RGB || rgb.range != GST_VIDEO_COLOR_RANGE_0_255 ||
      rgb.primaries != info.colorimetry.primaries || rgb.transfer != info.colorimetry.transfer)
    return absl::InvalidArgumentError("VA output must preserve the packed RGB input's transfer and primaries");
  const auto packed = gpu::DescribePackedHipSurface(input);
  if (!packed.ok())
    return packed.status();
  auto frame = gpu::VaHipFrame::Import(output, stream, gpu::VaHipFrame::Access::kWrite);
  if (!frame.ok())
    return frame.status();
  if (input.gpuId != static_cast<unsigned>((*frame)->device()))
    return absl::InvalidArgumentError("Input surface and VA import must be on the same HIP device");
  const auto yuv = DescribeVaProgramOutput(**frame, info);
  if (!yuv.ok())
    return yuv.status();
  const gpu::Image source{packed->data, nullptr, packed->pitch, 0, packed->width, packed->height, packed->format};
  const gpu::Yuv420 target{
      yuv->y, yuv->uv, yuv->y_pitch, yuv->uv_pitch, yuv->width, yuv->height, yuv->format, yuv->color};
  const auto status = gpu::ScaleRgbToCenteredYuv420(source, target, filter, stream);
  if (status != hipSuccess)
    return absl::InternalError(hipGetErrorString(status));
  return frame;
}
} // namespace hm::playcropper
