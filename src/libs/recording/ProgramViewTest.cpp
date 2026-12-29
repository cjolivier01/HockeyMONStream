// The three routes of the Program mapping on views of the test's own, each answer worked out by hand:
// a quarter turn left of the canvas's middle, a turn of thirty degrees the other way right of it,
// which edge turns a box near the middle, no turn at the middle, the whole edge angle at an edge, a
// view nobody filled in, and a view without a size.
#include "hstream/src/libs/recording/ProgramView.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {
using hm::recording::Fraction;
using hm::recording::ProgramFraction;
using hm::recording::ProgramRoute;
using hm::recording::ProgramView;

int failures = 0;
void Is(const Fraction& got, double x, double y, const std::string& what) {
  if (std::abs(got.x - x) < 1e-12 && std::abs(got.y - y) < 1e-12)
    return;
  std::cerr.precision(17);
  std::cerr << what << ": got (" << got.x << ", " << got.y << "), wanted (" << x << ", " << y << ")\n";
  ++failures;
}
} // namespace

int main() {
  // A camera box left of the middle of a canvas of 1000 by 400: its centre (250, 160) lies halfway
  // between the left edge and the middle, so it is turned by half the left edge's 180 degrees. The
  // right edge's angle has no say there.
  const ProgramView left{1000, 400, 150, 100, 200, 120, 180, 77};
  // A quarter turn takes the point 10 right of the centre to 10 below it, and the point 30 below the
  // centre to 30 left of it.
  Is(ProgramFraction(left, ProgramRoute::kProgram, 260, 160), (250.0 - 150) / 200, (170.0 - 100) / 120, "right of it");
  Is(ProgramFraction(left, ProgramRoute::kProgram, 250, 190), (220.0 - 150) / 200, (160.0 - 100) / 120, "below it");
  Is(ProgramFraction(left, ProgramRoute::kProgram, 250, 160), 0.5, 0.5, "the centre stays the centre");
  // The whole turned canvas: the same turn, measured against the canvas and not the box.
  Is(ProgramFraction(left, ProgramRoute::kProgramFull, 260, 160), 250.0 / 1000, 170.0 / 400, "the turned canvas");
  Is(ProgramFraction(left, ProgramRoute::kProgramFull, 250, 190),
     220.0 / 1000,
     160.0 / 400,
     "the turned canvas, below");
  // The stitched picture is the canvas: no camera, no turn.
  Is(ProgramFraction(left, ProgramRoute::kStitched, 260, 160), 0.26, 0.4, "the stitched picture");
  Is(ProgramFraction(left, ProgramRoute::kStitched, 1000, 400), 1, 1, "the stitched picture's far corner");

  // A box right of the middle: its centre (750, 190) lies halfway to the right edge, and the turn is
  // half the right edge's 60 degrees the other way round. The point 20 right of the centre goes to
  // 20 cos 30 right of it and 20 sin 30 above it.
  const ProgramView right{1000, 400, 650, 40, 200, 300, 11, 60};
  const double across = 10 * std::sqrt(3.0);
  Is(ProgramFraction(right, ProgramRoute::kProgram, 770, 190),
     (100 + across) / 200,
     (180.0 - 40) / 300,
     "right of the middle");
  Is(ProgramFraction(right, ProgramRoute::kProgramFull, 770, 190),
     (750 + across) / 1000,
     180.0 / 400,
     "right of the middle, the turned canvas");
  // And the point 20 below the centre goes to 20 sin 30 right of it and 20 cos 30 below it.
  Is(ProgramFraction(right, ProgramRoute::kProgram, 750, 210),
     (100 + 10.0) / 200,
     (150 + across) / 300,
     "right of the middle, below");

  // The side of the middle decides whose edge turns the box, the middle of the canvas and nothing
  // else: a centre at four tenths of the width takes a fifth of the left edge's 90 degrees, and one
  // at six tenths a fifth of the right edge's 45, the other way round.
  const ProgramView nearly_left{1000, 400, 300, 100, 200, 120, 90, 45};
  const double eighteen = 18 * M_PI / 180, nine = 9 * M_PI / 180;
  Is(ProgramFraction(nearly_left, ProgramRoute::kProgram, 410, 160),
     (100 + 10 * std::cos(eighteen)) / 200,
     (60 + 10 * std::sin(eighteen)) / 120,
     "a little left of the middle");
  const ProgramView nearly_right{1000, 400, 500, 100, 200, 120, 90, 45};
  Is(ProgramFraction(nearly_right, ProgramRoute::kProgram, 610, 160),
     (100 + 10 * std::cos(nine)) / 200,
     (60 - 10 * std::sin(nine)) / 120,
     "a little right of the middle");

  // A box whose centre is the canvas's middle is not turned, whatever the edges say.
  const ProgramView middle{1000, 400, 400, 100, 200, 120, 45, 45};
  Is(ProgramFraction(middle, ProgramRoute::kProgram, 450, 130), 0.25, 0.25, "at the middle");

  // A box centred on the left edge turns by the whole of that edge's angle, and one centred on the
  // right edge by the whole of the right edge's, the other way round.
  const ProgramView at_left{1000, 400, -100, 100, 200, 120, 90, 3};
  Is(ProgramFraction(at_left, ProgramRoute::kProgram, 10, 160),
     (0.0 + 100) / 200,
     (170.0 - 100) / 120,
     "at the left edge");
  const ProgramView at_right{1000, 400, 900, 100, 200, 120, 3, 90};
  Is(ProgramFraction(at_right, ProgramRoute::kProgram, 1010, 160),
     (1000.0 - 900) / 200,
     (150.0 - 100) / 120,
     "at the right edge");

  // A view and a place that nobody filled in are zeros.
  const ProgramView unset;
  const Fraction origin;
  if (unset.canvas_width != 0 || unset.canvas_height != 0 || unset.left != 0 || unset.top != 0 || unset.width != 0 ||
      unset.height != 0 || unset.edge_left != 0 || unset.edge_right != 0 || origin.x != 0 || origin.y != 0) {
    std::cerr << "A view or a place that nobody filled in is not zeros\n";
    ++failures;
  }
  // A view without a size has no answer, and says so with a number that is not finite.
  const Fraction nowhere = ProgramFraction(ProgramView{}, ProgramRoute::kProgram, 5, 5);
  const Fraction no_canvas = ProgramFraction(ProgramView{}, ProgramRoute::kStitched, 5, 5);
  if (std::isfinite(nowhere.x) || std::isfinite(nowhere.y) || std::isfinite(no_canvas.x) ||
      std::isfinite(no_canvas.y)) {
    std::cerr << "A view without a size gave a finite place\n";
    ++failures;
  }
  if (failures != 0)
    return 1;
  std::cout << "Program mapping checks passed\n";
  return 0;
}
