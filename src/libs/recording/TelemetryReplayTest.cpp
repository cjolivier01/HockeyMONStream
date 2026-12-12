#include "hstream/src/libs/recording/TelemetryReplayFixture.h"

using namespace hm::recording;
using namespace hm::recording::testing;

int main(int argc, char** argv) {
  try {
    if (argc == 3) {
      Database db(argv[1]);
      Statement config(db.get(), "SELECT artifact_contents FROM config_events WHERE kind='run-configuration' LIMIT 1");
      Check(config.Next(), "no archive");
      const auto archive = YAML::Load(config.Text(0));
      Statement size(db.get(), "SELECT width,height FROM geometries LIMIT 1");
      Check(size.Next(), "no geometry");
      const auto replay = Take(
          TelemetryReplay::Open(
              {{ReplayMode::kTracks, argv[1], ""},
               std::filesystem::path(argv[1]).parent_path(),
               argv[2],
               archive["resolved"],
               archive["launch"]["start-time-ns"].as<uint64_t>(),
               {}}));
      Check(replay->ConfigureClock(60000, 1001, size.Int(0), size.Int(1)));
      const auto first = Take(replay->Read(0));
      std::cout << replay->run_id() << ": " << first.detections.size() << " detections, " << first.tracks.size()
                << " tracks\n";
      return 0;
    }
    char name[] = "/tmp/hstream-telemetry-replay-XXXXXX";
    Check(mkdtemp(name), "temporary directory");
    const std::filesystem::path root(name);
    const auto config = Configuration();
    Fixture(root / "recording.db", config);
    ReplayRequest request{Take(ReadReplaySelection(config)), root, "game", config, 1000000000, 1400000000};
    auto replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(replay->end_pts_ns() == 400000000, "exclusive end on the rebased frame clock");
    Check(replay->end_time_ns() == 1400000000, "producer sees the effective absolute range end");
    const auto first = Take(replay->Read(0));
    Check(
        first.inferred && first.detections.size() == 1 && first.tracks.at(0).id == UINT64_MAX - 1,
        "raw detections and uint64 tracks");
    const auto skipped = Take(replay->Read(100000000));
    Check(
        !skipped.inferred && skipped.detections.empty() && skipped.tracks.size() == 1,
        "skipped inference preserves predicted tracks");
    Check(!replay->Read(1000000010).ok() && !replay->Read(50000000).ok(), "missing/unaligned frames fail");
    Check(!replay->ConfigureClock(10, 1, 161, 90).ok(), "geometry mismatch fails");
    Check(!replay->ConfigureClock(20, 1, 160, 90).ok(), "cadence mismatch fails");
    request.start_ns = 1200000000;
    replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(Take(replay->Read(0)).sample_id == 3, "nonzero playback start maps to recorded frame");
    Check(replay->end_pts_ns() == 200000000, "nonzero start retains exclusive end");
    // Browser runs have different absolute game IDs and stage aliases to the
    // same immutable uploads. Canonical ordered source identities authorize reuse.
    std::filesystem::create_directory(root / "aliases");
    request.game_id = "another-run/game";
    request.configuration.reset(YAML::Clone(config));
    for (const auto* role : {"left", "right"}) {
      const auto video = std::string(role) + ".mp4";
      std::filesystem::create_symlink(root / video, root / "aliases" / video);
      request.configuration["game"]["videos"][role][0] = "aliases/" + video;
    }
    Check(TelemetryReplay::Open(request).ok(), "renamed game and staged aliases preserve source identity");
    request.configuration.reset(YAML::Clone(config));
    request.configuration["rink"]["stitched_output_generation"] = "changed";
    Check(!TelemetryReplay::Open(request).ok(), "changed calibration fails");
    request.configuration.reset(YAML::Clone(config));
    request.configuration["game"]["videos"]["left"][0] = "different.mp4";
    Check(!TelemetryReplay::Open(request).ok(), "changed source fails");
    request.configuration.reset(YAML::Clone(config));
    request.configuration["ice_boundaries"]["raise_bbox_center_by_height_ratio"] = 0.2;
    Check(!TelemetryReplay::Open(request).ok(), "changed mask filtering refuses tracks");
    request.selection.mode = ReplayMode::kDetections;
    Check(TelemetryReplay::Open(request).ok(), "raw detections can be filtered differently");
    request.configuration.reset(YAML::Clone(config));
    {
      Database db((root / "recording.db").string(), true);
      replay.reset();
      db.Exec("UPDATE runs SET completed=0");
    }
    Check(!TelemetryReplay::Open(request).ok(), "incomplete recordings fail");
    {
      Database db((root / "recording.db").string(), true);
      db.Exec("UPDATE runs SET completed=1");
    }
    std::ofstream(root / "left.mp4", std::ios::app) << "changed";
    Check(!TelemetryReplay::Open(request).ok(), "changed recording bytes fail provenance checks");
    Fixture(root / "shifted.db", config);
    {
      Database db((root / "shifted.db").string(), true);
      Statement read(db.get(), "SELECT artifact_contents FROM config_events");
      Check(read.Next(), "shifted archive");
      auto archive = YAML::Load(read.Text(0));
      read.Reset();
      archive["launch"]["start-time-ns"] = 1100000000;
      archive["launch"]["detector-origin-time-ns"] = 1000000000;
      Statement update(db.get(), "UPDATE config_events SET artifact_contents=?");
      update.Bind(1, YAML::Dump(archive));
      update.Execute();
      db.Exec("DELETE FROM detections");
      db.Exec("UPDATE frames SET detection_count=(source_frame%2)");
      db.Exec("INSERT INTO detections VALUES('run',2,0,10,20,5,10,0.8,0),('run',4,0,10,20,5,10,0.8,0)");
    }
    request.selection.database = "shifted.db";
    request.start_ns = 1100000000;
    request.end_ns = 1500000000;
    replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(
        !Take(replay->Read(0)).inferred && Take(replay->Read(100000000)).inferred,
        "recaptured subrange retains original detector phase");
    replay.reset();
    auto fractional = YAML::Clone(config);
    fractional["game"]["stitching"]["frame_offsets"]["left"] = 2.5;
    fractional["pipeline"]["hmstitcher"]["left-frame-offset-ns"] = 250000000;
    for (const auto* source : {"source0", "source1"}) {
      fractional["pipeline"][source]["camera-fps-n"] = 10;
      fractional["pipeline"][source]["camera-fps-d"] = 1;
    }
    Fixture(root / "fractional.db", fractional);
    request.selection.database = "fractional.db";
    request.configuration.reset(fractional);
    request.start_ns = 1010000000;
    request.end_ns = 1400000000;
    replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(Take(replay->Read(0)).sample_id == 1, "fractional trim keeps the same first frame for a sub-frame seek");
    request.start_ns = 1060000000;
    replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(
        Take(replay->Read(0)).sample_id == 2 && replay->end_pts_ns() == 300000000,
        "fractional trim advances only after the actual source frame boundary");
    replay.reset();
    fractional["pipeline"]["source0"]["camera-fps-n"] = 20;
    fractional["pipeline"]["hmstitcher"]["left-frame-offset-ns"] = 125000000;
    Fixture(root / "mixed.db", fractional);
    request.selection.database = "mixed.db";
    request.configuration.reset(fractional);
    request.start_ns = 1010000000;
    replay = Take(TelemetryReplay::Open(request));
    Check(replay->ConfigureClock(10, 1, 160, 90));
    Check(Take(replay->Read(0)).sample_id == 2, "mixed-rate pairing uses its rebased slower rational clock");
    replay.reset();
    std::filesystem::remove_all(root);
    std::cout << "Telemetry replay checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
