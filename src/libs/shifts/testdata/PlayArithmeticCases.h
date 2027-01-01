#pragma once

// Numbers with the answer numpy or Python gives for them. But for the four sums of fewer than eight numbers,
// a simpler arithmetic gives another answer on each row. play_arithmetic_cases.py finds the numbers and
// writes play_arithmetic_cases.inc, and says what each row is and which other arithmetic the rows tell apart.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hm::shifts::testdata {

// One row of play_arithmetic_cases.inc is one macro call; each table here defines the row it reads and
// leaves the others empty.

struct PlaySumCase {
  size_t n;
  uint64_t seed;
  uint32_t mean; // the bits of the single-precision mean
};
inline constexpr PlaySumCase kPlaySumCases[] = {
#define PLAY_SUM_CASE(n, seed, bits) {n, seed, bits},
#define PLAY_QUANTILE_CASE(a, b, bits25, bits50, bits90)
#define PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods)
#define PLAY_GAP_CASE(a, b, length, at, answer)
#include "src/libs/shifts/testdata/play_arithmetic_cases.inc"
#undef PLAY_SUM_CASE
#undef PLAY_QUANTILE_CASE
#undef PLAY_TOTAL_CASE
#undef PLAY_GAP_CASE
};

struct PlayQuantileCase {
  double a, b;
  uint32_t quartile, median, ninth_decile; // their bits in single precision
};
inline constexpr PlayQuantileCase kPlayQuantileCases[] = {
#define PLAY_SUM_CASE(n, seed, bits)
#define PLAY_QUANTILE_CASE(a, b, bits25, bits50, bits90) {a, b, bits25, bits50, bits90},
#define PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods)
#define PLAY_GAP_CASE(a, b, length, at, answer)
#include "src/libs/shifts/testdata/play_arithmetic_cases.inc"
#undef PLAY_SUM_CASE
#undef PLAY_QUANTILE_CASE
#undef PLAY_TOTAL_CASE
#undef PLAY_GAP_CASE
};

struct PlayTotalCase {
  int64_t origin; // the grid's sample the run begins at
  size_t lead; // samples of stoppage before the first play
  std::array<size_t, 9> pieces; // samples of play and of stoppage in turn
  size_t periods;
};
inline constexpr PlayTotalCase kPlayTotalCases[] = {
#define PLAY_SUM_CASE(n, seed, bits)
#define PLAY_QUANTILE_CASE(a, b, bits25, bits50, bits90)
#define PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods) \
  {origin, lead, {p0, gap, p1, g1, p2, g2, p3, g3, p4}, periods},
#define PLAY_GAP_CASE(a, b, length, at, answer)
#include "src/libs/shifts/testdata/play_arithmetic_cases.inc"
#undef PLAY_SUM_CASE
#undef PLAY_QUANTILE_CASE
#undef PLAY_TOTAL_CASE
#undef PLAY_GAP_CASE
};

struct PlayGapCase {
  double a, b; // a signal's values on either side of a gap: single-precision numbers
  size_t length; // how many samples lie from the one to the other
  size_t at; // the sample of the gap that is asked for, counted from the first value
  double answer; // what that sample holds once the gap is filled
};
inline constexpr PlayGapCase kPlayGapCases[] = {
#define PLAY_SUM_CASE(n, seed, bits)
#define PLAY_QUANTILE_CASE(a, b, bits25, bits50, bits90)
#define PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods)
#define PLAY_GAP_CASE(a, b, length, at, answer) {a, b, length, at, answer},
#include "src/libs/shifts/testdata/play_arithmetic_cases.inc"
#undef PLAY_SUM_CASE
#undef PLAY_QUANTILE_CASE
#undef PLAY_TOTAL_CASE
#undef PLAY_GAP_CASE
};

// The numbers of a sum's row, as the script's Sum(n, seed) makes them: multiples of 1/1024 between -1 and
// 1 from splitmix64 and, from three numbers on, +2^60 and -2^60 in two of their places.
inline std::vector<double> PlaySumValues(size_t n, uint64_t seed) {
  uint64_t state = seed;
  const auto below = [&state](uint64_t limit) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return (z ^ (z >> 31)) % limit;
  };
  std::vector<double> values(n);
  for (double& value : values)
    value = (static_cast<double>(below(2048)) - 1024.0) / 1024.0;
  if (n >= 3) {
    const size_t first = below(n), second = (first + 1 + below(n - 1)) % n;
    values[first] = 0x1p60;
    values[second] = -0x1p60;
  }
  return values;
}

} // namespace hm::shifts::testdata
