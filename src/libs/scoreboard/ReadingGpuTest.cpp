#include "hstream/src/libs/scoreboard/Reading.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace {
using hm::scoreboard::Reader;
using Quad = std::array<std::array<float, 2>, 4>;
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
void Gpu(cudaError_t error) {
  Check(error == cudaSuccess, cudaGetErrorString(error));
}
std::string Contents(const char* path) {
  std::ifstream file(path);
  Check(file.good(), std::string("Cannot read ") + path);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
Quad Corners(const cv::Mat& image) {
  const float w = image.cols - 1, h = image.rows - 1;
  return {{{0, 0}, {w, 0}, {w, h}, {0, h}}};
}
class Fixture {
 public:
  explicit Fixture(const std::string& layout) {
    auto parsed = Reader::Create(layout, 100);
    Check(parsed.ok(), parsed.status().ToString());
    reader = std::move(*parsed);
    Gpu(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
  }
  ~Fixture() {
    if (pixels)
      (void)hm::gpu::FreeDeviceReady(pixels);
    (void)cudaStreamDestroy(stream);
  }
  void Set(const cv::Mat& bgr) {
    cv::Mat packed;
    cv::cvtColor(bgr, packed, cv::COLOR_BGR2RGBA);
    if (pixels)
      Gpu(cudaFreeAsync(pixels, stream));
    pitch = packed.step;
    width = packed.cols;
    height = packed.rows;
    Gpu(cudaMallocAsync(&pixels, pitch * height, stream));
    Gpu(cudaMemcpyAsync(pixels, packed.data, pitch * height, cudaMemcpyHostToDevice, stream));
    Gpu(cudaStreamSynchronize(stream));
  }
  void Observe(const Quad& corners, uint64_t ns, hm::scoreboard::Orientation flip = {}) {
    auto status = reader->Observe(
        {pixels, nullptr, pitch, 0, width, height, hm::gpu::PixelFormat::kRgba8}, corners, flip, ns, stream);
    Check(status.ok(), status.ToString());
  }
  std::unique_ptr<Reader> reader;

 private:
  void* pixels{};
  size_t pitch{};
  int width{}, height{};
  cudaStream_t stream{};
};
void Synthetic() {
  const std::string layout =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"test","size":[110,58],"fields":{"home_score":{"number":{"digits":[[5,5,24,44]]}},"game_clock":{"s.t":{"digits":[[44,5,24,44],[80,5,24,44]],"dots":[[72,39,4,4]]}}}})";
  const std::array<cv::Vec4i, 7> strokes = {
      cv::Vec4i{4, 3, 19, 3},
      {20, 6, 20, 18},
      {20, 25, 20, 38},
      {4, 40, 19, 40},
      {3, 25, 3, 38},
      {3, 6, 3, 18},
      {4, 22, 19, 22}};
  cv::Mat board(58, 110, CV_8UC3, cv::Scalar::all(10));
  auto draw = [&](int x, int mask) {
    for (int i = 0; i < 7; ++i)
      if (mask & (1 << i)) {
        auto p = strokes[i];
        cv::line(board, {x + p[0], 5 + p[1]}, {x + p[2], 5 + p[3]}, cv::Scalar(25, 150, 245), 3);
      }
  };
  Fixture test(layout);
  const int masks[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
  draw(44, masks[8]);
  draw(80, masks[0]);
  board(cv::Rect(72, 39, 4, 4)).setTo(cv::Scalar::all(230));
  auto quad = Corners(board);
  for (int i = 0; i < 10; ++i) {
    board(cv::Rect(0, 0, 34, 58)).setTo(cv::Scalar::all(10));
    draw(5, masks[i]);
    test.Set(board);
    test.Observe(quad, i * 100000000ULL);
    auto fields = test.reader->latest()->fields;
    Check(fields["home_score"] == std::to_string(i) && fields["game_clock"] == "8.0", "Wrong numeral or clock tenths");
  }
  auto registered_layout = layout;
  registered_layout.insert(1, R"("clock_registration_radius":12,)");
  Fixture registered(registered_layout);
  // Shift the entire synthetic board. Both lamps and digits use the same
  // relative coordinates. The last digit moves beyond the image boundary.
  cv::Mat shifted;
  const cv::Mat translation = (cv::Mat_<double>(2, 3) << 1, 0, 11, 0, 1, 0);
  cv::warpAffine(board, shifted, translation, board.size());
  registered.Set(shifted);
  registered.Observe(quad, 0);
  Check(registered.reader->latest()->fields.at("home_score") == "9", "Shifted game-clock lamp lost the score");
  Check(!registered.reader->latest()->fields.at("game_clock"), "Accepted a digit cropped by the registration offset");
  // Remove the clock completely. An independent score still reads at its
  // nominal position, including after a previous displaced observation.
  cv::Mat no_clock = board.clone();
  no_clock.colRange(34, no_clock.cols).setTo(cv::Scalar::all(10));
  registered.Set(no_clock);
  registered.Observe(quad, 100000000);
  Check(registered.reader->latest()->fields.at("home_score") == "9", "Missing anchor lost the nominal score");
  cv::Mat competing = no_clock.clone();
  competing(cv::Rect(63, 39, 4, 4)).setTo(cv::Scalar::all(230));
  competing(cv::Rect(81, 39, 4, 4)).setTo(cv::Scalar::all(230));
  registered.Set(competing);
  registered.Observe(quad, 200000000);
  Check(registered.reader->latest()->fields.at("home_score") == "9", "Ambiguous lamps displaced an independent score");
  const std::string red_profile =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"red clock","illumination":"red","size":[110,58],)"
      R"("fields":{"game_clock":{"s.t":{"implicit_decimal":true,"digits":[[44,5,24,44],[80,5,24,44]],)"
      R"("dark_dots":[[72,12,4,4],[72,39,4,4]],"blank_digits":[[5,5,24,44]]}}}})";
  Fixture red(red_profile);
  board(cv::Rect(0, 0, 34, 58)).setTo(cv::Scalar::all(200));
  red.Set(board);
  red.Observe(quad, 0);
  Check(red.reader->latest()->fields.at("game_clock") == "8.0", "White reflection suppressed a red clock");
  board(cv::Rect(72, 12, 4, 4)).setTo(cv::Scalar(0, 0, 240));
  red.Set(board);
  red.Observe(quad, 100000000);
  Check(!red.reader->latest()->fields.at("game_clock"), "Lit colon allowed an implicit decimal");
  board.setTo(cv::Scalar::all(0));
  test.Set(board);
  test.Observe(quad, 950000000);
  Check(test.reader->latest()->time_ns == 900000000, "Re-read before next due time");
  test.Observe(quad, 930000000);
  Check(
      !test.reader->latest()->fields.at("home_score") && !test.reader->latest()->fields.at("game_clock"),
      "Stale reading after backwards seek");
  test.reader->Reset();
  Check(!test.reader->latest(), "Stale reading after reset");
  draw(5, masks[4]);
  cv::Mat reversed;
  cv::flip(board, reversed, 1);
  test.Set(reversed);
  test.Observe(quad, 0, {true, false});
  Check(test.reader->latest()->fields.at("home_score") == "4", "Mirrored selection changed score");
}
} // namespace
int main(int argc, char** argv) {
  try {
    if (argc == 1) {
      Synthetic();
      return 0;
    }
    Check(argc >= 3, "Expected layout JSON, board image and optional geometry JSON");
    Fixture test(Contents(argv[1]));
    auto image = cv::imread(argv[2]);
    Check(!image.empty(), "Cannot load private board fixture");
    auto quad = Corners(image);
    if (argc >= 4) {
      auto geometry = YAML::LoadFile(argv[3]);
      Check(
          geometry["size"][0].as<int>() == image.cols && geometry["size"][1].as<int>() == image.rows,
          "Wrong fixture geometry");
      for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 2; ++j)
          quad[i][j] = geometry["corners"][i][j].as<float>();
    }
    test.Set(image);
    int samples = argc == 5 ? std::stoi(argv[4]) : 1;
    auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < samples; ++i)
      test.Observe(quad, i * 100000000ULL);
    std::cerr << samples << " observations in "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() << " ms\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
