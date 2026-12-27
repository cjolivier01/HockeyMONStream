#include "WebPreviewTarget.h"

#include "PreviewRtpGate.h"
#include "WebRtcEndpoint.h"

#include <nvbufsurface.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <exception>
#include <new>
#include <thread>

namespace hm::preview {
namespace {
bool fail(std::string* error, const char* message) {
  if (error)
    *error = message;
  return false;
}

// nvv4l2h264enc drops GStreamer's force-key-unit events, downstream and
// upstream, on x86 DeepStream 9.1.1 and 9.2: without this a new peer or route
// waited for the periodic IDR, up to idr_interval frames. Its one-shot
// force-idr property does make an IDR, but not of the submission it is set
// before: the encoder takes the request when the next access unit leaves it,
// and clears the property when it has. So the frame that needs the IDR is
// submitted twice, as TransportFrames::Carry says. The element declares the
// property changeable only in NULL or READY and honours it while playing all
// the same; GStreamer does not enforce that flag, and only
// selected_preview_stream_gpu_test would notice a release that did.
struct Admission {
  std::shared_ptr<TransportMonitor> monitor;
  // Borrowed: the target removes its probes before it releases the bin.
  GstElement* encoder;
  GstElement* gate;
  // How long a frame may be held, for a peer that is about to connect and
  // then for the encoder to take its request: one frame each, after which the
  // next is due. A leaky route then lets a source frame go; a Highlights
  // reel, whose queue is not leaky, is held back that long.
  GstClockTime interval;
  // This probe is chaining a carrier into its own pad.
  bool carrying{false};
};

// A second header over the frame's surface: its memories by reference, never
// copied, and the frame itself held so that its pool does not hand the surface
// out again before the encoder has read it twice.
GstBuffer* carrier_of(GstBuffer* frame, GstClockTime pts) {
  GstBuffer* carrier = gst_buffer_new();
  if (!carrier ||
      !gst_buffer_copy_into(
          carrier, frame, static_cast<GstBufferCopyFlags>(GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS), 0, -1) ||
      !gst_buffer_add_parent_buffer_meta(carrier, frame)) {
    if (carrier)
      gst_buffer_unref(carrier);
    return nullptr;
  }
  for (guint index = 0; index < gst_buffer_n_memory(frame); ++index)
    gst_buffer_append_memory(carrier, gst_memory_ref(gst_buffer_peek_memory(frame, index)));
  // What describes the memory's layout is not copied without the memory: give
  // the encoder each description the frame has, as the selected stream does.
  gpointer iterator = nullptr;
  while (GstMeta* meta = gst_buffer_iterate_meta(frame, &iterator)) {
    if (meta->info->api == GST_PARENT_BUFFER_META_API_TYPE || !meta->info->transform_func)
      continue;
    GstMetaTransformCopy copy{FALSE, 0, gst_buffer_get_size(frame)};
    meta->info->transform_func(carrier, meta, frame, _gst_meta_transform_copy, &copy);
  }
  GST_BUFFER_PTS(carrier) = pts;
  return carrier;
}

// Whether the frame may follow its carrier: the carrier's access unit has come
// back, and either it took the frame's place, or the encoder has taken the
// request, which is when the property the request was made with reads back
// false.
bool request_taken(const Admission& admission) {
  if (admission.monitor->Carrying())
    return false;
  if (!admission.monitor->Held())
    return true;
  gboolean pending = FALSE;
  g_object_get(admission.encoder, "force-idr", &pending, nullptr);
  return !pending;
}

GstPadProbeReturn admit(GstPad* pad, GstPadProbeInfo* info, gpointer data) noexcept {
  auto& admission = *static_cast<Admission*>(data);
  if (admission.carrying)
    return GST_PAD_PROBE_OK;
  try {
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    // A peer that has just been given the stream opens the gate a few
    // milliseconds after the pipeline plays again, and opening clears what was
    // admitted before it: the frame waits for that, for at most its own
    // interval. The gate's state lock is taken with this pad's stream lock
    // held; nothing that holds that lock may wait on this thread.
    const bool open = rtp_gate_wait_open(admission.gate, std::chrono::nanoseconds(admission.interval));
    const auto result = admission.monitor->Admit(buffer ? frame_identity(buffer) : nullptr);
    if (!result.accepted)
      return GST_PAD_PROBE_DROP;
    if (!result.force_keyframe || !open)
      // While the endpoint is closed nothing is delivered and nothing asks:
      // the first frame after it opens does.
      return GST_PAD_PROBE_OK;
    // One request a recovery. The keyframe it makes clears the need only when
    // its last packet has left, which the next admission can precede: that
    // one waits for it. A second one that still needs it asks again, counted
    // from the keyframe once it is kept. And the property is not set while an
    // earlier request has not been answered by an IDR: the monitor keeps both
    // counts (TransportMonitor::AskKeyframe).
    const auto ask = admission.monitor->AskKeyframe(result.recovery);
    if (ask == TransportMonitor::KeyframeAsk::kWait)
      return GST_PAD_PROBE_OK;
    if (ask == TransportMonitor::KeyframeAsk::kSet)
      g_object_set(admission.encoder, "force-idr", TRUE, nullptr);
    // The encoder takes the request when an access unit leaves it, so the
    // frame goes in ahead of itself first, as its carrier, and as itself once
    // the encoder has taken the request: that submission is the IDR.
    if (const auto pts = admission.monitor->Carry()) {
      GstBuffer* carrier = carrier_of(buffer, *pts);
      if (!carrier)
        throw std::bad_alloc();
      admission.carrying = true;
      const GstFlowReturn flow = gst_pad_chain(pad, carrier);
      admission.carrying = false;
      if (flow == GST_FLOW_OK)
        rtp_gate_wait(admission.gate, std::chrono::nanoseconds(admission.interval), [&admission] {
          return request_taken(admission);
        });
    }
    // A carrier the ledger kept is the frame: the encoder is not given it again.
    return admission.monitor->Release() ? GST_PAD_PROBE_OK : GST_PAD_PROBE_DROP;
  } catch (...) {
    admission.carrying = false;
    admission.monitor->Release();
    admission.monitor->ProbeFailure();
    return GST_PAD_PROBE_DROP;
  }
}

GstPadProbeReturn encoded(GstPad*, GstPadProbeInfo* info, gpointer data) noexcept {
  try {
    return (**static_cast<std::shared_ptr<TransportMonitor>*>(data)).Encoded(GST_PAD_PROBE_INFO_BUFFER(info))
        ? GST_PAD_PROBE_OK
        : GST_PAD_PROBE_DROP;
  } catch (...) {
    (**static_cast<std::shared_ptr<TransportMonitor>*>(data)).ProbeFailure();
    return GST_PAD_PROBE_DROP;
  }
}

// A receiver that cannot have a lost picture again asks for a new one (RTCP
// PLI or FIR), which reaches this pad as GStreamer's force-key-unit event. The
// encoder drops that event, so the request is made through its property:
// without it such a receiver waited for the periodic IDR. Requests can come
// together, a PLI and a FIR, or be repeated; one IDR answers the requests of
// kPictureLossIntervalUs. A report that finds a request outstanding, a
// recovery's or an earlier report's, is answered by that request's IDR and
// sets nothing: set again between an admission's request and its read-back,
// the property would read as pending and hold the frame behind its carrier for
// its whole interval, and set after the encoder had taken a request it would
// make a second IDR behind the first.
constexpr gint64 kPictureLossIntervalUs = 300 * 1000;
struct PictureLoss {
  std::shared_ptr<TransportMonitor> monitor;
  // Borrowed: the target removes its probes before it releases the bin.
  GstElement* encoder;
  std::atomic<gint64> answered{0};
};
GstPadProbeReturn picture_loss(GstPad*, GstPadProbeInfo* info, gpointer data) noexcept {
  auto* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CUSTOM_UPSTREAM || !gst_event_has_name(event, "GstForceKeyUnit"))
    return GST_PAD_PROBE_OK;
  auto& loss = *static_cast<PictureLoss*>(data);
  const gint64 now = g_get_monotonic_time();
  gint64 answered = loss.answered.load();
  if ((!answered || now - answered >= kPictureLossIntervalUs) && loss.answered.compare_exchange_strong(answered, now)) {
    try {
      if (loss.monitor->AskPictureKeyframe())
        g_object_set(loss.encoder, "force-idr", TRUE, nullptr);
    } catch (...) {
    }
  }
  return GST_PAD_PROBE_OK;
}

struct PeerGate {
  GstElement* gate;
  GWeakRef endpoint;
  std::uint64_t generation;
  PeerGate(GstElement* gate, GstElement* endpoint, std::uint64_t generation)
      : gate(GST_ELEMENT(gst_object_ref(gate))), generation(generation) {
    g_weak_ref_init(&this->endpoint, endpoint);
  }
  ~PeerGate() {
    g_weak_ref_clear(&endpoint);
    gst_object_unref(gate);
  }
};
struct ReadyDestination {
  GWeakRef endpoint, peer;
  std::uint64_t revision;
  ReadyDestination(GstElement* endpoint, GObject* peer, std::uint64_t revision) : revision(revision) {
    g_weak_ref_init(&this->endpoint, endpoint);
    g_weak_ref_init(&this->peer, peer);
  }
  ~ReadyDestination() {
    g_weak_ref_clear(&endpoint);
    g_weak_ref_clear(&peer);
  }
  bool Apply(bool ready) {
    auto* destination = GST_ELEMENT(g_weak_ref_get(&endpoint));
    auto* current = GST_ELEMENT(g_weak_ref_get(&peer));
    const bool applied =
        destination && current && hstream::webrtc_endpoint_apply_readiness(destination, current, revision, ready);
    if (current)
      gst_object_unref(current);
    if (destination)
      gst_object_unref(destination);
    return applied;
  }
};
void peer_connection(GObject* peer, GParamSpec*, gpointer data) {
  auto* binding = static_cast<PeerGate*>(data);
  auto* endpoint = GST_ELEMENT(g_weak_ref_get(&binding->endpoint));
  if (!endpoint)
    return;
  std::uint64_t revision;
  bool connected;
  if (hstream::webrtc_endpoint_connection_snapshot(endpoint, GST_ELEMENT(peer), &revision, &connected)) {
    auto destination = std::make_shared<ReadyDestination>(endpoint, peer, revision);
    // Managed endpoint notifications close its valves first. The bounded gate
    // worker drains accepted pushes before a revision-matched reopen. Never
    // wait for that flow here: NULL may be joining this notification.
    rtp_gate_set_ready(
        binding->gate, binding->generation, connected, [destination](bool ready) { return destination->Apply(ready); });
  }
  gst_object_unref(endpoint);
}
} // namespace

