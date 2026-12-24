#pragma once

#include <cstdint>

#if defined(__CUDACC__) || defined(__HIPCC__)
#define HM_SCOREBOARD_HOST_DEVICE __host__ __device__
#else
#define HM_SCOREBOARD_HOST_DEVICE
#endif

namespace hm::scoreboard {
// The segments of a numeral, one bit each: 1 top, 2 upper right, 4 lower right, 8 bottom, 16 lower left,
// 32 upper left, 64 middle. A layout names them a to g in that order.
HM_SCOREBOARD_HOST_DEVICE inline int Glyph(int numeral) {
  constexpr int glyphs[10] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
  return glyphs[numeral];
}
// A digit with dead segments shows two numerals alike when their working segments are the same. The class of a
// numeral is every numeral it shows alike, one bit each: bit n for numeral n. With no dead segment that is the
// numeral alone.
HM_SCOREBOARD_HOST_DEVICE inline int NumeralClass(int numeral, int dead) {
  int numerals = 0;
  for (int other = 0; other < 10; ++other)
    if (((Glyph(other) ^ Glyph(numeral)) & ~dead) == 0)
      numerals |= 1 << other;
  return numerals;
}
struct ReadingCell {
  int x, y, w, h;
  bool dot;
  // The segments of this digit that never light, as glyph bits. They take no part in what the kernel measures of
  // the cell. A separator has none.
  uint8_t dead{};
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
// On digit cells, 0..9 is a numeral: the lowest of its class, which NumeralClass gives from the cell's dead
// segments. Dot cells return 0 or 1.
inline constexpr int8_t kBlank = -1;
inline constexpr int8_t kUnreadable = -2;
// A digit cell's strength is the brightness of its strongest working segment, 0..255.
// The kernel measures it twice: in the light the cell is read by, and in the
// pixels as the camera gave them. The two differ only on a board of red LEDs,
// whose digits are read by their red light alone. A cell that left the board
// gets the highest in both: nothing shows that it is dark.
inline constexpr uint8_t kOffBoard = 255;
} // namespace hm::scoreboard

#undef HM_SCOREBOARD_HOST_DEVICE
