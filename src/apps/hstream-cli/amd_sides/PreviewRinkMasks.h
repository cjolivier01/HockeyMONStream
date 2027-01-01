#pragma once

#include <functional>
#include <string>

#include "absl/status/status.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"

// The Rink layer's masks of a run whose stitched output can be turned while it plays.
//
// The layer tints the ice with the saved field mask of one stitched output, and an output of the preview
// tints only the frames of the output its mask was read for (PreviewChannel.h, PreviewRinkMask). A launch's
// reader reads that mask once, for the output the launch plays (PreviewOutputs.h, ReadsPreviewRinkMask). A
// rotation during Play gives the stitcher another output: its frames name another generation, or the same
// one under another authorization, the game's saved mask is replaced by the turned output's when the
// stitcher's worker publishes it, and the layer would tint nothing from then on.
//
// This is that reader by the output the run is on: the mask is read once for each output, when the layer
// asks for it while that output plays, by the launch's own reader (the same bounds, the same check against
// the panorama's size, the same record of a mask that cannot be read), and the answer names the output it
// was read for. While a turn is pending nothing is read: the saved mask is about to be replaced, and the
// stitcher's worker can hold the calibration's locks for as long as the next mask takes. The layer then
// keeps the mask it has, which is of the output the run is leaving, and takes the turned output's when it
// asks again once that output plays.
// docs/gpu-backend-one-application-plan.md, unit 30c.
namespace hm::application::amd {

// The stitched output a run is on, as the watch at its stitcher says it (TurnedOutput.h).
struct PlayedOutput {
  // The output of the last frame that left the stitcher, as the frame names it. Empty before a frame has
  // left: the run is then on the output its launch names.
  std::string generation, authorization;
  // The stitcher was given another output, and no frame of it has left yet.
  bool pending = false;
};

// Where the Rink layer's masks are read from.
struct PreviewRinkMasksSource {
  // The launch's own source (PreviewOutputs.h): the game, the output the launch plays, the calibration it
  // runs under, the panorama's size, the channels that draw the mask and where their records go. Its `visit`
  // is not asked: the one below is.
  PreviewRinkMaskSource launch;
  // The output the run is on. None: the launch's, for as long as the run plays.
  std::function<PlayedOutput()> played;
  // Runs a reader against the game's current mask for the output `generation`, under the calibration's
  // locks. None: the stitching library's (stitching::visit_current_field_mask). A test hands its own.
  std::function<absl::Status(
      const std::string& generation,
      const std::function<absl::Status(const std::string& mask_path)>& reader)>
      visit;
};

// The masks of a launch's Rink layer, for its channels (PreviewChannelParts::rink_mask): at each call the
// mask of the output the run is on, read at the first call for that output, on the thread that asks, and
// the same answer for that output from then on, a mask that could not be read included. `played` is asked
// at each call, with no lock of this reader's held. An output that is not the launch's is checked against
// the panorama's size its own name holds, where the name reads.
std::function<PreviewRinkMask()> ReadsPreviewRinkMasks(PreviewRinkMasksSource source);

// The output the run of the application's preview is on, as the run's watch at its stitcher says it
// (TurnedOutput.h); the launch's, before a frame has left the stitcher and in a run without a watch.
PlayedOutput PlayedOutputOfTheRun();

// The stitched output the run is on has changed: the channels of the application's preview that draw the
// Rink layer follow it (PreviewChannel.h, FollowPreviewChannelOutput). Said by the run's watch on the
// stitcher's worker, at the first frame of another output; nothing where the application has no preview.
// The preview's side has it (Preview.cpp).
void PreviewOutputTurned();

} // namespace hm::application::amd
