#pragma once

#include "absl/status/status.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"

// A detector that passes frames by, in the one application for AMD.
//
// The detector a launch is given is the AMD launcher's shared graph's (gst-hminfer): it reads a frame and
// then passes by as many as its inference file's `interval` says, and the tracker (gst-hmtracker) carries
// its tracks over the frames passed by. The launch's own number is the section's,
// `pipeline.primary-gie.interval`: both programs put it in the inference file's place before the detector
// is made (DetectorRequest.h, ReadDetectorInference; program/StreamingProgram.cpp for the launcher), and the
// launcher bounds it before it plays: an interval that is negative, one that is the tracker's lost-frame
// budget or more (`runtime.amd.tracker.keep_lost_frames`), and one beside two-tile inference are refused
// (program/AmdProgramAdmission.cpp). The start-up asks that admission before the game is claimed
// (ProgramLaunch.h), in the launcher's words, so nothing of the section's interval is refused here.
//
// What is refused here is an interval that only the inference file names, where the section names none. The
// structural file the application's launches read names the section's (`interval: 0`), and its start-up
// admits no other, so no launch of the application reaches a file's own interval; the launcher's on a file
// of its own can, its bound being of the section's key alone. The step refuses one that is not 0 by the file's name.
// docs/gpu-backend-one-application-plan.md, unit 31b.
namespace hm::application::amd::models {

// The detector's interval is its section's (model preparation's step 5, ModelSteps.h). Nothing is refused
// of a request whose section names an interval. Where the section names none, the inference file is read:
// an interval of its own that is not 0 is refused by name, in the name of hm::application::PrepareModels;
// one that is no whole number, and a file that does not read, are invalid arguments.
absl::Status IntervalIsTheSections(const DetectorRequest& request);

} // namespace hm::application::amd::models
