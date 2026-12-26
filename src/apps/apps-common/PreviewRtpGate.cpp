#include "PreviewRtpGate.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <optional>
#include <utility>

namespace {
struct State {
  std::timed_mutex flow;
  std::mutex state;
  bool pause_handoff{false}, skipped_while_paused{false};
  // Until when this pause's drain gave a push that was in flight: it is given
  // that time once.
  std::optional<std::chrono::steady_clock::time_point> drained_until;
  std::shared_ptr<hm::preview::TransportMonitor> monitor;
  std::uint64_t peer{0};
  bool transitioning{false}, ready{false};
  bool requested_ready{false}, pending{false}, stopping{false};
  // An admission's wait for this gate ran out and the gate has not been open
  // since; the element is leaving PAUSED for READY.
  bool waited{false}, flushing{false};
  // When a push last returned from the peer with its packet taken.
  std::atomic<std::chrono::steady_clock::rep> handed_over{0};
  std::function<bool(bool)> downstream;
  // Readiness was reconciled, the gate is stopping or flushing: under `state`.
  std::condition_variable changed;
  bool open() const {
    return ready && !transitioning && !stopping;
  }
};
typedef struct _GstHmPreviewRtpGate {
  GstElement parent;
  GstPad *sink, *src;
  State* state;
} GstHmPreviewRtpGate;
typedef struct _GstHmPreviewRtpGateClass {
  GstElementClass parent_class;
} GstHmPreviewRtpGateClass;
G_DEFINE_TYPE(GstHmPreviewRtpGate, gst_hm_preview_rtp_gate, GST_TYPE_ELEMENT)

GstStaticPadTemplate input_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("application/x-rtp"));
GstStaticPadTemplate output_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("application/x-rtp"));

GstFlowReturn forward(GstObject* parent, GstBuffer* buffer, GstBufferList* list) noexcept {
  auto* self = reinterpret_cast<GstHmPreviewRtpGate*>(parent);
  auto& state = *self->state;
  try {
    std::lock_guard<std::timed_mutex> flow(state.flow);
    bool ready;
    {
      std::lock_guard<std::mutex> lock(state.state);
      ready = state.ready && !state.transitioning;
      if (ready && state.pause_handoff) {
        state.skipped_while_paused = true;
        ready = false;
      }
    }
    if (ready) {
      uint64_t marker = 0;
      auto handed_off = [&](GstFlowReturn status) {
        if (status == GST_FLOW_OK) {
          state.handed_over.store(
              std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
          state.monitor->ConfirmHandoff(marker);
        } else
          state.monitor->ProbeFailure();
        return status;
      };
      if (list) {
        list = gst_buffer_list_make_writable(list);
        if (state.monitor->FilterRtp(list, &marker)) {
          auto* output = std::exchange(list, nullptr);
          return handed_off(gst_pad_push_list(self->src, output));
        }
      } else if (state.monitor->Rtp(buffer, &marker)) {
        auto* output = std::exchange(buffer, nullptr);
        return handed_off(gst_pad_push(self->src, output));
      }
    }
  } catch (...) {
    state.monitor->ProbeFailure();
  }
  if (buffer)
    gst_buffer_unref(buffer);
  if (list)
    gst_buffer_list_unref(list);
  return GST_FLOW_OK;
}

GstFlowReturn chain(GstPad*, GstObject* parent, GstBuffer* buffer) {
  return forward(parent, buffer, nullptr);
}
GstFlowReturn chain_list(GstPad*, GstObject* parent, GstBufferList* list) {
  return forward(parent, nullptr, list);
}
gboolean event(GstPad*, GstObject* parent, GstEvent* event) {
  auto* self = reinterpret_cast<GstHmPreviewRtpGate*>(parent);
  // Flush must be able to release a downstream wait that owns the flow lock.
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START)
    return gst_pad_push_event(self->src, event);
  std::lock_guard<std::timed_mutex> flow(self->state->flow);
  return gst_pad_push_event(self->src, event);
}
void finalize(GObject* object) {
  delete reinterpret_cast<GstHmPreviewRtpGate*>(object)->state;
  G_OBJECT_CLASS(gst_hm_preview_rtp_gate_parent_class)->finalize(object);
}
GstStateChangeReturn change_state(GstElement* element, GstStateChange transition) {
  auto& state = *reinterpret_cast<GstHmPreviewRtpGate*>(element)->state;
  if (transition == GST_STATE_CHANGE_PAUSED_TO_PLAYING || transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    std::lock_guard<std::mutex> lock(state.state);
    if (state.skipped_while_paused)
      state.monitor->Recover();
    state.pause_handoff = state.skipped_while_paused = false;
    state.drained_until.reset();
    // Playing again is a new chance for a peer to connect within a frame. A
    // stop ends an admission's wait: the encoder before this gate is stopped
    // after it, and waits for the thread that admits.
    state.waited = false;
    state.flushing = transition == GST_STATE_CHANGE_PAUSED_TO_READY;
  } else if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    std::lock_guard<std::mutex> lock(state.state);
    state.flushing = false;
  }
  state.changed.notify_all();
  return GST_ELEMENT_CLASS(gst_hm_preview_rtp_gate_parent_class)->change_state(element, transition);
}

