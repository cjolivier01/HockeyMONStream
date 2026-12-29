// NVIDIA's side of the application's preview and windows (DeepStreamApplicationPreview.cpp), on graphs the
// test makes.
//
// The side is asked through ApplicationPreview.h, as the application asks it, with an owner that is the
// test's: the launch's windows, the route owner, the channels' table and the rest of what the side is handed
// are the test's own variables. The graphs are stand-ins of the bins the side reads: an output bin with its
// tee, a stitcher's bin with its output tee, an element that stands for the tracker, and cameras each with a
// tee, a queue and a sink. Nothing is started: a graph is built, read and taken down again.
//
// What is held: which elements the builder makes for each channel and where, by name and factory; what it
// sets on them; how they are linked; what it registers with the route owner and records in the table; what
// it prints; what the rate limit's probe does with the pictures and caps pushed through a channel's gate;
// what it leaves when an attachment fails; what a pacer on the pipeline changes, and that a channel's elements
// go with the graph; how many pictures a camera's branch then takes behind the one its sink has, pushed through
// its gates and its queue; the older renderer's branches, and with a window sink of the test's
// own which window each camera's sink is given; the sinks a capture
// reads; the render sinks a command gives a window; and the windows' three steps as far as they go without
// an X server. The windows the side makes on a display, and the thread that takes their events, are held by
// no case here: no display is opened, and DISPLAY is taken out of the environment.
//
// It needs no GPU. It loads the SDK's converter plugin; GStreamer's plugin scanner and then this process ask
// for the NVIDIA device's files and, on a host with a device, open them: a trace of the test shows it.
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "hstream/src/libs/common/Status.h"

#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/common/PreviewResolution.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/configurator.h"

#include <glib.h>
#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <nvbufsurface.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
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

namespace {

namespace fs = std::filesystem;
using Contexts = std::vector<std::shared_ptr<HmApp>>;

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

// GLib's warnings and critical messages, counted. A graph that is built right gives none: a property's name
// that an element does not have, a value outside a property's range and an event read as another kind each
// give one, and leave what follows them in the same call undone.
std::atomic<int> glib_messages{0};
std::mutex glib_message_mutex;
std::string last_glib_message;
GLogWriterOutput count_messages(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if ((level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL)) != 0) {
    ++glib_messages;
    for (gsize i = 0; i < count; ++i) {
      if (std::string(fields[i].key) == "MESSAGE" && fields[i].value) {
        const char* text = static_cast<const char*>(fields[i].value);
        std::lock_guard<std::mutex> lock(glib_message_mutex);
        last_glib_message = fields[i].length < 0 ? std::string(text) : std::string(text, fields[i].length);
      }
    }
  }
  return g_log_writer_default(level, fields, count, nullptr);
}
// True when no warning or critical message came since `before`; `said` is the last one.
bool quiet_since(int before, std::string* said) {
  std::lock_guard<std::mutex> lock(glib_message_mutex);
  *said = last_glib_message;
  return glib_messages.load() == before;
}

std::string printed, complained;
void keep_print(const gchar* text) {
  printed += text;
}
void keep_complaint(const gchar* text) {
  complained += text;
}
std::string take(std::string& kept) {
  std::string text;
  text.swap(kept);
  return text;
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

// A window sink of the test's own for the older renderer's cameras. The real one keeps the window it is given
// to itself; this one writes it down as the sink above does. It has what the builder asks of a window sink:
// the three properties it sets, a pad that takes anything, and the overlay interface.
struct WindowSink {
  GstElement parent;
  gboolean set[3];
};
struct WindowSinkClass {
  GstElementClass parent;
};
GstStaticPadTemplate window_sink_pad =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
G_DEFINE_TYPE_WITH_CODE(
    WindowSink,
    window_sink,
    GST_TYPE_ELEMENT,
    G_IMPLEMENT_INTERFACE(GST_TYPE_VIDEO_OVERLAY, overlay_sink_interface))
void window_sink_set_property(GObject* object, guint id, const GValue* value, GParamSpec*) {
  reinterpret_cast<WindowSink*>(object)->set[id - 1] = g_value_get_boolean(value);
}
void window_sink_get_property(GObject* object, guint id, GValue* value, GParamSpec*) {
  g_value_set_boolean(value, reinterpret_cast<WindowSink*>(object)->set[id - 1]);
}
void window_sink_class_init(WindowSinkClass* type) {
  GObjectClass* object = G_OBJECT_CLASS(type);
  object->set_property = window_sink_set_property;
  object->get_property = window_sink_get_property;
  const char* const names[] = {"sync", "async", "enable-last-sample"};
  for (guint id = 1; id <= 3; ++id)
    g_object_class_install_property(
        object, id, g_param_spec_boolean(names[id - 1], names[id - 1], names[id - 1], TRUE, G_PARAM_READWRITE));
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(type), &window_sink_pad);
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(type), "window sink", "Sink/Video", "writes down the window it is given", "the test");
}
void window_sink_init(WindowSink* sink) {
  for (gboolean& flag : sink->set)
    flag = TRUE;
  gst_element_add_pad(GST_ELEMENT(sink), gst_pad_new_from_static_template(&window_sink_pad, "sink"));
}

// The gates of the channels a case watches, in the order their `active` is set.
std::vector<std::string> gates_set;
void gate_is_set(GObject*, GParamSpec*, gpointer label) {
  gates_set.push_back(static_cast<const char*>(label));
}

// The four helpers of the application's that the side is handed, as the test has them.
bool low_profile = false;
int profile_asked = 0;
int profile_asked_of_another = 0;
YAML::Node profile_expected;
bool low_gpu_memory_profile(const YAML::Node& config) {
  ++profile_asked;
  if (!config.is(profile_expected))
    ++profile_asked_of_another;
  return low_profile;
}
std::set<GstElement*> own_window;
bool manages_its_own_window(GstElement* sink) {
  return own_window.count(sink) != 0;
}
std::vector<GstElement*> reported;
void report_last_render_sample(GstElement* sink) {
  reported.push_back(sink);
}
absl::Status converter_answer = absl::OkStatus();
std::vector<std::string> converter_contexts;
absl::Status select_video_converter_for_element_creation(const NvDsConfig&, const char* context) {
  converter_contexts.push_back(context);
  return converter_answer;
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
  // What the side asked of the two reconciliations.
  int applied{0};
  bool applied_sinks{false};
  bool apply_answer{true};
  int updated{0};
  std::unique_ptr<hm::application::Preview> preview;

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
        .apply_preview_overlay_state =
            [this](const hm::pipeline_internal::PreviewOverlaySelection&, bool apply_sinks) {
              ++applied;
              applied_sinks = apply_sinks;
              return apply_answer;
            },
        .update_preview_overlay_producers =
            [this] {
              ++updated;
              return true;
            },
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
    });
  }
};

GstElement* make(const char* factory, const std::string& name) {
  GstElement* element = gst_element_factory_make(factory, name.c_str());
  if (!element) {
    std::cerr << "the test cannot make a " << factory << '\n';
    std::exit(2);
  }
  return element;
}

void link_tee(GstElement* tee, GstElement* target) {
  GstPad* out = gst_element_request_pad_simple(tee, "src_%u");
  GstPad* in = gst_element_get_static_pad(target, "sink");
  if (!out || !in || gst_pad_link(out, in) != GST_PAD_LINK_OK) {
    std::cerr << "the test cannot link a tee\n";
    std::exit(2);
  }
  gst_object_unref(in);
  gst_object_unref(out);
}

// A context with its game's configuration and a graph of stand-ins: the pipeline holds an output bin (a tee
// with one branch already), a stitcher's bin (an element and its output tee), optionally an element that
// stands for the tracker with something behind it, and a bin of `cameras` cameras, each a tee, the queue of
// its own branch and that branch's sink.
struct Graph {
  std::shared_ptr<HmApp> context;
  GstElement* pipeline{nullptr};
  GstElement* output{nullptr};
  GstElement* output_tee{nullptr};
  GstElement* stitcher{nullptr};
  GstElement* stitcher_tee{nullptr};
  GstElement* tracker{nullptr};
  std::vector<GstElement*> camera_bins, camera_tees, camera_queues, camera_sinks;

  ~Graph() {
    if (pipeline) {
      gst_element_set_state(pipeline, GST_STATE_NULL);
      gst_object_unref(pipeline);
    }
  }
};

int games_made = 0;

std::unique_ptr<Graph> make_graph(const fs::path& games, bool tracked, unsigned cameras) {
  auto graph = std::make_unique<Graph>();
  const std::string game = "game-" + std::to_string(games_made++);
  fs::create_directories(games / game / "_hockeymon");
  graph->context = std::make_shared<HmApp>(game, "", 0);
  const absl::Status loaded = graph->context->load_config();
  if (!loaded.ok()) {
    std::cerr << "the test's game does not load: " << loaded << '\n';
    std::exit(2);
  }
  HmApp& app = *graph->context;
  app.config.hmsticher_config.gpu_id = 3;
  graph->pipeline = gst_pipeline_new(("pipeline-" + game).c_str());
  app.pipeline.pipeline = graph->pipeline;

  graph->output = gst_bin_new("sink_bin");
  graph->output_tee = make("tee", "sink_bin_tee");
  GstElement* archive = make("fakesink", "archive");
  gst_bin_add_many(GST_BIN(graph->output), graph->output_tee, archive, nullptr);
  link_tee(graph->output_tee, archive);
  gst_bin_add(GST_BIN(graph->pipeline), graph->output);
  app.pipeline.instance_bins[0].sink_bin.bin = graph->output;
  app.pipeline.instance_bins[0].sink_bin.tee = graph->output_tee;

  graph->stitcher = gst_bin_new("hmstitcher_bin");
  GstElement* stitch = make("identity", "hmstitcher0");
  graph->stitcher_tee = make("tee", "hmstitcher_output_tee");
  GstElement* stitched_out = make("fakesink", "stitched-out");
  gst_bin_add_many(GST_BIN(graph->stitcher), stitch, graph->stitcher_tee, stitched_out, nullptr);
  gst_element_link(stitch, graph->stitcher_tee);
  link_tee(graph->stitcher_tee, stitched_out);
  gst_bin_add(GST_BIN(graph->pipeline), graph->stitcher);
  app.pipeline.hmstitcher_bin.bin = graph->stitcher;
  app.pipeline.hmstitcher_bin.elem_hmstitcher = stitch;
  app.pipeline.hmstitcher_bin.output_tee = graph->stitcher_tee;

  if (tracked) {
    graph->tracker = make("identity", "tracker");
    GstElement* after = make("fakesink", "after-tracker");
    gst_bin_add_many(GST_BIN(graph->pipeline), graph->tracker, after, nullptr);
    gst_element_link(graph->tracker, after);
    app.pipeline.common_elements.tracker_bin.bin = graph->tracker;
  }

  app.pipeline.multi_src_bin.bin = gst_bin_new("multi_src_bin");
  gst_bin_add(GST_BIN(graph->pipeline), app.pipeline.multi_src_bin.bin);
  app.pipeline.multi_src_bin.num_bins = cameras;
  for (unsigned index = 0; index < cameras; ++index) {
    const std::string n = std::to_string(index);
    GstElement* bin = gst_bin_new(("src_sub_bin" + n).c_str());
    GstElement* tee = make("tee", "tee");
    GstElement* queue = make("queue", "fakesink_queue");
    GstElement* sink = make("fakesink", "src_fakesink");
    gst_bin_add_many(GST_BIN(bin), tee, queue, sink, nullptr);
    link_tee(tee, queue);
    gst_element_link(queue, sink);
    gst_bin_add(GST_BIN(app.pipeline.multi_src_bin.bin), bin);
    NvDsSrcBin& source = app.pipeline.multi_src_bin.sub_bins[index];
    source.bin = bin;
    source.tee = tee;
    source.fakesink_queue = queue;
    source.fakesink = sink;
    app.config.multi_source_config[index].gpu_id = 5 + index;
    graph->camera_bins.push_back(bin);
    graph->camera_tees.push_back(tee);
    graph->camera_queues.push_back(queue);
    graph->camera_sinks.push_back(sink);
  }
  return graph;
}

