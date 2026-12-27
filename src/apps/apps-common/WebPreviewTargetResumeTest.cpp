// What a new peer, a new route and a pause must not cost the browser's
// preview, held without a GPU on the target's own probes, ledger, gate and
// endpoint:
//
// - the frame that needs a keyframe is the frame that is sent, whichever of its
//   two submissions the encoder keys, and the page is told of one frame under
//   the RTP timestamp of the access unit that was sent;
// - the frame is submitted behind its carrier when the encoder has taken the
//   request, not before;
// - a recovery asks the encoder once, and again only when a second frame
//   behind its request, or behind its kept keyframe, still needs the keyframe;
//   behind an opened encoder's first submission no frame asks again;
// - the encoder's property is not set while a request has not been answered by
//   an IDR, whoever made it: a recovery whose frame a newer peer overtook, or a
//   receiver's picture-loss report, leaves a request that keys the next
//   recovery's carrier, and a second one made with that carrier would key the
//   frame after it too;
// - an encoder that has just been opened keys its first submission whatever
//   is asked, so a stream's first frame sets nothing, at a start and after the
//   target's reset, and the reset withdraws a request the encoder had not
//   taken when it was closed;
// - a frame admitted while a peer has not connected waits for the gate once,
//   for at most a frame's interval, and a stop waits neither for that nor for
//   an encoder that does not answer;
// - a pause that the owner brackets leaves the endpoint playing until the
//   owner finishes it, and with a connected peer (GStreamer's webrtcbin on the
//   other side of a loopback) the frame that was waiting in the transport is
//   sent in the pause, and the pause is finished its bound after it began,
//   not as soon as that frame has left.
//
// Stand-ins take the names the target asks the registry for. The encoder's
// takes a keyframe request as nvv4l2h264enc was measured to on x86 DeepStream
// 9.1.1 and 9.2: a little after an access unit has left it, here on its output
// thread, and then its force-idr property reads back false and its next
// submission is keyed. A request it has taken keys that submission whatever
// is asked of it meanwhile, and a request made meanwhile is taken in its turn:
// two requests, two keyframes. A request it has not taken outlives its closing
// (measured on 9.1.1: the property still reads back, and the request is taken
// behind the first access unit of the next start) and is withdrawn when the
// property is written false.
// How many access units have to leave first is the case: none (it keys the
// submission the request is made with), one (the measured encoder), two (too
// late for the frame) or never. Its access units leave on a thread of its own
// a few milliseconds after they were submitted, as an encoder's do. The parser
// passes them on and the payloader makes two packets of each. What leaves the
// target's selected stream is handed to the encoder's input: the surface
// between the two needs a GPU. selected_preview_stream_gpu_test runs the real
// encoder.
#include "hstream/src/apps/apps-common/PreviewRtpGate.h"
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"
#include "hstream/src/apps/apps-common/WebRtcEndpoint.h"

#include <gst/rtp/gstrtpbuffer.h>
#include <gst/sdp/sdp.h>
#include <gst/webrtc/webrtc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

void Check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << message << std::endl;
    // The stand-in encoder's thread is still running: leave without unwinding it.
    std::_Exit(1);
  }
}

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

struct Submission {
  GstClockTime pts;
  bool keyframe;
};
constexpr unsigned kNever = 1000;

// One encoder at a time: the fixture below builds one target.
struct Encoder {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Submission> queue;
  std::vector<Submission> submitted;
  // A request is taken once this many access units have left since it was made,
  // and answered by the first submission after that.
  unsigned answer_after{1};
  bool requested{false}, taken{false}, first{true}, emitting{false}, stop{true};
  // A request the encoder had taken when the next one was made.
  bool armed{false};
  // No access unit leaves while this is set: a case's hold on the output.
  bool hold{false};
  // How often the request was made of this encoder.
  unsigned asked{0};
  // Held by a case while it changes what the request reads back as.
  std::mutex reading;
  unsigned left_since{0};
  std::thread output;
  GstPad* src{nullptr};
} encoder;

void set_property(GObject*, guint, const GValue*, GParamSpec*) {}
void get_property(GObject*, guint, GValue* value, GParamSpec* spec) {
  // The request reads back until the encoder has taken it.
  if (g_str_equal(spec->name, "force-idr")) {
    std::lock_guard<std::mutex> reading(encoder.reading);
    std::lock_guard<std::mutex> lock(encoder.mutex);
    g_value_set_boolean(value, encoder.requested && !encoder.taken);
  }
}
void set_encoder_property(GObject*, guint, const GValue* value, GParamSpec* spec) {
  if (!g_str_equal(spec->name, "force-idr"))
    return;
  std::lock_guard<std::mutex> lock(encoder.mutex);
  if (!g_value_get_boolean(value)) {
    // Written false, a request the encoder has not taken is withdrawn.
    if (!encoder.taken)
      encoder.requested = false;
    return;
  }
  ++encoder.asked;
  encoder.armed = encoder.armed || (encoder.requested && encoder.taken);
  encoder.requested = true;
  encoder.taken = encoder.answer_after == 0;
  encoder.left_since = 0;
}

