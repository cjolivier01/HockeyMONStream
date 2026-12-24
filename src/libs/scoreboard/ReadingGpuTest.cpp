#include "hstream/src/libs/scoreboard/Reading.h"

#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "hstream/src/libs/scoreboard/ReadingKernel.h"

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
  // Ten readings a second are due at the frames the reader reads anyway, 100 ms apart from its first.
  explicit Fixture(const std::string& layout, uint64_t per_second = 10, bool log_readings = false) {
    auto parsed = Reader::Create(layout, per_second, log_readings);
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
  // One picture by itself. After a reset the reader publishes what it reads.
  void Still(const Quad& corners, uint64_t ns, hm::scoreboard::Orientation flip = {}) {
    reader->Reset();
    Observe(corners, ns, flip);
  }
  std::unique_ptr<Reader> reader;

 private:
  void* pixels{};
  size_t pitch{};
  int width{}, height{};
  cudaStream_t stream{};
};
// The strokes each numeral lights, one bit each: top, upper right, lower right, bottom, lower left, upper left,
// middle.
const int kStrokes[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
// The seven strokes of a numeral in a 24 x 44 cell, less those of `dead`, which never light.
void Numeral(cv::Mat& board, int x, int y, int value, int dead = 0) {
  const std::array<cv::Vec4i, 7> strokes = {
      cv::Vec4i{4, 3, 19, 3},
      {20, 6, 20, 18},
      {20, 25, 20, 38},
      {4, 40, 19, 40},
      {3, 25, 3, 38},
      {3, 6, 3, 18},
      {4, 22, 19, 22}};
  for (int i = 0; i < 7; ++i)
    if (kStrokes[value] & ~dead & (1 << i)) {
      auto p = strokes[i];
      cv::line(board, {x + p[0], y + p[1]}, {x + p[2], y + p[3]}, cv::Scalar(25, 150, 245), 3);
    }
}
// What the kernel alone makes of one board: a code and two strengths for each cell of the layout, and what its
// registration scratch holds after the scores.
struct KernelRead {
  hm::scoreboard::ReadingLayout layout;
  std::vector<int8_t> codes;
  std::vector<uint8_t> strengths;
  // A cell's strength in the light it is read by, and in the camera's.
  int Strength(int cell) const {
    return strengths[cell];
  }
  int Seen(int cell) const {
    return strengths[codes.size() + cell];
  }
  // The game clock's offset, then that of each field that follows a colon of its own. None without a scratch.
  std::vector<cv::Point> offsets;
  // Whether the game clock's lamps were found, as the scratch has it. -1 for a layout without a scratch.
  int found{-1};
  // What the decode makes of this one read.
  std::string Field(const char* name) const {
    return layout.Decode(0, codes, strengths).fields.at(name).value_or("unknown");
  }
};
KernelRead Classify(const std::string& profile, const cv::Mat& bgr) {
  using hm::scoreboard::ReadingCell;
  auto parsed = hm::scoreboard::ReadingLayout::Parse(profile);
  Check(parsed.ok(), parsed.status().ToString());
  KernelRead read{std::move(*parsed)};
  const auto& layout = read.layout;
  Check(bgr.cols == layout.width && bgr.rows == layout.height, "A board that is not the layout's size");
  cv::Mat rgba;
  cv::cvtColor(bgr, rgba, cv::COLOR_BGR2RGBA);
  const size_t pixels = rgba.total(), count = layout.cells.size();
  const size_t scores = hm::scoreboard::RegistrationScores(layout.registration);
  const size_t scratch = hm::scoreboard::RegistrationScratch(layout.registration);
  // The board, the cells and the scratch, then a code and two strengths for each cell.
  const size_t bytes = pixels * sizeof(uchar4) + count * sizeof(ReadingCell) + scratch * sizeof(int) + 3 * count;
  cudaStream_t stream{};
  Gpu(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
  void* block = nullptr;
  Gpu(cudaMallocAsync(&block, bytes, stream));
  auto* board = static_cast<uchar4*>(block);
  auto* cells = reinterpret_cast<ReadingCell*>(board + pixels);
  auto* registration = reinterpret_cast<int*>(cells + count);
  auto* codes = reinterpret_cast<int8_t*>(registration + scratch);
  auto* strengths = reinterpret_cast<uint8_t*>(codes + count);
  // Whatever the kernel does not write keeps this pattern.
  Gpu(cudaMemsetAsync(block, 0x5a, bytes, stream));
  Gpu(cudaMemcpyAsync(board, rgba.data, pixels * sizeof(uchar4), cudaMemcpyHostToDevice, stream));
  Gpu(cudaMemcpyAsync(cells, layout.cells.data(), count * sizeof(ReadingCell), cudaMemcpyHostToDevice, stream));
  Gpu(hm::scoreboard::ClassifyCells(
      board,
      layout.red_only,
      layout.width,
      layout.height,
      cells,
      static_cast<int>(count),
      layout.registration,
      scratch ? registration : nullptr,
      codes,
      strengths,
      stream));
  read.codes.resize(count);
  read.strengths.resize(2 * count);
  // The offset pairs, then the flag.
  std::vector<int> placed(scratch - scores);
  Gpu(cudaMemcpyAsync(read.codes.data(), codes, count, cudaMemcpyDeviceToHost, stream));
  Gpu(cudaMemcpyAsync(read.strengths.data(), strengths, 2 * count, cudaMemcpyDeviceToHost, stream));
  if (scratch)
    Gpu(cudaMemcpyAsync(
        placed.data(), registration + scores, placed.size() * sizeof(int), cudaMemcpyDeviceToHost, stream));
  Gpu(cudaFreeAsync(block, stream));
  Gpu(cudaStreamSynchronize(stream));
  Gpu(cudaStreamDestroy(stream));
  if (scratch) {
    const size_t found = hm::scoreboard::RegistrationFound(layout.registration) - scores;
    for (size_t i = 0; i < found; i += 2)
      read.offsets.emplace_back(placed[i], placed[i + 1]);
    read.found = placed[found];
  }
  return read;
}
// Where the kernel put the game clock, and whether it says that it found its lamps.
void Placed(const KernelRead& read, cv::Point offset, bool found, const std::string& what) {
  Check(!read.offsets.empty(), what + ": the layout has no registration scratch");
  const auto at = read.offsets.front();
  Check(
      at == offset && read.found == int(found),
      what + ": game clock at (" + std::to_string(at.x) + ", " + std::to_string(at.y) + "), found " +
          std::to_string(read.found));
}
// An offset of none is what the kernel gives when it found the game clock's lamps on their cells, and also when
// it accepted no place for them. One int after the offsets tells the two apart.
void Registration() {
  // A game clock, a score, and a penalty row that follows a colon of its own.
  const std::string head = R"({"schema":"hstream-scoreboard-layout-v1","name":"lamps","size":[240,120],)";
  const std::string radius = R"("clock_registration_radius":12,)";
  const std::string colon = R"("mm:ss":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44],[108,5,24,44]],)"
                            R"("dots":[[68,16,4,4],[68,36,4,4]]})";
  const std::string implicit = R"("ss.t":{"implicit_decimal":true,"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44]],)"
                               R"("dark_dots":[[68,16,4,4],[68,36,4,4]],"blank_digits":[[108,5,24,44]]})";
  const std::string rest = R"(},"home_score":{"number":{"digits":[[150,5,24,44],[180,5,24,44]]}},)"
                           R"("home_penalty_1_clock":{"m:ss":{"digits":[[8,66,24,44],[48,66,24,44],[78,66,24,44]],)"
                           R"("dots":[[36,78,4,4],[36,98,4,4]]}}}})";
  const auto layout = head + radius + R"("fields":{"game_clock":{)" + colon + rest;
  const auto lamp = [](cv::Mat& image, int x, int y, int level) {
    image(cv::Rect(x, y, 4, 4)).setTo(cv::Scalar::all(level));
  };
  // The clock shows 12:34 and the score 7. The row shows 1:23, 3 pixels right of its boxes and 2 below them.
  cv::Mat dark(120, 240, CV_8UC3, cv::Scalar::all(10));
  for (int i = 0; i < 4; ++i)
    Numeral(dark, 8 + 30 * i + 10 * (i / 2), 5, i + 1);
  Numeral(dark, 180, 5, 7);
  for (int i = 0; i < 3; ++i)
    Numeral(dark, 11 + 30 * i + 10 * (i > 0), 68, i + 1);
  lamp(dark, 39, 80, 230);
  lamp(dark, 39, 100, 230);
  cv::Mat board = dark.clone();
  lamp(board, 68, 16, 230);
  lamp(board, 68, 36, 230);
  const auto row = [](const KernelRead& read, cv::Point offset, const char* message) {
    Check(read.offsets.size() == 2 && read.offsets[1] == offset, message);
  };
  // The lamps on their cells: found, at no offset.
  auto read = Classify(layout, board);
  Placed(read, {0, 0}, true, "Lamps on their cells");
  row(read, {3, 2}, "The row is not at its colon");
  Check(read.Field("game_clock") == "12:34" && read.Field("home_penalty_1_clock") == "1:23", "Lost a clock");
  // The whole board 5 pixels right and 3 down: found there, and the row with it.
  cv::Mat moved;
  const cv::Mat translation = (cv::Mat_<double>(2, 3) << 1, 0, 5, 0, 1, 3);
  cv::warpAffine(board, moved, translation, board.size());
  read = Classify(layout, moved);
  Placed(read, {5, 3}, true, "Board 5 pixels right and 3 down");
  row(read, {8, 5}, "The row did not move with the board");
  Check(read.Field("game_clock") == "12:34" && read.Field("home_score") == "7", "Lost the board that moved");
  // No lamp lit: not found. The cells stay where the layout has them, and the row looks around its own.
  read = Classify(layout, dark);
  Placed(read, {0, 0}, false, "No lamp lit");
  row(read, {3, 2}, "A row lost its colon when the game clock's is dark");
  Check(read.Field("home_score") == "7" && read.Field("home_penalty_1_clock") == "1:23", "Lost a field at its cells");
  // Two colons as bright and nothing else, 9 pixels either side of the cells: neither is the board's place.
  cv::Mat rivals(120, 240, CV_8UC3, cv::Scalar::all(10));
  for (const int x : {59, 77}) {
    lamp(rivals, x, 16, 230);
    lamp(rivals, x, 36, 230);
  }
  Placed(Classify(layout, rivals), {0, 0}, false, "Two rival colons");
  // One of them dimmer by a quarter is no rival: the brighter one is found.
  for (const int y : {16, 36})
    lamp(rivals, 59, y, 199);
  Placed(Classify(layout, rivals), {9, 0}, true, "A colon and a dimmer one");
  // A game clock that has no lamp to register on, only an implicit decimal: not found, and the row still
  // follows its colon.
  read = Classify(head + radius + R"("fields":{"game_clock":{)" + implicit + rest, board);
  Check(
      !read.layout.registration.count && read.layout.registration.local_count == 1,
      "Expected one row to follow a colon");
  Placed(read, {0, 0}, false, "A game clock without a lamp");
  row(read, {3, 2}, "A row lost its colon without a game clock lamp");
  // Without a radius the kernel has no scratch, and nothing to say: the cells are read where they are.
  read = Classify(head + R"("fields":{"game_clock":{)" + colon + rest, moved);
  Check(read.offsets.empty() && read.found == -1, "A layout without a radius has a registration scratch");
  Check(read.Field("game_clock") == "unknown", "A layout without a radius followed the board");
  // A lone lamp places the game clock only where its format's spare digit shows no stroke. This clock has a
  // colon, and in tenths the colon's lower lamp alone with the last digit dark. The board is 9 pixels right and
  // 4 down. Showing 13.6 it is found by that lamp, a pixel farther right: a lamp 4 pixels wide fits two offsets
  // alike, and the digit beside it takes a little from the nearer one. Showing 9:43 with one lamp of the colon
  // lit, the spare digit shows the 3 where that lamp would place the board: the clock is not found, and does
  // not read where the layout has it.
  const std::string digits = "[8,5,24,44],[38,5,24,44],[78,5,24,44]";
  const std::string partial =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"partial","size":[300,120],"clock_registration_radius":12,)"
      R"("fields":{"game_clock":{"mm:ss":{"digits":[)" +
      digits + R"(,[108,5,24,44]],"dots":[[65,16,4,4],[65,36,4,4]]},"ss.t":{"digits":[)" + digits +
      R"(],"dots":[[65,36,4,4]],"dark_dots":[[65,16,4,4]],"blank_digits":[[108,5,24,44]]}}}})";
  const auto shown = [&](const char* clock) {
    cv::Mat image(120, 300, CV_8UC3, cv::Scalar::all(10));
    for (int i = 0; i < 4; ++i)
      if (clock[i] != ' ')
        Numeral(image, 8 + 30 * i + 10 * (i / 2), 5, clock[i] - '0');
    lamp(image, 65, 36, 235);
    cv::Mat shifted;
    const cv::Mat by = (cv::Mat_<double>(2, 3) << 1, 0, 9, 0, 1, 4);
    cv::warpAffine(image, shifted, by, image.size());
    return shifted;
  };
  read = Classify(partial, shown("136 "));
  Placed(read, {10, 4}, true, "A tenths clock and its one lamp");
  Check(read.Field("game_clock") == "13.6", "Lost the tenths clock that moved");
  read = Classify(partial, shown(" 943"));
  Placed(read, {0, 0}, false, "One lamp of a colon and a lit spare digit");
  Check(read.Field("game_clock") == "unknown", "A clock with one lamp of its colon read");
}
// The registration keeps what it looks at on the board. A translation that takes a lamp's cell or a spare
// digit's cell over an edge places nothing.
void Containment() {
  const std::string head =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"edges","size":[110,58],"clock_registration_radius":12,)"
      R"("fields":{"game_clock":{)";
  // A tenths clock with one lamp and these spare digits.
  const auto tenths = [&](const std::string& spares) {
    return head + R"("s.t":{"digits":[[44,5,24,44],[80,5,24,44]],"dots":[[72,39,4,4]],"blank_digits":[)" + spares +
        "]}}}}";
  };
  const auto lamps = [](std::initializer_list<cv::Rect> lit) {
    cv::Mat board(58, 110, CV_8UC3, cv::Scalar::all(10));
    for (const auto& rect : lit)
      board(rect & cv::Rect(0, 0, 110, 58)).setTo(cv::Scalar::all(230));
    return board;
  };
  struct Edge {
    const char* name;
    cv::Point lamp, offset;
    const char* spare;
  };
  // A lamp 11 pixels from its cell places the board, at the nearer of its two equal centres. It does not when
  // that translation takes a spare digit of the format over an edge.
  for (const Edge& edge :
       {Edge{"right", {83, 39}, {11, 0}, "[104,3,6,40]"},
        Edge{"left", {61, 39}, {-10, 0}, "[2,3,6,40]"},
        Edge{"top", {72, 28}, {0, -10}, "[100,2,6,40]"},
        Edge{"bottom", {72, 50}, {0, 11}, "[100,16,6,40]"}}) {
    const auto board = lamps({cv::Rect(edge.lamp.x, edge.lamp.y, 4, 4)});
    const std::string what = std::string("the ") + edge.name + " edge";
    Placed(Classify(tenths(""), board), edge.offset, true, "A lamp moved toward " + what);
    Placed(Classify(tenths("[40,12,6,30]"), board), edge.offset, true, "A spare digit that stays inside " + what);
    Placed(Classify(tenths(edge.spare), board), {0, 0}, false, "A spare digit over " + what);
    // Every spare digit of a format is kept on the board, not only its first.
    Placed(
        Classify(tenths(std::string("[40,12,6,30],") + edge.spare), board),
        {0, 0},
        false,
        "A second spare digit over " + what);
  }
  // A lone lamp one row over the bottom edge is found at the last place on the board. Three rows over, a single
  // row of it is left, and that is no lamp.
  const auto low = head + R"("s.t":{"digits":[[44,5,24,44],[80,5,24,44]],"dots":[[72,50,4,4]]}}}})";
  Placed(Classify(low, lamps({cv::Rect(72, 55, 4, 4)})), {0, 4}, true, "A lamp one row over the bottom edge");
  Placed(Classify(low, lamps({cv::Rect(72, 57, 4, 4)})), {0, 0}, false, "A lamp three rows over the bottom edge");
  // A colon is followed up to an edge. Four rows farther one of its lamps has left the board: only its last row
  // still shows, and no translation that keeps that lamp's cell on the board finds the colon. The upper lamp is
  // the first of the two, the lower the second.
  const auto colon = [&](int y) {
    return head + R"("mm:ss":{"digits":[[4,10,12,22],[18,10,12,22],[40,10,12,22],[54,10,12,22]],"dots":[[32,)" +
        std::to_string(y) + ",4,5],[32," + std::to_string(y + 20) + ",4,5]]}}}}";
  };
  const auto pair = [&](int y) { return lamps({cv::Rect(32, y, 4, 5), cv::Rect(32, y + 20, 4, 5)}); };
  Placed(Classify(colon(6), pair(0)), {0, -6}, true, "A colon at the top edge");
  Placed(Classify(colon(6), pair(-4)), {0, 0}, false, "A colon whose upper lamp left the board");
  Placed(Classify(colon(27), pair(33)), {0, 6}, true, "A colon at the bottom edge");
  Placed(Classify(colon(27), pair(37)), {0, 0}, false, "A colon whose lower lamp left the board");
}
// A board of red LEDs is read by its red light alone. A white reflection takes most of a lit segment's red light
// and adds to what the camera sees, so there a cell has two strengths, by its red light and in the camera's.
// A leading digit is blank only when both put it under half of the next numeral. When they disagree a reflection
// lies across one of the two digits, and the digit is unknown.
void RedLight() {
  const std::string head = R"({"schema":"hstream-scoreboard-layout-v1","name":"red","illumination":"red",)";
  const auto score = [&](int ones) {
    return head + R"("size":[64,54],"fields":{"home_score":{"number":{"digits":[[4,5,24,44],[)" + std::to_string(ones) +
        ",5,24,44]]}}}}";
  };
  const cv::Scalar led(30, 40, 240);
  // The numerals drawn so far, in red light of this colour.
  const auto red = [](cv::Mat& board, const cv::Scalar& colour) {
    cv::Mat strokes;
    cv::inRange(board, cv::Scalar(25, 150, 245), cv::Scalar(25, 150, 245), strokes);
    board.setTo(colour, strokes);
  };
  // The rink glass reflects white light across this part of the board.
  const auto reflect = [](cv::Mat& board, const cv::Rect& part) {
    cv::Mat lit = board(part);
    cv::max(lit, cv::Scalar::all(215), lit);
  };
  // The score is 18.
  const auto eighteen = [&] {
    cv::Mat board(54, 64, CV_8UC3, cv::Scalar::all(0));
    Numeral(board, 4, 5, 1);
    Numeral(board, 34, 5, 8);
    red(board, led);
    return board;
  };
  auto read = Classify(score(34), eighteen());
  // The tens cell and the ones cell, in every layout here.
  const auto digits = read.layout.fields.at("home_score").front().digits;
  const int tens = digits[0], ones = digits[1];
  Check(read.Field("home_score") == "18", "A clear red score read " + read.Field("home_score"));
  // The reflection lies across the 8. In the camera's light the clear 1 is under half of the 8, and by its red
  // light it is the brighter of the two: it is not known to be unlit, and the score is not 8.
  cv::Mat board = eighteen();
  reflect(board, cv::Rect(31, 0, 33, 54));
  read = Classify(score(34), board);
  Check(read.codes[tens] == 1 && read.codes[ones] == 8, "Lost a red numeral beside a white reflection");
  Check(
      read.Strength(tens) > read.Strength(ones) && 2 * read.Seen(tens) < read.Seen(ones),
      "A clear cell beside a white reflection is not bright by its red light and dim in the camera's");
  Check(
      read.Field("home_score") == "unknown", "A lit digit beside a white reflection read " + read.Field("home_score"));
  // The reflection lies across the 1. By its red light the 1 is under half of the 8, and in the camera's light it
  // is the brighter of the two: the score is not 8 here either.
  board = eighteen();
  reflect(board, cv::Rect(0, 0, 31, 54));
  read = Classify(score(34), board);
  Check(read.codes[tens] == 1 && read.codes[ones] == 8, "Lost a red numeral under a white reflection");
  Check(
      2 * read.Strength(tens) < read.Strength(ones) && read.Seen(tens) > read.Seen(ones),
      "A lit cell under a white reflection is not dim by its red light and bright in the camera's");
  Check(read.Field("home_score") == "unknown", "A lit digit under a white reflection read " + read.Field("home_score"));
  // The reflection lies across both digits: each is as bright as the other in either light.
  board = eighteen();
  reflect(board, cv::Rect(0, 0, 64, 54));
  read = Classify(score(34), board);
  Check(read.Field("home_score") == "18", "A score under a white reflection read " + read.Field("home_score"));
  // The score is 8. Its unlit tens digit shows a faint red 1, a ninth as bright: it is blank, as on any board.
  cv::Mat faint(54, 64, CV_8UC3, cv::Scalar::all(0));
  Numeral(faint, 4, 5, 1);
  red(faint, cv::Scalar(10, 13, 80));
  Numeral(faint, 34, 5, 8);
  red(faint, led);
  read = Classify(score(34), faint);
  Check(read.codes[tens] == 1, "Expected the faint numeral to read by itself");
  Check(read.Field("home_score") == "8", "A faint red numeral beside a lit digit read " + read.Field("home_score"));
  // White light just right of that cell and just under it is no part of its brightness: only a sample taken
  // right of the cell's centre or under it sees it.
  reflect(faint, cv::Rect(28, 0, 2, 54));
  reflect(faint, cv::Rect(0, 49, 28, 2));
  Check(Classify(score(34), faint).Field("home_score") == "8", "Measured a red cell's brightness off its centre");
  // The 8 stands directly right of the tens cell, and red light in that cell rises toward it: glow, which
  // reads as a 1 and is blank. A white reflection in the cell is none of that light.
  cv::Mat glow(54, 64, CV_8UC3, cv::Scalar::all(0));
  Numeral(glow, 29, 5, 8);
  red(glow, led);
  glow(cv::Rect(21, 10, 6, 36)).setTo(cv::Scalar(30, 40, 120));
  reflect(glow, cv::Rect(16, 0, 5, 54));
  read = Classify(score(29), glow);
  Check(read.codes[tens] == hm::scoreboard::kBlank, "Glow on a red board was not judged by its red light");
  Check(read.Field("home_score") == "8", "Glow under a white reflection read " + read.Field("home_score"));
  // A red board that its game clock's lamp places: a score, and a clock of which only the lamp shows.
  const auto placing = head +
      R"("size":[140,60],"clock_registration_radius":12,"fields":{"game_clock":{"s.t":{"digits":)"
      R"([[84,5,24,44],[112,5,24,44]],"dots":[[110,52,5,5]]}},"home_score":{"number":{"digits":)"
      R"([[4,5,24,44],[34,5,24,44]]}}}})";
  // The lamp and an 8 in the ones cell, this far right of their cells.
  const auto moved = [&](int dx) {
    cv::Mat image(60, 140, CV_8UC3, cv::Scalar::all(0));
    Numeral(image, 34 + dx, 5, 8);
    red(image, led);
    image(cv::Rect(110 + dx, 52, 5, 5)).setTo(led);
    return image;
  };
  // The board is 8 pixels right, with the faint 1 in its tens cell. A reflection lies where the layout has that
  // cell and not where it is read: both strengths are measured where the cells are read.
  cv::Mat right = moved(8);
  Numeral(right, 12, 5, 1);
  red(right, cv::Scalar(10, 13, 80));
  reflect(right, cv::Rect(4, 0, 7, 60));
  read = Classify(placing, right);
  Placed(read, {8, 0}, true, "A red board 8 pixels right");
  Check(read.Field("home_score") == "8", "Measured a red cell's brightness where it is not read");
  // The board 4 pixels left puts the dark tens cell at the left edge. One pixel more and the cell has left the
  // board: it is unknown then, not blank.
  read = Classify(placing, moved(-4));
  Placed(read, {-4, 0}, true, "A red board 4 pixels left");
  Check(read.Field("home_score") == "8", "Lost a red score whose tens cell is at the edge");
  read = Classify(placing, moved(-5));
  Placed(read, {-5, 0}, true, "A red board 5 pixels left");
  Check(read.Field("home_score") == "unknown", "Took a red cell that left the board for a blank digit");
  const int left = read.layout.fields.at("home_score").front().digits[0];
  Check(
      read.Strength(left) == hm::scoreboard::kOffBoard && read.Seen(left) == hm::scoreboard::kOffBoard,
      "A red cell that left the board has not the highest strength in both lights");
  // A clock that shows minutes and seconds or tenths. Its separators are read by their red light too.
  const auto clock = head +
      R"("size":[140,54],"fields":{"game_clock":{)"
      R"("mm:ss":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44],[108,5,24,44]],"dots":[[68,16,4,4],[68,36,4,4]]},)"
      R"("ss.t":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44]],"dots":[[68,36,4,4]],"dark_dots":[[68,16,4,4]],)"
      R"("blank_digits":[[108,5,24,44]]}}}})";
  const auto shows = [&](const std::string& text) {
    cv::Mat image(54, 140, CV_8UC3, cv::Scalar::all(0));
    const int cells[] = {8, 38, 78, 108};
    int cell = 0;
    for (const char c : text) {
      if (c == ':')
        image(cv::Rect(68, 16, 4, 4)).setTo(led);
      if (c == ':' || c == '.')
        image(cv::Rect(68, 36, 4, 4)).setTo(led);
      else
        Numeral(image, cells[cell++], 5, c - '0');
    }
    red(image, led);
    return image;
  };
  // A reflection across a lit colon and what is around it: both lamps are still lit. A separator has no
  // strength in either light.
  cv::Mat colon = shows("12:34");
  reflect(colon, cv::Rect(64, 0, 12, 54));
  read = Classify(clock, colon);
  Check(read.Field("game_clock") == "12:34", "Lost a lit red separator under a white reflection");
  for (size_t cell = 0; cell < read.layout.cells.size(); ++cell)
    Check(
        !read.layout.cells[cell].dot || (read.Strength(cell) == 0 && read.Seen(cell) == 0),
        "A separator on a red board has a strength");
  // A reflection across the second digit of the clock: its first digit is not known to be unlit, and the clock
  // is not 2:34.
  cv::Mat second = shows("12:34");
  reflect(second, cv::Rect(35, 0, 29, 54));
  read = Classify(clock, second);
  Check(
      read.Field("game_clock") == "unknown",
      "A clock whose second digit is under a white reflection read " + read.Field("game_clock"));
  // A reflection across the upper lamp while the clock shows tenths: that lamp is still dark.
  cv::Mat tenths = shows("45.3");
  reflect(tenths, cv::Rect(64, 0, 12, 30));
  Check(Classify(clock, tenths).Field("game_clock") == "45.3", "White light lit a dark red separator");
}
// A cell's strength is the brightness of its strongest segment, whichever of the seven that is, in the light the
// cell is read by and in the camera's.
void Segments() {
  // One cell of 32 x 48, which is read as it is, and each segment's part of it as left, top, right and bottom.
  const std::string head = R"({"schema":"hstream-scoreboard-layout-v1","name":"segments",)";
  const std::string cell = R"("size":[40,56],"fields":{"home_score":{"number":{"digits":[[4,4,32,48]]}}}})";
  const int segments[7][4] = {
      {10, 0, 22, 10},
      {19, 11, 32, 18},
      {19, 30, 32, 38},
      {10, 38, 22, 48},
      {0, 30, 13, 38},
      {0, 11, 13, 18},
      {10, 18, 22, 30}};
  for (int i = 0; i < 7; ++i) {
    const auto& part = segments[i];
    const cv::Rect lit(4 + part[0], 4 + part[1], part[2] - part[0], part[3] - part[1]);
    const auto what = " of segment " + std::to_string(i) + " alone";
    // Gray of 200 is 157 bright, in the one light a board that is not red has.
    cv::Mat gray(56, 40, CV_8UC3, cv::Scalar::all(0));
    gray(lit).setTo(cv::Scalar::all(200));
    auto read = Classify(head + cell, gray);
    Check(
        read.Strength(0) == 157 && read.Seen(0) == 157,
        "Strengths " + std::to_string(read.Strength(0)) + " and " + std::to_string(read.Seen(0)) + what);
    // A red LED is 226 bright by its red light and 79 in the camera's.
    cv::Mat red(56, 40, CV_8UC3, cv::Scalar::all(0));
    red(lit).setTo(cv::Scalar(30, 40, 240));
    read = Classify(head + R"("illumination":"red",)" + cell, red);
    Check(
        read.Strength(0) == 226 && read.Seen(0) == 79,
        "Red strengths " + std::to_string(read.Strength(0)) + " and " + std::to_string(read.Seen(0)) + what);
  }
}
// A dim leading digit is blank, and a field with a colon of its own follows it.
void Rows() {
  // The game clock, two scores, a penalty row that is drawn off its boxes, and
  // one near the bottom edge. Two tenths formats end in a lamp of one pixel:
  // they read only at the exact offset, the game clock's and the lower row's.
  const std::string layout =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"rows","size":[240,176],"clock_registration_radius":12,)"
      R"("fields":{"game_clock":{"mm:ss":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44],[108,5,24,44]],)"
      R"("dots":[[68,16,4,4],[68,36,4,4]]}},"home_score":{"number":{"digits":[[150,5,24,44],[180,5,24,44]]}},)"
      R"("away_score":{"number":{"digits":[[140,62,32,48],[176,62,32,48]]}},)"
      R"("away_penalty_2_clock":{"s.t":{"digits":[[78,5,24,44],[108,5,24,44]],"dots":[[104,52,1,1]]}},)"
      R"("home_penalty_1_clock":{"m:ss":{"digits":[[8,66,24,44],[48,66,24,44],[78,66,24,44]],)"
      R"("dots":[[36,78,4,4],[36,98,4,4]]}},"away_penalty_1_clock":{"m:ss":{"digits":[[130,128,24,44],)"
      R"([170,128,24,44],[200,128,24,44]],"dots":[[158,140,4,4],[158,166,4,4]]},)"
      R"("s.t":{"digits":[[170,128,24,44],[200,128,24,44]],"dots":[[196,174,1,1]]}}}})";
  Fixture test(layout);
  cv::Mat board(176, 240, CV_8UC3, cv::Scalar::all(10));
  const auto fill = [](cv::Mat& image, int x, int y, int w, int h, const cv::Scalar& color) {
    image(cv::Rect(x, y, w, h)).setTo(color);
  };
  const auto gray = [](int level) { return cv::Scalar::all(level); };
  for (int i = 0; i < 4; ++i)
    Numeral(board, 8 + 30 * i + 10 * (i / 2), 5, i + 1);
  fill(board, 68, 16, 4, 4, gray(230));
  fill(board, 68, 36, 4, 4, gray(230));
  fill(board, 104, 52, 1, 1, gray(235));
  // The score is 7. A post stands in front of its unlit tens digit, and the 7
  // glows into it. The light under the cell is no part of its brightness: only
  // the samples taken lower than the cell's centre see it.
  Numeral(board, 180, 5, 7);
  fill(board, 152, 0, 4, 58, gray(75));
  fill(board, 171, 9, 3, 37, gray(60));
  fill(board, 158, 49, 13, 3, gray(230));
  // The upper row is 5 pixels right of its boxes and 3 below them.
  for (int i = 0; i < 3; ++i)
    Numeral(board, 13 + 30 * i + 10 * (i > 0), 69, i + 1);
  fill(board, 41, 81, 4, 4, gray(230));
  fill(board, 41, 101, 4, 4, gray(230));
  // The lower row's colon is dark. What shows of its lamps, 4 pixels off, is too dim to follow.
  Numeral(board, 170, 128, 2);
  Numeral(board, 200, 128, 3);
  fill(board, 162, 140, 4, 4, gray(50));
  fill(board, 162, 166, 4, 4, gray(50));
  fill(board, 196, 174, 1, 1, gray(235));
  auto quad = Corners(board);
  uint64_t time = 0;
  const auto read_with = [&](Fixture& reader, const cv::Mat& image) {
    reader.Set(image);
    reader.Still(quad, time += 100000000);
    std::map<std::string, std::string> fields;
    for (const auto& [name, value] : reader.reader->latest()->fields)
      fields[name] = value.value_or("unknown");
    return fields;
  };
  const auto read = [&](const cv::Mat& image) { return read_with(test, image); };
  const auto expect = [&](const cv::Mat& image, const char* score, const std::string& what) {
    const auto fields = read(image);
    Check(fields.at("game_clock") == "12:34", what + ": lost the game clock");
    Check(fields.at("away_penalty_2_clock") == "3.4", what + ": the game clock's offset is not exact");
    Check(fields.at("home_score") == score, what + ": wrong score " + fields.at("home_score"));
    Check(fields.at("home_penalty_1_clock") == "1:23", what + ": a row did not follow its colon");
    Check(fields.at("away_penalty_1_clock") == "2.3", what + ": a row without a colon left the game clock's offset");
  };
  const auto moved = [](const cv::Mat& image, int dx) {
    cv::Mat result;
    const cv::Mat translation = (cv::Mat_<double>(2, 3) << 1, 0, dx, 0, 1, 0);
    cv::warpAffine(image, result, translation, image.size());
    return result;
  };
  expect(board, "7", "Board at its cells");
  // The whole board 6 pixels right: the upper row is then 11 from its boxes,
  // farther than a row looks for its colon, and 5 from the game clock's offset.
  expect(moved(board, 6), "7", "Board 6 pixels right");
  // The first clock digit is dark. A board 9 pixels left puts its cell at the
  // left edge. One pixel more and the cell has left the board: it is unknown
  // then, not blank, and so is the clock.
  cv::Mat dark = board.clone();
  fill(dark, 8, 5, 24, 44, gray(10));
  Check(read(moved(dark, -9)).at("game_clock") == "2:34", "Lost a clock whose first cell is at the edge");
  const auto left = read(moved(dark, -10));
  Check(left.at("game_clock") == "unknown", "Took a cell that left the board for a blank digit");
  Check(left.at("home_score") == "7", "A clock digit off the board lost the score");
  // A lit tens digit is as bright as the 7 and stays.
  cv::Mat seventeen = board.clone();
  Numeral(seventeen, 150, 5, 1);
  expect(seventeen, "17", "Lit tens digit");
  // Haze over both score cells. The post is 0.65 of the 7 as the camera sees
  // them and under half of it once the haze is taken off: it is not blank.
  // A post under half of the 7 as the camera sees them is.
  for (const auto& [post, score] : {std::pair{134, "unknown"}, std::pair{113, "7"}}) {
    cv::Mat hazy = board.clone();
    fill(hazy, 146, 0, 62, 58, gray(101));
    fill(hazy, 152, 0, 4, 58, gray(post));
    Numeral(hazy, 180, 5, 7);
    Check(read(hazy).at("home_score") == score, "Compared a post in haze with the 7 after the haze was taken off");
  }
  // Cells of 32 x 48 are read as they are. A 7 of brightness 77.2 beside one
  // bar of 38.7, which is 39 and not under half of 77, and beside one of 38.4.
  for (const auto& [bar, score] : {std::pair{100, "unknown"}, std::pair{99, "7"}}) {
    cv::Mat exact = board.clone();
    fill(exact, 148, 64, 16, 6, cv::Scalar(99, 99, bar));
    for (const auto& block : {cv::Rect(184, 64, 16, 6), cv::Rect(199, 71, 6, 12), cv::Rect(199, 89, 6, 14)})
      exact(block).setTo(cv::Scalar(140, 140, 141));
    Check(read(exact).at("away_score") == score, "A cell's strength is not its brightness to the nearest whole number");
  }
  // The lower row's colon is 8 pixels below its boxes, and its lower lamp
  // past the bottom edge: only the last row shows its light. No translation
  // that keeps the lamp's cell on the board finds it.
  cv::Mat clipped = board.clone();
  fill(clipped, 162, 140, 4, 30, gray(10));
  fill(clipped, 158, 148, 4, 4, gray(230));
  fill(clipped, 158, 175, 4, 1, gray(230));
  expect(clipped, "7", "Lamp past the bottom edge");
  // The lower row alone with its numerals and its lamp of one pixel drawn at
  // `at`, and colons of 5 x 5 lamps centred this far from where its cells are
  // sampled: it reads 1.7 only where the row's offset is exactly `at`.
  const auto lower = [&](std::initializer_list<cv::Point> colons, cv::Point at, const cv::Scalar& pin) {
    cv::Mat image = board.clone();
    fill(image, 122, 114, 118, 62, gray(10));
    for (const auto& colon : colons)
      for (const int y : {141, 167})
        fill(image, 157 + colon.x, y - 2 + colon.y, 5, 5, gray(230));
    Numeral(image, 170 + at.x, 128 + at.y, 1);
    Numeral(image, 200 + at.x, 128 + at.y, 7);
    fill(image, 196 + at.x, 174 + at.y, 1, 1, pin);
    return image;
  };
  const auto follows = [&](std::initializer_list<cv::Point> colons, cv::Point at, const char* message) {
    Check(read(lower(colons, at, gray(235))).at("away_penalty_1_clock") == "1.7", message);
  };
  // A row looks 8 pixels around the game clock's offset for its colon and no farther.
  follows({{8, -8}}, {8, -8}, "A colon 8 pixels right and up was not followed");
  follows({{-8, -8}}, {-8, -8}, "A colon 8 pixels left and up was not followed");
  // Lamps of 5 x 5 that are 12 pixels away reach one pixel into their cells there, which is not a colon.
  follows({{-12, 0}}, {0, 0}, "Followed a colon 12 pixels away");
  follows({{-13, 0}}, {0, 0}, "Followed a colon 13 pixels away");
  // Of two colons as bright, the nearer. At the same distance, the upper, then the left.
  follows({{-7, 0}, {6, 0}}, {6, 0}, "Followed the farther of two colons");
  follows({{-4, 3}, {4, -3}}, {4, -3}, "Of two colons as near, followed the lower");
  follows({{4, 0}, {-4, 0}}, {-4, 0}, "Of two colons as near in one row, followed the right");
  // A red board keeps only red light for its digits. The colon is found
  // before that, like the game clock's: white lamps move the row.
  auto red_layout = layout;
  red_layout.insert(1, R"("illumination":"red",)");
  Fixture red(red_layout);
  const auto white_colon = read_with(red, lower({{5, -3}}, {5, -3}, cv::Scalar(0, 0, 240)));
  Check(white_colon.at("away_penalty_1_clock") == "1.7", "A red board lost a row's colon");
  // A game clock with no lamp to register on, only an implicit decimal: a row
  // looks for its colon 8 pixels around its saved cells, and the score stays in place.
  const std::string colon = R"("mm:ss":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44],[108,5,24,44]],)"
                            R"("dots":[[68,16,4,4],[68,36,4,4]]})";
  auto unregistered = layout;
  Check(unregistered.find(colon) != std::string::npos, "Lost the game clock of the test layout");
  unregistered.replace(
      unregistered.find(colon),
      colon.size(),
      R"("ss.t":{"implicit_decimal":true,"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44]],)"
      R"("dark_dots":[[68,16,4,4],[68,36,4,4]],"blank_digits":[[108,5,24,44]]})");
  Fixture still(unregistered);
  const auto found = read_with(still, lower({{-8, -8}}, {-8, -8}, gray(235)));
  Check(found.at("away_penalty_1_clock") == "1.7", "A row lost its colon without a game clock lamp");
  Check(found.at("home_score") == "7", "A score moved without a game clock lamp");
}
void Synthetic() {
  const std::string layout =
      R"({"schema":"hstream-scoreboard-layout-v1","name":"test","size":[110,58],"fields":{"home_score":{"number":{"digits":[[5,5,24,44]]}},"game_clock":{"s.t":{"digits":[[44,5,24,44],[80,5,24,44]],"dots":[[72,39,4,4]]}}}})";
  cv::Mat board(58, 110, CV_8UC3, cv::Scalar::all(10));
  auto draw = [&](int x, int value) { Numeral(board, x, 5, value); };
  Fixture test(layout);
  draw(44, 8);
  draw(80, 0);
  board(cv::Rect(72, 39, 4, 4)).setTo(cv::Scalar::all(230));
  auto quad = Corners(board);
  for (int i = 0; i < 10; ++i) {
    board(cv::Rect(0, 0, 34, 58)).setTo(cv::Scalar::all(10));
    draw(5, i);
    test.Set(board);
    test.Still(quad, i * 100000000ULL);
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
  registered.Still(quad, 100000000);
  Check(registered.reader->latest()->fields.at("home_score") == "9", "Missing anchor lost the nominal score");
  cv::Mat competing = no_clock.clone();
  competing(cv::Rect(63, 39, 4, 4)).setTo(cv::Scalar::all(230));
  competing(cv::Rect(81, 39, 4, 4)).setTo(cv::Scalar::all(230));
  registered.Set(competing);
  registered.Still(quad, 200000000);
  Check(registered.reader->latest()->fields.at("home_score") == "9", "Ambiguous lamps displaced an independent score");
  auto guarded_layout = registered_layout;
  guarded_layout.insert(guarded_layout.find(R"("dots")"), R"("blank_digits":[[104,3,6,40]],)");
  Fixture guarded(guarded_layout);
  cv::Mat partial = no_clock.clone();
  partial(cv::Rect(83, 39, 4, 4)).setTo(cv::Scalar::all(230));
  guarded.Set(partial);
  guarded.Observe(quad, 0);
  Check(guarded.reader->latest()->fields.at("home_score") == "9", "Clipped spare digit supported a displaced lamp");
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
  red.Still(quad, 100000000);
  Check(!red.reader->latest()->fields.at("game_clock"), "Lit colon allowed an implicit decimal");
  board.setTo(cv::Scalar::all(0));
  test.Set(board);
  test.Observe(quad, 950000000);
  Check(test.reader->latest()->time_ns == 900000000, "Published before the next due time");
  test.Observe(quad, 930000000);
  Check(
      !test.reader->latest()->fields.at("home_score") && !test.reader->latest()->fields.at("game_clock"),
      "Stale reading after backwards seek");
  test.reader->Reset();
  Check(!test.reader->latest(), "Stale reading after reset");
  draw(5, 4);
  cv::Mat reversed;
  cv::flip(board, reversed, 1);
  test.Set(reversed);
  test.Observe(quad, 0, {true, false});
  Check(test.reader->latest()->fields.at("home_score") == "4", "Mirrored selection changed score");
}
// What the reader writes to standard output while this lives.
class Captured {
 public:
  Captured() : file_(std::tmpfile()), saved_(dup(STDOUT_FILENO)) {
    Check(file_ && saved_ >= 0, "Cannot capture standard output");
    std::fflush(stdout);
    Check(dup2(fileno(file_), STDOUT_FILENO) >= 0, "Cannot capture standard output");
  }
  ~Captured() {
    Restore();
    std::fclose(file_);
  }
  // The reading records written so far, without their name. Ends the capture.
  std::vector<std::string> Readings() {
    Restore();
    std::rewind(file_);
    const std::string name = "HSTREAM_SCOREBOARD_READING ";
    std::vector<std::string> readings;
    std::string line;
    for (int c; (c = std::fgetc(file_)) != EOF;) {
      if (c != '\n') {
        line += static_cast<char>(c);
        continue;
      }
      if (line.rfind(name, 0) == 0)
        readings.push_back(line.substr(name.size()));
      line.clear();
    }
    return readings;
  }

 private:
  void Restore() {
    if (saved_ < 0)
      return;
    std::fflush(stdout);
    dup2(saved_, STDOUT_FILENO);
    close(saved_);
    saved_ = -1;
  }
  FILE* file_;
  int saved_;
};
// A game clock that shows minutes and seconds or tenths, and a score.
const char kTicks[] =
    R"({"schema":"hstream-scoreboard-layout-v1","name":"ticks","size":[220,58],"fields":{"game_clock":{)"
    R"("mm:ss":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44],[108,5,24,44]],"dots":[[68,16,4,4],[68,36,4,4]]},)"
    R"("ss.t":{"digits":[[8,5,24,44],[38,5,24,44],[78,5,24,44]],"dots":[[68,36,4,4]],"dark_dots":[[68,16,4,4]],)"
    R"("blank_digits":[[108,5,24,44]]}},"home_score":{"number":{"digits":[[150,5,24,44],[180,5,24,44]]}}}})";
// A board of that layout. A digit that changes shows its old strokes with its new ones for a few frames:
// `clock_ghost` and `score_ghost` are drawn over the last digit of the clock and over the score.
cv::Mat TickBoard(const std::string& clock, int score, int clock_ghost = -1, int score_ghost = -1) {
  cv::Mat board(58, 220, CV_8UC3, cv::Scalar::all(10));
  const int cells[] = {8, 38, 78, 108};
  int cell = 0;
  for (const char c : clock) {
    if (c == ':')
      board(cv::Rect(68, 16, 4, 4)).setTo(cv::Scalar::all(230));
    if (c == ':' || c == '.')
      board(cv::Rect(68, 36, 4, 4)).setTo(cv::Scalar::all(230));
    else
      Numeral(board, cells[cell++], 5, c - '0');
  }
  if (clock_ghost >= 0)
    Numeral(board, cells[cell - 1], 5, clock_ghost);
  Numeral(board, 180, 5, score);
  if (score_ghost >= 0)
    Numeral(board, 180, 5, score_ghost);
  return board;
}
// The time of a frame of a recording at 60 frames a second.
uint64_t FrameTime(int frame) {
  return frame * 1000000000ULL / 60;
}
std::string Published(const Fixture& test, const char* field) {
  return test.reader->latest()->fields.at(field).value_or("unknown");
}
// A layout names the segments of a digit that never light. The kernel leaves them out of everything it measures
// of the cell, so numerals that the working segments show alike read as one class: the code is the lowest of
// them, and the decode gives a text for each.
void DeadSegments() {
  using hm::scoreboard::kBlank;
  using hm::scoreboard::kUnreadable;
  const auto mask = [](const std::string& letters) {
    int dead = 0;
    for (const char letter : letters)
      dead |= 1 << (letter - 'a');
    return dead;
  };
  // The numerals a digit with these dead segments shows like this one, lowest first, from the strokes drawn.
  const auto shown_alike = [](int value, int dead) {
    std::string numerals;
    for (int other = 0; other < 10; ++other)
      if (((kStrokes[other] ^ kStrokes[value]) & ~dead) == 0)
        numerals += char('0' + other);
    return numerals;
  };
  // A penalty clock in minutes and seconds whose three digits have these dead segments.
  const auto row = [](const std::string& minutes, const std::string& tens, const std::string& ones) {
    return R"({"schema":"hstream-scoreboard-layout-v1","name":"dead","size":[112,54],"fields":{)"
           R"("home_penalty_1_clock":{"m:ss":{"digits":[[8,5,24,44],[48,5,24,44],[78,5,24,44]],)"
           R"("dots":[[36,16,4,4],[36,36,4,4]],"dead_segments":[")" +
        minutes + R"(",")" + tens + R"(",")" + ones + R"("]}}}})";
  };
  // The row showing these three numerals on digits with these dead segments.
  const auto board = [](const std::array<int, 3>& values, const std::array<int, 3>& dead) {
    cv::Mat image(54, 112, CV_8UC3, cv::Scalar::all(10));
    const int cells[] = {8, 48, 78};
    for (int i = 0; i < 3; ++i)
      Numeral(image, cells[i], 5, values[i], dead[i]);
    for (const int y : {16, 36})
      image(cv::Rect(36, y, 4, 4)).setTo(cv::Scalar::all(230));
    return image;
  };
  // Every text the row can be showing: one numeral of each digit's class, less seconds of 60 and more.
  const auto texts = [&](const std::array<int, 3>& values, const std::array<int, 3>& dead) {
    std::vector<std::string> result;
    for (const char m : shown_alike(values[0], dead[0]))
      for (const char t : shown_alike(values[1], dead[1]))
        for (const char o : shown_alike(values[2], dead[2]))
          if (t < '6')
            result.push_back(std::string{m, ':', t, o});
    return result;
  };
  // What the decode makes of the read: the field's value, or its alternatives.
  const auto read_texts = [](const KernelRead& read) {
    const auto observation = read.layout.Decode(0, read.codes, read.strengths);
    const auto& value = observation.fields.at("home_penalty_1_clock");
    if (value)
      return std::vector<std::string>{*value};
    const auto found = observation.alternatives.find("home_penalty_1_clock");
    return found == observation.alternatives.end() ? std::vector<std::string>{} : found->second;
  };
  const auto joined = [](const std::vector<std::string>& values) {
    std::string result;
    for (const auto& value : values)
      result += (result.empty() ? "" : " ") + value;
    return result.empty() ? std::string("nothing") : result;
  };
  // The Dublin Iceland home penalty clock: the minutes have no upper left stroke, the tens of the seconds no
  // middle bar, the ones no top bar. Every numeral in each position, beside 2, 4 and 5, which no other numeral
  // shows like there. Then other sets: one segment, two, and all but b, c and f.
  struct Set {
    std::array<std::string, 3> dead;
  };
  for (const Set& set :
       {Set{{"f", "g", "a"}}, Set{{"b", "e", "c"}}, Set{{"d", "ag", "ef"}}, Set{{"adeg", "g", "adeg"}}}) {
    const std::array<int, 3> dead{mask(set.dead[0]), mask(set.dead[1]), mask(set.dead[2])};
    const auto layout = row(set.dead[0], set.dead[1], set.dead[2]);
    for (int position = 0; position < 3; ++position)
      for (int value = 0; value < 10; ++value) {
        std::array<int, 3> values{2, 4, 5};
        values[position] = value;
        const auto read = Classify(layout, board(values, dead));
        const auto& digits = read.layout.fields.at("home_penalty_1_clock").front().digits;
        const auto what = " for " + std::to_string(value) + " in position " + std::to_string(position) +
            " with dead segments " + set.dead[0] + ", " + set.dead[1] + ", " + set.dead[2];
        // The code of each cell is the lowest numeral of its class.
        for (int i = 0; i < 3; ++i) {
          const int lowest = shown_alike(values[i], dead[i]).front() - '0';
          Check(
              read.codes[digits[i]] == lowest,
              "Code " + std::to_string(read.codes[digits[i]]) + " in position " + std::to_string(i) + what);
        }
        const auto expected = texts(values, dead);
        // More than eight texts, or none that the format allows, are no read.
        const auto allowed =
            expected.size() > hm::scoreboard::kMaximumAlternatives ? std::vector<std::string>{} : expected;
        Check(read_texts(read) == allowed, "Read " + joined(read_texts(read)) + ", expected " + joined(allowed) + what);
      }
  }
  const auto dublin = row("f", "g", "a");
  const std::array<int, 3> missing{mask("f"), mask("g"), mask("a")};
  // The same boards read without the dead segments named: a 0 without its upper left stroke is no numeral.
  const auto plain = row("", "", "");
  Check(
      read_texts(Classify(plain, board({0, 1, 6}, missing))).empty(),
      "Read 0:16 with a stroke missing from each digit");
  Check(read_texts(Classify(dublin, board({0, 1, 6}, missing))) == std::vector<std::string>{"0:16"}, "Lost 0:16");
  // And a 7 without its top bar is a 1 for a reader that does not know: 1:17 reads 1:11.
  Check(read_texts(Classify(plain, board({1, 1, 7}, missing))) == std::vector<std::string>{"1:11"}, "Expected 1:11");
  Check(
      read_texts(Classify(dublin, board({1, 1, 7}, missing))) == (std::vector<std::string>{"1:11", "1:17"}),
      "Lost the alternatives of 1:17");
  // A dead segment takes no part, lit or not: with its dead strokes drawn too, each digit reads as before.
  for (const auto& values : {std::array<int, 3>{0, 2, 6}, std::array<int, 3>{4, 5, 8}, std::array<int, 3>{9, 3, 7}})
    Check(
        read_texts(Classify(dublin, board(values, {0, 0, 0}))) == texts(values, missing),
        "A dead segment that is lit changed the read of " + joined(texts(values, missing)));
  // Nor does a dead segment that is the brightest thing in its cell: each digit at half its light, with its dead
  // stroke at full light. The working strokes are weighed against the strongest of them.
  for (const auto& values : {std::array<int, 3>{0, 2, 6}, std::array<int, 3>{4, 5, 8}, std::array<int, 3>{9, 3, 7}}) {
    cv::Mat image = board(values, missing) / 2;
    const int cells[] = {8, 48, 78};
    for (int i = 0; i < 3; ++i)
      Numeral(image, cells[i], 5, 8, 127 & ~missing[i]);
    for (const int y : {16, 36})
      image(cv::Rect(36, y, 4, 4)).setTo(cv::Scalar::all(230));
    Check(
        read_texts(Classify(dublin, image)) == texts(values, missing),
        "A dead segment brighter than the working ones changed the read of " + joined(texts(values, missing)));
  }
  // Where one colour fills the gaps of a digit, its strokes are read a second time by the colours that still
  // tell them from the gaps. That read leaves the dead segments out as well: white digits on saturated red.
  for (const auto& values : {std::array<int, 3>{0, 2, 6}, std::array<int, 3>{4, 5, 8}, std::array<int, 3>{9, 3, 7}}) {
    cv::Mat image = board(values, missing), strokes, lamps;
    cv::inRange(image, cv::Scalar(25, 150, 245), cv::Scalar(25, 150, 245), strokes);
    cv::inRange(image, cv::Scalar::all(230), cv::Scalar::all(230), lamps);
    image.setTo(cv::Scalar(60, 60, 240));
    image.setTo(cv::Scalar::all(255), strokes | lamps);
    Check(
        read_texts(Classify(dublin, image)) == texts(values, missing),
        "White digits on saturated red read " + joined(read_texts(Classify(dublin, image))) + ", expected " +
            joined(texts(values, missing)));
  }
  // A whole digit beside them is read by all seven: an 8 without its top bar is no numeral there.
  Check(
      read_texts(Classify(row("", "", "a"), board({8, 4, 5}, {mask("a"), 0, 0}))).empty(),
      "A digit with no dead segment read with a stroke missing");
  // Not in the peak either. The middle bar alone, on a digit where it is dead, is no stroke of the digit: the
  // cell is not a numeral, and its strength is that of its working segments, which are dark.
  {
    cv::Mat image(54, 112, CV_8UC3, cv::Scalar::all(10));
    cv::line(image, {52, 27}, {67, 27}, cv::Scalar(25, 150, 245), 3);
    const auto read = Classify(dublin, image);
    const int tens = read.layout.fields.at("home_penalty_1_clock").front().digits[1];
    Check(read.codes[tens] < 0, "A lit dead segment alone read as a numeral");
    Check(read.Strength(tens) < 14 && read.Seen(tens) < 14, "A dead segment counts in its cell's strength");
    const auto whole = Classify(plain, image);
    Check(whole.Strength(tens) > 100, "Expected the middle bar to be the strength of a whole digit");
  }
  // On a board of red LEDs the strength in the camera's light leaves the dead segments out too.
  {
    auto red = dublin;
    red.insert(1, R"("illumination":"red",)");
    cv::Mat image(54, 112, CV_8UC3, cv::Scalar::all(0));
    cv::line(image, {52, 27}, {67, 27}, cv::Scalar(30, 40, 240), 3);
    const auto read = Classify(red, image);
    const int tens = read.layout.fields.at("home_penalty_1_clock").front().digits[1];
    Check(read.Strength(tens) < 14 && read.Seen(tens) < 14, "A dead segment counts in a red cell's strength");
  }
  // A neighbour's glow lights the two right strokes, which read as a 1. The class that holds 1 shows those
  // strokes and no other, so the glow is blank for it too: the tens of a score with no top bar, which shows 1 and
  // 7 alike, beside an 8 that stands directly right of it. With only b, c and g working, 0 shows like 1 as well,
  // and the class is named by its 0.
  const auto score = [](const std::string& dead, int ones) {
    return R"({"schema":"hstream-scoreboard-layout-v1","name":"glow","size":[64,54],"fields":{"home_score":)"
           R"({"number":{"digits":[[4,5,24,44],[)" +
        std::to_string(ones) + R"(,5,24,44]],"dead_segments":[")" + dead + R"(",""]}}}})";
  };
  const auto home = [](const KernelRead& read) {
    const auto observation = read.layout.Decode(0, read.codes, read.strengths);
    const auto& value = observation.fields.at("home_score");
    if (value)
      return std::vector<std::string>{*value};
    const auto found = observation.alternatives.find("home_score");
    return found == observation.alternatives.end() ? std::vector<std::string>{} : found->second;
  };
  cv::Mat glow(54, 64, CV_8UC3, cv::Scalar::all(0));
  Numeral(glow, 29, 5, 8);
  glow(cv::Rect(21, 10, 6, 36)).setTo(cv::Scalar(12, 75, 122));
  for (const char* dead : {"", "a", "adef"}) {
    const auto read = Classify(score(dead, 29), glow);
    const int tens = read.layout.fields.at("home_score").front().digits[0];
    Check(read.codes[tens] == kBlank, std::string("Glow was not blank on a digit with dead segments \"") + dead + "\"");
    Check(home(read) == std::vector<std::string>{"8"}, "Glow beside an 8 read " + joined(home(read)));
  }
  // The strokes themselves, with the 8 a little farther right, are a lit digit: 18, or 78 where 7 shows like 1.
  cv::Mat lit(54, 64, CV_8UC3, cv::Scalar::all(0));
  Numeral(lit, 4, 5, 1);
  Numeral(lit, 34, 5, 8);
  Check(home(Classify(score("", 34), lit)) == std::vector<std::string>{"18"}, "Lost a lit 1 beside an 8");
  Check(
      home(Classify(score("a", 34), lit)) == (std::vector<std::string>{"18", "78"}),
      "Lost the alternatives of a lit 1 with no top bar");
  Check(
      home(Classify(score("adef", 34), lit)) == (std::vector<std::string>{"8", "18", "78"}),
      "Lost the alternatives of a lit 1 where 0 and 7 show like it");
  // The reader publishes nothing for alternatives it has no confirmed value for: one picture by itself.
  {
    Fixture test(dublin);
    test.Set(board({1, 1, 7}, missing));
    test.Still(Corners(board({1, 1, 7}, missing)), 0);
    Check(!test.reader->latest()->fields.at("home_penalty_1_clock"), "Published one of two alternatives of a still");
    // After 1:18 was read twice, the same picture is 1:17, the second after it.
    test.reader->Reset();
    test.Set(board({1, 1, 8}, missing));
    const auto quad = Corners(board({1, 1, 8}, missing));
    test.Observe(quad, 0);
    test.Observe(quad, 100000000);
    Check(Published(test, "home_penalty_1_clock") == "1:18", "Lost the 1:18 of two reads");
    test.Set(board({1, 1, 7}, missing));
    test.Observe(quad, 200000000);
    Check(Published(test, "home_penalty_1_clock") == "1:17", "The reader did not take the second after 1:18");
    const auto record = test.reader->latest()->JsonLine();
    Check(
        record.find(R"("home_penalty_1_clock":{"display":"1:17","milliseconds":77000})") != std::string::npos &&
            record.find("1:11") == std::string::npos,
        "A reading record is not a plain value: " + record);
  }
}
// Logging does not change the observations consumed by the generated graphic.
void Logging() {
  const auto quad = Corners(TickBoard("12:35", 3));
  std::vector<std::string> quiet;
  uint64_t quiet_reads = 0;
  for (const bool enabled : {false, true}) {
    Fixture test(kTicks, 10, enabled);
    Captured output;
    std::vector<std::string> published;
    for (int frame = 0; frame < 150; ++frame) {
      test.Set(TickBoard("12:3" + std::to_string(5 - frame / 60), frame < 90 ? 3 : 4));
      test.Observe(quad, FrameTime(frame));
      const auto* latest = test.reader->latest();
      Check(latest != nullptr, "Logging choice lost the published reading");
      if (latest->time_ns == FrameTime(frame))
        published.push_back(latest->JsonLine());
    }
    test.reader->Reset();
    Check(test.reader->latest() == nullptr, "Reset retained a reading");
    test.Observe(quad, 0);
    Check(test.reader->latest() != nullptr, "Reset stopped publication");
    published.push_back(test.reader->latest()->JsonLine());
    Check(published.size() == 26, "Logging choice changed the publication schedule");
    if (enabled) {
      Check(
          published == quiet && test.reader->reads() == quiet_reads,
          "Logging changed recognition, publication, or sampling");
      Check(output.Readings() == published, "Debug logging did not emit each published reading");
    } else {
      Check(output.Readings().empty(), "Quiet reader emitted scoreboard records");
      quiet = published;
      quiet_reads = test.reader->reads();
    }
  }
}

