#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerOverlay.h"

#include "hockeymon/csrc/play_tracker/LivingBoxImpl.h"
#include "hockeymon/csrc/play_tracker/ResizingBox.h"
#include "hockeymon/csrc/play_tracker/TranslatingBox.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gst_hm_playtracker::overlay {
namespace {

using hm::BBox;
using hm::Point;
using hm::PointDiff;
namespace pt = hm::play_tracker;

// One hue per subject, chosen to read on white ice: orange is panning, blue is
// zooming, pink is a rule that overrode smooth motion. White with a dark halo
// is everything else.
constexpr Color kNeutral{245, 245, 245, 255};
constexpr Color kHalo{0, 0, 0, 150};
constexpr Color kDim{120, 126, 136, 255};
constexpr Color kPan{255, 128, 0, 255};
constexpr Color kZoom{40, 120, 255, 255};
constexpr Color kAlert{240, 40, 120, 255};

// A pan that loses more than this share of the frame width per frame, and most
// of its speed, within one frame is a hard stop.
constexpr float kHardStopFrameWidthRatio = 1.0F / 1500.0F;
constexpr float kHardStopRemainingRatio = 0.3F;
// Frames of travel drawn for a speed when its own setting is switched off.
constexpr float kDefaultReachFrames = 10.0F;
// Frames of travel drawn for each skater's speed.
constexpr float kSkaterReachFrames = 10.0F;
constexpr int kMaxBrakeTicks = 24;
// Sides of a pan zone that is not a circle, and the rectangles that fill it.
// Camera Experiments keeps every frame's marks, so these are no more than the
// shape needs: a 16-sided outline is within two percent of its ellipse.
constexpr int kZoneSegments = 16;
constexpr int kZoneBands = 8;

constexpr Color with_alpha(Color color, int alpha) {
  color.a = static_cast<uint8_t>(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha);
  return color;
}

bool active(const std::optional<hm::IntValue>& delay) {
  return delay.has_value() && *delay != 0;
}

// Frames the tracker processes for each frame of the cadence its tuning is
// written for: one unless the camera's motion was scaled to the frame rate. The
// constants above that count frames, or are per frame, are in that cadence, so
// a mark lasts as long and reaches as far at any frame rate.
float cadence(const pt::AllLivingBoxConfig& config) {
  const double frames = config.motion_frame_scale;
  return std::isfinite(frames) && frames > 0 ? static_cast<float>(frames) : 1.0F;
}

class Pen {
 public:
  explicit Pen(Drawing* out) : out_(out) {}

  void part(Part value) {
    part_ = value;
  }

  void line(Point from, Point to, float width, Color color, bool halo = false) {
    if (halo)
      out_->lines.push_back({from, to, width + 2.0F, with_alpha(kHalo, kHalo.a * color.a / 255), part_});
    out_->lines.push_back({from, to, width, color, part_});
  }

  void outline(const BBox& box, float width, Color color, bool halo = false) {
    if (halo)
      out_->rects.push_back({box, width + 2.0F, kHalo, {0, 0, 0, 0}, part_});
    out_->rects.push_back({box, width, color, {0, 0, 0, 0}, part_});
  }

  void fill(const BBox& box, Color color) {
    out_->rects.push_back({box, 0.0F, {0, 0, 0, 0}, color, part_});
  }

  void filled_outline(const BBox& box, float width, Color color, Color fill_color) {
    out_->rects.push_back({box, width, color, fill_color, part_});
  }

  void disc(Point center, float radius, Color color) {
    out_->circles.push_back({center, radius, color, color, part_});
  }

  void ring(Point center, float radius, Color color, Color fill_color = {0, 0, 0, 0}) {
    out_->circles.push_back({center, radius, color, fill_color, part_});
  }

  // `head` is the length of the head strokes, in drawing coordinates. A barb
  // has one head stroke: half the primitives, where many arrows are drawn.
  void arrow(Point from, Point to, float width, Color color, float head, bool halo = false, bool barb = false) {
    const float dx = to.x - from.x, dy = to.y - from.y;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (!(length > 1e-3F))
      return;
    line(from, to, width, color, halo);
    const float reach = std::min(head, length * 0.6F);
    const float ux = dx / length, uy = dy / length;
    // Head strokes 28 degrees off the shaft.
    constexpr float kCos = 0.8829F, kSin = 0.4695F;
    for (const float side : {1.0F, -1.0F}) {
      const Point wing{
          to.x - reach * (ux * kCos - side * uy * kSin),
          to.y - reach * (uy * kCos + side * ux * kSin),
      };
      line(to, wing, width, color);
      if (barb)
        break;
    }
  }

  void loop(const std::vector<Point>& points, float width, Color color) {
    for (size_t i = 0; i < points.size(); ++i)
      line(points[i], points[(i + 1) % points.size()], width, color);
  }

