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
// tags asked for and the file. The writer reads with them a chapter that the native reader does not take, and
// gopro_frame_metadata_test compares the native reader with that same read.
std::vector<std::string> ChapterReadArguments(const std::filesystem::path& video);
// What follows the program and `-config ""` when ExifTool writes a frame's tags into its PNG. `-fast` is among
// them: ExifTool then copies each chunk as it reads it, without checking its CRC. calibration_frame_exif_test holds
// the file the writer makes with these arguments to the one ExifTool makes from them without `-fast`.
std::vector<std::string> StillWriteArguments(const Tags& tags, const std::filesystem::path& png);
// The line the writer prints on stderr, once for a chapter, when the chapter goes to ExifTool because the native
// reader ended in an error status and not because it declined the file. The line ends with a newline. It gives the
// status's message and not its code: a line with "DATA_LOSS:" or another code and a colon is what
// stitching/CalibrationFailure reports as the cause of a calibration that fails later, and the desktop log paints
// a line as an error when it holds "error", "failed", "failure", "fatal" or most of the code names as a word, in
// either case (classify_log_message in hstream-ui/AnsiLogFormat.cpp). calibration_failure_test holds the line to
// the first of the two.
std::string NativeReadFailureNotice(const std::filesystem::path& video, const absl::Status& status);
} // namespace frame_exif

// One instance per calibration operation. A frame of a GoPro chapter gets its tags from the chapter's own metadata
// track (frame_exif::ReadGoproRangeMetadata, milliseconds a frame). A chapter that reader does not take, or cannot
// read, is read whole by ExifTool, once, which takes seconds.
// This only edits PNG metadata; it never decodes or maps video/image pixels.
// is_cancelled is called from the threads that read metadata and run ExifTool, one call at a time.
class CalibrationFrameExifWriter {
 public:
  explicit CalibrationFrameExifWriter(std::function<bool()> is_cancelled = {});
  // Stops a metadata read that is still running and waits for it: no ExifTool
  // process that this writer started outlives it.
  ~CalibrationFrameExifWriter();
  CalibrationFrameExifWriter(const CalibrationFrameExifWriter&) = delete;
  CalibrationFrameExifWriter& operator=(const CalibrationFrameExifWriter&) = delete;

  // Starts reading the metadata of these frames on another thread and returns at once, so that a chapter ExifTool
  // has to read is read beside whatever produces the PNGs. The next write waits for it. Give the frames with their
  // final timestamps: a frame the native reader answers is kept under its own time, and a still with another time
  // is read again when it is tagged.
  void ReadAhead(const std::vector<CalibrationFrameSource>& sources);
  absl::Status Write(const std::filesystem::path& png, const CalibrationFrameSource& source);
  // Reads what has not been read for these frames and annotates independent PNGs two at a time, as ExifTool reads
  // independent chapters two at a time. The bound avoids multiplying ExifTool's memory use for calibrations which
  // happen to span several chapter files.
  std::vector<absl::Status> WriteAll(
      const std::vector<std::pair<std::filesystem::path, CalibrationFrameSource>>& frames);

 private:
  // A chapter and a time in it.
  using Frame = std::pair<std::filesystem::path, double>;
  // Reads the frames nothing has answered yet: each from its chapter, or failing that its chapter with ExifTool.
  void Read(const std::vector<CalibrationFrameSource>& sources);
  void ReadChapters(const std::vector<std::filesystem::path>& chapters);
  bool Cancelled();

  std::function<bool()> is_cancelled_;
  // HSTREAM_FRAME_EXIF_READER=exiftool, read when the writer is made: every chapter goes to ExifTool.
  const bool exiftool_only_;
  std::mutex cancellation_mutex_;
  std::atomic<bool> abandoned_{false};
  // What the native reader gave: the tags of each frame it was asked for, which answer for that frame alone.
  std::map<Frame, frame_exif::Tags> frames_;
  // What ExifTool read: whole chapters, each of which answers for every frame of it.
  std::map<std::filesystem::path, absl::StatusOr<frame_exif::Metadata>> chapters_;
  // Owns both maps while it runs: every other reader of them waits for it first.
  std::future<void> read_ahead_;
};
} // namespace hm::stitching
