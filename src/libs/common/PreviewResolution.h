#pragma once

#include <cstdint>
#include <utility>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::preview {

// Desktop limits only. Network encoders retain their own dimensions and bounds.
// The budget includes converter frames and two frame equivalents for the GL
// texture/mip pyramid. Producer/decoder surfaces belong to their existing pools.
struct PreviewReferenceGeometry {
  unsigned program_width, program_height, source_width, source_height;
};
// Overlay sizes are independent of desktop textures and encoded dimensions.
absl::StatusOr<PreviewReferenceGeometry> ReadPreviewReferenceGeometry(const YAML::Node& config);

struct DesktopResolution {
  unsigned max_width, max_height;
  uint64_t max_gpu_bytes;
  int interpolation;
};

absl::StatusOr<DesktopResolution> ReadDesktopResolution(const YAML::Node& config, bool low_memory = false);
absl::StatusOr<DesktopResolution> LoadDesktopResolution();
absl::StatusOr<std::pair<unsigned, unsigned>> NativePreviewSize(
    const DesktopResolution& limits,
    unsigned width,
    unsigned height,
    unsigned pool_frames);
uint64_t PreviewStorageBytes(unsigned width, unsigned height, unsigned pool_frames);

} // namespace hm::preview
