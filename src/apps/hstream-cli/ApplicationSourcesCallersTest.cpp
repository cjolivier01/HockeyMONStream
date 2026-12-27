// The application's files that ask the sources seam (ApplicationSources.h), with a side of the seam
// that this program defines.
//
// The application's test library holds PipelineApp.cpp, configurator.cpp and deepstream_app.cpp, and
// through it NVIDIA's side of the seam. The fifteen functions defined here are the program's own and
// are the ones called: each writes down that it was asked and answers what the case set, whatever the
// source bin's members hold. So a case can give the seam one answer and the bin the other, and what
// the application then does says which of the two it went by. NVIDIA's side cannot show that: it reads
// those members.
//
// Each case runs one of the functions that ask, with no pipeline that plays: the horizon, the progress
// record, the outputs' observer, the initial seeks, the bound of a timed run, the creation of the
// pipelines and the recreation of one in PipelineApp.cpp; the positioning before and after preroll in
// configurator.cpp; and create_pipeline() in deepstream_app.cpp, for sources that are the bin and its mux
// with no camera, with the two handlers of that pipeline's bus and destroy_pipeline().
// The pipelines are made of the installed SDK's elements and never started; the cameras are stand-ins.
#include <malloc.h>
#include <unistd.h>
#include "hstream/src/gst-plugins/testutils/GstPluginTestHarness.h"
#include "hstream/src/libs/common/Status.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// What this program's side of the seam answers, and what it was asked.
struct Side {
  gboolean exact_pair = FALSE;
  gboolean has_playlist = FALSE;
  gboolean all_playlists = FALSE;
  gboolean live = FALSE;
  gboolean lossless = FALSE;
  gboolean offsets_configured = FALSE;
  gboolean seek_pending = FALSE;
  guint count = 0;
  // Null: the bin's own element.
  GstElement* element = nullptr;
  GstElement* mux = nullptr;
  std::optional<hm::sources::FrameRate> rate;
  std::vector<hm::sources::RecordedCamera> cameras;
  // Whether the sources recover from an error they are handed.
  gboolean recovers = FALSE;
};
Side side;
std::vector<std::string> asked;
// Every question the program was ever asked.
int questions = 0;
// The bin every question of a case has to be about, and how many were about another.
const NvDsSrcParentBin* about = nullptr;
int about_another = 0;
// Whether the bin had an element when it was told to forget its mux.
bool forgotten_before_made = false;
// What standard error holds: the application reports an error there.
std::string errors;
void CaptureErrors(const gchar* text) {
  errors += text;
}
// Each error the sources were handed: the message's kind and who posted it, what the application parsed of
// it, its answer about restarts, and what it had reported by then.
struct Handed {
  GstMessageType kind;
  GstObject* from;
  std::string error;
  std::string debug;
  gboolean restart;
  std::string reported;
};
std::vector<Handed> handed;
// The context whose teardown the sources are told of, and what each telling found: whether that
// context's pipeline was gone, and whether the bin still held its element.
AppCtx* torn_down_context = nullptr;
struct TornDown {
  bool pipeline_gone;
  bool bin_stands;
};
std::vector<TornDown> torn_down;
// How often the application was told that its pipeline failed.
int fatal_errors = 0;

void Note(const char* question, const NvDsSrcParentBin* sources) {
  asked.emplace_back(question);
  ++questions;
  if (about && sources != about)
    ++about_another;
}

std::string output;
void Capture(const gchar* text) {
  output += text;
}

// The test's own directory: its games, its settings, and what a function writes where it stands.
std::filesystem::path root;

void Check(bool held, const std::string& what) {
  if (!held)
    throw std::runtime_error(what);
}

std::string Joined(const std::vector<std::string>& names) {
  std::string all;
  for (const std::string& name : names)
    all += (all.empty() ? "" : " ") + name;
  return all.empty() ? "nothing" : all;
}

void CheckAsked(const std::vector<std::string>& expected, const std::string& where) {
  Check(asked == expected, where + " asked " + Joined(asked) + ", where " + Joined(expected) + " is expected");
  Check(about_another == 0, where + " asked about a bin that is not its pipeline's");
}

// A new case: nothing answered, nothing asked.
void Start(const NvDsSrcParentBin* bin) {
  side = Side{};
  asked.clear();
  output.clear();
  about = bin;
  about_another = 0;
  forgotten_before_made = false;
  errors.clear();
  handed.clear();
  torn_down.clear();
  fatal_errors = 0;
}

// A pipeline that has a duration of seven seconds to give.
struct AnsweringPipeline {
  GstPipeline parent;
};
struct AnsweringPipelineClass {
  GstPipelineClass parent;
};
G_DEFINE_TYPE(AnsweringPipeline, answering_pipeline, GST_TYPE_PIPELINE)
gboolean answering_pipeline_query(GstElement* element, GstQuery* query) {
  if (GST_QUERY_TYPE(query) == GST_QUERY_DURATION) {
    gst_query_set_duration(query, GST_FORMAT_TIME, 7 * GST_SECOND);
    return TRUE;
  }
  return GST_ELEMENT_CLASS(answering_pipeline_parent_class)->query(element, query);
}
void answering_pipeline_class_init(AnsweringPipelineClass* type) {
  GST_ELEMENT_CLASS(type)->query = answering_pipeline_query;
}
void answering_pipeline_init(AnsweringPipeline*) {}

// A camera's element as far as a seek asks: it writes down where it was sent, and refuses when told to.
std::vector<std::pair<GstElement*, guint64>> seeks;
struct SeekRecorder {
  GstElement parent;
};
struct SeekRecorderClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(SeekRecorder, seek_recorder, GST_TYPE_ELEMENT)
gboolean seek_recorder_send_event(GstElement* element, GstEvent* event) {
  const bool seek = GST_EVENT_TYPE(event) == GST_EVENT_SEEK;
  gint64 start = -1;
  if (seek)
    gst_event_parse_seek(event, nullptr, nullptr, nullptr, nullptr, &start, nullptr, nullptr);
  gst_event_unref(event);
  if (!seek || g_object_get_data(G_OBJECT(element), "refuses"))
    return FALSE;
  seeks.emplace_back(element, static_cast<guint64>(start));
  return TRUE;
}
void seek_recorder_class_init(SeekRecorderClass* type) {
  GST_ELEMENT_CLASS(type)->send_event = seek_recorder_send_event;
}
void seek_recorder_init(SeekRecorder*) {}

// An element that never prerolls: it says, as a sink does, that its change to PAUSED is not complete, and
// never says that it is, so its pipeline does not reach PAUSED.
struct NeverPrerolls {
  GstElement parent;
};
struct NeverPrerollsClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(NeverPrerolls, never_prerolls, GST_TYPE_ELEMENT)
GstStateChangeReturn never_prerolls_change_state(GstElement* element, GstStateChange transition) {
  const GstStateChangeReturn result = GST_ELEMENT_CLASS(never_prerolls_parent_class)->change_state(element, transition);
  if (transition != GST_STATE_CHANGE_READY_TO_PAUSED || result != GST_STATE_CHANGE_SUCCESS)
    return result;
  gst_element_post_message(element, gst_message_new_async_start(GST_OBJECT_CAST(element)));
  return GST_STATE_CHANGE_ASYNC;
}
void never_prerolls_class_init(NeverPrerollsClass* type) {
  GST_ELEMENT_CLASS(type)->change_state = never_prerolls_change_state;
}
void never_prerolls_init(NeverPrerolls*) {}

GstElement* Made(GType type) {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(type, nullptr)));
}

GstElement* Made(const char* factory, const char* name = nullptr) {
  GstElement* element = gst_element_factory_make(factory, name);
  Check(element != nullptr, std::string("Cannot make a ") + factory);
  return GST_ELEMENT(gst_object_ref_sink(element));
}

