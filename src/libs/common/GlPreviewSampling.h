#pragma once

#include <gst/gl/gl.h>
#include "hstream/src/libs/common/PreviewResolution.h"

namespace hm::preview {
// Called on the GL thread with a preview-owned RGBA 2D texture. No CPU pixel
// mapping or readback. The producer's VA surface is never modified.
bool FilterGlPreview(GstGLContext* context, GstSample* sample);
// Decoder -> bounded VA/DMABuf -> GL, without a full-size RGBA intermediate.
// Rotation is applied by the sink, so caps remain in the decoder's orientation.
absl::StatusOr<GstElement*> CreateVaCameraPreviewConverter(
    const DesktopResolution& limits,
    unsigned width,
    unsigned height,
    bool transpose);
} // namespace hm::preview
