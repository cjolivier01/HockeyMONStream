// The application asks its seams where it once said a backend's words itself, with sides that are the test's own.
//
// Three places of PipelineApp.cpp held what only NVIDIA's build means, in strings that a compiler does not read:
// two properties of NVIDIA's detector in createMainLoop, the variable NVIDIA's sink bin reads in run, and the
// words run introduces its options with. Each asks a seam now: ModelPreparation.h for the detector's device,
// deepstream_sinks.h for the sink a window is given, BackendIdentity.h for the summary. On NVIDIA no launch
// can tell whether the file asks or says the words again itself, because NVIDIA's answers are those words. So
// this test is the backend at the three places: the definitions at the end of this file are the sides the
// application is linked with here, each writes down what it was asked with, and the device's check answers
// what a case sets.
//
// The application's library holds NVIDIA's sides too. The definitions here are the program's own and come
// first, as in application_preview_calls_test; each part fails unless they were the ones asked.
//
// It needs no GPU, no display and no plugin, and it does not start CUDA: the question createMainLoop asks of
// the device before it pauses a pipeline is answered here too, and GStreamer is given no plugin to scan. The
// summary's part runs in a process of its own, because GLib ends the process that is asked for help.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/BackendIdentity.h"
#include "src/apps/hstream-cli/ModelPreparation.h"

#include <glib.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Contexts = std::vector<std::shared_ptr<HmApp>>;

const char* const kSummary = "what this test's side of the identity says the program is";
const char* const kHelpChild = "--the-summary-in-a-process-of-its-own";

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

// Every question in the order it was asked, with what it was handed.
struct Asked {
  std::string what;
  // The device's check: the context, the set it was handed and what the set held then.
  const _AppCtx* context{nullptr};
  const std::set<unsigned>* set{nullptr};
  std::set<unsigned> held;
  // The sink for a window: the id. The version: whether with its dependencies.
  gint64 window{0};
  bool with_dependencies{false};
  // What each watched pipeline's state was when the question came.
  std::vector<GstState> states;
};
std::vector<Asked> asked;
const Contexts* watched = nullptr;

// What the device's check answers: the call that fails, counted from 0 within a case, or none.
int refuse_at = -1;
int checks_in_case = 0;
// What a passing check adds to the set it is handed, as a side does with a device that passed.
unsigned next_device = 100;

Asked now(std::string what) {
  Asked entry;
  entry.what = std::move(what);
  if (watched) {
    for (const auto& context : *watched) {
      GstState state = GST_STATE_VOID_PENDING;
      if (context && context->pipeline.pipeline)
        gst_element_get_state(context->pipeline.pipeline, &state, nullptr, 0);
      entry.states.push_back(state);
    }
  }
  return entry;
}

std::string order() {
  std::string text;
  for (const Asked& entry : asked)
    text += (text.empty() ? "" : " ") + entry.what;
  return text;
}

std::string repeated(const std::string& word, int count) {
  std::string text;
  for (int index = 0; index < count; ++index)
    text += (text.empty() ? "" : " ") + word;
  return text;
}

// A preview that writes down the three questions of a stage's windows and answers the others with nothing.
class WrittenDown final : public hm::application::Preview {
 public:
  absl::Status Build(const Contexts&, bool, bool) override {
    asked.push_back(now("Build"));
    return absl::OkStatus();
  }
  GstElement* CaptureProgramSink(const Contexts&, bool& release_sink) override {
    asked.push_back(now("CaptureProgramSink"));
    release_sink = false;
    return nullptr;
  }
  GstElement* CaptureSourceSink(const Contexts&, guint64) override {
    asked.push_back(now("CaptureSourceSink"));
    return nullptr;
  }
  size_t GiveRenderSinksWindow(const Contexts&, guint64) override {
    asked.push_back(now("GiveRenderSinksWindow"));
    return 0;
  }
  absl::Status OpenWindows(const Contexts&) override {
    asked.push_back(now("OpenWindows"));
    return absl::OkStatus();
  }
  void MakeWindows(const Contexts&, guint, std::map<int, guintptr>&, const std::shared_ptr<std::set<guintptr>>&)
      override {
    asked.push_back(now("MakeWindows"));
  }
  void EndWindows(long, const std::shared_ptr<std::set<guintptr>>&) override {
    asked.push_back(now("EndWindows"));
  }
};