bool Has(const std::string& text) {
  return output.find(text) != std::string::npos;
}

// The last timeline the cropper was given.
std::string Timeline(GstElement* cropper) {
  gchar* properties = nullptr;
  g_object_get(cropper, "plugin-private-config", &properties, nullptr);
  const std::string values(properties ? properties : "");
  g_free(properties);
  const std::string key = "scoreboard-camera-timeline=";
  const auto start = values.rfind(key);
  return start == std::string::npos ? "none" : values.substr(start + key.size());
}

void MeasuredNothing(gpointer, NvDsAppPerfStruct*) {}

} // namespace

// This program's side of the seam.
namespace hm::sources {

gboolean ExactPair(const NvDsSrcParentBin* sources) {
  Note("ExactPair", sources);
  return side.exact_pair;
}

gboolean HasPlaylist(const NvDsSrcParentBin* sources) {
  Note("HasPlaylist", sources);
  return side.has_playlist;
}

gboolean AllPlaylists(const NvDsSrcParentBin* sources) {
  Note("AllPlaylists", sources);
  return side.all_playlists;
}

gboolean Live(const NvDsSrcParentBin* sources) {
  Note("Live", sources);
  return side.live;
}

guint Count(const NvDsSrcParentBin* sources) {
  Note("Count", sources);
  return side.count;
}

GstElement* Element(const NvDsSrcParentBin* sources) {
  Note("Element", sources);
  return side.element ? side.element : sources->bin;
}

GstElement* Mux(const NvDsSrcParentBin* sources) {
  Note("Mux", sources);
  return side.mux ? side.mux : sources->streammux;
}

gboolean MuxIsLossless(const NvDsSrcParentBin* sources) {
  Note("MuxIsLossless", sources);
  return side.lossless;
}

void ForgetMux(NvDsSrcParentBin* sources) {
  Note("ForgetMux", sources);
  forgotten_before_made = sources->bin == nullptr;
}

std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin* sources) {
  Note("PairFrameRate", sources);
  return side.rate;
}

std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin* sources) {
  Note("RecordedCameras", sources);
  return side.cameras;
}

gboolean InitialOffsetsConfigured(const NvDsSrcParentBin* sources) {
  Note("InitialOffsetsConfigured", sources);
  return side.offsets_configured;
}

gboolean InitialSeekPending(NvDsSrcParentBin* sources) {
  Note("InitialSeekPending", sources);
  return side.seek_pending;
}

gboolean RecoverFromError(
    NvDsSrcParentBin* sources,
    GstMessage* message,
    const GError* error,
    const gchar* debuginfo,
    gboolean restart) {
  Note("RecoverFromError", sources);
  handed.push_back(
      {GST_MESSAGE_TYPE(message),
       GST_MESSAGE_SRC(message),
       error && error->message ? error->message : "",
       debuginfo ? debuginfo : "(none)",
       restart,
       errors});
  return side.recovers;
}

void TearDown(NvDsSrcParentBin* sources) {
  Note("TearDown", sources);
  torn_down.push_back({torn_down_context && torn_down_context->pipeline.pipeline == nullptr, sources->bin != nullptr});
}

} // namespace hm::sources

namespace hm {
struct ConfiguratorTestAccess {
  // The game's own scoreboard camera, recorded or live.
  static void ScoreboardCamera(Configurator& value, bool enabled, bool live = false) {
    value.config_["rink"]["scoreboard"]["camera"]["enabled"] = enabled;
    value.config_["rink"]["scoreboard"]["camera"]["uri"] =
        live ? YAML::Node("rtsp://scoreboard/live") : YAML::Node(YAML::NodeType::Null);
  }
  static void Readings(Configurator& value, bool enabled) {
    value.scoreboard_readings_enabled_ = enabled;
  }
  static void Calibrates(Configurator& value, bool required) {
    value.stitching_calibration_required_ = required;
  }
};
} // namespace hm

struct ApplicationSourcesCallersTestAccess {
  using Clock = std::chrono::steady_clock;

  // playback_horizon_ns: an exact pair needs both cameras' durations, and no other sources ask the pipeline.
  static void Horizon() {
    PipelineApplication run;
    auto app = std::make_shared<HmApp>("sources-horizon", "", 0);
    app->pipeline.pipeline = Made(answering_pipeline_get_type());
    // Two cameras whose recordings give no duration.
    app->config.num_source_sub_bins = 2;
    for (const int index : {0, 1}) {
      app->config.multi_source_config[index].enable = TRUE;
      app->config.multi_source_config[index].type = NV_DS_SOURCE_URI_MULTIPLE;
    }
    NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
    Start(&sources);
    sources.uri_playlist_exact_pairing_enabled = TRUE;
    Check(
        run.playback_horizon_ns(app.get()) == 7 * GST_SECOND,
        "The horizon of sources that are no pair is not the pipeline's duration");
    CheckAsked({"ExactPair"}, "The horizon");
    Start(&sources);
    side.exact_pair = TRUE;
    sources.uri_playlist_exact_pairing_enabled = FALSE;
    Check(
        run.playback_horizon_ns(app.get()) == GST_CLOCK_TIME_NONE,
        "The horizon of a pair without its durations was taken from the pipeline");
    CheckAsked({"ExactPair"}, "The horizon of a pair");
    gst_object_unref(app->pipeline.pipeline);
    app->pipeline.pipeline = nullptr;
  }

  // collect_progress_metrics: a playlist's position is the one its outputs completed. A limited run's is
  // too, and it does not ask.
  static void Progress() {
    PipelineApplication run;
    auto app = std::make_shared<HmApp>("sources-progress", "", 0);
    app->pipeline.pipeline = Made("pipeline");
    {
      std::lock_guard<std::mutex> lock(run.playback_timing_mu_);
      auto& completed = run.observed_playback_by_instance_[app->index];
      completed.observe_pts(0);
      completed.observe_pts(2 * GST_SECOND);
    }
    const auto reports_completed = [&] {
      const hm::PlaybackProgressMetrics metrics = run.collect_progress_metrics(app.get());
      return metrics.valid && metrics.processed_ns == 2 * GST_SECOND;
    };
    NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
    Start(&sources);
    sources.has_uri_playlist = TRUE;
    Check(!reports_completed(), "Sources that are no playlist reported their outputs' position");
    // The first record of a pipeline also asks for its horizon.
    CheckAsked({"ExactPair", "HasPlaylist"}, "The first progress record");
    Start(&sources);
    side.has_playlist = TRUE;
    sources.has_uri_playlist = FALSE;
    Check(reports_completed(), "A playlist did not report its outputs' position");
    CheckAsked({"HasPlaylist"}, "A progress record");
    Start(&sources);
    run.time_limit_ns_ = 5 * GST_SECOND;
    Check(reports_completed(), "A limited run did not report its outputs' position");
    CheckAsked({}, "A limited run's progress record");
    gst_object_unref(app->pipeline.pipeline);
    app->pipeline.pipeline = nullptr;
  }

