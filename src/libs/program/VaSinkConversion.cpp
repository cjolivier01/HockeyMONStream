#include "hstream/src/libs/program/VaSinkConversion.h"

#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/draw_display/Watermark.h"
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

absl::Status VaArchiveWatermark::Draw(const YuvOutput& output, hipStream_t stream) {
  namespace overlay = draw_display::analytics;
  if (output.width <= 0 || output.height <= 0 ||
      (output.format != gpu::PixelFormat::kNv12 && output.format != gpu::PixelFormat::kP010))
    return absl::InvalidArgumentError("Stitched archive watermark requires NV12 or P010");
  if (output.width != width_ || output.height != height_) {
    draw_display::analytics::CommandList commands;
    if (!draw_display::AppendWatermark(&commands, output.width, output.height))
      return absl::ResourceExhaustedError("Stitched archive watermark command capacity exhausted");
    commands_ = std::move(commands);
    width_ = output.width;
    height_ = output.height;
  }
  overlay::ImageView image{
      output.y,
      output.y_pitch,
      static_cast<uint32_t>(output.width),
      static_cast<uint32_t>(output.height),
      output.format == gpu::PixelFormat::kP010 ? overlay::PixelFormat::kP010 : overlay::PixelFormat::kNv12};
  image.chroma = output.uv;
  image.chroma_pitch = output.uv_pitch;
  image.explicit_yuv_encoding = true;
  image.yuv_encoding = output.color;
  const auto rendered = compositor_.Render(image, commands_, stream);
  if (rendered.status != overlay::RenderStatus::kOk || !rendered.launched)
    return absl::InternalError(
        std::string("Stitched archive watermark render failed: ") + overlay::ToString(rendered.status) +
        overlay::Remedy(rendered.status) + " (" + hipGetErrorString(rendered.cuda_error) + ")");
  return absl::OkStatus();
}

absl::Status VaArchiveRinkMap::Draw(
    const YuvOutput& output,
    const draw_display::RinkMapFrame& frame,
    hipStream_t stream) {
  namespace overlay = draw_display::analytics;
  if (output.width <= 0 || output.height <= 0 ||
      (output.format != gpu::PixelFormat::kNv12 && output.format != gpu::PixelFormat::kP010))
    return absl::InvalidArgumentError("Rink map requires NV12 or P010 VA output");
  commands_.Clear();
  if (!map_.Append(frame, output.width, output.height, &commands_)) {
    const char* reason = map_.unavailableReason();
    if (reason && last_reason_ != reason)
      g_printerr("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=%s\n", reason);
    last_reason_ = reason ? reason : "";
    return absl::OkStatus();
  }
  last_reason_.clear();
  overlay::ImageView image{
      output.y,
      output.y_pitch,
      static_cast<uint32_t>(output.width),
      static_cast<uint32_t>(output.height),
      output.format == gpu::PixelFormat::kP010 ? overlay::PixelFormat::kP010 : overlay::PixelFormat::kNv12};
  image.chroma = output.uv;
  image.chroma_pitch = output.uv_pitch;
  image.explicit_yuv_encoding = true;
  image.yuv_encoding = output.color;
  const auto rendered = compositor_.Render(image, commands_, stream);
  if (rendered.status == overlay::RenderStatus::kCudaError ||
      rendered.status == overlay::RenderStatus::kInvalidArgument)
    return absl::InternalError(std::string("Rink map GPU render failed: ") + overlay::ToString(rendered.status));
  // A drawing budget that ran out leaves this frame without its map, as the
  // rink-map element does.
  if (rendered.status != overlay::RenderStatus::kOk)
    g_printerr("HSTREAM_OUTPUT_RINK_MAP status=suppressed reason=%s\n", overlay::ToString(rendered.status));
  return absl::OkStatus();
}

void VaArchiveRinkMap::Reset() {
  map_.Reset();
  last_reason_.clear();
}

absl::StatusOr<std::unique_ptr<gpu::VaHipFrame>> ConvertToVaSinkSurface(
    const NvBufSurface& input,
    const GstVideoColorimetry& rgb,
    GstBuffer* output,
    const GstVideoInfo& info,
    gpu::RgbResizeFilter filter,
    hipStream_t stream,
    VaArchiveWatermark* stitched_watermark,
    VaArchiveRinkMap* rink_map,
    const draw_display::RinkMapFrame* rink_frame) {
  if ((rink_map != nullptr) != (rink_frame != nullptr))
    return absl::InvalidArgumentError("A rink map is drawn for a frame, and a frame's map needs its drawer");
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
  if (stitched_watermark) {
    const auto marked = stitched_watermark->Draw(*yuv, stream);
    if (!marked.ok())
      return marked;
  }
  if (rink_map) {
    const auto mapped = rink_map->Draw(*yuv, *rink_frame, stream);
    if (!mapped.ok())
      return mapped;
  }
  return frame;
}
} // namespace hm::playcropper
