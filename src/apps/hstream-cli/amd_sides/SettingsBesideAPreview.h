#pragma once

#include <optional>
#include <set>
#include <string>

#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up refuses, on a line that has the render sink, of the four settings a line without it
// plays since unit 31b. Nothing here writes anything, takes a lock or starts a program.
//
// The four are the game's rink map on the archives of a launch (ArchiveRinkMap.h), a camera framed by the
// rink map (RinkFramingLaunch.h), a detector that passes frames by (DetectorInterval.h) and an archive whose
// bitrate the AMD launcher's own key decides (ArchiveBitrate.h). Each was opened for launches of a line
// without the render sink, and no launch of the one application has played one of them beside a preview. By
// the start-up's rule a line is opened only for what a launch for real has shown, so on a line with the
// render sink each is refused by its name, until a unit plays it there. The AMD launcher's shared graph
// refuses none of them for its render sink: that is read from its code (AmdPipelineApp.cpp, whose map is
// loaded where the launch encodes and whose admission asks nothing of its sinks), not from a launch.
//
// What each refusal is of:
// - a camera framed by the rink map: the launcher's resolver of the play tracker's four settings says that
//   the launch frames (program/ProgramRinkFraming.h);
// - a detector that passes frames by: `pipeline.primary-gie.interval` is not 0, read as the launcher's
//   admission reads it (program/AmdProgramAdmission.cpp);
// - the rink map on an archive: `output.rink-map` is on and the line writes an archive. A line that writes
//   none has nothing to draw the map on, and is passed over;
// - the launcher's bitrate key: the launcher's resolver says that the key decides the bitrate of the Program
//   archive or of the 4K copy of the line (ArchiveBitrate.h). A key that decides nothing changes nothing, and
//   is passed over.
// docs/gpu-backend-one-application-plan.md, unit 31b.
namespace hm::application::amd {

// Why a resolved Program launch whose line has the render sink is not played for one of the four, as the
// words of a refusal: "a preview beside WHAT (KEY with the render sink)". Nothing where the launch asks for
// none of them. `sinks` are the line's, by the names its option takes. It is asked after the readings that
// say what the AMD launcher refuses of the same launch (ProgramLaunchNotPlayed, ProgramArchivesNotWritten);
// what the launcher's resolvers refuse is said here in their words all the same, and a setting that does not
// convert as "a Program launch whose settings do not read: ...".
std::optional<std::string> SettingsNotPlayedBesideAPreview(
    const ProgramLaunch& launch,
    const std::set<std::string>& sinks);

} // namespace hm::application::amd