// The reader reads more often than it publishes, and publishes what its reads agree on.
void Recording() {
  const auto quad = Corners(TickBoard("12:35", 3));
  // The clock counts 12:35, 12:34, 12:33, a second each, and the score goes from 3 to 4 a second and a half
  // in. For five frames from a change the digit shows both numerals: 5 with 4, and 4 with 3, read 9.
  const auto ticking = [](int frame) {
    const int second = frame / 60, last = 5 - second;
    return TickBoard(
        "12:3" + std::to_string(last),
        frame < 90 ? 3 : 4,
        second > 0 && frame % 60 < 5 ? last + 1 : -1,
        frame >= 90 && frame < 95 ? 3 : -1);
  };
  Fixture alone(kTicks);
  const auto still = [&](int frame, const char* field) {
    alone.Set(ticking(frame));
    alone.Still(quad, 0);
    return Published(alone, field);
  };
  Check(still(60, "game_clock") == "12:39" && still(120, "game_clock") == "12:39", "A changing clock does not read 9");
  Check(still(90, "home_score") == "9", "A changing score does not read 9");
  // The record each rate publishes, by frame. Sixty a second is the recording's rate: every frame is due. Thirty
  // are due 33,333,333 ns apart, at every other frame: a step kept in whole milliseconds would be a frame early
  // by frame 99.
  std::map<int, std::map<int, std::string>> records;
  for (const int per_second : {10, 4, 1, 30, 60}) {
    Fixture test(kTicks, per_second, true);
    Captured output;
    std::vector<std::string> published;
    for (int frame = 0; frame < 150; ++frame) {
      test.Set(ticking(frame));
      test.Observe(quad, FrameTime(frame));
      const auto* latest = test.reader->latest();
      const auto at = " at frame " + std::to_string(frame) + ", " + std::to_string(per_second) + " a second";
      // Away from the game's last minute a frame is read every 100 ms, whatever the rate: a frame is not read
      // for being due.
      Check(test.reader->reads() == uint64_t(frame / 6 + 1), "Wrong number of reads" + at);
      const bool due = frame % (60 / per_second) == 0;
      Check(latest && (latest->time_ns == FrameTime(frame)) == due, "Published at a frame that is not due" + at);
      if (!due)
        continue;
      published.push_back(latest->JsonLine());
      records[per_second][frame] = published.back();
      // The frame of a change reads 9 and publishes the value before it, and so do the frames up to the next
      // read. That read gives the new clock, one second down, and the new score once a second read 100 ms later
      // agrees.
      const int second = frame / 60;
      const auto clock = "12:3" + std::to_string(5 - second + (second > 0 && frame % 60 < 6));
      Check(Published(test, "game_clock") == clock, "Published clock " + Published(test, "game_clock") + at);
      const auto score = Published(test, "home_score");
      Check(score == (frame < 102 ? "3" : "4"), "Published score " + score + at);
    }
    Check(output.Readings() == published, "Not one record for each published observation");
  }
  // At a frame it shares with the rate that publishes every frame, each rate publishes the same record.
  Check(records.at(60).size() == 150, "The recording's own rate did not publish at every frame");
  for (const int per_second : {10, 4, 1, 30})
    for (const auto& [frame, record] : records.at(per_second))
      Check(
          record == records.at(60).at(frame),
          "At frame " + std::to_string(frame) + " " + std::to_string(per_second) + " a second published " + record +
              " and 60 a second " + records.at(60).at(frame));
  // While the game clock shows tenths every frame is read, once. A read of a clock above 1:01 ends that.
  {
    Fixture test(kTicks);
    for (int frame = 0; frame < 120; ++frame) {
      test.Set(frame >= 30 && frame < 92 ? TickBoard("45.3", 3) : TickBoard("12:35", 3));
      test.Observe(quad, FrameTime(frame));
      if (frame == 50)
        test.Observe(quad, FrameTime(frame));
      const auto at = " at frame " + std::to_string(frame);
      const int reads = frame < 30 ? frame / 6 + 1 : frame <= 92 ? frame - 24 : frame / 6 + 53;
      Check(test.reader->reads() == uint64_t(reads), "Wrong number of reads" + at);
      // An observation is due every sixth frame. 12:35 stays for 260 ms after the read at frame 24 confirmed it.
      // The clock stands at 45.3 once 14 reads in a row show it over 200 ms, at frame 43. Between the two it is
      // unknown. 12:35 is back once two reads 100 ms apart agree, at frame 102.
      const int due = frame - frame % 6;
      const std::string expected = due < 42 || due >= 102 ? "12:35" : due == 42 ? "unknown" : "45.3";
      const auto clock = Published(test, "game_clock");
      Check(clock == expected, "Published clock " + clock + at);
    }
  }
  // A reading holds what the filter gives at its frame's own time, not at the earlier time it was due. These
  // rates are due between two frames of that sequence: each publishes at the first frame at or after a multiple
  // of 1 s / rate, and there the record that the rate which publishes every frame has. 12:35 runs out 660 ms
  // in: 29 a second are due at 655 ms and publish at frame 40, at 667 ms, where the clock is unknown.
  {
    const auto tenths = [&](int per_second) {
      Fixture test(kTicks, per_second);
      std::map<int, std::string> published;
      for (int frame = 0; frame < 120; ++frame) {
        test.Set(frame >= 30 && frame < 92 ? TickBoard("45.3", 3) : TickBoard("12:35", 3));
        test.Observe(quad, FrameTime(frame));
        if (test.reader->latest()->time_ns == FrameTime(frame))
          published[frame] = test.reader->latest()->JsonLine();
      }
      return published;
    };
    const auto every = tenths(60);
    Check(every.size() == 120, "The recording's own rate did not publish at every frame of the tenths");
    for (const int per_second : {59, 29, 7}) {
      const auto at = ", " + std::to_string(per_second) + " a second";
      const auto published = tenths(per_second);
      std::vector<int> frames, due;
      for (const auto& [frame, record] : published) {
        frames.push_back(frame);
        Check(
            record == every.at(frame),
            "At frame " + std::to_string(frame) + " of the tenths published " + record + " and 60 a second " +
                every.at(frame) + at);
      }
      for (int multiple = 0; (60 * multiple + per_second - 1) / per_second < 120; ++multiple)
        due.push_back((60 * multiple + per_second - 1) / per_second);
      Check(frames == due, "Not published at the first frame at or after each multiple of the step" + at);
    }
  }
  // The board goes dark after two reads. A number stays for one second after the read that confirmed it and
  // a clock for 260 ms. Then the field is unknown.
  {
    Fixture test(kTicks);
    const cv::Mat dark(58, 220, CV_8UC3, cv::Scalar::all(10));
    for (int frame = 0; frame <= 72; ++frame) {
      test.Set(frame < 12 ? TickBoard("12:35", 3) : dark);
      test.Observe(quad, FrameTime(frame));
      if (frame % 6)
        continue;
      const auto at = " at frame " + std::to_string(frame);
      const auto clock = Published(test, "game_clock"), score = Published(test, "home_score");
      Check(clock == (frame <= 18 ? "12:35" : "unknown"), "Published clock " + clock + at);
      Check(score == (frame <= 66 ? "3" : "unknown"), "Published score " + score + at);
    }
  }
  // A time that goes back is a seek. The frame it lands on is published as it reads, like the first.
  {
    Fixture test(kTicks, 1);
    test.Set(TickBoard("12:35", 3));
    test.Observe(quad, FrameTime(60));
    test.Set(TickBoard("11:07", 8));
    test.Observe(quad, FrameTime(66));
    Check(
        test.reader->reads() == 2 && test.reader->latest()->time_ns == FrameTime(60) &&
            Published(test, "game_clock") == "12:35",
        "Published a frame that was only read");
    test.Observe(quad, FrameTime(63));
    Check(
        test.reader->reads() == 3 && test.reader->latest()->time_ns == FrameTime(63) &&
            Published(test, "game_clock") == "11:07" && Published(test, "home_score") == "8",
        "A seek kept the reads before it");
    test.reader->Reset();
    Check(!test.reader->latest(), "Stale reading after reset");
    test.Set(TickBoard("12:35", 3));
    test.Observe(quad, FrameTime(64));
    Check(
        test.reader->latest()->time_ns == FrameTime(64) && Published(test, "game_clock") == "12:35" &&
            Published(test, "home_score") == "3",
        "A reset kept the reads before it");
  }
  // An observation has the time of the frame it was due at. The next is due a whole number of intervals
  // after the first frame, however late this one came: the reading due at 3500 ms waits for the frame at
  // 4600 ms, more than an interval late, and the next is due at 5500 ms.
  {
    Fixture test(kTicks, 1);
    test.Set(TickBoard("12:35", 3));
    for (const auto& [ms, published] :
         {std::pair{500, 500},
          std::pair{1550, 1550},
          std::pair{2450, 1550},
          std::pair{2500, 2500},
          std::pair{4600, 4600},
          std::pair{4700, 4600},
          std::pair{5500, 5500}}) {
      test.Observe(quad, ms * 1000000ULL);
      Check(
          test.reader->latest()->time_ns == published * 1000000ULL,
          "Wrong observation after the frame at " + std::to_string(ms) + " ms");
    }
  }
  // An observation is due at its time and not a nanosecond before it, and one a second is due a whole second
  // after the first: the frame a nanosecond short of that is passed by.
  {
    Fixture test(kTicks, 1);
    test.Set(TickBoard("12:35", 3));
    for (const auto& [ns, published] :
         {std::pair{500000000ULL, 500000000ULL},
          std::pair{1499999999ULL, 500000000ULL},
          std::pair{1500000000ULL, 1500000000ULL}}) {
      test.Observe(quad, ns);
      Check(
          test.reader->latest()->time_ns == published,
          "Wrong observation after the frame at " + std::to_string(ns) + " ns");
    }
  }
  // A layout that follows the game clock's lamps: the same fields, and a penalty row that follows a colon of its
  // own. A board of that layout has the row's colon 5 pixels right of its boxes, and is drawn this far from where
  // the layout has it.
  auto registered = std::string(kTicks);
  const std::string size = R"("size":[220,58],)";
  Check(registered.find(size) != std::string::npos, "Lost the size of the test layout");
  registered.replace(registered.find(size), size.size(), R"("size":[220,120],"clock_registration_radius":12,)");
  registered.insert(
      registered.size() - 2,
      R"(,"home_penalty_1_clock":{"m:ss":{"digits":[[8,66,24,44],[48,66,24,44],[78,66,24,44]],)"
      R"("dots":[[36,78,4,4],[36,98,4,4]]}})");
  const auto placed = [](const std::string& clock, int score, cv::Point shift) {
    cv::Mat board(120, 220, CV_8UC3, cv::Scalar::all(10));
    TickBoard(clock, score).copyTo(board(cv::Rect(0, 0, 220, 58)));
    for (const int y : {78, 98})
      board(cv::Rect(41, y, 4, 4)).setTo(cv::Scalar::all(230));
    cv::Mat moved;
    const cv::Mat translation = (cv::Mat_<double>(2, 3) << 1, 0, shift.x, 0, 1, shift.y);
    cv::warpAffine(board, moved, translation, board.size());
    return moved;
  };
  const auto whole = Corners(placed("12:35", 5, {0, 0}));
  // The scores published at three reads 100 ms apart, after a first read of the board `first`.
  const auto scores_after = [&](const cv::Mat& first, const cv::Mat& then, const std::string& at) {
    Fixture test(registered);
    test.Set(first);
    test.Observe(whole, 0);
    Check(Published(test, "home_score") == "5" && Published(test, "game_clock") == "12:35", "Lost the board" + at);
    test.Set(then);
    std::vector<std::string> published;
    for (const uint64_t ms : {100, 200, 300}) {
      test.Observe(whole, ms * 1000000);
      published.push_back(Published(test, "home_score"));
    }
    return std::pair{published, Published(test, "game_clock")};
  };
  using Scores = std::vector<std::string>;
  const auto shown = [](const Scores& scores) { return scores[0] + ", " + scores[1] + ", " + scores[2]; };
  struct Move {
    cv::Point shift;
    Scores scores;
  };
  // A read taken when the board is more than 3 pixels from where the read before found it counts only for what
  // it repeats: the camera was bumped, and the board smears. Here it repeats nothing and counts for nothing: the
  // score changes with the move, and the value before it was a first read, which no read had confirmed. Moved 6
  // pixels across or down, its second read is the first that counts and the third confirms it. Moved 2 pixels
  // each way, the second does.
  for (const Move& move :
       {Move{{6, 0}, {"5", "5", "7"}}, Move{{0, 6}, {"5", "5", "7"}}, Move{{2, 2}, {"5", "7", "7"}}}) {
    const auto at =
        " after the board moved " + std::to_string(move.shift.x) + ", " + std::to_string(move.shift.y) + " pixels";
    const auto [scores, clock] = scores_after(placed("12:35", 5, {0, 0}), placed("12:35", 7, move.shift), at);
    Check(scores == move.scores, "Published scores " + shown(scores) + at);
    Check(clock == "12:35", "Lost the clock" + at);
  }
  // A read that does not find the game clock's lamps is taken at the layout's own cells. It counts for nothing
  // once the lamps have put the board more than 3 pixels from there, across or down. The clock goes dark here,
  // and the score changes where the layout has it. Last found 6 pixels away, the board gives no value again and
  // the first read's runs out. Last found 2 pixels away each way, its reads count: the place is the game clock's
  // and not the row's, which is 5 pixels farther.
  for (const Move& move :
       {Move{{6, 0}, {"5", "5", "unknown"}}, Move{{0, 6}, {"5", "5", "unknown"}}, Move{{2, 2}, {"5", "7", "7"}}}) {
    const auto at = " after the lamps put the board " + std::to_string(move.shift.x) + ", " +
        std::to_string(move.shift.y) + " pixels away";
    const auto [scores, clock] = scores_after(placed("12:35", 5, move.shift), placed("", 7, {0, 0}), at);
    Check(scores == move.scores, "Published scores " + shown(scores) + at);
    Check(clock == "unknown", "Published a clock that went dark" + at);
  }
  // Lamps found on their own cells say where the board is like any other place. Found 6 pixels away and then on
  // its cells, the board has moved: its first read there repeats nothing either and counts for nothing, the
  // second gives the new score and the third confirms it.
  {
    const std::string at = " after the board came back to its cells";
    const auto [scores, clock] = scores_after(placed("12:35", 5, {6, 0}), placed("12:35", 7, {0, 0}), at);
    Check(scores == Scores{"5", "5", "7"}, "Published scores " + shown(scores) + at);
    Check(clock == "12:35", "Lost the clock" + at);
  }
}
} // namespace
int main(int argc, char** argv) {
  try {
    if (argc == 1) {
      Synthetic();
      Rows();
      Registration();
      Containment();
      RedLight();
      Segments();
      DeadSegments();
      Logging();
      Recording();
      return 0;
    }
    Check(argc >= 3, "Expected layout JSON, board image and optional geometry JSON");
    Fixture test(Contents(argv[1]), 10, true);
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
