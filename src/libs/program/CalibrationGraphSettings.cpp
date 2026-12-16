#include "hstream/src/libs/program/CalibrationGraphSettings.h"

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
absl::StatusOr<unsigned> ResolveCalibrationFrameCount(const config::ProgramConfiguration& configuration) {
  // These are the spellings used by the NVIDIA configurator when an explicit
  // count is supplied for a promoted frame selection, in descending priority.
  const char* key = "stitching.calibration_frame_count";
  for (const char* path :
       {"pipeline.hmstitcher.calibration-frame-count",
        "pipeline.hmstitcher.calibration_frame_count",
        "hstream_ui.stitching_calibration.frame_count"}) {
    const auto rank = configuration.ranks.find(path);
    if (rank != configuration.ranks.end() && rank->second == 3) {
      key = path;
      break;
    }
  }
  const auto selected = get_node(configuration.values, key);
  if (!selected || !selected->IsScalar())
    return absl::InvalidArgumentError(std::string("Missing scalar ") + key);
  try {
    const auto value = selected->as<unsigned>();
    if (value < 1 || value > 64)
      return absl::InvalidArgumentError(std::string(key) + " must be in the range 1..64");
    return value;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string(key) + ": " + error.what());
  }
}

absl::StatusOr<int> ResolveCalibrationMaxWidth(const config::ProgramConfiguration& configuration) {
  // Higher layers win. Within one layer the canonical control wins first,
  // then the public property, then the private spelling. A structural width
  // still applies under the null (Auto) shipped baseline.
  std::optional<YAML::Node> selected;
  int best_rank = -1;
  auto consider = [&](const std::string& path) {
    const auto value = get_node(configuration.values, path);
    if (!value)
      return;
    const auto explicit_rank = configuration.ranks.find(path);
    const int rank = explicit_rank == configuration.ranks.end() ? 0 : explicit_rank->second;
    if (rank > best_rank || (rank == 0 && best_rank == 0 && selected->IsNull() && !value->IsNull())) {
      selected.emplace(*value);
      best_rank = rank;
    }
  };
  consider("stitching.max_output_width");
  for (const char* section : {"properties", "private-properties"}) {
    for (const char* spelling :
         {"max-output-width", "max_output_width", "stitch-max-output-width", "stitch_max_output_width"})
      consider(std::string("pipeline.hmstitcher.") + section + "." + spelling);
  }
  if (!selected)
    return absl::InvalidArgumentError("Missing stitching canvas width");
  if (selected->IsNull())
    return 0;
  try {
    const int width = selected->as<int>();
    if (width < 0)
      return absl::InvalidArgumentError("Stitching canvas width must be nonnegative or null");
    return width;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid stitching canvas width: ") + error.what());
  }
}
} // namespace hm::program
