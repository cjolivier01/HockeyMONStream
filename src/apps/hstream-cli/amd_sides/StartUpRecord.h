#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// What the start-up's AMD side found of the process it prepared, kept for the rest of the launch. The
// start-up writes it, on the main thread, each time it is called; nothing else writes it. A cleanup, which
// selects no runtime, leaves it empty.
// docs/gpu-backend-one-application-plan.md, units 23, 28, 30d, 31h and 31i.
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
  // The launch asks for its scoreboard's corners at its first picture: the start-up opened a Program line
  // whose board is drawn or read at corners nobody has chosen, as the line leaves them, with an operator to
  // ask (ScoreboardLaunch.h, unit 30d). The sources' side tells the selection's watch where it makes a
  // pipeline with a cropper (SelectionWatch.h).
  bool asks_at_first_picture = false;
  // The launch's scoreboard is the board's own camera: the start-up opened a Program line with a recorded
  // camera in use (ScoreboardCameraLaunch.h, unit 31i). The sources' side reads it where it makes a
  // pipeline's sources: the cropper of such a launch ends its own stream where its camera is cancelled, which
  // a stop does, and the pairs it then takes and does not hand on are counted for the source
  // (CropperPairs.h). No other launch is given that count.
  bool scoreboard_camera = false;
  // The line a launch under the AMD launcher's runner variable says (unit 31h, LaunchForms.h): the variable
  // chooses between the launcher's two Program graphs and chooses nothing here. No value where it is not
  // set, or the launch did not go on.
  std::optional<std::string> runner;
  // What the question of a configuration root the environment names cost (unit 31h, LaunchForms.h,
  // ConfigurationRootAsked): the directories it opened and the entries it read in them. No value where
  // the variable names no root, or the line is no playback's, so that nothing was asked; nought and nought
  // where the root is the program's own directory.
  struct RootAsked {
    size_t directories = 0;
    size_t entries = 0;
  };
  std::optional<RootAsked> root_asked;
};

// The record of the last start-up of this process.
const StartUpRecord& StartUpKept();

// Says the record's notes and the driver's line on stderr, for the launch's log, in the AMD launcher's
// words. Called once diagnostics have started: by the side that prepares the process for its display, which
// is the first the application asks after them, and by a cleanup, which starts its own.
void SayStartUpRecord();
} // namespace hm::application::amd
