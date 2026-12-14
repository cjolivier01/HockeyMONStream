#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <vector>

#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/draw_display/PlayerOverlays.h"
#include "hstream/src/libs/draw_display/Watermark.h"
#include "hstream/src/libs/gpu/vaapi/PackedHipSurface.h"
#include "hstream/src/libs/program/MaskTint.h"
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
    const float scale = reference_ && reference_->first && reference_->second
        ? std::min(float(output.width) / reference_->first, float(output.height) / reference_->second)
        : 1.0F;
    if (!draw_display::AppendWatermark(&commands, output.width, output.height, scale))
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
    if (preview_run_)
      ReportPreviewFrame(reason ? reason : "The rink map could not be drawn.");
    else if (reason && last_reason_ != reason)
      g_printerr("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=%s\n", reason);
    last_reason_ = reason ? reason : "";
    return absl::OkStatus();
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
  if (rendered.status == overlay::RenderStatus::kCudaError ||
      rendered.status == overlay::RenderStatus::kInvalidArgument)
    return absl::InternalError(std::string("Rink map GPU render failed: ") + overlay::ToString(rendered.status));
  // A drawing budget that ran out leaves this frame without its map, as the
  // rink-map element does. A preview says so in its own record, and says the
  // map is drawn only for a frame that has it.
  if (rendered.status != overlay::RenderStatus::kOk) {
    if (preview_run_)
      ReportPreviewFrame("The rink map exceeded this picture's drawing budget.");
    else
      g_printerr("HSTREAM_OUTPUT_RINK_MAP status=suppressed reason=%s\n", overlay::ToString(rendered.status));
    last_reason_ = "The rink map exceeded this picture's drawing budget.";
    return absl::OkStatus();
  }
  if (preview_run_)
    ReportPreviewFrame(nullptr);
  last_reason_.clear();
  return absl::OkStatus();
}

void VaArchiveRinkMap::ReportPreviewFrame(const char* reason) {
  // The first frame's answer, and after it an answer other than the last one
  // printed, at most once a second. An answer that came and stayed inside
  // that second is printed when the second is over.
  const auto now = g_get_monotonic_time();
  const char* answer = reason ? reason : "";
  if (preview_reported_ && (preview_answer_ == answer || now - preview_report_time_ < G_USEC_PER_SEC))
    return;
  preview_reported_ = true;
  preview_answer_ = answer;
  preview_report_time_ = now;
  g_print(
      "HSTREAM_RINK_MAP_FRAME channel=%s run=%" G_GUINT64_FORMAT " status=%s message=%s\n",
      preview_channel_.c_str(),
      *preview_run_,
      reason ? "unavailable" : "ready",
      reason ? reason : "Mini-map drawing with matching playback geometry.");
}

void VaArchiveRinkMap::Reset() {
  map_.Reset();
  last_reason_.clear();
}

