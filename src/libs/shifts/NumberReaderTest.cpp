// Holds the number reader to its tables and to itself, with no model and no picture of anything:
// the band's rounding; the resize against Pillow's own results for pictures made from a formula, in
// Pillow 13's order and not in the older one; each pass by hand; the coefficients; the scaling; the decode
// on made-up answers; and the session, batches, threads, cancelling and the model's file through graphs of
// three nodes that stand in for the recogniser.
#include "hstream/src/libs/shifts/NumberReader.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ReaderCpus.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "src/libs/shifts/testdata/ShiftReaderFixtures.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

uint32_t Bits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof bits);
  return bits;
}

std::string Hex(const uint8_t* data, size_t size) {
  static const char digits[] = "0123456789abcdef";
  std::string text;
  for (size_t at = 0; at < size; ++at) {
    text += digits[data[at] >> 4];
    text += digits[data[at] & 15];
  }
  return text;
}

RgbCrop Picture(int width, int height, std::vector<uint8_t> rgb) {
  RgbCrop picture;
  picture.width = width;
  picture.height = height;
  picture.rgb = std::move(rgb);
  return picture;
}

// A crop that is none: no size and no bytes.
bool Nothing(const RgbCrop& crop) {
  return crop.width == 0 && crop.height == 0 && crop.rgb.empty();
}

uint64_t HashOf(const RgbCrop& picture) {
  return Fnv1a64(picture.rgb.data(), picture.rgb.size());
}

bool Same(const std::optional<PixelRect>& got, const PixelRect& expected) {
  return got && got->left == expected.left && got->top == expected.top && got->right == expected.right &&
      got->bottom == expected.bottom;
}

// ---- The band.

void Bands() {
  const BandFractions band{0.20, 0.80, 0.17, 0.42};
  const BandFractions torso{0.15, 0.85, 0.15, 0.50};
  Check(Same(BandRectangle({10.5, 20.25, 100, 200}, band), {30, 54, 91, 105}), "a band inside a box");
  Check(Same(BandRectangle({100.25, 50.5, 37.3, 81.9}, band), {107, 64, 131, 85}), "a band of an uneven box");
  Check(Same(BandRectangle({100.25, 50.5, 37.3, 81.9}, torso), {105, 62, 132, 92}), "the torso of an uneven box");
  // An edge on a whole pixel gains nothing from the rounding.
  Check(Same(BandRectangle({0, 0, 100, 100}, {0.2, 0.8, 0.25, 0.5}), {20, 25, 80, 50}), "edges on whole pixels");
  Check(Same(BandRectangle({0, 0, 3, 3}, torso), {0, 0, 3, 2}), "a box of three pixels");
  // Left and top go down and right and bottom go up below zero too, never toward zero.
  Check(Same(BandRectangle({-10.5, -4, 20, 40}, band), {-7, 2, 6, 13}), "a box that begins left of the picture");
  Check(Same(BandRectangle({5.5, 5, 0, 10}, band), {5, 6, 6, 10}), "a band of no width between two pixels");

  // A product and then a sum, each rounded by itself. 0.42 * 200 rounds up to 84 and 0.2 * 100 rounds down
  // to 20; one fused operation keeps what the rounding dropped and lands on the other side of a pixel.
  Check(Same(BandRectangle({-83, 0, 200, 1}, {0.42, 0.9, 0, 1}), {1, 0, 97, 1}), "a left edge that is not fused");
  Check(Same(BandRectangle({-19, 0, 100, 1}, {0.1, 0.2, 0, 1}), {-9, 0, 1, 1}), "a right edge that is not fused");
  Check(Same(BandRectangle({0, -83, 1, 200}, {0, 1, 0.42, 0.9}), {0, 1, 1, 97}), "a top edge that is not fused");
  Check(Same(BandRectangle({0, -19, 1, 100}, {0, 1, 0.1, 0.2}), {0, -9, 1, 1}), "a bottom edge that is not fused");

  Check(!BandRectangle({5, 5, 0, 10}, band), "a box of no width has no band");
  Check(!BandRectangle({5, 5, 10, 0}, band), "a box of no height has no band");
  Check(!BandRectangle({5, 5, -10, 10}, band), "a box of negative width has no band");
  Check(!BandRectangle({5, 5, 10, 10}, {0.8, 0.2, 0.17, 0.42}), "a band from right to left is none");
  Check(!BandRectangle({5, 5, 10, 10}, {0.2, 0.8, 0.42, 0.17}), "a band from bottom to top is none");
  const double not_a_number = std::nan("");
  const double endless = std::numeric_limits<double>::infinity();
  Check(!BandRectangle({not_a_number, 5, 10, 10}, band), "a left that is no number");
  Check(!BandRectangle({5, not_a_number, 10, 10}, band), "a top that is no number");
  Check(!BandRectangle({5, 5, not_a_number, 10}, band), "a width that is no number");
  Check(!BandRectangle({5, 5, 10, endless}, band), "a height without end");
  Check(!BandRectangle({5, 5, 10, 10}, {0.2, not_a_number, 0.17, 0.42}), "a band that is no number");
  // A million pixels out is the last place a band may lie, on each of its four sides.
  Check(Same(BandRectangle({999999.5, 0, 0.25, 1}, {0, 1, 0, 1}), {999999, 0, 1000000, 1}), "a band a million out");
  Check(!BandRectangle({1000000.5, 0, 1, 1}, {0, 1, 0, 1}), "a band past a million to the right");
  Check(!BandRectangle({-1000001.5, 0, 1, 1}, {0, 1, 0, 1}), "a band past a million to the left");
  Check(!BandRectangle({0, 1000000.5, 1, 1}, {0, 1, 0, 1}), "a band past a million below");
  Check(!BandRectangle({0, -1000001.5, 1, 1}, {0, 1, 0, 1}), "a band past a million above");
  // A million and one is already past it: each band here has one edge there and the others within.
  Check(!BandRectangle({999999.5, 0, 1, 1}, {0, 1, 0, 1}), "a right edge at a million and one");
  Check(!BandRectangle({-1000000.5, 0, 0.25, 1}, {0, 1, 0, 1}), "a left edge at a million and one");
  Check(!BandRectangle({0, 999999.5, 1, 1}, {0, 1, 0, 1}), "a bottom edge at a million and one");
  Check(!BandRectangle({0, -1000000.5, 1, 0.25}, {0, 1, 0, 1}), "a top edge at a million and one");
  Check(
      Same(BandRectangle({-1000000, -1000000, 1, 1}, {0, 1, 0, 1}), {-1000000, -1000000, -999999, -999999}),
      "a band a million out above and left");
}

// ---- Cutting.

// A picture whose every byte says where it is, in rows of `stride` bytes whose spare bytes are 0xEE.
struct Numbered {
  int width;
  int height;
  ptrdiff_t stride;
  std::vector<uint8_t> bytes;
  RgbView view() const {
    return {bytes.data(), width, height, stride};
  }
  static uint8_t At(int x, int y, int c) {
    return static_cast<uint8_t>(1 + (y * 37 + x * 7 + c * 3) % 199);
  }
};

Numbered MakeNumbered(int width, int height, int spare) {
  Numbered picture{width, height, static_cast<ptrdiff_t>(width) * 3 + spare, {}};
  picture.bytes.assign(static_cast<size_t>(picture.stride) * height, 0xEE);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      for (int c = 0; c < 3; ++c)
        picture.bytes[static_cast<size_t>(y) * picture.stride + x * 3 + c] = Numbered::At(x, y, c);
    }
  }
  return picture;
}