void install(
    GObjectClass* object,
    GObjectSetPropertyFunc setter,
    const char* const* unsigned_names,
    const char* const* boolean_names,
    const char* const* integer_names = nullptr) {
  object->set_property = setter;
  object->get_property = get_property;
  guint id = 0;
  for (; unsigned_names && *unsigned_names; ++unsigned_names)
    g_object_class_install_property(
        object, ++id, g_param_spec_uint(*unsigned_names, *unsigned_names, "", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
  for (; boolean_names && *boolean_names; ++boolean_names)
    g_object_class_install_property(
        object, ++id, g_param_spec_boolean(*boolean_names, *boolean_names, "", FALSE, G_PARAM_READWRITE));
  for (; integer_names && *integer_names; ++integer_names)
    g_object_class_install_property(
        object, ++id, g_param_spec_int(*integer_names, *integer_names, "", G_MININT, G_MAXINT, 0, G_PARAM_READWRITE));
  auto* element = GST_ELEMENT_CLASS(object);
  gst_element_class_add_static_pad_template(element, &sink_template);
  gst_element_class_add_static_pad_template(element, &source_template);
  gst_element_class_set_static_metadata(element, "stand-in", "Generic", "Test data", "HStream");
}

struct StandIn {
  GstElement element;
  GstPad *sink, *src;
};
struct StandInClass {
  GstElementClass element;
};

void add_pads(StandIn* self, GstPadChainFunction chain, GstPadEventFunction event) {
  self->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  self->src = gst_pad_new_from_static_template(&source_template, "src");
  gst_pad_set_chain_function(self->sink, chain);
  gst_pad_set_event_function(self->sink, event);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
}

GstFlowReturn drop_frame(GstPad*, GstObject*, GstBuffer* frame) {
  gst_buffer_unref(frame);
  return GST_FLOW_OK;
}
gboolean drop_event(GstPad*, GstObject*, GstEvent* event) {
  gst_event_unref(event);
  return TRUE;
}
gboolean pass_event(GstPad*, GstObject* parent, GstEvent* event) {
  return gst_pad_push_event(reinterpret_cast<StandIn*>(parent)->src, event);
}

// The converter is not in the frames' way here: it only has to exist.
using StandInConverter = StandIn;
using StandInConverterClass = StandInClass;
G_DEFINE_TYPE(StandInConverter, stand_in_converter, GST_TYPE_ELEMENT)
void stand_in_converter_class_init(StandInConverterClass* klass) {
  static const char* const names[] = {"gpu-id", "nvbuf-memory-type", "compute-hw", "output-buffers", nullptr};
  install(G_OBJECT_CLASS(klass), set_property, names, nullptr);
}
void stand_in_converter_init(StandInConverter* self) {
  add_pads(self, drop_frame, drop_event);
}

// The encoder: a submission is given its type when it is submitted, and its
// access unit leaves three milliseconds later on the output thread.
struct StandInEncoder {
  GstElement element;
  GstPad *sink, *src;
};
using StandInEncoderClass = StandInClass;
G_DEFINE_TYPE(StandInEncoder, stand_in_encoder, GST_TYPE_ELEMENT)

GstFlowReturn submit(GstPad*, GstObject*, GstBuffer* frame) {
  {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    // An encoder's first submission is a keyframe whatever it was asked.
    bool keyframe = encoder.first;
    encoder.first = false;
    if (encoder.armed) {
      keyframe = true;
      encoder.armed = false;
    } else if (encoder.requested && encoder.taken) {
      keyframe = true;
      encoder.requested = encoder.taken = false;
    }
    const Submission submission{GST_BUFFER_PTS(frame), keyframe};
    encoder.submitted.push_back(submission);
    encoder.queue.push_back(submission);
  }
  encoder.changed.notify_all();
  gst_buffer_unref(frame);
  return GST_FLOW_OK;
}

gboolean encoder_event(GstPad*, GstObject* parent, GstEvent* event) {
  auto* self = reinterpret_cast<StandInEncoder*>(parent);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return gst_pad_push_event(self->src, event);
  gst_event_unref(event);
  GstCaps* caps = gst_caps_from_string("video/x-h264,stream-format=byte-stream,alignment=au,width=640,height=360");
  const gboolean sent = gst_pad_push_event(self->src, gst_event_new_caps(caps));
  gst_caps_unref(caps);
  return sent;
}

void emit_access_units() {
  std::unique_lock<std::mutex> lock(encoder.mutex);
  for (;;) {
    encoder.changed.wait(lock, [] { return encoder.stop || !encoder.queue.empty(); });
    if (encoder.stop)
      return;
    const Submission next = encoder.queue.front();
    encoder.queue.pop_front();
    encoder.emitting = true;
    encoder.changed.notify_all();
    encoder.changed.wait(lock, [] { return encoder.stop || !encoder.hold; });
    if (encoder.stop) {
      encoder.emitting = false;
      return;
    }
    lock.unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    const guint8 bytes[]{0, 0, 0, 1, static_cast<guint8>(next.keyframe ? 0x65 : 0x41), 0x80};
    GstBuffer* unit = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
    gst_buffer_fill(unit, 0, bytes, sizeof(bytes));
    GST_BUFFER_PTS(unit) = next.pts;
    gst_pad_push(encoder.src, unit);
    lock.lock();
    // The request is taken after the access unit was seen downstream, not with
    // it: whoever submits as soon as the unit is back is too early.
    if (encoder.requested && !encoder.taken && ++encoder.left_since >= encoder.answer_after) {
      lock.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      lock.lock();
      encoder.taken = encoder.requested;
    }
    encoder.emitting = false;
    encoder.changed.notify_all();
  }
}

GstStateChangeReturn encoder_change_state(GstElement* element, GstStateChange transition) {
  if (transition == GST_STATE_CHANGE_NULL_TO_READY) {
    // An encoder that is opened keys its first submission. A request it had
    // not taken is its property's and outlives the closing, as the hardware
    // encoder's was measured to; one it had taken is taken here to go with
    // the device.
    std::lock_guard<std::mutex> lock(encoder.mutex);
    encoder.first = true;
    if (encoder.taken)
      encoder.requested = encoder.taken = false;
    encoder.armed = false;
  }
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    encoder.stop = false;
    encoder.output = std::thread(emit_access_units);
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    {
      std::lock_guard<std::mutex> lock(encoder.mutex);
      encoder.stop = true;
      encoder.queue.clear();
    }
    encoder.changed.notify_all();
    if (encoder.output.joinable())
      encoder.output.join();
  }
  return GST_ELEMENT_CLASS(stand_in_encoder_parent_class)->change_state(element, transition);
}

void stand_in_encoder_class_init(StandInEncoderClass* klass) {
  static const char* const names[] = {
      "bitrate", "profile", "iframeinterval", "idrinterval", "num-B-Frames", "tuning-info-id", "gpu-id", nullptr};
  static const char* const switches[] = {"insert-sps-pps", "force-idr", nullptr};
  install(G_OBJECT_CLASS(klass), set_encoder_property, names, switches);
  GST_ELEMENT_CLASS(klass)->change_state = encoder_change_state;
}
void stand_in_encoder_init(StandInEncoder* self) {
  self->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  self->src = gst_pad_new_from_static_template(&source_template, "src");
  gst_pad_set_chain_function(self->sink, submit);
  gst_pad_set_event_function(self->sink, encoder_event);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
  encoder.src = self->src;
}

// An encoder whose request can be made and not read back.
using StandInWriteOnlyEncoder = StandIn;
using StandInWriteOnlyEncoderClass = StandInClass;
G_DEFINE_TYPE(StandInWriteOnlyEncoder, stand_in_write_only_encoder, GST_TYPE_ELEMENT)
void stand_in_write_only_encoder_class_init(StandInWriteOnlyEncoderClass* klass) {
  static const char* const names[] = {
      "bitrate", "profile", "iframeinterval", "idrinterval", "num-B-Frames", "tuning-info-id", "gpu-id", nullptr};
  static const char* const switches[] = {"insert-sps-pps", nullptr};
  install(G_OBJECT_CLASS(klass), set_property, names, switches);
  g_object_class_install_property(
      G_OBJECT_CLASS(klass), 100, g_param_spec_boolean("force-idr", "force-idr", "", FALSE, G_PARAM_WRITABLE));
}
void stand_in_write_only_encoder_init(StandInWriteOnlyEncoder* self) {
  add_pads(self, drop_frame, drop_event);
}

// The parser passes access units on.
using StandInParser = StandIn;
using StandInParserClass = StandInClass;
G_DEFINE_TYPE(StandInParser, stand_in_parser, GST_TYPE_ELEMENT)
GstFlowReturn pass_unit(GstPad*, GstObject* parent, GstBuffer* unit) {
  return gst_pad_push(reinterpret_cast<StandIn*>(parent)->src, unit);
}
void stand_in_parser_class_init(StandInParserClass* klass) {
  install(G_OBJECT_CLASS(klass), set_property, nullptr, nullptr);
}
void stand_in_parser_init(StandInParser* self) {
  add_pads(self, pass_unit, pass_event);
}

// The payloader makes two packets of an access unit, the second with the marker.
using StandInPayloader = StandIn;
using StandInPayloaderClass = StandInClass;
G_DEFINE_TYPE(StandInPayloader, stand_in_payloader, GST_TYPE_ELEMENT)
GstFlowReturn packetize(GstPad*, GstObject* parent, GstBuffer* unit) {
  static guint16 sequence = 0;
  const GstClockTime pts = GST_BUFFER_PTS(unit);
  gst_buffer_unref(unit);
  GstFlowReturn flow = GST_FLOW_OK;
  for (int index = 0; index < 2 && flow == GST_FLOW_OK; ++index) {
    GstBuffer* packet = gst_rtp_buffer_new_allocate(4, 0, 0);
    GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
    gst_rtp_buffer_map(packet, GST_MAP_WRITE, &rtp);
    gst_rtp_buffer_set_payload_type(&rtp, 96);
    gst_rtp_buffer_set_seq(&rtp, ++sequence);
    gst_rtp_buffer_set_timestamp(&rtp, static_cast<guint32>(gst_util_uint64_scale(pts, 90000, GST_SECOND)));
    gst_rtp_buffer_set_ssrc(&rtp, 0x1234);
    gst_rtp_buffer_set_marker(&rtp, index == 1);
    gst_rtp_buffer_unmap(&rtp);
    GST_BUFFER_PTS(packet) = pts;
    flow = gst_pad_push(reinterpret_cast<StandIn*>(parent)->src, packet);
  }
  return flow;
}
gboolean payloader_event(GstPad*, GstObject* parent, GstEvent* event) {
  auto* self = reinterpret_cast<StandIn*>(parent);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return gst_pad_push_event(self->src, event);
  gst_event_unref(event);
  GstCaps* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  const gboolean sent = gst_pad_push_event(self->src, gst_event_new_caps(caps));
  gst_caps_unref(caps);
  return sent;
}
void stand_in_payloader_class_init(StandInPayloaderClass* klass) {
  static const char* const names[] = {"pt", nullptr};
  static const char* const integers[] = {"config-interval", nullptr};
  install(G_OBJECT_CLASS(klass), set_property, names, nullptr, integers);
}
void stand_in_payloader_init(StandInPayloader* self) {
  add_pads(self, packetize, payloader_event);
}

// A frame is presented at its own time.
GstFlowReturn present_at_frame_time(
    const GstSegment&,
    GstClockTime time,
    const std::atomic<bool>&,
    GstClockTime* presentation) {
  *presentation = time;
  return GST_FLOW_OK;
}

// The selected stream's events and frames go to the encoder's input and no further on their own way.
GstPadProbeReturn hand_to_encoder(GstPad*, GstPadProbeInfo* info, gpointer encoder_input) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)
    GST_PAD_PROBE_INFO_FLOW_RETURN(info) = gst_pad_chain(GST_PAD(encoder_input), GST_PAD_PROBE_INFO_BUFFER(info));
  else
    gst_pad_send_event(GST_PAD(encoder_input), GST_PAD_PROBE_INFO_EVENT(info));
  return GST_PAD_PROBE_HANDLED;
}

struct Sent {
  GstClockTime pts;
  bool marker;
  std::uint32_t rtp_timestamp;
};

