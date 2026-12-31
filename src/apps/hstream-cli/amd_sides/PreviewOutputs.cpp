// The outputs of an AMD launch's preview (PreviewOutputs.h).
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <mutex>

#include "hstream/src/apps/apps-common/RinkMaskImage.h"
#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/FieldMaskArtifact.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"

namespace hm::application::amd {
namespace {

// The launcher's output, behind what a channel asks of its output.
class Bridged final : public PreviewOutput {
 public:
  Bridged(std::string name, std::pair<int, int> size, PreviewPictureTaken taken)
      : name_(std::move(name)), size_(size), taken_(std::move(taken)) {}

  // What the launcher's output says for each picture it takes.
  program::VaProgramBridge::FrameCompleted Completed() {
    return [this](uint64_t sequence, GstClockTime timestamp, GstClockTime) {
      if (taken_)
        taken_(sequence, timestamp);
    };
  }
  void Take(std::unique_ptr<program::VaProgramBridge> bridge) {
    bridge_ = std::move(bridge);
  }
  // The output plays a recorded track, which stands `offset` behind a pair's time (ArchiveSound).
  void PlaysSound(GstClockTime offset) {
    sound_offset_ = offset;
  }

  std::pair<int, int> Size() const override {
    return size_;
  }
  absl::Status SetVisible(bool visible, GstClockTime minimum_time) override {
    return bridge_->SetPreviewVisible(visible, minimum_time);
  }
  absl::StatusOr<bool> Ready() override {
    return bridge_->PreviewReady();
  }
  absl::Status Failure() override {
    return bridge_->PreviewFailure();
  }
  absl::Status SetLayers(bool players, bool play, const PreviewRinkMask* rink, const std::string& record) override {
    return bridge_->SetPreviewLayers(
        players,
        play,
        rink ? rink->image : nullptr,
        record,
        rink ? rink->generation : std::string(),
        rink ? rink->authorization : std::string());
  }
  absl::StatusOr<hm::program::PreviewFrameCapture> Capture(
      size_t maximum_bytes,
      std::optional<hm::preview::CaptureMetadata>* metadata) override {
    return bridge_->CapturePresented(maximum_bytes, metadata);
  }
  absl::Status SetMuted(bool muted) override {
    return bridge_->SetAudioMuted(muted);
  }
  absl::Status SetWindow(uintptr_t window) override {
    return bridge_->SetWindow(window);
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    // The launcher's output finishes the picture it has on its own thread and pauses its pipeline there,
    // or starts it again: no wait or deadline of its remains active once this has returned. What it says
    // is read as an archive's output's is: one whose stream has ended in order, or that ended while it was
    // asked, has nothing to pause.
    return PauseAnswer(name_, bridge_->SetPaused(paused));
  }
  GstClockTime PausedPicture() override {
    return bridge_->PausedFramePts();
  }
  absl::StatusOr<PreviewDraws> Drawn() override {
    return bridge_->PreviewDrawn();
  }
  absl::Status BeginSeek(uint32_t sequence) override {
    // The launcher's output retires its work on its own thread, starts its timeline again and takes data
    // behind the end of the flush with this number; Stitched's or a camera's that cannot start again
    // keeps its failure and answers OK (program/VaProgramBridge.h).
    return bridge_->BeginSeek(sequence);
  }
  absl::Status SetFirstPair(GstClockTime first_pair) override {
    // The recorded track is read from the new first pair's time, as it was from the run's first at the
    // opening. An output without the track has nothing to place.
    if (!sound_offset_)
      return absl::OkStatus();
    return bridge_->SetAudioOrigin(first_pair + *sound_offset_);
  }
  absl::Status Finish() override {
    return bridge_->Wait();
  }
  void Cancel() override {
    bridge_->Cancel();
  }