 private:
  Drawing* out_;
  Part part_{Part::kArena};
};

void draw_clusters(Pen& pen, const pt::PlayTrackerResults& results) {
  // The translucent boxes are the largest group at each cluster count. Their
  // union is what the camera frames.
  pen.part(Part::kCluster);
  for (const auto& [size, box] : results.cluster_boxes) {
    (void)size;
    if (box.width() > 0 && box.height() > 0)
      pen.filled_outline(box, 1.0F, {0, 0, 0, 255}, {128, 128, 128, 75});
  }
  // A skater dropped from a group for standing too far from the rest.
  pen.part(Part::kClusterOutlier);
  for (const auto& [size, box] : results.removed_cluster_outlier_box) {
    (void)size;
    pen.line({box.left, box.top}, {box.right, box.bottom}, 2.0F, with_alpha(kAlert, 200));
    pen.line({box.left, box.bottom}, {box.right, box.top}, 2.0F, with_alpha(kAlert, 200));
  }
}

// One axis of the size dead band. The values are totals over the axis's two
// edges; the box resizes about its centre, so each edge takes half.
struct ZoomAxis {
  bool width;
  float size;
  // How much more the wanted size must be before the frame grows, and how
  // much less before this axis agrees to shrink.
  float grow;
  float shrink;
  // The wanted size minus the frame's.
  float want;
  // The engine's resize speed.
  float speed;
};

enum ZoomHalf : int { kOuterHalf = 1, kInnerHalf = 2 };

// An axis's strip along each of its two edges: the outer half runs from the
// edge out to the grow threshold, the inner half from the shrink threshold in
// to the edge. The white line is the edge the camera wants. `growing` and
// `shrinking` say that this axis's threshold is moving the frame; `driving`
// that this axis sets the frame's size on this step.
void draw_zoom_axis(
    Pen& pen,
    const BBox& frame,
    const ZoomAxis& axis,
    int halves,
    bool growing,
    bool shrinking,
    bool driving,
    float reach_frames,
    float mark) {
  const bool width_axis = axis.width;
  const float grow = axis.grow / 2, shrink = axis.shrink / 2, want = axis.want / 2, speed = axis.speed / 2;
  const float lo = width_axis ? frame.top : frame.left;
  const float hi = width_axis ? frame.bottom : frame.right;
  const float mid = (lo + hi) / 2;
  const auto across = [&](float position, float from, float to) -> std::pair<Point, Point> {
    return width_axis ? std::pair<Point, Point>{{position, from}, {position, to}}
                      : std::pair<Point, Point>{{from, position}, {to, position}};
  };
  // Keep a far-away wanted edge near the frame instead of off the picture.
  const float limit = 4 * std::max({grow, shrink, mark});
  for (const float sign : {-1.0F, 1.0F}) {
    const float edge = width_axis ? (sign < 0 ? frame.left : frame.right) : (sign < 0 ? frame.top : frame.bottom);
    const float outer = edge + sign * grow, inner = edge - sign * shrink;

    pen.part(Part::kZoomBand);
    const float first = (halves & kInnerHalf) ? inner : edge, second = (halves & kOuterHalf) ? outer : edge;
    const float from = std::min(first, second), to = std::max(first, second);
    pen.fill(
        width_axis ? BBox(from, lo, to, hi) : BBox(lo, from, hi, to),
        with_alpha(kZoom, growing || shrinking ? 85 : 50));

    pen.part(Part::kZoomThreshold);
    for (const auto& [position, half, crossed] :
         {std::tuple{outer, kOuterHalf, growing}, std::tuple{inner, kInnerHalf, shrinking}}) {
      if (!(halves & half))
        continue;
      const auto ends = across(position, lo, hi);
      if (crossed)
        pen.line(ends.first, ends.second, 4.0F, kZoom, true);
      else
        pen.line(ends.first, ends.second, 1.5F, with_alpha(kZoom, 170));
    }

    pen.part(Part::kZoomWanted);
    const float wanted = edge + sign * std::clamp(want, -limit, limit);
    const auto ends = across(wanted, lo, hi);
    pen.line(ends.first, ends.second, 2.0F, kNeutral, true);
    const Point handle = width_axis ? Point{wanted, mid} : Point{mid, wanted};
    const float size = mark * 1.5F;
    // A grey handle: the wanted edge is further away than it is drawn.
    pen.filled_outline(
        BBox(handle.x - size, handle.y - size, handle.x + size, handle.y + size),
        2.0F,
        {0, 0, 0, 220},
        std::abs(want) > limit ? kDim : kNeutral);

    if (driving) {
      pen.part(Part::kZoomDrive);
      const auto driven = across(edge, lo, hi);
      pen.line(driven.first, driven.second, 5.0F, kZoom);
      // From the threshold that tripped, the distance the edge covers at this
      // speed in the frames that remain of the time-to-destination setting.
      // The tip sits on the wanted edge when that setting limits the speed.
      const float base = growing ? outer : shrinking ? inner : edge;
      const float reach = sign * speed * reach_frames;
      const Point start = width_axis ? Point{base, mid} : Point{mid, base};
      const Point tip = width_axis ? Point{base + reach, mid} : Point{mid, base + reach};
      if (std::abs(reach) > mark * 3.0F)
        pen.arrow(start, tip, 4.0F, kZoom, mark * 2.2F, true);
    }
  }
}

void draw_zoom(
    Pen& pen,
    const pt::ILivingBox& box,
    const pt::AllLivingBoxConfig& config,
    const BBox& frame,
    const MotionHistory::Box* motion,
    float mark) {
  if (!config.resizing_enabled || !config.sticky_sizing)
    return;
  const pt::LivingBoxTrace trace = box.get_trace();
  if (!trace.valid || !(frame.width() > 0) || !(frame.height() > 0))
    return;
  const pt::GrowShrink band = box.get_grow_shrink_wh(frame);
  const pt::ResizingState& state = box.get_resizing_state();
  const ZoomAxis w{
      true,
      frame.width(),
      band.grow_width,
      band.shrink_width,
      trace.destination.width() - frame.width(),
      state.current_speed_w};
  const ZoomAxis h{
      false,
      frame.height(),
      band.grow_height,
      band.shrink_height,
      trace.destination.height() - frame.height(),
      state.current_speed_h};
  // Whether the size changed on this step. The engine's speed does not say: a
  // size pinned at a limit keeps a speed it cannot apply.
  const bool resized = motion != nullptr && motion->resized;
  const int frames = static_cast<int>(config.resizing_time_to_dest_speed_limit_frames);
  // The step that set this speed has already been applied to the frame.
  const float reach_frames =
      frames > 0 ? static_cast<float>(std::max(frames - 1, 1)) : kDefaultReachFrames * cadence(config);
  const auto moving = [&](const ZoomAxis& axis) { return resized && std::abs(axis.speed) > 1e-3F; };

  if (!config.fixed_aspect_ratio.has_value()) {
    // Each axis keeps its own size.
    for (const ZoomAxis* axis : {&w, &h})
      draw_zoom_axis(
          pen,
          frame,
          *axis,
          kOuterHalf | kInnerHalf,
          moving(*axis) && axis->speed > 0 && axis->want > axis->grow,
          moving(*axis) && axis->speed < 0 && axis->want < -axis->shrink,
          moving(*axis),
          reach_frames,
          mark);
  } else {
    // Each axis steps at its own speed, and the engine then restores the shape
    // by growing the short side. So the axis that asks for the larger frame
    // sets the size on a step: the one growing more, or shrinking less.
    const ZoomAxis& sets = w.speed >= *config.fixed_aspect_ratio * h.speed ? w : h;
    const bool growing = moving(sets) && sets.speed > 0, shrinking = moving(sets) && sets.speed < 0;
    // The frame grows when either axis wants more than its outer threshold,
    // so the outer half is drawn on the axis nearer to that. It shrinks only
    // when both axes want less than their inner thresholds, so the inner half
    // is drawn on the axis holding out. Most of the time they are one axis.
    const auto to_grow = [](const ZoomAxis& axis) { return (axis.grow - axis.want) / axis.size; };
    const auto to_shrink = [](const ZoomAxis& axis) { return (axis.want + axis.shrink) / axis.size; };
    const ZoomAxis& grows = growing ? sets : to_grow(w) <= to_grow(h) ? w : h;
    const ZoomAxis& shrinks = shrinking ? sets : to_shrink(w) >= to_shrink(h) ? w : h;
    for (const ZoomAxis* axis : {&w, &h}) {
      const int halves = (axis == &grows ? kOuterHalf : 0) | (axis == &shrinks ? kInnerHalf : 0);
      if (halves)
        draw_zoom_axis(
            pen,
            frame,
            *axis,
            halves,
            growing && axis == &sets && axis->want > axis->grow,
            shrinking && axis == &sets && axis->want < -axis->shrink,
            (growing || shrinking) && axis == &sets,
            reach_frames,
            mark);
    }
  }
  if (resized)
    return;
  // Locked corners: the size is holding.
  pen.part(Part::kZoomHold);
  const float cw = frame.width() * 0.06F, ch = frame.height() * 0.06F;
  for (const float sx : {1.0F, -1.0F}) {
    for (const float sy : {1.0F, -1.0F}) {
      const Point corner{sx > 0 ? frame.left : frame.right, sy > 0 ? frame.top : frame.bottom};
      pen.line(corner, {corner.x + sx * cw, corner.y}, 5.0F, kZoom);
      pen.line(corner, {corner.x, corner.y + sy * ch}, 5.0F, kZoom);
    }
  }
}

// Fills a closed outline with level bands, each as wide as the outline is at
// the band's middle. The bands touch and do not overlap, so a translucent fill
// is even.
void fill_outline(Pen& pen, const std::vector<Point>& outline, Color fill) {
  float top = outline.front().y, bottom = top;
  for (const Point& point : outline) {
    top = std::min(top, point.y);
    bottom = std::max(bottom, point.y);
  }
  const float height = (bottom - top) / kZoneBands;
  if (!(height > 0))
    return;
  for (int band = 0; band < kZoneBands; ++band) {
    const float y = top + height * (static_cast<float>(band) + 0.5F);
    float left = std::numeric_limits<float>::max(), right = std::numeric_limits<float>::lowest();
    for (size_t i = 0; i < outline.size(); ++i) {
      const Point& a = outline[i];
      const Point& b = outline[(i + 1) % outline.size()];
      if ((a.y <= y) == (b.y <= y))
        continue;
      const float x = a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
      left = std::min(left, x);
      right = std::max(right, x);
    }
    if (right > left)
      pen.fill(BBox(left, y - height / 2, right, y + height / 2), fill);
  }
}

// The set of target offsets at one freeze-test distance, drawn around the frame
// centre. The engine's own measure is sampled, so the shape is whatever the
// test really uses: a circle when both axes count alike, and an ellipse when
// the camera's motion was scaled to a rink whose height and width differ from
// the reference rink's by different factors.
void draw_pan_zone(Pen& pen, const pt::ILivingBox& box, Point center, float size, Part part, bool lit, Color fill) {
  const ZoneShape shape = PanZoneShape(
      [&box](const PointDiff& offset) { return box.get_sticky_translation_distance(offset); }, center, size);
  pen.part(part);
  const Color color = lit ? kPan : with_alpha(kPan, 110);
  if (shape.radius > 0) {
    pen.ring(center, shape.radius, color, lit ? fill : Color{0, 0, 0, 0});
  } else if (!shape.outline.empty()) {
    if (lit)
      fill_outline(pen, shape.outline, fill);
    pen.loop(shape.outline, lit ? 3.0F : 1.5F, color);
  }
}

void draw_pan(
    Pen& pen,
    const pt::ILivingBox& box,
    const pt::AllLivingBoxConfig& config,
    const BBox& frame,
    const BBox& arena,
    float mark) {
  if (!config.translation_enabled)
    return;
  const pt::LivingBoxTrace trace = box.get_trace();
  if (!trace.valid)
    return;
  const pt::TranslationState& state = box.get_translation_state();
  const Point center = frame.center();
  const Point target = trace.pan_target;
  const PointDiff offset = target - center;

  float nearness = 1.0F;
  if (config.sticky_translation) {
    const auto sizes = box.get_sticky_translation_sizes();
    const float freeze = std::get<0>(sizes), release = std::get<1>(sizes);
    const bool held = state.translation_is_frozen;
    // The engine does not run the test for a box in a nonstop window: neither
    // is lit then. The breakaway detector gives that window to the play region.
    const bool tested = trace.pan_hold_tested;
    // Holding: the pan starts when the target leaves the release zone.
    // Moving: it stops when the target enters the freeze zone.
    draw_pan_zone(pen, box, center, release, Part::kPanReleaseZone, tested && held, with_alpha(kPan, 38));
    draw_pan_zone(pen, box, center, freeze, Part::kPanFreezeZone, tested && !held, with_alpha(kPan, 60));
    if (release > 0)
      nearness = std::min(1.0F, box.get_sticky_translation_distance(offset) / release);
  }

  pen.part(Part::kPanLeash);
  pen.line(center, target, 1.5F, with_alpha(kPan, static_cast<int>(110 + 145 * nearness)));

  if (!state.translation_is_frozen) {
    // Where the pan takes the centre once the time-to-destination frames have
    // passed at this speed. The tip sits on the target when that setting is
    // the limit. The step that set this speed has already been applied.
    const int frames = static_cast<int>(config.time_to_dest_speed_limit_frames);
    const float reach =
        frames > 0 ? static_cast<float>(std::max(frames - 1, 1)) : kDefaultReachFrames * cadence(config);
    const Point tip{center.x + state.current_speed_x * reach, center.y + state.current_speed_y * reach};
    if (hm::norm(tip - center) > mark * 4.0F) {
      pen.part(Part::kPanSpeed);
      pen.arrow(center, tip, 4.0F, kPan, mark * 2.2F, true);
    }
  }

  pen.part(Part::kPanTarget);
  pen.ring(target, mark * 1.4F, kPan, kNeutral);
  pen.disc(center, mark * 0.6F, kPan);

  // How much of its speed and acceleration this rink position allows: full at
  // centre ice, down to one minus the edge-scaling setting at the ends. Scaled
  // motion measures the position across the rink; otherwise across the arena.
  const float edge_scaling = std::abs(config.dynamic_acceleration_scaling);
  const BBox rink = config.motion_arena.value_or(arena);
  if (edge_scaling > 1e-6F && rink.width() > 0) {
    pen.part(Part::kEdgeSpeed);
    const float width = frame.width() * 0.16F, height = frame.height() * 0.07F;
    const float left = center.x - width / 2, base = frame.bottom - frame.height() * 0.05F;
    const float shoulder = height * std::clamp(1.0F - edge_scaling, 0.0F, 1.0F);
    const Color outline = with_alpha(kPan, 190);
    if (shoulder > 0) {
      pen.line({left, base}, {left, base - shoulder}, 1.5F, outline);
      pen.line({left + width, base - shoulder}, {left + width, base}, 1.5F, outline);
    }
    pen.line({left, base - shoulder}, {left + width / 2, base - height}, 1.5F, outline);
    pen.line({left + width / 2, base - height}, {left + width, base - shoulder}, 1.5F, outline);
    pen.line({left, base}, {left + width, base}, 1.5F, with_alpha(kPan, 130));
    const float allowed = state.last_arena_edge_center_position_scale;
    const float x = left + width * std::clamp((center.x - rink.left) / rink.width(), 0.0F, 1.0F);
    // Above one the engine has lifted its limits to catch a target far away.
    pen.line({x, base}, {x, base - height * std::clamp(allowed, 0.0F, 1.0F)}, 4.0F, allowed > 1.0F ? kAlert : kPan);
  }
}

// A box that lost most of its speed within one frame: a bar across its
// direction of travel, longer the more speed it lost, fading out. `frames` is
// the box's cadence.
void draw_hard_stops(Pen& pen, const MotionHistory::Box& motion, float mark, float frames) {
  pen.part(Part::kHardStop);
  const float shown = static_cast<float>(kHardStopFrames) * frames;
  for (const auto& stop : motion.stops) {
    const float lost = hm::norm(stop.lost);
    const float age = static_cast<float>(stop.age);
    if (!(lost > 0) || age >= shown)
      continue;
    const float ux = stop.lost.dx / lost, uy = stop.lost.dy / lost;
    const float half = std::max(lost * frames * 5.0F, mark * 4.0F);
    const Point front{stop.at.x + ux * mark * 2.5F, stop.at.y + uy * mark * 2.5F};
    pen.line(
        {front.x - uy * half, front.y + ux * half},
        {front.x + uy * half, front.y - ux * half},
        6.0F,
        with_alpha(kAlert, static_cast<int>(255.0F - 255.0F * age / shown)));
  }
}

// A running brake: one tick per frame of the ramp it promised, each as tall as
// the speed promised there, ending at the long line where the box should rest.
// The white bar on the box centre is the actual speed on the same scale.
void draw_brake(
    Pen& pen,
    const MotionHistory::Brake& brake,
    int axis,
    Point center,
    float speed,
    float height,
    float mark) {
  // A brake applied to a box that is barely moving has no ramp worth drawing.
  if (!brake.active || brake.frames <= 0 || !(std::abs(brake.speed) * static_cast<float>(brake.frames) > mark * 4.0F))
    return;
  const auto across = [&](float position, float half) -> std::pair<Point, Point> {
    return axis == 0 ? std::pair<Point, Point>{{position, center.y - half}, {position, center.y + half}}
                     : std::pair<Point, Point>{{center.x - half, position}, {center.x + half, position}};
  };
  const int stride = std::max(1, (brake.frames + kMaxBrakeTicks - 1) / kMaxBrakeTicks);
  float position = axis == 0 ? brake.origin.x : brake.origin.y;
  pen.part(Part::kBrakePlan);
  for (int frame = 1; frame <= brake.frames; ++frame) {
    const float promised = brake.speed * (1.0F - static_cast<float>(frame) / static_cast<float>(brake.frames));
    position += promised;
    if (frame == brake.frames) {
      const auto ends = across(position, height * 1.5F);
      pen.line(ends.first, ends.second, 3.0F, kNeutral, true);
    } else if (frame % stride == 0) {
      const auto ends = across(position, std::max(height * std::abs(promised / brake.speed), 1.0F));
      pen.line(ends.first, ends.second, 2.0F, kPan);
    }
  }
  pen.part(Part::kBrakeSpeed);
  const auto ends = across(axis == 0 ? center.x : center.y, height * std::min(std::abs(speed / brake.speed), 1.5F));
  pen.line(ends.first, ends.second, 5.0F, kNeutral, true);
}

void draw_vote(
    Pen& pen,
    const pt::PlayDetectorResults& detection,
    const pt::PlayDetectorConfig& config,
    const BBox& cluster,
    const BBox& region,
    const BBox& arena,
    float unit,
    float mark,
    float frames) {
  // Each skater's speed along the rink. Pink ones are fast enough to count, and
  // always have an arrow; the others need to be moving visibly to get a line.
  pen.part(Part::kSkaterMotion);
  for (const auto& motion : detection.motions) {
    const float reach = motion.velocity.dx * kSkaterReachFrames * frames;
    const bool counts = std::abs(motion.velocity.dx) >= config.min_considered_group_velocity;
    if (!counts && std::abs(reach) < mark)
      continue;
    if (counts) {
      const float shown = std::copysign(std::max(std::abs(reach), mark), reach);
      pen.arrow(motion.center, {motion.center.x + shown, motion.center.y}, 3.0F, kAlert, mark * 2.0F, false, true);
    } else {
      pen.line(motion.center, {motion.center.x + reach, motion.center.y}, 2.0F, with_alpha(kDim, 230));
    }
  }

  const size_t total = detection.motions.size();
  if (total > 0) {
    // The vote: the share of the group that counts in each direction, out from
    // the middle. A breakaway needs a share past the notch.
    const bool enough = total >= pt::PlayDetector::kMinTracks;
    const float half = unit * 0.15F, thickness = mark * 1.6F;
    const float x = region.center().x;
    float y = region.top - mark * 5.0F;
    if (y - thickness * 2 < arena.top)
      y = region.bottom + mark * 5.0F;
    pen.part(Part::kVote);
    pen.line({x - half, y}, {x + half, y}, 2.0F, kNeutral, true);
    pen.line({x, y - thickness}, {x, y + thickness}, 2.0F, kNeutral);
    const float threshold = std::clamp(config.group_ratio_threshold, 0.0F, 1.0F);
    for (const auto& [count, sign] :
         {std::pair{detection.moving_right, 1.0F}, std::pair{detection.moving_left, -1.0F}}) {
      if (!count)
        continue;
      const float share = static_cast<float>(count) / static_cast<float>(total);
      const float end = x + sign * half * share;
      pen.fill(
          BBox(std::min(x, end), y - thickness / 2, std::max(x, end), y + thickness / 2),
          enough && share > threshold ? kAlert : with_alpha(kDim, 235));
    }
    pen.part(Part::kVoteThreshold);
    for (const float sign : {1.0F, -1.0F}) {
      const float notch = x + sign * half * threshold;
      // Too few skaters to vote: the notches are greyed out.
      if (enough)
        pen.line({notch, y - thickness * 1.6F}, {notch, y + thickness * 1.6F}, 2.5F, kNeutral, true);
      else
        pen.line({notch, y - thickness * 1.6F}, {notch, y + thickness * 1.6F}, 2.0F, with_alpha(kDim, 200));
    }
  }

  if (detection.breakaway_target_bbox.has_value() && cluster.width() > 0 && cluster.height() > 0) {
    // The detector moved the camera's target from the middle of the group
    // toward its leading skater, by this much.
    pen.part(Part::kBreakawayTarget);
    pen.arrow(cluster.center(), detection.breakaway_target_bbox->center(), 4.0F, kAlert, mark * 2.6F, true);
  }
  if (detection.breakaway_edge_center.has_value()) {
    pen.part(Part::kBreakawayLeader);
    pen.ring(*detection.breakaway_edge_center, mark * 3.0F, kAlert);
  }
}

void scale(Drawing* drawing, float sx, float sy) {
  if (sx == 1.0F && sy == 1.0F)
    return;
  const float radius = std::sqrt(sx * sy);
  for (auto& rect : drawing->rects)
    rect.box = rect.box.make_canvas_scaled(sx, sy);
  for (auto& line : drawing->lines) {
    line.from = {line.from.x * sx, line.from.y * sy};
    line.to = {line.to.x * sx, line.to.y * sy};
  }
  for (auto& circle : drawing->circles) {
    circle.center = {circle.center.x * sx, circle.center.y * sy};
    circle.radius *= radius;
  }
}

} // namespace

