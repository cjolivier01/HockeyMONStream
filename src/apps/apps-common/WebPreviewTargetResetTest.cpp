// The rule of WebPreviewTarget::ResetMediaEpoch, held without a GPU: a stopped
// target's reset closes its encoder's device and opens it again, and a device
// that does not open again fails the reset. A target with a route open, with
// signaling that was not retired or with a state change another thread has not
// finished is refused with its encoder left alone, and a reset starts the
// transport's clock again. The fault the rule answers is in NVIDIA's encoder
// library and needs the hardware: web_preview_target_restart_gpu_test runs it.
//
// The same target holds the bound on what a receiver's picture-loss reports
// ask of the encoder: one request for the reports of 300 ms, also while the
// target is paused and encodes nothing. That the request makes an IDR needs
// the hardware: selected_preview_stream_gpu_test runs it.
//
// Two stand-ins take the NVIDIA factory names the target asks for. They carry
// the properties the target sets and take what they are given without passing
// anything on. The encoder's stand-in records its own state changes and how
// often it was asked for an IDR; the converter's can be held in its opening.
// In the clock's case, what leaves the target's selected stream is handed to
// the encoder's stand-in, where the target admits frames by their identity:
// the surface between the two needs a GPU.
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

// What the encoder's stand-in saw of itself, and whether its next opening fails.
std::vector<std::pair<GstState, GstState>> changes;
bool fail_next_opening = false;

// The converter's stand-in waits in its opening while it is held there, and
// with it the state change of the target that opens it.
std::mutex hold;
std::condition_variable hold_changed;
bool hold_opening = false, opening_held = false, change_returned = false;

// How often the encoder's stand-in was asked for an IDR through its property.
std::atomic<unsigned> idr_asked{0};

void set_property(GObject*, guint, const GValue* value, GParamSpec* property) {
  if (!g_strcmp0(property->name, "force-idr") && g_value_get_boolean(value))
    ++idr_asked;
}
void get_property(GObject*, guint, GValue*, GParamSpec*) {}

GstFlowReturn take_frame(GstPad*, GstObject*, GstBuffer* frame) {
  gst_buffer_unref(frame);
  return GST_FLOW_OK;
}
gboolean take_event(GstPad*, GstObject*, GstEvent* event) {
  gst_event_unref(event);
  return TRUE;
}

void add_pads(GstElement* element) {
  GstPad* sink = gst_pad_new_from_static_template(&sink_template, "sink");
  gst_pad_set_chain_function(sink, take_frame);
  gst_pad_set_event_function(sink, take_event);
  gst_element_add_pad(element, sink);
  gst_element_add_pad(element, gst_pad_new_from_static_template(&source_template, "src"));
}

