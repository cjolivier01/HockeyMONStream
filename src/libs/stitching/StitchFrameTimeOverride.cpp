#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"

#include <glib.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace hm::stitching {
namespace {
absl::StatusOr<size_t> parse_frame_count(const YAML::Node& value, const char* path) {
  if (!value.IsScalar()) {
    return absl::InvalidArgumentError(std::string(path) + " must be a positive scalar value");
  }
  try {
    const uint64_t frame_count = value.as<uint64_t>();
    if (frame_count == 0 || frame_count > 64) {
      return absl::InvalidArgumentError(std::string(path) + " must be in the range 1..64");
    }
    return static_cast<size_t>(frame_count);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid " + std::string(path) + ": " + std::string(error.what()));
  }
}

absl::StatusOr<size_t> baseline_frame_count() {
  baseline_config::BaselineConfig baseline;
  HM_ASSIGN_OR_RETURN(baseline, baseline_config::load());
  return parse_frame_count(
      baseline.values["stitching"]["calibration_frame_count"], "stitching.calibration_frame_count");
}

absl::StatusOr<std::string> new_invalidation_id() {
  gchar* generated = g_uuid_string_random();
  if (!generated)
    return absl::InternalError("Unable to create a calibration invalidation ID");
  std::string result(generated);
  g_free(generated);
  return result;
}
} // namespace

absl::StatusOr<int64_t> private_stitch_frame_time(const YAML::Node& config) {
  const auto value = get_node(config, "stitching.stitch_frame_time");
  if (!value.has_value())
    return 0;
  if (!value->IsScalar()) {
    return absl::InvalidArgumentError("stitching.stitch_frame_time must be a scalar time");
  }
  try {
    return ParseCalibrationFrameTime(value->as<std::string>());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid stitching.stitch_frame_time: " + std::string(error.what()));
  }
}

// A compact game can inherit its preference and still bind the time used by
// this particular solve. Only a claim belonging to the current owner supplies it.
absl::StatusOr<std::optional<std::string>> checked_stitch_frame_reference(
    const YAML::Node& game,
    const std::optional<YAML::Node>& requested) {
  try {
    auto bound = stitching::bound_stitch_frame_time(game);
    if (!bound)
      bound = BoundStitchingReframeSourceReference(game);
    if (!bound)
      return std::nullopt;
    int64_t time;
    HM_ASSIGN_OR_RETURN(time, ParseCalibrationFrameTime(*bound));
    const auto saved = get_node(game, "stitching.stitch_frame_time");
    for (const auto& candidate : {saved, requested}) {
      if (!candidate)
        continue;
      int64_t candidate_ns;
      HM_ASSIGN_OR_RETURN(candidate_ns, ParseCalibrationFrameTime(candidate->as<std::string>()));
      if (candidate_ns != time)
        return absl::AbortedError("Stitch-frame time differs from the reserved calibration reference");
    }
    // A selected frame plan also binds the spelling of an explicit game preference.
    return saved ? saved->as<std::string>() : *bound;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid reserved stitch-frame time: " + std::string(error.what()));
  }
}

constexpr char kSelectedFramesFixReference[] =
    "The saved player-rich frames fix the reference time. Restore that time or explicitly change the frame "
    "count to replace the selection; the saved frames have been preserved.";

