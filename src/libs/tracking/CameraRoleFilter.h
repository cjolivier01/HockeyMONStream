#pragma once

#include <vector>

#include "hockeymon/csrc/play_tracker/PlayTracker.h"
#include "hockeymon/csrc/play_tracker/PlayerSizeFilter.h"

namespace hm::tracking {
// Rank all person tracks before removing excluded roles. Return the per-frame
// largest count for the remaining subjects; persistent tuning stays unchanged.
inline int FilterCameraRoles(
    std::vector<size_t>& ids,
    std::vector<hm::BBox>& boxes,
    const std::vector<bool>& keep,
    const hm::play_tracker::PlayTrackerConfig& config) {
  if (ids.size() != boxes.size())
    throw std::invalid_argument("Camera track IDs and boxes must align");
  const int count = hm::play_tracker::largest_count_after_role_filter(
      boxes, keep, config.ignore_largest_bbox ? config.ignore_largest_bbox_count : 0);
  size_t out = 0;
  for (size_t i = 0; i < ids.size(); ++i) {
    if (keep[i]) {
      ids[out] = ids[i];
      boxes[out++] = boxes[i];
    }
  }
  ids.resize(out);
  boxes.resize(out);
  return count;
}
} // namespace hm::tracking
