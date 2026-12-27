// NVIDIA's answer to the one question of ModelPreparation.h that the configurator asks: under the
// low-memory profile a bundled detector runs at FP16. A library of its own, so that a test that
// compiles the configurator without the application's other sources links the answer too.
#include "ModelPreparation.h"

namespace hm::application {

std::optional<std::string> LowMemoryDetectorFile(
    const std::filesystem::path& detector_config,
    const std::vector<std::string>& detector_prefixes) {
  const std::string detector_name = detector_config.filename().string();
  // Upgrade whichever bundled detector is in force to its FP16 variant.
  for (const std::string& prefix : detector_prefixes) {
    if (detector_name != prefix + ".yaml")
      continue;
    return (detector_config.parent_path() / (prefix + "_fp16.yaml")).string();
  }
  return std::nullopt;
}

} // namespace hm::application