absl::StatusOr<std::optional<std::string>> checked_selected_frame_reference(
    const YAML::Node& game,
    const std::optional<std::string>& bound,
    const YAML::Node& requested) try {
  std::string selection;
  HM_ASSIGN_OR_RETURN(selection, player_frame_selection_fingerprint(game));
  if (selection.empty())
    return std::nullopt;
  const auto context = get_node(game, "stitching.calibration_frame_selection.context");
  const auto clock = get_node(*context, "scan_clock");
  if (clock && clock->as<std::string>() != "wrapped-elapsed-v1")
    return absl::FailedPreconditionError("Unknown player frame scan clock");
  const auto reference = get_node(*context, clock ? "scan_reference_ns" : "decode_anchor_ns");
  const auto saved = get_node(game, "stitching.stitch_frame_time");
  const auto current = saved ? std::optional(saved->as<std::string>()) : bound;
  if (!reference && (clock || !current))
    return absl::FailedPreconditionError("Player frame selection has no recorded reference for this override");
  const auto time = requested.as<std::string>();
  int64_t requested_ns;
  HM_ASSIGN_OR_RETURN(requested_ns, ParseCalibrationFrameTime(time));
  std::optional<int64_t> current_ns;
  if (current)
    HM_ASSIGN_OR_RETURN(current_ns, ParseCalibrationFrameTime(*current));
  // Older plans can carry just a resolved forward anchor, or only the explicit game preference.
  if ((reference && (reference->as<int64_t>() != requested_ns || (!clock && requested_ns < 0))) ||
      (current_ns && *current_ns != requested_ns))
    return absl::FailedPreconditionError(kSelectedFramesFixReference);
  return current.value_or(time);
} catch (const std::exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid player frame selection reference: ") + error.what());
}

absl::Status ValidateStitchingCleanupReference(
    const YAML::Node& game,
    const YAML::Node& lower,
    const std::optional<YAML::Node>& requested) try {
  std::optional<std::string> bound;
  HM_ASSIGN_OR_RETURN(bound, checked_stitch_frame_reference(game, requested));
  if (!requested)
    return player_frame_selection_fingerprint(game).status();
  std::optional<std::string> selected;
  HM_ASSIGN_OR_RETURN(selected, checked_selected_frame_reference(game, bound, *requested));
  if (bound || selected ||
      get_node_value(game, "hstream_ui.stitching_calibration.status", std::string()) != "pending" ||
      get_node_value(game, "hstream_ui.stitching_calibration.invalidation_id", std::string()).empty())
    return absl::OkStatus();

  // Before capture reservation, Program resumes the saved preference or its inherited baseline/user value.
  const auto saved = get_node(game, "stitching.stitch_frame_time");
  const auto reference = saved ? saved : get_node(lower, "stitching.stitch_frame_time");
  if (!reference)
    return absl::InvalidArgumentError("Missing inherited stitch-frame time for the pending calibration");
  int64_t current, desired;
  HM_ASSIGN_OR_RETURN(current, ParseCalibrationFrameTime(reference->as<std::string>()));
  HM_ASSIGN_OR_RETURN(desired, ParseCalibrationFrameTime(requested->as<std::string>()));
  if (current != desired)
    return absl::AbortedError("Calibration reference time changed for the current generation");
  return absl::OkStatus();
} catch (const YAML::Exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid pending stitch-frame time: ") + error.what());
}

absl::Status ValidateStitchingCleanupPlaybackStart(const YAML::Node& game, uint64_t playback_start_ns) try {
  // A legacy generation may have no captured playback start. Cleaning does not bind a new one.
  if (!get_node(game, "hstream_ui.stitching_calibration.backend_generation.playback_start_ns"))
    return absl::OkStatus();
  const auto bound = bound_stitch_frame_time(game);
  if (!bound)
    return absl::OkStatus();
  std::optional<int64_t> reference;
  HM_ASSIGN_OR_RETURN(reference, ParseRinkMaskFrameTime(*bound));
  if (!reference)
    return absl::InvalidArgumentError("Reserved stitching capture requires an explicit reference time");
  const auto owner = get_node_value(game, "hstream_ui.stitching_calibration.invalidation_id", std::string());
  return validate_stitching_capture_reference(game, owner, *reference, playback_start_ns);
} catch (const YAML::Exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid reserved stitching capture: ") + error.what());
}

