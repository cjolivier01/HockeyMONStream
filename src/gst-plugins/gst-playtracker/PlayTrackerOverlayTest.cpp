#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerOverlay.h"

#include "hockeymon/csrc/play_tracker/LivingBoxImpl.h"
#include "hockeymon/csrc/play_tracker/TranslatingBox.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using hm::BBox;
using hm::Point;
using namespace hm::play_tracker;
namespace overlay = gst_hm_playtracker::overlay;
using overlay::Part;

void expect(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}

bool near(float a, float b, float tolerance = 0.01F) {
  return std::abs(a - b) <= tolerance;
}

bool same(const BBox& a, const BBox& b, float tolerance = 0.01F) {
  return near(a.left, b.left, tolerance) && near(a.top, b.top, tolerance) && near(a.right, b.right, tolerance) &&
      near(a.bottom, b.bottom, tolerance);
}

const BBox kArena(0, 0, 8000, 3000);
constexpr float kAspect = 16.0F / 9.0F;

PlayTrackerConfig make_config() {
  PlayTrackerConfig config;
  config.no_wide_start = true;
  config.ignore_largest_bbox = false;
  config.ignore_outlier_players = false;
  config.min_tracked_players = 2;
  AllLivingBoxConfig fast;
  fast.name = "fast";
  fast.arena_box = kArena;
  fast.min_width = 200;
  fast.min_height = 100;
  fast.max_width = 8000;
  fast.max_height = 3000;
  fast.max_speed_x = 60;
  fast.max_speed_y = 20;
  fast.max_accel_x = 6;
  fast.max_accel_y = 2;
  fast.max_speed_w = 40;
  fast.max_speed_h = 40;
  fast.max_accel_w = 4;
  fast.max_accel_h = 4;
  fast.time_to_dest_speed_limit_frames = 20;
  fast.resizing_time_to_dest_speed_limit_frames = 10;
  AllLivingBoxConfig follower = fast;
  follower.name = "follower";
  follower.max_speed_x = 40;
  follower.max_speed_y = 15;
  follower.sticky_translation = true;
  follower.sticky_sizing = true;
  follower.fixed_aspect_ratio = kAspect;
  follower.scale_dest_width = 1.45F;
  follower.scale_dest_height = 1.45F;
  config.living_boxes = {fast, follower};
  return config;
}

// A tracker stepped the way the plugin steps it, with the history it keeps.
struct Camera {
  explicit Camera(const PlayTrackerConfig& config) : applied(config), tracker(kArena, config) {}

  // Three skaters whose union is exactly `region`: too few to be clustered, so
  // the region is what the camera is asked to frame.
  void step(const BBox& region) {
    const Point middle = region.center();
    std::vector<size_t> ids{1, 2, 3};
    std::vector<BBox> boxes{
        BBox(region.left, region.top, region.left + 30, region.top + 90),
        BBox(region.right - 30, region.bottom - 90, region.right, region.bottom),
        BBox(middle.x - 15, middle.y - 45, middle.x + 15, middle.y + 45),
    };
    step(ids, boxes);
  }

  void step(std::vector<size_t> ids, std::vector<BBox> boxes) {
    results = tracker.forward(ids, boxes);
    history.Update(tracker, applied.living_boxes.size());
  }

  void settle(const BBox& region, int frames = 400) {
    for (int i = 0; i < frames; ++i)
      step(region);
  }

  overlay::Drawing draw(float scale = 1.0F) const {
    overlay::View view;
    view.arena = kArena;
    view.scale_x = scale;
    view.scale_y = scale;
    return overlay::Build(tracker, applied, results, history, view);
  }

  BBox frame() const {
    return tracker.get_live_box(1)->bounding_box();
  }

  PlayTrackerConfig applied;
  PlayTracker tracker;
  PlayTrackerResults results;
  overlay::MotionHistory history;
};

template <typename T>
std::vector<T> of(const std::vector<T>& items, Part part) {
  std::vector<T> result;
  for (const auto& item : items)
    if (item.part == part)
      result.push_back(item);
  return result;
}

BBox centered(float x, float y, float width, float height) {
  return BBox(Point{x, y}, hm::WHDims{width, height});
}

void frames_and_scale() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  const auto drawing = camera.draw();
  const auto program = of(drawing.rects, Part::kProgramFrame);
  expect(!program.empty() && same(program.back().box, camera.frame()), "the Program frame is the follower box");
  const auto region = of(drawing.rects, Part::kPlayRegion);
  expect(
      !region.empty() && same(region.back().box, camera.tracker.get_live_box(0)->bounding_box()),
      "the play region is the fast box");
  expect(of(drawing.rects, Part::kProgramCrop).empty(), "no separate crop without rink framing");

  const auto half = camera.draw(0.5F);
  expect(
      same(of(half.rects, Part::kProgramFrame).back().box, camera.frame().make_canvas_scaled(0.5F, 0.5F)),
      "positions follow the view scale");
  const auto full_zone = of(drawing.circles, Part::kPanReleaseZone);
  const auto half_zone = of(half.circles, Part::kPanReleaseZone);
  expect(
      full_zone.size() == 1 && half_zone.size() == 1 && near(half_zone[0].radius, full_zone[0].radius / 2),
      "radii follow the view scale");
  const auto full_edge = of(drawing.lines, Part::kZoomWanted), half_edge = of(half.lines, Part::kZoomWanted);
  expect(
      !full_edge.empty() && half_edge.size() == full_edge.size() &&
          near(half_edge[0].from.x, full_edge[0].from.x / 2) && near(half_edge[0].to.y, full_edge[0].to.y / 2) &&
          near(half_edge[0].width, full_edge[0].width),
      "line ends follow the view scale and line widths do not");
}

void zoom_band_is_drawn_on_the_axis_that_sets_the_size() {
  Camera camera(make_config());
  // Wide for 16:9: width sets the frame size, so the strips are on the left and right edges.
  camera.settle(centered(4000, 1500, 1200, 300));
  {
    const BBox frame = camera.frame();
    const auto band = camera.tracker.get_live_box(1)->get_grow_shrink_wh(frame);
    const auto strips = of(camera.draw().rects, Part::kZoomBand);
    expect(strips.size() == 2, "one strip per edge");
    const auto& left = strips[0].box;
    const auto& right = strips[1].box;
    expect(
        near(left.top, frame.top) && near(left.bottom, frame.bottom) && near(right.top, frame.top) &&
            near(right.bottom, frame.bottom),
        "width strips run the height of the frame");
    expect(
        near(left.left, frame.left - band.grow_width / 2) && near(left.right, frame.left + band.shrink_width / 2) &&
            near(right.left, frame.right - band.shrink_width / 2) &&
            near(right.right, frame.right + band.grow_width / 2),
        "a strip spans the shrink threshold inside to the grow threshold outside");
  }
  // Tall for 16:9: height sets the size, and the strips move to the top and bottom.
  Camera tall(make_config());
  tall.settle(centered(4000, 1500, 300, 900));
  {
    const BBox frame = tall.frame();
    const auto band = tall.tracker.get_live_box(1)->get_grow_shrink_wh(frame);
    const auto strips = of(tall.draw().rects, Part::kZoomBand);
    expect(strips.size() == 2, "one strip per edge when height sets the size");
    const auto& top = strips[0].box;
    expect(
        near(top.left, frame.left) && near(top.right, frame.right) && near(top.top, frame.top - band.grow_height / 2) &&
            near(top.bottom, frame.top + band.shrink_height / 2),
        "height strips run the width of the frame");
  }
}

