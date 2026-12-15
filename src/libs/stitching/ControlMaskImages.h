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
// other than 0 and 255, or name one camera only. False as well when a copy or
// the seam could not be allocated, on whichever thread: nothing is thrown.
bool FillControlMasks(const PanoramaRendered& rendered, int max_output_width, hm::pano::ControlMasks* masks);

// The control masks of a generation locked with
// lock_stitching_artifacts_for_stitcher. `game_directory` is the game's root.
// When the lock handed over the renderer's images they fill `masks` and are
// released; otherwise hm-cupano decodes the load snapshot's files. NotFound
// when the masks could not be made, which a caller answers as it answers a
// failed ControlMasks::load. One call gets the images: a second one under the
// same lock has neither them nor a snapshot of the files, and is refused with
// FailedPrecondition, `masks` untouched. So is a call under artifacts that
// hold neither, which that lock never returns for a generation it locked:
// nothing is loaded from `game_directory` itself.
//
// Images that cannot fill the masks (FillControlMasks returns false) do not
// end the load. The lock is given up and the generation is locked and loaded
// once more through lock_stitching_artifacts_for_stitcher, with
// `max_output_width` as for the first lock: no images are left, so that load
// reads the files. When it finds the generation and the artifact revision the
// first lock described, `artifacts` and `masks` are that load's,
// `loaded_again` is set and a notice on stderr says so; otherwise the status
// is NotFound for the images, or the second lock's or load's own, and
// `artifacts` holds no lock.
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
    bool* cross_checked = nullptr,
    bool* loaded_again = nullptr);

// The load snapshot's verify() for a stitcher stage, once LoadControlMasks has
// filled `masks` under the same lock.
//
// A load from the files does not believe one reading of a published file: a
// copy that does not have the contents the sidecar records is made a second
// time, with this host's cached pages dropped, before anything is concluded.
// A load that was handed the renderer's images reads the published contents
// once, in verify()'s hash, where metadata is untrusted. When that hash does
// not match for such a load, `masks` are emptied, the lock is given up and the
// generation is locked and loaded once more through
// lock_stitching_artifacts_for_stitcher, with `max_output_width` as for the
// first lock. No images are left to hand over, so that load reads the files,
// with the second reading they have, and ends with its own verify().
//
// The second load stands for the first only when it finds what the first lock
// described, the same generation and the same artifact revision. The first
// reading was then wrong: `artifacts` and `masks` are the second load's,
// `loaded_again` is set, a notice on stderr says so, and the status is that
// load's. Published files that did change have another revision by then, and
// the status is the first verify()'s, as it was before there was a second
// load: FailedPrecondition. The second load is a load from the files in every
// respect, so it has given such files a new generation identity by then, as
// the next load would have. A lock or a load that fails the second time
// reports its own status. `artifacts` holds no lock after a second load that
// did not complete.
//
// Where metadata is trusted verify() compares the sidecar and the bindings and
// reads no contents, so its failure is a change and is returned at once, as
// every status of a load that read the files is. Once: nothing is loaded a
// third time.
absl::Status VerifyLoadedControlMasks(
    LockedStitchingArtifacts* artifacts,
    const std::string& game_directory,
    int max_output_width,
    hm::pano::ControlMasks* masks,
    bool* loaded_again = nullptr);

} // namespace hm::stitching
