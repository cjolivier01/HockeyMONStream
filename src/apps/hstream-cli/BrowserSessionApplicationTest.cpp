// The application with another side of the browser session's seam.
//
// PipelineApp.cpp holds the browser's preview session through BrowserSession.h and gets it from that
// header's factory. This test is the other side: the factory below is the one the application is linked
// with here, and the session it gives is a stand-in that writes down what it is asked. It holds what the
// application hands the factory (its graph, the configuration its configurator resolved, the run with the
// stage and the next topology, the channel it retained, the game's directory); that a refusal of the
// factory's is the launch's own status and leaves no session; when the rink map is configured, with what;
// that the capability the application publishes is the session's answer, under the session's identity;
// that a launch that fails after the session was made stops the session before it destroys it; what a
// route request, an overlay selection, an overlay query and a drawing selection ask of the session; that an
// overlay query's refresh comes after its answer and under the query's own identity, a stale query's too;
// what a Program graph's capability publishes beside the session's answer; which requests the application
// refuses as stale, without a session, for another session's identity or at another stage; what it answers
// where no session is held, during a reconstruction and under a session that is not available; that a
// camera change and a scoreboard change ask the session whether they may run; that stopping a pipeline
// stops the session; that a process pause tells the session before its pipelines are asked to pause and
// after, ahead of the paused picture; what it answers a rotation's hooks with; and when a seek may run.
//
// The application's test library holds NVIDIA's side of the factory too. The definition below is the
// program's own and is found first, as the seam functions of application_limit_length_test are. The first
// check fails if it was not the one called.
//
// No graph of the application's is built: what the application asks of a session around a graph (attaching
// it, a seek's four steps, a rotation that is applied) takes a pipeline on the GPU. Three cases hand the
// application a pipeline of their own that never plays: two an empty one, one a stand-in for the cropper.
//
// It also holds, where it is compiled, that PipelineApp.h defines none of NVIDIA's session's types.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "hstream/src/libs/common/BaselineConfig.h"

#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/WebPreviewOptions.h"

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// PipelineApp.h holds the session through BrowserSession.h alone. NVIDIA's session class, the target it
// renders into and the surface view that carries a CUDA stream are defined by headers the application's
// header does not include. Each is declared here by its name only: one that is a complete type at this
// point was defined by a header above.
namespace hm::preview {
class WebPreviewSession;
class WebPreviewTarget;
struct OwnedSurfaceView;
} // namespace hm::preview

namespace {
template <typename T, typename = void>
struct IsDefined : std::false_type {};
template <typename T>
struct IsDefined<T, std::void_t<decltype(sizeof(T))>> : std::true_type {};
static_assert(!IsDefined<hm::preview::WebPreviewSession>::value, "PipelineApp.h defines NVIDIA's session class");
static_assert(!IsDefined<hm::preview::WebPreviewTarget>::value, "PipelineApp.h defines the browser preview's target");
static_assert(
    !IsDefined<hm::preview::OwnedSurfaceView>::value,
    "PipelineApp.h defines the preview's CUDA surface view");
static_assert(
    IsDefined<hm::preview::BrowserSession>::value,
    "the check above tells a defined class from a declared one");

namespace fs = std::filesystem;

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
std::string printed_errors;
void capture_error(const gchar* text) {
  printed_errors += text;
}

// The line of what the application printed that begins with `record`, without the record's name.
std::string record_line(const std::string& record) {
  const auto at = printed.find(record + " ");
  if (at == std::string::npos)
    return "(no " + record + ")";
  const auto begin = at + record.size() + 1;
  return printed.substr(begin, printed.find('\n', begin) - begin);
}

using Session = hm::preview::RouteOwner::Session;

std::string text(const Session& session) {
  return session.run + "/" + std::to_string(session.stage) + "/" + std::to_string(session.topology);
}

// A stand-in for the Program cropper, for the scoreboard's commands: one string property, kept.
struct StandInCropper {
  GstElement element;
};
struct StandInCropperClass {
  GstElementClass element;
};
G_DEFINE_TYPE(StandInCropper, stand_in_cropper, GST_TYPE_ELEMENT)
std::string cropper_position = "upper-left";
void cropper_set(GObject*, guint, const GValue* value, GParamSpec*) {
  const char* position = g_value_get_string(value);
  cropper_position = position ? position : "";
}
void cropper_get(GObject*, guint, GValue* value, GParamSpec*) {
  g_value_set_string(value, cropper_position.c_str());
}
void stand_in_cropper_class_init(StandInCropperClass* type) {
  auto* object = G_OBJECT_CLASS(type);
  object->set_property = cropper_set;
  object->get_property = cropper_get;
  g_object_class_install_property(
      object,
      1,
      g_param_spec_string("scoreboard-position", "scoreboard-position", "", "upper-left", G_PARAM_READWRITE));
  gst_element_class_set_static_metadata(GST_ELEMENT_CLASS(type), "stand-in cropper", "Generic", "No data", "HStream");
}
void stand_in_cropper_init(StandInCropper*) {}

// Whether the answer to an overlay query had been printed when the session was asked to refresh.
bool refresh_saw_answer = false;
// Whether the resumed line had been printed when the session was told of a resume.
bool acknowledgment_saw_line = false;

// What the stand-in sessions were asked, in order, and what they answer.
std::vector<std::string> asked;
std::string block_reason;
bool session_available = true;
std::string selected_channel = "program";

std::string joined() {
  std::string all;
  for (const std::string& one : asked)
    all += (all.empty() ? "" : " | ") + one;
  return all;
}

class StandInSession final : public hm::preview::BrowserSession {
 public:
  explicit StandInSession(Session identity) : identity_(std::move(identity)) {}
  ~StandInSession() override {
    asked.push_back("destroyed");
  }
  void ConfigureRinkMiniMap(
      std::shared_ptr<const hm::stitching::PlaybackRinkMap> map,
      hm::draw_display::RinkMiniMapOptions options,
      std::string unavailable_reason) override {
    asked.push_back(
        std::string("ConfigureRinkMiniMap map=") + (map ? "yes" : "no") +
        " size=" + std::to_string(static_cast<int>(options.size)) +
        " position=" + std::to_string(static_cast<int>(options.position)) + " reason=" + unavailable_reason);
  }
  absl::Status Attach(const std::function<bool()>&) override {
    asked.push_back("Attach");
    return absl::OkStatus();
  }
  void SetOverlays(hm::pipeline_internal::PreviewOverlaySelection selection, uint64_t generation) override {
    asked.push_back(
        "SetOverlays players=" + std::to_string(selection.players) + " play=" + std::to_string(selection.play) +
        " rink=" + std::to_string(selection.rink) + " generation=" + std::to_string(generation));
  }
  void RefreshOverlayStatus(const Session& session) override {
    refresh_saw_answer = printed.find("HSTREAM_PREVIEW_OVERLAY_STATE ") != std::string::npos;
    asked.push_back("RefreshOverlayStatus " + text(session));
  }
  void RetireCallbacks() override {
    asked.push_back("RetireCallbacks");
  }
  absl::Status BeginSourceSeek() override {
    asked.push_back("BeginSourceSeek");
    return absl::OkStatus();
  }
  bool OwnsSourceBridge(GstPad*) const override {
    asked.push_back("OwnsSourceBridge");
    return false;
  }
  absl::Status DetachSeekSources() override {
    asked.push_back("DetachSeekSources");
    return absl::OkStatus();
  }
  absl::Status AttachSeekSources(Session identity) override {
    asked.push_back("AttachSeekSources " + text(identity));
    return absl::OkStatus();
  }
  absl::Status ResumeSourceSeek() override {
    asked.push_back("ResumeSourceSeek");
    return absl::OkStatus();
  }
  bool source_seek_pending() const override {
    asked.push_back("source_seek_pending");
    return false;
  }
  void Stop() override {
    asked.push_back("Stop");
  }
  std::string Capability(const hm::pipeline_internal::PreviewOverlayRuntimeState& overlays, bool seek) const override {
    asked.push_back("Capability");
    return std::string("{\"stand-in\":true,\"seek\":") + (seek ? "true" : "false") +
        ",\"rink\":" + (overlays.selection().rink ? "true" : "false") + "}";
  }
  void SetPlayerDrawingLayers(unsigned layers) override {
    asked.push_back("SetPlayerDrawingLayers " + std::to_string(layers));
  }
  absl::StatusOr<uint64_t> RearmRotation(hm::preview::RotationFrameFence) override {
    asked.push_back("RearmRotation");
    return uint64_t{0};
  }
  std::string Command(const hm::preview::RouteOwner::Request& request) override {
    asked.push_back(
        "Command " + text(request.session) + " " + request.request_id + " " + std::to_string(request.operation) + " " +
        request.channel);
    return "{\"stand-in\":\"" + request.request_id + "\"}";
  }
  std::string MutationBlockReason() const override {
    asked.push_back("MutationBlockReason");
    return block_reason;
  }
  const Session& identity() const override {
    return identity_;
  }
  std::string selection() const override {
    asked.push_back("selection");
    return selected_channel;
  }
  void BeginProcessPause() override {
    asked.push_back("BeginProcessPause");
  }
  void FinishProcessPause() override {
    asked.push_back("FinishProcessPause");
  }
  void AcknowledgeResume(uint64_t request, uint64_t generation) override {
    acknowledgment_saw_line = printed.find("HSTREAM_PROCESS_PAUSE status=resumed") != std::string::npos;
    asked.push_back(
        "AcknowledgeResume request=" + std::to_string(request) + " generation=" + std::to_string(generation));
  }
  std::optional<hm::preview::PacketFrame> PausedProgramFrame(std::optional<uint64_t> sequence) const override {
    asked.push_back("PausedProgramFrame " + (sequence ? std::to_string(*sequence) : std::string("-")));
    return {};
  }
  uint64_t operation() const override {
    asked.push_back("operation");
    return 5;
  }
  bool available() const override {
    return session_available;
  }

