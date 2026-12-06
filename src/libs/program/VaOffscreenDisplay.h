#pragma once

#include <gst/gst.h>

#include <filesystem>
#include <memory>

#include "absl/status/statusor.h"

namespace hm::program {
// A GL display on a GPU's render node that draws into no window: a GBM
// device, its EGL display, and the GStreamer context that hands the display
// to a pipeline. It lets a Program preview run, and be qualified, on a host
// with no accelerated X11 display. The preview's sink still imports each VA
// surface and draws it; nothing is shown and nothing is read back.
//
// The process must select the surfaceless GL window before GStreamer starts:
// GST_GL_WINDOW=surfaceless, with the EGL platform and the GLES2 API. The
// owner must outlive every pipeline given its context.
class VaOffscreenDisplay {
 public:
  static absl::StatusOr<std::unique_ptr<VaOffscreenDisplay>> Create(const std::filesystem::path& render_node);
  ~VaOffscreenDisplay();
  VaOffscreenDisplay(const VaOffscreenDisplay&) = delete;
  VaOffscreenDisplay& operator=(const VaOffscreenDisplay&) = delete;

  GstContext* context() const;

 private:
  struct Impl;
  explicit VaOffscreenDisplay(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