struct WebPreviewTarget::PeerLifetime {
  std::mutex mutex;
  WebPreviewTarget* target{nullptr};
};

bool WebPreviewTarget::Validate(const WebPreviewConfig& c, std::string* error) {
  if (c.name.empty() || c.stream_id.empty() || c.eof_channel.empty() || c.eof_channel.size() > 64)
    return fail(error, "Preview target requires a name, stream identity and bounded EOF channel");
  if (!c.surface.width || !c.surface.height || c.surface.width > 8192 || c.surface.height > 8192 ||
      c.surface.width % 2 || c.surface.height % 2 || !c.surface.rate_numerator || !c.surface.rate_denominator ||
      c.surface.rate_numerator > INT_MAX || c.surface.rate_denominator > 1000000 ||
      double(c.surface.rate_numerator) / c.surface.rate_denominator > 120 || !c.surface.pool_frames ||
      c.surface.pool_frames > 64 || c.conversion_pool_frames < 8 || !c.bitrate || !c.idr_interval ||
      !c.pending_frames || !c.pending_events || !c.presentation_history || !c.h264_profile || !c.encoder_tuning ||
      !c.stun_server || c.rtp_payload < 96 || c.rtp_payload > 127)
    return fail(error, "Preview target requires explicit valid GPU, encoder, RTP and queue configuration");
  if ((*c.h264_profile != 0 && *c.h264_profile != 1 && *c.h264_profile != 2 && *c.h264_profile != 4) ||
      (*c.encoder_tuning != 2 && *c.encoder_tuning != 3))
    return fail(error, "Preview requires an 8-bit 4:2:0 H.264 profile and a low-latency encoder tuning");
  return true;
}

