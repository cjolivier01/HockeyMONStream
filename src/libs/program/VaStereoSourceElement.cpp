#include "hstream/src/libs/program/VaStereoSourceElement.h"

#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"

namespace hm::program {

bool operator==(const VaStereoChapterIdentity& a, const VaStereoChapterIdentity& b) {
  return a.device == b.device && a.inode == b.inode && a.size == b.size && a.modified_s == b.modified_s &&
      a.modified_ns == b.modified_ns && a.changed_s == b.changed_s && a.changed_ns == b.changed_ns;
}

namespace {
// One chapter's file as a stat of its path shows it now; nothing where the path cannot be asked.
std::optional<VaStereoChapterIdentity> ReadChapter(const std::filesystem::path& file) {
  struct stat now{};
  if (stat(file.c_str(), &now))
    return std::nullopt;
  return VaStereoChapterIdentity{
      static_cast<uint64_t>(now.st_dev),
      static_cast<uint64_t>(now.st_ino),
      static_cast<int64_t>(now.st_size),
      static_cast<int64_t>(now.st_mtim.tv_sec),
      static_cast<int64_t>(now.st_mtim.tv_nsec),
      static_cast<int64_t>(now.st_ctim.tv_sec),
      static_cast<int64_t>(now.st_ctim.tv_nsec)};
}
} // namespace

std::optional<VaStereoChapterIdentities> ReadVaStereoChapters(
    const std::array<std::vector<std::filesystem::path>, 2>& chapters) {
  VaStereoChapterIdentities seen;
  for (size_t camera = 0; camera < 2; ++camera) {
    seen[camera].reserve(chapters[camera].size());
    for (const auto& file : chapters[camera]) {
      const auto chapter = ReadChapter(file);
      if (!chapter)
        return std::nullopt;
      seen[camera].push_back(*chapter);
    }
  }
  return seen;
}

bool VaStereoChaptersAre(
    const std::array<std::vector<std::filesystem::path>, 2>& chapters,
    const VaStereoChapterIdentities& seen) {
  for (size_t camera = 0; camera < 2; ++camera) {
    if (chapters[camera].empty() || chapters[camera].size() != seen[camera].size())
      return false;
    for (size_t chapter = 0; chapter < chapters[camera].size(); ++chapter) {
      const auto now = ReadChapter(chapters[camera][chapter]);
      if (!now || *now != seen[camera][chapter])
        return false;
    }
  }
  return true;
}

absl::StatusOr<std::filesystem::path> VaStereoRenderNode(unsigned gpu_id) {
  char pci[32]{};
  if (const auto device = hipDeviceGetPCIBusId(pci, sizeof(pci), static_cast<int>(gpu_id)); device != hipSuccess)
    return absl::InvalidArgumentError(std::string("Cannot select AMD GPU: ") + hipGetErrorString(device));
  return std::filesystem::path(std::string("/dev/dri/by-path/pci-") + pci + "-render");
}

gpu::VaStereoVideoConfig VaStereoReaderConfig(
    const VaStereoSourceSettings& settings,
    const std::filesystem::path& render_node,
    const std::array<double, 2>& frame_offsets) {
  gpu::VaStereoVideoConfig config;
  for (size_t camera = 0; camera < 2; ++camera) {
    config.readers[camera] = {
        settings.cameras[camera].codec,
        settings.decoded_format,
        render_node,
        settings.queued_pairs,
        settings.operation_timeout,
        settings.cancellation_poll,
        settings.reader_pool_frames,
        settings.read_ahead};
    config.chapters[camera] = settings.cameras[camera].chapters;
  }
  config.frame_offsets = frame_offsets;
  return config;
}

absl::StatusOr<VaStereoLentReader> OpenVaStereoReader(
    const gpu::VaStereoVideoConfig& config,
    const std::function<bool()>& stopped) {
  // Each chapter as it is before the reader reads it, for the source this reader may be given to: a
  // chapter that changes between this and the reader's own look at it is then one that has changed.
  auto seen = ReadVaStereoChapters(config.chapters);
  auto made = gpu::VaStereoVideo::Create(config, stopped);
  if (!made.ok())
    return made.status();
  VaStereoLentReader opened;
  opened.reader = std::move(*made);
  opened.config = config;
  opened.chapters = seen ? std::move(*seen) : VaStereoChapterIdentities{};
  return opened;
}

absl::Status VaStereoRatesAre(const gpu::VaStereoVideo& reader, const VaStereoSourceSettings& settings) {
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto& track = reader.video_info(camera);
    const auto& named = settings.cameras[camera];
    if (int64_t(track.fps_n) * named.fps_d != int64_t(named.fps_n) * track.fps_d)
      return absl::FailedPreconditionError(
          "Camera " + std::to_string(camera) + " plays at " + std::to_string(track.fps_n) + "/" +
          std::to_string(track.fps_d) + " frames a second, and its source was made for " +
          std::to_string(named.fps_n) + "/" + std::to_string(named.fps_d));
  }
  return absl::OkStatus();
}

