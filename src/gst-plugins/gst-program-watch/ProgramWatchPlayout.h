#pragma once

#include <gst/gst.h>

namespace hm::preview {

// Registers the process-local hmprogramwatchplayout factory. Supply frame-rate,
// max-frames and max-age-ms at construction. Link video_sink/video_src and, for
// audio, both audio_sink/audio_src before READY. The pads carry encoded AUs.
bool RegisterProgramWatchPlayout();

} // namespace hm::preview
