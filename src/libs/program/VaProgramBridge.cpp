#include "hstream/src/libs/program/VaProgramBridge.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#include "gstnvdsmeta.h"
#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/dsbase/SdkEnumCode.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/VaSinkConversion.h"

namespace hm::program {
namespace {
using Buffer = std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)>;
using Item = std::unique_ptr<GstMiniObject, decltype(&gst_mini_object_unref)>;
struct Descriptor {
  GstBuffer* buffer;
  GstMapInfo map = GST_MAP_INFO_INIT;
  bool mapped = false;
  NvBufSurface* Read() {
    if (gst_buffer_n_memory(buffer) != 1 || gst_buffer_get_size(buffer) != sizeof(NvBufSurface))
      return nullptr;
    mapped = gst_buffer_map(buffer, &map, GST_MAP_READ);
    return mapped ? reinterpret_cast<NvBufSurface*>(map.data) : nullptr;
  }
  ~Descriptor() {
    if (mapped)
      gst_buffer_unmap(buffer, &map);
  }
};
struct Stream {
  hipStream_t value{};
  ~Stream() {
    if (value)
      (void)hipStreamDestroy(value);
  }
};
} // namespace

struct VaProgramBridge::Impl {
  GstElement* handoff;
  VaProgramSinkConfig config;
  gpu::RgbResizeFilter filter;
  std::optional<std::pair<int, int>> panorama;
  std::optional<playcropper::VaArchiveWatermark> watermark;
  // What to draw, and the drawer, which lives on the worker with the stream.
  std::optional<VaBridgeRinkMap> rink_config;
  std::optional<playcropper::VaArchiveRinkMap> rink_map;
  std::optional<VaBridgeAudio> audio_config;
  FrameCompleted completed;
  std::thread worker;
  // The controller serializes synchronous commands. Cancel is independent
  // and may interrupt even an owner waiting for the sink to drain.
  std::mutex controller, mutex;
  std::condition_variable changed;
  bool opened = false, ended = false, draining = false, cancelled = false, acknowledging = false;
  absl::Status completion, response;
  std::function<absl::Status()> command;
  uint64_t generation = 0;
  // Owned and destroyed on worker. Holding mutex pins these pointers for a
  // concurrent Cancel or seek interruption.
  VaProgramSink* sink = nullptr;
  media::AudioPlaylist* audio = nullptr;
  // Worker-only timeline and negotiated state.
  bool paused = false;
  guint32 pending_flush = GST_SEQNUM_INVALID;
  GstClockTime first = GST_CLOCK_TIME_NONE;
  int64_t first_sample = 0;
  uint64_t frames = 0;
  GstVideoInfo input_info{};
  std::optional<GstVideoColorimetry> caps_color;
  Stream* stream = nullptr;

  Impl(
      GstElement* endpoint,
      const VaProgramSinkConfig& params,
      gpu::RgbResizeFilter resize,
      std::optional<VaBridgeAudio> track,
      std::optional<std::pair<int, int>> stitched)
      : handoff(GST_ELEMENT(gst_object_ref(endpoint))),
        config(params),
        filter(resize),
        panorama(stitched),
        audio_config(std::move(track)) {}
  ~Impl() {
    gst_object_unref(handoff);
  }

  absl::StatusOr<Buffer> Convert(GstBuffer* buffer, const draw_display::RinkMapFrame* rink_frame) {
    Descriptor descriptor{buffer};
    auto* source = descriptor.Read();
    if (!source || !source->surfaceList || source->batchSize != 1 || !input_info.finfo ||
        source->surfaceList[0].width != static_cast<unsigned>(input_info.width) ||
        source->surfaceList[0].height != static_cast<unsigned>(input_info.height))
      return absl::InvalidArgumentError("Program surface disagrees with its negotiated caps");
    const auto format = dsbase::SdkEnumCode(source->surfaceList[0].colorFormat);
    const auto expected = GST_VIDEO_INFO_FORMAT(&input_info);
    if ((expected == GST_VIDEO_FORMAT_RGBA && format != NVBUF_COLOR_FORMAT_RGBA) ||
        (expected == GST_VIDEO_FORMAT_RGB10A2_LE && format != NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 &&
         format != NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020) ||
        (expected == GST_VIDEO_FORMAT_BGR10A2_LE && format != NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 &&
         format != NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020))
      return absl::InvalidArgumentError("Program surface format differs from its caps");
    if (panorama && (input_info.width != panorama->first || input_info.height != panorama->second))
      return absl::InvalidArgumentError("Stitched archive dimensions must match the uncropped panorama");
    const auto carried = hm::packed_frame_color(buffer);
    if (!carried || (caps_color && !gst_video_colorimetry_is_equal(&*caps_color, &*carried)))
      return absl::InvalidArgumentError("Missing packed frame color or disagreement with explicit branch caps");
    auto acquired = sink->Acquire();
    if (!acquired.ok())
      return acquired.status();
    Buffer dest(*acquired, gst_buffer_unref);
    {
      auto converted = playcropper::ConvertToVaSinkSurface(
          *source,
          *carried,
          dest.get(),
          config.video,
          filter,
          stream->value,
          watermark ? &*watermark : nullptr,
          rink_frame ? &*rink_map : nullptr,
          rink_frame);
      if (!converted.ok())
        return converted.status();
      const auto complete = (*converted)->Complete();
      if (!complete.ok())
        return complete;
    }
    return dest;
  }

