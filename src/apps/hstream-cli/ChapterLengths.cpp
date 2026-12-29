#include "ChapterLengths.h"

#include "hstream/src/libs/common/pipeline_utils.h"

namespace hm::application {
namespace {

// The lengths of the chapters this process asked for. Never destroyed: an ask while the process ends still
// finds them.
ChapterLengths& Recorded() {
  static ChapterLengths& lengths = *new ChapterLengths([](const std::string& path) {
    const Videoinfo info = getVideoInfo(path);
    return ChapterLength{info.fps, info.frame_count};
  });
  return lengths;
}

} // namespace

ChapterLength RecordedChapterLength(const std::string& path) {
  return Recorded().Of(path);
}

size_t RecordedChapterReads() {
  return Recorded().Reads();
}

} // namespace hm::application
