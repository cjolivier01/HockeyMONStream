#include "hstream/src/libs/shifts/ShiftOverlays.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"

namespace hm::shifts {
namespace {

// The brand mark, as draw_display/Watermark.h draws it at scale 1.
constexpr double kBrandWidth = 319.0, kBrandHeight = 111.0, kBrandRightMargin = kBrandWidth / 10.0;

// The generated scoreboard, as draw_display/Scorebug.cpp lays it out: its width without names beyond four
// characters, what a longer name and an icon add, its height with every penalty row, and its zoom rule.
constexpr double kBugWidth = 354.0, kBugHeight = 145.0;
constexpr double kBugNameCell = 14.0, kBugIconWidth = 28.0;
constexpr size_t kBugNameCells = 4;
constexpr double kBugSmallestZoom = 0.74, kBugZoomWidth = 1920.0, kBugZoomHeight = 1080.0;
constexpr double kBugMarginZoom = 14.0, kBugMarginShare = 0.02;

// The cropper's share of the output for a real board whose launch states no projected size.
constexpr double kDefaultBoardShare = 1.0 / 8;
// Every rectangle is this many output pixels wider on each side than the drawing can be.
constexpr double kPad = 1.0;

// A projected size as the cropper reads it: pixels, or `%N` of the extent. The whole extent for what is no
// size, which is the largest a board can be.
double Projected(const std::string& text, double extent) {
  if (text.empty())
    return extent * kDefaultBoardShare;
  const bool percent = text[0] == '%';
  const char* start = text.c_str() + (percent ? 1 : 0);
  char* end = nullptr;
  const double parsed = std::strtod(start, &end);
  if (end == start || *end != '\0' || !(parsed > 0) || !std::isfinite(parsed))
    return extent;
  return std::min(extent, percent ? parsed / 100.0 * extent : parsed);
}

// A rectangle of `width` by `height` output pixels at the top of the output, placed as `position` says.
OverlayRectangle AtTop(
    const std::string& name,
    scoreboard::Position position,
    double width,
    double height,
    double output_width,
    double output_height) {
  width = std::min(width, output_width);
  height = std::min(height, output_height);
  double left = 0;
  if (position == scoreboard::Position::kUpperRight)
    left = output_width - width;
  else if (position == scoreboard::Position::kUpperCenter)
    left = (output_width - width) / 2;
  OverlayRectangle rectangle;
  rectangle.name = name;
  rectangle.left = std::max(0.0, (left - kPad) / output_width);
  rectangle.right = std::min(1.0, (left + width + kPad) / output_width);
  rectangle.top = 0;
  rectangle.bottom = std::min(1.0, (height + kPad) / output_height);
  return rectangle;
}

} // namespace

OverlayRectangle BrandMarkRectangle(double output_width, double output_height) {
  OverlayRectangle rectangle;
  rectangle.name = "brand";
  if (!(output_width > 0) || !(output_height > 0))
    return rectangle;
  const double scale = std::min({1.0, output_width / (kBrandWidth + kBrandRightMargin), output_height / kBrandHeight});
  const double left = output_width - (kBrandWidth + kBrandRightMargin) * scale;
  rectangle.left = std::max(0.0, (left - kPad) / output_width);
  rectangle.right = std::min(1.0, (left + kBrandWidth * scale + kPad) / output_width);
  rectangle.top = std::max(0.0, (output_height - kBrandHeight * scale - kPad) / output_height);
  rectangle.bottom = 1.0;
  return rectangle;
}

std::vector<OverlayRectangle> ScoreboardRectangles(
    const ScoreboardLaunch& launch,
    double output_width,
    double output_height) {
  std::vector<OverlayRectangle> rectangles;
  if (!launch.shown || launch.display == "none" || !(output_width > 0) || !(output_height > 0))
    return rectangles;
  // A position the launch states and nobody knows is read as the widest: the whole top.
  const auto position = scoreboard::ParsePosition(launch.position);
  const double scale = launch.scale > 0 && std::isfinite(launch.scale) ? launch.scale : 1.0;
  const bool real = launch.display != "generated", generated = launch.display != "real";

  const double board_width = scale * Projected(launch.projected_width, output_width);
  const double board_height = scale * Projected(launch.projected_height, output_height);

  // The generated scoreboard at its largest: the zoom rule's upper limit, the widest plate the names allow.
  const double zoom =
      std::max(kBugSmallestZoom, std::min(output_width / kBugZoomWidth, output_height / kBugZoomHeight)) * scale;
  const double margin = std::min(kBugMarginZoom * zoom, kBugMarginShare * std::min(output_width, output_height));
  const double names =
      static_cast<double>(launch.longest_team_name > kBugNameCells ? launch.longest_team_name - kBugNameCells : 0);
  const double bug_width = zoom * (kBugWidth + names * kBugNameCell + (launch.team_icon ? kBugIconWidth : 0.0));
  const double bug_height = zoom * kBugHeight;

  double width = 0, height = 0;
  std::string name;
  if (real && generated) {
    // Side by side with a gap of the margin, rounded to a whole pixel and at least one, both at the top edge.
    name = "scoreboards";
    width = board_width + std::max(1.0, margin + 0.5) + std::max(2.0, bug_width);
    height = std::max(board_height, bug_height);
  } else if (real) {
    name = "scoreboard";
    width = board_width;
    height = board_height;
  } else {
    // Alone it stands a margin in from the picture's edges.
    name = "generated-scoreboard";
    width = bug_width + margin;
    height = bug_height + margin;
  }
  if (!position) {
    OverlayRectangle whole;
    whole.name = name;
    whole.right = 1.0;
    whole.bottom = std::min(1.0, (std::min(height, output_height) + kPad) / output_height);
    rectangles.push_back(whole);
    return rectangles;
  }
  if (!real && *position == scoreboard::Position::kUpperCenter)
    width = bug_width; // the generated scoreboard alone, centred: the margin plays no part across
  rectangles.push_back(AtTop(name, *position, width, height, output_width, output_height));
  return rectangles;
}

bool MeetsOverlay(const OverlayRectangle& rectangle, const PixelRect& band, int picture_width, int picture_height) {
  return band.left < rectangle.right * picture_width && band.right > rectangle.left * picture_width &&
      band.top < rectangle.bottom * picture_height && band.bottom > rectangle.top * picture_height;
}

} // namespace hm::shifts
