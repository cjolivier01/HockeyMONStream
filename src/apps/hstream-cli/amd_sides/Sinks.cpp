// The sinks and the audio for AMD, in the one application (deepstream_sinks.h, deepstream_dsfieldmask.h,
// EncoderDimensions.h). Three settings of a launch are kept for the sinks' side that will read them, as
// NVIDIA's side keeps them; every launch gives two of them before it answers `--version`. A window given
// for the render sink changes nothing here: AMD has one sink for a window. Everything else is refused by
// name: no sink bin, no audio branch and no mask bin is made yet.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <atomic>

#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

using hm::application::amd::SayUnsupported;

namespace {
std::atomic<LocalRenderVideo> local_render_video{LocalRenderVideo::kConfigured};
std::atomic<bool> realtime_render_playback{false};
} // namespace

void set_local_render_video(LocalRenderVideo mode) {
  local_render_video = mode;
}

void set_render_playback_realtime(gboolean enabled, gboolean preparing_calibration) {
  realtime_render_playback = enabled && !preparing_calibration;
}

gboolean render_playback_realtime() {
  return realtime_render_playback.load();
}

void prefer_render_sink_for_window(gint64) {}

void destroy_sink_bin(void) {}

gboolean create_demux_sink_bin(guint, NvDsSinkSubBinConfig*, NvDsSinkBin*, guint) {
  SayUnsupported("create_demux_sink_bin", "a sink bin behind a demux");
  return FALSE;
}

gboolean create_sink_bin(guint, NvDsSinkSubBinConfig*, NvDsSinkBin*, guint) {
  SayUnsupported("create_sink_bin", "a bin of its sinks");
  return FALSE;
}

void prepare_webrtc_sinks_for_stop(GstElement*) {
  SayUnsupported("prepare_webrtc_sinks_for_stop", "retiring a browser's transports before a stop");
}

void set_rtsp_audio_sink_ids(const gint*, guint) {
  SayUnsupported("set_rtsp_audio_sink_ids", "sound for its network sinks");
}

GstElement* sink_bin_branch_queue(const NvDsSinkBin*, guint) {
  SayUnsupported("sink_bin_branch_queue", "the queue of a sink's branch");
  return nullptr;
}

GstElement* sink_bin_branch_sink(const NvDsSinkBin*, guint) {
  SayUnsupported("sink_bin_branch_sink", "the sink of a sink's branch");
  return nullptr;
}

GstElement* sink_bin_element(const NvDsSinkBin*) {
  SayUnsupported("sink_bin_element", "the sinks' element");
  return nullptr;
}

GstPad* sink_bin_first_input_pad(const NvDsSinkBin*) {
  SayUnsupported("sink_bin_first_input_pad", "the sinks' first input pad");
  return nullptr;
}

gboolean sink_bin_takes_stitched_canvas(const NvDsSinkBin*) {
  SayUnsupported("sink_bin_takes_stitched_canvas", "asking whether the sinks take the stitched canvas");
  return FALSE;
}

GstElement* sink_bin_tee(const NvDsSinkBin*) {
  SayUnsupported("sink_bin_tee", "the sinks' tee");
  return nullptr;
}

gboolean sink_type_admits_seek(NvDsSinkType, gboolean) {
  SayUnsupported("sink_type_admits_seek", "asking which sinks a seek may run under");
  return FALSE;
}

gboolean start_webrtc_signaling_for_sink(GstElement*, const NvDsSinkEncoderConfig*) {
  SayUnsupported("start_webrtc_signaling_for_sink", "signaling for a browser's sink");
  return FALSE;
}

std::optional<hm::EncoderDimensionLimits> hm::query_encoder_dimensions(GstElement*, bool, guint) {
  SayUnsupported("hm::query_encoder_dimensions", "asking an encoder for the sizes it takes");
  return std::nullopt;
}

gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig*, NvDsDsFieldMaskBin*) {
  SayUnsupported("create_dsfieldmask_bin", "the field mask's bin");
  return FALSE;
}

gboolean create_hmaudio_bin(
    GstBin*,
    const NvDsHmAudioConfig*,
    NvDsHmAudioBin*,
    NvDsSrcParentBin*,
    const NvDsSinkSubBinConfig*,
    NvDsSinkBin*) {
  SayUnsupported("create_hmaudio_bin", "the audio's branches");
  return FALSE;
}

gboolean hmaudio_bin_paced_outputs(
    const NvDsHmAudioBin*,
    gboolean,
    std::vector<GstElement*>*,
    std::vector<GstElement*>*) {
  SayUnsupported("hmaudio_bin_paced_outputs", "the audio's paced outputs");
  return FALSE;
}

gboolean hmaudio_bin_reset_for_seek(NvDsHmAudioBin*) {
  SayUnsupported("hmaudio_bin_reset_for_seek", "resetting the audio for a seek");
  return FALSE;
}

gboolean hmaudio_bin_seek_to_start(NvDsHmAudioBin*, guint64) {
  SayUnsupported("hmaudio_bin_seek_to_start", "seeking the audio to the launch's start");
  return FALSE;
}

guint hmaudio_bin_set_render_muted(NvDsHmAudioBin*, gboolean) {
  SayUnsupported("hmaudio_bin_set_render_muted", "muting the audio it renders");
  return 0;
}
