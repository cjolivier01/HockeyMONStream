// The sinks and the audio for AMD, in the one application (deepstream_sinks.h, deepstream_dsfieldmask.h,
// EncoderDimensions.h). Every launch gives the render sink its video and its window before it answers
// `--version`, so neither is refused, and neither changes anything here: AMD has one sink for a window.
// Paced playback is kept, because the seam reads it back.
//
// An instance whose one sink discards (`FAKE`) has its sinks' bin (FakeSinks.h, unit 24): the bin is made,
// what the application asks of a made bin is answered from it, and the run's last record is said when the
// sinks are destroyed (RunRecord.h). Such an instance takes no sound, so its audio's branches are made of
// nothing.
//
// An instance with archives (the Program archive, the 4K copy, the mobile copy, the stitched archive) has
// the archives' bin (ArchiveLaunch.h, unit 26): each archive is one of the AMD launcher's outputs behind
// the bin, opened at the run's first picture, or for the stitched archive at its first panorama, and the
// instance's audio puts nothing into the graph: it says which camera's recorded track the archives carry.
// The encoder the configurator asks for by name is the VA H.264 encoder of the launch's device, and its
// sizes are read from the element (EncoderLimits.h). Where the launch draws the game's rink map on its
// archives, the map is loaded when the sinks are made and each output draws it (ArchiveRinkMap.h, unit 31b).
//
// An instance with a render sink has the same bin (unit 28): the render sink's branch is Program's preview
// (PreviewBranch.h), one more of the launcher's outputs, and a sink that discards may stand beside it. The
// preview plays the recorded track the instance's audio names, on the device that block names
// (MonitorSound.h), and the application's mute reaches it by the address of the instance's audio record.
// On a stage whose stream is the panorama, as a launch that only stitches builds, the render sink's branch
// is the stitched monitor (StitchedMonitor.h, unit 29b), with the same sound and the same mute.
//
// A seek runs under the sink that discards and under the render sink (unit 29), and not while the
// process's pause stands. Nor once the stream's end has reached an output that has a place in the run's
// seek (RunSeek.h): the instance's sinks where they hold an output of the launcher's, and a channel. Such
// an output shows its run once. The sink that discards is none: it is a sink of GStreamer's own kind,
// which plays on behind a flush, its bin has no place in the run's seek (FakeSinks.h), and in a run into
// that sink alone a seek behind its end is taken, the end it had said counting no longer (RunRecord.h,
// Sought). Nor while the stitched output is being turned (unit 30c, TurnedOutput.h): from the epoch the
// stitcher was given to the turned output's first frame the stitcher's worker makes that output's rink
// mask, a seek's first picture would wait behind it, and the application ends a run whose seek shows no
// picture in ten seconds. An instance's sound is its sources' own, whatever its sinks: with any other sound the
// application would make its whole pipeline again at a seek, which no AMD side answers for, so the
// audio's builder refuses such a sound for the instance that discards too.
//
// A graph that prepares a stitching calibration and is retired for it (unit 30b; CalibrationRecord.h,
// OutputsOf) has the same sinks, closed: every branch drops its pictures and counts them, no file's place
// is taken, no archive's line is said, no rink map is loaded, and nothing ever opens. The application makes
// the graph again on the same context once the calibration is complete, and that graph's sinks write and
// show. A graph that calibrates and is kept has its sinks open, as a graph that calibrates nothing: its
// first picture comes when its calibration is complete. Program's copy of a ten-bit panorama is prepared
// by the sinks as they go up, for every pipeline of a stage (PanoramaCopy.h).
//
// Every other sink, a sink bin behind a demux and a browser's transports are refused by name. The mask's
// bin is made (unit 25).
//
// The run's last record has one line before it where the run's stitcher dropped pairs under a turn (unit
// 30c): `HSTREAM_AMD_ROTATION status=dropped pairs=N`, as the AMD launcher says it.
// docs/gpu-backend-one-application-plan.md, units 22, 24, 25, 26, 28, 29, 29b, 30b, 30c, 31b, 31f and 31h.
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <atomic>

#include <cstdio>
#include <string>

#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/EncoderLimits.h"
#include "src/apps/hstream-cli/amd_sides/FakeSinks.h"
#include "src/apps/hstream-cli/amd_sides/MonitorSound.h"
#include "src/apps/hstream-cli/amd_sides/PanoramaCopy.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/SelectionWatch.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"
#include "src/apps/hstream-cli/deepstream_app.h"

