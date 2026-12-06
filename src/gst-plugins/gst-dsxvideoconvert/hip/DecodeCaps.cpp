#include "../gstdsxvideoconvert.h"

#include <gst/video/video-info-dma.h>

#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraOrientation.h"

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

// Whether caps that may still list several formats, or none, allow this one.
bool allows_format(const GstStructure* caps, const char* format) {
  const auto* formats = gst_structure_get_value(caps, "format");
  if (!formats)
    return true;
  GValue wanted = G_VALUE_INIT;
  g_value_init(&wanted, G_TYPE_STRING);
  g_value_set_string(&wanted, format);
  const bool possible = gst_value_intersect(nullptr, formats, &wanted);
  g_value_unset(&wanted);
  return possible;
}

bool allows_display_axes(const GstStructure* input, bool transpose) {
  const auto* transposed = gst_structure_get_value(input, hm::gpu::kDisplayTransposed);
  if (!transposed)
    return !transpose;
  GValue allowed = G_VALUE_INIT;
  g_value_init(&allowed, G_TYPE_BOOLEAN);
  g_value_set_boolean(&allowed, transpose);
  const bool possible = gst_value_intersect(nullptr, transposed, &allowed);
  g_value_unset(&allowed);
  return possible;
}

void copy_geometry(GstStructure* to, const GstStructure* from, bool transpose) {
  if (const auto* width = gst_structure_get_value(from, transpose ? "height" : "width"))
    gst_structure_set_value(to, "width", width);
  if (const auto* height = gst_structure_get_value(from, transpose ? "width" : "height"))
    gst_structure_set_value(to, "height", height);
  if (!transpose)
    return;
  // Once fixed, each pixel's displayed width/height is the reciprocal.
  // Leave an unfixed PAR unconstrained until the other end fixes its input.
  int n, d;
  if (gst_structure_get_fraction(from, "pixel-aspect-ratio", &n, &d) && n > 0 && d > 0)
    gst_structure_set(to, "pixel-aspect-ratio", GST_TYPE_FRACTION, d, n, nullptr);
  else
    gst_structure_remove_field(to, "pixel-aspect-ratio");
}

GstCaps* decode_outputs(const GstStructure* input, const GstCaps* packed_template, bool transpose) {
  GstCaps* result = gst_caps_copy(packed_template);
  auto* out = gst_caps_get_structure(result, 0);
  copy_timing(out, input);
  // Once the decoder negotiates, its input fixes size, precision and color.
  // A mux's downstream query can report another camera's caps at this point.
  if (const auto* drm = gst_structure_get_string(input, "drm-format"))
    gst_structure_set(out, "format", G_TYPE_STRING, g_str_equal(drm, "P010") ? "RGB10A2_LE" : "RGBA", nullptr);
  copy_geometry(out, input, transpose);
  gst_structure_set(out, "batch-size", G_TYPE_INT, 1, "num-surfaces-per-frame", G_TYPE_INT, 1, nullptr);
  const char* name = gst_structure_get_string(input, "colorimetry");
  if (name) {
    GstVideoColorimetry rgb{};
    if (!gst_video_colorimetry_from_string(&rgb, name) || !hm::valid_video_colorimetry(rgb) ||
        rgb.matrix == GST_VIDEO_COLOR_MATRIX_RGB) {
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
      derived = gst_caps_new_empty();
      for (const bool transpose : {false, true}) {
        if (allows_display_axes(input, transpose))
          derived = gst_caps_merge(derived, decode_outputs(input, packed, transpose));
      }
    } else {
      derived = gst_caps_copy(packed);
      auto* out = gst_caps_get_structure(derived, 0);
      copy_timing(out, input);
      for (const char* field : {"colorimetry", "chroma-site", "batch-size", "num-surfaces-per-frame"})
        copy_field(out, input, field);
      // Offer native precision first when the other pad has no preference.
      // Each side can also request an explicit packed depth conversion. A
      // blue-first ten-bit input has one output, RGBA. An output that is, or
      // may yet be, RGBA can come from that input too.
      const char* native_format = gst_structure_get_string(input, "format");
      if (forward && native_format && g_str_equal(native_format, "BGR10A2_LE")) {
        gst_structure_set(out, "format", G_TYPE_STRING, "RGBA", nullptr);
      } else {
        auto* blue_first = !forward && allows_format(input, "RGBA") ? gst_caps_copy(derived) : nullptr;
        if (native_format) {
          auto* changed = gst_caps_copy(derived);
          gst_structure_set(out, "format", G_TYPE_STRING, native_format, nullptr);
          gst_structure_set(
              gst_caps_get_structure(changed, 0),
              "format",
              G_TYPE_STRING,
              g_str_equal(native_format, "RGBA") ? "RGB10A2_LE" : "RGBA",
              nullptr);
          gst_caps_append(derived, changed);
        }
        if (blue_first) {
          gst_structure_set(gst_caps_get_structure(blue_first, 0), "format", G_TYPE_STRING, "BGR10A2_LE", nullptr);
          gst_caps_append(derived, blue_first);
        }
      }
      int batch = 1, surfaces = 1;
      gst_structure_get_int(input, "batch-size", &batch);
      gst_structure_get_int(input, "num-surfaces-per-frame", &surfaces);
      if (!forward && batch == 1 && surfaces == 1) {
        // A packed input may scale to the requested output size. A VA input
        // must already have that size and supplies its own YUV colorimetry.
        auto* decode = gst_caps_from_string(DSX_DECODE_CAPS);
        auto* dma = gst_caps_get_structure(decode, 0);
        copy_timing(dma, input);
        if (const auto* packed_format = gst_structure_get_string(input, "format"))
          gst_structure_set(
              dma, "drm-format", G_TYPE_STRING, g_str_equal(packed_format, "RGB10A2_LE") ? "P010" : "NV12", nullptr);
        gst_structure_set(dma, "batch-size", G_TYPE_INT, 1, "num-surfaces-per-frame", G_TYPE_INT, 1, nullptr);
        // A transposed camera can satisfy the same requested display caps
        // with the other coded geometry, including for a nonsquare PAR.
        auto* rotated = gst_caps_copy(decode);
        auto* rotated_fields = gst_caps_get_structure(rotated, 0);
        copy_geometry(dma, input, false);
        copy_geometry(rotated_fields, input, true);
        gst_structure_set(dma, hm::gpu::kDisplayTransposed, G_TYPE_BOOLEAN, FALSE, nullptr);
        gst_structure_set(rotated_fields, hm::gpu::kDisplayTransposed, G_TYPE_BOOLEAN, TRUE, nullptr);
        gst_caps_append(derived, decode);
        gst_caps_append(derived, rotated);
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
  const auto expected = GST_VIDEO_INFO_FORMAT(&dma.vinfo) == GST_VIDEO_FORMAT_P010_10LE ? GST_VIDEO_FORMAT_RGB10A2_LE
                                                                                        : GST_VIDEO_FORMAT_RGBA;
  if (GST_VIDEO_INFO_FORMAT(&rgb) != expected || rgb.width != decode->output_width() ||
      rgb.height != decode->output_height() ||
      rgb.par_n != (decode->transposed() ? dma.vinfo.par_d : dma.vinfo.par_n) ||
      rgb.par_d != (decode->transposed() ? dma.vinfo.par_n : dma.vinfo.par_d) || !output_color ||
      !gst_video_colorimetry_from_string(&tagged, output_color) || !gst_video_colorimetry_is_equal(&color, &tagged))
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
