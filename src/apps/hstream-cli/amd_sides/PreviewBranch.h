#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

// Program's preview as a branch of an instance's sinks (ArchiveSinks.h).
//
// The render sink's branch is Program's preview, in every launch that enables a render sink. The sinks' bin
// makes the branch around the channel's element (PreviewChannel.h) and treats its output as it treats an
// archive's: opened with the instance's other outputs at the run's first Program picture, its stream's end
// kept back until the output has drawn what it was given, paused with the process, given up when the bin
// goes down. What stands behind the branch is one of the AMD launcher's outputs, as behind every channel
// (PreviewOutputs.h): it keeps the run's pace where the launch asks for normal speed, and plays one
// camera's recorded track where the instance has sound. While it stands it is lent to the branch's
// channel, which gives it what the channel was asked for meanwhile: whether it is shown, the layers, the
// mute. The channel also pauses it where the pipeline waits in PAUSED, so the process's pause, which the
// bin asks of its outputs, goes to this one through its channel (PreviewChannel.h). So does a seek.
//
// Its failure is the run's: the branch carries the pace and the sound, and its name has nothing of a
// preview's own in it, so the application stops a run whose Program preview fails, as the AMD launcher does.
//
// On a launch that only stitches the render sink's branch is the stitched monitor (StitchedMonitor.h, unit
// 29b): the same branch around the element of the preview's `stitched` channel, with the launcher's stitched
// monitor behind it, and everything said here of Program's preview as an output of the bin is said of it.
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
namespace hm::application::amd {

// What the launch's preview gives Program's output when it opens: asked at the run's first Program
// picture, by when the launch's windows and its display stand.
struct ProgramPreview {
  PreviewLaunch launch;
  // The window the output draws into: the `program` channel's, or the launch's own; 0 for a window of the
  // sink's own and where the launch draws into no window.
  uintptr_t window = 0;
  // The display a launch that draws into no window draws with; null where the sink opens its own.
  GstContext* display = nullptr;
  // The desktop's rink map, where the launch draws one.
  std::optional<PreviewRinkMap> rink_map;
};

// The application's own (Preview.cpp): what its preview gives Program's output, and the element of the
// preview's `program` channel under the name its branch has, a floating reference. Both are asked through
// the launch's sinks (ArchiveLaunch.h), where a test hands its own.
absl::StatusOr<ProgramPreview> ProgramPreviewOfTheRun();
GstElement* ProgramPreviewChannelOfTheRun(const char* name);

// One output of the sinks' bin made of Program's preview output. It is lent to `channel` from here until
// it goes: what its window had drawn then stays with the channel. Finish returns once the output has
// drawn what it was given, or with why it did not.
//
// A seek reaches the output through its channel, as the process's pause does: the bin's word that a seek
// begins goes to the channel, which begins it for the output and for itself (BeginPreviewChannelSeek), and
// at the first picture of the place the seek came to the output is given that place's first pair's time,
// which `first_pair` answers: the time of the first pair of the run of pairs that plays, or nothing while
// it is not known. A branch that is given none has no place to tell its output.
std::unique_ptr<ArchiveOutput> ProgramPreviewBranch(
    GstElement* channel,
    std::unique_ptr<PreviewOutput> output,
    std::function<std::optional<GstClockTime>()> first_pair = {});

// What an output of the branch is opened with for the pictures it takes: each is said to the channel,
// which keeps the selection's count by it, and to the bin, which counts a pair by it.
PreviewPictureTaken TakenByBoth(GstElement* channel, ArchivePictureTaken bin);

} // namespace hm::application::amd
