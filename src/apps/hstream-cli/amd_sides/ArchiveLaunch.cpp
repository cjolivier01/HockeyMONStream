// The archives of an AMD instance, from the launch to the outputs (ArchiveLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"

#include <gst/video/video.h>

#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {
constexpr char kBuilder[] = "create_sink_bin";

// One archive between the making of the sinks and the run's first picture.
struct Waiting {
  ArchiveSettings settings;
  ArchiveFile file;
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
};

// Asked from the thread that builds or destroys a graph.
std::mutex instances_mutex;
std::map<const NvDsSinkBin*, std::shared_ptr<Instance>> instances;

// A launch that is turned down leaves nothing: a file this call made goes again, one it found stays.
void Undo(std::map<guint, Waiting>* opened) {
  for (auto& [place, archive] : *opened)
    if (archive.file.created()) {
      std::error_code ignored;
      std::filesystem::remove(archive.file.path(), ignored);
    }
  opened->clear();
}

// The recorded track the instance's archives carry: the camera's chapters, and where its track stands at
// the pair clock's zero.
absl::StatusOr<ArchiveSound> Sound(const Instance& instance, const AudioRoute& route) {
  if (!instance.launch.audio.ok())
    return instance.launch.audio.status();
  const auto recording = instance.run.recording ? instance.run.recording() : std::nullopt;
  if (!recording || recording->chapters[route.camera].empty())
    return absl::FailedPreconditionError(
        "The run's record has no recording of camera " + std::to_string(route.camera) +
        ", whose sound the archives carry");
  // The frames the camera was started ahead by, at its own rate; none where the launch gave no offsets.
  const auto positions = instance.run.positioned ? instance.run.positioned() : std::nullopt;
  if (positions && positions->audio_source < 2 && positions->audio_source != route.camera)
    return absl::FailedPreconditionError(
        "The audio block names camera " + std::to_string(route.camera) + " and the sources were started for camera " +
        std::to_string(positions->audio_source) + "'s sound");
  const double frames = positions ? positions->frame_offsets[route.camera] : 0.0;
  const auto [rate_n, rate_d] = recording->rates[route.camera];
  const auto offset = AudioSourceOffset(frames, rate_n, rate_d);
  if (!offset.ok())
    return offset.status();
  return ArchiveSound{*instance.launch.audio, recording->chapters[route.camera], *offset};
}

// The output of the archive at `place`, at the run's first picture.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> Open(
    Instance& instance,
    guint place,
    GstElement* handoff,
    ArchivePictureTaken taken) {
  const auto first = instance.run.first ? instance.run.first() : std::nullopt;
  if (!first)
    return absl::FailedPreconditionError("The run's first pair is not known at its first picture");
  // An archive is encoded in the cameras' colorimetry, which is one: the AMD launcher's rule and words.
  if (!gst_video_colorimetry_is_equal(&first->cameras[0].colorimetry, &first->cameras[1].colorimetry))
    return absl::FailedPreconditionError("Camera colorimetry differs");
  const ArchiveClock clock{
      instance.launch.program.rate_n, instance.launch.program.rate_d, first->cameras[0].colorimetry, first->time};
  std::optional<AudioRoute> route;
  std::optional<Waiting> archive;
  {
    std::lock_guard<std::mutex> lock(instance.mutex);
    route = instance.route;
    const auto found = instance.waiting.find(place);
    if (found != instance.waiting.end()) {
      archive.emplace(std::move(found->second));
      instance.waiting.erase(found);
    }
  }
  if (!archive)
    return absl::InternalError("No archive waits for the sink at place " + std::to_string(place));
  std::optional<ArchiveSound> sound;
  if (route) {
    auto track = Sound(instance, *route);
    if (!track.ok())
      return track.status();
    sound = std::move(*track);
  }
  return instance.run.open_program(
      archive->settings, std::move(archive->file), instance.launch.device, clock, sound, handoff, std::move(taken));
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
      amd->maximum_encoded_packet_bytes};
  // The AMD launcher's count for a Program output's element: the events of a stream's start, and one for
  // each pair the reader may hold.
  launch.pending_events = 8 + amd->reader_queue_frames;
  launch.default_keyframe_interval = *interval;
  launch.audio = ReadAudioBounds(document);
  return launch;
}

ArchiveRun TheArchiveRun() {
  return {run::First, run::Positioned, run::Recording, run::PictureOut, run::EndOut, OpenProgramArchive};
}

