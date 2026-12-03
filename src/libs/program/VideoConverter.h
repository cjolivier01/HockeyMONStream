#pragma once

// These names are part of the saved YAML schema and the native converter API.
namespace hm::deepstream {
inline constexpr char kNvVideoConvertElement[] = "nvvideoconvert";
inline constexpr char kDsxVideoConvertElement[] = "dsxvideoconvert";

const char* normalize_video_converter_element_name(const char* element_name);
bool is_supported_video_converter_element_name(const char* element_name);
} // namespace hm::deepstream