// `frames` and `seconds`: the preview's rate, whose interval bounds an admission's waits.
hm::preview::WebPreviewConfig configuration(std::uint32_t frames, std::uint32_t seconds) {
  hm::preview::WebPreviewConfig config;
  config.name = "web-preview";
  config.stream_id = "resume-fixture";
  config.eof_channel = "program";
  config.surface = {640, 360, frames, seconds, 8, 0, 3};
  config.conversion_pool_frames = 8;
  config.bitrate = 1000000;
  config.idr_interval = 600;
  config.h264_profile = 0;
  config.encoder_tuning = 3;
  config.rtp_payload = 96;
  config.pending_frames = 64;
  config.pending_events = 64;
  config.presentation_history = 32;
  config.stun_server = "";
  return config;
}

// One target in a pipeline of its own, fed at its route and watched where its packets leave the gate.
struct Fixture {
  std::unique_ptr<hm::preview::WebPreviewTarget> target;
  GstElement *pipeline{nullptr}, *endpoint{nullptr}, *gate{nullptr}, *receiver{nullptr}, *sender{nullptr};
  GstPad *route{nullptr}, *feed{nullptr};
  std::mutex mutex;
  std::vector<Sent> sent;
  std::uint64_t peer{1}, operation{1};
  GstClockTime time{GST_SECOND};
  bool started{false};

  // `frames` and `seconds`: the target's configured rate. The cases that do
  // not time a wait use four frames a second: its interval, a quarter of a
  // second, is what an admission may wait for the gate and for the encoder to
  // take a request, and a busy host needs more than a thirtieth for the
  // stand-in's output thread. The frames are fed a thirtieth apart whatever
  // the rate.
  Fixture(std::uint32_t frames, std::uint32_t seconds, unsigned answer_after) {
    {
      std::lock_guard<std::mutex> lock(encoder.mutex);
      encoder.answer_after = answer_after;
      encoder.requested = encoder.taken = encoder.armed = encoder.hold = false;
      encoder.asked = 0;
      encoder.first = true;
      encoder.left_since = 0;
      // A fixture that was stopped under a held frame leaves that frame's submission behind.
      encoder.queue.clear();
      encoder.submitted.clear();
    }
    std::string failure;
    target = hm::preview::WebPreviewTarget::Create(
        configuration(frames, seconds),
        [](GstBuffer*, const hm::preview::OwnedSurfaceView&) { return true; },
        &failure);
    Check(target != nullptr, "Could not build the target on the stand-ins: " + failure);
    pipeline = gst_pipeline_new("resume-fixture");
    Check(pipeline && gst_bin_add(GST_BIN(pipeline), target->bin()), "Could not parent the target");
    endpoint = target->endpoint();
    GstElement* selected = gst_bin_get_by_name(GST_BIN(target->bin()), "selected");
    GstElement* input = gst_bin_get_by_name(GST_BIN(target->bin()), "encoder");
    gate = gst_bin_get_by_name(GST_BIN(target->bin()), "rtp-gate");
    Check(selected && input && gate, "The target lacks an element this test watches");
    GstPad* frames_out = gst_element_get_static_pad(selected, "src");
    GstPad* encoder_input = gst_element_get_static_pad(input, "sink");
    GstPad* packets = gst_element_get_static_pad(gate, "src");
    route = target->AddRoute("program");
    feed = gst_pad_new("feed", GST_PAD_SRC);
    Check(
        route && feed && gst_pad_set_active(feed, TRUE) && gst_pad_link(feed, route) == GST_PAD_LINK_OK &&
            gst_pad_add_probe(
                frames_out,
                GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
                hand_to_encoder,
                encoder_input,
                [](gpointer pad) { gst_object_unref(pad); }) &&
            gst_pad_add_probe(
                packets,
                GST_PAD_PROBE_TYPE_BUFFER,
                +[](GstPad*, GstPadProbeInfo* info, gpointer data) {
                  auto& self = *static_cast<Fixture*>(data);
                  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
                  if (gst_rtp_buffer_map(GST_PAD_PROBE_INFO_BUFFER(info), GST_MAP_READ, &rtp)) {
                    std::lock_guard<std::mutex> lock(self.mutex);
                    self.sent.push_back(
                        {GST_BUFFER_PTS(GST_PAD_PROBE_INFO_BUFFER(info)),
                         !!gst_rtp_buffer_get_marker(&rtp),
                         gst_rtp_buffer_get_timestamp(&rtp)});
                    gst_rtp_buffer_unmap(&rtp);
                  }
                  return GST_PAD_PROBE_OK;
                },
                this,
                nullptr),
        "Could not feed or watch the target");
    gst_object_unref(frames_out);
    gst_object_unref(packets);
    gst_object_unref(selected);
    gst_object_unref(input);
    Check(
        target->DetachPeer(peer) && target->SetPresentationMapper(present_at_frame_time, [] {}) &&
            gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
            target->Select(route, operation),
        "Could not start the target");
    // The drain's gate opens on another thread. Every case starts from an open
    // one: what a frame does at a closed gate is closed_gate's to show.
    WaitOpen();
  }

  ~Fixture() {
    if (receiver) {
      // The candidates' handlers name each other's peer: none may run once either is gone.
      g_signal_handlers_disconnect_by_data(sender, receiver);
      g_signal_handlers_disconnect_by_data(receiver, sender);
      target->DetachPeer(++peer);
      gst_object_unref(sender);
    }
    gst_object_unref(gate);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_pad_unlink(feed, route);
    target->RemoveRoute(route);
    gst_object_unref(feed);
    gst_object_unref(route);
    target.reset();
    gst_object_unref(pipeline);
  }

  // The next frame of the route, one thirtieth of a second after the one before; its time.
  GstClockTime Feed() {
    if (!started) {
      gst_pad_push_event(feed, gst_event_new_stream_start("resume-fixture"));
      GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=36,framerate=30/1");
      gst_pad_push_event(feed, gst_event_new_caps(caps));
      gst_caps_unref(caps);
      GstSegment segment;
      gst_segment_init(&segment, GST_FORMAT_TIME);
      gst_pad_push_event(feed, gst_event_new_segment(&segment));
      started = true;
    }
    time += GST_SECOND / 30;
    GstBuffer* frame = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(frame) = time;
    gst_pad_push(feed, frame);
    return time;
  }

  // Everything the encoder was given has left it and been taken or dropped downstream.
  void Settle() {
    std::unique_lock<std::mutex> lock(encoder.mutex);
    Check(
        encoder.changed.wait_for(
            lock, std::chrono::seconds(10), [] { return encoder.queue.empty() && !encoder.emitting; }),
        "The encoder's stand-in did not finish its access units");
  }

