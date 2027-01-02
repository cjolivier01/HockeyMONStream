#include "hstream/src/libs/shifts/ShiftColour.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftLooks.h"

namespace hm::shifts {
namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// ---- OpenCV's eight-bit RGB to Lab. Whole numbers throughout: a gamma table, a matrix in units of 2^-12
// and a cube-root table in units of 2^-15.

// 2040 times the linear value of an sRGB byte, rounded: 2040 * ((b / 255 + 0.055) / 1.055)^2.4, and
// 2040 * (b / 255) / 12.92 for the lowest bytes.
constexpr uint16_t kLinear[256] = {
    0,    1,    1,    2,    2,    3,    4,    4,    5,    6,    6,    7,    8,    8,    9,    10,   11,   11,   12,
    13,   14,   15,   16,   17,   19,   20,   21,   22,   24,   25,   26,   28,   29,   31,   33,   34,   36,   38,
    40,   41,   43,   45,   47,   49,   51,   54,   56,   58,   60,   63,   65,   68,   70,   73,   75,   78,   81,
    83,   86,   89,   92,   95,   98,   101,  105,  108,  111,  115,  118,  121,  125,  129,  132,  136,  140,  144,
    147,  151,  155,  160,  164,  168,  172,  176,  181,  185,  190,  194,  199,  204,  209,  213,  218,  223,  228,
    233,  239,  244,  249,  255,  260,  265,  271,  277,  282,  288,  294,  300,  306,  312,  318,  324,  331,  337,
    343,  350,  356,  363,  370,  376,  383,  390,  397,  404,  411,  418,  426,  433,  440,  448,  455,  463,  471,
    478,  486,  494,  502,  510,  518,  527,  535,  543,  552,  560,  569,  578,  586,  595,  604,  613,  622,  631,
    641,  650,  659,  669,  678,  688,  698,  707,  717,  727,  737,  747,  757,  768,  778,  788,  799,  809,  820,
    831,  842,  852,  863,  875,  886,  897,  908,  920,  931,  943,  954,  966,  978,  990,  1002, 1014, 1026, 1038,
    1050, 1063, 1075, 1088, 1101, 1113, 1126, 1139, 1152, 1165, 1178, 1192, 1205, 1218, 1232, 1245, 1259, 1273, 1287,
    1301, 1315, 1329, 1343, 1357, 1372, 1386, 1401, 1415, 1430, 1445, 1460, 1475, 1490, 1505, 1521, 1536, 1551, 1567,
    1583, 1598, 1614, 1630, 1646, 1662, 1678, 1695, 1711, 1728, 1744, 1761, 1778, 1794, 1811, 1828, 1846, 1863, 1880,
    1897, 1915, 1933, 1950, 1968, 1986, 2004, 2022, 2040};

constexpr int kLinearWhite = 2040; // what white is in the table above
constexpr int kMatrixShift = 12, kCubeRootShift = 15;
// sRGB to XYZ for the D65 white, each row divided by the white's component, in units of 2^-12.
constexpr int kToXyz[9] = {1777, 1541, 778, 871, 2929, 296, 73, 448, 3575};
// Below this many 2040ths the function that stands in for the cube root is a straight line.
constexpr int kLineEnds = 18;

// f(i / 2040) in units of 2^-15, where f is the cube root above 216/24389 and 841/108 x + 16/116 below.
// Each entry is the exact value rounded, but for two that OpenCV's own arithmetic rounds the other way.
struct CubeRoots {
  uint16_t value[kLinearWhite + 1];
  CubeRoots() {
    for (uint64_t i = 0; i <= kLinearWhite; ++i) {
      if (i <= kLineEnds) {
        const uint64_t denominator = 108 * 2040 * 29;
        value[i] = static_cast<uint16_t>((2 * 32768 * (24389 * i + 881280) + denominator) / (2 * denominator));
        continue;
      }
      // The largest n with (2n - 1)^3 * 2040 <= 8 * 2^45 * i: n is 2^15 * cbrt(i / 2040) rounded.
      const uint64_t target = (uint64_t{8} << 45) * i;
      uint64_t low = 0, high = 1 << 16;
      while (low < high) {
        const uint64_t middle = (low + high + 1) / 2, odd = 2 * middle - 1;
        if (odd * odd * odd * 2040 <= target)
          low = middle;
        else
          high = middle - 1;
      }
      value[i] = static_cast<uint16_t>(low);
    }
    value[49] -= 1;
    value[628] += 1;
  }
};
const CubeRoots& CubeRootTable() {
  static const CubeRoots table;
  return table;
}

int Rounded(int value, int shift) {
  return (value + (1 << (shift - 1))) >> shift;
}
uint8_t Byte(int value) {
  return static_cast<uint8_t>(std::clamp(value, 0, 255));
}

// ---- OpenCV's eight-bit RGB to HSV: two tables of quotients in units of 2^-12.

constexpr int kHsvShift = 12;
// p / q rounded to the nearest whole number, the even one of two that are equally near.
int RoundedQuotient(int p, int q) {
  int n = (2 * p + q) / (2 * q);
  if ((2 * p + q) % (2 * q) == 0 && n % 2 == 1)
    --n;
  return n;
}
struct HsvQuotients {
  int saturation[256], hue[256];
  HsvQuotients() {
    saturation[0] = hue[0] = 0;
    for (int i = 1; i < 256; ++i) {
      saturation[i] = RoundedQuotient(255 << kHsvShift, i);
      hue[i] = RoundedQuotient(180 << kHsvShift, 6 * i);
    }
  }
};
const HsvQuotients& HsvTable() {
  static const HsvQuotients table;
  return table;
}

// What the shares of a region are counted over.
constexpr int kColouredFrom = 60; // saturation
constexpr int kBlackBelow = 90, kWhiteAbove = 150; // value, of pixels without colour
constexpr int kDarkBelow = 140; // value, of coloured pixels
constexpr int kHueBins = 12, kHueBinWidth = 15;
constexpr int kLargestSide = 64; // a longer side of a region is sampled on a grid

float Mean(double sum, double count) {
  return static_cast<float>(sum / count);
}

// The 34 numbers of one region. Nothing is written where the region has fewer than two columns or rows in
// the picture.
void DescribeRegion(const RgbView& picture, const PictureBox& box, const BandFractions& region, float* out) {
  const auto rectangle = BandRectangle(box, region);
  if (!rectangle)
    return;
  const int x0 = std::max(0, rectangle->left), x1 = std::min(picture.width, rectangle->right);
  const int y0 = std::max(0, rectangle->top), y1 = std::min(picture.height, rectangle->bottom);
  if (x1 - x0 < 2 || y1 - y0 < 2)
    return;
  const int step_x = std::max(1, (x1 - x0 + kLargestSide - 1) / kLargestSide);
  const int step_y = std::max(1, (y1 - y0 + kLargestSide - 1) / kLargestSide);
  const ptrdiff_t row_bytes = picture.stride != 0 ? picture.stride : static_cast<ptrdiff_t>(picture.width) * 3;

  std::vector<float> lightness;
  int64_t sum_a = 0, sum_b = 0, sum_rgb[3] = {0, 0, 0};
  int64_t plain = 0, black = 0, white = 0, dark[kHueBins] = {}, bright[kHueBins] = {};
  const float lightness_scale = static_cast<float>(100.0 / 255.0);
  for (int y = y0 + step_y / 2; y < y1; y += step_y) {
    const uint8_t* row = picture.data + y * row_bytes;
    for (int x = x0 + step_x / 2; x < x1; x += step_x) {
      const uint8_t* pixel = row + static_cast<ptrdiff_t>(x) * 3;
      uint8_t lab[3], hsv[3];
      RgbToLab8(pixel, lab);
      RgbToHsv8(pixel, hsv);
      lightness.push_back(static_cast<float>(lab[0]) * lightness_scale);
      sum_a += lab[1];
      sum_b += lab[2];
      for (int channel = 0; channel < 3; ++channel)
        sum_rgb[channel] += pixel[channel];
      const int bin = std::min(hsv[0] / kHueBinWidth, kHueBins - 1);
      if (hsv[1] < kColouredFrom) {
        ++plain;
        black += hsv[2] < kBlackBelow;
        white += hsv[2] > kWhiteAbove;
      } else if (hsv[2] < kDarkBelow) {
        ++dark[bin];
      } else {
        ++bright[bin];
      }
    }
  }
  const double count = static_cast<double>(lightness.size());
  // numpy's mean of single-precision numbers: their sum in single precision, divided in double precision.
  out[0] = Mean(PairwiseSum(lightness.data(), lightness.size()), count);
  // numpy's median: the middle value, or the mean of the two middle ones.
  std::sort(lightness.begin(), lightness.end());
  const size_t middle = lightness.size() / 2;
  out[1] = lightness.size() % 2 ? lightness[middle] : Mean(lightness[middle - 1] + lightness[middle], 2.0);
  out[2] = Mean(static_cast<double>(sum_a), count) - 128.0F;
  out[3] = Mean(static_cast<double>(sum_b), count) - 128.0F;
  for (int channel = 0; channel < 3; ++channel)
    out[4 + channel] = Mean(static_cast<double>(sum_rgb[channel]), count);
  out[7] = Mean(static_cast<double>(black), count);
  out[9] = Mean(static_cast<double>(white), count);
  // Grey is what is left of the pixels without colour: the two shares above, as single precision holds them,
  // taken off the share of all of them in double precision.
  out[8] = static_cast<float>(
      static_cast<double>(plain) / count - static_cast<double>(out[7]) - static_cast<double>(out[9]));
  for (int bin = 0; bin < kHueBins; ++bin) {
    out[10 + bin] = Mean(static_cast<double>(dark[bin]), count);
    out[10 + kHueBins + bin] = Mean(static_cast<double>(bright[bin]), count);
  }
}

constexpr size_t kRunningSums = 8, kLargestBlock = 128;

} // namespace

