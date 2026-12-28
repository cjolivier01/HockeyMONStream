#pragma once

#include <gst/gst.h>

namespace hm::ui {
// Takes one decoder through NULL and back to its graph's state while the graph
// stays PAUSED or PLAYING.
//
// Leaving PAUSED deactivates the decoder's pads, and that takes each pad's
// stream lock. A streaming thread keeps the sink pad's lock for as long as what
// it carries through the decoder stands in the renderer behind it. In a PAUSED
// graph an end of stream or a frame stands there until PLAYING or a flush, and
// the thread that would give either is the one that waits for the lock.
//
// So the renderer is flushed first. What stands in it leaves, and nothing can
// wait in it again before a flush-stop reaches it: the caller's next flushing
// seek sends that one. A renderer without a sink pad cannot be flushed, and the
// decoder is then left as it is.
inline bool RestartSourceCameraDecoder(GstElement* decoder, GstElement* renderer) {
  auto* pad = gst_element_get_static_pad(renderer, "sink");
  if (!pad)
    return false;
  // A pad that refuses the event is flushing already.
  gst_pad_send_event(pad, gst_event_new_flush_start());
  gst_object_unref(pad);
  return gst_element_set_state(decoder, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE &&
      gst_element_sync_state_with_parent(decoder);
}
} // namespace hm::ui