  void WaitOpen() {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!hm::preview::rtp_gate_is_open(gate)) {
      Check(Clock::now() < deadline, "The gate did not open for the drain");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // A recovery: the disconnected drain of a newer peer generation, which the gate reopens for.
  void Recover() {
    Check(target->DetachPeer(++peer), "Could not begin a recovery");
    WaitOpen();
  }

  // The pipeline's running time, which is what the transport holds a packet until.
  GstClockTime Now() const {
    GstClock* clock = gst_element_get_clock(pipeline);
    Check(clock != nullptr, "The fixture's pipeline has no clock");
    const GstClockTime now = gst_clock_get_time(clock);
    gst_object_unref(clock);
    return now - gst_element_get_base_time(pipeline);
  }
  // The route's next frame at a time of the caller's choosing, later than the last one's.
  GstClockTime FeedAt(GstClockTime at) {
    Check(at > time, "A frame was fed at or before the one before it");
    time = at - GST_SECOND / 30;
    return Feed();
  }
  // When the gate last handed a packet to the endpoint.
  Clock::time_point HandedOver() const {
    return hm::preview::rtp_gate_handed_over(gate);
  }

  // A connected peer, as a page's is: GStreamer's webrtcbin on the other side of
  // a loopback takes the target's offer, and the gate opens when the two have
  // connected.
  void Connect() {
    receiver = gst_element_factory_make("webrtcbin", nullptr);
    Check(receiver != nullptr, "No webrtcbin for the other side of the loopback");
    g_object_set(receiver, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, nullptr);
    gst_bin_add(GST_BIN(pipeline), receiver);
    g_signal_connect(
        receiver,
        "pad-added",
        G_CALLBACK(+[](GstElement*, GstPad* pad, gpointer parent) {
          GstElement* sink = gst_element_factory_make("fakesink", nullptr);
          g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
          gst_bin_add(GST_BIN(parent), sink);
          GstPad* input = gst_element_get_static_pad(sink, "sink");
          gst_pad_link(pad, input);
          gst_object_unref(input);
          gst_element_sync_state_with_parent(sink);
        }),
        pipeline);
    Check(gst_element_sync_state_with_parent(receiver), "Could not start the other side of the loopback");
    sender = target->ReplacePeer(++peer);
    Check(sender != nullptr, "Could not give the target a peer to connect");
    const auto candidate = +[](GstElement*, guint index, gchar* text, gpointer other) {
      g_signal_emit_by_name(other, "add-ice-candidate", index, text);
    };
    g_signal_connect(sender, "on-ice-candidate", G_CALLBACK(candidate), receiver);
    g_signal_connect(receiver, "on-ice-candidate", G_CALLBACK(candidate), sender);
    auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!hstream::webrtc_endpoint_prepare_offer(endpoint)) {
      Check(Clock::now() < deadline, "The endpoint's track did not get its caps for an offer");
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto describe = [](GstElement* peer, const char* action, const char* field) {
      GstPromise* promise = gst_promise_new();
      g_signal_emit_by_name(peer, action, nullptr, promise);
      Check(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED, "A description was not made");
      GstWebRTCSessionDescription* description = nullptr;
      Check(
          gst_structure_get(
              gst_promise_get_reply(promise), field, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &description, nullptr) &&
              description,
          "A description was refused");
      gst_promise_unref(promise);
      return description;
    };
    const auto apply = [](GstElement* peer, const char* action, GstWebRTCSessionDescription* description) {
      GstPromise* promise = gst_promise_new();
      g_signal_emit_by_name(peer, action, description, promise);
      Check(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED, "A description was not taken");
      const GstStructure* reply = gst_promise_get_reply(promise);
      Check(!reply || !gst_structure_has_field(reply, "error"), "A description was not accepted");
      gst_promise_unref(promise);
    };
    GstWebRTCSessionDescription* offer = describe(sender, "create-offer", "offer");
    apply(receiver, "set-remote-description", offer);
    Check(hstream::webrtc_endpoint_set_local_description(endpoint, offer), "The endpoint did not take its own offer");
    GstWebRTCSessionDescription* answer = describe(receiver, "create-answer", "answer");
    apply(sender, "set-remote-description", answer);
    apply(receiver, "set-local-description", answer);
    gst_webrtc_session_description_free(offer);
    gst_webrtc_session_description_free(answer);
    deadline = Clock::now() + std::chrono::seconds(20);
    while (!hstream::webrtc_endpoint_connected(endpoint) || !hm::preview::rtp_gate_is_ready(gate, peer)) {
      Check(Clock::now() < deadline, "The loopback peer did not connect, or the gate did not open for it");
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  std::vector<Sent> TakeSent() {
    std::lock_guard<std::mutex> lock(mutex);
    return std::exchange(sent, {});
  }
  // The frames the page is told were packetized, by their time. The page finds
  // a frame's picture by the RTP timestamp its event names, so that has to be
  // the timestamp of the access unit that was sent for the frame: the one made
  // of the time reported here, whichever submission that was.
  std::vector<GstClockTime> TakePacketized() {
    std::vector<GstClockTime> result;
    for (const auto& event : target->TakeEvents())
      if (event.kind == hm::preview::TransportEvent::Kind::kPacketized) {
        Check(
            event.rtp_timestamp ==
                static_cast<std::uint32_t>(gst_util_uint64_scale(event.frame.presentation_pts, 90000, GST_SECOND)),
            "A frame was reported under an RTP timestamp that is not its access unit's");
        result.push_back(event.frame.presentation_pts);
      }
    return result;
  }
  std::vector<Submission> TakeSubmitted() {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    return std::exchange(encoder.submitted, {});
  }
};

std::string shape(const std::vector<Submission>& submissions) {
  std::string result;
  for (const auto& submission : submissions)
    result += submission.keyframe ? 'I' : 'd';
  return result;
}
// The times of the access units that were sent whole, each under the RTP timestamp of its own time.
std::vector<GstClockTime> times(const std::vector<Sent>& packets) {
  std::vector<GstClockTime> result;
  for (const auto& packet : packets) {
    Check(
        packet.rtp_timestamp == static_cast<std::uint32_t>(gst_util_uint64_scale(packet.pts, 90000, GST_SECOND)),
        "A packet left under another access unit's RTP timestamp");
    if (packet.marker)
      result.push_back(packet.pts);
  }
  return result;
}
using Times = std::vector<GstClockTime>;
const auto lead = hm::preview::kCarrierLead;

// The stream's first frame, which every case begins with. An encoder's first
// submission is a keyframe whatever it was asked, so the carrier is the frame,
// and nothing is asked of the encoder for it: a request made with that
// submission would be taken behind its IDR and key the second frame as well.
void first_frame(Fixture& fixture, const std::string& name) {
  const auto first = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "I",
      name + ": the stream's first frame was submitted again behind the carrier that was its keyframe");
  Check(
      times(fixture.TakeSent()) == Times{first - lead} && fixture.TakePacketized() == Times{first - lead},
      name + ": the stream's first frame was not sent and reported once, as its carrier");
  const auto counters = fixture.target->counters();
  Check(
      counters.admitted == 1 && counters.encoded == 1 && counters.packetized == 1 && counters.rejected_encoded == 0 &&
          counters.keyframe_misses == 0 && counters.keyframe_requests == 1 && counters.carriers == 1 &&
          counters.carrier_frames == 1 && counters.carriers_unlisted == 0,
      name + ": the stream's first frame was not counted as one frame");
  std::lock_guard<std::mutex> lock(encoder.mutex);
  Check(
      encoder.asked == 0 && !encoder.requested && !encoder.armed,
      name + ": the stream's first frame set the encoder's property: an opened encoder keys its first submission " +
          "whatever it is asked, and a request made with it keys the frame after it too");
}

// A recovery while frames flow, with an encoder that takes a request once
// `answer_after` access units have left since it: what is submitted, what is
// sent, what the page is told and what is counted.
void recovery(unsigned answer_after, const std::string& name) {
  Fixture fixture(4, 1, answer_after);
  first_frame(fixture, name);
  // Frames that need nothing are submitted once and ask for nothing.
  const auto second = fixture.Feed();
  const auto third = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dd", name + ": a frame that needed no keyframe was submitted twice or keyed");
  Check(
      times(fixture.TakeSent()) == (Times{second, third}) && fixture.TakePacketized() == (Times{second, third}),
      name + ": ordinary frames were not sent as they came");
  Check(fixture.target->counters().keyframe_requests == 1, name + ": a frame asked for a keyframe that nothing needed");

  // The recovery: the next frame is the one that is sent, as whichever of its two submissions the encoder keys.
  fixture.Recover();
  fixture.TakePacketized();
  const auto before = fixture.target->counters();
  const auto frame = fixture.Feed();
  fixture.Settle();
  const auto submitted = shape(fixture.TakeSubmitted());
  const auto sent = times(fixture.TakeSent());
  const auto reported = fixture.TakePacketized();
  auto counters = fixture.target->counters();
  Check(counters.keyframe_requests == 2, name + ": the recovery did not ask the encoder once");
  Check(
      counters.admitted == before.admitted + 1,
      name + ": the frame's submissions were admitted as more than one frame");
  Check(counters.carriers_unlisted == 0, name + ": a carrier was sent beside its frame");
  // By the submission that is keyed: the carrier, the frame, neither.
  const std::string expected[] = {"I", "dI", "dd"};
  const unsigned row = std::min(answer_after, 2u);
  const auto at_frame = [](unsigned keyed, GstClockTime time) {
    return keyed == 0 ? Times{time - lead} : keyed == 1 ? Times{time} : Times{};
  };
  Check(
      submitted == expected[row],
      name + ": the frame was submitted as " + submitted + ", not " + expected[row] +
          ": the carrier first, then the frame once the encoder has taken the request, and not behind a keyed carrier");
  Check(
      sent == at_frame(row, frame),
      name + ": the frame that needed the keyframe is not what was sent, once, as the keyed submission");
  Check(reported == at_frame(row, frame), name + ": the page was not told of the one frame that was sent");
  Check(
      counters.carriers == before.carriers + 1 && counters.carrier_frames == before.carrier_frames + (row == 0 ? 1 : 0),
      name + ": the frame's carrier was not counted");
  Check(
      counters.encoded == before.encoded + (row < 2 ? 1 : 0) &&
          counters.rejected_encoded == before.rejected_encoded + (row < 2 ? 0 : 1) &&
          counters.keyframe_misses == before.keyframe_misses + (row < 2 ? 0 : 1),
      name + ": a dropped carrier was counted as a lost frame, or the frame a request cost was not counted as that");

  // One request a recovery: the next frame does not ask, whatever it still needs.
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(fixture.target->counters().keyframe_requests == 2, name + ": the frame after a request asked again");
  if (answer_after == 2) {
    Check(
        shape(fixture.TakeSubmitted()) == "I" && times(fixture.TakeSent()) == Times{next},
        name + ": a keyframe one frame late was not taken as that frame");
  } else if (answer_after == kNever) {
    Check(
        shape(fixture.TakeSubmitted()) == "d" && fixture.TakeSent().empty(),
        name + ": a delta was sent without its keyframe");
    // The second frame that still needs it asks again, with a carrier of its own.
    {
      std::lock_guard<std::mutex> lock(encoder.mutex);
      encoder.requested = encoder.taken = false;
      encoder.answer_after = 1;
    }
    const auto again = fixture.Feed();
    fixture.Settle();
    counters = fixture.target->counters();
    Check(counters.keyframe_requests == 3, name + ": a request that was never answered was not made again");
    Check(
        shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{again},
        name + ": the repeated request did not recover the stream at its own frame");
  } else {
    Check(
        shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next},
        name + ": the frame after the recovery was not an ordinary frame");
  }
  const auto last = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{last},
      name + ": the stream did not go on after its recovery");
  const auto asked = fixture.target->counters().keyframe_requests;
  Check(asked == (answer_after == kNever ? 3u : 2u), name + ": a recovered stream asked for another keyframe");
  if (answer_after > 1)
    return;