const std::array<std::string, kColourValues>& ColourNames() {
  static const std::array<std::string, kColourValues> names = [] {
    std::array<std::string, kColourValues> made;
    size_t at = 0;
    for (const char* region : {"chest", "upper"}) {
      for (const char* value :
           {"_L_mean", "_L_median", "_a_mean", "_b_mean", "_R_mean", "_G_mean", "_B_mean", "_black", "_grey", "_white"})
        made[at++] = std::string(region) + value;
      for (const char* shade : {"_dark_hue", "_bright_hue"})
        for (int bin = 0; bin < kHueBins; ++bin)
          made[at++] = std::string(region) + shade + std::to_string(bin * kHueBinWidth);
    }
    made[at] = "chest_inside";
    return made;
  }();
  return names;
}

void RgbToLab8(const uint8_t rgb[3], uint8_t lab[3]) {
  const uint16_t* roots = CubeRootTable().value;
  const int r = kLinear[rgb[0]], g = kLinear[rgb[1]], b = kLinear[rgb[2]];
  const int x = roots[Rounded(r * kToXyz[0] + g * kToXyz[1] + b * kToXyz[2], kMatrixShift)];
  const int y = roots[Rounded(r * kToXyz[3] + g * kToXyz[4] + b * kToXyz[5], kMatrixShift)];
  const int z = roots[Rounded(r * kToXyz[6] + g * kToXyz[7] + b * kToXyz[8], kMatrixShift)];
  // L = 116 f(Y) - 16, scaled from 0..100 to 0..255; a = 500 (f(X) - f(Y)) and b = 200 (f(Y) - f(Z)), plus 128.
  constexpr int kLightnessScale = (116 * 255 + 50) / 100;
  constexpr int kLightnessShift = -((16 * 255 * (1 << kCubeRootShift) + 50) / 100);
  constexpr int kMiddle = 128 * (1 << kCubeRootShift);
  lab[0] = Byte(Rounded(kLightnessScale * y + kLightnessShift, kCubeRootShift));
  lab[1] = Byte(Rounded(500 * (x - y) + kMiddle, kCubeRootShift));
  lab[2] = Byte(Rounded(200 * (y - z) + kMiddle, kCubeRootShift));
}

