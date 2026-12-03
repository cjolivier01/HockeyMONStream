#include "PlaybackProgress.h"

#include <algorithm>
#include <cmath>

namespace hm {

absl::StatusOr<int> ClipEndWatchdogSeconds(uint64_t start_ns, uint64_t end_ns, uint64_t time_limit_ns) {
  if (end_ns <= start_ns)
    return absl::InvalidArgumentError("--clip-end-time must be later than --start-time");
  const uint64_t duration_ns = end_ns - start_ns;
  const uint64_t watchdog_seconds = duration_ns / 1000000000ULL + 3;
  if (watchdog_seconds > std::numeric_limits<int>::max())
    return absl::InvalidArgumentError("--clip-end-time exceeds the supported timed-run duration");
  if (time_limit_ns && time_limit_ns < duration_ns)
    return absl::InvalidArgumentError("--time-limit ends before --clip-end-time");
  return static_cast<int>(watchdog_seconds);
}

void ObservedPlaybackProgress::observe_pts(uint64_t pts_ns) {
  if (pts_ns == kUnknownPlaybackTime) {
    return;
  }
  if (first_pts_ns_ == kUnknownPlaybackTime || pts_ns < first_pts_ns_) {
    first_pts_ns_ = pts_ns;
  }
  elapsed_ns_ = std::max(elapsed_ns_ == kUnknownPlaybackTime ? 0 : elapsed_ns_, pts_ns - first_pts_ns_);
}

void ObservedPlaybackProgress::observe_frame(
    uint32_t source_id,
    uint64_t frame_number,
    uint32_t fps_n,
    uint32_t fps_d) {
  if (fps_n == 0 || fps_d == 0) {
    return;
  }
  auto [first, inserted] = first_frame_by_source_.emplace(source_id, frame_number);
  if (!inserted && frame_number < first->second) {
    first->second = frame_number;
  }
  const uint64_t elapsed_ns = ((frame_number - first->second) * 1000000000ULL * fps_d) / fps_n;
  elapsed_ns_ = std::max(elapsed_ns_ == kUnknownPlaybackTime ? 0 : elapsed_ns_, elapsed_ns);
}

uint64_t ObservedPlaybackProgress::processed_ns(uint64_t runtime_offset_ns) const {
  if (elapsed_ns_ == kUnknownPlaybackTime) {
    return kUnknownPlaybackTime;
  }
  constexpr uint64_t kMaxKnownTime = kUnknownPlaybackTime - 1;
  return runtime_offset_ns > kMaxKnownTime - elapsed_ns_ ? kMaxKnownTime : runtime_offset_ns + elapsed_ns_;
}

PlaybackRateEstimator::Estimate PlaybackRateEstimator::sample(
    uint64_t processed_ns,
    uint64_t remaining_ns,
    std::chrono::steady_clock::time_point now,
    std::chrono::steady_clock::duration expected_sample_interval) {
  Estimate estimate;
  if (!have_sample_) {
    have_sample_ = true;
    previous_processed_ns_ = processed_ns;
    previous_wall_ = now;
    return estimate;
  }

  const auto wall_delta = now - previous_wall_;
  const uint64_t processed_delta_ns =
      processed_ns >= previous_processed_ns_ ? processed_ns - previous_processed_ns_ : 0;
  previous_processed_ns_ = processed_ns;
  previous_wall_ = now;

  // A long callback gap normally means the process was SIGSTOP-paused or the
  // pipeline stalled. Do not fold that gap into the displayed rate. Advancing
  // the baseline here makes the next ordinary interval accurate again.
  const auto discontinuity_threshold = expected_sample_interval * 2 + std::chrono::seconds(1);
  if (wall_delta <= std::chrono::steady_clock::duration::zero() || processed_delta_ns == 0 ||
      (expected_sample_interval > std::chrono::steady_clock::duration::zero() &&
       wall_delta > discontinuity_threshold)) {
    return estimate;
  }

  const double wall_seconds = std::chrono::duration_cast<std::chrono::duration<double>>(wall_delta).count();
  estimate.speed_x = (static_cast<double>(processed_delta_ns) / 1000000000.0) / wall_seconds;
  if (remaining_ns != kUnknownPlaybackTime && estimate.speed_x > 0.0) {
    const double eta = static_cast<double>(remaining_ns) / estimate.speed_x;
    if (std::isfinite(eta) && eta < static_cast<double>(kUnknownPlaybackTime))
      estimate.eta_ns = static_cast<uint64_t>(eta);
  }
  return estimate;
}

void PlaybackRateEstimator::reset() {
  have_sample_ = false;
  previous_processed_ns_ = 0;
  previous_wall_ = {};
}

bool aggregate_playback_progress(
    const std::vector<PlaybackProgressMetrics>& instances,
    PlaybackProgressMetrics* aggregate) {
  if (!aggregate || instances.empty() ||
      std::any_of(instances.begin(), instances.end(), [](const auto& metrics) { return !metrics.valid; })) {
    return false;
  }

  const bool any_unknown_total = std::any_of(
      instances.begin(), instances.end(), [](const auto& metrics) { return metrics.total_ns == kUnknownPlaybackTime; });
  const auto slowest =
      std::min_element(instances.begin(), instances.end(), [any_unknown_total](const auto& lhs, const auto& rhs) {
        if (any_unknown_total) {
          return lhs.processed_ns < rhs.processed_ns;
        }
        if (lhs.fraction != rhs.fraction) {
          return lhs.fraction < rhs.fraction;
        }
        return lhs.processed_ns < rhs.processed_ns;
      });
  *aggregate = *slowest;
  if (any_unknown_total) {
    aggregate->total_ns = kUnknownPlaybackTime;
    aggregate->remaining_ns = kUnknownPlaybackTime;
    aggregate->fraction = 0.0;
  }

  aggregate->speed_x = instances.front().speed_x;
  aggregate->eta_ns = instances.front().eta_ns;
  aggregate->output_fps = instances.front().output_fps;
  aggregate->output_fps_average = instances.front().output_fps_average;
  for (const PlaybackProgressMetrics& metrics : instances) {
    if (metrics.speed_x <= 0.0) {
      aggregate->speed_x = 0.0;
    } else if (aggregate->speed_x > 0.0) {
      aggregate->speed_x = std::min(aggregate->speed_x, metrics.speed_x);
    }
    if (metrics.eta_ns == kUnknownPlaybackTime) {
      aggregate->eta_ns = kUnknownPlaybackTime;
    } else if (aggregate->eta_ns != kUnknownPlaybackTime) {
      aggregate->eta_ns = std::max(aggregate->eta_ns, metrics.eta_ns);
    }
    if (metrics.output_fps <= 0.0) {
      aggregate->output_fps = 0.0;
    } else if (aggregate->output_fps > 0.0) {
      aggregate->output_fps = std::min(aggregate->output_fps, metrics.output_fps);
    }
    if (metrics.output_fps_average <= 0.0) {
      aggregate->output_fps_average = 0.0;
    } else if (aggregate->output_fps_average > 0.0) {
      aggregate->output_fps_average = std::min(aggregate->output_fps_average, metrics.output_fps_average);
    }
  }
  return true;
}

bool playback_progress_sampling_enabled(bool configured_perf_sampling, bool launched_by_ui) {
  return configured_perf_sampling || launched_by_ui;
}

} // namespace hm
