#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"

#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <utility>

#include <unistd.h>

namespace {

bool near(float actual, float expected) {
  return std::abs(actual - expected) < 0.0001f;
}

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

bool verify_role_size_overlap(const YAML::Node& yaml) {
  const hm::BBox arena(0, 0, 2000, 1000);
  struct Case {
    std::vector<float> widths;
    std::vector<int> roles;
    int count;
    bool exclude, oversized;
    std::vector<size_t> ignored;
  };
  bool ok = true;
  for (const auto& test :
       {Case{{100, 90, 80, 70, 60}, {2, 0, 0, 0, 0}, 1, true, false, {}},
        Case{{100, 90, 80, 70, 60}, {0, 2, 0, 0, 0}, 1, true, false, {1}},
        Case{{100, 90, 80, 70, 60, 50}, {2, 2, 0, 0, 0, 0}, 2, true, false, {}},
        Case{{100, 90, 80, 70, 60, 50}, {2, 0, 2, 0, 0, 0}, 2, true, false, {2}},
        Case{{100, 90, 80, 70, 60}, {1, 0, 0, 0, 0}, 1, true, false, {}},
        Case{{100, 100, 80, 70, 60}, {2, 0, 0, 0, 0}, 1, true, false, {}},
        Case{{100, 100, 80, 70, 60}, {0, 2, 0, 0, 0}, 1, true, false, {1}},
        Case{{100, 90, 80, 70}, {2, 0, 0, 0}, 3, true, false, {}},
        Case{{100, 90, 80, 70, 60}, {2, 0, 0, 0, 0}, 0, true, false, {}},
        Case{{100, 90, 80, 70, 60}, {2, 0, 0, 0, 0}, 1, false, false, {1}},
        Case{{1000, 300, 100, 100, 100}, {2, 0, 0, 0, 0}, 1, true, true, {2}}}) {
    DsPlayTrackerCtx context;
    context.arena_box = arena;
    auto& tracker = context.play_trackers[0];
    auto config = gst_hm_playtracker::create_play_tracker_config(arena, yaml);
    config.ignore_largest_bbox = test.count != 0;
    config.ignore_largest_bbox_count = test.count;
    config.ignore_oversized_bboxes = test.oversized;
    config.oversized_bbox_percent = 100;
    tracker.play_tracker_config = tracker.base_play_tracker_config = config;
    tracker.play_tracker = std::make_unique<hm::play_tracker::PlayTracker>(arena, config);
    tracker.ignore_referees = tracker.ignore_goalies = test.exclude;
    auto* batch = nvds_create_batch_meta(1);
    auto* frame = nvds_acquire_frame_meta_from_pool(batch);
    nvds_add_frame_meta_to_batch(batch, frame);
    frame->source_frame_width = 2000;
    frame->source_frame_height = 1000;
    for (size_t i = 0; i < test.widths.size(); ++i) {
      auto* object = nvds_acquire_obj_meta_from_pool(batch);
      object->class_id = test.roles[i];
      g_strlcpy(
          object->obj_label,
          test.roles[i] == 2       ? "referee"
              : test.roles[i] == 1 ? "goalie"
                                   : "person",
          sizeof(object->obj_label));
      object->object_id = i + 1;
      object->tracker_bbox_info.org_bbox_coords = {100.0F + i * 120, 200.0F, test.widths[i], 100.0F};
      nvds_add_obj_meta_to_frame(frame, object, nullptr);
    }
    // The SDK prepends metadata. Make the fixture's declared order the frame's
    // actual input order so equal-area cases exercise the stable tie rule.
    frame->obj_meta_list = g_list_reverse(frame->obj_meta_list);
    NvBufSurfaceParams surface{};
    surface.width = 2000;
    surface.height = 1000;
    GstDsPlayTrackerFrame input;
    input.frame_meta = frame;
    input.input_surf_params = &surface;
    ok &= expect(DsPlayTrackerProcessFrame(&context, input, nullptr), "Process role/size frame");
    std::vector<size_t> ignored;
    for (const auto& track : input.play_tracker_results.size_ignored_tracking_boxes)
      ignored.push_back(track.tracking_id);
    if (ignored != test.ignored) {
      std::cerr << "Role/size case widths=" << test.widths[0] << "," << test.widths[1]
                << " first role=" << test.roles[0] << " count=" << test.count << " ignored:";
      for (const auto id : ignored)
        std::cerr << " " << id;
      std::cerr << '\n';
    }
    ok &= expect(ignored == test.ignored, "Largest selection must overlap roles before pruning");
    ok &= expect(
        tracker.play_tracker->snapshot().config.ignore_largest_bbox_count == test.count,
        "Role overlap must not change saved largest-count tuning");
    nvds_destroy_batch_meta(batch);
  }
  return ok;
}

bool verify_player_exclusions(const YAML::Node& yaml) {
  namespace overlay = hm::preview_overlay;
  const hm::BBox arena(0, 0, 2000, 1000);
  auto config = gst_hm_playtracker::create_play_tracker_config(arena, yaml);
  config.ignore_largest_bbox = true;
  config.ignore_largest_bbox_count = 1;
  config.ignore_outlier_players = false;
  DsPlayTrackerCtx context;
  context.arena_box = arena;
  auto& tracker = context.play_trackers[0];
  tracker.play_tracker_config = config;
  tracker.base_play_tracker_config = config;
  tracker.play_tracker = std::make_unique<hm::play_tracker::PlayTracker>(arena, config);
  DsPlayTrackerCtxSetPreviewOverlayFlags(&context, kPreviewOverlayPlayers);
  bool ok = true;
  // Exercise the real DeepStream adapter and pinned native tracker, including
  // live tuning on the same tracker. Tracker coordinates are half metadata size.
  struct Case {
    int players, count;
    bool oversized, drawing;
    int expected;
  };
  for (const auto test :
       {Case{5, 1, false, true, 1},
        Case{5, 2, false, true, 2},
        Case{5, 0, false, true, 0},
        Case{5, 0, true, true, 1},
        Case{3, 2, true, true, 0},
        Case{5, 1, false, false, 1}}) {
    DsPlayTrackerRuntimeTuning tuning;
    tuning.ignore_largest_bbox_count = test.count;
    tuning.ignore_oversized_bboxes = test.oversized;
    tuning.oversized_bbox_percent = 100;
    ok &= expect(DsPlayTrackerCtxApplyRuntimeTuning(&context, tuning).ok(), "Apply live exclusion settings");
    DsPlayTrackerCtxSetPreviewOverlayFlags(&context, test.drawing ? kPreviewOverlayPlayers : 0);
    auto* batch = nvds_create_batch_meta(1);
    auto* frame = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
    if (!expect(frame != nullptr, "Allocate exclusion fixture"))
      return false;
    nvds_add_frame_meta_to_batch(batch, frame);
    frame->source_frame_width = 2000;
    frame->source_frame_height = 1000;
    std::vector<NvDsObjectMeta*> objects;
    for (int i = 0; i < test.players; ++i) {
      auto* object = nvds_acquire_obj_meta_from_pool(batch);
      object->class_id = 0;
      object->object_id = (uint64_t{1} << 40) + i;
      object->tracker_bbox_info.org_bbox_coords = {
          i == 0 ? 50.0F : 500.0F + i * 25, 100.0F, i == 0 ? 200.0F : 20.0F, i == 0 ? 200.0F : 40.0F};
      const auto& box = object->tracker_bbox_info.org_bbox_coords;
      object->rect_params.left = box.left * 2;
      object->rect_params.top = box.top * 2;
      object->rect_params.width = box.width * 2;
      object->rect_params.height = box.height * 2;
      // A stale flag must clear when this frame no longer excludes that ID.
      overlay::set_player_ignored(*object, test.drawing);
      nvds_add_obj_meta_to_frame(frame, object, nullptr);
      objects.push_back(object);
    }
    NvBufSurfaceParams surface{};
    surface.width = 1000;
    surface.height = 500;
    GstDsPlayTrackerFrame input;
    input.frame_meta = frame;
    input.input_surf_params = &surface;
    ok &= expect(DsPlayTrackerProcessFrame(&context, input, nullptr), "Process native exclusion frame");
    const auto& results = input.play_tracker_results;
    ok &= expect(
        results.size_ignored_tracking_boxes.size() == static_cast<size_t>(test.expected),
        "Native count/oversized/minimum-three filtering differs");
    if (test.expected) {
      ok &= expect(
          results.size_ignored_tracking_boxes[0].tracking_id == objects[0]->object_id,
          "Native tracker did not exclude the largest area");
      ok &= expect(
          results.final_cluster_box.left >= 1000, "Excluded foreground player still enlarged the camera cluster");
    }
    const auto* snapshot = overlay::find_overlay_snapshot_meta(frame);
    if (test.drawing) {
      ok &= expect(snapshot && snapshot->player_rects.size() == objects.size(), "Snapshot retains all player boxes");
      int marked = 0, saved = 0;
      for (auto* object : objects)
        marked += overlay::player_is_ignored(*object);
      if (snapshot)
        for (const auto& player : snapshot->player_rects)
          saved += player.ignored;
      ok &= expect(marked == test.expected && saved == test.expected, "Ignored metadata must match native results");
      if (test.expected)
        ok &= expect(overlay::player_is_ignored(*objects[0]), "Largest full-width track ID was not marked");
    } else {
      ok &= expect(
          !snapshot && !overlay::player_is_ignored(*objects[0]),
          "Drawing disabled should filter without producing overlay metadata");
    }
    nvds_destroy_batch_meta(batch);
  }
  return ok;
}

bool verify_motion_units(const YAML::Node& original) {
  auto yaml = YAML::Clone(original);
  yaml["motion-reference-width"] = 6800.;
  yaml["motion-reference-height"] = 2337.5;
  yaml["motion-reference-fps"] = 30.;
  const hm::BBox rink(300, 250, 13900, 4925);
  const hm::BBox crop(0, 0, 15000, 5500);
  auto tracker = DsPlayTrackerCreateCpuTracker(crop, yaml, gst_hm_playtracker::CameraGeometry{rink, 60});
  if (!expect(tracker.ok(), "Scaled CPU tracker must initialize"))
    return false;
  const auto initial = tracker->play_tracker_config;
  auto larger =
      DsPlayTrackerCreateCpuTracker(hm::BBox(0, 0, 20000, 9000), yaml, gst_hm_playtracker::CameraGeometry{rink, 60});
  if (!expect(larger.ok(), "Padded CPU tracker must initialize"))
    return false;
  bool ok = true;
  const auto& a = initial.living_boxes.back();
  const auto& b = larger->play_tracker_config.living_boxes.back();
  ok &= expect(
      near(a.max_speed_y, b.max_speed_y) && near(a.min_height, b.min_height) && near(a.max_accel_x, b.max_accel_x),
      "Non-rink canvas padding must not change camera motion tuning");
  // How wide the camera may go is a crop limit rather than motion tuning: it
  // follows the picture the crop is taken from, so a larger canvas does permit
  // a larger frame. Pinned here because the assertion above does not cover it.
  ok &= expect(
      near(a.max_width, 15000) && near(a.max_height, 5500) && near(b.max_width, 20000) && near(b.max_height, 9000),
      "Camera size limits must follow each canvas");
  ok &= expect(
      a.stop_translation_on_dir_change_delay == 20 && a.resizing_stop_on_dir_change_delay == 8 &&
          initial.play_detector.max_positions == 60 && initial.play_detector.max_velocity_positions == 20 &&
          near(initial.play_detector.min_considered_group_velocity, 3),
      "Reference units must reach the native engine");
  DsPlayTrackerRuntimeTuning tuning;
  tuning.max_speed_x = 13;
  tuning.max_accel_y = 7;
  tuning.stop_on_dir_change_delay = 12;
  tuning.overshoot_scale_speed_ratio = .49f;
  tuning.overshoot_stop_delay_count = 8;
  ok &= expect(DsPlayTrackerApplyCpuRuntimeTuning(&*tracker, tuning).ok(), "Scaled live controls accepted");
  const auto& live = tracker->play_tracker_config.living_boxes.back();
  ok &= expect(
      near(live.max_speed_x, 13) && near(live.max_accel_y, 3.5) && live.stop_translation_on_dir_change_delay == 24 &&
          tracker->play_tracker_config.play_detector.overshoot_stop_delay_count == 16 &&
          near(tracker->play_tracker_config.play_detector.overshoot_scale_speed_ratio, .7),
      "Live controls use the same reference units as startup");
  tuning.max_speed_x = 0;
  tuning.max_accel_y = 0;
  ok &= expect(
      DsPlayTrackerApplyCpuRuntimeTuning(&*tracker, tuning).ok() &&
          near(tracker->play_tracker_config.living_boxes.back().max_speed_x, a.max_speed_x) &&
          near(tracker->play_tracker_config.living_boxes.back().max_accel_y, a.max_accel_y),
      "Reset restores scaled base constraints without scaling twice");
  // The overshoot ratio's control goes to two. At twice the reference frame rate a ratio of 1.25 a
  // reference frame is its square root a frame, live and at startup.
  DsPlayTrackerRuntimeTuning above_one;
  above_one.overshoot_scale_speed_ratio = 1.25f;
  ok &= expect(
      DsPlayTrackerApplyCpuRuntimeTuning(&*tracker, above_one).ok() &&
          near(tracker->play_tracker_config.play_detector.overshoot_scale_speed_ratio, std::sqrt(1.25f)),
      "A live overshoot ratio above one is converted like one below it");
  // A seek restores the camera from a checkpoint and keeps its live tuning. The record of the two
  // overshoot settings must come back with it: an update that then sets one takes the other from
  // that record.
  DsPlayTrackerRuntimeTuning overshoot;
  overshoot.overshoot_stop_delay_count = 8;
  overshoot.overshoot_scale_speed_ratio = .49f;
  ok &= expect(DsPlayTrackerApplyCpuRuntimeTuning(&*tracker, overshoot).ok(), "Set both live overshoot settings");
  ok &= expect(
      DsPlayTrackerRestoreCameraSeekState(
          &*tracker, hm::play_tracker::serialize_snapshot(tracker->play_tracker->snapshot()), true, true)
          .ok(),
      "Restore the camera as a seek does");
  const auto& restored_detector = tracker->play_tracker_config.play_detector;
  ok &= expect(
      restored_detector.overshoot_stop_delay_count == 16 && near(restored_detector.overshoot_scale_speed_ratio, .7),
      "A seek keeps the record of the live overshoot settings");
  DsPlayTrackerRuntimeTuning delay_only;
  delay_only.overshoot_stop_delay_count = 5;
  ok &= expect(
      DsPlayTrackerApplyCpuRuntimeTuning(&*tracker, delay_only).ok() &&
          restored_detector.overshoot_stop_delay_count == 10 &&
          near(restored_detector.overshoot_scale_speed_ratio, .7) &&
          near(*tracker->play_tracker->snapshot().detector.overshoot_scale_override, .7),
      "An overshoot delay set after a seek keeps the live overshoot ratio");
  auto configured_above_one = YAML::Clone(yaml);
  configured_above_one["overshoot-scale-speed-ratio"] = 1.25;
  const auto started =
      DsPlayTrackerCreateCpuTracker(crop, configured_above_one, gst_hm_playtracker::CameraGeometry{rink, 60});
  ok &= expect(
      started.ok() && near(started->play_tracker_config.play_detector.overshoot_scale_speed_ratio, std::sqrt(1.25f)),
      "A configured overshoot ratio above one starts a scaled tracker");
  ok &= expect(
      !DsPlayTrackerCreateCpuTracker(crop, yaml, gst_hm_playtracker::CameraGeometry{rink, 0}).ok() &&
          !DsPlayTrackerCreateCpuTracker(crop, yaml, gst_hm_playtracker::CameraGeometry{hm::BBox(0, 0, 0, 0), 30}).ok(),
      "Unknown FPS and empty rink must fail scaling");
  yaml["live-boxes"][1]["stop-translation-on-dir-change-delay"] = 3;
  for (double fps : {25., 45., 60000. / 1001}) {
    auto fractional = DsPlayTrackerCreateCpuTracker(crop, yaml, gst_hm_playtracker::CameraGeometry{rink, fps});
    if (!expect(fractional.ok(), "Fractional reference duration tracker"))
      return false;
    const int startup_delay = fractional->play_tracker_config.living_boxes.back().stop_translation_on_dir_change_delay;
    // A checkpoint must preserve the exact conversion used for runtime edits.
    fractional->play_tracker_config = hm::play_tracker::deserialize_snapshot(
                                          hm::play_tracker::serialize_snapshot(fractional->play_tracker->snapshot()))
                                          .config;
    DsPlayTrackerRuntimeTuning edit;
    edit.stop_on_dir_change_delay = 3;
    ok &= expect(
        DsPlayTrackerApplyCpuRuntimeTuning(&*fractional, edit).ok() &&
            fractional->play_tracker_config.living_boxes.back().stop_translation_on_dir_change_delay == startup_delay,
        "Startup, live and restored durations must round identically");
  }
  return ok;
}

// Six skaters in a row: four skate right at `speed` pixels a frame, two stand still.
hm::play_tracker::PlayTrackerResults skate(hm::play_tracker::PlayTracker& tracker, size_t frame, float speed) {
  std::vector<size_t> ids;
  std::vector<hm::BBox> boxes;
  for (size_t i = 0; i < 6; ++i) {
    const float left = 500.0f + 60.0f * i + (i < 4 ? speed * frame : 0.0f);
    ids.push_back(i + 1);
    boxes.emplace_back(left, 400, left + 25, 495);
  }
  return tracker.forward(ids, boxes);
}

absl::StatusOr<DsPlayTrackerRuntimeTuning> breakaway_tuning(const std::string& fields) {
  return DsPlayTrackerLoadRuntimeTuningContents(
      "play-tracker:\n  hstream-apply-to-follower-box: false\n  hstream-runtime-tuning:\n" + fields);
}

bool same_detection(const hm::play_tracker::PlayDetectorConfig& a, const hm::play_tracker::PlayDetectorConfig& b) {
  return a.min_considered_group_velocity == b.min_considered_group_velocity &&
      a.group_ratio_threshold == b.group_ratio_threshold &&
      a.group_velocity_speed_ratio == b.group_velocity_speed_ratio &&
      a.scale_speed_constraints == b.scale_speed_constraints && a.nonstop_delay_count == b.nonstop_delay_count &&
      a.breakaway_edge_bias == b.breakaway_edge_bias;
}

// The six breakaway detection settings, tuned on a running tracker.
bool verify_breakaway_detection_tuning(const YAML::Node& yaml) {
  namespace engine = hm::play_tracker;
  const hm::BBox arena(0, 0, 2000, 1000);
  auto created = DsPlayTrackerCreateCpuTracker(arena, yaml);
  if (!expect(created.ok(), "Create a tracker for breakaway detection tuning"))
    return false;
  auto& tracker = *created;
  auto& native = *tracker.play_tracker;
  const auto& applied = tracker.play_tracker_config.play_detector;
  // Every accepted update leaves the wrapper's record equal to the tracker's own settings.
  const auto apply = [&](const std::string& fields) {
    const auto tuning = breakaway_tuning(fields);
    return tuning.ok() && DsPlayTrackerApplyCpuRuntimeTuning(&tracker, *tuning).ok() &&
        same_detection(applied, native.breakaway_detection());
  };
  bool ok = true;
  size_t frame = 0;
  engine::PlayTrackerResults results;
  const auto declared = [&results] {
    return results.play_detection && results.play_detection->breakaway_target_bbox.has_value();
  };
  // The camera starts behind the play, so a declared breakaway is chased.
  const auto chase = [&] {
    native.set_bboxes({hm::BBox(100, 300, 420, 480)});
    results = skate(native, frame++, 5.0f);
    return native.snapshot().living_boxes.front().translation.nonstop_delay;
  };
  for (; frame < 12; ++frame)
    results = skate(native, frame, 5.0f);
  ok &= expect(
      declared() && results.play_detection->moving_right == 4,
      "Four of six skaters at five pixels a frame are a breakaway under the configured detection");
  ok &= expect(chase() == 2 && declared(), "A chased breakaway holds off stops for the configured frames");

  ok &= expect(apply("    min-considered-group-velocity: 8.0\n"), "Apply a live breakaway skater speed");
  results = skate(native, frame++, 5.0f);
  ok &= expect(
      !declared() && results.play_detection->moving_right == 0 && results.play_detection->motions.size() == 6,
      "Skaters slower than the tuned speed must stop counting on the next frame, with their histories kept");
  ok &= expect(
      applied.min_considered_group_velocity == 8.0f && applied.group_ratio_threshold == 0.5f &&
          applied.group_velocity_speed_ratio == 0.3f && applied.scale_speed_constraints == 3.0f &&
          applied.nonstop_delay_count == 2,
      "An update that sets one breakaway setting must keep the other four");

  ok &= expect(
      apply("    min-considered-group-velocity: 3.0\n    group-ratio-threshold: 0.8\n"),
      "Apply a live breakaway group share");
  results = skate(native, frame++, 5.0f);
  ok &= expect(
      !declared() && results.play_detection->moving_right == 4,
      "Four of six skaters are not a breakaway once the group share is 0.8");
  ok &= expect(apply("    group-ratio-threshold: 0.6\n"), "Lower the live breakaway group share");
  results = skate(native, frame++, 5.0f);
  ok &= expect(declared(), "Four of six skaters are a breakaway again at a group share of 0.6");

  ok &= expect(
      apply("    group-velocity-speed-ratio: 0.1\n    scale-speed-constraints: 4.5\n    nonstop-delay-count: 7\n"),
      "Apply the live breakaway chase settings");
  ok &= expect(
      applied.min_considered_group_velocity == 3.0f && applied.group_ratio_threshold == 0.6f &&
          applied.group_velocity_speed_ratio == 0.1f && applied.scale_speed_constraints == 4.5f &&
          applied.nonstop_delay_count == 7,
      "Each breakaway chase setting must reach its own tracker field");
  ok &= expect(chase() == 7 && declared(), "The next chased breakaway holds off stops for the tuned frames");
  const auto restored =
      engine::PlayTracker::from_snapshot(engine::deserialize_snapshot(engine::serialize_snapshot(native.snapshot())));
  ok &= expect(
      same_detection(restored->breakaway_detection(), applied),
      "A seek or replay checkpoint must carry the live breakaway detection");

  for (const std::string field :
       {"min-considered-group-velocity: 0",
        "min-considered-group-velocity: -1",
        "min-considered-group-velocity: .inf",
        "group-ratio-threshold: 0.49",
        "group-ratio-threshold: 1.01",
        "group-ratio-threshold: .nan",
        "group-velocity-speed-ratio: -0.1",
        "scale-speed-constraints: -1",
        "nonstop-delay-count: -1",
        "nonstop-delay-count: 1.5"}) {
    ok &=
        expect(!breakaway_tuning("    " + field + "\n").ok(), "Breakaway detection the tracker refuses must not parse");
  }
  // Replay and tests build the structure directly. A refused value must leave
  // the whole update unapplied, including the player filter it came with.
  const std::string before = engine::serialize_snapshot(native.snapshot());
  const engine::PlayDetectorConfig before_detection = applied;
  const auto refused = [&](DsPlayTrackerRuntimeTuning tuning) {
    tuning.apply_to_follower_box = false;
    tuning.ignore_largest_bbox_count = 3;
    tuning.ignore_referees = true;
    return !DsPlayTrackerApplyCpuRuntimeTuning(&tracker, tuning).ok() &&
        engine::serialize_snapshot(native.snapshot()) == before && same_detection(applied, before_detection) &&
        tracker.play_tracker_config.ignore_largest_bbox_count != 3 && !tracker.ignore_referees;
  };
  DsPlayTrackerRuntimeTuning invalid;
  invalid.min_considered_group_velocity = 0.0f;
  ok &= expect(refused(invalid), "A zero skater speed must be refused without changing the tracker");
  invalid = {};
  invalid.group_ratio_threshold = 0.49f;
  ok &= expect(refused(invalid), "A group share under one half must be refused without changing the tracker");
  invalid = {};
  invalid.group_ratio_threshold = 1.01f;
  ok &= expect(refused(invalid), "A group share over one must be refused without changing the tracker");
  invalid = {};
  invalid.group_ratio_threshold = std::numeric_limits<float>::quiet_NaN();
  ok &= expect(refused(invalid), "A group share that is not a number must be refused without changing the tracker");
  invalid = {};
  invalid.group_velocity_speed_ratio = -0.1f;
  ok &= expect(refused(invalid), "A negative catch-up gain must be refused without changing the tracker");
  invalid = {};
  invalid.scale_speed_constraints = std::numeric_limits<float>::infinity();
  ok &= expect(refused(invalid), "An infinite speed-limit scale must be refused without changing the tracker");
  invalid = {};
  invalid.nonstop_delay_count = -1;
  ok &= expect(refused(invalid), "A negative nonstop frame count must be refused without changing the tracker");
  ok &= expect(
      apply("    group-ratio-threshold: 0.5\n    group-velocity-speed-ratio: 0\n    scale-speed-constraints: 0\n") &&
          apply("    group-ratio-threshold: 1\n    nonstop-delay-count: 0\n"),
      "The ends of each breakaway detection range must be accepted");

  // Startup does not bound these values. The tracker takes all five together,
  // so a configured share it refuses must be reported, never thrown, until an
  // update replaces it.
  YAML::Node loose_yaml = YAML::Clone(yaml);
  loose_yaml["group-ratio-threshold"] = 0.3;
  auto loose = DsPlayTrackerCreateCpuTracker(arena, loose_yaml);
  const auto nonstop_only = breakaway_tuning("    nonstop-delay-count: 5\n");
  const auto with_share = breakaway_tuning("    nonstop-delay-count: 5\n    group-ratio-threshold: 0.5\n");
  if (expect(loose.ok() && nonstop_only.ok() && with_share.ok(), "Create a tracker with a low configured share")) {
    const auto& loose_detection = loose->play_tracker->breakaway_detection();
    const absl::Status status = DsPlayTrackerApplyCpuRuntimeTuning(&*loose, *nonstop_only);
    ok &= expect(
        !status.ok() && status.message().find("group-ratio-threshold") != std::string::npos &&
            loose_detection.nonstop_delay_count == 2 &&
            loose->play_tracker_config.play_detector.nonstop_delay_count == 2,
        "A configured share the tracker refuses must fail the update by name and change nothing");
    ok &= expect(
        DsPlayTrackerApplyCpuRuntimeTuning(&*loose, *with_share).ok() &&
            loose_detection.group_ratio_threshold == 0.5f && loose_detection.nonstop_delay_count == 5 &&
            same_detection(loose_detection, loose->play_tracker_config.play_detector),
        "An update that replaces the refused share must apply");
  } else {
    ok = false;
  }

  // The plugin path: every source changes or none does, and sparse updates
  // accumulate for a source created later, such as after a seek.
  DsPlayTrackerCtx context;
  context.arena_box = arena;
  for (size_t source = 0; source < 2; ++source) {
    auto source_tracker = DsPlayTrackerCreateCpuTracker(arena, yaml);
    if (!expect(source_tracker.ok(), "Create a source tracker for breakaway detection tuning"))
      return false;
    context.play_trackers[source] = std::move(*source_tracker);
  }
  const auto share = breakaway_tuning("    group-ratio-threshold: 0.8\n");
  const auto nonstop = breakaway_tuning("    nonstop-delay-count: 7\n");
  ok &= expect(
      share.ok() && nonstop.ok() && DsPlayTrackerCtxApplyRuntimeTuning(&context, *share).ok() &&
          DsPlayTrackerCtxApplyRuntimeTuning(&context, *nonstop).ok(),
      "Apply sparse breakaway detection updates to every source");
  DsPlayTrackerRuntimeTuning low_share;
  low_share.apply_to_follower_box = false;
  low_share.group_ratio_threshold = 0.2f;
  low_share.nonstop_delay_count = 9;
  ok &= expect(
      !DsPlayTrackerCtxApplyRuntimeTuning(&context, low_share).ok(), "A refused share must fail for the whole context");
  for (const auto& [source, source_tracker] : context.play_trackers) {
    (void)source;
    const auto& detection = source_tracker.play_tracker->breakaway_detection();
    ok &= expect(
        detection.group_ratio_threshold == 0.8f && detection.nonstop_delay_count == 7 &&
            detection.min_considered_group_velocity == 3.0f &&
            same_detection(detection, source_tracker.play_tracker_config.play_detector),
        "Every source keeps the accepted breakaway detection and none takes the refused one");
  }
  const auto& accumulated = context.detector_runtime_tuning;
  ok &= expect(
      accumulated && accumulated->group_ratio_threshold == 0.8f && accumulated->nonstop_delay_count == 7 &&
          !accumulated->min_considered_group_velocity && !accumulated->group_velocity_speed_ratio &&
          !accumulated->scale_speed_constraints && !accumulated->breakaway_edge_bias,
      "Accepted sparse updates accumulate; a refused one does not");
  // The other four accumulate the same way, one update each.
  for (const std::string fields :
       {"    min-considered-group-velocity: 4.5\n",
        "    group-velocity-speed-ratio: 0.6\n",
        "    breakaway-edge-bias: 0.85\n",
        "    scale-speed-constraints: 2.5\n"}) {
    const auto update = breakaway_tuning(fields);
    ok &= expect(
        update.ok() && DsPlayTrackerCtxApplyRuntimeTuning(&context, *update).ok(),
        "Apply each remaining breakaway detection setting as its own sparse update");
  }
  ok &= expect(
      accumulated && accumulated->min_considered_group_velocity == 4.5f && accumulated->group_ratio_threshold == 0.8f &&
          accumulated->group_velocity_speed_ratio == 0.6f && accumulated->scale_speed_constraints == 2.5f &&
          accumulated->nonstop_delay_count == 7 && accumulated->breakaway_edge_bias == 0.85f,
      "Each of the six breakaway detection settings accumulates in its own field");
  auto late = DsPlayTrackerCreateCpuTracker(arena, yaml);
  ok &= expect(
      late.ok() && accumulated && DsPlayTrackerApplyCpuRuntimeTuning(&*late, *accumulated).ok() &&
          late->play_tracker->breakaway_detection().min_considered_group_velocity == 4.5f &&
          late->play_tracker->breakaway_detection().group_ratio_threshold == 0.8f &&
          late->play_tracker->breakaway_detection().group_velocity_speed_ratio == 0.6f &&
          late->play_tracker->breakaway_detection().scale_speed_constraints == 2.5f &&
          late->play_tracker->breakaway_detection().nonstop_delay_count == 7 &&
          late->play_tracker->breakaway_detection().breakaway_edge_bias == 0.85f,
      "A source created later must receive all six accumulated breakaway detection settings");
  return ok;
}

// Three of the five settings have units: the skater speed, the gain, which is per frame, and the
// nonstop frames. This rink is twice the reference rink's width and three times its height, and the
// frame rate four times its rate, so each conversion gives a value the others do not.
bool verify_breakaway_detection_units(const YAML::Node& original) {
  namespace engine = hm::play_tracker;
  auto yaml = YAML::Clone(original);
  yaml["motion-reference-width"] = 6800.;
  yaml["motion-reference-height"] = 2337.5;
  yaml["motion-reference-fps"] = 30.;
  const hm::BBox rink(300, 250, 13900, 7262.5);
  const hm::BBox crop(0, 0, 15000, 8000);
  const gst_hm_playtracker::CameraGeometry geometry{rink, 120};
  auto created = DsPlayTrackerCreateCpuTracker(crop, yaml, geometry);
  if (!expect(created.ok(), "Create a scaled tracker for breakaway detection units"))
    return false;
  auto& tracker = *created;
  const engine::PlayDetectorConfig startup = tracker.play_tracker_config.play_detector;
  const auto& applied = tracker.play_tracker_config.play_detector;
  bool ok = true;
  ok &= expect(
      near(startup.min_considered_group_velocity, 1.5f) && near(startup.group_velocity_speed_ratio, 0.075f) &&
          startup.nonstop_delay_count == 8 && startup.group_ratio_threshold == 0.5f &&
          startup.scale_speed_constraints == 3.0f &&
          same_detection(startup, tracker.play_tracker->breakaway_detection()),
      "Startup converts the skater speed, the gain and the nonstop frames, and not the share or the limit scale");
  const auto apply = [&](const std::string& fields) {
    const auto tuning = breakaway_tuning(fields);
    return tuning.ok() && DsPlayTrackerApplyCpuRuntimeTuning(&tracker, *tuning).ok() &&
        same_detection(applied, tracker.play_tracker->breakaway_detection());
  };
  ok &= expect(
      apply(
          "    min-considered-group-velocity: 3.0\n    group-ratio-threshold: 0.5\n"
          "    group-velocity-speed-ratio: 0.3\n    scale-speed-constraints: 3.0\n    nonstop-delay-count: 2\n") &&
          same_detection(applied, startup),
      "The configured breakaway detection, sent live, must leave the tracker as it started");
  ok &= expect(
      apply(
          "    min-considered-group-velocity: 8.0\n    group-ratio-threshold: 0.6\n"
          "    group-velocity-speed-ratio: 0.1\n    scale-speed-constraints: 4.5\n    nonstop-delay-count: 7\n") &&
          near(applied.min_considered_group_velocity, 4.0f) && applied.group_ratio_threshold == 0.6f &&
          near(applied.group_velocity_speed_ratio, 0.025f) && applied.scale_speed_constraints == 4.5f &&
          applied.nonstop_delay_count == 28,
      "Live breakaway detection is in the units of the configuration");
  ok &= expect(
      apply("    group-ratio-threshold: 0.7\n") && near(applied.min_considered_group_velocity, 4.0f) &&
          near(applied.group_velocity_speed_ratio, 0.025f) && applied.nonstop_delay_count == 28 &&
          applied.group_ratio_threshold == 0.7f,
      "A setting an update keeps must not be converted again");
  ok &= expect(
      apply("    nonstop-delay-count: 0\n") && applied.nonstop_delay_count == 0, "Zero nonstop frames stay zero");

  // A seek or a replay restores the configuration from a checkpoint, and edits after it must be
  // converted as before it.
  tracker.play_tracker_config =
      engine::deserialize_snapshot(engine::serialize_snapshot(tracker.play_tracker->snapshot())).config;
  ok &= expect(
      apply(
          "    min-considered-group-velocity: 5.0\n    group-velocity-speed-ratio: 0.2\n    nonstop-delay-count: 3\n") &&
          near(applied.min_considered_group_velocity, 2.5f) && near(applied.group_velocity_speed_ratio, 0.05f) &&
          applied.nonstop_delay_count == 12,
      "Breakaway detection edited after a checkpoint is converted as before it");

  // At half the reference frame rate a gain doubles. One that no longer fits a float is refused,
  // and nothing changes.
  auto slow = DsPlayTrackerCreateCpuTracker(crop, yaml, gst_hm_playtracker::CameraGeometry{rink, 15});
  if (!expect(slow.ok(), "Create a scaled tracker at half the reference frame rate"))
    return false;
  const engine::PlayDetectorConfig slow_before = slow->play_tracker_config.play_detector;
  DsPlayTrackerRuntimeTuning out_of_range;
  out_of_range.apply_to_follower_box = false;
  out_of_range.group_velocity_speed_ratio = std::numeric_limits<float>::max();
  ok &= expect(
      near(slow_before.group_velocity_speed_ratio, 0.6f) &&
          !DsPlayTrackerApplyCpuRuntimeTuning(&*slow, out_of_range).ok() &&
          same_detection(slow->play_tracker_config.play_detector, slow_before) &&
          same_detection(slow->play_tracker->breakaway_detection(), slow_before),
      "A converted gain that does not fit a float is refused without changing the tracker");

  // Accumulated updates stay in the units they arrived in, and a source created later converts
  // them once.
  DsPlayTrackerCtx context;
  context.arena_box = crop;
  auto first = DsPlayTrackerCreateCpuTracker(crop, yaml, geometry);
  if (!expect(first.ok(), "Create a scaled source tracker"))
    return false;
  context.play_trackers[0] = std::move(*first);
  const auto update = breakaway_tuning("    min-considered-group-velocity: 8.0\n    nonstop-delay-count: 7\n");
  ok &= expect(
      update.ok() && DsPlayTrackerCtxApplyRuntimeTuning(&context, *update).ok() && context.detector_runtime_tuning &&
          context.detector_runtime_tuning->min_considered_group_velocity == 8.0f &&
          context.detector_runtime_tuning->nonstop_delay_count == 7,
      "Accumulated breakaway detection keeps the units it arrived in");
  auto late = DsPlayTrackerCreateCpuTracker(crop, yaml, geometry);
  ok &= expect(
      late.ok() && context.detector_runtime_tuning &&
          DsPlayTrackerApplyCpuRuntimeTuning(&*late, *context.detector_runtime_tuning).ok() &&
          same_detection(
              late->play_tracker->breakaway_detection(),
              context.play_trackers[0].play_tracker->breakaway_detection()) &&
          near(late->play_tracker->breakaway_detection().min_considered_group_velocity, 4.0f) &&
          late->play_tracker->breakaway_detection().nonstop_delay_count == 28,
      "A source created later converts the accumulated breakaway detection once");
  return ok;
}

} // namespace

