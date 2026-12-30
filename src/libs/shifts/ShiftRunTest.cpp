// The pass over a run's telemetry database, on a made-up run written from the recording library's schema:
// the header and each refusal of it, the boxes of the instants and of the grid, each look's velocity from
// the id's earliest and latest box in reach, cameras and rotations.
#include "hstream/src/libs/shifts/ShiftRun.h"

#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <string>

#include "src/libs/shifts/testdata/ShiftScanGame.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

bool Same(const CanvasBox& a, const CanvasBox& b) {
  return a.left == b.left && a.top == b.top && a.width == b.width && a.height == b.height;
}

void Refused(const fs::path& root, const MadeUpRun& run, const std::string& run_id, const std::string& message) {
  const fs::path file = root / "refused.db";
  WriteRunDatabase(file, run);
  const auto reader = RunReader::Open(file, run_id);
  Check(
      absl::IsFailedPrecondition(reader.status()) && reader.status().message() == file.string() + message,
      "refused with `" + message + "`: " + std::string(reader.status().message()));
}

void Header(const fs::path& root) {
  MadeUpRun run;
  run.samples = 121;
  run.launch = MadeUpLaunch();
  const fs::path file = root / "game-a_telemetry-3.db";
  WriteRunDatabase(file, run);
  const auto reader = RunReader::Open(file, "");
  Check(reader.ok(), "a run's database opens: " + std::string(reader.status().message()));
  if (!reader.ok())
    return;
  const RunHeader& header = (*reader)->header();
  Check(header.run_id == run.run_id && header.game_id == "game-a", "the run and the game it records");
  Check(
      header.samples() == 121 && header.pts_ns[0] == 0 && header.pts_ns[120] == run.pts_ns(121), "every sample's time");
  Check(
      header.frame_period_ns == 33333333,
      "the median time between two samples: " + std::to_string(header.frame_period_ns));
  Check(header.canvas_width == 4000 && header.canvas_height == 1200, "the canvas");
  Check(header.launch == run.launch && header.notes.empty(), "the launch it archived");
  const auto named = RunReader::Open(file, run.run_id);
  Check(named.ok() && (*named)->header().samples() == 121, "the run by its id");

  const auto absent = RunReader::Open(root / "nothing.db", "");
  Check(
      absl::IsNotFound(absent.status()) &&
          absent.status().message() == (root / "nothing.db").string() + " is not there",
      "a database that is not there: " + std::string(absent.status().message()));
  {
    const fs::path other = root / "other.db";
    sqlite3* db = nullptr;
    sqlite3_open(other.c_str(), &db);
    Sql(db, "PRAGMA application_id = 7; CREATE TABLE runs (run_id TEXT)");
    sqlite3_close(db);
    const auto wrong = RunReader::Open(other, "");
    Check(
        absl::IsDataLoss(wrong.status()) &&
            wrong.status().message() ==
                other.string() +
                    " cannot be read as a telemetry database: Unsupported hockey telemetry database schema",
        "a database of another kind: " + std::string(wrong.status().message()));
  }

  Refused(root, run, "0f000000-0000-4000-8000-00000000000f", " holds no run 0f000000-0000-4000-8000-00000000000f");
  MadeUpRun two = run;
  two.second_run = true;
  Refused(root, two, "", " holds 2 completed runs: a scan takes a database of one run");
  Refused(root, two, run.run_id, " holds 2 completed runs: a scan takes a database of one run");
  two.second_run_completed = false;
  {
    const fs::path file2 = root / "second-unfinished.db";
    WriteRunDatabase(file2, two);
    Check(RunReader::Open(file2, "").ok(), "a second run that did not complete does not count");
    const auto unfinished = RunReader::Open(file2, "0f000000-0000-4000-8000-000000000002");
    Check(
        absl::IsFailedPrecondition(unfinished.status()) &&
            unfinished.status().message() ==
                file2.string() + ": the run 0f000000-0000-4000-8000-000000000002 did not complete",
        "a run that did not complete is not scanned: " + std::string(unfinished.status().message()));
  }
  MadeUpRun sought = run;
  sought.sought_at_sample = 40;
  Refused(
      root,
      sought,
      "",
      ": the run was sought, reset or changed its source at sample 40: a scan takes a run of one piece");
  MadeUpRun none = run;
  none.launch.clear();
  {
    const fs::path file3 = root / "no-launch.db";
    WriteRunDatabase(file3, none);
    const auto without = RunReader::Open(file3, "");
    Check(
        without.ok() && (*without)->header().launch.empty() &&
            (*without)->header().notes == std::vector<std::string>{"the run archived no launch configuration"},
        "a run that archived no launch says so");
  }
  // Rows that a run's database rules in and a scan does not take, made by hand behind a written database.
  const auto damaged = [&](const std::string& sql, const std::string& message) {
    const fs::path file4 = root / "damaged.db";
    WriteRunDatabase(file4, run);
    sqlite3* db = nullptr;
    sqlite3_open(file4.c_str(), &db);
    Sql(db, "PRAGMA foreign_keys=OFF; " + sql);
    sqlite3_close(db);
    const auto opened = RunReader::Open(file4, "");
    Check(
        absl::IsFailedPrecondition(opened.status()) && opened.status().message() == file4.string() + message,
        "after `" + sql + "`: " + std::string(opened.status().message()));
  };
  damaged(
      "DELETE FROM frames WHERE sample_id=50",
      ": the run's samples are not numbered 1, 2, 3 and so on: sample 51 stands where 50 should");
  damaged(
      "DELETE FROM frames WHERE sample_id=1",
      ": the run's samples are not numbered 1, 2, 3 and so on: sample 2 stands where 1 should");
  damaged("UPDATE frames SET pts_ns=NULL WHERE sample_id=7", ": sample 7 has no time after the sample before it");
  // The first sample has no sample before it, and no time is no time there too.
  damaged("UPDATE frames SET pts_ns=NULL WHERE sample_id=1", ": sample 1 has no time after the sample before it");
  damaged(
      "UPDATE frames SET pts_ns=pts_ns-40000000 WHERE sample_id=7",
      ": sample 7 has no time after the sample before it");
  damaged(
      "UPDATE frames SET reset_epoch=2 WHERE sample_id>=9",
      ": the run was sought, reset or changed its source at sample 9: a scan takes a run of one piece");
  damaged(
      "UPDATE frames SET source_id=1 WHERE sample_id>=10",
      ": the run was sought, reset or changed its source at sample 10: a scan takes a run of one piece");
  damaged(
      "INSERT INTO geometries SELECT run_id,2,width,height,coordinate_space,revision,NULL,NULL,NULL,mask_to_tracking "
      "FROM "
      "geometries; UPDATE frames SET geometry_id=2 WHERE sample_id>=11",
      ": the run's canvas changes at sample 11: a scan takes one canvas");
  damaged("DELETE FROM frames WHERE sample_id>1", ": the run has fewer than two samples");
  damaged("UPDATE runs SET sample_count=120", ": the run states 120 samples and holds 121");
  damaged("DELETE FROM geometries", ": the run states no canvas");
  // A canvas without a width or a height, which the schema's own rule keeps out of a database it wrote.
  damaged("PRAGMA ignore_check_constraints=ON; UPDATE geometries SET width=0", ": the run states no canvas");
  damaged("PRAGMA ignore_check_constraints=ON; UPDATE geometries SET height=0", ": the run states no canvas");
  damaged("UPDATE runs SET completed=0", " holds no completed run");
  damaged(
      "INSERT INTO config_events SELECT run_id,9,1,kind,key,value,artifact_name,artifact_contents FROM config_events "
      "WHERE kind='run-configuration'; DELETE FROM frames WHERE sample_id>1",
      ": the run has fewer than two samples");
  {
    const fs::path file5 = root / "two-launches.db";
    WriteRunDatabase(file5, run);
    sqlite3* db = nullptr;
    sqlite3_open(file5.c_str(), &db);
    Sql(db,
        "INSERT INTO config_events SELECT run_id,9,1,kind,key,value,artifact_name,artifact_contents FROM config_events "
        "WHERE kind='run-configuration'");
    sqlite3_close(db);
    const auto opened = RunReader::Open(file5, "");
    Check(
        opened.ok() && (*opened)->header().launch.empty() &&
            (*opened)->header().notes ==
                std::vector<std::string>{"the run archived more than one launch configuration: none of them is used"},
        "a run that archived two launches uses neither");
  }
}

