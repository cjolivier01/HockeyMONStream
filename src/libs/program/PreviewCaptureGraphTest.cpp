// The diagnostic capture command on the shared graph, with two synthetic cameras whose every frame is one grey
// that names it. A captured picture is read back here and compared with the frames its records name: the
// Stitched picture's two sides against the camera frames of the receipt, a camera's picture against its time.
// The last run plays at normal speed, which these small pictures leave the graph far ahead of: its preview's
// surfaces are all in use and the graph waits for one at every pair.
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <json-glib/json-glib.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <opencv2/imgcodecs.hpp>

#include "SavedStitcherTestGame.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/AmdStitchedPlayback.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"

namespace {
using namespace hm;
using media::test::Check;
namespace fs = std::filesystem;
constexpr GstClockTime kFrame = 40 * GST_MSECOND;
constexpr int kFrames = 120;
// The run starts at the cameras' frame 4, so a picture's time on the preview's timeline is not its frame's.
constexpr int kStart = 4;

std::mutex records_mutex;
std::condition_variable records_changed;
std::string records;

template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

// Each camera's luma for frame n, in eight-bit video units: twenty levels eight apart, rising on the left
// camera and falling on the right, so the two sides of a panorama name their frames apart.
int Luma(bool right, int frame) {
  return right ? 200 - 8 * (frame % 20) : 48 + 8 * (frame % 20);
}
// The grey a preview shows for a luma: full range from video range.
int Grey(int luma) {
  return static_cast<int>(std::lround((luma - 16) * 255.0 / 219.0));
}

// A Main 10 recording of grey frames at 25 fps, as VaCameraTestFile writes its own: software encoded, so an
// encoder error cannot corrupt both sides of a hardware round trip.
void WriteGreyCamera(const fs::path& recording, int width, int height, bool right) {
  GError* error{};
  auto* graph = gst_parse_launch(
      "appsrc name=camera format=time ! x265enc name=encoder speed-preset=ultrafast tune=zerolatency "
      "! h265parse ! mp4mux ! filesink name=output",
      &error);
  g_assert_no_error(error);
  auto* encoder = gst_bin_get_by_name(GST_BIN(graph), "encoder");
  g_object_set(
      encoder, "option-string", "pools=none:frame-threads=1:chromaloc=0:colorprim=1:transfer=1:colormatrix=1", nullptr);
  gst_object_unref(encoder);
  auto* input = gst_bin_get_by_name(GST_BIN(graph), "camera");
  auto* output = gst_bin_get_by_name(GST_BIN(graph), "output");
  g_object_set(output, "location", recording.c_str(), nullptr);
  GstVideoInfo info{};
  g_assert_true(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420_10LE, width, height));
  info.fps_n = 25;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_MPEG2;
  g_assert_true(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"));
  GstCaps* caps = gst_video_info_to_caps(&info);
  gst_app_src_set_caps(GST_APP_SRC(input), caps);
  gst_caps_unref(caps);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (int n = 0; n < kFrames; ++n) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, info.size, nullptr);
    GstVideoFrame image{};
    g_assert_true(gst_video_frame_map(&image, &info, buffer, GST_MAP_WRITE));
    // Neutral chroma: the picture is grey under any matrix.
    const int code[] = {4 * Luma(right, n), 4 * 128, 4 * 128};
    for (unsigned c = 0; c < 3; ++c) {
      auto* row = GST_VIDEO_FRAME_COMP_DATA(&image, c);
      for (int y = 0; y < GST_VIDEO_FRAME_COMP_HEIGHT(&image, c); ++y) {
        std::fill_n(reinterpret_cast<uint16_t*>(row), GST_VIDEO_FRAME_COMP_WIDTH(&image, c), code[c]);
        row += GST_VIDEO_FRAME_COMP_STRIDE(&image, c);
      }
    }
    gst_video_frame_unmap(&image);
    GST_BUFFER_PTS(buffer) = n * kFrame;
    GST_BUFFER_DURATION(buffer) = kFrame;
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(input), buffer), ==, GST_FLOW_OK);
  }
  gst_app_src_end_of_stream(GST_APP_SRC(input));
  auto* bus = gst_element_get_bus(graph);
  auto* message = gst_bus_timed_pop_filtered(bus, 60 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  g_assert_nonnull(message);
  g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
  gst_message_unref(message);
  gst_element_set_state(graph, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(output);
  gst_object_unref(input);
  gst_object_unref(graph);
}

// What the run has printed from `from` on, once it holds a whole line that begins with `text`: that line.
std::string Line(const std::string& text, size_t from, int seconds = 30) {
  std::unique_lock lock(records_mutex);
  std::string found;
  const bool came = records_changed.wait_for(lock, std::chrono::seconds(seconds), [&] {
    for (size_t at = from; (at = records.find(text, at)) != std::string::npos; ++at) {
      const auto end = records.find('\n', at);
      if ((at == 0 || records[at - 1] == '\n') && end != std::string::npos) {
        found = records.substr(at, end - at);
        return true;
      }
    }
    return false;
  });
  Check(came, "The run did not say: " + text + "\n--- it said ---\n" + records.substr(std::min(from, records.size())));
  return found;
}
size_t Said() {
  std::lock_guard lock(records_mutex);
  return records.size();
}
std::string Field(const std::string& line, const std::string& name) {
  const auto at = line.find(" " + name + "=");
  Check(at != std::string::npos, "No " + name + " in: " + line);
  const auto begin = at + name.size() + 2;
  return line.substr(begin, line.find(' ', begin) - begin);
}

// The mean grey of a square of a captured image, which must be grey there.
int GreyAt(const cv::Mat& image, int x, int y) {
  double sum = 0;
  int count = 0;
  for (int row = y - 4; row <= y + 4; ++row)
    for (int column = x - 4; column <= x + 4; ++column) {
      const auto pixel = image.at<cv::Vec3b>(row, column);
      Check(
          std::abs(pixel[0] - pixel[1]) <= 3 && std::abs(pixel[1] - pixel[2]) <= 3,
          "A captured grey picture is coloured at " + std::to_string(column) + "," + std::to_string(row));
      sum += pixel[1];
      ++count;
    }
  return static_cast<int>(std::lround(sum / count));
}
void Shows(int measured, bool right, int frame, const std::string& what) {
  Check(
      std::abs(measured - Grey(Luma(right, frame))) <= 4,
      what + ": the picture's grey " + std::to_string(measured) + " is not frame " + std::to_string(frame) + "'s " +
          std::to_string(Grey(Luma(right, frame))));
}

// One capture's answer.
struct Capture {
  std::string first; // The first record.
  std::optional<std::string> identity, receipt;
  bool unavailable() const {
    return first.rfind("runtime preview frame unavailable ", 0) == 0;
  }
};

struct Playback {
  int writer = -1;
  // The newest rate reset asked for. The run answers each command in its turn, so the answer to a reset sent
  // behind a capture says that every record of the capture has been printed.
  int resets = 100;
  std::future<absl::StatusOr<program::StreamingProgramResult>> played;
  // A failed check leaves its run playing. The run is stopped here, before the future waits for its thread:
  // a test that fails must end, not wait for its time limit.
  ~Playback() {
    if (writer < 0)
      return;
    if (write(writer, "q\n", 2) != 2)
      std::cerr << "Cannot stop the run of a failed check\n";
    close(writer);
  }
  void Send(const std::string& text) {
    Check(write(writer, text.data(), text.size()) == ssize_t(text.size()), "Cannot send a playback command");
  }
  // The text of one more reset, to send behind a capture.
  std::string Fence() {
    return "@reset-progress-rate " + std::to_string(++resets) + "\n";
  }
  // Sends the capture and returns its records.
  Capture Ask(const std::string& channel, const fs::path& path) {
    const auto from = Said();
    Send("@capture-preview-frame " + channel + " " + path.string() + "\n" + Fence());
    return Answer(channel, path, from);
  }
  // The records of a capture sent after `from` with the newest fence behind it: the first record, and the
  // identity and the receipt where the run gave them.
  Capture Answer(const std::string& channel, const fs::path& path, size_t from) {
    Line("HSTREAM_PROGRESS status=reset generation=" + std::to_string(resets) + " ", from);
    Capture capture;
    capture.first = Line("runtime preview frame ", from);
    Check(
        capture.first.find(" channel=" + channel + " path=" + path.string()) != std::string::npos,
        "The answer names another capture: " + capture.first);
    std::lock_guard lock(records_mutex);
    const auto end = records.find("HSTREAM_PROGRESS status=reset generation=" + std::to_string(resets) + " ", from);
    const std::string identity = "\nruntime preview frame identity channel=" + channel + " path=" + path.string() + " ";
    const std::string receipt = "\nHSTREAM_PREVIEW_CAPTURE ";
    const auto line = [&](const std::string& begins) -> std::optional<std::string> {
      const auto at = records.find(begins, from);
      if (at == std::string::npos || at > end)
        return std::nullopt;
      return records.substr(at + 1, records.find('\n', at + 1) - at - 1);
    };
    capture.identity = line(identity);
    if (auto found = line(receipt))
      capture.receipt = found->substr(receipt.size() - 1);
    return capture;
  }
};

// The camera frames a receipt names, as their numbers, and its other fields checked.
struct Named {
  int left = -1, right = -1;
  bool crop = false;
};
Named ReadReceipt(
    const std::string& text,
    const std::string& channel,
    const fs::path& path,
    const std::string& identity) {
  std::unique_ptr<JsonParser, void (*)(JsonParser*)> parser(
      json_parser_new(), [](JsonParser* p) { g_object_unref(p); });
  Check(json_parser_load_from_data(parser.get(), text.c_str(), -1, nullptr), "The receipt is not JSON: " + text);
  auto* receipt = json_node_get_object(json_parser_get_root(parser.get()));
  const auto member = [&](const char* key) { return std::string(json_object_get_string_member(receipt, key)); };
  Check(
      json_object_get_int_member(receipt, "version") == 1 && member("interface") == "qt" &&
          member("run") == "native-pid:" + std::to_string(getpid()) && member("channel") == channel &&
          member("path") == path.string() && member("rendererGeneration") == Field(identity, "generation") &&
          member("sourcePts") == Field(identity, "pipeline-pts-ns"),
      "The receipt is not this capture's: " + text);
  Named named;
  named.crop = !json_object_get_null_member(receipt, "crop");
  auto* sources = json_object_get_array_member(receipt, "physicalSources");
  const auto count = json_array_get_length(sources);
  Check(json_object_get_boolean_member(receipt, "physicalIdentityValid") == (count == 2), "physicalIdentityValid");
  if (!count)
    return named;
  Check(count == 2, "A receipt names both cameras or neither: " + text);
  for (guint index = 0; index < 2; ++index) {
    auto* camera = json_array_get_object_element(sources, index);
    const std::string uri = json_object_get_string_member(camera, "uri");
    const std::string file = index ? "/right.mp4" : "/left.mp4";
    Check(
        uri.rfind("file://", 0) == 0 && uri.size() > file.size() &&
            uri.compare(uri.size() - file.size(), file.size(), file) == 0 &&
            std::string(json_object_get_string_member(camera, "sourceId")) == std::to_string(index) &&
            std::stoi(json_object_get_string_member(camera, "width")) > 0 &&
            std::stoi(json_object_get_string_member(camera, "height")) > 0,
        "The receipt's camera " + std::to_string(index) + ": " + text);
    const auto pts = std::stoull(json_object_get_string_member(camera, "ptsNs"));
    // A frame's time in its file, to the container's tick.
    const auto phase = pts % kFrame;
    Check(phase < GST_MSECOND || kFrame - phase < GST_MSECOND, "The receipt's camera time is no frame's: " + text);
    (index ? named.right : named.left) = static_cast<int>((pts + kFrame / 2) / kFrame);
  }
  return named;
}

// A Stitched capture: the picture of the panorama's size, its identity under `generation`, and a receipt whose
// two camera frames are the ones the picture's two sides show. Returns the frame.
int Stitched(const Capture& capture, const fs::path& path, const std::string& channel, int generation, int first) {
  Check(
      capture.first == "runtime preview frame channel=" + channel + " path=" + path.string() + " width=448 height=192",
      "A Stitched capture's first record: " + capture.first);
  Check(capture.identity.has_value(), "A shown Stitched picture has no identity: " + capture.first);
  Check(Field(*capture.identity, "generation") == std::to_string(generation), "generation: " + *capture.identity);
  Check(capture.receipt.has_value(), "A Stitched capture has no receipt");
  const auto named = ReadReceipt(*capture.receipt, channel, path, *capture.identity);
  Check(named.left >= 0 && named.left == named.right && !named.crop, "The receipt's pair: " + *capture.receipt);
  // The picture's time on the preview's timeline counts from the first pair since the last seek.
  Check(
      std::stoull(Field(*capture.identity, "pipeline-pts-ns")) == uint64_t(named.left - first) * kFrame,
      "The identity's time is not the named frame's: " + *capture.identity + " frame " + std::to_string(named.left));
  const cv::Mat image = cv::imread(path.string(), cv::IMREAD_COLOR);
  Check(image.cols == 448 && image.rows == 192, "The captured image's size");
  // Each camera alone: the left one's side, and the right one's beyond the left picture's edge.
  Shows(GreyAt(image, 32, 96), false, named.left, "the left camera's side of " + path.filename().string());
  Shows(GreyAt(image, 424, 96), true, named.right, "the right camera's side of " + path.filename().string());
  return named.left;
}

void Refused(const Capture& capture, const std::string& channel, const fs::path& path, const std::string& message) {
  Check(
      capture.first ==
              "runtime preview frame unavailable channel=" + channel + " path=" + path.string() +
                  " message=" + message &&
          !capture.identity && !capture.receipt && !fs::exists(path),
      "A refused capture: " + capture.first);
}

void Run(const fs::path& app) {
  media::test::Directory tmp;
  const auto game = tmp.path / "game";
  const auto captures = tmp.path / "captures";
  fs::create_directories(captures);
  stitcher::test::WriteSavedGame(game);
  std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=448\nmax-canvas-dimension=0\n"
         "source-canvas-width=896\nsource-canvas-height=384\ncanvas-width=448\ncanvas-height=192\n"
         "max-output-width-applied=1\nmax-canvas-dimension-applied=0\n";
  std::ofstream(game / "_hockeymon" / "config.yaml")
      << "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
         "stitching: {post_stitch_rotate_degrees: 0}\n"
         "hstream_ui: {stitching_calibration: {invalidation_id: solved, status: complete}}\n";
  WriteGreyCamera(game / "left.mp4", 384, 192, false);
  WriteGreyCamera(game / "right.mp4", 256, 128, true);
  setenv("HOME", tmp.path.c_str(), 1);
  setenv("HM_GAME_DIR", tmp.path.c_str(), 1);
  setenv("HM_CONFIG_ROOT", app.parent_path().c_str(), 1);
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
  // A hard seam: each side of the panorama is one camera's pixels.
  auto launch = Take(
      program::LoadProgramLaunchConfig(
          "game",
          app,
          {"pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0,pipeline.hmaudio1.enable=0,"
           "pipeline.primary-gie.config-file=/missing/detector.yaml,stitching.blend_mode=gpu-hard-seam"},
          {},
          program::LaunchStages::kStitching));
  char pci[32];
  Check(hipDeviceGetPCIBusId(pci, sizeof(pci), launch.amd.gpu_id) == hipSuccess, "Missing GPU");
  const fs::path node = std::string("/dev/dri/by-path/pci-") + pci + "-render";
  auto display = Take(program::VaOffscreenDisplay::Create(node));
  const auto import = gpu::SetVaImportMode(launch.amd.va_import);
  Check(import.ok(), import.ToString());
  gpu::VaVideoReaderConfig src{
      gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      node,
      launch.amd.reader_queue_frames,
      launch.amd.operation_timeout_ns,
      launch.amd.cancellation_poll_ns,
      launch.amd.graph_reader_pool_frames};
  auto reader = Take(gpu::VaStereoVideo::Create({{src, src}, launch.chapters, launch.frame_offsets}, {}));
  program::ProgramCalibrationRequest calibration{{}, {}, 448};
  calibration.invalidation_id = "solved";

  // Starts a run with the desktop's windows, or with a window of its own, as fast as it goes or at normal
  // speed. The run pauses itself under request 1 once three pairs are complete, so the dialogue that follows
  // finds a picture shown.
  const auto start = [&](const std::map<std::string, uintptr_t>& windows, const std::string& active, bool paced) {
    int commands[2];
    Check(pipe(commands) == 0 && dup2(commands[0], STDIN_FILENO) >= 0, "Cannot set up playback commands");
    close(commands[0]);
    {
      std::lock_guard lock(records_mutex);
      records.clear();
    }
    auto playback = std::make_unique<Playback>();
    playback->writer = commands[1];
    auto* run = playback.get();
    playback->played = std::async(std::launch::async, [&, run, windows, active, paced] {
      std::atomic<int> pairs{0};
      std::atomic<bool> stopped{false};
      program::AmdStitchedPlaybackRequest request{
          launch,
          *reader,
          calibration,
          kStart * kFrame,
          {},
          {},
          true,
          paced,
          false,
          0,
          windows,
          active,
          {},
          display->context(),
          [] { return false; },
          [&stopped] { return stopped.load(); },
          [&stopped] { stopped = true; },
          [] {},
          [&pairs, run](const program::StreamingProgress&) {
            if (++pairs == 3)
              run->Send("@process-pause 1\n");
          },
          [] {}};
      return program::RunAmdStitchedPlayback(request);
    });
    return playback;
  };
  const auto finish = [&](std::unique_ptr<Playback> playback) {
    playback->Send("q\n");
    Check(
        playback->played.wait_for(std::chrono::seconds(60)) == std::future_status::ready,
        "The run did not end at its stop");
    const auto result = playback->played.get();
    close(playback->writer);
    playback->writer = -1;
    Check(result.ok(), "The run failed: " + result.status().ToString());
  };
  const std::string absent = "GPU preview has not presented a frame";
  const std::string no_channel = "This run has no preview of that channel";

  {
    // The desktop's windows for Stitched and the first camera, with the receipts asked for.
    setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", "1", 1);
    auto run = start({{"stitched", 1}, {"source0", 2}}, "stitched", false);
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=1", 0);
    // The paused window holds a picture of the first timeline, which started at frame kStart.
    const int held = Stitched(run->Ask("stitched", captures / "a.png"), captures / "a.png", "stitched", 1, kStart);
    Check(held >= kStart && held < kStart + 12, "The first captured frame is not one the run had played");
    // `main` is the run's main channel, and is answered under that name.
    Stitched(run->Ask("main", captures / "b.png"), captures / "b.png", "main", 1, kStart);
    // A channel this run has no preview of is refused by its name, and one that is not shown has no picture.
    Refused(run->Ask("program", captures / "c.png"), "program", captures / "c.png", no_channel);
    Refused(run->Ask("source1", captures / "d.png"), "source1", captures / "d.png", no_channel);
    Refused(run->Ask("source0", captures / "e.png"), "source0", captures / "e.png", absent);
    // A seek, and a capture straight behind it: the picture is the new place's first pair, frame 10, at time
    // zero of the new timeline, and not the picture the window showed before the seek.
    auto from = Said();
    run->Send(
        "@process-resume 1\n@seek 240000000 2\n@capture-preview-frame stitched " + (captures / "f.png").string() +
        "\n" + run->Fence() + "@process-pause 3\n");
    Line("HSTREAM_SEEK status=ok generation=2 position_ns=240000000", from);
    Check(
        Stitched(run->Answer("stitched", captures / "f.png", from), captures / "f.png", "stitched", 1, kStart + 6) ==
            kStart + 6,
        "A capture straight after a seek did not show the new place's first pair");
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=3", from);
    // Once more, from a timeline that had a single picture, at the time zero the next one starts with: what
    // the run remembered of that picture must not be said of this one.
    from = Said();
    run->Send(
        "@process-resume 3\n@seek 480000000 4\n@capture-preview-frame stitched " + (captures / "g.png").string() +
        "\n" + run->Fence() + "@process-pause 5\n");
    Line("HSTREAM_SEEK status=ok generation=4 position_ns=480000000", from);
    Check(
        Stitched(run->Answer("stitched", captures / "g.png", from), captures / "g.png", "stitched", 1, kStart + 12) ==
            kStart + 12,
        "A capture after a second seek named a picture of the timeline before it");
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=5", from);
    // The camera's channel is selected while the run stands still: it has shown nothing yet, and Stitched,
    // switched off, shows nothing any more.
    from = Said();
    run->Send("@set-preview-active source0 6\n");
    Line("HSTREAM_PREVIEW channel=source0 status=activated generation=6", from);
    Refused(run->Ask("source0", captures / "h.png"), "source0", captures / "h.png", absent);
    Refused(run->Ask("stitched", captures / "i.png"), "stitched", captures / "i.png", absent);
    from = Said();
    run->Send("@process-resume 5\n");
    Line("HSTREAM_PREVIEW channel=source0 status=ready generation=6", from);
    run->Send("@process-pause 7\n");
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=7", from);
    // The camera's picture, at the camera's own size, under the request that showed it. Its receipt names
    // no pair and no crop, as the NVIDIA application's for a source channel. Its time names the frame.
    const auto camera = run->Ask("source0", captures / "j.png");
    Check(
        camera.first ==
            "runtime preview frame channel=source0 path=" + (captures / "j.png").string() + " width=384 height=192",
        "The camera's capture: " + camera.first);
    Check(
        camera.identity && Field(*camera.identity, "generation") == "6" && camera.receipt,
        "The camera's capture has no identity under its request, or no receipt");
    const auto unnamed = ReadReceipt(*camera.receipt, "source0", captures / "j.png", *camera.identity);
    Check(unnamed.left < 0 && unnamed.right < 0 && !unnamed.crop, "A camera's receipt named a pair or a crop");
    const auto time = std::stoull(Field(*camera.identity, "pipeline-pts-ns"));
    Check(time % kFrame == 0 && time > 0, "The camera's picture has no frame's time: " + *camera.identity);
    const cv::Mat image = cv::imread((captures / "j.png").string(), cv::IMREAD_COLOR);
    Check(image.cols == 384 && image.rows == 192, "The camera's image size");
    for (const auto& [x, y] : {std::pair{40, 40}, {340, 40}, {40, 150}, {340, 150}})
      Shows(GreyAt(image, x, y), false, kStart + 12 + int(time / kFrame), "the camera's picture");
    finish(std::move(run));
  }
  {
    // A window of the run's own, launched without the desktop's channels and without the receipts: the
    // identity is given under request zero, and no receipt.
    unsetenv("HSTREAM_PREVIEW_CAPTURE_METADATA");
    auto run = start({}, {}, false);
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=1", 0);
    for (const std::string channel : {"main", "stitched"}) {
      const auto path = captures / (channel + "-plain.png");
      const auto capture = run->Ask(channel, path);
      Check(
          capture.first ==
              "runtime preview frame channel=" + channel + " path=" + path.string() + " width=448 height=192",
          "A plain window's capture: " + capture.first);
      Check(
          capture.identity && Field(*capture.identity, "generation") == "0" && !capture.receipt,
          "A plain window's capture has no identity under request zero, or has a receipt nobody asked for");
      const auto time = std::stoull(Field(*capture.identity, "pipeline-pts-ns"));
      Check(time % kFrame == 0, "A plain window's picture has no frame's time");
      const cv::Mat image = cv::imread(path.string(), cv::IMREAD_COLOR);
      Check(image.cols == 448 && image.rows == 192, "A plain window's image size");
      Shows(GreyAt(image, 32, 96), false, kStart + int(time / kFrame), "a plain window's left side");
      Shows(GreyAt(image, 424, 96), true, kStart + int(time / kFrame), "a plain window's right side");
    }
    Refused(run->Ask("source0", captures / "k.png"), "source0", captures / "k.png", no_channel);
    {
      std::lock_guard lock(records_mutex);
      Check(records.find("HSTREAM_PREVIEW_CAPTURE") == std::string::npos, "A receipt nobody asked for");
    }
    finish(std::move(run));
  }
  {
    // At normal speed, captured as it plays. The graph has each pair ready long before its time, so every
    // surface of the preview is in use, queued for the window or on it, and the graph waits for the window
    // to let one go. A picture that waits for its time must keep its surface meanwhile: each capture's two
    // sides are the camera frames its receipt names, and not those of a pair rendered later into the same
    // surface.
    setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", "1", 1);
    auto run = start({}, {}, true);
    Line("HSTREAM_PROCESS_PAUSE status=prepared generation=1", 0);
    const auto from = Said();
    run->Send("@process-resume 1\n");
    Line("HSTREAM_PROCESS_PAUSE status=resumed generation=1", from);
    int first = -1, last = -1;
    std::chrono::steady_clock::time_point first_at, last_at;
    for (int look = 0; look < 6; ++look) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      const auto path = captures / ("paced-" + std::to_string(look) + ".png");
      const int frame = Stitched(run->Ask("main", path), path, "main", 0, kStart);
      Check(frame >= last, "A paced capture went back in time");
      last = frame;
      last_at = std::chrono::steady_clock::now();
      if (first < 0) {
        first = frame;
        first_at = last_at;
      }
    }
    // The window moved on with the clock, and no faster: a frame every twenty-fifth of a second, with room
    // for the picture a capture's redraw shows early and for the answers' own time. Unpaced, the run is
    // through its hundred and sixteen frames before the second capture.
    const double seconds = std::chrono::duration<double>(last_at - first_at).count();
    std::cerr << "paced: frames " << first << " to " << last << " in " << seconds << " s\n";
    Check(last > first, "The paced run stood still");
    Check(last - first <= seconds * 25 + 8, "The run at normal speed ran ahead of its clock");
    finish(std::move(run));
  }
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 2, "Expected application YAML");
    setenv("GST_GL_WINDOW", "surfaceless", 1);
    setenv("GST_GL_API", "gles2", 1);
    setenv("GST_GL_PLATFORM", "egl", 1);
    gst_init(nullptr, nullptr);
    g_set_print_handler(+[](const char* message) {
      {
        std::lock_guard lock(records_mutex);
        records += message;
      }
      records_changed.notify_all();
      std::cerr << message;
    });
    Run(fs::absolute(argv[1]));
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
