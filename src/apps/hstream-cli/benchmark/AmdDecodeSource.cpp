#include "DecodeSource.h"
#include "hstream/src/libs/common/CompressedQueues.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaVideoReader.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"

namespace hm::benchmark {
absl::Status LinkDecodeSource(
    GstElement* pipeline,
    GstElement* sink,
    const std::filesystem::path& path,
    const YAML::Node& config,
    size_t) {
  const auto settings = config["runtime"]["amd"];
  char pci[32]{};
  const auto device = hipDeviceGetPCIBusId(pci, sizeof(pci), settings["gpu_id"].as<int>());
  if (device != hipSuccess)
    return absl::UnavailableError(hipGetErrorString(device));
  auto track = media::ReadMp4VideoTrack(path, int64_t(settings["operation_timeout_ms"].as<int>()) * GST_MSECOND, {});
  if (!track.ok())
    return track.status();
  const auto codec = track->codec == media::VideoCodec::kHevc ? gpu::VaVideoCodec::kHevc : gpu::VaVideoCodec::kH264;
  const auto queues = gst::ReadCompressedQueues(config);
  if (!queues.ok())
    return queues.status();
  auto input = gpu::AddVaMp4Input(
      pipeline,
      codec,
      std::filesystem::canonical(std::string("/dev/dri/by-path/pci-") + pci + "-render"),
      queues->input);
  if (!input.ok())
    return input.status();
  input->SetFile(path);
  auto* caps = gst_caps_from_string("video/x-raw(memory:VAMemory)");
  const bool linked = gst_element_link_filtered(input->decoder, sink, caps);
  gst_caps_unref(caps);
  if (!linked)
    return absl::UnavailableError("Cannot link the VA decoder's native GPU surfaces to fakesink");
  return absl::OkStatus();
}
} // namespace hm::benchmark
