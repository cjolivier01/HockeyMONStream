// The application's seek, with a side of the sources seam and of the sinks' admission that this
// program defines.
//
// The application's test library holds PipelineApp.cpp and deepstream_app.cpp, and through it
// NVIDIA's side of the seek. The functions defined here are the program's own and are the ones
// called: each writes down that it was asked, looks at what the application had done by then, and
// answers what the case set. So a case sees the order in which the seek calls its nine steps, what
// the application does and prints between them, where a failed step ends it, and whether a place
// went by the seam's answer or by the source bin's member. NVIDIA's side cannot show the last: it
// reads those members.
//
// No pipeline here has a source or plays a picture: the pipelines are empty, or hold one stand-in.
// One case writes recordings of a few frames, which nothing plays: the application reads their
// headers for their lengths.
#include <sys/wait.h>
#include <unistd.h>
#include "gst-nvevent.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/pipeline_utils.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/ChapterLengths.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// What this program's side answers and fails, and what it was asked.
struct Side {
  // The step that answers FALSE; none where empty.
  std::string fails;
  // The step that does not return; none where empty.
  std::string hangs;
  gboolean exact_pair = FALSE;
  gboolean has_playlist = FALSE;
  gboolean offsets_configured = FALSE;
  guint count = 0;
  // The kind of sink this side lets a seek run under, with and without a browser's session.
  NvDsSinkType admitted = NV_DS_SINK_FAKE;
  NvDsSinkType admitted_browser = NV_DS_SINK_FAKE;
};
Side side;
// The steps and the questions asked, and each line the application printed, in order.
std::vector<std::string> trace;
int asked = 0;
std::vector<std::string> sink_questions;

// What the steps saw of the application when they were called.
struct Seen {
  const NvDsSrcParentBin* about = nullptr;
  int about_another = 0;
  const hm::sources::SeekRecord* record = nullptr;
  int another_record = 0;
  GstPad* held = nullptr;
  gpointer skip_data = nullptr;
  gboolean skipped = TRUE;
  GstElement* pipeline = nullptr;
  GstState at_flush = GST_STATE_VOID_PENDING;
  GstState at_stop = GST_STATE_VOID_PENDING;
  bool removed_from_pipeline = false;
  bool created_in_pipeline = false;
  bool bus_empty_at_create = false;
  guint count = 0;
  const NvDsSourceConfig* configs = nullptr;
  const NvDsStreammuxConfig* mux = nullptr;
  uint64_t offset_at_create = 0;
  GstClockTime start_time_at_start = GST_CLOCK_TIME_NONE;
  Clock::time_point begun, flushed, configured, linked;
};
Seen seen;
const std::atomic<uint64_t>* playback_offset = nullptr;

std::string output;
void Capture(const gchar* text) {
  output += text;
  std::string line(text);
  while (!line.empty() && line.back() == '\n')
    line.pop_back();
  const auto elapsed = line.find(" elapsed_ms=");
  if (elapsed != std::string::npos)
    line.erase(elapsed);
  if (line.rfind("HSTREAM_SEEK_PHASE", 0) == 0 || line.rfind("HSTREAM_PIPELINE_RECREATE", 0) == 0)
    trace.push_back(line);
}
std::string complaints;
void Complain(const gchar* text) {
  complaints += text;
}

void Check(bool held, const std::string& what) {
  if (!held)
    throw std::runtime_error(what);
}

bool Has(const std::string& text) {
  return output.find(text) != std::string::npos;
}

std::string Joined(const std::vector<std::string>& names) {
  std::string all;
  for (const std::string& name : names)
    all += (all.empty() ? "" : " | ") + name;
  return all.empty() ? "nothing" : all;
}

gboolean Step(const char* name, const NvDsSrcParentBin* sources) {
  trace.emplace_back(name);
  ++asked;
  if (seen.about && sources != seen.about)
    ++seen.about_another;
  return side.fails != name;
}

void Same(const hm::sources::SeekRecord& record) {
  if (&record != seen.record)
    ++seen.another_record;
}

GstState State(GstElement* element) {
  GstState state = GST_STATE_VOID_PENDING;
  gst_element_get_state(element, &state, nullptr, 0);
  return state;
}

GstElement* Made(GType type) {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(type, nullptr)));
}

// A tracker as far as a seek asks: it keeps the streams it is told were taken away and added, and
// refuses when told to.
std::vector<std::string> tracker_events;
struct StreamRecorder {
  GstElement parent;
};
struct StreamRecorderClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(StreamRecorder, stream_recorder, GST_TYPE_ELEMENT)
gboolean stream_recorder_send_event(GstElement* element, GstEvent* event) {
  guint stream = G_MAXUINT;
  if (static_cast<int>(GST_EVENT_TYPE(event)) == GST_NVEVENT_PAD_DELETED) {
    gst_nvevent_parse_pad_deleted(event, &stream);
    tracker_events.push_back("deleted " + std::to_string(stream));
  } else if (static_cast<int>(GST_EVENT_TYPE(event)) == GST_NVEVENT_PAD_ADDED) {
    gst_nvevent_parse_pad_added(event, &stream);
    tracker_events.push_back("added " + std::to_string(stream));
  } else {
    tracker_events.emplace_back(GST_EVENT_TYPE_NAME(event));
  }
  gst_event_unref(event);
  return g_object_get_data(G_OBJECT(element), "refuses") == nullptr;
}
void stream_recorder_class_init(StreamRecorderClass* type) {
  GST_ELEMENT_CLASS(type)->send_event = stream_recorder_send_event;
}
void stream_recorder_init(StreamRecorder*) {}

