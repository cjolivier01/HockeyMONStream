#pragma once

#include <optional>

#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/scoreboard/ScoreboardTeams.h"

namespace hm::draw_display {
// Both boards share the top edge. The gap and both horizontal destinations
// use whole output pixels (also on odd-width outputs).
struct ScoreboardPair {
  int real_left, real_width, real_height;
  int graphic_left, graphic_width;
};
std::optional<ScoreboardPair> FitScoreboardPair(
    int width,
    int height,
    scoreboard::Position position,
    double scale,
    int real_width,
    int real_height,
    const scoreboard::Teams& labels);

// Append a broadcast scoreboard to an owned Program output's draw list.
// Pass the fitted real dimensions in Both mode and zeroes for the graphic alone.
// An empty observation draws nothing. No room for both graphics is an error.
bool AppendScorebug(
    analytics::CommandList* commands,
    const scoreboard::Observation& observation,
    const scoreboard::Teams& labels,
    int width,
    int height,
    scoreboard::Position position,
    double scale,
    int real_width,
    int real_height);
} // namespace hm::draw_display
