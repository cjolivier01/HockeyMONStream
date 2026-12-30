// The outputs of an AMD launch's archives (ArchiveOutputs.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/ArchiveOutputs.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>

#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"

namespace hm::application::amd {
namespace {
std::string Size(int width, int height) {
  return std::to_string(width) + "x" + std::to_string(height);
}

// The archive as a message names it.
std::string Name(const ArchiveSettings& settings, const std::filesystem::path& path) {
  return std::string("The ") + ArchiveRouteName(settings.route) + " archive of sink " +
      std::to_string(settings.sink_id) + " (" + path.string() + ")";
}

// A status of the archive's, said with the archive's name.
absl::Status Of(const std::string& name, const absl::Status& status) {
  return status.ok() ? status : absl::Status(status.code(), name + ": " + std::string(status.message()));
}

// One of the launcher's outputs with the file it writes into: a Program archive's bridge, or the stitched
// archive's branch, which has a bridge of its own behind the element it brings.
class Output : public ArchiveOutput {
 public:
  Output(const ArchiveSettings& settings, ArchiveFile file, GstClockTime timeout)
      : name_(Name(settings, file.path())),
        hevc_(settings.hevc),
        width_(settings.width),
        height_(settings.height),
        timeout_(timeout),
        file_(std::move(file)) {}

  // What the launcher's output is given to say each picture it has taken with: the picture is counted
  // here, for the read-back, and said on.
  program::VaProgramBridge::FrameCompleted Counting(ArchivePictureTaken taken) {
    return [this, taken = std::move(taken)](uint64_t sequence, GstClockTime timestamp, GstClockTime) {
      pictures_.store(sequence + 1, std::memory_order_release);
      if (taken)
        taken(sequence, timestamp);
    };
  }
  void Take(std::unique_ptr<program::VaProgramBridge> bridge) {
    bridge_ = std::move(bridge);
  }
  void Take(std::unique_ptr<program::VaStitchedArchiveBranch> branch) {
    branch_ = std::move(branch);
  }

  absl::Status Finish() override {
    // The encoder has drained, the trailer and the sound's edit are written, and the output's own
    // descriptor is closed, when this returns.
    const absl::Status drained = Bridge().Wait();
    if (!drained.ok())
      return Of(name_, drained);
    // Read back through the descriptor the file was opened with: the pictures the output took, in the
    // codec and at the size the archive was made for.
    const uint64_t pictures = pictures_.load(std::memory_order_acquire);
    const auto track = media::ReadMp4VideoTrack(
        "/proc/self/fd/" + std::to_string(file_.descriptor()), static_cast<int64_t>(timeout_), [this] {
          return cancelled_.load(std::memory_order_acquire);
        });
    if (!track.ok())
      return Of(name_, track.status());
    const ArchiveContents file{track->frames, track->codec == media::VideoCodec::kHevc, track->width, track->height};
    const absl::Status held = HoldsWhatWasTaken(name_, file, {pictures, hevc_, width_, height_});
    if (!held.ok())
      return held;
    return Of(name_, file_.Close());
  }
  void Cancel() override {
    cancelled_.store(true, std::memory_order_release);
    Bridge().Cancel();
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    // The launcher's output finishes the picture it has on its own thread and pauses its pipeline there,
    // or starts it again: no wait or deadline of its remains active once this has returned.
    return PauseAnswer(name_, Bridge().SetPaused(paused));
  }
  GstElement* Element() override {
    return branch_ ? branch_->element() : nullptr;
  }

