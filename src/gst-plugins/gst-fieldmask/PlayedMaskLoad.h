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
// Only playback's reader calls this (PlayedMaskReader.cpp), and only the AMD
// mask element and the reader's test call that. The two sources are a library
// of their own, which NVIDIA's plugin does not link. The settings' parser this
// needs is header code: compiled into the plugin's library it changed how the
// compiler laid out the functions NVIDIA runs, and linked into the plugin from
// a source of its own it gave those functions this source's copies of that
// header code in place of the ones they were built with.
absl::StatusOr<cv::Mat> LoadPlayedMask(
    const std::filesystem::path& game,
    const std::string& generation,
    const std::string& hugin_generation,
    const std::string& invalidation,
    const std::string& fingerprint);

} // namespace hm::fieldmask