void install(GObjectClass* object, const char* const* unsigned_names, const char* const* boolean_names) {
  object->set_property = set_property;
  object->get_property = get_property;
  guint id = 0;
  for (; unsigned_names && *unsigned_names; ++unsigned_names)
    g_object_class_install_property(
        object, ++id, g_param_spec_uint(*unsigned_names, *unsigned_names, "", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
  for (; boolean_names && *boolean_names; ++boolean_names)
    g_object_class_install_property(
        object, ++id, g_param_spec_boolean(*boolean_names, *boolean_names, "", FALSE, G_PARAM_READWRITE));
  auto* element = GST_ELEMENT_CLASS(object);
  gst_element_class_add_static_pad_template(element, &sink_template);
  gst_element_class_add_static_pad_template(element, &source_template);
  gst_element_class_set_static_metadata(element, "stand-in", "Generic", "No data", "HStream");
}

struct StandInConverter {
  GstElement element;
};
struct StandInConverterClass {
  GstElementClass element;
};
G_DEFINE_TYPE(StandInConverter, stand_in_converter, GST_TYPE_ELEMENT)
GstStateChangeReturn converter_change_state(GstElement* element, GstStateChange transition) {
  if (transition == GST_STATE_CHANGE_NULL_TO_READY) {
    std::unique_lock<std::mutex> lock(hold);
    if (hold_opening) {
      opening_held = true;
      hold_changed.notify_all();
      hold_changed.wait(lock, [] { return !hold_opening; });
    }
  }
  return GST_ELEMENT_CLASS(stand_in_converter_parent_class)->change_state(element, transition);
}
void stand_in_converter_class_init(StandInConverterClass* klass) {
  static const char* const names[] = {"gpu-id", "nvbuf-memory-type", "compute-hw", "output-buffers", nullptr};
  install(G_OBJECT_CLASS(klass), names, nullptr);
  GST_ELEMENT_CLASS(klass)->change_state = converter_change_state;
}
void stand_in_converter_init(StandInConverter* self) {
  add_pads(GST_ELEMENT(self));
}

struct StandInEncoder {
  GstElement element;
};
struct StandInEncoderClass {
  GstElementClass element;
};
G_DEFINE_TYPE(StandInEncoder, stand_in_encoder, GST_TYPE_ELEMENT)
GstStateChangeReturn encoder_change_state(GstElement* element, GstStateChange transition) {
  if (transition == GST_STATE_CHANGE_NULL_TO_READY && fail_next_opening) {
    fail_next_opening = false;
    return GST_STATE_CHANGE_FAILURE;
  }
  const auto result = GST_ELEMENT_CLASS(stand_in_encoder_parent_class)->change_state(element, transition);
  if (result != GST_STATE_CHANGE_FAILURE)
    changes.emplace_back(GST_STATE_TRANSITION_CURRENT(transition), GST_STATE_TRANSITION_NEXT(transition));
  return result;
}
void stand_in_encoder_class_init(StandInEncoderClass* klass) {
  static const char* const names[] = {
      "bitrate", "profile", "iframeinterval", "idrinterval", "num-B-Frames", "tuning-info-id", "gpu-id", nullptr};
  static const char* const switches[] = {"insert-sps-pps", "force-idr", nullptr};
  install(G_OBJECT_CLASS(klass), names, switches);
  GST_ELEMENT_CLASS(klass)->change_state = encoder_change_state;
}
void stand_in_encoder_init(StandInEncoder* self) {
  add_pads(GST_ELEMENT(self));
}

using Changes = std::vector<std::pair<GstState, GstState>>;
Changes take_changes() {
  return std::exchange(changes, {});
}
// The reset's own: the device closed, then opened.
const Changes closed_and_opened{{GST_STATE_READY, GST_STATE_NULL}, {GST_STATE_NULL, GST_STATE_READY}};

// A frame is presented at its own time, so that the test says where each start's timeline begins.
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

// The first frame of a stream on the route, at a time of that stream.
GstFlowReturn feed_frame(GstPad* feed, GstClockTime time) {
  gst_pad_push_event(feed, gst_event_new_stream_start("reset-fixture"));
  GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=36,framerate=30/1");
  gst_pad_push_event(feed, gst_event_new_caps(caps));
  gst_caps_unref(caps);
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  gst_pad_push_event(feed, gst_event_new_segment(&segment));
  GstBuffer* frame = gst_buffer_new_allocate(nullptr, 16, nullptr);
  GST_BUFFER_PTS(frame) = time;
  return gst_pad_push(feed, frame);
}

// A receiver's picture-loss report as a peer's RTP session hands it on: an
// upstream force-key-unit event with the stream's source. The endpoint has no
// peer here, and the event goes up through the drain that stands for one.
void report_picture_loss(hm::preview::WebPreviewTarget& target) {
  gst_element_send_event(
      target.endpoint(),
      gst_event_new_custom(
          GST_EVENT_CUSTOM_UPSTREAM,
          gst_structure_new(
              "GstForceKeyUnit", "ssrc", G_TYPE_UINT, 1u, "all-headers", G_TYPE_BOOLEAN, FALSE, nullptr)));
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A registration under a name the registry already has replaces that feature,
  // so the stand-ins are what the target gets on a host with the SDK too.
  Check(
      gst_element_register(nullptr, "nvvideoconvert", GST_RANK_NONE, stand_in_converter_get_type()) &&
          gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_encoder_get_type()),
      "Could not register the stand-ins");

  hm::preview::WebPreviewConfig config;
  config.name = "web-preview";
  config.stream_id = "reset-fixture";
  config.eof_channel = "program";
  config.surface = {640, 360, 30, 1, 8, 0, 3};
  config.conversion_pool_frames = 8;
  config.bitrate = 1000000;
  config.idr_interval = 30;
  config.h264_profile = 0;
  config.encoder_tuning = 3;
  config.rtp_payload = 96;
  config.pending_frames = 64;
  config.pending_events = 4;
  config.presentation_history = 32;
  config.stun_server = "";
  std::string failure;
  auto target = hm::preview::WebPreviewTarget::Create(
      config, [](GstBuffer*, const hm::preview::OwnedSurfaceView&) { return true; }, &failure);
  if (!target) {
    std::cerr << "Could not build the target on the stand-ins: " << failure << '\n';
    return 1;
  }
  GstElement* encoder = gst_bin_get_by_name(GST_BIN(target->bin()), "encoder");
  Check(encoder && G_OBJECT_TYPE(encoder) == stand_in_encoder_get_type(), "The target's encoder is not the stand-in");
  GstElement* converter = gst_bin_get_by_name(GST_BIN(target->bin()), "convert");
  Check(
      converter && G_OBJECT_TYPE(converter) == stand_in_converter_get_type(),
      "The target's converter is not the stand-in");
  GstElement* pipeline = gst_pipeline_new("reset-fixture");
  Check(pipeline && gst_bin_add(GST_BIN(pipeline), target->bin()), "Could not parent the target");

  // A target that is not stopped at READY is refused, and its encoder is left alone.
  Check(!target->ResetMediaEpoch() && take_changes().empty(), "A target at NULL was reset");

  Check(
      gst_element_set_state(target->bin(), GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS &&
          take_changes() == Changes{{GST_STATE_NULL, GST_STATE_READY}},
      "The target did not reach READY");
  // The rule: the reset closes the encoder's device and opens it again.
  Check(target->ResetMediaEpoch(), "A stopped target was not reset");
  Check(
      take_changes() == closed_and_opened,
      "The reset left the encoder's device open: an encoder that has encoded would be started a second time");
  Check(GST_STATE(encoder) == GST_STATE_READY, "The reset did not leave the encoder at READY");

  // Twice in a row is two closings: nothing is remembered from the first.
  Check(target->ResetMediaEpoch(), "A stopped target was not reset a second time");
  Check(take_changes() == closed_and_opened, "The second reset left the encoder's device open");

  // A route that is still open refuses the reset, before the encoder is touched.
  GstPad* route = target->AddRoute("program");
  Check(route && target->Select(route, 1), "Could not open a route");
  Check(
      !target->ResetMediaEpoch() && take_changes().empty(),
      "A target with a route open was reset, or its encoder's device was closed");
  Check(target->Select(nullptr, 2), "Could not close the route");

  // So does signaling that was not retired.
  auto signaling = target->Signaling({{"reset-fixture", 0, 1}, 20, 4});
  Check(
      signaling && !target->ResetMediaEpoch() && take_changes().empty(),
      "A target whose signaling was not retired was reset, or its encoder's device was closed");
  signaling.reset();
  Check(
      target->ResetMediaEpoch() && take_changes() == closed_and_opened,
      "A target was not reset once its signaling was retired");

  // And so does a change of the target's state that another thread has not
  // finished. The one such change that leaves the target reading READY with
  // nothing failed is a change to READY that finds a child below READY: the
  // converter's stand-in is put to NULL and held in the opening that follows.
  Check(gst_element_set_state(converter, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "Could not close the converter");
  {
    std::lock_guard<std::mutex> lock(hold);
    hold_opening = true;
  }
  std::thread changing([&target] {
    gst_element_set_state(target->bin(), GST_STATE_READY);
    std::lock_guard<std::mutex> lock(hold);
    change_returned = true;
    hold_changed.notify_all();
  });
  bool held;
  {
    std::unique_lock<std::mutex> lock(hold);
    hold_changed.wait(lock, [] { return opening_held || change_returned; });
    held = !change_returned;
  }
  const bool reset_in_change = held && target->ResetMediaEpoch();
  const Changes in_change = take_changes();
  {
    std::lock_guard<std::mutex> lock(hold);
    hold_opening = false;
  }
  hold_changed.notify_all();
  changing.join();
  Check(held, "The target's change to READY did not wait in its converter's opening");
  Check(
      !reset_in_change && in_change.empty(),
      "A target whose state was being changed was reset, or its encoder's device was closed");
  Check(
      GST_STATE(converter) == GST_STATE_READY && target->ResetMediaEpoch() && take_changes() == closed_and_opened,
      "A target was not reset after its state change");

  // The reset also starts the transport's clock again. After a seek the
  // target's media clock begins at zero, and the transport admits a frame only
  // later than the one before it: without this part of the reset a seek would
  // show nothing until its clock had passed the last frame before the seek.
  GstElement* selected = gst_bin_get_by_name(GST_BIN(target->bin()), "selected");
  GstPad* frames = selected ? gst_element_get_static_pad(selected, "src") : nullptr;
  GstPad* encoder_input = gst_element_get_static_pad(encoder, "sink");
  GstPad* feed = gst_pad_new("feed", GST_PAD_SRC);
  Check(
      frames && encoder_input && feed && gst_pad_set_active(feed, TRUE) && gst_pad_link(feed, route) == GST_PAD_LINK_OK,
      "Could not feed the route");
  const gulong handing = gst_pad_add_probe(
      frames,
      GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
      hand_to_encoder,
      encoder_input,
      nullptr);
  // The transport admits frames for a peer generation, as a session's target has from its construction.
  Check(
      handing && target->DetachPeer(1) && target->SetPresentationMapper(present_at_frame_time, [] {}),
      "Could not prepare the target for frames");
  Check(
      gst_element_set_state(target->bin(), GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS && target->Select(route, 3),
      "Could not start the target");
  Check(
      feed_frame(feed, GST_SECOND) == GST_FLOW_OK && target->counters().admitted == 1,
      "The frame of the first start was not admitted");
  Check(
      target->Select(nullptr, 4) && gst_element_set_state(target->bin(), GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "Could not stop the target");
  take_changes();
  Check(
      target->ResetMediaEpoch() && take_changes() == closed_and_opened,
      "A target that had taken a frame was not reset");
  Check(
      gst_element_set_state(target->bin(), GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS && target->Select(route, 5),
      "Could not start the target again");
  Check(
      feed_frame(feed, 0) == GST_FLOW_OK && target->counters().admitted == 2,
      "The reset left the transport's clock where it was: the first frame of the second start was refused");
  Check(
      target->Select(nullptr, 6) && gst_element_set_state(target->bin(), GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "Could not stop the target a second time");
  take_changes();
  gst_pad_remove_probe(frames, handing);
  gst_pad_unlink(feed, route);
  target->RemoveRoute(route);
  gst_object_unref(feed);
  gst_object_unref(route);
  gst_object_unref(encoder_input);
  gst_object_unref(frames);
  gst_object_unref(selected);

  // A receiver that cannot have a lost picture again reports it (RTCP PLI or
  // FIR) and repeats the report until a keyframe arrives. The encoder drops
  // the event the report arrives as, so the target asks through the encoder's
  // property: once for the reports of 300 ms, counted from the report it
  // answered. The target is paused and is given no frame, as in an operator's
  // Pause, three seconds into which a browser reports that no picture has
  // come: the request is made all the same, and waits in the encoder for the
  // first frame after the Resume.
  Check(
      gst_element_set_state(target->bin(), GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS, "Could not pause the target");
  const gint64 interval = 300 * G_TIME_SPAN_MILLISECOND;
  bool bound_held = false;
  for (int attempt = 0; attempt < 5 && !bound_held; ++attempt) {
    // An attempt this thread was too slow in may have had a report answered.
    if (attempt)
      g_usleep(interval);
    const unsigned asked = idr_asked;
    const auto requests = target->counters().keyframe_requests;
    const auto made = [&](unsigned count) {
      return idr_asked == asked + count && target->counters().keyframe_requests == requests + count;
    };
    const gint64 before = g_get_monotonic_time();
    report_picture_loss(*target);
    // Not earlier than the answer.
    const gint64 answered = g_get_monotonic_time();
    Check(made(1), "A picture-loss report did not set the encoder's property once and count one request");
    // Two more inside the interval, at once and 200 ms on: a receiver repeats
    // its report while it waits.
    report_picture_loss(*target);
    g_usleep(2 * interval / 3);
    report_picture_loss(*target);
    if (g_get_monotonic_time() - before >= interval)
      continue;
    Check(made(1), "A report within 300 ms of an answered one made a request of its own");
    // The interval is counted from the answered report: the two that were not
    // answered do not put the next answer off.
    while (g_get_monotonic_time() < answered + interval)
      g_usleep(G_TIME_SPAN_MILLISECOND);
    report_picture_loss(*target);
    Check(made(2), "A report 300 ms after the last answered one made no request");
    bound_held = true;
  }
  Check(bound_held, "This thread could not send three reports within 300 ms in five attempts");
  Check(
      gst_element_set_state(target->bin(), GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "Could not stop the paused target");
  take_changes();

  // A device that does not open again fails the reset: the seek that asked for it fails by name.
  fail_next_opening = true;
  Check(!target->ResetMediaEpoch(), "A reset whose encoder did not open again was reported as done");
  Check(take_changes() == Changes{{GST_STATE_READY, GST_STATE_NULL}}, "The failed reset did not close the device");

  gst_object_unref(converter);
  gst_object_unref(encoder);
  gst_element_set_state(target->bin(), GST_STATE_NULL);
  target.reset();
  gst_object_unref(pipeline);
  std::cout << "PASS\n";
  return 0;
}