void zoom_holds_inside_the_band_and_drives_outside_it() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  auto drawing = camera.draw();
  expect(of(drawing.lines, Part::kZoomHold).size() == 8, "a size at rest inside its band shows locked corners");
  expect(of(drawing.lines, Part::kZoomDrive).empty(), "nothing drives a size at rest");
  for (const auto& line : of(drawing.lines, Part::kZoomThreshold))
    expect(line.width < 3, "no threshold is crossed at rest");

  // The play spreads out: the wanted edge leaves the strip and the frame grows.
  const float width_before = camera.frame().width();
  for (int i = 0; i < 6; ++i)
    camera.step(centered(4000, 1500, 2600, 300));
  drawing = camera.draw();
  expect(camera.frame().width() > width_before, "the frame is growing");
  expect(of(drawing.lines, Part::kZoomHold).empty(), "no locked corners while growing");
  expect(!of(drawing.lines, Part::kZoomDrive).empty(), "the driving edges are marked while growing");
  bool crossed = false;
  for (const auto& line : of(drawing.lines, Part::kZoomThreshold))
    crossed |= line.width >= 4;
  expect(crossed, "the crossed threshold is drawn heavy");

  // The wanted edge is drawn where the destination puts it, or held near the frame when it is far away.
  const BBox frame = camera.frame();
  const auto trace = camera.tracker.get_live_box(1)->get_trace();
  const auto band = camera.tracker.get_live_box(1)->get_grow_shrink_wh(frame);
  const float want = (trace.destination.width() - frame.width()) / 2;
  const float limit = 4 * std::max(band.grow_width, band.shrink_width) / 2;
  bool found = false;
  for (const auto& line : of(drawing.lines, Part::kZoomWanted))
    found |= near(line.from.x, frame.right + std::min(want, limit), 0.05F) && near(line.from.x, line.to.x);
  expect(found, "the wanted edge sits half the wanted growth outside the frame");
}

// A camera whose boxes resize as fast as asked, so that the follower's
// time-to-destination setting is what limits its zoom speed.
PlayTrackerConfig unlimited_zoom_config() {
  PlayTrackerConfig config = make_config();
  for (auto& box : config.living_boxes) {
    box.max_speed_w = 5000;
    box.max_speed_h = 5000;
    box.max_accel_w = 5000;
    box.max_accel_h = 5000;
  }
  // The play region takes its new size at once.
  config.living_boxes[0].resizing_time_to_dest_speed_limit_frames = 1;
  return config;
}

// The shaft of a zoom arrow on the right edge: the horizontal line that starts at `from_x`.
std::vector<overlay::Line> shafts_from(const overlay::Drawing& drawing, float from_x) {
  std::vector<overlay::Line> result;
  for (const auto& line : of(drawing.lines, Part::kZoomDrive))
    if (near(line.from.x, from_x, 0.05F) && near(line.from.y, line.to.y) && !near(line.from.x, line.to.x))
      result.push_back(line);
  return result;
}

