#pragma once

#include <yaml-cpp/yaml.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hm::program {
// The run that seeks, as far as a recording must agree with it.
struct SeekingRun {
  // The game's directory, which holds the recordings the game has published.
  std::filesystem::path game;
  // The name the game's recordings carry.
  std::string game_id;
  // The stitched output this run produces.
  std::string output_generation;
  // The game's camera files, as its configuration lists them.
  YAML::Node videos;
  // Where each camera starts on the game's clock.
  uint64_t camera_start_ns[2] = {0, 0};
};

// One recording that was passed over, and why.
struct PassedRecording {
  std::filesystem::path database;
  std::string reason;
};

// The recording a seek's camera came from.
struct RecordedCamera {
  std::filesystem::path database;
};

// Gives the play tracker the state a recording of this game holds for
// `position_ns` of the game's clock, as the NVIDIA application does at a seek.
//
// The recordings are the telemetry databases in the game's directory, by
// their names, newest version first. In each, the run looked at is the latest
// completed one that carries the game's name. It fits when its stored
// configuration has this run's stitched output, camera files and camera
// starts, says where on the game's clock it began, and began no later than
// the position. The play tracker's state just before the first sample at or
// after the position is then replayed from the recording's checkpoints, which
// decodes no video, and handed to `apply`. The first recording whose state
// `apply` takes is the answer. Each one before it is added to `passed` with
// the reason, and so is every recording when none fits.
//
// A recording without a recorded beginning is passed over. The NVIDIA
// application also takes an older desktop recording's archived start when the
// recording's two copies of it agree; this does not.
std::optional<RecordedCamera> SeedFromRecording(
    const SeekingRun& run,
    uint64_t position_ns,
    const std::function<bool(const std::string& checkpoint)>& apply,
    std::vector<PassedRecording>* passed);
} // namespace hm::program
