#pragma once

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"

namespace hm::program {

enum class AmdCalibrationPass { kAlignment, kAlignmentWithAutoMask, kTimedMask };
struct AmdCalibrationGraphRequest {
  const ProgramLaunchConfig& launch;
  gpu::VaStereoVideo& reader;
  AmdCalibrationPass pass;
  std::string invalidation_id, run_generation, mask_time;
  // From the cached alignment reservation or the transaction that synchronized fresh sources.
  std::string camera_fingerprint;
  GstClockTime position, playback_start;
  std::function<bool()> cancelled;
  // Empty when this pass solves a new alignment. A pass using retained maps must load this generation.
  std::string expected_hugin_generation;
  // Set only on success to the artifact generation confirmed by this pass.
  std::string* validated_hugin_generation = nullptr;
  std::string* validated_mask_fingerprint = nullptr;
  // With this, a kAlignment pass captures and verifies the frozen selected
  // frames of the pending generation and solves nothing: the stitcher
  // publishes the retained inputs and the pass ends. Set only on success, to
  // the fingerprint of the selection whose frames were retained.
  std::string* materialized_selection = nullptr;
};

// The caller reserves the saved backend generation and exports its invalidation
// ID before entry. Each pass takes a distinct nonempty run generation. The
// reader is positioned again for subsequent passes and for playback.
absl::Status RunAmdCalibrationGraph(const AmdCalibrationGraphRequest& request);
} // namespace hm::program
