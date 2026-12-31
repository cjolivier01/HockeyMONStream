#pragma once

#include <cstdint>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"
#include "yaml-cpp/yaml.h"

// What the run's record (RunRecord.h) says of a graph that prepares a stitching calibration.
//
// The application calibrates in graphs of its own making, and the run's record is the AMD launcher's two
// records, which the launcher says of the Program or the stitched playback that follows a calibration and
// never of the calibration: its passes say no picture and no end. The application makes three kinds of
// graph, and the record is one of three for them:
//
//   - a graph that calibrates nothing plays: every picture at its sinks is said and counted, and its end;
//   - a graph that prepares a calibration and is retired for it says nothing: a pass of a mask of a
//     selected time (the alignment's, then the mask's, each into a sink that discards), and one pass in a
//     graph that the application makes again once the calibration is complete. Its pictures are counted,
//     because its source waits for them (program/VaStereoSourceElement.h), and none is said;
//   - one pass in the graph that goes on playing, which the application keeps where its playback is not
//     paced and both its start and its calibration's reference are the recording's beginning: the record
//     is the playback's, said from the stitcher's first output on, which is the first picture at the sinks.
//
// Which of the three a graph is, is the application's own decision and no seam says it, so this reads it
// from what the sides are given, with the application's own rule: `preparing` and `paced` are the two
// words the application says when it makes a graph's sinks (set_render_playback_realtime); a pass is
// written into the pipeline's resolved document by the application's own function
// (configure_rink_mask_preparation_pipeline: the stitcher's `mask-preparation`); and whether a graph is
// made again after its calibration is hm::pipeline_internal::stitch_frame_rewind_candidates
// (StitchFrameTimePlan.h), which the application asks with its start, its reference and its pacing. The
// sides have the reference from the resolved document (`stitching.stitch_frame_time`, where the
// application reads it and writes a reference its command line names) and, in the start's place, where the
// graph's sources begin: for a reference of nought the application begins a calibrating graph at its
// start, and for any other reference the rule's answer does not depend on the start.
//
// For a graph that prepares a calibration the source's count of the pairs that have come out is the
// pictures at the sinks and the batches the stitcher took and does not hand on (CalibrationPairs.h). For
// a graph that calibrates nothing it is the pictures alone, as it was: a stitcher that loses a batch there
// still ends the run by the source's name.
// docs/gpu-backend-one-application-plan.md, unit 30a.
namespace hm::application::amd::calibration {

// What a graph's pictures are to the run's record.
enum class Record {
  // The graph calibrates nothing: every picture at its sinks is said and counted, and its end is said.
  kPlays,
  // The graph prepares a calibration and is retired for it: its pictures are counted and none is said, and
  // its end is not said.
  kPrepares,
  // The graph calibrates and goes on playing: as kPlays, from the stitcher's first output on.
  kKept,
};

// How the application made a graph, as far as its record goes.
struct Graph {
  // The application's two words at the graph's sinks: its playback is paced, and it prepares a calibration.
  bool paced = false;
  bool preparing = false;
  // The graph is a pass of a mask's preparation (PreparationPass).
  bool pass = false;
  // Where the graph's sources begin in the synchronized recording.
  uint64_t start_ns = 0;
  // The calibration's reference time (ReferenceTime): from the recording's beginning, or from its end
  // where it is negative.
  int64_t reference_ns = 0;
};

// Which record a graph has.
Record RecordOf(const Graph& graph);

// Whether a picture at the graph's sinks is said, and whether the graph's end is.
constexpr bool SaysPictures(Record record) {
  return record != Record::kPrepares;
}
constexpr bool SaysTheEnd(Record record) {
  return record != Record::kPrepares;
}

// What a graph's outputs are to it: its archives, its preview's channels, its stitched monitor (unit 30b).
//
// In a graph that calibrates nothing they are what they ever were. A graph that prepares a calibration and
// is retired for it has every output closed. Its pictures are counted and dropped. No file's place is
// taken and no archive's record is said; no window and no sound device is opened; nothing of the game is
// read for an output, neither a rink map nor the Rink layer's mask; no sink waits for a picture when the
// pipeline changes its state; every channel is published and shows nothing. The graph that replaces it is
// the one that writes and shows. One context makes both, with the same archive paths and the same windows,
// and an output takes the empty file that stands at its path and nothing else (ArchiveOutputs.h), so the
// retired graph must have opened none; and the application takes a retiring pipeline to PAUSED with no
// further picture coming, where a sink that waits for one would never arrive.
//
// A graph that calibrates and is kept has its outputs open: they open at its first picture, which comes
// when its calibration is complete. But the graph is made before that calibration, so what a side would
// read of the game's calibration where the graph is made is not there yet, or is of the calibration the
// graph replaces: such a thing is read at its first use. No launch the start-up sees calibrate comes here
// with an archive, a preview or the stitched monitor: the start-up refuses an output on a kept graph by
// name, because the stitched ones end such a launch at their first picture (CalibrationLaunch.h,
// OutputsOnAGraphTheCalibrationKeeps). What comes here so is a game that only the configurator finds stale.
struct Outputs {
  // The outputs take pictures. False: every one is closed.
  bool open = true;
  // The game's calibration stands when the graph is made.
  bool calibrated_when_made = true;
};
constexpr Outputs OutputsOf(Record record) {
  switch (record) {
    case Record::kPlays:
      return {true, true};
    case Record::kPrepares:
      return {false, false};
    case Record::kKept:
      return {true, false};
  }
  // No record is left: every one has its line above.
  return {false, false};
}

// How many of the pairs a graph's source took have come out: the pictures at its sinks, and for a graph
// that prepares a calibration, kept or not, the batches its stitcher will not hand on. `stitcher` may be
// null: a graph whose stitcher is not watched has its pictures alone.
uint64_t PairsOut(Record record, uint64_t pictures, const StitcherPairs* stitcher);

// The application's two words at the sinks of the graph it makes next (set_render_playback_realtime: its
// playback is paced, and it prepares a calibration), as the sinks' side was last told them. The application
// says them on its main thread just before it makes a pipeline, and the sources' side, which is asked first
// of that pipeline, reads them there: both on that thread.
void SinksWereTold(bool paced, bool preparing);

// The record of the graph the application is making, for the side that begins the graph's run: by the two
// words last said at the sinks, by the pass's mark and the reference of the graph's resolved document, and
// by where the launch plays from, `start_ns`, which the application writes for the stitcher of every graph
// it makes (`calibration-playback-start-ns`). An error where the document's mark or its reference does
// not read.
absl::StatusOr<Record> RecordOfTheGraphBeingMade(const YAML::Node& document, uint64_t start_ns);

// The record of the graph the application is making or running, as the sources' side said it when it began
// that graph's run: the application asks for a pipeline's sources before it asks for anything else of the
// pipeline, so the sides it asks next read it here. kPlays before any graph was begun. Said on the thread
// that builds the graph; read on any.
void GraphBegan(Record record);
Record RecordOfTheGraph();

// Whether the pipeline of a resolved document is a pass of a mask's preparation: the stitcher's private
// `mask-preparation`, which the application writes into the pipeline it is about to parse. False where
// the document has no such key. An error where the key is no scalar or reads as neither a number nor a
// truth value.
absl::StatusOr<bool> PreparationPass(const YAML::Node& document);

// The calibration's reference time of a resolved document, as the application reads it for a launch whose
// command line names none: `stitching.stitch_frame_time`, nought where the document has none. An error
// where the key is no scalar or is no time.
absl::StatusOr<int64_t> ReferenceTime(const YAML::Node& document);

} // namespace hm::application::amd::calibration
