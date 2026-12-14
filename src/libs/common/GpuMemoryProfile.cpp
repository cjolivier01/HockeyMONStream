#include "GpuMemoryProfile.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::inference {
absl::StatusOr<uint64_t> GpuTotalMemoryBytes(unsigned device) {
  cudaDeviceProp properties{};
  const auto status = cudaGetDeviceProperties(&properties, device);
  if (status != cudaSuccess)
    return absl::FailedPreconditionError(
        "Cannot query GPU " + std::to_string(device) + ": " + cudaGetErrorString(status));
  return static_cast<uint64_t>(properties.totalGlobalMem);
}

absl::StatusOr<std::string> ReadGpuMemoryProfile(const std::vector<YAML::Node>& layers) {
  std::optional<std::string> selected;
  try {
    for (const auto& layer : layers) {
      if (!layer || !layer.IsMap())
        continue;
      const auto runtime = layer["runtime"];
      if (!runtime)
        continue;
      if (!runtime.IsMap()) {
        selected.reset();
        continue;
      }
      for (const char* key : {"gpu_memory_profile", "gpu-memory-profile"}) {
        if (runtime[key] && runtime[key].IsScalar())
          selected = runtime[key].as<std::string>();
      }
    }
    if (!selected)
      return absl::InvalidArgumentError("Missing runtime.gpu_memory_profile");
    auto profile = *selected;
    const auto first = profile.find_first_not_of(" \t\r\n");
    profile = first == std::string::npos ? "" : profile.substr(first, profile.find_last_not_of(" \t\r\n") - first + 1);
    std::transform(profile.begin(), profile.end(), profile.begin(), [](unsigned char c) { return std::tolower(c); });
    std::replace(profile.begin(), profile.end(), '_', '-');
    if (profile == "low-memory")
      profile = "low";
    if (profile == "full" || profile == "normal")
      profile = "standard";
    if (profile != "auto" && profile != "low" && profile != "standard")
      return absl::InvalidArgumentError(
          "runtime.gpu_memory_profile must be auto, low, or standard (got '" + profile + "')");
    return profile;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

bool UseLowMemoryProfile(uint64_t total_memory_bytes) {
  return total_memory_bytes <= 8ULL * 1024ULL * 1024ULL * 1024ULL;
}
} // namespace hm::inference
