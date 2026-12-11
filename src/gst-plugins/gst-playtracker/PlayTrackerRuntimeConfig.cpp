#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.h"

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

float DsPlayTrackerZoomInThresholdMultiplier(int aggressiveness) {
  aggressiveness = std::clamp(aggressiveness, kMinimumZoomInAggressiveness, kMaximumZoomInAggressiveness);
  if (aggressiveness <= kDefaultZoomInAggressiveness) {
    return 2.0f - static_cast<float>(aggressiveness) / static_cast<float>(kDefaultZoomInAggressiveness);
  }
  constexpr float kMinimumMultiplier = 0.1f;
  const float normalized = static_cast<float>(aggressiveness - kDefaultZoomInAggressiveness) /
      static_cast<float>(kMaximumZoomInAggressiveness - kDefaultZoomInAggressiveness);
  return 1.0f - normalized * (1.0f - kMinimumMultiplier);
}

absl::Status DsPlayTrackerValidateBreakawayDetection(
    std::optional<double> min_considered_group_velocity,
    std::optional<double> group_ratio_threshold,
    std::optional<double> group_velocity_speed_ratio,
    std::optional<double> scale_speed_constraints,
    std::optional<double> nonstop_delay_count,
    std::optional<double> breakaway_edge_bias) {
  // Each test is written so that a NaN fails it.
  if (min_considered_group_velocity &&
      !(std::isfinite(*min_considered_group_velocity) && *min_considered_group_velocity > 0))
    return absl::InvalidArgumentError("min-considered-group-velocity must be finite and greater than zero");
  if (group_ratio_threshold && !(*group_ratio_threshold >= 0.5 && *group_ratio_threshold <= 1.0))
    return absl::InvalidArgumentError("group-ratio-threshold must be from 0.5 through 1");
  if (group_velocity_speed_ratio && !(std::isfinite(*group_velocity_speed_ratio) && *group_velocity_speed_ratio >= 0))
    return absl::InvalidArgumentError("group-velocity-speed-ratio must be finite and nonnegative");
  if (scale_speed_constraints && !(std::isfinite(*scale_speed_constraints) && *scale_speed_constraints >= 0))
    return absl::InvalidArgumentError("scale-speed-constraints must be finite and nonnegative");
  if (nonstop_delay_count && !(*nonstop_delay_count >= 0))
    return absl::InvalidArgumentError("nonstop-delay-count must be nonnegative");
  // The tracker counts these frames in a signed 64-bit value. 2^63 is the
  // first double at or above its maximum.
  if (nonstop_delay_count && !(*nonstop_delay_count < 0x1p63))
    return absl::InvalidArgumentError("nonstop-delay-count is too large for the tracker");
  if (breakaway_edge_bias && !(*breakaway_edge_bias >= 0.0 && *breakaway_edge_bias <= 1.0))
    return absl::InvalidArgumentError("breakaway-edge-bias must be from 0 through 1");
  return absl::OkStatus();
}

