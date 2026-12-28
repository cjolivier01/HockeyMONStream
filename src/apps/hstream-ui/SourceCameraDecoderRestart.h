#pragma once

#include <gst/gst.h>

namespace hm::ui {
// Takes one decoder through NULL and back to its graph's state while the graph
// stays PAUSED or PLAYING.
//
// Leaving PAUSED deactivates the decoder's pads, and that takes each pad's
// stream lock. The thread that carries an end of stream down the branch holds
// the decoder's sink pad's lock for as long as the event stands in the renderer
// behind it. A frame stands there under the thread that brought it: behind a
// hardware decoder that is the decoder's own output task, which the state
// change waits for as well. In a PAUSED graph either stands until PLAYING or a
// flush, and the thread that would give one of the two is the one that waits.
//
// So the renderer is flushing for the length of the state change: what stands
// in it leaves, and nothing can come to wait in it. It is opened again before
// this returns, because a flushing sink pad pushes no seek upstream, and where
// the renderer is the graph's only sink nothing else would carry the caller's
// next seek to the demuxer. A renderer without a sink pad cannot be flushed,
// and the decoder is then left as it is.
inline bool RestartSourceCameraDecoder(GstElement* decoder, GstElement* renderer) {
  auto* pad = gst_element_get_static_pad(renderer, "sink");
  if (!pad)
    return false;
  // A pad that refuses the flush-start is flushing already.
  gst_pad_send_event(pad, gst_event_new_flush_start());
  const bool restarted = gst_element_set_state(decoder, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE &&
      gst_element_sync_state_with_parent(decoder);
  // Without a reset of the running time: the seek that follows brings its own.
  const bool reopened = gst_pad_send_event(pad, gst_event_new_flush_stop(FALSE));
  gst_object_unref(pad);
  return restarted && reopened;
}
} // namespace hm::ui
