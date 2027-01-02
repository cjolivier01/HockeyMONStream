// Where a tracked box lies in the Program picture, how much of it the picture shows and how fast it moves,
// held to what the scanner that was measured computed for made-up boxes (testdata/shift_scan_cases.inc), and
// to the mapping Highlights uses.
// The share cases (Shares) and the turned cases (Turned) hold the library's -ffp-contract=off: on each of them
// a product fused into the sum after it gives another share or another place.
#include "hstream/src/libs/shifts/ShiftLooks.h"

#include <cmath>
#include <iostream>
#include <string>

#include "hstream/src/libs/recording/ProgramView.h"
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

CanvasBox Box(const double values[4]) {
  return {values[0], values[1], values[2], values[3]};
}

constexpr BandFractions kBand{0.20, 0.80, 0.17, 0.42};

// Whether a turned box is the shared mapping's centre less half the box's size, each operation by itself.
bool TurnedAsTheSharedMapping(
    const PictureBox& mapped,
    const hm::recording::Fraction& centre,
    int picture_width,
    int picture_height) {
  return mapped.left == centre.x * picture_width - mapped.width / 2 &&
      mapped.top == centre.y * picture_height - mapped.height / 2;
}

void Mapping() {
  size_t turned = 0, straight = 0;
  for (size_t i = 0; i < std::size(kMapCases); ++i) {
    const MapCase& c = kMapCases[i];
    const std::string row = "map case " + std::to_string(i);
    const CanvasBox box = Box(c.box), camera = Box(c.camera);
    const double angle = ProgramAngleDeg(camera, c.canvas_width, c.edge_left, c.edge_right);
    Check(BitsOf(angle) == c.angle, row + ": the angle");
    // The canvas's height plays no part in the Program picture's mapping.
    const PictureBox mapped = MapToPicture(
        box, camera, c.picture_width, c.picture_height, angle, c.canvas_width, 4503.0, c.edge_left, c.edge_right);
    const double got[4] = {mapped.left, mapped.top, mapped.width, mapped.height};
    const float shares[3] = {
        static_cast<float>(InsideShare(mapped, c.picture_width, c.picture_height, kWholeBox)),
        static_cast<float>(InsideShare(mapped, c.picture_width, c.picture_height, kTorso)),
        static_cast<float>(InsideShare(mapped, c.picture_width, c.picture_height, kBand))};
    const uint32_t wanted_shares[3] = {c.inside_box, c.inside_torso, c.inside_band};
    if (angle == 0.0) {
      ++straight;
      for (int side = 0; side < 4; ++side)
        Check(BitsOf(got[side]) == c.mapped[side], row + ": side " + std::to_string(side) + " to the bit");
      for (int share = 0; share < 3; ++share)
        Check(BitsOf(shares[share]) == wanted_shares[share], row + ": share " + std::to_string(share) + " to the bit");
    } else {
      // A turned picture: the measured scanner and the shared mapping round differently, and agree closely.
      ++turned;
      for (int side = 0; side < 4; ++side)
        Check(
            std::fabs(got[side] - DoubleOf(c.mapped[side])) < 1e-8,
            row + ": side " + std::to_string(side) + " of a turned picture");
      for (int share = 0; share < 3; ++share)
        Check(
            std::fabs(shares[share] - SingleOf(wanted_shares[share])) < 1e-6F,
            row + ": share " + std::to_string(share) + " of a turned picture");
    }
    // The mapped box's centre is where the mapping Highlights uses puts the box's centre.
    hm::recording::ProgramView view;
    view.canvas_width = c.canvas_width;
    view.canvas_height = 4503.0;
    view.left = camera.left;
    view.top = camera.top;
    view.width = camera.width;
    view.height = camera.height;
    view.edge_left = c.edge_left;
    view.edge_right = c.edge_right;
    const hm::recording::Fraction centre = hm::recording::ProgramFraction(
        view, hm::recording::ProgramRoute::kProgram, box.left + box.width / 2, box.top + box.height / 2);
    Check(
        std::fabs(centre.x * c.picture_width - (mapped.left + mapped.width / 2)) < 1e-8 &&
            std::fabs(centre.y * c.picture_height - (mapped.top + mapped.height / 2)) < 1e-8,
        row + ": the centre is the shared mapping's");
    // And a turned box is that centre less half the box's size, to the bit: each product and each sum by
    // itself. This test is compiled without fused multiply-adds, so the numbers here are the plain ones.
    if (angle != 0.0)
      Check(TurnedAsTheSharedMapping(mapped, centre, c.picture_width, c.picture_height), row + ": to the bit");
  }
  Check(straight >= 8 && turned >= 4, "the table has pictures that are turned and pictures that are not");

  // A camera left of the canvas's middle turns by the left edge's angle, scaled by how far left it lies.
  Check(ProgramAngleDeg({0, 0, 200, 100}, 1000, 2.0, -3.0) == 2.0 * (1 - 100.0 / 500.0), "left of the middle");
  Check(ProgramAngleDeg({700, 0, 200, 100}, 1000, 2.0, -3.0) == -3.0 * ((500.0 - 800.0) / 500.0), "right of it");
  Check(ProgramAngleDeg({400, 0, 200, 100}, 1000, 2.0, -3.0) == 0.0, "at the middle the right edge's rule gives none");
  const double none = ProgramAngleDeg({700, 0, 200, 100}, 1000, 2.0, 0.0);
  Check(none == 0.0 && !std::signbit(none), "no angle is a plain zero, not a negative one");

  // The whole box by hand: a box half over the left edge.
  Check(InsideShare({-50, 10, 100, 40}, 200, 100, kWholeBox) == 0.5, "half inside");
  Check(InsideShare({10, 10, 100, 40}, 200, 100, kWholeBox) == 1.0, "inside");
  Check(InsideShare({300, 10, 100, 40}, 200, 100, kWholeBox) == 0.0, "outside");
  Check(InsideShare({150, 80, 100, 40}, 200, 100, kWholeBox) == 0.25, "a quarter inside at the corner");
  Check(InsideShare({10, 10, 0, 40}, 200, 100, kWholeBox) == 0.0, "a box without a width has no share");
  Check(InsideShare({10, 10, 100, 40}, 200, 100, {0.5, 0.5, 0, 1}) == 0.0, "nor has a part without one");
  Check(InsideShare({-50, 0, 100, 100}, 200, 100, {0.5, 1.0, 0, 1}) == 1.0, "a part that is inside");
  Check(InsideShare({10, 10, 0.5, 1}, 200, 100, kWholeBox) == 1.0, "a box of half a square pixel has its share");
}