void RgbToHsv8(const uint8_t rgb[3], uint8_t hsv[3]) {
  const HsvQuotients& table = HsvTable();
  const int r = rgb[0], g = rgb[1], b = rgb[2];
  const int value = std::max({r, g, b});
  const int spread = value - std::min({r, g, b});
  // The hue's sixth of the circle is told by the largest channel: red before green before blue.
  const int sixths = value == r ? g - b : value == g ? b - r + 2 * spread : r - g + 4 * spread;
  int hue = Rounded(sixths * table.hue[spread], kHsvShift);
  if (hue < 0)
    hue += 180;
  hsv[0] = Byte(hue);
  hsv[1] = static_cast<uint8_t>(Rounded(spread * table.saturation[value], kHsvShift));
  hsv[2] = static_cast<uint8_t>(value);
}

float PairwiseSum(const float* a, size_t n) {
  if (n < kRunningSums) {
    float sum = 0.0F;
    for (size_t i = 0; i < n; ++i)
      sum += a[i];
    return sum;
  }
  if (n <= kLargestBlock) {
    std::array<float, kRunningSums> r;
    for (size_t j = 0; j < kRunningSums; ++j)
      r[j] = a[j];
    size_t i = kRunningSums;
    for (; i < n - n % kRunningSums; i += kRunningSums)
      for (size_t j = 0; j < kRunningSums; ++j)
        r[j] += a[i + j];
    float sum = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
    for (; i < n; ++i)
      sum += a[i];
    return sum;
  }
  size_t half = n / 2;
  half -= half % kRunningSums;
  return PairwiseSum(a, half) + PairwiseSum(a + half, n - half);
}

std::array<float, kColourValues> ColourDescriptor(const RgbView& picture, const PictureBox& box) {
  std::array<float, kColourValues> out;
  out.fill(kNaN);
  if (picture.data == nullptr || picture.width < 1 || picture.height < 1)
    return out;
  DescribeRegion(picture, box, kColourChest, out.data());
  DescribeRegion(picture, box, kColourUpper, out.data() + kColourRegionValues);
  out[kColourChestInside] = static_cast<float>(InsideShare(box, picture.width, picture.height, kColourChest));
  return out;
}

} // namespace hm::shifts
