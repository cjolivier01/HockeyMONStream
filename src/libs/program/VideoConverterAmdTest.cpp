// The saved converter names in a ROCm build (VideoConverterAmd.h): each answers itself until a program
// says that one converter serves both, and from then on both answer `dsxvideoconvert`, the first time for
// NVIDIA's with one line on the standard error. The state cannot be put back, so the cases run in that
// order in one process.
#include "hstream/src/libs/program/VideoConverterAmd.h"

#include <unistd.h>

#include <cstdio>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

#include "hstream/src/libs/program/VideoConverter.h"

namespace {
using namespace hm::deepstream;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What `call` writes to the standard error while it runs.
std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(STDERR_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  call();
  std::fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[1024];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// The names that are no word of the schema, in either state.
void ExpectOthersRefused(const std::string& state) {
  for (const char* name : {"no-such", "", "nvvideoconver", "nvvideoconvert2", "dsxvideoconvert ", "DSXVIDEOCONVERT"}) {
    Expect(normalize_video_converter_element_name(name) == nullptr, state + ": \"" + name + "\" names no converter");
    Expect(!is_supported_video_converter_element_name(name), state + ": \"" + name + "\" is no word of the schema");
  }
  Expect(normalize_video_converter_element_name(nullptr) == nullptr, state + ": no name names no converter");
  Expect(!is_supported_video_converter_element_name(nullptr), state + ": no name is no word of the schema");
}

const char kLine[] =
    "AMD session: the saved video converter nvvideoconvert is served by dsxvideoconvert, the one converter of this "
    "build.\n";
} // namespace

int main() {
  // Each name its own: what NVIDIA's source answers.
  std::string said = Said([] {
    Expect(
        normalize_video_converter_element_name("nvvideoconvert") == kNvVideoConvertElement,
        "each its own: NVIDIA's name answers itself");
    Expect(
        normalize_video_converter_element_name("dsxvideoconvert") == kDsxVideoConvertElement,
        "each its own: the HIP converter's name answers itself");
    Expect(
        is_supported_video_converter_element_name("nvvideoconvert") &&
            is_supported_video_converter_element_name("dsxvideoconvert"),
        "each its own: both are words of the schema");
    ExpectOthersRefused("each its own");
  });
  Expect(said.empty(), "each its own: nothing is said: " + said);

  // One converter serves both.
  said = Said([] { UseOneVideoConverter(); });
  Expect(said.empty(), "saying that one converter serves both says nothing by itself: " + said);
  said = Said([] {
    Expect(
        is_supported_video_converter_element_name("nvvideoconvert") &&
            is_supported_video_converter_element_name("dsxvideoconvert"),
        "one converter: both are still words of the schema");
    ExpectOthersRefused("one converter");
    Expect(
        normalize_video_converter_element_name("dsxvideoconvert") == kDsxVideoConvertElement,
        "one converter: the HIP converter's name answers itself");
  });
  Expect(said.empty(), "one converter: asking what is a word, and for the HIP converter, says nothing: " + said);
  said = Said([] {
    Expect(
        normalize_video_converter_element_name("nvvideoconvert") == kDsxVideoConvertElement,
        "one converter: NVIDIA's name answers the HIP converter");
  });
  Expect(said == kLine, "one converter: the first answer for NVIDIA's name says the line: " + said);
  said = Said([] {
    Expect(
        normalize_video_converter_element_name("nvvideoconvert") == kDsxVideoConvertElement,
        "one converter: the same answer again");
    std::thread other([] {
      Expect(
          normalize_video_converter_element_name("nvvideoconvert") == kDsxVideoConvertElement,
          "one converter: the same answer on another thread");
    });
    other.join();
    // Said again, it changes nothing.
    UseOneVideoConverter();
    Expect(
        normalize_video_converter_element_name("nvvideoconvert") == kDsxVideoConvertElement &&
            normalize_video_converter_element_name("dsxvideoconvert") == kDsxVideoConvertElement,
        "one converter: saying it a second time changes nothing");
    ExpectOthersRefused("one converter, afterwards");
  });
  Expect(said.empty(), "one converter: the line is said once: " + said);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