namespace {

// What the element's functions and its thread share. The thread reads the settings and the position
// once, when it starts; everything else here changes under the mutex, but for the interruption, which a
// thread that posts a message must be able to ask for without it.
struct Source {
  VaStereoSourceSettings settings;
  std::unique_ptr<VaStereoSourceBin> chain;
  GstElement* mux = nullptr;

  std::mutex mutex;
  std::condition_variable changed;
  GstClockTime start = 0;
  std::array<double, 2> offsets{};
  // The pairs to deliver, or zero.
  uint64_t limit = 0;
  uint64_t pairs = 0;
  std::optional<VaStereoFirstPair> first;
  // The element has been started: it is not started a second time.
  bool started = false;
  // The thread is at work: it has been made and has not finished.
  bool at_work = false;
  // A graceful end was asked for.
  bool finish = false;
  // The owner holds the source between two pairs; and the thread stands: it reads no pair now.
  bool held = false, standing = false;
  // The end of the stream is queued behind the pairs taken.
  bool ended = false;
  // A reader the element was given before its start, for its thread to use or to destroy; whether the
  // thread used it, and whether it used it where it stood, without placing it; and the reader the thread
  // left when it ended in order or by an interruption, until it is taken. What is here when the element
  // goes ends with it.
  std::optional<VaStereoLentReader> given, left;
  // The giver's word for the thread's taking of `given` (GiveReader): it stands and goes with `given`.
  std::function<void()> given_taken;
  bool used_given = false, given_stood = false;
  std::atomic<bool> interrupted{false};
  std::thread thread;
};

struct HmVaStereoSource {
  GstBin parent;
  Source* source;
};
struct HmVaStereoSourceClass {
  GstBinClass parent;
};

G_DEFINE_TYPE(HmVaStereoSource, hm_va_stereo_source, GST_TYPE_BIN)

Source* Of(GstElement* element) {
  return G_TYPE_CHECK_INSTANCE_TYPE(element, hm_va_stereo_source_get_type())
      ? reinterpret_cast<HmVaStereoSource*>(element)->source
      : nullptr;
}

void InterruptSource(Source& source) {
  source.interrupted.store(true);
  source.chain->pump().Interrupt();
  source.changed.notify_all();
}

// Whether two readers' decoders are configured alike, value for value.
bool SameDecoders(const gpu::VaVideoReaderConfig& a, const gpu::VaVideoReaderConfig& b) {
  return a.codec == b.codec && a.format == b.format && a.render_node == b.render_node &&
      a.maximum_queued_frames == b.maximum_queued_frames && a.operation_timeout == b.operation_timeout &&
      a.cancellation_poll_interval == b.cancellation_poll_interval &&
      a.maximum_output_surfaces == b.maximum_output_surfaces && a.read_ahead.time == b.read_ahead.time &&
      a.read_ahead.bytes == b.read_ahead.bytes && a.read_ahead.buffers == b.read_ahead.buffers;
}

// Whether a reader that was made from `made` is the reader a source configured by `wanted` would make:
// the same chapters and frame offsets, which the reader itself answers for, and the same decoders.
bool ReaderServes(const VaStereoLentReader& lent, const gpu::VaStereoVideoConfig& wanted) {
  return lent.reader && lent.reader->uses_sources(wanted.chapters, wanted.frame_offsets) &&
      lent.config.chapters == wanted.chapters && lent.config.frame_offsets == wanted.frame_offsets &&
      SameDecoders(lent.config.readers[0], wanted.readers[0]) &&
      SameDecoders(lent.config.readers[1], wanted.readers[1]);
}

// The thread's work. The reader it works with is `kept`'s from the moment there is one, and stays there
// when the work ends, however it ends: the thread decides then whether the reader is left or destroyed.
absl::Status Play(Source& source, VaStereoLentReader* kept) {
  const auto& settings = source.settings;
  // The device's render node, as the reader's owners name it.
  const auto render_node = VaStereoRenderNode(settings.gpu_id);
  if (!render_node.ok())
    return render_node.status();
  GstClockTime start;
  std::array<double, 2> offsets;
  std::optional<VaStereoLentReader> given;
  {
    std::function<void()> word;
    {
      // The thread's own taking of what the element was given: under the lock the taking back is under
      // (TakeGivenReader), so that one of the two has the reader and the other finds none.
      std::lock_guard lock(source.mutex);
      offsets = source.offsets;
      start = source.start;
      given = std::move(source.given);
      source.given.reset();
      word = std::move(source.given_taken);
      source.given_taken = nullptr;
    }
    // The giver's word that the reader is this thread's, with no lock held.
    if (given && word)
      word();
  }
  const gpu::VaStereoVideoConfig config = VaStereoReaderConfig(settings, *render_node, offsets);
  // The reader `kept` holds, placed: each camera plays at the rate the source was made for, and the reader
  // stands at the first pair at or after the source's start.
  const auto place = [&]() -> absl::Status {
    if (const auto rates = VaStereoRatesAre(*kept->reader, settings); !rates.ok())
      return rates;
    return kept->reader->Seek(start);
  };
  // The reader the element was given, where it is the reader this source would make now: it has only to
  // be placed. A reader holds a chapter to what it read of it when it was made only where it opens that
  // chapter, so a chapter that changed since, and that this source is not placed in, would end the run
  // where the reading comes to it, when a reader made now reads it as it is and plays on. So every
  // chapter is asked first, by one stat each (VaStereoChaptersAre). A given reader of other cameras or
  // other settings, one of whose chapters has changed, and one that cannot be placed, ends before a new
  // one is made, so that there are never two; the source then goes on as one that was given none, and
  // says what such a source says.
  //
  // A reader that was made ahead of this source and stands at the source's own start, unread, is where a
  // placing would put it: a placing leaves a state that depends on its time alone (VaStereoVideo::Seek), and
  // nothing has read the reader since. It is not placed again, which was most of a source's start; its
  // cameras' rates are asked all the same.
  if (given && ReaderServes(*given, config) && VaStereoChaptersAre(config.chapters, given->chapters)) {
    const bool stands = given->placed && *given->placed == start;
    kept->reader = std::move(given->reader);
    kept->config = config;
    kept->chapters = std::move(given->chapters);
    if ((stands ? VaStereoRatesAre(*kept->reader, settings) : place()).ok()) {
      std::lock_guard lock(source.mutex);
      source.used_given = true;
      source.given_stood = stands;
    } else {
      kept->reader.reset();
    }
  }
  given.reset();
  if (!kept->reader) {
    auto opened = OpenVaStereoReader(config, [&] { return source.interrupted.load(); });
    if (!opened.ok())
      return opened.status();
    *kept = std::move(*opened);
    if (const auto placed = place(); !placed.ok())
      return placed;
  }
  gpu::VaStereoVideo* const reader = kept->reader.get();
  auto& pump = source.chain->pump();
  const auto poll = std::chrono::nanoseconds(settings.cancellation_poll);
  for (;;) {
    {
      std::unique_lock lock(source.mutex);
      // A finish is taken behind the first pair. A stream has a pair before its end: the chain's mux
      // sends the stream's end from a task that an input's first pair starts, and a graph's stages start
      // their own work with a first picture; an end with nothing before it reaches no sink in order. So
      // a source that is finished before it has handed a pair on hands its first on, held or not.
      if (source.finish && source.pairs)
        break;
      // Held by its owner, or every pair of a bounded source taken: no pair is read. The owner lets the
      // hold go or finishes the stream; no end is queued before.
      const auto stands = [&] {
        return (source.held && !source.finish) || (source.limit && source.pairs >= source.limit);
      };
      if (stands()) {
        source.standing = true;
        source.changed.notify_all();
        while (!source.finish && !source.interrupted.load() && stands())
          source.changed.wait_for(lock, poll);
        source.standing = false;
        if (source.interrupted.load())
          return absl::AbortedError("Camera source generation interrupted");
        continue;
      }
    }
    // The chain takes a pair when it has room for one. While it has none the thread goes on looking
    // for a finish: a graph that is paused, or held by one of its stages, has none for as long as that
    // lasts.
    const auto room = pump.AwaitRoom(poll);
    if (!room.ok())
      return room.status();
    if (!*room)
      continue;
    // The recording's end is looked for before a pair is pushed: a push that finds no pair queues the end
    // with it, and the end waits for the pairs before it (below the loop).
    const auto following = reader->Peek();
    if (!following.ok())
      return following.status();
    if (!*following) {
      // No pair at the first look: the source was put at the recording's end, or behind its last pair,
      // and has nothing to play. An end queued here would never leave the chain: its mux sends the
      // stream's end from a task that an input's first pair starts. Such a start is a failure, in the
      // words the AMD launcher refuses it with.
      std::lock_guard lock(source.mutex);
      if (!source.pairs)
        return absl::FailedPreconditionError("The requested start has no complete stereo frame");
      break;
    }
    {
      // The first pair is known before it is handed on.
      std::lock_guard lock(source.mutex);
      if (!source.first)
        source.first =
            VaStereoFirstPair{(*following)->time, {(*following)->cameras[0].info, (*following)->cameras[1].info}};
    }
    gpu::StereoPairTiming timing{};
    const auto next = pump.PushNext(*reader, &timing);
    if (!next.ok())
      return next.status();
    // The look keeps the pair it found, and the push reads that pair or fails (VaStereoVideo::Read); only
    // this thread reads, and only this thread ends the chain while it is at work. A push that found no
    // pair here would have queued the end ahead of the wait below, so it is a failure and no end.
    if (!*next)
      return absl::InternalError("The cameras gave no pair after the look that found one");
    std::lock_guard lock(source.mutex);
    ++source.pairs;
    source.changed.notify_all();
  }
  uint64_t taken;
  {
    // Past its last pair: the thread reads no further pair, whatever it waits for from here.
    std::lock_guard lock(source.mutex);
    taken = source.pairs;
    source.standing = true;
  }
  source.changed.notify_all();
  // Both cameras stay open until every pair taken has left the graph, where the owner counts that: an end
  // queued earlier can pass a picture that is still in work further on, which is then refused.
  if (settings.pairs_out) {
    // On the owner's clock where it gives one: the time the owner says nothing can come out in is no
    // part of the wait.
    const auto now = [&]() -> GstClockTime {
      if (settings.wait_clock)
        return settings.wait_clock();
      return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count();
    };
    const GstClockTime deadline = now() + settings.operation_timeout;
    for (;;) {
      const uint64_t out = settings.pairs_out();
      if (out >= taken)
        break;
      if (source.interrupted.load())
        return absl::AbortedError("Camera source generation interrupted");
      if (now() >= deadline)
        return absl::DeadlineExceededError(
            "Timed out waiting for final stereo pair (" + std::to_string(out) + "/" + std::to_string(taken) + ")");
      std::unique_lock lock(source.mutex);
      source.changed.wait_for(lock, poll, [&] { return source.interrupted.load(); });
    }
  }
  const auto ended = pump.End();
  if (ended.ok()) {
    std::lock_guard lock(source.mutex);
    source.ended = true;
  }
  return ended;
}

void Run(HmVaStereoSource* element) {
  auto& source = *element->source;
  VaStereoLentReader kept;
  const auto status = Play(source, &kept);
  // The reader is left with the element where the work ended in order, or by the owner's interruption:
  // it is whole then, at worst unplaced by a read that was interrupted, and the source that follows places
  // it. A reader the work failed with, or could not place, is retired or stands nowhere: it ends here, on
  // its thread, before the thread is seen to have ended.
  const bool whole = kept.reader && (status.ok() || (absl::IsAborted(status) && source.interrupted.load()));
  if (!whole)
    kept.reader.reset();
  {
    std::lock_guard lock(source.mutex);
    if (whole)
      source.left = std::move(kept);
    source.at_work = false;
  }
  source.changed.notify_all();
  // An interruption is the owner's own doing, and it reports what it interrupted for.
  if (!status.ok() && !source.interrupted.load())
    GST_ELEMENT_ERROR(
        element, RESOURCE, READ, ("%s", std::string(status.message()).c_str()), ("%s", status.ToString().c_str()));
}

void Join(Source& source) {
  if (source.thread.joinable())
    source.thread.join();
}

GstStateChangeReturn ChangeState(GstElement* element, GstStateChange transition) {
  auto* self = reinterpret_cast<HmVaStereoSource*>(element);
  auto& source = *self->source;
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    bool started;
    {
      std::lock_guard lock(source.mutex);
      started = source.started;
    }
    if (started) {
      GST_ELEMENT_ERROR(element, CORE, STATE_CHANGE, ("A stereo source plays once"), (nullptr));
      return GST_STATE_CHANGE_FAILURE;
    }
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    InterruptSource(source);
  const auto result = GST_ELEMENT_CLASS(hm_va_stereo_source_parent_class)->change_state(element, transition);
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED && result != GST_STATE_CHANGE_FAILURE) {
    // The chain's inputs are started: from here they take what they are pushed.
    std::lock_guard lock(source.mutex);
    source.started = source.at_work = true;
    source.thread = std::thread(Run, self);
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    Join(source);
  return result;
}

gboolean SendEvent(GstElement* element, GstEvent* event) {
  auto& source = *reinterpret_cast<HmVaStereoSource*>(element)->source;
  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
    std::unique_lock lock(source.mutex);
    // A source that is at work, or that has queued its end, ends by itself and in order.
    if (source.at_work || source.ended) {
      source.finish = true;
      lock.unlock();
      source.changed.notify_all();
      gst_event_unref(event);
      return TRUE;
    }
  }
  return GST_ELEMENT_CLASS(hm_va_stereo_source_parent_class)->send_event(element, event);
}

