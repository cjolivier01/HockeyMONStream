#pragma once

#include <optional>
#include <string>

#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up reads of a Program launch whose camera is framed by the game's reviewed rink map,
// before the application claims its game. Nothing here writes anything, takes a lock or starts a program.
//
// Framing itself needs no AMD side: the shared play tracker frames, from its four private settings
// (`pipeline.ds-playtracker.private-properties.rink-camera-enable` and the three adjustments), and the
// application's configurator gives it the game's directory and checks the game's map once the game is
// claimed, as on NVIDIA. What the start-up adds is what the AMD launcher refuses before it plays, in the
// launcher's words, so that such a launch ends before the claim:
//
// - what the launcher's resolver of the four settings refuses (program/ProgramRinkFraming.h), which the
//   launcher asks of every launch of its shared graph, framed or not: framing with no adjustment, a name
//   that begins `rink-camera-` and is no setting, one written outside `private-properties` or with
//   underscores, a group that is no map, and a setting that is none of 0, 1, false and true;
// - for a launch that frames, a game that has no saved rink map: the map's file is read as the map's load
//   reads it first (stitching/PlaybackRinkMap.cpp: one bounded read of a regular file), with no lock, and a
//   game without one is refused in the words the launcher ends such a launch with.
//
// A map that is there and cannot be used (one of an older calibration, a partial one) is not seen here: the
// load that tells takes the calibration's and the configuration's locks and runs Hugin's tool, and neither
// the launcher nor NVIDIA's application asks it before the game is claimed. The application's configurator
// refuses such a launch after the claim, in the same words.
// docs/gpu-backend-one-application-plan.md, unit 31b.
namespace hm::application::amd {

// The words the AMD launcher and the application's configurator end a framed launch with whose game's map
// cannot be used, around the load's own reason; and the load's reason for a game that has no map's file.
inline constexpr char kFramingCannotStart[] = "Rink-aware framing cannot start: ";
inline constexpr char kFramingReviewTheMap[] =
    ". Open Rink map and goals to review and save the map, or turn off rink-aware framing.";
inline constexpr char kNoSavedRinkMap[] = "Save a reviewed rink map before using rink-aware framing or the mini-map";

// Why a resolved Program launch is not played for its rink framing; nothing where it is played, framed or
// not. "a Program launch the AMD launcher refuses: ..." with the resolver's words, or with the launcher's
// sentence for a game whose map cannot be used where the launch frames and the game has no map's file.
std::optional<std::string> RinkFramingNotPlayed(const ProgramLaunch& launch);

} // namespace hm::application::amd
