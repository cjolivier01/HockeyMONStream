#pragma once

#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/detection/DetectionTypes.h"

namespace hm::detection {

// nvinfer scales an even-sized region from the top-left of the full frame.
inline DetectionTile FullFrameDetectionCrop(int width, int height, bool primary_gie) {
  return {0, 0, primary_gie ? width & ~1 : width, primary_gie ? height & ~1 : height};
}

absl::StatusOr<Letterbox> MakeLetterbox(
    int source_width,
    int source_height,
    int network_width,
    int network_height,
    bool maintain_aspect,
    bool symmetric_padding,
    float scale);

absl::StatusOr<Letterbox> MakePrimaryLetterbox(
    int crop_width,
    int crop_height,
    int network_width,
    int network_height,
    bool maintain_aspect,
    bool symmetric_padding,
    float scale);

// Class-aware greedy NMS on model-space boxes, then undo the exact letterbox
// and clip to source pixels. Score ties use the original tensor row index, so
// parallel GPU compaction cannot change tracking inputs between runs.
absl::StatusOr<std::vector<Proposal>> SuppressProposals(
    std::vector<Proposal> proposals,
    float iou_threshold,
    int maximum_detections,
    const Letterbox& box,
    int source_width,
    int source_height);

// Full-frame nvinfer restores network coordinates even when a box crosses
// the edge of the unpadded picture. ROI inference clips at its tile boundary.
absl::StatusOr<std::vector<Proposal>> PrimaryFrameProposals(
    std::vector<Proposal> proposals,
    float iou_threshold,
    int maximum_detections,
    const Letterbox& box,
    int crop_width,
    int crop_height,
    int surface_height);

} // namespace hm::detection
