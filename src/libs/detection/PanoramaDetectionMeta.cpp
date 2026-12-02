#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"

#include <cmath>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"

namespace hm::detection {

absl::Status AddPanoramaDetections(
    NvDsBatchMeta* batch,
    int component_id,
    absl::Span<const std::string> labels,
    absl::Span<const Proposal> detections,
    bool inferred) {
  if (!batch)
    return absl::InvalidArgumentError("Missing panorama batch metadata");
  nvds_acquire_meta_lock(batch);
  auto unlock = absl::MakeCleanup([&] { nvds_release_meta_lock(batch); });
  if (batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next ||
      !batch->frame_meta_list->data)
    return absl::InvalidArgumentError("Primary panorama inference requires exactly one frame");
  if (component_id <= 0 || (!inferred && !detections.empty()))
    return absl::InvalidArgumentError("Invalid primary detector ID or detections on a skipped frame");
  auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  if (frame->batch_id != 0)
    return absl::InvalidArgumentError("Expected the first batch entry for the panorama");
  if (detection_snapshot::find_meta(batch, frame))
    return absl::FailedPreconditionError("Panorama already carries a detector snapshot");

  for (const auto& box : detections) {
    const float width = box.right - box.left, height = box.bottom - box.top;
    if (box.class_id < 0 || !std::isfinite(box.left) || !std::isfinite(box.top) || !std::isfinite(width) ||
        !std::isfinite(height) || width <= 0 || height <= 0 || !std::isfinite(box.confidence) || box.confidence < 0 ||
        box.confidence > 1)
      return absl::InvalidArgumentError("Invalid panorama detector proposal");
  }
  for (const auto& box : detections) {
    const float width = box.right - box.left, height = box.bottom - box.top;
    auto* object = nvds_acquire_obj_meta_from_pool(batch);
    if (!object)
      return absl::ResourceExhaustedError("Could not acquire detector object metadata");
    object->unique_component_id = component_id;
    object->class_id = box.class_id;
    object->confidence = box.confidence;
    object->object_id = UNTRACKED_OBJECT_ID;
    const char* label = static_cast<size_t>(box.class_id) < labels.size() ? labels[box.class_id].c_str() : "";
    g_strlcpy(object->obj_label, label, sizeof(object->obj_label));
    auto& rect = object->rect_params;
    rect.left = box.left;
    rect.top = box.top;
    rect.width = width;
    rect.height = height;
    object->detector_bbox_info.org_bbox_coords = {box.left, box.top, width, height};
    nvds_add_obj_meta_to_frame(frame, object, nullptr);
  }
  frame->bInferDone = inferred;
  const bool captured =
      inferred ? detection_snapshot::add_meta(batch, component_id) : detection_snapshot::add_empty_meta(batch);
  if (!captured)
    return absl::ResourceExhaustedError("Could not capture the primary detector snapshot");
  return absl::OkStatus();
}

} // namespace hm::detection
