#include "hstream/src/libs/program/CalibrationGraphSettings.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
std::string ExpectedHuginGenerationProperty(const std::string& generation) {
  std::unique_ptr<gchar, decltype(&g_free)> digest(
      g_compute_checksum_for_string(G_CHECKSUM_SHA256, generation.data(), generation.size()), g_free);
  return std::string(";expected-hugin-generation-sha256=") + digest.get();
}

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
namespace {
int ExplicitRank(const config::ProgramConfiguration& config, const char* path) {
  const auto it = config.ranks.find(path);
  return it == config.ranks.end() ? -1 : it->second;
}

// Match the canonical-to-native property mapping in Configurator. An explicit
// native property wins a tie. A structural value overrides a baseline value
// only when the native property has a value of its own.
bool NativeOverrides(const config::ProgramConfiguration& config, const char* canonical, const char* native) {
  const int canonical_rank = std::max(0, ExplicitRank(config, canonical));
  const int native_rank = ExplicitRank(config, native);
  const auto value = get_node(config.values, native);
  return value &&
      ((native_rank >= 1 && native_rank >= canonical_rank) ||
       (native_rank < 0 && canonical_rank == 0 && !value->IsNull()));
}
} // namespace

absl::StatusOr<stitching::CanvasRenderer> ResolveCalibrationCanvasRenderer(const config::ProgramConfiguration& config) {
  constexpr auto canonical = "stitching.canvas_renderer";
  constexpr auto native = "pipeline.hmstitcher.canvas-renderer";
  if (!get_node(config.values, canonical))
    return absl::InvalidArgumentError("Effective baseline is missing supported key stitching.canvas_renderer");
  const char* path = NativeOverrides(config, canonical, native) ? native : canonical;
  const auto value = get_node(config.values, path);
  const std::string rule = std::string(path) + " must be \"native\" or \"hugin\"";
  if (!value->IsScalar())
    return absl::InvalidArgumentError(rule);
  const auto raw = value->as<std::string>();
  auto renderer = stitching::ParseCanvasRenderer(raw);
  if (!renderer.ok())
    return absl::InvalidArgumentError(rule + ", not \"" + raw + "\"");
  return renderer;
}

absl::StatusOr<double> ResolveCalibrationRotation(const config::ProgramConfiguration& config) {
  const char* canonical = "stitching.post_stitch_rotate_degrees";
  for (const char* alias :
       {"stitching.stitch_rotate_degrees",
        "stitching.stitch-rotate-degrees",
        "game.stitching.post_stitch_rotate_degrees",
        "game.stitching.stitch_rotate_degrees",
        "game.stitching.stitch-rotate-degrees"}) {
    if (ExplicitRank(config, alias) > ExplicitRank(config, canonical) && get_node(config.values, alias))
      canonical = alias;
  }
  constexpr auto dashed = "pipeline.hmstitcher.post-stitch-rotate-degrees";
  constexpr auto underscored = "pipeline.hmstitcher.post_stitch_rotate_degrees";
  const char* native = dashed;
  if (get_node(config.values, underscored) &&
      (!get_node(config.values, dashed) || ExplicitRank(config, underscored) > ExplicitRank(config, dashed)))
    native = underscored;
  const char* path = canonical;
  if (NativeOverrides(config, canonical, native) || !get_node(config.values, canonical)) {
    // A null native property leaves the next spelling available, just as
    // effective_stitch_output_rotation does after the properties are mapped.
    for (const char* candidate : {native, underscored}) {
      const auto value = get_node(config.values, candidate);
      if (value && !value->IsNull()) {
        path = candidate;
        break;
      }
    }
  }
  const auto value = get_node(config.values, path);
  if (!value || value->IsNull())
    return 0.;
  try {
    const double angle = value->as<double>();
    if (!std::isfinite(angle))
      return absl::InvalidArgumentError(std::string(path) + " must be finite");
    return angle == 0.0 ? 0.0 : angle;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid " + std::string(path) + ": " + error.what());
  }
}
} // namespace hm::program
