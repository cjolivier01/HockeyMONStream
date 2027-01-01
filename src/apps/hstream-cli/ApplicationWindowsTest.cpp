// The windows NVIDIA's side of the application's preview makes for itself (DeepStreamApplicationPreview.cpp),
// and the thread that takes their events, on an X display the test starts for this purpose.
//
// The side is asked through ApplicationPreview.h, as the application asks it, with an owner that is the
// test's. The display is an Xvfb the test starts and ends: a server in memory with no window manager, which
// touches nobody's screen. The render sinks are elements of the test's that take a window and write down
// what they are given; the pipelines hold no element. A second connection of the test's reads what the side
// made on the server (a window's place, size, border, title, hints, protocols and the events it asks for)
// and sends its windows the events a keyboard, a pointer and a window manager would.
//
// What is held: that a display is opened where a render sink takes a window; the window a context gets, made
// or the launch's own; the event thread's start with the first window made, its end with the stage, and that
// the stage's end waits for it; that P and R ask the application's pause and resume by a key, once each, and
// pause and resume no pipeline themselves (the application notes an operator's pause there, which its timed
// run's no-progress watchdog does not count: application_preview_calls_test holds that half), with a seek
// that forbids a pause; what Q does; that another key does nothing, nor one that is pending behind Q; a click
// on each tile, on no tile, the other button and the middle one, and with two windows of tiles that a click
// is its own window's context's; the window manager's request to close and Q, each with a scan of players
// under way and with none; the message that ends the thread alone, and one of another type; events that
// arrive while the graph is being replaced; and that the stage's end destroys the windows it made, and no
// other.
//
// Manual: it needs Xvfb on the host and fails without. Its server listens on the abstract socket alone where
// the X socket directory cannot be written (a container that has the host's, read-only). HSTREAM_TEST_DISPLAY
// names a display to use instead of a server of the test's: one that has no window manager and shows nothing
// to anybody, such as an Xvfb started beside the test. It needs no GPU and asks for no device, and GStreamer
// is given no plugin to scan.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"

#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/configurator.h"

#include <fcntl.h>
#include <glib.h>
#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

/* clang-format off */
// X11 after everything else: it defines Status, None, True and False as macros.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#undef Status
/* clang-format on */

namespace {

namespace fs = std::filesystem;
using Contexts = std::vector<std::shared_ptr<HmApp>>;

int failures = 0;

// GLib's critical messages and warnings, counted: the stage's end of a stage without a thread joins none.
std::atomic<int> glib_messages{0};
GLogWriterOutput count_messages(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if ((level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL)) != 0)
    ++glib_messages;
  return g_log_writer_default(level, fields, count, nullptr);
}

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

std::string printed;
std::mutex printed_mutex;
void keep_print(const gchar* text) {
  std::lock_guard<std::mutex> lock(printed_mutex);
  printed += text;
}
std::string take_printed() {
  std::lock_guard<std::mutex> lock(printed_mutex);
  std::string text;
  text.swap(printed);
  return text;
}

// Waits until `done` answers yes, for five seconds at most.
bool until(const std::function<bool()>& done, int milliseconds = 5000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
  while (!done()) {
    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    g_usleep(2000);
  }
  return true;
}

// A sink that takes a window from the application: an element with the overlay interface that writes down
// what it is given.
struct OverlaySink {
  GstElement parent;
};
struct OverlaySinkClass {
  GstElementClass parent;
};
std::map<GstElement*, std::vector<std::string>> overlay_calls;
void overlay_sink_interface(GstVideoOverlayInterface* interface) {
  interface->set_window_handle = [](GstVideoOverlay* overlay, guintptr handle) {
    overlay_calls[GST_ELEMENT(overlay)].push_back("window " + std::to_string(handle));
  };
  interface->expose = [](GstVideoOverlay* overlay) { overlay_calls[GST_ELEMENT(overlay)].push_back("expose"); };
}
G_DEFINE_TYPE_WITH_CODE(
    OverlaySink,
    overlay_sink,
    GST_TYPE_ELEMENT,
    G_IMPLEMENT_INTERFACE(GST_TYPE_VIDEO_OVERLAY, overlay_sink_interface))
void overlay_sink_class_init(OverlaySinkClass*) {}
void overlay_sink_init(OverlaySink*) {}
GstElement* overlay_sink(const char* name) {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(overlay_sink_get_type(), "name", name, nullptr)));
}

// What stands for the tiler: an element with the one property a click sets, which counts how often it is set.
struct Tiler {
  GstElement parent;
  std::atomic<gint> show_source;
  std::atomic<gint> sets;
};
struct TilerClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(Tiler, tiler, GST_TYPE_ELEMENT)
void tiler_set_property(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<Tiler*>(object)->show_source.store(g_value_get_int(value));
  ++reinterpret_cast<Tiler*>(object)->sets;
}
void tiler_get_property(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_int(value, reinterpret_cast<Tiler*>(object)->show_source.load());
}
void tiler_class_init(TilerClass* klass) {
  GObjectClass* object_class = G_OBJECT_CLASS(klass);
  object_class->set_property = tiler_set_property;
  object_class->get_property = tiler_get_property;
  g_object_class_install_property(
      object_class,
      1,
      g_param_spec_int("show-source", "show-source", "the source a click chose", -1, 1000, 99, G_PARAM_READWRITE));
}
void tiler_init(Tiler* self) {
  self->show_source.store(99);
  self->sets.store(0);
}
GstElement* make_tiler(const char* name) {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(tiler_get_type(), "name", name, nullptr)));
}
gint shown(GstElement* element) {
  return reinterpret_cast<Tiler*>(element)->show_source.load();
}
gint times_set(GstElement* element) {
  return reinterpret_cast<Tiler*>(element)->sets.load();
}

// The four helpers of the application's that the side is handed, as the test has them.
bool low_gpu_memory_profile(const YAML::Node&) {
  return false;
}
std::set<GstElement*> own_window;
bool manages_its_own_window(GstElement* sink) {
  return own_window.count(sink) != 0;
}
void report_last_render_sample(GstElement*) {}
absl::Status select_video_converter_for_element_creation(const NvDsConfig&, const char*) {
  return absl::OkStatus();
}

// What an application owns of what its preview is handed.
struct Owner {
  std::map<std::string, guint64> ui_preview_window_ids;
  std::vector<guint64> source_render_window_ids;
  gint64 render_window_id{0};
  hm::preview::RouteOwner preview_routes;
  std::map<std::string, hm::application::PreviewChannel> ui_preview_channels;
  hm::pipeline_internal::PreviewOverlayRuntimeState preview_overlay_state;
  gchar* game{nullptr};
  gchar** game_id{&game};
  bool rink_map_preview_requested{false};
  bool rink_map_preview_active{false};
  volatile sig_atomic_t cintr{0};
  std::optional<guint> player_drawing_layers;
  std::map<long, std::map<int, guintptr>> stage_windows;
  std::map<long, Contexts> stage_app_contexts;
  long current_stage{0};
  gboolean quit{FALSE};
  GMainLoop* main_loop{nullptr};
  std::unique_ptr<hm::pipeline::PlayerFrameScan> player_frame_scan;
  volatile sig_atomic_t player_scan_interrupted{0};
  std::atomic<bool> pipeline_recreation_active{false};
  std::mutex pipeline_access_mu;
  std::atomic<bool> runtime_seek_blocks_pause{false};
  // The application's pause and resume by a key, which the side asks for the keys P and R of a window: the
  // test's own, counted, which pause and resume every pipeline of the stage. With `keys_act` off they do
  // nothing, which shows whether the side pauses or resumes a pipeline itself.
  std::atomic<int> paused_by_key{0};
  std::atomic<int> resumed_by_key{0};
  std::atomic<bool> keys_act{true};
  std::unique_ptr<hm::application::Preview> preview;

