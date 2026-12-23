#include "PlaybackProgress.h"

#include "hstream/src/libs/common/utils.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
  }
  return condition;
}

bool near(double lhs, double rhs) {
  return std::abs(lhs - rhs) < 0.0001;
}

bool test_timed_progress_requires_completed_output() {
  constexpr uint64_t kSecond = 1000000000ULL;
  hm::ObservedPlaybackProgress progress;
  bool ok = expect(
      progress.processed_ns() == hm::kUnknownPlaybackTime &&
          progress.processed_ns(582 * kSecond) == hm::kUnknownPlaybackTime,
      "an initial source seek must not count as processed video before any output");
  progress.observe_pts(hm::kUnknownPlaybackTime);
  ok &= expect(progress.processed_ns() == hm::kUnknownPlaybackTime, "missing timestamps must not fabricate progress");

  progress.observe_pts(582 * kSecond);
  ok &= expect(progress.processed_ns() == 0, "the first output at 09:42 must start a fresh relative timeline");
  progress.observe_pts(583 * kSecond);
  ok &= expect(progress.processed_ns() == kSecond, "only the completed second may advance timed-run accounting");
  progress.observe_pts(587 * kSecond);
  ok &= expect(progress.processed_ns() == 5 * kSecond, "five seconds of output must still reach a five-second limit");
  return ok;
}

bool test_timed_progress_instances_and_generations_are_independent() {
  constexpr uint64_t kSecond = 1000000000ULL;
  std::map<unsigned, hm::ObservedPlaybackProgress> instances;
  instances[0].observe_pts(582 * kSecond);
  instances[0].observe_pts(584 * kSecond);
  bool ok = expect(
      instances[1].processed_ns() == hm::kUnknownPlaybackTime,
      "one pipeline's completed output must not make another pipeline ready");
  instances[1].observe_pts(900 * kSecond);
  ok &= expect(
      instances[0].processed_ns() == 2 * kSecond && instances[1].processed_ns() == 0,
      "each pipeline must anchor its own PTS clock");

  // Stage changes, calibration completion and runtime seeks clear the same
  // instance map before admitting output from the replacement generation.
  instances.clear();
  ok &= expect(
      instances[0].processed_ns(3 * kSecond) == hm::kUnknownPlaybackTime,
      "a replacement's seek offset must not publish progress before replacement output");
  instances[0].observe_pts(1000 * kSecond);
  ok &= expect(
      instances[0].processed_ns(3 * kSecond) == 3 * kSecond,
      "completed replacement output must preserve the logical runtime seek offset");
  instances[0].observe_pts(1002 * kSecond);
  ok &= expect(
      instances[0].processed_ns(3 * kSecond) == 5 * kSecond,
      "the original time limit must include the runtime seek offset");
  return ok;
}

bool test_timed_progress_keeps_frame_count_fallback() {
  constexpr uint64_t kSecond = 1000000000ULL;
  hm::ObservedPlaybackProgress progress;
  progress.observe_frame(0, 1000, 0, 1);
  progress.observe_frame(0, 1000, 30, 0);
  bool ok = expect(
      progress.processed_ns() == hm::kUnknownPlaybackTime, "unknown frame rates must not produce elapsed video time");
  progress.observe_frame(0, 1000, 30000, 1001);
  ok &= expect(progress.processed_ns() == 0, "the first frame number must be relative even after a long source seek");
  progress.observe_frame(1, 2000, 30000, 1001);
  ok &= expect(progress.processed_ns() == 0, "each source needs an independent frame-number baseline");
  progress.observe_frame(0, 1150, 30000, 1001);
  ok &= expect(progress.processed_ns() == 5005000000ULL, "frame fallback must preserve fractional frame rates");
  progress.observe_pts(582 * kSecond);
  progress.observe_pts(583 * kSecond);
  ok &=
      expect(progress.processed_ns() == 5005000000ULL, "lagging timestamps must not regress completed-frame progress");
  progress.observe_frame(0, 0, 30000, 1001);
  ok &= expect(progress.processed_ns() == 5005000000ULL, "a frame-number reset must not underflow elapsed time");
  ok &= expect(
      progress.processed_ns(hm::kUnknownPlaybackTime - kSecond) == hm::kUnknownPlaybackTime - 1,
      "offset addition must saturate without wrapping or turning valid progress into unknown time");
  return ok;
}

