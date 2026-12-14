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
// that. One record is printed later than its step ends: hstream-cli holds
// startup/process until its options have parsed, and the tool ends it where
// startup/runtime-init begins. The progress readers anchor
// `HSTREAM_CALIBRATION stage=` and never match this name. The failure
// synthesis keeps any line that names enblend or autooptimiser, which a tool's
// timing does, so it drops HSTREAM_TIMING lines by name
// (stitching/CalibrationFailure); a new reader that filters on text has to do
// the same. `scripts/configurator_guard.py` compares the records of two
// launches with only `ms=` left out, so a detail says what the step worked on
// and never holds a time. It compares them in order, which is the same from
// one launch to the next for steps that run one after the other. Steps that
// run side by side print their records as each ends: a start that infers the
// roles of two cameras prints roles-model, roles-decode, sync-audio and
// source-format-ahead in an order that differs between launches, so the
// guard's fixture has to be one whose start keeps its roles.
void ReportStepTiming(
    std::string_view scope,
    std::string_view step,
    std::chrono::steady_clock::duration elapsed,
    std::string_view detail = {});

// The same record as text, without a line ending, for a process whose log is
// not its stdout: the desktop writes its own steps into its run log with it.
std::string StepTimingRecord(
    std::string_view scope,
    std::string_view step,
    std::chrono::steady_clock::duration elapsed,
    std::string_view detail = {});

// How long ago the kernel started this process: exec, dynamic linking and
// whatever main() ran before it asks. A re-exec keeps the process, so the time
// before it counts. The kernel counts the start in clock ticks, 10 ms. Zero
// where /proc cannot say.
std::chrono::steady_clock::duration TimeSinceProcessStart();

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
