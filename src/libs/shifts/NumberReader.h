#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// Reads the number on a sweater. A band of a tracked box is cut from a picture, resized to 128 x 32 and read
// by a scene text recogniser on the CPU. Every step is written so that two hosts give the same bytes up to
// the recogniser's input, and the same text after it. See docs/shift-detection.md.
namespace hm::shifts {

inline constexpr int kReaderWidth = 128;
inline constexpr int kReaderHeight = 32;
// What the recogniser answers for one picture: three positions, each over 95 tokens.
inline constexpr int kReaderPositions = 3;
inline constexpr int kReaderTokens = 95;
// The longest side of a rectangle the reader takes. The resize adds up in 32 bits; number_reader_test adds
// the coefficients of every size up to here and finds room.
inline constexpr int kMaximumReaderCropSide = 8192;
// The largest batch a caller may ask for: the largest that was measured, 569 to 577 MB of memory.
inline constexpr int kMaximumReaderBatch = 64;

// RGB bytes, rows top to bottom, borrowed from whoever holds the picture.
struct RgbView {
  const uint8_t* data = nullptr;
  int width = 0;
  int height = 0;
  // Bytes from one row to the next. Zero means width * 3.
  ptrdiff_t stride = 0;
};

// RGB bytes, rows top to bottom, width * 3 bytes a row.
struct RgbCrop {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgb;

