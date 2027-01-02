// What the AMD sides of the one application answer for a stitched playback into a sink that discards
// (unit 24): the sources' functions asked of a bin that was never made and of one made from two recorded
// cameras, what the sources' builder refuses and says, the start and the offsets, the number of pairs, the
// phases, and the sinks' and the audio's functions asked of an instance's bin. Synthetic chapters; no
// device is opened: a source is made and asked, and never started. What it plays is the hardware tests'
// (amd_stitched_source_graph_test) and the launch's.
// docs/gpu-backend-one-application-plan.md, unit 24.
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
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
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gst-nvevent.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/media/CutFrameOffset.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "hstream/src/libs/recording/TelemetryReplayFixture.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ApplicationStartup.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/PipelineRuntimePaths.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/RunningExecutablePath.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/BenchmarkLaunch.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/ChapterLengthsAhead.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/KeptFrameFormat.h"
#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/PreviewAttach.h"
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewTestOutput.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScanTestDetector.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"
#include "src/apps/hstream-cli/amd_sides/TurnedTestStitcher.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
using hm::program::VaStereoSourceElement;

int failures = 0;
int checked = 0;
// A descriptor of the test's own for what fails: cases read both standard streams.
const int report = dup(STDOUT_FILENO);

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    const std::string line = "FAILED: " + what + "\n";
    (void)!write(report, line.data(), line.size());
  }
}

// What `call` writes to a descriptor while it runs.
std::string Written(int descriptor, const std::function<void()>& call) {
  std::fflush(stdout);
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(descriptor);
  dup2(fileno(file), descriptor);
  call();
  std::fflush(stdout);
  std::fflush(stderr);
  dup2(saved, descriptor);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// What `call` writes to the standard error, with nothing on the standard output.
std::string Says(const std::string& name, const std::function<void()>& call) {
  std::string errors;
  const std::string printed = Written(STDOUT_FILENO, [&] { errors = Written(STDERR_FILENO, call); });
  Expect(printed.empty(), name + ": nothing on the standard output: " + printed);
  return errors;
}

void Silent(const std::string& name, const std::function<void()>& call) {
  const std::string errors = Says(name, call);
  Expect(errors.empty(), name + ": nothing is said: " + errors);
}

// How many sources have a place in the process's pause.
size_t SourcesInThePause() {
  using hm::application::amd::RunPause;
  return RunPause::OfTheRun().Parties(RunPause::Rank::kSource);
}

// The making of a source: nothing on the standard error, and on the standard output the one line the
// stream mux prints of itself when it is made, on either backend.
void SilentButForTheMux(const std::string& name, const std::function<void()>& call) {
  std::string errors;
  const std::string printed = Written(STDOUT_FILENO, [&] { errors = Written(STDERR_FILENO, call); });
  Expect(errors.empty(), name + ": nothing is said: " + errors);
  Expect(
      printed.rfind("max_fps_dur ", 0) == 0 && printed.find('\n') == printed.size() - 1,
      name + ": the mux's own line and no other on the standard output: " + printed);
}

std::string Refusal(const char* function, const char* what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")\n";
}

// How the start-up's two option tables take a long option of a line, said here a second time (Startup.cpp,
// KindOf): bare, with a number both have to read alike, or with a value. A word the start-up gains gains its
// line here, or a row that holds the word in a refused line says so.
hm::application::amd::forms::Takes StartUpTakes(std::string_view name) {
  using hm::application::amd::forms::Takes;
  for (const char* bare :
       {"stitching-calibration-only",
        "benchmark-stitching-only",
        "render-realtime",
        "show",
        "progress-ui",
        "progress-ui-graph",
        "progress-ui-no-graph",
        "progress-ui-no-capture",
        "stitching-calibration-with-ice-mask",
        "force-reconfigure",
        "require-telemetry-replay",
        "benchmark-detection",
        "stitching-materialize-selected-frames",
        "encode-job"})
    if (name == bare)
      return Takes::kBare;
  for (const char* number :
       {"render-window-id",
        "progress-bar-lines",
        "progress-ui-lines",
        "progress-ui-refresh-ms",
        "progress-ui-start-threshold",
        "stitching-player-scan-interval-ms",
        "stitching-player-scan-frame-count"})
    if (name == number)
      return Takes::kNumber;
  for (const char* value :
       {"game-id",
        "enable-sources",
        "enable-sinks",
        "start-time",
        "time-limit",
        "clip-end-time",
        "options",
        "settings-overlay",
        "output-label",
        "label",
        "ui-preview-windows",
        "ui-preview-active",
        "stitch-frame-time",
        "clean-expected-invalidation-id",
        "cfg-file",
        "stitching-player-scan-output",
        "stitching-player-scan-reference",
        "stitching-player-scan-playback-start",
        "stitch-rotate-degrees",
        "show-scaled"})
    if (name == value)
      return Takes::kValue;
  return Takes::kNoWord;
}

// What the start-up says of a line it reads no playback of (unit 31h): where a word of it is a form that the
// application does not take and no unit opens, that form by its name, with what to write instead
// (LaunchForms.h, whose own test holds each sentence); any other line is a launch nobody plays yet, by its
// words. `line` begins with the program's name.
std::string RefusedAsALaunch(const std::vector<std::string>& line) {
  std::vector<std::string> words = line;
  std::vector<char*> pointers;
  for (std::string& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  if (const auto form =
          hm::application::amd::forms::LineFormRefused(static_cast<int>(words.size()), pointers.data(), StartUpTakes))
    return hm::application::amd::forms::NotTakenText("hm::application::StartUp", *form) + "\n";
  std::string asked;
  for (size_t word = 1; word < line.size(); ++word)
    asked += (word > 1 ? " " : "") + line[word];
  return Refusal("hm::application::StartUp", ("starting a launch" + (asked.empty() ? asked : ": " + asked)).c_str());
}

// The rink model on the host, for as long as this lives (unit 31h, CameraRoles.h): a models' store of the
// rows' own with the model in it, a word, under the name the stitching library gives the model, which the
// library says where the model is not there. A record of what a game's camera roles were inferred from names
// the model by that name, and a model that is not on the host has none: this test's home holds no model.
struct RinkModelOnTheHost {
  explicit RinkModelOnTheHost(const fs::path& store) {
    if (const char* before = std::getenv("HM_NATIVE_MODEL_DIR"))
      kept = before;
    fs::create_directories(store);
    unsetenv("HM_RINK_ONNX_MODEL");
    setenv("HM_NATIVE_MODEL_DIR", store.c_str(), 1);
    const auto missing = hm::stitching::rink_model_path();
    const std::string words(missing.status().message());
    const std::string begins = "Missing native calibration model " + store.string() + "/";
    const size_t ends = words.find(';');
    const bool named = !missing.ok() && words.compare(0, begins.size(), begins) == 0 && ends != std::string::npos &&
        ends > begins.size();
    Expect(named, "the stitching library names the rink model it misses: " + words);
    if (named) {
      name = words.substr(begins.size(), ends - begins.size());
      std::ofstream(store / name) << "a model";
    }
  }
  ~RinkModelOnTheHost() {
    if (kept)
      setenv("HM_NATIVE_MODEL_DIR", kept->c_str(), 1);
    else
      unsetenv("HM_NATIVE_MODEL_DIR");
  }
  RinkModelOnTheHost(const RinkModelOnTheHost&) = delete;
  RinkModelOnTheHost& operator=(const RinkModelOnTheHost&) = delete;
  // The model's name in the store.
  std::string name;
  std::optional<std::string> kept;
};

// What `call` writes to the standard error where it makes a stream mux before it fails: the mux's own
// line is on the standard output, and no other.
std::string SaysBesideTheMux(const std::string& name, const std::function<void()>& call) {
  std::string errors;
  const std::string printed = Written(STDOUT_FILENO, [&] { errors = Written(STDERR_FILENO, call); });
  Expect(
      printed.rfind("max_fps_dur ", 0) == 0 && printed.find('\n') == printed.size() - 1,
      name + ": the mux's own line and no other on the standard output: " + printed);
  return errors;
}

// A registry without one of its element factories while `call` runs. The factory is put back.
void WithoutFactory(const char* name, const std::function<void()>& call) {
  GstRegistry* registry = gst_registry_get();
  GstPluginFeature* factory = gst_registry_lookup_feature(registry, name);
  Expect(factory != nullptr, std::string("this GStreamer has the factory ") + name);
  if (!factory)
    return;
  gst_registry_remove_feature(registry, factory);
  call();
  gst_registry_add_feature(registry, factory);
  gst_object_unref(factory);
}

// A registry without one of its plugins while `call` runs. The plugin and its features are put back.
void WithoutPlugin(const char* name, const std::function<void()>& call) {
  GstRegistry* registry = gst_registry_get();
  GstPlugin* plugin = gst_registry_find_plugin(registry, name);
  Expect(plugin != nullptr, std::string("this GStreamer has the plugin ") + name);
  if (!plugin)
    return;
  GList* features = gst_registry_get_feature_list_by_plugin(registry, name);
  gst_registry_remove_plugin(registry, plugin);
  call();
  gst_registry_add_plugin(registry, plugin);
  for (GList* feature = features; feature; feature = feature->next)
    gst_registry_add_feature(registry, GST_PLUGIN_FEATURE(feature->data));
  gst_plugin_feature_list_free(features);
  gst_object_unref(plugin);
}

// What an application gives its preview object, with stages of this test's.
struct Application {
  std::map<std::string, guint64> windows;
  std::vector<guint64> source_windows;
  gint64 render_window = 0;
  hm::preview::RouteOwner routes;
  std::map<std::string, hm::application::PreviewChannel> channels;
  hm::pipeline_internal::PreviewOverlayRuntimeState overlays;
  gchar** game = nullptr;
  bool rink_requested = false, rink_active = false;
  volatile sig_atomic_t interrupted = 0, scan_interrupted = 0;
  std::optional<guint> layers;
  std::map<long, std::map<int, guintptr>> stage_windows;
  std::map<long, std::vector<std::shared_ptr<HmApp>>> stage_contexts;
  long stage = 0;
  gboolean quit = FALSE;
  GMainLoop* loop = nullptr;
  std::unique_ptr<hm::pipeline::PlayerFrameScan> scan;
  std::atomic<bool> recreation{false}, seek_blocks{false};
  std::mutex access;
  // How often the builder ended with each of the application's two reconciliations of the overlays.
  int applied = 0, updated = 0;

  // The launch's memory profile, as the preview's builder asks it of a context's configuration.
  static bool LowMemory(const YAML::Node&) {
    return false;
  }

  std::unique_ptr<hm::application::Preview> MakePreview() {
    return hm::application::MakePreview(
        {windows,
         source_windows,
         render_window,
         routes,
         channels,
         overlays,
         game,
         rink_requested,
         rink_active,
         interrupted,
         layers,
         [this](const hm::pipeline_internal::PreviewOverlaySelection&, bool) {
           ++applied;
           return true;
         },
         [this] {
           ++updated;
           return true;
         },
         stage_windows,
         stage_contexts,
         stage,
         quit,
         loop,
         scan,
         scan_interrupted,
         recreation,
         access,
         seek_blocks,
         LowMemory,
         nullptr,
         nullptr,
         nullptr});
  }
};

// The two cameras' chapters: the left one plays 25 frames a second in two chapters, the right one 50.
struct Chapters {
  fs::path left_first, left_second, right;
};

// A context whose configurator has loaded the baseline and a game, and whose configuration is a stitched
// playback of the two cameras as the application's parser leaves it: two enabled playlists at the pair's
// rate and the stitcher on, at ten bits.
std::shared_ptr<HmApp> Context(
    const fs::path& games,
    const std::string& name,
    const Chapters& chapters,
    const std::string& saved = "") {
  fs::create_directories(games / name / "_hockeymon");
  // The game's own settings, where a case gives some: a layer over the baseline.
  if (!saved.empty())
    std::ofstream(games / name / "_hockeymon" / "config.yaml") << saved;
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cerr << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  NvDsConfig& config = context->config;
  config.num_source_sub_bins = 2;
  const std::string lists[2] = {
      "file://" + chapters.left_first.string() + ";file://" + chapters.left_second.string(),
      "file://" + chapters.right.string()};
  for (int camera = 0; camera < 2; ++camera) {
    NvDsSourceConfig& source = config.multi_source_config[camera];
    source.type = NV_DS_SOURCE_URI_MULTIPLE;
    source.enable = TRUE;
    source.source_id = camera;
    source.uri_list = g_strdup(lists[camera].c_str());
    // The pair's rate, which the configurator gives both cameras of a pair of two rates.
    source.camera_fps_n = 25;
    source.camera_fps_d = 1;
  }
  config.hmsticher_config.enable = TRUE;
  config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", "1"});
  return context;
}

// A context's configuration as Program's stage has it: each stage that takes the panorama for Program on.
// A context without them is a launch's that only stitches, whose stream is the panorama and whose render
// sink is the stitched monitor (StitchedMonitor.h, unit 29b).
void OfProgramsStage(HmApp& app) {
  NvDsConfig& config = app.config;
  config.primary_gie_config.enable = TRUE;
  config.dsfieldmask_config.enable = TRUE;
  config.tracker_config.enable = TRUE;
  config.dsplaytracker_config.enable = TRUE;
  config.hmplaycropper_config.enable = TRUE;
}

// A batch's stream as a stitcher that starts without its maps says it (unit 30m), given to a batch demux
// whose pads take events: the stream's start, caps of 640 by 480, the mux's update-caps event for the
// batch's first frame, and caps of 320 by 96. Returns the size the caps of the demux's pad `src_0` name
// then: the first where the demux is left as it is, the second where later caps are handed on to it
// (LaterCaps.h).
std::string FrameSizeBehindTwoCaps(GstElement* demux) {
  GstPad* in = demux ? gst_element_get_static_pad(demux, "sink") : nullptr;
  GstPad* frame = demux ? gst_element_get_static_pad(demux, "src_0") : nullptr;
  std::string size = "no pads";
  if (in && frame) {
    const auto caps = [&](int width, int height) {
      GstCaps* said = gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "RGBA",
          "width",
          G_TYPE_INT,
          width,
          "height",
          G_TYPE_INT,
          height,
          "framerate",
          GST_TYPE_FRACTION,
          25,
          1,
          "batch-size",
          G_TYPE_UINT,
          2u,
          nullptr);
      gst_caps_set_features(said, 0, gst_caps_features_new("memory:NVMM", nullptr));
      const bool taken = gst_pad_send_event(in, gst_event_new_caps(said));
      gst_caps_unref(said);
      return taken;
    };
    GstStructure* camera = gst_structure_new_empty("video/x-raw");
    const bool taken = gst_pad_send_event(in, gst_event_new_stream_start("a-batch")) && caps(640, 480) &&
        gst_pad_send_event(
            in, gst_nvevent_new_update_caps(0, 640, 480, camera, const_cast<gchar*>("camera-0"), FALSE)) &&
        caps(320, 96);
    gst_structure_free(camera);
    size = taken ? "no caps" : "an event was not taken";
    if (GstCaps* has = taken ? gst_pad_get_current_caps(frame) : nullptr) {
      int width = 0, height = 0;
      gst_structure_get_int(gst_caps_get_structure(has, 0), "width", &width);
      gst_structure_get_int(gst_caps_get_structure(has, 0), "height", &height);
      gst_caps_unref(has);
      size = std::to_string(width) + "x" + std::to_string(height);
    }
  }
  if (frame)
    gst_object_unref(frame);
  if (in)
    gst_object_unref(in);
  return size;
}

// Stitched's channel as a graph that calibrates and is kept gives it its stream (unit 30m). `stitcher` is the
// source pad of the graph's stitcher, which says 640 by 480 where it starts and 320 by 96 once its canvas
// is sized. The caps that come to the channel are the play tracker's, which says its first size both
// times: the channel's entry is given the stream's start, caps of 640 by 480, the mux's update-caps event
// for the batch's one frame, and caps of 640 by 480 again. Returns the size the entry keeps then and the
// size the caps of the channel's frame's pad name, with a space between: the stitcher's second size at the
// entry where the channel asks the stitcher (PreviewChannel.h, PreviewChannelParts::picture_size), and at
// the frame's pad too where later caps are handed on there (LaterCaps.h).
std::string SizesBehindAPlayTracker(GstElement* channel, GstPad* stitcher) {
  GstElement* demux = channel ? gst_bin_get_by_name(GST_BIN(channel), "stitched_gpu_preview_frames") : nullptr;
  GstPad* entry = channel ? gst_element_get_static_pad(channel, "sink") : nullptr;
  GstPad* in = demux ? gst_element_get_static_pad(demux, "sink") : nullptr;
  GstPad* frame = demux ? gst_element_get_static_pad(demux, "src_0") : nullptr;
  std::string sizes = "no pads";
  // The size a pad's caps name, and their rate.
  const auto said_at = [](GstPad* pad) {
    std::string text;
    if (GstCaps* has = gst_pad_get_current_caps(pad)) {
      const GstStructure* fields = gst_caps_get_structure(has, 0);
      int width = 0, height = 0, rate = 0, per = 0;
      gst_structure_get_int(fields, "width", &width);
      gst_structure_get_int(fields, "height", &height);
      gst_structure_get_fraction(fields, "framerate", &rate, &per);
      text = std::to_string(width) + "x" + std::to_string(height) + "@" + std::to_string(rate);
      gst_caps_unref(has);
    }
    return text;
  };
  if (entry && in && frame && stitcher) {
    const auto picture = [](int width, int height, int rate) {
      GstCaps* said = gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "RGBA",
          "width",
          G_TYPE_INT,
          width,
          "height",
          G_TYPE_INT,
          height,
          "framerate",
          GST_TYPE_FRACTION,
          rate,
          1,
          "batch-size",
          G_TYPE_UINT,
          1u,
          nullptr);
      gst_caps_set_features(said, 0, gst_caps_features_new("memory:NVMM", nullptr));
      return said;
    };
    const auto says = [&](int width, int height) {
      GstCaps* said = picture(width, height, 25);
      const bool kept = gst_pad_store_sticky_event(stitcher, gst_event_new_caps(said)) == GST_FLOW_OK;
      gst_caps_unref(said);
      return kept;
    };
    const auto comes = [&](int rate) {
      GstCaps* said = picture(640, 480, rate);
      const bool taken = gst_pad_send_event(entry, gst_event_new_caps(said));
      gst_caps_unref(said);
      return taken;
    };
    // The channel's queue hands an event on from a thread of its own: each step waits for the demux's pad.
    const auto reaches = [&](const std::string& rate) {
      for (int waited = 0; waited < 10000; waited += 5) {
        const std::string has = said_at(in);
        if (has.size() > rate.size() && has.compare(has.size() - rate.size(), rate.size(), rate) == 0)
          return true;
        g_usleep(5000);
      }
      return false;
    };
    GstStructure* camera = gst_structure_new_empty("video/x-raw");
    const bool first = gst_pad_store_sticky_event(stitcher, gst_event_new_stream_start("a-stitcher")) == GST_FLOW_OK &&
        says(640, 480) && gst_pad_send_event(entry, gst_event_new_stream_start("a-batch")) && comes(25) &&
        gst_pad_send_event(
            entry, gst_nvevent_new_update_caps(0, 640, 480, camera, const_cast<gchar*>("camera-0"), FALSE)) &&
        reaches("@25");
    gst_structure_free(camera);
    const bool second = first && says(320, 96) && comes(24) && reaches("@24");
    sizes = !first ? "the first caps did not pass"
        : !second  ? "the second caps did not pass"
                   : said_at(entry).substr(0, said_at(entry).find('@')) + " " +
                         said_at(frame).substr(0, said_at(frame).find('@'));
  }
  if (frame)
    gst_object_unref(frame);
  if (in)
    gst_object_unref(in);
  if (entry)
    gst_object_unref(entry);
  if (demux)
    gst_object_unref(demux);
  return sizes;
}

// The sources' functions asked of a bin no source was made for: no, none, nothing, and nothing said.
void TheSourcesOfABinNeverMade() {
  using namespace hm::sources;
  NvDsSrcParentBin bin{};
  Silent("a bin never made", [&] {
    Expect(!ExactPair(&bin) && !HasPlaylist(&bin) && !AllPlaylists(&bin) && !Live(&bin), "no pair, no playlist");
    Expect(Count(&bin) == 0 && !Element(&bin) && !Mux(&bin) && !MuxIsLossless(&bin), "no source, no element, no mux");
    Expect(!PairFrameRate(&bin) && RecordedCameras(&bin).empty(), "no rate and no camera");
    Expect(!InitialOffsetsConfigured(&bin) && !InitialSeekPending(&bin), "no start given, no seek pending");
    guint64 frames = 7;
    Expect(
        uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_UNBOUNDED && frames == 0 &&
            uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_UNBOUNDED,
        "no bound");
    Expect(!set_uri_playlist_frame_limit(&bin, 5) && bin.uri_playlist_frame_limit == 0, "no source to bound");
    Expect(arm_uri_playlist_initial_seeks(&bin, TRUE) && seek_uri_playlist_initial_positions(&bin), "nothing to arm");
    Expect(uri_playlist_initial_seek_fallback_ns(&bin) == 0, "no fallback position");
    cancel_uri_playlist_frame_barrier(&bin);
    stop_uri_playlist_sources_gracefully(&bin);
    suspend_uri_playlist_main_context_callbacks(&bin);
    Expect(defer_uri_playlist_main_context_callbacks(&bin), "nothing to defer");
    resume_uri_playlist_main_context_callbacks(&bin);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase ever began");
    set_uri_playlist_waits_paused(&bin, TRUE);
    release_uri_playlist_generation_state(&bin);
    ForgetMux(&bin);
    TearDown(&bin);
    Expect(!RecoverFromError(&bin, nullptr, nullptr, nullptr, TRUE), "an error is the run's");
    const NvDsSrcParentBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, "the bin is as it was");
  });
  // All of a bin's sources are playlists where it has sources and its flag: a count alone is not enough,
  // nor is the flag. A mux that is forgotten is no longer said to keep frames.
  NvDsSrcParentBin counted{}, flagged{}, lossless{};
  counted.num_bins = 2;
  flagged.has_uri_playlist = TRUE;
  lossless.lossless_nvstreammux = TRUE;
  Silent("a bin with a count and one with the flag", [&] {
    Expect(!AllPlaylists(&counted) && Count(&counted) == 2, "two sources without the flag are not all playlists");
    Expect(!AllPlaylists(&flagged) && HasPlaylist(&flagged), "the flag without a source is not all playlists");
    Expect(MuxIsLossless(&lossless), "a bin whose mux keeps frames says so");
    ForgetMux(&lossless);
    Expect(!MuxIsLossless(&lossless), "and no longer once the mux is forgotten");
  });
  std::string error;
  Silent("a start for a bin never made, with a place for its words", [&] {
    Expect(!configure_uri_playlist_initial_offsets(&bin, 1, 2, 0, 3, &error), "no start is taken");
  });
  Expect(error == "The cameras were given a start before they were made", "its words are its error: " + error);
  const std::string said = Says("a start for a bin never made", [&] {
    Expect(!configure_uri_playlist_initial_offsets(&bin, 1, 2, 0, 3), "no start is taken");
  });
  Expect(said == "The cameras were given a start before they were made\n", "its words are said: " + said);
}

// The chapters' lengths asked ahead where sources are made (unit 24b, ChapterLengthsAhead.h), before any
// other source of this process is made: the process's one reading is begun by the first sources that are
// made, asks as the application's playback horizon does, ends with the bin's sources, and is begun by no
// source once it has run to its end. The right camera's entry is written as a URI whose literal name is a
// file too. The sources' side takes that file for its reader; the application asks the file the URI
// decodes to, a third file that no other entry names, and so does the reading: of both cameras.
void TheLengthsAskedAhead(const fs::path& games, const fs::path& root, const Chapters& chapters) {
  using hm::application::RecordedChapterLength;
  using hm::application::RecordedChapterReads;
  hm::application::amd::ChapterLengthsAhead& ahead = hm::application::amd::ChapterLengthsAhead::OfTheProcess();
  Application application;
  const auto preview = application.MakePreview();
  Expect(
      !ahead.Reading() && !ahead.Done() && RecordedChapterReads() == 0, "no chapter is asked before a source is made");
  // A making that is refused begins no reading.
  {
    const auto context = Context(games, "ahead", chapters);
    application.stage_contexts[0] = {context};
    context->config.multi_source_config[1].live_source = TRUE;
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    const std::string said = Says("a making that is refused", [&] {
      Expect(!create_multi_source_bin(2, context->config.multi_source_config, &bin), "a live source is refused");
    });
    Expect(said == Refusal("create_multi_source_bin", "a live source"), "a refused making's words: " + said);
    Expect(
        !ahead.Reading() && !ahead.Done() && RecordedChapterReads() == 0, "a making that is refused begins no reading");
    application.stage_contexts[0].clear();
  }
  const fs::path literal = root / "right%20camera.mp4";
  const fs::path decoded = root / "right camera.mp4";
  fs::copy_file(chapters.right, literal);
  fs::copy_file(chapters.right, decoded);
  {
    const std::string what = "the first sources of the process";
    const auto context = Context(games, "ahead", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[1].uri_list);
    context->config.multi_source_config[1].uri_list =
        g_strdup(("file://" + root.string() + "/right%20camera.mp4").c_str());
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    SilentButForTheMux(what, [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
    });
    const auto* from = VaStereoSourceElement::Settings(hm::sources::Element(&bin));
    Expect(
        from && from->cameras[1].chapters == std::vector<fs::path>{literal},
        what + ": the right camera's reader has the file of the literal name");
    Expect(ahead.Reading(), what + ": a reading stands once they are made");
    for (int waited = 0; !ahead.Done() && waited < 60000; ++waited)
      g_usleep(1000);
    Expect(ahead.Done(), what + ": the reading runs to its end");
    // The file the right camera's entry decodes to, then the left camera's second chapter and its first:
    // three reads, one of them the second camera's.
    Expect(
        RecordedChapterReads() == 3,
        what + ": the chapters of both cameras are read, each once: " + std::to_string(RecordedChapterReads()));
    // The application's own asks, by the paths it forms, find each remembered.
    RecordedChapterLength(chapters.left_first.string());
    RecordedChapterLength(chapters.left_second.string());
    RecordedChapterLength(decoded.string());
    Expect(RecordedChapterReads() == 3, what + ": the application's asks find the three remembered");
    // The file of the literal name was not asked: an ask of it is a read.
    RecordedChapterLength(literal.string());
    Expect(RecordedChapterReads() == 4, what + ": the file the side's reader names was not asked");
    Expect(ahead.Reading(), what + ": the reading stands until the sources are released");
    Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(!ahead.Reading() && ahead.Done(), what + ": the reading ends with the bin's sources, and is done");
    application.stage_contexts[0].clear();
  }
  fs::remove(literal);
  fs::remove(decoded);
  // Sources that are made once a reading has run to its end begin none: the right camera's own chapter,
  // which nothing has asked, stays unread.
  {
    const std::string what = "sources made once a reading has run to its end";
    const auto context = Context(games, "ahead", chapters);
    application.stage_contexts[0] = {context};
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    SilentButForTheMux(what, [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
    });
    Expect(!ahead.Reading(), what + ": no reading is begun");
    Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(RecordedChapterReads() == 4, what + ": no chapter is read");
    application.stage_contexts[0].clear();
  }
}

// A chapter of H.264 in a container of the muxer's (below).
void WriteH264Camera(
    const fs::path& recording,
    int width,
    int height,
    int fps,
    int frames,
    const std::string& muxer = "mp4mux");

// The builder's refusals: one line on the standard error, FALSE, and the bin as it was.
void WhatTheBuilderRefuses(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const auto refused = [&](const std::string& what,
                           const std::function<void(HmApp&)>& change,
                           const std::string& line) {
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    change(*context);
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    gboolean made = TRUE;
    const std::string said = Says(what, [&] {
      made = create_multi_source_bin(context->config.num_source_sub_bins, context->config.multi_source_config, &bin);
    });
    Expect(!made, what + ": no source is made");
    Expect(said == line, what + ": " + said);
    const NvDsSrcParentBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, what + ": the bin is as it was");
    Expect(
        !context->config.multi_source_config[0].stitch_input_width &&
            !context->config.multi_source_config[1].stitch_input_width,
        what + ": the sources' configuration is as it was");
    application.stage_contexts[0].clear();
  };
  const auto unsupported = [](const char* what) { return Refusal("create_multi_source_bin", what); };
  refused("one source", [](HmApp& app) { app.config.num_source_sub_bins = 1; }, unsupported("a launch of 1 sources"));
  refused(
      "three sources", [](HmApp& app) { app.config.num_source_sub_bins = 3; }, unsupported("a launch of 3 sources"));
  const std::string playlist = unsupported("a source that is no playlist of recorded chapters");
  refused("a source that is off", [](HmApp& app) { app.config.multi_source_config[1].enable = FALSE; }, playlist);
  refused(
      "a source of another type",
      [](HmApp& app) { app.config.multi_source_config[0].type = NV_DS_SOURCE_URI; },
      playlist);
  refused(
      "a source without chapters",
      [](HmApp& app) {
        g_free(app.config.multi_source_config[1].uri_list);
        app.config.multi_source_config[1].uri_list = g_strdup("");
      },
      playlist);
  refused(
      "a source with no list",
      [](HmApp& app) {
        g_free(app.config.multi_source_config[0].uri_list);
        app.config.multi_source_config[0].uri_list = nullptr;
      },
      playlist);
  refused(
      "a source whose list names nothing",
      [](HmApp& app) {
        g_free(app.config.multi_source_config[1].uri_list);
        app.config.multi_source_config[1].uri_list = g_strdup(";;");
      },
      playlist);
  refused(
      "a looping source",
      [](HmApp& app) { app.config.multi_source_config[0].loop = TRUE; },
      unsupported("a recording that plays in a loop"));
  refused(
      "a looping list",
      [](HmApp& app) { app.config.multi_source_config[1].uri_list_loop = TRUE; },
      unsupported("a recording that plays in a loop"));
  refused(
      "a live source",
      [](HmApp& app) { app.config.multi_source_config[1].live_source = TRUE; },
      unsupported("a live source"));
  refused(
      "smart recording",
      [](HmApp& app) { app.config.multi_source_config[0].smart_record = 1; },
      unsupported("smart recording"));
  refused(
      "a dewarper",
      [](HmApp& app) { app.config.multi_source_config[0].dewarper_config.enable = TRUE; },
      unsupported("a dewarper"));
  refused(
      "a correction the converters have not",
      [](HmApp& app) { app.config.multi_source_config[1].camera_input_flip = 1; },
      unsupported("the camera correction 1 of a source"));
  refused(
      "no stitcher",
      [](HmApp& app) { app.config.hmsticher_config.enable = FALSE; },
      unsupported("sources without a stitcher behind them"));
  // A graph that calibrates (unit 30a): the application says at the sinks that it prepares a calibration.
  // Unpaced, with the launch playing from the recording's beginning, which is its calibration's reference
  // too, the graph is kept for the playback; paced, it is made again. The sources are made for either, with
  // the cropper behind the stitcher and without it, as for a graph that plays.
  {
    set_render_playback_realtime(FALSE, TRUE);
    // What a graph's sources leave for the sides the application asks next: which record the graph has, and
    // whether a picture at its sinks is said, which it is not in a graph that prepares a calibration and is
    // retired for it. `starts` is where the launch plays from, as the application writes it for the stitcher
    // of every graph it makes, each a private setting of the stitcher's in its order.
    using hm::application::amd::calibration::Record;
    const auto made = [&](const std::string& what,
                          bool cropper,
                          Record record,
                          const std::vector<std::pair<const char*, const char*>>& starts = {}) {
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      context->config.hmplaycropper_config.enable = cropper ? TRUE : FALSE;
      for (const auto& [name, value] : starts)
        context->config.hmsticher_config.private_properties.push_back({name, value});
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(hm::application::amd::calibration::RecordOfTheGraph() == record, what + ": the record the sides are told");
      const std::string said = Written(STDOUT_FILENO, [] { hm::application::amd::run::PictureOut(0); });
      Expect(
          said == (record == Record::kPrepares ? "" : "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"),
          what + ": a picture's record: " + said);
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      application.stage_contexts[0].clear();
    };
    const char* const kStart = "calibration-playback-start-ns";
    made("a graph that calibrates and is kept, with the cropper in it", true, Record::kKept);
    made("a graph that calibrates and is kept, without the cropper", false, Record::kKept);
    made("the same with the launch's start written as nought", false, Record::kKept, {{kStart, "0"}});
    made("the same from a nanosecond into the recording: made again", false, Record::kPrepares, {{kStart, "1"}});
    made("a start with something behind its number is nought", false, Record::kKept, {{kStart, "1x"}});
    made("a start that is empty is nought", false, Record::kKept, {{kStart, ""}});
    made("the start written last counts: nought", false, Record::kKept, {{kStart, "1"}, {kStart, "0"}});
    made("the start written last counts: a nanosecond", false, Record::kPrepares, {{kStart, "0"}, {kStart, "1"}});
    made(
        "another private setting of the stitcher's is no start",
        false,
        Record::kKept,
        {{kStart, "0"}, {"emit-frame-pair-meta", "1"}});
    set_render_playback_realtime(TRUE, TRUE);
    made("a graph that calibrates and is made again, with the cropper in it", true, Record::kPrepares);
    set_render_playback_realtime(FALSE, FALSE);
    made("a graph that plays, with the cropper in it", true, Record::kPlays);
    made("a graph that plays, whatever its start", true, Record::kPlays, {{kStart, "1"}});
    // The wiring of a graph that prepares a calibration, with a stand-in for its stitcher: the source's first
    // event begins the watch of the stitcher's two pads, and the source's own count of the pairs that are
    // out then has the batches the stitcher took and will not hand on. The stand-in is an element with the
    // two pads that takes every batch and hands on what the test says. Once for a graph that is made again
    // and once for one that is kept (unit 24d): the kept one's count is the one that decides, at its run's
    // end, and a kept graph that counted its pictures alone would never close it.
    const auto with_a_stand_in_stitcher = [&](bool kept) {
      const std::string what = kept ? "a graph that calibrates and is kept, with a stand-in stitcher"
                                    : "a graph that prepares, with a stand-in stitcher";
      set_render_playback_realtime(FALSE, TRUE);
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      // From a nanosecond into the recording the graph is made again; from its beginning it is kept.
      if (!kept)
        context->config.hmsticher_config.private_properties.push_back({kStart, "1"});
      GstElement* stitcher = gst_bin_new("stand-in-stitcher");
      gst_object_ref_sink(stitcher);
      GstPad* in = gst_pad_new("sink", GST_PAD_SINK);
      GstPad* out = gst_pad_new("src", GST_PAD_SRC);
      gst_pad_set_chain_function(
          in, +[](GstPad*, GstObject*, GstBuffer* buffer) {
            gst_buffer_unref(buffer);
            return GST_FLOW_OK;
          });
      gst_pad_set_active(in, TRUE);
      gst_pad_set_active(out, TRUE);
      gst_element_add_pad(stitcher, in);
      gst_element_add_pad(stitcher, out);
      context->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(
          hm::application::amd::calibration::RecordOfTheGraph() == (kept ? Record::kKept : Record::kPrepares),
          what + ": the record the sides are told");
      GstElement* source = hm::sources::Element(&bin);
      const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
      Expect(settings && settings->pairs_out, what + ": the source counts the pairs that are out");
      if (settings && settings->pairs_out) {
        const auto batch = [&](GstClockTime time) {
          GstBuffer* buffer = gst_buffer_new();
          GST_BUFFER_PTS(buffer) = time;
          return gst_pad_chain(in, buffer);
        };
        // A segment of time at the stand-in, as the application's mux begins one at the stitcher: a flush
        // takes it away, and the batches after one come in a new one.
        const auto begin = [&] {
          GstSegment segment;
          gst_segment_init(&segment, GST_FORMAT_TIME);
          gst_pad_send_event(in, gst_event_new_segment(&segment));
        };
        const auto flushed = [&] {
          gst_pad_send_event(in, gst_event_new_flush_start());
          gst_pad_send_event(in, gst_event_new_flush_stop(TRUE));
          begin();
        };
        const uint64_t before = settings->pairs_out();
        gst_pad_send_event(in, gst_event_new_stream_start("stand-in-batches"));
        begin();
        // Before the source's first event nothing watches the stitcher: what it takes is not counted.
        batch(0);
        flushed();
        Expect(settings->pairs_out() == before, what + ": before the source's first event the stitcher is not watched");
        // The source's first event down its pad, as its own thread sends one: the watch begins.
        GstPad* pad = gst_element_get_static_pad(source, "src");
        Expect(pad != nullptr, what + ": the source has its pad");
        if (pad) {
          gst_pad_set_active(pad, TRUE);
          gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
          batch(1 * GST_SECOND);
          batch(2 * GST_SECOND);
          Expect(
              settings->pairs_out() == before,
              what +
                  ": two batches inside the stitcher are not out: " + std::to_string(settings->pairs_out() - before));
          // A flush's end at the stitcher says of every batch inside that it will not come.
          flushed();
          Expect(
              settings->pairs_out() == before + 2,
              what + ": the two batches the stitcher took and will not hand on count as out: " +
                  std::to_string(settings->pairs_out() - before));
          // An output says of every batch inside that is older than it that it will not come, and its own
          // batch is handed on and no picture yet: what a stitcher does that calibrates with several pairs
          // and then plays, whose first output is the last pair it took.
          batch(3 * GST_SECOND);
          batch(4 * GST_SECOND);
          batch(5 * GST_SECOND);
          Expect(
              settings->pairs_out() == before + 2,
              what + ": three more batches inside the stitcher are not out: " +
                  std::to_string(settings->pairs_out() - before));
          GstBuffer* output = gst_buffer_new();
          GST_BUFFER_PTS(output) = 5 * GST_SECOND;
          gst_pad_push(out, output);
          Expect(
              settings->pairs_out() == before + 4,
              what + ": the two batches older than the stitcher's output count as out, and its own does not: " +
                  std::to_string(settings->pairs_out() - before));
          gst_pad_set_active(pad, FALSE);
          gst_object_unref(pad);
        }
      }
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
      gst_object_unref(stitcher);
      application.stage_contexts[0].clear();
      set_render_playback_realtime(FALSE, FALSE);
    };
    with_a_stand_in_stitcher(false);
    with_a_stand_in_stitcher(true);
    // The application's batch demux (unit 30m). In a graph that calibrates and is kept, on a stage whose
    // stream is the panorama, the source's first event places the hand-on of later caps at that demux
    // (LaterCaps.h): its frame's pad is then handed the size of a stitcher's second caps. In a graph that
    // plays, and on a stage with the cropper, whose demux stands behind it, nothing is placed: the pad keeps
    // what the demux made of the first caps. The demux is the batch layer's own, given events alone.
    const auto with_the_stages_demux = [&](const std::string& what, bool kept, bool cropper, bool handed) {
      set_render_playback_realtime(FALSE, kept ? TRUE : FALSE);
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      context->config.hmplaycropper_config.enable = cropper ? TRUE : FALSE;
      GstElement* demux =
          register_hstream_batch_demux() ? gst_element_factory_make("hstreambatchdemux", nullptr) : nullptr;
      Expect(demux != nullptr, what + ": the batch demux is made");
      if (demux) {
        gst_object_ref_sink(demux);
        GstPad* frame = gst_element_request_pad_simple(demux, "src_0");
        // What leaves the demux is taken and let go.
        GstPad* taker = gst_pad_new("sink", GST_PAD_SINK);
        gst_pad_set_event_function(
            taker, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
              gst_event_unref(event);
              return TRUE;
            });
        gst_pad_set_active(taker, TRUE);
        Expect(frame && gst_pad_link(frame, taker) == GST_PAD_LINK_OK, what + ": the demux's frame is taken");
        Expect(
            gst_element_set_state(demux, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE,
            what + ": the demux's pads take events");
        context->pipeline.demuxer = demux;
        NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
        SilentButForTheMux(what, [&] {
          Expect(
              create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
        });
        Expect(
            hm::application::amd::calibration::RecordOfTheGraph() == (kept ? Record::kKept : Record::kPlays),
            what + ": the record the sides are told");
        // The source's first event down its pad, as its own thread sends one.
        GstElement* source = hm::sources::Element(&bin);
        GstPad* pad = source ? gst_element_get_static_pad(source, "src") : nullptr;
        Expect(pad != nullptr, what + ": the source has its pad");
        if (pad) {
          gst_pad_set_active(pad, TRUE);
          gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
          gst_pad_set_active(pad, FALSE);
          gst_object_unref(pad);
        }
        const std::string size = FrameSizeBehindTwoCaps(demux);
        Expect(
            size == (handed ? "320x96" : "640x480"),
            what +
                (handed ? ": the demux's frame is handed the stitcher's second size: "
                        : ": the demux's frame keeps the size the demux gave it: ") +
                size);
        Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
        context->pipeline.demuxer = nullptr;
        gst_element_set_state(demux, GST_STATE_NULL);
        if (frame) {
          gst_pad_unlink(frame, taker);
          gst_element_release_request_pad(demux, frame);
          gst_object_unref(frame);
        }
        gst_object_unref(taker);
        gst_object_unref(demux);
      }
      application.stage_contexts[0].clear();
      set_render_playback_realtime(FALSE, FALSE);
    };
    with_the_stages_demux("a kept graph whose stream is the panorama", true, false, true);
    with_the_stages_demux("a kept graph with the cropper in it", true, true, false);
    with_the_stages_demux("a graph that plays, whose stream is the panorama", false, false, false);
    // The wiring of a graph that plays (unit 30c), with a stand-in for its stitcher that has the epoch's
    // property (TurnedTestStitcher.h): the source's first event begins the count at the stitcher's pads and,
    // behind it, the watch of the stitcher's turns, which is the run's from then on. The source's count of
    // the pairs that are out has the batches the stitcher will not hand on from the first epoch that carried
    // an authorization, and none before it; a bounded run's pairs are answered less those batches; a seek is
    // not taken while a turn is pending; a seek's new source finds the watch standing, with the pairs the
    // run dropped; and the watch ends with the pipeline.
    {
      namespace turned = hm::application::amd::turned;
      using turned_test::Epoch;
      using turned_test::Frame;
      using turned_test::OutputOf;
      const std::string what = "a graph that plays, with a stand-in stitcher";
      set_render_playback_realtime(FALSE, FALSE);
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      auto* stand = reinterpret_cast<turned_test::Stand*>(
          gst_object_ref_sink(g_object_new(turned_test::stand_get_type(), nullptr)));
      GstElement* stitcher = GST_ELEMENT(stand);
      // What leaves the stand-in is taken and let go.
      GstPad* taker = gst_pad_new("sink", GST_PAD_SINK);
      gst_pad_set_chain_function(
          taker, +[](GstPad*, GstObject*, GstBuffer* buffer) {
            gst_buffer_unref(buffer);
            return GST_FLOW_OK;
          });
      gst_pad_set_event_function(
          taker, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
            gst_event_unref(event);
            return TRUE;
          });
      gst_pad_set_active(taker, TRUE);
      Expect(gst_pad_link(stand->src, taker) == GST_PAD_LINK_OK, what + ": the stand-in's output is taken");
      Expect(
          gst_element_set_state(stitcher, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          what + ": the stand-in plays");
      context->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(hm::application::amd::calibration::RecordOfTheGraph() == Record::kPlays, what + ": the graph plays");
      Expect(set_uri_playlist_frame_limit(&bin, 100), what + ": the run is bounded at a hundred pairs");
      const auto bound = [&] {
        guint64 frames = 0;
        const auto state = uri_playlist_frame_limit_state(&bin, &frames);
        return state == URI_PLAYLIST_FRAMES_PENDING ? frames : G_MAXUINT64;
      };
      GstElement* pipeline = gst_pipeline_new(nullptr);
      Expect(gst_bin_add(GST_BIN(pipeline), hm::sources::Element(&bin)), what + ": the pipeline takes the source");
      const auto pairs_out = [&] {
        GstElement* source = hm::sources::Element(&bin);
        const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
        return settings && settings->pairs_out ? settings->pairs_out() : G_MAXUINT64;
      };
      const auto batch = [&](GstClockTime time, const turned::Output* output = nullptr) {
        GstBuffer* buffer = Frame(output);
        GST_BUFFER_PTS(buffer) = time;
        return gst_pad_chain(stand->sink, buffer);
      };
      const auto begin = [&] {
        GstSegment segment;
        gst_segment_init(&segment, GST_FORMAT_TIME);
        gst_pad_send_event(stand->sink, gst_event_new_segment(&segment));
      };
      const auto first_event = [&] {
        GstPad* pad = gst_element_get_static_pad(hm::sources::Element(&bin), "src");
        gst_pad_set_active(pad, TRUE);
        gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
        gst_pad_set_active(pad, FALSE);
        gst_object_unref(pad);
      };
      // The sinks' question of a seek, under the sink that discards or under `type`: its answer and its line.
      const auto seek_taken = [&](NvDsSinkType type = NV_DS_SINK_FAKE) {
        bool taken = false;
        const std::string said = Says(what, [&] { taken = sink_type_admits_seek(type, FALSE); });
        return std::pair<bool, std::string>(taken, said);
      };
      const uint64_t before = pairs_out();
      Expect(before == hm::application::amd::run::PicturesOut(), what + ": the source counts the pictures");
      Expect(!turned::OfTheRun(), what + ": before the source's first event the run has no watch");
      gst_pad_send_event(stand->sink, gst_event_new_stream_start("stand-in-batches"));
      begin();
      first_event();
      const auto watch = turned::OfTheRun();
      Expect(watch != nullptr, what + ": the source's first event begins the watch, which is the run's");
      Expect(bound() == 100, what + ": the bound as it was given");
      // The stitcher's element answers an epoch from the start, its typed rotation under no authorization:
      // that is the output the graph begins on, and a seek is taken before the stitcher's first frame.
      Expect(
          watch && !watch->Pending() && seek_taken().first,
          what + ": nothing is turned at the graph's start, and a seek is taken before the first frame");
      if (watch) {
        // Before an epoch that carries an authorization: a batch the stitcher loses is not out.
        const turned::Output launched{OutputOf(0), ""};
        stand->drops = TRUE;
        batch(1 * GST_SECOND);
        stand->drops = FALSE;
        batch(2 * GST_SECOND, &launched);
        Expect(
            pairs_out() == before && bound() == 100 && watch->Dropped() == 0,
            what + ": a batch the stitcher loses before a turn is not counted as out");
        Expect(seek_taken().first, what + ": a seek is taken while nothing is turned");
        // The stitcher is given an epoch of another output: a turn is pending, and no seek is taken.
        g_object_set(stitcher, "stitched-output-epoch", Epoch(5, "first").c_str(), nullptr);
        Expect(watch->Pending(), what + ": an epoch of another output is a turn that is pending");
        // The sinks' side asks the run's watch (this reason has a line of its own, as each of the question's
        // has): under the sink that discards and under a render sink. A sink no seek runs under answers for
        // itself, and says nothing of the turn. The sides' own test starts no GStreamer and has no stitcher
        // to watch, so the row is here.
        const std::string turning =
            "A seek is not taken while the stitched output is being turned: the turned output's first frame has not "
            "left the stitcher\n";
        for (const NvDsSinkType type : {NV_DS_SINK_FAKE, NV_DS_SINK_RENDER_EGL}) {
          const auto refused = seek_taken(type);
          Expect(
              !refused.first && refused.second == turning,
              what + ": no seek while the turn is pending, with its line: " + refused.second);
        }
        const auto archive = seek_taken(NV_DS_SINK_ENCODE_FILE);
        Expect(
            !archive.first && archive.second.empty(),
            what + ": an archive's answer while a turn is pending says nothing of it: " + archive.second);
        // A frame of the output the run was on leaves: the turn is still pending.
        batch(2500 * GST_MSECOND, &launched);
        Expect(
            watch->Pending() && seek_taken().second == turning,
            what + ": a frame of the output the run leaves does not end the turn");
        // Its publication is superseded: the stitcher passes two batches over, and the newer epoch's first
        // frame leaves. The two count as out, and the bound is answered less them.
        stand->drops = TRUE;
        batch(3 * GST_SECOND);
        batch(4 * GST_SECOND);
        stand->drops = FALSE;
        g_object_set(stitcher, "stitched-output-epoch", Epoch(7, "second").c_str(), nullptr);
        const turned::Output second{OutputOf(7), "second"};
        batch(5 * GST_SECOND, &second);
        Expect(
            pairs_out() == before + 2,
            what + ": the batches a turn made the stitcher pass over count as out: " +
                std::to_string(pairs_out() - before));
        Expect(bound() == 98, what + ": the bounded run's pairs are answered less them: " + std::to_string(bound()));
        Expect(
            !watch->Pending() && watch->Dropped() == 2 &&
                watch->DroppedRecord() == "HSTREAM_AMD_ROTATION status=dropped pairs=2",
            what + ": the turned output's first frame ends the turn, and the run has its dropped pairs: " +
                watch->DroppedRecord());
        Expect(seek_taken().first, what + ": a seek is taken again");
        // A seek: the flush's two events at the stitcher, and a new source in the old one's place. The watch
        // stands, the run keeps its dropped pairs, and the new source's count begins again.
        gst_pad_send_event(stand->sink, gst_event_new_flush_start());
        gst_pad_send_event(stand->sink, gst_event_new_flush_stop(TRUE));
        begin();
        Silent(what + ": the source goes for a seek", [&] {
          Expect(hm::sources::SeekRemove(&bin, pipeline), what + ": the source is taken out for a seek");
        });
        SilentButForTheMux(what + ": a seek's source", [&] {
          Expect(
              hm::sources::SeekCreate(&bin, pipeline, 2, context->config.multi_source_config),
              what + ": a seek's source is made");
        });
        Expect(turned::OfTheRun() == watch, what + ": a seek's source finds the stitcher's watch standing");
        Expect(
            pairs_out() == hm::application::amd::run::PicturesOut() && watch->Dropped() == 2,
            what + ": the new source's count begins again, and the run keeps what it dropped");
        // A bound given to the seek's source is answered less what the stitcher passes over behind the seek
        // alone: the pairs the run dropped before it were the pairs of the source the seek replaced.
        Expect(set_uri_playlist_frame_limit(&bin, 100), what + ": the seek's source is bounded at a hundred pairs");
        Expect(
            bound() == 100,
            what + ": the seek's source's bound is answered whole while nothing is passed over behind the seek: " +
                std::to_string(bound()));
        first_event();
        Expect(turned::OfTheRun() == watch, what + ": the new source's first event makes no second watch");
        // The new source counts with the watch it found: a batch the stitcher passes over behind the seek,
        // under a third turn, is out for it.
        g_object_set(stitcher, "stitched-output-epoch", Epoch(9, "third").c_str(), nullptr);
        stand->drops = TRUE;
        batch(6 * GST_SECOND);
        stand->drops = FALSE;
        const turned::Output third{OutputOf(9), "third"};
        batch(7 * GST_SECOND, &third);
        Expect(
            pairs_out() == hm::application::amd::run::PicturesOut() + 1 && watch->Dropped() == 3,
            what + ": a batch passed over behind the seek counts for the new source: " +
                std::to_string(pairs_out() - hm::application::amd::run::PicturesOut()));
        Expect(
            bound() == 99,
            what + ": the seek's source's bound is answered less the batch passed over behind the seek alone: " +
                std::to_string(bound()));
        // The run's last record has the dropped pairs before it.
        const std::string records = Written(STDOUT_FILENO, [] {
          hm::application::amd::run::EndOut();
          destroy_sink_bin();
        });
        Expect(
            records.rfind("HSTREAM_AMD_ROTATION status=dropped pairs=3\nHSTREAM_AMD_COMPLETE frames=", 0) == 0,
            what + ": the last record with the dropped pairs before it: " + records);
      }
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      Expect(!turned::OfTheRun(), what + ": the watch ends with the pipeline's sources");
      gst_object_unref(pipeline);
      context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
      gst_element_set_state(stitcher, GST_STATE_NULL);
      gst_object_unref(taker);
      gst_object_unref(stitcher);
      application.stage_contexts[0].clear();
    }
    // The same wiring in a run that replays a recording (the context holds the replay): the watch is told the
    // angle the launch's stitcher applies, which is not the element's typed rotation where that is a float's
    // widening, and an epoch of another angle is given back and ends the run by name. The recording is the
    // replay reader's own fixture.
    {
      namespace turned = hm::application::amd::turned;
      using turned_test::Epoch;
      const std::string what = "a graph that replays, with a stand-in stitcher";
      set_render_playback_realtime(FALSE, FALSE);
      const fs::path directory = games / "turned-under-a-replay";
      fs::create_directories(directory);
      YAML::Node configuration = hm::recording::testing::Configuration();
      hm::recording::testing::Fixture(directory / "recording.db", configuration);
      const auto replay = hm::recording::TelemetryReplay::Open(
          {{hm::recording::ReplayMode::kTracks, "recording.db", "run"},
           directory,
           "game",
           configuration,
           1000000000,
           {}});
      Expect(replay.ok(), what + ": the fixture's recording opens: " + replay.status().ToString());
      const auto context = Context(games, "refused", chapters);
      if (replay.ok())
        context->telemetry_replay = *replay;
      application.stage_contexts[0] = {context};
      auto* stand = reinterpret_cast<turned_test::Stand*>(
          gst_object_ref_sink(g_object_new(turned_test::stand_get_type(), nullptr)));
      GstElement* stitcher = GST_ELEMENT(stand);
      // The launch's angle is a tenth of a degree: the pipeline's configuration holds that float, and the
      // bin gives the element the float, widened.
      context->config.hmsticher_config.post_stitch_rotate_degrees = 0.1f;
      const double typed = static_cast<double>(0.1f);
      g_object_set(stitcher, "post-stitch-rotate-degrees", typed, nullptr);
      GstBus* bus = gst_bus_new();
      gst_element_set_bus(stitcher, bus);
      // What leaves the stand-in is taken and let go.
      GstPad* taker = gst_pad_new("sink", GST_PAD_SINK);
      gst_pad_set_chain_function(
          taker, +[](GstPad*, GstObject*, GstBuffer* buffer) {
            gst_buffer_unref(buffer);
            return GST_FLOW_OK;
          });
      gst_pad_set_event_function(
          taker, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
            gst_event_unref(event);
            return TRUE;
          });
      gst_pad_set_active(taker, TRUE);
      Expect(gst_pad_link(stand->src, taker) == GST_PAD_LINK_OK, what + ": the stand-in's output is taken");
      Expect(
          gst_element_set_state(stitcher, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          what + ": the stand-in plays");
      context->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      GstElement* pipeline = gst_pipeline_new(nullptr);
      Expect(gst_bin_add(GST_BIN(pipeline), hm::sources::Element(&bin)), what + ": the pipeline takes the source");
      GstPad* pad = gst_element_get_static_pad(hm::sources::Element(&bin), "src");
      gst_pad_set_active(pad, TRUE);
      gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
      const auto watch = turned::OfTheRun();
      Expect(watch != nullptr, what + ": the source's first event begins the watch");
      const auto has = [&] {
        gchar* text = nullptr;
        g_object_get(stitcher, "stitched-output-epoch", &text, nullptr);
        const std::string value = text ? text : "";
        g_free(text);
        return value;
      };
      Expect(typed != 0.1 && has() == Epoch(typed, ""), what + ": the element answers its typed rotation: " + has());
      // A frame of the launch's output leaves the stitcher: the output is of the angle the stitcher applies.
      {
        gst_pad_send_event(stand->sink, gst_event_new_stream_start("stand-in-batches"));
        GstSegment segment;
        gst_segment_init(&segment, GST_FORMAT_TIME);
        gst_pad_send_event(stand->sink, gst_event_new_segment(&segment));
        const turned::Output launched{turned_test::OutputOf(0.1), ""};
        GstBuffer* buffer = turned_test::Frame(&launched);
        GST_BUFFER_PTS(buffer) = GST_SECOND;
        Expect(gst_pad_chain(stand->sink, buffer) == GST_FLOW_OK, what + ": a frame leaves the stand-in");
      }
      // The angle the stitcher applies, sent again, is the recording's own output.
      g_object_set(stitcher, "stitched-output-epoch", Epoch(0.1, "").c_str(), nullptr);
      GstMessage* none = gst_bus_timed_pop_filtered(bus, 200 * GST_MSECOND, GST_MESSAGE_ERROR);
      Expect(none == nullptr && has() == Epoch(0.1, ""), what + ": the recording's own angle is taken");
      if (none)
        gst_message_unref(none);
      Expect(watch && !watch->Pending(), what + ": and is the output the run is on");
      // Another angle: the stitcher has the epoch it had again, and the run ends by name.
      g_object_set(stitcher, "stitched-output-epoch", Epoch(5, "turn").c_str(), nullptr);
      Expect(has() == Epoch(0.1, ""), what + ": a turn is given back: " + has());
      Expect(watch && !watch->Pending(), what + ": and is not pending");
      GstMessage* message = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR);
      Expect(message != nullptr, what + ": a turn ends the run with the stitcher's error");
      if (message) {
        GError* error = nullptr;
        gst_message_parse_error(message, &error, nullptr);
        Expect(
            GST_MESSAGE_SRC(message) == GST_OBJECT(stitcher) && error &&
                std::string(error->message) == turned::TurnedOutput::kTurnedUnderAReplay,
            what + ": in the launcher's words: " + (error ? error->message : "no error"));
        g_clear_error(&error);
        gst_message_unref(message);
      }
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      Expect(!turned::OfTheRun(), what + ": the watch ends with the pipeline's sources");
      gst_object_unref(pipeline);
      context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
      gst_element_set_state(stitcher, GST_STATE_NULL);
      gst_element_set_bus(stitcher, nullptr);
      gst_object_unref(bus);
      gst_object_unref(taker);
      gst_object_unref(stitcher);
      application.stage_contexts[0].clear();
    }
    // A run that replays whose stitcher was given an epoch of another angle BEFORE its source's first event,
    // a command that waited while the graph was made: the watch begins behind that epoch. The angle the
    // recording is replayed at is the one the launch gave its stitcher, not the element's typed rotation,
    // which the epoch's set has written over: the watch gives the launch's angle back and ends the run by
    // name, as for a turn it saw.
    {
      namespace turned = hm::application::amd::turned;
      using turned_test::Epoch;
      const std::string what = "a graph that replays, turned before its watch begins";
      set_render_playback_realtime(FALSE, FALSE);
      const fs::path directory = games / "turned-before-the-watch";
      fs::create_directories(directory);
      YAML::Node configuration = hm::recording::testing::Configuration();
      hm::recording::testing::Fixture(directory / "recording.db", configuration);
      const auto replay = hm::recording::TelemetryReplay::Open(
          {{hm::recording::ReplayMode::kTracks, "recording.db", "run"},
           directory,
           "game",
           configuration,
           1000000000,
           {}});
      Expect(replay.ok(), what + ": the fixture's recording opens: " + replay.status().ToString());
      const auto context = Context(games, "refused", chapters);
      if (replay.ok())
        context->telemetry_replay = *replay;
      application.stage_contexts[0] = {context};
      auto* stand = reinterpret_cast<turned_test::Stand*>(
          gst_object_ref_sink(g_object_new(turned_test::stand_get_type(), nullptr)));
      GstElement* stitcher = GST_ELEMENT(stand);
      context->config.hmsticher_config.post_stitch_rotate_degrees = 0.1f;
      g_object_set(stitcher, "post-stitch-rotate-degrees", static_cast<double>(0.1f), nullptr);
      GstBus* bus = gst_bus_new();
      gst_element_set_bus(stitcher, bus);
      Expect(
          gst_element_set_state(stitcher, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          what + ": the stand-in plays");
      context->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      GstElement* pipeline = gst_pipeline_new(nullptr);
      Expect(gst_bin_add(GST_BIN(pipeline), hm::sources::Element(&bin)), what + ": the pipeline takes the source");
      const auto has = [&] {
        gchar* text = nullptr;
        g_object_get(stitcher, "stitched-output-epoch", &text, nullptr);
        const std::string value = text ? text : "";
        g_free(text);
        return value;
      };
      // No event has left the source: nothing watches the stitcher, and the turn's epoch stands.
      Expect(!turned::OfTheRun(), what + ": nothing watches the stitcher before the source's first event");
      g_object_set(stitcher, "stitched-output-epoch", Epoch(5, "turn").c_str(), nullptr);
      Expect(has() == Epoch(5, "turn"), what + ": the stitcher has the turn's epoch: " + has());
      GstPad* pad = gst_element_get_static_pad(hm::sources::Element(&bin), "src");
      gst_pad_set_active(pad, TRUE);
      gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
      const auto watch = turned::OfTheRun();
      Expect(watch != nullptr, what + ": the source's first event begins the watch");
      Expect(has() == Epoch(0.1, ""), what + ": the watch gives the launch's angle back: " + has());
      Expect(watch && !watch->Pending(), what + ": and no turn is pending");
      GstMessage* message = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR);
      Expect(message != nullptr, what + ": the run is ended with the stitcher's error");
      if (message) {
        GError* error = nullptr;
        gst_message_parse_error(message, &error, nullptr);
        Expect(
            error && std::string(error->message) == turned::TurnedOutput::kTurnedUnderAReplay,
            what + ": in the launcher's words: " + (error ? error->message : "no error"));
        g_clear_error(&error);
        gst_message_unref(message);
      }
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      gst_object_unref(pipeline);
      context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
      gst_element_set_state(stitcher, GST_STATE_NULL);
      gst_element_set_bus(stitcher, nullptr);
      gst_object_unref(bus);
      gst_object_unref(stitcher);
      application.stage_contexts[0].clear();
    }
    // A graph that prepares a calibration whose reference does not read: no source is made for it, in the
    // reference's reader's words.
    set_render_playback_realtime(FALSE, TRUE);
    refused(
        "a graph that calibrates, with a reference that is a list",
        [](HmApp& app) {
          YAML::Node(app.configurator().config())["stitching"]["stitch_frame_time"] = YAML::Load("[1]");
        },
        "The cameras' source could not be made: stitching.stitch_frame_time must be a scalar HH:MM:SS or "
        "HH:MM:SS.mmm value (create_multi_source_bin)\n");
    set_render_playback_realtime(FALSE, FALSE);
  }
  // A player scan's graph (unit 31f): the graph of a launch that prepares nothing and whose pipeline is a
  // scan's, as the application's own shaping of a scan's line leaves the context's document. Its sources are
  // made as any other's. Its pictures are counted and none is said. And the source's own count of the pairs
  // that are out has the pictures the scan's gate took out at the detector, from the source's first event on.
  {
    using hm::application::amd::calibration::Record;
    namespace scan = hm::application::amd::scan;
    set_render_playback_realtime(FALSE, FALSE);
    // The pipeline of a context's document as a structural file gives Program's: the stitcher and each of
    // Program's stages on, a sink that writes an archive and one that discards.
    const auto programs = [](HmApp& app) {
      YAML::Node pipeline = YAML::Node(app.configurator().config())["pipeline"];
      for (const char* stage :
           {"hmstitcher", "primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        pipeline[stage]["enable"] = 1;
      pipeline["sink0"] = YAML::Load("{enable: 1, type: 4}");
      pipeline["sink1"] = YAML::Load("{enable: 1, type: 1}");
      return pipeline;
    };
    // The application's own shaping of a scan's line, on the context's document.
    const auto scans = [&](HmApp& app) {
      YAML::Node pipeline = programs(app);
      hm::pipeline_internal::configure_stitching_player_scan_pipeline(pipeline);
      return pipeline;
    };
    const auto made = [&](const std::string& what, const std::function<void(HmApp&)>& shape, Record record) {
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      shape(*context);
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(hm::application::amd::calibration::RecordOfTheGraph() == record, what + ": the record the sides are told");
      const std::string said = Written(STDOUT_FILENO, [] { hm::application::amd::run::PictureOut(0); });
      Expect(
          said ==
              (hm::application::amd::calibration::SaysPictures(record) ? "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"
                                                                       : ""),
          what + ": a picture's record: " + said);
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      application.stage_contexts[0].clear();
    };
    made("Program's pipeline", [&](HmApp& app) { programs(app); }, Record::kPlays);
    made("a scan's pipeline, by the application's own shaping", [&](HmApp& app) { scans(app); }, Record::kScans);
    // The mark is the document's, whoever wrote it: Program's stages with the tracker, the play tracker and
    // the cropper off, the mask required and one sink that discards are a scan's to the sides. No line the
    // start-up opens comes to that but a scan's: the AMD launcher's admission refuses Program without one of
    // its stages, and the start-up asks it (TheLaunchTheStartUpOpens has the row).
    made(
        "the same marks, written by hand",
        [&](HmApp& app) {
          YAML::Node pipeline = programs(app);
          for (const char* stage : {"tracker", "ds-playtracker", "hmplaycropper"})
            pipeline[stage]["enable"] = 0;
          pipeline["ds-fieldmask"]["require-existing-mask"] = 1;
          pipeline["sink0"]["enable"] = 0;
        },
        Record::kScans);
    made(
        "a scan's pipeline with the tracker on again",
        [&](HmApp& app) { scans(app)["tracker"]["enable"] = 1; },
        Record::kPlays);
    made(
        "a scan's pipeline whose mask does not require the saved one",
        [&](HmApp& app) { scans(app)["ds-fieldmask"]["require-existing-mask"] = 0; },
        Record::kPlays);
    // A graph that prepares a calibration is none of a scan's, whatever its pipeline: the application ends a
    // scan of a game it would have to calibrate before it makes a graph.
    set_render_playback_realtime(FALSE, TRUE);
    made("a scan's pipeline in a graph that prepares a calibration", [&](HmApp& app) { scans(app); }, Record::kKept);
    set_render_playback_realtime(FALSE, FALSE);

    // The wiring of a scan's graph, with a stand-in for its detector's bin: the scan begins its count at the
    // bin once the graph is built, the source's first event finds it there, and the source's own count of the
    // pairs that are out then has the pictures the gate took out, each from the return of the push that gave
    // the bin the picture. A sample, which the bin hands on, is out where it is a picture at the sinks.
    {
      const std::string what = "a scan's graph, with a stand-in detector";
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      scans(*context);
      scan::StandInDetector detector("stand-in-pictures");
      context->pipeline.common_elements.primary_gie_bin.bin = detector.bin;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(hm::application::amd::calibration::RecordOfTheGraph() == Record::kScans, what + ": the graph is a scan's");
      GstElement* source = hm::sources::Element(&bin);
      const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
      Expect(settings && settings->pairs_out, what + ": the source counts the pairs that are out");
      if (settings && settings->pairs_out) {
        const uint64_t before = settings->pairs_out();
        // The scan's own step, where it asks for the graph's elements: the count begins at the bin.
        const auto gate = scan::GatedPairs::Begin(detector.bin);
        Expect(gate.ok(), what + ": the count begins at the detector's bin: " + gate.status().ToString());
        detector.Begin();
        // Before the source's first event the source has not found the count: a picture the gate takes out
        // is counted at the bin, and is not out to the source yet.
        detector.Give(0, false);
        Expect(
            gate.ok() && gate->NotHandedOn() == 1 && settings->pairs_out() == before,
            what + ": before the source's first event the count is not the source's");
        // The source's first event down its pad, as its own thread sends one: the count is found, with what
        // it holds.
        GstPad* pad = gst_element_get_static_pad(source, "src");
        Expect(pad != nullptr, what + ": the source has its pad");
        if (pad) {
          gst_pad_set_active(pad, TRUE);
          gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
          Expect(
              settings->pairs_out() == before + 1,
              what + ": the picture the gate took out is out: " + std::to_string(settings->pairs_out() - before));
          detector.Give(1 * GST_SECOND, false);
          detector.Give(2 * GST_SECOND, false);
          Expect(
              settings->pairs_out() == before + 3,
              what + ": each picture the gate takes out is out when its push returns: " +
                  std::to_string(settings->pairs_out() - before));
          // A sample is handed on: it is not out at the detector.
          detector.Give(3 * GST_SECOND, true);
          Expect(
              gate.ok() && gate->HandedOn() == 1 && settings->pairs_out() == before + 3,
              what + ": a sample the bin hands on is not out there: " + std::to_string(settings->pairs_out() - before));
          // It is out as a picture at the sinks, which is counted and not said.
          const std::string said = Written(STDOUT_FILENO, [] { hm::application::amd::run::PictureOut(0); });
          Expect(
              said.empty() && settings->pairs_out() == before + 4,
              what + ": and is out as a picture at the sinks, with nothing said: " + said);
          gst_pad_set_active(pad, FALSE);
          gst_object_unref(pad);
        }
      }
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      context->pipeline.common_elements.primary_gie_bin.bin = nullptr;
      application.stage_contexts[0].clear();
    }
    // A scan's graph whose detector's bin has no count: nothing is added to the pictures at its sinks,
    // whatever the bin lets go. No scan leaves one so: it begins the count before anything flows.
    {
      const std::string what = "a scan's graph whose count was not begun";
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      scans(*context);
      scan::StandInDetector detector("stand-in-uncounted");
      context->pipeline.common_elements.primary_gie_bin.bin = detector.bin;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      GstElement* source = hm::sources::Element(&bin);
      const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
      GstPad* pad = source ? gst_element_get_static_pad(source, "src") : nullptr;
      Expect(settings && settings->pairs_out && pad, what + ": the source counts the pairs that are out");
      if (settings && settings->pairs_out && pad) {
        const uint64_t before = settings->pairs_out();
        detector.Begin();
        gst_pad_set_active(pad, TRUE);
        gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
        detector.Give(0, false);
        Expect(settings->pairs_out() == before, what + ": a picture its bin lets go is not out");
        gst_pad_set_active(pad, FALSE);
      }
      if (pad)
        gst_object_unref(pad);
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      context->pipeline.common_elements.primary_gie_bin.bin = nullptr;
      application.stage_contexts[0].clear();
    }
    // What the two graphs of unit 31f get of the stitcher's watch (unit 30c), each with the stand-in stitcher
    // that has the epoch's property (TurnedTestStitcher.h). A scan's graph gets nothing: the source's first
    // event begins no watch, and nothing counts at the stitcher's pads, whatever the stitcher does with a
    // batch; a scan's count is at its detector's bin. A graph that only retains a frame plan's frames is one
    // that prepares: the count at the stitcher's pads, which it needs, because its stitcher takes the pairs
    // and hands none on, and behind it the watch, which counts nothing there, because no epoch under an
    // authorization is given to such a graph.
    for (const bool retains : {false, true}) {
      namespace turned = hm::application::amd::turned;
      const std::string what = retains ? "a graph that only retains a plan's frames, with a stand-in stitcher"
                                       : "a scan's graph, with a stand-in stitcher";
      set_render_playback_realtime(FALSE, retains ? TRUE : FALSE);
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      if (retains)
        programs(*context)["hmstitcher"]["private-properties"]["materialize-selected-frames-only"] = 1;
      else
        scans(*context);
      auto* stand = reinterpret_cast<turned_test::Stand*>(
          gst_object_ref_sink(g_object_new(turned_test::stand_get_type(), nullptr)));
      GstElement* stitcher = GST_ELEMENT(stand);
      Expect(
          gst_element_set_state(stitcher, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          what + ": the stand-in plays");
      context->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      SilentButForTheMux(what, [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the sources are made");
      });
      Expect(
          hm::application::amd::calibration::RecordOfTheGraph() == (retains ? Record::kPrepares : Record::kScans),
          what + ": the record the sides are told");
      GstElement* source = hm::sources::Element(&bin);
      const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
      GstPad* pad = source ? gst_element_get_static_pad(source, "src") : nullptr;
      Expect(settings && settings->pairs_out && pad, what + ": the source counts the pairs that are out");
      if (settings && settings->pairs_out && pad) {
        const auto begin = [&] {
          GstSegment segment;
          gst_segment_init(&segment, GST_FORMAT_TIME);
          gst_pad_send_event(stand->sink, gst_event_new_segment(&segment));
        };
        const uint64_t before = settings->pairs_out();
        gst_pad_send_event(stand->sink, gst_event_new_stream_start("stand-in-batches"));
        begin();
        gst_pad_set_active(pad, TRUE);
        gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
        const auto watch = turned::OfTheRun();
        // Two batches the stitcher takes and does not hand on, and a flush's end, which says of every batch
        // inside that it will not come.
        stand->drops = TRUE;
        for (const GstClockTime time : {1 * GST_SECOND, 2 * GST_SECOND}) {
          GstBuffer* buffer = turned_test::Frame(nullptr);
          GST_BUFFER_PTS(buffer) = time;
          gst_pad_chain(stand->sink, buffer);
        }
        gst_pad_send_event(stand->sink, gst_event_new_flush_start());
        gst_pad_send_event(stand->sink, gst_event_new_flush_stop(TRUE));
        begin();
        stand->drops = FALSE;
        if (retains) {
          Expect(watch != nullptr, what + ": the source's first event begins the watch behind the count");
          Expect(
              settings->pairs_out() == before + 2,
              what + ": the two batches the stitcher took and will not hand on count as out, at its pads: " +
                  std::to_string(settings->pairs_out() - before));
          Expect(
              watch && !watch->Pending() && watch->Dropped() == 0,
              what + ": and the watch counts nothing: no epoch under an authorization was given");
        } else {
          Expect(!watch, what + ": the source's first event begins no watch of the stitcher's turns");
          Expect(
              settings->pairs_out() == before,
              what + ": and nothing counts at the stitcher's pads: " + std::to_string(settings->pairs_out() - before));
        }
        gst_pad_set_active(pad, FALSE);
      }
      if (pad)
        gst_object_unref(pad);
      Silent(what + ": the sources go", [&] { release_uri_playlist_generation_state(&bin); });
      Expect(!turned::OfTheRun(), what + ": no watch is left when the pipeline's sources are gone");
      context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
      gst_element_set_state(stitcher, GST_STATE_NULL);
      gst_object_unref(stitcher);
      application.stage_contexts[0].clear();
      set_render_playback_realtime(FALSE, FALSE);
    }
  }
  const std::string could_not = "The cameras' source could not be made: ";
  refused(
      "a pair rate that is not the cameras'",
      [](HmApp& app) { app.config.multi_source_config[0].camera_fps_n = 50; },
      could_not +
          "The sources are configured for 50/1 pairs a second, and the cameras deliver 25/1 "
          "(create_multi_source_bin)\n");
  refused(
      "a precision that is no switch",
      [](HmApp& app) { app.config.hmsticher_config.plugin_properties.push_back({"high_bit_depth", "perhaps"}); },
      could_not + "hmstitcher.properties.high-bit-depth is neither on nor off: perhaps (create_multi_source_bin)\n");
  refused(
      "a precision with a blank inside its word",
      [](HmApp& app) { app.config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", "tr ue"}); },
      could_not + "hmstitcher.properties.high-bit-depth is neither on nor off: tr ue (create_multi_source_bin)\n");
  refused(
      "a precision that is blanks alone",
      [](HmApp& app) { app.config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", " "}); },
      could_not + "hmstitcher.properties.high-bit-depth is neither on nor off:   (create_multi_source_bin)\n");
  {
    // A chapter that is not there: the reader of its header says which.
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[1].uri_list);
    context->config.multi_source_config[1].uri_list = g_strdup("file:///no/such/chapter.mp4");
    gboolean made = TRUE;
    const std::string said = Says("a missing chapter", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    Expect(
        !made && said.rfind(could_not, 0) == 0 && said.find("/no/such/chapter.mp4") != std::string::npos &&
            said.size() > 26 && said.compare(said.size() - 27, 27, " (create_multi_source_bin)\n") == 0,
        "a missing chapter: " + said);
    application.stage_contexts[0].clear();
  }
  {
    // An entry written as a URI whose escapes are none: it names the path as it is, and the reader of the
    // chapter's header says that path.
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[0].uri_list);
    context->config.multi_source_config[0].uri_list = g_strdup("file:///no/such/cha%zzpter.mp4");
    gboolean made = TRUE;
    const std::string said = Says("an entry whose escapes are none", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    Expect(
        !made && said.rfind(could_not, 0) == 0 && said.find("/no/such/cha%zzpter.mp4") != std::string::npos,
        "an entry whose escapes are none is the path as it is: " + said);
    application.stage_contexts[0].clear();
  }
  {
    // A chapter whose header gives a camera's format and is no MP4 header: a Matroska file of H.264. The MP4
    // header's reader says so, with the file's name.
    const fs::path matroska = games / "right.mkv";
    WriteH264Camera(matroska, 256, 128, 50, 16, "matroskamux");
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[1].uri_list);
    context->config.multi_source_config[1].uri_list = g_strdup(("file://" + matroska.string()).c_str());
    gboolean made = TRUE;
    const std::string said = Says("a chapter that is no MP4", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    // FFmpeg's reader may say a line of its own first: the side's sentence is the last line.
    const std::string sentence = said.size() > 1 ? said.substr(said.rfind('\n', said.size() - 2) + 1) : said;
    const std::string begins = could_not + "Cannot read MP4 metadata: " + matroska.string() + ": ";
    Expect(
        !made && sentence.rfind(begins, 0) == 0 && sentence.size() > 26 &&
            sentence.compare(sentence.size() - 27, 27, " (create_multi_source_bin)\n") == 0,
        "a chapter that is no MP4: " + said);
    const NvDsSrcParentBin none{};
    Expect(
        std::memcmp(&context->pipeline.multi_src_bin, &none, sizeof none) == 0,
        "a chapter that is no MP4: the bin is as it was");
    application.stage_contexts[0].clear();
    fs::remove(matroska);
  }
  {
    // A game whose `runtime.amd` names an import mode that is none: the reader's settings are not resolved,
    // and the resolver's words say which.
    const auto context = Context(games, "refused-settings", chapters, "runtime:\n  amd:\n    va_import: sometimes\n");
    application.stage_contexts[0] = {context};
    gboolean made = TRUE;
    const std::string said = Says("an import mode that is none", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    Expect(
        !made &&
            said ==
                could_not + "runtime.amd.va_import must be kept, kept-checked or per-use (create_multi_source_bin)\n",
        "an import mode that is none: " + said);
    application.stage_contexts[0].clear();
    fs::remove(games / "refused-settings" / "_hockeymon" / "config.yaml");
  }
  // A GStreamer that lacks what the cameras need: no source is made, the requirement's own words are said
  // with the builder's name, and the bin is as it was. The registry gets back what was taken out.
  {
    const auto lacking = [&](const std::string& what,
                             const std::function<void(const std::function<void()>&)>& without,
                             const std::string& begins,
                             const std::string& ends,
                             bool mux_made = false) {
      const auto context = Context(games, "refused", chapters);
      application.stage_contexts[0] = {context};
      NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
      gboolean made = TRUE;
      std::string said;
      without([&] {
        const auto make = [&] { made = create_multi_source_bin(2, context->config.multi_source_config, &bin); };
        said = mux_made ? SaysBesideTheMux(what, make) : Says(what, make);
      });
      Expect(!made, what + ": no source is made");
      Expect(
          said.rfind(could_not + begins, 0) == 0 && said.size() >= ends.size() &&
              said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
          what + ": " + said);
      const NvDsSrcParentBin none{};
      Expect(std::memcmp(&bin, &none, sizeof bin) == 0, what + ": the bin is as it was");
      // With everything back the same configuration makes its source.
      SilentButForTheMux(what + ", put back", [&] {
        Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": made once it is back");
        release_uri_playlist_generation_state(&bin);
      });
      application.stage_contexts[0].clear();
    };
    const std::string builder = " (create_multi_source_bin)\n";
    lacking(
        "a registry without the VA plugin",
        [](const std::function<void()>& call) { WithoutPlugin("va", call); },
        "GStreamer plugin va ",
        builder);
    lacking(
        "a registry without the MP4 demuxer's plugin",
        [](const std::function<void()>& call) { WithoutPlugin("isomp4", call); },
        "GStreamer plugin isomp4 is missing from the registry",
        builder);
    lacking(
        "a registry without the converter's factory",
        [](const std::function<void()>& call) { WithoutFactory("dsxvideoconvert", call); },
        "/",
        "/libgstdsxvideoconvert.so does not own the active dsxvideoconvert factory" + builder);
    // The element is made of a source for each camera's packets, among others: without its factory the
    // element is not made, in the words of GStreamer's own parser. The parser has made the mux by then,
    // which says its line.
    lacking(
        "a registry without the factory of the cameras' inputs",
        [](const std::function<void()>& call) { WithoutFactory("appsrc", call); },
        "no element \"appsrc\"",
        builder,
        /*mux_made=*/true);
  }
  {
    // A bin that is no part of a pipeline of the stage, and a builder asked without its arguments.
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    NvDsSrcParentBin loose{};
    std::string said = Says("a bin of no context", [&] {
      Expect(!create_multi_source_bin(2, context->config.multi_source_config, &loose), "no source for a loose bin");
    });
    Expect(
        said ==
            could_not +
                "The sources' bin is no part of a pipeline of the stage the application is on "
                "(create_multi_source_bin)\n",
        "a bin of no context: " + said);
    said = Says("no configuration", [&] {
      Expect(
          !create_multi_source_bin(2, nullptr, &context->pipeline.multi_src_bin),
          "no source without its configuration");
    });
    Expect(
        said ==
            could_not +
                "The sources were asked for without their configuration or their bin "
                "(create_multi_source_bin)\n",
        "no configuration: " + said);
    said = Says("no bin", [&] {
      Expect(!create_multi_source_bin(2, context->config.multi_source_config, nullptr), "no source without its bin");
    });
    Expect(
        said ==
            could_not +
                "The sources were asked for without their configuration or their bin "
                "(create_multi_source_bin)\n",
        "no bin: " + said);
    application.stage_contexts[0].clear();
  }
}

// A source made from the two cameras and asked, as the application asks it between the making of its
// pipeline and its start.
void TheSourcesMade(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "made", chapters);
  application.stage_contexts[0] = {context};
  NvDsSourceConfig* configs = context->config.multi_source_config;
  NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
  // As the pipeline's making asks: the old state released, the mux forgotten, the sources made. The source
  // takes one place in the process's pause, and a source made again for the same bin takes that place, not
  // a second one.
  const size_t parties = SourcesInThePause();
  SilentButForTheMux("making the sources", [&] {
    release_uri_playlist_generation_state(&bin);
    ForgetMux(&bin);
    Expect(create_multi_source_bin(2, configs, &bin), "the two cameras' source is made");
    Expect(SourcesInThePause() == parties + 1, "the source has joined the pause");
  });
  SilentButForTheMux("making the sources again", [&] {
    ForgetMux(&bin);
    Expect(create_multi_source_bin(2, configs, &bin), "the source is made again");
    Expect(SourcesInThePause() == parties + 1, "a source made again has the one place");
  });
  GstElement* element = Element(&bin);
  Expect(element && VaStereoSourceElement::Is(element), "the sources' element is the stereo source");
  if (!element)
    return;
  // What the element was made from: each camera's chapters as files, and from its first chapter's header its
  // codec, the size it is displayed at and its own rate; no correction; the reader's values of the launch's
  // document; ten bits; and the run's count of the pictures that are out.
  if (const hm::program::VaStereoSourceSettings* from = VaStereoSourceElement::Settings(element)) {
    const auto& left = from->cameras[0];
    const auto& right = from->cameras[1];
    Expect(
        left.chapters == std::vector<fs::path>{chapters.left_first, chapters.left_second} &&
            right.chapters == std::vector<fs::path>{chapters.right},
        "each camera's chapters are its list's files, in order");
    Expect(
        left.codec == hm::gpu::VaVideoCodec::kHevc && right.codec == hm::gpu::VaVideoCodec::kHevc,
        "the cameras' codec is their chapters'");
    Expect(
        left.display_width == 384 && left.display_height == 192 && right.display_width == 256 &&
            right.display_height == 128,
        "each camera's size is its chapter's");
    Expect(
        left.fps_n == 25 && left.fps_d == 1 && right.fps_n == 50 && right.fps_d == 1,
        "each camera's rate is its own, not the pair's");
    Expect(!left.correction.enabled() && !right.correction.enabled(), "no correction where none is configured");
    const YAML::Node amd = context->configurator().config()["runtime"]["amd"];
    Expect(
        from->gpu_id == amd["gpu_id"].as<unsigned>() &&
            from->read_ahead.time ==
                context->configurator().config()["playback"]["read_ahead"]["max_time_ms"].as<guint64>() * GST_MSECOND &&
            from->queued_pairs == amd["reader_queue_frames"].as<unsigned>() &&
            from->reader_pool_frames == amd["graph_reader_pool_frames"].as<unsigned>() &&
            from->operation_timeout == amd["operation_timeout_ms"].as<guint64>() * GST_MSECOND &&
            from->cancellation_poll == amd["cancellation_poll_ms"].as<guint64>() * GST_MSECOND,
        "the device, the queue, the pool and the two waits are the document's");
    Expect(from->decoded_format == GST_VIDEO_FORMAT_P010_10LE, "a stitcher at ten bits is given P010");
    Expect(bool(from->pairs_out) && from->pairs_out() == 0, "the source is given a count of the pictures out");
  } else {
    Expect(false, "the element says what it was made from");
  }
  Silent("the sources' answers", [&] {
    Expect(ExactPair(&bin) && HasPlaylist(&bin) && AllPlaylists(&bin) && !Live(&bin), "an exact pair of playlists");
    Expect(Count(&bin) == 2, "two sources");
    Expect(Mux(&bin) && is_hstream_lossless_nvstreammux(Mux(&bin)) && MuxIsLossless(&bin), "the mux that keeps frames");
    const auto rate = PairFrameRate(&bin);
    Expect(rate && rate->numerator == 25 && rate->denominator == 1, "the pair's rate is the configuration's");
    const auto cameras = RecordedCameras(&bin);
    Expect(
        cameras.size() == 2 && cameras[0].element == element && cameras[1].element == element && cameras[0].playlist &&
            cameras[1].playlist,
        "two recorded cameras, both playlists");
    Expect(!InitialOffsetsConfigured(&bin) && !InitialSeekPending(&bin), "no start given yet, and no seek to wait for");
  });
  // Every camera is said to be converted on its own pad: the size it is displayed at.
  Expect(
      configs[0].stitch_input_width == 384 && configs[0].stitch_input_height == 192 &&
          configs[1].stitch_input_width == 256 && configs[1].stitch_input_height == 128,
      "each camera's stitch input is its own size");
  // The run's record begins with the source, and the source is told what comes out of the graph.
  Expect(
      hm::application::amd::run::PicturesOut() == 0 && !hm::application::amd::run::Positioned(),
      "the run begins with no picture out and no position");
  // The cameras' recordings are in the run's record too (unit 26): each camera's chapters in their order and
  // its own rate, for a sink's output that reads a camera's sound itself.
  const auto recorded = hm::application::amd::run::Recording();
  Expect(
      recorded && recorded->chapters[0] == std::vector<fs::path>{chapters.left_first, chapters.left_second} &&
          recorded->chapters[1] == std::vector<fs::path>{chapters.right},
      "each camera's chapters are in the run's record, in their order");
  Expect(
      recorded && recorded->rates[0] == std::pair<int, int>{25, 1} && recorded->rates[1] == std::pair<int, int>{50, 1},
      "and each camera's own rate");

  // The start: nanoseconds as the configurator cut them, at each camera's own rate (25 and 50 a second).
  std::string error = "untouched";
  std::string said = Says("a start whose offsets were saved with six decimals", [&] {
    const auto left = hm::media::CutFrameOffset(1.062687, 25, 1), right = hm::media::CutFrameOffset(0.25, 50, 1);
    Expect(
        left && right && configure_uri_playlist_initial_offsets(&bin, *left, *right, 1, 7 * GST_SECOND, &error),
        "the start is taken");
  });
  Expect(said.empty() && error == "untouched", "nothing is said of offsets as the application saves them: " + said);
  Expect(InitialOffsetsConfigured(&bin), "the start is given");
  // The frames the offsets were cut from, the start and the sound's camera are in the run's record, for a
  // sink's side.
  const auto begun = hm::application::amd::run::Positioned();
  Expect(
      begun && begun->start == 7 * GST_SECOND && begun->frame_offsets[0] == 1.062687 &&
          begun->frame_offsets[1] == 0.25 && begun->audio_source == 1,
      "where the cameras begin is in the run's record, in frames as they were saved");
  Expect(!hm::application::amd::run::First(), "a source that has not started has looked at no pair");
  said = Says("a start with an offset of more decimals", [&] {
    // A third of a frame is no multiple of a millionth: the least number of frames in its nanosecond.
    const auto left = hm::media::CutFrameOffset(1.0 / 3, 25, 1);
    Expect(left && configure_uri_playlist_initial_offsets(&bin, *left, 0, 0, 0), "the start is taken");
  });
  Expect(
      said ==
          "AMD cameras: an offset of this game is no multiple of a millionth of a frame (13333333 ns and 0 ns); "
          "the cameras begin at the least number of frames in its nanosecond.\n",
      "an offset of more decimals is said: " + said);
  Silent("the same again", [&] {
    const auto left = hm::media::CutFrameOffset(2.0 / 3, 25, 1);
    Expect(left && configure_uri_playlist_initial_offsets(&bin, *left, 0, 0, 0), "the start is taken");
  });

  // A start the side cannot give the element leaves everything as it was: where the cameras begin, the
  // bin's flag and the run's record. An offset so large that no number of frames cuts to it is refused
  // by its nanoseconds and the camera's rate; a start that is no time is refused in the element's words.
  {
    guint64 huge = (guint64{1} << 62) + 1;
    while (hm::media::FramesOfCutOffset(huge, 25, 1))
      ++huge;
    const auto before = hm::application::amd::run::Positioned();
    bin.uri_playlist_initial_offsets_configured = FALSE;
    std::string why;
    Silent("an offset no number of frames is cut to", [&] {
      Expect(!configure_uri_playlist_initial_offsets(&bin, huge, 0, 0, 0, &why), "the start is refused");
    });
    Expect(
        why == "A camera's offset of " + std::to_string(huge) + " ns is no offset in frames at 25/1",
        "the offset and the camera's rate are named: " + why);
    Silent("the right camera's offset", [&] {
      Expect(!configure_uri_playlist_initial_offsets(&bin, 0, huge, 0, 0, &why), "the start is refused");
    });
    Expect(
        why.rfind("A camera's offset of " + std::to_string(huge) + " ns is no offset in frames at 50/1", 0) == 0 ||
            hm::media::FramesOfCutOffset(huge, 50, 1),
        "the right camera's own rate is named: " + why);
    why.clear();
    Silent("a start that is no time", [&] {
      Expect(!configure_uri_playlist_initial_offsets(&bin, 0, 0, 0, GST_CLOCK_TIME_NONE, &why), "the start is refused");
    });
    Expect(why == "A stereo source begins at a time", "the element's words: " + why);
    const auto after = hm::application::amd::run::Positioned();
    Expect(
        !InitialOffsetsConfigured(&bin) && before && after && after->start == before->start &&
            after->frame_offsets == before->frame_offsets && after->audio_source == before->audio_source,
        "a refused start leaves the flag and the run's record as they were");
    // Said aloud where the caller takes no reason.
    const std::string aloud = Says("a refused start with nobody to tell", [&] {
      Expect(!configure_uri_playlist_initial_offsets(&bin, 0, 0, 0, GST_CLOCK_TIME_NONE), "the start is refused");
    });
    Expect(aloud == "A stereo source begins at a time\n", "the reason is said: " + aloud);
    bin.uri_playlist_initial_offsets_configured = TRUE;
  }

  // A number of pairs.
  guint64 frames = 0;
  Silent("the bound", [&] {
    Expect(uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_UNBOUNDED && frames == 0, "no bound");
    Expect(set_uri_playlist_frame_limit(&bin, 16) && bin.uri_playlist_frame_limit == 16, "sixteen pairs");
    Expect(
        uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_PENDING && frames == 16 &&
            uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_PENDING,
        "sixteen pairs pending");
  });
  said = Says("a bound of no pair", [&] { Expect(!set_uri_playlist_frame_limit(&bin, 0), "no pair is no bound"); });
  Expect(
      said == "The cameras' pairs could not be bounded: A bounded stereo source delivers at least one pair\n",
      "a bound of no pair: " + said);
  Expect(bin.uri_playlist_frame_limit == 16, "a refused bound leaves the bound");

  // The phases a stage reports, nested, and the time since the last one ended.
  Silent("the phases", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase began");
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "a phase is active");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "the outer phase is still active");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    g_usleep(20000);
    const gint64 idle = uri_playlist_calibration_idle_time_us(&bin);
    Expect(idle >= 20000 && idle < 5 * G_USEC_PER_SEC, "the time since the last phase ended: " + std::to_string(idle));
    // An end with no beginning changes nothing.
    update_uri_playlist_calibration_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) >= idle, "an end without a beginning");
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) >= idle, "a selection is no calibration");
    set_uri_playlist_waits_paused(&bin, TRUE);
    set_uri_playlist_waits_paused(&bin, FALSE);
  });

  // The clock the source measures its wait for its last pairs on: the side's, which stands while the
  // application says that nothing can come out, for each of its four reasons, and runs otherwise. The
  // process's pause is the run's (RunPause.h): said twice it is one pause, and a stop ends it.
  std::function<GstClockTime()> wait_clock;
  Silent("the waits' clock and the process's pause", [&] {
    using hm::application::amd::RunPause;
    const auto& clock = VaStereoSourceElement::Settings(element)->wait_clock;
    Expect(bool(clock), "the source is given the side's clock");
    wait_clock = clock;
    const auto runs = [&](const char* when) {
      const GstClockTime before = clock();
      g_usleep(20000);
      Expect(clock() >= before + 15 * GST_MSECOND, std::string("the clock runs ") + when);
    };
    const auto stands = [&](const char* when) {
      const GstClockTime before = clock();
      g_usleep(20000);
      Expect(clock() == before, std::string("the clock stands ") + when);
    };
    runs("while nothing holds");
    set_uri_playlist_waits_paused(&bin, TRUE);
    stands("while the pipeline is paused");
    set_uri_playlist_waits_paused(&bin, FALSE);
    runs("after the pipeline's pause");
    update_uri_playlist_calibration_phase(&bin, TRUE);
    stands("in a calibration phase");
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, FALSE);
    stands("in an operator's selection that began in a calibration phase");
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    runs("after the phases");

    Expect(!RunPause::OfTheRun().Paused(), "the process is not paused");
    const GstClockTime before = clock();
    set_uri_playlist_process_paused(TRUE);
    Expect(RunPause::OfTheRun().Paused(), "the process is paused");
    stands("while the process is paused");
    set_uri_playlist_process_paused(TRUE);
    stands("after a second pause without a resume");
    set_uri_playlist_process_paused(FALSE);
    Expect(!RunPause::OfTheRun().Paused(), "the process is resumed");
    Expect(clock() - before < 15 * GST_MSECOND, "the time the process was paused for is left out");
    runs("after the resume");
    set_uri_playlist_process_paused(FALSE);
    runs("after a second resume");
    // A source that never started has no thread to hold: a pause returns at once.
    const gint64 began = g_get_monotonic_time();
    set_uri_playlist_process_paused(TRUE);
    Expect(g_get_monotonic_time() - began < G_USEC_PER_SEC, "a pause of a source that never started waits for nothing");
    // A stop ends the pause: the application says a pause is over only with a resume.
    stop_uri_playlist_sources_gracefully(&bin);
    Expect(!RunPause::OfTheRun().Paused(), "a stop ends the process's pause");
    runs("after a stop ended the pause");
    set_uri_playlist_process_paused(FALSE);
  });

  // A seek's new source is held until the application has published it (unit 29): a start arms no hold
  // and nothing is pending; a seek's arming holds the source, which is pending until the application asks
  // for the start positions. The element has one hold for two askers, the process's pause and the
  // publication, and it stands while either asks: the application lets the two never meet (it refuses a
  // pause while a seek is pending, and this side a seek while the process is paused), and if they did,
  // neither would let the other's hold go.
  Silent("the hold for a seek's publication", [&] {
    Expect(arm_uri_playlist_initial_seeks(&bin, FALSE) && !InitialSeekPending(&bin), "a start arms nothing");
    Expect(!VaStereoSourceElement::Held(element), "and holds nothing");
    Expect(
        arm_uri_playlist_initial_seeks(&bin, TRUE) && InitialSeekPending(&bin) && VaStereoSourceElement::Held(element),
        "a seek's arming holds the source, and it is pending");
    Expect(
        seek_uri_playlist_initial_positions(&bin) && !InitialSeekPending(&bin) && !VaStereoSourceElement::Held(element),
        "asked for its start positions, the source is let go, and nothing is pending");
    Expect(uri_playlist_initial_seek_fallback_ns(&bin) == 0, "no fallback position");
    // The pause first, then the publication: the resume leaves the publication's hold.
    set_uri_playlist_process_paused(TRUE);
    Expect(VaStereoSourceElement::Held(element) && !InitialSeekPending(&bin), "held for the process's pause");
    Expect(arm_uri_playlist_initial_seeks(&bin, TRUE) && InitialSeekPending(&bin), "and for a publication");
    set_uri_playlist_process_paused(FALSE);
    Expect(
        VaStereoSourceElement::Held(element) && InitialSeekPending(&bin),
        "the resume does not let the publication's hold go");
    // The publication first, then the pause: the start positions leave the pause's hold.
    set_uri_playlist_process_paused(TRUE);
    Expect(seek_uri_playlist_initial_positions(&bin) && !InitialSeekPending(&bin), "the start positions are asked for");
    Expect(VaStereoSourceElement::Held(element), "and the pause's hold stands");
    set_uri_playlist_process_paused(FALSE);
    Expect(!VaStereoSourceElement::Held(element), "the source is let go when neither asks");
  });

  // A source that never started is cancelled and stopped at once, and what the pipeline's teardown asks
  // changes nothing of it.
  Silent("stopping what never started", [&] {
    const gint64 began = g_get_monotonic_time();
    stop_uri_playlist_sources_gracefully(&bin);
    cancel_uri_playlist_frame_barrier(&bin);
    cancel_uri_playlist_frame_barrier(&bin);
    suspend_uri_playlist_main_context_callbacks(&bin);
    Expect(defer_uri_playlist_main_context_callbacks(&bin), "nothing to defer");
    resume_uri_playlist_main_context_callbacks(&bin);
    Expect(g_get_monotonic_time() - began < G_USEC_PER_SEC, "nothing is waited for");
    Expect(arm_uri_playlist_initial_seeks(&bin, FALSE) && seek_uri_playlist_initial_positions(&bin), "nothing to arm");
    Expect(uri_playlist_initial_seek_fallback_ns(&bin) == 0, "no fallback position");
    Expect(!RecoverFromError(&bin, nullptr, nullptr, nullptr, TRUE), "an error is the run's");
    TearDown(&bin);
    Expect(Element(&bin) == element && Count(&bin) == 2, "a teardown leaves the bin's members to the application");
  });

  // The element is the side's own until the state is released, whatever the pipeline does with it.
  Expect(SourcesInThePause() == parties + 1, "the source is in the pause until then");
  gpointer alive = element;
  g_object_add_weak_pointer(G_OBJECT(element), &alive);
  GstElement* pipeline = gst_pipeline_new(nullptr);
  Expect(gst_bin_add(GST_BIN(pipeline), element), "the pipeline takes the element");
  gst_object_unref(pipeline);
  Expect(alive == element, "the element outlives the pipeline that held it");
  Silent("asking after the pipeline is gone", [&] {
    cancel_uri_playlist_frame_barrier(&bin);
    stop_uri_playlist_sources_gracefully(&bin);
    Expect(uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_PENDING && frames == 16, "still asked");
    release_uri_playlist_generation_state(&bin);
  });
  Expect(alive == nullptr, "releasing the state lets the element go");
  // What the application does next: the pipeline's record is zeros again.
  bin = {};
  Silent("after the release", [&] {
    Expect(
        !PairFrameRate(&bin) && uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_UNBOUNDED, "nothing kept");
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase kept");
    release_uri_playlist_generation_state(&bin);
    // The released source has left the process's pause: a pause asks nobody, and waits for nothing.
    Expect(SourcesInThePause() == parties, "the released source has left the pause");
    // The clock of a bin nothing is kept of is the wall's: it runs, whatever was said of the bin before.
    update_uri_playlist_calibration_phase(&bin, TRUE);
    const GstClockTime then = wait_clock();
    g_usleep(20000);
    Expect(wait_clock() >= then + 15 * GST_MSECOND, "the clock of a released bin runs");
    const gint64 began = g_get_monotonic_time();
    set_uri_playlist_process_paused(TRUE);
    set_uri_playlist_process_paused(FALSE);
    Expect(g_get_monotonic_time() - began < G_USEC_PER_SEC, "a pause after the release waits for nothing");
  });

  // A stitcher at eight bits is as good as one at ten, and one that does not say is at eight: the decoders
  // are asked for NV12 or P010 by the stitcher's switch, whichever way its name and its value are spelled,
  // and by the last of two.
  struct Precision {
    std::vector<std::pair<const char*, const char*>> properties;
    GstVideoFormat format;
  };
  const Precision precisions[] = {
      {{{"high-bit-depth", "0"}}, GST_VIDEO_FORMAT_NV12},
      {{{"high-bit-depth", "false"}}, GST_VIDEO_FORMAT_NV12},
      {{{"high-bit-depth", "TRUE"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high-bit-depth", "1"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high_bit_depth", "true"}}, GST_VIDEO_FORMAT_P010_10LE},
      // A value is read without the blanks at its two ends, as the plugin properties' parser reads a switch
      // for the stitcher's bin. A launch hands the side a blank under the spelling with underscores alone:
      // the configurator reads the other itself, refuses a blank there and writes 1 or 0 over it.
      {{{"high-bit-depth", " true"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high-bit-depth", "1\n"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high-bit-depth", "\t FALSE "}}, GST_VIDEO_FORMAT_NV12},
      {{{"high_bit_depth", " true"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high_bit_depth", "0 "}}, GST_VIDEO_FORMAT_NV12},
      {{}, GST_VIDEO_FORMAT_NV12},
      {{{"high-bit-depth", "1"}, {"high-bit-depth", "0"}}, GST_VIDEO_FORMAT_NV12},
      {{{"high-bit-depth", "0"}, {"high-bit-depth", "1"}}, GST_VIDEO_FORMAT_P010_10LE},
      // The typed property has four spellings: `_` is `-` at each place, to GLib, which finds the property for
      // the stitcher's bin, and to this side. Each of the two mixed ones behind the configurator's key is the
      // last one said (unit 30k: the start-up refuses a launch whose settings name one, StitchPrecision.h).
      {{{"high-bit-depth", "0"}, {"high-bit_depth", "1"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high-bit-depth", "0"}, {"high_bit-depth", "1"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"high-bit-depth", "1"}, {"high-bit_depth", "0"}}, GST_VIDEO_FORMAT_NV12},
      {{{"high-bit-depth", "1"}, {"high_bit-depth", "false"}}, GST_VIDEO_FORMAT_NV12},
      // Another property's value is no word on the precision.
      {{{"high-bit-depth", "1"}, {"blend-mode", "0"}}, GST_VIDEO_FORMAT_P010_10LE},
      {{{"blend-mode", "1"}}, GST_VIDEO_FORMAT_NV12},
  };
  for (const Precision& precision : precisions) {
    const auto other = Context(games, "made", chapters);
    application.stage_contexts[0] = {other};
    other->config.hmsticher_config.plugin_properties.clear();
    std::string named;
    for (const auto& [name, value] : precision.properties) {
      other->config.hmsticher_config.plugin_properties.push_back({name, value});
      named += std::string(" ") + name + "=" + value;
    }
    NvDsSrcParentBin& made = other->pipeline.multi_src_bin;
    SilentButForTheMux("a stitcher with" + named, [&] {
      Expect(create_multi_source_bin(2, other->config.multi_source_config, &made), "the source is made");
      const auto* from = VaStereoSourceElement::Settings(Element(&made));
      Expect(from && from->decoded_format == precision.format, "a stitcher with" + named + ": the decoders' format");
      release_uri_playlist_generation_state(&made);
    });
  }
  application.stage_contexts[0].clear();
}

// A stop behind a pause of the pipeline (unit 24d). The application plays a paused pipeline again where it
// stops a graph that has neither ended nor failed, and says nothing of that at the seam, so the side's stop
// ends the pipeline's reason itself: the source's wait for its last pairs is measured on a clock that runs.
// A stage's phase and an operator's selection are not the stop's to end: the bin's clock stands in each,
// stopped or not.
void AStopBehindAPausedPipeline(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "stopped", chapters);
  application.stage_contexts[0] = {context};
  NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
  SilentButForTheMux("a source to stop", [&] {
    Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), "the source to stop is made");
  });
  if (!Element(&bin))
    return;
  const auto clock = [&]() -> GstClockTime {
    const auto* settings = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
    Expect(settings && settings->wait_clock, "the source to stop is given the side's clock");
    return settings && settings->wait_clock ? settings->wait_clock() : 0;
  };
  const auto runs = [&](const std::string& when) {
    const GstClockTime before = clock();
    g_usleep(20000);
    Expect(clock() >= before + 15 * GST_MSECOND, "the source's clock runs " + when);
  };
  const auto stands = [&](const std::string& when) {
    const GstClockTime before = clock();
    g_usleep(20000);
    Expect(clock() == before, "the source's clock stands " + when);
  };
  runs("before anything is said");
  Silent("a pause of the pipeline", [&] { set_uri_playlist_waits_paused(&bin, TRUE); });
  stands("while its pipeline is paused");
  Silent("a stop behind the pause", [&] { stop_uri_playlist_sources_gracefully(&bin); });
  runs("behind a stop of the paused pipeline");
  // A resume behind the stop is nothing more, and a pause said then stands as any pause does.
  Silent("a resume behind the stop", [&] { set_uri_playlist_waits_paused(&bin, FALSE); });
  runs("behind a resume that follows the stop");
  Silent("a pause behind the stop", [&] { set_uri_playlist_waits_paused(&bin, TRUE); });
  stands("in a pause that is said behind the stop");
  Silent("that pause's end", [&] { set_uri_playlist_waits_paused(&bin, FALSE); });
  runs("once the pause behind the stop has ended");
  // A stage's phase is not the stop's.
  Silent("a phase and a stop in it", [&] {
    update_uri_playlist_calibration_phase(&bin, TRUE);
    stop_uri_playlist_sources_gracefully(&bin);
  });
  stands("in a calibration phase, stopped or not");
  Silent("the phase ends", [&] { update_uri_playlist_calibration_phase(&bin, FALSE); });
  runs("once the phase has ended");
  // Nor is an operator's selection.
  Silent("a selection and a stop in it", [&] {
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    stop_uri_playlist_sources_gracefully(&bin);
  });
  stands("in an operator's selection, stopped or not");
  Silent("the selection ends", [&] { update_uri_playlist_operator_selection_phase(&bin, FALSE); });
  runs("once the selection has ended");
  Silent("the stopped sources go", [&] { release_uri_playlist_generation_state(&bin); });
  application.stage_contexts[0].clear();
}

// Sources made again for one bin. A new source begins the run's record again. Where nothing released the
// bin's state between the two, the side lets the earlier element go and forgets what it kept for it. The
// stage's list holds an empty place before the context, as the application's does while a context is
// replaced: the bin's context is found all the same.
void TheSourcesMadeAgain(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  namespace run = hm::application::amd::run;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "again", chapters);
  application.stage_contexts[0] = {nullptr, context};
  NvDsSourceConfig* configs = context->config.multi_source_config;
  NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
  SilentButForTheMux("a source behind an empty place", [&] {
    Expect(create_multi_source_bin(2, configs, &bin), "the source of a context behind an empty place is made");
  });
  gpointer earlier = Element(&bin);
  if (!earlier)
    return;
  g_object_add_weak_pointer(G_OBJECT(earlier), &earlier);
  // A start and a phase: the run's record has a position, and the side a phase that is active.
  Silent("a start and a phase", [&] {
    Expect(configure_uri_playlist_initial_offsets(&bin, 0, 0, 0, 3 * GST_SECOND), "a start is taken");
    update_uri_playlist_calibration_phase(&bin, TRUE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "a phase is active");
  });
  Expect(run::Positioned().has_value(), "the run's record has the start");
  // Stitch input sizes the configuration gives are left as given; a size given in part is none, and the
  // camera's own is taken.
  configs[0].stitch_input_width = 100;
  configs[0].stitch_input_height = 50;
  configs[1].stitch_input_width = 100;
  configs[1].stitch_input_height = 0;
  SilentButForTheMux("a source made again", [&] {
    Expect(create_multi_source_bin(2, configs, &bin), "the source is made again, with nothing released between");
  });
  Expect(earlier == nullptr, "the earlier element is let go");
  if (earlier)
    g_object_remove_weak_pointer(G_OBJECT(earlier), &earlier);
  Expect(Element(&bin) && VaStereoSourceElement::Is(Element(&bin)), "the bin has the new element");
  Expect(!run::Positioned() && run::PicturesOut() == 0, "a new source begins the run's record again");
  Silent("what was kept for the earlier element", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "its phase is forgotten");
    const auto rate = PairFrameRate(&bin);
    Expect(rate && rate->numerator == 25 && rate->denominator == 1, "the new element's rate is kept");
  });
  Expect(
      configs[0].stitch_input_width == 100 && configs[0].stitch_input_height == 50,
      "a stitch input size that is given is left as given");
  Expect(
      configs[1].stitch_input_width == 256 && configs[1].stitch_input_height == 128,
      "a width without its height is no size: the camera's own is taken");
  configs[1].stitch_input_width = 0;
  configs[1].stitch_input_height = 50;
  SilentButForTheMux("a source made a third time", [&] {
    Expect(create_multi_source_bin(2, configs, &bin), "the source is made a third time");
  });
  Expect(
      configs[1].stitch_input_width == 256 && configs[1].stitch_input_height == 128,
      "a height without its width is no size either");
  // One phase, begun and ended: the time since its end, and no time since the machine started.
  Silent("one phase", [&] {
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, FALSE);
    const gint64 idle = uri_playlist_calibration_idle_time_us(&bin);
    Expect(idle >= 0 && idle < 5 * G_USEC_PER_SEC, "the time since the one phase ended: " + std::to_string(idle));
    release_uri_playlist_generation_state(&bin);
  });
  application.stage_contexts[0].clear();
}

// The sources a seek replaces (unit 29). Steps 4 and 5 of the application's seek take the element out of
// its pipeline and put a new one where it stood. The run goes on: the run's record keeps what came out.
// What the application said of the bin's waits stays said for the new source, each of its four reasons:
// its pipeline's pause and a stage's two phases are kept with the bin, with their depth, whether they were
// said before the source went or while the bin had none; the process's pause reaches the new source
// through its place in the run's pause, as it stands when the source is made.
void TheSourcesASeekReplaces(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  using hm::application::amd::RunPause;
  namespace run = hm::application::amd::run;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "sought", chapters);
  application.stage_contexts[0] = {context};
  NvDsSourceConfig* configs = context->config.multi_source_config;
  NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
  const size_t parties = SourcesInThePause();
  SilentButForTheMux(
      "a source to seek in", [&] { Expect(create_multi_source_bin(2, configs, &bin), "the source is made"); });
  if (!Element(&bin))
    return;
  GstElement* pipeline = gst_pipeline_new(nullptr);
  Expect(gst_bin_add(GST_BIN(pipeline), Element(&bin)), "the pipeline takes the element");
  Expect(SourcesInThePause() == parties + 1, "the source has its place in the pause");

  // The clock the bin's source measures its waits on: each element is given the bin's.
  const auto clock = [&]() -> GstClockTime {
    const auto* settings = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
    Expect(settings && settings->wait_clock, "the bin's source is given the side's clock");
    return settings && settings->wait_clock ? settings->wait_clock() : 0;
  };
  const auto runs = [&](const std::string& when) {
    const GstClockTime before = clock();
    g_usleep(20000);
    Expect(clock() >= before + 15 * GST_MSECOND, "the new source's clock runs " + when);
  };
  const auto stands = [&](const std::string& when) {
    const GstClockTime before = clock();
    g_usleep(20000);
    Expect(clock() == before, "the new source's clock stands " + when);
  };
  // The bin as the removal leaves it: nothing of a source.
  const auto zeros = [&] {
    return !Element(&bin) && !Mux(&bin) && Count(&bin) == 0 && !HasPlaylist(&bin) && !ExactPair(&bin) &&
        !MuxIsLossless(&bin) && !InitialOffsetsConfigured(&bin) && bin.uri_playlist_frame_limit == 0;
  };
  // One replacement, as the seek's steps make it: the element goes, `between` is said while the bin has no
  // source, and a new element takes the place.
  // What the run's record said when an element went: its function names the element by a plain pointer.
  struct Gone {
    bool went = false, named = true;
  };
  const GWeakNotify went = [](gpointer data, GObject*) {
    auto* gone = static_cast<Gone*>(data);
    gone->went = true;
    gone->named = hm::application::amd::run::NamesASource();
  };
  const auto replace = [&](const std::string& when, const std::function<void()>& between = {}) {
    Gone gone;
    GObject* earlier = G_OBJECT(Element(&bin));
    g_object_weak_ref(earlier, went, &gone);
    Silent("the removal " + when, [&] { Expect(SeekRemove(&bin, pipeline), "the source is taken out " + when); });
    Expect(gone.went, "the element that went is let go " + when);
    Expect(!gone.named, "the run's record named no source when its element went " + when);
    if (!gone.went)
      g_object_weak_unref(earlier, went, &gone);
    Expect(zeros(), "the bin is zeros " + when);
    Expect(SourcesInThePause() == parties, "the source that went has left the pause " + when);
    if (between)
      Silent("what is said while the bin has no source " + when, between);
    SilentButForTheMux("the creation " + when, [&] {
      Expect(SeekCreate(&bin, pipeline, 2, configs), "a new source is made " + when);
    });
    Expect(
        Element(&bin) && VaStereoSourceElement::Is(Element(&bin)) &&
            GST_OBJECT_PARENT(Element(&bin)) == GST_OBJECT(pipeline),
        "the bin has a new element, in the pipeline " + when);
    Expect(SourcesInThePause() == parties + 1, "the new source has its place in the pause " + when);
    Expect(
        !InitialSeekPending(&bin) && VaStereoSourceElement::Held(Element(&bin)) == RunPause::OfTheRun().Paused(),
        "a new source is held for the process's pause and for nothing else " + when);
  };

  // The run goes on across a replacement: what came out stays in the last record's number, and the new
  // source's pairs count from nought.
  std::string records = Written(STDOUT_FILENO, [&] {
    run::PictureOut(0);
    run::PictureOut(40 * GST_MSECOND);
  });
  Expect(
      records == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\nHSTREAM_AMD_FRAME sequence=1 time-ns=40000000\n" &&
          run::PicturesOut() == 2,
      "two pictures of the first source came out: " + records);
  Silent("a start", [&] { Expect(configure_uri_playlist_initial_offsets(&bin, 0, 0, 0, 3 * GST_SECOND), "a start"); });
  Expect(run::Positioned().has_value(), "the run's record has the start");
  replace("with nothing said");
  Expect(
      run::PicturesOut() == 0 && !run::Positioned(),
      "the new source's pairs count from nought, from a start of its own");
  runs("with nothing said");
  // The reader lent across a seek (unit 29d, LentReader.h). No source here is started, so no thread leaves a
  // reader. One that stands lent, a stand-in told by its offsets, is taken by the next making, whose element
  // is given it: the element says what the reader it holds was made from. No element here starts, so none
  // takes what it was given, and the removal of such a source takes the reader back for the source that is
  // made behind it (unit 24c): it goes from each source to the next until one is made over it.
  const auto given = [&]() -> double {
    const auto held = Element(&bin) ? VaStereoSourceElement::GivenReaderConfig(Element(&bin)) : std::nullopt;
    return held ? held->frame_offsets[0] : -1;
  };
  {
    auto& slot = hm::application::amd::LentReaderOfTheProcess();
    Expect(!slot.Holds(), "no reader stands lent where no source ran");
    Expect(given() == -1, "and a source made with none lent was given none");
    hm::program::VaStereoLentReader stood;
    stood.config.frame_offsets = {1.5, 0};
    slot.Put(std::move(stood));
    replace("with a reader lent");
    Expect(!slot.Holds(), "the making takes the reader that stood lent");
    Expect(given() == 1.5, "and gives it to the element it made");
    // A seek's source is made from what the source it replaces was made from, and reads nothing anew. The
    // stitcher's depth is what tells here: a pipeline's first source reads it, no configuration of a seek
    // says it, and no run changes it. Said otherwise between two seeks, it leaves the seek's source the
    // decoders' format the first source was given.
    const auto format = [&]() -> GstVideoFormat {
      const auto* settings = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
      return settings ? settings->decoded_format : GST_VIDEO_FORMAT_UNKNOWN;
    };
    auto& depth = context->config.hmsticher_config.plugin_properties;
    const auto said = depth;
    const auto say_depth = [&](const char* value) {
      depth.clear();
      depth.push_back({"high-bit-depth", value});
    };
    Expect(format() == GST_VIDEO_FORMAT_P010_10LE, "the first source's decoders give ten bits");
    say_depth("0");
    replace("with the stitcher's depth said otherwise");
    Expect(
        format() == GST_VIDEO_FORMAT_P010_10LE,
        "a seek's source is made from what the source before it was made from, and not read anew");
    Expect(
        !slot.Holds() && given() == 1.5,
        "and is given the reader the source before it was given and never took: the removal took it back");
    Expect(
        hm::application::amd::GivenReaderOfTheProcess().Noted(),
        "and every giving is noted, a seek's source's too: the process's note names the source that holds the reader");
    // A later chapter is the reader's to ask and not the side's: no source's making reads its header. With
    // the left camera's second chapter away a seek's source is made all the same, from what was kept.
    const fs::path away = chapters.left_second.string() + ".away";
    fs::rename(chapters.left_second, away);
    replace("with a later chapter's file away");
    fs::rename(away, chapters.left_second);
    Expect(format() == GST_VIDEO_FORMAT_P010_10LE, "a later chapter's file is not the making's to ask");
    // A camera's first chapter is: its header gave the camera's rate, its codec and its size. Where that
    // file is no longer the one the header was read from, a seek's source is read anew, as every seek's
    // source was, and so takes the depth as it is said now. Its time is moved here.
    const auto move_time = [&](const fs::path& file) {
      std::error_code failed;
      fs::last_write_time(file, fs::last_write_time(file, failed) + std::chrono::seconds(2), failed);
      Expect(!failed, "the time of " + file.filename().string() + " is moved: " + failed.message());
    };
    move_time(chapters.left_first);
    replace("with the left camera's first chapter's time moved");
    Expect(format() == GST_VIDEO_FORMAT_NV12, "a seek whose camera's first chapter changed is read anew");
    say_depth("1");
    replace("behind a seek that was read anew");
    Expect(
        format() == GST_VIDEO_FORMAT_NV12,
        "and the seek behind it is made from that reading, the file being what it was");
    move_time(chapters.right);
    replace("with the right camera's first chapter's time moved");
    Expect(format() == GST_VIDEO_FORMAT_P010_10LE, "either camera's first chapter is asked");
    // What the configurations say themselves beside the chapters: each camera's correction, by its two
    // halves, and the rate of the pairs. A seek that says one of them otherwise is read anew.
    const auto correction = [&](size_t camera) -> std::
                                                   pair<bool, bool> {
                                                     const auto* settings = Element(&bin)
                                                         ? VaStereoSourceElement::Settings(Element(&bin))
                                                         : nullptr;
                                                     return settings
          ? std::pair<bool, bool>{settings->cameras[camera].correction.horizontal,
                                  settings->cameras[camera].correction.vertical}
          : std::pair<bool, bool>{false, false};
                                                   };
    Expect(
        correction(0) == std::pair<bool, bool>{false, false} && correction(1) == std::pair<bool, bool>{false, false},
        "the cameras are not turned");
    say_depth("0");
    configs[0].camera_input_flip = 4;
    replace("with the left camera mirrored");
    Expect(
        format() == GST_VIDEO_FORMAT_NV12 && correction(0) == std::pair<bool, bool>{true, false},
        "a seek whose camera is mirrored is read anew");
    // From mirrored to turned upside down as well: the mirror stays and the other half changes.
    say_depth("1");
    configs[0].camera_input_flip = 2;
    replace("with the left camera turned upside down as well");
    Expect(
        format() == GST_VIDEO_FORMAT_P010_10LE && correction(0) == std::pair<bool, bool>{true, true},
        "a seek whose camera's other half is corrected too is read anew");
    say_depth("0");
    configs[1].camera_input_flip = 6;
    replace("with the right camera upside down");
    Expect(
        format() == GST_VIDEO_FORMAT_NV12 && correction(1) == std::pair<bool, bool>{false, true},
        "either camera's correction is asked");
    say_depth("1");
    configs[0].camera_input_flip = 0;
    configs[1].camera_input_flip = 0;
    replace("with the cameras as they were");
    Expect(
        format() == GST_VIDEO_FORMAT_P010_10LE && correction(0) == std::pair<bool, bool>{false, false} &&
            correction(1) == std::pair<bool, bool>{false, false},
        "and back");
    // The rate of the pairs, said in other numbers that are the same rate: read anew, and taken.
    say_depth("0");
    configs[0].camera_fps_n = 50;
    configs[0].camera_fps_d = 2;
    replace("with the pairs' rate said in other numbers");
    Expect(format() == GST_VIDEO_FORMAT_NV12, "a seek whose configuration says the pairs' rate otherwise is read anew");
    say_depth("1");
    configs[0].camera_fps_n = 25;
    configs[0].camera_fps_d = 1;
    replace("with the pairs' rate as it was");
    Expect(format() == GST_VIDEO_FORMAT_P010_10LE, "and back");
    depth = said;
    Expect(
        !slot.Holds() && given() == 1.5,
        "and the reader went from each of these sources to the one made behind it: none stands lent behind a making");
    // What a source was made from is used again only while the configurations name the same cameras: a seek
    // whose left camera has its second chapter alone is made from that list, read anew, and the seek behind
    // it, under the list the camera had, from that list again.
    const auto left_chapters = [&]() -> std::vector<std::string> {
      const auto* settings = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
      std::vector<std::string> names;
      if (settings)
        for (const auto& chapter : settings->cameras[0].chapters)
          names.push_back(chapter.filename().string());
      return names;
    };
    const std::vector<std::string> both{
        chapters.left_first.filename().string(), chapters.left_second.filename().string()};
    Expect(left_chapters() == both, "a seek's source is made of its camera's chapters");
    gchar* const whole = configs[0].uri_list;
    configs[0].uri_list = g_strdup(("file://" + chapters.left_second.string()).c_str());
    replace("with another list of chapters");
    Expect(
        left_chapters() == std::vector<std::string>{chapters.left_second.filename().string()},
        "a seek whose configurations name other chapters is made from them, read anew");
    g_free(configs[0].uri_list);
    configs[0].uri_list = whole;
    replace("with the list the camera had");
    Expect(left_chapters() == both, "and the seek behind it from the list the camera has");
    // A stop during the lend, behind the pause key. The pipeline's reason is the bin's and no reader's: said
    // before the source goes, it stands while the bin has no source; the side's graceful stop ends it there,
    // where it finds no element to finish; the reader that stands lent is not the stop's to take; and the
    // source that is made then measures its waits on a clock that runs.
    Silent("the pipeline's pause before a seek", [&] { set_uri_playlist_waits_paused(&bin, TRUE); });
    stands("in a paused pipeline, before the seek");
    bool lent_at_the_stop = false;
    replace("with a stop during the lend", [&] {
      hm::program::VaStereoLentReader left;
      left.config.frame_offsets = {2.5, 0};
      slot.Put(std::move(left));
      stop_uri_playlist_sources_gracefully(&bin);
      lent_at_the_stop = slot.Holds();
    });
    Expect(lent_at_the_stop, "a stop while the bin has no source leaves the lent reader where it stands");
    Expect(!slot.Holds() && given() == 2.5, "and the source made behind the stop is given it");
    runs("behind a stop that came while the bin had no source");
  }
  // A seek's source is made in a graph that plays, whatever the application last said at its sinks and
  // whatever record the graph had: the two words are read for a graph's first sources alone, nothing of the
  // document is read for them, and the record the sides are told is the playback's.
  {
    namespace calibration = hm::application::amd::calibration;
    const YAML::Node reference = YAML::Clone(context->configurator().config()["stitching"]["stitch_frame_time"]);
    YAML::Node(context->configurator().config())["stitching"]["stitch_frame_time"] = YAML::Load("[1]");
    set_render_playback_realtime(FALSE, TRUE);
    calibration::GraphBegan(calibration::Record::kKept);
    replace("under the words of a graph that calibrates");
    Expect(calibration::RecordOfTheGraph() == calibration::Record::kPlays, "a seek's source is a playing graph's");
    set_render_playback_realtime(FALSE, FALSE);
    YAML::Node(context->configurator().config())["stitching"]["stitch_frame_time"] = reference;
  }
  records = Written(STDOUT_FILENO, [&] {
    run::PictureOut(0);
    run::EndOut();
    run::SayComplete(true);
  });
  Expect(
      records == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\nHSTREAM_AMD_COMPLETE frames=3 track-observations=0\n",
      "the last record is of both runs of pairs: " + records);

  // The pipeline's pause, said before the source goes.
  Silent("the pipeline's pause", [&] { set_uri_playlist_waits_paused(&bin, TRUE); });
  const GstClockTime paused_at = clock();
  replace("in a paused pipeline");
  Expect(clock() == paused_at, "the clock stood through the replacement in a paused pipeline");
  stands("while the pipeline is paused");
  Silent("the pipeline's pause ends", [&] { set_uri_playlist_waits_paused(&bin, FALSE); });
  runs("after the pipeline's pause");

  // A calibration phase inside another.
  Silent("two calibration phases", [&] {
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, TRUE);
  });
  replace("in a calibration phase");
  Silent("the phases' ends", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "the phase is active for the new source");
    stands("in a calibration phase");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "the outer phase is still active for the new source");
    stands("in the outer calibration phase");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    runs("after the calibration phases");
  });
  // The time since the last phase ended is the bin's too: the application reads it after a seek as before.
  g_usleep(20000);
  const gint64 idle = uri_playlist_calibration_idle_time_us(&bin);
  replace("after a calibration phase");
  Silent("the time since the last phase", [&] {
    const gint64 after = uri_playlist_calibration_idle_time_us(&bin);
    Expect(
        idle >= 20000 && after >= idle && after < 5 * G_USEC_PER_SEC,
        "the time since the last phase ended goes on across a replacement: " + std::to_string(idle) + " then " +
            std::to_string(after));
  });

  // An operator's selection inside another.
  Silent("two selections", [&] {
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
  });
  replace("in an operator's selection");
  Silent("the selections' ends", [&] {
    stands("in an operator's selection");
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    stands("in the outer selection");
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    runs("after the selections");
  });

  // What is said while the bin has no source is kept for the source that comes: a reason that begins there
  // holds for it, and a reason that ends there is over.
  replace("with reasons begun between", [&] {
    set_uri_playlist_waits_paused(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
  });
  Silent("the ends of what began between", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "a phase begun between is active for the new source");
    stands("for three reasons begun between");
    set_uri_playlist_waits_paused(&bin, FALSE);
    update_uri_playlist_calibration_phase(&bin, FALSE);
    stands("for the selection begun between");
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    runs("after the reasons begun between");
    set_uri_playlist_waits_paused(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
  });
  replace("with reasons ended between", [&] {
    set_uri_playlist_waits_paused(&bin, FALSE);
    update_uri_playlist_calibration_phase(&bin, FALSE);
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
  });
  runs("after reasons that ended between");

  // The process's pause. It stands when the source goes and when the next comes: the new source is held
  // from its start and its clock stands until the resume.
  Silent("the process's pause", [&] { set_uri_playlist_process_paused(TRUE); });
  Expect(VaStereoSourceElement::Held(Element(&bin)), "the source is held for the process's pause");
  replace("while the process is paused");
  Expect(VaStereoSourceElement::Held(Element(&bin)), "a source made while the process is paused is held");
  stands("while the process is paused");
  Silent("the resume", [&] { set_uri_playlist_process_paused(FALSE); });
  Expect(!VaStereoSourceElement::Held(Element(&bin)), "the resume lets the new source go");
  runs("after the process's pause");
  // It ends while the bin has no source: nothing of it is left for the source that comes.
  Silent("the process's pause again", [&] { set_uri_playlist_process_paused(TRUE); });
  replace("with the process's pause ended between", [&] { set_uri_playlist_process_paused(FALSE); });
  Expect(!VaStereoSourceElement::Held(Element(&bin)), "a source made after the resume is not held");
  runs("after a process's pause that ended between");
  // It begins while the bin has no source.
  replace("with the process's pause begun between", [&] { set_uri_playlist_process_paused(TRUE); });
  Expect(VaStereoSourceElement::Held(Element(&bin)), "a source made after the pause began is held");
  stands("in a process's pause that began between");
  Silent("the resume of a pause begun between", [&] { set_uri_playlist_process_paused(FALSE); });
  Expect(!VaStereoSourceElement::Held(Element(&bin)), "and is let go at the resume");
  runs("after a process's pause that began between");
  // The process's pause beside the pipeline's: the resume ends the one and leaves the other.
  Silent("both pauses", [&] {
    set_uri_playlist_waits_paused(&bin, TRUE);
    set_uri_playlist_process_paused(TRUE);
  });
  replace("in both pauses");
  Silent("the process's resume in a paused pipeline", [&] { set_uri_playlist_process_paused(FALSE); });
  stands("in the pipeline's pause after the process's resume");
  Silent("the pipeline's resume", [&] { set_uri_playlist_waits_paused(&bin, FALSE); });
  runs("after both pauses");

  // The hold's two askers speak from two threads at once, which no run does: the element is held whenever
  // one of them has asked, and is let go when neither asks any more, in whatever order their words come.
  {
    GstElement* held = Element(&bin);
    std::atomic<int> let_go{0};
    std::thread pauses([&] {
      for (int turn = 0; turn < 2000; ++turn) {
        set_uri_playlist_process_paused(TRUE);
        let_go += !VaStereoSourceElement::Held(held);
        set_uri_playlist_process_paused(FALSE);
      }
    });
    for (int turn = 0; turn < 2000; ++turn) {
      arm_uri_playlist_initial_seeks(&bin, TRUE);
      let_go += !VaStereoSourceElement::Held(held);
      seek_uri_playlist_initial_positions(&bin);
    }
    pauses.join();
    Expect(
        let_go == 0,
        "the source is held while one of its two askers asks: " + std::to_string(let_go.load()) + " times it was not");
    Expect(!VaStereoSourceElement::Held(held), "and is let go when neither asks any more");
    runs("after the two askers");
  }

  // The worker's last step waits until a source that is held for its publication stands in its hold
  // (SeekSteps.h). A source that is not at work stands already: the step waits for nothing, the pipeline's
  // bus is told that the start can be asked for, and the source is as held as the arming left it.
  Silent("the last step over a held source that is not at work", [&] {
    Expect(arm_uri_playlist_initial_seeks(&bin, TRUE) && InitialSeekPending(&bin), "the new source is armed");
    const gint64 began = g_get_monotonic_time();
    Expect(SeekStart(&bin), "the last step goes through");
    Expect(g_get_monotonic_time() - began < G_USEC_PER_SEC, "and waits for nothing");
    bool told = false;
    GstBus* bus = gst_element_get_bus(pipeline);
    while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_APPLICATION)) {
      told = told ||
          (gst_message_has_name(message, "hstream-uri-playlist-initial-seek-ready") &&
           GST_MESSAGE_SRC(message) == GST_OBJECT(Element(&bin)));
      gst_message_unref(message);
    }
    gst_object_unref(bus);
    Expect(told, "the bus is told that the source's start can be asked for");
    Expect(
        InitialSeekPending(&bin) && VaStereoSourceElement::Held(Element(&bin)),
        "the source is still held for its publication");
    // The wait is asked of the element itself, as the publication's hold with time to wait: a hold the
    // element was let out of behind the side's back is asked of it again.
    Expect(
        VaStereoSourceElement::Hold(Element(&bin), false, 0) && !VaStereoSourceElement::Held(Element(&bin)),
        "the element is let go behind the side's back");
    Expect(
        SeekStart(&bin) && VaStereoSourceElement::Held(Element(&bin)),
        "the last step asks the element for the publication's hold");
    Expect(
        seek_uri_playlist_initial_positions(&bin) && !InitialSeekPending(&bin) &&
            !VaStereoSourceElement::Held(Element(&bin)),
        "and the start positions let it go");
  });
  // The same step over a source that nothing holds: the side is asked and waits for nothing.
  Silent("the last step over a source that is not held", [&] {
    const gint64 began = g_get_monotonic_time();
    Expect(SeekStart(&bin) && g_get_monotonic_time() - began < G_USEC_PER_SEC, "the last step goes through at once");
    Expect(!VaStereoSourceElement::Held(Element(&bin)), "and holds nothing");
  });
  // The step's word waits on the bus for the application's watch, and a message keeps its element: nobody
  // watches this pipeline's bus, so the words are taken off it before the element is replaced below.
  {
    GstBus* bus = gst_element_get_bus(pipeline);
    gst_bus_set_flushing(bus, TRUE);
    gst_bus_set_flushing(bus, FALSE);
    gst_object_unref(bus);
  }

  // A hold for a publication is the hold of the source it was armed for: it goes with that source.
  Silent("a publication's hold", [&] {
    Expect(arm_uri_playlist_initial_seeks(&bin, TRUE) && InitialSeekPending(&bin), "a seek's arming is pending");
  });
  replace("while a publication is pending");
  runs("after a replacement while a publication was pending");

  // A source that is made again without a seek begins with nothing said: a pipeline's first source. The
  // reader that stands lent is its own all the same (unit 29d): that is the making behind a release inside
  // one pass, as at a calibration's restart, and it takes what the slot holds.
  Silent("a phase before a source made again", [&] { update_uri_playlist_calibration_phase(&bin, TRUE); });
  gst_bin_remove(GST_BIN(pipeline), Element(&bin));
  {
    hm::program::VaStereoLentReader stood;
    stood.config.frame_offsets = {3.5, 0};
    hm::application::amd::LentReaderOfTheProcess().Put(std::move(stood));
  }
  SilentButForTheMux("a source made again without a seek", [&] {
    Expect(create_multi_source_bin(2, configs, &bin), "the source is made again");
  });
  Expect(
      !hm::application::amd::LentReaderOfTheProcess().Holds() && given() == 3.5,
      "a pipeline's first source takes the reader that stands lent and is given it, as a seek's is");
  Silent("what a source made again keeps", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "a source made again keeps no phase");
  });
  runs("for a source made again without a seek");
  Expect(run::PicturesOut() == 0, "and its run begins again");

  // A seek's source that cannot be made: the bin stays zeros, what was said of it is kept until the
  // pipeline's release, and the release forgets it.
  Expect(gst_bin_add(GST_BIN(pipeline), Element(&bin)), "the pipeline takes the element made again");
  Silent("a phase before a seek that fails", [&] { update_uri_playlist_calibration_phase(&bin, TRUE); });
  Silent("the removal before a creation that fails", [&] {
    Expect(SeekRemove(&bin, pipeline), "the source is taken out");
  });
  // The rate of the pairs by each of its two numbers alone, which is another rate than the cameras': the
  // seek's source is read anew, and the reading refuses it as it refuses a pipeline's first source. Each comes
  // while the source the seek replaces is still what a source would be made from, but for that number: the
  // cameras' files are untouched since that source read them, and a refused making leaves what was kept. So
  // a source made from what was kept would have been made, at either number.
  {
    const std::string could_not = "The cameras' source could not be made: ";
    configs[0].camera_fps_n = 50;
    const std::string numerator = Says("a seek's source at another numerator of the pairs' rate", [&] {
      Expect(!SeekCreate(&bin, pipeline, 2, configs), "no source is made at another numerator");
    });
    configs[0].camera_fps_n = 25;
    Expect(
        numerator ==
            could_not +
                "The sources are configured for 50/1 pairs a second, and the cameras deliver 25/1 "
                "(create_multi_source_bin)\n",
        "a seek at another numerator of the pairs' rate is read anew and refused: " + numerator);
    configs[0].camera_fps_d = 2;
    const std::string denominator = Says("a seek's source at another denominator of the pairs' rate", [&] {
      Expect(!SeekCreate(&bin, pipeline, 2, configs), "no source is made at another denominator");
    });
    configs[0].camera_fps_d = 1;
    Expect(
        denominator ==
            could_not +
                "The sources are configured for 25/2 pairs a second, and the cameras deliver 25/1 "
                "(create_multi_source_bin)\n",
        "a seek at another denominator of the pairs' rate is read anew and refused: " + denominator);
    Expect(zeros(), "and the bin is still zeros");
  }
  // A camera's first chapter that is gone: the seek's source is read anew, and the reading says what it says
  // of a pipeline's first source there. (A source made from what was kept would have been made, and its
  // reader would have said otherwise, later.)
  {
    const fs::path gone = chapters.left_first.string() + ".gone";
    fs::rename(chapters.left_first, gone);
    const std::string sought = Says("a seek's source whose camera's first chapter is gone", [&] {
      Expect(!SeekCreate(&bin, pipeline, 2, configs), "no source is made of a first chapter that is gone");
    });
    const std::string first = Says("a pipeline's first source whose camera's first chapter is gone", [&] {
      Expect(!create_multi_source_bin(2, configs, &bin), "nor a pipeline's first source");
    });
    fs::rename(gone, chapters.left_first);
    Expect(
        !sought.empty() && sought == first && sought.find("The cameras' source could not be made: ") == 0 &&
            sought.find("(create_multi_source_bin)") != std::string::npos,
        "a seek's source says of the chapter what a pipeline's first source says: " + sought + " | " + first);
    Expect(zeros(), "and the bin is still zeros");
  }
  configs[1].live_source = TRUE;
  const std::string refused = Says("a seek's source that cannot be made", [&] {
    Expect(!SeekCreate(&bin, pipeline, 2, configs), "no source is made");
  });
  configs[1].live_source = FALSE;
  Expect(refused == Refusal("create_multi_source_bin", "a live source"), "the making's own refusal: " + refused);
  Silent("after a creation that failed", [&] {
    Expect(zeros(), "the bin is still zeros");
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "what was said of the bin is kept");
    Expect(SourcesInThePause() == parties, "no source has a place in the pause");
    release_uri_playlist_generation_state(&bin);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "the release forgets it");
  });
  // The reader of the source that seek took out: the source never started, so the removal took back what it
  // was given (unit 24c), and no source was made to take it. It stands lent until the pass ends, and the
  // release of what model preparation kept ends it there, as it ends any reader no source took.
  {
    auto& slot = hm::application::amd::LentReaderOfTheProcess();
    auto stands = slot.Take();
    Expect(
        stands && stands->config.frame_offsets[0] == 3.5,
        "the reader of a source that was taken out and not replaced stands lent: the removal took it back");
    Expect(
        !hm::application::amd::GivenReaderOfTheProcess().Noted(),
        "and the note of its giving went where it came back");
    if (stands)
      slot.Put(std::move(*stands));
    Silent("the pass's end behind a seek that failed", [] { hm::application::ReleasePreparedModels(); });
    Expect(!slot.Holds(), "the release of what was prepared ends it, and nothing stands lent behind the pass");
  }
  gst_object_unref(pipeline);
  application.stage_contexts[0].clear();
}

// A chapter of H.264 at eight bits, software encoded as the ten-bit ones are.
void WriteH264Camera(const fs::path& recording, int width, int height, int fps, int frames, const std::string& muxer) {
  GError* error{};
  GstElement* graph = gst_parse_launch(
      ("appsrc name=camera format=time ! openh264enc ! h264parse ! " + muxer + " ! filesink name=output").c_str(),
      &error);
  g_assert_no_error(error);
  GstElement* input = gst_bin_get_by_name(GST_BIN(graph), "camera");
  GstElement* output = gst_bin_get_by_name(GST_BIN(graph), "output");
  g_object_set(output, "location", recording.c_str(), nullptr);
  GstVideoInfo info{};
  g_assert_true(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420, width, height));
  info.fps_n = fps;
  info.fps_d = 1;
  GstCaps* caps = gst_video_info_to_caps(&info);
  gst_app_src_set_caps(GST_APP_SRC(input), caps);
  gst_caps_unref(caps);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (int n = 0; n < frames; ++n) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, info.size, nullptr);
    gst_buffer_memset(buffer, 0, 96 + 8 * (n % 8), info.size);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(n, GST_SECOND, fps);
    GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(n + 1, GST_SECOND, fps) - GST_BUFFER_PTS(buffer);
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(input), buffer), ==, GST_FLOW_OK);
  }
  gst_app_src_end_of_stream(GST_APP_SRC(input));
  GstBus* bus = gst_element_get_bus(graph);
  GstMessage* message =
      gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  g_assert_nonnull(message);
  g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
  gst_message_unref(message);
  gst_element_set_state(graph, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(output);
  gst_object_unref(input);
  gst_object_unref(graph);
}

// The reader that model preparation begins ahead of a launch's first source (unit 24c, ReaderAhead.h), at
// the sources. The first making of sources waits for the making that stands and gives its element what it
// made. That reader is the one the element would make, value for value, and stands where the application
// then tells the source to begin. The wait has the bound of one operation of the source's own, past which
// the making is stopped and the source is made with none. And the release of what model preparation kept
// ends a making that no source took. What opens the cameras is a stand-in here: no camera is opened, and a
// reader is told by what it was made from.
void TheReaderBegunAheadOfTheSources(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  namespace amd = hm::application::amd;
  namespace ahead = hm::application::amd::ahead;
  namespace run = hm::application::amd::run;
  using hm::program::VaStereoLentReader;
  using std::chrono::milliseconds;
  using std::chrono::steady_clock;
  Application application;
  const auto preview = application.MakePreview();
  const fs::path node = "/dev/dri/the-stand-in";
  // The pipeline's document as the configurator writes it for the two cameras the context's configuration
  // names: the step reads the document, and a making the configuration.
  const auto pipeline_of = [&](uint64_t left_ns, uint64_t right_ns) {
    return YAML::Load(
        "source0: {enable: 1, type: 3, uri-list: ['file://" + chapters.left_first.string() + "', 'file://" +
        chapters.left_second.string() + "']}\n" + "source1: {enable: 1, type: 3, uri-list: ['file://" +
        chapters.right.string() + "']}\n" +
        "hmstitcher: {enable: 1, properties: {high-bit-depth: 1}, left-frame-offset-ns: " + std::to_string(left_ns) +
        ", right-frame-offset-ns: " + std::to_string(right_ns) + "}\n");
  };
  // The stand-in: its work lasts `work_ms`, or until it is stopped where `never` is set, and makes a reader
  // without cameras, told by the configuration a reader of the plan would be made from and by its place.
  struct Opened {
    std::atomic<int> began{0}, stopped{0}, made{0}, work_ms{0};
    std::atomic<bool> never{false}, fails{false};
  } opened;
  const ahead::Opener opener = [&opened, node](const ahead::Plan& plan) -> amd::Ahead<VaStereoLentReader>::Work {
    return [&opened, plan, node](amd::AheadStop& stop) -> std::optional<VaStereoLentReader> {
      ++opened.began;
      const auto ends_at = steady_clock::now() + milliseconds(opened.work_ms.load());
      while (!stop.Asked() && (opened.never.load() || steady_clock::now() < ends_at))
        std::this_thread::sleep_for(milliseconds(1));
      if (stop.Asked()) {
        ++opened.stopped;
        return std::nullopt;
      }
      if (opened.fails.load())
        return std::nullopt;
      VaStereoLentReader lent;
      lent.config = hm::program::VaStereoReaderConfig(plan.settings, node, plan.frame_offsets);
      lent.placed = plan.place;
      ++opened.made;
      return lent;
    };
  };
  auto& making = amd::ReaderAheadOfTheProcess();
  auto& slot = amd::LentReaderOfTheProcess();
  // Waits until `done` answers yes, for five seconds at most.
  const auto until = [](const std::function<bool()>& done) {
    const auto bound = steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
      if (steady_clock::now() > bound)
        return false;
      std::this_thread::sleep_for(milliseconds(1));
    }
    return true;
  };
  const uint64_t start = 3 * GST_SECOND;
  // Forty milliseconds: two frames of the right camera's fifty a second.
  const uint64_t right_ns = 40 * GST_MSECOND;
  Expect(!making.Standing() && !slot.Holds(), "nothing stands before a reader is begun");

  // A making that still works when the launch's first source is made: the source's making waits for it,
  // and gives its element what it made.
  {
    const auto context = Context(games, "ahead-taken", chapters);
    application.stage_contexts[0] = {context};
    NvDsSourceConfig* configs = context->config.multi_source_config;
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    context->config.hmsticher_config.right_frame_offset_ns = right_ns;
    YAML::Node document = context->configurator().config();
    document["pipeline"] = pipeline_of(0, right_ns);
    const YAML::Node pipeline = document["pipeline"];
    // With no start kept of the line nothing is begun, and the source is made as it ever was.
    ahead::KeepPlays(std::nullopt);
    Silent("a beginning with no start kept", [&] {
      Expect(!ahead::Begin(document, pipeline, opener), "a line whose start was not kept begins no reader");
    });
    ahead::KeepPlays(ahead::Plays{start});
    opened.work_ms = 150;
    const auto began = steady_clock::now();
    Silent("the beginning", [&] {
      Expect(ahead::Begin(document, pipeline, opener), "the reader is begun, as model preparation's step begins it");
    });
    Expect(making.Standing(), "the making stands");
    SilentButForTheMux("the first source behind a making that works", [&] {
      Expect(create_multi_source_bin(2, configs, &bin), "the launch's first source is made");
    });
    Expect(steady_clock::now() - began >= milliseconds(150), "the making of sources waited for the making that stood");
    {
      const auto* made_from = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
      Expect(
          made_from && made_from->operation_timeout > 0 &&
              making.Awaited() == std::optional<std::chrono::nanoseconds>(std::chrono::nanoseconds(made_from->operation_timeout)),
          "with the bound of one operation of that source's own, by its value");
    }
    Expect(
        opened.began == 1 && opened.made == 1 && opened.stopped == 0 && !making.Standing() && !slot.Holds(),
        "and took what it made: nothing stands behind it");
    GstElement* const element = Element(&bin);
    const auto held = element ? VaStereoSourceElement::GivenReaderConfig(element) : std::nullopt;
    Expect(held.has_value(), "the element was given the reader that was begun ahead");
    Expect(
        element && VaStereoSourceElement::GivenReaderPlace(element) == std::optional<GstClockTime>(start),
        "which stands at the launch's start");
    // The application then tells the source where it begins, and the cameras' offsets: the reader that was
    // begun is the reader this element makes of them, each value, and stands at that place.
    Silent("the start the application tells", [&] {
      Expect(configure_uri_playlist_initial_offsets(&bin, 0, right_ns, 0, start), "a start is taken");
    });
    const auto told = run::Positioned();
    const auto* settings = element ? VaStereoSourceElement::Settings(element) : nullptr;
    Expect(told && settings, "the source has its start, and says what it was made from");
    if (held && told && settings) {
      const auto own = hm::program::VaStereoReaderConfig(*settings, node, told->frame_offsets);
      Expect(told->start == start, "the place the source is told is the place the reader stands at");
      Expect(
          told->frame_offsets == (std::array<double, 2>{0, 2}) && held->frame_offsets == own.frame_offsets,
          "the reader's offsets are the ones the source is told");
      Expect(held->chapters == own.chapters, "its chapters are the source's");
      for (size_t camera = 0; camera < 2; ++camera) {
        const auto& given = held->readers[camera];
        const auto& mine = own.readers[camera];
        Expect(
            given.codec == mine.codec && given.format == mine.format && given.render_node == mine.render_node &&
                given.maximum_queued_frames == mine.maximum_queued_frames &&
                given.operation_timeout == mine.operation_timeout &&
                given.cancellation_poll_interval == mine.cancellation_poll_interval &&
                given.maximum_output_surfaces == mine.maximum_output_surfaces &&
                given.read_ahead.time == mine.read_ahead.time && given.read_ahead.bytes == mine.read_ahead.bytes &&
                given.read_ahead.buffers == mine.read_ahead.buffers,
            "camera " + std::to_string(camera) + "'s decoder is the one the source makes");
      }
    }
    // A source that is made again in the pass, over the first with no release between, finds nothing to wait
    // for, and none is begun for it. One note names one source: what the first still holds of its giving
    // comes back ahead of the new giving, and is what the new source is given, at its place still.
    SilentButForTheMux("a source made again", [&] {
      Expect(create_multi_source_bin(2, configs, &bin), "the source is made again");
    });
    Expect(
        Element(&bin) &&
            VaStereoSourceElement::GivenReaderPlace(Element(&bin)) == std::optional<GstClockTime>(start) &&
            opened.began == 1 && !slot.Holds() && amd::GivenReaderOfTheProcess().Noted(),
        "a source made over the first is given the reader the first never took, where it stands, and none was begun "
        "for it");
    // Neither started: the release takes the reader back into the slot, and the pass's end ends it.
    Silent("the release", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(slot.Holds() && !amd::GivenReaderOfTheProcess().Noted(), "the release takes back what the source never took");
    Silent("the pass's end", [] { hm::application::ReleasePreparedModels(); });
    Expect(!slot.Holds(), "and the release of what was prepared ends it");
    application.stage_contexts[0].clear();
  }

  // A making that made nothing: the source is made with none given, as it ever was.
  {
    const auto context = Context(games, "ahead-failed", chapters);
    application.stage_contexts[0] = {context};
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    YAML::Node document = context->configurator().config();
    document["pipeline"] = pipeline_of(0, 0);
    opened.work_ms = 0;
    opened.fails = true;
    Silent("the beginning of a making that fails", [&] {
      Expect(ahead::Begin(document, document["pipeline"], opener), "a making that will make nothing is begun");
    });
    SilentButForTheMux("the first source behind a making that failed", [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), "the source is made");
    });
    Expect(
        Element(&bin) && !VaStereoSourceElement::GivenReaderConfig(Element(&bin)) && !making.Standing() &&
            !slot.Holds(),
        "a making that failed gives the source nothing, and says nothing");
    opened.fails = false;
    Silent("the release", [&] { release_uri_playlist_generation_state(&bin); });
    application.stage_contexts[0].clear();
  }

  // The wait's bound: one operation of the source's own (`runtime.amd.operation_timeout_ms`, which a game
  // names here). A making that has not ended by then is stopped and waited for, and the source is made with
  // no reader given: it opens its cameras itself.
  {
    const auto context =
        Context(games, "ahead-bound", chapters, "runtime:\n  amd:\n    operation_timeout_ms: 300\n");
    application.stage_contexts[0] = {context};
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    YAML::Node document = context->configurator().config();
    document["pipeline"] = pipeline_of(0, 0);
    opened.never = true;
    const int stopped = opened.stopped.load();
    Silent("the beginning of a making that does not end", [&] {
      Expect(ahead::Begin(document, document["pipeline"], opener), "a making that does not end is begun");
    });
    const auto began = steady_clock::now();
    SilentButForTheMux("the first source behind a making that does not end", [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), "the source is made all the same");
    });
    const auto waited = steady_clock::now() - began;
    Expect(
        waited >= milliseconds(300) && waited < milliseconds(5000),
        "the making of sources waited one operation's time and no longer: " +
            std::to_string(std::chrono::duration_cast<milliseconds>(waited).count()) + " ms");
    Expect(opened.stopped == stopped + 1 && !making.Standing(), "past the bound the making was stopped, and waited for");
    // The bound by its value: what the wait was given is the source's own operation's time, which this game
    // names. The clock above tells one operation's time only from many.
    Expect(
        making.Awaited() == std::optional<std::chrono::nanoseconds>(milliseconds(300)),
        "the wait was given one operation's time of the source's own, and no more: " +
            std::to_string(making.Awaited().value_or(std::chrono::nanoseconds(0)).count()) + " ns");
    Expect(
        Element(&bin) && !VaStereoSourceElement::GivenReaderConfig(Element(&bin)) && !slot.Holds(),
        "and the source is given no reader: it opens its cameras itself");
    const auto* settings = Element(&bin) ? VaStereoSourceElement::Settings(Element(&bin)) : nullptr;
    Expect(settings && settings->operation_timeout == 300 * GST_MSECOND, "the bound was the source's own operation's time");
    opened.never = false;
    Silent("the release", [&] { release_uri_playlist_generation_state(&bin); });
    application.stage_contexts[0].clear();
  }

  // A making that no source took: the release of what model preparation kept ends it, with what it made.
  {
    const auto context = Context(games, "ahead-released", chapters);
    application.stage_contexts[0] = {context};
    YAML::Node document = context->configurator().config();
    document["pipeline"] = pipeline_of(0, 0);
    opened.never = true;
    const int stopped = opened.stopped.load();
    Silent("the beginning of a making nobody takes", [&] {
      Expect(ahead::Begin(document, document["pipeline"], opener), "a making is begun");
    });
    Silent("the release of what was prepared", [] { hm::application::ReleasePreparedModels(); });
    Expect(
        opened.stopped == stopped + 1 && !making.Standing() && !slot.Holds(),
        "the release of what model preparation kept stops a making that stands");
    opened.never = false;
    opened.work_ms = 0;
    const int made = opened.made.load();
    Silent("the beginning of a making that ends", [&] {
      Expect(ahead::Begin(document, document["pipeline"], opener), "a making that ends by itself is begun");
    });
    Expect(until([&] { return opened.made.load() == made + 1 && slot.Holds(); }), "what it made is in the slot");
    Silent("the release of what was prepared, again", [] { hm::application::ReleasePreparedModels(); });
    Expect(!making.Standing() && !slot.Holds(), "and the release ends the reader it made, which no source took");
    application.stage_contexts[0].clear();
  }

  // A chapter that the configurator's reading takes and FFmpeg's MP4 reader does not open: a file of another
  // container among a recording's chapters, here a Matroska file of H.264. Such a launch comes to the step:
  // the configurator reads each chapter's format with FFmpeg's own choice of a reader
  // (ReadCameraTrackFormat), which takes it. The step's plan reads each camera's first chapter with the MP4
  // reader a source reads it with: there is no plan and no reader is begun, and FFmpeg's own line for the
  // file is said there, which the source's reading says again ahead of its own sentence. So such a launch,
  // which fails at its source as it did, says FFmpeg's line for that chapter twice where it said it once.
  // Nothing else is said by the step, and nothing on the standard output.
  {
    const fs::path matroska = games / "ahead right.mkv";
    WriteH264Camera(matroska, 256, 128, 50, 16, "matroskamux");
    const auto context = Context(games, "ahead-no-mp4", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[1].uri_list);
    context->config.multi_source_config[1].uri_list = g_strdup(("file://" + matroska.string()).c_str());
    YAML::Node document = context->configurator().config();
    document["pipeline"] = YAML::Load(
        "source0: {enable: 1, type: 3, uri-list: ['file://" + chapters.left_first.string() + "', 'file://" +
        chapters.left_second.string() + "']}\n" + "source1: {enable: 1, type: 3, uri-list: ['file://" +
        matroska.string() + "']}\n" +
        "hmstitcher: {enable: 1, properties: {high-bit-depth: 1}, left-frame-offset-ns: 0, "
        "right-frame-offset-ns: 0}\n");
    // FFmpeg names its reader's address in its line: the address is taken out of what is compared.
    const auto without_addresses = [](std::string said) {
      for (size_t at = said.find("@ 0x"); at != std::string::npos; at = said.find("@ 0x", at + 1)) {
        size_t end = at + 4;
        while (end < said.size() && std::isxdigit(static_cast<unsigned char>(said[end])))
          ++end;
        said.erase(at + 4, end - at - 4);
      }
      return said;
    };
    const int began = opened.began.load();
    bool begun = true;
    const std::string by_the_step = Says("the step's plan of a chapter that is no MP4", [&] {
      begun = ahead::Begin(document, document["pipeline"], opener);
    });
    Expect(
        !begun && opened.began == began && !making.Standing() && !slot.Holds(),
        "a recording with a first chapter that is no MP4 has no plan: no reader is begun");
    gboolean made = TRUE;
    const std::string by_the_source = Says("the source of a chapter that is no MP4", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    const std::string sentence = by_the_source.size() > 1
        ? by_the_source.substr(by_the_source.rfind('\n', by_the_source.size() - 2) + 1)
        : by_the_source;
    Expect(
        !made && sentence.rfind("The cameras' source could not be made: Cannot read MP4 metadata: ", 0) == 0,
        "its source is refused as it was, in the side's sentence: " + by_the_source);
    Expect(
        without_addresses(by_the_step) + sentence == without_addresses(by_the_source),
        "the step says of such a chapter what FFmpeg's reader says of it, which the source's reading says again, "
        "and nothing else: the step [" +
            by_the_step + "], the source [" + by_the_source + "]");
    application.stage_contexts[0].clear();
    fs::remove(matroska);
  }

  // A source that was given the reader and is never started (LentReader.h, GivenNote): its thread never
  // takes what it was given. The giving is noted, the source by a weak reference. The release of such
  // sources, which a stage's cleanup makes of a pipeline that never played, takes the reader back into the
  // slot, where a reader a source left goes, and drops the note; the release of what model preparation kept
  // then ends it, as a pass's end does behind that cleanup.
  auto& note = amd::GivenReaderOfTheProcess();
  // A context of these rows with a reader begun for it and its first source made: the source holds the
  // reader, which stands at the launch's start.
  const auto given_a_reader = [&](const std::string& game) {
    const auto context = Context(games, game, chapters);
    application.stage_contexts[0] = {context};
    YAML::Node document = context->configurator().config();
    document["pipeline"] = pipeline_of(0, 0);
    Silent("the beginning for " + game, [&] {
      Expect(ahead::Begin(document, document["pipeline"], opener), "a reader is begun for " + game);
    });
    SilentButForTheMux("the first source of " + game, [&] {
      Expect(
          create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin),
          "the first source of " + game + " is made");
    });
    GstElement* const element = Element(&context->pipeline.multi_src_bin);
    Expect(
        element && VaStereoSourceElement::GivenReaderPlace(element) == std::optional<GstClockTime>(start) &&
            !slot.Holds() && !making.Standing(),
        "the source of " + game + " holds the reader that was begun, which stands at the launch's start");
    return context;
  };
  {
    const auto context = given_a_reader("ahead-never-started");
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    Expect(note.Noted(), "the giving is noted: the process's note names the source that holds the reader");
    Silent("the release of sources that never started", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(!note.Noted(), "the release of sources that never started drops the note");
    {
      auto back = slot.Take();
      Expect(
          back && back->placed == std::optional<GstClockTime>(start),
          "and takes the reader back into the slot, as it was given: at the launch's start");
      if (back)
        slot.Put(std::move(*back));
    }
    Silent("the release of what was prepared behind it", [] { hm::application::ReleasePreparedModels(); });
    Expect(!slot.Holds() && !making.Standing() && !note.Noted(), "and the pass's release ends it: nothing stands");
    application.stage_contexts[0].clear();
  }
  // What the process's end asks of the note (TakeBack): the reader comes back from a source that still is
  // and never took it, once; the source holds none from then on, and its release has nothing to lend.
  {
    const auto context = given_a_reader("ahead-taken-back");
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    GstElement* const element = Element(&bin);
    {
      const auto back = note.TakeBack();
      Expect(
          back && back->placed == std::optional<GstClockTime>(start),
          "asked through its note, the source gives back the reader it never took");
    }
    Expect(
        element && !VaStereoSourceElement::GivenReaderConfig(element) && !note.Noted() && !note.TakeBack(),
        "the source holds none from then on, the note is dropped, and a second asking finds nothing");
    Silent("the release behind a reader taken back", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(!slot.Holds(), "and the release of its sources has no reader to lend");
    application.stage_contexts[0].clear();
  }
  // The pass's release takes nothing back from a source: at the application's first call of it the pipeline
  // is made and its source has not started, and it is about to play.
  {
    const auto context = given_a_reader("ahead-about-to-play");
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    Silent("the release of what was prepared, the pipeline made", [] { hm::application::ReleasePreparedModels(); });
    Expect(
        Element(&bin) && VaStereoSourceElement::GivenReaderPlace(Element(&bin)) == std::optional<GstClockTime>(start) &&
            note.Noted() && !slot.Holds(),
        "the release of what model preparation kept leaves a source the reader it was given, and the note");
    // A source that goes with its note standing: the pipeline lets it go, and so does whoever else held it
    // (here the test takes the side's record of it away with the bin's release, the reader taken back first
    // as the process's end takes it). The note's weak reference names nothing from then on: asked, it finds
    // nobody and touches nothing.
    {
      const auto back = note.TakeBack();
      Expect(back && back->placed == std::optional<GstClockTime>(start), "the reader comes back through the note");
    }
    Silent("the release of a source that holds none", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(!slot.Holds() && !note.Noted(), "and nothing stands lent or noted behind its release");
    application.stage_contexts[0].clear();
  }
  // Both at once: a reader that stands lent, and a source that still holds one it was given, at a new
  // making. What the earlier source holds comes back first; the slot's is what the new source is given, and
  // the one that came back ends there. The two are told by their offsets.
  {
    const auto context = given_a_reader("ahead-both");
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    VaStereoLentReader stands;
    stands.config.frame_offsets = {7.5, 0};
    slot.Put(std::move(stands));
    SilentButForTheMux("a source made over one that holds a reader, with another lent", [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), "a source is made over it");
    });
    const auto held = Element(&bin) ? VaStereoSourceElement::GivenReaderConfig(Element(&bin)) : std::nullopt;
    Expect(
        held && held->frame_offsets[0] == 7.5 && !slot.Holds() && note.Noted(),
        "the new source is given the reader that stood lent; what the earlier source held came back and ended");
    Silent("the release of that source", [&] { release_uri_playlist_generation_state(&bin); });
    {
      const auto back = slot.Take();
      Expect(back && back->config.frame_offsets[0] == 7.5 && !note.Noted(), "whose release takes it back in its turn");
    }
    application.stage_contexts[0].clear();
  }
  ahead::KeepPlays(std::nullopt);
}

// The source this test leaves with a reader it was given and never took, for the process's end.
GstElement* left_with_its_reader = nullptr;

// The test's own end. It is registered at the test's first line, ahead of everything that makes the
// process's object, so it runs behind that object's end: the source that was left with a reader has none by
// then, the process's end having taken the reader back (ReaderAhead.cpp, EndWhatStands).
void TheTestsOwnEnd() {
  if (!left_with_its_reader || !VaStereoSourceElement::GivenReaderConfig(left_with_its_reader))
    return;
  const std::string line =
      "FAILED: the reader a source was given and never took is still that source's behind the process's end\n";
  (void)!write(report, line.data(), line.size());
  _exit(1);
}

// A launch whose pipeline's making failed behind its sources, as far as a reader goes: its first source was
// given a reader, never starts, and nothing releases it. The pass's release takes nothing back from it, and
// the launch ends. Here the test itself ends so: the source is left as it is, with the context that holds
// it, and the test's own end finds it without the reader (TheTestsOwnEnd).
void ASourceLeftWithItsReader(const fs::path& games, const Chapters& chapters) {
  namespace amd = hm::application::amd;
  Application application;
  const auto preview = application.MakePreview();
  // Never released, as the launch's is not.
  auto* const left = new std::shared_ptr<HmApp>(Context(games, "left-with-its-reader", chapters));
  application.stage_contexts[0] = {*left};
  NvDsSrcParentBin& bin = (*left)->pipeline.multi_src_bin;
  auto& slot = amd::LentReaderOfTheProcess();
  auto& note = amd::GivenReaderOfTheProcess();
  Expect(!slot.Holds() && !note.Noted(), "nothing stands lent, and no giving is noted, before the source that is left");
  hm::program::VaStereoLentReader stands;
  stands.config.frame_offsets = {9.5, 0};
  slot.Put(std::move(stands));
  SilentButForTheMux("the source that is left", [&] {
    Expect(create_multi_source_bin(2, (*left)->config.multi_source_config, &bin), "a source is made");
  });
  GstElement* const element = hm::sources::Element(&bin);
  const auto held = element ? VaStereoSourceElement::GivenReaderConfig(element) : std::nullopt;
  Expect(
      held && held->frame_offsets[0] == 9.5 && note.Noted() && !slot.Holds(),
      "and given the reader that stood lent: the giving is noted");
  Silent("the pass's end behind a making that failed", [] { hm::application::ReleasePreparedModels(); });
  Expect(
      element && VaStereoSourceElement::GivenReaderConfig(element).has_value() && note.Noted(),
      "the pass's release takes nothing back from it: the reader is the source's still, for the process's end");
  if (element)
    left_with_its_reader = GST_ELEMENT(gst_object_ref(element));
  application.stage_contexts[0].clear();
}

// What the element is made from, value by value, where the configuration says other things than the plain
// case's: a game's own reader settings, each correction the converters have, the ways a chapter's entry is
// written, and a camera of H.264.
void WhatTheElementIsMadeFrom(const fs::path& games, const fs::path& root, const Chapters& chapters) {
  using hm::program::VaStereoSourceSettings;
  using hm::sources::Element;
  Application application;
  const auto preview = application.MakePreview();
  const auto made_from = [&](const std::string& what,
                             const std::string& saved,
                             const std::function<void(HmApp&)>& change,
                             const std::function<void(const VaStereoSourceSettings&)>& held) {
    const auto context = Context(games, "from", chapters, saved);
    application.stage_contexts[0] = {context};
    change(*context);
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    SilentButForTheMux(what, [&] {
      Expect(create_multi_source_bin(2, context->config.multi_source_config, &bin), what + ": the source is made");
      if (const VaStereoSourceSettings* from = VaStereoSourceElement::Settings(Element(&bin)))
        held(*from);
      else
        Expect(false, what + ": the element says what it was made from");
      release_uri_playlist_generation_state(&bin);
    });
    application.stage_contexts[0].clear();
    fs::remove(games / "from" / "_hockeymon" / "config.yaml");
  };
  const auto list = [](HmApp& app, int camera, const std::string& entries) {
    g_free(app.config.multi_source_config[camera].uri_list);
    app.config.multi_source_config[camera].uri_list = g_strdup(entries.c_str());
  };

  // The reader's values are the launch's document's: a game that says its own, each other than the
  // baseline's and than nought.
  made_from(
      "a game with reader settings of its own",
      "runtime:\n  amd:\n    gpu_id: 1\n    reader_queue_frames: 3\n    graph_reader_pool_frames: 9\n"
      "    operation_timeout_ms: 20000\n    cancellation_poll_ms: 7\n",
      [](HmApp&) {},
      [](const VaStereoSourceSettings& from) {
        Expect(from.gpu_id == 1, "the game's device");
        Expect(from.queued_pairs == 3, "the game's queue of pairs");
        Expect(from.reader_pool_frames == 9, "the game's reader pool");
        Expect(from.operation_timeout == 20 * GST_SECOND, "the game's operation wait");
        Expect(from.cancellation_poll == 7 * GST_MSECOND, "the game's cancellation poll");
        // The count the source is given is the run's record's: a picture counted there is counted here.
        Expect(bool(from.pairs_out) && from.pairs_out() == 0, "no picture is out when the run begins");
        const std::string record = Written(STDOUT_FILENO, [] { hm::application::amd::run::PictureOut(0); });
        Expect(record == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n", "a picture's record: " + record);
        Expect(from.pairs_out && from.pairs_out() == 1, "the source's count is the run's record's");
      });

  // Each correction the converters have: 2 turns a camera round, 4 mirrors it, 6 turns it upside down. Each
  // camera has its own.
  const struct {
    int flip;
    bool horizontal, vertical;
  } corrections[] = {{0, false, false}, {2, true, true}, {4, true, false}, {6, false, true}};
  for (const auto& left : corrections)
    for (const auto& right : corrections)
      made_from(
          "the corrections " + std::to_string(left.flip) + " and " + std::to_string(right.flip),
          "",
          [&](HmApp& app) {
            app.config.multi_source_config[0].camera_input_flip = left.flip;
            app.config.multi_source_config[1].camera_input_flip = right.flip;
          },
          [&](const VaStereoSourceSettings& from) {
            Expect(
                from.cameras[0].correction.horizontal == left.horizontal &&
                    from.cameras[0].correction.vertical == left.vertical &&
                    from.cameras[1].correction.horizontal == right.horizontal &&
                    from.cameras[1].correction.vertical == right.vertical,
                "the corrections " + std::to_string(left.flip) + " and " + std::to_string(right.flip));
          });

  // A chapter's entry. The configurator writes `file://` and the path as it is, spaces and all; an entry
  // without the scheme is a path; an entry written as a URI is decoded where no file has its literal name,
  // and where one has, that file is the chapter.
  const fs::path escaped = root / "left%201.mp4";
  const std::string as_uri = "file://" + root.string() + "/left%201.mp4";
  made_from(
      "an entry that is a path",
      "",
      [&](HmApp& app) { list(app, 1, chapters.right.string()); },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[1].chapters == std::vector<fs::path>{chapters.right}, "an entry without a scheme is a path");
      });
  made_from(
      "an entry written as a URI",
      "",
      [&](HmApp& app) { list(app, 0, as_uri + ";file://" + chapters.left_second.string()); },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[0].chapters == std::vector<fs::path>{chapters.left_first, chapters.left_second},
            "an escaped entry is decoded where no file has its literal name: " + from.cameras[0].chapters[0].string());
      });
  fs::copy_file(chapters.right, escaped);
  made_from(
      "an entry whose literal name is a file",
      "",
      [&](HmApp& app) { list(app, 1, as_uri); },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[1].chapters == std::vector<fs::path>{escaped},
            "the file of the literal name is the chapter: " + from.cameras[1].chapters[0].string());
      });
  fs::remove(escaped);
  made_from(
      "a list with empty entries",
      "",
      [&](HmApp& app) {
        list(app, 0, ";file://" + chapters.left_first.string() + ";;" + chapters.left_second.string() + ";");
      },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[0].chapters == std::vector<fs::path>{chapters.left_first, chapters.left_second},
            "empty entries of a list name nothing");
      });

  // The cameras the other way round: fifty frames a second on the left and twenty-five on the right. The
  // pairs come at the slower camera's rate whichever side it is on, and that is the pair's rate here.
  made_from(
      "the right camera the slower",
      "",
      [&](HmApp& app) {
        list(app, 0, "file://" + chapters.right.string());
        list(app, 1, "file://" + chapters.left_first.string() + ";file://" + chapters.left_second.string());
      },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[0].fps_n == 50 && from.cameras[1].fps_n == 25 &&
                from.cameras[1].chapters == std::vector<fs::path>{chapters.left_first, chapters.left_second},
            "fifty a second on the left, twenty-five on the right");
      });

  // A camera of H.264 beside one of HEVC: each camera's codec is its own chapter's.
  const fs::path avc = root / "right avc.mp4";
  WriteH264Camera(avc, 256, 128, 50, 16);
  made_from(
      "a right camera of H.264",
      "",
      [&](HmApp& app) { list(app, 1, "file://" + avc.string()); },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[0].codec == hm::gpu::VaVideoCodec::kHevc &&
                from.cameras[1].codec == hm::gpu::VaVideoCodec::kH264,
            "HEVC on the left and H.264 on the right");
        Expect(
            from.cameras[1].display_width == 256 && from.cameras[1].display_height == 128, "the H.264 camera's size");
      });
  made_from(
      "a left camera of H.264",
      "",
      [&](HmApp& app) {
        // The slower camera is then the right one's file on the left: the pair's rate is its 50.
        list(app, 0, "file://" + avc.string());
        app.config.multi_source_config[0].camera_fps_n = 50;
      },
      [&](const VaStereoSourceSettings& from) {
        Expect(
            from.cameras[0].codec == hm::gpu::VaVideoCodec::kH264 &&
                from.cameras[1].codec == hm::gpu::VaVideoCodec::kHevc,
            "H.264 on the left and HEVC on the right");
        Expect(from.cameras[0].fps_n == 50 && from.cameras[1].fps_n == 50, "both cameras at fifty");
      });
}

// The sinks' and the audio's functions, asked of an instance's bin.
void TheSinks() {
  NvDsSinkBin none{};
  Silent("a sink bin never made", [&] {
    Expect(!sink_bin_element(&none) && !sink_bin_tee(&none) && !sink_bin_takes_stitched_canvas(&none), "no element");
    for (guint branch = 0; branch <= MAX_SINK_BINS; ++branch)
      Expect(!sink_bin_branch_sink(&none, branch) && !sink_bin_branch_queue(&none, branch), "no branch");
    Expect(!sink_bin_first_input_pad(&none), "no input pad");
    set_rtsp_audio_sink_ids(nullptr, 0);
    prepare_webrtc_sinks_for_stop(nullptr);
    destroy_sink_bin();
  });
  std::string said = Says("sound for a network sink", [] {
    const gint ids[] = {3};
    set_rtsp_audio_sink_ids(ids, 1);
  });
  Expect(
      said == Refusal("set_rtsp_audio_sink_ids", "sound for its network sinks"), "sound for a network sink: " + said);

  std::vector<NvDsSinkSubBinConfig> sinks(3);
  sinks[1].enable = TRUE;
  sinks[1].type = NV_DS_SINK_FAKE;
  NvDsSinkBin bin{};
  Silent("the sinks of a source whose one sink discards", [&] {
    Expect(create_sink_bin(sinks.size(), sinks.data(), &bin, 0), "the bin is made");
  });
  if (!bin.bin)
    return;
  gst_object_ref_sink(bin.bin);
  Silent("the sinks' answers", [&] {
    Expect(sink_bin_element(&bin) == bin.bin && sink_bin_tee(&bin) == bin.tee, "the bin and its tee");
    Expect(!sink_bin_takes_stitched_canvas(&bin), "no stitched canvas");
    Expect(
        sink_bin_branch_sink(&bin, 1) == bin.sub_bins[1].sink &&
            sink_bin_branch_queue(&bin, 1) == bin.sub_bins[1].queue && bin.sub_bins[1].sink && bin.sub_bins[1].queue,
        "the branch in its sink's place");
    Expect(
        !sink_bin_branch_sink(&bin, 0) && !sink_bin_branch_queue(&bin, 2) && !sink_bin_branch_sink(&bin, MAX_SINK_BINS),
        "no branch in another place, or past the last");
    // Whatever lies behind the bin: of two bins side by side the first is zeros and the second other bytes,
    // and the first is asked for the branches that would begin where the second does.
    NvDsSinkBin beside[2];
    std::memset(&beside[0], 0, sizeof beside[0]);
    std::memset(&beside[1], 0x55, sizeof beside[1]);
    Expect(
        !sink_bin_branch_queue(&beside[0], MAX_SINK_BINS) && !sink_bin_branch_sink(&beside[0], MAX_SINK_BINS) &&
            !sink_bin_branch_queue(&beside[0], MAX_SINK_BINS + 1) &&
            !sink_bin_branch_sink(&beside[0], MAX_SINK_BINS + 1),
        "a branch past the last is none, whatever lies behind the bin");
    GstPad* pad = sink_bin_first_input_pad(&bin);
    GstPad* own = gst_element_get_static_pad(bin.sub_bins[1].sink, "sink");
    Expect(pad && pad == own, "the first input pad is the sink's own");
    if (pad)
      gst_object_unref(pad);
    if (own)
      gst_object_unref(own);
  });
  // The audio's branches for such an instance are made of nothing, where the sound is the sources' own.
  NvDsHmAudioBin audio{};
  NvDsHmAudioConfig audio_config{};
  audio_config.src = SRC_SOURCE_BIN;
  NvDsSrcParentBin sources{};
  Silent("the audio of an instance whose sinks take no sound", [&] {
    Expect(create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &bin), "made of nothing");
  });
  const NvDsHmAudioBin no_audio{};
  Expect(std::memcmp(&audio, &no_audio, sizeof audio) == 0, "the audio's bin is as it was");
  // A sound that is not the sources' own is refused by name for this instance too, though it would take
  // none: with such a sound the application makes its whole pipeline again at a seek (unit 29).
  for (const guint other : {guint(SRC_DEFAULT), guint(SRC_FILE), guint(3)}) {
    NvDsHmAudioConfig elsewhere = audio_config;
    elsewhere.src = other;
    said = Says("the audio of a sound that is not the sources' own", [&] {
      Expect(!create_hmaudio_bin(nullptr, &elsewhere, &audio, &sources, sinks.data(), &bin), "refused");
    });
    const std::string what =
        "sound from anything but a camera's own recorded track (src " + std::to_string(other) + ", not 2)";
    Expect(
        said == Refusal("create_hmaudio_bin", what.c_str()),
        "a sound from source kind " + std::to_string(other) + ": " + said);
    Expect(std::memcmp(&audio, &no_audio, sizeof audio) == 0, "the audio's bin is as it was after the refusal");
  }
  said = Says("the audio of an instance with no sinks", [&] {
    Expect(!create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &none), "refused");
  });
  Expect(said == Refusal("create_hmaudio_bin", "the audio's branches"), "the audio without sinks: " + said);
  {
    // A sink that is no sink that discards: sound for it is not made yet.
    NvDsSinkBin other = bin;
    GstElement* identity = gst_element_factory_make("identity", nullptr);
    other.sub_bins[2].sink = identity;
    said = Says("the audio of an instance with another sink", [&] {
      Expect(!create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &other), "refused");
    });
    Expect(said == Refusal("create_hmaudio_bin", "the audio's branches"), "the audio for another sink: " + said);
    gst_object_unref(gst_object_ref_sink(identity));
  }
  gst_object_unref(bin.bin);

  // What the builder refuses is said in one line, and nothing is made.
  const auto refused = [&](std::vector<NvDsSinkSubBinConfig> configs, guint index, const char* what) {
    NvDsSinkBin made{};
    const std::string words = Says(what, [&] {
      Expect(!create_sink_bin(configs.size(), configs.data(), &made, index), std::string(what) + ": no bin");
    });
    Expect(words == Refusal("create_sink_bin", what), std::string(what) + ": " + words);
    Expect(std::memcmp(&made, &none, sizeof made) == 0, std::string(what) + ": the bin is as it was");
  };
  auto window = sinks;
  window[1].type = NV_DS_SINK_RENDER_DRM;
  refused(window, 0, "a sink of type 5");
  // An archive is the archives' bin's to make (unit 26), and so is a render sink, which is Program's
  // preview (unit 28): from the context its bin belongs to. A bin that is in no stage's pipeline has none,
  // and nothing is made.
  for (const NvDsSinkType type : {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_RENDER_EGL}) {
    const std::string what = type == NV_DS_SINK_ENCODE_FILE ? "an archive" : "a render sink";
    auto file = sinks;
    file[1].type = type;
    NvDsSinkBin made{};
    said = Says(what + " outside a stage", [&] {
      Expect(!create_sink_bin(file.size(), file.data(), &made, 0), "no bin for " + what + " outside a stage");
    });
    Expect(
        said ==
            "The sinks' bin could not be made: The archives' sinks were asked for outside the pipeline of a "
            "stage (create_sink_bin)\n",
        what + " outside a stage: " + said);
    Expect(std::memcmp(&made, &none, sizeof made) == 0, what + " outside a stage: the bin is as it was");
    // Without a place for the bin no context is looked for: the sinks' own refusal, whatever the
    // configuration holds.
    said = Says(what + " without a place", [&] {
      Expect(!create_sink_bin(file.size(), file.data(), nullptr, 0), "no bin for " + what + " without a place");
    });
    Expect(
        said ==
            "The sinks' bin could not be made: The sinks' bin was asked for without its configuration or its "
            "place (create_sink_bin)\n",
        what + " without a place: " + said);
  }
  // A graph that prepares a stitching calibration has the archives' sinks where an archive or a render sink
  // is enabled (unit 30b), closed where the graph is retired for its calibration and open where it is kept:
  // they are the archives' bin's to make, from the context the bin belongs to, as on a graph that plays, and
  // a bin that is in no stage's pipeline has none. A sink that discards is made on such a graph as on a graph
  // that plays.
  {
    namespace calibration = hm::application::amd::calibration;
    for (const calibration::Record record : {calibration::Record::kPrepares, calibration::Record::kKept}) {
      calibration::GraphBegan(record);
      for (const NvDsSinkType type : {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_RENDER_EGL}) {
        const std::string what = std::string(type == NV_DS_SINK_ENCODE_FILE ? "an archive" : "a render sink") +
            " on a graph that calibrates, outside a stage";
        auto file = sinks;
        file[1].type = type;
        NvDsSinkBin made{};
        said = Says(what, [&] {
          Expect(!create_sink_bin(file.size(), file.data(), &made, 0), "no bin for " + what);
        });
        Expect(
            said ==
                "The sinks' bin could not be made: The archives' sinks were asked for outside the pipeline of a "
                "stage (create_sink_bin)\n",
            what + ": the archives' own sentence, and no refusal of the graph: " + said);
        Expect(std::memcmp(&made, &none, sizeof made) == 0, what + ": the bin is as it was");
      }
      NvDsSinkBin discards{};
      Silent("a sink that discards on a graph that calibrates", [&] {
        Expect(create_sink_bin(sinks.size(), sinks.data(), &discards, 0), "the bin is made on a graph that calibrates");
      });
      if (discards.bin)
        gst_object_unref(gst_object_ref_sink(discards.bin));
    }
    calibration::GraphBegan(calibration::Record::kPlays);
  }
  // A player scan's graph discards too (unit 31f): an archive or a render sink on it is refused in the
  // scan's own words, and a sink that discards is made on it as on a graph that plays.
  {
    namespace calibration = hm::application::amd::calibration;
    calibration::GraphBegan(calibration::Record::kScans);
    for (const NvDsSinkType type : {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_RENDER_EGL}) {
      auto file = sinks;
      file[1].type = type;
      refused(file, 0, "an archive or a preview on a player scan's graph");
    }
    NvDsSinkBin discards{};
    Silent("a sink that discards on a player scan's graph", [&] {
      Expect(create_sink_bin(sinks.size(), sinks.data(), &discards, 0), "the bin is made on a player scan's graph");
    });
    if (discards.bin)
      gst_object_unref(gst_object_ref_sink(discards.bin));
    calibration::GraphBegan(calibration::Record::kPlays);
  }
  auto two = sinks;
  two[2] = two[1];
  refused(two, 0, "more than one sink for a source");
  refused(sinks, 1, "a source without a sink");
  said = Says("no configuration", [&] {
    NvDsSinkBin made{};
    Expect(!create_sink_bin(1, nullptr, &made, 0), "no bin without a configuration");
  });
  Expect(
      said ==
          "The sinks' bin could not be made: The sinks' bin was asked for without its configuration or its place "
          "(create_sink_bin)\n",
      "no configuration: " + said);

  // The run's last record is the sinks' to say when they are destroyed, once.
  namespace run = hm::application::amd::run;
  const std::string printed = Written(STDOUT_FILENO, [&] {
    run::Begin({});
    Expect(!run::Recording(), "a new run has no camera's recordings");
    run::PictureOut(0);
    run::EndOut();
    destroy_sink_bin();
    destroy_sink_bin();
  });
  Expect(
      printed == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\nHSTREAM_AMD_COMPLETE frames=1 track-observations=0\n",
      "the run's records through the sinks' side: " + printed);
}

// The windows of a context that has a render sink. The application makes no window on AMD: the preview's
// sink has one of its own, or is given the launch's. What is opened is the display of a launch that draws
// into no window, on the launch's device, which is the hardware cases': here, what is asked before it.
void TheWindowsOfARenderSink(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "windows", chapters);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  NvDsConfig& config = context->config;
  config.num_sink_sub_bins = 2;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_FAKE;
  // A render sink that is off takes no window; nor does a sink that draws without a window system, which
  // is refused where the sinks are made. The environment is not read for such a context: a value that
  // nothing takes changes nothing.
  config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_RENDER_EGL;
  application.render_window = 41943046;
  setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "2", 1);
  for (const bool off : {true, false}) {
    config.sink_bin_sub_bin_config[1].enable = off ? FALSE : TRUE;
    if (!off)
      config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_RENDER_DRM;
    Silent("the windows of a context no sink of which takes one", [&] {
      Expect(preview->OpenWindows(contexts).ok(), "nothing to open");
      std::map<int, guintptr> made;
      preview->MakeWindows(contexts, 0, made, nullptr);
      preview->MakeWindows(contexts, 5, made, nullptr);
      Expect(made.empty(), "no window is made");
    });
  }
  config.sink_bin_sub_bin_config[1].enable = TRUE;
  config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_RENDER_EGL;
  // With a render sink the environment is read, in the AMD launcher's words.
  absl::Status opened;
  Silent("an environment the preview does not take", [&] { opened = preview->OpenWindows(contexts); });
  Expect(
      absl::IsInvalidArgument(opened) && opened.message() == "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
      "the environment's refusal is the launcher's: " + opened.ToString());
  // A launch that draws into a window opens no display: its sink opens its own.
  for (const char* value : {"0", static_cast<const char*>(nullptr)}) {
    if (value)
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", value, 1);
    else
      unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
    Silent("the display of a launch that draws into a window", [&] {
      Expect(preview->OpenWindows(contexts).ok(), "nothing to open");
    });
  }
  // The launch's own window is the first context's, said in the words NVIDIA's side says it with, and no
  // other context gets one; a launch that names none gets none.
  std::map<int, guintptr> made;
  std::string printed;
  Silent("the launch's window", [&] {
    printed = Written(STDOUT_FILENO, [&] {
      preview->MakeWindows(contexts, 0, made, nullptr);
      preview->MakeWindows(contexts, 1, made, nullptr);
    });
  });
  Expect(
      printed == "Using external render window id: 41943046\n" && made == (std::map<int, guintptr>{{0, 41943046}}),
      "the launch's window is the first context's, and is said once: " + printed);
  application.render_window = 0;
  made.clear();
  Silent("a launch without a window of its own", [&] {
    preview->MakeWindows(contexts, 0, made, nullptr);
    Expect(made.empty(), "no window is made, and none is recorded");
  });
  // No preview of Program stands in a stage that has made no sinks: no sink takes a window, and none is
  // there to capture.
  Silent("a window for a preview that does not stand", [&] {
    Expect(preview->GiveRenderSinksWindow(contexts, 7) == 0, "no sink took the window");
    bool release = true;
    Expect(preview->CaptureProgramSink(contexts, release) == nullptr && !release, "and none is there to capture");
    Expect(preview->CaptureSourceSink(contexts, 0) == nullptr, "nor a camera's");
  });
  // A sink past the configuration's count is not the configuration's.
  config.num_sink_sub_bins = 1;
  setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "2", 1);
  Silent("a render sink past the count", [&] { Expect(preview->OpenWindows(contexts).ok(), "nothing to open"); });
  // A stage's list may hold an empty place, as the application's does while a context is replaced: it
  // takes no window and is asked nothing.
  const std::vector<std::shared_ptr<HmApp>> with_none{nullptr, context};
  Silent("the windows of a list with an empty place", [&] {
    Expect(preview->OpenWindows(with_none).ok(), "nothing to open beside an empty place");
    std::map<int, guintptr> made;
    preview->MakeWindows(with_none, 0, made, nullptr);
    preview->MakeWindows(with_none, 1, made, nullptr);
    Expect(made.empty(), "no window is made for an empty place or beside one");
  });
  unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
}

// A launch's preview channels across a seek (Preview.cpp, unit 29), with sinks and sources that stand and
// nothing playing. The builder attaches Program's channel and a channel a camera; Stitched's and a camera's
// take a place in the process's pause and in the run's seek, and Program's takes none: its output is the
// sinks'. Before the application replaces the sources it forgets the cameras' routes and records; the
// cameras' channels stand outside the sources' element, and the builder, asked for the cameras alone
// afterwards, finds each and publishes it again: its route and its record are back, and it has the one
// place in the pause and in the seek it had.
void ThePreviewsChannelsAcrossASeek(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  using namespace hm::application::amd;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "channels", chapters);
  // Program's stage: its render sink is Program's preview.
  OfProgramsStage(*context);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  NvDsConfig& config = context->config;
  NvDsPipeline& pipeline = context->pipeline;
  NvDsSrcParentBin& sources = pipeline.multi_src_bin;
  NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
  pipeline.pipeline = gst_pipeline_new("channels");
  // An instance's sinks with a render sink, made as the seam makes them but for the device's encoders,
  // which a preview does not read: Program's channel is the application's own.
  config.num_sink_sub_bins = 1;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
  ArchiveLaunch launch;
  launch.program = {3840, 2160, 25, 1};
  launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
  launch.pending_events = 16;
  launch.default_keyframe_interval = 60;
  const size_t sought_before = RunSeek::OfTheRun().Parties();
  const size_t paused_before = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
  absl::Status made;
  Silent("the sinks of an instance with a render sink", [&] {
    made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
  });
  Expect(made.ok(), "the sinks with a render sink are made: " + made.ToString());
  if (!made.ok())
    return;
  gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
  Expect(
      RunSeek::OfTheRun().Parties() == sought_before + 1 &&
          RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused_before + 1,
      "the instance's sinks have their place in the run's seek and in the process's pause");
  SilentButForTheMux("the sources of a launch with channels", [&] {
    Expect(create_multi_source_bin(2, config.multi_source_config, &sources), "the sources are made");
  });
  GstElement* behind = gst_element_factory_make("fakesink", "behind_the_sources");
  if (!Element(&sources) || !behind)
    return;
  gst_bin_add_many(GST_BIN(pipeline.pipeline), Element(&sources), behind, nullptr);
  Expect(gst_element_link(Element(&sources), behind), "something stands behind the sources");

  application.windows["program"] = 41943047;
  application.windows["source0"] = 41943048;
  application.windows["source1"] = 41943049;
  const auto names = [&] {
    std::string text;
    for (const auto& [name, channel] : application.channels)
      text += (text.empty() ? "" : " ") + name;
    return text;
  };
  const size_t sought = RunSeek::OfTheRun().Parties();
  const size_t paused = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
  absl::Status built;
  std::string printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); });
  Expect(built.ok(), "the preview of Program and two cameras is built: " + built.ToString());
  if (!built.ok())
    return;
  Expect(names() == "program source0 source1", "Program's channel and a channel a camera are recorded: " + names());
  Expect(
      printed.find(" routes=3\n") != std::string::npos && printed.find("status=unavailable") == std::string::npos,
      "three routes, and no camera without a source: " + printed);
  Expect(
      RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused + 2,
      "each camera's channel has a place in the process's pause, and Program's none of its own");
  Expect(
      RunSeek::OfTheRun().Parties() == sought + 2,
      "each camera's channel has a place in the run's seek, and Program's none of its own");
  GstElement* tee = gst_bin_get_by_name(GST_BIN(pipeline.pipeline), kCameraPreviewTee);
  Expect(tee != nullptr, "the cameras' tee stands behind the sources");
  std::map<std::string, GstElement*> elements;
  for (const auto& [name, channel] : application.channels)
    elements[name] = channel.sink;
  // The sense of a camera's channel's place in the process's pause (unit 28b): the run's pause pauses the
  // output behind the channel, and its resume lets it go on. The output is the test's own, lent to the
  // channel as the sinks lend Program's: the opener the builder gives a channel is the AMD launcher's, which
  // asks a device.
  {
    auto controls = std::make_shared<preview_test::Controls>();
    preview_test::StandIn output(controls);
    LendPreviewOutput(elements["source0"], &output);
    controls->Clear();
    Silent("the process's pause with a camera's channel standing", [&] { set_uri_playlist_process_paused(TRUE); });
    std::string asked;
    for (const std::string& call : controls->Calls())
      asked += "[" + call + "]";
    Expect(asked == "[paused 1]", "the run's pause pauses the output behind a camera's channel: " + asked);
    Silent("the resume with a camera's channel standing", [&] { set_uri_playlist_process_paused(FALSE); });
    asked.clear();
    for (const std::string& call : controls->Calls())
      asked += "[" + call + "]";
    Expect(asked == "[paused 1][paused 0]", "and the run's resume lets it go on: " + asked);
    TakeBackPreviewOutput(elements["source0"], &output, false);
  }

  // The application's seek, as far as the preview sees it: the cameras' routes and records are forgotten,
  // the sources are replaced, and the builder is asked for the cameras alone.
  for (auto channel = application.channels.begin(); channel != application.channels.end();) {
    if (channel->first.rfind("source", 0) == 0) {
      application.routes.forget_route(channel->first);
      channel = application.channels.erase(channel);
    } else {
      ++channel;
    }
  }
  Expect(names() == "program", "the application has forgotten the cameras' channels");
  Silent("the sources go at a seek", [&] {
    Expect(SeekRemove(&sources, pipeline.pipeline), "the sources are taken out");
  });
  SilentButForTheMux("the sources come at a seek", [&] {
    Expect(
        SeekCreate(&sources, pipeline.pipeline, 2, config.multi_source_config), "and new ones are made in their place");
  });
  if (tee && Element(&sources))
    Expect(gst_element_link(Element(&sources), tee), "the new sources feed the cameras' tee, which stood");
  printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, true, false); });
  Expect(built.ok(), "the cameras alone are attached again: " + built.ToString());
  Expect(names() == "program source0 source1", "the cameras' channels are recorded again: " + names());
  bool same = true;
  for (const auto& [name, channel] : application.channels)
    same = same && elements.count(name) && elements[name] == channel.sink;
  Expect(same, "each by the element that stood through the seek");
  Expect(
      RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused + 2,
      "a camera's channel that is published again has the one place in the process's pause it had");
  Expect(RunSeek::OfTheRun().Parties() == sought + 2, "and the one place in the run's seek");
  // Its route is the owner's again.
  Expect(
      application.routes.select_current("source1", application.routes.operation_generation() + 1, {}).status ==
          hm::preview::RouteOwner::Status::kActivated,
      "a camera's route is taken again: the channel can be selected");
  // A second seek: the same again, with no place added.
  for (auto channel = application.channels.begin(); channel != application.channels.end();) {
    if (channel->first.rfind("source", 0) == 0) {
      application.routes.forget_route(channel->first);
      channel = application.channels.erase(channel);
    } else {
      ++channel;
    }
  }
  // This time the launch also names a window for a camera the graph has not: the builder says so as
  // NVIDIA's says it, under the request the application's routes stand at, which is not nought here.
  application.windows["source2"] = 41943050;
  printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, true, false); });
  Expect(
      built.ok() && names() == "program source0 source1" &&
          RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused + 2 &&
          RunSeek::OfTheRun().Parties() == sought + 2,
      "a second seek adds no place either");
  Expect(
      application.routes.operation_generation() != 0 &&
          printed.find(
              "HSTREAM_PREVIEW channel=source2 status=unavailable generation=" +
              std::to_string(application.routes.operation_generation()) +
              " message=no active camera source for XID 41943050\n") != std::string::npos,
      "a window for a camera the graph has not is said under the routes' request: " + printed);
  application.windows.erase("source2");
  Expect(
      application.routes.selected_channel() == "source1",
      "and the camera that was selected is still the selected one: " + application.routes.selected_channel());
  // A seek begins at every party: no output is open, so there is nothing to retire.
  Silent("a seek across channels with no output", [&] {
    Expect(RunSeek::OfTheRun().Begin(7).ok(), "a seek begins across the channels");
    RunSeek::OfTheRun().Flushed();
    RunSeek::OfTheRun().End();
  });
  // The stage ends: the channels leave the pause and the seek, and the sinks when they are forgotten.
  Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
  Expect(
      RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused && RunSeek::OfTheRun().Parties() == sought,
      "the channels have left the pause and the seek at the stage's end");
  if (tee)
    gst_object_unref(tee);
  application.routes.forget_routes();
  application.channels.clear();
  Silent("the launch's sinks and sources go", [&] {
    ForgetLaunchArchiveSinks();
    release_uri_playlist_generation_state(&sources);
  });
  Expect(
      RunSeek::OfTheRun().Parties() == sought_before &&
          RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused_before,
      "and the sinks with them");
  gst_object_unref(pipeline.pipeline);
  pipeline.pipeline = nullptr;
  application.stage_contexts[0].clear();
}

// The desktop's preview map in a launch whose instance keeps the game's map for its archives (Preview.cpp,
// unit 31e): the builder takes the map the sinks' element keeps, as the AMD launcher hands its archives' map
// to its preview, and the preview's map is ready though this test's game has none to load. Where the element
// keeps none the builder loads its own: of this game it says that there is none. That a launch with both
// maps loads the game's map once is not held here, where a second load would say nothing: the count of the
// tool's runs holds it on a Radeon (`rink_maps_preview` of AmdRestPreviewCases.py).
// A stage that only stitches takes neither (unit 29b): its render sink is the stitched monitor, which draws
// no map. The last pass hands such a stage's sinks a map, which no launch does (the start-up refuses an
// archive beside the monitor): the builder asks for none, says nothing of one and has none.
void ThePreviewTakesTheArchivesMap(const fs::path& games, const Chapters& chapters) {
  using namespace hm::application::amd;
  setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
  setenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "7", 1);
  struct Pass {
    bool programs;
    bool kept;
    const char* name;
  };
  for (const Pass& pass : {Pass{true, true, "mapped"}, Pass{true, false, "unmapped"}, Pass{false, true, "monitor"}}) {
    const bool kept = pass.kept;
    const std::string name = pass.name;
    Application application;
    application.rink_requested = true;
    const auto preview = application.MakePreview();
    const auto context = Context(games, name, chapters);
    // Program's stage: its render sink is Program's preview. A context as it is made only stitches.
    if (pass.programs)
      OfProgramsStage(*context);
    application.stage_contexts[0] = {context};
    const std::vector<std::shared_ptr<HmApp>> contexts{context};
    NvDsConfig& config = context->config;
    NvDsPipeline& pipeline = context->pipeline;
    NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
    pipeline.pipeline = gst_pipeline_new(name.c_str());
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
    ArchiveLaunch launch;
    launch.program = {3840, 2160, 25, 1};
    launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
    launch.pending_events = 16;
    launch.default_keyframe_interval = 60;
    absl::Status made;
    Silent("the sinks of an instance with a render sink", [&] {
      made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
    });
    Expect(made.ok(), name + ": the sinks with a render sink are made: " + made.ToString());
    if (!made.ok())
      break;
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    // The map an instance that writes archives keeps with its sinks' element (ArchiveRinkMap.h).
    auto archives = std::make_shared<ArchiveRinkMap>();
    archives->map = std::make_shared<hm::stitching::PlaybackRinkMap>();
    if (kept)
      Expect(KeepArchiveRinkMap(sinks.bin, archives, 0, {}), "the instance's sinks keep the game's map");
    application.windows[pass.programs ? "program" : "stitched"] = pass.programs ? 41943047 : 41943048;
    absl::Status built;
    std::string said;
    const std::string complained = Written(
        STDERR_FILENO, [&] { said = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); }); });
    Expect(
        built.ok(),
        name +
            (pass.programs ? ": Program's preview with the desktop's map is built: "
                           : ": the stitched monitor with the desktop's map asked for is built: ") +
            built.ToString());
    const bool ready = said.find("HSTREAM_RINK_MAP status=ready teams=unknown run=7\n") != std::string::npos;
    const bool unavailable = complained.find("HSTREAM_RINK_MAP status=unavailable run=7 message=") != std::string::npos;
    if (!pass.programs)
      Expect(
          said.find("HSTREAM_RINK_MAP") == std::string::npos &&
              complained.find("HSTREAM_RINK_MAP") == std::string::npos && !application.rink_active,
          "a stage that only stitches takes no map, the one its sinks' element keeps no more than a load: " + said +
              complained);
    else if (kept)
      Expect(
          ready && !unavailable && application.rink_active,
          "the preview's map is the one its instance's sinks keep, of a game that has none to load: " + said +
              complained);
    else
      Expect(
          !ready && unavailable && !application.rink_active,
          "a preview whose instance keeps no map loads its own, which this game has not: " + said + complained);
    Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
    application.routes.forget_routes();
    application.channels.clear();
    Silent("the launch's sinks go", [&] { ForgetLaunchArchiveSinks(); });
    gst_object_unref(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    application.stage_contexts[0].clear();
  }
  unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
}

// The game's rink map on the archive of a stage whose stream is the panorama: the stitched-only job's (unit
// 31g). The sinks' side keeps the launch's map with the instance's element, together with the application's
// own install for the context that holds the sinks (Sinks.cpp), and the element asks for that install as it
// goes up, once a bin. On such a stage the application's install (OutputRinkMap.cpp) finds neither a play
// tracker nor a tracker: it marks the pipeline and puts its one probe behind the stitcher, where every
// panorama is given a snapshot of no player. So the panel on the job's archive is the shared application's:
// it ends in the words of a frame that has no track, where the stitched archive of Program's line, whose
// frames carry no snapshot, ends in the words of one that waits for tracks. The AMD side leaves nothing of
// the install out on this stage. Held here: that the side's own functions ask for the application's install
// on a stage that only stitches, once a bin; and, by the two statements of its source, that the sinks' side
// loads the map for every instance that writes an archive on a graph whose outputs are open (those of a
// graph a calibration retires are closed, unit 30b) and keeps it with that install for every instance whose
// sinks it made, whatever the stage's stream is.
void TheMapOfAStageThatOnlyStitches(const fs::path& games, const Chapters& chapters, const char* sinks_source) {
  using namespace hm::application::amd;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "job-map", chapters);
  application.stage_contexts[0] = {context};
  Expect(InstanceStreamIsThePanorama(context->config), "the map's stage only stitches: its stream is the panorama");
  // The section the configurator writes the game's directory into, for the stitcher on or off
  // (TheConfiguratorsGameDirectory): the structural file's own.
  Expect(
      context->configurator().config()["pipeline"]["hmstitcher"].IsMap(),
      "the structural file gives a launch's pipeline the stitcher's section");
  NvDsPipeline& pipeline = context->pipeline;
  NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
  pipeline.pipeline = gst_pipeline_new("job-map");
  // The stitcher as far as the application's install reads it: an element with a pad `src`.
  GstElement* const stitcher = gst_element_factory_make("identity", "hmstitcher0");
  gst_bin_add(GST_BIN(pipeline.pipeline), stitcher);
  pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
  GstPad* const behind = gst_element_get_static_pad(stitcher, "src");
  // The sinks of the stitched-only job: the stitched archive alone, in the side's own bin.
  NvDsSinkSubBinConfig configs[MAX_SINK_BINS] = {};
  configs[5].enable = TRUE;
  configs[5].type = NV_DS_SINK_ENCODE_STITCHED_FILE;
  ArchiveSinksOutputs outputs;
  outputs.pending_events = 16;
  outputs.open_program =
      [](guint, GstElement*, ArchivePictureTaken) -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
    return absl::InternalError("no picture comes in this test");
  };
  outputs.open_stitched =
      [](guint, const GstCaps*, ArchivePictureTaken) -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
    return absl::InternalError("no panorama comes in this test");
  };
  const absl::Status made = MakeArchiveSinks(MAX_SINK_BINS, configs, &sinks, 0, std::move(outputs));
  Expect(made.ok() && sinks.bin, "the sinks of a stitched archive alone are made: " + made.ToString());
  if (made.ok() && sinks.bin) {
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    auto archives = std::make_shared<ArchiveRinkMap>();
    archives->settings.enabled = true;
    archives->map = std::make_shared<hm::stitching::PlaybackRinkMap>();
    const auto marked = [&] {
      return g_object_get_data(G_OBJECT(pipeline.pipeline), "hstream-output-rink-map") != nullptr;
    };
    const auto probes = [&] { return GST_PAD_CAST(behind)->num_probes; };
    Expect(
        KeepArchiveRinkMap(sinks.bin, archives, 0, TheRinkMapInstall(&sinks)),
        "the sinks of a stage that only stitches keep the launch's map, with the application's install");
    Expect(!marked() && probes() == 0, "nothing is installed before the sinks go up");
    std::string complained;
    bool up = false;
    complained = Written(STDERR_FILENO, [&] {
      up = gst_element_set_state(pipeline.pipeline, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
    });
    Expect(up, "the sinks of a stage that only stitches go up with their map");
    Expect(
        marked() && probes() == 1,
        "the application's install is asked for on a stage that only stitches: the pipeline has its mark, and "
        "one probe stands behind the stitcher (" +
            std::to_string(probes()) + ")");
    Expect(
        complained.find("HSTREAM_OUTPUT_RINK_MAP") == std::string::npos,
        "and the install says of no map that it is unavailable: " + complained);
    // Once a bin: down and up again, nothing more is asked for.
    bool again = false;
    Silent("the sinks of a stage that only stitches go down and up", [&] {
      again = gst_element_set_state(pipeline.pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE &&
          gst_element_set_state(pipeline.pipeline, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
    });
    Expect(again && probes() == 1, "sinks that go up again ask for nothing more: " + std::to_string(probes()));
    // Such a stage has neither of the two bins the install's probe stands behind on Program's stage, the play
    // tracker's and the tracker's: the stitcher's pad is the one place the install finds.
    Expect(
        !pipeline.dsplaytracker_bin.bin && !pipeline.common_elements.tracker_bin.bin,
        "a stage that only stitches has no play tracker's bin and no tracker's");
  }
  gst_element_set_state(pipeline.pipeline, GST_STATE_NULL);
  gst_object_unref(behind);
  pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
  gst_object_unref(pipeline.pipeline);
  pipeline.pipeline = nullptr;
  application.stage_contexts[0].clear();
  // The side's two statements (Sinks.cpp), each once and under no test of the stage's stream: the map is
  // loaded for an instance that writes an archive and whose outputs are open, and kept with the application's
  // install where the sinks were made.
  std::ifstream file(sinks_source);
  std::stringstream read;
  read << file.rdbuf();
  std::string code;
  for (const char letter : read.str())
    if (!std::isspace(static_cast<unsigned char>(letter)))
      code.push_back(letter);
  Expect(!code.empty(), std::string("the sinks' source is read: ") + sinks_source);
  const auto once = [&](const std::string& words) {
    const size_t first = code.find(words);
    return first != std::string::npos && code.find(words, first + 1) == std::string::npos;
  };
  Expect(
      once("if(archives&&open){constautoloaded=LoadArchiveRinkMap(document);if(!loaded.ok())returnloaded.status();"
           "rink_map=*loaded;}") &&
          once("LoadArchiveRinkMap("),
      "the sinks' side loads the map for every instance that writes an archive and whose outputs are open, "
      "under no test of the stage's stream");
  Expect(
      once("if(made.ok())KeepArchiveRinkMap(bin->bin,rink_map,launch->device.device,TheRinkMapInstall(bin));"
           "returnmade;") &&
          once("KeepArchiveRinkMap(") && once("TheRinkMapInstall("),
      "the sinks' side keeps the map with the application's install wherever the sinks were made, under no "
      "other test");
}

// create_sink_bin reads the graph's record (unit 30b), held here without a device by the one thing an open
// instance reads of the game before the launch's device is asked for: the archives' rink map. The game's
// settings turn the map on and the game has none, so an instance whose outputs are open says the record of a
// map that cannot be loaded, and one whose outputs are closed loads none and says nothing. Whether the sinks
// are then made is the device's to say, which this test has not.
void TheSinksReadTheGraphsRecord(const fs::path& games, const Chapters& chapters) {
  using namespace hm::application::amd;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "record", chapters, "output:\n  rink-map:\n    enable: true\n");
  OfProgramsStage(*context);
  application.stage_contexts[0] = {context};
  NvDsConfig& config = context->config;
  NvDsSinkBin& sinks = context->pipeline.instance_bins[0].sink_bin;
  config.num_sink_sub_bins = 1;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_ENCODE_FILE;
  struct Row {
    calibration::Record record;
    bool loads;
    const char* what;
  };
  for (const Row& row :
       {Row{calibration::Record::kPlays, true, "a graph that plays"},
        Row{calibration::Record::kKept, true, "a graph that calibrates and is kept"},
        Row{calibration::Record::kPrepares, false, "a graph that is retired for its calibration"}}) {
    calibration::GraphBegan(row.record);
    const std::string complained = Written(STDERR_FILENO, [&] {
      Written(STDOUT_FILENO, [&] { create_sink_bin(1, config.sink_bin_sub_bin_config, &sinks, 0); });
    });
    const bool said = complained.find("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=") != std::string::npos;
    Expect(
        said == row.loads,
        std::string(row.what) + (row.loads ? ": its sinks load the archives' map" : ": its sinks load no map") + ": " +
            complained);
    if (sinks.bin)
      gst_object_unref(gst_object_ref_sink(sinks.bin));
    Silent("the sinks go", [&] { ForgetLaunchArchiveSinks(); });
    std::memset(static_cast<void*>(&sinks), 0, sizeof sinks);
  }
  calibration::GraphBegan(calibration::Record::kPlays);
  application.stage_contexts[0].clear();
}

// The preview of a graph a calibration retires, and of the graph that replaces it on the same context (unit
// 30b): the closed sinks and a closed build, which publishes every channel the launch names, attaches and
// shows none and reads nothing of the game; then the open sinks and an ordinary build, with the same preview.
// The retired graph has its cameras, made as the application makes them, with a window for one: a closed
// build publishes that camera's channel and puts nothing behind the cameras.
void ThePreviewOfAGraphACalibrationRetires(const fs::path& games, const Chapters& chapters) {
  using namespace hm::application::amd;
  setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
  setenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "9", 1);
  Application application;
  application.rink_requested = true;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "retired", chapters);
  // Program's stage: its render sink is Program's preview.
  OfProgramsStage(*context);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  NvDsConfig& config = context->config;
  NvDsPipeline& pipeline = context->pipeline;
  NvDsSrcParentBin& sources = pipeline.multi_src_bin;
  NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
  config.num_sink_sub_bins = 1;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
  ArchiveLaunch launch;
  launch.program = {3840, 2160, 25, 1};
  launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
  launch.pending_events = 16;
  launch.default_keyframe_interval = 60;
  application.windows["program"] = 41943047;
  application.windows["stitched"] = 41943048;
  application.windows["source0"] = 41943049;
  const auto map_said = [](const std::string& text) { return text.find("HSTREAM_RINK_MAP") != std::string::npos; };
  // The launch's own selection, as the application gives it to its route owner before the first graph.
  Expect(application.routes.initialize_selection("program", 1), "the launch's channel is the selection");

  // The graph the application retires. Its cameras first, made by the seam's own builder and standing in the
  // pipeline with something behind them, as the cameras of a launch's graph stand before its stitcher.
  pipeline.pipeline = gst_pipeline_new("retired");
  SilentButForTheMux("the cameras of a graph that is retired", [&] {
    Expect(create_multi_source_bin(2, config.multi_source_config, &sources), "the retired graph's cameras are made");
  });
  GstElement* const cameras = hm::sources::Element(&sources);
  GstElement* const behind = gst_element_factory_make("fakesink", "behind_the_cameras");
  Expect(cameras && behind, "the retired graph has its cameras and something behind them");
  if (cameras && behind) {
    gst_bin_add_many(GST_BIN(pipeline.pipeline), cameras, behind, nullptr);
    Expect(gst_element_link(cameras, behind), "something stands behind the retired graph's cameras");
    // No device is asked in this test: the cameras and what stands behind them stay as they are made when
    // the pipeline's state is asked below, which is asked of the sinks.
    gst_element_set_locked_state(cameras, TRUE);
    gst_element_set_locked_state(behind, TRUE);
  }
  // The record the sources' side said of it, and its sinks closed.
  calibration::GraphBegan(calibration::Record::kPrepares);
  launch.closed = true;
  absl::Status made;
  Silent("the closed sinks of an instance with a render sink", [&] {
    made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
  });
  Expect(made.ok(), "the closed sinks with a render sink are made: " + made.ToString());
  if (made.ok()) {
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    absl::Status built;
    std::string said;
    const std::string complained = Written(
        STDERR_FILENO, [&] { said = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, true); }); });
    Expect(built.ok(), "the preview of a graph a calibration retires is built, closed: " + built.ToString());
    Expect(
        !map_said(said) && !map_said(complained) && !application.rink_active,
        "a closed build reads no rink map and says nothing of one: " + said + complained);
    Expect(
        application.channels.count("program") == 1 && application.channels.count("stitched") == 1 &&
            application.channels.count("source0") == 1,
        "a closed build publishes every channel the launch names a window for, a camera's among them");
    if (const auto stitched = application.channels.find("stitched"); stitched != application.channels.end())
      Expect(
          stitched->second.sink && !GST_OBJECT_PARENT(stitched->second.sink),
          "Stitched's channel of a closed build stands in no graph");
    // A camera's channel of a closed build is in no graph either, and nothing is put behind the cameras of
    // the graph that is retired: an attached channel would open its output on that graph's pictures.
    if (const auto camera = application.channels.find("source0"); camera != application.channels.end())
      Expect(
          camera->second.sink && !GST_OBJECT_PARENT(camera->second.sink),
          "a camera's channel of a closed build stands in no graph");
    {
      GstElement* tee = gst_bin_get_by_name(GST_BIN(pipeline.pipeline), kCameraPreviewTee);
      Expect(tee == nullptr, "a closed build puts no tee behind the retired graph's cameras");
      if (tee)
        gst_object_unref(tee);
      GstPad* in = behind ? gst_element_get_static_pad(behind, "sink") : nullptr;
      GstPad* before = in ? gst_pad_get_peer(in) : nullptr;
      Expect(
          before && GST_OBJECT_PARENT(before) == GST_OBJECT(cameras),
          "and what stood behind the cameras still stands there, with nothing between");
      if (before)
        gst_object_unref(before);
      if (in)
        gst_object_unref(in);
    }
    if (const auto program = application.channels.find("program"); program != application.channels.end()) {
      Expect(
          program->second.sink && GST_OBJECT_PARENT(program->second.sink) == GST_OBJECT(sinks.bin),
          "Program's channel of a closed build is the render sink's closed branch of the instance's sinks");
      // The application arms its selection once the graph plays: the closed channel takes the request and
      // owes an answer it never gives, for no output stands behind it.
      const auto armed = application.routes.select_current("program", 2, {});
      Expect(
          armed.status == hm::preview::RouteOwner::Status::kActivated && armed.reason == "GPU preview branch re-armed",
          "the closed channel is armed as any: " + armed.reason);
      Expect(LookAtPreviewChannel(program->second.sink), "and owes its first picture, which it has not");
    }
    Expect(
        gst_element_set_state(pipeline.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
        "the retired graph's sinks arrive in PAUSED with no picture");
    gst_element_set_state(pipeline.pipeline, GST_STATE_NULL);
  }
  // The application retires it: the routes and the records forgotten, the sinks and the cameras gone, the
  // pipeline destroyed.
  application.routes.forget_routes();
  application.channels.clear();
  Silent("the closed sinks and the retired graph's cameras go", [&] {
    ForgetLaunchArchiveSinks();
    release_uri_playlist_generation_state(&sources);
  });
  gst_object_unref(pipeline.pipeline);
  pipeline.pipeline = nullptr;
  std::memset(static_cast<void*>(&sinks), 0, sizeof sinks);
  std::memset(static_cast<void*>(&sources), 0, sizeof sources);

  // The graph that replaces it, on the same context and with the same preview: the record plays, the sinks
  // are open, and the build is an ordinary one. Stitched's window and the camera's are left out here: their
  // channels are attached behind the tracked panorama and behind the cameras, which this stage's stand-in
  // pipeline has not (PreviewAttach.h has its test, and the channels across a seek theirs above).
  calibration::GraphBegan(calibration::Record::kPlays);
  application.windows.erase("stitched");
  application.windows.erase("source0");
  pipeline.pipeline = gst_pipeline_new("replaced");
  launch.closed = false;
  Silent("the open sinks of the same instance", [&] {
    made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
  });
  Expect(made.ok(), "the sinks of the graph that replaces it are made, open: " + made.ToString());
  if (made.ok()) {
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    absl::Status built;
    std::string said;
    const std::string complained = Written(
        STDERR_FILENO, [&] { said = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); }); });
    Expect(built.ok(), "the same preview builds the graph that replaces it: " + built.ToString());
    Expect(
        complained.find("HSTREAM_RINK_MAP status=unavailable run=9 message=") != std::string::npos,
        "and that build reads the game's map, which this game has not: " + said + complained);
    Expect(
        application.channels.count("program") == 1 && application.channels.count("stitched") == 0,
        "with the channels that build names, and none of the retired graph's");
    if (const auto program = application.channels.find("program"); program != application.channels.end()) {
      Expect(
          program->second.sink && GST_OBJECT_PARENT(program->second.sink) == GST_OBJECT(sinks.bin),
          "Program's channel is the render sink's branch of the new sinks");
      // The application does not arm again for a graph it makes again: the selection stands at the request
      // it armed the closed channel under. The channel that takes its place owes that answer.
      Expect(
          application.routes.selected_channel() == "program" && application.routes.operation_generation() == 2,
          "the selection stands as the application armed it");
      Expect(
          LookAtPreviewChannel(program->second.sink),
          "the channel of the graph that replaces a retired one owes the first picture the closed one could not say");
      // The Rink layer of that channel reads its mask's output from the game as it is saved, not from the
      // document the launch resolved before the calibration: this game names no output, so there is no mask
      // and nothing is said of one. (Read from the document, which has no output either, the layer would say
      // that the stitched canvas has no size.)
      const std::string layered =
          Written(STDOUT_FILENO, [&] { g_object_set(program->second.sink, "show-rink-mask", TRUE, nullptr); });
      Expect(
          layered.find("HSTREAM_PREVIEW_OVERLAY") == std::string::npos,
          "the Rink layer of the graph that replaces a retired one says nothing of a mask the game has not: " +
              layered);
    }
    Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
  }
  application.routes.forget_routes();
  application.channels.clear();
  Silent("the launch's sinks go", [&] { ForgetLaunchArchiveSinks(); });
  gst_object_unref(pipeline.pipeline);
  pipeline.pipeline = nullptr;
  application.stage_contexts[0].clear();
  unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
}

// The preview of a graph that plays and follows no retired one (unit 30b): the first build of a launch that
// calibrates nothing is an open one, and it is not taken for the build of a graph that replaces a retired
// one. Its selected channel is shown from its first picture under the launch's own request and owes no
// answer, until the application arms it.
void ThePreviewOfAGraphThatFollowsNone(const fs::path& games, const Chapters& chapters) {
  using namespace hm::application::amd;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "first", chapters);
  // Program's stage: its render sink is Program's preview.
  OfProgramsStage(*context);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  NvDsConfig& config = context->config;
  NvDsPipeline& pipeline = context->pipeline;
  NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
  config.num_sink_sub_bins = 1;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
  ArchiveLaunch launch;
  launch.program = {3840, 2160, 25, 1};
  launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
  launch.pending_events = 16;
  launch.default_keyframe_interval = 60;
  application.windows["program"] = 41943047;
  // The launch's own selection, as the application gives it to its route owner before the first graph.
  Expect(
      application.routes.initialize_selection("program", 1), "the launch's channel is the selection of a first graph");
  calibration::GraphBegan(calibration::Record::kPlays);
  pipeline.pipeline = gst_pipeline_new("first");
  absl::Status made;
  Silent("the open sinks of a first graph with a render sink", [&] {
    made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
  });
  Expect(made.ok(), "the sinks of a first graph are made, open: " + made.ToString());
  if (made.ok()) {
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    absl::Status built;
    Written(STDERR_FILENO, [&] { Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); }); });
    Expect(built.ok(), "the preview of a first graph that plays is built: " + built.ToString());
    const auto program = application.channels.find("program");
    Expect(program != application.channels.end(), "with Program's channel");
    if (program != application.channels.end()) {
      Expect(
          application.routes.selected_channel() == "program" && application.routes.operation_generation() == 1,
          "the selection stands at the launch's own request");
      Expect(
          !LookAtPreviewChannel(program->second.sink),
          "after a first open build the selected channel owes nothing: no closed channel stood before it");
      // The application arms its selection once the graph plays, and the channel owes that answer.
      const auto armed = application.routes.select_current("program", 2, {});
      Expect(
          armed.status == hm::preview::RouteOwner::Status::kActivated,
          "the channel of a first graph is armed as any: " + armed.reason);
      Expect(LookAtPreviewChannel(program->second.sink), "and armed, it owes its first picture");
    }
    Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
  }
  application.routes.forget_routes();
  application.channels.clear();
  Silent("the first graph's sinks go", [&] { ForgetLaunchArchiveSinks(); });
  gst_object_unref(pipeline.pipeline);
  pipeline.pipeline = nullptr;
  application.stage_contexts[0].clear();
}

// The preview of a graph that calibrates and is kept (unit 30m), beside the same build of a graph that plays.
// A kept graph is built before its calibration: what the game's saved settings name then is the output
// whose mask the launch is about to make again, or none. So its Rink layer asks for no mask at the build and
// says nothing of one, where a graph that plays reads the output its document names. The channel of
// Stitched's is given its stream the way a kept graph gives it, behind a play tracker that says its first
// size again: in either graph the channel asks the graph's stitcher for the size of its pictures, and in
// the kept one it hands the later size on at its demux (LaterCaps.h), where a graph that plays places
// nothing. The game's saved settings name an output that holds no size: a layer that asked for its mask
// would say that it cannot be read.
void ThePreviewOfAGraphThatIsKept(const fs::path& games, const Chapters& chapters) {
  using namespace hm::application::amd;
  for (const bool kept : {true, false}) {
    const std::string what = kept ? "a graph that calibrates and is kept" : "a graph that plays";
    const std::string name = kept ? "kept-preview" : "played-preview";
    Application application;
    gchar* game = g_strdup(name.c_str());
    application.game = &game;
    const auto preview = application.MakePreview();
    const auto context = Context(games, name, chapters, "rink:\n  stitched_output_generation: an-output\n");
    OfProgramsStage(*context);
    application.stage_contexts[0] = {context};
    const std::vector<std::shared_ptr<HmApp>> contexts{context};
    NvDsConfig& config = context->config;
    NvDsPipeline& pipeline = context->pipeline;
    NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
    pipeline.pipeline = gst_pipeline_new(name.c_str());
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
    ArchiveLaunch launch;
    launch.program = {3840, 2160, 25, 1};
    launch.render_sinks = RenderSinksChannel(config);
    launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
    launch.pending_events = 16;
    launch.default_keyframe_interval = 60;
    application.windows["program"] = 41943047;
    application.windows["stitched"] = 41943048;
    Expect(application.routes.initialize_selection("program", 1), what + ": the launch's channel is the selection");
    calibration::GraphBegan(kept ? calibration::Record::kKept : calibration::Record::kPlays);
    absl::Status made;
    Silent(what + ": the open sinks with a render sink", [&] {
      made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
    });
    Expect(made.ok(), what + ": the sinks are made, open: " + made.ToString());
    // Something the tracked panorama leaves, and something that takes it: the play tracker's place. And the
    // graph's stitcher: something whose source pad says sizes.
    GstElement* tracked = gst_element_factory_make("identity", "the_tracked_panorama");
    GstElement* taken = gst_element_factory_make("fakesink", "behind_the_tracked_panorama");
    GstElement* stitcher = gst_element_factory_make("identity", "the_stitcher");
    if (made.ok() && tracked && taken && stitcher) {
      gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
      gst_bin_add_many(GST_BIN(pipeline.pipeline), tracked, taken, stitcher, nullptr);
      Expect(gst_element_link(tracked, taken), what + ": something stands behind the tracked panorama");
      pipeline.dsplaytracker_bin.bin = tracked;
      pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
      absl::Status built;
      std::string printed;
      const std::string said = Written(STDERR_FILENO, [&] {
        printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); });
      });
      Expect(built.ok(), what + ": the preview of Program and Stitched is built: " + built.ToString() + said);
      Expect(
          printed.find("HSTREAM_PREVIEW_OVERLAY") == std::string::npos,
          what + ": the build says nothing of a mask: " + printed);
      const auto program = application.channels.find("program");
      const auto stitched = application.channels.find("stitched");
      Expect(
          built.ok() && program != application.channels.end() && stitched != application.channels.end(),
          what + ": with Program's channel and Stitched's");
      if (built.ok() && program != application.channels.end() && stitched != application.channels.end()) {
        // The Rink layer, asked for as the application asks at the build.
        const std::string layered =
            Written(STDOUT_FILENO, [&] { g_object_set(program->second.sink, "show-rink-mask", TRUE, nullptr); });
        const bool reads = layered.find("HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=") != std::string::npos &&
            layered.find(" status=validation-failed ") != std::string::npos;
        if (kept)
          Expect(
              layered.find("HSTREAM_PREVIEW_OVERLAY") == std::string::npos,
              what + ": its Rink layer asks for no mask at the build, whatever the game names: " + layered);
        else
          Expect(reads, what + ": its Rink layer reads the mask of the output its document names: " + layered);
        // Stitched's channel, given at its entry what comes behind a play tracker while the graph's
        // stitcher says two sizes.
        GstPad* says = gst_element_get_static_pad(stitcher, "src");
        Expect(
            says && gst_pad_set_active(says, TRUE) &&
                gst_element_set_state(stitched->second.sink, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE,
            what + ": the stitcher's pad says caps, and Stitched's channel takes events");
        const std::string sizes = SizesBehindAPlayTracker(stitched->second.sink, says);
        Expect(
            sizes == (kept ? "320x96 320x96" : "320x96 640x480"),
            what +
                (kept ? ": Stitched's entry keeps the stitcher's second size and its frame is handed it: "
                      : ": Stitched's entry keeps the size the stitcher says, and its frame the size its demux "
                        "gave it: ") +
                sizes);
        gst_element_set_state(stitched->second.sink, GST_STATE_NULL);
        if (says) {
          gst_pad_set_active(says, FALSE);
          gst_object_unref(says);
        }
      }
      Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
    }
    application.routes.forget_routes();
    application.channels.clear();
    Silent(what + ": the launch's sinks go", [&] { ForgetLaunchArchiveSinks(); });
    pipeline.dsplaytracker_bin.bin = nullptr;
    pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
    gst_object_unref(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    application.stage_contexts[0].clear();
    application.game = nullptr;
    g_free(game);
  }
  calibration::GraphBegan(calibration::Record::kPlays);
}

// The preview's builder on a stage's pipeline, as far as nothing stands in the graph: what it refuses by
// name before it attaches anything, in the order it asks, and that a refusal leaves no channel.
void ThePreviewOfAStage(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "preview", chapters);
  // Program's stage: its render sink is Program's preview.
  OfProgramsStage(*context);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  const auto refused = [&](const std::vector<std::shared_ptr<HmApp>>& stage, bool retiring, const char* what) {
    absl::Status built;
    Silent(what, [&] { built = preview->Build(stage, false, retiring); });
    Expect(
        absl::IsUnimplemented(built) &&
            std::string(built.message()) + "\n" == Refusal("hm::application::Preview::Build", what),
        std::string(what) + ": " + built.ToString());
    Expect(application.channels.empty(), std::string(what) + ": no channel is recorded");
  };
  Silent("a stage without a window", [&] {
    Expect(preview->Build(contexts, false, false).ok(), "a launch that named no window gets no preview");
  });
  // A stage of two pipelines, a stage whose one context is none, and a graph a calibration is about to
  // retire.
  application.windows["stitched"] = 41943048;
  refused({context, context}, false, "the desktop's preview on a stage that is not one pipeline");
  refused({nullptr}, false, "the desktop's preview on a stage that is not one pipeline");
  // The application's word that it retires the graph, and the record the sources' side said of it, are one
  // rule's two answers (unit 30b): a build of which they say two things is refused by name.
  refused(contexts, true, "the desktop's preview on a graph the application retires and the run's record plays");
  hm::application::amd::calibration::GraphBegan(hm::application::amd::calibration::Record::kKept);
  refused(contexts, true, "the desktop's preview on a graph the application retires and the run's record plays");
  hm::application::amd::calibration::GraphBegan(hm::application::amd::calibration::Record::kPrepares);
  refused(contexts, false, "the desktop's preview on a graph the run's record retires and the application keeps");
  hm::application::amd::calibration::GraphBegan(hm::application::amd::calibration::Record::kPlays);
  // The desktop names a window for Program with every other: channels without one are refused, once the
  // launch's settings for a preview have been read.
  refused(contexts, false, "the desktop's channels without a window for Program");
  // A window for Program where the instance has no render sink: this stage made no sinks at all.
  application.windows["program"] = 41943047;
  refused(contexts, false, "a window for Program without a render sink (RENDER)");
  // A camera's window for the older renderer goes before everything.
  application.source_windows.push_back(41943049);
  refused({context, context}, true, "a window a camera for the older renderer (--source-render-window-ids)");
  application.source_windows.clear();
  // What the environment asks of a preview is read by the builder, in the launcher's words, before
  // anything is attached.
  setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "yes", 1);
  absl::Status built;
  Silent("an environment the builder does not take", [&] { built = preview->Build(contexts, false, false); });
  Expect(
      absl::IsInvalidArgument(built) && built.message() == "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
      "the builder reads the environment: " + built.ToString());
  unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
  Expect(application.channels.empty(), "and records no channel");
  // The elements a preview's sink is made of are GStreamer's GL elements: the side asks the registry for
  // their plugin, and says nothing either way.
  GstPlugin* plugin = gst_registry_find_plugin(gst_registry_get(), "opengl");
  Silent("the preview's elements", [&] {
    Expect(
        hm::gpu_preview::register_elements() == (plugin != nullptr),
        "the preview's elements are there where GStreamer's GL plugin is");
  });
  if (plugin)
    gst_object_unref(plugin);
  Silent("the renderer of a launch no start-up opened", [] {
    Expect(!hm::gpu_preview::renderer_available(), "no renderer where the start-up selected none");
  });
  // Program's channel, as the launch's sinks ask the preview for it: an element of the channel's class
  // under the name its branch has. With the desktop's channels it starts hidden; in a launch without them
  // there is nothing to select, and the window shows Program from the first picture.
  namespace amd = hm::application::amd;
  for (const bool desktop : {true, false}) {
    if (!desktop)
      application.windows.clear();
    GstElement* channel = nullptr;
    Silent("Program's channel", [&] { channel = amd::ProgramPreviewChannelOfTheRun("sink_sub_bin1"); });
    Expect(channel != nullptr, "the preview makes Program's channel");
    if (!channel)
      continue;
    gst_object_ref_sink(channel);
    const auto name = amd::ChannelOfPreviewElement(channel);
    Expect(
        name && name->picture == amd::PreviewPicture::kProgram &&
            std::string(GST_OBJECT_NAME(channel)) == "sink_sub_bin1",
        "which is Program's, under its branch's name");
    Expect(
        amd::PreviewChannelRoute(channel).active() == !desktop,
        desktop ? "with the desktop's channels it starts hidden" : "without them it is shown from the start");
    // The window the output is opened with: the desktop's for Program, or the launch's own; none where the
    // launch draws into no window.
    application.render_window = desktop ? 0 : 41943046;
    absl::StatusOr<amd::ProgramPreview> facts = absl::UnknownError("not asked");
    Silent("what Program's output is opened with", [&] { facts = amd::ProgramPreviewOfTheRun(); });
    Expect(facts.ok(), "the launch's preview answers for Program's output: " + facts.status().ToString());
    if (facts.ok()) {
      Expect(
          facts->window == (desktop ? 41943047u : 41943046u) && !facts->display && !facts->rink_map,
          "the window is the desktop's for Program, or the launch's own: " + std::to_string(facts->window));
      Expect(
          facts->launch.pool_frames > 0 && facts->launch.pending_events > 8 && facts->launch.resolution.max_width > 0,
          "with the launch's settings for a preview, read from the stage's document");
    }
    // What the environment says of a preview is read once: by the builder, where the desktop's channels
    // were built, and else when Program's output asks.
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
    Silent("the window of a launch that draws into none", [&] { facts = amd::ProgramPreviewOfTheRun(); });
    Expect(
        facts.ok() && facts->window == (desktop ? 41943047u : 0u),
        desktop ? "a preview that was built keeps what the build read of the environment"
                : "a launch that draws into no window names none");
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "2", 1);
    Silent("an environment the preview does not take", [&] { facts = amd::ProgramPreviewOfTheRun(); });
    Expect(
        desktop ? facts.ok() : absl::IsInvalidArgument(facts.status()),
        desktop ? "a preview that was built answers with what the build read"
                : "one that was not reads the environment when it is asked");
    unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
    application.render_window = 0;
    // A window given by a command is Program's preview's where the launch has no channels of the
    // desktop's: the output that opens takes the one the application keeps. Under the desktop's channels
    // the render sink is the `program` channel, and no sink takes a window of the launch's own.
    Silent("a window for Program's preview", [&] {
      Expect(
          preview->GiveRenderSinksWindow(contexts, 41943050) == (desktop ? 0u : 1u),
          desktop ? "no sink takes the launch's window under the desktop's channels"
                  : "Program's preview takes the launch's window");
    });
    // A window that Program's output refuses is said, and no sink took it.
    if (!desktop) {
      auto controls = std::make_shared<amd::preview_test::Controls>();
      amd::preview_test::StandIn refusing(controls);
      amd::LendPreviewOutput(channel, &refusing);
      {
        std::lock_guard<std::mutex> lock(controls->mutex);
        controls->window = absl::UnavailableError("the display went away");
      }
      size_t took = 1;
      const std::string said =
          Says("a window Program's output refuses", [&] { took = preview->GiveRenderSinksWindow(contexts, 41943051); });
      Expect(
          took == 0 && said == "The preview could not be given its window: the display went away\n",
          "a window Program's output refuses is said, and no sink took it: " + said);
      // The application's capture of a channel, through the side: the picture, its size, and an identity of
      // request 0, which a launch without the desktop's channels shows Program under.
      hm::program::PreviewFrameCapture picture;
      picture.rgba = {1, 2, 3, 4};
      picture.width = picture.height = 1;
      picture.time = 5;
      picture.current = true;
      {
        std::lock_guard<std::mutex> lock(controls->mutex);
        controls->capture = picture;
      }
      std::vector<std::uint8_t> rgba;
      unsigned width = 0, height = 0;
      std::string error;
      std::optional<hm::gpu_preview::CapturedFrameIdentity> identity;
      Expect(
          hm::gpu_preview::capture_presented_frame(channel, &rgba, &width, &height, &error, &identity) &&
              rgba.size() == 4 && width == 1 && height == 1 && error.empty() && identity && identity->generation == 0 &&
              identity->pipeline_pts == 5,
          "the side's capture of Program's channel is a picture of request 0: " + error);
      // The caller may ask for less: nothing is written where it names no place, and a picture that is not of
      // the selection shown has no identity.
      Expect(
          hm::gpu_preview::capture_presented_frame(channel, nullptr, nullptr, nullptr, nullptr, nullptr),
          "a capture that asks only whether there is a picture");
      picture.current = false;
      {
        std::lock_guard<std::mutex> lock(controls->mutex);
        controls->capture = picture;
      }
      identity = hm::gpu_preview::CapturedFrameIdentity{7, 7, std::nullopt};
      Expect(
          hm::gpu_preview::capture_presented_frame(channel, &rgba, &width, &height, &error, &identity) && !identity,
          "a picture that is not of the selection shown has no identity");
      amd::TakeBackPreviewOutput(channel, &refusing, false);
      // Where the stage has no configured pipeline there is no document to read the launch's settings from.
      application.stage = 7;
      Silent("the facts of a stage the application has not", [&] { facts = amd::ProgramPreviewOfTheRun(); });
      Expect(
          absl::IsFailedPrecondition(facts.status()) &&
              facts.status().message() == "Stage 7 has no configured pipeline",
          "Program's facts of a stage without a pipeline: " + facts.status().ToString());
      application.stage = 0;
    }
    // The application's capture of a window that has no channels reads a render sink's retained sample:
    // it is handed an element of its own to let go of, whose sample is the picture Program's window
    // presents. No output stands here, so there is no sample.
    Silent("the sink a capture of Program's window reads", [&] {
      bool release = false;
      GstElement* sink = preview->CaptureProgramSink(contexts, release);
      Expect(sink != nullptr && sink != channel && release, "an element of the caller's own");
      if (sink) {
        Expect(
            g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "last-sample") != nullptr,
            "with the sample the application reads");
        GstSample* sample = reinterpret_cast<GstSample*>(1);
        g_object_get(sink, "last-sample", &sample, nullptr);
        Expect(sample == nullptr, "which is none while Program's output does not stand");
        gst_object_unref(sink);
      }
    });
    // The element is kept until the stage ends, and no longer.
    const int kept = GST_OBJECT_REFCOUNT_VALUE(channel);
    Silent("the stage's end", [&] { preview->EndWindows(0, nullptr); });
    Expect(
        GST_OBJECT_REFCOUNT_VALUE(channel) == kept - 1, "the preview lets go of Program's channel when the stage ends");
    gst_object_unref(channel);
  }
}

// The preview of a stage whose stream is the panorama (unit 29b): a launch that only stitches. Its render
// sink's channel is the stitched monitor's, which the builder publishes as `stitched` and which has no place
// of its own in the process's pause and in the run's seek; no other Stitched is attached; the cameras'
// channels stand as on any stage; what the builder refuses there it refuses by name; and no rink map is
// prepared or said, where Program's stage prepares one.
void TheStitchedMonitorOfAStage(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  using namespace hm::application::amd;
  {
    // The stage, by its configuration: the test's context as it is made is a launch's that only stitches.
    const auto stitched = Context(games, "monitor-stage", chapters);
    const auto program = Context(games, "monitor-programs-stage", chapters);
    OfProgramsStage(*program);
    Expect(InstanceStreamIsThePanorama(stitched->config), "a context with the stitcher alone on hands on the panorama");
    Expect(!InstanceStreamIsThePanorama(program->config), "one with Program's stages on hands on Program");
    program->config.hmplaycropper_config.enable = FALSE;
    Expect(!InstanceStreamIsThePanorama(program->config), "and one whose cropper alone is off is no stitching stage");
  }
  {
    // The desktop's rink map on Program's stage: the builder prepares it and answers the request, here that
    // the game has no map. (An application has one preview object: this one goes before the next is made.)
    setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
    Application other;
    const auto programs = other.MakePreview();
    const auto stage = Context(games, "monitor-rink-map", chapters);
    OfProgramsStage(*stage);
    other.stage_contexts[0] = {stage};
    other.windows["program"] = 41943047;
    other.rink_requested = true;
    absl::Status refusal;
    std::string out;
    const std::string err = Written(STDERR_FILENO, [&] {
      out = Written(STDOUT_FILENO, [&] { refusal = programs->Build({stage}, false, false); });
    });
    Expect(
        absl::IsUnimplemented(refusal) && out.find("HSTREAM_RINK_MAP") == std::string::npos &&
            err.find("HSTREAM_RINK_MAP status=unavailable run=") != std::string::npos,
        "Program's stage answers the desktop's request for a rink map: " + err + out);
    unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  }
  // The request is the application's and the choice is the desktop's variable's: Program's stage prepares a
  // map where it has both, and with one of the two it prepares none and says nothing of one.
  for (const bool variable : {true, false}) {
    if (variable)
      setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
    Application other;
    const auto programs = other.MakePreview();
    const auto stage =
        Context(games, variable ? "monitor-rink-map-not-asked" : "monitor-rink-map-not-chosen", chapters);
    OfProgramsStage(*stage);
    other.stage_contexts[0] = {stage};
    other.windows["program"] = 41943047;
    other.rink_requested = !variable;
    absl::Status refusal;
    std::string out;
    const std::string err = Written(STDERR_FILENO, [&] {
      out = Written(STDOUT_FILENO, [&] { refusal = programs->Build({stage}, false, false); });
    });
    Expect(
        absl::IsUnimplemented(refusal) && out.find("HSTREAM_RINK_MAP") == std::string::npos &&
            err.find("HSTREAM_RINK_MAP") == std::string::npos && !other.rink_active,
        std::string(
            variable ? "the desktop's variable without the application's request"
                     : "the application's request without the desktop's variable") +
            " prepares no rink map on Program's stage and says nothing of one: " + refusal.ToString() + err + out);
    unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  }
  // The checkbox's other variables: a run that is no number, a size and a place the map has not. Program's
  // stage reads the choice and refuses each by name; the monitor's stage reads none of them (below).
  struct Wrong {
    const char* name;
    const char* value;
    const char* words;
  };
  const std::vector<Wrong> wrong{
      {"HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "seven", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN is a run number"},
      {"HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", "huge", "The preview rink mini-map has no size huge or no position "},
      {"HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "middle", " or no position middle"}};
  for (const Wrong& one : wrong) {
    setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
    setenv(one.name, one.value, 1);
    Application other;
    const auto programs = other.MakePreview();
    const auto stage = Context(games, std::string("monitor-rink-map-") + one.value, chapters);
    OfProgramsStage(*stage);
    other.stage_contexts[0] = {stage};
    other.windows["program"] = 41943047;
    other.rink_requested = true;
    absl::Status refusal;
    Silent(one.name, [&] { refusal = programs->Build({stage}, false, false); });
    Expect(
        !refusal.ok() && !absl::IsUnimplemented(refusal) &&
            std::string(refusal.message()).find(one.words) != std::string::npos && !other.rink_active,
        std::string("Program's stage refuses ") + one.name + "=" + one.value + " by name: " + refusal.ToString());
    unsetenv(one.name);
    unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
  }
  {
    // What the builder refuses by name on such a stage, and what its channel and its facts are.
    Application application;
    const auto preview = application.MakePreview();
    const auto context = Context(games, "monitor", chapters);
    application.stage_contexts[0] = {context};
    const std::vector<std::shared_ptr<HmApp>> contexts{context};
    const auto refused = [&](const char* what) {
      absl::Status built;
      Silent(what, [&] { built = preview->Build(contexts, false, false); });
      Expect(
          absl::IsUnimplemented(built) &&
              std::string(built.message()) + "\n" == Refusal("hm::application::Preview::Build", what),
          std::string(what) + ": " + built.ToString());
      Expect(application.channels.empty(), std::string(what) + ": no channel is recorded");
    };
    // The desktop's channels of such a launch have a window for Stitched, and none for Program.
    application.windows["source0"] = 41943049;
    refused("the desktop's channels without a window for Stitched on a launch that only stitches");
    application.windows["stitched"] = 41943048;
    // This stage made no sinks at all: a window for Stitched without a render sink.
    refused("a window for Stitched without a render sink (RENDER) on a launch that only stitches");
    application.windows["program"] = 41943047;
    refused("a window for Program on a launch that only stitches");
    application.windows.erase("program");

    // No rink map on such a stage: the desktop's checkbox is read, and nothing is prepared or said, where
    // Program's stage answers the same request (above).
    setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", 1);
    application.rink_requested = true;
    absl::Status built;
    std::string printed;
    const std::string said = Written(STDERR_FILENO, [&] {
      printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); });
    });
    Expect(absl::IsUnimplemented(built), "the builder goes as far as the render sink it has not: " + built.ToString());
    Expect(
        said.empty() && printed.empty() && !application.rink_active,
        "a stage whose stream is the panorama says nothing of a rink map and has none: " + said + printed);
    // Nor are the checkbox's other variables read there, as the launcher's stitched playback reads none: with
    // each value Program's stage refuses (above) the build is the one without it, and says nothing, with the
    // application's request for a map and without it.
    for (const bool requested : {true, false}) {
      application.rink_requested = requested;
      for (const Wrong& one : wrong) {
        setenv(one.name, one.value, 1);
        absl::Status with;
        std::string out;
        const std::string err = Written(STDERR_FILENO, [&] {
          out = Written(STDOUT_FILENO, [&] { with = preview->Build(contexts, false, false); });
        });
        Expect(
            with.code() == built.code() && with.message() == built.message() && err.empty() && out.empty() &&
                !application.rink_active,
            std::string("a stage whose stream is the panorama reads no ") + one.name +
                (requested ? " with the application's request: " : " without the application's request: ") +
                with.ToString() + err + out);
        unsetenv(one.name);
      }
    }
    unsetenv("HSTREAM_UI_PREVIEW_RINK_MAP");
    application.rink_requested = false;

    // The render sink's channel, as the launch's sinks ask the preview for it: the stitched monitor's,
    // under the name its branch has; hidden under the desktop's channels, shown from the start without.
    for (const bool desktop : {true, false}) {
      if (!desktop)
        application.windows.clear();
      GstElement* channel = nullptr;
      Silent("the stitched monitor's channel", [&] { channel = ProgramPreviewChannelOfTheRun("sink_sub_bin1"); });
      Expect(channel != nullptr, "the preview makes the render sink's channel");
      if (!channel)
        continue;
      gst_object_ref_sink(channel);
      const auto name = ChannelOfPreviewElement(channel);
      Expect(
          name && name->picture == PreviewPicture::kMonitor && PreviewChannelText(*name) == "stitched" &&
              std::string(GST_OBJECT_NAME(channel)) == "sink_sub_bin1",
          "which is the stitched monitor's, named stitched, under its branch's name");
      Expect(
          PreviewChannelRoute(channel).active() == !desktop,
          desktop ? "with the desktop's channels it starts hidden" : "without them it is shown from the start");
      // The window its output is opened with: the desktop's for Stitched, or the launch's own.
      application.render_window = desktop ? 0 : 41943046;
      absl::StatusOr<ProgramPreview> facts = absl::UnknownError("not asked");
      Silent("what the monitor's output is opened with", [&] { facts = ProgramPreviewOfTheRun(); });
      Expect(facts.ok(), "the launch's preview answers for the monitor's output: " + facts.status().ToString());
      if (facts.ok())
        Expect(
            facts->window == (desktop ? 41943048u : 41943046u) && !facts->display && !facts->rink_map,
            "the window is the desktop's for Stitched, or the launch's own, and there is no map: " +
                std::to_string(facts->window));
      application.render_window = 0;
      // A window given by a command is the monitor's where the launch has no channels of the desktop's.
      Silent("a window for the stitched monitor", [&] {
        Expect(
            preview->GiveRenderSinksWindow(contexts, 41943050) == (desktop ? 0u : 1u),
            desktop ? "no sink takes the launch's window under the desktop's channels"
                    : "the stitched monitor takes the launch's window");
      });
      // The application's capture of a window without channels is handed the monitor's picture.
      Silent("the sink a capture of the monitor's window reads", [&] {
        bool release = false;
        GstElement* sink = preview->CaptureProgramSink(contexts, release);
        Expect(sink != nullptr && sink != channel && release, "an element of the caller's own");
        if (sink)
          gst_object_unref(sink);
      });
      Silent("the stage's end", [&] { preview->EndWindows(0, nullptr); });
      gst_object_unref(channel);
    }

    // Which channel the render sink's branch is, is read from the stage's ONE pipeline. A stage that has
    // none, one whose pipeline is none and one with two get Program's channel, whatever the pipelines'
    // configurations say; the stage's one pipeline, which only stitches, gets the monitor's again.
    const auto stood = application.stage_contexts;
    const auto made = [&](const char* why, PreviewPicture want) {
      GstElement* channel = nullptr;
      Silent(why, [&] { channel = ProgramPreviewChannelOfTheRun("sink_sub_bin1"); });
      Expect(channel != nullptr, std::string(why) + ": the channel is made");
      if (!channel)
        return;
      gst_object_ref_sink(channel);
      const auto kind = ChannelOfPreviewElement(channel);
      Expect(kind && kind->picture == want, why);
      Silent("the stage's end", [&] { preview->EndWindows(0, nullptr); });
      gst_object_unref(channel);
    };
    application.stage_contexts.clear();
    made("a stage without a pipeline has Program's channel for its render sink", PreviewPicture::kProgram);
    application.stage_contexts[0] = {nullptr};
    made("a stage whose pipeline is none has Program's channel", PreviewPicture::kProgram);
    application.stage_contexts[0] = {stood.at(0).front(), stood.at(0).front()};
    made("a stage with two pipelines has Program's channel, though each only stitches", PreviewPicture::kProgram);
    application.stage_contexts = stood;
    made("the stage's one pipeline, which only stitches, has the stitched monitor's", PreviewPicture::kMonitor);
  }
  {
    // With sinks and sources that stand and nothing playing: the builder publishes the render sink's branch
    // as `stitched`, and a channel a camera.
    Application application;
    const auto preview = application.MakePreview();
    const auto context = Context(games, "monitor-channels", chapters);
    application.stage_contexts[0] = {context};
    const std::vector<std::shared_ptr<HmApp>> contexts{context};
    NvDsConfig& config = context->config;
    NvDsPipeline& pipeline = context->pipeline;
    NvDsSrcParentBin& sources = pipeline.multi_src_bin;
    NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
    pipeline.pipeline = gst_pipeline_new("monitor-channels");
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
    // The launch as the sinks' seam reads it from the stage: its render sink is the stitched monitor.
    ArchiveLaunch launch;
    launch.program = {0, 0, 25, 1};
    launch.render_sinks = RenderSinksChannel(config);
    launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
    launch.pending_events = 16;
    launch.default_keyframe_interval = 60;
    Expect(launch.render_sinks.picture == PreviewPicture::kMonitor, "the stage's render sink is the stitched monitor");
    const size_t sought_before = RunSeek::OfTheRun().Parties();
    const size_t paused_before = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
    absl::Status made;
    Silent("the sinks of an instance whose render sink is the monitor", [&] {
      made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
    });
    Expect(made.ok(), "the sinks with a render sink are made: " + made.ToString());
    if (!made.ok())
      return;
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    GstElement* branch = LaunchPreviewChannel(&sinks);
    const auto kind = branch ? ChannelOfPreviewElement(branch) : std::nullopt;
    Expect(
        kind && kind->picture == PreviewPicture::kMonitor,
        "the render sink's branch is the stitched monitor's channel, which the application's preview made");
    SilentButForTheMux("the sources of a launch with channels", [&] {
      Expect(create_multi_source_bin(2, config.multi_source_config, &sources), "the sources are made");
    });
    GstElement* behind = gst_element_factory_make("fakesink", "behind_the_sources");
    if (!Element(&sources) || !behind || !branch)
      return;
    gst_bin_add_many(GST_BIN(pipeline.pipeline), Element(&sources), behind, nullptr);
    Expect(gst_element_link(Element(&sources), behind), "something stands behind the sources");

    application.windows["stitched"] = 41943048;
    application.windows["source0"] = 41943049;
    application.windows["source1"] = 41943050;
    const auto names = [&] {
      std::string text;
      for (const auto& [name, channel] : application.channels)
        text += (text.empty() ? "" : " ") + name;
      return text;
    };
    const size_t sought = RunSeek::OfTheRun().Parties();
    const size_t paused = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
    absl::Status built;
    std::string printed;
    const std::string said = Written(STDERR_FILENO, [&] {
      printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); });
    });
    Expect(built.ok(), "the preview of the stitched monitor and two cameras is built: " + built.ToString() + said);
    if (!built.ok())
      return;
    Expect(names() == "source0 source1 stitched", "the monitor as stitched and a channel a camera: " + names());
    Expect(
        application.channels.count("stitched") && application.channels["stitched"].sink == branch,
        "stitched is the render sink's branch, and no other element");
    Expect(
        printed.find(" routes=3\n") != std::string::npos && printed.find("status=unavailable") == std::string::npos &&
            printed.find("HSTREAM_RINK_MAP") == std::string::npos && said.find("HSTREAM_RINK_MAP") == std::string::npos,
        "three routes, no camera without a source, and no word of a map: " + printed + said);
    Expect(
        RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused + 2,
        "each camera's channel has a place in the process's pause, and the monitor's none of its own");
    Expect(
        RunSeek::OfTheRun().Parties() == sought + 2,
        "each camera's channel has a place in the run's seek, and the monitor's none of its own");
    Expect(
        gst_bin_get_by_name(GST_BIN(pipeline.pipeline), "stitched_gpu_preview_sink") == nullptr,
        "no Stitched of the tracked panorama is attached: the stage makes none");
    // The launch's own selection is the monitor; Program is no channel of such a launch.
    Expect(
        application.routes.select_current("stitched", application.routes.operation_generation() + 1, {}).status ==
            hm::preview::RouteOwner::Status::kActivated,
        "the monitor's route is the owner's, as stitched");
    Expect(
        application.routes.select_current("program", application.routes.operation_generation() + 1, {}).status ==
            hm::preview::RouteOwner::Status::kUnavailable,
        "and Program is no channel of a launch that only stitches");
    // A seek begins at every party: no output is open, so there is nothing to retire.
    Silent("a seek across the monitor and the cameras with no output", [&] {
      Expect(RunSeek::OfTheRun().Begin(8).ok(), "a seek begins across the channels");
      RunSeek::OfTheRun().Flushed();
      RunSeek::OfTheRun().End();
    });
    Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
    Expect(
        RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused && RunSeek::OfTheRun().Parties() == sought,
        "the channels have left the pause and the seek at the stage's end");
    gst_object_unref(branch);
    application.routes.forget_routes();
    application.channels.clear();
    Silent("the launch's sinks and sources go", [&] {
      ForgetLaunchArchiveSinks();
      release_uri_playlist_generation_state(&sources);
    });
    Expect(
        RunSeek::OfTheRun().Parties() == sought_before &&
            RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused_before,
        "and the sinks with them");
    gst_object_unref(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    application.stage_contexts[0].clear();
  }
  {
    // The audio's seam mutes by the address of an instance's audio record, which stands beside the
    // instance's sinks in its context's pipeline (hmaudio_bin_set_render_muted). The mute reaches the render
    // sink's output in the sense it was asked in: kept for an output that opens later, and given to one that
    // stands.
    Application application;
    const auto preview = application.MakePreview();
    const auto context = Context(games, "monitor-mute", chapters);
    application.stage_contexts[0] = {context};
    NvDsConfig& config = context->config;
    NvDsPipeline& pipeline = context->pipeline;
    NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
    NvDsHmAudioBin* audio = &pipeline.instance_bins[0].hmaudio_bin;
    pipeline.pipeline = gst_pipeline_new("monitor-mute");
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
    ArchiveLaunch launch;
    launch.program = {0, 0, 25, 1};
    launch.render_sinks = RenderSinksChannel(config);
    launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
    launch.pending_events = 16;
    launch.default_keyframe_interval = 60;
    launch.audio = AudioBounds{30'000'000'000, 1u << 20, 8192, 96000, 192000};
    absl::Status made;
    Silent("the sinks of an instance that is muted at the audio's seam", [&] {
      made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
    });
    Expect(made.ok(), "the sinks with a render sink are made: " + made.ToString());
    if (!made.ok())
      return;
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    GstElement* branch = LaunchPreviewChannel(&sinks);
    Expect(branch != nullptr, "the render sink's branch is the launch's channel");
    if (branch) {
      Expect(
          hmaudio_bin_set_render_muted(audio, TRUE) == 0, "an instance without sound has no branch that takes a mute");
      NvDsHmAudioConfig block{};
      block.enable = TRUE;
      block.src = SRC_SOURCE_BIN;
      block.source_id = 0;
      block.dest = DEST_SINK;
      block.sink_id = -1;
      MonitorSound monitor;
      monitor.device = "hw:7";
      const absl::Status routed = RouteLaunchAudio(block, &sinks, monitor);
      Expect(routed.ok(), "the instance's sound is routed to its render sink's output: " + routed.ToString());
      auto controls = std::make_shared<preview_test::Controls>();
      const auto mutes = [&] {
        std::string said;
        for (const std::string& call : controls->Calls())
          if (call.rfind("muted ", 0) == 0)
            said += (said.empty() ? "" : ", ") + call;
        controls->Clear();
        return said;
      };
      Expect(
          hmaudio_bin_set_render_muted(audio, TRUE) == 1, "a mute asked at the seam takes the instance's one branch");
      preview_test::StandIn output(controls);
      LendPreviewOutput(branch, &output);
      std::string said = mutes();
      Expect(said == "muted 1", "the output that opens behind it is given the mute, as a mute: " + said);
      Expect(hmaudio_bin_set_render_muted(audio, FALSE) == 1, "the sound is let be heard at the seam");
      said = mutes();
      Expect(said == "muted 0", "which reaches the output that stands as that: " + said);
      Expect(hmaudio_bin_set_render_muted(audio, TRUE) == 1, "and is muted again");
      said = mutes();
      Expect(said == "muted 1", "which reaches it as a mute: " + said);
      Expect(
          hmaudio_bin_set_render_muted(&pipeline.instance_bins[1].hmaudio_bin, TRUE) == 0 && mutes().empty(),
          "the audio record of another instance mutes nothing here");
      TakeBackPreviewOutput(branch, &output, false);
      gst_object_unref(branch);
    }
    Silent("the launch's sinks go", [&] { ForgetLaunchArchiveSinks(); });
    gst_object_unref(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    application.stage_contexts[0].clear();
  }
  {
    // The same window on Program's stage is another channel: Stitched's own, attached behind the element the
    // tracked panorama leaves, beside Program's render sink. It is what the monitor's stage has none of.
    Application application;
    const auto preview = application.MakePreview();
    const auto context = Context(games, "monitor-programs-stitched", chapters);
    OfProgramsStage(*context);
    application.stage_contexts[0] = {context};
    const std::vector<std::shared_ptr<HmApp>> contexts{context};
    NvDsConfig& config = context->config;
    NvDsPipeline& pipeline = context->pipeline;
    NvDsSinkBin& sinks = pipeline.instance_bins[0].sink_bin;
    pipeline.pipeline = gst_pipeline_new("programs-stitched");
    config.num_sink_sub_bins = 1;
    config.sink_bin_sub_bin_config[0].enable = TRUE;
    config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_RENDER_EGL;
    ArchiveLaunch launch;
    launch.program = {3840, 2160, 25, 1};
    launch.render_sinks = RenderSinksChannel(config);
    launch.device = {0, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
    launch.pending_events = 16;
    launch.default_keyframe_interval = 60;
    Expect(launch.render_sinks.picture == PreviewPicture::kProgram, "Program's stage has Program's render sink");
    const size_t sought_before = RunSeek::OfTheRun().Parties();
    const size_t paused_before = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
    absl::Status made;
    Silent("the sinks of Program's instance with a render sink", [&] {
      made = MakeLaunchArchiveSinks(1, config.sink_bin_sub_bin_config, &sinks, 0, launch, TheArchiveRun());
    });
    Expect(made.ok(), "the sinks with Program's render sink are made: " + made.ToString());
    if (!made.ok())
      return;
    gst_bin_add(GST_BIN(pipeline.pipeline), sinks.bin);
    GstElement* branch = LaunchPreviewChannel(&sinks);
    // Something the tracked panorama leaves, and something that takes it: the play tracker's place.
    GstElement* tracked = gst_element_factory_make("identity", "the_tracked_panorama");
    GstElement* taken = gst_element_factory_make("fakesink", "behind_the_tracked_panorama");
    if (!branch || !tracked || !taken)
      return;
    gst_bin_add_many(GST_BIN(pipeline.pipeline), tracked, taken, nullptr);
    Expect(gst_element_link(tracked, taken), "something stands behind the tracked panorama");
    pipeline.dsplaytracker_bin.bin = tracked;

    application.windows["program"] = 41943047;
    application.windows["stitched"] = 41943048;
    absl::Status built;
    std::string printed;
    const std::string said = Written(STDERR_FILENO, [&] {
      printed = Written(STDOUT_FILENO, [&] { built = preview->Build(contexts, false, false); });
    });
    Expect(built.ok(), "the preview of Program and Stitched is built: " + built.ToString() + said);
    if (built.ok()) {
      std::string names;
      for (const auto& [name, channel] : application.channels)
        names += (names.empty() ? "" : " ") + name;
      Expect(names == "program stitched", "Program's channel and Stitched's are recorded: " + names);
      Expect(
          application.channels.count("program") && application.channels["program"].sink == branch,
          "program is the render sink's branch");
      GstElement* attached = gst_bin_get_by_name(GST_BIN(pipeline.pipeline), "stitched_gpu_preview_sink");
      Expect(
          attached != nullptr && attached != branch && application.channels.count("stitched") &&
              application.channels["stitched"].sink == attached,
          "stitched is a channel of its own, attached in the graph behind the tracked panorama");
      const auto kind = attached ? ChannelOfPreviewElement(attached) : std::nullopt;
      Expect(kind && kind->picture == PreviewPicture::kStitched, "and it is Stitched's, not the monitor's");
      if (attached)
        gst_object_unref(attached);
      Expect(
          RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused_before + 2 &&
              RunSeek::OfTheRun().Parties() == sought_before + 2,
          "Stitched's channel has a place of its own in the process's pause and in the run's seek, beside the sinks'");
    }
    Written(STDOUT_FILENO, [&] { preview->EndWindows(0, nullptr); });
    gst_object_unref(branch);
    application.routes.forget_routes();
    application.channels.clear();
    Silent("the launch's sinks go", [&] { ForgetLaunchArchiveSinks(); });
    Expect(
        RunSeek::OfTheRun().Parties() == sought_before &&
            RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == paused_before,
        "and the channels and the sinks have left the pause and the seek");
    pipeline.dsplaytracker_bin.bin = nullptr;
    gst_object_unref(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    application.stage_contexts[0].clear();
  }
}

// The last record is said for a stage that has not failed. The application ends the sources of a failed
// stage as it ends any other's, so the end of such a run can reach its sinks; the sinks' side asks the
// stage's contexts when it is destroyed.
void TheLastRecordOfAStage(const fs::path& games, const Chapters& chapters) {
  namespace run = hm::application::amd::run;
  using hm::application::amd::StageEndedWell;
  const std::string picture = "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n";
  const std::string last = "HSTREAM_AMD_COMPLETE frames=1 track-observations=0\n";
  const auto a_run = [&] {
    return Written(STDOUT_FILENO, [&] {
      run::Begin({});
      run::PictureOut(0);
      run::EndOut();
      destroy_sink_bin();
      destroy_sink_bin();
    });
  };
  Expect(StageEndedWell(), "where there is no application nothing has failed");
  {
    // Nor is there a preview to ask: Program's output has no facts, and its channel is not made.
    const auto none = hm::application::amd::ProgramPreviewOfTheRun();
    Expect(
        absl::IsFailedPrecondition(none.status()) &&
            none.status().message() == "Program's preview was asked for where no application holds one",
        "Program's preview where no application holds one: " + none.status().ToString());
    Expect(
        hm::application::amd::ProgramPreviewChannelOfTheRun("sink_sub_bin1") == nullptr,
        "and no channel of Program's is made there");
  }
  {
    Application application;
    const auto preview = application.MakePreview();
    Expect(StageEndedWell(), "a stage of no context has not failed");
    const auto context = Context(games, "ended", chapters);
    const auto other = Context(games, "other", chapters);
    application.stage_contexts[0] = {context};
    application.stage_contexts[1] = {other};
    Expect(context->return_value == 0 && StageEndedWell(), "a context is made with no failure");
    std::string said = a_run();
    Expect(said == picture + last, "a stage that ended well says its last record: " + said);
    // The application's mark of a pipeline that failed.
    context->return_value = -1;
    Expect(!StageEndedWell(), "a context that failed");
    said = a_run();
    Expect(said == picture, "a stage that failed says no last record though its end came out: " + said);
    // Nor when the next pipeline's sinks are destroyed, with nothing failed.
    context->return_value = 0;
    said = Written(STDOUT_FILENO, [] { destroy_sink_bin(); });
    Expect(said.empty(), "the end of a failed run is not kept for the next destruction: " + said);
    // Any result but 0 is a failure.
    context->return_value = 1;
    Expect(!StageEndedWell(), "a result of 1 is a failure too");
    context->return_value = 0;
    // The stage the application is on is the one asked: another stage's failure is not this one's.
    other->return_value = -1;
    Expect(StageEndedWell(), "another stage's failure is not this stage's");
    said = a_run();
    Expect(said == picture + last, "the stage that ended well says its record beside one that failed: " + said);
    application.stage = 1;
    Expect(!StageEndedWell(), "the failed stage, once the application is on it");
    said = a_run();
    Expect(said == picture, "and its run says no last record: " + said);
    // A stage of two contexts has failed where either has.
    application.stage = 0;
    application.stage_contexts[0] = {context, other};
    Expect(!StageEndedWell(), "a stage has failed where its second context has");
    other->return_value = 0;
    Expect(StageEndedWell(), "and not where neither has");
    application.stage_contexts[0] = {nullptr, context};
    Expect(StageEndedWell(), "an empty place among a stage's contexts says nothing");
    application.stage = 7;
    Expect(StageEndedWell(), "a stage the application does not have has not failed");
  }
  Expect(StageEndedWell(), "and none once the application is gone");
}

// The detector's and the tracker's builders asked with a context (unit 25, amd_sides/Graph.cpp), as far as no
// device is needed: what each reads of the context its bin belongs to before an element is made. A builder
// that stops says one line on the standard error, answers FALSE and leaves its bin as it was.
void TheBuildersOfProgramsBins(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const fs::path inference = games / "bins-inference.yaml";
  const std::string tracker_not_made = "The AMD application could not make the tracker's bin (create_tracking_bin): ";
  // A context whose detector is on and names the test's inference file, changed by the case.
  const auto context_of = [&](const std::string& saved, const std::function<void(HmApp&)>& change) {
    const auto context = Context(games, "bins", chapters, saved);
    NvDsGieConfig& detector = context->config.primary_gie_config;
    detector.enable = TRUE;
    detector.config_file_path = g_strdup(inference.c_str());
    change(*context);
    return context;
  };
  // What the tracker's builder says of a context, with FALSE and its bin as it was.
  const auto tracker_says = [&](const std::string& what,
                                const std::function<void(HmApp&)>& change,
                                const std::string& saved = "") {
    const auto context = context_of(saved, change);
    application.stage_contexts[0] = {context};
    NvDsTrackerBin& bin = context->pipeline.common_elements.tracker_bin;
    gboolean made = TRUE;
    const std::string said = Says(what, [&] { made = create_tracking_bin(&context->config.tracker_config, &bin); });
    Expect(!made, what + ": no tracker is made");
    const NvDsTrackerBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, what + ": the bin is as it was");
    application.stage_contexts[0].clear();
    fs::remove(games / "bins" / "_hockeymon" / "config.yaml");
    return said;
  };
  // The tracker's own refusal of appearance reassociation is what a builder says that got as far as its
  // tracker with a component: no element is made for it.
  const std::string reached = Refusal("create_tracking_bin", "appearance reassociation (reid-enable)");
  const auto reassociating = [](HmApp& app) { app.config.tracker_config.reid_enable = TRUE; };
  std::ofstream(inference) << "property:\n  gie-unique-id: 5\n";
  std::string said = tracker_says("the inference file's component", reassociating);
  Expect(said == reached, "a component the inference file names takes the builder to its tracker: " + said);

  // A launch that replays a recording's detections (unit 31a, ReplayTracker.h): the application has switched
  // its detector's section off, and the builder takes the recording's component to its tracker. The
  // recordings are the replay reader's own fixture; the lost-frame budget is the baseline's.
  const auto recording = [&](const char* name, hm::recording::ReplayMode mode, uint64_t interval) {
    const fs::path directory = games / name;
    fs::create_directories(directory);
    YAML::Node configuration = hm::recording::testing::Configuration();
    configuration["pipeline"]["primary-gie"]["interval"] = interval;
    hm::recording::testing::Fixture(directory / "recording.db", configuration);
    auto opened = hm::recording::TelemetryReplay::Open(
        {{mode, "recording.db", "run"}, directory, "game", configuration, 1000000000, {}});
    Expect(opened.ok(), std::string(name) + ": the fixture's recording opens: " + opened.status().ToString());
    return opened.ok() ? *opened : nullptr;
  };
  const auto replaying = [&](std::shared_ptr<hm::recording::TelemetryReplay> replay) {
    return [&, replay](HmApp& app) {
      reassociating(app);
      app.config.primary_gie_config.enable = FALSE;
      app.telemetry_replay = replay;
    };
  };
  said = tracker_says(
      "a replay of detections", replaying(recording("replayed", hm::recording::ReplayMode::kDetections, 1)));
  Expect(said == reached, "a replay of detections takes the builder to its tracker, with no detector: " + said);
  said = tracker_says(
      "a replay the tracker cannot follow",
      replaying(recording("too-slow", hm::recording::ReplayMode::kDetections, 100000)));
  Expect(
      said ==
          tracker_not_made + "INVALID_ARGUMENT: Recorded detector interval exceeds this tracker's lost-frame budget\n",
      "a recording whose detector passed more frames by than a lost track is kept, in the launcher's words: " + said);
  said = tracker_says("a replay of tracks", replaying(recording("tracks", hm::recording::ReplayMode::kTracks, 1)));
  Expect(
      said == Refusal("create_tracking_bin", "a tracker beside a recording's replayed tracks"),
      "a tracker beside replayed tracks, which the application never asks for: " + said);
  // A launch without the detector that replays nothing: refused by name, before the component.
  said = tracker_says("no detector", [&](HmApp& app) {
    reassociating(app);
    app.config.primary_gie_config.enable = FALSE;
  });
  Expect(
      said == Refusal("create_tracking_bin", "tracking without the detector"),
      "a tracker without the detector: " + said);

  // The launch's `runtime.amd` has to resolve, for either builder.
  const std::string unresolved = "runtime:\n  amd:\n    va_import: sometimes\n";
  const std::string must = "INVALID_ARGUMENT: runtime.amd.va_import must be kept, kept-checked or per-use\n";
  said = tracker_says("an import mode that is none", reassociating, unresolved);
  Expect(said == tracker_not_made + must, "a tracker whose launch's settings do not resolve: " + said);
  {
    const auto context = context_of(unresolved, [](HmApp&) {});
    application.stage_contexts[0] = {context};
    NvDsPrimaryGieBin& bin = context->pipeline.common_elements.primary_gie_bin;
    gboolean made = TRUE;
    said = Says("a detector whose launch's settings do not resolve", [&] {
      made = create_primary_gie_bin(&context->config.primary_gie_config, &bin);
    });
    const NvDsPrimaryGieBin none{};
    Expect(
        !made && std::memcmp(&bin, &none, sizeof bin) == 0 &&
            said == "The AMD application could not make the detector's bin (create_primary_gie_bin): " + must,
        "a detector whose launch's settings do not resolve: " + said);
    application.stage_contexts[0].clear();
    fs::remove(games / "bins" / "_hockeymon" / "config.yaml");
  }
  {
    // With settings that resolve the detector's builder goes on to its request, which names what AMD's
    // detector does not do before a detector is asked for.
    const auto context = context_of("", [](HmApp& app) { app.config.primary_gie_config.input_tensor_meta = TRUE; });
    application.stage_contexts[0] = {context};
    NvDsPrimaryGieBin& bin = context->pipeline.common_elements.primary_gie_bin;
    gboolean made = TRUE;
    said = Says("a detector handed a tensor", [&] {
      made = create_primary_gie_bin(&context->config.primary_gie_config, &bin);
    });
    const NvDsPrimaryGieBin none{};
    Expect(
        !made && std::memcmp(&bin, &none, sizeof bin) == 0 &&
            said ==
                Refusal(
                    "create_primary_gie_bin", "a detector that is handed its input as a tensor (input-tensor-meta)"),
        "a detector's request is refused by the builder that reached it: " + said);
    application.stage_contexts[0].clear();
  }

  // The component the tracker tracks: the detector's section's where it names one, else its inference
  // file's own, as the detector takes it.
  const std::string names_none =
      tracker_not_made + "INVALID_ARGUMENT: The detector's inference file " + fs::canonical(inference).string() +
      " names no gie-unique-id\n";
  std::ofstream(inference) << "property:\n  gie-unique-id: 5\n";
  said = tracker_says("a detector's request that is refused", [&](HmApp& app) {
    reassociating(app);
    app.config.primary_gie_config.input_tensor_meta = TRUE;
  });
  Expect(
      said == Refusal("create_primary_gie_bin", "a detector that is handed its input as a tensor (input-tensor-meta)"),
      "the detector's request is refused in the detector's words: " + said);
  for (const char* file : {"property:\n  interval: 0\n", "property:\n  gie-unique-id: [5]\n",
                           "property:\n  gie-unique-id: five\n", "property:\n  gie-unique-id:\n"}) {
    std::ofstream(inference) << file;
    said = tracker_says("an inference file without a component", reassociating);
    Expect(said == names_none, std::string("an inference file that names no component (") + file + "): " + said);
    // The section's own component stands in for it.
    said = tracker_says("the section's component", [&](HmApp& app) {
      reassociating(app);
      app.config.primary_gie_config.is_unique_id_set = TRUE;
      app.config.primary_gie_config.unique_id = 7;
    });
    Expect(said == reached, "the section's component takes the builder to its tracker: " + said);
  }
  std::ofstream(inference) << "property: text\n";
  said = tracker_says("an inference file whose property is no map", reassociating);
  Expect(
      said ==
          tracker_not_made + "INVALID_ARGUMENT: The detector's inference file " + fs::canonical(inference).string() +
              " has no property map\n",
      "an inference file whose property is no map: " + said);
  fs::remove(inference);
  said = tracker_says("an inference file that is not there", reassociating);
  Expect(
      said.rfind(tracker_not_made, 0) == 0 && said.find(inference.filename().string()) != std::string::npos,
      "an inference file that is not there: " + said);
}

// A command is acted on when its line has ended: its bytes are handed on then, in order, the newline last.
void TheCommandBytes() {
  using hm::application::TakeCommandByte;
  int ends[2];
  if (pipe(ends) != 0) {
    Expect(false, "a pipe for the launch's input");
    return;
  }
  const int saved = dup(STDIN_FILENO);
  dup2(ends[0], STDIN_FILENO);
  const auto send = [&](const std::string& text) { (void)!write(ends[1], text.data(), text.size()); };
  const auto taken = [] {
    std::string bytes;
    for (char byte = 0; TakeCommandByte(&byte);)
      bytes.push_back(byte);
    return bytes;
  };
  Silent("the launch's input", [&] {
    Expect(taken().empty(), "no input, no byte");
    Expect(!TakeCommandByte(nullptr), "no place for a byte takes none");
    send("q");
    Expect(taken().empty(), "a stop whose line has not ended is not handed on");
    Expect(taken().empty(), "however often it is asked");
    send("\n");
    Expect(taken() == "q\n", "the line's end hands it on, the newline last");
    Expect(taken().empty(), "once");
    send("@seek 1 2\nq\n@partial");
    char byte = 0;
    Expect(TakeCommandByte(&byte) && byte == '@', "a byte at a time");
    Expect(!TakeCommandByte(nullptr), "no place for a byte takes none while a line waits, and loses none");
    Expect(taken() == "seek 1 2\nq\n", "two lines that have ended, and not the third");
    send(" command\r\n\n");
    Expect(taken() == "@partial command\r\n\n", "the third when it ends, and an empty line");
    // A line longer than any command is handed on as it stands.
    send(std::string(5000, 'x'));
    const std::string longest = taken();
    Expect(longest == std::string(4097, 'x'), "a line too long for a command: " + std::to_string(longest.size()));
    send("\n");
    Expect(taken() == std::string(903, 'x') + "\n", "and the rest of it at its end");
    // The end of the input with a line that has not ended: nothing is handed on.
    send("q");
    close(ends[1]);
    Expect(taken().empty() && taken().empty(), "an unfinished line at the input's end is no command");
  });
  dup2(saved, STDIN_FILENO);
  close(saved);
  close(ends[0]);
}

// The start-up, asked as main asks it.
std::optional<int> Start(std::vector<std::string> words) {
  std::vector<char*> pointers;
  for (auto& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return hm::application::StartUp(static_cast<int>(words.size()), pointers.data());
}

// Every entry below a game: its name, for a directory its time, and for a file its size, its time and its
// bytes. Two listings are equal where nothing was made, removed or written: a directory's time moves where
// an entry of it was made or removed, so a claim that was taken and given back is seen by its directory.
std::string Listing(const fs::path& game) {
  std::map<std::string, std::string> entries;
  std::error_code error;
  for (fs::recursive_directory_iterator entry(game, fs::directory_options::skip_permission_denied, error), end;
       !error && entry != end;
       entry.increment(error)) {
    std::string line = entry->is_symlink(error) ? "link" : entry->is_directory(error) ? "directory" : "file";
    if (line == "directory")
      line += " " + std::to_string(fs::last_write_time(entry->path(), error).time_since_epoch().count());
    if (line == "file") {
      std::ifstream input(entry->path(), std::ios::binary);
      const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      line += " " + std::to_string(bytes.size()) + " " +
          std::to_string(fs::last_write_time(entry->path(), error).time_since_epoch().count()) + " " +
          std::to_string(std::hash<std::string>{}(bytes));
    }
    entries[entry->path().lexically_relative(game).string()] = line;
  }
  std::string text;
  for (const auto& [name, line] : entries)
    text += name + ": " + line + "\n";
  return text;
}

// A saved game whose stitching calibration is complete, as far as the start-up reads it: its settings,
// with two cameras, their offsets and a calibration that is complete under an owner, and each file of the
// alignment, a few bytes each.
const char kCompleteSettings[] =
    "game:\n"
    "  videos:\n"
    "    left: [GX010107.MP4, GX020107.MP4]\n"
    "    right: [GX010106.MP4]\n"
    "  stitching:\n"
    "    frame_offsets: {left: 1.062687, right: 0}\n"
    "hstream_ui:\n"
    "  stitching_calibration:\n"
    "    status: complete\n"
    "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n";
const char* const kAlignment[] = {
    "hm_project.pto",
    "autooptimiser_out.pto",
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "left.png",
    "right.png",
    "stitching_canvas_provenance",
    "seam_file.png"};

// What a calibration saves of a rink mask of a selected time (unit 30a: the start-up decides by it whether
// the application would play the mask, CalibrationLaunch.h): the time of the mask's frame, each camera's
// frame and the frame it keeps, which WriteGame puts into the store; and the stitched output the mask is of,
// which kMaskFrame names and kMaskFrameAlone leaves to the fixture.
const char kMaskFrameAlone[] =
    "  mask_frame: {selection: '-00:00:01', recording_time_ns: 100000000, sources: [{video: GX010107.MP4, seconds: "
    "0.1}, {video: GX010106.MP4, seconds: 0.1}], input_id: "
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa}\n";
const std::string kMaskFrame = std::string(kMaskFrameAlone) + "  stitched_output_generation: an-output\n";

void WriteGame(const fs::path& game, const std::string& settings) {
  fs::remove_all(game);
  fs::create_directories(game / "_hockeymon");
  if (!settings.empty())
    std::ofstream(game / "_hockeymon" / "config.yaml") << settings;
  for (const char* name : kAlignment)
    std::ofstream(game / "_hockeymon" / name) << "alignment\n";
  // The frame a mask of a selected time keeps, as the stitching library's store holds one.
  const fs::path kept =
      game / "_hockeymon" / "rink-mask-input" / "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  fs::create_directories(kept);
  std::ofstream(kept / "manifest.yaml") << "a manifest\n";
  std::ofstream(kept / "input.tiff") << "a frame\n";
  std::ofstream(kept / ".rink-mask-input") << "hstream-rink-mask-input-v1\n";
}

// Which launch the start-up opens: a stitched playback of a saved game into a sink that discards, written
// as both option tables read it, and Program's lines. A game the application would calibrate first is
// calibrated (unit 30a): the line goes on. Every other line is refused as a launch, and what of a
// calibration is a later part's of that unit is refused by name.
// The start-up's words for a view framed again, and for a calibration that is asked a prompt, in a graph that
// calibrates and that the application keeps, with an archive on the line or in a managed run (unit 30m), of
// the game these rows have.
std::string FramedOnAKeptGraph(const std::string& why) {
  return "framing a saved alignment again in a graph the application keeps, with an archive on it or in a managed "
         "run: saved would be framed again (" +
      why + ") in the launch's own graph, which then goes on playing with its outputs";
}
std::string PromptedOnAKeptGraph(const std::string& why) {
  return "calibrating with a prompt in a graph the application keeps, with an archive on it or in a managed run: "
         "saved would be calibrated in the launch's own graph (" +
      why + ") and asked its operator's answer there, and the graph then goes on playing with its outputs";
}
// And for the panorama's own window, scaled, on such a graph.
std::string ScaledOnAKeptGraph() {
  return "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the application "
         "keeps: saved would be calibrated in the launch's own graph, with the scaled window on it";
}

// What a launch with a preview that goes on is given for GStreamer's GL, and the variable that says a preview
// draws into no window: kept as they stand, and put back when this goes. Rows that open a preview between
// other rows leave the process's environment as the rows before them left it.
struct PreviewEnvironmentKept {
  static constexpr const char* kNames[] = {
      "GST_GL_PLATFORM", "GST_GL_WINDOW", "GST_GL_API", "HSTREAM_AMD_PREVIEW_OFFSCREEN"};
  std::vector<std::optional<std::string>> values;
  PreviewEnvironmentKept() {
    for (const char* name : kNames) {
      const char* value = std::getenv(name);
      values.push_back(value ? std::optional<std::string>(value) : std::nullopt);
    }
  }
  ~PreviewEnvironmentKept() {
    for (size_t index = 0; index < values.size(); ++index) {
      if (values[index])
        setenv(kNames[index], values[index]->c_str(), 1);
      else
        unsetenv(kNames[index]);
    }
  }
};

void TheLaunchTheStartUpOpens(const fs::path& games) {
  for (const char* name :
       {"HSTREAM_AMD_VA_RUNTIME",
        "HSTREAM_AMD_MIGRAPHX_RUNTIME",
        "LD_LIBRARY_PATH",
        "LIBVA_DRIVER_NAME",
        "USE_NEW_NVSTREAMMUX",
        "HSTREAM_CONFIGURATOR_GUARD_OUTPUT",
        "HSTREAM_CALIBRATION_PENDING",
        "HSTREAM_CALIBRATION_INVALIDATION_ID",
        "HSTREAM_JOB_MANIFEST",
        "HSTREAM_AMD_PROGRAM_RUNNER",
        "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",
        "HM_NO_SCOREBOARD",
        "HSTREAM_PROGRAM_BATCH",
        "HM_SCOREBOARD_BIND_HOST",
        "HM_SCOREBOARD_ALLOW_REMOTE",
        "HM_SCOREBOARD_PUBLIC_HOST",
        "HM_CONFIG_ROOT",
        "HM_MAX_CONTROL_POINTS",
        "HM_STITCH_CALIBRATION_FRAME_COUNT",
        "GST_PLUGIN_PATH_1_0",
        "GST_PLUGIN_PATH"})
    unsetenv(name);
  // A launch that solves is asked for Hugin's tools before its game is claimed (unit 30a). Each is found
  // here by its variable, so the rows hold on a host without Hugin.
  const char* const kTools[] = {
      "HM_PTO_GEN", "HM_AUTOOPTIMISER", "HM_PANO_MODIFY", "HM_PANO_TRAFO", "HM_NONA", "HM_ENBLEND"};
  for (const char* tool : kTools)
    setenv(tool, "/bin/true", 1);
  // The selection of the runtime makes no registry's directory where one is named.
  setenv("GST_REGISTRY_1_0", (games.parent_path() / "home" / "registry.bin").c_str(), 1);
  const fs::path game = games / "saved";
  const std::vector<std::string> playback{
      "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"};
  const auto with = [&](std::vector<std::string> more) {
    std::vector<std::string> line = playback;
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto asked = [](const std::vector<std::string>& line) {
    std::string words;
    for (size_t word = 1; word < line.size(); ++word)
      words += (word > 1 ? " " : "") + line[word];
    return words;
  };
  // Refused as a launch: by the form of the line that the application does not take, with what to write
  // instead, or, where no word of it is one, by the words of the whole line (RefusedAsALaunch); the status
  // is 78, nothing is on the standard output.
  const auto refused = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == RefusedAsALaunch(line), why + ": refused as a launch: " + said);
  };
  // Refused for the calibration, by the game's name.
  const auto uncalibrated = [&](const std::string& settings, const std::string& reason, const std::string& why) {
    if (settings != "(as it is)")
      WriteGame(game, settings);
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(with({"--start-time=1", "-t=0.251"})); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said ==
            Refusal(
                "hm::application::StartUp",
                ("calibrating: the saved stitching calibration of saved is not complete (" + reason + ")").c_str()),
        why + ": " + said);
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  // Opened for a game the application calibrates (unit 30a): the line `uncalibrated` asks goes on.
  const auto calibrated = [&](const std::string& settings, const std::string& why) {
    if (settings != "(as it is)")
      WriteGame(game, settings);
    opened(with({"--start-time=1", "-t=0.251"}), why + ": the game is calibrated");
  };

  // The game is complete: the line is opened in each form both tables read alike.
  WriteGame(game, kCompleteSettings);
  const std::string before = hm::deepstream::normalize_video_converter_element_name("nvvideoconvert");
  Expect(before == "nvvideoconvert", "before a launch goes on each converter name answers itself");
  opened(playback, "the stitched playback into a sink that discards");
  // What a launch that goes on is given: the one converter serves both names.
  Expect(
      Says(
          "the converter's line",
          [] {
            Expect(
                std::string(hm::deepstream::normalize_video_converter_element_name("nvvideoconvert")) ==
                    "dsxvideoconvert",
                "the one converter serves NVIDIA's name");
          }).rfind("AMD session: the saved video converter nvvideoconvert is served by dsxvideoconvert", 0) == 0,
      "and says so once");

  // And nothing else of GStreamer's environment: after the start-up the plugin path, the registry's place
  // and every other variable GStreamer reads are what the AMD launcher's main leaves for the same line. The
  // launcher's main makes two calls before GStreamer starts, the runtime's selection and the VA driver's
  // (AmdPipelineApp.cpp); they are made here from the same environment the start-up is then given. This
  // build's graph plugins are never on the plugin path: where a host has NVIDIA's plugins installed the
  // registry's scanner loads both backends' converters, which register the same type names, in its one
  // process and does not return. They are loaded by file, by model preparation (amd_resolved_document_test
  // holds that step).
  const auto gstreamer = [] {
    std::map<std::string, std::string> found;
    for (char** entry = environ; entry && *entry; ++entry) {
      const std::string text = *entry;
      if (text.rfind("GST_", 0) == 0 || text.rfind("LIBVA_", 0) == 0)
        found[text.substr(0, text.find('='))] = text.substr(text.find('=') + 1);
    }
    return found;
  };
  const auto listed = [](const std::map<std::string, std::string>& found) {
    std::string text;
    for (const auto& [name, value] : found)
      text += name + "=" + value + " ";
    return text;
  };
  const auto given = [&](const std::map<std::string, std::string>& environment) {
    for (const auto& [name, value] : gstreamer())
      unsetenv(name.c_str());
    for (const auto& [name, value] : environment)
      setenv(name.c_str(), value.c_str(), 1);
  };
  const std::string registry = (games.parent_path() / "home" / "registry.bin").string();
  for (const auto& environment : std::vector<std::map<std::string, std::string>>{
           {{"GST_REGISTRY_1_0", registry}},
           {{"GST_REGISTRY_1_0", registry}, {"GST_PLUGIN_PATH", "/somewhere/plugins"}},
           {{"GST_REGISTRY_1_0", registry},
            {"GST_PLUGIN_PATH", "/somewhere/plugins"},
            {"GST_PLUGIN_PATH_1_0", "/elsewhere/plugins:/third"},
            {"GST_PLUGIN_SYSTEM_PATH_1_0", "/system/plugins"}},
           {{"GST_REGISTRY", registry}, {"GST_PLUGIN_PATH_1_0", ""}, {"LIBVA_DRIVER_NAME", "nvidia"}}}) {
    const std::string name = "from " + (environment.size() > 1 ? listed(environment) : std::string("a registry alone"));
    given(environment);
    std::vector<std::string> words = playback;
    std::vector<char*> arguments;
    for (auto& word : words)
      arguments.push_back(word.data());
    arguments.push_back(nullptr);
    std::vector<std::string> notes;
    std::filesystem::path va_plugin;
    absl::Status selected = absl::OkStatus();
    Silent("the launcher's two calls", [&] {
      selected = hm::gpu::UseAmdRuntime(arguments.data(), &notes, &va_plugin);
      (void)hm::gpu::UseAmdVaDriver();
    });
    Expect(selected.ok(), name + ": the launcher's selection of its runtime: " + selected.ToString());
    const auto launcher = gstreamer();
    given(environment);
    opened(playback, name + ": the stitched playback");
    const auto application = gstreamer();
    Expect(
        application == launcher,
        name + ": GStreamer's environment after the start-up is the launcher's: " + listed(application) + "| " +
            listed(launcher));
  }
  given({{"GST_REGISTRY_1_0", registry}});
  std::ofstream(games.parent_path() / "overlay.yaml") << "playback: {start_seconds: 1}\n";
  for (const auto& line : std::vector<std::vector<std::string>>{
           {"p",
            "--game-id=saved",
            "--enable-sinks",
            "FAKE",
            "--stitching-calibration-only",
            "--enable-sources=URI-MULTIPLE"},
           {"p",
            "--stitching-calibration-only",
            "--enable-sinks=FAKE",
            "--game-id",
            "saved",
            "--enable-sources",
            "URI-MULTIPLE"},
           with({"--start-time=1", "-t=0.251"}),
           with({"-s", "0:01", "-t", "2", "--clip-end-time", "0:03"}),
           with({"--time-limit=2", "--options", "runtime.amd.operation_timeout_ms=1000", "--options=a.b=1"}),
           with(
               {"--settings-overlay",
                (games.parent_path() / "overlay.yaml").string(),
                "--output-label",
                "x",
                "--label=y"}),
           with({"--output-label", "word", "--stitching-calibration-only"}),
           // A value in its option's own word is a value whatever it begins with.
           with({"--label=--force-reconfigure", "--output-label", "word"}),
           with({"--output-label=-x", "--label=-f"})})
    opened(line, "opened: " + asked(line));

  // The launch's layers are resolved as the AMD launcher would resolve them, without writing anything
  // (unit 25): a line whose settings do not resolve is refused. One whose rotation of the stitched output is
  // not the one the game's saved output is of TURNS that output, whichever layer names the rotation: the
  // application's configurator drops the game's rink mask, stitched still and scoreboard corners for it once
  // the game is claimed, and the panorama's line, which makes no mask, plays the turned panorama (unit 30c).
  // The start-up opens it, and writes nothing of the game.
  const auto refused_for = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": " + said);
  };
  // Refused as a form that the application does not take, which the start-up reads from more than the line's
  // words (unit 31h, LaunchForms.h): the second form of words, with what to write instead.
  const auto not_taken = [&](const std::vector<std::string>& line,
                             const std::string& what,
                             const std::string& write,
                             const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said == "The AMD application does not take " + what + ": " + write + " (hm::application::StartUp)\n",
        why + ": " + said);
  };
  const std::string leave_fake_out = "leave FAKE out: it adds nothing to a launch that writes an archive";
  {
    const std::string listed = Listing(game);
    opened(with({"--options=stitching.post_stitch_rotate_degrees=-1.5"}), "a rotation the other way");
    opened(with({"--options=stitching.post_stitch_rotate_degrees=1.5"}), "a rotation by an option");
    opened(
        with({"--options", "pipeline.hmstitcher.post-stitch-rotate-degrees=2.25"}),
        "a rotation by the stitcher's own key");
    std::ofstream(games.parent_path() / "rotating.yaml") << "stitching: {post_stitch_rotate_degrees: 1.5}\n";
    opened(with({"--settings-overlay", (games.parent_path() / "rotating.yaml").string()}), "a rotation by an overlay");
    Expect(Listing(game) == listed, "a launch that turns is opened with the game as it was");
  }
  // A launch that turns writes its game, so its options and its overlay name only the settings its two
  // tables open, in the turn's own name: the calibration's, the rotation's two keys among them, and the
  // desktop's main window's of a line that writes its game (unit 30n: the window's Stitching Calibration
  // mode with its Rotation control moved is such a line). A label is a setting of the launch's own
  // (`output.label`) and a line of the window's table: the window names it on every line.
  {
    const std::string listed = Listing(game);
    const std::string turn = "--options=stitching.post_stitch_rotate_degrees=1.5";
    opened(with({"--options=stitching.post_stitch_rotate_degrees=-1.5", "--label=-f"}), "a turn under a label");
    // The window's own words of that mode beside the rotation's: the label, the pace, the method and the
    // precision as the launch resolves them without the line's words, the renderer, the tone and the sound.
    opened(
        with({turn,
              "--output-label=",
              "--options=playback.realtime=false",
              "--options=stitching.sync_method=audio",
              "--options=pipeline.hmstitcher.properties.high-bit-depth=auto",
              "--options=stitching.canvas_renderer=native",
              "--options=video_out.tone.shadow_lift_percent=0",
              "--options=video_out.tone.lift_shadow_black_point=false",
              "--options=video_out.tone.exposure=0",
              "--options=pipeline.hmaudio.enable=1"}),
        "a turn by the window's line of Stitching Calibration mode");
    // Each is read before the claim as a launch that calibrates has it read: the configurator drops the
    // saved mask, the still and the corners of a launch that turns before it reads the tone. A tone the AMD
    // launcher's own resolver of the outputs reads past its bounds is that resolver's to refuse, of every
    // line and ahead of the tables (unit 31h's form of words). That resolver reads the tone's two native keys
    // in one order, the stitcher's own over the cropper's own, and holds floats; the window's reader reads
    // both orders, as doubles, so a tone the resolver takes can reach the reader: below.
    not_taken(
        with({turn, "--options=video_out.tone.exposure=9"}),
        "settings the AMD launcher ends a launch for (Program tone controls exceed their supported range)",
        "correct the setting that sentence names",
        "a turn whose line names a tone past its bounds");
    // The line's exposure a float's width past its bound is 1.3 to the launcher's resolver and past the bound
    // to the window's reader: refused on a turn in a turn's words, where the same line without the rotation
    // plays.
    refused_for(
        with({turn, "--options=video_out.tone.exposure=1.30000001"}),
        "turning the stitched output with a setting that does not read: video_out.tone.exposure must be from 0 "
        "through 1.3",
        "a turn whose line names a tone that reaches the window's reader");
    opened(with({"--options=video_out.tone.exposure=1.30000001"}), "and the same line without the rotation");
    // A renderer that is none, by the line, in a turn's words.
    refused_for(
        with({turn, "--options=stitching.canvas_renderer=cairo"}),
        "turning the stitched output with a setting that does not read: stitching.canvas_renderer must be "
        "\"native\" or \"hugin\", not \"cairo\"",
        "a turn whose line names a renderer that is none");
    // The sound's switch on a launch that only turns is the closed table's, 0 or 1 of the line's own word
    // (unit 31j), as it was before the window's table was such a launch's: the window's constant is not
    // asked of it. A word that is no switch is refused by the closed table's reader. A launch that turns and
    // makes its mask calibrates, and is held to the constant as every launch that calibrates is.
    opened(with({turn, "--options=pipeline.hmaudio.enable=0"}), "a turn whose line switches the sound off");
    opened(with({turn, "--options=pipeline.hmaudio.enable=1"}), "a turn whose line switches the sound on");
    refused_for(
        with({turn, "--options=pipeline.hmaudio.enable=true"}),
        "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the recorded "
        "sound: it reads as 0 or 1",
        "a turn whose line names the sound's switch by a word that is none");
    // The method its line names is the rule's of a line that plays: a launch that only turns keeps its
    // calibration, and another method than the game's is refused as on a line that plays.
    refused_for(
        with({turn, "--options=stitching.sync_method=imu"}),
        "synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=imu, and the "
        "settings of saved under the launch's own give audio; for another method than a game's cameras were "
        "synchronized with the application's configurator can drop the game's saved camera roles and offsets and "
        "synchronize the cameras again, which a line that plays does not",
        "a turn whose line names another method");
    Expect(Listing(game) == listed, "each with the game as it was");
  }
  // What a launch that only turns is asked of the layers under its line (unit 30n): the configurator reads
  // them behind the turn's drop of the saved rink mask, the stitched still and the scoreboard's corners.
  {
    const fs::path settings = game / "_hockeymon" / "config.yaml";
    std::string text;
    {
      std::ifstream in(settings);
      text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto stamp = fs::last_write_time(settings);
    const std::string turn = "--options=stitching.post_stitch_rotate_degrees=1.5";
    const std::string turned = "turning the stitched output with a setting that does not read: ";
    // The cropper's own exposure out of bounds under the stitcher's own in bounds, in the game's file. The
    // launcher's resolver reads the stitcher's own and takes the launch; the window's reader reads both,
    // because which of the two the application reads is the stitch's precision's. A ten-bit stitch plays
    // such a game, and the line that plays goes on; on a turn it is refused, as on a line that calibrates.
    std::ofstream(settings) << text << "pipeline:\n  hmstitcher:\n    properties: {exposure: 0.5}\n"
                            << "  hmplaycropper:\n    properties: {exposure: 5}\n";
    refused_for(
        with({turn}),
        turned + "pipeline.hmplaycropper.properties.exposure must be from 0 through 1.3",
        "a turn of a game whose cropper's own tone is out of bounds under the stitcher's own");
    opened(with({}), "and the same game's line that plays");
    // A synchronization method that is none, in the game's file, on a line that names none: the configurator
    // gathers the game's playlists behind the turn's drop and would end there.
    std::ofstream(settings) << text << "stitching: {sync_method: radio}\n";
    refused_for(
        with({turn}),
        turned + "stitching.sync_method must be audio, imu, or auto; got: radio",
        "a turn of a game whose own file holds a synchronization method that is none");
    std::ofstream(settings) << text;
    fs::last_write_time(settings, stamp);
    opened(with({turn}), "and the game as it was turns");
  }
  refused_for(
      with({"--options=stitching.post_stitch_rotate_degrees=1.5", "--options=stitching.use_cuda_pano_n=true"}),
      "turning the stitched output: the launch's options or overlay name stitching.use_cuda_pano_n, and a launch "
      "that turns the saved output of saved names only the settings its two tables open (kOpenCalibrationSettings, "
      "kWindowCalibrationSettings)",
      "a turn that names a setting outside the table");
  refused_for(
      with({"--options=stitching.stitch_rotate_degrees=1.5"}),
      "turning the stitched output: the launch's options or overlay name stitching.stitch_rotate_degrees, and a "
      "launch that turns the saved output of saved names only the settings its two tables open "
      "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
      "a turn by another spelling than the option's two");
  opened(
      with({"--options=stitching.stitch_rotate_degrees=0"}),
      "the same spelling on a line that plays: the playback's table opens it");
  // An angle that six digits do not hold is refused on every line, with the angle the application's
  // stitcher would be given for it.
  refused_for(
      with({"--options=stitching.post_stitch_rotate_degrees=12.345678"}),
      "turning the stitched output by an angle of more than six digits: the launch's rotation is 12.345678 degrees, "
      "and the application's stitcher is given an angle of six significant digits, 12.3457 for this one, as NVIDIA's "
      "is: set the rotation to 12.3457 degrees or another angle of six digits",
      "an angle of more than six digits");
  // A key of the stitcher's own that names another angle: the launcher's resolver ends the launch.
  {
    std::optional<int> finished;
    const std::string said = Says("a stitcher's own key of another angle", [&] {
      finished = Start(with({"--options=pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=2"}));
    });
    Expect(
        finished && *finished == 78 && said.find("a launch the AMD launcher refuses: ") != std::string::npos &&
            said.find("asks for another rotation, where the AMD runners do not read it") != std::string::npos,
        "a stitcher's own key of another angle is refused in the launcher's words: " + said);
  }
  const fs::path account = games.parent_path() / "home" / ".hstream" / "hstream.yaml";
  fs::create_directories(account.parent_path());
  std::ofstream(account) << "stitching: {post_stitch_rotate_degrees: 1.5}\n";
  opened(playback, "a rotation by the account's settings");
  opened(with({"--options=stitching.post_stitch_rotate_degrees=0"}), "the account's rotation taken back by an option");
  fs::remove(account);
  // A game whose mask was made for a rotation: a launch of that rotation plays, and one without it turns.
  WriteGame(
      game,
      std::string(kCompleteSettings) +
          "stitching: {post_stitch_rotate_degrees: 1.5, generated_field_mask_post_stitch_rotate_degrees: 1.5}\n");
  opened(playback, "a game of a rotation, played at it");
  opened(with({"--options=stitching.post_stitch_rotate_degrees=0"}), "the same game with the rotation taken back");
  WriteGame(game, kCompleteSettings);
  // The saved maps against the canvas the settings ask for (unit 25), where the maps' record reads: an
  // account's settings name a width where the line cannot. The game of these rows has a record that does
  // not read, which is not refused here; with one that reads, a narrower canvas is.
  std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\n";
  opened(playback, "a game whose maps' record reads, at the canvas the maps are of");
  std::ofstream(account) << "stitching: {max_output_width: 1024}\n";
  // The game's calibration names no selection of its control points, so it was made with the old one, which
  // is not the launch's: the configurator stages no view edit for the width and the stitcher would solve.
  refused_for(
      playback,
      "calibrating: the AMD launcher would calibrate saved before it plays its stitched panorama (the saved maps are "
      "of another canvas width): a choice of the solve is not the one the layers below the line give (the control "
      "points' selection: the launch's quality-coverage, the layers' legacy), so the configurator stages no view "
      "edit and the stitcher would make the alignment again from its input, under an owner it reserves: a solve, not "
      "a view edit",
      "a narrower canvas by the account's settings");
  fs::remove(account);
  WriteGame(game, kCompleteSettings);
  // A rotation the game's settings hold as authorized while the game played (units 25 and 30c), read as the
  // configurator's settling reads the saved settings. One nobody holds is settled when the configurator
  // loads the game, and the game is opened; settings the settling would end the launch for are refused in
  // its words; one whose process runs is refused where the launch would write the game.
  const auto unread = [](const std::string& words) {
    return "a rotation of the stitched output whose authorization does not read: " + words;
  };
  WriteGame(game, std::string(kCompleteSettings) + "rink: {stitched_output_pending_generation: an-output}\n");
  opened(playback, "a game with a rotation left authorized that nobody holds");
  WriteGame(game, std::string(kCompleteSettings) + "rink: {stitched_output_pending_authorization_id: one}\n");
  refused_for(
      with({"--start-time=1", "-t=0.251"}),
      unread("Pending stitched-output generation must be a nonempty scalar"),
      "a game with an authorization and no output for it");
  {
    const auto owner = hm::stitching::current_live_stitched_output_owner_process();
    Expect(owner.ok(), "this process's identity as an authorization names it");
    const std::string held = std::string(kCompleteSettings) +
        "rink: {stitched_output_pending_generation: an-output, stitched_output_pending_authorization_id: one, "
        "stitched_output_pending_owner_process: \"" +
        (owner.ok() ? *owner : std::string()) + "\"}\n";
    WriteGame(game, held);
    opened(playback, "a game a desktop is turning now, on a launch that writes nothing of it");
    refused_for(
        with({"--options=stitching.post_stitch_rotate_degrees=1.5"}),
        "a rotation of the stitched output that is in progress: the saved settings of saved hold "
        "rink.stitched_output_pending_generation, an authorization whose process runs, and this launch would replace "
        "the output it is of",
        "the same game on a launch that turns it");
    refused_for(
        with({"--force-reconfigure"}),
        "a rotation of the stitched output that is in progress: the saved settings of saved hold "
        "rink.stitched_output_pending_generation, an authorization whose process runs, and this launch would replace "
        "the output it is of",
        "the same game on a launch that calibrates it again");
  }
  WriteGame(game, std::string(kCompleteSettings) + "rink: {camera: {zoom_in_aggressiveness: 41}}\n");
  opened(playback, "a game whose `rink` holds no authorization");
  WriteGame(game, kCompleteSettings);
  // What the options and the overlay name (units 25 and 30a): of the settings the stitching's calibration
  // is made from, those a line that may calibrate may name (CalibrationLaunch.h, kOpenCalibrationSettings),
  // and what a playback reads. For such a setting the application's configurator can replace a saved frame
  // plan, publish the game as pending and calibrate it; a setting the table does not open is refused by
  // name, because no launch has shown what the application makes of it.
  const auto naming = [](const std::string& key) {
    return "calibrating: the launch's options or overlay name " + key +
        ", a setting the stitching's calibration of saved is made from, and a line that may calibrate names "
        "only those its table opens";
  };
  for (const char* option :
       {"stitching.projection=cylindrical",
        "hstream_ui.stitching_calibration.frame_count=3",
        "game.videos.left=other.mp4",
        "video_in.rotate_degrees=90"}) {
    const std::string key = std::string(option).substr(0, std::string(option).find('='));
    refused_for(with({std::string("--options=") + option}), naming(key), "a stitched playback that names " + key);
  }
  for (const char* option :
       {"stitching.calibration_frame_count=3",
        "pipeline.hmstitcher.calibration-frame-count=3",
        "stitching.control_point_matcher=superpoint-lightglue",
        "stitching.control_point_filtering.epipolar_ransac=true",
        "stitching.control_point_filtering.homography_consistency=true",
        "stitching.max_output_width=4096",
        "stitching.rink_mask_frame_time=00:01:00",
        "stitching.stitch_frame_time=00:00:00",
        // The dialog's (unit 30e): the selection's method, the blend, and the desktop's constants at the
        // values the desktop writes.
        "stitching.control_point_selection=legacy",
        "stitching.control_point_selection=quality-coverage",
        "stitching.blend_mode=alpha",
        "stitching.blend_feather_fraction=0.1",
        "pipeline.hmstitcher.show=0",
        "pipeline.streammux.batch-size=2",
        "pipeline.streammux.batched-push-timeout=2147483647"}) {
    const std::string key = std::string(option).substr(0, std::string(option).find('='));
    opened(
        with({std::string("--options=") + option}),
        "a stitched playback that names " + key + ", which a line that may calibrate may name");
  }
  refused_for(
      with({"--options=pipeline.hmstitcher.show=1"}),
      "a constant of the desktop's lines at another value: the launch's options or overlay name "
      "pipeline.hmstitcher.show at 1, and a line names it at 0 alone",
      "the stitcher's own preview switched on by the line");
  opened(
      with({"--options=pipeline.streammux.batch-size=4"}),
      "a constant of the mux at another value, on a line that plays: a setting outside the calibration's");
  opened(
      with({"--options", "stitching.calibration_frame_count=4", "--start-time=1"}),
      "a frame count named in a word of its own");
  std::ofstream(games.parent_path() / "counting.yaml") << "stitching: {calibration_frame_count: 3}\n";
  opened(with({"--settings-overlay", (games.parent_path() / "counting.yaml").string()}), "a frame count by an overlay");
  // The account's settings and the game's own are no part of the line.
  std::ofstream(account) << "stitching: {control_point_matcher: superpoint-lightglue}\n";
  opened(playback, "a matcher the account's settings name");
  fs::remove(account);
  // What a playback reads among the calibration's settings stays open.
  opened(
      with(
          {"--options=stitching.blend_mode=alpha",
           "--options=stitching.blend_feather_fraction=0.1",
           "--options=stitching.use_cuda_pano_n=true",
           "--options=stitching.canvas_renderer=hugin",
           "--options=pipeline.hmstitcher.num-output-buffers=2",
           "--options=pipeline.hmstitcher.gpu-id=0",
           "--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1"}),
      "the settings a playback reads");
  // Of the stitcher's private properties a line may name that one alone (unit 28).
  refused_for(
      with(
          {"--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1",
           "--options=pipeline.hmstitcher.private-properties.blend-mode=alpha"}),
      naming("pipeline.hmstitcher.private-properties.blend-mode"),
      "a stitched playback that names another private property of the stitcher");
  // The job's telemetry choice (unit 26): the exporter and the desktop put it on every line they write, and
  // it is open on a playback's line. The saved job's other keys are the desktop's and stay refused.
  opened(
      with({"--options=telemetry.enabled=0", "--options=hstream_ui.job.capture_telemetry=false"}),
      "a stitched playback that names the job's telemetry choice");
  refused_for(
      with({"--options=hstream_ui.job.arguments=x"}),
      naming("hstream_ui.job.arguments"),
      "a stitched playback that names the saved job's arguments");
  {
    std::optional<int> finished;
    const std::string said = Says("an overlay that is not there", [&] {
      finished = Start(with({"--settings-overlay", "/no/such/overlay.yaml", "--output-label", "x", "--label=y"}));
    });
    const std::string begins =
        "The AMD application does not yet support a stitched playback whose settings do not resolve: ";
    Expect(
        finished && *finished == 78 && said.rfind(begins, 0) == 0 &&
            said.find("runtime settings overlay") != std::string::npos,
        "a stitched playback whose overlay is not there is refused for its settings: " + said);
  }

  // Program of the same game (unit 25): the start-up reads the launch as the AMD launcher would resolve it.
  // The game has no rink mask, which the application makes (unit 30a). It has no scoreboard's corners
  // either and the launch draws the board: the shared cropper asks for them at Program's first picture,
  // behind the mask, and the launch goes on (unit 30d). The record keeps that it asks, for the selection's
  // watch. Under a preview, alone or beside an archive or the sink that discards, and into archives alone,
  // the page behind a calibration is played too.
  const auto first_picture = [](const std::string& sentence) {
    return "a launch that would end at its first picture: the launch draws or reads a scoreboard, saved has no "
           "corners for it, and the scoreboard's selection would end there (" +
        sentence + ")";
  };
  const auto asks_at_first_picture = [] { return hm::application::amd::StartUpKept().asks_at_first_picture; };
  {
    const std::vector<std::string> unselected{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
    opened(unselected, "Program of a game that has neither a rink mask nor corners: the page behind the mask");
    Expect(asks_at_first_picture(), "and the record keeps that the launch asks at its first picture");
    // The same launch by its sinks: under a preview the page behind the mask is played, alone,
    // beside the sink that discards and beside an archive; and into archives alone.
    {
      const PreviewEnvironmentKept kept;
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
      for (const char* sinks : {"RENDER", "RENDER,FAKE", "RENDER,ENCODE_FILE"}) {
        std::vector<std::string> shown = unselected;
        shown.back() = std::string("--enable-sinks=") + sinks;
        opened(shown, std::string("the page behind the mask under a preview: ") + sinks);
        Expect(asks_at_first_picture(), std::string("which asks at its first picture: ") + sinks);
      }
      // A mask of the first frame is made in the graph the line asks for. From the recording's beginning the
      // application keeps that graph, with the launch's outputs on it (unit 30m, which took unit 30b's
      // question of such a graph out). No launch has played the selector's page at a kept graph's first
      // picture under an output: it is refused by name, in the scoreboard's own sentence, under a preview,
      // beside an archive and into archives alone. From a second in the graph is made again, and the page is
      // the second graph's.
      const std::string on_a_kept_graph =
          "selecting the scoreboard's corners behind a calibration made in a graph the application keeps, with an "
          "archive or a preview on the launch: the launch draws or reads a scoreboard, and Program of saved would "
          "ask for its corners at the first picture of the graph that calibrated, with the launch's outputs on it";
      std::vector<std::string> first = unselected;
      first.back() = "--enable-sinks=RENDER";
      first.push_back("--options=stitching.rink_mask_frame_time=auto");
      refused_for(
          first, on_a_kept_graph, "the page behind a mask of the first frame under a preview, from the beginning");
      for (const char* sinks : {"RENDER,ENCODE_FILE", "ENCODE_FILE"}) {
        std::vector<std::string> written = first;
        written[written.size() - 2] = std::string("--enable-sinks=") + sinks;
        refused_for(
            written,
            on_a_kept_graph,
            std::string("the page behind a mask of the first frame on a kept graph, from the beginning: ") + sinks);
      }
      // Into the sink that discards the kept graph's page is played (the scoreboard's case of a kept graph).
      {
        std::vector<std::string> discarded = first;
        discarded[discarded.size() - 2] = "--enable-sinks=FAKE";
        opened(discarded, "the page behind a mask of the first frame on a kept graph, into the sink that discards");
        Expect(asks_at_first_picture(), "which asks at its first picture, in the graph that is kept");
      }
      // The layout's variable on the same graph, with the board switched off so that no page is asked: kept
      // into the sink that discards and, since unit 30m's second part, under a preview alone, where the pause
      // that keeps the picture is a pause of the graph that calibrated, which plays before its first picture;
      // refused by name with an archive on the line, alone or beside the preview.
      {
        const fs::path kept_frames = games.parent_path() / "kept-graph-layout-frames";
        fs::create_directories(kept_frames);
        setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", kept_frames.c_str(), 1);
        std::vector<std::string> boardless = first;
        boardless.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        opened(boardless, "the layout's variable on a kept graph under a preview, its board switched off");
        for (const char* sinks : {"RENDER,ENCODE_FILE", "ENCODE_FILE"}) {
          boardless[boardless.size() - 3] = std::string("--enable-sinks=") + sinks;
          refused_for(
              boardless,
              "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on "
              "a launch that calibrates in a graph the application keeps, with an archive on it or in a managed "
              "run: no launch has paused such a graph",
              std::string("the layout's variable on a kept graph with an archive, its board switched off: ") + sinks);
        }
        boardless[boardless.size() - 3] = "--enable-sinks=FAKE";
        opened(boardless, "the layout's variable on a kept graph into the sink that discards");
        boardless[boardless.size() - 3] = "--enable-sinks=RENDER";
        boardless.push_back("--start-time=1");
        opened(boardless, "the layout's variable under a preview on a graph that is made again");
        // And on a launch that calibrates in passes of its own, as the main window's Play of a game it has
        // still to calibrate does at the baseline's mask of a selected time (unit 30i's cases under the
        // windows): no graph of that calibration is kept, and the variable is kept under a preview.
        std::vector<std::string> in_passes = unselected;
        in_passes.back() = "--enable-sinks=RENDER";
        in_passes.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        opened(in_passes, "the layout's variable under a preview on a launch that calibrates in passes");
        // A launch that turns the saved output in the graph it keeps. This game has no record of a rotation,
        // so at any rotation but nought the start-up sees it turn (TurnedLaunch.h), and its mask of the first
        // frame is made in the line's graph, which the application keeps. The launches that play the variable
        // on a turn (unit 30d's third change) turn where the mask is made in passes or none is made, and the
        // launches that pause a kept graph (unit 30m's second part) calibrate at the rotation their game has:
        // under a preview the variable stays refused there, in a sentence of its own; with an archive the
        // kept graph's own answers. Into the sink that discards, from a second in, at the source's pace and
        // where the mask is made in passes the launch goes on; and without the variable.
        std::vector<std::string> turned_kept = first;
        turned_kept.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        turned_kept.push_back("--options=stitching.post_stitch_rotate_degrees=1.5");
        const size_t turned_sinks = turned_kept.size() - 4;
        refused_for(
            turned_kept,
            "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on "
            "a launch that turns the saved output in a graph the application keeps, under a preview: no launch "
            "has paused such a graph",
            "the layout's variable on a turn in a kept graph under a preview, its board switched off");
        turned_kept[turned_sinks] = "--enable-sinks=RENDER,ENCODE_FILE";
        refused_for(
            turned_kept,
            "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on "
            "a launch that calibrates in a graph the application keeps, with an archive on it or in a managed "
            "run: no launch has paused such a graph",
            "the layout's variable on a turn in a kept graph beside an archive: the kept graph's sentence");
        turned_kept[turned_sinks] = "--enable-sinks=FAKE";
        opened(turned_kept, "the layout's variable on a turn in a kept graph into the sink that discards");
        turned_kept[turned_sinks] = "--enable-sinks=RENDER";
        {
          std::vector<std::string> later = turned_kept;
          later.push_back("--start-time=1");
          opened(later, "the layout's variable on a turn under a preview, from a second in: the graph is made again");
          std::vector<std::string> paced = turned_kept;
          paced.push_back("--render-realtime");
          opened(paced, "the layout's variable on a turn under a preview at the source's pace");
          std::vector<std::string> passes = in_passes;
          passes.push_back("--options=stitching.post_stitch_rotate_degrees=1.5");
          opened(passes, "the layout's variable on a turn under a preview whose mask is made in passes");
        }
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
        opened(turned_kept, "a turn in a kept graph under a preview, without the layout's variable");
      }
      first.push_back("--start-time=1");
      opened(first, "the page behind a mask of the first frame under a preview, from a second in");
      Expect(asks_at_first_picture(), "which asks at its first picture, in the graph that is made again");
      // At the source's pace the application keeps no graph: from the beginning too the graph is made again,
      // with the pacer on, and the page is the second graph's. The line is opened; no case plays it.
      first.back() = "--render-realtime";
      opened(first, "the page behind a mask of the first frame under a paced preview, from the beginning");
      Expect(asks_at_first_picture(), "which asks at its first picture, paced");
    }
    for (const char* sinks : {"ENCODE_FILE", "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE", "ENCODE_STITCHED_FILE"}) {
      std::vector<std::string> archived = unselected;
      archived.back() = std::string("--enable-sinks=") + sinks;
      opened(archived, std::string("the page behind the mask into archives alone: ") + sinks);
      Expect(asks_at_first_picture(), std::string("which asks at its first picture: ") + sinks);
    }
    // None of these launches is an exported job's (unit 31g, JobLaunch.h). A job's sinks are file encoders
    // alone, so it has no preview to ask under; and a job of this game, whose rink mask is made in passes of
    // its own (unit 31j), reaches the scoreboard's question as the same line without the flag does, a managed
    // run's, and is refused for its page under a manifest.
    {
      const fs::path manifest = games.parent_path() / "page-job-run.yaml";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      std::vector<std::string> job = unselected;
      job.back() = "--enable-sinks=ENCODE_FILE";
      // Under a manifest the page behind a calibration is played under a preview behind a calibration made
      // in passes (unit 30n), and refused by name on every other managed run: into archives alone, which the
      // Play into archives of a window that embeds no preview is.
      const std::string under_manifest =
          "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
          "scoreboard, and Program of saved would ask for its corners at its first picture once the game is "
          "calibrated; the launch has no preview, and no launch of the one application has played that page "
          "under a manifest without one";
      refused_for(job, under_manifest, "a managed run of this game into the Program archive, which is no job");
      // A manifest's variable that names nothing is no managed run: the same line is opened, and asks at its
      // first picture.
      setenv("HSTREAM_JOB_MANIFEST", "", 1);
      opened(job, "the same line under a manifest's variable that is empty: no managed run, and its page is played");
      Expect(asks_at_first_picture(), "which asks at its first picture");
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      {
        const PreviewEnvironmentKept kept;
        setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
        std::vector<std::string> shown = job;
        shown.back() = "--enable-sinks=RENDER,ENCODE_FILE";
        opened(
            shown,
            "a managed run of this game under a preview beside the Program archive: its mask is made in "
            "passes, and the page behind them is played");
        Expect(asks_at_first_picture(), "which asks at its first picture");
        // The same run with a rink mask of the first frame calibrates in the graph the line asks for, which
        // the application makes again from a second in: the page under a manifest is not played there.
        shown.push_back("--options=stitching.rink_mask_frame_time=auto");
        shown.push_back("--start-time=1");
        refused_for(
            shown,
            "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
            "scoreboard, and Program of saved would ask for its corners at its first picture once the game is "
            "calibrated; the launch calibrates in the graph it asks for, and no launch of the one application has "
            "played that page under a manifest behind such a calibration",
            "a managed run under a preview whose mask is made in the launch's own graph");
      }
      job.push_back("--encode-job");
      refused_for(job, under_manifest, "the same line as an exported job: refused for its page, as its line is");
      job[4] = "--enable-sinks=RENDER,ENCODE_FILE";
      refused_for(
          job,
          "an encode job's line that names a sink that is no file encoder (RENDER): a job writes archives alone "
          "(ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, ENCODE_STITCHED_FILE)",
          "and a job has no preview to ask under");
      unsetenv("HSTREAM_JOB_MANIFEST");
    }
    // With nobody to ask the cropper saves the four zeros that switch the board off, and a detached run asks
    // nobody: both are played, and no page is owed.
    for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(unattended, "1", 1);
      opened(unselected, std::string("the same with nobody to ask: ") + unattended);
      Expect(!asks_at_first_picture(), std::string("and no page is owed: ") + unattended);
      unsetenv(unattended);
    }
    // A page the selector cannot serve ends the run there too: in the selector's sentence.
    setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
    refused_for(
        unselected,
        first_picture("HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0"),
        "a bind host the selector turns down");
    unsetenv("HM_SCOREBOARD_BIND_HOST");
    // The same game with its scoreboard switched off, still without a mask: the mask is made, and the
    // line goes on.
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "rink:\n  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n");
    opened(
        {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"},
        "Program of a game that has no rink mask: the mask is made");
    Expect(!asks_at_first_picture(), "a board that is switched off asks nobody");
    // The same game with its rink mask, the frame the mask was made from, a record of its maps that reads
    // and a scoreboard that is switched off: Program goes on.
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
    opened(program, "Program of a game that has its mask");
    // Where Program's line plays from is kept for the reader that model preparation begins ahead of the
    // launch's first source (unit 24c, ReaderAhead.h): the start the line names, or that it names none. A
    // stitched playback keeps nothing, and neither does a launch that is refused.
    {
      namespace ahead = hm::application::amd::ahead;
      Expect(
          ahead::KeptPlays() && !ahead::KeptPlays()->start_ns,
          "Program's line that names no start: kept, with no start of the line's");
      std::vector<std::string> from = program;
      from.push_back("--start-time=60.25");
      opened(from, "Program from a start its line names");
      Expect(
          ahead::KeptPlays() && ahead::KeptPlays()->start_ns == std::optional<uint64_t>(60250 * GST_MSECOND),
          "the line's start is kept, as the launcher's parser reads it");
      opened(playback, "a stitched playback behind it");
      Expect(!ahead::KeptPlays(), "a stitched playback keeps no start: no reader is begun ahead for it");
      opened(from, "Program from a start again");
      Expect(ahead::KeptPlays().has_value(), "kept again");
      std::vector<std::string> unknown = from;
      unknown.push_back("--no-such-option");
      std::optional<int> finished;
      (void)Says("Program with a word no table has", [&] { finished = Start(unknown); });
      Expect(finished && !ahead::KeptPlays(), "a launch that is refused keeps nothing of the line before it");
      // A start whose two readings differ. The launcher's parser reads a line's start twice, cut at the
      // nanosecond and to the nearest one (AmdPipelineOptions: `start`, `start_nearest`), and the application
      // places its sources by the first (PipelineApp.cpp, `start_time_ns_`). The start that is kept is that
      // reading: kept by the other, a reader would stand a nanosecond from its source's start, be placed
      // again, and nothing would say so.
      {
        std::string differs;
        for (const char* text : {"60.3", "60.7", "61.1", "62.3", "75.9", "60.1", "0.3", "0.7", "1.1", "63.9"})
          if (differs.empty() && hm::hhmmss_to_nanoseconds(text) != hm::hhmmss_to_nearest_nanoseconds(text))
            differs = text;
        Expect(!differs.empty(), "a start whose two readings differ, among ordinary texts");
        if (!differs.empty()) {
          const uint64_t cut = hm::hhmmss_to_nanoseconds(differs);
          std::vector<std::string> odd = program;
          odd.push_back("--start-time=" + differs);
          opened(odd, "Program from a start whose two readings differ");
          Expect(
              ahead::KeptPlays() && ahead::KeptPlays()->start_ns == std::optional<uint64_t>(cut) &&
                  cut != hm::hhmmss_to_nearest_nanoseconds(differs),
              "the start that is kept is the reading the application places its sources by: --start-time=" + differs);
        }
      }
      // The buffer API's variable, which the graph plugins' classes write where model preparation loads
      // them, while the launch's reader may be being made on its own thread. A launch that goes on writes it
      // at its start-up, ahead of every thread of the launch; a writing of the same value behind that, as
      // the classes make it, leaves the environment's array and the variable's entry the ones they were; and
      // a launch that is refused writes nothing of it.
      {
        const auto entry = []() -> const char* {
          for (char** variable = ::environ; variable && *variable; ++variable)
            if (std::strncmp(*variable, "DS_NEW_BUFAPI=", 14) == 0)
              return *variable;
          return nullptr;
        };
        g_unsetenv("DS_NEW_BUFAPI");
        (void)Says("Program with a word no table has, again", [&] { finished = Start(unknown); });
        Expect(finished && !g_getenv("DS_NEW_BUFAPI"), "a launch that is refused writes nothing of the buffer API's variable");
        opened(program, "Program of the game, its environment without the variable");
        Expect(
            g_strcmp0(g_getenv("DS_NEW_BUFAPI"), "1") == 0,
            "a launch that goes on has the buffer API's variable written at its start-up");
        char** const array = ::environ;
        const char* const written = entry();
        g_setenv("DS_NEW_BUFAPI", "1", TRUE);
        Expect(
            ::environ == array && entry() == written && written != nullptr,
            "and the same value written again, as the plugins' classes write it, changes nothing of the environment: "
            "the array and the variable's entry are the ones they were");
      }
      opened(program, "and Program of the game once more");
    }
    // The same game without corners, which plays at once (unit 30d): the page at Program's first picture,
    // for a board that is drawn and for one that is read with a layout. With nobody to ask a layout in use
    // would end the run at that picture, in the cropper's sentence: refused before the claim.
    {
      WriteGame(
          game,
          std::string(kCompleteSettings) + "    rink_mask_status: complete\n" + "rink:\n" + std::string(kMaskFrame));
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
      std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
          << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
             "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
             "max-canvas-dimension-applied=0\n";
      opened(program, "Program of a game that has its mask and no corners: the page at its first picture");
      Expect(asks_at_first_picture(), "and the record keeps that it asks");
      const fs::path layout = games.parent_path() / "reader.json";
      std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                            << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
      std::vector<std::string> read = program;
      read.push_back("--options=rink.scoreboard.readings.layout=" + layout.string());
      opened(read, "the same game read with a layout: the page");
      Expect(asks_at_first_picture(), "a board that is read asks too");
      for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
        setenv(unattended, "1", 1);
        refused_for(
            read,
            first_picture(
                "Scoreboard readings require saved scoreboard corners. Select the board before running with "
                "prompts disabled."),
            std::string("a layout in use with nobody to ask: ") + unattended);
        opened(program, std::string("the board drawn, with nobody to ask: ") + unattended);
        Expect(!asks_at_first_picture(), std::string("no page is owed: ") + unattended);
        unsetenv(unattended);
      }
      // Its archives and a preview of that game: a page at a first picture that no calibration comes before.
      opened(
          {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"},
          "Program into an archive of a game without corners: the page at its first picture");
      // The game as it was: its mask and a scoreboard that is switched off.
      WriteGame(
          game,
          std::string(kCompleteSettings) +
              "    rink_mask_status: complete\n"
              "rink:\n" +
              std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n");
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
      std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
          << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
             "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
             "max-canvas-dimension-applied=0\n";
    }
    // The stitched playback's two rules of this unit, on Program's line.
    const auto program_with = [&](const std::string& word) {
      std::vector<std::string> line = program;
      line.push_back(word);
      return line;
    };
    for (const char* option : {"stitching.projection=cylindrical", "hstream_ui.camera_controls.Use_10_Bit_Grading=0"}) {
      const std::string key = std::string(option).substr(0, std::string(option).find('='));
      refused_for(program_with(std::string("--options=") + option), naming(key), "Program that names " + key);
    }
    for (const char* option :
         {"stitching.calibration_frame_count=3", "stitching.control_point_matcher=superpoint-lightglue"}) {
      const std::string key = std::string(option).substr(0, std::string(option).find('='));
      opened(program_with(std::string("--options=") + option), "Program that names " + key);
    }
    opened(program_with("--options=stitching.blend_mode=alpha"), "Program that names the stitcher's blend");
    // The stitcher's word for each frame's two camera frames (unit 28), which a preview's capture names in
    // its receipt: open on Program's line, as on the stitched playback's.
    opened(
        program_with("--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1"),
        "Program that asks the stitcher for each frame's camera pair");
    refused_for(
        program_with("--options=pipeline.hmstitcher.private-properties.high-bit-depth=0"),
        naming("pipeline.hmstitcher.private-properties.high-bit-depth"),
        "Program that names another private property of the stitcher");
    // The stitcher's typed precision in another spelling is no line of the table: the table's key is the one
    // spelling the window writes.
    refused_for(
        program_with("--options=pipeline.hmstitcher.properties.high_bit_depth=0"),
        naming("pipeline.hmstitcher.properties.high_bit_depth"),
        "Program that names the stitcher's precision in another spelling");
    // The desktop's main window's two settings of the calibration (unit 30h, WindowLine.h), through the
    // start-up, on both lines: each is open where naming it changes nothing the configurator decides.
    {
      const std::string method = "--options=stitching.sync_method=";
      const std::string precision = "--options=pipeline.hmstitcher.properties.high-bit-depth=";
      // The method the launch resolves without the line's word: the baseline's.
      opened(program_with(method + "audio"), "Program that names the method the game is saved with");
      opened(with({method + "audio"}), "a stitched playback that names the method the game is saved with");
      const std::string again =
          "synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=imu, and the "
          "settings of saved under the launch's own give audio; for another method than a game's cameras were "
          "synchronized with the application's configurator can drop the game's saved camera roles and offsets and "
          "synchronize the cameras again, which a line that plays does not";
      refused_for(program_with(method + "imu"), again, "Program that names another method");
      refused_for(with({method + "imu"}), again, "a stitched playback that names another method");
      // The precision's mode the launch resolves without the line's word: nothing is read, and the frame this
      // game's mask names is one that does not read.
      opened(program_with(precision + "auto"), "Program that names the precision's own mode");
      opened(with({precision + "auto"}), "a stitched playback that names the precision's own mode");
      // Another mode. Eight bits by the launch's own word is opened as ten bits is (unit 30k: an eight-bit
      // stitch plays). The panorama alone makes no mask, so nothing compares its precision; Program's is held
      // to the frame its rink mask keeps, which in this game does not read.
      opened(with({precision + "0"}), "a stitched playback at eight bits by the line's word");
      refused_for(
          program_with(precision + "0"),
          "making the rink mask again at another precision: the launch's options or overlay name "
          "pipeline.hmstitcher.properties.high-bit-depth=0, and the frame the rink mask of saved keeps does not read "
          "(Rink-mask input manifest differs from its reference)",
          "Program at eight bits by the line's word, over a kept frame that does not read");
      // With the stitched archive on the line the sinks' own words come first, and the line's sinks are what
      // the question is handed: Program into its archive and the stitched one.
      {
        std::vector<std::string> archives{
            "p",
            "-g",
            "saved",
            "--enable-sources=URI-MULTIPLE",
            "--enable-sinks=ENCODE_FILE,ENCODE_STITCHED_FILE",
            precision + "0"};
        refused_for(
            archives,
            "a stitched archive from a panorama that is not the stitcher's ten-bit one "
            "(pipeline.hmstitcher.properties.high-bit-depth=0 stitches at eight bits)",
            "Program into its archive and the stitched one at eight bits by the line's word");
      }
      // Ten bits by another mode's word. The panorama alone makes no mask, so nothing compares its precision;
      // Program's is held to the frame its rink mask keeps.
      opened(with({precision + "1"}), "a stitched playback at ten bits by the line's word");
      refused_for(
          program_with(precision + "1"),
          "making the rink mask again at another precision: the launch's options or overlay name "
          "pipeline.hmstitcher.properties.high-bit-depth=1, and the frame the rink mask of saved keeps does not read "
          "(Rink-mask input manifest differs from its reference)",
          "Program at another mode than its game resolves, over a kept frame that does not read");
      const std::string unread = "a stitch precision that does not read: pipeline.hmstitcher.properties.high-bit-depth "
                                 "must be auto, true, false, 1, or 0";
      refused_for(program_with(precision + "2"), unread, "Program with a precision that names no mode");
      refused_for(with({precision + "2"}), unread, "a stitched playback with a precision that names no mode");
      // Both, as the window writes them on every line.
      {
        std::vector<std::string> line = program_with(method + "audio");
        line.push_back(precision + "auto");
        opened(line, "Program with the window's two settings at what the game is saved with");
        // And under the scoreboard layout's variable, which the window sets for every native launch at a
        // directory the desktop makes for it: kept on a line that plays (unit 30d).
        const fs::path frames = games.parent_path() / "window-line-layout-frames";
        fs::create_directories(frames);
        setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
        opened(line, "Program with the window's two settings under the layout's variable");
        std::vector<std::string> stitched = with({method + "audio", precision + "auto"});
        opened(stitched, "a stitched playback with the window's two settings under the layout's variable");
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      }
      // A launch the start-up sees calibrate names both by the window's table of such a line (unit 30i,
      // WindowCalibration.h): the method where the launch synchronizes its cameras, and the precision at each
      // mode.
      for (const char* key : {"stitching.sync_method=audio", "pipeline.hmstitcher.properties.high-bit-depth=auto"})
        opened(
            with({"--force-reconfigure", std::string("--options=") + key}),
            std::string("a forced calibration that names ") + key);
    }
    // The mask's frame time (unit 30a): another than the saved mask's makes the mask again, in passes of
    // their own where it is a time; the mask's own, named, makes nothing. A mask of the first frame is made
    // in the launch's own graph: made again where the launch is paced or plays from elsewhere than the
    // recording's beginning, and kept where it plays from there unpaced.
    opened(program_with("--options=stitching.rink_mask_frame_time=-2"), "Program at another frame time of the mask");
    opened(program_with("--options=stitching.rink_mask_frame_time=-1"), "Program that names the mask's own frame time");
    const std::string first_frame = "--options=stitching.rink_mask_frame_time=auto";
    const std::string other_time = "the saved rink mask is of another frame time";
    opened(program_with(first_frame), "Program with a mask of the first frame: the graph is kept");
    {
      std::vector<std::string> later = program_with(first_frame);
      later.push_back("--start-time=1");
      opened(later, "the same from a second into the recording: the graph is made again");
      std::vector<std::string> from_start = program_with(first_frame);
      from_start.push_back("--start-time=0");
      opened(from_start, "the same with the beginning named");
      // A reference the game does not have is a solve, which retires the corners the game saved, the four
      // at nought that switch its board off among them: Program then asks for corners at its first picture
      // (unit 30d), unless the launch switches its board off.
      std::vector<std::string> referenced = program_with(first_frame);
      referenced.push_back("--stitch-frame-time=00:00:05");
      opened(referenced, "the same with a reference that is not the beginning: the page behind the solve");
      Expect(asks_at_first_picture(), "a solve retires the corners, and the launch asks at its first picture");
      referenced.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      opened(referenced, "the same with the board switched off by the launch: the graph is made again");
      Expect(!asks_at_first_picture(), "a launch without a board asks nobody");
    }
    // The same game, its settings with one line more: its mask and its maps' record are written again.
    // `claim`: lines of the saved calibration's own state, which stand behind its owner.
    const auto masked = [&](const std::string& more, const std::string& claim = std::string()) {
      WriteGame(
          game,
          std::string(kCompleteSettings) + claim +
              "    rink_mask_status: complete\n"
              "rink:\n" +
              std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n" +
              more);
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
      std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
          << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
             "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
             "max-canvas-dimension-applied=0\n";
    };
    masked("  stitched_output_pending_authorization_id: one\n");
    refused_for(
        program,
        unread("Pending stitched-output generation must be a nonempty scalar"),
        "Program of a game with an authorization and no output for it");
    masked("");
    opened(program, "and the same game without it");
    // A saved output of another rotation that a rotation in progress keeps (unit 30c). The configurator
    // leaves that output and its mask to the process that authorized the rotation; a line that makes a rink
    // mask needs its own output's, so it is a launch that writes its game and is refused for the rotation
    // in progress: Program's line, and the panorama's with its mask. The panorama's line alone writes
    // nothing and goes on. With that process gone the output is nobody's, and the launch turns it.
    {
      const auto owner = hm::stitching::current_live_stitched_output_owner_process();
      Expect(owner.ok(), "the test's process has an identity an authorization can name");
      const auto kept_output = [&](bool live) {
        masked("");
        YAML::Node saved = YAML::LoadFile((game / "_hockeymon" / "config.yaml").string());
        saved["rink"]["stitched_output_generation"] = turned_test::OutputOf(5);
        saved["rink"]["stitched_output_pending_generation"] = turned_test::OutputOf(7);
        saved["rink"]["stitched_output_pending_authorization_id"] = "kept";
        saved["rink"]["stitched_output_pending_owner_process"] =
            live && owner.ok() ? *owner : std::string("1:1:another-boot");
        std::ofstream(game / "_hockeymon" / "config.yaml") << YAML::Dump(saved) << "\n";
      };
      const std::vector<std::string> masked_panorama{
          "p",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          "--enable-sinks=FAKE",
          "--stitching-calibration-only",
          "--stitching-calibration-with-ice-mask"};
      const std::vector<std::string> panorama{
          "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"};
      const std::string in_progress =
          "a rotation of the stitched output that is in progress: the saved settings of saved hold "
          "rink.stitched_output_pending_generation, an authorization whose process runs, and this launch would "
          "replace the output it is of";
      kept_output(true);
      const std::string listed = Listing(game);
      refused_for(program, in_progress, "Program of a game whose saved output a rotation in progress keeps");
      refused_for(masked_panorama, in_progress, "the panorama with its mask of that game");
      opened(panorama, "the panorama alone of that game, which writes nothing");
      Expect(Listing(game) == listed, "each leaves that game as it was");
      kept_output(false);
      // The launch turns it. The turn retires the corners the game has saved, the four at nought among them,
      // and the board the launch draws is asked for at its first picture, behind the mask (unit 30d).
      opened(program, "Program of the same game with the rotation's process gone: the launch turns it");
      Expect(asks_at_first_picture(), "and asks for its board's corners, which the turn retires");
      opened(masked_panorama, "the panorama with its mask, the rotation's process gone");
      opened(panorama, "the panorama alone, the rotation's process gone");
    }
    // A benchmark of a game whose record is of another rotation than the launch's (unit 30c), at no rotation
    // of its own. The detection benchmark's configurator would drop the game's mask, still and corners for a
    // measurement. The stitching benchmark's would drop nothing, and the benchmark would play the saved maps
    // at the launch's angle, which the one application does not measure yet: each is refused in its own words.
    {
      const std::vector<std::string> detection{
          "p",
          "--benchmark-detection",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          "--enable-sinks=FAKE",
          "--time-limit=86400"};
      const std::vector<std::string> stitching{
          "p",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          "--enable-sinks=FAKE",
          "--benchmark-stitching-only",
          "-t=1"};
      const std::string why =
          "saved (the game's record of the rotation its rink mask was made for is of 1.5 degrees and the launch's "
          "stitched output is rotated by 0)";
      masked("stitching: {generated_field_mask_post_stitch_rotate_degrees: 1.5}\n");
      const std::string listed = Listing(game);
      refused_for(
          detection,
          "the detection benchmark of a game whose saved output it would turn: " + why +
              ": the benchmark plays a saved calibration and leaves its game as it is",
          "the detection benchmark, at no rotation, of a game whose record is of a rotation");
      refused_for(
          stitching,
          "the stitching benchmark of a game whose record or saved output is of another rotation than the launch's: " +
              why + ": the one application does not measure such a game yet",
          "the stitching benchmark, at no rotation, of a game whose record is of a rotation");
      Expect(Listing(game) == listed, "a benchmark that is refused for a rotation leaves the game as it was");
      masked("");
      opened(detection, "the detection benchmark of the same game without that record");
      opened(stitching, "the stitching benchmark of the same game without that record");
      // The stitching benchmark's line with the rotation named at nought, by either spelling: a setting of the
      // calibration that the benchmark does not vary, which the configurator turns down once the game is
      // claimed and before it writes (unit 30e's rule of that line). Said first, by the first such key in the
      // configurator's order.
      for (const auto& [word, key] : std::vector<std::pair<std::string, std::string>>{
               {"--stitch-rotate-degrees=0", "pipeline.hmstitcher.post-stitch-rotate-degrees"},
               {"--options=stitching.post_stitch_rotate_degrees=0", "stitching.post_stitch_rotate_degrees"}}) {
        std::vector<std::string> named = stitching;
        named.push_back(word);
        refused_for(
            named,
            "a launch the application's configurator refuses: The stitching benchmark cannot override a calibration "
            "setting: " +
                key,
            "the stitching benchmark's line with the rotation named: " + word);
      }
    }
    // An option's text at one of the rotation's two keys that is no number to the application, `null` or `~`
    // (unit 30c): the launcher's resolver reads the two words as no rotation named, and the application keeps
    // an option's value as the text it is and ends the launch behind the claim. Refused before it, in the
    // application's reader's words, on a line that plays.
    {
      // The conversion's words, of a copy of a node as the application's merged layers hold an option's.
      std::string conversion;
      try {
        (void)YAML::Clone(YAML::Node(std::string("null"))).as<double>();
      } catch (const std::exception& error) {
        conversion = error.what();
      }
      Expect(conversion.find("bad conversion") != std::string::npos, "a text that is no number: " + conversion);
      const std::string listed = Listing(game);
      for (const char* key : hm::application::amd::turned::kRotationOptionSettings) {
        for (const char* text : {"null", "~"})
          refused_for(
              program_with(std::string("--options=") + key + "=" + text),
              std::string("a launch the application refuses once the game is claimed: Invalid ") + key + ": " +
                  conversion,
              std::string("Program with the option ") + key + "=" + text);
        opened(
            program_with(std::string("--options=") + key + "=0"), std::string("Program with the option ") + key + "=0");
      }
      Expect(Listing(game) == listed, "an option's text that is no number leaves the game as it was");
    }
    // A rotation left authorized that set the game's corners aside (unit 30c): the configurator gives them
    // back when it settles the authorization, behind the claim. The start-up reads the settings as they
    // stand, without corners: it takes a launch that draws the board for one that asks at its first picture
    // (unit 30d), which goes on into the sink that discards. The cropper then finds the corners the settling
    // gave back and asks nobody. One with its board off goes on too.
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) +
            "  scoreboard: {perspective_polygon: null}\n"
            "  stitched_output_pending_generation: another-output\n"
            "  stitched_output_pending_completed_scoreboard_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    opened(program, "Program with its board drawn, of a game whose corners a rotation left authorized set aside");
    Expect(
        asks_at_first_picture(),
        "the start-up reads that game as it stands, without its corners, and takes the launch for one that asks");
    opened(
        program_with("--options=pipeline.hmplaycropper.show-scoreboard=0"),
        "and the same game with its board off, which the configurator settles");
    Expect(!asks_at_first_picture(), "with its board off that launch asks nobody");
    masked("");
    // A calibration a desktop left pending is completed in the launch's own graph, and the start-up hands
    // the request on to what it sees of the calibration: of this game, which has its mask, the line into an
    // archive calibrates under the request alone, in the graph the line asks for (unit 30b). From the
    // recording's beginning the application keeps that graph, and from after the beginning it makes the
    // graph again: the line goes on both ways, because the alignment stands and the kept graph's stitcher
    // has its canvas where it starts (unit 30m). Without the request nothing is calibrated.
    {
      const std::vector<std::string> archive{
          "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"};
      std::vector<std::string> later = archive;
      later.push_back("--start-time=1");
      setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
      opened(
          archive,
          "a calibration left pending for Program into an archive, of a game with its mask: the application keeps "
          "the graph, whose alignment stands");
      opened(later, "the same from a second in: the graph that calibrates is made again");
      // Whichever reference the saved calibration's claim is bound to, and whatever the account's settings
      // say of one: the application keeps the graph or makes it again by them, and the line goes on both
      // ways.
      {
        const fs::path account = games.parent_path() / "home" / ".hstream" / "hstream.yaml";
        fs::create_directories(account.parent_path());
        const auto claimed = [&](const std::string& time) {
          masked(
              "",
              "    backend_generation:\n      invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"
              "      stitch_frame_time: '" +
                  time + "'\n");
        };
        claimed("00:00:00");
        opened(archive, "a claim bound to the beginning, where no layer names a reference: the graph is kept");
        std::ofstream(account) << "stitching: {stitch_frame_time: '00:10:00'}\n";
        opened(archive, "a claim bound to the beginning under an account that names ten minutes: kept too");
        masked("");
        opened(archive, "no claim under that account: the graph is made again");
        std::error_code gone;
        fs::remove(account, gone);
        claimed("00:10:00");
        opened(archive, "a claim bound to ten minutes, where no layer names a reference: the graph is made again");
        std::ofstream(account) << "stitching: {stitch_frame_time: '00:00:00'}\n";
        opened(archive, "a claim bound to ten minutes under an account that names the beginning: made again too");
        fs::remove(account, gone);
        masked("");
      }
      setenv("HSTREAM_CALIBRATION_PENDING", "0", 1);
      opened(archive, "the same line with the request at nought");
      unsetenv("HSTREAM_CALIBRATION_PENDING");
    }
    // A camera framed by the rink map (unit 30b): the game's own settings frame it, and the game has a map's
    // file. Played, and with its mask made again, the line goes on. A launch that makes the alignment again
    // is refused by the game's name: the map is of the alignment it replaces. The panorama's line frames
    // nothing.
    {
      masked("pipeline:\n  ds-playtracker:\n    private-properties: {rink-camera-enable: 1}\n");
      std::ofstream(game / "_hockeymon" / "rink-map.yaml") << "a map\n";
      const std::string undrawn = "--options=pipeline.hmplaycropper.show-scoreboard=0";
      const auto framed_over = [](const std::string& why) {
        return "a camera framed by the rink map on a launch that makes its alignment: the reviewed rink map of "
               "saved is of the alignment the launch replaces (" +
            why + "), and rink-aware framing could not start behind the calibration";
      };
      opened(program, "Program of a game whose settings frame the camera");
      opened(program_with(first_frame), "the same with its mask made again: the alignment stands");
      for (const char* sinks : {"FAKE", "ENCODE_FILE", "RENDER"}) {
        const std::vector<std::string> forced{
            "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", std::string("--enable-sinks=") + sinks,
            "--force-reconfigure", undrawn};
        refused_for(
            forced,
            framed_over("--force-reconfigure"),
            std::string("a forced launch of a game whose settings frame the camera, into ") + sinks);
      }
      {
        std::vector<std::string> referenced = program_with("--stitch-frame-time=00:00:05");
        referenced.push_back(undrawn);
        refused_for(
            referenced,
            framed_over("the line's reference is another time than the calibration's (--stitch-frame-time)"),
            "a reference the game does not have, of a game whose settings frame the camera");
      }
      opened(with({"--force-reconfigure"}), "a forced panorama of the same game frames nothing");
      masked("");
      // The main window names the framing on its line (unit 30i): the key is of the window's table on a
      // launch that calibrates, and the same rule answers it. The game's own settings frame nothing here.
      {
        const std::string by_the_line = "--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1";
        std::ofstream(game / "_hockeymon" / "rink-map.yaml") << "a map\n";
        std::vector<std::string> again = program_with(first_frame);
        again.push_back(by_the_line);
        opened(again, "a mask made again by a line that frames the camera by its own word");
        std::vector<std::string> forced = program;
        forced.insert(forced.end(), {"--force-reconfigure", undrawn, by_the_line});
        refused_for(forced, framed_over("--force-reconfigure"), "a forced line that frames the camera by its own word");
        masked("");
      }
    }
    // The review of a saved ice mask (unit 30f: the prompts). With the variable of the mask's review at exactly
    // 1, a saved mask that is not marked reviewed is one the application's configurator makes again under the
    // prompt, and the AMD launcher opens its review before it plays: the start-up sees the launch calibrate.
    // This game's calibration has an owner, and the launch is opened, on Program's line and on the panorama's
    // line with its mask. The same game with no saved state, as the application leaves one it calibrated
    // itself, has none, and is refused by name. With the mask marked, or the variable at another value, each
    // line plays. The panorama alone makes no mask and is not asked.
    {
      const auto marked = [&](const std::string& mark, bool owned = true) {
        masked("");
        const fs::path config = game / "_hockeymon" / "config.yaml";
        std::string text;
        {
          std::ifstream input(config);
          text.assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        }
        if (!mark.empty()) {
          const std::string head = "mask_frame: {";
          text.replace(text.find(head), head.size(), head + "manually_reviewed: " + mark + ", ");
        }
        if (!owned) {
          const std::string state =
              "hstream_ui:\n  stitching_calibration:\n    status: complete\n"
              "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n    rink_mask_status: complete\n";
          const size_t at = text.find(state);
          Expect(at != std::string::npos, "the fixture's settings hold the calibration's saved state");
          if (at != std::string::npos)
            text.erase(at, state.size());
        }
        std::ofstream(config) << text;
      };
      const std::string unowned =
          "calibrating with a prompt and no owner: HSTREAM_RINK_MASK_PAINT_FLOW asks for it, and saved would be "
          "calibrated (the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its "
          "review (rink.mask_frame.manually_reviewed)) under no owner: a prompt is answered for a calibration that "
          "has an owner, and no launch of the one application has played one that has none; the AMD launcher "
          "reserves an owner for every calibration";
      const std::vector<std::string> masking = with({"--stitching-calibration-with-ice-mask"});
      setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
      marked("");
      opened(program, "Program under the review's variable, its saved mask not marked reviewed, under an owner");
      opened(masking, "the panorama with its mask under the review's variable, the mask not marked, under an owner");
      opened(playback, "a stitched playback under the review's variable makes no mask and is not asked");
      marked("", false);
      refused_for(
          program, unowned, "Program under the review's variable, the mask not marked, of a game with no owner");
      refused_for(masking, unowned, "and the panorama with its mask of that game");
      opened(playback, "a stitched playback of that game makes no mask and is not asked");
      marked("true", false);
      opened(program, "Program under the review's variable, the mask marked reviewed, of a game with no owner");
      marked("true");
      opened(program, "Program under the review's variable, its saved mask marked reviewed");
      opened(masking, "the panorama with its mask under the review's variable, the mask marked reviewed");
      setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "0", 1);
      marked("");
      opened(program, "the variable at another value, the saved mask not marked reviewed");
      opened(masking, "and the panorama with its mask");
      marked("", false);
      opened(program, "the variable at another value, the mask not marked, of a game with no owner");
      marked("true");
      opened(program, "the variable at another value, the saved mask marked reviewed");
      unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
      masked("");
    }
    // Program with a preview (unit 28): a render sink among the line's sinks, alone, with the sink that
    // discards beside it or with archives beside it, and the four options a preview's line may hold, each
    // in a form both tables read alike. A launch that is opened with a preview is given what the AMD
    // launcher gives one before GStreamer starts, and the preview's side then answers the application's
    // question for a renderer.
    {
      const auto preview = [&](const std::string& sinks, std::vector<std::string> more = {}) {
        std::vector<std::string> line{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks};
        line.insert(line.end(), more.begin(), more.end());
        return line;
      };
      const char* const variables[] = {"GST_GL_PLATFORM", "GST_GL_WINDOW", "GST_GL_API"};
      const auto unprepared = [&] {
        for (const char* variable : variables)
          unsetenv(variable);
        unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
      };
      // GStreamer's three variables for GL, as they stand: a dash for one that is not set.
      const auto prepared = [&] {
        std::string text;
        for (const char* variable : variables)
          text += std::string(text.empty() ? "" : " ") + (std::getenv(variable) ? std::getenv(variable) : "-");
        return text;
      };
      const auto draws = [&](const std::vector<std::string>& line, const std::string& gl, const std::string& why) {
        opened(line, why);
        Expect(prepared() == gl, why + ": what GStreamer's GL is given: " + prepared());
        Expect(hm::gpu_preview::renderer_available(), why + ": the launch has a renderer");
      };
      const std::string windows = "--ui-preview-windows=program:41943047,stitched:41943048,source0:41943049";
      unprepared();
      Expect(!hm::gpu_preview::renderer_available(), "a launch without a preview has no renderer");
      draws(preview("RENDER"), "egl - -", "Program into a preview with a window of its own");
      // A launch without a preview that the same process is asked for next has none, and is given nothing.
      unprepared();
      opened(program, "Program into the sink that discards, after it");
      Expect(
          !hm::gpu_preview::renderer_available() && prepared() == "- - -",
          "a launch without a preview is given nothing of a preview's: " + prepared());
      for (const auto& [sinks, more, gl, why] :
           std::vector<std::tuple<std::string, std::vector<std::string>, std::string, std::string>>{
               {"RENDER,FAKE", {}, "egl - -", "a preview and the sink that discards"},
               {"FAKE,RENDER", {}, "egl - -", "the two the other way round"},
               {"RENDER,ENCODE_FILE", {}, "egl - -", "a preview beside the Program archive"},
               {"ENCODE_STITCHED_FILE,RENDER,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE",
                {},
                "egl - -",
                "a preview beside the four archives"},
               {"RENDER", {"--render-realtime"}, "egl - -", "a preview at the source's pace"},
               {"RENDER", {"--render-window-id=41943046"}, "egl x11 -", "a preview in the launch's own window"},
               {"RENDER",
                {"--render-window-id", "41943046", "--render-realtime"},
                "egl x11 -",
                "the window as a word of its own, and the pace"},
               {"RENDER", {windows, "--ui-preview-active=stitched"}, "egl x11 -", "the desktop's channels"},
               {"RENDER,FAKE",
                {"--ui-preview-windows", "program:7", "--ui-preview-active", "none", "--render-realtime"},
                "egl x11 -",
                "one channel that is not shown, each as a word of its own"},
               {"RENDER,ENCODE_FILE",
                {windows, "--ui-preview-active=source0", "--render-realtime", "-t=5", "--start-time=1"},
                "egl x11 -",
                "the desktop's channels beside an archive, with a limit and a start"},
               {"RENDER",
                {"--ui-preview-windows=program:007", "--ui-preview-active=program"},
                "egl x11 -",
                "a window's number with noughts before it, which both tables read as one number"}}) {
        unprepared();
        draws(preview(sinks, more), gl, why);
      }
      // Program's line whose cropper a layer switched off is no line the start-up opens, with a preview or
      // without: the launcher's admission wants each stage that takes the panorama for Program, so the
      // render sink of a launch that goes on is Program's preview or, on a stitched playback's line, the
      // stitched monitor (unit 29b), and never the picture of a Program graph without its cropper.
      unprepared();
      for (const char* sinks : {"RENDER", "RENDER,FAKE", "FAKE"})
        refused_for(
            preview(sinks, {"--options=pipeline.hmplaycropper.enable=0"}),
            "what the AMD launcher's admission refuses: AMD Program currently requires "
            "pipeline.hmplaycropper.enable=1",
            std::string("Program whose cropper a layer switched off, into ") + sinks);
      Expect(!hm::gpu_preview::renderer_available(), "and such a launch is given no renderer");
      // A launch that draws into no window: none is made, on the display the preview's side opens.
      unprepared();
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
      draws(
          preview("RENDER", {windows, "--ui-preview-active=program"}),
          "egl surfaceless gles2",
          "a preview into no window");
      unprepared();
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
      setenv("GST_GL_WINDOW", "wayland", 1);
      draws(preview("RENDER"), "egl surfaceless gles2", "a preview into no window, whatever window system was named");
      unprepared();
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
      setenv("GST_GL_WINDOW", "wayland", 1);
      draws(
          preview("RENDER", {windows, "--ui-preview-active=program"}),
          "egl surfaceless gles2",
          "a preview into no window with the desktop's windows named, whatever window system was named");
      unprepared();
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
      setenv("GST_GL_WINDOW", "wayland", 1);
      draws(
          preview("RENDER", {"--render-window-id=5"}),
          "egl surfaceless gles2",
          "a preview into no window with a window of the launch's named, whatever window system was named");
      unprepared();
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "0", 1);
      draws(
          preview("RENDER", {"--render-window-id=5"}),
          "egl x11 -",
          "a preview that the environment says draws into a window");
      // What is set already and is what a preview needs stays; a variable set to nothing is not set.
      unprepared();
      setenv("GST_GL_PLATFORM", "egl", 1);
      setenv("GST_GL_WINDOW", "x11", 1);
      draws(preview("RENDER", {"--render-window-id=5"}), "egl x11 -", "a preview where EGL and X11 are named already");
      unprepared();
      setenv("GST_GL_PLATFORM", "", 1);
      setenv("GST_GL_WINDOW", "", 1);
      draws(preview("RENDER", {"--render-window-id=5"}), "egl x11 -", "a preview where both are set to nothing");
      // A window of the preview's own keeps the window system the session names.
      unprepared();
      setenv("GST_GL_WINDOW", "wayland", 1);
      draws(preview("RENDER"), "egl wayland -", "a preview with a window of its own in another window system");
      // What the launcher refuses of the environment is refused in its words, and nothing is changed.
      const std::string refuses = "a Program launch the AMD launcher refuses: ";
      const auto undrawn = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
        const std::string before = prepared();
        refused_for(line, refuses + words, why);
        Expect(prepared() == before, why + ": GStreamer's GL is given nothing: " + prepared());
        Expect(!hm::gpu_preview::renderer_available(), why + ": and the launch has no renderer");
      };
      undrawn(
          preview("RENDER", {"--render-window-id=5"}),
          "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11",
          "a named window in another window system");
      undrawn(
          preview("RENDER", {windows, "--ui-preview-active=program"}),
          "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11",
          "the desktop's windows in another window system");
      unprepared();
      setenv("GST_GL_PLATFORM", "glx", 1);
      undrawn(preview("RENDER"), "AMD Program preview requires GST_GL_PLATFORM=egl", "a GL platform that is not EGL");
      unprepared();
      for (const char* value : {"2", "yes", ""}) {
        setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", value, 1);
        undrawn(
            preview("RENDER,FAKE"),
            "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
            std::string("a preview's environment that says neither: '") + value + "'");
      }
      unprepared();
      // A line without a render sink reads none of that.
      setenv("GST_GL_PLATFORM", "glx", 1);
      setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "2", 1);
      opened(program, "Program into the sink that discards, whatever the environment says of a preview");
      unprepared();
      // What the launcher's parser turns down, and what the two tables were not shown to read alike, is no
      // line: refused as a launch.
      for (const auto& more : std::vector<std::vector<std::string>>{
               {"--ui-preview-windows=program:7"},
               {"--ui-preview-active=program"},
               {"--ui-preview-windows=stitched:7", "--ui-preview-active=stitched"},
               {"--ui-preview-windows=program:7,source3:8", "--ui-preview-active=program"},
               {"--ui-preview-windows=program: 7", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:7,", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:0", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:0x10", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:7,stitched:7", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:7,program:8", "--ui-preview-active=program"},
               {"--ui-preview-windows=program:7", "--ui-preview-active=stitched"},
               {"--ui-preview-windows=program:7", "--ui-preview-active=Program"},
               {"--ui-preview-windows=program:7", "--ui-preview-active=program", "--render-window-id=5"},
               {"--render-window-id=0x10"},
               {"--render-window-id=010"},
               {"--render-window-id=-5"},
               {"--render-window-id", "+5"},
               {"--render-window-id=5000000000"},
               {"--render-window-id="},
               {"--render-realtime=1"},
               {"--ui-preview-realtime"},
               {"--headless-render-video"},
               {"--source-render-window-ids=5"},
               {"--web-preview-run-id=4c1f6f2a-55a5-4b0c-8d0b-6a3d9f6f2b11"}})
        refused(preview("RENDER", more), "a preview's line with " + more.front());
      // `--show` (unit 30e) is a word of a line that has the render sink among its sinks: the application
      // switches every sink of a render type on for it, which the line's sinks have done already.
      unprepared();
      draws(preview("RENDER", {"--show"}), "egl - -", "a preview's line that says --show");
      draws(preview("RENDER,FAKE", {"--show"}), "egl - -", "and beside the sink that discards");
      {
        // The word switches on every section of a render type, so the start-up asks, of a line that says it,
        // whether a layer holds a section of the render type the line's RENDER does not name
        // (ShowSwitchesAnotherSink; 5 is the DRM sink's type, program/SinkSchema.h). With the word such a
        // line is refused; without it the same layer is nothing to the line.
        std::ofstream(account) << "pipeline:\n  sink9:\n    type: 5\n    enable: 0\n";
        unprepared();
        refused_for(
            preview("RENDER", {"--show"}),
            "a sink that --show would switch on: pipeline.sink9 is a render sink of the type the line's RENDER does "
            "not name, and the application's --show switches on every section of a render type",
            "a preview's line that says --show over a layer with a section of the DRM sink's type");
        unprepared();
        draws(preview("RENDER"), "egl - -", "the same layer under a line without the word");
        fs::remove(account);
      }
      unprepared();
      not_taken(
          preview("RENDER,FAKE,ENCODE_FILE"),
          "the sink that discards beside a preview and archives (--enable-sinks=ENCODE_FILE,FAKE,RENDER)",
          leave_fake_out,
          "a preview, the sink that discards and an archive");
      refused(preview("RENDER,RENDER"), "the render sink twice");
      // What a launch has to do with a recording is played beside a preview that stands alone or beside
      // archives as it is played without one (unit 31e, RecordingLaunch.h): a managed run of either kind, a
      // replay and a camera planned over it, a recording the launch makes, and a desktop's launch whose
      // recording is switched off. Beside a preview and the sink that discards each is refused by name
      // (RecordingNotPlayedBesideAPreview), behind what the AMD launcher refuses of the same launch. A
      // managed run first, of either kind.
      {
        const std::string launchers = "a Program launch the AMD launcher refuses: ";
        const std::string managed = "a managed run the AMD launcher refuses: ";
        const std::string discarded = "a preview and the sink that discards ";
        const std::string in_a_run = discarded + "in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)";
        const std::string replayed =
            discarded + "beside a recording's replay (telemetry.reuse.mode with RENDER and FAKE)";
        const std::string recorded =
            discarded + "beside a recording the launch names (a telemetry directory with RENDER and FAKE)";
        // A line that is opened with its preview: the launch is given what a preview needs, which for the
        // desktop's windows is an X11 window.
        const auto shown = [&](const std::vector<std::string>& line, const std::string& why) {
          bool windows = false;
          for (const std::string& word : line)
            windows = windows || word.rfind("--ui-preview-windows", 0) == 0;
          unprepared();
          draws(line, windows ? "egl x11 -" : "egl - -", why);
          unprepared();
        };
        const std::vector<std::string> tracks{
            "--options=telemetry.reuse.mode=tracks",
            "--options=telemetry.reuse.database=saved_telemetry-1.db",
            "--options=telemetry.reuse.run_id=run"};
        const std::vector<std::string> detections{
            "--options=telemetry.reuse.mode=detections", "--options=telemetry.reuse.database=a.db"};
        const std::string plan = "--options=rink.camera.look_ahead.enabled=true";
        // The desktop's own words on such a line: its window for Program, shown from the launch on, and the
        // source's pace.
        const std::vector<std::string> desktops{
            "--ui-preview-windows=program:1001", "--ui-preview-active=program", "--render-realtime"};
        const auto and_also = [](std::vector<std::string> words, const std::vector<std::string>& more) {
          words.insert(words.end(), more.begin(), more.end());
          return words;
        };
        const fs::path manifest = games.parent_path() / "preview-run.yaml";
        setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
        std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
        shown(preview("RENDER"), "a managed run for the telemetry alone under a preview");
        shown(preview("RENDER", desktops), "the same run under the desktop's window, at the source's pace");
        shown(
            preview("RENDER", and_also(desktops, detections)),
            "a managed run for the telemetry alone under a preview that replays a recording's detections");
        for (const char* sinks : {"RENDER,FAKE", "FAKE,RENDER"})
          refused_for(
              preview(sinks),
              in_a_run,
              std::string("a managed run for the telemetry alone under a preview and the sink that discards: ") +
                  sinks);
        // What the launcher refuses of a managed run is said in its words, with a preview as without.
        refused_for(
            preview("RENDER,ENCODE_FILE"),
            managed + "Telemetry-only publication cannot start a video archive",
            "a managed run for the telemetry alone whose line has an archive beside the preview");
        refused_for(
            preview("RENDER", {"--options=hstream_ui.job.capture_telemetry=false"}),
            managed + "Publication requires telemetry capture",
            "a managed run for the telemetry alone under a preview whose job records none");
        std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
        for (const char* sinks : {"RENDER,ENCODE_FILE", "ENCODE_STITCHED_FILE,RENDER,ENCODE_PROGRAM_4K_FILE"})
          shown(preview(sinks), std::string("a managed run into archives with a preview beside them: ") + sinks);
        // A recorded game played again under a manifest, beside a preview: a replay of tracks into the 4K
        // copy, and the same with the camera planned over them.
        shown(
            preview("RENDER,ENCODE_PROGRAM_4K_FILE", and_also(desktops, tracks)),
            "a managed run into the 4K copy beside a preview that replays a recording's tracks");
        shown(
            preview("RENDER,ENCODE_PROGRAM_4K_FILE", and_also(tracks, {plan})),
            "and with a camera planned over the replayed tracks");
        refused_for(
            preview("RENDER"),
            managed + "Archive publication requires a video sink",
            "a managed run into archives whose line has a preview alone");
        refused_for(
            preview("RENDER,FAKE"),
            managed + "Archive publication requires a video sink",
            "and one whose line has a preview and the sink that discards");
        std::ofstream(manifest) << "state: created\n";
        refused_for(
            preview("RENDER"),
            managed + "Managed pipeline requires a running manifest",
            "a run that is not under way, under a preview");
        fs::remove(manifest);
        // A manifest's name that is empty is no managed run: the preview is opened as with none.
        setenv("HSTREAM_JOB_MANIFEST", "", 1);
        shown(preview("RENDER,ENCODE_FILE"), "a preview beside an archive under a manifest's name that is empty");
        unsetenv("HSTREAM_JOB_MANIFEST");
        // A recording's replay, and a camera planned over it.
        shown(preview("RENDER", tracks), "a preview beside a replay of a recording's tracks");
        shown(
            preview("RENDER", and_also(desktops, tracks)),
            "the same replay under the desktop's window, at the source's pace");
        shown(
            preview("RENDER,ENCODE_FILE", detections),
            "a preview beside an archive and a replay of a recording's detections");
        shown(
            preview("RENDER", and_also(tracks, {"--require-telemetry-replay"})),
            "a preview beside a replay its line requires");
        shown(preview("RENDER", and_also(tracks, {plan})), "a preview beside a camera planned over replayed tracks");
        refused_for(
            preview("RENDER,FAKE", tracks),
            replayed,
            "a preview and the sink that discards beside a replay of a recording's tracks");
        refused_for(
            preview("FAKE,RENDER", and_also(tracks, {plan})),
            replayed,
            "a preview and the sink that discards beside a camera planned over replayed tracks");
        // What is refused of a replay or of a plan without a preview is refused with one, in the same words.
        refused_for(
            preview("RENDER", {plan}),
            "a camera planned over a recording: rink.camera.look_ahead.enabled plans the camera over a recorded run: "
            "record the game's telemetry, then set telemetry.reuse.mode to tracks and select that recording",
            "a planned camera beside a preview without a replay of tracks");
        refused_for(
            preview("RENDER", {"--require-telemetry-replay"}),
            launchers + "Historical telemetry was required but no reuse mode was selected",
            "a preview whose line requires a replay that no setting selects");
        // A recording the launch makes itself: a directory its line names.
        const std::string directory = "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" +
            (games.parent_path() / "preview-recordings").string();
        const std::string off = "--options=hstream_ui.job.capture_telemetry=false";
        shown(preview("RENDER", {directory}), "a preview whose launch records into a directory it names");
        Expect(!hm::application::amd::RecordingSwitchedOff(), "and its recording is not switched off");
        shown(
            preview("RENDER", and_also(desktops, {directory})),
            "the same launch under the desktop's window, at the source's pace");
        shown(preview("RENDER,ENCODE_FILE", {directory}), "and with an archive beside the preview");
        refused_for(
            preview("RENDER,FAKE", {directory}),
            recorded,
            "a preview and the sink that discards in a launch that records into a directory it names");
        // A desktop's launch whose own layer switches that recording off records nothing: opened beside a
        // preview, with its answer kept for model preparation; with the sink that discards beside the
        // preview it is refused for the directory it names.
        setenv("HSTREAM_UI_PARENT_PID", "1", 1);
        setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
        shown(preview("RENDER", {directory, off}), "a desktop's preview whose launch switches its recording off");
        Expect(hm::application::amd::RecordingSwitchedOff(), "and its answer is kept for model preparation");
        shown(preview("RENDER", {directory}), "a desktop's preview whose launch records");
        Expect(!hm::application::amd::RecordingSwitchedOff(), "and the answer is the last launch's");
        refused_for(
            preview("RENDER,FAKE", {directory, off}),
            recorded,
            "the desktop's launch that switches its recording off, with the sink that discards beside the preview");
        unsetenv("HSTREAM_UI_PARENT_PID");
        unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
        Expect(
            !fs::exists(games.parent_path() / "preview-recordings"),
            "no directory is made for a recording before the claim");
        // Nothing is made before the claim with a preview either: a managed run that captures into its game
        // is opened where the game has its state directory, and where it has none the game is a new one,
        // which a managed run calibrates (unit 30b): the line is refused before the launcher's resolver of
        // its recording is asked, which would make that directory (RecordingLaunch.h, LaunchersRecording).
        setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
        std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
        const std::vector<std::string> into_the_game = preview(
            "RENDER",
            {"--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" +
             (game / "preview-recordings").string()});
        shown(into_the_game, "a managed run under a preview that captures into a directory inside its game");
        const fs::path aside = games.parent_path() / "preview-state-aside";
        fs::rename(game / "_hockeymon", aside);
        // A new game has no corners for the board the baseline draws: the launch switches its board off.
        std::vector<std::string> of_a_new_game = into_the_game;
        of_a_new_game.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        refused_for(
            of_a_new_game,
            "a managed run of a game that has no state directory (" + (game / "_hockeymon").string() + ")",
            "the same run under a preview, of a game without its state directory");
        Expect(!fs::exists(fs::symlink_status(game / "_hockeymon")), "and no state directory is made for it");
        fs::rename(aside, game / "_hockeymon");
        Expect(!fs::exists(game / "preview-recordings"), "nor a directory for the recording, in either");
        fs::remove(manifest);
        unsetenv("HSTREAM_JOB_MANIFEST");
      }
      // The four settings a line without a preview plays since unit 31b are played beside a preview that
      // stands alone or beside archives (unit 31e): the rink map on an archive, a camera framed by the rink
      // map, a detector that passes frames by and an archive at the launcher's own bitrate key. Beside a
      // preview and the sink that discards, a framed camera and an interval are refused, each by its name
      // (SettingsBesideAPreview.h), with the game as it was; the map and the key need an archive, which that
      // line has not, and are passed over there.
      {
        const auto discarded = [](const std::string& what, const std::string& key) {
          return "a preview and the sink that discards beside " + what + " (" + key + " with RENDER and FAKE)";
        };
        const std::string mapped = "--options=output.rink-map.enable=true";
        const std::string framed = "--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1";
        const std::string interval = "--options=pipeline.primary-gie.interval=1";
        const std::string keyed = "--options=runtime.amd.output.bitrate_kbps=20000";
        // The game has its map's file, so that a framed line is one the readings before this one play.
        std::ofstream(game / "_hockeymon" / "rink-map.yaml") << "a map\n";
        // Every entry below the game: its name, and for a file its size, its time and its bytes.
        const auto listing = [&] {
          std::map<std::string, std::string> entries;
          std::error_code error;
          for (fs::recursive_directory_iterator entry(game, fs::directory_options::skip_permission_denied, error), end;
               !error && entry != end;
               entry.increment(error)) {
            std::string line = entry->is_symlink(error) ? "link" : entry->is_directory(error) ? "directory" : "file";
            if (line == "file") {
              std::ifstream input(entry->path(), std::ios::binary);
              const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
              line += " " + std::to_string(bytes.size()) + " " +
                  std::to_string(fs::last_write_time(entry->path(), error).time_since_epoch().count()) + " " +
                  std::to_string(std::hash<std::string>{}(bytes));
            }
            entries[entry->path().lexically_relative(game).string()] = line;
          }
          std::string text;
          for (const auto& [name, line] : entries)
            text += name + ": " + line + "\n";
          return text;
        };
        const std::string before = listing();
        refused_for(
            preview("RENDER,FAKE", {framed}),
            discarded(
                "a camera framed by the rink map", "pipeline.ds-playtracker.private-properties.rink-camera-enable"),
            "a camera framed by the rink map beside a preview and the sink that discards");
        refused_for(
            preview("FAKE,RENDER", {interval}),
            discarded("a detector that passes frames by", "pipeline.primary-gie.interval"),
            "a detector that passes frames by beside the sink that discards and a preview");
        refused_for(
            preview("RENDER,FAKE", {framed, interval, mapped, keyed}),
            discarded(
                "a camera framed by the rink map", "pipeline.ds-playtracker.private-properties.rink-camera-enable"),
            "the four together beside a preview and the sink that discards: framing is said");
        // A line that also names a recording is refused for the recording, which the start-up asks first.
        refused_for(
            preview(
                "RENDER,FAKE",
                {interval,
                 "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" +
                     (game / "preview-recordings").string()}),
            "a preview and the sink that discards beside a recording the launch names (a telemetry directory with "
            "RENDER and FAKE)",
            "a recording and an interval beside a preview and the sink that discards: the recording is said");
        // What the launcher refuses of such a launch is said in its words, behind the preview as without one.
        for (const char* sinks : {"RENDER", "RENDER,FAKE", "RENDER,ENCODE_FILE"})
          refused_for(
              preview(sinks, {framed, "--options=pipeline.ds-playtracker.private-properties.rink-camera-zoom=1"}),
              "a Program launch the AMD launcher refuses: "
              "pipeline.ds-playtracker.private-properties.rink-camera-zoom is not a rink-framing setting",
              std::string("a name that is no rink-framing setting, on a preview's line: ") + sinks);
        // What the launcher's resolver refuses of the rink map's settings is said in its words on a preview's
        // line as on every other, with the map on and with it off.
        for (const char* sinks : {"RENDER", "RENDER,FAKE", "FAKE,RENDER", "RENDER,ENCODE_FILE"}) {
          const std::string refuses =
              "a Program launch the AMD launcher refuses: "
              "Invalid output.rink-map size, position or pool-frames (2..32)";
          refused_for(
              preview(sinks, {mapped, "--options=output.rink-map.size=huge"}),
              refuses,
              std::string("a rink map's size that its resolver does not take, on a preview's line: ") + sinks);
          refused_for(
              preview(sinks, {"--options=output.rink-map.pool-frames=1"}),
              refuses,
              std::string("a count of the map's pool frames that it does not take, with the map off: ") + sinks);
        }
        Expect(
            !before.empty() && listing() == before,
            "the refusals beside a preview left the game as it was, by every file's size, time and bytes");
        // Each of the four beside a preview that stands alone or beside archives is opened, with its preview.
        const auto shown = [&](const char* sinks, const std::vector<std::string>& more, const std::string& why) {
          unprepared();
          draws(preview(sinks, more), "egl - -", why + ": " + sinks);
          unprepared();
        };
        for (const char* sinks : {"RENDER,ENCODE_FILE", "ENCODE_STITCHED_FILE,RENDER"})
          shown(sinks, {mapped}, "the rink map on an archive beside a preview");
        for (const char* sinks : {"RENDER", "RENDER,ENCODE_FILE"})
          shown(sinks, {framed}, "a camera framed by the rink map beside a preview");
        for (const char* sinks : {"RENDER", "RENDER,ENCODE_PROGRAM_4K_FILE"})
          shown(sinks, {interval}, "a detector that passes frames by beside a preview");
        for (const char* sinks : {"RENDER,ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE,RENDER"})
          shown(sinks, {keyed}, "the launcher's bitrate key beside a preview and an archive it decides");
        shown("RENDER,ENCODE_FILE", {framed, interval, mapped, keyed}, "the four together beside a preview");
        Expect(listing() == before, "and the start-up made nothing in the game for them");
        fs::remove(game / "_hockeymon" / "rink-map.yaml");
        // A line that writes no archive has nothing to draw the map on, and a key that decides no archive's
        // bitrate changes nothing.
        shown("RENDER", {mapped}, "a preview alone, with the rink map named");
        shown("RENDER,FAKE", {mapped}, "a preview and the sink that discards, with the rink map named");
        shown("RENDER", {keyed}, "a preview alone, with the launcher's bitrate key named");
        shown("RENDER,FAKE", {keyed}, "a preview and the sink that discards, with the launcher's bitrate key named");
        shown(
            "RENDER,ENCODE_PROGRAM_MOBILE_FILE",
            {keyed},
            "a preview beside the mobile copy, whose bitrate the key does not decide");
      }
      // Unit 25's rule holds on a preview's line, with unit 30a's table: a setting of the calibration the
      // table does not open is refused, and one it opens goes on.
      refused_for(
          preview("RENDER", {"--options=stitching.projection=cylindrical"}),
          naming("stitching.projection"),
          "a preview's line that names a projection");
      draws(
          preview("RENDER", {"--options=stitching.calibration_frame_count=3"}),
          "egl - -",
          "a preview's line that names a frame count");
      // A calibration in the launch's own graph with a preview on it (unit 30b): the mask of the first frame
      // is made in the graph the line asks for, alone, with the sink that discards and with an archive. Not
      // paced and from the recording's beginning the application keeps that graph; paced, or from after the
      // beginning, it makes the graph again. The line goes on each way: the alignment stands, so the kept
      // graph's stitcher has its canvas where it starts (unit 30m).
      for (const char* sinks : {"RENDER", "RENDER,FAKE", "RENDER,ENCODE_FILE"}) {
        draws(
            preview(sinks, {first_frame}),
            "egl - -",
            std::string("a mask of the first frame that is owed under a preview, from the beginning: ") + sinks);
        unprepared();
        draws(
            preview(sinks, {first_frame, "--render-realtime"}),
            "egl - -",
            std::string("a mask of the first frame under a paced preview: ") + sinks);
        unprepared();
        draws(
            preview(sinks, {first_frame, "--start-time=1"}),
            "egl - -",
            std::string("a mask of the first frame under a preview, from a second in: ") + sinks);
        unprepared();
      }
      // A render sink's own size, clock or lateness, where a layer names one: the AMD preview has each by
      // another rule, and the line is refused by name, with a preview alone and beside an archive. What
      // names NVIDIA's device is passed over. A line without the render sink shows no preview and is not
      // read for them.
      for (const auto& [key, what] : std::vector<std::pair<std::string, std::string>>{
               {"width", "size"}, {"height", "size"}, {"sync", "clock"}, {"qos", "lateness"}}) {
        const std::string path = "pipeline.sink1." + key;
        refused_for(
            preview("RENDER", {"--options=" + path + "=1"}),
            "a render sink's " + what + " by its own section (" + path + ")",
            "a preview whose line names its sink's " + key);
      }
      refused_for(
          preview("RENDER,ENCODE_FILE", {"--options=pipeline.sink1.sync=0"}),
          "a render sink's clock by its own section (pipeline.sink1.sync)",
          "a preview beside an archive whose line names the render sink's clock");
      unprepared();
      draws(
          preview("RENDER", {"--options=pipeline.sink1.gpu-id=0"}),
          "egl - -",
          "a preview whose line names its sink's device");
      unprepared();
      opened(
          program_with("--options=pipeline.sink1.sync=0"),
          "Program into the sink that discards, with the render sink's clock named");
      unprepared();
    }
    // A recording on Program's line (unit 31a, RecordingLaunch.h): a replay, a camera planned over it, what
    // the launch records, a managed run for the telemetry alone, and the structural file a line may name.
    {
      namespace amd = hm::application::amd;
      const std::string launchers = "a Program launch the AMD launcher refuses: ";
      const std::string managed = "a managed run the AMD launcher refuses: ";
      const auto program_and = [&](const std::vector<std::string>& more) {
        std::vector<std::string> line = program;
        line.insert(line.end(), more.begin(), more.end());
        return line;
      };
      const auto and_also = [](std::vector<std::string> words, const std::vector<std::string>& more) {
        words.insert(words.end(), more.begin(), more.end());
        return words;
      };
      const std::vector<std::string> tracks{
          "--options=telemetry.reuse.mode=tracks",
          "--options=telemetry.reuse.database=saved_telemetry-1.db",
          "--options=telemetry.reuse.run_id=run"};
      opened(program_and(tracks), "Program that replays a recording's tracks");
      opened(
          program_and({"--options=telemetry.reuse.mode=detections", "--options=telemetry.reuse.database=a.db"}),
          "Program that replays a recording's detections");
      opened(program_and(and_also(tracks, {"--require-telemetry-replay"})), "a replay the line requires");
      // A replay of detections beside an interval of the launch's own that the admission refuses of a launch
      // without the replay, below nought or of the tracker's lost-frame budget: opened, as the launcher's
      // admission opens it, which asks nothing of the launch's interval under such a replay. The launch's
      // interval gives way to the recording's: where the application opens the replay it switches the
      // detector off and puts the recording's interval in the section's place (PipelineApp.cpp, behind
      // TelemetryReplay::Open), before model preparation, and the replay's tracker holds that interval to its
      // budget (ReplayTracker.cpp).
      const std::vector<std::string> detections{
          "--options=telemetry.reuse.mode=detections", "--options=telemetry.reuse.database=a.db"};
      opened(
          program_and(and_also(detections, {"--options=pipeline.primary-gie.interval=-1"})),
          "a replay of detections beside an interval below nought");
      opened(
          program_and(and_also(detections, {"--options=pipeline.primary-gie.interval=30"})),
          "a replay of detections beside an interval of the tracker's budget");
      refused_for(
          program_and({"--require-telemetry-replay"}),
          launchers + "Historical telemetry was required but no reuse mode was selected",
          "a replay the line requires and no setting selects");
      refused(with({"--require-telemetry-replay"}), "a replay required of a stitched playback");
      refused(with(and_also(tracks, {"--require-telemetry-replay"})), "and one that its settings select all the same");
      refused(program_and({"--require-telemetry-replay=1"}), "the flag given a value");
      // A camera planned over the recording: played over replayed tracks, refused in the shared words elsewhere.
      const std::string plan = "--options=rink.camera.look_ahead.enabled=true";
      opened(program_and(and_also(tracks, {plan})), "a camera planned over replayed tracks");
      refused_for(
          program_and({plan}),
          "a camera planned over a recording: rink.camera.look_ahead.enabled plans the camera over a recorded run: "
          "record the game's telemetry, then set telemetry.reuse.mode to tracks and select that recording",
          "a planned camera without a replay of tracks");
      // The structural file a line names: the one both programs read anyway, on either line.
      const auto bundled = hm::baseline_config::resolve_root();
      Expect(bundled.ok(), "the configuration's directory is found for the structural file");
      const std::string file = bundled.ok() ? (*bundled / "ds_hockey_app_config.yaml").string() : std::string();
      opened(program_and({"-c", file}), "Program that names the one structural file by its letter");
      opened(program_and({"--cfg-file", file}), "by its long name");
      opened(with({"--cfg-file=" + file}), "a stitched playback that names it");
      opened(with({"-c", file}), "a stitched playback that names it by its letter");
      const std::string another =
          "a structural file of the launch's own (--cfg-file x.yaml): the one application for AMD reads the "
          "bundled ds_hockey_app_config.yaml alone";
      const std::string two =
          "a launch of 2 structural files (--cfg-file): the one application for AMD reads one, the bundled "
          "ds_hockey_app_config.yaml";
      refused_for(program_and({"-c", "x.yaml"}), another, "Program that names another structural file");
      refused_for(with({"--cfg-file", "x.yaml"}), another, "a stitched playback that names another");
      refused_for(with({"-c", "x.yaml"}), another, "a stitched playback that names another by the letter");
      refused_for(program_and({"-c", file, "--cfg-file=" + file}), two, "two structural files, the one file twice");
      refused_for(with({"-c", file, "-c", file}), two, "a stitched playback that names two");
      refused(program_and({"-c"}), "the letter without its file");
      refused(with({"-c"}), "the letter without its file on a stitched playback's line");
      // What the launch records: a desktop's launch that switches its recording off is kept as one for model
      // preparation, and no other.
      const std::vector<std::string> recorded{
          "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=/recordings",
          "--options=hstream_ui.job.capture_telemetry=false"};
      opened(program_and(recorded), "a launch that names a directory and its job's choice");
      Expect(!amd::RecordingSwitchedOff(), "outside a desktop the recording is not switched off");
      setenv("HSTREAM_UI_PARENT_PID", "1", 1);
      setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
      opened(program_and(recorded), "a desktop's launch that switches its recording off");
      Expect(amd::RecordingSwitchedOff(), "its answer is kept for model preparation");
      opened(program_and({recorded.front()}), "a desktop's launch that records");
      Expect(!amd::RecordingSwitchedOff(), "and the answer is the last launch's");
      unsetenv("HSTREAM_UI_PARENT_PID");
      unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
      std::ofstream(games.parent_path() / "nulled.yaml")
          << "pipeline: {ds-playtracker: {private-properties: {telemetry-db-dir: ~}}}\n";
      refused_for(
          program_and({"--settings-overlay", (games.parent_path() / "nulled.yaml").string()}),
          "a telemetry directory set to null (pipeline.ds-playtracker.private-properties.telemetry-db-dir): the AMD "
          "launcher takes it for unset, and the application for a directory of the null's name",
          "a telemetry directory an overlay sets to null");
      // A managed run: its manifest's kind against the line's sinks.
      const fs::path manifest = games.parent_path() / "run.yaml";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      const std::vector<std::string> archived{
          "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"};
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      opened(program, "a managed run of Program for the telemetry alone");
      opened(program_and(tracks), "a managed run for the telemetry alone that replays a recording");
      refused_for(
          archived,
          managed + "Telemetry-only publication cannot start a video archive",
          "the same run with an archive on its line");
      refused_for(
          program_and({"--options=hstream_ui.job.capture_telemetry=false"}),
          managed + "Publication requires telemetry capture",
          "a run for the telemetry alone whose job records none");
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      opened(archived, "a managed run of Program into an archive");
      opened(and_also(archived, tracks), "the same run with a recording's tracks replayed");
      opened(and_also(archived, and_also(tracks, {plan})), "and with a camera planned over them");
      // A managed run of a launch that calibrates (unit 30b): its mask made again, in passes of their own
      // or in the graph the line asks for, and a calibration a desktop left pending. In that graph, from
      // the recording's beginning, the application keeps the graph with the archive on it, and from after
      // the beginning it makes the graph again: the run goes on both ways, under a manifest as without one,
      // because the alignment stands (unit 30m). With a recording's replay such a launch is refused in the
      // application's own sentence.
      opened(
          and_also(archived, {"--options=stitching.rink_mask_frame_time=-2"}),
          "a managed run whose mask is made again in passes");
      opened(
          and_also(archived, {first_frame}),
          "a managed run whose mask is made again in the launch's own graph, from the beginning: the graph is kept");
      opened(
          and_also(archived, {first_frame, "--start-time=1"}),
          "a managed run whose mask is made again in the launch's own graph, from a second in");
      setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
      opened(
          archived,
          "a managed run that completes a calibration left pending, from the beginning: the graph is kept");
      opened(
          and_also(archived, {"--start-time=1"}),
          "a managed run that completes a calibration left pending, from a second in");
      unsetenv("HSTREAM_CALIBRATION_PENDING");
      refused_for(
          and_also(archived, and_also(tracks, {first_frame})),
          "a launch the application refuses once the game is claimed: Historical telemetry requires completed, "
          "unchanged stitching calibration (saved would be calibrated first: " +
              other_time + ")",
          "a managed run that replays a recording and makes its mask again");
      refused_for(program, managed + "Archive publication requires a video sink", "the same run with no archive");
      std::ofstream(manifest) << "state: created\n";
      refused_for(program, managed + "Managed pipeline requires a running manifest", "a run that is not under way");
      fs::remove(manifest);
      {
        std::optional<int> finished;
        const std::string said = Says("a manifest that is not there", [&] { finished = Start(program); });
        Expect(
            finished && *finished == 78 &&
                said.rfind(
                    "The AMD application does not yet support a managed run whose manifest does not read "
                    "(HSTREAM_JOB_MANIFEST): ",
                    0) == 0,
            "a managed run whose manifest is not there: " + said);
      }
      unsetenv("HSTREAM_JOB_MANIFEST");
      opened(program, "and the same line with no managed run");
      // A name of a manifest that is empty is no managed run, as the launcher and the publication read it:
      // Program's line is opened as with none. A stitched playback is refused under the variable whatever
      // it holds, as before.
      setenv("HSTREAM_JOB_MANIFEST", "", 1);
      opened(program, "Program under a manifest's name that is empty");
      opened(program_and(tracks), "and with a recording's tracks replayed");
      refused(playback, "a stitched playback under a manifest's name that is empty");
      // Nothing is made before the claim. The launcher's resolver of a launch's recording makes a game's
      // state directory for a managed run that captures into the game (RecordingLaunch.h): a game without
      // that directory is a new game, which a managed run calibrates (unit 30b): the line is refused by
      // name before the resolver is asked, and none is made.
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      const std::vector<std::string> into_the_game = program_and(
          {"--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + (game / "recordings").string()});
      opened(into_the_game, "a managed run that captures into a directory inside its game");
      const fs::path aside = games.parent_path() / "state-aside";
      fs::rename(game / "_hockeymon", aside);
      // A new game has no corners for the board the baseline draws: the launch switches its board off.
      std::vector<std::string> of_a_new_game = into_the_game;
      of_a_new_game.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      refused_for(
          of_a_new_game,
          "a managed run of a game that has no state directory (" + (game / "_hockeymon").string() + ")",
          "the same run of a game without its state directory");
      Expect(!fs::exists(fs::symlink_status(game / "_hockeymon")), "and no state directory is made for it");
      fs::rename(aside, game / "_hockeymon");
      fs::remove(manifest);
      unsetenv("HSTREAM_JOB_MANIFEST");
    }
    // A scoreboard in use: this game's four corners at nought are none. The camera's switch alone is no
    // camera to the launcher's resolver, which draws from the camera's own crop: refused in the launcher's
    // words (unit 31i; a camera with its crop and a recording is ScoreboardCameraLaunchTest's). Saved
    // corners at which the board is drawn are played (unit 30d).
    const std::string no_crop =
        "a Program launch the AMD launcher refuses: AMD scoreboard requires a saved polygon; select it before "
        "playback";
    refused_for(
        program_with("--options=rink.scoreboard.camera.enabled=true"),
        no_crop,
        "Program with the scoreboard camera's switch alone");
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrameAlone) +
            "  stitched_output_generation: an-output\n"
            "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    opened(program, "Program of a game whose scoreboard is drawn at saved corners");
    Expect(!asks_at_first_picture(), "a board at saved corners asks nobody");
    masked("");
    // Program at another rotation than the saved output's turns it, and makes the mask for its own output
    // (unit 30c). The turn retires the corners with the output they were chosen on, so a board that is drawn
    // or read is asked as one without corners (unit 30d): the launch is opened and asks for them at its
    // first picture, behind the mask, on every set of sinks; in a managed run that page is played under a
    // preview, where the mask is made in passes, and refused by name with no preview; and where it would end
    // the launch, the launch is refused before the claim.
    std::vector<std::string> turned = program;
    turned.push_back("--options=stitching.post_stitch_rotate_degrees=1.5");
    opened(turned, "Program at a rotation with its board drawn");
    Expect(asks_at_first_picture(), "a turn retires the corners: the launch asks at its first picture");
    // With the layout's variable a launch that turns is opened, this one, which makes its mask again, as
    // the panorama's line, which makes none: the desktop's Play with its Rotation control moved. A value
    // that is no directory is refused there as on any line.
    {
      const fs::path frames = games.parent_path() / "turned-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      opened(turned, "Program at a rotation, which makes its mask, under the layout's variable");
      std::vector<std::string> hidden = turned;
      hidden.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      opened(hidden, "the same with its board hidden, under the layout's variable");
      Expect(!asks_at_first_picture(), "a hidden board behind a turn asks nobody");
      opened(program, "the same line without the turn, under the layout's variable");
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", "frames", 1);
      refused_for(
          turned,
          "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR): its "
          "value is no absolute path of a directory",
          "Program at a rotation under a layout's variable that names no directory");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    }
    {
      std::vector<std::string> written = turned;
      for (std::string& word : written)
        if (word == "--enable-sinks=FAKE")
          word = "--enable-sinks=ENCODE_FILE";
      // The page behind a turn is played on every set of sinks, as behind any calibration (unit 30d): the
      // turned output's rink mask is made first, and the graph that plays asks at its first picture.
      opened(written, "Program at a rotation with its board drawn, into an archive");
      Expect(asks_at_first_picture(), "which asks at its first picture, behind the turned output's mask");
      std::vector<std::string> shown = turned;
      for (std::string& word : shown)
        if (word == "--enable-sinks=FAKE")
          word = "--enable-sinks=RENDER";
      {
        const PreviewEnvironmentKept kept;
        setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
        opened(shown, "Program at a rotation with its board drawn, under a preview");
        Expect(asks_at_first_picture(), "which asks at its first picture too");
        // The desktop's main window writes the rotation's word in Program's mode too, beside its own
        // settings (unit 30n's table of a launch that writes its game): the label, the pace, the method and
        // the precision as the launch resolves them without the line's words, the renderer, the tone and
        // the sound. Its Play with the Rotation control moved and no export is this launch: opened, and it
        // asks at its first picture behind the turned output's mask.
        std::vector<std::string> by_the_window = shown;
        by_the_window.insert(
            by_the_window.end(),
            {"--output-label=",
             "--options=playback.realtime=false",
             "--options=stitching.sync_method=audio",
             "--options=pipeline.hmstitcher.properties.high-bit-depth=auto",
             "--options=stitching.canvas_renderer=native",
             "--options=video_out.tone.shadow_lift_percent=0",
             "--options=video_out.tone.lift_shadow_black_point=false",
             "--options=video_out.tone.exposure=0",
             "--options=pipeline.hmaudio.enable=1"});
        opened(by_the_window, "Program at a rotation with its board drawn, under a preview, by the window's line");
        Expect(asks_at_first_picture(), "which asks at its first picture as well");
        for (std::string& word : shown)
          if (word == "--enable-sinks=RENDER")
            word = "--enable-sinks=RENDER,ENCODE_FILE";
        opened(shown, "Program at a rotation with its board drawn, under a preview beside an archive");
      }
      {
        // In a managed run the page behind a turn is asked as behind any calibration there (unit 30n): with
        // no preview it is the managed run's refusal, in the turn's words; under a preview behind the turned
        // output's mask, which is made in passes, it is played (the scoreboard's case turn_page_managed: the
        // desktop's Play with an export on behind a Rotation control that was moved).
        const fs::path manifest = games.parent_path() / "turned-page-run.yaml";
        std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
        setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
        const std::string turned_in_a_run =
            "selecting the scoreboard's corners behind a turn of the saved output in a managed run: the launch "
            "draws or reads a scoreboard, and Program of saved would ask for its corners at its first picture once "
            "the turned output's rink mask is made; ";
        refused_for(
            written,
            turned_in_a_run +
                "the launch has no preview, and no launch of the one application has played that page under a "
                "manifest without one",
            "Program at a rotation with its board drawn, into an archive, in a managed run");
        {
          const PreviewEnvironmentKept kept;
          setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
          opened(
              shown, "Program at a rotation with its board drawn, under a preview beside an archive, in a managed run");
          Expect(asks_at_first_picture(), "which asks at its first picture, behind the turned output's mask");
        }
        unsetenv("HSTREAM_JOB_MANIFEST");
      }
      // Corners that the launch's overlay names: the turn retires the game's own, and the line's are of no
      // output the launch makes (ScoreboardLaunch.h, CornersTheLaunchNames, has what each graph would do
      // with them). Refused by name, into the sink that discards too.
      std::ofstream(games.parent_path() / "other-corners.yaml")
          << "rink: {scoreboard: {perspective_polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}\n";
      const std::string other = (games.parent_path() / "other-corners.yaml").string();
      std::vector<std::string> cornered = turned;
      cornered.insert(cornered.end(), {"--settings-overlay", other});
      refused_for(
          cornered,
          "drawing a scoreboard at corners of the output a turn leaves: the launch's options or overlay name them "
          "(rink.scoreboard.perspective_polygon); the turn retires the corners of saved's own file and leaves the "
          "line's, and nothing holds those to the stitched output the launch makes",
          "Program at a rotation with corners by its overlay");
      setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
      std::optional<int> finished;
      const std::string said = Says("a turn whose page cannot be served", [&] { finished = Start(turned); });
      Expect(
          finished && *finished == 78 &&
              said.find("a launch that would end at its first picture: the launch draws or reads a scoreboard, "
                        "saved has no corners for it") != std::string::npos,
          "a turn whose first picture's page the selector cannot serve is refused: " + said);
      unsetenv("HM_SCOREBOARD_BIND_HOST");
    }
    {
      // Four points by the launch's overlay over a game that names no saved output (a new game). The corners'
      // own sentence answers a game that has an output (a forced launch, a stale game, a turn); here the
      // question before the scoreboard's answers, in the launcher's words: the launcher's resolver holds
      // corners to the saved output's name, and this game has none. The same game without the overlay is
      // opened and asks.
      std::vector<std::string> cornered = program;
      cornered.insert(cornered.end(), {"--settings-overlay", (games.parent_path() / "other-corners.yaml").string()});
      WriteGame(game, "");
      refused_for(
          cornered,
          "a Program launch the AMD launcher refuses: Scoreboard requires a saved output-generation identity",
          "a new game with corners by the launch's overlay");
      opened(program, "the same new game without the overlay");
      Expect(asks_at_first_picture(), "a new game's board asks at its first picture");
      // A new alignment made in the launch's own graph over four real corners (ScoreboardLaunch.h has it): a
      // game under a saved owner whose settings name a stitched output and corners, launched with a rink
      // mask of the first frame. The start-up sees a solve, which retires the corners when it publishes;
      // the application's configurator hands the cropper of the line's own graph the corners of the
      // document it has loaded. Refused by name unless the configurator takes the saved output out of that
      // document first. `state` stands in the place of the saved calibration's status.
      const std::string complete = "    status: complete\n";
      // `layout`: a reading layout the game's own settings have in use, by its path.
      const auto over_corners = [&](const std::string& corners = "[[100, 50], [400, 50], [400, 150], [100, 150]]",
                                    const std::string& state = "    status: complete\n",
                                    const std::string& layout = {}) {
        std::string settings = std::string(kCompleteSettings) + "    rink_mask_status: complete\nrink:\n" +
            std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: " + corners +
            (layout.empty() ? std::string() : ", readings: {layout: " + layout + "}") + "}\n";
        settings.replace(settings.find(complete), complete.size(), state);
        WriteGame(game, settings);
        std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
        std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
            << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
               "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
               "max-canvas-dimension-applied=0\n";
      };
      // The sentence has two endings, each true of its launch (ScoreboardLaunch.h). Of the one form a launch
      // has shown (a calibration saved as complete under an owner, none of its six mapping files left, the
      // game's own reference and the maps' own width, no turn) it says that the cropper "is handed" the
      // corners; of every other, for some of which the configurator's code takes the saved output out first,
      // that it "may be handed" them and that no launch has played such an alignment.
      const auto handed = [](const std::string& why, bool shown = false) {
        return "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: saved's "
               "alignment would be made in the graph the launch asks for (" +
            why + "), and the cropper of that graph " +
            (shown ? "is handed, at the launch, the corners the launch's settings hold for the output it replaces: "
                     "it would ask nobody, and draw or read the scoreboard at them"
                   : "may be handed, at the launch, the corners the launch's settings hold for the output it "
                     "replaces, and would then ask nobody and draw or read the scoreboard at them: no launch has "
                     "played such an alignment over four real corners") +
            "; make the alignment with a rink mask of a selected time, which is made in passes, or from settings "
            "that hold no corners";
      };
      std::vector<std::string> first_frame_mask = program;
      first_frame_mask.insert(
          first_frame_mask.end(), {"--options=stitching.rink_mask_frame_time=auto", "--start-time=1"});
      over_corners();
      opened(first_frame_mask, "a game with its corners and all its files, a mask of the first frame");
      Expect(!asks_at_first_picture(), "a mask alone keeps the corners: nobody is asked");
      {
        // The same under the scoreboard layout's variable, which the desktop sets for every launch: a mask
        // alone is no new alignment, its output and its corners stay, and the launch goes on, the board drawn
        // or off. (The line's member of a new alignment in the launch's own graph is filled from a solve, not
        // from whatever is made in that graph: a mask alone made there is none.)
        const fs::path frames = games.parent_path() / "mask-alone-layout-frames";
        fs::create_directories(frames);
        setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
        opened(
            first_frame_mask, "a mask alone of the first frame over the game's corners, under the layout's variable");
        Expect(!asks_at_first_picture(), "which asks nobody");
        std::vector<std::string> hidden = first_frame_mask;
        hidden.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        opened(hidden, "the same with the board off, under the layout's variable");
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      }
      const auto remove_maps = [&] {
        for (const char* name :
             {"mapping_0000.tif",
              "mapping_0000_x.tif",
              "mapping_0000_y.tif",
              "mapping_0001.tif",
              "mapping_0001_x.tif",
              "mapping_0001_y.tif"})
          fs::remove(game / "_hockeymon" / name);
      };
      // SHOWN, AND REFUSED: none of the six mapping files left. The configurator cleans for no forcing word
      // and no pending owner, and its canvas check asks nothing of a game without a mapping file: a launch
      // asked nobody.
      remove_maps();
      refused_for(
          first_frame_mask,
          handed("a file of the alignment is missing", /*shown=*/true),
          "the same game without its six mapping files: a solve in the launch's own graph over its corners, in "
          "the ending of the form a launch has shown");
      {
        std::vector<std::string> hidden = first_frame_mask;
        hidden.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        opened(hidden, "the same launch with its board off");
        Expect(!asks_at_first_picture(), "which asks nobody");
      }
      // THE SAME FILES IN A FORM NO LAUNCH HAS PLAYED, each refused in the second ending. At another rotation
      // than the saved output's the configurator's rotation rule takes the output's name and the corners out
      // of its document, by the code: the fourth place where it retires the saved output first, which nothing
      // opens here. A calibration pending under its owner that also lacks every mapping file is cleaned first,
      // by the code, as one with its files is.
      {
        std::vector<std::string> turning = first_frame_mask;
        turning.push_back("--options=stitching.post_stitch_rotate_degrees=1.5");
        refused_for(
            turning,
            handed("a file of the alignment is missing"),
            "the same launch at another rotation than the saved output's: a new alignment that also turns");
      }
      over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", "    status: pending\n    stale_from: input\n");
      remove_maps();
      refused_for(
          first_frame_mask,
          handed("a file of the alignment is missing"),
          "a calibration pending under its owner, unmarked, with none of its six mapping files left");
      // OPENED, each by a launch that showed its page: where the configurator takes the saved output out
      // of its document first, the corners with it. One mapping file gone of six, for which its canvas
      // check asks for a new generation; a forced line, whose clean removes the calibration; a calibration
      // pending under its owner with its files not yet removed, which it cleans. And in passes (the
      // baseline's mask of a selected time) the graph that plays is configured behind the solve.
      over_corners();
      fs::remove(game / "_hockeymon" / "mapping_0000.tif");
      opened(first_frame_mask, "the same game with one mapping file gone of six, over its corners");
      Expect(asks_at_first_picture(), "which asks at its first picture: one mapping file gone");
      over_corners();
      {
        std::vector<std::string> forced = first_frame_mask;
        forced.push_back("--force-reconfigure");
        opened(forced, "the same game with all its files, forced, over its corners");
        Expect(asks_at_first_picture(), "which asks at its first picture: a forced line");
      }
      over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", "    status: pending\n    stale_from: input\n");
      opened(first_frame_mask, "the same game, its calibration pending under its owner with its files there");
      Expect(asks_at_first_picture(), "which asks at its first picture: a pending calibration the launch cleans");
      over_corners();
      remove_maps();
      {
        std::vector<std::string> passes = program;
        passes.push_back("--start-time=1");
        opened(passes, "the same game without its six mapping files, its mask of a selected time: passes");
        Expect(asks_at_first_picture(), "which asks at its first picture: the solve in passes");
      }
      // REFUSED BECAUSE NO LAUNCH HAS PLAYED THEM, with the start-up's own word for the solve: a line's
      // reference that is another time than the calibration's; a calibration pending with its files marked
      // as removed; a saved status that is neither pending nor complete.
      over_corners();
      {
        std::vector<std::string> referenced = first_frame_mask;
        referenced.push_back("--stitch-frame-time=00:00:05");
        refused_for(
            referenced,
            handed("the line's reference is another time than the calibration's (--stitch-frame-time)"),
            "a reference the game does not have, in the launch's own graph over its corners");
      }
      over_corners(
          "[[100, 50], [400, 50], [400, 150], [100, 150]]",
          "    status: pending\n    stale_from: input\n    artifacts_invalidated: true\n");
      refused_for(
          first_frame_mask,
          handed("the calibration is pending from the stage input"),
          "a calibration pending with its files marked as removed, in the launch's own graph over its corners");
      over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", "    status: failed\n");
      refused_for(
          first_frame_mask,
          handed("status failed"),
          "a saved status that is neither pending nor complete, in the launch's own graph over its corners");
      {
        // A FORCED LINE THAT NAMES THE OWNER OF A CALIBRATION PENDING WITH ITS FILES MARKED AS REMOVED: the one
        // forced line the configurator makes no clean of its own for, which is the form of the desktop's
        // Restart Stage. Over corners a hand wrote into such a game it is refused, as a form no launch has
        // played; over none, as the window leaves the game, it goes on and asks at its first picture. The same
        // line without the owner, or of a calibration that carries no mark, is cleaned for and asks (the rows
        // of a forced line, above).
        const std::string cleaned = "    status: pending\n    stale_from: input\n    artifacts_invalidated: true\n";
        std::vector<std::string> restart = first_frame_mask;
        restart.insert(
            restart.end(),
            {"--force-reconfigure", "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"});
        over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", cleaned);
        remove_maps();
        refused_for(
            restart,
            handed("--force-reconfigure"),
            "a forced line that names the owner of a pending calibration marked as cleaned, over corners a hand "
            "wrote");
        over_corners("~", cleaned);
        remove_maps();
        opened(restart, "the same forced line over no corners, as the window leaves the game");
        Expect(asks_at_first_picture(), "which asks at its first picture");
        std::vector<std::string> unowned = first_frame_mask;
        unowned.push_back("--force-reconfigure");
        over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", cleaned);
        remove_maps();
        opened(unowned, "the same game over its corners, forced by a line that names no owner: cleaned for");
        Expect(asks_at_first_picture(), "which asks at its first picture: the configurator's clean");
      }
      for (const char* none : {"~", "[[0, 0], [0, 0], [0, 0], [0, 0]]"}) {
        over_corners(none);
        remove_maps();
        opened(first_frame_mask, std::string("the same game with no real corners in its file: ") + none);
        Expect(asks_at_first_picture(), std::string("which asks at its first picture: ") + none);
      }
      // The same game WITHOUT THE SAVED OUTPUT'S NAME beside its corners, which a hand's edit or a layer
      // above the game can leave (the shared cleanups take the name and the corners out together). With the
      // board in use the launcher's resolver is asked of the launch as launched, with its corners, whatever
      // its calibration (ProgramLaunch.h, ProgramNotPlayedWhateverItsCalibration), and holds corners to a
      // saved output's name: the launch is refused in the launcher's words, ahead of the sentence above.
      {
        WriteGame(
            game,
            std::string(kCompleteSettings) + "    rink_mask_status: complete\nrink:\n" + std::string(kMaskFrameAlone) +
                "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n");
        std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
        std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
            << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
               "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
               "max-canvas-dimension-applied=0\n";
        remove_maps();
        refused_for(
            first_frame_mask,
            "a Program launch the AMD launcher refuses: Scoreboard requires a saved output-generation identity",
            "a game with its corners and no saved output's name, without its six mapping files, a mask of the "
            "first frame, its board in use");
      }
      // THE CROPPER'S LAYOUT PICTURE behind such an alignment, with the board off (ScoreboardLaunch.h). The
      // configurator hands the cropper the corners of its document whatever the board's use, and under the
      // scoreboard layout's variable, which the desktop sets for every launch, a pause would keep the picture
      // inside the old corners on the new output. Refused by name: in the graph the application makes again
      // and in the one it keeps, into the sink that discards and under Program's preview. Without the
      // variable the launch goes on (the row of a board that is off, above); and so it does under the
      // variable where the game holds no real corners, where the configurator takes the saved output out
      // first, and where the alignment is made in passes.
      {
        const fs::path frames = games.parent_path() / "new-alignment-layout-frames";
        fs::create_directories(frames);
        const std::string off = "--options=pipeline.hmplaycropper.show-scoreboard=0";
        const std::string pictured =
            "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the "
            "launch's own graph: saved's alignment would be made in the graph the launch asks for (a file of the "
            "alignment is missing), and the cropper of that graph is handed, at the launch, the corners the "
            "launch's settings hold for the output it replaces: a pause would keep the picture inside them, of the "
            "output the launch makes; make the alignment with a rink mask of a selected time, which is made in "
            "passes, or from settings that hold no corners";
        std::vector<std::string> again = first_frame_mask;
        again.push_back(off);
        std::vector<std::string> kept_graph = program;
        kept_graph.insert(kept_graph.end(), {"--options=stitching.rink_mask_frame_time=auto", off});
        const auto under_preview = [](std::vector<std::string> line) {
          for (std::string& word : line)
            if (word == "--enable-sinks=FAKE")
              word = "--enable-sinks=RENDER";
          return line;
        };
        setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
        over_corners();
        remove_maps();
        refused_for(again, pictured, "the board off under the layout's variable, in the graph made again");
        refused_for(kept_graph, pictured, "the board off under the layout's variable, in the graph that is kept");
        {
          const PreviewEnvironmentKept kept;
          setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
          refused_for(under_preview(again), pictured, "the same under Program's preview, in the graph made again");
          refused_for(
              under_preview(kept_graph), pictured, "the same under Program's preview, in the graph that is kept");
        }
        // Of a form no launch has played the sentence has its second ending: here a saved status that is
        // neither pending nor complete.
        over_corners("[[100, 50], [400, 50], [400, 150], [100, 150]]", "    status: failed\n");
        refused_for(
            again,
            "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the "
            "launch's own graph: saved's alignment would be made in the graph the launch asks for (status failed), "
            "and the cropper of that graph may be handed, at the launch, the corners the launch's settings hold "
            "for the output it replaces, and a pause would then keep the picture inside them, of the output the "
            "launch makes: no launch has played such an alignment over four real corners; make the alignment with "
            "a rink mask of a selected time, which is made in passes, or from settings that hold no corners",
            "the board off under the layout's variable, of a form no launch has played");
        // THE PANORAMA'S LINE is not asked the cropper's picture: it has no cropper, its layout picture is the
        // stitcher's own frame, and with no reading layout in use its stitcher is given no corners. The same
        // game without its six mapping files goes on there under the variable.
        over_corners();
        remove_maps();
        opened(playback, "the panorama's line of the game without its six mapping files, under the layout's variable");
        for (const char* none : {"~", "[[0, 0], [0, 0], [0, 0], [0, 0]]"}) {
          over_corners(none);
          remove_maps();
          opened(again, std::string("the board off under the variable, no real corners in the file: ") + none);
        }
        over_corners();
        fs::remove(game / "_hockeymon" / "mapping_0000.tif");
        opened(again, "the board off under the variable, one mapping file gone of six");
        over_corners();
        {
          std::vector<std::string> forced = again;
          forced.push_back("--force-reconfigure");
          opened(forced, "the board off under the variable, forced");
        }
        over_corners();
        remove_maps();
        {
          std::vector<std::string> passes = program;
          passes.insert(passes.end(), {"--start-time=1", off});
          opened(passes, "the board off under the variable, the alignment made in passes");
        }
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      }
      // THE STITCHER'S UNTONED CORNERS behind such an alignment (ScoreboardLaunch.h). Where a reading layout
      // is in use the configurator gives the stitcher of the launch's graph the corners the launch's
      // settings hold, to leave untoned for the reader: the corners of the output the launch replaces. On
      // Program's line such a launch reads its board and is refused in the sentence above. The panorama's
      // line has no cropper and is refused in a sentence of its own; with no layout in use its stitcher is
      // given nothing, at eight bits the cropper tones behind the reader, and where the configurator takes
      // the saved output out first there are no corners to give. By reading: no launch has shown the region.
      {
        const std::string real = "[[100, 50], [400, 50], [400, 150], [100, 150]]";
        const std::string layout = (games.parent_path() / "reader.json").string();
        // The sentence says what is so of its launch: "is given" of the form a launch has shown to keep the
        // document's corners and "may be given" of every other; and "where the stitch is of ten bits" of a
        // depth the start-up has not read before the claim, which is this fixture's under `auto` (its cameras
        // are files that hold nothing).
        const auto untoned = [](const std::string& why, bool shown, bool depth_read) {
          return "leaving the corners of the output a launch replaces untoned on the output it makes: saved's "
                 "alignment would be made in the graph the launch asks for (" +
              why + "), and the stitcher of that graph " + (shown ? "is given" : "may be given") + ", at the launch" +
              (depth_read ? "" : " and where the stitch is of ten bits") +
              ", the corners the launch's settings hold for the output it replaces, to leave untoned for the reader "
              "of its scoreboard" +
              (shown ? ": their region of the new output would stay untoned"
                     : ", and their region of the new output would then stay untoned: no launch has played such an "
                       "alignment over four real corners") +
              "; make the alignment with a rink mask of a selected time, which is made in passes, or from settings "
              "that hold no corners";
        };
        const std::string missing = "a file of the alignment is missing";
        over_corners(real, complete, layout);
        remove_maps();
        refused_for(
            playback,
            untoned(missing, /*shown=*/true, /*depth_read=*/false),
            "the panorama's line of a game without its six mapping files, a layout in use, over its corners, its "
            "depth not read");
        refused_for(
            with({"--options=pipeline.hmstitcher.properties.high-bit-depth=1"}),
            untoned(missing, /*shown=*/true, /*depth_read=*/true),
            "the same at ten bits by the line's word: the sentence names no condition");
        over_corners(real, "    status: failed\n", layout);
        refused_for(
            playback,
            untoned("status failed", /*shown=*/false, /*depth_read=*/false),
            "the panorama's line of a form no launch has played, a layout in use, over its corners");
        over_corners(real, complete, layout);
        remove_maps();
        refused_for(
            first_frame_mask,
            handed("a file of the alignment is missing", /*shown=*/true),
            "Program's line of the same game: the board that is read is refused first");
        opened(
            with({"--options=pipeline.hmstitcher.properties.high-bit-depth=0"}),
            "the panorama's line of the same game at eight bits by the line's word");
        over_corners(real, complete, layout);
        opened(
            with({"--force-reconfigure"}),
            "the panorama's line of the game with all its files, forced, a layout in use");
        over_corners(real, complete, layout);
        fs::remove(game / "_hockeymon" / "mapping_0000.tif");
        opened(playback, "the panorama's line with one mapping file gone of six, a layout in use");
        over_corners();
        remove_maps();
        opened(playback, "the panorama's line of the game without its six mapping files, no layout in use");
        for (const char* none : {"~", "[[0, 0], [0, 0], [0, 0], [0, 0]]"}) {
          over_corners(none, complete, layout);
          remove_maps();
          opened(playback, std::string("the panorama's line, a layout in use, no real corners in the file: ") + none);
        }
      }
      masked("");
    }
    turned.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
    opened(turned, "Program at a rotation with its board off");
    Expect(!asks_at_first_picture(), "a turn with the board off asks nobody");
    {
      std::vector<std::string> replayed = turned;
      replayed.push_back("--require-telemetry-replay");
      std::optional<int> finished;
      const std::string said = Says("a turn before a replay", [&] { finished = Start(replayed); });
      Expect(finished && *finished == 78, "a turn on a line that requires a replay is refused: " + said);
    }
    // The rink map, on the same game: the sink that discards has no output to draw it on, and its line goes
    // on with the map as without (unit 26); an archive's line goes on with the map too, which each archive's
    // output draws (unit 31b).
    std::vector<std::string> mapped = program;
    mapped.push_back("--options=output.rink-map.enable=true");
    opened(mapped, "Program into the sink that discards, with the rink map");
    const std::vector<std::string> archived{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE"};
    opened(archived, "Program into two archives of a game that has its mask");
    std::vector<std::string> mapped_archives = archived;
    mapped_archives.push_back("--options=output.rink-map.enable=true");
    opened(mapped_archives, "Program into two archives with the rink map on them");
    // What the launcher's resolver refuses of the map's settings is refused of every Program line, in the
    // launcher's words: the launcher ends such a launch whatever its sinks, with the map on and with it off.
    const std::string unmapped =
        "a Program launch the AMD launcher refuses: Invalid output.rink-map size, position or pool-frames (2..32)";
    for (const std::vector<std::string>* line : {&program, &archived}) {
      std::vector<std::string> huge = *line;
      huge.push_back("--options=output.rink-map.enable=true");
      huge.push_back("--options=output.rink-map.size=huge");
      refused_for(huge, unmapped, "a rink map's size that its resolver does not take: " + line->at(4));
      std::vector<std::string> pooled = *line;
      pooled.push_back("--options=output.rink-map.pool-frames=1");
      refused_for(
          pooled, unmapped, "a count of the map's pool frames that it does not take, the map off: " + line->at(4));
    }
    // The launcher's own bitrate named by the line (unit 31b): the launcher writes its Program archive and its
    // 4K copy at it, and so does the one application, by the number the launcher's own resolver gives; what
    // that resolver refuses of the line is refused in its words. The sink that discards has no bitrate, and
    // the launcher reads the key for neither the mobile copy nor the stitched archive: those lines go on.
    const std::string launchers_bitrate = "--options=runtime.amd.output.bitrate_kbps=20000";
    std::vector<std::string> keyed = archived;
    keyed.push_back(launchers_bitrate);
    opened(keyed, "Program into two archives at the launcher's own bitrate");
    Expect(
        hm::application::amd::LaunchersBitratesKept().program == 20000u &&
            hm::application::amd::LaunchersBitratesKept().copy == 20000u,
        "the start-up keeps the key's number for both archives' sinks");
    std::vector<std::string> not_hevc = keyed;
    not_hevc.push_back("--options=pipeline.sink2.codec=1");
    refused_for(
        not_hevc,
        "a Program launch the AMD launcher refuses: AMD archives require a nonnegative sink ID and hardware HEVC",
        "an archive's line that names the key and an archive the launcher does not write");
    keyed.push_back("--options=pipeline.sink2.bitrate=30000000");
    keyed.push_back("--options=pipeline.sink6.bitrate=30000000");
    opened(keyed, "the same line with each sink's own bitrate named beside the key");
    Expect(
        !hm::application::amd::LaunchersBitratesKept().program && !hm::application::amd::LaunchersBitratesKept().copy,
        "and nothing is kept where each sink's own bitrate outranks the key");
    // A camera framed by the rink map and a detector that passes frames by (unit 31b), on the same game: the
    // detector's line goes on; the framed line goes on for a game that has its map's file, and without one is
    // refused in the words the launcher ends such a launch with.
    opened(program_with("--options=pipeline.primary-gie.interval=1"), "Program with a detector that passes a frame by");
    const std::string framing = "--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1";
    refused_for(
        program_with(framing),
        "a Program launch the AMD launcher refuses: Rink-aware framing cannot start: Save a reviewed rink map "
        "before using rink-aware framing or the mini-map. Open Rink map and goals to review and save the map, or "
        "turn off rink-aware framing.",
        "Program framed by the rink map, of a game that has no map");
    std::ofstream(game / "_hockeymon" / "rink-map.yaml") << "a map\n";
    opened(program_with(framing), "Program framed by the rink map, of a game that has its map's file");
    std::vector<std::string> framed_archives = archived;
    framed_archives.push_back(framing);
    opened(framed_archives, "and into two archives");
    fs::remove(game / "_hockeymon" / "rink-map.yaml");
    std::vector<std::string> discarded = program;
    discarded.push_back(launchers_bitrate);
    opened(discarded, "Program into the sink that discards, with the launcher's bitrate named");
    opened(
        {"p",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE",
         launchers_bitrate},
        "the mobile copy and the stitched archive, with the launcher's bitrate named");
    // A container or a profile the line names for an archive's sink and the AMD outputs do not write: refused
    // by name; the ones they write go on.
    const auto named = [&](const std::string& option, const std::string& words, const std::string& why) {
      std::vector<std::string> line = archived;
      line.push_back(option);
      std::optional<int> finished;
      const std::string said = Says(why, [&] { finished = Start(line); });
      Expect(
          finished && *finished == 78 && said == Refusal("hm::application::StartUp", words.c_str()),
          why + " is refused by name: " + said);
    };
    named(
        "--options=pipeline.sink2.container=2",
        "an archive in a container other than MP4 (pipeline.sink2.container)",
        "the Program archive in Matroska");
    named(
        "--options=pipeline.sink6.profile=0",
        "an archive's profile that the AMD outputs do not write (pipeline.sink6.profile)",
        "the 4K copy as HEVC Main");
    std::vector<std::string> written = archived;
    written.push_back("--options=pipeline.sink2.container=1");
    written.push_back("--options=pipeline.sink6.profile=1");
    written.push_back("--options=pipeline.sink7.profile=0");
    opened(written, "MP4 and Main 10 named for the line's archives, and a profile for a sink that is not the line's");
    // The job's telemetry choice (unit 26), as a managed run's line names it beside the shipped switch: open
    // on Program's line, into the sink that discards and into archives; the saved job's arguments are not.
    std::vector<std::string> managed = archived;
    managed.push_back("--options=telemetry.enabled=0");
    managed.push_back("--options=hstream_ui.job.capture_telemetry=0");
    opened(managed, "an archive's line with the two telemetry switches of a managed run");
    opened(
        program_with("--options=hstream_ui.job.capture_telemetry=true"),
        "Program that names the job's telemetry choice");
    managed.push_back("--options=hstream_ui.job.arguments=x");
    refused_for(managed, naming("hstream_ui.job.arguments"), "an archive's line that names the saved job's arguments");
    // Unit 25's two rules hold for an archive's line as for Program's other one: what its options name, and a
    // rotation the game's settings hold as authorized. They are asked after the archives' own refusals.
    std::vector<std::string> counted = archived;
    counted.push_back("--options=stitching.calibration_frame_count=3");
    opened(counted, "an archive's line that names a frame count");
    std::vector<std::string> projected = archived;
    projected.push_back("--options=stitching.projection=cylindrical");
    refused_for(projected, naming("stitching.projection"), "an archive's line that names a projection");
    projected.push_back("--options=output.rink-map.enable=true");
    refused_for(
        projected,
        naming("stitching.projection"),
        "an archive's line with the rink map and a projection is refused for the projection");
    // A calibration in the launch's own graph with an archive on it (unit 30b): a mask of the first frame is
    // made in the graph the line asks for, which the application keeps from the recording's beginning (the
    // archives are that graph's: the alignment stands, unit 30m) and makes again from after it (the archives
    // are the second graph's); the passes of a mask of a selected time discard, and the archives are then a
    // saved game's playback.
    {
      std::vector<std::string> first = archived;
      first.push_back(first_frame);
      opened(first, "an archive's line with a mask of the first frame, from the beginning: the graph is kept");
      first.push_back("--start-time=1");
      opened(first, "an archive's line with a mask of the first frame, from a second in: the graph is made again");
      std::vector<std::string> timed = archived;
      timed.push_back("--options=stitching.rink_mask_frame_time=-2");
      opened(timed, "an archive's line with a mask of another time: made in passes");
      std::vector<std::string> again = archived;
      again.push_back("--force-reconfigure");
      // A new alignment retires the corners the game has saved, the four at nought among them, and Program
      // then asks for them under its archives: the page behind a calibration is played into archives alone
      // as into the sink that discards and under a preview.
      opened(again, "a forced launch into archives, of a game whose board is switched off by its corners");
      // The same launch with corners by its overlay: a new alignment retires the game's own, the configurator
      // would hand the cropper the overlay's in the graph that plays, and the board would be drawn at corners
      // of the output the launch left. Refused in the corners' sentence, ahead of the page's.
      {
        std::ofstream(games.parent_path() / "forced-corners.yaml")
            << "rink: {scoreboard: {perspective_polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}\n";
        std::vector<std::string> cornered = again;
        cornered.insert(cornered.end(), {"--settings-overlay", (games.parent_path() / "forced-corners.yaml").string()});
        refused_for(
            cornered,
            "drawing a scoreboard at corners of the output a new alignment leaves: the launch's options or overlay "
            "name them (rink.scoreboard.perspective_polygon); the new alignment retires the corners of saved's own "
            "file and leaves the line's, and nothing holds those to the stitched output the launch makes",
            "a forced launch into archives with corners by its overlay");
      }
      again.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      opened(again, "the same with the board switched off by the launch: calibrated in passes");
    }
    masked("  stitched_output_pending_authorization_id: one\n");
    refused_for(
        archived,
        unread("Pending stitched-output generation must be a nonempty scalar"),
        "an archive's line of a game with an authorization and no output for it");
    masked("");
    opened(archived, "and the same line of the game without it");
    // A scoreboard in use on an archive's line (unit 26) and on every other (unit 30d): saved corners at
    // which the board is drawn are played into archives, into the sink that discards and beside a preview;
    // the board's own camera is refused on an archive's line too.
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrameAlone) +
            "  stitched_output_generation: an-output\n"
            "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    opened(archived, "an archive's line of a game whose scoreboard is drawn at saved corners");
    opened(program, "and Program into the sink that discards, of the same game");
    opened(
        {"p",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,RENDER"},
        "and the archives' line with a preview beside the archives");
    masked("");
    std::vector<std::string> filmed = archived;
    filmed.push_back("--options=rink.scoreboard.camera.enabled=true");
    refused_for(filmed, no_crop, "an archive's line with the scoreboard camera's switch alone");
    WriteGame(game, kCompleteSettings);
  }
  // Program into its archives (unit 26): the Program archive, the 4K copy, the mobile copy and the stitched
  // archive, any of them and no other sink, are Program's line as well. The game here has no rink mask and
  // no scoreboard's corners, and the launch draws the board, so each goes on to the selector's page behind
  // the mask's calibration, under its archives: the line was read as Program's, and the record says that it
  // asks at its first picture.
  const auto program_of = [&](const std::string& sinks, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] {
      finished = Start({"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks});
    });
    Expect(!finished, why + ": the launch goes on");
    Expect(
        hm::application::amd::StartUpKept().asks_at_first_picture,
        why + " is Program's line: it asks at its first picture");
  };
  program_of("ENCODE_FILE", "Program into its archive");
  program_of("ENCODE_PROGRAM_4K_FILE", "Program into the 4K copy");
  program_of("ENCODE_PROGRAM_MOBILE_FILE", "Program into the mobile copy");
  program_of("ENCODE_PROGRAM_MOBILE_FILE,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE", "Program into its three archives");
  program_of("ENCODE_STITCHED_FILE", "Program with the stitched archive alone");
  program_of("ENCODE_FILE,ENCODE_STITCHED_FILE", "Program into its archive and the stitched one");
  program_of(
      "ENCODE_STITCHED_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE",
      "Program into the four archives");
  not_taken(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE,FAKE"},
      "the sink that discards beside archives (--enable-sinks=ENCODE_FILE,FAKE)",
      leave_fake_out,
      "an archive beside the sink that discards");
  // With a render sink among them the sinks are Program's line too (unit 28): the render sink alone, with
  // the sink that discards, or with archives. Under a preview the page behind the mask's calibration is
  // played: each goes on, and the record keeps that it asks at its first picture, as Program's line does.
  {
    const PreviewEnvironmentKept kept;
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
    for (const char* sinks :
         {"RENDER",
          "RENDER,FAKE",
          "ENCODE_FILE,RENDER",
          "RENDER,ENCODE_STITCHED_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE"}) {
      opened(
          {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", std::string("--enable-sinks=") + sinks},
          std::string("Program without a rink mask and without corners, under a preview: ") + sinks);
      Expect(asks_at_first_picture(), std::string("which is Program's line and asks at its first picture: ") + sinks);
    }
  }
  not_taken(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE,RENDER,FAKE"},
      "the sink that discards beside a preview and archives (--enable-sinks=ENCODE_FILE,FAKE,RENDER)",
      leave_fake_out,
      "an archive beside a preview and the sink that discards");
  not_taken(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_STITCHED_FILE,FAKE"},
      "the sink that discards beside archives (--enable-sinks=ENCODE_STITCHED_FILE,FAKE)",
      leave_fake_out,
      "the stitched archive beside the sink that discards");
  refused(
      {"p",
       "-g",
       "saved",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks=ENCODE_STITCHED_FILE",
       "--stitching-calibration-only"},
      "the stitched archive of a stitched playback");
  refused({"p", "-g", "saved", "--enable-sinks=ENCODE_FILE"}, "an archive's line without its sources");
  // The same game, and a line that is no playback the application plays: refused as a launch.
  refused(
      {"p", "-g", "saved", "--enable-sinks=RENDER", "--stitching-calibration-only"}, "a playback into a window's sink");
  refused({"p", "-g", "saved", "--enable-sinks=FAKE,RENDER", "--stitching-calibration-only"}, "two sinks");
  // The stitched playback under a window (unit 29b). Its line with the render sink, alone or beside the sink
  // that discards, with whatever a preview's line may hold, is opened, and is given what a launch with a
  // preview is given before GStreamer starts. What such a line may not hold is refused by its name, each
  // from the line's own words, before the launcher's reading of the line is looked at; a form that is no
  // line is refused as a launch, as it was. Until this unit each of these lines was refused, by one name
  // (a stitched playback into a preview) or as a launch.
  {
    const auto stitched_into = [](const std::string& sinks, std::vector<std::string> more = {}) {
      std::vector<std::string> line{
          "p",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          "--enable-sinks=" + sinks,
          "--stitching-calibration-only"};
      line.insert(line.end(), more.begin(), more.end());
      return line;
    };
    const char* const variables[] = {"GST_GL_PLATFORM", "GST_GL_WINDOW", "GST_GL_API"};
    const auto unprepared = [&] {
      for (const char* variable : variables)
        unsetenv(variable);
      unsetenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
    };
    // GStreamer's three variables for GL, as they stand: a dash for one that is not set.
    const auto prepared = [&] {
      std::string text;
      for (const char* variable : variables)
        text += std::string(text.empty() ? "" : " ") + (std::getenv(variable) ? std::getenv(variable) : "-");
      return text;
    };
    const auto draws = [&](const std::vector<std::string>& line, const std::string& gl, const std::string& why) {
      opened(line, why);
      Expect(prepared() == gl, why + ": what GStreamer's GL is given: " + prepared());
      Expect(hm::gpu_preview::renderer_available(), why + ": the launch has a renderer");
    };
    const std::string windows = "--ui-preview-windows=stitched:41943048,source0:41943049";
    for (const auto& [sinks, more, gl, why] :
         std::vector<std::tuple<std::string, std::vector<std::string>, std::string, std::string>>{
             {"RENDER", {}, "egl - -", "a stitched playback into a window of its own"},
             {"RENDER,FAKE", {}, "egl - -", "a stitched playback into a window and the sink that discards"},
             {"FAKE,RENDER", {}, "egl - -", "the two the other way round"},
             {"RENDER", {"--render-realtime"}, "egl - -", "a stitched playback at the source's pace"},
             {"RENDER", {"--render-window-id=41943046"}, "egl x11 -", "a stitched playback into a window it names"},
             {"RENDER", {windows, "--ui-preview-active=stitched"}, "egl x11 -", "under the desktop's channels"},
             {"RENDER", {windows, "--ui-preview-active=source0"}, "egl x11 -", "with a camera shown first"},
             // The windows named twice: the last list is the launch's, as both option tables keep the last.
             {"RENDER",
              {"--ui-preview-windows=program:41943047,stitched:41943048", windows, "--ui-preview-active=stitched"},
              "egl x11 -",
              "the desktop's windows named twice, the first with Program's and the last without"},
             {"RENDER,FAKE",
              {"--ui-preview-windows",
               "stitched:7,source0:8,source1:9",
               "--ui-preview-active",
               "none",
               "--render-realtime",
               "--start-time=1",
               "-t=0.251"},
              "egl x11 -",
              "each as a word of its own, no channel shown, at the source's pace, with a start and a limit"}}) {
      unprepared();
      draws(stitched_into(sinks, more), gl, why);
      // The reading of this line keeps what the AMD launcher gives its stitcher for model preparation, as
      // Program's does (LauncherStitcher.h, unit 25b): the structural file's two output buffers, where the
      // memory profile of a card of at most 8 GiB would give one.
      const auto stitcher = hm::application::amd::KeptLauncherStitcher();
      Expect(
          stitcher && stitcher->output_buffers == 2,
          why + ": the reading keeps the launcher's two output buffers for the stitcher: " +
              (stitcher ? std::to_string(stitcher->output_buffers) : std::string("nothing kept")));
    }
    // A launch that draws into no window: none is made, on the display the preview's side opens.
    unprepared();
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
    draws(
        stitched_into("RENDER", {windows, "--ui-preview-active=stitched"}),
        "egl surfaceless gles2",
        "a stitched playback into no window");
    // The stitched playback into the sink that discards alone, asked of the same process next, has no
    // preview and is given nothing of one.
    unprepared();
    opened(playback, "the stitched playback into the sink that discards, after it");
    Expect(
        !hm::gpu_preview::renderer_available() && prepared() == "- - -",
        "a stitched playback without a window is given nothing of a preview's: " + prepared());
    // What the launcher refuses of the environment is refused in its words, in this line's name.
    const std::string refuses = "a stitched playback the AMD launcher refuses: ";
    setenv("GST_GL_PLATFORM", "glx", 1);
    refused_for(
        stitched_into("RENDER"),
        refuses + "AMD Program preview requires GST_GL_PLATFORM=egl",
        "a stitched playback under a GL platform that is not EGL");
    unprepared();
    setenv("GST_GL_WINDOW", "wayland", 1);
    refused_for(
        stitched_into("RENDER", {windows, "--ui-preview-active=stitched"}),
        refuses + "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11",
        "the desktop's windows of a stitched playback in another window system");
    unprepared();
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "2", 1);
    refused_for(
        stitched_into("RENDER,FAKE"),
        refuses + "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
        "a stitched playback whose environment says neither");
    unprepared();
    Expect(!hm::gpu_preview::renderer_available(), "a launch that is refused has no renderer");
    // A setting of the calibration is refused as on the line without a window: one the calibration's table
    // does not open (unit 30a). One it opens goes on.
    refused_for(
        stitched_into("RENDER", {"--options=stitching.projection=cylindrical"}),
        naming("stitching.projection"),
        "a stitched playback under a window that names a setting of the calibration");
    draws(
        stitched_into("RENDER", {"--options=stitching.calibration_frame_count=3"}),
        "egl - -",
        "a stitched playback under a window that names a frame count");
    unprepared();
    // A calibration under the stitched monitor (unit 30b). Each of the four options of a line that
    // calibrates stands on the line with the render sink, alone or with the sink that discards beside it.
    // Where the start-up sees no calibration on the line it goes on with its monitor: the mask of a game
    // that has it, a reference that is the game's own, the saved calibration's owner. A forced solve is made
    // in the launch's own graph: at the source's pace or from after the recording's beginning the
    // application makes that graph again; not paced and from the beginning it keeps the graph with the
    // monitor on it (unit 30m). The line goes on each way.
    for (const char* option :
         {"--stitching-calibration-with-ice-mask",
          "--stitch-frame-time=00:00:00",
          "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"}) {
      for (const char* sinks : {"RENDER", "RENDER,FAKE"}) {
        draws(
            stitched_into(sinks, {option}),
            "egl - -",
            std::string("a stitched playback under a window with ") + option + ": " + sinks);
        unprepared();
      }
    }
    for (const char* sinks : {"RENDER", "RENDER,FAKE"}) {
      draws(
          stitched_into(sinks, {"--force-reconfigure"}),
          "egl - -",
          std::string("a forced stitched playback under a window, from the beginning: ") + sinks);
      unprepared();
      draws(
          stitched_into(sinks, {"--force-reconfigure", "--render-realtime"}),
          "egl - -",
          std::string("a forced stitched playback under a window, at the source's pace: ") + sinks);
      unprepared();
      draws(
          stitched_into(sinks, {"--force-reconfigure", "--start-time=1"}),
          "egl - -",
          std::string("a forced stitched playback under a window, from a second in: ") + sinks);
      unprepared();
    }
    draws(
        stitched_into("RENDER", {"--stitch-frame-time=00:00:00", "--force-reconfigure"}),
        "egl - -",
        "a stitched playback under a window with two of them, from the beginning");
    unprepared();
    draws(
        stitched_into("RENDER", {"--stitch-frame-time=00:00:00", "--force-reconfigure", "--render-realtime"}),
        "egl - -",
        "a stitched playback under a window with two of them, at the source's pace");
    unprepared();
    draws(
        stitched_into("RENDER", {"--force-reconfigure", windows, "--ui-preview-active=stitched", "--render-realtime"}),
        "egl x11 -",
        "a forced stitched playback under the desktop's channels, at the source's pace");
    unprepared();
    // The panorama's own window, scaled (unit 31h), on a forced line. From the beginning and not paced the
    // application keeps the graph that calibrates, and no launch has shown the scaled window on such a graph:
    // refused by name (unit 30m), with the desktop's `--show` beside it or without, and beside the sink that
    // discards. At the source's pace or from after the beginning the application makes the graph again, and
    // the line goes on as unit 31h left it.
    {
      const std::string scaled_on_a_kept_graph =
          "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the "
          "application keeps: saved would be calibrated in the launch's own graph, with the scaled window on it";
      refused_for(
          stitched_into("RENDER", {"--force-reconfigure", "--show-scaled=0.5"}),
          scaled_on_a_kept_graph,
          "a forced stitched playback under a scaled window, from the beginning");
      refused_for(
          stitched_into("RENDER", {"--force-reconfigure", "--show", "--show-scaled", "0.5"}),
          scaled_on_a_kept_graph,
          "the same as the desktop writes the window");
      refused_for(
          stitched_into("RENDER,FAKE", {"--force-reconfigure", "--show-scaled=2"}),
          scaled_on_a_kept_graph,
          "the same beside the sink that discards");
      Expect(!hm::gpu_preview::renderer_available(), "a scaled window that is refused has no renderer");
      draws(
          stitched_into("RENDER", {"--force-reconfigure", "--show-scaled=0.5", "--render-realtime"}),
          "egl - -",
          "a forced stitched playback under a scaled window, at the source's pace");
      unprepared();
      draws(
          stitched_into("RENDER", {"--force-reconfigure", "--show-scaled=0.5", "--start-time=1"}),
          "egl - -",
          "a forced stitched playback under a scaled window, from a second in");
      unprepared();
    }
    // The reference and the owner are each a line into the sink that discards alone, as the mask's flag and
    // the forced line are in the rows of a line that calibrates.
    for (const char* option :
         {"--stitch-frame-time=00:00:00", "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"})
      opened(stitched_into("FAKE", {option}), std::string("a stitched playback without a window with ") + option);
    {
      // A completion a desktop asks for, and a calibration that is pending under its owner: each is made in
      // the launch's own graph, under the monitor. Each goes on at the source's pace and, not paced, from the
      // recording's beginning, where the application keeps the graph (unit 30m).
      setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
      draws(
          stitched_into("RENDER"),
          "egl - -",
          "a stitched playback under a window with a completion asked, from the beginning");
      unprepared();
      draws(
          stitched_into("RENDER", {"--render-realtime"}),
          "egl - -",
          "a stitched playback under a window with a completion asked, at the source's pace");
      unprepared();
      // The scaled window with a completion asked: refused on the graph the application keeps, and the line
      // goes on where it makes the graph again.
      refused_for(
          stitched_into("RENDER", {"--show-scaled=0.5"}),
          "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the "
          "application keeps: saved would be calibrated in the launch's own graph, with the scaled window on it",
          "a scaled window with a completion asked, from the beginning");
      draws(
          stitched_into("RENDER", {"--show-scaled=0.5", "--render-realtime"}),
          "egl - -",
          "a scaled window with a completion asked, at the source's pace");
      unprepared();
      // The same line with the settings the main window writes on it in Stitching Calibration mode (unit 30i).
      // The window's table opens them. At the baseline's settings the window names the recording's beginning
      // and no pace, so the application keeps the graph with the monitor on it, and the line goes on (unit
      // 30m; the calibration's case `kept_monitor` plays a completion under the monitor, without the window's
      // settings). The window also gives every launch the scoreboard layout's variable: with it the line goes
      // on from the beginning too, since that unit's second part, which plays the window's own launch of this
      // line paused while it calibrates and again while it plays (the window's case `kept_stitched`), and a
      // paused kept graph that keeps a picture (the calibration's `kept_layout_picture`). From a later start
      // the graph is made again and the line goes on, with the variable too.
      {
        const auto by_the_window = [&](const char* start) {
          return stitched_into(
              "RENDER",
              {"--output-label=",
               start,
               "--options=playback.realtime=false",
               "--options=stitching.sync_method=audio",
               "--options=pipeline.hmstitcher.properties.high-bit-depth=auto",
               "--options=stitching.canvas_renderer=native",
               "--options=video_out.tone.exposure=0",
               "--options=pipeline.hmaudio.enable=1"});
        };
        draws(
            by_the_window("--start-time=00:00:00"),
            "egl - -",
            "the window's stitched line under a window with a completion asked, from the beginning");
        unprepared();
        draws(
            by_the_window("--start-time=00:01:00"),
            "egl - -",
            "the window's stitched line under a window with a completion asked, from a minute in");
        unprepared();
        {
          const fs::path frames = games.parent_path() / "kept-monitor-layout-frames";
          fs::create_directories(frames);
          setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
          draws(
              by_the_window("--start-time=00:00:00"),
              "egl - -",
              "the window's stitched line with a completion asked, from the beginning, under the layout's variable");
          unprepared();
          draws(
              by_the_window("--start-time=00:01:00"),
              "egl - -",
              "the window's stitched line with a completion asked, from a minute in, under the layout's variable");
          unprepared();
          unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
        }
        // The panorama's own window, scaled, as the main window writes it where it embeds none (`--show
        // --show-scaled=R`; unit 31h opens the word on the panorama's line with the render sink). On a line
        // that calibrates: from the beginning the application keeps the graph, and the scaled window on a kept
        // graph is refused by its own name (unit 30m: no launch has shown it there); from a later start the
        // graph is made again and the line goes on.
        const auto scaled = [&](const char* start) {
          std::vector<std::string> line = by_the_window(start);
          line.push_back("--show");
          line.push_back("--show-scaled=0.3012048193");
          return line;
        };
        refused_for(
            scaled("--start-time=00:00:00"),
            "the panorama's own window, scaled (--show-scaled), on a launch that calibrates in a graph the "
            "application keeps: saved would be calibrated in the launch's own graph, with the scaled window on it",
            "the window's stitched line under the panorama's scaled window with a completion asked, from the "
            "beginning");
        draws(
            scaled("--start-time=00:01:00"),
            "egl - -",
            "the window's stitched line under the panorama's scaled window with a completion asked, from a minute "
            "in");
        unprepared();
      }
      unsetenv("HSTREAM_CALIBRATION_PENDING");
      std::string pending = kCompleteSettings;
      pending.replace(pending.find("status: complete"), std::strlen("status: complete"), "status: pending");
      WriteGame(game, pending);
      draws(
          stitched_into("RENDER,FAKE"),
          "egl - -",
          "a stitched playback under a window of a game whose calibration is pending, from the beginning");
      unprepared();
      draws(
          stitched_into("RENDER,FAKE", {"--render-realtime"}),
          "egl - -",
          "a stitched playback under a window of a game whose calibration is pending, at the source's pace");
      unprepared();
      WriteGame(game, kCompleteSettings);
    }
    // The render sink's own section, by the rule of Program's preview.
    refused_for(
        stitched_into("RENDER", {"--options=pipeline.sink1.sync=0"}),
        "a render sink's clock by its own section (pipeline.sink1.sync)",
        "a stitched playback whose line names the render sink's clock");
    // A line without the render sink shows no monitor and is not read for that section, as Program's is not.
    unprepared();
    opened(
        stitched_into("FAKE", {"--options=pipeline.sink1.sync=0"}),
        "a stitched playback into the sink that discards, with the render sink's clock named");
    unprepared();
    // An archive beside the window, by the first archive the line names.
    for (const auto& [sinks, archive] : std::vector<std::pair<std::string, std::string>>{
             {"RENDER,ENCODE_FILE", "ENCODE_FILE"},
             {"ENCODE_STITCHED_FILE,RENDER", "ENCODE_STITCHED_FILE"},
             {"RENDER,FAKE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_PROGRAM_4K_FILE"}})
      refused_for(
          stitched_into(sinks),
          "a stitched playback into a window with an archive beside it (" + archive +
              " with the render sink and --stitching-calibration-only)",
          "a stitched playback into a window and an archive: " + sinks);
    // A window for Program: alone, which the launcher's parser turns down, and beside Stitched's, which the
    // launcher plays with no such channel.
    const std::string programs =
        "a window for Program on a stitched playback (--ui-preview-windows names program with "
        "--stitching-calibration-only)";
    for (const auto& more : std::vector<std::vector<std::string>>{
             {"--ui-preview-windows=program:41943047", "--ui-preview-active=program"},
             {"--ui-preview-windows=stitched:41943048,program:41943047", "--ui-preview-active=stitched"},
             {"--ui-preview-windows", "program:7,stitched:8,source0:9", "--ui-preview-active", "program"},
             {"--ui-preview-windows=program:7"}})
      refused_for(stitched_into("RENDER", more), programs, "a window for Program on a stitched playback: " + more[0]);
    // The windows named twice, the last with Program's: the last list is the launch's (the other way round
    // the line is opened, above).
    refused_for(
        stitched_into(
            "RENDER",
            {"--ui-preview-windows=stitched:41943048",
             "--ui-preview-windows=program:41943047,stitched:41943048",
             "--ui-preview-active=stitched"}),
        programs,
        "the desktop's windows named twice, the last with Program's");
    // A name that only begins as Program's is no window for Program: such a line is the parser's to refuse.
    refused(
        stitched_into("RENDER", {"--ui-preview-windows=programs:7,stitched:8", "--ui-preview-active=stitched"}),
        "a channel whose name only begins as Program's");
    // A managed run, with the sink that discards beside the window or without. The line without a window
    // is refused as a launch, as it was, and so is a line under a manifest's name that is empty.
    {
      const fs::path manifest = games.parent_path() / "stitched-run.yaml";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      for (const char* sinks : {"RENDER", "RENDER,FAKE"})
        refused_for(
            stitched_into(sinks),
            "a stitched playback into a window in a managed run (HSTREAM_JOB_MANIFEST with the render sink)",
            std::string("a managed run of a stitched playback under a window: ") + sinks);
      refused(playback, "a managed run of a stitched playback into the sink that discards");
      fs::remove(manifest);
      setenv("HSTREAM_JOB_MANIFEST", "", 1);
      refused(stitched_into("RENDER"), "a stitched playback under a manifest's name that is empty");
      unsetenv("HSTREAM_JOB_MANIFEST");
    }
    // The stitching benchmark plays into the sink that discards alone: with the render sink it is refused
    // by name, with a limit or without, and so no monitor is asked for on its stage.
    for (const auto& more : std::vector<std::vector<std::string>>{{}, {"-t=5"}, {"--render-realtime", "-t", "5"}}) {
      std::vector<std::string> line{
          "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--benchmark-stitching-only"};
      line.insert(line.end(), more.begin(), more.end());
      refused_for(
          line,
          "the stitching benchmark into a window (--benchmark-stitching-only with the render sink)",
          "the stitching benchmark with the render sink");
    }
    // What is no line, as it was: a window the launch asks to be shown, the desktop's windows without
    // Stitched's, a channel shown first that has no window, and windows without the channel shown first.
    unprepared();
    draws(stitched_into("RENDER", {"--show"}), "egl - -", "a stitched playback under a window that says --show");
    unprepared();
    refused(
        stitched_into("RENDER", {"--ui-preview-windows=source0:41943049", "--ui-preview-active=source0"}),
        "a stitched playback under channels without Stitched's window");
    refused(
        stitched_into("RENDER", {"--ui-preview-windows=stitched:41943048", "--ui-preview-active=source1"}),
        "a stitched playback whose first channel has no window");
    refused(
        stitched_into("RENDER", {"--ui-preview-windows=stitched:41943048"}),
        "a stitched playback under channels without the one shown first");
    refused(
        stitched_into("RENDER", {windows, "--ui-preview-active=stitched", "--render-window-id=5"}),
        "the desktop's channels beside the launch's own window");
  }
  refused({"p", "-g", "saved", "--enable-sinks=ENCODE_FILE", "--stitching-calibration-only"}, "an archive");
  // What the launcher's parser takes for granted where a line leaves it out. Four of them make a line the
  // start-up refuses: the game and the sinks, without which the launcher's parser refuses too; the stage's
  // flag, without which the line is Program (above); and the sources. A line without its sources is the
  // saved cameras to the launcher, and to the application's table it is no source at all: the table enables
  // a source where the option names its type, and the structural file's sources are off.
  refused({"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--stitching-calibration-only"}, "no sink");
  refused({"p", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "no game");
  refused({"p", "-g", "saved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "no sources");
  refused(
      {"p", "--game-id=saved", "--enable-sinks", "FAKE", "--stitching-calibration-only", "--start-time=1", "-t=0.251"},
      "no sources, with a start and a limit");
  // What a line may leave out and still be opened: its start, its limit, its clip's end, and the options
  // that give settings (the options' list, the overlay, a label). The launcher's parser puts nothing of
  // its own in the place of any of them: it reads such a line with no start, no limit, no clip's end, no
  // setting and no overlay. A label is a setting to it, and so is the rotation a playback line may not
  // name: a line without them has none. What a program then plays by is the configuration's, which both
  // read: the start is its `playback.start_seconds` (the hardware harness plays a line whose start is
  // given by that key alone with both programs), and a limit and a clip's end are none for either. The
  // application's limit is the start-up's seam's, which its own option alone writes: the start-up gives a
  // line that names none no limit of its own. (That both then play to the recording's end is the hardware
  // harness's case.)
  {
    const auto read = hm::program::ParseAmdPipelineOptions(
        {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"},
        false);
    Expect(
        read.ok() && !read->limit && !read->clip_end && !read->start,
        "the launcher reads a line without a start, a limit and a clip's end as none of the three");
    Expect(
        read.ok() && !read->limit_nearest && !read->clip_end_nearest && !read->start_nearest,
        "nor as one of the three read to the nearest nanosecond");
    Expect(
        read.ok() && read->options.empty() && read->settings_overlay.empty(),
        "the launcher reads a line without a setting, a label and an overlay as none of them");
    opened(playback, "a line without a limit");
    Expect(hm::application::TimeLimitNanoseconds() == 0, "the start-up hands the application no limit of its own");
  }
  // The structural file: the launcher's is the configuration's directory's, which HM_CONFIG_ROOT can name;
  // the application's is its runtime root's. As this test is built they are one file, and every line
  // opened here says so. A directory the variable names is asked as a whole (unit 31h; TheLinesRemainingForms
  // has the layouts): one whose files are copies is another root, by the first of its files.
  {
    const auto bundled = hm::baseline_config::resolve_root();
    Expect(bundled.ok(), "the configuration's directory is found");
    const fs::path other = games.parent_path() / "other-configs";
    fs::create_directories(other);
    if (bundled.ok()) {
      for (const char* name : {"baseline.yaml", "ds_hockey_app_config.yaml"})
        fs::copy_file(*bundled / name, other / name, fs::copy_options::overwrite_existing);
      const fs::path own =
          hm::pipeline_internal::select_runtime_paths(
              hm::pipeline_internal::running_executable_path(nullptr).value_or(fs::path()), fs::current_path())
              .root /
          "configs";
      const std::string name_this_root =
          "start the desktop or the launch with HM_CONFIG_ROOT=" + own.string() + ", this program's own directory";
      setenv("HM_CONFIG_ROOT", other.c_str(), 1);
      not_taken(
          playback,
          "a configuration root whose baseline.yaml is another file than this program's own (HM_CONFIG_ROOT)",
          name_this_root,
          "a configuration directory whose files are other files than the application's");
      // The application's own directory, named.
      setenv("HM_CONFIG_ROOT", own.c_str(), 1);
      opened(playback, "the variable naming the directory both readers have");
      // A directory that holds no configuration.
      const fs::path empty = games.parent_path() / "no-configs";
      fs::create_directories(empty);
      setenv("HM_CONFIG_ROOT", empty.c_str(), 1);
      Expect(!hm::baseline_config::resolve_root().ok(), "a directory without the baseline is no configuration");
      not_taken(
          playback,
          "a configuration root without baseline.yaml (HM_CONFIG_ROOT)",
          name_this_root,
          "a configuration directory that holds no configuration");
      unsetenv("HM_CONFIG_ROOT");
    }
  }
  // The detection benchmark (unit 31c): the benchmark's flag on a playback's line, with a time limit, into
  // the sink that discards and without the stage's flag, which the application sets for a benchmark itself.
  // The line is read as the stitched playback's is, and what the AMD launcher's own benchmark would end the
  // launch for is refused before the claim in the launcher's words.
  {
    const std::vector<std::string> benchmark{
        "p",
        "--benchmark-detection",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        "--time-limit=86400"};
    const auto measured = [&](std::vector<std::string> more) {
      std::vector<std::string> line = benchmark;
      line.insert(line.end(), more.begin(), more.end());
      return line;
    };
    const std::string launchers = "a benchmark the AMD launcher refuses: ";
    const std::string unrotated =
        launchers + "A benchmark measures the unrotated stitch: its settings rotate the stitched output "
                    "(stitching.post_stitch_rotate_degrees)";
    {
      const auto read = hm::program::ParseAmdPipelineOptions(benchmark, false);
      Expect(
          read.ok() && read->benchmark_detection && !read->benchmark_stitching && !read->calibration_only &&
              read->limit && read->sinks == std::set<std::string>{"FAKE"},
          "the launcher reads the line as its detection benchmark into the sink that discards, with a limit");
      // What the start-up reads such a line as from its table on (BenchmarkLaunch.h): the stitched playback's,
      // with everything else of the line as it was; a line that is no benchmark's is itself; a benchmark
      // into another sink, beside the sink that discards too, or without a limit is no line.
      if (read.ok()) {
        const auto line = hm::application::amd::ReadAsItsPlayback(*read);
        Expect(
            line && !line->benchmark_detection && line->calibration_only && line->sinks == read->sinks &&
                line->limit == read->limit && line->limit_nearest == read->limit_nearest && line->game == read->game &&
                line->options == read->options && line->start == read->start,
            "a benchmark's line is read as the stitched playback's");
        hm::program::AmdPipelineOptions other = *read;
        other.benchmark_detection = false;
        auto same = hm::application::amd::ReadAsItsPlayback(other);
        Expect(
            same && !same->benchmark_detection && !same->calibration_only && same->sinks == other.sinks,
            "a line that is no benchmark's is read as itself: Program's");
        other.calibration_only = true;
        other.sinks = {"FAKE", "RENDER"};
        other.limit.reset();
        same = hm::application::amd::ReadAsItsPlayback(other);
        Expect(
            same && !same->benchmark_detection && same->calibration_only && same->sinks == other.sinks && !same->limit,
            "a line that is no benchmark's is read as itself: the stitched playback's, whatever its sinks");
        other = *read;
        other.sinks = {"ENCODE_FILE"};
        Expect(!hm::application::amd::ReadAsItsPlayback(other), "a benchmark into an archive is no line");
        other.sinks = {"ENCODE_FILE", "FAKE"};
        Expect(!hm::application::amd::ReadAsItsPlayback(other), "a benchmark into two sinks is no line");
        other.sinks.clear();
        Expect(!hm::application::amd::ReadAsItsPlayback(other), "a benchmark into no sink is no line");
        other = *read;
        other.limit.reset();
        Expect(!hm::application::amd::ReadAsItsPlayback(other), "a benchmark without a limit is no line");
      }
    }
    opened(benchmark, "the detection benchmark of a saved game");
    // The line a driver writes: a start, the device, no pacing, no recording, the rate's interval and the
    // inference file, each option in a word of its own. None of the keys is one of the calibration's. The
    // inference file is one that is there: the start-up asks the detector's step of every pipeline a launch
    // can make before the game is claimed (unit 30a), and the benchmark's has the detector on.
    {
      const auto bundled = hm::baseline_config::resolve_root();
      Expect(bundled.ok(), "the configuration's directory is found: " + bundled.status().ToString());
      const std::vector<std::string> driver{
          "--start-time=1",
          "--options=runtime.amd.gpu_id=0",
          "--options=playback.realtime=false",
          "--options=telemetry.enabled=false",
          "--options=pipeline.application.enable-perf-measurement=1",
          "--options=pipeline.application.perf-measurement-interval-sec=1"};
      const auto with_detector = [&](const std::string& file) {
        std::vector<std::string> line = measured(driver);
        line.push_back("--options=pipeline.primary-gie.config-file=" + file);
        return line;
      };
      if (bundled.ok())
        opened(
            with_detector((*bundled / "config_infer_yolov8m_hockey_roles.yaml").string()),
            "the detection benchmark as a driver writes it");
      refused_for(
          with_detector("/configs/config_infer_yolov8m_hockey_roles_fp16.yaml"),
          "what an AMD side refuses once the game is claimed (the launch's own graph): The detector's inference file "
          "/configs/config_infer_yolov8m_hockey_roles_fp16.yaml: No such file or directory",
          "a detection benchmark whose inference file is not there");
    }
    opened(measured({"--clip-end-time", "0:03", "-s", "0:01"}), "a benchmark with a clip's end beside its limit");
    // A benchmark's line with the scoreboard layout's variable is no line, whatever the variable holds: no
    // benchmark has been played with a pipeline that pauses at a pause of the process (unit 30d).
    {
      const fs::path frames = games.parent_path() / "benchmark-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      refused(measured({}), "a detection benchmark with the layout's variable, a directory");
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", "", 1);
      refused(measured({}), "a detection benchmark with the layout's variable set to nothing");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      opened(measured({}), "the same benchmark without the variable");
      Expect(
          !hm::application::amd::ahead::KeptPlays(),
          "a detection benchmark keeps no start: no reader is begun ahead for it (unit 24c)");
    }
    // No line the application's own benchmark takes without a limit: the launcher's takes a clip's end
    // for one.
    refused(
        {"p", "--benchmark-detection", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"},
        "a benchmark without a time limit");
    refused(
        {"p",
         "--benchmark-detection",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--clip-end-time=0:03"},
        "a benchmark with a clip's end and no limit");
    // The stage's flag beside the benchmark's is refused by the launcher's parser; the flag takes no value;
    // the sink is the one that discards, alone; the sources are named; the launcher's stitching benchmark
    // is no option of the application's; a benchmark replays nothing and is no managed run.
    refused(measured({"--stitching-calibration-only"}), "the stage's flag beside the benchmark's");
    refused(
        {"p",
         "--benchmark-detection=1",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--time-limit=86400"},
        "the benchmark's flag given a value");
    refused(
        {"p",
         "--benchmark-detection",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=ENCODE_FILE",
         "--time-limit=86400"},
        "a benchmark into an archive");
    refused(
        {"p",
         "--benchmark-detection",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE,ENCODE_FILE",
         "--time-limit=86400"},
        "a benchmark into an archive beside the sink that discards");
    // With the render sink the benchmark's line is no line either, alone or beside the sink that discards
    // (unit 31e): what the start-up refuses of a recording and of two settings beside a preview and that
    // sink is Program's, and a benchmark's line, which is read as the stitched playback's, never comes to
    // those readings. With a telemetry directory or a detector's interval named, which such a Program line
    // is refused for by name, the benchmark's line is refused as a launch all the same.
    for (const char* sinks : {"RENDER", "RENDER,FAKE", "FAKE,RENDER"}) {
      const std::vector<std::string> shown{
          "p",
          "--benchmark-detection",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          std::string("--enable-sinks=") + sinks,
          "--time-limit=86400"};
      const std::string into = std::string("a benchmark into ") + sinks;
      refused(shown, into);
      for (const char* named :
           {"--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=recordings",
            "--options=telemetry.reuse.mode=tracks",
            "--options=pipeline.primary-gie.interval=2",
            "--options=output.rink-map.size=huge"}) {
        std::vector<std::string> line = shown;
        line.push_back(named);
        refused(line, into + " with " + named);
      }
    }
    // The rink map's settings are Program's line's to be asked for in the launcher's words (unit 31e,
    // ProgramLaunch.h): the launcher resolves them in its Program launch, and neither in its benchmark nor in
    // its stitched playback. The application resolves them for every graph that is no pass of a mask, once
    // the graph is made, and ends the launch: a benchmark's line and the stitched playback's with settings
    // the map's resolver refuses are refused before the claim, by the settings' name (unit 31h).
    const std::string map_unresolved =
        "the output's rink map by settings that do not resolve (Invalid output.rink-map size, position or "
        "pool-frames (2..32))";
    const std::string correct_the_map = "correct output.rink-map: the application resolves it for this line too";
    not_taken(
        measured({"--options=output.rink-map.size=huge"}),
        map_unresolved,
        correct_the_map,
        "a benchmark with a rink map's size the launcher's resolver refuses of a Program launch");
    not_taken(
        with({"--options=output.rink-map.size=huge"}),
        map_unresolved,
        correct_the_map,
        "a stitched playback with a rink map's size the launcher's resolver refuses of a Program launch");
    refused(
        {"p", "--benchmark-detection", "-g", "saved", "--enable-sinks=FAKE", "--time-limit=86400"},
        "a benchmark without its sources");
    refused(measured({"--benchmark-stitching"}), "the launcher's stitching benchmark beside the detection benchmark");
    refused(
        {"p",
         "--benchmark-stitching",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--time-limit=86400"},
        "the launcher's stitching benchmark");
    refused(measured({"--require-telemetry-replay"}), "a benchmark that requires a replay");
    refused(measured({"--stitch-rotate-degrees=0"}), "a benchmark with a rotation named on the line");
    refused(measured({"--gpu-id", "0"}), "a benchmark with NVIDIA's option for the device");
    setenv("HSTREAM_JOB_MANIFEST", "/no/such/manifest.json", 1);
    refused(benchmark, "a benchmark as a managed run");
    unsetenv("HSTREAM_JOB_MANIFEST");
    // A completion the environment asks for is a calibration in the launch's own graph (unit 30a), and a
    // benchmark makes none: refused by the game's name. Any other value of the variable is no line.
    const auto calibrated_first = [](const std::string& why) {
      return "the detection benchmark of a game that would be calibrated first: saved (" + why +
          "): the benchmark plays a saved calibration";
    };
    setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
    refused_for(
        benchmark,
        calibrated_first("a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)"),
        "a benchmark with a calibration left pending for the launch");
    setenv("HSTREAM_CALIBRATION_PENDING", "2", 1);
    refused(benchmark, "a benchmark under another value of that variable");
    unsetenv("HSTREAM_CALIBRATION_PENDING");
    // What the launcher's benchmark ends a launch for, in the launcher's words: a rotation, whichever layer
    // names it, and also the saved output's own, at which the stitched playback is opened.
    refused_for(
        measured({"--options=stitching.post_stitch_rotate_degrees=1.5"}), unrotated, "a benchmark at a rotation");
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "stitching: {post_stitch_rotate_degrees: 1.5, generated_field_mask_post_stitch_rotate_degrees: 1.5}\n");
    opened(playback, "the stitched playback of a game saved at a rotation");
    refused_for(benchmark, unrotated, "the benchmark of a game saved at a rotation");
    // Stitching that is off: the detector reads stitched frames.
    WriteGame(game, std::string(kCompleteSettings) + "stitching: {enabled: false}\n");
    refused_for(
        benchmark, launchers + "The detection benchmark measures stitched frames", "a benchmark of a game not stitched");
    WriteGame(game, kCompleteSettings);
    // A replay takes the detector's place, and one whose selection does not read is the reader's to refuse.
    refused_for(
        measured({"--options=telemetry.reuse.mode=detections", "--options=telemetry.reuse.database=a.db"}),
        launchers + "The detection benchmark needs a detector: turn off historical telemetry reuse",
        "a benchmark that replays a recording's detections");
    refused_for(
        measured({"--options=telemetry.reuse.mode=tracks", "--options=telemetry.reuse.database=a.db"}),
        launchers + "The detection benchmark needs a detector: turn off historical telemetry reuse",
        "a benchmark that replays a recording's tracks");
    refused_for(
        measured({"--options=telemetry.reuse.mode=sometimes"}),
        launchers + "Telemetry replay: unknown reuse mode: sometimes",
        "a benchmark whose replay's selection does not read");
    // The stitched playback's rules hold for it: of the settings the calibration is made from it names only
    // what a line may name (unit 30a), the saved calibration is complete, and no rotation is left authorized.
    refused_for(
        measured({"--options=stitching.mapping_backend=nona"}),
        naming("stitching.mapping_backend"),
        "a benchmark that names a setting of the calibration no line may name");
    // A benchmark's sinks and its timer are the application's own shaping's (unit 30a): asked of the pipeline
    // as the function for that line leaves it. Its cameras are the line's, as on any line.
    opened(
        measured({"--options=pipeline.tests.pipeline-recreate-sec=5"}),
        "a detection benchmark with the timer's key, which the application sets to nought");
    opened(measured({"--options=pipeline.sink3.enable=1"}), "a detection benchmark with a sink's switch");
    refused_for(
        measured({"--options=pipeline.source1.enable=0"}),
        "a sink or a source that a setting of the launch's own names: the launch's options name "
        "pipeline.source1.enable, and a line's sinks and sources are named by --enable-sinks and --enable-sources "
        "alone (the application applies an option after it has switched those sections by the two, so the section "
        "would be as the option says)",
        "a detection benchmark with a camera switched off");
    opened(
        measured({"--options=stitching.blend_mode=alpha", "--options=stitching.use_cuda_pano_n=true"}),
        "a benchmark that names the blend and the stitcher");
    WriteGame(game, std::string(kCompleteSettings) + "rink: {stitched_output_pending_generation: an-output}\n");
    opened(benchmark, "a benchmark of a game with a rotation left authorized that nobody holds");
    {
      std::string pending = kCompleteSettings;
      pending.replace(pending.find("status: complete"), std::strlen("status: complete"), "status: pending");
      WriteGame(game, pending);
    }
    refused_for(
        benchmark,
        calibrated_first("the calibration is pending under its owner and its files are not yet removed (stage input)"),
        "a benchmark of a game whose calibration is pending");
    WriteGame(game, kCompleteSettings);
    opened(benchmark, "the detection benchmark of the saved game again");
  }
  refused(
      {"p", "-g", "saved", "--enable-sources=URI", "--enable-sinks=FAKE", "--stitching-calibration-only"},
      "another kind of source");
  // Another option, however harmless, is one the two tables were not shown to read alike here.
  for (const auto& more : std::vector<std::vector<std::string>>{
           {"--stitching-materialize-selected-frames", "--clean-expected-invalidation-id", "x"},
           {"--require-telemetry-replay"},
           {"--render-realtime"},
           {"--render-window-id", "5"},
           {"--gpu-id", "0"},
           {"-p", "a=b"},
           {"-o", "a=b"},
           {"--tiledtext"},
           {"--show"},
           {"--benchmark-stitching"},
           {"--gst-debug=2"},
           {"--stitching-calibration-only=1"},
           {"--stitching-player-scan-output", "x"}})
    refused(with(more), "another option: " + more.front());
  // The four options of a line that calibrates (unit 30a): the mask with the panorama, a forced
  // calibration, the reference of the solve and the owner of the calibration the launch may clean.
  opened(with({"--stitching-calibration-with-ice-mask"}), "the panorama with its mask, of a game without one");
  opened(with({"--force-reconfigure"}), "a forced calibration of the panorama");
  opened(with({"--stitching-calibration-with-ice-mask", "--force-reconfigure"}), "a forced one with its mask");
  opened(with({"--stitch-frame-time", "00:00:01"}), "a reference the game does not have");
  opened(with({"--stitch-frame-time=00:00:00"}), "the reference the layers below the game give");
  for (const char* time : {"soon", "0:01", "1:2:3:4", "-00:00:00"})
    refused_for(
        with({std::string("--stitch-frame-time=") + time}),
        std::string("a calibration's reference that is no time (--stitch-frame-time ") + time + ")",
        std::string("a reference that is no time: [") + time + "]");
  const std::string owner = "8829c680-ca2d-4a48-90ac-4c39669a597e";
  opened(with({"--clean-expected-invalidation-id=" + owner}), "the owner of the saved calibration named");
  refused_for(
      with({"--clean-expected-invalidation-id=another"}),
      "a calibration another owner holds: the line names the owner another and the saved calibration of saved has " +
          owner + " (Stitching invalidation was superseded)",
      "an owner that is not the saved calibration's");
  // What a solve needs before its game is claimed: Hugin's tools, and one number of frame pairs for both
  // programs; and the two variables a desktop sets, held to the settings.
  {
    setenv("HM_PANO_TRAFO", "/no/such/tool", 1);
    std::optional<int> finished;
    const std::string said = Says("a tool that is not there", [&] { finished = Start(with({"--force-reconfigure"})); });
    Expect(
        finished && *finished == 78 &&
            said.rfind(
                "The AMD application does not yet support calibrating without Hugin's tools: HM_PANO_TRAFO", 0) == 0,
        "a solve without a tool of Hugin's is refused before the game is claimed: " + said);
    opened(playback, "the same game played, which runs no tool");
    // The tools are looked for by the mapping the configurator resolves. A mapping an earlier launch generated
    // into the game's settings, which the layers no longer give, is taken back first: the generated one here
    // runs none of Hugin's tools behind the first, and the layers' needs the one that is not there.
    const std::string generated_mapping = std::string(kCompleteSettings) +
        "  generated_stitching_backend_choices: {control_point_matcher: akaze-hamming, mapping_backend: "
        "opencv-magsac}\n"
        "stitching: {control_point_matcher: akaze-hamming, mapping_backend: opencv-magsac}\n";
    WriteGame(game, generated_mapping);
    {
      std::optional<int> generated;
      const std::string words =
          Says("a tool of the layers' mapping", [&] { generated = Start(with({"--force-reconfigure"})); });
      Expect(
          generated && *generated == 78 &&
              words.rfind(
                  "The AMD application does not yet support calibrating without Hugin's tools: HM_PANO_TRAFO", 0) == 0,
          "a solve of a game with a generated mapping looks for the tools of the layers' mapping: " + words);
    }
    WriteGame(game, kCompleteSettings);
    setenv("HM_PANO_TRAFO", "/bin/true", 1);
    // One of the stitching library's switches at a value a solve refuses where it begins: said before the claim.
    setenv("HM_STITCH_HANDOFF", "2", 1);
    {
      std::optional<int> switched;
      const std::string words =
          Says("a switch the solve does not know", [&] { switched = Start(with({"--force-reconfigure"})); });
      Expect(
          switched && *switched == 78 &&
              words.rfind(
                  "The AMD application does not yet support a solve the stitching library refuses where it begins: ",
                  0) == 0 &&
              words.find("HM_STITCH_HANDOFF") != std::string::npos,
          "a solve under a switch of the library's at a value it does not know: " + words);
    }
    opened(playback, "the same switch on a launch that solves nothing");
    // The switches are asked by the mapping the configurator resolves, as the tools are: the game with the
    // generated mapping, whose own solve reads no such switch, is asked as the layers' mapping is.
    WriteGame(game, generated_mapping);
    {
      std::optional<int> switched;
      const std::string words = Says(
          "a switch, of a game with a generated mapping", [&] { switched = Start(with({"--force-reconfigure"})); });
      Expect(
          switched && *switched == 78 &&
              words.rfind(
                  "The AMD application does not yet support a solve the stitching library refuses where it begins: ",
                  0) == 0 &&
              words.find("HM_STITCH_HANDOFF") != std::string::npos,
          "a solve of a game with a generated mapping is asked the switches of the layers' mapping: " + words);
    }
    WriteGame(game, kCompleteSettings);
    unsetenv("HM_STITCH_HANDOFF");
    refused_for(
        with({"--force-reconfigure", "--options=pipeline.hmstitcher.calibration-frame-count=1"}),
        "a calibration's frame count that the two programs read differently: the AMD launcher takes 1 and the "
        "application 4 (the application takes the count from stitching.calibration_frame_count or the game's "
        "saved one, and the stitcher's own key only against a saved frame plan)",
        "a solve whose count the two programs read differently");
    opened(
        with(
            {"--force-reconfigure",
             "--options=pipeline.hmstitcher.calibration-frame-count=1,stitching.calibration_frame_count=1"}),
        "the count named by both keys");
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "7", 1);
    refused_for(
        with({"--force-reconfigure"}),
        "a launch the AMD launcher refuses: HM_STITCH_CALIBRATION_FRAME_COUNT conflicts with the calibration "
        "settings",
        "a calibration under a count's variable that is not the settings'");
    opened(playback, "the same variable on a launch that calibrates nothing");
    unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  }
  // What a reader throws before the game is claimed is a refusal by name, with the refusal's status. A launch
  // from a directory that is no longer there: the file system's own call for the current directory throws.
  // The directory is this test's own, and the test goes back to where it was before it asks anything else.
  {
    const fs::path before = fs::current_path();
    const fs::path gone = games.parent_path() / "gone";
    fs::create_directories(gone);
    fs::current_path(gone);
    fs::remove(gone);
    std::optional<int> finished;
    const std::string said = Says("a launch from a directory that is gone", [&] { finished = Start(playback); });
    fs::current_path(before);
    Expect(
        finished && *finished == 78 &&
            said.rfind(
                "The AMD application does not yet support a launch that could not be read before its game is "
                "claimed: ",
                0) == 0,
        "a launch from a directory that is no longer there is refused by name: " + said);
    opened(playback, "the same line from a directory that is there");
  }
  // The end of the options, a word that stands alone, a group of letters, a letter with its value.
  refused(with({"--"}), "the end of the options");
  refused(with({"--", "word"}), "a word behind the end of the options");
  refused(with({"word"}), "a word that stands alone");
  refused({"p", "word", "-g", "saved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a word in front");
  refused({"p", "-sg", "1", "saved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a group of letters");
  refused({"p", "-gsaved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a letter with its value");
  refused(with({"-t"}), "an option without its value");
  refused(with({"--label"}), "a long option without its value");
  // The game, the sinks and the sources, each named once: the application takes each as a list.
  refused(with({"-g", "other"}), "two games");
  refused(with({"--game-id=other"}), "a game spelled both ways");
  refused(with({"--enable-sinks=FAKE"}), "two lists of sinks");
  refused(with({"--enable-sources=URI-MULTIPLE"}), "two lists of sources");
  // The words as another option's VALUE make no playback.
  refused(
      {"p", "-g", "saved", "--label", "--stitching-calibration-only", "--enable-sinks=FAKE"},
      "the stage's word as a label");
  refused(
      {"p", "-g", "saved", "--options", "--enable-sinks=FAKE", "--stitching-calibration-only"},
      "the sinks as an option's value");
  // A cleanup's word and a forced reconfiguration as a word of their own, wherever they stand, and any
  // other value that is a word of its own and begins with a dash.
  refused(with({"--label", "--clean"}), "a cleanup's word as a value");
  refused(with({"--label", "--force-reconfigure"}), "a forced reconfiguration as a value");
  refused(with({"--label", "-f"}), "its letter as a value");
  refused(with({"--label", "--", "--output-label", "word"}), "the end of the options as a value");
  refused(with({"--output-label", "-x"}), "a value that begins with a dash as a word of its own");
  // The rotation's option (unit 30c): a plain decimal, in the option's own word or as the next word, once.
  // A line of another rotation than the saved output's turns that output and is opened.
  opened(with({"--stitch-rotate-degrees", "1.5"}), "a rotation named on the line");
  opened(with({"--stitch-rotate-degrees=1.5"}), "a rotation in its option's own word");
  opened(with({"--stitch-rotate-degrees=-1.5"}), "a rotation to the other side");
  opened(with({"--stitch-rotate-degrees=0"}), "a rotation of nought");
  opened(with({"--stitch-rotate-degrees=002.50"}), "a decimal with noughts around it");
  // Any other spelling of the number, which the two tables' reader takes and this line does not; a negative
  // angle as a word of its own; and the option twice.
  for (const char* spelled : {"1e1", "0x10", "+1.5", " 1.5", "1.", ".5", "1.5 ", "nan", "inf", "", "1,5"})
    refused(
        with({std::string("--stitch-rotate-degrees=") + spelled}), std::string("a rotation spelled `") + spelled + "`");
  refused(with({"--stitch-rotate-degrees", "-1.5"}), "a rotation to the other side as a word of its own");
  refused(with({"--stitch-rotate-degrees=1.5", "--stitch-rotate-degrees=1.5"}), "the rotation's option twice");
  refused(with({"-s", "-1"}), "a letter's value that begins with a dash");
  // The environment asks for a calibration to be completed (unit 30a): the launcher takes 1 alone for the
  // request and the application anything but 0, so any other value is no line. Or for a managed run.
  setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
  opened(playback, "a calibration left pending for the launch");
  setenv("HSTREAM_CALIBRATION_PENDING", "0", 1);
  opened(playback, "a calibration that is not pending");
  setenv("HSTREAM_CALIBRATION_PENDING", "", 1);
  opened(playback, "the variable set to nothing");
  for (const char* value : {"2", "yes", "true", " 1"}) {
    setenv("HSTREAM_CALIBRATION_PENDING", value, 1);
    refused(playback, std::string("a completion asked as [") + value + "]");
  }
  unsetenv("HSTREAM_CALIBRATION_PENDING");
  setenv("HSTREAM_JOB_MANIFEST", "/no/such/manifest.json", 1);
  refused(playback, "a managed run");
  // A managed run publishes archives: Program into its archives is Program's line under one (unit 26), and
  // Program into the sink that discards is Program's line under one too (unit 31a): a run for the telemetry
  // alone. The game here has no rink mask's file, so Program's line makes one first, under the managed run
  // too (unit 30b): each line is read as Program's and goes on to Program's own questions. The recording's
  // reads the manifest, which is not there; the scoreboard's, of a board without corners (unit 30d), comes
  // behind it.
  const std::string no_manifest =
      "a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST): Unable to open run manifest: No such file "
      "or directory";
  refused_for(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      no_manifest,
      "a managed run of Program into the 4K copy, of a game without its rink mask");
  refused_for(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"},
      no_manifest,
      "a managed run of Program into the sink that discards, of a game without its rink mask");
  setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
  refused_for(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      no_manifest,
      "a calibration left pending for Program into an archive, under a managed run");
  unsetenv("HSTREAM_JOB_MANIFEST");
  // Without the managed run the same line goes on to Program's own questions and is opened: the launch
  // draws the board, the game has no corners, and the page comes behind the calibration, under the archive.
  opened(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      "a calibration left pending for Program into an archive is Program's line");
  unsetenv("HSTREAM_CALIBRATION_PENDING");
  // The calibration's owner in the environment is the launcher's fence; the application takes the owner
  // from its line alone and drops an inherited one. A line with the variable is one both read alike only
  // where its option names the same owner, as a desktop's line does (unit 30a).
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", owner.c_str(), 1);
  refused(playback, "a calibration's owner in the environment alone");
  opened(with({"--clean-expected-invalidation-id=" + owner}), "the same owner by the line and the environment");
  refused(with({"--clean-expected-invalidation-id=another"}), "an owner by the line that is not the environment's");
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "", 1);
  refused(playback, "the variable set to nothing");
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  opened(playback, "the same line without the variable");
  // The picture a paused run keeps for the scoreboard's layout (unit 30d): kept on a line the start-up sees
  // play or calibrate, where the variable's value is an absolute path of a directory. Any other value is
  // refused by name, and so is every launch the start-up sees turn the saved output.
  {
    const std::string frame =
        "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR)";
    const fs::path frames = games.parent_path() / "layout-frames";
    fs::create_directories(frames);
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    opened(playback, "a paused run's picture asked for the scoreboard's layout, on the panorama's line");
    for (const std::string& value : {std::string(), std::string("layout-frames"), (frames / "none").string()}) {
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", value.c_str(), 1);
      refused_for(
          playback, frame + ": its value is no absolute path of a directory", "that variable set to '" + value + "'");
    }
    // A game the application calibrates first is opened with it too: the desktop sets the
    // variable for every native launch, a new game's among them, and without a pause of the process it
    // changes nothing of a calibration.
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    opened(with({"--force-reconfigure"}), "that variable on a forced launch of the panorama");
    // A launch that turns the saved output (unit 30c) is opened with it too, the panorama alone at another
    // rotation than its game's saved output, which calibrates nothing, as Program's line at one, which makes
    // its mask (its row stands with Program's lines).
    opened(
        with({"--options=stitching.post_stitch_rotate_degrees=1.5"}),
        "that variable on the panorama's line at another rotation");
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    opened(playback, "the same line without that variable");
  }

  // The terminal progress screen and what a line says of it: the four flags bare, the four numbers in
  // decimal digits with no nought before them, which is how both tables read one number.
  opened(with({"--progress-ui"}), "the progress screen");
  opened(with({"--progress-ui", "--progress-ui-refresh-ms=100"}), "the screen and how often it is drawn");
  opened(
      with(
          {"--progress-ui",
           "--progress-ui-refresh-ms",
           "100",
           "--progress-ui-lines=12",
           "--progress-ui-start-threshold=0",
           "--progress-ui-no-graph",
           "--progress-ui-no-capture"}),
      "the screen with its numbers and two of its flags");
  opened(with({"--progress-ui", "--progress-bar-lines", "7", "--progress-ui-graph"}), "the lines' other spelling");
  opened(with({"--progress-ui", "--progress-ui-refresh-ms=999999999"}), "a number of nine digits");
  for (const auto& more : std::vector<std::vector<std::string>>{
           // A flag that is given a value.
           {"--progress-ui=1"},
           {"--progress-ui", "--progress-ui-graph=1"},
           {"--progress-ui", "--progress-ui-no-capture="},
           // A number the two tables read otherwise, or that one of them does not read: a nought before
           // the digits (eight to the application, ten to the launcher), another base, a sign, a space,
           // an exponent, nothing, ten digits.
           {"--progress-ui", "--progress-ui-refresh-ms=010"},
           {"--progress-ui", "--progress-ui-refresh-ms", "010"},
           {"--progress-ui", "--progress-ui-refresh-ms=0x10"},
           {"--progress-ui", "--progress-ui-refresh-ms=+5"},
           {"--progress-ui", "--progress-ui-refresh-ms= 5"},
           {"--progress-ui", "--progress-ui-refresh-ms=1e2"},
           {"--progress-ui", "--progress-ui-refresh-ms="},
           {"--progress-ui", "--progress-ui-refresh-ms=1000000000"},
           {"--progress-ui", "--progress-ui-lines=00"},
           {"--progress-ui", "--progress-bar-lines=1.5"},
           {"--progress-ui", "--progress-ui-start-threshold=-1"},
           // A number that is not there.
           {"--progress-ui", "--progress-ui-refresh-ms"},
           {"--progress-ui", "--progress-ui-refresh-ms", "--progress-ui-graph"},
           // What the launcher's parser turns down: the screen's options without the screen, a number
           // below its least, the lines spelled both ways, a graph both shown and hidden.
           {"--progress-ui-refresh-ms=100"},
           {"--progress-ui-no-graph"},
           {"--progress-ui", "--progress-ui-refresh-ms=0"},
           {"--progress-ui", "--progress-ui-lines=0"},
           {"--progress-ui", "--progress-ui-lines=3", "--progress-bar-lines=3"},
           {"--progress-ui", "--progress-ui-graph", "--progress-ui-no-graph"}})
    refused(with(more), "the progress screen's line with " + more.back());
  // A threshold of nought is the launcher's least, and the screen's line with it is a line.
  opened(with({"--progress-ui", "--progress-ui-start-threshold", "0"}), "a threshold of nought");
  // A runner of the launcher's: for the shared graph the launcher says a record of its own, and a name
  // that is no runner it refuses. The application has one Program graph: the launch goes on whatever the
  // variable holds (unit 31h; TheLinesRemainingForms has the line it says with its record).
  for (const char* runner : {"streaming", "Streaming", "shared", " ", "default", ""}) {
    setenv("HSTREAM_AMD_PROGRAM_RUNNER", runner, 1);
    opened(playback, std::string("the launcher's runner named as [") + runner + "]");
  }
  unsetenv("HSTREAM_AMD_PROGRAM_RUNNER");
  // A parent's number is no reason to refuse: the playback's record is printed under it.
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  opened(playback, "under a desktop's number");
  unsetenv("HSTREAM_UI_PARENT_PID");

  // The game: what is saved of its calibration decides.
  const std::string complete = kCompleteSettings;
  const auto without = [&](const std::string& text) {
    std::string settings = complete;
    const size_t at = settings.find(text);
    Expect(at != std::string::npos, "the test's settings have: " + text);
    if (at != std::string::npos)
      settings.erase(at, text.size());
    return settings;
  };
  const auto replaced = [&](const std::string& text, const std::string& by) {
    std::string settings = complete;
    const size_t at = settings.find(text);
    Expect(at != std::string::npos, "the test's settings have: " + text);
    if (at != std::string::npos)
      settings.replace(at, text.size(), by);
    return settings;
  };
  // A game whose calibration is pending, failed, without a status or not saved at all is calibrated (unit
  // 30a): its line goes on.
  calibrated(replaced("status: complete", "status: pending"), "a calibration that is pending");
  // In a managed run too (unit 30b): Program's line of the pending game is asked what a managed run of a
  // calibrated game is asked, and nothing for its calibration. A manifest that is not there is refused by
  // its name's variable; a name that is empty names no managed run. The launch switches its board off: the
  // solve retires the corners.
  {
    setenv("HSTREAM_JOB_MANIFEST", "/no/such/manifest.json", 1);
    std::optional<int> finished;
    const std::string why = "a managed run of Program into the 4K copy, of a game that is calibrated first";
    const std::vector<std::string> calibrating_run{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE",
        "--options=pipeline.hmplaycropper.show-scoreboard=0"};
    const std::string said = Says(why, [&] { finished = Start(calibrating_run); });
    unsetenv("HSTREAM_JOB_MANIFEST");
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said.find("calibrating in a managed run") == std::string::npos &&
            said.find("a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST)") != std::string::npos,
        why + ": " + said);
    setenv("HSTREAM_JOB_MANIFEST", "", 1);
    std::optional<int> unmanaged = 1;
    const std::string unnamed =
        Says(why + ", the manifest's name empty", [&] { unmanaged = Start(calibrating_run); });
    unsetenv("HSTREAM_JOB_MANIFEST");
    Expect(
        !unmanaged && unnamed.find("a managed run") == std::string::npos,
        "a manifest whose name is empty is no managed run, and the launch goes on: " + unnamed);
  }
  // A capture the saved claim binds is resumed where the claim began it, and the line names that start: the
  // start-up hands the line's start to the calibration's readings (CalibrationLaunch.h,
  // SavedCalibrationBindsAnother). At another start the configurator would refuse the launch once the game is
  // claimed, and the start-up refuses it first.
  {
    WriteGame(
        game,
        replaced("status: complete", "status: pending\n    stale_from: input") +
            "    backend_generation: {invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e, stitch_frame_time: "
            "'00:00:00', playback_start_ns: 1000000000}\n");
    opened(with({"--start-time=1", "-t=0.251"}), "a pending calibration resumed at its claim's start, by the line");
    std::optional<int> finished;
    const std::string why = "the same calibration at another start than its claim's";
    const std::string said = Says(why, [&] { finished = Start(with({"--start-time=0.5", "-t=0.251"})); });
    Expect(
        finished && *finished == 78 &&
            said.find("a launch the application's configurator refuses: ") != std::string::npos,
        why + ": " + said);
    // The capture's reference is the claim's, whatever a layer below the game names: the configurator
    // writes the bound reference over the layers when it loads the game, so under an account that names
    // another time the same calibration is resumed, and is not refused for a reference the application's
    // document never holds (CalibrationLaunch.cpp, ReferenceAsConfigured).
    std::ofstream(account) << "stitching: {stitch_frame_time: '00:10:00'}\n";
    opened(
        with({"--start-time=1", "-t=0.251"}),
        "the same calibration at its claim's start, under an account that names another reference");
    fs::remove(account);
  }
  calibrated(replaced("status: complete", "status: failed"), "a calibration that failed");
  calibrated(without("    status: complete\n"), "a calibration without a status");
  calibrated("game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n", "no calibration saved");
  // Not for the stitching benchmark, which plays a saved calibration and makes none: on a game the
  // start-up sees calibrate, its line is refused by the game's name before the game is claimed. The game is
  // the one without a calibration.
  {
    const std::vector<std::string> benchmark{
        "p",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        "--benchmark-stitching-only",
        "-t=1"};
    refused_for(
        benchmark,
        "the stitching benchmark of a game that would be calibrated first: saved (no saved cameras): the benchmark "
        "plays a saved calibration",
        "the stitching benchmark of a game without a calibration");
    WriteGame(game, kCompleteSettings);
    opened(benchmark, "the stitching benchmark of a calibrated game");
    // With the scoreboard layout's variable its line is no line, as the detection benchmark's is not: no
    // benchmark has been played with a pipeline that pauses at a pause of the process (unit 30d).
    const fs::path frames = games.parent_path() / "stitching-benchmark-frames";
    fs::create_directories(frames);
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    refused(benchmark, "the stitching benchmark with the layout's variable, a directory");
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    opened(benchmark, "the same benchmark without the variable");
  }
  // Where the calibration's frames are in the recording is the last thing asked of an opened line
  // (CalibrationLaunch.h). The game's cameras are recordings here, with a fifth of a second behind their
  // offsets: a reference a second before their end is before their beginning.
  {
    WriteGame(game, kCompleteSettings);
    hm::gpu::test::WriteMain10Camera(game / "GX010107.MP4", 384, 192, 25, 5, 96);
    hm::gpu::test::WriteMain10Camera(game / "GX020107.MP4", 384, 192, 25, 5, 80);
    hm::gpu::test::WriteMain10Camera(game / "GX010106.MP4", 384, 192, 25, 5, 120);
    refused_for(
        with({"--stitch-frame-time=-00:00:01"}),
        "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
        "synchronized recording (--stitch-frame-time -00:00:01, counted from the end of the 0.200 s that the saved "
        "cameras of saved have behind their saved offsets)",
        "a reference a second before the end of cameras that have a fifth of a second");
    opened(with({"--stitch-frame-time=-00:00:00.100"}), "a reference a tenth of a second before their end");
    // A reference counted from the beginning is where the pipeline that calibrates is put: at or past the
    // cameras' length it has no pair.
    refused_for(
        with({"--stitch-frame-time=00:00:01"}),
        "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
        "synchronized recording (--stitch-frame-time 00:00:01, at or past the end of the 0.200 s that the saved "
        "cameras of saved have behind their saved offsets)",
        "a reference a second from the beginning of cameras that have a fifth of a second");
    opened(with({"--stitch-frame-time=00:00:00.100"}), "a reference a tenth of a second from their beginning");
    // A reference by the line that is another time makes the configurator save a pending calibration with
    // the saved game's count, here the baseline's: a line that asks for another count is refused.
    {
      const std::string why = "a reference by the line and a count by the line that the configurator would not save";
      std::optional<int> finished;
      const std::string said = Says(why, [&] {
        finished = Start(with(
            {"--stitch-frame-time=00:00:00.100",
             "--options=stitching.calibration_frame_count=1,pipeline.hmstitcher.calibration-frame-count=1"}));
      });
      Expect(
          finished && *finished == 78 &&
              said.find("a calibration's frame count that a reference by the line would save as another") !=
                  std::string::npos &&
              said.find("(the baseline) and the launch asks for 1 ") != std::string::npos,
          why + ": " + said);
      opened(
          with({"--options=stitching.calibration_frame_count=1,pipeline.hmstitcher.calibration-frame-count=1"}),
          "the same count on a line of the game's own reference");
    }
  }
  // The stitch's precision (unit 30k, StitchPrecision.h), through the start-up, on every line. The game has its
  // rink mask of a selected time; the frame the mask keeps is one the stitching library's own writer published,
  // at ten bits and at eight; and its cameras are recordings of two seconds, ten-bit ones and eight-bit ones.
  // Whether the start-up sees a launch make its mask is read from what a launch that calibrates is refused
  // and one that plays is not: a setting only a line that plays may name, and an exported job of the game,
  // whose refusal says why the game would be calibrated. A player scan of the game makes no mask and is
  // opened either way.
  {
    const fs::path aside = games.parent_path() / "precision";
    fs::remove_all(aside);
    fs::create_directories(aside / "kept" / "_hockeymon");
    fs::create_directories(aside / "ten");
    fs::create_directories(aside / "eight");
    const char* const kChapters[] = {"GX010107.MP4", "GX020107.MP4", "GX010106.MP4"};
    for (const char* chapter : kChapters) {
      hm::gpu::test::WriteMain10Camera(aside / "ten" / chapter, 384, 192, 25, 50, 96);
      WriteH264Camera(aside / "eight" / chapter, 384, 192, 25, 50);
    }
    const auto keep = [&](const char* format) {
      hm::stitching::RinkMaskInputDescription description;
      description.width = 4;
      description.height = 2;
      description.format = format;
      description.hugin_generation = std::string("generation-") + format;
      description.hugin_fingerprint = std::string(64, 'a');
      description.frame.selection = "-00:00:01";
      description.frame.recording_time_ns = 100000000;
      description.frame.sources[0] = {game / "GX010107.MP4", 0.1};
      description.frame.sources[1] = {game / "GX010106.MP4", 0.1};
      const auto kept = hm::stitching::PublishRinkMaskInput(
          aside / "kept",
          description,
          {1 << 20, 1 << 20},
          [](uint32_t, uint32_t count, void* pixels, size_t row_bytes) {
            std::fill_n(static_cast<unsigned char*>(pixels), size_t(count) * row_bytes, 0);
            return absl::OkStatus();
          });
      Expect(kept.ok(), std::string("the test's kept frame is published as ") + format);
      return kept.ok() ? kept->id : std::string(64, 'a');
    };
    const std::string ten = keep(hm::application::amd::kKeptAtTenBits);
    const std::string eight = keep(hm::application::amd::kKeptAtEightBits);
    // The game: the frame its mask keeps, its cameras, what else its settings say, and its scoreboard's
    // corners, which are the four zeros of a board that is switched off unless a row names others.
    const auto game_with = [&](const std::string& frame,
                               const char* cameras,
                               const std::string& more = {},
                               const std::string& corners = "[[0, 0], [0, 0], [0, 0], [0, 0]]") {
      std::string mask = kMaskFrame;
      mask.replace(mask.find(std::string(64, 'a')), 64, frame);
      WriteGame(
          game,
          std::string(kCompleteSettings) + "    rink_mask_status: complete\nrink:\n" + mask +
              "  scoreboard: {perspective_polygon: " + corners + "}\n" + more);
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
      std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
          << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
             "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
             "max-canvas-dimension-applied=0\n";
      fs::copy(
          aside / "kept" / "_hockeymon" / "rink-mask-input" / frame,
          game / "_hockeymon" / "rink-mask-input" / frame,
          fs::copy_options::recursive);
      for (const char* chapter : kChapters)
        fs::copy_file(aside / cameras / chapter, game / chapter);
    };
    const char kBoxOff[] = "pipeline: {hmstitcher: {properties: {high-bit-depth: false}}}\n";
    const char kBoxOn[] = "pipeline: {hmstitcher: {properties: {high-bit-depth: true}}}\n";
    const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
    const auto and_word = [](std::vector<std::string> line, const std::string& word) {
      line.push_back(word);
      return line;
    };
    const auto into = [](const std::string& sinks) {
      return std::vector<std::string>{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks};
    };
    // A setting a line that plays may name and a line that calibrates may not: the stitcher's word for each
    // frame's two camera frames (unit 28).
    const std::string pair_word = "--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1";
    const std::string closed =
        "calibrating: the launch's options or overlay name pipeline.hmstitcher.private-properties.emit-frame-pair-meta, "
        "and a launch that calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
        "kWindowCalibrationSettings)";
    const std::string key = "pipeline.hmstitcher.properties.high-bit-depth";
    // A player scan's line of the game: it makes no mask, and the configurator reads no kept frame for it.
    const std::vector<std::string> scan{
        "p",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        "--stitching-player-scan-output=" + (games.parent_path() / "precision-scan.yaml").string(),
        "--stitching-player-scan-interval-ms=500",
        "--stitching-player-scan-frame-count=2",
        "-t=4",
        "--start-time=1"};
    // An exported job's line of the game (unit 31g, JobLaunch.h): refused by the job's name where the game
    // would be calibrated first, with why. A job is told by its manifest in the environment, which each asking
    // of one sets and takes away.
    const fs::path job_manifest = games.parent_path() / "precision-job-run.yaml";
    std::ofstream(job_manifest) << "state: running\ntelemetry_only: false\n";
    const auto job = [&](const std::string& sinks, const std::vector<std::string>& more = {}) {
      std::vector<std::string> line = into(sinks);
      line.push_back("--encode-job");
      line.insert(line.end(), more.begin(), more.end());
      return line;
    };
    const auto seen_for = [&](const std::string& why, const std::string& what) {
      setenv("HSTREAM_JOB_MANIFEST", job_manifest.c_str(), 1);
      refused_for(
          job("ENCODE_PROGRAM_4K_FILE"),
          "an encode job of a game that would be calibrated first: saved (" + why +
              "): a job makes no rink mask again for a frame the game keeps at another precision than the launch "
              "stitches at",
          what + ": a job's refusal says why the launch calibrates");
      unsetenv("HSTREAM_JOB_MANIFEST");
      refused_for(and_word(program, pair_word), closed, what + ": the launch is seen to calibrate");
      opened(program, what + ": Program into the sink that discards makes its mask and goes on");
      // A player scan makes no mask and compares no kept frame: opened as a scan, at the launch's precision.
      opened(scan, what + ": a player scan of the game makes no mask and is opened");
    };
    const auto plays = [&](const std::string& what) {
      opened(and_word(program, pair_word), what + ": the launch is seen to play");
    };
    const std::string stitched = "a stitched archive from a panorama that is not the stitcher's ten-bit one (";

    // TEN BITS AS IT WAS: ten-bit cameras under the baseline's `auto`, over a frame kept at ten bits.
    game_with(ten, "ten");
    plays("ten-bit cameras over a ten-bit frame");
    // Program's line that plays is asked what the application's own parsers refuse of two settings (unit 30i,
    // WindowCalibration.h, ParsersRefuse), as every line is: the parsers end the launch behind the claim.
    refused_for(
        and_word(program, "--options=pipeline.primary-gie.model-engine-file=/dev/null/x.engine"),
        "a setting the application's parser refuses: pipeline.primary-gie.model-engine-file is a path the detector's "
        "parser does not resolve (/dev/null/x.engine): Could not parse model-engine-file in primary-gie",
        "Program that plays with an engine's path that does not resolve");
    refused_for(
        and_word(program, "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=g;h"),
        "a setting the application's parser refuses: pipeline.ds-playtracker.private-properties.telemetry-game-id: "
        "Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch records "
        "nothing, so the play tracker's parser reads the name as it stands)",
        "Program that plays with a game's name the private properties' parser refuses");
    opened(
        and_word(program, "--options=pipeline.primary-gie.model-engine-file=/somewhere/model.engine"),
        "Program that plays with an engine's path that is not there");
    opened(into("ENCODE_FILE,ENCODE_STITCHED_FILE"), "and Program into its archive and the stitched one at ten bits");
    // The line's own word that moves the mode is the window's rule's (WindowLine.h): held to the kept frame
    // and refused by name on Program's line, played on the panorama's, which makes no mask.
    refused_for(
        and_word(program, "--options=" + key + "=0"),
        "making the rink mask again at another precision: the launch's options or overlay name " + key +
            "=0, which stitches at eight bits, and the rink mask of saved keeps the frame it was made from at ten "
            "bits (half4-bits): the application's configurator makes the mask again for another precision, which a "
            "line that plays does not",
        "Program at eight bits by the line's word over a frame kept at ten");
    opened(with({"--options=" + key + "=0"}), "a stitched playback at eight bits by the line's word, real cameras");

    // THE GAME THE AMD LAUNCHER CALIBRATED: eight-bit cameras under `auto`, over a frame kept at ten bits.
    game_with(ten, "eight");
    seen_for(
        "the saved rink mask keeps its frame at ten bits (half4-bits) and the launch stitches at eight bits (" + key +
            "=auto, the cameras' own precision)",
        "eight-bit cameras over a ten-bit frame");
    // The panorama's line makes no mask and compares nothing: it plays, at eight bits.
    opened(with({pair_word}), "the stitched playback of that game plays");
    // A benchmark makes no mask: it is not asked.
    opened(
        {"p",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--benchmark-stitching-only",
         "-t=1"},
        "the stitching benchmark of that game is not asked");
    // The window's line names the precision at the game's own mode: the line without the key, seen alike. A
    // launch that calibrates names the window's two keys by the window's table of such a line (unit 30i): the
    // method is the one the launch resolves without the word, the cameras' offsets being kept, and the
    // precision is asked nothing on a launch that makes its mask alone.
    opened(
        and_word(and_word(program, "--options=stitching.sync_method=audio"), "--options=" + key + "=auto"),
        "the window's two keys on a game whose kept frame is of another precision: the mask is made and it goes on");
    // The stitched archive is the ten-bit panorama's: refused in the sinks' side's words, before the claim.
    refused_for(
        into("ENCODE_FILE,ENCODE_STITCHED_FILE"),
        stitched + key + "=auto stitches at the cameras' eight bits)",
        "eight-bit cameras with the stitched archive");
    refused_for(
        into("ENCODE_STITCHED_FILE"),
        stitched + key + "=auto stitches at the cameras' eight bits)",
        "eight-bit cameras with the stitched archive alone");

    // THE BOX OFF, as the desktop's Save Preset writes it, over ten-bit cameras and a frame kept at ten bits.
    game_with(ten, "ten", kBoxOff);
    seen_for(
        "the saved rink mask keeps its frame at ten bits (half4-bits) and the launch stitches at eight bits (" + key +
            "=false)",
        "the box off over a ten-bit frame");
    refused_for(
        into("ENCODE_FILE,ENCODE_STITCHED_FILE"),
        stitched + key + "=false stitches at eight bits)",
        "the box off with the stitched archive");

    // THE OTHER WAY: ten-bit cameras over a frame kept at eight bits.
    game_with(eight, "ten");
    seen_for(
        "the saved rink mask keeps its frame at eight bits (rgba8) and the launch stitches at ten bits (" + key +
            "=auto, the cameras' own precision)",
        "ten-bit cameras over an eight-bit frame");
    game_with(eight, "eight", kBoxOn);
    seen_for(
        "the saved rink mask keeps its frame at eight bits (rgba8) and the launch stitches at ten bits (" + key +
            "=true)",
        "the box on over an eight-bit frame");

    // EIGHT BITS OVER A FRAME KEPT AT EIGHT: it plays, by the cameras and by the box.
    game_with(eight, "eight");
    plays("eight-bit cameras over an eight-bit frame");
    opened(into("ENCODE_FILE"), "and Program into its archive at eight bits");
    opened(
        and_word(program, "--options=" + key + "=0"),
        "and Program at eight bits by the line's word over a frame kept at eight");
    game_with(eight, "ten", kBoxOff);
    plays("the box off over an eight-bit frame");

    // A KEPT FRAME OVER THE LAUNCH'S LIMITS (stitching.rink_mask_input; KeptFrameFormat.h). The configurator
    // does not load such a frame and makes the mask again, under the same limits. The test's ten-bit frame is
    // 64 raw bytes. A line at the game's own mode is refused by name before the claim, and a line whose word
    // moves the mode by the window's rule, in its own sentence; the panorama's line and a player scan, which
    // compare no kept frame, are not asked. Limits that do not read are the launcher's own refusal, asked of
    // every line that makes a mask of a selected time, ahead of the window's rule.
    {
      const auto over = [](const char* sentence) {
        return std::string(
                   "making the rink mask again for a kept frame over the launch's limits: the frame the "
                   "rink mask of saved keeps does not load under the limits the launch's settings give a "
                   "kept frame (") +
            sentence +
            "; stitching.rink_mask_input): the application's configurator makes the mask again for a frame it does "
            "not load, and the mask's pass keeps its frame under the same limits";
      };
      const std::string ten_by_word = "--options=" + key + "=1";
      game_with(ten, "ten", "stitching: {rink_mask_input: {max_raw_bytes: 64}}\n");
      plays("a raw limit of the kept frame's own size");
      opened(and_word(program, ten_by_word), "and ten bits by the line's word under that limit");
      game_with(ten, "ten", "stitching: {rink_mask_input: {max_raw_bytes: 63}}\n");
      refused_for(
          program,
          over(hm::application::amd::kKeptFrameOverItsRawLimit),
          "Program of a game whose kept frame is over the launch's raw limit");
      refused_for(
          into("ENCODE_FILE"), over(hm::application::amd::kKeptFrameOverItsRawLimit), "and Program into its archive");
      opened(with({}), "the stitched playback of that game makes no mask and is not asked the kept frame");
      opened(scan, "nor is a player scan of it");
      refused_for(
          and_word(program, ten_by_word),
          "making the rink mask again at another precision: the launch's options or overlay name " + key +
              "=1, and the frame the rink mask of saved keeps does not read (" +
              hm::application::amd::kKeptFrameOverItsRawLimit + ")",
          "ten bits by the line's word over that frame: the window's rule, under the launch's limits");
      game_with(ten, "ten", "stitching: {rink_mask_input: {max_file_bytes: 1}}\n");
      refused_for(
          program,
          over(hm::application::amd::kKeptFrameOverItsFileLimit),
          "Program of a game whose kept frame's payload is over the launch's limit of the file");
      game_with(ten, "ten", "stitching: {rink_mask_input: {max_raw_bytes: 0}}\n");
      const std::string unread =
          "a launch the AMD launcher refuses: stitching.rink_mask_input requires positive byte limits";
      refused_for(program, unread, "limits that do not read: the launcher's own refusal, on Program's line");
      refused_for(
          and_word(program, ten_by_word),
          unread,
          "and on the line whose word moves the mode, ahead of the window's rule");
    }

    // A SAVED MODE THAT NAMES NO MODE ends every launch in the configurator, behind its rule of the rotation,
    // the mask's preflight and the claim's publication: refused by name before the claim, in the configurator's
    // sentence, on every line.
    {
      const std::string unread =
          "a stitch precision that does not read: " + key + " must be auto, true, false, 1, or 0";
      game_with(ten, "ten", "pipeline: {hmstitcher: {properties: {high-bit-depth: maybe}}}\n");
      refused_for(program, unread, "Program of a game whose saved mode names no mode");
      refused_for(with({}), unread, "the stitched playback of it");
      refused_for(scan, unread, "a player scan of it");
      refused_for(
          and_word(program, "--options=stitching.post_stitch_rotate_degrees=1.5"),
          unread,
          "Program of it at another rotation, which the configurator would end with the saved output dropped");
      refused_for(
          {"p",
           "-g",
           "saved",
           "--enable-sources=URI-MULTIPLE",
           "--enable-sinks=FAKE",
           "--benchmark-stitching-only",
           "-t=1"},
          unread,
          "the stitching benchmark of it");
    }

    // ONE SWITCH (StitchPrecision.h). The sources' side reads the stitcher's precision from the stitcher's
    // typed property, under each of its four spellings (`_` for `-` at either place), and the stitcher takes
    // two names among its private properties; the configurator decides the precision, and with it the
    // cameras' format, the tone and the kept frame's format, by
    // `pipeline.hmstitcher.properties.high-bit-depth` alone of them, over which it writes 1 or 0, which the
    // side reads as ten bits and eight (TheSourcesMade has the side's rows). So a launch whose settings name
    // the switch any other way is refused by name, on both lines, before the game is claimed: the start-up
    // and the side read one precision of every launch that is opened.
    for (const auto& [other, settings] :
         {std::pair<const char*, const char*>{
              "pipeline.hmstitcher.properties.high_bit_depth",
              "pipeline: {hmstitcher: {properties: {high_bit_depth: false}}}\n"},
          {"pipeline.hmstitcher.properties.high-bit_depth",
           "pipeline: {hmstitcher: {properties: {high-bit_depth: false}}}\n"},
          {"pipeline.hmstitcher.properties.high_bit-depth",
           "pipeline: {hmstitcher: {properties: {high_bit-depth: true}}}\n"},
          {"pipeline.hmstitcher.private-properties.high-bit-depth",
           "pipeline: {hmstitcher: {private-properties: {high-bit-depth: 0}}}\n"},
          {"pipeline.hmstitcher.private-properties.high_bit_depth",
           "pipeline: {hmstitcher: {private-properties: {high_bit_depth: ' 1'}}}\n"}}) {
      const std::string words =
          std::string("a stitch precision under another name than the configurator's: the launch's settings name ") +
          other + ", which the stitcher or its bin reads as the stitcher's precision, and of the stitcher's " +
          "settings the configurator decides the precision by pipeline.hmstitcher.properties.high-bit-depth alone";
      game_with(ten, "ten", settings);
      refused_for(program, words, std::string("Program of a game whose settings name ") + other);
      refused_for(with({}), words, std::string("the stitched playback of a game whose settings name ") + other);
    }

    // A BOARD THAT IS READ, AT EIGHT BITS (unit 30d). The configurator gives a stitcher the board's saved
    // corners to leave untoned only on a high-bit stitch, whose tone is the stitcher's; at eight bits the tone
    // is the cropper's, behind the reader, the stitcher is given none and the reader reads every frame. So the
    // start-up asks of a board at eight bits what it asks at ten: with saved corners and a layout the launch
    // plays and nobody is asked, by the cameras and by the box.
    {
      const std::string corners = "[[100, 50], [400, 50], [400, 150], [100, 150]]";
      const fs::path layout = games.parent_path() / "reader-at-eight-bits.json";
      std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                            << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
      const std::string read = "--options=rink.scoreboard.readings.layout=" + layout.string();
      setenv("HM_NO_SCOREBOARD", "1", 1);
      game_with(eight, "eight", {}, corners);
      opened(and_word(program, read), "eight-bit cameras, a board read at its saved corners");
      Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "and nobody is asked: eight-bit cameras");
      game_with(eight, "ten", kBoxOff, corners);
      opened(and_word(program, read), "the box off, a board read at its saved corners");
      Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "and nobody is asked: the box off");
      unsetenv("HM_NO_SCOREBOARD");
    }

    // A TURNED OUTPUT AT EIGHT BITS (unit 30c): the start-up asks of a launch that turns the saved output
    // what it asks at ten bits. The panorama's line plays the turned panorama, and Program's makes the mask
    // for the launch's output, each through the stitcher's eight-bit rotation.
    {
      const std::string turn = "--options=stitching.post_stitch_rotate_degrees=1.5";
      game_with(eight, "ten", kBoxOff);
      opened(with({turn}), "the box off: the panorama's line turned");
      opened(and_word(program, turn), "the box off: Program's line turned");
      game_with(eight, "eight");
      opened(with({turn}), "eight-bit cameras: the panorama's line turned");
    }

    // A JOB'S LINE AT EIGHT BITS (unit 31g, JobLaunch.h). The exported job is asked the precision as every
    // line is: behind what the job's own words refuse of a line (JobLineRefused) and before every other
    // question of a job. The stitched-only job, whose one sink is the stitched archive, is refused at eight
    // bits in the stitched archive's sentence; a job whose game keeps the frame of its rink mask at another
    // precision is a job that calibrates, refused by the job's name with why (JobNotPlayedYet); a job at
    // eight bits over a frame kept at eight goes on; and the switch's other names refuse a job's line too.
    {
      setenv("HSTREAM_JOB_MANIFEST", job_manifest.c_str(), 1);
      const std::vector<std::string> copy = job("ENCODE_PROGRAM_4K_FILE");
      const std::vector<std::string> stitched_only = job(
          "ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false"});
      // Ten bits as it was.
      game_with(ten, "ten");
      opened(copy, "a job into the 4K copy at ten bits");
      opened(stitched_only, "the stitched-only job at ten bits");
      // Eight-bit cameras over the launcher's ten-bit frame.
      game_with(ten, "eight");
      refused_for(
          stitched_only,
          stitched + key + "=auto stitches at the cameras' eight bits)",
          "the stitched-only job of a game of eight-bit cameras: the precision's question answers");
      refused_for(
          copy,
          "an encode job of a game that would be calibrated first: saved (the saved rink mask keeps its frame at ten "
          "bits (half4-bits) and the launch stitches at eight bits (" +
              key + "=auto, the cameras' own precision)): a job makes no rink mask again for a frame the game keeps "
                    "at another precision than the launch stitches at",
          "a job of a game of eight-bit cameras whose mask keeps a ten-bit frame: a job that calibrates");
      // The box off.
      game_with(ten, "ten", kBoxOff);
      refused_for(
          stitched_only,
          stitched + key + "=false stitches at eight bits)",
          "the stitched-only job of a game saved with the box off");
      // Eight bits over a frame kept at eight: the job plays; the stitched-only job has the stitched archive.
      game_with(eight, "eight");
      opened(copy, "a job into the 4K copy at eight bits over a frame kept at eight");
      opened(
          job("ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE"),
          "a job into the three Program archives at eight bits");
      refused_for(
          stitched_only,
          stitched + key + "=auto stitches at the cameras' eight bits)",
          "the stitched-only job at eight bits, whatever frame the game keeps");
      refused_for(
          job("ENCODE_FILE,ENCODE_STITCHED_FILE"),
          stitched + key + "=auto stitches at the cameras' eight bits)",
          "a job into the Program archive and the stitched one at eight bits");
      // The switch under another name.
      game_with(ten, "ten", "pipeline: {hmstitcher: {properties: {high_bit_depth: false}}}\n");
      const std::string other =
          "a stitch precision under another name than the configurator's: the launch's settings name "
          "pipeline.hmstitcher.properties.high_bit_depth, which the stitcher or its bin reads as the stitcher's "
          "precision, and of the stitcher's settings the configurator decides the precision by "
          "pipeline.hmstitcher.properties.high-bit-depth alone";
      refused_for(copy, other, "a job of a game whose settings name the switch another way");
      refused_for(stitched_only, other, "the stitched-only job of such a game");
      // A saved mode that names no mode.
      game_with(ten, "ten", "pipeline: {hmstitcher: {properties: {high-bit-depth: maybe}}}\n");
      refused_for(
          copy,
          "a stitch precision that does not read: " + key + " must be auto, true, false, 1, or 0",
          "a job of a game whose saved mode names no mode");
      unsetenv("HSTREAM_JOB_MANIFEST");
    }

    // `auto` WITH A CAMERA WHOSE CHAPTER GIVES NO DEPTH, here one that is not there: refused by name where a
    // kept frame stands to be compared; opened where none does, and under a forced mode, which asks no chapter.
    game_with(ten, "ten");
    fs::remove(game / "GX010106.MP4");
    refused_for(
        program,
        "making the rink mask again at another precision: " + key +
            "=auto takes the cameras' own precision, and the header of GX010106.MP4 does not give it: the "
            "application asks a decoder once the game is claimed, and the rink mask of saved keeps the frame it was "
            "made from at ten bits (half4-bits)",
        "`auto` over a camera whose chapter gives no depth, a kept frame to compare");
    opened(with({}), "the stitched playback of that game compares nothing");
    game_with(ten, "ten", kBoxOn);
    fs::remove(game / "GX010106.MP4");
    opened(and_word(program, pair_word), "the box on over that camera asks no chapter");

    // A GAME THAT SAVES NO CAMERAS YET, WITH THE STITCHED ARCHIVE (unit 30i, WindowCalibration.h). The question
    // above reads the cameras a game saves. A new game saves none: its launch calibrates, and the sinks' side
    // would refuse an eight-bit panorama behind the calibration. The window's table's question finds the
    // chapters in the game's directory as the configurator will: an eight-bit one refuses the stitched archive
    // before the claim, in the sinks' side's words with the chapter's name; the same launch without that
    // archive goes on and calibrates at eight bits; ten-bit chapters go on with the archive; and a forced
    // mode is the question's above.
    {
      const auto new_game_with = [&](const char* right) {
        WriteGame(game, "");
        for (const char* chapter : kChapters)
          fs::copy_file(aside / (std::string(chapter) == "GX010106.MP4" ? right : "ten") / chapter, game / chapter);
      };
      const auto of_a_new_game = [&](const std::string& sinks, const std::string& more = {}) {
        std::vector<std::string> line = into(sinks);
        // A new game has no corners for the board the baseline draws: the launch switches its board off.
        line.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
        line.push_back("--start-time=1");
        if (!more.empty())
          line.push_back(more);
        return line;
      };
      new_game_with("eight");
      refused_for(
          of_a_new_game("ENCODE_FILE,ENCODE_STITCHED_FILE"),
          stitched + key +
              "=auto stitches at the cameras' eight bits: GX010106.MP4 has 8 bits a sample, and saved saves no "
              "cameras yet)",
          "a new game with an eight-bit camera, into the stitched archive");
      opened(of_a_new_game("ENCODE_FILE"), "the same game into Program's archive alone: it calibrates at eight bits");
      opened(of_a_new_game("FAKE"), "and into the sink that discards");
      opened(
          of_a_new_game("ENCODE_FILE,ENCODE_STITCHED_FILE", "--options=" + key + "=1"),
          "the same game into the stitched archive with ten bits forced by the line");
      refused_for(
          of_a_new_game("ENCODE_FILE,ENCODE_STITCHED_FILE", "--options=" + key + "=0"),
          stitched + key + "=0 stitches at eight bits)",
          "and with eight bits forced by the line: the question of every line");
      new_game_with("ten");
      opened(
          of_a_new_game("ENCODE_FILE,ENCODE_STITCHED_FILE"),
          "a new game of ten-bit cameras, into the stitched archive");
    }
  }
  // No solve is opened that a changed choice asks for (CalibrationLaunch.h). A calibration saved under a
  // claim of its owner, with the control points' two filters on: a line that names neither asks for the
  // baseline's, which the configurator refuses once the game is written; said here first.
  {
    const std::string claimed = replaced(
        "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n",
        "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"
        "    backend_generation:\n"
        "      invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"
        "      control_point_matcher: akaze-hamming\n"
        "      control_point_selection: quality-coverage\n"
        "      control_point_filtering: {epipolar_ransac: true, homography_consistency: true}\n");
    WriteGame(game, claimed);
    const std::string both = "--options=stitching.control_point_filtering.epipolar_ransac=true,"
                             "stitching.control_point_filtering.homography_consistency=true";
    opened(with({both}), "the filters the saved calibration was reserved with");
    refused_for(
        with({}),
        "a launch the application's configurator refuses: Stitching backend choices were superseded for this "
        "calibration generation (the launch asks for the control points' filtering {epipolar-ransac=false, "
        "homography-consistency=false} and the saved calibration of saved was reserved with the control points' "
        "filtering {epipolar-ransac=true, homography-consistency=true})",
        "a line that names no filter, on a calibration reserved with both");
    WriteGame(game, kCompleteSettings);
  }
  // What the saved calibration binds a launch to (CalibrationLaunch.h), each the configurator's refusal once
  // the game is claimed, said here first in the stitching library's words. The saved owner on a forced line:
  // the forced clean runs under it, and a complete calibration is not pending. And the game's own reference
  // against another by an option, on a forced line of a game without an owner: there the configurator's
  // refusal comes after its forced clean.
  {
    WriteGame(game, kCompleteSettings);
    refused_for(
        with({"--force-reconfigure", "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"}),
        "a launch the application's configurator refuses: Stitching invalidation was superseded",
        "a forced line with the owner of a complete calibration");
    WriteGame(
        game,
        "game:\n"
        "  videos:\n"
        "    left: [GX010107.MP4, GX020107.MP4]\n"
        "    right: [GX010106.MP4]\n"
        "  stitching:\n"
        "    frame_offsets: {left: 1.062687, right: 0}\n"
        "stitching:\n"
        "  stitch_frame_time: '00:00:05'\n");
    opened(with({"--force-reconfigure"}), "a forced line of a game that saves its own reference and no owner");
    refused_for(
        with({"--force-reconfigure", "--options=stitching.stitch_frame_time=00:00:10"}),
        "a launch the application's configurator refuses: The calibration reference differs from the saved game. "
        "Use --stitch-frame-time to replace it.",
        "the same with another reference by an option");
    WriteGame(game, kCompleteSettings);
  }
  // THE KIND CLOSED BY CONSTRUCTION (CalibrationLaunch.h), as the start-up says each.
  {
    // The closed table: a launch the start-up sees calibrate names only the settings its tables open. A
    // forced line that names the matcher's resolution is refused by the key. The sound's switch is a constant
    // of the window's lines (unit 30i): switched off on a forced line it is that constant at another value;
    // the same option on a line that plays is the wider rule's, which opens it.
    WriteGame(game, kCompleteSettings);
    refused_for(
        with({"--force-reconfigure", "--options=stitching.control_point_resolution=1k"}),
        "calibrating: the launch's options or overlay name stitching.control_point_resolution, and a launch that "
        "calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
        "kWindowCalibrationSettings)",
        "a forced line that names a setting outside its tables");
    refused_for(
        with({"--force-reconfigure", "--options=pipeline.hmaudio.enable=0"}),
        "a constant of the desktop's lines at another value: the launch's options or overlay name "
        "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
        "a forced line that switches the sound off");
    // The panorama's line, which the window's Restart Stage forces, may name the window's settings of both
    // lines alone: a setting of Program's stages on it is a key of no table there. The same key on Program's
    // forced line is the window's.
    refused_for(
        with({"--force-reconfigure", "--options=plot.plot_pose=false"}),
        "calibrating: the launch's options or overlay name plot.plot_pose, and a launch that calibrates saved "
        "names only the settings its two tables open (kOpenCalibrationSettings, kWindowCalibrationSettings)",
        "a forced line of the panorama's that names a setting of Program's line alone");
    opened(
        {"p",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--force-reconfigure",
         "--options=plot.plot_pose=false"},
        "a forced line of Program's that names the same setting");
    // A forced line that also turns the saved output calibrates: it is asked in the calibration's name, and
    // the turn's own name is for a launch that turns and calibrates nothing.
    refused_for(
        with(
            {"--force-reconfigure",
             "--options=stitching.post_stitch_rotate_degrees=1.5",
             "--options=stitching.control_point_resolution=1k"}),
        "calibrating: the launch's options or overlay name stitching.control_point_resolution, and a launch that "
        "calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
        "kWindowCalibrationSettings)",
        "a forced line that turns and names a setting outside its tables");
    opened(with({"--options=pipeline.hmaudio.enable=0"}), "the same option on a line that plays");
    // The window's settings that a calibration reads (unit 30i): the session's memory profile by each of its
    // words, the cameras synchronized by each of the methods, Hugin's own renderer, and the stitch's precision
    // at each mode: a calibration at eight bits plays. A word no reader takes is refused in the reader's
    // sentence.
    for (const char* option :
         {"runtime.gpu_memory_profile=low",
          "runtime.gpu_memory_profile=standard",
          "stitching.sync_method=imu",
          "stitching.sync_method=auto",
          "stitching.canvas_renderer=hugin",
          "pipeline.hmstitcher.properties.high-bit-depth=0",
          "pipeline.hmstitcher.properties.high-bit-depth=1"})
      opened(
          with({"--force-reconfigure", std::string("--options=") + option}),
          std::string("a forced line that names ") + option);
    // Under the scoreboard layout's variable, which the window sets for every native launch at a directory the
    // desktop makes for it: kept on a line that calibrates too (unit 30d), so the window's line of a game it
    // has still to calibrate is opened with it, the panorama's and Program's.
    {
      const fs::path frames = games.parent_path() / "window-calibration-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      opened(
          with(
              {"--force-reconfigure",
               "--output-label=",
               "--options=stitching.sync_method=audio",
               "--options=pipeline.hmstitcher.properties.high-bit-depth=auto"}),
          "a forced line with the window's settings under the layout's variable");
      opened(
          {"p",
           "-g",
           "saved",
           "--enable-sources=URI-MULTIPLE",
           "--enable-sinks=FAKE",
           "--force-reconfigure",
           "--output-label=",
           "--options=stitching.sync_method=audio",
           "--options=pipeline.hmstitcher.properties.high-bit-depth=auto"},
          "Program's forced line with the window's settings under the layout's variable");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    }
    // The window names the outputs' label on every line, by a word the parser makes the key of
    // (`--output-label=`, also with no text): open on a line that calibrates, and read by the label's own
    // normalizer where an option gives the key as it stands.
    opened(with({"--force-reconfigure", "--output-label="}), "a forced line with the window's word of no label");
    opened(with({"--force-reconfigure", "--output-label=first period"}), "a forced line under a label");
    refused_for(
        with({"--force-reconfigure", "--options=output.label=p/1"}),
        "calibrating with a setting that does not read: Output label accepts only ASCII letters, numbers, spaces, "
        "hyphens and underscores",
        "a forced line whose label, by an option, is none");
    // A memory profile that is none is asked of every playback's line ahead of the tables (unit 31h), and is
    // refused there in that unit's form of words; the window's table's reader of the profile stands behind it.
    not_taken(
        with({"--force-reconfigure", "--options=runtime.gpu_memory_profile=tiny"}),
        "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard (got 'tiny'))",
        "write auto, low or standard",
        "a forced line under a memory profile that is none");
    // Two values the window's table opens that the application's own parsers refuse once the game is written
    // (unit 30i): the other backend's compiled detector by a path the detector's parser does not resolve, and
    // the game's name in the play tracker's database with a character the parser of the play tracker's private
    // properties refuses, on a launch that records nothing. Each is refused before the claim, in the parser's
    // words; where a recording is made the launcher's resolver refuses the name first, in its own.
    {
      const auto program_with_option = [](const std::string& option, bool forced) {
        std::vector<std::string> line{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
        if (forced)
          line.push_back("--force-reconfigure");
        line.push_back("--options=" + option);
        return line;
      };
      const std::string engine = "pipeline.primary-gie.model-engine-file";
      const std::string name = "pipeline.ds-playtracker.private-properties.telemetry-game-id";
      const std::string unread = "calibrating with a setting that does not read: ";
      refused_for(
          program_with_option(engine + "=/dev/null/x.engine", true),
          unread + engine +
              " is a path the detector's parser does not resolve (/dev/null/x.engine): Could not parse "
              "model-engine-file in primary-gie",
          "a forced line of Program's whose engine's path does not resolve");
      opened(
          program_with_option(engine + "=/somewhere/model.engine", true),
          "a forced line of Program's whose engine's path is not there");
      refused_for(
          program_with_option(name + "=g;h", true),
          unread + name +
              ": Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch "
              "records nothing, so the play tracker's parser reads the name as it stands)",
          "a forced line of Program's with a game's name the private properties' parser refuses");
      opened(program_with_option(name + "=evening", true), "a forced line of Program's with a plain name");
      {
        std::vector<std::string> recorded = program_with_option(name + "=g;h", true);
        recorded.push_back(
            "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" +
            (games.parent_path() / "window-recordings").string());
        refused_for(
            recorded,
            "a Program launch the AMD launcher refuses: The telemetry game name cannot contain ';', '=' or a NUL: g;h",
            "the same name where the launch records: the launcher's resolver's own refusal, asked first");
      }
      // Program's line of this game without `--force-reconfigure` makes the rink mask the game has not: it
      // calibrates all the same, and is refused as the forced one is.
      refused_for(
          program_with_option(engine + "=/dev/null/x.engine", false),
          unread + engine +
              " is a path the detector's parser does not resolve (/dev/null/x.engine): Could not parse "
              "model-engine-file in primary-gie",
          "the same path on Program's line that makes its mask");
      refused_for(
          program_with_option(name + "=g;h", false),
          unread + name +
              ": Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch "
              "records nothing, so the play tracker's parser reads the name as it stands)",
          "the same name on Program's line that makes its mask");
      // A line that plays is asked the same two: the parsers end it behind the claim all the same. Here the
      // panorama's line; Program's line that plays is asked below, on a game that has its mask.
      const std::string parsers = "a setting the application's parser refuses: ";
      // The panorama's line has no detector's section on, and its play tracker's private properties are parsed
      // all the same.
      opened(with({"--options=" + engine + "=/dev/null/x.engine"}), "the stitched playback with that path");
      refused_for(
          with({"--options=" + name + "=g;h"}),
          parsers + name +
              ": Private plugin property value for 'telemetry-game-id' must not contain '=' or ';' (the launch "
              "records nothing, so the play tracker's parser reads the name as it stands)",
          "the stitched playback with that name");
    }
    {
      // A solve whose matcher's model the stitching library neither has nor names an asset for: DeDoDe with
      // LightGlue, whose model is never fetched. The application would end such a launch behind the forced
      // clean, with the saved calibration gone: refused before the claim, in the library's words. This
      // test's home holds no model.
      for (const char* variable : {"HM_NATIVE_MODEL_DIR", "HM_DEDODE_LIGHTGLUE_ONNX_MODEL"})
        unsetenv(variable);
      const fs::path stored = games.parent_path() / "home" / ".hstream" / "models" /
          "dedode-lightglue-lc4v2-bupright-f8bd053e44d57a77.onnx";
      refused_for(
          with({"--force-reconfigure", "--options=stitching.control_point_matcher=dedode-lightglue"}),
          "calibrating with a matcher whose model is not there: Missing native calibration model " + stored.string() +
              "; export or provide the model locally and set HM_DEDODE_LIGHTGLUE_ONNX_MODEL/HM_NATIVE_MODEL_DIR",
          "a forced line whose matcher's model is neither in the store nor fetched");
    }
    // The table names leaves and closes the values too: a key below one of its keys is no key of it, and
    // each key's value is read as the application reads it before the game is claimed. Three lines that
    // would end behind the game's writes: a table key made a map on a forced line; a filter that is no YAML
    // boolean on a line of another reference; a reference that is no time on a forced line.
    {
      const auto unread = [&](const std::vector<std::string>& line, const std::string& part, const std::string& why) {
        std::optional<int> finished;
        const std::string said = Says(why, [&] { finished = Start(line); });
        Expect(
            finished && *finished == 78 &&
                said.find("calibrating with a setting that does not read: " + part) != std::string::npos,
            why + ": " + said);
      };
      refused_for(
          with({"--force-reconfigure", "--options=pipeline.hmaudio.alsa-dest-device.x=1"}),
          "calibrating: the launch's options or overlay name pipeline.hmaudio.alsa-dest-device.x, and a launch that "
          "calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
          "kWindowCalibrationSettings)",
          "the sound device made a map on a forced line");
      unread(
          with({"--stitch-frame-time=00:00:05", "--options=stitching.control_point_filtering.epipolar_ransac=1"}),
          "Invalid stitching.control_point_filtering: ",
          "a filter spelled 1 on a line of another reference");
      unread(
          with({"--force-reconfigure", "--options=stitching.stitch_frame_time=no-time"}),
          "stitching.stitch_frame_time: ",
          "a reference that is no time on a forced line");
      // A reference that the claim's reader takes as a time and the application's strict one does not: the
      // application would clean, claim a capture bound to five seconds and then end at its strict read.
      for (const char* loose : {"5", "1:30", "00:00:05.5"})
        unread(
            with({"--force-reconfigure", std::string("--options=stitching.stitch_frame_time=") + loose}),
            "Invalid stitching.stitch_frame_time: ",
            std::string("a reference of ") + loose + " on a forced line");
      const fs::path listed = games.parent_path() / "listed.yaml";
      std::ofstream(listed) << "pipeline:\n  hmaudio:\n    alsa-dest-device: [a, b]\n";
      unread(
          with({"--force-reconfigure", "--settings-overlay", listed.string()}),
          "pipeline.hmaudio.alsa-dest-device is a list where the application reads one value",
          "the sound device made a list by the overlay on a forced line");
      // On a line that plays none of it is asked: the same filter is a playback's line's to name.
      opened(
          with({"--options=stitching.control_point_filtering.epipolar_ransac=true"}),
          "a filter by its own name on a line that plays");
    }
    // A LINE'S SINKS AND SOURCES ARE NAMED BY ITS TWO OPTIONS ALONE. The application applies a line's other
    // options after it has switched the pipeline's sinks and sources by those two, so an option that names a
    // sink's or a source's switch or type would make one that nothing here saw: refused by its name on
    // every kind of line, before anything else of the launch is asked.
    {
      const auto named = [](const std::string& who, const std::string& key, const std::string& why) {
        return "a sink or a source that a setting of the launch's own names: the launch's " + who + " " + key +
            ", and a line's sinks and sources are named by --enable-sinks and --enable-sources alone (" + why + ")";
      };
      const std::string after =
          "the application applies an option after it has switched those sections by the two, "
          "so the section would be as the option says";
      const auto line = [](const std::string& sinks, std::vector<std::string> more) {
        std::vector<std::string> words{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks};
        words.insert(words.end(), more.begin(), more.end());
        return words;
      };
      const std::string on = "--options=pipeline.sink5.enable=1";
      const std::string refusal = named("options name", "pipeline.sink5.enable", after);
      refused_for(with({on}), refusal, "an archive switched on beside the stitched playback");
      refused_for(line("FAKE", {on}), refusal, "an archive switched on beside Program into the sink that discards");
      refused_for(line("RENDER", {on}), refusal, "an archive switched on beside Program under a preview");
      refused_for(line("ENCODE_FILE", {on}), refusal, "an archive switched on beside Program's archive");
      refused_for(with({"--force-reconfigure", on}), refusal, "an archive switched on by a forced line");
      refused_for(
          with({"--options=pipeline.sink1.type=3"}),
          named("options name", "pipeline.sink1.type", after),
          "a sink given another type");
      refused_for(
          with({"--options=pipeline.source1.enable=0"}),
          named("options name", "pipeline.source1.enable", after),
          "a camera switched off");
      refused_for(
          line("FAKE", {"--options=pipeline.application.use-nvmultiurisrcbin=1"}),
          named(
              "options name",
              "pipeline.application.use-nvmultiurisrcbin",
              "the setting brings sources of another kind than the recorded cameras"),
          "sources of another kind");
      // By the overlay, which the application applies before it switches the sections: its type of a section
      // decides what the line's two options switch; its switch of a section that has a type is written over.
      const fs::path retyping = games.parent_path() / "retyping.yaml",
                     switching = games.parent_path() / "switching.yaml";
      std::ofstream(retyping) << "pipeline:\n  sink5: {type: 1}\n";
      std::ofstream(switching) << "pipeline:\n  sink5: {enable: 1}\n";
      refused_for(
          with({"--settings-overlay", retyping.string()}),
          named(
              "overlay names",
              "pipeline.sink5.type",
              "the application switches the sections by their types once the overlay is applied, so the line's two "
              "options would switch other sections"),
          "an overlay that gives an archive the type of the sink that discards");
      opened(with({"--settings-overlay", switching.string()}), "an overlay's switch of a sink that has a type");
      // The stitching benchmark's line: the application gives each sink its switch and type itself, and not
      // its sources; a sink's own file by the overlay is loaded before that, and is asked as on any line.
      {
        std::vector<std::string> benchmark = line("FAKE", {"--benchmark-stitching-only", "-t=1"});
        benchmark.push_back(on);
        opened(benchmark, "the stitching benchmark's line with a sink's switch");
        benchmark.back() = "--options=pipeline.source1.enable=0";
        refused_for(
            benchmark,
            named("options name", "pipeline.source1.enable", after),
            "the stitching benchmark's line with a camera switched off");
        const fs::path filed = games.parent_path() / "filed.yaml";
        std::ofstream(filed) << "pipeline:\n  sink0: {config-file: none.yaml}\n";
        benchmark.back() = "--settings-overlay";
        benchmark.push_back(filed.string());
        refused_for(
            benchmark,
            named(
                "overlay names",
                "pipeline.sink0.config-file",
                "the application loads a section's own file once the sections are switched, and it brings sections "
                "of its own"),
            "the stitching benchmark's line with a file of its sink's by the overlay");
      }
      // A key as it is written is not the setting: the resolver's setter and the application's drop an empty
      // component, so each of these is the archive's switch, or the camera's, and is refused as the plain
      // spelling is, on a line that plays.
      for (const char* written : {"pipeline..sink5.enable", ".pipeline.sink5.enable", "pipeline.sink5.enable."})
        refused_for(
            with({std::string("--options=") + written + "=1"}),
            refusal,
            std::string("an archive switched on by the key ") + written);
      for (const char* written : {"pipeline..source1.enable", ".pipeline.source1.enable", "pipeline.source1.enable."})
        refused_for(
            line("FAKE", {std::string("--options=") + written + "=0"}),
            named("options name", "pipeline.source1.enable", after),
            std::string("a camera switched off by the key ") + written);
    }
    // TWO OPTIONS THAT NAME ONE SETTING, or a setting and one below it: the launcher's resolver applies a
    // line's option groups in the line's order and the application every option in the order of its key, so
    // the two could read two documents. On a forced line the sound device made a value by the second group
    // would be a map to the application, whose parser of the section reads a text with no handler, once the
    // forced clean has removed the calibration: refused before the game is claimed, on any line.
    {
      const auto two_orders = [](const std::string& one, const std::string& other) {
        return "options that the two programs apply in two orders: the line's options name " + one + " and " + other +
            ", of which one is the other's setting or a setting below it; the AMD launcher applies a line's option "
            "groups in the line's order and the application applies every option in the order of its key, so the "
            "two would not read one document";
      };
      const std::string device = "pipeline.hmaudio.alsa-dest-device";
      refused_for(
          with({"--force-reconfigure", "--options=" + device + ".x=1", "--options=" + device + "=null"}),
          two_orders(device, device + ".x"),
          "the sound device a map by one group and a value by the next, on a forced line");
      refused_for(
          with({"--options=" + device + ".x=1", "--options=" + device + "=null"}),
          two_orders(device, device + ".x"),
          "the same on a line that plays");
      refused_for(
          with({"--options=telemetry.enabled=0", "--options=telemetry..enabled=1"}),
          two_orders("telemetry..enabled", "telemetry.enabled"),
          "one setting by two spellings");
      opened(
          with({"--options=pipeline.hmaudio.enable=1", "--options=pipeline.hmaudio.enable=0"}),
          "one key twice, written alike: both programs take the later group's");
    }
    opened(
        with({"--force-reconfigure", "--options=telemetry.enabled=0,pipeline.hmplaycropper.show-scoreboard=0"}),
        "a forced line that names keys of the table");
    // The sample application's timed remake, on a line that plays.
    refused_for(
        with({"--options=pipeline.tests.pipeline-recreate-sec=5"}),
        "a pipeline that is made again on a timer (pipeline.tests.pipeline-recreate-sec 5): the application would "
        "destroy its pipeline and make it again while saved plays, which no launch of the one application has done",
        "a line that asks for the timed remake");
    opened(with({"--options=pipeline.tests.pipeline-recreate-sec=0"}), "a timer of nought is none");
    // The stitching benchmark's line is asked of its pipeline as the application's own function leaves it,
    // and that function sets the key to nought itself.
    const std::vector<std::string> benchmark{
        "p",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        "--benchmark-stitching-only",
        "-t=1"};
    {
      std::vector<std::string> timed = benchmark;
      timed.push_back("--options=pipeline.tests.pipeline-recreate-sec=5");
      opened(timed, "the stitching benchmark's line with the timer's key, which the application sets to nought");
    }
    {
      // The benchmark's line names of the calibration only what the benchmark varies (unit 30e): the
      // application's configurator turns down any other setting of it once the game is claimed, and the
      // start-up says that first, in its words. The selection's method is such a setting; the blend is one
      // the benchmark varies.
      std::vector<std::string> selecting = benchmark;
      selecting.push_back("--options=stitching.control_point_selection=legacy");
      refused_for(
          selecting,
          "a launch the application's configurator refuses: The stitching benchmark cannot override a calibration "
          "setting: stitching.control_point_selection",
          "the stitching benchmark's line that names the selection's method");
      std::vector<std::string> blending = benchmark;
      blending.push_back("--options=stitching.blend_mode=alpha");
      opened(blending, "the stitching benchmark's line that names a blend");
      // The desktop's main window's two keys (unit 30h) are settings of the calibration that the benchmark
      // does not vary: on its line each is refused the same way, at the value a line that plays opens it at.
      for (const char* option : {"stitching.sync_method=audio", "pipeline.hmstitcher.properties.high-bit-depth=auto"}) {
        const std::string key = std::string(option).substr(0, std::string(option).find('='));
        std::vector<std::string> named = benchmark;
        named.push_back(std::string("--options=") + option);
        refused_for(
            named,
            "a launch the application's configurator refuses: The stitching benchmark cannot override a "
            "calibration setting: " +
                key,
            "the stitching benchmark's line that names " + key);
        opened(with({std::string("--options=") + option}), "which the stitched playback's line may name: " + key);
      }
      // A game from before the selection's method was recorded: its claim names a matcher and no method. A
      // line that plays is refused for the method its layers resolve, and names the method of then to play
      // it. The stitching benchmark's line is not asked: the configurator writes and reserves nothing there.
      WriteGame(
          game,
          std::string(kCompleteSettings) +
              "    backend_generation:\n"
              "      invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"
              "      control_point_matcher: akaze-hamming\n");
      refused_for(
          with({}),
          "calibrating for a selection's method the saved calibration does not record: the launch asks for the "
          "control points' selection quality-coverage, and the saved calibration of saved was reserved before the "
          "method was recorded, with the control points' selection legacy: the application's configurator would "
          "record the launch's method under that reservation, and the calibration would be made again with it; a "
          "line that names stitching.control_point_selection=legacy plays the saved calibration as it is",
          "a game from before the method was recorded, on a line that names no method");
      opened(
          with({"--options=stitching.control_point_selection=legacy"}),
          "the same game on the line that names the method of then");
      opened(benchmark, "and on the stitching benchmark's line, which is not asked for the method");
      WriteGame(game, kCompleteSettings);
    }
    // The panorama's line and a replay's selection that does not read: the application reads the selection of
    // every line once the game is claimed.
    {
      const std::string why = "the panorama's line with a replay's selection that does not read";
      std::optional<int> finished;
      const std::string said = Says(why, [&] { finished = Start(with({"--options=telemetry.reuse.mode=bogus"})); });
      Expect(
          finished && *finished == 78 &&
              said.find("a launch the application refuses once the game is claimed: ") != std::string::npos,
          why + ": " + said);
    }
    // A prompt's variable on a launch that calibrates (unit 30f). A calibration that has an owner is opened,
    // and a forced line of a game that had one is given a new one, where the two tools an answer can call for
    // are there. A calibration that has none is refused by name: the same game with no saved state. A line
    // that plays is asked neither.
    setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
    opened(with({"--force-reconfigure"}), "a forced line under the leveling's variable, of a game that had an owner");
    opened(with({}), "which a line that plays is not asked about");
    setenv("HM_NONA", "/no/such/tool", 1);
    refused_for(
        with({"--force-reconfigure"}),
        "calibrating with a prompt without Hugin's tools: HM_NONA is not executable: /no/such/tool (an operator's "
        "answer can ask for the crop by the content, or for a geometry the in-process renderer declines, and nona "
        "and enblend render both)",
        "the same line where a tool an answer can call for is not there");
    opened(with({}), "a line that plays is asked for no tool");
    setenv("HM_NONA", "/bin/true", 1);
    // The launch's line reaches the owner's question. A saved calibration under an owner whose status is
    // neither pending nor complete has no owner by itself: a line that is not forced is refused for it, and
    // a forced line, for which the configurator stages a new owner, is not.
    WriteGame(game, replaced("    status: complete\n", "    status: other\n"));
    {
      const std::string why =
          "a line under the leveling's variable, of a saved calibration that is neither pending "
          "nor complete";
      std::optional<int> finished;
      std::string said = Says(why, [&] { finished = Start(with({})); });
      Expect(
          finished && *finished == 78 && said.find("calibrating with a prompt and no owner: ") != std::string::npos,
          why + ": " + said);
      said = Says(why + ", forced", [&] { finished = Start(with({"--force-reconfigure"})); });
      Expect(
          said.find("calibrating with a prompt and no owner") == std::string::npos,
          why + ", forced: the line's new owner opens the owner's question: " + said);
    }
    WriteGame(game, kCompleteSettings);
    {
      const std::string state =
          "hstream_ui:\n  stitching_calibration:\n    status: complete\n"
          "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n";
      std::string unowned = kCompleteSettings;
      const size_t at = unowned.find(state);
      Expect(at != std::string::npos, "the complete settings hold the calibration's saved state");
      if (at != std::string::npos)
        unowned.erase(at, state.size());
      WriteGame(game, unowned);
    }
    refused_for(
        with({"--force-reconfigure"}),
        "calibrating with a prompt and no owner: HSTREAM_RINK_LEVELING_FLOW asks for it, and saved would be "
        "calibrated (--force-reconfigure) under no owner: the solve would end at its prompt with the game written "
        "(Interactive rink leveling requires a reserved stitching calibration generation); the AMD launcher "
        "reserves an owner for every calibration",
        "a forced line under the leveling's variable, of a game with no owner");
    opened(with({}), "and that game is played under the variable");
    unsetenv("HSTREAM_RINK_LEVELING_FLOW");
    opened(with({"--force-reconfigure"}), "the forced line of that game without the variable");
    WriteGame(game, kCompleteSettings);
    // A saved frame plan: a launch that solves on such a game, and a count by the line that is not the
    // plan's number of pairs.
    WriteGame(
        game,
        std::string(kCompleteSettings) + "stitching:\n  calibration_frame_selection: {selected: [a pair, a pair]}\n");
    opened(with({}), "a game that saves a frame plan is played");
    // The fixture's plan is two words and no plan the library parses: a launch that solves is refused for it
    // by the question of the values, which the library's preparation of the choices reads the plan for.
    refused_for(
        with({"--force-reconfigure"}),
        "calibrating with a setting that does not read: Player frame selection: invalid plan YAML: missing required "
        "map field",
        "a forced line on a game whose frame plan does not parse");
    refused_for(
        with({"--options=stitching.calibration_frame_count=3"}),
        "calibrating a game that saves a frame plan: saved saves the frame pairs its calibration is solved from "
        "(stitching.calibration_frame_selection), and the line names 3 frame pairs "
        "(stitching.calibration_frame_count) and the plan holds 2; for another count the application's configurator "
        "removes the plan",
        "a count by the line that is not the plan's");
    opened(with({"--options=stitching.calibration_frame_count=2"}), "the plan's own number by the line");
    // A pending state under its owner whose files are not marked as removed is a solve, whatever its stage:
    // the stitching benchmark's line, which plays a saved calibration, is refused for it; with the mark the
    // panorama's line plays.
    WriteGame(game, replaced("    status: complete\n", "    status: pending\n    stale_from: rink-mask\n"));
    refused_for(
        benchmark,
        "the stitching benchmark of a game that would be calibrated first: saved (the calibration is pending under "
        "its owner and its files are not yet removed (stage rink-mask)): the benchmark plays a saved calibration",
        "the benchmark of a game pending from its mask whose files are not marked as removed");
    WriteGame(
        game,
        replaced(
            "    status: complete\n",
            "    status: pending\n    stale_from: rink-mask\n    artifacts_invalidated: true\n"));
    opened(benchmark, "and of one that is marked: the panorama alone plays");
    // A solve that could not replace the output the game has saved: a game under no owner whose settings
    // name a stitched output and that has none of its mapping files left.
    WriteGame(
        game,
        "game:\n"
        "  videos:\n"
        "    left: [GX010107.MP4, GX020107.MP4]\n"
        "    right: [GX010106.MP4]\n"
        "  stitching:\n"
        "    frame_offsets: {left: 1.062687, right: 0}\n"
        "rink:\n"
        "  stitched_output_generation: an-output\n");
    opened(with({}), "a game under no owner with its files is played");
    for (const char* name : kAlignment)
      if (std::string(name).rfind("mapping_", 0) == 0)
        fs::remove(game / "_hockeymon" / name);
    refused_for(
        with({}),
        "calibrating a game whose saved output the solve could not replace: saved has none of its mapping files "
        "left and its settings still name a stitched output (rink.stitched_output_generation) under no owner: the "
        "application's configurator would make the alignment again with nothing removed (a file of the alignment is "
        "missing), and the rink mask of that alignment could not be published",
        "a game under no owner without its mapping files");
    opened(with({"--force-reconfigure"}), "which a forced line calibrates: its clean removes the saved output");
    WriteGame(game, kCompleteSettings);
  }
  // Parts of the saved state that are of another kind than the one read do not resolve, in the reader's
  // words.
  const auto unresolved = [&](const std::string& settings, const std::string& words, const std::string& why) {
    WriteGame(game, settings);
    refused_for(
        with({"--start-time=1", "-t=0.251"}), "a stitched playback whose settings do not resolve: " + words, why);
  };
  unresolved(
      replaced("  stitching_calibration:\n", "  stitching_calibration: none\n  other:\n"),
      "hstream_ui.stitching_calibration must be a map",
      "a calibration that is no map");
  unresolved(
      "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\nhstream_ui: text\n",
      "hstream_ui must be a map",
      "interface settings that are no map");
  unresolved(
      replaced("status: complete", "status: [complete]"),
      "hstream_ui.stitching_calibration.status must be text",
      "a calibration whose status is a list");
  // The same of Program's line, in its own name.
  refused_for(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"},
      "a Program launch whose settings do not resolve: hstream_ui.stitching_calibration.status must be text",
      "a calibration whose status is a list, on Program's line");
  // An owner the line names for a game whose calibration has none: a game that has no calibration yet.
  WriteGame(game, "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n");
  refused_for(
      with({"--clean-expected-invalidation-id=another"}),
      "a calibration another owner holds: the line names the owner another and the saved calibration of saved has "
      "none (Stitching invalidation was superseded)",
      "an owner named for a game whose calibration has none");
  uncalibrated(
      replaced(
          "invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e",
          "invalidation_id: [8829c680-ca2d-4a48-90ac-4c39669a597e]"),
      "no owner",
      "a calibration whose owner is a list");
  uncalibrated(without("    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"), "no owner", "no owner");
  uncalibrated(
      replaced("invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e", "invalidation_id: ''"),
      "no owner",
      "an empty owner");
  // A view edit (unit 30g): a saved request that does not read is refused by name; a forced line plays no
  // request, which the configurator cancels, and is a forced solve's; a calibration pending from the stage
  // that frames with no request is no launch's.
  WriteGame(game, complete + "    reframe: {requested: true}\n");
  refused_for(
      with({"--start-time=1", "-t=0.251"}),
      "calibrating a game whose view edit is pending: saved saves a request to frame its alignment again "
      "(hstream_ui.stitching_calibration.reframe), and the request does not read: Invalid or unsupported stitching "
      "reframe intent",
      "a saved request that does not read");
  opened(with({"--force-reconfigure"}), "a forced line of a game with a request: the request is cancelled, not played");
  uncalibrated(
      replaced("    status: complete\n", "    status: pending\n    stale_from: canvas\n"),
      "it is pending from the stage that frames, with no request to frame its alignment again",
      "a calibration pending from the stage that frames, with no request");
  calibrated(replaced("    right: [GX010106.MP4]\n", "    right: []\n"), "no right camera");
  calibrated(
      replaced("frame_offsets: {left: 1.062687, right: 0}", "frame_offsets: {left: 1.062687}"),
      "an offset that is not saved");
  unresolved(
      replaced("    right: [GX010106.MP4]\n", "    right: GX010106.MP4\n"),
      "Camera chapters must be a sequence: right",
      "cameras that are no list");
  uncalibrated("not: [a, map", "settings that cannot be read", "settings that are no YAML");
  uncalibrated("- a\n- list\n", "settings that cannot be read", "settings that are no map");
  for (const char* name : kAlignment) {
    WriteGame(game, complete);
    fs::remove(game / "_hockeymon" / name);
    calibrated("(as it is)", std::string("without ") + name);
  }
  // No settings is a new game, which is calibrated. No game is none: refused by name. Settings that are a
  // link, and settings too large to be settings, cannot be read.
  const auto absent = [&](const std::string& why) {
    refused_for(
        with({"--start-time=1", "-t=0.251"}),
        "a game that is not there: saved is no directory under the games' root",
        why);
  };
  WriteGame(game, "");
  calibrated("(as it is)", "a game without settings");
  fs::remove_all(game);
  absent("no game");
  WriteGame(game, "");
  std::ofstream(games / "elsewhere.yaml") << complete;
  fs::create_symlink(games / "elsewhere.yaml", game / "_hockeymon" / "config.yaml");
  uncalibrated("(as it is)", "settings that cannot be read", "settings that are a link");
  WriteGame(game, complete + "# " + std::string(5 * 1024 * 1024, 'x') + "\n");
  uncalibrated("(as it is)", "settings that cannot be read", "settings of five megabytes");
  // The game's root is the application's: the game is looked for under it and nowhere else.
  fs::remove_all(game);
  WriteGame(games.parent_path() / "other-root" / "saved", complete);
  absent("a game that is complete under another root");
  WriteGame(game, complete);
  opened(playback, "the complete game again");
  // Where the variable names no root the root is the account's: `paths.game-root` of its settings, which
  // the start-up reads as the application will. The game is looked for there and nowhere else.
  fs::create_directories(account.parent_path());
  unsetenv("HM_GAME_DIR");
  absent("a game that is under no root the account has");
  std::ofstream(account) << "paths:\n  game-root: " << games.string() << "\n";
  opened(playback, "the game under the root the account's settings name");
  std::ofstream(account) << "paths:\n  game-root: " << (games.parent_path() / "no-root").string() << "\n";
  absent("a game that is not under the account's root");
  // Settings of the account that cannot be read are no reason for another root: the root is the variable's,
  // and the game is found under it. The launch's layers then do not resolve (unit 25), and the line is
  // refused for its settings, in the loader's words, and not for the calibration.
  setenv("HM_GAME_DIR", games.c_str(), 1);
  std::ofstream(account) << "paths: [a, list\n";
  {
    std::optional<int> finished;
    const std::string said = Says("an account whose settings cannot be read", [&] { finished = Start(playback); });
    const std::string begins =
        "The AMD application does not yet support a stitched playback whose settings do not resolve: Failed to "
        "load user config " +
        account.string() + ": ";
    Expect(
        finished && *finished == 78 && said.rfind(begins, 0) == 0,
        "an account whose settings cannot be read, and the variable's root: refused for its settings: " + said);
  }
  fs::remove(account);
  opened(playback, "the complete game once more");
}

// ---- The player scan's lines (unit 31f) ----

// The saved game as Program plays it: its calibration complete under an owner, its rink mask with the frame
// the mask was made from, a record of its maps that reads, and its scoreboard switched off; and `more`
// settings of its own.
void WriteMaskedGame(const fs::path& game, const std::string& more = "") {
  WriteGame(
      game,
      std::string(kCompleteSettings) +
          "    rink_mask_status: complete\n"
          "rink:\n" +
          std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n" + more);
  std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
  std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\n";
}

// What the start-up makes of the lines of Stitching Experiments' player scan, and of the lines a side could
// take for one. Asked after TheLaunchTheStartUpOpens, in the environment it leaves.
void ThePlayerScansLines(const fs::path& games) {
  const fs::path game = games / "saved";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  const auto with = [](std::vector<std::string> line, const std::vector<std::string>& more) {
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  const auto refused_for = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": " + said);
  };

  // HOW A SIDE KNOWS A SCAN'S GRAPH, AND THAT NO OTHER LINE COMES TO ONE. The sides take a graph for a
  // scan's by its pipeline (the detector and the mask on, the mask required, neither the tracker, the play
  // tracker nor the cropper, one sink that discards: WhatTheBuilderRefuses has the rows), and such a graph
  // says neither of the run's records. Program's line is the one line that has the detector and the mask
  // on, and the start-up opens it only with each of Program's stages: the AMD launcher's admission, which
  // it asks, wants every one of them, whichever layer switched one off. So no line of Program's comes to
  // the mark, by its options or by the game's own settings; and the mask's own key by itself is no scan.
  WriteMaskedGame(game);
  opened(program, "Program of a game that has its mask");
  const std::string admission = "what the AMD launcher's admission refuses: AMD Program currently requires ";
  const std::vector<std::string> marks{
      "--options=pipeline.tracker.enable=0",
      "--options=pipeline.ds-playtracker.enable=0",
      "--options=pipeline.hmplaycropper.enable=0",
      "--options=pipeline.ds-fieldmask.require-existing-mask=1"};
  refused_for(with(program, marks), admission + "pipeline.tracker.enable=1", "Program's line with a scan's marks");
  for (const char* stage : {"tracker", "ds-playtracker", "hmplaycropper"})
    refused_for(
        with(program, {std::string("--options=pipeline.") + stage + ".enable=0"}),
        admission + "pipeline." + stage + ".enable=1",
        std::string("Program's line without its ") + stage);
  opened(
      with(program, {"--options=pipeline.ds-fieldmask.require-existing-mask=1"}),
      "Program's line that requires the saved mask, with each of its stages");
  WriteMaskedGame(
      game,
      "pipeline:\n"
      "  tracker: {enable: 0}\n"
      "  ds-playtracker: {enable: 0}\n"
      "  hmplaycropper: {enable: 0}\n"
      "  ds-fieldmask: {require-existing-mask: 1}\n");
  refused_for(
      program, admission + "pipeline.tracker.enable=1", "Program of a game whose own settings hold a scan's marks");
  WriteMaskedGame(game);
  opened(program, "and of the same game without them");

  // THE SCAN'S LINE (ScanLaunch.h): the report, both numbers, the search's seconds and where the scan starts,
  // on a line that is otherwise Program's into the sink that discards. The game is one Program's line plays
  // without calibrating: the line goes on, from a place in the recording and as the desktop writes it, which
  // wraps from a calibration reference to Playback start.
  const std::string report = (games.parent_path() / "scan.yaml").string();
  const std::vector<std::string> scan{
      "p",
      "-g",
      "saved",
      "--enable-sources=URI-MULTIPLE",
      "--enable-sinks=FAKE",
      "--stitching-player-scan-output=" + report,
      "--stitching-player-scan-interval-ms=500",
      "--stitching-player-scan-frame-count=2",
      "-t=4"};
  const std::vector<std::string> starts{"--start-time=60"};
  const std::vector<std::string> wraps{
      "--stitching-player-scan-reference=-00:00:02", "--stitching-player-scan-playback-start=00:01:00"};
  // Refused as a launch: by the form of the line the start-up names, or by the words of the whole line
  // (RefusedAsALaunch); the status is 78.
  const auto no_line = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == RefusedAsALaunch(line), why + ": " + said);
  };
  const auto without = [](const std::vector<std::string>& line, const std::string& begins) {
    std::vector<std::string> kept;
    for (const std::string& word : line)
      if (word.rfind(begins, 0) != 0)
        kept.push_back(word);
    return kept;
  };
  opened(with(scan, starts), "a scan from where its line starts");
  Expect(
      !hm::application::amd::ahead::KeptPlays(),
      "a player scan keeps no start: no reader is begun ahead for it (unit 24c)");
  opened(with(scan, wraps), "the desktop's scan, which wraps from a reference to Playback start");
  // What the desktop puts on its scan's line beside: the mux's settings and the stitcher's show in one group,
  // and the control points' selection, here the one the saved calibration was made with.
  const std::vector<std::string> desktops{
      "--options=pipeline.streammux.batch-size=2,pipeline.streammux.sync-inputs=0,"
      "pipeline.streammux.batched-push-timeout=40000,pipeline.streammux.frame-num-reset-on-stream-reset=0,"
      "pipeline.streammux.frame-num-reset-on-eos=0,pipeline.hmstitcher.show=0",
      "--options=stitching.control_point_selection=legacy"};
  opened(with(with(scan, wraps), desktops), "the desktop's scan with the settings it names");
  opened(
      with(with(scan, starts), {"--options=telemetry.reuse.mode=detections"}), "a scan whose settings select a replay");
  // The main window's two settings of the calibration on a scan's line (unit 30h, WindowLine.h): a scan's line
  // names what a line that plays may, and each of the two is held on it as on a line that plays.
  opened(
      with(with(scan, starts), {"--options=stitching.sync_method=audio"}),
      "a scan that names the method its game is saved with");
  refused_for(
      with(with(scan, starts), {"--options=stitching.sync_method=imu"}),
      "synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=imu, and the "
      "settings of saved under the launch's own give audio; for another method than a game's cameras were "
      "synchronized with the application's configurator can drop the game's saved camera roles and offsets and "
      "synchronize the cameras again, which a line that plays does not",
      "a scan that names another method");
  opened(
      with(with(scan, starts), {"--options=pipeline.hmstitcher.properties.high-bit-depth=auto"}),
      "a scan that names the precision's own mode");
  // Eight bits by the line's own word is held to the frame the game's mask keeps, as ten bits is (unit 30k),
  // and this game's kept frame does not read.
  refused_for(
      with(with(scan, starts), {"--options=pipeline.hmstitcher.properties.high-bit-depth=0"}),
      "making the rink mask again at another precision: the launch's options or overlay name "
      "pipeline.hmstitcher.properties.high-bit-depth=0, and the frame the rink mask of saved keeps does not read "
      "(Rink-mask input manifest differs from its reference)",
      "a scan at eight bits by the line's word, over a kept frame that does not read");
  Expect(!fs::exists(report), "the start-up writes no report");

  // No line: a scan the two programs would read as two (a number the line leaves out), one that does not
  // say where it starts or says it twice, and what no scan's line holds.
  no_line(with(without(scan, "--stitching-player-scan-interval-ms"), starts), "a scan that names no interval");
  no_line(with(without(scan, "--stitching-player-scan-frame-count"), starts), "a scan that names no count");
  no_line(scan, "a scan that does not say where it starts");
  no_line(with(with(scan, starts), wraps), "a scan that says where it starts twice");
  no_line(with(with(scan, starts), {"--label=x"}), "a scan with a label");
  no_line(with(with(scan, starts), {"--progress-ui"}), "a scan with the progress screen");
  no_line(with(without(scan, "--stitching-player-scan-output"), starts), "a scan's numbers without its report");
  no_line(with(without(scan, "-t="), starts), "a scan without its search's seconds");
  no_line(with(with(scan, starts), {"--stitching-calibration-only"}), "a scan with the stage's flag");
  {
    std::vector<std::string> archived = with(without(scan, "--enable-sinks"), starts);
    archived.push_back("--enable-sinks=ENCODE_FILE");
    no_line(archived, "a scan into an archive");
  }
  // A scan's two numbers are plain decimal digits: the launcher's table reads `0500` as 500 and the
  // application's, which reads a number in the base it is spelled in, as 320, so such a line would be two
  // scans. The same number in plain digits, as a word of its own, is the line.
  no_line(
      with(
          with(without(scan, "--stitching-player-scan-interval-ms"), starts),
          {"--stitching-player-scan-interval-ms=0500"}),
      "a scan whose interval is written 0500");
  no_line(
      with(
          with(without(scan, "--stitching-player-scan-frame-count"), starts),
          {"--stitching-player-scan-frame-count=02"}),
      "a scan whose count is written 02");
  no_line(
      with(
          with(without(scan, "--stitching-player-scan-interval-ms"), starts),
          {"--stitching-player-scan-interval-ms=0x1f4"}),
      "a scan whose interval is written in hexadecimal");
  opened(
      with(
          with(without(scan, "--stitching-player-scan-interval-ms"), starts),
          {"--stitching-player-scan-interval-ms", "500"}),
      "a scan whose interval is the next word, in plain digits");
  // A scan is no managed run, and leaves no picture for the scoreboard's layout.
  for (const char* variable : {"HSTREAM_JOB_MANIFEST", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"}) {
    setenv(variable, "/somewhere", 1);
    no_line(with(scan, starts), std::string("a scan under ") + variable);
    unsetenv(variable);
  }
  // The layout's variable is kept on a playback's line where it names a directory (unit 30d); a scan's line
  // with it is no line all the same: no scan has been played with it.
  {
    const std::string frames = (games / "frames-of-a-scan").string();
    fs::create_directories(frames);
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    opened(program, "Program's line with the layout's variable, a directory");
    no_line(with(scan, starts), "a scan with the layout's variable, a directory");
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  }
  // A SCAN'S GRAPH HAS NO CROPPER: what Program's line is asked of a scoreboard whose corners nobody has
  // chosen (unit 30d), a page its selector could not serve among it, is not asked of a scan of the same
  // game, which draws no board and asks for no corners.
  {
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: null}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
    refused_for(
        program,
        "a launch that would end at its first picture: the launch draws or reads a scoreboard, saved has no corners "
        "for it, and the scoreboard's selection would end there (HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or "
        "0.0.0.0)",
        "Program of a game without corners, under a bind host the selector turns down");
    opened(with(scan, starts), "a scan of that game, whose graph has no cropper to ask");
    unsetenv("HM_SCOREBOARD_BIND_HOST");
    WriteMaskedGame(game);
  }

  // THE CALIBRATION'S THREE VARIABLES are not asked of a scan's line: the application takes them out of its
  // environment before anything reads them. Another calibration's run in the environment, with no owner on
  // the line, is no line for Program and changes nothing for a scan.
  setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
  setenv("HSTREAM_CALIBRATION_START_STAGE", "features", 1);
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "another-calibration-run", 1);
  opened(with(scan, starts), "a scan under another calibration's environment");
  opened(with(scan, wraps), "the desktop's scan under another calibration's environment");
  no_line(program, "Program's line under another calibration's owner");
  setenv("HSTREAM_CALIBRATION_PENDING", "soon", 1);
  opened(with(scan, starts), "a scan under a completion's variable that is no switch");
  for (const char* variable :
       {"HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_CALIBRATION_INVALIDATION_ID"})
    unsetenv(variable);

  // A GAME THAT WOULD BE CALIBRATED FIRST is not scanned: by the game's name, in the application's own
  // sentence, for what the start-up sees of Program's line of the same game, and for saved maps of another
  // canvas than the launch asks for. Program's line of each of these games goes on: the application
  // calibrates it (unit 30a).
  const std::string first = "a player scan of a game that would be calibrated first: saved (";
  const std::string sentence = "): Player frame scanning requires a completed baseline calibration";
  const std::string no_board = "rink:\n  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
  WriteGame(game, std::string(kCompleteSettings) + no_board);
  refused_for(with(scan, starts), first + "no saved rink mask" + sentence, "a scan of a game without its rink mask");
  opened(program, "Program's line of that game makes the mask");
  WriteGame(game, "");
  refused_for(with(scan, wraps), first + "no saved cameras" + sentence, "a scan of a new game");
  {
    std::string pending = kCompleteSettings;
    pending.replace(pending.find("status: complete"), 16, "status: pending");
    WriteGame(game, pending + no_board);
    refused_for(
        with(scan, starts),
        first + "the calibration is pending under its owner and its files are not yet removed (stage input)" + sentence,
        "a scan of a game whose calibration is pending");
  }
  WriteMaskedGame(game);
  refused_for(
      with(with(scan, starts), {"--options=stitching.max_output_width=1536"}),
      first + "the saved maps are of another canvas width than the launch asks for" + sentence,
      "a scan at another canvas than the saved maps'");
  opened(
      with(with(scan, starts), {"--options=stitching.max_output_width=0"}), "a scan that names the maps' own canvas");

  // WHAT A SCAN'S LINE NAMES: what a line that plays may, and the two keys the desktop puts there.
  const std::string naming = "calibrating: the launch's options or overlay name ";
  refused_for(
      with(with(scan, starts), {"--options=stitching.projection=cylindrical"}),
      naming +
          "stitching.projection, a setting the stitching's calibration of saved is made from, and a scan's line "
          "names only those a line that plays may, the stitcher's show and the control points' selection",
      "a scan that names the projection");
  refused_for(
      with(with(scan, starts), {"--options=stitching.control_point_selection=quality-coverage"}),
      naming +
          "stitching.control_point_selection as quality-coverage, and the saved calibration of saved was made "
          "with legacy",
      "a scan that names another selection than the saved calibration's");
  // The two keys are of the table a line that plays names too (unit 30e): Program's line names the stitcher's
  // show at the desktop's value, and the selection, which this game records no reserved choice for.
  for (const char* option : {"pipeline.hmstitcher.show=0", "stitching.control_point_selection=legacy"}) {
    const std::string key = std::string(option).substr(0, std::string(option).find('='));
    opened(with(program, {std::string("--options=") + option}), "Program's line that names " + key);
  }

  // THE MODEL CACHE names what a scan's report says was compiled: a launch whose settings turn it off is
  // refused in the AMD launcher's sentence.
  refused_for(
      with(with(scan, starts), {"--options=runtime.amd.model_cache.enable=false"}),
      "a player scan the AMD launcher refuses: A player scan identifies its detector by the compiled model's "
      "cache key: enable runtime.amd.model_cache",
      "a scan whose settings turn the model cache off");

  // THE STITCHED OUTPUT MAY BE TURNED (unit 31h). A scan reads the saved rink mask, which is of the output the
  // game has saved, and a scan at that output's rotation is scanned, whichever layer names the rotation: the
  // game's own settings, as a game whose saved output is turned has them, or an option. The one application
  // plays a turned output (unit 30c): Program's line of such a game, at the game's own rotation, goes on, and
  // so does the panorama's. A launch of another rotation than the saved output's turns it, which drops the
  // saved mask once the game is claimed: a scan of such a launch is refused before the claim as one of a
  // game that would be calibrated first, with the two angles.
  {
    const auto writes_first =
        [&](const std::vector<std::string>& line, const std::string& angles, const std::string& why) {
          std::optional<int> finished;
          const std::string said = Says(why, [&] { finished = Start(line); });
          Expect(
              finished && *finished == 78 &&
                  said.find("a player scan of a game that would be calibrated first: saved (") != std::string::npos &&
                  said.find(angles) != std::string::npos && said.find("a turned stitched output") == std::string::npos,
              why + " is one of a game that would be calibrated first: " + said);
        };
    WriteMaskedGame(
        game, "stitching: {post_stitch_rotate_degrees: 17.3, generated_field_mask_post_stitch_rotate_degrees: 17.3}\n");
    opened(with(scan, starts), "a scan of a game whose saved output is turned, at the game's own rotation");
    opened(with(with(scan, wraps), desktops), "the desktop's scan of that game");
    opened(
        with(with(scan, starts), {"--options=stitching.post_stitch_rotate_degrees=17.3"}),
        "a scan of that game whose option names the game's own rotation");
    opened(program, "Program of that game, at the game's own rotation, which the launcher's admission refuses");
    opened(
        {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"},
        "the panorama's line of that game, at the game's own rotation");
    // At nought, by an option: the launch would turn the saved output back and make its mask again.
    writes_first(
        with(with(scan, starts), {"--options=stitching.post_stitch_rotate_degrees=0"}),
        "the launch's stitched output is rotated by 0",
        "a scan at nought of a game whose saved output is turned");
    // At another angle than the saved output's.
    writes_first(
        with(with(scan, starts), {"--options=stitching.post_stitch_rotate_degrees=2.5"}),
        "the launch's stitched output is rotated by 2.5",
        "a scan at another rotation than the saved output's");
    // A game whose saved output is not turned: a scan at a rotation would turn it.
    WriteMaskedGame(game);
    writes_first(
        with(with(scan, starts), {"--options=stitching.post_stitch_rotate_degrees=1.5"}),
        "the launch's stitched output is rotated by 1.5",
        "a scan whose option turns the stitched output of a game that is not turned");
    // An angle six digits do not hold is refused on a scan's line as on every line (unit 30c).
    {
      std::optional<int> finished;
      const std::string said = Says("a scan at an angle of more than six digits", [&] {
        finished = Start(with(with(scan, starts), {"--options=stitching.post_stitch_rotate_degrees=12.345678"}));
      });
      Expect(
          finished && *finished == 78 &&
              said.find("turning the stitched output by an angle of more than six digits") != std::string::npos,
          "a scan at an angle of more than six digits is refused by the angle's name: " + said);
    }
    // A nought is no rotation, however it is written.
    for (const char* nought : {"0", "-0.0"})
      opened(
          with(with(scan, starts), {std::string("--options=stitching.post_stitch_rotate_degrees=") + nought}),
          std::string("a scan whose option names the rotation ") + nought);
  }

  // WHAT THE TWO PROGRAMS READ IN TWO PLACES is refused by the key's name: the field mask's ratios by the
  // mask's own section, where the launcher's scan reads `ice_boundaries` alone, and the detector's component
  // by its section, where the launcher's reads the inference file's. Named by the canonical key a ratio is
  // one place to both, and the line goes on.
  for (const hm::application::amd::scan::ReadInTwoPlaces& setting : hm::application::amd::scan::kReadInTwoPlaces) {
    const std::string key = setting.key;
    const std::string value = key.find("gie-unique-id") != key.npos ? "7" : "-0.2";
    refused_for(
        with(with(scan, starts), {"--options=" + key + "=" + value}),
        "a player scan whose settings name " + key + ", which the two AMD programs read in two places: " + setting.why,
        "a scan whose option names " + key);
  }
  WriteMaskedGame(game, "pipeline:\n  primary-gie: {gie-unique-id: 7}\n");
  refused_for(
      with(scan, wraps),
      "a player scan whose settings name pipeline.primary-gie.gie-unique-id, which the two AMD programs read in two "
      "places: the application's detector takes the component its section names and the AMD launcher's scan the "
      "inference file's",
      "a scan of a game whose own settings name the detector's component");
  WriteMaskedGame(game);
  opened(
      with(with(scan, starts), {"--options=ice_boundaries.raise_bbox_center_by_height_ratio=-0.2"}),
      "a scan that names the mask's ratio by the canonical key");

  // NONE OF PROGRAM'S QUESTIONS IS ASKED OF A SCAN'S LINE. A game whose own settings plan a camera over a
  // recording is one Program's line is refused for without the replay of tracks; a scan runs the detector
  // itself and has no play tracker, and its line goes on.
  WriteMaskedGame(game, "  camera: {look_ahead: {enabled: true}}\n");
  refused_for(
      program,
      "a camera planned over a recording: rink.camera.look_ahead.enabled plans the camera over a recorded run: record "
      "the game's telemetry, then set telemetry.reuse.mode to tracks and select that recording",
      "Program of a game whose settings plan a camera, without a replay of tracks");
  opened(with(scan, starts), "a scan of that game, which is asked none of Program's questions");
  opened(with(with(scan, wraps), desktops), "and the desktop's scan of it");
  WriteMaskedGame(game);

  // THE SHAPING IS THE APPLICATION'S: a sink's switch and the timed remake are written by its function for a
  // scan after everything of the launch, so a scan's line that names one goes on; a source's switch is no
  // shaping's and is refused as on any line.
  opened(with(with(scan, starts), {"--options=pipeline.sink5.enable=1"}), "a scan that switches an archive's sink on");
  opened(
      with(with(scan, starts), {"--options=pipeline.tests.pipeline-recreate-sec=5"}),
      "a scan that asks for a timed remake");
  {
    std::optional<int> finished;
    const std::string said = Says("a scan that switches a source off", [&] {
      finished = Start(with(with(scan, starts), {"--options=pipeline.source0.enable=0"}));
    });
    Expect(
        finished && *finished == 78 &&
            said.find("a sink or a source that a setting of the launch's own names") != std::string::npos,
        "a scan that switches a source off is refused for it: " + said);
  }
  WriteMaskedGame(game);
  opened(with(scan, starts), "the scan of the game as it was");

  // THE MATERIALIZATION'S LINE (ScanLaunch.h): the panorama's line of a calibration under its owner, with
  // `--stitching-materialize-selected-frames`. Its game is a candidate as a batch of Stitching Experiments
  // stages one: pending under its owner, with the frame plan a scan selected and no frames retained yet.
  // The line retains them and solves nothing, and for it alone a game that saves such a plan is opened.
  const std::string owner = "8829c680-ca2d-4a48-90ac-4c39669a597e";
  // `clock` is the scan clock the candidate's plan names: the wrapped scan's, as every scan of the present
  // desktop leaves, or with null none, as a scan from a start time leaves. `anchor` is where the plan says
  // its scan began, in nanoseconds as a scan writes it.
  const auto candidate = [&](const std::function<void(YAML::Node)>& change = {},
                             const char* clock = hm::application::amd::scan::kWrappedScanClock,
                             const char* anchor = "5000000000") {
    WriteGame(game, "");
    // The two files the plan binds its pairs to: files that hold a word, outside the game, whose own
    // chapters are not there, as in every game of these rows (a chapter that is not there says nothing
    // where the start-up asks for its header).
    const fs::path bound = games.parent_path() / "bound";
    fs::create_directories(bound);
    for (const char* chapter : {"left.mp4", "right.mp4"})
      std::ofstream(bound / chapter) << "camera";
    YAML::Node saved = YAML::Load(kCompleteSettings);
    YAML::Node state = saved["hstream_ui"]["stitching_calibration"];
    state["status"] = "pending";
    state["stale_from"] = "features";
    state["frame_count"] = 1;
    hm::stitching::PlayerFrameSelectionPlan plan;
    plan.settings.frame_count = 1;
    for (const char* key :
         {"source_context",
          "baseline_generation",
          "output_generation",
          "detector_identity",
          "rink_mask_sha256",
          "rink_mask_revision",
          "fieldmask_settings",
          "output_rotation_degrees"})
      plan.context[key] = "fixture";
    plan.context["decode_anchor_ns"] = anchor;
    if (clock) {
      plan.context["scan_clock"] = clock;
      plan.context["scan_reference_ns"] = "5000000000";
      plan.context["scan_recording_duration_ns"] = "600000000000";
      plan.context["scan_playback_start_ns"] = "0";
    }
    hm::stitching::PlayerFrameObservation pair;
    for (size_t camera = 0; camera < 2; ++camera) {
      const fs::path chapter = bound / (camera ? "right.mp4" : "left.mp4");
      plan.sources.push_back(hm::stitching::BindPlayerFrameSource(chapter).value());
      pair.pair.cameras[camera] = {chapter.string(), 0};
    }
    plan.selected.push_back(pair);
    plan.fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(plan).value();
    saved["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
    // The candidate's own reference, which is the plan's and the one its line names.
    saved["stitching"]["stitch_frame_time"] = "00:00:05";
    if (change)
      change(saved);
    std::ofstream(game / "_hockeymon" / "config.yaml") << saved << '\n';
  };
  const std::vector<std::string> materializes{
      "p",
      "-g",
      "saved",
      "--enable-sources=URI-MULTIPLE",
      "--enable-sinks=FAKE",
      "--stitching-materialize-selected-frames",
      "--clean-expected-invalidation-id=" + owner,
      "--options=pipeline.hmstitcher.calibration-frame-count=1",
      "--stitch-frame-time=00:00:05",
      "-t=1"};
  // The environment of a calibration's run under that owner, as the workflow's task sets it for the line.
  const auto under = [&](const char* environment_owner) {
    setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
    setenv("HSTREAM_CALIBRATION_START_STAGE", "input", 1);
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "1", 1);
    if (environment_owner)
      setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", environment_owner, 1);
    else
      unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  };
  candidate();
  under(owner.c_str());
  opened(
      materializes,
      "the materialization of a candidate that is pending under the line's owner, with the plan of a wrapped scan");
  // THE PLAN'S CLOCK. For the plan of a wrapped scan the stitcher captures one pair and reads the plan's
  // stills from the recordings. For a plan that names no clock, of a scan from a start time, its selector
  // takes the plan's pairs from the stream as they pass (unit 31h): the line is opened where the stream
  // begins at the plan's first pair, which is where the plan's scan began, and refused by name where it
  // would begin anywhere else. A clock the stitcher does not know is refused in the stitcher's sentence.
  candidate({}, nullptr);
  opened(materializes, "the materialization of the plan of a scan from a start time, its anchor on the line");
  {
    const std::string plan =
        "the frame plan saved saves names no scan clock, so the stitcher takes its pairs from the stream as they "
        "pass, from the pair its scan began at (stitching.calibration_frame_selection.context.decode_anchor_ns";
    // The game's own reference is another time than the plan's anchor, and the line names none.
    candidate([](YAML::Node saved) { saved["stitching"]["stitch_frame_time"] = "00:00:06"; }, nullptr);
    refused_for(
        without(materializes, "--stitch-frame-time"),
        "a materialization whose reference is not where its frame plan's scan began: " + plan +
            ", at 5.000 s), and the launch's reference is at 6.000 s (stitching.stitch_frame_time)",
        "a materialization of that plan whose game holds another reference");
    // A scan that began at the recording's beginning, on a line that plays from another place.
    candidate([](YAML::Node saved) { saved["stitching"]["stitch_frame_time"] = "00:00:00"; }, nullptr, "0");
    std::vector<std::string> from_the_beginning = without(materializes, "--stitch-frame-time");
    opened(from_the_beginning, "a materialization of a plan whose scan began at the recording's beginning");
    from_the_beginning.push_back("--start-time=2");
    refused_for(
        from_the_beginning,
        "a materialization whose stream does not begin where its frame plan's scan began: " + plan +
            ", at 0.000 s), and the application begins the graph of a reference of nought where the launch plays "
            "from, at 2.000 s (--start-time)",
        "the same plan on a line that plays from another place");
    // A plan that does not say where its scan began.
    candidate({}, nullptr, "soon");
    refused_for(
        without(materializes, "--stitch-frame-time"),
        "a materialization whose frame plan does not say where its scan began: " + plan +
            ", which is no number of nanoseconds)",
        "a materialization of a plan whose anchor is no number");
  }
  candidate({}, "another-clock");
  refused_for(
      materializes,
      "a materialization the stitcher refuses: Unsupported selected-frame scan clock",
      "a materialization of a plan whose clock the stitcher does not know");
  candidate();
  opened(materializes, "and of the wrapped scan's plan again");
  // A candidate whose cameras stand in directories of their own, with roles nobody chose and no record of
  // what they were inferred from (unit 31h, CameraRoles.h): the application would find its cameras again once
  // it holds the game, and the frame plan names its pairs by the saved synchronization. The line is refused
  // by the game's name, in the second form of words, with what to do instead. The recordings hold a word:
  // the question lists them and reads none.
  {
    const RinkModelOnTheHost model(games.parent_path() / "materialization-models");
    candidate([](YAML::Node saved) {
      saved["game"]["videos"]["left"] = std::vector<std::string>{"cam2/GX010107.MP4"};
      saved["game"]["videos"]["right"] = std::vector<std::string>{"cam1/GX010106.MP4"};
    });
    for (const char* chapter : {"cam2/GX010107.MP4", "cam1/GX010106.MP4"}) {
      fs::create_directories((game / chapter).parent_path());
      std::ofstream(game / chapter) << "recording " << chapter;
    }
    const std::string why = "the materialization of a candidate whose cameras the application would find again";
    const std::string before = Listing(game);
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(materializes); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said ==
            "The AMD application does not take a materialization of a game whose cameras the application would find "
            "again first (saved: the game holds no record of what its cameras' roles were inferred from "
            "(game.stitching.source_identity)): play saved once on the panorama's line or into the sink that "
            "discards: the application then infers the roles, synchronizes the cameras and records what it found "
            "(hm::application::StartUp)\n",
        why + ": " + said);
    Expect(Listing(game) == before, why + ": the game is as it was");
    candidate();
    opened(materializes, "and of the candidate whose cameras stand in its root");
  }
  // The same game on the panorama's line, which would solve from the plan: a line that solves is asked the
  // stitcher's own preconditions for what the game saves (unit 30e), and this plan's context is a fixture's,
  // which the stitching library's reader of a plan's sources refuses.
  {
    std::vector<std::string> solves = without(materializes, "--stitching-materialize-selected-frames");
    solves.push_back("--stitching-calibration-only");
    std::optional<int> finished;
    const std::string said = Says("the solve from a plan", [&] { finished = Start(solves); });
    Expect(
        finished && *finished == 78 &&
            said.find(
                "a solve from a saved frame plan that the stitcher refuses where it starts: saved: Player frame "
                "selection has an invalid source context") != std::string::npos,
        "the panorama's line of the same candidate, which would solve from the plan, is refused for the plan: " + said);
  }
  // The stitcher takes the calibration's owner from the environment and the application from the line.
  under(nullptr);
  refused_for(
      materializes,
      "a materialization whose owner the stitcher and the application read differently: the stitcher takes "
      "HSTREAM_CALIBRATION_INVALIDATION_ID of the environment, which is not set, and the application the line's "
      "--clean-expected-invalidation-id, which is " +
          owner,
      "a materialization with no owner in the environment");
  under("another-calibration-run");
  no_line(materializes, "a materialization under another owner's environment");
  under(owner.c_str());
  // The stitcher's own preconditions, each in its sentence, before the game is claimed.
  const std::string stitcher = "a materialization the stitcher refuses: ";
  candidate([](YAML::Node saved) { saved["stitching"].remove("calibration_frame_selection"); });
  refused_for(
      materializes,
      stitcher + "Selected-frame materialization requires a frozen frame plan",
      "a materialization of a game that saves no frame plan");
  candidate([](YAML::Node saved) { saved["hstream_ui"]["stitching_calibration"]["status"] = "complete"; });
  refused_for(
      materializes,
      stitcher + "Stitching invalidation was superseded",
      "a materialization of a game whose calibration is complete");
  candidate([](YAML::Node saved) { saved["hstream_ui"]["stitching_calibration"]["reframe"]["status"] = "pending"; });
  refused_for(
      materializes,
      stitcher + "Selected-frame materialization requires a pending one-pass selection",
      "a materialization of a game whose view edit is pending");
  // The plan's count, as the line names it, and its reference.
  candidate();
  {
    std::vector<std::string> counted = without(materializes, "--options=pipeline.hmstitcher.calibration-frame-count");
    refused_for(
        counted,
        "a materialization whose frame count the line does not name: it names the number of pairs of the frame plan "
        "saved saves (pipeline.hmstitcher.calibration-frame-count)",
        "a materialization that names no count");
    counted.push_back("--options=pipeline.hmstitcher.calibration-frame-count=2");
    refused_for(
        counted,
        "calibrating: the line's frame count is 2 (pipeline.hmstitcher.calibration-frame-count) and the frame plan "
        "saved saves has 1 pairs: the application's configurator would replace the plan and delete the "
        "calibration's files",
        "a materialization with another count than the plan's");
  }
  // And what no materialization's line holds.
  no_line(with(materializes, {"--label=x"}), "a materialization with a label");
  no_line(with(materializes, {"--progress-ui"}), "a materialization with the progress screen");
  // The two words of the workflow task's line that this line does not hold (ExperimentTaskRuntime.cpp): the
  // device by NVIDIA's option, which no line the start-up opens names, and the control points' selection,
  // which a line that solves names by the calibration's table (unit 30e) and this line, which solves nothing,
  // does not: no launch has retained a plan's frames with the key named.
  no_line(with(materializes, {"--gpu-id=0"}), "a materialization with NVIDIA's option for the device");
  // A setting the line may not name is refused by its name: the selection by the line's own rule, any other
  // as one the calibration's table does not open. A sink's switch and the timed remake among them: the
  // application's function for a materialization writes both after the options, as a scan's does, so neither
  // is refused as a sink the line names or as a remake on a timer.
  for (const char* setting :
       {"stitching.control_point_selection=quality-coverage",
        "pipeline.sink5.enable=1",
        "pipeline.tests.pipeline-recreate-sec=5"}) {
    const std::string key(setting, std::strchr(setting, '=') - setting);
    const std::string why = "a materialization that names " + key;
    std::optional<int> finished;
    const std::string said =
        Says(why, [&] { finished = Start(with(materializes, {std::string("--options=") + setting})); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said.find("calibrating: the launch's options or overlay name " + key + ",") != std::string::npos,
        why + ": " + said);
  }
  for (const char* variable :
       {"HSTREAM_CALIBRATION_PENDING",
        "HSTREAM_CALIBRATION_START_STAGE",
        "HSTREAM_CALIBRATION_INVALIDATION_ID",
        "HM_STITCH_CALIBRATION_FRAME_COUNT"})
    unsetenv(variable);
  WriteMaskedGame(game);
  opened(program, "Program of the game as it was");
}

// ---- A view framed again, through the whole start-up (unit 30g) ----

// The game of ThePlayerScansLines with the solve's two numbers and, under the owner its state names, the claim
// of its solve, which names the control points' selection: a calibration the configurator frames again for
// another canvas width (ViewEditLaunch.h); `state`, where it is given, in the place of the calibration's
// status, owner and claim, and `more` settings of the game's own.
void WriteFramedGame(const fs::path& game, const std::string& more = "", const std::string& state = "") {
  const std::string head =
      "game:\n"
      "  videos:\n"
      "    left: [GX010107.MP4, GX020107.MP4]\n"
      "    right: [GX010106.MP4]\n"
      "  stitching:\n"
      "    frame_offsets: {left: 1.062687, right: 0}\n"
      "hstream_ui:\n"
      "  stitching_calibration:\n";
  WriteGame(
      game,
      head +
          (state.empty() ? std::string(
                               "    status: complete\n"
                               "    invalidation_id: solve\n"
                               "    backend_generation: {invalidation_id: solve, control_point_selection: "
                               "quality-coverage}\n")
                         : state) +
          "    rink_mask_status: complete\n"
          "    control_points: 1500\n"
          "    frame_count: 1\n"
          "rink:\n" +
          std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n" + more);
  std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
  std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\n";
}

// What the start-up makes of a launch it sees frame a saved alignment again: opened with the board switched
// off, into the sink that discards, under an archive and in a managed run (unit 30g's second part: the view
// is framed in passes of its own before the graph that writes), and refused by name on a launch that turns
// the saved output, with a camera framed by the rink map, before a board without corners, for a switch of
// the stitching library's it does not know, and for a frame plan the game does not keep; and of a saved
// request, the line that names the request's own width. Asked after ThePlayerScansLines, in the environment
// it leaves.
void TheViewFramedAgain(const fs::path& games) {
  const fs::path game = games / "saved";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  const auto with = [](std::vector<std::string> line, const std::vector<std::string>& more) {
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  const auto refused_for = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": " + said);
  };
  const std::string narrower = "--options=stitching.max_output_width=1536";
  const std::string undrawn = "--options=pipeline.hmplaycropper.show-scoreboard=0";
  const std::string seen = "a view edit the configurator stages: the width limit: the launch's 1536, the layers' 0";
  const std::string again = "saved would be framed again (" + seen + ")";

  // SEEN AND OPENED: another width by the line, on Program's line with its board switched off and on the
  // panorama's; and the game is as it was.
  WriteFramedGame(game);
  {
    const std::string listed = Listing(game);
    opened(with(program, {narrower, undrawn}), "a view edit by the line's width, Program's board switched off");
    opened(with(program, {narrower, "--stitching-calibration-only"}), "a view edit on the panorama's line");
    // With the settings the desktop's main window writes on a line (unit 30i, WindowCalibration.h). A launch
    // that frames a view again is one the start-up sees calibrate, so the window's table is asked of it as of
    // any such launch: its keys are open on the window's two lines, its constant at the one value the window
    // writes, and the cameras' offsets are kept, so the method the line names is the one the launch resolves
    // without its word.
    const std::vector<std::string> by_the_window{
        "--output-label=",
        "--options=playback.realtime=false",
        "--options=stitching.sync_method=audio",
        "--options=pipeline.hmstitcher.properties.high-bit-depth=auto",
        "--options=stitching.canvas_renderer=native",
        "--options=video_out.tone.exposure=0",
        "--options=pipeline.hmaudio.enable=1"};
    opened(
        with(with(program, {narrower, undrawn}), by_the_window),
        "a view edit by the line's width with the window's settings, Program's board switched off");
    opened(
        with(with(program, {narrower, "--stitching-calibration-only"}), by_the_window),
        "a view edit with the window's settings on the panorama's line");
    refused_for(
        with(program, {narrower, undrawn, "--options=pipeline.hmaudio.enable=0"}),
        "a constant of the desktop's lines at another value: the launch's options or overlay name "
        "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
        "a view edit with the sound switched off");
    refused_for(
        with(program, {narrower, undrawn, "--options=stitching.sync_method=imu"}),
        "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
        "overlay name stitching.sync_method as imu and saved resolves audio without it: the application takes a "
        "game's generated camera roles for expired where the method is not the one they were made with",
        "a view edit with another method than the game's, its cameras' offsets being kept");
    // A key of neither table is refused by its name, as on any line the start-up sees calibrate. The key is a
    // setting of Program's stages on the panorama's line: a choice of the solve there would make the launch no
    // view edit at all, which the view edit's own question answers first.
    refused_for(
        with(program, {narrower, "--stitching-calibration-only", "--options=plot.plot_pose=false"}),
        "calibrating: the launch's options or overlay name plot.plot_pose, and a launch that calibrates saved "
        "names only the settings its two tables open (kOpenCalibrationSettings, kWindowCalibrationSettings)",
        "a view edit on the panorama's line that names a key of neither table");
    // The window sets the scoreboard layout's variable for every native launch, and a launch that frames a
    // view again keeps it since unit 30g's second part, which played one with it: the window's settings on
    // such a line are opened under the variable too, on both of the window's lines.
    {
      const fs::path frames = games.parent_path() / "window-view-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      opened(
          with(with(program, {narrower, undrawn}), by_the_window),
          "a view edit with the window's settings under the layout's variable");
      opened(
          with(with(program, {narrower, "--stitching-calibration-only"}), by_the_window),
          "a view edit with the window's settings on the panorama's line under the layout's variable");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      fs::remove_all(frames);
    }
    Expect(Listing(game) == listed, "a launch that frames again is opened with the game as it was");
  }
  // UNDER AN OUTPUT AND UNDER A MANIFEST (the second part): the game's mask is of a selected time, so the
  // view is framed in a pass of its own, and the launch that writes or is published is opened.
  opened(
      with({"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"}, {narrower, undrawn}),
      "a view edit under an archive");
  {
    const fs::path manifest = games.parent_path() / "framed-run.yaml";
    setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
    std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
    opened(with(program, {narrower, undrawn}), "a view edit in a managed run");
    // An exported job that frames again (unit 31j, JobLaunch.h): no launch with the job's flag has played one,
    // and the job's own name answers it, behind what the start-up sees and before the view edit's own questions,
    // on either of a job's lines, whatever is opened for a managed run without the flag.
    std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
    const std::string framed_job = "an encode job of a game that would be calibrated first: saved (" + seen +
        "): a job frames no saved alignment again";
    std::vector<std::string> job = program;
    job.back() = "--enable-sinks=ENCODE_PROGRAM_4K_FILE";
    refused_for(
        with(job, {"--encode-job", narrower, undrawn}),
        framed_job,
        "an exported job of a game whose view would be framed again");
    job.back() = "--enable-sinks=ENCODE_STITCHED_FILE";
    const std::vector<std::string> stitched_only{
        "--encode-job", "--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false", narrower};
    refused_for(with(job, stitched_only), framed_job, "the stitched-only job of that game");
    fs::remove(manifest);
    unsetenv("HSTREAM_JOB_MANIFEST");
  }
  // ON A GRAPH THE APPLICATION KEEPS a view edit and a calibration that is asked a prompt go on under a preview
  // alone, and stay refused with an archive on the line or in a managed run, each by its own name (unit 30m,
  // ViewEditOrPromptOnAKeptGraph): with a mask of the first frame, or on the panorama's line, which makes
  // none, from the recording's beginning and not paced, the view is framed, or the prompt asked, in the graph
  // the line asks for, which then goes on playing. The cases play both there into the sink that discards
  // (view_width_kept, desk_kept) and, since that unit's second part, under a preview alone: the stitched
  // monitor on the panorama's line (the window's kept_stitched and kept_restart, monitor_kept_graph,
  // view_monitor_kept) and Program's preview (the window's kept_program, view_width_kept_preview). No launch
  // has framed a view again or been asked a prompt in a kept graph that writes an archive, alone or beside a
  // preview, or in a managed run. From a later start the graph is made again and the launch goes on. The rows
  // hold each way to a view edit (the request the configurator stages from the line's width, a saved request
  // by the desktop's line, a saved request under its review) and a calibration under its prompts: under an
  // archive, under a preview beside an archive and in a managed run, refused; under Program's preview and on
  // the panorama's line under the stitched monitor, opened; and under the panorama's own window, scaled,
  // refused for that window.
  {
    const std::string first_frame = "--options=stitching.rink_mask_frame_time=auto";
    const std::vector<std::string> archive{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"};
    const std::vector<std::string> preview{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER"};
    const std::vector<std::string> preview_archive{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER,ENCODE_FILE"};
    const std::vector<std::string> monitor{
        "p",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=RENDER",
        "--options=pipeline.hmaudio.alsa-dest-device=hstream_null",
        "--ui-preview-windows=stitched:1002,source0:1003",
        "--ui-preview-active=stitched",
        "--stitching-calibration-only"};
    // The panorama's own window, scaled (unit 31h): the stitched monitor of a line that names no window of
    // a desktop's, at the size the ratio gives. It is asked as the monitor under the desktop's channels is.
    const std::vector<std::string> scaled{
        "p",
        "-g",
        "saved",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=RENDER",
        "--stitching-calibration-only",
        "--show",
        "--show-scaled=0.5"};
    // A launch with a preview that goes on is given GStreamer's GL and the word for no window: kept as they
    // stand and put back, and taken away before each such row.
    const PreviewEnvironmentKept kept;
    const auto unprepared = [] {
      for (const char* variable : {"GST_GL_PLATFORM", "GST_GL_WINDOW", "GST_GL_API", "HSTREAM_AMD_PREVIEW_OFFSCREEN"})
        unsetenv(variable);
    };
    const fs::path manifest = games.parent_path() / "kept-run.yaml";
    // A view edit the configurator stages from the line's width.
    refused_for(
        with(archive, {narrower, undrawn, first_frame}),
        FramedOnAKeptGraph(seen),
        "a view edit under an archive, in a graph the application keeps");
    refused_for(
        with(preview_archive, {narrower, undrawn, first_frame}),
        FramedOnAKeptGraph(seen),
        "and under a preview beside an archive");
    unprepared();
    opened(
        with(preview, {narrower, undrawn, first_frame}),
        "under Program's preview alone the view edit goes on, in a graph the application keeps");
    unprepared();
    opened(with(monitor, {narrower}), "and on the panorama's line under the stitched monitor");
    // A manifest's variable that names nothing is no managed run (RecordingLaunch.h): the same launch goes on
    // under Program's preview with the variable set and empty.
    setenv("HSTREAM_JOB_MANIFEST", "", 1);
    unprepared();
    opened(
        with(preview, {narrower, undrawn, first_frame}),
        "under Program's preview with a manifest's variable that is empty the view edit goes on: no managed run");
    unsetenv("HSTREAM_JOB_MANIFEST");
    // THE BOARD IN USE on that launch of Program's line. A view framed again is a new stitched output: its
    // commit retires the corners the game has saved, and what the cropper of the kept graph has goes by what
    // the launch resolved where it began (unit 30n, CalibrationOfALaterPart).
    // FOUR REAL CORNERS in the game's file: the cropper of the graph the launch asks for is handed them at the
    // launch, and would draw the board at the corners of the view it replaces. Refused in unit 30n's sentence
    // of a view framed in the launch's own graph, which is asked ahead of the kept graph's own questions:
    // under Program's preview and into the sink that discards alike.
    // NO FOUR REAL POINTS (the game's four zeros, or a null): that question says nothing, the launch is read
    // without its corners, and the kept graph's cropper asks at its first picture. Under Program's preview
    // that is the page of a kept graph under an output, which no launch has played: the scoreboard's own
    // refusal (this unit's first part). Into the sink that discards the kept graph's page behind a view edit
    // is opened, and unit 30n's cases of a view framed in the launch's own graph play it there.
    // What this unit's second part opens under Program's preview is a view edit whose board the cropper's
    // switch turns off, and no launch whose board is in use.
    {
      const fs::path settings = game / "_hockeymon" / "config.yaml";
      const std::string zeros = "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
      const auto with_board = [&](const std::string& board) {
        WriteFramedGame(game);
        std::stringstream held;
        held << std::ifstream(settings).rdbuf();
        std::string saved = held.str();
        const auto at = saved.find(zeros);
        Expect(at != std::string::npos, "the framed game's settings hold the board's line");
        if (at == std::string::npos)
          return false;
        saved.replace(at, zeros.size(), "  scoreboard: {perspective_polygon: " + board + "}\n");
        std::ofstream(settings) << saved;
        return true;
      };
      const std::string handed =
          "selecting the scoreboard's corners behind a view framed again in the launch's own graph: saved would be "
          "framed again in the graph the launch asks for (" +
          seen +
          "), and the cropper of that graph is handed, at the launch, the corners the launch's settings hold for "
          "the view it replaces: it would ask nobody, and draw or read the scoreboard at them; frame the view with "
          "a rink mask of a selected time, which is made in passes, or from settings that hold no corners";
      const std::string page_on_a_kept_graph =
          "selecting the scoreboard's corners behind a calibration made in a graph the application keeps, with an "
          "archive or a preview on the launch: the launch draws or reads a scoreboard, and Program of saved would "
          "ask for its corners at the first picture of the graph that calibrated, with the launch's outputs on it";
      if (with_board("[[100, 50], [400, 50], [400, 150], [100, 150]]")) {
        refused_for(
            with(preview, {narrower, first_frame}),
            handed,
            "a view edit in a kept graph under Program's preview, the board in use over four real corners: the "
            "sentence of the corners its cropper is handed");
        refused_for(
            with(program, {narrower, first_frame}),
            handed,
            "and the same view edit into the sink that discards, in the same sentence");
      }
      for (const char* none : {"[[0, 0], [0, 0], [0, 0], [0, 0]]", "null"}) {
        if (!with_board(none))
          continue;
        refused_for(
            with(preview, {narrower, first_frame}),
            page_on_a_kept_graph,
            std::string(
                "a view edit in a kept graph under Program's preview, the board in use and no four real "
                "corners in the game's file (") +
                none + "): the page's refusal on a kept graph under an output");
        opened(
            with(program, {narrower, first_frame}),
            std::string("the same view edit into the sink that discards (") + none +
                "): the kept graph's page behind a view edit is opened");
        Expect(
            hm::application::amd::StartUpKept().asks_at_first_picture,
            std::string("which asks at its first picture, in the graph that is kept (") + none + ")");
      }
      WriteFramedGame(game);
    }
    refused_for(
        with(scaled, {narrower}),
        ScaledOnAKeptGraph(),
        "under the panorama's own window, scaled, the view edit is refused for the window");
    {
      std::ofstream(manifest) << "state: running\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      refused_for(
          with(archive, {narrower, undrawn, first_frame}),
          FramedOnAKeptGraph(seen),
          "and in a managed run into an archive");
      refused_for(
          with(preview_archive, {narrower, undrawn, first_frame}),
          FramedOnAKeptGraph(seen),
          "and in a managed run under a preview beside an archive");
      // A managed run for the telemetry alone: refused under a preview, and into the sink that discards, where
      // no output stands on the kept graph, opened as it was.
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      refused_for(
          with(preview, {narrower, undrawn, first_frame}),
          FramedOnAKeptGraph(seen),
          "and in a managed run for the telemetry alone under a preview");
      opened(
          with(program, {narrower, undrawn, first_frame}),
          "a view edit in a kept graph in a managed run for the telemetry alone, into the sink that discards");
      unsetenv("HSTREAM_JOB_MANIFEST");
      fs::remove(manifest);
    }
    opened(
        with(archive, {narrower, undrawn, first_frame, "--start-time=1"}),
        "from a second in, the view edit under an archive goes on");
    unprepared();
    opened(
        with(scaled, {narrower, "--start-time=1"}),
        "from a second in, the view edit under the panorama's scaled window goes on");
    // A saved request, by the desktop's line: the completion it asks for, its stage and the request's owner.
    const std::string hash(64, 'b');
    const std::string request =
        "    status: pending\n"
        "    stale_from: canvas\n"
        "    invalidation_id: view\n"
        "    reframe: {version: 1, source_generation: generation, source_owner: solve, desired_owner: view, "
        "source_diagnostics: '', source_solver: {control_point_selection: quality-coverage}, source_view: "
        "{projection: general-panini, max_output_width: 0}, source_backend_generation: {invalidation_id: solve}, "
        "desired_view: {projection: general-panini, max_output_width: 1536}, source_image_sha256: [" +
        hash + ", " + hash + "]}\n";
    const std::string pending = "a view edit is pending: the saved request to frame the alignment again";
    const std::string views = "--clean-expected-invalidation-id=view";
    setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
    setenv("HSTREAM_CALIBRATION_START_STAGE", "canvas", 1);
    setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "view", 1);
    WriteFramedGame(game, "stitching: {max_output_width: 1536}\n", request);
    refused_for(
        with(archive, {undrawn, views, first_frame}),
        FramedOnAKeptGraph(pending),
        "a saved request under an archive, in a graph the application keeps");
    refused_for(
        with(preview_archive, {undrawn, views, first_frame}),
        FramedOnAKeptGraph(pending),
        "and under a preview beside an archive");
    unprepared();
    opened(
        with(preview, {undrawn, views, first_frame}),
        "under Program's preview alone the saved request goes on, in a graph the application keeps");
    unprepared();
    opened(with(monitor, {views}), "and on the panorama's line under the stitched monitor");
    opened(
        with(archive, {undrawn, views, first_frame, "--start-time=60"}),
        "from a minute in, the saved request under an archive goes on");
    // THE WINDOW'S PLAY BEHIND A SAVED VIEW EDIT (unit 30n) is none of those launches: its rink mask is of a
    // selected time, the baseline's, so the view is framed again in a pass of its own, which discards, the mask
    // is made in the next, and the graph the line asks for is made behind them, whatever the start and the
    // pace. From the recording's beginning and not paced, under the desktop's windows, the layout's variable
    // and a manifest, as a run for the telemetry alone with Keep timeline's word, and with a board whose
    // corners Program asks for at a page behind the passes, the line goes on.
    {
      const fs::path frames = games.parent_path() / "view-board-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      unprepared();
      opened(
          {"p",
           "-g",
           "saved",
           "--enable-sources=URI-MULTIPLE",
           "--enable-sinks=RENDER",
           "--show",
           views,
           "--start-time=00:00:00",
           "--options=playback.realtime=false",
           "--ui-preview-windows=stitched:1001,program:1002,source0:1003,source1:1004",
           "--ui-preview-active=program",
           "--options=hstream_ui.job.capture_telemetry=true",
           "--options=pipeline.hmaudio.enable=1",
           "--options=rink.scoreboard.readings.record=false"},
          "the window's Play behind a saved view edit from the beginning, before a board: framed in passes");
      unsetenv("HSTREAM_JOB_MANIFEST");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      fs::remove(manifest);
      fs::remove_all(frames);
    }
    // A saved request under its review: the leveling's and the crop's variables, with the two tools an answer
    // can call for.
    setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
    setenv("HSTREAM_PROJECTION_CROP_FLOW", "1", 1);
    setenv("HM_NONA", "/bin/true", 1);
    setenv("HM_ENBLEND", "/bin/true", 1);
    WriteFramedGame(game, "stitching: {max_output_width: 1536}\n", request + "    review_pending: true\n");
    refused_for(
        with(archive, {undrawn, views, first_frame}),
        FramedOnAKeptGraph(pending),
        "a view under its review under an archive, in a graph the application keeps");
    refused_for(
        with(preview_archive, {undrawn, views, first_frame}),
        FramedOnAKeptGraph(pending),
        "and under a preview beside an archive");
    unprepared();
    opened(
        with(preview, {undrawn, views, first_frame}),
        "under Program's preview alone the view under its review goes on, in a graph the application keeps");
    unprepared();
    opened(with(monitor, {views}), "and on the panorama's line under the stitched monitor");
    opened(
        with(archive, {undrawn, views, first_frame, "--start-time=60"}),
        "from a minute in, the view under its review goes on under an archive");
    // A calibration under its prompts: a game the desktop left pending from its input, under its owner, with
    // the three variables.
    setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
    setenv("HSTREAM_CALIBRATION_START_STAGE", "input", 1);
    setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "desk", 1);
    WriteFramedGame(
        game,
        "",
        "    status: pending\n"
        "    stale_from: input\n"
        "    invalidation_id: desk\n"
        "    artifacts_invalidated: false\n"
        "    backend_generation: {invalidation_id: desk, control_point_selection: quality-coverage}\n");
    const std::string unsolved =
        "the calibration is pending under its owner and its files are not yet removed (stage input)";
    const std::string desks = "--clean-expected-invalidation-id=desk";
    refused_for(
        with(archive, {undrawn, desks, first_frame}),
        PromptedOnAKeptGraph(unsolved),
        "a calibration under its prompts under an archive, in a graph the application keeps");
    refused_for(
        with(preview_archive, {undrawn, desks, first_frame}),
        PromptedOnAKeptGraph(unsolved),
        "and under a preview beside an archive");
    unprepared();
    opened(
        with(preview, {undrawn, desks, first_frame}),
        "under Program's preview alone the calibration under its prompts goes on, in a graph the application keeps");
    unprepared();
    opened(with(monitor, {desks}), "and on the panorama's line under the stitched monitor");
    refused_for(
        with(scaled, {desks}),
        ScaledOnAKeptGraph(),
        "under the panorama's own window, scaled, the calibration under its prompts is refused for the window");
    {
      std::ofstream(manifest) << "state: running\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      refused_for(
          with(archive, {undrawn, desks, first_frame}),
          PromptedOnAKeptGraph(unsolved),
          "and in a managed run into an archive");
      refused_for(
          with(preview_archive, {undrawn, desks, first_frame}),
          PromptedOnAKeptGraph(unsolved),
          "and in a managed run under a preview beside an archive");
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      refused_for(
          with(preview, {undrawn, desks, first_frame}),
          PromptedOnAKeptGraph(unsolved),
          "and in a managed run for the telemetry alone under a preview");
      opened(
          with(program, {undrawn, desks, first_frame}),
          "a calibration under its prompts in a kept graph in a managed run for the telemetry alone, into the sink "
          "that discards");
      unsetenv("HSTREAM_JOB_MANIFEST");
      fs::remove(manifest);
    }
    // In the launch's own graph that is made again the same calibration goes on under its archive: a prompt
    // in the graph that plays, under an output, is played (the second part; outputs_one_pass).
    opened(
        with(archive, {undrawn, desks, first_frame, "--start-time=60"}),
        "from a minute in, the calibration under its prompts goes on under an archive");
    unprepared();
    opened(
        with(scaled, {desks, "--start-time=60"}),
        "from a minute in, the calibration under its prompts goes on under the panorama's scaled window");
    unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
    // THE WINDOW'S WHOLE LINE OF A NEW GAME (unit 30n) is none of those launches. Its rink mask is of a selected
    // time, the baseline's, so its calibration is made in passes of their own, which discard, and the graph
    // the line asks for is a calibrated game's, whatever the start and the pace: no output stands on a graph
    // that calibrates. From the recording's beginning and not paced, under the leveling's and the crop's
    // variables, with the baseline's board, whose corners Program asks for at a page behind the passes, the
    // layout's variable and a manifest, the line goes on: under the desktop's windows as a run for the
    // telemetry alone, with Keep timeline's word, and with the Program archive beside the preview.
    {
      const std::vector<std::string> whole{
          "p",
          "-g",
          "saved",
          "--enable-sources=URI-MULTIPLE",
          "--enable-sinks=RENDER",
          "--show",
          desks,
          "--start-time=00:00:00",
          "--options=playback.realtime=false",
          "--ui-preview-windows=stitched:1001,program:1002,source0:1003,source1:1004",
          "--ui-preview-active=program",
          "--options=hstream_ui.job.capture_telemetry=true",
          "--options=pipeline.hmaudio.enable=1"};
      const fs::path frames = games.parent_path() / "whole-line-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      unprepared();
      opened(
          with(whole, {"--options=rink.scoreboard.readings.record=false"}),
          "the window's whole line of a new game from the beginning, its calibration made in passes");
      std::vector<std::string> archived = whole;
      archived[4] = "--enable-sinks=RENDER,ENCODE_FILE";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      unprepared();
      opened(archived, "and with the Program archive beside the preview");
      // The same two lines with Render off: the window embeds its previews whatever the Render box says, so
      // the line keeps the render sink and the previews' windows, and names no channel to show.
      const auto hidden = [](std::vector<std::string> line) {
        for (std::string& word : line)
          if (word == "--ui-preview-active=program")
            word = "--ui-preview-active=none";
        return line;
      };
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      unprepared();
      opened(
          with(hidden(whole), {"--options=rink.scoreboard.readings.record=false"}),
          "the window's whole line with Render off: the render sink, no channel shown");
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      unprepared();
      opened(hidden(archived), "and with the Program archive beside the render sink, no channel shown");
      // A window that embeds no preview writes, with Render off, the Program archive alone or, with no export,
      // the sink that discards alone. Under a manifest the page behind the calibration then has no preview:
      // the managed run's refusal, in the sentence that names it.
      const auto unembedded = [&](const char* sinks) {
        std::vector<std::string> line;
        for (const std::string& word : whole)
          if (word != "--show" && word.rfind("--ui-preview-", 0) != 0)
            line.push_back(word);
        line[4] = std::string("--enable-sinks=") + sinks;
        return line;
      };
      const std::string no_preview =
          "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
          "scoreboard, and Program of saved would ask for its corners at its first picture once the game is "
          "calibrated; the launch has no preview, and no launch of the one application has played that page "
          "under a manifest without one";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      unprepared();
      refused_for(
          unembedded("ENCODE_FILE"),
          no_preview,
          "the whole line of a window that embeds no preview, into the Program archive alone");
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      unprepared();
      refused_for(
          with(unembedded("FAKE"), {"--options=rink.scoreboard.readings.record=false"}),
          no_preview,
          "and with no export, into the sink that discards alone");
      unsetenv("HSTREAM_JOB_MANIFEST");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      fs::remove(manifest);
      fs::remove_all(frames);
    }
    unsetenv("HSTREAM_PROJECTION_CROP_FLOW");
    unsetenv("HSTREAM_CALIBRATION_PENDING");
    unsetenv("HSTREAM_CALIBRATION_START_STAGE");
    unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
    WriteFramedGame(game);
    // A forced line under the leveling's variable: a new owner, and the same answers.
    refused_for(
        with(archive, {"--force-reconfigure", undrawn, first_frame}),
        PromptedOnAKeptGraph("--force-reconfigure"),
        "a forced line under the leveling's variable with an archive, in a graph the application keeps");
    unprepared();
    opened(
        with(monitor, {"--force-reconfigure"}),
        "a forced line under the leveling's variable on the panorama's line under the stitched monitor goes on");
    opened(
        with(archive, {"--force-reconfigure", undrawn, first_frame, "--start-time=1"}),
        "from a second in, the prompted calibration under an archive goes on");
    // A launch that turns the saved output in the graph it keeps, asked a prompt: the forced line at a rotation
    // the game has no record of. What unit 30m's second part plays under a preview calibrates at the rotation
    // its game has, so under the stitched monitor and under Program's preview this launch is refused in a
    // sentence of its own; with an archive the kept graph's answers; from a second in, where the graph is made
    // again, and into the sink that discards it goes on.
    {
      const std::string rotated = "--options=stitching.post_stitch_rotate_degrees=1.5";
      const std::string turned_prompt =
          "calibrating with a prompt on a launch that turns the saved output in a graph the application keeps, "
          "under a preview: saved would be calibrated in the launch's own graph (--force-reconfigure; the game's "
          "record of the rotation its rink mask was made for is none and the launch's stitched output is rotated "
          "by 1.5) and asked its operator's answer there; no launch has played one";
      refused_for(
          with(monitor, {"--force-reconfigure", rotated}),
          turned_prompt,
          "a forced line at another rotation under the leveling's variable, under the stitched monitor");
      refused_for(
          with(preview, {"--force-reconfigure", undrawn, first_frame, rotated}),
          turned_prompt,
          "and on Program's line under its preview");
      // Under the panorama's own window, scaled, a prompted launch that turns is told the turn's sentence,
      // which is asked ahead of the window's; one that does not turn is told the window's (above).
      refused_for(
          with(scaled, {"--force-reconfigure", rotated}),
          turned_prompt,
          "a forced line at another rotation under the leveling's variable, under the panorama's scaled window: "
          "the turn's prompt sentence, ahead of the window's");
      // WHICH SENTENCE A DESKTOP'S TURN IS TOLD. The desktop as it ships gives a launch the leveling's and the
      // crop's variables and the scoreboard layout's together, and the prompt's question is asked ahead of
      // the variable's: its Restart Stage with the Rotation control moved, which is this forced line, is told
      // the prompt's sentence. The variable's answers a turn that is asked no prompt.
      {
        const fs::path frames = games.parent_path() / "turned-prompt-layout-frames";
        fs::create_directories(frames);
        setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
        setenv("HSTREAM_PROJECTION_CROP_FLOW", "1", 1);
        refused_for(
            with(monitor, {"--force-reconfigure", rotated}),
            turned_prompt,
            "a forced line at another rotation under the two prompts' variables and the layout's, under the "
            "stitched monitor: the prompt's sentence is said first");
        refused_for(
            with(preview, {"--force-reconfigure", undrawn, first_frame, rotated}),
            turned_prompt,
            "and on Program's line under its preview");
        unsetenv("HSTREAM_PROJECTION_CROP_FLOW");
        unsetenv("HSTREAM_RINK_LEVELING_FLOW");
        refused_for(
            with(monitor, {"--force-reconfigure", rotated}),
            "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
            "launch that turns the saved output in a graph the application keeps, under a preview: no launch has "
            "paused such a graph",
            "the same forced line with the layout's variable and no prompt's: the variable's sentence");
        setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
        fs::remove_all(frames);
      }
      refused_for(
          with(archive, {"--force-reconfigure", undrawn, first_frame, rotated}),
          PromptedOnAKeptGraph("--force-reconfigure"),
          "with an archive the kept graph's sentence answers a forced line at another rotation");
      unprepared();
      opened(
          with(monitor, {"--force-reconfigure", rotated, "--start-time=1"}),
          "from a second in, a forced line at another rotation under the monitor goes on under its prompt");
      opened(
          with(program, {"--force-reconfigure", undrawn, first_frame, rotated}),
          "into the sink that discards a forced line at another rotation goes on under its prompt");
    }
    unsetenv("HSTREAM_RINK_LEVELING_FLOW");
    unsetenv("HM_NONA");
    unsetenv("HM_ENBLEND");
    // THE LAYOUT'S VARIABLE on a kept graph (unit 30m): a completion a desktop asks for, which is said in the
    // graph the line asks for. Kept under a preview alone, since that unit's second part, whose cases pause
    // such a launch while it calibrates and while it plays (the window's kept_stitched and kept_program) and
    // keep a picture of one (kept_layout_picture); refused with an archive on the line and in a managed run,
    // in the variable's own sentence.
    {
      const fs::path frames = games.parent_path() / "kept-graph-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
      const std::string layout =
          "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
          "launch that calibrates in a graph the application keeps, with an archive on it or in a managed run: "
          "no launch has paused such a graph";
      refused_for(with(archive, {undrawn}), layout, "the layout's variable on a kept graph under an archive");
      refused_for(with(preview_archive, {undrawn}), layout, "and under a preview beside an archive");
      unprepared();
      opened(with(preview, {undrawn}), "under Program's preview alone the variable is kept on a kept graph");
      unprepared();
      opened(monitor, "and on the panorama's line under the stitched monitor");
      opened(
          with(archive, {undrawn, "--start-time=60"}),
          "from a minute in, where the graph is made again, the variable is kept under an archive");
      std::ofstream(manifest) << "state: running\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      refused_for(with(archive, {undrawn}), layout, "and in a managed run into an archive");
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      refused_for(
          with(preview, {undrawn}), layout, "and in a managed run for the telemetry alone under a preview");
      opened(
          with(program, {undrawn}),
          "in a managed run for the telemetry alone into the sink that discards the variable is kept on a kept graph");
      unsetenv("HSTREAM_JOB_MANIFEST");
      fs::remove(manifest);
      // A launch that turns the saved output in the graph it keeps (the game has no record of a rotation):
      // Program's line with a mask of the first frame, and the panorama alone with the completion asked.
      // Under a preview the variable stays refused there, in the turn's sentence; beside an archive in the
      // kept graph's. Where the mask is made in passes, from a minute in and into the sink that discards the
      // variable is kept on a turn, as unit 30d's third change leaves it; and without the variable a turn in
      // a kept graph under a preview goes on.
      {
        const std::string rotated = "--options=stitching.post_stitch_rotate_degrees=1.5";
        const std::string turned_layout =
            "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
            "launch that turns the saved output in a graph the application keeps, under a preview: no launch has "
            "paused such a graph";
        refused_for(
            with(preview, {undrawn, first_frame, rotated}),
            turned_layout,
            "the layout's variable on a turn whose mask is made in a kept graph, under Program's preview");
        refused_for(
            with(monitor, {rotated}),
            turned_layout,
            "and on the panorama alone at another rotation under the stitched monitor, a completion asked");
        refused_for(
            with(preview_archive, {undrawn, first_frame, rotated}),
            layout,
            "beside an archive the kept graph's sentence answers a turn");
        unprepared();
        opened(
            with(preview, {undrawn, rotated}),
            "a turn whose mask is made in passes keeps the variable under Program's preview");
        unprepared();
        opened(
            with(preview, {undrawn, first_frame, rotated, "--start-time=60"}),
            "from a minute in, where the graph is made again, a turn keeps the variable under Program's preview");
        opened(
            with(program, {undrawn, first_frame, rotated}),
            "into the sink that discards a turn in a kept graph keeps the variable");
        unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
        unprepared();
        opened(
            with(preview, {undrawn, first_frame, rotated}),
            "without the variable a turn in a kept graph under Program's preview goes on");
      }
      unsetenv("HSTREAM_CALIBRATION_PENDING");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    }
    // FOUR REAL CORNERS OF THE OUTPUT A LAUNCH REPLACES. The configurator writes the corners the launch's
    // settings resolve into the cropper's section of every graph it configures, with no look at the board's
    // switch or at the output the game names, and the stitcher is given them from there where a reading
    // layout is in use (ScoreboardLaunch.h, ResolvesRealCorners). The launches unit 30m's second part plays
    // in a kept graph under a preview are of games that hold none, so what reads such corners there stays
    // refused, and what reads none goes on.
    {
      const fs::path settings = game / "_hockeymon" / "config.yaml";
      const std::string zeros = "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
      const std::string name = "  stitched_output_generation: an-output\n";
      // The framed game with its scoreboard's map written as `board`, under `state`, and with the name of
      // its stitched output or without it.
      const auto boarded = [&](const std::string& board, const std::string& state = "", bool named = true) {
        WriteFramedGame(game, "", state);
        std::stringstream held;
        held << std::ifstream(settings).rdbuf();
        std::string saved = held.str();
        const auto at = saved.find(zeros);
        const auto names = saved.find(name);
        Expect(at != std::string::npos && names != std::string::npos, "the framed game's settings hold both lines");
        if (at == std::string::npos || names == std::string::npos)
          return false;
        saved.replace(at, zeros.size(), "  scoreboard: {" + board + "}\n");
        if (!named)
          saved.erase(saved.find(name), name.size());
        std::ofstream(settings) << saved;
        return true;
      };
      const std::string real = "perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]";
      const fs::path frames = games.parent_path() / "corners-layout-frames";
      fs::create_directories(frames);
      const fs::path layout = games.parent_path() / "corners-reader.json";
      std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                            << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
      const std::string read = real + ", readings: {layout: " + layout.string() + "}";
      const std::string kept_with_an_archive =
          "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
          "launch that calibrates in a graph the application keeps, with an archive on it or in a managed run: "
          "no launch has paused such a graph";
      const std::string variable_over_corners =
          "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
          "launch that makes its alignment in a graph the application keeps, under a preview, where the launch's "
          "settings hold four real corners of its scoreboard: the cropper and the stitcher of that graph may be "
          "handed corners of the output the launch replaces; which new alignments retire them first is not asked "
          "here, and no launch has played one";
      const auto prompt_over_corners = [](const std::string& why) {
        return "calibrating with a prompt on a launch that makes its alignment in a graph the application keeps, "
               "under a preview, where the launch's settings hold four real corners of its scoreboard: saved would "
               "be calibrated in the launch's own graph (" +
            why +
            ") and asked its operator's answer there; the cropper and the stitcher of that graph may be handed "
            "corners of the output the launch replaces, which new alignments retire them first is not asked here, "
            "and no launch has played one";
      };
      const std::string pending_state =
          "    status: pending\n"
          "    stale_from: input\n"
          "    invalidation_id: desk\n"
          "    artifacts_invalidated: false\n"
          "    backend_generation: {invalidation_id: desk, control_point_selection: quality-coverage}\n";
      const std::string unsolved =
          "the calibration is pending under its owner and its files are not yet removed (stage input)";
      const std::string desks = "--clean-expected-invalidation-id=desk";
      const auto pending = [](bool is) {
        if (is) {
          setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
          setenv("HSTREAM_CALIBRATION_START_STAGE", "input", 1);
          setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "desk", 1);
        } else {
          for (const char* variable :
               {"HSTREAM_CALIBRATION_PENDING",
                "HSTREAM_CALIBRATION_START_STAGE",
                "HSTREAM_CALIBRATION_INVALIDATION_ID"})
            unsetenv(variable);
        }
      };

      // A NEW ALIGNMENT IN A KEPT GRAPH UNDER A PREVIEW, UNDER THE LAYOUT'S VARIABLE. The three ways to one: a
      // forced line, a calibration a desktop left pending from its input, and a game short of a file of its
      // alignment. Over four real corners each is refused under Program's preview and under the stitched
      // monitor, in the variable's sentence of such an alignment, with the board off.
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      for (const bool named : {true, false}) {
        const std::string which = named ? "" : ", where the game names no saved output";
        if (!boarded(real, "", named))
          continue;
        refused_for(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            variable_over_corners,
            "the layout's variable on a forced line over four real corners, kept under Program's preview" + which);
        refused_for(
            with(monitor, {"--force-reconfigure"}),
            variable_over_corners,
            "and on the panorama's line under the stitched monitor" + which);
      }
      // A board setting the launcher's resolver refuses behind its reading of the corners: they are real
      // all the same, and with the board off nothing else refuses the launch.
      if (boarded(real + ", resize_filter: lanczos")) {
        refused_for(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            variable_over_corners,
            "the layout's variable on a forced line over four real corners beside a filter the launcher's resolver "
            "refuses");
      }
      if (boarded(real, pending_state)) {
        pending(true);
        refused_for(
            with(preview, {undrawn, desks, first_frame}),
            variable_over_corners,
            "the layout's variable on a pending calibration over four real corners, kept under Program's preview");
        refused_for(
            with(monitor, {desks}), variable_over_corners, "and on the panorama's line under the stitched monitor");
        pending(false);
      }
      if (boarded(real)) {
        fs::remove(game / "_hockeymon" / "mapping_0000.tif");
        refused_for(
            with(preview, {undrawn, first_frame}),
            variable_over_corners,
            "the layout's variable on a game short of a file of its alignment, over four real corners, kept under "
            "Program's preview");
        refused_for(monitor, variable_over_corners, "and on the panorama's line under the stitched monitor");
      }
      // With no real corners (the four zeros, a null) the same launches go on: what the second part plays.
      for (const char* none : {"perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]", "perspective_polygon: null"}) {
        if (!boarded(none))
          continue;
        unprepared();
        opened(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            std::string("the layout's variable on a forced line kept under Program's preview, no real corners (") +
                none + ")");
        unprepared();
        opened(with(monitor, {"--force-reconfigure"}), std::string("and under the stitched monitor (") + none + ")");
        if (!boarded(none, pending_state))
          continue;
        pending(true);
        unprepared();
        opened(
            with(preview, {undrawn, desks, first_frame}),
            std::string(
                "the layout's variable on a pending calibration kept under Program's preview, no real "
                "corners (") +
                none + ")");
        unprepared();
        opened(with(monitor, {desks}), std::string("and under the stitched monitor (") + none + ")");
        pending(false);
      }
      // Over four real corners: into the sink that discards and where the graph is made again the variable is
      // kept, as before; with an archive the kept graph's sentence answers; and a mask made alone, which
      // keeps its output and the corners chosen on it, keeps the variable under a preview.
      if (boarded(real)) {
        opened(
            with(program, {"--force-reconfigure", undrawn, first_frame}),
            "the layout's variable on a forced line over four real corners, into the sink that discards");
        unprepared();
        opened(
            with(preview, {"--force-reconfigure", undrawn, first_frame, "--start-time=1"}),
            "and under Program's preview from a second in, where the graph is made again");
        refused_for(
            with(preview_archive, {"--force-reconfigure", undrawn, first_frame}),
            kept_with_an_archive,
            "beside an archive the kept graph's sentence answers a forced line over four real corners");
        fs::remove(game / "_hockeymon" / "rink_mask_0.png");
        unprepared();
        opened(
            with(preview, {undrawn, first_frame}),
            "the layout's variable on a mask made alone over four real corners, kept under Program's preview");
      }
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      // Without the variable and without a prompt nothing reads the corners of a board that is off: the forced
      // line goes on under a preview, as unit 30m's first part plays a kept graph's outputs.
      if (boarded(real)) {
        unprepared();
        opened(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            "a forced line over four real corners kept under Program's preview, with neither the variable nor a "
            "prompt");
      }

      // THE SAME ALIGNMENTS UNDER A PROMPT: the leveling's, of a solve.
      setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
      setenv("HM_NONA", "/bin/true", 1);
      setenv("HM_ENBLEND", "/bin/true", 1);
      for (const bool named : {true, false}) {
        const std::string which = named ? "" : ", where the game names no saved output";
        if (!boarded(real, "", named))
          continue;
        refused_for(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            prompt_over_corners("--force-reconfigure"),
            "a forced line under the leveling's variable over four real corners, kept under Program's preview" + which);
        refused_for(
            with(monitor, {"--force-reconfigure"}),
            prompt_over_corners("--force-reconfigure"),
            "and on the panorama's line under the stitched monitor" + which);
      }
      if (boarded(real, pending_state)) {
        pending(true);
        refused_for(
            with(preview, {undrawn, desks, first_frame}),
            prompt_over_corners(unsolved),
            "a pending calibration under the leveling's variable over four real corners, kept under Program's "
            "preview");
        refused_for(
            with(monitor, {desks}),
            prompt_over_corners(unsolved),
            "and on the panorama's line under the stitched monitor");
        pending(false);
      }
      if (boarded(real)) {
        refused_for(
            with(preview_archive, {"--force-reconfigure", undrawn, first_frame}),
            PromptedOnAKeptGraph("--force-reconfigure"),
            "beside an archive the kept graph's sentence answers a prompted forced line over four real corners");
        opened(
            with(program, {"--force-reconfigure", undrawn, first_frame}),
            "into the sink that discards a prompted forced line over four real corners goes on");
        unprepared();
        opened(
            with(monitor, {"--force-reconfigure", "--start-time=1"}),
            "from a second in, where the graph is made again, it goes on under the stitched monitor");
      }
      for (const char* none : {"perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]", "perspective_polygon: null"}) {
        if (!boarded(none))
          continue;
        unprepared();
        opened(
            with(preview, {"--force-reconfigure", undrawn, first_frame}),
            std::string("a prompted forced line kept under Program's preview, no real corners (") + none + ")");
        unprepared();
        opened(with(monitor, {"--force-reconfigure"}), std::string("and under the stitched monitor (") + none + ")");
      }
      unsetenv("HSTREAM_RINK_LEVELING_FLOW");
      unsetenv("HM_NONA");
      unsetenv("HM_ENBLEND");

      // THE DESKTOP'S RESTART STAGE, as the window's line arrives (unit 30d's fourth part): forced, naming the
      // owner the window has just published the game pending under, with the files marked as removed, which is
      // the one forced line the configurator makes no clean of its own for. The shared planner, the window and
      // the window's cleanup each write the game's corners null before that launch, and the cleanup takes the
      // output's name with them, so the line resolves no corners: under the stitched monitor and under
      // Program's preview it goes on, with the layout's variable, which the desktop gives every launch, and
      // asked a prompt. The window's calibrating cases play the first (kept_restart_corners).
      const std::string cleaned_state =
          "    status: pending\n"
          "    stale_from: input\n"
          "    invalidation_id: desk\n"
          "    artifacts_invalidated: true\n"
          "    backend_generation: {invalidation_id: desk, control_point_selection: quality-coverage}\n";
      const std::vector<std::string> restarted{"--force-reconfigure", desks};
      const std::vector<std::string> restarted_program{"--force-reconfigure", desks, undrawn, first_frame};
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      if (boarded("perspective_polygon: null", cleaned_state, /*named=*/false)) {
        pending(true);
        unprepared();
        opened(
            with(monitor, restarted),
            "the window's Restart Stage under the stitched monitor, its game's corners taken out by the window: "
            "the layout's variable is kept");
        unprepared();
        opened(with(preview, restarted_program), "and the same line of Program's, under its preview");
        setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
        setenv("HM_NONA", "/bin/true", 1);
        setenv("HM_ENBLEND", "/bin/true", 1);
        unprepared();
        opened(with(monitor, restarted), "the window's Restart Stage under the stitched monitor, asked a prompt");
        unprepared();
        opened(with(preview, restarted_program), "and Program's, asked a prompt under its preview");
        unsetenv("HSTREAM_RINK_LEVELING_FLOW");
        unsetenv("HM_NONA");
        unsetenv("HM_ENBLEND");
        pending(false);
      }
      // THE ONE RESIDUE of those three writes: corners the game's own file holds under an alias of the
      // cropper's key (its underscored spelling, or either spelling among the cropper's properties or private
      // properties), which a hand's edit leaves and no writer of the repository writes. None of the three
      // takes an alias out, and the reader reads all six places: the window's Restart Stage of such a game is
      // refused, under the stitched monitor in the sentence of a new alignment over four real corners in a
      // kept graph, and under Program's preview in the sentence of the cropper's picture behind a new
      // alignment, which the configurator does not clean for on that line.
      {
        const std::string alias =
            "pipeline:\n  hmplaycropper:\n    scoreboard_perspective_polygon: '100,50,400,50,400,150,100,150'\n";
        WriteFramedGame(game, alias, cleaned_state);
        std::stringstream held;
        held << std::ifstream(settings).rdbuf();
        std::string saved = held.str();
        const auto at = saved.find(zeros);
        const auto names = saved.find(name);
        Expect(at != std::string::npos && names != std::string::npos, "the aliased game's settings hold both lines");
        if (at != std::string::npos && names != std::string::npos) {
          saved.replace(at, zeros.size(), "  scoreboard: {perspective_polygon: null}\n");
          saved.erase(saved.find(name), name.size());
          std::ofstream(settings) << saved;
          pending(true);
          refused_for(
              with(monitor, restarted),
              variable_over_corners,
              "the window's Restart Stage under the stitched monitor, of a game whose file holds corners under an "
              "alias of the cropper's key");
          refused_for(
              with(preview, restarted_program),
              "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the "
              "launch's own graph: saved's alignment would be made in the graph the launch asks for "
              "(--force-reconfigure), and the cropper of that graph may be handed, at the launch, the corners the "
              "launch's settings hold for the output it replaces, and a pause would then keep the picture inside "
              "them, of the output the launch makes: no launch has played such an alignment over four real "
              "corners; make the alignment with a rink mask of a selected time, which is made in passes, or from "
              "settings that hold no corners",
              "and Program's line of such a game under its preview: the cropper's picture, in the ending of a form "
              "no launch has played");
          pending(false);
        }
      }
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");

      // A VIEW FRAMED AGAIN IN THE GRAPH THE LAUNCH ASKS FOR, kept or made again, over four real corners.
      // THE STITCHER'S UNTONED CORNERS: with a reading layout in use and a stitch that is ten-bit, or of a
      // depth the start-up cannot read (these cameras are files that hold nothing), the stitcher of that graph
      // is given the corners of the view the launch replaces. On Program's line the board is read and unit
      // 30n's sentence of the cropper answers first; on the panorama's line the stitcher's own sentence does,
      // under the monitor and into the sink that discards, in the graph that is kept and in the one made again.
      const std::string handed =
          "selecting the scoreboard's corners behind a view framed again in the launch's own graph: saved would be "
          "framed again in the graph the launch asks for (" +
          seen +
          "), and the cropper of that graph is handed, at the launch, the corners the launch's settings hold for "
          "the view it replaces: it would ask nobody, and draw or read the scoreboard at them; frame the view with "
          "a rink mask of a selected time, which is made in passes, or from settings that hold no corners";
      const std::string left_untoned =
          "leaving the corners of the view a launch replaces untoned on the view it frames: saved would be framed "
          "again in the graph the launch asks for (" +
          seen +
          "), and the stitcher of that graph is given, at the launch, the corners the launch's settings hold for the "
          "view it replaces, to leave untoned for the reader of its scoreboard: their region of the new view would "
          "stay untoned; frame the view with a rink mask of a selected time, which is made in passes, or from "
          "settings that hold no corners";
      const std::vector<std::string> panorama = with(program, {"--stitching-calibration-only"});
      if (boarded(read)) {
        refused_for(
            with(preview, {narrower, undrawn, first_frame}),
            handed,
            "a view edit over four real corners with a layout in use, kept under Program's preview: the cropper's "
            "sentence");
        refused_for(with(program, {narrower, undrawn, first_frame}), handed, "and into the sink that discards");
        refused_for(
            with(preview, {narrower, undrawn, first_frame, "--start-time=1"}),
            handed,
            "and under Program's preview from a second in, where the graph is made again");
        refused_for(
            with(monitor, {narrower}),
            left_untoned,
            "a view edit over four real corners with a layout in use, under the stitched monitor: the stitcher's "
            "sentence");
        refused_for(with(panorama, {narrower}), left_untoned, "and on the panorama's line into the sink that discards");
        refused_for(
            with(monitor, {narrower, "--start-time=1"}),
            left_untoned,
            "and under the stitched monitor from a second in, where the graph is made again");
        // An eight-bit stitch tones nothing: the launch goes on.
        unprepared();
        opened(
            with(monitor, {narrower, "--options=pipeline.hmstitcher.properties.high-bit-depth=false"}),
            "the same view edit under the stitched monitor at eight bits goes on");
        // Framed in passes of its own (a rink mask of a selected time) the graph that plays is configured
        // behind the commit that retired the corners: the launch goes on to the page, as unit 30n plays it.
        opened(
            with(program, {narrower, undrawn}),
            "a view edit over four real corners with a layout in use, framed in passes, goes on");
      }
      // The board's own camera supplies the picture a reader reads: the stitcher is given no corners.
      if (boarded(read + ", camera: {enabled: true}")) {
        unprepared();
        opened(
            with(monitor, {narrower}),
            "a view edit over four real corners with a layout in use and the board's own camera, under the monitor");
      }
      // A layout in use over no real corners: the stitcher is given none.
      if (boarded(
              "perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]], readings: {layout: " + layout.string() + "}")) {
        unprepared();
        opened(with(monitor, {narrower}), "a view edit with a layout in use over the four zeros, under the monitor");
      }
      // THE CROPPER'S PICTURE UNDER THE LAYOUT'S VARIABLE, ON PROGRAM'S LINE: the cropper of the graph the
      // launch asks for keeps, at a pause, the picture inside the corners it was handed at the launch, whether
      // it draws the board or not. A launch has shown it in a kept graph under Program's preview, the board
      // off. Refused in a sentence of its own, in the graph that is kept and in the one made again, under
      // Program's preview and into the sink that discards; and where the launcher's resolver would refuse the
      // board's settings behind its reading of the corners, which nothing asks of a board that is off.
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      const std::string kept_inside =
          "the picture a paused run keeps for the scoreboard's layout behind a view framed again in the launch's "
          "own graph: saved would be framed again in the graph the launch asks for (" +
          seen +
          "), and the cropper of that graph is handed, at the launch, the corners the launch's settings hold for "
          "the view it replaces: a pause would keep the picture inside them, of the view the launch frames; frame "
          "the view with a rink mask of a selected time, which is made in passes, or from settings that hold no "
          "corners";
      if (boarded(real)) {
        refused_for(
            with(preview, {narrower, undrawn, first_frame}),
            kept_inside,
            "a view edit over four real corners under the layout's variable, the board off, kept under Program's "
            "preview");
        refused_for(with(program, {narrower, undrawn, first_frame}), kept_inside, "and into the sink that discards");
        refused_for(
            with(preview, {narrower, undrawn, first_frame, "--start-time=1"}),
            kept_inside,
            "and under Program's preview from a second in, where the graph is made again");
        refused_for(
            with(program, {narrower, undrawn, first_frame, "--start-time=1"}),
            kept_inside,
            "and into the sink that discards from a second in");
        // Framed in passes of its own the graph that plays is configured behind the commit that retired the
        // corners: the variable is kept, as unit 30g's second part plays it.
        opened(
            with(program, {narrower, undrawn}),
            "a view edit over four real corners under the layout's variable, framed in passes, goes on");
      }
      if (boarded(real, "", /*named=*/false)) {
        refused_for(
            with(preview, {narrower, undrawn, first_frame}),
            kept_inside,
            "the same kept view edit over four real corners of a game that names no saved output");
      }
      if (boarded(real + ", resize_filter: lanczos")) {
        refused_for(
            with(preview, {narrower, undrawn, first_frame}),
            kept_inside,
            "the same kept view edit over four real corners beside a filter the launcher's resolver refuses");
      }
      for (const char* none : {"perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]", "perspective_polygon: null"}) {
        if (!boarded(none))
          continue;
        unprepared();
        opened(
            with(preview, {narrower, undrawn, first_frame}),
            std::string("a view edit under the layout's variable kept under Program's preview, no real corners (") +
                none + "): a pause keeps the cropper's sentence");
      }
      // THE LAYOUT'S VARIABLE ALONE, ON THE PANORAMA'S LINE: the stitcher is given no corners at a launch
      // without a reading layout, and its own layout picture holds its corners with the name of the output
      // they were chosen on. The desktop's saved view edit in its calibration mode, of a game whose corners
      // were chosen, goes on.
      if (boarded(real)) {
        unprepared();
        opened(
            with(monitor, {narrower}),
            "a view edit over four real corners under the layout's variable alone, under the stitched monitor");
        unprepared();
        opened(with(monitor, {narrower, "--start-time=1"}), "and from a second in, where the graph is made again");
        opened(with(panorama, {narrower}), "and on the panorama's line into the sink that discards");
      }
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      // WITH NEITHER the variable nor a layout, the board off, nothing reads the corners: the view edit goes
      // on, on both lines, kept and made again.
      if (boarded(real)) {
        unprepared();
        opened(
            with(preview, {narrower, undrawn, first_frame}),
            "a view edit over four real corners, the board off, kept under Program's preview, with neither the "
            "variable nor a layout");
        unprepared();
        opened(with(monitor, {narrower}), "and under the stitched monitor");
        opened(with(program, {narrower, undrawn, first_frame}), "and into the sink that discards");
        unprepared();
        opened(
            with(preview, {narrower, undrawn, first_frame, "--start-time=1"}),
            "and under Program's preview from a second in, where the graph is made again");
      }
      // THE BOARD IN USE OVER FOUR REAL CORNERS OF A GAME THAT NAMES NO SAVED OUTPUT: the launcher's resolver
      // refuses the launch as launched, with its corners. Unit 30n's sentence reads the corners alone since unit
      // 30d's fourth part (ResolvesRealCorners), and the calibration's question, which holds it, is asked ahead
      // of Program's admission: the launch is refused in that sentence, where the admission said the resolver's
      // refusal while the sentence went by the resolver's answer. (A new alignment's sentence of a board in use
      // is the scoreboard's question's, behind the admission: there the admission still answers first.)
      if (boarded(real, "", /*named=*/false)) {
        refused_for(
            with(program, {narrower, first_frame}),
            handed,
            "a view edit in the launch's own graph, the board drawn over four real corners of a game that names no "
            "saved output: unit 30n's sentence, by the corners alone");
      }
      WriteFramedGame(game);
      fs::remove_all(frames);
      fs::remove(layout);
    }
    // A MANAGED RUN ON A KEPT GRAPH UNDER A PREVIEW WITH THE BOARD IN USE, beside the page's own refusals.
    // Unit 30n opens the selector's page in a managed run where the line has the render sink and the
    // calibration is made in passes; on a graph the application keeps nothing of a managed run under a
    // preview is opened. Which sentence answers each of this unit's three there, on a launch that draws its
    // board and would find no corners for it: a prompt and a view framed again are asked ahead of the
    // scoreboard's question and answer in their own sentences; the layout's variable is asked behind the
    // page, so the page's refusal on a kept graph under an output answers first, and the variable's own where
    // the board is off. And where the calibration is made in passes the same managed run goes on, with the
    // variable, under its prompt and behind its view edit, its page played: none of the three is asked of it.
    {
      const fs::path frames = games.parent_path() / "kept-managed-layout-frames";
      fs::create_directories(frames);
      std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      const std::string page_on_a_kept_graph =
          "selecting the scoreboard's corners behind a calibration made in a graph the application keeps, with an "
          "archive or a preview on the launch: the launch draws or reads a scoreboard, and Program of saved would "
          "ask for its corners at the first picture of the graph that calibrated, with the launch's outputs on it";
      // The layout's variable, on a forced line.
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      refused_for(
          with(preview, {"--force-reconfigure", first_frame}),
          page_on_a_kept_graph,
          "the layout's variable in a managed run on a kept graph under a preview, the board in use: the page's "
          "refusal on a kept graph, ahead of the managed run's and of the variable's");
      refused_for(
          with(preview, {"--force-reconfigure", first_frame, undrawn}),
          "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a "
          "launch that calibrates in a graph the application keeps, with an archive on it or in a managed run: "
          "no launch has paused such a graph",
          "the same run with the board off: the variable's own sentence");
      unprepared();
      opened(
          with(preview, {"--force-reconfigure"}),
          "the same managed run under a preview whose calibration is made in passes goes on with the variable, "
          "its page played");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      // A prompt: the leveling's, of the forced line's solve.
      setenv("HSTREAM_RINK_LEVELING_FLOW", "1", 1);
      setenv("HM_NONA", "/bin/true", 1);
      setenv("HM_ENBLEND", "/bin/true", 1);
      refused_for(
          with(preview, {"--force-reconfigure", first_frame}),
          PromptedOnAKeptGraph("--force-reconfigure"),
          "a prompt in a managed run on a kept graph under a preview, the board in use: the prompt's sentence, "
          "ahead of the page's");
      unprepared();
      opened(
          with(preview, {"--force-reconfigure"}),
          "the same managed run under a preview whose calibration is made in passes goes on under its prompt");
      unsetenv("HSTREAM_RINK_LEVELING_FLOW");
      unsetenv("HM_NONA");
      unsetenv("HM_ENBLEND");
      // A view framed again, over the game's four zeros.
      refused_for(
          with(preview, {narrower, first_frame}),
          FramedOnAKeptGraph(seen),
          "a view framed again in a managed run on a kept graph under a preview, the board in use: the view's "
          "sentence, ahead of the page's");
      unprepared();
      opened(
          with(preview, {narrower}),
          "the same managed run under a preview whose view is framed in passes goes on, its page played");
      unsetenv("HSTREAM_JOB_MANIFEST");
      fs::remove(manifest);
      fs::remove_all(frames);
    }
  }
  // EACH REFUSAL OF A VIEW FRAMED AGAIN, by name.
  refused_for(
      with(program, {narrower, undrawn, "--options=stitching.post_stitch_rotate_degrees=1.5"}),
      "framing a saved alignment again on a launch that turns the saved output: " + again +
          ", and the game's record of the rotation its rink mask was made for is none and the launch's stitched "
          "output is rotated by 1.5; no launch of the one application has framed a view at another rotation than its "
          "saved output's",
      "a view edit on a launch that turns the saved output");
  // A board whose corners the view edit retires is asked for at the launch's first picture, at the selector's
  // page, which unit 30n plays behind a view edit: the line goes on. With nobody to ask, prompts disabled or a
  // detached run, it stays refused by name; and into archives alone the page would open behind the passes,
  // which is the scoreboard's own refusal.
  opened(with(program, {narrower}), "a view edit before a scoreboard that asks for its corners");
  for (const char* variable : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
    setenv(variable, "1", 1);
    refused_for(
        with(program, {narrower}),
        "a scoreboard without corners behind a view framed again, with nobody to ask: the launch draws or reads a "
        "scoreboard, and Program of saved would find no corners for it at its first picture once its view is "
        "framed again (" +
            seen + "); no launch of the one application has played that with prompts disabled or in a detached run",
        std::string("a view edit before a scoreboard with nobody to ask: ") + variable);
    unsetenv(variable);
  }
  // The page behind a view framed again in passes, by the launch's sinks. With no manifest it is opened on
  // each set: into the sink that discards (above), into an archive alone, under a preview, and under a
  // preview beside the Program archive. Under a manifest it is opened where the line has the render sink,
  // and is the managed run's own refusal into an archive alone and into the sink that discards alone.
  {
    const std::vector<std::string> archive{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"};
    const std::vector<std::string> shown{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER"};
    const std::vector<std::string> beside{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER,ENCODE_FILE"};
    const std::string under_manifest =
        "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
        "scoreboard, and Program of saved would ask for its corners at its first picture once the game is "
        "calibrated; the launch has no preview, and no launch of the one application has played that page "
        "under a manifest without one";
    opened(
        with(archive, {narrower}), "a view edit into an archive alone before a scoreboard that asks for its corners");
    const PreviewEnvironmentKept kept;
    setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", 1);
    opened(with(shown, {narrower}), "a view edit under a preview before a scoreboard that asks for its corners");
    opened(with(beside, {narrower}), "and under a preview beside the Program archive");
    const fs::path run = games.parent_path() / "view-page-run.yaml";
    std::ofstream(run) << "state: running\ntelemetry_only: false\n";
    setenv("HSTREAM_JOB_MANIFEST", run.c_str(), 1);
    opened(with(beside, {narrower}), "in a managed run under a preview beside the Program archive");
    refused_for(with(archive, {narrower}), under_manifest, "in a managed run into an archive alone");
    std::ofstream(run) << "state: running\ntelemetry_only: true\n";
    refused_for(
        with(program, {narrower}),
        under_manifest,
        "in a managed run for the telemetry alone into the sink that discards");
    unsetenv("HSTREAM_JOB_MANIFEST");
    fs::remove(run);
  }
  // Corners the launch's own layer names behind a view edit (unit 30d, CornersTheLaunchNames): they are not
  // the game's, which the view edit retires, and the board would be drawn at them on the view the launch
  // leaves. Refused in that unit's wording for a view edit, not as a board without corners.
  {
    const fs::path corners = games.parent_path() / "view-corners.yaml";
    std::ofstream(corners)
        << "rink: {scoreboard: {perspective_polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}\n";
    refused_for(
        with(program, {narrower, "--settings-overlay", corners.string()}),
        "drawing a scoreboard at corners of the output a view edit leaves: the launch's options or overlay name "
        "them (rink.scoreboard.perspective_polygon); the view framed again retires the corners of saved's own "
        "file (" +
            seen + ") and leaves the line's, and nothing holds those to the stitched output the launch makes",
        "a view edit with corners by the launch's overlay");
    // The calibration's two tables refuse the same line by the key's name, behind that sentence: with the
    // board switched off nothing is drawn at the corners, and the tables answer.
    refused_for(
        with(program, {narrower, undrawn, "--settings-overlay", corners.string()}),
        "calibrating: the launch's options or overlay name rink.scoreboard.perspective_polygon, and a launch that "
        "calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
        "kWindowCalibrationSettings)",
        "the same line with the board switched off is the tables' to refuse");
    fs::remove(corners);
  }
  // FOUR REAL CORNERS IN THE GAME'S OWN FILE (unit 30n). A view edit retires them with the output they were
  // chosen on, and what the cropper that plays is handed goes by the graph the view is framed in. In passes
  // of their own (a rink mask of a selected time, as this game's is) the graph that plays is configured from
  // the layers read again, behind the commit: it is handed none, and asks at the selector's page; the line
  // goes on. In the graph the launch asks for (a mask of the first frame), kept from the recording's
  // beginning or made again from later, the cropper was handed the game's corners at the launch and keeps
  // them: refused by name, whichever of the two graphs it is.
  {
    const fs::path settings = game / "_hockeymon" / "config.yaml";
    const auto with_corners = [&](const std::string& corners) {
      WriteFramedGame(game);
      std::ifstream in(settings);
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      const std::string zeros = "[[0, 0], [0, 0], [0, 0], [0, 0]]";
      const size_t at = text.find(zeros);
      Expect(at != std::string::npos && text.find(zeros, at + 1) == std::string::npos, "the game's corners stand once");
      text.replace(at, zeros.size(), corners);
      std::ofstream(settings) << text;
    };
    const std::string first_frame = "--options=stitching.rink_mask_frame_time=auto";
    const std::string handed =
        "selecting the scoreboard's corners behind a view framed again in the launch's own graph: saved would be "
        "framed again in the graph the launch asks for (" +
        seen +
        "), and the cropper of that graph is handed, at the launch, the corners the launch's settings hold for "
        "the view it replaces: it would ask nobody, and draw or read the scoreboard at them; frame the view with "
        "a rink mask of a selected time, which is made in passes, or from settings that hold no corners";
    with_corners("[[100, 20], [300, 20], [300, 120], [100, 120]]");
    opened(with(program, {narrower}), "a view edit in passes over a game that holds four real corners");
    refused_for(
        with(program, {narrower, first_frame, "--start-time=0"}),
        handed,
        "a view edit in a graph the application keeps over a game that holds four real corners");
    refused_for(
        with(program, {narrower, first_frame, "--start-time=60"}),
        handed,
        "a view edit in a graph made again over a game that holds four real corners");
    // With the board switched off nothing is drawn at them: the launch goes on, as a view edit with no board.
    opened(
        with(program, {narrower, first_frame, "--start-time=0", undrawn}),
        "the same kept graph with the board switched off");
    WriteFramedGame(game);
  }
  // The layout's variable on a launch that frames a view again: the desktop sets it on every launch of the
  // native runner, and a view edit is opened with it on both lines, as without it above (unit 30g's second
  // part, whose cases carry the variable).
  {
    const fs::path frames = games.parent_path() / "view-layout-frames";
    fs::create_directories(frames);
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    opened(with(program, {narrower, undrawn}), "a view edit under the layout's variable");
    opened(
        with(program, {narrower, "--stitching-calibration-only"}),
        "a view edit on the panorama's line under the layout's variable");
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    fs::remove_all(frames);
  }
  // The board's own camera behind a view edit (unit 31i, ScoreboardCameraLaunch.h): no launch has played it,
  // and it is refused by name in the view edit's own sentence, which is said ahead of the calibration's. The
  // camera is the game's own: a line that calibrates may not name one by its overlay. The row
  // also holds the seventh value of the start-up's line of a scoreboard on its way to the camera's question.
  {
    WriteFramedGame(game);
    const fs::path settings = game / "_hockeymon" / "config.yaml";
    std::stringstream text;
    text << std::ifstream(settings).rdbuf();
    std::string saved = text.str();
    const std::string zeros = "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
    const auto at = saved.find(zeros);
    Expect(at != std::string::npos, "the framed game's settings hold the board's line");
    if (at != std::string::npos) {
      saved.replace(
          at,
          zeros.size(),
          "  scoreboard: {camera: {enabled: true, files: [/nowhere/board.mp4], source_dimensions: [256, 128], "
          "polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}\n");
      std::ofstream(settings) << saved;
      const std::string filmed =
          "a scoreboard from its own camera behind a view framed again (rink.scoreboard.camera.enabled): no launch "
          "of the one application has played a scoreboard's camera behind a view edit";
      refused_for(with(program, {narrower}), filmed, "a view edit of a game whose scoreboard is its own camera");
    }
    WriteFramedGame(game);
  }
  {
    WriteFramedGame(game, "pipeline:\n  ds-playtracker:\n    private-properties: {rink-camera-enable: 1}\n");
    std::ofstream(game / "_hockeymon" / "rink-map.yaml") << "a map\n";
    refused_for(
        with(program, {narrower, undrawn}),
        "a camera framed by the rink map on a launch that frames its alignment again: the reviewed rink map of saved "
        "is of the view the launch replaces (" +
            seen + "), and rink-aware framing could not start behind the view edit",
        "a view edit of a game whose camera is framed by the rink map");
    opened(
        with(program, {narrower, "--stitching-calibration-only"}),
        "the panorama's line of that game, which frames nothing");
    WriteFramedGame(game);
  }
  // The stitching library's four switches: a reframe refuses a value it does not know where it begins, as a
  // solve does, and by then the configurator has staged the request under a new owner.
  for (const char* name :
       {"HM_STITCH_ARTIFACT_FORMAT",
        "HM_STITCH_VALIDATE_STAGED_FILES",
        "HM_STITCH_HANDOFF",
        "HM_STITCH_VERIFY_HANDOFF"}) {
    setenv(name, "2", 1);
    std::optional<int> finished;
    const std::string said = Says(name, [&] { finished = Start(with(program, {narrower, undrawn})); });
    const std::string begins =
        "The AMD application does not yet support a view edit the stitching library refuses where it begins: ";
    Expect(
        finished && *finished == 78 && said.rfind(begins, 0) == 0 && said.find(name) != std::string::npos,
        std::string("a view edit under a value of ") + name + " the library does not know: " + said);
    unsetenv(name);
  }
  // A frame plan the game does not keep: the maps' record names the plan its alignment was solved from, and
  // the game's settings name none. The library's staging would refuse the source behind the claim.
  {
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=10\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\nmapping-backend=nona\nprojection=general-panini\n"
           "projection-parameters=100,0,0\nprojection-auto-fov=1\nprojection-horizontal-fov=195\n"
           "projection-auto-canvas=1\nprojection-auto-crop=0\ncamera-configuration=auto\n"
           "camera-horizontal-fov=125\ncamera-vertical-fov=70\ncontrol-point-matcher=akaze-hamming\n"
           "akaze-calibration-fingerprint=absent\nprojection-rotation-0=0\nprojection-rotation-1=0\n"
           "projection-rotation-2=0\nprojection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\n"
           "projection-crop-3=1\ncontrol-point-resolution=2k\ncalibration-frame-selection="
        << std::string(64, 'a') << "\ncalibration-frame-diagnostics=representative=0;pooled=0;accepted=10\n";
    refused_for(
        with(program, {narrower, undrawn}),
        "calibrating for a view that is not the game's own: the saved alignment of " + again +
            ", and Player frame selection: invalid plan YAML: expected a map",
        "a view edit of an alignment solved from a frame plan the game does not keep");
    WriteFramedGame(game);
  }
  // A BENCHMARK OF A GAME WHOSE LOWER LAYER NAMES A VIEW: the account's settings name a width that the saved
  // maps' record does not, for which the configurator frames the alignment again. A benchmark plays a saved
  // calibration and makes none: either benchmark's line is refused by the game's name, where the start-up
  // before this unit saw a playback and the launch ended in the configurator.
  {
    const fs::path account = games.parent_path() / "home" / ".hstream" / "hstream.yaml";
    fs::create_directories(account.parent_path());
    std::ofstream(account) << "stitching: {max_output_width: 1536}\n";
    const std::string limits =
        "a view edit the configurator stages: the saved maps are of other limits than the launch's";
    const std::vector<std::string> stitching = with(program, {"--benchmark-stitching-only", "-t=1"});
    refused_for(
        stitching,
        "the stitching benchmark of a game that would be calibrated first: saved (" + limits +
            "): the benchmark plays a saved calibration",
        "the stitching benchmark of a game whose account names another width than its maps' record");
    refused_for(
        with(
            {"p", "--benchmark-detection"},
            {"-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--time-limit=86400"}),
        "the detection benchmark of a game that would be calibrated first: saved (" + limits +
            "): the benchmark plays a saved calibration",
        "the detection benchmark of that game");
    std::error_code gone;
    fs::remove(account, gone);
    opened(stitching, "the stitching benchmark of that game where no layer names a width");
  }
  // A SAVED REQUEST the configurator staged from the line's width, as a stop inside its reframe leaves it:
  // pending from the stage that frames under the request's owner, the width in the game's own settings.
  // The same line is the request's own and is opened; a line that names another width is refused.
  {
    const std::string hash(64, 'b');
    WriteFramedGame(
        game,
        "stitching: {max_output_width: 1536}\n",
        "    status: pending\n"
        "    stale_from: canvas\n"
        "    invalidation_id: view\n"
        "    reframe: {version: 1, source_generation: generation, source_owner: solve, desired_owner: view, "
        "source_diagnostics: '', source_solver: {control_point_selection: quality-coverage}, source_view: "
        "{projection: general-panini, max_output_width: 0}, source_backend_generation: {invalidation_id: solve}, "
        "desired_view: {projection: general-panini, max_output_width: 1536}, source_image_sha256: [" +
            hash + ", " + hash + "]}\n");
    opened(with(program, {narrower, undrawn}), "a saved request on the line that names the width it asks for");
    opened(with(program, {undrawn}), "and on a line that names none");
    refused_for(
        with(program, {"--options=stitching.max_output_width=1024", undrawn}),
        "calibrating a game whose view edit is pending: saved saves a request to frame its alignment again "
        "(hstream_ui.stitching_calibration.reframe), and the launch's options or overlay name another canvas width "
        "than the request's (stitching.max_output_width: 1024, the request's 1536), for which the configurator would "
        "stage the request again: a saved request is played as it was saved",
        "a saved request on a line that names another width");
    // An exported job of the game that saves the request (unit 31j, JobLaunch.h): refused by the job's name,
    // as a job whose line stages one is (above), with the start-up's words for what it sees between.
    {
      const fs::path manifest = games.parent_path() / "framed-job-run.yaml";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      std::vector<std::string> job = program;
      job.back() = "--enable-sinks=ENCODE_PROGRAM_4K_FILE";
      const std::string what = "an exported job of a game that saves a request to frame its alignment again";
      std::optional<int> finished;
      const std::string said = Says(what, [&] { finished = Start(with(job, {"--encode-job", undrawn})); });
      const std::string head =
          "The AMD application does not yet support an encode job of a game that would be calibrated first: saved (";
      const std::string tail = "): a job frames no saved alignment again (hm::application::StartUp)\n";
      Expect(finished && *finished == 78, what + ": refused with 78");
      Expect(
          said.rfind(head, 0) == 0 && said.size() > head.size() + tail.size() &&
              said.compare(said.size() - tail.size(), tail.size(), tail) == 0,
          what + ": " + said);
      fs::remove(manifest);
      unsetenv("HSTREAM_JOB_MANIFEST");
    }
  }
  WriteMaskedGame(game);
}

// ---- The scoreboard's other doors (unit 30d) ----

// What the start-up reads as the application's configurator does, on every line it opens, and the corners
// its cropper would look for in the game's own file. Asked after ThePlayerScansLines, in the environment it
// leaves.
void TheScoreboardsOtherDoors(const fs::path& games) {
  const fs::path game = games / "saved";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  const auto with = [](std::vector<std::string> line, const std::vector<std::string>& more) {
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const std::vector<std::string> panorama = with(program, {"--stitching-calibration-only"});
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  // A refusal whose words begin so: a reader's own words follow them.
  const auto refused_beginning = [&](
                                     const std::vector<std::string>& line,
                                     const std::string& words,
                                     const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said.rfind("The AMD application does not yet support " + words, 0) == 0, why + ": " + said);
  };
  const std::string cannot =
      "a launch whose scoreboard camera's settings the application cannot read once the game is claimed: ";
  const std::string hidden = "--options=pipeline.hmplaycropper.show-scoreboard=0";

  // THE CAMERA'S SWITCH is read by the configurator on every line, whatever the launch does with a board, in
  // no handler: a switch that is no boolean would end the process with the game claimed. The launcher's
  // readers refuse it only where the board is drawn or read.
  WriteMaskedGame(game);
  opened(with(program, {hidden}), "Program with its board hidden");
  for (const char* value : {"0", "1", "perhaps"}) {
    const std::string option = std::string("--options=rink.scoreboard.camera.enabled=") + value;
    refused_beginning(
        with(program, {hidden, option}),
        cannot + "rink.scoreboard.camera.enabled is no boolean (",
        std::string("Program with its board hidden and a camera's switch that is ") + value);
    refused_beginning(
        with(program, {"--options=rink.scoreboard.display=none", option}),
        cannot + "rink.scoreboard.camera.enabled is no boolean (",
        std::string("Program with no board displayed and a camera's switch that is ") + value);
    refused_beginning(
        with(panorama, {option}),
        cannot + "rink.scoreboard.camera.enabled is no boolean (",
        std::string("the panorama's line with a camera's switch that is ") + value);
  }
  opened(with(program, {"--options=rink.scoreboard.display=none"}), "Program with no board displayed");
  opened(with(program, {hidden, "--options=rink.scoreboard.camera.enabled=false"}), "a switch that reads");

  // WHAT THE CONFIGURATOR'S MAPPING REFUSES of a board that is neither drawn nor read (the two sizes, the
  // scale, the position, the two flips, the corners' shape) the start-up does not ask: the launcher asks
  // nothing of those settings there and plays, and the application's configurator ends such a launch in
  // order once the game is claimed (amd_resolved_document_test holds its nine sentences; the scoreboard's
  // case `hidden_scale` launches one).
  opened(
      with(program, {hidden, "--options=rink.scoreboard.scoreboard_scale=-1"}),
      "a hidden, unread board with a scale that is not positive");

  // THE LAYOUT PREVIEW'S SIZE is read so where the layout's variable asks for a paused run's picture.
  {
    const std::string sized = "--options=rink.scoreboard.camera.preview_max_dimension=wide";
    opened(with(program, {hidden, sized}), "a size that is no number, without the layout's variable");
    const fs::path frames = games.parent_path() / "layout-frames-of-a-size";
    fs::create_directories(frames);
    setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
    refused_beginning(
        with(program, {hidden, sized}),
        cannot + "rink.scoreboard.camera.preview_max_dimension is no whole number (",
        "Program with the layout's variable and a size that is no number");
    refused_beginning(
        with(panorama, {sized}),
        cannot + "rink.scoreboard.camera.preview_max_dimension is no whole number (",
        "the panorama's line with the layout's variable and a size that is no number");
    opened(
        with(program, {hidden, "--options=rink.scoreboard.camera.preview_max_dimension=1024"}),
        "the layout's variable and a size that is a whole number");
    unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  }

  // THE FOUR ZEROS BY A LAYER THAT IS NOT THE GAME'S OWN FILE. The configurator hands the cropper no corners
  // for them, and the cropper then reads the game's own file: over a game whose own file holds none it asks
  // at its first picture, and a launch that would end there is refused before the claim.
  {
    const std::string ends =
        "a launch that would end at its first picture: the launch draws or reads a scoreboard, saved has no corners "
        "for it, and the scoreboard's selection would end there (";
    const fs::path zeros = games.parent_path() / "zeros-by-an-overlay.yaml";
    std::ofstream(zeros) << "rink:\n  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
    const std::vector<std::string> overlaid = with(program, {"--settings-overlay", zeros.string()});
    const fs::path layout = games.parent_path() / "reader-of-the-zeros.json";
    std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                          << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
    const std::string read = "--options=rink.scoreboard.readings.layout=" + layout.string();
    // The game's own file holds no corners.
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: null}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    opened(overlaid, "the zeros by an overlay over a game without corners, with an operator to ask");
    Expect(
        hm::application::amd::StartUpKept().asks_at_first_picture,
        "the zeros by an overlay over a game without corners: the launch asks at its first picture");
    const std::string unselected =
        "Scoreboard readings require saved scoreboard corners. Select the board before running with prompts "
        "disabled.";
    for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(unattended, "1", 1);
      refused_beginning(
          with(overlaid, {read}),
          ends + unselected + ")",
          std::string("the zeros by an overlay, a layout and nobody to ask: ") + unattended);
      unsetenv(unattended);
    }
    setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
    refused_beginning(
        overlaid,
        ends + "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0)",
        "the zeros by an overlay under a bind host the selector turns down");
    unsetenv("HM_SCOREBOARD_BIND_HOST");
    // The game's own file holds the zeros, or corners: nobody is asked.
    WriteMaskedGame(game);
    setenv("HM_NO_SCOREBOARD", "1", 1);
    opened(with(overlaid, {read}), "the zeros by an overlay over the game's own zeros, with nobody to ask");
    unsetenv("HM_NO_SCOREBOARD");
    Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "such a launch asks nobody");

    // THE CONVERSE: A NULL BY A LAYER ABOVE A GAME WHOSE OWN FILE HOLDS CORNERS. The configurator takes the
    // cropper's key out for a null as for the zeros, the cropper reads the game's own file, finds its four
    // points and asks nobody: each of the three lines is played.
    const fs::path none = games.parent_path() / "no-corners-by-an-overlay.yaml";
    std::ofstream(none) << "rink:\n  scoreboard: {perspective_polygon: ~}\n";
    const std::vector<std::string> nulled = with(program, {"--settings-overlay", none.string()});
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) +
            "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(unattended, "1", 1);
      opened(
          with(nulled, {read}),
          std::string("a null by an overlay over a game's corners, a layout and nobody to ask: ") + unattended);
      unsetenv(unattended);
      Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "such a launch asks nobody");
    }
    setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
    opened(nulled, "a null by an overlay over a game's corners, under a bind host the selector turns down");
    unsetenv("HM_SCOREBOARD_BIND_HOST");
    Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "such a launch asks nobody");
  }
  WriteMaskedGame(game);
}


// The selection's watch as the sources' side tells it (SelectionWatch.h, unit 30d), through the sources' seam
// and the sinks' question, with no device: a launch whose start-up says that it asks for its scoreboard's
// corners at its first picture owes that picture from the making of its sources, where its pipeline has a
// cropper, and a seek is refused until it is out; a pipeline without a cropper owes none; a launch that asks
// nobody owes none; a seek's replacement of the sources keeps what is owed; and a pipeline that is released
// owes nothing. Asked after TheScoreboardsOtherDoors, in the environment it leaves.
void TheSelectionsWatchAtTheSources(const fs::path& games, const Chapters& chapters) {
  namespace run = hm::application::amd::run;
  const fs::path game = games / "saved";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  const char* const kOwed =
      "A seek is not taken before the first picture of a launch that asks for the scoreboard's corners there\n";
  Application application;
  const auto preview = application.MakePreview();
  // The start-up's record of a launch of the saved game, with its own file's corners as given.
  const auto started = [&](const char* corners, const std::string& why) {
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) + "  scoreboard: {perspective_polygon: " + corners + "}\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(program); });
    Expect(!finished, why + ": the launch goes on");
  };
  // Whether a seek is admitted under the sink that discards, and what the side says of it.
  const auto seek = [](std::string* said) {
    gboolean admitted = FALSE;
    const std::string printed = Written(STDOUT_FILENO, [&] {
      *said = Written(STDERR_FILENO, [&] { admitted = sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    });
    Expect(printed.empty(), "the seek's question says nothing on the standard output: " + printed);
    return admitted != FALSE;
  };
  const auto taken = [&](const std::string& why) {
    std::string said;
    Expect(seek(&said) && said.empty(), why + ": the seek is taken: " + said);
  };
  const auto owed = [&](const std::string& why) {
    std::string said;
    Expect(!seek(&said) && said == kOwed, why + ": the seek is refused for the picture that is owed: " + said);
  };
  // The sources of a pipeline, made through the seam; released by the caller.
  const auto made = [&](const std::string& why, bool cropper) {
    const auto context = Context(games, "watched", chapters);
    application.stage_contexts[0] = {context};
    context->config.hmplaycropper_config.enable = cropper ? TRUE : FALSE;
    SilentButForTheMux(why, [&] {
      Expect(
          create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin),
          why + ": the sources are made");
    });
    return context;
  };
  const auto released = [&](const std::shared_ptr<HmApp>& context, const std::string& why) {
    Silent(why + ": the sources go", [&] { release_uri_playlist_generation_state(&context->pipeline.multi_src_bin); });
    application.stage_contexts[0].clear();
  };

  // A LAUNCH THAT ASKS at its first picture: a drawn board, a game whose own file holds no corners, an
  // operator to ask.
  started("~", "Program of a game without corners, with an operator to ask");
  Expect(hm::application::amd::StartUpKept().asks_at_first_picture, "the start-up's record says that the launch asks");
  {
    const std::string why = "a line that asks, its sources made with a cropper";
    const auto context = made(why, true);
    owed(why);
    // A seek's replacement of the sources keeps the pipeline, its cropper and what is owed.
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    if (hm::sources::Element(&bin)) {
      GstElement* pipeline = gst_pipeline_new(nullptr);
      Expect(gst_bin_add(GST_BIN(pipeline), hm::sources::Element(&bin)), why + ": a pipeline takes the element");
      Silent(why + ": a seek's removal", [&] {
        Expect(hm::sources::SeekRemove(&bin, pipeline), "the source is taken out");
      });
      owed(why + ", while a seek has taken its source out");
      SilentButForTheMux(why + ": a seek's creation", [&] {
        Expect(
            hm::sources::SeekCreate(&bin, pipeline, 2, context->config.multi_source_config), "a new source is made");
      });
      owed(why + ", behind a seek's new source");
      // The new element is taken out of this test's pipeline again; the side keeps it until the release.
      if (GstElement* element = hm::sources::Element(&bin))
        gst_bin_remove(GST_BIN(pipeline), element);
      gst_object_unref(pipeline);
    }
    // The first picture is out: nothing is owed.
    const std::string picture = Written(STDOUT_FILENO, [] { run::PictureOut(0); });
    Expect(picture.rfind("HSTREAM_AMD_FRAME sequence=", 0) == 0, why + ": a picture's record: " + picture);
    taken(why + ", once a picture is out");
    released(context, why);
  }
  {
    const std::string why = "a line that asks, its sources made without a cropper";
    const auto context = made(why, false);
    taken(why);
    released(context, why);
  }
  {
    const std::string why = "a line that asks, its sources made with a cropper and released";
    const auto context = made(why, true);
    owed(why + ", before the release");
    released(context, why);
    taken(why);
  }
  // A LAUNCH THAT ASKS NOBODY: the game's own file holds corners.
  started("[[100, 50], [400, 50], [400, 150], [100, 150]]", "Program of a game with corners");
  Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "the start-up's record says that it asks nobody");
  {
    const std::string why = "a line that asks nobody, its sources made with a cropper";
    const auto context = made(why, true);
    taken(why);
    released(context, why);
  }
  WriteMaskedGame(game);
}

// The count at the cropper of a launch whose scoreboard is the board's own camera (unit 31i,
// CropperPairs.h), as the sources' side makes it: in such a launch alone, from the first event of the
// pipeline's first source on, and kept across a seek. The application's stop cancels that camera, and a
// cropper whose camera is cancelled ends its own stream and consumes the pairs that reach it: the source's
// count of the pairs that are out has them from the cropper's end on, so that a source that is finished
// ends in order behind the pairs it took, before a first pair too. The cropper here is a stand-in with the
// two pads, which takes every pair and hands on what the row says.
void TheCountAtACamerasCropper(const fs::path& games, const Chapters& chapters) {
  namespace run = hm::application::amd::run;
  const fs::path game = games / "saved";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  Application application;
  const auto preview = application.MakePreview();
  // The start-up's record of a launch of the saved game, with these lines of its scoreboard.
  const auto started = [&](const std::string& board, const std::string& why) {
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            "    rink_mask_status: complete\n"
            "rink:\n" +
            std::string(kMaskFrame) + board);
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    std::optional<int> finished = 1;
    const std::string said = Says(why, [&] { finished = Start(program); });
    Expect(!finished, why + ": the launch goes on: " + said);
  };
  // A pipeline's sources made through the seam, with a stand-in at the context's cropper.
  struct Watched {
    std::shared_ptr<HmApp> context;
    GstElement* cropper = nullptr;
    GstPad* in = nullptr;
    GstPad* out = nullptr;
    // What takes what the stand-in hands on, and what reached it, in its order: "picture", a camera's end as
    // "end-N", the plain end as "end".
    GstPad* collector = nullptr;
    std::shared_ptr<std::string> left = std::make_shared<std::string>();
    int probes() const {
      return GST_PAD(in)->num_probes + GST_PAD(out)->num_probes;
    }
  };
  const auto made = [&](const std::string& why) {
    Watched watched;
    watched.context = Context(games, "counted", chapters);
    application.stage_contexts[0] = {watched.context};
    watched.context->config.hmplaycropper_config.enable = TRUE;
    watched.cropper = gst_bin_new("stand-in-cropper");
    gst_object_ref_sink(watched.cropper);
    watched.in = gst_pad_new("sink", GST_PAD_SINK);
    watched.out = gst_pad_new("src", GST_PAD_SRC);
    gst_pad_set_chain_function(
        watched.in, +[](GstPad*, GstObject*, GstBuffer* buffer) {
          gst_buffer_unref(buffer);
          return GST_FLOW_OK;
        });
    gst_pad_set_active(watched.in, TRUE);
    gst_pad_set_active(watched.out, TRUE);
    gst_element_add_pad(watched.cropper, watched.in);
    gst_element_add_pad(watched.cropper, watched.out);
    watched.collector = GST_PAD(gst_object_ref_sink(gst_pad_new("collector", GST_PAD_SINK)));
    gst_pad_set_element_private(watched.collector, watched.left.get());
    gst_pad_set_chain_function(
        watched.collector, +[](GstPad* pad, GstObject*, GstBuffer* buffer) {
          auto* left = static_cast<std::string*>(gst_pad_get_element_private(pad));
          *left += (left->empty() ? "" : " ") + std::string("picture");
          gst_buffer_unref(buffer);
          return GST_FLOW_OK;
        });
    gst_pad_set_event_function(
        watched.collector, +[](GstPad* pad, GstObject*, GstEvent* event) -> gboolean {
          auto* left = static_cast<std::string*>(gst_pad_get_element_private(pad));
          if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
            *left += (left->empty() ? "" : " ") + std::string("end");
          } else if (static_cast<guint>(GST_EVENT_TYPE(event)) == static_cast<guint>(GST_NVEVENT_STREAM_EOS)) {
            guint camera = 0;
            gst_nvevent_parse_stream_eos(event, &camera);
            *left += (left->empty() ? "" : " ") + ("end-" + std::to_string(camera));
          }
          gst_event_unref(event);
          return TRUE;
        });
    gst_pad_set_active(watched.collector, TRUE);
    gst_pad_link(watched.out, watched.collector);
    watched.context->pipeline.common_elements.hmplaycropper_bin.playcropper = watched.cropper;
    SilentButForTheMux(why, [&] {
      Expect(
          create_multi_source_bin(
              2, watched.context->config.multi_source_config, &watched.context->pipeline.multi_src_bin),
          why + ": the sources are made");
    });
    return watched;
  };
  // The sources go; the stand-in stays until `gone`, so that a row can look at its pads behind the release.
  const auto released = [&](Watched& watched, const std::string& why) {
    Silent(why + ": the sources go", [&] {
      release_uri_playlist_generation_state(&watched.context->pipeline.multi_src_bin);
    });
    watched.context->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
    application.stage_contexts[0].clear();
  };
  const auto gone = [](Watched& watched) {
    gst_pad_set_active(watched.collector, FALSE);
    gst_object_unref(watched.cropper);
    gst_object_unref(watched.collector);
    watched.cropper = nullptr;
    watched.in = watched.out = watched.collector = nullptr;
  };
  // The source's first event down its pad, as its own thread sends one: what is watched is watched from it.
  const auto first_event = [](GstElement* source) {
    GstPad* pad = gst_element_get_static_pad(source, "src");
    if (!pad)
      return false;
    gst_pad_set_active(pad, TRUE);
    gst_pad_push_event(pad, gst_event_new_stream_start("stand-in"));
    gst_pad_set_active(pad, FALSE);
    gst_object_unref(pad);
    return true;
  };
  // What the stand-in does: takes a pair, hands a picture on, ends its own stream, takes a seek's flush.
  const auto begin = [](const Watched& watched) {
    gst_pad_send_event(watched.in, gst_event_new_stream_start("stand-in-pairs"));
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_send_event(watched.in, gst_event_new_segment(&segment));
    gst_pad_push_event(watched.out, gst_event_new_stream_start("stand-in-pictures"));
    gst_pad_push_event(watched.out, gst_event_new_segment(&segment));
  };
  const auto take = [](const Watched& watched) { return gst_pad_chain(watched.in, gst_buffer_new()); };
  const auto hand_on = [](const Watched& watched) { gst_pad_push(watched.out, gst_buffer_new()); };
  const auto end_itself = [](const Watched& watched) { gst_pad_push_event(watched.out, gst_event_new_eos()); };
  const auto flush = [&](const Watched& watched) {
    gst_pad_send_event(watched.in, gst_event_new_flush_start());
    gst_pad_send_event(watched.in, gst_event_new_flush_stop(TRUE));
    gst_pad_push_event(watched.out, gst_event_new_flush_start());
    gst_pad_push_event(watched.out, gst_event_new_flush_stop(TRUE));
    begin(watched);
  };
  const auto pairs_out = [](const Watched& watched) -> uint64_t {
    GstElement* source = hm::sources::Element(&watched.context->pipeline.multi_src_bin);
    const auto* settings = source ? VaStereoSourceElement::Settings(source) : nullptr;
    return settings && settings->pairs_out ? settings->pairs_out() : G_MAXUINT64;
  };

  // A LAUNCH WITHOUT THE CAMERA: a board at saved corners. Its cropper is given no probe, before the source's
  // first event and behind it, and what that cropper consumes is not counted: the source's count is master's.
  started(
      "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n",
      "Program of a game whose board is drawn at saved corners");
  Expect(!hm::application::amd::StartUpKept().scoreboard_camera, "the start-up's record says no camera");
  {
    const std::string why = "a launch without the camera, its sources made with a cropper";
    Watched watched = made(why);
    GstElement* source = hm::sources::Element(&watched.context->pipeline.multi_src_bin);
    Expect(watched.probes() == 0, why + ": no probe at the cropper before the source's first event");
    Expect(source && first_event(source), why + ": the source's first event");
    Expect(watched.probes() == 0, why + ": and none behind it");
    begin(watched);
    const uint64_t before = pairs_out(watched);
    take(watched);
    take(watched);
    end_itself(watched);
    take(watched);
    Expect(
        pairs_out(watched) == before,
        why + ": pairs its cropper consumed are not counted: " + std::to_string(pairs_out(watched) - before));
    Expect(*watched.left == "end", why + ": and its cropper's own end goes on alone, nothing sent: " + *watched.left);
    released(watched, why);
    gone(watched);
  }

  // A LAUNCH WHOSE SCOREBOARD IS THE CAMERA: a recorded camera with its crop over one of the test's recordings.
  started(
      "  scoreboard: {camera: {enabled: true, files: [\"" + chapters.right.string() +
          "\"], source_dimensions: [256, 128], polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}\n",
      "Program of a game whose scoreboard is its own camera");
  Expect(hm::application::amd::StartUpKept().scoreboard_camera, "the start-up's record says the camera");
  // THE LINE'S OWN VALUES of a camera's launch reach the camera's question through the start-up's line of a
  // scoreboard, which is filled by name: whether the launch writes an archive or shows a preview, where the
  // line says it plays from, and whether it frames a saved alignment again. The camera's own line is filled
  // from them by name.
  {
    const auto with = [&](std::vector<std::string> line, const std::vector<std::string>& more) {
      line.insert(line.end(), more.begin(), more.end());
      return line;
    };
    const auto asked = [&](const std::vector<std::string>& line, const std::string& why) {
      std::optional<int> finished = 1;
      const std::string said = Says(why, [&] { finished = Start(line); });
      return std::pair<std::optional<int>, std::string>(finished, said);
    };
    const std::vector<std::string> archived{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"};
    // The recording is sixteen pictures at fifty a second: a line that starts a second in starts past its end.
    {
      const std::string why = "a camera's launch from a second in, past the camera's recording";
      const auto [finished, said] = asked(with(program, {"--start-time=1"}), why);
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said.find("a launch that would end at its first picture: the scoreboard camera's recording is ") !=
                  std::string::npos &&
              said.find(
                  ", and the launch starts 1.000 s into it (No scoreboard frame covers the requested output "
                  "time)") != std::string::npos,
          why + ": " + said);
    }
    // A rink mask of another time is made in passes, which discard: no launch has played a camera behind a
    // calibration, and it is refused by name, into the sink that discards in one sentence and under an archive
    // in another; the same archive of the game as it is saved, which calibrates nothing, is opened.
    const std::string timed = "--options=stitching.rink_mask_frame_time=-2";
    {
      const std::string why = "a camera behind a calibration, into the sink that discards";
      const auto [finished, said] = asked(with(program, {timed}), why);
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said ==
              Refusal(
                  "hm::application::StartUp",
                  "a scoreboard from its own camera behind a calibration (rink.scoreboard.camera.enabled): no launch "
                  "of the one application has played a scoreboard's camera behind a calibration"),
          why + ": " + said);
    }
    {
      const std::string why = "a camera behind a calibration, into an archive";
      const auto [finished, said] = asked(with(archived, {timed}), why);
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said ==
              Refusal(
                  "hm::application::StartUp",
                  "a scoreboard from its own camera behind a calibration, with an archive or a preview on the launch "
                  "(rink.scoreboard.camera.enabled)"),
          why + ": " + said);
    }
    {
      const std::string why = "a camera into an archive, of a game that calibrates nothing";
      const auto [finished, said] = asked(archived, why);
      Expect(!finished, why + ": the launch goes on: " + said);
    }
    // The panorama's line has no cropper and decodes no camera: a launch of it that calibrates a game whose
    // settings hold a camera is not asked the camera's question, and goes on. By this row; no launch on a
    // device.
    {
      const std::string why = "the panorama's line with its ice mask of another time, of a game with a camera";
      const auto [finished, said] = asked(
          {"p",
           "-g",
           "saved",
           "--enable-sources=URI-MULTIPLE",
           "--enable-sinks=FAKE",
           "--stitching-calibration-only",
           "--stitching-calibration-with-ice-mask",
           timed},
          why);
      Expect(!finished, why + ": the launch goes on: " + said);
    }
    // THE BOARD'S PLAN, which the cropper makes at its first picture, is asked before the claim with the
    // library's own function: a board so narrow that its aspect-adjusted height falls under two pixels is
    // refused in the library's sentence. The launcher's resolver, which checks the two sizes alone, takes it.
    {
      const std::string why = "a camera's board four pixels wide";
      const auto [finished, said] = asked(with(program, {"--options=rink.scoreboard.projected_width=4"}), why);
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said ==
              Refusal(
                  "hm::application::StartUp",
                  "a launch that would end at its first picture: the scoreboard camera's board cannot be placed in "
                  "Program's picture (Scoreboard aspect-adjusted height exceeds output)"),
          why + ": " + said);
    }
    // WHAT ASKS THE CAMERA of a recording that has ended before the start. The camera's offset puts the game's
    // beginning five seconds into a recording of a third of a second. A board that is drawn asks, and the run
    // would end at its first picture. A hidden board with no layout asks nothing: its launch goes on. Under
    // the variable of the layout's editor the editor asks for that board too, and the launch is refused in
    // the editor's own sentence: the variable reaches the camera's question by name.
    {
      const std::string late = "--options=rink.scoreboard.camera.start_offset=00:00:05.0000";
      const std::string hidden = "--options=pipeline.hmplaycropper.show-scoreboard=0";
      {
        const std::string why = "a camera's drawn board whose recording has ended";
        const auto [finished, said] = asked(with(program, {late}), why);
        Expect(finished && *finished == 78, why + ": refused with 78");
        Expect(
            said.find("a launch that would end at its first picture: the scoreboard camera's recording is ") !=
                    std::string::npos &&
                said.find(", and the launch starts 5.000 s into it (No scoreboard frame covers") != std::string::npos,
            why + ": " + said);
      }
      {
        const std::string why = "a camera's hidden board whose recording has ended, with no variable";
        const auto [finished, said] = asked(with(program, {late, hidden}), why);
        Expect(!finished, why + ": nothing asks the camera, and the launch goes on: " + said);
      }
      const fs::path frames = games.parent_path() / "camera-layout-frames";
      fs::create_directories(frames);
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", frames.c_str(), 1);
      {
        const std::string why = "a camera's hidden board whose recording has ended, under the editor's variable";
        const auto [finished, said] = asked(with(program, {late, hidden}), why);
        Expect(finished && *finished == 78, why + ": refused with 78");
        Expect(
            said.find(
                "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) "
                "from a scoreboard camera whose recording has ended: the scoreboard camera's recording is ") !=
                    std::string::npos &&
                said.find(", and the launch starts 5.000 s into it; the board is neither drawn nor read") !=
                    std::string::npos,
            why + ": " + said);
      }
      {
        const std::string why = "a camera's hidden board whose recording covers the start, under the editor's variable";
        const auto [finished, said] = asked(with(program, {hidden}), why);
        Expect(!finished, why + ": the launch goes on: " + said);
      }
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    }
    // The launches above leave the start-up's record as the first one made it: the game is opened again.
    std::optional<int> finished = 1;
    const std::string said = Says("the camera's launch once more", [&] { finished = Start(program); });
    Expect(!finished, "the camera's launch once more: the launch goes on: " + said);
    Expect(hm::application::amd::StartUpKept().scoreboard_camera, "the start-up's record says the camera again");
  }
  {
    const std::string why = "a camera's launch, its sources made with a cropper";
    Watched watched = made(why);
    NvDsSrcParentBin& bin = watched.context->pipeline.multi_src_bin;
    GstElement* source = hm::sources::Element(&bin);
    Expect(watched.probes() == 0, why + ": no probe at the cropper before the source's first event");
    begin(watched);
    const uint64_t before = pairs_out(watched);
    // Before the source's first event nothing watches the cropper: what it takes is not counted.
    take(watched);
    end_itself(watched);
    Expect(pairs_out(watched) == before, why + ": before the source's first event the cropper is not watched");
    Expect(*watched.left == "end", why + ": and nothing is sent for its end: " + *watched.left);
    flush(watched);
    watched.left->clear();
    Expect(source && first_event(source), why + ": the source's first event");
    Expect(
        watched.probes() == 2, why + ": one probe at each of the cropper's pads: " + std::to_string(watched.probes()));
    Expect(source && first_event(source) && watched.probes() == 2, why + ": a second event adds none");
    // The run plays: every pair the cropper takes it hands on, and the count adds nothing to the pictures.
    for (int pair = 0; pair < 3; ++pair) {
      take(watched);
      hand_on(watched);
    }
    Expect(pairs_out(watched) == before, why + ": a cropper that hands on every pair adds nothing");
    // A STOP WHILE THE CROPPER HOLDS PAIRS. Two pairs are inside when the camera is cancelled: the cropper
    // takes the first for its stream's end, sends the end on and hands on neither; a third reaches it behind
    // the end. The three count as out, each from the moment it will not come.
    take(watched);
    take(watched);
    Expect(pairs_out(watched) == before, why + ": two pairs inside a cropper that has not ended are not out");
    end_itself(watched);
    Expect(
        pairs_out(watched) == before + 2,
        why +
            ": behind its own end the two pairs it holds count as out: " + std::to_string(pairs_out(watched) - before));
    // That end is a plain one, which the batch demux behind a cropper drops: each camera's end is sent to the
    // cropper's peer ahead of it, behind the last picture, once a camera of the bin's.
    Expect(
        *watched.left == "picture picture picture end-0 end-1 end",
        why + ": the three pictures, each camera's end, the plain end: " + *watched.left);
    take(watched);
    Expect(
        pairs_out(watched) == before + 3,
        why + ": and a pair it takes behind its end: " + std::to_string(pairs_out(watched) - before));
    // The application's stop at the sources' seam is master's: the source is finished. This one never started.
    Silent(why + ": the stop", [&] { stop_uri_playlist_sources_gracefully(&bin); });
    Expect(pairs_out(watched) == before + 3, why + ": the stop's function changes no count");

    // A SEEK replaces the source and keeps the pipeline, its cropper and the count; the flush begins the
    // count anew, as the run's pictures begin anew with the seek's source.
    if (source) {
      GstElement* pipeline = gst_pipeline_new(nullptr);
      Expect(gst_bin_add(GST_BIN(pipeline), source), why + ": a pipeline takes the element");
      Silent(why + ": a seek's removal", [&] {
        Expect(hm::sources::SeekRemove(&bin, pipeline), "the source is taken out");
      });
      Expect(watched.probes() == 2, why + ": the probes stay while a seek has taken the source out");
      flush(watched);
      SilentButForTheMux(why + ": a seek's creation", [&] {
        Expect(
            hm::sources::SeekCreate(&bin, pipeline, 2, watched.context->config.multi_source_config),
            "a new source is made");
      });
      Expect(watched.probes() == 2, why + ": a seek's source finds the cropper watched, and adds no probe");
      GstElement* sought = hm::sources::Element(&bin);
      Expect(sought && first_event(sought) && watched.probes() == 2, why + ": nor does its first event");
      const uint64_t behind = pairs_out(watched);
      Expect(
          behind == run::PicturesOut(),
          why + ": behind the flush the count is the pictures alone: " + std::to_string(behind));
      // A STOP BEFORE A FIRST PAIR of the seek's source: a finished source hands its first pair on, the
      // cancelled cropper takes it for its end, and that one pair counts as out: the source's count closes
      // and its end is queued, where an interrupted source would have none.
      watched.left->clear();
      take(watched);
      end_itself(watched);
      Expect(
          *watched.left == "end-0 end-1 end",
          why + ": behind the flush the cropper's own end has its cameras' ends again: " + *watched.left);
      Expect(
          pairs_out(watched) == behind + 1,
          why + ": a first pair that met a cancelled camera counts as out: " +
              std::to_string(pairs_out(watched) - behind));
      if (sought)
        gst_bin_remove(GST_BIN(pipeline), sought);
      gst_object_unref(pipeline);
    }
    released(watched, why);
    Expect(watched.probes() == 0, why + ": the release ends the count, and its probes go");
    gone(watched);
  }
  {
    // A graph of the same launch that has no cropper, a pass of a calibration: nothing to count.
    const std::string why = "a camera's launch, its sources made without a cropper";
    const auto context = Context(games, "counted", chapters);
    application.stage_contexts[0] = {context};
    context->config.hmplaycropper_config.enable = FALSE;
    GstElement* cropper = gst_bin_new("stand-in-cropper");
    gst_object_ref_sink(cropper);
    GstPad* in = gst_pad_new("sink", GST_PAD_SINK);
    GstPad* out = gst_pad_new("src", GST_PAD_SRC);
    gst_element_add_pad(cropper, in);
    gst_element_add_pad(cropper, out);
    context->pipeline.common_elements.hmplaycropper_bin.playcropper = cropper;
    SilentButForTheMux(why, [&] {
      Expect(
          create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin),
          why + ": the sources are made");
    });
    GstElement* source = hm::sources::Element(&context->pipeline.multi_src_bin);
    Expect(source && first_event(source), why + ": the source's first event");
    Expect(GST_PAD(in)->num_probes + GST_PAD(out)->num_probes == 0, why + ": no probe at an element it does not use");
    Silent(why + ": the sources go", [&] { release_uri_playlist_generation_state(&context->pipeline.multi_src_bin); });
    context->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
    gst_object_unref(cropper);
    application.stage_contexts[0].clear();
  }
  WriteMaskedGame(game);
}

// An exported job (unit 31g, JobLaunch.h): the line `hstream-job` writes, which is Program's line into
// archives in a managed run with the job's flag. The start-up opens it as it opens that line without the
// flag, with the launcher's reading made of the line without it; what a job's line may not hold is refused
// by its name before that reading is looked at; and every other refusal of a job is its line's own.
void TheExportedJob(const fs::path& games) {
  for (const char* name :
       {"HSTREAM_JOB_MANIFEST",
        "HSTREAM_BATCH_PREVIEW_DIR",
        "HSTREAM_RINK_MASK_PAINT_FLOW",
        "HSTREAM_RINK_LEVELING_FLOW",
        "HSTREAM_PROJECTION_CROP_FLOW",
        "HSTREAM_CALIBRATION_PENDING",
        "HSTREAM_CALIBRATION_INVALIDATION_ID",
        "HSTREAM_AMD_PROGRAM_RUNNER",
        "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",
        "HSTREAM_UI_PARENT_PID",
        "HSTREAM_UI_PREVIEW_OVERLAYS",
        "HM_NO_SCOREBOARD",
        "HSTREAM_PROGRAM_BATCH",
        "HM_SCOREBOARD_BIND_HOST",
        "HM_SCOREBOARD_ALLOW_REMOTE",
        "HM_SCOREBOARD_PUBLIC_HOST"})
    unsetenv(name);
  const fs::path game = games / "saved";
  // A game that plays Program: its calibration complete, its rink mask with the frame it was made from, a
  // record of its maps that reads, and its scoreboard switched off.
  const std::string board_off = "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n";
  const auto plays = [&](bool with_its_mask, const std::string& board) {
    WriteGame(
        game,
        std::string(kCompleteSettings) +
            (with_its_mask ? "    rink_mask_status: complete\nrink:\n" + kMaskFrame : std::string("rink:\n")) + board);
    if (with_its_mask)
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
  };
  plays(true, board_off);
  const auto job = [](const std::string& sinks, std::vector<std::string> more = {}) {
    std::vector<std::string> line{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--encode-job"};
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto asked = [](const std::vector<std::string>& line) {
    std::string words;
    for (size_t word = 1; word < line.size(); ++word)
      words += (word > 1 ? " " : "") + line[word];
    return words;
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  const auto refused_for = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": " + said);
  };
  // Refused as a launch: by the form of the line that the reading names, with the job's flag as without it
  // (unit 31h), or, where no word of the line is such a form, by the whole line's words.
  const auto refused = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == RefusedAsALaunch(line), why + ": refused as a launch: " + said);
  };
  const std::vector<std::string> bare = job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.hmaudio.enable=1"});
  const std::vector<std::string> stitched_only =
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false"});
  const std::string four = "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE";
  const std::string direct =
      "an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script hstream-job "
      "exports";
  const std::string watched =
      "watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job without "
      "--watch-program";
  const auto no_encoder = [](const std::string& sink) {
    return "an encode job's line that names a sink that is no file encoder (" + sink +
        "): a job writes archives alone (ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, "
        "ENCODE_STITCHED_FILE)";
  };
  const std::string publishes_nothing =
      " needs a time limit and cannot run calibration, cleanup, scans, previews, pacing or publication";

  // No manifest: a job started without the finalizer, by name, whatever its sinks.
  refused_for(bare, direct, "the exporter's own line with no manifest");
  refused_for(job(four), direct, "a job into the four archives with no manifest");
  refused_for(stitched_only, direct, "the stitched-only job with no manifest");
  setenv("HSTREAM_JOB_MANIFEST", "", 1);
  refused_for(bare, direct, "a job under a manifest's name that is empty");

  // Under a manifest of a run into archives the job goes on, in each form of its line.
  const fs::path manifest = games.parent_path() / "job-run.yaml";
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
  opened(bare, "the exporter's own line: the 4K copy with the recorded sound");
  Expect(!hm::gpu_preview::renderer_available(), "a job has no renderer");
  Expect(
      hm::application::amd::ahead::KeptPlays().has_value(),
      "Program's job keeps where its line plays from, as Program's line does (unit 24c)");
  opened(job(four), "a job into the four archives");
  opened(job("ENCODE_STITCHED_FILE,ENCODE_FILE"), "a job into the Program archive and the stitched one");
  opened(
      job("ENCODE_PROGRAM_4K_FILE", {"--options=hstream_ui.job.capture_telemetry=false"}),
      "a job whose game chose not to record");
  opened(
      job("ENCODE_PROGRAM_4K_FILE", {"--options=hstream_ui.job.capture_telemetry=true"}),
      "a job whose game chose to record");
  opened(
      job("ENCODE_PROGRAM_4K_FILE", {"--start-time=1", "-t=0.251", "--output-label=evening"}),
      "a job with a recipe's start, limit and label");
  opened(
      {"p", "--encode-job", "-g", "saved", "--enable-sources", "URI-MULTIPLE", "--enable-sinks", "ENCODE_FILE"},
      "the flag as the line's first word, the other words apart from their values");
  opened(job("ENCODE_FILE", {"--encode-job"}), "the flag twice");
  // The same line without the flag is the managed run the job's line is read as.
  opened(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      "the job's line without its flag: a managed run into the 4K copy");
  // The stitched-only job: the panorama's line into the stitched archive alone, as the exporter writes it.
  // The launcher's parser takes no archive on that line, so the same line without the job's flag is none.
  opened(stitched_only, "the stitched-only job, as the exporter writes it");
  Expect(!hm::application::amd::ahead::KeptPlays(), "the stitched-only job keeps no start (unit 24c)");
  opened(
      {"p",
       "--stitching-calibration-only",
       "--encode-job",
       "-g",
       "saved",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks",
       "ENCODE_STITCHED_FILE",
       "--start-time=1",
       "-t=0.251"},
      "the stitched-only job, its words in another order, with a start and a limit");
  refused(
      {"p",
       "-g",
       "saved",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks=ENCODE_STITCHED_FILE",
       "--stitching-calibration-only"},
      "the stitched archive on the panorama's line without the job's flag");
  refused(
      job("ENCODE_STITCHED_FILE,ENCODE_STITCHED_FILE", {"--stitching-calibration-only"}),
      "the stitched archive twice on the panorama's line of a job");
  refused(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--stitching-calibration-with-ice-mask"}),
      "the stitched-only job with the mask's option, which the launcher's parser takes on the panorama's line alone");
  // A container or a profile the line names for the stitched archive's sink and the AMD outputs do not
  // write: refused by name, as of a Program line's archives; the ones they write go on.
  refused_for(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=pipeline.sink5.container=2"}),
      "an archive in a container other than MP4 (pipeline.sink5.container)",
      "the stitched-only job in Matroska");
  refused_for(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=pipeline.sink5.profile=0"}),
      "an archive's profile that the AMD outputs do not write (pipeline.sink5.profile)",
      "the stitched-only job as HEVC Main");
  opened(
      job("ENCODE_STITCHED_FILE",
          {"--stitching-calibration-only",
           "--options=pipeline.sink5.container=1",
           "--options=pipeline.sink5.profile=1",
           "--options=pipeline.sink2.profile=0"}),
      "MP4 and Main 10 named for the stitched-only job's archive, and a profile for a sink that is not the line's");
  // The launcher's own bitrate key decides nothing of the stitched archive: the job goes on with it named.
  opened(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=runtime.amd.output.bitrate_kbps=30000"}),
      "the stitched-only job with the launcher's bitrate key named");
  // The rink map on the stitched-only job's archive (ArchiveRinkMap.h): the job goes on with the map on. The
  // sinks' side resolves the map's settings when it makes the archive's sink, behind the claim, so settings
  // the resolver refuses are refused here by name, with the map on and with it off, as Program's line's are.
  opened(
      job("ENCODE_STITCHED_FILE",
          {"--stitching-calibration-only",
           "--options=output.rink-map.enable=true",
           "--options=output.rink-map.size=compact",
           "--options=output.rink-map.position=upper-right"}),
      "the stitched-only job with the rink map on its archive");
  const std::string unmapped =
      "a stitched-only job whose rink map's settings do not resolve: Invalid output.rink-map size, position or "
      "pool-frames (2..32)";
  refused_for(
      job("ENCODE_STITCHED_FILE",
          {"--stitching-calibration-only",
           "--options=output.rink-map.enable=true",
           "--options=output.rink-map.size=huge"}),
      unmapped,
      "the stitched-only job with a rink map's size that its resolver does not take");
  refused_for(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=output.rink-map.pool-frames=1"}),
      unmapped,
      "the stitched-only job with a count of the map's pool frames that it does not take, the map off");
  // The launcher's outputs' settings (`runtime.amd.output`): the sinks' side reads the archive's keyframe
  // interval from them when it makes the archive's sink, behind the claim, so what their resolver refuses is
  // refused before it. The launcher's main ends every launch for such settings, and the line's remaining
  // forms ask them of every line as it resolves (unit 31h, LaunchForms.h, PlaybackTimesRefused): the form's
  // name answers, of either job, ahead of the stitched-only job's own question and of Program's line's.
  const std::string interval = "--options=runtime.amd.output.keyframe_interval=0";
  const std::string unread =
      "The AMD application does not take settings the AMD launcher ends a launch for (Invalid Program output "
      "configuration: Output setting must fit a positive integer: runtime.amd.output.keyframe_interval): correct "
      "the setting that sentence names (hm::application::StartUp)\n";
  for (const auto& line :
       {job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", interval}),
        job("ENCODE_PROGRAM_4K_FILE", {interval})}) {
    const std::string why = line.size() > 7 ? "the stitched-only job with a keyframe interval the outputs' resolver "
                                              "does not take"
                                            : "Program's job with the same interval";
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == unread, why + ": by the form's name: " + said);
  }

  // What a job's line may not hold, each by its name, before the launcher's reading is looked at.
  refused_for(job("FAKE"), no_encoder("FAKE"), "a job into the sink that discards");
  refused_for(job("RENDER,ENCODE_FILE"), no_encoder("RENDER"), "a job with the render sink beside its archive");
  refused_for(
      job("FAKE", {"--stitching-calibration-only"}),
      no_encoder("FAKE"),
      "the stitched playback's line with the job's flag");
  refused_for(
      job("ENCODE_STITCHED_FILE,ENCODE_FILE", {"--stitching-calibration-only"}),
      "a Stitching Calibration encode job with a Program archive (--encode-job with --stitching-calibration-only and "
      "ENCODE_FILE): Stitching Calibration encoding jobs can only save Archive Stitched",
      "a Program archive on the panorama's line of a job");
  refused_for(
      job("FAKE", {"--benchmark-detection", "-t=5"}),
      "an encode job that is a benchmark (--encode-job with --benchmark-detection): The detection benchmark" +
          publishes_nothing,
      "the detection benchmark's line with the job's flag");
  refused_for(
      job("FAKE", {"--benchmark-stitching-only", "-t=5"}),
      "an encode job that is a benchmark (--encode-job with --benchmark-stitching-only): The stitching benchmark" +
          publishes_nothing,
      "the stitching benchmark's line with the job's flag");
  // A player scan's line and a materialization's (unit 31f, ScanLaunch.h) with the job's flag. Every word of
  // either is a playback's since that unit, so the line comes to the job's question, which refuses it by
  // name; without the flag neither is a managed run's line, and under the manifest each is no line.
  const std::vector<std::string> scans_for_players{
      "--stitching-player-scan-output=" + (games.parent_path() / "job-scan.yaml").string(),
      "--stitching-player-scan-interval-ms=500",
      "--stitching-player-scan-frame-count=2",
      "--start-time=60",
      "-t=4"};
  refused_for(
      job("FAKE", scans_for_players),
      "an encode job that scans for players (--encode-job with --stitching-player-scan-output): a player scan "
      "writes its report and no archive",
      "a player scan's line with the job's flag");
  refused_for(
      job("ENCODE_FILE", {"--stitching-player-scan-frame-count=2"}),
      "an encode job that scans for players (--encode-job with --stitching-player-scan-frame-count): a player scan "
      "writes its report and no archive",
      "a job's line with one of a scan's numbers");
  refused(
      job("ENCODE_FILE", {"--stitching-player-scan-frame-count=02"}),
      "a job's line with a scan's number that is not written in plain digits, which is no playback's line");
  {
    std::vector<std::string> scan{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
    scan.insert(scan.end(), scans_for_players.begin(), scans_for_players.end());
    refused(scan, "the same scan's line without the job's flag, under a manifest: a scan is no managed run");
  }
  const std::vector<std::string> materializes{
      "--stitching-materialize-selected-frames", "--clean-expected-invalidation-id=another-calibration-run", "-t=1"};
  refused_for(
      job("FAKE", materializes),
      "an encode job that materializes selected frames (--encode-job with --stitching-materialize-selected-frames): "
      "Frame materialization cannot run previews, publication, scans, masks or cleanup",
      "a materialization's line with the job's flag");
  refused_for(
      job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--stitching-materialize-selected-frames"}),
      "an encode job that materializes selected frames (--encode-job with --stitching-materialize-selected-frames): "
      "Frame materialization cannot run previews, publication, scans, masks or cleanup",
      "the stitched-only job's line with the materialization's flag");
  // A browser's watch: the variable set, whatever it holds.
  for (const char* directory : {"", "/games/saved"}) {
    setenv("HSTREAM_BATCH_PREVIEW_DIR", directory, 1);
    refused_for(bare, watched, std::string("a job under a browser's watch [") + directory + "]");
    refused_for(
        stitched_only, watched, std::string("the stitched-only job under a browser's watch [") + directory + "]");
  }
  unsetenv("HSTREAM_BATCH_PREVIEW_DIR");
  // A structural file of the line's own is asked first, as of every line.
  refused_for(
      job("FAKE", {"-c", "x.yaml"}),
      "a structural file of the launch's own (--cfg-file x.yaml): the one application for AMD reads the bundled "
      "ds_hockey_app_config.yaml alone",
      "a job that names a structural file of its own");

  // A line that is no playback's line is none with the flag either: a flag that is given a value, the
  // flag's word in a value's place, and a line the launcher's parser turns down without the flag.
  refused(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--encode-job=1"},
      "the job's flag with a value");
  refused(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--label", "--encode-job"},
      "the job's flag in a label's place");
  refused(job("ENCODE_FILE,ENCODE_FILE"), "a job that names an archive twice, which the launcher's parser turns down");
  refused(job("ENCODE_FILE", {"--gpu-id", "0"}), "a job with an option no line holds");
  refused({"p", "-g", "saved", "--enable-sinks=ENCODE_FILE", "--encode-job"}, "a job that names no sources");

  // Every other refusal of a job is its line's own: the manifest's kind, a game the start-up sees calibrate,
  // and a calibration under a prompt's variable.
  const std::string managed = "a managed run the AMD launcher refuses: ";
  std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
  refused_for(
      bare,
      managed + "Telemetry-only publication cannot start a video archive",
      "a job under a manifest for the telemetry alone");
  refused_for(
      stitched_only,
      managed + "Telemetry-only publication cannot start a video archive",
      "the stitched-only job under a manifest for the telemetry alone");
  std::ofstream(manifest) << "state: created\n";
  refused_for(bare, managed + "Managed pipeline requires a running manifest", "a job whose run is not under way");
  refused_for(
      stitched_only,
      managed + "Managed pipeline requires a running manifest",
      "the stitched-only job whose run is not under way");
  fs::remove(manifest);
  {
    std::optional<int> finished;
    const std::string said = Says("a job whose manifest is not there", [&] { finished = Start(bare); });
    Expect(
        finished && *finished == 78 &&
            said.rfind(
                "The AMD application does not yet support a managed run whose manifest does not read "
                "(HSTREAM_JOB_MANIFEST): ",
                0) == 0,
        "a job whose manifest is not there: " + said);
  }
  std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
  // A job under the launcher's runner variable is played, as every launch is (unit 31h): the application has
  // one Program graph, and the start-up's record keeps the line that says so.
  setenv("HSTREAM_AMD_PROGRAM_RUNNER", "streaming", 1);
  opened(bare, "a job under a runner's name");
  Expect(
      hm::application::amd::StartUpKept().runner.has_value(), "a job under a runner's name: the record keeps its line");
  unsetenv("HSTREAM_AMD_PROGRAM_RUNNER");
  // A job is played of a game that plays, of one that is short of its rink mask alone where the mask is of
  // a selected time, which is made in passes of its own, and at a rotation that turns the saved output (unit
  // 31j). One that makes its alignment and one that calibrates in the graph it asks for is refused by the
  // job's name, with the start-up's few words for what it sees, before every other question of the
  // calibration: the same line without the flag is its line's own.
  const std::string calibrates = "an encode job of a game that would be calibrated first: saved (";
  const std::string plays_saved =
      "): a job plays a saved alignment, and makes a rink mask only where it is of a selected time, in passes of "
      "its own";
  const auto not_played = [&](
                              const std::vector<std::string>& line,
                              const std::string& begins,
                              const std::string& ends,
                              const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    const std::string head = "The AMD application does not yet support " + begins;
    const std::string tail = ends + " (hm::application::StartUp)\n";
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said.rfind(head, 0) == 0 && said.size() > head.size() + tail.size() &&
            said.compare(said.size() - tail.size(), tail.size(), tail) == 0,
        why + ": " + said);
  };
  const auto flagless = [](std::vector<std::string> line) {
    line.erase(std::remove(line.begin(), line.end(), std::string("--encode-job")), line.end());
    return line;
  };
  const std::string unreviewed =
      "the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review "
      "(rink.mask_frame.manually_reviewed)";
  // A job that calibrates while a prompt's variable asks for its prompt: the stitching library waits for a
  // prompt's answer with no deadline, and under a finalizer nobody answers. The job's own name refuses it,
  // whatever calibration it would make and whatever the prompts' own question answers of the same line
  // without the flag, which is a managed run that is asked a prompt.
  const std::string no_operator = "): a job has no operator to answer a calibration's prompt (";
  setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
  refused_for(
      bare,
      calibrates + unreviewed + no_operator + "HSTREAM_RINK_MASK_PAINT_FLOW)",
      "a job under the variable of the mask's review, of a game whose mask is not marked reviewed");
  // Without the flag the line is a managed run that is asked a prompt, which is played since unit 30g's second
  // part: nothing refuses it for the prompt. The job's own line names the sound's switch at the one value the
  // window's table opens it at on a line that calibrates (unit 30i), and goes on, as the line with no option.
  opened(flagless(bare), "and the same line without the flag: a managed run that is asked a prompt goes on");
  opened(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      "and with no option: a managed run that is asked a prompt goes on");
  unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
  // Each of the three variables, on a job of the game without its rink mask, whose mask would be made in
  // passes: refused by the job's name, under one variable as under all three. The same job of a game that
  // calibrates nothing is asked no prompt and goes on.
  {
    const char* const variables[] = {
        "HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_PROJECTION_CROP_FLOW", "HSTREAM_RINK_MASK_PAINT_FLOW"};
    std::vector<std::string> forced = stitched_only;
    forced.push_back("--force-reconfigure");
    for (const char* variable : variables) {
      plays(false, board_off);
      setenv(variable, "1", 1);
      refused_for(
          bare,
          calibrates + "no saved rink mask" + no_operator + variable + ")",
          std::string("a job of the game without its rink mask under ") + variable);
      refused_for(
          forced,
          calibrates + "--force-reconfigure" + no_operator + variable + ")",
          std::string("the stitched-only job with a forced calibration under ") + variable);
      // Under the leveling's and the crop's variable a job of the game that plays calibrates nothing and is
      // asked nothing. Under the review's, the game's saved mask, which is not marked reviewed, is made again
      // under that review: the row above.
      plays(true, board_off);
      if (std::string(variable) != "HSTREAM_RINK_MASK_PAINT_FLOW")
        opened(bare, std::string("a job of the game that plays under ") + variable + ": no calibration, no prompt");
      setenv(variable, "2", 1);
      plays(false, board_off);
      opened(
          bare, std::string("a job of the game without its rink mask with ") + variable + " at another value than 1");
      unsetenv(variable);
    }
    for (const char* variable : variables)
      setenv(variable, "1", 1);
    refused_for(
        bare,
        calibrates + "no saved rink mask" + no_operator +
            "HSTREAM_RINK_LEVELING_FLOW, HSTREAM_PROJECTION_CROP_FLOW, HSTREAM_RINK_MASK_PAINT_FLOW)",
        "a job of the game without its rink mask under the three variables");
    for (const char* variable : variables)
      unsetenv(variable);
    plays(true, board_off);
  }
  // The game without its rink mask, whose mask is of a selected time: the mask is made in passes of its own,
  // which discard with the flag as without it, and the job goes on, the exporter's own switch of the
  // recorded sound on its line.
  plays(false, board_off);
  opened(bare, "a job of a game without its rink mask: the mask is made in passes of its own");
  opened(job("ENCODE_PROGRAM_4K_FILE"), "the same job with no option on its line");
  opened(job(four), "a job into the four archives, of the game without its rink mask");
  // The same game with corners nobody has chosen: the page would open behind the mask's passes in a managed
  // run, which the scoreboard's own question refuses (unit 30d), with the flag as without it. Run detached
  // or with prompts disabled the job would come to its first picture without corners, which no launch with
  // the job's flag has played behind the mask's passes: refused by the job's name. The same line without the
  // flag goes on there.
  {
    plays(false, "  scoreboard: {}\n");
    const std::string behind_passes =
        "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
        "scoreboard, and Program of saved would ask for its corners at its first picture once the game is "
        "calibrated; the launch has no preview, and no launch of the one application has played that page "
        "under a manifest without one";
    refused_for(bare, behind_passes, "a job of a game without its rink mask whose board's corners nobody has chosen");
    refused_for(flagless(bare), behind_passes, "and the same line without the flag, in the same sentence");
    for (const char* unattended : {"HSTREAM_PROGRAM_BATCH", "HM_NO_SCOREBOARD"}) {
      setenv(unattended, "1", 1);
      refused_for(
          bare,
          std::string(
              "an encode job whose scoreboard has no corners behind a calibration, with nobody to ask "
              "(--encode-job with ") +
              unattended +
              "=1): the launch draws or reads a scoreboard, and Program of saved would come to its first picture "
              "without corners once the game is calibrated; no launch has played a job there",
          std::string("the same job with nobody to ask, behind the mask's passes: ") + unattended);
      opened(flagless(bare), std::string("and the same line without the flag goes on: ") + unattended);
      unsetenv(unattended);
    }
    plays(false, board_off);
  }
  opened(
      {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE"},
      "and the same line without the flag and with no option: a managed run that calibrates goes on");
  {
    // The switch of the recorded sound has two rules, each asked where its table is. On a job's line it is
    // the closed table's: 0 or 1 of the line's own word, so a job that makes its mask with the sound switched
    // off goes on. On a line without the flag the window's table is asked too (unit 30i), and holds the
    // line's own word to 1, its one constant: switched off there it is that constant at another value. A job
    // that calibrates and names a key of neither table is refused by its two tables (unit 30n), as its line
    // without the flag is.
    const std::string sound_off =
        "a constant of the desktop's lines at another value: the launch's options or overlay name "
        "pipeline.hmaudio.enable at 0, and a line names it at 1 alone";
    std::vector<std::string> silent = job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.hmaudio.enable=0"});
    opened(silent, "a job of the game without its rink mask, with the recorded sound switched off");
    refused_for(flagless(silent), sound_off, "and the same line without the flag: the window's constant");
    std::vector<std::string> spelled = job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.hmaudio.enable=true"});
    refused_for(
        spelled,
        "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the recorded "
        "sound: it reads as 0 or 1",
        "a job that calibrates with the sound's switch spelled as a boolean");
    refused_for(
        flagless(spelled),
        "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the recorded "
        "sound: it reads as 0 or 1",
        "and the same line without the flag");
    std::vector<std::string> outside = job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.hmaudio.source-id=1"});
    refused_for(
        outside,
        "calibrating: the launch's options or overlay name pipeline.hmaudio.source-id, and a launch that calibrates "
        "saved names only the settings its two tables open (kOpenCalibrationSettings, kWindowCalibrationSettings)",
        "a job that calibrates and names a key outside its two tables");
    // The switch is read of the line's own word. A game whose own settings spell it as a boolean, which the
    // launcher's resolver takes and the application's parser says and passes over, is calibrated as it was
    // before the key was a line of the table: the launch goes on, with the flag as without it, and the line's
    // own boolean over it is refused as above.
    for (const char* lower : {"true", "false"}) {
      plays(false, board_off + "pipeline:\n  hmaudio:\n    enable: " + lower + "\n");
      opened(
          job("ENCODE_PROGRAM_4K_FILE"),
          std::string("a job that calibrates over the game's own sound switch of ") + lower);
      opened(
          flagless(job("ENCODE_PROGRAM_4K_FILE")),
          std::string("and the same line without the flag, over the game's own ") + lower);
      opened(silent, std::string("the line's own 0 over the game's own ") + lower);
      refused_for(
          spelled,
          "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the recorded "
          "sound: it reads as 0 or 1",
          std::string("the line's own boolean over the game's own ") + lower);
    }
    plays(false, board_off);
  }
  // The stitcher's own switch of the mask. The start-up takes a mask to be made by the game's state and the
  // mask's time; the application also asks the stitcher's own `calibrate-field-mask`, of whichever layer
  // names it (StitcherOnePassConfig.h, which the configurator asks of its pipeline), and with it off makes
  // no pass and no mask: Program's job that the start-up sees make its mask would play without one, and is
  // refused by the job's name. The start-up asks the configurator's own reader, under each form it takes: a
  // whole number, a YAML boolean, and a text, which is on as `1`, `true` or `TRUE` and off as anything
  // else; no value and a value that is no scalar are the default, on. The line without the flag is as it
  // was: what the start-up does not see of a line (unit 30b).
  {
    const std::string makes_none =
        "): the launch's settings switch the stitcher's own rink mask off "
        "(pipeline.hmstitcher.private-properties.calibrate-field-mask), so the application would make none and the "
        "job would play without one";
    const auto stitcher = [](const std::string& key, const std::string& value) {
      return "pipeline:\n  hmstitcher:\n    private-properties:\n      " + key + ": " + value + "\n";
    };
    const char* const key = "calibrate-field-mask";
    for (const char* off : {"0", "false", "False", "no", "off", "'0'", "maybe", "1.0", "tRUE"}) {
      plays(false, board_off + stitcher(key, off));
      refused_for(
          bare,
          calibrates + "no saved rink mask" + makes_none,
          std::string("a job of the game without its rink mask whose own settings switch the stitcher's mask off: ") +
              off);
    }
    plays(false, board_off + stitcher(key, "0"));
    refused_for(
        job(four), calibrates + "no saved rink mask" + makes_none, "a job into the four archives, the switch off");
    refused_for(
        job("ENCODE_STITCHED_FILE"),
        calibrates + "no saved rink mask" + makes_none,
        "Program's line into the stitched archive alone, as a job, the switch off");
    opened(flagless(bare), "and the same line without the flag, the switch off, goes on as it did");
    // The panorama's stage: the application writes the switch itself, by the line's own word for the mask,
    // and the stitched-only job makes none whatever a layer says.
    opened(stitched_only, "the stitched-only job of the game without its rink mask, the switch off");
    for (const char* on :
         {"1", "2", "-1", "true", "True", "TRUE", "yes", "on", "'1'", "'true'", "'TRUE'", "~", "", "{a: 0}", "[0]"}) {
      plays(false, board_off + stitcher(key, on));
      opened(
          bare,
          std::string("a job of the game without its rink mask whose own settings switch the stitcher's mask on: ") +
              (*on ? on : "no value"));
    }
    // Another spelling of the key is not the configurator's switch: its reader takes the one, and a pass is
    // shaped without the other (StitchingCalibrationMode.h).
    plays(false, board_off + stitcher("calibrate_field_mask", "0"));
    opened(bare, "a job of the game without its rink mask, the key's other spelling at nought");
    // By the account's settings, under the game's own.
    {
      const fs::path account = games.parent_path() / "home" / ".hstream" / "hstream.yaml";
      fs::create_directories(account.parent_path());
      plays(false, board_off);
      std::ofstream(account) << stitcher(key, "0");
      refused_for(
          bare,
          calibrates + "no saved rink mask" + makes_none,
          "a job of the game without its rink mask, the switch off by the account's settings");
      plays(false, board_off + stitcher(key, "1"));
      opened(bare, "and the game's own settings switch it on again");
      fs::remove(account);
    }
    // By the line's own word the key is outside both tables of a line that calibrates, with the flag as
    // without it; at nought the job's own question comes first.
    {
      plays(false, board_off);
      std::vector<std::string> named = bare;
      named.push_back("--options=pipeline.hmstitcher.private-properties.calibrate-field-mask=0");
      refused_for(
          named,
          calibrates + "no saved rink mask" + makes_none,
          "a job whose own line switches the stitcher's mask off");
      const std::string outside =
          "calibrating: the launch's options or overlay name pipeline.hmstitcher.private-properties.calibrate-field-mask, "
          "and a launch that calibrates saved names only the settings its two tables open (kOpenCalibrationSettings, "
          "kWindowCalibrationSettings)";
      refused_for(flagless(named), outside, "and the same line without the flag: a key outside its two tables");
      named.back() = "--options=pipeline.hmstitcher.private-properties.calibrate-field-mask=1";
      refused_for(named, outside, "a job whose own line switches the stitcher's mask on: a key outside its two tables");
    }
    // A job of the game that plays owes no mask, and the switch decides nothing of it.
    plays(true, board_off + stitcher(key, "0"));
    opened(bare, "a job of the game that plays, the switch off: no mask is owed");
    // A job that turns the saved output makes the turned output's mask: with the switch off it would make
    // none. The stitched-only job that turns makes none either way.
    {
      std::vector<std::string> turned = bare;
      turned.push_back("--stitch-rotate-degrees=1.5");
      turned.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      not_played(
          turned, calibrates, makes_none, "a job that turns the saved output and hides its board, the switch off");
      opened(flagless(turned), "and the same line without the flag goes on as it did");
      turned = stitched_only;
      turned.push_back("--stitch-rotate-degrees=1.5");
      opened(turned, "the stitched-only job that turns the saved output, the switch off");
    }
    plays(false, board_off);
  }
  // With the settings the main window writes on every line (unit 30i, WindowCalibration.h): the window's table
  // opens them by name on a line the start-up sees calibrate, a job's line among them (unit 30n: the recipe
  // the window saves for an exported job names the window's settings). A job whose rink mask is made in
  // passes is opened (unit 31j) and goes on with them named, as the same line without the flag, a managed
  // run that calibrates, does.
  {
    const std::vector<std::string> by_the_window =
        job("ENCODE_PROGRAM_4K_FILE",
            {"--options=playback.realtime=false",
             "--options=stitching.sync_method=audio",
             "--options=pipeline.hmstitcher.properties.high-bit-depth=auto",
             "--options=stitching.canvas_renderer=native",
             "--options=video_out.tone.exposure=0",
             "--options=pipeline.hmaudio.enable=1"});
    opened(by_the_window, "a job of a game without its rink mask, the window's settings on its line");
    opened(
        flagless(by_the_window),
        "and the same line without the flag: a managed run that calibrates, the window's settings on its line");
    // One key the window's table alone has, the tone's: open to a job's line and to the same line without the
    // flag, and read of either before the claim as the application reads it behind the mask's passes.
    const std::vector<std::string> toned = job("ENCODE_PROGRAM_4K_FILE", {"--options=video_out.tone.exposure=0"});
    opened(toned, "a job of a game without its rink mask whose line names the tone");
    opened(flagless(toned), "and the same line without the flag: the tone is a key of the window's table");
    // A tone the AMD launcher's own resolver of the outputs reads past its bounds is that resolver's to
    // refuse, of every line and ahead of the tables (unit 31h's form of words): with the flag as without it.
    const std::vector<std::string> mistoned = job("ENCODE_PROGRAM_4K_FILE", {"--options=video_out.tone.exposure=9"});
    const std::string past_its_bounds =
        "The AMD application does not take settings the AMD launcher ends a launch for (Program tone controls exceed "
        "their supported range): correct the setting that sentence names (hm::application::StartUp)\n";
    for (const auto& [line, why] :
         {std::pair<std::vector<std::string>, std::string>{
              mistoned, "a job of a game without its rink mask whose line names a tone past its bounds"},
          {flagless(mistoned), "and the same line without the flag, in the same sentence"}}) {
      std::optional<int> finished;
      const std::string said = Says(why, [&] { finished = Start(line); });
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(said == past_its_bounds, why + ": " + said);
    }
    // The method and the precision are the window's table's own questions of a line that calibrates, asked
    // of a job's line as of any: another method than the saved game's is refused by name.
    refused_for(
        job("ENCODE_PROGRAM_4K_FILE", {"--options=stitching.sync_method=imu"}),
        "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's options or "
        "overlay name stitching.sync_method as imu and saved resolves audio without it: the application takes a "
        "game's generated camera roles for expired where the method is not the one they were made with",
        "a job of a game without its rink mask that names another method than the game's");
    // What only refuses of the window's table is asked of a job's line as of any. The path of the other
    // backend's compiled detector, which the application's parser refuses once the game is written, in the
    // game's own settings: a job that makes its mask is refused before the claim, in the parser's words, as
    // its line without the flag is.
    {
      plays(false, board_off + "pipeline:\n  primary-gie:\n    model-engine-file: /dev/null/x.engine\n");
      const std::string unparsed =
          "calibrating with a setting that does not read: pipeline.primary-gie.model-engine-file is a path the "
          "detector's parser does not resolve (/dev/null/x.engine): Could not parse model-engine-file in primary-gie";
      refused_for(bare, unparsed, "a job of a game without its rink mask over an engine's path that does not resolve");
      refused_for(flagless(bare), unparsed, "and the same line without the flag, in the same sentence");
      plays(false, board_off);
    }
  }
  // The stage is put back on the launcher's reading of the stitched-only job, which was made of Program's
  // line into the stitched archive alone: the panorama's line needs no rink mask, so the stitched-only job of
  // the game without its mask goes on, and plays; Program's line into the same archive, as a job, makes the
  // mask in passes first.
  opened(stitched_only, "the stitched-only job of the game without its rink mask goes on");
  opened(
      job("ENCODE_STITCHED_FILE"),
      "Program's line into the stitched archive alone, as a job, of the game without its rink mask");
  plays(true, board_off);
  // A forced calibration, on either of a job's lines.
  {
    std::vector<std::string> forced = stitched_only;
    forced.push_back("--force-reconfigure");
    refused_for(forced, calibrates + "--force-reconfigure" + plays_saved, "the stitched-only job with a forced calibration");
    forced = bare;
    forced.push_back("--force-reconfigure");
    refused_for(forced, calibrates + "--force-reconfigure" + plays_saved, "a job with a forced calibration");
  }
  // A job whose rink mask is made in the graph it asks for, a mask of the first frame. The application keeps
  // that graph where the launch plays from the recording's beginning and is not paced, and makes it again
  // otherwise; it never takes the settings' pace for a job. No launch with the flag has played either, and
  // the job is refused by its own name whichever the application would do: from the beginning as from later,
  // and whether the game's settings pace playback or not. The same line without the flag goes on both ways:
  // of the game whose settings pace it its graph is made again, and a graph that is kept has its outputs on
  // it since unit 30m (which graph is kept is read with the settings' pace for a line that is no job's:
  // TheCalibrationKeepsItsGraph).
  {
    std::vector<std::string> first_frame = bare;
    first_frame.push_back("--options=stitching.rink_mask_frame_time=auto");
    not_played(
        first_frame,
        calibrates,
        plays_saved,
        "a job whose mask is made in the graph it asks for, from the beginning: a graph that is kept");
    opened(
        flagless(first_frame),
        "and the same line without the flag, from the beginning: a managed run on a graph that is kept, with its "
        "archive on that graph");
    {
      std::vector<std::string> later = first_frame;
      later.push_back("--start-time=5");
      not_played(
          later,
          calibrates,
          plays_saved,
          "the same job from later in the recording, whose graph the application would make again");
    }
    WriteGame(
        game,
        std::string(kCompleteSettings) + "    rink_mask_status: complete\nrink:\n" + kMaskFrame +
            "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\nplayback:\n  realtime: true\n");
    std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
    std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
        << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
           "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
           "max-canvas-dimension-applied=0\n";
    not_played(first_frame, calibrates, plays_saved, "the same job of a game whose settings pace playback");
    opened(
        {"p",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=ENCODE_PROGRAM_4K_FILE",
         "--options=stitching.rink_mask_frame_time=auto"},
        "and the same line without the flag, of the game whose settings pace playback: its graph is made again");
    opened(bare, "the job of the game whose settings pace playback, which plays");
    plays(true, board_off);
  }
  // A job that turns the saved output is its line's launch that turns (unit 30c), on either of its lines.
  // The stitched-only job plays the turned panorama. Program's job makes the turned output's mask in passes
  // of its own, and its corners are retired with the output they were chosen on: the board the baseline
  // draws is then asked for at the first picture, and the page there, behind the passes in a managed run,
  // is refused in the scoreboard's own sentence, with the flag as without it. Run detached or with
  // prompts disabled the job would come to its first picture without corners, which no launch with the job's
  // flag has played behind a turn: refused by the job's name, where the same line without the flag goes on.
  // A line that hides the board asks nobody and goes on.
  {
    const std::string page_behind =
        "selecting the scoreboard's corners behind a turn of the saved output in a managed run: the launch draws "
        "or reads a scoreboard, and Program of saved would ask for its corners at its first picture once the "
        "turned output's rink mask is made; the launch has no preview, and no launch of the one application has "
        "played that page under a manifest without one";
    std::vector<std::string> turned = bare;
    turned.push_back("--stitch-rotate-degrees=1.5");
    refused_for(turned, page_behind, "a job that turns the saved output, whose board would be asked for at a page");
    refused_for(flagless(turned), page_behind, "and the same line without the flag, in the same sentence");
    for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(unattended, "1", 1);
      refused_for(
          turned,
          std::string(
              "an encode job whose scoreboard has no corners behind a turn of the saved output, with nobody to ask "
              "(--encode-job with ") +
              unattended +
              "=1): the launch draws or reads a scoreboard, and Program of saved would come to its first picture "
              "without corners once the turned output's rink mask is made; no launch has played a job there",
          std::string("a job that turns the saved output, with nobody to ask: ") + unattended);
      opened(flagless(turned), std::string("and the same line without the flag goes on: ") + unattended);
      unsetenv(unattended);
    }
    std::vector<std::string> hidden = turned;
    hidden.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
    opened(hidden, "a job that turns the saved output and hides its board");
    {
      // A turn whose mask is of the first frame is made in the graph the job asks for.
      std::vector<std::string> first_frame = hidden;
      first_frame.push_back("--options=stitching.rink_mask_frame_time=auto");
      first_frame.push_back("--start-time=5");
      not_played(first_frame, calibrates, plays_saved, "a job that turns with a mask of the first frame");
    }
    turned = stitched_only;
    turned.push_back("--stitch-rotate-degrees=1.5");
    opened(turned, "the stitched-only job that turns the saved output");
    // The stitched archive's filter and bitrate, which a job's recipe names, are lines of the closed table.
    turned.push_back("--options=pipeline.sink5.interpolation-method=default");
    turned.push_back("--options=pipeline.sink5.bitrate=40000000");
    opened(turned, "the stitched-only job that turns, with its archive's filter and bitrate named");
    // Each of the two is read before the claim as the application reads it behind it, where the stitched archive
    // is among the line's sinks: a filter that is no filter's name would end the application's parse, and a
    // bitrate that is no whole number above nought its parse or its sinks, once the turn has written the game.
    {
      const std::string unread = "calibrating with a setting that does not read: ";
      const auto with_value = [&](const std::string& option) {
        std::vector<std::string> line = stitched_only;
        line.push_back("--stitch-rotate-degrees=1.5");
        line.push_back("--options=" + option);
        return line;
      };
      const auto no_filter = [&](const std::string& name) {
        return unread + "pipeline.sink5.interpolation-method is no filter's name (" + name +
            "): the application reads default, nearest, bilinear, algo1 to algo4, cubic or bicubic, super, lanczos, "
            "nicest, or 0 to 6";
      };
      const auto no_bitrate = [&](const std::string& bits) {
        return unread + "pipeline.sink5.bitrate is no bitrate of the stitched archive (" + bits +
            "): the application reads a whole number above nought that an int holds";
      };
      refused_for(
          with_value("pipeline.sink5.interpolation-method=none-such"),
          no_filter("none-such"),
          "the stitched-only job that turns with a filter that is none");
      refused_for(
          with_value("pipeline.sink5.interpolation-method=7"),
          no_filter("7"),
          "the stitched-only job that turns with a filter's number past the last");
      for (const char* bits : {"fast", "0", "-5", "3000000000", "1.5"})
        refused_for(
            with_value(std::string("pipeline.sink5.bitrate=") + bits),
            no_bitrate(bits),
            std::string("the stitched-only job that turns with the bitrate ") + bits);
      opened(with_value("pipeline.sink5.interpolation-method=algo2"), "and with a filter's name the application reads");
      // A line without the stitched archive reads neither: the application's parser reads no key of a sink
      // that is switched off.
      std::vector<std::string> copy = job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.sink5.bitrate=0"});
      copy.push_back("--stitch-rotate-degrees=1.5");
      copy.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
      opened(copy, "Program's job that turns into the 4K copy alone, with the stitched archive's bitrate at nought");
    }
    turned.push_back("--options=pipeline.sink5.codec=2");
    refused_for(
        turned,
        "turning the stitched output: the launch's options or overlay name pipeline.sink5.codec, and a launch that "
        "turns the saved output of saved names only the settings its two tables open (kOpenCalibrationSettings, "
        "kWindowCalibrationSettings)",
        "the stitched-only job that turns and names another key of its archive's sink");
  }
  // A job under the variable of the layout's editor is no line, either of them; the same line without the
  // flag keeps the picture a paused run shows, where the variable names a directory by its absolute path.
  setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", "/tmp", 1);
  refused(bare, "a job under the layout's variable");
  refused(stitched_only, "the stitched-only job under the layout's variable");
  opened(flagless(bare), "and the same line without the flag, under the layout's variable");
  unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  // The desktop's recipe: the window names two settings of the calibration on every line it writes, and a
  // job with them is its line's (unit 30h): opened where naming them changes nothing the configurator decides.
  {
    std::vector<std::string> desktop = bare;
    desktop.push_back("--options=stitching.sync_method=audio");
    desktop.push_back("--options=pipeline.hmstitcher.properties.high-bit-depth=auto");
    opened(desktop, "a job with the window's two settings of the calibration");
    desktop = stitched_only;
    desktop.push_back("--options=stitching.sync_method=audio");
    desktop.push_back("--options=pipeline.hmstitcher.properties.high-bit-depth=auto");
    opened(desktop, "the stitched-only job with the window's two settings of the calibration");
  }
  opened(bare, "the job of the game that plays, once more");
  // A job's scoreboard. A board that is drawn at saved corners is played by a job as by every line into
  // archives (unit 26), and so is one that is read with a layout, whose run keeps the readings' timeline. No
  // launch has played a job with a scoreboard's camera, which is refused by the job's name
  // (JobsScoreboardNotPlayed), ahead of the camera's own question (unit 31i) of the line without the flag.
  // Corners nobody has chosen are the line's own question (unit 31j; ScoreboardLaunch.h, unit 30d): the job
  // is answered as the same line without the flag, by the environment it runs in. The panorama's line draws
  // and reads no board, and the stitched-only job is asked for none.
  {
    const auto with_board = [&](const std::string& scoreboard) {
      WriteGame(
          game, std::string(kCompleteSettings) + "    rink_mask_status: complete\nrink:\n" + kMaskFrame + scoreboard);
      std::ofstream(game / "_hockeymon" / "rink_mask_0.png") << "a mask\n";
      std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
          << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
             "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
             "max-canvas-dimension-applied=0\n";
    };
    const auto without_the_flag = [](std::vector<std::string> line) {
      line.erase(std::remove(line.begin(), line.end(), std::string("--encode-job")), line.end());
      return line;
    };
    with_board("  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n");
    opened(bare, "a job of a game whose scoreboard is drawn at saved corners");
    opened(job(four), "a job into the four archives, of a game whose scoreboard is drawn");
    std::vector<std::string> read = bare;
    read.push_back("--options=rink.scoreboard.readings.layout=vallco");
    opened(read, "a job of a game whose scoreboard is read with a layout");
    opened(without_the_flag(read), "and the same line without the flag, the managed run it is read as");
    opened(stitched_only, "the stitched-only job of a game whose scoreboard is drawn: the panorama draws none");
    // The camera's switch alone is no camera to the launcher's resolver, which draws from the camera's own
    // crop: the use does not read, the job's question says nothing, and the line's own refuses it in the
    // launcher's words, with the flag and without (unit 31i).
    const std::string no_crop =
        "a Program launch the AMD launcher refuses: AMD scoreboard requires a saved polygon; select it before "
        "playback";
    std::vector<std::string> switched = bare;
    switched.push_back("--options=rink.scoreboard.camera.enabled=true");
    refused_for(switched, no_crop, "a job with the scoreboard camera's switch alone");
    refused_for(without_the_flag(switched), no_crop, "and the same line without the flag");
    // A camera with its crop and its source's size is a camera in use. The one application plays it on
    // Program's line (unit 31i), and no launch has played a job with one: refused by the job's name, ahead of
    // the camera's own question, which the same line without the flag is asked: this game has no recording
    // for the camera, and the launcher's reader of it refuses that.
    with_board(
        "  scoreboard: {camera: {enabled: true, polygon: [[10, 10], [200, 10], [200, 100], [10, 100]], "
        "source_dimensions: [1920, 1080]}}\n");
    refused_for(
        bare,
        "an encode job with a scoreboard from its own camera (--encode-job with rink.scoreboard.camera.enabled): no "
        "launch has played a job with a scoreboard's camera",
        "a job with the scoreboard's own camera");
    {
      std::optional<int> finished;
      const std::string said =
          Says("the same line without the flag", [&] { finished = Start(without_the_flag(bare)); });
      const std::string begins =
          "The AMD application does not yet support a Program launch the AMD launcher refuses: ";
      Expect(
          finished && *finished == 78 && said.rfind(begins, 0) == 0,
          "and the same line without the flag is asked the camera's own question: " + said);
    }
    // No corners saved: the baseline draws the board, and the cropper asks for them at its first picture,
    // or does what its environment says. The exported script sets neither of the two variables: a job runs
    // with its caller's, and each answer is the one of the same line without the flag.
    with_board("");
    // Neither variable: the selector's page opens at the job's first picture, under the finalizer.
    opened(bare, "a job of a game whose scoreboard's corners nobody has chosen: the page at its first picture");
    Expect(
        hm::application::amd::StartUpKept().asks_at_first_picture,
        "a job of a game without corners, with an operator to ask: the launch asks at its first picture");
    opened(
        without_the_flag(bare),
        "and the same line without the flag goes on: the cropper asks for the corners at its first picture");
    Expect(hm::application::amd::StartUpKept().asks_at_first_picture, "and that launch asks at its first picture");
    opened(job(four), "a job into the four archives, of a game without corners: the page at its first picture");
    // Nobody to ask and no layout: a detached run asks nobody and saves nothing; with prompts disabled the
    // selector saves the four zeros. Either way the job goes on and asks nobody.
    for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
      setenv(unattended, "1", 1);
      opened(bare, std::string("a job of a game without corners, with nobody to ask: ") + unattended);
      Expect(
          !hm::application::amd::StartUpKept().asks_at_first_picture,
          std::string("such a job asks nobody: ") + unattended);
      opened(
          without_the_flag(bare), std::string("and the same line without the flag, with nobody to ask: ") + unattended);
      unsetenv(unattended);
    }
    // Nobody to ask and a layout in use: the cropper would end the run at its first picture, and the launch is
    // refused before the claim in the cropper's sentence, the job as the line without the flag.
    {
      std::vector<std::string> reads_it = bare;
      reads_it.push_back("--options=rink.scoreboard.readings.layout=vallco");
      const std::string ends_there =
          "a launch that would end at its first picture: the launch draws or reads a scoreboard, saved has no "
          "corners for it, and the scoreboard's selection would end there (";
      const std::string unselected =
          "Scoreboard readings require saved scoreboard corners. Select the board before running with prompts "
          "disabled.)";
      for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
        setenv(unattended, "1", 1);
        refused_for(
            reads_it,
            ends_there + unselected,
            std::string("a job of a game without corners, a layout in use and nobody to ask: ") + unattended);
        refused_for(
            without_the_flag(reads_it),
            ends_there + unselected,
            std::string("and the same line without the flag, in the same sentence: ") + unattended);
        unsetenv(unattended);
      }
      // With an operator to ask, the same job goes on: its page opens, and the readings follow the corners.
      opened(reads_it, "a job of a game without corners and a layout in use, with an operator to ask");
      // A bind host the selector turns down ends the selection where the page would open.
      setenv("HM_SCOREBOARD_BIND_HOST", "192.0.2.1", 1);
      refused_for(
          bare,
          ends_there + "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0)",
          "a job of a game without corners under a bind host the selector turns down");
      unsetenv("HM_SCOREBOARD_BIND_HOST");
    }
    opened(stitched_only, "the stitched-only job of a game without corners: the panorama's line asks for none");
    Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "the stitched-only job asks nobody");
    std::vector<std::string> hidden = bare;
    hidden.push_back("--options=pipeline.hmplaycropper.show-scoreboard=0");
    opened(hidden, "a job of the same game with the board switched off by the launch");
    Expect(!hm::application::amd::StartUpKept().asks_at_first_picture, "and that job asks nobody");
    plays(true, board_off);
  }
  fs::remove(manifest);
  unsetenv("HSTREAM_JOB_MANIFEST");
}

// The forms of a launch's line that no unit opens (unit 31h, LaunchForms.h), asked of the start-up as main
// asks it, in the environment the rows before leave.
struct NotTakenWords {
  std::string what, write;
};

void TheLinesRemainingForms(const fs::path& games) {
  // A CLEANUP'S WORD GIVEN A VALUE, in a line the launcher's parser turns down. GLib takes a flag that is
  // given a value, so the word names a cleanup as the bare word does, and the line ends as the launcher's
  // own cleanup of such a line ends: with the parser's words and the launcher's status. It is never read
  // as a launch, which would let the application's own cleaner have it. The diagnostics a cleanup starts
  // are switched off for the rows: they would be this test's own for the rest of the process.
  setenv("HSTREAM_DIAGNOSTICS_DISABLE", "1", 1);
  struct TurnedDown {
    std::vector<std::string> line;
    const char* words;
    const char* why;
  };
  for (const TurnedDown& row : {
           TurnedDown{
               {"p", "-g", "saved", "--clean=1", "--no-such-option"},
               "INVALID_ARGUMENT: Unknown option --no-such-option",
               "a cleanup's word given a value"},
           TurnedDown{
               {"p", "-g", "saved", "--no-such-option", "--clean-from-control-points=0"},
               "INVALID_ARGUMENT: Unknown option --no-such-option",
               "the other cleanup's word given a value, behind the word the parser turns down"},
           TurnedDown{
               {"p", "-g", "saved", "--clean", "--no-such-option"},
               "INVALID_ARGUMENT: Unknown option --no-such-option",
               "the bare word"},
       }) {
    std::optional<int> finished;
    const std::string said = Says(row.why, [&] { finished = Start(row.line); });
    const std::string ends = std::string("hstream-cli: ") + row.words + "\n";
    Expect(finished && *finished == 1, std::string(row.why) + ": the line ends with the launcher's status");
    Expect(
        said.size() >= ends.size() && said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
        std::string(row.why) + ": the launcher's parser's words end what is said: " + said);
    Expect(
        said.find("starting a launch") == std::string::npos &&
            said.find("The AMD application does not") == std::string::npos,
        std::string(row.why) + ": the line is not read as a launch: " + said);
  }
  // The handler a cleanup gives GLib's errors is the process's from then on: the default again.
  g_set_printerr_handler(nullptr);
  unsetenv("HSTREAM_DIAGNOSTICS_DISABLE");

  // THE FORMS THEMSELVES, each asked once as main asks it, of a saved game with its mask. A form the
  // application does not take is said in the second form of words, with what to write instead, and leaves
  // the game as it was; what the unit opens goes on.
  const fs::path game = games / "saved";
  const fs::path account = games.parent_path() / "home" / ".hstream" / "hstream.yaml";
  const std::vector<std::string> program{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  const std::vector<std::string> panorama{
      "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"};
  const auto with = [](std::vector<std::string> line, const std::vector<std::string>& more) {
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  // A line of the game into these sinks: Program's, or with the stage's flag the panorama's.
  const auto into = [](const std::string& sinks, bool stage, const std::vector<std::string>& more = {}) {
    std::vector<std::string> line{"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks};
    if (stage)
      line.push_back("--stitching-calibration-only");
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  const auto taken = [](const std::string& what, const std::string& write) {
    return "The AMD application does not take " + what + ": " + write + " (hm::application::StartUp)\n";
  };
  const auto not_taken = [&](const std::vector<std::string>& line,
                             const std::string& what,
                             const std::string& write,
                             const std::string& why) {
    const std::string before = Listing(game);
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == taken(what, write), why + ": " + said);
    Expect(Listing(game) == before, why + ": the game is as it was");
  };
  const auto refused_for = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": " + said);
  };
  const auto unprepared = [] {
    for (const char* variable : {"GST_GL_PLATFORM", "GST_GL_WINDOW", "GST_GL_API", "HSTREAM_AMD_PREVIEW_OFFSCREEN"})
      unsetenv(variable);
  };
  WriteMaskedGame(game);
  fs::remove(account);
  opened(program, "Program of the game");
  opened(panorama, "the panorama of the game");

  // A WORD OF A LINE (LaunchForms.h, LineFormRefused): one of each kind; amd_launch_forms_test has every row.
  not_taken(
      {"p"}, "a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS", "no words");
  not_taken(
      with(panorama, {"--benchmark-stitching"}),
      "the AMD launcher's own stitching benchmark (--benchmark-stitching)",
      "write --benchmark-stitching-only, which measures this program's graph",
      "the launcher's own stitching benchmark");
  not_taken(
      with(program, {"--gpu-id", "0"}),
      "the NVIDIA application's option for the device (--gpu-id)",
      "write --options=runtime.amd.gpu_id=N",
      "an option of the NVIDIA application's");
  not_taken(
      with(program, {"-o", "a.b=1"}),
      "the AMD launcher's letter for a launch's options (-o)",
      "write --options=KEY=VALUE",
      "a letter the application's table does not have");
  not_taken(
      with(program, {"-p", "a.b=1"}),
      "the NVIDIA application's letter for a launch's options (-p)",
      "write --options=KEY=VALUE",
      "a letter the launcher's table does not have");
  not_taken(
      with(program, {"--help"}), "a question among a launch's words (--help)", "ask it alone", "a question in a line");
  not_taken(
      with(program, {"--", "word"}),
      "the word that ends a line's options (--)",
      "leave it out: every word of a launch's line is an option or an option's value",
      "the end of the options");
  not_taken(
      with(program, {"--label", "-x"}),
      "a value that begins with a dash as a word of its own (--label -x)",
      "write --label=-x",
      "a value that begins with a dash");
  not_taken(
      with(program, {"--stitching-calibration-only=1"}),
      "a flag that is given a value (--stitching-calibration-only=1)",
      "write --stitching-calibration-only",
      "a flag with a value");
  not_taken(
      with(program, {"--progress-ui", "--progress-ui-lines=010"}),
      "a number the two option tables do not read alike (--progress-ui-lines=010)",
      "write it in decimal digits with no nought before them",
      "a number in another base");
  not_taken(with(program, {"-g", "other"}), "the game named twice (--game-id)", "name it once", "two games");
  not_taken(
      {"p", "-g", "saved", "--enable-sinks=FAKE"},
      "a line that does not name its sources",
      "write --enable-sources=URI-MULTIPLE",
      "a line without its sources");
  // A benchmark without a time limit, which the application's own test of a benchmark's line ends once its
  // diagnostics are started; with a limit the stitching benchmark goes on.
  not_taken(
      with(program, {"--benchmark-stitching-only"}),
      "the stitching benchmark without a time limit (--benchmark-stitching-only)",
      "write --time-limit=SECONDS",
      "the stitching benchmark without a limit");
  not_taken(
      with(program, {"--benchmark-stitching-only", "--clip-end-time=5"}),
      "a benchmark's duration by a clip's end (--clip-end-time)",
      "write --time-limit=SECONDS",
      "the stitching benchmark with a clip's end for its duration");
  not_taken(
      with(program, {"--benchmark-detection"}),
      "the detection benchmark without a time limit (--benchmark-detection)",
      "write --time-limit=SECONDS",
      "the detection benchmark without a limit");
  opened(with(program, {"--benchmark-stitching-only", "-t=5"}), "the stitching benchmark with a limit");
  // A word neither table has and the list does not name stays a launch nobody plays, in its own words.
  refused_for(
      with(program, {"--no-such-option"}),
      "starting a launch: -g saved --enable-sources=URI-MULTIPLE --enable-sinks=FAKE --no-such-option",
      "a word nobody knows");

  // THE FORCED CALIBRATION'S LETTER, as a word of its own: the launcher's parser reads it as the long form,
  // and the line is what the long form makes it, on the panorama's line and on Program's.
  {
    const auto read = hm::program::ParseAmdPipelineOptions(with(panorama, {"-f"}), false, true);
    Expect(read.ok() && read->force_reconfigure, "the launcher's parser reads -f as a forced calibration");
    for (const auto& line : {panorama, program}) {
      const std::string of = line == panorama ? "the panorama's line" : "Program's line";
      WriteMaskedGame(game);
      std::optional<int> long_form = 1, letter = 1;
      const std::string said_long =
          Says(of + " with the long form", [&] { long_form = Start(with(line, {"--force-reconfigure"})); });
      const std::string said_letter = Says(of + " with the letter", [&] { letter = Start(with(line, {"-f"})); });
      // The letter is what the long form makes of the line: the same end and the same words. On the
      // panorama's line the forced calibration goes on; on Program's the game's scoreboard decides,
      // whichever of the two spells it.
      Expect(
          letter == long_form && said_letter == said_long,
          of + ": the letter answers as the long form: " + said_letter);
      if (line == panorama)
        Expect(!letter && said_letter.empty(), of + ": a forced calibration by the letter goes on: " + said_letter);
    }
    WriteMaskedGame(game);
    not_taken(
        {"p", "-fg", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"},
        "letters in a group, or a letter with its value attached (-fg)",
        "write each option as a word of its own, and its value as --name=value",
        "the letter in a group");
  }

  // THE LAUNCHER'S RUNNER: the variable chooses between the launcher's two Program graphs, and the launcher
  // refuses a word that names neither. The application has one graph: under every value the launch goes on,
  // and the start-up's record keeps one line, which is said with the record.
  {
    const std::string variable = "HSTREAM_AMD_PROGRAM_RUNNER";
    for (const char* value : {"streaming", "default", "shared", " "}) {
      const std::string of = std::string("the runner's variable as [") + value + "]";
      const std::string line =
          "AMD session: " + variable + "=" + value + " is ignored: this program has one Program graph.";
      setenv(variable.c_str(), value, 1);
      for (const auto& asked : {panorama, program}) {
        opened(asked, of);
        const auto& kept = hm::application::amd::StartUpKept().runner;
        Expect(kept && *kept == line, of + ": the record keeps the line: " + (kept ? *kept : std::string("(none)")));
        const std::string said = Says(of, [] { hm::application::amd::SayStartUpRecord(); });
        const size_t first = said.find(line + "\n");
        Expect(
            first != std::string::npos && said.find(variable, first + line.size()) == std::string::npos &&
                said.find(variable) == first + std::string("AMD session: ").size(),
            of + ": the line is said with the record, once: " + said);
      }
    }
    for (const bool set : {true, false}) {
      const std::string of = set ? "the runner's variable set to nothing" : "no runner's variable";
      if (set)
        setenv(variable.c_str(), "", 1);
      else
        unsetenv(variable.c_str());
      opened(program, of);
      Expect(!hm::application::amd::StartUpKept().runner, of + ": the record keeps no line");
      const std::string said = Says(of, [] { hm::application::amd::SayStartUpRecord(); });
      Expect(said.find(variable) == std::string::npos, of + ": and none is said: " + said);
    }
    // A launch that is refused keeps none.
    setenv(variable.c_str(), "streaming", 1);
    not_taken(
        with(program, {"--benchmark-stitching"}),
        "the AMD launcher's own stitching benchmark (--benchmark-stitching)",
        "write --benchmark-stitching-only, which measures this program's graph",
        "a refused launch under the runner's variable");
    Expect(!hm::application::amd::StartUpKept().runner, "a refused launch keeps no line of the runner's variable");
    unsetenv(variable.c_str());
  }

  // A SET OF SINKS: the sink that discards beside archives, with a preview or without.
  not_taken(
      into("FAKE,ENCODE_FILE", false),
      "the sink that discards beside archives (--enable-sinks=ENCODE_FILE,FAKE)",
      "leave FAKE out: it adds nothing to a launch that writes an archive",
      "the sink that discards beside an archive");
  unprepared();
  not_taken(
      into("RENDER,ENCODE_PROGRAM_4K_FILE,FAKE", false),
      "the sink that discards beside a preview and archives (--enable-sinks=ENCODE_PROGRAM_4K_FILE,FAKE,RENDER)",
      "leave FAKE out: it adds nothing to a launch that writes an archive",
      "the sink that discards beside a preview and an archive");

  // THE PANORAMA'S OWN WINDOW, SCALED. Taken with a ratio above nought on the panorama's line with the
  // render sink, as the desktop writes it, beside `--show` or without; every other line with it is named.
  {
    unprepared();
    opened(into("RENDER", true, {"--show-scaled=0.5"}), "the panorama's window, scaled");
    Expect(hm::gpu_preview::renderer_available(), "the panorama's window, scaled: the launch has a renderer");
    unprepared();
    opened(into("RENDER", true, {"--show", "--show-scaled", "0.5"}), "the panorama's window as the desktop writes it");
    unprepared();
    opened(into("RENDER,FAKE", true, {"--show-scaled=2"}), "the panorama's window beside the sink that discards");
    const auto read = hm::program::ParseAmdPipelineOptions(into("RENDER", true, {"--show-scaled=0.5"}), false, true);
    Expect(read.ok() && read->show_scale && *read->show_scale == 0.5, "the launcher's parser reads the ratio");
    unprepared();
    not_taken(
        into("RENDER", true, {"--show-scaled=0"}),
        "a window scaled to nought (--show-scaled=0)",
        "write --enable-sinks=FAKE, which plays into no window",
        "a window scaled to nought");
    not_taken(
        into("RENDER", true, {"--show-scaled=-1"}),
        "a window's scale that is no ratio above nought (--show-scaled)",
        "write a ratio above nought",
        "a window scaled below nought");
    not_taken(
        into("RENDER", false, {"--show-scaled=0.5"}),
        "the panorama's scaled window on a line that is not the panorama's (--show-scaled)",
        "leave it out: Program's preview has the size its settings give; the panorama's line is "
        "--stitching-calibration-only",
        "a scaled window on Program's line");
    not_taken(
        into("FAKE", true, {"--show-scaled=0.5"}),
        "the panorama's scaled window without the render sink (--show-scaled)",
        "write --enable-sinks=RENDER beside it",
        "a scaled window without the render sink");
    // A scaled window switches on every section of a render type, as `--show` does (unit 30e): a layer
    // with a section of the type the line's RENDER does not name is refused as under that word.
    std::ofstream(account) << "pipeline:\n  sink9:\n    type: 5\n    enable: 0\n";
    refused_for(
        into("RENDER", true, {"--show-scaled=0.5"}),
        "a sink that --show would switch on: pipeline.sink9 is a render sink of the type the line's RENDER does "
        "not name, and the application's --show switches on every section of a render type",
        "a scaled window over a layer with a section of the DRM sink's type");
    fs::remove(account);
    unprepared();
  }

  // THE CONFIGURATION'S ROOT (LaunchForms.h, ConfigurationRootAsked). Where HM_CONFIG_ROOT names the
  // application's own directory, by the directory's identity, nothing more is asked and nothing is opened.
  // A root that is another directory is taken where it is a view of the program's own: every file under it
  // the program's own file of its name, and on a line that names no structural file none of the program's
  // files missing. Where nothing names the directory it is found beside the program, by the files.
  {
    const auto bundled = hm::baseline_config::resolve_root();
    Expect(bundled.ok(), "the configuration's directory is found");
    if (bundled.ok()) {
      // The application's own directory, every file below it by its name, and what a walk of it opens and
      // reads: its directories, and the entries in them.
      const fs::path own =
          hm::pipeline_internal::select_runtime_paths(
              hm::pipeline_internal::running_executable_path(nullptr).value_or(fs::path()), fs::current_path())
              .root /
          "configs";
      std::vector<std::string> files;
      size_t directories = 1, entries = 0;
      for (fs::recursive_directory_iterator entry(own), end; entry != end; ++entry) {
        ++entries;
        if (entry->is_directory())
          ++directories;
        else
          files.push_back(entry->path().lexically_relative(own).string());
      }
      std::sort(files.begin(), files.end());
      Expect(
          files.size() > 2 && files.front() != "baseline.yaml" && files.front() != "ds_hockey_app_config.yaml",
          "the program's own directory holds more than the two files every launch reads: " +
              std::to_string(files.size()) + " files in " + std::to_string(directories) + " directories");
      std::cout << "the program's own configuration directory: " << directories << " directories, " << entries
                << " entries, " << files.size() << " files" << std::endl;
      const std::string start =
          "start the desktop or the launch with HM_CONFIG_ROOT=" + own.string() + ", this program's own directory";
      const auto root_is = [&](const std::string& what) {
        return NotTakenWords{"a configuration root " + what + " (HM_CONFIG_ROOT)", start};
      };
      const auto root_lacks = [&](const std::string& file) {
        return NotTakenWords{
            "a configuration root without this program's " + file +
                ", on a line that names no structural file (HM_CONFIG_ROOT)",
            "name the root's ds_hockey_app_config.yaml with --cfg-file, or " + start};
      };
      // A root of links to these of the program's own files, its directories real.
      const auto view = [&](const std::string& name, const std::vector<std::string>& of) {
        const fs::path root = games.parent_path() / name;
        fs::remove_all(root);
        fs::create_directories(root);
        for (const std::string& file : of) {
          fs::create_directories((root / file).parent_path());
          fs::create_symlink(own / file, root / file);
        }
        return root;
      };
      // The line with the structural file of this root named, as the desktop names the file of its own root.
      const auto naming = [&](const std::vector<std::string>& line, const fs::path& root) {
        return with(line, {"-c", (root / "ds_hockey_app_config.yaml").string()});
      };
      // What the question of the root cost the last start-up, or nothing where it was not asked.
      const auto cost = [] {
        const auto& asked = hm::application::amd::StartUpKept().root_asked;
        return asked
            ? std::to_string(asked->directories) + " directories, " + std::to_string(asked->entries) + " entries"
            : std::string("not asked");
      };
      const auto costs = [&](size_t opened_directories, size_t read_entries) {
        return std::to_string(opened_directories) + " directories, " + std::to_string(read_entries) + " entries";
      };
      const std::vector<std::string> named_own{"-c", (own / "ds_hockey_app_config.yaml").string()};

      // WHAT A LAUNCH THAT PLAYS PAYS. No root named: the question is not asked. The program's own directory
      // named, as an installation's desktop names it, and a link to it, as a desktop from a build tree names
      // it: asked, and no directory opened.
      unsetenv("HM_CONFIG_ROOT");
      opened(panorama, "the configuration found beside the program");
      Expect(cost() == "not asked", "without the variable the root is not asked: " + cost());
      setenv("HM_CONFIG_ROOT", own.c_str(), 1);
      opened(panorama, "the root this program has, named by the variable");
      Expect(cost() == costs(0, 0), "the program's own directory opens nothing: " + cost());
      opened(with(panorama, named_own), "the desktop's pair where the root is the file's own directory");
      opened(with(program, named_own), "and on Program's line");
      Expect(cost() == costs(0, 0), "nor with the structural file named: " + cost());
      const fs::path link = games.parent_path() / "configs-link";
      fs::remove(link);
      fs::create_directory_symlink(own, link);
      setenv("HM_CONFIG_ROOT", link.c_str(), 1);
      opened(panorama, "a root that is a link to this program's own directory");
      opened(with(panorama, named_own), "the desktop's pair where the root is a link to the file's directory");
      Expect(cost() == costs(0, 0), "a link to the program's own directory opens nothing: " + cost());

      // A WHOLE TREE OF LINKS to the program's own files: every line goes on. With its structural file
      // named the root is walked once; without, the program's own directory as well.
      const fs::path whole = view("whole-configs", files);
      setenv("HM_CONFIG_ROOT", whole.c_str(), 1);
      for (const auto& line : {panorama, program}) {
        opened(naming(line, whole), "a whole tree of links, with its structural file named");
        Expect(cost() == costs(directories, entries), "the walk of a whole tree of links: " + cost());
        opened(line, "a whole tree of links, on a line that names no structural file");
        Expect(
            cost() == costs(2 * directories, 2 * entries), "and of the program's own directory beside it: " + cost());
      }
      // THE DESKTOP UNDER THE BUILD TOOL'S TEST RUNNER: its root is its runfiles' `configs`, links to a part
      // of the program's files, and the structural file it names is the one of that directory. The line goes
      // on. The same root on a line that names no structural file is refused by the first of the program's
      // files it lacks: the application would look in its own directory first.
      std::vector<std::string> but_the_first(files.begin() + 1, files.end());
      const fs::path part = view("part-configs", but_the_first);
      setenv("HM_CONFIG_ROOT", part.c_str(), 1);
      for (const auto& line : {panorama, program}) {
        opened(naming(line, part), "a view that lacks one of the program's files, with its structural file named");
        const auto lacks = root_lacks(files.front());
        not_taken(line, lacks.what, lacks.write, "the same view on a line that names no structural file");
      }
      // A view of the two files every launch reads, as a small runfiles tree holds: refused on a line that
      // names no structural file, by the first file it lacks.
      const fs::path linked = view("linked-configs", {"baseline.yaml", "ds_hockey_app_config.yaml"});
      setenv("HM_CONFIG_ROOT", linked.c_str(), 1);
      {
        const auto lacks = root_lacks(files.front());
        for (const auto& line : {panorama, program})
          not_taken(line, lacks.what, lacks.write, "a configuration root that links the program's two files");
      }
      // A structural file the line names outside the root is the launch's own, under any root: the root is
      // asked first and passes, and the file is then refused by its own name (unit 31a).
      refused_for(
          with(panorama, named_own),
          "a structural file of the launch's own (--cfg-file " + named_own[1] +
              "): the one application for AMD reads the bundled ds_hockey_app_config.yaml alone",
          "the program's own file named under a root that is another directory");

      // ONE FILE ANOTHER: a copy of the program's file is another file, whatever it holds; refused by that
      // file's name, with the structural file named or not.
      const fs::path another = view("another-configs", files);
      fs::remove(another / "baseline.yaml");
      fs::copy_file(own / "baseline.yaml", another / "baseline.yaml");
      setenv("HM_CONFIG_ROOT", another.c_str(), 1);
      {
        const auto is = root_is("whose baseline.yaml is another file than this program's own");
        not_taken(naming(panorama, another), is.what, is.write, "a tree of links with one file a copy");
        not_taken(program, is.what, is.write, "the same on a line that names no structural file");
      }
      // A root whose files are all copies, and one that holds a file the program has not.
      const fs::path copied = games.parent_path() / "copied-configs";
      fs::remove_all(copied);
      fs::create_directories(copied);
      for (const char* name : {"baseline.yaml", "ds_hockey_app_config.yaml"})
        fs::copy_file(own / name, copied / name);
      setenv("HM_CONFIG_ROOT", copied.c_str(), 1);
      {
        const auto is = root_is("whose baseline.yaml is another file than this program's own");
        not_taken(panorama, is.what, is.write, "a configuration root whose files are copies");
      }
      const fs::path more = view("more-configs", files);
      std::ofstream(more / "my_infer.yaml") << "a file of the root's own\n";
      setenv("HM_CONFIG_ROOT", more.c_str(), 1);
      {
        const auto is = root_is("whose my_infer.yaml is no file of this program's own configs");
        not_taken(naming(panorama, more), is.what, is.write, "a root with a file the program's directory has not");
      }
      // THE WALK IS BOUNDED: a link that points at its own parent is refused by its name, before the claim.
      const fs::path loop = view("loop-configs", files);
      fs::create_directory_symlink(loop, loop / "zz-again");
      setenv("HM_CONFIG_ROOT", loop.c_str(), 1);
      {
        const auto is = root_is("whose zz-again leads to a directory that was read before");
        not_taken(naming(panorama, loop), is.what, is.write, "a root with a link that points at its own parent");
        not_taken(program, is.what, is.write, "the same on Program's line");
      }
      // A root that is not there.
      setenv("HM_CONFIG_ROOT", (games.parent_path() / "no-such-configs").c_str(), 1);
      {
        const auto is = root_is("that cannot be listed");
        not_taken(panorama, is.what, is.write, "a root that is not there");
      }
      unsetenv("HM_CONFIG_ROOT");
      for (const char* made :
           {"whole-configs", "part-configs", "linked-configs", "another-configs", "copied-configs", "more-configs"})
        fs::remove_all(games.parent_path() / made);
      fs::remove(loop / "zz-again");
      fs::remove_all(loop);
      fs::remove(link);
      opened(panorama, "the configuration found beside the program, again");
      // (A file the line names under a name the application does not read as YAML is the same file by another
      // name in the program's own directory, which no test can make beside the program:
      // amd_launch_forms_game_test has that question's rows.)
    }
  }

  // WHAT THE APPLICATION ENDS A LAUNCH FOR ITSELF, asked before the game is claimed, on both lines.
  for (const auto& line : {panorama, program}) {
    const std::string of = line == panorama ? "the panorama's line: " : "Program's line: ";
    not_taken(
        with(line, {"--options=pipeline.application.complete-configuration=0"}),
        "a launch whose configuration is not completed (pipeline.application.complete-configuration is nought or not "
        "there)",
        "leave the key as the bundled structural file has it, 1: without it the application reads no game, neither "
        "its cameras nor its calibration",
        of + "a configuration that is not completed");
    not_taken(
        with(line, {"--options=runtime.gpu_memory_profile=tiny"}),
        "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard (got 'tiny'))",
        "write auto, low or standard",
        of + "a memory profile that is none");
    not_taken(
        with(
            line,
            {"--options=pipeline.primary-gie.tiled-inference.enable=1", "--options=pipeline.primary-gie.batch-size=4"}),
        "two tiles with a batch size that is not two (pipeline.primary-gie.batch-size=4: Two-tile inference requires "
        "primary-gie.batch-size=2)",
        "write 2, or leave the batch size out: two tiles choose it",
        of + "two tiles with another batch size");
    not_taken(
        with(line, {"--options=runtime.video_converter=nvvideoconvert"}),
        "the video converter by an option of the line (--options=runtime.video_converter: Video converter selection "
        "must be set in YAML config files)",
        "leave it out: this program has one converter, for both of the names a settings file can hold",
        of + "the video converter by an option");
    not_taken(
        with(line, {"--start-time=10", "--clip-end-time=5"}),
        "a clip both programs end a launch for (--clip-end-time must be later than --start-time)",
        "write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or none",
        of + "a clip that ends before its start");
    not_taken(
        with(line, {"--start-time=10", "--clip-end-time=20", "-t=5"}),
        "a clip both programs end a launch for (--time-limit ends before --clip-end-time)",
        "write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or none",
        of + "a limit shorter than the clip");
    {
      // The pace as a number: the launcher's resolver takes it, and the application's reader does not.
      const std::string why = of + "the pace as a number";
      std::optional<int> finished;
      const std::string said = Says(why, [&] { finished = Start(with(line, {"--options=playback.realtime=1"})); });
      const std::string begins =
          "The AMD application does not take a pace the application does not read (playback.realtime: Invalid "
          "playback settings: ";
      const std::string ends = "): write playback.realtime as true or false (hm::application::StartUp)\n";
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said.rfind(begins, 0) == 0 && said.size() > begins.size() + ends.size() &&
              said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
          why + ": " + said);
    }
    opened(with(line, {"--options=playback.realtime=true"}), of + "the pace as a truth value");
  }
  // The sample application's tiled display: named on Program's line; on every other line the application
  // switches it off itself, and the line goes on.
  not_taken(
      with(program, {"--options=pipeline.tiled-display.enable=1"}),
      "the sample application's tiled display (pipeline.tiled-display.enable=1)",
      "leave it at 0, as the bundled structural file has it: this program plays one Program picture and has no tiler",
      "the tiled display on Program's line");
  opened(with(panorama, {"--options=pipeline.tiled-display.enable=1"}), "the tiled display on the panorama's line");

  // WHAT THE SETTINGS NAME. The cropper's own property maps, on Program's line; the output's rink map by
  // settings that do not resolve, on a line that is not Program's; and the stitcher's own preview sink, which
  // only a layer below the line can ask for.
  not_taken(
      with(program, {"--options=pipeline.hmplaycropper.properties.no-crop=1"}),
      "the cropper's own property map for its crop (pipeline.hmplaycropper.properties.no-crop)",
      "write apply_camera.crop_output_image, or pipeline.hmplaycropper.no-crop",
      "the cropper's own map for its crop");
  not_taken(
      with(program, {"--options=pipeline.hmplaycropper.private-properties.output-width=1280"}),
      "the cropper's own property map for its size (pipeline.hmplaycropper.private-properties.output-width)",
      "write video_out.output_width and video_out.output_height",
      "the cropper's own map for its size");
  opened(
      with(panorama, {"--options=pipeline.hmplaycropper.properties.no-crop=1"}),
      "the cropper's own map on the panorama's line, where the cropper is off");
  {
    const std::string why = "the rink map's settings on the panorama's line";
    std::optional<int> finished;
    const std::string said =
        Says(why, [&] { finished = Start(with(panorama, {"--options=output.rink-map.size=huge"})); });
    const std::string begins =
        "The AMD application does not take the output's rink map by settings that do not resolve (";
    const std::string ends =
        "): correct output.rink-map: the application resolves it for this line too (hm::application::StartUp)\n";
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said.rfind(begins, 0) == 0 && said.size() > begins.size() + ends.size() &&
            said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
        why + ": " + said);
  }
  std::ofstream(account) << "pipeline:\n  hmstitcher:\n    ui-preview: 1\n";
  for (const auto& line : {panorama, program})
    not_taken(
        line,
        "the stitcher's own preview sink (pipeline.hmstitcher.ui-preview)",
        "take the key out of the settings: --stitching-calibration-only with --enable-sinks=RENDER shows the panorama",
        "the stitcher's own preview sink by the account's settings");
  // Under the desktop's windows the application decides the stitcher's preview sink itself, whatever the
  // settings hold: the same account's line with the desktop's channels goes on, on both lines.
  unprepared();
  opened(
      into("RENDER", true, {"--ui-preview-windows=stitched:41943048,source0:41943049", "--ui-preview-active=stitched"}),
      "the stitcher's own preview sink by the account's settings, under the desktop's windows");
  unprepared();
  opened(
      into(
          "RENDER",
          false,
          {"--ui-preview-windows=program:41943047,stitched:41943048,source0:41943049", "--ui-preview-active=program"}),
      "and under the desktop's windows on Program's line");
  unprepared();
  std::ofstream(account) << "pipeline:\n  hmstitcher:\n    ui-preview: 0\n";
  opened(panorama, "the stitcher's own preview sink switched off");
  fs::remove(account);

  // THE CAMERAS (CameraRoles.h). A game whose cameras stand in directories of their own saves roles that
  // were inferred, and they expire at every start unless the game's record of what they were inferred and
  // synchronized from describes the launch. Where the application would find the cameras again once it holds
  // the game, a detection benchmark and a player scan are refused by the game's name, with what to do
  // instead (a materialization's row stands with the materialization's lines, in ThePlayerScansLines); every
  // other line goes on, the stitching benchmark among them; and the places of a calibration's frames, which
  // are counted behind the saved offsets, are not asked. Where the record describes the launch the roles are
  // kept, and each line is read as that of any saved game.
  {
    const RinkModelOnTheHost model(games.parent_path() / "camera-models");
    const fs::path cams = games / "cams";
    const std::vector<std::string> left{"cam2/GX010107.MP4", "cam2/GX020107.MP4"};
    const std::vector<std::string> right{"cam1/GX010106.MP4"};
    // The game: the saved game's settings with its cameras in directories of their own and each camera's
    // recordings there, a fifth of a second each; `masked` with its rink mask, as a scan reads it;
    // `recorded` with the record, as the gathering of a launch's cameras writes one for these recordings:
    // the baseline's synchronization method, the store's model and the offsets the game saves.
    const auto write_cams = [&](bool masked, bool recorded) {
      if (masked)
        WriteMaskedGame(cams);
      else
        WriteGame(cams, kCompleteSettings);
      for (const char* camera : {"cam1", "cam2"})
        fs::create_directories(cams / camera);
      hm::gpu::test::WriteMain10Camera(cams / left[0], 384, 192, 25, 5, 96);
      hm::gpu::test::WriteMain10Camera(cams / left[1], 384, 192, 25, 5, 80);
      hm::gpu::test::WriteMain10Camera(cams / right[0], 384, 192, 25, 5, 120);
      const fs::path config = cams / "_hockeymon" / "config.yaml";
      std::string settings;
      {
        std::ifstream input(config);
        settings.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
      }
      const auto put = [&](const std::string& from, const std::string& to) {
        const size_t at = settings.find(from);
        Expect(at != std::string::npos, "the saved game's settings hold " + from);
        if (at != std::string::npos)
          settings.replace(at, from.size(), to);
      };
      put("left: [GX010107.MP4, GX020107.MP4]", "left: [cam2/GX010107.MP4, cam2/GX020107.MP4]");
      put("right: [GX010106.MP4]", "right: [cam1/GX010106.MP4]");
      if (recorded) {
        const auto identity =
            hm::stitching::CurrentSourceIdentity(cams, left, right, {}, {}, "audio", model.name, {1.062687, 0});
        Expect(identity.ok(), "the record of the game's cameras is made: " + identity.status().ToString());
        if (identity.ok()) {
          // One line, in the settings' own block: the record in YAML's flow form.
          YAML::Emitter record;
          record.SetMapFormat(YAML::Flow);
          record.SetSeqFormat(YAML::Flow);
          record << hm::stitching::WriteSourceIdentity(*identity);
          std::string line = record.c_str();
          for (char& letter : line)
            if (letter == '\n')
              letter = ' ';
          const std::string offsets = "    frame_offsets: {left: 1.062687, right: 0}\n";
          put(offsets, offsets + "    source_identity: " + line + "\n");
        }
      }
      std::ofstream(config) << settings;
    };
    const std::vector<std::string> programs{"p", "-g", "cams", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
    const std::vector<std::string> panoramas = with(programs, {"--stitching-calibration-only"});
    const std::vector<std::string> stitching = with(programs, {"--benchmark-stitching-only", "-t=1"});
    const std::vector<std::string> detection{
        "p",
        "--benchmark-detection",
        "-g",
        "cams",
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        "--time-limit=86400"};
    const std::vector<std::string> scan = with(
        programs,
        {"--stitching-player-scan-output=" + (games.parent_path() / "cams-scan.yaml").string(),
         "--stitching-player-scan-interval-ms=500",
         "--stitching-player-scan-frame-count=2",
         "-t=4",
         "--start-time=60"});
    const std::string found_again = " of a game whose cameras the application would find again first (cams: ";
    const std::string no_record = found_again +
        "the game holds no record of what its cameras' roles were inferred from (game.stitching.source_identity))";
    const std::string play =
        "play cams once on the panorama's line or into the sink that discards: the application then infers the "
        "roles, synchronizes the cameras and records what it found";

    // WITHOUT A RECORD.
    write_cams(true, false);
    std::string listing = Listing(cams);
    opened(programs, "Program of a game whose cameras the application would find again");
    opened(panoramas, "the panorama of such a game");
    opened(stitching, "the stitching benchmark of such a game, which gathers its cameras without a writer");
    not_taken(detection, "a detection benchmark" + no_record, play, "a detection benchmark of such a game");
    not_taken(scan, "a player scan" + no_record, play, "a player scan of such a game");
    {
      // A job of such a game goes on as its line without the flag does (unit 31g): a job is none of the
      // lines that read saved cameras and prepare none, and the application finds the cameras again before
      // any graph of the job.
      const fs::path manifest = games.parent_path() / "cams-run.yaml";
      std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
      setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      const std::vector<std::string> managed{
          "p", "-g", "cams", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"};
      opened(managed, "a managed run into an archive, of a game whose cameras the application would find again");
      opened(with(managed, {"--encode-job"}), "a job of such a game");
      unsetenv("HSTREAM_JOB_MANIFEST");
      fs::remove(manifest);
    }
    Expect(Listing(cams) == listing, "the start-up made nothing of a game whose cameras it looked at");
    // RECORDINGS THAT CANNOT BE LISTED: the start-up's own sentence, with the library's words. The account's
    // settings name the scoreboard's own recordings in a form the recordings' discovery does not read. A
    // forced line selects no saved role that was inferred, so its cameras' question lists nothing and is
    // not met by it.
    std::ofstream(account) << "rink:\n  scoreboard:\n    camera:\n      files:\n        - {a: recording}\n";
    {
      const std::string why = "the panorama of a game whose recordings cannot be listed";
      std::optional<int> finished;
      const std::string said = Says(why, [&] { finished = Start(panoramas); });
      const std::string begins =
          "The AMD application does not yet support a stitched playback whose recordings cannot be listed: Cannot "
          "resolve scoreboard-only camera recordings: ";
      const std::string ends = " (hm::application::StartUp)\n";
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said.rfind(begins, 0) == 0 && said.size() > begins.size() + ends.size() &&
              said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
          why + ": " + said);
    }
    opened(with(panoramas, {"--force-reconfigure"}), "a forced line of such a game, which is not asked its cameras");
    opened(with(panoramas, {"-f"}), "and by the forced calibration's letter");
    fs::remove(account);
    Expect(Listing(cams) == listing, "nor of a game whose recordings it could not list");

    // WITH A RECORD THAT DESCRIBES THE LAUNCH the roles are kept.
    write_cams(true, true);
    listing = Listing(cams);
    opened(programs, "Program of the game with a record that describes it");
    opened(detection, "the detection benchmark of the game with a record that describes it");
    opened(scan, "the player scan of the game with a record that describes it");
    // AN OUTPUT SETTING THE LAUNCHER'S RESOLVER REFUSES (LaunchForms.h, PlaybackTimesRefused). The launcher's
    // main asks that resolver of Program's line and of the panorama's, which are refused in its words; its
    // scan and its benchmark do not ask it, so a scan's line and a detection benchmark's go on.
    {
      const std::string interval = "--options=runtime.amd.output.keyframe_interval=0";
      opened(
          with(detection, {interval}), "a detection benchmark with an output setting the launcher's resolver refuses");
      opened(with(scan, {interval}), "a player scan with such a setting");
      for (const auto& line : {programs, panoramas})
        not_taken(
            with(line, {interval}),
            "settings the AMD launcher ends a launch for (Invalid Program output configuration: Output setting must "
            "fit a positive integer: runtime.amd.output.keyframe_interval)",
            "correct the setting that sentence names",
            "the same setting on a line the launcher's main asks its resolver of");
    }
    // THE RECORD AND THE LAYERS: the account names another synchronization method than the record, and no
    // word of the line names one. The application then synchronizes the cameras again once it holds the
    // game, and records the method: a line that plays goes on, the stitching benchmark too, which gathers
    // in memory at every such launch, and the lines that read saved cameras are refused.
    std::ofstream(account) << "stitching: {sync_method: auto}\n";
    const std::string another_method = found_again +
        "the game's record of its cameras names the synchronization method audio, and the launch's settings resolve "
        "auto (stitching.sync_method))";
    opened(programs, "Program under an account that names another method than the game's record");
    opened(stitching, "the stitching benchmark under such an account");
    not_taken(detection, "a detection benchmark" + another_method, play, "a detection benchmark under such an account");
    not_taken(scan, "a player scan" + another_method, play, "a player scan under such an account");
    fs::remove(account);
    Expect(Listing(cams) == listing, "nor of the game with its record");

    // THE PLACES OF A CALIBRATION'S FRAMES are counted behind the saved offsets (CalibrationLaunch.h): for
    // cameras that have a fifth of a second, a reference a second before their end is before their
    // beginning. Where the cameras are found again the launch synchronizes them anew and the place is not
    // asked; where the record keeps them it is, as of any saved game.
    const std::vector<std::string> before_the_end = with(panoramas, {"--stitch-frame-time=-00:00:01"});
    write_cams(false, false);
    opened(before_the_end, "a reference outside the recording of cameras the application would find again");
    write_cams(false, true);
    refused_for(
        before_the_end,
        "a calibration whose reference frame is outside the recording: First calibration frame is outside the "
        "synchronized recording (--stitch-frame-time -00:00:01, counted from the end of the 0.200 s that the saved "
        "cameras of cams have behind their saved offsets)",
        "the same reference where the game's record keeps its cameras");
    fs::remove_all(cams);
  }
  // A PENDING VIEW EDIT (unit 30g) under the lines that read saved cameras and prepare none. None of them is
  // a launch that frames a view again by the time the cameras' question is asked: a detection benchmark and
  // a player scan of such a game are told first that their game would be calibrated first, and a
  // materialization is the stitcher's own to refuse, which needs a pending one-pass selection
  // (ThePlayerScansLines has that row).
  {
    const std::string hash(64, 'b');
    WriteFramedGame(
        game,
        "stitching: {max_output_width: 1536}\n",
        "    status: pending\n"
        "    stale_from: canvas\n"
        "    invalidation_id: view\n"
        "    reframe: {version: 1, source_generation: generation, source_owner: solve, desired_owner: view, "
        "source_diagnostics: '', source_solver: {control_point_selection: quality-coverage}, source_view: "
        "{projection: general-panini, max_output_width: 0}, source_backend_generation: {invalidation_id: solve}, "
        "desired_view: {projection: general-panini, max_output_width: 1536}, source_image_sha256: [" +
            hash + ", " + hash + "]}\n");
    const std::string pending = "saved (a view edit is pending: the saved request to frame the alignment again)";
    refused_for(
        with(
            program,
            {"--stitching-player-scan-output=" + (games.parent_path() / "framed-scan.yaml").string(),
             "--stitching-player-scan-interval-ms=500",
             "--stitching-player-scan-frame-count=2",
             "-t=4",
             "--start-time=60"}),
        "a player scan of a game that would be calibrated first: " + pending +
            ": Player frame scanning requires a completed baseline calibration",
        "a player scan of a game whose view edit is pending");
    refused_for(
        {"p",
         "--benchmark-detection",
         "-g",
         "saved",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "--time-limit=86400"},
        "the detection benchmark of a game that would be calibrated first: " + pending +
            ": the benchmark plays a saved calibration",
        "a detection benchmark of a game whose view edit is pending");
  }
  WriteMaskedGame(game);
}

// A job's line with each of the line's remaining forms (units 31g and 31h): which answers, the form's
// refusal or the job's own. A job's line is a line, so a form is asked of it as of the same line without the
// flag, and answers in the same words:
// - a form that makes the line no playback's (a word of the launcher's own or of the NVIDIA application's, a
//   letter, a question among the words, what the two tables do not read alike, a line without its sources):
//   the job's questions are asked of a playback's line alone;
// - a form asked of the line's own words ahead of the job's (a configuration root, the scaled window);
// - what the application would end the launch for itself, and the cropper's own maps, which are asked of the
//   launch as it resolves, ahead of the job's questions of a game.
// The job's own refusal answers where it is asked of the line's words and the form behind the launcher's
// reading (the sink that discards beside archives, a benchmark without a time limit), where the start-up
// sees a forced job calibrate (`-f`), and for the rink map's settings of the stitched-only job, which draws
// the map on its archive. A job under the launcher's runner variable is played (TheExportedJob), and a job
// of a game whose cameras the application would find again goes on as its line without the flag does
// (TheLinesRemainingForms, the cameras).
void TheJobsLineWithTheForms(const fs::path& games) {
  for (const char* name :
       {"HSTREAM_JOB_MANIFEST",
        "HSTREAM_BATCH_PREVIEW_DIR",
        "HSTREAM_CALIBRATION_PENDING",
        "HSTREAM_CALIBRATION_INVALIDATION_ID",
        "HSTREAM_AMD_PROGRAM_RUNNER",
        "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",
        "HM_CONFIG_ROOT"})
    unsetenv(name);
  const fs::path game = games / "saved";
  WriteMaskedGame(game);
  const fs::path manifest = games.parent_path() / "job-forms-run.yaml";
  std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  const auto job = [](const std::string& sinks, std::vector<std::string> more = {}) {
    std::vector<std::string> line{
        "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--encode-job"};
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  // The stitched-only job as the exporter writes it, which chooses not to record.
  const auto stitched_only = [&](std::vector<std::string> more = {}) {
    more.insert(more.begin(), {"--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false"});
    return job("ENCODE_STITCHED_FILE", more);
  };
  const auto without_the_flag = [](std::vector<std::string> line) {
    line.erase(std::remove(line.begin(), line.end(), std::string("--encode-job")), line.end());
    return line;
  };
  const std::string does_not_take = "The AMD application does not take ";
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };
  // The form answers: the job's line is refused by a form's name, in the words the same line without the flag
  // is refused in, and the game is as it was.
  const auto the_forms = [&](const std::vector<std::string>& line, const std::string& why) {
    const std::string before = Listing(game);
    std::optional<int> with, without;
    const std::string said = Says(why, [&] { with = Start(line); });
    const std::string flagless = Says(why + ", without the flag", [&] { without = Start(without_the_flag(line)); });
    Expect(with && *with == 78 && without && *without == 78, why + ": refused with 78, with the flag and without");
    Expect(said.rfind(does_not_take, 0) == 0, why + ": by a form's name: " + said);
    Expect(said == flagless, why + ": in the words of the same line without the flag: " + said + " and " + flagless);
    Expect(Listing(game) == before, why + ": the game is as it was");
  };
  // The job's own refusal answers, where the same line without the flag is refused by the form's name.
  const auto the_jobs = [&](const std::vector<std::string>& line, const std::string& words, const std::string& why) {
    std::optional<int> with, without;
    const std::string said = Says(why, [&] { with = Start(line); });
    const std::string flagless = Says(why + ", without the flag", [&] { without = Start(without_the_flag(line)); });
    Expect(with && *with == 78, why + ": refused with 78");
    Expect(said == Refusal("hm::application::StartUp", words.c_str()), why + ": the job's own words: " + said);
    Expect(
        without && *without == 78 && flagless.rfind(does_not_take, 0) == 0,
        why + ": and the same line without the flag by the form's name: " + flagless);
  };
  opened(job("ENCODE_FILE"), "a job of the game");
  opened(stitched_only(), "the stitched-only job of the game");

  // A FORM THAT MAKES THE LINE NO PLAYBACK'S: the form's name, with the flag as without.
  for (const std::vector<std::string>& more : std::vector<std::vector<std::string>>{
           {"--benchmark-stitching", "-t=5"},
           {"--gpu-id", "0"},
           {"--show-stitching=0.5"},
           {"--headless-render-video"},
           {"--int8-sample-count=64"},
           {"--input-uri=file:///a.mp4"},
           {"-o", "playback.realtime=false"},
           {"-p", "playback.realtime=false"},
           {"-e", "URI-MULTIPLE"},
           {"-k", "ENCODE_FILE"},
           {"-x", "0"},
           {"-d", "graph.dot"},
           {"-i", "file:///a.mp4"},
           {"--version"},
           {"--"},
           {"word"},
           {"-ft=0.25"},
           {"--label", "-v"},
           {"--force-reconfigure=1"},
           {"--progress-ui-lines=02"},
           {"-g", "saved"},
           {"--enable-sinks=ENCODE_FILE"},
           {"--enable-sources=URI-MULTIPLE"}}) {
    std::string words;
    for (const std::string& word : more)
      words += " " + word;
    the_forms(job("ENCODE_FILE", more), "a job's line with" + words);
  }
  the_forms({"p", "-g", "saved", "--enable-sinks=ENCODE_FILE", "--encode-job"}, "a job's line that names no sources");
  // The flag's own word in two forms the tables do not read alike: given a value, and in a value's place.
  for (const std::vector<std::string>& line : std::vector<std::vector<std::string>>{
           {"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--encode-job=1"},
           {"p",
            "-g",
            "saved",
            "--enable-sources=URI-MULTIPLE",
            "--enable-sinks=ENCODE_FILE",
            "--label",
            "--encode-job"}}) {
    std::optional<int> finished;
    const std::string why = "the job's flag as " + line.back();
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(said.rfind(does_not_take, 0) == 0 && said == RefusedAsALaunch(line), why + ": by the form's name: " + said);
  }

  // A FORM ASKED OF THE LINE'S OWN WORDS AHEAD OF THE JOB'S: the scaled window, and a configuration root.
  the_forms(job("ENCODE_FILE", {"--show-scaled=0.5"}), "a job with the scaled window on Program's line");
  the_forms(stitched_only({"--show-scaled=0.5"}), "the stitched-only job with the scaled window");
  the_forms(job("ENCODE_FILE", {"--show-scaled=0"}), "a job with a window scaled to nought");
  {
    const auto bundled = hm::baseline_config::resolve_root();
    Expect(bundled.ok(), "the configuration's directory is found");
    if (bundled.ok()) {
      // A root that links the two files every launch reads and lacks the program's others: a job's line
      // names no structural file, so it is refused by the first file the root lacks, as its line is.
      const fs::path linked = games.parent_path() / "job-linked-configs";
      fs::remove_all(linked);
      fs::create_directories(linked);
      for (const char* name : {"baseline.yaml", "ds_hockey_app_config.yaml"})
        fs::create_symlink(*bundled / name, linked / name);
      setenv("HM_CONFIG_ROOT", linked.c_str(), 1);
      the_forms(job("ENCODE_FILE"), "a job under a configuration root that links the program's two files");
      the_forms(stitched_only(), "the stitched-only job under such a root");
      unsetenv("HM_CONFIG_ROOT");
      fs::remove_all(linked);
    }
  }

  // WHAT THE APPLICATION WOULD END THE LAUNCH FOR ITSELF, and the cropper's own maps: asked of the launch as
  // it resolves, ahead of the job's questions of a game.
  for (const std::vector<std::string>& more : std::vector<std::vector<std::string>>{
           {"--options=pipeline.application.complete-configuration=0"},
           {"--options=runtime.gpu_memory_profile=tiny"},
           {"--options=pipeline.primary-gie.tiled-inference.enable=1", "--options=pipeline.primary-gie.batch-size=4"},
           {"--options=runtime.video_converter=nvvideoconvert"},
           {"--start-time=10", "--clip-end-time=5"},
           {"--start-time=10", "--clip-end-time=20", "-t=5"},
           {"--options=playback.realtime=1"},
           {"--options=pipeline.tiled-display.enable=1"},
           {"--options=pipeline.hmplaycropper.properties.no-crop=1"},
           {"--options=pipeline.hmplaycropper.private-properties.output-width=1280"}}) {
    std::string words;
    for (const std::string& word : more)
      words += " " + word;
    the_forms(job("ENCODE_FILE", more), "a job with" + words);
  }
  // The stitched-only job, whose line without the flag the launcher's parser turns down: the form's name.
  {
    const std::string why = "the stitched-only job whose configuration is not completed";
    const std::string before = Listing(game);
    std::optional<int> finished;
    const std::string said = Says(
        why, [&] { finished = Start(stitched_only({"--options=pipeline.application.complete-configuration=0"})); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said.rfind(does_not_take + "a launch whose configuration is not completed", 0) == 0,
        why + ": by the form's name: " + said);
    Expect(Listing(game) == before, why + ": the game is as it was");
  }

  // THE JOB'S OWN REFUSAL ANSWERS.
  const std::string publishes_nothing =
      " needs a time limit and cannot run calibration, cleanup, scans, previews, pacing or publication";
  // The sink that discards beside archives: a job's sinks are asked of the line's words, ahead of the
  // launcher's reading, which the form is asked of.
  the_jobs(
      job("ENCODE_FILE,FAKE"),
      "an encode job's line that names a sink that is no file encoder (FAKE): a job writes archives alone "
      "(ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, ENCODE_STITCHED_FILE)",
      "a job with the sink that discards beside its archive");
  // A benchmark without a time limit: the job's line is a playback's, and is asked the job's questions.
  the_jobs(
      job("ENCODE_FILE", {"--benchmark-stitching-only"}),
      "an encode job that is a benchmark (--encode-job with --benchmark-stitching-only): The stitching benchmark" +
          publishes_nothing,
      "a job that is the stitching benchmark without a time limit");
  the_jobs(
      job("ENCODE_FILE", {"--benchmark-detection"}),
      "an encode job that is a benchmark (--encode-job with --benchmark-detection): The detection benchmark" +
          publishes_nothing,
      "a job that is the detection benchmark without a time limit");
  // The forced calibration's letter, which the unit opens as a word of its own: a forced job calibrates, and
  // is refused by the job's name as with the long word.
  for (const char* forced : {"-f", "--force-reconfigure"}) {
    for (const auto& line : {job("ENCODE_FILE", {forced}), stitched_only({forced})}) {
      std::optional<int> finished;
      const std::string why = std::string("a job with ") + forced +
          (line[4].find("STITCHED") != std::string::npos ? ", the stitched-only job" : "");
      const std::string said = Says(why, [&] { finished = Start(line); });
      Expect(finished && *finished == 78, why + ": refused with 78");
      Expect(
          said ==
              Refusal(
                  "hm::application::StartUp",
                  "an encode job of a game that would be calibrated first: saved (--force-reconfigure): a job plays "
                  "a saved alignment, and makes a rink mask only where it is of a selected time, in passes of its "
                  "own"),
          why + ": " + said);
    }
  }
  // The rink map's settings of the stitched-only job, which draws the map on its archive: the job's own
  // question, in the resolver's words, ahead of the form of a line that is not Program's.
  {
    std::optional<int> finished;
    const std::string why = "the stitched-only job with the map's pool frames its resolver does not take";
    const std::string said =
        Says(why, [&] { finished = Start(stitched_only({"--options=output.rink-map.pool-frames=1"})); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said ==
            Refusal(
                "hm::application::StartUp",
                "a stitched-only job whose rink map's settings do not resolve: Invalid output.rink-map size, "
                "position or pool-frames (2..32)"),
        why + ": " + said);
  }
  WriteMaskedGame(game);
  fs::remove(manifest);
  unsetenv("HSTREAM_JOB_MANIFEST");
}

// The arithmetic the offsets are read back by is the configurator's own: the statement stands in its
// source as media/CutFrameOffset.h writes it. A change of the one is then a change of the other.
void TheConfiguratorsCut(const char* source) {
  std::ifstream file(source);
  std::stringstream text;
  text << file.rdbuf();
  const std::string code = text.str();
  Expect(!code.empty(), std::string("the configurator's source is read: ") + source);
  for (const char* statement :
       {"const auto frames = get_node_value<double>(offsets, side, 0.0);",
        "const long double ns = static_cast<long double>(frames) * format.fps_d * GST_SECOND / format.fps_n;",
        "if (!std::isfinite(ns) || ns < 0 || ns >= GST_CLOCK_TIME_NONE)",
        "pipeline[\"hmstitcher\"][side + \"-frame-offset-ns\"] = std::to_string(static_cast<uint64_t>(ns));",
        "HM_ASSIGN_OR_RETURN(format, "
        "stitching::ReadCameraTrackFormat(file_maybe_in_game_dir(playlists[camera]->front())));"}) {
    const size_t first = code.find(statement);
    Expect(
        first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
        std::string("the configurator's statement stands once: ") + statement);
  }
}
// The game's directory in a launch's resolved document (ArchiveRinkMap.h): the configurator writes it for
// the stitcher of every stage and for a play tracker that is on, in one function and from one directory, so
// that the two keys are one directory where both stand. The two assignments and the two calls stand once
// each in its source, the calls in one function with no other directory named between them.
void TheConfiguratorsGameDirectory(const char* source) {
  std::ifstream file(source);
  std::stringstream text;
  text << file.rdbuf();
  const std::string code = text.str();
  Expect(!code.empty(), std::string("the configurator's source is read for the game's directory: ") + source);
  const std::string tracker =
      "HM_RETURN_IF_ERROR(materialize_playtracker_config(pipeline, game_dir, pipeline_config_dir));";
  const std::string stitcher =
      "HM_RETURN_IF_ERROR(setup_stitcher_and_masks(pipeline, game_dir, force, pipeline_has_hmstitcher));";
  for (const std::string& statement :
       {std::string("section[\"private-properties\"][\"rink-camera-game-directory\"] = game_dir.string();"),
        std::string("pipeline[\"hmstitcher\"][\"config-file\"] = std::string(game_dir);"),
        tracker,
        stitcher}) {
    const size_t first = code.find(statement);
    Expect(
        first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
        "the configurator's statement of the game's directory stands once: " + statement);
  }
  const size_t first = code.find(tracker), second = code.find(stitcher);
  const bool ordered = first != std::string::npos && second != std::string::npos && first < second;
  const std::string between = ordered ? code.substr(first, second - first) : std::string();
  Expect(
      ordered && between.find("\n}\n") == std::string::npos && between.find("game_dir =") == std::string::npos,
      "the play tracker's key and the stitcher's are given one directory, in one function");
  // The stitcher's key is written for a stitcher that is on and for one that is off: its assignment is a
  // statement of the block of a pipeline that has the stitcher's section, under no other test. Between that
  // block's first line and the assignment every brace that opens closes, and none closes the block. So no
  // stage is left with what a layer wrote into the key: the structural file has the section.
  const std::string definition = "absl::Status Configurator::setup_stitcher_and_masks(";
  const std::string defined = "const bool has_hmstitcher_section = get_node(pipeline, \"hmstitcher\")->IsDefined();";
  const std::string section = "if (has_hmstitcher_section) {";
  const std::string assignment = "pipeline[\"hmstitcher\"][\"config-file\"] = std::string(game_dir);";
  const size_t function = code.find(definition);
  const size_t test = function == std::string::npos ? function : code.find(defined, function);
  const size_t block = test == std::string::npos ? test : code.find(section, test);
  const size_t end = function == std::string::npos ? function : code.find("\n}\n", function);
  const size_t written = code.find(assignment);
  const bool placed = block != std::string::npos && written != std::string::npos && end != std::string::npos &&
      block < written && written < end;
  int depth = 0, least = 0;
  if (placed)
    for (size_t at = block + section.size(); at < written; ++at) {
      depth += code[at] == '{' ? 1 : code[at] == '}' ? -1 : 0;
      least = std::min(least, depth);
    }
  Expect(
      placed && depth == 0 && least == 0,
      "the stitcher's key is written wherever the pipeline has the stitcher's section, the stitcher on or off");
}
} // namespace

// The benchmark's device record (Sources.cpp, `HSTREAM_BENCHMARK_DEVICE name= node=`): the sources' side says
// it for a launch that repeats one pair and for a detection benchmark's launch (unit 31c), and for no other.
// The sources of a stitched playback, which is what a context here is, and of a launch that has Program's
// stages on, are made with the mux's own line on the standard output and no record. A launch that repeats
// one pair and a detection benchmark's launch ask the device for the record before the sources are made:
// - a device no host has (the game's settings name device 97) does not answer: no record is said and no
//   source is made, in the side's words. These rows are the same on every host.
// - the launch's own device answers as the host does, and the row takes either answer and holds it to its own
//   words. Where a Radeon is in reach (a ROCm host's own test run, the AMD container) it answers: the record
//   is said once, with a name and a render node that is there, and the sources are made. Where none is (a
//   container without a GPU, a host without one) it does not: no record, no source, the same sentence.
// A launch that says neither the record nor that sentence has not asked.
// Called last: from its record on, the process is a detection benchmark's launch.
void TheDeviceRecordOfABenchmark(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  struct Made {
    bool made = false;
    std::string errors;
    std::string printed;
  };
  const auto made_with = [&](const std::function<void(HmApp&)>& change,
                             const std::string& game = "device",
                             const std::string& saved = "") {
    const auto context = Context(games, game, chapters, saved);
    application.stage_contexts[0] = {context};
    change(*context);
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    gboolean made = FALSE;
    Made answer;
    answer.printed = Written(STDOUT_FILENO, [&] {
      answer.errors =
          Written(STDERR_FILENO, [&] { made = create_multi_source_bin(2, context->config.multi_source_config, &bin); });
    });
    if (made)
      release_uri_playlist_generation_state(&bin);
    application.stage_contexts[0].clear();
    answer.made = made != FALSE;
    return answer;
  };
  const std::string record = "HSTREAM_BENCHMARK_DEVICE";
  const std::string unanswered =
      "The cameras' source could not be made: Cannot identify the benchmark GPU (create_multi_source_bin)\n";
  const std::string absent = "runtime:\n  amd:\n    gpu_id: 97\n";
  Made answer = made_with([](HmApp&) {});
  Expect(
      answer.printed.find(record) == std::string::npos,
      "a stitched playback: no device record is said: " + answer.printed);
  Expect(
      answer.made && answer.errors.empty(),
      "a stitched playback's sources are made, and say no device record: " + answer.errors);
  answer = made_with([](HmApp& app) {
    app.config.primary_gie_config.enable = TRUE;
    app.config.tracker_config.enable = TRUE;
  });
  Expect(
      answer.printed.find(record) == std::string::npos,
      "a launch with Program's stages: no device record is said: " + answer.printed);
  Expect(
      answer.made && answer.errors.empty(),
      "an ordinary launch's sources are made, and say no device record: " + answer.errors);
  // A launch that repeats one pair asks its device: one no host has.
  answer = made_with(
      [](HmApp& app) {
        app.config.hmsticher_config.repeat_fps_n = 60;
        app.config.hmsticher_config.repeat_fps_d = 1;
      },
      "device-absent",
      absent);
  Expect(
      answer.printed.find(record) == std::string::npos && !answer.made,
      "a launch that repeats a pair asks its device, and one that is not there has no record and no source: " +
          answer.printed);
  Expect(
      answer.errors == unanswered,
      "the repeated pair's device that does not answer, in the side's words: " + answer.errors);
  // A detection benchmark's launch: the record is asked of the device before the sources are made.
  Expect(!hm::application::amd::run::DetectionsReported(), "the process is no detection benchmark's launch yet");
  hm::application::amd::run::ReportDetections();
  // A device no host has.
  answer = made_with([](HmApp&) {}, "device-absent", absent);
  Expect(
      answer.printed.find(record) == std::string::npos && !answer.made,
      "a detection benchmark's launch asks its device, and one that is not there has no record and no source: " +
          answer.printed);
  Expect(answer.errors == unanswered, "a device that does not answer is said in the side's words: " + answer.errors);
  // The launch's own device: the host's answer.
  answer = made_with([](HmApp&) {});
  if (answer.printed.find(record) != std::string::npos) {
    // It answers: one record, `HSTREAM_BENCHMARK_DEVICE name=NAME node=/dev/dri/by-path/pci-ADDRESS-render`.
    std::vector<std::string> records;
    std::istringstream lines(answer.printed);
    for (std::string line; std::getline(lines, line);)
      if (line.find(record) != std::string::npos)
        records.push_back(line);
    const std::string name = record + " name=", node = " node=";
    bool whole = records.size() == 1 && records[0].rfind(name, 0) == 0;
    if (whole) {
      const size_t at = records[0].find(node + "/dev/dri/by-path/pci-");
      const std::string render = "-render";
      whole = at != std::string::npos && at > name.size() && records[0].size() > render.size() &&
          records[0].compare(records[0].size() - render.size(), render.size(), render) == 0 &&
          fs::exists(records[0].substr(at + node.size()));
    }
    Expect(
        whole, "a device that answers is said once, by its name and by a render node that is there: " + answer.printed);
    Expect(
        answer.made && answer.errors.empty(),
        "a detection benchmark's sources are made where its device answers: " + answer.errors);
    // For a reader of this run: which answer it held.
    std::cout << "the benchmark's device answers on this host: " << (records.empty() ? record : records[0])
              << std::endl;
  } else {
    // It does not, as the device no host has.
    Expect(!answer.made, "a detection benchmark's launch makes no source where its device does not answer");
    Expect(answer.errors == unanswered, "and says so in the side's words: " + answer.errors);
    std::cout << "the benchmark's device does not answer on this host" << std::endl;
  }
}

int main(int argc, char** argv) {
  // Ahead of everything that makes the process's object of a reader: it runs behind that object's end.
  std::atexit(TheTestsOwnEnd);
  gst_init(&argc, &argv);
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " <configurator.cpp> <amd_sides/Sinks.cpp>" << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-playing-sides-" + std::to_string(getpid()));
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  fs::create_directories(root / "tmp");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_CONFIG_HOME", (home / "config").c_str(), 1);
  setenv("XDG_STATE_HOME", (home / "state").c_str(), 1);
  setenv("XDG_CACHE_HOME", (home / "cache").c_str(), 1);
  setenv("TMPDIR", (root / "tmp").c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  // A managed reader makes no first-run preferences in the home.
  setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
  const Chapters chapters{root / "left 1.mp4", root / "left 2.mp4", root / "right.mp4"};
  hm::gpu::test::WriteMain10Camera(chapters.left_first, 384, 192, 25, 3, 96);
  hm::gpu::test::WriteMain10Camera(chapters.left_second, 384, 192, 25, 5, 80);
  hm::gpu::test::WriteMain10Camera(chapters.right, 256, 128, 50, 16, 120);
  TheConfiguratorsCut(argv[1]);
  TheConfiguratorsGameDirectory(argv[1]);
  TheSourcesOfABinNeverMade();
  // Before any other source is made: the process's first sources begin its one reading of the chapters'
  // lengths (unit 24b).
  TheLengthsAskedAhead(games, root, chapters);
  WhatTheBuilderRefuses(games, chapters);
  TheSourcesMade(games, chapters);
  TheSourcesMadeAgain(games, chapters);
  TheSourcesASeekReplaces(games, chapters);
  AStopBehindAPausedPipeline(games, chapters);
  WhatTheElementIsMadeFrom(games, root, chapters);
  TheReaderBegunAheadOfTheSources(games, chapters);
  TheSinks();
  TheWindowsOfARenderSink(games, chapters);
  ThePreviewsChannelsAcrossASeek(games, chapters);
  ThePreviewTakesTheArchivesMap(games, chapters);
  TheMapOfAStageThatOnlyStitches(games, chapters, argv[2]);
  TheSinksReadTheGraphsRecord(games, chapters);
  ThePreviewOfAGraphACalibrationRetires(games, chapters);
  ThePreviewOfAGraphThatFollowsNone(games, chapters);
  ThePreviewOfAGraphThatIsKept(games, chapters);
  ThePreviewOfAStage(games, chapters);
  TheStitchedMonitorOfAStage(games, chapters);
  TheLastRecordOfAStage(games, chapters);
  TheBuildersOfProgramsBins(games, chapters);
  TheCommandBytes();
  // Last: a launch that goes on changes what a converter's name answers for the rest of the process.
  TheLaunchTheStartUpOpens(games);
  // The player scan's lines (unit 31f), in the environment those rows leave.
  ThePlayerScansLines(games);
  // A view framed again (unit 30g), in the same environment.
  TheViewFramedAgain(games);
  // The scoreboard's other doors (unit 30d), in the same environment.
  TheScoreboardsOtherDoors(games);
  // The selection's watch as the sources' side tells it (unit 30d), behind the start-up's rows.
  TheSelectionsWatchAtTheSources(games, chapters);
  // The count at a camera's cropper as the sources' side makes it (unit 31i), on the same records.
  TheCountAtACamerasCropper(games, chapters);
  // The line's remaining forms (unit 31h), in the same environment.
  TheLinesRemainingForms(games);
  // The exported job's line (unit 31g), behind the lines it is read as.
  TheExportedJob(games);
  // And a job's line with each of the line's remaining forms (units 31g and 31h).
  TheJobsLineWithTheForms(games);
  // The last source a launch can make without asking its device: it is left with the reader it was given,
  // for the test's own end (unit 24c).
  ASourceLeftWithItsReader(games, chapters);
  // And after it: from here on the process is a detection benchmark's launch.
  TheDeviceRecordOfABenchmark(games, chapters);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
