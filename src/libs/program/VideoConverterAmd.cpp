// The saved converter names in a ROCm build (VideoConverter.h, VideoConverterAmd.h).
// The second header is this rule's own source, named from the repository's root: the prefix a dependent
// names it by is the rule's that publishes it (video_converter_amd).
#include "src/libs/program/VideoConverterAmd.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "hstream/src/libs/program/VideoConverter.h"

namespace hm::deepstream {
namespace {
// 0: each saved name answers itself. 1: one converter serves both, and that has not been said. 2: it has.
// Nothing but the three functions of this file reads or writes it.
std::atomic<int> one_converter{0};
} // namespace

void UseOneVideoConverter() {
  int each_its_own = 0;
  one_converter.compare_exchange_strong(each_its_own, 1);
}

const char* normalize_video_converter_element_name(const char* element_name) {
  if (!element_name)
    return nullptr;
  if (std::strcmp(element_name, kDsxVideoConvertElement) == 0)
    return kDsxVideoConvertElement;
  if (std::strcmp(element_name, kNvVideoConvertElement) != 0)
    return nullptr;
  if (one_converter.load() == 0)
    return kNvVideoConvertElement;
  int unsaid = 1;
  if (one_converter.compare_exchange_strong(unsaid, 2))
    std::fputs(
        "AMD session: the saved video converter nvvideoconvert is served by dsxvideoconvert, the one converter of "
        "this build.\n",
        stderr);
  return kDsxVideoConvertElement;
}

bool is_supported_video_converter_element_name(const char* element_name) {
  // A word of the schema in either state. Asking this maps nothing, and says nothing.
  return element_name &&
      (std::strcmp(element_name, kNvVideoConvertElement) == 0 ||
       std::strcmp(element_name, kDsxVideoConvertElement) == 0);
}
} // namespace hm::deepstream
