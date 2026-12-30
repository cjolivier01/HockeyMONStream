// The sound an AMD launch's Program preview plays (MonitorSound.h).
// docs/gpu-backend-one-application-plan.md, unit 28.
#include "src/apps/hstream-cli/amd_sides/MonitorSound.h"

#include <cstring>

#include "hstream/src/libs/common/PacedPlaybackConfig.h"

namespace hm::application::amd {

absl::StatusOr<MonitorSound> ReadMonitorSound(
    const NvDsHmAudioConfig& block,
    const YAML::Node& document,
    const PreviewEnvironment& environment) {
  const auto paced = hm::gst::ReadPacedPlaybackSettings(document);
  if (!paced.ok())
    return paced.status();
  MonitorSound sound;
  // The parser leaves the name ended inside its array; a block that names none leaves it empty.
  sound.device.assign(block.alsa_dest_device, strnlen(block.alsa_dest_device, sizeof(block.alsa_dest_device)));
  sound.muted = environment.muted;
  sound.paced = *paced;
  return sound;
}

std::optional<guint> InstanceOfAudioRecord(const NvDsPipeline& pipeline, const NvDsHmAudioBin* audio) {
  if (!audio)
    return std::nullopt;
  for (guint instance = 0; instance < MAX_SOURCE_BINS; ++instance)
    if (&pipeline.instance_bins[instance].hmaudio_bin == audio)
      return instance;
  return std::nullopt;
}

const NvDsSinkBin* SinksOfAudioRecord(const NvDsPipeline& pipeline, const NvDsHmAudioBin* audio) {
  const std::optional<guint> instance = InstanceOfAudioRecord(pipeline, audio);
  return instance ? &pipeline.instance_bins[*instance].sink_bin : nullptr;
}

} // namespace hm::application::amd
