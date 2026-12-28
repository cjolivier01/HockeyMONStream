// The names of the model's sink types and source types (deepstream_type_names.cpp), on either backend:
// each enumerator to its name and back, the names that are another way to write a type, how a name is
// read, and what is no name. The two `switch` statements have no default on purpose: an enumerator a
// header gains and this test lacks stops the test's build, so the table cannot be left behind.
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool value, const std::string& what) {
  if (!value) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

// The name each sink type is written by. No default: see above.
const char* NameOf(NvDsSinkType type) {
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
  }
  return nullptr;
}

// The name each source type is written by. No default: see above.
const char* NameOf(NvDsSourceType type) {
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
  }
  return nullptr;
}

void TestSinkNames() {
  // The enumeration is 1 to its last member with no gap, and the render sink is its second on every
  // build: the EGL sink off the Jetson, the 3D sink on it.
  int counted = 0;
  for (int value = NV_DS_SINK_FAKE; value <= NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE; ++value) {
    const auto type = static_cast<NvDsSinkType>(value);
    const char* name = NameOf(type);
    Check(name != nullptr, "sink type " + std::to_string(value) + " has no name in this test");
    if (!name)
      continue;
    ++counted;
    Check(hm::to_string(type) == name, "sink type " + std::to_string(value) + " is written " + hm::to_string(type));
    const auto back = hm::sink_type_from_string(name);
    Check(back.has_value() && *back == type, std::string("the sink name ") + name + " is not read back as its type");
  }
  Check(counted == 10, "ten sink types have a name, not " + std::to_string(counted));
#ifndef IS_TEGRA
  Check(hm::sink_type_from_string("RENDER") == NV_DS_SINK_RENDER_EGL, "RENDER is the EGL sink off the Jetson");
#else
  Check(hm::sink_type_from_string("RENDER") == NV_DS_SINK_RENDER_3D, "RENDER is the 3D sink on the Jetson");
#endif

  // Other ways to write a sink.
  Check(hm::sink_type_from_string("RTSP") == NV_DS_SINK_UDPSINK, "RTSP is the UDP sink");
  Check(hm::sink_type_from_string("RTMP") == NV_DS_SINK_UDPSINK, "RTMP is the UDP sink");
  Check(hm::sink_type_from_string("ENCODE_FIL") == NV_DS_SINK_ENCODE_FILE, "ENCODE_FIL is the file archive");
  Check(
      hm::sink_type_from_string("ARCHIVE_STITCHED") == NV_DS_SINK_ENCODE_STITCHED_FILE,
      "ARCHIVE_STITCHED is the stitched archive");

  // How a name is read: space around it goes, case does not count, and a hyphen is an underscore.
  Check(hm::sink_type_from_string("  fake\t") == NV_DS_SINK_FAKE, "a name is read without the space around it");
  Check(hm::sink_type_from_string("Encode_File") == NV_DS_SINK_ENCODE_FILE, "a name is read whatever its case");
  Check(
      hm::sink_type_from_string("encode-program-4k-file") == NV_DS_SINK_ENCODE_PROGRAM_4K_FILE,
      "a hyphen is read as an underscore");
  Check(hm::sink_type_from_string("render drm") == std::nullopt, "a space inside a name is not an underscore");

  // What is no name, and no type.
  for (const char* none : {"", "FAKES", "ENCODE", "SINK", "0", "1", "INVALID"})
    Check(!hm::sink_type_from_string(none).has_value(), std::string("'") + none + "' names no sink");
  Check(hm::to_string(static_cast<NvDsSinkType>(0)) == "INVALID", "0 is no sink type");
  Check(
      hm::to_string(static_cast<NvDsSinkType>(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE + 1)) == "INVALID",
      "the number after the last sink type is no sink type");
}

void TestSourceNames() {
  int counted = 0;
  for (int value = NV_DS_SOURCE_CAMERA_V4L2; value <= NV_DS_SOURCE_IPC; ++value) {
    const auto type = static_cast<NvDsSourceType>(value);
    const char* name = NameOf(type);
    Check(name != nullptr, "source type " + std::to_string(value) + " has no name in this test");
    if (!name)
      continue;
    ++counted;
    Check(hm::to_string(type) == name, "source type " + std::to_string(value) + " is written " + hm::to_string(type));
    const auto back = hm::source_type_from_string(name);
    Check(back.has_value() && *back == type, std::string("the source name ") + name + " is not read back as its type");
  }
  Check(counted == 9, "nine source types have a name, not " + std::to_string(counted));

  // A source is written with hyphens and read with either.
  Check(hm::source_type_from_string("URI_MULTIPLE") == NV_DS_SOURCE_URI_MULTIPLE, "URI_MULTIPLE is read");
  Check(hm::source_type_from_string("uri-multiple") == NV_DS_SOURCE_URI_MULTIPLE, "uri-multiple is read");
  Check(hm::source_type_from_string(" audio-wav ") == NV_DS_SOURCE_AUDIO_WAV, "a source name is trimmed");
  // Another way to write one.
  Check(hm::source_type_from_string("RTMP") == NV_DS_SOURCE_RTSP, "RTMP is the RTSP source");

  for (const char* none : {"", "URIS", "FILE", "CAMERA", "0", "INVALID", "URI MULTIPLE"})
    Check(!hm::source_type_from_string(none).has_value(), std::string("'") + none + "' names no source");
  Check(hm::to_string(static_cast<NvDsSourceType>(0)) == "INVALID", "0 is no source type");
  Check(
      hm::to_string(static_cast<NvDsSourceType>(NV_DS_SOURCE_IPC + 1)) == "INVALID",
      "the number after the last source type is no source type");
}

} // namespace

// This program links the shared bins with nothing of NVIDIA's sides, so it answers the one thing they
// ask of the factory table. Nothing here asks it.
const char* hm::factories::DefaultVideoConverter() {
  return "";
}

int main() {
  TestSinkNames();
  TestSourceNames();
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  return 0;
}