// The budget the builder reports: the configuration's for a desktop preview, for the memory profile.
guint64 budget(const Graph& graph, bool low = false) {
  const auto limits = hm::preview::ReadDesktopResolution(graph.context->configurator().config(), low);
  return limits.ok() ? limits->max_gpu_bytes : 0;
}

std::string factory_of(GstElement* element) {
  GstElementFactory* factory = element ? gst_element_get_factory(element) : nullptr;
  return factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "";
}

// The element of that name directly in `parent`, borrowed; null where there is none.
GstElement* child(GstElement* parent, const std::string& name) {
  GstElement* found = gst_bin_get_by_name(GST_BIN(parent), name.c_str());
  if (!found)
    return nullptr;
  const bool direct = GST_OBJECT_PARENT(found) == GST_OBJECT(parent);
  gst_object_unref(found);
  return direct ? found : nullptr;
}

unsigned children(GstElement* parent) {
  return static_cast<unsigned>(g_list_length(GST_BIN_CHILDREN(parent)));
}

unsigned source_pads(GstElement* element) {
  return static_cast<unsigned>(g_list_length(element->srcpads));
}

// The element behind `element`'s only source pad, borrowed; for a tee, behind the pad of that number.
GstElement* behind(GstElement* element, int tee_pad = -1) {
  GstPad* out = nullptr;
  if (tee_pad >= 0)
    out = gst_element_get_static_pad(element, ("src_" + std::to_string(tee_pad)).c_str());
  else
    out = gst_element_get_static_pad(element, "src");
  GstPad* peer = out ? gst_pad_get_peer(out) : nullptr;
  GstElement* owner = nullptr;
  if (peer) {
    GstObject* parent = GST_OBJECT_PARENT(peer);
    owner = GST_IS_ELEMENT(parent) ? GST_ELEMENT(parent) : nullptr;
    gst_object_unref(peer);
  }
  if (out)
    gst_object_unref(out);
  return owner;
}

