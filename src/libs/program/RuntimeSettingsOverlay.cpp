#include "hstream/src/libs/program/RuntimeSettingsOverlay.h"

#include "hstream/src/libs/stitching/TransactionState.h"

namespace hm::program {
absl::StatusOr<YAML::Node> ReadRuntimeSettingsOverlay(const std::filesystem::path& path) {
  auto bytes = stitching::read_bounded_regular_file_no_follow(path, 16 * 1024 * 1024, "runtime settings overlay");
  if (!bytes.ok())
    return bytes.status();
  try {
    const auto overlay = YAML::Load(*bytes);
    if (!overlay.IsMap())
      return absl::InvalidArgumentError("Runtime settings overlay must be a root mapping");
    return overlay;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid runtime settings overlay: " + std::string(error.what()));
  }
}
} // namespace hm::program
