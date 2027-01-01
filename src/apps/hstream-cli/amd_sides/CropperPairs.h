#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <memory>

// The pairs a cropper took and does not hand on, counted at its two pads from its own end on.
//
// The AMD source of the one application keeps its cameras open until every pair it took has come out where
// its owner counts pictures (program/VaStereoSourceElement.h, `pairs_out`), and queues its own end behind
// them. A cropper whose scoreboard is the board's own camera ends its stream itself where the camera is
// cancelled, which the application's stop does first (stop_pipeline_gracefully sets the cropper's
// `cancel-pending-work`): the camera's next selection is cancelled, the cropper's worker takes that for its
// stream's end, sends the end on, and consumes every pair that reaches it from then on. Program's sinks
// have their end by that. The pairs the cropper consumed reach no sink, so the source's count would not
// close and the source would queue no end: the sinks that do not stand behind the cropper, a stitched
// archive's and the desktop's other channels', would wait for an end that does not come, past the five
// seconds the application gives a stop. So the side that owns the count adds to the pictures at the sinks
// the pairs this says will not come: the element's rule is as it was, the source ends in order behind the
// pairs it took, and for a cropper that hands on every pair this adds nothing.
//
// It watches the cropper's pads `sink` and `src` and reads no picture. Until the stream's end has left
// the cropper it says nothing: a pair inside is one the cropper works on and hands on. From that end on
// every pair the cropper took and did not hand on will not come, those it takes later among them. A
// flush's end at its pad `sink` begins the count anew: the pairs inside were the place a seek left, the
// cropper's worker starts again behind the flush, and the source's own count begins again with the seek's
// new source (RunRecord.h).
//
// It is made only in a launch whose scoreboard is the camera (Sources.cpp): no other launch has its probes.
// docs/gpu-backend-one-application-plan.md, unit 31i.
namespace hm::application::amd {

class CropperPairs {
 public:
  // Watches `cropper` from now on: a probe at its pad `sink` and one at its pad `src`. Nothing where the
  // element is null or has not both pads. The element is not kept: the two pads are, until the watch ends.
  static std::unique_ptr<CropperPairs> Watch(GstElement* cropper);

  // Ends the watch: the probes are removed. The counts are gone with it.
  ~CropperPairs();
  CropperPairs(const CropperPairs&) = delete;
  CropperPairs& operator=(const CropperPairs&) = delete;

  // The pairs the cropper took since the watch began, or since the last flush's end. Any thread.
  uint64_t Taken() const;
  // The pairs it handed on since then. Any thread.
  uint64_t HandedOn() const;
  // Whether the stream's end has left the cropper since then. Any thread.
  bool Ended() const;
  // The pairs it took and will not hand on: none before its end has left it; from then on every pair it
  // took and did not hand on. Any thread.
  uint64_t NotHandedOn() const;

 private:
  struct State;
  CropperPairs() = default;
  std::shared_ptr<State> state_;
  GstPad* sink_ = nullptr;
  GstPad* source_ = nullptr;
  gulong sink_probe_ = 0;
  gulong source_probe_ = 0;
};

} // namespace hm::application::amd
