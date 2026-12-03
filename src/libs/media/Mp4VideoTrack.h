#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/libs/media/DisplayTransform.h"

namespace hm::media {
enum class VideoCodec { kH264, kHevc };
struct Mp4VideoTrack {
  VideoCodec codec;
  int width, height;
  int fps_n, fps_d;
  uint64_t frames;
  int64_t start_ns, duration_ns;
  // Nominal and average header rates agree. This is only a hint; readers must
  // still validate presentation timestamps/durations before frame-index use.
  bool constant_rate;
  // Preserve the exact clock origin so frame-index seeks can convert the
  // combined origin + frame timestamp once, without nanosecond carry errors.
  int64_t start_ticks;
  int time_base_n, time_base_d;
  // Header video bitrate only; absence does not fall back to whole-file/audio.
  std::optional<uint64_t> bitrate;
  DisplayTransform display{};
  int displayWidth() const {
    return display.transpose ? height : width;
  }
  int displayHeight() const {
    return display.transpose ? width : height;
  }
};
// Read one ordinary local MP4's video-track metadata without opening a codec,
// decoding images, or probing via GstDiscoverer. The video duration excludes
// audio tails. A fragmented/ambiguous/unknown-duration recording is rejected.
// The caller provides an operation deadline and optional cancellation callback;
// no resource/time defaults are selected by this library.
absl::StatusOr<Mp4VideoTrack> ReadMp4VideoTrack(
    const std::filesystem::path& file,
    int64_t timeout_ns,
    const std::function<bool()>& is_cancelled,
    // Optional operation clock for callers which suspend timeout accounting.
    const std::function<std::chrono::steady_clock::time_point()>& operation_now = {});
// Optionally identify a seek which starts from the first indexed keyframe.
struct Mp4SeekPoint {
  int64_t time_ns; // Absolute presentation time on the video track.
  bool starts_at_first_keyframe = false;
};
absl::StatusOr<Mp4VideoTrack> ReadMp4VideoTrack(
    const std::filesystem::path& file,
    int64_t timeout_ns,
    const std::function<bool()>& is_cancelled,
    const std::function<std::chrono::steady_clock::time_point()>& operation_now,
    Mp4SeekPoint* seek);
} // namespace hm::media
