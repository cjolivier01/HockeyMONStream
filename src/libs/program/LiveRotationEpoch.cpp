#include "hstream/src/libs/program/LiveRotationEpoch.h"

#include <exception>
#include <filesystem>
#include <system_error>

#include <yaml-cpp/yaml.h>

#include "absl/strings/str_cat.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"

namespace hm::program {
namespace {
std::string Text(const YAML::Node& saved, const char* path) {
  const auto node = get_node(saved, path);
  return node && node->IsScalar() ? node->Scalar() : std::string();
}

// The stitching library's words for an epoch the game does not back.
constexpr char kUnauthorized[] = "Live output rotation requires the current pending authorization";
constexpr char kSuperseded[] = "Live output epoch authorization was superseded";
constexpr char kCorners[] = "Live output epoch scoreboard does not match its authorized rotation";
// The corners of an output that is not the completed one: none.
constexpr char kNoCorners[] = "0,0,0,0,0,0,0,0";
// How a game comes to keep the frame of its timed mask.
constexpr char kHow[] =
    ". Stop, set the rotation and play: that launch makes the mask again and keeps the frame it was made from";

// What the stitcher will read when it makes the changed output's mask: the
// frame the saved mask names, in the game's store of them
// (`stitching/RinkMaskInputStore`), which describes each one in a manifest
// beside it. The stitcher validates the frame under the artifact lock, hash
// and all. This reads the description alone, and refuses what it can be sure
// of: a manifest it cannot read is left to the stitcher.
absl::Status KeptFrameServes(const LiveRotationRun& run, const YAML::Node& saved) {
  const auto id = Text(saved, "rink.mask_frame.input_id");
  const bool named = id.size() == 64 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
  const auto bundle = game_storage::StateDirectory(run.game) / "rink-mask-input" / id;
  std::error_code error;
  if (!named || !std::filesystem::is_directory(bundle, error))
    return absl::FailedPreconditionError(
        absl::StrCat(
            "The game kept no recording frame for its rink mask, so the mask cannot be made again for another "
            "rotation while the game plays",
            kHow));
  try {
    const auto manifest = YAML::LoadFile((bundle / "manifest.yaml").string());
    const auto text = [&](const char* key) {
      return manifest[key] && manifest[key].IsScalar() ? manifest[key].Scalar() : std::string();
    };
    if (text("format") != *run.kept_frame_format || text("width") != std::to_string(run.width) ||
        text("height") != std::to_string(run.height) || text("hugin_generation") != run.hugin_generation)
      return absl::FailedPreconditionError(
          absl::StrCat(
              "The recording frame kept for the rink mask is of another calibration, canvas or precision than this "
              "run's",
              kHow));
  } catch (const std::exception&) {
  }
  return absl::OkStatus();
}
} // namespace

absl::StatusOr<LiveRotation> AdmitLiveRotation(const LiveRotationRun& run, std::string_view value) {
  if (run.game.empty() || run.hugin_generation.empty() || !run.width || !run.height)
    return absl::InvalidArgumentError("A live rotation requires the run's game, calibration and canvas");
  stitching::LiveOutputEpoch epoch;
  HM_ASSIGN_OR_RETURN(epoch, stitching::parse_live_output_epoch(value));
  LiveRotation admitted;
  admitted.degrees = epoch.post_stitch_rotate_degrees;
  admitted.epoch.authorization = epoch.authorization_id;
  HM_ASSIGN_OR_RETURN(
      admitted.epoch.generation,
      stitching::stitched_output_generation_id(run.hugin_generation, admitted.degrees, run.width, run.height));
  // The stitcher would make this output's rink mask, and none is made for a
  // rotation NVIDIA's stitcher is not given unchanged.
  if (run.makes_mask)
    HM_RETURN_IF_ERROR(ValidateMaskRotation(admitted.degrees));
  // A run that replays a recording produces the recording's output and no
  // other: its replacement elements hold every frame to it.
  if (!run.fixed_output.empty() && admitted.epoch.generation != run.fixed_output)
    return absl::FailedPreconditionError(
        "The stitched output is not turned while a recording is replayed: its detections are of the output it was "
        "recorded from");

  YAML::Node saved;
  {
    const auto lock = stitching::GameConfigTransactionLock::Acquire(run.game);
    if (!lock.ok())
      return lock.status();
    try {
      saved = YAML::LoadFile(game_storage::StatePath(run.game, "config.yaml").string());
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError(absl::StrCat("Cannot read the game's saved settings: ", error.what()));
    }
  }
  const auto completed = Text(saved, "rink.stitched_output_generation");
  bool active = false;
  if (!completed.empty())
    HM_ASSIGN_OR_RETURN(active, stitching::live_stitched_output_authorization_is_active(saved));
  if (!epoch.authorization_id.empty()) {
    // The output's name holds the calibration the run loaded and its canvas,
    // so the pending output is the run's own turned by this angle.
    if (!active || Text(saved, "rink.stitched_output_pending_authorization_id") != epoch.authorization_id ||
        Text(saved, "rink.stitched_output_pending_generation") != admitted.epoch.generation)
      return absl::AbortedError(kSuperseded);
    if (admitted.epoch.generation != completed && epoch.scoreboard_property_value != kNoCorners)
      return absl::AbortedError(kCorners);
  } else {
    // Corners come with an authorization only.
    if (!epoch.scoreboard_property_value.empty())
      return absl::AbortedError(kCorners);
    if (completed.empty() ? run.makes_mask : active || completed != admitted.epoch.generation)
      return absl::AbortedError(kUnauthorized);
  }
  if (run.makes_mask && run.kept_frame_format && completed != admitted.epoch.generation)
    HM_RETURN_IF_ERROR(KeptFrameServes(run, saved));
  admitted.completed = completed;
  return admitted;
}

std::string EpochWithChosenCorners(std::string_view epoch, std::string_view corners) {
  const auto given = stitching::parse_live_output_epoch(epoch);
  if (!given.ok())
    return {};
  const auto chosen = stitching::live_output_epoch_with_chosen_scoreboard(*given, corners);
  return chosen ? stitching::serialize_live_output_epoch(*chosen) : std::string();
}
} // namespace hm::program
