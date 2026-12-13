#pragma once

#include <gst/gl/gl.h>

namespace hm::preview {
// Called on the GL thread with a preview-owned RGBA 2D texture. No CPU pixel
// mapping or readback. The producer's VA surface is never modified.
bool FilterGlPreview(GstGLContext* context, GstSample* sample);
} // namespace hm::preview
