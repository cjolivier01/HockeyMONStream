// hstream-shifts-scan: the scan of `hstream-shifts scan`, as a program of its own. The tool starts it from
// beside its own file with the command's words; it says the command's lines and ends with the command's
// status. It is the one program of the tool that loads libavcodec and ONNX Runtime.
// docs/shift-detection.md, "The scan".
//
// It is `hstream-shifts stills` too, which reads pictures as a scan does: started with `--stills` as its first
// word, which is no word of a scan, it takes the words after it as that command's (Stills.cpp).
#include <string>
#include <vector>

#include "src/apps/hstream-shifts/Commands.h"

int main(int argc, char** argv) {
  using namespace hm::shifts_tool;
  const std::vector<std::string> words(argv + 1, argv + argc);
  if (!words.empty() && words[0] == kStillsWord) {
    const Command stills = {"stills", kStillsSynopsis, kStillsSummary, Stills};
    return RunCommand(&stills, words, 1);
  }
  const Command scan = {"scan", kScanSynopsis, kScanSummary, Scan};
  return RunCommand(&scan, words, 0);
}