WebPreviewTarget::WebPreviewTarget(const WebPreviewConfig& config)
    : monitor_(std::make_shared<TransportMonitor>(
          config.pending_frames,
          config.pending_events,
          config.presentation_history)),
      peer_lifetime_(std::make_shared<PeerLifetime>()) {
  peer_lifetime_->target = this;
}

std::unique_ptr<WebPreviewTarget> WebPreviewTarget::Create(
    const WebPreviewConfig& config,
    SurfacePainter painter,
    std::string* error) {
  if (error)
    error->clear();
  if (!Validate(config, error))
    return nullptr;
  try {
    auto target = std::unique_ptr<WebPreviewTarget>(new WebPreviewTarget(config));
    if (!target->Build(config, std::move(painter), error))
      return nullptr;
    return target;
  } catch (const std::exception& exception) {
    if (error)
      *error = exception.what();
    return nullptr;
  }
}

bool WebPreviewTarget::Probe(
    GstElement* element,
    const char* name,
    GstPadProbeCallback callback,
    gpointer data,
    GDestroyNotify destroy) {
  auto* pad = gst_element_get_static_pad(element, name);
  if (!pad) {
    destroy(data);
    return false;
  }
  const auto id = gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, callback, data, destroy);
  if (!id) {
    gst_object_unref(pad);
    return false;
  }
  probes_.emplace_back(pad, id);
  return true;
}

