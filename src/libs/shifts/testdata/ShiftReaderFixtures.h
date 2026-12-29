#pragma once

// What the number reader's tests are held to: pictures made from a formula with the hash of what Pillow made
// of each, made-up answers of the recogniser with what the decode makes of them, numbers drawn in a block
// font with what the released model reads in them, and small graphs that stand in for the model.
// scripts/shift_reader_fixtures.py makes the four tables and is the same arithmetic in Python; no picture is
// stored anywhere.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace hm::shifts::testdata {

// ---- The resize.

struct ResizeCase {
  uint32_t kind;
  uint32_t seed;
  int width;
  int height;
  // Whether Pillow 13 runs the vertical pass first for this size.
  int vertical_first;
  // FNV-1a over the 128 x 32 picture Pillow 13 makes, and over the one the horizontal pass first makes.
  uint64_t pillow_13;
  uint64_t horizontal_first;
  // The first bytes of Pillow 13's picture, in hex.
  const char* prefix;
};

inline constexpr ResizeCase kResizeCases[] = {
#define SHIFT_READER_RESIZE_CASE(kind, seed, width, height, vertical_first, pillow_13, horizontal_first, prefix) \
  {kind, seed, width, height, vertical_first, pillow_13, horizontal_first, prefix},
#define SHIFT_READER_RESIZE_TAPS(out, first, last, step, hash)
#define SHIFT_READER_RESIZE_SCALED(hash)
#include "src/libs/shifts/testdata/shift_reader_resize.inc"
#undef SHIFT_READER_RESIZE_CASE
#undef SHIFT_READER_RESIZE_TAPS
#undef SHIFT_READER_RESIZE_SCALED
};

// One hash over the coefficients of the input sizes first, first + step, .. up to last for an output of `out`.
struct ResizeTaps {
  int out;
  int first;
  int last;
  int step;
  uint64_t hash;
};

inline constexpr ResizeTaps kResizeTaps[] = {
#define SHIFT_READER_RESIZE_CASE(kind, seed, width, height, vertical_first, pillow_13, horizontal_first, prefix)
#define SHIFT_READER_RESIZE_TAPS(out, first, last, step, hash) {out, first, last, step, hash},
#define SHIFT_READER_RESIZE_SCALED(hash)
#include "src/libs/shifts/testdata/shift_reader_resize.inc"
#undef SHIFT_READER_RESIZE_CASE
#undef SHIFT_READER_RESIZE_TAPS
#undef SHIFT_READER_RESIZE_SCALED
};

// The hash over the 256 scaled values.
inline constexpr uint64_t kResizeScaled =
#define SHIFT_READER_RESIZE_CASE(kind, seed, width, height, vertical_first, pillow_13, horizontal_first, prefix)
#define SHIFT_READER_RESIZE_TAPS(out, first, last, step, hash)
#define SHIFT_READER_RESIZE_SCALED(hash) hash
#include "src/libs/shifts/testdata/shift_reader_resize.inc"
#undef SHIFT_READER_RESIZE_CASE
#undef SHIFT_READER_RESIZE_TAPS
#undef SHIFT_READER_RESIZE_SCALED
    ;

inline uint64_t Fnv1a64(const void* data, size_t size, uint64_t value = 0xcbf29ce484222325ull) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t at = 0; at < size; ++at) {
    value ^= bytes[at];
    value *= 0x100000001b3ull;
  }
  return value;
}

// The picture of a case: RGB bytes, rows top to bottom. The formulas are the table's.
inline std::vector<uint8_t> FormulaPicture(uint32_t kind, uint32_t seed, int width, int height) {
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
  uint8_t* written = rgb.data();
  for (uint32_t y = 0; y < static_cast<uint32_t>(height); ++y) {
    for (uint32_t x = 0; x < static_cast<uint32_t>(width); ++x) {
      for (uint32_t c = 0; c < 3; ++c) {
        uint32_t v = 0;
        switch (kind) {
          case 0:
            v = (3 * x + 5 * y + 64 * c + 37 * seed) & 255;
            break;
          case 1:
            v = (((x >> 2) + (y >> 2) + c + seed) & 1) * 255;
            break;
          case 2:
            v = (x * 73856093u) ^ (y * 19349663u) ^ (c * 83492791u) ^ (seed * 2654435761u);
            v ^= v >> 13;
            v *= 0x5bd1e995u;
            v ^= v >> 15;
            v &= 255;
            break;
          default:
            v = (x + 2 * y + c + seed) % 3 == 0 ? 255 : 0;
            break;
        }
        *written++ = static_cast<uint8_t>(v);
      }
    }
  }
  return rgb;
}

