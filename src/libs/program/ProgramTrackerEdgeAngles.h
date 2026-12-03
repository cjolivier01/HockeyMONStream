#pragma once

#include <utility>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// Resolve the geometry vpplaytracker applies when loading the native camera YAML.
absl::StatusOr<std::pair<float, float>> ResolveProgramTrackerEdgeAngles(
    const config::ProgramConfiguration& config,
    const YAML::Node& baseline);
} // namespace hm::program