bool WebPreviewTarget::Build(const WebPreviewConfig& c, SurfacePainter painter, std::string* error) {
  bin_ = gst_bin_new(c.name.c_str());
  if (!bin_)
    return fail(error, "Could not allocate preview target bin");
  gst_object_ref_sink(bin_);
  auto add = [&](GstElement* element) -> GstElement* {
    if (!element)
      return nullptr;
    if (!gst_bin_add(GST_BIN(bin_), element)) {
      gst_object_unref(element);
      return nullptr;
    }
    return element;
  };
  selected_ = add(selected_stream_create("selected", c.stream_id.c_str(), "memory:NVMM", c.eof_channel.c_str()));
  auto* surface = add(gpu_surface_create("surface", c.surface, std::move(painter)));
  auto* convert = add(gst_element_factory_make("nvvideoconvert", "convert"));
  auto* raw = add(gst_element_factory_make("capsfilter", "encoder-input"));
  auto* encoder = add(gst_element_factory_make("nvv4l2h264enc", "encoder"));
  auto* parser = add(gst_element_factory_make("h264parse", "parser"));
  auto* au = add(gst_element_factory_make("capsfilter", "access-units"));
  auto* payloader = add(gst_element_factory_make("rtph264pay", "rtp"));
  rtp_gate_ = add(rtp_gate_create("rtp-gate", monitor_));
  if (!selected_ || !surface || !convert || !raw || !encoder || !parser || !au || !payloader || !rtp_gate_)
    return fail(error, "Required GPU H.264 preview element is unavailable; no software fallback exists");
  encoder_ = encoder;
  for (const char* property :
       {"bitrate",
        "profile",
        "iframeinterval",
        "idrinterval",
        "num-B-Frames",
        "tuning-info-id",
        "insert-sps-pps",
        "gpu-id"}) {
    if (!g_object_class_find_property(G_OBJECT_GET_CLASS(encoder), property))
      return fail(error, "GPU H.264 encoder lacks a required low-latency property");
  }
  auto* force_idr = g_object_class_find_property(G_OBJECT_GET_CLASS(encoder), "force-idr");
  if (!force_idr || G_PARAM_SPEC_VALUE_TYPE(force_idr) != G_TYPE_BOOLEAN || !(force_idr->flags & G_PARAM_WRITABLE) ||
      (force_idr->flags & G_PARAM_CONSTRUCT_ONLY))
    return fail(error, "GPU H.264 encoder cannot be asked for an IDR while it runs");
  // A request is found taken when the property reads back false.
  if (!(force_idr->flags & G_PARAM_READABLE))
    return fail(error, "GPU H.264 encoder's IDR request cannot be read back");
  g_object_set(
      convert,
      "gpu-id",
      c.surface.gpu_id,
      "nvbuf-memory-type",
      NVBUF_MEM_CUDA_DEVICE,
      "compute-hw",
      1,
      "output-buffers",
      c.conversion_pool_frames,
      nullptr);
  auto* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "NV12",
      "width",
      G_TYPE_INT,
      c.surface.width,
      "height",
      G_TYPE_INT,
      c.surface.height,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  g_object_set(raw, "caps", caps, nullptr);
  gst_caps_unref(caps);
  caps = gst_caps_from_string("video/x-h264,stream-format=byte-stream,alignment=au");
  g_object_set(au, "caps", caps, nullptr);
  gst_caps_unref(caps);
  g_object_set(
      encoder,
      "bitrate",
      c.bitrate,
      "profile",
      *c.h264_profile,
      "iframeinterval",
      c.idr_interval,
      "idrinterval",
      c.idr_interval,
      "num-B-Frames",
      0u,
      "tuning-info-id",
      *c.encoder_tuning,
      "insert-sps-pps",
      TRUE,
      "gpu-id",
      c.surface.gpu_id,
      nullptr);
  g_object_set(payloader, "pt", c.rtp_payload, "config-interval", -1, nullptr);
  if (!gst_element_link_many(selected_, surface, convert, raw, encoder, parser, au, payloader, rtp_gate_, nullptr))
    return fail(error, "Could not link GPU preview encoder path");
  caps = gst_caps_new_simple(
      "application/x-rtp",
      "media",
      G_TYPE_STRING,
      "video",
      "encoding-name",
      G_TYPE_STRING,
      "H264",
      "payload",
      G_TYPE_INT,
      c.rtp_payload,
      "clock-rate",
      G_TYPE_INT,
      90000,
      nullptr);
  auto* endpoint = hstream::webrtc_endpoint_create("endpoint", c.stun_server->c_str());
  auto* input = endpoint ? hstream::webrtc_endpoint_add_track(endpoint, caps) : nullptr;
  gst_caps_unref(caps);
  // Add its initial drain before parenting the endpoint. GstBin snapshots a
  // child's SINK flag when adding it; an empty nested endpoint otherwise leaves
  // this target absent from the parent pipeline's EOS aggregation.
  endpoint_ = add(endpoint);
  if (!endpoint_ || !hstream::webrtc_endpoint_manage_readiness(endpoint_)) {
    if (input)
      gst_object_unref(input);
    return fail(error, "Could not bind managed preview endpoint readiness");
  }
  auto* output = gst_element_get_static_pad(rtp_gate_, "src");
  const bool linked = endpoint_ && input && output && gst_pad_link(output, input) == GST_PAD_LINK_OK;
  if (input)
    gst_object_unref(input);
  if (output)
    gst_object_unref(output);
  const GstClockTime interval = gst_util_uint64_scale(GST_SECOND, c.surface.rate_denominator, c.surface.rate_numerator);
  if (!linked ||
      !Probe(
          encoder,
          "sink",
          admit,
          new Admission{monitor_, encoder, rtp_gate_, interval},
          [](gpointer data) { delete static_cast<Admission*>(data); }) ||
      !Probe(au, "src", encoded, new std::shared_ptr<TransportMonitor>(monitor_), [](gpointer data) {
        delete static_cast<std::shared_ptr<TransportMonitor>*>(data);
      }))
    return fail(error, "Could not attach GPU preview transport and identity probes");
  auto* feedback = gst_element_get_static_pad(rtp_gate_, "src");
  const auto id = gst_pad_add_probe(
      feedback, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM, picture_loss, new PictureLoss{monitor_, encoder}, [](gpointer data) {
        delete static_cast<PictureLoss*>(data);
      });
  if (!id) {
    gst_object_unref(feedback);
    return fail(error, "Could not attach the preview's picture-loss feedback");
  }
  probes_.emplace_back(feedback, id);
  return true;
}

