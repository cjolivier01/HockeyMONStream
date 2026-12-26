#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "hockeymon/csrc/play_tracker/PlayTracker.h"
#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/ConfigYaml.h"
#include "hstream/src/libs/common/PersonRoles.h"
#include "hstream/src/libs/common/PlannedCameraMeta.h"
#include "hstream/src/libs/common/PlayTrackerConfigRoles.h"
#include "hstream/src/libs/common/PlotContext.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "hstream/src/libs/tracking/CameraRoleFilter.h"
#include "hstream/src/libs/tracking/CameraSeekState.h"

#include <nvdsmeta.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>

#include <stdio.h>
#include <stdlib.h>

namespace gst_hm_playtracker {

using namespace hm;
using namespace hm::play_tracker;

absl::Status validate_runtime_tuning_target(
    const DsPlayTrackerCtx::PlayTracker& tracker_context,
    const DsPlayTrackerRuntimeTuning& tuning) {
  const size_t box_count = tracker_context.play_tracker_config.living_boxes.size();
  for (const auto scale : {tuning.scale_dest_width, tuning.scale_dest_height}) {
    if (scale && (!std::isfinite(*scale) || *scale < 1 || *scale > 4))
      return absl::InvalidArgumentError("Destination scale must be from 1 through 4");
  }
  if (tuning.zoom_in_aggressiveness.has_value() &&
      (*tuning.zoom_in_aggressiveness < kMinimumZoomInAggressiveness ||
       *tuning.zoom_in_aggressiveness > kMaximumZoomInAggressiveness)) {
    return absl::InvalidArgumentError("zoom-in-aggressiveness must be from 0 through 100");
  }
  if (DsPlayTrackerTunesBreakawayDetection(tuning)) {
    // The tracker takes all six together, so the applied values this update
    // keeps are checked with the ones it sets.
    const auto& applied = tracker_context.play_tracker_config.play_detector;
    absl::Status status = DsPlayTrackerValidateBreakawayDetection(
        tuning.min_considered_group_velocity.value_or(applied.min_considered_group_velocity),
        tuning.group_ratio_threshold.value_or(applied.group_ratio_threshold),
        tuning.group_velocity_speed_ratio.value_or(applied.group_velocity_speed_ratio),
        tuning.scale_speed_constraints.value_or(applied.scale_speed_constraints),
        tuning.nonstop_delay_count.has_value() ? static_cast<double>(*tuning.nonstop_delay_count)
                                               : static_cast<double>(applied.nonstop_delay_count),
        tuning.breakaway_edge_bias.value_or(applied.breakaway_edge_bias));
    if (!status.ok()) {
      return status;
    }
  }
  if (tuning.apply_to_fast_box && box_count < 1) {
    return absl::FailedPreconditionError("playtracker runtime tuning requires a fast live box");
  }
  if (tuning.apply_to_follower_box && box_count < 1) {
    return absl::FailedPreconditionError("playtracker runtime tuning requires a follower live box");
  }
  if (tuning.zoom_in_aggressiveness.has_value() && box_count < 1) {
    return absl::FailedPreconditionError("zoom-in aggressiveness requires a follower live box");
  }
  if (tracker_context.base_play_tracker_config.living_boxes.size() != box_count) {
    return absl::FailedPreconditionError("playtracker runtime tuning base configuration does not match live boxes");
  }
  return absl::OkStatus();
}

absl::Status apply_runtime_tuning_to_tracker(
    DsPlayTrackerCtx::PlayTracker* tracker_context,
    const DsPlayTrackerRuntimeTuning& reference_tuning) {
  if (!tracker_context || !tracker_context->play_tracker) {
    return absl::FailedPreconditionError("playtracker runtime tuning target is not initialized");
  }
  auto tuning = reference_tuning;
  try {
    const auto scale = camera_motion_scale(tracker_context->play_tracker_config);
    for (auto* duration :
         {&tuning.stop_on_dir_change_delay,
          &tuning.cancel_hysteresis_frames,
          &tuning.stop_delay_cooldown_frames,
          &tuning.post_nonstop_stop_delay_count,
          &tuning.time_to_dest_speed_limit_frames,
          &tuning.overshoot_stop_delay_count})
      if (*duration)
        **duration = scale.Duration(**duration);
    if (tuning.overshoot_scale_speed_ratio)
      tuning.overshoot_scale_speed_ratio = scale.Damping(*tuning.overshoot_scale_speed_ratio);
    if (tuning.max_speed_x)
      tuning.max_speed_x = scale.SpeedX(*tuning.max_speed_x);
    if (tuning.max_speed_y)
      tuning.max_speed_y = scale.SpeedY(*tuning.max_speed_y);
    if (tuning.max_accel_x)
      tuning.max_accel_x = scale.AccelX(*tuning.max_accel_x);
    if (tuning.max_accel_y)
      tuning.max_accel_y = scale.AccelY(*tuning.max_accel_y);
    // The three breakaway detection settings ScaleCameraMotion converts at
    // startup, converted the same way. The share of the group and the
    // speed-limit scale have no units.
    if (tuning.min_considered_group_velocity)
      tuning.min_considered_group_velocity = scale.SpeedX(*tuning.min_considered_group_velocity);
    if (tuning.group_velocity_speed_ratio) {
      const double gain = *tuning.group_velocity_speed_ratio / scale.frames;
      if (!std::isfinite(gain) || std::abs(gain) > std::numeric_limits<float>::max())
        throw std::invalid_argument("Camera scaled value is not representable");
      tuning.group_velocity_speed_ratio = static_cast<float>(gain);
    }
    if (tuning.nonstop_delay_count)
      tuning.nonstop_delay_count = scale.Duration(*tuning.nonstop_delay_count);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
  absl::Status status = validate_runtime_tuning_target(*tracker_context, tuning);
  if (!status.ok()) {
    return status;
  }
  tracker_context->ignore_referees = tuning.ignore_referees.value_or(tracker_context->ignore_referees);
  tracker_context->ignore_goalies = tuning.ignore_goalies.value_or(tracker_context->ignore_goalies);
  auto* tracker = tracker_context->play_tracker.get();
  if (tuning.ignore_largest_bbox_count || tuning.ignore_oversized_bboxes || tuning.oversized_bbox_percent) {
    auto& applied = tracker_context->play_tracker_config;
    const int count =
        tuning.ignore_largest_bbox_count.value_or(applied.ignore_largest_bbox ? applied.ignore_largest_bbox_count : 0);
    const bool oversized = tuning.ignore_oversized_bboxes.value_or(applied.ignore_oversized_bboxes);
    const double percent = tuning.oversized_bbox_percent.value_or(applied.oversized_bbox_percent);
    tracker->set_player_size_filter(count, oversized, percent);
    applied.ignore_largest_bbox = count != 0;
    applied.ignore_largest_bbox_count = count;
    applied.ignore_oversized_bboxes = oversized;
    applied.oversized_bbox_percent = percent;
  }
  if (tuning.update_motion_tuning &&
      (tuning.overshoot_stop_delay_count.has_value() || tuning.overshoot_scale_speed_ratio.has_value())) {
    auto& applied = tracker_context->play_tracker_config.play_detector;
    tracker->set_breakaway_braking(
        tuning.overshoot_stop_delay_count.value_or(applied.overshoot_stop_delay_count),
        tuning.overshoot_scale_speed_ratio.value_or(applied.overshoot_scale_speed_ratio));
    if (tuning.overshoot_stop_delay_count.has_value()) {
      applied.overshoot_stop_delay_count = *tuning.overshoot_stop_delay_count;
    }
    if (tuning.overshoot_scale_speed_ratio.has_value()) {
      applied.overshoot_scale_speed_ratio = *tuning.overshoot_scale_speed_ratio;
    }
  }
  if (tuning.update_motion_tuning && DsPlayTrackerTunesBreakawayDetection(tuning)) {
    auto& applied = tracker_context->play_tracker_config.play_detector;
    const float min_considered_group_velocity =
        tuning.min_considered_group_velocity.value_or(applied.min_considered_group_velocity);
    const float group_ratio_threshold = tuning.group_ratio_threshold.value_or(applied.group_ratio_threshold);
    const float group_velocity_speed_ratio =
        tuning.group_velocity_speed_ratio.value_or(applied.group_velocity_speed_ratio);
    const float scale_speed_constraints = tuning.scale_speed_constraints.value_or(applied.scale_speed_constraints);
    const size_t nonstop_delay_count = tuning.nonstop_delay_count.has_value()
        ? static_cast<size_t>(*tuning.nonstop_delay_count)
        : applied.nonstop_delay_count;
    const float breakaway_edge_bias = tuning.breakaway_edge_bias.value_or(applied.breakaway_edge_bias);
    tracker->set_breakaway_detection(
        min_considered_group_velocity,
        group_ratio_threshold,
        group_velocity_speed_ratio,
        scale_speed_constraints,
        nonstop_delay_count,
        breakaway_edge_bias);
    applied.breakaway_edge_bias = breakaway_edge_bias;
    applied.min_considered_group_velocity = min_considered_group_velocity;
    applied.group_ratio_threshold = group_ratio_threshold;
    applied.group_velocity_speed_ratio = group_velocity_speed_ratio;
    applied.scale_speed_constraints = scale_speed_constraints;
    applied.nonstop_delay_count = nonstop_delay_count;
  }
  const size_t box_count = tracker_context->play_tracker_config.living_boxes.size();
  for (size_t index = 0; index < box_count; ++index) {
    const bool follower_zoom_selected = index + 1 == box_count && tuning.zoom_in_aggressiveness.has_value();
    const bool follower_scale_selected =
        index + 1 == box_count && (tuning.scale_dest_width.has_value() || tuning.scale_dest_height.has_value());
    const bool motion_selected =
        (index == 0 && tuning.apply_to_fast_box) || (index + 1 == box_count && tuning.apply_to_follower_box);
    const bool selected = motion_selected || follower_zoom_selected || follower_scale_selected;
    if (!selected) {
      continue;
    }
    auto& applied = tracker_context->play_tracker_config.living_boxes[index];
    const auto& base = tracker_context->base_play_tracker_config.living_boxes[index];
    auto box = tracker->get_live_box(index);
    if (follower_zoom_selected) {
      const float multiplier = DsPlayTrackerZoomInThresholdMultiplier(*tuning.zoom_in_aggressiveness);
      applied.size_ratio_thresh_shrink_dw = base.size_ratio_thresh_shrink_dw * multiplier;
      applied.size_ratio_thresh_shrink_dh = base.size_ratio_thresh_shrink_dh * multiplier;
      box->set_resizing_shrink_thresholds(applied.size_ratio_thresh_shrink_dw, applied.size_ratio_thresh_shrink_dh);
    }
    if (follower_scale_selected) {
      // The engine takes the pair together, so an update that names one keeps
      // the applied value of the other.
      const auto width = tuning.scale_dest_width.value_or(applied.scale_dest_width);
      const auto height = tuning.scale_dest_height.value_or(applied.scale_dest_height);
      box->set_destination_scale(width, height);
      applied.scale_dest_width = width;
      applied.scale_dest_height = height;
    }
    if (tuning.update_motion_tuning && motion_selected) {
      if (tuning.stop_on_dir_change_delay.has_value() || tuning.cancel_on_opposite.has_value() ||
          tuning.cancel_hysteresis_frames.has_value() || tuning.stop_delay_cooldown_frames.has_value() ||
          tuning.post_nonstop_stop_delay_count.has_value() || tuning.time_to_dest_speed_limit_frames.has_value()) {
        box->set_braking(
            tuning.stop_on_dir_change_delay.value_or(applied.stop_translation_on_dir_change_delay),
            tuning.cancel_on_opposite.value_or(applied.cancel_stop_on_opposite_dir),
            tuning.cancel_hysteresis_frames.value_or(applied.cancel_stop_hysteresis_frames),
            tuning.stop_delay_cooldown_frames.value_or(applied.stop_delay_cooldown_frames),
            tuning.post_nonstop_stop_delay_count.value_or(applied.post_nonstop_stop_delay_count),
            tuning.time_to_dest_speed_limit_frames.value_or(applied.time_to_dest_speed_limit_frames));
        if (tuning.stop_on_dir_change_delay.has_value()) {
          applied.stop_translation_on_dir_change_delay = *tuning.stop_on_dir_change_delay;
        }
        if (tuning.cancel_on_opposite.has_value()) {
          applied.cancel_stop_on_opposite_dir = *tuning.cancel_on_opposite;
        }
        if (tuning.cancel_hysteresis_frames.has_value()) {
          applied.cancel_stop_hysteresis_frames = *tuning.cancel_hysteresis_frames;
        }
        if (tuning.stop_delay_cooldown_frames.has_value()) {
          applied.stop_delay_cooldown_frames = *tuning.stop_delay_cooldown_frames;
        }
        if (tuning.post_nonstop_stop_delay_count.has_value()) {
          applied.post_nonstop_stop_delay_count = *tuning.post_nonstop_stop_delay_count;
        }
        if (tuning.time_to_dest_speed_limit_frames.has_value()) {
          applied.time_to_dest_speed_limit_frames = *tuning.time_to_dest_speed_limit_frames;
        }
      }
      if (tuning.max_speed_x.has_value() || tuning.max_speed_y.has_value() || tuning.max_accel_x.has_value() ||
          tuning.max_accel_y.has_value()) {
        auto override_or_current = [](const std::optional<float>& value, float current_value, float base_value) {
          if (!value.has_value()) {
            return current_value;
          }
          return *value > 0.0f ? *value : base_value;
        };
        const float max_speed_x = override_or_current(tuning.max_speed_x, applied.max_speed_x, base.max_speed_x);
        const float max_speed_y = override_or_current(tuning.max_speed_y, applied.max_speed_y, base.max_speed_y);
        const float max_accel_x = override_or_current(tuning.max_accel_x, applied.max_accel_x, base.max_accel_x);
        const float max_accel_y = override_or_current(tuning.max_accel_y, applied.max_accel_y, base.max_accel_y);
        box->set_translation_constraints(max_speed_x, max_speed_y, max_accel_x, max_accel_y);
        applied.max_speed_x = max_speed_x;
        applied.max_speed_y = max_speed_y;
        applied.max_accel_x = max_accel_x;
        applied.max_accel_y = max_accel_y;
      }
    }
    if (tuning.arena_angle_from_vertical.has_value() || tuning.dynamic_acceleration_scaling.has_value()) {
      box->set_camera_geometry(
          tuning.arena_angle_from_vertical.value_or(applied.arena_angle_from_vertical),
          tuning.dynamic_acceleration_scaling.value_or(applied.dynamic_acceleration_scaling));
      if (tuning.arena_angle_from_vertical.has_value()) {
        applied.arena_angle_from_vertical = *tuning.arena_angle_from_vertical;
      }
      if (tuning.dynamic_acceleration_scaling.has_value()) {
        applied.dynamic_acceleration_scaling = *tuning.dynamic_acceleration_scaling;
      }
    }
  }
  return absl::OkStatus();
}

template <typename T>
void merge_optional(std::optional<T>* destination, const std::optional<T>& update) {
  if (update.has_value()) {
    *destination = update;
  }
}

void merge_detector_runtime_tuning(DsPlayTrackerRuntimeTuning* state, const DsPlayTrackerRuntimeTuning& update) {
  state->update_motion_tuning = true;
  state->apply_to_fast_box = false;
  state->apply_to_follower_box = false;
  merge_optional(&state->ignore_largest_bbox_count, update.ignore_largest_bbox_count);
  merge_optional(&state->ignore_oversized_bboxes, update.ignore_oversized_bboxes);
  merge_optional(&state->ignore_referees, update.ignore_referees);
  merge_optional(&state->ignore_goalies, update.ignore_goalies);
  merge_optional(&state->oversized_bbox_percent, update.oversized_bbox_percent);
  merge_optional(&state->overshoot_stop_delay_count, update.overshoot_stop_delay_count);
  merge_optional(&state->overshoot_scale_speed_ratio, update.overshoot_scale_speed_ratio);
  merge_optional(&state->min_considered_group_velocity, update.min_considered_group_velocity);
  merge_optional(&state->group_ratio_threshold, update.group_ratio_threshold);
  merge_optional(&state->breakaway_edge_bias, update.breakaway_edge_bias);
  merge_optional(&state->group_velocity_speed_ratio, update.group_velocity_speed_ratio);
  merge_optional(&state->scale_speed_constraints, update.scale_speed_constraints);
  merge_optional(&state->nonstop_delay_count, update.nonstop_delay_count);
}

void merge_box_runtime_tuning(
    DsPlayTrackerRuntimeTuning* state,
    const DsPlayTrackerRuntimeTuning& update,
    bool fast_box) {
  state->update_motion_tuning = state->update_motion_tuning || update.update_motion_tuning;
  state->apply_to_fast_box = fast_box;
  state->apply_to_follower_box = !fast_box;
  merge_optional(&state->stop_on_dir_change_delay, update.stop_on_dir_change_delay);
  merge_optional(&state->cancel_on_opposite, update.cancel_on_opposite);
  merge_optional(&state->cancel_hysteresis_frames, update.cancel_hysteresis_frames);
  merge_optional(&state->stop_delay_cooldown_frames, update.stop_delay_cooldown_frames);
  merge_optional(&state->post_nonstop_stop_delay_count, update.post_nonstop_stop_delay_count);
  merge_optional(&state->time_to_dest_speed_limit_frames, update.time_to_dest_speed_limit_frames);
  merge_optional(&state->max_speed_x, update.max_speed_x);
  merge_optional(&state->max_speed_y, update.max_speed_y);
  merge_optional(&state->max_accel_x, update.max_accel_x);
  merge_optional(&state->max_accel_y, update.max_accel_y);
  if (!fast_box) {
    merge_optional(&state->zoom_in_aggressiveness, update.zoom_in_aggressiveness);
    merge_optional(&state->scale_dest_width, update.scale_dest_width);
    merge_optional(&state->scale_dest_height, update.scale_dest_height);
  }
  if (update.arena_angle_from_vertical.has_value()) {
    state->arena_angle_from_vertical = update.arena_angle_from_vertical;
  }
  if (update.dynamic_acceleration_scaling.has_value()) {
    state->dynamic_acceleration_scaling = update.dynamic_acceleration_scaling;
  }
}

void accumulate_runtime_tuning(DsPlayTrackerCtx* ctx, const DsPlayTrackerRuntimeTuning& tuning) {
  if (tuning.overshoot_stop_delay_count.has_value() || tuning.overshoot_scale_speed_ratio.has_value() ||
      tuning.ignore_largest_bbox_count || tuning.ignore_oversized_bboxes || tuning.oversized_bbox_percent ||
      tuning.ignore_referees || tuning.ignore_goalies || DsPlayTrackerTunesBreakawayDetection(tuning)) {
    if (!ctx->detector_runtime_tuning.has_value()) {
      ctx->detector_runtime_tuning.emplace();
    }
    merge_detector_runtime_tuning(&*ctx->detector_runtime_tuning, tuning);
  }
  if (tuning.apply_to_fast_box) {
    if (!ctx->fast_box_runtime_tuning.has_value()) {
      ctx->fast_box_runtime_tuning.emplace();
    }
    merge_box_runtime_tuning(&*ctx->fast_box_runtime_tuning, tuning, true);
  }
  if (tuning.apply_to_follower_box) {
    if (!ctx->follower_box_runtime_tuning.has_value()) {
      ctx->follower_box_runtime_tuning.emplace();
    }
    merge_box_runtime_tuning(&*ctx->follower_box_runtime_tuning, tuning, false);
  }
  if ((tuning.zoom_in_aggressiveness.has_value() || tuning.scale_dest_width || tuning.scale_dest_height) &&
      !tuning.apply_to_follower_box) {
    if (!ctx->follower_box_runtime_tuning.has_value()) {
      ctx->follower_box_runtime_tuning.emplace();
    }
    DsPlayTrackerRuntimeTuning follower_only;
    follower_only.update_motion_tuning = false;
    follower_only.zoom_in_aggressiveness = tuning.zoom_in_aggressiveness;
    follower_only.scale_dest_width = tuning.scale_dest_width;
    follower_only.scale_dest_height = tuning.scale_dest_height;
    merge_box_runtime_tuning(&*ctx->follower_box_runtime_tuning, follower_only, false);
  }
}

absl::Status apply_accumulated_runtime_tuning(DsPlayTrackerCtx* ctx, DsPlayTrackerCtx::PlayTracker* tracker_context) {
  for (const auto* tuning :
       {&ctx->detector_runtime_tuning, &ctx->fast_box_runtime_tuning, &ctx->follower_box_runtime_tuning}) {
    if (tuning->has_value()) {
      absl::Status status = apply_runtime_tuning_to_tracker(tracker_context, **tuning);
      if (!status.ok()) {
        return status;
      }
    }
  }
  return absl::OkStatus();
}

bool has_play_tracker(DsPlayTrackerCtx* ctx, int source_id) {
  return !!ctx->play_trackers.count(source_id);
}

hm::play_tracker::PlayTracker* get_play_tracker(DsPlayTrackerCtx* ctx, int source_id) {
  return ctx->play_trackers.at(source_id).play_tracker.get();
}

hm::play_tracker::PlayTracker* get_or_create_play_tracker(DsPlayTrackerCtx* ctx, int source_id, const BBox& arena_box) {
  // std::cerr << "play tracker source_id = " << source_id << std::endl;
  if (has_play_tracker(ctx, source_id)) {
    return get_play_tracker(ctx, source_id);
  }
  if (!ctx->initParams.play_tracker_config_file.empty()) {
    try {
      YAML::Node yaml = YAML::LoadFile(ctx->initParams.play_tracker_config_file);
      if (yaml["play-tracker"]) {
        auto initialized = DsPlayTrackerCreateCpuTracker(
            arena_box, yaml["play-tracker"], CameraGeometry{ctx->rink_box, ctx->initParams.fps});
        if (!initialized.ok()) {
          g_printerr("Could not initialize playtracker: %s\n", initialized.status().ToString().c_str());
          return nullptr;
        }
        ctx->play_trackers[source_id] = std::move(*initialized);
        const absl::Status tuning_status = apply_accumulated_runtime_tuning(ctx, &ctx->play_trackers[source_id]);
        if (!tuning_status.ok()) {
          g_printerr("Could not apply accumulated playtracker runtime tuning: %s\n", tuning_status.ToString().c_str());
          ctx->play_trackers.erase(source_id);
          return nullptr;
        }
        return ctx->play_trackers[source_id].play_tracker.get();
      } else {
        g_error("Could not find 'play-tracker' in config file: %s", ctx->initParams.play_tracker_config_file.c_str());
        ctx->play_trackers[source_id].play_tracker = nullptr;
      }
    } catch (const std::exception& e) {
      g_error("Error loading YAML file: %s", e.what());
      ctx->play_trackers[source_id].play_tracker = nullptr;
    }
  } else {
    ctx->play_trackers[source_id].play_tracker = nullptr;
  }

  return nullptr;
}

} // namespace gst_hm_playtracker

namespace {
struct ScaleXY {
  double scale_x{1.0};
  double scale_y{1.0};
};

ScaleXY get_scale_xy(const GstDsPlayTrackerFrame& frame) {
  double pipeline_width = frame.input_surf_params->width;
  double pipeline_height = frame.input_surf_params->height;
  const double scale_x = double(frame.frame_meta->source_frame_width) / pipeline_width;
  const double scale_y = double(frame.frame_meta->source_frame_height) / pipeline_height;
  return ScaleXY{.scale_x = scale_x, .scale_y = scale_y};
}

} // namespace

DsPlayTrackerCtx* DsPlayTrackerCtxInit(DsPlayTrackerInitParams* initParams) {
  DsPlayTrackerCtx* ctx = new DsPlayTrackerCtx();
  ctx->initParams = *initParams;
  ctx->draw.store(initParams->draw, std::memory_order_relaxed);
  return ctx;
}

absl::Status DsPlayTrackerValidateConfigFile(const std::string& config_file) {
  if (config_file.empty()) {
    return absl::InvalidArgumentError("playtracker config-file is empty");
  }
  try {
    YAML::Node yaml = YAML::LoadFile(config_file);
    if (!yaml["play-tracker"]) {
      return absl::InvalidArgumentError(absl::StrCat("missing play-tracker in config file: ", config_file));
    }
    YAML::Node live_boxes = yaml["play-tracker"]["live-boxes"];
    if (!live_boxes || !live_boxes.IsSequence() || live_boxes.size() == 0) {
      return absl::InvalidArgumentError("playtracker config play-tracker.live-boxes must be a non-empty sequence");
    }
    const YAML::Node play_tracker = yaml["play-tracker"];
    auto require_scalar = [](const YAML::Node& parent, const char* key, const char* context) -> absl::Status {
      const YAML::Node value = parent[key];
      if (!value || value.IsNull() || !value.IsScalar())
        return absl::InvalidArgumentError(absl::StrCat(context, ".", key, " must be a non-null scalar"));
      return absl::OkStatus();
    };
    auto require_bool = [&](const YAML::Node& parent, const char* key, const char* context) -> absl::Status {
      HM_RETURN_IF_ERROR(require_scalar(parent, key, context));
      try {
        (void)parent[key].as<bool>();
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(absl::StrCat("invalid ", context, ".", key, ": ", error.what()));
      }
      return absl::OkStatus();
    };
    auto require_int = [&](const YAML::Node& parent, const char* key, const char* context) -> absl::Status {
      HM_RETURN_IF_ERROR(require_scalar(parent, key, context));
      try {
        (void)parent[key].as<int>();
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(absl::StrCat("invalid ", context, ".", key, ": ", error.what()));
      }
      return absl::OkStatus();
    };
    auto require_number = [&](const YAML::Node& parent, const char* key, const char* context) -> absl::Status {
      HM_RETURN_IF_ERROR(require_scalar(parent, key, context));
      try {
        const double parsed = parent[key].as<double>();
        if (!std::isfinite(parsed))
          return absl::InvalidArgumentError(absl::StrCat(context, ".", key, " must be finite"));
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(absl::StrCat("invalid ", context, ".", key, ": ", error.what()));
      }
      return absl::OkStatus();
    };
    HM_RETURN_IF_ERROR(require_scalar(play_tracker, "camera-name", "play-tracker"));
    for (const char* key : {"no-wide-start", "ignore-largest-bbox"})
      HM_RETURN_IF_ERROR(require_bool(play_tracker, key, "play-tracker"));
    for (const char* key : {"nonstop-delay-count", "overshoot-stop-delay-count"})
      HM_RETURN_IF_ERROR(require_int(play_tracker, key, "play-tracker"));
    for (const char* key : {
             "min-considered-group-velocity",
             "group-ratio-threshold",
             "breakaway-edge-bias",
             "group-velocity-speed-ratio",
             "scale-speed-constraints",
             "overshoot-scale-speed-ratio",
             "max-speed-ratio-x",
             "max-speed-ratio-y",
             "max-accel-ratio-x",
             "max-accel-ratio-y",
             "follower-box-min-height-ratio",
         }) {
      HM_RETURN_IF_ERROR(require_number(play_tracker, key, "play-tracker"));
    }
    const auto roles = hm::resolve_playtracker_live_box_roles(live_boxes);
    if (!roles.ok())
      return roles.status();
    for (size_t index = 0; index < live_boxes.size(); ++index) {
      const YAML::Node box = live_boxes[index];
      const std::string context = absl::StrCat("play-tracker.live-boxes[", index, "]");
      for (const char* key : {
               "time-to-dest-speed-limit-frames",
               "resizing-stop-on-dir-change-delay",
               "resizing-stop-cancel-hysteresis-frames",
               "resizing-stop-delay-cooldown-frames",
               "resizing-time-to-dest-speed-limit-frames",
           }) {
        HM_RETURN_IF_ERROR(require_int(box, key, context.c_str()));
      }
      for (const char* key : {
               "time-to-dest-stop-speed-threshold",
               "resizing-time-to-dest-stop-speed-threshold",
           }) {
        HM_RETURN_IF_ERROR(require_number(box, key, context.c_str()));
      }
      HM_RETURN_IF_ERROR(require_bool(box, "resizing-cancel-stop-on-opposite-dir", context.c_str()));
    }
    const YAML::Node follower = live_boxes[roles->follower_index];
    const std::string follower_context = absl::StrCat("play-tracker.live-boxes[", roles->follower_index, "]");
    for (const char* key : {
             "stop-translation-on-dir-change-delay",
             "cancel-stop-hysteresis-frames",
             "stop-delay-cooldown-frames",
             "post-nonstop-stop-delay-count",
         }) {
      HM_RETURN_IF_ERROR(require_int(follower, key, follower_context.c_str()));
    }
    HM_RETURN_IF_ERROR(require_bool(follower, "cancel-stop-on-opposite-dir", follower_context.c_str()));
    for (const char* key : {
             "sticky-size-ratio-to-frame-width",
             "sticky-translation-gaussian-mult",
             "unsticky-translation-size-ratio",
             "scale-dest-width",
             "scale-dest-height",
         }) {
      HM_RETURN_IF_ERROR(require_number(follower, key, follower_context.c_str()));
    }
    std::string numeric_error;
    if (!gst_hm_playtracker::validate_numeric_yaml_fields(yaml["play-tracker"], &numeric_error)) {
      return absl::InvalidArgumentError(numeric_error);
    }
    if (play_tracker["camera-name"] &&
        !gst_hm_playtracker::supported_camera(play_tracker["camera-name"].as<std::string>())) {
      return absl::InvalidArgumentError("unsupported playtracker camera-name");
    }
    for (const char* key : {
             "follower-box-min-height-ratio",
             "max-accel-ratio-x",
             "max-accel-ratio-y",
             "max-speed-ratio-x",
             "max-speed-ratio-y",
         }) {
      if (play_tracker[key] && play_tracker[key].as<double>() < 0.0)
        return absl::InvalidArgumentError(absl::StrCat("playtracker ", key, " must be non-negative"));
    }
    (void)gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 1920, 1080), yaml["play-tracker"]);
  } catch (const std::exception& exc) {
    return absl::InvalidArgumentError(absl::StrCat("invalid playtracker config file: ", exc.what()));
  }
  return absl::OkStatus();
}

