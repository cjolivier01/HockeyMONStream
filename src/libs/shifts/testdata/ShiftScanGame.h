#pragma once

// A made-up run for the scan's tests: a telemetry database written from the recording library's own schema,
// an archive's index made by hand, pictures drawn by formula with a pattern in each tracked box, and a reader
// that reads the pattern. Nothing here is a recording, a decoder or a model.

#include <sqlite3.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/shifts/NumberReader.h"
#include "hstream/src/libs/shifts/ShiftScan.h"

namespace hm::shifts::testdata {

// What the made-up run is. Samples are numbered from 1 and sample s lies (s - 1) frame periods in.
struct MadeUpRun {
  std::string run_id = "0f000000-0000-4000-8000-000000000001";
  std::string game_id = "game-a";
  int samples = 1801; // a minute at 30 frames a second
  // The time of sample s on the run's clock, in nanoseconds: (s - 1) * numerator / denominator.
  int64_t period_numerator = 1'000'000'000, period_denominator = 30;
  int canvas_width = 4000, canvas_height = 1200;
  int skaters = 8;
  // The first sample with a Program camera row, and samples after it that have none.
  int first_camera_sample = 3;
  std::vector<int> samples_without_camera;
  // Samples at which the Program camera looks at a part of the canvas where nobody is; samples at which the
  // box whose id tells the parity, the last of its sample, lies outside the camera's picture; and samples at
  // which that box hangs into the picture from above with its lowest third, both its bands above the edge.
  std::vector<int> samples_with_camera_away, samples_with_marker_outside, samples_with_marker_above;
  bool rotation_rows = true;
  double edge_left = 0, edge_right = 0;
  // Nobody moves: every box stands where it stands at sample 1, and the camera does not pan.
  bool nobody_moves = false;
  // The launch configuration the run archived; empty: none.
  std::string launch;
  // A second run in the same database, completed or not.
  bool second_run = false, second_run_completed = true;
  // A tracker id that is no number, at this sample; 0: none.
  int bad_track_id_sample = 0;
  // A sample at which the run was sought; 0: none.
  int sought_at_sample = 0;
  // The run's seek epoch and the source its frames come from, which a run that began after a seek, or on its
  // second source, has other than 0 from its first sample on.
  int seek_epoch = 0, source_id = 0;

  int64_t pts_ns(int sample) const {
    return static_cast<int64_t>(sample - 1) * period_numerator / period_denominator;
  }
  // Where the skaters are: a box of 1600 by 900 that pans to the right and back. It is the Program camera of
  // every sample but those at which the camera looks away, to the canvas's right end.
  CanvasBox stage(int sample) const {
    const int phase = nobody_moves ? 1 : sample % 120;
    return {200.0 + 12.0 * (phase < 60 ? phase : 120 - phase), 150.0, 1600.0, 900.0};
  }
  CanvasBox camera(int sample) const {
    for (const int away : samples_with_camera_away)
      if (away == sample)
        return {3300.0, 100.0, 640.0, 360.0};
    return stage(sample);
  }
  // A skater's id and box at a sample. Skaters with an even place are large and slow, the others small and
  // quick; skater 0 stands at the picture's upper left, where a launch draws its scoreboard. Every skater
  // skates to and fro, so that there is play to find.
  uint64_t skater_id(int place) const {
    return 10 + static_cast<uint64_t>(place);
  }
  CanvasBox skater(int place, int sample) const {
    const bool large = place % 2 == 0;
    const double period = large ? 240.0 : 90.0;
    const double swing = std::sin(2 * M_PI * (nobody_moves ? 1 : sample) / period) * (large ? 60.0 : 200.0);
    const CanvasBox view = stage(sample);
    // Whole eighths of a pixel, so that a box is the same number however it is read.
    const double left = std::round((view.left + 60.0 + 190.0 * place + swing) * 8) / 8;
    const double top = place == 0 ? view.top + 10.0 : 420.0 + 12.0 * place;
    return {left, top, large ? 90.0 : 40.0, large ? 220.0 : 100.0};
  }
  // One more box whose id tells the sample's parity: 90 at even samples, 91 at odd ones.
  uint64_t marker_id(int sample) const {
    return 90 + static_cast<uint64_t>(sample % 2);
  }
  CanvasBox marker(int sample) const {
    const CanvasBox view = stage(sample);
    for (const int outside : samples_with_marker_outside)
      if (outside == sample)
        return {view.left - 500.0, view.top + 600.0, 80.0, 200.0};
    for (const int above : samples_with_marker_above)
      if (above == sample)
        return {view.left + 700.0, view.top - 140.0, 80.0, 200.0};
    return {view.left + 700.0, view.top + 600.0, 80.0, 200.0};
  }
  bool has_camera(int sample) const {
    if (sample < first_camera_sample)
      return false;
    for (const int without : samples_without_camera)
      if (without == sample)
        return false;
    return true;
  }
};

inline void Sql(sqlite3* db, const std::string& sql) {
  char* message = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &message) != SQLITE_OK) {
    const std::string text = message ? message : "SQLite failed";
    sqlite3_free(message);
    throw std::runtime_error(text + " in: " + sql.substr(0, 120));
  }
}

