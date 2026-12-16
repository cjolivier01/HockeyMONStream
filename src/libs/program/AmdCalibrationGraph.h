#pragma once

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/media/FrameFlip.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"

namespace hm::program {

enum class AmdCalibrationPass { kAlignment, kAlignmentWithAutoMask, kTimedMask };
struct AmdCalibrationGraphRequest {
  const std::filesystem::path& game;
  const YAML::Node& config;
  const AmdProgramSettings& amd;
  gpu::VaStereoVideo& reader;
  std::array<media::FrameFlip, 2> flips;
  AmdCalibrationPass pass;
  std::string invalidation_id, run_generation, mask_time;
  GstClockTime position, playback_start;
  std::function<bool()> cancelled;
};

// The caller reserves the saved backend generation and exports its invalidation
// ID before entry. Each pass takes a distinct nonempty run generation. The
// reader is positioned again for subsequent passes and for playback.
absl::Status RunAmdCalibrationGraph(const AmdCalibrationGraphRequest& request);
} // namespace hm::program
