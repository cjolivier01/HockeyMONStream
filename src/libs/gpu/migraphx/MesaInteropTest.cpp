#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <gbm.h>
#include <migraphx/migraphx.hpp>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include "hstream/src/libs/gpu/Runtime.h"
void check(bool ok) {
  if (!ok) {
    fprintf(stderr, "MIGraphX/VA/EGL/GL coexistence check failed: %x\n", eglGetError());
    exit(1);
  }
}
// A dynamic parameter prevents the square from being constant folded. The
// four synthetic values cross the host boundary only to check the result.
class Model {
 public:
  Model() {
    auto module = program_.get_main_module();
    const auto input = module.add_parameter("input", shape_);
    module.add_return({module.add_instruction(migraphx::operation("mul"), {input, input})});
    migraphx::compile_options options;
    options.set_offload_copy(true);
    program_.compile(migraphx::target("gpu"), options);
  }

  void Run(float x) {
    std::array<float, 4> input{x, -2.f, .5f, 3.f};
    migraphx::program_parameters params;
    params.add("input", migraphx::argument(shape_, input.data()));
    const auto result = program_.eval(params);
    check(result.size() == 1 && result[0].get_shape().bytes() == sizeof(input));
    const auto* values = reinterpret_cast<const float*>(result[0].data());
    for (size_t i = 0; i < input.size(); ++i)
      check(values[i] == input[i] * input[i]);
  }

 private:
  migraphx::shape shape_{migraphx_shape_float_type, {4}};
  migraphx::program program_;
};

GLuint Shader(GLenum kind, const char* source) {
  const GLuint shader = glCreateShader(kind);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint compiled = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
  check(compiled == GL_TRUE);
  return shader;
}

int main(int argc, char**) {
  // Each order must exercise the Mesa compiler even after an earlier test run.
  check(setenv("MESA_SHADER_CACHE_DISABLE", "true", 1) == 0);
  std::optional<Model> model;
  if (argc == 1)
    model.emplace().Run(2.f);
  int device;
  char pci[32]{};
  check(hipGetDevice(&device) == hipSuccess);
  check(hipDeviceGetPCIBusId(pci, sizeof(pci), device) == hipSuccess);
  const std::string path = std::string("/dev/dri/by-path/pci-") + pci + "-render";
  int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
  check(fd >= 0);
  auto va = vaGetDisplayDRM(fd);
  int va_major, va_minor;
  check(va && vaInitialize(va, &va_major, &va_minor) == VA_STATUS_SUCCESS);
  auto* gbm = gbm_create_device(fd);
  check(gbm);
  auto display = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
  EGLint major, minor, count;
  check(eglInitialize(display, &major, &minor));
  check(eglBindAPI(EGL_OPENGL_ES_API));
  EGLint attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
  EGLConfig config;
  check(eglChooseConfig(display, attrs, &config, 1, &count) && count);
  EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs);
  check(context != EGL_NO_CONTEXT);
  check(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
  GLuint framebuffer, texture;
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  const auto vertex = Shader(GL_VERTEX_SHADER, "attribute vec2 pos;void main(){gl_Position=vec4(pos,0.,1.);}");
  const auto fragment =
      Shader(GL_FRAGMENT_SHADER, "precision mediump float;uniform vec4 color;void main(){gl_FragColor=color;}");
  const auto shader = glCreateProgram();
  glAttachShader(shader, vertex);
  glAttachShader(shader, fragment);
  glBindAttribLocation(shader, 0, "pos");
  glLinkProgram(shader);
  GLint linked = GL_FALSE;
  glGetProgramiv(shader, GL_LINK_STATUS, &linked);
  check(linked == GL_TRUE);
  glUseProgram(shader);
  const GLint color = glGetUniformLocation(shader, "color");
  check(color >= 0);
  constexpr GLfloat triangle[] = {-1.f, -1.f, 3.f, -1.f, -1.f, 3.f};
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, triangle);
  glEnableVertexAttribArray(0);
  glViewport(0, 0, 16, 16);
  // Render once before and once after the model executes with EGL current.
  for (const GLubyte red : {63, 191}) {
    glUniform4f(color, red / 255.f, .5f, .75f, 1.f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLubyte pixel[4]{};
    glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    check(glGetError() == GL_NO_ERROR);
    check(
        abs(int(pixel[0]) - red) <= 1 && pixel[1] >= 127 && pixel[1] <= 128 && pixel[2] >= 191 && pixel[2] <= 192 &&
        pixel[3] == 255);
    if (!model)
      model.emplace();
    model->Run(red);
  }
  printf("MIGraphX inference and %s shader draws passed\n", glGetString(GL_RENDERER));
  glDeleteProgram(shader);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  glDeleteTextures(1, &texture);
  glDeleteFramebuffers(1, &framebuffer);
  eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(display, context);
  eglTerminate(display);
  gbm_device_destroy(gbm);
  check(vaTerminate(va) == VA_STATUS_SUCCESS);
  close(fd);
}
