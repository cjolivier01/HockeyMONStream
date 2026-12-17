#pragma once

#include <gst/gst.h>
#include <filesystem>
#include <string>

#include "absl/status/statusor.h"

namespace hm::program {

// Run on the stitched panorama before any tee whose branches read its objects.
// The two offsets are the resolved ice_boundaries settings for this game.
absl::StatusOr<GstElement*> CreateSavedFieldMask(
    const std::filesystem::path& game,
    float raise_center_by_height,
    float lower_bottom_by_height,
    const std::string& expected_mask_fingerprint = {});

} // namespace hm::program