  RgbView view() const {
    return {rgb.data(), width, height, static_cast<ptrdiff_t>(width) * 3};
  }
};

// ---- The band of a box.

// A tracked box in the pixels of a picture. It may reach outside the picture.
struct PictureBox {
  double left = 0;
  double top = 0;
  double width = 0;
  double height = 0;
};

// The part of a box that is read, as fractions of the box: from x0 to x1 of its width, y0 to y1 of its height.
struct BandFractions {
  double x0 = 0;
  double x1 = 0;
  double y0 = 0;
  double y1 = 0;
};

// Whole pixels. `right` and `bottom` are one past the last column and row.
struct PixelRect {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
};

// The band's pixels: left and top rounded down, right and bottom rounded up, each from `left + x0 * width`
// taken in double precision, a product and then a sum. Nothing where the band holds no pixel, or where a
// number is not finite or lies more than a million pixels out.
std::optional<PixelRect> BandRectangle(const PictureBox& box, const BandFractions& band);

// The rectangle's pixels, zero where it leaves the picture. Nothing where it holds no pixel, lies outside the
// picture altogether or has a side above kMaximumReaderCropSide.
std::optional<RgbCrop> CutRectangle(const RgbView& picture, const PixelRect& rectangle);

// ---- The resize to 128 x 32: Pillow 13's Image.resize((128, 32), Image.BICUBIC), byte for byte.

// The coefficients of one axis: for each output position the first input position it reads, how many it
// reads, and their weights in units of 2^-22, one position's after another's.
struct ResampleAxis {
  std::vector<int32_t> first;
  std::vector<int32_t> count;
  std::vector<int32_t> taps;
};
ResampleAxis ResampleCoefficients(int in_size, int out_size);

// One pass along one axis, rounded to eight bits. An empty crop for a picture without pixels.
RgbCrop ResampleHorizontal(const RgbView& picture, int out_width);
RgbCrop ResampleVertical(const RgbView& picture, int out_height);

// Whether the vertical pass runs first for a picture of this size: where the height shrinks by more than twice
// what the width shrinks by. Each pass rounds, so the order is part of the result.
bool VerticalPassFirst(int width, int height);

// Both passes in that order. A pass along an axis that already has its size changes nothing. An empty crop for
// a picture without pixels or with a side above kMaximumReaderCropSide.
RgbCrop ResizeForReader(const RgbView& picture);

// A byte as the recogniser takes it: byte / 127.5 - 1, both operations in single precision.
float ReaderScale(uint8_t byte);

// One 128 x 32 picture as the recogniser's input: 3 * 32 * 128 numbers, the red plane, the green, the blue,
// each row by row from the top. False, and nothing written, for a picture of another size.
bool ScaleForReader(const RgbView& resized, float* planes);

// ---- What the recogniser's answer says.

struct NumberRead {
  // One digit or two, a leading zero kept. Empty where the answer is no such number.
  std::string text;
  // The product of the chosen tokens' probabilities, the end token's among them. Zero without a text.
  float confidence = 0;
  // The largest value of the first and of the second position, whatever the text is.
  float logits[2] = {0, 0};
  // False where a value of the answer was not a finite number: no text then, and both logits are NaN. That
  // is a fault of the model or its runtime, not a picture without a number.
  bool finite = true;
};

// `logits` are kReaderPositions rows of kReaderTokens values. Token 0 ends the text, tokens 1 to 10 are the
// digits 0 to 9; a digit and the end is one digit, two digits and the end are two, anything else is no text.
NumberRead DecodeRead(const float* logits);

// ---- The reader.

class NumberReader {
 public:
  virtual ~NumberReader() = default;
  // One read for each crop, in their order. A crop is a band as CutRectangle gives it. `cancelled` is asked
  // before each batch and, from another thread, while the recogniser runs; a stopped read gives no reads. One
  // call at a time.
  virtual absl::StatusOr<std::vector<NumberRead>> Read(
      const std::vector<RgbCrop>& crops,
      const std::function<bool()>& cancelled = {}) = 0;
};

// Where the recogniser's file comes from.
struct ReaderModelSource {
  // The file's name under ~/.hstream/models, where it is fetched from, and its SHA-256.
  std::string file_name;
  std::string url;
  std::string sha256;
  // An environment variable that names a file to load in its place. Empty: there is none.
  std::string override_variable;
};

// The file this build reads with: the stock PARSeq weights as docs/shift-number-reader.json records them,
// and HSTREAM_SHIFT_READER_ONNX as the variable.
const ReaderModelSource& ReleasedReaderModel();

struct ReaderModel {
  std::filesystem::path path;
  // Of the file's bytes as they were read just before the session opened it.
  std::string sha256;
  // The variable named the file: nothing compared its hash with the source's.
  bool overridden = false;
};

// How far the fetch of the recogniser's file is: the bytes received and the bytes its server states, 0 where
// it states none; `complete` once, when every byte is there.
struct ReaderModelFetch {
  uint64_t received = 0, total = 0;
  bool complete = false;
};
// Told from the thread that fetches, more than once a second while the file is fetched and once when it is
// complete. Never where the file is there already: the first scan of a home fetches it, and no later one.
using ReaderModelFetched = std::function<void(const ReaderModelFetch&)>;

// The file to load. Without the variable: the cached file, fetched and checked against the source's hash
// where it is missing or another file. With it: the file it names, whatever its hash.
absl::StatusOr<ReaderModel> LocateReaderModel(
    const ReaderModelSource& source,
    const std::function<bool()>& cancelled = {},
    const ReaderModelFetched& fetched = {});

// Neither has a default here: the caller's settings name both.
struct NumberReaderOptions {
  // The threads the recogniser computes with, the calling thread among them. At least 1.
  int threads = 0;
  // The crops of one run of the recogniser. 1 to kMaximumReaderBatch.
  int batch = 0;
};

struct OpenedNumberReader {
  std::unique_ptr<NumberReader> reader;
  ReaderModel model;
};

// The reader over the file of `source`, on the CPU on every build. The threads it starts may run where the
// calling thread may: see ReaderCpus.h for narrowing that first. Where the file cannot be had, which is a
// file that is not there and cannot be fetched or one no reader can be made of, the answer carries the word
// `no-model` (ShiftRefusal.h), whatever its code; a stop carries none. `fetched` hears how far a fetch is.
absl::StatusOr<OpenedNumberReader> OpenNumberReader(
    const NumberReaderOptions& options,
    const std::function<bool()>& cancelled = {},
    const ReaderModelSource& source = ReleasedReaderModel(),
    const ReaderModelFetched& fetched = {});

} // namespace hm::shifts
