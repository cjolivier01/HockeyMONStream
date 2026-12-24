#pragma once

#include <optional>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlan.h"

namespace hm::program {
// How a launch's scoreboard corners stand.
enum class ScoreboardCorners {
  // Corners are saved, with the stitched output they were chosen on, or the
  // scoreboard camera supplies the picture.
  kSaved,
  // No layer holds corners, and the board is drawn or a reading layout reads
  // it: someone has to choose them.
  kUnselected,
  // The saved corners are the four zeros that switch the overlay off.
  kSwitchedOff,
};
struct ProgramScoreboardConfig {
  // Read only where `corners` is kSaved: otherwise the polygon is zeros and
  // the generation empty.
  ScoreboardCorners corners = ScoreboardCorners::kSaved;
  std::array<std::array<float, 2>, 4> polygon;
  std::string generation;
  int requested_width{}, requested_height{};
  bool show_real{};
  std::optional<scoreboard::Teams> graphic_teams;
  // The settings those two sizes were resolved from: each size as configured,
  // pixels or "%N" of the output, and the scale as the number it parsed to.
  // The shared cropper resolves the sizes itself.
  std::string projected_width, projected_height;
  double scale;
  scoreboard::Position position;
  scoreboard::Orientation flip;
  std::optional<scoreboard::CameraRegion> camera_region;
};
// Which consumer a launch's scoreboard is resolved for.
//
// The two differ in arithmetic. The default AMD renderer drops a size's
// fraction and then scales it, for saved corners and for the scoreboard camera
// alike. The shared cropper does that for saved corners, and for the
// scoreboard camera scales first and drops the fraction after, so a small size
// that the one refuses the other can still draw.
//
// They also differ in what they can do about corners that are not saved. The
// default renderer draws saved corners and nothing else. The shared cropper
// runs the selector, at the first picture of a game that has none and when the
// operator asks, so a launch for it resolves the placement whatever the
// corners' state and says which state that is.
enum class ScoreboardSizes { kAmdRenderer, kSharedCropper };

// Resolve saved polygon, dimensions and placement without opening GPU state.
// A switched-off overlay returns no overlay.
//
// For the default renderer the four-zero polygon returns no overlay either,
// and an enabled overlay requires a saved polygon and its output-generation
// identity. For the shared cropper an enabled overlay always resolves: with
// its saved corners and their generation, or as kUnselected or kSwitchedOff
// with the placement a later selection is drawn with.
absl::StatusOr<std::optional<ProgramScoreboardConfig>> ResolveProgramScoreboardConfig(
    const config::ProgramConfiguration& config,
    int output_width,
    int output_height,
    ScoreboardSizes sizes = ScoreboardSizes::kAmdRenderer,
    const scoreboard::ReadingSettings* readings = nullptr,
    bool layout_capture = false);
// Reparameterize the existing homography over the fitted rectangle, preserving
// all four source corners when the generated board needs part of the output.
absl::Status FitCombinedScoreboardPlan(
    scoreboard::Plan& plan,
    scoreboard::Position position,
    double scale,
    const scoreboard::Teams& teams);
// Whether a launch draws or reads its scoreboard at corners nobody has chosen:
// the board itself is drawn (the overlay on and `rink.scoreboard.display` real
// or both) or a reading layout is in use, the scoreboard camera is off and the
// polygon the layers resolve to is null. Only a runner with the selector can
// play that launch. A launch that draws no board and reads none answers no
// whatever its corners: Hide scoreboard without a layout, and reading settings
// that do not resolve, which no runner plays.
absl::StatusOr<bool> ProgramScoreboardUnselected(const config::ProgramConfiguration& config);
absl::StatusOr<scoreboard::Plan> PrepareProgramScoreboard(
    const ProgramScoreboardConfig& config,
    const std::string& generation,
    int source_width,
    int source_height,
    int output_width,
    int output_height);
} // namespace hm::program
