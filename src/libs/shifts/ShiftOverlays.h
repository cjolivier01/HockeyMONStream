#pragma once

#include <string>
#include <vector>

#include "hstream/src/libs/shifts/NumberReader.h"

// What a run drew into its own Program picture that is no player: the brand mark, a scoreboard warped into a
// corner, a generated scoreboard, or both side by side. A band that meets one of them may read the run's own
// digits, so a scan marks such a read. Each rectangle here is an upper bound made from numbers a run's
// launch records, as shares of the picture, so that it holds for the Program picture and for every copy of
// it. docs/shift-detection.md, "Digits the run drew".
//
// The numbers of the brand mark and of the generated scoreboard are stated here and not taken from the
// headers that draw them (draw_display/Watermark.h, Scorebug.cpp): those reach a GPU runtime, which no
// library under src/libs/shifts links. shift_overlays_test alone links it: it draws both and holds every
// command inside these bounds.
namespace hm::shifts {

// A rectangle of the picture: each edge as a share of the picture's width or height, 0 to 1.
struct OverlayRectangle {
  std::string name; // brand | scoreboard | generated-scoreboard | scoreboards
  double left = 0, top = 0, right = 0, bottom = 0;
};

// The brand mark in a Program output of that size: 319 wide and 111 high at the bottom right, a tenth of its
// width from the right edge, smaller where the output is smaller than that.
OverlayRectangle BrandMarkRectangle(double output_width, double output_height);

// What a launch records of its scoreboard.
struct ScoreboardLaunch {
  bool shown = false; // show-scoreboard
  std::string display = "real"; // rink.scoreboard.display: real | generated | both | none
  std::string position = "upper-left"; // rink.scoreboard.position: upper-left | upper-center | upper-right
  double scale = 1; // scoreboard-scale
  // scoreboard-projected-width and -height: pixels of the output, or `%N` for N hundredths of its extent.
  // Empty: an eighth of the extent, which is what the cropper takes then.
  std::string projected_width, projected_height;
  // The bytes of the longer team name and whether a team has an icon, for the generated scoreboard.
  size_t longest_team_name = 24;
  bool team_icon = true;
};

// The scoreboard's rectangles in a Program output of that size: none where no scoreboard is shown; the real
// board's where `display` is real; the generated scoreboard's where it is generated; the two side by side as
// one where it is both. A real board's is the projected size times the scale at the launch's position: the
// cropper shrinks one side of that to the board's own shape and never grows one. A generated scoreboard's
// is the largest its zoom rule allows for the names. Each is a pixel wider on every side than the drawing can
// be. A projected size that is no size gives the whole width or height.
std::vector<OverlayRectangle> ScoreboardRectangles(
    const ScoreboardLaunch& launch,
    double output_width,
    double output_height);

// Whether a band, in pixels of a picture of that size, meets the rectangle.
bool MeetsOverlay(const OverlayRectangle& rectangle, const PixelRect& band, int picture_width, int picture_height);

} // namespace hm::shifts