void CheckCut(const Numbered& picture, const PixelRect& rectangle, const std::string& what) {
  const auto crop = CutRectangle(picture.view(), rectangle);
  Check(crop.has_value(), what + ": is cut");
  if (!crop)
    return;
  const int width = rectangle.right - rectangle.left;
  const int height = rectangle.bottom - rectangle.top;
  Check(crop->width == width && crop->height == height, what + ": has the rectangle's size");
  Check(crop->rgb.size() == static_cast<size_t>(width) * height * 3, what + ": holds three bytes a pixel");
  if (crop->rgb.size() != static_cast<size_t>(width) * height * 3)
    return;
  bool same = true;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const int px = rectangle.left + x;
      const int py = rectangle.top + y;
      const bool inside = px >= 0 && py >= 0 && px < picture.width && py < picture.height;
      for (int c = 0; c < 3; ++c) {
        const uint8_t expected = inside ? Numbered::At(px, py, c) : 0;
        same = same && crop->rgb[(static_cast<size_t>(y) * width + x) * 3 + c] == expected;
      }
    }
  }
  Check(same, what + ": the picture's bytes inside it and zero outside");
}

void Cuts() {
  for (const int spare : {0, 5}) {
    const Numbered picture = MakeNumbered(9, 6, spare);
    const std::string rows = spare == 0 ? "rows that touch" : "rows with spare bytes";
    CheckCut(picture, {2, 1, 7, 5}, rows + ", inside");
    CheckCut(picture, {0, 0, 9, 6}, rows + ", the whole picture");
    CheckCut(picture, {-3, 1, 4, 5}, rows + ", over the left edge");
    CheckCut(picture, {6, 1, 12, 5}, rows + ", over the right edge");
    CheckCut(picture, {2, -2, 7, 3}, rows + ", over the top edge");
    CheckCut(picture, {2, 4, 7, 9}, rows + ", over the bottom edge");
    CheckCut(picture, {-2, -2, 11, 8}, rows + ", around the picture");
    CheckCut(picture, {8, 5, 9, 6}, rows + ", the last pixel");
    CheckCut(picture, {8, 5, 20, 30}, rows + ", from the last pixel on");
    CheckCut(picture, {-20, -30, 1, 1}, rows + ", up to the first pixel");
    Check(!CutRectangle(picture.view(), {9, 0, 12, 6}), rows + ": nothing right of the picture");
    Check(!CutRectangle(picture.view(), {-4, 0, 0, 6}), rows + ": nothing left of the picture");
    Check(!CutRectangle(picture.view(), {0, 6, 9, 8}), rows + ": nothing below the picture");
    Check(!CutRectangle(picture.view(), {0, -3, 9, 0}), rows + ": nothing above the picture");
    Check(!CutRectangle(picture.view(), {3, 2, 3, 5}), rows + ": nothing of a rectangle without width");
    Check(!CutRectangle(picture.view(), {3, 2, 6, 2}), rows + ": nothing of a rectangle without height");
    Check(!CutRectangle(picture.view(), {6, 2, 3, 5}), rows + ": nothing of a rectangle from right to left");
    Check(!CutRectangle(picture.view(), {3, 5, 6, 2}), rows + ": nothing of a rectangle from bottom to top");
  }
  const Numbered picture = MakeNumbered(9, 6, 0);
  // A stride of zero says that the rows touch.
  const auto unstrided = CutRectangle({picture.bytes.data(), 9, 6, 0}, {-1, 1, 7, 5});
  const auto strided = CutRectangle(picture.view(), {-1, 1, 7, 5});
  Check(unstrided && strided && unstrided->rgb == strided->rgb, "a stride of zero is three bytes a pixel");
  const auto widest = CutRectangle(picture.view(), {0, 0, kMaximumReaderCropSide, 1});
  Check(widest && widest->width == kMaximumReaderCropSide && widest->height == 1, "the widest rectangle is cut");
  const auto highest = CutRectangle(picture.view(), {0, 0, 1, kMaximumReaderCropSide});
  Check(highest && highest->height == kMaximumReaderCropSide && highest->width == 1, "the highest is cut");
  Check(!CutRectangle(picture.view(), {0, 0, kMaximumReaderCropSide + 1, 1}), "a wider rectangle is not");
  Check(!CutRectangle(picture.view(), {0, 0, 1, kMaximumReaderCropSide + 1}), "a higher rectangle is not");
  const PixelRect farthest{
      std::numeric_limits<int>::min(),
      std::numeric_limits<int>::min(),
      std::numeric_limits<int>::max(),
      std::numeric_limits<int>::max()};
  Check(!CutRectangle(picture.view(), farthest), "a rectangle as large as numbers go is not");
  Check(!CutRectangle({nullptr, 9, 6, 0}, {0, 0, 2, 2}), "nothing of a picture without bytes");
  Check(!CutRectangle({picture.bytes.data(), 0, 6, 0}, {0, 0, 2, 2}), "nothing of a picture without width");
  Check(!CutRectangle({picture.bytes.data(), 9, 0, 0}, {0, 0, 2, 2}), "nothing of a picture without height");
}

// ---- The resize.

// One pass as the page says it, from the coefficients: 2^21 and the weighted bytes, shifted down by 22 bits
// with the rounding toward minus infinity, held to 0..255. `below` and `above` count sums that left that range.
RgbCrop PassByHand(const RgbCrop& in, bool horizontal, int out_size, int* below, int* above) {
  const ResampleAxis axis = ResampleCoefficients(horizontal ? in.width : in.height, out_size);
  RgbCrop out = Picture(horizontal ? out_size : in.width, horizontal ? in.height : out_size, {});
  out.rgb.resize(static_cast<size_t>(out.width) * out.height * 3);
  std::vector<size_t> begins(out_size);
  size_t begin = 0;
  for (int position = 0; position < out_size; ++position) {
    begins[position] = begin;
    begin += axis.count[position];
  }
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      const int position = horizontal ? x : y;
      for (int c = 0; c < 3; ++c) {
        int64_t sum = int64_t{1} << 21;
        for (int tap = 0; tap < axis.count[position]; ++tap) {
          const int from = axis.first[position] + tap;
          const int sx = horizontal ? from : x;
          const int sy = horizontal ? y : from;
          sum += int64_t{in.rgb[(static_cast<size_t>(sy) * in.width + sx) * 3 + c]} * axis.taps[begins[position] + tap];
        }
        int64_t value = sum >= 0 ? sum / (int64_t{1} << 22) : -((-sum + (int64_t{1} << 22) - 1) / (int64_t{1} << 22));
        if (value < 0) {
          ++*below;
          value = 0;
        }
        if (value > 255) {
          ++*above;
          value = 255;
        }
        out.rgb[(static_cast<size_t>(y) * out.width + x) * 3 + c] = static_cast<uint8_t>(value);
      }
    }
  }
  return out;
}

// The other order, the horizontal pass first whatever the size, made of the reader's own two passes.
RgbCrop HorizontalFirst(const RgbCrop& picture) {
  RgbCrop current = picture;
  if (current.width != kReaderWidth)
    current = ResampleHorizontal(current.view(), kReaderWidth);
  if (current.height != kReaderHeight)
    current = ResampleVertical(current.view(), kReaderHeight);
  return current;
}

