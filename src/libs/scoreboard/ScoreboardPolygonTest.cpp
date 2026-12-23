// The text the scoreboard's corners travel as, read for the cropper and the stitcher alike.
#include "hstream/src/libs/scoreboard/ScoreboardPolygon.h"

#include <iostream>

namespace {
bool Check(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}
} // namespace

int main() {
  using hm::scoreboard::IsDisabledPolygon;
  using hm::scoreboard::ParsePolygon;
  using hm::scoreboard::Polygon;
  bool ok = true;

  // Eight numbers, x then y for each corner in the order they are written.
  const auto corners = ParsePolygon("100,101,300.25,102,12345.678,200,-4,2e2");
  ok &= Check(
      corners && *corners == Polygon{{{100.0f, 101.0f}, {300.25f, 102.0f}, {12345.678f, 200.0f}, {-4.0f, 200.0f}}},
      "Eight numbers did not read as four corners in order");
  // What the stitched-output epoch writes: doubles at full precision.
  const auto precise = ParsePolygon("1.5,2.25,3,4,5,6,7.0999999999999996,8");
  ok &= Check(precise && (*precise)[0][0] == 1.5f && (*precise)[3][0] == 7.1f, "A full-precision number was not read");
  // A number may be followed by white space, as strtof leaves it, and led by it.
  ok &= Check(ParsePolygon(" 1, 2 ,3\t,4,5,6,7,8\n").has_value(), "White space around a number was refused");

  // No polygon: too few or too many numbers, a number that is missing, only white space, not
  // finite, out of a float's range at either end, or followed by anything else.
  for (const char* text :
       {"",
        "1,2,3",
        "1,2,3,4,5,6,7",
        "1,2,3,4,5,6,7,8,9",
        "1,2,3,4,5,6,7,8,",
        ",1,2,3,4,5,6,7",
        "1,2,3,4,,6,7,8",
        "1, ,3,4,5,6,7,8",
        "1,2,3,4,5,6,7,1e-99",
        "1,2,3,4,5,6,7,nan",
        "1,2,3,4,5,6,inf,8",
        "1,2,3,4,5,6,7,8x",
        "1,2,3,4,5,6,7,1e99",
        "1;2;3;4;5;6;7;8",
        "a,b,c,d,e,f,g,h"}) {
    if (ParsePolygon(text)) {
      std::cerr << "FAIL: read a polygon from \"" << text << "\"\n";
      ok = false;
    }
  }

  // Eight zeros switch the scoreboard off. Anything else is corners.
  const auto off = ParsePolygon("0,0,0,0,0,0,0,0");
  const auto negative_zero = ParsePolygon("0,-0,0,0,0.0,0,0,0");
  ok &= Check(
      off && IsDisabledPolygon(*off) && negative_zero && IsDisabledPolygon(*negative_zero) && corners &&
          !IsDisabledPolygon(*corners) && !IsDisabledPolygon(*ParsePolygon("0,0,0,0,0,0,0,1")),
      "Only eight zeros switch the scoreboard off");

  if (ok)
    std::cout << "scoreboard polygon: ok\n";
  return ok ? 0 : 1;
}
