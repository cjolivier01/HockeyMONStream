// The sound of an AMD launch's archives: which camera's track, from where, within which bounds
// (AudioRoute.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/AudioRoute.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <string>

#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {
constexpr char kBuilder[] = "create_hmaudio_bin";

// One whole number of the document, from 1 to `maximum`: the scalar at `runtime.amd.` and `key`, whose
// parts a dot divides. The document is read on nodes that cannot be written through, so a key that is not
// there stays so.
absl::StatusOr<int64_t> Bound(const YAML::Node& document, const std::string& key, int64_t maximum) {
  const std::string path = "runtime.amd." + key;
  YAML::Node node = document;
  for (size_t from = 0; from <= path.size();) {
    const size_t dot = std::min(path.find('.', from), path.size());
    const YAML::Node next = node.IsMap() ? static_cast<const YAML::Node&>(node)[path.substr(from, dot - from)]
                                         : YAML::Node(YAML::NodeType::Undefined);
    node.reset(next.IsDefined() ? next : YAML::Node(YAML::NodeType::Undefined));
    from = dot + 1;
  }
  if (!node.IsScalar())
    return absl::InvalidArgumentError("Missing audio bound: " + path);
  int64_t number = 0;
  try {
    number = node.as<int64_t>();
  } catch (const YAML::Exception&) {
    return absl::InvalidArgumentError("Audio bound is outside its supported range: " + path);
  }
  if (number <= 0 || number > maximum)
    return absl::InvalidArgumentError("Audio bound is outside its supported range: " + path);
  return number;
}
} // namespace

absl::StatusOr<AudioRoute> AudioRouteOf(const NvDsHmAudioConfig& block) {
  if (block.src != SRC_SOURCE_BIN)
    return Unsupported(
        kBuilder,
        ("sound from anything but a camera's own recorded track (src " + std::to_string(block.src) + ", not 2)")
            .c_str());
  if (block.dest != DEST_SINK)
    return Unsupported(
        kBuilder,
        ("sound for anything but the instance's sinks (dest " + std::to_string(block.dest) + ", not 1)").c_str());
  if (block.sink_id != -1)
    return Unsupported(
        kBuilder, ("sound for one sink alone (sink-id " + std::to_string(block.sink_id) + ", not -1)").c_str());
  if (block.source_id > 1)
    return absl::InvalidArgumentError(
        "The audio's source-id names camera " + std::to_string(block.source_id) + ": the cameras are 0 and 1");
  return AudioRoute{block.source_id};
}

absl::Status AddAudioRoute(const NvDsHmAudioConfig& block, std::optional<AudioRoute>* instance) {
  if (!instance)
    return absl::InvalidArgumentError("The audio's route was asked for without a place to keep it");
  if (*instance)
    return Unsupported(kBuilder, "more than one enabled audio block");
  const auto route = AudioRouteOf(block);
  if (!route.ok())
    return route.status();
  *instance = *route;
  return absl::OkStatus();
}

absl::StatusOr<std::optional<AudioRoute>> AudioRouteOfBlocks(const NvDsHmAudioConfig* blocks, size_t count) {
  std::optional<AudioRoute> route;
  for (size_t at = 0; blocks && at < count; ++at) {
    if (!blocks[at].enable)
      continue;
    const auto added = AddAudioRoute(blocks[at], &route);
    if (!added.ok())
      return added;
  }
  return route;
}

absl::StatusOr<GstClockTime> AudioSourceOffset(double frames, int rate_n, int rate_d) {
  if (rate_n <= 0 || rate_d <= 0)
    return absl::InvalidArgumentError(
        "The audio camera's rate is none: " + std::to_string(rate_n) + "/" + std::to_string(rate_d));
  const long double offset = frames * static_cast<long double>(rate_d) * GST_SECOND / rate_n;
  // Not `!(offset < 0)`: an offset that is no number is neither.
  if (!(offset >= 0 && offset < INT64_MAX / 2))
    return absl::InvalidArgumentError("Audio camera start exceeds the supported clock");
  return static_cast<GstClockTime>(std::llround(offset));
}

absl::StatusOr<AudioBounds> ReadAudioBounds(const YAML::Node& document) {
  // A queue's and a frame's samples are stereo floats in memory, which is where their highest count is from.
  const int64_t samples = INT_MAX / (2 * sizeof(float));
  int64_t milliseconds = 0, packet = 0, frame = 0, queue = 0, bitrate = 0;
  const struct {
    const char* key;
    int64_t maximum;
    int64_t* value;
  } bounds[] = {
      {"operation_timeout_ms", INT64_MAX / 1000000, &milliseconds},
      {"audio.maximum_packet_bytes", INT_MAX, &packet},
      {"audio.maximum_frame_samples", samples, &frame},
      {"audio.queue_samples", samples, &queue},
      {"audio.bitrate", INT_MAX, &bitrate},
  };
  for (const auto& bound : bounds) {
    const auto value = Bound(document, bound.key, bound.maximum);
    if (!value.ok())
      return absl::InvalidArgumentError(
          "Invalid Program audio configuration: " + std::string(value.status().message()));
    *bound.value = *value;
  }
  if (queue < frame)
    return absl::InvalidArgumentError("Program audio queue must hold a complete bounded PCM frame");
  AudioBounds result;
  result.operation_timeout_ns = milliseconds * 1000000;
  result.maximum_packet_bytes = static_cast<size_t>(packet);
  result.maximum_frame_samples = static_cast<size_t>(frame);
  result.queue_samples = static_cast<size_t>(queue);
  result.bitrate = static_cast<int>(bitrate);
  return result;
}

} // namespace hm::application::amd
