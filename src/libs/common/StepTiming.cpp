#include "hstream/src/libs/common/StepTiming.h"

#include "hstream/src/libs/common/RuntimeConsole.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include <unistd.h>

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

std::chrono::steady_clock::duration TimeSinceProcessStart() {
  // Field 22 of /proc/self/stat is the start in clock ticks since boot, on the
  // clock CLOCK_BOOTTIME reads. Field 2, the command name, may hold spaces and
  // parentheses, so the fields are counted from its last ')'.
  std::ifstream stat("/proc/self/stat");
  std::string line;
  if (!std::getline(stat, line))
    return {};
  const auto name_end = line.rfind(')');
  if (name_end == std::string::npos)
    return {};
  std::istringstream fields(line.substr(name_end + 1));
  std::string value;
  for (int field = 3; field <= 22; ++field)
    if (!(fields >> value))
      return {};
  char* end = nullptr;
  const unsigned long long start_ticks = std::strtoull(value.c_str(), &end, 10);
  const long ticks_per_second = ::sysconf(_SC_CLK_TCK);
  timespec now{};
  if (end == value.c_str() || *end || ticks_per_second <= 0 || ::clock_gettime(CLOCK_BOOTTIME, &now) != 0)
    return {};
  const auto started = std::chrono::nanoseconds(
      static_cast<long long>(static_cast<long double>(start_ticks) * 1000000000.0L / ticks_per_second));
  const auto elapsed = std::chrono::seconds(now.tv_sec) + std::chrono::nanoseconds(now.tv_nsec) - started;
  if (elapsed <= std::chrono::nanoseconds::zero())
    return {};
  return std::chrono::duration_cast<std::chrono::steady_clock::duration>(elapsed);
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
