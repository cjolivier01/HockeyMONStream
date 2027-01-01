#pragma once

#include <functional>
#include <optional>
#include <string>

#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// Stitched playback under a window, at the start of a launch of the one application on AMD: what the
// start-up refuses by name of a launch that only stitches and has a render sink, before the game is claimed.
// What it opens is said where it reads a playback's line (Startup.cpp, item 10):
//
//   hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=RENDER[,FAKE]
//       --stitching-calibration-only
//       [--ui-preview-windows=stitched:W[,source0:W][,source1:W] --ui-preview-active=CHANNEL|none
//        | --render-window-id=W]
//       [--render-realtime] [--start-time=S] [-t=L | --clip-end-time=E]
//
// The render sink of such a launch is the stitched monitor (StitchedMonitor.h), which under the desktop's
// channels is the launch's `stitched`.
//
// Refused by name, each before anything of the game is read:
//
//   the stitching benchmark with the render sink (`--benchmark-stitching-only`): the benchmark's stage hands
//   its sinks the panorama too, and plays into the sink that discards alone, so no monitor is ever asked
//   for on it;
//
//   an archive beside the window: the AMD launcher's parser turns such a line down as well;
//
//   a window for Program among the desktop's (`--ui-preview-windows` names `program`): the launch has no
//   Program. The AMD launcher plays a line that names one beside Stitched's and has no such channel, and
//   its parser turns down a line that names one alone;
//
//   a managed run (HSTREAM_JOB_MANIFEST names its manifest): the line writes no archive and records
//   nothing, so a run of it has nothing to publish.
//
// docs/gpu-backend-one-application-plan.md, unit 29b.
namespace hm::application::amd {

// What a playback's line says that a stitched playback under a window may not hold, or nothing: for a line
// that is none (it names neither the stage's flag nor the benchmark's, or no render sink among its sinks),
// and for one that holds none of the four. `argc`, `argv`: a line whose every word is a playback's option or
// its value in a form both option tables read alike (the start-up's IsAPlaybackLine), read here by its
// words: the launcher's parser turns some of these lines down, and its reading of them is then not there to
// ask. `variable`: the environment; none: the process's.
//
// Asked before the launcher's reading of the line is looked at and before the environment's own test, so
// that each of the four is refused by its name and not as a launch nobody plays.
std::optional<std::string> StitchedPreviewLineRefused(
    int argc,
    char* argv[],
    const std::function<const char*(const char*)>& variable = {});

// What the resolved settings of a stitched playback under a window name that its monitor does by another
// rule, or nothing: the render sink's own section, by the rule of Program's preview (ProgramPreviewNotShown:
// a size, a clock and a lateness a layer names there), in this line's words where the settings do not read.
std::optional<std::string> StitchedPreviewNotShown(const ProgramLaunch& launch);

} // namespace hm::application::amd
