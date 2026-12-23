#pragma once

#include <cstdint>

namespace hm::scoreboard {
struct ReadingCell {
  int x, y, w, h;
  bool dot;
};
// Up to four game clock formats can register against one or two lit punctuation lamps.
struct ClockAnchor {
  int dot_count{}, dots[2]{};
  int blank_count{}, blanks[4]{};
};
struct ClockRegistration {
  int radius{}, count{};
  ClockAnchor formats[4]{};
};
// On digit cells, 0..9 is a numeral. Dot cells return 0 or 1.
inline constexpr int8_t kBlank = -1;
inline constexpr int8_t kUnreadable = -2;
} // namespace hm::scoreboard
