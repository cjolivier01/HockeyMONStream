#pragma once

#include <utility>

#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"

namespace hm::draw_display {
// Fit the real inset in Both mode. Pass its aspect-adjusted dimensions.
// Reserve room for every penalty line before the first reading so changes in
// the observed fields never resize the camera picture. {0, 0} means no fit.
std::pair<int, int> FitScorebugInset(
    int width,
    int height,
    scoreboard::Position position,
    double scale,
    int real_width,
    int real_height);

// Append a broadcast scoreboard to an owned Program output's draw list.
// The real inset, if present, occupies its usual anchored top rectangle.
// An empty observation draws nothing. No room for both graphics is an error.
bool AppendScorebug(
    analytics::CommandList* commands,
    const scoreboard::Observation& observation,
    int width,
    int height,
    scoreboard::Position position,
    double scale,
    int real_width,
    int real_height);
} // namespace hm::draw_display
