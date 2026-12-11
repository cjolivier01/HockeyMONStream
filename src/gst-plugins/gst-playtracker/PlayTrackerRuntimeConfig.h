#pragma once

#include "absl/status/statusor.h"

#include <optional>
#include <string>

inline constexpr int kDefaultZoomInAggressiveness = 25;
inline constexpr int kMinimumZoomInAggressiveness = 0;
inline constexpr int kMaximumZoomInAggressiveness = 100;

// Returns the multiplier applied to the native sticky shrink thresholds.
// The default (25) is exactly 1.0; a smaller multiplier begins zooming sooner.
float DsPlayTrackerZoomInThresholdMultiplier(int aggressiveness);

struct DsPlayTrackerRuntimeTuning {
  std::optional<int> stop_on_dir_change_delay;
  std::optional<bool> cancel_on_opposite;
  std::optional<int> cancel_hysteresis_frames;
  std::optional<int> stop_delay_cooldown_frames;
  std::optional<int> post_nonstop_stop_delay_count;
  std::optional<int> time_to_dest_speed_limit_frames;
  std::optional<int> overshoot_stop_delay_count;
  std::optional<float> overshoot_scale_speed_ratio;
  // Breakaway detection. The tracker takes all six together, so an update
  // that sets some of them keeps the applied values of the others.
  std::optional<float> min_considered_group_velocity;
  std::optional<float> group_ratio_threshold;
  std::optional<float> group_velocity_speed_ratio;
  std::optional<float> scale_speed_constraints;
  std::optional<int> nonstop_delay_count;
  std::optional<float> breakaway_edge_bias;
  std::optional<float> max_speed_x;
  std::optional<float> max_speed_y;
  std::optional<float> max_accel_x;
  std::optional<float> max_accel_y;
  std::optional<int> zoom_in_aggressiveness;
  // How much larger than the box it follows a box aims to be. The tracker
  // takes width and height together, so an update that sets one keeps the
  // applied value of the other.
  std::optional<float> scale_dest_width;
  std::optional<float> scale_dest_height;
  std::optional<int> ignore_largest_bbox_count;
  std::optional<bool> ignore_oversized_bboxes;
  std::optional<bool> ignore_referees, ignore_goalies;
  std::optional<double> oversized_bbox_percent;
  bool apply_to_fast_box{false};
  bool apply_to_follower_box{true};
  bool update_motion_tuning{true};
  std::optional<float> arena_angle_from_vertical;
  std::optional<float> dynamic_acceleration_scaling;
};

inline bool DsPlayTrackerTunesBreakawayDetection(const DsPlayTrackerRuntimeTuning& tuning) {
  return tuning.min_considered_group_velocity || tuning.group_ratio_threshold || tuning.group_velocity_speed_ratio ||
      tuning.scale_speed_constraints || tuning.nonstop_delay_count || tuning.breakaway_edge_bias;
}

// The native tracker throws on breakaway detection values outside these
// bounds, so they are checked before any tracker changes. Unset values pass.
// The frame count is a double so a tuned int and a configured size_t are
// judged alike.
absl::Status DsPlayTrackerValidateBreakawayDetection(
    std::optional<double> min_considered_group_velocity,
    std::optional<double> group_ratio_threshold,
    std::optional<double> group_velocity_speed_ratio,
    std::optional<double> scale_speed_constraints,
    std::optional<double> nonstop_delay_count,
    std::optional<double> breakaway_edge_bias);

absl::StatusOr<DsPlayTrackerRuntimeTuning> DsPlayTrackerLoadRuntimeTuning(const std::string& config_file);
absl::StatusOr<DsPlayTrackerRuntimeTuning> DsPlayTrackerLoadRuntimeTuningContents(const std::string& contents);
