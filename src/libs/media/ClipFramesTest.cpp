#include "hstream/src/libs/media/ClipFrames.h"

#include "hstream/src/libs/common/utils.h"

#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>

#include "yaml-cpp/yaml.h"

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

    // A run's length comes from times read to the nearest nanosecond. hhmmss_to_nanoseconds, which both runners'
    // option parsers call for the times they seek with, works in floating point and cuts at the nanosecond: it
    // reads 60.077 a nanosecond short, the clip to 61.078 a nanosecond long, and sixty frame periods would then be
    // a sixty-first frame. If the first check fails the parser has changed and these starts no longer show it.
    const auto nearest = [](const std::string& text) { return hm::hhmmss_to_nearest_nanoseconds(text); };
    Check(
        hm::hhmmss_to_nanoseconds("61.078") - hm::hhmmss_to_nanoseconds("60.077") == 1001000001ULL &&
            hm::hhmmss_to_nanoseconds("1.3") - hm::hhmmss_to_nanoseconds("0.3") == kSecond + 1,
        "the parser that cuts at the nanosecond no longer makes these two clips a nanosecond long");
    Check(
        nearest("60.077") == 60077000000ULL && nearest("61.078") == 61078000000ULL &&
            nearest("01:02.5") == 62500000000ULL && nearest("1:00:00") == 3600 * kSecond &&
            nearest("60") == 60 * kSecond && nearest("0.123456789") == 123456789ULL,
        "a time read to the nearest nanosecond");
    Check(
        ClipFrameCount(nearest("61.078") - nearest("60.077"), 60000, 1001) == 60,
        "sixty periods from 60.077 are 60 frames");
    // Every spelling the options take names the same nanosecond.
    for (const char* text : {"0.077", ".077", "+0.077", " 0.077", "7.7e-2", "00:00:00.077", "0:0.077"}) {
      Check(
          nearest(text) == 77000000ULL && ClipFrameCount(nearest("1.078") - nearest(text), 60000, 1001) == 60,
          std::string("sixty periods from the start written '") + text + "' are 60 frames");
    }
    Check(
        nearest("60.") == 60 * kSecond && nearest("6.0077e1") == 60077000000ULL && nearest("+60.077") == 60077000000ULL,
        "a start without a fraction, with an exponent or with a sign");
    // A start the desktop saved: milliseconds made a double, which yaml-cpp writes with seventeen digits, so
    // 00:01:00.077 is saved as 60.076999999999998, and which the runners read back as a double. The text is the
    // pinned library's own.
    const auto saved = [](uint64_t milliseconds) {
      YAML::Emitter out;
      out << static_cast<double>(milliseconds) / 1000.0;
      return hm::seconds_to_nearest_nanoseconds(YAML::Load(out.c_str()).as<double>());
    };
    Check(
        saved(60077) == 60077000000ULL && ClipFrameCount(nearest("61.078") - saved(60077), 60000, 1001) == 60,
        "sixty periods from a saved start of 60.077 are 60 frames");
    Check(
        ClipFrameCount(nearest("61.032") - saved(60031), 60000, 1001) == 60,
        "sixty periods from a saved start of 60.031 are 60 frames");
    Check(ClipFrameCount(nearest("1.3") - saved(300), 30, 1) == 30, "a second from a saved start of 0.3 is 30 frames");
    // Every start in milliseconds of the first ten minutes, as an option and as a double the desktop saved.
    for (uint64_t milliseconds = 0; milliseconds < 600000; ++milliseconds) {
      char from[32], to[32];
      std::snprintf(
          from,
          sizeof from,
          "%llu.%03llu",
          static_cast<unsigned long long>(milliseconds / 1000),
          static_cast<unsigned long long>(milliseconds % 1000));
      std::snprintf(
          to,
          sizeof to,
          "%llu.%03llu",
          static_cast<unsigned long long>((milliseconds + 1001) / 1000),
          static_cast<unsigned long long>((milliseconds + 1001) % 1000));
      const uint64_t end = nearest(to);
      const uint64_t double_start = hm::seconds_to_nearest_nanoseconds(static_cast<double>(milliseconds) / 1000.0);
      if (ClipFrameCount(end - nearest(from), 60000, 1001) != 60 ||
          ClipFrameCount(end - double_start, 60000, 1001) != 60)
        throw std::runtime_error(std::string("sixty periods from ") + from + " are not 60 frames");
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
  return 0;
}