struct Games {
  fs::path root;
  int made{0};
};

// Contexts with their game's configuration loaded and a pipeline with no element in it.
Contexts make_contexts(Games& games, int count, std::vector<GstElement*>& pipelines) {
  Contexts contexts;
  for (int index = 0; index < count; ++index) {
    const std::string game = "game-" + std::to_string(games.made++);
    fs::create_directories(games.root / game / "_hockeymon");
    auto context = std::make_shared<HmApp>(game, "", 0);
    const absl::Status loaded = context->load_config();
    expect(loaded.ok(), game + ": the game's configuration loads: " + loaded.ToString());
    context->index = static_cast<guint>(index);
    pipelines.push_back(gst_pipeline_new(game.c_str()));
    context->pipeline.pipeline = pipelines.back();
    contexts.push_back(std::move(context));
  }
  return contexts;
}

void release(Contexts& contexts, std::vector<GstElement*>& pipelines) {
  for (size_t index = 0; index < pipelines.size(); ++index) {
    contexts[index]->pipeline.pipeline = nullptr;
    gst_element_set_state(pipelines[index], GST_STATE_NULL);
    gst_object_unref(pipelines[index]);
  }
  pipelines.clear();
}

// One stage of `application` over `count` new contexts: createMainLoop, then the stage's cleanup. Returns
// the questions asked before the cleanup's, with the status in `status` and, in `left`, the state
// createMainLoop left each pipeline in. `refuse` is the check that fails.
std::vector<Asked> stage(
    PipelineApplication& application,
    Games& games,
    int count,
    int refuse,
    absl::Status& status,
    std::string& ended,
    std::vector<GstState>* left = nullptr) {
  g_unsetenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION");
  std::vector<GstElement*> pipelines;
  Contexts contexts = make_contexts(games, count, pipelines);
  asked.clear();
  watched = &contexts;
  refuse_at = refuse;
  checks_in_case = 0;
  std::vector<Asked> before;
  std::vector<const _AppCtx*> expected;
  for (const auto& context : contexts)
    expected.push_back(context.get());
  {
    std::map<int, guintptr> windows;
    CleanupStack cleanup;
    status = application.createMainLoop(contexts, windows, cleanup);
    before = asked;
    if (left)
      *left = now("left").states;
    asked.clear();
  }
  ended = order();
  watched = nullptr;
  refuse_at = -1;
  // Each check was handed the stage's own context of its turn.
  size_t turn = 0;
  for (const Asked& entry : before) {
    if (entry.what != "CheckDetectorDevice")
      continue;
    expect(
        turn < expected.size() && entry.context == expected[turn],
        "check " + std::to_string(turn) + " of " + std::to_string(count) +
            " is handed the stage's context of its turn");
    ++turn;
  }
  asked.clear();
  release(contexts, pipelines);
  return before;
}

std::string names(const std::vector<Asked>& entries) {
  std::string text;
  for (const Asked& entry : entries)
    text += (text.empty() ? "" : " ") + entry.what;
  return text;
}

std::string members(const std::set<unsigned>& set) {
  std::string text = "{";
  for (const unsigned member : set)
    text += (text.size() > 1 ? "," : "") + std::to_string(member);
  return text + "}";
}

