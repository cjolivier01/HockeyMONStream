#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/status.h"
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
// stitched output's own coordinates. A launch that makes neither again must
// therefore stitch the output they were saved for, and one that asks for
// another rotation is refused, with both angles and the ways out. Saving the
// rotation in the desktop is one of them only where the launch's angle is not
// already the game's saved setting: Save Preset drops the mask when the
// setting changes, and finds no change otherwise. A game that names no output
// is left to the checks each frame makes: after that Save Preset the next
// Play makes the mask for the new output.
absl::Status ValidateSavedOutputRotation(const YAML::Node& saved_game, double rotation);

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

// After a calibration of `owner` published a rink mask for `rotation`: writes
// the record above where the NVIDIA launcher would otherwise make that mask
// again. The record is written only when the game's saved mask is of that
// rotation. Ahead of the mask it would make that launcher keep a mask of
// another rotation. For an angle NVIDIA cannot name (`NvidiaNamesRotation`)
// no record is written and the one the game has is removed, whatever it
// says: that launcher must not keep a mask it cannot load, nor this mask at
// a launch of an older record's angle. That buys no NVIDIA launch that
// plays. NVIDIA plays no such angle, with its own game either: its launch at
// the angle makes the mask three times and gives up. Without a record that
// launch drops this mask first, and an unrotated NVIDIA launch on a game
// whose own setting is unrotated, which makes its own mask and plays where
// the record of the angle is written, fails in the mask's publication until
// the game is cleaned (docs/amd-gpu.md, "Saved post-stitch rotation").
// This is a second write, after the mask's own publication. A launch stopped
// between the two leaves the mask with the old record or none. An NVIDIA
// launch at the mask's rotation then makes the mask again. One at the old
// record's angle, or an unrotated one where there is no record and the game's
// own setting is unrotated, finds nothing stale and fails in the mask's
// publication (docs/amd-gpu.md, "Saved post-stitch rotation"). AMD does not
// repair it later, because a launch that makes no mask writes no record.
absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation);

} // namespace hm::program