  void by_key(gboolean (*change)(AppCtx*)) {
    const auto stage = stage_app_contexts.find(current_stage);
    if (!keys_act || stage == stage_app_contexts.end())
      return;
    for (const auto& context : stage->second)
      if (context)
        change(context.get());
  }

  Owner() {
    preview = hm::application::MakePreview({
        .ui_preview_window_ids = ui_preview_window_ids,
        .source_render_window_ids = source_render_window_ids,
        .render_window_id = render_window_id,
        .preview_routes = preview_routes,
        .ui_preview_channels = ui_preview_channels,
        .preview_overlay_state = preview_overlay_state,
        .game_id = game_id,
        .rink_map_preview_requested = rink_map_preview_requested,
        .rink_map_preview_active = rink_map_preview_active,
        .cintr = cintr,
        .player_drawing_layers = player_drawing_layers,
        .apply_preview_overlay_state = [](const hm::pipeline_internal::PreviewOverlaySelection&, bool) { return true; },
        .update_preview_overlay_producers = [] { return true; },
        .stage_windows = stage_windows,
        .stage_app_contexts = stage_app_contexts,
        .current_stage = current_stage,
        .quit = quit,
        .main_loop = main_loop,
        .player_frame_scan = player_frame_scan,
        .player_scan_interrupted = player_scan_interrupted,
        .pipeline_recreation_active = pipeline_recreation_active,
        .pipeline_access_mu = pipeline_access_mu,
        .runtime_seek_blocks_pause = runtime_seek_blocks_pause,
        .low_gpu_memory_profile = low_gpu_memory_profile,
        .manages_its_own_window = manages_its_own_window,
        .report_last_render_sample = report_last_render_sample,
        .select_video_converter_for_element_creation = select_video_converter_for_element_creation,
        .pause_by_key =
            [this] {
              ++paused_by_key;
              by_key(pause_pipeline);
            },
        .resume_by_key =
            [this] {
              ++resumed_by_key;
              by_key(resume_pipeline);
            },
    });
  }
};

// A context with its game's configuration, an empty pipeline and one render sink that takes a window.
struct Stage {
  std::shared_ptr<HmApp> context;
  GstElement* pipeline{nullptr};
  GstElement* sink{nullptr};

  ~Stage() {
    if (context) {
      context->pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = nullptr;
      context->pipeline.tiled_display_bin.tiler = nullptr;
      context->pipeline.pipeline = nullptr;
      context->config.num_sink_sub_bins = 0;
    }
    if (pipeline) {
      gst_element_set_state(pipeline, GST_STATE_NULL);
      gst_object_unref(pipeline);
    }
    if (sink)
      gst_object_unref(sink);
  }
};

int games_made = 0;

std::unique_ptr<Stage> make_stage(const fs::path& games) {
  auto stage = std::make_unique<Stage>();
  const std::string game = "game-" + std::to_string(games_made++);
  fs::create_directories(games / game / "_hockeymon");
  stage->context = std::make_shared<HmApp>(game, "", 0);
  const absl::Status loaded = stage->context->load_config();
  if (!loaded.ok()) {
    std::cerr << "FAILED: the test's game does not load: " << loaded << '\n';
    std::exit(1);
  }
  HmApp& app = *stage->context;
  stage->pipeline = gst_pipeline_new(("pipeline-" + game).c_str());
  app.pipeline.pipeline = stage->pipeline;
  stage->sink = overlay_sink(("sink-" + game).c_str());
  app.config.num_sink_sub_bins = 1;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = stage->sink;
  app.config.sink_bin_sub_bin_config[0].render_config.width = 0;
  app.config.sink_bin_sub_bin_config[0].render_config.height = 0;
  app.config.sink_bin_sub_bin_config[0].render_config.offset_x = 0;
  app.config.sink_bin_sub_bin_config[0].render_config.offset_y = 0;
  app.config.tiled_display_config.enable = static_cast<decltype(app.config.tiled_display_config.enable)>(0);
  app.config.tiled_display_config.rows = 0;
  app.config.tiled_display_config.columns = 0;
  app.config.tiled_display_config.width = 0;
  app.config.tiled_display_config.height = 0;
  app.pipeline.tiled_display_bin.tiler = nullptr;
  return stage;
}

GstState state_of(GstElement* pipeline) {
  GstState state = GST_STATE_VOID_PENDING;
  gst_element_get_state(pipeline, &state, nullptr, 0);
  return state;
}

// The process's threads, by the kernel's numbers. The event thread's name is longer than the fifteen
// characters a thread may be given, so the kernel never has it: the thread is told by being the one thread
// more around the call that starts it, and from then on by its number.
std::set<int> tasks() {
  std::set<int> found;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator("/proc/self/task", error))
    found.insert(std::atoi(entry.path().filename().c_str()));
  return found;
}

int threads() {
  return static_cast<int>(tasks().size());
}

// The one thread the process has now and had not in `before`; 0 unless there is exactly one.
int started_since(const std::set<int>& before) {
  int started = 0, count = 0;
  for (const int task : tasks()) {
    if (!before.count(task)) {
      started = task;
      ++count;
    }
  }
  return count == 1 ? started : 0;
}

bool runs(int task) {
  std::error_code error;
  return task != 0 && fs::exists("/proc/self/task/" + std::to_string(task), error);
}

// The server the test starts, and the test's own connection to it.
pid_t server = -1;
Display* check = nullptr;

void end_server() {
  if (check) {
    XCloseDisplay(check);
    check = nullptr;
  }
  if (server > 0) {
    kill(server, SIGTERM);
    int status = 0;
    waitpid(server, &status, 0);
    server = -1;
  }
}

// Starts Xvfb on a display number of the server's own choosing and waits, twenty seconds at most, for the
// number it writes once it takes connections. `abstract_only` leaves the socket in the file system out: the
// server then listens on its abstract socket alone. Returns the display's name, or nothing with what the
// server said in `said`; the server is ended then.
std::string start_one_server(const fs::path& root, const gchar* program, bool abstract_only, std::string* said) {
  int number[2];
  if (pipe(number) != 0)
    return "";
  const std::string log = (root / (abstract_only ? "xvfb-abstract.log" : "xvfb.log")).string();
  const pid_t test = getpid();
  server = fork();
  if (server == 0) {
    // The server ends with the test, however the test ends.
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() != test)
      _exit(126);
    close(number[0]);
    const int out = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    const int null = open("/dev/null", O_RDONLY);
    if (null >= 0)
      dup2(null, 0);
    if (out >= 0) {
      dup2(out, 1);
      dup2(out, 2);
    }
    const std::string descriptor = std::to_string(number[1]);
    if (abstract_only)
      execl(
          program,
          "Xvfb",
          "-displayfd",
          descriptor.c_str(),
          "-screen",
          "0",
          "1280x720x24",
          "-nolisten",
          "tcp",
          "-nolisten",
          "unix",
          static_cast<char*>(nullptr));
    else
      execl(
          program,
          "Xvfb",
          "-displayfd",
          descriptor.c_str(),
          "-screen",
          "0",
          "1280x720x24",
          "-nolisten",
          "tcp",
          static_cast<char*>(nullptr));
    _exit(127);
  }
  close(number[1]);
  if (server < 0) {
    close(number[0]);
    return "";
  }
  // The server writes its display's number and a line end once it takes connections.
  std::string text;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (text.find('\n') == std::string::npos && std::chrono::steady_clock::now() < deadline) {
    struct pollfd waiting = {number[0], POLLIN, 0};
    if (poll(&waiting, 1, 200) <= 0)
      continue;
    char buffer[32];
    const ssize_t got = read(number[0], buffer, sizeof buffer);
    if (got <= 0)
      break;
    text.append(buffer, static_cast<size_t>(got));
  }
  close(number[0]);
  if (text.find('\n') == std::string::npos) {
    std::ifstream written(log);
    std::string all((std::istreambuf_iterator<char>(written)), std::istreambuf_iterator<char>());
    if (all.size() > 1500)
      all = all.substr(0, 700) + "\n...\n" + all.substr(all.size() - 700);
    *said = all;
    end_server();
    return "";
  }
  return ":" + text.substr(0, text.find('\n'));
}

