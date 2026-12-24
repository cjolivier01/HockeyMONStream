#pragma once

#include <gst/gst.h>
#include <nvdsmeta.h>

#include <optional>

namespace hm::scoreboard {

// Install before preroll on a plain file's output pad. A camera's media time
// includes its trim, whereas game time starts at the first synchronized frame.
bool InstallSourceSegmentClock(GstElement* source, GstClockTime trim, GstClockTime requested);

// An explicit GST_CLOCK_TIME_NONE belongs to the pre-seek segment. An absent
// value indicates the frame came from a different source or lost its metadata.
std::optional<GstClockTime> SourceSegmentGameTime(const NvDsFrameMeta* frame);

} // namespace hm::scoreboard