inline std::string Quoted(const std::string& text) {
  std::string quoted = "'";
  for (const char c : text) {
    quoted += c;
    if (c == '\'')
      quoted += c;
  }
  return quoted + "'";
}

// Writes the run's telemetry database, as a run publishes one.
inline void WriteRunDatabase(const std::filesystem::path& file, const MadeUpRun& run) {
  std::filesystem::remove(file);
  sqlite3* db = nullptr;
  if (sqlite3_open(file.c_str(), &db) != SQLITE_OK)
    throw std::runtime_error("cannot create " + file.string());
  try {
    Sql(db, recording::Schema());
    Sql(db, "BEGIN");
    const std::string id = Quoted(run.run_id);
    Sql(db,
        "INSERT INTO runs VALUES (" + id + "," + Quoted(run.game_id) +
            ",'2026-01-01T00:00:00Z','made-up','{}','{}',1,'end-of-stream'," + std::to_string(run.samples) + ")");
    if (run.second_run)
      Sql(db,
          "INSERT INTO runs VALUES ('0f000000-0000-4000-8000-000000000002'," + Quoted(run.game_id) +
              ",'2026-01-01T01:00:00Z','made-up','{}','{}'," + (run.second_run_completed ? "1" : "0") +
              ",'end-of-stream',0)");
    Sql(db,
        "INSERT INTO geometries VALUES (" + id + ",1," + std::to_string(run.canvas_width) + "," +
            std::to_string(run.canvas_height) + ",'stitched','made-up',NULL,NULL,NULL,'identity')");
    for (int sample = 1; sample <= run.samples; ++sample) {
      const int seek = run.seek_epoch + (run.sought_at_sample != 0 && sample >= run.sought_at_sample ? 1 : 0);
      Sql(db,
          "INSERT INTO frames VALUES (" + id + "," + std::to_string(sample) + "," + std::to_string(run.source_id) +
              "," + std::to_string(sample - 1) + ",NULL,NULL," + std::to_string(run.pts_ns(sample)) + ",NULL," +
              std::to_string(seek) + ",1,1,0," + std::to_string(run.skaters + 1) + ")");
      int ordinal = 0;
      const auto box = [&](uint64_t track, const CanvasBox& at, double score) {
        const std::string name = sample == run.bad_track_id_sample && ordinal == 0 ? std::string("'seven'")
                                                                                   : "'" + std::to_string(track) + "'";
        char numbers[200];
        std::snprintf(
            numbers, sizeof numbers, "%.17g,%.17g,%.17g,%.17g,%.17g", at.left, at.top, at.width, at.height, score);
        Sql(db,
            "INSERT INTO tracks VALUES (" + id + "," + std::to_string(sample) + "," + std::to_string(ordinal) + "," +
                name + "," + numbers + ",0,'{}')");
        ++ordinal;
      };
      for (int place = 0; place < run.skaters; ++place)
        box(run.skater_id(place), run.skater(place, sample), 0.5 + 0.0625 * (place % 8));
      box(run.marker_id(sample), run.marker(sample), 0.75);
      if (run.has_camera(sample)) {
        const CanvasBox view = run.camera(sample);
        char numbers[200];
        std::snprintf(numbers, sizeof numbers, "%.17g,%.17g,%.17g,%.17g", view.left, view.top, view.width, view.height);
        Sql(db, "INSERT INTO cameras VALUES (" + id + "," + std::to_string(sample) + ",'program'," + numbers + ")");
        // Another camera's row, which is not the Program camera.
        Sql(db, "INSERT INTO cameras VALUES (" + id + "," + std::to_string(sample) + ",'fast',0,0,10,10)");
      }
      if (run.rotation_rows) {
        char numbers[100];
        std::snprintf(numbers, sizeof numbers, "%.17g,%.17g", run.edge_left, run.edge_right);
        Sql(db,
            "INSERT INTO replay_frames VALUES (" + id + "," + std::to_string(sample) + ",0,0,4000,1200,1,1," + numbers +
                ")");
      }
    }
    Sql(db, "INSERT INTO config_events VALUES (" + id + ",1,1,'property','some-property','1','','')");
    if (!run.launch.empty())
      Sql(db,
          "INSERT INTO config_events VALUES (" + id +
              ",2,1,'run-configuration','startup','hstream-run-configuration-v1',"
              "'run-config.yaml'," +
              Quoted(run.launch) + ")");
    Sql(db, "COMMIT");
  } catch (...) {
    sqlite3_close(db);
    throw;
  }
  sqlite3_close(db);
}

