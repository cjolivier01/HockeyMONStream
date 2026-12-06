#pragma once

#include <string>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// The diagnostic drawing a launch asks of the shared cropper and play
// tracker: the three switches the NVIDIA application gives those elements.
struct ProgramDiagnosticDrawing {
  // The cropper's `plot-player-tracking`. The cropper draws the tracked
  // players' boxes on the Program picture.
  bool player_tracking = false;
  // The play tracker's `draw`. The play tracker attaches its own drawing to
  // each frame.
  bool tracker_draw = false;
  // The cropper's `plot-play-tracking`. The cropper reads it for the window
  // its `show` switch opens, and for nothing else.
  bool play_tracking = false;
};

// Resolves the three switches.
//
// Each is its element's own key: `pipeline.hmplaycropper.plot-player-tracking`,
// `pipeline.ds-playtracker.draw` and `pipeline.hmplaycropper.plot-play-tracking`.
// Two canonical switches map onto each, by the rule of the NVIDIA
// configurator's mapping: `plot.debug_play_tracker` or
// `plot.plot_individual_player_tracking` onto the first, and
// `plot.debug_play_tracker` or `plot.plot_moving_boxes` onto the other two.
// The mapped value is on when either canonical switch is on. It has the layer
// of the highest canonical switch that is on, or of the highest one when
// neither is. The element's own key wins from that layer or a higher one.
// A canonical switch is required, and is a boolean; 0 and 1 are taken too.
//
// The element reads its private properties after its own key, so the same
// name under the element's `private-properties` wins, whichever layer wrote
// it. It is 0 or 1 there, the two values this reader and the element read
// alike, and anything else is refused. So is the name written there under
// both of its spellings, with dashes and with underscores.
//
// Two places are refused by name. The name under the element's typed
// `properties` is no property of the element. The element's own key spelled
// with underscores is one this reader would not have seen.
absl::StatusOr<ProgramDiagnosticDrawing> ResolveProgramDiagnosticDrawing(const config::ProgramConfiguration& config);

// What a run appends to the two elements' private properties for a drawing,
// as `;key=value` entries: nothing for a switch that is off. The play tracker
// colours the tracked players when the cropper draws their boxes, as the
// NVIDIA application has it colour them for that cropper.
struct DiagnosticDrawingProperties {
  std::string play_tracker, cropper;
};
DiagnosticDrawingProperties DrawingProperties(const ProgramDiagnosticDrawing& drawing);
} // namespace hm::program
