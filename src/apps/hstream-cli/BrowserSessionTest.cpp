// NVIDIA's side of the browser session's seam. It needs no GPU.
//
// BrowserSession.h's factory is, on NVIDIA, WebPreviewSession::Prepare behind the interface's name. This test
// asks the factory and holds: that six of Prepare's nine refusals come back as Prepare gives them, in
// Prepare's order (the options, the identity, the sinks' two, a capture plan that does not read, and an
// encoder the target turns down, which is what the Jetson's encoder gets); that what the factory gives is
// NVIDIA's session, made of what the factory was given (the graph's sink, the resolved options, the
// identity and the channel a rebuilt graph opens on); what that session answers through the interface
// before a graph stands; that Stop reports the transport once; and that destroying the session through the
// interface gives the sink its fields back.
//
// The three refusals it does not give have no cause a caller can make: the preview's own elements not
// registering, and the target turning down its frame admission or its first drain.
//
// The one argument it cannot see is the game's directory: the session reads it when it paints the rink's
// mask, which takes a graph on the GPU.
//
// The session's target is built on two stand-ins that take the NVIDIA factory names it asks for, as the
// target's own reset test does: nothing is started and nothing is encoded. That is what "needs no GPU"
// says, and no more. Where GStreamer has no plugin registry yet, gst_init starts its plugin scanner, which
// opens the NVIDIA device on a host that has one. With the caller's registry, as `bazel test` runs this
// test, it opens no device file and writes nothing outside the test's own directory.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/WebPreviewSession.h"

#include <iostream>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace {

// NVIDIA's session is the interface's and nothing derives from it: the class's own calls to its methods
// stay calls of this class, and only the application's go through the table.
static_assert(
    std::is_base_of_v<hm::preview::BrowserSession, hm::preview::WebPreviewSession>,
    "NVIDIA's session is a BrowserSession");
static_assert(std::is_final_v<hm::preview::WebPreviewSession>, "NVIDIA's session is final");

int failures = 0;
int checks = 0;

void expect(bool held, const std::string& what) {
  ++checks;
  if (held)
    return;
  ++failures;
  std::cerr << "FAILED: " << what << '\n';
}

void expect_equal(const std::string& actual, const std::string& wanted, const std::string& what) {
  ++checks;
  if (actual == wanted)
    return;
  ++failures;
  std::cerr << "FAILED: " << what << "\n  got    " << actual << "\n  wanted " << wanted << '\n';
}

std::string printed;
void capture(const gchar* text) {
  printed += text;
}