bool test_rate_recovers_after_pause() {
  hm::PlaybackRateEstimator estimator;
  const auto start = std::chrono::steady_clock::time_point{};
  bool ok = true;
  auto estimate = estimator.sample(0, 100000000000ULL, start, std::chrono::seconds(5));
  ok &= expect(estimate.speed_x == 0.0, "the first rate sample should warm up");

  estimate = estimator.sample(10000000000ULL, 90000000000ULL, start + std::chrono::seconds(5), std::chrono::seconds(5));
  ok &= expect(near(estimate.speed_x, 2.0), "adjacent running samples should report the current rate");
  ok &= expect(estimate.eta_ns == 45000000000ULL, "ETA should use the current adjacent-sample rate");

  estimate =
      estimator.sample(20000000000ULL, 80000000000ULL, start + std::chrono::seconds(70), std::chrono::seconds(5));
  ok &= expect(
      estimate.speed_x == 0.0 && estimate.eta_ns == hm::kUnknownPlaybackTime,
      "the first sample after a long pause should warm up instead of including paused wall time");

  estimate =
      estimator.sample(30000000000ULL, 70000000000ULL, start + std::chrono::seconds(75), std::chrono::seconds(5));
  ok &= expect(near(estimate.speed_x, 2.0), "the next running interval should recover the pre-pause rate");
  ok &= expect(estimate.eta_ns == 35000000000ULL, "post-pause ETA should recover on the next sample");

  estimator.reset();
  estimate =
      estimator.sample(31000000000ULL, 69000000000ULL, start + std::chrono::seconds(76), std::chrono::seconds(5));
  ok &= expect(
      estimate.speed_x == 0.0 && estimate.eta_ns == hm::kUnknownPlaybackTime,
      "an explicit resume reset should warm up even after a short pause");
  estimate =
      estimator.sample(41000000000ULL, 59000000000ULL, start + std::chrono::seconds(81), std::chrono::seconds(5));
  ok &= expect(near(estimate.speed_x, 2.0), "an explicit reset should recover from a short pause in one interval");
  return ok;
}

bool test_multi_instance_aggregate_uses_slowest_pipeline() {
  hm::PlaybackProgressMetrics ahead{true, 80000000000ULL, 100000000000ULL, 20000000000ULL, 10000000000ULL, 2.0, 0.8};
  hm::PlaybackProgressMetrics behind{true, 40000000000ULL, 100000000000ULL, 60000000000ULL, 40000000000ULL, 1.5, 0.4};
  ahead.output_fps = 42.0;
  ahead.output_fps_average = 40.0;
  behind.output_fps = 38.0;
  behind.output_fps_average = 36.0;
  hm::PlaybackProgressMetrics aggregate;
  bool ok = expect(
      hm::aggregate_playback_progress({ahead, behind}, &aggregate),
      "valid active pipelines should produce an aggregate");
  ok &= expect(
      aggregate.processed_ns == behind.processed_ns && near(aggregate.fraction, behind.fraction),
      "the aggregate timeline should follow the least-advanced pipeline");
  ok &= expect(near(aggregate.speed_x, 1.5), "the aggregate speed should be the conservative instance rate");
  ok &= expect(aggregate.eta_ns == 40000000000ULL, "the aggregate ETA should be the longest instance ETA");
  ok &= expect(
      near(aggregate.output_fps, 38.0) && near(aggregate.output_fps_average, 36.0),
      "the aggregate output FPS should conservatively follow the slowest active pipeline");

  behind.speed_x = 0.0;
  behind.eta_ns = hm::kUnknownPlaybackTime;
  ok &= expect(
      hm::aggregate_playback_progress({ahead, behind}, &aggregate) && aggregate.speed_x == 0.0 &&
          aggregate.eta_ns == hm::kUnknownPlaybackTime,
      "an aggregate should remain warming while any active pipeline lacks a rate sample");

  hm::PlaybackProgressMetrics unknown_total{
      true, 90000000000ULL, hm::kUnknownPlaybackTime, hm::kUnknownPlaybackTime, hm::kUnknownPlaybackTime, 1.0, 0.0};
  ok &= expect(
      hm::aggregate_playback_progress({behind, unknown_total}, &aggregate) &&
          aggregate.total_ns == hm::kUnknownPlaybackTime && aggregate.remaining_ns == hm::kUnknownPlaybackTime &&
          aggregate.fraction == 0.0,
      "one unknown instance duration should keep the aggregate timeline indeterminate");
  return ok;
}

