#pragma once

#include <array>
#include <map>
#include <string>

#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
struct RankedBlendSettings {
  stitching::ResolvedBlendSettings settings;
  int mode_rank = 0;
  int feather_rank = 0;
};

struct RankedMinimizeBlendSettings {
  bool enabled;
  int rank;
};

absl::StatusOr<RankedMinimizeBlendSettings> ResolveProgramMinimizeBlendSettings(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks);

// Saved layers retain their values for null inheritance. A structural application
// contributes only its effective values, at the same rank as the shipped baseline.
absl::StatusOr<RankedBlendSettings> ResolveProgramBlendSettings(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks);
} // namespace hm::program
