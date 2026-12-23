#pragma once

#include <cstdint>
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
  bool panoramic_readings{};
  // The entry for the stitcher's private configuration, led by a semicolon,
  // where the reader reads the board in the panorama: the saved corners, as
  // `scoreboard-ungraded-polygon`. The stitcher tones the panorama and leaves
  // those corners as the cameras gave them. Empty where no reader does.
  std::string stitcher;
};

// What the shared play cropper needs to draw this launch's scoreboard, or the
// switch that turns it off. The cropper resolves the configured sizes itself,
// as it does for the NVIDIA application.
absl::StatusOr<ScoreboardCropperProperties> ResolveScoreboardCropperProperties(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    int output_width,
    int output_height,
    const std::string& layout_generation = {});

// The stitcher's private entry for playback of the panorama alone, which has
// no cropper and reads no board, but whose stitcher tones the panorama too:
// the `stitcher` entry a Program run of this configuration resolves, when the
// saved corners belong to the stitched output `generation` names. Empty
// otherwise, and where the scoreboard's settings do not resolve: they stop a
// Program run, and must not stop a run that draws no scoreboard.
std::string StitchedPlaybackUngradedCorners(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    int output_width,
    int output_height,
    const std::string& generation);

// The cropper's `scoreboard-camera-timeline` entry, led by a semicolon: the
// first picture's frame number on the game's clock, and that clock's rate.
// The frame is counted as the NVIDIA application counts it, the first at or
// after the requested start, and not from the first pair's own time: that
// time is off the frame grid where a camera's saved start is a fraction of a
// frame.
std::string ScoreboardCameraTimeline(uint64_t start_ns, int fps_n, int fps_d);
// The same timeline as the cropper takes it while it runs, at a seek: the
// value of its `hstream-scoreboard-timeline` event. `pairs_on` is how many
// pairs the seek's first pair lies after the run's first, whose frame is
// counted from the requested start as above.
std::string ScoreboardCameraTimelineValue(uint64_t start_ns, int fps_n, int fps_d, uint64_t pairs_on = 0);
} // namespace hm::program
