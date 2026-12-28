#pragma once

#include <filesystem>
#include <optional>

#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::stitching {

// `configured` with each per-source record under the name `recorded` knows
// that source by, where the two selections name the same two recordings by
// other names and the game itself says which is which. A calibration's record
// of what its canvas was made from names a source by the path of its recording
// in the game the calibration was made in. A game that is staged under names
// of its own holds a link for each recording and lists it in its inventory as
// an input reference (game_storage::RegisterInput); that link leads to the
// recording itself. A configured source corresponds to a recorded name when it
// is such a link and the recorded name leads to the same recording: an
// absolute name as that file, a relative one read in a directory above the
// recording, the same directory for every relative name. That directory is
// the game the calibration was made in or a copy of it, where the name is the
// recording's own path or that of a link the game keeps to it. Then each
// configured record is the recorded record of its own source, and the caller
// compares them as it compares two selections under the same names. Nothing
// is returned, and the selections stay as different as their names, when the
// game itself has every recorded name (the record is then this game's own,
// compared by name, and its names are never looked for above a recording),
// when a configured source is not such a link (one the inventory does not
// list, one below a directory that is itself a link, one whose recording is
// missing), when the recorded names do not lead to the recordings, when they
// lead to them from two different directories only or both ways round, or
// when the two sources are one file. The links are followed for which file a
// name is: no recording is opened, and nothing here admits one.
std::optional<StitchCameraSelection> stitch_cameras_under_recorded_names(
    const std::filesystem::path& game,
    const StitchCameraSelection& recorded,
    const StitchCameraSelection& configured);

} // namespace hm::stitching
