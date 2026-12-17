#pragma once

#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

namespace hm::program {
// Reserves the worker's effective choices under the game and artifact locks.
// A completed alignment can still own a pending rink mask. Keep its generation
// and inputs so the next pass can resume at the mask.
struct ProgramCalibrationGeneration {
  std::string owner;
  bool alignment_complete;
  stitching::StitchingCalibrationCleanup cleanup;
};
absl::StatusOr<ProgramCalibrationGeneration> ReserveProgramCalibration(
    ProgramLaunchConfig& launch,
    const std::optional<std::string>& expected_owner,
    bool force,
    uint64_t playback_start_ns);
} // namespace hm::program
