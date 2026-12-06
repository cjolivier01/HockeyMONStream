#pragma once

#include <optional>
#include <string>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// Which rink-aware adjustments the Program camera makes over its native
// trajectory. At least one is on.
struct ProgramRinkFraming {
  bool anticipate, frame_goals, adaptive_zoom;
};

// Whether a Program run frames by the game's reviewed rink map, and how, from
// the play tracker's four private settings under
// `pipeline.ds-playtracker.private-properties`: `rink-camera-enable`,
// `rink-camera-anticipate`, `rink-camera-frame-goals` and
// `rink-camera-adaptive-zoom`. The baseline holds all four, and all four are
// required and checked whether or not framing is on. The NVIDIA configurator
// reads the same four, with defaults of its own and the adjustments only
// when framing is on. A run that enables framing and selects no adjustment
// is refused in that configurator's words.
//
// Each is 0, 1, false or true: the spellings the play tracker itself takes.
// The settings are read under their names with dashes. The same names with
// underscores are refused, because the play tracker would take them and this
// reader would not have seen them. Any other name that begins `rink-camera-`
// is refused, as the play tracker refuses it, except
// `rink-camera-game-directory`: a run that frames gives the play tracker the
// game's directory itself, whatever a configuration holds.
//
// The names are looked for among the keys of three maps: the element's own,
// `pipeline.ds-playtracker`, its typed `properties` and its
// `private-properties`. A name of the group in the first two is refused:
// nothing would read it there. Each of the three must be a map where it is
// there, as the NVIDIA application requires of the two groups. A name
// written deeper, or anywhere else, is not looked for.
absl::StatusOr<std::optional<ProgramRinkFraming>> ResolveProgramRinkFraming(const config::ProgramConfiguration& config);

// The play tracker's private settings for a run that frames by the map of
// the game in `game`, as `;key=value` entries. The directory cannot hold a
// ';', an '=' or a NUL, which that text cannot carry.
absl::StatusOr<std::string> RinkFramingProperties(const ProgramRinkFraming& framing, const std::string& game);
} // namespace hm::program