 private:
  Session identity_;
};

// What the factory below was given the last time, how often it was asked, and what it answers.
struct Given {
  int times = 0;
  AppCtx* app = nullptr;
  std::string preview_width;
  Session identity;
  std::string retained_selection;
  std::string game_dir;
} given;
absl::Status refusal = absl::OkStatus();

const char* const kRun = "01234567-89ab-cdef-0123-456789abcdef";

} // namespace

// This program's side of the seam.
absl::StatusOr<std::unique_ptr<hm::preview::BrowserSession>> hm::preview::PrepareBrowserSession(
    AppCtx& app,
    const YAML::Node& resolved,
    RouteOwner::Session identity,
    const std::string& retained_selection,
    const std::string& game_dir) {
  ++given.times;
  given.app = &app;
  // Read without a throw: a configuration that is not the resolved one is an expectation's failure.
  given.preview_width = "(none)";
  if (resolved.IsMap()) {
    const YAML::Node preview = resolved["web_preview"];
    if (preview.IsDefined() && preview.IsMap()) {
      const YAML::Node width = preview["width"];
      if (width.IsDefined() && width.IsScalar())
        given.preview_width = width.as<std::string>();
    }
  }
  given.identity = identity;
  given.retained_selection = retained_selection;
  given.game_dir = game_dir;
  if (!refusal.ok())
    return refusal;
  return std::make_unique<StandInSession>(std::move(identity));
}

// PipelineApplication names this one test's structure as its friend. This program is another one, and its
// structure of that name drives the application's own functions.
struct PipelineSeekAdmissionTestAccess {
  PipelineApplication application;
  std::shared_ptr<HmApp> context;
  std::string game_name;
  gchar* game_names[2] = {nullptr, nullptr};

  PipelineSeekAdmissionTestAccess(const fs::path& games, const std::string& name) : game_name(name) {
    fs::create_directories(games / name / "_hockeymon");
    std::ofstream(games / name / "_hockeymon/config.yaml") << "{}\n";
    context = std::make_shared<HmApp>(name, "", 0);
    const absl::Status loaded = context->load_config();
    expect(loaded.ok(), "the fixture's game is configured: " + loaded.ToString());
    game_names[0] = game_name.data();
    application.game_id_ = game_names;
    application.web_preview_run_id_ = kRun;
    application.stitching_calibration_only_ = TRUE;
    application.current_stage_ = 0;
    application.inspector_topology_generation_ = 4;
    application.retained_web_preview_selection_ = "stitched";
    // The camera's live controls are read from a tracker's configuration, which this game has none of.
    application.web_camera_defaults_ = hm::tracking::CameraControlValues{};
    application.web_camera_controls_ = hm::tracking::CameraControlValues{};
    asked.clear();
    given = Given{};
    refusal = absl::OkStatus();
    block_reason.clear();
    session_available = true;
    selected_channel = "program";
  }
  ~PipelineSeekAdmissionTestAccess() {
    application.game_id_ = nullptr;
  }

  absl::Status Prepare() {
    return application.prepare_web_preview(*context);
  }
  bool Holds() const {
    return application.web_preview_ != nullptr;
  }

  // The factory is this program's, and it is given what the application has.
  static void CheckFactoryArguments(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "arguments");
    const absl::Status status = fixture.Prepare();
    expect(given.times == 1, "the application asks this program's factory, once");
    expect(status.ok(), "a session the factory gives is taken: " + status.ToString());
    expect(fixture.Holds(), "the application holds the session the factory gave");
    expect(given.app == static_cast<AppCtx*>(fixture.context.get()), "the factory is given the application's graph");
    expect_equal(
        given.preview_width,
        fixture.context->configurator().config()["web_preview"]["width"].as<std::string>(),
        "the factory is given the configuration the configurator resolved");
    expect_equal(
        text(given.identity),
        std::string(kRun) + "/0/5",
        "the session's identity is the run, the stage and the topology the graph will be published under");
    expect_equal(given.retained_selection, "stitched", "the factory is given the channel the application retained");
    expect_equal(
        given.game_dir,
        hm::Configurator::get_game_dir("arguments").string(),
        "the factory is given the directory of the launch's game");
    expect_equal(joined(), "", "a calibration's preview configures no rink map");

    // A later stage and a later topology, no channel retained and no game named.
    fixture.application.current_stage_ = 2;
    fixture.application.inspector_topology_generation_ = 9;
    fixture.application.retained_web_preview_selection_.clear();
    fixture.application.game_id_ = nullptr;
    expect(fixture.Prepare().ok(), "a second session replaces the first");
    expect_equal(text(given.identity), std::string(kRun) + "/2/10", "the identity follows the stage and the topology");
    expect_equal(given.retained_selection, "", "no channel is retained before a graph has run");
    expect_equal(
        given.game_dir,
        hm::Configurator::get_game_dir("").string(),
        "a launch without a game's name is given the games' root");
    expect_equal(joined(), "destroyed", "the session a new one replaces is destroyed, and asked nothing first");

