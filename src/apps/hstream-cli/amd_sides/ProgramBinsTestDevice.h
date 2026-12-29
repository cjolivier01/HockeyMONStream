#pragma once

// What the hardware tests of Program's bins share (ProgramBinsGraphTest.cpp, ModelPreparationGraphTest.cpp):
// the small model a detector is compiled from, the inference file that names it, the panorama on the
// device whose four fields make that model find one detection, and what a call says on stderr. A header
// of the tests alone, beside ProgramBinsTestGraph.h, which needs no device.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <gst/gst.h>
#include <nvbufsurface.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "hstream/src/libs/gpu/Runtime.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"
#include "yaml-cpp/yaml.h"

namespace bins_test {

// What `call` writes to stderr while it runs.
inline std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(STDERR_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  call();
  std::fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// A stand-in for GStreamer's VA plugin, in a registry that holds none: a plugin of that name that counts as
// loaded. The launch's maker requires the VA plugin before it asks the model cache (PreparedDetector.h,
// RequireVaPlugin; unit 25b). These tests make no VA element and scan no plugin, so the requirement is met
// by this; that the plugin itself brings what the AMD launcher has loaded when it asks the cache is held
// where both programs are launched, by the harness's Program cases. False where it could not be registered.
inline bool RegisterVaPluginStandIn() {
  return gst_plugin_register_static(
      GST_VERSION_MAJOR,
      GST_VERSION_MINOR,
      "va",
      "A stand-in for the VA plugin",
      [](GstPlugin*) -> gboolean { return TRUE; },
      "1.0",
      "LGPL",
      "hstream",
      "hstream",
      "https://github.com/cjolivier01/HockeyMONStream");
}

// An ONNX Reshape from float[1,3,2,2] to float[1,2,6]: the detector's own test's model.
inline constexpr char kModel[] =
    "\x08\x09\x3a\x7b\x0a\x1f\x0a\x05\x69\x6e\x70\x75\x74\x0a\x05\x73\x68\x61\x70\x65\x12\x06\x6f\x75"
    "\x74\x70\x75\x74\x22\x07\x52\x65\x73\x68\x61\x70\x65\x12\x07\x72\x65\x73\x68\x61\x70\x65\x2a\x10"
    "\x08\x03\x10\x07\x3a\x03\x01\x02\x06\x42\x05\x73\x68\x61\x70\x65\x5a\x1f\x0a\x05\x69\x6e\x70\x75"
    "\x74\x12\x16\x0a\x14\x08\x01\x12\x10\x0a\x02\x08\x01\x0a\x02\x08\x03\x0a\x02\x08\x02\x0a\x02\x08"
    "\x02\x62\x1c\x0a\x06\x6f\x75\x74\x70\x75\x74\x12\x12\x0a\x10\x08\x01\x12\x0c\x0a\x02\x08\x01\x0a"
    "\x02\x08\x02\x0a\x02\x08\x06\x42\x04\x0a\x00\x10\x11";

// Writes the model and an inference file that names it into `directory`: the settings of the FP16
// inference file `shipped` over the test's model, so that nothing is fetched, at full precision as the
// detector's own test runs the model. The file's own interval is 0 and its component 1. Returns the
// inference file.
inline std::filesystem::path WriteDetectorFiles(const std::filesystem::path& directory, const char* shipped) {
  const std::filesystem::path model = directory / "reshape.onnx";
  std::ofstream(model, std::ios::binary).write(kModel, sizeof(kModel) - 1);
  YAML::Node settings = YAML::LoadFile(shipped);
  settings.remove("pretrained-assets");
  settings["property"].remove("labelfile-path");
  settings["property"]["onnx-file"] = model.string();
  settings["property"]["network-mode"] = 0;
  const std::filesystem::path inference = directory / "detector.yaml";
  std::ofstream(inference) << settings << "\n";
  return inference;
}

// The panorama on the device: four fields of 32 by 32. The model reads one pixel of each, and its twelve
// values, red then green then blue, are two predictions of a left, a top, a right, a bottom, a score and
// a class, in pixels of its own input of 2 by 2:
//   the first:  left 0 (red, first field), top 0 (red, second), right 1 (red, third), bottom 1 (red,
//               fourth), score 254/255 (green, first), class 0 (green, second): the panorama's first quarter;
//   the second: its score is the blue of the third field, 0: none.
struct Panorama {
  NvBufSurface* surface = nullptr;
  bool Create() {
    NvBufSurfaceCreateParams params{};
    params.width = kWidth;
    params.height = kHeight;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    params.layout = NVBUF_LAYOUT_PITCH;
    if (NvBufSurfaceCreate(&surface, 1, &params) != 0)
      return false;
    surface->numFilled = 1;
    const auto& plane = surface->surfaceList[0];
    std::vector<uint8_t> pixels(plane.dataSize, 0);
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x) {
        uint8_t* pixel = pixels.data() + size_t(y) * plane.pitch + size_t(x) * 4;
        const bool lower = y >= kHeight / 2, right = x >= kWidth / 2;
        pixel[0] = lower ? 255 : 0;
        pixel[1] = !lower && !right ? 254 : 0;
        pixel[2] = 0;
        pixel[3] = 255;
      }
    return hipMemcpy(plane.dataPtr, pixels.data(), pixels.size(), hipMemcpyHostToDevice) == hipSuccess &&
        hipDeviceSynchronize() == hipSuccess;
  }
  ~Panorama() {
    if (surface)
      NvBufSurfaceDestroy(surface);
  }
  // A buffer of one frame of the game over this panorama.
  GstBuffer* Frame(const Game& game, unsigned number) const {
    GstBuffer* buffer = gst_buffer_new_wrapped_full(
        GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), nullptr, nullptr);
    AddFrame(game, number, buffer);
    return buffer;
  }
};

} // namespace bins_test