using hm::application::amd::SayUnsupported;

namespace {
std::atomic<bool> realtime_render_playback{false};
// What the application said of the render sink's video (set_local_render_video): kept for the one thing an
// AMD side reads of it, whether the video is the panorama's own window (unit 31h).
std::atomic<LocalRenderVideo> local_render_video{LocalRenderVideo::kConfigured};

// The sinks of an instance with archives: what the launch gives them is read from the context the bin
// belongs to, that context's resolved document and the launch's device. `open` is whether the graph's
// outputs are (CalibrationRecord.h, OutputsOf): a graph that is retired for the calibration it prepares has
// them closed.
absl::Status MakeArchiveSinksOfTheLaunch(
    guint count,
    NvDsSinkSubBinConfig* configs,
    NvDsSinkBin* bin,
    guint index,
    bool open) {
  using namespace hm::application::amd;
  HmApp* context = ContextOf(bin);
  if (!context)
    return absl::FailedPreconditionError("The archives' sinks were asked for outside the pipeline of a stage");
  const YAML::Node document = context->configurator().config();
  // A rink map on an archive is drawn by the archive's output on its own picture (unit 31b). An instance
  // that writes no archive has none to draw it on (unit 28).
  bool archives = false;
  for (guint at = 0; at < count && at < MAX_SINK_BINS; ++at)
    archives = archives ||
        (configs[at].enable && configs[at].source_id == index && !configs[at].link_to_demux &&
         ArchiveRouteOf(configs[at].type));
  // The game's rink map, where the launch draws one on its archives: loaded once, here, and handed to every
  // output with what the launch gives them (ArchiveRinkMap.h, unit 31b). Only for an instance that writes
  // archives, as the AMD launcher loads its archives' map only where it encodes: the load resolves the map's
  // settings itself, and loads nothing where they turn the map off. An instance that writes none loads no
  // map; its settings are resolved alone, so that settings that do not resolve are refused there too.
  // A closed instance loads none either: the map is the game's, of the calibration the graph is about to
  // make again, and nothing of it is drawn. The graph that replaces this one loads it.
  std::shared_ptr<const ArchiveRinkMap> rink_map;
  if (archives && open) {
    const auto loaded = LoadArchiveRinkMap(document);
    if (!loaded.ok())
      return loaded.status();
    rink_map = *loaded;
  } else if (const auto rink_settings = hm::rink_map::ResolveSettings(document); !rink_settings.ok()) {
    return rink_settings.status();
  }
  auto launch = ReadArchiveLaunch(document);
  if (!launch.ok())
    return launch.status();
  launch->device.rink_map = rink_map;
  // Program's picture as the cropper makes it, at the rate the pairs are counted at.
  const HmPlayCropperConfig& cropper = context->config.hmplaycropper_config;
  const NvDsSourceConfig& camera = context->config.multi_source_config[0];
  launch->program = {
      static_cast<int>(cropper.output_width),
      static_cast<int>(cropper.output_height),
      camera.camera_fps_n,
      camera.camera_fps_d};
  // Which channel a render sink of this instance is: Program's, or on a stage whose stream is the panorama
  // the stitched monitor's (unit 29b).
  launch->render_sinks = RenderSinksChannel(context->config);
  // The panorama's own window (unit 31h): the application says so where its line is the panorama's and
  // names no window of a desktop's. The stitched monitor then has the size the render sink's section names.
  launch->panoramas_window = local_render_video.load() == LocalRenderVideo::kCalibrationWindow;
  const auto node = hm::gpu::VaOutputPool::RenderNodeForDevice(launch->device.device);
  if (!node.ok())
    return node.status();
  launch->encoders = DeviceArchiveEncoders(*node);
  launch->closed = !open;
  // Program's copy of a ten-bit panorama, where the context's stitcher bin makes one: asked as the sinks go
  // up, when that bin stands. The context outlives its pipelines, and the record is read on the thread that
  // changes the pipeline's state, which is the one that builds it.
  launch->going_up = [stitcher = &context->pipeline.hmstitcher_bin] { return PreparePanoramaCopy(*stitcher); };
  // The AMD launcher's own bitrate key, where it decides an archive's bitrate: written into the sink before
  // the archive's settings are made of it, or refused as the launcher's output refuses a number its encoder
  // does not take (ArchiveBitrate.h, unit 31b).
  if (const auto keyed = WriteLaunchersBitrates(count, configs, index, launch->encoders); !keyed.ok())
    return keyed.status();
  const absl::Status made = MakeLaunchArchiveSinks(count, configs, bin, index, *launch, TheArchiveRun());
  // The map stays with the sinks' element, which installs its players as it goes up (unit 31b).
  if (made.ok())
    KeepArchiveRinkMap(bin->bin, rink_map, launch->device.device, TheRinkMapInstall(bin));
  return made;
}
} // namespace