// createMainLoop: the device's check for every context of the stage, in order, with the application's own
// set, after the stage's cleanup is armed and before the windows are opened or a pipeline is paused.
void main_loop_checks_each_detector(Games& games) {
  for (const int count : {1, 2, 3}) {
    const std::string name = "createMainLoop with " + std::to_string(count) + " contexts";
    PipelineApplication application;
    absl::Status status;
    std::string ended;
    std::vector<GstState> left;
    next_device = 100;
    const std::vector<Asked> before = stage(application, games, count, /*refuse=*/-1, status, ended, &left);
    expect(status.ok(), name + " succeeds: " + status.ToString());
    // The pause that the checks come before does happen: this test's device is not an integrated one.
    for (size_t pipeline = 0; pipeline < left.size(); ++pipeline)
      expect(
          left[pipeline] == GST_STATE_PAUSED,
          name + ": createMainLoop leaves pipeline " + std::to_string(pipeline) + " paused, and it is " +
              gst_element_state_get_name(left[pipeline]));
    const std::string wanted =
        repeated("CheckDetectorDevice", count) + " OpenWindows " + repeated("MakeWindows", count);
    expect(names(before) == wanted, name + ": the questions are " + wanted + ", and were: " + names(before));
    if (names(before) != wanted)
      continue;
    for (int index = 0; index < count; ++index) {
      const Asked& entry = before[static_cast<size_t>(index)];
      const std::string which = name + ": the check for context " + std::to_string(index);
      expect(entry.set != nullptr && entry.set == before[0].set, which + " is handed the same set as the first");
      // What the checks before it added is there: the side's own additions, and nothing else.
      std::set<unsigned> wanted_held;
      for (int earlier = 0; earlier < index; ++earlier)
        wanted_held.insert(100 + static_cast<unsigned>(earlier));
      expect(
          entry.held == wanted_held,
          which + " is handed the set as the checks before it left it: " + members(entry.held) + ", wanted " +
              members(wanted_held));
      for (size_t pipeline = 0; pipeline < entry.states.size(); ++pipeline)
        expect(
            entry.states[pipeline] == GST_STATE_NULL,
            which + " comes before any pipeline is paused: pipeline " + std::to_string(pipeline) + " is " +
                gst_element_state_get_name(entry.states[pipeline]));
    }
    expect(ended == "EndWindows", name + ": the stage's cleanup ends the windows once, and asked: " + ended);
  }
}

// The set is the application's: a second stage of one application is handed what the first one's checks
// left, and another application starts with none.
void the_set_is_the_applications(Games& games) {
  next_device = 100;
  const std::set<unsigned>* first_set = nullptr;
  {
    PipelineApplication application;
    absl::Status status;
    std::string ended;
    std::vector<Asked> before = stage(application, games, 2, /*refuse=*/-1, status, ended);
    expect(status.ok() && before.size() >= 2, "the first stage of two contexts succeeds: " + status.ToString());
    if (before.size() >= 2)
      first_set = before[0].set;
    before = stage(application, games, 1, /*refuse=*/-1, status, ended);
    expect(status.ok() && !before.empty(), "the second stage of the same application succeeds: " + status.ToString());
    if (!before.empty() && before[0].what == "CheckDetectorDevice") {
      expect(before[0].set == first_set, "the second stage is handed the set the first was");
      expect(
          before[0].held == std::set<unsigned>({100, 101}),
          "and it holds what the first stage's checks left: " + members(before[0].held));
    } else {
      expect(false, "the second stage asks the check first, and asked: " + names(before));
    }
  }
  PipelineApplication another;
  absl::Status status;
  std::string ended;
  const std::vector<Asked> before = stage(another, games, 1, /*refuse=*/-1, status, ended);
  expect(
      !before.empty() && before[0].what == "CheckDetectorDevice" && before[0].held.empty(),
      "another application's first check is handed an empty set: " +
          (before.empty() ? std::string("nothing asked") : members(before[0].held)));
}

// A check that fails is createMainLoop's status: no later context is asked, no window is opened and no
// pipeline is paused, and the stage's cleanup, which was armed before the checks, still ends the windows.
void a_failed_check_ends_the_stage(Games& games) {
  for (const int refuse : {0, 1, 2}) {
    const std::string name = "the check that fails is number " + std::to_string(refuse) + " of 3";
    PipelineApplication application;
    absl::Status status;
    std::string ended;
    next_device = 100;
    std::vector<GstState> left;
    const std::vector<Asked> before = stage(application, games, 3, refuse, status, ended, &left);
    expect(
        absl::IsFailedPrecondition(status) &&
            status.message() == "this test's device refuses detector " + std::to_string(refuse),
        name + ": the check's status is createMainLoop's: " + status.ToString());
    for (size_t pipeline = 0; pipeline < left.size(); ++pipeline)
      expect(
          left[pipeline] == GST_STATE_NULL,
          name + ": no pipeline is paused: pipeline " + std::to_string(pipeline) + " is " +
              gst_element_state_get_name(left[pipeline]));
    const std::string wanted = repeated("CheckDetectorDevice", refuse + 1);
    expect(names(before) == wanted, name + ": nothing is asked after it; wanted " + wanted + ", was: " + names(before));
    expect(ended == "EndWindows", name + ": the stage's cleanup ends the windows once, and asked: " + ended);
    // The checks that passed before it left their devices in the application's set.
    if (!before.empty())
      expect(
          before.back().held.size() == static_cast<size_t>(refuse),
          name + ": the failing check is handed the " + std::to_string(refuse) +
              " devices that passed before it: " + members(before.back().held));
  }
}

