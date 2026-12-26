#pragma once

#include <gst/gst.h>

#include "absl/status/status.h"

namespace hm::gst {

// Call only after a failed startup state transition, before the bus watch is
// dispatched. Consume the error that failed it without pumping events;
// otherwise retain the caller's generic failure description.
//
// A transition that failed in the call that asked for it has queued its error
// already, and nothing is waited for. One that failed asynchronously may not
// have: get_state reports the failure as soon as a bin has seen the error
// message, and that bin hands the message on towards the bus afterwards, through
// the bus's synchronous handler. `wait` bounds the time allowed for that.
absl::Status PipelineStartupFailure(GstElement* pipeline, const char* fallback, GstClockTime wait = 0);

} // namespace hm::gst
