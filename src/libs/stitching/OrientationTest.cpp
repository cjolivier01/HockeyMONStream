#include "hstream/src/libs/stitching/Orientation.h"

#include "hstream/src/libs/stitching/OrientationInternal.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <opencv2/core.hpp>
#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/Synchronization.h"

namespace fs = std::filesystem;

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

void touch(const fs::path& path) {
  fs::create_directories(path.parent_path());
  std::ofstream(path).put('\0');
}

bool test_camera_flips_with_display_rotation(const fs::path& root) {
  const std::string file = (root / "rotated.mp4").string();
  // Only the top-left quadrant of the encoded frame is white.
  hm::media::test::Ffmpeg(
      {"-v",
       "error",
       "-noautorotate",
       "-display_rotation",
       "180",
       "-f",
       "lavfi",
       "-i",
       "color=black:size=64x48,drawbox=x=0:y=0:w=32:h=24:color=white:t=fill",
       "-frames:v",
       "1",
       "-c:v",
       "libx264",
       file});
  const auto window = hm::stitching::CameraRecordingWindowAt({file}, 0, 1);
  if (!expect(window.ok(), "read the camera display matrix"))
    return false;
  for (bool horizontal : {false, true}) {
    for (bool vertical : {false, true}) {
      const auto frame = hm::stitching::orientation_internal::read_orientation_frame(
          file, 0, window->chapters.front().display.corrected({horizontal, vertical}));
      if (!expect(frame.ok(), "decode the rotated camera fixture")) {
        std::cerr << frame.status() << '\n';
        return false;
      }
      cv::Mat channel;
      cv::extractChannel(*frame, channel, 0);
      cv::Mat expected = cv::Mat::zeros(48, 64, CV_8U);
      expected(cv::Rect(horizontal ? 0 : 32, vertical ? 0 : 24, 32, 24)).setTo(255);
      if (!expect(
              channel.size() == expected.size() && cv::countNonZero((channel > 128) != expected) == 0,
              "rink inference must receive the displayed image with the selected corrections"))
        return false;
    }
  }
  return true;
}

} // namespace

bool test_unsaved_scoreboard_exclusion(const fs::path& root) {
  const auto game = root / "scoreboard-override";
  fs::create_directories(game / "cam1");
  fs::create_directories(game / "cam2");
  hm::media::test::Chapter(game / "cam1/clip.mp4", "black", "0");
  hm::media::test::Chapter(game / "cam2/clip.mp4", "white", "0");
  touch(game / "cam3/scoreboard.mp4"); // Invalid media must never reach orientation decoding.
  auto config = YAML::Load("rink: {scoreboard: {camera: {enabled: true, files: [cam3/scoreboard.mp4]}}}");
  for (const bool enabled : {true, false}) {
    config["rink"]["scoreboard"]["camera"]["enabled"] = enabled;
    int calls = 0;
    const auto status = hm::stitching::configure_game_orientation(
        game.string(),
        [&]() -> absl::StatusOr<hm::stitching::RinkOrientationInference> {
          return [&](const cv::Mat& image) -> absl::StatusOr<hm::stitching::RinkProfile> {
            if (image.empty())
              return absl::InternalError("Missing game-camera frame");
            hm::stitching::RinkProfile profile;
            profile.combined_mask = cv::Mat::zeros(40, 80, CV_8U);
            profile.combined_mask(cv::Rect(calls++ == 0 ? 70 : 0, 0, 10, 40)).setTo(255);
            return profile;
          };
        },
        {},
        {},
        {},
        {},
        &config);
    if (!expect(status.ok() && calls == 2, "Auto orientation must preserve unsaved scoreboard exclusions")) {
      std::cerr << status << '\n';
      return false;
    }
    const auto saved = YAML::LoadFile((saved_state(game) / "config.yaml").string());
    if (!expect(
            saved["game"]["videos"]["left"][0].as<std::string>() == "cam1/clip.mp4" &&
                saved["game"]["videos"]["right"][0].as<std::string>() == "cam2/clip.mp4",
            "Scoreboard exclusion changed the resolved game-camera roles"))
      return false;
  }
  return true;
}

