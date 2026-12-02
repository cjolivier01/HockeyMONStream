#pragma once

#include <gst/gst.h>

namespace hm::program {
// A branch of the streaming graph terminates here. The graph owns the
// returned floating element. The bridge keeps it alive until its thread exits.
// Event callbacks cannot block a seek. Exceeding the caller's pending event
// budget posts a stream error and ends the handoff until the next run.
GstElement* NewProgramHandoffSink(guint max_pending_events);

// Exactly one reader. Returns an owned buffer or serialized event in stream
// order. A control wake, pause, flush or shutdown interrupts a pending read
// with nullptr. The caller checks its commands before calling again.
GstMiniObject* TakeProgramHandoff(GstElement* sink);

// Safe to call before the reader enters Take. Leaves a waiting frame intact.
void WakeProgramHandoff(GstElement* sink);
} // namespace hm::program