// A text with one piece replaced; the text as it is where it has no such piece.
inline std::string Replaced(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  if (at == std::string::npos)
    throw std::runtime_error("the text has no `" + from + "`");
  return text.replace(at, from.size(), to);
}

// A launch configuration a run archives: a real scoreboard at the upper left, nothing drawn. `more` is what
// follows under `resolved`.
inline std::string MadeUpLaunch(const std::string& more = "") {
  return "schema: hstream-run-configuration-v1\n"
         "launch:\n"
         "  start-time-ns: 171000000000\n"
         "resolved:\n"
         "  pipeline:\n"
         "    hmplaycropper:\n"
         "      show-scoreboard: 1\n"
         "      no-crop: 0\n"
         "      plot-play-tracking: 0\n"
         "      plot-player-tracking: 0\n"
         "      scoreboard-projected-width: \"%10\"\n"
         "      scoreboard-projected-height: \"%20\"\n"
         "      scoreboard-scale: 1.0\n"
         "      output-width: 1280\n"
         "      output-height: 720\n"
         "    hmstitcher:\n"
         "      left-frame-offset-ns: 18227309\n"
         "      right-frame-offset-ns: 0\n" +
      more;
}

// An archive's index made by hand: `pictures` pictures of `width` by `height`, each `duration` ticks of
// `timescale` long, with the sync samples `sync`.
inline media::Mp4Index MadeUpIndex(
    int pictures,
    uint32_t timescale,
    uint32_t duration,
    const std::vector<uint32_t>& sync,
    int width = 640,
    int height = 360) {
  media::Mp4Index index;
  index.codec = media::Mp4Index::Codec::kHevc;
  index.width = width;
  index.height = height;
  index.movie_timescale = timescale;
  index.video.timescale = timescale;
  uint64_t at = 0, offset = 1000;
  for (int picture = 0; picture < pictures; ++picture) {
    index.video.offset.push_back(offset);
    index.video.size.push_back(100);
    index.video.duration.push_back(duration);
    index.video.decode_time.push_back(at);
    at += duration;
    offset += 100;
  }
  index.video.decode_time.push_back(at);
  index.video.sync = sync;
  index.file_size = offset;
  return index;
}

// The looks of a hand-made index: what LookAtArchive answers for a file with that index.
inline ArchiveLooks MadeUpLooks(const media::Mp4Index& index) {
  ArchiveLooks looks;
  looks.index = index;
  for (const uint32_t sample : index.video.sync)
    looks.frames.push_back(sample);
  if (looks.frames.size() >= 2) {
    const int64_t span = index.video.presentation_ns(static_cast<size_t>(looks.frames.back())) -
        index.video.presentation_ns(static_cast<size_t>(looks.frames.front()));
    looks.looks_per_second = static_cast<double>(looks.frames.size() - 1) / (static_cast<double>(span) / 1e9);
  }
  return looks;
}

// The colour a tracked box is painted with: it tells the tracker's id.
inline void BoxColour(uint64_t track, uint8_t rgb[3]) {
  rgb[0] = static_cast<uint8_t>(track * 2);
  rgb[1] = static_cast<uint8_t>(255 - track);
  rgb[2] = static_cast<uint8_t>(40 + track % 7);
}

