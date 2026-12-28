// The names of the model's sink types and source types: what `--enable-sinks` and `--enable-sources`
// are given, and what a message calls a sink. One definition for both backends: the functions name the
// enumerators of deepstream_sinks.h and deepstream_sources.h and nothing of an element or of the SDK.
// `RENDER` is the sink a build shows a picture with: the 3D sink on the Jetson, the EGL sink elsewhere.
// They were defined in the sink bin's and the source bin's sources, which only NVIDIA's build compiles.
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

namespace hm {

namespace {
std::string normalize_type_string(std::string s) {
  auto is_space = [](unsigned char c) { return std::isspace(c); };
  s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), is_space));
  s.erase(std::find_if_not(s.rbegin(), s.rend(), is_space).base(), s.end());
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::toupper(c); });
  std::replace(s.begin(), s.end(), '-', '_');
  return s;
}
} // namespace

// value to string for NvDsSinkType
std::string to_string(const NvDsSinkType& type) {
  switch (type) {
    case NV_DS_SINK_FAKE:
      return "FAKE";
#ifndef IS_TEGRA
    case NV_DS_SINK_RENDER_EGL:
      return "RENDER";
#else
    case NV_DS_SINK_RENDER_3D:
      return "RENDER";
#endif
    case NV_DS_SINK_ENCODE_FILE:
      return "ENCODE_FILE";
    case NV_DS_SINK_UDPSINK:
      return "UDPSINK";
    case NV_DS_SINK_RENDER_DRM:
      return "RENDER_DRM";
    case NV_DS_SINK_MSG_CONV_BROKER:
      return "MSG_CONV_BROKER";
    case NV_DS_SINK_WEBRTC:
      return "WEBRTC";
    case NV_DS_SINK_ENCODE_STITCHED_FILE:
      return "ENCODE_STITCHED_FILE";
    case NV_DS_SINK_ENCODE_PROGRAM_4K_FILE:
      return "ENCODE_PROGRAM_4K_FILE";
    case NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE:
      return "ENCODE_PROGRAM_MOBILE_FILE";
    default:
      return "INVALID";
  }
}

// Converts string to enum value and returns std::optional<NvDsSinkType>
std::optional<NvDsSinkType> sink_type_from_string(const std::string& str) {
  const std::string s = normalize_type_string(str);
  if (s == "FAKE")
    return NV_DS_SINK_FAKE;
#ifndef IS_TEGRA
  if (s == "RENDER")
    return NV_DS_SINK_RENDER_EGL;
#else
  if (s == "RENDER")
    return NV_DS_SINK_RENDER_3D;
#endif
  if (s == "ENCODE_FILE" || s == "ENCODE_FIL")
    return NV_DS_SINK_ENCODE_FILE;
  if (s == "UDPSINK" || s == "RTSP" || s == "RTMP")
    return NV_DS_SINK_UDPSINK;
  if (s == "RENDER_DRM")
    return NV_DS_SINK_RENDER_DRM;
  if (s == "MSG_CONV_BROKER")
    return NV_DS_SINK_MSG_CONV_BROKER;
  if (s == "WEBRTC")
    return NV_DS_SINK_WEBRTC;
  if (s == "ENCODE_STITCHED_FILE" || s == "ARCHIVE_STITCHED")
    return NV_DS_SINK_ENCODE_STITCHED_FILE;
  if (s == "ENCODE_PROGRAM_4K_FILE")
    return NV_DS_SINK_ENCODE_PROGRAM_4K_FILE;
  if (s == "ENCODE_PROGRAM_MOBILE_FILE")
    return NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE;

  // Return an empty optional if no match was found.
  return std::nullopt;
}

// Converts enum value to string
std::string to_string(const NvDsSourceType& type) {
  switch (type) {
    case NV_DS_SOURCE_CAMERA_V4L2:
      return "V4L2";
    case NV_DS_SOURCE_URI:
      return "URI";
    case NV_DS_SOURCE_URI_MULTIPLE:
      return "URI-MULTIPLE";
    case NV_DS_SOURCE_RTSP:
      return "RTSP";
    case NV_DS_SOURCE_CAMERA_CSI:
      return "CSI";
    case NV_DS_SOURCE_AUDIO_WAV:
      return "AUDIO-WAV";
    case NV_DS_SOURCE_AUDIO_URI:
      return "AUDIO-URI";
    case NV_DS_SOURCE_ALSA_SRC:
      return "ALSA";
    case NV_DS_SOURCE_IPC:
      return "IPC";
    default:
      return "INVALID";
  }
}

// Converts string to enum value and returns std::optional
std::optional<NvDsSourceType> source_type_from_string(const std::string& str) {
  const std::string s = normalize_type_string(str);
  if (s == "V4L2")
    return NV_DS_SOURCE_CAMERA_V4L2;
  if (s == "URI")
    return NV_DS_SOURCE_URI;
  if (s == "URI_MULTIPLE")
    return NV_DS_SOURCE_URI_MULTIPLE;
  if (s == "RTSP")
    return NV_DS_SOURCE_RTSP;
  if (s == "RTMP")
    return NV_DS_SOURCE_RTSP;
  if (s == "CSI")
    return NV_DS_SOURCE_CAMERA_CSI;
  if (s == "AUDIO_WAV")
    return NV_DS_SOURCE_AUDIO_WAV;
  if (s == "AUDIO_URI")
    return NV_DS_SOURCE_AUDIO_URI;
  if (s == "ALSA")
    return NV_DS_SOURCE_ALSA_SRC;
  if (s == "IPC")
    return NV_DS_SOURCE_IPC;

  // Return an empty optional if no match was found.
  return std::nullopt;
}
} // namespace hm
