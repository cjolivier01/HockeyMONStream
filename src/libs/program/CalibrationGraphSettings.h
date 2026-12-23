#pragma once

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
// Logical Hugin IDs can contain newlines and '='. Encode their digest for the stitcher's private property list.
std::string ExpectedHuginGenerationProperty(const std::string& generation);

// A launch-only override may use the native spelling sent by the desktop.
// The canonical count includes the count restored from older private games.
absl::StatusOr<unsigned> ResolveCalibrationFrameCount(const config::ProgramConfiguration& configuration);

// Legacy native width properties use the same layer precedence as the
// canonical stitching.max_output_width control. Zero selects Auto.
absl::StatusOr<int> ResolveCalibrationMaxWidth(const config::ProgramConfiguration& configuration);

// Resolve the same canonical, native and legacy spellings used by the NVIDIA configurator.
// This is the angle every AMD graph gives its stitcher. The rotation is not read from the stitcher's own
// `properties` and `private-properties` maps: a key there that names this setting
// (`post-stitch-rotate-degrees` or `stitch-rotate-degrees`, with `-` or `_`) and another angle is refused,
// for every launch that resolves a rotation, since NVIDIA's stitcher would apply it or its launch would fail.
absl::StatusOr<double> ResolveCalibrationRotation(const config::ProgramConfiguration& configuration);
absl::StatusOr<stitching::CanvasRenderer> ResolveCalibrationCanvasRenderer(
    const config::ProgramConfiguration& configuration);
} // namespace hm::program
