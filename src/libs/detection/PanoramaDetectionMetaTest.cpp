#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"

#include <array>
#include <memory>

#include "hstream/src/libs/common/DetectionSnapshotMeta.h"

namespace {
void Exercise(bool inferred, bool detected) {
  std::unique_ptr<NvDsBatchMeta, decltype(&nvds_destroy_batch_meta)> batch(
      nvds_create_batch_meta(1), nvds_destroy_batch_meta);
  auto* frame = nvds_acquire_frame_meta_from_pool(batch.get());
  frame->frame_num = 41;
  frame->source_id = 9;
  nvds_add_frame_meta_to_batch(batch.get(), frame);
  auto* other = nvds_acquire_obj_meta_from_pool(batch.get());
  other->unique_component_id = 3;
  nvds_add_obj_meta_to_frame(frame, other, nullptr);
  const std::array<std::string, 2> labels{"skater", "goalie"};
  const std::array<hm::detection::Proposal, 1> proposals{{{12.5f, 8.f, 40.f, 24.25f, .8f, 1, 19}}};
  const auto boxes = absl::MakeConstSpan(proposals);
  auto write = [&](bool with_box) {
    return hm::detection::AddPanoramaDetections(batch.get(), 17, labels, with_box ? boxes : boxes.first(0), inferred);
  };
  if (!inferred)
    g_assert_true(absl::IsInvalidArgument(write(true)));
  g_assert_true(write(detected).ok());
  g_assert_cmpint(frame->bInferDone, ==, inferred);
  g_assert_cmpuint(frame->num_obj_meta, ==, detected ? 2 : 1);
  const auto* snapshot = hm::detection_snapshot::find_meta(batch.get(), frame);
  g_assert_nonnull(snapshot);
  g_assert_cmpuint(snapshot->detections.size(), ==, detected ? 1 : 0);
  if (detected) {
    auto* node = frame->obj_meta_list;
    while (node && node->data == other)
      node = node->next;
    g_assert_nonnull(node);
    const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
    g_assert_cmpint(object->unique_component_id, ==, 17);
    g_assert_cmpint(object->class_id, ==, 1);
    g_assert_cmpfloat(object->confidence, ==, .8f);
    g_assert_cmpstr(object->obj_label, ==, "goalie");
    g_assert_cmpuint(object->object_id, ==, UNTRACKED_OBJECT_ID);
    g_assert_null(object->parent);
    const auto& rect = object->rect_params;
    const auto& original = object->detector_bbox_info.org_bbox_coords;
    const auto& raw = snapshot->detections.front();
    g_assert_cmpfloat(rect.left, ==, 12.5f);
    g_assert_cmpfloat(rect.top, ==, 8.f);
    g_assert_cmpfloat(rect.width, ==, 27.5f);
    g_assert_cmpfloat(rect.height, ==, 16.25f);
    g_assert_cmpfloat(original.left, ==, rect.left);
    g_assert_cmpfloat(original.top, ==, rect.top);
    g_assert_cmpfloat(original.width, ==, rect.width);
    g_assert_cmpfloat(original.height, ==, rect.height);
    g_assert_cmpfloat(raw.width, ==, rect.width);
    g_assert_cmpfloat(raw.score, ==, object->confidence);
    g_assert_cmpint(raw.class_id, ==, object->class_id);
  }
  g_assert_true(absl::IsFailedPrecondition(write(false)));
}
} // namespace

int main() {
  Exercise(true, true);
  Exercise(true, false);
  Exercise(false, false);
}