void zoom_arrow_starts_at_the_tripped_threshold_and_reaches_the_wanted_edge() {
  Camera camera(unlimited_zoom_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  const auto follower = camera.tracker.get_live_box(1);
  const BBox rest = camera.frame();
  const auto rest_band = follower->get_grow_shrink_wh(rest);
  // Ask for three grow thresholds more width: past the band, and near enough that the wanted edge is drawn where it is.
  const float scale = camera.applied.living_boxes[1].scale_dest_width;
  const BBox wider = centered(4000, 1500, (rest.width() + 3 * rest_band.grow_width) / scale, 300);
  camera.step(wider);
  camera.step(wider);
  const BBox frame = camera.frame();
  expect(frame.width() > rest.width(), "the frame is growing");
  const auto band = follower->get_grow_shrink_wh(frame);
  const auto drawing = camera.draw();
  const float outer = frame.right + band.grow_width / 2;
  const auto shafts = shafts_from(drawing, outer);
  expect(!shafts.empty(), "the arrow starts at the grow threshold that tripped");
  float wanted = 0;
  for (const auto& line : of(drawing.lines, Part::kZoomWanted))
    if (line.from.x > frame.right)
      wanted = line.from.x;
  const auto trace = follower->get_trace();
  expect(
      near(wanted, frame.right + (trace.destination.width() - frame.width()) / 2, 0.05F),
      "the wanted edge is drawn where it is in this script");
  for (const auto& handle : of(drawing.rects, Part::kZoomWanted))
    expect(handle.fill.r > 200, "a wanted edge drawn where it is has a white handle");
  expect(near(shafts[0].to.x, wanted, 1.0F), "the arrow tip sits on the wanted edge");
  // The same travel in the engine's terms: this speed for the frames that remain.
  const int frames = static_cast<int>(camera.applied.living_boxes[1].resizing_time_to_dest_speed_limit_frames);
  expect(
      near(shafts[0].to.x - outer, follower->get_resizing_state().current_speed_w / 2 * (frames - 1), 0.05F),
      "the arrow is the edge's speed times the frames that remain");
}

void a_far_wanted_edge_is_held_near_the_frame() {
  Camera camera(unlimited_zoom_config());
  camera.settle(centered(4000, 1500, 2600, 300));
  // The play region takes a much smaller size at once, and the frame wants to follow it.
  camera.step(centered(4000, 1500, 600, 300));
  const auto follower = camera.tracker.get_live_box(1);
  const BBox frame = camera.frame();
  const auto band = follower->get_grow_shrink_wh(frame);
  const auto trace = follower->get_trace();
  const auto drawing = camera.draw();
  int checked = 0;
  for (const auto& handle : of(drawing.rects, Part::kZoomWanted)) {
    const Point at = handle.box.center();
    // A handle on a side edge sits at mid-height, one on the top or bottom at mid-width.
    const bool side = near(at.y, frame.center().y, 0.05F) && !near(at.x, frame.center().x, 1.0F);
    const float want =
        side ? (trace.destination.width() - frame.width()) / 2 : (trace.destination.height() - frame.height()) / 2;
    const float reach = 4 *
        std::max(
                            {(side ? band.grow_width : band.grow_height) / 2,
                             (side ? band.shrink_width : band.shrink_height) / 2,
                             frame.width() * 0.006F});
    if (std::abs(want) <= reach)
      continue;
    ++checked;
    expect(handle.fill.r < 200, "a wanted edge further away than it is drawn has a grey handle");
    const float edge = side ? (at.x < frame.center().x ? frame.left : frame.right)
                            : (at.y < frame.center().y ? frame.top : frame.bottom);
    expect(
        near(std::abs((side ? at.x : at.y) - edge), reach, 0.05F), "it is drawn four strip halves from the frame edge");
  }
  expect(checked >= 2, "this script has a wanted edge far from the frame");
}

void zoom_shrinking_marks_the_inner_threshold() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 2600, 300));
  const float width_before = camera.frame().width();
  // The play closes up: the wanted edge crosses the inner threshold and the frame shrinks, slowly at
  // first. Wait until it shrinks fast enough for its arrow to be drawn.
  const auto follower = camera.tracker.get_live_box(1);
  for (int i = 0; i < 300 && !(follower->get_resizing_state().current_speed_w < -20.0F); ++i)
    camera.step(centered(4000, 1500, 1400, 300));
  const BBox frame = camera.frame();
  const float speed = follower->get_resizing_state().current_speed_w;
  expect(frame.width() < width_before && speed < -20.0F, "the frame is shrinking");
  const auto band = follower->get_grow_shrink_wh(frame);
  const auto drawing = camera.draw();
  expect(of(drawing.lines, Part::kZoomHold).empty(), "no locked corners while shrinking");
  int heavy_inner = 0, heavy_outer = 0;
  for (const auto& line : of(drawing.lines, Part::kZoomThreshold)) {
    // A crossed threshold is a heavy line over its halo; count the line.
    if (!near(line.width, 4.0F))
      continue;
    const bool inner = near(line.from.x, frame.left + band.shrink_width / 2, 0.05F) ||
        near(line.from.x, frame.right - band.shrink_width / 2, 0.05F);
    heavy_inner += inner;
    heavy_outer += !inner;
  }
  expect(
      heavy_inner == 2 && heavy_outer == 0,
      "shrinking draws the inner threshold heavy on both edges, and not the outer");
  // The arrows start at the inner threshold and point into the frame.
  const float inner = frame.right - band.shrink_width / 2;
  const auto shafts = shafts_from(drawing, inner);
  expect(!shafts.empty(), "the shrink arrow starts at the inner threshold");
  const int frames = static_cast<int>(camera.applied.living_boxes[1].resizing_time_to_dest_speed_limit_frames);
  expect(
      shafts[0].to.x < inner && near(shafts[0].to.x - inner, speed / 2 * (frames - 1), 0.05F),
      "it points inward by the edge's speed times the frames that remain");
}

// The strips of a drawing, split by the edges they lie along.
struct Strips {
  std::vector<BBox> sides; // along the left and right edges
  std::vector<BBox> ends; // along the top and bottom edges
};

Strips strips_of(const overlay::Drawing& drawing, const BBox& frame) {
  Strips strips;
  for (const auto& strip : of(drawing.rects, Part::kZoomBand)) {
    if (near(strip.box.top, frame.top) && near(strip.box.bottom, frame.bottom))
      strips.sides.push_back(strip.box);
    else if (near(strip.box.left, frame.left) && near(strip.box.right, frame.right))
      strips.ends.push_back(strip.box);
    else
      throw std::runtime_error("a zoom strip runs the full length of an edge");
  }
  return strips;
}

// Drive marks and heavy thresholds, counted by the edges they lie along.
struct Driven {
  int sides{0};
  int ends{0};
};

Driven driven_of(const overlay::Drawing& drawing, const BBox& frame, Part part, float min_width) {
  Driven driven;
  for (const auto& line : of(drawing.lines, part)) {
    if (line.width < min_width)
      continue;
    if (near(line.from.x, line.to.x) && near(std::abs(line.to.y - line.from.y), frame.height(), 0.05F))
      ++driven.sides;
    else if (near(line.from.y, line.to.y) && near(std::abs(line.to.x - line.from.x), frame.width(), 0.05F))
      ++driven.ends;
  }
  return driven;
}

