// The sinks and the audio for AMD, in the one application (deepstream_sinks.h, deepstream_dsfieldmask.h,
// EncoderDimensions.h). Every launch gives the render sink its video and its window before it answers
// `--version`, so neither is refused, and neither changes anything here: AMD has one sink for a window.
// Paced playback is kept, because the seam reads it back.
//
// An instance whose one sink discards (`FAKE`) has its sinks' bin (FakeSinks.h, unit 24): the bin is made,
// what the application asks of a made bin is answered from it, and the run's last record is said when the
// sinks are destroyed (RunRecord.h). Such an instance takes no sound, so its audio's branches are made of
// nothing. Every other sink, a sink bin behind a demux, sound for a sink that takes it and a browser's
// transports are refused by name. The mask's bin is made (unit 25).
// docs/gpu-backend-one-application-plan.md, units 22, 24 and 25.
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <atomic>

#include <cstdio>
#include <string>

#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "src/apps/hstream-cli/amd_sides/FakeSinks.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

using hm::application::amd::SayUnsupported;

namespace {
std::atomic<bool> realtime_render_playback{false};
} // namespace

void set_local_render_video(LocalRenderVideo) {}

void set_render_playback_realtime(gboolean enabled, gboolean preparing_calibration) {
  realtime_render_playback = enabled && !preparing_calibration;
}

gboolean render_playback_realtime() {
  return realtime_render_playback.load();
}

void prefer_render_sink_for_window(gint64) {}

void destroy_sink_bin(void) {
  // The pipeline has stopped: a run whose end reached the sinks says its last record, once, where the
  // stage has not failed. The application stops a failed stage's sources as it stops any other's
  // (stop_pipeline_gracefully), and their end can come out before the pipeline is down.
  hm::application::amd::run::SayComplete(hm::application::amd::StageEndedWell());
}

gboolean create_demux_sink_bin(guint, NvDsSinkSubBinConfig*, NvDsSinkBin*, guint) {
  SayUnsupported("create_demux_sink_bin", "a sink bin behind a demux");
  return FALSE;
}

gboolean create_sink_bin(guint count, NvDsSinkSubBinConfig* configs, NvDsSinkBin* bin, guint index) {
  const absl::Status made = hm::application::amd::MakeFakeSinks(count, configs, bin, index);
  if (made.ok())
    return TRUE;
  // A refusal is its own sentence; anything else names the function it stopped.
  const std::string line =
      (absl::IsUnimplemented(made)
           ? std::string(made.message())
           : "The sinks' bin could not be made: " + std::string(made.message()) + " (create_sink_bin)") +
      "\n";
  std::fputs(line.c_str(), stderr);
  return FALSE;
}

void prepare_webrtc_sinks_for_stop(GstElement*) {
  // No sink this side makes has a browser's transport: nothing is retired.
}

void set_rtsp_audio_sink_ids(const gint*, guint count) {
  // An instance says which of its network sinks take sound before it makes its sinks, and says none where
  // it has no such sink.
  if (count)
    SayUnsupported("set_rtsp_audio_sink_ids", "sound for its network sinks");
}

// What the application asks of an instance's sinks once they are made. A bin that was never made is zeros,
// and each answers for it as for a bin with no branch.
GstElement* sink_bin_branch_queue(const NvDsSinkBin* bin, guint branch) {
  return branch < MAX_SINK_BINS ? bin->sub_bins[branch].queue : nullptr;
}

GstElement* sink_bin_branch_sink(const NvDsSinkBin* bin, guint branch) {
  return branch < MAX_SINK_BINS ? bin->sub_bins[branch].sink : nullptr;
}

GstElement* sink_bin_element(const NvDsSinkBin* bin) {
  return bin->bin;
}

GstPad* sink_bin_first_input_pad(const NvDsSinkBin* bin) {
  for (const NvDsSinkBinSubBin& branch : bin->sub_bins)
    if (branch.sink)
      if (GstPad* pad = gst_element_get_static_pad(branch.sink, "sink"))
        return pad;
  return nullptr;
}

gboolean sink_bin_takes_stitched_canvas(const NvDsSinkBin*) {
  // A sink that discards takes Program's picture alone.
  return FALSE;
}

GstElement* sink_bin_tee(const NvDsSinkBin* bin) {
  return bin->tee;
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

gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin) {
  // The reader of the game's saved rink mask in its bin (unit 25, ProgramBins.h): everything it is made
  // from is in the configuration it is handed.
  return hm::application::amd::Built(
      "create_dsfieldmask_bin", "the field mask's bin", hm::application::amd::BuildFieldMaskBin(config, bin));
}

gboolean create_hmaudio_bin(
    GstBin*,
    const NvDsHmAudioConfig*,
    NvDsHmAudioBin*,
    NvDsSrcParentBin*,
    const NvDsSinkSubBinConfig*,
    NvDsSinkBin* sinks) {
  // The audio's branches end in the instance's sinks. Where every sink that was made discards its
  // pictures, none takes sound, and the branches are made of nothing. Sound for a sink that takes it is not
  // made yet.
  bool discards = sinks && sinks->bin;
  for (guint branch = 0; discards && branch < MAX_SINK_BINS; ++branch) {
    GstElement* sink = sinks->sub_bins[branch].sink;
    if (!sink)
      continue;
    const GstElementFactory* factory = gst_element_get_factory(sink);
    discards = factory && g_strcmp0(GST_OBJECT_NAME(factory), "fakesink") == 0;
  }
  if (discards)
    return TRUE;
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
