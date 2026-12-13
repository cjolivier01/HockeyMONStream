#pragma once

#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/media/DisplayTransform.h"

struct AVCodec;

namespace hm::stitching {
struct CameraTrackFormat {
  int width, height, fps_n, fps_d;
  bool constant_rate;
  int64_t timebase_tick_ns;
  // Bits per luma and chroma sample of the track's pixel format, the smaller
  // of them. Zero when the header does not say or cannot be taken at its word
  // (TrackHeaderStatesBitDepth); ask the discoverer then.
  int bit_depth{0};
};
// Whether a track header states the recording's own sample depth for a codec
// (an AVCodecID), given the decoder this FFmpeg has under the codec's name, or
// none. Only for H.264 and HEVC, and only when that decoder is FFmpeg's own
// and not a wrapper around a hardware decoder.
bool TrackHeaderStatesBitDepth(int codec_id, const AVCodec* decoder);
// Read the demuxed video header without decoding or probing packets.
absl::StatusOr<media::DisplayTransform> ReadCameraDisplayTransform(const std::string& file);
// A chapter's record is remembered for the process, keyed by the file's
// identity, size and timestamps: a later configuration pass does not open the
// file again, and a file that changed is read again.
absl::StatusOr<CameraTrackFormat> ReadCameraTrackFormat(const std::string& file);

struct CameraChapterSlice {
  std::string file;
  double start_seconds, duration_seconds;
  // Physical video PTS origin. Slice bounds above are relative to this origin.
  double timestamp_origin_seconds{0};
  // Matroska demuxed PTS are already expressed on the track timeline.
  bool matroska_timestamps{false};
  media::DisplayTransform display{};
};
struct CameraRecordingWindow {
  std::vector<CameraChapterSlice> chapters;
  double fps, duration_seconds;
};
// Probe chapter metadata and locate a bounded window on the concatenated video
// clock. No video frames before the requested source start are decoded.
absl::StatusOr<CameraRecordingWindow> CameraRecordingWindowAt(
    const std::vector<std::string>& files,
    double start_seconds,
    double duration_seconds);

// Returns the residual skip in seconds after each independently positioned
// window. The caller converts it using each camera's own frame rate.
absl::StatusOr<std::pair<double, double>> synchronize_by_audio(
    const CameraRecordingWindow& left,
    const CameraRecordingWindow& right);
} // namespace hm::stitching