void Dispose(GObject* object) {
  auto* self = reinterpret_cast<HmVaStereoSource*>(object);
  // An element that is dropped while it plays has had no state change to stop its thread, and the bin
  // lets its children go next.
  if (self->source && self->source->chain) {
    InterruptSource(*self->source);
    Join(*self->source);
  }
  G_OBJECT_CLASS(hm_va_stereo_source_parent_class)->dispose(object);
}

void Finalize(GObject* object) {
  auto* self = reinterpret_cast<HmVaStereoSource*>(object);
  if (self->source) {
    if (self->source->mux)
      gst_object_unref(self->source->mux);
    delete self->source;
  }
  G_OBJECT_CLASS(hm_va_stereo_source_parent_class)->finalize(object);
}

void hm_va_stereo_source_class_init(HmVaStereoSourceClass* klass) {
  G_OBJECT_CLASS(klass)->dispose = Dispose;
  G_OBJECT_CLASS(klass)->finalize = Finalize;
  GST_ELEMENT_CLASS(klass)->change_state = ChangeState;
  GST_ELEMENT_CLASS(klass)->send_event = SendEvent;
}

void hm_va_stereo_source_init(HmVaStereoSource* self) {
  self->source = nullptr;
}

} // namespace

absl::StatusOr<GstElement*> VaStereoSourceElement::Create(const VaStereoSourceSettings& settings) {
  for (const auto& camera : settings.cameras) {
    if (camera.chapters.empty())
      return absl::InvalidArgumentError("A stereo source requires chapters for both cameras");
    if (camera.fps_n <= 0 || camera.fps_d <= 0)
      return absl::InvalidArgumentError("A stereo source requires each camera's frame rate");
  }
  if (settings.decoded_format != GST_VIDEO_FORMAT_P010_10LE && settings.decoded_format != GST_VIDEO_FORMAT_NV12)
    return absl::InvalidArgumentError("A stereo source decodes to P010 or to NV12");
  if (!settings.queued_pairs || !settings.reader_pool_frames || !settings.operation_timeout ||
      !settings.cancellation_poll || !GST_CLOCK_TIME_IS_VALID(settings.operation_timeout) ||
      !GST_CLOCK_TIME_IS_VALID(settings.cancellation_poll))
    return absl::InvalidArgumentError("A stereo source requires its queue, its pools and its two waits");
  VaStereoSourceConfig chain_config{};
  for (size_t camera = 0; camera < 2; ++camera)
    chain_config.cameras[camera] = {
        settings.cameras[camera].correction,
        settings.cameras[camera].display_width,
        settings.cameras[camera].display_height};
  chain_config.gpu_id = settings.gpu_id;
  chain_config.queued_pairs = settings.queued_pairs;
  chain_config.converter_buffers = settings.queued_pairs;
  auto chain = VaStereoSourceBin::Create(chain_config);
  if (!chain.ok())
    return chain.status();
  auto* element = GST_ELEMENT(g_object_new(hm_va_stereo_source_get_type(), "name", "multi_src_bin", nullptr));
  auto* source = new Source;
  reinterpret_cast<HmVaStereoSource*>(element)->source = source;
  source->settings = settings;
  source->chain = std::move(*chain);
  source->mux = gst_bin_get_by_name(GST_BIN(source->chain->element()), "mux");
  GstPad* inner = gst_element_get_static_pad(source->chain->element(), "src");
  const bool attached = source->mux && inner && gst_bin_add(GST_BIN(element), source->chain->element()) &&
      gst_element_add_pad(element, gst_ghost_pad_new("src", inner));
  if (inner)
    gst_object_unref(inner);
  if (!attached) {
    gst_object_ref_sink(element);
    gst_object_unref(element);
    return absl::InternalError("Could not assemble the stereo source element");
  }
  return element;
}

