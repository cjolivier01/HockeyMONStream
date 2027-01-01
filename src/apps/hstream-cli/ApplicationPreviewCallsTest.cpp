// What the application asks of its preview, with a preview that is the test's own.
//
// The application's files ask a backend's preview seven things (ApplicationPreview.h) and hand it, once,
// references to the members it reads and writes. No launch chooses what a preview answers, so this test is
// the backend here: hm::application::MakePreview below is the side of the seam the application is linked
// with, and the preview it makes writes down every question with what it was given and answers what a case
// sets. The pipelines are stand-ins with no element in them.
//
// The application's library holds NVIDIA's side too, in an object nothing else of the library needs. The
// definition here is the program's own and comes first, as in backend_identity_main_loop_test. The first
// check is that it was the one asked.
//
// Two of the things it hands over are its own pause and resume of the stage's pipelines by a key, for the
// keys of a window a side makes (NVIDIA's takes P and R there, on a thread of its own). The test calls them
// as that thread does and holds that such a pause is an operator's to the application's no-progress watchdog,
// as a pause by a key of the application's input is.
//
// createMainLoop also asks the backend whether its device is integrated (BackendIdentity.h). NVIDIA's answer
// asks CUDA, and CUDA looks for the device's files and runs the driver's helper even where it is told to use
// no device. So that answer is the test's own too, by the same way: the device is not integrated, as a host
// without a device answers, and the test counts how often it is asked.
//
// It needs no GPU, no display and no plugin, and its process asks for no device: GStreamer is given no plugin
// to scan, and CUDA is not asked. It links as tests do, against the application's library as a shared object,
// where the program's own definitions are the ones called; with --dynamic_mode=off that library, which is
// linked whole, brings NVIDIA's two sides as objects and each function stands twice, so it does not link that
// way, as backend_identity_main_loop_test does not.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/BackendIdentity.h"

#include <glib.h>
#include <gst/gst.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// The application's own doors for this test: the three members that ask the preview and are not public, and
// the state the questions are asked from.
struct PipelineApplicationPreviewTestAccess {
  static absl::Status build(
      PipelineApplication& application,
      const std::vector<std::shared_ptr<HmApp>>& contexts,
      bool sources_only,
      bool restarting_after_calibration) {
    return application.configure_source_preview_sinks(contexts, sources_only, restarting_after_calibration);
  }
  static bool capture(PipelineApplication& application, const std::string& channel, const std::string& path) {
    return application.capture_preview_frame_runtime(channel, path);
  }
  static bool render_window(PipelineApplication& application, guint64 window) {
    return application.set_render_window_runtime(window);
  }
  static gint return_value(const PipelineApplication& application) {
    return application.return_value_;
  }
  static void stage(PipelineApplication& application, long stage, std::vector<std::shared_ptr<HmApp>> contexts) {
    application.stage_app_contexts_[stage] = std::move(contexts);
    application.current_stage_ = stage;
  }
  static std::vector<std::weak_ptr<HmApp>>& clock_paused(PipelineApplication& application) {
    return application.process_clock_paused_;
  }
  // The no-progress watchdog of a run with a time limit: the limit, the time the watchdog counts from (set
  // to `ago` before now), one look of the loop's timer, and what the look left.
  static void limit(PipelineApplication& application, uint64_t nanoseconds) {
    application.time_limit_ns_ = nanoseconds;
  }
  static void last_progress(PipelineApplication& application, std::chrono::seconds ago) {
    std::lock_guard<std::mutex> lock(application.playback_timing_mu_);
    application.timed_run_last_progress_wall_ = std::chrono::steady_clock::now() - ago;
  }
  static std::chrono::steady_clock::time_point last_progress(PipelineApplication& application) {
    std::lock_guard<std::mutex> lock(application.playback_timing_mu_);
    return application.timed_run_last_progress_wall_;
  }
  static bool look(PipelineApplication& application) {
    return application.check_for_interrupt() != FALSE;
  }
  static bool stopped(PipelineApplication& application) {
    const bool stopped = application.quit_ != FALSE;
    application.quit_ = FALSE;
    return stopped;
  }
  static bool paused_by_key(const PipelineApplication& application) {
    return application.key_pause_active_.load();
  }
  // The address of each member the preview is handed, in the order PreviewApplication names them.
  static std::vector<const volatile void*> members(PipelineApplication& application) {
    return {
        &application.ui_preview_window_ids_,
        &application.source_render_window_ids_,
        &application.render_window_id_,
        &application.preview_routes_,
        &application.ui_preview_channels_,
        &application.preview_overlay_state_,
        &application.game_id_,
        &application.rink_map_preview_requested_,
        &application.rink_map_preview_active_,
        &application.cintr_,
        &application.player_drawing_layers_,
        &application.stage_windows_,
        &application.stage_app_contexts_,
        &application.current_stage_,
        &application.quit_,
        &application.main_loop_,
        &application.player_frame_scan_,
        &application.player_scan_interrupted_,
        &application.pipeline_recreation_active_,
        &application.pipeline_access_mu_,
        &application.runtime_seek_blocks_pause_,
    };
  }
};

