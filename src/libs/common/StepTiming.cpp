#include "hstream/src/libs/common/StepTiming.h"

#include "hstream/src/libs/common/RuntimeConsole.h"

#include <algorithm>

namespace hm {
namespace {

// A token must survive `key=value` splitting on spaces and stay on one line.
std::string token(std::string_view text) {
  std::string cleaned(text.empty() ? std::string_view("unnamed") : text);
  std::replace_if(
      cleaned.begin(), cleaned.end(), [](unsigned char c) { return c <= ' ' || c == '=' || c == 0x7f; }, '-');
  return cleaned;
}

std::string single_line(std::string_view text) {
  std::string cleaned(text);
  std::replace_if(cleaned.begin(), cleaned.end(), [](unsigned char c) { return c == '\n' || c == '\r'; }, ' ');
  return cleaned;
}

} // namespace

std::string StepTimingRecord(
    std::string_view scope,
    std::string_view step,
    std::chrono::steady_clock::duration elapsed,
    std::string_view detail) {
  // Tenths of a millisecond as integers: printf's decimal separator follows
  // LC_NUMERIC, and Qt processes set a locale.
  const auto microseconds = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
  const long long tenths = microseconds < 0 ? 0 : (static_cast<long long>(microseconds) + 50) / 100;
  std::string record = "HSTREAM_TIMING scope=" + token(scope) + " step=" + token(step) +
      " ms=" + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
  if (!detail.empty())
    record += " detail=" + single_line(detail);
  return record;
}

void ReportStepTiming(
    std::string_view scope,
    std::string_view step,
    std::chrono::steady_clock::duration elapsed,
    std::string_view detail) {
  WriteRuntimeRecord(StepTimingRecord(scope, step, elapsed, detail).c_str());
}

ScopedStepTimer::ScopedStepTimer(std::string scope, std::string step, std::string detail)
    : scope_(std::move(scope)),
      step_(std::move(step)),
      detail_(std::move(detail)),
      start_(std::chrono::steady_clock::now()) {}

ScopedStepTimer::~ScopedStepTimer() {
  Stop();
}

void ScopedStepTimer::Stop() {
  if (reported_)
    return;
  reported_ = true;
  ReportStepTiming(scope_, step_, std::chrono::steady_clock::now() - start_, detail_);
}

} // namespace hm