namespace {

absl::StatusOr<DsPlayTrackerRuntimeTuning> parse_runtime_tuning(const YAML::Node& document) {
  try {
    const YAML::Node play_tracker = document["play-tracker"];
    if (!play_tracker || !play_tracker.IsMap())
      return absl::InvalidArgumentError("playtracker runtime config must contain a play-tracker map");
    const YAML::Node runtime = play_tracker["hstream-runtime-tuning"];
    if (!runtime || !runtime.IsMap())
      return absl::InvalidArgumentError("playtracker runtime config must contain a hstream-runtime-tuning map");
    auto read_int = [](const YAML::Node& node, const char* key) -> std::optional<int> {
      if (!node[key])
        return std::nullopt;
      if (!node[key].IsScalar())
        throw std::invalid_argument(absl::StrCat(key, " must be a scalar"));
      return node[key].as<int>();
    };
    auto read_float = [](const YAML::Node& node, const char* key) -> std::optional<float> {
      if (!node[key])
        return std::nullopt;
      if (!node[key].IsScalar())
        throw std::invalid_argument(absl::StrCat(key, " must be a scalar"));
      const float value = node[key].as<float>();
      if (!std::isfinite(value))
        throw std::invalid_argument(absl::StrCat(key, " must be finite"));
      return value;
    };
    auto read_bool = [](const YAML::Node& node, const char* key, bool fallback) {
      if (!node[key])
        return fallback;
      if (!node[key].IsScalar())
        throw std::invalid_argument(absl::StrCat(key, " must be a scalar"));
      return node[key].as<bool>();
    };
    const bool apply_to_fast = read_bool(play_tracker, "hstream-apply-to-fast-box", false);
    const bool apply_to_follower = read_bool(play_tracker, "hstream-apply-to-follower-box", true);
    const YAML::Node live_boxes = play_tracker["live-boxes"];
    const size_t live_box_count = live_boxes && live_boxes.IsSequence() ? live_boxes.size() : 0;
    const std::optional<int> zoom_in_aggressiveness = read_int(runtime, "zoom-in-aggressiveness");
    if (zoom_in_aggressiveness.has_value() &&
        (*zoom_in_aggressiveness < kMinimumZoomInAggressiveness ||
         *zoom_in_aggressiveness > kMaximumZoomInAggressiveness)) {
      return absl::InvalidArgumentError("zoom-in-aggressiveness must be from 0 through 100");
    }
    std::optional<float> scale_dest_width = read_float(runtime, "scale-dest-width");
    std::optional<float> scale_dest_height = read_float(runtime, "scale-dest-height");
    // The UIs expose one ratio, because the follower holds a fixed aspect and
    // a separate height ratio has nothing to express. Naming one axis moves
    // both; the startup configuration keeps its two independent keys.
    if (scale_dest_width.has_value() != scale_dest_height.has_value()) {
      if (scale_dest_width.has_value())
        scale_dest_height = scale_dest_width;
      else
        scale_dest_width = scale_dest_height;
    }
    for (const auto& [name, scale] :
         {std::pair{"scale-dest-width", scale_dest_width}, std::pair{"scale-dest-height", scale_dest_height}}) {
      // A follower smaller than the box it follows cannot contain the play,
      // and the engine multiplies every destination by this.
      if (scale.has_value() && (!std::isfinite(*scale) || *scale < 1.0f || *scale > 4.0f)) {
        return absl::InvalidArgumentError(std::string(name) + " must be from 1 through 4");
      }
    }
    const std::optional<float> min_considered_group_velocity = read_float(runtime, "min-considered-group-velocity");
    const std::optional<float> group_ratio_threshold = read_float(runtime, "group-ratio-threshold");
    const std::optional<float> group_velocity_speed_ratio = read_float(runtime, "group-velocity-speed-ratio");
    const std::optional<float> scale_speed_constraints = read_float(runtime, "scale-speed-constraints");
    const std::optional<int> nonstop_delay_count = read_int(runtime, "nonstop-delay-count");
    const std::optional<float> breakaway_edge_bias = read_float(runtime, "breakaway-edge-bias");
    const absl::Status breakaway_detection = DsPlayTrackerValidateBreakawayDetection(
        min_considered_group_velocity,
        group_ratio_threshold,
        group_velocity_speed_ratio,
        scale_speed_constraints,
        nonstop_delay_count,
        breakaway_edge_bias);
    if (!breakaway_detection.ok())
      return breakaway_detection;
    const auto ignore_largest_count = read_int(runtime, "ignore-largest-bbox-count");
    const std::optional<double> oversized_percent = runtime["oversized-bbox-percent"]
        ? std::optional<double>(runtime["oversized-bbox-percent"].as<double>())
        : std::nullopt;
    if (ignore_largest_count && *ignore_largest_count < 0)
      return absl::InvalidArgumentError("ignore-largest-bbox-count must be nonnegative");
    if (oversized_percent && (!std::isfinite(*oversized_percent) || *oversized_percent < 0))
      return absl::InvalidArgumentError("oversized-bbox-percent must be finite and nonnegative");
    if (apply_to_fast && live_box_count < 1)
      return absl::FailedPreconditionError("playtracker runtime tuning requires a fast live box");
    if (apply_to_follower && live_box_count < 1)
      return absl::FailedPreconditionError("playtracker runtime tuning requires a follower live box");
    return DsPlayTrackerRuntimeTuning{
        .stop_on_dir_change_delay = read_int(runtime, "stop-translation-on-dir-change-delay"),
        .cancel_on_opposite = runtime["cancel-stop-on-opposite-dir"]
            ? std::optional<bool>(read_bool(runtime, "cancel-stop-on-opposite-dir", false))
            : std::nullopt,
        .cancel_hysteresis_frames = read_int(runtime, "cancel-stop-hysteresis-frames"),
        .stop_delay_cooldown_frames = read_int(runtime, "stop-delay-cooldown-frames"),
        .post_nonstop_stop_delay_count = read_int(runtime, "post-nonstop-stop-delay-count"),
        .time_to_dest_speed_limit_frames = read_int(runtime, "time-to-dest-speed-limit-frames"),
        .overshoot_stop_delay_count = read_int(runtime, "overshoot-stop-delay-count"),
        .overshoot_scale_speed_ratio = read_float(runtime, "overshoot-scale-speed-ratio"),
        .min_considered_group_velocity = min_considered_group_velocity,
        .group_ratio_threshold = group_ratio_threshold,
        .group_velocity_speed_ratio = group_velocity_speed_ratio,
        .scale_speed_constraints = scale_speed_constraints,
        .nonstop_delay_count = nonstop_delay_count,
        .breakaway_edge_bias = breakaway_edge_bias,
        .max_speed_x = read_float(runtime, "max-speed-x"),
        .max_speed_y = read_float(runtime, "max-speed-y"),
        .max_accel_x = read_float(runtime, "max-accel-x"),
        .max_accel_y = read_float(runtime, "max-accel-y"),
        .zoom_in_aggressiveness = zoom_in_aggressiveness,
        .scale_dest_width = scale_dest_width,
        .scale_dest_height = scale_dest_height,
        .ignore_largest_bbox_count = ignore_largest_count,
        .ignore_oversized_bboxes = runtime["ignore-oversized-bboxes"]
            ? std::optional<bool>(read_bool(runtime, "ignore-oversized-bboxes", false))
            : std::nullopt,
        .ignore_referees = runtime["ignore-referees"]
            ? std::optional<bool>(read_bool(runtime, "ignore-referees", false))
            : std::nullopt,
        .ignore_goalies =
            runtime["ignore-goalies"] ? std::optional<bool>(read_bool(runtime, "ignore-goalies", false)) : std::nullopt,
        .oversized_bbox_percent = oversized_percent,
        .apply_to_fast_box = apply_to_fast,
        .apply_to_follower_box = apply_to_follower,
        .arena_angle_from_vertical = read_float(runtime, "arena-angle-from-vertical"),
        .dynamic_acceleration_scaling = read_float(runtime, "dynamic-acceleration-scaling"),
    };
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("invalid playtracker runtime config: ", error.what()));
  }
}

} // namespace

absl::StatusOr<DsPlayTrackerRuntimeTuning> DsPlayTrackerLoadRuntimeTuning(const std::string& config_file) {
  if (config_file.empty())
    return absl::InvalidArgumentError("playtracker runtime config-file is empty");
  try {
    return parse_runtime_tuning(YAML::LoadFile(config_file));
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("invalid playtracker runtime config: ", error.what()));
  }
}

absl::StatusOr<DsPlayTrackerRuntimeTuning> DsPlayTrackerLoadRuntimeTuningContents(const std::string& contents) {
  if (contents.empty())
    return absl::InvalidArgumentError("playtracker runtime config is empty");
  try {
    return parse_runtime_tuning(YAML::Load(contents));
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("invalid playtracker runtime config: ", error.what()));
  }
}
