#pragma once
#include "hstream/src/libs/recording/TelemetryReplay.h"

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/recording/Database.h"

namespace hm::recording::testing {
inline void Check(bool ok, const char* why) {
  if (!ok)
    throw std::runtime_error(why);
}
inline void Check(const absl::Status& status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
template <typename T>
T Take(absl::StatusOr<T> value) {
  Check(value.status());
  return std::move(*value);
}
using namespace hm::recording;

inline YAML::Node Configuration() {
  return YAML::Load(R"(
telemetry: {reuse: {mode: tracks, database: recording.db, run_id: run}}
game: {videos: {left: [left.mp4], right: [right.mp4]}}
rink: {stitched_output_generation: original}
ice_boundaries: {raise_bbox_center_by_height_ratio: 0.1}
pipeline:
  hmstitcher: {left-frame-offset-ns: 0, right-frame-offset-ns: 123}
  primary-gie: {config-file: /detector.yaml, interval: 1}
)");
}
inline void Fixture(const std::filesystem::path& path, const YAML::Node& configuration) {
  sqlite3* created = nullptr;
  Check(sqlite3_open(path.c_str(), &created) == SQLITE_OK, "create fixture");
  sqlite3_close(created);
  Database db(path.string(), true);
  db.Exec(Schema());
  db.Exec("INSERT INTO runs VALUES('run','game','2026-01-01','hstream','','',1,'end-of-stream',4)");
  db.Exec(
      "INSERT INTO geometries VALUES('run',1,160,90,'original_stitched_pixels','revision','png',X'00','mask','[[1,0,0],[0,1,0]]')");
  for (int i = 0; i < 4; ++i) {
    const std::string id = std::to_string(i + 1);
    db.Exec(
        "INSERT INTO frames VALUES('run'," + id + ",0," + std::to_string(i) + ",0," + std::to_string(i) + "," +
        std::to_string(i * 100000000) + ",NULL,0,1,1," + (i % 2 ? "0" : "1") + ",1)");
    if (!(i % 2))
      db.Exec("INSERT INTO detections VALUES('run'," + id + ",0,10,20,5,10,0.8,0)");
    db.Exec("INSERT INTO tracks VALUES('run'," + id + ",0,'18446744073709551614',11,21,5,10,0.9,0,'{}')");
  }
  YAML::Node archive;
  archive["resolved"] = configuration;
  for (const auto* video : {"left.mp4", "right.mp4"})
    std::ofstream(path.parent_path() / video) << "fixture";
  archive["source-files"] = Take(SnapshotReplaySources(configuration, path.parent_path()));
  archive["launch"]["start-time-ns"] = 1000000000;
  YAML::Node detector;
  detector["path"] = "/detector.yaml";
  detector["status"] = "captured";
  detector["contents"] = "property: {num-detected-classes: 1, interval: 1, gie-unique-id: 1}\n";
  archive["referenced-files"].push_back(detector);
  Statement insert(db.get(), "INSERT INTO config_events VALUES('run',1,0,'run-configuration','','','run.yaml',?)");
  insert.Bind(1, YAML::Dump(archive));
  insert.Execute();
}
} // namespace hm::recording::testing
