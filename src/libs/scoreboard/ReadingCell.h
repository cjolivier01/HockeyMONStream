#pragma once

#include <cstdint>

namespace hm::scoreboard {
struct ReadingCell {
  int x, y, w, h;
  bool dot;
  // 0 moves with the game clock. n moves with local anchor n - 1.
  int anchor{};
};
// Up to four game clock formats can register against one or two lit punctuation lamps.
struct ClockAnchor {
  int dot_count{}, dots[2]{};
  int blank_count{}, blanks[4]{};
};
inline constexpr int kLocalAnchors = 8;
struct ClockRegistration {
  int radius{}, count{};
  ClockAnchor formats[4]{};
  // The two colon lamps of each field that re-centres on them near the game clock's offset.
  int local_count{}, locals[kLocalAnchors][2]{};
};
// The registration scratch holds a score for each translation of the game
// clock, then one offset pair for the game clock and one for each local
// anchor, then one int: 1 when the game clock's lamps were found, 0 when they
// were not. The game clock's cells are then read where the layout has them.
inline int RegistrationScores(const ClockRegistration& registration) {
  const int side = 2 * registration.radius + 1;
  return registration.count ? side * side : 0;
}
// Where that int is in the scratch.
inline int RegistrationFound(const ClockRegistration& registration) {
  return RegistrationScores(registration) + 2 * (1 + registration.local_count);
}
inline int RegistrationScratch(const ClockRegistration& registration) {
  if (!registration.count && !registration.local_count)
    return 0;
  return RegistrationFound(registration) + 1;
}
// On digit cells, 0..9 is a numeral. Dot cells return 0 or 1.
inline constexpr int8_t kBlank = -1;
inline constexpr int8_t kUnreadable = -2;
// A digit cell's strength is the brightness of its strongest segment, 0..255.
// The kernel measures it twice: in the light the cell is read by, and in the
// pixels as the camera gave them. The two differ only on a board of red LEDs,
// whose digits are read by their red light alone. A cell that left the board
// gets the highest in both: nothing shows that it is dark.
inline constexpr uint8_t kOffBoard = 255;
} // namespace hm::scoreboard
