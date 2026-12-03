#include "hstream/src/libs/program/VideoConverter.h"

#include <cstring>

namespace hm::deepstream {
const char* normalize_video_converter_element_name(const char* element_name) {
  if (!element_name)
    return nullptr;
  if (std::strcmp(element_name, kNvVideoConvertElement) == 0)
    return kNvVideoConvertElement;
  if (std::strcmp(element_name, kDsxVideoConvertElement) == 0)
    return kDsxVideoConvertElement;
  return nullptr;
}

bool is_supported_video_converter_element_name(const char* element_name) {
  return normalize_video_converter_element_name(element_name) != nullptr;
}
} // namespace hm::deepstream
