#include "hstream/src/libs/recording/TelemetryReplayFixture.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

using namespace hm::recording;
using namespace hm::recording::testing;

static void Check(bool ok, const std::string& why) {
  if (!ok)
    throw std::runtime_error(why);
}
static std::string Show(double value) {
  std::ostringstream text;
  text << value;
  return text.str();
}

// The fastest pan, tilt and zoom of a plan between two successive recorded frames, as shares of the settings'
// fastest, on the recording's own times. A step's frame width is the mean of its two frames' widths.
struct PlannedSpeeds {
  double pan = 0, tilt = 0, zoom = 0;
};
// A recording whose play moves faster across or down the arena than its camera may: the play runs ahead of its
// frame, so its box is not held inside the frame along that way.
enum class Outruns { kNeither, kAcross, kDown };

// Every plan this test makes comes through here; a recording that cannot be planned is given to PlanCamera
// itself. The recording's rows are read here a second time, by themselves: each frame's time and play target, the
// arena and the recorded Program frame's shape. The plan is held to them:
//   - a planned frame for each frame that has a play target, and for no other;
//   - each planned frame finite, inside the recording's arena and of the recorded Program frame's shape;
//   - the play target's box of the same frame inside its planned frame. The planner's corridor puts it there
//     where the frame is wide and high enough to hold the box, the box is inside the arena and the play moves no
//     faster than the camera may. All three are so in these recordings but for two, whose play outruns its
//     camera across or down the arena: their boxes are held along the other way only. The ease, which rounds a
//     path where it bends and can carry it a little way out of its corridor, takes no box out of its frame here;
//   - from one planned frame to the next, a pan, a tilt and a zoom no faster than the settings' fastest, on the
//     recording's own times.
// A planned frame is kept in single precision, which moves a coordinate by up to half a unit in its last place.
static PlannedSpeeds Plan(
    TelemetryReplay& reader,
    const ReplayRequest& request,
    const hm::tracking::LookAheadSettings& settings,
    Outruns outruns = Outruns::kNeither) {
  Check(reader.PlanCamera(settings));
  const auto plan = reader.camera_plan();
  Database db((request.game / request.selection.database).string());
  Statement arena_row(
      db.get(), "SELECT DISTINCT arena_left,arena_top,arena_right,arena_bottom FROM replay_frames WHERE run_id=?");
  arena_row.Bind(1, reader.run_id());
  Check(arena_row.Next(), "the recording has an arena");
  const hm::tracking::CameraBox arena{arena_row.Real(0), arena_row.Real(1), arena_row.Real(2), arena_row.Real(3)};
  Check(!arena_row.Next(), "and one only");
  Statement shape_row(
      db.get(), "SELECT width/height FROM cameras WHERE run_id=? AND role='program' ORDER BY sample_id LIMIT 1");
  shape_row.Bind(1, reader.run_id());
  Check(shape_row.Next(), "the recording has a Program frame");
  const double aspect = shape_row.Real(0);
  struct Recorded {
    int64_t pts_ns = 0;
    std::optional<hm::tracking::CameraBox> target;
  };
  std::vector<Recorded> frames;
  Statement rows(
      db.get(),
      "SELECT f.pts_ns,c.left,c.top,c.width,c.height FROM frames f LEFT JOIN cameras c "
      "ON c.run_id=f.run_id AND c.sample_id=f.sample_id AND c.role='fast' WHERE f.run_id=? ORDER BY f.source_frame");
  rows.Bind(1, reader.run_id());
  while (rows.Next()) {
    Recorded frame;
    frame.pts_ns = rows.Int(0);
    if (!rows.IsNull(1))
      frame.target =
          hm::tracking::CameraBox{rows.Real(1), rows.Real(2), rows.Real(1) + rows.Real(3), rows.Real(2) + rows.Real(4)};
    frames.push_back(frame);
  }
  Check(plan.size() == frames.size(), "the plan has a place for each recorded frame");
  // What single precision can move a coordinate of a frame in this arena by, or the sum of two of them.
  const double precision = std::numeric_limits<float>::epsilon();
  const double rounding =
      precision * std::max({std::abs(arena.left), std::abs(arena.top), std::abs(arena.right), std::abs(arena.bottom)});
  PlannedSpeeds speeds;
  for (size_t f = 0; f < plan.size(); ++f) {
    const std::string at = ", frame " + Show(static_cast<double>(f)) + " of " + request.selection.database;
    Check(
        plan[f].has_value() == frames[f].target.has_value(),
        "a planned frame where the recording has a play target, and nowhere else" + at);
    if (!plan[f])
      continue;
    const auto& camera = *plan[f];
    const auto& target = *frames[f].target;
    const double right = static_cast<double>(camera.left) + camera.width;
    const double bottom = static_cast<double>(camera.top) + camera.height;
    Check(
        std::isfinite(camera.left) && std::isfinite(camera.top) && std::isfinite(camera.width) &&
            std::isfinite(camera.height) && camera.width > 0 && camera.height > 0,
        "a planned frame is a box of finite numbers" + at);
    Check(
        camera.left >= arena.left - rounding && camera.top >= arena.top - rounding && right <= arena.right + rounding &&
            bottom <= arena.bottom + rounding,
        "a planned frame stays in the recording's arena" + at);
    Check(
        std::abs(camera.width / camera.height / aspect - 1) <= 2 * precision,
        "a planned frame has the recorded Program frame's shape" + at);
    if (outruns != Outruns::kAcross)
      Check(
          camera.left <= target.left + rounding && target.right <= right + rounding,
          "the recorded play target is inside its planned frame, across the arena" + at + ": " +
              Show(std::max(camera.left - target.left, target.right - right)) + " px outside");
    if (outruns != Outruns::kDown)
      Check(
          camera.top <= target.top + rounding && target.bottom <= bottom + rounding,
          "the recorded play target is inside its planned frame, down the arena" + at + ": " +
              Show(std::max(camera.top - target.top, target.bottom - bottom)) + " px outside");
    if (!f || !plan[f - 1])
      continue;
    // The step from the frame before, in the recording's own seconds.
    const auto& before = *plan[f - 1];
    const double seconds = static_cast<double>(frames[f].pts_ns - frames[f - 1].pts_ns) / 1e9;
    const double width = 0.5 * (static_cast<double>(camera.width) + before.width);
    const double pan = std::abs(camera.left + camera.width / 2.0 - before.left - before.width / 2.0);
    const double tilt = std::abs(camera.top + camera.height / 2.0 - before.top - before.height / 2.0);
    const double zoom = std::abs(std::log(static_cast<double>(camera.width) / before.width));
    const double furthest = settings.pan_max_speed * width * seconds, most = settings.zoom_max_speed * seconds;
    Check(
        pan <= furthest * (1 + 1e-9) + 2 * rounding,
        "no step pans faster than the fastest pan on the recording's own times" + at + ": " + Show(pan / furthest) +
            " of it");
    Check(
        tilt <= furthest * (1 + 1e-9) + 2 * rounding,
        "no step tilts faster than the fastest pan on the recording's own times" + at + ": " + Show(tilt / furthest) +
            " of it");
    Check(
        zoom <= most * (1 + 1e-9) + precision,
        "no step zooms faster than the fastest zoom on the recording's own times" + at + ": " + Show(zoom / most) +
            " of it");
    speeds.pan = std::max(speeds.pan, pan / furthest);
    speeds.tilt = std::max(speeds.tilt, tilt / furthest);
    speeds.zoom = std::max(speeds.zoom, zoom / most);
  }
  return speeds;
}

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
    {
      auto automatic = YAML::Clone(config);
      auto reuse = automatic["telemetry"]["reuse"];
      reuse["database"] = "";
      Check(!ReadReplaySelection(automatic).ok(), "a run ID without a database must not select Latest");
      reuse["run_id"] = "";
      const auto selection = Take(ReadReplaySelection(automatic));
      Check(
          selection.mode == ReplayMode::kTracks && selection.database.empty(),
          "calibration can read a saved Latest preset without a recording");
      ReplayRequest latest{selection, root, "game", automatic, 1000000000, 1400000000};
      Check(!TelemetryReplay::Open(latest).ok(), "an active Latest preset needs an eligible recording at replay");
      const auto published = root / "game_telemetry-7.sqlite3";
      std::filesystem::copy_file(root / "recording.db", published);
      const std::string uuid = "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA";
      {
        Database db(published.string(), true);
        db.Exec("BEGIN; PRAGMA defer_foreign_keys=ON");
        for (const std::string table : {"runs", "geometries", "frames", "detections", "tracks", "config_events"})
          db.Exec("UPDATE " + table + " SET run_id='" + uuid + "'");
        db.Exec("COMMIT");
      }
      std::filesystem::copy_file(root / "recording.db", root / "game_telemetry--lookahead-8.db");
      Check(Take(TelemetryReplay::Open(latest))->run_id() == uuid, "direct Program resolves the exact unplanned run");
      const auto duplicate = root / "game_telemetry--other-7.db";
      std::filesystem::copy_file(published, duplicate);
      Check(!TelemetryReplay::Open(latest).ok(), "an ambiguous generation cannot satisfy Latest");
      std::filesystem::remove(duplicate);
      std::filesystem::copy_file(root / "recording.db", root / "game_telemetry-9.db");
      Check(!TelemetryReplay::Open(latest).ok(), "a malformed newest UUID cannot silently select an older replay");
    }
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
        Plan(*planned, plan_request, settings);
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
        Plan(*whole, plan_request, CameraSettings());
        ReplayRequest clip_request = plan_request;
        clip_request.start_ns = 4000000000;
        auto clip = Take(TelemetryReplay::Open(clip_request));
        Plan(*clip, clip_request, CameraSettings());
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
        const ReplayRequest shaped_request{
            Take(ReadReplaySelection(config)), shaped_root, "game", config, 1000000000, {}};
        auto reader = Take(TelemetryReplay::Open(shaped_request));
        Plan(*reader, shaped_request, CameraSettings());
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
          Plan(*reader, active_request, settings);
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
        Plan(*reader, gap_request, CameraSettings());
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
        Plan(*reader, narrow_request, CameraSettings());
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
        Plan(*reader, partial_request, CameraSettings());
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
        Plan(*reader, untargeted_request, CameraSettings());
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
        // On this clock the play crosses 59 px of the arena in 0.116 s, 500 px a second where a pan may go 27 at
        // most: the play runs ahead of its frame, and its box is held down the arena only.
        Plan(*reader, thousand_request, CameraSettings(), Outruns::kAcross);
        Check(reader->camera_planned() && reader->camera_plan().at(60).has_value(), "a thousand frames a second plan");
      }
      {
        // A recording whose play drops down the arena faster than a tilt may follow: 30 px in the six tenths of a
        // second from frame 90, 50 px a second, where a frame 60 wide may tilt 27 px a second. The planned tilt
        // keeps to its fastest speed on the recording's own times, which every plan is held to, and goes as fast
        // as that. The play runs ahead of its frame meanwhile, and its box is held across the arena only.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "falls.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "falls.db").string(), true);
          db.Exec("UPDATE cameras SET top=top+5*(sample_id-91) WHERE sample_id BETWEEN 92 AND 97"); // frames 91 to 96
          db.Exec("UPDATE cameras SET top=top+30 WHERE sample_id>97");
        }
        ReplayRequest falls_request = plan_request;
        falls_request.selection.database = "falls.db";
        auto reader = Take(TelemetryReplay::Open(falls_request));
        const auto speeds = Plan(*reader, falls_request, CameraSettings(), Outruns::kDown);
        Check(
            speeds.tilt > 0.9,
            "a play that drops faster than a tilt may is followed at the tilt's fastest speed: " + Show(speeds.tilt) +
                " of it");
        const auto rested = reader->camera_plan().at(110);
        Check(std::abs(rested->top + rested->height / 2 - 70) < 5, "and the frame comes to rest where the play went");
      }
      for (const bool far : {false, true}) {
        // A recording whose play target, 30 by 20 throughout, stands in a corner of the arena: the top left one,
        // and in another recording the bottom right one. A frame that holds it there has two of its sides on the
        // arena's. Every plan is held to the recording's arena, and these two come to each of its four edges, at
        // every frame.
        const std::string name = far ? "bottom-right.db" : "top-left.db";
        std::filesystem::copy_file(
            planned_root / "recording.db", planned_root / name, std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / name).string(), true);
          db.Exec(
              std::string("UPDATE cameras SET width=30,height=20,left=") + (far ? "130" : "0") +
              ",top=" + (far ? "70" : "0") + " WHERE role='fast'");
        }
        ReplayRequest corner_request = plan_request;
        corner_request.selection.database = name;
        auto reader = Take(TelemetryReplay::Open(corner_request));
        Plan(*reader, corner_request, CameraSettings());
        for (const auto& camera : reader->camera_plan()) {
          if (!camera)
            continue;
          const double across = far ? camera->left + camera->width - 160.0 : camera->left;
          const double down = far ? camera->top + camera->height - 90.0 : camera->top;
          Check(
              std::abs(across) < 1e-4 && std::abs(down) < 1e-4,
              "a play target in a corner of the arena is framed by a frame in that corner, in " + name + ": " +
                  Show(across) + " and " + Show(down) + " px from it");
        }
      }
      {
        // A recording whose play target stands, 60 across the arena and 40 down it, and changes size as before.
        // Its hold zone and its box leave the frame's centre as much room on one side of the target's as on the
        // other, and a frame that stands does so in the middle of its room: every planned frame is centred on the
        // recorded play target, across and down, as nearly as a frame is kept.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "stands.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "stands.db").string(), true);
          db.Exec("UPDATE cameras SET left=60-width/2");
        }
        ReplayRequest stands_request = plan_request;
        stands_request.selection.database = "stands.db";
        auto reader = Take(TelemetryReplay::Open(stands_request));
        Plan(*reader, stands_request, CameraSettings());
        for (const auto& camera : reader->camera_plan()) {
          if (!camera)
            continue;
          const double across = camera->left + camera->width / 2.0, down = camera->top + camera->height / 2.0;
          Check(
              std::abs(across - 60) < 1e-3 && std::abs(down - 40) < 1e-3,
              "a play target that stands is framed about its own centre: " + Show(across) + " across and " +
                  Show(down) + " down");
        }
      }
      {
        // A recording whose play target is an empty box for a few frames. The policy's fast box shrinks at its own
        // speed, and where a step would take one edge past the other the engine leaves it on that edge until it
        // grows again, with no width where its width has no minimum: the recording of a whole game had two such
        // frames, one after the other, and could not be planned. Here the play target has no width at frames 60
        // and 61, no height at frame 80 and neither at frame 100, each about the centre it had. Every one of
        // them is planned, in one stretch with the frames around it, and is inside its planned frame, which the
        // helper holds every plan to.
        std::filesystem::copy_file(
            planned_root / "recording.db",
            planned_root / "empty-target.db",
            std::filesystem::copy_options::overwrite_existing);
        {
          Database db((planned_root / "empty-target.db").string(), true);
          db.Exec("UPDATE cameras SET left=left+width/2, width=0 WHERE role='fast' AND sample_id IN (61,62,101)");
          db.Exec("UPDATE cameras SET top=top+height/2, height=0 WHERE role='fast' AND sample_id IN (81,101)");
        }
        ReplayRequest empty_request = plan_request;
        empty_request.selection.database = "empty-target.db";
        auto reader = Take(TelemetryReplay::Open(empty_request));
        Plan(*reader, empty_request, CameraSettings());
        const auto plan = reader->camera_plan();
        for (size_t frame = 2; frame < 120; ++frame)
          Check(plan.at(frame).has_value(), "a frame whose play target is an empty box is planned with the others");
        // An empty target asks for no more than the box it was: its planned frame is no wider, to a hundredth.
        auto whole = Take(TelemetryReplay::Open(plan_request));
        Plan(*whole, plan_request, CameraSettings());
        const auto reference = whole->camera_plan();
        for (const size_t frame : {60, 61, 80, 100})
          Check(
              plan.at(frame)->width <= reference.at(frame)->width * 1.01,
              "a frame around an empty play target is no wider than the one around the box it was: " +
                  Show(plan.at(frame)->width) + " against " + Show(reference.at(frame)->width) + " at frame " +
                  Show(static_cast<double>(frame)));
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
          "UPDATE cameras SET width=-1 WHERE role='fast' AND sample_id=60",
          "a play target of less than no width",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET height=-1 WHERE role='fast' AND sample_id=60",
          "a play target of less than no height",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET width=0 WHERE role='program' AND sample_id=60",
          "a Program frame of no width",
          "invalid camera box");
      refuses(
          "UPDATE cameras SET height=0 WHERE role='program' AND sample_id=60",
          "a Program frame of no height",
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
