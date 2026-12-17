#include "hstream/src/libs/program/CalibrationSources.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

namespace hm::program {
namespace fs = std::filesystem;

absl::StatusOr<CalibrationSources> PrepareCalibrationSources(
    const fs::path& game,
    const config::ProgramConfiguration& configuration,
    const YAML::Node& reserved_game,
    const std::string& generation,
    bool force,
    const std::function<bool()>& cancelled) {
  if (generation.empty())
    return absl::InvalidArgumentError("Camera preparation requires a pending stitching generation");
  if (cancelled && cancelled())
    return absl::CancelledError("Camera preparation cancelled");
  const fs::path config_path = game_storage::StatePath(game, "config.yaml");
  try {
    auto loaded = stitching::load_game_config_file(config_path);
    if (!loaded.ok())
      return loaded.status();
    if (!loaded->has_value())
      return absl::FailedPreconditionError("Camera preparation requires a saved pending stitching generation");
    HM_RETURN_IF_ERROR(stitching::validate_pending_stitching_invalidation(**loaded, generation));
    HM_RETURN_IF_ERROR(stitching::validate_pending_stitching_invalidation(reserved_game, generation));
    YAML::Node saved = YAML::Clone(reserved_game);
    YAML::Node effective = YAML::Clone(configuration.values);
    stitching::CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips, stitching::ReadCameraFrameFlips(get_node(effective, "stitching.input_cameras").value_or(YAML::Node())));
    std::array<std::vector<std::string>, 2> names;
    YAML::Node offsets = stitching::ensure_game_frame_offsets_node(effective);
    const auto launch_value = [&](const std::string& path) {
      const auto rank = configuration.ranks.find(path);
      return rank != configuration.ranks.end() && rank->second == 3;
    };
    bool launch_offsets = true;
    for (const char* side : {"left", "right"}) {
      const auto current_path = std::string("game.stitching.frame_offsets.") + side;
      const auto legacy_path = std::string("stitching.frame_offsets.") + side;
      const auto current = get_node(configuration.values, current_path);
      const auto legacy = get_node(configuration.values, legacy_path);
      const bool current_supplied = launch_value(current_path) && current && !current->IsNull();
      const bool legacy_supplied = launch_value(legacy_path) && legacy && !legacy->IsNull();
      if (legacy && !legacy->IsNull() && (!current || current->IsNull() || (legacy_supplied && !current_supplied)))
        offsets[side] = YAML::Clone(*legacy);
      launch_offsets &= current_supplied || legacy_supplied;
    }
    // Gather stages the discovered fields in saved. Publish them together with
    // any offsets supplied by the launch after both cameras have been checked.
    const auto still_running = [&] {
      return cancelled && cancelled() ? absl::CancelledError("Camera preparation cancelled") : absl::OkStatus();
    };
    HM_RETURN_IF_ERROR(
        stitching::GatherCalibrationPlaylists(
            game,
            force,
            {effective, saved, generation, still_running, cancelled, {}, true, launch_offsets},
            names[0],
            names[1],
            offsets));

    CalibrationSources result;
    for (size_t side = 0; side < names.size(); ++side) {
      if (names[side].empty())
        return absl::FailedPreconditionError("Camera calibration requires a left and a right recording");
      for (const auto& chapter : names[side]) {
        if (chapter.empty())
          return absl::InvalidArgumentError("Camera chapter must be a nonempty local path");
        const fs::path path = game / chapter;
        std::error_code error;
        if (!fs::is_regular_file(path, error))
          return absl::FailedPreconditionError("Camera chapter must resolve to a regular file: " + path.string());
        result.chapters[side].push_back(path);
      }
      const char* key = side ? "right" : "left";
      result.frame_offsets[side] = offsets[key].as<double>();
      if (!std::isfinite(result.frame_offsets[side]) || result.frame_offsets[side] < 0)
        return absl::InvalidArgumentError("Camera synchronization must be a finite nonnegative frame offset");
      HM_ASSIGN_OR_RETURN(result.flips[side], stitching::SourceFrameFlip(flips, game, names[side]));
    }
    auto videos = saved["game"]["videos"];
    auto game_stitching = saved["game"]["stitching"];
    // The negative-reference extractor and later playback read these fields
    // from the game, even when this pass got them from a launch-only layer.
    videos["left"] = names[0];
    videos["right"] = names[1];
    if (!game_stitching["frame_offsets"].IsMap())
      game_stitching["frame_offsets"] = YAML::Node(YAML::NodeType::Map);
    game_stitching["frame_offsets"]["left"] = YAML::Clone(offsets["left"]);
    game_stitching["frame_offsets"]["right"] = YAML::Clone(offsets["right"]);
    if (const auto starts = get_node(effective, "game.stitching.input_start_times"))
      game_stitching["input_start_times"] = YAML::Clone(*starts);

    const auto lock = stitching::GameConfigTransactionLock::Acquire(game);
    if (!lock.ok())
      return lock.status();
    HM_RETURN_IF_ERROR(still_running());
    const auto latest = YAML::LoadFile(config_path.string());
    HM_RETURN_IF_ERROR(stitching::validate_pending_stitching_invalidation(latest, generation));
    // Preserve unrelated edits and reject changes to the settings used for
    // orientation or synchronization since the caller resolved the inputs. An
    // edit can precede this function's initial ownership check.
    for (const char* path :
         {"game.videos.left",
          "game.videos.right",
          "game.stitching.frame_offsets",
          "game.stitching.input_start_times",
          "game.stitching.source_identity",
          "stitching.calibration_frame_selection",
          "stitching.frame_offsets",
          "stitching.input_cameras",
          "stitching.input_start_times",
          "stitching.sync_method",
          "hstream_ui.video_roles",
          "rink.scoreboard.camera"}) {
      const auto value = [&](const YAML::Node& doc) {
        const auto field = get_node(doc, path);
        return field ? YAML::Dump(*field) : std::string();
      };
      const auto current = value(latest);
      if (current != value(reserved_game) && current != value(saved))
        return absl::AbortedError("Camera configuration changed during preparation: " + std::string(path));
    }
    const auto merged = stitching::apply_game_config_diff(reserved_game, saved, latest);
    HM_RETURN_IF_ERROR(stitching::validate_player_frame_selection_sources(merged));
    HM_ASSIGN_OR_RETURN(result.camera_fingerprint, stitching::RinkMaskCameraFingerprint(merged));
    const auto serialized = YAML::Dump(merged);
    if (serialized != YAML::Dump(latest))
      HM_RETURN_IF_ERROR(stitching::publish_game_config(game, serialized + "\n"));
    return result;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Camera preparation configuration: " + std::string(error.what()));
  }
}

