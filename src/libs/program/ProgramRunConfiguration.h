#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// What a run knows beside its configuration when its recording starts.
struct ProgramRunRecord {
  // Where the launch asked the run to start, on the synchronized game clock.
  uint64_t start_ns = 0;
  // Each camera's saved start on its own clock.
  std::array<uint64_t, 2> camera_start_ns{};
  // The telemetry directory and the game's name in effect. Without a name the
  // play tracker names the database after the directory.
  std::filesystem::path telemetry_directory;
  std::string telemetry_game_id;
  // The structural file, the play tracker's file and the detector's file, as
  // the launch found them.
  std::filesystem::path application_file, camera_file, inference_file;
  // The game directory a run that frames by the rink map gives the play
  // tracker. Empty: the run does not frame, and the play tracker has none.
  std::filesystem::path rink_camera_directory;
};

// The `hstream-run-configuration-v1` archive a telemetry recording stores with
// its run: what the launch resolved to, the layers it resolved from, the saved
// game as loaded, and the launch itself.
//
// `resolved` is the launch's configuration with four things as the run uses
// them. `pipeline.hmstitcher.left-frame-offset-ns` and `right-frame-offset-ns`
// are each camera's saved start in nanoseconds: the NVIDIA application derives
// the same two values and compares them when it looks for a recording of the
// game. The play tracker's private `telemetry-db-dir` is the directory in
// effect and `telemetry-game-id` the name, where the run has one, under those
// two spellings alone. Its private `rink-camera-game-directory` is the
// directory the run gives the play tracker, and is absent where the run gives
// none: a configured one is not what the run used. The layers are the
// launcher's, after it has normalised aliases, and keep what was configured.
//
// The first-party reader keeps the structural file's settings under the
// baseline's, as one layer. It is archived as `defaults`; `launch` is the
// settings overlay and the options together.
//
// `launch` holds `start-time-ns`, the requested start, and
// `configuration-files`, the three files of the record by role.
YAML::Node ProgramRunConfiguration(
    const config::ProgramConfiguration& configuration,
    const YAML::Node& saved_game,
    const ProgramRunRecord& record);

// The samples of a recording count their time from the run's first pair, which
// lies up to one frame after the requested start. `launch.first-sample-time-ns`
// is that pair's time on the synchronized game clock.
void SetFirstSampleTime(YAML::Node& archive, uint64_t first_sample_ns);

// A camera's saved start, a count of its own frames, in whole nanoseconds of
// its own clock, as the NVIDIA application derives it: truncated.
absl::StatusOr<uint64_t> CameraStartNs(double frames, int fps_n, int fps_d);

// Makes `referenced_files`, the archive's list of configuration files, hold
// the text the launch parsed for each of `texts`: a file changed or removed
// since the launch read it is archived as it was read. An entry is matched by
// its path and added where the list has none. An entry of the same file name
// that names the same file under another path, as one reached through a
// linked directory does, is taken out: the list holds that name once for the
// file, under the launch's path. An entry of another name stays, also where
// it is a link to the same file.
void UseLaunchTexts(
    YAML::Node& referenced_files,
    const std::vector<std::pair<std::filesystem::path, std::string>>& texts);
} // namespace hm::program
