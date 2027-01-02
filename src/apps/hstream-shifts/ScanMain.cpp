// hstream-shifts-scan: the scan of `hstream-shifts scan`, as a program of its own. The tool starts it from
// beside its own file with the command's words; it says the command's lines and ends with the command's
// status. It is the one program of the tool that loads libavcodec and ONNX Runtime.
// docs/shift-detection.md, "The scan".
#include <string>
#include <vector>

#include "src/apps/hstream-shifts/Commands.h"

int main(int argc, char** argv) {
  using namespace hm::shifts_tool;
  const Command scan = {"scan", kScanSynopsis, kScanSummary, Scan};
  return RunCommand(&scan, std::vector<std::string>(argv + 1, argv + argc), 0);
}
