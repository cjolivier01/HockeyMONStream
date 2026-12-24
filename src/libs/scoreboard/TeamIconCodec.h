#pragma once

#include <memory>
#include <string_view>

#include "absl/status/statusor.h"

#include "hstream/src/libs/scoreboard/ScoreboardTeams.h"

namespace hm::scoreboard {
absl::StatusOr<std::shared_ptr<const TeamIcon>> DecodeTeamIcon(std::string_view encoded);
} // namespace hm::scoreboard
