#include "../gstdsxvideoconvert.h"

#include <gst/video/video-info-dma.h>

namespace {
bool dma_features(const GstCapsFeatures* features) {
  return !gst_caps_features_is_any(features) && gst_caps_features_contains(features, "memory:DMABuf");
}

void copy_field(GstStructure* to, const GstStructure* from, const char* name) {
  if (const auto* value = gst_structure_get_value(from, name))
    gst_structure_set_value(to, name, value);
}

void copy_timing(GstStructure* to, const GstStructure* from) {
  for (const char* name : {"framerate", "pixel-aspect-ratio", "interlace-mode", "multiview-mode"})
    copy_field(to, from, name);
}

GstCaps* template_caps(GstDsxVideoConvert* self, const char* pad) {
  return gst_pad_template_get_caps(gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(self), pad));
}

GstCaps* decode_outputs(const GstStructure* input, const GstCaps* packed_template) {
  GstCaps* result = gst_caps_copy(packed_template);
  auto* out = gst_caps_get_structure(result, 0);
  copy_timing(out, input);
  copy_field(out, input, "width");
  copy_field(out, input, "height");
  gst_structure_set(out, "batch-size", G_TYPE_INT, 1, "num-surfaces-per-frame", G_TYPE_INT, 1, nullptr);
  const char* name = gst_structure_get_string(input, "colorimetry");
  if (name) {
    GstVideoColorimetry rgb{};
    if (!gst_video_colorimetry_from_string(&rgb, name)) {
      gst_caps_unref(result);
      return gst_caps_new_empty();
    }
    rgb.matrix = GST_VIDEO_COLOR_MATRIX_RGB;
    rgb.range = GST_VIDEO_COLOR_RANGE_0_255;
    gchar* value = gst_video_colorimetry_to_string(&rgb);
    gst_structure_set(out, "colorimetry", G_TYPE_STRING, value, nullptr);
    g_free(value);
  }
  return result;
}
} // namespace

bool dsx_is_dma_caps(const GstCaps* caps) {
  return gst_caps_get_size(caps) != 0 && dma_features(gst_caps_get_features(caps, 0));
}

GstCaps* dsx_hip_transform_caps(
    GstDsxVideoConvert* self,
    GstPadDirection direction,
    GstCaps* caps,
    GstCaps* filter,
    void (*output_fields)(GstStructure*, const GstDsxVideoConvert*)) {
  const bool forward = direction == GST_PAD_SINK;
  GstCaps* packed = template_caps(self, "src");
  GstCaps* permitted = forward ? template_caps(self, "sink") : gst_caps_ref(packed);
  GstCaps* candidates = gst_caps_intersect_full(caps, permitted, GST_CAPS_INTERSECT_FIRST);
  gst_caps_unref(permitted);
  GstCaps* result = gst_caps_new_empty();
  for (guint i = 0; i < gst_caps_get_size(candidates); ++i) {
    const auto* input = gst_caps_get_structure(candidates, i);
    GstCaps* derived;
    if (dma_features(gst_caps_get_features(candidates, i))) {
      derived = decode_outputs(input, packed);
    } else {
      derived = gst_caps_copy(packed);
      auto* out = gst_caps_get_structure(derived, 0);
      copy_timing(out, input);
      for (const char* field : {"format", "colorimetry", "chroma-site", "batch-size", "num-surfaces-per-frame"})
        copy_field(out, input, field);
      int batch = 1, surfaces = 1;
      gst_structure_get_int(input, "batch-size", &batch);
      gst_structure_get_int(input, "num-surfaces-per-frame", &surfaces);
      if (!forward && batch == 1 && surfaces == 1) {
        // A packed input may scale to the requested output size. A VA input
        // must already have that size and supplies its own YUV colorimetry.
        auto* decode = gst_caps_from_string(DSX_DECODE_CAPS);
        auto* dma = gst_caps_get_structure(decode, 0);
        copy_timing(dma, input);
        copy_field(dma, input, "width");
        copy_field(dma, input, "height");
        gst_structure_set(dma, "batch-size", G_TYPE_INT, 1, "num-surfaces-per-frame", G_TYPE_INT, 1, nullptr);
        gst_caps_append(derived, decode);
      }
    }
    if (forward) {
      g_mutex_lock(&self->lock);
      for (guint n = 0; n < gst_caps_get_size(derived); ++n)
        output_fields(gst_caps_get_structure(derived, n), self);
      g_mutex_unlock(&self->lock);
    }
    result = gst_caps_merge(result, derived);
  }
  gst_caps_unref(candidates);
  gst_caps_unref(packed);
  if (filter) {
    GstCaps* match = gst_caps_intersect_full(filter, result, GST_CAPS_INTERSECT_FIRST);
    gst_caps_unref(result);
    return match;
  }
  return result;
}

