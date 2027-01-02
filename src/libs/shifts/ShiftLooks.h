#pragma once

#include <cstdint>
#include <vector>

#include "hstream/src/libs/shifts/NumberReader.h"

// What a scan knows of a look before it decodes a picture: where a tracked box of the run's stitched canvas
// lies in the Program picture, how much of it the picture shows, and how fast the body moves. Every number
// here is computed as the scanner that was measured computed it, operation for operation, so that the same
// run gives the same boxes, shares and speeds, with one exception: the place of a box in a picture that is
// turned. Its centre is the one the shared mapping gives (`recording::ProgramFraction`, below), in that
// mapping's order of operations, which is not the measured scanner's: shift_looks_test holds the sides of
// such a box to the measured scanner's within 1e-8 of a pixel and its shares within 1e-6.
// docs/shift-detection.md, "What it takes of a run".
namespace hm::shifts {

// A tracked box or a camera's box on the stitched canvas, in its pixels.
struct CanvasBox {
  double left = 0, top = 0, width = 0, height = 0;
};

// The Program picture's rotation, in degrees, for a camera box: the rotation at the canvas's left edge scaled
// by how far the box's centre lies left of the canvas's middle, or the right edge's, with the other sign,
// where the centre does not lie left of it. `recording::ProgramFraction` turns by the same angle.
double ProgramAngleDeg(const CanvasBox& camera, double canvas_width, double edge_left, double edge_right);

// A canvas box in pixels of a Program picture of `picture_width` by `picture_height`, which shows the
// camera's box. Without a rotation it is the box moved and scaled. With one, the box's centre is turned
// about the camera's centre as `recording::ProgramFraction` turns a point, and the box keeps its size and
// stands upright: people stand upright in the turned picture. The camera's box has a width and a height
// above zero; the caller looks.
PictureBox MapToPicture(
    const CanvasBox& box,
    const CanvasBox& camera,
    int picture_width,
    int picture_height,
    double angle_deg,
    double canvas_width,
    double canvas_height,
    double edge_left,
    double edge_right);

// The share of a part of a box that lies inside a picture of that size, from 0 to 1. The part is given as
// fractions of the box; {0, 1, 0, 1} is the whole box. 0 for a part without an area.
double InsideShare(const PictureBox& box, int picture_width, int picture_height, const BandFractions& part);
inline constexpr BandFractions kWholeBox{0.0, 1.0, 0.0, 1.0};
// The torso of a box: from 15 to 85 hundredths of its width and from 15 to 50 of its height. A look lies in
// the picture where at least half of its torso does, and the gate's tenth number is the torso's share
// inside. It is part of what those two mean, whatever bands a scan reads.
inline constexpr BandFractions kTorso{0.15, 0.85, 0.15, 0.50};

// A body's velocity from two of its boxes: the centre's x and the feet's y, in canvas pixels a second, over
// the time between the two samples, which are given in nanoseconds of the run's clock. Without a time
// between them there is none: `dt` is 0 and the two speeds are NaN.
struct LookVelocity {
  float x = 0, y = 0; // NaN without a velocity
  float dt = 0; // seconds between the two boxes
  float speed_heights = 0; // the speed in heights of `box` a second; NaN without a velocity
};
LookVelocity VelocityBetween(
    const CanvasBox& earlier,
    int64_t earlier_ns,
    const CanvasBox& later,
    int64_t later_ns,
    const CanvasBox& box);

// How many samples either side of an instant the two boxes of a velocity may lie: the whole number of frame
// periods nearest a quarter of a second, at least one. 15 at 59.94 frames a second.
int64_t VelocityReach(int64_t frame_period_ns);

} // namespace hm::shifts
