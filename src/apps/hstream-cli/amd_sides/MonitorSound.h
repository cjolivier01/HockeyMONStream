#pragma once

#include <gst/gst.h>

#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/deepstream_app.h"
#include "yaml-cpp/yaml.h"

// The sound an AMD launch's Program preview plays. On NVIDIA the audio builder puts a monitor's branch into
// the graph, from the source's audio pads to a device's sink, and the application mutes that sink and paces
// by it. On AMD nothing goes into the graph: Program's preview reads the recorded track of one camera
// itself, beside its pictures, and plays it on a device through its own output (PreviewOutputs.h). What is
// read here is how: the device the block of the configuration names, the bounds of paced playback, and
// whether the sound starts muted.
//
// Which camera's track, and what a block may ask for, is the archives' answer too (AudioRoute.h): one
// track, the recorded one of one of the two cameras, to the instance's sinks.
//
// The application asks the audio's seam by the address of an instance's audio record, and of nothing else
// (hmaudio_bin_set_render_muted). That record stands in an instance of a pipeline beside the instance's
// sinks, so its address says which sinks are meant.
// docs/gpu-backend-one-application-plan.md, unit 28.
namespace hm::application::amd {

// How Program's preview plays the recorded track.
struct MonitorSound {
  // The ALSA device, as the block names it (`alsa-dest-device`); none: the default one.
  std::string device;
  // Whether the sound starts muted: the environment's word (HSTREAM_RENDER_AUDIO_MUTED).
  bool muted = false;
  // `runtime.local_playback` of the document: how a paced preview maps the sound's clock onto its pictures.
  hm::gst::PacedPlaybackSettings paced{};
};

// The monitor's sound of one enabled block. What the document's reader refuses is refused in its words
// (common/PacedPlaybackConfig.h).
absl::StatusOr<MonitorSound> ReadMonitorSound(
    const NvDsHmAudioConfig& block,
    const YAML::Node& document,
    const PreviewEnvironment& environment);

// The instance of `pipeline` whose audio record `audio` is: its place among the pipeline's instances.
// Nothing for an address that is no instance's audio record.
std::optional<guint> InstanceOfAudioRecord(const NvDsPipeline& pipeline, const NvDsHmAudioBin* audio);

// The sinks' record of that instance; null for an address that is no instance's audio record.
const NvDsSinkBin* SinksOfAudioRecord(const NvDsPipeline& pipeline, const NvDsHmAudioBin* audio);

} // namespace hm::application::amd