// One element for both names: the properties the target sets on its converter and on its encoder, kept
// nowhere, and two pads. The target links it and never starts it here.
struct StandIn {
  GstElement element;
};
struct StandInClass {
  GstElementClass element;
};
G_DEFINE_TYPE(StandIn, stand_in, GST_TYPE_ELEMENT)
GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
void set_property(GObject*, guint, const GValue*, GParamSpec*) {}
void get_property(GObject*, guint, GValue*, GParamSpec*) {}
// The properties the target sets, less the one that `without` names.
void install_properties(GObjectClass* object, const char* without) {
  static const char* const numbers[] = {
      "gpu-id",
      "nvbuf-memory-type",
      "compute-hw",
      "output-buffers",
      "bitrate",
      "profile",
      "iframeinterval",
      "idrinterval",
      "num-B-Frames",
      "tuning-info-id"};
  static const char* const switches[] = {"insert-sps-pps", "force-idr"};
  guint id = 0;
  for (const char* name : numbers)
    if (!without || std::string(name) != without)
      g_object_class_install_property(
          object, ++id, g_param_spec_uint(name, name, "", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
  for (const char* name : switches)
    g_object_class_install_property(object, ++id, g_param_spec_boolean(name, name, "", FALSE, G_PARAM_READWRITE));
}
// A stand-in's class: the properties, the two pad templates and a description.
void init_class(gpointer type, const char* without, const char* description) {
  auto* object = G_OBJECT_CLASS(type);
  object->set_property = set_property;
  object->get_property = get_property;
  install_properties(object, without);
  auto* element = GST_ELEMENT_CLASS(type);
  gst_element_class_add_static_pad_template(element, &sink_template);
  gst_element_class_add_static_pad_template(element, &source_template);
  gst_element_class_set_static_metadata(element, description, "Generic", "No data", "HStream");
}
void add_pads(GstElement* element) {
  gst_element_add_pad(element, gst_pad_new_from_static_template(&sink_template, "sink"));
  gst_element_add_pad(element, gst_pad_new_from_static_template(&source_template, "src"));
}
void stand_in_class_init(StandInClass* type) {
  init_class(type, nullptr, "stand-in");
}
void stand_in_init(StandIn* self) {
  add_pads(GST_ELEMENT(self));
}
// The same element without `tuning-info-id`, which the Jetson's encoder does not have.
void lacking_class_init(gpointer type, gpointer) {
  init_class(type, "tuning-info-id", "stand-in without a property");
}
void lacking_init(GTypeInstance* self, gpointer) {
  add_pads(GST_ELEMENT(self));
}
GType lacking_type() {
  static const GType type = g_type_register_static_simple(
      GST_TYPE_ELEMENT,
      "LackingStandIn",
      sizeof(StandInClass),
      lacking_class_init,
      sizeof(StandIn),
      lacking_init,
      static_cast<GTypeFlags>(0));
  return type;
}

const char* const kRun = "01234567-89ab-cdef-0123-456789abcdef";
const char* const kNoIdentity = "Selectable preview requires a valid run and topology identity";
const char* const kNoSink = "Selectable preview requires an explicit WEBRTC port and untiled graph";
const char* const kWrongSink = "Selectable preview requires one non-demux WEBRTC sink for source 0";

using Session = hm::preview::RouteOwner::Session;
using Prepared = absl::StatusOr<std::unique_ptr<hm::preview::BrowserSession>>;

// What the factory refuses with: its code's name and its words.
std::string refusal(const Prepared& prepared) {
  if (prepared.ok())
    return "a session";
  return absl::StatusCodeToString(prepared.status().code()) + ": " + std::string(prepared.status().message());
}

} // namespace

// WebPreviewSession names this one test's structure as its friend. This program is another one, and its
// structure of that name reads what the session keeps of its options.
struct PipelineSeekAdmissionTestAccess {
  static std::string InitialChannel(const hm::preview::BrowserSession& session) {
    const auto* nvidia = dynamic_cast<const hm::preview::WebPreviewSession*>(&session);
    return nvidia ? nvidia->options_.initial_channel : "not NVIDIA's session";
  }
};

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A registration under a name the registry already has replaces that feature, so the stand-ins are what
  // the target gets on a host with the SDK too.
  if (!gst_element_register(nullptr, "nvvideoconvert", GST_RANK_NONE, stand_in_get_type()) ||
      !gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_get_type())) {
    std::cerr << "Could not register the stand-ins\n";
    return 1;
  }
  const YAML::Node resolved = YAML::LoadFile("configs/baseline.yaml");
  const YAML::Node no_preview(YAML::NodeType::Map);
  const Session identity{kRun, 0, 7};

  auto app = std::make_shared<HmApp>("browser-session", "", 0);
  auto& config = app->config;
  auto& sink = config.sink_bin_sub_bin_config[0];
  const auto prepare = [&](const YAML::Node& options, Session session, const std::string& retained = {}) {
    return hm::preview::PrepareBrowserSession(*app, options, std::move(session), retained, "/no/such/game");
  };

  // Prepare's refusals, in its order: the options, the identity, the sinks. Each case has everything
  // after its own check wrong as well, so a refusal out of order shows.
  expect_equal(
      refusal(prepare(no_preview, {"not-a-run", 0, 0})),
      "INVALID_ARGUMENT: Missing resolved web_preview configuration",
      "a configuration without the preview's options is refused first");
  expect_equal(
      refusal(prepare(resolved, {"not-a-run", 0, 7})),
      std::string("INVALID_ARGUMENT: ") + kNoIdentity,
      "a run that is no run is refused before the sinks are read");
  expect_equal(
      refusal(prepare(resolved, {kRun, 0, 0})),
      std::string("INVALID_ARGUMENT: ") + kNoIdentity,
      "a topology of zero is refused before the sinks are read");
  expect_equal(
      refusal(prepare(resolved, identity)),
      std::string("INVALID_ARGUMENT: ") + kNoSink,
      "a graph without a WEBRTC sink is refused");

  config.num_sink_sub_bins = 2;
  sink.enable = TRUE;
  sink.type = NV_DS_SINK_WEBRTC;
  sink.source_id = 0;
  sink.link_to_demux = FALSE;
  sink.encoder_config.webrtc_port = 0;
  auto& other = config.sink_bin_sub_bin_config[1];
  other.enable = FALSE;
  other.type = NV_DS_SINK_WEBRTC;
  expect_equal(
      refusal(prepare(resolved, identity)),
      std::string("INVALID_ARGUMENT: ") + kNoSink,
      "a WEBRTC sink without a port is refused, and a disabled second one is not counted");
  sink.encoder_config.webrtc_port = 8443;
  other.enable = TRUE;
  expect_equal(
      refusal(prepare(resolved, identity)),
      std::string("INVALID_ARGUMENT: ") + kWrongSink,
      "two WEBRTC sinks are refused");
  other.type = NV_DS_SINK_FAKE;
  sink.source_id = 1;
  expect_equal(
      refusal(prepare(resolved, identity)),
      std::string("INVALID_ARGUMENT: ") + kWrongSink,
      "a WEBRTC sink of another source is refused, and a sink of another type is not counted");
  sink.source_id = 0;
  sink.link_to_demux = TRUE;
  expect_equal(
      refusal(prepare(resolved, identity)),
      std::string("INVALID_ARGUMENT: ") + kWrongSink,
      "a WEBRTC sink behind the demux is refused");
  sink.link_to_demux = FALSE;
  config.tiled_display_config.enable = NV_DS_TILED_DISPLAY_ENABLE;
  expect_equal(
      refusal(prepare(resolved, identity)), std::string("INVALID_ARGUMENT: ") + kNoSink, "a tiled graph is refused");
  config.tiled_display_config.enable = NV_DS_TILED_DISPLAY_DISABLE;
  expect(
      !sink.encoder_config.preview_bin && !sink.encoder_config.preview_endpoint,
      "a refused launch leaves the sink without an endpoint");

  // The two refusals after the sinks', in Prepare's order, with the encoder of the second in place for both.
  // An encoder without one of the properties the target asks for, as the Jetson's is: the target is not
  // made, and the factory hands that on with the target's words.
  if (!gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, lacking_type())) {
    std::cerr << "Could not register the stand-in without a property\n";
    return 1;
  }
  // A capture plan that is no plan. The process reads its plan once, the first time a launch gets this far,
  // and a plan that does not read is read again by the next: so this comes before any session is made.
  g_setenv("HSTREAM_PREVIEW_CAPTURE_PLAN", "[]", TRUE);
  expect_equal(
      refusal(prepare(resolved, identity)),
      "INVALID_ARGUMENT: Capture plan must be an object",
      "a capture plan that does not read is refused with the plan's words, before the target is made");
  g_unsetenv("HSTREAM_PREVIEW_CAPTURE_PLAN");
  expect_equal(
      refusal(prepare(resolved, identity)),
      "FAILED_PRECONDITION: Could not construct selectable preview: GPU H.264 encoder lacks a required low-latency "
      "property",
      "an encoder that lacks a property the target asks for is refused");
  expect(
      !sink.encoder_config.preview_bin && !sink.encoder_config.preview_endpoint,
      "neither refusal leaves the sink an endpoint");
  if (!gst_element_register(nullptr, "nvv4l2h264enc", GST_RANK_NONE, stand_in_get_type())) {
    std::cerr << "Could not register the stand-in again\n";
    return 1;
  }

  // What the factory gives: NVIDIA's session, made of what it was given.
  {
    Prepared prepared = prepare(resolved, identity, "stitched");
    expect_equal(
        refusal(prepared), "a session", "one WEBRTC sink with a port, an identity and the options make a session");
    if (prepared.ok()) {
      std::unique_ptr<hm::preview::BrowserSession> session = std::move(*prepared);
      expect(
          dynamic_cast<hm::preview::WebPreviewSession*>(session.get()) != nullptr,
          "the session is NVIDIA's WebPreviewSession");
      expect(
          sink.encoder_config.preview_bin && sink.encoder_config.preview_endpoint,
          "the graph's WEBRTC sink has the session's bin and endpoint before the graph is built");
      expect(session->identity() == identity, "the session answers under the identity the factory was given");
      expect_equal(
          PipelineSeekAdmissionTestAccess::InitialChannel(*session),
          "stitched",
          "a rebuilt graph opens on the channel the factory was given");
      // Before a graph stands: no route, no operation, nothing to seek.
      expect_equal(session->selection(), "none", "no route is selected before the graph stands");
      expect(session->operation() == 0, "no route operation has run before the graph stands");
      expect(!session->available(), "a session without routes is not available");
      expect(!session->source_seek_pending(), "no source seek is pending before one begins");
      expect(!session->OwnsSourceBridge(nullptr), "a session without routes owns no source bridge");
      expect(!session->PausedProgramFrame(std::nullopt).has_value(), "no route is selected, so no picture is held");
      expect_equal(
          std::string(session->BeginSourceSeek().message()),
          "Browser preview cannot begin a source seek",
          "a session without routes begins no source seek");
      expect_equal(
          std::string(session->DetachSeekSources().message()),
          "No browser source seek is pending",
          "sources are detached only in a seek");
      expect_equal(
          std::string(session->AttachSeekSources({kRun, 0, 8}).message()),
          "Browser seek requires a newer matching topology",
          "sources are attached only in a seek");
      expect(session->ResumeSourceSeek().ok(), "resuming without a seek has nothing to do");
      const auto rearmed = session->RearmRotation({"authorization", std::nullopt});
      expect_equal(
          std::string(rearmed.status().message()),
          "Preview cannot rearm this rotation",
          "a session without routes rearms no rotation");
      expect_equal(session->MutationBlockReason(), "preview-unavailable", "without a pipeline no mutation may run");
      const hm::preview::RouteOwner::Request route{1, identity, "route-1", 2, "stitched"};
      expect(
          session->Command(route).find("\"reason\":\"preview-unavailable\"") != std::string::npos,
          "a route request of the session's own is answered, and refused without a pipeline: " +
              session->Command(route));
      const hm::preview::RouteOwner::Request stale{1, {kRun, 0, 6}, "route-2", 2, "stitched"};
      expect(
          session->Command(stale).find("\"reason\":\"stale-session\"") != std::string::npos,
          "a route request of another topology is stale: " + session->Command(stale));
      const hm::pipeline_internal::PreviewOverlayRuntimeState overlays;
      const std::string seekable = session->Capability(overlays, true);
      expect(
          seekable.find("\"seek\":true") != std::string::npos &&
              seekable.find("\"topology\":\"7\"") != std::string::npos &&
              seekable.find("\"width\":1600") != std::string::npos,
          "the capability names the identity, the options' size and that a seek is admitted: " + seekable);
      expect(
          session->Capability(overlays, false).find("\"seek\":false") != std::string::npos,
          "the capability says where a seek is not admitted");
      // These three answer nothing before a picture is painted: they have to be callable.
      session->SetPlayerDrawingLayers(3);
      session->SetOverlays({true, false, true}, 4);
      session->RefreshOverlayStatus(identity);
      session->ConfigureRinkMiniMap(nullptr, {}, "rink-map-unavailable");
      session->RetireCallbacks();
      // No signaling has started, so nobody is connected: a named resume is taken and tells nobody.
      session->AcknowledgeResume(4503599627370495ULL, 3);

      const GPrintFunc previous = g_set_print_handler(capture);
      printed.clear();
      session->Stop();
      const std::string stopped = printed;
      printed.clear();
      session->Stop();
      const std::string stopped_again = printed;
      g_set_print_handler(previous);
      expect_equal(
          stopped,
          std::string("HSTREAM_PREVIEW_TRANSPORT run=") + kRun +
              " topology=7 admitted=0 encoded=0 packetized=0 presented=0 rejected-presented=0 probe-failures=0\n",
          "Stop reports the transport's counts under the session's identity");
      expect_equal(stopped_again, "", "a second Stop reports nothing");
      expect_equal(session->MutationBlockReason(), "preview-stopped", "a stopped session says so");
      expect(
          session->Command(route).find("\"reason\":\"preview-stopped\"") != std::string::npos,
          "a stopped session refuses a route request: " + session->Command(route));
      expect(!session->available(), "a stopped session is not available");
      session->AcknowledgeResume(4503599627370495ULL, 3);

      session.reset();
      expect(
          !sink.encoder_config.preview_bin && !sink.encoder_config.preview_endpoint,
          "destroying the session through the interface gives the sink's bin and endpoint back");
    }
  }
  // With no channel retained, a graph opens on the configured one.
  {
    Prepared prepared = prepare(resolved, identity);
    expect_equal(refusal(prepared), "a session", "a second session is made once the first is gone");
    if (prepared.ok())
      expect_equal(
          PipelineSeekAdmissionTestAccess::InitialChannel(**prepared),
          resolved["web_preview"]["initial_channel"].as<std::string>(),
          "without a retained channel a graph opens on the configured one");
  }

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "browser session, NVIDIA's side: " << checks << " checks hold\n";
  return 0;
}
