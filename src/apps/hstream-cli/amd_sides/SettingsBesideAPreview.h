#pragma once

#include <optional>
#include <set>
#include <string>

#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up refuses, on a line that has the render sink and the sink that discards, of two of the
// four settings a line without the render sink plays since unit 31b. Nothing here writes anything, takes a
// lock or starts a program.
//
// The four are the game's rink map on the archives of a launch (ArchiveRinkMap.h), a camera framed by the
// rink map (RinkFramingLaunch.h), a detector that passes frames by (DetectorInterval.h) and an archive whose
// bitrate the AMD launcher's own key decides (ArchiveBitrate.h). A preview that stands alone or beside
// archives plays each as a line without it does: launches of the one application have played them there
// (unit 31e), and nothing is refused of such a line here. What the launcher's resolvers refuse of the four is
// said before this is asked: of a framed camera, of an interval and of the rink map's settings for every line
// (ProgramLaunchNotPlayed), and of the key for a line with archives (ProgramArchivesNotWritten).
//
// By the start-up's rule a line is opened only for what a launch for real has shown, and no launch of the
// one application has played a framed camera or a detector's interval beside a preview and the sink that
// discards (`RENDER,FAKE`): the desktop names that sink only where it names no other, and the AMD launcher
// plays the line. On such a line each of the two is refused by its name:
// - a camera framed by the rink map: the launcher's resolver of the play tracker's four settings says that
//   the launch frames (program/ProgramRinkFraming.h);
// - a detector that passes frames by: `pipeline.primary-gie.interval` is not 0, read as the launcher's
//   admission reads it (program/AmdProgramAdmission.cpp).
// The other two need an archive, which that line has not: a line that writes none has nothing to draw the map
// on, and a key that decides no archive's bitrate changes nothing.
// docs/gpu-backend-one-application-plan.md, units 31b and 31e.
namespace hm::application::amd {

// Why a resolved Program launch whose line has `sinks`, by the names its option takes, is not played for one
// of the two, as the words of a refusal: "a preview and the sink that discards beside WHAT (KEY with RENDER
// and FAKE)". Nothing where the line's sinks are not the render sink and the sink that discards alone, and
// nothing where the launch asks for neither. It is asked after the readings that say what the AMD launcher
// refuses of the same launch; what the launcher's resolver of the play tracker's settings refuses is said
// here in its words all the same, and a setting that does not convert as "a Program launch whose settings do
// not read: ...".
std::optional<std::string> SettingsNotPlayedBesideAPreview(
    const ProgramLaunch& launch,
    const std::set<std::string>& sinks);

} // namespace hm::application::amd
