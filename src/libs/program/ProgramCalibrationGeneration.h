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
// The desktop can invalidate just the mask while retaining the solved camera alignment.
bool HasPendingProgramMask(const YAML::Node& saved);
absl::StatusOr<ProgramCalibrationGeneration> ReserveProgramCalibration(
    ProgramLaunchConfig& launch,
    const std::optional<std::string>& expected_owner,
    bool force,
    uint64_t playback_start_ns,
    const std::optional<std::string>& requested_reference = std::nullopt);
// A cache hit can finish alignment without republishing maps or game YAML. Adopt
// only the maps the graph confirmed, while their generation and owner still match.
absl::Status CompleteProgramAlignment(
    const ProgramLaunchConfig& launch,
    const std::string& owner,
    const std::string& hugin_generation,
    const std::string& camera_fingerprint,
    bool omit_mask);
} // namespace hm::program