absl::Status DsPlayTrackerCtxApplyRuntimeTuning(DsPlayTrackerCtx* ctx, const DsPlayTrackerRuntimeTuning& tuning) {
  if (!ctx) {
    return absl::InvalidArgumentError("playtracker context is null");
  }
  if (tuning.ignore_largest_bbox_count && *tuning.ignore_largest_bbox_count < 0)
    return absl::InvalidArgumentError("ignore-largest-bbox-count must be nonnegative");
  if (tuning.oversized_bbox_percent &&
      (!std::isfinite(*tuning.oversized_bbox_percent) || *tuning.oversized_bbox_percent < 0))
    return absl::InvalidArgumentError("oversized-bbox-percent must be finite and nonnegative");
  std::vector<std::pair<hm::play_tracker::PlayTracker*, DsPlayTrackerCtx::PlayTracker*>> targets;
  for (auto& [source_id, tracker_context] : ctx->play_trackers) {
    (void)source_id;
    auto* tracker = tracker_context.play_tracker.get();
    if (!tracker) {
      continue;
    }
    targets.emplace_back(tracker, &tracker_context);
  }
  // Validate every target before mutating any tracker so a rejected update
  // cannot leave only some sources changed.
  for (const auto& [tracker, tracker_context] : targets) {
    (void)tracker;
    absl::Status status = gst_hm_playtracker::validate_runtime_tuning_target(*tracker_context, tuning);
    if (!status.ok()) {
      return status;
    }
  }
  for (const auto& [tracker, tracker_context] : targets) {
    (void)tracker;
    absl::Status status = gst_hm_playtracker::apply_runtime_tuning_to_tracker(tracker_context, tuning);
    if (!status.ok()) {
      return status;
    }
  }
  gst_hm_playtracker::accumulate_runtime_tuning(ctx, tuning);
  return absl::OkStatus();
}