  // observe_processed_output: a playlist's pictures are counted. A limited run's are too, and it does not
  // ask.
  static void Outputs() {
    auto app = std::make_shared<HmApp>("sources-outputs", "", 0);
    NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
    const NvDsBatchMeta batch{};
    GstBuffer* picture = gst_buffer_new();
    const auto leaves = [&](PipelineApplication& of, GstClockTime at) {
      GST_BUFFER_PTS(picture) = at;
      of.observe_processed_output(app.get(), picture, &batch);
    };
    const auto counted = [&](PipelineApplication& of) { return of.observed_playback_position_ns(app->index); };
    PipelineApplication plain;
    Start(&sources);
    sources.has_uri_playlist = TRUE;
    leaves(plain, 0);
    leaves(plain, GST_SECOND);
    Check(counted(plain) == GST_CLOCK_TIME_NONE, "Sources that are no playlist had their pictures counted");
    CheckAsked({"HasPlaylist", "HasPlaylist"}, "Two pictures");
    Start(&sources);
    side.has_playlist = TRUE;
    sources.has_uri_playlist = FALSE;
    leaves(plain, 0);
    leaves(plain, GST_SECOND);
    Check(counted(plain) == GST_SECOND, "A playlist's pictures were not counted");
    CheckAsked({"HasPlaylist", "HasPlaylist"}, "A playlist's two pictures");
    // A picture without its batch is not counted, for a playlist either.
    PipelineApplication bare;
    Start(&sources);
    side.has_playlist = TRUE;
    GST_BUFFER_PTS(picture) = GST_SECOND;
    bare.observe_processed_output(app.get(), picture, nullptr);
    Check(counted(bare) == GST_CLOCK_TIME_NONE, "A playlist's picture without its batch was counted");
    PipelineApplication limited;
    limited.time_limit_ns_ = 5 * GST_SECOND;
    Start(&sources);
    leaves(limited, 0);
    leaves(limited, GST_SECOND);
    Check(counted(limited) == GST_SECOND, "A limited run's pictures were not counted");
    CheckAsked({}, "A limited run's pictures");
    gst_buffer_unref(picture);
  }

  // position_initial_sources_if_ready: the start's seeks are made when the seam says they are pending.
  static void InitialSeeks() {
    PipelineApplication run;
    auto app = std::make_shared<HmApp>("sources-seeks", "", 0);
    NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
    // The bin as seek_uri_playlist_initial_positions() needs it to answer yes with no decoder: its pairing
    // set up, nothing pending in it, and its offsets configured.
    g_mutex_init(&sources.uri_playlist_barrier_mutex);
    g_cond_init(&sources.uri_playlist_barrier_cond);
    sources.uri_playlist_barrier_initialized = TRUE;
    sources.uri_playlist_initial_offsets_configured = TRUE;
    const Clock::time_point before = Clock::now() - std::chrono::hours(1);
    const auto waiting = [&] {
      run.runtime_seek_pending_.emplace();
      run.runtime_seek_pending_->app_ctx = app.get();
      run.runtime_seek_pending_->generation = 9;
      run.runtime_seek_pending_->phase = PipelineApplication::RuntimeSeekPhase::kWaitingForFrame;
      run.runtime_seek_pending_->deadline = before;
    };
    const auto allowance_started = [&] { return run.runtime_seek_pending_->deadline != before; };

    waiting();
    Start(&sources);
    run.position_initial_sources_if_ready(app.get());
    Check(!allowance_started(), "Sources were positioned though the seam says no seek is pending");
    CheckAsked({"InitialSeekPending"}, "The initial seeks");

    waiting();
    Start(&sources);
    side.seek_pending = TRUE;
    run.position_initial_sources_if_ready(app.get());
    Check(allowance_started(), "Sources were not positioned though the seam says their seeks are pending");
    Check(!Has("HSTREAM_SEEK_FALLBACK"), "A seek without a decoded trim announced one");
    CheckAsked({"InitialSeekPending"}, "The pending initial seeks");

    waiting();
    Start(&sources);
    side.seek_pending = TRUE;
    sources.uri_playlist_initial_seek_fallback_ns = 3 * GST_SECOND;
    run.position_initial_sources_if_ready(app.get());
    Check(
        allowance_started() &&
            Has("HSTREAM_SEEK_FALLBACK status=active generation=9 decoded_trim_ns=3000000000 timeout_ms=10000"),
        "A seek that decodes its trim did not announce it: " + output);

    // Pending by the seam, and the sources cannot be positioned: nothing starts.
    waiting();
    Start(&sources);
    side.seek_pending = TRUE;
    sources.uri_playlist_initial_offsets_configured = FALSE;
    run.position_initial_sources_if_ready(app.get());
    Check(!allowance_started(), "The allowance started for sources that could not be positioned");

    run.runtime_seek_pending_.reset();
    g_cond_clear(&sources.uri_playlist_barrier_cond);
    g_mutex_clear(&sources.uri_playlist_barrier_mutex);
    sources.uri_playlist_barrier_initialized = FALSE;
  }

  // bound_playback_frames: a timed run of an exact pair is bound to the pairs its length holds at the
  // seam's rate.
  static void Bound() {
    auto app = std::make_shared<HmApp>("sources-bound", "", 0);
    const auto loaded = app->load_config();
    Check(loaded.ok(), "Cannot load a configuration: " + loaded.ToString());
    PipelineApplication run;
    run.time_limit_ns_ = 5 * GST_SECOND;
    NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
    // The bin as set_uri_playlist_frame_limit() needs it to take a bound.
    g_mutex_init(&sources.uri_playlist_barrier_mutex);
    g_cond_init(&sources.uri_playlist_barrier_cond);
    sources.uri_playlist_barrier_initialized = TRUE;
    sources.uri_playlist_exact_pairing_enabled = TRUE;
    GstElement* stitcher = Made("identity");
    app->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
    const auto bound = [&] {
      guint64 frames = 0;
      uri_playlist_frame_limit_state(&sources, &frames);
      return frames;
    };
    const auto again = [&] {
      sources.uri_playlist_frame_limit = 0;
      Start(&sources);
    };

    again();
    side.exact_pair = TRUE;
    side.rate = hm::sources::FrameRate{60000, 1001};
    run.bound_playback_frames(app.get());
    Check(
        bound() == 300 && Has("Bounded run: the cameras deliver 300 pairs"),
        "Five seconds of a pair at 60000/1001 are not bound to 300 pairs: " + std::to_string(bound()));
    CheckAsked({"PairFrameRate", "ExactPair"}, "The bound");

    again();
    side.exact_pair = TRUE;
    side.rate = hm::sources::FrameRate{30, 1};
    run.bound_playback_frames(app.get());
    Check(bound() == 150, "The bound does not count at the seam's rate: " + std::to_string(bound()));

    again();
    side.rate = hm::sources::FrameRate{60000, 1001};
    run.bound_playback_frames(app.get());
    Check(bound() == 0 && output.empty(), "Sources the seam says are no pair were bound");

    again();
    side.exact_pair = TRUE;
    run.bound_playback_frames(app.get());
    Check(bound() == 0 && output.empty(), "A pair without a rate was bound");

    // A pair that no stitcher makes one picture of, and one whose graph still calibrates, keep the observer's
    // stop.
    again();
    side.exact_pair = TRUE;
    side.rate = hm::sources::FrameRate{60000, 1001};
    app->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
    run.bound_playback_frames(app.get());
    Check(bound() == 0 && output.empty(), "A pair without a stitcher was bound");
    app->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
    again();
    side.exact_pair = TRUE;
    side.rate = hm::sources::FrameRate{60000, 1001};
    hm::ConfiguratorTestAccess::Calibrates(app->configurator(), true);
    run.bound_playback_frames(app.get());
    Check(bound() == 0 && output.empty(), "A pair whose graph still calibrates was bound");
    hm::ConfiguratorTestAccess::Calibrates(app->configurator(), false);

    again();
    side.exact_pair = TRUE;
    side.rate = hm::sources::FrameRate{60000, 1001};
    run.time_limit_ns_ = 0;
    run.bound_playback_frames(app.get());
    Check(bound() == 0, "A run without a limit was bound");
    CheckAsked({}, "A run without a limit");

    app->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
    gst_object_unref(stitcher);
    g_cond_clear(&sources.uri_playlist_barrier_cond);
    g_mutex_clear(&sources.uri_playlist_barrier_mutex);
    sources.uri_playlist_barrier_initialized = FALSE;
  }

