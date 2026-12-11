#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>

#include "PlaybackProgress.h"

namespace hm {
// The playback record both AMD runners print for the desktop: where the run
// stands, and its rates over the frames completed since the last reset. The
// caller gives each moment, so a test can give its own.
class AmdPlaybackRecord {
 public:
  using Clock = std::chrono::steady_clock;
  explicit AmdPlaybackRecord(Clock::time_point now) : start_(now) {}
  // The rates count from `now`.
  void Reset(Clock::time_point now) {
    rate_.reset();
    start_ = now;
    frames_ = 0;
  }
  // Counts one frame completed at `now` and returns its record, without the
  // line's end. `place` is where the run stands after the frame. A seek can
  // move a run with a time limit past its horizon: the record then shows the
  // horizon, and the rates go on counting the video. `duration` is the
  // frame's, and the rate is the output's.
  std::string Line(
      uint64_t place,
      uint64_t horizon,
      uint64_t duration,
      int fps_n,
      int fps_d,
      uint64_t generation,
      Clock::time_point now) {
    ++frames_;
    const auto position = std::min(place, horizon);
    const auto remaining = horizon - position;
    const auto speed = rate_.sample(place, remaining, now, std::chrono::nanoseconds(duration));
    const double seconds = std::chrono::duration<double>(now - start_).count();
    std::ostringstream progress;
    progress << "HSTREAM_PROGRESS processed_ns=" << position << " total_ns=" << horizon << " remaining_ns=" << remaining
             << " eta_ns=";
    if (speed.eta_ns == kUnknownPlaybackTime)
      progress << "unknown";
    else
      progress << speed.eta_ns;
    progress << std::fixed << std::setprecision(6) << " speed_x=" << speed.speed_x
             << " fps=" << speed.speed_x * fps_n / fps_d << " fps_avg=" << (seconds > 0 ? frames_ / seconds : 0)
             << " fraction=" << static_cast<double>(position) / horizon
             << " stage=0 instance=aggregate instances=1 generation=" << generation;
    shown_ = {
        position,
        horizon,
        speed.eta_ns,
        speed.speed_x,
        speed.speed_x * fps_n / fps_d,
        seconds > 0 ? frames_ / seconds : 0};
    return progress.str();
  }
  // The numbers of the last record, for a screen that shows them too. The
  // time left is kUnknownPlaybackTime where the record says `unknown`.
  struct Shown {
    uint64_t position_ns = 0, horizon_ns = 0, eta_ns = kUnknownPlaybackTime;
    double speed = 0, fps = 0, average_fps = 0;
  };
  const Shown& shown() const {
    return shown_;
  }

 private:
  Shown shown_;
  PlaybackRateEstimator rate_;
  Clock::time_point start_;
  uint64_t frames_ = 0;
};
} // namespace hm
