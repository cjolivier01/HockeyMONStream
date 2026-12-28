#include "hstream/src/libs/playtracker_replay/ReplaySession.h"

#include <opencv2/opencv.hpp>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"
#include "hockeymon/csrc/play_tracker/PlayerSizeFilter.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/PlayTrackerTelemetryCsv.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/PlayTrackerTelemetryDb.h"
#include "hstream/src/libs/recording/Database.h"
#include "yaml-cpp/yaml.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::playtracker_replay;
void check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
const char* kConfig = R"(play-tracker:
  camera-name: GoPro
  no-wide-start: 0
  ignore-largest-bbox: false
  max-speed-ratio-x: 1.0
  max-speed-ratio-y: 1.0
  max-accel-ratio-x: 1.0
  max-accel-ratio-y: 1.0
  follower-box-min-height-ratio: 0.3
  zoom-in-aggressiveness: 25
  live-boxes:
    - name: current_roi
    - name: current_roi_aspect
      dynamic-acceleration-scaling: 0
      sticky-translation: false
      sticky-sizing: false
)";
template <class Exporter = hm::playtracker::PlayTrackerTelemetryCsv>
std::string fixture(
    const fs::path& directory,
    bool legacy = false,
    bool skipped_tick = false,
    unsigned width = 3840,
    unsigned height = 2160,
    double fps = 10,
    bool guided = false,
    std::size_t ticks = 300,
    bool continuous = false,
    bool zooming = false,
    bool roles = false,
    int role_size_policy = 0,
    bool near_tie = false,
    bool gathering = false) {
  fs::create_directories(directory);
  const hm::BBox arena(40, 0, width - 40, height);
  // A zooming recording keeps the frame's dead bands and spreads its skaters
  // steadily, so that the frame's size changes on every step.
  std::string config = kConfig;
  if (zooming) {
    for (const std::string key : {"sticky-translation: ", "sticky-sizing: "}) {
      const auto at = config.find(key + "false");
      check(at != std::string::npos, "fixture config has the follower's dead-band switches");
      config.replace(at + key.size(), 5, "true");
    }
  }
  if (gathering) {
    // The stop that follows the fast box's change of direction takes eight frames, which is what a Program run
    // makes of the baseline's four at twice the reference frame rate.
    auto document = YAML::Load(config);
    document["play-tracker"]["live-boxes"][0]["resizing-stop-on-dir-change-delay"] = 8;
    config = YAML::Dump(document);
  }
  if (roles) {
    auto document = YAML::Load(config);
    document["play-tracker"]["person-roles"]["goalie"] = 1;
    document["play-tracker"]["person-roles"]["referee"] = 2;
    document["play-tracker"]["ignore-referees"] = true;
    document["play-tracker"]["ignore-goalies"] = true;
    if (role_size_policy) {
      document["play-tracker"]["ignore-largest-bbox"] = true;
      document["play-tracker"]["ignore-largest-bbox-count"] = 1;
    }
    config = YAML::Dump(document);
  }
  auto created = DsPlayTrackerCreateCpuTracker(arena, YAML::Load(config)["play-tracker"]);
  check(created.ok(), created.status().ToString());
  auto tracker = std::move(*created);
  Exporter exporter;
  const auto status = exporter.Start(
      directory.string(),
      hm::playtracker::TelemetryConfigArtifact{"original.yaml", config},
      hm::playtracker::TelemetryConfigArtifact{"effective.yaml", config});
  check(status.ok(), status.ToString());
  auto geometry = std::make_shared<hm::playtracker::TelemetryGeometry>();
  geometry->width = width;
  geometry->height = height;
  geometry->revision = "test-rink";
  geometry->encode_mask = [width, height] {
    cv::Mat mask(height, width, CV_8UC1, cv::Scalar(255));
    std::vector<unsigned char> png;
    check(cv::imencode(".png", mask, png), "encode fixture mask");
    return std::string(png.begin(), png.end());
  };
  hm::play_tracker::PlayTrackerResults previous_results;
  for (size_t tick = 0; tick <= ticks; ++tick) {
    // A gathering recording takes a checkpoint on every tick, so that one falls on each state it is made for.
    bool checkpoint = tick % 30 == 0 || gathering;
    if (!continuous && tick == 100) {
      const std::string tuning_yaml = R"(play-tracker:
  live-boxes: [{name: current_roi}, {name: current_roi_aspect}]
  hstream-runtime-tuning:
    max-speed-x: 3.0
)";
      const auto tuning = DsPlayTrackerLoadRuntimeTuningContents(tuning_yaml);
      check(tuning.ok(), tuning.status().ToString());
      check(DsPlayTrackerApplyCpuRuntimeTuning(&tracker, *tuning).ok(), "apply recorded tuning");
      check(
          exporter.TryRecordConfigEvent(
              {"runtime-tuning",
               "runtime-tuning-config-file",
               "tuning,\"config\npath.yaml",
               "play_tracker_runtime_tuning",
               tuning_yaml}),
          "write event");
      checkpoint = true;
    }
    if (!continuous && tick == 250) {
      auto next = DsPlayTrackerCreateCpuTracker(arena, YAML::Load(config)["play-tracker"]);
      tracker = std::move(*next);
      check(exporter.TryRecordDiscontinuity({"seek", "seek", "25", {}, {}}), "write seek");
      checkpoint = true;
    }
    hm::playtracker::TelemetrySample sample;
    sample.source_frame = tick;
    sample.source_id = 0;
    sample.width = width;
    sample.height = height;
    sample.pts_ns = 2000000000ULL + static_cast<uint64_t>(tick * 1e9 / fps);
    sample.seek_epoch = !continuous && tick >= 250 ? 1 : 0;
    std::vector<size_t> ids;
    std::vector<hm::BBox> boxes;
    std::vector<size_t> ranking_ids;
    std::vector<hm::BBox> ranking_boxes;
    std::vector<bool> role_keep;
    if (tick >= 3 && tick != 81 && tick != 82) {
      for (size_t player = 0; player < (near_tie ? 5 : 12); ++player) {
        // A gathering recording has its skaters in one column, 44 px wide.
        const float x = gathering ? 1750.0F
            : zooming             ? 1750 + (int(player % 4) - 2) * (130 + 4.0F * tick)
                                  : 1750 + 900 * std::sin(tick * 0.02) + (int(player % 4) - 2) * 130;
        const float y = 750 + (player / 4) * 140;
        const int class_id = near_tie ? (player == 4 ? 2 : 0) : roles ? int(player / 4) : 0;
        const float box_width = role_size_policy ? (class_id == 2 ? 400 : 44 + player * 5) : 44;
        hm::BBox box(x, y, x + box_width, y + 95);
        hm::playtracker::TelemetryTrack observation{player + 1, x, y, box_width, 95, 1, class_id};
        if (near_tie) {
          const float raw_x = player == 4 ? 199.1F : float(player) * 300;
          const float raw_width = player == 4 ? 111.2F : player == 0 ? 111.19998F : 40;
          const float scale = 1.5F;
          box = hm::BBox(raw_x * scale, 0, (raw_x + raw_width) * scale, 100 * scale);
          observation = {player + 1, raw_x * scale, 0, raw_width * scale, 100 * scale, 1, class_id};
          if (player == 4) {
            const float reconstructed_area =
                ((observation.left + observation.width) - observation.left) * observation.height;
            check(
                box.area() < boxes.front().area() && reconstructed_area > boxes.front().area(),
                "Scaled TLWH reconstruction must reverse the near area tie");
          }
        }
        ranking_ids.push_back(player + 1);
        ranking_boxes.push_back(box);
        role_keep.push_back(class_id == 0);
        if (class_id == 0) {
          ids.push_back(player + 1);
          boxes.push_back(box);
        }
        sample.tracks.push_back(observation);
      }
    }
    auto captured = DsPlayTrackerCaptureReplayInput(tracker, arena, ids, boxes, checkpoint);
    if (role_size_policy == 1 && !captured.checkpoint.empty()) {
      auto state = hm::play_tracker::deserialize_snapshot(captured.checkpoint);
      state.implementation = hm::play_tracker::kPlayTrackerSnapshotBeforeRoleSize;
      captured.checkpoint = hm::play_tracker::serialize_snapshot(state);
    }
    std::optional<int> largest_count;
    if (role_size_policy == 2)
      largest_count = hm::play_tracker::largest_count_after_role_filter(ranking_boxes, role_keep, 1);
    if (!(skipped_tick && tick == 85))
      previous_results = DsPlayTrackerStepCpu(&tracker, ids, boxes, largest_count);
    for (const auto& box : previous_results.tracking_boxes)
      sample.policy_boxes.push_back({box.left, box.top, box.width(), box.height()});
    if (guided && !sample.policy_boxes.empty()) {
      sample.native_program = sample.policy_boxes.back();
      sample.policy_boxes.back().left += 12;
    }
    if (!legacy) {
      hm::playtracker::TelemetryReplaySample replay;
      replay.arena = {arena.left, arena.top, arena.right, arena.bottom};
      replay.stepped = captured.stepped && !(skipped_tick && tick == 85);
      replay.has_received_tracks = captured.has_received_tracks;
      replay.reset_epoch = !continuous && tick >= 250 ? 1 : 0;
      replay.checkpoint = captured.checkpoint;
      replay.base_checkpoint = captured.base_checkpoint;
      for (size_t i = 0; i < ids.size(); ++i)
        replay.tracks.push_back({ids[i], {boxes[i].left, boxes[i].top, boxes[i].right, boxes[i].bottom}});
      if (role_size_policy != 1) {
        replay.ranking_tracks.emplace();
        for (size_t i = 0; i < ranking_ids.size(); ++i) {
          const auto& box = ranking_boxes[i];
          replay.ranking_tracks->push_back({ranking_ids[i], {box.left, box.top, box.right, box.bottom}});
        }
      }
      sample.replay = std::move(replay);
    }
    if constexpr (std::is_same_v<Exporter, hm::playtracker::PlayTrackerTelemetryDb>)
      check(exporter.TryEnqueue(std::move(sample), geometry), "enqueue database fixture sample");
    else
      check(exporter.TryEnqueue(std::move(sample)), "enqueue fixture sample");
  }
  const std::string path = exporter.output_manifest();
  exporter.MarkRunOutcome(hm::playtracker::TelemetryRunOutcome::kEndOfStream);
  exporter.Stop();
  if (legacy) {
    auto manifest = YAML::LoadFile(path);
    manifest["sidecars"].remove("replay");
    std::ofstream(path) << manifest;
  }
  return path;
}
bool same_frames(const std::vector<Frame>& a, const std::vector<Frame>& b, float tolerance = 0) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].sample_id != b[i].sample_id || a[i].pts_ns != b[i].pts_ns)
      return false;
    for (const auto& pair : {std::make_pair(a[i].fast, b[i].fast), std::make_pair(a[i].follower, b[i].follower)}) {
      if (pair.first.has_value() != pair.second.has_value())
        return false;
      if (pair.first &&
          (std::abs(pair.first->left - pair.second->left) > tolerance ||
           std::abs(pair.first->top - pair.second->top) > tolerance ||
           std::abs(pair.first->right - pair.second->right) > tolerance ||
           std::abs(pair.first->bottom - pair.second->bottom) > tolerance))
        return false;
    }
  }
  return true;
}