// The test's own server. Where the host's X socket directory cannot be written (a container that has the
// host's, read-only), a server that is to listen there finds no display: the test then starts one that
// listens on its abstract socket alone, which a client on the same host finds by the display's number just
// the same.
std::string start_server(const fs::path& root) {
  gchar* program = g_find_program_in_path("Xvfb");
  if (!program) {
    std::cerr << "FAILED: this test needs Xvfb on the host, and PATH has none\n";
    return "";
  }
  std::string first, second;
  std::string display = start_one_server(root, program, /*abstract_only=*/false, &first);
  if (display.empty())
    display = start_one_server(root, program, /*abstract_only=*/true, &second);
  g_free(program);
  if (display.empty())
    std::cerr << "FAILED: Xvfb named no display (it has twenty seconds). With its socket in the file system it said: "
              << first << "\nand with its abstract socket alone: " << second << '\n';
  return display;
}

// A window as the server has it, read through the test's own connection.
struct Seen {
  bool exists{false};
  int x{0}, y{0}, width{0}, height{0}, border{0};
  bool mapped{false};
  long events{0};
  std::string title;
  long hint_flags{0};
  int hint_x{0}, hint_y{0}, hint_width{0}, hint_height{0};
  std::vector<std::string> protocols;
};

bool on_root(Window window) {
  Window root = 0, parent = 0, *children = nullptr;
  unsigned int count = 0;
  bool found = false;
  if (XQueryTree(check, DefaultRootWindow(check), &root, &parent, &children, &count)) {
    for (unsigned int index = 0; index < count; ++index)
      found = found || children[index] == window;
    if (children)
      XFree(children);
  }
  return found;
}

Seen see(Window window) {
  Seen seen;
  XSync(check, 0);
  if (!on_root(window))
    return seen;
  seen.exists = true;
  XWindowAttributes attributes;
  std::memset(&attributes, 0, sizeof attributes);
  XGetWindowAttributes(check, window, &attributes);
  seen.x = attributes.x;
  seen.y = attributes.y;
  seen.width = attributes.width;
  seen.height = attributes.height;
  seen.border = attributes.border_width;
  seen.mapped = attributes.map_state != IsUnmapped;
  seen.events = attributes.all_event_masks;
  XTextProperty name;
  std::memset(&name, 0, sizeof name);
  if (XGetWMName(check, window, &name) && name.value) {
    seen.title.assign(reinterpret_cast<const char*>(name.value), name.nitems);
    XFree(name.value);
  }
  XSizeHints hints;
  std::memset(&hints, 0, sizeof hints);
  long supplied = 0;
  if (XGetWMNormalHints(check, window, &hints, &supplied)) {
    seen.hint_flags = hints.flags;
    seen.hint_x = hints.x;
    seen.hint_y = hints.y;
    seen.hint_width = hints.width;
    seen.hint_height = hints.height;
  }
  Atom* protocols = nullptr;
  int count = 0;
  if (XGetWMProtocols(check, window, &protocols, &count)) {
    for (int index = 0; index < count; ++index) {
      char* text = XGetAtomName(check, protocols[index]);
      seen.protocols.push_back(text ? text : "");
      if (text)
        XFree(text);
    }
    if (protocols)
      XFree(protocols);
  }
  return seen;
}

std::string described(const Seen& seen) {
  if (!seen.exists)
    return "no such window";
  std::string text = std::to_string(seen.width) + "x" + std::to_string(seen.height) + " at " + std::to_string(seen.x) +
      "," + std::to_string(seen.y) + " border " + std::to_string(seen.border) +
      (seen.mapped ? " mapped" : " unmapped") + " events " + std::to_string(seen.events) + " title \"" + seen.title +
      "\" hints " + std::to_string(seen.hint_flags) + ":" + std::to_string(seen.hint_width) + "x" +
      std::to_string(seen.hint_height) + " at " + std::to_string(seen.hint_x) + "," + std::to_string(seen.hint_y) +
      " protocols";
  for (const std::string& protocol : seen.protocols)
    text += " " + protocol;
  return text;
}

// A key's event of the kind `released` says, as a keyboard's, sent to the clients that asked `window` for it.
void send_key(Window window, KeySym key, bool released, Window named = 0) {
  XEvent event;
  std::memset(&event, 0, sizeof event);
  event.xkey.type = released ? KeyRelease : KeyPress;
  event.xkey.display = check;
  event.xkey.window = named ? named : window;
  event.xkey.root = DefaultRootWindow(check);
  event.xkey.same_screen = 1;
  event.xkey.keycode = XKeysymToKeycode(check, key);
  XSendEvent(check, window, 0, released ? KeyReleaseMask : KeyPressMask, &event);
  XFlush(check);
}

// A button pressed at a place in `window`; `named` is the window the event says it is of.
void send_button(Window window, unsigned int button, int x, int y, Window named = 0) {
  XEvent event;
  std::memset(&event, 0, sizeof event);
  event.xbutton.type = ButtonPress;
  event.xbutton.display = check;
  event.xbutton.window = named ? named : window;
  event.xbutton.root = DefaultRootWindow(check);
  event.xbutton.same_screen = 1;
  event.xbutton.button = button;
  event.xbutton.x = x;
  event.xbutton.y = y;
  XSendEvent(check, window, 0, ButtonPressMask, &event);
  XFlush(check);
}

// A client message of type `type` with `first` as its first value, sent as a window manager sends one: to
// the client that made the window.
void send_message(Window window, const char* type, const char* first) {
  XEvent event;
  std::memset(&event, 0, sizeof event);
  event.xclient.type = ClientMessage;
  event.xclient.display = check;
  event.xclient.window = window;
  event.xclient.message_type = XInternAtom(check, type, 0);
  event.xclient.format = 32;
  event.xclient.data.l[0] = first ? static_cast<long>(XInternAtom(check, first, 0)) : 0;
  XSendEvent(check, window, 0, NoEventMask, &event);
  XFlush(check);
}

// A main loop of the test's own, on a context nothing else uses. `begin` runs once the loop runs. Returns
// who ended the loop: "side" when something other than the test quit it, "test" when the test did after
// `settled` had answered yes for `after` milliseconds, "time" when ten seconds passed.
struct Running {
  GMainLoop* loop{nullptr};
  std::function<void()> begin;
  std::function<bool()> settled;
  int after{0};
  std::chrono::steady_clock::time_point since{};
  bool settled_seen{false};
  std::string ended{"side"};
};