// What run comes to with `arguments` after the program's name, and what it asked on the way.
absl::Status launch(std::vector<std::string> arguments) {
  arguments.insert(arguments.begin(), "test");
  std::vector<char*> argv;
  for (std::string& argument : arguments)
    argv.push_back(argument.data());
  argv.push_back(nullptr);
  asked.clear();
  watched = nullptr;
  PipelineApplication application;
  return application.run(static_cast<int>(arguments.size()), argv.data());
}

// run: the launch's window goes to the sinks seam as the command line gave it, once, whatever it is, where
// the variable was set before: after the command line's own refusals and before the version is answered.
void run_hands_the_window_to_the_sinks() {
  const struct {
    const char* option;
    gint64 window;
  } cases[] = {
      {nullptr, 0},
      {"--render-window-id=1234", 1234},
      {"--render-window-id=0", 0},
      // An X11 id is 32 bits wide; the option is 64, and the seam is handed all of it.
      {"--render-window-id=4294967296123", G_GINT64_CONSTANT(4294967296123)},
      {"--render-window-id=-7", -7},
  };
  for (const auto& item : cases) {
    const std::string name = std::string("a launch with ") + (item.option ? item.option : "no window");
    std::vector<std::string> arguments;
    if (item.option)
      arguments.push_back(item.option);
    arguments.push_back("--version");
    const absl::Status status = launch(arguments);
    expect(status.ok(), name + " that asks for the version succeeds: " + status.ToString());
    expect(
        order() == "prefer_render_sink_for_window PrintVersion",
        name + ": the sinks seam is asked once, before the version is answered, and the order was: " + order());
    if (!asked.empty() && asked[0].what == "prefer_render_sink_for_window")
      expect(
          asked[0].window == item.window,
          name + ": the seam is handed " + std::to_string(item.window) + ", and was handed " +
              std::to_string(asked[0].window));
    if (asked.size() == 2)
      expect(!asked[1].with_dependencies, name + ": the version is asked for without its dependencies");
  }
  // A command line the application refuses before that place asks nothing of the sinks.
  const absl::Status refused =
      launch({"--render-window-id=5", "--web-preview-run-id=01234567-89ab-cdef-0123-456789abcdef", "--version"});
  expect(
      absl::IsInvalidArgument(refused) &&
          refused.message() == "Selectable WebRTC preview cannot share Qt targets or offline sampling",
      "a window beside a browser preview is refused: " + refused.ToString());
  expect(order().empty(), "and a refused command line asks nothing of the sinks or of the version: " + order());
}

