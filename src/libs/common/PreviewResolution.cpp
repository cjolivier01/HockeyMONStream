#include "PreviewResolution.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/UserConfig.h"

namespace hm::preview {
namespace {
uint64_t Required(const YAML::Node& node, const char* key, uint64_t low, uint64_t high) {
  if (!node[key] || !node[key].IsScalar())
    throw std::invalid_argument(std::string("Missing desktop_preview.") + key);
  const auto value = node[key].as<int64_t>();
  if (value < 0 || uint64_t(value) < low || uint64_t(value) > high)
    throw std::invalid_argument(std::string("Out-of-range desktop_preview.") + key);
  return value;
}
} // namespace

absl::StatusOr<PreviewReferenceGeometry> ReadPreviewReferenceGeometry(const YAML::Node& resolved) {
  try {
    const auto node = resolved["preview_reference"];
    if (!node || !node.IsMap())
      return absl::InvalidArgumentError("Missing resolved preview_reference configuration");
    PreviewReferenceGeometry geometry{};
    const auto read = [&](const char* key, unsigned maximum, unsigned* output) {
      if (!node[key] || !node[key].IsScalar())
        throw std::runtime_error(std::string("Missing preview_reference.") + key);
      const auto value = node[key].as<uint64_t>();
      if (value < 2 || value > maximum || value % 2)
        throw std::runtime_error(std::string("Out-of-range preview_reference.") + key);
      *output = static_cast<unsigned>(value);
    };
    read("program_width", 3840, &geometry.program_width);
    read("program_height", 2160, &geometry.program_height);
    read("source_width", 3840, &geometry.source_width);
    read("source_height", 2160, &geometry.source_height);
    return geometry;
  } catch (const std::exception& exception) {
    return absl::InvalidArgumentError(std::string("Invalid preview reference geometry: ") + exception.what());
  }
}

absl::StatusOr<DesktopResolution> ReadDesktopResolution(const YAML::Node& config, bool low_memory) {
  try {
    const auto node = config["desktop_preview"];
    if (!node || !node.IsMap())
      return absl::InvalidArgumentError("Missing desktop_preview configuration");
    DesktopResolution result{
        unsigned(Required(node, "max_width", 2, 16384)),
        unsigned(Required(node, "max_height", 2, 16384)),
        Required(node, "max_gpu_bytes", 4096, 4ULL * 1024 * 1024 * 1024),
        int(Required(node, "interpolation", 0, 4))};
    if (low_memory)
      result.max_gpu_bytes =
          std::min(result.max_gpu_bytes, Required(node, "low_memory_max_gpu_bytes", 4096, 4ULL * 1024 * 1024 * 1024));
    if ((result.max_width | result.max_height) & 1)
      return absl::InvalidArgumentError("Desktop preview limits must have even dimensions");
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

absl::StatusOr<DesktopResolution> LoadDesktopResolution() {
  const auto baseline = baseline_config::load();
  if (!baseline.ok())
    return baseline.status();
  const auto user = user_config::load_snapshot();
  if (!user.ok())
    return user.status();
  try {
    YAML::Node config = YAML::Clone(baseline->values);
    const auto override = static_cast<const YAML::Node&>(user->values)["desktop_preview"];
    if (override) {
      if (!override.IsMap())
        return absl::InvalidArgumentError("desktop_preview override must be a map");
      for (const auto& entry : override)
        config["desktop_preview"][entry.first.as<std::string>()] = YAML::Clone(entry.second);
    }
    return ReadDesktopResolution(config);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

uint64_t PreviewStorageBytes(unsigned width, unsigned height, unsigned pool_frames) {
  const uint64_t pitch = (uint64_t(width) * 4 + 255) & ~uint64_t(255);
  return pitch * height * (uint64_t(pool_frames) + 2);
}

absl::StatusOr<std::pair<unsigned, unsigned>> NativePreviewSize(
    const DesktopResolution& limits,
    unsigned width,
    unsigned height,
    unsigned pool_frames) {
  if (width < 2 || height < 2 || width > 65535 || height > 65535 || !pool_frames || pool_frames > 64 ||
      limits.max_width < 2 || limits.max_height < 2 || limits.max_width > 16384 || limits.max_height > 16384 ||
      limits.max_gpu_bytes < PreviewStorageBytes(2, 2, pool_frames))
    return absl::InvalidArgumentError("Invalid desktop preview geometry or GPU memory budget");
  double scale = std::min({1.0, double(limits.max_width) / width, double(limits.max_height) / height});
  auto fit = [&] {
    return std::make_pair(std::max(2U, unsigned(width * scale) & ~1U), std::max(2U, unsigned(height * scale) & ~1U));
  };
  auto size = fit();
  // Pitch alignment matters at the budget boundary. Refit the original aspect,
  // never clamp width and height independently or enlarge a small source.
  while (PreviewStorageBytes(size.first, size.second, pool_frames) > limits.max_gpu_bytes) {
    scale *= std::min(
        0.999, std::sqrt(double(limits.max_gpu_bytes) / PreviewStorageBytes(size.first, size.second, pool_frames)));
    size = fit();
  }
  return size;
}

} // namespace hm::preview
