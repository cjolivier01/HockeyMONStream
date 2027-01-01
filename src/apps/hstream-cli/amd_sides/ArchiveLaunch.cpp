// The archives of an AMD instance, from the launch to the outputs (ArchiveLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"

#include <gst/video/video.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"

namespace hm::application::amd {
namespace {
constexpr char kBuilder[] = "create_sink_bin";

// One archive between the making of the sinks and the run's first picture.
struct Waiting {
  // A Program archive's settings. The stitched archive's as they were tried with Program's picture: its
  // own are made of `sink` at the first panorama.
  ArchiveSettings settings;
  ArchiveFile file;
  // The archive's sink, as the application parsed it: the stitched archive's settings are made of it. Its
  // file's name is `settings.path`.
  NvDsSinkSubBinConfig sink;
};

// What is kept of one instance's archives. The bin's openers hold it as well, so it lasts as long as
// either does.
struct Instance {
  ArchiveLaunch launch;
  ArchiveRun run;
  std::mutex mutex;
  // By the sink's place in the configuration; an archive leaves when its output takes its file.
  std::map<guint, Waiting> waiting;
  std::optional<AudioRoute> route;
  // Program's preview, for an instance with a render sink: the sink's place, the element of the preview's
  // channel, which is the branch's bin, and how the preview plays the instance's sound.
  std::optional<guint> preview_place;
  std::shared_ptr<GstElement> preview_channel;
  std::optional<MonitorSound> monitor;
  // The size of the panorama's own window, where the launch asked for one and the render sink's section
  // names it (unit 31h): the stitched monitor's picture.
  std::optional<std::pair<int, int>> panoramas_window;
  // The instance's place in the process's pause (RunPause.h), or 0 before it has one.
  uint64_t party = 0;
  // Its place in the run's seek (RunSeek.h), or 0 before it has one: read on the thread that brings a
  // picture.
  std::atomic<uint64_t> seek_party{0};
};

// Asked from the thread that builds or destroys a graph.
std::mutex instances_mutex;
std::map<const NvDsSinkBin*, std::shared_ptr<Instance>> instances;

// A launch that fails in a builder after its sinks never destroys them: the application's cleanup of a
// pipeline is in place only once its main loop is made, so where create_pipeline fails it ends with the
// pipeline as it stands, and destroy_sink_bin is not asked. What waits then is forgotten as the process
// ends: a file the launch made that no output took goes, and nothing else. That is main's return, on the
// application's main thread, of a pipeline that never played: no output has a file then, and nothing
// writes. A process that ends without its exit handlers (a kill, an abort, _exit) leaves the empty file,
// which the next launch takes. Defined behind the two it uses, so that it goes before them.
struct AtTheProcessEnd {
  ~AtTheProcessEnd() {
    ForgetLaunchArchiveSinks();
  }
} at_the_process_end;

// A file this launch made goes again where no output wrote into it, and one it found stays: a managed
// run's reserved file is the application's.
void Remove(const std::filesystem::path& made) {
  std::error_code ignored;
  std::filesystem::remove(made, ignored);
}

// The archives no output took: a launch that is turned down, or that ends before its first picture, leaves
// no empty file of its own. The files close where the caller lets go of them.
void Undo(const std::map<guint, Waiting>& unopened) {
  for (const auto& [place, archive] : unopened)
    if (archive.file.created())
      Remove(archive.file.path());
}

// An output that could not be opened took its file with it, and has closed it: `made` is the path of one
// this launch made, which goes again.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> Opened(
    absl::StatusOr<std::unique_ptr<ArchiveOutput>> output,
    const std::optional<std::filesystem::path>& made) {
  if (!output.ok() && made)
    Remove(*made);
  return output;
}

// The path of a file this launch made; nothing for one it found.
std::optional<std::filesystem::path> Made(const ArchiveFile& file) {
  return file.created() ? std::optional<std::filesystem::path>(file.path()) : std::nullopt;
}

// The recorded track the instance's archives carry: the camera's chapters, and where its track stands at
// the pair clock's zero.
// A route is given only where the launch's bounds for the sound stand (RouteLaunchAudio).
absl::StatusOr<ArchiveSound> Sound(const Instance& instance, const AudioRoute& route) {
  const auto recording = instance.run.recording();
  if (!recording || recording->chapters[route.camera].empty())
    return absl::FailedPreconditionError(
        "The run's record has no recording of camera " + std::to_string(route.camera) +
        ", whose sound the archives carry");
  // The frames the camera was started ahead by, at its own rate. A launch that gave no positions started
  // no camera ahead, and for no camera's sound.
  const run::Positions positions = instance.run.positioned().value_or(run::Positions{0, {0.0, 0.0}, 2});
  if (positions.audio_source < 2 && positions.audio_source != route.camera)
    return absl::FailedPreconditionError(
        "The audio block names camera " + std::to_string(route.camera) + " and the sources were started for camera " +
        std::to_string(positions.audio_source) + "'s sound");
  const double frames = positions.frame_offsets[route.camera];
  const auto [rate_n, rate_d] = recording->rates[route.camera];
  const auto offset = AudioSourceOffset(frames, rate_n, rate_d);
  if (!offset.ok())
    return offset.status();
  return ArchiveSound{*instance.launch.audio, recording->chapters[route.camera], *offset};
}

// What every output of the instance is opened with at the run's first picture, and the archive that
// waited at `place`.
struct Opening {
  ArchiveClock clock;
  std::optional<ArchiveSound> sound;
  Waiting archive;
};

absl::StatusOr<Opening> Begin(Instance& instance, guint place) {
  const auto first = instance.run.first();
  if (!first)
    return absl::FailedPreconditionError("The run's first pair is not known at its first picture");
  // An archive is encoded in the cameras' colorimetry, which is one: the AMD launcher's rule and words.
  if (!gst_video_colorimetry_is_equal(&first->cameras[0].colorimetry, &first->cameras[1].colorimetry))
    return absl::FailedPreconditionError("Camera colorimetry differs");
  const ArchiveClock clock{
      instance.launch.program.rate_n, instance.launch.program.rate_d, first->cameras[0].colorimetry, first->time};
  std::optional<AudioRoute> route;
  {
    std::lock_guard<std::mutex> lock(instance.mutex);
    route = instance.route;
  }
  std::optional<ArchiveSound> sound;
  if (route) {
    auto track = Sound(instance, *route);
    if (!track.ok())
      return track.status();
    sound = std::move(*track);
  }
  // The archive leaves last, when nothing above can turn its opening down any more: one that stays waits
  // on with its file, for the sinks' end.
  std::lock_guard<std::mutex> lock(instance.mutex);
  auto waited = instance.waiting.extract(place);
  if (waited.empty())
    return absl::InternalError("No archive waits for the sink at place " + std::to_string(place));
  return Opening{clock, std::move(sound), std::move(waited.mapped())};
}

// The output of the Program archive at `place`, at the run's first picture.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> Open(
    Instance& instance,
    guint place,
    GstElement* handoff,
    ArchivePictureTaken taken) {
  auto opening = Begin(instance, place);
  if (!opening.ok())
    return opening.status();
  const auto made = Made(opening->archive.file);
  return Opened(
      instance.run.open_program(
          opening->archive.settings,
          std::move(opening->archive.file),
          instance.launch.device,
          opening->clock,
          opening->sound,
          handoff,
          std::move(taken)),
      made);
}

