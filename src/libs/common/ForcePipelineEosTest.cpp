#include "hstream/src/libs/common/ForcePipelineEos.h"

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* nested = gst_bin_new(nullptr);
  GstElement* child = gst_bin_new(nullptr);
  g_assert_false(hm::post_force_pipeline_eos(child));
  g_assert_true(gst_bin_add(GST_BIN(nested), child));
  g_assert_true(gst_bin_add(GST_BIN(pipeline), nested));
  GstBus* bus = gst_element_get_bus(pipeline);
  g_assert_true(hm::post_force_pipeline_eos(child));
  GstMessage* message = gst_bus_pop(bus);
  g_assert_nonnull(message);
  g_assert_true(GST_MESSAGE_SRC(message) == GST_OBJECT(pipeline));
  g_assert_true(GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT);
  g_assert_true(gst_message_has_name(message, "force-pipeline-eos"));
  g_assert_true(hm::gst_message_is_force_pipeline_eos(message));
  bool requested = false;
  g_assert_true(hm::gst_message_parse_force_pipeline_eos(message, &requested));
  g_assert_true(requested);
  gst_message_unref(message);

  message = hm::gst_nvmessage_force_pipeline_eos(GST_OBJECT(nested), false);
  requested = true;
  g_assert_true(hm::gst_message_parse_force_pipeline_eos(message, &requested));
  g_assert_false(requested);
  gst_message_unref(message);

  message = gst_message_new_application(GST_OBJECT(nested), gst_structure_new_empty("force-pipeline-eos"));
  g_assert_false(hm::gst_message_is_force_pipeline_eos(message));
  gst_message_unref(message);
  message = gst_message_new_element(
      GST_OBJECT(nested), gst_structure_new("force-pipeline-eos", "force_eos", G_TYPE_INT, 1, nullptr));
  requested = true;
  g_assert_false(hm::gst_message_parse_force_pipeline_eos(message, &requested));
  g_assert_false(requested);
  gst_message_unref(message);
  gst_bus_set_flushing(bus, TRUE);
  g_assert_false(hm::post_force_pipeline_eos(child));
  gst_object_unref(bus);
  gst_object_unref(pipeline);
}