bool VaStereoSourceElement::Is(GstElement* element) {
  return element && Of(element);
}

const VaStereoSourceSettings* VaStereoSourceElement::Settings(GstElement* element) {
  const auto* source = element ? Of(element) : nullptr;
  return source ? &source->settings : nullptr;
}

GstElement* VaStereoSourceElement::Mux(GstElement* element) {
  const auto* source = element ? Of(element) : nullptr;
  return source ? source->mux : nullptr;
}

absl::Status VaStereoSourceElement::Position(
    GstElement* element,
    GstClockTime start,
    const std::array<double, 2>& frame_offsets) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return absl::InvalidArgumentError("Not a stereo source element");
  if (!GST_CLOCK_TIME_IS_VALID(start))
    return absl::InvalidArgumentError("A stereo source begins at a time");
  std::lock_guard lock(source->mutex);
  if (source->started)
    return absl::FailedPreconditionError("A stereo source is positioned before it starts");
  source->start = start;
  source->offsets = frame_offsets;
  return absl::OkStatus();
}

absl::Status VaStereoSourceElement::BoundPairs(GstElement* element, uint64_t pairs) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return absl::InvalidArgumentError("Not a stereo source element");
  if (!pairs)
    return absl::InvalidArgumentError("A bounded stereo source delivers at least one pair");
  std::lock_guard lock(source->mutex);
  if (source->started)
    return absl::FailedPreconditionError("A stereo source is bounded before it starts");
  source->limit = pairs;
  return absl::OkStatus();
}

