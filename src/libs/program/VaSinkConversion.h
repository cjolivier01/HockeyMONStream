#pragma once

#include <gst/video/video-info.h>
#include <nvbufsurface.h>

#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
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

// Submit a whole-frame resize and color conversion into the VA sink's
// exclusively owned output. The returned import is available for overlays
// on the same stream. Keep the input alive through Complete(), then release
// the import before handing the output to the sink.
absl::StatusOr<std::unique_ptr<gpu::VaHipFrame>> ConvertToVaSinkSurface(
    const NvBufSurface& input,
    const GstVideoColorimetry& rgb,
    GstBuffer* output,
    const GstVideoInfo& info,
    gpu::RgbResizeFilter filter,
    hipStream_t stream,
    VaArchiveWatermark* stitched_watermark = nullptr);
} // namespace hm::playcropper
