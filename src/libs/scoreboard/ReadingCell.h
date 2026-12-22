#pragma once

#include <cstdint>

namespace hm::scoreboard {
struct ReadingCell {
  int x, y, w, h;
  bool dot;
};
// On digit cells, 0..9 is a numeral. Dot cells return 0 or 1.
inline constexpr int8_t kBlank = -1;
inline constexpr int8_t kUnreadable = -2;
} // namespace hm::scoreboard