void Resize() {
  int orders_differ = 0;
  int vertical_first = 0;
  for (const ResizeCase& one : kResizeCases) {
    const std::string name =
        "formula " + std::to_string(one.kind) + " at " + std::to_string(one.width) + " x " + std::to_string(one.height);
    const RgbCrop picture = Picture(one.width, one.height, FormulaPicture(one.kind, one.seed, one.width, one.height));
    const RgbCrop resized = ResizeForReader(picture.view());
    Check(
        resized.width == kReaderWidth && resized.height == kReaderHeight &&
            resized.rgb.size() == static_cast<size_t>(kReaderWidth) * kReaderHeight * 3,
        name + ": the resize gives 128 x 32");
    if (resized.rgb.size() != static_cast<size_t>(kReaderWidth) * kReaderHeight * 3)
      continue;
    Check(HashOf(resized) == one.pillow_13, name + ": the bytes Pillow 13 gives");
    Check(Hex(resized.rgb.data(), std::strlen(one.prefix) / 2) == one.prefix, name + ": Pillow 13's first bytes");
    Check(VerticalPassFirst(one.width, one.height) == (one.vertical_first != 0), name + ": which pass runs first");
    Check(HashOf(HorizontalFirst(picture)) == one.horizontal_first, name + ": the older order from the two passes");
    vertical_first += one.vertical_first;
    if (one.pillow_13 != one.horizontal_first) {
      ++orders_differ;
      Check(one.vertical_first != 0, name + ": the orders differ only where the vertical pass runs first");
      Check(HashOf(resized) != one.horizontal_first, name + ": not the bytes of the older order");
    }
  }
  const size_t cases = sizeof kResizeCases / sizeof kResizeCases[0];
  Check(cases == 152, "the table holds 152 pictures");
  Check(orders_differ == 55, "the two orders give other bytes for 55 of them");
  Check(vertical_first > orders_differ, "more pictures run the vertical pass first than differ by it");

  // Either side of the rule, by itself.
  Check(VerticalPassFirst(140, 57) && !VerticalPassFirst(140, 56), "twice the width's excess is not yet more");
  Check(VerticalPassFirst(127, 33) && VerticalPassFirst(129, 35) && !VerticalPassFirst(129, 34), "one row more");
  Check(!VerticalPassFirst(70, 32) && !VerticalPassFirst(70, 31) && !VerticalPassFirst(500, 40), "no rows to lose");
  Check(VerticalPassFirst(128, 33) && VerticalPassFirst(1, 33), "a narrow picture one row too high");

  // Each pass by hand, with sums that leave 0..255 on both sides: the rounding is after each pass.
  int below = 0;
  int above = 0;
  for (const auto& [kind, width, height] :
       std::vector<std::array<int, 3>>{{1, 37, 29}, {1, 70, 88}, {2, 301, 77}, {3, 5, 3}}) {
    const std::string name =
        "formula " + std::to_string(kind) + " at " + std::to_string(width) + " x " + std::to_string(height);
    const RgbCrop picture = Picture(width, height, FormulaPicture(kind, 9, width, height));
    const RgbCrop across = ResampleHorizontal(picture.view(), kReaderWidth);
    Check(across.width == kReaderWidth && across.height == height, name + ": a horizontal pass keeps the rows");
    Check(across.rgb == PassByHand(picture, true, kReaderWidth, &below, &above).rgb, name + ": a horizontal pass");
    const RgbCrop down = ResampleVertical(picture.view(), kReaderHeight);
    Check(down.width == width && down.height == kReaderHeight, name + ": a vertical pass keeps the columns");
    Check(down.rgb == PassByHand(picture, false, kReaderHeight, &below, &above).rgb, name + ": a vertical pass");
    const bool rows_first = VerticalPassFirst(width, height);
    const RgbCrop first = PassByHand(picture, !rows_first, rows_first ? kReaderHeight : kReaderWidth, &below, &above);
    const RgbCrop second = PassByHand(first, rows_first, rows_first ? kReaderWidth : kReaderHeight, &below, &above);
    Check(ResizeForReader(picture.view()).rgb == second.rgb, name + ": two passes, eight bits between them");
  }
  Check(below > 0 && above > 0, "the pictures made sums below 0 and above 255");

  // A picture that already has the size comes back as it is, also from rows with spare bytes.
  const Numbered sized = MakeNumbered(kReaderWidth, kReaderHeight, 7);
  const RgbCrop same = ResizeForReader(sized.view());
  bool kept = same.width == kReaderWidth && same.height == kReaderHeight &&
      same.rgb.size() == static_cast<size_t>(kReaderWidth) * kReaderHeight * 3;
  for (int y = 0; kept && y < kReaderHeight; ++y) {
    for (int x = 0; x < kReaderWidth; ++x) {
      for (int c = 0; c < 3; ++c)
        kept = kept && same.rgb[(static_cast<size_t>(y) * kReaderWidth + x) * 3 + c] == Numbered::At(x, y, c);
    }
  }
  Check(kept, "a picture of 128 x 32 is not resampled");
  // Rows with spare bytes resize as rows that touch.
  const Numbered spare = MakeNumbered(53, 41, 11);
  const Numbered tight = MakeNumbered(53, 41, 0);
  Check(ResizeForReader(spare.view()).rgb == ResizeForReader(tight.view()).rgb, "spare bytes in a row are not read");
  Check(ResampleHorizontal(spare.view(), 20).rgb == ResampleHorizontal(tight.view(), 20).rgb, "nor by a pass across");
  Check(ResampleVertical(spare.view(), 20).rgb == ResampleVertical(tight.view(), 20).rgb, "nor by a pass down");

  // A stride of zero says that the rows touch.
  const RgbView unstrided{tight.bytes.data(), 53, 41, 0};
  Check(ResizeForReader(unstrided).rgb == ResizeForReader(tight.view()).rgb, "a stride of zero resizes the same");
  Check(ResampleHorizontal(unstrided, 20).rgb == ResampleHorizontal(tight.view(), 20).rgb, "across too");
  Check(ResampleVertical(unstrided, 20).rgb == ResampleVertical(tight.view(), 20).rgb, "and down");
  const Numbered sized_tight = MakeNumbered(kReaderWidth, kReaderHeight, 0);
  Check(
      ResizeForReader({sized_tight.bytes.data(), kReaderWidth, kReaderHeight, 0}).rgb == sized_tight.bytes,
      "and a picture of 128 x 32 is copied");

  for (const auto& [width, height] : std::vector<std::array<int, 2>>{{0, 4}, {4, 0}, {-4, 4}, {4, -4}}) {
    const RgbView nothing{tight.bytes.data(), width, height, 0};
    const std::string name = "a picture of " + std::to_string(width) + " x " + std::to_string(height);
    Check(Nothing(ResampleHorizontal(nothing, 8)), name + " has nothing to pass across");
    Check(Nothing(ResampleVertical(nothing, 8)), name + " has nothing to pass down");
    Check(Nothing(ResizeForReader(nothing)), name + " resizes to nothing");
  }
  Check(
      Nothing(ResampleHorizontal(tight.view(), -2)) && Nothing(ResampleVertical(tight.view(), -2)),
      "a pass to a size below zero gives nothing");
  Check(
      ResampleCoefficients(-8, 3).first.empty() && ResampleCoefficients(8, -3).first.empty() &&
          ResampleCoefficients(8, -3).taps.empty(),
      "an axis of a size below zero has no coefficients");
  const ResampleAxis one = ResampleCoefficients(1, 1);
  Check(
      one.first == std::vector<int32_t>{0} && one.count == std::vector<int32_t>{1} &&
          one.taps == std::vector<int32_t>{1 << 22},
      "one position from one is that one, whole");
  Check(Nothing(ResizeForReader({nullptr, 4, 4, 0})), "a picture without bytes resizes to nothing");
  Check(Nothing(ResizeForReader({nullptr, kReaderWidth, kReaderHeight, 0})), "also one that needs no resize");
  Check(Nothing(ResizeForReader({tight.bytes.data(), 0, 4, 0})), "a picture without width resizes to nothing");
  Check(Nothing(ResizeForReader({tight.bytes.data(), 4, 0, 0})), "a picture without height resizes to nothing");
  Check(Nothing(ResizeForReader({tight.bytes.data(), kMaximumReaderCropSide + 1, 1, 0})), "nor one too wide");
  Check(Nothing(ResizeForReader({tight.bytes.data(), 1, kMaximumReaderCropSide + 1, 0})), "nor one too high");
  Check(
      Nothing(ResampleHorizontal(tight.view(), 0)) && Nothing(ResampleVertical(tight.view(), 0)),
      "a pass to no size gives nothing");
  Check(
      Nothing(ResampleHorizontal({nullptr, 4, 4, 0}, 8)) && Nothing(ResampleVertical({nullptr, 4, 4, 0}, 8)),
      "a pass over no bytes gives nothing");
  Check(
      ResampleCoefficients(0, 8).first.empty() && ResampleCoefficients(8, 0).first.empty(),
      "an axis of no size has no coefficients");
}