// An element that cannot be paused while told so, and one whose pause does not return while told so.
bool refuses_pause = false;
bool hangs_at_pause = false;
struct NeverPauses {
  GstElement parent;
};
struct NeverPausesClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(NeverPauses, never_pauses, GST_TYPE_ELEMENT)
GstStateChangeReturn never_pauses_change_state(GstElement* element, GstStateChange transition) {
  if (refuses_pause && transition == GST_STATE_CHANGE_PLAYING_TO_PAUSED)
    return GST_STATE_CHANGE_FAILURE;
  while (hangs_at_pause && transition == GST_STATE_CHANGE_PLAYING_TO_PAUSED)
    pause();
  return GST_ELEMENT_CLASS(never_pauses_parent_class)->change_state(element, transition);
}
void never_pauses_class_init(NeverPausesClass* type) {
  GST_ELEMENT_CLASS(type)->change_state = never_pauses_change_state;
}
void never_pauses_init(NeverPauses*) {}

// The test's own directory: its game, its settings, and what a function writes where it stands.
std::filesystem::path root;

} // namespace

// This program's side of the seek.
namespace hm::sources {

gboolean SeekBegin(NvDsSrcParentBin* sources, SeekSkipsPad skip, gpointer data, SeekRecord* record) {
  const gboolean begun = Step("SeekBegin", sources);
  seen.begun = Clock::now();
  seen.record = record;
  seen.skip_data = data;
  // What the application answers for a pad that no browser's session owns.
  seen.skipped = skip ? skip(seen.held, data) : TRUE;
  record->links.push_back({"src", GST_PAD(gst_object_ref(seen.held)), -1});
  return begun;
}

void SeekFlush(NvDsSrcParentBin* sources, const SeekRecord& record) {
  Step("SeekFlush", sources);
  Same(record);
  seen.flushed = Clock::now();
  seen.at_flush = State(seen.pipeline);
}

gboolean SeekStop(NvDsSrcParentBin* sources) {
  const gboolean stopped = Step("SeekStop", sources);
  while (side.hangs == "SeekStop")
    pause();
  seen.at_stop = State(seen.pipeline);
  return stopped;
}

void SeekUnlink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  Step("SeekUnlink", sources);
  Same(record);
}

gboolean SeekRemove(NvDsSrcParentBin* sources, GstElement* pipeline) {
  const gboolean removed = Step("SeekRemove", sources);
  seen.removed_from_pipeline = pipeline == seen.pipeline;
  // What a retiring source can still post: the application's bus is to forget it before new sources come.
  GstBus* bus = gst_element_get_bus(seen.pipeline);
  gst_bus_post(bus, gst_message_new_eos(GST_OBJECT(seen.pipeline)));
  gst_object_unref(bus);
  return removed;
}

gboolean SeekCreate(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs) {
  const gboolean created = Step("SeekCreate", sources);
  seen.created_in_pipeline = pipeline == seen.pipeline;
  seen.count = count;
  seen.configs = configs;
  GstBus* bus = gst_element_get_bus(seen.pipeline);
  seen.bus_empty_at_create = !gst_bus_have_pending(bus);
  gst_object_unref(bus);
  seen.offset_at_create = playback_offset ? playback_offset->load() : 0;
  return created;
}

gboolean SeekConfigure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux) {
  const gboolean configured = Step("SeekConfigure", sources);
  seen.mux = mux;
  seen.configured = Clock::now();
  return configured;
}

gboolean SeekLink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  seen.linked = Clock::now();
  const gboolean linked = Step("SeekLink", sources);
  Same(record);
  return linked;
}

gboolean SeekStart(NvDsSrcParentBin* sources) {
  const gboolean started = Step("SeekStart", sources);
  seen.start_time_at_start = GST_ELEMENT_START_TIME(seen.pipeline);
  return started;
}

// The questions of the same seam that the seek's functions ask. Each answers what the case set, not
// what the bin holds.
gboolean ExactPair(const NvDsSrcParentBin* sources) {
  Step("ExactPair", sources);
  return side.exact_pair;
}

gboolean HasPlaylist(const NvDsSrcParentBin* sources) {
  Step("HasPlaylist", sources);
  return side.has_playlist;
}

gboolean InitialOffsetsConfigured(const NvDsSrcParentBin* sources) {
  Step("InitialOffsetsConfigured", sources);
  return side.offsets_configured;
}

guint Count(const NvDsSrcParentBin* sources) {
  Step("Count", sources);
  return side.count;
}

// The rest of the seam, which the functions here reach through the configurator: nothing to say.
gboolean AllPlaylists(const NvDsSrcParentBin*) {
  return FALSE;
}
gboolean Live(const NvDsSrcParentBin*) {
  return FALSE;
}
GstElement* Element(const NvDsSrcParentBin* sources) {
  return sources->bin;
}
GstElement* Mux(const NvDsSrcParentBin* sources) {
  return sources->streammux;
}
gboolean MuxIsLossless(const NvDsSrcParentBin*) {
  return FALSE;
}
void ForgetMux(NvDsSrcParentBin*) {}
std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin*) {
  return std::nullopt;
}
std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin*) {
  return {};
}
gboolean InitialSeekPending(NvDsSrcParentBin*) {
  return FALSE;
}

} // namespace hm::sources