  // createPipelines: a player scan and a calibration that starts past zero need an exact pair, and the
  // initial seeks are armed for sources that were given the start's positions.
  static void Pipelines() {
    auto app = std::make_shared<HmApp>("sources-pipelines", "", 0);
    const auto loaded = app->load_config();
    Check(loaded.ok(), "Cannot load a configuration: " + loaded.ToString());
    app->defer_bus_watch = TRUE;
    std::vector<std::shared_ptr<HmApp>> contexts{app};
    const NvDsSrcParentBin* sources = &app->pipeline.multi_src_bin;
    const auto create = [&](PipelineApplication& run) {
      absl::Status status;
      {
        CleanupStack cleanup;
        status = run.createPipelines(contexts, cleanup);
      }
      if (!app->pipeline_cleanup_complete)
        destroy_pipeline_for_recreate(app.get());
      return std::string(status.message());
    };
    const std::string scan = "Player scanning requires one pipeline with exactly two URI-MULTIPLE cameras";
    const std::string start = "A nonzero calibration start requires exactly two URI-MULTIPLE camera sources";
    const std::string arm = "Failed to arm initial URI-playlist chapter seeks before preroll";
    const auto has = [](const std::string& message, const std::string& part) {
      return message.find(part) != std::string::npos;
    };
    gchar* report = g_strdup("/nonexistent/application-sources-callers/scan.yaml");

    {
      PipelineApplication run;
      run.stitching_player_scan_output_ = report;
      Start(sources);
      std::string message = create(run);
      Check(has(message, scan), "A player scan of sources that are no pair was not refused: " + message);
      Start(sources);
      side.exact_pair = TRUE;
      message = create(run);
      Check(!has(message, scan), "A player scan of a pair was refused for its sources: " + message);
      // Two pipelines, each a pair: a scan takes one.
      auto second = std::make_shared<HmApp>("sources-pipelines", "", 0);
      const auto also = second->load_config();
      Check(also.ok(), "Cannot load a second configuration: " + also.ToString());
      second->defer_bus_watch = TRUE;
      contexts.push_back(second);
      Start(nullptr);
      side.exact_pair = TRUE;
      message = create(run);
      contexts.pop_back();
      if (!second->pipeline_cleanup_complete)
        destroy_pipeline_for_recreate(second.get());
      Check(has(message, scan), "A player scan of two pipelines was not refused: " + message);
      run.stitching_player_scan_output_ = nullptr;
    }
    {
      PipelineApplication run;
      hm::ConfiguratorTestAccess::Calibrates(app->configurator(), true);
      run.start_time_ns_ = 2 * GST_SECOND;
      run.stitch_frame_time_ns_ = 2 * GST_SECOND;
      Start(sources);
      std::string message = create(run);
      Check(has(message, start), "A calibration that starts past zero without a pair was not refused: " + message);
      Start(sources);
      side.exact_pair = TRUE;
      message = create(run);
      Check(!has(message, start), "A calibration of a pair that starts past zero was refused: " + message);
      hm::ConfiguratorTestAccess::Calibrates(app->configurator(), false);
    }
    {
      PipelineApplication run;
      Start(sources);
      std::string message = create(run);
      Check(!has(message, arm), "The initial seeks were armed for sources without positions: " + message);
      Check(
          std::count(asked.begin(), asked.end(), "InitialOffsetsConfigured") == 1,
          "createPipelines did not ask once whether the sources were given positions: " + Joined(asked));
      Start(sources);
      side.offsets_configured = TRUE;
      message = create(run);
      Check(has(message, arm), "The initial seeks were not armed for sources the seam says have positions: " + message);
      // The question comes after the sources were given their start. With a start, the positioning before
      // preroll asks whether every source is a playlist, and it is that positioning which gives the sources
      // the positions the arming's question is about.
      run.start_time_ns_ = 2 * GST_SECOND;
      Start(sources);
      message = create(run);
      const auto positioned = std::find(asked.begin(), asked.end(), "AllPlaylists");
      const auto armed = std::find(asked.begin(), asked.end(), "InitialOffsetsConfigured");
      Check(
          positioned != asked.end() && armed != asked.end() && positioned < armed,
          "createPipelines asked whether the sources were given positions before it positioned them: " + Joined(asked));
    }
    g_free(report);
  }

  // prepare_initial_pipeline_position: the scoreboard's clock, and the start before preroll.
  static void BeforePreroll() {
    hm::Configurator configurator("sources-callers", "configs", -1);
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    const NvDsSrcParentBin* sources = &pipeline->multi_src_bin;
    pipeline->pipeline = Made("pipeline");
    GstElement* cropper = Made("playcropper");
    config->multi_source_config[0].camera_fps_n = 60;
    config->multi_source_config[0].camera_fps_d = 1;
    const auto prepare = [&](uint64_t start_ns) {
      return std::string(configurator.prepare_initial_pipeline_position(*pipeline, *config, start_ns).message());
    };
    const std::string kinds = "Scoreboard source must be recorded for recorded games and live for live games";

    // The scoreboard's own camera is recorded, and the seam says whether the game is.
    hm::ConfiguratorTestAccess::ScoreboardCamera(configurator, true);
    pipeline->common_elements.hmplaycropper_bin.playcropper = cropper;
    Start(sources);
    side.live = TRUE;
    Check(prepare(0) == kinds, "A recorded scoreboard was taken for a live game's");
    CheckAsked({"Live"}, "The scoreboard's clock of a live game");
    hm::ConfiguratorTestAccess::ScoreboardCamera(configurator, true, /*live=*/true);
    Start(sources);
    Check(prepare(0) == kinds, "A live scoreboard was taken for a recorded game's");
    Start(sources);
    side.live = TRUE;
    std::string result = prepare(0);
    Check(result.empty(), "A live game with a live scoreboard was refused: " + result);
    CheckAsked({"Live"}, "The scoreboard's clock of a live game with a live scoreboard");
    GstClock* clock = gst_pipeline_get_pipeline_clock(GST_PIPELINE(pipeline->pipeline));
    GstClock* system = gst_system_clock_obtain();
    Check(clock == system, "A live game with a live scoreboard does not run on the system clock");
    gst_object_unref(clock);
    gst_object_unref(system);

    // A recorded game: the clock goes on the cameras the seam lists that are no playlist.
    hm::ConfiguratorTestAccess::ScoreboardCamera(configurator, true);
    Start(sources);
    result = prepare(0);
    Check(result.empty(), "A recorded game without cameras was refused: " + result);
    Check(
        Timeline(cropper) == "0,60,1",
        "No recorded camera: the timeline is not the first source's: " + Timeline(cropper));
    CheckAsked({"Live", "RecordedCameras"}, "The scoreboard's clock of a recorded game");
    GstElement* first = Made("fakesrc");
    GstElement* second = Made("fakesrc");
    // An element without a source pad: a clock cannot be installed on it.
    GstElement* padless = Made(seek_recorder_get_type());
    Start(sources);
    side.cameras = {{first, FALSE}, {second, FALSE}};
    result = prepare(0);
    Check(result.empty(), "Two plain recordings were refused: " + result);
    Check(
        Timeline(cropper) == "source-segment",
        "Two plain recordings do not keep their own clock: " + Timeline(cropper));
    Start(sources);
    side.cameras = {{padless, TRUE}, {second, FALSE}};
    result = prepare(0);
    Check(result.empty(), "A playlist was given a clock: " + result);
    Check(
        Timeline(cropper) == "0,60,1,source-segment",
        "A playlist beside a plain recording: the timeline is " + Timeline(cropper));
    Start(sources);
    side.cameras = {{padless, FALSE}};
    Check(
        prepare(0) == "Cannot install the scoreboard clock on the game camera source",
        "The clock was not installed on the element the seam gave");
    pipeline->common_elements.hmplaycropper_bin.playcropper = nullptr;
    hm::ConfiguratorTestAccess::ScoreboardCamera(configurator, false);

    // The start, for a graph without a scoreboard.
    const std::string pair = "Could not configure initial camera offsets before lossless sequence admission began";
    const std::string playlists = "Could not configure URI playlist position before preroll";
    Start(sources);
    Check(prepare(0).empty(), "A start at zero was refused");
    CheckAsked({}, "A start at zero without offsets");
    Start(sources);
    side.exact_pair = TRUE;
    Check(prepare(2 * GST_SECOND) == pair, "A pair's start was not given as its cameras' offsets");
    CheckAsked({"ExactPair"}, "A pair's start");
    Start(sources);
    side.all_playlists = TRUE;
    Check(prepare(2 * GST_SECOND) == playlists, "Playlists that are no pair were not positioned before preroll");
    CheckAsked({"ExactPair", "AllPlaylists"}, "The start of playlists");
    Start(sources);
    Check(prepare(2 * GST_SECOND).empty(), "Sources that are no playlists were positioned before preroll");
    CheckAsked({"ExactPair", "AllPlaylists"}, "The start of other sources");
    // An offset alone asks, and positions nothing that is no pair.
    Start(sources);
    side.all_playlists = TRUE;
    config->hmsticher_config.left_frame_offset_ns = 5 * GST_SECOND;
    Check(prepare(0).empty(), "Playlists were positioned for an offset without a start");
    CheckAsked({"ExactPair", "AllPlaylists"}, "An offset without a start");

    gst_object_unref(first);
    gst_object_unref(second);
    gst_object_unref(padless);
    gst_object_unref(cropper);
    gst_object_unref(pipeline->pipeline);
  }

