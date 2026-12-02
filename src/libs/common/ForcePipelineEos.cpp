#include "hstream/src/libs/common/ForcePipelineEos.h"

namespace hm {
namespace {
constexpr char kName[] = "force-pipeline-eos";
constexpr char kField[] = "force_eos";
} // namespace

GstMessage* gst_nvmessage_force_pipeline_eos(GstObject* source, bool force_eos) {
  return gst_message_new_element(
      source, gst_structure_new(kName, kField, G_TYPE_BOOLEAN, gboolean(force_eos), nullptr));
}

bool gst_message_is_force_pipeline_eos(GstMessage* message) {
  return message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT && gst_message_has_name(message, kName);
}

bool gst_message_parse_force_pipeline_eos(GstMessage* message, bool* force_eos) {
  if (!force_eos || !gst_message_is_force_pipeline_eos(message))
    return false;
  gboolean requested = FALSE;
  const bool valid = gst_structure_get_boolean(gst_message_get_structure(message), kField, &requested);
  *force_eos = requested;
  return valid;
}

bool post_force_pipeline_eos(GstElement* element) {
  if (!element)
    return false;
  GstObject* owner = GST_OBJECT(gst_object_ref(element));
  while (owner && !GST_IS_PIPELINE(owner)) {
    GstObject* parent = gst_object_get_parent(owner);
    gst_object_unref(owner);
    owner = parent;
  }
  if (!owner)
    return false;
  const bool posted = gst_element_post_message(GST_ELEMENT(owner), gst_nvmessage_force_pipeline_eos(owner, true));
  gst_object_unref(owner);
  return posted;
}

} // namespace hm
