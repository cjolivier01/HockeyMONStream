#pragma once

#include <filesystem>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::program {
// Read the run-only root mapping without following a file symlink.
absl::StatusOr<YAML::Node> ReadRuntimeSettingsOverlay(const std::filesystem::path& path);
} // namespace hm::program
