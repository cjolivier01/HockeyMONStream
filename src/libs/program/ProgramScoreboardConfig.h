#pragma once

#include <optional>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlan.h"

namespace hm::program {
struct ProgramScoreboardConfig {
  std::array<std::array<float, 2>, 4> polygon;
  std::string generation;
  int requested_width{}, requested_height{};
  bool show_real{}, show_generated{};
  // The settings those two sizes were resolved from: each size as configured,
  // pixels or "%N" of the output, and the scale as the number it parsed to.
  // The shared cropper resolves the sizes itself.
  std::string projected_width, projected_height;
  double scale;
  scoreboard::Position position;
  scoreboard::Orientation flip;
  std::optional<scoreboard::CameraRegion> camera_region;
};
// Whose arithmetic the two sizes are resolved and checked with. The default
// AMD renderer drops a size's fraction and then scales it, for saved corners
// and for the scoreboard camera alike. The shared cropper does that for saved
// corners, and for the scoreboard camera scales first and drops the fraction
// after, so a small size that the one refuses the other can still draw.
enum class ScoreboardSizes { kAmdRenderer, kSharedCropper };

// Resolve saved polygon, dimensions and placement without opening GPU state.
// Disabled and all-zero sentinel polygons return no overlay. An enabled overlay
// requires a saved polygon and its output-generation identity; interactive
// selection is still owned by the NVIDIA/desktop path.
absl::StatusOr<std::optional<ProgramScoreboardConfig>> ResolveProgramScoreboardConfig(
    const config::ProgramConfiguration& config,
    int output_width,
    int output_height,
    ScoreboardSizes sizes = ScoreboardSizes::kAmdRenderer,
    const scoreboard::ReadingSettings* readings = nullptr,
    bool layout_capture = false);
// Reparameterize the existing homography over the fitted rectangle, preserving
// all four source corners when the generated board needs part of the output.
absl::Status FitCombinedScoreboardPlan(scoreboard::Plan& plan, scoreboard::Position position, double scale);
absl::StatusOr<scoreboard::Plan> PrepareProgramScoreboard(
    const ProgramScoreboardConfig& config,
    const std::string& generation,
    int source_width,
    int source_height,
    int output_width,
    int output_height);
} // namespace hm::program
