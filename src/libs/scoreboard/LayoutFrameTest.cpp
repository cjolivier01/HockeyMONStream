#include "hstream/src/libs/scoreboard/LayoutFrame.h"
#include "hstream/src/libs/scoreboard/LayoutFrameSource.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

#include <gst/rtsp-server/rtsp-server.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <png.h>
#include <fstream>
#include <thread>
#include "hstream/src/libs/media/TestMp4.h"

namespace {
using hm::media::test::Check;
using hm::scoreboard::ReadLayoutFrame;

// Include transparent pixels. Program reads the LED color independently of PNG alpha.
void WriteInterlaced(const std::filesystem::path& file, const cv::Mat& panorama) {
  cv::Mat rgba;
  cv::cvtColor(panorama, rgba, cv::COLOR_BGR2RGBA);
  std::vector<png_bytep> rows;
  for (int y = 0; y < rgba.rows; ++y) {
    rows.push_back(rgba.ptr(y));
    for (int x = 0; x < rgba.cols; ++x)
      rows.back()[4 * x + 3] = (x + y) % 256;
  }
  FILE* stream = std::fopen(file.c_str(), "wb");
  Check(stream != nullptr, "Cannot open interlaced fixture");
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png_create_info_struct(png);
  Check(png && info && !setjmp(png_jmpbuf(png)), "Cannot encode interlaced fixture");
  png_init_io(png, stream);
  png_set_IHDR(
      png,
      info,
      rgba.cols,
      rgba.rows,
      8,
      PNG_COLOR_TYPE_RGBA,
      PNG_INTERLACE_ADAM7,
      PNG_COMPRESSION_TYPE_DEFAULT,
      PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);
  png_write_image(png, rows.data());
  png_write_end(png, nullptr);
  png_destroy_write_struct(&png, &info);
  std::fclose(stream);
}

void CheckSnapshot(const std::filesystem::path& game, YAML::Node board) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  cv::Mat panorama(512, 4096, CV_8UC3, cv::Scalar(0, 0, 255));
  const cv::Rect roi(3450, 250, 64, 32);
  for (int y = 0; y < roi.height; ++y)
    for (int x = 0; x < roi.width; ++x)
      panorama.at<cv::Vec3b>(roi.y + y, roi.x + x) = {uint8_t(y * 7), uint8_t(x * 3), uint8_t(x % 2 ? 255 : 0)};
  YAML::Node saved;
  saved["game"]["videos"]["single"] = "game.mp4";
  saved["rink"]["ice_contours_mask_count"] = 1;
  Check(
      cv::imwrite((state / "rink_mask_0.png").string(), cv::Mat::zeros(panorama.size(), CV_8UC1)),
      "Cannot create mask");
  const auto polygon = YAML::Load("[[3450,250],[3513,250],[3513,281],[3450,281]]");
  saved["rink"]["scoreboard"]["perspective_polygon"] = polygon;
  std::ofstream(state / "config.yaml") << saved;
  board["perspective_polygon"] = polygon;
  const auto snapshot = state / "s.png";
  board["camera"]["preview_max_source_pixels"] = roi.area();
  for (bool interlaced : {false, true}) {
    if (interlaced)
      WriteInterlaced(snapshot, panorama);
    else
      Check(cv::imwrite(snapshot.string(), panorama), "Cannot write full-size panorama fixture");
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
  }
  int polls = 0;
  const auto stopped = ReadLayoutFrame(game, board, 0, [&polls] { return ++polls > 100; });
  Check(absl::IsCancelled(stopped.status()), "Cancelled PNG scan continued");
  std::filesystem::resize_file(snapshot, std::filesystem::file_size(snapshot) - 6);
  Check(absl::IsDataLoss(ReadLayoutFrame(game, board, 0, {}).status()), "Truncated PNG accepted after the board rows");
  Check(cv::imwrite(snapshot.string(), panorama), "Cannot restore panorama fixture");
  Check(!ReadLayoutFrame(game, board, 0, [] { return true; }).ok(), "Cancelled read succeeded");
  board["perspective_polygon"][0][0] = 10;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Changed saved selection admitted");
  board["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  board["camera"]["preview_max_source_pixels"] = 1000;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Oversized scoreboard region admitted");
  board["camera"]["preview_max_source_pixels"] = 3000000;
  saved["game"]["videos"]["second"] = "other.mp4";
  std::ofstream(state / "config.yaml") << saved;
  Check(!ReadLayoutFrame(game, board, 0, {}).ok(), "Snapshot from an uncalibrated pair was admitted");
}

