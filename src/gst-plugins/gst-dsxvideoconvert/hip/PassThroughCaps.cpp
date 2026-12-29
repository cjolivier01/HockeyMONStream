#include "PassThroughCaps.h"

bool dsx_hip_same_picture(const GstCaps* input, const GstCaps* output) {
  if (!input || !output)
    return false;
  if (gst_caps_is_equal(input, output))
    return true;
  // Only one picture's caps have fields to name: a list or a range is no picture yet.
  if (!gst_caps_is_fixed(input) || !gst_caps_is_fixed(output))
    return false;
  GstCaps* named = gst_caps_copy(input);
  GstStructure* fields = gst_caps_get_structure(named, 0);
  if (!gst_structure_has_field(fields, "interlace-mode"))
    gst_structure_set(fields, "interlace-mode", G_TYPE_STRING, "progressive", nullptr);
  if (!gst_structure_has_field(fields, "block-linear"))
    gst_structure_set(fields, "block-linear", G_TYPE_BOOLEAN, FALSE, nullptr);
  const bool same = gst_caps_is_equal(named, output);
  gst_caps_unref(named);
  return same;
}

GstCaps* dsx_hip_read_as(GstCaps* input, GstCaps* output) {
  return dsx_hip_same_picture(input, output) && !gst_caps_is_equal(input, output) ? output : input;
}
