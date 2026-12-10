#include "hstream/src/libs/program/VaOffscreenDisplay.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fcntl.h>
#include <gbm.h>
#include <gst/gl/egl/gstgldisplay_egl.h>
#include <gst/gl/gl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

namespace hm::program {
struct VaOffscreenDisplay::Impl {
  int fd = -1;
  gbm_device* gbm = nullptr;
  EGLDisplay egl = EGL_NO_DISPLAY;
  GstGLDisplayEGL* display = nullptr;
  GstContext* context = nullptr;
  ~Impl() {
    if (context)
      gst_context_unref(context);
    if (display)
      gst_object_unref(display);
    if (egl != EGL_NO_DISPLAY)
      eglTerminate(egl);
    if (gbm)
      gbm_device_destroy(gbm);
    if (fd >= 0)
      close(fd);
  }
};

VaOffscreenDisplay::VaOffscreenDisplay(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VaOffscreenDisplay::~VaOffscreenDisplay() = default;

absl::StatusOr<std::unique_ptr<VaOffscreenDisplay>> VaOffscreenDisplay::Create(
    const std::filesystem::path& render_node) {
  auto impl = std::make_unique<Impl>();
  impl->fd = open(render_node.c_str(), O_RDWR | O_CLOEXEC);
  if (impl->fd < 0)
    return absl::UnavailableError("Cannot open " + render_node.string() + ": " + std::strerror(errno));
  impl->gbm = gbm_create_device(impl->fd);
  if (!impl->gbm)
    return absl::UnavailableError("Cannot create a GBM device on " + render_node.string());
  impl->egl = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, impl->gbm, nullptr);
  EGLint major = 0, minor = 0;
  if (impl->egl == EGL_NO_DISPLAY || !eglInitialize(impl->egl, &major, &minor)) {
    impl->egl = EGL_NO_DISPLAY;
    return absl::UnavailableError("Cannot initialize EGL on " + render_node.string());
  }
  impl->display = gst_gl_display_egl_new_with_egl_display(impl->egl);
  if (!impl->display)
    return absl::InternalError("Cannot wrap the offscreen EGL display");
  impl->context = gst_context_new(GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
  gst_context_set_gl_display(impl->context, GST_GL_DISPLAY(impl->display));
  return std::unique_ptr<VaOffscreenDisplay>(new VaOffscreenDisplay(std::move(impl)));
}

GstContext* VaOffscreenDisplay::context() const {
  return impl_->context;
}
} // namespace hm::program