void DsPlayTrackerCtxSetDraw(DsPlayTrackerCtx* ctx, bool draw) {
  if (ctx) {
    ctx->draw.store(draw, std::memory_order_relaxed);
  }
}

void DsPlayTrackerCtxSetPreviewOverlayFlags(DsPlayTrackerCtx* ctx, unsigned flags) {
  if (ctx) {
    ctx->preview_overlay_flags.store(flags & kPreviewOverlayAll, std::memory_order_release);
    ctx->preview_snapshot_failure_reported.store(false, std::memory_order_relaxed);
  }
}

bool DsPlayTrackerAttachPreviewSnapshot(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame) {
  if (!ctx || !frame.frame_meta)
    return false;
  const unsigned flags = ctx->preview_overlay_flags.load(std::memory_order_acquire);
  if ((ctx->initParams.color_players || (flags & kPreviewOverlayPlayers)) &&
      !ctx->player_colors.Apply(frame.frame_meta)) {
    if (!ctx->preview_snapshot_failure_reported.exchange(true, std::memory_order_relaxed))
      g_printerr("HSTREAM_PREVIEW_OVERLAY status=player-colors-unavailable\n");
    return false;
  }
  if (ctx->initParams.color_players || (flags & kPreviewOverlayPlayers)) {
    const auto& results = frame.play_tracker_results;
    for (auto* item = frame.frame_meta->obj_meta_list; item; item = item->next) {
      auto* object = static_cast<NvDsObjectMeta*>(item->data);
      if (!object || !hm::IsPerson(object->class_id, object->obj_label) || object->object_id == UNTRACKED_OBJECT_ID)
        continue;
      const auto matches = [object](const hm::play_tracker::Track& track) {
        return track.tracking_id == object->object_id;
      };
      const bool ignored =
          std::any_of(
              results.size_ignored_tracking_boxes.begin(), results.size_ignored_tracking_boxes.end(), matches) ||
          (results.leftmost_tracking_bbox && matches(*results.leftmost_tracking_bbox)) ||
          (results.rightmost_tracking_bbox && matches(*results.rightmost_tracking_bbox));
      hm::preview_overlay::set_player_ignored(*object, ignored);
    }
  }
  if (flags == 0 || hm::preview_overlay::find_overlay_snapshot_meta(frame.frame_meta))
    return true;

  const bool include_players = (flags & kPreviewOverlayPlayers) != 0;
  const bool include_play = (flags & kPreviewOverlayPlay) != 0;
  bool attached = false;
  if (include_play && !ctx->draw.load(std::memory_order_relaxed)) {
    // Generate preview play geometry against a shallow frame-meta facade. The
    // PlotContext-owned display metas are returned to the batch pool after
    // they have been copied into the immutable snapshot, and the real frame's
    // production display-meta list is never changed.
    NvDsFrameMeta preview_frame_meta = *frame.frame_meta;
    preview_frame_meta.display_meta_list = nullptr;
    GstDsPlayTrackerFrame preview_frame = frame;
    preview_frame.frame_meta = &preview_frame_meta;
    if (DsPlayTrackerDrawToDisplayMeta(ctx, preview_frame).ok()) {
      attached = hm::preview_overlay::add_selected_overlay_snapshot_meta(
          frame.frame_meta, include_players, true, preview_frame_meta.display_meta_list);
    }
    while (preview_frame_meta.display_meta_list) {
      auto* display_meta = static_cast<NvDsDisplayMeta*>(preview_frame_meta.display_meta_list->data);
      if (!display_meta)
        break;
      nvds_remove_display_meta_from_frame(&preview_frame_meta, display_meta);
    }
  } else {
    attached = hm::preview_overlay::add_selected_overlay_snapshot_meta(
        frame.frame_meta, include_players, include_play, include_play ? frame.frame_meta->display_meta_list : nullptr);
  }
  if (!attached && !ctx->preview_snapshot_failure_reported.exchange(true, std::memory_order_relaxed)) {
    g_printerr("HSTREAM_PREVIEW_OVERLAY status=snapshot-unavailable\n");
  }
  return attached;
}