void set_local_render_video(LocalRenderVideo mode) {
  local_render_video = mode;
}

void set_render_playback_realtime(gboolean enabled, gboolean preparing_calibration) {
  realtime_render_playback = enabled && !preparing_calibration;
  // The two words are also what says which record the graph the application makes next has
  // (CalibrationRecord.h): the sources' side reads them when it begins that graph's run.
  hm::application::amd::calibration::SinksWereTold(enabled != FALSE, preparing_calibration != FALSE);
}

gboolean render_playback_realtime() {
  return realtime_render_playback.load();
}

void prefer_render_sink_for_window(gint64) {}

void destroy_sink_bin(void) {
  // The pipeline has stopped: a run whose end reached the sinks says its last record, once, where the
  // stage has not failed. The application stops a failed stage's sources as it stops any other's
  // (stop_pipeline_gracefully), and their end can come out before the pipeline is down. What was kept of
  // an instance's archives is forgotten. Nothing here can fail a run: its status is said already. The
  // pairs the run's stitcher dropped under a turn are said with the last record, ahead of it: the watch
  // that counted them stands until the sources are let go, which the application does after this.
  const auto turned = hm::application::amd::turned::OfTheRun();
  hm::application::amd::run::SayComplete(
      hm::application::amd::StageEndedWell(), turned ? turned->DroppedRecord() : std::string());
  hm::application::amd::ForgetLaunchArchiveSinks();
}

gboolean create_demux_sink_bin(guint, NvDsSinkSubBinConfig*, NvDsSinkBin*, guint) {
  SayUnsupported("create_demux_sink_bin", "a sink bin behind a demux");
  return FALSE;
}

