#pragma once

#include <gst/gst.h>

namespace hm {

// Graph control expects an element message sourced from the owning pipeline.
bool post_force_pipeline_eos(GstElement* element);
GstMessage* gst_nvmessage_force_pipeline_eos(GstObject* source, bool force_eos);
bool gst_message_is_force_pipeline_eos(GstMessage* message);
bool gst_message_parse_force_pipeline_eos(GstMessage* message, bool* force_eos);

} // namespace hm
