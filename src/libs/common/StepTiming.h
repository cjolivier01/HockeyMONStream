#pragma once

#include <chrono>
#include <string>
#include <string_view>
#include <utility>

namespace hm {

// One wall-clock measurement of a named step, printed on stdout as
//
//   HSTREAM_TIMING scope=<scope> step=<step> ms=<milliseconds>[ detail=<text>]
//
// The record is framed like every other HSTREAM_ line, so it stays whole when
// SDK diagnostics share the stream. Scope and step are tokens without spaces;
// detail runs to the end of the line. The line's own timestamp in a log is the
// end of the step, and `scripts/calibration_timeline.py` builds a timeline from
// that. The name deliberately does not contain HSTREAM_CALIBRATION: readers
// that look for calibration progress or failure evidence must not match it.
void ReportStepTiming(
    std::string_view scope,
    std::string_view step,
    std::chrono::steady_clock::duration elapsed,
    std::string_view detail = {});

// Reports the time from construction to Stop() or destruction, once.
class ScopedStepTimer {
 public:
  ScopedStepTimer(std::string scope, std::string step, std::string detail = {});
  ~ScopedStepTimer();
  ScopedStepTimer(const ScopedStepTimer&) = delete;
  ScopedStepTimer& operator=(const ScopedStepTimer&) = delete;

  void set_detail(std::string detail) {
    detail_ = std::move(detail);
  }
  // A step that failed or was cancelled is still a measurement; callers that
  // do not want one reported call Cancel().
  void Cancel() {
    reported_ = true;
  }
  void Stop();

 private:
  std::string scope_;
  std::string step_;
  std::string detail_;
  std::chrono::steady_clock::time_point start_;
  bool reported_{false};
};

} // namespace hm
