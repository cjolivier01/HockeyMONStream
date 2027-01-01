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
//
// Behind the play tracker the stitcher's later size does not come by itself. The play tracker's element
// keeps the size of its first caps when the stitcher's caps change: an element of the shared video plugin
// whose output size nothing names takes it from its input once, at its first negotiation, and keeps it
// (gstvideoprep.cpp, gst_videoprep_fixate_caps), unless its algorithm sizes its output while it runs, as
// the stitcher's and the cropper's do and the play tracker's does not. So behind the play tracker of a
// graph that calibrates and is kept the caps name the cameras' size for pictures of the canvas's. In that
// graph today they name it twice: the play tracker's second source caps are another text than its first,
// without the two fields its first took from the converter behind it (`interlace-mode`, `block-linear`),
// and GStreamer's base transform sends source caps that differ from the ones its pad has. Were they one
// text, no second caps event would come.
// The channel of Stitched's stands there. It asks the stitcher itself: a caps event at its entry is given
// the size the stitcher's own source caps name (SizeSaidAt, CapsEventAtSize; PreviewChannel.h,
// PreviewChannelParts::picture_size), and the picture that opens its output asks once more, so that the
// channel does not lean on a second event: where the entry keeps another size than the stitcher names, the
// entry is sent its own caps at the stitcher's size, ahead of that picture. Either way the demux inside the
// channel gets the two sizes, the second of which the probe hands on. Nothing of the shared plugin is
// changed for it. Nothing else behind the play tracker takes a size from its caps on AMD: the cropper's
// converter passes a picture through on caps that are equal on its two sides, and the stitched archive's
// copy is taken before the play tracker.
// docs/gpu-backend-one-application-plan.md, unit 30m.
namespace hm::application::amd {

// Hands the later caps of `demux` on from now on: one probe at its pad `sink`, which stays for as long as
// the pad does. False, and nothing added, where the element is null or has no pad of that name; it then
// says one line on the error stream (`A batch demux's later caps cannot be handed on: WHY`), which is all a
// launch says of it before its output answers for a picture of another size: both callers place it where
// they have nobody to hand the answer to.
bool HandOnLaterCaps(GstElement* demux);

// The size the caps name that `pad` has now. False, with the two numbers as they were, where the pad is
// null, has said no caps yet, or has caps that name no size. It takes the pad's own lock for the read and
// waits for nothing else.
bool SizeSaidAt(GstPad* pad, int* width, int* height);

// A caps event at another size: `event`'s own caps with `width` and `height` in the place of theirs, as a
// new event under `event`'s sequence number, for the caller to put in `event`'s place. Null, and nothing
// made, where `event` is no caps event, its caps name no size, the size asked for is none, or they name it
// already.
GstEvent* CapsEventAtSize(GstEvent* event, int width, int height);

} // namespace hm::application::amd
