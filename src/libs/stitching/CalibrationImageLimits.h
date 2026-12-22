#pragma once

#include <cstdint>

namespace hm::stitching {
inline constexpr uint32_t kMaximumCalibrationImageDimension = 65535;
inline constexpr uint64_t kMaximumCalibrationImagePixels = 256ULL * 1024ULL * 1024ULL;
} // namespace hm::stitching
