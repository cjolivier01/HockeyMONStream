#include "hstream/src/libs/scoreboard/LayoutFrame.h"

#include <gst/rtsp-server/rtsp-server.h>
#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include <thread>
#include "hstream/src/libs/media/TestMp4.h"

namespace {
using hm::media::test::Check;
using hm::scoreboard::ReadLayoutFrame;

void CheckSnapshot(const std::filesystem::path& game, YAML::Node board) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  cv::Mat panorama(512, 4096, CV_8UC3, cv::Scalar(0, 0, 255));
  const cv::Rect roi(3450, 250, 64, 32);
  for (int y = 0; y < roi.height; ++y)
    for (int x = 0; x < roi.width; ++x)
      panorama.at<cv::Vec3b>(roi.y + y, roi.x + x) = {uint8_t(y * 7), uint8_t(x * 3), uint8_t(x % 2 ? 255 : 0)};
  Check(cv::imwrite((state / "s.png").string(), panorama), "Cannot write full-size panorama fixture");
  YAML::Node saved;
  saved["game"]["videos"]["single"] = "game.mp4";
  const auto polygon = YAML::Load("[[3450,250],[3513,250],[3513,281],[3450,281]]");
  saved["rink"]["scoreboard"]["perspective_polygon"] = polygon;
  std::ofstream(state / "config.yaml") << saved;
  board["perspective_polygon"] = polygon;
  for (bool flip_x : {false, true})
    for (bool flip_y : {false, true}) {
      board["flip_horizontal"] = flip_x;
      board["flip_vertical"] = flip_y;
      auto image = ReadLayoutFrame(game, board, 0, {});
      Check(image.ok(), image.status().ToString());
      Check(image->width == 64 && image->height == 32 && image->time_ns == 0, "Wrong board bounds");
      for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
          const auto pixel = panorama.at<cv::Vec3b>(roi.y + (flip_y ? 31 - y : y), roi.x + (flip_x ? 63 - x : x));
          const auto* actual = image->rgba.data() + (64 * y + x) * 4;
          Check(
              actual[0] == pixel[2] && actual[1] == pixel[1] && actual[2] == pixel[0] && actual[3] == 255,
              "Rectification lost native pixel detail or used the wrong flip");
        }
    }
  Check(!ReadLayoutFrame(game, board, 0, [] { return true; }).ok(), "Cancelled read succeeded");
  board["perspective_polygon"][0][0] = 10;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Changed saved selection admitted");
  board["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  board["camera"]["preview_max_source_pixels"] = 1000;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Oversized snapshot admitted");
  board["camera"]["preview_max_source_pixels"] = 3000000;
  saved["game"]["videos"]["second"] = "other.mp4";
  std::ofstream(state / "config.yaml") << saved;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Snapshot from an uncalibrated pair was admitted");
}

void CheckRecording(const std::filesystem::path& game, YAML::Node board) {
  const auto path = game / "camera.mp4";
  hm::media::test::Ffmpeg({"-f", "lavfi", "-i", "testsrc2=s=384x216:r=25:d=1", "-c:v", "libx264", path.string()});
  board["camera"]["enabled"] = true;
  board["camera"]["files"] = YAML::Load("[camera.mp4,camera.mp4]");
  board["camera"]["source_dimensions"] = YAML::Load("[384,216]");
  board["camera"]["polygon"] = YAML::Load("[[100,28],[163,28],[163,59],[100,59]]");
  const auto first = ReadLayoutFrame(game, board, 0, {});
  const auto moved = ReadLayoutFrame(game, board, 1420000000, {});
  Check(first.ok() && moved.ok(), first.status().ToString() + " " + moved.status().ToString());
  Check(moved->time_ns == 1440000000 && first->rgba != moved->rgba, "Wrong chapter time or static camera image");
  auto full = hm::media::ReadVideoStill(path.string(), false, 440000000, 384, 1000000, 5000000000, {});
  Check(full.ok(), full.status().ToString());
  int error = 0;
  for (int y = 4; y < moved->height - 4; ++y)
    for (int x = 4; x < moved->width - 4; ++x)
      for (int channel = 0; channel < 3; ++channel)
        error += std::abs(
            int(moved->rgba[(y * moved->width + x) * 4 + channel]) -
            int(full->rgba[((y + 28) * 384 + x + 100) * 4 + channel]));
  Check(error < (64 - 8) * (32 - 8) * 3 * 3, "Camera ROI does not match the original decoder pixels");
  gst_init(nullptr, nullptr);
  auto* context = g_main_context_new();
  auto* loop = g_main_loop_new(context, false);
  auto* server = gst_rtsp_server_new();
  gst_rtsp_server_set_address(server, "127.0.0.1");
  gst_rtsp_server_set_service(server, "0");
  auto* factory = gst_rtsp_media_factory_new();
  auto* mounts = gst_rtsp_server_get_mount_points(server);
  const auto live = "( filesrc location=\"" + path.string() +
      "\" ! qtdemux ! h264parse ! identity sync=true ! rtph264pay name=pay0 pt=96 )";
  gst_rtsp_media_factory_set_launch(factory, live.c_str());
  gst_rtsp_mount_points_add_factory(mounts, "/board", factory);
  gst_object_unref(mounts);
  auto* service = gst_rtsp_server_create_source(server, nullptr, nullptr);
  Check(service, "Cannot start the live scoreboard fixture");
  g_source_attach(service, context);
  board["camera"]["files"] = YAML::Node(YAML::NodeType::Sequence);
  board["camera"]["uri"] = "rtsp://127.0.0.1:" + std::to_string(gst_rtsp_server_get_bound_port(server)) + "/board";
  std::thread serving([&] { g_main_loop_run(loop); });
  const auto captured = ReadLayoutFrame(game, board, 0, {});
  g_main_loop_quit(loop);
  serving.join();
  g_source_destroy(service);
  g_source_unref(service);
  gst_object_unref(server);
  g_main_loop_unref(loop);
  g_main_context_unref(context);
  Check(captured.ok(), captured.status().ToString());
  Check(captured->width == 64 && captured->height == 32 && captured->time_ns >= 0, "Wrong live camera board");
  board["camera"]["files"].push_back("camera.mp4");
  board["camera"]["uri"] = YAML::Node(YAML::NodeType::Null);
  board["camera"]["source_dimensions"][0] = 400;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Changed camera geometry admitted");
}
} // namespace

int main() {
  try {
    hm::media::test::Directory game;
    auto board = YAML::Load(R"(
flip_horizontal: false
flip_vertical: false
camera:
  enabled: false
  uri: null
  preview_max_dimension: 128
  preview_max_source_pixels: 3000000
  operation_timeout_ms: 5000
)");
    CheckSnapshot(game.path, YAML::Clone(board));
    CheckRecording(game.path, YAML::Clone(board));
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