ZoneShape PanZoneShape(const std::function<float(const PointDiff&)>& measure, Point center, float size) {
  ZoneShape shape;
  if (!(size > 0))
    return shape;
  const float along_x = measure(PointDiff{1.0F, 0.0F});
  const float along_y = measure(PointDiff{0.0F, 1.0F});
  const float diagonal = measure(PointDiff{1.0F, 1.0F});
  if (!(along_x > 0) || !(along_y > 0))
    return shape;
  const bool round = std::abs(along_x - along_y) <= 1e-4F * along_x &&
      std::abs(diagonal - std::sqrt(2.0F) * along_x) <= 1e-3F * along_x;
  if (round) {
    shape.radius = size / along_x;
    return shape;
  }
  // The directions are spread evenly once each axis is divided by the measure
  // along it. That puts the corners of an ellipse where every side is equally
  // close to the curve, however flat the ellipse. Each direction is then scaled
  // by the measure itself, so a corner is on the zone whatever its shape.
  shape.outline.reserve(kZoneSegments);
  for (int i = 0; i < kZoneSegments; ++i) {
    const float angle = 2.0F * 3.14159265358979323846F * static_cast<float>(i) / kZoneSegments;
    const PointDiff direction{std::cos(angle) / along_x, std::sin(angle) / along_y};
    const float along = measure(direction);
    if (!(along > 0)) {
      shape.outline.clear();
      return shape;
    }
    shape.outline.push_back({center.x + direction.dx * size / along, center.y + direction.dy * size / along});
  }
  return shape;
}