int main() {
  const YAML::Node yaml = YAML::Load(R"(
camera-name: GoPro
no-wide-start: false
ignore-referees: false
ignore-goalies: false
ignore-largest-bbox: false
max-speed-ratio-x: 2.0
max-speed-ratio-y: 3.0
max-accel-ratio-x: 4.0
max-accel-ratio-y: 5.0
follower-box-min-height-ratio: 0.3
zoom-in-aggressiveness: 25
min-considered-group-velocity: 3.0
group-ratio-threshold: 0.5
breakaway-edge-bias: 0.7
group-velocity-speed-ratio: 0.3
scale-speed-constraints: 3.0
nonstop-delay-count: 2
overshoot-scale-speed-ratio: 0.7
overshoot-stop-delay-count: 6
live-boxes:
  - name: current_roi
    time-to-dest-speed-limit-frames: 20
    time-to-dest-stop-speed-threshold: 0.25
    resizing-stop-on-dir-change-delay: 4
    resizing-cancel-stop-on-opposite-dir: true
    resizing-stop-cancel-hysteresis-frames: 10
    resizing-stop-delay-cooldown-frames: 2
    resizing-time-to-dest-speed-limit-frames: 10
    resizing-time-to-dest-stop-speed-threshold: 0.35
  - name: current_roi_aspect
    stop-translation-on-dir-change-delay: 10
    cancel-stop-on-opposite-dir: true
    cancel-stop-hysteresis-frames: 2
    stop-delay-cooldown-frames: 2
    post-nonstop-stop-delay-count: 6
    time-to-dest-speed-limit-frames: 20
    time-to-dest-stop-speed-threshold: 0.25
    resizing-stop-on-dir-change-delay: 4
    resizing-cancel-stop-on-opposite-dir: true
    resizing-stop-cancel-hysteresis-frames: 10
    resizing-stop-delay-cooldown-frames: 2
    resizing-time-to-dest-speed-limit-frames: 10
    resizing-time-to-dest-stop-speed-threshold: 0.35
    sticky-size-ratio-to-frame-width: 10.0
    sticky-translation-gaussian-mult: 5.0
    unsticky-translation-size-ratio: 0.75
    scale-dest-width: 1.45
    scale-dest-height: 1.45
)");
  const hm::play_tracker::PlayTrackerConfig config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), yaml);
  if (!expect(config.living_boxes.size() == 2, "Expected fast and follower boxes"))
    return 1;
  const auto& fast = config.living_boxes[0];
  const auto& follower = config.living_boxes[1];
  bool ok = true;
  ok &= verify_player_exclusions(yaml);
  ok &= verify_role_size_overlap(yaml);
  ok &= verify_motion_units(yaml);
  ok &= verify_breakaway_detection_tuning(yaml);
  ok &= verify_breakaway_detection_units(yaml);
  ok &= expect(!config.no_wide_start && !config.ignore_largest_bbox, "Global baseline booleans should be honored");
  for (const char* key : {"no-wide-start", "no_wide_start"}) {
    for (const auto& [value, expected] : {std::pair{"true", true}, {"false", false}, {"1", true}, {"0", false}}) {
      YAML::Node bool_yaml = YAML::Clone(yaml);
      bool_yaml.remove("no-wide-start");
      bool_yaml[key] = YAML::Load(value);
      std::ostringstream diagnostics;
      auto* saved_stderr = std::cerr.rdbuf(diagnostics.rdbuf());
      const auto bool_config = gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), bool_yaml);
      std::cerr.rdbuf(saved_stderr);
      ok &= expect(bool_config.no_wide_start == expected, "no-wide-start must honor YAML booleans and legacy 0/1");
      // A rejected false value would otherwise pass by retaining the default.
      ok &= expect(diagnostics.str().empty(), "Valid no-wide-start values must parse without diagnostics");
    }
  }
  ok &= expect(
      config.ignore_largest_bbox_count == 1 && !config.ignore_oversized_bboxes &&
          config.oversized_bbox_percent == 100.0,
      "Legacy configs retain the default count and disabled percentage filter");
  YAML::Node size_yaml = YAML::Clone(yaml);
  size_yaml["ignore-largest-bbox-count"] = 3;
  size_yaml["ignore-oversized-bboxes"] = true;
  size_yaml["oversized-bbox-percent"] = 150;
  auto startup_motion = YAML::Clone(yaml);
  startup_motion["live-boxes"][1]["max-speed-x"] = 40;
  startup_motion["live-boxes"][1]["hstream-motion-overrides"]["max-speed-x"] = 12.3;
  auto startup_tracker = DsPlayTrackerCreateCpuTracker(hm::BBox(0, 0, 2000, 1000), startup_motion);
  ok &= expect(startup_tracker.ok(), "Canonical motion startup must create a tracker");
  if (startup_tracker.ok()) {
    ok &= expect(
        near(startup_tracker->play_tracker_config.living_boxes[1].max_speed_x, 12.3f) &&
            near(startup_tracker->base_play_tracker_config.living_boxes[1].max_speed_x, 40.f),
        "Startup motion must retain its distinct native reset limit");
    DsPlayTrackerRuntimeTuning reset_motion;
    reset_motion.apply_to_fast_box = false;
    reset_motion.apply_to_follower_box = true;
    reset_motion.max_speed_x = 0;
    ok &= expect(
        DsPlayTrackerApplyCpuRuntimeTuning(&*startup_tracker, reset_motion).ok() &&
            near(startup_tracker->play_tracker_config.living_boxes[1].max_speed_x, 40.f),
        "Clearing startup motion live must restore native tuning");
  }
  const auto size_config = gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), size_yaml);
  ok &= expect(
      size_config.ignore_largest_bbox_count == 3 && size_config.ignore_oversized_bboxes &&
          size_config.oversized_bbox_percent == 150,
      "Native YAML player size settings are parsed");
  ok &= expect(config.play_detector.overshoot_stop_delay_count == 6, "Breakaway braking should come from YAML");
  ok &= expect(
      near(fast.max_speed_x, 36.0f) && near(fast.max_speed_y, 54.0f) && near(fast.max_accel_x, 4.4f) &&
          near(fast.max_accel_y, 5.5f) && near(fast.max_speed_w, 20.0f) && near(fast.max_speed_h, 30.0f) &&
          near(fast.max_accel_w, 4.4f) && near(fast.max_accel_h, 5.5f) && near(follower.max_speed_x, 24.0f) &&
          near(follower.max_speed_y, 36.0f) && near(follower.max_accel_x, 4.0f) && near(follower.max_accel_y, 5.0f) &&
          near(follower.max_speed_w, 13.333333f) && near(follower.max_speed_h, 20.0f) &&
          near(follower.max_accel_w, 4.0f) && near(follower.max_accel_h, 5.0f),
      "Baseline speed and acceleration ratios should scale native arena-derived constraints");
  ok &= expect(near(follower.min_height, 300.0f), "Follower minimum height ratio should use the arena height");
  ok &= expect(
      near(follower.size_ratio_thresh_shrink_dw, 0.08f) && near(follower.size_ratio_thresh_shrink_dh, 0.10f),
      "Default zoom-in aggressiveness must preserve the native sticky shrink thresholds exactly");

  YAML::Node eager_zoom_yaml = YAML::Clone(yaml);
  eager_zoom_yaml["zoom-in-aggressiveness"] = 100;
  const auto eager_zoom_config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), eager_zoom_yaml);
  ok &= expect(
      near(eager_zoom_config.living_boxes.back().size_ratio_thresh_shrink_dw, 0.008f) &&
          near(eager_zoom_config.living_boxes.back().size_ratio_thresh_shrink_dh, 0.010f),
      "Maximum zoom-in aggressiveness should lower follower shrink hysteresis to one tenth");
  YAML::Node reluctant_zoom_yaml = YAML::Clone(yaml);
  reluctant_zoom_yaml["zoom-in-aggressiveness"] = 0;
  const auto reluctant_zoom_config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), reluctant_zoom_yaml);
  ok &= expect(
      near(reluctant_zoom_config.living_boxes.back().size_ratio_thresh_shrink_dw, 0.16f) &&
          near(reluctant_zoom_config.living_boxes.back().size_ratio_thresh_shrink_dh, 0.20f),
      "Minimum zoom-in aggressiveness should double follower shrink hysteresis");
  ok &= expect(
      fast.time_to_dest_speed_limit_frames == 20 && near(fast.time_to_dest_stop_speed_threshold, 0.25f) &&
          fast.resizing_stop_on_dir_change_delay == 4 && fast.resizing_cancel_stop_on_opposite_dir &&
          fast.resizing_stop_cancel_hysteresis_frames == 10 && fast.resizing_stop_delay_cooldown_frames == 2 &&
          fast.resizing_time_to_dest_speed_limit_frames == 10 &&
          near(fast.resizing_time_to_dest_stop_speed_threshold, 0.35f),
      "Fast-box timing and stop thresholds should be parsed from the materialized baseline");
  ok &= expect(
      follower.stop_translation_on_dir_change_delay == 10 && follower.cancel_stop_on_opposite_dir &&
          follower.cancel_stop_hysteresis_frames == 2 && follower.stop_delay_cooldown_frames == 2 &&
          follower.post_nonstop_stop_delay_count == 6,
      "Follower braking defaults should be parsed from the materialized baseline");

  YAML::Node reordered_yaml = YAML::Clone(yaml);
  YAML::Node reordered_boxes(YAML::NodeType::Sequence);
  YAML::Node reordered_fast = YAML::Clone(yaml["live-boxes"][0]);
  reordered_fast["stop-translation-on-dir-change-delay"] = 11;
  YAML::Node reordered_follower = YAML::Clone(yaml["live-boxes"][1]);
  reordered_follower["stop-translation-on-dir-change-delay"] = 22;
  YAML::Node additional_box = YAML::Clone(yaml["live-boxes"][0]);
  additional_box["name"] = "operator_extra";
  additional_box["stop-translation-on-dir-change-delay"] = 33;
  reordered_boxes.push_back(reordered_follower);
  reordered_boxes.push_back(additional_box);
  reordered_boxes.push_back(reordered_fast);
  reordered_yaml["live-boxes"] = reordered_boxes;
  const hm::play_tracker::PlayTrackerConfig reordered_config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), reordered_yaml);
  ok &= expect(
      reordered_config.living_boxes.size() == 3 &&
          reordered_config.living_boxes[0].stop_translation_on_dir_change_delay == 11 &&
          reordered_config.living_boxes[1].stop_translation_on_dir_change_delay == 33 &&
          reordered_config.living_boxes[2].stop_translation_on_dir_change_delay == 22 &&
          near(reordered_config.living_boxes[2].min_height, 300.0f),
      "Native tracker construction must normalize fast first and follower last while retaining additional boxes");

  NvDsBatchMeta* draw_batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* draw_frame_meta = draw_batch ? nvds_acquire_frame_meta_from_pool(draw_batch) : nullptr;
  if (!expect(draw_batch && draw_frame_meta, "Expected DeepStream metadata for arbitrary-box draw test")) {
    if (draw_batch)
      nvds_destroy_batch_meta(draw_batch);
    return 1;
  }
  draw_frame_meta->source_id = 0;
  draw_frame_meta->source_frame_width = 2000;
  draw_frame_meta->source_frame_height = 1000;
  nvds_add_frame_meta_to_batch(draw_batch, draw_frame_meta);
  NvBufSurfaceParams draw_surface{};
  draw_surface.width = 2000;
  draw_surface.height = 1000;
  DsPlayTrackerCtx draw_context;
  DsPlayTrackerCtxSetDraw(&draw_context, true);
  ok &= expect(
      draw_context.draw.load(std::memory_order_relaxed),
      "Play-tracker display metadata must be live-toggleable on an active context");
  draw_context.arena_box = hm::BBox(0, 0, 2000, 1000);
  auto& draw_tracker = draw_context.play_trackers[0];
  draw_tracker.base_play_tracker_config = reordered_config;
  draw_tracker.play_tracker_config = reordered_config;
  draw_tracker.play_tracker = std::make_unique<hm::play_tracker::PlayTracker>(draw_context.arena_box, reordered_config);
  GstDsPlayTrackerFrame draw_frame;
  draw_frame.frame_meta = draw_frame_meta;
  draw_frame.input_surf_params = &draw_surface;
  draw_frame.play_tracker_results.tracking_boxes = {
      hm::BBox(100, 100, 300, 300), hm::BBox(400, 100, 600, 300), hm::BBox(700, 100, 900, 300)};
  const absl::Status draw_status = DsPlayTrackerDrawToDisplayMeta(&draw_context, draw_frame);
  ok &= expect(draw_status.ok(), "Display drawing must support more than two live boxes");
  DsPlayTrackerCtxSetPreviewOverlayFlags(&draw_context, kPreviewOverlayPlayers);
  ok &= expect(
      draw_context.draw.load(std::memory_order_relaxed),
      "Enabling preview metadata must preserve a configured production draw=true state");
  NvDsBatchMeta* preview_batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* preview_frame_meta = preview_batch ? nvds_acquire_frame_meta_from_pool(preview_batch) : nullptr;
  ok &= expect(preview_batch && preview_frame_meta, "Expected DeepStream metadata for preview-only draw test");
  if (preview_frame_meta) {
    preview_frame_meta->source_id = 0;
    preview_frame_meta->source_frame_width = 2000;
    preview_frame_meta->source_frame_height = 1000;
    nvds_add_frame_meta_to_batch(preview_batch, preview_frame_meta);
    GstDsPlayTrackerFrame preview_frame = draw_frame;
    preview_frame.frame_meta = preview_frame_meta;
    DsPlayTrackerCtxSetDraw(&draw_context, false);
    DsPlayTrackerCtxSetPreviewOverlayFlags(&draw_context, 0);
    ok &= expect(
        DsPlayTrackerAttachPreviewSnapshot(&draw_context, preview_frame) &&
            !hm::preview_overlay::find_overlay_snapshot_meta(preview_frame_meta) &&
            preview_frame_meta->display_meta_list == nullptr,
        "Disabled preview overlays must not allocate a snapshot or production display metadata");
    DsPlayTrackerCtxSetPreviewOverlayFlags(&draw_context, kPreviewOverlayPlay | kPreviewOverlayTransformRequired);
    ok &= expect(
        !draw_context.draw.load(std::memory_order_relaxed),
        "Preview selection must preserve the configured production draw state");
    const bool preview_attached = DsPlayTrackerAttachPreviewSnapshot(&draw_context, preview_frame);
    const auto* preview_snapshot = hm::preview_overlay::find_overlay_snapshot_meta(preview_frame_meta);
    ok &= expect(
        preview_attached && preview_snapshot && !preview_snapshot->play_rects.empty() &&
            preview_frame_meta->display_meta_list == nullptr,
        "Preview play geometry must be snapshotted without contaminating production display metadata");
  }
  if (preview_batch)
    nvds_destroy_batch_meta(preview_batch);
  DsPlayTrackerRuntimeTuning zoom_tuning;
  zoom_tuning.apply_to_fast_box = false;
  zoom_tuning.apply_to_follower_box = false;
  zoom_tuning.update_motion_tuning = false;
  zoom_tuning.zoom_in_aggressiveness = 100;
  const absl::Status zoom_status = DsPlayTrackerCtxApplyRuntimeTuning(&draw_context, zoom_tuning);
  ok &= expect(
      zoom_status.ok() &&
          near(draw_tracker.play_tracker_config.living_boxes.back().size_ratio_thresh_shrink_dw, 0.008f) &&
          near(draw_tracker.play_tracker_config.living_boxes.back().size_ratio_thresh_shrink_dh, 0.010f) &&
          near(draw_tracker.play_tracker_config.living_boxes.front().size_ratio_thresh_shrink_dw, 0.08f),
      "Live zoom tuning must update only the follower shrink decision without recreating the tracker");
  // The UIs expose one frame-size ratio, so naming one axis moves both. The
  // startup configuration keeps its two independent keys.
  const auto width_only = DsPlayTrackerLoadRuntimeTuningContents(R"(
play-tracker:
  hstream-apply-to-fast-box: false
  hstream-apply-to-follower-box: true
  live-boxes:
    - {}
    - {}
  hstream-runtime-tuning:
    scale-dest-width: 1.8
)");
  ok &= expect(
      width_only.ok() && width_only->scale_dest_width.has_value() && near(*width_only->scale_dest_width, 1.8f) &&
          width_only->scale_dest_height.has_value() && near(*width_only->scale_dest_height, 1.8f),
      "One frame-size axis must move both");
  const auto both_axes = DsPlayTrackerLoadRuntimeTuningContents(R"(
play-tracker:
  hstream-apply-to-fast-box: false
  hstream-apply-to-follower-box: true
  live-boxes:
    - {}
    - {}
  hstream-runtime-tuning:
    scale-dest-width: 1.8
    scale-dest-height: 1.2
)");
  ok &= expect(
      both_axes.ok() && near(*both_axes->scale_dest_width, 1.8f) && near(*both_axes->scale_dest_height, 1.2f),
      "Naming both axes must keep both");
  ok &= expect(
      !DsPlayTrackerLoadRuntimeTuningContents(R"(
play-tracker:
  hstream-apply-to-follower-box: true
  live-boxes:
    - {}
    - {}
  hstream-runtime-tuning:
    scale-dest-width: 0.9
)")
           .ok(),
      "A frame smaller than the play it follows must be refused");
  ok &= expect(
      width_only.ok() && DsPlayTrackerCtxApplyRuntimeTuning(&draw_context, *width_only).ok() &&
          near(draw_tracker.play_tracker_config.living_boxes.back().scale_dest_width, 1.8f) &&
          near(draw_tracker.play_tracker_config.living_boxes.back().scale_dest_height, 1.8f),
      "Live frame-size tuning must reach the follower box");
  ok &= expect(
      draw_context.follower_box_runtime_tuning && draw_context.follower_box_runtime_tuning->scale_dest_width == 1.8f &&
          draw_context.follower_box_runtime_tuning->scale_dest_height == 1.8f,
      "A recreated tracker must retain the live follower scale");
  const auto fast_scale = draw_tracker.play_tracker_config.living_boxes.front().scale_dest_width;
  for (bool both_targets : {false, true}) {
    auto scale = *width_only;
    scale.apply_to_fast_box = true;
    scale.apply_to_follower_box = both_targets;
    scale.scale_dest_width = scale.scale_dest_height = both_targets ? 1.45f : 1.9f;
    scale.zoom_in_aggressiveness = 25;
    ok &= expect(
        DsPlayTrackerCtxApplyRuntimeTuning(&draw_context, scale).ok() &&
            near(draw_tracker.play_tracker_config.living_boxes.front().scale_dest_width, fast_scale) &&
            near(draw_tracker.play_tracker_config.living_boxes.back().scale_dest_width, *scale.scale_dest_width) &&
            draw_context.follower_box_runtime_tuning->scale_dest_width == scale.scale_dest_width &&
            !draw_context.fast_box_runtime_tuning->scale_dest_width,
        "Follower framing and reset must ignore the motion target selectors and leave fast scale unchanged");
  }
  const auto size_tuning = DsPlayTrackerLoadRuntimeTuningContents(R"(
play-tracker:
  hstream-apply-to-fast-box: false
  hstream-apply-to-follower-box: false
  hstream-runtime-tuning:
    ignore-largest-bbox-count: 2
    ignore-oversized-bboxes: true
    oversized-bbox-percent: 100
)");
  auto* original_tracker = draw_tracker.play_tracker.get();
  ok &= expect(
      size_tuning.ok() && DsPlayTrackerCtxApplyRuntimeTuning(&draw_context, *size_tuning).ok() &&
          draw_tracker.play_tracker.get() == original_tracker &&
          draw_tracker.play_tracker_config.ignore_largest_bbox_count == 2 &&
          draw_tracker.play_tracker_config.ignore_oversized_bboxes,
      "Live size filters apply independently of box selection and retain tracker history");
  DsPlayTrackerRuntimeTuning percent_only;
  percent_only.apply_to_follower_box = false;
  percent_only.oversized_bbox_percent = 125;
  ok &= expect(
      DsPlayTrackerCtxApplyRuntimeTuning(&draw_context, percent_only).ok() &&
          draw_tracker.play_tracker_config.ignore_largest_bbox_count == 2 && draw_context.detector_runtime_tuning &&
          draw_context.detector_runtime_tuning->ignore_largest_bbox_count == 2 &&
          draw_context.detector_runtime_tuning->ignore_oversized_bboxes == true &&
          draw_context.detector_runtime_tuning->oversized_bbox_percent == 125,
      "Sparse updates preserve previous size settings for newly created sources and seeks");
  for (const std::string field :
       {"ignore-largest-bbox-count: -1",
        "ignore-largest-bbox-count: 1.5",
        "oversized-bbox-percent: -1",
        "oversized-bbox-percent: .nan",
        "ignore-oversized-bboxes: invalid"}) {
    ok &= expect(
        !DsPlayTrackerLoadRuntimeTuningContents(
             "play-tracker:\n  hstream-apply-to-follower-box: false\n  hstream-runtime-tuning:\n    " + field + "\n")
             .ok(),
        "Invalid live size filtering settings must be rejected");
  }
  nvds_destroy_batch_meta(draw_batch);

  YAML::Node one_box_yaml = YAML::Clone(yaml);
  YAML::Node one_box_sequence(YAML::NodeType::Sequence);
  YAML::Node one_box = YAML::Clone(yaml["live-boxes"][1]);
  one_box["name"] = "operator_only";
  one_box["stop-translation-on-dir-change-delay"] = 44;
  one_box_sequence.push_back(one_box);
  one_box_yaml["live-boxes"] = one_box_sequence;
  const hm::play_tracker::PlayTrackerConfig one_box_config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 2000, 1000), one_box_yaml);
  ok &= expect(
      one_box_config.living_boxes.size() == 1 &&
          one_box_config.living_boxes[0].stop_translation_on_dir_change_delay == 44 &&
          near(one_box_config.living_boxes[0].min_height, 300.0f),
      "A native one-box tracker config must retain one box and use it for both fast and follower roles");

  const std::filesystem::path validation_path = std::filesystem::temp_directory_path() /
      ("playtracker-baseline-validation-" + std::to_string(::getpid()) + ".yaml");
  YAML::Node document(YAML::NodeType::Map);
  document["play-tracker"] = YAML::Clone(yaml);
  std::ofstream(validation_path) << YAML::Dump(document) << '\n';
  const absl::Status valid_status = DsPlayTrackerValidateConfigFile(validation_path.string());
  document["play-tracker"] = YAML::Clone(one_box_yaml);
  std::ofstream(validation_path) << YAML::Dump(document) << '\n';
  const absl::Status one_box_status = DsPlayTrackerValidateConfigFile(validation_path.string());
  document["play-tracker"] = YAML::Clone(yaml);
  document["play-tracker"]["no-wide-start"] = "not-a-boolean";
  std::ofstream(validation_path) << YAML::Dump(document) << '\n';
  const absl::Status malformed_status = DsPlayTrackerValidateConfigFile(validation_path.string());
  document["play-tracker"] = YAML::Clone(yaml);
  document["play-tracker"]["zoom-in-aggressiveness"] = 101;
  std::ofstream(validation_path) << YAML::Dump(document) << '\n';
  const absl::Status invalid_zoom_status = DsPlayTrackerValidateConfigFile(validation_path.string());
  std::filesystem::remove(validation_path);
  ok &= expect(
      valid_status.ok() && one_box_status.ok() && !malformed_status.ok() && !invalid_zoom_status.ok(),
      "Native validation must accept one-box compatibility and type-check every baseline-backed tracker field");
  return ok ? 0 : 1;
}
