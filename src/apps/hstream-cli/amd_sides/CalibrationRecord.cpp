// What the run's record says of a graph that prepares a calibration (CalibrationRecord.h).
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"

#include <atomic>
#include <exception>
#include <string>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"

namespace hm::application::amd::calibration {
namespace {
// The application's two words at the next graph's sinks.
std::atomic<bool> said_paced{false};
std::atomic<bool> said_preparing{false};
// The record of the graph the sources' side last began.
std::atomic<Record> begun{Record::kPlays};
} // namespace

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

uint64_t PairsOut(Record record, uint64_t pictures, const StitcherPairs* stitcher, const scan::GatedPairs* gate) {
  switch (record) {
    case Record::kPlays:
      return pictures;
    case Record::kPrepares:
    case Record::kKept:
      return stitcher ? pictures + stitcher->NotHandedOn() : pictures;
    case Record::kScans:
      return gate ? pictures + gate->NotHandedOn() : pictures;
  }
  return pictures;
}

void SinksWereTold(bool paced, bool preparing) {
  said_paced.store(paced);
  said_preparing.store(preparing);
}

absl::StatusOr<Record> RecordOfTheGraphBeingMade(const YAML::Node& document, uint64_t start_ns) {
  Graph graph;
  graph.paced = said_paced.load();
  graph.preparing = said_preparing.load();
  // A graph that prepares nothing plays whatever else its document holds, but for a player scan's graph,
  // which is known by its pipeline as the application's shaping of a scan's line leaves it: nothing else of
  // the document is read.
  if (!graph.preparing) {
    try {
      if (scan::IsAScansPipeline(document["pipeline"]))
        return Record::kScans;
    } catch (const std::exception&) {
      // A document whose pipeline does not read is no scan's.
    }
    return RecordOf(graph);
  }
  const auto pass = PreparationPass(document);
  if (!pass.ok())
    return pass.status();
  // A graph that only retains a plan's frames is retired for its calibration as a pass is.
  const auto retains = RetainsFrames(document);
  if (!retains.ok())
    return retains.status();
  const auto reference = ReferenceTime(document);
  if (!reference.ok())
    return reference.status();
  graph.pass = *pass || *retains;
  graph.start_ns = start_ns;
  graph.reference_ns = *reference;
  return RecordOf(graph);
}

void GraphBegan(Record record) {
  begun.store(record);
}

Record RecordOfTheGraph() {
  return begun.load();
}

namespace {
// A flag of the stitcher's private settings as the application writes one into a pipeline's document: on,
// off, or not there.
absl::StatusOr<bool> StitchersFlag(const YAML::Node& document, const char* key) {
  try {
    const auto value = hm::get_node(document, key);
    if (!value || value->IsNull())
      return false;
    // The application writes 1. A layer's own spelling is read as the stitcher's settings read a flag, and
    // what is neither a number nor a truth value, a list and a map among them, is refused below.
    try {
      return value->as<long long>() != 0;
    } catch (const YAML::Exception&) {
      return value->as<bool>();
    }
  } catch (const std::exception&) {
    return absl::InvalidArgumentError(std::string(key) + " must be a number or a truth value");
  }
}
} // namespace

absl::StatusOr<bool> PreparationPass(const YAML::Node& document) {
  return StitchersFlag(document, "pipeline.hmstitcher.private-properties.mask-preparation");
}

absl::StatusOr<bool> RetainsFrames(const YAML::Node& document) {
  return StitchersFlag(document, "pipeline.hmstitcher.private-properties.materialize-selected-frames-only");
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