std::string text_property(GstElement* element, const char* name) {
  gchar* value = nullptr;
  g_object_get(element, name, &value, nullptr);
  const std::string text = value ? value : "";
  g_free(value);
  return text;
}
guint64 wide_property(GstElement* element, const char* name) {
  guint64 value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
guint number_property(GstElement* element, const char* name) {
  guint value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
gint signed_property(GstElement* element, const char* name) {
  gint value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
bool flag_property(GstElement* element, const char* name) {
  gboolean value = FALSE;
  g_object_get(element, name, &value, nullptr);
  return value != FALSE;
}

// One channel's branch as the builder leaves it: six elements under `prefix` in `parent`, in the order
// `first` gives the queue (the cameras' queue stands second, the others' fourth), with what is set on them.
void expect_branch(
    const std::string& name,
    const Owner& owner,
    const std::string& channel,
    GstElement* parent,
    const std::string& prefix,
    GstElement* queue,
    bool queue_second,
    guint64 window,
    guint gpu,
    bool active,
    bool realtime,
    guint queue_frames) {
  GstElement* ingress = child(parent, prefix + "ingress_isolation");
  GstElement* drain = child(parent, prefix + "isolation");
  GstElement* converter = child(parent, prefix + "converter");
  GstElement* caps = child(parent, prefix + "caps");
  GstElement* sink = child(parent, prefix + "sink");
  expect(
      ingress && drain && converter && caps && sink && queue, name + ": the six elements stand in the channel's bin");
  if (!(ingress && drain && converter && caps && sink && queue))
    return;
  expect(factory_of(ingress) == "hmpreviewisolation", name + ": the ingress gate is a preview gate");
  expect(factory_of(drain) == "hmpreviewisolation", name + ": the drain gate is a preview gate");
  expect(
      factory_of(converter) == hm::deepstream::video_converter_element_name(),
      name + ": the converter is the configuration's: " + factory_of(converter));
  expect(factory_of(caps) == "capsfilter", name + ": the caps are a caps filter");
  expect(factory_of(sink) == "hmgpupreviewsink", name + ": the sink is the GPU preview sink");
  expect(factory_of(queue) == "queue", name + ": the queue is a queue");
  if (queue_second) {
    expect(
        behind(ingress) == queue && behind(queue) == drain && behind(drain) == converter,
        name + ": gate, the camera's queue, gate, converter");
  } else {
    expect(
        behind(ingress) == converter && behind(caps) == queue && behind(queue) == drain && behind(drain) == sink,
        name + ": gate, converter, caps, queue, gate, sink");
  }
  expect(behind(converter) == caps, name + ": the converter feeds its caps");
  if (queue_second)
    expect(behind(caps) == sink, name + ": the caps feed the sink");

  const auto recorded = owner.ui_preview_channels.find(channel);
  expect(recorded != owner.ui_preview_channels.end(), name + ": the channel is recorded in the table");
  if (recorded != owner.ui_preview_channels.end())
    expect(
        recorded->second.ingress_isolation == ingress && recorded->second.isolation == drain &&
            recorded->second.sink == sink,
        name + ": the table holds the channel's two gates and its sink");

  for (GstElement* gate : {ingress, drain}) {
    expect(text_property(gate, "channel") == channel, name + ": a gate is named for the channel");
    expect(
        wide_property(gate, "generation") == owner.preview_routes.operation_generation(),
        name + ": a gate has the owner's generation");
    expect(
        flag_property(gate, "active") == active, name + ": a gate is open only where its channel is the selected one");
  }
  expect(
      wide_property(sink, "window-id") == window, name + ": the sink draws into the launch's window for the channel");
  expect(
      number_property(sink, "gpu-id") == gpu,
      name + ": the sink is on the channel's device: " + std::to_string(number_property(sink, "gpu-id")));
  expect(text_property(sink, "channel") == channel, name + ": the sink is named for the channel");
  expect(
      wide_property(sink, "generation") == owner.preview_routes.operation_generation(),
      name + ": the sink has the owner's generation");
  expect(flag_property(sink, "sync") == realtime, name + ": the sink keeps time only at normal speed");
  expect(
      !flag_property(sink, "async") && !flag_property(sink, "qos") && !flag_property(sink, "enable-last-sample"),
      name + ": the sink neither prerolls, drops late pictures nor retains one");
  gint64 lateness = 0;
  g_object_get(sink, "max-lateness", &lateness, nullptr);
  expect(lateness == -1, name + ": no picture is too late for the sink");
  expect(number_property(converter, "gpu-id") == gpu, name + ": the converter is on the channel's device");
  expect(
      signed_property(converter, "compute-hw") == 1,
      name + ": the converter computes on the GPU: " + std::to_string(signed_property(converter, "compute-hw")));
  expect(
      signed_property(converter, "nvbuf-memory-type") == NVBUF_MEM_CUDA_DEVICE,
      name + ": the converter's pictures are in the device's memory: " +
          std::to_string(signed_property(converter, "nvbuf-memory-type")));
  expect(
      number_property(converter, "output-buffers") == 1,
      name + ": the converter keeps one picture where playback is not paced: " +
          std::to_string(number_property(converter, "output-buffers")));
  expect(
      signed_property(queue, "leaky") == (realtime ? 0 : 2),
      name + ": the queue drops old pictures unless playback is at normal speed");
  expect(
      number_property(queue, "max-size-buffers") == queue_frames,
      name + ": the queue holds " + std::to_string(queue_frames) +
          " pictures: " + std::to_string(number_property(queue, "max-size-buffers")));
  expect(
      number_property(queue, "max-size-bytes") == 0 && wide_property(queue, "max-size-time") == 0,
      name + ": the queue is bounded by pictures alone");
  expect(
      g_object_get_data(G_OBJECT(queue), "hstream-desktop-preview-queue") != nullptr,
      name + ": the queue is marked as a desktop preview's");
  GstPad* probed = gst_element_get_static_pad(ingress, "src");
  expect(probed && GST_PAD(probed)->num_probes == 1, name + ": the ingress gate's output has the rate limit's probe");
  if (probed)
    gst_object_unref(probed);
}

// Nothing asked for: nothing made, nothing said, and the converter not selected.
void nothing_asked(const fs::path& games) {
  auto graph = make_graph(games, true, 2);
  Owner owner;
  converter_contexts.clear();
  take(printed);
  take(complained);
  const unsigned before = children(graph->pipeline);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), "a launch without preview windows builds nothing and succeeds: " + status.ToString());
  expect(
      children(graph->pipeline) == before && children(graph->output) == 2 && source_pads(graph->output_tee) == 1,
      "nothing is added to the graph");
  expect(owner.ui_preview_channels.empty() && owner.preview_routes.channels().empty(), "no channel and no route");
  expect(take(printed).empty() && take(complained).empty(), "nothing is printed");
  expect(converter_contexts.empty() && owner.applied == 0 && owner.updated == 0, "nothing of the application is asked");
}

// Before the preview's elements are registered a channel cannot be made: the status names the channel, and
// the graph is as it was.
void attachment_fails(const fs::path& games) {
  auto graph = make_graph(games, true, 1);
  Owner owner;
  owner.ui_preview_window_ids = {{"program", 101}};
  owner.preview_routes.initialize_selection("program", 1);
  take(printed);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(absl::IsInternal(status), "a Program channel that cannot be made is an internal error: " + status.ToString());
  expect(
      std::string(status.message()).rfind("Could not attach the GPU-native Program preview: ", 0) == 0,
      "the status says which preview could not be attached: " + std::string(status.message()));
  expect(
      children(graph->output) == 2 && source_pads(graph->output_tee) == 1,
      "the failed channel leaves nothing in the output bin and no pad on its tee");
  expect(
      owner.ui_preview_channels.empty() && owner.preview_routes.channels().empty(),
      "the failed channel is neither recorded nor routed");
  expect(owner.applied == 0 && owner.updated == 0, "the overlays are not reconciled after a failure");
  expect(take(printed).empty(), "a failed build prints no record");
}

// Program and Stitched for a graph with a tracker: Program at the output bin's tee, Stitched behind the
// tracker through a tee of its own.
void program_and_tracked_stitched(const fs::path& games, bool realtime) {
  const std::string name = std::string("Program and tracked Stitched") + (realtime ? ", normal speed" : "");
  set_render_playback_realtime(realtime ? TRUE : FALSE);
  auto graph = make_graph(games, true, 2);
  Owner owner;
  owner.ui_preview_window_ids = {{"program", 101}, {"stitched", 102}};
  owner.preview_routes.initialize_selection("stitched", 4);
  // Pose and jerseys. The sink keeps the analytics layers of a selection; boxes are its own switch.
  owner.player_drawing_layers = 6;
  converter_contexts.clear();
  take(printed);
  take(complained);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  expect(
      converter_contexts == std::vector<std::string>{"GPU-native previews"},
      name + ": the converter is selected once, for the GPU-native previews");
  expect_branch(
      name + ", Program",
      owner,
      "program",
      graph->output,
      "program_gpu_preview_",
      child(graph->output, "program_gpu_preview_queue"),
      false,
      101,
      3,
      false,
      realtime,
      1);
  expect(
      children(graph->output) == 8 && source_pads(graph->output_tee) == 2,
      name + ": the output bin gained six elements and its tee one pad");
  GstElement* stitched_tee = child(graph->pipeline, "stitched_tracking_gpu_preview_tee");
  expect(
      stitched_tee && factory_of(stitched_tee) == "tee",
      name + ": a tee of the Stitched channel's own stands in the pipeline");
  expect(stitched_tee && behind(graph->tracker) == stitched_tee, name + ": that tee stands behind the tracker");
  expect_branch(
      name + ", Stitched",
      owner,
      "stitched",
      graph->pipeline,
      "stitched_gpu_preview_",
      child(graph->pipeline, "stitched_gpu_preview_queue"),
      false,
      102,
      3,
      true,
      realtime,
      1);
  expect(
      children(graph->stitcher) == 3 && source_pads(graph->stitcher_tee) == 1,
      name + ": the stitcher's bin is untouched");
  const HmStitcherBin& stitcher = graph->context->pipeline.hmstitcher_bin;
  expect(
      !stitcher.preview_queue && !stitcher.preview_sink && !stitcher.preview_isolation,
      name + ": the stitcher's own preview members stay empty");
  expect(owner.ui_preview_channels.size() == 2, name + ": two channels are recorded");
  expect(
      owner.preview_routes.channels() == std::vector<std::string>({"program", "stitched"}),
      name + ": two routes are registered");
  expect(owner.preview_routes.selected_channel() == "stitched", name + ": the selection stands");
  expect(
      owner.applied == 1 && owner.applied_sinks && owner.updated == 0,
      name + ": the overlay state is applied once, to the sinks, and the producers are not updated apart");
  for (const char* channel : {"program", "stitched"}) {
    GstElement* sink = owner.ui_preview_channels[channel].sink;
    expect(
        number_property(sink, "player-drawing-layers") == 6,
        name + ": the " + channel +
            " sink draws the command's layers: " + std::to_string(number_property(sink, "player-drawing-layers")));
    // This owner names no game, so the mask's path is the one below no game's directory.
    const std::string mask = text_property(sink, "rink-mask-file");
    expect(
        mask == "_hockeymon/rink_mask_0.png",
        name + ": the " + channel + " sink is given the rink mask's path: " + mask);
  }
  const std::string said = take(printed);
  expect(
      said.rfind("HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=", 0) == 0 &&
          said.find(" routes=2\n") == said.size() - 10 && said.find('\n') == said.size() - 1,
      name + ": one record, of the memory budget and two routes: " + said);
  expect(take(complained).empty(), name + ": nothing is complained of");
  expect(!owner.rink_map_preview_active, name + ": the rink's map is not drawn where it was not requested");

  // The registered routes open and close the channel's two gates and renumber its sink. Which of a route's
  // callbacks is which gate's is seen in the order: the route owner closes the channel it leaves at the
  // first callback's gate and then at the second's, and opens the channel it turns to at the second's and
  // then at the first's. The first is the ingress gate's, so nothing enters a branch that is being drained
  // and nothing is let into one whose drain is still shut.
  gates_set.clear();
  const std::pair<GstElement*, const char*> watched_gates[] = {
      {owner.ui_preview_channels["program"].ingress_isolation, "Program's ingress"},
      {owner.ui_preview_channels["program"].isolation, "Program's drain"},
      {owner.ui_preview_channels["stitched"].ingress_isolation, "Stitched's ingress"},
      {owner.ui_preview_channels["stitched"].isolation, "Stitched's drain"},
  };
  std::vector<gulong> gate_handlers;
  for (const auto& [gate, label] : watched_gates)
    gate_handlers.push_back(
        g_signal_connect(gate, "notify::active", G_CALLBACK(gate_is_set), const_cast<char*>(label)));
  const auto result = owner.preview_routes.select_current("program", 9, [] {});
  for (size_t index = 0; index < gate_handlers.size(); ++index)
    g_signal_handler_disconnect(watched_gates[index].first, gate_handlers[index]);
  {
    std::string order;
    for (const std::string& gate : gates_set)
      order += (order.empty() ? "" : ", ") + gate;
    expect(
        gates_set ==
            std::vector<std::string>(
                {"Stitched's ingress", "Stitched's drain", "Program's drain", "Program's ingress"}),
        name +
            ": a switch from Stitched to Program sets Stitched's ingress gate, its drain gate, Program's drain "
            "gate and its ingress gate, in that order, and set: " +
            order);
  }
  expect(
      result.status == hm::preview::RouteOwner::Status::kActivated,
      name + ": Program can be selected through its route");
  const auto& program = owner.ui_preview_channels["program"];
  const auto& stitched = owner.ui_preview_channels["stitched"];
  expect(
      flag_property(program.ingress_isolation, "active") && flag_property(program.isolation, "active"),
      name + ": selecting Program opens its two gates");
  expect(
      !flag_property(stitched.ingress_isolation, "active") && !flag_property(stitched.isolation, "active"),
      name + ": and closes Stitched's");
  expect(
      wide_property(program.sink, "generation") == 9 && wide_property(program.isolation, "generation") == 9 &&
          wide_property(program.ingress_isolation, "generation") == 9,
      name + ": the selected route has the operation's generation, at both gates and the sink");
  // Selecting the channel that is selected arms it again, under the new operation's number.
  const auto rearmed = owner.preview_routes.select_current("program", 12, [] {});
  expect(
      rearmed.status == hm::preview::RouteOwner::Status::kActivated &&
          wide_property(program.sink, "generation") == 12 &&
          wide_property(program.ingress_isolation, "generation") == 12 &&
          wide_property(program.isolation, "generation") == 12,
      name + ": selecting Program again arms its sink and both gates under the new number");

  // A second build of the whole takes the first one's routes and records out before it attaches: a route
  // that still stood would refuse the second graph's of the same name.
  {
    auto second = make_graph(games, true, 2);
    const absl::Status again = owner.preview->Build({second->context}, false, false);
    expect(again.ok(), name + ": a second build of the whole, on another graph, succeeds: " + again.ToString());
    expect(
        owner.preview_routes.channels() == std::vector<std::string>({"program", "stitched"}) &&
            owner.ui_preview_channels.size() == 2,
        name + ": and leaves two routes and two channels");
    expect(
        owner.ui_preview_channels["program"].sink == child(second->output, "program_gpu_preview_sink"),
        name + ": the table holds the second graph's Program sink");
    owner.preview_routes.forget_routes();
    owner.ui_preview_channels.clear();
  }
  set_render_playback_realtime(FALSE);
}

// Normal speed with the pacer on the pipeline, as the application attaches it before the builder runs. The
// pacer's count of preview frames is then each channel's pool: its converter's pictures and its queue's, a
// camera's queue of decoded frames among them. Each sink is attached to the pacer,
// which gives the sink its processing deadline. And what the builder made goes with the graph: each channel's
// sink and gates are finalized when the pipeline is, so no reference to one is left behind (the rate limit's
// probe holds one to its sink until its pad goes).
int finalized = 0;
void counts_finalized(gpointer, GObject*) {
  ++finalized;
}
void paced(const fs::path& games) {
  const std::string name = "paced";
  auto graph = make_graph(games, true, 1);
  hm::gst::PacedPlaybackSettings settings{};
  settings.device_buffer_us = 200000;
  settings.device_period_us = 10000;
  settings.processing_deadline_ns = 123456789;
  settings.history_frames = 4;
  settings.mapping_timeout_ns = GST_SECOND;
  settings.audio_queue_buffers = 4;
  settings.audio_queue_bytes = 4096;
  settings.preview_frames = 3;
  settings.pause_timeout_ns = GST_SECOND;
  GstPad* ingress = gst_element_get_static_pad(graph->tracker, "sink");
  auto pacer = hm::gst::PacedPlayback::Create(graph->pipeline, ingress, settings);
  gst_object_unref(ingress);
  expect(pacer != nullptr, name + ": the test's pacer is attached to the pipeline");
  if (!pacer)
    return;
  // The pipeline keeps its pacer; the test does not hold it past this line.
  pacer.reset();
  Owner owner;
  owner.ui_preview_window_ids = {{"program", 101}, {"stitched", 102}, {"source0", 103}};
  owner.preview_routes.initialize_selection("program", 2);
  set_render_playback_realtime(TRUE);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  set_render_playback_realtime(FALSE);
  take(printed);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  struct Branch {
    const char* channel;
    GstElement* parent;
    GstElement* queue;
    guint queue_frames;
  };
  const Branch branches[] = {
      {"program", graph->output, child(graph->output, "program_gpu_preview_queue"), 3},
      {"stitched", graph->pipeline, child(graph->pipeline, "stitched_gpu_preview_queue"), 3},
      {"source0", graph->camera_bins[0], graph->camera_queues[0], 3},
  };
  finalized = 0;
  int watched = 0;
  for (const Branch& branch : branches) {
    const std::string which = name + ", " + branch.channel;
    GstElement* converter = child(branch.parent, std::string(branch.channel) + "_gpu_preview_converter");
    const auto recorded = owner.ui_preview_channels.find(branch.channel);
    expect(
        converter && branch.queue && recorded != owner.ui_preview_channels.end(),
        which + ": the channel's branch stands and is recorded");
    if (!(converter && branch.queue && recorded != owner.ui_preview_channels.end()))
      continue;
    GstElement* sink = recorded->second.sink;
    expect(
        number_property(branch.queue, "max-size-buffers") == branch.queue_frames,
        which + ": the queue holds " + std::to_string(branch.queue_frames) + " pictures, and holds " +
            std::to_string(number_property(branch.queue, "max-size-buffers")));
    expect(signed_property(branch.queue, "leaky") == 0, which + ": the queue drops nothing at normal speed");
    expect(
        number_property(converter, "output-buffers") == 3,
        which + ": the converter keeps the pacer's count of pictures, and keeps " +
            std::to_string(number_property(converter, "output-buffers")));
    expect(
        wide_property(sink, "processing-deadline") == settings.processing_deadline_ns,
        which + ": the sink is attached to the pacer, which gives it its processing deadline: " +
            std::to_string(wide_property(sink, "processing-deadline")));
    expect(flag_property(sink, "sync"), which + ": the sink keeps time");
    for (GstElement* made : {sink, recorded->second.ingress_isolation, recorded->second.isolation}) {
      g_object_weak_ref(G_OBJECT(made), counts_finalized, nullptr);
      ++watched;
    }
  }
  // As the stage's cleanup does: the routes and the table first, then the graph.
  owner.preview_routes.forget_routes();
  owner.ui_preview_channels.clear();
  graph.reset();
  expect(
      watched == 9 && finalized == watched,
      name + ": each channel's sink and two gates go with the graph, " + std::to_string(watched) + " of them, and " +
          std::to_string(finalized) + " went");
}

// How far a camera's branch lets its camera run ahead of the picture its sink has, at normal speed with the
// pacer on the pipeline. The pads of the branch's two gates and of its queue are made active, and where the
// converter stood a pad of the test's takes the pictures and keeps the first, as the sink keeps a picture
// until its time. A thread of the test's then pushes pictures into the ingress gate, as the camera's tee
// does. The queue takes the pacer's count behind the picture that is kept, and the push after those waits.
//
// What rests on that and is not held here: in the application the camera's tee gives each picture to the
// Program path before it gives it to this branch, so the Program path has by then been handed two pictures
// more than the count and gets no other until the kept one goes; the barrier that pairs the two cameras
// stands before that tee; and the source lets out the audio a picture's time waits for only up to the
// newest pair. Neither the tee's order, the barrier, the audio's gate nor the rate a run plays at is this
// case's: the rate needs the decoders, a sound device that keeps time and the preview's window.
struct KeptPicture {
  std::mutex mutex;
  std::condition_variable changed;
  bool keeping{true};
  int arrived{0};
};
void a_camera_runs_ahead(const fs::path& games) {
  const std::string name = "a camera runs ahead";
  constexpr guint kCount = 3;
  constexpr int kPictures = kCount + 4;
  constexpr auto kHostDeadline = std::chrono::seconds(30);
  auto graph = make_graph(games, true, 1);
  hm::gst::PacedPlaybackSettings settings{};
  settings.device_buffer_us = 200000;
  settings.device_period_us = 10000;
  settings.history_frames = 4;
  settings.mapping_timeout_ns = GST_SECOND;
  settings.audio_queue_buffers = 4;
  settings.audio_queue_bytes = 4096;
  settings.preview_frames = kCount;
  settings.pause_timeout_ns = GST_SECOND;
  GstPad* recorded = gst_element_get_static_pad(graph->tracker, "sink");
  const bool attached = hm::gst::PacedPlayback::Create(graph->pipeline, recorded, settings) != nullptr;
  gst_object_unref(recorded);
  expect(attached, name + ": the test's pacer is attached to the pipeline");
  if (!attached)
    return;
  Owner owner;
  owner.ui_preview_window_ids = {{"source0", 103}};
  owner.preview_routes.initialize_selection("source0", 2);
  set_render_playback_realtime(TRUE);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  set_render_playback_realtime(FALSE);
  take(printed);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  const hm::application::PreviewChannel channel = owner.ui_preview_channels["source0"];
  GstElement* queue = graph->camera_queues[0];
  GstPad* input = gst_element_get_static_pad(channel.ingress_isolation, "sink");
  GstPad* output = gst_element_get_static_pad(channel.isolation, "src");
  GstPad* converter = gst_pad_get_peer(output);
  KeptPicture kept;
  GstPad* keeper = gst_pad_new("keeper", GST_PAD_SINK);
  gst_pad_set_element_private(keeper, &kept);
  gst_pad_set_chain_function(
      keeper, +[](GstPad* pad, GstObject*, GstBuffer* picture) -> GstFlowReturn {
        auto& kept = *static_cast<KeptPicture*>(gst_pad_get_element_private(pad));
        std::unique_lock<std::mutex> lock(kept.mutex);
        ++kept.arrived;
        kept.changed.notify_all();
        kept.changed.wait(lock, [&] { return !kept.keeping; });
        gst_buffer_unref(picture);
        return GST_FLOW_OK;
      });
  gst_pad_set_event_function(
      keeper, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
        gst_event_unref(event);
        return TRUE;
      });
  gst_pad_set_query_function(
      keeper, +[](GstPad* pad, GstObject* parent, GstQuery* query) -> gboolean {
        if (GST_QUERY_TYPE(query) == GST_QUERY_ACCEPT_CAPS) {
          gst_query_set_accept_caps_result(query, TRUE);
          return TRUE;
        }
        return gst_pad_query_default(pad, parent, query);
      });
  // From the far end back, as a graph that starts makes its pads active.
  std::vector<GstPad*> pads{keeper};
  for (GstElement* element : {channel.isolation, queue, channel.ingress_isolation})
    for (const char* pad : {"src", "sink"})
      pads.push_back(gst_element_get_static_pad(element, pad));
  bool stands = converter && gst_pad_unlink(output, converter);
  for (GstPad* pad : pads)
    stands = gst_pad_set_active(pad, TRUE) && stands;
  stands = stands && gst_pad_link(output, keeper) == GST_PAD_LINK_OK;
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  GstCaps* caps = gst_caps_from_string("video/x-raw, width=(int)16, height=(int)16");
  stands = stands && gst_pad_send_event(input, gst_event_new_stream_start("a-camera")) &&
      gst_pad_send_event(input, gst_event_new_caps(caps)) && gst_pad_send_event(input, gst_event_new_segment(&segment));
  gst_caps_unref(caps);
  expect(stands, name + ": the camera's branch takes pictures up to the test's pad");
  std::atomic<int> taken{0};
  std::thread camera;
  if (stands) {
    camera = std::thread([&] {
      for (int index = 0; index < kPictures; ++index) {
        GstBuffer* picture = gst_buffer_new();
        GST_BUFFER_PTS(picture) = gst_util_uint64_scale(index, GST_SECOND * 1001, 60000);
        if (gst_pad_chain(input, picture) != GST_FLOW_OK)
          return;
        ++taken;
      }
    });
    // Until the queue is full behind the kept picture and the thread that pushes has counted the push that
    // filled it, however long the host takes over that. Then long enough to see that the next push waits: a
    // thread the host held back all that time could only hide a push that should not have been taken.
    const auto deadline = std::chrono::steady_clock::now() + kHostDeadline;
    const auto full = [&] {
      std::lock_guard<std::mutex> lock(kept.mutex);
      return kept.arrived == 1 &&
          number_property(queue, "current-level-buffers") >= number_property(queue, "max-size-buffers");
    };
    const int filling = int(number_property(queue, "max-size-buffers")) + 1;
    while (!(full() && taken.load() >= filling) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const int ahead = taken.load();
    expect(
        full() && number_property(queue, "current-level-buffers") == kCount,
        name + ": the queue holds the pacer's count of pictures behind the one that is kept, and holds " +
            std::to_string(number_property(queue, "current-level-buffers")));
    expect(
        ahead == int(kCount) + 1,
        name + ": the branch takes the kept picture and the pacer's count, and the push after them waits: it took " +
            std::to_string(ahead));
    {
      std::lock_guard<std::mutex> lock(kept.mutex);
      kept.keeping = false;
    }
    kept.changed.notify_all();
    std::unique_lock<std::mutex> lock(kept.mutex);
    kept.changed.wait_until(lock, deadline, [&] { return kept.arrived == kPictures; });
    expect(
        kept.arrived == kPictures,
        name + ": every picture passes once the kept one goes: " + std::to_string(kept.arrived) + " of " +
            std::to_string(kPictures));
  }
  // The far end first again, as a graph that stops: a push that still waited ends when the queue's pad goes,
  // so the thread that pushes can be joined whatever the checks above found.
  for (GstPad* pad : pads)
    gst_pad_set_active(pad, FALSE);
  if (camera.joinable())
    camera.join();
  gst_pad_unlink(output, keeper);
  for (GstPad* pad : pads)
    gst_object_unref(pad);
  for (GstPad* pad : {input, output, converter})
    if (pad)
      gst_object_unref(pad);
  owner.preview_routes.forget_routes();
  owner.ui_preview_channels.clear();
}

// The rate limit's probe is the one function the builder makes that runs for a picture. It stands on the
// output pad of a channel's ingress gate. Nothing is started here either: that pad is taken off the element
// behind it and linked to a pad of the test's, which counts the pictures and events that reach it, and the
// two pads alone are made active. What is pushed through the gate's pad then meets the probe and nothing else.
int pictures_caught = 0;
int events_caught = 0;

struct Gate {
  GstPad* pad{nullptr};
  GstPad* behind{nullptr};
  GstPad* catcher{nullptr};

  explicit Gate(GstElement* ingress) {
    pad = gst_element_get_static_pad(ingress, "src");
    behind = pad ? gst_pad_get_peer(pad) : nullptr;
    if (!pad || !behind)
      return;
    gst_pad_unlink(pad, behind);
    catcher = gst_pad_new("catcher", GST_PAD_SINK);
    gst_pad_set_chain_function(
        catcher, +[](GstPad*, GstObject*, GstBuffer* buffer) -> GstFlowReturn {
          ++pictures_caught;
          gst_buffer_unref(buffer);
          return GST_FLOW_OK;
        });
    gst_pad_set_event_function(
        catcher, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
          ++events_caught;
          gst_event_unref(event);
          return TRUE;
        });
    // A pad without a template answers a question about caps with the caps it has: it would refuse the
    // second caps that differ from the first. This one takes any.
    gst_pad_set_query_function(
        catcher, +[](GstPad* pad, GstObject* parent, GstQuery* query) -> gboolean {
          if (GST_QUERY_TYPE(query) == GST_QUERY_ACCEPT_CAPS) {
            gst_query_set_accept_caps_result(query, TRUE);
            return TRUE;
          }
          if (GST_QUERY_TYPE(query) == GST_QUERY_CAPS) {
            GstCaps* any = gst_caps_new_any();
            gst_query_set_caps_result(query, any);
            gst_caps_unref(any);
            return TRUE;
          }
          return gst_pad_query_default(pad, parent, query);
        });
    gst_pad_set_active(catcher, TRUE);
    gst_pad_set_active(pad, TRUE);
    if (gst_pad_link(pad, catcher) != GST_PAD_LINK_OK) {
      gst_object_unref(catcher);
      catcher = nullptr;
      return;
    }
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(pad, gst_event_new_stream_start("the-rate-limit"));
    size("video/x-raw, width=(int)16, height=(int)16");
    gst_pad_push_event(pad, gst_event_new_segment(&segment));
  }
  ~Gate() {
    if (catcher) {
      gst_pad_set_active(pad, FALSE);
      gst_pad_unlink(pad, catcher);
      gst_pad_set_active(catcher, FALSE);
      gst_object_unref(catcher);
    }
    if (behind)
      gst_object_unref(behind);
    if (pad)
      gst_object_unref(pad);
  }
  bool stands() const {
    return catcher != nullptr;
  }
  // Caps that pass the gate; true when the event reached the other side.
  bool size(const char* caps_text) {
    GstCaps* caps = gst_caps_from_string(caps_text);
    const int before = events_caught;
    gst_pad_push_event(pad, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    return events_caught == before + 1;
  }
  // A picture with this time pushed through the gate; true when the probe let it through.
  bool lets(GstClockTime pts) {
    GstBuffer* buffer = gst_buffer_new();
    GST_BUFFER_PTS(buffer) = pts;
    const int before = pictures_caught;
    gst_pad_push(pad, buffer);
    return pictures_caught == before + 1;
  }
};

bool source_geometry(GstElement* sink, guint width, guint height) {
  return number_property(sink, "source-width") == width && number_property(sink, "source-height") == height;
}

void the_rate_limit(const fs::path& games) {
  const std::string name = "the rate limit";
  const GstClockTime ms = GST_MSECOND;
  // Not at normal speed, and built to restart after a calibration. Program's pictures are held to thirty a
  // second, by the wall clock and by their own times. Stitched's are the retiring graph's sample: all dropped.
  set_render_playback_realtime(FALSE);
  {
    auto graph = make_graph(games, true, 2);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 301}, {"stitched", 302}};
    owner.preview_routes.initialize_selection("program", 1);
    const absl::Status status = owner.preview->Build({graph->context}, false, /*restarting_after_calibration=*/true);
    expect(status.ok(), name + ": the build succeeds: " + status.ToString());
    if (status.ok()) {
      const auto& program = owner.ui_preview_channels["program"];
      {
        Gate gate(program.ingress_isolation);
        expect(gate.stands(), name + ": Program's gate is reached");
        // The pictures' size comes with the caps that pass: the sink is told it as the source's geometry.
        expect(
            gate.size("video/x-raw, width=(int)1280, height=(int)720") && source_geometry(program.sink, 1280, 720),
            name + ": caps with a width and a height pass and give the sink the source's geometry");
        expect(
            gate.size("video/x-raw, width=(int)640") && gate.size("video/x-raw, width=(int)0, height=(int)480") &&
                gate.size("video/x-raw, width=(int)640, height=(int)0") && source_geometry(program.sink, 1280, 720),
            name + ": caps without a width and a height above zero pass and change nothing");
        expect(
            gate.size("video/x-raw, width=(int)320, height=(int)180") && source_geometry(program.sink, 320, 180),
            name + ": later caps give the sink the new geometry");
        expect(
            gate.size("video/x-raw, width=(int)1, height=(int)180") && source_geometry(program.sink, 1, 180) &&
                gate.size("video/x-raw, width=(int)320, height=(int)1") && source_geometry(program.sink, 320, 1) &&
                gate.size("video/x-raw, width=(int)320, height=(int)180") && source_geometry(program.sink, 320, 180),
            name + ": a width and a height of one pixel are a geometry too");

        // By the pictures' own times: a thirtieth of a second is 33,333,333 ns.
        expect(gate.lets(1000 * ms), name + ": the first picture passes");
        g_usleep(50000);
        expect(!gate.lets(1033 * ms), name + ": a picture 33 ms after the last one shown is dropped");
        expect(gate.lets(1034 * ms), name + ": a picture 34 ms after it passes");
        g_usleep(50000);
        expect(gate.lets(500 * ms), name + ": a picture earlier than the last one shown passes");
        g_usleep(50000);
        expect(gate.lets(GST_CLOCK_TIME_NONE), name + ": a picture without a time passes");
        g_usleep(50000);
        expect(!gate.lets(510 * ms), name + ": and leaves the last time as it was: 10 ms after that one is dropped");
        // By the wall clock: a picture pushed straight after one that passed is dropped whatever its time.
        // (Straight after means within a thirtieth of a second: a host that stalls between the two pushes
        // is given the pair again.)
        bool by_the_clock = false, first_passed = true;
        GstClockTime at = 10 * GST_SECOND;
        for (int attempt = 0; attempt < 20 && first_passed && !by_the_clock; ++attempt) {
          g_usleep(50000);
          at += GST_SECOND;
          first_passed = gate.lets(at);
          by_the_clock = !gate.lets(at + 500 * ms);
        }
        expect(first_passed, name + ": a picture a second after the last passes once the wall period is over");
        expect(by_the_clock, name + ": a picture straight after one that passed is dropped, whatever its time");
      }
      const auto& stitched = owner.ui_preview_channels["stitched"];
      {
        Gate gate(stitched.ingress_isolation);
        expect(gate.stands(), name + ": Stitched's gate is reached");
        expect(
            gate.size("video/x-raw, width=(int)800, height=(int)200") && source_geometry(stitched.sink, 800, 200),
            name + ": the sample's caps pass and give its sink the geometry all the same");
        bool any = gate.lets(1000 * ms);
        g_usleep(50000);
        any = gate.lets(5000 * ms) || any;
        expect(
            !any, name + ": every picture of a graph that is restarting after a calibration is dropped for Stitched");
      }
    }
  }
  // At normal speed every picture passes: the sink keeps the time. And Stitched, where nothing restarts,
  // is limited as Program is.
  set_render_playback_realtime(TRUE);
  {
    auto graph = make_graph(games, true, 2);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 311}};
    owner.preview_routes.initialize_selection("program", 1);
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    expect(status.ok(), name + ", normal speed: the build succeeds: " + status.ToString());
    if (status.ok()) {
      Gate gate(owner.ui_preview_channels["program"].ingress_isolation);
      expect(gate.stands(), name + ", normal speed: Program's gate is reached");
      const bool first = gate.lets(1000 * ms), second = gate.lets(1001 * ms), third = gate.lets(1001 * ms);
      expect(first && second && third, name + ", normal speed: every picture passes");
    }
  }
  set_render_playback_realtime(FALSE);
  {
    auto graph = make_graph(games, true, 2);
    Owner owner;
    owner.ui_preview_window_ids = {{"stitched", 322}};
    owner.preview_routes.initialize_selection("stitched", 1);
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    expect(status.ok(), name + ", Stitched alone: the build succeeds: " + status.ToString());
    if (status.ok()) {
      Gate gate(owner.ui_preview_channels["stitched"].ingress_isolation);
      expect(gate.stands(), name + ", Stitched alone: its gate is reached");
      const bool first = gate.lets(1000 * ms);
      g_usleep(50000);
      const bool close = gate.lets(1010 * ms), later = gate.lets(1040 * ms);
      expect(
          first && !close && later,
          name + ", Stitched alone: where nothing restarts its pictures are limited as Program's are");
    }
  }
}

