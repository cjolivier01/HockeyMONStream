#pragma once

#include <nvdsmeta.h>

namespace hm::planned_camera {
// The Program frame a look-ahead plan gives one stitched frame, in the frame's source pixels. The telemetry replay
// element attaches it to a frame of a recording whose camera was planned; the play tracker then shows that frame
// in place of its follower's. Metadata alone: nothing here touches a video surface.
struct Box {
  float left{0.0F}, top{0.0F}, width{0.0F}, height{0.0F};
};

NvDsMetaType meta_type();

// One for a frame: a second replaces nothing and is refused.
bool add_meta(NvDsBatchMeta* batch_meta, NvDsFrameMeta* frame_meta, const Box& box) noexcept;

const Box* find_meta(const NvDsFrameMeta* frame_meta) noexcept;
} // namespace hm::planned_camera
