#include "hstream/src/libs/tracking/ProgramTracking.h"
#include "hstream/src/libs/tracking/ProgramCameraConfig.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
} // namespace
int main() {
  try {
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
    auto scaled_yaml = YAML::Clone(yaml);
    scaled_yaml["motion-reference-width"] = 2000;
    scaled_yaml["motion-reference-height"] = 1000;
    scaled_yaml["motion-reference-fps"] = 30;
    const hm::BBox rink(500, 400, 4500, 3400), canvas(0, 0, 5000, 4000);
    auto scaled_camera = hm::tracking::ProgramCamera::Create(canvas, scaled_yaml, rink);
    Check(scaled_camera.ok(), "Create camera with explicit rink geometry");
    Check(!(*scaled_camera)->Process({}, 0).ok(), "Reject absent source FPS");
    Check((*scaled_camera)->Reset().ok(), "Reset after invalid source FPS");
    const auto scaled_config = gst_hm_playtracker::create_play_tracker_config(
        canvas, scaled_yaml, true, gst_hm_playtracker::CameraGeometry{rink, 60});
    // The widest shot stays the picture. Deriving it from the reference rink
    // instead would cap the frame at the rink's own height, which a 16:9
    // aspect turns into a narrower frame than the canvas allows.
    for (const auto& box : scaled_config.living_boxes) {
      Check(
          std::abs(box.max_width - canvas.width()) < .001f && std::abs(box.max_height - canvas.height()) < .001f,
          "Scaled camera size limits must follow the canvas, not the rink");
    }
    Check(
        std::abs(scaled_config.living_boxes.back().min_height - rink.height() * .3f) < .001f,
        "Scaled tightest frame must follow the rink");
    // The rink above exceeds the reference on both axes, so a conversion of
    // the limits would saturate at the same clamp and this would hold either
    // way. Repeat it against a reference larger than the rink, where the two
    // differ, so a regression in the engine's half is caught here too.
    auto small_rink_yaml = YAML::Clone(scaled_yaml);
    small_rink_yaml["motion-reference-width"] = 8000;
    small_rink_yaml["motion-reference-height"] = 6000;
    const auto small_rink_config = gst_hm_playtracker::create_play_tracker_config(
        canvas, small_rink_yaml, true, gst_hm_playtracker::CameraGeometry{rink, 60});
    for (const auto& box : small_rink_config.living_boxes) {
      Check(
          std::abs(box.max_width - canvas.width()) < .001f && std::abs(box.max_height - canvas.height()) < .001f,
          "Size limits must follow the canvas when the rink is under the reference");
    }
    hm::play_tracker::PlayTracker expected_camera(canvas, scaled_config);
    for (int frame = 0; frame < 60; ++frame) {
      std::vector<hm::tracking::Observation> tracks;
      std::vector<size_t> ids;
      std::vector<hm::BBox> boxes;
      for (size_t id = 1; id <= 5; ++id) {
        const float x = 1800 + id * 100 + frame * 4;
        ids.push_back(id);
        boxes.emplace_back(x, 1500, x + 40, 1700);
        tracks.push_back({id, {x, 1500, x + 40, 1700, .9f, 0, 0}});
      }
      const auto actual = (*scaled_camera)->Process(tracks, 60);
      const auto expected = expected_camera.forward(ids, boxes).tracking_boxes.back();
      Check(
          actual.ok() && actual->has_value() && std::abs((**actual).left - expected.left) < .001f &&
              std::abs((**actual).top - expected.top) < .001f &&
              std::abs((**actual).width() - expected.width()) < .001f,
          "Program adapter must use actual FPS and unpadded rink bounds");
    }
    Check(!(*scaled_camera)->Process({}, 30).ok(), "Reject a cadence change with retained velocity state");
    auto motion_yaml = YAML::Clone(yaml);
    motion_yaml["live-boxes"][1]["max-speed-x"] = 40;
    motion_yaml["live-boxes"][1]["hstream-motion-overrides"]["max-speed-x"] = 12.3;
    const hm::BBox motion_arena(0, 0, 2000, 1000);
    const auto active_motion = gst_hm_playtracker::create_play_tracker_config(motion_arena, motion_yaml);
    const auto base_motion = gst_hm_playtracker::create_play_tracker_config(motion_arena, motion_yaml, false);
    Check(
        std::abs(active_motion.living_boxes[1].max_speed_x - 12.3f) < 0.0001f &&
            base_motion.living_boxes[1].max_speed_x == 40.f &&
            active_motion.living_boxes[0].max_speed_x == base_motion.living_boxes[0].max_speed_x &&
            active_motion.living_boxes[1].max_speed_w == base_motion.living_boxes[1].max_speed_w,
        "Shared camera startup overrides must preserve per-box reset and resize tuning");

    for (int role : {1, 2}) {
      for (bool excluded : {false, true}) {
        auto role_config = YAML::Clone(yaml);
        role_config["person-roles"]["goalie"] = 1;
        role_config["person-roles"]["referee"] = 2;
        role_config[role == 1 ? "ignore-goalies" : "ignore-referees"] = excluded;
        auto camera = hm::tracking::ProgramCamera::Create(hm::BBox(0, 0, 2000, 1000), role_config);
        Check(camera.ok(), camera.status().ToString());
        auto output = (*camera)->Process({{1, {400, 200, 440, 300, .9f, role, 0}}});
        Check(
            output.ok() && output->has_value() != excluded,
            "Role camera inclusion did not follow its independent switch");
      }
    }
    // Compare AMD's metadata camera adapter to an independently selected subject
    // list. A large ref, a smaller ref, mixed top-two and sparse frames all use
    // the same motion history across repeated frames.
    for (int role : {1, 2}) {
      for (int scenario = 0; scenario < 4; ++scenario) {
        auto settings = YAML::Clone(yaml);
        settings["person-roles"]["goalie"] = 1;
        settings["person-roles"]["referee"] = 2;
        settings["ignore-referees"] = settings["ignore-goalies"] = true;
        settings["ignore-largest-bbox"] = true;
        settings["ignore-largest-bbox-count"] = scenario == 2 ? 2 : 1;
        const hm::BBox arena(0, 0, 2000, 1000);
        auto camera = hm::tracking::ProgramCamera::Create(arena, settings);
        Check(camera.ok(), camera.status().ToString());
        auto expected_config = gst_hm_playtracker::create_play_tracker_config(arena, settings);
        expected_config.ignore_largest_bbox_count = scenario == 1 || scenario == 2 ? 1 : 0;
        hm::play_tracker::PlayTracker expected_camera(arena, expected_config);
        for (int frame = 0; frame < 25; ++frame) {
          std::vector<hm::tracking::Observation> observations;
          std::vector<size_t> ids;
          std::vector<hm::BBox> boxes;
          for (int i = 0; i < (scenario == 3 ? 4 : 6); ++i) {
            const bool excluded = i == (scenario == 1 ? 1 : 0) || (scenario == 2 && i == 2);
            const float x = 200 + i * 200 + frame;
            const float w = 100 - i * 10;
            observations.push_back({size_t(i + 1), {x, 300, x + w, 400, .9f, excluded ? role : 0, 0}});
            if (!excluded) {
              ids.push_back(i + 1);
              boxes.emplace_back(x, 300, x + w, 400);
            }
          }
          const auto actual = (*camera)->Process(observations);
          const auto expected = expected_camera.forward(ids, boxes).tracking_boxes.back();
          Check(
              actual.ok() && actual->has_value() && std::abs((**actual).left - expected.left) < .001f &&
                  std::abs((**actual).top - expected.top) < .001f &&
                  std::abs((**actual).width() - expected.width()) < .001f,
              "AMD camera must rank people before excluding roles");
        }
      }
    }
    cv::Mat mask(1000, 2000, CV_8UC1, cv::Scalar(0));
    mask(cv::Rect(100, 200, 1800, 600)).setTo(255);
    const hm::tracking::TrackerConfig tuning{.25, .6, .7, .8, .5, .7, true, 30, 2, 512, 8 * 1024 * 1024};
    auto created = hm::tracking::ProgramTracking::Create(mask, yaml, tuning, -.1f, .1f);
    Check(created.ok(), created.status().ToString());
    auto program = std::move(*created);
    Check(!program->Process(0, 2001, 1000, {}).ok(), "reject incompatible mask geometry");
    auto empty = program->Process(0, 2000, 1000, {});
    Check(empty.ok() && !empty->crop, "empty initial frames do not seed camera");
    const std::vector<hm::detection::Proposal> officials{{1600, 400, 1640, 500, .9f, 1, 4}};
    auto official_first = program->Process(1, 2000, 1000, officials);
    Check(official_first.ok() && !official_first->crop, "tentative officials do not seed camera");
    auto official_second = program->Process(2, 2000, 1000, officials);
    Check(
        official_second.ok() && official_second->tracks.size() == 1 && !official_second->crop,
        "confirmed officials retain tracks without seeding camera");
    Check(program->Reset().ok(), "reset official-only sequence");
    Check(program->Process(0, 2000, 1000, {}).ok(), "start mixed-class sequence");
    std::vector<hm::detection::Proposal> detections{
        {400, 200, 440, 300, .9f, 0, 0},
        {600, 250, 640, 350, .9f, 0, 1},
        {800, 300, 840, 400, .9f, 0, 2},
        {20, 10, 60, 80, .9f, 0, 3},
        officials.front()};
    auto first = program->Process(1, 2000, 1000, detections);
    Check(
        first.ok() && first->detections.size() == 4 && first->tracks.empty() && !first->crop,
        "mask spectators before tracking and wait for confirmed tracks");
    auto second = program->Process(2, 2000, 1000, detections);
    Check(second.ok() && second->tracks.size() == 4 && second->crop, "confirmed players drive Program camera");
    const auto first_id = second->tracks.front().id;
    const auto arena =
        gst_hm_playtracker::program_camera_arena(hm::BBox(0, 0, 2000, 1000), hm::BBox(100, 200, 1899, 799));
    hm::play_tracker::PlayTracker reference(arena, gst_hm_playtracker::create_play_tracker_config(arena, yaml));
    // Compare each composed step against the existing native camera engine,
    // using the actual track identities produced by the new association stage.
    for (uint64_t frame = 2; frame < 15; ++frame) {
      auto output = frame == 2 ? std::move(second) : program->Process(frame, 2000, 1000, detections);
      Check(output.ok() && output->crop, "Program retains camera output");
      std::vector<size_t> ids;
      std::vector<hm::BBox> boxes;
      for (const auto& track : output->tracks) {
        const auto& p = track.box;
        if (p.class_id != 0)
          continue;
        ids.push_back(track.id);
        boxes.emplace_back(p.left, p.top, p.right, p.bottom);
      }
      const auto expected = reference.forward(ids, boxes).tracking_boxes.back();
      const auto actual = *output->crop;
      Check(
          actual.left == expected.left && actual.top == expected.top && actual.right == expected.right &&
              actual.bottom == expected.bottom,
          "native camera parity with mixed-class tracks");
      Check(
          std::isfinite(actual.left) && std::isfinite(actual.top) && actual.width() > 0 && actual.height() > 0,
          "finite positive camera crop");
      for (auto& p : detections) {
        p.left += 2;
        p.right += 2;
      }
    }
    auto lost = program->Process(15, 2000, 1000, {});
    Check(lost.ok() && lost->tracks.empty() && lost->crop, "lost predictions do not become observations");
    Check(!program->Process(17, 2000, 1000, {}).ok(), "discontinuities require reset");
    Check(!program->Process(16, 2000, 1000, {}).ok(), "failed processing retires Program state");
    Check(program->Reset().ok(), "reset Program history");
    empty = program->Process(0, 2000, 1000, {});
    Check(empty.ok() && !empty->crop, "reset clears camera initialization");
    Check(program->Process(1, 2000, 1000, detections).ok(), "new tentative tracks");
    second = program->Process(2, 2000, 1000, detections);
    Check(
        second.ok() && !second->tracks.empty() && second->tracks.front().id > first_id,
        "reset preserves monotonic identities");
    std::cout << "Program mask, tracking, native camera parity and reset checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
