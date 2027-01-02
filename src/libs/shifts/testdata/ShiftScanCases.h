#pragma once

// What the scanner that was measured computes for made-up looks and pictures, as shift_scan_cases.py wrote
// it into shift_scan_cases.inc, and the formulas of that script's sequences and pictures, made again here.
// One row of the table is one macro call; each table below defines the row it reads and leaves the others
// empty.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace hm::shifts::testdata {

inline float SingleOf(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, sizeof value);
  return value;
}
inline uint32_t BitsOf(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof bits);
  // Any NaN is the one the table writes.
  return value != value ? 0x7fc00000U : bits;
}
inline double DoubleOf(uint64_t bits) {
  double value;
  std::memcpy(&value, &bits, sizeof value);
  return value;
}
inline uint64_t BitsOf(double value) {
  uint64_t bits;
  std::memcpy(&bits, &value, sizeof bits);
  return value != value ? 0x7ff8000000000000ULL : bits;
}

// The script's sequence: the usual 64-bit congruence, its upper 24 bits.
class Sequence {
 public:
  explicit Sequence(uint64_t seed) : state_(seed) {}
  uint64_t Next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return state_ >> 40;
  }
  float Single(float scale) {
    return static_cast<float>(Next()) / 16777216.0F * scale;
  }
  double Double(double low, double high) {
    return low + (high - low) * (static_cast<double>(Next()) / 16777216.0);
  }

 private:
  uint64_t state_;
};

// The script's four pictures, as rows of RGB bytes.
inline std::vector<uint8_t> FormulaPicture(int kind, int width, int height) {
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
  for (int64_t y = 0; y < height; ++y) {
    for (int64_t x = 0; x < width; ++x) {
      int64_t channels[3];
      if (kind == 0) {
        for (int64_t c = 0; c < 3; ++c)
          channels[c] = (((x * 73856093) ^ (y * 19349663) ^ ((c + 1) * 83492791)) >> 8) & 255;
      } else if (kind == 1) {
        channels[0] = x * 255 / (width - 1);
        channels[1] = y * 255 / (height - 1);
        channels[2] = (x + y) * 255 / (width + height - 2);
      } else if (kind == 2) {
        const int64_t v = ((x / 4 + y / 3) * 37) % 256;
        channels[0] = channels[1] = v;
        channels[2] = x % 5 == 0 ? 255 - v : v;
      } else {
        const bool stripe = (x / 6) % 3 == 0;
        const int64_t lift = y * 60 / (height - 1);
        channels[0] = stripe ? 212 : 20 + lift;
        channels[1] = stripe ? 175 : 30 + lift;
        channels[2] = stripe ? 55 : 70 + lift;
      }
      uint8_t* pixel = rgb.data() + (static_cast<size_t>(y) * width + x) * 3;
      for (int c = 0; c < 3; ++c)
        pixel[c] = static_cast<uint8_t>(channels[c]);
    }
  }
  return rgb;
}

#define SHIFT_COLOUR_DIGEST(sha256)
#define SHIFT_SUM_CASE(seed, count, bits)
#define SHIFT_MAP_CASE(...)
#define SHIFT_SHARE_CASE(...)
#define SHIFT_TURNED_CASE(...)
#define SHIFT_VELOCITY_CASE(...)
#define SHIFT_COLOUR_CASE(...)
#define SHIFT_GATE_INSTANT(index, looks)
#define SHIFT_GATE_LOOK(...)
#define SHIFT_QUANTILE_CASE(seed, count, share, bits)

inline constexpr char kColourDigest[] =
#undef SHIFT_COLOUR_DIGEST
#define SHIFT_COLOUR_DIGEST(sha256) sha256
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_COLOUR_DIGEST
#define SHIFT_COLOUR_DIGEST(sha256)
    ;

struct SumCase {
  uint64_t seed;
  size_t count;
  uint32_t bits;
};
inline constexpr SumCase kSumCases[] = {
#undef SHIFT_SUM_CASE
#define SHIFT_SUM_CASE(seed, count, bits) {seed, count, bits},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_SUM_CASE
#define SHIFT_SUM_CASE(seed, count, bits)
};

struct MapCase {
  double box[4], camera[4];
  int picture_width, picture_height;
  double canvas_width, edge_left, edge_right;
  uint64_t angle;
  uint64_t mapped[4];
  uint32_t inside_box, inside_torso, inside_band;
};
inline constexpr MapCase kMapCases[] = {
#undef SHIFT_MAP_CASE
#define SHIFT_MAP_CASE(bl, bt, bw, bh, cl, ct, cw, ch, pw, ph, canvas, el, er, angle, ml, mt, mw, mh, ib, it, in) \
  {{bl, bt, bw, bh}, {cl, ct, cw, ch}, pw, ph, canvas, el, er, angle, {ml, mt, mw, mh}, ib, it, in},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_MAP_CASE
#define SHIFT_MAP_CASE(...)
};