std::string run_loop(GMainLoop* loop, std::function<void()> begin, std::function<bool()> settled = {}, int after = 0) {
  Running running;
  running.loop = loop;
  running.begin = std::move(begin);
  running.settled = std::move(settled);
  running.after = after;
  GMainContext* context = g_main_loop_get_context(loop);
  GSource* start = g_idle_source_new();
  g_source_set_callback(
      start,
      +[](gpointer data) -> gboolean {
        static_cast<Running*>(data)->begin();
        return G_SOURCE_REMOVE;
      },
      &running,
      nullptr);
  g_source_attach(start, context);
  g_source_unref(start);
  GSource* limit = g_timeout_source_new(10000);
  g_source_set_callback(
      limit,
      +[](gpointer data) -> gboolean {
        auto* run = static_cast<Running*>(data);
        run->ended = "time";
        g_main_loop_quit(run->loop);
        return G_SOURCE_REMOVE;
      },
      &running,
      nullptr);
  g_source_attach(limit, context);
  GSource* watch = g_timeout_source_new(5);
  g_source_set_callback(
      watch,
      +[](gpointer data) -> gboolean {
        auto* run = static_cast<Running*>(data);
        if (!run->settled || !run->settled())
          return G_SOURCE_CONTINUE;
        const auto now = std::chrono::steady_clock::now();
        if (!run->settled_seen) {
          run->settled_seen = true;
          run->since = now;
        }
        if (now - run->since < std::chrono::milliseconds(run->after))
          return G_SOURCE_CONTINUE;
        run->ended = "test";
        g_main_loop_quit(run->loop);
        return G_SOURCE_REMOVE;
      },
      &running,
      nullptr);
  g_source_attach(watch, context);
  g_main_loop_run(loop);
  g_source_destroy(limit);
  g_source_unref(limit);
  g_source_destroy(watch);
  g_source_unref(watch);
  return running.ended;
}

Window own_test_window() {
  const Window window = XCreateSimpleWindow(check, DefaultRootWindow(check), 5, 5, 64, 48, 0, 0, 0);
  XSync(check, 0);
  return window;
}

// One context, no tiles: the window made for it, the event thread, the three keys and the stage's end.
void one_window_and_its_keys(const fs::path& games) {
  const std::string name = "one context";
  auto stage = make_stage(games);
  HmApp& app = *stage->context;
  app.config.sink_bin_sub_bin_config[0].render_config.offset_x = 30;
  app.config.sink_bin_sub_bin_config[0].render_config.offset_y = 40;
  Owner owner;
  const Contexts contexts = {stage->context};
  owner.current_stage = 4;
  owner.stage_app_contexts[4] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[4];
  auto owned = std::make_shared<std::set<guintptr>>();
  GMainContext* context = g_main_context_new();
  GMainLoop* loop = g_main_loop_new(context, FALSE);
  owner.main_loop = loop;

  take_printed();
  overlay_calls.clear();
  const int at_first = threads();
  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens for a sink that takes a window: " + opened.ToString());
  expect(threads() == at_first, name + ": opening the display starts no thread");
  if (!opened.ok())
    return;
  const std::set<int> before = tasks();
  owner.preview->MakeWindows(contexts, 0, windows, owned);
  expect(windows.size() == 1 && windows.count(0) == 1 && windows[0] != 0, name + ": the context has a window");
  const Window window = windows[0];
  expect(owned->size() == 1 && owned->count(window) == 1, name + ": the window is one the stage made");
  expect(
      overlay_calls[stage->sink] == std::vector<std::string>({"window " + std::to_string(window), "expose"}),
      name + ": the sink is given the window and redraws");
  expect(take_printed().empty(), name + ": making a window says nothing");
  // No size configured for the sink or for the tiles: the application's own 1920 by 1080, at the sink's place.
  const Seen seen = see(window);
  expect(
      seen.exists && seen.width == 1920 && seen.height == 1080 && seen.x == 30 && seen.y == 40 && seen.border == 2 &&
          seen.mapped,
      name + ": the window is 1920 by 1080 at 30,40 with a border of two, and mapped: " + described(seen));
  expect(
      seen.title == "DeepStream",
      name + ": one context's window has the application's title alone: " + described(seen));
  expect(
      seen.hint_flags == (PPosition | PSize) && seen.hint_x == 30 && seen.hint_y == 40 && seen.hint_width == 1920 &&
          seen.hint_height == 1080,
      name + ": the hints are the window's place and size, as the program's: " + described(seen));
  expect(
      seen.protocols == std::vector<std::string>({"WM_DELETE_WINDOW"}),
      name + ": the window takes the window manager's request to close: " + described(seen));
  // The mask the application asks with is the number of the key-press event, which as a mask is key releases.
  expect(
      seen.events == KeyPress,
      name + ": without tiles the window asks for the events the mask " + std::to_string(KeyPress) +
          " names: " + described(seen));
  expect(
      until([&] { return threads() == at_first + 1; }),
      name + ": the first window made starts one thread, the event thread: " + std::to_string(threads() - at_first));
  const int event_thread = started_since(before);

  // R and P are the application's resume and pause by a key: the side asks for each once a key, and the
  // application's, which are the test's here, resume and pause every pipeline of the stage.
  gst_element_set_state(stage->pipeline, GST_STATE_PAUSED);
  send_key(window, XK_R, true);
  expect(until([&] { return state_of(stage->pipeline) == GST_STATE_PLAYING; }), name + ": R resumes the pipeline");
  expect(
      owner.resumed_by_key == 1 && owner.paused_by_key == 0,
      name + ": R asks the application's resume by a key, once, and no pause");
  expect(!owner.quit, name + ": R ends nothing");
  send_key(window, XK_P, true);
  expect(until([&] { return state_of(stage->pipeline) == GST_STATE_PAUSED; }), name + ": P pauses the pipeline");
  expect(
      owner.paused_by_key == 1 && owner.resumed_by_key == 1,
      name + ": P asks the application's pause by a key, once, and no resume");
  expect(!owner.quit, name + ": P ends nothing");
  // A key that is none of the three does nothing; R, sent after it, shows that it was taken.
  send_key(window, XK_A, true);
  send_key(window, XK_R, true);
  expect(
      until([&] { return state_of(stage->pipeline) == GST_STATE_PLAYING; }),
      name + ": R resumes the pipeline after another key");
  expect(
      owner.resumed_by_key == 2 && owner.paused_by_key == 1,
      name + ": a key that is none of the three asks the application for neither");
  expect(!owner.quit, name + ": a key that is none of the three ends nothing");
  // The side pauses and resumes no pipeline itself: with an application whose two functions do nothing, P
  // leaves a pipeline that plays playing and R leaves a paused one paused. Each key is still asked of it.
  owner.keys_act = false;
  send_key(window, XK_P, true);
  expect(until([&] { return owner.paused_by_key == 2; }), name + ": P asks the application whose pause does nothing");
  expect(
      state_of(stage->pipeline) == GST_STATE_PLAYING,
      name + ": the side pauses no pipeline itself: the pipeline still plays");
  gst_element_set_state(stage->pipeline, GST_STATE_PAUSED);
  send_key(window, XK_R, true);
  expect(until([&] { return owner.resumed_by_key == 3; }), name + ": R asks the application whose resume does nothing");
  expect(
      state_of(stage->pipeline) == GST_STATE_PAUSED,
      name + ": the side resumes no pipeline itself: the pipeline still stands paused");
  owner.keys_act = true;
  // While a seek forbids it, P does nothing; the key after it shows that P was taken.
  gst_element_set_state(stage->pipeline, GST_STATE_PLAYING);
  owner.runtime_seek_blocks_pause = true;
  const std::string ended = run_loop(loop, [&] {
    send_key(window, XK_P, true);
    send_key(window, XK_Q, true);
  });
  expect(ended == "side", name + ": Q quits the application's main loop: the loop was ended by " + ended);
  expect(owner.quit == TRUE, name + ": Q asks the application to end");
  expect(state_of(stage->pipeline) == GST_STATE_PLAYING, name + ": P does nothing while a seek forbids a pause");
  expect(owner.paused_by_key == 2, name + ": and does not ask the application to pause while a seek forbids it");
  expect(owner.player_scan_interrupted == 0, name + ": without a scan of players Q interrupts none");
  owner.runtime_seek_blocks_pause = false;

  // The stage's end: the window is destroyed, its entry zeroed, the thread gone. (A stage ends once the
  // application has been asked to end; the test says so again, so that a step that failed above cannot
  // leave the thread running under the join. Q has ended the thread already or is about to: that the end
  // waits for a thread is the last case's.)
  owner.quit = TRUE;
  owner.preview->EndWindows(4, owned);
  expect(
      event_thread != 0 && until([&] { return !runs(event_thread); }, 2000),
      name + ": the event thread is gone once the stage has ended");
  expect(windows.size() == 1 && windows[0] == 0, name + ": the stage's window is zeroed");
  expect(until([&] { return !on_root(window); }), name + ": the window the stage made is destroyed");
  owner.main_loop = nullptr;
  g_main_loop_unref(loop);
  g_main_context_unref(context);
}