  // Two recoveries one behind the other, as a peer that is replaced twice
  // makes them: the keyframe asked for the first does not answer the second,
  // so the second's frame asks at once and is the frame that is sent.
  fixture.Recover();
  fixture.Feed();
  fixture.Settle();
  fixture.Recover();
  fixture.TakeSent();
  const auto behind = fixture.Feed();
  fixture.Settle();
  Check(
      fixture.target->counters().keyframe_requests == asked + 2,
      name + ": the frame of a second recovery did not ask for a keyframe of its own");
  Check(times(fixture.TakeSent()) == at_frame(row, behind), name + ": the frame of a second recovery was not sent");
}

// A request is found taken by reading the property back, so an encoder whose
// force-idr can only be written is refused when the target is built, as one
// without the property is.
void unreadable_request() {
  Check(
      gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_write_only_encoder_get_type()),
      "Could not register the write-only encoder");
  std::string failure;
  const auto target = hm::preview::WebPreviewTarget::Create(
      configuration(4, 1), [](GstBuffer*, const hm::preview::OwnedSurfaceView&) { return true; }, &failure);
  Check(
      !target && failure.find("read back") != std::string::npos,
      "A target was built on an encoder whose IDR request cannot be read back: " + failure);
  Check(
      gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_encoder_get_type()),
      "Could not register the encoder's stand-in again");
}

// A peer that has not connected: the first frame is held for the gate once, a
// stop ends the hold, and the first frame after the gate opens is the one sent.
void closed_gate() {
  // Four seconds a frame: a wait that runs out is told from one that is ended.
  Fixture fixture(1, 4, 1);
  const auto interval = std::chrono::seconds(4);
  first_frame(fixture, "a closed gate");
  GstElement* peer = fixture.target->ReplacePeer(++fixture.peer);
  Check(peer != nullptr, "Could not give the target a peer");
  gst_object_unref(peer);
  const auto requests = fixture.target->counters().keyframe_requests;

  // Held for the interval, and then admitted without a request: nobody would get its keyframe.
  auto start = Clock::now();
  fixture.Feed();
  Check(Clock::now() - start >= interval, "A frame was not held for a peer that had not connected");
  // The next one is not held again.
  start = Clock::now();
  fixture.Feed();
  Check(Clock::now() - start < interval / 2, "A second frame was held for the same peer");
  fixture.Settle();
  Check(
      fixture.target->counters().keyframe_requests == requests && fixture.TakeSent().empty() &&
          shape(fixture.TakeSubmitted()) == "dd",
      "A frame behind a closed gate asked for a keyframe, was submitted twice or was sent");

  // The gate opens (here for the drain of a retired peer): the next frame is the one that is sent.
  fixture.Recover();
  const auto frame = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{frame} &&
          fixture.target->counters().keyframe_requests == requests + 1,
      "The first frame after the gate opened was not sent as the keyframe");

  // Stop during the hold: the target is stopped while a frame waits for a second peer.
  peer = fixture.target->ReplacePeer(++fixture.peer);
  Check(peer != nullptr, "Could not give the target a second peer");
  gst_object_unref(peer);
  start = Clock::now();
  auto feeding = std::async(std::launch::async, [&] { fixture.Feed(); });
  Check(
      feeding.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout,
      "A frame for a second peer that had not connected was not held");
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE,
      "Could not stop the target while a frame was held");
  feeding.get();
  Check(Clock::now() - start < interval / 2, "A stop waited for a held frame's interval");
}

// An encoder that does not take its request: the frame waits behind its
// carrier for its interval at most, and a stop does not wait for that.
void unanswered_request() {
  Fixture fixture(1, 4, kNever);
  const auto interval = std::chrono::seconds(4);
  first_frame(fixture, "an unanswered request");
  fixture.Recover();
  auto start = Clock::now();
  fixture.Feed();
  Check(Clock::now() - start >= interval, "A frame did not wait for the encoder to take its request");
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dd" && fixture.TakeSent().empty(),
      "A frame whose request was not taken was not submitted behind its carrier after its interval, or was sent");
  // The next frame does not ask, and does not wait.
  start = Clock::now();
  fixture.Feed();
  Check(Clock::now() - start < interval / 2, "A frame that asked for nothing waited for the encoder");
  // The one after asks again, and the target is stopped while it waits.
  start = Clock::now();
  auto feeding = std::async(std::launch::async, [&] { fixture.Feed(); });
  Check(
      feeding.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout,
      "The frame of a repeated request did not wait for the encoder");
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE,
      "Could not stop the target while a frame waited for the encoder");
  feeding.get();
  Check(Clock::now() - start < interval / 2, "A stop waited for an encoder that did not take its request");
}

// A receiver's picture-loss report: the event a peer's session makes of a PLI,
// given at the endpoint as selected_preview_stream_gpu_test gives it, so that
// it goes up through the drain that stands for a peer.
void report_picture_loss(Fixture& fixture) {
  gst_element_send_event(
      fixture.endpoint,
      gst_event_new_custom(
          GST_EVENT_CUSTOM_UPSTREAM,
          gst_structure_new(
              "GstForceKeyUnit", "ssrc", G_TYPE_UINT, 1u, "all-headers", G_TYPE_BOOLEAN, FALSE, nullptr)));
}
unsigned asked_of_encoder() {
  std::lock_guard<std::mutex> lock(encoder.mutex);
  return encoder.asked;
}
// Keep the encoder's next access unit inside it, or let it out.
void hold_output(bool hold) {
  {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    encoder.hold = hold;
  }
  encoder.changed.notify_all();
}
void wait_held() {
  std::unique_lock<std::mutex> lock(encoder.mutex);
  Check(
      encoder.changed.wait_for(
          lock, std::chrono::seconds(10), [] { return encoder.emitting && encoder.queue.empty(); }),
      "The encoder's stand-in did not hold an access unit");
}
// The stream's first frame and one ordinary frame behind it, taken out of the fixture's records.
void begin(Fixture& fixture, const std::string& name) {
  first_frame(fixture, name);
  fixture.Feed();
  fixture.Settle();
  fixture.TakeSubmitted();
  fixture.TakeSent();
  fixture.TakePacketized();
}
// What a recovery's frame must be when a request left in the encoder keys its
// carrier: that carrier, sent once, with nothing asked again, and an ordinary
// frame after it. Asked again, the encoder takes the second request behind the
// IDR the first one made, and keys the frame after it too: two IDRs in a row
// for one new peer.
void served_by_left_over_request(Fixture& fixture, const std::string& name, unsigned asked) {
  const auto before = fixture.target->counters();
  const auto frame = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "I" && times(fixture.TakeSent()) == Times{frame - lead},
      name + ": the new peer's first frame was not sent once, as the carrier that the request left over had keyed");
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next},
      name + ": the frame after the keyed carrier was keyed too: a request was made again while the one left over " +
          "had not been answered, and the encoder took it behind that IDR");
  const auto counters = fixture.target->counters();
  Check(asked_of_encoder() == asked, name + ": the encoder's property was set while a request was outstanding");
  Check(
      counters.keyframe_requests == before.keyframe_requests + 1 && counters.carriers == before.carriers + 1 &&
          counters.carrier_frames == before.carrier_frames + 1 && counters.keyframe_misses == before.keyframe_misses,
      name + ": the recovery that an outstanding request served was not counted as asked, carried and sent");
}

