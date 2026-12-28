#pragma once

// Frame times as the web service's YAML writer leaves them, for the tests of whatever reads a saved
// reference: the time as native can write it, plain, and the scalar that PyYAML's safe_load and safe_dump
// leave in its place. yaml11_frame_times.py makes the data with the library itself; nothing here is by hand.

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace hm::testdata {

// kind: "noise" (a fraction that came back with float noise), "seconds" (a fraction that came back as plain
// seconds), "whole" (whole seconds written with .000), "integer" (whole seconds from ten hours) and
// "unchanged" (whole seconds below ten hours, which stay text).
struct Yaml11FrameTime {
  const char* kind;
  const char* written;
  const char* left;
};

inline constexpr Yaml11FrameTime kYaml11FrameTimes[] = {
#define YAML11_TIME(kind, written, left) {kind, written, left},
#define YAML11_RANGE(first, last, count, noisy, digest)
#include "src/libs/common/testdata/yaml11_frame_times.inc"
#undef YAML11_TIME
#undef YAML11_RANGE
};

// Every millisecond from `first` up to `last`, each written HH:MM:SS.mmm: how many the library left with
// more than three decimals, and the FNV-1a hash of the library's lines "written left\n" in order.
struct Yaml11FrameTimeRange {
  int64_t first;
  int64_t last;
  int64_t count;
  int64_t noisy;
  uint64_t digest;
};

inline constexpr Yaml11FrameTimeRange kYaml11FrameTimeRange = {
#define YAML11_TIME(kind, written, left)
#define YAML11_RANGE(first, last, count, noisy, digest) first, last, count, noisy, digest
#include "src/libs/common/testdata/yaml11_frame_times.inc"
#undef YAML11_TIME
#undef YAML11_RANGE
};

// HH:MM:SS.mmm.
inline std::string Yaml11Written(int64_t milliseconds) {
  const int64_t whole = milliseconds / 1000;
  char text[32];
  std::snprintf(
      text,
      sizeof text,
      "%02d:%02d:%02d.%03d",
      int(whole / 3600),
      int(whole / 60 % 60),
      int(whole % 60),
      int(milliseconds % 1000));
  return text;
}

// The number the library makes of a plain HH:MM:SS.mmm, by its own arithmetic: the parts from the right,
// each times a growing power of sixty, summed in floating point, and the sum written in its shortest form.
// Yaml11Digest over a range says whether this is the library's result for every time in it.
inline std::string Yaml11Seconds(int64_t milliseconds) {
  const int64_t whole = milliseconds / 1000;
  // The library parses "SS.mmm". The quotient of the two integers is the same double, since a division and a
  // parse both round the exact value once, and it does not follow the process locale as strtod does.
  double value = 0.0;
  value += double(milliseconds % 60000) / 1000.0 * 1;
  value += double(whole / 60 % 60) * 60;
  value += double(whole / 3600) * 3600;
  char text[64];
  const auto end = std::to_chars(text, text + sizeof text, value, std::chars_format::fixed);
  std::string seconds(text, end.ptr);
  return seconds.find('.') == std::string::npos ? seconds + ".0" : seconds;
}

inline constexpr uint64_t kYaml11DigestSeed = 0xCBF29CE484222325ULL;

// FNV-1a over one more line "written left\n".
inline uint64_t Yaml11Digest(uint64_t digest, std::string_view written, std::string_view left) {
  const auto add = [&digest](std::string_view text) {
    for (const char character : text)
      digest = (digest ^ static_cast<unsigned char>(character)) * 0x100000001B3ULL;
  };
  add(written);
  add(" ");
  add(left);
  add("\n");
  return digest;
}

} // namespace hm::testdata
