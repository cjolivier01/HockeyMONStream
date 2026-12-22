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
// another rotation is refused, with both angles. A game that names no output
// is left to the checks each frame makes: the desktop's Save Preset drops the
// output's name with the mask when a saved rotation changes, and the next
// Play then makes the mask for the new one.
absl::Status ValidateSavedOutputRotation(const YAML::Node& saved_game, double rotation);

// The NVIDIA launcher keeps the rotation its rotation-dependent rink state was
// made for in `stitching.generated_field_mask_post_stitch_rotate_degrees`. At
// each launch it compares its rotation with that; where they differ it drops
// the rink mask and the scoreboard corners and makes the mask again. This is
// that comparison: whether a launch of the NVIDIA application at `rotation`
// would take this saved game's mask for stale.
bool MaskRotationRecordIsStale(const YAML::Node& saved_game, double rotation);

// After a calibration of `owner` published a rink mask for `rotation`: writes
// the record above where the NVIDIA launcher would otherwise make that mask
// again. The record is written only when the game's saved mask is of that
// rotation. Ahead of the mask it would make that launcher keep a mask of
// another rotation.
absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation);

} // namespace hm::program
