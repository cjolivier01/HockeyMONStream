#pragma once

#include <sys/stat.h>

#include <yaml-cpp/yaml.h>
#include <QtCore/QDir>
#include <QtCore/QString>

#include <array>
#include <string>

#include "hstream/src/libs/stitching/TransactionState.h"

// Whether a game's saved stitching calibration has current images for their
// editors (crop, leveling, rink map) and for the check of its saved rink map:
// it is complete, or pending only from the rink mask. A game that was never
// calibrated or was cleaned, one whose calibration has to run again and
// settings that cannot be read all answer no.
//
// Reads `hstream_ui.stitching_calibration` from the game's
// `_hockeymon/config.yaml` the way RinkMapBackend's CalibrationComplete reads
// it, without its locks: the answer only enables a button, and each editor
// validates what it opens. The controls ask on every refresh, so the file is
// read again only when it is another file than the one last read.
class SavedCalibrationReader {
 public:
  bool complete(const QString& game_directory) {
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
      return complete_;
    path_ = path;
    identity_ = identity;
    complete_ = exists && parse(path);
    return complete_;
  }

 private:
  using Identity = std::array<long long, 8>;

  static bool parse(const std::string& path) {
    const auto text = hm::stitching::read_bounded_regular_file_no_follow(path, 4 * 1024 * 1024, "calibration settings");
    if (!text.ok())
      return false;
    try {
      const YAML::Node config = YAML::Load(*text);
      const YAML::Node ui = config.IsMap() ? config["hstream_ui"] : YAML::Node();
      const YAML::Node calibration =
          ui.IsDefined() && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node(YAML::NodeType::Undefined);
      if (!calibration.IsDefined() || !calibration.IsMap())
        return false;
      const auto status = calibration["status"].as<std::string>("");
      const auto stale = calibration["stale_from"].as<std::string>("");
      return stale == "rink-mask" || (status == "complete" && stale.empty());
    } catch (const YAML::Exception&) {
      return false;
    }
  }

  std::string path_;
  Identity identity_{};
  bool complete_{false};
};
