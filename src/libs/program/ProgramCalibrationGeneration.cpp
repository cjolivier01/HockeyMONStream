#include "hstream/src/libs/program/ProgramCalibrationGeneration.h"

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace hm::program {
bool HasPendingProgramMask(const YAML::Node& saved) {
  return get_node_value(saved, "hstream_ui.stitching_calibration.status", std::string()) == "pending" &&
      get_node_value(saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "rink-mask" &&
      get_node_as(saved, "hstream_ui.stitching_calibration.artifacts_invalidated", false) &&
      !stitching::HasStitchingReframeIntent(saved);
}

absl::StatusOr<ProgramCalibrationGeneration> ReserveProgramCalibration(
    ProgramLaunchConfig& launch,
    const std::optional<std::string>& expected_owner,
    bool force,
    uint64_t playback_start_ns,
    const std::optional<std::string>& requested_reference) {
  using Cleanup = stitching::StitchingCalibrationCleanup;
  try {
    auto effective = YAML::Clone(launch.configuration.values);
    const auto& layers = launch.configuration.layers;
    auto lower = config::MergeNodes(YAML::Clone(layers.at(0)), YAML::Clone(layers.at(1)), false);
    stitching::PreserveLegacyInputLensSelection(lower, layers.at(1));
    auto worker = YAML::Clone(layers.at(2));
    const auto& saved = launch.saved_game;
    HM_RETURN_IF_ERROR(stitching::ResolveCalibrationCamera(launch.game, effective, launch.configuration.ranks, force));

    const auto artifact_lock = stitching::HuginProject::RecoverAndLock(launch.game);
    if (!artifact_lock.ok())
      return artifact_lock.status();
    const auto config_lock = stitching::GameConfigTransactionLock::Acquire(launch.game);
    if (!config_lock.ok())
      return config_lock.status();
    const auto path = game_storage::StatePath(launch.game, "config.yaml");
    const auto latest = std::filesystem::exists(path) ? YAML::LoadFile(path.string()) : YAML::Load("{}");
    if (YAML::Dump(latest) != YAML::Dump(saved))
      return absl::AbortedError("Game settings changed before calibration could reserve its inputs");
    HM_RETURN_IF_ERROR(stitching::validate_no_pending_live_stitched_output_authorization_file_locked(path));
    if (expected_owner) {
      if (expected_owner->empty())
        return absl::InvalidArgumentError("An explicit calibration owner must be nonempty");
      HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(saved, *expected_owner));
    }
    const auto saved_owner = get_node_value(saved, "hstream_ui.stitching_calibration.invalidation_id", std::string());
    std::string owner = saved_owner;
    const auto state = get_node_value(saved, "hstream_ui.stitching_calibration.status", std::string());
    const bool retained_alignment = state == "complete" || HasPendingProgramMask(saved);
    bool lost_inputs = false, lost_alignment = false, incompatible_canvas = false;
    if (retained_alignment && !force) {
      SavedProgramCalibrationInputs inputs;
      HM_ASSIGN_OR_RETURN(inputs, InspectSavedProgramCalibrationInputs(launch.game, saved));
      lost_inputs = !inputs.has_sources;
      if (inputs.has_alignment && !lost_inputs) {
        bool compatible;
        HM_ASSIGN_OR_RETURN(compatible, SavedProgramCanvasMatchesLaunch(launch));
        incompatible_canvas = !compatible;
      }
      lost_alignment = !inputs.has_alignment || lost_inputs || incompatible_canvas;
    }
    // Desktop Restart has already staged an input-stage generation. An unpinned
    // --force-reconfigure starts its own, even when a previous run is pending.
    const bool resume_pending = state == "pending" &&
        (!force ||
         (expected_owner &&
          get_node_value(saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "input" &&
          !stitching::HasStitchingReframeIntent(saved)));
    const bool resume = !owner.empty() && !lost_alignment && (resume_pending || (state == "complete" && !force));
    if (!resume && expected_owner)
      return absl::AbortedError("A replacement calibration requires a new generation");
    if (!resume)
      HM_ASSIGN_OR_RETURN(owner, game_operation::NewToken());

    std::optional<stitching::StitchingBackendChoices> choices;
    HM_ASSIGN_OR_RETURN(
        choices,
        stitching::PrepareCalibrationBackendChoices(
            effective, lower, worker, saved, launch.configuration.ranks, false, true));
    if (!choices)
      return absl::InternalError("Missing effective calibration backend choices");

    // A pending view reuses the source solve. Apply its reference below
    // explicit game and launch settings, which must still agree with it.
    const auto reframe_reference = stitching::BoundStitchingReframeSourceReference(saved);
    const auto time_rank = launch.configuration.ranks.find("stitching.stitch_frame_time");
    if (requested_reference)
      effective["stitching"]["stitch_frame_time"] = *requested_reference;
    else if (reframe_reference && (time_rank == launch.configuration.ranks.end() || time_rank->second < 2))
      effective["stitching"]["stitch_frame_time"] = *reframe_reference;
    stitching::StitchingCalibrationControls controls;
    HM_ASSIGN_OR_RETURN(controls, stitching::ReadStitchingCalibrationControls(effective));
    std::optional<int64_t> desired_time, lower_time;
    HM_ASSIGN_OR_RETURN(desired_time, stitching::ParseRinkMaskFrameTime(controls.frame_time));
    HM_ASSIGN_OR_RETURN(
        lower_time, stitching::ParseRinkMaskFrameTime(lower["stitching"]["stitch_frame_time"].as<std::string>()));
    if (reframe_reference) {
      std::optional<int64_t> source_time;
      HM_ASSIGN_OR_RETURN(source_time, stitching::ParseRinkMaskFrameTime(*reframe_reference));
      if (source_time != desired_time)
        return absl::AbortedError("Calibration reference time differs from the saved view's source solve");
    }
    bool bind_reference = true;
    Cleanup cleanup = Cleanup::kNone;
    if (resume) {
      HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(worker, owner));
      auto count = get_node(saved, "hstream_ui.stitching_calibration.frame_count");
      auto points = get_node(saved, "hstream_ui.stitching_calibration.control_points");
      if (state == "pending") {
        if (!count)
          count = get_node(saved, "stitching.calibration_frame_count");
        if (!points)
          points = get_node(saved, "stitching.control_point_limit");
      }
      if ((count && count->as<int>() != controls.frame_count) ||
          (points && points->as<int>() != controls.control_points))
        return absl::AbortedError("Calibration sampling controls changed for the current generation");
      if (state == "pending") {
        auto stamp = worker["hstream_ui"]["stitching_calibration"];
        stamp["frame_count"] = controls.frame_count;
        stamp["control_points"] = controls.control_points;
      }
      const auto bound_time = stitching::bound_stitch_frame_time(saved);
      const auto previous = get_node(saved, "stitching.stitch_frame_time");
      if (previous || bound_time) {
        if (!ValidateProgramCalibrationSelection(saved, {controls.frame_time, {}}).ok())
          return absl::AbortedError("Calibration reference time changed for the current generation");
      } else {
        // A pending promoted plan records the scan reference even if the old
        // game has no private preference. Check it below before publishing.
        const bool selected = state == "pending" && !choices->calibration_frame_selection_fingerprint.empty();
        if (!selected && !reframe_reference && desired_time != lower_time)
          return absl::AbortedError("Calibration reference time changed for the current generation");
        // Historical alignment can finish its mask without attesting a reference that its solve never recorded.
        bind_reference = state != "complete";
      }
      if (state == "pending" && !get_node_as(saved, "hstream_ui.stitching_calibration.artifacts_invalidated", false) &&
          !stitching::HasStitchingReframeIntent(saved)) {
        std::string selection;
        HM_ASSIGN_OR_RETURN(selection, stitching::player_frame_selection_fingerprint(saved));
        const bool features =
            get_node_value(saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "features";
        cleanup = features || !selection.empty() ? Cleanup::kControlPoints : Cleanup::kAll;
      }
    } else {
      auto before_effective = config::MergeNodes(YAML::Clone(lower), YAML::Clone(layers.at(2)), false);
      stitching::PreserveLegacyInputLensSelection(before_effective, layers.at(2));
      stitching::StitchingCalibrationState before;
      HM_ASSIGN_OR_RETURN(before, stitching::ReadStitchingCalibrationState(saved, before_effective));
      if (retained_alignment && !force) {
        // A missing or incompatible alignment needs a new generation. Keep usable synchronized inputs.
        before.status.clear();
        before.stale_from = !saved_owner.empty() && !lost_inputs ? "features" : "input";
        before.artifacts_invalidated = false;
        before_effective["hstream_ui"]["stitching_calibration"].remove("status");
        stitching::ClearStitchingReframeIntent(before_effective);
        stitching::ClearStitchingReframeIntent(worker);
      }
      stitching::StitchingCalibrationPlan plan;
      HM_ASSIGN_OR_RETURN(
          plan,
          stitching::PrepareStitchingCalibrationControlsLocked(
              launch.game,
              before,
              controls,
              before_effective,
              effective,
              owner,
              force,
              lost_inputs,
              incompatible_canvas,
              incompatible_canvas,
              worker));
      cleanup = plan.cleanup;
      // A forced solve may have released selected inputs and manual matches.
      HM_ASSIGN_OR_RETURN(choices, stitching::read_stitching_backend_choices(worker));
    }
    // A selected plan also binds the exact spelling in the private document.
    // Keep inherited time out of the private preferences while pinning it to this solve below.
    if (!reframe_reference && choices->calibration_frame_selection_fingerprint.empty()) {
      if (desired_time == lower_time)
        remove_yaml_key_path(worker, {"stitching", "stitch_frame_time"});
      else
        worker["stitching"]["stitch_frame_time"] = controls.frame_time;
    }
    effective["stitching"]["stitch_frame_time"] = controls.frame_time;
    HM_RETURN_IF_ERROR(stitching::reserve_stitching_backend_generation_in_config(worker, owner, *choices));
    if (bind_reference)
      worker["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = controls.frame_time;
    HM_RETURN_IF_ERROR(stitching::bind_stitching_capture_reference(worker, owner, *desired_time, playback_start_ns));
    if (YAML::Dump(worker) != YAML::Dump(saved))
      HM_RETURN_IF_ERROR(stitching::publish_game_config(launch.game, YAML::Dump(worker) + "\n"));
    launch.saved_game = worker;
    effective["hstream_ui"]["stitching_calibration"] = YAML::Clone(worker["hstream_ui"]["stitching_calibration"]);
    launch.configuration.values = effective;
    return ProgramCalibrationGeneration{owner, resume && state == "complete", cleanup};
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot reserve the calibration generation: ") + error.what());
  }
}

absl::Status CompleteProgramAlignment(
    const ProgramLaunchConfig& launch,
    const std::string& owner,
    const std::string& hugin_generation,
    const std::string& camera_fingerprint,
    bool omit_mask) {
  try {
    if (owner.empty() || hugin_generation.empty() || camera_fingerprint.empty())
      return absl::InvalidArgumentError(
          "Alignment completion requires the calibration owner, artifact generation and camera fingerprint");
    auto artifacts = stitching::HuginProject::RecoverAndLock(launch.game);
    if (!artifacts.ok())
      return artifacts.status();
    auto config_lock = stitching::GameConfigTransactionLock::Acquire(launch.game);
    if (!config_lock.ok())
      return config_lock.status();
    std::string current_generation;
    HM_ASSIGN_OR_RETURN(current_generation, stitching::HuginProject::GenerationId(launch.game, **artifacts));
    if (current_generation != hugin_generation)
      return absl::AbortedError("Stitching maps changed after calibration completed");
    const auto path = game_storage::StatePath(launch.game, "config.yaml");
    auto current = YAML::LoadFile(path.string());
    HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(current, owner));
    HM_RETURN_IF_ERROR(stitching::ValidateCalibrationCameraFingerprint(current, camera_fingerprint));
    auto state = current["hstream_ui"]["stitching_calibration"];
    const bool pending = state["status"].as<std::string>() == "pending";
    if (pending) {
      if (state["stale_from"].as<std::string>("") != "rink-mask" || !state["artifacts_invalidated"].as<bool>(false) ||
          stitching::HasStitchingReframeIntent(current))
        return absl::FailedPreconditionError("The pending calibration still requires a new alignment");
      stitching::StitchingBackendChoices choices;
      HM_ASSIGN_OR_RETURN(choices, stitching::read_stitching_backend_choices(launch.saved_game));
      HM_RETURN_IF_ERROR(stitching::validate_stitching_backend_generation(current, owner, choices));
      state["status"] = "complete";
      state.remove("stale_from");
    }
    const bool mark_omitted = omit_mask && state["rink_mask_status"].as<std::string>("") != "complete" &&
        state["rink_mask_status"].as<std::string>("") != "omitted";
    if (!pending && !mark_omitted)
      return absl::OkStatus();
    if (mark_omitted)
      state["rink_mask_status"] = "omitted";
    HM_RETURN_IF_ERROR(stitching::validate_no_pending_live_stitched_output_authorization_file_locked(path));
    return stitching::publish_game_config(launch.game, YAML::Dump(current) + "\n");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot complete the calibration alignment: ") + error.what());
  }
}
} // namespace hm::program