void Coefficients() {
  uint64_t hashes[sizeof kResizeTaps / sizeof kResizeTaps[0]];
  for (uint64_t& hash : hashes)
    hash = 0xcbf29ce484222325ull;
  // A weight of 1 is 2^22. The sums of one position's weights, over every size the reader takes.
  int64_t most = 0;
  int64_t least = 0;
  int64_t farthest_from_one = 0;
  bool shaped = true;
  for (int size = 1; size <= kMaximumReaderCropSide; ++size) {
    for (const int out : {kReaderWidth, kReaderHeight}) {
      const ResampleAxis axis = ResampleCoefficients(size, out);
      shaped = shaped && axis.first.size() == static_cast<size_t>(out) && axis.count.size() == static_cast<size_t>(out);
      size_t begin = 0;
      for (int position = 0; shaped && position < out; ++position) {
        shaped = axis.count[position] >= 1 && axis.first[position] >= 0 &&
            axis.first[position] + axis.count[position] <= size && begin + axis.count[position] <= axis.taps.size();
        if (!shaped)
          break;
        int64_t positive = 0;
        int64_t negative = 0;
        for (int tap = 0; tap < axis.count[position]; ++tap) {
          const int32_t weight = axis.taps[begin + tap];
          (weight > 0 ? positive : negative) += weight;
        }
        most = std::max(most, positive);
        least = std::min(least, negative);
        farthest_from_one = std::max(farthest_from_one, std::abs(positive + negative - (int64_t{1} << 22)));
        begin += axis.count[position];
      }
      shaped = shaped && begin == axis.taps.size();
      for (size_t range = 0; range < sizeof kResizeTaps / sizeof kResizeTaps[0]; ++range) {
        const ResizeTaps& taps = kResizeTaps[range];
        if (taps.out != out || size < taps.first || size > taps.last || (size - taps.first) % taps.step != 0)
          continue;
        size_t at = 0;
        for (int position = 0; shaped && position < out; ++position) {
          const int32_t head[2] = {axis.first[position], axis.count[position]};
          hashes[range] = Fnv1a64(head, sizeof head, hashes[range]);
          hashes[range] = Fnv1a64(axis.taps.data() + at, axis.count[position] * sizeof(int32_t), hashes[range]);
          at += axis.count[position];
        }
      }
    }
  }
  Check(shaped, "every position reads at least one input position, inside the axis");
  Check(sizeof kResizeTaps / sizeof kResizeTaps[0] == 4, "the table holds four ranges of coefficients");
  for (size_t range = 0; range < sizeof kResizeTaps / sizeof kResizeTaps[0]; ++range) {
    Check(
        hashes[range] == kResizeTaps[range].hash,
        "the coefficients for an output of " + std::to_string(kResizeTaps[range].out) + " from the sizes " +
            std::to_string(kResizeTaps[range].first) + " to " + std::to_string(kResizeTaps[range].last));
  }
  // A sum is 2^21 and 255 times such weights at most: it fits 32 bits with room for sizes up to the limit.
  const int64_t largest_sum = (int64_t{1} << 21) + 255 * most;
  const int64_t smallest_sum = (int64_t{1} << 21) + 255 * least;
  Check(largest_sum < (int64_t{1} << 30) * 3 / 2, "the largest sum of a pass leaves room in 32 bits");
  Check(smallest_sum > -(int64_t{1} << 28), "the smallest sum of a pass leaves room in 32 bits");
  Check(most > (int64_t{1} << 22) && least < 0, "the weights overshoot, as a bicubic's do");
  Check(farthest_from_one <= 64, "the weights of a position add up to one within 64 units of 2^-22");
}

void Scaling() {
  float scaled[256];
  for (int byte = 0; byte < 256; ++byte)
    scaled[byte] = ReaderScale(static_cast<uint8_t>(byte));
  Check(Fnv1a64(scaled, sizeof scaled) == kResizeScaled, "the 256 scaled values");
  Check(Bits(scaled[0]) == 0xbf800000u && Bits(scaled[255]) == 0x3f800000u, "0 is -1 and 255 is 1");
  // The quotient is rounded before the subtraction: the two middle values are not mirror images.
  Check(Bits(scaled[127]) == 0xbb808080u && Bits(scaled[128]) == 0x3b808100u, "127 and 128");

  for (const int spare : {0, 9}) {
    const Numbered picture = MakeNumbered(kReaderWidth, kReaderHeight, spare);
    std::vector<float> planes(3 * kReaderHeight * kReaderWidth + 1, 77.0F);
    Check(ScaleForReader(picture.view(), planes.data()), "a picture of 128 x 32 is scaled");
    bool placed = true;
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < kReaderHeight; ++y) {
        for (int x = 0; x < kReaderWidth; ++x) {
          const float value = planes[(static_cast<size_t>(c) * kReaderHeight + y) * kReaderWidth + x];
          placed = placed && Bits(value) == Bits(scaled[Numbered::At(x, y, c)]);
        }
      }
    }
    Check(placed, "planes of red, green and blue, each row by row from the top");
    Check(planes.back() == 77.0F, "and nothing past them");
  }
  const Numbered touching = MakeNumbered(kReaderWidth, kReaderHeight, 0);
  std::vector<float> with_stride(3 * kReaderHeight * kReaderWidth);
  std::vector<float> without(3 * kReaderHeight * kReaderWidth);
  Check(
      ScaleForReader(touching.view(), with_stride.data()) &&
          ScaleForReader({touching.bytes.data(), kReaderWidth, kReaderHeight, 0}, without.data()) &&
          with_stride == without,
      "a stride of zero scales the same");
  const Numbered narrow = MakeNumbered(kReaderWidth - 1, kReaderHeight, 0);
  const Numbered low = MakeNumbered(kReaderWidth, kReaderHeight - 1, 0);
  const Numbered wide = MakeNumbered(kReaderWidth + 1, kReaderHeight + 1, 0);
  float untouched[4] = {5, 5, 5, 5};
  Check(
      !ScaleForReader(narrow.view(), untouched) && !ScaleForReader(low.view(), untouched) &&
          !ScaleForReader(wide.view(), untouched) &&
          !ScaleForReader({nullptr, kReaderWidth, kReaderHeight, 0}, untouched),
      "a picture of another size is not scaled");
  Check(untouched[0] == 5 && untouched[3] == 5, "and nothing is written for it");
}

// ---- The decode.