namespace {

namespace fs = std::filesystem;
using Access = PipelineApplicationPreviewTestAccess;
using Contexts = std::vector<std::shared_ptr<HmApp>>;

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

// What the application printed since the last look, standard output and standard error apart.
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

// A sink with a last sample to read, which the test chooses: caps that are no video's, or a picture of 16 by
// 16. A capture that reads the first fails in words that no other sink of this test brings about, which is
// how a case tells which of two sinks was read; a capture that reads the second writes a picture.
struct SampleSink {
  GstElement parent;
  gboolean picture;
};
struct SampleSinkClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(SampleSink, sample_sink, GST_TYPE_ELEMENT)
void sample_sink_get_property(GObject* object, guint, GValue* value, GParamSpec*) {
  const bool picture = reinterpret_cast<SampleSink*>(object)->picture != FALSE;
  GstBuffer* buffer = picture ? gst_buffer_new_allocate(nullptr, 16 * 16 * 4, nullptr) : gst_buffer_new();
  if (picture)
    gst_buffer_memset(buffer, 0, 0x60, 16 * 16 * 4);
  GstCaps* caps = picture
      ? gst_caps_from_string(
            "video/x-raw, format=(string)BGRx, width=(int)16, height=(int)16, framerate=(fraction)30/1")
      : gst_caps_new_empty_simple("application/x-no-picture");
  g_value_take_boxed(value, gst_sample_new(buffer, caps, nullptr, nullptr));
  gst_caps_unref(caps);
  gst_buffer_unref(buffer);
}
void sample_sink_class_init(SampleSinkClass* type) {
  GObjectClass* object = G_OBJECT_CLASS(type);
  object->get_property = sample_sink_get_property;
  g_object_class_install_property(
      object, 1, g_param_spec_boxed("last-sample", "last-sample", "last-sample", GST_TYPE_SAMPLE, G_PARAM_READABLE));
}
void sample_sink_init(SampleSink* sink) {
  sink->picture = FALSE;
}
GstElement* sample_sink(bool picture) {
  auto* sink = reinterpret_cast<SampleSink*>(gst_object_ref_sink(g_object_new(sample_sink_get_type(), nullptr)));
  sink->picture = picture ? TRUE : FALSE;
  return GST_ELEMENT(sink);
}

// The preview the application was given: every question in the order it was asked, and the answers a case
// set beforehand.
struct Asked {
  std::string what;
  const Contexts* contexts{nullptr};
  bool sources_only{false};
  bool restarting{false};
  guint context{0};
  std::map<int, guintptr>* windows{nullptr};
  std::set<guintptr>* owned{nullptr};
  long stage{0};
  guint64 number{0};
  // What the application's state was when the question came.
  std::vector<GstState> states;
  gint application_returns{0};
  bool recreating{false};
  size_t routes{0};
  size_t channels{0};
  size_t pipelines_gone{0};
};
std::vector<Asked> asked;
int previews_made = 0;
int device_asked = 0;
std::unique_ptr<hm::application::PreviewApplication> handed;
const Contexts* watched = nullptr;
const PipelineApplication* watched_application = nullptr;

// What stood of the routes and of the channels' table each time one of a stage's pipelines went.
struct AtDestruction {
  size_t routes{0};
  size_t channels{0};
};
std::vector<AtDestruction> gone;
void pipeline_goes(gpointer, GObject*) {
  AtDestruction at;
  if (handed) {
    at.routes = handed->preview_routes.channels().size();
    at.channels = handed->ui_preview_channels.size();
  }
  gone.push_back(at);
}

absl::Status answer_build = absl::OkStatus();
absl::Status answer_open = absl::OkStatus();
GstElement* answer_program_sink = nullptr;
bool answer_release = false;
GstElement* answer_source_sink = nullptr;
size_t answer_sinks = 0;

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
  if (watched_application)
    entry.application_returns = Access::return_value(*watched_application);
  entry.recreating = handed && handed->pipeline_recreation_active.load();
  if (handed) {
    entry.routes = handed->preview_routes.channels().size();
    entry.channels = handed->ui_preview_channels.size();
  }
  entry.pipelines_gone = gone.size();
  return entry;
}

class WrittenDown final : public hm::application::Preview {
 public:
  absl::Status Build(const Contexts& app_contexts, bool sources_only, bool restarting_after_calibration) override {
    Asked entry = now("Build");
    entry.contexts = &app_contexts;
    entry.sources_only = sources_only;
    entry.restarting = restarting_after_calibration;
    asked.push_back(entry);
    return answer_build;
  }
  GstElement* CaptureProgramSink(const Contexts& contexts, bool& release_sink) override {
    Asked entry = now("CaptureProgramSink");
    entry.contexts = &contexts;
    asked.push_back(entry);
    release_sink = answer_release;
    return answer_program_sink;
  }
  GstElement* CaptureSourceSink(const Contexts& contexts, guint64 source_index) override {
    Asked entry = now("CaptureSourceSink");
    entry.contexts = &contexts;
    entry.number = source_index;
    asked.push_back(entry);
    return answer_source_sink;
  }
  size_t GiveRenderSinksWindow(const Contexts& app_contexts, guint64 window_id) override {
    Asked entry = now("GiveRenderSinksWindow");
    entry.contexts = &app_contexts;
    entry.number = window_id;
    asked.push_back(entry);
    return answer_sinks;
  }
  absl::Status OpenWindows(const Contexts& app_contexts) override {
    Asked entry = now("OpenWindows");
    entry.contexts = &app_contexts;
    asked.push_back(entry);
    return answer_open;
  }
  void MakeWindows(
      const Contexts& app_contexts,
      guint i,
      std::map<int, guintptr>& windows,
      const std::shared_ptr<std::set<guintptr>>& owned_windows) override {
    Asked entry = now("MakeWindows");
    entry.contexts = &app_contexts;
    entry.context = i;
    entry.windows = &windows;
    entry.owned = owned_windows.get();
    asked.push_back(entry);
    // As a side does: the context's window, and that the side made it.
    windows[static_cast<int>(i)] = 1000 + i;
    if (owned_windows)
      owned_windows->insert(1000 + i);
  }
  void EndWindows(long stage, const std::shared_ptr<std::set<guintptr>>& owned_windows) override {
    Asked entry = now("EndWindows");
    entry.stage = stage;
    entry.owned = owned_windows.get();
    entry.number = owned_windows ? owned_windows->size() : 0;
    asked.push_back(entry);
  }
};

std::string order() {
  std::string text;
  for (const Asked& entry : asked)
    text += (text.empty() ? "" : " ") + entry.what;
  return text;
}

struct Games {
  fs::path root;
  int made{0};
};

