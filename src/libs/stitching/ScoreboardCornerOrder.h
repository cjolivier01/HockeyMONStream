#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>

#include "absl/status/statusor.h"

namespace hm::stitching {

// The editor and automatic proposals use the same upper-left, upper-right,
// lower-right, lower-left ordering for original-image points.
template <typename Point>
absl::StatusOr<std::array<Point, 4>> OrderScoreboardCorners(const std::array<Point, 4>& polygon) {
  std::array<Point, 4> ordered;
  ordered[0] = *std::min_element(
      polygon.begin(), polygon.end(), [](const auto& a, const auto& b) { return a.x + a.y < b.x + b.y; });
  ordered[2] = *std::max_element(
      polygon.begin(), polygon.end(), [](const auto& a, const auto& b) { return a.x + a.y < b.x + b.y; });
  ordered[1] = *std::max_element(
      polygon.begin(), polygon.end(), [](const auto& a, const auto& b) { return a.x - a.y < b.x - b.y; });
  ordered[3] = *std::min_element(
      polygon.begin(), polygon.end(), [](const auto& a, const auto& b) { return a.x - a.y < b.x - b.y; });
  std::array<std::pair<int, int>, 4> unique;
  for (size_t index = 0; index < ordered.size(); ++index)
    unique[index] = {ordered[index].x, ordered[index].y};
  std::sort(unique.begin(), unique.end());
  if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) {
    return absl::InvalidArgumentError("Scoreboard points must be distinct");
  }
  int64_t twice_area = 0;
  for (size_t index = 0; index < ordered.size(); ++index) {
    const auto& a = ordered[index];
    const auto& b = ordered[(index + 1) % ordered.size()];
    twice_area += static_cast<int64_t>(a.x) * b.y - static_cast<int64_t>(a.y) * b.x;
  }
  if (std::abs(twice_area) < 2)
    return absl::InvalidArgumentError("Scoreboard polygon has zero area");
  return ordered;
}
} // namespace hm::stitching
