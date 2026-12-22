#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"

#include <sys/stat.h>
#include <unistd.h>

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
Json Receipt(const fs::path& root) {
  std::ifstream input(root / "frame.json");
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
  auto observe = [&](uint64_t time) { owner->Observe(image, quad, {true, false}, 2048, time, false, stream); };
  observe(1600000000);
  Gpu(cudaStreamSynchronize(stream));
  Frame::Publish(owner, 7);
  auto good = Receipt(root);
  Check(
      good.Text("generation") == "7" && good.Text("source") == "stitched" && good.Text("time_ns") == "1600000000" &&
          good.Integer("width", 1, 8192) == 692 && good.Integer("height", 1, 8192) == 177,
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
