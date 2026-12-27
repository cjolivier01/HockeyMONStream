// The identity functions' header by itself, as a file both backends compile includes it: its target
// names nothing of CUDA's. The functions are defined for NVIDIA alone, so nothing here calls one.
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"

#include <cstdint>
#include <string>
#include <type_traits>

static_assert(std::is_same_v<decltype(&hm::inference::TensorRtGpuName), absl::StatusOr<std::string> (*)(unsigned)>);
static_assert(
    std::is_same_v<decltype(&hm::inference::CudaGpuTotalMemoryBytes), absl::StatusOr<uint64_t> (*)(unsigned)>);
static_assert(std::is_same_v<decltype(&hm::inference::SanitizeGpuName), std::string (*)(std::string)>);
static_assert(
    std::is_same_v<decltype(&hm::inference::ResolveGpuEnginePath), std::string (*)(std::string, const std::string&)>);

// The memory profile's functions come with the header, and both backends define them.
int main() {
  const uint64_t limit = 8ULL << 30;
  return hm::inference::UseLowMemoryProfile(limit) && !hm::inference::UseLowMemoryProfile(limit + 1) ? 0 : 1;
}