absl::StatusOr<std::string> ResolveStitchingCleanupOwner(
    const YAML::Node& game,
    std::string expected_owner,
    bool active_stitcher) try {
  if (expected_owner.empty() && active_stitcher &&
      get_node_value(game, "hstream_ui.stitching_calibration.status", std::string()) == "pending")
    expected_owner = get_node_value(game, "hstream_ui.stitching_calibration.invalidation_id", std::string());
  HM_RETURN_IF_ERROR(validate_pending_stitching_invalidation(game, expected_owner));
  if (!expected_owner.empty() && !HasStitchingReframeIntent(game) &&
      get_node_as(game, "hstream_ui.stitching_calibration.artifacts_invalidated", false))
    return absl::AbortedError("Stitching cleanup invalidation was already applied before artifact deletion");
  return expected_owner;
} catch (const YAML::Exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid stitching cleanup state: ") + error.what());
}

absl::StatusOr<size_t> persisted_stitching_calibration_frame_count(const YAML::Node& config) {
  const auto ui_value = get_node(config, "hstream_ui.stitching_calibration.frame_count");
  const auto canonical_value = get_node(config, "stitching.calibration_frame_count");
  if (!ui_value.has_value() && !canonical_value.has_value()) {
    return baseline_frame_count();
  }
  std::optional<size_t> ui_frame_count;
  if (ui_value.has_value()) {
    HM_ASSIGN_OR_RETURN(ui_frame_count, parse_frame_count(*ui_value, "hstream_ui.stitching_calibration.frame_count"));
  }
  std::optional<size_t> canonical_frame_count;
  if (canonical_value.has_value()) {
    HM_ASSIGN_OR_RETURN(
        canonical_frame_count, parse_frame_count(*canonical_value, "stitching.calibration_frame_count"));
  }
  if (ui_frame_count.has_value() && canonical_frame_count.has_value() && *ui_frame_count != *canonical_frame_count) {
    return absl::InvalidArgumentError(
        "hstream_ui.stitching_calibration.frame_count conflicts with stitching.calibration_frame_count");
  }
  return ui_frame_count.has_value() ? *ui_frame_count : *canonical_frame_count;
}

absl::StatusOr<size_t> configured_stitching_calibration_frame_count_from_environment() {
  const char* configured = std::getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!configured || !*configured) {
    return baseline_frame_count();
  }
  if (!std::all_of(configured, configured + std::strlen(configured), [](unsigned char character) {
        return std::isdigit(character);
      })) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be a positive integer");
  }
  size_t consumed = 0;
  unsigned long long parsed = 0;
  try {
    parsed = std::stoull(configured, &consumed);
  } catch (const std::exception&) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be a positive integer");
  }
  if (consumed != std::strlen(configured) || parsed == 0 || parsed > 64) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be in the range 1..64");
  }
  return static_cast<size_t>(parsed);
}

absl::StatusOr<size_t> persisted_stitching_control_points(const YAML::Node& config) {
  const auto value = get_node(config, "hstream_ui.stitching_calibration.control_points");
  if (!value.has_value() || !value->IsScalar()) {
    return absl::InvalidArgumentError("Stitching calibration must persist a positive control_points value");
  }
  try {
    const uint64_t control_points = value->as<uint64_t>();
    if (control_points == 0 || control_points > std::numeric_limits<size_t>::max()) {
      return absl::InvalidArgumentError(
          "Stitching calibration control_points must be a positive platform-sized integer");
    }
    return static_cast<size_t>(control_points);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid stitching calibration control_points: " + std::string(error.what()));
  }
}

absl::StatusOr<size_t> recorded_stitching_control_points(const YAML::Node& config) {
  // Older pending captures kept the budget only in the canonical game setting.
  if (!get_node(config, "hstream_ui.stitching_calibration.control_points") &&
      get_node(config, "stitching.control_point_limit"))
    return read_control_point_limit(config);
  return persisted_stitching_control_points(config);
}