void DsPlayTrackerCtxResetTracking(DsPlayTrackerCtx* ctx) {
  if (ctx) {
    ctx->play_trackers.clear();
    ctx->player_colors.Reset();
    ctx->pending_seek_checkpoint.clear();
    ctx->pending_seek_has_tracks = false;
  }
}

absl::Status DsPlayTrackerRestoreCameraSeekState(
    DsPlayTrackerCtx::PlayTracker* tracker,
    const std::string& checkpoint,
    bool retain_checkpoint_tuning,
    bool has_received_tracks) {
  if (!tracker || !tracker->play_tracker)
    return absl::FailedPreconditionError("Camera seek restore requires an initialized tracker");
  auto seed =
      hm::tracking::PrepareCameraSeekState(checkpoint, tracker->play_tracker->snapshot(), retain_checkpoint_tuning);
  if (!seed.ok())
    return seed.status();
  auto restored = hm::play_tracker::PlayTracker::from_snapshot(*seed);
  if (retain_checkpoint_tuning) {
    tracker->play_tracker_config = seed->config;
    for (size_t i = 0; i < seed->living_boxes.size(); ++i)
      tracker->play_tracker_config.living_boxes[i] = seed->living_boxes[i].config;
    // The engine keeps a live overshoot delay and ratio beside its
    // configuration. A later update that sets one of the two takes the other
    // from this record.
    auto& detector = tracker->play_tracker_config.play_detector;
    if (seed->detector.overshoot_stop_delay_override)
      detector.overshoot_stop_delay_count = *seed->detector.overshoot_stop_delay_override;
    if (seed->detector.overshoot_scale_override)
      detector.overshoot_scale_speed_ratio = *seed->detector.overshoot_scale_override;
  }
  tracker->play_tracker = std::move(restored);
  tracker->overlay_history.Reset();
  tracker->rink_guide.reset();
  tracker->rink_width = 0;
  tracker->has_received_tracks = has_received_tracks;
  return absl::OkStatus();
}