// This program's side of the sinks' admission.
gboolean sink_type_admits_seek(NvDsSinkType type, gboolean private_browser) {
  ++asked;
  sink_questions.push_back(hm::to_string(type) + (private_browser ? " browser" : ""));
  return type == (private_browser ? side.admitted_browser : side.admitted);
}

struct PipelineSeekStepsTestAccess {
  // One seek's surroundings: the application, its instance with a loaded configuration, an empty
  // pipeline that plays, and the pad the test's first step records.
  struct Scene {
    PipelineApplication run;
    std::shared_ptr<HmApp> app = std::make_shared<HmApp>("seek-callers", "", 0);
    GstPad* held = GST_PAD(gst_object_ref_sink(gst_pad_new("fed", GST_PAD_SINK)));
    int held_references = 0;

    explicit Scene(GType pipeline = GST_TYPE_PIPELINE) {
      const auto loaded = app->load_config();
      Check(loaded.ok(), "Cannot load a configuration: " + loaded.ToString());
      app->pipeline.pipeline = Made(pipeline);
      run.stage_app_contexts_[0] = {app};
      app->config.num_source_sub_bins = 1;
      app->config.multi_source_config[0].enable = TRUE;
      app->config.multi_source_config[0].type = NV_DS_SOURCE_URI_MULTIPLE;
      app->config.num_sink_sub_bins = 1;
      app->config.sink_bin_sub_bin_config[0].enable = TRUE;
      app->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_FAKE;
      app->config.primary_gie_config.enable = FALSE;
      app->config.dsplaytracker_config.enable = FALSE;
      app->config.dsplaytracker_config.private_properties.clear();
      for (auto& audio : app->config.hmaudio_config)
        audio.enable = FALSE;
      run.enabled_sink_types_ = {{NV_DS_SINK_FAKE}};
      Check(
          gst_element_set_state(app->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "An empty pipeline does not play");
      held_references = GST_OBJECT_REFCOUNT_VALUE(held);
      side = Side{};
      trace.clear();
      sink_questions.clear();
      tracker_events.clear();
      output.clear();
      complaints.clear();
      seen = Seen{};
      seen.about = &app->pipeline.multi_src_bin;
      seen.held = held;
      seen.pipeline = app->pipeline.pipeline;
      playback_offset = &run.runtime_playback_offset_ns_;
    }
    ~Scene() {
      playback_offset = nullptr;
      gst_element_set_state(app->pipeline.pipeline, GST_STATE_NULL);
      gst_object_unref(app->pipeline.pipeline);
      app->pipeline.pipeline = nullptr;
      gst_object_unref(held);
    }
    gboolean Seek(uint64_t target_ns = 4 * GST_SECOND) {
      return run.seek_runtime_sources(app.get(), target_ns);
    }
    // The record is the application's: whatever it held is released when the seek returns.
    void CheckReleased(const std::string& where) {
      Check(GST_OBJECT_REFCOUNT_VALUE(held) == held_references, where + ": the record was not released");
      Check(seen.about_another == 0, where + ": a step was called about another bin");
      Check(seen.another_record == 0, where + ": a step was given another record than the first step filled");
    }
  };

  // The steps and the application's records, without the configurator's own questions.
  static std::vector<std::string> Steps() {
    std::vector<std::string> steps;
    for (const std::string& entry : trace) {
      if (entry != "ExactPair" && entry != "HasPlaylist" && entry != "InitialOffsetsConfigured")
        steps.push_back(entry);
    }
    return steps;
  }

  static const std::vector<std::string>& Whole() {
    static const std::vector<std::string> whole = {
        "SeekBegin",
        "HSTREAM_SEEK_PHASE phase=sources-stop",
        "SeekFlush",
        "SeekStop",
        "SeekUnlink",
        "SeekRemove",
        "HSTREAM_SEEK_PHASE phase=sources-create",
        "SeekCreate",
        "SeekConfigure",
        "SeekLink",
        "SeekStart",
        "HSTREAM_SEEK_PHASE phase=sources-ready",
    };
    return whole;
  }

  static std::vector<std::string> UpTo(const std::string& last) {
    std::vector<std::string> steps;
    for (const std::string& entry : Whole()) {
      steps.push_back(entry);
      if (entry == last)
        break;
    }
    return steps;
  }

  static void CheckSteps(const std::vector<std::string>& expected, const std::string& where) {
    Check(Steps() == expected, where + " went: " + Joined(Steps()) + "; expected: " + Joined(expected));
  }