void check_panorama_geometry() {
  const auto accepted = [](uint32_t width, uint32_t height, uint32_t canvas_width, uint32_t canvas_height) {
    const auto status = ValidatePanoramaGeometry(width, height, canvas_width, canvas_height);
    check(
        status.ok(),
        std::to_string(width) + "x" + std::to_string(height) + " from " + std::to_string(canvas_width) + "x" +
            std::to_string(canvas_height) + ": " + status.ToString());
  };
  const auto rejected = [](uint32_t width, uint32_t height, uint32_t canvas_width, uint32_t canvas_height) {
    check(
        !ValidatePanoramaGeometry(width, height, canvas_width, canvas_height).ok(),
        "Incompatible panorama accepted: " + std::to_string(width) + "x" + std::to_string(height) + " from " +
            std::to_string(canvas_width) + "x" + std::to_string(canvas_height));
  };

  accepted(3840, 2160, 3840, 2160);
  accepted(1920, 1080, 3840, 2160);
  accepted(1919, 1079, 1919, 1079);
  accepted(1919, 1079, 3838, 2158);
  // Preserve the existing uniform-rescale allowance, including odd dimensions.
  accepted(1919, 1080, 1920, 1080);
  accepted(100, 98, 100, 100);
  accepted(98, 100, 100, 100);
  accepted(3840, 1660, 7680, 3321);
  // These are the production encoder's independently even-rounded outputs.
  // Short-axis rounding must not become a larger error on the long axis.
  accepted(8192, 2456, 10000, 3000);
  accepted(2456, 8192, 3000, 10000);
  accepted(4096, 1228, 10000, 3000);
  accepted(8192, 2732, 13802, 4606);
  accepted(2732, 8192, 4606, 13802);
  // Actual encoder floating-point products can round just below an even edge.
  accepted(8190, 6144, 8860, 6645);
  accepted(7680, 1022, 8415, 1122);
  accepted(1022, 7680, 1122, 8415);

  // At a common scale of 1/3, the short dimension rounds down from 33 2/3.
  accepted(100, 32, 300, 101);
  accepted(32, 100, 101, 300);
  // Here no common floating-point scale produces both requested dimensions:
  // at width 100 the short dimension advances to 34; just below it width is 98.
  rejected(100, 32, 300, 102);
  rejected(32, 100, 102, 300);
  rejected(100, 32, 300, 103);
  rejected(8192, 2454, 10000, 3000);
  rejected(8192, 2460, 10000, 3000);
  rejected(8192, 2456, 3000, 10000);
  rejected(1920, 720, 3840, 2160);
  rejected(0, 1080, 3840, 2160);
  rejected(1920, 0, 3840, 2160);
  rejected(1920, 1080, 0, 2160);
  rejected(1920, 1080, 3840, 0);

  const auto maximum = std::numeric_limits<uint32_t>::max();
  accepted(maximum, maximum, maximum, maximum);
  accepted(maximum - 1, maximum - 3, maximum, maximum - 1);
  rejected(maximum - 1, maximum - 5, maximum, maximum - 1);
}
} // namespace
int main(int argc, char** argv) {
  try {
    if ((argc == 3 || argc == 6) && std::string(argv[1]) == "--make-db-fixture") {
      std::cout << fixture<hm::playtracker::PlayTrackerTelemetryDb>(
                       argv[2],
                       false,
                       false,
                       argc == 6 ? std::stoul(argv[3]) : 3840,
                       argc == 6 ? std::stoul(argv[4]) : 2160,
                       argc == 6 ? std::stod(argv[5]) : 10)
                << '\n';
      return 0;
    }
    if ((argc == 3 || argc == 6 || argc == 7) &&
        (std::string(argv[1]) == "--make-fixture" || std::string(argv[1]) == "--make-legacy-fixture")) {
      const auto ticks = argc == 7 ? std::stoul(argv[6]) : 300;
      check(ticks > 0 && ticks <= 18000, "fixture tick count exceeds its bound");
      std::cout << fixture(
                       argv[2],
                       std::string(argv[1]) == "--make-legacy-fixture",
                       false,
                       argc >= 6 ? std::stoul(argv[3]) : 3840,
                       argc >= 6 ? std::stoul(argv[4]) : 2160,
                       argc >= 6 ? std::stod(argv[5]) : 10,
                       false,
                       ticks,
                       argc == 7)
                << '\n';
      return 0;
    }
    if (argc >= 3 && std::string(argv[1]) == "--recording") {
      PrepareOptions options;
      options.manifest_path = argv[2];
      options.prepare_overlays = true;
      if (argc > 3)
        options.start_seconds = std::stod(argv[3]);
      if (argc > 4)
        options.duration_seconds = std::stod(argv[4]);
      if (argc > 8)
        options.legacy_arena = hm::BBox(std::stof(argv[5]), std::stof(argv[6]), std::stof(argv[7]), std::stof(argv[8]));
      const auto session = ReplaySession::Prepare(options);
      check(session.ok(), session.status().ToString());
      DsPlayTrackerRuntimeTuning tuning;
      tuning.update_motion_tuning = false;
      const auto trial = (*session)->RunTrial("Recorded baseline", tuning);
      check(trial.ok(), trial.status().ToString());
      check(trial->frames.size() == (*session)->original().size(), "trial preserves recorded sample count");
      for (const auto& frame : (*session)->original())
        check(frame.overlays != nullptr, "recorded preview overlays are available");
      std::cout << (*session)->provenance() << "; " << (*session)->original().size()
                << " samples; camera trial and preview overlays validated; historical mask bytes="
                << (*session)->rink_mask_png().size() << "\n";
      return 0;
    }
    check_panorama_geometry();
    char tmp[] = "/tmp/hstream-replay-test-XXXXXX";
    check(mkdtemp(tmp), "temporary directory");
    const fs::path directory(tmp);
    PrepareOptions options;
    options.manifest_path = fixture(directory / "exact");
    options.start_seconds = 5;
    options.duration_seconds = 15;
    auto session = ReplaySession::Prepare(options);
    check(session.ok(), session.status().ToString());
    check((*session)->original().size() == 150, "exclusive out sample boundary");
    check(
        (*session)->original().front().sample_id == 51 && (*session)->original().back().sample_id == 201,
        "sample gap is preserved rather than treated as a media frame");
    PrepareOptions database_options = options;
    database_options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(directory / "database");
    auto database_session = ReplaySession::Prepare(database_options);
    check(database_session.ok(), database_session.status().ToString());
    check(
        same_frames((*database_session)->original(), (*session)->original()),
        "database preserves exact camera outputs");
    check(
        same_frames((*database_session)->baseline(), (*session)->baseline()),
        "database checkpoint replay matches CSV history");
    const fs::path sqlite3_path = fs::path(database_options.manifest_path).replace_extension(".sqlite3");
    fs::rename(database_options.manifest_path, sqlite3_path);
    PrepareOptions sqlite3_options = database_options;
    sqlite3_options.manifest_path = sqlite3_path;
    auto sqlite3_session = ReplaySession::Prepare(sqlite3_options);
    check(sqlite3_session.ok(), sqlite3_session.status().ToString());
    check(same_frames((*sqlite3_session)->original(), (*database_session)->original()), "sqlite3 current replay");
    sqlite3_options.recompute = false;
    auto sqlite3_recorded = ReplaySession::Prepare(sqlite3_options);
    check(sqlite3_recorded.ok(), sqlite3_recorded.status().ToString());
    check(
        same_frames((*sqlite3_recorded)->original(), (*database_session)->original()) &&
            (*sqlite3_recorded)->baseline().empty(),
        "sqlite3 recorded-only replay");
    database_options.manifest_path = sqlite3_path;
    {
      auto guided_options = database_options;
      guided_options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "guided-database", false, false, 3840, 2160, 10, true);
      auto guided = ReplaySession::Prepare(guided_options);
      check(guided.ok(), guided.status().ToString());
      check(
          same_frames((*guided)->baseline(), (*database_session)->baseline()),
          "Guided recordings retain the exact native checkpoint trajectory");
      for (size_t i = 0; i < (*guided)->original().size(); ++i) {
        const auto& original = (*guided)->original()[i];
        const auto& native = (*database_session)->original()[i];
        if (!native.follower) {
          check(!original.follower && !original.native_follower, "Empty native camera remains empty in guided capture");
          continue;
        }
        check(
            original.native_follower && original.follower && native.follower &&
                std::abs(original.follower->left - native.follower->left - 12) < 0.02 &&
                std::abs(original.native_follower->left - native.follower->left) < 0.02,
            "Original view retains actual Program crop separately from native replay");
      }
    }
    check(
        !(*database_session)->baseline().front().overlays && (*database_session)->rink_mask_png().empty(),
        "seek preparation does not allocate drawings or load mask blobs");
    auto rink_map = std::make_shared<hm::stitching::PlaybackRinkMap>();
    rink_map->hugin_generation = "rink-camera-fixture\n";
    rink_map->source_document = "reviewed fixture evidence";
    rink_map->fit.state = hm::stitching::RinkMapState::kReady;
    rink_map->fit.plane_to_ray = cv::Matx33d(1, 0, 0, 0, 1, 0, 0, 0, 20);
    rink_map->columns = rink_map->rows = 2;
    rink_map->rays = {{-35, -15, 20}, {35, -15, 20}, {-35, 15, 20}, {35, 15, 20}};
    check(
        !(*database_session)->RinkCameraRotation(*rink_map).ok(),
        "Unbound historical geometry cannot use a current rink map");
    {
      hm::recording::Database db(database_options.manifest_path, true);
      hm::recording::Statement geometry(db.get(), "UPDATE geometries SET revision=?");
      geometry.Bind(
          1,
          "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(rink_map->hugin_generation.size()) + "\n" +
              rink_map->hugin_generation + "post-stitch-rotate-degrees:0\noutput-size:3840x2160\n:authorization");
      geometry.Execute();
    }
    auto guided_session = ReplaySession::Prepare(database_options);
    check(guided_session.ok(), guided_session.status().ToString());
    check((*guided_session)->RinkCameraRotation(*rink_map).ok(), "Archived output identity binds the rink map");
    RinkCameraSetup rink_setup{rink_map, {false, false, false}};
    DsPlayTrackerRuntimeTuning guide_tuning;
    guide_tuning.update_motion_tuning = false;
    auto guided_trial = (*guided_session)->RunTrial("Rink controls off", guide_tuning, nullptr, &rink_setup);
    check(guided_trial.ok(), guided_trial.status().ToString());
    check(
        same_frames(guided_trial->frames, (*guided_session)->baseline()),
        "Disabled rink adjustments preserve native replay exactly");
    rink_map->hugin_generation = "stale\n";
    check(
        !(*guided_session)->RunTrial("stale", guide_tuning, nullptr, &rink_setup).ok(),
        "Mismatched map fails before producing a trial");
    rink_map->hugin_generation = "rink-camera-fixture\n";
    rink_map->fit.state = hm::stitching::RinkMapState::kPartial;
    check(
        !(*guided_session)->RunTrial("partial", guide_tuning, nullptr, &rink_setup).ok(),
        "Partial maps cannot enable experimental framing");
    rink_map->fit.state = hm::stitching::RinkMapState::kReady;
    auto drawing_options = database_options;
    drawing_options.prepare_overlays = true;
    auto drawing_session = ReplaySession::Prepare(drawing_options);
    check(drawing_session.ok(), drawing_session.status().ToString());
    check(
        same_frames((*drawing_session)->baseline(), (*database_session)->baseline()),
        "preparing drawing preserves the camera trajectory");
    check(
        !(*drawing_session)->rink_mask_png().empty() && (*drawing_session)->rink_mask_unavailable_reason().empty(),
        "drawing uses the selected recording's archived mask");
    const auto& overlay = (*drawing_session)->baseline().front().overlays;
    check(
        overlay && overlay->player_rects.size() == 12 && !overlay->play_lines.empty(),
        "drawing includes the actual recorded players and native motion/threshold geometry");
    check(
        overlay->coordinate_width == (*drawing_session)->width() &&
            overlay->coordinate_height == (*drawing_session)->height(),
        "drawing stays in recorded canvas coordinates");
    {
      // A recording made with rink-aware framing published a crop that is not the camera's own box. Its
      // Original drawing shows both, as live playback does.
      auto guided_options = drawing_options;
      guided_options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "guided-drawing", false, false, 3840, 2160, 10, true);
      auto guided = ReplaySession::Prepare(guided_options);
      check(guided.ok(), guided.status().ToString());
      const auto has = [](const hm::preview_overlay::OverlaySnapshot& drawing, const hm::BBox& box) {
        return std::any_of(drawing.play_rects.begin(), drawing.play_rects.end(), [&](const NvOSD_RectParams& rect) {
          return std::abs(rect.left - box.left) < 0.02F && std::abs(rect.top - box.top) < 0.02F &&
              std::abs(rect.width - box.width()) < 0.02F && std::abs(rect.height - box.height()) < 0.02F;
        });
      };
      size_t checked = 0;
      for (const auto& frame : (*guided)->original()) {
        if (!frame.follower || !frame.native_follower || !frame.overlays)
          continue;
        check(
            std::abs(frame.follower->left - frame.native_follower->left) > 1.0F,
            "the recorded crop is not the camera's own box");
        check(has(*frame.overlays, *frame.follower), "the Original drawing shows the crop the recording published");
        check(has(*frame.overlays, *frame.native_follower), "and the camera's own box beside it");
        ++checked;
      }
      check(checked > 100, "the guided recording has a crop on its frames");
      // The Baseline replays the camera without the recording's framing. It draws the camera's own
      // box and not the crop the recording published.
      const auto& guided_original = (*guided)->original();
      const auto& guided_baseline = (*guided)->baseline();
      check(guided_baseline.size() == guided_original.size(), "both replays cover the same samples");
      size_t compared = 0;
      for (size_t i = 0; i < guided_baseline.size(); ++i) {
        const Frame& frame = guided_baseline[i];
        const Frame& recorded = guided_original[i];
        check(frame.sample_id == recorded.sample_id, "the two replays are paired by sample");
        if (!frame.overlays || !frame.follower || !recorded.follower || !recorded.native_follower)
          continue;
        check(has(*frame.overlays, *frame.follower), "the Baseline draws the camera's own box");
        check(!has(*frame.overlays, *recorded.follower), "and not the crop the recording published");
        ++compared;
      }
      check(compared > 100, "the Baseline of the guided recording was compared");
      // Without rink-aware framing there is one rectangle for the frame, at the camera's own box.
      const auto& plain = (*drawing_session)->original()[10];
      check(
          plain.follower && !plain.native_follower && has(*plain.overlays, *plain.follower),
          "a plain recording draws its frame");
      // A trial with rink-aware framing draws the crop its framing chose and the camera's own box,
      // which is the box the same trial has without framing.
      check((*drawing_session)->RinkCameraRotation(*rink_map).ok(), "the drawing session binds the rink map");
      RinkCameraSetup framing{rink_map, {true, true, true}};
      DsPlayTrackerRuntimeTuning untouched;
      untouched.update_motion_tuning = false;
      const auto framed = (*drawing_session)->RunTrial("rink framing", untouched, nullptr, &framing);
      check(framed.ok(), framed.status().ToString());
      const auto& unframed = (*drawing_session)->baseline();
      check(framed->frames.size() == unframed.size(), "the framed trial has the baseline's frames");
      size_t replaced = 0;
      for (size_t i = 0; i < framed->frames.size(); ++i) {
        const auto& frame = framed->frames[i];
        if (!frame.follower || !unframed[i].follower || !frame.overlays)
          continue;
        if (std::abs(frame.follower->left - unframed[i].follower->left) <= 1.0F &&
            std::abs(frame.follower->width() - unframed[i].follower->width()) <= 1.0F)
          continue;
        check(has(*frame.overlays, *frame.follower), "a trial's drawing shows the crop its rink framing chose");
        check(has(*frame.overlays, *unframed[i].follower), "and the camera's own box beside it");
        ++replaced;
      }
      check(replaced > 0, "rink framing replaced the trial's crop on some frames");
    }
    {
      // The recording has a checkpoint every 30 ticks. The Original replay is restored at each of them and
      // the Baseline at none, and both are the same camera. Here the frame starts wide and closes in on a
      // slowly spreading group, so its size changes on every step, and it is drawn as changing in both
      // views: on the step after a checkpoint as on any other.
      auto zooming_options = drawing_options;
      zooming_options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "zooming-database", false, false, 3840, 2160, 10, false, 150, true, true);
      zooming_options.start_seconds = 3.5;
      zooming_options.duration_seconds = 9;
      auto zooming = ReplaySession::Prepare(zooming_options);
      check(zooming.ok(), zooming.status().ToString());
      const auto& original = (*zooming)->original();
      const auto& replayed = (*zooming)->baseline();
      check(same_frames(original, replayed, 0.02), "the zooming recording replays to the same camera");
      size_t after_checkpoint = 0, resizing = 0;
      for (size_t i = 2; i < original.size(); ++i) {
        const auto& a = original[i].overlays;
        const auto& b = replayed[i].overlays;
        check(a && b, "both views have a drawing");
        check(
            original[i].follower && original[i - 1].follower && replayed[i].follower,
            "the camera has a frame on every sample compared");
        resizing += std::abs(original[i].follower->width() - original[i - 1].follower->width()) > 0.01F;
        // Sample ids follow the ticks; a checkpoint is recorded on every thirtieth.
        after_checkpoint += original[i].sample_id % 30 == 1;
        check(
            a->play_rects.size() == b->play_rects.size() && a->play_lines.size() == b->play_lines.size() &&
                a->play_circles.size() == b->play_circles.size(),
            "Original is drawn like Baseline at sample " + std::to_string(original[i].sample_id));
      }
      check(after_checkpoint >= 2, "the range crosses recorded checkpoints");
      check(resizing + 2 == original.size(), "the frame's size changes on every step compared");
    }
    {
      // The fast box of this recording is empty for a few samples. Its skaters stand in one column 44 px wide.
      // The box starts as wide as the arena and comes down at its fastest, passes the column's width, and the
      // stop that follows its change of direction leaves it on one edge until it grows again. The recording
      // takes a checkpoint on every tick, the ones whose state holds the empty box included, as a run's own
      // cadence can. A range through those samples replays to the recorded camera, and so does a range that
      // begins on the sample after each of them, where the state the replay starts from holds the empty box; a
      // trial from there repeats it.
      PrepareOptions options;
      options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "gathering-database",
          false,
          false,
          3840,
          2160,
          10,
          false,
          300,
          true,
          false,
          false,
          0,
          false,
          true);
      options.duration_seconds = 30;
      auto whole = ReplaySession::Prepare(options);
      check(whole.ok(), whole.status().ToString());
      const auto& frames = (*whole)->original();
      check(same_frames(frames, (*whole)->baseline()), "a range through an empty play target replays to its camera");
      std::vector<size_t> empty;
      for (size_t i = 0; i + 1 < frames.size(); ++i)
        if (frames[i].fast && frames[i].fast->right == frames[i].fast->left)
          empty.push_back(i);
      check(
          empty.size() >= 2,
          "the gathering recording leaves its fast box empty for some samples: " + std::to_string(empty.size()));
      DsPlayTrackerRuntimeTuning unchanged;
      hm::recording::Database recording(options.manifest_path);
      for (const size_t i : empty) {
        // The recording's own checkpoint of the state that holds the empty box, taken as a run takes one.
        hm::recording::Statement held(recording.get(), "SELECT count(*) FROM checkpoints WHERE sample_id=?");
        held.Bind(1, uint64_t(frames[i + 1].sample_id));
        check(held.Next() && held.Int(0) == 1, "the recording took its checkpoint where the box was empty");
        auto after = options;
        // Samples are a tenth of a second apart: the first at or after this time is the one after the empty box.
        after.start_seconds = double(frames[i + 1].pts_ns - frames.front().pts_ns) / 1e9 - 0.05;
        after.duration_seconds = 2;
        auto session = ReplaySession::Prepare(after);
        check(session.ok(), session.status().ToString());
        check(
            (*session)->original().front().sample_id == frames[i + 1].sample_id,
            "the range begins on the sample after an empty play target");
        const auto start = hm::play_tracker::deserialize_snapshot((*session)->starting_checkpoint());
        check(
            start.living_boxes.front().bbox.right == start.living_boxes.front().bbox.left,
            "the state that range starts from holds the empty box");
        check(
            same_frames((*session)->original(), (*session)->baseline()),
            "a range that begins after an empty play target replays to its camera");
        auto trial = (*session)->RunTrial("unchanged", unchanged);
        check(trial.ok(), trial.status().ToString());
        check(same_frames(trial->frames, (*session)->baseline()), "and an unchanged trial from there repeats it");
      }
    }
    {
      auto options = drawing_options;
      options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "role-database", false, false, 3840, 2160, 10, false, 300, true, false, true);
      const auto database_path = options.manifest_path;
      const auto csv_path =
          fixture<>(directory / "role-csv", false, false, 3840, 2160, 10, false, 300, true, false, true);
      for (const auto& recording : {database_path, csv_path}) {
        options.manifest_path = recording;
        auto roles = ReplaySession::Prepare(options);
        check(roles.ok(), roles.status().ToString());
        for (bool referees : {false, true}) {
          for (bool goalies : {false, true}) {
            DsPlayTrackerRuntimeTuning tuning;
            tuning.ignore_referees = referees;
            tuning.ignore_goalies = goalies;
            auto trial = (*roles)->RunTrial("role filters", tuning);
            check(trial.ok(), trial.status().ToString());
            check(
                trial->frames.front().overlays->player_rects.size() == 12,
                "Role-filtered people remain visible in trial drawings");
            MediaBinding unbound;
            const auto path = (directory / "role-trial.yaml").string();
            check((*roles)->SaveTrial(path, *trial, unbound).ok(), "Save role-filtered trial");
            auto saved = YAML::LoadFile(path);
            const auto values = saved["tuning"]["play-tracker"]["hstream-runtime-tuning"];
            check(
                values["ignore-referees"].as<bool>() == referees && values["ignore-goalies"].as<bool>() == goalies,
                "Saved role overrides preserve both true and false");
            check(
                saved["frames"][0]["tracks"].size() == size_t(4 + (referees ? 0 : 4) + (goalies ? 0 : 4)),
                "Trial inputs reflect referee/goalie filters, including historically excluded people");
            if (!referees || !goalies)
              check(!same_frames(trial->frames, (*roles)->baseline()), "Role inclusion changes the camera trajectory");
          }
        }
      }
      options.manifest_path = database_path;
      // The selected detector's archived text is sufficient; current files are
      // neither consulted nor required to identify historical classes.
      hm::recording::Database db(options.manifest_path, true);
      auto archive = YAML::Load(
          "schema: hstream-run-configuration-v1\nresolved: {pipeline: {primary-gie: {config-file: /gone/roles.yaml}}}\n");
      auto file = archive["referenced-files"][0];
      file["path"] = "/gone/roles.yaml";
      file["status"] = "captured";
      file["contents"] = "person-roles: {goalie: 1, referee: 2}";
      hm::recording::Statement insert(
          db.get(), "INSERT INTO config_events SELECT run_id,999,1,'run-configuration','','','',? FROM runs");
      insert.Bind(1, YAML::Dump(archive));
      insert.Execute();
      auto roles = ReplaySession::Prepare(options);
      check(roles.ok(), roles.status().ToString());
      DsPlayTrackerRuntimeTuning include;
      include.ignore_referees = false;
      include.ignore_goalies = false;
      check((*roles)->RunTrial("archived roles", include).ok(), "Archived inference supplies person roles");
      hm::recording::Statement remove(db.get(), "UPDATE config_events SET artifact_contents='{}' WHERE event_id=999");
      remove.Execute();
      roles = ReplaySession::Prepare(options);
      check(roles.ok(), roles.status().ToString());
      check(
          !(*roles)->RunTrial("unknown roles", include).ok(),
          "Unknown class identities cannot silently change filters");
      check(
          (*roles)->RunTrial("historical filtering", DsPlayTrackerRuntimeTuning{}).ok(),
          "Unknown roles retain historical replay when overrides are unchecked");
    }
    // Both storage formats preserve old role-first verification. New recordings
    // and new trials count the foreground referee toward the largest slot.
    for (int policy : {1, 2}) {
      const auto base = directory / ("role-size-" + std::to_string(policy));
      for (const auto& recording :
           {fixture<hm::playtracker::PlayTrackerTelemetryDb>(
                base / "db", false, false, 3840, 2160, 10, false, 100, true, false, true, policy),
            fixture<>(base / "csv", false, false, 3840, 2160, 10, false, 100, true, false, true, policy)}) {
        auto options = drawing_options;
        options.manifest_path = recording;
        options.start_seconds = 3.5;
        options.duration_seconds = 3;
        auto session = ReplaySession::Prepare(options);
        check(session.ok(), session.status().ToString());
        DsPlayTrackerRuntimeTuning unchanged;
        auto trial = (*session)->RunTrial("current role and size selection", unchanged);
        check(trial.ok(), trial.status().ToString());
        DsPlayTrackerRuntimeTuning off;
        off.ignore_largest_bbox_count = 0;
        auto no_size = (*session)->RunTrial("ref already largest", off);
        check(no_size.ok(), no_size.status().ToString());
        check(
            same_frames(trial->frames, no_size->frames),
            "Foreground refs consume the largest slot, including without role overrides");
        check(same_frames(trial->frames, (*session)->baseline()), "Baseline uses the current selection rule");
        const auto export_path = (base / "current-trial.yaml").string();
        check((*session)->SaveTrial(export_path, *trial, MediaBinding{}).ok(), "Save overlapping role trial");
        const auto exported = YAML::LoadFile(export_path);
        check(
            exported["frames"][0]["largest_bbox_count"].as<int>() == 0,
            "Saved eligible tracks carry the effective per-frame largest count");
        check(
            same_frames((*session)->original(), (*session)->baseline(), .02) == (policy == 2),
            "Only old role-first recordings differ from the recomputed baseline");
        DsPlayTrackerRuntimeTuning two;
        two.ignore_largest_bbox_count = 2;
        two.ignore_referees = true;
        auto two_refs = (*session)->RunTrial("two foreground refs", two);
        check(
            two_refs.ok() && same_frames(two_refs->frames, no_size->frames),
            "Multiple foreground refs consume multiple largest slots");
      }
    }
    // Python archives model class indices under detector.role_labels. Some
    // profiles have refs but no goalie class, represented by a null label.
    for (const bool goalie : {true, false}) {
      auto options = drawing_options;
      options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / (goalie ? "python-roles" : "python-referee-only"),
          false,
          false,
          3840,
          2160,
          10,
          false,
          60,
          true,
          false,
          true,
          2);
      options.start_seconds = 1;
      options.duration_seconds = 3;
      hm::recording::Database db(options.manifest_path, true);
      hm::recording::Statement archive(
          db.get(), "INSERT INTO config_events SELECT run_id,999,1,'run-configuration','','','',? FROM runs");
      archive.Bind(
          1,
          goalie ? "detector: {role_labels: {referee: 2, goalie: 1}}"
                 : "detector: {role_labels: {referee: 2, goalie: null}}");
      archive.Execute();
      if (!goalie) {
        db.Exec("DELETE FROM tracks WHERE class_id=1");
        db.Exec(
            "UPDATE frames SET track_count=(SELECT count(*) FROM tracks "
            "WHERE tracks.run_id=frames.run_id AND tracks.sample_id=frames.sample_id)");
      }
      auto session = ReplaySession::Prepare(options);
      check(session.ok(), session.status().ToString());
      auto trial = (*session)->RunTrial("Python role map", DsPlayTrackerRuntimeTuning{});
      check(trial.ok(), trial.status().ToString());
      DsPlayTrackerRuntimeTuning off;
      off.ignore_largest_bbox_count = 0;
      auto no_size = (*session)->RunTrial("Python ref consumes largest slot", off);
      check(no_size.ok(), no_size.status().ToString());
      check(same_frames(trial->frames, no_size->frames), "Python archived roles consume largest slots");
      check(same_frames((*session)->original(), trial->frames, .02), "Python role-map historical parity");
    }
    {
      // Camera-only Python capture stores ranking metadata independently from
      // raw class observations, including the initially empty frames.
      auto options = drawing_options;
      options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / "camera-only-ranking", false, false, 3840, 2160, 10, false, 60, true, false, true, 2);
      options.start_seconds = 1;
      options.duration_seconds = 3;
      hm::recording::Database db(options.manifest_path, true);
      hm::recording::Statement frames(db.get(), "SELECT run_id,sample_id FROM frames ORDER BY sample_id");
      while (frames.Next()) {
        hm::recording::Statement tracks(
            db.get(), "SELECT tracking_id,attributes_json FROM tracks WHERE sample_id=? ORDER BY ordinal");
        tracks.Bind(1, uint64_t(frames.Int(1)));
        YAML::Node ranking(YAML::NodeType::Sequence);
        while (tracks.Next()) {
          YAML::Node input(YAML::NodeType::Sequence);
          input.push_back(std::stoull(tracks.Text(0)));
          for (const auto value : YAML::Load(tracks.Text(1))["camera_box_tlbr"])
            input.push_back(value.as<float>());
          ranking.push_back(input);
        }
        YAML::Emitter value;
        value << YAML::Flow << ranking;
        hm::recording::Statement insert(
            db.get(), "INSERT INTO config_events VALUES(?,?,?,'native-ranking','tlbr-v1',?,'','')");
        insert.Bind(1, frames.Text(0));
        insert.Bind(2, uint64_t(1000 + frames.Int(1)));
        insert.Bind(3, uint64_t(frames.Int(1)));
        insert.Bind(4, value.c_str());
        insert.Execute();
      }
      db.Exec("DELETE FROM tracks");
      db.Exec("UPDATE frames SET track_count=0");
      auto session = ReplaySession::Prepare(options);
      check(session.ok(), session.status().ToString());
      auto unchanged = (*session)->RunTrial("camera-only ranking", DsPlayTrackerRuntimeTuning{});
      check(unchanged.ok(), unchanged.status().ToString());
      check(same_frames((*session)->original(), unchanged->frames, .02), "Camera-only historical ranking parity");
      DsPlayTrackerRuntimeTuning changed;
      changed.ignore_largest_bbox_count = 9; // Eight excluded roles consume the first eight slots.
      auto trial = (*session)->RunTrial("camera-only changed largest count", changed);
      check(trial.ok(), trial.status().ToString());
      const auto path = (directory / "camera-only-trial.yaml").string();
      check((*session)->SaveTrial(path, *trial, MediaBinding{}).ok(), "Save camera-only size trial");
      check(
          YAML::LoadFile(path)["frames"][0]["largest_bbox_count"].as<int>() == 1,
          "Camera-only trials intersect their new largest N with eligible IDs");
      changed.ignore_referees = false;
      check(!(*session)->RunTrial("missing raw classes", changed).ok(), "Ranking does not invent role identity");
      db.Exec("DELETE FROM config_events WHERE kind='native-ranking'");
      const auto missing = ReplaySession::Prepare(options);
      check(
          !missing.ok() && missing.status().message().find("exact pre-role camera inputs") != std::string::npos,
          "Camera-only current checkpoints reject absent ranking provenance");
    }
    for (const int count : {0, 1}) {
      // Older camera-only captures have neither original role observations nor
      // exact ranking events. Their historical rule can be verified, but a
      // current largest-count trial cannot reconstruct the missing inputs.
      auto options = drawing_options;
      options.manifest_path = fixture<hm::playtracker::PlayTrackerTelemetryDb>(
          directory / ("old-camera-only-" + std::to_string(count)),
          false,
          false,
          3840,
          2160,
          10,
          false,
          60,
          true,
          false,
          true,
          count);
      options.start_seconds = 1;
      options.duration_seconds = 3;
      hm::recording::Database db(options.manifest_path, true);
      db.Exec("DELETE FROM tracks");
      db.Exec("UPDATE frames SET track_count=0");
      if (!count) {
        hm::recording::Statement states(db.get(), "SELECT sample_id,state FROM checkpoints");
        while (states.Next()) {
          auto snapshot = hm::play_tracker::deserialize_snapshot(states.Text(1));
          snapshot.implementation = hm::play_tracker::kPlayTrackerSnapshotBeforeRoleSize;
          hm::recording::Statement update(db.get(), "UPDATE checkpoints SET state=? WHERE sample_id=?");
          update.Bind(1, hm::play_tracker::serialize_snapshot(snapshot));
          update.Bind(2, uint64_t(states.Int(0)));
          update.Execute();
        }
      }
      auto session = ReplaySession::Prepare(options);
      if (count) {
        check(
            !session.ok() && session.status().message().find("original role observations") != std::string::npos,
            "Current baseline cannot infer largest-N overlap from an old camera-only checkpoint");
      } else {
        check(session.ok(), session.status().ToString());
        DsPlayTrackerRuntimeTuning largest;
        largest.ignore_largest_bbox_count = 1;
        auto trial = (*session)->RunTrial("enable largest without provenance", largest);
        check(
            !trial.ok() && trial.status().message().find("original role observations") != std::string::npos,
            "Enabling largest in a trial requires original ranking inputs");
      }
      options.recompute = false;
      check(ReplaySession::Prepare(options).ok(), "Missing ranking does not prevent recorded-only playback");
    }
    // Exact pre-role TLBR must survive both writers. Reconstructing the ref
    // from independently scaled TLWH would change this frame's largest person.
    for (const auto& recording :
         {fixture<hm::playtracker::PlayTrackerTelemetryDb>(
              directory / "near-tie-db", false, false, 3840, 2160, 10, false, 60, true, false, true, 2, true),
          fixture<>(directory / "near-tie-csv", false, false, 3840, 2160, 10, false, 60, true, false, true, 2, true)}) {
      auto options = drawing_options;
      options.manifest_path = recording;
      options.start_seconds = 1;
      options.duration_seconds = 3;
      auto session = ReplaySession::Prepare(options);
      check(session.ok(), session.status().ToString());
      auto trial = (*session)->RunTrial("scaled near tie", DsPlayTrackerRuntimeTuning{});
      check(trial.ok(), trial.status().ToString());
      check(same_frames((*session)->original(), trial->frames, .02), "Near-tie historical parity");
      const auto exported_path = (directory / "near-tie-trial.yaml").string();
      check((*session)->SaveTrial(exported_path, *trial, MediaBinding{}).ok(), "Save near-tie trial");
      check(
          YAML::LoadFile(exported_path)["frames"][0]["largest_bbox_count"].as<int>() == 1,
          "Exact smaller ref must not consume the largest skater's slot");
      if (fs::path(recording).extension() == ".db") {
        hm::recording::Database db(recording, true);
        db.Exec("UPDATE tracks SET attributes_json='{}' WHERE class_id=2");
      } else {
        const auto replay_path =
            fs::path(recording).parent_path() / YAML::LoadFile(recording)["sidecars"]["replay"].as<std::string>();
        std::ifstream input(replay_path);
        std::string line, contents;
        while (std::getline(input, line)) {
          auto record = YAML::Load(line);
          record.remove("ranking_tracks");
          YAML::Emitter output;
          output << YAML::Flow << record;
          contents += std::string(output.c_str()) + '\n';
        }
        input.close();
        std::ofstream(replay_path) << contents;
      }
      const auto missing = ReplaySession::Prepare(options);
      check(
          !missing.ok() && missing.status().message().find("exact pre-role camera boxes") != std::string::npos,
          "New checkpoints must reject missing exact role geometry");
    }
    DsPlayTrackerRuntimeTuning filtered;
    filtered.ignore_largest_bbox_count = 2;
    auto filtered_trial = (*drawing_session)->RunTrial("filtered", filtered);
    check(filtered_trial.ok(), filtered_trial.status().ToString());
    const auto& filtered_players = filtered_trial->frames.front().overlays->player_rects;
    check(
        std::count_if(filtered_players.begin(), filtered_players.end(), [](const auto& p) { return p.ignored; }) >= 2,
        "trial drawing marks players ignored by its own filtering");
    check(
        filtered_players.front().rect.border_color.red == overlay->player_rects.front().rect.border_color.red,
        "player colors remain stable across comparisons");
    {
      hm::recording::Database db(drawing_options.manifest_path, true);
      db.Exec("UPDATE geometries SET mask_sha256='invalid'");
    }
    auto corrupt_mask = ReplaySession::Prepare(drawing_options);
    check(
        corrupt_mask.ok() && (*corrupt_mask)->rink_mask_png().empty() &&
            !(*corrupt_mask)->rink_mask_unavailable_reason().empty(),
        "bad mask disables that overlay without losing trials");
    const auto seek_state = hm::play_tracker::deserialize_snapshot((*database_session)->starting_checkpoint());
    const auto csv_state = hm::play_tracker::deserialize_snapshot((*session)->starting_checkpoint());
    check(
        hm::play_tracker::serialize_snapshot(seek_state) == hm::play_tracker::serialize_snapshot(csv_state),
        "indexed seek checkpoint is fast-forwarded to the same pre-frame state as complete history replay");
    check(seek_state.state.tick_count_ > 30, "seek state advances beyond the preceding checkpoint");
    {
      hm::recording::Database db(database_options.manifest_path, true);
      db.Exec("UPDATE checkpoints SET state='unreadable old checkpoint' WHERE sample_id=1");
    }
    check(
        ReplaySession::Prepare(database_options).ok(),
        "database range lookup does not parse checkpoints before warmup");
    {
      hm::recording::Database db(database_options.manifest_path, true);
      db.Exec("UPDATE checkpoints SET state='incompatible historical checkpoint'");
    }
    check(
        !ReplaySession::Prepare(database_options).ok(),
        "current-code replay rejects an incompatible selected checkpoint");
    auto recorded_options = database_options;
    recorded_options.recompute = false;
    recorded_options.prepare_overlays = true;
    auto recorded = ReplaySession::Prepare(recorded_options);
    check(recorded.ok(), recorded.status().ToString());
    check(
        same_frames((*recorded)->original(), (*database_session)->original()) && (*recorded)->baseline().empty() &&
            (*recorded)->starting_checkpoint().empty(),
        "recorded-only replay retains the exact archived trajectory without native state");
    check(
        !(*recorded)->original().front().overlays->player_rects.empty() &&
            (*recorded)->original().front().overlays->play_rects.empty(),
        "recorded-only drawings retain players without recomputing policy diagnostics");
    DsPlayTrackerRuntimeTuning recorded_tuning;
    check(!(*recorded)->RunTrial("unavailable", recorded_tuning).ok(), "recorded-only sessions cannot create trials");
    {
      // A recorded play target may be an empty box. Where a step of the fast box's resize would take one edge past
      // the other the engine leaves it on that edge, with no width where its width has no minimum, and the
      // recording holds it so: a whole game's recording had two such frames, and no passage through them could
      // be opened. The replay shows the box as it was recorded, without a width or without a height. A play
      // target of negative width or height, and a Program frame of no height, are still no recording.
      const auto& frames = (*recorded)->original();
      const size_t middle = frames.size() / 2;
      check(frames.at(middle).fast.has_value(), "the recording has a play target in the middle of the passage");
      const auto changed = [&](const std::string& change) {
        const fs::path copy = fs::path(recorded_options.manifest_path).replace_extension(".empty-target.db");
        fs::copy_file(recorded_options.manifest_path, copy, fs::copy_options::overwrite_existing);
        {
          hm::recording::Database db(copy.string(), true);
          db.Exec("UPDATE cameras SET " + change + " AND sample_id=" + std::to_string(frames.at(middle).sample_id));
        }
        auto options = recorded_options;
        options.manifest_path = copy.string();
        return ReplaySession::Prepare(options);
      };
      for (const bool across : {true, false}) {
        const auto empty = changed(std::string("") + (across ? "width" : "height") + "=0 WHERE role='fast'");
        check(empty.ok(), empty.status().ToString());
        const auto& original = *frames.at(middle).fast;
        const auto& read = *(*empty)->original().at(middle).fast;
        check(
            read.left == original.left && read.top == original.top &&
                (across ? read.right == read.left && read.bottom == original.bottom
                        : read.bottom == read.top && read.right == original.right),
            across ? "a play target of no width is read as it was recorded"
                   : "a play target of no height is read as it was recorded");
        for (size_t i = 0; i < frames.size(); ++i)
          if (i != middle)
            check(
                same_frames({(*empty)->original().at(i)}, {frames.at(i)}),
                "the frames around an empty play target are read as before");
      }
      for (const char* side : {"width", "height"}) {
        const auto reversed = changed(std::string(side) + "=-1 WHERE role='fast'");
        check(
            !reversed.ok() && reversed.status().message().find("reversed play target") != std::string::npos,
            std::string("a play target of negative ") + side + " is no recording");
      }
      const auto flat = changed("height=0 WHERE role='program'");
      check(
          !flat.ok() && flat.status().message().find("empty rectangle") != std::string::npos,
          "a Program frame of no height is no recording");
    }
    database_options.start_seconds = 24;
    database_options.duration_seconds = 2;
    check(!ReplaySession::Prepare(database_options).ok(), "database rejects reset-crossing ranges");
    {
      hm::recording::Database db(database_options.manifest_path, true);
      db.Exec("UPDATE frames SET pts_ns=pts_ns+600000000000 WHERE source_frame>=250");
    }
    database_options.start_seconds = 30;
    database_options.duration_seconds = 1;
    check(
        !ReplaySession::Prepare(database_options).ok(), "database rejects a range entirely inside a forward-seek gap");
    DsPlayTrackerRuntimeTuning unchanged;
    auto baseline = (*session)->RunTrial("baseline", unchanged);
    check(baseline.ok(), baseline.status().ToString());
    check(same_frames(baseline->frames, (*session)->baseline()), "unmodified trial reproduces baseline");
    DsPlayTrackerRuntimeTuning changed;
    changed.max_speed_x = 1;
    changed.max_accel_x = 0.25;
    changed.zoom_in_aggressiveness = 90;
    auto candidate = (*session)->RunTrial("candidate", changed);
    check(candidate.ok(), candidate.status().ToString());
    check(!same_frames(candidate->frames, baseline->frames), "camera parameter changes affect trajectory");
    auto repeated = (*session)->RunTrial("repeat", changed);
    check(repeated.ok() && same_frames(repeated->frames, candidate->frames), "repeated restore has no trial leakage");
    auto again = (*session)->RunTrial("baseline again", unchanged);
    check(again.ok() && same_frames(again->frames, baseline->frames), "candidate does not mutate saved start");
    check(
        !same_frames((*session)->original(), (*session)->baseline(), 0.02),
        "later recorded tuning does not overwrite fork configuration");
    std::atomic<bool> cancelled{true};
    check(absl::IsCancelled((*session)->RunTrial("cancelled", changed, &cancelled).status()), "trial cancellation");
    check(absl::IsCancelled(ReplaySession::Prepare(options, &cancelled).status()), "preparation cancellation");
    changed.max_speed_x = std::numeric_limits<float>::quiet_NaN();
    check(!(*session)->RunTrial("invalid", changed).ok(), "nonfinite tuning rejected transactionally");
    options.start_seconds = 24;
    options.duration_seconds = 2;
    check(!ReplaySession::Prepare(options).ok(), "reject reset-crossing range");
    options.start_seconds = 29;
    check(!ReplaySession::Prepare(options).ok(), "reject unavailable out point");
    options.start_seconds = 0;
    options.duration_seconds = 1;
    auto empty_start = ReplaySession::Prepare(options);
    check(empty_start.ok() && !(*empty_start)->original().front().follower, "initial empty frames stay empty");
    options.manifest_path = fixture(directory / "legacy", true);
    options.start_seconds = 5;
    options.duration_seconds = 15;
    check(!ReplaySession::Prepare(options).ok(), "legacy missing arena rejected");
    options.legacy_arena = hm::BBox(40, 0, 3800, 2160);
    auto legacy = ReplaySession::Prepare(options);
    check(legacy.ok(), legacy.status().ToString());
    check(
        same_frames((*legacy)->baseline(), (*session)->baseline(), 0.01),
        "legacy reconstruction agrees with exact checkpoint replay");
    const fs::path explicit_config = directory / "explicit-legacy.yaml";
    const auto legacy_manifest = YAML::LoadFile(options.manifest_path);
    fs::copy_file(
        fs::path(options.manifest_path).parent_path() /
            legacy_manifest["config_provenance"]["effective_artifact"].as<std::string>(),
        explicit_config);
    options.legacy_config_path = explicit_config.string();
    auto explicit_legacy = ReplaySession::Prepare(options);
    check(explicit_legacy.ok(), explicit_legacy.status().ToString());
    auto legacy_trial = (*explicit_legacy)->RunTrial("legacy", unchanged);
    check(legacy_trial.ok(), legacy_trial.status().ToString());
    options.legacy_arena = hm::BBox(500, 0, 3000, 2160);
    check(!ReplaySession::Prepare(options).ok(), "wrong arena fails measured parity");
    PrepareOptions cadence_options;
    cadence_options.manifest_path = fixture(directory / "cadence", false, true);
    cadence_options.start_seconds = 8;
    cadence_options.duration_seconds = 1;
    auto cadence = ReplaySession::Prepare(cadence_options);
    check(cadence.ok(), cadence.status().ToString());
    check(
        same_frames((*cadence)->original(), (*cadence)->baseline(), 0.02), "skipped policy tick holds previous camera");
    const std::string good_manifest = YAML::Dump(YAML::LoadFile(cadence_options.manifest_path));
    auto bad_manifest = YAML::Load(good_manifest);
    bad_manifest["completed"] = false;
    std::ofstream(cadence_options.manifest_path) << bad_manifest;
    check(!ReplaySession::Prepare(cadence_options).ok(), "incomplete recording rejected");
    bad_manifest = YAML::Load(good_manifest);
    bad_manifest["sidecars"]["replay"] = "../outside.jsonl";
    std::ofstream(cadence_options.manifest_path) << bad_manifest;
    check(!ReplaySession::Prepare(cadence_options).ok(), "artifact cannot escape recording directory");
    std::ofstream(cadence_options.manifest_path) << good_manifest;
    const auto replay_path = fs::path(cadence_options.manifest_path).parent_path() /
        YAML::Load(good_manifest)["sidecars"]["replay"].as<std::string>();
    std::ifstream replay_input(replay_path);
    std::string replay_contents((std::istreambuf_iterator<char>(replay_input)), {});
    const auto field = replay_contents.find("\"sample_id\":1");
    check(field != std::string::npos, "find sidecar sample identity");
    replay_contents.replace(field, std::string("\"sample_id\":1").size(), "\"sample_id\":0");
    std::ofstream(replay_path) << replay_contents;
    check(!ReplaySession::Prepare(cadence_options).ok(), "sidecar/frame-index identity mismatch rejected");
    std::ofstream(directory / "panorama.mp4") << "test media identity";
    MediaBinding binding{(directory / "panorama.mp4").string(), 2000000000, 0, 3840, 2160};
    const auto rink_saved =
        (*guided_session)->SaveTrial((directory / "rink-trial.yaml").string(), *guided_trial, binding);
    check(rink_saved.ok(), rink_saved.ToString());
    const auto saved_rink = YAML::LoadFile((directory / "rink-trial.yaml").string())["rink_camera"];
    check(
        saved_rink["reviewed_map"].as<std::string>() == rink_map->source_document &&
            !saved_rink["anticipate"].as<bool>() && saved_rink["version"].as<int>() == 1,
        "Rink trial retains its exact evidence and settings");
    check(
        !(*session)->SaveTrial((*session)->manifest_path(), *candidate, binding).ok(),
        "cannot overwrite original telemetry manifest");
    check(!(*session)->SaveTrial(binding.path, *candidate, binding).ok(), "cannot overwrite bound source media");
    const auto runtime_config = directory / "exact" / "play_tracker_runtime_tuning-1-1.yaml";
    check(fs::is_regular_file(runtime_config), "fixture records runtime configuration artifact");
    const auto runtime_before = YAML::Dump(YAML::LoadFile(runtime_config.string()));
    check(
        !(*session)->SaveTrial(runtime_config.string(), *candidate, binding).ok(),
        "cannot overwrite a configuration-event artifact");
    check(
        YAML::Dump(YAML::LoadFile(runtime_config.string())) == runtime_before,
        "rejected save preserves historical runtime configuration");
    const auto alias = directory / "runtime-alias.yaml";
    fs::create_hard_link(runtime_config, alias);
    check(
        !(*session)->SaveTrial(alias.string(), *candidate, binding).ok(),
        "cannot overwrite an alias of historical configuration");
    check(
        !(*explicit_legacy)->SaveTrial(explicit_config.string(), *legacy_trial, binding).ok(),
        "cannot overwrite explicitly supplied historical configuration");
    const auto saved = (*session)->SaveTrial((directory / "trial.yaml").string(), *candidate, binding);
    check(saved.ok(), saved.ToString());
    const auto saved_before_cancel = YAML::Dump(YAML::LoadFile((directory / "trial.yaml").string()));
    check(
        absl::IsCancelled((*session)->SaveTrial((directory / "trial.yaml").string(), *candidate, binding, &cancelled)),
        "cancelled save reports cancellation");
    check(
        YAML::Dump(YAML::LoadFile((directory / "trial.yaml").string())) == saved_before_cancel,
        "cancelled save preserves an existing trial");
    const auto cancelled_path = directory / "cancelled-trial.yaml";
    check(
        absl::IsCancelled((*session)->SaveTrial(cancelled_path.string(), *candidate, binding, &cancelled)) &&
            !fs::exists(cancelled_path),
        "cancelled save never publishes a new trial");
    for (const auto& entry : fs::directory_iterator(directory))
      check(entry.path().filename().string().find(".tmp-") == std::string::npos, "save leaves no temporary trial");
    auto descriptor = YAML::LoadFile((directory / "trial.yaml").string());
    check(
        descriptor["frames"].size() == 150 &&
            descriptor["media"]["telemetry_origin_pts_ns"].as<uint64_t>() == 2000000000,
        "saved trial includes exact input range and manual media mapping");
    // Breakaway detection is a trial override like the other camera settings.
    const auto declares_breakaway = [](const std::vector<Frame>& frames) {
      return std::any_of(
          frames.begin(), frames.end(), [](const Frame& frame) { return frame.tracking.breakaway_target.has_value(); });
    };
    check(declares_breakaway(baseline->frames), "fixture skaters move together fast enough for a breakaway");
    DsPlayTrackerRuntimeTuning full_share;
    full_share.group_ratio_threshold = 1.0f;
    full_share.group_velocity_speed_ratio = 0.5f;
    full_share.scale_speed_constraints = 2.5f;
    full_share.nonstop_delay_count = 4;
    const auto no_breakaway = (*session)->RunTrial("no breakaway", full_share);
    check(no_breakaway.ok(), no_breakaway.status().ToString());
    check(
        !declares_breakaway(no_breakaway->frames) && !same_frames(no_breakaway->frames, baseline->frames),
        "a group share of one never declares a breakaway, which changes the trajectory");
    DsPlayTrackerRuntimeTuning fast_skaters;
    fast_skaters.min_considered_group_velocity = 1000.0f;
    const auto too_slow = (*session)->RunTrial("too slow", fast_skaters);
    check(
        too_slow.ok() && !declares_breakaway(too_slow->frames) && same_frames(too_slow->frames, no_breakaway->frames),
        "skaters under the trial speed never count toward a breakaway");
    DsPlayTrackerRuntimeTuning low_share, still_skaters, negative_frames;
    low_share.group_ratio_threshold = 0.4f;
    still_skaters.min_considered_group_velocity = 0.0f;
    negative_frames.nonstop_delay_count = -1;
    for (const auto& refused : {low_share, still_skaters, negative_frames})
      check(!(*session)->RunTrial("refused", refused).ok(), "breakaway detection the tracker refuses fails the trial");
    const auto after_refusal = (*session)->RunTrial("baseline after refusal", unchanged);
    check(
        after_refusal.ok() && same_frames(after_refusal->frames, baseline->frames),
        "a refused breakaway trial leaves the saved start unchanged");
    check(
        (*session)->SaveTrial((directory / "breakaway-trial.yaml").string(), *no_breakaway, binding).ok(),
        "breakaway trial saves");
    const auto saved_detection = YAML::LoadFile(
        (directory / "breakaway-trial.yaml").string())["tuning"]["play-tracker"]["hstream-runtime-tuning"];
    check(
        saved_detection.size() == 4 && saved_detection["group-ratio-threshold"].as<float>() == 1.0f &&
            saved_detection["group-velocity-speed-ratio"].as<float>() == 0.5f &&
            saved_detection["scale-speed-constraints"].as<float>() == 2.5f &&
            saved_detection["nonstop-delay-count"].as<int>() == 4,
        "saved trial records each breakaway detection override");
    check(
        (*session)->SaveTrial((directory / "skater-speed-trial.yaml").string(), *too_slow, binding).ok(),
        "skater speed trial saves");
    const auto saved_speed = YAML::LoadFile(
        (directory / "skater-speed-trial.yaml").string())["tuning"]["play-tracker"]["hstream-runtime-tuning"];
    check(
        saved_speed.size() == 1 && saved_speed["min-considered-group-velocity"].as<float>() == 1000.0f,
        "saved trial records the skater speed override, and only what the trial set");
    MediaBinding no_media;
    no_media.telemetry_origin_pts_ns = binding.telemetry_origin_pts_ns;
    check(
        (*session)->SaveTrial((directory / "without-media.yaml").string(), *candidate, no_media).ok(),
        "CPU-only trial saves without a panorama");
    const auto without_media = YAML::LoadFile((directory / "without-media.yaml").string());
    check(
        without_media["media"]["kind"].as<std::string>() == "none" &&
            without_media["media"]["canvas_width"].as<unsigned>() == 3840 &&
            without_media["media"]["canvas_height"].as<unsigned>() == 2160 && !without_media["media"]["path"] &&
            !without_media["media"]["identity"] && !without_media["media"]["video_origin_pts_ns"] &&
            YAML::Dump(without_media["frames"]) == YAML::Dump(descriptor["frames"]) &&
            YAML::Dump(without_media["start_checkpoint"]) == YAML::Dump(descriptor["start_checkpoint"]),
        "Unbound trial preserves trajectory and checkpoint without inventing media identity");
    check(
        !(*session)->SaveTrial((*session)->manifest_path(), *candidate, no_media).ok() &&
            !(*session)->SaveTrial(runtime_config.string(), *candidate, no_media).ok(),
        "Unbound trial still protects recording and configuration inputs");
    for (int invalid = 0; invalid < 4; ++invalid) {
      auto partial = no_media;
      if (invalid == 0)
        partial.width = 3840;
      else if (invalid == 1)
        partial.height = 2160;
      else if (invalid == 2)
        partial.stitching.emplace();
      else
        partial.path = (directory / "missing-panorama.mp4").string();
      check(
          !(*session)->SaveTrial((directory / "invalid-unbound.yaml").string(), *candidate, partial).ok(),
          "Incomplete media binding must not silently become an unbound trial");
    }
    binding.width = 1920;
    binding.height = 1080;
    check(
        (*session)->SaveTrial((directory / "scaled.yaml").string(), *candidate, binding).ok(),
        "proportionally downsized panorama is accepted");
    descriptor = YAML::LoadFile((directory / "scaled.yaml").string());
    check(
        descriptor["media"]["width"].as<unsigned>() == 1920 &&
            descriptor["media"]["canvas_width"].as<unsigned>() == 3840 &&
            descriptor["frames"][0]["sample_id"].as<uint64_t>() == candidate->frames.front().sample_id,
        "saved binding distinguishes media resolution from recorded camera coordinates");
    binding.height = 720;
    check(
        !(*session)->SaveTrial((directory / "bad-scale.yaml").string(), *candidate, binding).ok(),
        "different panorama aspect ratio rejected");
    binding.width = 3840;
    binding.height = 2160;
    binding.path = (directory / "config.yaml").string();
    std::ofstream(binding.path) << "live: original\n";
    binding.stitching.emplace();
    auto& stitching = *binding.stitching;
    stitching.directory = directory.string();
    stitching.artifact_revision = "prepared-map-revision";
    const auto mapping = directory / "mapping_0000.tif";
    std::ofstream(mapping) << "mapping input";
    stitching.artifact_paths.push_back(mapping.string());
    stitching.config_contents = "live: original\n";
    for (unsigned i = 0; i < 2; ++i) {
      const auto chapter = directory / ("camera-" + std::to_string(i) + ".mp4");
      std::ofstream(chapter) << "original camera chapter";
      stitching.cameras[i].files.push_back(chapter.string());
    }
    stitching.cameras[1].offset_ns = 5000000;
    // Live controls may change after preparation. Saving retains the frozen
    // source plan and must not require unrelated live settings to match it.
    std::ofstream(binding.path) << "live: changed\n";
    check(
        (*session)->SaveTrial((directory / "raw.yaml").string(), *candidate, binding).ok(),
        "original camera plan saves independently of subsequent live controls");
    descriptor = YAML::LoadFile((directory / "raw.yaml").string());
    check(
        descriptor["media"]["kind"].as<std::string>() == "original-cameras" &&
            descriptor["media"]["stitching"]["config_contents"].as<std::string>() == "live: original\n" &&
            descriptor["media"]["stitching"]["cameras"][1]["offset_ns"].as<uint64_t>() == 5000000 &&
            descriptor["media"]["stitching"]["cameras"][0]["chapters"][0]["size_bytes"].as<unsigned>() > 0,
        "raw descriptor preserves the prepared settings, synchronization and chapter identities");
    check(
        !(*session)->SaveTrial(stitching.cameras[0].files.front(), *candidate, binding).ok(),
        "saving a raw trial cannot overwrite its camera chapter");
    const auto mapping_alias = directory / "mapping-alias.yaml";
    fs::create_hard_link(mapping, mapping_alias);
    check(
        !(*session)->SaveTrial(mapping_alias.string(), *candidate, binding).ok(),
        "saving a raw trial cannot overwrite an alias of its stitching maps");
    const auto chapter_alias = directory / "camera-alias.yaml";
    fs::create_hard_link(stitching.cameras[0].files.front(), chapter_alias);
    check(
        !(*session)->SaveTrial(chapter_alias.string(), *candidate, binding).ok(),
        "saving a raw trial cannot overwrite an alias of a camera chapter");
    binding.width /= 2;
    binding.height /= 2;
    check(
        !(*session)->SaveTrial((directory / "scaled-raw.yaml").string(), *candidate, binding).ok(),
        "original camera stitching must retain the actual recorded canvas dimensions");
    fs::remove_all(directory);
    std::cout << "ReplaySessionTest passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