void CheckRetainedMask(const std::filesystem::path& game) {
  using namespace hm::stitching;
  RinkMaskInputDescription d;
  d.width = d.height = 48;
  d.hugin_generation = "test-hugin";
  d.hugin_fingerprint = std::string(64, 'b');
  d.frame.selection = "00:00:02";
  d.frame.recording_time_ns = 2000000000;
  d.frame.sources = {{{game / "left-test.mp4", 2.1}, {game / "right-test.mp4", 2.2}}};
  for (const auto& camera : d.frame.sources)
    std::ofstream(camera.video) << "test camera";
  const std::array<std::array<float, 2>, 4> polygon{{{7, 8}, {18, 8}, {18, 22}, {7, 22}}};
  for (bool half : {false, true}) {
    d.format = half ? "half4-bits" : "rgba8";
    cv::Mat rgba(d.height, d.width, CV_8UC4);
    for (int row = 0; row < rgba.rows; ++row)
      for (int col = 0; col < rgba.cols; ++col)
        rgba.at<cv::Vec4b>(row, col) = {uint8_t(row), uint8_t(col), uint8_t(row + col), 255};
    cv::Mat packed;
    rgba.convertTo(packed, half ? CV_16FC4 : CV_8UC4);
    auto input = PublishRinkMaskInput(
        game, d, {1U << 18, 1U << 18}, [&](uint32_t first, uint32_t rows, void* out, size_t stride) {
          std::memcpy(out, packed.ptr(first), rows * stride);
          return absl::OkStatus();
        });
    Check(input.ok(), input.status().ToString());
    ScoreboardSelector::CanvasInspection canvas;
    canvas.width = d.width;
    canvas.height = d.height;
    canvas.rotation = 90;
    canvas.hugin_fingerprint = d.hugin_fingerprint;
    canvas.generation.hugin_generation = d.hugin_generation;
    canvas.retained_input = input->id;
    canvas.mask_time_ns = *d.frame.recording_time_ns;
    canvas.config["stitching"]["rink_mask_frame_time"] = d.frame.selection;
    auto f = canvas.config["rink"]["mask_frame"];
    f["selection"] = d.frame.selection;
    f["input_id"] = input->id;
    f["recording_time_ns"] = *d.frame.recording_time_ns;
    for (const auto& camera : d.frame.sources) {
      YAML::Node source;
      source["seconds"] = camera.seconds;
      source["video"] = camera.video.string();
      f["sources"].push_back(source);
    }
    const auto crop = hm::scoreboard::MakeLayoutFrameCrop(
        game, canvas, polygon, nullptr, 128, 512, 1000000000, {}, *canvas.mask_time_ns);
    Check(crop.ok(), crop.status().ToString());
    // A 90-degree output angle maps (7,8) to raw (39,7), around the centre of this 48-pixel canvas.
    const auto corner = crop->polygon[0];
    const auto pixel = crop->rgba.at<cv::Vec4b>(std::lround(corner[1]), std::lround(corner[0]));
    Check(
        pixel == cv::Vec4b(7, 39, 46, 255) && crop->time_ns == *canvas.mask_time_ns,
        "Wrong rotated retained mask samples");
    f["recording_time_ns"] = *d.frame.recording_time_ns + 1;
    Check(
        !hm::scoreboard::MakeLayoutFrameCrop(game, canvas, polygon, nullptr, 128, 512, 1000000000, {}).ok(),
        "Retained mask from another time admitted");
  }
}
void CheckTiff(const std::filesystem::path& game) {
  const auto path = game / "_hockeymon/panorama.tif";
  cv::Mat raw(128, 128, CV_16UC3);
  for (int y = 0; y < raw.rows; ++y)
    for (int x = 0; x < raw.cols; ++x)
      raw.at<cv::Vec3w>(y, x) = {uint16_t(y * 512), uint16_t(x * 512), uint16_t(0x9000)};
  Check(cv::imwrite(path.string(), raw), "Cannot write TIFF fixture");
  hm::stitching::ScoreboardSelector::CanvasInspection canvas;
  canvas.width = canvas.height = 128;
  canvas.rotation = 90;
  canvas.panorama_tiff = std::shared_ptr<FILE>(std::fopen(path.c_str(), "rb"), std::fclose);
  std::array<std::array<float, 2>, 4> polygon{{{17, 23}, {24, 23}, {24, 26}, {17, 26}}};
  auto load = [&](const std::function<bool()>& cancel = {}) {
    return hm::scoreboard::MakeLayoutFrameCrop(game, canvas, polygon, nullptr, 128, 128, 1000000000, cancel);
  };
  auto crop = load();
  Check(crop.ok(), crop.status().ToString());
  // At +90 degrees the raw coordinates are (127 - display_y, display_x).
  for (size_t i = 0; i < 4; ++i) {
    const auto x = std::lround(crop->polygon[i][0]), y = std::lround(crop->polygon[i][1]);
    const auto sample = crop->rgba.at<cv::Vec4b>(y, x);
    Check(
        sample == cv::Vec4b(144, 2 * (127 - polygon[i][1]), 2 * polygon[i][0], 255),
        "TIFF crop used the wrong post-stitch rotation, color depth, or coordinates");
  }
  Check(absl::IsCancelled(load([] { return true; }).status()), "Cancelled TIFF capture succeeded");
  canvas.origin_x = 40;
  Check(!load().ok(), "TIFF from another map origin admitted");
  canvas.origin_x = 0;
  canvas.width++;
  Check(!load().ok(), "TIFF from another canvas size admitted");
  canvas.width--;
  canvas.rotation = 0;
  bool replaced = false;
  const auto replaced_frame = load([&] {
    if (!replaced) {
      replaced = true;
      std::filesystem::rename(path, path.string() + ".old");
      std::ofstream(path) << "replacement";
    }
    return false;
  });
  Check(absl::IsAborted(replaced_frame.status()), "Replaced calibration TIFF admitted");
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
  const auto state = game / "_hockeymon";
  std::filesystem::remove(state / "s.png");
  YAML::Node single;
  single["game"]["videos"]["single"] = "camera.mp4";
  single["rink"]["scoreboard"]["perspective_polygon"] = board["camera"]["polygon"];
  std::ofstream(state / "config.yaml") << single;
  YAML::Node program = YAML::Clone(board);
  program["camera"]["enabled"] = false;
  single["game"]["videos"]["single"] = YAML::Load("[camera.mp4,camera.mp4]");
  single["playback"]["start_seconds"] = 1.42;
  std::ofstream(state / "config.yaml") << single;
  Check(cv::imwrite((state / "s.png").string(), cv::Mat::zeros(216, 384, CV_8UC3)), "Cannot write generic still");
  hm::scoreboard::LayoutFrameOrigin origin;
  auto at_start = ReadLayoutFrame(game, program, 0, {}, nullptr, {}, &origin);
  Check(at_start.ok() && origin == hm::scoreboard::LayoutFrameOrigin::kPlaybackStart, at_start.status().ToString());
  Check(
      at_start.ok() && at_start->time_ns == moved->time_ns && at_start->rgba == moved->rgba,
      "Single Program did not choose its configured start in the second chapter: " + at_start.status().ToString());
  // Archiving a mask bundle preserves its id in the game config. Neither the old mask
  // time nor the unrelated selector PNG may replace the operator's playback start.
  single["rink"]["mask_frame"] = YAML::Load("{selection: '00:00:00.440', recording_time_ns: 440000000}");
  single["rink"]["mask_frame"]["input_id"] = std::string(64, 'c');
  std::ofstream(state / "config.yaml") << single;
  const auto archived = ReadLayoutFrame(game, program, 0, {}, nullptr, {}, &origin);
  Check(
      archived.ok() && archived->time_ns == moved->time_ns && archived->rgba == moved->rgba &&
          origin == hm::scoreboard::LayoutFrameOrigin::kPlaybackStart,
      "An archived mask must allow the recorded start from the second chapter");
  single["rink"].remove("mask_frame");
  std::ofstream(state / "config.yaml") << single;
  auto overridden = ReadLayoutFrame(game, program, 0, {}, nullptr, 0);
  Check(overridden.ok() && overridden->rgba == first->rgba, "Unsaved zero start must override the saved time");
  Check(!ReadLayoutFrame(game, program, 0, {}, nullptr, 2000000000).ok(), "Single Program start beyond EOF admitted");
  std::filesystem::remove(state / "s.png");
  single["game"]["videos"]["single"] = "camera.mp4";
  single.remove("playback");
  std::ofstream(state / "config.yaml") << single;
  const auto generated = ReadLayoutFrame(game, program, 0, {});
  Check(generated.ok(), generated.status().ToString());
  Check(
      generated->rgba == first->rgba && !std::filesystem::exists(state / "s.png"),
      "Single Program capture changed pixels or published a calibration file");
  const auto rotated_file = game / "rotated.mp4";
  hm::media::test::Ffmpeg({"-display_rotation", "90", "-i", path.string(), "-c", "copy", rotated_file.string()});
  single["game"]["videos"]["single"] = "rotated.mp4";
  std::ofstream(state / "config.yaml") << single;
  auto rotated = ReadLayoutFrame(game, program, 0, {});
  Check(rotated.ok(), rotated.status().ToString());
  auto encoded = hm::media::ReadVideoStill(path.string(), false, 0, 384, 1000000, 5000000000, {});
  Check(encoded.ok(), encoded.status().ToString());
  cv::Mat displayed;
  cv::rotate(cv::Mat(216, 384, CV_8UC4, encoded->rgba.data()), displayed, cv::ROTATE_90_COUNTERCLOCKWISE);
  const auto expected_pixels = displayed(cv::Rect(100, 28, 64, 32));
  const auto actual_pixels = cv::Mat(32, 64, CV_8UC4, rotated->rgba.data());
  Check(
      cv::norm(actual_pixels, expected_pixels, cv::NORM_L1) / (64 * 32 * 3) < 4,
      "Program preview ignored the original recording display matrix");
  single["game"]["videos"]["single"] = "camera.mp4";
  std::ofstream(state / "config.yaml") << single;
  hm::scoreboard::LayoutFrameProgramInputs restricted;
  Check(!ReadLayoutFrame(game, program, 0, {}, &restricted).ok(), "Unadmitted Program media opened");
  restricted.sources["single"] = {path.string()};
  restricted.single_width = 385;
  restricted.single_height = 216;
  Check(!ReadLayoutFrame(game, program, 0, {}, &restricted).ok(), "Changed receipt canvas admitted");
  single["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(state / "config.yaml") << single;
  Check(!ReadLayoutFrame(game, program, 0, {}).ok(), "Program still invented missing corners");
  single["rink"]["scoreboard"]["perspective_polygon"] = board["camera"]["polygon"];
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
  single["game"]["videos"]["single"] = board["camera"]["uri"].as<std::string>();
  std::ofstream(state / "config.yaml") << single;
  const auto live_program = ReadLayoutFrame(game, program, 0, {});
  g_main_loop_quit(loop);
  serving.join();
  g_source_destroy(service);
  g_source_unref(service);
  gst_object_unref(server);
  g_main_loop_unref(loop);
  g_main_context_unref(context);
  Check(captured.ok(), captured.status().ToString());
  Check(live_program.ok(), live_program.status().ToString());
  Check(
      live_program->width == 64 && live_program->height == 32 && !std::filesystem::exists(state / "s.png"),
      "Wrong generated live Program crop");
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
    CheckTiff(game.path);
    CheckRetainedMask(game.path);
    CheckRecording(game.path, YAML::Clone(board));
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