// Two contexts: the launch's own window for the first, a window made for the second; the window manager's
// request to close, with a scan of players under way.
void the_launchs_window_and_a_made_one(const fs::path& games) {
  const std::string name = "two contexts";
  auto first = make_stage(games);
  auto second = make_stage(games);
  second->context->index = 1;
  second->context->config.tiled_display_config.width = 320;
  second->context->config.tiled_display_config.height = 180;
  Owner owner;
  const Contexts contexts = {first->context, second->context};
  owner.current_stage = 0;
  owner.stage_app_contexts[0] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[0];
  auto owned = std::make_shared<std::set<guintptr>>();
  GMainContext* context = g_main_context_new();
  GMainLoop* loop = g_main_loop_new(context, FALSE);
  owner.main_loop = loop;
  const Window launch = own_test_window();
  owner.render_window_id = static_cast<gint64>(launch);
  // The side only asks whether a scan is under way: an address stands for one.
  static char scan;
  owner.player_frame_scan.reset(reinterpret_cast<hm::pipeline::PlayerFrameScan*>(&scan));

  take_printed();
  overlay_calls.clear();
  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (opened.ok()) {
    const int at_first = threads();
    owner.preview->MakeWindows(contexts, 0, windows, owned);
    expect(windows.size() == 1 && windows[0] == launch, name + ": the first context's window is the launch's");
    expect(
        take_printed() == "Using external render window id: " + std::to_string(launch) + "\n",
        name + ": the launch's window is said");
    expect(owned->empty(), name + ": the launch's window is not one the stage made");
    expect(
        overlay_calls[first->sink] == std::vector<std::string>({"window " + std::to_string(launch), "expose"}),
        name + ": the first sink is given the launch's window");
    g_usleep(100000);
    expect(threads() == at_first, name + ": the launch's window starts no event thread");

    const std::set<int> before = tasks();
    owner.preview->MakeWindows(contexts, 1, windows, owned);
    expect(
        windows.size() == 2 && windows[1] != 0 && windows[1] != launch,
        name + ": the second context has a window of its own");
    const Window made = windows[1];
    expect(owned->size() == 1 && owned->count(made) == 1, name + ": that one the stage made");
    // No size for the sink: the tiles' size. More than one context: the title carries the context's number.
    const Seen seen = see(made);
    expect(
        seen.exists && seen.width == 320 && seen.height == 180 && seen.x == 0 && seen.y == 0,
        name + ": the second window has the tiles' size: " + described(seen));
    expect(seen.title == "DeepStream-1", name + ": its title carries the context's number: " + described(seen));
    expect(until([&] { return threads() == at_first + 1; }), name + ": the window made starts the event thread");
    const int event_thread = started_since(before);
    expect(take_printed().empty(), name + ": a window made is not said");

    // The window manager asks the window to close: the application ends, and a scan of players is interrupted.
    const std::string ended = run_loop(loop, [&] { send_message(made, "WM_PROTOCOLS", "WM_DELETE_WINDOW"); });
    expect(ended == "side", name + ": the request to close quits the main loop: the loop was ended by " + ended);
    expect(owner.quit == TRUE, name + ": the request to close asks the application to end");
    expect(owner.player_scan_interrupted == TRUE, name + ": and interrupts the scan of players");

    owner.quit = TRUE;
    owner.preview->EndWindows(0, owned);
    expect(
        event_thread != 0 && until([&] { return !runs(event_thread); }, 2000),
        name + ": the event thread is gone once the stage has ended");
    expect(windows.size() == 2 && windows[0] == 0 && windows[1] == 0, name + ": both entries are zeroed");
    expect(until([&] { return !on_root(made); }), name + ": the window the stage made is destroyed");
    expect(on_root(launch), name + ": the launch's window is left");
  }
  (void)owner.player_frame_scan.release();
  XDestroyWindow(check, launch);
  XSync(check, 0);
  owner.main_loop = nullptr;
  g_main_loop_unref(loop);
  g_main_context_unref(context);
}

