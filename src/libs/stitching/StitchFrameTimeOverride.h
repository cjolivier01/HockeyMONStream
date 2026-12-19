#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::stitching {
absl::StatusOr<int64_t> private_stitch_frame_time(const YAML::Node& config);
absl::StatusOr<std::optional<std::string>> checked_stitch_frame_reference(
    const YAML::Node& game,
    const std::optional<YAML::Node>& requested = std::nullopt);
// Compare an explicit launch request to retained scan inputs, preserving a saved preference's spelling.
absl::StatusOr<std::optional<std::string>> checked_selected_frame_reference(
    const YAML::Node& game,
    const std::optional<std::string>& bound,
    const YAML::Node& requested);
// Generic launch overrides must agree with the pending solve, including before its worker reserves a capture.
absl::Status ValidateStitchingCleanupReference(
    const YAML::Node& game,
    const YAML::Node& lower,
    const std::optional<YAML::Node>& requested);
// A cleanup retry must keep the playback start that selected its reserved input frames.
absl::Status ValidateStitchingCleanupPlaybackStart(const YAML::Node& game, uint64_t playback_start_ns);
// Check the reconciled candidate before a standalone cleanup publishes a reference edit or removes artifacts.
absl::StatusOr<std::string> ResolveStitchingCleanupOwner(
    const YAML::Node& game,
    std::string expected_owner,
    bool active_stitcher);
// The limit a pending solve's stamp records, which a launch that resumes the solve wants there.
absl::StatusOr<size_t> persisted_stitching_control_points(const YAML::Node& config);
// The same as a cleanup reads it: the stamp's, or for an older capture the game's canonical key.
absl::StatusOr<size_t> recorded_stitching_control_points(const YAML::Node& config);
// A launch compares a pending solve's sampling with the worker environment and publishes it there.
absl::Status enforce_stitching_control_points_environment(size_t control_points);
absl::Status enforce_stitching_calibration_frame_count_environment(size_t frame_count);
// The same comparison without the publication, for ValidatePendingStitchingCleanup.
absl::Status check_stitching_control_points_environment(size_t control_points);
absl::Status check_stitching_calibration_frame_count_environment(size_t frame_count);
// Check the launch against the persisted pending generation before offline cleanup can edit or delete anything.
// A cleanup owns that generation when a guard names it or an active stitcher's stage resumes it: the
// control-point limit then has to be recorded, and a frame count that is not is the baseline's. A value
// is recorded by the stamp or by the game's canonical key. Without an owner a value that neither
// records is not compared.
absl::Status ValidatePendingStitchingCleanup(
    const YAML::Node& game,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks,
    bool edit_reference,
    bool owned);
absl::StatusOr<size_t> persisted_stitching_calibration_frame_count(const YAML::Node& config);
absl::StatusOr<size_t> configured_stitching_calibration_frame_count_from_environment();
absl::StatusOr<size_t> saved_or_environment_stitching_calibration_frame_count(const YAML::Node& config);

struct StitchFrameTimeEdit {
  bool changed = false;
  bool publish = false;
  std::optional<std::string> fixed_reference;
};

// A standalone cleanup's --stitch-frame-time, for both cleaners: edit a private snapshot under the
// config transaction. A matching bound reference or selected plan keeps its original spelling, and a
// promoted selection holds the reference to the one its plan recorded. A changed promoted count is
// replaced in this same snapshot, using the launch's sampling settings. Publish only after all
// checks succeed. An ordinary NVIDIA launch does not come here: its edit is the configurator's own.
absl::StatusOr<StitchFrameTimeEdit> ReconcileStitchingCleanupReference(
    YAML::Node& game,
    const YAML::Node& lower,
    const YAML::Node& effective,
    int64_t requested_ns,
    const std::string& expected_owner,
    const std::map<std::string, int>& ranks);
} // namespace hm::stitching
