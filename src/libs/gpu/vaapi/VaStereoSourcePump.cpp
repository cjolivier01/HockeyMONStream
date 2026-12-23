#include "hstream/src/libs/gpu/vaapi/VaStereoSourcePump.h"

#include <gst/app/gstappsrc.h>

#include <condition_variable>
#include <mutex>

namespace hm::gpu {
namespace {
struct Wake {
  std::mutex mutex;
  std::condition_variable changed;
  std::atomic<bool> interrupted{false};
  bool left_received = false;
  std::atomic<bool> waiting{false};
};

using WakeRef = std::shared_ptr<Wake>;
GstPadProbeReturn Dequeued(GstPad*, GstPadProbeInfo*, gpointer data) {
  auto& wake = **static_cast<WakeRef*>(data);
  // need-data can come only after the downstream chain returns. If that
  // chain is stalled, the queue still has a free slot as soon as it pops.
  if (wake.waiting.load()) {
    std::lock_guard lock(wake.mutex);
    wake.changed.notify_all();
  }
  return GST_PAD_PROBE_OK;
}
GstPadProbeReturn FirstLeftBuffer(GstPad*, GstPadProbeInfo*, gpointer data) {
  auto& wake = **static_cast<WakeRef*>(data);
  std::lock_guard lock(wake.mutex);
  // appsrc and the converter have already sent serialized CAPS to this pad.
  wake.left_received = true;
  wake.changed.notify_all();
  return GST_PAD_PROBE_OK;
}

absl::Status Flow(GstFlowReturn result) {
  if (result == GST_FLOW_OK)
    return absl::OkStatus();
  if (result == GST_FLOW_FLUSHING)
    return absl::AbortedError("Camera source generation is flushing");
  return absl::FailedPreconditionError(std::string("Camera appsrc refused delivery: ") + gst_flow_get_name(result));
}
} // namespace

struct VaStereoSourcePump::Impl {
  Impl(std::array<VaCameraSourceInput, 2> cameras, unsigned limit) : inputs(std::move(cameras)), limit(limit) {}
  std::array<VaCameraSourceInput, 2> inputs;
  const unsigned limit;
  std::array<GstAppSrc*, 2> sources{};
  std::array<GstPad*, 2> src_pads{};
  std::array<gulong, 2> dequeued{};
  GstPad* left = nullptr;
  gulong probe = 0;
  WakeRef wake = std::make_shared<Wake>();
  GstClockTime origin = GST_CLOCK_TIME_NONE;
  bool eos = false;
  absl::Status terminal;

  ~Impl() {
    if (probe)
      gst_pad_remove_probe(left, probe);
    if (left)
      gst_object_unref(left);
    for (size_t i = 0; i < sources.size(); ++i) {
      if (dequeued[i])
        gst_pad_remove_probe(src_pads[i], dequeued[i]);
      if (src_pads[i])
        gst_object_unref(src_pads[i]);
      if (sources[i])
        gst_object_unref(sources[i]);
    }
  }

  template <class Predicate>
  absl::Status WaitFor(Predicate ready) {
    std::unique_lock lock(wake->mutex);
    if (!ready() && !wake->interrupted.load()) {
      wake->waiting.store(true);
      wake->changed.wait(lock, [&] { return wake->interrupted.load() || ready(); });
      wake->waiting.store(false);
    }
    return wake->interrupted.load() ? absl::AbortedError("Camera source generation interrupted") : absl::OkStatus();
  }

  bool Room() const {
    return gst_app_src_get_current_level_buffers(sources[0]) < limit &&
        gst_app_src_get_current_level_buffers(sources[1]) < limit;
  }

  absl::StatusOr<bool> AwaitRoom(std::chrono::nanoseconds timeout) {
    if (eos)
      return true;
    std::unique_lock lock(wake->mutex);
    if (!Room() && !wake->interrupted.load()) {
      wake->waiting.store(true);
      wake->changed.wait_for(lock, timeout, [&] { return wake->interrupted.load() || Room(); });
      wake->waiting.store(false);
    }
    if (wake->interrupted.load())
      return absl::AbortedError("Camera source generation interrupted");
    return Room();
  }

  absl::Status End() {
    if (!eos && terminal.ok()) {
      for (auto* src : sources) {
        terminal = Flow(gst_app_src_end_of_stream(src));
        if (!terminal.ok())
          return terminal;
      }
      eos = true;
    }
    return terminal;
  }

