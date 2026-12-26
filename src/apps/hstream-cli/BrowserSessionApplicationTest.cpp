// The application with another side of the browser session's seam.
//
// PipelineApp.cpp holds the browser's preview session through BrowserSession.h and gets it from that
// header's factory. This test is the other side: the factory below is the one the application is linked
// with here, and the session it gives is a stand-in that writes down what it is asked. It holds what the
// application hands the factory (its graph, the configuration its configurator resolved, the run with the
// stage and the next topology, the channel it retained, the game's directory); that a refusal of the
// factory's is the launch's own status and leaves no session; when the rink map is configured, with what;
// that the capability the application publishes is the session's answer, under the session's identity;
// that a launch that fails after the session was made stops the session before it destroys it; and what a
// route request, an overlay selection, an overlay query and a drawing selection ask of the session.
//
// The application's test library holds NVIDIA's side of the factory too. The definition below is the
// program's own and is found first, as the seam functions of application_limit_length_test are. The first
// check fails if it was not the one called.
//
// No graph is built: what the application asks of a session around a graph (attaching it, a seek's four
// steps, a rotation, a paused picture) takes a pipeline on the GPU.
//
// It also holds, where it is compiled, that PipelineApp.h defines none of NVIDIA's session's types.
//
// As in PipelineApp.cpp, consume GLX before PipelineApp.h undefines X11 Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "src/apps/hstream-cli/BrowserSession.h"

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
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

// What the stand-in sessions were asked, in order, and what they answer.
std::vector<std::string> asked;
std::string block_reason;
bool session_available = true;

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
    return "program";
  }
  std::optional<hm::preview::PacketFrame> PausedProgramFrame(std::optional<uint64_t>) const override {
    asked.push_back("PausedProgramFrame");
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
    const bool queried = fixture.application.handle_runtime_command_line(
        "preview-overlays-query {" + identity + ",\"requestId\":\"query-1\"}");
    const std::string query_asked = joined();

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
    expect(drawn, "a drawing selection reaches the session");
    expect_equal(drawing_asked, "SetPlayerDrawingLayers 6", "a drawing selection sets the session's layers");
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
      {"the commands", &PipelineSeekAdmissionTestAccess::CheckCommands},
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
