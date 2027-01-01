#pragma once

// A stand-in for the stitcher, for the tests of the watch of its turns (TurnedOutput.h) and of the sides
// that ask the watch: an element with the stitcher's two pads and the two properties the watch and the
// sources' side read of it, which hands its batches on or drops them; and frames that name their output
// as the stitcher's do. The two properties are kept as the stitcher's element keeps them (gstvideoprep.cpp):
// one rotation, which the typed property and an epoch both set; an epoch that is always answered, from
// that rotation with the authorization and the corners of the last epoch taken, so that an element which
// was given no epoch answers its typed rotation under no authorization; and a value that is no epoch is
// not taken. No stitcher and no GPU. Included once in a test's program.
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include <gst/gst.h>
#include <gstnvdsmeta.h>

#include <string>

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"

namespace turned_test {
using hm::application::amd::turned::Output;

// The stand-in stitcher: two pads, and what its two properties are answered from.
struct Stand {
  GstElement element;
  GstPad* sink;
  GstPad* src;
  // The rotation: the typed property's (`post-stitch-rotate-degrees`), and the last epoch's once one is
  // taken.
  gdouble degrees;
  // The authorization and the corners of the last epoch taken; none before one is.
  gchar* authorization;
  gchar* corners;
  // It keeps the epoch it has, as the stitcher does with a value it refuses.
  gboolean refuses;
  // It takes one epoch more and refuses the ones behind it.
  gboolean refuses_behind_one;
  // The epochs it was asked to take, the refused ones among them.
  guint asked;
  // It takes a batch and hands none on.
  gboolean drops;
};
struct StandClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(Stand, stand, GST_TYPE_ELEMENT)

inline GstStaticPadTemplate sink_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
inline GstStaticPadTemplate src_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

GstFlowReturn stand_chain(GstPad*, GstObject* parent, GstBuffer* buffer) {
  Stand* stand = reinterpret_cast<Stand*>(parent);
  if (stand->drops) {
    gst_buffer_unref(buffer);
    return GST_FLOW_OK;
  }
  return gst_pad_push(stand->src, buffer);
}
void stand_set(GObject* object, guint property, const GValue* value, GParamSpec*) {
  Stand* stand = reinterpret_cast<Stand*>(object);
  if (property == 2) {
    stand->degrees = g_value_get_double(value);
    return;
  }
  ++stand->asked;
  const gchar* text = g_value_get_string(value);
  const auto epoch = hm::stitching::parse_live_output_epoch(text ? text : "");
  if (stand->refuses || !epoch.ok())
    return;
  if (stand->refuses_behind_one) {
    stand->refuses_behind_one = FALSE;
    stand->refuses = TRUE;
  }
  stand->degrees = epoch->post_stitch_rotate_degrees;
  g_free(stand->authorization);
  stand->authorization = g_strdup(epoch->authorization_id.c_str());
  g_free(stand->corners);
  stand->corners = g_strdup(epoch->scoreboard_property_value.c_str());
}
void stand_get(GObject* object, guint property, GValue* value, GParamSpec*) {
  const Stand* stand = reinterpret_cast<Stand*>(object);
  if (property == 2) {
    g_value_set_double(value, stand->degrees);
    return;
  }
  g_value_set_string(
      value,
      hm::stitching::serialize_live_output_epoch(
          {stand->degrees, stand->authorization ? stand->authorization : "", stand->corners ? stand->corners : ""})
          .c_str());
}
void stand_finalize(GObject* object) {
  g_free(reinterpret_cast<Stand*>(object)->authorization);
  g_free(reinterpret_cast<Stand*>(object)->corners);
  G_OBJECT_CLASS(stand_parent_class)->finalize(object);
}
void stand_class_init(StandClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = stand_set;
  G_OBJECT_CLASS(klass)->get_property = stand_get;
  G_OBJECT_CLASS(klass)->finalize = stand_finalize;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_string(
          "stitched-output-epoch",
          "stitched-output-epoch",
          "the stitcher's epoch",
          nullptr,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      2,
      g_param_spec_double(
          "post-stitch-rotate-degrees",
          "post-stitch-rotate-degrees",
          "the launch's angle",
          -G_MAXDOUBLE,
          G_MAXDOUBLE,
          0,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
}
void stand_init(Stand* stand) {
  stand->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  gst_pad_set_chain_function(stand->sink, stand_chain);
  gst_element_add_pad(GST_ELEMENT(stand), stand->sink);
  stand->src = gst_pad_new_from_static_template(&src_template, "src");
  gst_element_add_pad(GST_ELEMENT(stand), stand->src);
}

// The outputs and the epochs of a test.
inline std::string OutputOf(double rotation) {
  const auto name = hm::stitching::stitched_output_generation_id("the test's alignment\n", rotation, 1920, 1080);
  return name.ok() ? *name : std::string();
}

inline std::string Epoch(double degrees, const std::string& authorization, const std::string& corners = {}) {
  return hm::stitching::serialize_live_output_epoch({degrees, authorization, corners});
}

// A buffer with a batch of `frames` frames, the first of which names `output`; with no output, none does.
inline GstBuffer* Frame(const Output* output, guint frames = 1) {
  GstBuffer* buffer = gst_buffer_new();
  NvDsBatchMeta* batch = nvds_create_batch_meta(frames);
  batch->max_frames_in_batch = frames;
  for (guint index = 0; index < frames; ++index) {
    NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->base_meta.batch_meta = batch;
    nvds_add_frame_meta_to_batch(batch, frame);
    if (output && index == 0)
      g_assert_true(
          hm::stitching::add_stitched_output_generation_meta(frame, output->generation, output->authorization));
  }
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  return buffer;
}

} // namespace turned_test