absl::StatusOr<DsPlayTrackerCtx::PlayTracker> DsPlayTrackerCreateCpuTracker(
    const hm::BBox& arena,
    const YAML::Node& yaml,
    std::optional<gst_hm_playtracker::CameraGeometry> geometry) {
  try {
    DsPlayTrackerCtx::PlayTracker result;
    result.play_tracker_config = gst_hm_playtracker::create_play_tracker_config(arena, yaml, true, geometry);
    // Archived replay configs predate role filtering; their observations were already selected.
    result.ignore_referees = yaml["ignore-referees"] && yaml["ignore-referees"].as<bool>();
    result.ignore_goalies = yaml["ignore-goalies"] && yaml["ignore-goalies"].as<bool>();
    result.base_play_tracker_config = gst_hm_playtracker::create_play_tracker_config(arena, yaml, false, geometry);
    if (!result.base_play_tracker_config.living_boxes.empty()) {
      const int zoom =
          yaml["zoom-in-aggressiveness"] ? yaml["zoom-in-aggressiveness"].as<int>() : kDefaultZoomInAggressiveness;
      auto& follower = result.base_play_tracker_config.living_boxes.back();
      const float multiplier = DsPlayTrackerZoomInThresholdMultiplier(zoom);
      follower.size_ratio_thresh_shrink_dw /= multiplier;
      follower.size_ratio_thresh_shrink_dh /= multiplier;
    }
    result.play_tracker = std::make_unique<hm::play_tracker::PlayTracker>(arena, result.play_tracker_config);
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

absl::Status DsPlayTrackerApplyCpuRuntimeTuning(
    DsPlayTrackerCtx::PlayTracker* tracker,
    const DsPlayTrackerRuntimeTuning& tuning) {
  return gst_hm_playtracker::apply_runtime_tuning_to_tracker(tracker, tuning);
}

hm::play_tracker::PlayTrackerResults DsPlayTrackerStepCpu(
    DsPlayTrackerCtx::PlayTracker* tracker,
    std::vector<size_t> ids,
    std::vector<hm::BBox> boxes,
    std::optional<int> largest_count) {
  if (boxes.empty() && !tracker->has_received_tracks)
    return {};
  if (!boxes.empty())
    tracker->has_received_tracks = true;
  auto results = tracker->play_tracker->forward(ids, boxes, false, largest_count);
  tracker->overlay_history.Update(*tracker->play_tracker, tracker->play_tracker_config);
  return results;
}

DsPlayTrackerReplayInput DsPlayTrackerCaptureReplayInput(
    const DsPlayTrackerCtx::PlayTracker& tracker,
    const hm::BBox& arena,
    const std::vector<size_t>& ids,
    const std::vector<hm::BBox>& boxes,
    bool checkpoint) {
  DsPlayTrackerReplayInput result;
  result.arena = arena;
  result.tracking_ids = ids;
  result.tracking_boxes = boxes;
  result.has_received_tracks = tracker.has_received_tracks;
  result.stepped = tracker.has_received_tracks || !boxes.empty();
  if (checkpoint) {
    result.checkpoint = hm::play_tracker::serialize_snapshot(tracker.play_tracker->snapshot());
    hm::play_tracker::PlayTracker base(arena, tracker.base_play_tracker_config);
    result.base_checkpoint = hm::play_tracker::serialize_snapshot(base.snapshot());
  }
  return result;
}

bool DsPlayTrackerProcessFrame(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame, cudaStream_t stream) {
  frame.native_program.reset();
  frame.processing_error = absl::OkStatus();
  // Tracks and mask bounds share original-panorama coordinates. Reference
  // tuning is converted once using the unpadded rink extent and caps cadence.

  DsPlayTrackerCtx::PlayTracker* play_tracker_ctx{nullptr};

  if (!gst_hm_playtracker::has_play_tracker(ctx, frame.frame_meta->source_id)) {
    ctx->rink_box = hm::BBox(0, 0, 0, 0);
    ctx->arena_box = hm::BBox(0, 0, frame.frame_meta->source_frame_width, frame.frame_meta->source_frame_height);
#ifdef HAS_NVDS_CUSTOMUSERMETA
    const hm::fieldmask::FieldMaskPayload* fieldmask_payload =
        hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(frame.frame_meta);
    if (fieldmask_payload) {
      const cv::Rect2i& field_box = fieldmask_payload->field_box();
      ctx->rink_box = hm::BBox(field_box.x, field_box.y, field_box.x + field_box.width, field_box.y + field_box.height);
      ctx->arena_box = gst_hm_playtracker::program_camera_arena(
          ctx->arena_box,
          hm::BBox(field_box.x, field_box.y, field_box.x + field_box.width, field_box.y + field_box.height));
#if 0 && !defined(NDEBUG)
      plot_context.plot_rect(
          ctx->arena_box,
          20,
          hm::utils::ColorRGB{0, 255, 128});
#endif
    }
#endif
    if (!gst_hm_playtracker::get_or_create_play_tracker(ctx, frame.frame_meta->source_id, ctx->arena_box)) {
      frame.processing_error = absl::FailedPreconditionError(
          "Camera initialization failed: valid rink-mask extents, frame rate and reference configuration are required");
      return false;
    }
    play_tracker_ctx = &ctx->play_trackers.at(frame.frame_meta->source_id);
  } else {
    play_tracker_ctx = &ctx->play_trackers.at(frame.frame_meta->source_id);
  }
  if (!play_tracker_ctx || !play_tracker_ctx->play_tracker) {
    return false;
  }
  if (!ctx->pending_seek_checkpoint.empty()) {
    const auto restored = DsPlayTrackerRestoreCameraSeekState(
        play_tracker_ctx, ctx->pending_seek_checkpoint, true, ctx->pending_seek_has_tracks);
    if (!restored.ok()) {
      frame.processing_error = restored;
      return false;
    }
    ctx->pending_seek_checkpoint.clear();
  }
  const auto& rink_setup = ctx->initParams.rink_camera;
  if (rink_setup.map) {
    auto& tracker = *play_tracker_ctx;
    if (tracker.play_tracker_config.living_boxes.size() < 2) {
      frame.processing_error =
          absl::FailedPreconditionError("Rink-aware framing requires separate fast and follower camera boxes");
      return false;
    }
    const auto* generation = hm::stitching::find_stitched_output_generation_meta(frame.frame_meta);
    const std::string empty;
    const auto& identity = generation ? generation->generation() : empty;
    const unsigned width = frame.frame_meta->source_frame_width, height = frame.frame_meta->source_frame_height;
    if (!tracker.rink_guide || tracker.rink_generation != identity || tracker.rink_width != width ||
        tracker.rink_height != height || frame.frame_meta->frame_num < tracker.rink_frame) {
      tracker.rink_generation = identity;
      tracker.rink_width = width;
      tracker.rink_height = height;
      tracker.rink_guide.reset();
      const auto rotation = rink_setup.map->OutputRotation(identity, width, height);
      if (!rotation) {
        frame.processing_error = absl::FailedPreconditionError(
            "Rink-aware framing stopped: the saved rink map does not match the live calibration or output. "
            "Review and save the rink map, or turn off rink-aware framing.");
        return false;
      }
      tracker.rink_guide =
          std::make_unique<hm::playtracker_replay::RinkCameraGuide>(rink_setup, *rotation, width, height);
      g_print("HSTREAM_RINK_CAMERA status=ready message=Program framing enabled for this calibration\n");
    }
    tracker.rink_frame = frame.frame_meta->frame_num;
    if (frame.frame_meta->buf_pts == GST_CLOCK_TIME_NONE) {
      tracker.rink_guide.reset();
      frame.processing_error =
          absl::FailedPreconditionError("Rink-aware framing stopped: source timestamps are unavailable");
      return false;
    }
  }
  std::vector<size_t> tracking_ids;
  std::vector<hm::BBox> tracking_boxes;
  std::vector<bool> role_keep;
  std::optional<std::array<hm::playtracker_replay::RinkCameraGuide::Track, 256>> rink_tracks;
  if (ctx->initParams.rink_camera.map)
    rink_tracks.emplace();
  size_t rink_count = 0;

  const std::size_t object_count = g_list_length(frame.frame_meta->obj_meta_list);
  tracking_ids.reserve(object_count);
  tracking_boxes.reserve(object_count);

  // assert(frame.frame_meta->pipeline_width && frame.frame_meta->pipeline_height);

  ScaleXY scale_xy = get_scale_xy(frame);
  const auto& scale_x = scale_xy.scale_x;
  const auto& scale_y = scale_xy.scale_y;

  for (NvDsMetaList* l_obj = frame.frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
    NvDsObjectMeta* obj_meta = (NvDsObjectMeta*)(l_obj->data);
    if (!hm::IsPerson(obj_meta->class_id, obj_meta->obj_label)) {
      continue;
    }
    if (obj_meta->object_id == UNTRACKED_OBJECT_ID) {
      // ignore untracked objects
      continue;
    }
    const NvDsComp_BboxInfo& tracker_bbox_info = obj_meta->tracker_bbox_info;
    tracking_boxes.emplace_back(
        hm::BBox(
            tracker_bbox_info.org_bbox_coords.left * scale_x,
            tracker_bbox_info.org_bbox_coords.top * scale_y,
            (tracker_bbox_info.org_bbox_coords.left + tracker_bbox_info.org_bbox_coords.width) * scale_x,
            (tracker_bbox_info.org_bbox_coords.top + tracker_bbox_info.org_bbox_coords.height) * scale_y));
    size_t tracking_id = obj_meta->object_id;
    tracking_ids.push_back(tracking_id);
    role_keep.push_back(
        !((play_tracker_ctx->ignore_referees && hm::IsReferee(obj_meta->obj_label)) ||
          (play_tracker_ctx->ignore_goalies && hm::IsGoalie(obj_meta->obj_label))));
    if (role_keep.back() && rink_tracks && rink_count < rink_tracks->size())
      (*rink_tracks)[rink_count++] = {tracking_id, tracking_boxes.back(), false};
  }

  // Preserve the exact pre-role TLBR floats; independently scaled telemetry
  // widths cannot reconstruct them at near area ties.
  std::vector<size_t> ranking_ids;
  std::vector<hm::BBox> ranking_boxes;
  if (frame.capture_replay) {
    ranking_ids = tracking_ids;
    ranking_boxes = tracking_boxes;
  }
  const int largest_count =
      hm::tracking::FilterCameraRoles(tracking_ids, tracking_boxes, role_keep, play_tracker_ctx->play_tracker_config);
  if (frame.capture_replay) {
    try {
      frame.replay_input = DsPlayTrackerCaptureReplayInput(
          *play_tracker_ctx, ctx->arena_box, tracking_ids, tracking_boxes, frame.checkpoint_replay);
      frame.replay_input->ranking_ids = std::move(ranking_ids);
      frame.replay_input->ranking_boxes = std::move(ranking_boxes);
    } catch (const std::exception& error) {
      g_printerr("Could not capture playtracker replay state: %s\n", error.what());
      return false;
    }
  }
  if (tracking_boxes.empty() && !play_tracker_ctx->has_received_tracks) {
    // Keep the frame and defer tracker initialization until real tracks
    // arrive. Empty results intentionally leave playcropper on its centered,
    // aspect-correct fallback instead of stretching a synthetic full-frame
    // box into the Program output.
    frame.play_tracker_results = {};
    DsPlayTrackerAttachPreviewSnapshot(ctx, frame);
    return true;
  }

  frame.play_tracker_results =
      DsPlayTrackerStepCpu(play_tracker_ctx, std::move(tracking_ids), std::move(tracking_boxes), largest_count);
  if (rink_setup.map) {
    auto& tracker = *play_tracker_ctx;
    if (tracker.rink_guide) {
      auto& results = frame.play_tracker_results;
      for (size_t i = 0; i < rink_count; ++i) {
        const auto matches = [&](const auto& track) { return track.tracking_id == (*rink_tracks)[i].id; };
        (*rink_tracks)[i].ignored =
            std::any_of(
                results.size_ignored_tracking_boxes.begin(), results.size_ignored_tracking_boxes.end(), matches) ||
            (results.leftmost_tracking_bbox && matches(*results.leftmost_tracking_bbox)) ||
            (results.rightmost_tracking_bbox && matches(*results.rightmost_tracking_bbox));
      }
      const auto& cluster = results.final_cluster_box;
      const auto selected =
          cluster.width() > 0 && cluster.height() > 0 ? std::optional<hm::BBox>(cluster) : std::nullopt;
      frame.native_program = results.tracking_boxes.back();
      hm::playtracker_replay::RinkCameraInfo info;
      results.tracking_boxes.back() = tracker.rink_guide->Step(
          frame.frame_meta->buf_pts,
          *frame.native_program,
          ctx->arena_box,
          selected,
          rink_tracks->data(),
          rink_count,
          &info);
    }
  }
  // A camera planned over the recording this run replays takes the follower's place. The native policy still
  // steps, so its state, its drawing and the play target the plan was made from stay what they are; the box it
  // would have shown is kept as the native Program box, as under rink framing, which no launch runs beside a
  // plan.
  if (const auto* planned = hm::planned_camera::find_meta(frame.frame_meta)) {
    auto& boxes = frame.play_tracker_results.tracking_boxes;
    // With one box the policy's last box is its play target, which the plan was made from and does not replace.
    if (boxes.size() < 2) {
      frame.processing_error =
          absl::FailedPreconditionError("The look-ahead camera requires separate fast and follower camera boxes");
      return false;
    }
    frame.native_program = boxes.back();
    boxes.back() =
        hm::BBox(planned->left, planned->top, planned->left + planned->width, planned->top + planned->height);
  } else if (ctx->initParams.look_ahead_camera) {
    // Never the follower in its place: the run was asked for the planned camera.
    frame.processing_error = absl::FailedPreconditionError(
        "Look-ahead camera stopped: the recording gives this frame no planned camera. Capture the telemetry "
        "again, or turn the look-ahead camera off.");
    return false;
  }
  if (ctx->draw.load(std::memory_order_relaxed)) {
    if (!DsPlayTrackerDrawToDisplayMeta(ctx, frame).ok()) {
      return false;
    }
  }
  DsPlayTrackerAttachPreviewSnapshot(ctx, frame);
  DsPlayTrackerAttachMetadataFullFrame(frame.frame_meta, frame.play_tracker_results);
  return true;
}

absl::Status DsPlayTrackerDrawToDisplayMeta(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame) {
  return DsPlayTrackerDrawCpuToDisplayMeta(ctx->play_trackers[frame.frame_meta->source_id], ctx->arena_box, frame);
}

absl::Status DsPlayTrackerDrawCpuToDisplayMeta(
    const DsPlayTrackerCtx::PlayTracker& play_tracker_ctx,
    const hm::BBox& arena,
    GstDsPlayTrackerFrame& frame) {
  if (!play_tracker_ctx.play_tracker)
    return absl::OkStatus();
  namespace overlay = gst_hm_playtracker::overlay;
  // The tracker works in source-frame coordinates; drawing is on the pipeline image.
  const ScaleXY scale_xy = get_scale_xy(frame);
  const float width = frame.input_surf_params->width, height = frame.input_surf_params->height;
  overlay::View view;
  view.arena = arena;
  view.draw_arena = arena.left > 0 || arena.top > 0 || arena.width() < frame.frame_meta->source_frame_width ||
      arena.height() < frame.frame_meta->source_frame_height;
  view.scale_x = static_cast<float>(1.0 / scale_xy.scale_x);
  view.scale_y = static_cast<float>(1.0 / scale_xy.scale_y);
  const overlay::Drawing drawing = overlay::Build(
      *play_tracker_ctx.play_tracker,
      play_tracker_ctx.play_tracker_config,
      frame.play_tracker_results,
      play_tracker_ctx.overlay_history,
      view);

  const auto color = [](const overlay::Color& value) {
    return hm::utils::ColorRGBA{value.r, value.g, value.b, value.a};
  };
  hm::utils::PlotContext plotter(frame.frame_meta, "");
  for (const auto& rect : drawing.rects) {
    // Rectangle metadata is not clipped downstream.
    const hm::BBox box(
        std::clamp(rect.box.left, 0.0F, width),
        std::clamp(rect.box.top, 0.0F, height),
        std::clamp(rect.box.right, 0.0F, width),
        std::clamp(rect.box.bottom, 0.0F, height));
    if (!(box.right > box.left) || !(box.bottom > box.top))
      continue;
    plotter.plot_rect(
        box,
        static_cast<int>(std::lround(rect.border)),
        color(rect.color),
        rect.fill.a ? std::optional<hm::utils::ColorT>(color(rect.fill)) : std::nullopt);
  }
  for (const auto& line : drawing.lines)
    plotter.plot_line(line.from, line.to, std::max(1, static_cast<int>(std::lround(line.width))), color(line.color));
  for (const auto& circle : drawing.circles) {
    // Circle metadata is unsigned.
    if (!(circle.center.x >= 0) || !(circle.center.y >= 0) || circle.center.x > width || circle.center.y > height ||
        !(circle.radius >= 1))
      continue;
    const int radius = static_cast<int>(std::lround(circle.radius));
    // A disc is a ring as thick as its radius to renderers without a fill.
    plotter.plot_circle(
        circle.center,
        radius,
        circle.fill.a == 255 ? radius : 3,
        color(circle.color),
        circle.fill.a ? std::optional<hm::utils::ColorT>(color(circle.fill)) : std::nullopt);
  }
  return absl::OkStatus();
}

/**
 * Attach metadata for the full frame. We will be adding a new metadata.
 */
void DsPlayTrackerAttachMetadataFullFrame(
    NvDsFrameMeta* frame_meta,
    const hm::play_tracker::PlayTrackerResults& play_results) {
  NvDsBatchMeta* batch_meta = frame_meta->base_meta.batch_meta;
  NvDsObjectMeta* object_meta = NULL;

  size_t adder = 0;
  // Start with base vlass id being the last following box
  for (int64_t i = play_results.tracking_boxes.size() - 1; i >= 0; --i, ++adder) {
    const hm::BBox& tracking_box = play_results.tracking_boxes[i];
    object_meta = nvds_acquire_obj_meta_from_pool(batch_meta);
    object_meta->class_id = DsPlayTrackerInitParams::kPlayBoxClassIdBase + adder;

    NvOSD_RectParams& rect_params = object_meta->rect_params;

    // Assign bounding box coordinates
    rect_params.left = tracking_box.left;
    rect_params.top = tracking_box.top;
    rect_params.width = tracking_box.width();
    rect_params.height = tracking_box.height();

    rect_params.border_width = 0;
    rect_params.border_color = (NvOSD_ColorParams){1, 1, 0, 1};

    object_meta->object_id = UNTRACKED_OBJECT_ID;

    nvds_add_obj_meta_to_frame(frame_meta, object_meta, NULL);
  }
}

void DsPlayTrackerCtxDeinit(DsPlayTrackerCtx* ctx) {
  if (ctx) {
    ctx->play_trackers.clear();
    delete ctx;
  }
}
