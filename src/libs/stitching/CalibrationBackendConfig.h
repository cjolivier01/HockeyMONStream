#pragma once

#include <optional>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::stitching {
// Restore private settings before applying user and launch overrides.
bool RestoreCalibrationBackendChoices(YAML::Node& game);

// Resolve the calibration choices used by the worker and materialize them in
// the game document. Keep prior game intent so a later run can inherit new
// user defaults. An engaged result must be published with the game changes
// and the generation reservation in one transaction.
absl::StatusOr<std::optional<StitchingBackendChoices>> PrepareCalibrationBackendChoices(
    YAML::Node& effective,
    const YAML::Node& lower,
    YAML::Node& game,
    const YAML::Node& persisted,
    const config::LeafRanks& ranks,
    bool restored_generated,
    bool reserve_generation);
} // namespace hm::stitching
