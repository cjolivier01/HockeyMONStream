#pragma once

#include <gst/gst.h>

// A batch demux's later caps, handed on to its source pads.
//
// The batch demux (hstreambatchdemux: the pin's gstnvstreamdemux.cpp with the manifest's patches) makes a
// source pad's caps once, where the mux's `update-caps` event comes, at the size of the sink caps it holds
// then. The mux sends that event where a camera's pad gets its caps, before any picture. A caps event that
// comes to the demux's pad `sink` afterwards replaces the caps the demux keeps, and for video nothing is
// made of it: the source pad goes on with the caps it has.
//
// A stitcher that starts with a game's saved maps has its canvas there and says its caps once. One that
// starts without them (a launch that makes its alignment; a saved view edit) says the cameras' size first
// and the canvas's when its first output is sized. Behind a batch demux the stream then keeps the cameras'
// size in its caps while its pictures have the canvas's, and the launcher's output, which holds a picture
// to the caps its branch was last given (program/VaProgramBridge), ends the launch at its first picture.
// That is the graph the application keeps after it calibrated in it (unit 30b refused an output on it).
//
// HandOnLaterCaps makes of such a caps event what the demux makes of none: on every source pad whose caps
// name another size than the event's, it pushes that pad's own caps at the event's size. It is a probe for
// downstream events at the demux's pad `sink`, and its function is called for no picture: for a picture
// GStreamer looks through the probes of a pad that has any, finds that this one is not for buffers, and
// goes on. The event is pushed on the thread that brings the caps event, which is the thread that brings
// the pictures behind it, so it leaves the demux in the stream's order, ahead of the first picture of that
// size, and before the demux has taken the event itself. A source pad that has no caps yet is left to the
// demux: it makes them at the `update-caps` event, from the sink caps it holds by then. A caps event of
// the size a source pad has changes nothing for that pad. The probe is asked before the demux takes the
// event: its test (amd_later_caps_test) holds that the demux makes nothing of such an event by itself, and
// fails where a pin's demux does, so that this is taken out then.
//
// Where it stands: in a graph that calibrates and is kept, and in no other. There, on the application's own
// demux of a stage whose stream is the panorama, from the first event of the pipeline's first source
// (Sources.cpp), and on the demux of the preview channel of Stitched's (Preview.cpp says so in the
// channel's parts, PreviewChannel.cpp places it). A graph that plays starts its stitcher with the game's
// maps, and a graph that is retired for its calibration has its outputs closed: neither gets a probe. On
// Program's line the application's demux stands behind the cropper, whose caps are Program's from the
// start. The stitched archive's branch is the AMD launcher's element with a demux of its own inside, which
// no side reaches into: the sinks' side gives that element one caps event, the last (ArchiveSinks.cpp).
// docs/gpu-backend-one-application-plan.md, unit 30m.
namespace hm::application::amd {

// Hands the later caps of `demux` on from now on: one probe at its pad `sink`, which stays for as long as
// the pad does. False, and nothing added, where the element is null or has no pad of that name.
bool HandOnLaterCaps(GstElement* demux);

} // namespace hm::application::amd
