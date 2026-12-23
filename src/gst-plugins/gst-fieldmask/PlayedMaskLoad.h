#pragma once

#include <filesystem>
#include <string>

#include <opencv2/core.hpp>

#include "absl/status/statusor.h"

namespace hm::fieldmask {

// The mask saved for the output of a frame that carries no live authorization:
// ordinary playback of the output the game's mask is of. It is not read while
// a live authorization is pending for that same output, whose mask then has
// another owner. An authorization for another output does not hold it up: the
// desktop writes one as soon as its control is turned, which can be before the
// run's first frame is here, and the load refuses a saved mask that is not this
// output's. NVIDIA's reader takes such a frame. What is pending is read before
// the mask and after it, and the mask is taken where both reads say the same.
// Where they differ, an authorization was written while the mask was read, and
// it is read again.
//
// Only the saved-mask reader calls this, and only the AMD mask element calls
// that. It is in a source of its own so that the reader's file, which NVIDIA's
// plugin compiles, gains a call and nothing else: the settings' parser this
// needs would otherwise change how the compiler lays out the functions NVIDIA
// runs.
absl::StatusOr<cv::Mat> LoadPlayedMask(
    const std::filesystem::path& game,
    const std::string& generation,
    const std::string& hugin_generation,
    const std::string& invalidation,
    const std::string& fingerprint);

} // namespace hm::fieldmask
