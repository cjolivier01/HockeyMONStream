#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::program {

// The rotation, in degrees, of the stitched output a game's rink mask and
// scoreboard corners were saved for: the one `rink.stitched_output_generation`
// names. The mask's publication writes it from the frames of the run that made
// the mask, so it is the angle that run's stitcher applied, also where the
// angle came from a launch option. Empty where the game names no output or
// one in a form this cannot read.
std::optional<double> SavedOutputRotation(const YAML::Node& saved_game);

// Program reads the saved rink mask and the saved scoreboard corners in the
// stitched output's own coordinates, so a launch plays them only on the output
// they were saved for. This says whether the game names an output, and one
// rotated otherwise than by `rotation`. A game that names none has nothing to
// disagree with: its next mask pass makes the mask for the launch's output.
bool SavedOutputIsOfAnotherRotation(const YAML::Node& saved_game, double rotation);

// A launch at another rotation than the saved output's makes the rink mask
// again, as the NVIDIA launcher does. This is the first half: it drops what
// belongs to the saved output from the game, by the edit the desktop's Save
// Preset makes when a saved rotation changes
// (`stitching::invalidate_rotation_dependent_artifacts`: the output's name, the
// mask's description and the scoreboard corners), marks the mask pending and
// removes the mask's files, under the artifact and settings locks. The
// alignment stays, and so does the saved rotation: a launch's angle is not
// saved. The calibration's mask pass is the second half.
//
// The same edit writes the NVIDIA launcher's record (see below) of the mask
// that is about to be made, as that launcher does when it drops a mask. A
// launch stopped before the mask is published leaves no mask and that record;
// stopped after it, the mask and its record. The record is never an older
// mask's beside the new one. A rotation NVIDIA cannot name is refused before
// anything is dropped (`ValidateMaskRotation`).
absl::StatusOr<bool> DropOutputOfAnotherRotation(
    const std::filesystem::path& game,
    YAML::Node& saved_game,
    double rotation);

// The NVIDIA launcher keeps the rotation its rotation-dependent rink state was
// made for in `stitching.generated_field_mask_post_stitch_rotate_degrees`. At
// each launch it compares its rotation with that; where they differ it drops
// the rink mask and the scoreboard corners and makes the mask again. This is
// that comparison: whether a launch of the NVIDIA application at `rotation`
// would take this saved game's mask for stale.
bool MaskRotationRecordIsStale(const YAML::Node& saved_game, double rotation);

// The NVIDIA application gives its stitcher the angle as a `float` printed by
// a stream, six significant digits, so its frames name the output turned by
// that text. Whether that is `rotation` itself: for another angle NVIDIA
// cannot name the output AMD stitches, nor load a mask made for it.
bool NvidiaNamesRotation(double rotation);

// A rink mask is made only for a rotation NVIDIA names. The NVIDIA
// application plays no other angle with any game, its own included: its
// launch at one makes the mask three times and ends without a frame. A mask
// made for one is a mask no NVIDIA launch plays. So wherever a mask is about
// to be made for another angle the launch is refused, with the angle NVIDIA
// would be given in its place. A launch that makes no mask, Stitched playback
// without an ice mask, plays at any angle.
absl::Status ValidateMaskRotation(double rotation);

// Before a calibration of `owner` makes a rink mask for `rotation`: writes the
// record above where the NVIDIA launcher would otherwise make that mask again,
// as that launcher writes it when it commits to a mask, before the pass. A
// launch stopped at any point then leaves the record with no mask yet, or the
// mask and its record, and never a published mask the record does not
// describe. A record ahead of its mask is harmful only beside a completed
// mask of another rotation, which that launcher would keep at a launch of the
// record's angle: nothing is written there, and no mask pass starts in that
// state (the launch has dropped that mask, or a cleanup or the desktop's Save
// Preset has). Refuses a rotation NVIDIA cannot name.
absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation);

} // namespace hm::program