// The run's pictures, drawn by formula: picture n shows the boxes of sample n + 1, each filled with its id's
// colour, on ice.
class MadeUpPictures : public PictureSource {
 public:
  MadeUpPictures(const MadeUpRun& run, int width, int height) : run_(run), width_(width), height_(height) {}
  absl::StatusOr<media::RgbPicture> Read(int64_t frame) override {
    if (read)
      read(frame);
    if (fail_at >= 0 && frame == fail_at)
      return absl::DataLossError("a made-up fault");
    if (throw_at >= 0 && frame == throw_at)
      throw std::runtime_error("a made-up exception");
    media::RgbPicture picture;
    picture.width = width_;
    picture.height = height_;
    picture.stride = width_ * 3;
    picture.pixels.assign(static_cast<size_t>(width_) * height_ * 3, 0);
    for (size_t at = 0; at < picture.pixels.size(); at += 3) {
      picture.pixels[at] = 231;
      picture.pixels[at + 1] = 235;
      picture.pixels[at + 2] = 239;
    }
    const int sample = static_cast<int>(frame) + 1;
    const CanvasBox view = run_.camera(sample);
    const auto paint = [&](uint64_t track, const CanvasBox& box) {
      const double x0 = (box.left - view.left) * width_ / view.width, y0 = (box.top - view.top) * height_ / view.height;
      const double x1 = x0 + box.width * width_ / view.width, y1 = y0 + box.height * height_ / view.height;
      uint8_t rgb[3];
      BoxColour(track, rgb);
      for (int y = std::max(0, static_cast<int>(std::ceil(y0)));
           y < std::min(height_, static_cast<int>(std::floor(y1)));
           ++y)
        for (int x = std::max(0, static_cast<int>(std::ceil(x0)));
             x < std::min(width_, static_cast<int>(std::floor(x1)));
             ++x)
          std::copy(rgb, rgb + 3, picture.pixels.data() + (static_cast<size_t>(y) * width_ + x) * 3);
    };
    paint(run_.marker_id(sample), run_.marker(sample));
    for (int place = 0; place < run_.skaters; ++place)
      paint(run_.skater_id(place), run_.skater(place, sample));
    return picture;
  }
  // Called with each picture that is asked for; and a picture that fails.
  std::function<void(int64_t)> read;
  int64_t fail_at = -1;
  // A picture at which the source throws.
  int64_t throw_at = -1;

 private:
  MadeUpRun run_;
  int width_, height_;
};

// A reader that reads the pattern: the id a band's middle pixel is painted with, as two digits. A band whose
// middle is ice has no number.
class PatternReader : public NumberReader {
 public:
  absl::StatusOr<std::vector<NumberRead>> Read(
      const std::vector<RgbCrop>& crops,
      const std::function<bool()>& cancelled = {}) override {
    handed_a_stop = handed_a_stop || static_cast<bool>(cancelled);
    if (cancelled && cancelled())
      return absl::CancelledError("the reader was stopped");
    ++calls;
    bands += crops.size();
    if (fail_at_call != 0 && calls == fail_at_call)
      return absl::UnavailableError("a made-up fault of the reader");
    std::vector<NumberRead> reads;
    for (const RgbCrop& crop : crops) {
      NumberRead read;
      const uint8_t* middle =
          crop.rgb.data() + (static_cast<size_t>(crop.height / 2) * crop.width + crop.width / 2) * 3;
      const uint64_t track = middle[0] / 2;
      uint8_t rgb[3];
      BoxColour(track, rgb);
      if (rgb[0] == middle[0] && rgb[1] == middle[1] && rgb[2] == middle[2] && track >= 10) {
        read.text = std::to_string(track);
        read.confidence = 0.5F + static_cast<float>(track % 4) * 0.125F;
        read.logits[0] = static_cast<float>(track);
        read.logits[1] = 1.5F;
      } else {
        read.logits[0] = -1.0F;
        read.logits[1] = -2.0F;
      }
      if (not_finite_every != 0 && bands_answered++ % not_finite_every == not_finite_every - 1) {
        read = NumberRead();
        read.finite = false;
        read.logits[0] = read.logits[1] = std::nanf("");
      }
      reads.push_back(read);
    }
    if (one_answer_short && !reads.empty())
      reads.pop_back();
    return reads;
  }
  size_t calls = 0, bands = 0, bands_answered = 0;
  // Whether a call came with something to ask for a stop.
  bool handed_a_stop = false;
  // A call, counted from 1, that fails; and a reader that answers for one band fewer than it was given.
  size_t fail_at_call = 0;
  bool one_answer_short = false;
  // Every so many answers is no number; 0: none.
  size_t not_finite_every = 0;
};

} // namespace hm::shifts::testdata
