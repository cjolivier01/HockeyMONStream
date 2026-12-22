#pragma once

#include <filesystem>
#include <functional>

#include <yaml-cpp/yaml.h>
#include "absl/status/status.h"

namespace hm::scoreboard {

// Checks the geometry and input needed for the editor's initial frame. Run on
// a worker: generation validation and local video header probes can involve I/O.
// Never connects to a live source or decodes an image.
absl::Status CheckLayoutFrameEligibility(
    const std::filesystem::path& game,
    const YAML::Node& scoreboard,
    const std::function<bool()>& cancelled = {});

} // namespace hm::scoreboard
