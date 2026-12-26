#include "hstream/src/libs/recording/TelemetryReplayFixture.h"

#include <cmath>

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
    {
      // A camera planned over a recording of twelve seconds.
      const auto planned_root = root / "planned";
      std::filesystem::create_directory(planned_root);
      Fixture(planned_root / "recording.db", config, 120);
      const ReplayRequest plan_request{Take(ReadReplaySelection(config)), planned_root, "game", config, 1000000000, {}};
      auto planned = Take(TelemetryReplay::Open(plan_request));
      Check(planned->ConfigureClock(10, 1, 160, 90));
      Check(!planned->camera_planned() && !Take(planned->Read(500000000)).camera, "no camera before a plan");
      const auto without_arena = planned->PlanCamera(CameraSettings());
      Check(
          !without_arena.ok() && without_arena.message().find("recording has no camera arena") != std::string::npos,
          "a recording without its camera arena cannot be planned, and is told that it has none");
      planned.reset();
      // The recorded Program frame is 48 wide for 58 of the frames that have one and 64 for the other 60, and the
      // play is a third of its size for the middle third.
      CameraFixture(planned_root / "recording.db", 120, 2, true);
      const double recorded = std::exp((58 * std::log(48.0) + 60 * std::log(64.0)) / 118);
      for (const double zoom : {1.0, 0.8}) {
        planned = Take(TelemetryReplay::Open(plan_request));
        Check(planned->ConfigureClock(10, 1, 160, 90));
        auto settings = CameraSettings();
        settings.zoom = zoom;
        Check(!Take(planned->Read(500000000)).camera, "a sample read before the plan has no camera");
        Check(planned->PlanCamera(settings));
        Check(planned->camera_planned() && planned->camera_plan().size() == 120, "a frame for each recorded frame");
        Check(Take(planned->Read(500000000)).camera.has_value(), "the same sample read after the plan has its camera");
        Check(
            !Take(planned->Read(0)).camera && !Take(planned->Read(100000000)).camera,
            "a frame the recording has no play target for has no planned camera");
        double sum = 0, narrowest = 1e9, widest = 0;
        for (int frame = 2; frame < 120; ++frame) {
          const auto camera = Take(planned->Read(uint64_t(frame) * 100000000)).camera;
          Check(camera.has_value(), "a planned camera for a frame with a play target");
          Check(
              camera->left >= -1e-3 && camera->top >= -1e-3 && camera->left + camera->width <= 160 + 1e-3 &&
                  camera->top + camera->height <= 90 + 1e-3,
              "the planned frame stays in the recording's arena");
          Check(
              std::abs(camera->width / camera->height - 16.0 / 9.0) < 1e-3, "the planned frame has the recorded shape");
          sum += std::log(camera->width);
          narrowest = std::min<double>(narrowest, camera->width);
          widest = std::max<double>(widest, camera->width);
        }
        Check(
            std::abs(std::exp(sum / 118) / (zoom * recorded) - 1) < 0.01,
            "the plan keeps the recorded camera's average width, times its zoom");
        Check(
            narrowest >= zoom * 48 - 1e-3 && narrowest < zoom * 48 + 0.5,
            "no planned frame is narrower than the recorded camera's narrowest, times the zoom, which the small "
            "play brings it down to");
        Check(widest > zoom * recorded, "and is wider around it");
        planned.reset();
      }
      {
        // A run that starts after its recording does shows, on each of its frames, the plan of that same recorded
        // frame. Here a run that starts three seconds in, whose first frame is the recording's frame 30, beside
        // a run from the recording's start read at the same source times. The plan is made before the clock is
        // known, as the application makes it.
        auto whole = Take(TelemetryReplay::Open(plan_request));
        Check(whole->ConfigureClock(10, 1, 160, 90));
        Check(whole->PlanCamera(CameraSettings()));
        ReplayRequest clip_request = plan_request;
        clip_request.start_ns = 4000000000;
        auto clip = Take(TelemetryReplay::Open(clip_request));
        Check(clip->PlanCamera(CameraSettings()));
        Check(clip->ConfigureClock(10, 1, 160, 90));
        const auto same = [](const std::optional<ReplayCamera>& one, const std::optional<ReplayCamera>& other) {
          return one.has_value() == other.has_value() &&
              (!one ||
               (one->left == other->left && one->top == other->top && one->width == other->width &&
                one->height == other->height));
        };
        int elsewhere = 0;
        for (int frame = 0; frame < 90; ++frame) {
          const auto shown = Take(clip->Read(uint64_t(frame) * 100000000));
          const auto recorded_frame = Take(whole->Read(uint64_t(frame + 30) * 100000000));
          Check(shown.sample_id == recorded_frame.sample_id, "the run's frame is the recording's, three seconds on");
          Check(same(shown.camera, recorded_frame.camera), "a run that starts late shows each frame its own plan");
          Check(shown.camera.has_value(), "and each of these frames has one");
          // The recording's frame with the run's frame number is another frame, with another plan.
          elsewhere += !same(shown.camera, Take(whole->Read(uint64_t(frame) * 100000000)).camera);
        }
        Check(elsewhere > 45, "the plan moves along the recording, so the frames' own plans can be told apart");
      }
      {
        // A recording whose Program frame is not sixteen by nine is planned in its own shape: here four by three,
        // in the same arena, with the same widths.
        const auto shaped_root = root / "shaped";
        std::filesystem::create_directory(shaped_root);
        Fixture(shaped_root / "recording.db", config, 120);
        CameraFixture(shaped_root / "recording.db", 120, 2, true, 4.0 / 3.0);
        auto reader = Take(
            TelemetryReplay::Open({Take(ReadReplaySelection(config)), shaped_root, "game", config, 1000000000, {}}));
        Check(reader->PlanCamera(CameraSettings()));
        const auto plan = reader->camera_plan();
        double sum = 0;
        for (size_t frame = 2; frame < 120; ++frame) {
          const auto& camera = plan.at(frame);
          Check(camera.has_value(), "a planned camera for a frame of a four by three recording");
          Check(
              std::abs(camera->width / camera->height - 4.0 / 3.0) < 1e-3,
              "the planned frame has the recorded frame's shape, four by three");
          Check(
              camera->left >= -1e-3 && camera->top >= -1e-3 && camera->left + camera->width <= 160 + 1e-3 &&
                  camera->top + camera->height <= 90 + 1e-3,
              "a four by three frame stays in the recording's arena");
          sum += std::log(camera->width);
        }
        Check(std::abs(std::exp(sum / 118) / recorded - 1) < 0.01, "and the plan keeps the recorded average width");
      }
      {
        // Where a recording has play with eight tracked players or more, the recorded zoom is measured over those
        // frames and kept over them: here the last third, whose recorded frame is 64 wide. The frames before it,
        // with the small play among them, do not count.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "active.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "active.db").string(), true);
          db.Exec("UPDATE frames SET track_count=8 WHERE source_frame>=80");
          // Fewer players than active play has: these frames, whose recorded frame is 48 wide, do not count.
          db.Exec("UPDATE frames SET track_count=4 WHERE source_frame<40");
        }
        ReplayRequest active_request = plan_request;
        active_request.selection.database = "active.db";
        const auto mean = [&](const hm::tracking::LookAheadSettings& settings, size_t first, size_t last) {
          auto reader = Take(TelemetryReplay::Open(active_request));
          Check(reader->PlanCamera(settings));
          const auto plan = reader->camera_plan();
          double sum = 0;
          for (size_t frame = first; frame < last; ++frame)
            sum += std::log(plan.at(frame)->width);
          return std::exp(sum / static_cast<double>(last - first));
        };
        Check(
            std::abs(mean(CameraSettings(), 80, 120) / 64 - 1) < 0.01,
            "the plan keeps the recorded camera's average width over active play");
        // The number of players that makes play active is the settings': at four, the first frames count too.
        auto four = CameraSettings();
        four.active_play_tracks = 4;
        const double wide = mean(four, 80, 120), narrow = mean(four, 2, 40);
        Check(
            std::abs(
                std::exp((40 * std::log(wide) + 38 * std::log(narrow)) / 78) /
                    std::exp((40 * std::log(64.0) + 38 * std::log(48.0)) / 78) -
                1) < 0.01,
            "with fewer players counting as active play, the average is over more frames");
        // And where no frame has that many, every frame with a recorded Program frame counts.
        auto many = CameraSettings();
        many.active_play_tracks = 9;
        Check(std::abs(mean(many, 2, 120) / recorded - 1) < 0.01, "with no active play, the average is over all");
      }
      {
        // A recording whose camera rows stop for a while has two stretches, each planned by itself, with one
        // scale: the one at which the frames that count, wherever they are, keep the recorded width. Here active
        // play is in the shorter stretch alone.
        std::filesystem::copy_file(
            planned_root / "recording.db", planned_root / "gap.db", std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "gap.db").string(), true);
          db.Exec("DELETE FROM cameras WHERE sample_id BETWEEN 51 AND 60"); // frames 50 to 59
          db.Exec("UPDATE frames SET track_count=8 WHERE source_frame BETWEEN 10 AND 35");
        }
        ReplayRequest gap_request = plan_request;
        gap_request.selection.database = "gap.db";
        auto reader = Take(TelemetryReplay::Open(gap_request));
        Check(reader->PlanCamera(CameraSettings()));
        const auto plan = reader->camera_plan();
        for (size_t frame = 50; frame < 60; ++frame)
          Check(!plan.at(frame), "a frame without a play target has no planned camera");
        Check(plan.at(49).has_value() && plan.at(60).has_value(), "the frames either side of the gap have one");
        double sum = 0;
        for (size_t frame = 10; frame <= 35; ++frame)
          sum += std::log(plan.at(frame)->width);
        Check(
            std::abs(std::exp(sum / 26) / 48 - 1) < 0.01,
            "the frames that count set the scale, though the longer stretch has none of them");
        // The play is as large either side of the gap, and so is its frame: one scale.
        Check(
            std::abs(plan.at(110)->width / plan.at(20)->width - 1) < 0.25,
            "the stretch without frames that count is planned at the same scale");
      }
      {
        // The narrowest recorded frame is the floor of the planned ones wherever in the recording it is: here a
        // frame of 40 late in a recording that begins at 48.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "narrow.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "narrow.db").string(), true);
          db.Exec("UPDATE cameras SET width=40, height=22.5 WHERE role='program' AND sample_id=101");
        }
        ReplayRequest narrow_request = plan_request;
        narrow_request.selection.database = "narrow.db";
        auto reader = Take(TelemetryReplay::Open(narrow_request));
        Check(reader->PlanCamera(CameraSettings()));
        double narrowest = 1e9;
        for (const auto& camera : reader->camera_plan())
          if (camera)
            narrowest = std::min<double>(narrowest, camera->width);
        Check(narrowest >= 40 - 1e-3 && narrowest < 47, "the planned frame closes in as far as the narrowest recorded");
      }
      {
        // A frame with a play target and no recorded Program frame is planned and does not count towards the
        // zoom. Here the recording has no Program frame for the middle third, where the play is small and its
        // planned frames narrow: counted, they would widen every other frame.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "partial.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "partial.db").string(), true);
          db.Exec("DELETE FROM cameras WHERE role='program' AND sample_id BETWEEN 41 AND 80"); // frames 40 to 79
        }
        ReplayRequest partial_request = plan_request;
        partial_request.selection.database = "partial.db";
        auto reader = Take(TelemetryReplay::Open(partial_request));
        Check(reader->PlanCamera(CameraSettings()));
        const auto plan = reader->camera_plan();
        double sum = 0;
        for (size_t frame = 2; frame < 120; ++frame) {
          Check(plan.at(frame).has_value(), "a frame without a recorded Program frame is planned all the same");
          if (frame < 40 || frame >= 80)
            sum += std::log(plan.at(frame)->width);
        }
        const double kept = std::exp((38 * std::log(48.0) + 40 * std::log(64.0)) / 78);
        Check(
            std::abs(std::exp(sum / 78) / kept - 1) < 0.01,
            "the recorded zoom is kept over the frames that have a recorded Program frame");
      }
      {
        // A frame with a recorded Program frame and no play target is not planned, and its Program frame counts
        // for nothing. The play tracker stores the two boxes of a frame together, so no recording of its own has
        // such a frame; this holds the reader to a database that has. Here the last ten frames lose their play
        // target and their Program frame is 20 wide, less than half of any other's: it is not the narrowest the
        // plan may come down to, which the small play would bring it down to, and not part of the recorded zoom.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "untargeted.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "untargeted.db").string(), true);
          db.Exec("DELETE FROM cameras WHERE role='fast' AND sample_id BETWEEN 111 AND 120"); // frames 110 to 119
          db.Exec("UPDATE cameras SET width=20, height=11.25 WHERE role='program' AND sample_id BETWEEN 111 AND 120");
        }
        ReplayRequest untargeted_request = plan_request;
        untargeted_request.selection.database = "untargeted.db";
        auto reader = Take(TelemetryReplay::Open(untargeted_request));
        Check(reader->PlanCamera(CameraSettings()));
        const auto plan = reader->camera_plan();
        double sum = 0, narrowest = 1e9;
        for (size_t frame = 2; frame < 110; ++frame) {
          Check(plan.at(frame).has_value(), "a frame with a play target is planned");
          sum += std::log(plan.at(frame)->width);
          narrowest = std::min<double>(narrowest, plan.at(frame)->width);
        }
        for (size_t frame = 110; frame < 120; ++frame)
          Check(!plan.at(frame), "a frame with a Program frame and no play target has no planned camera");
        Check(narrowest >= 48 - 1e-3, "a Program frame without a play target is not the narrowest a plan comes to");
        const double kept = std::exp((58 * std::log(48.0) + 50 * std::log(64.0)) / 108);
        Check(std::abs(std::exp(sum / 108) / kept - 1) < 0.01, "and is no part of the recorded zoom");
      }
      {
        // A recording at exactly a thousand frames a second, the most a plan takes, is planned. Its frames'
        // times are rounded: the stretch from frame 3 to the last, 116 thousandths of a second, reads a hair
        // shorter than that, so its rate reads above a thousand, as a quotient and as a product.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "thousand.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "thousand.db").string(), true);
          db.Exec("UPDATE frames SET pts_ns=source_frame*1000000");
          db.Exec("DELETE FROM cameras WHERE sample_id=3"); // frame 2: the stretch begins at frame 3
        }
        const double length = 119 * 1000000 / 1e9 - 3 * 1000000 / 1e9;
        Check(116 / length > 1000 && !(116 <= 1000 * length), "the stretch reads shorter than it is");
        ReplayRequest thousand_request = plan_request;
        thousand_request.selection.database = "thousand.db";
        auto reader = Take(TelemetryReplay::Open(thousand_request));
        Check(reader->PlanCamera(CameraSettings()));
        Check(reader->camera_planned() && reader->camera_plan().at(60).has_value(), "a thousand frames a second plan");
      }
      // What cannot be planned from, and what the refusal says.
      const auto refuses = [&](const char* change, const char* why, const char* says = nullptr) {
        // A changed copy of the database beside the same camera files.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "changed.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "changed.db").string(), true);
          db.Exec(change);
        }
        ReplayRequest request = plan_request;
        request.selection.database = "changed.db";
        auto reader = Take(TelemetryReplay::Open(request));
        const auto refused = reader->PlanCamera(CameraSettings());
        Check(!refused.ok() && !reader->camera_planned(), why);
        Check(!says || refused.message().find(says) != std::string::npos, why);
      };
      refuses("UPDATE replay_frames SET arena_right=150 WHERE sample_id=60", "an arena that changes");
      refuses("DELETE FROM cameras", "a recording without camera rows");
      refuses("DELETE FROM cameras WHERE role='program'", "a recording without its Program camera");
      refuses(
          "UPDATE cameras SET height=30 WHERE role='program' AND sample_id=60", "a Program frame that changes shape");
      refuses(
          "UPDATE cameras SET width=0 WHERE role='fast' AND sample_id=60",
          "a play target that is no box",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET left=9e999 WHERE role='fast' AND sample_id=60",
          "a play target that is not finite",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET height=9e999 WHERE role='fast' AND sample_id=60",
          "a play target of no finite size",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET top=-9e999 WHERE role='program' AND sample_id=60",
          "a Program frame that is not finite",
          "invalid camera box");
      refuses("UPDATE replay_frames SET arena_right=arena_left", "an arena that is empty", "camera arena");
      refuses("UPDATE replay_frames SET arena_bottom=arena_top", "an arena of no height", "camera arena");
      // Ten thousand frames a second: more than a plan takes.
      refuses(
          "UPDATE frames SET pts_ns=source_frame*100000",
          "frames closer together than any frame rate",
          "camera plan failed");
    }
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
