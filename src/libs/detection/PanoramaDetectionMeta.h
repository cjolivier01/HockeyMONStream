#pragma once

#include <nvdsmeta.h>

#include <string>

#include "absl/status/status.h"
#include "absl/types/span.h"
#include "hstream/src/libs/detection/DetectionTypes.h"

namespace hm::detection {

// Called with exclusive access to the stitched, single-frame batch. The
// detector supplies boxes in panorama pixels after tile merging and NMS.
// Discard the batch on error. Skipped frames carry an empty detector snapshot.
absl::Status AddPanoramaDetections(
    NvDsBatchMeta* batch,
    int component_id,
    absl::Span<const std::string> labels,
    absl::Span<const Proposal> detections,
    bool inferred);

} // namespace hm::detection