VaStereoPairLimit VaStereoSourceElement::Limit(GstElement* element, uint64_t* pairs) {
  auto* source = element ? Of(element) : nullptr;
  if (pairs)
    *pairs = 0;
  if (!source)
    return VaStereoPairLimit::kNone;
  std::lock_guard lock(source->mutex);
  if (pairs)
    *pairs = source->limit;
  if (!source->limit)
    return VaStereoPairLimit::kNone;
  return source->pairs >= source->limit ? VaStereoPairLimit::kDelivered : VaStereoPairLimit::kPending;
}

void VaStereoSourceElement::Finish(GstElement* element, GstClockTime wait) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return;
  std::unique_lock lock(source->mutex);
  if (!source->at_work)
    return;
  source->finish = true;
  source->changed.notify_all();
  source->changed.wait_for(lock, std::chrono::nanoseconds(wait), [&] { return !source->at_work; });
}

void VaStereoSourceElement::Interrupt(GstElement* element) {
  if (auto* source = element ? Of(element) : nullptr)
    InterruptSource(*source);
}

bool VaStereoSourceElement::Hold(GstElement* element, bool held, GstClockTime wait) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return true;
  std::unique_lock lock(source->mutex);
  source->held = held;
  source->changed.notify_all();
  return !held || source->changed.wait_for(lock, std::chrono::nanoseconds(wait), [&] {
    return !source->at_work || source->standing;
  });
}

