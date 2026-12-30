#pragma once

#include <cmath>

// Where a point of a run's stitched canvas lies in one of the run's pictures.
namespace hm::recording {

// What one sample of a run recorded of its Program camera. Every length is in pixels of the stitched
// canvas, which is what the run's tracked boxes are in too.
struct ProgramView {
  // The stitched canvas (the `geometries` row of the sample's frame).
  double canvas_width = 0, canvas_height = 0;
  // The Program camera's box on it (the sample's `cameras` row of role `program`).
  double left = 0, top = 0, width = 0, height = 0;
  // The rotation at the canvas's left and at its right edge, in degrees (the sample's `replay_frames` row).
  double edge_left = 0, edge_right = 0;
};

// A place in a picture: 0 at its left or top edge, 1 at its right or bottom edge. A point the picture
// does not show lies outside 0 to 1.
struct Fraction {
  double x = 0, y = 0;
};

// Which picture of the run.
enum class ProgramRoute {
  // The stitched archive: the whole canvas, as it is.
  kStitched,
  // A Program picture that is the whole canvas, turned: what a run launched without the Program crop shows.
  kProgramFull,
  // The Program picture: the camera's box, turned about its centre.
  kProgram,
};

// The place of the canvas point (x, y) in that picture. The Program picture is the canvas turned
// about the centre of the camera's box and then cut to that box. The angle is the edge's rotation
// scaled by how far the centre of the box lies from the middle of the canvas: the left edge's where
// the centre lies left of the middle, and the right edge's, with the other sign, where it does not.
// The stitched route reads the canvas's size alone. A view without a size gives a fraction that is
// not finite, which is the caller's to look for.
inline Fraction ProgramFraction(const ProgramView& view, ProgramRoute route, double x, double y) {
  const double width = view.canvas_width, height = view.canvas_height;
  const double left = view.left, top = view.top, cw = view.width, ch = view.height;
  const double edge_left = view.edge_left, edge_right = view.edge_right;
  if (route == ProgramRoute::kStitched)
    return {x / width, y / height};
  const double cx = left + cw / 2, cy = top + ch / 2;
  const double angle =
      (cx < width / 2 ? edge_left * (1 - cx / (width / 2)) : edge_right * ((width / 2 - cx) / (width / 2))) * M_PI /
      180;
  const double rx = cx + (x - cx) * std::cos(angle) - (y - cy) * std::sin(angle);
  const double ry = cy + (x - cx) * std::sin(angle) + (y - cy) * std::cos(angle);
  if (route == ProgramRoute::kProgramFull)
    return {rx / width, ry / height};
  return {(rx - left) / cw, (ry - top) / ch};
}

} // namespace hm::recording
