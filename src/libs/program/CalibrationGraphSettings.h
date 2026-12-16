#pragma once

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// A launch-only override may use the native spelling sent by the desktop.
// The canonical count includes the count restored from older private games.
absl::StatusOr<unsigned> ResolveCalibrationFrameCount(const config::ProgramConfiguration& configuration);

// Legacy native width properties use the same layer precedence as the
// canonical stitching.max_output_width control. Zero selects Auto.
absl::StatusOr<int> ResolveCalibrationMaxWidth(const config::ProgramConfiguration& configuration);
} // namespace hm::program
