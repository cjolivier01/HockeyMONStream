#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::stitching {

struct CalibrationFrameSource {
  std::filesystem::path video;
  double seconds{0}; // Physical chapter PTS, before playlist rebasing.
};

namespace frame_exif {
using Tags = std::map<std::string, std::string>;
struct Sample {
  double seconds{0};
  double duration{0};
  Tags tags;
};
struct Metadata {
  Tags camera;
  std::vector<Sample> samples;
};
struct Insta360Clock {
  double origin{0}; // In ExifTool TimeCode units (raw timestamp / 1000).
  double scale{1}; // Converts TimeCode differences to seconds.
  double gyro_offset{0}; // Gyro-only timestamp correction, in seconds.
};
struct Insta360Record {
  std::vector<unsigned char> data;
  size_t full_size{0};
};
// Read a bounded range without loading the full gyro/preview trailer.
absl::StatusOr<std::optional<Insta360Record>> ReadInsta360Record(
    const std::filesystem::path& video,
    unsigned type,
    size_t max_bytes,
    size_t byte_offset = 0);
absl::StatusOr<std::optional<Insta360Clock>> ReadInsta360Clock(const std::filesystem::path& video);
absl::StatusOr<Metadata> Parse(const std::string& json, const std::optional<Insta360Clock>& clock);
Tags ForFrame(const Metadata& metadata, double seconds);
// What follows the program and `-config ""` when ExifTool reads a chapter's metadata for Parse: the options, the
// tags asked for and the file. The writer reads chapters with them, and gopro_frame_metadata_test compares the
// native reader with that same read.
std::vector<std::string> ChapterReadArguments(const std::filesystem::path& video);
} // namespace frame_exif

// One instance per calibration operation; each chapter's metadata is read only once.
// This only edits PNG metadata; it never decodes or maps video/image pixels.
// is_cancelled is called from the threads that run ExifTool, one call at a time.
class CalibrationFrameExifWriter {
 public:
  explicit CalibrationFrameExifWriter(std::function<bool()> is_cancelled = {});
  // Stops a metadata read that is still running and waits for it: no ExifTool
  // process that this writer started outlives it.
  ~CalibrationFrameExifWriter();
  CalibrationFrameExifWriter(const CalibrationFrameExifWriter&) = delete;
  CalibrationFrameExifWriter& operator=(const CalibrationFrameExifWriter&) = delete;

  // Starts reading the metadata of these frames' chapters on another thread and returns at once, so that the read
  // runs beside whatever produces the PNGs. The next write waits for it. ExifTool reads a chapter whole, and what
  // it read is kept for every later still of that chapter.
  void ReadAhead(const std::vector<CalibrationFrameSource>& sources);
  absl::Status Write(const std::filesystem::path& png, const CalibrationFrameSource& source);
  // Reads the chapters of these frames that have not been read, two at a time, and annotates independent PNGs two
  // at a time. The bound avoids multiplying ExifTool's memory use for calibrations which happen to span several
  // chapter files.
  std::vector<absl::Status> WriteAll(
      const std::vector<std::pair<std::filesystem::path, CalibrationFrameSource>>& frames);

 private:
  // Reads the chapters of these frames that have not been read.
  void Read(const std::vector<CalibrationFrameSource>& sources);
  void ReadChapters(const std::vector<std::filesystem::path>& chapters);
  bool Cancelled();

  std::function<bool()> is_cancelled_;
  std::mutex cancellation_mutex_;
  std::atomic<bool> abandoned_{false};
  // What ExifTool read: whole chapters, each of which answers for every frame of it.
  std::map<std::filesystem::path, absl::StatusOr<frame_exif::Metadata>> chapters_;
  // Owns the map while it runs: every other reader of it waits for it first.
  std::future<void> read_ahead_;
};
} // namespace hm::stitching
