#include "hstream/src/libs/recording/PublishedRecordings.h"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <regex>

#include "hstream/src/libs/recording/Database.h"

namespace hm::recording {

std::vector<PublishedRecording> DiscoverPublishedRecordings(
    const std::filesystem::path& directory,
    const std::string& game_id,
    std::optional<int64_t> only_generation) {
  namespace fs = std::filesystem;
  static const std::regex planned(R"(^.+_telemetry--lookahead(?:_[A-Za-z0-9_]+)?-[0-9]+\.(?:db|sqlite|sqlite3)$)");
  std::vector<PublishedRecording> result;
  if (directory.empty() || game_id.empty())
    return result;
  std::error_code error;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    const auto name = it->path().filename().string();
    if (name.front() == '.' || !IsSqliteRecordingPath(name))
      continue;
    try {
      const auto parsed = TelemetryDatabaseGeneration(name);
      if (!parsed || *parsed == 0 || *parsed > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        continue;
      const auto generation = static_cast<int64_t>(*parsed);
      if ((only_generation && generation != *only_generation) || !fs::is_regular_file(it->symlink_status()))
        continue;
      const auto path = fs::absolute(it->path()).lexically_normal().string();
      Database db(path);
      db.Validate();
      Statement runs(
          db.get(),
          "SELECT run_id,started_utc,EXISTS(SELECT 1 FROM runs WHERE completed=1 LIMIT 1 OFFSET 1) "
          "FROM runs WHERE completed=1 AND game_id=? ORDER BY started_utc DESC LIMIT 10000");
      runs.Bind(1, game_id);
      const bool lookahead = std::regex_match(name, planned);
      while (runs.Next())
        result.push_back({generation, path, runs.Text(0), runs.Text(1), lookahead, runs.Int(2) != 0});
    } catch (const std::exception& e) {
      std::fprintf(stderr, "Cannot inspect camera recording %s: %s\n", name.c_str(), e.what());
    }
  }
  if (error)
    return {};
  std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
    if (left.generation != right.generation)
      return left.generation > right.generation;
    if (left.started_utc != right.started_utc)
      return left.started_utc > right.started_utc;
    return left.database_path < right.database_path;
  });
  return result;
}

} // namespace hm::recording
