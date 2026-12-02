#pragma once

#include <gst/video/video-info.h>
#include <nvbufsurface.h>

#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"

namespace hm::playcropper {
// Resolve once when constructing an archive branch. Algo4 selects nearest
// on AMD, with a diagnostic before the branch starts.
absl::StatusOr<gpu::RgbResizeFilter> VaArchiveFilter(program::ArchiveInterpolation method);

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
    hipStream_t stream);
} // namespace hm::playcropper
