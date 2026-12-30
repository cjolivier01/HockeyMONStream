#pragma once

#include <gst/gst.h>

namespace hm::gst {

// One input batch (one frame per source) per segment. Its producer parks after
// delivering it and sends EOS to end the stream. The source pad repeats the
// batch unpaced, at the given media clock. Consumers must treat pixels as
// read-only. Every output owns its metadata and keeps the input pool alive.
GstElement* CreateBatchRepeat(const char* name, guint sources, gint fps_n, gint fps_d);

} // namespace hm::gst
