#include "hstream/src/libs/common/PlannedCameraMeta.h"

#include <cmath>

namespace hm::planned_camera {
namespace {
gpointer copy_meta(gpointer data, gpointer) noexcept {
  try {
    const auto* user_meta = static_cast<const NvDsUserMeta*>(data);
    const auto* box = user_meta ? static_cast<const Box*>(user_meta->user_meta_data) : nullptr;
    return box ? static_cast<gpointer>(new Box(*box)) : nullptr;
  } catch (...) {
    return nullptr;
  }
}
void release_meta(gpointer data, gpointer) noexcept {
  auto* user_meta = static_cast<NvDsUserMeta*>(data);
  if (!user_meta)
    return;
  delete static_cast<Box*>(user_meta->user_meta_data);
  user_meta->user_meta_data = nullptr;
}
} // namespace

NvDsMetaType meta_type() {
  static const NvDsMetaType type = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.PLANNED_CAMERA"));
  return type;
}

const Box* find_meta(const NvDsFrameMeta* frame_meta) noexcept {
  if (!frame_meta)
    return nullptr;
  for (const NvDsMetaList* item = frame_meta->frame_user_meta_list; item; item = item->next) {
    const auto* user_meta = static_cast<const NvDsUserMeta*>(item->data);
    if (user_meta && user_meta->base_meta.meta_type == meta_type())
      return static_cast<const Box*>(user_meta->user_meta_data);
  }
  return nullptr;
}

bool add_meta(NvDsBatchMeta* batch_meta, NvDsFrameMeta* frame_meta, const Box& box) noexcept {
  try {
    if (!batch_meta || !frame_meta || find_meta(frame_meta) || !std::isfinite(box.left) || !std::isfinite(box.top) ||
        !(box.width > 0.0F) || !(box.height > 0.0F) || !std::isfinite(box.width) || !std::isfinite(box.height))
      return false;
    NvDsUserMeta* user_meta = nvds_acquire_user_meta_from_pool(batch_meta);
    if (!user_meta)
      return false;
    user_meta->user_meta_data = new Box(box);
    user_meta->base_meta.meta_type = meta_type();
    user_meta->base_meta.copy_func = copy_meta;
    user_meta->base_meta.release_func = release_meta;
    nvds_add_user_meta_to_frame(frame_meta, user_meta);
    return true;
  } catch (...) {
    return false;
  }
}
} // namespace hm::planned_camera
