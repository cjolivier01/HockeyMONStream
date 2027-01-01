#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftLooks.h"

// What a scan reads of a run's telemetry database: one pass, read-only, in one read transaction, every query
// by the run's id. The database is the one a run published; nothing is written to it and nothing beside it.
// docs/shift-detection.md, "Which files" and "What it takes of a run".
namespace hm::shifts {

// What the database says of the run before its tracked boxes are read.
struct RunHeader {
  std::string run_id, game_id;
  // The run's samples are numbered from 1; `pts_ns[i]` is the time of sample i + 1 on the run's clock.
  std::vector<int64_t> pts_ns;
  // The median time between two samples.
  int64_t frame_period_ns = 0;
  // The stitched canvas the tracked boxes are in.
  int canvas_width = 0, canvas_height = 0;
  // The launch configuration the run archived, as its text. Empty where the run archived none, or more than
  // one: `notes` says which.
  std::string launch;
  std::vector<std::string> notes;

  int64_t samples() const {
    return static_cast<int64_t>(pts_ns.size());
  }
};

// One tracked box at an instant, as telemetry has it.
struct RunLook {
  uint64_t track_id = 0;
  int64_t class_id = 0;
  CanvasBox box;
  float score = 0;
  // From the same id's earliest and latest box within VelocityReach samples of the instant.
  LookVelocity velocity;
};

// One sample the scan looks at.
struct RunInstant {
  int64_t sample_id = 0;
  // The sample's Program camera on the canvas, and the rotation at the canvas's two edges. A sample may lack
  // either row; a look has a place in the picture only where it has both.
  bool has_camera = false, has_rotation = false;
  CanvasBox camera;
  double edge_left = 0, edge_right = 0;
  // Its boxes: `looks` of them from `first_look` on in RunTracks::looks, in telemetry's order.
  size_t first_look = 0, looks = 0;
};

struct RunTracks {
  std::vector<RunInstant> instants; // one for each sample asked, in their order
  std::vector<RunLook> looks;
  // The boxes of the grid's samples, by sample and place, as the evidence keeps them: boxes and scores as
  // single precision holds them.
  std::vector<EvidenceTrack> grid;
  // The first sample that has a Program camera row; 0 where no sample has one.
  int64_t first_camera_sample = 0;
  int64_t track_rows = 0;
  // The most tracked boxes the pass held at one time for the velocities: the boxes of the samples within
  // reach of the instants that are not finished, whatever the run's length.
  size_t most_rows_held = 0;
};

class RunReader {
 public:
  // Opens the database and reads the run's header. `run_id` empty: the database's one completed run. Refused
  // by name, with FailedPrecondition: a database with no completed run or with more than one; a run that is
  // not there or not completed; samples that are not numbered 1, 2, 3 and so on, or whose times do not
  // ascend; a run in more than one seek, reset or source segment or on more than one canvas. NotFound for a
  // file that is not there; DataLoss for one that is no telemetry database.
  static absl::StatusOr<std::unique_ptr<RunReader>> Open(
      const std::filesystem::path& database,
      const std::string& run_id);
  ~RunReader();
  RunReader(const RunReader&) = delete;
  RunReader& operator=(const RunReader&) = delete;

  const RunHeader& header() const;

  // Reads the tracked boxes of `instant_samples` and of `grid_samples` (both ascending sample numbers), each
  // instant's Program camera and rotation, and each look's velocity. The tracks are read in one pass in the
  // order of their samples, and only the boxes around the instant in hand are held: what is returned grows
  // with the instants and the grid, not with the run. `sample` is told how far the pass is, now and then;
  // `cancelled` is asked as often and ends it with Cancelled. FailedPrecondition names a sample whose
  // tracker id is no decimal number of 64 bits.
  absl::StatusOr<RunTracks> ReadTracks(
      const std::vector<int64_t>& instant_samples,
      const std::vector<int64_t>& grid_samples,
      const std::function<void(int64_t sample)>& sample,
      const std::function<bool()>& cancelled);

 private:
  struct State;
  explicit RunReader(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

} // namespace hm::shifts
