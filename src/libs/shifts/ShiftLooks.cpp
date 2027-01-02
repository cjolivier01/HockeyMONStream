#include "hstream/src/libs/shifts/ShiftLooks.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "hstream/src/libs/recording/ProgramView.h"

namespace hm::shifts {
namespace {
constexpr int64_t kVelocityReachNs = 250'000'000; // a quarter of a second either side
constexpr float kNoSpeed = std::numeric_limits<float>::quiet_NaN();
} // namespace

double ProgramAngleDeg(const CanvasBox& camera, double canvas_width, double edge_left, double edge_right) {
  const double centre = camera.left + camera.width / 2;
  const double half = canvas_width / 2;
  // Adding zero turns a negative zero into zero, as the measured scanner stored it.
  return (centre < half ? edge_left * (1 - centre / half) : edge_right * ((half - centre) / half)) + 0.0;
}

PictureBox MapToPicture(
    const CanvasBox& box,
    const CanvasBox& camera,
    int picture_width,
    int picture_height,
    double angle_deg,
    double canvas_width,
    double canvas_height,
    double edge_left,
    double edge_right) {
  const double scale_x = picture_width / camera.width, scale_y = picture_height / camera.height;
  PictureBox mapped;
  mapped.width = box.width * scale_x;
  mapped.height = box.height * scale_y;
  if (angle_deg == 0.0) {
    mapped.left = (box.left - camera.left) * scale_x;
    mapped.top = (box.top - camera.top) * scale_y;
    return mapped;
  }
  recording::ProgramView view;
  view.canvas_width = canvas_width;
  view.canvas_height = canvas_height;
  view.left = camera.left;
  view.top = camera.top;
  view.width = camera.width;
  view.height = camera.height;
  view.edge_left = edge_left;
  view.edge_right = edge_right;
  const recording::Fraction centre = recording::ProgramFraction(
      view, recording::ProgramRoute::kProgram, box.left + box.width / 2, box.top + box.height / 2);
  mapped.left = centre.x * picture_width - mapped.width / 2;
  mapped.top = centre.y * picture_height - mapped.height / 2;
  return mapped;
}

double InsideShare(const PictureBox& box, int picture_width, int picture_height, const BandFractions& part) {
  const double left = box.left + part.x0 * box.width, right = box.left + part.x1 * box.width;
  const double top = box.top + part.y0 * box.height, bottom = box.top + part.y1 * box.height;
  const double inside_width = std::max(0.0, std::min(right, static_cast<double>(picture_width)) - std::max(left, 0.0));
  const double inside_height =
      std::max(0.0, std::min(bottom, static_cast<double>(picture_height)) - std::max(top, 0.0));
  const double area = (right - left) * (bottom - top);
  return area > 0 ? inside_width * inside_height / area : 0.0;
}

LookVelocity VelocityBetween(
    const CanvasBox& earlier,
    int64_t earlier_ns,
    const CanvasBox& later,
    int64_t later_ns,
    const CanvasBox& box) {
  // Each time is taken to seconds before the two are subtracted, as the measured scanner did.
  const double dt = static_cast<double>(later_ns) / 1e9 - static_cast<double>(earlier_ns) / 1e9;
  LookVelocity velocity;
  if (!(dt > 0)) {
    velocity.x = velocity.y = velocity.speed_heights = kNoSpeed;
    return velocity;
  }
  const double x = ((later.left + later.width / 2) - (earlier.left + earlier.width / 2)) / dt;
  const double y = ((later.top + later.height) - (earlier.top + earlier.height)) / dt;
  velocity.x = static_cast<float>(x);
  velocity.y = static_cast<float>(y);
  velocity.dt = static_cast<float>(dt);
  velocity.speed_heights = static_cast<float>(std::hypot(x, y) / box.height);
  return velocity;
}

int64_t VelocityReach(int64_t frame_period_ns) {
  if (frame_period_ns <= 0)
    return 1;
  return std::max<int64_t>(1, (kVelocityReachNs + frame_period_ns / 2) / frame_period_ns);
}

} // namespace hm::shifts