// Stitched for a graph without a tracker, as a calibration's: at the stitcher's own output tee, in the
// stitcher's bin, under the stitcher's names, and recorded in the stitcher's bin.
void untracked_stitched(const fs::path& games) {
  const std::string name = "untracked Stitched";
  auto graph = make_graph(games, false, 0);
  Owner owner;
  owner.ui_preview_window_ids = {{"stitched", 202}};
  owner.preview_routes.initialize_selection("stitched", 2);
  take(printed);
  // The launch's memory profile is the application's to say: the builder asks once, of the context's
  // configuration, and the budget it reports is that profile's.
  low_profile = true;
  profile_asked = profile_asked_of_another = 0;
  // (A node is a handle: reset() points it at the context's configuration, where an assignment would change that.)
  profile_expected.reset(graph->context->configurator().config());
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  low_profile = false;
  profile_expected.reset();
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  expect(
      profile_asked == 1 && profile_asked_of_another == 0,
      name + ": the memory profile is asked once, of the context's configuration: " + std::to_string(profile_asked) +
          " and " + std::to_string(profile_asked_of_another));
  expect(
      budget(*graph, true) != budget(*graph, false),
      name + ": the baseline gives the low profile a budget of its own, or this case tells nothing");
  expect_branch(
      name,
      owner,
      "stitched",
      graph->stitcher,
      "hmstitcher_preview_",
      child(graph->stitcher, "hmstitcher_preview_queue"),
      false,
      202,
      3,
      true,
      false,
      1);
  expect(
      children(graph->stitcher) == 9 && source_pads(graph->stitcher_tee) == 2,
      name + ": the stitcher's bin gained six elements and its tee one pad");
  expect(!child(graph->pipeline, "stitched_tracking_gpu_preview_tee"), name + ": no tee is added to the pipeline");
  const HmStitcherBin& stitcher = graph->context->pipeline.hmstitcher_bin;
  const auto& channel = owner.ui_preview_channels["stitched"];
  expect(
      stitcher.preview_queue == child(graph->stitcher, "hmstitcher_preview_queue") &&
          stitcher.preview_ingress_isolation == channel.ingress_isolation &&
          stitcher.preview_isolation == channel.isolation &&
          stitcher.preview_converter == child(graph->stitcher, "hmstitcher_preview_converter") &&
          stitcher.preview_caps_filter == child(graph->stitcher, "hmstitcher_preview_caps") &&
          stitcher.preview_sink == channel.sink,
      name + ": the stitcher's bin records the six elements");
  const std::string said = take(printed);
  expect(
      said == "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=" + std::to_string(budget(*graph, true)) + " routes=1\n",
      name + ": one route is reported, with the low profile's budget: " + said);
}