// What an encoder owes when it is opened, held where the first frame is not the
// whole case. A peer replaced before the stream's first frame asks for nothing
// more: the frame is served by the IDR the opening owes.
void start_behind_peer_change() {
  const std::string name = "a peer replaced before the stream's first frame";
  Fixture fixture(4, 1, 1);
  fixture.Recover();
  first_frame(fixture, name);
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next},
      name + ": the frame after the stream's first was keyed");
}

// Stop the target as a seek does between two starts, reset it
// (WebPreviewTarget::ResetMediaEpoch) and start it again.
void reset_and_start(Fixture& fixture, const std::string& name) {
  Check(
      fixture.target->Select(nullptr, ++fixture.operation) &&
          gst_element_set_state(fixture.pipeline, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE &&
          fixture.target->ResetMediaEpoch(),
      name + ": could not stop the target and reset it");
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
          fixture.target->Select(fixture.route, ++fixture.operation),
      name + ": could not start the target again");
  fixture.WaitOpen();
  // The route's stream begins again.
  fixture.started = false;
}
// The first frame of a reopened encoder is its keyed carrier with nothing set,
// and the frame after it a delta.
void first_frames_after_reset(Fixture& fixture, const std::string& name) {
  const unsigned asked = asked_of_encoder();
  const auto before = fixture.target->counters();
  const auto frame = fixture.Feed();
  fixture.Settle();
  const auto counters = fixture.target->counters();
  Check(
      shape(fixture.TakeSubmitted()) == "I" && times(fixture.TakeSent()) == Times{frame - lead} &&
          asked_of_encoder() == asked,
      name + ": the first frame of a reopened encoder was not its keyed carrier, sent once, with nothing set");
  Check(
      counters.keyframe_requests == before.keyframe_requests + 1 && counters.carriers == before.carriers + 1 &&
          counters.carrier_frames == before.carrier_frames + 1,
      name + ": the first frame of a reopened encoder was not counted as asked and carried");
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next},
      name + ": the frame after a reopened encoder's first was keyed: a property set with the first submission, or " +
          "a request that outlived the reset, was taken behind its IDR");
}

// The same after the encoder was closed and opened again, as a seek does.
void start_after_reset() {
  const std::string name = "a start after the encoder was opened again";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  reset_and_start(fixture, name);
  first_frames_after_reset(fixture, name);
}

// And with a request pending at the reset: a receiver's report made while
// nothing was encoded, which the encoder has not taken. The hardware encoder's
// property outlives its closing, and the request would be taken behind the
// first access unit of the next start. The reset withdraws it.
void start_after_reset_with_request() {
  const std::string name = "a start after a reset with a request pending";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  const auto requests = fixture.target->counters().keyframe_requests;
  report_picture_loss(fixture);
  Check(
      fixture.target->counters().keyframe_requests == requests + 1,
      name + ": the report with the encoder at rest was not counted as one request");
  {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    Check(
        encoder.requested && !encoder.taken,
        name + ": the report did not leave the encoder a request it has not taken");
  }
  reset_and_start(fixture, name);
  first_frames_after_reset(fixture, name);
}

// The premise failing: an encoder whose first submission comes back as a
// delta. The first frame asked for nothing and is lost, without waiting for a
// request nobody made; the claim of the opening ends with that access unit,
// and the second frame sets the property and is the keyframe that is sent.
void start_without_keyframe() {
  const std::string name = "an encoder whose first submission is a delta";
  // One frame a second: a frame that waited out its interval would wait a second.
  Fixture fixture(1, 1, 1);
  {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    encoder.first = false;
  }
  const auto began = Clock::now();
  fixture.Feed();
  const auto waited = Clock::now() - began;
  fixture.Settle();
  const auto counters = fixture.target->counters();
  Check(
      shape(fixture.TakeSubmitted()) == "dd" && fixture.TakeSent().empty() && asked_of_encoder() == 0 &&
          counters.keyframe_requests == 1 && counters.keyframe_misses == 1,
      name + ": the first frame was not one lost frame that had asked and set nothing");
  Check(
      waited < std::chrono::milliseconds(500),
      name + ": the first frame waited out its interval for a request nobody had made");
  const auto second = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{second} && asked_of_encoder() == 1,
      name + ": the second frame did not set the property and recover the stream");
}

// The burst a stream starts with, behind an encoder that is slow with its
// first access unit: the output is held while four frames are fed. The first
// goes in behind its carrier when its wait has run out, and the three behind
// it are submitted as they come. None of them sets the property, and neither
// does a receiver's report: the opening owes that first unit an IDR and has no
// request to lose. Let out, the stream is the keyed carrier, sent ahead of its
// frame, and four deltas, all sent, and the frame after them is a delta too.
// Counted like any other frames, the third of the burst set the property, and
// the encoder keyed the frame after the burst.
void start_in_a_burst() {
  const std::string name = "a burst behind an opened encoder's first submission";
  Fixture fixture(4, 1, 1);
  hold_output(true);
  Times fed;
  for (int frame = 0; frame < 4; ++frame)
    fed.push_back(fixture.Feed());
  report_picture_loss(fixture);
  {
    std::lock_guard<std::mutex> lock(encoder.mutex);
    Check(
        encoder.submitted.size() == 5,
        name + ": the frames admitted before the encoder's first access unit was back were not all submitted, the " +
            "first of them behind its carrier");
    Check(
        encoder.asked == 0 && !encoder.requested,
        name + ": a frame admitted before the encoder's first access unit was back, or a report, set the property");
  }
  Check(
      fixture.target->counters().keyframe_requests == 1,
      name + ": a frame that waited for the encoder's first access unit, or a report, was counted as a request");
  hold_output(false);
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "Idddd" &&
          times(fixture.TakeSent()) == Times{fed[0] - lead, fed[0], fed[1], fed[2], fed[3]},
      name + ": the burst was not the opening's one IDR and the deltas behind it, all sent");
  const auto counters = fixture.target->counters();
  Check(
      counters.keyframe_requests == 1 && counters.keyframe_misses == 0 && counters.rejected_encoded == 0 &&
          counters.carriers == 1 && counters.carrier_frames == 0 && counters.carriers_unlisted == 1,
      name + ": the burst was not counted as one request, one carrier sent ahead of its frame and nothing lost");
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next} && asked_of_encoder() == 0,
      name + ": the frame after the burst was keyed, or the property was set for it");
}

// The first way a request is left in the encoder: a newer peer overtakes a
// frame that has asked. Its carrier and the frame come back as nobody's, and
// the encoder takes the request all the same when the carrier's access unit
// leaves.
void request_overtaken() {
  const std::string name = "a request that a newer peer overtook";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  fixture.Recover();
  // The frame of this recovery asks and is carried, and the next peer replaces
  // this one while the carrier's access unit is still in the encoder.
  hold_output(true);
  auto feeding = std::async(std::launch::async, [&] { fixture.Feed(); });
  wait_held();
  const unsigned asked = asked_of_encoder();
  fixture.Recover();
  feeding.get();
  hold_output(false);
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()).find('I') == std::string::npos && fixture.TakeSent().empty(),
      name + ": an overtaken frame or its carrier was keyed or sent");
  fixture.TakePacketized();
  served_by_left_over_request(fixture, name, asked);
}

// The second way: a receiver's report while an access unit is still on its way
// out of the encoder, as three seconds into a Pause of a sender that still has
// a push under way. The report's request is taken when that unit has left.
void report_while_a_unit_leaves() {
  const std::string name = "a picture-loss report while an access unit was leaving";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  hold_output(true);
  fixture.Feed();
  wait_held();
  const unsigned asked = asked_of_encoder();
  const auto requests = fixture.target->counters().keyframe_requests;
  report_picture_loss(fixture);
  Check(
      asked_of_encoder() == asked + 1 && fixture.target->counters().keyframe_requests == requests + 1,
      name + ": the report did not make and count one request");
  hold_output(false);
  fixture.Settle();
  fixture.TakeSubmitted();
  fixture.TakeSent();
  fixture.TakePacketized();
  // The page's new peer at the Resume.
  fixture.Recover();
  served_by_left_over_request(fixture, name, asked + 1);
}