// The output of the render sink's preview, at the run's first picture: Program's, or on a launch that only
// stitches the stitched monitor's (unit 29b).
absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenPreview(
    Instance& instance,
    GstElement* handoff,
    ArchivePictureTaken taken) {
  const auto first = instance.run.first();
  if (!first)
    return absl::FailedPreconditionError("The run's first pair is not known at its first picture");
  // A preview is drawn in the cameras' colorimetry, which is one, as an archive is encoded in it.
  if (!gst_video_colorimetry_is_equal(&first->cameras[0].colorimetry, &first->cameras[1].colorimetry))
    return absl::FailedPreconditionError("Camera colorimetry differs");
  const auto preview = instance.run.preview();
  if (!preview.ok())
    return preview.status();
  std::optional<AudioRoute> route;
  std::optional<MonitorSound> monitor;
  std::shared_ptr<GstElement> channel;
  {
    std::lock_guard<std::mutex> lock(instance.mutex);
    route = instance.route;
    monitor = instance.monitor;
    channel = instance.preview_channel;
  }
  const ArchiveSource& program = instance.launch.program;
  // Which channel the render sink is says what its output shows (unit 29b, StitchedMonitor.h): Program's
  // picture, or for the stitched monitor the panorama as it stands at the sinks; and what the output is
  // called where it cannot be opened.
  const auto shown = RenderSinksPictureOf(instance.launch.render_sinks, channel.get(), program.width, program.height);
  if (!shown.ok())
    return shown.status();
  const std::string words = RenderSinksOutputWords(shown->channel);
  // The stitched monitor in the panorama's own window has the size the launch asked that window to have
  // (unit 31h); every other preview the one the desktop's bounds give its picture.
  const auto settings = ResolvePreviewOutput(
      preview->launch,
      shown->channel,
      shown->width,
      shown->height,
      program.rate_n,
      program.rate_d,
      preview->window,
      preview->display,
      shown->channel.picture == PreviewPicture::kMonitor ? instance.panoramas_window : std::nullopt);
  if (!settings.ok())
    return settings.status();
  if (!channel)
    return absl::InternalError(words + " has no channel");
  // The recorded track the instance's archives carry, played on the device its block names. A launch at
  // normal speed paces the preview by that sound.
  std::optional<PreviewSound> sound;
  if (route) {
    if (!monitor)
      return absl::FailedPreconditionError(words + " plays the instance's sound and was given no device");
    auto track = Sound(instance, *route);
    if (!track.ok())
      return track.status();
    sound = PreviewSound{
        std::move(*track),
        monitor->device,
        monitor->muted,
        preview->launch.realtime ? std::optional<hm::gst::PacedPlaybackSettings>(monitor->paced) : std::nullopt};
  }
  auto output = instance.run.open_preview(
      *settings,
      PreviewClock{first->cameras[0].colorimetry, first->time},
      sound,
      preview->rink_map,
      handoff,
      TakenByBoth(channel.get(), std::move(taken)));
  if (!output.ok())
    return output.status();
  if (!*output)
    return absl::InternalError("its opener made none");
  // At a seek the output is told the first pair of the place the seek came to, which the run's record
  // knows by then: a new run of pairs has a first pair of its own.
  return ProgramPreviewBranch(
      channel.get(), std::move(*output), [first = instance.run.first]() -> std::optional<GstClockTime> {
        const auto pair = first();
        return pair ? std::optional<GstClockTime>(pair->time) : std::nullopt;
      });
}