// The cameras: each window that has a camera gets a branch in that camera's bin in place of the camera's own
// sink, with the camera's queue; a window without a camera is reported unavailable; and where no channel
// draws overlays the producers are updated instead of the overlay state.
void cameras(const fs::path& games) {
  const std::string name = "cameras";
  auto graph = make_graph(games, true, 2);
  Owner owner;
  owner.ui_preview_window_ids = {{"source0", 301}, {"source1", 302}, {"source5", 305}};
  owner.preview_routes.initialize_selection("source1", 6);
  take(printed);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  for (unsigned index = 0; index < 2; ++index) {
    const std::string channel = "source" + std::to_string(index);
    GstElement* bin = graph->camera_bins[index];
    expect_branch(
        name + ", " + channel,
        owner,
        channel,
        bin,
        channel + "_gpu_preview_",
        graph->camera_queues[index],
        true,
        301 + index,
        5 + index,
        index == 1,
        false,
        1);
    expect(
        children(bin) == 7,
        name + ": " + channel + "'s bin holds its tee, its queue and five new elements, and no longer its own sink: " +
            std::to_string(children(bin)));
    expect(!child(bin, "src_fakesink"), name + ": " + channel + "'s own sink is gone");
    expect(source_pads(graph->camera_tees[index]) == 1, name + ": " + channel + "'s tee keeps its one pad");
    expect(
        behind(graph->camera_tees[index], 0) == owner.ui_preview_channels[channel].ingress_isolation,
        name + ": " + channel + "'s tee feeds the ingress gate");
    expect(
        graph->context->pipeline.multi_src_bin.sub_bins[index].fakesink == owner.ui_preview_channels[channel].sink,
        name + ": " + channel + "'s branch now ends in the preview sink");
  }
  expect(
      owner.ui_preview_channels.size() == 2 &&
          owner.preview_routes.channels() == std::vector<std::string>({"source0", "source1"}),
      name + ": two channels, two routes");
  expect(
      owner.applied == 0 && owner.updated == 1,
      name + ": no channel draws overlays, so the producers are updated once");
  expect(
      children(graph->output) == 2 && children(graph->stitcher) == 3,
      name + ": Program's and the stitcher's bins are untouched");
  expect(
      take(printed) ==
          "HSTREAM_PREVIEW channel=source5 status=unavailable generation=6 message=no active camera source for XID 305\n"
          "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=" +
              std::to_string(budget(*graph)) + " routes=2\n",
      name + ": the window without a camera is reported unavailable, then the budget and two routes");
}

// A seek that replaced the sources asks for the cameras alone: what stands is kept, and the cameras are
// attached to the new sources.
void cameras_alone(const fs::path& games) {
  const std::string name = "the cameras alone";
  auto graph = make_graph(games, true, 1);
  Owner owner;
  owner.ui_preview_window_ids = {{"program", 101}, {"source0", 301}};
  owner.preview_routes.initialize_selection("program", 1);
  absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), name + ": the first build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  const hm::application::PreviewChannel program = owner.ui_preview_channels["program"];
  // As the seek does: the camera's route and record go, and the sources are new.
  owner.preview_routes.forget_route("source0");
  owner.ui_preview_channels.erase("source0");
  HmApp& app = *graph->context;
  gst_bin_remove(GST_BIN(app.pipeline.multi_src_bin.bin), graph->camera_bins[0]);
  GstElement* bin = gst_bin_new("src_sub_bin0");
  GstElement* tee = make("tee", "tee");
  GstElement* queue = make("queue", "fakesink_queue");
  GstElement* sink = make("fakesink", "src_fakesink");
  gst_bin_add_many(GST_BIN(bin), tee, queue, sink, nullptr);
  link_tee(tee, queue);
  gst_element_link(queue, sink);
  gst_bin_add(GST_BIN(app.pipeline.multi_src_bin.bin), bin);
  app.pipeline.multi_src_bin.sub_bins[0] = NvDsSrcBin{};
  app.pipeline.multi_src_bin.sub_bins[0].bin = bin;
  app.pipeline.multi_src_bin.sub_bins[0].tee = tee;
  app.pipeline.multi_src_bin.sub_bins[0].fakesink_queue = queue;
  app.pipeline.multi_src_bin.sub_bins[0].fakesink = sink;

  owner.rink_map_preview_active = true;
  owner.applied = owner.updated = 0;
  converter_contexts.clear();
  take(printed);
  status = owner.preview->Build({graph->context}, /*sources_only=*/true, false);
  expect(status.ok(), name + ": the second build succeeds: " + status.ToString());
  const auto kept = owner.ui_preview_channels.find("program");
  expect(
      kept != owner.ui_preview_channels.end() && kept->second.sink == program.sink &&
          kept->second.ingress_isolation == program.ingress_isolation && kept->second.isolation == program.isolation,
      name + ": Program's record is the one that stood");
  expect(
      children(graph->output) == 8 && source_pads(graph->output_tee) == 2,
      name + ": Program's branch is not made a second time");
  expect_branch(
      name + ", source0", owner, "source0", bin, "source0_gpu_preview_", queue, true, 301, 5, false, false, 1);
  expect(
      owner.preview_routes.channels() == std::vector<std::string>({"program", "source0"}),
      name + ": Program's route stood and the camera's is registered again");
  expect(owner.rink_map_preview_active, name + ": the rink map's state is left as the whole build set it");
  expect(owner.applied == 1 && owner.updated == 0, name + ": the overlay state is applied, since Program stands");
  expect(
      converter_contexts == std::vector<std::string>{"GPU-native previews"},
      name + ": the converter is selected again");
  expect(
      take(printed) ==
          "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=" + std::to_string(budget(*graph)) + " routes=2\n",
      name + ": the budget and two routes are reported");
}