void MotionHistory::Update(const pt::PlayTracker& tracker, const pt::PlayTrackerConfig& applied) {
  const size_t box_count = applied.living_boxes.size();
  boxes_.resize(box_count);
  for (size_t index = 0; index < box_count; ++index) {
    const auto live = tracker.get_live_box(index);
    const BBox box = live->bounding_box();
    const Point center = box.center();
    Box& history = boxes_[index];
    const float frames = cadence(applied.living_boxes[index]);

    for (auto& stop : history.stops)
      ++stop.age;
    history.stops.erase(
        std::remove_if(
            history.stops.begin(),
            history.stops.end(),
            [frames](const Stop& stop) {
              return static_cast<float>(stop.age) >= static_cast<float>(kHardStopFrames) * frames;
            }),
        history.stops.end());

    // Sizes are recomputed every step, so compare with a tolerance.
    history.resized = history.seen && std::abs(box.width() - history.width) > std::max(1e-3F, box.width() * 2e-6F);
    history.width = box.width();

    const PointDiff velocity = history.seen ? center - history.center : PointDiff{0.0F, 0.0F};
    if (history.moved) {
      const float before = hm::norm(history.velocity), after = hm::norm(velocity);
      if (before - after > box.width() * kHardStopFrameWidthRatio / frames && after < kHardStopRemainingRatio * before)
        history.stops.push_back({history.center, history.velocity, 0});
    }

    const pt::TranslationState& state = live->get_translation_state();
    // The catch-up window ran after the last step and has ended on this one.
    const bool window_ended = history.catching_up && !active(state.nonstop_delay);
    const auto follow =
        [&](int axis, const std::optional<hm::IntValue>& delay, hm::IntValue counter, float decel, float speed) {
          Brake& brake = history.brakes[axis];
          if (!active(delay)) {
            brake.active = false;
            return;
          }
          // The counter reads one after the step a brake began on.
          if (counter <= 1 && history.seen) {
            brake.active = true;
            brake.frames = static_cast<int>(std::min<hm::IntValue>(*delay, 100000));
            brake.speed = -decel * static_cast<float>(brake.frames);
            // Most brakes begin before the box moves, and this step was their
            // first: the ramp starts where the box was, however little of the
            // promised slowing the acceleration limit let through. The brake that
            // follows a catch-up window begins after the move, on the step the
            // window ends. The engine's speed is then still the speed the brake
            // entered with, and the whole ramp is ahead of the box. Not so for
            // a box that reached the arena's edge on that step: the engine cut
            // its speed after the brake began, and it is followed from where it
            // was, like the others. One the edge had already stopped takes no
            // speed into the brake, and nothing is drawn for it.
            brake.origin = history.center;
            if (window_ended && std::abs(speed - brake.speed) <= 1e-4F * std::abs(brake.speed))
              (axis == 0 ? brake.origin.x : brake.origin.y) = axis == 0 ? center.x : center.y;
          }
        };
    follow(0, state.stop_delay_x, state.stop_delay_x_counter, state.stop_decel_x, state.current_speed_x);
    follow(1, state.stop_delay_y, state.stop_delay_y_counter, state.stop_decel_y, state.current_speed_y);
    history.catching_up = active(state.nonstop_delay);

    history.moved = history.seen;
    history.velocity = velocity;
    history.center = center;
    history.seen = true;
  }
}

