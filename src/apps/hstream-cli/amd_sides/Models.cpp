// Model preparation and the frame sampler for AMD, in the one application (ModelPreparation.h). Nothing
// is prepared, sampled or checked yet: each function says so by its name. Nothing is held either, so
// releasing what was prepared is the one thing that is done, and it is nothing.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "src/apps/hstream-cli/ModelPreparation.h"

#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application {
absl::Status PrepareModels(YAML::Node, const std::filesystem::path&, const ModelPreparation&) {
  return amd::Unsupported("hm::application::PrepareModels", "preparing the models of a launch");
}

void ReleasePreparedModels() {}

absl::StatusOr<std::string> SelectedBenchmarkDetector(const YAML::Node&, const std::filesystem::path&) {
  return amd::Unsupported("hm::application::SelectedBenchmarkDetector", "the detection benchmark's detector");
}

absl::Status ReportDetectionBenchmark(const YAML::Node&, const std::filesystem::path&, const std::string&) {
  return amd::Unsupported("hm::application::ReportDetectionBenchmark", "the detection benchmark's record");
}

absl::Status CheckDetectorDevice(const _AppCtx&, std::set<unsigned>&) {
  return amd::Unsupported("hm::application::CheckDetectorDevice", "checking the detector on its device");
}

std::optional<std::string> LowMemoryDetectorFile(const std::filesystem::path&, const std::vector<std::string>&) {
  amd::SayUnsupported("hm::application::LowMemoryDetectorFile", "choosing a detector for a device with little memory");
  return std::nullopt;
}

absl::StatusOr<std::unique_ptr<FrameSampler>> CreateFrameSampler(
    _AppCtx*,
    const std::filesystem::path&,
    const std::filesystem::path&,
    uint64_t,
    size_t,
    int,
    int) {
  return amd::Unsupported("hm::application::CreateFrameSampler", "sampling frames for a quantized detector");
}

absl::Status VerifyFrameSamples(const std::filesystem::path&) {
  return amd::Unsupported("hm::application::VerifyFrameSamples", "verifying sampled frames");
}
} // namespace hm::application