// Contexts with their game's configuration loaded and a pipeline with no element in it.
Contexts make_contexts(Games& games, int count, std::vector<GstElement*>* pipelines) {
  Contexts contexts;
  for (int index = 0; index < count; ++index) {
    const std::string game = "game-" + std::to_string(games.made++);
    fs::create_directories(games.root / game / "_hockeymon");
    auto context = std::make_shared<HmApp>(game, "", 0);
    const absl::Status loaded = context->load_config();
    expect(loaded.ok(), game + ": the game's configuration loads: " + loaded.ToString());
    context->index = static_cast<guint>(index);
    if (pipelines) {
      pipelines->push_back(gst_pipeline_new(game.c_str()));
      context->pipeline.pipeline = pipelines->back();
    }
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

// The preview is made once, when the application is, and handed the application's own members.
void made_with_the_applications_members() {
  const int before = previews_made;
  PipelineApplication application;
  expect(
      previews_made == before + 1,
      "an application makes one preview, and made " + std::to_string(previews_made - before));
  if (!handed)
    return;
  const std::vector<const volatile void*> members = Access::members(application);
  const std::vector<std::pair<const char*, const volatile void*>> given = {
      {"ui_preview_window_ids", &handed->ui_preview_window_ids},
      {"source_render_window_ids", &handed->source_render_window_ids},
      {"render_window_id", &handed->render_window_id},
      {"preview_routes", &handed->preview_routes},
      {"ui_preview_channels", &handed->ui_preview_channels},
      {"preview_overlay_state", &handed->preview_overlay_state},
      {"game_id", &handed->game_id},
      {"rink_map_preview_requested", &handed->rink_map_preview_requested},
      {"rink_map_preview_active", &handed->rink_map_preview_active},
      {"cintr", &handed->cintr},
      {"player_drawing_layers", &handed->player_drawing_layers},
      {"stage_windows", &handed->stage_windows},
      {"stage_app_contexts", &handed->stage_app_contexts},
      {"current_stage", &handed->current_stage},
      {"quit", &handed->quit},
      {"main_loop", &handed->main_loop},
      {"player_frame_scan", &handed->player_frame_scan},
      {"player_scan_interrupted", &handed->player_scan_interrupted},
      {"pipeline_recreation_active", &handed->pipeline_recreation_active},
      {"pipeline_access_mu", &handed->pipeline_access_mu},
      {"runtime_seek_blocks_pause", &handed->runtime_seek_blocks_pause},
  };
  expect(members.size() == given.size(), "the test names every member the preview is handed");
  for (size_t index = 0; index < given.size() && index < members.size(); ++index)
    expect(
        given[index].second == members[index],
        std::string("the preview's ") + given[index].first + " is the application's member of that name");
  expect(handed->low_gpu_memory_profile != nullptr, "the preview is handed the reading of the launch's memory profile");
  if (handed->low_gpu_memory_profile) {
    // The function is the application's statement that reads a context's configuration.
    YAML::Node low, standard;
    low["runtime"]["resolved_gpu_memory_profile"] = "low";
    standard["runtime"]["resolved_gpu_memory_profile"] = "standard";
    expect(handed->low_gpu_memory_profile(low), "a configuration that resolved the low memory profile says so");
    expect(!handed->low_gpu_memory_profile(standard), "one that resolved the standard profile says it did not");
  }
  expect(handed->manages_its_own_window != nullptr, "the preview is handed the test for a sink with its own window");
  expect(handed->report_last_render_sample != nullptr, "the preview is handed the report of a render sink's sample");
  expect(
      handed->select_video_converter_for_element_creation != nullptr,
      "the preview is handed the selection of the video converter");
  expect(static_cast<bool>(handed->apply_preview_overlay_state), "the preview is handed the overlays' application");
  expect(static_cast<bool>(handed->update_preview_overlay_producers), "the preview is handed the producers' update");
  expect(static_cast<bool>(handed->pause_by_key), "the preview is handed the application's pause by a key");
  expect(static_cast<bool>(handed->resume_by_key), "the preview is handed the application's resume by a key");
  // The helper answers for a sink that is none: no window of its own.
  if (handed->manages_its_own_window)
    expect(!handed->manages_its_own_window(nullptr), "no sink manages no window");
  // And it is the application's test, which tells a sink by its factory, not a function that answers the
  // same for every sink. No plugin is scanned here, so the factory of the sink that makes its own window is
  // one the test registers under that name, for a type of its own: a factory registered for GstBin's type
  // would be the factory of every bin made after it.
  if (handed->manages_its_own_window) {
    static const GType window_owner = g_type_register_static_simple(
        GST_TYPE_BIN,
        "PreviewCallsTestWindowOwner",
        sizeof(GstBinClass),
        nullptr,
        sizeof(GstBin),
        nullptr,
        static_cast<GTypeFlags>(0));
    expect(
        gst_element_register(nullptr, NVDS_ELEM_SINK_3D, GST_RANK_NONE, window_owner),
        "the test's type is registered under the name of the sink that makes its own window");
    GstElement* with_window = gst_element_factory_make(NVDS_ELEM_SINK_3D, nullptr);
    expect(with_window != nullptr, "an element of that factory is made");
    if (with_window) {
      gst_object_ref_sink(with_window);
      expect(handed->manages_its_own_window(with_window), "a sink of that factory manages its own window");
      gst_object_unref(with_window);
    }
    GstElement* without = gst_bin_new(nullptr);
    gst_object_ref_sink(without);
    expect(!handed->manages_its_own_window(without), "a sink of another factory does not");
    gst_object_unref(without);
  }
  // The overlays' application is the application's own, asked with both of the caller's arguments. This
  // application has no channel, no browser's preview and no producer: asked for the producers alone it has
  // nothing to refuse, and asked for the sinks it refuses, having none.
  if (handed->apply_preview_overlay_state) {
    const hm::pipeline_internal::PreviewOverlaySelection nothing{};
    expect(
        handed->apply_preview_overlay_state(nothing, /*apply_sinks=*/false),
        "the overlays applied to the producers alone, where there is none, are applied");
    expect(
        !handed->apply_preview_overlay_state(nothing, /*apply_sinks=*/true),
        "the overlays applied to the sinks, where there is none, are refused");
  }
  if (handed->update_preview_overlay_producers)
    expect(handed->update_preview_overlay_producers(), "the producers' update, where there is none, succeeds");
}

// createMainLoop: the display before the first context, each context's windows between the two places a
// pipeline is paused for the models, and the end in the stage's cleanup once the pipelines are destroyed.
void main_loop_asks_in_order(Games& games, int count, bool open_fails) {
  const std::string name = std::string("createMainLoop with ") + std::to_string(count) + " contexts" +
      (open_fails ? ", the display refused" : "");
  g_unsetenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION");
  std::vector<GstElement*> pipelines;
  Contexts contexts = make_contexts(games, count, &pipelines);
  Contexts elsewhere = make_contexts(games, 1, nullptr);
  {
    PipelineApplication application;
    asked.clear();
    watched = &contexts;
    answer_open = open_fails ? absl::InternalError("no display for this test") : absl::OkStatus();
    std::map<int, guintptr> windows;
    const int asked_before = device_asked;
    {
      CleanupStack cleanup;
      const absl::Status status = application.createMainLoop(contexts, windows, cleanup);
      if (open_fails) {
        expect(
            absl::IsInternal(status) && status.message() == "no display for this test",
            name + ": the preview's refusal is createMainLoop's status: " + status.ToString());
        expect(order() == "OpenWindows", name + ": nothing is asked after the refusal, and was asked: " + order());
        for (size_t index = 0; index < pipelines.size(); ++index)
          expect(
              asked.empty() || asked[0].states[index] == GST_STATE_NULL,
              name + ": no pipeline is paused before the display is asked for");
      } else {
        expect(status.ok(), name + ": createMainLoop succeeds: " + status.ToString());
#if !defined(__aarch64__)
        expect(
            device_asked == asked_before + count,
            name +
                ": the backend is asked about its device once a context, and it is the test's answer that is "
                "asked: " +
                std::to_string(device_asked - asked_before) + " times");
#else
        expect(device_asked == asked_before, name + ": built for aarch64 the backend is not asked about its device");
#endif
        std::string wanted = "OpenWindows";
        for (int index = 0; index < count; ++index)
          wanted += " MakeWindows";
        expect(order() == wanted, name + ": the questions are " + wanted + ", and were: " + order());
        if (order() == wanted) {
          expect(asked[0].contexts == &contexts, name + ": the display is asked for with the stage's contexts");
          for (int index = 0; index < count; ++index) {
            const Asked& entry = asked[static_cast<size_t>(index) + 1];
            const std::string which = name + ": context " + std::to_string(index);
            expect(entry.contexts == &contexts, which + " is asked for with the stage's contexts");
            expect(entry.context == static_cast<guint>(index), which + " is asked for by its number");
            expect(entry.windows == &windows, which + " is handed the stage's windows");
            expect(entry.owned != nullptr, which + " is handed the set of windows the stage makes");
            expect(entry.owned == asked[1].owned, which + " is handed the same set as the first");
            // Where the pause for the models stands: before a context's windows on aarch64, after them
            // elsewhere. The device here answers that it is not integrated, so every pipeline is paused.
#if defined(__aarch64__)
            const GstState own = GST_STATE_PAUSED;
#else
            const GstState own = GST_STATE_NULL;
#endif
            expect(
                entry.states[static_cast<size_t>(index)] == own,
                which + ": its pipeline is " + gst_element_state_get_name(own) + " when its windows are made, and is " +
                    gst_element_state_get_name(entry.states[static_cast<size_t>(index)]));
            for (int earlier = 0; earlier < index; ++earlier)
              expect(
                  entry.states[static_cast<size_t>(earlier)] == GST_STATE_PAUSED,
                  which + ": the pipeline of context " + std::to_string(earlier) + " is paused by then");
          }
          for (int index = 0; index < count; ++index)
            expect(
                windows.count(index) == 1 && windows[index] == 1000 + static_cast<guintptr>(index),
                name + ": the window the preview recorded for context " + std::to_string(index) + " is the stage's");
        }
      }
      asked.clear();
      // The stage's cleanup runs here, before the application goes. It goes through the stage's contexts,
      // destroying each one's pipeline, and takes a context's failure as the application's own on the way.
      // destroy_pipeline takes a context's pipeline only where the context is marked as holding a graph, as
      // create_pipeline marks it. Marked here, each of the test's pipelines says when it goes, and what stood
      // of the routes and the channels' table then: a route's callbacks are borrowed from the graph's
      // elements.
      gone.clear();
      for (auto& context : contexts)
        context->pipeline_cleanup_complete = FALSE;
      for (GstElement* pipeline : pipelines)
        g_object_weak_ref(G_OBJECT(pipeline), pipeline_goes, nullptr);
      expect(Access::return_value(application) == 0, name + ": the application has not failed before its cleanup");
      // Where the display was refused no context has failed, and the application's own status stays.
      if (!open_fails) {
        for (auto& context : contexts)
          context->return_value = -1;
      }
      // Something for the cleanup to take before the windows end: a route and a channel's record, as a
      // build leaves them.
      handed->preview_routes.register_route(
          "held",
          {
              [](bool, std::uint64_t) {},
              [](bool, std::uint64_t) {},
              [] { return true; },
              [](std::uint64_t) {},
              [](std::uint64_t) { return true; },
              [](std::uint64_t) { return true; },
          });
      handed->ui_preview_channels["held"] = hm::application::PreviewChannel{};
      // And two contexts whose clock a process pause stopped: one of this stage, one of another.
      Access::clock_paused(application).push_back(contexts.front());
      Access::clock_paused(application).push_back(elsewhere.front());
      watched_application = &application;
    }
    {
      const auto& paused = Access::clock_paused(application);
      expect(
          paused.size() == 1 && paused.front().lock() == elsewhere.front(),
          name +
              ": the cleanup takes the stage's contexts out of those a process pause stopped and leaves another "
              "stage's: " +
              std::to_string(paused.size()) + " left");
    }
    expect(
        gone.size() == static_cast<size_t>(count),
        name + ": the cleanup destroys the pipeline of each of the " + std::to_string(count) +
            " contexts, and destroyed " + std::to_string(gone.size()));
    for (const AtDestruction& at : gone)
      expect(
          at.routes == 0 && at.channels == 0,
          name + ": the routes are forgotten and the channels' table is cleared before a pipeline is destroyed, and " +
              std::to_string(at.routes) + " routes and " + std::to_string(at.channels) + " records stood");
    expect(
        order() == "EndWindows", name + ": the stage's cleanup asks for the windows' end once, and asked: " + order());
    if (order() == "EndWindows") {
      const Asked& entry = asked[0];
      expect(
          entry.pipelines_gone == static_cast<size_t>(count),
          name + ": every pipeline of the stage is destroyed before the windows end, and " +
              std::to_string(entry.pipelines_gone) + " were");
      expect(entry.stage == 0, name + ": the end is asked for the stage the loop was made in");
      expect(entry.owned != nullptr, name + ": the end is handed the set of windows the stage made");
      expect(
          entry.number == (open_fails ? 0U : static_cast<guint64>(count)),
          name + ": that set holds the windows the preview made, " + std::to_string(count) + ", and holds " +
              std::to_string(entry.number));
      expect(
          entry.application_returns == (open_fails ? 0 : -1),
          name +
              ": the cleanup has been through the stage's contexts, where it destroys each pipeline, before the "
              "windows end, and takes a failure only from a context that has one: " +
              std::to_string(entry.application_returns));
      expect(
          entry.routes == 0 && entry.channels == 0,
          name + ": the routes are forgotten and the channels' table is cleared before the windows end");
      expect(entry.recreating, name + ": the windows end while the application marks its graph as being replaced");
    }
    expect(!handed->pipeline_recreation_active.load(), name + ": the mark is taken off after the windows' end");
    watched = nullptr;
    watched_application = nullptr;
    answer_open = absl::OkStatus();
  }
  // destroy_pipeline has taken the pipelines, and with each the test's one reference.
  for (auto& context : contexts)
    context->pipeline.pipeline = nullptr;
  pipelines.clear();
  gone.clear();
}

// The pause for the models stands behind a context's windows (before them on aarch64). One that an interrupt
// cancels ends the loop's making without an error and tells the application to quit; one that fails is
// createMainLoop's error, said once, and nothing is asked for the contexts behind it.
void main_loop_pause_ends(Games& games) {
  g_unsetenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION");
  {
    const std::string name = "createMainLoop, the pause cancelled";
    std::vector<GstElement*> pipelines;
    Contexts contexts = make_contexts(games, 2, &pipelines);
    {
      PipelineApplication application;
      asked.clear();
      watched = &contexts;
      std::map<int, guintptr> windows;
      handed->cintr = 1;
      take(printed);
      {
        CleanupStack cleanup;
        const absl::Status status = application.createMainLoop(contexts, windows, cleanup);
        expect(status.ok(), name + ": createMainLoop is not an error: " + status.ToString());
        expect(handed->quit != FALSE, name + ": the application is told to quit");
#if defined(__aarch64__)
        const std::string wanted = "OpenWindows";
#else
        const std::string wanted = "OpenWindows MakeWindows";
#endif
        expect(order() == wanted, name + ": the questions are " + wanted + ", and were: " + order());
        expect(
            take(printed).find("Failed to set pipeline to PAUSED") == std::string::npos, name + ": no failure is said");
        asked.clear();
        handed->cintr = 0;
      }
      watched = nullptr;
    }
    release(contexts, pipelines);
  }
  {
    const std::string name = "createMainLoop, a pause that fails";
    std::vector<GstElement*> pipelines;
    Contexts contexts = make_contexts(games, 3, &pipelines);
    // The second context has no pipeline: its pause fails.
    GstElement* second = contexts[1]->pipeline.pipeline;
    contexts[1]->pipeline.pipeline = nullptr;
    {
      PipelineApplication application;
      asked.clear();
      watched = &contexts;
      std::map<int, guintptr> windows;
      take(printed);
      {
        CleanupStack cleanup;
        const absl::Status status = application.createMainLoop(contexts, windows, cleanup);
        expect(
            absl::IsInvalidArgument(status) && status.message() == "Missing pipeline while initializing models",
            name + ": the pause's error is createMainLoop's: " + status.ToString());
        expect(handed->quit == FALSE, name + ": the application is not told to quit");
#if defined(__aarch64__)
        const std::string wanted = "OpenWindows MakeWindows";
#else
        const std::string wanted = "OpenWindows MakeWindows MakeWindows";
#endif
        expect(order() == wanted, name + ": the questions are " + wanted + ", and were: " + order());
        const std::string said = take(printed);
        const std::string words = "Failed to set pipeline to PAUSED";
        expect(
            said.find(words) != std::string::npos && said.find(words) == said.rfind(words),
            name + ": the failure is said once: " + said);
        asked.clear();
      }
      watched = nullptr;
    }
    contexts[1]->pipeline.pipeline = second;
    release(contexts, pipelines);
  }
}

// configure_source_preview_sinks is the builder's question and nothing more.
void builder_is_asked(Games& games) {
  Contexts contexts = make_contexts(games, 1, nullptr);
  PipelineApplication application;
  struct Case {
    bool sources_only, restarting;
    absl::Status answer;
  };
  const Case cases[] = {
      {false, false, absl::OkStatus()},
      {true, false, absl::OkStatus()},
      {false, true, absl::OkStatus()},
      {true, true, absl::InternalError("the builder's own words")},
  };
  for (const Case& test : cases) {
    asked.clear();
    answer_build = test.answer;
    const absl::Status status = Access::build(application, contexts, test.sources_only, test.restarting);
    const std::string name = std::string("the builder, sources_only=") + (test.sources_only ? "1" : "0") +
        " restarting=" + (test.restarting ? "1" : "0");
    expect(order() == "Build", name + ": asked once, and nothing else: " + order());
    if (order() != "Build")
      continue;
    expect(asked[0].contexts == &contexts, name + ": handed the caller's contexts");
    expect(asked[0].sources_only == test.sources_only, name + ": handed sources_only as the caller gave it");
    expect(
        asked[0].restarting == test.restarting, name + ": handed restarting_after_calibration as the caller gave it");
    expect(status == test.answer, name + ": the builder's status is the caller's: " + status.ToString());
  }
  answer_build = absl::OkStatus();
}

// The capture asks the preview for a sink only where the channel has no route of the desktop's, and for the
// channel's kind.
void capture_asks_for_a_sink(Games& games) {
  Contexts contexts = make_contexts(games, 1, nullptr);
  PipelineApplication application;
  const std::string path = "/nowhere/frame.jpg";
  // Before the application has a stage: the frame is unavailable, and the preview is asked nothing.
  asked.clear();
  take(printed);
  expect(Access::capture(application, "main", path), "a capture before any stage is answered");
  expect(asked.empty(), "a capture before any stage asks the preview nothing: " + order());
  expect(
      take(printed) == "runtime preview frame unavailable channel=main path=" + path + "\n",
      "a capture before any stage says that the frame is unavailable");
  Access::stage(application, 0, contexts);
  const Contexts& staged = handed->stage_app_contexts.at(0);

  // Program without a route, and no sink: the question, and the record of a capture that found none.
  asked.clear();
  take(printed);
  answer_program_sink = nullptr;
  answer_release = false;
  expect(Access::capture(application, "main", path), "a capture of Program without a sink is answered");
  expect(order() == "CaptureProgramSink", "a capture of Program asks for Program's sink, and asked: " + order());
  if (order() == "CaptureProgramSink")
    expect(asked[0].contexts == &staged, "Program's sink is asked for with the current stage's contexts");
  expect(
      take(printed) == "runtime preview frame unavailable channel=main path=" + path + "\n",
      "a capture without a sink says that the frame is unavailable");

  // Program without a route, a sink with the caller's reference: read, then released once.
  GstElement* sink = gst_bin_new("stand-in-sink");
  gst_object_ref_sink(sink);
  gst_object_ref(sink);
  asked.clear();
  answer_program_sink = sink;
  answer_release = true;
  expect(Access::capture(application, "main", path), "a capture of Program with a sink is answered");
  expect(order() == "CaptureProgramSink", "the second capture of Program asks once: " + order());
  expect(GST_OBJECT_REFCOUNT_VALUE(sink) == 1, "a sink handed with a reference is released once");
  expect(
      take(printed) == "runtime preview frame unavailable channel=main path=" + path + " message=no retained frame\n",
      "a sink that retains nothing is reported as holding no frame");

  // The same sink without a reference: not released.
  asked.clear();
  answer_release = false;
  Access::capture(application, "main", path);
  expect(GST_OBJECT_REFCOUNT_VALUE(sink) == 1, "a sink handed without a reference is not released");
  take(printed);
  answer_program_sink = nullptr;

  // A camera by its number, and only where the channel names one.
  asked.clear();
  answer_source_sink = nullptr;
  Access::capture(application, "source1", path);
  expect(order() == "CaptureSourceSink", "a capture of a camera asks for that camera's sink, and asked: " + order());
  if (order() == "CaptureSourceSink") {
    expect(asked[0].number == 1, "the camera is asked for by the number in the channel's name");
    expect(asked[0].contexts == &staged, "a camera's sink is asked for with the current stage's contexts");
  }
  expect(
      take(printed) == "runtime preview frame unavailable channel=source1 path=" + path + "\n",
      "a camera without a sink is unavailable");
  asked.clear();
  answer_source_sink = sink;
  Access::capture(application, "source0", path);
  expect(order() == "CaptureSourceSink" && asked[0].number == 0, "the first camera is number 0");
  expect(GST_OBJECT_REFCOUNT_VALUE(sink) == 1, "a camera's sink is not released");
  expect(
      take(printed) ==
          "runtime preview frame unavailable channel=source0 path=" + path + " message=no retained frame\n",
      "a camera's sink that retains nothing is reported as holding no frame");
  answer_source_sink = nullptr;
  for (const char* channel : {"sourceX", "source", "source-1", "stitched", "other"}) {
    asked.clear();
    Access::capture(application, channel, path);
    expect(asked.empty(), std::string("a capture of ") + channel + " asks the preview nothing, and asked: " + order());
    expect(
        take(printed) == std::string("runtime preview frame unavailable channel=") + channel + " path=" + path + "\n",
        std::string("a capture of ") + channel + " is unavailable");
  }

  // Stitched without a route is read from the preview sink of the stage's stitcher, where it has one: the
  // preview is asked nothing, and the sink is the graph's and is not released.
  contexts.front()->pipeline.hmstitcher_bin.preview_sink = sink;
  asked.clear();
  Access::capture(application, "stitched", path);
  expect(asked.empty(), "a capture of Stitched from the stitcher's own sink asks the preview nothing: " + order());
  expect(GST_OBJECT_REFCOUNT_VALUE(sink) == 1, "the stitcher's own sink is not released");
  expect(
      take(printed) ==
          "runtime preview frame unavailable channel=stitched path=" + path + " message=no retained frame\n",
      "the stitcher's own sink that retains nothing is reported as holding no frame");
  contexts.front()->pipeline.hmstitcher_bin.preview_sink = nullptr;
  {
    // Which context's: the first of the stage that has such a sink. The stage here begins with an entry that
    // is no context, then a context whose stitcher has no preview sink, then one whose sink has a sample that
    // is no picture, then one with the stand-in that retains nothing. What the capture says is what the
    // third entry's sink brings about.
    Contexts more = make_contexts(games, 3, nullptr);
    GstElement* no_picture = sample_sink(/*picture=*/false);
    more[1]->pipeline.hmstitcher_bin.preview_sink = no_picture;
    more[2]->pipeline.hmstitcher_bin.preview_sink = sink;
    Access::stage(application, 1, {nullptr, more[0], more[1], more[2]});
    asked.clear();
    Access::capture(application, "stitched", path);
    expect(asked.empty(), "a capture of Stitched in a stage of several contexts asks the preview nothing: " + order());
    const std::string said = take(printed);
    expect(
        said == "runtime preview frame failed channel=stitched path=" + path + " message=invalid sample\n",
        "Stitched is read from the first context of the stage whose stitcher has a preview sink: " + said);
    more[1]->pipeline.hmstitcher_bin.preview_sink = nullptr;
    more[2]->pipeline.hmstitcher_bin.preview_sink = nullptr;
    Access::stage(application, 1, {});
    Access::stage(application, 0, contexts);
    gst_object_unref(no_picture);
  }
  {
    // A sink that retains a picture: the capture writes it where the command says and says its size, in one
    // record; where the directory is not there it says so.
    GstElement* picture = sample_sink(/*picture=*/true);
    contexts.front()->pipeline.hmstitcher_bin.preview_sink = picture;
    take(printed);
    Access::capture(application, "stitched", path);
    expect(
        take(printed) ==
            "runtime preview frame failed channel=stitched path=" + path + " message=output directory is unavailable\n",
        "a picture that cannot be written where the command says is a failure with that reason");
    const fs::path written = games.root / "captured.jpg";
    asked.clear();
    Access::capture(application, "stitched", written.string());
    const std::string said = take(printed);
    expect(
        said == "runtime preview frame channel=stitched path=" + written.string() + " width=16 height=16\n",
        "a retained picture is written and reported with its size, in that one record: " + said);
    std::error_code error;
    expect(fs::file_size(written, error) > 0 && !error, "the picture's file is there");
    fs::remove(written, error);
    expect(
        asked.empty() && GST_OBJECT_REFCOUNT_VALUE(picture) == 1, "and the sink is asked of nobody and not released");
    contexts.front()->pipeline.hmstitcher_bin.preview_sink = nullptr;
    gst_object_unref(picture);
  }

  // A channel with a route of the desktop's is read from its own sink: the preview is not asked.
  for (const char* channel : {"main", "program"}) {
    handed->ui_preview_channels["program"] = hm::application::PreviewChannel{nullptr, nullptr, sink};
    asked.clear();
    Access::capture(application, channel, path);
    expect(
        asked.empty(),
        std::string("a capture of ") + channel + " with a Program route asks the preview nothing: " + order());
    const std::string said = take(printed);
    // The route's sink is read as a preview sink, which the stand-in is not: the reason is the preview's own,
    // not that a sink retains nothing.
    expect(
        said ==
            std::string("runtime preview frame unavailable channel=") + channel + " path=" + path +
                " message=GPU preview renderer is unavailable\n",
        std::string("a route's sink that is no preview sink is unavailable with the preview's reason: ") + said);
    handed->ui_preview_channels.clear();
  }
  // A route of Program's is Program's alone: with it there, a camera without a route is still asked for.
  handed->ui_preview_channels["program"] = hm::application::PreviewChannel{nullptr, nullptr, sink};
  asked.clear();
  answer_source_sink = nullptr;
  Access::capture(application, "source0", path);
  expect(
      order() == "CaptureSourceSink",
      "with a Program route there, a capture of a camera without one asks for the camera's sink: " + order());
  take(printed);
  handed->ui_preview_channels.clear();
  gst_object_unref(sink);
}

// The render window command: the preview gives the sinks their window and says how many took it; the
// application keeps the window only where one did.
void render_window_is_given(Games& games) {
  Contexts contexts = make_contexts(games, 2, nullptr);
  PipelineApplication application;
  Access::stage(application, 0, contexts);
  const Contexts& staged = handed->stage_app_contexts.at(0);
  handed->stage_windows[0][0] = 11;

  asked.clear();
  take(complained);
  expect(!Access::render_window(application, 0), "window 0 is refused");
  expect(asked.empty(), "window 0 is refused before the preview is asked");
  expect(
      take(complained) == "runtime render window failed: XID must be positive\n",
      "window 0 is refused in the command's words");

  answer_sinks = 0;
  expect(!Access::render_window(application, 77), "a window no sink took is refused");
  expect(order() == "GiveRenderSinksWindow", "the window is given through the preview, once: " + order());
  if (order() == "GiveRenderSinksWindow") {
    expect(asked[0].number == 77, "the preview is handed the command's window");
    expect(asked[0].contexts == &staged, "the preview is handed the current stage's contexts");
  }
  expect(
      take(complained) == "runtime render window failed: no embedded render sink is active\n",
      "a window no sink took is refused in the command's words");
  expect(handed->render_window_id == 0, "a window no sink took is not kept as the launch's window");
  expect(handed->stage_windows[0][0] == 11, "a window no sink took leaves the stage's window as it was");

  asked.clear();
  take(printed);
  answer_sinks = 2;
  expect(Access::render_window(application, 78), "a window two sinks took is accepted");
  expect(order() == "GiveRenderSinksWindow" && asked[0].number == 78, "the second window is given once");
  expect(take(printed) == "runtime render window id=78 sinks=2\n", "the command says how many sinks took the window");
  expect(handed->render_window_id == 78, "the window is kept as the launch's window");
  expect(handed->stage_windows[0][0] == 78, "the stage's window of a context that had one is the new one");
  expect(handed->stage_windows[0].count(1) == 0, "a context that had no window gets none");
  // A stage with an entry that is no context: passed over.
  Access::stage(application, 0, {contexts[0], nullptr, contexts[1]});
  answer_sinks = 1;
  expect(Access::render_window(application, 80), "a window is accepted in a stage with an entry that is no context");
  expect(handed->stage_windows[0][0] == 80, "and the stage's window of the context that had one is the new one");
  // A stage whose windows nothing recorded: the window is kept as the launch's, and no table is made or touched.
  Access::stage(application, 3, contexts);
  expect(Access::render_window(application, 81), "a window is accepted in a stage that recorded no window");
  expect(handed->render_window_id == 81, "and is kept as the launch's window");
  expect(
      handed->stage_windows.count(3) == 0 && handed->stage_windows.size() == 1 && handed->stage_windows[0][0] == 80,
      "no window is recorded for that stage, and the other stage's stays");
  take(printed);
  answer_sinks = 0;
}

// The keys of a window a side makes. What the preview is handed for them is the application's own pause and
// resume by a key: called as the windows' thread calls them, on a thread of their own and under the lock
// that thread holds, they pause and resume the stage's pipelines, and the pause is an operator's to the
// no-progress watchdog of a run with a time limit, which the loop's look then leaves running past its minute.
// A side that paused the pipelines itself would leave such a run to be stopped a minute into its pause.
void a_windows_keys_are_the_applications(Games& games) {
  const std::string name = "the keys of a window";
  std::vector<GstElement*> pipelines;
  Contexts contexts = make_contexts(games, 1, &pipelines);
  {
    PipelineApplication application;
    const bool given = handed && handed->pause_by_key && handed->resume_by_key;
    expect(given, name + ": the preview is handed the pause and the resume by a key");
    if (given) {
      Access::stage(application, 0, contexts);
      Access::limit(application, 5 * GST_SECOND);
      const auto state = [&] {
        GstState now = GST_STATE_VOID_PENDING;
        gst_element_get_state(pipelines[0], &now, nullptr, 0);
        return now;
      };
      const auto on_the_windows_thread = [](const std::function<void()>& key) {
        std::thread([&key] {
          std::lock_guard<std::mutex> lock(handed->pipeline_access_mu);
          key();
        }).join();
      };
      const std::chrono::seconds more_than_a_minute(61);
      expect(
          gst_element_set_state(pipelines[0], GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          name + ": the stage's pipeline plays");

      on_the_windows_thread(handed->pause_by_key);
      expect(state() == GST_STATE_PAUSED, name + ": the pause the preview is handed pauses the stage's pipeline");
      expect(Access::paused_by_key(application), name + ": and the application notes it as a pause by a key");
      Access::last_progress(application, more_than_a_minute);
      auto before = std::chrono::steady_clock::now();
      expect(
          Access::look(application) && !Access::stopped(application),
          name + ": a run with a time limit is not stopped a minute into a pause by the window's key");
      expect(Access::last_progress(application) >= before, name + ": and its minute starts over at that look");

      Access::last_progress(application, more_than_a_minute);
      before = std::chrono::steady_clock::now();
      on_the_windows_thread(handed->resume_by_key);
      expect(state() == GST_STATE_PLAYING, name + ": the resume the preview is handed resumes the stage's pipeline");
      expect(!Access::paused_by_key(application), name + ": and the application's note of the pause is gone");
      expect(Access::last_progress(application) >= before, name + ": and the minute starts over at the resume");
      Access::last_progress(application, more_than_a_minute);
      expect(
          !Access::look(application) && Access::stopped(application),
          name + ": a minute without a picture behind the resume stops the run");
      expect(
          take(complained).find("Timed run saw no video-time progress") != std::string::npos,
          name + ": in the watchdog's words");
      // The resume started the pipeline's rate measurement again, on a timer of the default context that
      // holds the context's own structure. Nothing here runs that context; the timer is taken away.
      pause_perf_measurement(&contexts[0]->perf_struct);
    }
    take(printed);
    take(complained);
  }
  release(contexts, pipelines);
}

} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication& application) {
  ++previews_made;
  handed = std::make_unique<PreviewApplication>(application);
  return std::make_unique<WrittenDown>();
}

// The backend's answer about its device, the test's own: not integrated, and counted.
bool hm::application::DeviceIsIntegrated() {
  ++device_asked;
  return false;
}

int main(int argc, char* argv[]) {
  // The games' root, the account's settings and CUDA's cache are the test's own, and no device is asked for.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("preview-calls-" + std::to_string(getpid()));
  Games games{root / "games"};
  const fs::path home = root / "home";
  fs::create_directories(games.root);
  fs::create_directories(home);
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("TMPDIR", (root / "tmp").c_str(), TRUE);
  fs::create_directories(root / "tmp");
  g_setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), TRUE);
  g_setenv("CUDA_VISIBLE_DEVICES", "", TRUE);
  g_setenv("HM_GAME_DIR", games.root.c_str(), TRUE);
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  g_unsetenv("DISPLAY");
  // A pipeline with no element needs no plugin.
  g_setenv("GST_REGISTRY", (root / "registry.bin").c_str(), TRUE);
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH", "", TRUE);
  gst_init(&argc, &argv);
  g_set_print_handler(keep_print);
  g_set_printerr_handler(keep_complaint);

  made_with_the_applications_members();
  for (const int count : {1, 2, 3})
    main_loop_asks_in_order(games, count, /*open_fails=*/false);
  main_loop_asks_in_order(games, 2, /*open_fails=*/true);
  main_loop_pause_ends(games);
  builder_is_asked(games);
  capture_asks_for_a_sink(games);
  render_window_is_given(games);
  a_windows_keys_are_the_applications(games);

  g_set_print_handler(nullptr);
  g_set_printerr_handler(nullptr);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "the application asks its preview " << previews_made
            << " times for one, and each question where it stood: ok\n";
  return 0;
}
