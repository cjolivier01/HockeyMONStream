#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

// A camera's synchronization offset, there and back.
//
// A game saves each camera's offset in frames, a double. The application's configurator hands it to the
// sources in nanoseconds, cut at the nanosecond of the camera's own rate
// (Configurator::apply_frame_offsets_and_sizes). A reader that plans in frames (media/StereoFramePlan.h)
// needs the frames again: which frame begins a camera is the ceiling of one offset, the floor of each
// for a pair of two rates, and a rounding with ties of the two offsets' difference, and each of the
// three moves by a frame for a value that is a nanosecond short.
//
// The frames that cut to a given nanosecond are an interval one nanosecond wide. FramesOfCutOffset()
// names one of them: the multiple of a millionth of a frame, where the interval has one, and else the
// least of them. A saved offset is such a multiple: the application writes a synchronization's result
// with six decimals. A nanosecond is narrower than a millionth of a frame at every rate below a thousand
// frames a second, so the interval holds at most one, and it is then the saved double itself, bit for bit:
// the reader plans as it would from the saved game. An offset with more decimals, which only a hand or
// another program writes, comes back as the least frames of its nanosecond, less than a nanosecond below
// what was saved. A plan made from that differs from one made from the saved value only where the saved
// value shares its nanosecond with a whole frame without being it, or where the two offsets' difference
// is within two nanoseconds of half a frame past a whole one: the first frame of the left camera can then
// be one earlier, a camera of a mixed-rate pair one later, and the difference between the cameras one
// frame other.
// docs/gpu-backend-one-application-plan.md, unit 24.
namespace hm::media {

// The nanoseconds a saved offset of `frames` is cut to at fps_n / fps_d: the configurator's statement, in
// its types. Nothing where the configurator refuses the offset (not finite, below zero, past the clock)
// and for a rate that is not positive.
inline std::optional<uint64_t> CutFrameOffset(double frames, int fps_n, int fps_d) {
  if (fps_n <= 0 || fps_d <= 0)
    return std::nullopt;
  const long double ns = static_cast<long double>(frames) * fps_d * INT64_C(1000000000) / fps_n;
  if (!std::isfinite(ns) || ns < 0 || ns >= static_cast<long double>(UINT64_MAX))
    return std::nullopt;
  return static_cast<uint64_t>(ns);
}

struct FramesOfCut {
  double frames;
  // Whether `frames` is a multiple of a millionth of a frame, which a saved offset is. Where it is
  // not, the offset that was cut had more decimals, and `frames` is the least value of its nanosecond.
  bool millionth;
};

// Frames that CutFrameOffset() cuts to `offset_ns` at fps_n / fps_d, as above. Nothing for a rate that
// is not positive, and where no double has that cut: an offset so large that a double's step is wider
// than a nanosecond of frames.
inline std::optional<FramesOfCut> FramesOfCutOffset(uint64_t offset_ns, int fps_n, int fps_d) {
  if (fps_n <= 0 || fps_d <= 0)
    return std::nullopt;
  const auto cuts_here = [&](double frames) { return CutFrameOffset(frames, fps_n, fps_d) == offset_ns; };
  // Where the interval begins, to the precision of the cut's own arithmetic.
  const long double begin = static_cast<long double>(offset_ns) * fps_n / (static_cast<long double>(fps_d) * 1e9L);
  // The multiples of a millionth beside it. A double holds one exactly as a quotient up to 2^53.
  const long double millionths = std::floor(begin * 1e6L);
  if (millionths < 9007199254740990.0L) {
    const uint64_t first = millionths >= 1 ? static_cast<uint64_t>(millionths) - 1 : 0;
    for (uint64_t multiple = first; multiple <= first + 3; ++multiple) {
      const double frames = static_cast<double>(multiple) / 1e6;
      if (cuts_here(frames))
        return FramesOfCut{frames, true};
    }
  }
  // The least double of the interval. The quotient above lies within a step of it.
  double frames = static_cast<double>(begin);
  for (int step = 0; step < 4 && !cuts_here(frames); ++step) {
    const auto cut = CutFrameOffset(frames, fps_n, fps_d);
    frames = std::nextafter(frames, cut && *cut > offset_ns ? 0.0 : INFINITY);
  }
  if (!cuts_here(frames))
    return std::nullopt;
  for (int step = 0; step < 4; ++step) {
    const double below = std::nextafter(frames, 0.0);
    if (below == frames || !cuts_here(below))
      break;
    frames = below;
  }
  return FramesOfCut{frames, false};
}

} // namespace hm::media
