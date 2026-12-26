#include "hstream/src/apps/apps-common/PreviewRtpGate.h"

#include <gst/rtp/gstrtpbuffer.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace {
void check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}
struct Fixture {
  std::shared_ptr<hm::preview::TransportMonitor> monitor = std::make_shared<hm::preview::TransportMonitor>(8, 32, 32);
  GstElement* gate = hm::preview::rtp_gate_create("gate", monitor);
  GstPad *input, *output, *source, *sink;
  std::mutex mutex;
  std::condition_variable ready;
  bool blocked{false}, release{false}, replacement_started{false};
  std::uint64_t downstream_peer{1};
  bool downstream_open{false};
  std::vector<std::pair<GstClockTime, std::uint64_t>> delivered;

  Fixture() {
    check(gate, "Gate construction failed");
    gst_object_ref_sink(gate);
    input = gst_element_get_static_pad(gate, "sink");
    output = gst_element_get_static_pad(gate, "src");
    source = gst_pad_new("source", GST_PAD_SRC);
    sink = gst_pad_new("consumer", GST_PAD_SINK);
    g_object_set_data(G_OBJECT(sink), "fixture", this);
    gst_pad_set_event_function(
        sink, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
          gst_event_unref(event);
          return TRUE;
        });
    gst_pad_set_chain_function(
        sink, +[](GstPad* pad, GstObject*, GstBuffer* buffer) {
          auto* self = static_cast<Fixture*>(g_object_get_data(G_OBJECT(pad), "fixture"));
          std::lock_guard<std::mutex> lock(self->mutex);
          if (self->downstream_open)
            self->delivered.emplace_back(GST_BUFFER_PTS(buffer), self->downstream_peer);
          gst_buffer_unref(buffer);
          return GST_FLOW_OK;
        });
    gst_pad_set_active(source, TRUE);
    gst_pad_set_active(sink, TRUE);
    check(
        gst_pad_link(source, input) == GST_PAD_LINK_OK && gst_pad_link(output, sink) == GST_PAD_LINK_OK,
        "Fixture pad link failed");
    check(gst_element_set_state(gate, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Gate activation failed");
    gst_pad_push_event(source, gst_event_new_stream_start("rtp-fixture"));
    GstCaps* caps =
        gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
    gst_pad_push_event(source, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(source, gst_event_new_segment(&segment));
    check(
        hm::preview::rtp_gate_begin_transition(gate, 1) &&
            hm::preview::rtp_gate_finish_transition(gate, 1, [] { return true; }) && set_ready(1, true) &&
            monitor->Select("program", 1),
        "Initial peer binding failed");
  }
  ~Fixture() {
    gst_element_set_state(gate, GST_STATE_NULL);
    hm::preview::rtp_gate_stop(gate);
    gst_pad_unlink(source, input);
    gst_pad_unlink(output, sink);
    for (auto* pad : {source, sink, input, output})
      gst_object_unref(pad);
    gst_object_unref(gate);
  }
  bool request_ready(std::uint64_t peer, bool active) {
    return hm::preview::rtp_gate_set_ready(gate, peer, active, [this, peer](bool open) {
      std::lock_guard<std::mutex> lock(mutex);
      if (peer != downstream_peer)
        return false;
      downstream_open = open;
      return true;
    });
  }
  bool set_ready(std::uint64_t peer, bool active) {
    if (!request_ready(peer, active))
      return false;
    if (!active)
      return true;
    return wait_ready(peer);
  }
  bool wait_ready(std::uint64_t peer) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!hm::preview::rtp_gate_is_ready(gate, peer)) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }
  bool encode(std::uint64_t sequence, bool idr) {
    hm::preview::FrameIdentityMeta frame{};
    frame.channel = const_cast<char*>("program");
    frame.operation = 1;
    frame.sequence = sequence;
    frame.source_pts = sequence * GST_SECOND;
    frame.pair_pts = sequence * 33 * GST_MSECOND;
    frame.presentation_pts = sequence * GST_MSECOND;
    check(monitor->Admit(&frame).accepted, "Raw fixture frame was rejected");
    const guint8 bytes[]{0, 0, 0, 1, static_cast<guint8>(idr ? 0x65 : 0x41), 0x80};
    auto* buffer = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
    gst_buffer_fill(buffer, 0, bytes, sizeof(bytes));
    GST_BUFFER_PTS(buffer) = frame.presentation_pts;
    const bool result = monitor->Encoded(buffer);
    gst_buffer_unref(buffer);
    return result;
  }
  GstFlowReturn push(std::uint64_t sequence) {
    auto* buffer = gst_rtp_buffer_new_allocate(2, 0, 0);
    GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
    gst_rtp_buffer_map(buffer, GST_MAP_WRITE, &rtp);
    gst_rtp_buffer_set_timestamp(&rtp, sequence * 90);
    gst_rtp_buffer_set_ssrc(&rtp, 1234);
    gst_rtp_buffer_set_marker(&rtp, TRUE);
    gst_rtp_buffer_unmap(&rtp);
    GST_BUFFER_PTS(buffer) = sequence * GST_MSECOND;
    return gst_pad_push(source, buffer);
  }
};