// The turned boxes the script looked for: each is the shared mapping's to the bit, which a fused product in
// the library's turning does not give.
void Turned() {
  for (size_t i = 0; i < std::size(kTurnedCases); ++i) {
    const TurnedCase& c = kTurnedCases[i];
    const std::string row = "turned case " + std::to_string(i);
    const CanvasBox box = Box(c.box), camera = Box(c.camera);
    const double angle = ProgramAngleDeg(camera, c.canvas_width, c.edge_left, c.edge_right);
    Check(angle != 0.0, row + ": the picture is turned");
    const PictureBox mapped = MapToPicture(
        box, camera, c.picture_width, c.picture_height, angle, c.canvas_width, 4503.0, c.edge_left, c.edge_right);
    hm::recording::ProgramView view;
    view.canvas_width = c.canvas_width;
    view.canvas_height = 4503.0;
    view.left = camera.left;
    view.top = camera.top;
    view.width = camera.width;
    view.height = camera.height;
    view.edge_left = c.edge_left;
    view.edge_right = c.edge_right;
    const hm::recording::Fraction centre = hm::recording::ProgramFraction(
        view, hm::recording::ProgramRoute::kProgram, box.left + box.width / 2, box.top + box.height / 2);
    Check(
        TurnedAsTheSharedMapping(mapped, centre, c.picture_width, c.picture_height),
        row + ": the shared mapping's centre less half the box's size, to the bit");
  }
  Check(std::size(kTurnedCases) >= 4, "the table has turned boxes that were looked for");
}

// The shares the script looked for: the measured scanner's doubles, which a fused product does not give.
void Shares() {
  size_t torso = 0, band = 0;
  for (size_t i = 0; i < std::size(kShareCases); ++i) {
    const ShareCase& c = kShareCases[i];
    const PictureBox box{c.box[0], c.box[1], c.box[2], c.box[3]};
    const BandFractions part{c.part[0], c.part[1], c.part[2], c.part[3]};
    const double share = InsideShare(box, c.picture_width, c.picture_height, part);
    Check(BitsOf(share) == c.share, "share case " + std::to_string(i) + ": the share to the bit");
    Check(share > 0.0 && share < 1.0, "share case " + std::to_string(i) + ": the box lies over an edge");
    torso += part.x0 == kTorso.x0 && part.x1 == kTorso.x1 && part.y0 == kTorso.y0 && part.y1 == kTorso.y1;
    band += part.x0 == kBand.x0 && part.x1 == kBand.x1 && part.y0 == kBand.y0 && part.y1 == kBand.y1;
  }
  Check(torso >= 3 && band >= 3 && torso + band == std::size(kShareCases), "the table has shares of both parts");
}

void Velocity() {
  size_t none = 0;
  for (size_t i = 0; i < std::size(kVelocityCases); ++i) {
    const VelocityCase& c = kVelocityCases[i];
    const std::string row = "velocity case " + std::to_string(i);
    const LookVelocity velocity = VelocityBetween(Box(c.earlier), c.earlier_ns, Box(c.later), c.later_ns, Box(c.box));
    Check(BitsOf(velocity.x) == c.x && BitsOf(velocity.y) == c.y, row + ": the velocity to the bit");
    Check(BitsOf(velocity.dt) == c.dt, row + ": the time between");
    Check(BitsOf(velocity.speed_heights) == c.speed, row + ": the speed in heights");
    none += velocity.dt == 0;
  }
  Check(none == 2, "the table has a look whose two boxes are one sample, and one whose later box is earlier");

  Check(VelocityReach(16683333) == 15, "a quarter of a second is 15 samples at 59.94 frames a second");
  Check(VelocityReach(16666667) == 15, "and at 60");
  Check(VelocityReach(33366667) == 7, "7 at 29.97");
  Check(VelocityReach(40000000) == 6, "6 at 25");
  Check(VelocityReach(20000000) == 13, "half a sample goes up: 12.5 is 13 at 50");
  Check(VelocityReach(1000000000) == 1, "never fewer than one");
  Check(VelocityReach(0) == 1 && VelocityReach(-5) == 1, "a period that is none");
  Check(VelocityReach(1) == 250'000'000, "a period of a nanosecond is one");
}

} // namespace

int main() {
  Mapping();
  Turned();
  Shares();
  Velocity();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_looks_test: every check passed\n";
  return 0;
}
