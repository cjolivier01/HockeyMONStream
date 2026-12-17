#pragma once

#include <map>

#include "hstream/src/libs/program/StreamingProgram.h"

namespace hm::program {

struct AmdStitchedPlaybackRequest {
  const ProgramLaunchConfig& launch;
  gpu::VaStereoVideo& reader;
  ProgramCalibrationRequest calibration;
  GstClockTime start;
  std::optional<GstClockTime> limit, clip_end;
  bool render, realtime, low_memory;
  uintptr_t window;
  std::map<std::string, uintptr_t> windows;
  std::string active;
  std::optional<double> scale;
  GstContext* gl_context;
  std::function<bool()> abort, drain;
  std::function<void()> stop, poll_owner;
  std::function<void(const StreamingProgress&)> progress;
  std::function<void()> reset_rates;
  std::function<bool(std::string_view, std::string_view)> runtime_property;
};

// Play the completed calibration's panorama on the synchronized pair clock.
// With desktop windows the same run owns the Stitched and source channels.
absl::StatusOr<StreamingProgramResult> RunAmdStitchedPlayback(const AmdStitchedPlaybackRequest& request);
} // namespace hm::program
