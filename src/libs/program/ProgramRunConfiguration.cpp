#include "hstream/src/libs/program/ProgramRunConfiguration.h"

#include <algorithm>
#include <cmath>

namespace hm::program {
YAML::Node ProgramRunConfiguration(
    const config::ProgramConfiguration& configuration,
    const YAML::Node& saved_game,
    const ProgramRunRecord& record) {
  YAML::Node archive;
  archive["schema"] = "hstream-run-configuration-v1";
  archive["resolved"] = YAML::Clone(configuration.values);
  auto stitcher = archive["resolved"]["pipeline"]["hmstitcher"];
  stitcher["left-frame-offset-ns"] = std::to_string(record.camera_start_ns[0]);
  stitcher["right-frame-offset-ns"] = std::to_string(record.camera_start_ns[1]);
  // The directory and the name in effect replace every spelling of the
  // configured ones.
  auto tracker = archive["resolved"]["pipeline"]["ds-playtracker"]["private-properties"];
  std::vector<std::string> configured;
  if (tracker.IsMap())
    for (const auto& entry : tracker) {
      auto key = entry.first.as<std::string>();
      std::replace(key.begin(), key.end(), '_', '-');
      if (key == "telemetry-db-dir" || key == "telemetry-csv-dir" || key == "telemetry-game-id" ||
          key == "rink-camera-game-directory")
        configured.push_back(entry.first.as<std::string>());
    }
  for (const auto& key : configured)
    tracker.remove(key);
  tracker["telemetry-db-dir"] = record.telemetry_directory.string();
  if (!record.telemetry_game_id.empty())
    tracker["telemetry-game-id"] = record.telemetry_game_id;
  if (!record.rink_camera_directory.empty())
    tracker["rink-camera-game-directory"] = record.rink_camera_directory.string();
  static constexpr const char* kLayers[] = {"defaults", "user", "game", "launch"};
  YAML::Node layers(YAML::NodeType::Map);
  for (size_t index = 0; index < configuration.layers.size() && index < std::size(kLayers); ++index)
    layers[kLayers[index]] = YAML::Clone(configuration.layers[index]);
  archive["input-layers"] = layers;
  archive["game-at-launch"] = YAML::Clone(saved_game);
  auto launch = archive["launch"];
  launch["stage-index"] = 0;
  launch["ui-preview"] = false;
  launch["start-time-ns"] = record.start_ns;
  launch["configuration-files"]["application"] = record.application_file.string();
  launch["configuration-files"]["play-tracker"] = record.camera_file.string();
  launch["configuration-files"]["detector"] = record.inference_file.string();
  return archive;
}

void SetFirstSampleTime(YAML::Node& archive, uint64_t first_sample_ns) {
  archive["launch"]["first-sample-time-ns"] = first_sample_ns;
}

absl::StatusOr<uint64_t> CameraStartNs(double frames, int fps_n, int fps_d) {
  if (fps_n <= 0 || fps_d <= 0)
    return absl::InvalidArgumentError("A camera's start needs its frame rate");
  const long double ns = frames * static_cast<long double>(fps_d) * 1'000'000'000.0L / fps_n;
  if (!std::isfinite(ns) || ns < 0 || ns >= static_cast<long double>(INT64_MAX / 2))
    return absl::OutOfRangeError("Camera start exceeds the supported clock");
  return static_cast<uint64_t>(ns);
}

void UseLaunchTexts(
    YAML::Node& referenced_files,
    const std::vector<std::pair<std::filesystem::path, std::string>>& texts) {
  for (const auto& [file, text] : texts) {
    const auto path = std::filesystem::absolute(file).lexically_normal().string();
    YAML::Node found;
    for (auto entry : referenced_files)
      if (entry["path"] && entry["path"].as<std::string>() == path)
        found.reset(entry);
    if (!found.IsDefined() || found.IsNull()) {
      found.reset(YAML::Node(YAML::NodeType::Map));
      found["path"] = path;
      referenced_files.push_back(found);
    }
    found["contents"] = text;
    found["status"] = "captured";
    // The same file under another spelling is one file. A structural file in a
    // runfiles tree names its neighbours through links, while the launch names
    // what the links lead to, and a reader that looks a configuration up by
    // its file name refuses two entries as ambiguous. Only an entry of the
    // launch file's own name goes: one of another name that leads to the same
    // file is what a reader finds under that name, and stays.
    const auto name = std::filesystem::path(path).filename();
    YAML::Node kept(YAML::NodeType::Sequence);
    for (const auto& entry : referenced_files) {
      std::error_code missing;
      if (entry["path"] && entry["path"].as<std::string>() != path &&
          std::filesystem::path(entry["path"].as<std::string>()).filename() == name &&
          std::filesystem::equivalent(entry["path"].as<std::string>(), path, missing))
        continue;
      kept.push_back(entry);
    }
    referenced_files = kept;
  }
}
} // namespace hm::program
