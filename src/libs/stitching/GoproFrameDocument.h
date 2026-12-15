#pragma once

#include <filesystem>
#include <string>

#include "absl/status/statusor.h"

namespace hm::stitching::frame_exif {

// What ExifTool prints for one GoPro chapter when CalibrationFrameExifWriter asks it, cut down to what
// frame_exif::Parse reads for the frames from first_seconds to last_seconds: the camera fields, and the documents of
// the GPMF packets a frame in that range can fall into, under ExifTool's keys and with ExifTool's printed numbers.
// The keys are ExifTool's: in a file the reader takes, the GPMF track is the only one ExifTool makes documents of. A
// JPEG atom in the video sample description would make it number the video samples first, and the reader declines a
// video sample description that holds any atom but hvcC.
struct GoproFrameDocument {
  // ExifTool's JSON. Empty when the file is left to ExifTool.
  std::string json;
  // Why the file is left to ExifTool; empty when it is not.
  std::string declined;
};

// Writes that document from the chapter's udta and GPMF metadata track, without ExifTool. Callers want
// frame_exif::ReadGoproRangeMetadata (GoproFrameMetadata.h), which parses it. This is a library of its own, below
// :calibration_frame_exif, so that the writer there can use it and so that its arithmetic alone is compiled without
// floating-point contraction.
//
// `declined` is set when the reader finds, in what it parses, something the GoPro recordings it was compared with
// ExifTool on do not have, and when the file needs more than the range allows. It does not parse everything:
// docs/calibration-frame-exif.md lists what it takes without looking. An error status means the range is invalid
// (InvalidArgument), the file cannot be opened or is not a regular file (NotFound, with the system's reason in the
// message), a read failed or the file ended early (DataLoss), or an exception was caught, out of memory for one
// (Internal).
//
// Bounded: reads the top-level atom headers, the moov atom once (at most 32 MiB), the last 40 bytes of the file,
// the gpmd samples a frame in the range can fall into, and the track's first sample when one of those repeats a
// tag. Atom, table and record sizes are checked against their containers before use, and what a call may read and
// print grows with the range it asks for, not with what the file says. docs/calibration-frame-exif.md lists what is
// accepted, the limits and how it was checked.
absl::StatusOr<GoproFrameDocument> ReadGoproFrameDocument(
    const std::filesystem::path& video,
    double first_seconds,
    double last_seconds);

} // namespace hm::stitching::frame_exif
