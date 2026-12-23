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
// stopped after it, the mask and its record. A rotation NVIDIA cannot name is
// refused before anything is dropped (`ValidateMaskRotation`).
//
// Which games. Before a launch has reserved a calibration (`reserved_owner`
// empty) only a game that records a completed calibration and its owner: the
// mask pass keeps the alignment of such a calibration alone, and any other
// game is refused by name. With the owner of the calibration the launch has
// reserved, a pending one too: its passes replace the output in any case, and
// a mask pass that replaced it would leave the new mask beside the old
// record. One state is left to the passes, and false is returned for it: a
// saved view edit that is still pending. Its first pass carries the edit out
// from the game as the edit found it, and the edit's commit drops the output
// itself. The record of that mask is `RecordMaskRotation`'s after the passes.
absl::StatusOr<bool> DropOutputOfAnotherRotation(
    const std::filesystem::path& game,
    YAML::Node& saved_game,
    double rotation,
    const std::string& reserved_owner = {});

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

// For a calibration of `owner` that makes a rink mask for `rotation`: writes
// the record above where the NVIDIA launcher would otherwise make that mask
// again. Nothing is written beside a mask of another rotation, which that
// launcher would then keep at a launch of the record's angle. Refuses a
// rotation NVIDIA cannot name.
//
// A calibration calls it twice. Before its first pass, as the NVIDIA launcher
// writes its record when it commits to a mask: the game then names no output
// (a fresh game, a cleanup, the drop above, the desktop's Save Preset) or one
// of this rotation, and a launch stopped later leaves the record with no mask
// yet, or the mask and its record. And after its passes, where it writes
// nothing unless the first call found the output of another rotation: that is
// a saved view edit, whose passes replace the output themselves. There alone a
// launch stopped between the mask's publication and the second call leaves
// the new mask beside the old record.
absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation);

} // namespace hm::program
