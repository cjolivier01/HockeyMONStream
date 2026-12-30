// The colour descriptor, held to what the scanner that was measured computed with numpy and OpenCV
// (testdata/shift_scan_cases.inc): OpenCV's two conversions on every colour there is, numpy's sum, and the 69
// numbers of boxes on pictures made by formula.
#include "hstream/src/libs/shifts/ShiftColour.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "src/libs/shifts/testdata/ShiftScanCases.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

// Every colour through both conversions, hashed as the script hashes OpenCV's answers: for each red value
// the 65,536 colours in order of green and then blue, three Lab bytes and three HSV bytes each; then the
// hash of the 256 hashes' text.
void EveryColour() {
  std::string digests;
  std::string bytes(65536 * 6, '\0');
  for (int red = 0; red < 256; ++red) {
    size_t at = 0;
    for (int green = 0; green < 256; ++green) {
      for (int blue = 0; blue < 256; ++blue) {
        const uint8_t rgb[3] = {static_cast<uint8_t>(red), static_cast<uint8_t>(green), static_cast<uint8_t>(blue)};
        uint8_t lab[3], hsv[3];
        RgbToLab8(rgb, lab);
        RgbToHsv8(rgb, hsv);
        for (const uint8_t value : lab)
          bytes[at++] = static_cast<char>(value);
        for (const uint8_t value : hsv)
          bytes[at++] = static_cast<char>(value);
      }
    }
    digests += json::Sha256Hex(bytes);
  }
  Check(json::Sha256Hex(digests) == kColourDigest, "Lab and HSV of all 16,777,216 colours are OpenCV's");

  // A few by hand, as OpenCV gives them.
  const auto lab = [](uint8_t r, uint8_t g, uint8_t b) {
    const uint8_t rgb[3] = {r, g, b};
    uint8_t out[3];
    RgbToLab8(rgb, out);
    return std::to_string(out[0]) + " " + std::to_string(out[1]) + " " + std::to_string(out[2]);
  };
  const auto hsv = [](uint8_t r, uint8_t g, uint8_t b) {
    const uint8_t rgb[3] = {r, g, b};
    uint8_t out[3];
    RgbToHsv8(rgb, out);
    return std::to_string(out[0]) + " " + std::to_string(out[1]) + " " + std::to_string(out[2]);
  };
  Check(lab(0, 0, 0) == "0 128 128", "black is L 0 without colour: " + lab(0, 0, 0));
  Check(lab(255, 255, 255) == "255 128 128", "white is L 255 without colour: " + lab(255, 255, 255));
  Check(lab(255, 0, 0) == "136 208 195", "red: " + lab(255, 0, 0));
  Check(lab(0, 6, 98) == "24 163 77", "a dark blue whose cube root OpenCV rounds its own way: " + lab(0, 6, 98));
  Check(hsv(0, 0, 0) == "0 0 0", "black has no hue and no saturation");
  Check(hsv(255, 0, 0) == "0 255 255", "red is hue 0");
  Check(hsv(0, 255, 0) == "60 255 255", "green is hue 60 of 180");
  Check(hsv(0, 0, 255) == "120 255 255", "blue is hue 120");
  Check(hsv(255, 0, 255) == "150 255 255", "magenta is hue 150: a hue below zero goes round");
  Check(hsv(200, 200, 200) == "0 0 200", "grey has no saturation");
  Check(hsv(100, 50, 50) == "0 128 100", "half saturated: " + hsv(100, 50, 50));
}

void Sums() {
  for (const SumCase& c : kSumCases) {
    Sequence sequence(c.seed);
    std::vector<float> values;
    for (size_t i = 0; i < c.count; ++i)
      values.push_back(sequence.Single(100.0F));
    Check(
        BitsOf(PairwiseSum(values.data(), values.size())) == c.bits,
        "numpy's sum of " + std::to_string(c.count) + " single-precision numbers, to the bit");
  }
}