// The engine grows the frame when either axis wants more than its grow
// threshold, and shrinks it only when both want less than their shrink
// thresholds. Its thresholds differ by axis: 5% of the width and 10% of the
// height to grow, 8% and 10% to shrink. With a play as wide as the frame is,
// growth is the width's to start and a shrink is the height's to allow.
void zoom_thresholds_are_drawn_on_the_axes_that_decide() {
  Camera camera(make_config());
  // 16:9 skaters: the wanted frame has the frame's own shape.
  const auto shaped = [](float scale) { return centered(4000, 1500, 1600 * scale, 900 * scale); };
  camera.settle(shaped(1.0F));
  const auto follower = camera.tracker.get_live_box(1);
  {
    const BBox frame = camera.frame();
    const auto band = follower->get_grow_shrink_wh(frame);
    expect(
        near(band.grow_width / frame.width(), 0.05F, 1e-4F) && near(band.grow_height / frame.height(), 0.10F, 1e-4F) &&
            near(band.shrink_width / frame.width(), 0.08F, 1e-4F) &&
            near(band.shrink_height / frame.height(), 0.10F, 1e-4F),
        "the engine's thresholds differ by axis");
    const auto drawing = camera.draw();
    const Strips strips = strips_of(drawing, frame);
    expect(strips.sides.size() == 2 && strips.ends.size() == 2, "the two thresholds are on different axes");
    // The grow threshold is on the width: from each side edge outward.
    expect(
        near(strips.sides[0].right, frame.left) && near(strips.sides[0].left, frame.left - band.grow_width / 2) &&
            near(strips.sides[1].left, frame.right) && near(strips.sides[1].right, frame.right + band.grow_width / 2),
        "the grow threshold is drawn on the axis nearer to growing");
    // The shrink threshold is on the height: from the top and bottom edges inward.
    expect(
        near(strips.ends[0].top, frame.top) && near(strips.ends[0].bottom, frame.top + band.shrink_height / 2) &&
            near(strips.ends[1].bottom, frame.bottom) &&
            near(strips.ends[1].top, frame.bottom - band.shrink_height / 2),
        "the shrink threshold is drawn on the axis that is holding the size up");
    expect(of(drawing.lines, Part::kZoomHold).size() == 8, "the size is at rest");
  }

  // The play closes up enough for the width to want a smaller frame, but not the height: the size holds.
  camera.settle(shaped(0.86F));
  {
    const BBox frame = camera.frame();
    const auto band = follower->get_grow_shrink_wh(frame);
    const auto trace = follower->get_trace();
    expect(
        trace.destination.width() - frame.width() < -band.shrink_width &&
            trace.destination.height() - frame.height() > -band.shrink_height,
        "the width is past its shrink threshold and the height is not");
    const auto drawing = camera.draw();
    expect(of(drawing.lines, Part::kZoomHold).size() == 8, "one axis alone does not shrink the frame");
    const Strips strips = strips_of(drawing, frame);
    expect(
        strips.ends.size() == 2 && near(strips.ends[0].top, frame.top) &&
            near(strips.ends[0].bottom, frame.top + band.shrink_height / 2),
        "the shrink threshold stays on the axis that is holding out");
    expect(
        driven_of(drawing, frame, Part::kZoomThreshold, 4.0F).sides == 0,
        "a threshold that moves nothing is not heavy");
  }

  // Closer still: both axes want less, and the frame shrinks at the pace of the axis that wants it less.
  const float before = camera.frame().width();
  for (int i = 0; i < 300 && !camera.history.boxes()[1].resized; ++i)
    camera.step(shaped(0.80F));
  camera.step(shaped(0.80F));
  {
    const BBox frame = camera.frame();
    const auto& state = follower->get_resizing_state();
    expect(frame.width() < before && camera.history.boxes()[1].resized, "the frame is shrinking");
    expect(state.current_speed_w < kAspect * state.current_speed_h, "the height shrinks less than the width");
    const auto drawing = camera.draw();
    const Driven drive = driven_of(drawing, frame, Part::kZoomDrive, 5.0F);
    expect(drive.ends == 2 && drive.sides == 0, "the axis that shrinks less is marked as setting the size");
    const Driven heavy = driven_of(drawing, frame, Part::kZoomThreshold, 4.0F);
    expect(heavy.ends > 0 && heavy.sides == 0, "its shrink threshold is the heavy one");
    expect(of(drawing.lines, Part::kZoomHold).empty(), "no locked corners while shrinking");
  }

  // A play a little taller than the frame, growing: the width still trips first.
  Camera tall(make_config());
  const auto taller = [](float scale) { return centered(4000, 1500, 1600 * scale, 915 * scale); };
  tall.settle(taller(1.0F));
  const auto frame_box = tall.tracker.get_live_box(1);
  {
    const auto trace = frame_box->get_trace();
    expect(trace.destination.height() * kAspect > trace.destination.width(), "the wanted frame is taller than 16:9");
  }
  const float small = tall.frame().width();
  for (int i = 0; i < 300 && !tall.history.boxes()[1].resized; ++i)
    tall.step(taller(1.035F));
  tall.step(taller(1.035F));
  {
    const BBox frame = tall.frame();
    const auto band = frame_box->get_grow_shrink_wh(frame);
    const auto trace = frame_box->get_trace();
    const auto& state = frame_box->get_resizing_state();
    expect(frame.width() > small && tall.history.boxes()[1].resized, "the frame is growing");
    expect(
        trace.destination.width() - frame.width() > band.grow_width &&
            trace.destination.height() - frame.height() < band.grow_height,
        "the width is past its grow threshold and the height is not");
    expect(state.current_speed_w > 0 && std::abs(state.current_speed_h) < 1e-3F, "the engine grows the width");
    const auto drawing = tall.draw();
    const Driven drive = driven_of(drawing, frame, Part::kZoomDrive, 5.0F);
    expect(drive.sides == 2 && drive.ends == 0, "the width is marked as setting the size");
    const Driven heavy = driven_of(drawing, frame, Part::kZoomThreshold, 4.0F);
    expect(heavy.sides > 0 && heavy.ends == 0, "its grow threshold is the heavy one");
  }
}

// While the size changes, the axis that sets it is the one drawn, even when the other is further past its
// threshold: here the width may hardly grow, so the height sets the pace.
void the_axis_that_sets_the_size_is_drawn_while_it_changes() {
  PlayTrackerConfig config = make_config();
  config.living_boxes[1].max_speed_w = 1;
  Camera camera(config);
  const auto shaped = [](float scale) { return centered(4000, 1500, 1600 * scale, 900 * scale); };
  camera.settle(shaped(1.0F));
  const auto follower = camera.tracker.get_live_box(1);
  for (int i = 0; i < 300 && !(follower->get_resizing_state().current_speed_h > 3.0F); ++i)
    camera.step(shaped(1.25F));
  const BBox frame = camera.frame();
  const auto band = follower->get_grow_shrink_wh(frame);
  const auto trace = follower->get_trace();
  const auto& state = follower->get_resizing_state();
  const float past_width = (trace.destination.width() - frame.width() - band.grow_width) / frame.width();
  const float past_height = (trace.destination.height() - frame.height() - band.grow_height) / frame.height();
  expect(past_width > past_height && past_height > 0, "both axes are past their grow thresholds, the width further");
  expect(
      camera.history.boxes()[1].resized && kAspect * state.current_speed_h > state.current_speed_w &&
          state.current_speed_w > 0,
      "the height grows the frame more than the width does");
  const auto drawing = camera.draw();
  const Strips strips = strips_of(drawing, frame);
  bool outer_on_ends = false;
  for (const auto& strip : strips.ends)
    outer_on_ends |= strip.top < frame.top - 1.0F || strip.bottom > frame.bottom + 1.0F;
  bool outer_on_sides = false;
  for (const auto& strip : strips.sides)
    outer_on_sides |= strip.left < frame.left - 1.0F || strip.right > frame.right + 1.0F;
  expect(outer_on_ends && !outer_on_sides, "the grow threshold is drawn on the axis that is growing the frame");
  const Driven drive = driven_of(drawing, frame, Part::kZoomDrive, 5.0F);
  expect(drive.ends == 2 && drive.sides == 0, "the height is marked as setting the size");
  const Driven heavy = driven_of(drawing, frame, Part::kZoomThreshold, 4.0F);
  expect(heavy.ends > 0 && heavy.sides == 0, "its grow threshold is the heavy one");
}

void zoom_band_follows_a_live_threshold_change() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  const BBox frame = camera.frame();
  const float before = of(camera.draw().rects, Part::kZoomBand)[0].box.right;
  camera.tracker.get_live_box(1)->set_resizing_shrink_thresholds(0.3F, 0.3F);
  const float after = of(camera.draw().rects, Part::kZoomBand)[0].box.right;
  expect(near(after, frame.left + frame.width() * 0.3F / 2), "the strip shows the live shrink threshold");
  expect(after > before, "a wider dead band is a wider strip");
}

