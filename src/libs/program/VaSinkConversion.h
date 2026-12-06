#pragma once

#include <gst/video/video-info.h>
#include <nvbufsurface.h>

#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
#include "hstream/src/libs/draw_display/RinkMiniMap.h"
#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/ProgramGpu.h"

namespace hm::playcropper {
// Resolve once when constructing an archive branch. Algo4 selects nearest
// on AMD, with a diagnostic before the branch starts.
absl::StatusOr<gpu::RgbResizeFilter> VaArchiveFilter(program::ArchiveInterpolation method);

// The stitched branch owns one compositor on its submission thread/device.
// The caller must complete its stream before destroying this owner.
class VaArchiveWatermark {
 public:
  explicit VaArchiveWatermark(const char* font_path = nullptr) : compositor_({}, font_path) {}

  absl::Status Draw(const YuvOutput& output, hipStream_t stream);

 private:
  draw_display::analytics::Compositor compositor_;
  draw_display::analytics::CommandList commands_;
  int width_ = 0, height_ = 0;
};

// One encoded output's rink mini-map, drawn on its VA surface at the size it
// is encoded at. The prepared map is shared and immutable; the smoothing, the
// commands and the compositor are this output's, on its submission thread and
// device. The caller must complete its stream before destroying this owner.
class VaArchiveRinkMap {
 public:
  VaArchiveRinkMap(std::shared_ptr<const stitching::PlaybackRinkMap> map, draw_display::RinkMiniMapOptions options)
      : map_(std::move(map), options) {}

  // A frame the map cannot be drawn for is left as it is, and the reason is
  // printed once, as `HSTREAM_OUTPUT_RINK_MAP status=unavailable`.
  absl::Status Draw(const YuvOutput& output, const draw_display::RinkMapFrame& frame, hipStream_t stream);
  // A seek starts the tracks' smoothing again.
  void Reset();

 private:
  draw_display::RinkMiniMap map_;
  draw_display::analytics::Compositor compositor_;
  draw_display::analytics::CommandList commands_;
  std::string last_reason_;
};

// Submit a whole-frame resize and color conversion into the VA sink's
// exclusively owned output. The returned import is available for overlays
// on the same stream. Keep the input alive through Complete(), then release
// the import before handing the output to the sink. The rink map, with the
// frame it is drawn for, goes on after the watermark.
absl::StatusOr<std::unique_ptr<gpu::VaHipFrame>> ConvertToVaSinkSurface(
    const NvBufSurface& input,
    const GstVideoColorimetry& rgb,
    GstBuffer* output,
    const GstVideoInfo& info,
    gpu::RgbResizeFilter filter,
    hipStream_t stream,
    VaArchiveWatermark* stitched_watermark = nullptr,
    VaArchiveRinkMap* rink_map = nullptr,
    const draw_display::RinkMapFrame* rink_frame = nullptr);
} // namespace hm::playcropper
