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

// The branch owner can start before the graph reaches PAUSED. Wait through
// inactive periods; report each wake as FLUSHING, terminal failure as ERROR,
// and an owned item as OK. Exactly one reader across both entry points.
GstFlowReturn WaitProgramHandoff(GstElement* sink, GstMiniObject** item);

// The terminal reader status releases a waiting render and applies to all
// later renders on this endpoint. ERROR posts the detail to the graph bus.
void EndProgramHandoff(GstElement* sink, GstFlowReturn terminal, const char* error = nullptr);

// Safe to call before the reader enters Take. Leaves a waiting frame intact.
void WakeProgramHandoff(GstElement* sink);
} // namespace hm::program