    // A list of games whose first name is missing is the games' root too.
    fixture.game_names[0] = nullptr;
    fixture.application.game_id_ = fixture.game_names;
    expect(fixture.Prepare().ok(), "a launch whose list of games has no first name is prepared");
    expect_equal(
        given.game_dir,
        hm::Configurator::get_game_dir("").string(),
        "a list of games without a first name is given the games' root");
  }

  // The factory's refusal is the launch's own status, and no session is held.
  static void CheckFactoryRefusal(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "refusal");
    refusal = absl::FailedPreconditionError("this backend has no browser preview");
    const absl::Status status = fixture.Prepare();
    expect(given.times == 1, "the factory is asked once");
    expect_equal(
        status.ToString(),
        "FAILED_PRECONDITION: this backend has no browser preview",
        "the factory's refusal is what preparing the preview returns");
    expect(!fixture.Holds(), "a refused launch holds no session");
    expect_equal(joined(), "", "nothing is asked of a session that was not made");

    CleanupStack cleanup;
    std::vector<std::shared_ptr<HmApp>> contexts = {fixture.context};
    const absl::Status created = fixture.application.createPipelines(contexts, cleanup);
    expect_equal(
        created.ToString(),
        "FAILED_PRECONDITION: this backend has no browser preview",
        "the factory's refusal is what creating the pipelines returns");
  }

  // The rink map: configured at stage 0 of a Program launch that asks for it, with the preferences the
  // launch was given and no map where the game has none.
  static void CheckRinkMap(const fs::path& games) {
    {
      PipelineSeekAdmissionTestAccess fixture(games, "rink-map");
      fixture.application.stitching_calibration_only_ = FALSE;
      g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", TRUE);
      g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", "large", TRUE);
      g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "lower-left", TRUE);
      const absl::Status status = fixture.Prepare();
      expect(status.ok(), "a Program launch that asks for the rink map is prepared: " + status.ToString());
      expect(asked.size() == 1, "the rink map is configured once, and nothing else is asked: " + joined());
      const std::string configured = asked.empty() ? "" : asked.front();
      expect(
          configured.rfind("ConfigureRinkMiniMap map=no size=3 position=2 reason=", 0) == 0 &&
              configured.size() > std::string("ConfigureRinkMiniMap map=no size=3 position=2 reason=").size(),
          "a game without a reviewed map gets no map, the preferences as given and a reason: " + configured);
    }
    {
      PipelineSeekAdmissionTestAccess fixture(games, "rink-map-off");
      fixture.application.stitching_calibration_only_ = FALSE;
      g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "0", TRUE);
      expect(fixture.Prepare().ok(), "a Program launch without the rink map is prepared");
      expect_equal(joined(), "", "a launch that does not ask for the rink map configures none");
    }
    {
      PipelineSeekAdmissionTestAccess fixture(games, "rink-map-later-stage");
      fixture.application.stitching_calibration_only_ = FALSE;
      fixture.application.current_stage_ = 1;
      g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", TRUE);
      expect(fixture.Prepare().ok(), "a later stage is prepared");
      expect_equal(joined(), "", "a stage after the first configures no rink map");
    }
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE");
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION");
  }

  // A launch that fails after the session was made stops the session, and then destroys it.
  static void CheckTeardownOrder(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "teardown");
    // A player scan's reference in a game without recordings: creating the pipelines ends there, after
    // the session was prepared and before a graph is built.
    static char reference[] = "0";
    fixture.application.stitching_player_scan_reference_ = reference;
    absl::Status created;
    {
      CleanupStack cleanup;
      std::vector<std::shared_ptr<HmApp>> contexts = {fixture.context};
      created = fixture.application.createPipelines(contexts, cleanup);
      expect(!created.ok(), "a player scan of a game without recordings fails before a graph is built");
      expect(given.times == 1 && fixture.Holds(), "the session was made before the launch failed");
      expect_equal(joined(), "", "nothing is asked of the session before the launch's cleanup");
    }
    expect_equal(joined(), "Stop | destroyed", "the launch's cleanup stops the session and then destroys it");
    expect(!fixture.Holds(), "the application holds no session after the cleanup");
    fixture.application.stitching_player_scan_reference_ = nullptr;
  }

  // The capability the application publishes is the session's answer, when the session is the graph's.
  static void CheckCapability(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "capability");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.enabled_sink_types_ = {{NV_DS_SINK_WEBRTC}};
    const GPrintFunc previous = g_set_print_handler(capture);
    // Prepared for topology 5, published under 4: not this graph's session yet.
    printed.clear();
    asked.clear();
    fixture.application.publish_web_preview_capability();
    const std::string early = printed;
    const std::string early_asked = joined();
    fixture.application.inspector_topology_generation_ = 5;
    printed.clear();
    fixture.application.publish_web_preview_capability();
    g_set_print_handler(previous);
    expect_equal(early, "", "a session of another topology publishes nothing");
    expect_equal(early_asked, "", "and is asked for no capability");
    expect_equal(
        record_line("HSTREAM_PREVIEW_PRESENTATION"),
        "{\"stand-in\":true,\"seek\":false,\"rink\":false}",
        "the capability published is the session's own answer");
    expect_equal(joined(), "Capability", "a calibration's preview is asked for its capability and nothing else");

    // The session's topology, another stage: not this graph's session either.
    const GPrintFunc again = g_set_print_handler(capture);
    printed.clear();
    asked.clear();
    fixture.application.current_stage_ = 1;
    fixture.application.publish_web_preview_capability();
    g_set_print_handler(again);
    expect_equal(printed, "", "a session of another stage publishes nothing");
    expect_equal(joined(), "", "and is asked for no capability");
  }

  // A Program graph's capability: the session is given the drawing layers in force, and the states of the
  // drawing, the camera's controls and the scoreboard are published under the session's identity.
  static void CheckProgramCapability(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "capability-program");
    fixture.application.stitching_calibration_only_ = FALSE;
    g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "0", TRUE);
    const absl::Status prepared = fixture.Prepare();
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    expect(prepared.ok(), "a Program session is prepared: " + prepared.ToString());
    fixture.application.enabled_sink_types_ = {{NV_DS_SINK_WEBRTC}};
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.player_drawing_layers_ = 6;
    const Session identity{kRun, 0, 5};
    const GPrintFunc previous = g_set_print_handler(capture);
    printed.clear();
    asked.clear();
    fixture.application.publish_web_preview_capability();
    g_set_print_handler(previous);
    expect_equal(
        joined(),
        "Capability | SetPlayerDrawingLayers 6",
        "a Program graph's session is asked for its capability and given the drawing layers in force");
    expect_equal(
        record_line("HSTREAM_WEB_PLAYER_DRAWING"),
        hm::preview::WebPlayerDrawingReply(
            hm::preview::WebPlayerDrawingRequest{identity, "0", 0, true}, "state", "", 6),
        "the drawing's state is published under the session's identity");
    expect_equal(
        record_line("HSTREAM_WEB_CAMERA_CONTROLS"),
        hm::preview::WebCameraControlsReply(
            hm::preview::WebCameraControlsRequest{identity, "0", {}, false, true},
            "state",
            "",
            hm::tracking::CameraControlValues{}),
        "the camera controls' state is published under the session's identity");
    expect_equal(
        record_line("HSTREAM_WEB_SCOREBOARD"),
        hm::preview::WebScoreboardReply(
            hm::preview::WebScoreboardRequest{identity, "0", "query", ""}, "state", "", std::nullopt),
        "the scoreboard's state is published under the session's identity");
  }

  // What the application answers a rotation's hooks with: whether a rotation's request may run, which it
  // asks the session, and that a rotation is not applied without the session and one graph.
  static void CheckRotationHooks(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "rotation");
    const Session own{kRun, 0, 5};
    const hm::program::RotationControlValues controls;
    const std::set<std::string> changed;
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    expect_equal(
        fixture.application.web_rotation_block_reason(own, true),
        "stale-session",
        "without a session a rotation's request is stale");
    expect_equal(
        fixture.application.apply_web_rotation_controls(controls, changed, std::nullopt).status().ToString(),
        "FAILED_PRECONDITION: Rotation graph is unavailable",
        "without a session no rotation is applied");

    fixture.application.inspector_topology_generation_ = 4;
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    asked.clear();
    expect_equal(fixture.application.web_rotation_block_reason(own, false), "", "a query of the session's may run");
    expect_equal(joined(), "", "a query does not ask the session whether a mutation may run");
    expect_equal(
        fixture.application.web_rotation_block_reason(own, true), "", "a mutation the session does not block may run");
    expect_equal(joined(), "MutationBlockReason", "a mutation asks the session whether it may run");
    block_reason = "preview-paused";
    expect_equal(
        fixture.application.web_rotation_block_reason(own, true),
        "preview-paused",
        "the session's reason blocks a rotation's mutation");
    block_reason.clear();
    session_available = false;
    expect_equal(
        fixture.application.web_rotation_block_reason(own, false),
        "stale-session",
        "a session with no route open makes a request stale");
    session_available = true;
    // The application's stage and topology, and not the session's identity.
    fixture.application.inspector_topology_generation_ = 7;
    expect_equal(
        fixture.application.web_rotation_block_reason(Session{kRun, 0, 7}, false),
        "stale-session",
        "a request that is not of the session's identity is stale");
    fixture.application.inspector_topology_generation_ = 5;

    asked.clear();
    expect_equal(
        fixture.application.apply_web_rotation_controls(controls, changed, std::nullopt).status().ToString(),
        "FAILED_PRECONDITION: Stitcher is unavailable",
        "with the session and one graph a rotation goes on to the stitcher, which a context without a graph has not");
    fixture.application.stage_app_contexts_[0] = {fixture.context, fixture.context};
    expect_equal(
        fixture.application.apply_web_rotation_controls(controls, changed, std::nullopt).status().ToString(),
        "FAILED_PRECONDITION: Rotation graph is unavailable",
        "two graphs take no rotation");
    expect_equal(joined(), "", "a rotation that is not applied asks nothing of the session");
    fixture.application.stage_app_contexts_.clear();
  }

  // The overlay's producer is looked for where a session, a Program window or a Stitched window is there. A
  // context without a graph has none, so looking for it fails.
  static void CheckOverlayProducers(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "producers");
    const std::vector<std::shared_ptr<HmApp>> contexts = {fixture.context};
    expect(
        fixture.application.configure_preview_overlay_producers(contexts).ok(),
        "without a session or a window no overlay producer is looked for");
    fixture.application.ui_preview_window_ids_["source0"] = 1;
    expect(
        fixture.application.configure_preview_overlay_producers(contexts).ok(),
        "a source's window alone looks for no overlay producer");
    fixture.application.ui_preview_window_ids_.clear();
    fixture.application.ui_preview_window_ids_["program"] = 1;
    expect(
        !fixture.application.configure_preview_overlay_producers(contexts).ok(),
        "a Program window looks for the overlay producer");
    fixture.application.ui_preview_window_ids_.clear();
    fixture.application.ui_preview_window_ids_["stitched"] = 1;
    expect(
        !fixture.application.configure_preview_overlay_producers(contexts).ok(),
        "a Stitched window looks for the overlay producer");
    fixture.application.ui_preview_window_ids_.clear();
    expect(fixture.Prepare().ok(), "a session is prepared");
    expect(
        !fixture.application.configure_preview_overlay_producers(contexts).ok(),
        "the browser's session looks for the overlay producer");
  }

  // A request that is not the session's is refused as stale: without a session, and for an identity that is
  // the application's stage and topology and not the session's. One that is the session's goes on.
  static void CheckStaleRequests(const fs::path& games) {
    const struct {
      const char* command;
      const char* record;
      const char* rest;
      const char* next;
    } requests[] = {
        {"web-camera-controls-query", "HSTREAM_WEB_CAMERA_CONTROLS", "", "program-unavailable"},
        {"web-scoreboard", "HSTREAM_WEB_SCOREBOARD", ",\"action\":\"query\"", "program-unavailable"},
        {"web-player-drawing-query", "HSTREAM_WEB_PLAYER_DRAWING", "", "program-unavailable"},
        {"preview-seek", "HSTREAM_PREVIEW_SEEK", ",\"positionNs\":\"0\"", "native-seek-rejected"},
    };
    const auto line = [](const char* command, const char* rest, uint64_t topology) {
      return std::string(command) + " {\"version\":1,\"run\":\"" + kRun + "\",\"stage\":0,\"topology\":\"" +
          std::to_string(topology) + "\",\"requestId\":\"8\"" + rest + "}";
    };
    const auto reason = [](const std::string& reply) {
      const auto at = reply.find("\"reason\":\"");
      return at == std::string::npos ? "(no reason: " + reply + ")"
                                     : reply.substr(at + 10, reply.find('"', at + 10) - at - 10);
    };
    PipelineSeekAdmissionTestAccess fixture(games, "stale");
    fixture.application.inspector_topology_generation_ = 5;
    // A camera request is read against the baseline's controls, which the fixture's empty set is not.
    const auto baseline = hm::baseline_config::load();
    expect(baseline.ok(), "the baseline is read: " + baseline.status().ToString());
    if (baseline.ok()) {
      const auto defaults = hm::tracking::ReadPlaytrackerControlValues(baseline->values);
      expect(defaults.ok(), "the baseline's camera controls are read: " + defaults.status().ToString());
      if (defaults.ok())
        fixture.application.web_camera_defaults_ = *defaults;
    }
    const GPrintFunc previous = g_set_print_handler(capture);
    for (const auto& request : requests) {
      printed.clear();
      fixture.application.handle_runtime_command_line(line(request.command, request.rest, 5));
      expect_equal(
          reason(record_line(request.record)),
          "stale-session",
          std::string(request.command) + " without a session is stale");
    }
    fixture.application.inspector_topology_generation_ = 4;
    expect(fixture.Prepare().ok(), "a session is prepared");
    for (const auto& request : requests) {
      // The session's identity is topology 5. The application is at 7, and so is the request.
      fixture.application.inspector_topology_generation_ = 7;
      printed.clear();
      asked.clear();
      fixture.application.handle_runtime_command_line(line(request.command, request.rest, 7));
      expect_equal(
          reason(record_line(request.record)),
          "stale-session",
          std::string(request.command) + " of another identity than the session's is stale");
      expect_equal(joined(), "", std::string(request.command) + ": a stale request asks nothing of the session");
      // The session's own identity, which is the application's too.
      fixture.application.inspector_topology_generation_ = 5;
      printed.clear();
      fixture.application.handle_runtime_command_line(line(request.command, request.rest, 5));
      expect_equal(
          reason(record_line(request.record)),
          request.next,
          std::string(request.command) + " of the session's identity is not stale");
    }
    g_set_print_handler(previous);
  }

  // A drawing request of a Program graph asks the session whether it may run, and sets the session's layers.
  // The unfenced overlay command is refused where a session is held.
  static void CheckDrawingAndOverlayCommands(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "drawing");
    fixture.application.stitching_calibration_only_ = FALSE;
    g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "0", TRUE);
    const absl::Status prepared = fixture.Prepare();
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    expect(prepared.ok(), "a Program session is prepared: " + prepared.ToString());
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const std::string drawing = std::string("web-player-drawing {\"version\":1,\"run\":\"") + kRun +
        "\",\"stage\":0,\"topology\":\"5\",\"requestId\":\"9\",\"layers\":5}";
    const GPrintFunc previous = g_set_print_handler(capture);
    const GPrintFunc previous_error = g_set_printerr_handler(capture_error);

    printed.clear();
    asked.clear();
    block_reason = "preview-paused";
    const bool blocked = fixture.application.handle_runtime_command_line(drawing);
    const std::string blocked_reply = record_line("HSTREAM_WEB_PLAYER_DRAWING");
    const std::string blocked_asked = joined();
    block_reason.clear();

    printed.clear();
    asked.clear();
    const bool drawn = fixture.application.handle_runtime_command_line(drawing);
    const std::string drawn_reply = record_line("HSTREAM_WEB_PLAYER_DRAWING");
    const std::string drawn_asked = joined();

    printed_errors.clear();
    asked.clear();
    const bool unfenced = fixture.application.handle_runtime_command_line("set-preview-overlays 1 1 0 1");
    const std::string unfenced_errors = printed_errors;
    const std::string unfenced_asked = joined();
    g_set_printerr_handler(previous_error);
    g_set_print_handler(previous);

    expect(!blocked, "a drawing request the session blocks is refused");
    expect(
        blocked_reply.find("\"reason\":\"preview-paused\"") != std::string::npos,
        "the session's reason refuses a drawing request: " + blocked_reply);
    expect_equal(blocked_asked, "MutationBlockReason", "a refused drawing request sets nothing");
    expect(drawn, "a drawing request the session allows is taken");
    expect(
        drawn_reply.find("\"status\":\"applied\"") != std::string::npos &&
            drawn_reply.find("\"layers\":5") != std::string::npos,
        "a drawing request is applied with its layers: " + drawn_reply);
    expect_equal(
        drawn_asked,
        "MutationBlockReason | SetPlayerDrawingLayers 5",
        "a drawing request asks whether it may run and sets the session's layers");
    expect(!unfenced, "the unfenced overlay command is refused where a session is held");
    expect(
        unfenced_errors.find("fenced preview-overlays") != std::string::npos,
        "and says which command a session takes: " + unfenced_errors);
    expect_equal(unfenced_asked, "", "the unfenced overlay command asks nothing of the session");
    fixture.application.stage_app_contexts_.clear();
  }

  // The unfenced overlay command without a session is not refused for a session's sake.
  static void CheckUnfencedOverlayWithoutSession(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "unfenced");
    const GPrintFunc previous = g_set_print_handler(capture);
    const GPrintFunc previous_error = g_set_printerr_handler(capture_error);
    printed.clear();
    printed_errors.clear();
    fixture.application.handle_runtime_command_line("set-preview-overlays 1 1 0 1");
    g_set_printerr_handler(previous_error);
    g_set_print_handler(previous);
    expect(
        printed_errors.find("fenced preview-overlays") == std::string::npos,
        "without a session the unfenced overlay command is not sent to the fenced one: " + printed_errors);
  }

  // When a seek may run: a browser's session makes a WEBRTC sink a local output, and a seek is refused
  // while the session's selected channel is none.
  static void CheckSeekAdmission(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "seek");
    // One file source, one WEBRTC sink and no tracker's capture.
    auto& config = fixture.context->config;
    config.num_source_sub_bins = 1;
    config.multi_source_config[0].enable = TRUE;
    config.multi_source_config[0].type = NV_DS_SOURCE_URI;
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_WEBRTC;
    config.dsplaytracker_config.enable = FALSE;
    fixture.application.enabled_sink_types_ = {{NV_DS_SINK_WEBRTC}};
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    expect(
        !fixture.application.runtime_seek_is_local_render_only(),
        "without a session a WEBRTC sink is no local output, and no seek may run");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    expect(
        fixture.application.runtime_seek_is_local_render_only(),
        "with the browser's session, file sources and a WEBRTC sink may seek");
    const std::string run = fixture.application.web_preview_run_id_;
    fixture.application.web_preview_run_id_.clear();
    expect(
        !fixture.application.runtime_seek_is_local_render_only(),
        "a session without a run's identifier is no browser's session for a seek");
    fixture.application.web_preview_run_id_ = run;

    const GPrintFunc previous = g_set_print_handler(capture);
    printed.clear();
    asked.clear();
    fixture.application.publish_web_preview_capability();
    const std::string capability = record_line("HSTREAM_PREVIEW_PRESENTATION");

    printed.clear();
    asked.clear();
    selected_channel = "none";
    const bool none = fixture.application.seek_runtime(0, 3);
    const std::string none_reply = record_line("HSTREAM_SEEK");
    const std::string none_asked = joined();

    printed.clear();
    asked.clear();
    selected_channel = "program";
    const bool program = fixture.application.seek_runtime(0, 4);
    const std::string program_reply = record_line("HSTREAM_SEEK");
    g_set_print_handler(previous);

    expect_equal(
        capability,
        "{\"stand-in\":true,\"seek\":true,\"rink\":false}",
        "the capability says that a seek may run where the application's own test says so");
    expect(!none, "a seek is refused while no channel is selected");
    expect_equal(none_reply, "status=rejected generation=3 reason=local-render-disabled", "and says why");
    expect_equal(none_asked, "selection", "a seek asks the session for its selected channel");
    expect(!program, "a seek of a context without a graph is refused");
    expect_equal(
        program_reply,
        "status=failed generation=4 reason=pipeline-unavailable",
        "a selected channel lets the seek go on to the graph");
    fixture.application.stage_app_contexts_.clear();
  }

  // The scoreboard selector's phase is published under the session's identity, for the active graph's own
  // cropper. A paused picture a browser names is asked of the session by its sequence.
  static void CheckSelectorPhaseAndPausedPicture(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "phase");
    GstElement* cropper = gst_bin_new("stand-in-cropper");
    GstElement* other = gst_bin_new("another-element");
    const auto phase = [&](GstElement* source) {
      GstMessage* message = gst_message_new_element(
          GST_OBJECT(source),
          gst_structure_new("hstream-operator-selection-phase", "active", G_TYPE_BOOLEAN, TRUE, nullptr));
      printed.clear();
      const gboolean taken = fixture.application.handle_element_message(fixture.context.get(), message);
      gst_message_unref(message);
      expect(taken, "the selector's phase message is taken");
      return record_line("HSTREAM_WEB_SCOREBOARD_SELECTION");
    };
    fixture.context->pipeline.common_elements.hmplaycropper_bin.playcropper = cropper;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const GPrintFunc previous = g_set_print_handler(capture);
    const std::string without_session = phase(cropper);
    expect(fixture.Prepare().ok(), "a session is prepared");
    const std::string published = phase(cropper);
    const std::string from_another = phase(other);
    fixture.application.stage_app_contexts_.clear();
    const std::string not_active = phase(cropper);
    g_set_print_handler(previous);
    fixture.context->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
    gst_object_unref(other);
    gst_object_unref(cropper);
    expect_equal(
        without_session,
        "(no HSTREAM_WEB_SCOREBOARD_SELECTION)",
        "without a session the selector's phase is not published");
    expect_equal(
        published,
        hm::preview::WebScoreboardSelectionPhase(Session{kRun, 0, 5}, true),
        "the selector's phase is published under the session's identity");
    expect_equal(
        from_another,
        "(no HSTREAM_WEB_SCOREBOARD_SELECTION)",
        "a phase of another element than the cropper is not published");
    expect_equal(
        not_active,
        "(no HSTREAM_WEB_SCOREBOARD_SELECTION)",
        "a phase of a graph that is not the active stage's is not published");

    // A paused picture: asked for while the process is paused, in the pause's generation.
    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", games.c_str(), TRUE);
    fixture.application.process_pause_active_ = true;
    fixture.application.process_pause_generation_ = 3;
    asked.clear();
    const bool named =
        fixture.application.publish_paused_layout_frame(3, PipelineApplication::ReceiverRequest{1, 2, 7});
    expect(!named, "a picture the session does not hold is not published");
    expect_equal(joined(), "PausedProgramFrame 7", "a picture a browser names is asked of the session by its sequence");
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  }

  // What a route request, an overlay selection, an overlay query and a drawing selection ask of the session.
  static void CheckCommands(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "commands");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const std::string identity = std::string("\"version\":1,\"run\":\"") + kRun + "\",\"stage\":0,\"topology\":\"5\"";
    const GPrintFunc previous = g_set_print_handler(capture);

    printed.clear();
    asked.clear();
    const bool routed = fixture.application.handle_runtime_command_line(
        "preview-route {" + identity + ",\"requestId\":\"route-1\",\"operation\":\"2\",\"channel\":\"stitched\"}");
    const std::string route_reply = record_line("HSTREAM_PREVIEW_ROUTE");
    const std::string route_asked = joined();

    printed.clear();
    asked.clear();
    const bool selected = fixture.application.handle_runtime_command_line(
        "preview-overlays {" + identity +
        ",\"requestId\":\"overlay-1\",\"generation\":\"3\",\"players\":true,\"play\":false,\"rink\":true}");
    const std::string overlay_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    const std::string overlay_asked = joined();

    printed.clear();
    asked.clear();
    block_reason = "preview-paused";
    const bool blocked = fixture.application.handle_runtime_command_line(
        "preview-overlays {" + identity +
        ",\"requestId\":\"overlay-2\",\"generation\":\"4\",\"players\":false,\"play\":false,\"rink\":false}");
    const std::string blocked_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    const std::string blocked_asked = joined();
    block_reason.clear();

    printed.clear();
    asked.clear();
    refresh_saw_answer = false;
    const bool queried = fixture.application.handle_runtime_command_line(
        "preview-overlays-query {" + identity + ",\"requestId\":\"query-1\"}");
    const std::string query_asked = joined();
    const bool query_answered_first = refresh_saw_answer;

    printed.clear();
    asked.clear();
    const bool drawn = fixture.application.apply_player_drawing_layers(6);
    const std::string drawing_asked = joined();
    g_set_print_handler(previous);

    expect(routed, "a route request is taken");
    expect_equal(route_reply, "{\"stand-in\":\"route-1\"}", "the route's reply is the session's own");
    expect_equal(
        route_asked,
        std::string("Command ") + kRun + "/0/5 route-1 2 stitched",
        "a route request is handed to the session as it was parsed, and nothing else is asked");
    expect(selected, "an overlay selection is taken");
    expect(
        overlay_reply.find("\"requestId\":\"overlay-1\"") != std::string::npos &&
            overlay_reply.find("\"status\":\"applied\"") != std::string::npos,
        "an overlay selection of the session's own identity is applied: " + overlay_reply);
    expect_equal(
        overlay_asked,
        "MutationBlockReason | selection | SetOverlays players=1 play=0 rink=1 generation=3",
        "an overlay selection asks whether it may run, reads the selected channel and sets the overlays");
    expect(blocked, "a blocked overlay selection is answered");
    expect(
        blocked_reply.find("\"reason\":\"preview-paused\"") != std::string::npos,
        "the session's reason refuses a selection: " + blocked_reply);
    expect_equal(blocked_asked, "MutationBlockReason", "a refused selection sets nothing");
    expect(queried, "an overlay query is taken");
    expect_equal(
        query_asked,
        std::string("MutationBlockReason | RefreshOverlayStatus ") + kRun + "/0/5",
        "an overlay query refreshes the status under the request's identity");
    expect(query_answered_first, "an overlay query is answered before the session is asked to refresh");
    expect(drawn, "a drawing selection reaches the session");
    expect_equal(drawing_asked, "SetPlayerDrawingLayers 6", "a drawing selection sets the session's layers");
  }

  // Requests where no session is held: answered, and nothing is asked of a session that is not there.
  static void CheckRequestsWithoutSession(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "no-session");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const std::string identity = std::string("\"version\":1,\"run\":\"") + kRun + "\",\"stage\":0,\"topology\":\"5\"";
    const GPrintFunc previous = g_set_print_handler(capture);
    printed.clear();
    const bool selected = fixture.application.handle_runtime_command_line(
        "preview-overlays {" + identity +
        ",\"requestId\":\"overlay-1\",\"generation\":\"3\",\"players\":true,\"play\":false,\"rink\":true}");
    const std::string selection_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    printed.clear();
    const bool queried = fixture.application.handle_runtime_command_line(
        "preview-overlays-query {" + identity + ",\"requestId\":\"query-1\"}");
    const std::string query_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    printed.clear();
    const bool routed = fixture.application.handle_runtime_command_line(
        "preview-route {" + identity + ",\"requestId\":\"route-1\",\"operation\":\"2\",\"channel\":\"stitched\"}");
    const std::string route_reply = record_line("HSTREAM_PREVIEW_ROUTE");
    g_set_print_handler(previous);
    expect(
        selected && selection_reply.find("\"reason\":\"selectable-preview-unavailable\"") != std::string::npos,
        "without a session an overlay selection is answered as unavailable: " + selection_reply);
    expect(
        queried && query_reply.find("\"reason\":\"selectable-preview-unavailable\"") != std::string::npos,
        "without a session an overlay query is answered as unavailable: " + query_reply);
    expect(
        routed && route_reply.find("selectable-preview-unavailable") != std::string::npos,
        "without a session a route request is answered as unavailable: " + route_reply);
    expect(
        !fixture.application.apply_player_drawing_layers(6),
        "without a session or a desktop sink no drawing layers are applied");
    // A paused picture without a session and without a window: nothing is asked, and nothing is held.
    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", games.c_str(), TRUE);
    fixture.application.process_pause_active_ = true;
    fixture.application.process_pause_generation_ = 3;
    (void)fixture.application.publish_paused_layout_frame(3);
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    expect_equal(joined(), "", "without a session nothing is asked of one");
    // The two calls around a process pause's change of the pipelines' state have nobody to ask.
    fixture.application.pause_web_preview_transport(true);
    fixture.application.pause_web_preview_transport(false);
    expect_equal(joined(), "", "without a session a process pause asks nothing of one");
    // A resume that names its request has nobody to tell.
    fixture.application.acknowledge_web_preview_resume(7, 3);
    expect_equal(joined(), "", "without a session a named resume tells nobody");
    // Stopping a pipeline where no session is held.
    GstElement* pipeline = gst_pipeline_new("never-played");
    fixture.context->pipeline.pipeline = pipeline;
    const absl::Status stopped = fixture.application.stopPipeline(fixture.context);
    fixture.context->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    expect(stopped.ok(), "a pipeline that never played is stopped without a session: " + stopped.ToString());
    fixture.application.stage_app_contexts_.clear();
  }

  // A session that is held: stopping a pipeline stops it; an overlay state that leaves the sinks alone sets
  // no overlays; a paused picture without a browser's request is asked for without a sequence; a process
  // pause tells the session before its pipelines are asked to pause and after, ahead of the paused picture;
  // a process resume tells it of the request it names, before its line, and of nothing when it names none.
  static void CheckStopProducersAndUnnamedPicture(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "held");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    GstElement* pipeline = gst_pipeline_new("never-played");
    fixture.context->pipeline.pipeline = pipeline;
    asked.clear();
    const absl::Status stopped = fixture.application.stopPipeline(fixture.context);
    const std::string stop_asked = joined();
    fixture.context->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    expect(stopped.ok(), "a pipeline that never played is stopped: " + stopped.ToString());
    expect_equal(stop_asked, "Stop", "stopping a pipeline stops the session");

    asked.clear();
    const bool producers_only = fixture.application.apply_preview_overlay_state({true, false, true}, false);
    expect(producers_only, "an overlay state for the producers alone is applied");
    expect_equal(
        joined(), "selection", "an overlay state that leaves the sinks alone sets no overlays of the session");

    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", games.c_str(), TRUE);
    fixture.application.process_pause_active_ = true;
    fixture.application.process_pause_generation_ = 3;
    asked.clear();
    (void)fixture.application.publish_paused_layout_frame(3);
    expect_equal(
        joined(),
        "PausedProgramFrame -",
        "a paused picture nobody named is asked of the session without a sequence");

    // The two calls around a process pause's change of the pipelines' state, by themselves.
    asked.clear();
    fixture.application.pause_web_preview_transport(true);
    fixture.application.pause_web_preview_transport(false);
    expect_equal(
        joined(),
        "BeginProcessPause | FinishProcessPause",
        "a process pause tells the session before its pipelines are asked to pause and after");
    // And as the command makes them. The pipeline here never played, so none is paused: the session is told
    // all the same, and the paused picture is asked for behind both calls. The resume asks nothing.
    pipeline = gst_pipeline_new("never-played");
    fixture.context->pipeline.pipeline = pipeline;
    asked.clear();
    const bool paused = fixture.application.handle_runtime_command_line("process-pause 4");
    const std::string pause_asked = joined();
    asked.clear();
    const bool resumed = fixture.application.handle_runtime_command_line("process-resume 4");
    const std::string resume_asked = joined();
    fixture.context->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    expect(paused && resumed, "a process pause and its resume are taken");
    expect_equal(
        pause_asked,
        "BeginProcessPause | FinishProcessPause | PausedProgramFrame -",
        "the command tells the session around the pause and asks for the paused picture after");
    expect_equal(resume_asked, "", "a process resume asks nothing of the session");

    // A resume that names the request which asked for it: the session is told of that request and of the
    // pause's generation when the pipelines play again, before the line is printed. The line is the one a
    // resume without a name prints, and whatever prints it tells the session.
    pipeline = gst_pipeline_new("never-played");
    fixture.context->pipeline.pipeline = pipeline;
    const GPrintFunc previous = g_set_print_handler(capture);
    const GPrintFunc previous_error = g_set_printerr_handler(capture_error);
    // What a command did: whether it was taken, what it asked of the session, and what it printed.
    const auto command = [&](const std::string& line) {
      printed.clear();
      printed_errors.clear();
      asked.clear();
      acknowledgment_saw_line = true;
      const bool taken = fixture.application.handle_runtime_command_line(line);
      return std::string(taken ? "taken" : "refused") + " [" + joined() + "] " + printed + printed_errors;
    };
    const auto pause = [&](const std::string& generation) {
      const std::string did = command("process-pause " + generation);
      expect(
          did.rfind("taken [BeginProcessPause | FinishProcessPause | PausedProgramFrame -] ", 0) == 0 &&
              did.find("HSTREAM_PROCESS_PAUSE status=prepared generation=" + generation + "\n") != std::string::npos,
          "pause " + generation + " is taken as before: " + did);
    };
    pause("6");
    // What a request's name must be: a decimal that is not zero, of at most twenty digits, and alone.
    for (const char* malformed :
         {"process-resume 6 0",
          "process-resume 6 x7",
          "process-resume 6 7x",
          "process-resume 6 -7",
          "process-resume 6 +7",
          "process-resume 6 7.0",
          "process-resume 6 7 8",
          "process-resume 6 123456789012345678901",
          "process-resume 6 99999999999999999999"}) {
      expect_equal(
          command(malformed),
          "refused [] runtime command failed: process resume names its request as a positive decimal\n",
          std::string("a malformed name is refused and resumes nothing: ") + malformed);
      expect(fixture.application.process_pause_active_, std::string("the pause still stands after ") + malformed);
    }
    // A resume of another generation tells nobody, named or not.
    expect_equal(
        command("process-resume 5 4503599627370495"),
        "refused [] runtime command ignored: stale process pause/resume generation=5\n",
        "a stale resume that names its request tells nobody");
    expect_equal(
        command("process-resume 6 4503599627370495"),
        "taken [AcknowledgeResume request=4503599627370495 generation=6] "
        "HSTREAM_PROCESS_PAUSE status=resumed generation=6\n",
        "a resume that names its request tells the session of it once");
    expect(!acknowledgment_saw_line, "the session is told before the resumed line is printed");
    expect(!fixture.application.process_pause_active_, "the named resume ended the pause");
    // The generation that resumed answers again, as it always did: the line and the session alike.
    expect_equal(
        command("process-resume 6 12"),
        "taken [AcknowledgeResume request=12 generation=6] HSTREAM_PROCESS_PAUSE status=resumed generation=6\n",
        "a repeated resume prints its line again and tells the session of the request it names");
    expect_equal(
        command("process-resume 6"),
        "taken [] HSTREAM_PROCESS_PAUSE status=resumed generation=6\n",
        "and without a name it tells nobody");
    // A pause never names anybody: a second token is refused as it always was.
    expect_equal(
        command("process-pause 7 8"),
        "refused [] runtime command failed: process pause/resume requires a positive generation\n",
        "a pause with a second token is refused");
    // The largest name there is, between spaces and a tab.
    pause("8");
    expect_equal(
        command("process-resume 8 \t 18446744073709551615"),
        "taken [AcknowledgeResume request=18446744073709551615 generation=8] "
        "HSTREAM_PROCESS_PAUSE status=resumed generation=8\n",
        "the largest request is named whole");
    // During a reconstruction nobody is told: the session is being replaced.
    pause("9");
    fixture.application.pipeline_recreation_active_.store(true);
    const std::string rebuilding = command("process-resume 9 77");
    fixture.application.pipeline_recreation_active_.store(false);
    expect_equal(
        rebuilding,
        "taken [] HSTREAM_PROCESS_PAUSE status=resumed generation=9\n",
        "during a reconstruction a named resume tells nobody and resumes all the same");
    g_set_printerr_handler(previous_error);
    g_set_print_handler(previous);
    fixture.context->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    fixture.application.stage_app_contexts_.clear();
  }

  // During a reconstruction, and under a session that is not available: an overlay request is answered as
  // unavailable, and a query refreshes nothing.
  static void CheckReconstructionAndUnavailableSession(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "reconstruction");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const std::string identity = std::string("\"version\":1,\"run\":\"") + kRun + "\",\"stage\":0,\"topology\":\"5\"";
    const std::string selection = "preview-overlays {" + identity +
        ",\"requestId\":\"overlay-1\",\"generation\":\"3\",\"players\":true,\"play\":false,\"rink\":true}";
    const GPrintFunc previous = g_set_print_handler(capture);
    fixture.application.pipeline_recreation_active_.store(true);
    printed.clear();
    asked.clear();
    fixture.application.handle_runtime_command_line(selection);
    const std::string rebuilding_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    const std::string rebuilding_asked = joined();
    printed.clear();
    asked.clear();
    fixture.application.handle_runtime_command_line(
        "preview-overlays-query {" + identity + ",\"requestId\":\"query-1\"}");
    const std::string rebuilding_query_asked = joined();
    asked.clear();
    fixture.application.pause_web_preview_transport(true);
    fixture.application.pause_web_preview_transport(false);
    const std::string rebuilding_pause_asked = joined();
    fixture.application.pipeline_recreation_active_.store(false);

    session_available = false;
    printed.clear();
    asked.clear();
    fixture.application.handle_runtime_command_line(selection);
    const std::string unavailable_reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    const std::string unavailable_asked = joined();
    session_available = true;
    g_set_print_handler(previous);
    expect(
        rebuilding_reply.find("\"reason\":\"selectable-preview-unavailable\"") != std::string::npos,
        "during a reconstruction an overlay selection is answered as unavailable: " + rebuilding_reply);
    expect_equal(rebuilding_asked, "", "during a reconstruction a selection asks nothing of the session");
    expect_equal(rebuilding_query_asked, "", "during a reconstruction a query refreshes no status");
    expect_equal(rebuilding_pause_asked, "", "during a reconstruction a process pause asks nothing of the session");
    expect(
        unavailable_reply.find("\"reason\":\"selectable-preview-unavailable\"") != std::string::npos,
        "a session that is not available answers a selection as unavailable: " + unavailable_reply);
    expect_equal(unavailable_asked, "MutationBlockReason", "and sets no overlays");
    fixture.application.stage_app_contexts_.clear();
  }

  // A request of the session's own identity while the application is at another stage is stale.
  static void CheckRequestsAtAnotherStage(const fs::path& games) {
    const struct {
      const char* command;
      const char* record;
      const char* rest;
    } requests[] = {
        {"web-camera-controls-query", "HSTREAM_WEB_CAMERA_CONTROLS", ""},
        {"web-scoreboard", "HSTREAM_WEB_SCOREBOARD", ",\"action\":\"query\""},
        {"web-player-drawing-query", "HSTREAM_WEB_PLAYER_DRAWING", ""},
        {"preview-seek", "HSTREAM_PREVIEW_SEEK", ",\"positionNs\":\"0\""},
    };
    PipelineSeekAdmissionTestAccess fixture(games, "another-stage");
    const auto baseline = hm::baseline_config::load();
    expect(baseline.ok(), "the baseline is read: " + baseline.status().ToString());
    if (baseline.ok()) {
      const auto defaults = hm::tracking::ReadPlaytrackerControlValues(baseline->values);
      if (defaults.ok())
        fixture.application.web_camera_defaults_ = *defaults;
    }
    // The session's identity is stage 0 and topology 5. The application goes on to stage 1.
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.current_stage_ = 1;
    const GPrintFunc previous = g_set_print_handler(capture);
    for (const auto& request : requests) {
      printed.clear();
      asked.clear();
      fixture.application.handle_runtime_command_line(
          std::string(request.command) + " {\"version\":1,\"run\":\"" + kRun +
          "\",\"stage\":0,\"topology\":\"5\",\"requestId\":\"8\"" + request.rest + "}");
      const std::string reply = record_line(request.record);
      expect(
          reply.find("\"reason\":\"stale-session\"") != std::string::npos,
          std::string(request.command) + " of the session's identity is stale at another stage: " + reply);
      expect_equal(joined(), "", std::string(request.command) + ": at another stage nothing is asked of the session");
    }
    g_set_print_handler(previous);
  }

  // A camera change of a Program graph asks the session whether it may run, and is refused with its reason.
  static void CheckBlockedCameraChange(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "camera-change");
    fixture.application.stitching_calibration_only_ = FALSE;
    g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "0", TRUE);
    const absl::Status prepared = fixture.Prepare();
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    expect(prepared.ok(), "a Program session is prepared: " + prepared.ToString());
    fixture.application.inspector_topology_generation_ = 5;
    const auto baseline = hm::baseline_config::load();
    expect(baseline.ok(), "the baseline is read: " + baseline.status().ToString());
    if (!baseline.ok())
      return;
    const auto defaults = hm::tracking::ReadPlaytrackerControlValues(baseline->values);
    expect(defaults.ok(), "the baseline's camera controls are read: " + defaults.status().ToString());
    if (!defaults.ok())
      return;
    fixture.application.web_camera_defaults_ = *defaults;
    fixture.application.web_camera_controls_ = *defaults;
    // A request gives a control as a whole number, all but the oversized player's percentage, which has a
    // range of its own: the first other control whose baseline value is whole, asked for at that value.
    std::string control;
    for (const auto& [id, value] : *defaults)
      if (id != "Oversized_Player_Percent" && value == static_cast<double>(static_cast<long long>(value))) {
        control = "\"" + id + "\":" + std::to_string(static_cast<long long>(value));
        break;
      }
    expect(!control.empty(), "the baseline has a whole-numbered camera control");
    const std::string change = std::string("web-camera-controls {\"version\":1,\"run\":\"") + kRun +
        "\",\"stage\":0,\"topology\":\"5\",\"requestId\":\"9\",\"controls\":{" + control +
        "},\"forceAllTargets\":false}";
    const GPrintFunc previous = g_set_print_handler(capture);
    const GPrintFunc previous_error = g_set_printerr_handler(capture_error);
    printed.clear();
    printed_errors.clear();
    asked.clear();
    block_reason = "preview-paused";
    const bool taken = fixture.application.handle_runtime_command_line(change);
    block_reason.clear();
    g_set_printerr_handler(previous_error);
    g_set_print_handler(previous);
    const std::string reply = record_line("HSTREAM_WEB_CAMERA_CONTROLS");
    expect(!taken, "a camera change the session blocks is refused: " + printed_errors);
    expect(
        reply.find("\"reason\":\"preview-paused\"") != std::string::npos,
        "the session's reason refuses a camera change: " + reply);
    expect_equal(joined(), "MutationBlockReason", "a camera change asks the session whether it may run");
  }

  // An overlay query of another identity than the session's: answered as stale, and the session is asked to
  // refresh all the same, under the query's identity and not its own, after the answer was printed. What a
  // session does with an identity that is not its own is the session's (BrowserSession.h).
  static void CheckStaleOverlayQuery(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "stale-query");
    expect(fixture.Prepare().ok(), "a session is prepared");
    fixture.application.inspector_topology_generation_ = 5;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    const GPrintFunc previous = g_set_print_handler(capture);
    printed.clear();
    asked.clear();
    refresh_saw_answer = false;
    fixture.application.handle_runtime_command_line(
        std::string("preview-overlays-query {\"version\":1,\"run\":\"") + kRun +
        "\",\"stage\":0,\"topology\":\"6\",\"requestId\":\"query-2\"}");
    const std::string reply = record_line("HSTREAM_PREVIEW_OVERLAY_STATE");
    g_set_print_handler(previous);
    expect(
        reply.find("\"reason\":\"stale-session\"") != std::string::npos,
        "a query of another topology is stale: " + reply);
    expect_equal(
        joined(),
        std::string("MutationBlockReason | RefreshOverlayStatus ") + kRun + "/0/6",
        "the session is asked to refresh under the query's own identity");
    expect(refresh_saw_answer, "the session is asked to refresh after the query's answer was printed");
    fixture.application.stage_app_contexts_.clear();
  }

  // A seek where no session is held and the output is a local render sink: it goes on to the graph.
  static void CheckLocalSeekWithoutSession(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "local-seek");
    auto& config = fixture.context->config;
    config.num_source_sub_bins = 1;
    config.multi_source_config[0].enable = TRUE;
    config.multi_source_config[0].type = NV_DS_SOURCE_URI;
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_DRM;
    config.dsplaytracker_config.enable = FALSE;
    fixture.application.enabled_sink_types_ = {{NV_DS_SINK_RENDER_DRM}};
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    expect(
        fixture.application.runtime_seek_is_local_render_only(),
        "a render sink is a local output where no session is held");
    const GPrintFunc previous = g_set_print_handler(capture);
    printed.clear();
    const bool sought = fixture.application.seek_runtime(0, 6);
    const std::string reply = record_line("HSTREAM_SEEK");
    g_set_print_handler(previous);
    expect(!sought, "a seek of a context without a graph is refused");
    expect_equal(
        reply,
        "status=failed generation=6 reason=pipeline-unavailable",
        "without a session a local seek goes on to the graph");
    fixture.application.stage_app_contexts_.clear();
  }

  // A scoreboard change of a Program graph asks the session whether it may run: refused with the session's
  // reason and nothing set; allowed, it sets the cropper's position.
  static void CheckScoreboardChange(const fs::path& games) {
    PipelineSeekAdmissionTestAccess fixture(games, "scoreboard-change");
    fixture.application.stitching_calibration_only_ = FALSE;
    g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "0", TRUE);
    const absl::Status prepared = fixture.Prepare();
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    expect(prepared.ok(), "a Program session is prepared: " + prepared.ToString());
    fixture.application.inspector_topology_generation_ = 5;
    GstElement* pipeline = gst_pipeline_new("cropper-alone");
    GstElement* cropper = GST_ELEMENT(g_object_new(stand_in_cropper_get_type(), "name", "playcropper0", nullptr));
    gst_bin_add(GST_BIN(pipeline), cropper);
    fixture.context->pipeline.pipeline = pipeline;
    fixture.application.stage_app_contexts_[0] = {fixture.context};
    cropper_position = "upper-left";
    const std::string change = std::string("web-scoreboard {\"version\":1,\"run\":\"") + kRun +
        "\",\"stage\":0,\"topology\":\"5\",\"requestId\":\"9\",\"action\":\"position\",\"position\":\"upper-right\"}";
    const GPrintFunc previous = g_set_print_handler(capture);
    const GPrintFunc previous_error = g_set_printerr_handler(capture_error);
    printed.clear();
    asked.clear();
    block_reason = "preview-paused";
    const bool blocked = fixture.application.handle_runtime_command_line(change);
    const std::string blocked_reply = record_line("HSTREAM_WEB_SCOREBOARD");
    const std::string blocked_asked = joined();
    const std::string blocked_position = cropper_position;
    block_reason.clear();
    printed.clear();
    printed_errors.clear();
    asked.clear();
    const bool allowed = fixture.application.handle_runtime_command_line(change);
    const std::string allowed_reply = record_line("HSTREAM_WEB_SCOREBOARD");
    const std::string allowed_asked = joined();
    const std::string allowed_position = cropper_position;
    const std::string allowed_errors = printed_errors;
    g_set_printerr_handler(previous_error);
    g_set_print_handler(previous);
    fixture.application.stage_app_contexts_.clear();
    fixture.context->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    expect(!blocked, "a scoreboard change the session blocks is refused");
    expect(
        blocked_reply.find("\"reason\":\"preview-paused\"") != std::string::npos,
        "the session's reason refuses a scoreboard change: " + blocked_reply);
    expect_equal(blocked_asked, "MutationBlockReason", "a scoreboard change asks the session whether it may run");
    expect_equal(blocked_position, "upper-left", "a refused scoreboard change sets nothing");
    expect(allowed, "a scoreboard change the session allows is taken: " + allowed_errors);
    expect(
        allowed_reply.find("\"status\":\"applied\"") != std::string::npos,
        "a scoreboard change the session allows is applied: " + allowed_reply);
    expect_equal(allowed_position, "upper-right", "an allowed scoreboard change reaches the cropper");
    expect_equal(allowed_asked, "MutationBlockReason", "an allowed change asks the session once");
  }
};

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("browser-session-" + std::to_string(getpid()));
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  // The game's root, the account's settings and the run's scratch are the test's own.
  if (!g_setenv("HM_GAME_DIR", games.c_str(), TRUE) || !g_setenv("HOME", home.c_str(), TRUE) ||
      !g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE) ||
      !g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE)) {
    std::cerr << "Could not set the test's environment\n";
    return 1;
  }
  g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE");
  g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION");

  // A case that ends in an exception is a failed expectation, and the cases after it still run.
  const std::pair<const char*, void (*)(const fs::path&)> cases[] = {
      {"the factory's arguments", &PipelineSeekAdmissionTestAccess::CheckFactoryArguments},
      {"the factory's refusal", &PipelineSeekAdmissionTestAccess::CheckFactoryRefusal},
      {"the rink map", &PipelineSeekAdmissionTestAccess::CheckRinkMap},
      {"the teardown's order", &PipelineSeekAdmissionTestAccess::CheckTeardownOrder},
      {"the capability", &PipelineSeekAdmissionTestAccess::CheckCapability},
      {"a Program graph's capability", &PipelineSeekAdmissionTestAccess::CheckProgramCapability},
      {"the commands", &PipelineSeekAdmissionTestAccess::CheckCommands},
      {"the rotation's hooks", &PipelineSeekAdmissionTestAccess::CheckRotationHooks},
      {"the overlay's producers", &PipelineSeekAdmissionTestAccess::CheckOverlayProducers},
      {"stale requests", &PipelineSeekAdmissionTestAccess::CheckStaleRequests},
      {"the drawing and overlay commands", &PipelineSeekAdmissionTestAccess::CheckDrawingAndOverlayCommands},
      {"the unfenced overlay command", &PipelineSeekAdmissionTestAccess::CheckUnfencedOverlayWithoutSession},
      {"when a seek may run", &PipelineSeekAdmissionTestAccess::CheckSeekAdmission},
      {"the selector's phase and a paused picture",
       &PipelineSeekAdmissionTestAccess::CheckSelectorPhaseAndPausedPicture},
      {"requests without a session", &PipelineSeekAdmissionTestAccess::CheckRequestsWithoutSession},
      {"a stop, the producers alone and a picture nobody named",
       &PipelineSeekAdmissionTestAccess::CheckStopProducersAndUnnamedPicture},
      {"a reconstruction and a session that is not available",
       &PipelineSeekAdmissionTestAccess::CheckReconstructionAndUnavailableSession},
      {"requests at another stage", &PipelineSeekAdmissionTestAccess::CheckRequestsAtAnotherStage},
      {"a camera change the session blocks", &PipelineSeekAdmissionTestAccess::CheckBlockedCameraChange},
      {"an overlay query of another identity", &PipelineSeekAdmissionTestAccess::CheckStaleOverlayQuery},
      {"a local seek without a session", &PipelineSeekAdmissionTestAccess::CheckLocalSeekWithoutSession},
      {"a scoreboard change", &PipelineSeekAdmissionTestAccess::CheckScoreboardChange},
  };
  for (const auto& [name, check] : cases) {
    try {
      check(games);
    } catch (const std::exception& error) {
      expect(false, std::string(name) + " ended in an exception: " + error.what());
    } catch (...) {
      expect(false, std::string(name) + " ended in an exception");
    }
  }

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "browser session, the application's side: " << checks << " checks hold\n";
  return 0;
}
