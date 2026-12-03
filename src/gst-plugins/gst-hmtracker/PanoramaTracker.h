#pragma once

#include <gst/gst.h>

#include "hstream/src/libs/tracking/NativeTracker.h"

namespace hm::program {
// Metadata-only primary tracker for a single stitched panorama. The caller
// resolves native tracker tuning and the primary component ID at graph setup.
absl::StatusOr<GstElement*> CreatePanoramaTracker(const tracking::TrackerConfig& config, int primary_component_id);
} // namespace hm::program
