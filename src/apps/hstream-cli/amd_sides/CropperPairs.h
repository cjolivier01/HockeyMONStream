#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <memory>

// The pairs a cropper took and does not hand on, counted at its two pads from its own end on; and the
// cameras' ends the batch demux behind it needs, sent where that end is the cropper's own.
//
// THE COUNT. The AMD source of the one application keeps its cameras open until every pair it took has come
// out where its owner counts pictures (program/VaStereoSourceElement.h, `pairs_out`), and queues its own end
// behind them. A cropper whose scoreboard is the board's own camera ends its stream itself where the camera
// is cancelled, which the application's stop does first (stop_pipeline_gracefully sets the cropper's
// `cancel-pending-work`): the camera's next selection is cancelled, the cropper's worker takes that for its
// stream's end, sends an end on, and consumes every pair that reaches it from then on. The pairs the cropper
// consumed reach no sink, so the source's count would not close and the source would queue no end: the
// sinks that do not stand behind the cropper, a stitched archive's and the desktop's other channels', would
// wait for an end that does not come, past the five seconds the application gives a stop. So the side that
// owns the count adds to the pictures at the sinks the pairs this says will not come: the element's rule is
// as it was, the source ends in order behind the pairs it took, and for a cropper that hands on every pair
// this adds nothing.
//
// It watches the cropper's pads `sink` and `src` and reads no picture. Until the stream's end has left
// the cropper it says nothing: a pair inside is one the cropper works on and hands on. From that end on
// every pair the cropper took and did not hand on will not come, those it takes later among them. A
// flush's end at its pad `sink` begins the count anew: the pairs inside were the place a seek left, and the
// source's own count begins again with the seek's new source (RunRecord.h). Behind the flush a cropper's
// worker that has not ended goes on, and one that the stream's real end stopped is started again; one that
// ended its own stream stays ended across the flush (algorithm-base/CustomAlgorithmBase.cpp starts a worker
// again only behind a real end).
//
// THE CAMERAS' ENDS. The batch demux behind the cropper ends a pad only at the mux's event for that camera
// (GST_NVEVENT_STREAM_EOS) and drops a plain end of stream: "We can only handle EOS in a stream-specific
// manner". A stream that ends in order brings each camera's event through the cropper ahead of the plain
// end. A cropper that ends its own stream sends a plain end alone, and closes its pad `src` with it: the
// cameras' events that come behind it with the source's real end are refused at that pad, so Program's
// sinks would have no end at all. So where a plain end leaves the cropper and no camera's end has left it
// on that stream, this sends each camera's end to the pad's peer, once, on the cropper's own thread, behind
// its last picture and ahead of the plain end: the plain end then reaches a demux that has had its ends. It
// is sent with no lock of this file's held, posts nothing and calls nothing of the application; what it
// sends goes to the peer and does not pass this file's probe. An end in order sends nothing. A flush's end
// begins this anew with the count.
//
// It is made only in a launch whose scoreboard is the camera (Sources.cpp): no other launch has its probes
// or is sent anything.
// docs/gpu-backend-one-application-plan.md, unit 31i.
namespace hm::application::amd {

class CropperPairs {
 public:
  // Watches `cropper` from now on: a probe at its pad `sink` and one at its pad `src`. Nothing where the
  // element is null or has not both pads. The element is not kept: the two pads are, until the watch ends.
  // `cameras`: how many cameras the stream's mux has, whose ends are sent where the cropper ends its own
  // stream; none is sent for nought.
  static std::unique_ptr<CropperPairs> Watch(GstElement* cropper, guint cameras);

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
  // Whether the cameras' ends were sent for the cropper's own end, since the watch began or since the last
  // flush's end. Any thread.
  bool SentCamerasEnds() const;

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