  // seek_runtime_sources: the nine steps in their order, with the application's own work between.
  static void Order() {
    Scene scene;
    NvDsSrcParentBin& sources = scene.app->pipeline.multi_src_bin;
    // What the bin holds is not what the seek goes by.
    sources.num_bins = 7;
    gst_element_set_start_time(scene.app->pipeline.pipeline, 5 * GST_SECOND);
    scene.run.runtime_playback_offset_ns_.store(1);
    Check(scene.Seek(4 * GST_SECOND), "A seek whose steps all succeed failed: " + complaints);
    CheckSteps(Whole(), "A seek");
    scene.CheckReleased("A seek");
    Check(
        seen.skip_data == &scene.run && !seen.skipped, "The first step was not given the application's test of a pad");
    Check(seen.at_flush == GST_STATE_PLAYING, "The pipeline was paused before what the sources feed was flushed");
    Check(seen.at_stop == GST_STATE_PAUSED, "The sources were stopped under a pipeline that was not paused");
    Check(seen.removed_from_pipeline && seen.created_in_pipeline, "A step was not given the application's pipeline");
    Check(seen.bus_empty_at_create, "The bus still held what the old sources posted when the new ones were made");
    Check(seen.offset_at_create == 4 * GST_SECOND, "The playback offset was not the target when the sources were made");
    Check(
        seen.count == 1 && seen.configs == scene.app->config.multi_source_config,
        "The sources were not made from the launch's configurations");
    Check(seen.mux == &scene.app->config.streammux_config, "The sources were not given the launch's mux settings");
    Check(seen.start_time_at_start == 0, "The pipeline's start time was not zero when the new sources started");
    Check(tracker_events.empty(), "A tracker that is not there was told of streams");
    // The scoreboard's clock and the start are positioned once every link is restored and before the
    // new sources start: the configurator asks the seam there.
    std::vector<std::string> between;
    bool inside = false;
    for (const std::string& entry : trace) {
      if (entry == "SeekStart")
        inside = false;
      if (inside)
        between.push_back(entry);
      if (entry == "SeekLink")
        inside = true;
    }
    Check(
        !between.empty() && between.front() == "ExactPair",
        "The start was not positioned between the last link and the sources' start: " + Joined(between));
  }

  // The tracker is told that each stream went and came back, as many as the seam counts.
  static void Tracker() {
    for (const bool refuses : {false, true}) {
      Scene scene;
      scene.app->pipeline.multi_src_bin.num_bins = 5;
      GstElement* tracker = Made(stream_recorder_get_type());
      if (refuses)
        g_object_set_data(G_OBJECT(tracker), "refuses", tracker);
      scene.app->pipeline.common_elements.tracker_bin.tracker = tracker;
      side.count = 2;
      const gboolean sought = scene.Seek();
      scene.app->pipeline.common_elements.tracker_bin.tracker = nullptr;
      gst_object_unref(tracker);
      if (refuses) {
        Check(!sought, "A seek whose tracker refused a stream succeeded");
        Check(tracker_events == std::vector<std::string>{"deleted 0"}, "A refusing tracker was told more");
        Check(
            Steps() ==
                std::vector<std::string>(
                    {"SeekBegin",
                     "HSTREAM_SEEK_PHASE phase=sources-stop",
                     "SeekFlush",
                     "SeekStop",
                     "SeekUnlink",
                     "SeekRemove",
                     "HSTREAM_SEEK_PHASE phase=sources-create",
                     "SeekCreate",
                     "SeekConfigure",
                     "SeekLink",
                     "Count"}),
            "A seek whose tracker refused went: " + Joined(Steps()));
      } else {
        Check(sought, "A seek with a tracker failed: " + complaints);
        Check(
            tracker_events == (std::vector<std::string>{"deleted 0", "added 0", "deleted 1", "added 1"}),
            "The tracker was told: " + Joined(tracker_events));
        const auto steps = Steps();
        const auto link = std::find(steps.begin(), steps.end(), "SeekLink");
        const auto count = std::find(steps.begin(), steps.end(), "Count");
        const auto start = std::find(steps.begin(), steps.end(), "SeekStart");
        Check(link < count && count < start, "The streams were not counted between the last link and the start");
      }
      scene.CheckReleased("A seek with a tracker");
    }
  }

  // A step that fails ends the seek there, and the record is released all the same.
  static void Failures() {
    const std::pair<const char*, const char*> cases[] = {
        {"SeekBegin", "SeekBegin"},
        {"SeekStop", "SeekStop"},
        {"SeekRemove", "SeekRemove"},
        {"SeekCreate", "SeekCreate"},
        {"SeekConfigure", "SeekConfigure"},
        {"SeekLink", "SeekLink"},
        {"SeekStart", "SeekStart"},
    };
    for (const auto& [fails, last] : cases) {
      Scene scene;
      side.fails = fails;
      Check(!scene.Seek(), std::string("A seek whose step failed succeeded: ") + fails);
      CheckSteps(UpTo(last), std::string("A seek that fails at ") + fails);
      scene.CheckReleased(std::string("A seek that fails at ") + fails);
      // The playback offset becomes the target once the old sources are gone, and not before.
      const std::string step = fails;
      const bool gone = step != "SeekBegin" && step != "SeekStop" && step != "SeekRemove";
      Check(
          scene.run.runtime_playback_offset_ns_.load() == (gone ? 4 * GST_SECOND : 0),
          "The playback offset after a seek that fails at " + step);
    }
    // The two steps that cannot fail are not asked whether they did.
    for (const char* step : {"SeekFlush", "SeekUnlink"}) {
      Scene scene;
      side.fails = step;
      Check(scene.Seek(), std::string("A step that returns nothing failed the seek: ") + step);
      CheckSteps(Whole(), "A seek");
    }
  }

