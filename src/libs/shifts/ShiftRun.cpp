#include "hstream/src/libs/shifts/ShiftRun.h"

#include <algorithm>
#include <deque>
#include <exception>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "hstream/src/libs/recording/Database.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

// A run's archived configuration is read up to the size its other readers take.
constexpr char kLaunchQuery[] =
    "SELECT artifact_contents FROM config_events WHERE run_id=? AND kind='run-configuration' AND "
    "length(artifact_contents)<=16777216 ORDER BY event_id";
// How often the pass over the tracks says how far it is and asks whether to stop, in rows.
constexpr int64_t kRowsBetweenLooks = 4096;

// A tracker's id: telemetry keeps it as the decimal text of an unsigned 64-bit number.
bool TrackId(const std::string& text, uint64_t* id) {
  if (text.empty() || text.size() > 20)
    return false;
  uint64_t value = 0;
  for (const char digit : text) {
    if (digit < '0' || digit > '9' || value > (UINT64_MAX - static_cast<uint64_t>(digit - '0')) / 10)
      return false;
    value = value * 10 + static_cast<uint64_t>(digit - '0');
  }
  *id = value;
  return true;
}

double Single(double value) {
  return static_cast<double>(static_cast<float>(value));
}

// One row of `tracks` that a velocity may need.
struct Seen {
  int64_t sample;
  uint64_t id;
  CanvasBox box;
};
} // namespace

struct RunReader::State {
  explicit State(const std::string& path) : database(path) {}
  recording::Database database;
  std::string name;
  RunHeader header;
};

RunReader::RunReader(std::unique_ptr<State> state) : state_(std::move(state)) {}
RunReader::~RunReader() = default;

const RunHeader& RunReader::header() const {
  return state_->header;
}

absl::StatusOr<std::unique_ptr<RunReader>> RunReader::Open(const fs::path& database, const std::string& run_id) {
  const std::string name = database.string();
  std::error_code error;
  if (!fs::exists(database, error))
    return absl::NotFoundError(name + " is not there");
  try {
    auto state = std::make_unique<State>(name);
    state->name = name;
    state->database.Validate();
    // One read transaction for the whole pass: every table is read as it stood at this moment.
    state->database.Exec("BEGIN");
    RunHeader& header = state->header;
    int64_t recorded_samples = 0;
    {
      recording::Statement runs(
          state->database.get(), "SELECT run_id,game_id,completed,sample_count FROM runs ORDER BY run_id");
      int64_t completed = 0;
      bool found = false;
      while (runs.Next()) {
        const bool done = runs.Int(2) != 0;
        completed += done;
        if (run_id.empty() ? done && !found : runs.Text(0) == run_id) {
          if (!done)
            return absl::FailedPreconditionError(name + ": the run " + run_id + " did not complete");
          found = true;
          header.run_id = runs.Text(0);
          header.game_id = runs.Text(1);
          recorded_samples = runs.Int(3);
        }
      }
      if (completed > 1)
        return absl::FailedPreconditionError(
            name + " holds " + std::to_string(completed) + " completed runs: a scan takes a database of one run");
      if (!found)
        return absl::FailedPreconditionError(
            run_id.empty() ? name + " holds no completed run" : name + " holds no run " + run_id);
    }
    {
      recording::Statement frames(
          state->database.get(),
          "SELECT sample_id,pts_ns,seek_epoch,reset_epoch,geometry_id,source_id FROM frames WHERE run_id=? ORDER BY "
          "sample_id");
      frames.Bind(1, header.run_id);
      int64_t seek = 0, reset = 0, geometry = 0, source = 0;
      while (frames.Next()) {
        const int64_t sample = frames.Int(0), number = header.samples() + 1;
        if (sample != number)
          return absl::FailedPreconditionError(
              name + ": the run's samples are not numbered 1, 2, 3 and so on: sample " + std::to_string(sample) +
              " stands where " + std::to_string(number) + " should");
        if (frames.IsNull(1) || (!header.pts_ns.empty() && frames.Int(1) <= header.pts_ns.back()))
          return absl::FailedPreconditionError(
              name + ": sample " + std::to_string(sample) + " has no time after the sample before it");
        if (header.pts_ns.empty()) {
          seek = frames.Int(2);
          reset = frames.Int(3);
          geometry = frames.Int(4);
          source = frames.Int(5);
        } else if (frames.Int(2) != seek || frames.Int(3) != reset || frames.Int(5) != source) {
          return absl::FailedPreconditionError(
              name + ": the run was sought, reset or changed its source at sample " + std::to_string(sample) +
              ": a scan takes a run of one piece");
        } else if (frames.Int(4) != geometry) {
          return absl::FailedPreconditionError(
              name + ": the run's canvas changes at sample " + std::to_string(sample) + ": a scan takes one canvas");
        }
        header.pts_ns.push_back(frames.Int(1));
      }
      if (header.pts_ns.size() < 2)
        return absl::FailedPreconditionError(name + ": the run has fewer than two samples");
      if (header.samples() != recorded_samples)
        return absl::FailedPreconditionError(
            name + ": the run states " + std::to_string(recorded_samples) + " samples and holds " +
            std::to_string(header.samples()));
      recording::Statement canvas(
          state->database.get(), "SELECT width,height FROM geometries WHERE run_id=? AND geometry_id=?");
      canvas.Bind(1, header.run_id);
      canvas.Bind(2, static_cast<int>(geometry));
      if (!canvas.Next() || canvas.Int(0) <= 0 || canvas.Int(1) <= 0)
        return absl::FailedPreconditionError(name + ": the run states no canvas");
      header.canvas_width = static_cast<int>(canvas.Int(0));
      header.canvas_height = static_cast<int>(canvas.Int(1));
    }
    {
      // The time between two samples: the median, the lower of the two middle ones.
      std::vector<int64_t> periods(header.pts_ns.size() - 1);
      for (size_t i = 0; i + 1 < header.pts_ns.size(); ++i)
        periods[i] = header.pts_ns[i + 1] - header.pts_ns[i];
      const auto middle = periods.begin() + static_cast<ptrdiff_t>((periods.size() - 1) / 2);
      std::nth_element(periods.begin(), middle, periods.end());
      header.frame_period_ns = *middle;
    }
    {
      recording::Statement launch(state->database.get(), kLaunchQuery);
      launch.Bind(1, header.run_id);
      if (!launch.Next()) {
        header.notes.push_back("the run archived no launch configuration");
      } else {
        header.launch = launch.Text(0);
        if (launch.Next()) {
          header.launch.clear();
          header.notes.push_back("the run archived more than one launch configuration: none of them is used");
        }
      }
    }
    return std::unique_ptr<RunReader>(new RunReader(std::move(state)));
  } catch (const std::exception& failure) {
    return absl::DataLossError(name + " cannot be read as a telemetry database: " + failure.what());
  }
}