gboolean create_sink_bin(guint count, NvDsSinkSubBinConfig* configs, NvDsSinkBin* bin, guint index) {
  // An instance with an archive or a render sink is the archives'; any other is the sink's that discards,
  // which refuses every other type by name. The passes of a mask of a selected time have one such sink by
  // the application's own shaping (unit 30a). A graph that calibrates with an archive or a render sink on
  // it has the archives' sinks (unit 30b): closed where the graph is retired for its calibration and made
  // again, open where the application keeps it, by the record the sources' side said when it began the
  // graph (CalibrationRecord.h, OutputsOf).
  // A player scan's graph discards (unit 31f): a graph is a scan's only with the one sink that discards
  // which the application's shaping of a scan's line leaves it, so this refusal has no launch to meet.
  using hm::application::amd::calibration::Record;
  const bool writes_or_shows = bin && hm::application::amd::HasArchiveSink(count, configs, index);
  const Record record = hm::application::amd::calibration::RecordOfTheGraph();
  const hm::application::amd::calibration::Outputs outputs = hm::application::amd::calibration::OutputsOf(record);
  const absl::Status made = writes_or_shows && record == Record::kScans
      ? hm::application::amd::Unsupported("create_sink_bin", "an archive or a preview on a player scan's graph")
      : writes_or_shows ? MakeArchiveSinksOfTheLaunch(count, configs, bin, index, outputs.open)
                        : hm::application::amd::MakeFakeSinks(count, configs, bin, index);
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

gboolean sink_bin_takes_stitched_canvas(const NvDsSinkBin* bin) {
  // A sink that discards takes Program's picture alone; the archives' bin says whether it has the pad.
  return hm::application::amd::ArchiveSinksTakeStitchedCanvas(bin);
}

GstElement* sink_bin_tee(const NvDsSinkBin* bin) {
  return bin->tee;
}

gboolean sink_type_admits_seek(NvDsSinkType type, gboolean private_browser) {
  // A seek runs in a run that writes nothing: under a render sink, as on NVIDIA, and under the sink that
  // discards, as in the AMD launcher, which NVIDIA's side does not admit: a difference the two backends
  // keep. No sink that encodes admits one, and no browser's session is played on AMD.
  const int kind = static_cast<int>(type);
  if (private_browser || (kind != hm::sink_schema::kFake && kind != hm::sink_schema::kRender))
    return FALSE;
  // A graph that prepares a stitching calibration takes no seek (unit 30a). A pass and a graph that is made
  // again are retired when their calibration is complete, and a seek is taken again in the graph that
  // replaces them. A graph that is kept takes one from its first picture on: until then its stitcher's
  // worker holds the pairs a seek's flush would have to pass, and that picture is the calibration's end.
  using hm::application::amd::calibration::Record;
  const Record record = hm::application::amd::calibration::RecordOfTheGraph();
  if (record == Record::kPrepares || (record == Record::kKept && hm::application::amd::run::PicturesOut() == 0)) {
    std::fputs("A seek is not taken in a graph that calibrates its stitching\n", stderr);
    return FALSE;
  }
  // Nor does a player scan's graph (unit 31f): a scan samples its recording in the order of its frames and
  // ends itself at its last sample, and the shared scan fails on a timeline that goes back. The AMD
  // launcher's scan takes no command at all.
  if (record == Record::kScans) {
    std::fputs("A seek is not taken in a player scan's graph\n", stderr);
    return FALSE;
  }
  // Nor while the scoreboard's selection is pending (SelectionWatch.h, unit 30d): the selector's page is
  // open, or the first picture of a launch that asks for the corners there is still owed. The shared cropper
  // holds its process lock for as long as its operator takes, a seek's flush would wait for that lock, and
  // the application would say the seek failed when its own time ran out and end the run once the operator
  // had answered. The AMD launcher refuses such a seek too, in a word of its own.
  using hm::application::amd::SelectionWatch;
  if (const char* why =
          SelectionWatch::WhyNoSeek(SelectionWatch::OfTheRun().Now(hm::application::amd::run::PicturesOut()))) {
    std::fputs(why, stderr);
    return FALSE;
  }
  // While the process's pause stands the cameras are held, and a seek's new source would be held with
  // them until its seek ran out. This question is the one place a seek can be turned down, and its answer
  // has one word for every reason: why is said here, once a seek, because the application asks no further
  // sink once one has answered no.
  if (hm::application::amd::RunPause::OfTheRun().Paused()) {
    std::fputs("A seek is not taken while the process is paused: the cameras are held until it goes on\n", stderr);
    return FALSE;
  }
  // Nor once the stream's end has reached an output that has a place in the run's seek (RunSeek.h): one
  // of the launcher's outputs, behind the instance's sinks or behind a channel. The application takes a
  // seek for as long as its pipeline plays, and the source ends its stream by itself; such an output shows
  // its run once, and a seek that began behind its end would fail a run that is ending in order. A run
  // into the sink that discards alone has no such output, and a seek behind that sink's end is taken.
  if (hm::application::amd::RunSeek::OfTheRun().EndAtAParty()) {
    std::fputs("A seek is not taken once the stream's end has reached an output: the run is ending\n", stderr);
    return FALSE;
  }
  // Nor while the stitched output is being turned (unit 30c): the stitcher was given an epoch of another
  // output, and that output's first frame has not left it. Its worker makes the output's rink mask until
  // then, and the first picture of a seek's new place would wait behind the mask.
  if (const auto turned = hm::application::amd::turned::OfTheRun(); turned && turned->Pending()) {
    std::fputs(
        "A seek is not taken while the stitched output is being turned: the turned output's first frame has not "
        "left the stitcher\n",
        stderr);
    return FALSE;
  }
  return TRUE;
}

gboolean start_webrtc_signaling_for_sink(GstElement*, const NvDsSinkEncoderConfig*) {
  SayUnsupported("start_webrtc_signaling_for_sink", "signaling for a browser's sink");
  return FALSE;
}

std::optional<hm::EncoderDimensionLimits> hm::query_encoder_dimensions(GstElement* encoder, bool hevc, guint) {
  // The element is the launch's device's own (hm::factories::H264ArchiveEncoder names it by its render
  // node), so the device's number is not asked again. An archive's encoder takes DMA buffers of NV12, and
  // of P010 for HEVC, which is written at ten bits. Nothing for an element that names no such size.
  return hm::application::amd::EncoderSizes(encoder, hevc);
}

gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin) {
  // The reader of the game's saved rink mask in its bin (unit 25, ProgramBins.h): everything it is made
  // from is in the configuration it is handed.
  return hm::application::amd::Built(
      "create_dsfieldmask_bin", "the field mask's bin", hm::application::amd::BuildFieldMaskBin(config, bin));
}