  // stop_sources_for_seek: the application's pipeline is paused first, and sources under a pipeline
  // that will not pause are left as they are.
  static void Stop() {
    {
      Scene scene;
      Check(stop_sources_for_seek(scene.app.get()), "Sources that stopped under a paused pipeline failed the stop");
      Check(trace == std::vector<std::string>{"SeekStop"}, "The stop went: " + Joined(trace));
      Check(seen.at_stop == GST_STATE_PAUSED, "The sources were stopped under a pipeline that was not paused");
    }
    {
      Scene scene;
      side.fails = "SeekStop";
      Check(!stop_sources_for_seek(scene.app.get()), "Sources that did not stop were reported stopped");
      Check(trace == std::vector<std::string>{"SeekStop"}, "The failed stop went: " + Joined(trace));
    }
    {
      Scene scene;
      GstElement* stuck = GST_ELEMENT(g_object_new(never_pauses_get_type(), nullptr));
      gst_element_set_state(scene.app->pipeline.pipeline, GST_STATE_NULL);
      gst_bin_add(GST_BIN(scene.app->pipeline.pipeline), stuck);
      Check(
          gst_element_set_state(scene.app->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "The stand-in's pipeline does not play");
      refuses_pause = true;
      const gboolean stopped = stop_sources_for_seek(scene.app.get());
      refuses_pause = false;
      Check(!stopped, "Sources under a pipeline that did not pause were reported stopped");
      Check(trace.empty(), "The sources were stopped though the pipeline did not pause: " + Joined(trace));
    }
  }

  // stop_sources_for_seek under the teardown watchdog: a pause of the pipeline that does not return, and
  // a stop of the sources that does not return, each end the process with the watchdog's status within its
  // budget, here a second. Each is tried in a child process, which makes its own scene and never returns
  // into the cases; the parent only waits for it.
  static void Watchdog() {
    for (const bool at_pause : {true, false}) {
      const char* what = at_pause ? "A pause of the pipeline" : "A stop of the sources";
      const pid_t child = fork();
      Check(child >= 0, "Cannot start a process for the watchdog's case");
      if (child == 0) {
        int status = 3;
        try {
          if (g_setenv("HM_SHUTDOWN_WATCHDOG_SECONDS", "1", TRUE)) {
            Scene scene;
            if (at_pause) {
              GstElement* stuck = GST_ELEMENT(g_object_new(never_pauses_get_type(), nullptr));
              gst_element_set_state(scene.app->pipeline.pipeline, GST_STATE_NULL);
              gst_bin_add(GST_BIN(scene.app->pipeline.pipeline), stuck);
              if (gst_element_set_state(scene.app->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS) {
                hangs_at_pause = true;
                stop_sources_for_seek(scene.app.get());
                status = 0;
              }
            } else {
              side.hangs = "SeekStop";
              stop_sources_for_seek(scene.app.get());
              status = 0;
            }
          }
        } catch (...) {
        }
        // The stop came back, or the scene could not be made: nothing ended the process.
        _exit(status);
      }
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      int status = 0;
      bool ended = false;
      while (!ended && Clock::now() < deadline) {
        ended = waitpid(child, &status, WNOHANG) == child;
        if (!ended)
          g_usleep(10 * 1000);
      }
      if (!ended) {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
      }
      // 70 is the watchdog's own exit status (ShutdownWatchdog.cpp).
      Check(
          ended && WIFEXITED(status) && WEXITSTATUS(status) == 70,
          std::string(what) + " that does not return was not ended by the teardown watchdog: " +
              (ended ? "the process ended with wait status " + std::to_string(status) : "it ran for ten seconds"));
    }
  }

  // The application's own test hooks stand where they stood among the steps.
  static void Hooks() {
    {
      Scene scene;
      scene.run.runtime_playback_offset_ns_.store(1);
      g_setenv("HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY", "1", TRUE);
      const gboolean sought = scene.Seek();
      g_unsetenv("HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY");
      Check(!sought, "A seek with a failure injected after the sources were removed succeeded");
      auto expected = UpTo("SeekRemove");
      expected.emplace_back("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=after-destroy");
      CheckSteps(expected, "A seek that is failed after the removal");
      Check(scene.run.runtime_playback_offset_ns_.load() == 1, "The playback offset moved before the injected failure");
      scene.CheckReleased("A seek that is failed after the removal");
    }
    {
      Scene scene;
      g_setenv("HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE", "1", TRUE);
      const gboolean sought = scene.Seek();
      g_unsetenv("HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE");
      Check(!sought, "A seek with a failure injected while the sources are made succeeded");
      auto expected = UpTo("SeekCreate");
      expected.emplace_back("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=during-create");
      CheckSteps(expected, "A seek that is failed during creation");
      scene.CheckReleased("A seek that is failed during creation");
    }
    {
      Scene scene;
      g_setenv("HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS", "150", TRUE);
      g_setenv("HM_TEST_RUNTIME_SEEK_POST_CREATE_DELAY_MS", "250", TRUE);
      const gboolean sought = scene.Seek();
      g_unsetenv("HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS");
      g_unsetenv("HM_TEST_RUNTIME_SEEK_POST_CREATE_DELAY_MS");
      Check(sought, "A delayed seek failed: " + complaints);
      CheckSteps(Whole(), "A delayed seek");
      Check(
          seen.flushed - seen.begun >= std::chrono::milliseconds(150),
          "The delay before the stop does not stand between the first step and the flush");
      Check(
          seen.linked - seen.configured >= std::chrono::milliseconds(250),
          "The delay after creation does not stand between the configuration and the links");
    }
  }

  // seek_runtime_impl: where a relative seek takes its position from, and whether sound of its own
  // stands in the way, are the seam's answers.
  static void Admission() {
    const auto relative = [](Scene& scene) {
      scene.run.time_limit_ns_ = 60 * GST_SECOND;
      {
        std::lock_guard<std::mutex> lock(scene.run.playback_timing_mu_);
        auto& completed = scene.run.observed_playback_by_instance_[scene.app->index];
        completed.observe_pts(0);
        completed.observe_pts(2 * GST_SECOND);
      }
      g_setenv("HM_TEST_RUNTIME_SEEK_WORKER_UNAVAILABLE", "1", TRUE);
      const bool begun = scene.run.seek_runtime_relative(GST_SECOND, 11);
      g_unsetenv("HM_TEST_RUNTIME_SEEK_WORKER_UNAVAILABLE");
      return begun;
    };
    {
      // A playlist by the seam: the position its outputs completed, which is there.
      Scene scene;
      side.has_playlist = TRUE;
      side.exact_pair = TRUE;
      Check(!relative(scene), "A seek whose worker cannot start began");
      Check(
          Has("HSTREAM_SEEK status=failed generation=11 reason=pipeline-recreate-worker-unavailable"),
          "A relative seek of a playlist did not take the position its outputs completed: " + output);
    }
    {
      // No playlist by the seam, whatever the bin holds: the pipeline is asked, and an empty one has no position.
      Scene scene;
      scene.app->pipeline.multi_src_bin.has_uri_playlist = TRUE;
      side.exact_pair = TRUE;
      Check(!relative(scene), "A relative seek without a position began");
      Check(
          Has("HSTREAM_SEEK status=failed generation=11 reason=position-unavailable"),
          "A relative seek of sources that are no playlist did not ask its pipeline: " + output);
    }
    {
      // No pair by the seam, whatever the bin holds: sound that is read from a file of its own cannot follow.
      Scene scene;
      scene.app->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
      scene.app->config.hmaudio_config[0].enable = TRUE;
      scene.app->config.hmaudio_config[0].src = SRC_FILE;
      side.has_playlist = TRUE;
      Check(!relative(scene), "A seek with sound of its own began");
      Check(
          Has("HSTREAM_SEEK status=rejected generation=11 reason=standalone-audio-seek-unsupported"),
          "Sources that are no pair were not asked about their sound: " + output);
    }
    {
      // A pair by the seam: the same sound is not asked about.
      Scene scene;
      scene.app->config.hmaudio_config[0].enable = TRUE;
      scene.app->config.hmaudio_config[0].src = SRC_FILE;
      side.has_playlist = TRUE;
      side.exact_pair = TRUE;
      Check(!relative(scene), "A seek whose worker cannot start began");
      Check(
          Has("HSTREAM_SEEK status=failed generation=11 reason=pipeline-recreate-worker-unavailable"),
          "A pair was asked about sound of its own: " + output);
    }
  }

  // try_complete_runtime_seek: the position a completed seek reports.
  static void Completion() {
    const auto completed = [](Scene& scene, uint64_t target_ns) {
      scene.run.runtime_seek_pending_.emplace();
      auto& pending = *scene.run.runtime_seek_pending_;
      pending.app_ctx = scene.app.get();
      pending.pipeline = GST_ELEMENT(gst_object_ref(scene.app->pipeline.pipeline));
      pending.generation = 12;
      pending.target_ns = target_ns;
      pending.first_frame_pts_ns = 5 * GST_SECOND;
      pending.phase = PipelineApplication::RuntimeSeekPhase::kWaitingForFrame;
      return scene.run.try_complete_runtime_seek();
    };
    const auto reported = [](uint64_t position_ns) {
      return Has("HSTREAM_SEEK status=ok generation=12 position_ns=" + std::to_string(position_ns) + "\n");
    };
    {
      // Offsets by the seam: the first picture's time counts from the target.
      Scene scene;
      side.offsets_configured = TRUE;
      Check(completed(scene, 2 * GST_SECOND), "A seek with its first picture was not completed");
      Check(reported(7 * GST_SECOND), "Positioned sources did not report the target and the picture's time: " + output);
    }
    {
      // No offsets by the seam, whatever the bin holds; a playlist by the seam, sought to its start: zero.
      Scene scene;
      scene.app->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured = TRUE;
      side.has_playlist = TRUE;
      Check(completed(scene, 0), "A seek to the start was not completed");
      Check(reported(0), "A playlist sought to its start did not report zero: " + output);
    }
    {
      // A playlist by the seam, sought past its start: the picture's own time, as for plain sources.
      Scene scene;
      side.has_playlist = TRUE;
      Check(completed(scene, 2 * GST_SECOND), "A playlist's seek past its start was not completed");
      Check(reported(5 * GST_SECOND), "A playlist sought past its start did not report the picture's time: " + output);
    }
    {
      // Neither by the seam, whatever the bin holds: the picture's own time.
      Scene scene;
      scene.app->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured = TRUE;
      scene.app->pipeline.multi_src_bin.has_uri_playlist = TRUE;
      Check(completed(scene, 0), "A seek of plain sources was not completed");
      Check(reported(5 * GST_SECOND), "Plain sources did not report the picture's time: " + output);
    }
  }

  // runtime_seek_is_local_render_only: which sinks a seek may run under is the sinks' answer, asked of
  // each sink the launch requested and of each the configuration enables.
  static void Sinks() {
    Scene scene;
    side.admitted = NV_DS_SINK_FAKE;
    Check(scene.run.runtime_seek_is_local_render_only(), "A sink the sinks' side admits refused a seek");
    Check(
        sink_questions == (std::vector<std::string>{hm::to_string(NV_DS_SINK_FAKE), hm::to_string(NV_DS_SINK_FAKE)}),
        "The sinks' side was asked: " + Joined(sink_questions));
    sink_questions.clear();
    side.admitted = NV_DS_SINK_UDPSINK;
    Check(!scene.run.runtime_seek_is_local_render_only(), "A sink the sinks' side refuses admitted a seek");
    Check(sink_questions.size() == 1, "A refused request was asked about again: " + Joined(sink_questions));
    // The requested sinks pass and an enabled sink of the configuration does not.
    sink_questions.clear();
    side.admitted = NV_DS_SINK_FAKE;
    scene.app->config.num_sink_sub_bins = 2;
    scene.app->config.sink_bin_sub_bin_config[1].enable = TRUE;
    scene.app->config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_ENCODE_FILE;
    Check(!scene.run.runtime_seek_is_local_render_only(), "An enabled sink the sinks' side refuses admitted a seek");
    Check(
        sink_questions ==
            (std::vector<std::string>{
                hm::to_string(NV_DS_SINK_FAKE), hm::to_string(NV_DS_SINK_FAKE), hm::to_string(NV_DS_SINK_ENCODE_FILE)}),
        "The sinks' side was asked: " + Joined(sink_questions));
    // A sink that is not enabled is not asked about.
    sink_questions.clear();
    scene.app->config.sink_bin_sub_bin_config[1].enable = FALSE;
    Check(scene.run.runtime_seek_is_local_render_only(), "A sink that is not enabled refused a seek");
    Check(sink_questions.size() == 2, "A sink that is not enabled was asked about: " + Joined(sink_questions));
  }

  // playback_horizon_ns and seek_runtime_impl: the lengths of a recording's chapters come from what the
  // process remembers of them (ChapterLengths.h). The answers are the reader's, and a chapter is opened once
  // for as long as its file is the one that was read, however often its length is asked for.
  static void Chapters() {
    namespace fs = std::filesystem;
    fs::create_directories(root / "chapters");
    // A recording of a few frames: so many, at so many a second.
    const auto record = [](const char* name, double fps, int frames) {
      const std::string path = (root / "chapters" / name).string();
      cv::VideoWriter writer(
          path, cv::CAP_OPENCV_MJPEG, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), fps, cv::Size(64, 48));
      Check(writer.isOpened(), "Cannot write a recording");
      for (int frame = 0; frame < frames; ++frame)
        writer.write(cv::Mat(48, 64, CV_8UC3, cv::Scalar::all(frame)));
      return path;
    };
    const auto header = [](const std::string& path) {
      const hm::Videoinfo info = hm::getVideoInfo(path);
      Check(info.fps > 0.0 && info.frame_count > 0, "The reader gives no length of " + path);
      return info;
    };
    // A chapter's length as the application reckons it from the header.
    const auto length_ns = [&](const std::string& path) {
      const hm::Videoinfo info = header(path);
      return static_cast<uint64_t>(static_cast<double>(info.frame_count) / info.fps * static_cast<double>(GST_SECOND));
    };
    const auto uri = [](const std::string& path) {
      gchar* made = g_filename_to_uri(path.c_str(), nullptr, nullptr);
      const std::string text = made ? made : "";
      g_free(made);
      return text;
    };
    const auto opened = [] { return hm::application::RecordedChapterReads(); };
    // A source's chapters for the length of a case: the list, or the one URI, as the configuration holds them.
    struct Recorded {
      NvDsSourceConfig& source;
      gchar* const list;
      gchar* const one;
      Recorded(NvDsSourceConfig& config, const std::string& chapters, const std::string& chapter)
          : source(config), list(config.uri_list), one(config.uri) {
        source.enable = TRUE;
        source.uri_list = chapters.empty() ? nullptr : g_strdup(chapters.c_str());
        source.uri = chapter.empty() ? nullptr : g_strdup(chapter.c_str());
      }
      ~Recorded() {
        g_free(source.uri_list);
        g_free(source.uri);
        source.uri_list = list;
        source.uri = one;
      }
    };

    const std::string first = record("first.avi", 25.0, 100), second = record("second.avi", 25.0, 50);
    const uint64_t first_ns = length_ns(first), second_ns = length_ns(second);
    Check(first_ns > second_ns && second_ns > 0, "The two recordings are not of two lengths");
    {
      // The horizon of two cameras that are no pair is the longer one's. The first camera has two chapters;
      // the second is the first chapter again, under its one URI.
      Scene scene;
      scene.run.time_limit_ns_ = 0;
      auto& config = scene.app->config;
      config.hmsticher_config.enable = FALSE;
      config.num_source_sub_bins = 2;
      config.multi_source_config[1].type = NV_DS_SOURCE_URI;
      Recorded left(config.multi_source_config[0], uri(first) + ";" + uri(second), "");
      Recorded right(config.multi_source_config[1], "", uri(first));
      const size_t before = opened();
      Check(
          scene.run.playback_horizon_ns(scene.app.get()) == first_ns + second_ns,
          "The horizon is not the length of the longer camera's chapters");
      Check(
          opened() == before + 2,
          "Three asks for two chapters opened " + std::to_string(opened() - before) + " chapters, not each once");
      Check(
          scene.run.playback_horizon_ns(scene.app.get()) == first_ns + second_ns && opened() == before + 2,
          "A horizon asked for again is another, or opened a chapter");
      // The second chapter is recorded again, longer: it is read again, and the first is not.
      record("second.avi", 25.0, 75);
      const uint64_t longer_ns = length_ns(second);
      Check(longer_ns > second_ns, "The longer recording is not longer");
      Check(
          scene.run.playback_horizon_ns(scene.app.get()) == first_ns + longer_ns && opened() == before + 3,
          "A chapter that was recorded again was not read again, alone");
      // A camera whose one chapter is not there has no length, at every ask, and the horizon is the other's.
      Recorded missing(config.multi_source_config[1], "", uri((root / "chapters" / "missing.avi").string()));
      Check(
          scene.run.playback_horizon_ns(scene.app.get()) == first_ns + longer_ns &&
              scene.run.playback_horizon_ns(scene.app.get()) == first_ns + longer_ns && opened() == before + 5,
          "A chapter that is not there was not asked for at each horizon");
    }
    {
      // A seek leaves two frames before the end where a frame is longer than half a second, and asks every
      // chapter for its frame's length where the camera's rate is not configured. The recording's first
      // chapter is not there, so the recording has no length and the horizon is the limit; the seek, sent past
      // the end, lands two of the second chapter's frames before it. Where it lands is read from the playback
      // start at which its position no longer fits.
      const std::string slow = record("slow.avi", 1.0, 3);
      const hm::Videoinfo slow_header = header(slow);
      const uint64_t frame_ns = static_cast<uint64_t>(static_cast<double>(GST_SECOND) / slow_header.fps);
      Check(frame_ns > GST_SECOND / 2, "The slow recording's frames are not longer than half a second");
      const uint64_t limit_ns = 60 * GST_SECOND, landed_ns = limit_ns - 2 * frame_ns;
      const std::string chapters = uri((root / "chapters" / "missing.avi").string()) + ";" + uri(slow);
      const auto seek = [&](uint64_t start_ns, uint64_t generation) {
        Scene scene;
        scene.run.time_limit_ns_ = limit_ns;
        scene.run.start_time_ns_ = start_ns;
        auto& source = scene.app->config.multi_source_config[0];
        source.camera_fps_n = 0;
        source.camera_fps_d = 0;
        Recorded recorded(source, chapters, "");
        g_setenv("HM_TEST_RUNTIME_SEEK_WORKER_UNAVAILABLE", "1", TRUE);
        const bool begun = scene.run.seek_runtime(100 * GST_SECOND, generation);
        g_unsetenv("HM_TEST_RUNTIME_SEEK_WORKER_UNAVAILABLE");
        return begun;
      };
      const size_t before = opened();
      Check(!seek(static_cast<uint64_t>(G_MAXINT64) - landed_ns, 21), "A seek whose worker cannot start began");
      Check(
          Has("HSTREAM_SEEK status=failed generation=21 reason=pipeline-recreate-worker-unavailable"),
          "A seek past the end did not land two of the chapter's frames before it: " + output);
      // The horizon asks the chapter that is not there; the frame's length asks it again, and the slow one.
      Check(
          opened() == before + 3,
          "A seek's admission opened " + std::to_string(opened() - before) + " chapters, not three");
      Check(!seek(static_cast<uint64_t>(G_MAXINT64) - landed_ns + 1, 22), "A seek that does not fit began");
      Check(
          Has("HSTREAM_SEEK status=failed generation=22 reason=position-overflow"),
          "A seek past the end landed before two of the chapter's frames from it: " + output);
      // The slow chapter is remembered; the one that is not there is asked for twice more.
      Check(
          opened() == before + 5,
          "A second seek's admission opened " + std::to_string(opened() - before - 3) + " chapters, not two");
    }
  }
};

int main() {
  namespace fs = std::filesystem;
  gst_init(nullptr, nullptr);
  g_set_print_handler(Capture);
  g_set_printerr_handler(Complain);
  // The game, the account's settings and the working output are the test's own.
  const char* given = std::getenv("TEST_TMPDIR");
  root = (given ? fs::path(given) : fs::temp_directory_path()) / ("seek-callers-" + std::to_string(getpid()));
  fs::create_directories(root / "games" / "seek-callers");
  fs::create_directories(root / "home");
  if (!g_setenv("HM_GAME_DIR", (root / "games").c_str(), TRUE) ||
      !g_setenv("HM_OUTPUT_WORK_DIR", (root / "work").c_str(), TRUE) ||
      !g_setenv("HOME", (root / "home").c_str(), TRUE) ||
      !g_setenv("XDG_CONFIG_HOME", (root / "home" / "config").c_str(), TRUE) ||
      !g_setenv("XDG_STATE_HOME", (root / "home" / "state").c_str(), TRUE) ||
      !g_setenv("XDG_CACHE_HOME", (root / "home" / "cache").c_str(), TRUE) ||
      !g_setenv("TMPDIR", (root / "home").c_str(), TRUE) || !g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE)) {
    std::cerr << "FAILED: cannot set the environment\n";
    return 1;
  }
  int failures = 0;
  const auto run = [&](const char* name, void (*body)()) {
    try {
      body();
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAILED: " << name << ": " << error.what() << "\n";
    }
  };
  using Cases = PipelineSeekStepsTestAccess;
  // First, while this process has made no pipeline of its own: the case starts processes.
  run("the teardown watchdog", Cases::Watchdog);
  run("the order of the steps", Cases::Order);
  run("the tracker's streams", Cases::Tracker);
  run("a step that fails", Cases::Failures);
  run("the stop", Cases::Stop);
  run("the application's hooks", Cases::Hooks);
  run("a relative seek and its sound", Cases::Admission);
  run("a completed seek's position", Cases::Completion);
  run("the sinks a seek may run under", Cases::Sinks);
  run("the lengths of the chapters", Cases::Chapters);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  // The cases rest on this program's definitions being the ones the application's library calls.
  if (asked == 0) {
    std::cerr << "FAILED: the application did not ask this program's side of the seam\n";
    return 1;
  }
  if (failures != 0) {
    std::cerr << failures << " cases failed\n";
    return 1;
  }
  return 0;
}