// What ends a build of the desktop's channels with an error, and what each leaves.
void refusals(const fs::path& games) {
  {
    auto first = make_graph(games, true, 0);
    auto second = make_graph(games, true, 0);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 101}};
    owner.ui_preview_channels["program"] = {};
    absl::Status status = owner.preview->Build({first->context, second->context}, /*sources_only=*/true, false);
    expect(
        absl::IsInvalidArgument(status) &&
            status.message() == "GPU-native UI previews require exactly one active pipeline context",
        "two contexts are refused: " + status.ToString());
    expect(owner.ui_preview_channels.size() == 1, "a refused build of the cameras alone keeps the table");
    status = owner.preview->Build({first->context, second->context}, false, false);
    expect(absl::IsInvalidArgument(status), "two contexts are refused for a whole build too: " + status.ToString());
    expect(owner.ui_preview_channels.empty(), "a whole build clears the table before it looks at the contexts");
  }
  {
    auto graph = make_graph(games, true, 1);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 101}};
    converter_answer = absl::NotFoundError("no such converter");
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    converter_answer = absl::OkStatus();
    expect(
        absl::IsNotFound(status) && status.message() == "no such converter",
        "the converter's refusal is the build's status: " + status.ToString());
    expect(
        children(graph->output) == 2 && owner.ui_preview_channels.empty(),
        "nothing is made after the converter's refusal");
  }
  {
    // The rink's map was asked for and the game has none: said, and the build goes on without it.
    auto graph = make_graph(games, true, 0);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 101}};
    owner.rink_map_preview_requested = true;
    owner.rink_map_preview_active = true;
    owner.game = g_strdup(graph->context->configurator().game_id().c_str());
    g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "7", TRUE);
    take(complained);
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
    expect(status.ok(), "a game without a rink map still gets its channels: " + status.ToString());
    expect(!owner.rink_map_preview_active, "the map is not marked as drawn");
    const std::string said = take(complained);
    expect(
        said.rfind("HSTREAM_RINK_MAP status=unavailable run=7 message=", 0) == 0,
        "the missing map is reported with the desktop's run: " + said);
    const std::string mask = text_property(owner.ui_preview_channels["program"].sink, "rink-mask-file");
    expect(
        mask == (games / owner.game / "_hockeymon/rink_mask_0.png").string(),
        "the sink is given the mask of the launch's game: " + mask);
    g_free(owner.game);
    owner.game = nullptr;
  }
  {
    // The same for a launch whose desktop named no run: the record's run is 0.
    auto graph = make_graph(games, true, 0);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 101}};
    owner.rink_map_preview_requested = true;
    owner.game = g_strdup(graph->context->configurator().game_id().c_str());
    g_unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
    take(complained);
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    expect(status.ok(), "a game without a rink map and a launch without a run still get their channels");
    const std::string said = take(complained);
    expect(
        said.rfind("HSTREAM_RINK_MAP status=unavailable run=0 message=", 0) == 0,
        "the missing map is reported with run 0 where the desktop named none: " + said);
    g_free(owner.game);
    owner.game = nullptr;
  }
  {
    auto graph = make_graph(games, true, 0);
    Owner owner;
    owner.ui_preview_window_ids = {{"program", 101}};
    owner.apply_answer = false;
    take(printed);
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    expect(
        absl::IsInternal(status) && status.message() == "Could not apply the initial GPU preview overlay state",
        "overlays that cannot be applied end the build: " + status.ToString());
    expect(owner.ui_preview_channels.count("program") == 1, "the channel attached before that stays recorded");
    expect(take(printed).empty(), "the budget is not reported after that");
  }
  {
    // A camera without its queue cannot be attached; the camera's own branch stands.
    auto graph = make_graph(games, true, 1);
    Owner owner;
    owner.ui_preview_window_ids = {{"source0", 301}};
    graph->context->pipeline.multi_src_bin.sub_bins[0].fakesink_queue = nullptr;
    const absl::Status status = owner.preview->Build({graph->context}, false, false);
    expect(
        absl::IsInternal(status) &&
            std::string(status.message()).rfind("Could not attach the GPU-native preview for source0: ", 0) == 0,
        "a camera that cannot be attached names its channel: " + status.ToString());
    expect(
        children(graph->camera_bins[0]) == 3 && child(graph->camera_bins[0], "src_fakesink"),
        "the camera's own branch stands");
    expect(
        graph->context->pipeline.multi_src_bin.sub_bins[0].fakesink == graph->camera_sinks[0],
        "the camera's sink is still its own");
    expect(owner.ui_preview_channels.empty(), "no channel is recorded");
  }
}

std::string caps_of(GstElement* filter) {
  GstCaps* caps = nullptr;
  g_object_get(filter, "caps", &caps, nullptr);
  gchar* text = caps ? gst_caps_to_string(caps) : nullptr;
  const std::string result = text ? text : "";
  g_free(text);
  if (caps)
    gst_caps_unref(caps);
  return result;
}
// How many references a filter's caps have beside the one this look takes: the filter's own, and one more for
// each that somebody made and did not give back.
int caps_references(GstElement* filter) {
  GstCaps* caps = nullptr;
  g_object_get(filter, "caps", &caps, nullptr);
  if (!caps)
    return 0;
  const int references = GST_MINI_OBJECT_REFCOUNT_VALUE(caps) - 1;
  gst_caps_unref(caps);
  return references;
}

// The route's answers where its two gates are not in one state. A gate that has failed stays closed, and the
// drain's failure closes the ingress gate with it; the gate's own hook for tests makes one fail at its next
// property. A route with one gate closed is not active, whichever gate it is.
void gates_apart(const fs::path& games) {
  const std::string name = "gates apart";
  using Status = hm::preview::RouteOwner::Status;
  const auto fail = [](GstElement* gate) {
    hm::gpu_preview::set_callback_exception_injection_for_test(
        gate,
        hm::gpu_preview::CallbackPoint::kIsolationSetProperty,
        hm::gpu_preview::CallbackExceptionInjection::kLengthError);
    g_object_set(G_OBJECT(gate), "active", FALSE, nullptr);
  };
  struct Built {
    std::unique_ptr<Graph> graph;
    Owner owner;
    bool ok{false};
  };
  const auto build = [&](Built& built) {
    built.graph = make_graph(games, true, 2);
    built.owner.ui_preview_window_ids = {{"program", 101}, {"stitched", 102}};
    built.owner.preview_routes.initialize_selection("program", 1);
    const absl::Status status = built.owner.preview->Build({built.graph->context}, false, false);
    built.ok = status.ok();
    expect(built.ok, name + ": the build succeeds: " + status.ToString());
    take(printed);
    take(complained);
  };
  {
    // Program is selected and armed again with its ingress gate failed.
    Built built;
    build(built);
    if (built.ok) {
      const auto& program = built.owner.ui_preview_channels["program"];
      fail(program.ingress_isolation);
      expect(
          take(complained).find("HSTREAM_PREVIEW_CALLBACK_EXCEPTION callback=isolation-set-property") == 0,
          name + ": the gate says that it failed");
      expect(
          !flag_property(program.ingress_isolation, "active") && flag_property(program.isolation, "active"),
          name + ": an ingress gate that failed is closed and leaves the drain open");
      const auto rearmed = built.owner.preview_routes.select_current("program", 5, [] {});
      expect(rearmed.status == Status::kFailed, name + ": Program is not armed again with its ingress gate closed");
    }
  }
  {
    // The same with the drain failed: the ingress gate closes with it; opened by hand, the route is still not
    // one that can be armed.
    Built built;
    build(built);
    if (built.ok) {
      const auto& program = built.owner.ui_preview_channels["program"];
      fail(program.isolation);
      expect(
          !flag_property(program.isolation, "active") && !flag_property(program.ingress_isolation, "active"),
          name + ": a drain that failed closes the ingress gate with it");
      g_object_set(G_OBJECT(program.ingress_isolation), "active", TRUE, nullptr);
      expect(
          flag_property(program.ingress_isolation, "active") && !flag_property(program.isolation, "active"),
          name + ": the ingress gate can be opened again, the failed drain cannot");
      const auto rearmed = built.owner.preview_routes.select_current("program", 5, [] {});
      expect(rearmed.status == Status::kFailed, name + ": Program is not armed again with its drain closed");
    }
  }
  {
    // Stitched is switched to with its ingress gate failed: the route answers that it is not active.
    Built built;
    build(built);
    if (built.ok) {
      const auto& stitched = built.owner.ui_preview_channels["stitched"];
      fail(stitched.ingress_isolation);
      const auto selected = built.owner.preview_routes.select_current("stitched", 5, [] {});
      expect(
          selected.status == Status::kFailed && built.owner.preview_routes.selected_channel().empty(),
          name + ": Stitched cannot be selected with its ingress gate failed: " + selected.reason);
      expect(
          !flag_property(stitched.ingress_isolation, "active") && !flag_property(stitched.isolation, "active"),
          name + ": and both its gates are closed after the attempt");
    }
  }
  {
    // And with its drain failed.
    Built built;
    build(built);
    if (built.ok) {
      const auto& stitched = built.owner.ui_preview_channels["stitched"];
      fail(stitched.isolation);
      const auto selected = built.owner.preview_routes.select_current("stitched", 5, [] {});
      expect(
          selected.status == Status::kFailed && built.owner.preview_routes.selected_channel().empty(),
          name + ": Stitched cannot be selected with its drain failed: " + selected.reason);
    }
  }
  take(printed);
  take(complained);
}

