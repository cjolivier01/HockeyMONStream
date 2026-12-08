#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerOverlay.h"

#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// The play drawing as display metadata: DsPlayTrackerDrawCpuToDisplayMeta must
// write what PlayTrackerOverlay built, in the order it built it, however many
// display metadata blocks that takes.
namespace {

using hm::BBox;
using namespace hm::play_tracker;
namespace overlay = gst_hm_playtracker::overlay;

void expect(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}

bool near(double a, double b, double tolerance = 0.01) {
  return std::abs(a - b) <= tolerance;
}

bool same(const NvOSD_ColorParams& written, const overlay::Color& color) {
  return near(written.red, color.r / 255.0, 1e-6) && near(written.green, color.g / 255.0, 1e-6) &&
      near(written.blue, color.b / 255.0, 1e-6) && near(written.alpha, color.a / 255.0, 1e-6);
}

const BBox kArena(0, 0, 8000, 3000);

PlayTrackerConfig make_config(const BBox& arena = kArena) {
  PlayTrackerConfig config;
  config.no_wide_start = true;
  config.ignore_largest_bbox = false;
  config.ignore_outlier_players = false;
  config.min_tracked_players = 4;
  config.play_detector.min_considered_group_velocity = 3.0F;
  AllLivingBoxConfig fast;
  fast.name = "fast";
  fast.arena_box = arena;
  fast.min_width = 200;
  fast.min_height = 100;
  fast.max_width = arena.width();
  fast.max_height = arena.height();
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
  follower.fixed_aspect_ratio = 16.0F / 9.0F;
  follower.scale_dest_width = 1.45F;
  follower.scale_dest_height = 1.45F;
  config.living_boxes = {fast, follower};
  return config;
}

struct Written {
  std::vector<NvOSD_RectParams> rects;
  std::vector<NvOSD_LineParams> lines;
  std::vector<NvOSD_CircleParams> circles;
  size_t blocks{0};
};

// Read back in the frame's list order, which is the order the preview draws in.
Written read(const NvDsFrameMeta* frame_meta) {
  Written written;
  for (const NvDsMetaList* item = frame_meta->display_meta_list; item; item = item->next) {
    const auto* meta = static_cast<const NvDsDisplayMeta*>(item->data);
    ++written.blocks;
    written.rects.insert(written.rects.end(), meta->rect_params, meta->rect_params + meta->num_rects);
    written.lines.insert(written.lines.end(), meta->line_params, meta->line_params + meta->num_lines);
    written.circles.insert(written.circles.end(), meta->circle_params, meta->circle_params + meta->num_circles);
  }
  return written;
}

void writes_the_drawing_in_order() {
  const PlayTrackerConfig config = make_config();
  DsPlayTrackerCtx context;
  context.arena_box = kArena;
  auto& tracker = context.play_trackers[0];
  tracker.base_play_tracker_config = config;
  tracker.play_tracker_config = config;
  tracker.play_tracker = std::make_unique<PlayTracker>(kArena, config);

  // Six skaters in a row at centre ice, four of them skating right: a breakaway, a moving
  // camera and its thresholds, so that the drawing has every kind of mark and far more
  // lines than one display metadata block holds.
  PlayTrackerResults results;
  for (size_t step = 0; step < 40; ++step) {
    std::vector<size_t> ids;
    std::vector<BBox> boxes;
    for (size_t i = 0; i < 6; ++i) {
      const float left = 3000.0F + 200.0F * i + (i < 4 ? 5.0F * step : 0.0F);
      ids.push_back(i + 1);
      boxes.emplace_back(left, 1400, left + 40, 1520);
    }
    // The plugin's own step, which also keeps the history the drawing reads.
    results = DsPlayTrackerStepCpu(&tracker, ids, boxes);
  }
  const auto& history = tracker.overlay_history.boxes();
  expect(
      history.size() == 2 && history[0].seen && history[1].seen && hm::norm(history[0].velocity) > 0,
      "the tracker step keeps the history of each camera box");

  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  expect(batch && frame_meta, "DeepStream metadata is available");
  frame_meta->source_id = 0;
  frame_meta->source_frame_width = static_cast<guint>(kArena.width());
  frame_meta->source_frame_height = static_cast<guint>(kArena.height());
  nvds_add_frame_meta_to_batch(batch, frame_meta);
  NvBufSurfaceParams surface{};
  surface.width = frame_meta->source_frame_width;
  surface.height = frame_meta->source_frame_height;
  GstDsPlayTrackerFrame frame;
  frame.frame_meta = frame_meta;
  frame.input_surf_params = &surface;
  frame.play_tracker_results = results;
  expect(DsPlayTrackerDrawCpuToDisplayMeta(tracker, kArena, frame).ok(), "the drawing is written");

  overlay::View view;
  view.arena = kArena;
  // The arena is the whole picture here, which the writer does not outline.
  view.draw_arena = false;
  const overlay::Drawing drawing =
      overlay::Build(*tracker.play_tracker, tracker.play_tracker_config, results, tracker.overlay_history, view);
  const float width = surface.width, height = surface.height;
  for (const auto& rect : drawing.rects)
    expect(
        rect.box.left >= 0 && rect.box.top >= 0 && rect.box.right <= width && rect.box.bottom <= height &&
            rect.box.right > rect.box.left && rect.box.bottom > rect.box.top,
        "this script keeps every rectangle on the picture");
  for (const auto& line : drawing.lines)
    expect(
        std::min(line.from.x, line.to.x) >= 0 && std::max(line.from.x, line.to.x) <= width - 1 &&
            std::min(line.from.y, line.to.y) >= 0 && std::max(line.from.y, line.to.y) <= height - 1,
        "this script keeps every line on the picture");
  for (const auto& circle : drawing.circles)
    expect(
        circle.center.x >= 0 && circle.center.y >= 0 && circle.center.x <= width && circle.center.y <= height &&
            circle.radius >= 1,
        "this script keeps every circle on the picture");

  const Written written = read(frame_meta);
  expect(drawing.lines.size() > 2 * MAX_ELEMENTS_IN_DISPLAY_META, "the lines need more than two blocks");
  expect(written.blocks > 2, "several blocks were attached");
  expect(!drawing.rects.empty() && !drawing.circles.empty(), "the drawing has rectangles and circles");

  expect(written.rects.size() == drawing.rects.size(), "every rectangle is written");
  for (size_t i = 0; i < drawing.rects.size(); ++i) {
    const auto& rect = drawing.rects[i];
    const auto& out = written.rects[i];
    const std::string which = "rectangle " + std::to_string(i);
    expect(
        near(out.left, rect.box.left) && near(out.top, rect.box.top) && near(out.width, rect.box.width()) &&
            near(out.height, rect.box.height()),
        which + " is written in drawing order, where it was drawn");
    expect(
        out.border_width == static_cast<unsigned>(std::lround(rect.border)) && same(out.border_color, rect.color),
        which + " keeps its border width and colour");
    expect(static_cast<bool>(out.has_bg_color) == (rect.fill.a != 0), which + " is filled only when the mark is");
    if (rect.fill.a)
      expect(same(out.bg_color, rect.fill), which + " keeps its fill");
  }

  expect(written.lines.size() == drawing.lines.size(), "every line is written");
  for (size_t i = 0; i < drawing.lines.size(); ++i) {
    const auto& line = drawing.lines[i];
    const auto& out = written.lines[i];
    const std::string which = "line " + std::to_string(i);
    expect(
        out.x1 == static_cast<unsigned>(line.from.x) && out.y1 == static_cast<unsigned>(line.from.y) &&
            out.x2 == static_cast<unsigned>(line.to.x) && out.y2 == static_cast<unsigned>(line.to.y),
        which + " is written in drawing order, where it was drawn");
    expect(
        out.line_width == static_cast<unsigned>(std::max(1L, std::lround(line.width))) &&
            same(out.line_color, line.color),
        which + " keeps its width and colour");
  }

  expect(written.circles.size() == drawing.circles.size(), "every circle is written");
  for (size_t i = 0; i < drawing.circles.size(); ++i) {
    const auto& circle = drawing.circles[i];
    const auto& out = written.circles[i];
    const std::string which = "circle " + std::to_string(i);
    const auto radius = static_cast<unsigned>(std::lround(circle.radius));
    expect(
        out.xc == static_cast<unsigned>(circle.center.x) && out.yc == static_cast<unsigned>(circle.center.y) &&
            out.radius == radius && same(out.circle_color, circle.color),
        which + " is written in drawing order, where it was drawn");
    expect(static_cast<bool>(out.has_bg_color) == (circle.fill.a != 0), which + " is filled only when the mark is");
    if (circle.fill.a)
      expect(same(out.bg_color, circle.fill), which + " keeps its fill");
  }
  nvds_destroy_batch_meta(batch);

  // A seek restores the camera from a checkpoint. What the boxes did before it is not what they do after.
  const std::string checkpoint = hm::play_tracker::serialize_snapshot(tracker.play_tracker->snapshot());
  expect(DsPlayTrackerRestoreCameraSeekState(&tracker, checkpoint, true, true).ok(), "the camera is restored");
  expect(tracker.overlay_history.boxes().empty(), "a seek restore clears the history");
}

void marks_off_the_picture_are_clipped_or_dropped() {
  // A camera against the left end of the rink: its grow threshold and its wanted edge are off the picture.
  PlayTrackerConfig config = make_config();
  // Three skaters are framed as they stand, without clustering.
  config.min_tracked_players = 2;
  DsPlayTrackerCtx context;
  context.arena_box = kArena;
  auto& tracker = context.play_trackers[0];
  tracker.base_play_tracker_config = config;
  tracker.play_tracker_config = config;
  tracker.play_tracker = std::make_unique<PlayTracker>(kArena, config);
  PlayTrackerResults results;
  for (size_t step = 0; step < 400; ++step) {
    std::vector<size_t> ids{1, 2, 3};
    std::vector<BBox> boxes{BBox(0, 1400, 40, 1520), BBox(630, 1400, 670, 1520), BBox(1260, 1400, 1300, 1520)};
    results = tracker.play_tracker->forward(ids, boxes);
    tracker.overlay_history.Update(*tracker.play_tracker, config);
  }
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  expect(batch && frame_meta, "DeepStream metadata is available");
  frame_meta->source_id = 0;
  frame_meta->source_frame_width = static_cast<guint>(kArena.width());
  frame_meta->source_frame_height = static_cast<guint>(kArena.height());
  nvds_add_frame_meta_to_batch(batch, frame_meta);
  NvBufSurfaceParams surface{};
  surface.width = frame_meta->source_frame_width;
  surface.height = frame_meta->source_frame_height;
  GstDsPlayTrackerFrame frame;
  frame.frame_meta = frame_meta;
  frame.input_surf_params = &surface;
  frame.play_tracker_results = results;
  expect(DsPlayTrackerDrawCpuToDisplayMeta(tracker, kArena, frame).ok(), "the drawing is written");

  overlay::View view;
  view.arena = kArena;
  view.draw_arena = false;
  const overlay::Drawing drawing =
      overlay::Build(*tracker.play_tracker, tracker.play_tracker_config, results, tracker.overlay_history, view);
  bool rect_off = false, line_off = false;
  for (const auto& rect : drawing.rects)
    rect_off |= rect.box.left < 0;
  for (const auto& line : drawing.lines)
    line_off |= line.from.x < 0 && line.to.x < 0;
  expect(rect_off && line_off, "this script draws a zoom strip and its threshold past the left edge of the picture");

  const Written written = read(frame_meta);
  const double right = surface.width, bottom = surface.height;
  for (const auto& rect : written.rects)
    expect(
        rect.left >= 0 && rect.top >= 0 && rect.left + rect.width <= right && rect.top + rect.height <= bottom &&
            rect.width > 0 && rect.height > 0,
        "written rectangles are clipped to the picture");
  for (const auto& line : written.lines)
    expect(
        line.x1 < right && line.x2 < right && line.y1 < bottom && line.y2 < bottom, "written lines are on the picture");
  for (const auto& circle : written.circles)
    expect(circle.xc <= right && circle.yc <= bottom, "written circles are centred on the picture");
  size_t showing = 0;
  for (const auto& rect : drawing.rects)
    showing += std::min<double>(rect.box.right, right) > std::max(rect.box.left, 0.0F) &&
        std::min<double>(rect.box.bottom, bottom) > std::max(rect.box.top, 0.0F);
  expect(
      written.rects.size() == showing && showing < drawing.rects.size(),
      "a rectangle partly on the picture is clipped, and one wholly off it is dropped");
  expect(written.lines.size() < drawing.lines.size(), "a line wholly off the picture is dropped");
  nvds_destroy_batch_meta(batch);
}

// The tracker works in source-frame coordinates and the drawing is on the pipeline image. Here that
// image is half the source frame's size, and the arena is smaller than the picture, so it is outlined.
void a_smaller_pipeline_image_and_an_inner_arena() {
  const BBox arena(400, 200, 7600, 2800);
  const PlayTrackerConfig config = make_config(arena);
  DsPlayTrackerCtx context;
  context.arena_box = arena;
  auto& tracker = context.play_trackers[0];
  tracker.base_play_tracker_config = config;
  tracker.play_tracker_config = config;
  tracker.play_tracker = std::make_unique<PlayTracker>(arena, config);
  PlayTrackerResults results;
  for (size_t step = 0; step < 40; ++step) {
    std::vector<size_t> ids;
    std::vector<BBox> boxes;
    for (size_t i = 0; i < 6; ++i) {
      const float left = 3000.0F + 200.0F * i + (i < 4 ? 5.0F * step : 0.0F);
      ids.push_back(i + 1);
      boxes.emplace_back(left, 1400, left + 40, 1520);
    }
    results = DsPlayTrackerStepCpu(&tracker, ids, boxes);
  }
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  expect(batch && frame_meta, "DeepStream metadata is available");
  frame_meta->source_id = 0;
  frame_meta->source_frame_width = 8000;
  frame_meta->source_frame_height = 3000;
  nvds_add_frame_meta_to_batch(batch, frame_meta);
  NvBufSurfaceParams surface{};
  surface.width = 4000;
  surface.height = 1500;
  GstDsPlayTrackerFrame frame;
  frame.frame_meta = frame_meta;
  frame.input_surf_params = &surface;
  frame.play_tracker_results = results;
  expect(DsPlayTrackerDrawCpuToDisplayMeta(tracker, arena, frame).ok(), "the drawing is written");

  overlay::View view;
  view.arena = arena;
  view.draw_arena = true;
  view.scale_x = 0.5F;
  view.scale_y = 0.5F;
  const overlay::Drawing drawing =
      overlay::Build(*tracker.play_tracker, tracker.play_tracker_config, results, tracker.overlay_history, view);
  const Written written = read(frame_meta);
  expect(!written.rects.empty() && written.rects.size() == drawing.rects.size(), "every rectangle is written");
  // The arena comes first, at half the tracker's coordinates.
  expect(
      near(written.rects[0].left, 200) && near(written.rects[0].top, 100) && near(written.rects[0].width, 3600) &&
          near(written.rects[0].height, 1300),
      "an arena smaller than the picture is outlined, on the pipeline image's scale");
  for (size_t i = 0; i < drawing.rects.size(); ++i)
    expect(
        near(written.rects[i].left, drawing.rects[i].box.left) &&
            near(written.rects[i].top, drawing.rects[i].box.top) &&
            near(written.rects[i].width, drawing.rects[i].box.width()),
        "rectangle " + std::to_string(i) + " is on the pipeline image's scale");
  expect(written.lines.size() == drawing.lines.size(), "every line is written");
  for (size_t i = 0; i < drawing.lines.size(); ++i)
    expect(
        written.lines[i].x1 == static_cast<unsigned>(drawing.lines[i].from.x) &&
            written.lines[i].y2 == static_cast<unsigned>(drawing.lines[i].to.y),
        "line " + std::to_string(i) + " is on the pipeline image's scale");
  const BBox camera = tracker.play_tracker->get_live_box(1)->bounding_box();
  bool program_frame = false;
  for (const auto& rect : written.rects)
    program_frame |= near(rect.left, camera.left / 2, 0.05) && near(rect.width, camera.width() / 2, 0.05);
  expect(program_frame, "the Program frame is drawn at half its tracker coordinates");
  nvds_destroy_batch_meta(batch);
}

} // namespace

int main() {
  try {
    writes_the_drawing_in_order();
    marks_off_the_picture_are_clipped_or_dropped();
    a_smaller_pipeline_image_and_an_inner_arena();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "play-tracker overlay metadata tests passed\n";
  return 0;
}
