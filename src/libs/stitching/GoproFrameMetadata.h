#pragma once

#include <filesystem>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/CalibrationFrameExif.h"

namespace hm::stitching::frame_exif {

// One GoPro chapter's camera fields, and its telemetry for the frames from first_seconds() to last_seconds() and for
// no others, read without ExifTool.
//
// Deliberately not a Metadata. ExifTool's Metadata covers its whole chapter, and CalibrationFrameExifWriter keeps one
// per chapter for every later frame; this covers one range. So it answers for a frame in its range only, and it never
// hands out a Metadata that could be kept in that cache: a caller that keeps a GoproRangeMetadata has to read again
// when ForFrame returns nothing. A read for one frame takes milliseconds, so reading per frame is the simple use,
// and what the writer does: it keeps the tags of the frame it asked for and nothing else of the result.
class GoproRangeMetadata {
 public:
  double first_seconds() const {
    return first_seconds_;
  }
  double last_seconds() const {
    return last_seconds_;
  }
  // Whether a frame at `seconds` lies in the range that was read.
  bool Covers(double seconds) const {
    return seconds >= first_seconds_ && seconds <= last_seconds_;
  }
  // For a frame in the range: the map frame_exif::ForFrame gives for ExifTool's read of the whole file, with the same
  // tags and the same characters. nullopt for any other frame, whose telemetry was not read.
  [[nodiscard]] std::optional<Tags> ForFrame(double seconds) const;

 private:
  // The two parts a Metadata is made of, the chapter's camera fields and the samples of the range alone, are for
  // the comparison with ExifTool in gopro_frame_metadata_test, which defines this type to reach them. No other
  // caller can, so none can make of one range the chapter's Metadata that the class keeps out of the writer's cache.
  friend struct GoproRangeMetadataParts;
  friend absl::StatusOr<std::optional<GoproRangeMetadata>> ReadGoproRangeMetadata(
      const std::filesystem::path& video,
      double first_seconds,
      double last_seconds);
  GoproRangeMetadata(Metadata metadata, double first_seconds, double last_seconds);

  Metadata metadata_;
  double first_seconds_;
  double last_seconds_;
};

// Reads [first_seconds, last_seconds] of one GoPro chapter from its GPMF metadata track and udta.
//
// nullopt: the reader declines the file, or the range needs more than it allows; the caller then uses ExifTool. It
// declines what it parses and finds unlike the cameras' recordings it was compared with ExifTool on. It does not
// parse every atom and GPMF record, so a file can differ from those recordings where the reader does not look and
// still be taken: docs/calibration-frame-exif.md lists what is not looked at and what was compared.
//
// An error status is not such a decision, and says nothing of what ExifTool would give. InvalidArgument: the range
// is not one, and nothing was read. NotFound: the file could not be opened or is not a regular file; the message
// ends with the system's reason. DataLoss: a read failed, the file ended early, or Parse refused the reader's
// document. Internal: an exception was caught, out of memory for one. A caller that tags from ExifTool today and is
// not to tag less asks ExifTool on the last three as it does on nullopt; CalibrationFrameExifWriter does.
//
// The read is bounded and its cost follows the range: see ReadGoproFrameDocument, which does it, and
// docs/calibration-frame-exif.md. A range of minutes reads every packet in it; ask for the frames, not for the span
// between two frames far apart.
//
// Each call that reaches the file prints HSTREAM_TIMING scope=calibration step=frame-exif-native with the file name,
// followed by "left to ExifTool: <reason>" or "failed: <message>".
absl::StatusOr<std::optional<GoproRangeMetadata>> ReadGoproRangeMetadata(
    const std::filesystem::path& video,
    double first_seconds,
    double last_seconds);

} // namespace hm::stitching::frame_exif
