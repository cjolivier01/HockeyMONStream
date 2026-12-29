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

// A graph that calibrates and goes on playing (kKept) is not played yet where Program's stages stand
// behind its stitcher. Once its canvas is known the stitcher announces its caps again; the play tracker
// then hands the cropper's converter caps without two fields that converter's own output caps have; the
// HIP converter takes that pass-through for a conversion and refuses it, and from then on the cropper's
// queue turns every picture down without a word (the graph's own behaviour, on NVIDIA as here: the run
// stands until the application's watchdog ends it). Refused by this name instead: by the start-up before
// the game is claimed, where it sees the launch calibrate in the graph it asks for
// (CalibrationLaunch.h, KeptGraphNotPlayed), and by the sources' side for a game the configurator alone
// finds stale. It goes when the converter takes those caps.
inline constexpr char kKeptGraphNotPlayed[] =
    "calibrating in the graph that goes on playing: the cropper's converter does not yet take the caps the "
    "stitcher announces a second time";

// Whether a picture at the graph's sinks is said, and whether the graph's end is.
constexpr bool SaysPictures(Record record) {
  return record != Record::kPrepares;
}
constexpr bool SaysTheEnd(Record record) {
  return record != Record::kPrepares;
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
