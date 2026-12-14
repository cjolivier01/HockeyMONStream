#pragma once

#include <string>

#include "absl/status/status.h"
#include "cupano/pano/controlMasks.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"

// The live stitcher's control masks without a decode of the published files,
// for the load that follows an in-process render. Both GPU backends' stitcher
// stages load through LoadControlMasks.
namespace hm::stitching {

// Fills `masks` from a render's images as hm::pano::ControlMasks::load fills
// them from the files that render wrote: the four maps, the two positions
// moved so that the smaller of each coordinate is zero, and the seam as 1
// where camera 0 is used and 0 where camera 1 is. False, with `masks` empty,
// for images load() would not have taken either: maps that are not CV_16UC1
// of their rectangle's size, a canvas wider than a positive
// `max_output_width`, labels that are not the canvas's size, hold a value
// other than 0 and 255, or name one camera only.
bool FillControlMasks(const PanoramaRendered& rendered, int max_output_width, hm::pano::ControlMasks* masks);

// The control masks of a generation locked with
// lock_stitching_artifacts_for_stitcher. When the lock handed over the
// renderer's images they fill `masks` and are released; otherwise hm-cupano
// decodes the load snapshot's files, or those of `game_directory` when the lock
// made no snapshot. NotFound when the masks could not be made, which a caller
// answers as it answers a failed ControlMasks::load. One call gets the images:
// a second one under the same lock has neither them nor a snapshot of the
// files, and is refused with FailedPrecondition, `masks` untouched.
//
// HM_STITCH_VERIFY_HANDOFF=1 in the environment is the diagnostic cross-check
// of the first case: the published files of `game_directory` are decoded as
// well, under the artifact lock the caller still holds, and DataLoss is
// returned unless they give the same maps, seam and positions. `cross_checked`
// receives whether that comparison was made, whatever it found, so that a
// caller's log can say which loads were compared with the files. The switch
// is 0 or 1: a load that was handed the images refuses any other value with
// InvalidArgument and leaves the images where they are.
absl::Status LoadControlMasks(
    LockedStitchingArtifacts* artifacts,
    const std::string& game_directory,
    int max_output_width,
    hm::pano::ControlMasks* masks,
    bool* cross_checked = nullptr);

} // namespace hm::stitching