// A part of a box in a picture and its share inside, a double. The script looked for these boxes: each
// tells the plain arithmetic from one with a product fused into the sum after it.
struct ShareCase {
  double box[4];
  int picture_width, picture_height;
  double part[4]; // x0, x1, y0, y1
  uint64_t share;
};
inline constexpr ShareCase kShareCases[] = {
#undef SHIFT_SHARE_CASE
#define SHIFT_SHARE_CASE(left, top, w, h, pw, ph, x0, x1, y0, y1, bits) \
  {{left, top, w, h}, pw, ph, {x0, x1, y0, y1}, bits},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_SHARE_CASE
#define SHIFT_SHARE_CASE(...)
};

// A box of a turned picture, without an answer: the test holds its place to the mapping Highlights uses.
// The script looked for these boxes too: a product fused into the sum after it moves each.
struct TurnedCase {
  double box[4], camera[4];
  int picture_width, picture_height;
  double canvas_width, edge_left, edge_right;
};
inline constexpr TurnedCase kTurnedCases[] = {
#undef SHIFT_TURNED_CASE
#define SHIFT_TURNED_CASE(bl, bt, bw, bh, cl, ct, cw, ch, pw, ph, canvas, el, er) \
  {{bl, bt, bw, bh}, {cl, ct, cw, ch}, pw, ph, canvas, el, er},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_TURNED_CASE
#define SHIFT_TURNED_CASE(...)
};

struct VelocityCase {
  double earlier[4];
  int64_t earlier_ns;
  double later[4];
  int64_t later_ns;
  double box[4];
  uint32_t x, y, dt, speed;
};
inline constexpr VelocityCase kVelocityCases[] = {
#undef SHIFT_VELOCITY_CASE
#define SHIFT_VELOCITY_CASE(al, at, aw, ah, ans, bl, bt, bw, bh, bns, l, t, w, h, x, y, dt, speed) \
  {{al, at, aw, ah}, ans, {bl, bt, bw, bh}, bns, {l, t, w, h}, x, y, dt, speed},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_VELOCITY_CASE
#define SHIFT_VELOCITY_CASE(...)
};

struct ColourCase {
  int kind, width, height;
  double box[4];
  uint32_t values[69];
};
inline constexpr ColourCase kColourCases[] = {
#undef SHIFT_COLOUR_CASE
#define SHIFT_COLOUR_CASE(kind, width, height, left, top, w, h, ...) \
  {kind, width, height, {left, top, w, h}, __VA_ARGS__},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_COLOUR_CASE
#define SHIFT_COLOUR_CASE(...)
};

struct GateInstantCase {
  int index;
  size_t looks;
};
inline constexpr GateInstantCase kGateInstantCases[] = {
#undef SHIFT_GATE_INSTANT
#define SHIFT_GATE_INSTANT(index, looks) {index, looks},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_GATE_INSTANT
#define SHIFT_GATE_INSTANT(index, looks)
};

struct GateLookCase {
  int instant;
  double box[4];
  uint32_t velocity_x, velocity_y, speed, source_height, score, in_torso;
  uint64_t inputs[10];
  uint64_t gate_score; // under models/gate-v1.json
};
inline constexpr GateLookCase kGateLookCases[] = {
#undef SHIFT_GATE_LOOK
#define SHIFT_GATE_LOOK(instant, left, top, w, h, vx, vy, speed, source, score, torso, ...) \
  {instant, {left, top, w, h}, vx, vy, speed, source, score, torso, __VA_ARGS__},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_GATE_LOOK
#define SHIFT_GATE_LOOK(...)
};

struct QuantileCase {
  uint64_t seed;
  size_t count;
  double share;
  uint64_t bits;
};
inline constexpr QuantileCase kQuantileCases[] = {
#undef SHIFT_QUANTILE_CASE
#define SHIFT_QUANTILE_CASE(seed, count, share, bits) {seed, count, share, bits},
#include "src/libs/shifts/testdata/shift_scan_cases.inc"
#undef SHIFT_QUANTILE_CASE
#define SHIFT_QUANTILE_CASE(seed, count, share, bits)
};

#undef SHIFT_COLOUR_DIGEST
#undef SHIFT_SUM_CASE
#undef SHIFT_MAP_CASE
#undef SHIFT_SHARE_CASE
#undef SHIFT_TURNED_CASE
#undef SHIFT_VELOCITY_CASE
#undef SHIFT_COLOUR_CASE
#undef SHIFT_GATE_INSTANT
#undef SHIFT_GATE_LOOK
#undef SHIFT_QUANTILE_CASE

} // namespace hm::shifts::testdata