  // post_config_pipeline: no seek after preroll for sources that were positioned before it, and a seek of
  // each recorded camera otherwise.
  static void AfterPreroll() {
    // The configurator writes a drawing of the paused graph where the process stands.
    const std::filesystem::path stood = std::filesystem::current_path();
    std::filesystem::current_path(root);
    struct Back {
      std::filesystem::path to;
      ~Back() {
        std::error_code ignored;
        std::filesystem::current_path(to, ignored);
      }
    } back{stood};
    hm::Configurator configurator("sources-callers", "configs", -1);
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    const NvDsSrcParentBin* sources = &pipeline->multi_src_bin;
    pipeline->pipeline = Made("pipeline");
    const auto position = [&](uint64_t start_ns) {
      return std::string(configurator.post_config_pipeline(*pipeline, *config, start_ns).message());
    };
    GstElement* left = Made(seek_recorder_get_type());
    GstElement* right = Made(seek_recorder_get_type());
    const auto camera = [&](GstElement* element) { return hm::sources::RecordedCamera{element, FALSE}; };
    using Seeks = std::vector<std::pair<GstElement*, guint64>>;

    Start(sources);
    Check(position(0).empty(), "A start at zero failed");
    CheckAsked({}, "A start at zero");

    // A pair, and sources that were given their positions, were positioned before preroll.
    seeks.clear();
    Start(sources);
    side.exact_pair = TRUE;
    side.cameras = {camera(left), camera(right)};
    Check(position(10 * GST_SECOND).empty() && seeks.empty(), "A pair was sent a seek after preroll");
    CheckAsked({"ExactPair"}, "A pair after preroll");
    Start(sources);
    side.offsets_configured = TRUE;
    side.cameras = {camera(left), camera(right)};
    Check(position(10 * GST_SECOND).empty() && seeks.empty(), "Positioned playlists were sent a seek after preroll");
    CheckAsked({"ExactPair", "InitialOffsetsConfigured"}, "Positioned playlists after preroll");

    // Any other sources: each recorded camera is sent to the start, with its trim where there are two.
    config->hmsticher_config.left_frame_offset_ns = GST_SECOND;
    config->hmsticher_config.right_frame_offset_ns = 2 * GST_SECOND;
    Start(sources);
    side.cameras = {camera(left), camera(right)};
    std::string result = position(10 * GST_SECOND);
    Check(result.empty(), "Two recorded cameras were not sent to the start: " + result);
    Check(
        seeks == Seeks{{left, 11 * GST_SECOND}, {right, 12 * GST_SECOND}},
        "Two recorded cameras were not each sent to the start and their trim");
    CheckAsked({"ExactPair", "InitialOffsetsConfigured", "RecordedCameras"}, "The seeks after preroll");
    seeks.clear();
    Start(sources);
    side.cameras = {camera(right)};
    Check(position(10 * GST_SECOND).empty(), "One recorded camera was not sent to the start");
    Check(seeks == Seeks{{right, 10 * GST_SECOND}}, "One recorded camera was sent a trim");
    // Without a start, a camera without a trim stays where it is.
    seeks.clear();
    config->hmsticher_config.left_frame_offset_ns = 0;
    Start(sources);
    side.cameras = {camera(left), camera(right)};
    Check(position(0).empty(), "An offset alone failed");
    Check(seeks == Seeks{{right, 2 * GST_SECOND}}, "An offset alone did not send the trimmed camera, and it alone");
    g_object_set_data(G_OBJECT(right), "refuses", GINT_TO_POINTER(1));
    Start(sources);
    side.cameras = {camera(right)};
    Check(
        position(10 * GST_SECOND) == "Failed to seek a camera source to its requested initial position",
        "A camera that refuses its seek did not fail the start");
    gst_element_set_state(pipeline->pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline->pipeline);

    // A graph that does not preroll and owes a scoreboard its clock: a recorded game fails, a live one goes
    // on. Each waits the five seconds the configurator gives a preroll.
    pipeline->pipeline = Made("pipeline");
    gst_bin_add(GST_BIN(pipeline->pipeline), GST_ELEMENT(g_object_new(never_prerolls_get_type(), nullptr)));
    GstElement* cropper = Made("identity");
    pipeline->common_elements.hmplaycropper_bin.playcropper = cropper;
    hm::ConfiguratorTestAccess::Readings(configurator, true);
    seeks.clear();
    Start(sources);
    side.cameras = {camera(left)};
    Check(
        position(10 * GST_SECOND) == "Game cameras did not preroll for the requested scoreboard clock position",
        "A recorded game that did not preroll went on without its scoreboard clock");
    CheckAsked({"ExactPair", "InitialOffsetsConfigured", "Live"}, "A graph that does not preroll");
    Start(sources);
    side.live = TRUE;
    side.cameras = {camera(left)};
    result = position(10 * GST_SECOND);
    Check(result.empty() && seeks.empty(), "A live game that did not preroll failed, or was sent a seek: " + result);
    hm::ConfiguratorTestAccess::Readings(configurator, false);
    // Without a scoreboard that reads the clock, a recorded game that does not preroll goes on too, and
    // nobody is asked whether it is live.
    Start(sources);
    side.cameras = {camera(left)};
    result = position(10 * GST_SECOND);
    Check(
        result.empty() && seeks.empty(), "A game that did not preroll and owes no scoreboard clock failed: " + result);
    CheckAsked({"ExactPair", "InitialOffsetsConfigured"}, "A graph that does not preroll, without a scoreboard clock");
    pipeline->common_elements.hmplaycropper_bin.playcropper = nullptr;
    gst_element_set_state(pipeline->pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline->pipeline);
    gst_object_unref(cropper);
    gst_object_unref(left);
    gst_object_unref(right);
  }

  // create_pipeline, for sources that are the bin and its mux with no camera.
  static std::unique_ptr<AppCtx> NewContext() {
    auto app = std::make_unique<AppCtx>();
    g_mutex_init(&app->app_lock);
    g_cond_init(&app->app_cond);
    g_mutex_init(&app->perf_struct.struct_lock);
    // Keep the bus for the test: nothing here runs a main loop.
    app->defer_bus_watch = TRUE;
    return app;
  }

  static gboolean Create(AppCtx* app) {
    return create_pipeline(app, nullptr, nullptr, MeasuredNothing, nullptr, nullptr);
  }

  static void Destroy(AppCtx* app) {
    destroy_pipeline_for_recreate(app);
    Check(app->pipeline_cleanup_complete && app->pipeline.pipeline == nullptr, "destroy_pipeline() left a pipeline");
  }