bool VaStereoSourceElement::Held(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return false;
  std::lock_guard lock(source->mutex);
  return source->held;
}

std::optional<VaStereoFirstPair> VaStereoSourceElement::FirstPair(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::nullopt;
  std::lock_guard lock(source->mutex);
  return source->first;
}

std::optional<GstClockTime> VaStereoSourceElement::FirstPairTime(GstElement* element) {
  const auto first = FirstPair(element);
  return first ? std::optional<GstClockTime>(first->time) : std::nullopt;
}

uint64_t VaStereoSourceElement::Pairs(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return 0;
  std::lock_guard lock(source->mutex);
  return source->pairs;
}

std::optional<VaStereoLentReader> VaStereoSourceElement::TakeReader(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::nullopt;
  std::lock_guard lock(source->mutex);
  if (source->at_work || !source->left)
    return std::nullopt;
  std::optional<VaStereoLentReader> taken = std::move(source->left);
  source->left.reset();
  return taken;
}

std::optional<VaStereoLentReader> VaStereoSourceElement::GiveReader(
    GstElement* element,
    VaStereoLentReader lent,
    std::function<void()> taken) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::optional<VaStereoLentReader>(std::move(lent));
  // What the element was given before, if anything, ends outside the lock, and its word unsaid.
  std::optional<VaStereoLentReader> before;
  std::function<void()> unsaid;
  {
    std::lock_guard lock(source->mutex);
    if (source->started)
      return std::optional<VaStereoLentReader>(std::move(lent));
    before = std::move(source->given);
    source->given = std::move(lent);
    unsaid = std::move(source->given_taken);
    source->given_taken = std::move(taken);
  }
  return std::nullopt;
}

