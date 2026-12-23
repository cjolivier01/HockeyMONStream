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
  return config::EffectiveCalibrationFrameCount(configuration.values, configuration.ranks);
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

namespace {
// An option's value is text. `null` and `~` there mean what a null in a settings file means.
bool ClearedRotation(const YAML::Node& value) {
  return value.IsNull() || (value.IsScalar() && (value.Scalar() == "null" || value.Scalar() == "~"));
}

// The stitcher element reads this setting from its private settings under either name, written with `-` or `_`.
bool NamesRotation(std::string key) {
  std::replace(key.begin(), key.end(), '_', '-');
  return key == "post-stitch-rotate-degrees" || key == "stitch-rotate-degrees";
}

// The NVIDIA application hands the stitcher the entries of its `properties` and `private-properties` maps and
// gives the launch's rotation the last word. The AMD runners build the stitcher's settings themselves. They read
// other settings from those maps and not the rotation, so an angle named there that is not the one they give
// the stitcher would be dropped. It is refused under each key of this setting: the four spellings the element
// takes under `private-properties`, and under `properties` its one typed property and the two
// `stitch-rotate-degrees` spellings, which are no property of the element and fail an NVIDIA launch.
absl::Status ValidateStitcherMapRotations(const config::ProgramConfiguration& config, double angle) {
  for (const char* map : {"pipeline.hmstitcher.properties", "pipeline.hmstitcher.private-properties"}) {
    const auto entries = get_node(config.values, map);
    if (!entries || !entries->IsMap())
      continue;
    for (const auto& entry : *entries) {
      if (!entry.first.IsScalar() || !NamesRotation(entry.first.Scalar()))
        continue;
      const std::string path = std::string(map) + "." + entry.first.Scalar();
      double named = 0;
      try {
        named = ClearedRotation(entry.second) ? 0. : entry.second.as<double>();
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid " + path + ": " + error.what());
      }
      // A value that is no number is no angle either: the comparison refuses it.
      if (!(named == angle))
        return absl::InvalidArgumentError(
            "Set the stitched output's rotation with stitching.post_stitch_rotate_degrees or "
            "pipeline.hmstitcher.post-stitch-rotate-degrees: " +
            path + " asks for another rotation, where the AMD runners do not read it");
    }
  }
  return absl::OkStatus();
}
} // namespace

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
      if (value && !ClearedRotation(*value)) {
        path = candidate;
        break;
      }
    }
  }
  const auto value = get_node(config.values, path);
  double angle = 0;
  if (value && !ClearedRotation(*value)) {
    try {
      angle = value->as<double>();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + std::string(path) + ": " + error.what());
    }
    if (!std::isfinite(angle))
      return absl::InvalidArgumentError(std::string(path) + " must be finite");
    if (angle == 0.0)
      angle = 0.0;
  }
  auto status = ValidateStitcherMapRotations(config, angle);
  if (!status.ok())
    return status;
  return angle;
}
} // namespace hm::program
