#pragma once

#include <cstdint>
#include <utility>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::preview {

// Desktop limits only. Network encoders retain their own dimensions and bounds.
// The budget includes converter frames and two frame equivalents for the GL
// texture/mip pyramid. Producer/decoder surfaces belong to their existing pools.
struct DesktopResolution {
  unsigned max_width, max_height;
  uint64_t max_gpu_bytes;
  int interpolation;
};

absl::StatusOr<DesktopResolution> ReadDesktopResolution(const YAML::Node& config);
absl::StatusOr<DesktopResolution> LoadDesktopResolution();
absl::StatusOr<std::pair<unsigned, unsigned>> NativePreviewSize(
    const DesktopResolution& limits,
    unsigned width,
    unsigned height,
    unsigned pool_frames);
uint64_t PreviewStorageBytes(unsigned width, unsigned height, unsigned pool_frames);

} // namespace hm::preview