void Decode() {
  Check(sizeof kDecodeCases / sizeof kDecodeCases[0] == 24, "the table holds 24 answers");
  int unread = 0;
  for (const DecodeCase& one : kDecodeCases) {
    const std::string name = std::string("the answer ") + one.name;
    const std::vector<float> logits = DecodeLogits(one);
    const NumberRead read = DecodeRead(logits.data());
    Check(read.text == one.text, name + ": reads \"" + one.text + "\", not \"" + read.text + "\"");
    Check(Bits(read.confidence) == one.confidence, name + ": its confidence to the bit");
    const bool finite = one.logit0 != 0x7fc00000u;
    Check(read.finite == finite, name + ": whether the answer was numbers");
    if (finite) {
      Check(Bits(read.logits[0]) == one.logit0 && Bits(read.logits[1]) == one.logit1, name + ": the two kept values");
    } else {
      ++unread;
      Check(std::isnan(read.logits[0]) && std::isnan(read.logits[1]), name + ": no kept value");
      Check(read.text.empty() && read.confidence == 0, name + ": no text");
    }
  }
  Check(unread == 1, "one answer of the table is not numbers");

  // Any of the 285 values that is not finite makes the answer none, wherever it stands.
  std::vector<float> spelled(3 * 95, -20.0F);
  spelled[2] = 9.0F;
  spelled[95 + 3] = 9.0F;
  spelled[2 * 95] = 9.0F;
  Check(DecodeRead(spelled.data()).text == "12" && DecodeRead(spelled.data()).finite, "an answer that spells 12");
  for (const float bad :
       {std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN()}) {
    for (const size_t at : {size_t{0}, size_t{94}, size_t{95}, size_t{190}, size_t{284}}) {
      std::vector<float> broken = spelled;
      broken[at] = bad;
      const NumberRead read = DecodeRead(broken.data());
      Check(
          !read.finite && read.text.empty() && read.confidence == 0 && std::isnan(read.logits[0]) &&
              std::isnan(read.logits[1]),
          "a value that is not finite at " + std::to_string(at));
    }
  }
  // Every digit, alone and as the second of two.
  for (int digit = 0; digit < 10; ++digit) {
    std::vector<float> one(3 * 95, -20.0F);
    one[1 + digit] = 9.0F;
    one[95] = 9.0F;
    Check(
        DecodeRead(one.data()).text == std::string(1, static_cast<char>('0' + digit)),
        "the digit " + std::to_string(digit));
    std::vector<float> two(3 * 95, -20.0F);
    two[1 + 4] = 9.0F;
    two[95 + 1 + digit] = 9.0F;
    two[2 * 95] = 9.0F;
    Check(
        DecodeRead(two.data()).text == "4" + std::string(1, static_cast<char>('0' + digit)),
        "4 and " + std::to_string(digit));
  }
  // The tokens beside the digits are no digits: the end below them, the letter a above them.
  std::vector<float> letter(3 * 95, -20.0F);
  letter[11] = 9.0F;
  letter[95] = 9.0F;
  Check(DecodeRead(letter.data()).text.empty(), "the token after the digits is no digit");
  std::vector<float> second_letter(3 * 95, -20.0F);
  second_letter[5] = 9.0F;
  second_letter[95 + 11] = 9.0F;
  second_letter[2 * 95] = 9.0F;
  Check(DecodeRead(second_letter.data()).text.empty(), "nor is it as the second of two");
}

// ---- The session, through graphs that stand in for the model.

fs::path scratch;
constexpr char kTestVariable[] = "HSTREAM_SHIFT_READER_TEST_ONNX";

fs::path WriteStandIn(const std::string& name, const fs::path& path) {
  const StandIn* stand_in = FindStandIn(name);
  if (stand_in == nullptr) {
    Check(false, "the table holds the stand-in " + name);
    return path;
  }
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(stand_in->bytes, static_cast<std::streamsize>(stand_in->size));
  out.close();
  Check(out.good(), "the stand-in " + name + " is written");
  return path;
}