  absl::Status Submit(Item item, uint64_t taken) {
    if (pending_flush != GST_SEQNUM_INVALID)
      return absl::OkStatus();
    auto* buffer = GST_BUFFER_CAST(item.get());
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    if (!batch || batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next ||
        !batch->frame_meta_list->data)
      return absl::InvalidArgumentError("Program output needs one frame's metadata");
    auto* meta = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    const auto pts = meta->buf_pts;
    const auto duration = gst_util_uint64_scale(frames + 1, GST_SECOND * config.video.fps_d, config.video.fps_n) -
        gst_util_uint64_scale(frames, GST_SECOND * config.video.fps_d, config.video.fps_n);
    if (meta->batch_id != 0 || !duration || pts > uint64_t(INT64_MAX) - duration)
      return absl::InvalidArgumentError("Invalid Program frame index or presentation time");
    const auto offset = audio_config ? audio_config->source_offset : 0;
    if (offset > uint64_t(INT64_MAX) - pts - duration)
      return absl::OutOfRangeError("Audio timeline exceeds the source clock");
    if (first == GST_CLOCK_TIME_NONE) {
      first = pts;
      if (audio) {
        const auto positioned = audio->Seek(first + offset);
        if (!positioned.ok())
          return positioned;
        first_sample = gst_util_uint64_scale_round(first + offset, audio->format().rate, GST_SECOND);
      }
    }
    if (pts < first)
      return absl::InvalidArgumentError("Program frame predates this timeline");

    // The rink map is drawn in the panorama's coordinates: the cropper's
    // input where this picture went through it, else the frame's own size.
    std::optional<draw_display::RinkMapFrame> rink_frame;
    if (rink_map) {
      unsigned width = meta->source_frame_width, height = meta->source_frame_height;
      if (const auto* transform = preview_overlay::find_playcropper_transform_meta(meta)) {
        width = static_cast<unsigned>(transform->input_width);
        height = static_cast<unsigned>(transform->input_height);
      }
      rink_frame = draw_display::ReadRinkMapFrame(meta, width, height);
    }
    auto dest = Convert(buffer, rink_frame ? &*rink_frame : nullptr);
    if (!dest.ok())
      return dest.status();
    // The stream has completed. Return the upstream HIP pool slot before
    // submitting video and waiting on the output's audio queues.
    item.reset();
    {
      // Admission and generation check are one operation. Push only queues
      // to appsrc; all capacity waits, including audio below, stay unlocked.
      std::lock_guard<std::mutex> lock(mutex);
      if (generation != taken || cancelled)
        return absl::AbortedError("Stale Program frame");
      const auto pushed = sink->Push(dest->release(), pts - first, duration);
      if (!pushed.ok())
        return pushed;
    }
    ++frames;
    while (audio) {
      auto pcm = audio->ReadUntil(pts + duration + offset);
      if (!pcm.ok())
        return pcm.status();
      if (!*pcm)
        break;
      (**pcm).sample -= first_sample;
      const auto pushed = sink->PushAudio(**pcm);
      if (!pushed.ok())
        return pushed;
    }
    if (completed)
      completed(frames - 1, pts, duration);
    return absl::OkStatus();
  }