void pan_zones_are_the_engine_distances() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  const auto follower = camera.tracker.get_live_box(1);
  const auto sizes = follower->get_sticky_translation_sizes();
  auto drawing = camera.draw();
  const auto freeze = of(drawing.circles, Part::kPanFreezeZone);
  const auto release = of(drawing.circles, Part::kPanReleaseZone);
  expect(freeze.size() == 1 && release.size() == 1, "one freeze zone and one release zone");
  expect(
      near(freeze[0].radius, std::get<0>(sizes)) && near(release[0].radius, std::get<1>(sizes)),
      "zones are drawn at the distances the freeze test uses");
  const Point center = camera.frame().center();
  expect(near(freeze[0].center.x, center.x) && near(freeze[0].center.y, center.y), "zones sit on the frame centre");
  expect(follower->get_translation_state().translation_is_frozen, "a settled camera holds");
  expect(release[0].fill.a > 0 && freeze[0].fill.a == 0, "holding lights the release zone");
  expect(of(drawing.lines, Part::kPanSpeed).empty(), "a held pan has no speed arrow");

  const auto target = of(drawing.circles, Part::kPanTarget);
  const auto trace = follower->get_trace();
  expect(
      !target.empty() && near(target[0].center.x, trace.pan_target.x) && near(target[0].center.y, trace.pan_target.y),
      "the target is the point the freeze test measured");

  // A target that has moved, but not out of the release zone: the engine builds up a speed it does
  // not apply while it holds, and no arrow is drawn for it.
  const float nudge = std::get<1>(sizes) * 0.8F;
  for (int i = 0; i < 12; ++i)
    camera.step(centered(4000 + nudge, 1500, 1200, 300));
  {
    const auto& state = follower->get_translation_state();
    const int frames = static_cast<int>(camera.applied.living_boxes[1].time_to_dest_speed_limit_frames);
    expect(state.translation_is_frozen, "the pan still holds inside the release zone");
    expect(
        std::abs(state.current_speed_x) * (frames - 1) > camera.frame().width() * 0.006F * 4,
        "the held pan carries a speed long enough to draw");
    expect(of(camera.draw().lines, Part::kPanSpeed).empty(), "a speed the held pan does not apply has no arrow");
  }

  // The play moves away: the pan releases, and the freeze zone becomes the live one.
  for (int i = 0; i < 60 && follower->get_translation_state().translation_is_frozen; ++i)
    camera.step(centered(5200, 1500, 1200, 300));
  camera.step(centered(5200, 1500, 1200, 300));
  camera.step(centered(5200, 1500, 1200, 300));
  drawing = camera.draw();
  expect(!follower->get_translation_state().translation_is_frozen, "the pan released");
  expect(
      of(drawing.circles, Part::kPanFreezeZone)[0].fill.a > 0 &&
          of(drawing.circles, Part::kPanReleaseZone)[0].fill.a == 0,
      "moving lights the freeze zone");
  expect(!of(drawing.lines, Part::kPanSpeed).empty(), "a moving pan has a speed arrow");
}

void pan_zone_shape_follows_the_measure() {
  const Point center{1000.0F, 500.0F};
  // A multiple of plain distance is a circle of the offsets it puts at the size.
  const auto doubled = [](const hm::PointDiff& offset) { return 2.0F * hm::norm(offset); };
  const auto circle = overlay::PanZoneShape(doubled, center, 300.0F);
  expect(near(circle.radius, 150.0F) && circle.outline.empty(), "a round measure is a circle");

  // A measure that counts vertical distance double is an ellipse half as tall as it is wide.
  const auto tall = [](const hm::PointDiff& offset) {
    return std::sqrt(offset.dx * offset.dx + 4.0F * offset.dy * offset.dy);
  };
  const auto ellipse = overlay::PanZoneShape(tall, center, 300.0F);
  expect(ellipse.radius == 0.0F && ellipse.outline.size() == 32, "any other measure is a sampled outline");
  float widest = 0, tallest = 0;
  for (const auto& point : ellipse.outline) {
    expect(near(tall(point - center), 300.0F, 0.05F), "every outline point is at the zone's distance");
    widest = std::max(widest, std::abs(point.x - center.x));
    tallest = std::max(tallest, std::abs(point.y - center.y));
  }
  expect(near(widest, 300.0F, 0.05F) && near(tallest, 150.0F, 0.05F), "the outline has the measure's shape");

  const auto none = overlay::PanZoneShape(doubled, center, 0.0F);
  expect(none.radius == 0.0F && none.outline.empty(), "no size, no zone");
  const auto flat = [](const hm::PointDiff& offset) { return std::abs(offset.dx); };
  const auto open = overlay::PanZoneShape(flat, center, 300.0F);
  expect(open.radius == 0.0F && open.outline.empty(), "a measure that is zero in some direction has no zone to draw");
}

void pan_arrow_reaches_the_target_when_time_to_destination_limits_it() {
  PlayTrackerConfig config = make_config();
  // With no other limit in the way, the speed is the distance over the frames.
  for (auto& box : config.living_boxes) {
    box.max_speed_x = 5000;
    box.max_accel_x = 5000;
    box.sticky_sizing = false;
    box.resizing_enabled = false;
  }
  config.living_boxes[0].time_to_dest_speed_limit_frames = 1;
  Camera camera(config);
  camera.settle(centered(3000, 1500, 1200, 300), 50);
  camera.step(centered(5000, 1500, 1200, 300));
  camera.step(centered(5000, 1500, 1200, 300));
  const auto drawing = camera.draw();
  const auto arrow = of(drawing.lines, Part::kPanSpeed);
  const auto target = of(drawing.circles, Part::kPanTarget);
  expect(!arrow.empty() && !target.empty(), "arrow and target are drawn");
  // The shaft is the last unhaloed line before the head strokes; its end is the tip.
  float tip = 0;
  const Point center = camera.frame().center();
  for (const auto& line : arrow)
    if (near(line.from.x, center.x) && near(line.from.y, center.y))
      tip = line.to.x;
  expect(near(tip, target[0].center.x, 1.0F), "the arrow tip sits on the target");
}

