#pragma once

#include <array>
#include <map>
#include <string>

#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
struct RankedBlendSettings {
  stitching::ResolvedBlendSettings settings;
  int mode_rank = 0;
  int feather_rank = 0;
};

// Saved layers retain their values for null inheritance. A structural application
// contributes only its effective values, at the same rank as the shipped baseline.
absl::StatusOr<RankedBlendSettings> ResolveProgramBlendSettings(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks);

// A boolean setting of the live stitcher and the rank of the layer that set it.
struct RankedStitcherSwitch {
  bool enabled;
  int rank;
};

// Which of hm-cupano's stitchers the live stitch builds for its two cameras: false is the one
// written for two (CudaStitchPano), true the N-camera one (CudaStitchPanoN, on the cudaBlendN
// kernels). stitching.use_cuda_pano_n, a required baseline value shared with HockeyMON, and the
// hmstitcher property use-cuda-pano-n, from the same layers as the blend settings. Within a layer
// the stitcher's own key outranks its private properties, and those the canonical key. A
// render-time choice: it is no part of a calibration's identity.
absl::StatusOr<RankedStitcherSwitch> ResolveProgramUseCudaPanoN(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks);
} // namespace hm::program
