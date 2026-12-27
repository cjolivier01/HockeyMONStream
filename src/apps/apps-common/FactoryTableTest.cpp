// NVIDIA's side of the factory table: each entry answers the name its caller spelled out before
// it asked the table. The names are written out here once more, so that a changed answer fails
// this test whether or not a launch reaches the place that asks.
#include "src/apps/apps-common/FactoryTable.h"

#include <cstring>
#include <iostream>

#include "hstream/src/libs/program/VideoConverter.h"

namespace {

int failures = 0;

void ExpectName(const char* answer, const char* wanted, const char* entry) {
  if (answer != nullptr && std::strcmp(answer, wanted) == 0)
    return;
  std::cerr << "FAILED: " << entry << " answers " << (answer ? answer : "nothing") << ", not " << wanted << '\n';
  ++failures;
}

} // namespace

int main() {
  using namespace hm::factories;
  ExpectName(SourceBatchDemux(), "nvstreamdemux", "SourceBatchDemux");
  ExpectName(FieldMask(), "dsfieldmask", "FieldMask");
  ExpectName(H264ArchiveEncoder(), "nvv4l2h264enc", "H264ArchiveEncoder");
  ExpectName(SinkWithItsOwnWindow(), "nv3dsink", "SinkWithItsOwnWindow");
  ExpectName(DefaultVideoConverter(), "nvvideoconvert", "DefaultVideoConverter");
  ExpectName(PlayerAnalytics(), "hmplayeranalytics", "PlayerAnalytics");
  // The default converter is a name the saved schema has: the parsers refuse any other.
  if (!hm::deepstream::is_supported_video_converter_element_name(DefaultVideoConverter())) {
    std::cerr << "FAILED: the default converter is no name of program/VideoConverter.h\n";
    ++failures;
  }
  // The same pointer each time: a caller may keep it.
  if (SourceBatchDemux() != SourceBatchDemux() || FieldMask() != FieldMask() ||
      H264ArchiveEncoder() != H264ArchiveEncoder() || SinkWithItsOwnWindow() != SinkWithItsOwnWindow() ||
      DefaultVideoConverter() != DefaultVideoConverter() || PlayerAnalytics() != PlayerAnalytics()) {
    std::cerr << "FAILED: an entry answered with another pointer the second time\n";
    ++failures;
  }
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "NVIDIA's six factories are the names their callers had\n";
  return 0;
}
