#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "yaml-cpp/yaml.h"

namespace hm::program {
struct ProgramCalibrationRequest {
  std::optional<std::string> reference_time, invalidation_id;
  // Effective canvas bound under which this launch loads the mapping generation.
  size_t max_output_width{0};
  // Kept only across the transition from calibration to its own playback.
  struct Restart {
    std::string camera_fingerprint, hugin_generation;
    // Program consumes the selected mask. Stitched playback can omit it.
    std::string mask_fingerprint;
  };
  std::optional<Restart> restart = std::nullopt;
};

// Compare against saved configuration, independently of launch overrides.
absl::Status ValidateProgramCalibrationSelection(const YAML::Node& saved, const ProgramCalibrationRequest& request);

// Re-read config under the config/rink lock while the caller still holds the
// Hugin artifact lock for its load snapshot. Publication cannot replace the
// loaded artifact generation between this check and payload loading.
absl::Status ValidateLockedProgramCalibration(
    const std::filesystem::path& game,
    const ProgramCalibrationRequest& request,
    const stitching::HuginProject::ArtifactLock& artifact_lock,
    const std::string& loaded_generation);
} // namespace hm::program
