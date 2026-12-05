#pragma once

#include <filesystem>
#include <string>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
struct ScoreboardCropperProperties {
  // Entries for the cropper's private configuration, each led by a semicolon.
  std::string text;
  // The picture comes from the independent scoreboard camera. The cropper then
  // also needs `scoreboard-camera-timeline`, once the first game frame is known.
  bool camera;
  // Saved corners are coordinates in one stitched output. This names that
  // output, and is empty when no saved corners are used. The caller refuses a
  // run that stitches another.
  std::string saved_generation;
};

// What the shared play cropper needs to draw this launch's scoreboard, or the
// switch that turns it off. The cropper resolves the configured sizes itself,
// as it does for the NVIDIA application.
absl::StatusOr<ScoreboardCropperProperties> ResolveScoreboardCropperProperties(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    int output_width,
    int output_height);
} // namespace hm::program
