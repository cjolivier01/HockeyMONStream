// What the AMD start-up reads of a launch that frames by the rink map (RinkFramingLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include "src/apps/hstream-cli/amd_sides/RinkFramingLaunch.h"

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/program/ProgramRinkFraming.h"
#include "hstream/src/libs/stitching/TransactionState.h"

namespace hm::application::amd {
namespace {
// The most a saved rink map may hold, as its load reads it (stitching/PlaybackRinkMap.cpp).
constexpr size_t kMostRinkMap = 512 * 1024;
} // namespace

std::optional<std::string> RinkFramingNotPlayed(const ProgramLaunch& launch) {
  const std::string refuses = "a Program launch the AMD launcher refuses: ";
  const auto framing = hm::program::ResolveProgramRinkFraming(launch.configuration);
  if (!framing.ok())
    return refuses + std::string(framing.status().message());
  if (!*framing)
    return std::nullopt;
  // The map's file, as the load reads it first and with no lock: one bounded read of a regular file.
  const auto saved = hm::stitching::read_bounded_regular_file_no_follow(
      hm::game_storage::StateDirectory(launch.game) / "rink-map.yaml", kMostRinkMap, "saved rink map");
  if (!saved.ok())
    return refuses + kFramingCannotStart + kNoSavedRinkMap + kFramingReviewTheMap;
  return std::nullopt;
}

} // namespace hm::application::amd