bool HasArchiveSink(guint count, const NvDsSinkSubBinConfig* configs, guint index) {
  for (guint at = 0; configs && at < count && at < MAX_SINK_BINS; ++at)
    if (configs[at].enable && configs[at].source_id == index && !configs[at].link_to_demux &&
        ArchiveRouteOf(configs[at].type))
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
  if (!run.open_program || !run.first)
    return absl::InvalidArgumentError("The archive sinks were asked for without the run they open their outputs from");
  // Every archive's settings first: nothing is opened for a configuration that is refused.
  std::vector<std::pair<guint, ArchiveSettings>> archives;
  for (guint at = 0; at < count && at < MAX_SINK_BINS; ++at) {
    const NvDsSinkSubBinConfig& config = configs[at];
    if (!config.enable || config.source_id != index || config.link_to_demux)
      continue;
    const auto route = ArchiveRouteOf(config.type);
    if (!route)
      continue; // The bin's builder refuses it by its type.
    if (*route == ArchiveRoute::kStitched)
      return Unsupported(kBuilder, "the stitched archive");
    auto settings = ResolveArchiveSettings(config, launch.program, launch.encoders, launch.default_keyframe_interval);
    if (!settings.ok())
      return settings.status();
    archives.emplace_back(at, std::move(*settings));
  }
  auto instance = std::make_shared<Instance>();
  instance->launch = launch;
  instance->run = std::move(run);
  // Then each file, where the application named it.
  std::map<guint, Waiting> opened;
  for (auto& [place, settings] : archives) {
    auto file = ArchiveFile::Open(settings.path);
    if (!file.ok()) {
      Undo(&opened);
      return file.status();
    }
    opened.emplace(place, Waiting{std::move(settings), std::move(*file)});
  }
  std::vector<std::string> records;
  for (const auto& [place, archive] : opened)
    records.push_back(ArchiveRecord(archive.settings));

  ArchiveSinksOutputs outputs;
  outputs.pending_events = launch.pending_events;
  outputs.open_program = [instance](guint place, GstElement* handoff, ArchivePictureTaken taken) {
    return Open(*instance, place, handoff, std::move(taken));
  };
  outputs.pair_out = [instance](uint64_t, GstClockTime timestamp) {
    if (instance->run.picture_out)
      instance->run.picture_out(timestamp);
  };
  outputs.end_out = [instance] {
    if (instance->run.end_out)
      instance->run.end_out();
  };
  const absl::Status made = MakeArchiveSinks(count, configs, bin, index, std::move(outputs));
  if (!made.ok()) {
    Undo(&opened);
    return made;
  }
  {
    std::lock_guard<std::mutex> lock(instance->mutex);
    instance->waiting = std::move(opened);
  }
  {
    std::lock_guard<std::mutex> lock(instances_mutex);
    instances[bin] = instance;
  }
  // Said as the AMD launcher says them, once the sinks stand.
  for (const std::string& record : records)
    g_print("%s\n", record.c_str());
  return absl::OkStatus();
}

bool HasLaunchArchiveSinks(const NvDsSinkBin* sinks) {
  std::lock_guard<std::mutex> lock(instances_mutex);
  return instances.count(sinks) != 0;
}

absl::Status RouteLaunchAudio(const NvDsHmAudioConfig& block, const NvDsSinkBin* sinks) {
  std::shared_ptr<Instance> instance;
  {
    std::lock_guard<std::mutex> lock(instances_mutex);
    const auto found = instances.find(sinks);
    if (found != instances.end())
      instance = found->second;
  }
  if (!instance)
    return absl::InvalidArgumentError("The audio was asked for sinks that hold no archive");
  if (!instance->launch.audio.ok())
    return instance->launch.audio.status();
  std::lock_guard<std::mutex> lock(instance->mutex);
  return AddAudioRoute(block, &instance->route);
}

void ForgetLaunchArchiveSinks() {
  std::map<const NvDsSinkBin*, std::shared_ptr<Instance>> forgotten;
  {
    std::lock_guard<std::mutex> lock(instances_mutex);
    forgotten.swap(instances);
  }
  for (auto& [sinks, instance] : forgotten) {
    std::map<guint, Waiting> waiting;
    {
      std::lock_guard<std::mutex> lock(instance->mutex);
      waiting.swap(instance->waiting);
    }
    // Closed as they are: a run that ended before its first picture wrote nothing into them.
    waiting.clear();
  }
}

} // namespace hm::application::amd