using Clock = std::chrono::steady_clock;
std::chrono::milliseconds since(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
}
// Holds whatever the gate pushes at the consumer until released, as a transport
// that waits for a packet's time does.
struct Hold {
  Fixture& fixture;
  gulong probe;
  explicit Hold(Fixture& f) : fixture(f) {
    {
      std::lock_guard<std::mutex> lock(fixture.mutex);
      fixture.blocked = fixture.release = false;
    }
    probe = gst_pad_add_probe(
        fixture.output,
        GST_PAD_PROBE_TYPE_BUFFER,
        +[](GstPad*, GstPadProbeInfo*, gpointer data) {
          auto& f = *static_cast<Fixture*>(data);
          std::unique_lock<std::mutex> lock(f.mutex);
          f.blocked = true;
          f.ready.notify_all();
          f.ready.wait(lock, [&] { return f.release; });
          return GST_PAD_PROBE_OK;
        },
        &fixture,
        nullptr);
  }
  void reached() {
    std::unique_lock<std::mutex> lock(fixture.mutex);
    check(
        fixture.ready.wait_for(lock, std::chrono::seconds(2), [&] { return fixture.blocked; }),
        "A packet did not reach the held output");
  }
  void release() {
    {
      std::lock_guard<std::mutex> lock(fixture.mutex);
      fixture.release = true;
    }
    fixture.ready.notify_all();
  }
  ~Hold() {
    release();
    gst_pad_remove_probe(fixture.output, probe);
  }
};
void play_again(Fixture& fixture) {
  check(
      gst_element_set_state(fixture.gate, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          gst_element_set_state(fixture.gate, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE,
      "Cannot pause and play the gate");
}

// A pause that leaves the transport running lets it send what it was handed
// and what was admitted behind that, and holds whatever comes later.
void drain_before_pause() {
  Fixture fixture;
  const auto far = [] { return Clock::now() + std::chrono::seconds(5); };
  check(
      hm::preview::rtp_gate_handed_over(fixture.gate) == Clock::time_point{},
      "A gate that has sent nothing says when it last did");
  auto before = Clock::now();
  check(
      fixture.encode(1, true) && fixture.push(1) == GST_FLOW_OK && fixture.delivered.size() == 1,
      "Cannot start the stream to drain");
  check(
      hm::preview::rtp_gate_handed_over(fixture.gate) >= before &&
          hm::preview::rtp_gate_handed_over(fixture.gate) <= Clock::now(),
      "The gate does not say when it last handed a packet over");
  // Nothing on its way: at once.
  auto start = Clock::now();
  check(
      hm::preview::rtp_gate_drain(fixture.gate, far()) && since(start) < std::chrono::seconds(2),
      "An idle gate did not drain at once");
  // What the drain held back is not sent after it, and playing again asks for a keyframe.
  before = hm::preview::rtp_gate_handed_over(fixture.gate);
  check(
      fixture.encode(2, false) && fixture.push(2) == GST_FLOW_OK && fixture.delivered.size() == 1 &&
          hm::preview::rtp_gate_handed_over(fixture.gate) == before,
      "A packet left the gate after the pause's drain, or a held one counted as handed over");
  play_again(fixture);
  check(
      !fixture.encode(3, false) && fixture.encode(4, true) && fixture.push(4) == GST_FLOW_OK &&
          fixture.delivered.size() == 2,
      "Playing again after a held packet did not recover with a keyframe");

  // A push held downstream at the pause: the drain waits for it to return.
  check(fixture.encode(5, false), "Cannot encode the frame to hold");
  {
    Hold hold(fixture);
    auto pushing = std::async(std::launch::async, [&] { return fixture.push(5); });
    hold.reached();
    auto draining = std::async(std::launch::async, [&] { return hm::preview::rtp_gate_drain(fixture.gate, far()); });
    check(
        draining.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "The drain returned while a push was held downstream: the pause would keep that packet from its peer");
    hold.release();
    check(pushing.get() == GST_FLOW_OK && draining.get(), "The drain did not follow the held push");
  }
  check(fixture.delivered.size() == 3, "The held packet did not reach its peer");
  play_again(fixture);

  // A frame that was admitted and is still in the encoder: the drain waits for its packets.
  check(fixture.encode(6, false), "Cannot encode the frame that is still upstream");
  {
    auto draining = std::async(std::launch::async, [&] { return hm::preview::rtp_gate_drain(fixture.gate, far()); });
    check(
        draining.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "The drain returned with an admitted frame still on its way: the pause would lose it");
    check(fixture.push(6) == GST_FLOW_OK && draining.get(), "The drain did not follow the admitted frame");
  }
  check(fixture.delivered.size() == 4, "The admitted frame did not reach its peer");
  play_again(fixture);

  // A frame that never comes is what the bound is for: no sooner, and then the gate holds it.
  check(fixture.encode(7, false), "Cannot encode the frame that never arrives");
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_drain(fixture.gate, start + std::chrono::milliseconds(80)) &&
          since(start) >= std::chrono::milliseconds(80),
      "A drain that could not finish did not last its bound, or reported that it finished");
  check(fixture.push(7) == GST_FLOW_OK && fixture.delivered.size() == 4, "A late frame left after a drain's bound");
  play_again(fixture);

  // A push that does not return is bounded the same way.
  check(fixture.encode(8, true), "Cannot encode the frame for a stalled peer");
  {
    Hold hold(fixture);
    auto pushing = std::async(std::launch::async, [&] { return fixture.push(8); });
    hold.reached();
    start = Clock::now();
    check(
        !hm::preview::rtp_gate_drain(fixture.gate, start + std::chrono::milliseconds(80)) &&
            since(start) >= std::chrono::milliseconds(80),
        "A stalled push did not bound the drain");
    // That was the push's bound for this pause: the frame the pause presents
    // is asked for without a second one.
    start = Clock::now();
    check(
        !hm::preview::rtp_gate_pause_presented(fixture.gate, "program", 1) &&
            since(start) < hm::preview::kRtpGatePauseBound / 2,
        "A push that had stalled through a pause's drain was waited for a second time");
    hold.release();
    check(pushing.get() == GST_FLOW_OK, "The stalled push was lost");
  }
  play_again(fixture);

  // A gate that is closed hands nothing over: whatever was admitted, at once.
  check(hm::preview::rtp_gate_begin_transition(fixture.gate, 2), "Cannot begin a peer change");
  hm::preview::FrameIdentityMeta waiting{};
  waiting.channel = const_cast<char*>("program");
  waiting.operation = 1;
  waiting.sequence = 9;
  waiting.source_pts = waiting.presentation_pts = 9 * GST_MSECOND;
  check(
      fixture.monitor->Admit(&waiting).accepted && fixture.monitor->pending() == 1,
      "Cannot admit behind a closed gate");
  start = Clock::now();
  check(
      hm::preview::rtp_gate_drain(fixture.gate, far()) && since(start) < std::chrono::seconds(2),
      "A closed gate made the drain wait for a frame it cannot hand over");
}

// The thread that admits frames gives a peer that is connecting a bounded time
// to open the gate, once, and a stop does not have to wait for it.
void wait_for_open_gate() {
  Fixture fixture;
  const auto long_bound = std::chrono::seconds(20);
  auto start = Clock::now();
  check(
      hm::preview::rtp_gate_wait_open(fixture.gate, long_bound) && since(start) < std::chrono::seconds(2),
      "An open gate made its admission wait");

  // A peer that connects during the wait ends it.
  check(
      hm::preview::rtp_gate_begin_transition(fixture.gate, 2) &&
          hm::preview::rtp_gate_finish_transition(
              fixture.gate,
              2,
              [&] {
                std::lock_guard<std::mutex> lock(fixture.mutex);
                fixture.downstream_peer = 2;
                return true;
              }) &&
          fixture.request_ready(2, false),
      "Cannot replace the peer");
  {
    auto waiting =
        std::async(std::launch::async, [&] { return hm::preview::rtp_gate_wait_open(fixture.gate, long_bound); });
    check(
        waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "An admission did not wait for a peer that had not connected");
    start = Clock::now();
    check(fixture.request_ready(2, true), "Cannot connect the peer");
    check(
        waiting.get() && since(start) < std::chrono::seconds(5) && hm::preview::rtp_gate_is_open(fixture.gate),
        "A peer that connected did not end the admission's wait with an open gate");
  }

  // A peer that does not connect holds one admission for the bound, and none after it.
  check(fixture.request_ready(2, false), "Cannot disconnect the peer");
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_wait_open(fixture.gate, std::chrono::milliseconds(80)) &&
          since(start) >= std::chrono::milliseconds(80),
      "A wait for a peer that did not connect did not last its bound");
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_wait_open(fixture.gate, long_bound) && since(start) < std::chrono::seconds(5),
      "A second admission waited for the same peer");
  // Until the gate has been open again, whether or not an admission came while it was.
  check(fixture.set_ready(2, true), "Cannot reconnect");
  check(fixture.request_ready(2, false), "Cannot disconnect the peer a second time");
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_wait_open(fixture.gate, std::chrono::milliseconds(80)) &&
          since(start) >= std::chrono::milliseconds(80),
      "A gate that had been open again did not get its wait back");
  // And until the element plays again: a resume is a new chance to connect in time.
  play_again(fixture);
  {
    auto waiting =
        std::async(std::launch::async, [&] { return hm::preview::rtp_gate_wait_open(fixture.gate, long_bound); });
    check(
        waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "Playing again did not give the admission its wait back");
    // Stop during the wait: the element leaves PAUSED for READY while the admission waits.
    start = Clock::now();
    check(gst_element_set_state(fixture.gate, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE, "Cannot stop the gate");
    check(
        !waiting.get() && since(start) < std::chrono::seconds(5),
        "A stop waited for an admission's bound instead of ending its wait");
  }
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_wait_open(fixture.gate, long_bound) && since(start) < std::chrono::seconds(5),
      "A stopped gate made an admission wait");
  // Started again, the gate may be waited for again, and retiring it ends that wait too.
  check(gst_element_set_state(fixture.gate, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot restart the gate");
  auto waiting =
      std::async(std::launch::async, [&] { return hm::preview::rtp_gate_wait_open(fixture.gate, long_bound); });
  check(
      waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
      "A restarted gate did not give the admission its wait back");
  start = Clock::now();
  hm::preview::rtp_gate_stop(fixture.gate);
  check(!waiting.get() && since(start) < std::chrono::seconds(5), "Retiring the gate did not end an admission's wait");
}
} // namespace

