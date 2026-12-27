#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"

#include <sys/stat.h>

#include <gst/app/gstappsrc.h>
#include <unistd.h>
#include <atomic>

#include <filesystem>
#include <fstream>
#include <iostream>

#include <opencv2/imgcodecs.hpp>
#include "hstream/src/libs/runtime_worker/Json.h"

namespace {
using Frame = hm::scoreboard::PausedLayoutFrame;
using hm::runtime_worker::Json;
namespace fs = std::filesystem;
void Check(bool result, const char* message) {
  if (!result)
    throw std::runtime_error(message);
}
void Gpu(cudaError_t status) {
  if (status != cudaSuccess)
    throw std::runtime_error(cudaGetErrorString(status));
}
Json Receipt(const fs::path& root, const char* name = "frame.json") {
  std::ifstream input(root / name);
  return Json::Parse(std::string(std::istreambuf_iterator<char>(input), {}));
}
void CheckReadinessRecords(const fs::path& root) {
  const auto records = root / "readiness.txt";
  std::fflush(stdout);
  FILE* capture = std::fopen(records.c_str(), "w");
  Check(capture, "cannot capture readiness records");
  const auto original = dup(STDOUT_FILENO);
  Check(original >= 0 && dup2(fileno(capture), STDOUT_FILENO) >= 0, "cannot redirect readiness records");
  std::fclose(capture);
  auto frame = Frame::Create();
  Frame::Announce(frame);
  for (const auto reason : {Frame::Unavailable::kCameraUnavailable, Frame::Unavailable::kCameraWait,
                            Frame::Unavailable::kCorners, Frame::Unavailable::kClock, Frame::Unavailable::kCapture}) {
    frame->Reset("private camera file or address", reason);
    frame->Reset("private diagnostic changed", reason);
  }
  Frame::Announce(frame);
  frame->Reset();
  std::fflush(stdout);
  Check(dup2(original, STDOUT_FILENO) >= 0, "cannot restore stdout");
  close(original);
  std::ifstream input(records);
  std::vector<std::string> actual;
  for (std::string line; std::getline(input, line);)
    if (!line.empty())
      actual.push_back(line);
  std::vector<std::string> expected;
  for (const char* why : {"", " reason=camera-unavailable", " reason=camera-wait", " reason=corners", " reason=clock",
                          " reason=capture", " reason=capture", ""})
    expected.push_back(std::string("HSTREAM_SCOREBOARD_LAYOUT_READY source=none") + why);
  Check(actual == expected, "availability transition, reannouncement or sanitized reason mismatch");
}
// A clocked GstBaseSink renders behind the producer, and can preroll one
// more picture when paused. Compare the saved pixels to its render handoff.
void QueuedDisplay(const fs::path& root) {
  struct Fixture {
    std::shared_ptr<Frame> owner = Frame::Create();
    void* gpu = nullptr;
    cudaStream_t stream{};
    Frame::Polygon quad{{{0, 0}, {31, 0}, {31, 15}, {0, 15}}};
    std::atomic<int> produced{-1}, rendered{-1}, preroll{-1};
    std::atomic<GstClockTime> rendered_pts{GST_CLOCK_TIME_NONE};
    std::atomic<bool> failure{false};
  } f;
  Gpu(cudaStreamCreateWithFlags(&f.stream, cudaStreamNonBlocking));
  constexpr size_t bytes = 32 * 16 * 4;
  Gpu(cudaMallocAsync(&f.gpu, bytes, f.stream));
  auto* graph = gst_parse_launch(
      "appsrc name=input format=time caps=video/x-raw,format=RGBA,width=32,height=16,framerate=30/1 "
      "! identity name=board ! queue max-size-buffers=6 max-size-time=0 max-size-bytes=0 "
      "! fakesink name=window sync=true signal-handoffs=true",
      nullptr);
  Check(graph != nullptr, "queued presentation graph");
  auto* board = gst_bin_get_by_name(GST_BIN(graph), "board");
  auto* sink = gst_bin_get_by_name(GST_BIN(graph), "window");
  auto* src = gst_bin_get_by_name(GST_BIN(graph), "input");
  g_signal_connect(
      board,
      "handoff",
      G_CALLBACK((+[](GstElement*, GstBuffer* b, gpointer data) {
        auto& f = *static_cast<Fixture*>(data);
        guint8 color;
        if (gst_buffer_extract(b, 0, &color, 1) != 1 ||
            cudaMemsetAsync(f.gpu, color, 32 * 16 * 4, f.stream) != cudaSuccess) {
          f.failure = true;
          return;
        }
        const auto pts = GST_BUFFER_PTS(b);
        f.owner->Observe(
            {f.gpu, nullptr, 32 * 4, 0, 32, 16, hm::gpu::PixelFormat::kRgba8},
            f.quad,
            {},
            128,
            GST_SECOND * 90 + pts,
            false,
            f.stream,
            pts);
        f.produced = color;
      })),
      &f);
  g_signal_connect(
      sink,
      "handoff",
      G_CALLBACK((+[](GstElement*, GstBuffer* b, GstPad*, gpointer data) {
        auto& f = *static_cast<Fixture*>(data);
        guint8 color;
        if (gst_buffer_extract(b, 0, &color, 1) != 1)
          f.failure = true;
        else {
          f.rendered_pts = GST_BUFFER_PTS(b);
          f.rendered = color;
        }
      })),
      &f);
  g_signal_connect(
      sink,
      "preroll-handoff",
      G_CALLBACK((+[](GstElement*, GstBuffer* b, GstPad*, gpointer data) {
        auto& f = *static_cast<Fixture*>(data);
        guint8 color;
        if (gst_buffer_extract(b, 0, &color, 1) == 1)
          f.preroll = color;
      })),
      &f);
  auto status = gst_element_set_state(graph, GST_STATE_PLAYING);
  Check(status != GST_STATE_CHANGE_FAILURE, "start queued display");
  for (uint64_t index = 0; index < 48; ++index) {
    auto* buffer = gst_buffer_new_allocate(nullptr, bytes, nullptr);
    gst_buffer_memset(buffer, 0, index, bytes);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(index, GST_SECOND, 30);
    GST_BUFFER_DURATION(buffer) = GST_SECOND / 30;
    Check(gst_app_src_push_buffer(GST_APP_SRC(src), buffer) == GST_FLOW_OK, "queue test frame");
  }
  const auto deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
  while (f.rendered < 6 && g_get_monotonic_time() < deadline)
    g_usleep(1000);
  gst_element_set_state(graph, GST_STATE_PAUSED);
  Check(
      gst_element_get_state(graph, nullptr, nullptr, GST_SECOND) == GST_STATE_CHANGE_SUCCESS, "settled queued display");
  Frame::Publish(f.owner, 125, f.rendered_pts.load());
  auto receipt = Receipt(root);
  const auto actual = cv::imread((root / "frame.png").string(), cv::IMREAD_UNCHANGED);
  const int rendered = f.rendered;
  Check(
      !f.failure && rendered >= 6 && f.preroll > rendered && f.produced > f.preroll && !actual.empty() &&
          actual.at<cv::Vec4b>(7, 12)[0] == rendered &&
          receipt.Text("time_ns") == std::to_string(GST_SECOND * 90 + f.rendered_pts),
      "paused PNG/time must match the rendered handoff despite queued producer and preroll frames");
  std::cout << "queued display: rendered=" << rendered << " preroll=" << f.preroll << " produced=" << f.produced
            << "\n";
  const Frame::ReceiverFrame receiver{"program", 19, 4, 7002};
  const auto earlier = gst_util_uint64_scale(rendered - 1, GST_SECOND, 30);
  Check(Frame::Publish(f.owner, 125, earlier, receiver, Frame::Artifact::kReceiverRequest), "exact capture failed");
  const auto exact = Receipt(root, "presented.json");
  const auto identity = exact.Get("receiver_frame");
  const auto receiver_png = cv::imread((root / "presented.png").string(), cv::IMREAD_UNCHANGED);
  Check(
      exact.Text("generation") == "125" && identity.Text("peer") == "19" && identity.Text("operation") == "4" &&
          identity.Text("sequence") == "7002" && identity.Text("channel") == "program" && !receiver_png.empty() &&
          receiver_png.at<cv::Vec4b>(7, 12)[0] == rendered - 1 && Receipt(root).Dump() == receipt.Dump() &&
          cv::imread((root / "frame.png").string(), cv::IMREAD_UNCHANGED).at<cv::Vec4b>(7, 12)[0] == rendered,
      "receiver capture returned another frame or changed the original pause");
  // The same producer/receiver queue also serves another tab that has no
  // visible preview. Its generic snapshot uses current processed pixels.
  Check(Frame::Publish(f.owner, 126), "could not capture the current headless board");
  Check(!f.owner->TakeEditorPause(), "A queued frame consumed the layout check before the editor opened");
  f.owner->BeforeResume(125);
  Check(!f.owner->TakeEditorPause(), "A stale resume armed a layout check");
  const auto save = [&](int generation) {
    std::ofstream(root / "selected-layout.json")
        << R"({"key":"managed:edited","generation":")" << generation
        << R"(","alignment":{},"profile":{"schema":"hstream-scoreboard-layout-v1","name":"edited","size":[24,48],"fields":{"period":{"number":{"digits":[[0,0,24,48]]}}}}})";
  };
  save(126);
  Check(f.owner->BeforeResume(126) == "0,0,31,0,31,15,0,15", "The current edit did not enable an untoned board");
  Check(Frame::Publish(f.owner, 127) && f.owner->BeforeResume(127).empty(), "An unedited pause changed the board");
  Check(f.owner->TakeEditorPause() == 126 && !f.owner->TakeEditorPause(), "An unedited pause lost the pending edit");
  f.owner->BeforeResume(126);
  Check(!f.owner->TakeEditorPause(), "A duplicate resume armed a second layout check");
  for (const auto generation : {128, 129}) {
    Check(Frame::Publish(f.owner, generation), "Could not publish a consecutive pause");
    save(generation);
    f.owner->BeforeResume(generation);
  }
  Check(
      f.owner->TakeEditorPause() == 129 && !f.owner->TakeEditorPause(), "The newest edit did not supersede the first");
  fs::remove(root / "selected-layout.json");
  const auto generic = Receipt(root);
  const auto current = cv::imread((root / "frame.png").string(), cv::IMREAD_UNCHANGED);
  Check(
      !generic.Has("receiver_frame") && !current.empty() && current.at<cv::Vec4b>(7, 12)[0] == f.produced &&
          generic.Text("time_ns") ==
              std::to_string(90 * GST_SECOND + gst_util_uint64_scale(f.produced, GST_SECOND, 30)) &&
          Receipt(root, "presented.json").Dump() == exact.Dump(),
      "generic pause inherited a connected receiver's older board");
  Frame::Publish(f.owner, 126, GST_CLOCK_TIME_NONE);
  Check(Receipt(root).Has("error"), "unavailable rendered PTS silently selected newest");
  gst_element_set_state(graph, GST_STATE_NULL);
  gst_object_unref(src);
  gst_object_unref(sink);
  gst_object_unref(board);
  gst_object_unref(graph);
  f.owner.reset();
  Gpu(cudaFreeAsync(f.gpu, f.stream));
  Gpu(cudaStreamSynchronize(f.stream));
  Gpu(cudaStreamDestroy(f.stream));
}
void CheckHistoryWindow(const fs::path& root, int width, int height, int slots, bool browser, bool camera) {
  auto* element = gst_element_factory_make("identity", nullptr);
  Check(element != nullptr, "missing fixture element");
  if (camera) {
    // The cropper creates its owner at caps initialization, after browser attachment.
    if (browser)
      Frame::EnableReceiverHistory(element);
    Frame::Attach(element, Frame::Create());
  }
  Frame::Polygon quad{{{0, 0}, {float(width - 1), 0}, {float(width - 1), float(height - 1)}, {0, float(height - 1)}}};
  if (!camera) {
    auto config = YAML::Load(
        "rink: {stitched_output_generation: test, scoreboard: {flip_horizontal: false,"
        " flip_vertical: false, camera: {enabled: false, preview_max_dimension: 1024}}}");
    config["rink"]["scoreboard"]["perspective_polygon"] = quad;
    Frame::ConfigureStitched(element, config, {});
    if (browser)
      Frame::EnableReceiverHistory(element);
  }
  auto owner = Frame::From(element);
  Check(bool(owner), "fixture has no layout frame owner");
  cudaStream_t stream;
  Gpu(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
  void* input = nullptr;
  size_t bytes = size_t(width) * height * 4;
  Gpu(cudaMallocAsync(&input, bytes, stream));
  const hm::gpu::Image image{input, nullptr, size_t(width) * 4, 0, width, height, hm::gpu::PixelFormat::kRgba8};
  constexpr int latest = 140;
  auto pts = [](int index) { return gst_util_uint64_scale(index, GST_SECOND, 60); };
  for (int i = 1; i <= latest; ++i) {
    Gpu(cudaMemsetAsync(input, i, bytes, stream));
    if (camera)
      owner->Observe(image, quad, {}, 1024, pts(i), true, stream, pts(i));
    else
      owner->ObserveStitched(image, "test", pts(i), {}, stream);
  }
  if (browser) {
    Frame::EnableReceiverHistory(element); // Reattachment must preserve a live ring.
    const Frame::ReceiverFrame receiver{"program", 2, 7, latest - 23};
    Check(
        Frame::Publish(owner, 3, pts(latest - 23), receiver, Frame::Artifact::kReceiverRequest),
        "ordinary browser delay lost the receiver-confirmed frame");
    const auto png = cv::imread((root / "presented.png").string(), cv::IMREAD_UNCHANGED);
    Check(
        png.cols == width && png.rows == height && png.at<cv::Vec4b>(height / 2, width / 2)[0] == latest - 23 &&
            Receipt(root, "presented.json").Text("source") == (camera ? "camera" : "stitched"),
        "delayed receiver request returned different board pixels or source");
  }
  Check(Frame::Publish(owner, 4, pts(latest - slots + 1)), "oldest board inside the frame or byte budget was lost");
  Check(
      !Frame::Publish(owner, 5, pts(latest - slots)) && Receipt(root).Has("error"),
      "served a board beyond the frame or byte budget");
  gst_object_unref(element);
  owner.reset();
  Gpu(cudaFreeAsync(input, stream));
  Gpu(cudaStreamSynchronize(stream));
  Gpu(cudaStreamDestroy(stream));
}
void Exercise(const fs::path& root, int width, int height) {
  auto owner = Frame::Create();
  Check(bool(owner), "opted-in run lost its frame source");
  cudaStream_t stream;
  Gpu(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
  void* input = nullptr;
  const size_t pitch = size_t(width) * 4;
  Gpu(cudaMallocAsync(&input, pitch * height, stream));
  Gpu(cudaMemsetAsync(input, 85, pitch * height, stream));
  Frame::Polygon quad{{{35, 40}, {726, 40}, {726, 216}, {35, 216}}};
  std::array<unsigned char, 4> red{0xff, 0, 0, 0xff};
  Gpu(cudaMemcpyAsync(static_cast<char*>(input) + 40 * pitch + 35 * 4, red.data(), 4, cudaMemcpyHostToDevice, stream));
  const hm::gpu::Image image{input, nullptr, pitch, 0, width, height, hm::gpu::PixelFormat::kRgba8};
  auto observe = [&](uint64_t time) { owner->Observe(image, quad, {true, false}, 2048, time, false, stream, time); };
  observe(1600000000);
  Gpu(cudaStreamSynchronize(stream));
  Frame::Publish(owner, 7);
  auto good = Receipt(root);
  Check(
      good.Text("generation") == "7" && good.Text("source") == "stitched" && good.Text("time_ns") == "1600000000" &&
          good.Integer("width", 1, 8192) == 692 && good.Integer("height", 1, 8192) == 177 &&
          good.Boolean("flip_horizontal") && !good.Boolean("flip_vertical"),
      "wrong frame identity");
  const auto png = cv::imread((root / "frame.png").string(), cv::IMREAD_UNCHANGED);
  Check(
      png.type() == CV_8UC4 && png.cols == 692 && png.rows == 177 &&
          png.at<cv::Vec4b>(0, 691) == cv::Vec4b(0, 0, 255, 255),
      "lost source corner, orientation, or native detail");
  owner->Reset();
  Frame::Publish(owner, 8);
  const auto failed = Receipt(root);
  Check(failed.Text("generation") == "8" && failed.Has("error") && !failed.Has("source"), "seek served old pixels");
  // Gst can acknowledge PAUSED before the last camera warp completes.
  Gpu(cudaLaunchHostFunc(stream, [](void*) { g_usleep(40000); }, nullptr));
  owner->Observe(image, quad, {}, 320, 1800000000, true, stream);
  Frame::Publish(owner, 9);
  const auto camera = Receipt(root);
  Check(camera.Text("source") == "camera" && camera.Integer("width", 1, 8192) == 320, "lost independent camera cap");

  // Device-clock measurement includes the event recording and dispatch overhead at production board size.
  cudaEvent_t start, stop;
  Gpu(cudaEventCreate(&start));
  Gpu(cudaEventCreate(&stop));
  constexpr unsigned iterations = 256;
  for (int enabled = 0; enabled < 2; ++enabled) {
    if (enabled)
      observe(0);
    Gpu(cudaEventRecord(start, stream));
    for (unsigned i = 0; i < iterations; ++i) {
      if (enabled)
        observe(i);
    }
    Gpu(cudaEventRecord(stop, stream));
    Gpu(cudaEventSynchronize(stop));
    float ms = 0;
    Gpu(cudaEventElapsedTime(&ms, start, stop));
    std::cout << width << "x" << height << " capture=" << enabled
              << " board=692x177 microseconds/frame=" << ms * 1000 / iterations << "\n";
  }
  Frame::Publish(owner, 11, 0);
  Check(Receipt(root).Has("error"), "evicted frame served different pixels");
  observe(255);
  Frame::Publish(owner, 12, 255);
  Check(Receipt(root).Has("error"), "ambiguous frame PTS selected a different picture");
  Gpu(cudaEventDestroy(start));
  Gpu(cudaEventDestroy(stop));
  owner.reset();
  Gpu(cudaFreeAsync(input, stream));
  Gpu(cudaStreamSynchronize(stream));
  Gpu(cudaStreamDestroy(stream));
}
} // namespace
int main() {
  gst_init(nullptr, nullptr);
  char name[] = "/tmp/hstream-paused-layout-XXXXXX";
  if (!mkdtemp(name))
    return 1;
  try {
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    Check(!Frame::Create(), "ordinary run enabled capture");
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", name, 1);
    CheckReadinessRecords(name);
    Frame::Publish({}, 4);
    Check(Receipt(name).Text("generation") == "4" && Receipt(name).Has("error"), "no frame accepted");
    chmod(name, 0755);
    Frame::Publish({}, 5);
    Check(Receipt(name).Text("generation") == "4", "used a shared directory");
    chmod(name, 0700);
    QueuedDisplay(name);
    CheckHistoryWindow(name, 639, 320, 82, true, false); // 64 MiB at production board dimensions
    CheckHistoryWindow(name, 160, 80, 128, true, true); // frame-count cap for a compact camera crop
    CheckHistoryWindow(name, 160, 80, 16, false, true); // local playback retains its smaller queue
    Exercise(name, 3840, 2160);
    Exercise(name, 7680, 4320);
    fs::remove_all(name);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    fs::remove_all(name);
    return 1;
  }
}
