#pragma once

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"

namespace hm {

// Query the selected GPU/codec, without relying on nvv4l2enc's unbounded pad templates.
std::optional<EncoderDimensionLimits> query_encoder_dimensions(GstElement* encoder, bool hevc, guint gpu_id);

// Resize only inside this branch's GPU converter, when the actual upstream CAPS arrive.
bool install_encoder_dimension_limit(
    GstElement* converter,
    GstElement* caps_filter,
    const EncoderDimensionLimits& limits,
    bool main10 = false);

} // namespace hm
