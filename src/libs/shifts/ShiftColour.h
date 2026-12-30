#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hstream/src/libs/shifts/NumberReader.h"

// The colour of a sweater as 69 numbers: what a solver tells two teams apart by. It is a port of the
// descriptor the measured scanner computed with numpy and OpenCV, and is held to that program's results
// bit for bit: a solver's team model is fitted on these numbers inside each game, so another descriptor is
// another solver. docs/shift-detection.md, "The colour of a sweater".
namespace hm::shifts {

inline constexpr size_t kColourValues = 69;
// The numbers of one region of the box, and where the last number, the chest's share inside the picture,
// stands.
inline constexpr size_t kColourRegionValues = 34;
inline constexpr size_t kColourChestInside = 68;

// Two regions of the box, as fractions of it: the chest, then the upper body.
inline constexpr BandFractions kColourChest{0.32, 0.68, 0.20, 0.45};
inline constexpr BandFractions kColourUpper{0.10, 0.90, 0.10, 0.55};

// The names of the 69 numbers, in their order: for each region its name and then `_L_mean`, `_L_median`,
// `_a_mean`, `_b_mean`, `_R_mean`, `_G_mean`, `_B_mean`, `_black`, `_grey`, `_white`, `_dark_hue0` to
// `_dark_hue165` and `_bright_hue0` to `_bright_hue165` in steps of 15; last `chest_inside`.
const std::array<std::string, kColourValues>& ColourNames();

// One pixel as OpenCV's eight-bit conversions give it: CIELAB with L scaled to 0 to 255 and a and b moved
// up by 128, and HSV with the hue in 0 to 179. Equal to cv2.cvtColor's COLOR_RGB2LAB and COLOR_RGB2HSV of
// OpenCV 4.14 on every one of the 16,777,216 colours; shift_colour_test holds a hash of them all.
void RgbToLab8(const uint8_t rgb[3], uint8_t lab[3]);
void RgbToHsv8(const uint8_t rgb[3], uint8_t hsv[3]);

// The descriptor of a box, which is given in pixels of the picture and may reach outside it. For each
// region, from its pixels inside the picture (every pixel of a region up to 64 on a side, a regular grid of
// a larger one): the mean and the median of L (0 to 100), the means of a and b (-128 to 127) and of red,
// green and blue (0 to 255); then shares of the pixels that add up to 1: black, grey and white (saturation
// under 60; value under 90, up to 150, above), and the coloured pixels in twelve bins of hue, dark (value
// under 140) and bright. A region with fewer than two columns or rows in the picture gives NaN for its 34
// numbers. The last number is the share of the chest region that lies inside the picture.
std::array<float, kColourValues> ColourDescriptor(const RgbView& picture, const PictureBox& box);

// numpy's sum of single-precision numbers: fewer than eight one after the other, up to 128 in eight running
// sums that are added in pairs, more by halves of which the first is a multiple of eight. The mean of L is
// taken with it, and its last bit depends on the order.
float PairwiseSum(const float* values, size_t count);

} // namespace hm::shifts