std::string ReadBytes(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The source whose variable names `path`.
ReaderModelSource Named(const fs::path& path) {
  ::setenv(kTestVariable, path.c_str(), 1);
  return {"unused.onnx", "https://127.0.0.1:9/unused.onnx", std::string(64, '0'), kTestVariable};
}

// A picture of the reader's size whose top row says what a stand-in answers: at position p the token
// `tokens[p]` gets `high` and every other token `low`. The rows under it hold something else.
RgbCrop Spelled(int t0, int t1, int t2, uint8_t high, uint8_t low) {
  RgbCrop picture = Picture(kReaderWidth, kReaderHeight, FormulaPicture(2, 5, kReaderWidth, kReaderHeight));
  const int tokens[3] = {t0, t1, t2};
  for (int x = 0; x < kReaderWidth; ++x) {
    for (int c = 0; c < 3; ++c)
      picture.rgb[static_cast<size_t>(x) * 3 + c] = x == tokens[c] ? high : low;
  }
  return picture;
}

// What a stand-in answers for a picture, and what the decode makes of that: 16 times the scaled bytes of
// the first 95 columns of one row of what the reader's resize gives, the top row unless another is named.
NumberRead Expected(const RgbCrop& picture, int row = 0) {
  const RgbCrop resized = ResizeForReader(picture.view());
  std::vector<float> logits(3 * 95);
  for (int position = 0; position < 3; ++position) {
    for (int token = 0; token < 95; ++token) {
      const size_t at = (static_cast<size_t>(row) * kReaderWidth + token) * 3 + position;
      const float scaled = static_cast<float>(resized.rgb[at]) / 127.5F - 1.0F;
      logits[static_cast<size_t>(position) * 95 + token] = kStandInGain * scaled;
    }
  }
  return DecodeRead(logits.data());
}

bool SameRead(const NumberRead& got, const NumberRead& expected) {
  return got.text == expected.text && Bits(got.confidence) == Bits(expected.confidence) &&
      Bits(got.logits[0]) == Bits(expected.logits[0]) && Bits(got.logits[1]) == Bits(expected.logits[1]) &&
      got.finite == expected.finite;
}

// The threads of this process, by the kernel's numbers for them.
std::set<std::string> Threads() {
  std::set<std::string> threads;
  for (const auto& entry : fs::directory_iterator("/proc/self/task"))
    threads.insert(entry.path().filename().string());
  return threads;
}

// The threads that are there now and were not among `before`. A count would not do: a thread that has ended
// and been joined stays listed until the kernel has taken it away, so a count taken straight after a reader
// has gone can still hold that reader's threads.
std::set<std::string> StartedSince(const std::set<std::string>& before) {
  std::set<std::string> started;
  for (const std::string& thread : Threads()) {
    if (before.count(thread) == 0)
      started.insert(thread);
  }
  return started;
}

// Whether every one of `threads` has ended, waited for with a bound for the reason above.
bool Ended(const std::set<std::string>& threads) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  for (;;) {
    const std::set<std::string> now = Threads();
    if (std::none_of(threads.begin(), threads.end(), [&](const std::string& thread) { return now.count(thread) != 0; }))
      return true;
    if (std::chrono::steady_clock::now() > deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

// Twenty pictures that each say another number with another confidence.
std::vector<RgbCrop> Pictures() {
  std::vector<RgbCrop> pictures;
  for (int index = 0; index < 20; ++index) {
    pictures.push_back(Spelled(
        1 + index / 10, 1 + index % 10, 0, static_cast<uint8_t>(150 + 5 * index), static_cast<uint8_t>(90 + index)));
  }
  return pictures;
}

void Session() {
  const fs::path good = WriteStandIn("reader", scratch / "graphs" / "reader.onnx");
  const std::vector<int> cpus_before = AllowedCpus();

  // The reader names its model's file and hash; a file named by the variable is taken as it is.
  auto opened = OpenNumberReader({2, 8}, {}, Named(good));
  Check(opened.ok(), "a reader over the stand-in opens: " + opened.status().ToString());
  if (!opened.ok())
    return;
  Check(opened->model.overridden && opened->model.path == good, "the variable's file is the one that is loaded");
  Check(opened->model.sha256 == FindStandIn("reader")->sha256, "and its hash is returned");

  // Reads come back in the pictures' order, whatever the batch: 20 pictures are batches of 8, 8 and 4.
  const std::vector<RgbCrop> pictures = Pictures();
  std::vector<NumberRead> expected;
  for (const RgbCrop& picture : pictures)
    expected.push_back(Expected(picture));
  for (int index = 0; index < 20; ++index) {
    const std::string number = {static_cast<char>('0' + index / 10), static_cast<char>('0' + index % 10)};
    Check(expected[index].text == number, "the picture " + std::to_string(index) + " spells " + number);
    Check(
        index == 0 || Bits(expected[index].confidence) != Bits(expected[index - 1].confidence),
        "each picture is sure of itself in its own way");
  }
  NumberReader& reader = *opened->reader;
  const auto reads = reader.Read(pictures);
  Check(
      reads.ok() && reads->size() == pictures.size(),
      "twenty pictures give twenty reads: " + reads.status().ToString());
  for (size_t index = 0; reads.ok() && index < reads->size() && index < expected.size(); ++index)
    Check(SameRead((*reads)[index], expected[index]), "read " + std::to_string(index) + " in a batch of 8");
  for (const int batch : {1, 3, 20, 64}) {
    auto other = OpenNumberReader({1, batch}, {}, Named(good));
    Check(other.ok(), "a reader with a batch of " + std::to_string(batch) + " opens");
    if (!other.ok())
      continue;
    const auto again = other->reader->Read(pictures);
    bool same = again.ok() && again->size() == expected.size();
    for (size_t index = 0; same && index < expected.size(); ++index)
      same = SameRead((*again)[index], expected[index]);
    Check(same, "the same reads in batches of " + std::to_string(batch));
  }
  const auto none = reader.Read({});
  Check(none.ok() && none->empty(), "no picture gives no read");

  // What the stand-in is made to spell here: one digit, a leading zero, a letter, an end at once, three
  // digits, and values that tie.
  const std::vector<RgbCrop> spelled = {
      Spelled(8, 0, 50, 255, 0), // 7
      Spelled(1, 8, 0, 255, 0), // 07
      Spelled(11, 0, 0, 255, 0), // a letter
      Spelled(0, 3, 4, 255, 0), // the end first
      Spelled(3, 4, 5, 255, 0), // three digits
      Spelled(200, 200, 200, 90, 90) // every token alike
  };
  const auto read_spelled = reader.Read(spelled);
  Check(read_spelled.ok() && read_spelled->size() == spelled.size(), "the spelled pictures are read");
  if (read_spelled.ok() && read_spelled->size() == spelled.size()) {
    const char* texts[] = {"7", "07", "", "", "", ""};
    for (size_t index = 0; index < spelled.size(); ++index) {
      Check(
          (*read_spelled)[index].text == texts[index],
          "spelled picture " + std::to_string(index) + " reads \"" + texts[index] + "\"");
      Check(SameRead((*read_spelled)[index], Expected(spelled[index])), "spelled picture " + std::to_string(index));
    }
    Check((*read_spelled)[0].confidence == 1.0F, "a picture that leaves no doubt is read with confidence 1");
    Check(
        (*read_spelled)[2].confidence == 0 && Bits((*read_spelled)[2].logits[0]) == Bits(16.0F),
        "a letter keeps its value");
  }

  // Pictures of other sizes go through the reader's resize, in Pillow 13's order: the sizes of the table
  // where the two orders give other bytes.
  std::vector<RgbCrop> sized;
  for (const ResizeCase& one : kResizeCases) {
    if (one.pillow_13 != one.horizontal_first && one.width * one.height < 40000)
      sized.push_back(Picture(one.width, one.height, FormulaPicture(one.kind, one.seed, one.width, one.height)));
  }
  Check(sized.size() >= 20, "the table has small pictures on which the orders differ");
  const auto read_sized = reader.Read(sized);
  Check(read_sized.ok() && read_sized->size() == sized.size(), "pictures of other sizes are read");
  int other_order = 0;
  for (size_t index = 0; read_sized.ok() && index < read_sized->size(); ++index) {
    Check(SameRead((*read_sized)[index], Expected(sized[index])), "sized picture " + std::to_string(index));
    // What the older order would have answered.
    const RgbCrop older = HorizontalFirst(sized[index]);
    other_order += !SameRead((*read_sized)[index], Expected(older)) ? 1 : 0;
  }
  Check(other_order > 0, "the older order would have given other reads for some of them");

  // The rows under the top one reach the model as well: a graph that answers from the bottom row.
  auto bottom = OpenNumberReader({1, 8}, {}, Named(WriteStandIn("bottom_row", scratch / "graphs" / "bottom_row.onnx")));
  Check(bottom.ok(), "a graph that answers from the bottom row opens: " + bottom.status().ToString());
  if (bottom.ok()) {
    std::vector<RgbCrop> both = sized;
    both.insert(both.end(), pictures.begin(), pictures.end());
    const auto read_bottom = bottom->reader->Read(both);
    Check(read_bottom.ok() && read_bottom->size() == both.size(), "and reads");
    int other_row = 0;
    for (size_t index = 0; read_bottom.ok() && index < read_bottom->size(); ++index) {
      Check(
          SameRead((*read_bottom)[index], Expected(both[index], kReaderHeight - 1)),
          "bottom row of picture " + std::to_string(index));
      other_row += !SameRead((*read_bottom)[index], Expected(both[index])) ? 1 : 0;
    }
    Check(other_row > 0, "the bottom row says something else than the top one");
  }

  // A picture the reader cannot take is the caller's fault, said with its place, and nothing is read.
  std::vector<RgbCrop> flawed = pictures;
  flawed[13].rgb.pop_back();
  const auto short_picture = reader.Read(flawed);
  Check(absl::IsInvalidArgument(short_picture.status()), "a picture with a byte too few is refused");
  Check(
      short_picture.status().message() == "Crop 13 for the number reader is 128 x 32 with 12287 bytes",
      "by its place among the pictures: " + std::string(short_picture.status().message()));
  flawed[13].rgb.push_back(0);
  flawed[13].rgb.push_back(0);
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "a picture with a byte too many is refused");
  flawed = pictures;
  flawed[0].rgb.pop_back();
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "also when it is the first picture");
  flawed = pictures;
  flawed.back().rgb.pop_back();
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "and when it is the last");
  flawed = pictures;
  flawed[2] = Picture(0, 5, {});
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "a picture without width is refused");
  flawed[2] = Picture(5, 0, {});
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "a picture without height is refused");
  flawed[2] = Picture(kMaximumReaderCropSide + 1, 1, std::vector<uint8_t>((kMaximumReaderCropSide + 1) * 3));
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "a picture too wide is refused");
  flawed[2] = Picture(1, kMaximumReaderCropSide + 1, std::vector<uint8_t>((kMaximumReaderCropSide + 1) * 3));
  Check(absl::IsInvalidArgument(reader.Read(flawed).status()), "a picture too high is refused");
  flawed[2] = Picture(kMaximumReaderCropSide, 1, std::vector<uint8_t>(kMaximumReaderCropSide * 3, 90));
  Check(reader.Read(flawed).ok(), "the widest picture is read");
  flawed[2] = Picture(1, kMaximumReaderCropSide, std::vector<uint8_t>(kMaximumReaderCropSide * 3, 90));
  Check(reader.Read(flawed).ok(), "the highest picture is read");
  // The smallest pictures there are.
  const std::vector<RgbCrop> smallest = {
      Picture(1, 1, {200, 10, 90}),
      Picture(1, 5, FormulaPicture(2, 3, 1, 5)),
      Picture(5, 1, FormulaPicture(2, 4, 5, 1))};
  const auto read_smallest = reader.Read(smallest);
  Check(read_smallest.ok() && read_smallest->size() == 3, "pictures of one pixel a side are read");
  for (size_t index = 0; read_smallest.ok() && index < read_smallest->size(); ++index)
    Check(SameRead((*read_smallest)[index], Expected(smallest[index])), "smallest picture " + std::to_string(index));

  // Stopping: before anything, and between two batches. The caller's thread asks before each batch and
  // once in the session, so its third question is the second batch's.
  const auto stopped = reader.Read(pictures, [] { return true; });
  Check(absl::IsCancelled(stopped.status()), "a read that is stopped before it begins gives no reads");
  Check(stopped.status().message() == "The number reader was stopped", "and says so");
  const std::thread::id caller = std::this_thread::get_id();
  // The caller's second question is the session's own, before it runs: what the session answers is the
  // read's answer.
  std::atomic<int> asked_twice{0};
  const auto in_session = reader.Read(pictures, [&] {
    if (std::this_thread::get_id() == caller)
      ++asked_twice;
    return asked_twice.load() >= 2;
  });
  Check(absl::IsCancelled(in_session.status()) && asked_twice.load() == 2, "a read that is stopped in the session");
  // Three pictures are one batch, after which the reader asks nothing more: only the session, which was
  // handed the question, can have stopped this read.
  const std::vector<RgbCrop> one_batch(pictures.begin(), pictures.begin() + 3);
  std::atomic<int> asked_of_one{0};
  const auto only_in_session = reader.Read(one_batch, [&] {
    if (std::this_thread::get_id() == caller)
      ++asked_of_one;
    return asked_of_one.load() >= 2;
  });
  Check(
      absl::IsCancelled(only_in_session.status()) && asked_of_one.load() == 2,
      "a read of one batch that is stopped in the session gives no reads");
  std::atomic<int> asked{0};
  const auto midway = reader.Read(pictures, [&] {
    if (std::this_thread::get_id() == caller)
      ++asked;
    return asked.load() >= 3;
  });
  Check(absl::IsCancelled(midway.status()), "a read that is stopped between two batches gives no reads");
  Check(asked.load() == 3, "it was stopped at the second batch");
  std::atomic<int> questions{0};
  const auto unstopped = reader.Read(pictures, [&] {
    ++questions;
    return false;
  });
  Check(
      unstopped.ok() && unstopped->size() == pictures.size() && questions.load() >= 3,
      "a read that is asked and not stopped reads everything, and the reader goes on after a stopped read");

  // The reader has the threads it is told: the caller's and that many less one of the session's own.
  opened->reader.reset();
  for (const int threads : {1, 2, 5}) {
    const std::set<std::string> before = Threads();
    auto counted = OpenNumberReader({threads, 8}, {}, Named(good));
    const std::set<std::string> started = StartedSince(before);
    Check(counted.ok(), "a reader of " + std::to_string(threads) + " threads opens");
    Check(
        started.size() == static_cast<size_t>(threads) - 1,
        "a reader of " + std::to_string(threads) + " threads starts " + std::to_string(threads - 1) + ", not " +
            std::to_string(started.size()));
    if (!counted.ok())
      continue;
    const auto with_threads = counted->reader->Read(pictures);
    bool same = with_threads.ok() && with_threads->size() == expected.size();
    for (size_t index = 0; same && index < expected.size(); ++index)
      same = SameRead((*with_threads)[index], expected[index]);
    Check(same, "and reads the same");
    counted->reader.reset();
    Check(Ended(started), "and its threads end with it");
  }
  Check(AllowedCpus() == cpus_before, "the reader leaves the calling thread's CPUs as they were");

  // What the caller has to name.
  const auto no_thread = OpenNumberReader({0, 8}, {}, Named(good));
  Check(absl::IsInvalidArgument(no_thread.status()), "no thread is refused");
  Check(no_thread.status().message() == "The number reader needs at least one thread, not 0", "by its number");
  Check(absl::IsInvalidArgument(OpenNumberReader({-1, 8}, {}, Named(good)).status()), "fewer than none too");
  const auto no_batch = OpenNumberReader({2, 0}, {}, Named(good));
  Check(absl::IsInvalidArgument(no_batch.status()), "a batch of nothing is refused");
  Check(no_batch.status().message() == "The number reader's batch is 1 to 64, not 0", "by its number");
  const auto large_batch = OpenNumberReader({2, kMaximumReaderBatch + 1}, {}, Named(good));
  Check(absl::IsInvalidArgument(large_batch.status()), "a batch above the largest is refused");
  Check(large_batch.status().message() == "The number reader's batch is 1 to 64, not 65", "by its number");
  Check(OpenNumberReader({2, 1}, {}, Named(good)).ok(), "a batch of one is taken");
  Check(OpenNumberReader({2, kMaximumReaderBatch}, {}, Named(good)).ok(), "the largest batch is taken");
  Check(
      absl::IsInvalidArgument(OpenNumberReader({0, 8}, {}, Named(scratch / "absent.onnx")).status()),
      "what the caller names is looked at before the file");

  // A model that answers for fewer pictures than it is given is not read past its answer.
  auto few = OpenNumberReader({1, 8}, {}, Named(WriteStandIn("one_answer", scratch / "graphs" / "one_answer.onnx")));
  Check(few.ok(), "a graph that answers for one picture opens: " + few.status().ToString());
  if (few.ok()) {
    const auto one = few->reader->Read({pictures[7]});
    Check(one.ok() && one->size() == 1 && SameRead(one->front(), expected[7]), "its answer for one picture is read");
    const auto two = few->reader->Read({pictures[7], pictures[8]});
    Check(absl::IsInternal(two.status()), "its answer for one picture of two is refused");
    Check(
        two.status().message() ==
            "The number reader's model answered for another number of crops than the 2 it was given",
        "by the number it was given");
  }

  // A graph with other tensors is not the reader's model.
  for (const char* name : {"other_output_name", "other_input_name", "fewer_tokens"}) {
    const fs::path other = WriteStandIn(name, scratch / "graphs" / (std::string(name) + ".onnx"));
    const auto refused = OpenNumberReader({1, 8}, {}, Named(other));
    Check(!refused.ok(), std::string("a graph with ") + name + " is refused");
    Check(absl::IsFailedPrecondition(refused.status()), std::string("as a model of another contract: ") + name);
    Check(RefusalOf(refused.status()) == Refusal::kNoModel, std::string("with the word of a model not had: ") + name);
  }
  const fs::path rubbish = scratch / "graphs" / "rubbish.onnx";
  std::ofstream(rubbish, std::ios::binary) << "not a graph";
  Check(!OpenNumberReader({1, 8}, {}, Named(rubbish)).ok(), "a file that is no graph is refused");
  // A model that cannot be had carries the word of one, whichever step finds it out and whatever its code: the
  // runtime that makes no reader of a file, and a file that is not there. What the caller names wrongly and a
  // stop carry none.
  Check(
      RefusalOf(OpenNumberReader({1, 8}, {}, Named(rubbish)).status()) == Refusal::kNoModel,
      "a file that is no graph is a model that cannot be had");
  const auto absent = OpenNumberReader({1, 8}, {}, Named(scratch / "graphs" / "absent.onnx"));
  Check(
      absl::IsNotFound(absent.status()) && RefusalOf(absent.status()) == Refusal::kNoModel,
      "a file that is not there is a model that cannot be had: " + std::string(absent.status().message()));
  Check(!RefusalOf(OpenNumberReader({0, 8}, {}, Named(good)).status()), "a wrong number of threads is no such lack");
  const auto not_opened = OpenNumberReader({1, 8}, [] { return true; }, Named(good));
  Check(
      absl::IsCancelled(not_opened.status()) && !RefusalOf(not_opened.status()),
      "a stop while the model is opened is a stop, without the word: " + std::string(not_opened.status().message()));
  ::unsetenv(kTestVariable);
}

