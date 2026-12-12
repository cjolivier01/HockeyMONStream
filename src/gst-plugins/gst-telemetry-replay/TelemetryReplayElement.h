#pragma once

#include <gst/gst.h>
#include <memory>

#include "hstream/src/libs/recording/TelemetryReplay.h"

namespace hm::gst {
enum class TelemetryReplayStage { kDetection, kTracking };

// A metadata-only GstBaseTransform. Instances replace primary inference and,
// optionally, object tracking in the ordinary streaming graph. The track stage
// remains after rink filtering so it can verify the actual immutable mask.
absl::StatusOr<GstElement*> CreateTelemetryReplayElement(
    std::shared_ptr<recording::TelemetryReplay> recording,
    TelemetryReplayStage stage,
    int component_id,
    const char* name);
} // namespace hm::gst
