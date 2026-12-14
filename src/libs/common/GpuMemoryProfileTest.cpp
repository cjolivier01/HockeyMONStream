#include "hstream/src/libs/common/GpuMemoryProfile.h"

#include <iostream>

int main() {
  using hm::inference::ReadGpuMemoryProfile;
  const auto baseline = YAML::Load("runtime: {gpu_memory_profile: auto}");
  const auto user = YAML::Load("runtime: {gpu-memory-profile: standard}");
  const auto launch = YAML::Load("runtime: {gpu_memory_profile: low}");
  const auto check = [&](const std::vector<YAML::Node>& layers, const std::string& expected) {
    const auto actual = ReadGpuMemoryProfile(layers);
    return actual.ok() && *actual == expected;
  };
  if (!check({baseline}, "auto") || !check({baseline, user}, "standard") || !check({baseline, user, launch}, "low") ||
      !check({baseline, YAML::Load("runtime: {gpu_memory_profile: standard, gpu-memory-profile: low}")}, "low") ||
      !check({baseline, YAML::Load("runtime: {gpu_memory_profile: ' Low_Memory '}")}, "low") ||
      !check({baseline, YAML::Load("runtime: {gpu_memory_profile: normal}")}, "standard") ||
      ReadGpuMemoryProfile({YAML::Load("{}")}).ok() ||
      ReadGpuMemoryProfile({baseline, YAML::Load("runtime: {gpu_memory_profile: unknown}")}).ok() ||
      !hm::inference::UseLowMemoryProfile(6ULL * 1024 * 1024 * 1024) ||
      !hm::inference::UseLowMemoryProfile(8ULL * 1024 * 1024 * 1024) ||
      hm::inference::UseLowMemoryProfile(8ULL * 1024 * 1024 * 1024 + 1)) {
    std::cerr << "GPU memory profile precedence, aliases or device threshold failed\n";
    return 1;
  }
}
