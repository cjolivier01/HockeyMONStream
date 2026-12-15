#include "GlPreviewSampling.h"

#include <gst/gl/gstglfuncs.h>

namespace hm::preview {
absl::StatusOr<GstElement*> CreateVaCameraPreviewConverter(
    const DesktopResolution& limits,
    unsigned width,
    unsigned height,
    bool transpose) {
  const auto size = NativePreviewSize(limits, transpose ? height : width, transpose ? width : height, 2);
  if (!size.ok())
    return size.status();
  const unsigned output_width = transpose ? size->second : size->first;
  const unsigned output_height = transpose ? size->first : size->second;
  const bool resized = output_width != width || output_height != height;
  std::string graph;
  if (resized)
    graph = "vapostproc name=resize ! ";
  graph += "capsfilter caps=\"video/x-raw(memory:DMABuf),width=" + std::to_string(output_width) +
      ",height=" + std::to_string(output_height) + "\" ! glupload ! glcolorconvert";
  GError* error{};
  auto* result = gst_parse_bin_from_description(graph.c_str(), TRUE, &error);
  if (error || !result) {
    const auto status = absl::UnavailableError(error ? error->message : "Could not create VA camera converter");
    g_clear_error(&error);
    if (result)
      gst_object_unref(result);
    return status;
  }
  if (resized) {
    // The scale method is set where the element has one. GStreamer 1.24 gives the property to every driver's
    // element; 1.28 gives it to Intel's iHD driver's alone, and naming it in the description then fails the
    // whole converter.
    // Without it the driver resizes as it does by default.
    if (auto* resize = gst_bin_get_by_name(GST_BIN(result), "resize")) {
      if (g_object_class_find_property(G_OBJECT_GET_CLASS(resize), "scale-method"))
        gst_util_set_object_arg(G_OBJECT(resize), "scale-method", limits.interpolation == 0 ? "fast" : "hq");
      gst_object_unref(resize);
    }
  }
  return result;
}

bool FilterGlPreview(GstGLContext* context, GstSample* sample) {
  auto* buffer = sample ? gst_sample_get_buffer(sample) : nullptr;
  if (!context || !buffer || gst_buffer_n_memory(buffer) != 1) {
    g_printerr("GL preview expected one texture, got %u\n", buffer ? gst_buffer_n_memory(buffer) : 0);
    return false;
  }
  auto* memory = gst_buffer_peek_memory(buffer, 0);
  if (!gst_is_gl_memory(memory))
    return false;
  auto* image = reinterpret_cast<GstGLMemory*>(memory);
  if (gst_gl_memory_get_texture_target(image) != GST_GL_TEXTURE_TARGET_2D)
    return false;
  auto* gl = context->gl_vtable;
  // Attribute errors to this operation, not an earlier window expose/clear.
  for (int i = 0; i < 16 && gl->GetError() != GL_NO_ERROR; ++i) {
  }
  GLint previous = 0;
  gl->GetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
  gl->BindTexture(GL_TEXTURE_2D, gst_gl_memory_get_texture_id(image));
  gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  gl->GenerateMipmap(GL_TEXTURE_2D);
  gl->BindTexture(GL_TEXTURE_2D, previous);
  const auto error = gl->GetError();
  if (error != GL_NO_ERROR)
    g_printerr("GL preview mipmap error: 0x%x\n", error);
  return error == GL_NO_ERROR;
}
} // namespace hm::preview
