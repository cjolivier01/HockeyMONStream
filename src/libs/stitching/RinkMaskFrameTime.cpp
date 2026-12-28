#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"

#include <iomanip>
#include <limits>
#include <regex>
#include <sstream>

#include "hstream/src/libs/common/RewrittenTime.h"

namespace hm::stitching {

absl::StatusOr<std::optional<int64_t>> ParseRinkMaskFrameTime(const std::string& value) {
  if (value == "auto")
    return std::nullopt;
  constexpr int64_t kSecond = 1000000000;
  // Seconds, MM:SS or HH:MM:SS, as highlight and clip times are written, with
  // an optional sign: -1 and -00:00:01 both select the recording's last second.
  static const std::regex syntax(R"(^(-?)([0-9]{1,6})(?::([0-9]{1,2}))?(?::([0-9]{1,2}))?(?:[.]([0-9]{1,3}))?$)");
  std::smatch match;
  if (!std::regex_match(value, match, syntax)) {
    // Seconds alone, as a YAML 1.1 writer leaves a time it read as a number:
    // more decimals, which are float noise around the millisecond it was.
    static const std::regex rewritten(R"(^(-?)([0-9]{1,6})[.]([0-9]{4,20})$)");
    const auto milliseconds = std::regex_match(value, match, rewritten)
        ? hm::NoisyMilliseconds(match[2].str(), match[3].str())
        : std::nullopt;
    if (!milliseconds)
      return absl::InvalidArgumentError(
          "Rink mask frame time must be auto, or [-]SS, [-]MM:SS or [-]HH:MM:SS with optional .mmm");
    const int64_t offset = *milliseconds * (kSecond / 1000);
    const bool negative = match[1] == "-";
    if (negative && offset == 0)
      return absl::InvalidArgumentError("Negative zero selects the recording end, where no frame exists");
    return std::optional<int64_t>(negative ? -offset : offset);
  }
  const bool has_minutes = match[3].matched;
  const bool has_hours = match[4].matched;
  const int64_t first = std::stoll(match[2]);
  const int64_t second = has_minutes ? std::stoll(match[3]) : 0;
  const int64_t third = has_hours ? std::stoll(match[4]) : 0;
  const int64_t hours = has_hours ? first : 0;
  const int64_t minutes = has_hours ? second : has_minutes ? first : 0;
  const int64_t whole_seconds = has_hours ? third : has_minutes ? second : first;
  if (has_minutes && whole_seconds > 59)
    return absl::InvalidArgumentError("Rink mask frame time seconds must be below 60 after a colon");
  if (has_hours && minutes > 59)
    return absl::InvalidArgumentError("Rink mask frame time minutes must be below 60 in HH:MM:SS");
  const int64_t seconds = hours * 3600 + minutes * 60 + whole_seconds;
  std::string fraction = match[5];
  fraction.append(3 - fraction.size(), '0');
  const int64_t milliseconds = std::stoll(fraction);
  if (seconds > (std::numeric_limits<int64_t>::max() - milliseconds * 1000000) / kSecond)
    return absl::InvalidArgumentError("Rink mask frame time is too large");
  const int64_t offset = seconds * kSecond + milliseconds * 1000000;
  const bool negative = match[1] == "-";
  if (negative && offset == 0)
    return absl::InvalidArgumentError("Negative zero selects the recording end, where no frame exists");
  return std::optional<int64_t>(negative ? -offset : offset);
}

absl::StatusOr<int64_t> ParseCalibrationFrameTime(const std::string& value) {
  const auto parsed = ParseRinkMaskFrameTime(value);
  if (!parsed.ok())
    return parsed.status();
  constexpr int64_t day_ns = 24LL * 3600 * 1'000'000'000;
  if (!*parsed || **parsed <= -day_ns || **parsed >= day_ns)
    return absl::InvalidArgumentError("Calibration reference time must be within one day");
  return **parsed;
}

std::string FormatRinkMaskFrameTime(std::optional<int64_t> offset_ns) {
  if (!offset_ns)
    return "auto";
  const uint64_t magnitude = *offset_ns < 0 ? uint64_t(-(*offset_ns + 1)) + 1 : uint64_t(*offset_ns);
  const uint64_t seconds = magnitude / 1000000000;
  std::ostringstream result;
  if (*offset_ns < 0)
    result << '-';
  result << std::setfill('0') << std::setw(2) << seconds / 3600 << ':' << std::setw(2) << seconds / 60 % 60 << ':'
         << std::setw(2) << seconds % 60;
  const uint64_t milliseconds = magnitude / 1000000 % 1000;
  if (milliseconds)
    result << '.' << std::setw(3) << milliseconds;
  return result.str();
}

absl::StatusOr<uint64_t> ResolveRinkMaskFrameTime(int64_t offset_ns, uint64_t recording_duration_ns) {
  if (recording_duration_ns == 0 || recording_duration_ns == std::numeric_limits<uint64_t>::max())
    return absl::FailedPreconditionError("Rink mask frame time requires a known, nonempty synchronized recording");
  const uint64_t magnitude = offset_ns < 0 ? uint64_t(-(offset_ns + 1)) + 1 : uint64_t(offset_ns);
  if ((offset_ns < 0 && magnitude > recording_duration_ns) || (offset_ns >= 0 && magnitude >= recording_duration_ns))
    return absl::OutOfRangeError("Rink mask frame time is outside the synchronized recording");
  return offset_ns < 0 ? recording_duration_ns - magnitude : magnitude;
}

} // namespace hm::stitching
