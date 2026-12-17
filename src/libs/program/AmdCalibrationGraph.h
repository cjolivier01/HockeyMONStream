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
  // Set only on success to the artifact generation confirmed by this pass.
  std::string* validated_hugin_generation = nullptr;
};

// The caller reserves the saved backend generation and exports its invalidation
// ID before entry. Each pass takes a distinct nonempty run generation. The
// reader is positioned again for subsequent passes and for playback.
absl::Status RunAmdCalibrationGraph(const AmdCalibrationGraphRequest& request);
} // namespace hm::program
