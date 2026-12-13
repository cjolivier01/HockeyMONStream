#pragma once

#include <gst/gst.h>

#include "hstream/src/libs/common/PreviewResolution.h"

namespace hm::preview {
// Install before starting the graph, on the private preview converter only.
// Source CAPS determine the native size, including a runtime-constructed canvas.
// The converter's downstream capsfilter gets an aspect-preserving bounded size.
bool ConfigureNativePreviewResolution(
    GstElement* converter,
    GstElement* capsfilter,
    const DesktopResolution& limits,
    unsigned pool_frames);
} // namespace hm::preview