WebPreviewTarget::~WebPreviewTarget() {
  {
    std::lock_guard<std::mutex> lock(peer_lifetime_->mutex);
    peer_lifetime_->target = nullptr;
  }
  monitor_->Recover();
  if (rtp_gate_)
    rtp_gate_stop(rtp_gate_);
  for (auto& [pad, id] : probes_) {
    gst_pad_remove_probe(pad, id);
    gst_object_unref(pad);
  }
  while (!routes_.empty())
    RemoveRoute(routes_.begin()->first);
  if (bin_)
    gst_object_unref(bin_);
}

std::optional<PacketFrame> WebPreviewTarget::PausedFrame(
    const std::string& channel,
    uint64_t operation,
    std::optional<uint64_t> sequence) const {
  if (!hstream::webrtc_endpoint_connected(endpoint_))
    return {};
  // Freeze outgoing packets for both a generic pause and an exact receiver
  // capture. Only an editor that named its own frame may consume a receipt.
  auto frame = rtp_gate_pause_presented(rtp_gate_, channel, operation, sequence);
  return sequence ? frame : std::nullopt;
}

void WebPreviewTarget::BeginPause() {
  gst_element_set_locked_state(endpoint_, TRUE);
}

void WebPreviewTarget::FinishPause(bool paused) {
  const auto deadline = std::chrono::steady_clock::now() + kRtpGatePauseBound;
  // The drain a disconnected endpoint ends in takes whatever it is given.
  const bool sending = paused && hstream::webrtc_endpoint_connected(endpoint_);
  if (sending)
    rtp_gate_drain(rtp_gate_, deadline);
  gst_element_set_locked_state(endpoint_, FALSE);
  gst_element_sync_state_with_parent(endpoint_);
  // The pause is acknowledged when this returns, and a page freezes its
  // picture when it learns of that. What the peer was sent last is still in
  // the receiver's playout delay: the acknowledgment comes the bound after
  // this began, which is the time it had while frames flowed, or the bound
  // after the peer's last packet where that is sooner. A peer that was sent
  // nothing lately waits for nothing.
  if (sending)
    std::this_thread::sleep_until(std::min(deadline, rtp_gate_handed_over(rtp_gate_) + kRtpGatePauseBound));
}

