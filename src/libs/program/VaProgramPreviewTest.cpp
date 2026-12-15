#include "hstream/src/libs/common/GlPreviewSampling.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/VaProgramOutput.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fcntl.h>
#include <gbm.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gl/egl/gstgldisplay_egl.h>
#include <gst/gl/gl.h>
#include <gst/gl/gstglfuncs.h>
#include <unistd.h>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << message << std::endl;
    std::abort();
  }
}
void Hip(hipError_t error) {
  Check(error == hipSuccess, hipGetErrorString(error));
}
void Inspect(GstGLContext* context, gpointer data) {
  auto* sample = static_cast<GstSample*>(data);
  Check(hm::preview::FilterGlPreview(context, sample), "GPU preview mipmap filtering failed");
  auto* memory = reinterpret_cast<GstGLMemory*>(gst_buffer_peek_memory(gst_sample_get_buffer(sample), 0));
  auto* gl = context->gl_vtable;
  Check(memory->tex_target == GST_GL_TEXTURE_TARGET_2D, "expected 2D preview texture");
  GLuint framebuffer{};
  gl->GenFramebuffers(1, &framebuffer);
  gl->BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  gl->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, memory->tex_id, 0);
  Check(gl->CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "preview framebuffer incomplete");
  // Four test-only bytes from a synthetic frame after actual GL upload/conversion.
  unsigned char pixel[4]{};
  gl->ReadPixels(
      GST_VIDEO_INFO_WIDTH(&memory->info) / 2,
      GST_VIDEO_INFO_HEIGHT(&memory->info) / 2,
      1,
      1,
      GL_RGBA,
      GL_UNSIGNED_BYTE,
      pixel);
  Check(gl->GetError() == GL_NO_ERROR, "preview GL read failed");
  Check(pixel[0] > 220 && pixel[1] < 20 && pixel[2] < 20, "GL preview color mismatch");
  std::cout << "VA/HIP Program preview rendered on " << gl->GetString(GL_RENDERER) << '\n';
  gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
  gl->DeleteFramebuffers(1, &framebuffer);
  gl->Finish();
}
} // namespace
static int Exercise(bool ten_bit, bool bounded, bool transpose) {
  Hip(hipSetDevice(0));
  char pci[32]{};
  Hip(hipDeviceGetPCIBusId(pci, sizeof(pci), 0));
  const std::string path = std::string("/dev/dri/by-path/pci-") + pci + "-render";
  const int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
  Check(fd >= 0, "missing HIP render node");
  auto* gbm = gbm_create_device(fd);
  Check(gbm, "GBM device failed");
  auto egl = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
  EGLint major, minor;
  Check(eglInitialize(egl, &major, &minor), "EGL initialization failed");
  auto* display = gst_gl_display_egl_new_with_egl_display(egl);
  Check(display, "GL display wrapper failed");
  auto* context = gst_context_new(GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
  gst_context_set_gl_display(context, GST_GL_DISPLAY(display));

  GstVideoInfo info{};
  Check(
      gst_video_info_set_format(&info, ten_bit ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, 128, 64),
      "video format");
  info.fps_n = 25;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "video colorimetry");
  auto created = hm::gpu::VaOutputPool::Create(0, info, 2);
  Check(created.ok(), created.status().ToString());
  auto pool = std::move(*created);
  auto* pipeline = gst_pipeline_new("va-preview-test");
  auto* input = gst_element_factory_make("appsrc", "input");
  auto* result = gst_element_factory_make("appsink", "result");
  auto* filter = gst_element_factory_make("capsfilter", "rgba");
  const unsigned width = transpose ? 64 : 128, height = transpose ? 128 : 64;
  const hm::preview::DesktopResolution limits{
      bounded ? width / 2 : width, bounded ? height / 2 : height, 1024 * 1024, 3};
  auto converted = hm::preview::CreateVaCameraPreviewConverter(limits, 128, 64, transpose);
  Check(converted.ok(), converted.status().ToString());
  auto* converter = *converted;
  // A reduced picture has the VA resizer, and no other does. Where the resizer has a scale method, which is
  // every driver's under GStreamer 1.24 and Intel's iHD driver's alone under 1.28, it is the one the limits
  // ask for.
  auto* resize = gst_bin_get_by_name(GST_BIN(converter), "resize");
  Check((resize != nullptr) == bounded, "only a reduced preview has the VA resizer");
  if (resize) {
    if (auto* method = g_object_class_find_property(G_OBJECT_GET_CLASS(resize), "scale-method")) {
      gint chosen = -1;
      g_object_get(resize, "scale-method", &chosen, nullptr);
      const auto* nick = g_enum_get_value(G_PARAM_SPEC_ENUM(method)->enum_class, chosen);
      Check(nick && std::string(nick->value_nick) == "hq", "the VA resizer must take the configured scale method");
    }
    gst_object_unref(resize);
  }
  auto* rgba = gst_caps_from_string("video/x-raw(memory:GLMemory),format=RGBA,texture-target=2D");
  g_object_set(filter, "caps", rgba, nullptr);
  gst_caps_unref(rgba);
  g_object_set(input, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(result, "sync", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), input, converter, filter, result, nullptr);
  Check(gst_element_link_many(input, converter, filter, result, nullptr), "GL pipeline link failed");
  gst_object_ref(input);
  gst_object_ref(result);
  gst_element_set_context(pipeline, context);
  gst_context_unref(context);
  pool->SetDisplayContext(pipeline);
  gst_app_src_set_caps(GST_APP_SRC(input), pool->caps());
  Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "GL pipeline startup failed");
  hipStream_t stream{};
  Hip(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking));
  // One 2x2 synthetic RGBA tile, uploaded only by this test.
  const uint8_t pixels[] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
  void* source{};
  Hip(hm::gpu::AllocateDeviceReady(&source, sizeof(pixels)));
  Hip(hipMemcpyAsync(source, pixels, sizeof(pixels), hipMemcpyHostToDevice, stream));
  auto acquired = pool->Acquire();
  Check(acquired.ok(), acquired.status().ToString());
  auto* buffer = *acquired;
  auto imported = hm::gpu::VaHipFrame::Import(buffer, stream, hm::gpu::VaHipFrame::Access::kWrite);
  Check(imported.ok(), imported.status().ToString());
  auto output = hm::playcropper::DescribeVaProgramOutput(**imported, info);
  Check(output.ok(), output.status().ToString());
  const hm::gpu::Image image{source, nullptr, 8, 0, 2, 2, hm::gpu::PixelFormat::kRgba8, 0, 0, 0, 0, 0, 0, 0};
  const hm::playcropper::FrameTransformGeometry t{hm::BBox(0, 0, 2, 2), hm::Point{0, 0}, hm::BBox(0, 0, 1, 1), 0};
  Hip(hm::playcropper::RenderProgramYuv(image, *output, t, 0, false, 0, stream));
  Check((*imported)->Complete().ok(), "HIP completion failed");
  imported->reset();
  GST_BUFFER_PTS(buffer) = 0;
  GST_BUFFER_DURATION(buffer) = GST_SECOND / 25;
  Check(gst_app_src_push_buffer(GST_APP_SRC(input), buffer) == GST_FLOW_OK, "GL input refused frame");
  Check(gst_app_src_end_of_stream(GST_APP_SRC(input)) == GST_FLOW_OK, "GL EOS refused");
  auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(result), 30 * GST_SECOND);
  Check(sample, "GL output missing");
  auto* memory = gst_buffer_peek_memory(gst_sample_get_buffer(sample), 0);
  Check(gst_is_gl_memory(memory), "preview unexpectedly returned system memory");
  auto* glmemory = reinterpret_cast<GstGLMemory*>(memory);
  Check(
      GST_VIDEO_INFO_WIDTH(&glmemory->info) == int(transpose ? limits.max_height : limits.max_width) &&
          GST_VIDEO_INFO_HEIGHT(&glmemory->info) == int(transpose ? limits.max_width : limits.max_height),
      "Camera desktop bounds were ignored");
  gst_gl_context_thread_add(glmemory->mem.context, Inspect, sample);
  gst_sample_unref(sample);
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_timed_pop_filtered(
      bus, 10 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  Check(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS, "GL output did not reach EOS");
  gst_message_unref(message);
  gst_object_unref(bus);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(input);
  gst_object_unref(result);
  gst_object_unref(pipeline);
  Hip(hm::gpu::FreeDeviceReady(source));
  Hip(hipStreamDestroy(stream));
  pool.reset();
  gst_object_unref(display);
  eglTerminate(egl);
  gbm_device_destroy(gbm);
  close(fd);
  return 0;
}

int main(int argc, char** argv) {
  const bool ten_bit = argc == 2 && std::string(argv[1]) == "--p010";
  // The qualifier is headless. Production desktop selects its own window.
  g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  g_setenv("GST_GL_API", "gles2", TRUE);
  gst_init(&argc, &argv);
  return hm::gpu::va_import_testing::UnderEachMode([&] {
    for (bool transpose : {false, true})
      for (bool bounded : {false, true})
        if (Exercise(ten_bit, bounded, transpose))
          return 1;
    return 0;
  });
}