// run introduces its options with the identity seam's words. GLib ends the process once it has printed the
// help, so the launch is this program again, with an argument that makes it launch `--help` and the
// directory it works in.
void help_shows_the_seams_summary(const fs::path& root) {
  std::error_code unreadable;
  const fs::path program = fs::read_symlink("/proc/self/exe", unreadable);
  expect(!unreadable, "the test finds its own program: " + unreadable.message());
  gchar* arguments[] = {g_strdup(program.c_str()), g_strdup(kHelpChild), g_strdup(root.c_str()), nullptr};
  gchar* output = nullptr;
  gchar* messages = nullptr;
  gint wait_status = -1;
  GError* error = nullptr;
  const gboolean spawned = g_spawn_sync(
      nullptr, arguments, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, &output, &messages, &wait_status, &error);
  expect(spawned, std::string("the test starts itself again: ") + (error ? error->message : ""));
  g_clear_error(&error);
  if (spawned) {
    expect(
        g_spawn_check_wait_status(wait_status, nullptr),
        "a launch with --help ends well: status " + std::to_string(wait_status) +
            ", it said: " + (messages ? messages : ""));
    std::vector<std::string> lines;
    gchar** split = g_strsplit(output ? output : "", "\n", -1);
    for (gchar** line = split; line && *line; ++line)
      lines.emplace_back(*line);
    g_strfreev(split);
    const std::string usage = lines.size() > 1 ? lines[1] : "";
    const std::string ending = std::string(" ") + kSummary;
    expect(!lines.empty() && lines[0] == "Usage:", "--help begins with the usage: " + (lines.empty() ? "" : lines[0]));
    expect(
        usage.rfind("  ", 0) == 0 && usage.find("[OPTION") != std::string::npos && usage.size() > ending.size() &&
            usage.compare(usage.size() - ending.size(), ending.size(), ending) == 0,
        "the usage line ends with the words this test's side gave: " + usage);
    const std::string all = output ? output : "";
    expect(all.find("Nvidia DeepStream Demo") == std::string::npos, "and the help has no words of another side");
    expect(
        all.find("--render-window-id") != std::string::npos && all.find("--time-limit") != std::string::npos,
        "the help lists the application's options and the start-up's time limit");
  }
  g_free(output);
  g_free(messages);
  for (gchar* argument : arguments)
    g_free(argument);
}

// The environment every part runs in: the games' root, the account's settings and CUDA's cache are the
// test's own, no device is opened, and GStreamer scans no plugin.
void own_environment(const fs::path& root) {
  const fs::path home = root / "home";
  fs::create_directories(root / "games");
  fs::create_directories(home);
  fs::create_directories(root / "tmp");
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("TMPDIR", (root / "tmp").c_str(), TRUE);
  g_setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), TRUE);
  g_setenv("CUDA_VISIBLE_DEVICES", "", TRUE);
  g_setenv("HM_GAME_DIR", (root / "games").c_str(), TRUE);
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  g_unsetenv("DISPLAY");
  g_unsetenv("HM_RENDER_SINK");
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, (root / "registry.bin").c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  g_setenv("LC_ALL", "C", TRUE);
}

} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication&) {
  return std::make_unique<WrittenDown>();
}

absl::Status hm::application::CheckDetectorDevice(const _AppCtx& app, std::set<unsigned>& checked) {
  Asked entry = now("CheckDetectorDevice");
  entry.context = &app;
  entry.set = &checked;
  entry.held = checked;
  asked.push_back(entry);
  const int call = checks_in_case++;
  if (call == refuse_at)
    return absl::FailedPreconditionError("this test's device refuses detector " + std::to_string(call));
  checked.insert(next_device++);
  return absl::OkStatus();
}

void prefer_render_sink_for_window(gint64 window_id) {
  Asked entry = now("prefer_render_sink_for_window");
  entry.window = window_id;
  asked.push_back(entry);
}

// Not an integrated device: createMainLoop pauses each pipeline for the models, off aarch64 after its windows.
// Answered here so that the test starts no CUDA; backend_identity_main_loop_test holds both answers.
bool hm::application::DeviceIsIntegrated() {
  return false;
}

void hm::application::PrintVersion(bool with_dependencies) {
  Asked entry = now("PrintVersion");
  entry.with_dependencies = with_dependencies;
  asked.push_back(entry);
}

const char* hm::application::OptionsSummary() {
  return kSummary;
}

int main(int argc, char* argv[]) {
  if (argc == 3 && std::strcmp(argv[1], kHelpChild) == 0) {
    // GLib prints the help and ends the process from inside run.
    own_environment(argv[2]);
    const absl::Status status = launch({"--help"});
    std::cerr << "run came back from --help: " << status.ToString() << '\n';
    return 3;
  }
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("asks-seams-" + std::to_string(getpid()));
  own_environment(root);
  gst_init(&argc, &argv);
  Games games{root / "games"};

  main_loop_checks_each_detector(games);
  the_set_is_the_applications(games);
  a_failed_check_ends_the_stage(games);
  run_hands_the_window_to_the_sinks();
  help_shows_the_seams_summary(root);

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "the application asks its seams for the detector's device, the window's sink and the summary: ok\n";
  return 0;
}