// Preserve the source precision when downstream accepts either packed depth.
GstCaps* dsx_fixate_decode_caps(const GstCaps* input, GstCaps* output) {
  const auto* source = gst_caps_get_structure(input, 0);
  const char* drm = gst_structure_get_string(source, "drm-format");
  GstCaps* wanted = gst_caps_from_string("video/x-raw(memory:NVMM)");
  gst_caps_set_simple(wanted, "format", G_TYPE_STRING, g_strcmp0(drm, "P010") == 0 ? "RGB10A2_LE" : "RGBA", nullptr);
  GstCaps* preferred = gst_caps_intersect_full(output, wanted, GST_CAPS_INTERSECT_FIRST);
  gst_caps_unref(wanted);
  if (gst_caps_is_empty(preferred)) {
    gst_caps_unref(preferred);
    return gst_caps_fixate(output);
  }
  gst_caps_unref(output);
  return gst_caps_fixate(preferred);
}

gboolean dsx_set_decode_caps(GstDsxVideoConvert* self, GstCaps* input, GstCaps* output) {
  auto decode = hm::gpu::VaDecodeConversion::FromCaps(input);
  if (!decode.ok()) {
    GST_ERROR_OBJECT(self, "%s", decode.status().ToString().c_str());
    return FALSE;
  }
  GstVideoInfoDmaDrm dma{};
  GstVideoInfo rgb{};
  if (!gst_video_info_dma_drm_from_caps(&dma, input) || !gst_video_info_from_caps(&rgb, output) ||
      !gst_caps_features_contains(gst_caps_get_features(output, 0), "memory:NVMM"))
    return FALSE;
  const auto color = decode->rgb_colorimetry();
  const GstStructure* fields = gst_caps_get_structure(output, 0);
  const char* output_color = gst_structure_get_string(fields, "colorimetry");
  GstVideoColorimetry tagged{};
  const auto format = GST_VIDEO_INFO_FORMAT(&rgb);
  if ((format != GST_VIDEO_FORMAT_RGBA && format != GST_VIDEO_FORMAT_RGB10A2_LE) || rgb.width != dma.vinfo.width ||
      rgb.height != dma.vinfo.height || !output_color || !gst_video_colorimetry_from_string(&tagged, output_color) ||
      !gst_video_colorimetry_is_equal(&color, &tagged))
    return FALSE;
  g_mutex_lock(&self->lock);
  self->input_info = dma.vinfo;
  self->output_info = rgb;
  self->input_nvmm = FALSE;
  self->output_nvmm = TRUE;
  self->batch_size = 1;
  gchar* error = nullptr;
  const bool valid = dsx_hip_validate_caps(self, fields, &error) && !self->source_crop.enabled() &&
      !self->destination_crop.enabled() && !self->flip_method && !self->contiguous_buffers && self->compute_hw <= 1 &&
      self->copy_hw <= 1 &&
      (self->interpolation_method == NvBufSurfTransformInter_Default ||
       self->interpolation_method == NvBufSurfTransformInter_Nearest ||
       self->interpolation_method == NvBufSurfTransformInter_Bilinear) &&
      self->backend->start(self->gpu_id, &error);
  if (valid) {
    self->backend->configure_decode(*decode);
    gst_caps_replace(&self->input_caps, input);
    gst_caps_replace(&self->output_caps, output);
  }
  g_mutex_unlock(&self->lock);
  if (!valid) {
    GST_ERROR_OBJECT(self, "cannot configure VA decode mode: %s", error ? error : "unsupported geometry or options");
    g_free(error);
    return FALSE;
  }
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), FALSE);
  return TRUE;
}
