#include "hstream/src/libs/scoreboard/LayoutFrameEligibility.h"

#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include "hstream/src/libs/media/TestMp4.h"

namespace {
using hm::media::test::Check;
using hm::scoreboard::CheckLayoutFrameEligibility;
void Write(const std::filesystem::path& path, const YAML::Node& value) {
  std::ofstream(path) << value;
}
} // namespace

int main() {
  try {
    hm::media::test::Directory root;
    const auto game = root.path;
    const auto state = game / "_hockeymon";
    std::filesystem::create_directory(state);
    const auto corners = YAML::Load("[[24,12],[87,12],[87,43],[24,43]]");
    auto config = YAML::Load("game: {videos: {left: first.mp4, right: null}}");
    config["rink"]["scoreboard"]["perspective_polygon"] = corners;
    auto board = YAML::Load(R"(
camera:
  enabled: false
  files: []
  uri: null
  operation_timeout_ms: 5000
  preview_time: "00:00:00.0000"
  preview_max_dimension: 256
  preview_max_source_pixels: 1048576
)");
    const auto config_path = state / "config.yaml";
    const auto png = state / "s.png";
    const auto check = [&] { return CheckLayoutFrameEligibility(game, board); };
    Check(!CheckLayoutFrameEligibility({}, board).ok(), "Global defaults has no game frame");
    Check(absl::IsCancelled(CheckLayoutFrameEligibility(game, board, [] { return true; })), "Cancellation ignored");
    const auto empty_game = check();
    Check(
        !empty_game.ok() && empty_game.message().find("run stitching calibration") != std::string::npos,
        "An unstarted game should explain how to calibrate a camera pair");
    Write(config_path, config);
    Check(!check().ok(), "Single source with neither a snapshot nor a recording was eligible");
    hm::media::test::Chapter(game / "first.mp4", "red", "0");
    Check(check().ok(), "A single recorded source can provide a frame without a saved PNG");
    config["rink"]["mask_frame"]["input_id"] = std::string(64, 'c');
    config["rink"]["mask_frame"]["recording_time_ns"] = 1000000000;
    Write(config_path, config);
    Check(
        CheckLayoutFrameEligibility(game, board, {}, 40000000).ok() &&
            !CheckLayoutFrameEligibility(game, board, {}, 1000000000).ok(),
        "An archived mask must check availability at the chosen playback start");
    config["rink"].remove("mask_frame");
    auto select_recording = [&](const char* name) {
      config["game"]["videos"]["left"] = name;
      Write(config_path, config);
      return check();
    };
    hm::media::test::Ffmpeg({"-i", (game / "first.mp4").string(), "-c", "copy", (game / "first.mkv").string()});
    Check(select_recording("first.mkv").ok(), "A supported Matroska recording must provide a layout frame");
    board["camera"]["preview_max_source_pixels"] = 4096;
    Check(!check().ok(), "The pixel limit must also apply to a Matroska recording");
    board["camera"]["preview_max_source_pixels"] = 1048576;
    // One 128x64 black keyframe. Remuxing the AV1 bitstream also works on
    // installations without a software AV1 encoder.
    constexpr uint8_t frame[] = {0x12, 0x00, 0x0a, 0x0a, 0x00, 0x00, 0x00, 0x03, 0x2f, 0xff, 0xcd,
                                 0xaf, 0x98, 0x04, 0x32, 0x0f, 0x10, 0x00, 0xa0, 0x00, 0x00, 0x01,
                                 0x40, 0x00, 0x00, 0x00, 0x0a, 0x05, 0x77, 0x64, 0x17};
    std::ofstream(game / "frame.obu", std::ios::binary).write(reinterpret_cast<const char*>(frame), sizeof(frame));
    hm::media::test::Ffmpeg(
        {"-f", "obu", "-i", (game / "frame.obu").string(), "-c", "copy", (game / "av1.mp4").string()});
    const auto av1 = select_recording("av1.mp4");
    Check(
        !av1.ok() && av1.message().find("H.264 or HEVC") != std::string::npos,
        "An unsupported AV1 source must keep the editor disabled with a codec reason");
    hm::media::test::Ffmpeg(
        {"-display_rotation", "45", "-i", (game / "first.mp4").string(), "-c", "copy", (game / "tilted.mp4").string()});
    Check(!select_recording("tilted.mp4").ok(), "An unsupported display matrix must keep the editor disabled");
    config["game"]["videos"]["left"] = YAML::Load("[rtsp://localhost/ice]");
    Write(config_path, config);
    Check(check().ok(), "Checking a configured live source should not require connecting to it");
    config["game"]["videos"]["left"] = "unavailable.mp4";
    Write(config_path, config);
    Check(cv::imwrite(png.string(), cv::Mat(100, 120, CV_8UC3, cv::Scalar(0))), "Cannot write fixture PNG");
    Check(!check().ok(), "An unrelated still admitted a missing original recording");
    config["rink"]["ice_contours_mask_count"] = 1;
    Check(
        cv::imwrite((png.parent_path() / "rink_mask_0.png").string(), cv::Mat::zeros(100, 120, CV_8UC1)),
        "Cannot write saved mask");
    Write(config_path, config);
    Check(check().ok(), "A saved mask frame must work without access to the original");
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
    Write(config_path, config);
    Check(!check().ok(), "Missing scoreboard corners admitted");
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    Write(config_path, config);
    Check(!check().ok(), "Disabled scoreboard corners admitted");
    config["rink"]["scoreboard"]["perspective_polygon"] = corners;
    Write(config_path, config);
    board["perspective_polygon"] = YAML::Load("[[1,1],[3,1],[3,3],[1,3]]");
    Check(!check().ok(), "Stale effective coordinates admitted");
    board.remove("perspective_polygon");
    Check(cv::imwrite(png.string(), cv::Mat(8, 8, CV_8UC3)), "Cannot shrink snapshot");
    Check(!check().ok(), "Saved corners exceed changed source dimensions");
    config["game"]["videos"]["right"] = "second.mp4";
    Write(config_path, config);
    const auto uncalibrated = check();
    Check(
        !uncalibrated.ok() && uncalibrated.message().find("Run stitching calibration") != std::string::npos,
        "Paired sources should explain how to calibrate the game even when a PNG exists");
    config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    config["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
    Write(config_path, config);
    const auto pending = check();
    Check(
        !pending.ok() && pending.message().find("Finish stitching calibration") != std::string::npos,
        "A pending camera change should explain how to restore the game geometry");
    auto cam = board["camera"];
    cam["enabled"] = true;
    cam["uri"] = "rtsp://localhost/scoreboard";
    cam["polygon"] = corners;
    Check(!check().ok(), "Independent camera has no dimensions");
    cam["source_dimensions"] = YAML::Load("[384,192]");
    Check(check().ok(), "Independent live camera should not rely on the game's stitching");
    cam["uri"] = YAML::Node(YAML::NodeType::Null);
    Check(!check().ok(), "Independent camera has no configured recording");
    cam["files"].push_back("first.mp4");
    Check(check().ok(), "Independent recording should be eligible");
    cam["files"].push_back("second.mp4");
    Check(check().ok(), "A later unavailable chapter should not block an earlier scoreboard frame");
    cam["preview_time"] = "00:00:00.2400";
    Check(!check().ok(), "Missing selected scoreboard chapter admitted");
    hm::media::test::Chapter(game / "second.mp4", "blue", "0");
    Check(check().ok(), "Second scoreboard chapter is available at the saved preview time");
    cam["preview_time"] = "00:00:00.4000";
    Check(absl::IsOutOfRange(check()), "Scoreboard preview at EOF was eligible");
    cam["preview_time"] = "-00:00:00.0400";
    Check(!check().ok(), "Negative camera preview time admitted");
    cam["preview_time"] = "malformed";
    Check(!check().ok(), "Malformed camera preview time admitted");
    cam["preview_time"] = "00:00:00.2400";
    cam["source_dimensions"][0] = 640;
    Check(!check().ok(), "Independent recording dimensions must match the saved selection");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
