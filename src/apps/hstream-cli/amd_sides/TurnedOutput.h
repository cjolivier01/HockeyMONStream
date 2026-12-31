#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

// The watch at a stitcher whose output can be turned while its graph plays.
//
// The desktop's Rotation control turns the stitched output of a running Play through the stitcher's own
// property, `stitched-output-epoch`, which the application sets where its command names it and asks nothing
// of (PipelineApp.cpp, set_element_property_runtime). Given an epoch of another output, the stitcher's
// worker makes that output's rink mask before a frame of it leaves, and where that mask's publication is
// superseded by a newer authorization it drops the batches it has until the newer epoch reaches it. A side
// that counts a run's pairs has to know of both: the AMD source keeps its cameras open until every pair
// it took has come out (program/VaStereoSourceElement.h), and a batch the stitcher dropped never does.
//
// The watch is the stitcher's and not a source's: a seek replaces the source and the stitcher stays. It
// reads three things and no picture:
//   - the epochs the stitcher is given, at the property's own notification, which runs on the thread that
//     sets the property and takes the watch's lock for a moment. In a run that replays a recording it sets
//     the property itself there, to give back the epoch the stitcher had (Parts::replays_at): for the epoch
//     that ends the run, and for every other epoch behind it until the pipeline stops;
//   - each frame that leaves the stitcher, at its pad `src`, on the stitcher's worker: the output the
//     frame names and the authorization it was turned under
//     (stitching::find_stitched_output_generation_meta);
//   - a flush's two events at its pad `sink`.
//
// What it answers:
//   - whether a turn is pending: from an epoch of another rotation or authorization than the last frame's
//     until a frame that names it leaves;
//   - the batches the source's count adds to the pictures at the sinks: from the first epoch that carries
//     an authorization, the batches the stitcher took and will not hand on. Before such an epoch a batch
//     that is lost still ends the run by the source's name. The count itself is not this file's: it is
//     handed in as a function (the watch at the stitcher's two pads, CalibrationPairs.h), whose own probes
//     stand before this watch's, so that the count has seen a frame or an event when this asks about it;
//   - the pairs the run dropped, a seek's runs of pairs together, for the run's last record.
// And what it does: ahead of the first frame behind dropped batches it ends the tracker's stream and starts
// it again, in the stream's own order, as a seek does: the tracker takes its frames in sequence
// (gst-hmtracker, tracking/NativeTracker), and after the two events its tracks begin again.
//
// A flush is a seek's: the batches the stitcher held when it came are the place the run left, no pairs of a
// turn, so they are not added to the source's count, which begins again with the seek's new source, and no
// tracker's stream is started again for them: the seek does that itself.
// docs/gpu-backend-one-application-plan.md, unit 30c.
namespace hm::application::amd::turned {

// One stitched output, as a frame names it.
struct Output {
  // The output's generation, and the authorization the stitcher was given with it: empty for the output a
  // run is launched on and for an angle sent again without one.
  std::string generation, authorization;

  bool operator==(const Output& other) const {
    return generation == other.generation && authorization == other.authorization;
  }
  bool operator!=(const Output& other) const {
    return !(*this == other);
  }
};

class TurnedOutput {
 public:
  // What a watch is made with.
  struct Parts {
    // The batches the stitcher took and will not hand on, as the count at its two pads says. Asked on the
    // thread that sets the stitcher's epoch and on the streaming threads of the stitcher's two pads, never
    // with the watch's lock held. None: no batch is ever counted.
    std::function<uint64_t()> not_handed_on;
    // The run replays a recording, whose detections and tracks are of the output it was recorded from, the
    // one the launch plays: the angle the launch gave its stitcher (hm::gst::HmStitcherRotationGiven of the
    // rotation its configuration holds; the element's own typed rotation is written over by an epoch's
    // set). An epoch of another angle is not that run's to take. The application has set it on the stitcher
    // by then and asks no side first, so the watch, in the property's own notification and so before that
    // set returns, gives the stitcher back the epoch it had (the one before, or the launch's angle under no
    // authorization where it had none): the stitcher's worker reads its epoch at each pair, and from its
    // next pair on finds no other output to make a mask for. Then the watch ends the run by name, as an
    // error of the stitcher's, said from another thread than the one that set the epoch, and follows no
    // epoch from then on: the run is ending. An epoch that comes behind that one, while the run ends, is
    // given back the same way, and the run's end is not said again. None: the run replays nothing.
    std::optional<double> replays_at;
    // Said on the stitcher's worker, with no lock held, when a frame names another output than the frame
    // before it, the run's first frame included: the output the run is on from that frame.
    std::function<void(const Output&)> played;
  };

  // Watches `stitcher` from now on. Nothing where the element is null, has not both pads `sink` and `src`,
  // or has no text property `stitched-output-epoch`; nothing is added then. The element is kept, with a
  // reference, until the watch ends.
  static std::unique_ptr<TurnedOutput> Watch(GstElement* stitcher, Parts parts);

  // Ends the watch: the probes and the notification are removed.
  ~TurnedOutput();
  TurnedOutput(const TurnedOutput&) = delete;
  TurnedOutput& operator=(const TurnedOutput&) = delete;

  // Whether a turn is pending: the stitcher was given an epoch, and the last frame that left it is of
  // another rotation or was turned under another authorization. The output a graph begins on is no turn:
  // nothing is pending before the first epoch the stitcher is given, or under the authorization it had
  // when the watch began. Any thread.
  bool Pending() const;
  // The output of the last frame that left the stitcher; empty before one has. Any thread.
  Output Played() const;
  // What the source's count adds to the pictures at the sinks: the batches the stitcher will not hand on,
  // from the first epoch that carried an authorization, or from the last flush since. Any thread.
  uint64_t NotComing() const;
  // The pairs the run dropped under its turns, a seek's runs of pairs together. Any thread.
  uint64_t Dropped() const;
  // The run's record of them, without a line's end, or nothing where none was dropped:
  //   HSTREAM_AMD_ROTATION status=dropped pairs=N
  std::string DroppedRecord() const;

  // The words a turn in a run that replays ends the run with.
  static const char kTurnedUnderAReplay[];

  // What the watch's probes and its notification share with it: the watch's own, named here for them.
  struct State;

 private:
  TurnedOutput() = default;
  std::shared_ptr<State> state_;
  GstElement* stitcher_ = nullptr;
  GstPad* sink_ = nullptr;
  GstPad* source_ = nullptr;
  gulong sink_probe_ = 0;
  gulong source_probe_ = 0;
  gulong notification_ = 0;
};

// The watch of the graph the application runs. An AMD stage has one pipeline, so a run has one stitcher and
// one watch: the sources' side, which makes it at the stitcher of the pipeline it feeds, keeps it here for
// the sides that are asked of a run and are handed no bin: the sinks' question of a seek, the run's last
// record, the preview's Rink layer. Nothing before a graph with a stitcher has taken its first event, and
// nothing once that graph is gone.
void KeepForTheRun(std::shared_ptr<TurnedOutput> watch);
// Forgets `watch` where it is the run's: the graph it watched is going.
void EndForTheRun(const std::shared_ptr<TurnedOutput>& watch);
std::shared_ptr<TurnedOutput> OfTheRun();

} // namespace hm::application::amd::turned
