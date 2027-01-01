// The released model, on a host that has its file: numbers drawn in a block font are read as drawn. The file is
// named by HSTREAM_SHIFT_READER_ONNX, the reader's own variable; without it the test says so and passes, unless
// HM_REQUIRE_ONNX_MODEL_TESTS=1 asks for the model. No picture is stored: the table holds what draws each.
#include "hstream/src/libs/shifts/NumberReader.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "src/libs/shifts/testdata/ShiftReaderFixtures.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

uint32_t Bits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof bits);
  return bits;
}

} // namespace

int main() {
  const char* named = std::getenv("HSTREAM_SHIFT_READER_ONNX");
  const char* required = std::getenv("HM_REQUIRE_ONNX_MODEL_TESTS");
  if (named == nullptr || *named == '\0') {
    if (required != nullptr && std::string(required) == "1") {
      std::cerr << "FAIL: HSTREAM_SHIFT_READER_ONNX names no model file\n";
      return 1;
    }
    std::cout << "SKIP: HSTREAM_SHIFT_READER_ONNX names no model file\n";
    return 0;
  }
  // The table's confidences were made on four threads; another count moves them in the sixth decimal.
  int threads = 4;
  if (const char* asked = std::getenv("HSTREAM_SHIFT_READER_SMOKE_THREADS"); asked != nullptr && *asked != '\0')
    threads = std::atoi(asked);
  auto opened = OpenNumberReader({threads, 8});
  if (!opened.ok()) {
    std::cerr << "FAIL: " << opened.status() << '\n';
    return 1;
  }
  const bool released = opened->model.sha256 == ReleasedReaderModel().sha256;
  std::cout << "model " << opened->model.path.string() << " sha256 " << opened->model.sha256
            << (released ? " (the released file)" : " (not the released file: the table is the released file's)")
            << " threads " << threads << '\n';

  std::vector<RgbCrop> pictures;
  for (const SmokeCase& smoke : kSmokeCases) {
    RgbCrop picture;
    picture.rgb = DrawNumber(smoke);
    picture.width = smoke.width;
    picture.height = smoke.height;
    const std::string name = std::string("the drawn ") + smoke.text;
    Check(picture.rgb.size() == static_cast<size_t>(smoke.width) * smoke.height * 3, name + ": has the table's size");
    Check(Fnv1a64(picture.rgb.data(), picture.rgb.size()) == smoke.picture, name + ": is the table's picture");
    const RgbCrop resized = ResizeForReader(picture.view());
    Check(Fnv1a64(resized.rgb.data(), resized.rgb.size()) == smoke.resized, name + ": resizes to the table's bytes");
    pictures.push_back(std::move(picture));
  }
  const auto reads = opened->reader->Read(pictures);
  if (!reads.ok() || reads->size() != pictures.size()) {
    std::cerr << "FAIL: " << reads.status() << '\n';
    return 1;
  }
  // One picture a run: a picture's answer does not depend on what stands beside it in a batch.
  auto single = OpenNumberReader({threads, 1});
  const auto alone = single.ok() ? single->reader->Read(pictures) : reads;
  Check(single.ok() && alone.ok() && alone->size() == pictures.size(), "the pictures are read one a run too");
  const size_t cases = sizeof kSmokeCases / sizeof kSmokeCases[0];
  for (size_t index = 0; index < cases; ++index) {
    const SmokeCase& smoke = kSmokeCases[index];
    const NumberRead& read = (*reads)[index];
    char line[256];
    std::snprintf(
        line,
        sizeof line,
        "HSTREAM_SHIFT_READER_SMOKE drawn=%s read=%s confidence=%.9g bits=0x%08x table=%.6f logits=%.9g,%.9g",
        smoke.text,
        read.text.empty() ? "-" : read.text.c_str(),
        static_cast<double>(read.confidence),
        Bits(read.confidence),
        static_cast<double>(smoke.confidence),
        static_cast<double>(read.logits[0]),
        static_cast<double>(read.logits[1]));
    std::cout << line << '\n';
    const std::string name = std::string("the drawn ") + smoke.text;
    Check(std::string(smoke.read) == smoke.text, name + ": the table reads it as drawn");
    Check(read.text == smoke.read, name + ": is read as \"" + smoke.read + "\", not \"" + read.text + "\"");
    Check(read.finite, name + ": the answer is numbers");
    Check(std::fabs(read.confidence - smoke.confidence) <= 1e-4F, name + ": with the table's confidence within 0.0001");
    if (alone.ok() && alone->size() == pictures.size()) {
      const NumberRead& lone = (*alone)[index];
      Check(
          lone.text == read.text && Bits(lone.confidence) == Bits(read.confidence) &&
              Bits(lone.logits[0]) == Bits(read.logits[0]) && Bits(lone.logits[1]) == Bits(read.logits[1]),
          name + ": the same to the bit alone and in a batch");
    }
  }
  Check(cases == 8, "the table holds eight numbers");
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "number_reader_smoke_test: " << cases << " numbers read as drawn\n";
  return 0;
}