// The output of the stitched archive at `place`, at the run's first panorama, whose caps `caps` are.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenStitched(
    Instance& instance,
    guint place,
    const GstCaps* caps,
    ArchivePictureTaken taken) {
  // The caps are the ones the panorama's pad has: there, and fixed.
  GstVideoInfo panorama;
  gst_video_info_init(&panorama);
  if (!gst_video_info_from_caps(&panorama, caps))
    return absl::InvalidArgumentError("The stitched archive was given a panorama whose caps are no picture's");
  // The archive is ten-bit HEVC and takes the stitcher's ten-bit panorama, which is blue first: an
  // eight-bit one would be encoded without the precision its stream claims.
  if (GST_VIDEO_INFO_FORMAT(&panorama) != GST_VIDEO_FORMAT_BGR10A2_LE)
    return Unsupported(
        kBuilder,
        (std::string("a stitched archive from a panorama that is not the stitcher's ten-bit one (") +
         gst_video_format_to_string(GST_VIDEO_INFO_FORMAT(&panorama)) + ", not BGR10A2_LE)")
            .c_str());
  auto opening = Begin(instance, place);
  if (!opening.ok())
    return opening.status();
  // The archive's own settings, of the panorama as it is. Its file is the one that was opened for it: the
  // sink's own name for it is the application's to change meanwhile.
  NvDsSinkSubBinConfig sink = opening->archive.sink;
  const std::string path = opening->archive.settings.path.string();
  sink.encoder_config.output_file_path = const_cast<gchar*>(path.c_str());
  const ArchiveSource source{
      panorama.width, panorama.height, instance.launch.program.rate_n, instance.launch.program.rate_d};
  const auto settings =
      ResolveArchiveSettings(sink, source, instance.launch.encoders, instance.launch.default_keyframe_interval);
  if (!settings.ok()) {
    // No output is asked for: the archive waits on with its file, for the sinks' end.
    std::lock_guard<std::mutex> lock(instance.mutex);
    instance.waiting.emplace(place, std::move(opening->archive));
    return settings.status();
  }
  g_print("%s\n", ArchiveRecord(*settings).c_str());
  const auto made = Made(opening->archive.file);
  return Opened(
      instance.run.open_stitched(
          *settings,
          std::move(opening->archive.file),
          instance.launch.device,
          opening->clock,
          opening->sound,
          {panorama.width, panorama.height},
          instance.launch.pending_events,
          std::move(taken)),
      made);
}
} // namespace