// The older renderer, for a launch that named a window a camera and none of the desktop's channels: a
// retained Program picture at the output's tee and a window sink in place of each camera's own.
void older_renderer(const fs::path& games) {
  const std::string name = "the older renderer";
  auto graph = make_graph(games, true, 2);
  Owner owner;
  owner.source_render_window_ids = {401};
  converter_contexts.clear();
  take(printed);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  expect(
      converter_contexts == std::vector<std::string>{"source previews"},
      name + ": the converter is selected for the source previews");
  expect(
      owner.ui_preview_channels.empty() && owner.preview_routes.channels().empty(),
      name + ": it has no channel and no route");
  const char* program[] = {
      "program_preview_queue",
      "program_preview_converter",
      "program_preview_caps",
      "program_preview_system_converter",
      "program_preview_system_caps",
      "program_preview_sink"};
  const char* program_factories[] = {"queue", "", "capsfilter", "videoconvert", "capsfilter", "fakesink"};
  GstElement* previous = nullptr;
  for (int index = 0; index < 6; ++index) {
    GstElement* element = child(graph->output, program[index]);
    expect(element != nullptr, name + ": the output bin holds " + program[index]);
    if (!element)
      return;
    expect(
        factory_of(element) ==
            (index == 1 ? std::string(hm::deepstream::video_converter_element_name()) : program_factories[index]),
        name + ": " + program[index] + " is a " + factory_of(element));
    if (previous)
      expect(behind(previous) == element, name + ": " + program[index] + " follows the element before it");
    previous = element;
  }
  expect(
      children(graph->output) == 8 && source_pads(graph->output_tee) == 2,
      name + ": six elements and one pad of the tee");
  expect(
      behind(graph->output_tee, 1) == child(graph->output, "program_preview_queue"),
      name + ": the tee feeds the retained Program queue");
  GstElement* retained = child(graph->output, "program_preview_sink");
  expect(
      flag_property(retained, "enable-last-sample") && !flag_property(retained, "sync") &&
          !flag_property(retained, "async"),
      name + ": the Program sink retains its last picture and keeps no time");
  GstElement* program_queue = child(graph->output, "program_preview_queue");
  expect(
      signed_property(program_queue, "leaky") == 2 && number_property(program_queue, "max-size-buffers") == 1,
      name + ": the Program queue holds one picture and drops the older");
  expect(
      number_property(program_queue, "max-size-bytes") == 0 && wide_property(program_queue, "max-size-time") == 0,
      name + ": and is bounded by pictures alone");
  expect(
      number_property(child(graph->output, "program_preview_converter"), "gpu-id") == 3,
      name + ": the Program converter is on the stitcher's device");
  expect(
      signed_property(child(graph->output, "program_preview_converter"), "nvbuf-memory-type") == 1,
      name + ": the Program converter's pictures are in pinned memory: " +
          std::to_string(signed_property(child(graph->output, "program_preview_converter"), "nvbuf-memory-type")));
  expect(
      caps_of(child(graph->output, "program_preview_caps")) ==
          "video/x-raw, format=(string)NV12, width=(int)1600, height=(int)900",
      name + ": Program is converted to the reference size: " + caps_of(child(graph->output, "program_preview_caps")));
  expect(
      caps_of(child(graph->output, "program_preview_system_caps")) ==
          "video/x-raw, format=(string)BGRx, width=(int)1600, height=(int)900",
      name + ": and to BGRx in host memory");
  for (const char* filter : {"program_preview_caps", "program_preview_system_caps"})
    expect(
        caps_references(child(graph->output, filter)) == 1,
        name + ": " + filter +
            " alone holds its caps: " + std::to_string(caps_references(child(graph->output, filter))) + " references");

  // One window named, two cameras: the first camera alone.
  GstElement* bin = graph->camera_bins[0];
  const char* camera[] = {
      "source_preview_converter_0",
      "source_preview_caps_0",
      "source_preview_system_converter_0",
      "source_preview_system_caps_0",
      "source_preview_sink_0"};
  const char* camera_factories[] = {"", "capsfilter", "videoconvert", "capsfilter", "ximagesink"};
  previous = graph->camera_queues[0];
  for (int index = 0; index < 5; ++index) {
    GstElement* element = child(bin, camera[index]);
    expect(element != nullptr, name + ": the first camera's bin holds " + camera[index]);
    if (!element)
      return;
    expect(
        factory_of(element) ==
            (index == 0 ? std::string(hm::deepstream::video_converter_element_name()) : camera_factories[index]),
        name + ": " + camera[index] + " is a " + factory_of(element));
    expect(behind(previous) == element, name + ": " + camera[index] + " follows the element before it");
    previous = element;
  }
  expect(children(bin) == 7 && !child(bin, "src_fakesink"), name + ": the camera's own sink is replaced");
  expect(
      graph->context->pipeline.multi_src_bin.sub_bins[0].fakesink == child(bin, "source_preview_sink_0"),
      name + ": the camera's branch ends in the window sink");
  expect(
      number_property(child(bin, "source_preview_converter_0"), "gpu-id") == 5,
      name + ": the camera's converter is on the camera's device");
  expect(
      signed_property(child(bin, "source_preview_converter_0"), "nvbuf-memory-type") == 1,
      name + ": the camera's converter's pictures are in pinned memory: " +
          std::to_string(signed_property(child(bin, "source_preview_converter_0"), "nvbuf-memory-type")));
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  expect(
      signed_property(child(bin, "source_preview_converter_0"), "copy-hw") == 2,
      name + ": on the Jetson the camera's converter copies as the cameras' own converters do: " +
          std::to_string(signed_property(child(bin, "source_preview_converter_0"), "copy-hw")));
#endif
  expect(
      caps_of(child(bin, "source_preview_caps_0")) ==
          "video/x-raw, format=(string)NV12, width=(int)1280, height=(int)720",
      name + ": a camera is converted to the reference size: " + caps_of(child(bin, "source_preview_caps_0")));
  expect(
      signed_property(graph->camera_queues[0], "leaky") == 2 &&
          number_property(graph->camera_queues[0], "max-size-buffers") == 1,
      name + ": the camera's queue holds one picture and drops the older");
  expect(
      number_property(graph->camera_queues[0], "max-size-bytes") == 0 &&
          wide_property(graph->camera_queues[0], "max-size-time") == 0,
      name + ": and is bounded by pictures alone");
  expect(
      caps_of(child(bin, "source_preview_system_caps_0")) ==
          "video/x-raw, format=(string)BGRx, width=(int)1280, height=(int)720",
      name + ": a camera's pictures reach the window as BGRx of the reference size: " +
          caps_of(child(bin, "source_preview_system_caps_0")));
  for (const char* filter : {"source_preview_caps_0", "source_preview_system_caps_0"})
    expect(
        caps_references(child(bin, filter)) == 1,
        name + ": " + filter + " alone holds its caps: " + std::to_string(caps_references(child(bin, filter))) +
            " references");
  GstElement* window_sink = child(bin, "source_preview_sink_0");
  expect(
      window_sink && !flag_property(window_sink, "sync") && !flag_property(window_sink, "async"),
      name + ": the window's sink keeps no time and starts without waiting for a picture");
  expect(
      children(graph->camera_bins[1]) == 3 &&
          graph->context->pipeline.multi_src_bin.sub_bins[1].fakesink == graph->camera_sinks[1],
      name + ": a camera without a window keeps its own branch");
  expect(take(printed) == "Using external source 0 render window id: 401\n", name + ": the camera's window is said");

  {
    auto first = make_graph(games, true, 1);
    auto second = make_graph(games, true, 1);
    Owner two;
    two.source_render_window_ids = {401};
    const absl::Status refused = two.preview->Build({first->context, second->context}, false, false);
    expect(
        absl::IsInvalidArgument(refused) &&
            refused.message() == "--source-render-window-ids requires exactly one active pipeline context",
        name + ": two contexts are refused: " + refused.ToString());
    expect(children(first->output) == 2, name + ": nothing is made for two contexts");
  }
  {
    auto bare = make_graph(games, true, 1);
    Owner one;
    one.source_render_window_ids = {401};
    bare->context->pipeline.multi_src_bin.sub_bins[0].fakesink = nullptr;
    const absl::Status refused = one.preview->Build({bare->context}, false, false);
    expect(
        absl::IsFailedPrecondition(refused) && refused.message() == "Source 0 does not expose a preview tee branch",
        name + ": a camera without a branch of its own is refused: " + refused.ToString());
  }
  {
    // A launch that names windows both ways gets the desktop's channels alone: the build ends with them, and
    // the camera keeps its own sink.
    auto both = make_graph(games, true, 1);
    Owner desktop;
    desktop.ui_preview_window_ids = {{"program", 101}};
    desktop.source_render_window_ids = {401};
    desktop.preview_routes.initialize_selection("program", 1);
    take(printed);
    const absl::Status built = desktop.preview->Build({both->context}, false, false);
    expect(built.ok(), name + ": with the desktop's channels named too the build succeeds: " + built.ToString());
    expect(
        desktop.ui_preview_channels.count("program") == 1 && !child(both->output, "program_preview_queue"),
        name + ": the desktop's Program channel is made and the older renderer's retained picture is not");
    expect(
        children(both->camera_bins[0]) == 3 &&
            both->context->pipeline.multi_src_bin.sub_bins[0].fakesink == both->camera_sinks[0],
        name + ": and the camera keeps its own branch");
    expect(
        take(printed).find("Using external source") == std::string::npos,
        name + ": no camera's window is said for the desktop's channels");
  }
}

// The older renderer gives each camera the window the launch named for it, the first camera the first and the
// second the second. The real window sink does not say which window it has, so the test's own takes its
// factory's name, and with it that factory's place for the rest of the process: this case is the last.
void older_renderer_windows(const fs::path& games) {
  const std::string name = "the older renderer's windows";
  expect(
      gst_element_register(nullptr, "ximagesink", GST_RANK_NONE, window_sink_get_type()),
      name + ": the test's window sink is registered under the window sink's name");
  auto graph = make_graph(games, true, 2);
  Owner owner;
  owner.source_render_window_ids = {401, 402};
  overlay_calls.clear();
  take(printed);
  const absl::Status status = owner.preview->Build({graph->context}, false, false);
  expect(status.ok(), name + ": the build succeeds: " + status.ToString());
  if (!status.ok())
    return;
  for (unsigned camera = 0; camera < 2; ++camera) {
    const std::string which = name + ": camera " + std::to_string(camera);
    GstElement* sink = child(graph->camera_bins[camera], "source_preview_sink_" + std::to_string(camera));
    expect(sink && G_OBJECT_TYPE(sink) == window_sink_get_type(), which + " ends in the test's window sink");
    if (!sink)
      continue;
    std::string given;
    for (const std::string& call : overlay_calls[sink])
      given += (given.empty() ? "" : ", ") + call;
    expect(
        overlay_calls[sink] == std::vector<std::string>{"window " + std::to_string(401 + camera)},
        which + "'s sink is given the window named for that camera, once, and nothing else: " + given);
    expect(
        !flag_property(sink, "sync") && !flag_property(sink, "async") && flag_property(sink, "enable-last-sample"),
        which + "'s sink keeps no time, does not wait for a picture and retains its last one");
  }
  expect(
      take(printed) == "Using external source 0 render window id: 401\nUsing external source 1 render window id: 402\n",
      name + ": each camera's window is said");
  overlay_calls.clear();
}

