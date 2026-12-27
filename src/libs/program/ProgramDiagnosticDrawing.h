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
// Both canonical switches are required. The mapped value is on when either
// is on. It has the layer of the highest canonical switch that is on, or of
// the highest one when neither is; the baseline's count as the lowest layer.
// The element's own key stands in place of the mapped value where the
// user's, the game's or the launch's layer wrote it, at the mapped value's
// layer or a higher one. A key that only the structural file wrote stands
// where it has a value and both canonical switches are the baseline's. Where
// the key stands against the higher of the two canonical layers, the mapping
// reads neither switch, as the NVIDIA mapping does not.
//
// A canonical switch is one of YAML's words for a boolean, as the NVIDIA
// mapping reads it: `1` is not one. The element's own key is a number to the
// element. This reader takes `0`, `1` and YAML's words for a boolean there,
// and refuses the rest by name, where the element would read another number
// as on and other text as off. The words are there because the desktop
// writes them: its Program player boxes checkbox saves
// `plot-player-tracking: true` into the game beside the canonical switch.
// The NVIDIA application reads `0`, `1` and the words for these three
// switches, its fields being booleans, and hands the element 1 or 0; for
// every other value it prints an error and keeps the switch. See
// docs/amd-gpu.md.
//
// The element reads its private properties after its own key, so the same
// name under the element's `private-properties` wins, whichever layer wrote
// it. It takes the same values there, by the same rule. The name written
// there under both of its spellings, with dashes and with underscores, is
// refused.
//
// Three more places are refused by name. The name under the element's typed
// `properties` is no property of the element. The element's own key spelled
// with underscores is one this reader would not have seen. A `properties` or
// `private-properties` that is written and is no map is refused, as the
// NVIDIA application refuses it.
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