void hard_stops_are_marked_and_fade() {
  Camera camera(make_config());
  camera.settle(centered(3000, 1500, 1200, 300));
  int first = -1, last = -1, previous_alpha = 256;
  bool fading = true;
  for (int frame = 0; frame < 200; ++frame) {
    camera.step(centered(4200, 1500, 1200, 300));
    const auto stops = of(camera.draw().lines, Part::kHardStop);
    if (stops.empty()) {
      if (first >= 0 && last < 0) {
        last = frame;
        expect(camera.history.boxes()[1].stops.empty(), "a faded stop is forgotten at once");
      }
      continue;
    }
    expect(last < 0, "one stop in this script");
    if (first < 0) {
      first = frame;
      // The pan was horizontal, so the bar stands across it, ahead of where the frame stopped.
      const Point stopped = camera.frame().center();
      expect(
          near(stops[0].from.x, stops[0].to.x) && stops[0].from.x > stopped.x &&
              near((stops[0].from.y + stops[0].to.y) / 2, stopped.y, 0.05F),
          "the bar stands across the direction of travel, ahead of the stop");
    }
    fading &= stops[0].color.a < previous_alpha;
    previous_alpha = stops[0].color.a;
  }
  expect(first > 0, "freezing a moving pan is marked as a hard stop");
  expect(last - first == overlay::kHardStopFrames, "the mark lasts its fade");
  expect(fading, "the mark fades every frame");
  expect(camera.tracker.get_live_box(1)->get_translation_state().translation_is_frozen, "the pan had frozen");
}

void a_hard_stop_of_the_play_region_is_marked_too() {
  Camera camera(make_config());
  camera.settle(centered(3000, 1500, 1200, 300));
  for (int i = 0; i < 12; ++i)
    camera.step(centered(5000, 1500, 1200, 300));
  const auto fast = camera.tracker.get_live_box(0);
  expect(fast->get_translation_state().current_speed_x > 20, "the play region is moving");
  expect(of(camera.draw().lines, Part::kHardStop).empty(), "nothing has stopped hard yet");
  const Point before = fast->bounding_box().center();
  // The detector's own speed cut, at its harshest: all of the play region's speed at once.
  fast->scale_speed(0.0F, std::nullopt);
  camera.step(centered(5000, 1500, 1200, 300));
  expect(camera.history.boxes()[0].stops.size() == 1, "the play region's hard stop is recorded");
  expect(camera.history.boxes()[1].stops.empty(), "the Program frame did not stop");
  const auto stops = of(camera.draw().lines, Part::kHardStop);
  expect(stops.size() == 1, "the play region's hard stop is drawn");
  expect(
      near(stops[0].from.x, stops[0].to.x) && stops[0].from.x > before.x &&
          near((stops[0].from.y + stops[0].to.y) / 2, before.y, 0.05F),
      "the bar stands where the play region stopped, across its travel");
}

void brake_ramp_is_one_tick_per_promised_frame() {
  Camera camera(make_config());
  camera.settle(centered(3000, 1500, 1200, 300));
  // Get the fast box moving, then ask it to brake over six frames.
  for (int i = 0; i < 12; ++i)
    camera.step(centered(5000, 1500, 1200, 300));
  const auto fast = camera.tracker.get_live_box(0);
  const float origin = fast->bounding_box().center().x;
  const float speed = fast->get_translation_state().current_speed_x;
  expect(speed > 5, "the fast box is moving");
  fast->begin_stop_delay(6, std::nullopt);
  camera.step(centered(5000, 1500, 1200, 300));
  const auto& brake = camera.history.boxes()[0].brakes[0];
  expect(brake.active && brake.frames == 6 && near(brake.speed, speed, 0.01F), "the brake is followed from its start");
  const auto plan = of(camera.draw().lines, Part::kBrakePlan);
  // Five ticks, then the resting line with its halo.
  expect(plan.size() == 7, "one mark per promised frame");
  // A linear ramp to zero over six frames travels 2.5 frames of the entry speed.
  expect(near(plan.back().from.x, origin + 2.5F * speed, 0.05F), "the resting line is where the ramp ends");
  float previous = 1e9F;
  for (size_t i = 0; i + 2 < plan.size(); ++i) {
    const float height = std::abs(plan[i].to.y - plan[i].from.y);
    expect(height < previous, "ticks shrink with the promised speed");
    previous = height;
  }
  expect(of(camera.draw().lines, Part::kBrakeSpeed).size() == 2, "the actual speed is drawn on the box");
  for (int i = 0; i < 8; ++i)
    camera.step(centered(5000, 1500, 1200, 300));
  expect(of(camera.draw().lines, Part::kBrakePlan).empty(), "a finished brake is not drawn");
}

// Six skaters in a row. The first `moving` of them skate right at `speed`.
void skate(Camera& camera, size_t frame, size_t moving, float speed) {
  std::vector<size_t> ids;
  std::vector<BBox> boxes;
  for (size_t i = 0; i < 6; ++i) {
    const float left = 2000.0F + 200.0F * i + (i < moving ? speed * frame : 0.0F);
    ids.push_back(i + 1);
    boxes.emplace_back(left, 1400, left + 40, 1520);
  }
  camera.step(ids, boxes);
}