// The sinks a capture reads where a channel has no route.
void capture_sinks(const fs::path& games) {
  auto graph = make_graph(games, true, 2);
  auto other = make_graph(games, true, 3);
  Owner owner;
  HmApp& app = *graph->context;
  bool release = false;
  expect(
      owner.preview->CaptureProgramSink({nullptr, graph->context}, release) == nullptr && !release,
      "Program without a retained picture or a render sink has no sink to capture");
  {
    // A context whose output has no bin: no bin is asked for a sink by name.
    GstElement* const bin = app.pipeline.instance_bins[0].sink_bin.bin;
    app.pipeline.instance_bins[0].sink_bin.bin = nullptr;
    const int before = glib_messages.load();
    std::string said;
    const GstElement* found = owner.preview->CaptureProgramSink({graph->context}, release);
    expect(found == nullptr && !release, "a context whose output has no bin has no sink to capture");
    expect(quiet_since(before, &said), "and nothing is asked of a bin that is not there: " + said);
    app.pipeline.instance_bins[0].sink_bin.bin = bin;
  }

  GstElement* plain = make("fakesink", "plain");
  GstElement* own = overlay_sink("own-window");
  GstElement* taken = overlay_sink("takes-a-window");
  GstElement* later = overlay_sink("takes-a-window-too");
  gst_object_ref_sink(plain);
  own_window = {own};
  app.config.num_sink_sub_bins = 4;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = plain;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[1].sink = own;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = taken;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[3].sink = later;
  expect(
      owner.preview->CaptureProgramSink({nullptr, graph->context}, release) == taken && !release,
      "Program's capture reads the first render sink that takes a window, without a reference");
  app.config.num_sink_sub_bins = 2;
  expect(
      owner.preview->CaptureProgramSink({graph->context}, release) == nullptr,
      "a sink beyond the configured ones is not read");
  app.config.num_sink_sub_bins = 4;
  // The first place counts too, and the first context that has such a sink answers.
  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = taken;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = plain;
  expect(
      owner.preview->CaptureProgramSink({graph->context}, release) == taken && !release,
      "a render sink in the first place is read");
  overlay_calls.clear();
  reported.clear();
  expect(
      owner.preview->GiveRenderSinksWindow({graph->context}, 76) == 2 &&
          reported == std::vector<GstElement*>({taken, later}),
      "and takes the window a command gives, with the other one");
  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = plain;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = taken;
  GstElement* elsewhere = overlay_sink("another-context");
  other->context->config.num_sink_sub_bins = 1;
  other->context->pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = elsewhere;
  expect(
      owner.preview->CaptureProgramSink({graph->context, other->context}, release) == taken && !release,
      "of two contexts with such a sink the first answers");
  expect(
      owner.preview->CaptureProgramSink({other->context, graph->context}, release) == elsewhere && !release,
      "whichever stands first");
  other->context->pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = nullptr;
  other->context->config.num_sink_sub_bins = 0;
  gst_object_unref(elsewhere);

  GstElement* retained = make("fakesink", "program_preview_sink");
  gst_bin_add(GST_BIN(graph->output), retained);
  const int before = GST_OBJECT_REFCOUNT_VALUE(retained);
  expect(
      owner.preview->CaptureProgramSink({nullptr, graph->context}, release) == retained && release,
      "the older renderer's retained Program picture comes first, with a reference");
  expect(GST_OBJECT_REFCOUNT_VALUE(retained) == before + 1, "that reference is the caller's to release");
  gst_object_unref(retained);
  release = false;
  expect(
      owner.preview->CaptureProgramSink({other->context, graph->context}, release) == retained && release,
      "a context without one is passed over");
  gst_object_unref(retained);

  expect(
      owner.preview->CaptureSourceSink({nullptr, graph->context}, 1) == graph->camera_sinks[1],
      "a camera's capture reads the sink of its own branch");
  expect(
      owner.preview->CaptureSourceSink({graph->context}, 2) == nullptr,
      "a camera the context does not have has no sink");
  // Not even where the place beyond its cameras holds something.
  graph->context->pipeline.multi_src_bin.sub_bins[2].fakesink = plain;
  expect(
      owner.preview->CaptureSourceSink({graph->context}, 2) == nullptr,
      "a place beyond the context's cameras is not read");
  graph->context->pipeline.multi_src_bin.sub_bins[2].fakesink = nullptr;
  expect(
      owner.preview->CaptureSourceSink({graph->context, other->context}, 1) == graph->camera_sinks[1] &&
          owner.preview->CaptureSourceSink({other->context, graph->context}, 1) == other->camera_sinks[1],
      "of two contexts with the camera the first answers");
  expect(
      owner.preview->CaptureSourceSink({graph->context, other->context}, 2) == other->camera_sinks[2],
      "the first context that has the camera answers");
  graph->context->pipeline.multi_src_bin.sub_bins[0].fakesink = nullptr;
  expect(
      owner.preview->CaptureSourceSink({graph->context, other->context}, 0) == other->camera_sinks[0],
      "a camera whose branch has no sink is passed over");

  // The render window command's sinks: every one that takes a window, in order, each reported.
  overlay_calls.clear();
  reported.clear();
  expect(owner.preview->GiveRenderSinksWindow({nullptr, graph->context}, 77) == 2, "two sinks take the window");
  expect(
      overlay_calls[taken] == std::vector<std::string>({"window 77", "expose"}),
      "a sink is given the window and then redraws");
  expect(overlay_calls[later] == std::vector<std::string>({"window 77", "expose"}), "so is the second");
  expect(overlay_calls.count(own) == 0, "a sink with its own window is given none");
  expect(reported == std::vector<GstElement*>({taken, later}), "each sink that took the window is reported, in order");
  expect(
      owner.preview->GiveRenderSinksWindow({other->context}, 78) == 0,
      "a context without a render sink takes no window");

  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = nullptr;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[1].sink = nullptr;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = nullptr;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[3].sink = nullptr;
  app.config.num_sink_sub_bins = 0;
  own_window.clear();
  gst_object_unref(plain);
  gst_object_unref(own);
  gst_object_unref(taken);
  gst_object_unref(later);
}

// The windows' three steps without an X server: what needs no display, and the refusal where one is needed.
void windows_without_a_display(const fs::path& games) {
  auto graph = make_graph(games, true, 0);
  Owner owner;
  HmApp& app = *graph->context;
  GstElement* own = overlay_sink("own-window");
  GstElement* taken = overlay_sink("takes-a-window");
  GstElement* plain = make("fakesink", "plain");
  gst_object_ref_sink(plain);
  own_window = {own};

  take(printed);
  absl::Status status = owner.preview->OpenWindows({graph->context});
  expect(status.ok(), "a stage without a render sink opens no display: " + status.ToString());
  app.config.num_sink_sub_bins = 2;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = plain;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[1].sink = own;
  status = owner.preview->OpenWindows({graph->context});
  expect(status.ok(), "a sink with its own window needs no display of the application's: " + status.ToString());
  expect(take(printed).empty(), "neither says anything");

  // A sink that takes a window, and no display to open.
  app.config.num_sink_sub_bins = 3;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = taken;
  status = owner.preview->OpenWindows({graph->context});
  expect(
      absl::IsInternal(status) && status.message() == "Could not open X Display",
      "without a display the stage ends: " + status.ToString());
  const std::string said = take(printed);
  expect(
      said.rfind("** ERROR: <createMainLoop:", 0) == 0 &&
          said.find(">: Could not open X Display\n") == said.size() - 28,
      "the message is the application's, under the name of the function it stood in: " + said);
  // Every context is looked at: one without a render sink before it does not hide it.
  {
    auto bare = make_graph(games, true, 0);
    status = owner.preview->OpenWindows({bare->context, graph->context});
    expect(
        absl::IsInternal(status) && status.message() == "Could not open X Display",
        "a context without a render sink before one with a sink that takes a window: " + status.ToString());
    take(printed);
  }

  // The launch's own window for the first context: recorded, said, given to the sink; nothing is made.
  owner.render_window_id = 555;
  std::map<int, guintptr> windows;
  auto owned = std::make_shared<std::set<guintptr>>();
  overlay_calls.clear();
  owner.preview->MakeWindows({graph->context}, 0, windows, owned);
  expect(windows.size() == 1 && windows[0] == 555, "the first context's window is the launch's");
  expect(take(printed) == "Using external render window id: 555\n", "the launch's window is said");
  expect(
      overlay_calls[taken] == std::vector<std::string>({"window 555", "expose"}), "the sink is given it and redraws");
  expect(overlay_calls.count(own) == 0, "a sink with its own window is given none");
  expect(owned->empty(), "the launch's window is not one the stage made");

  // The end of a stage: its windows are zeroed, another stage's stand.
  owner.stage_windows[0] = {{0, 555}, {1, 9}};
  owner.stage_windows[1] = {{0, 7}};
  owner.preview->EndWindows(0, owned);
  expect(
      owner.stage_windows[0].size() == 2 && owner.stage_windows[0][0] == 0 && owner.stage_windows[0][1] == 0,
      "the stage's windows are zeroed");
  expect(owner.stage_windows[1][0] == 7, "another stage's window stands");
  owner.preview->EndWindows(5, owned);
  expect(owner.stage_windows.count(5) == 0, "a stage without windows gets no entry");

  app.pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = nullptr;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[1].sink = nullptr;
  app.pipeline.instance_bins[0].sink_bin.sub_bins[2].sink = nullptr;
  app.config.num_sink_sub_bins = 0;
  own_window.clear();
  gst_object_unref(plain);
  gst_object_unref(own);
  gst_object_unref(taken);
}

} // namespace

int main(int argc, char* argv[]) {
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("application-preview-" + std::to_string(getpid()));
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
  // No display: the windows' cases are the ones that need none.
  g_unsetenv("DISPLAY");
  g_unsetenv("WAYLAND_DISPLAY");
  g_setenv("GST_REGISTRY", (root / "registry.bin").c_str(), TRUE);
  g_log_set_writer_func(count_messages, nullptr, nullptr);
  gst_init(&argc, &argv);
  // The SDK's converter, where the host has the SDK's plugins beside GStreamer's own.
  gst_registry_scan_path(gst_registry_get(), "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  for (const char* factory :
       {"tee",
        "queue",
        "fakesink",
        "identity",
        "capsfilter",
        "videoconvert",
        "ximagesink",
        hm::deepstream::video_converter_element_name()}) {
    GstElementFactory* found = gst_element_factory_find(factory);
    if (!found) {
      std::cerr << "FAILED: this host has no GStreamer element " << factory << ", which the builder makes\n";
      return 1;
    }
    gst_object_unref(found);
  }
  g_set_print_handler(keep_print);
  g_set_printerr_handler(keep_complaint);

  // First, while the preview's own elements are not registered: nothing asked for, and a channel that
  // cannot be made.
  // Each case runs without a warning or a critical message of GLib's.
  const auto quietly = [](const char* name, const std::function<void()>& run) {
    const int before = glib_messages.load();
    run();
    std::string said;
    expect(quiet_since(before, &said), std::string(name) + ": no warning and no critical message of GLib's: " + said);
  };
  quietly("nothing asked", [&] { nothing_asked(games); });
  quietly("an attachment fails", [&] { attachment_fails(games); });
  if (!hm::gpu_preview::register_elements()) {
    std::cerr << "FAILED: the preview's elements cannot be registered\n";
    return 1;
  }
  quietly("Program and tracked Stitched", [&] { program_and_tracked_stitched(games, /*realtime=*/false); });
  quietly(
      "Program and tracked Stitched, normal speed", [&] { program_and_tracked_stitched(games, /*realtime=*/true); });
  quietly("paced", [&] { paced(games); });
  quietly("a camera runs ahead", [&] { a_camera_runs_ahead(games); });
  quietly("the rate limit", [&] { the_rate_limit(games); });
  quietly("gates apart", [&] { gates_apart(games); });
  quietly("untracked Stitched", [&] { untracked_stitched(games); });
  quietly("cameras", [&] { cameras(games); });
  quietly("cameras alone", [&] { cameras_alone(games); });
  quietly("refusals", [&] { refusals(games); });
  quietly("the older renderer", [&] { older_renderer(games); });
  quietly("the capture's sinks", [&] { capture_sinks(games); });
  quietly("windows without a display", [&] { windows_without_a_display(games); });
  quietly("the older renderer's windows", [&] { older_renderer_windows(games); });

  g_set_print_handler(nullptr);
  g_set_printerr_handler(nullptr);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "NVIDIA's preview builds, records and refuses as the application's own code did, on " << games_made
            << " stand-in graphs: ok\n";
  return 0;
}
