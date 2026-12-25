#pragma once

#include <sys/stat.h>

#include <yaml-cpp/yaml.h>
#include <QtCore/QDir>
#include <QtCore/QString>

#include <array>
#include <string>

#include "hstream/src/libs/stitching/TransactionState.h"

// What a game's saved stitching calibration offers the editors of its images
// (crop, leveling, rink map) and the check of its saved rink map.
enum class SavedCalibration {
  kMissing, // never calibrated, cleaned, or settings that cannot be read
  kPending, // calibration has to run before its images are current
  kComplete, // complete, or pending only from the rink mask
};

// Reads `hstream_ui.stitching_calibration` from the game's
// `_hockeymon/config.yaml` the way RinkMapBackend's CalibrationComplete reads
// it, without its locks: the answer only enables a button, and each editor
// validates what it opens. The controls ask on every refresh, so the file is
// read again only when it is another file than the one last read.
class SavedCalibrationReader {
 public:
  SavedCalibration read(const QString& game_directory) {
    const std::string path = game_directory.isEmpty()
        ? std::string()
        : QDir(game_directory).filePath("_hockeymon/config.yaml").toStdString();
    Identity identity{};
    struct stat info {};
    const bool exists = !path.empty() && ::lstat(path.c_str(), &info) == 0;
    if (exists)
      identity = {
          1,
          static_cast<long long>(info.st_dev),
          static_cast<long long>(info.st_ino),
          static_cast<long long>(info.st_size),
          static_cast<long long>(info.st_mtim.tv_sec),
          static_cast<long long>(info.st_mtim.tv_nsec),
          static_cast<long long>(info.st_ctim.tv_sec),
          static_cast<long long>(info.st_ctim.tv_nsec)};
    if (path == path_ && identity == identity_)
      return state_;
    path_ = path;
    identity_ = identity;
    state_ = exists ? parse(path) : SavedCalibration::kMissing;
    return state_;
  }

 private:
  using Identity = std::array<long long, 8>;

  static SavedCalibration parse(const std::string& path) {
    const auto text = hm::stitching::read_bounded_regular_file_no_follow(path, 4 * 1024 * 1024, "calibration settings");
    if (!text.ok())
      return SavedCalibration::kMissing;
    try {
      const YAML::Node config = YAML::Load(*text);
      const YAML::Node ui = config.IsMap() ? config["hstream_ui"] : YAML::Node();
      const YAML::Node calibration =
          ui.IsDefined() && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node(YAML::NodeType::Undefined);
      if (!calibration.IsDefined() || !calibration.IsMap())
        return SavedCalibration::kMissing;
      const auto status = calibration["status"].as<std::string>("");
      const auto stale = calibration["stale_from"].as<std::string>("");
      if (stale == "rink-mask" || (status == "complete" && stale.empty()))
        return SavedCalibration::kComplete;
      // The same map holds calibration settings, which say nothing of its state.
      return status.empty() && stale.empty() ? SavedCalibration::kMissing : SavedCalibration::kPending;
    } catch (const YAML::Exception&) {
      return SavedCalibration::kMissing;
    }
  }

  std::string path_;
  Identity identity_{};
  SavedCalibration state_{SavedCalibration::kMissing};
};