absl::StatusOr<ArchiveLaunch> ReadArchiveLaunch(const YAML::Node& document) {
  const auto amd = hm::program::ResolveAmdProgramSettings(document);
  if (!amd.ok())
    return amd.status();
  const auto interval = DefaultKeyframeInterval(document);
  if (!interval.ok())
    return interval.status();
  ArchiveLaunch launch;
  launch.device = {
      amd->gpu_id,
      amd->output_pool_frames,
      amd->operation_timeout_ns,
      amd->cancellation_poll_ns,
      amd->maximum_encoded_packet_bytes,
      amd->compressed_queues.output};
  // The AMD launcher's count for a Program output's element: the events of a stream's start, and one for
  // each pair the reader may hold.
  launch.pending_events = 8 + amd->reader_queue_frames;
  launch.default_keyframe_interval = *interval;
  launch.audio = ReadAudioBounds(document);
  return launch;
}

ArchiveRun TheArchiveRun() {
  return {
      run::First,
      run::Positioned,
      run::Recording,
      run::PictureOut,
      run::EndOut,
      OpenProgramArchive,
      OpenStitchedArchive,
      ProgramPreviewChannelOfTheRun,
      ProgramPreviewOfTheRun,
      OpenPreviewOutput};
}

bool HasArchiveSink(guint count, const NvDsSinkSubBinConfig* configs, guint index) {
  for (guint at = 0; configs && at < count && at < MAX_SINK_BINS; ++at)
    if (configs[at].enable && configs[at].source_id == index && !configs[at].link_to_demux &&
        (ArchiveRouteOf(configs[at].type) || static_cast<int>(configs[at].type) == hm::sink_schema::kRender))
      return true;
  return false;
}