absl::Status check_stitching_control_points_environment(size_t control_points) {
  const char* configured = g_getenv("HM_MAX_CONTROL_POINTS");
  if (configured && *configured) {
    if (!std::all_of(configured, configured + std::strlen(configured), [](unsigned char character) {
          return std::isdigit(character);
        })) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
    }
    size_t consumed = 0;
    unsigned long long runtime_control_points = 0;
    try {
      runtime_control_points = std::stoull(configured, &consumed);
    } catch (const std::exception&) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
    }
    if (consumed != std::strlen(configured) || runtime_control_points == 0 ||
        runtime_control_points > std::numeric_limits<size_t>::max()) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive platform-sized integer");
    }
    if (runtime_control_points != control_points) {
      return absl::InvalidArgumentError(TO_STRING(
          "HM_MAX_CONTROL_POINTS=" << runtime_control_points
                                   << " conflicts with pending stitching calibration control_points="
                                   << control_points));
    }
  }
  return absl::OkStatus();
}

absl::Status enforce_stitching_control_points_environment(size_t control_points) {
  HM_RETURN_IF_ERROR(check_stitching_control_points_environment(control_points));
  const char* configured = g_getenv("HM_MAX_CONTROL_POINTS");
  if (!(configured && *configured) &&
      !g_setenv("HM_MAX_CONTROL_POINTS", std::to_string(control_points).c_str(), /*overwrite=*/TRUE)) {
    return absl::InternalError("Unable to publish saved stitching control points to calibration workers");
  }
  std::cout << "Using persisted stitching calibration control-point limit " << control_points << std::endl;
  return absl::OkStatus();
}

absl::Status check_stitching_calibration_frame_count_environment(size_t frame_count) {
  const char* configured = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (configured && *configured) {
    auto runtime_frame_count_or = configured_stitching_calibration_frame_count_from_environment();
    if (!runtime_frame_count_or.ok())
      return runtime_frame_count_or.status();
    const size_t runtime_frame_count = *runtime_frame_count_or;
    if (runtime_frame_count != frame_count) {
      return absl::InvalidArgumentError(TO_STRING(
          "HM_STITCH_CALIBRATION_FRAME_COUNT="
          << runtime_frame_count << " conflicts with pending stitching calibration frame_count=" << frame_count));
    }
  }
  return absl::OkStatus();
}

absl::Status enforce_stitching_calibration_frame_count_environment(size_t frame_count) {
  HM_RETURN_IF_ERROR(check_stitching_calibration_frame_count_environment(frame_count));
  const char* configured = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!(configured && *configured) &&
      !g_setenv(
          "HM_STITCH_CALIBRATION_FRAME_COUNT",
          std::to_string(frame_count).c_str(),
          /*overwrite=*/TRUE)) {
    return absl::InternalError("Unable to publish saved stitching calibration frame count to calibration workers");
  }
  std::cout << "Using persisted stitching calibration frame count " << frame_count << std::endl;
  return absl::OkStatus();
}

