#include "hstream/src/libs/media/ClipFrames.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

constexpr uint64_t kSecond = 1000000000;

// A frame's time as the readers give it: whole nanoseconds on the frame grid.
uint64_t FrameTime(uint64_t frame, int fps_n, int fps_d) {
  return static_cast<uint64_t>(static_cast<unsigned __int128>(frame) * fps_d * kSecond / fps_n);
}
} // namespace

int main() {
  try {
    using hm::media::ClipFrameCount;
    using hm::media::ClipFramePlace;
    // The lengths the documents and the hardware tests name, at the reference recording's rate.
    Check(ClipFrameCount(kSecond, 60000, 1001) == 60, "one second at 59.94 is 60 frames");
    Check(ClipFrameCount(251000000, 60000, 1001) == 16, "0.251 s at 59.94 is 16 frames");
    Check(ClipFrameCount(250000000, 60000, 1001) == 15, "0.25 s at 59.94 is 15 frames");
    Check(ClipFrameCount(60 * kSecond, 60000, 1001) == 3597, "sixty seconds at 59.94 is 3,597 frames");
    Check(ClipFrameCount(1000000, 60000, 1001) == 1, "a length shorter than a frame holds the first frame");
    Check(ClipFrameCount(1, 30, 1) == 1, "one nanosecond holds the first frame");
    Check(ClipFrameCount(0, 30, 1) == 0, "no length, no frame");
    // A whole number of periods holds that many frames: the frame at the end is the next clip's first.
    Check(ClipFrameCount(1001000000, 60000, 1001) == 60, "sixty periods are 60 frames");
    Check(ClipFrameCount(1001000001, 60000, 1001) == 61, "a nanosecond past sixty periods is 61 frames");
    Check(ClipFrameCount(2 * kSecond, 25, 1) == 50, "two seconds at 25 are 50 frames");
    Check(ClipFrameCount(2 * kSecond + 1, 25, 1) == 51, "a nanosecond past two seconds at 25 is 51 frames");
    Check(ClipFrameCount(2 * kSecond - 1, 25, 1) == 50, "a nanosecond short of two seconds at 25 is 50 frames");
    Check(
        !ClipFrameCount(kSecond, 0, 1) && !ClipFrameCount(kSecond, 30, 0) && !ClipFrameCount(kSecond, -30, 1),
        "a rate that is not positive has no count");
    Check(!ClipFrameCount(UINT64_MAX, 2000000000, 1), "a count that does not fit is refused");

    // The count is of the frames whose time from the first frame is less than the length, whichever frame
    // of the recording is the first and however its time was truncated to nanoseconds.
    for (const auto& rate : {std::pair<int, int>{25, 1}, {30, 1}, {30000, 1001}, {60000, 1001}, {120000, 1001}}) {
      for (const uint64_t first : {uint64_t{0}, uint64_t{1}, uint64_t{3597}, uint64_t{16184}, uint64_t{431999}}) {
        for (const uint64_t length :
             {uint64_t{1},
              uint64_t{1000000},
              uint64_t{250000000},
              uint64_t{251000000},
              kSecond,
              uint64_t{1001000000},
              uint64_t{1001000001},
              5 * kSecond,
              60 * kSecond}) {
          const auto count = ClipFrameCount(length, rate.first, rate.second);
          Check(count.has_value() && *count >= 1, "a positive length holds a frame");
          const auto origin = FrameTime(first, rate.first, rate.second);
          // Exactly: frame k of the run lies k periods after the first.
          const auto inside = [&](uint64_t k) {
            return static_cast<unsigned __int128>(k) * rate.second * kSecond <
                static_cast<unsigned __int128>(length) * rate.first;
          };
          Check(inside(*count - 1) && !inside(*count), "the count is not the frames before the length");
          for (const uint64_t k : {uint64_t{0}, *count - 1, *count, *count + 1}) {
            const auto elapsed = FrameTime(first + k, rate.first, rate.second) - origin;
            Check(ClipFramePlace(elapsed, rate.first, rate.second) == k, "a frame's time does not give its place");
          }
        }
      }
    }
    Check(!ClipFramePlace(kSecond, 0, 1) && !ClipFramePlace(UINT64_MAX, 2000000000, 1), "an unusable place");
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
  return 0;
}