absl::Status MakeLaunchArchiveSinks(
    guint count,
    NvDsSinkSubBinConfig* configs,
    NvDsSinkBin* bin,
    guint index,
    const ArchiveLaunch& launch,
    ArchiveRun run) {
  if (!configs || !bin)
    return absl::InvalidArgumentError("The archive sinks were asked for without their configuration or their place");
  if (!run.open_program || !run.first || !run.positioned || !run.recording)
    return absl::InvalidArgumentError("The archive sinks were asked for without the run they open their outputs from");
  // Every archive's settings first: nothing is opened for a configuration that is refused. The stitched
  // archive's are tried with Program's picture in the panorama's place: what they refuse of any picture
  // is refused now, and the panorama's own are made when it comes.
  struct Resolved {
    guint place;
    ArchiveSettings settings;
    bool stitched;
  };
  std::vector<Resolved> archives;
  std::optional<guint> preview_place;
  std::optional<std::pair<int, int>> panoramas_window;
  for (guint at = 0; at < count && at < MAX_SINK_BINS; ++at) {
    const NvDsSinkSubBinConfig& config = configs[at];
    if (!config.enable || config.source_id != index || config.link_to_demux)
      continue;
    const auto route = ArchiveRouteOf(config.type);
    if (!route) {
      // The render sink is Program's preview: the first one, and the bin's builder refuses a second. Any
      // other type is the bin's builder's to take or to refuse.
      if (static_cast<int>(config.type) == hm::sink_schema::kRender && !preview_place) {
        if (!run.preview_channel || !run.preview || !run.open_preview)
          return absl::InvalidArgumentError("The render sink was asked for without the run its preview opens from");
        preview_place = at;
        // The panorama's own window (unit 31h): its size, where the render sink's section names one.
        if (launch.panoramas_window && config.render_config.width > 0 && config.render_config.height > 0)
          panoramas_window = std::pair<int, int>(config.render_config.width, config.render_config.height);
      }
      continue;
    }
    if (*route == ArchiveRoute::kStitched && !run.open_stitched)
      return absl::InvalidArgumentError("The stitched archive was asked for without the run it opens its output from");
    auto settings = ResolveArchiveSettings(config, launch.program, launch.encoders, launch.default_keyframe_interval);
    if (!settings.ok())
      return settings.status();
    archives.push_back({at, std::move(*settings), *route == ArchiveRoute::kStitched});
  }
  auto instance = std::make_shared<Instance>();
  instance->launch = launch;
  instance->run = std::move(run);
  instance->preview_place = preview_place;
  instance->panoramas_window = panoramas_window;
  // Then each file, where the application named it. A closed launch takes no file's place and says no
  // archive's line: its settings were resolved above for what they refuse, and that is all of it.
  std::map<guint, Waiting> opened;
  std::vector<std::string> records;
  if (launch.closed)
    archives.clear();
  for (auto& [place, settings, stitched] : archives) {
    auto file = ArchiveFile::Open(settings.path);
    if (!file.ok()) {
      Undo(opened);
      return file.status();
    }
    if (!stitched)
      records.push_back(ArchiveRecord(settings));
    opened.emplace(place, Waiting{std::move(settings), std::move(*file), configs[place]});
  }

  ArchiveSinksOutputs outputs;
  outputs.closed = launch.closed;
  outputs.going_up = launch.going_up;
  outputs.pending_events = launch.pending_events;
  // What the bin calls the render sink's output where it fails: Program's preview, or the stitched monitor
  // by its own name (unit 29b).
  outputs.preview_words = RenderSinksOutputWords(launch.render_sinks);
  outputs.open_program = [instance](guint place, GstElement* handoff, ArchivePictureTaken taken) {
    return instance->preview_place && *instance->preview_place == place
        ? OpenPreview(*instance, handoff, std::move(taken))
        : Open(*instance, place, handoff, std::move(taken));
  };
  if (preview_place)
    outputs.preview_branch = [instance](guint, const char* name) -> GstElement* {
      // The branch's bin is the preview's channel. The instance keeps it by a reference of its own: the
      // output is lent to it, and the application's record of the element is not read for that.
      GstElement* channel = instance->run.preview_channel(name);
      if (!channel)
        return nullptr;
      std::lock_guard<std::mutex> lock(instance->mutex);
      instance->preview_channel = std::shared_ptr<GstElement>(
          GST_ELEMENT(gst_object_ref(channel)), [](GstElement* held) { gst_object_unref(held); });
      return channel;
    };
  outputs.open_stitched = [instance](guint place, const GstCaps* panorama, ArchivePictureTaken taken) {
    return OpenStitched(*instance, place, panorama, std::move(taken));
  };
  outputs.pair_out = [instance](uint64_t, GstClockTime timestamp) {
    if (instance->run.picture_out)
      instance->run.picture_out(timestamp);
  };
  outputs.end_out = [instance] {
    if (instance->run.end_out)
      instance->run.end_out();
  };
  // Every Program picture asks whether it is the first of the place a seek came to (RunSeek.h): one load
  // a picture in a run that does not seek.
  outputs.first_of_a_place = [instance] {
    const uint64_t party = instance->seek_party.load(std::memory_order_acquire);
    return party != 0 && RunSeek::OfTheRun().TakeFirst(party);
  };
  const absl::Status made = MakeArchiveSinks(count, configs, bin, index, std::move(outputs));
  if (!made.ok()) {
    Undo(opened);
    return made;
  }
  {
    std::lock_guard<std::mutex> lock(instance->mutex);
    instance->waiting = std::move(opened);
  }
  // The instance takes its place in the process's pause, behind the sources: its outputs are paused once
  // the cameras are held. The party keeps the sinks' element by a reference of its own until it leaves:
  // the application's record of the element is not to be read while a pipeline goes down. An instance made
  // while the process is paused opens no output before the resume.
  const std::shared_ptr<GstElement> sinks(
      GST_ELEMENT(gst_object_ref(bin->bin)), [](GstElement* held) { gst_object_unref(held); });
  RunPause::Party party;
  party.rank = RunPause::Rank::kOutput;
  party.pause = [sinks] { return PauseArchiveSinks(sinks.get(), true); };
  party.resume = [sinks]() -> absl::Status { return PauseArchiveSinks(sinks.get(), false).status(); };
  const uint64_t joined = RunPause::OfTheRun().Join(std::move(party));
  // And its place in the run's seek (RunSeek.h): its outputs begin a seek before the graph is flushed, and
  // the bin counts from nought again once the flush is over. The run does not go on without it: Program's
  // preview carries the pace and the sound. An instance with an archive joins as any other and meets no
  // seek: the application seeks in no run that writes.
  RunSeek::Party seeks;
  seeks.begin = [sinks](uint32_t sequence) { return BeginArchiveSinksSeek(sinks.get(), sequence); };
  seeks.flushed = [sinks] { ArchiveSinksSeekFlushed(sinks.get()); };
  seeks.ended = [sinks] { return ArchiveSinksEndSeen(sinks.get()); };
  const uint64_t sought = RunSeek::OfTheRun().Join(std::move(seeks));
  instance->seek_party.store(sought, std::memory_order_release);
  uint64_t replaced = 0, replaced_seek = 0;
  {
    std::lock_guard<std::mutex> lock(instances_mutex);
    if (const auto found = instances.find(bin); found != instances.end()) {
      replaced = found->second->party;
      replaced_seek = found->second->seek_party.load();
    }
    instance->party = joined;
    instances[bin] = instance;
  }
  RunPause::OfTheRun().Leave(replaced);
  RunSeek::OfTheRun().Leave(replaced_seek);
  // Said as the AMD launcher says them, once the sinks stand.
  for (const std::string& record : records)
    g_print("%s\n", record.c_str());
  return absl::OkStatus();
}

