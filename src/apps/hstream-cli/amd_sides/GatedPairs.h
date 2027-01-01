#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <memory>
#include <optional>

#include "absl/status/statusor.h"

// The pictures a bin took and does not hand on, settled as each is given to the bin.
//
// The AMD source of the one application keeps its cameras open until every pair it took has come out where
// its owner counts pictures (program/VaStereoSourceElement.h, `pairs_out`), and ends by name where that
// count does not close within the operation's time. The player scan's gate stands at the detector and drops
// every stitched picture that is no sample (PlayerFrameScan.cpp). Most of a scan's pairs never reach a sink,
// the pairs behind its last sample among them, and behind those nothing comes that could say so: what the
// gate took out has to be known at the moment a picture is dropped.
//
// It is, where the element inside the bin hands a picture on, or lets it go, inside the call that gave it
// the picture, as the panorama's detector does (gst-hminfer/PanoramaInfer.cpp: a transform in place). A
// picture is taken where the bin's pad `sink` is handed it. It is handed on where a picture leaves the
// bin's pad `src` inside that call and both pushes are taken: the one that carried a picture out of the bin,
// and the one that gave the bin its picture. Where that is not so when the call returns, the picture will
// not come: the gate dropped it, the element let it go, or somebody refused it. A picture is settled on the
// thread that pushes it, and nothing waits.
//
// The two hooks are chain functions of the bin's own ghost pads, each GStreamer's default for such a pad
// with a look around it (gst_proxy_pad_chain_default): one at the ghost pad `sink`, one at the inner half of
// the ghost pad `src`. No probe is added, so nothing rests on the order of anybody's probes. Nothing is put
// on the element inside: a detector that is kept from one pipeline to the next (PreparedDetector.h) is
// housed in a new bin, whose ghost pads are new and are counted only once a count is begun at them.
//
// What stands in front of a hook is not seen. A picture that a probe at the bin's own pad `sink` drops, or
// that the pad itself turns away (a pad that is flushing), is not taken: a gate has to stand behind that
// pad, at the element's own. A picture that a probe at the bin's own pad `src` drops has left the element,
// and counts as handed on. A list is its pictures, one after the other, each settled by itself: the element
// inside is given them singly, as GStreamer gives a list to a pad that takes none.
// docs/gpu-backend-one-application-plan.md, unit 31f.
namespace hm::application::amd::scan {

class GatedPairs {
 public:
  // Begins the count at `bin`'s ghost pads `sink` and `src`, and hands back the count that was begun there
  // before where one was. Begin it while nothing flows: a picture that is inside the bin then is not taken.
  // Refused, and nothing changed, for no bin, for a bin without both pads, for a pad that is no ghost pad
  // of the direction its name says, and for a pad whose chain functions are not a ghost pad's own.
  static absl::StatusOr<GatedPairs> Begin(GstElement* bin);

  // The count that was begun at `bin`; nothing where none was. Any thread, while the caller holds the bin.
  static std::optional<GatedPairs> Of(GstElement* bin);

  // The counts are kept for as long as the bin's pads or a copy of this are: a copy answers after its bin.

  // The pictures the bin took. Any thread.
  uint64_t Taken() const;
  // The pictures it handed on. Any thread.
  uint64_t HandedOn() const;
  // The pictures it took and will not hand on. Any thread.
  uint64_t NotHandedOn() const;
  // The pictures inside it: taken, and the call that gave each has not returned. Any thread. While nothing
  // is pushed, Taken() is the three together; a reader beside the pushing thread looks at each by itself.
  uint64_t Inside() const;

 private:
  struct State;
  explicit GatedPairs(std::shared_ptr<State> state);
  static State& StateAt(GstPad* pad);
  static GstFlowReturn Take(GstPad* pad, GstObject* parent, GstBuffer* picture);
  static GstFlowReturn TakeList(GstPad* pad, GstObject* parent, GstBufferList* list);
  static GstFlowReturn Leave(GstPad* pad, GstObject* parent, GstBuffer* picture);
  static GstFlowReturn LeaveList(GstPad* pad, GstObject* parent, GstBufferList* list);

  std::shared_ptr<State> state_;
};

} // namespace hm::application::amd::scan