  absl::Status Caps(GstEvent* event) {
    GstCaps* caps{};
    gst_event_parse_caps(event, &caps);
    GstVideoInfo updated{};
    GstVideoColorimetry color{};
    const auto* fields = gst_caps_get_structure(caps, 0);
    const auto* value = gst_structure_get_string(fields, "colorimetry");
    if (gst_structure_has_field(fields, "colorimetry") &&
        (!value || !gst_video_colorimetry_from_string(&color, value) || !valid_video_colorimetry(color) ||
         color.range != GST_VIDEO_COLOR_RANGE_0_255 || color.matrix != GST_VIDEO_COLOR_MATRIX_RGB ||
         color.transfer != config.video.colorimetry.transfer || color.primaries != config.video.colorimetry.primaries))
      return absl::InvalidArgumentError("Explicit branch color must agree with the VA output");
    if (!gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:NVMM") ||
        !gst_video_info_from_caps(&updated, caps) || updated.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE ||
        (GST_VIDEO_INFO_FORMAT(&updated) != GST_VIDEO_FORMAT_RGBA &&
         GST_VIDEO_INFO_FORMAT(&updated) != GST_VIDEO_FORMAT_RGB10A2_LE &&
         GST_VIDEO_INFO_FORMAT(&updated) != GST_VIDEO_FORMAT_BGR10A2_LE) ||
        int64_t(updated.fps_n) * config.video.fps_d != int64_t(config.video.fps_n) * updated.fps_d)
      return absl::InvalidArgumentError("Program branch needs progressive packed RGB at the pair clock rate");
    caps_color = value ? std::optional<GstVideoColorimetry>(color) : std::nullopt;
    input_info = updated;
    return absl::OkStatus();
  }

  absl::Status Run() {
    for (;;) {
      uint64_t taken;
      std::function<absl::Status()> next;
      {
        std::unique_lock<std::mutex> lock(mutex);
        if (paused)
          changed.wait(lock, [&] { return command || cancelled; });
        if (cancelled)
          return absl::CancelledError("Program branch cancelled");
        if (command)
          next.swap(command);
        taken = generation;
      }
      if (next) {
        const auto status = next();
        std::lock_guard<std::mutex> lock(mutex);
        response = status;
        acknowledging = false;
        changed.notify_all();
        if (!status.ok() && !absl::IsFailedPrecondition(status))
          return status;
        continue;
      }
      GstMiniObject* raw{};
      const auto flow = WaitProgramHandoff(handoff, &raw);
      Item item(raw, gst_mini_object_unref);
      if (flow == GST_FLOW_ERROR)
        return absl::DataLossError("Program branch handoff failed");
      if (!item)
        continue;
      if (GST_IS_EVENT(item.get())) {
        auto* event = GST_EVENT_CAST(item.get());
        switch (GST_EVENT_TYPE(event)) {
          case GST_EVENT_CAPS: {
            const auto status = Caps(event);
            if (!status.ok())
              return status;
            break;
          }
          case GST_EVENT_FLUSH_STOP:
            if (gst_event_get_seqnum(event) == pending_flush)
              pending_flush = GST_SEQNUM_INVALID;
            break;
          case GST_EVENT_EOS: {
            {
              std::lock_guard<std::mutex> lock(mutex);
              if (generation != taken || pending_flush != GST_SEQNUM_INVALID)
                break;
              draining = true;
            }
            return sink->Finish();
          }
          default:
            break;
        }
        continue;
      }
      const auto status = Submit(std::move(item), taken);
      if (!status.ok()) {
        std::lock_guard<std::mutex> lock(mutex);
        if (absl::IsAborted(status) && (generation != taken || cancelled))
          continue;
        return status;
      }
    }
  }

