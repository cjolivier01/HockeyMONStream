// The rule of WebPreviewTarget::ResetMediaEpoch, held without a GPU: a stopped
// target's reset closes its encoder's device and opens it again, and a device
// that does not open again fails the reset. The fault the rule answers is in
// NVIDIA's encoder library and needs the hardware:
// web_preview_target_restart_gpu_test runs it.
//
// Two stand-ins take the NVIDIA factory names the target asks for. They carry
// the properties the target sets and move no data: the test stays at READY.
// The encoder's stand-in records its own state changes.
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"

#include <cstdlib>
#include <iostream>
#include <string>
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

void set_property(GObject*, guint, const GValue*, GParamSpec*) {}
void get_property(GObject*, guint, GValue*, GParamSpec*) {}

void add_pads(GstElement* element) {
  gst_element_add_pad(element, gst_pad_new_from_static_template(&sink_template, "sink"));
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
void stand_in_converter_class_init(StandInConverterClass* klass) {
  static const char* const names[] = {"gpu-id", "nvbuf-memory-type", "compute-hw", "output-buffers", nullptr};
  install(G_OBJECT_CLASS(klass), names, nullptr);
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
      take_changes() == Changes{{GST_STATE_READY, GST_STATE_NULL}, {GST_STATE_NULL, GST_STATE_READY}},
      "The reset left the encoder's device open: an encoder that has encoded would be started a second time");
  Check(GST_STATE(encoder) == GST_STATE_READY, "The reset did not leave the encoder at READY");

  // Twice in a row is two closings: nothing is remembered from the first.
  Check(target->ResetMediaEpoch(), "A stopped target was not reset a second time");
  Check(
      take_changes() == Changes{{GST_STATE_READY, GST_STATE_NULL}, {GST_STATE_NULL, GST_STATE_READY}},
      "The second reset left the encoder's device open");

  // A device that does not open again fails the reset: the seek that asked for it fails by name.
  fail_next_opening = true;
  Check(!target->ResetMediaEpoch(), "A reset whose encoder did not open again was reported as done");
  Check(take_changes() == Changes{{GST_STATE_READY, GST_STATE_NULL}}, "The failed reset did not close the device");

  gst_object_unref(encoder);
  gst_element_set_state(target->bin(), GST_STATE_NULL);
  target.reset();
  gst_object_unref(pipeline);
  std::cout << "PASS\n";
  return 0;
}