void gst_hm_preview_rtp_gate_class_init(GstHmPreviewRtpGateClass* type) {
  G_OBJECT_CLASS(type)->finalize = finalize;
  GST_ELEMENT_CLASS(type)->change_state = change_state;
  auto* element = GST_ELEMENT_CLASS(type);
  gst_element_class_set_static_metadata(element, "Preview RTP barrier", "Generic", "Fences peer output", "HStream");
  gst_element_class_add_static_pad_template(element, &input_template);
  gst_element_class_add_static_pad_template(element, &output_template);
}
void gst_hm_preview_rtp_gate_init(GstHmPreviewRtpGate* self) {
  self->state = new (std::nothrow) State;
  self->sink = gst_pad_new_from_static_template(&input_template, "sink");
  self->src = gst_pad_new_from_static_template(&output_template, "src");
  gst_pad_set_chain_function(self->sink, chain);
  gst_pad_set_chain_list_function(self->sink, chain_list);
  gst_pad_set_event_function(self->sink, event);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
}
GstHmPreviewRtpGate* get(GstElement* element) {
  return element && G_TYPE_CHECK_INSTANCE_TYPE(element, gst_hm_preview_rtp_gate_get_type())
      ? reinterpret_cast<GstHmPreviewRtpGate*>(element)
      : nullptr;
}
void reconcile_ready(GstElement* element, gpointer) noexcept {
  auto& state = *get(element)->state;
  try {
    // Do not hold the state lock while waiting: connection notifications must
    // be able to close/invalidate readiness during downstream teardown.
    std::lock_guard<std::timed_mutex> flow(state.flow);
    std::lock_guard<std::mutex> lock(state.state);
    state.ready = false;
    if (!state.stopping && !state.transitioning && state.downstream) {
      state.monitor->Recover();
      if (state.requested_ready)
        state.ready = state.downstream(true);
      // Open: the next time it closes, an admission may wait for it again.
      if (state.ready)
        state.waited = false;
    }
    state.pending = false;
  } catch (...) {
    std::lock_guard<std::mutex> lock(state.state);
    state.ready = false;
    state.pending = false;
    state.monitor->ProbeFailure();
  }
  state.changed.notify_all();
}
} // namespace

