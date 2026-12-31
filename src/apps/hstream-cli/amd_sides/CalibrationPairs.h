#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <memory>

// The batches a stitcher took and does not hand on, counted at its two pads.
//
// The AMD source of the one application keeps its cameras open until every pair it took has come out where
// its owner counts pictures (program/VaStereoSourceElement.h, `pairs_out`), and ends by name where that
// count does not close within the operation's time. A stitcher that calibrates in the graph it is given
// takes batches and hands none on while it does: the pairs it captures for the solve, and the ones it lets
// pass while it waits for more, never reach a sink. In a graph that goes on playing after its calibration
// the source's count would then never close, and the run would end by that name at its end. So the side
// that owns the count adds to the pictures at the sinks the batches this says will not come: the element's
// rule is as it was, and for a graph whose stitcher hands on every batch this adds nothing.
//
// It watches the stitcher's pads `sink` and `src` and reads no picture. A batch is known by the time on
// its buffer, which the stitcher's output keeps (the stitcher gives an output its input's time). An output
// says of every batch inside that is older than it that it will not come: the stitcher hands its batches
// on in the order it took them. The output's own batch has been handed on. An output that is no batch's
// (the element can insert a picture of its own, timed ahead of a batch) changes nothing. The stream's end
// leaving the stitcher, and a flush's end reaching it, say the same of every batch still inside. A batch
// without a time is taken in its turn: an output hands on the oldest batch inside.
// docs/gpu-backend-one-application-plan.md, unit 30a.
namespace hm::application::amd::calibration {

class StitcherPairs {
 public:
  // Watches `stitcher` from now on: a probe at its pad `sink` and one at its pad `src`. Nothing where the
  // element is null or has not both pads; nothing is added then. The element is not kept: the two pads are,
  // until the watch ends.
  static std::unique_ptr<StitcherPairs> Watch(GstElement* stitcher);

  // Ends the watch: the probes are removed. The counts are gone with it.
  ~StitcherPairs();
  StitcherPairs(const StitcherPairs&) = delete;
  StitcherPairs& operator=(const StitcherPairs&) = delete;

  // The batches the stitcher took. Any thread.
  uint64_t Taken() const;
  // The batches it handed on. Any thread.
  uint64_t HandedOn() const;
  // The batches it took and will not hand on. Any thread.
  uint64_t NotHandedOn() const;
  // The batches inside it: taken, not handed on, and still to come as far as its outputs have said. Any
  // thread. Taken() is the three together.
  uint64_t Inside() const;

 private:
  struct State;
  StitcherPairs() = default;
  std::shared_ptr<State> state_;
  GstPad* sink_ = nullptr;
  GstPad* source_ = nullptr;
  gulong sink_probe_ = 0;
  gulong source_probe_ = 0;
};

} // namespace hm::application::amd::calibration
