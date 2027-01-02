#pragma once

// Made-up games, and what the measured shift solver's front end and first decoder made of each.
// SolverFront.cpp and SolverPaths.cpp are a port of a solver that was written and measured in Python;
// solver_cases.py makes these games by formula, a tool beside that program hands them to it, and
// solver_cases.inc is what it answered. MakeSolverCaseGame repeats the formula with the same integers and has
// to arrive at the same evidence: the table's digest of each game says whether it did. Nothing here is by
// hand, and nothing is of a real game.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/SolverGround.h"

namespace hm::shifts::testdata {

// ---- The table. One row of solver_cases.inc is one macro call; each table here defines the row it reads
// and leaves the others empty.

struct SolverCaseGameRow {
  const char* game;
  uint64_t digest;
  size_t instants, looks, tracks, play;
};
struct SolverCaseColourRow {
  const char* run;
  int64_t labelled_a, labelled_b;
  bool fitted;
  double agreement, z_sum, z_abs;
  std::array<double, 6> chest; // team A's lightness and two colour axes, then team B's
};
struct SolverCaseSegmentsRow {
  const char* run;
  size_t segments;
  uint64_t digest, look_digest;
  double colour_sum;
};
struct SolverCaseBeliefsRow {
  const char* run;
  size_t columns;
  uint64_t reads_digest;
  double weighted;
};
struct SolverCaseDiscoveredRow {
  const char* run;
  char team;
  int number;
  int64_t looks, segments;
  double explained;
};
struct SolverCaseReplacedRow {
  const char* run;
  char team;
  int number;
};
struct SolverCaseSkaterRow {
  const char* run;
  char team;
  int number;
  int64_t instants;
  size_t shifts;
  uint64_t digest;
  double sum_p;
};

#define SOLVER_CASE_GAME(...)
#define SOLVER_CASE_COLOUR(...)
#define SOLVER_CASE_SEGMENTS(...)
#define SOLVER_CASE_BELIEFS(...)
#define SOLVER_CASE_DISCOVERED(...)
#define SOLVER_CASE_REPLACED(...)
#define SOLVER_CASE_SKATER(...)

inline const std::vector<SolverCaseGameRow> kSolverCaseGames = {
#undef SOLVER_CASE_GAME
#define SOLVER_CASE_GAME(game, digest, instants, looks, tracks, play) {#game, digest, instants, looks, tracks, play},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_GAME
#define SOLVER_CASE_GAME(...)
};
inline const std::vector<SolverCaseColourRow> kSolverCaseColours = {
#undef SOLVER_CASE_COLOUR
#define SOLVER_CASE_COLOUR(run, a, b, fitted, agreement, z_sum, z_abs, la, aa, ba, lb, ab, bb) \
  {#run, a, b, fitted, agreement, z_sum, z_abs, {la, aa, ba, lb, ab, bb}},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_COLOUR
#define SOLVER_CASE_COLOUR(...)
};
inline const std::vector<SolverCaseSegmentsRow> kSolverCaseSegments = {
#undef SOLVER_CASE_SEGMENTS
#define SOLVER_CASE_SEGMENTS(run, segments, digest, look_digest, colour_sum) \
  {#run, segments, digest, look_digest, colour_sum},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_SEGMENTS
#define SOLVER_CASE_SEGMENTS(...)
};
inline const std::vector<SolverCaseBeliefsRow> kSolverCaseBeliefs = {
#undef SOLVER_CASE_BELIEFS
#define SOLVER_CASE_BELIEFS(run, columns, reads_digest, weighted) {#run, columns, reads_digest, weighted},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_BELIEFS
#define SOLVER_CASE_BELIEFS(...)
};
inline const std::vector<SolverCaseDiscoveredRow> kSolverCaseDiscovered = {
#undef SOLVER_CASE_DISCOVERED
#define SOLVER_CASE_DISCOVERED(run, team, number, looks, segments, explained) \
  {#run, team, number, looks, segments, explained},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_DISCOVERED
#define SOLVER_CASE_DISCOVERED(...)
};
inline const std::vector<SolverCaseReplacedRow> kSolverCaseReplaced = {
#undef SOLVER_CASE_REPLACED
#define SOLVER_CASE_REPLACED(run, team, number) {#run, team, number},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_REPLACED
#define SOLVER_CASE_REPLACED(...)
};
inline const std::vector<SolverCaseSkaterRow> kSolverCaseSkaters = {
#undef SOLVER_CASE_SKATER
#define SOLVER_CASE_SKATER(run, team, number, instants, shifts, digest, sum_p) \
  {#run, team, number, instants, shifts, digest, sum_p},
#include "src/libs/shifts/testdata/solver_cases.inc"
#undef SOLVER_CASE_SKATER
#define SOLVER_CASE_SKATER(...)
};
#undef SOLVER_CASE_GAME
#undef SOLVER_CASE_COLOUR
#undef SOLVER_CASE_SEGMENTS
#undef SOLVER_CASE_BELIEFS
#undef SOLVER_CASE_DISCOVERED
#undef SOLVER_CASE_REPLACED
#undef SOLVER_CASE_SKATER

// ---- Digests: FNV-1a's step taken a 64-bit word at a time.

class SolverCaseDigest {
 public:
  void Add(uint64_t word) {
    value_ = (value_ ^ word) * 0x100000001B3ull;
  }
  void Add(int64_t word) {
    Add(static_cast<uint64_t>(word));
  }
  void Add(double value) {
    uint64_t word = 0;
    std::memcpy(&word, &value, sizeof word);
    Add(word);
  }
  void Add(float value) {
    uint32_t word = 0;
    std::memcpy(&word, &value, sizeof word);
    Add(static_cast<uint64_t>(word));
  }
  uint64_t value() const {
    return value_;
  }

 private:
  uint64_t value_ = 0xCBF29CE484222325ull;
};

// ---- The games.

inline constexpr int64_t kSolverCaseStepNs = 100100000;
inline constexpr int64_t kSolverCaseStretchMs = 50000, kSolverCaseStopMs = 20000, kSolverCaseFirstMs = 10000;

using SolverCasePlayer = std::pair<char, int>; // a team and a number
using SolverCaseLines = std::array<std::vector<int>, 2>; // a team's two lines

struct SolverCaseSwap {
  size_t stretch;
  char team;
  int off, on;
  int64_t into_ms;
};
struct SolverCaseGhost {
  char team;
  int number;
  int64_t x, y;
};
struct SolverCaseOptions {
  uint64_t seed = 0;
  int64_t minutes = 6;
  int64_t burst_every_ms = 15000;
  SolverCaseLines a = {{{11, 12, 13, 14, 15}, {16, 17, 18, 19, 21}}};
  SolverCaseLines b = {{{31, 32, 33, 34, 35}, {36, 37, 38, 39, 41}}};
  std::vector<SolverCaseSwap> swaps;
  std::set<SolverCasePlayer> unread;
  std::vector<SolverCaseGhost> ghosts;
  // (team, number) -> (the number read instead, times in 1000)
  std::map<SolverCasePlayer, std::pair<int, int64_t>> misread;
  bool no_play = false, second = false, near = false;
};

// What a reader read: a text and a confidence in 1024ths; nothing is ("", 0).
struct SolverCaseRead {
  std::string text;
  int64_t confidence = 0;
};
struct SolverCaseLook {
  int64_t k = 0, ordinal = 0, track = 0;
  int64_t left = 0, top = 0; // quarter pixels
  std::array<int64_t, kEvidenceColourValues> colour{}; // thousandths
  SolverCaseRead band, torso, pinned;
};
struct SolverCaseTrack {
  int64_t sample = 0, ordinal = 0, ns = 0, track = 0;
  int64_t left = 0, top = 0;
};
struct SolverCaseGame {
  std::vector<int64_t> instants; // nanoseconds
  std::vector<SolverCaseLook> looks;
  std::vector<SolverCaseTrack> tracks;
  std::vector<std::pair<int64_t, int64_t>> play; // nanoseconds; none where the evidence is to hold no play
  std::vector<std::pair<int64_t, int64_t>> schedule; // the stretches that were played, milliseconds
  int64_t end_ms = 0;
  std::map<SolverCasePlayer, std::vector<std::pair<int64_t, int64_t>>> truth; // who was on, milliseconds
};

class SolverCaseRng { // splitmix64
 public:
  explicit SolverCaseRng(uint64_t seed) : state_(seed) {}
  uint64_t Next() {
    state_ += 0x9E3779B97F4A7C15ull;
    uint64_t z = state_;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  int64_t Below(int64_t n) {
    return static_cast<int64_t>(Next() % static_cast<uint64_t>(n));
  }

 private:
  uint64_t state_;
};

inline int64_t SolverCaseCeilDiv(int64_t a, int64_t b) {
  return (a + b - 1) / b;
}
// A triangle wave: from -amplitude up to +amplitude and back, once every `period` steps.
inline int64_t SolverCaseWave(int64_t p, int64_t period, int64_t amplitude) {
  const int64_t q = p % period;
  const int64_t v = 2 * q < period ? q : period - q;
  return (4 * amplitude * v) / period - amplitude;
}
// The 69 colour numbers of a dark (A) or a light (B) sweater, in thousandths.
inline std::array<int64_t, kEvidenceColourValues> SolverCaseSweater(char team, bool near) {
  std::array<int64_t, kEvidenceColourValues> v{};
  if (near && team == 'B') {
    v = SolverCaseSweater('A', false);
    for (const size_t c : {8, 18, 42, 52})
      v[c] += 12;
    for (const size_t c : {7, 41})
      v[c] -= 12;
    return v;
  }
  for (const size_t off : {0, 34}) {
    const std::array<int64_t, 7> dark = {22000, 20000, 2000, -8000, 40000, 45000, 70000};
    const std::array<int64_t, 7> light = {82000, 85000, 0, 2000, 215000, 215000, 210000};
    for (size_t i = 0; i < 7; ++i)
      v[off + i] = team == 'A' ? dark[i] : light[i];
    if (team == 'A') {
      v[off + 7] = 550;
      v[off + 8] = 150;
      v[off + 9] = 50;
      v[off + 10 + 8] = 250;
    } else {
      v[off + 7] = 30;
      v[off + 8] = 120;
      v[off + 9] = 800;
      v[off + 22] = 50;
    }
  }
  v[68] = 1000;
  return v;
}

inline SolverCaseGame MakeSolverCaseGame(const SolverCaseOptions& options) {
  SolverCaseRng rng(options.seed);
  SolverCaseGame game;
  for (int64_t t = kSolverCaseFirstMs; t + kSolverCaseStretchMs <= options.minutes * 60000 - 10000;
       t += kSolverCaseStretchMs + kSolverCaseStopMs)
    game.schedule.push_back({t, t + kSolverCaseStretchMs});
  const int64_t end = game.schedule.back().second + 5000;
  game.end_ms = end;
  struct Body {
    char team;
    int number;
    int64_t a, b;
    bool fixed;
    int64_t x, y;
  };
  // Who is on when: a stay runs from 8 s before its faceoff to 4 s after its whistle.
  std::vector<Body> bodies;
  for (size_t i = 0; i < game.schedule.size(); ++i) {
    const int64_t s = game.schedule[i].first, e = game.schedule[i].second;
    for (const char team : {'A', 'B'}) {
      std::vector<int> on = (team == 'A' ? options.a : options.b)[i % 2];
      for (const auto& swap : options.swaps)
        if (swap.stretch == i && swap.team == team) {
          bodies.push_back({team, swap.off, s - 8000, s + swap.into_ms - 2000, false, 0, 0});
          bodies.push_back({team, swap.on, s + swap.into_ms, e + 4000, false, 0, 0});
          on.erase(std::remove(on.begin(), on.end(), swap.off), on.end());
        }
      for (const int n : on)
        bodies.push_back({team, n, s - 8000, e + 4000, false, 0, 0});
    }
  }
  for (const auto& body : bodies)
    game.truth[{body.team, body.number}].push_back({std::max<int64_t>(body.a, 0), body.b});
  for (const auto& ghost : options.ghosts)
    bodies.push_back({ghost.team, ghost.number, 0, end, true, ghost.x, ghost.y});
  const int64_t last_sample = end * 1000000 / kSolverCaseStepNs;
  std::vector<int64_t> instants; // milliseconds
  for (int64_t ti = 250; ti < end; ti += 500)
    instants.push_back(ti);

  for (size_t index = 0; index < bodies.size(); ++index) {
    const Body& body = bodies[index];
    const int64_t track = static_cast<int64_t>(index) + 1;
    const int64_t a0 = std::max<int64_t>(body.a, 0);
    const int64_t j0 = SolverCaseCeilDiv(a0 * 1000000, kSolverCaseStepNs);
    const int64_t j1 = std::min(SolverCaseCeilDiv(body.b * 1000000, kSolverCaseStepNs), last_sample + 1);
    std::vector<int64_t> xs, ys; // the body's centre and feet, quarter pixels
    for (int64_t j = j0; j < j1; ++j) {
      int64_t x = 0, y = 0;
      if (body.fixed) {
        x = 4 * body.x + rng.Below(9) - 4;
        y = 4 * body.y + rng.Below(9) - 4;
      } else {
        // A lane of its own keeps most bodies apart; now and then two of neighbouring lanes meet.
        x = 4 * (200 + 225 * ((track * 37) % 16)) + SolverCaseWave(j + 40 * track, 157, 1040) + rng.Below(17) - 8;
        y = 4 * (300 + 25 * ((track * 11) % 24)) + SolverCaseWave(j + 52 * track + 52, 209, 320) + rng.Below(17) - 8;
      }
      xs.push_back(x);
      ys.push_back(y);
      game.tracks.push_back({j * 6 + 1, 0, j * kSolverCaseStepNs, track, x - 120, y - 600});
    }
    auto base = SolverCaseSweater(body.team, options.near);
    for (size_t c = 0; c < kEvidenceColourValues; ++c) {
      const int64_t spread = std::max<int64_t>(std::abs(base[c]), 50);
      base[c] += (rng.Below(81) * spread) / 1000 - (40 * spread) / 1000;
    }
    std::vector<int64_t> bursts;
    for (int64_t tb = a0 + 1000 + rng.Below(options.burst_every_ms - 1000); tb < body.b;
         tb += options.burst_every_ms * (600 + rng.Below(801)) / 1000)
      bursts.push_back(tb);
    const SolverCasePlayer player = {body.team, body.number};
    const int n = body.number;
    for (size_t k = 0; k < instants.size(); ++k) {
      const int64_t ti = instants[k];
      if (!(a0 <= ti && ti < body.b) || j1 <= j0)
        continue;
      // The body's box at the first sample at or after the instant.
      const int64_t j = std::min(std::max(SolverCaseCeilDiv(ti * 1000000, kSolverCaseStepNs), j0), j1 - 1);
      SolverCaseLook look;
      const bool in_burst =
          std::any_of(bursts.begin(), bursts.end(), [ti](int64_t tb) { return tb <= ti && ti < tb + 2000; });
      const bool readable = options.unread.count(player) == 0 && in_burst;
      if (readable && rng.Below(100) < 85) {
        std::string text = std::to_string(n);
        // One read in four is unsure: from 0.47 up to 0.8. The others lie from 0.8 up to 1.
        const int64_t c = rng.Below(1000);
        const int64_t confidence = c < 250 ? 480 + (c * 340) / 250 : 820 + ((c - 250) * 200) / 750;
        const auto wrong = options.misread.find(player);
        if (wrong != options.misread.end() && rng.Below(1000) < wrong->second.second)
          text = std::to_string(wrong->second.first);
        look.band = {text, confidence};
        // One read in four has a text from the other band too: the same, or its first digit alone.
        if (rng.Below(4) == 0) {
          look.torso.text = rng.Below(3) != 0 ? text : text.substr(0, 1);
          look.torso.confidence = 300 + rng.Below(720);
        }
      }
      if (options.second) {
        // The second reader: mostly what the stock reader read; at times the first digit alone, another last
        // digit, or a zero before the last digit; at times a read where the stock reader has none.
        const int64_t r = rng.Below(1000);
        std::string other;
        if (!look.band.text.empty()) {
          if (r < 600)
            other = look.band.text;
          else if (r < 650)
            other = std::to_string(n).substr(0, 1);
          else if (r < 700)
            other = std::to_string((n / 10) * 10 + (n + 3) % 10);
          else if (r < 720)
            other = "0" + std::to_string(n % 10);
        } else if (readable) {
          if (r < 300)
            other = std::to_string(n);
        } else if (r < 20) {
          other = std::to_string(n).substr(0, 1);
        }
        if (!other.empty()) {
          look.pinned.text = other;
          look.pinned.confidence = 700 + rng.Below(320);
        }
      }
      uint64_t r = rng.Next();
      for (size_t c = 0; c < kEvidenceColourValues; ++c) {
        r = r * 6364136223846793005ull + 1442695040888963407ull;
        look.colour[c] = base[c] + static_cast<int64_t>((r >> 33) % 41) - 20;
      }
      look.k = static_cast<int64_t>(k);
      look.track = track;
      look.left = xs[static_cast<size_t>(j - j0)] - 120;
      look.top = ys[static_cast<size_t>(j - j0)] - 600;
      game.looks.push_back(std::move(look));
    }
  }
  std::stable_sort(game.tracks.begin(), game.tracks.end(), [](const SolverCaseTrack& x, const SolverCaseTrack& y) {
    return x.sample != y.sample ? x.sample < y.sample : x.track < y.track;
  });
  std::stable_sort(game.looks.begin(), game.looks.end(), [](const SolverCaseLook& x, const SolverCaseLook& y) {
    return x.k != y.k ? x.k < y.k : x.track < y.track;
  });
  for (size_t i = 0; i < game.looks.size(); ++i)
    game.looks[i].ordinal = i > 0 && game.looks[i].k == game.looks[i - 1].k ? game.looks[i - 1].ordinal + 1 : 0;
  for (size_t i = 0; i < game.tracks.size(); ++i)
    game.tracks[i].ordinal =
        i > 0 && game.tracks[i].sample == game.tracks[i - 1].sample ? game.tracks[i - 1].ordinal + 1 : 0;
  for (const int64_t ti : instants)
    game.instants.push_back(ti * 1000000);
  if (!options.no_play)
    for (const auto& stretch : game.schedule)
      game.play.push_back({stretch.first * 1000000, stretch.second * 1000000});
  return game;
}

// A read's text as a number: its length times 100, plus its value.
inline int64_t SolverCaseTextWord(const std::string& text) {
  return text.empty() ? 0 : static_cast<int64_t>(text.size()) * 100 + std::atoi(text.c_str());
}
// The evidence a game is, value for value as the evidence file's tables hold it.
inline uint64_t SolverCaseGameDigest(const SolverCaseGame& game) {
  SolverCaseDigest digest;
  for (size_t k = 0; k < game.instants.size(); ++k) {
    digest.Add(static_cast<int64_t>(k));
    digest.Add(game.instants[k]);
  }
  for (const auto& look : game.looks) {
    digest.Add(look.k);
    digest.Add(look.ordinal);
    digest.Add(look.track);
    digest.Add(static_cast<double>(look.left) / 4.0);
    digest.Add(static_cast<double>(look.top) / 4.0);
    for (const auto* read : {&look.band, &look.torso, &look.pinned}) {
      digest.Add(SolverCaseTextWord(read->text));
      digest.Add(static_cast<double>(read->confidence) / 1024.0);
    }
    for (const int64_t c : look.colour)
      digest.Add(static_cast<float>(static_cast<double>(c) / 1000.0));
  }
  for (const auto& row : game.tracks) {
    digest.Add(row.sample);
    digest.Add(row.ordinal);
    digest.Add(row.ns);
    digest.Add(row.track);
    digest.Add(static_cast<double>(row.left) / 4.0);
    digest.Add(static_cast<double>(row.top) / 4.0);
  }
  for (const auto& stretch : game.play) {
    digest.Add(stretch.first);
    digest.Add(stretch.second);
  }
  return digest.value();
}

// The game as the tables of an evidence file: every box 60 by 150 pixels and inside the picture, a read
// row where a reader read something, one period where there is play, and both readers and both bands
// declared.
inline Evidence SolverCaseEvidence(const SolverCaseGame& game) {
  Evidence evidence;
  evidence.meta = {
      {"reader.pinned", "made-up"}, {"reader.stock", "made-up"}, {"band.band", "made-up"}, {"band.torso", "made-up"}};
  for (size_t k = 0; k < game.instants.size(); ++k) {
    EvidenceInstant instant;
    instant.k = static_cast<int64_t>(k);
    instant.frame = static_cast<int64_t>(k) * 30;
    instant.sample_id = instant.frame + 1;
    instant.pts_ns = game.instants[k];
    instant.archive_pts_ns = game.instants[k];
    evidence.instants.push_back(instant);
  }
  for (const auto& made : game.looks) {
    EvidenceLook look;
    look.k = made.k;
    look.ordinal = made.ordinal;
    look.track_id = static_cast<uint64_t>(made.track);
    look.left = static_cast<double>(made.left) / 4.0;
    look.top = static_cast<double>(made.top) / 4.0;
    look.width = 60;
    look.height = 150;
    look.score = 0.9;
    look.source_height = 150;
    look.in_source = true;
    look.inside_box = 1;
    for (size_t c = 0; c < kEvidenceColourValues; ++c)
      look.colour[c] = static_cast<float>(static_cast<double>(made.colour[c]) / 1000.0);
    ++evidence.instants[static_cast<size_t>(made.k)].looks;
    evidence.looks.push_back(look);
    const auto add = [&](const SolverCaseRead& what, const char* reader, const char* band) {
      if (what.text.empty())
        return;
      EvidenceRead read;
      read.k = made.k;
      read.ordinal = made.ordinal;
      read.reader = reader;
      read.band = band;
      read.inside = 1;
      read.text = what.text;
      read.confidence = static_cast<double>(what.confidence) / 1024.0;
      evidence.reads.push_back(read);
    };
    add(made.band, "stock", "band");
    add(made.torso, "stock", "torso");
    add(made.pinned, "pinned", "band");
  }
  for (const auto& made : game.tracks) {
    EvidenceTrack row;
    row.sample_id = made.sample;
    row.ordinal = made.ordinal;
    row.pts_ns = made.ns;
    row.track_id = static_cast<uint64_t>(made.track);
    row.left = static_cast<double>(made.left) / 4.0;
    row.top = static_cast<double>(made.top) / 4.0;
    row.width = 60;
    row.height = 150;
    row.score = 0.9;
    evidence.tracks10.push_back(row);
  }
  for (const auto& stretch : game.play)
    evidence.play.push_back({stretch.first, stretch.second});
  if (!game.play.empty())
    evidence.periods.push_back({1, game.play.front().first, game.play.back().second});
  return evidence;
}

// The games, by name, as solver_cases.py has them.
inline std::map<std::string, SolverCaseOptions> SolverCaseGames() {
  std::map<std::string, SolverCaseOptions> games;
  const auto game = [&games](const char* name, uint64_t seed, int64_t minutes) -> SolverCaseOptions& {
    SolverCaseOptions& options = games[name];
    options.seed = seed;
    options.minutes = minutes;
    return options;
  };
  const SolverCaseLines same = {{{11, 12, 13, 14, 15}, {16, 17, 18, 19, 21}}};
  const SolverCaseLines seven = {{{11, 12, 13, 7, 15}, {16, 17, 18, 19, 21}}};
  const SolverCaseLines ten = {{{31, 32, 33, 34, 35}, {36, 37, 38, 39, 10}}};
  game("two_lines", 1, 6);
  game("same_twice", 2, 4);
  game("number_on_both_teams", 3, 6).b = {{{17, 32, 33, 34, 35}, {36, 37, 38, 39, 41}}};
  game("change_on_the_fly", 4, 6).swaps = {{2, 'A', 13, 21, 25000}};
  game("roster_line_nobody_wears", 5, 6);
  game("number_the_roster_lacks", 6, 10);
  game("player_never_read", 7, 6).unread = {{'A', 15}};
  game("goalie_stands", 8, 6).ghosts = {{'A', 1, 300, 500}};
  game("standing_body", 9, 6).ghosts = {{'A', 12, 300, 500}};
  game("misread_team_mate", 10, 6).misread = {{{'A', 18}, {13, 200}}};
  {
    auto& options = game("one_digit_number", 11, 6);
    options.a = seven;
    options.b = ten;
  }
  game("few_reads", 12, 6).burst_every_ms = 45000;
  {
    auto& options = game("no_colour_labels", 13, 4);
    options.a = same;
    options.b = same;
  }
  game("nothing_to_solve", 14, 3);
  game("no_play", 14, 3).no_play = true;
  game("short_bench", 15, 4).b = {{{31, 32, 33, 34}, {31, 32, 33, 34}}};
  game("both_readers", 16, 4);
  {
    auto& options = game("second_reader", 17, 6);
    options.second = true;
    options.a = seven;
    options.b = ten;
  }
  game("near_colours", 18, 6).near = true;
  game("lacks_misread", 19, 10).misread = {{{'A', 18}, {22, 60}}};
  return games;
}

// A run: a game, how its roster differs from the game's players, and whether the second reader is in use
// beside the stock one.
struct SolverCaseRun {
  std::string name, game;
  std::vector<SolverCasePlayer> extra, goalies;
  std::map<SolverCasePlayer, int> replace; // (team, number) -> the number the roster prints
  bool empty = false, both = false;
};
inline std::vector<SolverCaseRun> SolverCaseRuns() {
  std::vector<SolverCaseRun> runs;
  const auto run = [&runs](const char* name, const char* game) -> SolverCaseRun& {
    runs.emplace_back();
    runs.back().name = name;
    runs.back().game = game;
    return runs.back();
  };
  run("two_lines", "two_lines");
  run("same_twice", "same_twice");
  run("number_on_both_teams", "number_on_both_teams");
  run("change_on_the_fly", "change_on_the_fly");
  run("roster_line_nobody_wears", "roster_line_nobody_wears").extra = {{'A', 99}};
  run("number_the_roster_lacks", "number_the_roster_lacks").replace = {{{'A', 21}, 75}};
  run("player_never_read", "player_never_read");
  run("goalie_stands", "goalie_stands").goalies = {{'A', 1}};
  run("standing_body", "standing_body");
  run("misread_team_mate", "misread_team_mate");
  run("one_digit_number", "one_digit_number");
  run("few_reads", "few_reads");
  run("no_colour_labels", "no_colour_labels");
  run("empty_roster", "nothing_to_solve").empty = true;
  run("no_play", "no_play");
  run("short_bench", "short_bench");
  run("one_reader", "both_readers");
  run("both_readers", "both_readers").both = true;
  run("second_reader", "second_reader").both = true;
  run("near_colours", "near_colours");
  run("two_numbers_lacking", "number_the_roster_lacks").replace = {{{'A', 21}, 75}, {{'A', 19}, 76}};
  {
    auto& made = run("replaced_by_reads", "lacks_misread");
    made.replace = {{{'A', 21}, 75}};
    made.extra = {{'A', 22}};
  }
  return runs;
}

// A run's roster: the game's players, each team's in the order of their numbers, with the run's changes.
inline SolverRoster SolverCaseRoster(const SolverCaseRun& run, const SolverCaseGame& game) {
  SolverRoster roster;
  if (run.empty)
    return roster;
  for (const auto& entry : game.truth) { // a map: by team, then by number
    const auto printed = run.replace.find(entry.first);
    (entry.first.first == 'A' ? roster.a : roster.b)
        .skaters.push_back(printed == run.replace.end() ? entry.first.second : printed->second);
  }
  for (const auto& player : run.extra)
    (player.first == 'A' ? roster.a : roster.b).skaters.push_back(player.second);
  for (const auto& player : run.goalies)
    (player.first == 'A' ? roster.a : roster.b).goalies.push_back(player.second);
  return roster;
}

} // namespace hm::shifts::testdata
