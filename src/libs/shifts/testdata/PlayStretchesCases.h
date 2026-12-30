#pragma once

// A made-up game of tracked boxes, and what the measured play detector made of it. PlayStretches.cpp is a
// port of a detector that was written and measured in Python; play_stretches_cases.py makes this game by
// formula, hands it to that program and writes play_stretches_cases.inc from its answer. MakePlayCaseGame
// repeats the formula with the same integers and has to arrive at the same rows: the table's digest of the
// rows says whether it did. Nothing here is by hand, and nothing is of a real game.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/PlayStretches.h"

namespace hm::shifts::testdata {

// ---- The table. One row of play_stretches_cases.inc is one macro call; each table here defines the row it
// reads and leaves the others empty.

struct PlayCaseGame {
  size_t samples, boxes;
  uint64_t rows_digest;
  size_t plays; // the play pieces of the schedule
};
inline constexpr PlayCaseGame kPlayCaseGame = {
#define PLAY_CASE_GAME(samples, boxes, digest, plays) samples, boxes, digest, plays
#define PLAY_CASE_SIGNALS(digest)
#define PLAY_CASE_INPUTS(digest)
#define PLAY_CASE_STRETCH(start, end)
#define PLAY_CASE_PERIOD(number, start, end)
#include "src/libs/shifts/testdata/play_stretches_cases.inc"
#undef PLAY_CASE_GAME
#undef PLAY_CASE_SIGNALS
#undef PLAY_CASE_INPUTS
#undef PLAY_CASE_STRETCH
#undef PLAY_CASE_PERIOD
};
// The digest of every sample's time and eight signals, and of its 48 inputs.
inline constexpr uint64_t kPlayCaseSignalsDigest =
#define PLAY_CASE_GAME(samples, boxes, digest, plays)
#define PLAY_CASE_SIGNALS(digest) digest
#define PLAY_CASE_INPUTS(digest)
#define PLAY_CASE_STRETCH(start, end)
#define PLAY_CASE_PERIOD(number, start, end)
#include "src/libs/shifts/testdata/play_stretches_cases.inc"
#undef PLAY_CASE_GAME
#undef PLAY_CASE_SIGNALS
#undef PLAY_CASE_INPUTS
#undef PLAY_CASE_STRETCH
#undef PLAY_CASE_PERIOD
    ;
inline constexpr uint64_t kPlayCaseInputsDigest =
#define PLAY_CASE_GAME(samples, boxes, digest, plays)
#define PLAY_CASE_SIGNALS(digest)
#define PLAY_CASE_INPUTS(digest) digest
#define PLAY_CASE_STRETCH(start, end)
#define PLAY_CASE_PERIOD(number, start, end)
#include "src/libs/shifts/testdata/play_stretches_cases.inc"
#undef PLAY_CASE_GAME
#undef PLAY_CASE_SIGNALS
#undef PLAY_CASE_INPUTS
#undef PLAY_CASE_STRETCH
#undef PLAY_CASE_PERIOD
    ;
// The detector's stretches and periods, in hundredths of a second.
struct PlayCaseStretch {
  int64_t start, end;
};
struct PlayCasePeriod {
  int number;
  int64_t start, end;
};
inline constexpr PlayCaseStretch kPlayCaseStretches[] = {
#define PLAY_CASE_GAME(samples, boxes, digest, plays)
#define PLAY_CASE_SIGNALS(digest)
#define PLAY_CASE_INPUTS(digest)
#define PLAY_CASE_STRETCH(start, end) {start, end},
#define PLAY_CASE_PERIOD(number, start, end)
#include "src/libs/shifts/testdata/play_stretches_cases.inc"
#undef PLAY_CASE_GAME
#undef PLAY_CASE_SIGNALS
#undef PLAY_CASE_INPUTS
#undef PLAY_CASE_STRETCH
#undef PLAY_CASE_PERIOD
};
inline constexpr PlayCasePeriod kPlayCasePeriods[] = {
#define PLAY_CASE_GAME(samples, boxes, digest, plays)
#define PLAY_CASE_SIGNALS(digest)
#define PLAY_CASE_INPUTS(digest)
#define PLAY_CASE_STRETCH(start, end)
#define PLAY_CASE_PERIOD(number, start, end) {number, start, end},
#include "src/libs/shifts/testdata/play_stretches_cases.inc"
#undef PLAY_CASE_GAME
#undef PLAY_CASE_SIGNALS
#undef PLAY_CASE_INPUTS
#undef PLAY_CASE_STRETCH
#undef PLAY_CASE_PERIOD
};

// ---- The digest: FNV-1a's step taken a 64-bit word at a time. A number that is not a number counts as one
// word, whatever its bits.

inline constexpr uint64_t kPlayCaseDigestSeed = 0xcbf29ce484222325ull;
inline uint64_t PlayCaseDigest(uint64_t digest, uint64_t word) {
  return (digest ^ word) * 0x100000001b3ull;
}
inline uint64_t PlayCaseDigest(uint64_t digest, double number) {
  uint64_t word = 0x7ff8000000000000ull;
  if (number == number)
    std::memcpy(&word, &number, sizeof word);
  return PlayCaseDigest(digest, word);
}

// ---- The game, as play_stretches_cases.py makes it. Lengths are in eighths of a pixel and in samples.

inline constexpr double kPlayCaseCanvasWidth = 9600;
inline constexpr int64_t kPlayCasePeriodNs = 100100000;

struct PlayCase {
  PlayTracks tracks; // every sample of the ten-a-second grid and its boxes
  uint64_t rows_digest = kPlayCaseDigestSeed;
  std::vector<std::pair<size_t, size_t>> designed; // each play of the schedule: its first sample, one past its last
};

inline PlayCase MakePlayCaseGame() {
  struct Spot {
    int64_t x, y;
  };
  constexpr int64_t kX0 = 6400, kX1 = 70400, kY0 = 5600, kY1 = 13600;
  constexpr Spot kCentre = {38400, 9600}, kLeftDot = {26400, 8000}, kRightDot = {50400, 11200};
  constexpr int kBodies = 12;
  constexpr int64_t kBoxWidth = 48;
  constexpr size_t kFewUntil = 4, kTwiceAt = 777, kShortFrom = 1000, kShortUntil = 1010;
  constexpr int kShortBody = 5, kCrowd = 140;
  constexpr size_t kCrowdSamples = 12;
  constexpr uint64_t kCrowdId = 100000;

  // The schedule. P: play. W: walk to the spot. D: drift. S: stand at the spot.
  struct Phase {
    char kind;
    size_t samples;
    Spot spot;
  };
  std::vector<Phase> schedule = {{'S', 40, kCentre}};
  const auto period = [&schedule](std::vector<size_t> plays, std::vector<size_t> walks, std::vector<Spot> spots) {
    for (size_t i = 0; i < plays.size(); ++i) {
      schedule.push_back({'P', plays[i], {0, 0}});
      if (i < walks.size()) {
        schedule.push_back({'W', walks[i], spots[i]});
        schedule.push_back({'S', 30, spots[i]});
      }
    }
  };
  const auto interval = [&schedule, kCentre](size_t first, size_t drift, size_t last, Spot spot) {
    schedule.push_back({'W', first, kCentre});
    schedule.push_back({'D', drift, {0, 0}});
    schedule.push_back({'W', last, spot});
    schedule.push_back({'S', 30, spot});
  };
  period({420, 610, 380, 720, 540}, {200, 190, 230, 180}, {kLeftDot, kRightDot, kLeftDot, kCentre});
  interval(150, 350, 220, kCentre);
  period({500, 330}, {210}, {kRightDot});
  interval(300, 400, 250, kLeftDot); // the long stoppage inside the second period
  period({650, 470, 720}, {220, 200}, {kLeftDot, kRightDot});
  interval(160, 380, 210, kCentre);
  period({560, 450, 700, 390, 570}, {190, 240, 200, 210}, {kRightDot, kLeftDot, kCentre, kLeftDot});
  schedule.push_back({'W', 120, kCentre});
  schedule.push_back({'S', 60, kCentre});

  // splitmix64.
  uint64_t state = 20261229;
  const auto next = [&state]() {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  };
  const auto below = [&next](uint64_t n) { return static_cast<int64_t>(next() % n); };

  std::array<int64_t, kBodies> x{}, y{}, height{}, speed{}, direction{};
  std::array<uint64_t, kBodies> id{};
  std::array<size_t, kBodies> until{};
  for (int i = 0; i < kBodies; ++i) {
    x[i] = kCentre.x + ((i % 4) - 2) * 480 + 240;
    y[i] = kCentre.y + ((i / 4) - 1) * 640;
    height[i] = 110 + 4 * i;
    id[i] = static_cast<uint64_t>(i) + 1;
  }
  uint64_t next_id = kBodies + 1;
  int64_t flow = 0;
  size_t flow_until = 0, k = 0;
  int drifts = 0;

  PlayCase made;
  made.tracks.canvas_width = kPlayCaseCanvasWidth;
  const auto add = [&made](size_t sample, uint64_t box_id, double left, double top, double width, double tall) {
    made.tracks.boxes.push_back({sample, box_id, left, top, width, tall});
    made.rows_digest = PlayCaseDigest(made.rows_digest, static_cast<uint64_t>(sample));
    made.rows_digest = PlayCaseDigest(made.rows_digest, box_id);
    for (const double number : {left, top, width, tall})
      made.rows_digest = PlayCaseDigest(made.rows_digest, number);
  };
  for (const Phase& phase : schedule) {
    drifts += phase.kind == 'D';
    if (phase.kind == 'P')
      made.designed.emplace_back(k, k + phase.samples);
    for (size_t left = phase.samples; left > 0; --left, ++k) {
      if (phase.kind == 'P') { // the play turns round before it reaches an end, and likes the middle
        int64_t sum = 0;
        for (const int64_t value : x)
          sum += value;
        const int64_t middle = sum / kBodies;
        if (middle > 54400) {
          flow = 1;
        } else if (middle < 22400) {
          flow = 0;
        } else if (k >= flow_until) {
          flow = below(3) ? (middle < kCentre.x ? 0 : 1) : below(2);
          flow_until = k + 60 + static_cast<size_t>(below(60));
        }
      }
      made.tracks.pts_ns.push_back(static_cast<int64_t>(k) * kPlayCasePeriodNs);
      for (int i = 0; i < kBodies; ++i) {
        if (phase.kind == 'P' || (phase.kind == 'D' && i % 2 == 0)) {
          if (k >= until[i]) {
            if (phase.kind == 'P') {
              direction[i] = below(4) ? flow : 2 + below(2);
              const int64_t pace = below(3); // slow, middling, fast: all three are drawn, one is taken
              const int64_t slow = 32 + below(32), middling = 72 + below(48), fast = 128 + below(104);
              speed[i] = pace == 0 ? slow : pace == 1 ? middling : fast;
              if (direction[i] >= 2)
                speed[i] /= 2;
            } else {
              direction[i] = below(4);
              speed[i] = 8 + below(24);
            }
            until[i] = k + 8 + static_cast<size_t>(below(16));
          }
          for (int attempt = 0; attempt < 2; ++attempt) { // a body that would leave the ice turns round
            const int64_t nx = x[i] + (direction[i] == 0 ? speed[i] : direction[i] == 1 ? -speed[i] : 0);
            const int64_t ny = y[i] + (direction[i] == 2 ? speed[i] : direction[i] == 3 ? -speed[i] : 0);
            if (kX0 <= nx && nx <= kX1 && kY0 <= ny && ny <= kY1) {
              x[i] = nx;
              y[i] = ny;
              break;
            }
            direction[i] ^= 1;
          }
        } else if (phase.kind == 'W') { // along the ice first, then across, fast enough to be there in time
          until[i] = 0;
          const int64_t tx = phase.spot.x + ((i % 4) - 2) * 480 + 240, ty = phase.spot.y + ((i / 4) - 1) * 640;
          const int64_t away = std::llabs(tx - x[i]) + std::llabs(ty - y[i]);
          const int64_t step = std::min<int64_t>(
              120, std::max<int64_t>(16 + (i * 7) % 32, away * 13 / (10 * static_cast<int64_t>(left))));
          if (x[i] != tx)
            x[i] = std::llabs(tx - x[i]) <= step ? tx : x[i] + (tx > x[i] ? step : -step);
          else if (y[i] != ty)
            y[i] = std::llabs(ty - y[i]) <= step ? ty : y[i] + (ty > y[i] ? step : -step);
        } else {
          until[i] = 0;
        }
        if (below(400) == 0) // the tracker gives the body a new id
          id[i] = next_id++;
        if (below(50) == 0) // and misses it for a sample
          continue;
        if (k == 0 || (k < kFewUntil && i >= 5))
          continue;
        const int64_t tall = i == kShortBody && kShortFrom <= k && k < kShortUntil ? 1 : height[i];
        const double box_left = static_cast<double>(x[i] - 4 * kBoxWidth) / 8.0;
        const double box_top = static_cast<double>(y[i]) / 8.0 - static_cast<double>(tall);
        add(k, id[i], box_left, box_top, static_cast<double>(kBoxWidth), static_cast<double>(tall));
        if (k == kTwiceAt && i == 3)
          add(k, id[i], box_left + 16.0, box_top, static_cast<double>(kBoxWidth), static_cast<double>(tall));
      }
      const size_t into = phase.samples - left;
      if (phase.kind == 'D' && drifts == 3 && into >= 100 && into < 100 + kCrowdSamples)
        for (int j = 0; j < kCrowd; ++j)
          add(k, kCrowdId + static_cast<uint64_t>(j), 1000.0 + 50 * j, 580.0, 40.0, 120.0);
    }
  }
  return made;
}

} // namespace hm::shifts::testdata
