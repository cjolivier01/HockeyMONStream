#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yaml-cpp/yaml.h"

#include "absl/status/statusor.h"

namespace hm::inference {
// Query the build's selected CUDA/HIP runtime, honoring its visible devices.
absl::StatusOr<uint64_t> GpuTotalMemoryBytes(unsigned device);
// Layers are supplied in precedence order. Callers omit game tuning: this is
// a machine/session policy. Aliases at the same rank prefer the dashed spelling.
absl::StatusOr<std::string> ReadGpuMemoryProfile(const std::vector<YAML::Node>& layers);
bool UseLowMemoryProfile(uint64_t total_memory_bytes);
} // namespace hm::inference