absl::Status ValidatePendingStitchingCleanup(
    const YAML::Node& game,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks,
    bool edit_reference,
    bool owned) try {
  const auto owner = get_node_value(game, "hstream_ui.stitching_calibration.invalidation_id", std::string());
  if (owner.empty() || get_node_value(game, "hstream_ui.stitching_calibration.status", std::string()) != "pending")
    return absl::OkStatus();
  HM_RETURN_IF_ERROR(validate_pending_stitching_invalidation(effective, owner));
  const std::string applied_key = "hstream_ui.stitching_calibration.artifacts_invalidated";
  // A compact game can omit the cleanup mark. Only an explicit launch override contests it.
  if (const auto rank = ranks.find(applied_key); rank != ranks.end() && rank->second >= 3) {
    const auto applied = [&](const YAML::Node& document) {
      const auto value = get_node(document, applied_key);
      if (!value)
        return false;
      const auto text = value->as<std::string>();
      return text == "1" || (text != "0" && value->as<bool>());
    };
    if (applied(game) != applied(effective))
      return absl::AbortedError("Stitching cleanup state changed before cleanup");
  }
  // A launch that owns this generation resumes it: the worker then wants its limit recorded, and
  // takes a frame count that is not as the baseline's. A cleanup without an owner only must not
  // contradict what the stamp or the game's canonical key records: the desktop's first stamps
  // name no frame count, and a count replacement can leave one without a control-point limit.
  const auto recorded = [&](const char* stamp, const char* canonical) {
    return get_node(game, stamp).has_value() || get_node(game, canonical).has_value();
  };
  if (owned || recorded("hstream_ui.stitching_calibration.control_points", "stitching.control_point_limit")) {
    size_t points;
    HM_ASSIGN_OR_RETURN(points, recorded_stitching_control_points(game));
    HM_RETURN_IF_ERROR(check_stitching_control_points_environment(points));
    // Without an owner the launch contests the limit only by naming one. read_control_point_limit
    // prefers the stamp's spelling from any layer, so a user default would otherwise outrank a limit
    // the game keeps in its canonical key.
    if (owned || config::HasExplicitControlPointLimit(ranks)) {
      int launch_points;
      HM_ASSIGN_OR_RETURN(launch_points, read_control_point_limit(effective));
      if (points != static_cast<size_t>(launch_points))
        return absl::AbortedError("Stitching control-point limit changed before cleanup");
    }
  }
  if (!owned && !recorded("hstream_ui.stitching_calibration.frame_count", "stitching.calibration_frame_count"))
    return absl::OkStatus();
  size_t count;
  HM_ASSIGN_OR_RETURN(count, persisted_stitching_calibration_frame_count(game));
  std::optional<size_t> requested;
  HM_ASSIGN_OR_RETURN(requested, config::ExplicitCalibrationFrameCount(effective, ranks));
  size_t launch_count = count;
  if (requested) {
    launch_count = *requested;
  } else if (get_node(effective, "stitching.calibration_frame_count")) {
    HM_ASSIGN_OR_RETURN(launch_count, config::EffectiveCalibrationFrameCount(effective, ranks));
  } else {
    // A newly edited private document may have only the saved UI count, without any baseline layer.
    HM_ASSIGN_OR_RETURN(launch_count, persisted_stitching_calibration_frame_count(effective));
  }
  const auto selection = get_node(game, "stitching.calibration_frame_selection");
  const bool replaces_selection =
      edit_reference && requested && selection && !selection->IsNull() && *requested != (*selection)["selected"].size();
  if (count != launch_count && !replaces_selection)
    return absl::AbortedError("Stitching calibration frame count changed before cleanup");
  return check_stitching_calibration_frame_count_environment(launch_count);
} catch (const YAML::Exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid pending stitching calibration: ") + error.what());
}

absl::StatusOr<size_t> saved_or_environment_stitching_calibration_frame_count(const YAML::Node& config) {
  if (get_node(config, "hstream_ui.stitching_calibration.frame_count").has_value() ||
      get_node(config, "stitching.calibration_frame_count").has_value()) {
    return persisted_stitching_calibration_frame_count(config);
  }
  return configured_stitching_calibration_frame_count_from_environment();
}

absl::StatusOr<std::string> ReplaceSelectedFrameCount(
    YAML::Node& game,
    size_t requested_count,
    const std::string& expected_invalidation_id,
    bool standalone_cleanup) {
  const char* environment_count = std::getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (environment_count && *environment_count) {
    size_t count;
    HM_ASSIGN_OR_RETURN(count, configured_stitching_calibration_frame_count_from_environment());
    if (count != requested_count)
      return absl::InvalidArgumentError(
          "Explicit calibration frame count conflicts with HM_STITCH_CALIBRATION_FRAME_COUNT");
  }
  bool replace_completed = false;
  if (!expected_invalidation_id.empty()) {
    HM_RETURN_IF_ERROR(validate_stitching_generation_owner(game, expected_invalidation_id));
    replace_completed = standalone_cleanup &&
        get_node_value(game, "hstream_ui.stitching_calibration.status", std::string()) == "complete";
    std::optional<std::string> bound;
    HM_ASSIGN_OR_RETURN(bound, checked_stitch_frame_reference(game));
    if (bound && !replace_completed)
      return absl::AbortedError("Changing the reserved frame count requires a new calibration generation");
  }
  std::string invalidation_id = expected_invalidation_id;
  if (invalidation_id.empty() || replace_completed) {
    HM_ASSIGN_OR_RETURN(invalidation_id, new_invalidation_id());
  }
  remove_yaml_key_path(game, {"stitching", "calibration_frame_selection"});
  remove_yaml_key_path(game, {"stitching", "calibration_frame_inputs_fingerprint"});
  remove_yaml_key_path(game, {"stitching", "manual_control_points"});
  remove_yaml_key_path(game, {"hstream_ui", "stitching_calibration", "match_snapshot"});
  game["stitching"]["calibration_frame_count"] = requested_count;
  YAML::Node calibration = game["hstream_ui"]["stitching_calibration"];
  calibration["frame_count"] = requested_count;
  calibration["status"] = "pending";
  calibration["rink_mask_status"] = "pending";
  calibration["stale_from"] = "input";
  calibration["artifacts_invalidated"] = false;
  calibration["invalidation_id"] = invalidation_id;
  calibration.remove("backend_generation");
  ClearStitchingReframeIntent(game);
  return invalidation_id;
}