namespace hm::preview {
GstElement* rtp_gate_create(const char* name, std::shared_ptr<TransportMonitor> monitor) {
  if (!monitor)
    return nullptr;
  auto* self =
      reinterpret_cast<GstHmPreviewRtpGate*>(g_object_new(gst_hm_preview_rtp_gate_get_type(), "name", name, nullptr));
  if (!self || !self->state) {
    if (self)
      gst_object_unref(self);
    return nullptr;
  }
  self->state->monitor = std::move(monitor);
  return GST_ELEMENT(self);
}
bool rtp_gate_begin_transition(GstElement* element, std::uint64_t peer) {
  auto* self = get(element);
  if (!self || !peer)
    return false;
  std::lock_guard<std::mutex> lock(self->state->state);
  if (self->state->stopping || peer <= self->state->peer)
    return false;
  // Retire receipt history before touching the old endpoint. Already accepted
  // pushes may still be draining, but can no longer validate a browser receipt.
  if (!self->state->monitor->SetPeer(peer))
    return false;
  self->state->peer = peer;
  self->state->transitioning = true;
  self->state->ready = false;
  self->state->requested_ready = false;
  self->state->downstream = {};
  return true;
}
bool rtp_gate_finish_transition(GstElement* element, std::uint64_t peer, const std::function<bool()>& mutation) {
  auto* self = get(element);
  if (!self || !mutation)
    return false;
  auto& state = *self->state;
  std::lock_guard<std::timed_mutex> flow(state.flow);
  {
    std::lock_guard<std::mutex> lock(state.state);
    if (state.peer != peer || !state.transitioning)
      return false;
  }
  // Raw/encoded frames could arrive while the old endpoint was being stopped.
  state.monitor->Recover();
  if (!mutation())
    return false;
  std::lock_guard<std::mutex> lock(state.state);
  if (state.peer != peer)
    return false;
  state.transitioning = false;
  return true;
}
bool rtp_gate_set_ready(GstElement* element, std::uint64_t peer, bool ready, std::function<bool(bool)> control) {
  auto* self = get(element);
  if (!self)
    return false;
  auto& state = *self->state;
  bool schedule = false;
  {
    std::lock_guard<std::mutex> lock(state.state);
    if (!peer || state.peer != peer || state.transitioning || state.stopping || !control || !control(false))
      return false;
    state.ready = false;
    state.monitor->Recover();
    state.requested_ready = ready;
    state.downstream = std::move(control);
    if (!state.pending) {
      state.pending = true;
      schedule = true;
    }
  }
  if (schedule)
    gst_element_call_async(element, reconcile_ready, nullptr, nullptr);
  return true;
}
std::optional<PacketFrame> rtp_gate_pause_presented(
    GstElement* gate,
    const std::string& channel,
    uint64_t operation,
    std::optional<uint64_t> sequence) {
  auto* self = get(gate);
  if (!self)
    return {};
  auto& state = *self->state;
  uint64_t peer;
  std::optional<std::chrono::steady_clock::time_point> drained_until;
  {
    std::lock_guard<std::mutex> lock(state.state);
    state.pause_handoff = true;
    peer = state.peer;
    drained_until = state.drained_until;
  }
  // A push which already passed admission can still complete while the graph
  // settles in PAUSED. Hold later packets and give that push a bounded chance
  // to finish: one bound a pause, which a drain that began the pause has
  // already given. A stalled or replaced peer cannot supply an exact frame.
  std::unique_lock<std::timed_mutex> flow(state.flow, std::defer_lock);
  if (!(drained_until ? flow.try_lock_until(*drained_until) : flow.try_lock_for(kRtpGatePauseBound)))
    return {};
  std::lock_guard<std::mutex> lock(state.state);
  if (state.peer != peer || !state.ready || state.transitioning || state.stopping)
    return {};
  return state.monitor->ReceiverFrame(channel, operation, sequence);
}

bool rtp_gate_drain(GstElement* gate, std::chrono::steady_clock::time_point deadline) {
  auto* self = get(gate);
  if (!self)
    return false;
  auto& state = *self->state;
  for (;;) {
    // A push that does not return in time is the stalled peer the bound is for.
    std::unique_lock<std::timed_mutex> flow(state.flow, std::defer_lock);
    if (!flow.try_lock_until(deadline))
      break;
    std::unique_lock<std::mutex> lock(state.state);
    // A closed gate hands nothing over, whatever is still on its way to it.
    const bool drained = !state.open() || !state.monitor->pending();
    if (drained || std::chrono::steady_clock::now() >= deadline) {
      state.pause_handoff = true;
      state.drained_until = deadline;
      return drained;
    }
    // Admitted and still in the encoder or the payloader: its packets need
    // this flow. Look again shortly; nothing here is told when they are done.
    flow.unlock();
    state.changed.wait_for(lock, std::chrono::milliseconds(1));
  }
  std::lock_guard<std::mutex> lock(state.state);
  state.pause_handoff = true;
  state.drained_until = deadline;
  return false;
}

std::chrono::steady_clock::time_point rtp_gate_handed_over(GstElement* gate) {
  auto* self = get(gate);
  return std::chrono::steady_clock::time_point(
      std::chrono::steady_clock::duration(self ? self->state->handed_over.load(std::memory_order_relaxed) : 0));
}

bool rtp_gate_wait_open(GstElement* gate, std::chrono::nanoseconds bound) {
  auto* self = get(gate);
  if (!self)
    return false;
  auto& state = *self->state;
  std::unique_lock<std::mutex> lock(state.state);
  const auto over = [&] { return state.open() || state.stopping || state.flushing; };
  if (!over() && !state.waited)
    state.waited = !state.changed.wait_for(lock, bound, over);
  if (state.open())
    state.waited = false;
  return state.open();
}

bool rtp_gate_wait(GstElement* gate, std::chrono::nanoseconds bound, const std::function<bool()>& done) {
  auto* self = get(gate);
  if (!self || !done)
    return false;
  auto& state = *self->state;
  const auto deadline = std::chrono::steady_clock::now() + bound;
  // Nothing tells this gate when `done` changes: ask again every quarter of a
  // millisecond, with none of the gate's locks held.
  while (!done()) {
    std::unique_lock<std::mutex> lock(state.state);
    if (state.stopping || state.flushing || std::chrono::steady_clock::now() >= deadline)
      return false;
    state.changed.wait_until(
        lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::microseconds(250)));
  }
  return true;
}

bool rtp_gate_is_ready(GstElement* element, std::uint64_t peer) {
  auto* self = get(element);
  if (!self)
    return false;
  std::lock_guard<std::mutex> lock(self->state->state);
  return self->state->peer == peer && self->state->open();
}
bool rtp_gate_is_open(GstElement* element) {
  auto* self = get(element);
  if (!self)
    return false;
  std::lock_guard<std::mutex> lock(self->state->state);
  return self->state->open();
}
void rtp_gate_stop(GstElement* element) {
  auto* self = get(element);
  if (!self)
    return;
  auto& state = *self->state;
  std::unique_lock<std::mutex> lock(state.state);
  state.stopping = true;
  state.ready = false;
  state.requested_ready = false;
  state.downstream = {};
  state.changed.notify_all();
  state.changed.wait(lock, [&] { return !state.pending; });
}
} // namespace hm::preview