bool WebPreviewTarget::SetFrameAdmission(FrameAdmission admission, PairTimestamp pair_timestamp) {
  return selected_stream_set_frame_admission(selected_, std::move(admission), std::move(pair_timestamp));
}

bool WebPreviewTarget::SetPresentationMapper(PresentationMapper mapper, std::function<void()> wake) {
  return selected_stream_set_presentation_mapper(selected_, std::move(mapper), std::move(wake));
}

bool WebPreviewTarget::CancelRoutePresentation(GstPad* route, std::uint64_t operation) {
  const auto found = routes_.find(route);
  return found != routes_.end() && selected_stream_cancel_presentation(selected_, found->second.selected, operation);
}

GstPad* WebPreviewTarget::AddRoute(const std::string& channel) {
  if (channel.empty() || channel.size() > 64)
    return nullptr;
  auto* selected = selected_stream_add_route(selected_, channel.c_str());
  if (!selected)
    return nullptr;
  const auto name = "sink_" + std::to_string(next_route_++);
  auto* ghost = gst_ghost_pad_new(name.c_str(), selected);
  if (!ghost || !gst_element_add_pad(bin_, ghost)) {
    if (ghost)
      gst_object_unref(ghost);
    selected_stream_remove_route(selected_, selected);
    gst_object_unref(selected);
    return nullptr;
  }
  routes_.emplace(ghost, Route{selected, channel});
  if (GST_STATE(bin_) >= GST_STATE_PAUSED)
    gst_pad_set_active(ghost, TRUE);
  return GST_PAD(gst_object_ref(ghost));
}

void WebPreviewTarget::RemoveRoute(GstPad* route) {
  auto found = routes_.find(route);
  if (found == routes_.end())
    return;
  if (active_route_ == route) {
    // Removing an active source must retire its delayed encoder output even
    // when the replacement has not been constructed or never produces a frame.
    selected_stream_select(selected_, nullptr, operation_);
    monitor_->Select("", operation_);
    active_route_ = nullptr;
  }
  selected_stream_remove_route(selected_, found->second.selected);
  gst_ghost_pad_set_target(GST_GHOST_PAD(route), nullptr);
  gst_element_remove_pad(bin_, route);
  gst_object_unref(found->second.selected);
  routes_.erase(found);
}

bool WebPreviewTarget::Select(GstPad* route, std::uint64_t operation) {
  auto found = routes_.find(route);
  if (route && found == routes_.end())
    return false;
  if (!selected_stream_select(selected_, route ? found->second.selected : nullptr, operation))
    return false;
  if (!monitor_->Select(route ? found->second.channel : "", operation))
    return false;
  active_route_ = route;
  operation_ = operation;
  return true;
}

bool WebPreviewTarget::Active(GstPad* route, std::uint64_t operation) const {
  const auto found = routes_.find(route);
  return found != routes_.end() && selected_stream_active(selected_, found->second.selected, operation);
}

