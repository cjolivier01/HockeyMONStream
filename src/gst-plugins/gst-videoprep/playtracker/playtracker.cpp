#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker.h"
#if defined(HSTREAM_USE_HIP)
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/PackedHipSurface.h"
#else
#include <cuda_runtime.h>
#endif
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CudaStreamCompletionFence.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker_payload.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/common/PersonRoles.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/TempFile.h"
#include "hstream/src/libs/draw_display/DrawDisplayMeta.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/tracking/CameraSeekState.h"
#include "nvbufsurface.h"
#include "nvdsmeta.h"

#include <assert.h>
#include <unistd.h>
#include <yaml-cpp/node/parse.h>

namespace hm {
namespace playtracker {
namespace {

#ifdef HSTREAM_USE_HIP
absl::Status ValidateCameraBatch(const NvDsBatchMeta* batch, const NvBufSurface* surface, guint gpu_id, bool draw) {
  if (!batch || !surface || !surface->surfaceList || surface->gpuId != gpu_id ||
      dsbase::SdkEnumCode(surface->memType) != NVBUF_MEM_CUDA_DEVICE || !surface->numFilled ||
      surface->numFilled > surface->batchSize || surface->numFilled != batch->num_frames_in_batch ||
      (batch->max_frames_in_batch && surface->numFilled > batch->max_frames_in_batch))
    return absl::InvalidArgumentError("Camera policy requires a filled batch on the configured HIP device");

  // Single-panorama playback needs no allocation. Validate the entire list before
  // advancing any camera or writing display pixels, also for multi-frame batches.
  std::vector<bool> visited(surface->numFilled > 1 ? surface->numFilled : 0);
  unsigned count = 0;
  for (auto* node = batch->frame_meta_list; node; node = node->next) {
    const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
    if (++count > surface->numFilled || !frame || frame->base_meta.batch_meta != batch ||
        frame->batch_id >= surface->numFilled || (!visited.empty() && visited[frame->batch_id]))
      return absl::InvalidArgumentError("Missing, duplicate or foreign camera frame slot");
    if (!visited.empty())
      visited[frame->batch_id] = true;
    const auto& entry = surface->surfaceList[frame->batch_id];
    if (!entry.width || !entry.height || entry.width >= (1u << 24) || entry.height >= (1u << 24) ||
        !frame->source_frame_width || !frame->source_frame_height)
      return absl::InvalidArgumentError("Invalid camera frame dimensions");
    if (draw) {
      const auto packed = gpu::DescribePackedHipEntry(entry);
      if (!packed.ok() || packed->format != gpu::PixelFormat::kRgba8 ||
          !gpu::ValidateImage({entry.dataPtr, nullptr, entry.pitch, 0, packed->width, packed->height, packed->format}))
        return absl::InvalidArgumentError("Camera drawing requires an aligned pitched RGBA surface");
      HM_RETURN_IF_ERROR(gpu::ValidatePackedHipStorage(entry, gpu_id));
    }
  }
  if (count != surface->numFilled)
    return absl::InvalidArgumentError("Missing camera frame metadata");
  return absl::OkStatus();
}
#endif

absl::Status rearm_camera_seek_state(GstBaseTransform* element, DsPlayTrackerCtx* context) {
  // The app retains this immutable handoff until the first post-seek output.
  // Duplicate under GObject's data lock because acknowledgement can release it
  // on the main context while caps or a positioning flush rebuilds this one.
  std::unique_ptr<tracking::CameraSeekState> handoff(
      element ? static_cast<tracking::CameraSeekState*>(g_object_dup_data(
                    G_OBJECT(element),
                    tracking::kCameraSeekState,
                    [](gpointer value, gpointer) -> gpointer {
                      if (!value)
                        return nullptr;
                      const auto* state = static_cast<const tracking::CameraSeekState*>(value);
                      if (state->checkpoint.size() <= tracking::kMaximumCameraSeekStateBytes)
                        return new tracking::CameraSeekState(*state);
                      auto rejected = std::make_unique<tracking::CameraSeekState>();
                      rejected->status =
                          absl::ResourceExhaustedError("Camera seek checkpoint exceeds its metadata bound");
                      return rejected.release();
                    },
                    nullptr))
              : nullptr);
  if (!handoff)
    return absl::OkStatus();
  HM_RETURN_IF_ERROR(handoff->status);
  context->pending_seek_checkpoint = std::move(handoff->checkpoint);
  context->pending_seek_has_tracks = handoff->has_received_tracks;
  return absl::OkStatus();
}

bool parse_finite_float(const std::string& value, float* out) {
  if (!out || value.empty()) {
    return false;
  }
  char* end = nullptr;
  errno = 0;
  const float parsed = std::strtof(value.c_str(), &end);
  if (value.c_str() == end || errno == ERANGE || !std::isfinite(parsed)) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  if (!end || *end != '\0') {
    return false;
  }
  *out = parsed;
  return true;
}

std::string runtime_tuning_group(const DsPlayTrackerRuntimeTuning& tuning) {
  std::ostringstream group;
  group << tuning.apply_to_fast_box << ':' << tuning.apply_to_follower_box << ':' << tuning.update_motion_tuning;
  auto append_field = [&group](const char* name, bool present) {
    if (present) {
      group << ':' << name;
    }
  };
  append_field("stop-on-dir-change-delay", tuning.stop_on_dir_change_delay.has_value());
  append_field("cancel-on-opposite", tuning.cancel_on_opposite.has_value());
  append_field("cancel-hysteresis-frames", tuning.cancel_hysteresis_frames.has_value());
  append_field("stop-delay-cooldown-frames", tuning.stop_delay_cooldown_frames.has_value());
  append_field("post-nonstop-stop-delay-count", tuning.post_nonstop_stop_delay_count.has_value());
  append_field("time-to-dest-speed-limit-frames", tuning.time_to_dest_speed_limit_frames.has_value());
  append_field("overshoot-stop-delay-count", tuning.overshoot_stop_delay_count.has_value());
  append_field("overshoot-scale-speed-ratio", tuning.overshoot_scale_speed_ratio.has_value());
  append_field("min-considered-group-velocity", tuning.min_considered_group_velocity.has_value());
  append_field("group-ratio-threshold", tuning.group_ratio_threshold.has_value());
  append_field("breakaway-edge-bias", tuning.breakaway_edge_bias.has_value());
  append_field("group-velocity-speed-ratio", tuning.group_velocity_speed_ratio.has_value());
  append_field("scale-speed-constraints", tuning.scale_speed_constraints.has_value());
  append_field("nonstop-delay-count", tuning.nonstop_delay_count.has_value());
  append_field("max-speed-x", tuning.max_speed_x.has_value());
  append_field("max-speed-y", tuning.max_speed_y.has_value());
  append_field("max-accel-x", tuning.max_accel_x.has_value());
  append_field("max-accel-y", tuning.max_accel_y.has_value());
  append_field("zoom-in-aggressiveness", tuning.zoom_in_aggressiveness.has_value());
  append_field("scale-dest-width", tuning.scale_dest_width.has_value());
  append_field("scale-dest-height", tuning.scale_dest_height.has_value());
  append_field("arena-angle-from-vertical", tuning.arena_angle_from_vertical.has_value());
  append_field("dynamic-acceleration-scaling", tuning.dynamic_acceleration_scaling.has_value());
  return group.str();
}

DsPlayTrackerRuntimeTuning camera_geometry_tuning(
    std::optional<float> angle,
    std::optional<float> dynamic_acceleration_scaling,
    bool apply_to_fast_box,
    bool apply_to_follower_box) {
  DsPlayTrackerRuntimeTuning tuning;
  tuning.apply_to_fast_box = apply_to_fast_box;
  tuning.apply_to_follower_box = apply_to_follower_box;
  tuning.update_motion_tuning = false;
  tuning.arena_angle_from_vertical = angle;
  tuning.dynamic_acceleration_scaling = dynamic_acceleration_scaling;
  return tuning;
}

} // namespace

PlayTrackerPriv::~PlayTrackerPriv() {
  Shutdown();
  // Only hstream-cli's post-NULL finalization action may authorize a
  // successful commit. If teardown bypasses that action, retain a failed,
  // unpublished generation rather than trusting an earlier local EOS.
  if (telemetry_csv_.active()) {
    telemetry_csv_.MarkRunOutcome(TelemetryRunOutcome::kFailed);
  }
  telemetry_csv_.Stop();
  std::lock_guard<std::mutex> lk(context_mu_);
  if (pt_context_) {
    DsPlayTrackerCtxDeinit(pt_context_);
    pt_context_ = nullptr;
  }
}

void PlayTrackerPriv::Shutdown() {
  // Stop the frame worker before hstream-cli decides whether the pipeline-wide
  // NULL transition succeeded. The app invokes the explicit finalization
  // property only after that transition, so a later child-element stop failure
  // cannot race behind an already committed telemetry generation.
  Super::Shutdown();
  // The retiring element is retained by the seek owner through NULL. Capture
  // only after its worker has stopped; ordinary Stop and calibration teardown
  // do not request or serialize camera state.
  if (m_element && g_object_steal_data(G_OBJECT(m_element), tracking::kCaptureCameraSeekState)) {
    auto handoff = std::make_unique<tracking::CameraSeekState>();
    {
      std::lock_guard<std::mutex> lock(context_mu_);
      if (pt_context_ && !pt_context_->play_trackers.empty()) {
        if (pt_context_->play_trackers.size() != 1) {
          handoff->status = absl::FailedPreconditionError("Camera seek requires one play tracker");
        } else {
          const auto& tracker = pt_context_->play_trackers.begin()->second;
          auto captured = tracker.play_tracker
              ? tracking::CaptureCameraSeekState(*tracker.play_tracker)
              : absl::StatusOr<std::string>(absl::FailedPreconditionError("Camera tracker has no policy state"));
          if (captured.ok()) {
            handoff->checkpoint = std::move(*captured);
            handoff->has_received_tracks = tracker.has_received_tracks;
          } else {
            handoff->status = captured.status();
          }
        }
      }
    }
    g_object_set_data_full(G_OBJECT(m_element), tracking::kCameraSeekState, handoff.release(), [](gpointer value) {
      delete static_cast<tracking::CameraSeekState*>(value);
    });
  }
  telemetry_shutdown_ready_.store(true, std::memory_order_release);
}

absl::Status PlayTrackerPriv::PreCapsInit(DSCustom_CreateParams* params) {
  // A seek may retire PLAYING before caps initialized a camera context.
  m_element = params->m_element;
  return Super::PreCapsInit(params);
};

absl::Status PlayTrackerPriv::PostCapsInit(DSCustom_CreateParams* params) {
  int fps_n = 0, fps_d = 0;
  if (!params->m_inCaps ||
      !gst_structure_get_fraction(gst_caps_get_structure(params->m_inCaps, 0), "framerate", &fps_n, &fps_d) ||
      fps_n <= 0 || fps_d <= 0)
    return absl::InvalidArgumentError("Play tracking requires a positive negotiated frame rate");
  init_params_.fps = double(fps_n) / fps_d;

  // Transform In-Place (but still asynchronously)
  m_transformMode = false;
  // No buffers for us
  params->m_bufferPoolConfig.max_buffers = 0;

  if (params->config_file && play_tracker_config_source_file_.empty()) {
    play_tracker_config_source_file_ = params->config_file;
  }
  if (play_tracker_config_source_file_.empty()) {
    play_tracker_config_source_file_ = init_params_.play_tracker_config_file;
  }
  if (play_tracker_config_source_contents_.empty()) {
    play_tracker_config_source_contents_ = ReadTelemetryConfigArtifact(play_tracker_config_source_file_);
  }
  if (play_tracker_config_source_contents_.empty()) {
    return absl::InvalidArgumentError(
        absl::StrCat(
            "could not read non-empty vpplaytracker base configuration snapshot: ", play_tracker_config_source_file_));
  }

  init_params_.rink_camera.map.reset();
  if (rink_camera_enabled_) {
    if (!init_params_.rink_camera.settings.anticipate && !init_params_.rink_camera.settings.frame_goals &&
        !init_params_.rink_camera.settings.adaptive_zoom)
      return absl::FailedPreconditionError("Select a rink-framing adjustment or turn off rink-aware framing");
    // The map's check asks for the game's admission without waiting. The plugin this runs in (videoprep) links a copy
    // of the game operation library of its own, so the pipeline's look at the operation record, which holds the shared
    // admission for a moment every 0.4 s while a stage's loop runs, refuses it like any other holder, where the caps
    // are set then, as when a seek recreates the pipeline. A refusal here ends the launch, so each lock request of the
    // check is asked again at the lock, for two seconds of refusals in all: a look is over in milliseconds, or in a
    // tenth of a second where the file server is slow, and a holder that stays is still reported.
    auto prepared = rink_camera_game_directory_.empty()
        ? absl::StatusOr<std::shared_ptr<const hm::stitching::PlaybackRinkMap>>(
              absl::FailedPreconditionError("Program game directory is unavailable"))
        : hm::stitching::LoadPlaybackRinkMapWhenFree(rink_camera_game_directory_, std::chrono::seconds(2));
    if (prepared.ok()) {
      init_params_.rink_camera.map = std::move(*prepared);
      g_print(
          "HSTREAM_RINK_CAMERA status=prepared message=Reviewed map prepared; waiting for matching Program frames\n");
    } else {
      return absl::FailedPreconditionError(
          absl::StrCat(
              "Rink-aware framing cannot start: ",
              prepared.status().message(),
              ". Review and save the rink map, or turn off rink-aware framing."));
    }
  }

  {
    std::lock_guard<std::mutex> lk(context_mu_);
    HM_RETURN_IF_ERROR(ReloadContextFromConfig(play_tracker_config_source_contents_));
  }
  const absl::Status status = Super::PostCapsInit(params);
  if (!status.ok()) {
    return status;
  }
  if (init_params_.look_ahead_camera) {
    // This run's Program camera is the planned one. A managed run says so in its manifest, and publishes under
    // the label's `lookahead` form.
    try {
      hm::publication::SetCameraPlanned();
    } catch (const std::exception& error) {
      return absl::InternalError(error.what());
    }
  }
  if (!telemetry_csv_dir_.empty()) {
    // Caps renegotiation can replace this implementation before its first
    // frame. The element retains the exact prior writer across that replacement.
    const auto* previous_path = m_element
        ? static_cast<const gchar*>(g_object_get_data(G_OBJECT(m_element), "hstream-telemetry-output-path"))
        : nullptr;
    const std::string previous_telemetry = previous_path ? previous_path : telemetry_csv_.output_manifest();
    telemetry_rink_mask_.release();
    telemetry_canvas_ = {};
    telemetry_geometry_.reset();
    auto startup_events = runtime_tuning_provenance_history_;
    if (init_params_.rink_camera.map) {
      const auto& settings = init_params_.rink_camera.settings;
      startup_events.push_back(
          {"rink-camera",
           "settings",
           absl::StrCat(
               "anticipate=",
               settings.anticipate,
               ";frame-goals=",
               settings.frame_goals,
               ";adaptive-zoom=",
               settings.adaptive_zoom),
           "rink-map.yaml",
           init_params_.rink_camera.map->source_document});
    }
    if (!telemetry_run_configuration_.empty()) {
      startup_events.push_back(
          {"run-configuration",
           "startup",
           "hstream-run-configuration-v1",
           "run-config.yaml",
           telemetry_run_configuration_});
    }
    const absl::Status telemetry_status = telemetry_csv_.Start(
        telemetry_csv_dir_,
        TelemetryConfigArtifact{play_tracker_config_source_file_, play_tracker_config_source_contents_},
        TelemetryConfigArtifact{init_params_.play_tracker_config_file, play_tracker_effective_config_contents_},
        std::move(startup_events),
        2048,
        telemetry_game_id_);
    if (!telemetry_status.ok()) {
      return telemetry_status;
    }
    try {
      if (!previous_telemetry.empty() && previous_telemetry != telemetry_csv_.output_manifest())
        hm::publication::RetireOutput(previous_telemetry, /*require_empty_telemetry=*/true);
      hm::publication::RegisterOutput(telemetry_csv_.output_manifest(), "telemetry");
      if (m_element) {
        g_object_set_data_full(
            G_OBJECT(m_element),
            "hstream-telemetry-output-path",
            g_strdup(telemetry_csv_.output_manifest().c_str()),
            g_free);
      }
    } catch (const std::exception& error) {
      return absl::InternalError(error.what());
    }
    std::cout << "Playtracker telemetry database: " << telemetry_csv_.output_manifest() << std::endl;
    std::cout << "HSTREAM_TELEMETRY manifest=" << telemetry_csv_.output_manifest() << std::endl;
  }
  return absl::OkStatus();
}

absl::Status PlayTrackerPriv::ReloadContextFromConfig(const std::string& config_contents) {
  if (play_tracker_config_source_file_.empty()) {
    return absl::NotFoundError("vpplaytracker config-file is not set");
  }

  DsPlayTrackerInitParams next_params = init_params_;
  next_params.owned_objects.clear();
  YAML::Node config;
  try {
    config = YAML::Load(config_contents);
    YAML::Node live_boxes = config["play-tracker"]["live-boxes"];
    if (!live_boxes || !live_boxes.IsSequence()) {
      return absl::InvalidArgumentError("vpplaytracker config missing play-tracker.live-boxes");
    }
    if (live_boxes.size() == 0) {
      return absl::InvalidArgumentError("vpplaytracker config play-tracker.live-boxes must not be empty");
    }
    if (rink_camera_enabled_ && live_boxes.size() < 2)
      return absl::FailedPreconditionError("Rink-aware framing requires separate fast and follower camera boxes");
    const float representative_fixed_edge_rotation_angle =
        0.5f * (fixed_edge_rotation_angle_left_ + fixed_edge_rotation_angle_right_);
    for (YAML::Node box : live_boxes) {
      box["arena-angle-from-vertical"] = std::to_string(representative_fixed_edge_rotation_angle);
    }
    if (live_boxes.size() > 0) {
      live_boxes[live_boxes.size() - 1]["dynamic-acceleration-scaling"] = std::to_string(dynamic_acceleration_scaling_);
    }
  } catch (const std::exception& exc) {
    return absl::InvalidArgumentError(absl::StrCat("failed to load vpplaytracker config: ", exc.what()));
  }
  auto temp_yaml_file = std::make_unique<hm::utils::TempFile>(/*autoRemove=*/true);
  std::ostringstream effective_config;
  effective_config << config;
  const std::string next_effective_config_contents = effective_config.str();
  std::ofstream ofile(temp_yaml_file->getPath());
  ofile << next_effective_config_contents;
  ofile.close();
  if (!ofile) {
    return absl::InternalError("Failed to write generated vpplaytracker runtime config");
  }
  next_params.play_tracker_config_file = temp_yaml_file->getPath();
  next_params.owned_objects.emplace_back(std::move(temp_yaml_file));
  HM_RETURN_IF_ERROR(DsPlayTrackerValidateConfigFile(next_params.play_tracker_config_file));
  DsPlayTrackerCtx* next_context = DsPlayTrackerCtxInit(&next_params);
  if (!next_context) {
    return absl::InternalError("Failed to reload vpplaytracker context");
  }
  const auto seek_status = rearm_camera_seek_state(m_element, next_context);
  if (!seek_status.ok()) {
    DsPlayTrackerCtxDeinit(next_context);
    return seek_status;
  }
  DsPlayTrackerCtxSetPreviewOverlayFlags(next_context, preview_overlay_flags_);
  for (const DsPlayTrackerRuntimeTuning& tuning : runtime_tuning_history_) {
    const absl::Status status = DsPlayTrackerCtxApplyRuntimeTuning(next_context, tuning);
    if (!status.ok()) {
      DsPlayTrackerCtxDeinit(next_context);
      return status;
    }
  }
  if (pt_context_) {
    DsPlayTrackerCtxDeinit(pt_context_);
  }
  init_params_ = std::move(next_params);
  play_tracker_effective_config_contents_ = next_effective_config_contents;
  pt_context_ = next_context;
  ++replay_reset_epoch_;
  replay_checkpoint_pending_ = true;
  return absl::OkStatus();
}

void PlayTrackerPriv::RememberRuntimeTuning(DsPlayTrackerRuntimeTuning tuning, TelemetryConfigEvent provenance) {
  replay_checkpoint_pending_ = true;
  const std::string group = runtime_tuning_group(tuning);
  const auto previous_group = std::find(runtime_tuning_groups_.begin(), runtime_tuning_groups_.end(), group);
  if (previous_group != runtime_tuning_groups_.end()) {
    const size_t index = static_cast<size_t>(std::distance(runtime_tuning_groups_.begin(), previous_group));
    runtime_tuning_groups_.erase(previous_group);
    runtime_tuning_history_.erase(runtime_tuning_history_.begin() + index);
    runtime_tuning_provenance_history_.erase(runtime_tuning_provenance_history_.begin() + index);
  }
  runtime_tuning_groups_.push_back(group);
  runtime_tuning_history_.push_back(std::move(tuning));
  runtime_tuning_provenance_history_.push_back(provenance);
  if (telemetry_csv_.active()) {
    telemetry_csv_.TryRecordConfigEvent(std::move(provenance));
  }
}

std::optional<std::pair<float, float>> PlayTrackerPriv::FixedEdgeRotationAngles() {
  std::lock_guard<std::mutex> lock(rotation_readback_mutex_);
  return rotation_readback_;
}

void PlayTrackerPriv::UpdateRotationReadback() {
  std::lock_guard<std::mutex> lock(rotation_readback_mutex_);
  rotation_readback_ = {fixed_edge_rotation_angle_left_, fixed_edge_rotation_angle_right_};
}

bool PlayTrackerPriv::SetProperty(const Property& prop) {
  std::string key = prop.key;
  std::replace(key.begin(), key.end(), '_', '-');
  if (key.rfind("rink-camera-", 0) == 0) {
    std::lock_guard<std::mutex> lk(context_mu_);
    if (pt_context_)
      return false; // Next-run choices; map preparation never runs on a frame.
    if (key == "rink-camera-game-directory") {
      rink_camera_game_directory_ = prop.value;
      return true;
    }
    if (prop.value != "0" && prop.value != "1" && prop.value != "false" && prop.value != "true")
      return false;
    const bool enabled = prop.value == "1" || prop.value == "true";
    if (key == "rink-camera-enable")
      rink_camera_enabled_ = enabled;
    else if (key == "rink-camera-anticipate")
      init_params_.rink_camera.settings.anticipate = enabled;
    else if (key == "rink-camera-frame-goals")
      init_params_.rink_camera.settings.frame_goals = enabled;
    else if (key == "rink-camera-adaptive-zoom")
      init_params_.rink_camera.settings.adaptive_zoom = enabled;
    else
      return false;
    return true;
  }
  if (key == "look-ahead-camera") {
    // A next-run choice, like rink framing: the plan is made before frames.
    std::lock_guard<std::mutex> lk(context_mu_);
    if (pt_context_ || (prop.value != "0" && prop.value != "1" && prop.value != "false" && prop.value != "true"))
      return false;
    init_params_.look_ahead_camera = prop.value == "1" || prop.value == "true";
    return true;
  }
  auto apply_camera_geometry_locked = [this](const DsPlayTrackerRuntimeTuning& tuning) {
    return !pt_context_ || DsPlayTrackerCtxApplyRuntimeTuning(pt_context_, tuning).ok();
  };
  if (key == "show") {
    // GenerateOutput reads show_ (and the font cache it gates) under this lock.
    std::lock_guard<std::mutex> lk(context_mu_);
    show_ = !!std::atol(prop.value.c_str());
  } else if (key == "draw") {
    // ReloadContextFromConfig rewrites init_params_ under this lock.
    std::lock_guard<std::mutex> lk(context_mu_);
    init_params_.draw = !!std::atol(prop.value.c_str());
  } else if (key == "color-players") {
    init_params_.color_players = std::atoi(prop.value.c_str()) != 0;
    if (pt_context_)
      pt_context_->initParams.color_players = init_params_.color_players;
  } else if (key == "preview-overlay-flags") {
    char* end = nullptr;
    errno = 0;
    const unsigned long parsed = std::strtoul(prop.value.c_str(), &end, 10);
    if (prop.value.empty() || prop.value.c_str() == end || errno == ERANGE || !end || *end != '\0' ||
        parsed > kPreviewOverlayAll) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    preview_overlay_flags_ = static_cast<unsigned>(parsed);
    DsPlayTrackerCtxSetPreviewOverlayFlags(pt_context_, preview_overlay_flags_);
    return true;
  } else if (key == "telemetry-run-config-file") {
    if (telemetry_csv_.active())
      return false;
    const auto contents = ReadTelemetryConfigArtifact(prop.value);
    try {
      const auto archive = YAML::Load(contents);
      if (archive["schema"].as<std::string>() != "hstream-run-configuration-v1" || !archive["resolved"].IsMap())
        return false;
    } catch (const std::exception& error) {
      std::cerr << "Invalid telemetry run configuration archive: " << error.what() << '\n';
      return false;
    }
    telemetry_run_configuration_ = contents;
  } else if (key == "telemetry-game-id") {
    if (telemetry_csv_.active())
      return false;
    telemetry_game_id_ = prop.value;
  } else if (key == "telemetry-csv-dir" || key == "telemetry-db-dir") {
    if (telemetry_csv_.active() && prop.value != telemetry_csv_dir_) {
      std::cerr << "telemetry-csv-dir can only be changed before the pipeline starts" << std::endl;
      return false;
    }
    telemetry_csv_dir_ = prop.value;
  } else if (key == "finalize-telemetry") {
    if (prop.value != "1" || !telemetry_shutdown_ready_.load(std::memory_order_acquire)) {
      std::cerr << "telemetry finalization requires a completed playtracker shutdown" << std::endl;
      return false;
    }
    telemetry_csv_.Stop();
    return !telemetry_csv_.failed();
  } else if (key == "fixed-edge-rotation-angle") {
    float angle = 0.0f;
    if (!parse_finite_float(prop.value, &angle)) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    DsPlayTrackerRuntimeTuning tuning = camera_geometry_tuning(angle, std::nullopt, true, true);
    if (!apply_camera_geometry_locked(tuning)) {
      return false;
    }
    fixed_edge_rotation_angle_left_ = angle;
    fixed_edge_rotation_angle_right_ = angle;
    UpdateRotationReadback();
    RememberRuntimeTuning(
        std::move(tuning), {"property", key, prop.value, /*artifact_stem=*/{}, /*artifact_contents=*/{}});
  } else if (key == "fixed-edge-rotation-angle-left") {
    float angle = 0.0f;
    if (!parse_finite_float(prop.value, &angle)) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    DsPlayTrackerRuntimeTuning tuning =
        camera_geometry_tuning(0.5f * (angle + fixed_edge_rotation_angle_right_), std::nullopt, true, true);
    if (!apply_camera_geometry_locked(tuning)) {
      return false;
    }
    fixed_edge_rotation_angle_left_ = angle;
    UpdateRotationReadback();
    RememberRuntimeTuning(
        std::move(tuning), {"property", key, prop.value, /*artifact_stem=*/{}, /*artifact_contents=*/{}});
  } else if (key == "fixed-edge-rotation-angle-right") {
    float angle = 0.0f;
    if (!parse_finite_float(prop.value, &angle)) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    DsPlayTrackerRuntimeTuning tuning =
        camera_geometry_tuning(0.5f * (fixed_edge_rotation_angle_left_ + angle), std::nullopt, true, true);
    if (!apply_camera_geometry_locked(tuning)) {
      return false;
    }
    fixed_edge_rotation_angle_right_ = angle;
    UpdateRotationReadback();
    RememberRuntimeTuning(
        std::move(tuning), {"property", key, prop.value, /*artifact_stem=*/{}, /*artifact_contents=*/{}});
  } else if (key == "dynamic-acceleration-scaling") {
    float dynamic_acceleration_scaling = 0.0f;
    if (!parse_finite_float(prop.value, &dynamic_acceleration_scaling)) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    DsPlayTrackerRuntimeTuning tuning = camera_geometry_tuning(std::nullopt, dynamic_acceleration_scaling, false, true);
    if (!apply_camera_geometry_locked(tuning)) {
      return false;
    }
    dynamic_acceleration_scaling_ = dynamic_acceleration_scaling;
    RememberRuntimeTuning(
        std::move(tuning), {"property", key, prop.value, /*artifact_stem=*/{}, /*artifact_contents=*/{}});
  } else if (key == "runtime-tuning-config-file") {
    // Parse outside the streaming mutex so disk I/O and YAML conversion never
    // stall GenerateOutput(). Parsing and provenance both consume this one
    // immutable byte snapshot, so a concurrent pathname replacement cannot
    // make the applied policy differ from the recorded artifact.
    const std::string tuning_contents = ReadTelemetryConfigArtifact(prop.value);
    auto tuning = DsPlayTrackerLoadRuntimeTuningContents(tuning_contents);
    if (!tuning.ok()) {
      std::cerr << tuning.status() << std::endl;
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    if (pt_context_) {
      const absl::Status status = DsPlayTrackerCtxApplyRuntimeTuning(pt_context_, *tuning);
      if (!status.ok()) {
        std::cerr << status << std::endl;
        return false;
      }
    }
    RememberRuntimeTuning(*tuning, {"runtime-tuning", key, prop.value, "play_tracker_runtime_tuning", tuning_contents});
    return true;
  } else if (key == "config-file") {
    // Cache one immutable snapshot for both a live reload and the next startup.
    // Runtime tuning uses runtime-tuning-config-file so active history is preserved.
    const std::string config_contents = ReadTelemetryConfigArtifact(prop.value);
    if (config_contents.empty()) {
      return false;
    }
    std::lock_guard<std::mutex> lk(context_mu_);
    const std::string previous_config_source_file = play_tracker_config_source_file_;
    const std::string previous_config_source_contents = play_tracker_config_source_contents_;
    play_tracker_config_source_file_ = prop.value;
    play_tracker_config_source_contents_ = config_contents;
    if (pt_context_) {
      const absl::Status status = ReloadContextFromConfig(config_contents);
      if (!status.ok()) {
        play_tracker_config_source_file_ = previous_config_source_file;
        play_tracker_config_source_contents_ = previous_config_source_contents;
        std::cerr << status << std::endl;
        return false;
      }
    }
    telemetry_csv_.TryRecordConfigEvent({"base-config", key, prop.value, "play_tracker_source", config_contents});
    return true;
  }
  return true;
}

BufferResult PlayTrackerPriv::ProcessBuffer(GstBuffer* inbuf) {
  return Super::ProcessBuffer(inbuf);
}

bool PlayTrackerPriv::HandleEvent(GstEvent* event) {
  const GstStructure* structure = event ? gst_event_get_structure(event) : nullptr;
  if (structure && gst_structure_has_name(structure, "hstream-playtracker-seed")) {
    std::lock_guard<std::mutex> lk(context_mu_);
    const char* checkpoint = gst_structure_get_string(structure, "checkpoint");
    if (!checkpoint || !pt_context_ || pt_context_->play_trackers.size() != 1)
      return false;
    try {
      auto& tracker = pt_context_->play_trackers.begin()->second;
      const auto restored = DsPlayTrackerRestoreCameraSeekState(&tracker, checkpoint);
      if (!restored.ok()) {
        g_printerr("Could not seed play tracker: %s\n", restored.ToString().c_str());
        return false;
      }
      prev_play_tracker_results_ = {};
      for (const auto& box : tracker.play_tracker->snapshot().living_boxes)
        prev_play_tracker_results_.tracking_boxes.push_back(box.bbox);
      frame_counter_ = 0;
      return true;
    } catch (const std::exception& error) {
      g_printerr("Could not seed play tracker: %s\n", error.what());
      return false;
    }
  }
  if (structure && gst_structure_has_name(structure, "hstream-playtracker-telemetry-failed")) {
    telemetry_csv_.MarkRunOutcome(TelemetryRunOutcome::kFailed);
    return Super::HandleEvent(event);
  }
  if (structure && gst_structure_has_name(structure, "hstream-playtracker-telemetry-eos")) {
    telemetry_csv_.MarkRunOutcome(TelemetryRunOutcome::kEndOfStream);
    return Super::HandleEvent(event);
  }
  if (event && GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
    return Super::HandleEvent(event);
  }
  if (event && GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP) {
    // Let the async base worker retire every old-generation frame while the
    // src pad is still flushing, then reset tracking before the new segment.
    // Waiting in the opposite order can deadlock with GenerateOutput(), which
    // owns this same context mutex.
    const bool handled = Super::HandleEvent(event);
    std::lock_guard<std::mutex> lk(context_mu_);
    gboolean preserve = FALSE;
    if (!structure || !gst_structure_get_boolean(structure, "hstream-preserve-playtracker", &preserve) || !preserve) {
      DsPlayTrackerCtxResetTracking(pt_context_);
      prev_play_tracker_results_ = hm::play_tracker::PlayTrackerResults{};
      if (pt_context_) {
        // Non-playlist startup positions sources after an initial preroll.
        // Discard that preroll's camera advancement and reapply the original
        // handoff before the first frame of the positioned source segment.
        const auto seek_status = rearm_camera_seek_state(m_element, pt_context_);
        if (!seek_status.ok()) {
          g_printerr("Could not retain seek camera through source positioning: %s\n", seek_status.ToString().c_str());
          return false;
        }
      }
    } else if (pt_context_) {
      pt_context_->player_colors.Reset();
      for (auto& [source, tracker] : pt_context_->play_trackers) {
        tracker.rink_guide.reset();
        tracker.rink_width = 0;
        auto state = tracker.play_tracker->snapshot();
        state.detector.tracks.clear();
        tracker.play_tracker = hm::play_tracker::PlayTracker::from_snapshot(state);
      }
    }
    frame_counter_ = 0;
    ++telemetry_seek_epoch_;
    ++replay_reset_epoch_;
    replay_checkpoint_pending_ = true;
    telemetry_csv_.TryRecordDiscontinuity(
        {"seek", "flush-stop", std::to_string(telemetry_seek_epoch_), /*artifact_stem=*/{}, /*artifact_contents=*/{}});
    return handled;
  }
  return Super::HandleEvent(event);
}

absl::Status PlayTrackerPriv::GenerateOutput(
    NvDsBatchMeta* batch_meta,
    NvBufSurface* in_surface,
    NvBufSurface* /*out_surface*/) {
  std::lock_guard<std::mutex> lk(context_mu_);
  if (!pt_context_) {
    return absl::FailedPreconditionError("vpplaytracker context is not initialized");
  }
#ifdef HSTREAM_USE_HIP
  HM_RETURN_IF_ERROR(ValidateCameraBatch(batch_meta, in_surface, m_gpuId, show_));
#endif
  videoprep::CudaStreamCompletionFence completion_fence(cuda_stream_);
  GstDsPlayTrackerFrame frame;
  // Building the cache forks fc-list, so acquire it once, and only when we draw.
  if (show_ && !font_cache_) {
    font_cache_ = draw_display::get_or_create_font_cache();
  }
  NvDsFrameMetaList* fl = batch_meta->frame_meta_list;
  while (fl) {
    frame.frame_meta = static_cast<NvDsFrameMeta*>(fl->data);
#ifdef HSTREAM_USE_HIP
    frame.batch_index = frame.frame_meta->batch_id;
#else
    assert(frame.batch_index < in_surface->numFilled);
#endif
    frame.input_surf_params = &in_surface->surfaceList[frame.batch_index];
    TelemetrySample telemetry_sample;
    if (telemetry_csv_.failed())
      return absl::DataLossError("Telemetry database writer failed");
    const bool export_telemetry = telemetry_csv_.active();
    frame.capture_replay = export_telemetry;
    frame.checkpoint_replay = export_telemetry &&
        (replay_checkpoint_pending_ || frame_counter_ % 120 == 0 ||
         pt_context_->play_trackers.count(frame.frame_meta->source_id) == 0);
    frame.replay_input.reset();
    if (export_telemetry) {
      const cv::Size canvas(frame.frame_meta->source_frame_width, frame.frame_meta->source_frame_height);
      if (canvas != telemetry_canvas_) {
        telemetry_canvas_ = canvas;
        frame.checkpoint_replay = true;
      }
#ifdef HAS_NVDS_CUSTOMUSERMETA
      const auto* rink =
          hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(frame.frame_meta);
      const cv::Mat mask = rink ? rink->mask() : cv::Mat();
      if (mask.data != telemetry_rink_mask_.data) {
        // Replay cannot warm up across geometry revisions. Capture the state
        // before the first step using a new mask (including mask removal).
        frame.checkpoint_replay = true;
        telemetry_rink_mask_ = mask;
        telemetry_geometry_.reset();
        if (!mask.empty()) {
          auto geometry = std::make_shared<TelemetryGeometry>();
          geometry->width = mask.cols;
          geometry->height = mask.rows;
          geometry->revision = rink->revision();
          // Share the existing immutable CPU mask. Encode on the writer thread.
          geometry->encode_mask = [mask] {
            std::vector<unsigned char> bytes;
            if (!cv::imencode(".png", mask, bytes))
              throw std::runtime_error("Cannot encode telemetry rink mask");
            return std::string(bytes.begin(), bytes.end());
          };
          telemetry_geometry_ = std::move(geometry);
        }
      }
#endif
      const auto* detection_snapshot = hm::detection_snapshot::find_meta(batch_meta, frame.frame_meta);
      if (!detection_snapshot) {
        return absl::DataLossError("primary detection snapshot missing from a frame during lossless telemetry export");
      }
      telemetry_sample.source_id = frame.frame_meta->source_id;
      telemetry_sample.source_frame = frame.frame_meta->frame_num;
      telemetry_sample.seek_epoch = telemetry_seek_epoch_;
      telemetry_sample.width = frame.frame_meta->source_frame_width;
      telemetry_sample.height = frame.frame_meta->source_frame_height;
      if (frame.frame_meta->buf_pts != GST_CLOCK_TIME_NONE) {
        telemetry_sample.pts_ns = frame.frame_meta->buf_pts;
      }
      if (frame.frame_meta->ntp_timestamp != 0) {
        telemetry_sample.ntp_ns = frame.frame_meta->ntp_timestamp;
      }
      const double scale_x = frame.input_surf_params->width > 0
          ? static_cast<double>(frame.frame_meta->source_frame_width) / frame.input_surf_params->width
          : 1.0;
      const double scale_y = frame.input_surf_params->height > 0
          ? static_cast<double>(frame.frame_meta->source_frame_height) / frame.input_surf_params->height
          : 1.0;
      telemetry_sample.detections.reserve(detection_snapshot->detections.size());
      for (const hm::detection_snapshot::Detection& detection : detection_snapshot->detections) {
        telemetry_sample.detections.push_back(
            TelemetryDetection{
                static_cast<float>(detection.left * scale_x),
                static_cast<float>(detection.top * scale_y),
                static_cast<float>(detection.width * scale_x),
                static_cast<float>(detection.height * scale_y),
                detection.score,
                detection.class_id,
            });
      }
      const std::optional<DecodedFrameSequence> decoded_sequence = hm::decoded_frame_sequence(frame.frame_meta);
      if (decoded_sequence.has_value()) {
        telemetry_sample.decoded_source_id = decoded_sequence->source_id;
        telemetry_sample.decoded_sequence = decoded_sequence->sequence;
      }

      for (NvDsMetaList* item = frame.frame_meta->obj_meta_list; item; item = item->next) {
        const auto* object = static_cast<const NvDsObjectMeta*>(item->data);
        if (!object || !hm::IsPerson(object->class_id, object->obj_label) || object->object_id == UNTRACKED_OBJECT_ID) {
          continue;
        }
        const NvBbox_Coords& bbox = object->tracker_bbox_info.org_bbox_coords;
        const float score = object->tracker_confidence >= 0.0f ? object->tracker_confidence : object->confidence;
        telemetry_sample.tracks.push_back(
            TelemetryTrack{
                object->object_id,
                static_cast<float>(bbox.left * scale_x),
                static_cast<float>(bbox.top * scale_y),
                static_cast<float>(bbox.width * scale_x),
                static_cast<float>(bbox.height * scale_y),
                score,
                object->class_id,
            });
      }
    }
    if (frame_counter_ % frame_calculation_interval_ == 0) {
      try {
        if (!DsPlayTrackerProcessFrame(pt_context_, frame, cuda_stream_)) {
          if (!frame.processing_error.ok())
            return frame.processing_error;
          return absl::InternalError("Error calling DsPlayTrackerProcessFrame()");
        }
      } catch (const std::exception& error) {
        return absl::InternalError(absl::StrCat("playtracker processing/replay capture failed: ", error.what()));
      }
#ifdef HAS_USER_APPLICATION_PAYLOAD
      PlayTrackerPayload::create_and_add<PlayTrackerPayload>(frame.frame_meta, pt_context_->arena_box);
#endif
      prev_play_tracker_results_ = frame.play_tracker_results;
    } else {
      assert(false);
      frame.play_tracker_results = prev_play_tracker_results_;
      if (pt_context_->initParams.draw) {
        HM_RETURN_IF_ERROR(DsPlayTrackerDrawToDisplayMeta(pt_context_, frame));
      }
      DsPlayTrackerAttachPreviewSnapshot(pt_context_, frame);
      DsPlayTrackerAttachMetadataFullFrame(frame.frame_meta, frame.play_tracker_results);
    }
    if (export_telemetry) {
      if (!frame.replay_input) {
        return absl::DataLossError("native replay inputs missing from a frame during lossless telemetry export");
      }
      const auto& input = *frame.replay_input;
      TelemetryReplaySample replay;
      replay.arena = {input.arena.left, input.arena.top, input.arena.right, input.arena.bottom};
      replay.stepped = input.stepped;
      replay.has_received_tracks = input.has_received_tracks;
      replay.reset_epoch = replay_reset_epoch_;
      replay.checkpoint = input.checkpoint;
      replay.base_checkpoint = input.base_checkpoint;
      replay.edge_rotation_left = fixed_edge_rotation_angle_left_;
      replay.edge_rotation_right = fixed_edge_rotation_angle_right_;
      replay.tracks.reserve(input.tracking_ids.size());
      for (size_t i = 0; i < input.tracking_ids.size(); ++i) {
        const auto& box = input.tracking_boxes.at(i);
        replay.tracks.push_back({input.tracking_ids[i], {box.left, box.top, box.right, box.bottom}});
      }
      replay.ranking_tracks.emplace();
      for (size_t i = 0; i < input.ranking_ids.size(); ++i) {
        const auto& box = input.ranking_boxes.at(i);
        replay.ranking_tracks->push_back({input.ranking_ids[i], {box.left, box.top, box.right, box.bottom}});
      }
      telemetry_sample.replay = std::move(replay);
      if (frame.checkpoint_replay)
        replay_checkpoint_pending_ = false;
      telemetry_sample.policy_boxes.reserve(frame.play_tracker_results.tracking_boxes.size());
      if (frame.native_program) {
        const auto& box = *frame.native_program;
        telemetry_sample.native_program = TelemetryBox{box.left, box.top, box.width(), box.height()};
      }
      for (const hm::BBox& box : frame.play_tracker_results.tracking_boxes) {
        telemetry_sample.policy_boxes.push_back(
            TelemetryBox{
                static_cast<float>(box.left),
                static_cast<float>(box.top),
                static_cast<float>(box.width()),
                static_cast<float>(box.height()),
            });
      }

      if (!telemetry_csv_.TryEnqueue(std::move(telemetry_sample), telemetry_geometry_))
        return absl::DataLossError("lossless telemetry exporter stopped before accepting a frame sample");
    }
    if (show_) {
      NvDisplayMetaList* dm_list = frame.frame_meta->display_meta_list;
      while (dm_list) {
        NvDsDisplayMeta* display_meta = (NvDsDisplayMeta*)dm_list->data;
        completion_fence.MarkSubmitted();
        HM_RETURN_IF_ERROR(draw_display_meta(frame.input_surf_params, display_meta, font_cache_, 1.0f, cuda_stream_));
        dm_list = dm_list->next;
      }
    }
    ++frame.batch_index;
    ++frame_counter_;
    fl = fl->next;
  }
  HM_RETURN_IF_ERROR(hm::to_status(completion_fence.Synchronize()));
  return absl::OkStatus();
}

} // namespace playtracker
} // namespace hm
