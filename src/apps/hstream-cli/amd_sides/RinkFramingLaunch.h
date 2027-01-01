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
//
// One map that cannot be used is seen: the map of a game whose alignment the launch itself makes again
// (unit 30b, RinkFramingOverANewAlignment) or frames again (unit 30g, RinkFramingOverAViewFramedAgain).
// docs/gpu-backend-one-application-plan.md, units 31b, 30b and 30g.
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

// Why a resolved Program launch that the start-up sees make its alignment is not opened for its rink
// framing; nothing where it frames no camera, and nothing where its framing does not resolve
// (RinkFramingNotPlayed says that). `why` is why the alignment is made (CalibrationLaunch.h, SeenCalibration).
//
// A reviewed rink map is the map of one alignment: its file names the alignment's generation and the hash of
// the project, the canvas record and the two stills it was fitted on, and its load takes it only for a game
// of that generation and that hash whose saved state says complete (stitching/PlaybackRinkMap.cpp). A
// launch that makes the alignment again leaves a game of another generation, so no load of the map succeeds
// behind its solve: not the configurator's for the launch's own graph, once the passes are done, and not
// the play tracker's. Before the solve the configurator loads the map once, before it removes or reserves
// anything of the calibration (Configurator::complete_configuration): a line whose reference is another
// time has published the game as pending by then (Configurator::reconcile_stitch_frame_time_override) and
// ends there, with the game left pending and nothing made; any other launch that passes that load ends
// behind a calibration it has made. The AMD launcher, on the graph of its that frames, calibrates such a
// game and then ends at the same load.
// "a camera framed by the rink map on a launch that makes its alignment: ..." with the game and `why`.
std::optional<std::string> RinkFramingOverANewAlignment(const ProgramLaunch& launch, const std::string& why);

// The same of a launch that frames the saved alignment again (unit 30g: a view edit). A view framed again is
// a game of another generation, another project and another canvas record, as a new alignment's is, and a
// request to frame again that a game saves leaves its state pending, of which the load takes no map. So no
// load of the map succeeds on such a launch: not the configurator's first, where the request is saved; not
// the one behind the passes; and not the play tracker's. The AMD launcher, on the graph of its that frames,
// frames the view again and then ends at its own load of the map (AmdPipelineApp.cpp, Run: the calibration,
// then "Rink-aware framing cannot start: ..."). `why` is why the start-up sees the view framed again.
// "a camera framed by the rink map on a launch that frames its alignment again: ..." with the game and `why`.
std::optional<std::string> RinkFramingOverAViewFramedAgain(const ProgramLaunch& launch, const std::string& why);

} // namespace hm::application::amd
