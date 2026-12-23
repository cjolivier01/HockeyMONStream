#pragma once

#include <functional>

#include "AmdPipelineOptions.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"

namespace hm::program {

struct AmdPlayerFrameScanRequest {
  // A launch with `player_scan_output`.
  const AmdPipelineOptions& args;
  // Resolved for Program, with the detector: the scan reads a completed
  // baseline and its rink mask, and calibrates nothing.
  const ProgramLaunchConfig& launch;
  gpu::VaStereoVideo& reader;
  // Where a scan that names no reference starts: the launch's start time, or
  // the configuration's Playback start.
  GstClockTime start;
  // An interrupt, a termination or the game owner's stop.
  std::function<bool()> cancelled;
};

// The player frame scan of Stitching Experiments on the AMD graph: samples
// the stitched recording through the detector and the saved rink mask, scores
// what the mask keeps with the scan both applications share, and writes its
// frame-selection report. A scan that names a reference runs to the
// recording's end and wraps to Playback start, as two passes. A scan that was
// stopped returns Cancelled and writes no report.
absl::Status RunAmdPlayerFrameScan(const AmdPlayerFrameScanRequest& request);

} // namespace hm::program