Drawing Build(
    const pt::PlayTracker& tracker,
    const pt::PlayTrackerConfig& applied,
    const pt::PlayTrackerResults& results,
    const MotionHistory& history,
    const View& view) {
  Drawing drawing;
  Pen pen(&drawing);

  pen.part(Part::kArena);
  if (view.draw_arena && view.arena.width() > 0 && view.arena.height() > 0)
    pen.outline(view.arena, 1.5F, kDim);
  draw_clusters(pen, results);

  const size_t count = std::min(applied.living_boxes.size(), results.tracking_boxes.size());
  if (count > 0) {
    const size_t last = count - 1;
    const auto follower = tracker.get_live_box(last);
    const BBox frame = follower->bounding_box();
    const auto& config = applied.living_boxes[last];
    // Marks are sized by the Program frame so they read at any zoom.
    const float unit = std::max(frame.width(), 1.0F);
    const float mark = unit * 0.006F;
    const auto motion = [&](size_t index) -> const MotionHistory::Box* {
      return index < history.boxes().size() ? &history.boxes()[index] : nullptr;
    };

    if (last > 0) {
      const auto fast = tracker.get_live_box(0);
      const BBox region = fast->bounding_box();
      if (results.play_detection.has_value())
        draw_vote(
            pen,
            *results.play_detection,
            tracker.breakaway_detection(),
            results.final_cluster_box,
            region,
            view.arena,
            unit,
            mark,
            cadence(applied.living_boxes.front()));
      // The play region the camera follows. Pink while a breakaway catch-up
      // window keeps it from stopping.
      pen.part(Part::kPlayRegion);
      const bool catching_up = active(fast->get_translation_state().nonstop_delay);
      pen.outline(region, 1.5F, catching_up ? kAlert : with_alpha(kNeutral, 215), true);
      for (size_t index = 1; index < last; ++index)
        pen.outline(tracker.get_live_box(index)->bounding_box(), 1.0F, with_alpha(kDim, 220));
    }

    // Rink-aware framing may replace the crop. The thresholds below belong to
    // the camera's own box, so draw both.
    const BBox& crop = results.tracking_boxes[last];
    const bool replaced = std::abs(crop.left - frame.left) > 0.5F || std::abs(crop.top - frame.top) > 0.5F ||
        std::abs(crop.right - frame.right) > 0.5F || std::abs(crop.bottom - frame.bottom) > 0.5F;
    pen.part(Part::kProgramFrame);
    pen.outline(frame, replaced ? 1.5F : 2.5F, kNeutral, true);
    if (replaced) {
      pen.part(Part::kProgramCrop);
      pen.outline(crop, 2.5F, kNeutral, true);
    }

    // An edge against the arena cannot pan further that way, and a size at its
    // limit cannot zoom further.
    pen.part(Part::kPinnedEdge);
    const float inset = mark * 1.5F;
    if (frame.left <= view.arena.left + 1.0F)
      pen.line({frame.left + inset, frame.top}, {frame.left + inset, frame.bottom}, 3.0F, kPan);
    if (frame.right >= view.arena.right - 1.0F)
      pen.line({frame.right - inset, frame.top}, {frame.right - inset, frame.bottom}, 3.0F, kPan);
    if (frame.top <= view.arena.top + 1.0F)
      pen.line({frame.left, frame.top + inset}, {frame.right, frame.top + inset}, 3.0F, kPan);
    if (frame.bottom >= view.arena.bottom - 1.0F)
      pen.line({frame.left, frame.bottom - inset}, {frame.right, frame.bottom - inset}, 3.0F, kPan);
    const bool at_largest = (config.max_width > 0 && frame.width() >= config.max_width - 0.5F) ||
        (config.max_height > 0 && frame.height() >= config.max_height - 0.5F);
    const bool at_smallest = follower->get_live_box_state().was_size_constrained ||
        frame.width() <= config.min_width + 0.5F || frame.height() <= config.min_height + 0.5F;
    if ((at_largest || at_smallest) && frame.width() > 4 * inset && frame.height() > 4 * inset)
      pen.outline(frame.deflate(2 * inset, 2 * inset), 2.0F, kZoom);

    draw_zoom(pen, *follower, config, frame, motion(last), mark);
    draw_pan(pen, *follower, config, frame, view.arena, mark);

    for (size_t index = 0; index <= last; ++index) {
      const auto* moved = motion(index);
      if (!moved)
        continue;
      draw_hard_stops(pen, *moved, mark, cadence(applied.living_boxes[index]));
      const Point center = tracker.get_live_box(index)->bounding_box().center();
      draw_brake(pen, moved->brakes[0], 0, center, moved->velocity.dx, frame.height() * 0.06F, mark);
      draw_brake(pen, moved->brakes[1], 1, center, moved->velocity.dy, frame.height() * 0.06F, mark);
    }
  }

  scale(&drawing, view.scale_x, view.scale_y);
  return drawing;
}

} // namespace gst_hm_playtracker::overlay