absl::StatusOr<RunTracks> RunReader::ReadTracks(
    const std::vector<int64_t>& instant_samples,
    const std::vector<int64_t>& grid_samples,
    const std::function<void(int64_t sample)>& told,
    const std::function<bool()>& cancelled) {
  const RunHeader& header = state_->header;
  const std::string& name = state_->name;
  const int64_t reach = VelocityReach(header.frame_period_ns);
  RunTracks tracks;
  tracks.instants.resize(instant_samples.size());
  for (size_t i = 0; i < instant_samples.size(); ++i) {
    if (instant_samples[i] < 1 || instant_samples[i] > header.samples() ||
        (i > 0 && instant_samples[i] <= instant_samples[i - 1]))
      return absl::InvalidArgumentError("the instants are not ascending samples of the run");
    tracks.instants[i].sample_id = instant_samples[i];
  }
  for (size_t i = 0; i < grid_samples.size(); ++i)
    if (grid_samples[i] < 1 || grid_samples[i] > header.samples() || (i > 0 && grid_samples[i] <= grid_samples[i - 1]))
      return absl::InvalidArgumentError("the grid is not ascending samples of the run");
  try {
    // The boxes of the samples a velocity can still need, in the order they were read.
    std::deque<Seen> seen;
    // The instants whose boxes are read and whose velocities wait for the samples after them.
    size_t waiting = 0, next_instant = 0, next_grid = 0;
    const auto finish = [&](size_t index) {
      RunInstant& instant = tracks.instants[index];
      const int64_t from = instant.sample_id - reach, to = instant.sample_id + reach;
      // The earliest and the latest box of each id in reach: the first and the last in the order read.
      std::unordered_map<uint64_t, std::pair<const Seen*, const Seen*>> ends;
      for (const Seen& row : seen) {
        if (row.sample < from || row.sample > to)
          continue;
        auto [found, added] = ends.try_emplace(row.id, &row, &row);
        if (!added)
          found->second.second = &row;
      }
      for (size_t i = 0; i < instant.looks; ++i) {
        RunLook& look = tracks.looks[instant.first_look + i];
        const auto& [earliest, latest] = ends.at(look.track_id);
        look.velocity = VelocityBetween(
            earliest->box,
            header.pts_ns[static_cast<size_t>(earliest->sample - 1)],
            latest->box,
            header.pts_ns[static_cast<size_t>(latest->sample - 1)],
            look.box);
      }
    };
    // Finishes the instants no later sample can change, then drops the boxes no instant can need.
    const auto advance = [&](int64_t sample) {
      while (waiting < next_instant && tracks.instants[waiting].sample_id + reach < sample)
        finish(waiting++);
      const int64_t oldest =
          waiting < tracks.instants.size() ? tracks.instants[waiting].sample_id - reach : header.samples() + 1;
      while (!seen.empty() && seen.front().sample < oldest)
        seen.pop_front();
    };

    recording::Statement rows(
        state_->database.get(),
        "SELECT sample_id,tracking_id,left,top,width,height,score,class_id FROM tracks WHERE run_id=? ORDER BY "
        "sample_id,ordinal");
    rows.Bind(1, header.run_id);
    int64_t current = 0, place = 0;
    while (rows.Next()) {
      const int64_t sample = rows.Int(0);
      if (sample < current || sample < 1 || sample > header.samples())
        return absl::FailedPreconditionError(
            name + ": a tracked box names sample " + std::to_string(sample) +
            ", which is not the run's or out of order");
      if (tracks.track_rows % kRowsBetweenLooks == 0) {
        if (cancelled && cancelled())
          return absl::CancelledError("stopped while the run's tracks were read");
        if (told)
          told(sample);
      }
      ++tracks.track_rows;
      if (sample != current) {
        advance(sample);
        current = sample;
        place = 0;
        while (next_instant < tracks.instants.size() && tracks.instants[next_instant].sample_id < sample)
          tracks.instants[next_instant++].first_look = tracks.looks.size();
        if (next_instant < tracks.instants.size() && tracks.instants[next_instant].sample_id == sample)
          tracks.instants[next_instant++].first_look = tracks.looks.size();
        while (next_grid < grid_samples.size() && grid_samples[next_grid] < sample)
          ++next_grid;
      }
      Seen row;
      row.sample = sample;
      if (!TrackId(rows.Text(1), &row.id))
        return absl::FailedPreconditionError(
            name + ": a tracker id of sample " + std::to_string(sample) + " is no decimal number of 64 bits");
      row.box = {rows.Real(2), rows.Real(3), rows.Real(4), rows.Real(5)};
      const double score = rows.Real(6);
      const int64_t class_id = rows.Int(7);
      const bool is_instant = next_instant > 0 && tracks.instants[next_instant - 1].sample_id == sample;
      if (is_instant) {
        RunLook look;
        look.track_id = row.id;
        look.class_id = class_id;
        look.box = row.box;
        look.score = static_cast<float>(score);
        tracks.looks.push_back(look);
        ++tracks.instants[next_instant - 1].looks;
      }
      if (next_grid < grid_samples.size() && grid_samples[next_grid] == sample) {
        EvidenceTrack track;
        track.sample_id = sample;
        track.ordinal = place;
        track.pts_ns = header.pts_ns[static_cast<size_t>(sample - 1)];
        track.track_id = row.id;
        track.class_id = class_id;
        track.left = Single(row.box.left);
        track.top = Single(row.box.top);
        track.width = Single(row.box.width);
        track.height = Single(row.box.height);
        track.score = Single(score);
        tracks.grid.push_back(track);
      }
      ++place;
      // A box is kept while an instant that is not finished may reach it.
      if (waiting < tracks.instants.size() && sample >= tracks.instants[waiting].sample_id - reach) {
        seen.push_back(row);
        tracks.most_rows_held = std::max(tracks.most_rows_held, seen.size());
      }
    }
    // Instants after the last tracked box have no looks; the ones that wait have every box there is.
    while (next_instant < tracks.instants.size())
      tracks.instants[next_instant++].first_look = tracks.looks.size();
    while (waiting < tracks.instants.size())
      finish(waiting++);

    recording::Statement cameras(
        state_->database.get(),
        "SELECT sample_id,left,top,width,height FROM cameras WHERE run_id=? AND role='program' ORDER BY sample_id");
    cameras.Bind(1, header.run_id);
    size_t at = 0;
    while (cameras.Next()) {
      const int64_t sample = cameras.Int(0);
      if (tracks.first_camera_sample == 0)
        tracks.first_camera_sample = sample;
      while (at < tracks.instants.size() && tracks.instants[at].sample_id < sample)
        ++at;
      if (at < tracks.instants.size() && tracks.instants[at].sample_id == sample) {
        tracks.instants[at].has_camera = true;
        tracks.instants[at].camera = {cameras.Real(1), cameras.Real(2), cameras.Real(3), cameras.Real(4)};
      }
    }
    if (cancelled && cancelled())
      return absl::CancelledError("stopped while the run's cameras were read");
    recording::Statement rotations(
        state_->database.get(),
        "SELECT sample_id,edge_rotation_left,edge_rotation_right FROM replay_frames WHERE run_id=? ORDER BY sample_id");
    rotations.Bind(1, header.run_id);
    at = 0;
    while (rotations.Next()) {
      const int64_t sample = rotations.Int(0);
      while (at < tracks.instants.size() && tracks.instants[at].sample_id < sample)
        ++at;
      if (at < tracks.instants.size() && tracks.instants[at].sample_id == sample) {
        tracks.instants[at].has_rotation = true;
        tracks.instants[at].edge_left = rotations.Real(1);
        tracks.instants[at].edge_right = rotations.Real(2);
      }
    }
    return tracks;
  } catch (const std::exception& failure) {
    return absl::DataLossError(name + " cannot be read as a telemetry database: " + failure.what());
  }
}

} // namespace hm::shifts