int main() {
  bool ok = true;
  cv::Mat mask = cv::Mat::zeros(40, 80, CV_8U);
  mask(cv::Rect(70, 0, 10, 40)).setTo(255);
  auto scores = hm::stitching::rink_orientation_scores(mask);
  ok &= expect(scores.ok() && scores->right == 400.0 && scores->left == 0.0, "edge sums must use outer eighths");
  auto orientation = hm::stitching::classify_rink_orientation(mask);
  ok &= expect(orientation.ok() && *orientation == "left", "ice on right edge means left camera");
  cv::Mat ambiguous = cv::Mat::zeros(40, 80, CV_8U);
  ok &= expect(!hm::stitching::classify_rink_orientation(ambiguous).ok(), "equal edge sums must be ambiguous");
  ok &= expect(!hm::stitching::rink_orientation_scores(cv::Mat::zeros(4, 4, CV_8U)).ok(), "tiny masks must fail");

  char template_path[] = "/tmp/hstream-orientation-test-XXXXXX";
  const char* created = ::mkdtemp(template_path);
  ok &= expect(created != nullptr, "temporary directory must be created");
  if (created != nullptr) {
    const fs::path root(created);
    ok &= test_camera_flips_with_display_rotation(root);
    ok &= test_unsaved_scoreboard_exclusion(root);
    touch(root / "cam10" / "GA020123.MP4");
    touch(root / "cam10" / "GX010123.MP4");
    touch(root / "cam2" / "VID_20260102_030405_002.mp4");
    touch(root / "cam2" / "VID_20260102_030405_001.mp4");
    auto videos = hm::stitching::get_available_videos(root.string());
    ok &= expect(videos.ok() && videos->size() == 2, "camN directories must be discovered");
    if (videos.ok()) {
      ok &=
          expect(videos->begin()->first == "cam10" || videos->begin()->first == "cam2", "camera keys must be retained");
      ok &=
          expect(videos->at("cam2").size() == 2 && videos->at("cam10").size() == 2, "vendor chapters must be retained");
      ok &= expect(
          fs::path(videos->at("cam10").at(1)).filename() == "GX010123.MP4",
          "GoPro chapters must sort by chapter number");
      ok &= expect(
          fs::path(videos->at("cam10").at(2)).filename() == "GA020123.MP4",
          "GoPro file-type codes accepted by discovery must also be parsed");
    }
    std::error_code error;
    fs::remove_all(root, error);

    const fs::path lr_root = std::string(created) + "-lr";
    touch(lr_root / "left-12.mkv");
    touch(lr_root / "left-2.mkv");
    touch(lr_root / "right-12.m4v");
    touch(lr_root / "right-2.m4v");
    auto lr = hm::stitching::get_available_videos(lr_root.string());
    ok &= expect(lr.ok() && lr->count("left") && lr->count("right"), "mkv/m4v left-right chapters must be supported");
    if (lr.ok()) {
      ok &= expect(lr->at("left").count(2) && lr->at("left").count(12), "multi-digit chapter numbers must be parsed");
    }
    fs::remove_all(lr_root, error);

    const fs::path media_root = std::string(created) + "-media";
    const fs::path experiment_root = media_root / "stitching-experiments" / "candidate";
    touch(media_root / "GX010082.MP4");
    touch(media_root / "GX020082.MP4");
    touch(media_root / "cam2" / "right.mp4");
    fs::create_directories(experiment_root / "cam2");
    for (const fs::path& relative : {fs::path("GX010082.MP4"), fs::path("GX020082.MP4"), fs::path("cam2/right.mp4")})
      fs::create_symlink(media_root / relative, experiment_root / relative);
    const auto linked_save = hm::stitching::orientation_internal::save_orientation_config(
        experiment_root,
        {{1, (experiment_root / "GX010082.MP4").string()}, {2, (experiment_root / "GX020082.MP4").string()}},
        {{1, (experiment_root / "cam2" / "right.mp4").string()}},
        "");
    ok &= expect(linked_save.ok(), "linked experiment orientation must save");
    if (linked_save.ok()) {
      const auto linked = YAML::LoadFile((saved_state(experiment_root) / "config.yaml").string());
      ok &= expect(
          linked["game"]["videos"]["left"][0].as<std::string>() == "GX010082.MP4" &&
              linked["game"]["videos"]["left"][1].as<std::string>() == "GX020082.MP4" &&
              linked["game"]["videos"]["right"][0].as<std::string>() == "cam2/right.mp4",
          "orientation must retain local media links and chapter order instead of escaping to their targets");
    }
    fs::remove_all(media_root, error);

    const fs::path completed_root = std::string(created) + "-completed-owner";
    fs::create_directories(completed_root / "cam1");
    fs::create_directories(completed_root / "cam2");
    const fs::path left_path = completed_root / "cam1" / "left.mp4";
    const fs::path right_path = completed_root / "cam2" / "right.mp4";
    touch(left_path);
    touch(right_path);
    YAML::Node completed(YAML::NodeType::Map);
    completed["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    completed["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "program-owner";
    ok &= expect(
        hm::stitching::publish_game_config(completed_root, YAML::Dump(completed) + "\n").ok(),
        "completed Program owner fixture must publish");
    const hm::stitching::orientation_internal::VideoChapterMap left{{1, left_path.string()}};
    const hm::stitching::orientation_internal::VideoChapterMap right{{1, right_path.string()}};
    const auto finished_calibration_save = hm::stitching::orientation_internal::save_orientation_config(
        completed_root, left, right, "program-owner", {}, /*require_pending=*/true);
    ok &= expect(
        absl::IsAborted(finished_calibration_save) &&
            !YAML::LoadFile((saved_state(completed_root) / "config.yaml").string())["game"]["videos"],
        "a finished calibration must reject a late orientation write for the same generation");
    const auto completed_save =
        hm::stitching::orientation_internal::save_orientation_config(completed_root, left, right, "program-owner");
    const YAML::Node after_completed = YAML::LoadFile((saved_state(completed_root) / "config.yaml").string());
    ok &= expect(
        completed_save.ok() && after_completed["game"]["videos"]["left"][0].as<std::string>() == "cam1/left.mp4" &&
            after_completed["game"]["videos"]["right"][0].as<std::string>() == "cam2/right.mp4",
        "a completed Program generation must be allowed to persist its derived camera orientation");
    const fs::path left_path_2 = completed_root / "cam1" / "left-2.mp4";
    const fs::path right_path_2 = completed_root / "cam2" / "right-2.mp4";
    const fs::path right_path_3 = completed_root / "cam2" / "right-3.mp4";
    touch(left_path_2);
    touch(right_path_2);
    touch(right_path_3);
    const hm::stitching::orientation_internal::VideoChapterMap uneven_left{
        {2, left_path.string()}, {7, left_path_2.string()}};
    const hm::stitching::orientation_internal::VideoChapterMap uneven_right{
        {1, right_path.string()}, {4, right_path_2.string()}, {9, right_path_3.string()}};
    const auto uneven_save = hm::stitching::orientation_internal::save_orientation_config(
        completed_root, uneven_left, uneven_right, "program-owner");
    const YAML::Node after_uneven = YAML::LoadFile((saved_state(completed_root) / "config.yaml").string());
    ok &= expect(
        uneven_save.ok() && after_uneven["game"]["videos"]["left"].size() == 2 &&
            after_uneven["game"]["videos"]["right"].size() == 3 &&
            after_uneven["game"]["videos"]["left"][1].as<std::string>() == "cam1/left-2.mp4" &&
            after_uneven["game"]["videos"]["right"][2].as<std::string>() == "cam2/right-3.mp4",
        "camera playlists with different physical chapter counts must be persisted independently and in order");
    completed["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    completed["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "newer-owner";
    ok &= expect(
        hm::stitching::publish_game_config(completed_root, YAML::Dump(completed) + "\n").ok(),
        "newer orientation owner fixture must publish");
    const auto cancelled_save = hm::stitching::orientation_internal::save_orientation_config(
        completed_root, left, right, "newer-owner", [] { return true; }, /*require_pending=*/true);
    ok &= expect(
        absl::IsCancelled(cancelled_save) &&
            !YAML::LoadFile((saved_state(completed_root) / "config.yaml").string())["game"]["videos"],
        "cancelled orientation must not publish to the current pending generation");
    const auto superseded_save =
        hm::stitching::orientation_internal::save_orientation_config(completed_root, left, right, "program-owner");
    YAML::Node after_superseded = YAML::LoadFile((saved_state(completed_root) / "config.yaml").string());
    const bool stale_orientation_absent = !after_superseded["game"] || !after_superseded["game"]["videos"];
    ok &= expect(
        superseded_save.code() == absl::StatusCode::kAborted &&
            after_superseded["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
                "newer-owner" &&
            stale_orientation_absent,
        "a superseded Program generation must not persist stale camera orientation");
    fs::remove_all(completed_root, error);
  }
  return ok ? 0 : 1;
}