// ---- Which file is loaded.

void Model() {
  const StandIn* reader = FindStandIn("reader");
  const StandIn* other = FindStandIn("other_output_name");
  if (reader == nullptr || other == nullptr) {
    Check(false, "the table holds the two stand-ins");
    return;
  }
  const fs::path home = scratch / "home";
  const fs::path models = home / ".hstream" / "models";
  ::setenv("HOME", home.c_str(), 1);
  ::unsetenv(kTestVariable);
  // An address that refuses at once, so that a fetch ends there and reaches no other host: a port of this
  // host that is bound here, which keeps it from anything else, and never listened on. Where no port can be
  // bound the discard port stands in, which hardly any host serves.
  ::setenv("no_proxy", "127.0.0.1", 1);
  const int refusing = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t length = sizeof address;
  const bool bound = refusing >= 0 &&
      ::bind(refusing, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 &&
      ::getsockname(refusing, reinterpret_cast<sockaddr*>(&address), &length) == 0;
  const std::string host = "127.0.0.1:" + std::to_string(bound ? ntohs(address.sin_port) : 9);
  const std::string nowhere = "https://" + host + "/";

  // The cached file with the source's hash is the model, without a fetch.
  WriteStandIn("reader", models / "stand-in.onnx");
  const ReaderModelSource cached{"stand-in.onnx", nowhere + "stand-in.onnx", reader->sha256, kTestVariable};
  const auto located = LocateReaderModel(cached);
  Check(located.ok(), "the cached file is found: " + located.status().ToString());
  if (located.ok()) {
    Check(fs::equivalent(located->path, models / "stand-in.onnx"), "at its place under the home");
    Check(!located->overridden && located->sha256 == reader->sha256, "with the hash the source names");
  }
  auto opened = OpenNumberReader({1, 8}, {}, cached);
  Check(opened.ok() && !opened->model.overridden && opened->model.sha256 == reader->sha256, "and a reader opens on it");
  if (opened.ok()) {
    const auto reads = opened->reader->Read({Spelled(8, 0, 50, 255, 0)});
    Check(reads.ok() && reads->size() == 1 && reads->front().text == "7", "and reads");
  }

  // A cached file with another hash is not loaded: the source's file is fetched in its place, which fails
  // here, and what was cached stays as it was.
  const ReaderModelSource wrong{"stand-in.onnx", nowhere + "stand-in.onnx", other->sha256, kTestVariable};
  const auto refused = LocateReaderModel(wrong);
  Check(!refused.ok(), "a cached file with another hash is refused");
  Check(
      absl::IsUnavailable(refused.status()), "because the right one cannot be fetched: " + refused.status().ToString());
  Check(!OpenNumberReader({1, 8}, {}, wrong).ok(), "and no reader opens on it");
  Check(
      ReadBytes(models / "stand-in.onnx") == std::string(reader->bytes, reader->size), "the cached file is as it was");
  // A file that is not cached is fetched, which fails here.
  const ReaderModelSource absent{"absent.onnx", nowhere + "absent.onnx", reader->sha256, kTestVariable};
  Check(absl::IsUnavailable(LocateReaderModel(absent).status()), "a file that is not cached cannot be fetched here");
  Check(!fs::exists(models / "absent.onnx"), "and nothing takes its place");
  // A stopped search does not go to fetch it: the fetch is handed the question.
  Check(
      absl::IsCancelled(LocateReaderModel(absent, [] { return true; }).status()),
      "a stopped search for a file that is not cached fetches nothing");
  // The address the fetch is given is the source's: one that is not HTTPS is refused before anything is asked
  // of it.
  const ReaderModelSource plain{"absent.onnx", "http://" + host + "/absent.onnx", reader->sha256, kTestVariable};
  const auto not_fetched = LocateReaderModel(plain);
  Check(
      absl::IsInvalidArgument(not_fetched.status()),
      "a source whose address is not HTTPS is refused: " + not_fetched.status().ToString());

  // The variable names a file: it is loaded whatever its hash, and the hash returned is the file's.
  const fs::path elsewhere = WriteStandIn("other_output_name", scratch / "graphs" / "elsewhere.onnx");
  ::setenv(kTestVariable, elsewhere.c_str(), 1);
  const auto named = LocateReaderModel(wrong);
  Check(
      named.ok() && named->overridden && named->path == elsewhere && named->sha256 == other->sha256,
      "the variable's file is taken with its own hash");
  const auto named_other = LocateReaderModel(cached);
  Check(
      named_other.ok() && named_other->overridden && named_other->sha256 == other->sha256,
      "also where the source names another hash");
  ::setenv(kTestVariable, (scratch / "graphs" / "gone.onnx").c_str(), 1);
  const auto gone = LocateReaderModel(cached);
  Check(absl::IsNotFound(gone.status()), "a variable that names no file is said");
  Check(
      gone.status().message() ==
          std::string(kTestVariable) +
              " names a file that cannot be read: " + (scratch / "graphs" / "gone.onnx").string(),
      "by the variable's name and the file's: " + std::string(gone.status().message()));
  // An empty variable names nothing.
  ::setenv(kTestVariable, "", 1);
  const auto empty = LocateReaderModel(cached);
  Check(empty.ok() && !empty->overridden, "an empty variable is no variable");
  // A source without a variable never reads one.
  ::setenv(kTestVariable, elsewhere.c_str(), 1);
  const ReaderModelSource fixed{"stand-in.onnx", nowhere + "stand-in.onnx", reader->sha256, ""};
  const auto unnamed = LocateReaderModel(fixed);
  Check(unnamed.ok() && !unnamed->overridden && unnamed->sha256 == reader->sha256, "a source without a variable");
  ::unsetenv(kTestVariable);

  Check(absl::IsCancelled(LocateReaderModel(cached, [] { return true; }).status()), "a stopped search finds nothing");
  ::setenv(kTestVariable, elsewhere.c_str(), 1);
  const auto stopped_named = LocateReaderModel(cached, [] { return true; });
  Check(absl::IsCancelled(stopped_named.status()), "nor does a stopped search for the variable's file");
  ::unsetenv(kTestVariable);
  Check(
      absl::IsCancelled(OpenNumberReader({1, 8}, [] { return true; }, cached).status()), "nor does a stopped opening");
  ::unsetenv("HOME");
  const auto homeless = LocateReaderModel(cached);
  Check(absl::IsNotFound(homeless.status()), "without a home there is no cache");
  Check(homeless.status().message() == "HOME is unavailable for the number reader's model cache", "and that is said");
  ::setenv("HOME", "", 1);
  Check(absl::IsNotFound(LocateReaderModel(cached).status()), "nor with an empty one");
  ::setenv("HOME", home.c_str(), 1);

  // What this build fetches: the name carries the hash's first sixteen digits, the address ends in the name.
  const ReaderModelSource& released = ReleasedReaderModel();
  Check(
      released.sha256.size() == 64 && released.sha256.find_first_not_of("0123456789abcdef") == std::string::npos,
      "the released model's hash is a SHA-256 in lower case");
  Check(
      released.file_name == "shift-number-reader-parseq-" + released.sha256.substr(0, 16) + ".onnx",
      "its name carries the hash's first sixteen digits");
  Check(
      released.url ==
          "https://github.com/cjolivier01/HockeyMONStream/releases/download/pretrained-assets-v1/" + released.file_name,
      "its address is the release's");
  Check(released.override_variable == "HSTREAM_SHIFT_READER_ONNX", "its variable");
  Check(released.sha256 == "d7ecb708ab84f93b7c1227517b1aa15c9b7cfd153b4f01b24a50ea5e1548c62c", "its hash");
  if (refusing >= 0)
    ::close(refusing);
}

} // namespace

int main() {
  const char* temporary = std::getenv("TEST_TMPDIR");
  std::string made =
      (fs::path(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") / "number-reader-XXXXXX").string();
  if (::mkdtemp(made.data()) == nullptr) {
    std::cerr << "FAIL: no directory for the test's files\n";
    return 1;
  }
  scratch = made;
  Bands();
  Cuts();
  Resize();
  Coefficients();
  Scaling();
  Decode();
  Session();
  Model();
  std::error_code ignored;
  fs::remove_all(scratch, ignored);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "number_reader_test: every check passed\n";
  return 0;
}
