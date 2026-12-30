#include "hstream/src/libs/program/VaStereoSourceElement.h"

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

// The thread's work: the reader's whole life.
absl::Status Play(Source& source) {
  const auto& settings = source.settings;
  // The device's render node, as the reader's owners name it.
  char pci[32]{};
  if (const auto device = hipDeviceGetPCIBusId(pci, sizeof(pci), static_cast<int>(settings.gpu_id));
      device != hipSuccess)
    return absl::InvalidArgumentError(std::string("Cannot select AMD GPU: ") + hipGetErrorString(device));
  const std::filesystem::path render_node(std::string("/dev/dri/by-path/pci-") + pci + "-render");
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
  GstClockTime start;
  {
    std::lock_guard lock(source.mutex);
    config.frame_offsets = source.offsets;
    start = source.start;
  }
  auto reader = gpu::VaStereoVideo::Create(config, [&] { return source.interrupted.load(); });
  if (!reader.ok())
    return reader.status();
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto& track = (*reader)->video_info(camera);
    const auto& named = settings.cameras[camera];
    if (int64_t(track.fps_n) * named.fps_d != int64_t(named.fps_n) * track.fps_d)
      return absl::FailedPreconditionError(
          "Camera " + std::to_string(camera) + " plays at " + std::to_string(track.fps_n) + "/" +
          std::to_string(track.fps_d) + " frames a second, and its source was made for " + std::to_string(named.fps_n) +
          "/" + std::to_string(named.fps_d));
  }
  if (const auto positioned = (*reader)->Seek(start); !positioned.ok())
    return positioned;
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
    const auto following = (*reader)->Peek();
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
    const auto next = pump.PushNext(**reader, &timing);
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
  const auto status = Play(source);
  {
    std::lock_guard lock(source.mutex);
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

} // namespace hm::program