// A recovery served by a request that is already spent. The request was taken
// and the frame it keys is still in the encoder when a newer peer clears the
// ledger and its first frame is admitted: that frame finds the request
// outstanding and sets nothing, the keyframe comes back as nobody's, and the
// carrier and the frame behind it are deltas. That frame is lost. The next one
// asks again at once: the request is neither outstanding nor answered for this
// recovery, so there is nothing to wait a frame for.
void request_spent() {
  const std::string name = "a request that was spent before the recovery it served";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  // A report's request, taken behind an ordinary frame; the frame it keys is held in the encoder.
  report_picture_loss(fixture);
  fixture.Feed();
  fixture.Settle();
  hold_output(true);
  fixture.Feed();
  wait_held();
  Check(
      shape(fixture.TakeSubmitted()) == "dI", name + ": the report's request did not key the frame after the next one");
  fixture.TakeSent();
  fixture.TakePacketized();
  fixture.Recover();
  const unsigned asked = asked_of_encoder();
  const auto before = fixture.target->counters();
  auto feeding = std::async(std::launch::async, [&] { fixture.Feed(); });
  // The new peer's frame has asked and its carrier is in, behind the held keyframe.
  const auto deadline = Clock::now() + std::chrono::seconds(10);
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(encoder.mutex);
      if (!encoder.submitted.empty() || Clock::now() >= deadline)
        break;
    }
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  hold_output(false);
  feeding.get();
  fixture.Settle();
  auto counters = fixture.target->counters();
  Check(
      shape(fixture.TakeSubmitted()) == "dd" && fixture.TakeSent().empty() && asked_of_encoder() == asked &&
          counters.keyframe_requests == before.keyframe_requests + 1 &&
          counters.keyframe_misses == before.keyframe_misses + 1,
      name + ": the frame that a spent request served was not one lost frame that had asked");
  const auto frame = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{frame} &&
          asked_of_encoder() == asked + 1,
      name + ": the frame after it waited a frame before it asked again");
}

// The report as a Pause brings it, and the control for the two above, which
// holds with the rule and without it. The owner has bracketed the pause, the
// pipeline and then the endpoint are paused, and nothing is on its way out of
// the encoder. The report is answered as at any time. The encoder keeps a
// request until an access unit leaves it, which is the carrier of the frame
// the page's new peer begins with, so the frame behind that carrier is the one
// IDR: the Resume is as without a report.
void report_in_a_pause() {
  const std::string name = "a picture-loss report in a Pause";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  fixture.target->BeginPause();
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE,
      name + ": the pipeline did not pause");
  fixture.target->FinishPause(true);
  const unsigned asked = asked_of_encoder();
  const auto requests = fixture.target->counters().keyframe_requests;
  report_picture_loss(fixture);
  Check(
      asked_of_encoder() == asked + 1 && fixture.target->counters().keyframe_requests == requests + 1,
      name + ": the report did not make and count one request while the target was paused");
  // The Resume: the page's new peer, and the pipeline plays again.
  Check(fixture.target->DetachPeer(++fixture.peer), name + ": could not give the target the Resume's peer");
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE,
      name + ": the pipeline did not play again");
  fixture.WaitOpen();
  const auto frame = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{frame},
      name + ": the frame behind the carrier that took the report's request was not the one keyframe sent");
  const auto next = fixture.Feed();
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && times(fixture.TakeSent()) == Times{next},
      name + ": the frame after the Resume's was not an ordinary frame");
}

// The reports of 300 ms make one request, counted from the report that was
// answered: reports can come together or be repeated. A later report is
// answered again, unless the request before it is still outstanding:
// then that request's IDR is its answer. Each check is conditioned on times
// taken around the case's own reports, with the clock the target reads, so a
// slow thread repeats the attempt.
void report_interval() {
  const std::string name = "the picture-loss reports of 300 ms";
  Fixture fixture(4, 1, 1);
  begin(fixture, name);
  const gint64 interval = 300 * G_TIME_SPAN_MILLISECOND;
  // Two frames, each with its access unit out before the next: what is taken behind the first keys the second.
  const auto two_frames = [&] {
    fixture.Feed();
    fixture.Settle();
    fixture.Feed();
    fixture.Settle();
    fixture.TakeSent();
    fixture.TakePacketized();
    return shape(fixture.TakeSubmitted());
  };
  // Another upstream event of an application is no report: a retransmission
  // request has this type too, and the peer answers those before the gate.
  {
    const unsigned asked = asked_of_encoder();
    const auto requests = fixture.target->counters().keyframe_requests;
    gst_element_send_event(
        fixture.endpoint,
        gst_event_new_custom(
            GST_EVENT_CUSTOM_UPSTREAM,
            gst_structure_new("GstRTPRetransmissionRequest", "seqnum", G_TYPE_UINT, 1u, nullptr)));
    Check(
        asked_of_encoder() == asked && fixture.target->counters().keyframe_requests == requests,
        name + ": an upstream event that is no force-key-unit event asked the encoder");
  }
  bool held = false;
  for (int attempt = 0; attempt < 8 && !held; ++attempt) {
    // An attempt this thread was too slow in may have had a report answered.
    if (attempt) {
      two_frames();
      g_usleep(interval);
    }
    const unsigned asked = asked_of_encoder();
    const auto requests = fixture.target->counters().keyframe_requests;
    const auto made = [&](unsigned count) {
      return asked_of_encoder() == asked + count && fixture.target->counters().keyframe_requests == requests + count;
    };
    const gint64 before = g_get_monotonic_time();
    report_picture_loss(fixture);
    // Not earlier than the answer.
    const gint64 answered = g_get_monotonic_time();
    Check(made(1), name + ": a report did not set the encoder's property once and count one request");
    // Its IDR is the frame after the next, and comes back: nothing is outstanding from here.
    Check(two_frames() == "dI", name + ": the report's request did not key the frame after the next one");
    // Two more inside the interval, at once and 270 ms on.
    report_picture_loss(fixture);
    while (g_get_monotonic_time() < before + 9 * interval / 10)
      g_usleep(G_TIME_SPAN_MILLISECOND);
    report_picture_loss(fixture);
    if (g_get_monotonic_time() - before >= interval)
      continue;
    Check(made(1), name + ": a report within 300 ms of an answered one made a request of its own");
    // The interval is counted from the answered report: the two that were not
    // answered do not put the next answer off.
    while (g_get_monotonic_time() < answered + interval)
      g_usleep(G_TIME_SPAN_MILLISECOND);
    report_picture_loss(fixture);
    Check(made(2), name + ": a report 300 ms after the last answered one made no request");
    // Nothing has left the encoder since, so that request is outstanding: a
    // report after another interval is answered by it.
    g_usleep(interval + interval / 10);
    report_picture_loss(fixture);
    Check(made(2), name + ": a report made a request while the one before it had not been answered by an IDR");
    held = true;
  }
  Check(held, name + ": this thread could not send three reports within 300 ms in eight attempts");
  Check(two_frames() == "dI", name + ": the outstanding request did not key the frame after the next one");
}

