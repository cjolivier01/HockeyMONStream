#include "hstream/src/libs/common/RewrittenTime.h"

#include <cstdio>

namespace hm {
namespace {

bool digits(std::string_view text) {
  for (const char character : text)
    if (character < '0' || character > '9')
      return false;
  return !text.empty();
}

} // namespace

std::optional<int64_t> NoisyMilliseconds(std::string_view seconds, std::string_view decimals) {
  if (seconds.size() > 6 || decimals.size() > 20 || !digits(seconds) || !digits(decimals))
    return std::nullopt;
  unsigned __int128 value = 0;
  for (const char digit : seconds)
    value = value * 10 + unsigned(digit - '0');
  for (size_t index = 0; index < 20; ++index)
    value = value * 10 + unsigned(index < decimals.size() ? decimals[index] - '0' : 0);
  constexpr unsigned __int128 kMillisecond = 100000000000000000ULL;
  const unsigned __int128 whole = (value + kMillisecond / 2) / kMillisecond;
  const unsigned __int128 nearest = whole * kMillisecond;
  const unsigned __int128 distance = value > nearest ? value - nearest : nearest - value;
  size_t integer_digits = seconds.size();
  for (size_t index = 0; index + 1 < seconds.size() && seconds[index] == '0'; ++index)
    --integer_digits;
  unsigned __int128 tolerance = 5;
  for (size_t power = 0; power < integer_digits + 4; ++power)
    tolerance *= 10;
  if (distance > tolerance)
    return std::nullopt;
  return int64_t(whole);
}

std::optional<std::string> RewrittenTimeSpelling(std::string_view text) {
  const bool negative = !text.empty() && text.front() == '-';
  if (negative)
    text.remove_prefix(1);
  const size_t point = text.find('.');
  const std::string_view seconds = text.substr(0, point);
  if (seconds.size() > 5 || !digits(seconds) || (seconds.size() > 1 && seconds.front() == '0'))
    return std::nullopt;
  int64_t whole_seconds = 0;
  for (const char digit : seconds)
    whole_seconds = whole_seconds * 10 + (digit - '0');
  int64_t milliseconds = whole_seconds * 1000;
  if (point == std::string_view::npos) {
    if (whole_seconds < 36000)
      return std::nullopt;
  } else {
    const std::string_view decimals = text.substr(point + 1);
    if (decimals.size() > 20 || !digits(decimals))
      return std::nullopt;
    if (decimals.size() > 3) {
      const auto noisy = NoisyMilliseconds(seconds, decimals);
      if (!noisy)
        return std::nullopt;
      milliseconds = *noisy;
    } else {
      int64_t place = 100;
      for (const char digit : decimals) {
        milliseconds += (digit - '0') * place;
        place /= 10;
      }
    }
  }
  if (milliseconds >= 86400000)
    return std::nullopt;
  const long long total = milliseconds / 1000;
  char spelling[32];
  const int length = std::snprintf(
      spelling,
      sizeof spelling,
      "%s%02lld:%02lld:%02lld",
      negative ? "-" : "",
      total / 3600,
      total / 60 % 60,
      total % 60);
  if (point != std::string_view::npos)
    std::snprintf(spelling + length, sizeof spelling - length, ".%03lld", static_cast<long long>(milliseconds % 1000));
  return std::string(spelling);
}

} // namespace hm