// Tiles: a click chooses the source under it, the other button shows them all again; a click outside the
// sources and one that names another window choose nothing. Then the message that ends the thread alone, and
// events that come while the graph is being replaced.
void tiles_and_what_is_dropped(const fs::path& games) {
  const std::string name = "tiles";
  auto stage = make_stage(games);
  HmApp& app = *stage->context;
  app.config.sink_bin_sub_bin_config[0].render_config.width = 400;
  app.config.sink_bin_sub_bin_config[0].render_config.height = 200;
  app.config.tiled_display_config.enable = static_cast<decltype(app.config.tiled_display_config.enable)>(1);
  app.config.tiled_display_config.rows = 2;
  app.config.tiled_display_config.columns = 2;
  app.config.tiled_display_config.width = 320;
  app.config.tiled_display_config.height = 180;
  app.config.num_source_sub_bins = 3;
  GstElement* tiler = make_tiler("tiler");
  app.pipeline.tiled_display_bin.tiler = tiler;
  app.active_source_index = 7;
  app.show_bbox_text = FALSE;
  Owner owner;
  const Contexts contexts = {stage->context};
  owner.current_stage = 2;
  owner.stage_app_contexts[2] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[2];
  auto owned = std::make_shared<std::set<guintptr>>();
  GMainContext* context = g_main_context_new();
  GMainLoop* loop = g_main_loop_new(context, FALSE);
  owner.main_loop = loop;
  const Window other = own_test_window();

  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (opened.ok()) {
    const int at_first = threads();
    const std::set<int> before = tasks();
    owner.preview->MakeWindows(contexts, 0, windows, owned);
    const Window window = windows.count(0) ? windows[0] : 0;
    const Seen seen = see(window);
    expect(
        seen.exists && seen.width == 400 && seen.height == 200,
        name + ": the window has the sink's own size: " + described(seen));
    expect(seen.title == "DeepStream", name + ": and the application's title: " + described(seen));
    expect(
        seen.events == (ButtonPress | KeyRelease),
        name + ": with tiles the window asks for the events the mask " + std::to_string(ButtonPress | KeyRelease) +
            " names: " + described(seen));
    expect(until([&] { return threads() == at_first + 1; }), name + ": the event thread runs");
    const int event_thread = started_since(before);

    // The first button on the right tile of the upper row: source 1. On the left tile of the lower row: 2.
    send_button(window, Button1, 300, 50);
    expect(
        until([&] { return shown(tiler) == 1; }),
        name + ": a click on the second tile shows source 1: " + std::to_string(shown(tiler)));
    expect(
        until([&] { return app.active_source_index == 1 && app.show_bbox_text == TRUE; }),
        name + ": and makes it the active source, with its text");
    send_button(window, Button1, 100, 150);
    expect(
        until([&] { return shown(tiler) == 2; }),
        name + ": a click on the third tile shows source 2: " + std::to_string(shown(tiler)));
    expect(until([&] { return app.active_source_index == 2; }), name + ": and makes it the active source");
    send_button(window, Button1, 100, 50);
    expect(
        until([&] { return shown(tiler) == 0; }),
        name + ": a click on the first tile shows source 0: " + std::to_string(shown(tiler)));
    expect(until([&] { return app.active_source_index == 0; }), name + ": and makes it the active source");
    // The middle button chooses nothing and shows nothing again: the click after it, which shows that it was
    // taken, is the one time the tiler is set.
    const gint set_before = times_set(tiler);
    send_button(window, Button2, 10, 10);
    send_button(window, Button1, 300, 50);
    expect(
        until([&] { return shown(tiler) == 1; }),
        name + ": a click after the middle button is taken: " + std::to_string(shown(tiler)));
    expect(
        times_set(tiler) == set_before + 1,
        name + ": the middle button sets nothing on the tiler: set " + std::to_string(times_set(tiler) - set_before) +
            " times");
    // The fourth tile has no source, and an event that names another window is no context's: neither
    // chooses. The other button, sent after them, shows that both were taken.
    app.show_bbox_text = FALSE;
    app.active_source_index = 7;
    send_button(window, Button1, 300, 150);
    send_button(window, Button1, 300, 50, other);
    send_button(window, Button3, 10, 10);
    expect(
        until([&] { return app.active_source_index == -1; }),
        name + ": the other button makes no source the active one");
    expect(shown(tiler) == -1, name + ": and shows every source again: " + std::to_string(shown(tiler)));
    expect(
        app.show_bbox_text == FALSE,
        name + ": a click on a tile without a source, and one of another window, choose nothing");

    // While the application replaces its graph, events are dropped: Q does nothing.
    owner.pipeline_recreation_active = true;
    send_key(window, XK_Q, false);
    g_usleep(300000);
    expect(!owner.quit, name + ": Q is dropped while the graph is being replaced");
    // And one that was read before the replacement began is dropped once the thread gets the graph's lock.
    owner.pipeline_recreation_active = false;
    {
      std::unique_lock<std::mutex> graph(owner.pipeline_access_mu);
      send_key(window, XK_Q, false);
      g_usleep(400000);
      owner.pipeline_recreation_active = true;
    }
    g_usleep(300000);
    expect(!owner.quit, name + ": Q is dropped when the replacement began while the thread waited for the graph");
    owner.pipeline_recreation_active = false;
    // And one that arrives while the graph is being replaced is dropped at once, without waiting for the
    // graph's lock: when the replacement that holds the lock has ended and let it go, the event is not
    // handled then.
    owner.pipeline_recreation_active = true;
    {
      std::unique_lock<std::mutex> graph(owner.pipeline_access_mu);
      send_key(window, XK_Q, false);
      g_usleep(400000);
      owner.pipeline_recreation_active = false;
    }
    g_usleep(300000);
    expect(!owner.quit, name + ": Q that came during the replacement is not handled once the replacement has ended");

    // A message of another type ends nothing; the click after it shows that it was taken.
    send_message(window, "HM_SOME_OTHER_MESSAGE", nullptr);
    send_button(window, Button1, 100, 150);
    expect(
        until([&] { return shown(tiler) == 2; }),
        name + ": a click after a message of another type is taken: " + std::to_string(shown(tiler)));
    expect(!owner.quit, name + ": a message of another type ends nothing");

    // The message that ends the event thread: the application is asked to end, its main loop is not quit.
    const std::string ended = run_loop(
        loop, [&] { send_message(window, "HM_EXIT_EVENT_LOOP", nullptr); }, [&] { return owner.quit == TRUE; }, 200);
    expect(
        ended == "test",
        name + ": the message that ends the thread leaves the main loop running: the loop was ended by " + ended);
    expect(owner.quit == TRUE, name + ": the message asks the application to end");
    expect(owner.player_scan_interrupted == 0, name + ": and interrupts no scan");

    // The message has ended the thread by itself, with no stage ending: the stage's end then joins a thread
    // that has returned.
    expect(
        event_thread != 0 && until([&] { return !runs(event_thread); }, 2000),
        name + ": the message ends the event thread");
    owner.quit = TRUE;
    owner.preview->EndWindows(2, owned);
    expect(until([&] { return !on_root(window); }), name + ": the window is destroyed");
    expect(on_root(other), name + ": a window of another client's is left");
  }
  XDestroyWindow(check, other);
  XSync(check, 0);
  app.pipeline.tiled_display_bin.tiler = nullptr;
  gst_object_unref(tiler);
  owner.main_loop = nullptr;
  g_main_loop_unref(loop);
  g_main_context_unref(context);
}