 private:
  // What a status of the output's is said in the name of.
  const std::string name_;
  const std::pair<int, int> size_;
  const PreviewPictureTaken taken_;
  // Where the recorded track it plays stands at a pair's time, less that time; none where it plays none.
  std::optional<GstClockTime> sound_offset_;
  // Last, so that it goes first: the launcher's output ends its thread, which says its pictures into this
  // object, before anything else of it goes.
  std::unique_ptr<program::VaProgramBridge> bridge_;
};

// The launcher's sound for Program's preview: the track's format, which is its first chapter's as the
// launcher takes it, the device, and how the track is read.
absl::Status Sound(
    const PreviewSound& sound,
    const PreviewClock& clock,
    program::VaProgramSinkConfig* sink,
    std::optional<program::VaBridgeAudio>* audio) {
  if (sound.track.chapters.empty())
    return absl::InvalidArgumentError("the recorded track has no chapter");
  const media::Mp4AudioReaderConfig reader{
      sound.track.bounds.operation_timeout_ns,
      sound.track.bounds.maximum_packet_bytes,
      sound.track.bounds.maximum_frame_samples};
  auto header = media::Mp4AudioReader::Create(reader);
  if (!header.ok())
    return header.status();
  const absl::Status opened = (*header)->Open(sound.track.chapters.front());
  if (!opened.ok())
    return opened;
  sink->audio = program::VaProgramAudioConfig{
      (*header)->format(),
      sound.track.bounds.queue_samples,
      sound.track.bounds.bitrate,
      sound.device,
      sound.muted,
      sound.paced};
  *audio = program::VaBridgeAudio{reader, sound.track.chapters, clock.first_pair + sound.track.source_offset};
  return absl::OkStatus();
}

void Say(const std::function<void(const std::string&)>& say, const std::string& record) {
  if (say) {
    say(record);
    return;
  }
  g_print("%s", record.c_str());
  std::fflush(stdout);
}

std::string OneLine(std::string text) {
  std::replace_if(text.begin(), text.end(), [](char character) { return character == '\n' || character == '\r'; }, ' ');
  return text;
}

// What a launch's Rink layer keeps of its mask.
struct Masks {
  PreviewRinkMaskSource source;
  std::mutex mutex;
  bool read = false;
  PreviewRinkMask mask;
};

void Read(Masks* masks) {
  PreviewRinkMaskSource& source = masks->source;
  // A source that names its output as the game saves it takes the size that name holds: a name that holds
  // none leaves the canvas without a size, which is refused below.
  if (source.generation_as_saved) {
    source.canvas_width = source.canvas_height = 0;
    if (const auto size = stitching::stitched_output_generation_dimensions(source.generation); size.ok()) {
      source.canvas_width = static_cast<int>(size->first);
      source.canvas_height = static_cast<int>(size->second);
    }
  }
  masks->mask = PreviewRinkMask{};
  PreviewRinkMask& mask = masks->mask;
  mask.generation = source.generation;
  mask.authorization = source.authorization;
  mask.file = (source.game / "_hockeymon" / "rink_mask_0.png").string();
  gpu_preview::RinkMaskLoadResult loaded;
  const auto reader = [&](const std::string& path) -> absl::Status {
    mask.file = path;
    // The launcher's bounds: a mask as large as the panorama is taken, and brought down to what a texture
    // holds.
    gpu_preview::RinkMaskLoadOptions options;
    options.downsample_to_texture_budget = true;
    options.maximum_source_dimension = std::max<std::uint32_t>(
        gpu_preview::kMaximumRinkMaskDimension,
        static_cast<std::uint32_t>(std::max(source.canvas_width, source.canvas_height)));
    options.maximum_source_pixels = gpu_preview::kMaximumPreviewRinkMaskSourcePixels;
    options.maximum_resource_bytes = gpu_preview::kMaximumPreviewRinkMaskResourceBytes;
    loaded = gpu_preview::load_rink_mask_png(path, {}, {}, options);
    if (!loaded)
      return absl::FailedPreconditionError(loaded.message);
    if (!gpu_preview::rink_mask_dimensions_match(
            loaded.image,
            static_cast<std::uint32_t>(source.canvas_width),
            static_cast<std::uint32_t>(source.canvas_height)))
      return absl::FailedPreconditionError("field mask dimensions do not exactly match the live stitched canvas");
    return absl::OkStatus();
  };
  const absl::Status status = source.canvas_width <= 0 || source.canvas_height <= 0
      ? absl::FailedPreconditionError("the stitched canvas has no size")
      : source.visit
      ? source.visit(reader)
      : stitching::visit_current_field_mask(source.game.string(), source.generation, source.invalidation, reader);
  if (status.ok()) {
    mask.image = std::make_shared<const gpu_preview::RinkMaskImage>(std::move(loaded.image));
    return;
  }
  // The desktop reads this record, so it goes where its lines are framed.
  for (const std::string& channel : source.channels)
    Say(source.say,
        "HSTREAM_PREVIEW_OVERLAY channel=" + channel + " rink-mask=" + mask.file +
            " status=validation-failed message=" + OneLine(status.ToString()) + "\n");
}
} // namespace

absl::StatusOr<std::unique_ptr<PreviewOutput>> OpenPreviewOutput(
    const PreviewOutputSettings& settings,
    const PreviewClock& clock,
    const std::optional<PreviewSound>& sound,
    const std::optional<PreviewRinkMap>& rink_map,
    GstElement* handoff,
    PreviewPictureTaken taken) {
  const std::string name = PreviewChannelText(settings.channel);
  const PreviewPicture picture = settings.channel.picture;
  const int width = GST_VIDEO_INFO_WIDTH(&settings.sink.video), height = GST_VIDEO_INFO_HEIGHT(&settings.sink.video);
  if (width <= 0 || height <= 0 || settings.picture_width <= 0 || settings.picture_height <= 0)
    return absl::InvalidArgumentError("The preview of " + name + " was given no size");
  // The render sink's output plays the sound: Program's, or the stitched monitor's (unit 29b).
  if (sound && picture != PreviewPicture::kProgram && picture != PreviewPicture::kMonitor)
    return absl::InvalidArgumentError("The preview of " + name + " plays no sound");
  if (rink_map && (picture == PreviewPicture::kCamera || !rink_map->map))
    return absl::InvalidArgumentError(
        picture == PreviewPicture::kCamera ? "The preview of " + name + " draws no rink map"
                                           : "The preview of " + name + " was given a rink map that is not prepared");
  program::VaProgramSinkConfig sink = settings.sink;
  sink.video.colorimetry = clock.colorimetry;
  std::optional<program::VaBridgeAudio> audio;
  if (sound) {
    const absl::Status described = Sound(*sound, clock, &sink, &audio);
    if (!described.ok())
      return described;
  }
  // Each preview draws the previews' map and reports it under its own channel.
  std::optional<program::VaBridgeRinkMap> map;
  if (rink_map)
    map = program::VaBridgeRinkMap{rink_map->map, rink_map->choice.options, rink_map->choice.run, name};
  auto output = std::make_unique<Bridged>("The preview of " + name, std::make_pair(width, height), std::move(taken));
  if (sound)
    output->PlaysSound(sound->track.source_offset);
  absl::StatusOr<std::unique_ptr<program::VaProgramBridge>> bridge = absl::InternalError("No preview output was made");
  switch (picture) {
    case PreviewPicture::kProgram:
      bridge = program::VaProgramBridge::Create(
          handoff, sink, settings.filter, std::move(audio), output->Completed(), std::move(map));
      break;
    case PreviewPicture::kStitched:
      bridge = program::VaProgramBridge::CreateStitchedPreview(
          handoff,
          sink,
          settings.filter,
          {settings.picture_width, settings.picture_height},
          output->Completed(),
          std::move(map));
      break;
    case PreviewPicture::kCamera:
      bridge = program::VaProgramBridge::CreateCameraPreview(handoff, sink, settings.filter, output->Completed());
      break;
    case PreviewPicture::kMonitor:
      // The stitched monitor (unit 29b): the launcher's, with the sound and without a rink map.
      bridge = OpenStitchedMonitor(
          handoff,
          sink,
          settings.filter,
          {settings.picture_width, settings.picture_height},
          std::move(audio),
          output->Completed(),
          map.has_value());
      break;
  }
  if (!bridge.ok())
    return bridge.status();
  output->Take(std::move(*bridge));
  return std::unique_ptr<PreviewOutput>(std::move(output));
}

std::function<PreviewRinkMask()> ReadsPreviewRinkMask(PreviewRinkMaskSource source) {
  auto masks = std::make_shared<Masks>();
  masks->source = std::move(source);
  return [masks] {
    std::lock_guard<std::mutex> lock(masks->mutex);
    if (masks->source.generation_as_saved) {
      // The output the game names now. None: its calibration is still to come, there is no mask, and the
      // next call looks again. One that is not the one read for: the mask of that output is read.
      const std::string saved = masks->source.generation_as_saved();
      if (saved.empty())
        return PreviewRinkMask{};
      if (!masks->read || saved != masks->source.generation) {
        masks->read = true;
        masks->source.generation = saved;
        Read(masks.get());
      }
      return masks->mask;
    }
    if (!masks->read) {
      masks->read = true;
      Read(masks.get());
    }
    return masks->mask;
  };
}

} // namespace hm::application::amd
