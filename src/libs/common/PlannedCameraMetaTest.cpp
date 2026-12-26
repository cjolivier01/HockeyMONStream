#include "hstream/src/libs/common/PlannedCameraMeta.h"

#include <cmath>
#include <iostream>

int main() {
  NvDsBatchMeta* batch = nvds_create_batch_meta(2);
  NvDsFrameMeta* planned = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  NvDsFrameMeta* plain = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  if (!batch || !planned || !plain) {
    std::cerr << "Could not allocate DeepStream metadata\n";
    return 1;
  }
  nvds_add_frame_meta_to_batch(batch, planned);
  nvds_add_frame_meta_to_batch(batch, plain);
  using hm::planned_camera::Box;
  bool ok = !hm::planned_camera::find_meta(planned) && !hm::planned_camera::find_meta(nullptr);
  // A box that is no frame is refused.
  for (const Box& invalid :
       {Box{0, 0, 0, 90},
        Box{0, 0, 160, 0},
        Box{0, 0, -1, 90},
        Box{0, 0, 160, -1},
        Box{NAN, 0, 160, 90},
        Box{0, NAN, 160, 90},
        Box{0, 0, NAN, 90},
        Box{0, 0, 160, NAN},
        Box{INFINITY, 0, 160, 90},
        Box{0, -INFINITY, 160, 90},
        Box{0, 0, INFINITY, 90},
        Box{0, 0, 160, INFINITY}})
    ok = ok && !hm::planned_camera::add_meta(batch, planned, invalid);
  ok = ok && !hm::planned_camera::add_meta(nullptr, planned, Box{1, 2, 160, 90}) &&
      !hm::planned_camera::add_meta(batch, nullptr, Box{1, 2, 160, 90});
  ok = ok && hm::planned_camera::add_meta(batch, planned, Box{10.5F, 20.25F, 160.0F, 90.0F});
  const Box* found = hm::planned_camera::find_meta(planned);
  ok = ok && found && found->left == 10.5F && found->top == 20.25F && found->width == 160.0F && found->height == 90.0F;
  // One plan for a frame, and none for the frame beside it.
  ok = ok && !hm::planned_camera::add_meta(batch, planned, Box{0, 0, 320, 180}) &&
      hm::planned_camera::find_meta(planned) == found && !hm::planned_camera::find_meta(plain);
  // A copy of the batch's metadata carries the frame's plan.
  NvDsBatchMeta* copy = nvds_create_batch_meta(2);
  NvDsFrameMeta* copied = copy ? nvds_acquire_frame_meta_from_pool(copy) : nullptr;
  if (copied) {
    nvds_copy_frame_meta(planned, copied);
    nvds_add_frame_meta_to_batch(copy, copied);
    const Box* carried = hm::planned_camera::find_meta(copied);
    ok = ok && carried && carried != found && carried->left == 10.5F && carried->height == 90.0F;
  } else {
    ok = false;
  }
  if (copy)
    nvds_destroy_batch_meta(copy);
  nvds_destroy_batch_meta(batch);
  if (!ok) {
    std::cerr << "A frame's planned camera was lost, duplicated, shared, or taken from a box that is none\n";
    return 2;
  }
  return 0;
}