std::optional<VaStereoLentReader> VaStereoSourceElement::TakeGivenReader(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::nullopt;
  // The word that came with the reader goes outside the lock, unsaid.
  std::function<void()> unsaid;
  std::lock_guard lock(source->mutex);
  // A thread at work has what the element was given, or is about to take it: under this lock.
  if (source->at_work || !source->given)
    return std::nullopt;
  std::optional<VaStereoLentReader> back = std::move(source->given);
  source->given.reset();
  unsaid = std::move(source->given_taken);
  source->given_taken = nullptr;
  return back;
}

std::optional<gpu::VaStereoVideoConfig> VaStereoSourceElement::GivenReaderConfig(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::nullopt;
  std::lock_guard lock(source->mutex);
  return source->given ? std::optional<gpu::VaStereoVideoConfig>(source->given->config) : std::nullopt;
}

std::optional<GstClockTime> VaStereoSourceElement::GivenReaderPlace(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return std::nullopt;
  std::lock_guard lock(source->mutex);
  return source->given ? source->given->placed : std::nullopt;
}

bool VaStereoSourceElement::UsedGivenReader(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return false;
  std::lock_guard lock(source->mutex);
  return source->used_given;
}

bool VaStereoSourceElement::UsedGivenReaderWhereItStood(GstElement* element) {
  auto* source = element ? Of(element) : nullptr;
  if (!source)
    return false;
  std::lock_guard lock(source->mutex);
  return source->used_given && source->given_stood;
}

} // namespace hm::program