// One tile of one: the keys' mask, as without tiles. A press of Q, which that mask does not ask for, reaches
// the window all the same when it is sent to the window's maker, and ends the application without a loop.
void one_tile(const fs::path& games) {
  const std::string name = "one tile";
  auto stage = make_stage(games);
  HmApp& app = *stage->context;
  app.config.tiled_display_config.enable = static_cast<decltype(app.config.tiled_display_config.enable)>(1);
  app.config.tiled_display_config.rows = 1;
  app.config.tiled_display_config.columns = 1;
  app.config.tiled_display_config.width = 0;
  app.config.tiled_display_config.height = 240;
  app.config.sink_bin_sub_bin_config[0].render_config.width = 360;
  Owner owner;
  const Contexts contexts = {stage->context};
  owner.current_stage = 0;
  owner.stage_app_contexts[0] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[0];
  auto owned = std::make_shared<std::set<guintptr>>();
  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (!opened.ok())
    return;
  const int at_first = threads();
  const std::set<int> before = tasks();
  owner.preview->MakeWindows(contexts, 0, windows, owned);
  const Window window = windows.count(0) ? windows[0] : 0;
  const Seen seen = see(window);
  // The sink's width with the tiles' height: each comes from the first place that has one.
  expect(
      seen.exists && seen.width == 360 && seen.height == 240,
      name + ": the width is the sink's and the height the tiles': " + described(seen));
  expect(
      seen.events == KeyPress,
      name + ": one tile of one asks for the events the mask " + std::to_string(KeyPress) +
          " names: " + described(seen));
  expect(until([&] { return threads() == at_first + 1; }), name + ": the event thread runs");
  const int event_thread = started_since(before);
  // No main loop: Q still asks the application to end, and interrupts the scan of players that is under way
  // (the side only asks whether one is: an address stands for it).
  static char scan;
  owner.player_frame_scan.reset(reinterpret_cast<hm::pipeline::PlayerFrameScan*>(&scan));
  XEvent event;
  std::memset(&event, 0, sizeof event);
  event.xkey.type = KeyPress;
  event.xkey.display = check;
  event.xkey.window = window;
  event.xkey.root = DefaultRootWindow(check);
  event.xkey.same_screen = 1;
  event.xkey.keycode = XKeysymToKeycode(check, XK_Q);
  XSendEvent(check, window, 0, NoEventMask, &event);
  XFlush(check);
  expect(until([&] { return owner.quit == TRUE; }), name + ": Q asks the application to end where it has no main loop");
  expect(owner.player_scan_interrupted == TRUE, name + ": and interrupts a scan of players that is under way");
  (void)owner.player_frame_scan.release();
  owner.quit = TRUE;
  owner.preview->EndWindows(0, owned);
  expect(
      event_thread != 0 && until([&] { return !runs(event_thread); }, 2000),
      name + ": the event thread is gone once the stage has ended");
  expect(until([&] { return !on_root(window); }), name + ": the window is destroyed");
}

// Two contexts with tiles, each with a window made: a click belongs to the context whose window it is in. A
// click in the second window chooses among the second context's sources and leaves the first context as it
// was, and the other way round; the other button shows one context's sources again.
void two_windows_with_tiles(const fs::path& games) {
  const std::string name = "two windows with tiles";
  auto first = make_stage(games);
  auto second = make_stage(games);
  second->context->index = 1;
  Stage* const stages[2] = {first.get(), second.get()};
  GstElement* const tilers[2] = {make_tiler("tiler-0"), make_tiler("tiler-1")};
  for (int index = 0; index < 2; ++index) {
    HmApp& app = *stages[index]->context;
    app.config.sink_bin_sub_bin_config[0].render_config.width = 400;
    app.config.sink_bin_sub_bin_config[0].render_config.height = 200;
    app.config.tiled_display_config.enable = static_cast<decltype(app.config.tiled_display_config.enable)>(1);
    app.config.tiled_display_config.rows = 2;
    app.config.tiled_display_config.columns = 2;
    app.config.tiled_display_config.width = 320;
    app.config.tiled_display_config.height = 180;
    app.config.num_source_sub_bins = 3;
    app.pipeline.tiled_display_bin.tiler = tilers[index];
    app.active_source_index = 7;
    app.show_bbox_text = FALSE;
  }
  HmApp& one = *first->context;
  HmApp& two = *second->context;
  Owner owner;
  const Contexts contexts = {first->context, second->context};
  owner.current_stage = 6;
  owner.stage_app_contexts[6] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[6];
  auto owned = std::make_shared<std::set<guintptr>>();
  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (opened.ok()) {
    owner.preview->MakeWindows(contexts, 0, windows, owned);
    owner.preview->MakeWindows(contexts, 1, windows, owned);
    const Window first_window = windows.count(0) ? windows[0] : 0;
    const Window second_window = windows.count(1) ? windows[1] : 0;
    expect(
        first_window && second_window && first_window != second_window && owned->size() == 2,
        name + ": each context has a window the stage made");
    // In the second window, the right tile of the upper row: source 1 of the second context.
    send_button(second_window, Button1, 300, 50);
    expect(
        until([&] { return shown(tilers[1]) == 1; }),
        name + ": a click in the second window shows source 1 on the second context's tiler: " +
            std::to_string(shown(tilers[1])));
    expect(
        until([&] { return two.active_source_index == 1 && two.show_bbox_text == TRUE; }),
        name + ": and makes it the second context's active source, with its text");
    expect(
        times_set(tilers[0]) == 0 && one.active_source_index == 7 && one.show_bbox_text == FALSE,
        name + ": and leaves the first context as it was");
    // In the first window, the left tile of the lower row: source 2 of the first context.
    send_button(first_window, Button1, 100, 150);
    expect(
        until([&] { return shown(tilers[0]) == 2; }),
        name + ": a click in the first window shows source 2 on the first context's tiler: " +
            std::to_string(shown(tilers[0])));
    expect(until([&] { return one.active_source_index == 2; }), name + ": and makes it the first context's");
    expect(
        shown(tilers[1]) == 1 && times_set(tilers[1]) == 1 && two.active_source_index == 1,
        name + ": and leaves the second context's choice");
    // The other button in the second window shows the second context's sources again, and no other's.
    send_button(second_window, Button3, 10, 10);
    expect(
        until([&] { return shown(tilers[1]) == -1 && two.active_source_index == -1; }),
        name + ": the other button in the second window shows the second context's sources again");
    expect(shown(tilers[0]) == 2 && one.active_source_index == 2, name + ": and leaves the first context's choice");
    owner.quit = TRUE;
    owner.preview->EndWindows(6, owned);
    expect(
        until([&] { return !on_root(first_window) && !on_root(second_window); }),
        name + ": both windows are destroyed");
  }
  for (int index = 0; index < 2; ++index) {
    stages[index]->context->pipeline.tiled_display_bin.tiler = nullptr;
    gst_object_unref(tilers[index]);
  }
}

// A key that is pending behind the one that ends the application is not handled: the thread's work ends with
// Q. Q and P go to the server in one write, so that both are on the application's connection when its thread
// next looks; P, handled, would pause the pipeline.
void a_key_behind_the_one_that_ends(const fs::path& games) {
  const std::string name = "a key behind Q";
  auto stage = make_stage(games);
  Owner owner;
  const Contexts contexts = {stage->context};
  owner.current_stage = 7;
  owner.stage_app_contexts[7] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[7];
  auto owned = std::make_shared<std::set<guintptr>>();
  const absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (!opened.ok())
    return;
  owner.preview->MakeWindows(contexts, 0, windows, owned);
  const Window window = windows.count(0) ? windows[0] : 0;
  gst_element_set_state(stage->pipeline, GST_STATE_PLAYING);
  expect(state_of(stage->pipeline) == GST_STATE_PLAYING, name + ": the pipeline plays");
  for (const KeySym key : {XK_Q, XK_P}) {
    XEvent event;
    std::memset(&event, 0, sizeof event);
    event.xkey.type = KeyRelease;
    event.xkey.display = check;
    event.xkey.window = window;
    event.xkey.root = DefaultRootWindow(check);
    event.xkey.same_screen = 1;
    event.xkey.keycode = XKeysymToKeycode(check, key);
    XSendEvent(check, window, 0, KeyReleaseMask, &event);
  }
  XFlush(check);
  expect(until([&] { return owner.quit == TRUE; }), name + ": Q asks the application to end");
  g_usleep(300000);
  expect(
      state_of(stage->pipeline) == GST_STATE_PLAYING && owner.paused_by_key == 0,
      name + ": P, pending behind Q, is not handled: the application is not asked and the pipeline still plays");
  owner.quit = TRUE;
  owner.preview->EndWindows(7, owned);
  expect(until([&] { return !on_root(window); }), name + ": the window is destroyed");
}

