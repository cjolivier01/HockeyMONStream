#pragma once

#include <memory>
#include <string>
#include <utility>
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

// How much of a camera, from its source start, synchronization looks at.
inline constexpr double kSynchronizationWindowSeconds = 35;

// What audio synchronization reads of the cameras, begun before anyone knows
// which of them is Left: each camera's window is located and its audio read on
// a thread of its own. synchronize_by_audio takes a read that is of the very
// window and length it is about to read, and reads whatever is not here. What
// it returns, and what it reports when a camera cannot be read, is the same
// either way. One owner uses it, from one thread, and the destructor waits
// for the reads.
class SynchronizationAudioAhead {
 public:
  SynchronizationAudioAhead();
  ~SynchronizationAudioAhead();
  SynchronizationAudioAhead(const SynchronizationAudioAhead&) = delete;
  SynchronizationAudioAhead& operator=(const SynchronizationAudioAhead&) = delete;

  // Begins reading one camera, given as calculate_stitching_synchronization
  // is given it: its chapters and its source start.
  void Begin(std::vector<std::string> files, double start_seconds);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  friend absl::StatusOr<std::pair<double, double>> synchronize_by_audio(
      const CameraRecordingWindow& left,
      const CameraRecordingWindow& right,
      SynchronizationAudioAhead* ahead);
};

// Returns the residual skip in seconds after each independently positioned
// window. The caller converts it using each camera's own frame rate. Left's
// audio is read first and Right's at Left's sample rate, or each is taken from
// `ahead` with the outcome of reading them so.
absl::StatusOr<std::pair<double, double>> synchronize_by_audio(
    const CameraRecordingWindow& left,
    const CameraRecordingWindow& right,
    SynchronizationAudioAhead* ahead = nullptr);
} // namespace hm::stitching
