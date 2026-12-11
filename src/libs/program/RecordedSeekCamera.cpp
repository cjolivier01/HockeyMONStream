#include "hstream/src/libs/program/RecordedSeekCamera.h"

#include <algorithm>
#include <stdexcept>

#include "hstream/src/libs/playtracker_replay/ReplaySession.h"
#include "hstream/src/libs/recording/Database.h"

namespace hm::program {
namespace {
// A stored configuration is read whole. One past this size is not read.
constexpr int kMaximumConfigurationBytes = 16 * 1024 * 1024;

// The recorded state for the position, or the reason this recording has none.
std::string Checkpoint(const std::filesystem::path& database, const SeekingRun& run, uint64_t position_ns) {
  recording::Database db(database.string());
  db.Validate();
  recording::Statement latest(
      db.get(), "SELECT run_id FROM runs WHERE completed=1 AND game_id=? ORDER BY started_utc DESC LIMIT 1");
  latest.Bind(1, run.game_id);
  if (!latest.Next())
    throw std::runtime_error("it holds no completed run of this game");
  const std::string run_id = latest.Text(0);
  recording::Statement stored(
      db.get(),
      "SELECT artifact_contents FROM config_events WHERE run_id=? AND kind='run-configuration' "
      "AND length(artifact_contents)<=? ORDER BY event_id LIMIT 1");
  stored.Bind(1, run_id);
  stored.Bind(2, kMaximumConfigurationBytes);
  if (!stored.Next())
    throw std::runtime_error("its run has no stored configuration");
  const YAML::Node recorded = YAML::Load(stored.Text(0));
  const YAML::Node resolved = recorded["resolved"];
  const auto generation = resolved["rink"]["stitched_output_generation"].as<std::string>("");
  if (generation.empty() || generation != run.output_generation)
    throw std::runtime_error("it was recorded from another stitched output");
  if (YAML::Dump(resolved["game"]["videos"]) != YAML::Dump(run.videos))
    throw std::runtime_error("it was recorded from other camera files");
  const YAML::Node stitcher = resolved["pipeline"]["hmstitcher"];
  if (stitcher["left-frame-offset-ns"].as<uint64_t>() != run.camera_start_ns[0] ||
      stitcher["right-frame-offset-ns"].as<uint64_t>() != run.camera_start_ns[1])
    throw std::runtime_error("its cameras start at other times");
  const YAML::Node began = recorded["launch"]["start-time-ns"];
  if (!began)
    throw std::runtime_error("it does not say where on the game's clock it began");
  const auto origin = began.as<uint64_t>();
  if (position_ns < origin)
    throw std::runtime_error("it began after the position");
  playtracker_replay::PrepareOptions options;
  options.manifest_path = database.string();
  options.run_id = run_id;
  options.start_seconds = static_cast<double>(position_ns - origin) / 1e9;
  options.duration_seconds = 0.1;
  const auto replay = playtracker_replay::ReplaySession::Prepare(options);
  if (!replay.ok())
    throw std::runtime_error(std::string(replay.status().message()));
  return (*replay)->starting_checkpoint();
}
} // namespace

std::optional<RecordedCamera> SeedFromRecording(
    const SeekingRun& run,
    uint64_t position_ns,
    const std::function<bool(const std::string& checkpoint)>& apply,
    std::vector<PassedRecording>* passed) {
  std::vector<std::pair<uint64_t, std::filesystem::path>> recordings;
  std::error_code error;
  std::filesystem::directory_iterator entry(run.game, error), end;
  // A game whose directory cannot be read has no recordings, and says so: the
  // run is otherwise left to report only that it kept its last position, with
  // nothing to say why it found nothing.
  if (error && passed)
    passed->push_back({run.game, "its directory cannot be read: " + error.message()});
  for (; !error && entry != end; entry.increment(error)) {
    if (!entry->is_regular_file(error))
      continue;
    try {
      if (const auto version = recording::TelemetryDatabaseGeneration(entry->path().filename().string()))
        recordings.emplace_back(*version, entry->path());
    } catch (const std::exception&) {
      // A name whose version does not fit a number is no recording of this game's.
    }
  }
  std::sort(recordings.rbegin(), recordings.rend());
  for (const auto& [version, database] : recordings) {
    try {
      const auto checkpoint = Checkpoint(database, run, position_ns);
      if (apply(checkpoint))
        return RecordedCamera{database};
      throw std::runtime_error("the play tracker did not take its state");
    } catch (const std::exception& reason) {
      if (passed)
        passed->push_back({database, reason.what()});
    }
  }
  return std::nullopt;
}
} // namespace hm::program