// A report between an admission's request and its frame. The admission finds
// its request taken by reading the property back, and the IDR of its recovery
// is on its way: the report finds that request outstanding and sets nothing.
// Set again in that moment, the property would read as pending and hold the
// frame behind its carrier for its whole interval.
//
// The report comes from another thread: the thread that feeds the frame is the
// one that waits. The encoder here takes the request when the case says so,
// with the admission's reading held back meanwhile, so that the report lands
// exactly between the encoder taking the request and the admission reading
// that it has.
void report_behind_carrier() {
  const std::string name = "a picture-loss report behind a carrier";
  // One frame a second: a frame that waited for a request it had not made
  // would wait a second, and one that did not goes in within milliseconds.
  Fixture fixture(1, 1, kNever);
  begin(fixture, name);
  fixture.Recover();
  const auto before = fixture.target->counters();
  const unsigned asked = asked_of_encoder();
  bool reported = false;
  std::thread reporter([&] {
    // The carrier is in and its access unit has left the encoder: the frame is held.
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    for (;;) {
      const bool carried = fixture.target->counters().carriers != before.carriers;
      {
        std::lock_guard<std::mutex> lock(encoder.mutex);
        if ((carried && !encoder.submitted.empty() && encoder.queue.empty() && !encoder.emitting) ||
            Clock::now() >= deadline)
          break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    std::lock_guard<std::mutex> reading(encoder.reading);
    {
      // The encoder takes the recovery's request: the property reads false from here.
      std::lock_guard<std::mutex> lock(encoder.mutex);
      encoder.taken = encoder.requested;
    }
    report_picture_loss(fixture);
    reported = true;
  });
  const auto began = Clock::now();
  const auto frame = fixture.Feed();
  const auto waited = Clock::now() - began;
  reporter.join();
  fixture.Settle();
  auto counters = fixture.target->counters();
  Check(reported && counters.carriers == before.carriers + 1, name + ": no report landed behind a carrier");
  Check(
      waited < std::chrono::milliseconds(500),
      name + ": the frame waited out its interval for a request the report made behind the admission's back");
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && times(fixture.TakeSent()) == Times{frame},
      name + ": the frame behind its carrier was not the one keyframe that was sent");
  Check(
      asked_of_encoder() == asked + 1 && counters.keyframe_requests == before.keyframe_requests + 1,
      name + ": the report made or counted a request while the recovery's IDR was on its way");
  // That IDR answered the report: one more within its 300 ms asks for nothing.
  report_picture_loss(fixture);
  Check(
      asked_of_encoder() == asked + 1 && fixture.target->counters().keyframe_requests == before.keyframe_requests + 1,
      name + ": a report within 300 ms of one that an IDR on its way had answered asked again");
  // Later, with the IDR back, a report is answered with a request of its own.
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  report_picture_loss(fixture);
  Check(
      asked_of_encoder() == asked + 2 && fixture.target->counters().keyframe_requests == before.keyframe_requests + 2,
      name + ": a report after the recovery's IDR was not answered with a request");
}

// A pause the owner brackets leaves the endpoint playing until the owner finishes it.
void bracketed_pause() {
  Fixture fixture(4, 1, 1);
  first_frame(fixture, "a bracketed pause");
  const auto state = [&](GstElement* element) {
    GstState current = GST_STATE_NULL;
    gst_element_get_state(element, &current, nullptr, 0);
    return current;
  };
  Check(state(fixture.endpoint) == GST_STATE_PLAYING, "The endpoint was not playing with its pipeline");
  fixture.target->BeginPause();
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          state(fixture.pipeline) == GST_STATE_PAUSED && state(fixture.target->bin()) == GST_STATE_PAUSED,
      "The pipeline did not pause around its endpoint");
  Check(
      state(fixture.endpoint) == GST_STATE_PLAYING,
      "The endpoint paused with its pipeline: what its transport holds would stay there");
  // No peer is connected here, so there is nothing to wait for and nobody to keep the acknowledgment from.
  const auto start = Clock::now();
  fixture.target->FinishPause(true);
  Check(Clock::now() - start < std::chrono::milliseconds(200), "A pause without a connected peer waited");
  Check(
      state(fixture.endpoint) == GST_STATE_PAUSED && !gst_element_is_locked_state(fixture.endpoint),
      "The endpoint did not follow its pipeline to PAUSED once the pause was finished");
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
          state(fixture.endpoint) == GST_STATE_PLAYING,
      "The endpoint did not play again with its pipeline");
  // A pause that did not happen: the endpoint is given back as it is.
  fixture.target->BeginPause();
  fixture.target->FinishPause(false);
  Check(
      state(fixture.endpoint) == GST_STATE_PLAYING && !gst_element_is_locked_state(fixture.endpoint),
      "A pause that did not happen left the endpoint out of its pipeline's state");
  const auto frame = fixture.Feed();
  fixture.Settle();
  Check(times(fixture.TakeSent()) == Times{frame}, "The stream did not go on after its pauses");
}

// A pause with a connected peer. The transport holds a frame's packet until
// the frame's time: the frame that is waiting there when the pipeline pauses
// is sent in the pause, the pause is finished its bound after it began and
// not when that frame has left, and a peer that was sent nothing lately makes
// it wait for nothing.
void connected_pause() {
  using hm::preview::kRtpGatePauseBound;
  const auto slack = std::chrono::milliseconds(2);
  Fixture fixture(4, 1, 1);
  first_frame(fixture, "a connected pause");
  fixture.Connect();
  const auto state = [](GstElement* element) {
    GstState current = GST_STATE_NULL;
    gst_element_get_state(element, &current, nullptr, 0);
    return current;
  };
  // Frames at the pipeline's own time from here on.
  while (fixture.Now() <= fixture.time + GST_SECOND / 30)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  // The new peer's first frame is due at once: it is sent as soon as it is the keyframe.
  auto before = Clock::now();
  fixture.FeedAt(fixture.Now());
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "dI" && fixture.HandedOver() >= before,
      "The connected peer was not sent its first frame as the keyframe");

  // A frame that is due in 400 ms: its packet waits in the peer's transport,
  // and the pipeline pauses 120 ms before it is due, which is inside the
  // pause's bound. A slow host has 300 ms to bring the packet there.
  auto packets = fixture.target->counters().packets;
  const auto fed = Clock::now();
  const auto due = fed + std::chrono::milliseconds(400);
  fixture.FeedAt(fixture.Now() + 400 * GST_MSECOND);
  for (const auto deadline = fed + std::chrono::milliseconds(300); fixture.target->counters().packets == packets;) {
    Check(Clock::now() < deadline, "The frame's first packet did not reach the transport before the pause");
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::this_thread::sleep_until(due - std::chrono::milliseconds(120));
  Check(fixture.HandedOver() < fed, "The transport sent a packet before its frame's time");
  fixture.target->BeginPause();
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          state(fixture.target->bin()) == GST_STATE_PAUSED && state(fixture.endpoint) == GST_STATE_PLAYING,
      "The pipeline did not pause around its connected endpoint");
  auto start = Clock::now();
  fixture.target->FinishPause(true);
  auto finish = Clock::now();
  auto sent = fixture.HandedOver();
  Check(
      sent >= due - std::chrono::milliseconds(20),
      "The frame that was waiting in the peer's transport when its pipeline paused was not sent in the pause: the next "
      "peer would never get it");
  Check(
      finish + slack >= std::min(start, sent) + kRtpGatePauseBound,
      "The pause was finished sooner than its bound after it began, with a packet sent in it: a page would freeze its "
      "picture before the receiver has shown that packet's frame");
  Check(
      finish <= start + kRtpGatePauseBound + std::chrono::milliseconds(100), "The pause was not finished at its bound");
  Check(
      state(fixture.endpoint) == GST_STATE_PAUSED && !gst_element_is_locked_state(fixture.endpoint),
      "The connected endpoint did not follow its pipeline to PAUSED once the pause was finished");
  fixture.Settle();
  Check(shape(fixture.TakeSubmitted()) == "d", "The frame in the transport was not an ordinary frame");

  // The same peer plays again and is sent the next frame: the pause lost and repeated nothing.
  GstState playing = GST_STATE_NULL;
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
          gst_element_get_state(fixture.endpoint, &playing, nullptr, 5 * GST_SECOND) != GST_STATE_CHANGE_FAILURE &&
          playing == GST_STATE_PLAYING,
      "The connected endpoint did not play again with its pipeline");
  before = Clock::now();
  const auto requests = fixture.target->counters().keyframe_requests;
  fixture.FeedAt(std::max(fixture.Now(), fixture.time + GST_SECOND / 30));
  fixture.Settle();
  Check(
      shape(fixture.TakeSubmitted()) == "d" && fixture.HandedOver() >= before &&
          fixture.target->counters().keyframe_requests == requests,
      "The stream did not go on to the same peer after the pause, or asked for a keyframe nothing needed");

  // Nothing sent lately: nothing to wait for.
  std::this_thread::sleep_until(fixture.HandedOver() + kRtpGatePauseBound + std::chrono::milliseconds(20));
  fixture.target->BeginPause();
  Check(
      gst_element_set_state(fixture.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE,
      "The pipeline did not pause a second time");
  start = Clock::now();
  fixture.target->FinishPause(true);
  Check(
      Clock::now() - start < kRtpGatePauseBound && state(fixture.endpoint) == GST_STATE_PAUSED,
      "A peer that was sent nothing lately made the pause wait");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A registration under a name the registry already has replaces that feature,
  // so the stand-ins are what the target gets on a host with the real elements too.
  Check(
      gst_element_register(nullptr, "nvvideoconvert", GST_RANK_NONE, stand_in_converter_get_type()) &&
          gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_encoder_get_type()) &&
          gst_element_register(nullptr, "h264parse", GST_RANK_NONE, stand_in_parser_get_type()) &&
          gst_element_register(nullptr, "rtph264pay", GST_RANK_NONE, stand_in_payloader_get_type()),
      "Could not register the stand-ins");
  unreadable_request();
  recovery(0, "an encoder that keys the submission it is asked with");
  recovery(1, "an encoder that takes the request when one access unit has left");
  recovery(2, "an encoder that takes the request when two access units have left");
  recovery(kNever, "an encoder that does not take the request");
  closed_gate();
  unanswered_request();
  start_behind_peer_change();
  start_after_reset();
  start_without_keyframe();
  start_in_a_burst();
  request_overtaken();
  report_while_a_unit_leaves();
  request_spent();
  report_in_a_pause();
  report_behind_carrier();
  report_interval();
  start_after_reset_with_request();
  bracketed_pause();
  connected_pause();
  std::cout << "PASS\n";
  return 0;
}
