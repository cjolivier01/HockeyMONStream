#pragma once

#include <cstdint>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "yaml-cpp/yaml.h"

// What the run's record (RunRecord.h) says of a graph that prepares a stitching calibration.
//
// The application calibrates in graphs of its own making, and the run's record is the AMD launcher's two
// records, which the launcher says of the Program or the stitched playback that follows a calibration and
// never of the calibration: its passes say no picture and no end. Around a calibration the application
// makes three kinds of graph, and the record is one of three for them (a fourth kind, a player scan's, is
// below):
//
//   - a graph that calibrates nothing, and is no scan's, plays: every picture at its sinks is said and
//     counted, and its end;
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
// a graph that plays it is the pictures and, from the first epoch under an authorization on, the batches
// a turn makes its stitcher pass over (unit 30c, TurnedOutput.h); any other lost batch ends the run.
// docs/gpu-backend-one-application-plan.md, unit 30a.
//
// A FOURTH KIND calibrates nothing and is no playback either: the graph of Stitching Experiments' player
// scan (ScanLaunch.h), the stitched panorama with the detector on every picture and the game's saved rink
// mask, into one sink that discards. The AMD launcher's scan says neither of its two records, and neither
// does this: a scan's pictures are counted and none is said, and its end is not said. And the scan drops
// every stitched picture that is no sample where the detector would take it (PlayerFrameScan.cpp), most of
// its pairs and every pair behind its last sample: for a scan's graph the source's count of the pairs that
// have come out is the pictures at the sinks and the pictures that gate took out, counted at the detector's
// bin as each is given to it (GatedPairs.h). Which graph is a scan's no seam says either: it is read from
// the pipeline of the graph's resolved document as the application's own shaping of a scan's line leaves it
// (scan::IsAScansPipeline), of a graph that prepares no calibration, which a scan's never does: the
// application ends a scan of a game it would have to calibrate before it makes a graph.
//
// And one more graph is retired for its calibration, whatever its times: the graph of a launch that only
// retains the frames of a saved frame plan (`--stitching-materialize-selected-frames`, RetainsFrames). Its
// stitcher retains the plan's frames, hands no picture on and ends the pipeline, and the launch ends with
// it: nothing of it is said, as the AMD launcher's materialization says neither record. For the plan of a
// wrapped scan the stitcher captures one pair as it passes and reads the plan's stills from the recordings;
// for a plan that names no scan clock it takes the plan's pairs from the stream as they pass (ScanLaunch.h),
// and hands on neither those nor the pairs between them.
// docs/gpu-backend-one-application-plan.md, unit 31f.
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
  // The graph is a player scan's: its pictures are counted and none is said, its end is not said, and the
  // pictures the scan's gate took out at the detector have come out too.
  kScans,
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
  return record != Record::kPrepares && record != Record::kScans;
}
constexpr bool SaysTheEnd(Record record) {
  return record != Record::kPrepares && record != Record::kScans;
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
// graph replaces: such a thing is read at its first use. And where the stitcher of such a graph made the
// alignment it says its caps a second time, with its canvas's size, once the graph's sources and sinks
// stand: the sides hand those caps on behind a batch demux (LaterCaps.h), so that an output is given
// pictures of the size its caps name (unit 30m). A launch comes here with an archive, a preview or the
// stitched monitor where the start-up sees it calibrate in the graph it asks for, where only the
// configurator finds its game stale, and where a layer below the line switches a mask of a selected time
// off at the stitcher (`calibrate-field-mask`): the start-up sees passes there, and the application
// calibrates in the line's graph.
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
    case Record::kScans:
      // A player scan's graph has one sink that discards and no output (unit 31f): closed, as a graph
      // whose pictures are not said.
      return {false, false};
  }
  // No record is left: every one has its line above. A value that is none of them, as a kind is that is
  // added before its line, is closed: nothing is written or shown for a graph the rule does not know.
  return {false, false};
}

// How many of the pairs a graph's source took have come out: the pictures at its sinks, and for a graph
// that prepares a calibration, kept or not, the batches its stitcher will not hand on. `stitcher` may be
// null: a graph whose stitcher is not watched has its pictures alone. For a scan's graph, the pictures at
// its sinks and the pictures the scan's gate took out, by the count begun at its detector's bin; `gate`
// may be null: a scan's graph whose count was not begun has its pictures alone. Each count is its own
// kind's: a scan's stitcher hands on every batch and is not asked, and no other graph has a gate.
uint64_t PairsOut(
    Record record,
    uint64_t pictures,
    const StitcherPairs* stitcher,
    const scan::GatedPairs* gate = nullptr);

// The application's two words at the sinks of the graph it makes next (set_render_playback_realtime: its
// playback is paced, and it prepares a calibration), as the sinks' side was last told them. The application
// says them on its main thread just before it makes a pipeline, and the sources' side, which is asked first
// of that pipeline, reads them there: both on that thread.
void SinksWereTold(bool paced, bool preparing);

// The record of the graph the application is making, for the side that begins the graph's run: by the two
// words last said at the sinks, by the pass's mark and the reference of the graph's resolved document, and
// by where the launch plays from, `start_ns`, which the application writes for the stitcher of every graph
// it makes (`calibration-playback-start-ns`). An error where the document's mark or its reference does
// not read. A graph that prepares nothing is a scan's where the document's pipeline is one as the
// application's shaping of a scan's line leaves it, and plays where it is any other. A graph that prepares
// a calibration and only retains a plan's frames (RetainsFrames) is retired as a pass is.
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

// Whether the pipeline of a resolved document only retains the frames of a saved frame plan (unit 31f): the
// stitcher's private `materialize-selected-frames-only`, which the application writes into the pipeline of
// a materialization's launch (configure_selected_frame_materialization_pipeline). False where the document
// has no such key. An error where the key is no scalar or reads as neither a number nor a truth value.
absl::StatusOr<bool> RetainsFrames(const YAML::Node& document);

// The calibration's reference time of a resolved document, as the application reads it for a launch whose
// command line names none: `stitching.stitch_frame_time`, nought where the document has none. An error
// where the key is no scalar or is no time.
absl::StatusOr<int64_t> ReferenceTime(const YAML::Node& document);

} // namespace hm::application::amd::calibration