// The stage's end waits for the event thread, and a stage after it starts again. Two contexts, each with a
// window made: one thread takes both windows' events. Nothing has asked the application to end when the end
// begins; a thread of the test's asks 600 ms later, and looks on the way whether the windows are still there.
// The end returns only then, with the event thread gone. The preview then serves a second stage, with a
// thread of its own, and a stage that never opened a display ends without touching one.
void the_end_waits_for_the_thread(const fs::path& games) {
  const std::string name = "the end";
  auto first = make_stage(games);
  auto second = make_stage(games);
  second->context->index = 1;
  for (HmApp* app : {first->context.get(), second->context.get()}) {
    app->config.sink_bin_sub_bin_config[0].render_config.width = 200;
    app->config.sink_bin_sub_bin_config[0].render_config.height = 100;
  }
  // A preview that was made before this one and is gone takes nothing of this one's with it: the thread
  // that starts below is this preview's.
  auto earlier = std::make_unique<Owner>();
  Owner owner;
  earlier.reset();
  const Contexts contexts = {first->context, second->context};
  owner.current_stage = 1;
  owner.stage_app_contexts[1] = contexts;
  std::map<int, guintptr>& windows = owner.stage_windows[1];
  auto owned = std::make_shared<std::set<guintptr>>();
  absl::Status opened = owner.preview->OpenWindows(contexts);
  expect(opened.ok(), name + ": the display opens: " + opened.ToString());
  if (!opened.ok())
    return;
  const std::set<int> before = tasks();
  owner.preview->MakeWindows(contexts, 0, windows, owned);
  owner.preview->MakeWindows(contexts, 1, windows, owned);
  const Window window = windows.count(0) ? windows[0] : 0;
  const Window other = windows.count(1) ? windows[1] : 0;
  expect(window != 0 && other != 0 && window != other && owned->size() == 2, name + ": each context has a window made");
  int event_thread = 0;
  expect(
      until([&] { return (event_thread = started_since(before)) != 0; }, 2000),
      name + ": two windows made start one thread, not two");
  std::atomic<bool> still_there{true};
  const auto began = std::chrono::steady_clock::now();
  std::thread asks([&] {
    g_usleep(400000);
    still_there = on_root(window) || on_root(other);
    g_usleep(200000);
    owner.quit = TRUE;
  });
  owner.preview->EndWindows(1, owned);
  const auto took =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  asks.join();
  expect(
      took >= 550,
      name + ": the stage's end waits until the event thread has been asked to end: " + std::to_string(took) + " ms");
  expect(!still_there, name + ": the windows are destroyed before the end waits for the thread");
  expect(
      event_thread != 0 && until([&] { return !runs(event_thread); }, 2000),
      name + ": the event thread is gone once the stage has ended");
  expect(windows.size() == 2 && windows[0] == 0 && windows[1] == 0, name + ": the stage's windows are zeroed");
  expect(
      until([&] { return !on_root(window) && !on_root(other); }), name + ": the windows the stage made are destroyed");

  // A second stage of the same preview: the display is opened again and a thread started again.
  owner.quit = FALSE;
  owner.current_stage = 2;
  const Contexts again = {first->context};
  owner.stage_app_contexts[2] = again;
  std::map<int, guintptr>& later = owner.stage_windows[2];
  auto owned_later = std::make_shared<std::set<guintptr>>();
  opened = owner.preview->OpenWindows(again);
  expect(opened.ok(), name + ": the display opens for a second stage: " + opened.ToString());
  if (!opened.ok())
    return;
  const std::set<int> before_second = tasks();
  owner.preview->MakeWindows(again, 0, later, owned_later);
  int second_thread = 0;
  expect(
      until([&] { return (second_thread = started_since(before_second)) != 0; }, 2000),
      name + ": the second stage's window starts a thread again");
  const Window third = later.count(0) ? later[0] : 0;
  expect(third != 0 && on_root(third), name + ": the second stage's window stands");
  // The window manager asks this window to close, with no main loop and no scan of players: the application
  // is asked to end and no scan is interrupted.
  send_message(third, "WM_PROTOCOLS", "WM_DELETE_WINDOW");
  expect(
      until([&] { return owner.quit == TRUE; }),
      name + ": the request to close asks the application to end where it has no main loop");
  expect(owner.player_scan_interrupted == 0, name + ": and interrupts no scan where none is under way");
  owner.quit = TRUE;
  owner.preview->EndWindows(2, owned_later);
  expect(
      second_thread != 0 && until([&] { return !runs(second_thread); }, 2000),
      name + ": the second stage's thread is gone once it has ended");
  expect(until([&] { return !on_root(third); }), name + ": the second stage's window is destroyed");
  // A stage that opened no display ends: nothing is left to close a second time (a display closed twice
  // would end the test here), and no thread is joined where none was started.
  const int messages_before = glib_messages.load();
  owner.preview->EndWindows(3, owned_later);
  expect(
      glib_messages.load() == messages_before,
      name + ": the end of a stage without a display joins no thread and warns of nothing");
}

void out_of_time(int) {
  static const char said[] = "FAILED: the test did not end within forty seconds\n";
  if (write(2, said, sizeof said - 1) < 0) {
  }
  _exit(1);
}

} // namespace

int main(int argc, char* argv[]) {
  g_log_set_writer_func(count_messages, nullptr, nullptr);
  XInitThreads();
  signal(SIGALRM, out_of_time);
  alarm(40);
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("application-windows-" + std::to_string(getpid()));
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  fs::create_directories(root / "tmp");
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("TMPDIR", (root / "tmp").c_str(), TRUE);
  g_setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), TRUE);
  g_setenv("CUDA_VISIBLE_DEVICES", "", TRUE);
  g_setenv("HM_GAME_DIR", games.c_str(), TRUE);
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  g_unsetenv("WAYLAND_DISPLAY");
  g_unsetenv("XAUTHORITY");
  g_unsetenv("DISPLAY");

  // The display first, while this process has one thread: the one the caller names, or a server of the
  // test's own.
  const char* const named = g_getenv("HSTREAM_TEST_DISPLAY");
  const std::string display = named && *named ? std::string(named) : start_server(root);
  if (display.empty())
    return 1;
  g_setenv("DISPLAY", display.c_str(), TRUE);
  check = XOpenDisplay(nullptr);
  if (!check) {
    std::cerr << "FAILED: the test cannot open its own display " << display << '\n';
    end_server();
    return 1;
  }
  const KeyCode p = XKeysymToKeycode(check, XK_P), r = XKeysymToKeycode(check, XK_R), q = XKeysymToKeycode(check, XK_Q);
  if (!p || !r || !q || p == r || p == q || r == q) {
    std::cerr << "FAILED: the display has no three keys P, R and Q\n";
    end_server();
    return 1;
  }

  g_setenv("GST_REGISTRY", (root / "registry.bin").c_str(), TRUE);
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH", "", TRUE);
  gst_init(&argc, &argv);
  g_set_print_handler(keep_print);

  one_window_and_its_keys(games);
  the_launchs_window_and_a_made_one(games);
  tiles_and_what_is_dropped(games);
  one_tile(games);
  two_windows_with_tiles(games);
  a_key_behind_the_one_that_ends(games);
  the_end_waits_for_the_thread(games);

  g_set_print_handler(nullptr);
  end_server();
  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "NVIDIA's windows are made, take their events and end as the application's own code did, on display "
            << display << ": ok\n";
  return 0;
}