void Tracks(const fs::path& root) {
  MadeUpRun run;
  run.samples = 301;
  run.samples_without_camera = {46};
  const fs::path file = root / "tracks.db";
  WriteRunDatabase(file, run);
  auto reader = RunReader::Open(file, "");
  if (!reader.ok()) {
    Check(false, "the database opens: " + std::string(reader.status().message()));
    return;
  }
  // Instants at samples 1, 16, 31, ...; the grid at 1, 4, 7, ... as a run of this rate has it.
  std::vector<int64_t> instants, grid;
  for (int64_t sample = 1; sample <= 301; sample += 15)
    instants.push_back(sample);
  for (int64_t sample = 1; sample <= 301; sample += 3)
    grid.push_back(sample);
  int64_t told = 0, last_told = 0;
  const auto tracks = (*reader)->ReadTracks(
      instants,
      grid,
      [&](int64_t sample) {
        ++told;
        last_told = sample;
      },
      {});
  Check(tracks.ok(), "the tracks are read: " + std::string(tracks.status().message()));
  if (!tracks.ok())
    return;
  Check(tracks->track_rows == 301 * 9, "every row was passed over");
  Check(told >= 1 && last_told <= 301, "the pass says how far it is");
  Check(
      tracks->instants.size() == instants.size() && tracks->looks.size() == instants.size() * 9,
      "nine looks an instant");
  Check(tracks->first_camera_sample == 3, "the first sample with a Program camera");
  const int64_t reach = VelocityReach((*reader)->header().frame_period_ns);
  Check(reach == 8, "a quarter of a second is 8 samples at 30 frames a second");
  size_t at = 0;
  for (size_t k = 0; k < tracks->instants.size(); ++k) {
    const RunInstant& instant = tracks->instants[k];
    const int sample = static_cast<int>(instants[k]);
    const std::string row = "instant " + std::to_string(k) + " (sample " + std::to_string(sample) + ")";
    Check(instant.sample_id == sample && instant.first_look == at && instant.looks == 9, row + ": its looks' place");
    Check(instant.has_camera == run.has_camera(sample), row + ": whether it has a camera");
    if (instant.has_camera)
      Check(Same(instant.camera, run.camera(sample)), row + ": the Program camera's row, not another camera's");
    Check(instant.has_rotation && instant.edge_left == 0 && instant.edge_right == 0, row + ": its rotation row");
    for (int place = 0; place < 9; ++place) {
      const RunLook& look = tracks->looks[at + static_cast<size_t>(place)];
      const bool marker = place == 8;
      const uint64_t id = marker ? run.marker_id(sample) : run.skater_id(place);
      const CanvasBox box = marker ? run.marker(sample) : run.skater(place, sample);
      Check(look.track_id == id && look.class_id == 0 && Same(look.box, box), row + ": look " + std::to_string(place));
      Check(look.score == static_cast<float>(marker ? 0.75 : 0.5 + 0.0625 * place), row + ": its score");
      // The velocity: the id's earliest and latest box within reach of the instant. A skater has a box at
      // every sample; the marker's id changes with the sample's parity.
      int earliest = std::max(1, sample - static_cast<int>(reach)),
          latest = std::min(run.samples, sample + static_cast<int>(reach));
      if (marker) {
        earliest += (earliest % 2) != (sample % 2);
        latest -= (latest % 2) != (sample % 2);
      }
      const LookVelocity wanted = VelocityBetween(
          marker ? run.marker(earliest) : run.skater(place, earliest),
          run.pts_ns(earliest),
          marker ? run.marker(latest) : run.skater(place, latest),
          run.pts_ns(latest),
          box);
      Check(
          look.velocity.x == wanted.x && look.velocity.y == wanted.y && look.velocity.dt == wanted.dt &&
              look.velocity.speed_heights == wanted.speed_heights && wanted.dt > 0,
          row + ": the velocity of look " + std::to_string(place));
    }
    at += 9;
  }
  // The grid's boxes, as the evidence keeps them.
  Check(tracks->grid.size() == grid.size() * 9, "nine boxes a grid sample");
  bool grid_right = tracks->grid.size() == grid.size() * 9;
  for (size_t i = 0; grid_right && i < tracks->grid.size(); ++i) {
    const EvidenceTrack& track = tracks->grid[i];
    const int sample = static_cast<int>(grid[i / 9]), place = static_cast<int>(i % 9);
    const CanvasBox box = place == 8 ? run.marker(sample) : run.skater(place, sample);
    grid_right = track.sample_id == sample && track.ordinal == place && track.pts_ns == run.pts_ns(sample) &&
        track.track_id == (place == 8 ? run.marker_id(sample) : run.skater_id(place)) && track.class_id == 0 &&
        track.left == static_cast<double>(static_cast<float>(box.left)) &&
        track.top == static_cast<double>(static_cast<float>(box.top)) && track.width == box.width &&
        track.height == box.height && track.score == (place == 8 ? 0.75 : 0.5 + 0.0625 * place);
  }
  Check(grid_right, "each as single precision holds it, with its sample's time and its score");

  // No instants and no grid; instants that are no samples; a stop.
  const auto nothing = (*reader)->ReadTracks({}, {}, {}, {});
  Check(
      nothing.ok() && nothing->looks.empty() && nothing->grid.empty() && nothing->first_camera_sample == 3,
      "nothing asked, nothing read");
  for (const std::vector<int64_t>& bad : {std::vector<int64_t>{0}, {302}, {5, 5}, {9, 4}}) {
    const auto as_instants = (*reader)->ReadTracks(bad, {}, {}, {});
    const auto as_grid = (*reader)->ReadTracks({}, bad, {}, {});
    Check(
        absl::IsInvalidArgument(as_instants.status()) &&
            as_instants.status().message() == "the instants are not ascending samples of the run" &&
            absl::IsInvalidArgument(as_grid.status()) &&
            as_grid.status().message() == "the grid is not ascending samples of the run",
        "samples that are not ascending samples of the run are refused, as instants and as the grid");
  }
  const auto stopped = (*reader)->ReadTracks(instants, grid, {}, [] { return true; });
  Check(
      absl::IsCancelled(stopped.status()) && stopped.status().message() == "stopped while the run's tracks were read",
      "a stop ends the pass: " + std::string(stopped.status().message()));
  // A stop that comes after the tracks, which this run's 2,709 rows are asked about once, ends it too.
  int asked = 0;
  const auto later = (*reader)->ReadTracks(instants, grid, {}, [&] { return ++asked >= 2; });
  Check(
      absl::IsCancelled(later.status()) && later.status().message() == "stopped while the run's cameras were read",
      "a stop after the tracks: " + std::string(later.status().message()));
  // The pass holds the boxes within reach of the instants that wait, not the run's: instants 15 samples apart
  // with a reach of 8 either side are 32 samples of nine boxes at most, of 301.
  Check(
      tracks->most_rows_held > 9 * 16 && tracks->most_rows_held <= 9 * 32,
      "the boxes held at one time: " + std::to_string(tracks->most_rows_held));
  // The last sample and the first: their reach ends at the run's ends.
  const auto ends = (*reader)->ReadTracks({1, 301}, {}, {}, {});
  Check(ends.ok() && ends->looks.size() == 18, "the run's first and last sample");
  if (ends.ok() && ends->looks.size() == 18) {
    const LookVelocity first =
        VelocityBetween(run.skater(1, 1), run.pts_ns(1), run.skater(1, 9), run.pts_ns(9), run.skater(1, 1));
    const LookVelocity last =
        VelocityBetween(run.skater(1, 293), run.pts_ns(293), run.skater(1, 301), run.pts_ns(301), run.skater(1, 301));
    Check(ends->looks[1].velocity.x == first.x && ends->looks[10].velocity.x == last.x, "have the boxes there are");
  }
  // Two instants nearer to each other than a velocity reaches, at the run's end, where both wait for the last
  // box: each look's velocity is from its own instant's reach, though the boxes of the instant before it are
  // still held.
  const auto near = (*reader)->ReadTracks({295, 301}, {}, {}, {});
  Check(near.ok() && near->looks.size() == 18, "two instants six samples apart");
  if (near.ok() && near->looks.size() == 18) {
    const LookVelocity earlier =
        VelocityBetween(run.skater(1, 287), run.pts_ns(287), run.skater(1, 301), run.pts_ns(301), run.skater(1, 295));
    const LookVelocity later =
        VelocityBetween(run.skater(1, 293), run.pts_ns(293), run.skater(1, 301), run.pts_ns(301), run.skater(1, 301));
    Check(
        near->looks[1].velocity.x == earlier.x && near->looks[1].velocity.dt == earlier.dt && earlier.dt > later.dt,
        "the first one's from sample 287 on");
    Check(
        near->looks[10].velocity.x == later.x && near->looks[10].velocity.dt == later.dt,
        "the second one's from sample 293 on: " + std::to_string(near->looks[10].velocity.dt));
  }
  // An instant at a sample without a tracked box has no looks, the instant after it has its own, and the grid
  // has no box of that sample.
  {
    const fs::path empty_file = root / "no-boxes.db";
    WriteRunDatabase(empty_file, run);
    sqlite3* db = nullptr;
    sqlite3_open(empty_file.c_str(), &db);
    Sql(db, "DELETE FROM tracks WHERE sample_id=31; DELETE FROM replay_frames WHERE sample_id=31");
    sqlite3_close(db);
    auto empty = RunReader::Open(empty_file, "");
    const auto read = empty.ok() ? (*empty)->ReadTracks({16, 31, 46}, {28, 31, 34}, {}, {})
                                 : absl::StatusOr<RunTracks>(empty.status());
    Check(
        read.ok() && read->instants.size() == 3 && read->looks.size() == 18 && read->grid.size() == 18,
        "a run with a sample that has no tracked box is read: " + std::string(read.status().message()));
    if (read.ok() && read->instants.size() == 3 && read->looks.size() == 18 && read->grid.size() == 18) {
      Check(
          read->instants[0].first_look == 0 && read->instants[0].looks == 9 && read->instants[1].first_look == 9 &&
              read->instants[1].looks == 0 && read->instants[1].has_camera && read->instants[2].first_look == 9 &&
              read->instants[2].looks == 9,
          "the instant without a box has no looks, and its camera");
      // Its sample has no rotation row either: it has none, whatever the samples before it have.
      Check(
          read->instants[0].has_rotation && !read->instants[1].has_rotation && read->instants[2].has_rotation,
          "an instant whose sample has no rotation row has no rotation");
      Check(
          read->looks[9].track_id == run.skater_id(0) && Same(read->looks[9].box, run.skater(0, 46)),
          "the looks after it are the next instant's");
      Check(
          read->grid[8].sample_id == 28 && read->grid[9].sample_id == 34, "and the grid goes on with the next sample");
    }
    // An instant after the run's last tracked box has no looks either, and the one before it the boxes there are.
    if (empty.ok())
      empty->reset();
    sqlite3_open(empty_file.c_str(), &db);
    Sql(db, "DELETE FROM tracks WHERE sample_id>290");
    sqlite3_close(db);
    auto ending = RunReader::Open(empty_file, "");
    const auto last =
        ending.ok() ? (*ending)->ReadTracks({286, 301}, {}, {}, {}) : absl::StatusOr<RunTracks>(ending.status());
    Check(
        last.ok() && last->instants.size() == 2 && last->looks.size() == 9 && last->instants[1].first_look == 9 &&
            last->instants[1].looks == 0,
        "an instant after the last tracked box has no looks: " + std::string(last.status().message()));
    if (last.ok() && last->looks.size() == 9) {
      const LookVelocity wanted =
          VelocityBetween(run.skater(1, 278), run.pts_ns(278), run.skater(1, 290), run.pts_ns(290), run.skater(1, 286));
      Check(
          last->looks[1].velocity.x == wanted.x && last->looks[1].velocity.dt == wanted.dt,
          "the instant before it has its velocity from the boxes there are");
    }
  }

  // A tracker id that is no number names its sample.
  MadeUpRun bad = run;
  bad.bad_track_id_sample = 20;
  const fs::path bad_file = root / "bad-id.db";
  WriteRunDatabase(bad_file, bad);
  auto bad_reader = RunReader::Open(bad_file, "");
  if (bad_reader.ok()) {
    const auto refused = (*bad_reader)->ReadTracks(instants, grid, {}, {});
    Check(
        absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message() ==
                bad_file.string() + ": a tracker id of sample 20 is no decimal number of 64 bits",
        "a tracker id that is no number: " + std::string(refused.status().message()));
  }
  // Neither is an id of no digits, nor one of 21 digits, whatever number its zeros leave, nor a sign alone,
  // nor a zero with a blank after it.
  for (const char* id : {"", "000000000000000000001", "-", "0 "}) {
    const fs::path odd_file = root / "odd-id.db";
    WriteRunDatabase(odd_file, run);
    sqlite3* db = nullptr;
    sqlite3_open(odd_file.c_str(), &db);
    Sql(db, std::string("UPDATE tracks SET tracking_id='") + id + "' WHERE sample_id=16 AND ordinal=2");
    sqlite3_close(db);
    auto odd = RunReader::Open(odd_file, "");
    const auto refused = odd.ok() ? (*odd)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(odd.status());
    Check(
        absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message() ==
                odd_file.string() + ": a tracker id of sample 16 is no decimal number of 64 bits",
        std::string("a tracker id `") + id + "`: " + std::string(refused.status().message()));
  }
  // A tracked box of a sample the run does not have is refused, and a box's class is kept.
  {
    const fs::path beyond_file = root / "beyond.db";
    WriteRunDatabase(beyond_file, run);
    sqlite3* db = nullptr;
    sqlite3_open(beyond_file.c_str(), &db);
    Sql(db, "UPDATE tracks SET class_id=2 WHERE sample_id=16 AND ordinal=3");
    sqlite3_close(db);
    {
      auto classed = RunReader::Open(beyond_file, "");
      const auto read =
          classed.ok() ? (*classed)->ReadTracks({16}, {16}, {}, {}) : absl::StatusOr<RunTracks>(classed.status());
      Check(
          read.ok() && read->looks[3].class_id == 2 && read->looks[2].class_id == 0 && read->grid[3].class_id == 2,
          "a box's class is kept, in the look and in the grid");
    }
    sqlite3_open(beyond_file.c_str(), &db);
    Sql(db,
        "PRAGMA foreign_keys=OFF; INSERT INTO tracks SELECT run_id, 302, ordinal, tracking_id, left, top, width, "
        "height, score, class_id, attributes_json FROM tracks WHERE sample_id=301 AND ordinal=0");
    sqlite3_close(db);
    auto beyond = RunReader::Open(beyond_file, "");
    const auto refused =
        beyond.ok() ? (*beyond)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(beyond.status());
    Check(
        absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message() ==
                beyond_file.string() + ": a tracked box names sample 302, which is not the run's or out of order",
        "a tracked box of a sample past the run's last: " + std::string(refused.status().message()));
    // And so is one of a sample before the run's first. The reader goes before the file is changed again.
    if (beyond.ok())
      beyond->reset();
    sqlite3_open(beyond_file.c_str(), &db);
    Sql(db, "PRAGMA foreign_keys=OFF; UPDATE tracks SET sample_id=0 WHERE sample_id=302");
    sqlite3_close(db);
    auto before = RunReader::Open(beyond_file, "");
    const auto early =
        before.ok() ? (*before)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(before.status());
    Check(
        absl::IsFailedPrecondition(early.status()) &&
            early.status().message() ==
                beyond_file.string() + ": a tracked box names sample 0, which is not the run's or out of order",
        "a tracked box of a sample before the run's first: " + std::string(early.status().message()));
  }
  // A run that began after a seek, on its second source: its epoch and its source are what they are at its
  // first sample, and a run of one piece all the same.
  {
    MadeUpRun later = run;
    later.seek_epoch = 5;
    later.source_id = 2;
    const fs::path later_file = root / "later.db";
    WriteRunDatabase(later_file, later);
    const auto opened = RunReader::Open(later_file, "");
    Check(opened.ok(), "a run whose seek epoch and source are not 0: " + std::string(opened.status().message()));
  }
  // The reader pins what it reads: while it lives, nobody else changes the database under its pass.
  {
    const fs::path pinned_file = root / "pinned.db";
    WriteRunDatabase(pinned_file, run);
    auto pinned = RunReader::Open(pinned_file, "");
    Check(pinned.ok(), "the run opens");
    sqlite3* db = nullptr;
    sqlite3_open(pinned_file.c_str(), &db);
    const int changed = sqlite3_exec(db, "UPDATE runs SET producer = 'another'", nullptr, nullptr, nullptr);
    Check(changed == SQLITE_BUSY, "a change beside an open reader is turned away: " + std::to_string(changed));
    sqlite3_close(db);
    pinned->reset();
    sqlite3_open(pinned_file.c_str(), &db);
    Check(
        sqlite3_exec(db, "UPDATE runs SET producer = 'another'", nullptr, nullptr, nullptr) == SQLITE_OK,
        "and taken when the reader has gone");
    sqlite3_close(db);
  }
  // An id of all 64 bits is kept; one bit more is refused.
  {
    const fs::path wide_file = root / "wide-id.db";
    WriteRunDatabase(wide_file, run);
    sqlite3* db = nullptr;
    sqlite3_open(wide_file.c_str(), &db);
    Sql(db, "UPDATE tracks SET tracking_id='18446744073709551615' WHERE sample_id=16 AND ordinal=2");
    sqlite3_close(db);
    {
      // The reader holds its read transaction while it lives: it goes before the file is changed again.
      auto wide = RunReader::Open(wide_file, "");
      const auto read = wide.ok() ? (*wide)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(wide.status());
      Check(read.ok() && read->looks[2].track_id == UINT64_MAX, "an id of all 64 bits");
      Check(
          read.ok() && read->looks[2].velocity.dt == 0 && std::isnan(read->looks[2].velocity.x),
          "an id seen once has no velocity");
    }
    sqlite3_open(wide_file.c_str(), &db);
    Sql(db, "UPDATE tracks SET tracking_id='18446744073709551616' WHERE sample_id=16 AND ordinal=2");
    sqlite3_close(db);
    auto wider = RunReader::Open(wide_file, "");
    Check(
        wider.ok() && absl::IsFailedPrecondition((*wider)->ReadTracks({16}, {}, {}, {}).status()),
        "one more than 64 bits hold is refused");
  }
  // The rotation of each edge, as the run states the two.
  {
    MadeUpRun turned = run;
    turned.edge_left = 2.0;
    turned.edge_right = -1.5;
    const fs::path turned_file = root / "turned.db";
    WriteRunDatabase(turned_file, turned);
    auto opened = RunReader::Open(turned_file, "");
    const auto read =
        opened.ok() ? (*opened)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(opened.status());
    Check(
        read.ok() && read->instants[0].has_rotation && read->instants[0].edge_left == 2.0 &&
            read->instants[0].edge_right == -1.5,
        "the left edge's rotation and the right edge's");
  }
  // A database that lacks a table the pass reads is refused by what SQLite says of it.
  {
    const fs::path short_file = root / "no-rotations.db";
    WriteRunDatabase(short_file, run);
    sqlite3* db = nullptr;
    sqlite3_open(short_file.c_str(), &db);
    Sql(db, "DROP TABLE replay_frames");
    sqlite3_close(db);
    auto opened = RunReader::Open(short_file, "");
    const auto read =
        opened.ok() ? (*opened)->ReadTracks({16}, {}, {}, {}) : absl::StatusOr<RunTracks>(opened.status());
    Check(
        absl::IsDataLoss(read.status()) &&
            read.status().message() ==
                short_file.string() + " cannot be read as a telemetry database: no such table: replay_frames",
        "a database without the table of rotations: " + std::string(read.status().message()));
  }
  // A run without rotation rows, and one without cameras.
  MadeUpRun bare = run;
  bare.rotation_rows = false;
  bare.first_camera_sample = 1000;
  const fs::path bare_file = root / "bare.db";
  WriteRunDatabase(bare_file, bare);
  auto bare_reader = RunReader::Open(bare_file, "");
  if (bare_reader.ok()) {
    const auto read = (*bare_reader)->ReadTracks(instants, {}, {}, {});
    Check(
        read.ok() && read->first_camera_sample == 0 && !read->instants[3].has_camera && !read->instants[3].has_rotation,
        "a run without cameras and rotations has neither");
  }
}

} // namespace

int main() {
  const char* temporary = std::getenv("TEST_TMPDIR");
  std::string made =
      (fs::path(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") / "shift-run-XXXXXX").string();
  if (::mkdtemp(made.data()) == nullptr) {
    std::cerr << "FAIL: no directory for the test's files\n";
    return 1;
  }
  try {
    Header(made);
    Tracks(made);
  } catch (const std::exception& failure) {
    ++failures;
    std::cerr << "FAIL: " << failure.what() << '\n';
  }
  std::error_code ignored;
  fs::remove_all(made, ignored);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_run_test: every check passed\n";
  return 0;
}
