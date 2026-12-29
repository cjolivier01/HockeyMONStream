// What the run's record says of a graph that prepares a calibration (CalibrationRecord.h).
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"

#include <exception>
#include <string>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"

namespace hm::application::amd::calibration {

Record RecordOf(const Graph& graph) {
  if (!graph.preparing)
    return Record::kPlays;
  if (graph.pass)
    return Record::kPrepares;
  // The application's own rule for the graphs it makes again once a calibration is complete, asked as the
  // application asks it of a stage with one pipeline that calibrates and has not been made again.
  const bool made_again = !hm::pipeline_internal::stitch_frame_rewind_candidates(
                               graph.start_ns, graph.reference_ns, {{true, false, false}}, graph.paced)
                               .empty();
  return made_again ? Record::kPrepares : Record::kKept;
}

uint64_t PairsOut(Record record, uint64_t pictures, const StitcherPairs* stitcher) {
  return record == Record::kPlays || !stitcher ? pictures : pictures + stitcher->NotHandedOn();
}

absl::StatusOr<bool> PreparationPass(const YAML::Node& document) {
  const char* const kKey = "pipeline.hmstitcher.private-properties.mask-preparation";
  try {
    const auto value = hm::get_node(document, kKey);
    if (!value || value->IsNull())
      return false;
    if (!value->IsScalar())
      return absl::InvalidArgumentError(std::string(kKey) + " must be a number or a truth value");
    // The application writes 1. A layer's own spelling is read as the stitcher's settings read a flag.
    try {
      return value->as<long long>() != 0;
    } catch (const YAML::Exception&) {
      return value->as<bool>();
    }
  } catch (const std::exception&) {
    return absl::InvalidArgumentError(std::string(kKey) + " must be a number or a truth value");
  }
}

absl::StatusOr<int64_t> ReferenceTime(const YAML::Node& document) {
  const char* const kKey = "stitching.stitch_frame_time";
  try {
    const auto value = hm::get_node(document, kKey);
    if (!value)
      return 0;
    if (!value->IsScalar())
      return absl::InvalidArgumentError(std::string(kKey) + " must be a scalar HH:MM:SS or HH:MM:SS.mmm value");
    return hm::stitch_frame_time_to_nanoseconds(value->as<std::string>());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid ") + kKey + ": " + error.what());
  }
}

} // namespace hm::application::amd::calibration