  void Work() {
    auto output = VaProgramSink::Create(config);
    std::unique_ptr<media::AudioPlaylist> track;
    auto result = output.status();
    Stream gpu;
    if (result.ok()) {
      auto runtime = hipSetDevice(config.device);
      if (runtime == hipSuccess)
        runtime = hipStreamCreateWithFlags(&gpu.value, hipStreamNonBlocking);
      if (runtime != hipSuccess)
        result = absl::InternalError(hipGetErrorString(runtime));
    }
    if (result.ok() && audio_config) {
      auto made = media::AudioPlaylist::Create(audio_config->reader, audio_config->chapters);
      if (!made.ok())
        result = made.status();
      else if (
          (*made)->format().rate != config.audio->format.rate ||
          (*made)->format().channels != config.audio->format.channels)
        result = absl::InvalidArgumentError("Program branch audio format differs from the sink");
      else
        track = std::move(*made);
    }
    if (result.ok()) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        sink = output->get();
        audio = track.get();
        stream = &gpu;
        opened = true;
        changed.notify_all();
      }
      if (panorama)
        watermark.emplace();
      if (rink_config)
        rink_map.emplace(rink_config->map, rink_config->options);
      result = Run();
      // The completed VA import fenced the renders on this device/thread.
      watermark.reset();
      rink_map.reset();
    }
    EndProgramHandoff(
        handoff,
        result.ok()                     ? GST_FLOW_EOS
            : absl::IsCancelled(result) ? GST_FLOW_FLUSHING
                                        : GST_FLOW_ERROR,
        result.ToString().c_str());
    {
      std::lock_guard<std::mutex> lock(mutex);
      sink = nullptr;
      audio = nullptr;
    }
    track.reset();
    if (output.ok())
      output->reset();
    if (gpu.value) {
      const auto retired = hipStreamDestroy(gpu.value);
      gpu.value = nullptr;
      if (retired != hipSuccess && result.ok())
        result = absl::InternalError(hipGetErrorString(retired));
    }
    std::lock_guard<std::mutex> lock(mutex);
    completion = cancelled && result.ok() ? absl::CancelledError("Program branch cancelled") : result;
    ended = true;
    changed.notify_all();
  }

  absl::Status Control(std::function<absl::Status()> action, bool seek = false) {
    std::lock_guard<std::mutex> serial(controller);
    std::unique_lock<std::mutex> lock(mutex);
    if (ended || draining || cancelled || !sink)
      return completion.ok() ? absl::FailedPreconditionError("Program branch has ended") : completion;
    if (seek) {
      if (!sink->InterruptTimeline())
        return absl::FailedPreconditionError("Encoding output cannot seek");
      ++generation;
    }
    command = std::move(action);
    acknowledging = true;
    changed.notify_all();
    WakeProgramHandoff(handoff);
    changed.wait(lock, [&] { return !acknowledging || ended; });
    if (acknowledging)
      return completion.ok() ? absl::FailedPreconditionError("Program branch ended before control") : completion;
    return response;
  }
};