gboolean create_hmaudio_bin(
    GstBin*,
    const NvDsHmAudioConfig* config,
    NvDsHmAudioBin*,
    NvDsSrcParentBin*,
    const NvDsSinkSubBinConfig*,
    NvDsSinkBin* sinks) {
  // An instance with archives or a preview: nothing goes into the graph, and the camera whose recorded
  // track its outputs carry is kept for them. Program's preview plays that track: on the device this block
  // names, by the document's bounds of paced playback, muted from the start where the environment says so.
  if (config && sinks && hm::application::amd::HasLaunchArchiveSinks(sinks)) {
    using namespace hm::application::amd;
    std::optional<MonitorSound> monitor;
    if (HasLaunchPreview(sinks)) {
      HmApp* context = ContextOf(sinks);
      if (!context)
        return Built(
            "create_hmaudio_bin",
            "the preview's sound",
            absl::FailedPreconditionError("The audio was asked for outside the pipeline of a stage"));
      const auto environment = ReadPreviewEnvironment();
      if (!environment.ok())
        return Built("create_hmaudio_bin", "the preview's sound", environment.status());
      auto sound = ReadMonitorSound(*config, context->configurator().config(), *environment);
      if (!sound.ok())
        return Built("create_hmaudio_bin", "the preview's sound", sound.status());
      monitor = std::move(*sound);
    }
    return Built("create_hmaudio_bin", "the archives' sound", RouteLaunchAudio(*config, sinks, monitor));
  }
  // A sound that is not the sources' own is refused for every instance: above by the launch's route
  // (AudioRoute.h), and here for every other instance, the one that discards among them. The application
  // replaces its sources at a seek only where every sound is the sources' own; with any other it makes its
  // whole pipeline again, which no AMD side answers for. So no launch that could ask for that seek is built.
  // The application's rule takes a sound that is switched off for the sources' own, whatever source it
  // names. Such a sound never comes here: the builder is asked for a sound that is switched on alone
  // (create_pipeline of deepstream_app.cpp asks it under the section's `enable`), so `src` is all there is
  // to read.
  if (config && config->src != SRC_SOURCE_BIN) {
    SayUnsupported(
        "create_hmaudio_bin",
        ("sound from anything but a camera's own recorded track (src " + std::to_string(config->src) + ", not 2)")
            .c_str());
    return FALSE;
  }
  // The audio's branches end in the instance's sinks. Where every sink that was made discards its
  // pictures, none takes sound, and the branches are made of nothing.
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

// What the application asks of an instance's audio bin. No AMD instance has one: the builder puts nothing
// into the graph, and each answers as the seam says for an instance without an audio bin. An archive's
// sound is read by the archive's own output, beside the graph.
gboolean hmaudio_bin_paced_outputs(
    const NvDsHmAudioBin*,
    gboolean,
    std::vector<GstElement*>*,
    std::vector<GstElement*>*) {
  // Nothing in the bin plays on a device or feeds a browser: nothing is appended.
  return FALSE;
}

gboolean hmaudio_bin_reset_for_seek(NvDsHmAudioBin*) {
  // Nothing to reset.
  return TRUE;
}

gboolean hmaudio_bin_seek_to_start(NvDsHmAudioBin*, guint64) {
  // Nothing to seek: an archive's output starts its track where the cameras begin (AudioRoute.h).
  return TRUE;
}

guint hmaudio_bin_set_render_muted(NvDsHmAudioBin* audio, gboolean muted) {
  // The application asks by the address of an instance's audio record, which stands beside the
  // instance's sinks: where those have Program's preview and it plays the instance's sound, that one
  // branch takes the mute. No other AMD instance plays sound on a device.
  using namespace hm::application::amd;
  HmApp* context = ContextOf(audio);
  if (!context)
    return 0;
  const NvDsSinkBin* sinks = SinksOfAudioRecord(context->pipeline, audio);
  return sinks ? MuteLaunchPreview(sinks, muted != FALSE) : 0;
}
