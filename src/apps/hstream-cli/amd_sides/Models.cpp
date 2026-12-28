// Model preparation and the frame sampler for AMD, in the one application (ModelPreparation.h). No model
// is prepared, sampled or checked yet. A launch whose document runs none is prepared: there is nothing to
// do for it. One that runs a model is refused by the name of the section that runs it. Nothing is held
// either way, so releasing what was prepared is nothing. The low-memory profile keeps the detector in
// force: on AMD a detector's precision is its inference file's own.
// docs/gpu-backend-one-application-plan.md, units 22 and 23.
#include "src/apps/hstream-cli/ModelPreparation.h"

#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"

namespace {
// Whether a section of the pipeline is enabled, as the application's readers of an inference section take
// its flag: a section that has none is enabled.
bool Enabled(const YAML::Node& section) {
  const YAML::Node value = section["enable"];
  if (!value || !value.IsScalar())
    return true;
  try {
    return value.as<int>() != 0;
  } catch (...) {
    try {
      return value.as<bool>();
    } catch (...) {
      return true;
    }
  }
}

// Whether a feature's switch is on: 0 and 1, or a YAML boolean. One that is neither counts as on: the
// launch is then not taken for one that runs no model.
bool On(const YAML::Node& flag) {
  if (!flag || flag.IsNull())
    return false;
  if (flag.IsScalar() && (flag.Scalar() == "0" || flag.Scalar() == "1"))
    return flag.Scalar() == "1";
  try {
    return flag.as<bool>();
  } catch (...) {
    return true;
  }
}

// The first section of the pipeline that runs a model: an enabled inference section (primary-gie,
// secondary-gie*), the player analytics with a feature on, or the tracker with its appearance model on
// where the launch tracks for itself. They are the sections NVIDIA's preparation prepares a model for.
std::optional<std::string> SectionThatRunsAModel(const YAML::Node& pipeline, bool recorded_tracks) {
  if (!pipeline || !pipeline.IsMap())
    return std::nullopt;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if ((name.rfind("primary-gie", 0) == 0 || name.rfind("secondary-gie", 0) == 0) && Enabled(entry.second))
      return name;
  }
  const YAML::Node analytics = pipeline["player-analytics"];
  if (analytics && analytics.IsMap())
    for (const char* feature : {"pose", "jersey", "action", "team"})
      if (analytics[feature] && analytics[feature].IsMap() && On(analytics[feature]["enable"]))
        return std::string("player-analytics.") + feature;
  const YAML::Node tracker = pipeline["tracker"];
  if (!recorded_tracks && tracker && tracker.IsMap() && On(tracker["enable"]) && On(tracker["reid-enable"]))
    return std::string("tracker.reid-enable");
  return std::nullopt;
}
} // namespace

namespace hm::application {
absl::Status PrepareModels(YAML::Node pipeline, const std::filesystem::path&, const ModelPreparation& preparation) {
  preparation.announce("Preparing MIGraphX models and compiled programs");
  // What AMD's preparation is configured by, the model cache's policy among it, is `runtime.amd` of the
  // launch's resolved document, which `pipeline` is a part of. It has to resolve before anything is
  // prepared, as the AMD launcher resolves it before it prepares a GPU.
  const auto document = amd::ResolvedDocument();
  if (!document.ok())
    return document.status();
  const YAML::Node& resolved = *document;
  if (const YAML::Node own = resolved["pipeline"]; !own.IsDefined() || !own.is(pipeline))
    return absl::InternalError("Model preparation was handed a pipeline that is not its stage's resolved document's");
  if (const auto settings = hm::program::ResolveAmdProgramSettings(*document); !settings.ok())
    return settings.status();
  if (const auto section = SectionThatRunsAModel(pipeline, preparation.recorded_tracks))
    return amd::Unsupported("hm::application::PrepareModels", ("preparing the models of " + *section).c_str());
  return absl::OkStatus();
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
  // The profile keeps the file in force. NVIDIA's takes the FP16 file of a bundled detector; the
  // difference is kept on purpose.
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