 private:
  const std::string name_;
  const bool hevc_;
  const int width_, height_;
  const GstClockTime timeout_;
  ArchiveFile file_;
  std::atomic<uint64_t> pictures_{0};
  std::atomic<bool> cancelled_{false};
  program::VaProgramBridge& Bridge() {
    return branch_ ? branch_->bridge() : *bridge_;
  }
  // Last, so that they go first: the launcher's output ends its thread, which counts into this object,
  // before anything else of it goes.
  std::unique_ptr<program::VaProgramBridge> bridge_;
  std::unique_ptr<program::VaStitchedArchiveBranch> branch_;
};

// What the launcher's output is made with.
struct Described {
  program::VaProgramSinkConfig sink;
  std::optional<program::VaBridgeAudio> audio;
};

// An output that encodes pictures of `width` by `height` into the file at `descriptor`.
absl::StatusOr<Described> Describe(
    const ArchiveSettings& settings,
    int width,
    int height,
    int descriptor,
    const ArchiveDevice& device,
    const ArchiveClock& clock,
    const std::optional<ArchiveSound>& sound) {
  Described described{};
  program::VaProgramSinkConfig& sink = described.sink;
  // HEVC is written as Main 10 from ten-bit surfaces, H.264 from eight-bit ones.
  if (width < 2 || height < 2 || clock.rate_n <= 0 || clock.rate_d <= 0 ||
      !gst_video_info_set_format(
          &sink.video, settings.hevc ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, width, height))
    return absl::InvalidArgumentError(
        "no encoder surface is " + Size(width, height) + " at " + std::to_string(clock.rate_n) + "/" +
        std::to_string(clock.rate_d));
  sink.kind = settings.hevc ? program::VaProgramSinkKind::kHevcMp4 : program::VaProgramSinkKind::kH264Mp4;
  sink.device = device.device;
  sink.video.fps_n = clock.rate_n;
  sink.video.fps_d = clock.rate_d;
  sink.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  sink.video.colorimetry = clock.colorimetry;
  sink.pool_frames = device.pool_frames;
  sink.operation_timeout = device.operation_timeout;
  sink.cancellation_poll = device.cancellation_poll;
  sink.realtime = false;
  sink.output_fd = descriptor;
  sink.bitrate_kbps = settings.bitrate_kbps;
  sink.keyframe_interval = settings.keyframe_interval;
  sink.maximum_encoded_packet_bytes = device.maximum_encoded_packet_bytes;
  sink.archive_queue = device.archive_queue;
  if (!sound)
    return described;
  // The track's format is its first chapter's, as the launcher takes it.
  if (sound->chapters.empty())
    return absl::InvalidArgumentError("the recorded track has no chapter");
  const media::Mp4AudioReaderConfig reader{
      sound->bounds.operation_timeout_ns, sound->bounds.maximum_packet_bytes, sound->bounds.maximum_frame_samples};
  auto header = media::Mp4AudioReader::Create(reader);
  if (!header.ok())
    return header.status();
  const absl::Status opened = (*header)->Open(sound->chapters.front());
  if (!opened.ok())
    return opened;
  sink.audio = program::VaProgramAudioConfig{
      (*header)->format(), sound->bounds.queue_samples, sound->bounds.bitrate, std::string(), false, std::nullopt};
  described.audio = program::VaBridgeAudio{reader, sound->chapters, clock.first_pair + sound->source_offset};
  return described;
}
} // namespace

absl::Status HoldsWhatWasTaken(const std::string& name, const ArchiveContents& file, const ArchiveContents& taken) {
  if (file.pictures == taken.pictures && file.hevc == taken.hevc && file.width == taken.width &&
      file.height == taken.height)
    return absl::OkStatus();
  return absl::DataLossError(
      name + " does not hold what its output took: " + std::to_string(file.pictures) + " of " +
      std::to_string(taken.pictures) + " pictures, " + (file.hevc ? "HEVC " : "H.264 ") +
      Size(file.width, file.height) + " where " + (taken.hevc ? "HEVC " : "H.264 ") + Size(taken.width, taken.height) +
      " was to be written");
}

absl::StatusOr<bool> PauseAnswer(const std::string& name, const absl::Status& said) {
  if (said.ok())
    return true;
  if (absl::IsFailedPrecondition(said) &&
      (said.message() == "Program branch has ended" || said.message() == "Program branch ended before control"))
    return false;
  return Of(name, said);
}

absl::StatusOr<ArchiveFile> ArchiveFile::Open(const std::filesystem::path& path) {
  // Made new where nothing stands at the path; else the file that stands there, and no link's target.
  int descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
  const bool created = descriptor >= 0;
  if (!created && errno == EEXIST)
    descriptor = ::open(path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  if (descriptor < 0)
    return absl::UnavailableError("The archive's file " + path.string() + " cannot be opened: " + std::strerror(errno));
  struct stat status{};
  if (::fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) || status.st_size != 0) {
    ::close(descriptor);
    return absl::FailedPreconditionError(
        "The archive's file " + path.string() +
        " is not an empty file: an archive is written into the file as it is named, and over nothing");
  }
  return ArchiveFile(descriptor, path, created);
}

ArchiveFile::ArchiveFile(ArchiveFile&& other) noexcept
    : descriptor_(other.descriptor_), path_(std::move(other.path_)), created_(other.created_) {
  other.descriptor_ = -1;
}

ArchiveFile& ArchiveFile::operator=(ArchiveFile&& other) noexcept {
  if (this != &other) {
    if (descriptor_ >= 0)
      ::close(descriptor_);
    descriptor_ = other.descriptor_;
    path_ = std::move(other.path_);
    created_ = other.created_;
    other.descriptor_ = -1;
  }
  return *this;
}

ArchiveFile::~ArchiveFile() {
  if (descriptor_ >= 0)
    ::close(descriptor_);
}

absl::Status ArchiveFile::Close() {
  if (descriptor_ < 0)
    return absl::FailedPreconditionError("The archive's file " + path_.string() + " is closed already");
  const int descriptor = descriptor_;
  descriptor_ = -1;
  if (::fsync(descriptor) != 0) {
    const int failed = errno;
    ::close(descriptor);
    return absl::DataLossError("The archive's file " + path_.string() + " cannot be flushed: " + std::strerror(failed));
  }
  if (::close(descriptor) != 0)
    return absl::DataLossError("The archive's file " + path_.string() + " cannot be closed: " + std::strerror(errno));
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenProgramArchive(
    const ArchiveSettings& settings,
    ArchiveFile file,
    const ArchiveDevice& device,
    const ArchiveClock& clock,
    const std::optional<ArchiveSound>& sound,
    GstElement* handoff,
    ArchivePictureTaken taken) {
  const std::string name = Name(settings, file.path());
  if (settings.route == ArchiveRoute::kStitched || !handoff)
    return absl::InvalidArgumentError(name + ": a Program archive's output reads the element of its branch");
  auto described = Describe(settings, settings.width, settings.height, file.descriptor(), device, clock, sound);
  if (!described.ok())
    return Of(name, described.status());
  const auto filter = playcropper::VaArchiveFilter(settings.interpolation);
  if (!filter.ok())
    return Of(name, filter.status());
  auto output = std::make_unique<Output>(settings, std::move(file), device.operation_timeout);
  // The launch's rink map, where it has one: the output draws it on its own picture (unit 31b).
  const auto rink_map = RinkMapOfAnOutput(device.rink_map);
  auto bridge = program::VaProgramBridge::Create(
      handoff, described->sink, *filter, std::move(described->audio), output->Counting(std::move(taken)), rink_map);
  if (!bridge.ok())
    return Of(name, bridge.status());
  output->Take(std::move(*bridge));
  return std::unique_ptr<ArchiveOutput>(std::move(output));
}

absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenStitchedArchive(
    const ArchiveSettings& settings,
    ArchiveFile file,
    const ArchiveDevice& device,
    const ArchiveClock& clock,
    const std::optional<ArchiveSound>& sound,
    std::pair<int, int> panorama,
    guint pending_events,
    ArchivePictureTaken taken) {
  const std::string name = Name(settings, file.path());
  if (settings.route != ArchiveRoute::kStitched || !settings.hevc)
    return absl::InvalidArgumentError(name + ": the stitched archive's output writes the stitched archive, as HEVC");
  // The branch fits the panorama to the encoder itself: the settings have to be of that very fit, or
  // their bitrate was made for another picture.
  const auto fit = program::VaStitchedArchiveBranch::OutputSize(
      device.device, GST_VIDEO_FORMAT_P010_10LE, panorama.first, panorama.second);
  if (!fit.ok())
    return Of(name, fit.status());
  if (fit->first != settings.width || fit->second != settings.height)
    return absl::FailedPreconditionError(
        name + " was made for " + Size(settings.width, settings.height) + ", and a panorama of " +
        Size(panorama.first, panorama.second) + " is " + Size(fit->first, fit->second) + " as its encoder takes it");
  // The branch is told the panorama as it is, and encodes the fit.
  auto described = Describe(settings, panorama.first, panorama.second, file.descriptor(), device, clock, sound);
  if (!described.ok())
    return Of(name, described.status());
  auto output = std::make_unique<Output>(settings, std::move(file), device.operation_timeout);
  // The launch's rink map, as for a Program archive: the panorama's has no players, it is taken before
  // they are tracked (unit 31b).
  const auto rink_map = RinkMapOfAnOutput(device.rink_map);
  auto branch = program::VaStitchedArchiveBranch::Create(
      described->sink,
      std::move(described->audio),
      1,
      pending_events,
      settings.interpolation,
      output->Counting(std::move(taken)),
      rink_map);
  if (!branch.ok())
    return Of(name, branch.status());
  output->Take(std::move(*branch));
  return std::unique_ptr<ArchiveOutput>(std::move(output));
}

} // namespace hm::application::amd