// An admission's wait for something of its own (the encoder taking a request):
// it ends when that is done, at its bound, or when the gate stops.
void wait_for_admission() {
  Fixture fixture;
  const auto long_bound = std::chrono::seconds(20);
  std::atomic<bool> done{true};
  const auto is_done = [&] { return done.load(); };
  auto start = Clock::now();
  check(
      hm::preview::rtp_gate_wait(fixture.gate, long_bound, is_done) && since(start) < std::chrono::seconds(2),
      "A wait for what was already done waited");
  done = false;
  {
    auto waiting =
        std::async(std::launch::async, [&] { return hm::preview::rtp_gate_wait(fixture.gate, long_bound, is_done); });
    check(
        waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "A wait returned before what it waited for was done");
    start = Clock::now();
    done = true;
    check(
        waiting.get() && since(start) < std::chrono::seconds(2), "A wait did not end when what it waited for was done");
  }
  done = false;
  start = Clock::now();
  check(
      !hm::preview::rtp_gate_wait(fixture.gate, std::chrono::milliseconds(80), is_done) &&
          since(start) >= std::chrono::milliseconds(80) && since(start) < std::chrono::seconds(5),
      "A wait for what is never done did not last its bound and no longer");
  // Stop during the wait.
  auto waiting =
      std::async(std::launch::async, [&] { return hm::preview::rtp_gate_wait(fixture.gate, long_bound, is_done); });
  check(
      waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
      "A wait returned before the gate stopped");
  start = Clock::now();
  check(gst_element_set_state(fixture.gate, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE, "Cannot stop the gate");
  check(
      !waiting.get() && since(start) < std::chrono::seconds(5), "A stop waited for what an admission was waiting for");
}

GstClockTime running_time(GstElement* pipeline) {
  GstClock* clock = gst_element_get_clock(pipeline);
  check(clock, "The pipeline has no clock");
  const GstClockTime now = gst_clock_get_time(clock);
  gst_object_unref(clock);
  return now - gst_element_get_base_time(pipeline);
}

// The transport the drain is for begins with GStreamer's clocksync, which
// webrtcbin puts in front of each peer and which holds a packet until the
// packet's time. Paused with its pipeline, the transport does not send that
// packet: it leaves the clocksync at its time and stops at the sink behind
// it, which takes nothing while it is PAUSED, and the drain cannot finish. A
// pause that leaves the transport out, as WebPreviewTarget::BeginPause does
// with the endpoint, has the packet sent at its time, the drain finish, and
// the transport follow its pipeline afterwards.
void pause_around_transport(bool left_out) {
  auto monitor = std::make_shared<hm::preview::TransportMonitor>(8, 32, 32);
  GstElement* pipeline = gst_pipeline_new("pause-fixture");
  GstElement* gate = hm::preview::rtp_gate_create("gate", monitor);
  GstElement* transport = gst_bin_new("transport");
  GstElement* held = gst_element_factory_make("clocksync", nullptr);
  GstElement* peer = gst_element_factory_make("fakesink", nullptr);
  check(pipeline && gate && transport && held && peer, "Cannot build the transport fixture");
  static std::atomic<unsigned> received;
  received = 0;
  g_object_set(peer, "sync", FALSE, "async", FALSE, "signal-handoffs", TRUE, nullptr);
  g_signal_connect(
      peer, "handoff", G_CALLBACK(+[](GstElement*, GstBuffer*, GstPad*, gpointer) { ++received; }), nullptr);
  gst_bin_add_many(GST_BIN(transport), held, peer, nullptr);
  GstPad* inner = gst_element_get_static_pad(held, "sink");
  check(
      gst_element_link(held, peer) && gst_element_add_pad(transport, gst_ghost_pad_new("sink", inner)),
      "Cannot assemble the transport");
  gst_object_unref(inner);
  gst_bin_add_many(GST_BIN(pipeline), gate, transport, nullptr);
  GstPad* input = gst_element_get_static_pad(gate, "sink");
  GstPad* source = gst_pad_new("source", GST_PAD_SRC);
  gst_pad_set_active(source, TRUE);
  check(
      gst_element_link(gate, transport) && gst_pad_link(source, input) == GST_PAD_LINK_OK &&
          gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE,
      "Cannot start the transport fixture");
  gst_pad_push_event(source, gst_event_new_stream_start("pause-fixture"));
  GstCaps* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  gst_pad_push_event(source, gst_event_new_caps(caps));
  gst_caps_unref(caps);
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  gst_pad_push_event(source, gst_event_new_segment(&segment));
  check(
      hm::preview::rtp_gate_begin_transition(gate, 1) &&
          hm::preview::rtp_gate_finish_transition(gate, 1, [] { return true; }) &&
          hm::preview::rtp_gate_set_ready(gate, 1, true, [](bool) { return true; }) && monitor->Select("program", 1),
      "Cannot bind the transport's peer");
  for (const auto deadline = Clock::now() + std::chrono::seconds(2); !hm::preview::rtp_gate_is_ready(gate, 1);) {
    check(Clock::now() < deadline, "The transport's gate did not open");
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  // A frame at `time`: admitted, encoded, and its one packet pushed at the gate.
  const auto send = [&](std::uint64_t sequence, GstClockTime time, bool idr) {
    hm::preview::FrameIdentityMeta frame{};
    frame.channel = const_cast<char*>("program");
    frame.operation = 1;
    frame.sequence = sequence;
    frame.source_pts = sequence * GST_SECOND;
    frame.presentation_pts = time;
    check(monitor->Admit(&frame).accepted, "The transport fixture's frame was rejected");
    const guint8 bytes[]{0, 0, 0, 1, static_cast<guint8>(idr ? 0x65 : 0x41), 0x80};
    GstBuffer* unit = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
    gst_buffer_fill(unit, 0, bytes, sizeof(bytes));
    GST_BUFFER_PTS(unit) = time;
    check(monitor->Encoded(unit), "The transport fixture's access unit was rejected");
    gst_buffer_unref(unit);
    GstBuffer* packet = gst_rtp_buffer_new_allocate(2, 0, 0);
    GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
    gst_rtp_buffer_map(packet, GST_MAP_WRITE, &rtp);
    gst_rtp_buffer_set_timestamp(&rtp, static_cast<guint32>(gst_util_uint64_scale(time, 90000, GST_SECOND)));
    gst_rtp_buffer_set_ssrc(&rtp, 1234);
    gst_rtp_buffer_set_marker(&rtp, TRUE);
    gst_rtp_buffer_unmap(&rtp);
    GST_BUFFER_PTS(packet) = time;
    return gst_pad_push(source, packet);
  };
  const auto state = [](GstElement* element) {
    GstState current = GST_STATE_NULL;
    gst_element_get_state(element, &current, nullptr, 0);
    return current;
  };
  // The stream's first frame is due at once and leaves at once, and its
  // receiver says that it has shown it.
  check(
      send(1, running_time(pipeline), true) == GST_FLOW_OK && received == 1,
      "The transport did not send a frame that was due");
  const auto sent = monitor->TakeEvents();
  check(
      !sent.empty() && sent.back().kind == hm::preview::TransportEvent::Kind::kPacketized &&
          monitor->Presented({sent.back().frame, sent.back().rtp_timestamp, sent.back().ssrc}).has_value(),
      "The transport fixture's receiver could not acknowledge the first frame");
  // The next one is due in a second: the transport holds its packet, and the pipeline pauses meanwhile.
  const auto due = Clock::now() + std::chrono::seconds(1);
  auto pushing = std::async(std::launch::async, [&] { return send(2, running_time(pipeline) + GST_SECOND, false); });
  for (const auto deadline = Clock::now() + std::chrono::milliseconds(500); monitor->counters().packets < 2;) {
    check(Clock::now() < deadline, "The transport fixture's packet did not reach the gate");
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if (left_out)
    gst_element_set_locked_state(transport, TRUE);
  check(
      gst_element_set_state(pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          state(gate) == GST_STATE_PAUSED && state(transport) == (left_out ? GST_STATE_PLAYING : GST_STATE_PAUSED),
      "The pipeline did not pause as the case needs");
  check(received == 1, "The transport sent a packet before its time");
  const auto start = Clock::now();
  if (left_out) {
    check(
        hm::preview::rtp_gate_drain(gate, start + std::chrono::seconds(5)) && received == 2,
        "A transport left out of the pause did not send the packet it held: the next peer would never get that frame");
    check(
        Clock::now() >= due - std::chrono::milliseconds(100) && pushing.get() == GST_FLOW_OK && monitor->pending() == 0,
        "The held packet left before its time, or was not handed over");
    gst_element_set_locked_state(transport, FALSE);
    check(
        gst_element_sync_state_with_parent(transport) && state(transport) == GST_STATE_PAUSED,
        "The transport did not follow its pipeline once the pause was finished");
    // Nothing is in flight in this pause: the frame its owner asks about, the
    // one an editor's browser shows, is named at once.
    const auto asked = Clock::now();
    const auto shown = hm::preview::rtp_gate_pause_presented(gate, "program", 1, 1);
    check(
        shown && shown->sequence == 1 && since(asked) < hm::preview::kRtpGatePauseBound / 2,
        "A pause that had sent what its transport held could not name the frame its receiver had shown");
  } else {
    check(
        !hm::preview::rtp_gate_drain(gate, start + std::chrono::milliseconds(300)) &&
            since(start) >= std::chrono::milliseconds(300),
        "The drain finished with a packet held in a paused transport");
    // And nothing can be read past that push for as long as the pause lasts.
    check(
        !hm::preview::rtp_gate_pause_presented(gate, "program", 1, 1),
        "A pause whose transport holds a push named the frame its receiver had shown");
    std::this_thread::sleep_until(due + std::chrono::milliseconds(300));
    check(
        received == 1,
        "A transport that pauses with its pipeline sent the packet it held: this case no longer shows what the pause has to leave out");
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (pushing.valid())
    pushing.get();
  hm::preview::rtp_gate_stop(gate);
  gst_pad_unlink(source, input);
  gst_object_unref(source);
  gst_object_unref(input);
  gst_object_unref(pipeline);
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  Fixture fixture;
  check(hm::preview::rtp_gate_is_open(fixture.gate), "Connected gate reported closed");
  check(fixture.encode(1, true), "Initial IDR encode failed");
  const auto probe = gst_pad_add_probe(
      fixture.output,
      GST_PAD_PROBE_TYPE_BUFFER,
      +[](GstPad*, GstPadProbeInfo*, gpointer data) {
        auto& f = *static_cast<Fixture*>(data);
        std::unique_lock<std::mutex> lock(f.mutex);
        f.blocked = true;
        f.ready.notify_all();
        f.ready.wait(lock, [&] { return f.release; });
        return GST_PAD_PROBE_OK;
      },
      &fixture,
      nullptr);
  auto pushing = std::async(std::launch::async, [&] { return fixture.push(1); });
  {
    std::unique_lock<std::mutex> lock(fixture.mutex);
    check(
        fixture.ready.wait_for(lock, std::chrono::seconds(2), [&] { return fixture.blocked; }),
        "Accepted old-peer packet did not reach the held output boundary");
  }
  // This must not wait for the held compressed push. Real callers now NULL/
  // detach the old transport to release its waits before FinishTransition.
  auto events = fixture.monitor->TakeEvents();
  check(
      !events.empty() && events.back().kind == hm::preview::TransportEvent::Kind::kPacketized,
      "Held peer packet has no sender identity");
  check(
      !fixture.monitor->ReceiverFrame("program", 1),
      "A held outgoing packet was treated as a completed scoreboard picture");
  auto event = events.back();
  hm::preview::PacketFrame receipt{event.frame, event.rtp_timestamp, event.ssrc};
  check(hm::preview::rtp_gate_begin_transition(fixture.gate, 2), "Could not close output in flight");
  check(!hm::preview::rtp_gate_is_open(fixture.gate), "Gate reported open during a peer transition");
  check(!fixture.monitor->Presented(receipt), "Old receipt survived until endpoint transition completed");
  auto replacing = std::async(std::launch::async, [&] {
    {
      std::lock_guard<std::mutex> lock(fixture.mutex);
      fixture.replacement_started = true;
      fixture.ready.notify_all();
    }
    return hm::preview::rtp_gate_finish_transition(fixture.gate, 2, [&] {
      std::lock_guard<std::mutex> lock(fixture.mutex);
      fixture.downstream_peer = 2;
      return true;
    });
  });
  {
    std::unique_lock<std::mutex> lock(fixture.mutex);
    fixture.ready.wait(lock, [&] { return fixture.replacement_started; });
  }
  const bool waited = replacing.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout;
  {
    std::lock_guard<std::mutex> lock(fixture.mutex);
    fixture.release = true;
    fixture.ready.notify_all();
  }
  check(
      pushing.get() == GST_FLOW_OK && replacing.get() && waited,
      "Peer replacement crossed an admitted packet still in flight");
  gst_pad_remove_probe(fixture.output, probe);
  check(
      fixture.delivered.size() == 1 && fixture.delivered.front().second == 1,
      "Old-peer RTP packet reached the replacement transport");
  check(!fixture.set_ready(1, true), "Stale connection notification opened new peer");
  check(!hm::preview::rtp_gate_is_open(fixture.gate), "A negotiating peer reported an open gate");
  check(
      fixture.encode(2, true) && fixture.push(2) == GST_FLOW_OK && fixture.delivered.size() == 1,
      "A negotiating peer admitted media");
  check(fixture.set_ready(2, true), "Connection readiness failed");
  check(hm::preview::rtp_gate_is_open(fixture.gate), "Connected peer reported a closed gate");
  check(
      fixture.push(2) == GST_FLOW_OK && fixture.delivered.size() == 1 && !fixture.encode(3, false),
      "Negotiation-period IDR or its dependent delta established recovery");
  check(
      fixture.encode(4, true) && fixture.push(4) == GST_FLOW_OK && fixture.delivered.size() == 2 &&
          fixture.delivered.back().second == 2,
      "Fresh connected-peer IDR was not delivered");
  check(
      fixture.set_ready(2, false) && !hm::preview::rtp_gate_is_open(fixture.gate) && fixture.encode(5, true) &&
          fixture.set_ready(2, true) && fixture.push(5) == GST_FLOW_OK && fixture.delivered.size() == 2 &&
          fixture.encode(6, true) && fixture.push(6) == GST_FLOW_OK && fixture.delivered.size() == 3,
      "Reconnection did not renew IDR recovery");
  // The consumer models the endpoint valve, not a decoded browser. Hold a
  // dependent delta after RTP admission, close/reopen the same peer, and prove
  // that the endpoint remains closed until this accepted push has returned.
  check(fixture.encode(7, false), "Established-peer delta was not encoded");
  {
    std::lock_guard<std::mutex> lock(fixture.mutex);
    fixture.blocked = fixture.release = false;
  }
  const auto ready_probe = gst_pad_add_probe(
      fixture.output,
      GST_PAD_PROBE_TYPE_BUFFER,
      +[](GstPad*, GstPadProbeInfo*, gpointer data) {
        auto& f = *static_cast<Fixture*>(data);
        std::unique_lock<std::mutex> lock(f.mutex);
        f.blocked = true;
        f.ready.notify_all();
        f.ready.wait(lock, [&] { return f.release; });
        return GST_PAD_PROBE_OK;
      },
      &fixture,
      nullptr);
  auto delta = std::async(std::launch::async, [&] { return fixture.push(7); });
  {
    std::unique_lock<std::mutex> lock(fixture.mutex);
    check(
        fixture.ready.wait_for(lock, std::chrono::seconds(2), [&] { return fixture.blocked; }),
        "Delta did not reach the post-admission hold");
  }
  events = fixture.monitor->TakeEvents();
  check(
      !events.empty() && events.back().kind == hm::preview::TransportEvent::Kind::kPacketized,
      "Held reconnect packet has no sender identity");
  check(
      !fixture.monitor->ReceiverFrame("program", 1),
      "A queued marker advanced the scoreboard past the connected peer's last handoff");
  event = events.back();
  receipt = {event.frame, event.rtp_timestamp, event.ssrc};
  check(fixture.request_ready(2, false) && fixture.request_ready(2, true), "Readiness requests blocked/rejected");
  check(!fixture.monitor->Presented(receipt), "Reconnect receipt survived while its endpoint was closed");
  // Give the deferred worker a turn while the admitted packet still owns its
  // flow barrier. Reopening early must fail even when callback order is stable.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  {
    std::lock_guard<std::mutex> lock(fixture.mutex);
    check(!fixture.downstream_open, "Endpoint reopened while an admitted delta remained in flight");
    fixture.release = true;
    fixture.ready.notify_all();
  }
  check(delta.get() == GST_FLOW_OK && fixture.wait_ready(2), "Deferred readiness did not complete after drain");
  gst_pad_remove_probe(fixture.output, ready_probe);
  check(
      fixture.delivered.size() == 3 && !fixture.encode(8, false) && fixture.encode(9, true) &&
          fixture.push(9) == GST_FLOW_OK && fixture.delivered.size() == 4,
      "A held pre-disconnect delta crossed the reopen before a fresh IDR");
  check(!fixture.monitor->ReceiverFrame("program", 1), "Unacknowledged reconnect frame was selected");
  events = fixture.monitor->TakeEvents();
  event = events.back();
  receipt = {event.frame, event.rtp_timestamp, event.ssrc};
  check(fixture.monitor->Presented(receipt).has_value(), "The receiver could not report its displayed frame");
  check(
      fixture.encode(10, false) && fixture.push(10) == GST_FLOW_OK && fixture.delivered.size() == 5,
      "A sender picture did not pass the endpoint");
  check(gst_element_set_state(fixture.gate, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE, "Cannot pause gate");
  const auto held = hm::preview::rtp_gate_pause_presented(fixture.gate, "program", 1);
  check(
      held && held->sequence == 9 && held->pair_pts == 9 * 33 * GST_MSECOND,
      "Pause selected the unpresented final marker");
  check(
      fixture.encode(11, false) && fixture.push(11) == GST_FLOW_OK && fixture.delivered.size() == 5 &&
          !hm::preview::rtp_gate_pause_presented(fixture.gate, "program", 1, 11),
      "A late marker was admitted while paused");
  events = fixture.monitor->TakeEvents();
  for (const auto& shown : events) {
    if (shown.kind == hm::preview::TransportEvent::Kind::kPacketized && shown.frame.sequence == 10)
      check(
          fixture.monitor->Presented({shown.frame, shown.rtp_timestamp, shown.ssrc}).has_value(),
          "Late frozen-browser presentation was refused");
  }
  const auto later = hm::preview::rtp_gate_pause_presented(fixture.gate, "program", 1, 10);
  check(later && later->pair_pts == 10 * 33 * GST_MSECOND, "Exact frozen browser picture was unavailable");
  check(
      gst_element_set_state(fixture.gate, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
          !fixture.encode(12, false) && fixture.encode(13, true) && fixture.push(13) == GST_FLOW_OK &&
          !fixture.monitor->ReceiverFrame("program", 1, 9),
      "Resume failed to recover or retained a preceding receiver identity");
  drain_before_pause();
  wait_for_open_gate();
  wait_for_admission();
  pause_around_transport(false);
  pause_around_transport(true);
  return 0;
}