// ---- The decode.

struct DecodeCase {
  const char* name;
  // The 3 x 95 values are `fill` but at the entries, each "position:token=value".
  float fill;
  const char* entries;
  const char* text;
  // Bit patterns of the confidence and of the two values that are kept.
  uint32_t confidence;
  uint32_t logit0;
  uint32_t logit1;
};

inline constexpr DecodeCase kDecodeCases[] = {
#define SHIFT_READER_DECODE_CASE(name, fill, entries, text, confidence, logit0, logit1) \
  {name, fill, entries, text, confidence, logit0, logit1},
#include "src/libs/shifts/testdata/shift_reader_decode.inc"
#undef SHIFT_READER_DECODE_CASE
};

// The 285 values of a case.
inline std::vector<float> DecodeLogits(const DecodeCase& decode) {
  std::vector<float> logits(3 * 95, decode.fill);
  const char* cursor = decode.entries;
  while (*cursor != '\0') {
    char* end = nullptr;
    const long position = std::strtol(cursor, &end, 10);
    const long token = std::strtol(end + 1, &end, 10);
    const float value = std::strtof(end + 1, &end);
    logits[static_cast<size_t>(position) * 95 + token] = value;
    cursor = end;
    while (*cursor == ' ')
      ++cursor;
  }
  return logits;
}

// ---- Numbers drawn by formula.

struct SmokeCase {
  const char* text;
  // Each dot of the 5 x 7 font is a square of `dot` pixels; digits stand one dot column apart, with `margin`
  // pixels around.
  int dot;
  int margin;
  uint8_t foreground[3];
  uint8_t background[3];
  int width;
  int height;
  // FNV-1a over the drawn picture and over its 128 x 32 resize.
  uint64_t picture;
  uint64_t resized;
  // What the released model reads, and how sure it was on four threads.
  const char* read;
  float confidence;
};

inline constexpr SmokeCase kSmokeCases[] = {
#define SHIFT_READER_SMOKE(text, dot, margin, fr, fg, fb, br, bg, bb, width, height, picture, resized, read, sure) \
  {text, dot, margin, {fr, fg, fb}, {br, bg, bb}, width, height, picture, resized, read, sure},
#include "src/libs/shifts/testdata/shift_reader_smoke.inc"
#undef SHIFT_READER_SMOKE
};

// Seven rows a digit, top to bottom; the highest of five bits is the left dot.
inline constexpr uint8_t kBlockFont[10][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
};

// The picture of a case: RGB bytes of its width and height, rows top to bottom.
inline std::vector<uint8_t> DrawNumber(const SmokeCase& smoke) {
  const std::string text = smoke.text;
  const int width =
      2 * smoke.margin + smoke.dot * (5 * static_cast<int>(text.size()) + (static_cast<int>(text.size()) - 1));
  const int height = 2 * smoke.margin + smoke.dot * 7;
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
  for (size_t pixel = 0; pixel < rgb.size(); pixel += 3) {
    for (int c = 0; c < 3; ++c)
      rgb[pixel + c] = smoke.background[c];
  }
  for (size_t index = 0; index < text.size(); ++index) {
    const int left = smoke.margin + static_cast<int>(index) * 6 * smoke.dot;
    for (int row = 0; row < 7; ++row) {
      for (int column = 0; column < 5; ++column) {
        if ((kBlockFont[text[index] - '0'][row] & (0x10 >> column)) == 0)
          continue;
        for (int y = smoke.margin + row * smoke.dot; y < smoke.margin + (row + 1) * smoke.dot; ++y) {
          for (int x = left + column * smoke.dot; x < left + (column + 1) * smoke.dot; ++x) {
            for (int c = 0; c < 3; ++c)
              rgb[(static_cast<size_t>(y) * width + x) * 3 + c] = smoke.foreground[c];
          }
        }
      }
    }
  }
  return rgb;
}

// ---- Graphs that stand in for the model.

struct StandIn {
  const char* name;
  const char* sha256;
  size_t size;
  const char* bytes;
};

inline constexpr StandIn kStandIns[] = {
#define SHIFT_READER_STAND_IN(name, sha256, size, bytes) {name, sha256, size, bytes},
#include "src/libs/shifts/testdata/shift_reader_stand_in.inc"
#undef SHIFT_READER_STAND_IN
};

// What the stand-in graphs multiply the top row's values by.
inline constexpr float kStandInGain = 16.0F;

inline const StandIn* FindStandIn(const std::string& name) {
  for (const StandIn& stand_in : kStandIns) {
    if (name == stand_in.name)
      return &stand_in;
  }
  return nullptr;
}

} // namespace hm::shifts::testdata