bool WebPreviewTarget::ResetMediaEpoch() {
  GstState state = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
  if (active_route_ || !signaling_.expired() ||
      gst_element_get_state(bin_, &state, &pending, 0) != GST_STATE_CHANGE_SUCCESS || state != GST_STATE_READY ||
      pending != GST_STATE_VOID_PENDING)
    return false;
  // Close the encoder's device and open it again: see the header for why a
  // device that has encoded is not started a second time. Nothing streams into
  // the encoder at READY, so its own state is changed without the bin's.
  if (gst_element_set_state(encoder_, GST_STATE_NULL) != GST_STATE_CHANGE_SUCCESS ||
      gst_element_set_state(encoder_, GST_STATE_READY) != GST_STATE_CHANGE_SUCCESS)
    return false;
  if (!monitor_->ResetMediaEpoch())
    return false;
  // The property outlives the device. A request the encoder had not taken,
  // such as a receiver's report made while nothing was encoded, still reads
  // back after the closing, and would be taken behind the first access unit
  // of the next start and key the second. The opened encoder owes that first
  // unit an IDR by itself, so the request is withdrawn. The monitor has just
  // been reset and lets nothing ask before the first submission, so nothing
  // sets the property again behind this.
  g_object_set(encoder_, "force-idr", FALSE, nullptr);
  return true;
}

GstElement* WebPreviewTarget::ReplacePeer(std::uint64_t generation) {
  if (!rtp_gate_begin_transition(rtp_gate_, generation))
    return nullptr;
  peer_generation_ = generation;
  // Release preroll/transport waits before the output barrier. Taking the
  // barrier first would deadlock a push that needs this NULL to complete.
  hstream::webrtc_endpoint_detach_peer(endpoint_);
  GstElement* peer = nullptr;
  const bool replaced = rtp_gate_finish_transition(rtp_gate_, generation, [&] {
    peer = hstream::webrtc_endpoint_reset_peer(endpoint_);
    if (!peer)
      return false;
    g_signal_connect_data(
        peer,
        "notify::connection-state",
        G_CALLBACK(peer_connection),
        new PeerGate(rtp_gate_, endpoint_, generation),
        [](gpointer data, GClosure*) { delete static_cast<PeerGate*>(data); },
        GConnectFlags(0));
    return true;
  });
  if (!replaced) {
    if (peer)
      gst_object_unref(peer);
    return nullptr;
  }
  PeerGate current(rtp_gate_, endpoint_, generation);
  peer_connection(G_OBJECT(peer), nullptr, &current);
  return peer;
}

bool WebPreviewTarget::DetachPeer(std::uint64_t generation) {
  if (!rtp_gate_begin_transition(rtp_gate_, generation))
    return false;
  peer_generation_ = generation;
  hstream::webrtc_endpoint_detach_peer(endpoint_);
  return rtp_gate_finish_transition(rtp_gate_, generation, [] { return true; }) &&
      rtp_gate_set_ready(rtp_gate_, generation, true, [](bool) { return true; });
}

std::shared_ptr<WebPreviewSignaling> WebPreviewTarget::Signaling(const WebPreviewObserverConfig& config) {
  if (!signaling_.expired())
    return {};
  auto result = std::make_shared<WebPreviewSignaling>();
  result->observer = std::make_shared<WebPreviewObserver>(monitor_, config);
  result->initial_peer_generation = peer_generation_;
  std::weak_ptr<PeerLifetime> weak = peer_lifetime_;
  result->replace_peer = [weak](std::uint64_t peer) -> GstElement* {
    auto lifetime = weak.lock();
    if (!lifetime)
      return nullptr;
    std::lock_guard<std::mutex> lock(lifetime->mutex);
    return lifetime->target ? lifetime->target->ReplacePeer(peer) : nullptr;
  };
  result->detach_peer = [weak](std::uint64_t peer) {
    auto lifetime = weak.lock();
    if (!lifetime)
      return false;
    std::lock_guard<std::mutex> lock(lifetime->mutex);
    return lifetime->target && lifetime->target->DetachPeer(peer);
  };
  signaling_ = result;
  return result;
}
std::vector<TransportEvent> WebPreviewTarget::TakeEvents() {
  return monitor_->TakeEvents();
}
TransportCounters WebPreviewTarget::counters() const {
  return monitor_->counters();
}
} // namespace hm::preview
