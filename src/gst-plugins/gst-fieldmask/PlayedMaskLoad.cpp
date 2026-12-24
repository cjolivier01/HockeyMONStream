#include "PlayedMaskLoad.h"

#include <utility>

#include "absl/status/status.h"

#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::fieldmask {
namespace {
// The live authorization pending in a game: the output it is for and its own
// name. Two empty strings where none is pending, or its owner has gone.
absl::StatusOr<std::pair<std::string, std::string>> PendingAuthorization(const std::filesystem::path& game) {
  const auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game);
  if (!lock.ok())
    return lock.status();
  try {
    const YAML::Node saved = YAML::LoadFile((game / "_hockeymon" / "config.yaml").string());
    bool active = false;
    HM_ASSIGN_OR_RETURN(active, hm::stitching::live_stitched_output_authorization_is_active(saved));
    if (!active)
      return std::pair<std::string, std::string>();
    return std::pair<std::string, std::string>(
        saved["rink"]["stitched_output_pending_generation"].as<std::string>(),
        saved["rink"]["stitched_output_pending_authorization_id"].as<std::string>());
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(
        std::string("Cannot read the game's pending output authorization: ") + error.what());
  }
}
} // namespace

absl::StatusOr<cv::Mat> LoadPlayedMask(
    const std::filesystem::path& game,
    const std::string& generation,
    const std::string& hugin_generation,
    const std::string& invalidation,
    const std::string& fingerprint) {
  std::pair<std::string, std::string> before, after;
  HM_ASSIGN_OR_RETURN(before, PendingAuthorization(game));
  for (int reads = 1;; ++reads) {
    if (before.first == generation)
      return absl::AbortedError("A live stitched-output authorization owns artifact publication");
    auto mask = hm::stitching::load_field_mask_for_loaded_generation(
        game.string(), generation, hugin_generation, invalidation, fingerprint);
    if (!mask.ok())
      return mask;
    HM_ASSIGN_OR_RETURN(after, PendingAuthorization(game));
    if (after == before)
      return mask;
    if (reads == 4)
      return absl::AbortedError("Live stitched-output authorizations kept changing while the saved rink mask was read");
    before = std::move(after);
  }
}
} // namespace hm::fieldmask