  absl::StatusOr<bool> Push(VaStereoVideo& reader, StereoPairTiming* accepted) {
    if (eos)
      return false;
    // Only this thread can add buffers. A slot available on both branches
    // stays available while reading the pair. appsrc push itself never blocks.
    auto status = WaitFor([&] { return Room(); });
    if (!status.ok())
      return status;
    auto next = reader.Read([&] { return wake->interrupted.load(); });
    if (!next.ok())
      return next.status();
    if (wake->interrupted.load())
      return absl::AbortedError("Camera source generation interrupted");
    if (!*next) {
      status = End();
      if (!status.ok())
        return status;
      return false;
    }
    auto& pair = **next;
    if (!GST_CLOCK_TIME_IS_VALID(origin))
      origin = pair.time;
    if (pair.time < origin)
      return absl::DataLossError("Stereo source clock moved before its generation origin");
    const auto pts = pair.time - origin;
    auto left_sample = inputs[0].Prepare(pair.cameras[0], pair.sequence, pts, pair.duration);
    if (!left_sample.ok())
      return left_sample.status();
    auto right_sample = inputs[1].Prepare(pair.cameras[1], pair.sequence, pts, pair.duration);
    if (!right_sample.ok())
      return right_sample.status();
    status = Flow(gst_app_src_push_sample(sources[0], left_sample->get()));
    if (!status.ok())
      return status;
    if (probe) {
      // Different camera dimensions can make the mux choose different output
      // caps depending on which camera arrives first. Gate only the first pair.
      status = WaitFor([&] { return wake->left_received; });
      if (!status.ok())
        return status;
      gst_pad_remove_probe(left, probe);
      probe = 0;
    }
    status = Flow(gst_app_src_push_sample(sources[1], right_sample->get()));
    if (!status.ok())
      return status;
    if (accepted)
      *accepted = {pair.time, pair.duration};
    return true;
  }
};

VaStereoSourcePump::VaStereoSourcePump(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VaStereoSourcePump::~VaStereoSourcePump() = default;

absl::StatusOr<std::unique_ptr<VaStereoSourcePump>> VaStereoSourcePump::Create(
    std::array<GstElement*, 2> sources,
    GstPad* left_mux_sink,
    std::array<VaCameraSourceInput, 2> inputs,
    unsigned queued_frames) {
  if (!queued_frames || !GST_IS_APP_SRC(sources[0]) || !GST_IS_APP_SRC(sources[1]) || sources[0] == sources[1] ||
      !GST_IS_PAD(left_mux_sink) || GST_PAD_DIRECTION(left_mux_sink) != GST_PAD_SINK)
    return absl::InvalidArgumentError("Stereo pump requires two appsrcs, a mux sink pad and a queue limit");
  auto impl = std::make_unique<Impl>(std::move(inputs), queued_frames);
  for (size_t i = 0; i < sources.size(); ++i) {
    auto* appsrc = GST_APP_SRC(sources[i]);
    std::unique_ptr<GstCaps, decltype(&gst_caps_unref)> caps(gst_app_src_get_caps(appsrc), gst_caps_unref);
    if (caps || GST_STATE(sources[i]) != GST_STATE_NULL)
      return absl::FailedPreconditionError("Attach the stereo pump to fresh appsrcs before graph startup");
  }
  for (size_t i = 0; i < sources.size(); ++i) {
    impl->sources[i] = GST_APP_SRC(gst_object_ref(sources[i]));
    g_object_set(
        sources[i],
        "format",
        GST_FORMAT_TIME,
        "is-live",
        FALSE,
        "block",
        FALSE,
        "emit-signals",
        FALSE,
        "leaky-type",
        GST_APP_LEAKY_TYPE_NONE,
        "max-buffers",
        guint64(queued_frames),
        "max-bytes",
        guint64(0),
        "max-time",
        guint64(0),
        nullptr);
    impl->src_pads[i] = gst_element_get_static_pad(sources[i], "src");
    impl->dequeued[i] = gst_pad_add_probe(
        impl->src_pads[i], GST_PAD_PROBE_TYPE_BUFFER, Dequeued, new WakeRef(impl->wake), [](gpointer data) {
          delete static_cast<WakeRef*>(data);
        });
  }
  impl->left = GST_PAD(gst_object_ref(left_mux_sink));
  impl->probe = gst_pad_add_probe(
      impl->left, GST_PAD_PROBE_TYPE_BUFFER, FirstLeftBuffer, new WakeRef(impl->wake), [](gpointer data) {
        delete static_cast<WakeRef*>(data);
      });
  return std::unique_ptr<VaStereoSourcePump>(new VaStereoSourcePump(std::move(impl)));
}

absl::StatusOr<bool> VaStereoSourcePump::PushNext(VaStereoVideo& reader, StereoPairTiming* accepted) {
  if (!impl_->terminal.ok())
    return impl_->terminal;
  auto result = impl_->Push(reader, accepted);
  if (!result.ok())
    impl_->terminal = result.status();
  return result;
}

absl::StatusOr<bool> VaStereoSourcePump::AwaitRoom(std::chrono::nanoseconds timeout) {
  if (!impl_->terminal.ok())
    return impl_->terminal;
  auto result = impl_->AwaitRoom(timeout);
  if (!result.ok())
    impl_->terminal = result.status();
  return result;
}

absl::Status VaStereoSourcePump::End() {
  return impl_->End();
}

void VaStereoSourcePump::Interrupt() {
  std::lock_guard lock(impl_->wake->mutex);
  impl_->wake->interrupted.store(true);
  impl_->wake->changed.notify_all();
}
} // namespace hm::gpu
