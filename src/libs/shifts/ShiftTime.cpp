#include "hstream/src/libs/shifts/ShiftTime.h"

#include <cmath>

namespace hm::shifts {

std::optional<int64_t> ParseTime(std::string_view text) {
  const auto digit = [&](size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '9'; };
  int64_t seconds = 0;
  int fields = 0;
  size_t at = 0;
  while (true) {
    const size_t begin = at;
    int64_t value = 0;
    while (digit(at) && at - begin < 6)
      value = value * 10 + (text[at++] - '0');
    const size_t digits = at - begin;
    if (digits == 0 || fields == 3 || (fields > 0 && (digits != 2 || value > 59)))
      return std::nullopt;
    seconds = seconds * 60 + value;
    ++fields;
    if (at >= text.size() || text[at] != ':')
      break;
    ++at;
  }
  int64_t milliseconds = seconds * 1000;
  if (at < text.size() && text[at] == '.') {
    int64_t place = 100;
    const size_t begin = ++at;
    for (; digit(at) && at - begin < 3; ++at, place /= 10)
      milliseconds += (text[at] - '0') * place;
    if (at == begin)
      return std::nullopt;
  }
  if (at != text.size())
    return std::nullopt;
  return milliseconds;
}

std::string FormatTime(int64_t milliseconds) {
  const bool negative = milliseconds < 0;
  // The magnitude as an unsigned number: the smallest 64-bit number has no positive twin.
  const uint64_t magnitude =
      negative ? uint64_t{0} - static_cast<uint64_t>(milliseconds) : static_cast<uint64_t>(milliseconds);
  const uint64_t seconds = magnitude / 1000;
  const auto two = [](uint64_t value) { return std::to_string(100 + value).substr(1); };
  const std::string hours = std::to_string(seconds / 3600);
  return std::string(negative ? "-" : "") + (hours.size() < 2 ? "0" + hours : hours) + ":" + two(seconds / 60 % 60) +
      ":" + two(seconds % 60) + "." + std::to_string(1000 + magnitude % 1000).substr(1);
}

std::optional<int64_t> SecondsToMilliseconds(double seconds) {
  // A thousand days of milliseconds are far below the whole numbers a double holds without a gap.
  if (!(seconds >= 0 && seconds <= 86'400'000.0))
    return std::nullopt;
  const double milliseconds = std::round(seconds * 1000.0);
  // The division is rounded to the nearest double, as a reader rounds what was written.
  if (milliseconds / 1000.0 != seconds)
    return std::nullopt;
  return static_cast<int64_t>(milliseconds);
}

} // namespace hm::shifts
