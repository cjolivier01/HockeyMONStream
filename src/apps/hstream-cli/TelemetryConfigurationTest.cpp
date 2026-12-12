#include "src/apps/hstream-cli/TelemetryConfiguration.h"

#include <unistd.h>
#include <iostream>

int main() {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("telemetry-config-test-" + std::to_string(getpid()));
  fs::create_directories(root / "nested");
  const std::string nested = "# exact plugin settings\n[property]\nthreshold=0.4\n";
  std::ofstream(root / "nested" / "detector.txt") << nested;
  std::ofstream(root / "nested" / "labels.txt") << "person\ngoalie\nofficial\n";
  std::ofstream(root / "nested" / "settings.yaml")
      << "config-file: detector.txt\nproperty: {labelfile-path: labels.txt}\n";
  const auto config =
      YAML::Load("pipeline: {detector: {config-file: nested/settings.yaml}, tracker: {ll-config-file: missing.yaml}}");
  const auto snapshot = SnapshotTelemetryConfigFiles(config, {root});
  bool found = false, missing = false, labels = false;
  if (snapshot.ok()) {
    for (const auto& entry : *snapshot) {
      if (entry["path"].as<std::string>() == (root / "nested" / "detector.txt").string())
        found = entry["contents"].as<std::string>() == nested;
      if (entry["status"].as<std::string>() == "not-found")
        missing = true;
      if (entry["path"].as<std::string>() == (root / "nested" / "labels.txt").string())
        labels = entry["contents"].as<std::string>() == "person\ngoalie\nofficial\n";
    }
  }
  fs::remove_all(root);
  const auto home_reference = SnapshotTelemetryConfigFiles(
      YAML::Load("property: {labelfile-path: '$HOME/nonexistent-telemetry-label-test.txt'}"), {root});
  if (const char* home = std::getenv("HOME"))
    labels = labels && home_reference.ok() &&
        (*home_reference)[0]["path"].as<std::string>() ==
            (fs::path(home) / "nonexistent-telemetry-label-test.txt").string();
  if (!snapshot.ok() || !found || !missing || !labels) {
    std::cerr << "Referenced configuration snapshot lost raw contents or nested path resolution\n";
    return 1;
  }
  return 0;
}
