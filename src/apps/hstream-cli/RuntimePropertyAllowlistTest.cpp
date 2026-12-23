#include "RuntimePropertyAllowlist.h"

#include <iostream>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
  }
  return condition;
}

} // namespace

int main() {
  using hm::pipeline::is_allowlisted_runtime_property;
  if (!expect(
          is_allowlisted_runtime_property("playcropper0", "shadow-lift"),
          "The production playcropper instance must accept live shadow lift") ||
      !expect(
          is_allowlisted_runtime_property("playcropper", "shadow-lift"),
          "The playcropper compatibility alias must accept live shadow lift") ||
      !expect(
          is_allowlisted_runtime_property("playcropper0", "shadow-lift-black-point"),
          "The production playcropper instance must accept live black-point lift") ||
      !expect(
          is_allowlisted_runtime_property("playcropper", "shadow-lift-black-point"),
          "The playcropper compatibility alias must accept live black-point lift") ||
      !expect(
          is_allowlisted_runtime_property("playcropper0", "exposure") &&
              is_allowlisted_runtime_property("playcropper", "exposure"),
          "Both playcropper names must accept live exposure") ||
      !expect(
          is_allowlisted_runtime_property("hmstitcher0", "shadow-lift") &&
              is_allowlisted_runtime_property("hmstitcher0", "shadow-lift-black-point") &&
              is_allowlisted_runtime_property("hmstitcher0", "exposure") &&
              is_allowlisted_runtime_property("hmstitcher0", "stitched-output-epoch"),
          "The stitcher must accept live grading controls and output authorization epochs") ||
      !expect(
          !is_allowlisted_runtime_property("hmstitcher0", "post-stitch-rotate-degrees"),
          "Raw stitch rotation must not bypass stitched-output epoch authorization") ||
      !expect(
          !is_allowlisted_runtime_property("hmstitcher0", "high-bit-depth"),
          "High-bit mode must remain restart-only") ||
      !expect(
          !is_allowlisted_runtime_property("hmstitcher0", "scoreboard-ungraded-polygon"),
          "The corners the stitcher leaves untoned follow the cropper's and are no command's to set") ||
      !expect(
          is_allowlisted_runtime_property("playcropper0", "fixed-edge-rotation-angle"),
          "Existing playcropper runtime controls must remain allowlisted") ||
      !expect(
          is_allowlisted_runtime_property("playcropper0", "scoreboard-perspective-polygon"),
          "Live geometry changes must be able to disable a stale scoreboard polygon") ||
      !expect(
          !is_allowlisted_runtime_property("playcropper0", "plugin-private-config"),
          "Unreviewed playcropper properties must remain blocked") ||
      !expect(
          !is_allowlisted_runtime_property("dsplaytracker0", "shadow-lift"),
          "Shadow lift must remain scoped to playcropper") ||
      !expect(
          !is_allowlisted_runtime_property("dsplaytracker0", "shadow-lift-black-point"),
          "Black-point lift must remain scoped to playcropper") ||
      !expect(
          !is_allowlisted_runtime_property("dsplaytracker0", "exposure"),
          "Exposure must remain scoped to playcropper") ||
      !expect(
          !is_allowlisted_runtime_property("untrusted-element", "shadow-lift"),
          "Unknown elements must remain blocked") ||
      !expect(
          is_allowlisted_runtime_property("dsplaytracker0", "draw"),
          "The play-tracker display-meta producer must be live-toggleable") ||
      !expect(
          is_allowlisted_runtime_property("program_gpu_preview_sink", "show-player-tracking") &&
              is_allowlisted_runtime_property("stitched_gpu_preview_sink", "show-play-tracking") &&
              is_allowlisted_runtime_property("hmstitcher_preview_sink", "show-rink-mask"),
          "GPU preview debug layers must be live-toggleable on both preview channels") ||
      !expect(
          !is_allowlisted_runtime_property("program_gpu_preview_sink", "rink-mask-file"),
          "Runtime commands must not replace the trusted game-scoped rink-mask path") ||
      !expect(
          is_allowlisted_runtime_property("playcropper0", "player-drawing-layers") &&
              is_allowlisted_runtime_property("program_gpu_preview_sink", "player-drawing-layers") &&
              is_allowlisted_runtime_property("stitched_gpu_preview_sink", "player-drawing-layers"),
          "Player drawing layers must be live-toggleable where they are drawn") ||
      !expect(
          !is_allowlisted_runtime_property("hmplayeranalytics0", "player-drawing-layers") &&
              !is_allowlisted_runtime_property("playcropper0", "player-overlay-layers"),
          "Only the live drawing key is runtime-settable, and not on the analytics element")) {
    return 1;
  }
  return 0;
}