absl::StatusOr<CalibrationReferencePositions> PlanCalibrationPositions(
    int64_t stitch_reference_ns,
    uint64_t playback_start_ns,
    const std::string& rink_mask_frame_time,
    uint64_t duration_ns,
    int fps_n,
    int fps_d) {
  if (fps_n <= 0 || fps_d <= 0 || uint64_t(fps_d) * 1000000000 < uint64_t(fps_n))
    return absl::InvalidArgumentError("Calibration requires a positive frame rate on the nanosecond clock");
  const uint64_t period_numerator = uint64_t(fps_d) * 1000000000;
  if (duration_ns == std::numeric_limits<uint64_t>::max() || duration_ns < period_numerator / fps_n)
    return absl::FailedPreconditionError("Calibration requires a complete frame on the synchronized recording clock");
  CalibrationReferencePositions result{playback_start_ns, std::nullopt};
  if (stitch_reference_ns != 0) {
    const uint64_t magnitude =
        stitch_reference_ns < 0 ? uint64_t(-(stitch_reference_ns + 1)) + 1 : uint64_t(stitch_reference_ns);
    if (stitch_reference_ns < 0) {
      if (magnitude > duration_ns)
        return absl::OutOfRangeError("First calibration frame is outside the synchronized recording");
      // Duration is truncated to whole nanoseconds. Round the period up here:
      // a seek one nanosecond after the last frame advances the reader to EOS.
      // A single frame can have a duration one nanosecond below that period.
      const uint64_t period_ceil = (period_numerator + fps_n - 1) / fps_n;
      const uint64_t last_seek = duration_ns > period_ceil ? duration_ns - period_ceil : 0;
      result.alignment_ns = std::min(duration_ns - magnitude, last_seek);
    } else {
      result.alignment_ns = magnitude;
    }
  }
  if (result.alignment_ns >= duration_ns)
    return absl::OutOfRangeError("First calibration frame is outside the synchronized recording");
  auto mask = stitching::ParseRinkMaskFrameTime(rink_mask_frame_time);
  if (!mask.ok())
    return mask.status();
  if (*mask) {
    uint64_t position;
    HM_ASSIGN_OR_RETURN(position, stitching::ResolveRinkMaskFrameTime(**mask, duration_ns));
    result.mask_ns = position;
  }
  return result;
}

} // namespace hm::program