void Descriptors() {
  Check(ColourNames()[0] == "chest_L_mean" && ColourNames()[1] == "chest_L_median", "the first names");
  Check(
      ColourNames()[7] == "chest_black" && ColourNames()[8] == "chest_grey" && ColourNames()[9] == "chest_white",
      "the plain shares");
  Check(ColourNames()[10] == "chest_dark_hue0" && ColourNames()[21] == "chest_dark_hue165", "the dark bins");
  Check(ColourNames()[22] == "chest_bright_hue0" && ColourNames()[33] == "chest_bright_hue165", "the bright bins");
  Check(ColourNames()[34] == "upper_L_mean" && ColourNames()[67] == "upper_bright_hue165", "the second region");
  Check(ColourNames()[68] == "chest_inside", "the last name");
  // Every name, written out a second time: a region's 34 are ten numbers and two rows of twelve hues.
  {
    std::vector<std::string> names;
    for (const char* region : {"chest", "upper"}) {
      for (const char* number :
           {"L_mean", "L_median", "a_mean", "b_mean", "R_mean", "G_mean", "B_mean", "black", "grey", "white"})
        names.push_back(std::string(region) + "_" + number);
      for (const char* shade : {"dark", "bright"})
        for (int hue = 0; hue < 180; hue += 15)
          names.push_back(std::string(region) + "_" + shade + "_hue" + std::to_string(hue));
    }
    names.push_back("chest_inside");
    bool same = names.size() == kColourValues;
    for (size_t i = 0; same && i < kColourValues; ++i)
      same = ColourNames()[i] == names[i];
    Check(same, "the 69 names in their order");
  }

  size_t without_chest = 0, without_any = 0, with_both = 0;
  for (size_t i = 0; i < std::size(kColourCases); ++i) {
    const ColourCase& c = kColourCases[i];
    const std::vector<uint8_t> rgb = FormulaPicture(c.kind, c.width, c.height);
    const RgbView picture{rgb.data(), c.width, c.height, 0};
    const auto values = ColourDescriptor(picture, {c.box[0], c.box[1], c.box[2], c.box[3]});
    size_t wrong = 0, first = kColourValues;
    for (size_t value = 0; value < kColourValues; ++value) {
      if (BitsOf(values[value]) != c.values[value]) {
        ++wrong;
        first = std::min(first, value);
      }
    }
    Check(
        wrong == 0,
        "colour case " + std::to_string(i) + ": " + std::to_string(wrong) + " of 69 numbers differ, first " +
            (first < kColourValues ? ColourNames()[first] : std::string()));
    const bool chest = !std::isnan(values[0]), upper = !std::isnan(values[kColourRegionValues]);
    without_chest += !chest && upper;
    without_any += !chest && !upper;
    with_both += chest && upper;
    // The shares of a region add up to one.
    for (const size_t region : {size_t{0}, kColourRegionValues}) {
      if (std::isnan(values[region]))
        continue;
      double total = 0;
      for (size_t share = 7; share < kColourRegionValues; ++share)
        total += values[region + share];
      Check(std::fabs(total - 1.0) < 1e-5, "colour case " + std::to_string(i) + ": the shares add up to one");
    }
  }
  Check(with_both >= 8 && without_any >= 2, "the table has boxes with both regions and boxes with none");

  // The same picture with rows further apart gives the same numbers: the stride is honoured.
  const ColourCase& c = kColourCases[0];
  const std::vector<uint8_t> packed = FormulaPicture(c.kind, c.width, c.height);
  const ptrdiff_t stride = static_cast<ptrdiff_t>(c.width) * 3 + 7;
  std::vector<uint8_t> padded(static_cast<size_t>(stride) * c.height, 0x5a);
  for (int y = 0; y < c.height; ++y)
    std::copy_n(packed.data() + static_cast<size_t>(y) * c.width * 3, c.width * 3, padded.data() + y * stride);
  const auto wide =
      ColourDescriptor({padded.data(), c.width, c.height, stride}, {c.box[0], c.box[1], c.box[2], c.box[3]});
  bool same = true;
  for (size_t value = 0; value < kColourValues; ++value)
    same = same && BitsOf(wide[value]) == c.values[value];
  Check(same, "a picture whose rows lie further apart gives the same numbers");

  // A region needs two columns and two rows in the picture. A box 100 wide whose left edge lies 66 pixels
  // left of the picture has its chest, from 32 to 68 hundredths of it, in the picture's columns 0 and 1; one
  // pixel further left it has column 0 alone. The upper body, from 10 to 90 hundredths, is in the picture
  // either way.
  {
    const std::vector<uint8_t> flat(static_cast<size_t>(64) * 64 * 3, 200);
    const RgbView view{flat.data(), 64, 64, 0};
    const auto two = ColourDescriptor(view, {-66.0, 0.0, 100.0, 60.0});
    const auto one = ColourDescriptor(view, {-67.0, 0.0, 100.0, 60.0});
    Check(two[4] == 200.0F && two[9] == 1.0F, "a chest of two columns has its numbers: " + std::to_string(two[4]));
    Check(std::isnan(one[4]) && std::isnan(one[0]), "a chest of one column has none");
    Check(one[kColourRegionValues + 4] == 200.0F, "while the upper body beside it has");
    Check(one[kColourChestInside] > 0 && one[kColourChestInside] < 0.05F, "and the chest's share inside is said");
    // The same from above: a box 40 high whose top lies 16 rows above the picture has its chest in rows 0 and
    // 1, and one row further up in row 0 alone.
    const auto two_rows = ColourDescriptor(view, {0.0, -16.0, 40.0, 40.0});
    const auto one_row = ColourDescriptor(view, {0.0, -17.0, 40.0, 40.0});
    Check(two_rows[4] == 200.0F && std::isnan(one_row[4]), "two rows are enough for the chest and one is not");
  }
  // A coloured pixel is bright from a value of 140 on and dark below it: a flat red of each, whose hue is 0.
  for (const int value : {140, 139}) {
    std::vector<uint8_t> flat(static_cast<size_t>(32) * 32 * 3, 20);
    for (size_t at = 0; at < flat.size(); at += 3)
      flat[at] = static_cast<uint8_t>(value);
    const auto red = ColourDescriptor({flat.data(), 32, 32, 0}, {0.0, 0.0, 32.0, 32.0});
    const float dark = value < 140 ? 1.0F : 0.0F;
    Check(
        red[10] == dark && red[22] == 1.0F - dark,
        "a red of value " + std::to_string(value) + " is " + (value < 140 ? "dark" : "bright") + ": " +
            std::to_string(red[10]) + " dark, " + std::to_string(red[22]) + " bright");
  }
  // A region of 64 pixels on a side is seen whole, and one of 65 on a grid of every second pixel, from the
  // second. Red is 200 in the even columns and 40 in the odd ones, green the same by rows: their means say
  // which pixels were seen. The box is one whose chest and upper body both cover the whole picture.
  for (const int side : {64, 65}) {
    std::vector<uint8_t> striped(static_cast<size_t>(side) * side * 3, 90);
    for (int y = 0; y < side; ++y) {
      for (int x = 0; x < side; ++x) {
        uint8_t* pixel = striped.data() + (static_cast<size_t>(y) * side + x) * 3;
        pixel[0] = x % 2 == 0 ? 200 : 40;
        pixel[1] = y % 2 == 0 ? 200 : 40;
      }
    }
    const auto seen = ColourDescriptor({striped.data(), side, side, 0}, {-400.0, -300.0, 1000.0, 1000.0});
    const float wanted = side == 64 ? 120.0F : 40.0F;
    Check(
        seen[4] == wanted && seen[5] == wanted && seen[6] == 90.0F && seen[kColourRegionValues + 4] == wanted &&
            seen[kColourRegionValues + 5] == wanted,
        "a region of " + std::to_string(side) + " pixels on a side: red " + std::to_string(seen[4]) + ", green " +
            std::to_string(seen[5]));
  }
  // A box that is no number, and one a million pixels away, have no numbers and are no fault.
  {
    const std::vector<uint8_t> flat(static_cast<size_t>(16) * 16 * 3, 90);
    const RgbView view{flat.data(), 16, 16, 0};
    for (const PictureBox& box :
         {PictureBox{std::nan(""), 0.0, 8.0, 8.0},
          PictureBox{2.0e6, 0.0, 8.0, 8.0},
          PictureBox{0.0, -3.0e6, 8.0, 8.0}}) {
      const auto none = ColourDescriptor(view, box);
      bool regions = true;
      for (size_t i = 0; i < 2 * kColourRegionValues; ++i)
        regions = regions && std::isnan(none[i]);
      Check(regions, "a box without a place has no colour");
    }
  }
  // No picture, no numbers: without bytes, without a width, without a height.
  const uint8_t one_pixel[3] = {1, 2, 3};
  for (const RgbView& empty :
       {RgbView{nullptr, 10, 10, 0}, RgbView{one_pixel, 0, 10, 0}, RgbView{one_pixel, 10, 0, 0}}) {
    const auto nothing = ColourDescriptor(empty, {0, 0, 5, 5});
    bool all = true;
    for (const float value : nothing)
      all = all && std::isnan(value);
    Check(all, "without a picture every number is NaN, the chest's share inside too");
  }
  (void)without_chest;
}

} // namespace

int main() {
  EveryColour();
  Sums();
  Descriptors();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_colour_test: every check passed\n";
  return 0;
}