  // Whether `from` is in the pipeline and its source pad is linked.
  static bool AddedAndLinked(AppCtx* app, GstElement* from) {
    if (GST_OBJECT_PARENT(from) != GST_OBJECT(app->pipeline.pipeline))
      return false;
    GstPad* pad = gst_element_get_static_pad(from, "src");
    GstPad* peer = pad ? gst_pad_get_peer(pad) : nullptr;
    const bool linked = peer != nullptr;
    if (peer)
      gst_object_unref(peer);
    if (pad)
      gst_object_unref(pad);
    return linked;
  }

  // An error on the pipeline's bus, posted by `from` with the element's own words beside it.
  static void PostError(AppCtx* app, GstElement* from, const char* text, const char* debug) {
    GError* error = g_error_new_literal(GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED, text);
    GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(app->pipeline.pipeline));
    gst_bus_post(bus, gst_message_new_error(GST_OBJECT_CAST(from), error, debug));
    gst_object_unref(bus);
    g_error_free(error);
  }

  // Whether the sources' pair was told to give up its wait, which is what the two handlers do for an
  // error of a pair. The telling is then taken back, for the next look.
  static bool PairWoken(NvDsSrcParentBin* sources) {
    const bool woken = sources->uri_playlist_terminal && sources->uri_playlist_delivery_aborted;
    sources->uri_playlist_terminal = FALSE;
    sources->uri_playlist_delivery_aborted = FALSE;
    return woken;
  }

  static void Failed(AppCtx*) {
    ++fatal_errors;
  }

  // pipeline_bus_sync_handler() and bus_callback(): an error wakes a pair that the seam says is one, and
  // the run goes on or fails by what the seam answers for the error.
  static void Errors() {
    const auto app = NewContext();
    NvDsSrcParentBin* sources = &app->pipeline.multi_src_bin;
    const GPrintFunc earlier = g_set_printerr_handler(CaptureErrors);
    struct Restore {
      GPrintFunc handler;
      ~Restore() {
        g_set_printerr_handler(handler);
      }
    } restore{earlier};
    Start(sources);
    Check(Create(app.get()), "A pipeline without cameras was not made");
    app->fatal_pipeline_error_cb = Failed;
    GstElement* errs = Made("fakesrc", "errs");
    const auto failed = [&] { return app->return_value == -1 && app->quit && fatal_errors == 1; };
    const auto goes_on = [&] { return app->return_value == 0 && !app->quit && fatal_errors == 0; };
    const auto again = [&] {
      app->return_value = 0;
      app->quit = FALSE;
      Start(sources);
    };

    // The run's own error: the handler on the posting thread asks whether the sources are a pair, the
    // callback asks again and then hands the error over, after it has reported it; the answer is no, and
    // the run fails. The bin says it is a pair, and nobody goes by that.
    again();
    sources->uri_playlist_exact_pairing_enabled = TRUE;
    PostError(app.get(), errs, "The stream broke.", "errs said so");
    CheckAsked({"ExactPair"}, "The handler on the posting thread");
    Check(!PairWoken(sources), "An error woke a pair though the seam says the sources are none");
    Check(
        !dispatch_pending_pipeline_bus_messages(app.get()),
        "An error the sources do not recover from left the run going");
    CheckAsked({"ExactPair", "ExactPair", "RecoverFromError"}, "An error");
    Check(!PairWoken(sources), "The callback woke a pair though the seam says the sources are none");
    Check(failed(), "An error the sources do not recover from did not fail the run");
    Check(handed.size() == 1, "The error was not handed to the sources once");
    Check(
        handed[0].error == "The stream broke." && handed[0].debug == "errs said so" && !handed[0].restart,
        "The sources were not handed what the application parsed of the error: " + handed[0].error + " / " +
            handed[0].debug);
    Check(
        handed[0].kind == GST_MESSAGE_ERROR && handed[0].from == GST_OBJECT_CAST(errs),
        "The sources were not handed the message itself");
    Check(
        handed[0].reported.find("ERROR from errs: The stream broke.") != std::string::npos &&
            handed[0].reported.find("Debug info: errs said so") != std::string::npos,
        "The error was handed to the sources before the application had reported it: " + handed[0].reported);
    sources->uri_playlist_exact_pairing_enabled = FALSE;

    // A pair, by the seam: each handler wakes it.
    again();
    side.exact_pair = TRUE;
    PostError(app.get(), errs, "The stream broke.", "errs said so");
    Check(PairWoken(sources), "The handler on the posting thread did not wake a pair for an error");
    dispatch_pending_pipeline_bus_messages(app.get());
    Check(PairWoken(sources), "The callback did not wake a pair for an error");
    CheckAsked({"ExactPair", "ExactPair", "RecoverFromError"}, "An error of a pair");
    Check(failed(), "A pair's error that the sources do not recover from did not fail the run");

    // The sources recover: the run goes on, and nobody is told that the pipeline failed.
    again();
    side.recovers = TRUE;
    PostError(app.get(), errs, "The stream broke.", "errs said so");
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "An error the sources recover from ended the watch");
    CheckAsked({"ExactPair", "ExactPair", "RecoverFromError"}, "An error the sources recover from");
    Check(goes_on(), "An error the sources recover from failed the run");

    // What the application parsed out of the message stays its own to free when the sources recover: a
    // thousand such errors, each with eight thousand characters of text and as many of the element's
    // own words, leave no more memory in use than the thousand before them did. Kept, the errors would
    // be eight million bytes, and so would the words.
    {
      const std::string text(8000, 't');
      const std::string words(8000, 'w');
      const auto thousand = [&] {
        for (int error = 0; error < 1000; ++error) {
          again();
          side.recovers = TRUE;
          PostError(app.get(), errs, text.c_str(), words.c_str());
          Check(
              dispatch_pending_pipeline_bus_messages(app.get()) && goes_on(),
              "An error with long words that the sources recover from ended the watch or failed the run");
        }
      };
      thousand();
      const long long before = static_cast<long long>(mallinfo2().uordblks);
      thousand();
      const long long more = static_cast<long long>(mallinfo2().uordblks) - before;
      Check(
          handed.size() == 1 && handed[0].error == text && handed[0].debug == words,
          "The sources were not handed an error's long text and words");
      Check(
          more < 4000000,
          "A thousand errors that the sources recover from left " + std::to_string(more) +
              " more bytes in use: the error or its words are kept");
    }

    // Whether failed sources are started again is the application's to say: its first source is a
    // network camera. The second being one says nothing.
    again();
    side.recovers = TRUE;
    const NvDsSourceType first_source = app->config.multi_source_config[0].type;
    const NvDsSourceType second_source = app->config.multi_source_config[1].type;
    app->config.multi_source_config[0].type = NV_DS_SOURCE_RTSP;
    PostError(app.get(), errs, "The stream broke.", "errs said so");
    dispatch_pending_pipeline_bus_messages(app.get());
    Check(handed.size() == 1 && handed[0].restart, "A network camera's configuration was not said to restart");
    again();
    side.recovers = TRUE;
    app->config.multi_source_config[0].type = NV_DS_SOURCE_URI_MULTIPLE;
    app->config.multi_source_config[1].type = NV_DS_SOURCE_RTSP;
    PostError(app.get(), errs, "The stream broke.", "errs said so");
    dispatch_pending_pipeline_bus_messages(app.get());
    Check(handed.size() == 1 && !handed[0].restart, "A recording's configuration was said to restart");
    app->config.multi_source_config[0].type = first_source;
    app->config.multi_source_config[1].type = second_source;

    // An error of a preview is the preview's: it wakes no pair, the sources are not handed it, and the run
    // goes on.
    GstElement* preview = Made("fakesrc", "gpu_preview_sink0");
    again();
    side.exact_pair = TRUE;
    PostError(app.get(), preview, "The window went.", "the preview said so");
    CheckAsked({"ExactPair"}, "The handler on the posting thread, for a preview's error");
    Check(!PairWoken(sources), "A preview's error woke the pair");
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A preview's error ended the watch");
    CheckAsked({"ExactPair"}, "A preview's error");
    Check(!PairWoken(sources) && goes_on(), "A preview's error woke the pair or failed the run");
    Check(
        errors.find("HSTREAM_PREVIEW status=isolated-error source=gpu_preview_sink0") != std::string::npos,
        "A preview's error was not reported as the preview's: " + errors);

    // Sources that gave up reconnecting end the run before the sources are asked to recover, after the
    // pair is woken.
    again();
    side.exact_pair = TRUE;
    side.recovers = TRUE;
    PostError(app.get(), errs, "Reconnection attempts exceeded for all sources or EOS received.", "given up");
    PairWoken(sources);
    dispatch_pending_pipeline_bus_messages(app.get());
    CheckAsked({"ExactPair", "ExactPair"}, "Sources that gave up reconnecting");
    Check(PairWoken(sources) && app->quit, "Sources that gave up reconnecting did not wake the pair and end the run");

    // A warning is no error: the handler asks, wakes nobody, and the callback asks nothing.
    again();
    side.exact_pair = TRUE;
    {
      GError* warning = g_error_new_literal(GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED, "Only a warning.");
      GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(app->pipeline.pipeline));
      gst_bus_post(bus, gst_message_new_warning(GST_OBJECT_CAST(errs), warning, "errs warned"));
      gst_object_unref(bus);
      g_error_free(warning);
    }
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A warning ended the watch");
    CheckAsked({"ExactPair"}, "A warning");
    Check(!PairWoken(sources) && goes_on(), "A warning woke the pair or failed the run");
    Check(
        errors.find("WARNING from errs: Only a warning.") != std::string::npos,
        "A warning was not reported: " + errors);

    // A handler without its application asks nothing.
    again();
    {
      GError* error = g_error_new_literal(GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED, "Nobody's.");
      GstMessage* message = gst_message_new_error(GST_OBJECT_CAST(errs), error, "nobody");
      Check(
          pipeline_bus_sync_handler(nullptr, message, nullptr) == GST_BUS_PASS,
          "The handler without its application did not pass the message on");
      gst_message_unref(message);
      g_error_free(error);
    }
    CheckAsked({}, "The handler without its application");

    app->fatal_pipeline_error_cb = nullptr;
    Destroy(app.get());
    gst_object_unref(errs);
    gst_object_unref(preview);
  }

  // destroy_pipeline(): the sources are told once that their pipeline is gone, when it is, and before the
  // bin is cleared; a pipeline that was never made has nothing to tell.
  static void Teardown() {
    const auto app = NewContext();
    NvDsSrcParentBin* sources = &app->pipeline.multi_src_bin;
    torn_down_context = app.get();
    Start(sources);
    Check(Create(app.get()), "A pipeline without cameras was not made");
    Start(sources);
    Destroy(app.get());
    CheckAsked({"TearDown"}, "destroy_pipeline()");
    Check(torn_down.size() == 1, "The sources were not told once that their pipeline is gone");
    Check(torn_down[0].pipeline_gone, "The sources were told that their pipeline is gone while it stood");
    Check(torn_down[0].bin_stands, "The sources were told that their pipeline is gone after the bin was cleared");
    Check(sources->bin == nullptr, "destroy_pipeline() left the bin as it was");

    // A context whose pipeline was never made, as a creation leaves one that failed before it.
    app->pipeline_cleanup_complete = FALSE;
    Start(sources);
    destroy_pipeline(app.get());
    CheckAsked({}, "destroy_pipeline() without a pipeline");
    Check(app->pipeline_cleanup_complete, "destroy_pipeline() without a pipeline did not complete the cleanup");
    // And one that was cleaned up already is left alone.
    Start(sources);
    destroy_pipeline(app.get());
    CheckAsked({}, "destroy_pipeline() of a context that was cleaned up");
    torn_down_context = nullptr;
  }

  static void Pipeline() {
    const auto app = NewContext();
    const NvDsSrcParentBin* sources = &app->pipeline.multi_src_bin;

    // The plain pipeline: the bin is told to forget its mux before it is made, and is added and linked.
    Start(sources);
    Check(Create(app.get()), "A pipeline without cameras was not made");
    CheckAsked({"ForgetMux", "Element", "Element"}, "create_pipeline()");
    Check(forgotten_before_made, "The mux was forgotten after the sources were made");
    Check(AddedAndLinked(app.get(), sources->bin), "The sources' element was not added and linked");
    // The factory of the bin's mux, for a mux of the test's own.
    GstElementFactory* factory = gst_element_get_factory(sources->streammux);
    Check(factory != nullptr, "The sources' mux has no factory");
    gst_object_ref(factory);
    Destroy(app.get());

    // What the pipeline adds and links is what the seam gives, not the bin's member.
    GstElement* element = gst_element_factory_make("fakesrc", "stand_in_sources");
    Start(sources);
    side.element = element;
    Check(Create(app.get()), "A pipeline was not made around the element the seam gave");
    CheckAsked({"ForgetMux", "Element", "Element"}, "create_pipeline() with another element");
    Check(AddedAndLinked(app.get(), element), "The element the seam gave was not added and linked");
    Check(GST_OBJECT_PARENT(sources->bin) == nullptr, "The bin's own element was added beside the seam's");
    Destroy(app.get());

    // The mux's settings go to the mux the seam gives, when the configuration has them.
    GstElement* mux = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_create(factory, "stand_in_mux")));
    app->config.streammux_config.is_parsed = TRUE;
    app->config.streammux_config.batch_size = 7;
    Start(sources);
    side.mux = mux;
    Check(Create(app.get()), "A pipeline with mux settings was not made");
    CheckAsked({"ForgetMux", "Element", "Mux", "Element"}, "create_pipeline() with mux settings");
    guint given = 0, own = 0;
    g_object_get(mux, "batch-size", &given, nullptr);
    g_object_get(sources->streammux, "batch-size", &own, nullptr);
    Check(given == 7 && own != 7, "The mux's settings did not go to the mux the seam gave, and to it alone");
    Check(!Has("Failed to set streammux properties"), "The mux's settings were said to have failed");
    Destroy(app.get());
    app->config.streammux_config.is_parsed = FALSE;
    gst_object_unref(mux);
    gst_object_unref(factory);

    // Performance is measured for as many sources as the seam counts.
    app->config.enable_perf_measurement = TRUE;
    app->config.perf_measurement_interval_sec = 5;
    Start(sources);
    side.count = 3;
    Check(Create(app.get()), "A measured pipeline was not made");
    CheckAsked({"ForgetMux", "Element", "Element", "Count"}, "create_pipeline() with measurement");
    Check(app->perf_struct.num_instances == 3, "Performance is not measured for the sources the seam counts");
    Destroy(app.get());

    // With the stitcher the seam says which mux the sources have: a high-bit-depth stitcher is refused
    // behind any other than the lossless one.
    const std::string refused = "High-bit-depth stitching requires the lossless stream mux";
    app->config.hmsticher_config.enable = TRUE;
    app->config.hmsticher_config.plugin_properties = {{"high-bit-depth", "1"}};
    Start(sources);
    Check(!Create(app.get()), "A high-bit-depth stitcher was made behind a mux that is not lossless");
    Check(Has(refused), "The stitcher was not refused for its mux: " + output);
    CheckAsked({"ForgetMux", "Element", "MuxIsLossless"}, "create_pipeline() with a high-bit-depth stitcher");
    // The refusal ends the creation where it stands: the stitcher that was refused is not put into the pipeline.
    Check(
        app->pipeline.hmstitcher_bin.bin == nullptr || GST_OBJECT_PARENT(app->pipeline.hmstitcher_bin.bin) == nullptr,
        "create_pipeline() went on with a stitcher that was refused for its mux");
    Destroy(app.get());
    Start(sources);
    side.lossless = TRUE;
    Create(app.get());
    Check(!Has(refused), "A high-bit-depth stitcher was refused behind the lossless mux");
    Check(
        std::count(asked.begin(), asked.end(), "MuxIsLossless") == 1,
        "create_pipeline() did not ask once which mux the stitcher has: " + Joined(asked));
    Destroy(app.get());
    // A stitcher of eight bits takes either mux. Its pipeline is one picture, measured as one output, and
    // the sources are not counted for it.
    app->config.hmsticher_config.plugin_properties.clear();
    Start(sources);
    side.count = 3;
    Check(Create(app.get()), "A stitched pipeline without cameras was not made: " + output);
    CheckAsked({"ForgetMux", "Element", "MuxIsLossless", "Element"}, "create_pipeline() with a stitcher");
    Check(app->perf_struct.num_instances == 1, "A stitched pipeline is not measured as one output");
    Destroy(app.get());
  }

  // recreate_pipeline_impl: the graph that replaces a calibration's is positioned before preroll, and only
  // then is the seam asked whether its sources were given positions. The start's seeks are armed by that
  // answer, and a recreation whose seeks cannot be armed fails.
  static void Recreation() {
    auto app = std::make_shared<HmApp>("sources-pipelines", "", 0);
    const auto loaded = app->load_config();
    Check(loaded.ok(), "Cannot load a configuration: " + loaded.ToString());
    app->defer_bus_watch = TRUE;
    const NvDsSrcParentBin* sources = &app->pipeline.multi_src_bin;
    const std::string arm = "Failed to arm replacement URI-playlist chapter seeks before preroll";
    const std::string previews = "Failed to rebuild GPU preview branches";
    PipelineApplication run;
    // With a start, the positioning before preroll asks whether every source is a playlist, and it is
    // that positioning which gives the sources the positions the arming's question is about.
    run.start_time_ns_ = 2 * GST_SECOND;
    // The function goes on to start the pipeline it made, and nothing is started here: a window is named
    // and the stage has no context for it, so a recreation that gets past the arming ends where it rebuilds
    // its previews, before it changes its pipeline's state.
    run.ui_preview_window_ids_["camera"] = 1;
    run.stage_app_contexts_[run.current_stage_] = {};
    // What the recreation itself asked the seam: the case's own cleanup tells the sources of a teardown too.
    std::vector<std::string> by_recreation;
    const auto recreate = [&] {
      bool changed = false;
      const gboolean recreated = run.recreate_pipeline_impl(app.get(), true, false, 0, 0, &changed);
      by_recreation = asked;
      const bool made = app->pipeline.pipeline != nullptr;
      const bool started = made && GST_STATE(app->pipeline.pipeline) != GST_STATE_NULL;
      if (!app->pipeline_cleanup_complete)
        destroy_pipeline_for_recreate(app.get());
      Check(!recreated, "A recreation with no context for its window succeeded: " + output);
      Check(changed, "A recreation that made its pipeline again did not say that the topology changed");
      Check(made, "The recreation ended before it made its pipeline: " + output);
      Check(!started, "The recreation changed its pipeline's state");
      Check(about_another == 0, "The recreation asked about a bin that is not its pipeline's");
    };

    // The pipeline the recreation replaces.
    Start(sources);
    Check(Create(app.get()), "A pipeline without cameras was not made: " + output);
    // Sources the seam says were given positions: the seeks are armed, which the bin refuses, since its own
    // member says they were not, and the recreation ends there.
    Start(sources);
    side.offsets_configured = TRUE;
    recreate();
    Check(Has(arm), "The replacement's seeks were not armed for sources the seam says have positions: " + output);
    Check(!Has(previews), "A recreation whose seeks could not be armed went on to its previews: " + output);
    const auto positioned = std::find(by_recreation.begin(), by_recreation.end(), "AllPlaylists");
    const auto armed = std::find(by_recreation.begin(), by_recreation.end(), "InitialOffsetsConfigured");
    Check(
        positioned != by_recreation.end() && armed != by_recreation.end() && positioned < armed,
        "The recreation asked whether the sources were given positions before it positioned them: " +
            Joined(by_recreation));
    // The whole of it: the replaced pipeline's teardown, the new pipeline's making, the positioning's two
    // questions, and the arming's one.
    const std::vector<std::string> expected{
        "TearDown", "ForgetMux", "Element", "Element", "ExactPair", "AllPlaylists", "InitialOffsetsConfigured"};
    Check(
        by_recreation == expected,
        "The recreation asked " + Joined(by_recreation) + ", where " + Joined(expected) + " is expected");
    // Sources without positions: nothing is armed, and the recreation goes on to its previews.
    Start(sources);
    recreate();
    Check(!Has(arm), "The replacement's seeks were armed for sources without positions: " + output);
    Check(Has(previews), "A recreation of sources without positions did not go on to its previews: " + output);
    Check(
        std::count(by_recreation.begin(), by_recreation.end(), "InitialOffsetsConfigured") == 1,
        "The recreation of sources without positions did not ask once whether they were given any: " +
            Joined(by_recreation));
  }
};