absl::StatusOr<StitchFrameTimeEdit> ReconcileStitchFrameTimeOverride(
    YAML::Node& game,
    const YAML::Node& lower,
    const YAML::Node& effective,
    int64_t requested_ns,
    const std::string& expected_owner,
    const config::LeafRanks* cleanup_ranks) try {
  const std::string requested = FormatRinkMaskFrameTime(requested_ns);
  int64_t lower_ns;
  HM_ASSIGN_OR_RETURN(lower_ns, private_stitch_frame_time(lower));
  std::string owner = expected_owner;
  bool replaced_selection = false;
  const auto selection = get_node(game, "stitching.calibration_frame_selection");
  if (cleanup_ranks && selection && !selection->IsNull()) {
    std::optional<size_t> count;
    HM_ASSIGN_OR_RETURN(count, config::ExplicitCalibrationFrameCount(effective, *cleanup_ranks));
    if (count && *count != (*selection)["selected"].size()) {
      HM_RETURN_IF_ERROR(player_frame_selection_fingerprint(game).status());
      HM_ASSIGN_OR_RETURN(owner, ReplaceSelectedFrameCount(game, *count, owner, /*standalone_cleanup=*/true));
      replaced_selection = true;
    }
  }
  const auto explicit_value = get_node(game, "stitching.stitch_frame_time");
  std::optional<std::string> bound;
  HM_ASSIGN_OR_RETURN(bound, checked_stitch_frame_reference(game));
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner(game, owner));
  const auto current = explicit_value ? std::optional(explicit_value->as<std::string>()) : bound;
  int64_t current_ns = lower_ns;
  if (current)
    HM_ASSIGN_OR_RETURN(current_ns, ParseCalibrationFrameTime(*current));
  if ((bound || cleanup_ranks) && !owner.empty() && current_ns != requested_ns) {
    if (get_node_value(game, "hstream_ui.stitching_calibration.status", std::string()) == "complete") {
      bool active;
      HM_ASSIGN_OR_RETURN(active, live_stitched_output_authorization_is_active(game));
      if (active)
        return absl::AbortedError("Live stitched-output authorization prevents Hugin artifact replacement");
      // Older completed games may have no backend capture receipt. Their next solve still needs a new ID.
      owner.clear();
    } else if (bound) {
      return absl::AbortedError("Stitch-frame time differs from the reserved calibration reference");
    }
  }
  // A cleanup holds its reference to a promoted selection's own, ahead of a reserved capture's.
  if (cleanup_ranks) {
    std::optional<std::string> selected;
    HM_ASSIGN_OR_RETURN(selected, checked_selected_frame_reference(game, bound, YAML::Node(requested)));
    if (selected)
      return StitchFrameTimeEdit{false, false, selected};
  }
  if (bound && current_ns == requested_ns)
    return StitchFrameTimeEdit{false, false, current};
  const bool changed = replaced_selection || current_ns != requested_ns;
  // A launch keeps the rule it had: a promoted selection stops the reference from moving off the
  // saved or inherited one, and leaves the configuration as the launch loaded it. The launch
  // compares the plan's own reference where it binds its capture.
  if (!cleanup_ranks) {
    std::string selection;
    HM_ASSIGN_OR_RETURN(selection, player_frame_selection_fingerprint(game));
    if (!selection.empty()) {
      if (changed)
        return absl::FailedPreconditionError(kSelectedFramesFixReference);
      return StitchFrameTimeEdit{false, false, std::nullopt, true};
    }
  }
  const bool persist = requested_ns != lower_ns;
  if (!changed && persist == explicit_value.has_value())
    return StitchFrameTimeEdit{};
  if (cleanup_ranks && get_node(game, "rink.stitched_output_pending_authorization_id")) {
    bool active;
    HM_ASSIGN_OR_RETURN(active, live_stitched_output_authorization_is_active(game));
    if (active)
      return absl::AbortedError("Live stitched-output authorization prevents cleanup");
  }
  if (persist)
    game["stitching"]["stitch_frame_time"] = requested;
  else
    remove_yaml_key_path(game, {"stitching", "stitch_frame_time"});
  if (changed) {
    if (owner.empty())
      HM_ASSIGN_OR_RETURN(owner, new_invalidation_id());
    int configured_limit;
    HM_ASSIGN_OR_RETURN(configured_limit, read_control_point_limit(effective));
    size_t points = static_cast<size_t>(configured_limit);
    const auto saved_points = get_node(game, "hstream_ui.stitching_calibration.control_points");
    const bool launch_points = cleanup_ranks && config::HasExplicitControlPointLimit(*cleanup_ranks);
    if (saved_points && !launch_points) {
      points = saved_points->as<size_t>();
      if (!points)
        return absl::InvalidArgumentError("Stitching control points must be a positive integer");
    } else if (const char* value = std::getenv("HM_MAX_CONTROL_POINTS"); value && *value && !launch_points) {
      const char* end = value + std::strlen(value);
      const auto parsed = std::from_chars(value, end, points);
      if (parsed.ec != std::errc{} || parsed.ptr != end || points == 0)
        return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive platform-sized integer");
    }
    std::optional<size_t> requested_count;
    if (cleanup_ranks)
      HM_ASSIGN_OR_RETURN(requested_count, config::ExplicitCalibrationFrameCount(effective, *cleanup_ranks));
    size_t count;
    const auto saved_count = get_node(game, "stitching.calibration_frame_count");
    const char* environment_count = std::getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
    if (requested_count) {
      count = *requested_count;
      // A stored canonical preference and its generation stamp must describe the same capture.
      if (saved_count)
        game["stitching"]["calibration_frame_count"] = count;
    } else if (
        cleanup_ranks && !(environment_count && *environment_count) && !saved_count &&
        !get_node(game, "hstream_ui.stitching_calibration.frame_count")) {
      HM_ASSIGN_OR_RETURN(count, config::EffectiveCalibrationFrameCount(effective, *cleanup_ranks));
    } else {
      HM_ASSIGN_OR_RETURN(count, saved_or_environment_stitching_calibration_frame_count(game));
    }
    auto stamp = game["hstream_ui"]["stitching_calibration"];
    stamp["control_points"] = points;
    stamp["frame_count"] = count;
    stamp["status"] = "pending";
    stamp["rink_mask_status"] = "pending";
    stamp["stale_from"] = "input";
    stamp["artifacts_invalidated"] = false;
    stamp["invalidation_id"] = owner;
    if (cleanup_ranks)
      HM_RETURN_IF_ERROR(ValidatePendingStitchingCleanup(game, game, {}, /*edit_reference=*/false, /*owned=*/true));
    ClearStitchingReframeIntent(game);
  }
  return StitchFrameTimeEdit{changed, true, std::nullopt};
} catch (const std::exception& error) {
  return absl::InvalidArgumentError(std::string("Invalid stitch-frame override: ") + error.what());
}
} // namespace hm::stitching