absl::Status VaPreviewLayers::Draw(
    const YuvOutput& output,
    const NvDsFrameMeta* frame,
    hipStream_t stream,
    bool players,
    bool play,
    std::optional<std::pair<int, int>> panorama) {
  namespace overlay = draw_display::analytics;
  if (output.width <= 0 || output.height <= 0 ||
      (output.format != gpu::PixelFormat::kNv12 && output.format != gpu::PixelFormat::kP010))
    return absl::InvalidArgumentError("Preview layers require NV12 or P010 VA output");
  const auto* snapshot = preview_overlay::find_overlay_snapshot_meta(frame);
  // The whole panorama is its own picture: the players' coordinates, in the
  // space the snapshot names, scale to the surface.
  preview_overlay::PlayCropperTransform whole;
  if (panorama && snapshot) {
    whole.metadata_width = snapshot->coordinate_width;
    whole.metadata_height = snapshot->coordinate_height;
    whole.input_width = whole.crop_width = static_cast<float>(panorama->first);
    whole.input_height = whole.crop_height = static_cast<float>(panorama->second);
    whole.output_width = static_cast<float>(output.width);
    whole.output_height = static_cast<float>(output.height);
  }
  const auto* transform = panorama ? &whole : preview_overlay::find_playcropper_transform_meta(frame);
  if (!snapshot || !transform)
    return absl::OkStatus();
  // Boxes the cropper drew are in the Program picture already. The Players
  // layer adds none to it, as the NVIDIA preview adds none.
  if (!panorama && (transform->baked_player_layers & overlay::kPlayerBoxes))
    players = false;
  commands_.Clear();
  // The list keeps what it has when it is full. A drawing it cannot hold
  // whole is not drawn at all: `full` says the list, or its text, ran out.
  // Shapes the list refuses for themselves, a triangle without area among
  // them, are no part of the drawing. `text` counts the glyphs the list has
  // taken.
  bool full = false;
  size_t text = 0;
  const auto line = [&](float x0, float y0, float x1, float y1, float width, overlay::Color colour) {
    if (!commands_.AddLine(x0, y0, x1, y1, width, colour) && commands_.size() >= overlay::kMaximumCommands)
      full = true;
  };
  const auto triangle = [&](float x0, float y0, float x1, float y1, float x2, float y2, overlay::Color colour) {
    if (!commands_.AddTriangle(x0, y0, x1, y1, x2, y2, colour) && commands_.size() >= overlay::kMaximumCommands)
      full = true;
  };
  // A width of one, as the NVIDIA preview's lines are measured on its window,
  // relative to this output. The player boxes are two wide there.
  const float unit = std::clamp(output.height / 1080.0F, 0.5F, 8.0F);
  const float stroke = 2 * unit;
  const auto place = [&](float x, float y) { return preview_overlay::metadata_to_output(*transform, {x, y}); };
  const auto colour_of = [](const NvOSD_ColorParams& c) {
    return overlay::Color{
        static_cast<float>(c.red),
        static_cast<float>(c.green),
        static_cast<float>(c.blue),
        static_cast<float>(c.alpha)};
  };
  // A closed outline, and a solid shape as a fan from its first corner.
  const auto outline = [&](const std::vector<preview_overlay::Point>& corners, float width, overlay::Color colour) {
    for (size_t i = 0; i < corners.size(); ++i) {
      const auto& a = corners[i];
      const auto& b = corners[(i + 1) % corners.size()];
      line(a.x, a.y, b.x, b.y, std::max(1.0F, width) * unit, colour);
    }
  };
  const auto solid = [&](const std::vector<preview_overlay::Point>& corners, overlay::Color colour) {
    for (size_t i = 1; i + 1 < corners.size(); ++i)
      triangle(corners[0].x, corners[0].y, corners[i].x, corners[i].y, corners[i + 1].x, corners[i + 1].y, colour);
  };
  if (players) {
    for (const auto& player : snapshot->player_rects) {
      const auto& rect = player.rect;
      const std::array<preview_overlay::Point, 4> corners{
          {preview_overlay::metadata_to_output(*transform, {rect.left, rect.top}),
           preview_overlay::metadata_to_output(*transform, {rect.left + rect.width, rect.top}),
           preview_overlay::metadata_to_output(*transform, {rect.left + rect.width, rect.top + rect.height}),
           preview_overlay::metadata_to_output(*transform, {rect.left, rect.top + rect.height})}};
      const auto& c = player.ignored ? preview_overlay::kIgnoredPlayerColor : rect.border_color;
      const overlay::Color colour{
          static_cast<float>(c.red),
          static_cast<float>(c.green),
          static_cast<float>(c.blue),
          static_cast<float>(c.alpha)};
      for (size_t i = 0; i < corners.size(); ++i) {
        const auto& a = corners[i];
        const auto& b = corners[(i + 1) % corners.size()];
        line(a.x, a.y, b.x, b.y, stroke, colour);
      }
      // A label takes a command and a glyph for each character that is no
      // space, and none where its box lies outside the picture. One the list
      // refused for want of room is known by what the list had room for.
      const std::string_view label = !player.role_label.empty() ? std::string_view(player.role_label)
          : player.ignored                                      ? std::string_view("IGNORED")
                                                                : std::string_view();
      const auto glyphs =
          static_cast<size_t>(std::count_if(label.begin(), label.end(), [](char c) { return c != ' '; }));
      const auto held = commands_.size();
      const auto refused = commands_.rejected();
      overlay::AddPlayerBoxLabel(
          rect,
          player.role_label,
          player.ignored,
          transform,
          static_cast<float>(output.width),
          static_cast<float>(output.height),
          &commands_);
      if (commands_.rejected() != refused &&
          (glyphs > overlay::kMaximumCommands - held || glyphs > overlay::kMaximumGlyphs - text))
        full = true;
      text += commands_.size() - held;
    }
  }
  if (play) {
    // The play tracker's own drawing, as the NVIDIA preview draws it from the
    // same snapshot: a rectangle's ground and border, a line, an arrow with
    // its heads, and a circle of 48 sides with its ground.
    for (const auto& rect : snapshot->play_rects) {
      if (rect.width <= 0 || rect.height <= 0)
        continue;
      const std::vector<preview_overlay::Point> corners{
          place(rect.left, rect.top),
          place(rect.left + rect.width, rect.top),
          place(rect.left + rect.width, rect.top + rect.height),
          place(rect.left, rect.top + rect.height)};
      if (rect.has_bg_color && rect.bg_color.alpha > 0)
        solid(corners, colour_of(rect.bg_color));
      if (rect.border_width > 0 && rect.border_color.alpha > 0)
        outline(corners, static_cast<float>(rect.border_width), colour_of(rect.border_color));
    }
    for (const auto& drawn : snapshot->play_lines) {
      const auto a = place(static_cast<float>(drawn.x1), static_cast<float>(drawn.y1));
      const auto b = place(static_cast<float>(drawn.x2), static_cast<float>(drawn.y2));
      line(
          a.x, a.y, b.x, b.y, std::max(1.0F, static_cast<float>(drawn.line_width)) * unit, colour_of(drawn.line_color));
    }
    for (const auto& arrow : snapshot->play_arrows) {
      const preview_overlay::Point from{static_cast<float>(arrow.x1), static_cast<float>(arrow.y1)};
      const preview_overlay::Point to{static_cast<float>(arrow.x2), static_cast<float>(arrow.y2)};
      const auto width = static_cast<float>(arrow.arrow_width);
      const auto colour = colour_of(arrow.arrow_color);
      const auto a = place(from.x, from.y), b = place(to.x, to.y);
      line(a.x, a.y, b.x, b.y, std::max(1.0F, width) * unit, colour);
      // The heads are shaped in the players' coordinates and placed with them.
      for (const auto& head : preview_overlay::arrow_head_triangles(from, to, width, arrow.arrow_head))
        solid({place(head[0].x, head[0].y), place(head[1].x, head[1].y), place(head[2].x, head[2].y)}, colour);
    }
    for (const auto& circle : snapshot->play_circles) {
      constexpr int kSides = 48;
      std::vector<preview_overlay::Point> corners;
      corners.reserve(kSides);
      for (int side = 0; side < kSides; ++side) {
        const float angle = 2.0F * 3.14159265358979323846F * side / kSides;
        corners.push_back(place(
            static_cast<float>(circle.xc) + static_cast<float>(circle.radius) * std::cos(angle),
            static_cast<float>(circle.yc) + static_cast<float>(circle.radius) * std::sin(angle)));
      }
      if (circle.has_bg_color)
        solid(corners, colour_of(circle.bg_color));
      outline(corners, 3, colour_of(circle.circle_color));
    }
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
  auto status = overlay::RenderStatus::kCapacity;
  if (!full) {
    status = compositor_.Render(image, commands_, stream).status;
    if (status == overlay::RenderStatus::kCudaError || status == overlay::RenderStatus::kInvalidArgument)
      return absl::InternalError(std::string("Preview layer GPU render failed: ") + overlay::ToString(status));
  }
  // A drawing the list could not hold, or one the compositor's budget ran
  // out for, leaves this picture without its boxes and Play drawing. That is
  // said when it starts and when it ends, not for every picture.
  const bool suppressed = status != overlay::RenderStatus::kOk;
  if (suppressed != suppressed_) {
    suppressed_ = suppressed;
    g_printerr(
        "HSTREAM_PREVIEW_OVERLAY status=%s reason=%s\n",
        suppressed ? "suppressed" : "drawn",
        overlay::ToString(status));
  }
  return absl::OkStatus();
}

VaPreviewRinkMask::~VaPreviewRinkMask() {
  if (device_)
    (void)hm::gpu::FreeDeviceReady(device_);
}

absl::Status VaPreviewRinkMask::Draw(
    const YuvOutput& output,
    const NvDsFrameMeta* frame,
    hipStream_t stream,
    std::optional<std::pair<int, int>> panorama) {
  if (!mask_ || !mask_->width || !mask_->height || !mask_->canvas_width || !mask_->canvas_height ||
      mask_->alpha.size() != static_cast<size_t>(mask_->width) * mask_->height)
    return absl::InvalidArgumentError("The Rink layer needs its mask and the canvas it covers");
  if (output.width <= 0 || output.height <= 0 ||
      (output.format != gpu::PixelFormat::kNv12 && output.format != gpu::PixelFormat::kP010))
    return absl::InvalidArgumentError("The Rink layer requires NV12 or P010 VA output");
  // Where the canvas lies under the picture: the whole of it, or the part the
  // cropper took, turned as the cropper turned it.
  preview_overlay::PlayCropperTransform whole;
  if (panorama) {
    whole.input_width = whole.crop_width = static_cast<float>(panorama->first);
    whole.input_height = whole.crop_height = static_cast<float>(panorama->second);
    whole.output_width = static_cast<float>(output.width);
    whole.output_height = static_cast<float>(output.height);
  }
  const auto* transform = panorama ? &whole : preview_overlay::find_playcropper_transform_meta(frame);
  if (!transform || transform->output_width <= 0 || transform->output_height <= 0 ||
      transform->input_width != static_cast<float>(mask_->canvas_width) ||
      transform->input_height != static_cast<float>(mask_->canvas_height))
    return absl::OkStatus();
  if (!device_) {
    // A device that could not take the mask is asked again after the NVIDIA
    // preview's delays, and the pictures until then have no tint. The failure
    // is said once until the mask is on the device.
    const auto now = seams_.now ? seams_.now() : std::chrono::steady_clock::now();
    if (now < retry_after_)
      return absl::OkStatus();
    const auto bytes = mask_->alpha.size();
    auto status = seams_.allocate ? seams_.allocate(&device_, bytes) : hm::gpu::AllocateDeviceReady(&device_, bytes);
    if (status == hipSuccess)
      status = hipMemcpy(device_, mask_->alpha.data(), bytes, hipMemcpyHostToDevice);
    if (status != hipSuccess) {
      if (device_)
        (void)hm::gpu::FreeDeviceReady(device_);
      device_ = nullptr;
      // The runtime keeps a failed call's error for this thread until it is
      // asked for, and the next kernel's launch would report it as its own.
      (void)hipGetLastError();
      failures_ = std::min(failures_ + 1U, 6U);
      const unsigned delay = gpu_preview::rink_mask_retry_delay_seconds(failures_);
      retry_after_ = now + std::chrono::seconds(delay);
      // The desktop reads this record, so it goes where its lines are framed.
      if (!failure_reported_ && !record_.empty())
        g_print("%s status=texture-upload-failed retry=%us\n", record_.c_str(), delay);
      failure_reported_ = true;
      return absl::OkStatus();
    }
    failures_ = 0;
    failure_reported_ = false;
    retry_after_ = {};
    // This channel has its mask on the device from here on.
    if (!record_.empty())
      g_print("%s status=loaded\n", record_.c_str());
  }
  // A point of the picture, in the cropper's output, in the canvas, in the mask.
  const float to_output_x = transform->output_width / output.width;
  const float to_output_y = transform->output_height / output.height;
  const float to_mask_x = static_cast<float>(mask_->width) / mask_->canvas_width;
  const float to_mask_y = static_cast<float>(mask_->height) / mask_->canvas_height;
  const auto place = [&](float x, float y) {
    const auto canvas = preview_overlay::output_to_input(*transform, {x * to_output_x, y * to_output_y});
    return preview_overlay::Point{canvas.x * to_mask_x, canvas.y * to_mask_y};
  };
  const auto origin = place(0, 0);
  const auto right = place(static_cast<float>(output.width), 0);
  const auto bottom = place(0, static_cast<float>(output.height));
  const program::MaskPlacement placement{
      origin.x,
      origin.y,
      (right.x - origin.x) / output.width,
      (right.y - origin.y) / output.width,
      (bottom.x - origin.x) / output.height,
      (bottom.y - origin.y) / output.height};
  const gpu::Yuv420 picture{
      output.y, output.uv, output.y_pitch, output.uv_pitch, output.width, output.height, output.format, output.color};
  const program::MaskImage mask{
      static_cast<const uint8_t*>(device_),
      static_cast<size_t>(mask_->width),
      static_cast<int>(mask_->width),
      static_cast<int>(mask_->height)};
  // The NVIDIA preview's tint: green at 28% where the mask covers.
  const auto status = program::TintYuv420ByMask(picture, mask, placement, 0, 1, 0, 0.28F, stream);
  if (status != hipSuccess)
    return absl::InternalError(std::string("Rink layer GPU render failed: ") + hipGetErrorString(status));
  return absl::OkStatus();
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
    const draw_display::RinkMapFrame* rink_frame,
    const std::function<absl::Status(const YuvOutput&)>& under) {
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
  if (under) {
    const auto drawn = under(*yuv);
    if (!drawn.ok())
      return drawn;
  }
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
