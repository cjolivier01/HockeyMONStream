// A detector that passes frames by (DetectorInterval.h).
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include "src/apps/hstream-cli/amd_sides/DetectorInterval.h"

#include <string>

#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd::models {

absl::Status IntervalIsTheSections(const DetectorRequest& request) {
  // The section's interval stands in the file's place: the launch's own, which the start-up held to the
  // launcher's bound.
  if (request.interval)
    return absl::OkStatus();
  // The inference file as the detector is made from it: its own interval is in force.
  const auto inference = ReadDetectorInference(request);
  if (!inference.ok())
    return inference.status();
  const YAML::Node interval = (*inference)["property"]["interval"];
  int passed_by = 0;
  if (interval.IsDefined() && !interval.IsNull()) {
    try {
      passed_by = interval.as<int>();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError(
          "The detector's inference file " + request.inference_file.string() + ": interval is not a whole number");
    }
  }
  if (passed_by == 0)
    return absl::OkStatus();
  return Unsupported(
      "hm::application::PrepareModels",
      ("an interval that only the detector's inference file names (interval of " + request.inference_file.string() +
       " is " + std::to_string(passed_by) + ")")
          .c_str());
}

} // namespace hm::application::amd::models
