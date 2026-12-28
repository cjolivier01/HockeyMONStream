#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hm::recording {

struct PublishedRecording {
  int64_t generation;
  std::string database_path;
  std::string run_id;
  std::string started_utc;
  bool planned_camera;
  bool merged;
};

// Completed runs for this game, newest generation first. A second completed
// run anywhere in the same database makes the recording explicit-only.
std::vector<PublishedRecording> DiscoverPublishedRecordings(
    const std::filesystem::path& directory,
    const std::string& game_id,
    std::optional<int64_t> only_generation = std::nullopt);

// Qt adds media bindings to these rows. Apply the same choice to both catalogs.
template <class Rows>
std::optional<typename Rows::value_type> LatestUnplanned(const Rows& rows) {
  std::unordered_map<int64_t, size_t> counts;
  for (const auto& row : rows)
    ++counts[row.generation];
  for (const auto& row : rows)
    if (!row.planned_camera && !row.merged && counts.at(row.generation) == 1 && row.run_id.size() != 0)
      return row;
  return std::nullopt;
}

} // namespace hm::recording
