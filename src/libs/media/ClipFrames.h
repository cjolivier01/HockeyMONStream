#pragma once

#include <cstdint>
#include <limits>
#include <optional>

// Which frames a bounded run holds. docs/gpu-backend-parity-design.md states
// the rule under "Which frames a bounded run holds"; every runner counts with
// these two functions, so that a time limit or a clip end gives the same
// frames on each backend. The length they count from is a time limit, or a
// clip's end less the run's start, with each time read to the nearest
// nanosecond (hhmmss_to_nearest_nanoseconds in common/utils.h): the times a
// run seeks with are cut at the nanosecond, and their difference can be a
// nanosecond, and so a frame, long.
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

} // namespace hm::media
