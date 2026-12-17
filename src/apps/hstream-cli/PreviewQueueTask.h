#pragma once

#include <gst/gst.h>

namespace hm::preview {

// Call before the queue changes state. Only desktop preview queues run
// rendering code that requires GLX thread teardown before process exit.
void MarkDesktopQueue(GstElement* queue);

// Called synchronously, before the newly created task starts.
void ConfigureDesktopTask(GstMessage* message);

} // namespace hm::preview
