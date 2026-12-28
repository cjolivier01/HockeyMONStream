#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// What the start-up's AMD side found of the process it prepared, kept for the rest of the launch. The
// start-up writes it, on the main thread, each time it is called; nothing else writes it. A cleanup, which
// selects no runtime, leaves it empty.
// docs/gpu-backend-one-application-plan.md, units 23 and 28.
namespace hm::application::amd {
struct StartUpRecord {
  // Why a private runtime was not selected (gpu/AmdRuntime.h), for the log.
  std::vector<std::string> runtime_notes;
  // What was done about a VA driver that a session named for another vendor's GPU, for the log. No value
  // where the environment was left alone.
  std::optional<std::string> va_driver;
  // The private VA plugin the runtime's selection chose. A launch that starts GStreamer has to find the VA
  // plugin loaded from this file (hm::gpu::RequireAmdGstPlugin). Empty where no private runtime is selected.
  std::filesystem::path va_plugin;
  // The launch draws a preview: the start-up opened a line with a render sink, and selected for it, before
  // GStreamer starts, what the AMD launcher selects for a preview: EGL, and GStreamer's window system where
  // the launch names a window or draws into none (unit 28). The preview's side answers the application by
  // it (hm::gpu_preview::renderer_available): no other launch has a renderer prepared.
  bool draws = false;
};

// The record of the last start-up of this process.
const StartUpRecord& StartUpKept();

// Says the record's notes and the driver's line on stderr, for the launch's log, in the AMD launcher's
// words. Called once diagnostics have started: by the side that prepares the process for its display, which
// is the first the application asks after them, and by a cleanup, which starts its own.
void SayStartUpRecord();
} // namespace hm::application::amd
