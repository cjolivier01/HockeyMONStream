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
// again, as the NVIDIA launcher does. A launch that would have played the
// saved mask takes the calibration's way in for it, and the output is dropped
// there (below), once the launch has reserved the calibration and nothing of
// its own can turn it down any more. This is what such a launch needs of the
// game before that, read from the launch's reading. It writes nothing.
//
// The angle must be one NVIDIA names (`ValidateMaskRotation`). And the game
// must record a completed calibration and its owner: the calibration keeps the
// alignment of such a calibration alone and then makes only the mask. Any
// other game it would solve again, so that game is refused with both angles
// and the ways out. OK where the game names no output, or one of this
// rotation: there is no mask to make again.
absl::Status ValidateMaskOfAnotherRotation(const YAML::Node& saved_game, double rotation);

// The first half of making the mask again: it drops what belongs to the saved
// output from the game, by the edit the desktop's Save Preset makes when a
// saved rotation changes (`stitching::invalidate_rotation_dependent_artifacts`:
// the output's name, the mask's description and the scoreboard corners), marks
// the mask pending and removes the mask's files, under the artifact and
// settings locks. The alignment stays, and so does the saved rotation: a
// launch's angle is not saved. The calibration's mask pass is the second half.
//
// The same edit writes the NVIDIA launcher's record (see below) of the mask
// that is about to be made, as that launcher does when it drops a mask. A
// launch stopped before the mask is published leaves no mask and that record;
// stopped after it, the mask and its record. A rotation NVIDIA cannot name is
// refused before anything is dropped (`ValidateMaskRotation`).
//
// Which games. `reserved_owner` is the calibration the launch has reserved,
// complete or pending: its passes replace the output in any case, and a mask
// pass that replaced it would leave the new mask beside the old record. A game
// whose calibration is another one, or in another state, is not this launch's
// to drop. One state is left to the passes, and false is returned for it: a
// saved view edit that is still pending. Its first pass carries the edit out
// from the game as the edit found it, and the edit's commit drops the output
// itself. The record of that mask is `RecordMaskRotation`'s.
absl::StatusOr<bool> DropOutputOfAnotherRotation(
    const std::filesystem::path& game,
    YAML::Node& saved_game,
    double rotation,
    const std::string& reserved_owner);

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

// A rink mask is made only for a rotation NVIDIA names. No NVIDIA frame
// names the output of another angle. With a mask of a selected time, the
// baseline's, the NVIDIA application plays no other angle with any game, its
// own included: its launch at one makes the mask three times and ends without
// a frame. With a first-frame mask it plays the output of the six-digit
// angle. Either way a mask made for the other angle is a mask no NVIDIA
// launch plays. So wherever a mask is about to be made for another angle the
// launch is refused, with the angle NVIDIA would be given in its place. A
// launch that makes no mask, Stitched playback without an ice mask, plays at
// any angle.
absl::Status ValidateMaskRotation(double rotation);

// For a calibration of `owner` that makes a rink mask for `rotation`: writes
// the record above where the NVIDIA launcher would otherwise make that mask
// again. Nothing is written beside a mask of another rotation, which that
// launcher would then keep at a launch of the record's angle, nor beside a
// saved output whose name does not read, whose mask may be one. Refuses a
// rotation NVIDIA cannot name.
//
// A calibration calls it before each of its passes and after them. Before the
// first, as the NVIDIA launcher writes its record when it commits to a mask:
// the game then names no output (a fresh game, a cleanup, the drop above, the
// desktop's Save Preset) or one of this rotation, and a launch stopped later
// leaves the record with no mask yet, or the mask and its record. Every later
// call writes nothing unless the first found the output of another rotation.
// That is a saved view edit, whose passes replace the output themselves. Its
// alignment pass commits the edit and leaves no output named, so the call
// before a mask pass of its own writes the record ahead of that mask. Where
// the pass that commits the edit also makes the mask, an automatic one, the
// record is the call's after the passes, and there a launch stopped between
// the mask's publication and the call leaves the new mask beside the old
// record, or beside none. One other state gets there, behind a damaged file:
// a calibration pending for its mask alone whose saved output's name does not
// read, launched with an automatic mask.
absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation);

// A rotation asked of a running game is authorized in the game's settings by
// the desktop, which retires the scoreboard corners of the output it leaves. A
// desktop that ended before that rotation's mask was published left the
// authorization and the retired corners behind. A launch puts the corners back
// and removes the authorization, as the NVIDIA launcher does when it loads the
// game: `stitching::reconcile_inactive_live_stitched_output_authorization`,
// which leaves an authorization alone while the process that wrote it runs.
// The caller holds the game's claim. Returns whether the game was changed, and
// then the launch reads it again.
absl::StatusOr<bool> ReconcileAbandonedLiveRotation(const std::filesystem::path& game, const YAML::Node& saved_game);

} // namespace hm::program