VaProgramBridge::VaProgramBridge(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::Create(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    gpu::RgbResizeFilter filter,
    std::optional<VaBridgeAudio> audio) {
  return Open(handoff, sink, filter, std::move(audio), std::nullopt);
}
absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::Create(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    gpu::RgbResizeFilter filter,
    std::optional<VaBridgeAudio> audio,
    FrameCompleted completed,
    std::optional<VaBridgeRinkMap> rink_map) {
  return Open(handoff, sink, filter, std::move(audio), std::nullopt, std::move(completed), std::move(rink_map));
}

absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::CreateStitchedArchive(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    std::optional<VaBridgeAudio> audio) {
  return CreateStitchedArchive(
      handoff, sink, std::move(audio), {sink.video.width, sink.video.height}, ArchiveInterpolation::kDefault);
}

absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::CreateStitchedArchive(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    std::optional<VaBridgeAudio> audio,
    std::pair<int, int> panorama,
    ArchiveInterpolation interpolation,
    FrameCompleted completed,
    std::optional<VaBridgeRinkMap> rink_map) {
  if (panorama.first < sink.video.width || panorama.second < sink.video.height)
    return absl::InvalidArgumentError("Stitched archives cannot upscale the panorama");
  if (sink.kind != VaProgramSinkKind::kHevcMp4)
    return absl::InvalidArgumentError("Stitched archive requires a hardware HEVC output");
  const auto filter = playcropper::VaArchiveFilter(interpolation);
  if (!filter.ok())
    return filter.status();
  return Open(handoff, sink, *filter, std::move(audio), panorama, std::move(completed), std::move(rink_map));
}

absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::Open(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    gpu::RgbResizeFilter filter,
    std::optional<VaBridgeAudio> audio,
    std::optional<std::pair<int, int>> panorama,
    FrameCompleted completed,
    std::optional<VaBridgeRinkMap> rink_map) {
  if (!handoff || g_strcmp0(G_OBJECT_TYPE_NAME(handoff), "ProgramHandoffSink") ||
      sink.audio.has_value() != audio.has_value())
    return absl::InvalidArgumentError("Program bridge needs its handoff sink and matching audio configuration");
  // The map goes into what is encoded. A preview and a discarded picture stay clean.
  if (rink_map &&
      (!rink_map->map || sink.kind == VaProgramSinkKind::kDiscard || sink.kind == VaProgramSinkKind::kPreview))
    return absl::InvalidArgumentError("A rink map needs its prepared map and an encoded output");
  if (filter != gpu::RgbResizeFilter::kNearest && filter != gpu::RgbResizeFilter::kBilinear &&
      filter != gpu::RgbResizeFilter::kArea && filter != gpu::RgbResizeFilter::kCubic &&
      filter != gpu::RgbResizeFilter::kLanczos)
    return absl::InvalidArgumentError("Unsupported Program bridge resize filter");
  if (!valid_video_colorimetry(sink.video.colorimetry))
    return absl::InvalidArgumentError("Program bridge needs known output colorimetry");
  if (audio && audio->source_offset > uint64_t(INT64_MAX))
    return absl::InvalidArgumentError("Invalid Program audio source offset");
  auto bridge = std::unique_ptr<VaProgramBridge>(
      new VaProgramBridge(std::make_unique<Impl>(handoff, sink, filter, std::move(audio), panorama)));
  auto& impl = *bridge->impl_;
  impl.completed = std::move(completed);
  impl.rink_config = std::move(rink_map);
  try {
    impl.worker = std::thread([&impl] { impl.Work(); });
  } catch (const std::system_error& error) {
    return absl::ResourceExhaustedError(error.what());
  }
  std::unique_lock<std::mutex> lock(impl.mutex);
  impl.changed.wait(lock, [&] { return impl.opened || impl.ended; });
  if (!impl.opened)
    return impl.completion;
  return bridge;
}
absl::StatusOr<std::unique_ptr<VaProgramBridge>> VaProgramBridge::Create(
    GstElement* handoff,
    const VaProgramSinkConfig& sink,
    ArchiveInterpolation archive_method,
    std::optional<VaBridgeAudio> audio) {
  auto filter = playcropper::VaArchiveFilter(archive_method);
  if (!filter.ok())
    return filter.status();
  return Create(handoff, sink, *filter, std::move(audio));
}

VaProgramBridge::~VaProgramBridge() {
  Cancel();
  if (impl_->worker.joinable())
    impl_->worker.join();
}
void VaProgramBridge::Cancel() {
  auto& impl = *impl_;
  {
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.ended || impl.cancelled)
      return;
    impl.cancelled = true;
    if (impl.sink)
      impl.sink->Cancel();
    if (impl.audio)
      impl.audio->Cancel();
    impl.changed.notify_all();
  }
  EndProgramHandoff(impl.handoff, GST_FLOW_FLUSHING);
}
absl::Status VaProgramBridge::Wait() {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  impl_->changed.wait(lock, [&] { return impl_->ended; });
  return impl_->completion;
}
absl::Status VaProgramBridge::SetPaused(bool paused) {
  return impl_->Control([&] {
    auto status = impl_->sink->SetPaused(paused);
    if (status.ok())
      impl_->paused = paused;
    return status;
  });
}
absl::Status VaProgramBridge::Poll() {
  return impl_->Control([&] { return impl_->sink->Poll(); });
}
absl::Status VaProgramBridge::SetAudioMuted(bool muted) {
  return impl_->Control([&] { return impl_->sink->SetAudioMuted(muted); });
}
absl::Status VaProgramBridge::SetWindow(uintptr_t window) {
  return impl_->Control([&] { return impl_->sink->SetWindow(window); });
}
absl::Status VaProgramBridge::SetPreviewVisible(bool visible, GstClockTime minimum_time) {
  return impl_->Control([&] { return impl_->sink->SetPreviewVisible(visible, minimum_time); });
}
absl::StatusOr<bool> VaProgramBridge::PreviewReady() {
  bool ready = false;
  auto status = impl_->Control([&] {
    auto result = impl_->sink->PreviewReady();
    if (result.ok())
      ready = *result;
    return result.status();
  });
  if (!status.ok())
    return status;
  return ready;
}
absl::Status VaProgramBridge::BeginSeek(guint32 flush_sequence) {
  if (flush_sequence == GST_SEQNUM_INVALID)
    return absl::InvalidArgumentError("Program seek needs the graph flush sequence number");
  return impl_->Control(
      [&] {
        if (impl_->paused) {
          const auto resumed = impl_->sink->SetPaused(false);
          if (!resumed.ok())
            return resumed;
        }
        auto status = impl_->sink->ResetTimeline();
        if (!status.ok())
          return status;
        if (impl_->paused) {
          status = impl_->sink->SetPaused(true);
          if (!status.ok())
            return status;
        }
        impl_->pending_flush = flush_sequence;
        impl_->first = GST_CLOCK_TIME_NONE;
        impl_->frames = 0;
        if (impl_->rink_map)
          impl_->rink_map->Reset();
        return absl::OkStatus();
      },
      true);
}
absl::Status VaProgramBridge::SetAudioOrigin(GstClockTime source_offset) {
  if (source_offset > uint64_t(INT64_MAX))
    return absl::InvalidArgumentError("Invalid Program audio source offset");
  return impl_->Control([&] {
    if (!impl_->audio_config)
      return absl::FailedPreconditionError("The Program branch has no recorded audio");
    impl_->audio_config->source_offset = source_offset;
    return absl::OkStatus();
  });
}
} // namespace hm::program