bool HasLaunchArchiveSinks(const NvDsSinkBin* sinks) {
  std::lock_guard<std::mutex> lock(instances_mutex);
  return instances.count(sinks) != 0;
}

namespace {
std::shared_ptr<Instance> InstanceOf(const NvDsSinkBin* sinks) {
  std::lock_guard<std::mutex> lock(instances_mutex);
  const auto found = instances.find(sinks);
  return found != instances.end() ? found->second : nullptr;
}
} // namespace

absl::Status RouteLaunchAudio(
    const NvDsHmAudioConfig& block,
    const NvDsSinkBin* sinks,
    const std::optional<MonitorSound>& monitor) {
  const std::shared_ptr<Instance> instance = InstanceOf(sinks);
  if (!instance)
    return absl::InvalidArgumentError("The audio was asked for sinks that hold no archive");
  if (!instance->launch.audio.ok())
    return instance->launch.audio.status();
  std::lock_guard<std::mutex> lock(instance->mutex);
  const absl::Status routed = AddAudioRoute(block, &instance->route);
  // How the preview plays the sound goes with the route: a block that is refused changes neither.
  if (routed.ok() && instance->preview_place)
    instance->monitor = monitor;
  return routed;
}

bool HasLaunchPreview(const NvDsSinkBin* sinks) {
  const std::shared_ptr<Instance> instance = InstanceOf(sinks);
  return instance && instance->preview_place;
}

GstElement* LaunchPreviewChannel(const NvDsSinkBin* sinks) {
  const std::shared_ptr<Instance> instance = InstanceOf(sinks);
  if (!instance)
    return nullptr;
  std::lock_guard<std::mutex> lock(instance->mutex);
  return instance->preview_channel ? GST_ELEMENT(gst_object_ref(instance->preview_channel.get())) : nullptr;
}

guint MuteLaunchPreview(const NvDsSinkBin* sinks, bool muted) {
  const std::shared_ptr<Instance> instance = InstanceOf(sinks);
  if (!instance)
    return 0;
  std::shared_ptr<GstElement> channel;
  {
    // The preview plays sound where the instance has a route: an instance without one has no branch to mute.
    std::lock_guard<std::mutex> lock(instance->mutex);
    if (!instance->route)
      return 0;
    channel = instance->preview_channel;
  }
  return channel && MutePreviewChannel(channel.get(), muted).ok() ? 1 : 0;
}

void ForgetLaunchArchiveSinks() {
  std::map<const NvDsSinkBin*, std::shared_ptr<Instance>> forgotten;
  {
    std::lock_guard<std::mutex> lock(instances_mutex);
    forgotten.swap(instances);
  }
  for (auto& [sinks, instance] : forgotten) {
    // The instance leaves the process's pause and the run's seek, and its sinks' element goes with the
    // parties' references.
    RunPause::OfTheRun().Leave(instance->party);
    RunSeek::OfTheRun().Leave(instance->seek_party.exchange(0));
    // No output took these: a run that ended before its first picture wrote nothing into them. One the
    // launch made goes again, and each is closed where this map goes.
    std::map<guint, Waiting> waiting;
    std::lock_guard<std::mutex> lock(instance->mutex);
    waiting.swap(instance->waiting);
    Undo(waiting);
  }
}

} // namespace hm::application::amd
