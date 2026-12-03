#pragma once

#include <array>
#include <filesystem>
#include <vector>
#include "hstream/src/libs/media/FrameFlip.h"

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
struct ProgramLaunchConfig {
  std::filesystem::path game, application_file, inference_file;
  hm::config::ProgramConfiguration configuration;
  YAML::Node saved_game, camera, inference;
  AmdProgramSettings amd;
  stitching::ResolvedBlendSettings blend;
  bool minimize_blend;
  std::optional<detection::TileInferenceSettings> tiling;
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  std::array<double, 2> frame_offsets;
  std::pair<float, float> tracker_edge_angles;
  std::array<media::FrameFlip, 2> flips{};
};

// Resolve saved Program playback configuration before GPU/model preparation.
// Game root follows the existing baseline/user/environment contract. Native
// app YAML is explicit; user/game/launch overrides preserve the CLI's precedence.
// Camera configuration is returned in memory; no runtime YAML is published.
// Original camera lists and synchronization must already be saved by calibration.
absl::StatusOr<ProgramLaunchConfig> LoadProgramLaunchConfig(
    const std::string& game_id,
    const std::filesystem::path& application_file,
    const std::vector<std::string>& option_groups,
    const std::filesystem::path& settings_overlay = {});
} // namespace hm::program