bool test_multi_instance_short_pause_requires_fresh_samples() {
  hm::PlaybackRateEstimator left;
  hm::PlaybackRateEstimator right;
  const auto start = std::chrono::steady_clock::time_point{};
  left.sample(0, 100000000000ULL, start, std::chrono::seconds(5));
  right.sample(0, 100000000000ULL, start, std::chrono::seconds(5));
  left.sample(10000000000ULL, 90000000000ULL, start + std::chrono::seconds(5), std::chrono::seconds(5));
  right.sample(10000000000ULL, 90000000000ULL, start + std::chrono::seconds(5), std::chrono::seconds(5));

  left.reset();
  right.reset();
  auto left_rate =
      left.sample(12000000000ULL, 88000000000ULL, start + std::chrono::seconds(7), std::chrono::seconds(5));
  auto right_rate =
      right.sample(12000000000ULL, 88000000000ULL, start + std::chrono::seconds(7), std::chrono::seconds(5));
  hm::PlaybackProgressMetrics left_progress{
      true, 12000000000ULL, 100000000000ULL, 88000000000ULL, left_rate.eta_ns, left_rate.speed_x, 0.12};
  hm::PlaybackProgressMetrics right_progress{
      true, 12000000000ULL, 100000000000ULL, 88000000000ULL, right_rate.eta_ns, right_rate.speed_x, 0.12};
  hm::PlaybackProgressMetrics aggregate;
  bool ok = expect(
      hm::aggregate_playback_progress({left_progress, right_progress}, &aggregate) && aggregate.speed_x == 0.0,
      "both instances should warm up after an explicit short-pause reset");

  left_rate = left.sample(22000000000ULL, 78000000000ULL, start + std::chrono::seconds(12), std::chrono::seconds(5));
  left_progress.speed_x = left_rate.speed_x;
  left_progress.eta_ns = left_rate.eta_ns;
  ok &= expect(
      hm::aggregate_playback_progress({left_progress, right_progress}, &aggregate) && aggregate.speed_x == 0.0,
      "the aggregate should remain warming until every instance has a fresh adjacent sample");

  right_rate = right.sample(22000000000ULL, 78000000000ULL, start + std::chrono::seconds(12), std::chrono::seconds(5));
  right_progress.speed_x = right_rate.speed_x;
  right_progress.eta_ns = right_rate.eta_ns;
  ok &= expect(
      hm::aggregate_playback_progress({left_progress, right_progress}, &aggregate) && near(aggregate.speed_x, 2.0),
      "the aggregate should recover only after every instance has a fresh adjacent sample");
  return ok;
}

bool test_ui_launch_enables_progress_sampling() {
  bool ok = expect(
      hm::playback_progress_sampling_enabled(false, true),
      "a UI launch should sample progress even when ordinary FPS reporting is disabled");
  ok &= expect(
      hm::playback_progress_sampling_enabled(true, false),
      "configured command-line performance sampling should remain enabled");
  ok &= expect(
      !hm::playback_progress_sampling_enabled(false, false),
      "non-UI runs should continue respecting disabled performance sampling");
  return ok;
}

} // namespace

int main() {
  bool ok = true;
  {
    hm::PlaybackRateEstimator rate;
    const auto start = std::chrono::steady_clock::now();
    rate.sample(0, hm::kUnknownPlaybackTime - 1, start, std::chrono::seconds(1));
    const auto tiny =
        rate.sample(1, hm::kUnknownPlaybackTime - 1, start + std::chrono::seconds(1), std::chrono::seconds(1));
    ok &=
        expect(tiny.speed_x > 0 && tiny.eta_ns == hm::kUnknownPlaybackTime, "unrepresentable ETA must remain unknown");
  }
  constexpr uint64_t second = 1000000000ULL;
  const auto clip = hm::ClipEndWatchdogSeconds(4 * second, 5 * second + 1, second + 1);
  ok &= expect(clip.ok() && *clip == 4, "Fractional clip endpoint or equal explicit limit rejected");
  ok &= expect(!hm::ClipEndWatchdogSeconds(4, 4, 0).ok(), "Empty absolute clip accepted");
  ok &= expect(!hm::ClipEndWatchdogSeconds(5, 4, 0).ok(), "Clip before saved start accepted");
  ok &= expect(!hm::ClipEndWatchdogSeconds(4, 6, 1).ok(), "Short explicit time limit accepted");
  ok &= expect(!hm::ClipEndWatchdogSeconds(0, uint64_t(INT32_MAX) * second, 0).ok(), "Watchdog overflow accepted");
  // A limit only has to cover the clip, whose length comes from its two times read to the nearest nanosecond, as
  // the runners give them to this comparison. Cut at the nanosecond, as the option parser reads them for seeking,
  // 0.3 to 1.3 is a nanosecond more than a second, and a limit of that second would be refused.
  const uint64_t clip_start = hm::hhmmss_to_nearest_nanoseconds("0.3");
  const uint64_t clip_end = hm::hhmmss_to_nearest_nanoseconds("1.3");
  ok &= expect(
      !hm::ClipEndWatchdogSeconds(hm::hhmmss_to_nanoseconds("0.3"), hm::hhmmss_to_nanoseconds("1.3"), second).ok(),
      "The times cut at the nanosecond no longer make this clip longer than a second");
  ok &=
      expect(hm::ClipEndWatchdogSeconds(clip_start, clip_end, second).ok(), "A limit of the clip's own length refused");
  ok &= expect(
      !hm::ClipEndWatchdogSeconds(clip_start, clip_end, second - second / 30).ok(),
      "A limit a frame short of the clip accepted");
  ok &= test_timed_progress_requires_completed_output();
  ok &= test_timed_progress_instances_and_generations_are_independent();
  ok &= test_timed_progress_keeps_frame_count_fallback();
  ok &= test_rate_recovers_after_pause();
  ok &= test_multi_instance_aggregate_uses_slowest_pipeline();
  ok &= test_multi_instance_short_pause_requires_fresh_samples();
  ok &= test_ui_launch_enables_progress_sampling();
  return ok ? 0 : 1;
}