void vote_shows_the_count_against_the_required_share() {
  PlayTrackerConfig config = make_config();
  config.min_tracked_players = 4;
  config.play_detector.min_considered_group_velocity = 3.0F;
  Camera camera(config);
  size_t frame = 0;
  for (; frame < 30; ++frame)
    skate(camera, frame, 4, 5.0F);
  auto drawing = camera.draw();
  const auto& detection = *camera.results.play_detection;
  expect(detection.moving_right == 4 && detection.breakaway_target_bbox.has_value(), "four of six make a breakaway");
  // Four counted skaters, a shaft and a barb each; the two standing ones draw nothing.
  const auto motions = of(drawing.lines, Part::kSkaterMotion);
  expect(motions.size() == 8, "each counted skater gets an arrow");
  const auto fills = of(drawing.rects, Part::kVote);
  const auto notches = of(drawing.lines, Part::kVoteThreshold);
  expect(fills.size() == 1 && notches.size() == 4, "one direction voted; two haloed notches");
  // The bar's track: its middle is no votes and each end is the whole group.
  const auto extent = [](const overlay::Drawing& from) {
    // The first two lines are the track's halo and the track.
    const auto track = of(from.lines, Part::kVote)[1];
    return std::pair<float, float>{(track.from.x + track.to.x) / 2, (track.to.x - track.from.x) / 2};
  };
  float middle = extent(drawing).first, half = extent(drawing).second;
  expect(half > 0, "the bar has a width");
  expect(
      near(notches[1].from.x, middle + half * 0.5F, 0.05F) && near(notches[3].from.x, middle - half * 0.5F, 0.05F),
      "the notches mark the required share on both sides");
  expect(
      near(fills[0].box.left, middle, 0.05F) && near(fills[0].box.right, middle + half * 4.0F / 6.0F, 0.05F),
      "the bar is the share of the group that counts");
  expect(
      fills[0].fill.r == motions[0].color.r && fills[0].fill.g == motions[0].color.g &&
          fills[0].fill.b == motions[0].color.b,
      "a winning share is drawn like the skaters that count");
  expect(!of(drawing.circles, Part::kBreakawayLeader).empty(), "the leading skater is ringed");
  expect(!of(drawing.lines, Part::kBreakawayTarget).empty(), "the target shift is drawn");
  // The detector gave the play region a catch-up window, and it is drawn like the breakaway.
  expect(camera.tracker.get_live_box(0)->get_translation_state().nonstop_delay.value_or(0) != 0, "catch-up is running");
  const auto chasing = of(drawing.rects, Part::kPlayRegion).back();
  expect(
      chasing.color.r == motions[0].color.r && chasing.color.g == motions[0].color.g &&
          chasing.color.b == motions[0].color.b,
      "the play region is pink while its catch-up window runs");

  // Require more of the group than is moving: the notch moves out and the vote loses.
  camera.tracker.set_breakaway_detection(3.0F, 0.8F, 0.3F, 2.0F, 2);
  skate(camera, frame++, 4, 5.0F);
  drawing = camera.draw();
  middle = extent(drawing).first;
  half = extent(drawing).second;
  const auto moved = of(drawing.lines, Part::kVoteThreshold);
  expect(near(moved[1].from.x, middle + half * 0.8F, 0.05F), "the notch follows the live setting");
  const auto losing = of(drawing.rects, Part::kVote);
  expect(losing.size() == 1 && losing[0].fill.r != motions[0].color.r, "a share short of the notch is not highlighted");
  expect(of(drawing.circles, Part::kBreakawayLeader).empty(), "no breakaway, no ring");
  // The catch-up window runs out a few frames after the last breakaway.
  for (int i = 0; i < 5; ++i)
    skate(camera, frame++, 4, 5.0F);
  expect(camera.tracker.get_live_box(0)->get_translation_state().nonstop_delay.value_or(0) == 0, "catch-up has ended");
  const auto calm = of(camera.draw().rects, Part::kPlayRegion).back();
  expect(calm.color.r != motions[0].color.r, "the play region is white again after its catch-up window");

  // Raise the speed a skater needs to count above what they skate at.
  camera.tracker.set_breakaway_detection(8.0F, 0.5F, 0.3F, 2.0F, 2);
  skate(camera, frame++, 4, 5.0F);
  drawing = camera.draw();
  expect(of(drawing.rects, Part::kVote).empty(), "nobody counts, so the bar is empty");
  expect(of(drawing.lines, Part::kSkaterMotion).size() == 4, "skaters too slow to count get a plain line");
}

void vote_needs_more_than_the_share_and_enough_skaters() {
  PlayTrackerConfig config = make_config();
  config.min_tracked_players = 4;
  config.play_detector.min_considered_group_velocity = 3.0F;
  config.play_detector.group_ratio_threshold = 0.5F;
  {
    // Exactly the share: three of six. The engine asks for more than the share.
    Camera camera(config);
    for (size_t frame = 0; frame < 30; ++frame)
      skate(camera, frame, 3, 5.0F);
    const auto& detection = *camera.results.play_detection;
    expect(
        detection.moving_right == 3 && !detection.breakaway_target_bbox.has_value(),
        "half the group is not a breakaway");
    const auto drawing = camera.draw();
    const auto fills = of(drawing.rects, Part::kVote);
    const auto arrows = of(drawing.lines, Part::kSkaterMotion);
    expect(
        fills.size() == 1 && !arrows.empty() && fills[0].fill.r != arrows[0].color.r,
        "a share that only reaches the notch is not highlighted");
  }
  {
    // Every skater moves, but three are too few to vote.
    Camera camera(config);
    for (size_t frame = 0; frame < 30; ++frame) {
      std::vector<size_t> ids;
      std::vector<BBox> boxes;
      for (size_t i = 0; i < 3; ++i) {
        const float left = 2000.0F + 200.0F * i + 5.0F * frame;
        ids.push_back(i + 1);
        boxes.emplace_back(left, 1400, left + 40, 1520);
      }
      camera.step(ids, boxes);
    }
    const auto& detection = *camera.results.play_detection;
    expect(detection.moving_right == 3 && detection.motions.size() == 3, "all three count");
    expect(!detection.breakaway_target_bbox.has_value(), "three skaters cannot make a breakaway");
    const auto drawing = camera.draw();
    const auto fills = of(drawing.rects, Part::kVote);
    const auto arrows = of(drawing.lines, Part::kSkaterMotion);
    expect(
        fills.size() == 1 && !arrows.empty() && fills[0].fill.r != arrows[0].color.r,
        "a full share from too few skaters is not highlighted");
    const auto notches = of(drawing.lines, Part::kVoteThreshold);
    expect(notches.size() == 2 && notches[0].color.a < 255, "the notches are greyed out, without a halo");
  }
}

// The engine reports whether it ran the freeze test for a box. It does not for
// a box in a nonstop window. The breakaway detector gives that window to the
// play region, which has no hold, so the follower is put in one here by hand.
void a_skipped_freeze_test_lights_neither_zone() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  camera.tracker.get_live_box(1)->adjust_speed(1.0F, std::nullopt, 2.0F, /*nonstop_delay=*/3);
  camera.step(centered(4000, 1500, 1200, 300));
  expect(!camera.tracker.get_live_box(1)->get_trace().pan_hold_tested, "the engine skipped the freeze test");
  const auto drawing = camera.draw();
  expect(
      of(drawing.circles, Part::kPanFreezeZone)[0].fill.a == 0 &&
          of(drawing.circles, Part::kPanReleaseZone)[0].fill.a == 0,
      "neither zone is live while the freeze test is skipped");
}

void cluster_boxes_are_drawn_translucent() {
  PlayTrackerConfig config = make_config();
  config.min_tracked_players = 4;
  Camera camera(config);
  for (size_t frame = 0; frame < 5; ++frame)
    skate(camera, frame, 0, 0.0F);
  size_t expected = 0;
  for (const auto& [count, box] : camera.results.cluster_boxes)
    expected += box.width() > 0 && box.height() > 0;
  expect(expected > 0, "six skaters are clustered");
  const auto clusters = of(camera.draw().rects, Part::kCluster);
  expect(clusters.size() == expected, "one box per cluster count");
  for (const auto& cluster : clusters) {
    bool matches = false;
    for (const auto& [count, box] : camera.results.cluster_boxes)
      matches |= same(cluster.box, box);
    expect(matches, "a cluster box is drawn where the engine put it");
    expect(
        cluster.fill.r == 128 && cluster.fill.g == 128 && cluster.fill.b == 128 && cluster.fill.a == 75 &&
            near(cluster.border, 1.0F) && cluster.color.r == 0 && cluster.color.a == 255,
        "cluster boxes keep their translucent grey fill and thin black edge");
  }
}

