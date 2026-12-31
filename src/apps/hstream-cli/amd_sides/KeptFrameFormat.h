#pragma once

#include <filesystem>
#include <string>

#include "absl/status/statusor.h"

// The format of the frame a game's rink mask keeps, read from the frame's manifest.
//
// A rink mask of a selected time keeps the stitched frame it was made from, so that a rotation can make the
// mask again (stitching/RinkMaskInputStore.h): a bundle `_hockeymon/rink-mask-input/ID` of two files, the
// frame itself (`input.tiff`, a hundred megabytes for the reference game) and its `manifest.yaml`, less than
// a kilobyte, which says the frame's size, its format and its payload's length and checksum. The format is
// the precision of the stitch that made the frame: `half4-bits` from a ten-bit stitch, `rgba8` from an
// eight-bit one. The game's settings name the bundle by `rink.mask_frame.input_id`, and that name IS the
// SHA-256 of the manifest's text: a manifest that hashes to the name the game holds is the manifest the
// frame was published with.
//
// The configurator holds the kept frame's format to the precision a launch stitches at and makes the mask
// again where they differ (Configurator::finalize_rink_mask_input_precision), once the game is claimed. The
// start-up asks the same of every line that makes a mask of a selected time, before the claim, and cannot
// hash the frame for it on every launch. So this reads the manifest and nothing of the payload: the
// manifest's text is held to the name the game gives, and the payload to the length the manifest says, by
// one `lstat`. What that leaves unread is the payload's own checksum: a frame whose bytes changed under
// their length is found by the configurator's load, under the claim, as on every line before this was
// asked.
//
// The store is the stitching library's and the AMD launcher's too; the library has no reader of a manifest
// alone, and a side writes none into it. This reads with no lock and writes nothing.
// docs/gpu-backend-one-application-plan.md, unit 30k.
namespace hm::application::amd {

// The two formats a rink mask's frame is kept in, by the precision of the stitch that made it.
inline constexpr char kKeptAtTenBits[] = "half4-bits";
inline constexpr char kKeptAtEightBits[] = "rgba8";

// The format of the frame the game at `game` keeps under `input_id`: one of the two above.
// Otherwise why the frame does not read, in the library's own words where the library has the state
// (hm::stitching::InspectRinkMaskInput): a name that is no reference, no store, no bundle, a manifest that
// differs from its reference, a version or a format the store does not know, a payload that is not the
// length its manifest says. No link is followed below the game's state directory.
absl::StatusOr<std::string> KeptFrameFormat(const std::filesystem::path& game, const std::string& input_id);

} // namespace hm::application::amd