int main() {
  namespace fs = std::filesystem;
  // GStreamer starts with the caller's home, as in the repository's other tests that start it: its registry
  // of plugins is the caller's, and a home of the test's own here would have every plugin scanned again.
  gst_init(nullptr, nullptr);
  g_set_print_handler(Capture);
  // The games, the account's settings and the working output are the test's own.
  const char* given = std::getenv("TEST_TMPDIR");
  root = (given ? fs::path(given) : fs::temp_directory_path()) /
      ("application-sources-callers-" + std::to_string(getpid()));
  for (const char* game : {"sources-bound", "sources-pipelines"})
    fs::create_directories(root / "games" / game);
  fs::create_directories(root / "home");
  if (!g_setenv("HM_GAME_DIR", (root / "games").c_str(), TRUE) ||
      !g_setenv("HM_OUTPUT_WORK_DIR", (root / "work").c_str(), TRUE) ||
      !g_setenv("HOME", (root / "home").c_str(), TRUE) ||
      !g_setenv("XDG_CONFIG_HOME", (root / "home" / "config").c_str(), TRUE) ||
      !g_setenv("XDG_STATE_HOME", (root / "home" / "state").c_str(), TRUE) ||
      !g_setenv("XDG_CACHE_HOME", (root / "home" / "cache").c_str(), TRUE) ||
      !g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE)) {
    std::cerr << "FAILED: cannot set the environment\n";
    return 1;
  }
  if (!hm::gst::test::load_plugin_from_runfiles("src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so")) {
    std::cerr << "FAILED: cannot load the stitcher's and the cropper's plugin\n";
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
  using Cases = ApplicationSourcesCallersTestAccess;
  run("the horizon", Cases::Horizon);
  run("the progress record", Cases::Progress);
  run("the outputs' observer", Cases::Outputs);
  run("the initial seeks", Cases::InitialSeeks);
  run("the bound of a timed run", Cases::Bound);
  run("the start before preroll", Cases::BeforePreroll);
  run("the start after preroll", Cases::AfterPreroll);
  run("create_pipeline()", Cases::Pipeline);
  run("an error on the bus", Cases::Errors);
  run("destroy_pipeline()", Cases::Teardown);
  run("createPipelines", Cases::Pipelines);
  run("the recreation", Cases::Recreation);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  // The cases rest on this program's definitions being the ones the application's library calls.
  if (questions == 0) {
    std::cerr << "FAILED: the application did not ask this program's side of the seam\n";
    return 1;
  }
  if (failures != 0) {
    std::cerr << failures << " cases failed\n";
    return 1;
  }
  return 0;
}
