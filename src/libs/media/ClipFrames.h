#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

// Which frames a bounded run holds. docs/gpu-backend-parity-design.md states
// the rule under "Which frames a bounded run holds"; every runner counts with
// these two functions, so that a time limit or a clip end gives the same
// frames on each backend.
namespace hm::media {

// How many frames a run of `length_ns` holds at `fps_n / fps_d`: those whose
// time, counted from the run's first frame, is less than the length. A length
// that is a whole number of frame periods holds that many, not one more.
// Nothing for a rate that is not positive or a count that does not fit.
inline std::optional<uint64_t> ClipFrameCount(uint64_t length_ns, int fps_n, int fps_d) {
  if (fps_n <= 0 || fps_d <= 0)
    return std::nullopt;
  const auto unit = static_cast<unsigned __int128>(fps_d) * 1000000000U;
  const auto frames = (static_cast<unsigned __int128>(length_ns) * static_cast<unsigned>(fps_n) + unit - 1) / unit;
  if (frames > std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return static_cast<uint64_t>(frames);
}

// The place, counted from zero, of the frame that lies `elapsed_ns` after the
// run's first. Frame times are whole nanoseconds, so a frame can read up to
// half a period away from its place.
inline std::optional<uint64_t> ClipFramePlace(uint64_t elapsed_ns, int fps_n, int fps_d) {
  if (fps_n <= 0 || fps_d <= 0)
    return std::nullopt;
  const auto unit = static_cast<unsigned __int128>(fps_d) * 1000000000U;
  const auto place = (static_cast<unsigned __int128>(elapsed_ns) * static_cast<unsigned>(fps_n) + unit / 2) / unit;
  if (place > std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return static_cast<uint64_t>(place);
}

// The nanoseconds a time written as `[[HH:]MM:]SS[.fraction]` names, read in
// integers: every digit counts down to the nanosecond, and digits past it are
// dropped. Nothing for text that is not written that way.
inline std::optional<uint64_t> ClockTextNanoseconds(std::string_view text) {
  unsigned __int128 total = 0;
  for (int fields = 1;; ++fields) {
    const auto colon = text.find(':');
    const std::string_view field = text.substr(0, colon);
    size_t at = 0;
    unsigned __int128 whole = 0;
    for (; at < field.size() && field[at] >= '0' && field[at] <= '9'; ++at) {
      whole = whole * 10 + static_cast<unsigned>(field[at] - '0');
      if (whole > 1000000000000U)
        return std::nullopt;
    }
    uint64_t fraction = 0;
    int digits = 0;
    if (at == 0 || (at < field.size() && (field[at] != '.' || at + 1 == field.size())))
      return std::nullopt;
    for (at += at < field.size(); at < field.size(); ++at) {
      if (field[at] < '0' || field[at] > '9')
        return std::nullopt;
      if (digits < 9) {
        fraction = fraction * 10 + static_cast<unsigned>(field[at] - '0');
        ++digits;
      }
    }
    for (; digits < 9; ++digits)
      fraction *= 10;
    // Each field counts sixty of the one after it.
    total = total * 60 + whole * 1000000000U + fraction;
    if (colon == std::string_view::npos)
      break;
    if (fields == 3)
      return std::nullopt;
    text.remove_prefix(colon + 1);
  }
  if (total > std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return static_cast<uint64_t>(total);
}

// A clip's length: its end less the run's start. The runners read both times
// with a parser that works in floating point and truncates, so each can be a
// nanosecond short of what was written, and their difference a nanosecond
// long: a clip of a whole number of frame periods would then hold one frame
// more. The length is therefore taken from the text of the two times, where
// both read exactly and each agrees with the time the run uses to that
// nanosecond. Otherwise it is the difference of the times the run uses.
inline uint64_t ClipLengthNanoseconds(
    std::string_view start_text,
    uint64_t start_ns,
    std::string_view end_text,
    uint64_t end_ns) {
  const auto start = ClockTextNanoseconds(start_text), end = ClockTextNanoseconds(end_text);
  const auto agrees = [](uint64_t read, uint64_t used) { return (read > used ? read - used : used - read) <= 1; };
  if (start && end && *end > *start && agrees(*start, start_ns) && agrees(*end, end_ns))
    return *end - *start;
  return end_ns - start_ns;
}

} // namespace hm::media