void edge_speed_allowance_follows_the_setting() {
  Camera plain(make_config());
  plain.settle(centered(4000, 1500, 1200, 300));
  expect(of(plain.draw().lines, Part::kEdgeSpeed).empty(), "no tent while edge scaling is off");

  PlayTrackerConfig config = make_config();
  config.living_boxes[1].dynamic_acceleration_scaling = 0.6F;
  Camera camera(config);
  camera.settle(centered(4000, 1500, 1200, 300));
  const BBox frame = camera.frame();
  const auto tent = of(camera.draw().lines, Part::kEdgeSpeed);
  // Two shoulders, two roof lines, the base, and the bar.
  expect(tent.size() == 6, "the tent is drawn while edge scaling is on");
  const float height = frame.height() * 0.07F;
  const float shoulder = std::abs(tent[0].to.y - tent[0].from.y);
  expect(near(shoulder, height * 0.4F, 0.05F), "the shoulders are one minus the edge scaling");
  const auto& bar = tent.back();
  const float allowed = camera.tracker.get_live_box(1)->get_translation_state().last_arena_edge_center_position_scale;
  expect(
      near(std::abs(bar.to.y - bar.from.y), height * std::min(allowed, 1.0F), 0.05F),
      "the bar is as tall as the share of its limits the frame has");
  const float left = frame.center().x - frame.width() * 0.16F / 2;
  expect(
      near(bar.from.x, left + frame.width() * 0.16F * (frame.center().x - kArena.left) / kArena.width(), 0.05F),
      "the bar stands where the frame is along the rink");
}

void a_size_at_its_limit_is_marked() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  expect(of(camera.draw().rects, Part::kPinnedEdge).empty(), "a size inside its limits has no mark");
  // A tight group wants a frame smaller than the smallest this follower is allowed.
  PlayTrackerConfig config = make_config();
  config.living_boxes[1].min_width = 640;
  config.living_boxes[1].min_height = 360;
  Camera small(config);
  small.settle(centered(4000, 1500, 70, 95));
  const BBox frame = small.frame();
  const auto& limits = small.applied.living_boxes[1];
  expect(
      frame.width() <= limits.min_width + 0.5F || frame.height() <= limits.min_height + 0.5F,
      "the frame is at its smallest: " + std::to_string(frame.width()) + " x " + std::to_string(frame.height()));
  const auto drawing = small.draw();
  const auto limit = of(drawing.rects, Part::kPinnedEdge);
  expect(
      limit.size() == 1 && limit[0].box.left > frame.left && limit[0].box.right < frame.right &&
          limit[0].box.top > frame.top && limit[0].box.bottom < frame.bottom,
      "a size at its limit gets a rectangle just inside the frame");
  // The engine keeps asking for a smaller frame and keeps a speed it cannot apply. The frame is not
  // changing size, and it is drawn that way.
  const auto& state = small.tracker.get_live_box(1)->get_resizing_state();
  expect(
      state.current_speed_w < -1e-3F || state.current_speed_h < -1e-3F,
      "the engine still has a shrinking speed at the smallest size");
  expect(!small.history.boxes()[1].resized, "the frame's size is not changing");
  expect(of(drawing.lines, Part::kZoomHold).size() == 8, "a size held at its limit is at rest");
  expect(of(drawing.lines, Part::kZoomDrive).empty(), "nothing is marked as moving a size held at its limit");
  for (const auto& line : of(drawing.lines, Part::kZoomThreshold))
    expect(line.width < 3, "no threshold is drawn as moving a size held at its limit");
}

void replaced_crop_and_pinned_edges() {
  Camera camera(make_config());
  camera.settle(centered(4000, 1500, 1200, 300));
  expect(of(camera.draw().lines, Part::kPinnedEdge).empty(), "nothing is pinned at centre ice");
  // Rink-aware framing replaces the published crop but not the camera's own box.
  const BBox native = camera.frame();
  camera.results.tracking_boxes.back() = BBox(native.left + 50, native.top, native.right + 50, native.bottom);
  const auto drawing = camera.draw();
  const auto crop = of(drawing.rects, Part::kProgramCrop);
  expect(!crop.empty() && same(crop.back().box, camera.results.tracking_boxes.back()), "the replaced crop is drawn");
  expect(same(of(drawing.rects, Part::kProgramFrame).back().box, native), "and so is the camera's own box");

  Camera corner(make_config());
  corner.settle(centered(200, 1500, 400, 300));
  expect(corner.frame().left <= kArena.left + 1.0F, "the frame is against the arena");
  const auto pinned = of(corner.draw().lines, Part::kPinnedEdge);
  expect(pinned.size() == 1 && near(pinned[0].from.x, pinned[0].to.x), "the pinned edge is marked");
}

void nothing_to_frame_draws_no_camera() {
  Camera camera(make_config());
  const auto drawing = camera.draw();
  expect(of(drawing.rects, Part::kProgramFrame).empty() && drawing.circles.empty(), "no step, no camera marks");
  expect(!of(drawing.rects, Part::kArena).empty(), "the arena is still drawn");
}

} // namespace

int main() {
  try {
    frames_and_scale();
    zoom_band_is_drawn_on_the_axis_that_sets_the_size();
    zoom_holds_inside_the_band_and_drives_outside_it();
    zoom_arrow_starts_at_the_tripped_threshold_and_reaches_the_wanted_edge();
    a_far_wanted_edge_is_held_near_the_frame();
    zoom_shrinking_marks_the_inner_threshold();
    zoom_thresholds_are_drawn_on_the_axes_that_decide();
    the_axis_that_sets_the_size_is_drawn_while_it_changes();
    zoom_band_follows_a_live_threshold_change();
    pan_zones_are_the_engine_distances();
    pan_zone_shape_follows_the_measure();
    pan_arrow_reaches_the_target_when_time_to_destination_limits_it();
    hard_stops_are_marked_and_fade();
    a_hard_stop_of_the_play_region_is_marked_too();
    brake_ramp_is_one_tick_per_promised_frame();
    vote_shows_the_count_against_the_required_share();
    vote_needs_more_than_the_share_and_enough_skaters();
    a_skipped_freeze_test_lights_neither_zone();
    cluster_boxes_are_drawn_translucent();
    edge_speed_allowance_follows_the_setting();
    a_size_at_its_limit_is_marked();
    replaced_crop_and_pinned_edges();
    nothing_to_frame_draws_no_camera();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "play-tracker overlay tests passed\n";
  return 0;
}
