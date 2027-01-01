// How an AMD side reads the launch's resolved document (ResolvedDocument.h), and what model preparation
// makes of one: with contexts as the application holds them, each an HmApp whose configurator has loaded
// the baseline and a game of this test's, handed to the preview side as the application hands them.
// No launch is made and no GPU is asked: a context is loaded and its document written into here. A
// detector is never compiled here: each case of an enabled detector ends before that, at its request, at
// MIOpen's cache, or at an inference file the AMD launcher's own reading refuses
// (amd_model_preparation_graph_test compiles one on a device).
// The sinks' seam is asked for an instance's archives with a stage's context too (unit 26): each case of it
// ends at something the context's document refuses, before the device's render node is looked for.
// And the configurator's own mapping of a scoreboard's settings is asked on such a context (unit 30d): what
// it refuses, it refuses with a status and one of nine sentences.
// And the recording's reader that model preparation begins ahead (unit 24c, ReaderAhead.h): what of it the
// pipeline's document says, against the application's own parse of the same sections, and of sections the
// configurator's own three functions wrote; where it is placed, against the application's own function; and
// the step in its place among the steps, with stand-ins for the detector's maker and for what opens the
// cameras: no camera is opened here. A plan requires GStreamer's VA plugin, as a making of sources does,
// and that plugin opens the device's node where it registers: those rows run with a stand-in of its name
// in the registry and the plugin itself out of it, and the launch's own makers, which are the device's, are
// asked by amd_reader_ahead_graph_test. So this process opens no device's file on any host, which its last
// row holds.
// docs/gpu-backend-one-application-plan.md, units 23 to 26, 24c and 30d.
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/configurator.h"
#include "src/apps/hstream-cli/deepstream_app.h"

// The application's parser of the stitcher's section, which no header declares.
gboolean parse_hmstitcher_yaml(HmStitcherConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

namespace hm {
// The configurator's own three functions that write what a reader is made from into a pipeline's document,
// asked as its whole configuration asks them, in its order: each camera's rate and offset, the two lists,
// and the stitcher's depth.
struct ConfiguratorTestAccess {
  static absl::Status WriteTheCameras(
      Configurator* configurator,
      const std::vector<std::string>& left,
      const std::vector<std::string>& right,
      const YAML::Node& offsets,
      YAML::Node pipeline) {
    size_t width = 0, height = 0, area = 0, sources = 0;
    if (const absl::Status written =
            configurator->apply_frame_offsets_and_sizes(left, right, offsets, width, height, area, pipeline);
        !written.ok())
      return written;
    configurator->configure_audio(pipeline, left, right, sources);
    return configurator->configure_source_bit_depth(
        pipeline, {std::optional<std::string>(left.front()), std::optional<std::string>(right.front())}, false, nullptr);
  }
};
} // namespace hm

namespace {
namespace fs = std::filesystem;
int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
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

  std::unique_ptr<hm::application::Preview> MakePreview() {
    return hm::application::MakePreview({windows, source_windows,   render_window,  routes,      channels,    overlays,
                                         game,    rink_requested,   rink_active,    interrupted, layers,      {},
                                         {},      stage_windows,    stage_contexts, stage,       quit,        loop,
                                         scan,    scan_interrupted, recreation,     access,      seek_blocks, nullptr,
                                         nullptr, nullptr,          nullptr});
  }
};

// A context whose configurator has loaded the baseline and the game `name`, as the application loads one
// before it puts it into a stage.
std::shared_ptr<HmApp> Context(const fs::path& games, const std::string& name) {
  fs::create_directories(games / name / "_hockeymon");
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cout << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  return context;
}

// The document a context's configurator holds, as a handle this test writes through.
YAML::Node Written(const std::shared_ptr<HmApp>& context) {
  return context->configurator().config();
}

void TheDocument(const fs::path& games) {
  using hm::application::amd::ResolvedDocument;
  const std::string none = "The resolved document was asked for where no application holds one";
  Expect(ResolvedDocument().status().message() == none, "no application: " + ResolvedDocument().status().ToString());
  {
    Application application;
    const auto preview = application.MakePreview();
    Expect(
        ResolvedDocument().status().message() == "Stage 0 has no configured pipeline",
        "an application that has configured nothing");
    const auto first = Context(games, "first"), second = Context(games, "second");
    Written(first)["test"]["which"] = "first";
    Written(second)["test"]["which"] = "second";
    application.stage_contexts[0].push_back(first);
    auto document = ResolvedDocument();
    Expect(document.ok(), "a stage of one context has a document: " + document.status().ToString());
    Expect(
        document.ok() && document->is(first->configurator().config()),
        "the document is the context's own, not a copy of it");
    Expect(
        document.ok() && (*document)["test"]["which"].as<std::string>() == "first" &&
            (*document)["runtime"]["amd"]["gpu_id"].IsDefined(),
        "what the configurator resolved is read through it, the baseline's runtime.amd among it");
    // What the application writes into its document afterwards is read too: a handle, not a snapshot.
    Written(first)["test"]["later"] = "written after";
    Expect((*document)["test"]["later"].as<std::string>() == "written after", "a handle on the document");

    // The stage the application is on decides, and a stage it has no context for has no document.
    application.stage_contexts[-1].push_back(second);
    application.stage = -1;
    document = ResolvedDocument();
    Expect(
        document.ok() && (*document)["test"]["which"].as<std::string>() == "second",
        "the document of the stage the application is on");
    application.stage = 5;
    Expect(
        ResolvedDocument().status().code() == absl::StatusCode::kFailedPrecondition &&
            ResolvedDocument().status().message() == "Stage 5 has no configured pipeline",
        "a stage without a context: " + ResolvedDocument().status().ToString());
    application.stage_contexts[5];
    Expect(ResolvedDocument().status().message() == "Stage 5 has no configured pipeline", "a stage with an empty list");

    // An AMD stage has one pipeline: a second context in the stage is refused by name.
    application.stage = 0;
    application.stage_contexts[0].push_back(second);
    Expect(
        ResolvedDocument().status().code() == absl::StatusCode::kUnimplemented &&
            ResolvedDocument().status().message() ==
                "The AMD application does not yet support a stage of 2 pipelines (hm::application::amd::ResolvedDocument)",
        "a stage of two contexts: " + ResolvedDocument().status().ToString());
    application.stage_contexts[0].pop_back();
    Expect(ResolvedDocument().ok(), "and of one again");

    // A second preview object is the one that answers while it lives. When it goes no application answers:
    // the object is one a process.
    {
      Application other;
      other.stage_contexts[0].push_back(second);
      const auto later = other.MakePreview();
      document = ResolvedDocument();
      Expect(
          document.ok() && (*document)["test"]["which"].as<std::string>() == "second",
          "the application made last answers");
    }
    Expect(ResolvedDocument().status().message() == none, "an application that is gone takes its documents with it");
    // An earlier object that goes while a later one lives takes nothing of the later one's.
    {
      Application other, third;
      auto early = other.MakePreview();
      third.stage_contexts[0].push_back(second);
      const auto late = third.MakePreview();
      early.reset();
      document = ResolvedDocument();
      Expect(
          document.ok() && (*document)["test"]["which"].as<std::string>() == "second",
          "an earlier application that goes leaves the later one's document: " + document.status().ToString());
    }
    Expect(ResolvedDocument().status().message() == none, "and the later one takes its own with it");
  }
  Expect(ResolvedDocument().status().message() == none, "no application again");
}

// The context a part of a pipeline belongs to (unit 24): asked with members of a context's pipeline as the
// builders of the seams are handed them, and with what no context holds.
void TheContextOfAPart(const fs::path& games) {
  using hm::application::amd::ContextOf;
  const auto first = Context(games, "part-first"), second = Context(games, "part-second");
  Expect(ContextOf(&first->pipeline.multi_src_bin) == nullptr, "no application: a part has no context");
  Application application;
  const auto preview = application.MakePreview();
  Expect(ContextOf(&first->pipeline.multi_src_bin) == nullptr, "a stage with no context: a part has none");
  application.stage_contexts[0].push_back(first);
  // What a builder is handed: the sources' parent bin, the stitcher's bin, a common element's bin, an
  // instance's sinks.
  Expect(ContextOf(&first->pipeline.multi_src_bin) == first.get(), "the sources' bin");
  Expect(ContextOf(&first->pipeline.hmstitcher_bin) == first.get(), "the stitcher's bin");
  Expect(ContextOf(&first->pipeline.common_elements.tracker_bin) == first.get(), "the tracker's bin");
  Expect(ContextOf(&first->pipeline.common_elements.primary_gie_bin) == first.get(), "the detector's bin");
  Expect(ContextOf(&first->pipeline.dsfieldmask_bin) == first.get(), "the field mask's bin");
  Expect(ContextOf(&first->pipeline.instance_bins[0].sink_bin) == first.get(), "the first instance's sinks");
  Expect(
      ContextOf(&first->pipeline.instance_bins[MAX_SOURCE_BINS - 1].hmaudio_bin) == first.get(),
      "the last instance's audio");
  // The pipeline's own first and last bytes, and a field inside a bin.
  Expect(ContextOf(&first->pipeline) == first.get(), "the pipeline itself");
  Expect(
      ContextOf(reinterpret_cast<const char*>(&first->pipeline) + sizeof(first->pipeline) - 1) == first.get(),
      "the pipeline's last byte");
  Expect(ContextOf(&first->pipeline.hmstitcher_bin.elem_hmstitcher) == first.get(), "a field of a bin");
  // What is the context's and not its pipeline's, what follows the pipeline, another context's bin, a bin
  // of no context, and nothing.
  Expect(ContextOf(&first->config) == nullptr, "the context's configuration is no part of its pipeline");
  Expect(ContextOf(first.get()) == nullptr, "the context's own first byte is no part of its pipeline");
  Expect(
      ContextOf(reinterpret_cast<const char*>(&first->pipeline) + sizeof(first->pipeline)) == nullptr,
      "the byte after the pipeline");
  Expect(ContextOf(reinterpret_cast<const char*>(&first->pipeline) - 1) == nullptr, "the byte before the pipeline");
  Expect(ContextOf(&second->pipeline.multi_src_bin) == nullptr, "a bin of a context the stage does not have");
  NvDsSrcParentBin loose{};
  Expect(ContextOf(&loose) == nullptr, "a bin of no context");
  Expect(ContextOf(nullptr) == nullptr, "nothing");
  // The context's settings and document are read through the answer.
  Written(first)["test"]["which"] = "part-first";
  first->config.primary_gie_config.unique_id = 7;
  HmApp* found = ContextOf(&first->pipeline.common_elements.tracker_bin);
  Expect(
      found && found->config.primary_gie_config.unique_id == 7 &&
          found->configurator().config()["test"]["which"].as<std::string>() == "part-first",
      "the context's configuration and its document are read through it");
  // A stage of two contexts: each part's own.
  application.stage_contexts[0].push_back(second);
  Expect(
      ContextOf(&first->pipeline.hmstitcher_bin) == first.get() &&
          ContextOf(&second->pipeline.hmstitcher_bin) == second.get(),
      "a stage of two contexts answers each part with its own");
  // The stage the application is on decides.
  application.stage = 3;
  Expect(ContextOf(&first->pipeline.multi_src_bin) == nullptr, "a part of another stage's context");
  application.stage_contexts[3].push_back(second);
  Expect(
      ContextOf(&second->pipeline.multi_src_bin) == second.get() &&
          ContextOf(&first->pipeline.multi_src_bin) == nullptr,
      "the stage the application is on");
}

// Whether the registry has a factory, and the file of the plugin that owns it.
std::optional<std::string> FactoryFile(const char* name) {
  GstElementFactory* factory = gst_element_factory_find(name);
  if (!factory)
    return std::nullopt;
  GstPlugin* plugin = gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory));
  const char* file = plugin ? gst_plugin_get_filename(plugin) : nullptr;
  std::string found = file ? file : "";
  if (plugin)
    gst_object_unref(plugin);
  gst_object_unref(factory);
  return found;
}

// The graph's factories: the camera converter's and the three of the stitcher's plugin.
const char* const kGraphFactories[] = {"dsxvideoconvert", "hmstitcher", "vpplaytracker", "playcropper"};

bool NoGraphFactory() {
  for (const char* name : kGraphFactories)
    if (FactoryFile(name))
      return false;
  return true;
}

// A registry without one of its plugins while `call` runs: the plugin and its features are put back. A
// registry that never had the plugin runs the call as it is. The plugin is not loaded by this.
void WithoutPlugin(const char* name, const std::function<void()>& call) {
  GstRegistry* registry = gst_registry_get();
  GstPlugin* plugin = gst_registry_find_plugin(registry, name);
  if (!plugin) {
    call();
    return;
  }
  GList* features = gst_registry_get_feature_list_by_plugin(registry, name);
  gst_registry_remove_plugin(registry, plugin);
  call();
  gst_registry_add_plugin(registry, plugin);
  for (GList* feature = features; feature; feature = feature->next)
    gst_registry_add_feature(registry, GST_PLUGIN_FEATURE(feature->data));
  gst_plugin_feature_list_free(features);
  gst_object_unref(plugin);
}

// The steps of the preparation, each by itself (ModelSteps.h), before anything has loaded a plugin. Three
// of the steps are functions of their own sources and have their tests there: Program's size
// (amd_program_size_test), MIOpen's kernel cache (amd_miopen_cache_test) and the section written for the
// application's parser (amd_detector_request_test).
void TheSteps(const fs::path& games) {
  namespace amd = hm::application::amd;
  namespace models = hm::application::amd::models;
  Expect(NoGraphFactory(), "GStreamer has started and has none of the graph's factories: nothing put them on its path");

  // One device.
  YAML::Node pipeline = YAML::Load(
      "source0: {enable: 1, gpu-id: 1}\n"
      "streammux: {gpu-id: 1}\n"
      "hmstitcher: {enable: 1, gpu-id: 1}\n"
      "sink0: {enable: 1, gpu-id: 1}\n"
      "sink1: {enable: 0, gpu-id: 3}\n");
  Expect(models::OneDevice(pipeline, 1).ok(), "every section the graph has on the launch's device");
  absl::Status status = models::OneDevice(pipeline, 0);
  Expect(
      absl::IsInvalidArgument(status) &&
          status.message().find("gpu-id is 1 and runtime.amd.gpu_id is 0") != std::string_view::npos,
      "another device is refused with both numbers: " + status.ToString());
  Expect(
      models::OneDevice(YAML::Node(), 0).ok() && models::OneDevice(YAML::Load("[a]"), 0).ok(),
      "no pipeline, no section");
  // A section that is no map names no device, and a name that only looks like a numbered section is none:
  // a section the graph has not may name any device.
  Expect(
      models::OneDevice(YAML::Load("sink0: text\nsource0: [1]\nstreammux: 3\n"), 0).ok(),
      "sections that are no maps name no device");
  Expect(
      models::OneDevice(
          YAML::Load(
              "tracke9: {enable: 1, gpu-id: 5}\n"
              "sinks: {enable: 1, gpu-id: 5}\n"
              "source: {enable: 1, gpu-id: 5}\n"
              "sourceA: {enable: 1, gpu-id: 5}\n"
              "sink: {enable: 1, gpu-id: 5}\n"),
          0)
          .ok(),
      "a name that only looks like a numbered section is no section of the graph");
  status = models::OneDevice(YAML::Load("source12: {enable: 1, gpu-id: 5}\n"), 0);
  Expect(
      absl::IsInvalidArgument(status) &&
          status.message().find("pipeline.source12.gpu-id is 5") != std::string_view::npos,
      "a numbered section of two digits is one: " + status.ToString());
  status = models::OneDevice(YAML::Load("sink0: {enable: 1, gpu-id: x}\n"), 0);
  Expect(
      absl::IsInvalidArgument(status) && status.message() == "pipeline.sink0.gpu-id names no device",
      "a device that is no number: " + status.ToString());
  // A section that names no device, by no key or by a null, is on device 0, as the application's parsers
  // read it: it fits a launch on device 0 and no other.
  Expect(
      models::OneDevice(YAML::Load("sink0: {enable: 1, gpu-id: ~}\nstreammux: {}\nhmstitcher: {enable: 1}\n"), 0).ok(),
      "sections that name no device are on device 0");
  status = models::OneDevice(YAML::Load("sink0: {enable: 1, gpu-id: ~}\n"), 1);
  Expect(
      absl::IsInvalidArgument(status) &&
          status.message().find("pipeline.sink0.gpu-id is 0 and runtime.amd.gpu_id is 1") != std::string_view::npos,
      "a null device is device 0: " + status.ToString());
  status = models::OneDevice(YAML::Load("streammux: {}\n"), 1);
  Expect(
      absl::IsInvalidArgument(status) &&
          status.message().find("pipeline.streammux.gpu-id is 0 and runtime.amd.gpu_id is 1") != std::string_view::npos,
      "a section without the key is on device 0: " + status.ToString());

  // A source, a sink or the stitcher that has no `enable` key is not in the graph, so it may name any
  // device: the application's parser of each leaves such a section off, in a configuration of zeros, which
  // the application's is before its parse. With the key on, the same section is in the graph and refused.
  for (const bool enabled : {false, true}) {
    const std::string flag = enabled ? "with its flag on" : "without a flag";
    const YAML::Node section = YAML::Load(enabled ? "{enable: 1, gpu-id: 5}" : "{gpu-id: 5}");
    NvDsSourceConfig source{};
    Expect(
        parse_source_yaml(&source, section, "/") && bool(source.enable) == enabled && source.gpu_id == 5,
        "the application's parser reads a source " + flag);
    YAML::Node file;
    file["sink0"] = section;
    NvDsSinkSubBinConfig sink{};
    Expect(
        parse_sink_yaml(&sink, "sink0", file, "/") && bool(sink.enable) == enabled,
        "the application's parser reads a sink " + flag);
    HmStitcherConfig stitcher{};
    Expect(
        parse_hmstitcher_yaml(&stitcher, section, "/") && bool(stitcher.enable) == enabled && stitcher.gpu_id == 5,
        "the application's parser reads the stitcher " + flag);
    for (const char* name : {"source0", "sink0", "hmstitcher"}) {
      YAML::Node graph;
      graph[name] = section;
      status = models::OneDevice(graph, 0);
      Expect(
          enabled ? absl::IsInvalidArgument(status) &&
                  status.message().find(std::string("pipeline.") + name + ".gpu-id is 5") != std::string_view::npos
                  : status.ok(),
          std::string(name) + " " + flag + " on another device: " + status.ToString());
    }
  }
  // Program's stages are sections of the graph where each is on (unit 25).
  for (const char* section : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"}) {
    const auto refused = [&](const YAML::Node& sections, int own, int device) {
      const absl::Status refusal = models::OneDevice(sections, device);
      return absl::IsInvalidArgument(refusal) &&
          refusal.message().find(
              "pipeline." + std::string(section) + ".gpu-id is " + std::to_string(own) + " and runtime.amd.gpu_id is " +
              std::to_string(device)) != std::string_view::npos;
    };
    YAML::Node stages = YAML::Load("streammux: {gpu-id: 1}\n");
    stages[section] = YAML::Load("{enable: 1, gpu-id: 3}");
    Expect(refused(stages, 3, 1), std::string(section) + " on another device is refused with both numbers");
    stages[section]["enable"] = 0;
    Expect(models::OneDevice(stages, 1).ok(), std::string(section) + " that is off is in no graph");
    stages[section] = YAML::Load("{enable: 1}");
    Expect(refused(stages, 0, 1), std::string(section) + " that names no device is on device 0");
    stages[section]["gpu-id"] = 1;
    Expect(models::OneDevice(stages, 1).ok(), std::string(section) + " on the launch's device");
  }

  // No model but the detector's.
  pipeline = YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1, reid-enable: 1}\n");
  status = models::NoOtherModel(pipeline, false);
  Expect(
      absl::IsUnimplemented(status) &&
          status.message() ==
              "The AMD application does not yet support preparing the models of tracker.reid-enable"
              " (hm::application::PrepareModels)",
      "a section that runs a model is refused by its name: " + status.ToString());
  Expect(models::NoOtherModel(pipeline, true).ok(), "a launch that replays recorded tracks runs no appearance model");
  pipeline["primary-gie"]["enable"] = 1;
  Expect(models::NoOtherModel(pipeline, true).ok(), "the detector's section is the one AMD prepares a model for");
  pipeline["primary-gie"].remove("enable");
  Expect(models::NoOtherModel(pipeline, true).ok(), "with a flag or without");
  for (const char* other : {"secondary-gie0", "primary-gie1", "primary-gie-two"}) {
    pipeline[other] = YAML::Load("{enable: 1}");
    status = models::NoOtherModel(pipeline, true);
    Expect(
        absl::IsUnimplemented(status) &&
            status.message().find("the models of " + std::string(other) + " ") != std::string_view::npos,
        "another inference section is refused by its name: " + status.ToString());
    Expect(pipeline.remove(other), "that section is taken out again");
  }
  Expect(models::NoOtherModel(YAML::Node(), false).ok(), "no pipeline runs no model");

  // The launch's detector: the section read as a request, where the section is on.
  const auto none = [&](const YAML::Node& sections) {
    const auto detector = models::DetectorOf(sections, games);
    return detector.ok() && !*detector;
  };
  Expect(
      none(YAML::Node()) && none(YAML::Load("[a]")) && none(YAML::Load("streammux: {gpu-id: 0}")),
      "no pipeline, a pipeline that is no map and one without the detector's section have no detector");
  pipeline = YAML::Load("primary-gie: {config-file: steps-detector.yaml, gpu-id: 2, plugin-type: 1}\n");
  Expect(none(pipeline), "a section without a flag is one the application builds no bin for: no detector");
  for (const char* off : {"0", "false", "no", "~"}) {
    pipeline["primary-gie"]["enable"] = YAML::Load(off);
    Expect(none(pipeline), std::string("a flag that is ") + off + ": no detector, and nothing of the section is read");
  }
  pipeline["primary-gie"] = "text";
  Expect(none(pipeline), "a section that is no map has no flag");
  pipeline["primary-gie"] = YAML::Load("{enable: 1, config-file: steps-detector.yaml, gpu-id: 2, plugin-type: 1}");
  auto detector = models::DetectorOf(pipeline, games);
  Expect(
      absl::IsUnimplemented(detector.status()) &&
          detector.status().message() ==
              "The AMD application does not yet support a detector on an inference server (plugin-type)"
              " (hm::application::PrepareModels)",
      "what the request's reading refuses is refused in model preparation's name: " + detector.status().ToString());
  pipeline["primary-gie"].remove("plugin-type");
  detector = models::DetectorOf(pipeline, games);
  Expect(
      absl::IsNotFound(detector.status()) &&
          detector.status().message() ==
              "The detector's inference file " + (games / "steps-detector.yaml").string() +
                  ": No such file or directory",
      "an inference file that is not there: " + detector.status().ToString());
  const fs::path inference = games / "steps-detector.yaml";
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  const std::string before = YAML::Dump(pipeline);
  detector = models::DetectorOf(pipeline, games);
  Expect(
      detector.ok() && *detector && (*detector)->inference_file == fs::canonical(inference) && (*detector)->device == 2,
      "a section that is on is the launch's detector: its file by its whole name, and its device");
  Expect(YAML::Dump(pipeline) == before, "reading the section writes nothing into it");
  for (const char* on : {"true", "yes", "2", "maybe"}) {
    pipeline["primary-gie"]["enable"] = YAML::Load(on);
    const auto read = models::DetectorOf(pipeline, games);
    Expect(read.ok() && *read, std::string("a flag that is ") + on + " is on");
  }

  // The detector's interval is its section's (DetectorInterval.h, unit 31b): where the section names one it
  // stands in the file's place and nothing is refused of it here; an interval that only the inference file
  // names, and is not 0, is refused by name, and before anything is compiled.
  if (detector.ok() && *detector) {
    amd::DetectorRequest every = **detector;
    const std::string file = fs::canonical(inference).string();
    const auto files_own = [&](int frames) {
      return "The AMD application does not yet support an interval that only the detector's inference file names "
             "(interval of " +
          file + " is " + std::to_string(frames) + ") (hm::application::PrepareModels)";
    };
    Expect(models::IntervalIsTheSections(every).ok(), "an inference file that names no interval names none of its own");
    std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: 0\n";
    Expect(models::IntervalIsTheSections(every).ok(), "nor does one whose interval is 0");
    std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval:\n";
    Expect(
        models::IntervalIsTheSections(every).ok(), "one whose interval holds nothing is read as one that names none");
    std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: 2\n";
    status = models::IntervalIsTheSections(every);
    Expect(
        absl::IsUnimplemented(status) && status.message() == files_own(2),
        "an interval that only the inference file names is refused by the file: " + status.ToString());
    // Nought alone is no interval: the least one, and one below nought, are refused as any other.
    for (const int frames : {1, -1}) {
      std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: " << frames << "\n";
      status = models::IntervalIsTheSections(every);
      Expect(
          absl::IsUnimplemented(status) && status.message() == files_own(frames),
          "a file's own interval of " + std::to_string(frames) + " is refused by the file: " + status.ToString());
    }
    every.interval = 0;
    Expect(models::IntervalIsTheSections(every).ok(), "the section's 0 stands in the file's place");
    every.interval = 3;
    Expect(
        models::IntervalIsTheSections(every).ok(),
        "the section's interval stands in the file's place, and is the launch's to name");
    const auto made_from = amd::ReadDetectorInference(every);
    Expect(
        made_from.ok() && (*made_from)["property"]["interval"].as<int>() == 3,
        "the detector is made from the file with the section's interval in the file's own place");
    every.interval.reset();
    std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: soon\n";
    status = models::IntervalIsTheSections(every);
    Expect(
        absl::IsInvalidArgument(status) &&
            status.message() == "The detector's inference file " + file + ": interval is not a whole number",
        "an interval that is no number: " + status.ToString());
    std::ofstream(inference) << "not: [a, map";
    Expect(
        !models::IntervalIsTheSections(every).ok(),
        "an inference file that does not read names no interval the step can take");
    std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  }

  // The detector made and kept.
  if (detector.ok() && *detector) {
    const amd::DetectorRequest request = **detector;
    size_t made = 0;
    status = models::CompileDetector(request, [&](const amd::DetectorRequest&) -> absl::StatusOr<GstElement*> {
      ++made;
      return absl::ResourceExhaustedError("no room for the model");
    });
    Expect(
        absl::IsResourceExhausted(status) && status.message() == "no room for the model" && made == 1 &&
            amd::TakeDetector(request) == nullptr,
        "a maker's failure is the step's own, and nothing is kept: " + status.ToString());
    status = models::CompileDetector(request, [](const amd::DetectorRequest&) -> absl::StatusOr<GstElement*> {
      return static_cast<GstElement*>(nullptr);
    });
    Expect(
        absl::IsInternal(status) &&
            status.message() == "The detector of " + request.inference_file.string() + " was made as no element" &&
            amd::TakeDetector(request) == nullptr,
        "a maker that makes no element: " + status.ToString());
    GstElement* const element = gst_bin_new("steps-detector");
    std::optional<amd::DetectorRequest> asked;
    status = models::CompileDetector(request, [&](const amd::DetectorRequest& of) -> absl::StatusOr<GstElement*> {
      asked = of;
      return element;
    });
    Expect(
        status.ok() && asked && *asked == request && !g_object_is_floating(element),
        "the maker is asked for the request's detector, and what it makes is kept: " + status.ToString());
    // A later step that fails leaves what is kept.
    status = models::CompileDetector(request, [](const amd::DetectorRequest&) -> absl::StatusOr<GstElement*> {
      return absl::CancelledError("stopped");
    });
    Expect(absl::IsCancelled(status), "a stop during the compile is the step's status: " + status.ToString());
    GstElement* const taken = amd::TakeDetector(request);
    Expect(taken == element, "the builder of the detector's bin takes the kept detector");
    Expect(amd::TakeDetector(request) == nullptr, "once");
    if (taken)
      gst_object_unref(taken);
  }
  fs::remove(inference);
  Expect(NoGraphFactory(), "no step before the last loads a plugin");
}

// What model preparation makes of a detector that is on, as far as no device is needed, and of Program's
// size (unit 25). `prepare` is the caller's counted call.
template <class Prepare>
void TheDetectorAndProgramsSize(
    const fs::path& games,
    YAML::Node document,
    YAML::Node pipeline,
    const hm::application::ModelPreparation& preparation,
    const Prepare& prepare) {
  namespace amd = hm::application::amd;
  const auto refused = [](const std::string& what) {
    return "The AMD application does not yet support " + what + " (hm::application::PrepareModels)";
  };
  YAML::Node detector = pipeline["primary-gie"];
  detector["enable"] = 1;
  detector["workspace-size"] = 4096;

  // What the request's reading refuses is refused in model preparation's name, before anything is made.
  for (const auto& [key, value, what] : std::vector<std::tuple<std::string, std::string, std::string>>{
           {"plugin-type", "1", "a detector on an inference server (plugin-type)"},
           {"input-tensor-meta", "1", "a detector that is handed its input as a tensor (input-tensor-meta)"},
           {"processing-width",
            "640",
            "a detector that reads at a size of its own (processing-width, processing-height)"},
           {"infer-raw-output-dir", "/tmp/raw", "writing a detector's raw output to files (infer-raw-output-dir)"}}) {
    detector[key] = value;
    const absl::Status status = prepare(pipeline, games, preparation);
    Expect(
        absl::IsUnimplemented(status) && status.message() == refused(what),
        "a detector's " + key + " is refused in model preparation's name: " + status.ToString());
    detector.remove(key);
  }
  detector["interval"] = "often";
  absl::Status status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsInvalidArgument(status) && status.message() == "pipeline.primary-gie.interval is not a whole number",
      "a detector's interval that is no number: " + status.ToString());
  detector.remove("interval");

  // An inference file that is there. The AMD launcher's own reading refuses it: it names no model.
  const fs::path inference = games / "detector.yaml";
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  const auto request = amd::DetectorRequestOfSection(detector, games);
  Expect(request.ok() && request->inference_file == fs::canonical(inference), "the detector's request is read");

  // MIOpen's kernel cache is looked at before anything is compiled: a launch whose MIOpen could not keep
  // its kernels is refused with the directory, and nothing is made, kept or written.
  const fs::path file = games / "not-a-directory";
  std::ofstream(file) << "x";
  setenv("MIOPEN_CUSTOM_CACHE_DIR", file.c_str(), 1);
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsFailedPrecondition(status) &&
          status.message() ==
              "MIOpen cannot keep its kernel cache in " + file.string() +
                  " (it is not a directory): a model would run without it and give wrong results. Name a directory "
                  "the launch can write in MIOPEN_CUSTOM_CACHE_DIR (hm::application::PrepareModels)",
      "a detector whose MIOpen cannot keep its kernels: " + status.ToString());
  Expect(
      request.ok() && amd::TakeDetector(*request) == nullptr && detector["config-file"].Scalar() == "detector.yaml" &&
          detector["workspace-size"].IsDefined(),
      "nothing is kept for it, and its section is as it was");
  // A detector whose section names an interval is prepared like any other (unit 31b): the preparation goes on
  // to MIOpen's cache, which this launch's MIOpen could not keep. An interval that only the inference file
  // names is refused before the cache is looked at, and before anything is compiled.
  detector["interval"] = 2;
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsFailedPrecondition(status) && status.message().find("MIOpen cannot keep its kernel cache in ") == 0,
      "the preparation takes the section's interval and goes on to MIOpen's cache: " + status.ToString());
  detector.remove("interval");
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: 3\n";
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsUnimplemented(status) &&
          status.message() ==
              "The AMD application does not yet support an interval that only the detector's inference file names "
              "(interval of " +
                  fs::canonical(inference).string() + " is 3) (hm::application::PrepareModels)",
      "an interval that only the inference file names is refused first: " + status.ToString());
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  // A detector that is off needs no MIOpen: the launch runs no model.
  detector["enable"] = 0;
  status = prepare(pipeline, games, preparation);
  Expect(status.ok(), "a launch without the detector is not asked for MIOpen's cache: " + status.ToString());
  detector["enable"] = 1;

  // With a cache MIOpen can keep, the detector is made by the launch's maker. Where the launch has a model
  // cache, as the baseline gives it one, the maker first requires the VA plugin (unit 25b): the cache is
  // asked with what the AMD launcher has loaded when it asks. In a registry without that plugin the
  // requirement ends the preparation in its own words, before the launcher's function is asked: nothing
  // is kept and nothing is written.
  const fs::path cache = games / "miopen-cache";
  setenv("MIOPEN_CUSTOM_CACHE_DIR", cache.c_str(), 1);
  YAML::Node model_cache = document["runtime"]["amd"]["model_cache"];
  Expect(
      model_cache.IsMap() && model_cache["enable"].as<bool>(),
      "the launch's document gives it a model cache, as the baseline does");
  WithoutPlugin("va", [&] { status = prepare(pipeline, games, preparation); });
  Expect(
      absl::IsNotFound(status) && status.message() == "GStreamer plugin va is missing from the registry",
      "a launch with a model cache requires the VA plugin before its detector is made: " + status.ToString());
  Expect(
      request.ok() && amd::TakeDetector(*request) == nullptr && detector["config-file"].Scalar() == "detector.yaml" &&
          detector["workspace-size"].IsDefined() && !fs::exists(cache),
      "nothing is kept for it, the section is as it was, and the check made no directory");
  // A launch without a model cache asks none and requires nothing: in the same registry without the VA
  // plugin the detector is made by the launcher's own function, which refuses this inference file in its
  // own words before a device is asked. Nothing is kept and nothing is written.
  model_cache["enable"] = false;
  WithoutPlugin("va", [&] { status = prepare(pipeline, games, preparation); });
  Expect(
      !status.ok() && !absl::IsFailedPrecondition(status) && !absl::IsUnimplemented(status) &&
          !absl::IsNotFound(status),
      "an inference file the launcher's reading refuses ends the preparation: " + status.ToString());
  Expect(
      request.ok() && amd::TakeDetector(*request) == nullptr && detector["config-file"].Scalar() == "detector.yaml" &&
          detector["workspace-size"].IsDefined() && !fs::exists(cache),
      "nothing is kept, the section is as it was, and the check made no directory");
  model_cache["enable"] = true;
  hm::application::ReleasePreparedModels();
  // A detector that was kept and that no builder took is let go with the prepared models.
  if (request.ok()) {
    amd::KeepDetector(*request, gst_element_factory_make("identity", nullptr));
    hm::application::ReleasePreparedModels();
    Expect(amd::TakeDetector(*request) == nullptr, "a detector no builder took is let go with the prepared models");
    // One that a builder housed in its bin stays kept through the release the application makes once its
    // pipeline has its models, and is let go by the release behind the pipeline's destruction (unit 25b).
    GstElement* kept = gst_element_factory_make("identity", nullptr);
    amd::KeepDetector(*request, kept);
    GstElement* shared = amd::ShareDetector(*request);
    GstElement* bin = gst_bin_new(nullptr);
    Expect(shared == kept && gst_bin_add(GST_BIN(bin), shared), "a builder houses the kept detector in its bin");
    gst_object_unref(shared);
    amd::DetectorHoused(shared);
    hm::application::ReleasePreparedModels();
    Expect(
        GST_OBJECT_REFCOUNT_VALUE(kept) == 2 && amd::ShareDetector(*request) == nullptr,
        "a detector in a bin stays kept through a release, and is no other builder's");
    gst_object_unref(bin);
    Expect(GST_OBJECT_REFCOUNT_VALUE(kept) == 1, "it outlives its bin");
    hm::application::ReleasePreparedModels();
    Expect(amd::TakeDetector(*request) == nullptr, "and is let go by the release that finds it in no bin");
  }
  unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
  detector["enable"] = 0;
  detector.remove("workspace-size");

  // Program's size: the launcher's box, `runtime.amd.output`, in place of the configurator's, with the
  // detector on or off. The configurator's own size for a canvas 4200 high, whose 16:9 is no whole number:
  // fitted inside the box in its own shape it would be 3838 by 2160 (unit 25d).
  pipeline["hmplaycropper"] = YAML::Load("{enable: 1, gpu-id: 0, output-width: \"7466\", output-height: \"4200\"}");
  status = prepare(pipeline, games, preparation);
  const YAML::Node cropper = pipeline["hmplaycropper"];
  Expect(
      status.ok() && cropper["output-width"].Scalar() == "3840" && cropper["output-height"].Scalar() == "2160",
      "the cropper's size is runtime.amd.output: " + status.ToString() + " " + cropper["output-width"].Scalar() + "x" +
          cropper["output-height"].Scalar());
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && cropper["output-width"].Scalar() == "3840" && cropper["output-height"].Scalar() == "2160",
      "a second preparation leaves the box as it is");
  Expect(
      !cropper["runtime-output-max-width"].IsDefined() && !cropper["runtime-output-max-height"].IsDefined(),
      "and neither makes a ceiling where the configurator wrote none");
  // A canvas the configurator did not know: a ceiling and no size. The box is written as the size, so that
  // the cropper never sizes itself, and the ceiling is the box too.
  pipeline["hmplaycropper"] =
      YAML::Load("{enable: 1, gpu-id: 0, runtime-output-max-width: \"7680\", runtime-output-max-height: \"4320\"}");
  status = prepare(pipeline, games, preparation);
  {
    const YAML::Node sized = pipeline["hmplaycropper"];
    Expect(
        status.ok() && sized["output-width"].IsDefined() && sized["output-width"].Scalar() == "3840" &&
            sized["output-height"].IsDefined() && sized["output-height"].Scalar() == "2160" &&
            sized["runtime-output-max-width"].Scalar() == "3840" &&
            sized["runtime-output-max-height"].Scalar() == "2160",
        "a ceiling and no size: the cropper is given the box as its size: " + status.ToString());
  }
  pipeline["hmplaycropper"] = YAML::Load("{enable: 1, gpu-id: 0, output-width: \"7466\", output-height: \"4200\"}");
  pipeline["hmplaycropper"].remove("output-height");
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsInvalidArgument(status) &&
          status.message() == "pipeline.hmplaycropper.output-height is not a positive number",
      "a size the configurator did not write whole is refused: " + status.ToString());
  // A cropper that is off renders no Program: its section is left as the configurator wrote it, whatever
  // it holds.
  pipeline["hmplaycropper"] = YAML::Load("{enable: 0, gpu-id: 0, output-width: \"7466\", output-height: \"4200\"}");
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && pipeline["hmplaycropper"]["output-width"].Scalar() == "7466" &&
          pipeline["hmplaycropper"]["output-height"].Scalar() == "4200",
      "a cropper that is off keeps the configurator's size: " + status.ToString());
  pipeline["hmplaycropper"] = YAML::Load("{enable: 0, gpu-id: 0, output-width: \"5792\"}");
  status = prepare(pipeline, games, preparation);
  Expect(status.ok(), "and a size that is not whole is no matter there: " + status.ToString());
  // A cropper's section that is written as a text holds no switch and no size: nothing is written.
  pipeline["hmplaycropper"] = "text";
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && pipeline["hmplaycropper"].IsScalar() && pipeline["hmplaycropper"].Scalar() == "text",
      "a cropper's section that is a text is left to the parser: " + status.ToString());
  // The size is written before the detector is read: a launch that is refused for its detector has it.
  pipeline["hmplaycropper"] = YAML::Load("{enable: 1, gpu-id: 0, output-width: \"7466\", output-height: \"4200\"}");
  detector["enable"] = 1;
  detector["plugin-type"] = 1;
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsUnimplemented(status) && pipeline["hmplaycropper"]["output-width"].Scalar() == "3840" &&
          pipeline["hmplaycropper"]["output-height"].Scalar() == "2160",
      "the size is written before the detector is read");
  detector.remove("plugin-type");
  detector["enable"] = 0;
  Expect(pipeline.remove("hmplaycropper"), "the cropper's section is taken out again");
  status = prepare(pipeline, games, preparation);
  Expect(status.ok(), "and the pipeline prepares as before: " + status.ToString());
}

// What model preparation makes of the stitcher's section (unit 25b, LauncherStitcher.h): where the stitcher
// is on and the launcher's answer was kept for the launch, its output buffers are the launcher's and its
// workspace is what a layer chooses by the launcher's key, written before the detector is read; under the
// baseline's key alone the workspace stays the configurator's. `prepare` is the caller's counted call.
template <class Prepare>
void TheStitchersSection(
    const fs::path& games,
    YAML::Node pipeline,
    const hm::application::ModelPreparation& preparation,
    const Prepare& prepare) {
  namespace amd = hm::application::amd;
  const YAML::Node before = YAML::Clone(pipeline["hmstitcher"]);
  // The section as the low memory profile leaves it on a card of at most 8 GiB.
  const auto low = [&] {
    pipeline["hmstitcher"] =
        YAML::Load("{enable: 1, gpu-id: 0, num-output-buffers: 1, private-properties: {compact-workspace: \"true\"}}");
  };
  const auto says = [&] {
    const YAML::Node stitcher = pipeline["hmstitcher"];
    const YAML::Node own = stitcher["private-properties"];
    const YAML::Node workspace =
        own.IsDefined() && own.IsMap() ? own["compact-workspace"] : YAML::Node(YAML::NodeType::Undefined);
    return stitcher["num-output-buffers"].Scalar() + " " + (workspace.IsDefined() ? workspace.Scalar() : "none");
  };
  // No launch was read: the section stays the configurator's.
  amd::KeepLauncherStitcher(absl::NotFoundError("no launch was read"));
  low();
  absl::Status status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "1 true", "with no launch read the stitcher's section stays: " + says());
  // The launcher's answer for the launch: two buffers, and the baseline's key, which no layer names.
  amd::KeepLauncherStitcher(amd::LauncherStitcher{2, true, false, false});
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "2 true", "the stitcher's output buffers are the launcher's: " + says());
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "2 true", "and a second preparation leaves them: " + says());
  // The section as the standard profile leaves it: under the baseline's key it stays, without a workspace.
  const auto standard = [&] { pipeline["hmstitcher"] = YAML::Load("{enable: 1, gpu-id: 0, num-output-buffers: 2}"); };
  standard();
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "2 none", "the standard profile's stitcher keeps no workspace: " + says());
  // A layer that names the launcher's key chooses the workspace: on where the profile has none, off where
  // the profile has it.
  amd::KeepLauncherStitcher(amd::LauncherStitcher{2, true, false, true});
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "2 true", "a key a layer switches on gives the workspace: " + says());
  low();
  amd::KeepLauncherStitcher(amd::LauncherStitcher{2, false, false, true});
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "2 false", "a key a layer switches off takes the profile's away: " + says());
  amd::KeepLauncherStitcher(amd::LauncherStitcher{2, true, false, false});
  // A stitcher that is off is in no graph: its section is left, whatever it holds.
  low();
  pipeline["hmstitcher"]["enable"] = 0;
  status = prepare(pipeline, games, preparation);
  Expect(status.ok() && says() == "1 true", "a stitcher that is off keeps the configurator's section: " + says());
  pipeline["hmstitcher"] = "text";
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && pipeline["hmstitcher"].IsScalar() && pipeline["hmstitcher"].Scalar() == "text",
      "a stitcher's section that is a text is left to the parser: " + status.ToString());
  // The section is written before the detector is read: a launch that is refused for its detector has it.
  low();
  YAML::Node detector = pipeline["primary-gie"];
  detector["enable"] = 1;
  detector["plugin-type"] = 1;
  status = prepare(pipeline, games, preparation);
  Expect(
      absl::IsUnimplemented(status) && says() == "2 true",
      "the stitcher's section is written before the detector is read: " + says());
  detector.remove("plugin-type");
  detector["enable"] = 0;
  // A layer that names the stitcher's own property: what the section says of the workspace stands.
  pipeline["hmstitcher"] =
      YAML::Load("{enable: 1, gpu-id: 0, num-output-buffers: 1, private-properties: {compact-workspace: \"false\"}}");
  amd::KeepLauncherStitcher(amd::LauncherStitcher{2, true, true, true});
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && says() == "2 false",
      "a workspace a layer names stands, against a key a layer names too: " + says());
  // A pipeline without a stitcher's section: nothing is looked into that is not there.
  pipeline.remove("hmstitcher");
  status = prepare(pipeline, games, preparation);
  Expect(
      status.ok() && !static_cast<const YAML::Node&>(pipeline)["hmstitcher"].IsDefined(),
      "a pipeline without a stitcher's section prepares, and gets none: " + status.ToString());
  amd::KeepLauncherStitcher(absl::NotFoundError("no launch was read"));
  pipeline["hmstitcher"] = before;
  status = prepare(pipeline, games, preparation);
  Expect(status.ok(), "and the pipeline prepares as before: " + status.ToString());
}

void ModelPreparation(const fs::path& games) {
  // Every call of model preparation in this function, counted: each says its first line.
  size_t calls = 0;
  const auto PrepareModels =
      [&calls](YAML::Node pipeline, const fs::path& directory, const hm::application::ModelPreparation& preparation) {
        ++calls;
        return hm::application::PrepareModels(pipeline, directory, preparation);
      };
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "models");
  application.stage_contexts[0].push_back(context);
  YAML::Node document = Written(context);
  // The pipeline of a launch that plays the stitched panorama alone: every section that runs a model off.
  document["pipeline"] = YAML::Load(
      "primary-gie: {enable: 0, config-file: detector.yaml}\n"
      "secondary-gie0: {enable: 0}\n"
      "secondary-preprocess0: {enable: 1}\n"
      "tracker: {enable: 0, reid-enable: 1}\n"
      "player-analytics: {pose: {enable: 0}, jersey: {enable: false}, action: {}, team: {enable: 0}}\n"
      "hmstitcher: {enable: 1}\n");
  YAML::Node pipeline = document["pipeline"];
  std::vector<std::string> announced;
  hm::application::ModelPreparation preparation;
  preparation.announce = [&](const char* message) { announced.push_back(message); };
  preparation.cancelled = [] { return false; };
  const fs::path directory = games;

  // A launch that is refused loads nothing: the graph's factories are not there before a launch is prepared.
  // One that runs a model AMD prepares none for, and one whose detector cannot be read.
  pipeline["secondary-gie0"]["enable"] = 1;
  absl::Status status = PrepareModels(pipeline, directory, preparation);
  Expect(
      absl::IsUnimplemented(status) && NoGraphFactory(), "a refused launch has loaded no plugin: " + status.ToString());
  pipeline["secondary-gie0"]["enable"] = 0;
  pipeline["primary-gie"]["enable"] = 1;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(
      absl::IsNotFound(status) && NoGraphFactory(),
      "nor has a launch whose detector's inference file is not there: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  announced.clear();
  calls = 0;

  // The application asks for its converter's factory right after this call, ahead of the sources
  // (create_pipeline in deepstream_app.cpp, video_converter_element_factory_available): the graph's
  // factories are there after the call and were not before it, each owned by this build's own file.
  Expect(NoGraphFactory(), "none of the graph's factories before the launch is prepared");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.ok(), "a launch that runs no model is prepared: " + status.ToString());
  for (const char* name : kGraphFactories) {
    const auto file = FactoryFile(name);
    const std::string expected = std::string(name) == "dsxvideoconvert"
        ? "/src/gst-plugins/gst-dsxvideoconvert/hip/libgstdsxvideoconvert.so"
        : "/src/gst-plugins/gst-videoprep/libgsthstreamvideoprep.so";
    Expect(
        file && file->size() > expected.size() &&
            file->compare(file->size() - expected.size(), expected.size(), expected) == 0,
        std::string(name) +
            " is there after the launch is prepared, from this build's file: " + (file ? *file : "no factory"));
  }
  Expect(hm::application::amd::models::LoadGraphPlugins().ok(), "asked again, the step loads nothing more");
  // A registry that has lost the converter's factory: the step fails in its own words, which name the
  // plugin's file, what is wrong with it and the function that asked. With the factory back it passes.
  if (GstPluginFeature* converter = gst_registry_lookup_feature(gst_registry_get(), "dsxvideoconvert")) {
    gst_registry_remove_feature(gst_registry_get(), converter);
    const absl::Status lost = hm::application::amd::models::LoadGraphPlugins();
    const std::string words(lost.message());
    const std::string begins = "The graph's plugins could not be loaded: /";
    const std::string ends =
        "/libgstdsxvideoconvert.so does not own the active dsxvideoconvert factory (hm::application::PrepareModels)";
    Expect(
        absl::IsFailedPrecondition(lost) && words.rfind(begins, 0) == 0 && words.size() > ends.size() &&
            words.compare(words.size() - ends.size(), ends.size(), ends) == 0,
        "without the converter's factory the step fails in its own words: " + lost.ToString());
    gst_registry_add_feature(gst_registry_get(), converter);
    gst_object_unref(converter);
    Expect(hm::application::amd::models::LoadGraphPlugins().ok(), "with the factory back the step passes again");
  } else {
    Expect(false, "the converter's factory is in the registry once a launch is prepared");
  }
  Expect(
      announced == std::vector<std::string>{"Preparing MIGraphX models and compiled programs"},
      "its first line begins the stage, once");

  const auto refused = [&](const std::string& section) {
    return "The AMD application does not yet support preparing the models of " + section +
        " (hm::application::PrepareModels)";
  };
  // Each section that runs a model AMD prepares none for, on by itself: the refusal names it.
  const auto with = [&](const std::string& key, const YAML::Node& value, const std::string& restored) {
    YAML::Node section = pipeline;
    std::vector<std::string> keys;
    for (size_t at = 0, dot; at <= key.size(); at = dot + 1) {
      dot = key.find('.', at);
      dot = dot == std::string::npos ? key.size() : dot;
      keys.push_back(key.substr(at, dot - at));
    }
    for (size_t index = 0; index + 1 < keys.size(); ++index)
      section.reset(section[keys[index]]);
    section[keys.back()] = value;
    const absl::Status result = PrepareModels(pipeline, directory, preparation);
    if (restored == "(remove)")
      section.remove(keys.back());
    else
      section[keys.back()] = YAML::Load(restored);
    return result;
  };
  for (const auto& [key, value, restored, section] :
       std::vector<std::tuple<std::string, std::string, std::string, std::string>>{
           {"secondary-gie0.enable", "1", "0", "secondary-gie0"},
           {"secondary-gie0.enable", "true", "0", "secondary-gie0"},
           // A flag that is no flag does not make a launch one that runs no model.
           {"secondary-gie0.enable", "maybe", "0", "secondary-gie0"},
           {"player-analytics.pose.enable", "1", "0", "player-analytics.pose"},
           {"player-analytics.jersey.enable", "true", "false", "player-analytics.jersey"},
           {"player-analytics.action.enable", "1", "(remove)", "player-analytics.action"},
           {"player-analytics.team.enable", "perhaps", "0", "player-analytics.team"},
           {"tracker.enable", "1", "0", "tracker.reid-enable"}}) {
    status = with(key, YAML::Load(value), restored);
    Expect(
        status.code() == absl::StatusCode::kUnimplemented && status.message() == refused(section),
        key + ": " + value + " is refused by its section's name: " + status.ToString());
  }
  // A feature's switch in each of its forms: 0, a boolean that says no and a null are off; anything else
  // is on, a switch that is no flag among it.
  for (const auto& [value, on] : std::vector<std::pair<std::string, bool>>{
           {"0", false},
           {"false", false},
           {"no", false},
           {"~", false},
           {"1", true},
           {"2", true},
           {"true", true},
           {"yes", true},
           {"'0 '", true},
           {"[0]", true},
           {"{enable: 0}", true}}) {
    status = with("player-analytics.pose.enable", YAML::Load(value), "0");
    Expect(
        on ? status.message() == refused("player-analytics.pose") : status.ok(),
        "a feature's switch that is " + value + ": " + status.ToString());
  }
  // An inference section's flag, for a section AMD prepares nothing for: a number that is not 0 or a
  // boolean that says yes enables it, and so does a flag that is neither.
  for (const auto& [value, enabled] : std::vector<std::pair<std::string, bool>>{
           {"0", false},
           {"false", false},
           {"no", false},
           {"2", true},
           {"yes", true},
           {"~", true},
           {"[0]", true},
           {"0.5", true}}) {
    status = with("secondary-gie0.enable", YAML::Load(value), "0");
    Expect(
        enabled ? status.message() == refused("secondary-gie0") : status.ok(),
        "an inference section's flag that is " + value + ": " + status.ToString());
  }
  // The detector's flag is read as the application's parser and the device's table read it: on where it
  // says so, and off where the section has none or a null. A detector that is on is prepared: its request
  // is read first, and the inference file this pipeline names is not there.
  const std::string missing =
      "The detector's inference file " + (directory / "detector.yaml").string() + ": No such file or directory";
  for (const auto& [value, on] : std::vector<std::pair<std::string, bool>>{
           {"0", false},
           {"false", false},
           {"no", false},
           {"~", false},
           {"1", true},
           {"2", true},
           {"true", true},
           {"yes", true},
           {"maybe", true},
           {"[0]", true},
           {"0.5", true}}) {
    status = with("primary-gie.enable", YAML::Load(value), "0");
    Expect(
        on ? absl::IsNotFound(status) && status.message() == missing : status.ok(),
        "the detector's flag that is " + value + ": " + status.ToString());
  }
  // A section that is no map has no flag and no switch, and a key that is no text names no section: none
  // runs a model, and none stops the preparation.
  for (const std::string section : {"primary-gie", "secondary-gie0", "player-analytics", "tracker"}) {
    const YAML::Node kept = YAML::Clone(pipeline[section]);
    pipeline[section] = "text";
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a section " + section + " that is no map: " + status.ToString());
    pipeline[section] = kept;
  }
  // A pipeline without the analytics, without the tracker or without one of the analytics' features has
  // none of their models.
  for (const std::string section : {"player-analytics", "tracker"}) {
    const YAML::Node kept = YAML::Clone(pipeline[section]);
    Expect(pipeline.remove(section), "the section " + section + " is taken out");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a pipeline without " + section + ": " + status.ToString());
    pipeline[section] = kept;
  }
  {
    const YAML::Node kept = YAML::Clone(pipeline["player-analytics"]["pose"]);
    Expect(pipeline["player-analytics"].remove("pose"), "a feature is taken out");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "the analytics without one of its features: " + status.ToString());
    pipeline["player-analytics"]["pose"] = kept;
  }
  {
    const YAML::Node kept = YAML::Clone(pipeline["player-analytics"]["pose"]);
    pipeline["player-analytics"]["pose"] = "on";
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a feature that is no map has no switch: " + status.ToString());
    pipeline["player-analytics"]["pose"] = kept;
    const YAML::Node key = YAML::Load("[primary-gie, more]");
    pipeline[key] = YAML::Load("{enable: 1}");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a key that is no text names no section: " + status.ToString());
    Expect(pipeline.remove(key), "the key is taken out again");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "and the pipeline is as it was: " + status.ToString());
  }
  // An inference section without a flag is enabled, as NVIDIA's preparation takes it; the detector's
  // section without one is not built, and nothing is prepared for it.
  pipeline["secondary-gie0"].remove("enable");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.message() == refused("secondary-gie0"), "an inference section without a flag: " + status.ToString());
  pipeline["secondary-gie0"]["enable"] = 0;
  pipeline["primary-gie"].remove("enable");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.ok(), "the detector's section without a flag: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  // The first section that runs a model AMD prepares none for is the one named, and it is named before
  // the detector is read.
  pipeline["secondary-gie0"]["enable"] = 1;
  pipeline["player-analytics"]["team"]["enable"] = 1;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(
      status.message() == refused("secondary-gie0"), "an inference section before the analytics: " + status.ToString());
  pipeline["secondary-gie0"]["enable"] = 0;
  pipeline["primary-gie"]["enable"] = 1;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(
      status.message() == refused("player-analytics.team"),
      "a model AMD does not prepare is refused before the detector is read: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  pipeline["player-analytics"]["team"]["enable"] = 0;
  // A section whose name only begins as the detector's is an inference section AMD prepares nothing for.
  pipeline["primary-gie2"] = YAML::Load("{enable: 1}");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.message() == refused("primary-gie2"), "a section named as the detector's begins: " + status.ToString());
  Expect(pipeline.remove("primary-gie2"), "that section is taken out again");
  // The tracker's appearance model is a model only where the tracker runs and the launch tracks for itself.
  pipeline["tracker"]["enable"] = 1;
  pipeline["tracker"]["reid-enable"] = 0;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.ok(), "a tracker without its appearance model runs none: " + status.ToString());
  pipeline["tracker"]["reid-enable"] = 1;
  preparation.recorded_tracks = true;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.ok(), "a launch that replays recorded tracks prepares no appearance model: " + status.ToString());
  preparation.recorded_tracks = false;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.message() == refused("tracker.reid-enable"), "and one that tracks does: " + status.ToString());
  pipeline["tracker"]["enable"] = 0;

  // A pipeline that is not the stage's document's is another launch's: nothing is decided from it.
  status = PrepareModels(YAML::Clone(pipeline), directory, preparation);
  Expect(
      status.code() == absl::StatusCode::kInternal &&
          status.message() == "Model preparation was handed a pipeline that is not its stage's resolved document's",
      "a copy of the pipeline: " + status.ToString());
  status = PrepareModels(YAML::Node(), directory, preparation);
  Expect(status.code() == absl::StatusCode::kInternal, "no pipeline: " + status.ToString());

  // A pipeline that is no map has no section at all.
  {
    const YAML::Node kept = YAML::Clone(pipeline);
    document["pipeline"] = "nothing";
    status = PrepareModels(document["pipeline"], directory, preparation);
    Expect(status.ok(), "a pipeline that is no map: " + status.ToString());
    document["pipeline"] = kept;
    pipeline.reset(document["pipeline"]);
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "and the pipeline put back: " + status.ToString());
  }
  // A document without a pipeline has none that a caller could hand over.
  {
    const YAML::Node kept = YAML::Clone(pipeline);
    Expect(document.remove("pipeline"), "the document's pipeline is taken out");
    status = PrepareModels(kept, directory, preparation);
    Expect(
        status.code() == absl::StatusCode::kInternal &&
            status.message() == "Model preparation was handed a pipeline that is not its stage's resolved document's",
        "a document without a pipeline: " + status.ToString());
    document["pipeline"] = kept;
    pipeline.reset(document["pipeline"]);
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "and the pipeline put back again: " + status.ToString());
  }

  TheDetectorAndProgramsSize(games, document, pipeline, preparation, PrepareModels);
  TheStitchersSection(games, pipeline, preparation, PrepareModels);

  // A recording the launch's own layer switched off (unit 31a, RecordingLaunch.h): model preparation takes
  // the directory out of the play tracker's section, and of such a launch alone.
  {
    const YAML::Node& sections = pipeline;
    const auto saved = [&] { return sections["ds-playtracker"]["private-properties"]["telemetry-db-dir"]; };
    pipeline["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = (games / "recordings").string();
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok() && saved().IsDefined(), "a launch that records keeps its directory: " + status.ToString());
    hm::application::amd::KeepRecordingSwitchedOff(true);
    status = PrepareModels(pipeline, directory, preparation);
    hm::application::amd::KeepRecordingSwitchedOff(false);
    Expect(
        status.ok() && !saved().IsDefined(),
        "one whose recording is switched off has the directory taken out: " + status.ToString());
    Expect(pipeline.remove("ds-playtracker"), "the play tracker's section is taken out again");
  }

  // `runtime.amd` has to resolve before anything is prepared: the device, the pools, the model cache's
  // policy and the tracker's tuning, with the errors of their resolver.
  YAML::Node amd = document["runtime"]["amd"];
  const YAML::Node device = YAML::Clone(amd["gpu_id"]);
  amd["gpu_id"] = "the first";
  status = PrepareModels(pipeline, directory, preparation);
  Expect(
      !status.ok() && status.code() != absl::StatusCode::kUnimplemented && status.code() != absl::StatusCode::kInternal,
      "a device that is no number stops model preparation: " + status.ToString());
  amd["gpu_id"] = device;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.ok(), "and the baseline's own resolves: " + status.ToString());
  document["runtime"].remove("amd");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(
      !status.ok() && status.code() != absl::StatusCode::kUnimplemented, "no runtime.amd at all: " + status.ToString());
  Expect(
      announced.size() == calls,
      "every call said its first line: " + std::to_string(announced.size()) + " of " + std::to_string(calls));

  // No application, no preparation: the first line is still said.
  announced.clear();
}
// One device (unit 24): a section the graph has names the device `runtime.amd.gpu_id` names, or the
// launch is refused with both numbers before anything is prepared.
void TheDevice(const fs::path& games) {
  using hm::application::PrepareModels;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "device");
  application.stage_contexts[0].push_back(context);
  YAML::Node document = Written(context);
  // The sections of a stitched playback, as the configurator writes them: every one on device 0.
  document["pipeline"] = YAML::Load(
      "source0: {enable: 1, gpu-id: 0}\n"
      "source1: {enable: 1, gpu-id: 0}\n"
      "source2: {enable: 0, gpu-id: 0}\n"
      "streammux: {gpu-id: 0}\n"
      "hmstitcher: {enable: 1, gpu-id: 0}\n"
      "sink0: {enable: 1, gpu-id: 0}\n"
      "sink1: {enable: 0, gpu-id: 0}\n"
      "primary-gie: {enable: 0, gpu-id: 0}\n"
      "ds-fieldmask: {enable: 1, gpu-id: 0}\n"
      "tracker: {enable: 1, gpu-id: 0}\n"
      "ds-playtracker: {enable: 1, gpu-id: 0}\n"
      "hmplaycropper: {enable: 1, gpu-id: 0}\n"
      "ds-example: {enable: 1, gpu-id: 0}\n"
      "tiled-display: {enable: 0, gpu-id: 0}\n");
  YAML::Node pipeline = document["pipeline"];
  hm::application::ModelPreparation preparation;
  preparation.announce = [](const char*) {};
  preparation.cancelled = [] { return false; };
  const auto prepared = [&] { return PrepareModels(pipeline, games, preparation); };
  const auto refused = [](const std::string& section, int own, int device) {
    return "pipeline." + section + ".gpu-id is " + std::to_string(own) + " and runtime.amd.gpu_id is " +
        std::to_string(device) + ": an AMD launch runs on one device (hm::application::PrepareModels)";
  };
  absl::Status status = prepared();
  Expect(status.ok(), "every section on the launch's device: " + status.ToString());

  // The stitcher's section on another device.
  pipeline["hmstitcher"]["gpu-id"] = 1;
  status = prepared();
  Expect(
      absl::IsInvalidArgument(status) && status.message() == refused("hmstitcher", 1, 0),
      "the stitcher on another device: " + status.ToString());
  // A stitcher that is off is in no graph.
  pipeline["hmstitcher"]["enable"] = 0;
  status = prepared();
  Expect(status.ok(), "a stitcher that is off names any device: " + status.ToString());
  pipeline["hmstitcher"]["enable"] = 1;
  pipeline["hmstitcher"]["gpu-id"] = 0;

  // Each other section the graph has, and the ones it has not.
  for (const char* section :
       {"source0", "source1", "streammux", "sink0", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"}) {
    pipeline[section]["gpu-id"] = 2;
    status = prepared();
    Expect(
        status.message() == refused(section, 2, 0), std::string(section) + " on another device: " + status.ToString());
    pipeline[section]["gpu-id"] = 0;
  }
  // Program's stages (unit 25), each in the graph only where it is on.
  for (const char* section : {"ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"}) {
    pipeline[section]["gpu-id"] = 2;
    pipeline[section]["enable"] = 0;
    status = prepared();
    Expect(status.ok(), std::string(section) + " that is off names any device: " + status.ToString());
    pipeline[section]["enable"] = 1;
    pipeline[section]["gpu-id"] = 0;
  }
  // The detector on another device is refused before it is read.
  pipeline["primary-gie"]["enable"] = 1;
  pipeline["primary-gie"]["gpu-id"] = 2;
  status = prepared();
  Expect(status.message() == refused("primary-gie", 2, 0), "the detector on another device: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  pipeline["primary-gie"]["gpu-id"] = 0;
  for (const char* section : {"source2", "sink1", "primary-gie", "ds-example", "tiled-display"}) {
    pipeline[section]["gpu-id"] = 2;
    status = prepared();
    Expect(status.ok(), std::string(section) + " is in no graph of this launch: " + status.ToString());
    pipeline[section]["gpu-id"] = 0;
  }
  // A name that only begins as a section's is no such section.
  pipeline["sinkhole"] = YAML::Load("{enable: 1, gpu-id: 3}");
  pipeline["source"] = YAML::Load("{enable: 1, gpu-id: 3}");
  pipeline["hmstitcher2"] = YAML::Load("{enable: 1, gpu-id: 3}");
  status = prepared();
  Expect(status.ok(), "a section of another name: " + status.ToString());
  pipeline.remove("sinkhole");
  pipeline.remove("source");
  pipeline.remove("hmstitcher2");

  // A section that names no device is on device 0, as its parser reads it; a device that is no number is
  // refused by the section's name.
  pipeline["hmstitcher"].remove("gpu-id");
  status = prepared();
  Expect(status.ok(), "a stitcher that names no device, on device 0: " + status.ToString());
  pipeline["sink0"]["gpu-id"] = "the first";
  status = prepared();
  Expect(
      absl::IsInvalidArgument(status) && status.message() == "pipeline.sink0.gpu-id names no device",
      "a device that is no number: " + status.ToString());
  pipeline["sink0"]["gpu-id"] = 0;

  // The launch's device is the other number: every section has to follow it.
  document["runtime"]["amd"]["gpu_id"] = 1;
  status = prepared();
  Expect(
      absl::IsInvalidArgument(status) &&
          (status.message() == refused("hmstitcher", 0, 1) || status.message() == refused("source0", 0, 1) ||
           status.message() == refused("source1", 0, 1) || status.message() == refused("streammux", 0, 1) ||
           status.message() == refused("sink0", 0, 1) || status.message() == refused("ds-fieldmask", 0, 1) ||
           status.message() == refused("tracker", 0, 1) || status.message() == refused("ds-playtracker", 0, 1) ||
           status.message() == refused("hmplaycropper", 0, 1)),
      "the launch on device 1 and its sections on 0: " + status.ToString());
  for (const char* section :
       {"source0",
        "source1",
        "streammux",
        "hmstitcher",
        "sink0",
        "ds-fieldmask",
        "tracker",
        "ds-playtracker",
        "hmplaycropper"})
    pipeline[section]["gpu-id"] = 1;
  status = prepared();
  Expect(status.ok(), "the launch and its sections on device 1: " + status.ToString());
  document["runtime"]["amd"]["gpu_id"] = 0;
}

// What `call` writes to the standard error.
std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* const file = std::tmpfile();
  const int saved = dup(STDERR_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  call();
  std::fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// What `call` writes to each of the two outputs: the standard output's text, then the standard error's. A
// record of the application's is a line of its standard output, so what a step says is read on both.
struct SaidOnEach {
  std::string out, error;
  bool Nothing() const {
    return out.empty() && error.empty();
  }
  std::string Both() const {
    return "on the standard output [" + out + "], on the standard error [" + error + "]";
  }
};
SaidOnEach SaidOnBoth(const std::function<void()>& call) {
  std::cout.flush();
  std::fflush(nullptr);
  FILE* const files[2] = {std::tmpfile(), std::tmpfile()};
  const int outputs[2] = {STDOUT_FILENO, STDERR_FILENO};
  int saved[2];
  for (int output = 0; output < 2; ++output) {
    saved[output] = dup(outputs[output]);
    dup2(fileno(files[output]), outputs[output]);
  }
  call();
  std::cout.flush();
  std::fflush(nullptr);
  SaidOnEach said;
  for (int output = 0; output < 2; ++output) {
    dup2(saved[output], outputs[output]);
    close(saved[output]);
    std::rewind(files[output]);
    std::string& text = output ? said.error : said.out;
    char buffer[4096];
    for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, files[output])) > 0;)
      text.append(buffer, count);
    std::fclose(files[output]);
  }
  return said;
}

// Runs `call` with GStreamer's VA plugin out of the registry and a stand-in of its name in its place: a
// plugin with no file, which counts as loaded. A reader's plan requires the VA plugin, as a making of
// sources does (Sources.cpp, PrepareToRead), and the plugin itself opens the device's render node where it
// registers its elements: loaded here, a test that makes no launch would open a device wherever one is in
// reach. The rows of this file that ask for no plan keep that plugin out (WithoutPlugin); the rows that
// ask for one run under this. Nothing of the plugin is loaded by taking it out or by putting it back.
void WithAStandInForTheVaPlugin(const std::function<void()>& call) {
  GstRegistry* const registry = gst_registry_get();
  GstPlugin* const real = gst_registry_find_plugin(registry, "va");
  GList* features = nullptr;
  if (real) {
    features = gst_registry_get_feature_list_by_plugin(registry, "va");
    gst_registry_remove_plugin(registry, real);
  }
  const bool registered = gst_plugin_register_static(
      GST_VERSION_MAJOR,
      GST_VERSION_MINOR,
      "va",
      "A stand-in for the VA plugin",
      [](GstPlugin*) -> gboolean { return TRUE; },
      "1.0",
      "LGPL",
      "hstream",
      "hstream",
      "https://github.com/cjolivier01/HockeyMONStream");
  GstPlugin* const stand_in = gst_registry_find_plugin(registry, "va");
  Expect(
      registered && stand_in && !gst_plugin_get_filename(stand_in),
      "the registry's VA plugin is a stand-in, which has no file to load");
  call();
  GstPlugin* const required = gst_registry_find_plugin(registry, "va");
  Expect(
      required && required == stand_in && !gst_plugin_get_filename(required),
      "the VA plugin a plan required was the stand-in to the end: the plugin's file was never loaded");
  if (required)
    gst_object_unref(required);
  if (stand_in) {
    gst_registry_remove_plugin(registry, stand_in);
    gst_object_unref(stand_in);
  }
  if (real) {
    gst_registry_add_plugin(registry, real);
    for (GList* feature = features; feature; feature = feature->next)
      gst_registry_add_feature(registry, GST_PLUGIN_FEATURE(feature->data));
    gst_plugin_feature_list_free(features);
    gst_object_unref(real);
  }
}

// How many descriptors of this process are open on a device's file: a DRM node (the VA plugin and the GPU's
// runtime open the render node) or the GPU runtime's own device.
int OpenDeviceFiles() {
  int open = 0;
  std::error_code ignored;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd", ignored)) {
    std::error_code gone;
    const std::string target = fs::read_symlink(entry.path(), gone).string();
    if (!gone && (target.rfind("/dev/dri/", 0) == 0 || target == "/dev/kfd"))
      ++open;
  }
  return open;
}

// The archives' sinks of a stage (unit 26). create_sink_bin makes an instance's archives from the context
// its bin belongs to, and reads that context's document before it asks the device anything: the rink
// map's settings and, where the map is on, the game's map (unit 31b), then the launch's own. Held here: that
// a bin of a stage's pipeline finds its context, and each thing the document refuses, in its words. Every
// case ends at such a refusal, so the device's render node is never looked for; what follows a document
// that reads is a launch's, on a device.
void TheArchivesOfAStage(const fs::path& games) {
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "archives");
  application.stage_contexts[0].push_back(context);
  YAML::Node document = Written(context);
  NvDsSinkSubBinConfig sink{};
  sink.enable = TRUE;
  sink.type = NV_DS_SINK_ENCODE_PROGRAM_4K_FILE;
  NvDsSinkBin* const place = &context->pipeline.instance_bins[0].sink_bin;
  const auto refused_of = [&](NvDsSinkSubBinConfig* config, const std::string& words, const std::string& why) {
    gboolean made = TRUE;
    const std::string said = Said([&] { made = create_sink_bin(1, config, place, 0); });
    Expect(!made, why + ": no bin");
    Expect(said == words, why + ": " + said);
    Expect(!place->bin, why + ": nothing is made");
  };
  const auto refused = [&](const std::string& words, const std::string& why) { refused_of(&sink, words, why); };
  // An instance that writes no archive: a render sink alone (unit 28).
  NvDsSinkSubBinConfig shown = sink;
  shown.type = static_cast<NvDsSinkType>(hm::sink_schema::kRender);
  const std::string not_made = "The sinks' bin could not be made: ";
  const YAML::Node shipped = YAML::Clone(document["output"]["rink-map"]);
  // Settings of the map that do not resolve: the resolver's words, once, with the map on and off. A bin
  // outside every stage is refused in other words (amd_playing_sides_test): these are the words of a context
  // that was found and read. For an instance that writes an archive the map's load resolves them; for one
  // that writes none, which loads no map, they are resolved alone, and the words are the same.
  const std::string unresolved =
      not_made + "Invalid output.rink-map size, position or pool-frames (2..32) (create_sink_bin)\n";
  document["output"]["rink-map"]["enable"] = true;
  document["output"]["rink-map"]["size"] = "huge";
  refused(unresolved, "a rink map that does not resolve");
  refused_of(&shown, unresolved, "a rink map that does not resolve, for a render sink alone");
  document["output"]["rink-map"]["enable"] = false;
  refused(unresolved, "a rink map that is off and does not resolve");
  refused_of(&shown, unresolved, "a rink map that is off and does not resolve, for a render sink alone");
  document["output"]["rink-map"] = YAML::Clone(shipped);
  // The map as shipped, off, and a launch whose own settings do not read: the words of their reader, which
  // is asked after the map's.
  const YAML::Node amd = YAML::Clone(document["runtime"]["amd"]);
  document["runtime"]["amd"]["output"]["keyframe_interval"] = "often";
  const auto unread = hm::application::amd::ReadArchiveLaunch(document);
  Expect(!unread.ok(), "a keyframe interval that is no number does not read");
  const std::string unread_words = not_made + std::string(unread.status().message()) + " (create_sink_bin)\n";
  refused(unread_words, "an archive of a launch whose settings do not read");
  // The rink map on an archive (unit 31b). The map is loaded when the sinks are made, before the launch's own
  // settings are read, and a map that cannot be loaded is one line and no refusal: the launch goes on without
  // it. With the settings that do not read still in place, each case ends at their reader's refusal, behind
  // the map's line. First a document that names no game for the map, by the play tracker's key or by the
  // stitcher's; then one that names the context's own game, which has no saved map, by the stitcher's key
  // alone, as the panorama's stage does (the stitched-only job, unit 31g), and by the play tracker's: the
  // line carries the load's reason.
  const YAML::Node pipeline = YAML::Clone(document["pipeline"]);
  const std::string record = "HSTREAM_OUTPUT_RINK_MAP status=unavailable message=";
  document["output"]["rink-map"]["enable"] = true;
  if (document["pipeline"]["ds-playtracker"]["private-properties"].IsMap())
    document["pipeline"]["ds-playtracker"]["private-properties"].remove("rink-camera-game-directory");
  document["pipeline"]["hmstitcher"].remove("config-file");
  refused(
      record + "The launch's settings name no game directory for its rink map\n" + unread_words,
      "the rink map on an archive of a stage whose document names no game");
  // An instance that writes no archive has nothing to draw the map on: for a render sink alone no map is
  // loaded and none is said unavailable, as the AMD launcher loads its archives' map only where it encodes.
  // The settings that do not read are refused as before, with no line of the map's before them.
  refused_of(
      &shown,
      unread_words,
      "the rink map named, for a render sink alone: no map is loaded and nothing is said of one");
  const auto of_a_game_without_a_map = [&](const std::string& why) {
    gboolean made = TRUE;
    const std::string said = Said([&] { made = create_sink_bin(1, &sink, place, 0); });
    Expect(!made && !place->bin, why + ": no bin, by the settings that do not read");
    const size_t line = said.find('\n');
    Expect(
        said.rfind(record, 0) == 0 && line != std::string::npos && line > record.size() &&
            said.find("name no game directory") == std::string::npos && said.substr(line + 1) == unread_words,
        why + " is said in one line with the load's reason, and the launch goes on: " + said);
  };
  document["pipeline"]["hmstitcher"]["config-file"] = (games / "archives").string();
  of_a_game_without_a_map("the rink map of a game that has none, named by the stitcher's key alone");
  document["pipeline"]["hmstitcher"].remove("config-file");
  document["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-game-directory"] =
      (games / "archives").string();
  of_a_game_without_a_map("the rink map of a game that has none, named by the play tracker's key");
  document["output"]["rink-map"] = YAML::Clone(shipped);
  document["pipeline"] = pipeline;
  document["runtime"]["amd"] = YAML::Clone(amd);
  const auto read = hm::application::amd::ReadArchiveLaunch(document);
  Expect(read.ok(), "the launch's settings as shipped read: " + read.status().ToString());
  // The players' half of the map (unit 31b). The install the sinks' side keeps for a bin is the application's
  // own, for the context whose pipeline holds the bin's record: asked for this stage's sinks it reaches
  // hm::InstallOutputRinkMap, which makes nothing of a map that is off, with no error. The same asked for a
  // record of no stage is a failed precondition (amd_archive_rink_map_test).
  const absl::Status installed = hm::application::amd::TheRinkMapInstall(place)(hm::rink_map::Configuration{});
  Expect(installed.ok(), "the install of a stage's sinks is the application's own: " + installed.ToString());
}

// What the configurator's mapping refuses of a scoreboard's settings (Configurator::apply_scoreboard_perspective,
// for every pipeline that has the cropper's section, whatever the launch does with a board): each with a
// status and one of nine sentences, none by an exception. The AMD start-up does not ask these
// (ScoreboardLaunch.h, unit 30d): where the board is drawn or read the launcher's resolvers refuse such a
// setting first, and where it is neither the launcher plays and the application ends so, in order, once
// the game is claimed.
void TheScoreboardsMapping(const fs::path& games) {
  struct Row {
    const char* name;
    const char* key;
    const char* value;
    std::string sentence;
    // The sentence is the whole message; otherwise its beginning, and the reader's words follow.
    bool whole;
  };
  const std::string corners = "rink.scoreboard.perspective_polygon";
  const Row rows[] = {
      {"width", "projected_width", "[1]", "rink.scoreboard.projected_width must be a scalar", true},
      {"height", "projected_height", "[1]", "rink.scoreboard.projected_height must be a scalar", true},
      {"scale", "scoreboard_scale", "-1", "Scoreboard scale must be finite and positive", true},
      {"position",
       "position",
       "lower-left",
       "Scoreboard position must be upper-left, upper-center or upper-right",
       true},
      {"flip-horizontal", "flip_horizontal", "sideways", "rink.scoreboard.flip_horizontal requires a boolean", true},
      {"flip-vertical", "flip_vertical", "[true]", "rink.scoreboard.flip_vertical requires a boolean", true},
      {"corners-scalar", "perspective_polygon", "7", corners + " must be null or four [x, y] points", true},
      {"corners-three",
       "perspective_polygon",
       "[[1, 2], [3, 4], [5, 6]]",
       corners + " must contain four [x, y] points",
       true},
      {"corners-fraction",
       "perspective_polygon",
       "[[100.5, 20], [300, 20], [300, 120], [100, 120]]",
       "Invalid " + corners + ": ",
       false},
  };
  // The mapping of a context whose pipeline has the cropper's section with its board hidden and no layout:
  // a launch that draws no board and reads none. `key` names one setting of the scoreboard to write.
  const auto mapped = [&](const std::string& name, const char* key, const char* value) -> std::optional<absl::Status> {
    const auto context = Context(games, "mapping-" + name);
    Written(context)["pipeline"]["hmplaycropper"]["enable"] = 1;
    Written(context)["pipeline"]["hmplaycropper"]["show-scoreboard"] = 0;
    if (key)
      Written(context)["rink"]["scoreboard"][key] = YAML::Load(value);
    try {
      return context->configurator().apply_supported_baseline_mappings();
    } catch (const std::exception& error) {
      Expect(false, "the mapping of " + name + " ends in a status, not in an exception: " + error.what());
      return std::nullopt;
    }
  };
  const auto plain = mapped("plain", nullptr, nullptr);
  Expect(
      plain && plain->ok(),
      "the mapping of a hidden board whose settings read: " + (plain ? plain->ToString() : std::string("none")));
  for (const Row& row : rows) {
    const auto status = mapped(row.name, row.key, row.value);
    if (!status)
      continue;
    const std::string said(status->message());
    const bool sentence =
        row.whole ? said == row.sentence : said.rfind(row.sentence, 0) == 0 && said.size() > row.sentence.size();
    Expect(
        absl::IsInvalidArgument(*status) && sentence,
        std::string("the mapping of rink.scoreboard.") + row.key + ": " + row.value + ": " + status->ToString());
  }
}
} // namespace

// The recording's reader that model preparation begins ahead (unit 24c, ReaderAhead.h).
//
// What of a reader the pipeline's document says before the application has parsed it (AskedOfDocument): the
// configurator's own form of two sources and a stitcher, held here against the application's own parse of
// the same sections (AskedOfConfiguration over parse_source_yaml and parse_hmstitcher_yaml), and each form
// that is not the configurator's, which says nothing. Where the launch's first source will begin
// (PlaceAsked), against the application's own function. And the step in its place among the steps
// (models::Prepare), with a stand-in for the detector's maker and one for what opens the cameras: begun
// behind every step that refuses and ahead of the compile, for a launch that has a detector and a line
// whose start was kept; ended by a preparation that fails behind it; and saying nothing. The chapters are
// two cameras' files with a header each; no camera is opened.
void TheReaderBegunAhead(const fs::path& games, const fs::path& root) {
  namespace amd = hm::application::amd;
  namespace ahead = hm::application::amd::ahead;
  namespace models = hm::application::amd::models;
  using hm::program::VaStereoLentReader;
  const fs::path left_first = root / "ahead left 1.mp4", left_second = root / "ahead left 2.mp4";
  const fs::path right = root / "ahead right.mp4";
  hm::gpu::test::WriteMain10Camera(left_first, 384, 192, 25, 3, 96);
  hm::gpu::test::WriteMain10Camera(left_second, 384, 192, 25, 5, 80);
  hm::gpu::test::WriteMain10Camera(right, 256, 128, 50, 16, 120);

  // The pipeline as the configurator writes it for a Program launch of two recorded cameras, as far as a
  // reader is made from it: each source with its first chapter and its list, and the stitcher with its
  // depth and the cameras' offsets.
  const auto sources = [&](const std::string& more = "") {
    return YAML::Load(
        "source0: {enable: 1, type: 3, gpu-id: 0, uri: 'file://" + left_first.string() + "', uri-list: ['file://" +
        left_first.string() + "', 'file://" + left_second.string() + "']}\n" +
        "source1: {enable: 1, type: 3, gpu-id: 0, uri: 'file://" + right.string() + "', uri-list: ['file://" +
        right.string() + "']}\n" +
        "streammux: {gpu-id: 0}\n"
        "hmstitcher: {enable: 1, gpu-id: 0, properties: {high-bit-depth: 1}, left-frame-offset-ns: 0, "
        "right-frame-offset-ns: 40000000}\n" +
        more);
  };
  const YAML::Node written = sources();
  const auto asked = ahead::AskedOfDocument(written);
  Expect(asked.has_value(), "the configurator's form of two sources and a stitcher says what a reader is made from");
  if (asked) {
    Expect(
        asked->chapters[0] == std::vector<fs::path>{left_first, left_second} &&
            asked->chapters[1] == std::vector<fs::path>{right},
        "each camera's chapters, in the list's order");
    Expect(asked->ten_bit, "the stitcher's depth");
    Expect(asked->offsets_ns == (std::array<uint64_t, 2>{0, 40000000}), "and the cameras' offsets");
  }
  // Against the application's own parse of the same sections: the four values are the ones a making of
  // sources reads from the parsed configuration.
  const auto parsed = [&](const YAML::Node& pipeline) -> absl::StatusOr<ahead::Asked> {
    NvDsSourceConfig configs[2]{};
    HmStitcherConfig stitcher{};
    const YAML::Node& sections = pipeline;
    if (!parse_source_yaml(&configs[0], sections["source0"], "/") ||
        !parse_source_yaml(&configs[1], sections["source1"], "/") ||
        !parse_hmstitcher_yaml(&stitcher, sections["hmstitcher"], "/"))
      return absl::InvalidArgumentError("the application's parser refuses a section");
    return ahead::AskedOfConfiguration(configs, stitcher);
  };
  const auto same = [&](const YAML::Node& pipeline, const std::string& what) {
    const auto of_document = ahead::AskedOfDocument(pipeline);
    const auto of_parse = parsed(pipeline);
    Expect(
        of_document && of_parse.ok() && *of_document == *of_parse,
        what + ": the document's reading is the parse's" + (of_parse.ok() ? "" : ": " + of_parse.status().ToString()));
  };
  same(written, "ten bits and an offset");
  // The depth, in each form the configurator and a layer write it, and each spelling of its name; the
  // offsets; and a stitcher with no properties at all.
  for (const char* depth : {"1", "0", "true", "false", "'TRUE'", "' 0 '"}) {
    YAML::Node pipeline = sources();
    pipeline["hmstitcher"]["properties"]["high-bit-depth"] = YAML::Load(depth);
    same(pipeline, std::string("a depth of ") + depth);
  }
  {
    YAML::Node pipeline = sources();
    pipeline["hmstitcher"]["properties"] = YAML::Load("{high_bit_depth: 0, other: text}");
    same(pipeline, "the depth under its other spelling, beside another property");
    const auto eight = ahead::AskedOfDocument(pipeline);
    Expect(eight && !eight->ten_bit, "eight bits where the property says so");
    pipeline["hmstitcher"].remove("properties");
    same(pipeline, "a stitcher without properties");
    const auto none = ahead::AskedOfDocument(pipeline);
    Expect(none && !none->ten_bit, "a stitcher that names no depth stitches at eight bits");
    pipeline["hmstitcher"]["properties"] = YAML::Load("{high-bit-depth: 0, high_bit_depth: 1}");
    same(pipeline, "the depth said twice: the later stands");
    pipeline["hmstitcher"]["left-frame-offset-ns"] = "123456789";
    pipeline["hmstitcher"].remove("right-frame-offset-ns");
    same(pipeline, "an offset as a text, and one the section does not have");
    const auto offsets = ahead::AskedOfDocument(pipeline);
    Expect(offsets && offsets->offsets_ns == (std::array<uint64_t, 2>{123456789, 0}), "the offsets as they stand");
  }
  // Every form that is not the configurator's says nothing: the first source then opens its cameras
  // itself, as it did.
  const auto nothing = [&](const std::string& what, const std::function<void(YAML::Node&)>& change) {
    YAML::Node pipeline = sources();
    change(pipeline);
    Expect(!ahead::AskedOfDocument(pipeline).has_value(), what + " says nothing");
  };
  Expect(!ahead::AskedOfDocument(YAML::Node()).has_value(), "no pipeline says nothing");
  Expect(!ahead::AskedOfDocument(YAML::Load("[1, 2]")).has_value(), "a pipeline that is no map says nothing");
  nothing("a third source that is on", [](YAML::Node& pipeline) { pipeline["source2"] = YAML::Load("{enable: 1}"); });
  nothing("a source of another name that is on", [](YAML::Node& pipeline) {
    pipeline["source-attr-all"] = YAML::Load("{enable: 1}");
  });
  nothing("a second source that is off", [](YAML::Node& pipeline) { pipeline["source1"]["enable"] = 0; });
  nothing("a source without its switch", [](YAML::Node& pipeline) { pipeline["source1"].remove("enable"); });
  nothing("a source's switch that is a truth value", [](YAML::Node& pipeline) { pipeline["source0"]["enable"] = true; });
  nothing("a source's switch that is a list", [](YAML::Node& pipeline) {
    pipeline["source0"]["enable"] = YAML::Load("[1]");
  });
  nothing("a source that is no map", [](YAML::Node& pipeline) { pipeline["source0"] = "text"; });
  nothing("a source section that is off and no map", [](YAML::Node& pipeline) { pipeline["source7"] = "text"; });
  nothing("a list in one text", [&](YAML::Node& pipeline) {
    pipeline["source0"]["uri-list"] = "file://" + left_first.string() + ";file://" + left_second.string();
  });
  nothing("a list under its other spelling", [&](YAML::Node& pipeline) {
    pipeline["source0"]["uri_list"] = pipeline["source0"]["uri-list"];
  });
  nothing("a source without a list", [](YAML::Node& pipeline) { pipeline["source1"].remove("uri-list"); });
  nothing("an empty list", [](YAML::Node& pipeline) { pipeline["source1"]["uri-list"] = YAML::Load("[]"); });
  nothing("an entry that is no file's", [](YAML::Node& pipeline) {
    pipeline["source1"]["uri-list"] = YAML::Load("['rtsp://camera/stream']");
  });
  nothing("an entry with a path the parser would complete", [](YAML::Node& pipeline) {
    pipeline["source1"]["uri-list"] = YAML::Load("['file://right.mp4']");
  });
  nothing("a plain path", [&](YAML::Node& pipeline) { pipeline["source1"]["uri-list"][0] = right.string(); });
  nothing("an entry a making would cut in two", [&](YAML::Node& pipeline) {
    pipeline["source1"]["uri-list"][0] = "file://" + right.string() + ";file://" + right.string();
  });
  nothing("an entry that is a list", [](YAML::Node& pipeline) {
    pipeline["source1"]["uri-list"] = YAML::Load("[['file:///a.mp4']]");
  });
  nothing("a pipeline without a stitcher", [](YAML::Node& pipeline) { pipeline.remove("hmstitcher"); });
  nothing("a stitcher that is off", [](YAML::Node& pipeline) { pipeline["hmstitcher"]["enable"] = 0; });
  nothing("a stitcher that is no map", [](YAML::Node& pipeline) { pipeline["hmstitcher"] = "text"; });
  nothing("properties that are no map", [](YAML::Node& pipeline) { pipeline["hmstitcher"]["properties"] = "text"; });
  nothing("a property that is a list", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["properties"]["other"] = YAML::Load("[1, 2]");
  });
  nothing("a property that is null", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["properties"]["other"] = YAML::Node();
  });
  nothing("a depth that is no switch", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["properties"]["high-bit-depth"] = "maybe";
  });
  nothing("an offset under its other spelling", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["left_frame_offset_ns"] = 0;
  });
  nothing("an offset below nought", [](YAML::Node& pipeline) { pipeline["hmstitcher"]["left-frame-offset-ns"] = -1; });
  nothing("an offset that is no whole number", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["right-frame-offset-ns"] = "1.5";
  });
  nothing("an offset that is a list", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["right-frame-offset-ns"] = YAML::Load("[1]");
  });
  nothing("an offset of twenty digits", [](YAML::Node& pipeline) {
    pipeline["hmstitcher"]["right-frame-offset-ns"] = "12345678901234567890";
  });
  // The sources in another order: the second is the parser's first.
  {
    YAML::Node other = YAML::Load("source1: {enable: 1}\n");
    for (const auto& entry : written)
      if (entry.first.Scalar() != "source1")
        other[entry.first.Scalar()] = entry.second;
    other["source1"] = written["source1"];
    Expect(!ahead::AskedOfDocument(other).has_value(), "the two sources in another order say nothing");
  }

  // The place: the application's own function, with the line's start or the document's, the document's
  // reference and whether the graph calibrates.
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "ahead");
  application.stage_contexts[0].push_back(context);
  YAML::Node document = Written(context);
  document["pipeline"] = sources("primary-gie: {enable: 0, gpu-id: 0, config-file: detector.yaml}\n");
  YAML::Node pipeline = document["pipeline"];
  const YAML::Node& resolved = document;
  const uint64_t line = 60 * GST_SECOND + 250 * GST_MSECOND;
  const auto place = [&](const std::optional<ahead::Plays>& plays) {
    return ahead::PlaceAsked(resolved, pipeline, plays);
  };
  using hm::pipeline_internal::stitch_frame_initial_position;
  Expect(!place(std::nullopt), "a line the start-up kept no start of has no place: no reader is begun for it");
  Expect(
      place(ahead::Plays{line}) == std::optional<uint64_t>(line) &&
          line == stitch_frame_initial_position(line, 0, false, false),
      "a line that plays begins at the start it names");
  document["playback"]["start_seconds"] = 12.5;
  Expect(
      place(ahead::Plays{}) == std::optional<uint64_t>(12 * GST_SECOND + 500 * GST_MSECOND),
      "a line that names no start begins at the document's playback.start_seconds");
  Expect(place(ahead::Plays{line}) == std::optional<uint64_t>(line), "the line's start stands before the document's");
  document["playback"]["start_seconds"] = 0;
  Expect(place(ahead::Plays{}) == std::optional<uint64_t>(0), "a start of nought is a place: the recording's beginning");
  for (const char* no_start : {"soon", "-1", ".inf", "1e30", "[1]"}) {
    document["playback"]["start_seconds"] = YAML::Load(no_start);
    Expect(!place(ahead::Plays{}), std::string("a playback.start_seconds of ") + no_start + " is no place");
    Expect(place(ahead::Plays{line}).has_value(), "and is not asked where the line names its start");
  }
  document["playback"]["start_seconds"] = 0;
  // A reference plays no part in a graph that does not calibrate.
  document["stitching"]["stitch_frame_time"] = "00:01:30";
  Expect(place(ahead::Plays{line}) == std::optional<uint64_t>(line), "a graph that plays begins at its start whatever the reference");
  // A graph that calibrates: the stitcher's private generation, which the application issues for it.
  YAML::Node settings = pipeline["hmstitcher"]["private-properties"];
  settings["calibration-run-generation"] = "3";
  Expect(
      place(ahead::Plays{line}) == std::optional<uint64_t>(90 * GST_SECOND) &&
          90 * GST_SECOND == stitch_frame_initial_position(line, 90 * GST_SECOND, true, false),
      "a calibrating graph begins at its reference");
  document["stitching"]["stitch_frame_time"] = "00:00:00";
  Expect(
      place(ahead::Plays{line}) == std::optional<uint64_t>(line) &&
          line == stitch_frame_initial_position(line, 0, true, false),
      "and at the launch's start where the reference is nought");
  document["stitching"].remove("stitch_frame_time");
  Expect(place(ahead::Plays{line}) == std::optional<uint64_t>(line), "as where the document names no reference");
  document["stitching"]["stitch_frame_time"] = "-00:00:01";
  Expect(!place(ahead::Plays{line}), "a reference counted from the recording's end is not foretold");
  settings["calibration-run-generation"] = "";
  Expect(
      place(ahead::Plays{line}) == std::optional<uint64_t>(line),
      "an empty generation is a graph that does not calibrate: it begins at its start");
  settings["calibration-run-generation"] = YAML::Load("[3]");
  Expect(!place(ahead::Plays{line}), "a generation that is a list is no place");
  settings.remove("calibration-run-generation");
  document["stitching"]["stitch_frame_time"] = "not a time";
  Expect(!place(ahead::Plays{line}), "a reference that is no time is no place");
  document["stitching"].remove("stitch_frame_time");
  // A pass of a mask's preparation, and a graph that only retains frames.
  settings["mask-preparation"] = 1;
  Expect(!place(ahead::Plays{line}), "a pass of a mask's preparation has no place foretold");
  settings["mask-preparation"] = 0;
  Expect(place(ahead::Plays{line}).has_value(), "a graph that is no pass has");
  settings["mask-preparation"] = "perhaps";
  Expect(!place(ahead::Plays{line}), "a pass's mark that does not read is no place");
  settings.remove("mask-preparation");
  settings["materialize-selected-frames-only"] = 1;
  Expect(!place(ahead::Plays{line}), "a graph that only retains a plan's frames has no place foretold");
  settings.remove("materialize-selected-frames-only");
  Expect(place(ahead::Plays{line}) == std::optional<uint64_t>(line), "and the document as it was has its place again");

  // The plan: the four values, the place, `runtime.amd` and each camera's first chapter, by the functions
  // a making of sources reads them with.
  ahead::KeepPlays(ahead::Plays{line});
  const auto plan = ahead::PlanReader(resolved, pipeline);
  Expect(plan.has_value(), "a launch that has its line's start and the configurator's pipeline has a plan");
  if (plan) {
    const auto& cameras = plan->settings.cameras;
    Expect(
        cameras[0].chapters == std::vector<fs::path>{left_first, left_second} &&
            cameras[1].chapters == std::vector<fs::path>{right},
        "the plan's chapters are the document's");
    Expect(
        cameras[0].fps_n == 25 && cameras[0].fps_d == 1 && cameras[1].fps_n == 50 && cameras[1].fps_d == 1,
        "each camera's rate is its first chapter's");
    Expect(
        cameras[0].display_width == 384 && cameras[0].display_height == 192 && cameras[1].display_width == 256 &&
            cameras[1].display_height == 128 && cameras[0].codec == hm::gpu::VaVideoCodec::kHevc,
        "each camera's size and codec are its first chapter's");
    Expect(plan->settings.decoded_format == GST_VIDEO_FORMAT_P010_10LE, "the decoders hand on ten bits");
    Expect(
        plan->settings.queued_pairs == 2 && plan->settings.reader_pool_frames == 8 &&
            plan->settings.operation_timeout == 30 * GST_SECOND && plan->settings.cancellation_poll == 10 * GST_MSECOND &&
            plan->settings.gpu_id == 0,
        "the device and the decoders' numbers are runtime.amd's");
    // 40 ms at the right camera's 50 frames a second: two frames.
    Expect(plan->frame_offsets == (std::array<double, 2>{0, 2}), "the offsets in frames, at each camera's own rate");
    Expect(plan->place == line, "and the place");
  }
  ahead::KeepPlays(std::nullopt);
  Expect(!ahead::PlanReader(resolved, pipeline), "with no start kept there is no plan");
  ahead::KeepPlays(ahead::Plays{line});
  {
    const fs::path away = left_first.string() + ".away";
    fs::rename(left_first, away);
    Expect(!ahead::PlanReader(resolved, pipeline), "with a camera's first chapter away there is no plan");
    fs::rename(away, left_first);
    pipeline["hmstitcher"]["properties"]["high-bit-depth"] = "maybe";
    Expect(!ahead::PlanReader(resolved, pipeline), "nor with a document that says nothing");
    pipeline["hmstitcher"]["properties"]["high-bit-depth"] = 1;
    WithoutPlugin("isomp4", [&] {
      Expect(!ahead::PlanReader(resolved, pipeline), "nor without a plugin a reader needs");
    });
    WithoutPlugin("va", [&] {
      Expect(!ahead::PlanReader(resolved, pipeline), "nor without the VA plugin, which a making of sources requires too");
    });
    Expect(ahead::PlanReader(resolved, pipeline).has_value(), "and with all of them there is one again");
  }

  // The sections as the configurator itself writes them. The rows above read a document this test wrote in
  // the configurator's form; here the configurator's own three functions write the two cameras into a
  // pipeline's document, as its whole configuration asks them for a game of two recorded cameras
  // (apply_frame_offsets_and_sizes, configure_audio, configure_source_bit_depth): each camera's offset from
  // its frames, the two lists, and the stitcher's depth from the chapters' headers. What they write is in
  // the form the step reads, says what the application's own parse says, and gives the launch's plan: were
  // the configurator to write a list, an offset or the depth otherwise, the step would begin no reader and
  // say nothing, and this row would fail. (That the whole configuration calls the three for a launch's
  // cameras is a launch's to show: the plan's section names it.)
  {
    const auto of_the_configurator = Context(games, "ahead-written");
    YAML::Node its_document = Written(of_the_configurator);
    // What the structural file gives the configurator of two cameras and a stitcher, before a game's
    // recordings are written into it.
    its_document["pipeline"] = YAML::Load(
        "source0: {enable: 1, type: 3, gpu-id: 0, source-id: 0}\n"
        "source1: {enable: 1, type: 3, gpu-id: 0, source-id: 1}\n"
        "hmstitcher: {enable: 1, gpu-id: 0}\n");
    YAML::Node its_pipeline = its_document["pipeline"];
    const absl::Status wrote = hm::ConfiguratorTestAccess::WriteTheCameras(
        &of_the_configurator->configurator(),
        {left_first.string(), left_second.string()},
        {right.string()},
        YAML::Load("{left: 0, right: 2}"),
        its_pipeline);
    Expect(wrote.ok(), "the configurator writes two recorded cameras into its pipeline's document: " + wrote.ToString());
    const auto reads = ahead::AskedOfDocument(its_pipeline);
    Expect(reads.has_value(), "what the configurator's own functions wrote says what a reader is made from");
    if (reads) {
      Expect(
          reads->chapters[0] == std::vector<fs::path>{left_first, left_second} &&
              reads->chapters[1] == std::vector<fs::path>{right},
          "each camera's chapters, as the configurator lists them");
      Expect(reads->ten_bit, "the depth the configurator decided for two ten-bit cameras");
      Expect(
          reads->offsets_ns == (std::array<uint64_t, 2>{0, 40000000}),
          "and the offsets it cut from the cameras' frames: two of the right camera's fifty a second");
    }
    same(its_pipeline, "the sections the configurator wrote");
    const auto its_plan = ahead::PlanReader(its_document, its_pipeline);
    Expect(
        its_plan && its_plan->place == line && its_plan->frame_offsets == (std::array<double, 2>{0, 2}) &&
            its_plan->settings.cameras[0].chapters == std::vector<fs::path>{left_first, left_second} &&
            its_plan->settings.cameras[1].chapters == std::vector<fs::path>{right} &&
            its_plan->settings.decoded_format == GST_VIDEO_FORMAT_P010_10LE,
        "a document the configurator wrote gives the launch's plan");
  }

  // The step among the steps, with stand-ins: a detector's maker that says what stood when it was asked,
  // and an opener whose work runs until it is let go or stopped.
  struct Opened {
    std::mutex mutex;
    std::vector<ahead::Plan> plans;
    std::atomic<int> began{0}, stopped{0};
    std::atomic<bool> release{false};
    size_t Plans() {
      std::lock_guard<std::mutex> lock(mutex);
      return plans.size();
    }
  } opened;
  struct Compiled {
    int asked = 0;
    bool reader_stood = false;
    size_t plans_before = 0;
    absl::Status answer = absl::OkStatus();
  } compiled;
  models::Makers makers;
  makers.reader = [&](const ahead::Plan& of) -> amd::Ahead<VaStereoLentReader>::Work {
    {
      std::lock_guard<std::mutex> lock(opened.mutex);
      opened.plans.push_back(of);
    }
    return [&opened, of](amd::AheadStop& stop) -> std::optional<VaStereoLentReader> {
      ++opened.began;
      while (!stop.Asked() && !opened.release.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (stop.Asked()) {
        ++opened.stopped;
        return std::nullopt;
      }
      VaStereoLentReader lent;
      lent.config.frame_offsets = of.frame_offsets;
      lent.placed = of.place;
      return lent;
    };
  };
  makers.detector = [&](size_t, std::optional<hm::gpu::MigraphxCacheConfig>, std::function<bool()>) {
    return [&](const amd::DetectorRequest&) -> absl::StatusOr<GstElement*> {
      ++compiled.asked;
      compiled.reader_stood = amd::ReaderAheadOfTheProcess().Standing();
      compiled.plans_before = opened.Plans();
      if (!compiled.answer.ok())
        return compiled.answer;
      return gst_element_factory_make("identity", nullptr);
    };
  };
  const fs::path inference = games / "detector.yaml";
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  const fs::path cache = games / "ahead-miopen-cache";
  setenv("MIOPEN_CUSTOM_CACHE_DIR", cache.c_str(), 1);
  hm::application::ModelPreparation preparation;
  preparation.announce = [](const char*) {};
  preparation.cancelled = [] { return false; };
  const auto prepare = [&] { return models::Prepare(pipeline, games, preparation, makers); };
  auto& slot = amd::LentReaderOfTheProcess();
  auto& making = amd::ReaderAheadOfTheProcess();
  const auto nothing_stands = [&] { return !making.Standing() && !slot.Holds(); };

  // A launch without a detector begins none: nothing of it takes the time a reader would run beside.
  absl::Status status = prepare();
  Expect(
      status.ok() && compiled.asked == 0 && opened.Plans() == 0 && nothing_stands(),
      "a launch without a detector begins no reader: " + status.ToString());
  // A detector, and a line whose start was kept: the reader is begun ahead of the compile, with the plan.
  pipeline["primary-gie"]["enable"] = 1;
  const SaidOnEach said = SaidOnBoth([&] { status = prepare(); });
  Expect(status.ok(), "a launch with a detector is prepared: " + status.ToString());
  Expect(
      compiled.asked == 1 && compiled.plans_before == 1 && compiled.reader_stood,
      "the reader was begun before the detector's maker was asked, and stood while it worked");
  Expect(
      opened.Plans() == 1 && opened.plans[0].place == line &&
          opened.plans[0].frame_offsets == (std::array<double, 2>{0, 2}),
      "what opens the cameras was asked once, with the launch's plan");
  Expect(making.Standing() && !slot.Holds(), "and the making stands behind the preparation, for the first source");
  // On both outputs: a record of the application's is a line of its standard output.
  Expect(said.Nothing(), "the step says nothing, on the standard error or on the standard output: " + said.Both());
  // The first making waits for it and takes what it made.
  opened.release = true;
  Expect(amd::AwaitReaderAhead(5 * GST_SECOND), "the making is waited for");
  {
    auto taken = slot.Take();
    Expect(
        taken && taken->placed == std::optional<GstClockTime>(line) &&
            taken->config.frame_offsets == (std::array<double, 2>{0, 2}),
        "what it made stands in the slot, at the launch's start");
  }
  opened.release = false;
  hm::application::ReleasePreparedModels();
  // What the step says with and without a reader begun is the same: nothing.
  ahead::KeepPlays(std::nullopt);
  const SaidOnEach without = SaidOnBoth([&] { status = prepare(); });
  Expect(
      status.ok() && opened.Plans() == 1 && compiled.asked == 2 && !compiled.reader_stood && nothing_stands(),
      "a launch whose line's start was not kept begins none: " + status.ToString());
  Expect(
      without.out == said.out && without.error == said.error,
      "and says on each output what a launch with a reader begun says: " + without.Both());
  hm::application::ReleasePreparedModels();
  ahead::KeepPlays(ahead::Plays{line});

  // A preparation that fails behind the step ends what it began: a compile that fails, one that is stopped.
  for (const absl::Status& failure :
       {absl::ResourceExhaustedError("no room for the model"), absl::CancelledError("stopped")}) {
    compiled.answer = failure;
    const int stopped = opened.stopped.load();
    const size_t plans = opened.Plans();
    status = prepare();
    Expect(status == failure, "a compile's failure is the preparation's: " + status.ToString());
    Expect(
        opened.Plans() == plans + 1 && compiled.reader_stood && opened.stopped.load() == stopped + 1 && nothing_stands(),
        "the reader it began was stopped and waited for, and nothing stands: " + failure.ToString());
  }
  compiled.answer = absl::OkStatus();
  // And the graph's plugins that cannot be loaded, behind a compile that was made.
  if (GstPluginFeature* converter = gst_registry_lookup_feature(gst_registry_get(), "dsxvideoconvert")) {
    gst_registry_remove_feature(gst_registry_get(), converter);
    const int stopped = opened.stopped.load();
    status = prepare();
    Expect(
        absl::IsFailedPrecondition(status) && opened.stopped.load() == stopped + 1 && nothing_stands(),
        "a preparation that fails at its last step ends the reader it began: " + status.ToString());
    gst_registry_add_feature(gst_registry_get(), converter);
    gst_object_unref(converter);
  } else {
    Expect(false, "the converter's factory is in the registry once a launch was prepared");
  }
  hm::application::ReleasePreparedModels();

  // Begun behind every step that refuses by the document: a launch that one of the steps 1 to 6 refuses opens
  // no camera. (One that is refused inside the compile's call, or behind it, has had its cameras' opening
  // begun, and what was begun is ended: the rows above.)
  const size_t before = opened.Plans();
  const int compiles = compiled.asked;
  pipeline["secondary-gie0"] = YAML::Load("{enable: 1}");
  status = prepare();
  Expect(
      absl::IsUnimplemented(status) && opened.Plans() == before && nothing_stands(),
      "a launch refused for a model AMD prepares none for begins no reader: " + status.ToString());
  pipeline.remove("secondary-gie0");
  pipeline["source1"]["gpu-id"] = 1;
  status = prepare();
  Expect(
      absl::IsInvalidArgument(status) && opened.Plans() == before && nothing_stands(),
      "nor one whose section names another device: " + status.ToString());
  pipeline["source1"]["gpu-id"] = 0;
  pipeline["primary-gie"]["plugin-type"] = 1;
  status = prepare();
  Expect(
      absl::IsUnimplemented(status) && opened.Plans() == before && nothing_stands(),
      "nor one whose detector is refused: " + status.ToString());
  pipeline["primary-gie"].remove("plugin-type");
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n  interval: 3\n";
  status = prepare();
  Expect(
      absl::IsUnimplemented(status) && opened.Plans() == before && nothing_stands(),
      "nor one whose interval only the inference file names: " + status.ToString());
  std::ofstream(inference) << "property:\n  gie-unique-id: 1\n";
  {
    const fs::path file = games / "ahead-not-a-directory";
    std::ofstream(file) << "x";
    setenv("MIOPEN_CUSTOM_CACHE_DIR", file.c_str(), 1);
    status = prepare();
    Expect(
        absl::IsFailedPrecondition(status) && opened.Plans() == before && nothing_stands(),
        "nor one whose MIOpen cannot keep its kernels: " + status.ToString());
    setenv("MIOPEN_CUSTOM_CACHE_DIR", cache.c_str(), 1);
  }
  Expect(compiled.asked == compiles, "and none of them reached the detector's maker");

  // A launch for which nothing is foretold begins none and is prepared as it was: a pass, a graph that
  // retains frames, a reference from the end, a pipeline that is not the configurator's.
  const auto begins_none = [&](const std::string& what) {
    const size_t plans = opened.Plans();
    status = prepare();
    Expect(
        status.ok() && opened.Plans() == plans && !compiled.reader_stood && nothing_stands(),
        what + " begins no reader and is prepared: " + status.ToString());
    hm::application::ReleasePreparedModels();
  };
  settings["mask-preparation"] = 1;
  begins_none("a pass of a mask's preparation");
  settings.remove("mask-preparation");
  settings["materialize-selected-frames-only"] = 1;
  begins_none("a graph that only retains frames");
  settings.remove("materialize-selected-frames-only");
  settings["calibration-run-generation"] = "4";
  document["stitching"]["stitch_frame_time"] = "-00:00:01";
  begins_none("a calibrating graph whose reference is counted from the end");
  document["stitching"]["stitch_frame_time"] = "00:01:30";
  {
    // A calibrating graph with a reference from the beginning is begun, at the reference.
    const size_t plans = opened.Plans();
    status = prepare();
    Expect(
        status.ok() && opened.Plans() == plans + 1 && opened.plans.back().place == 90 * GST_SECOND &&
            compiled.reader_stood,
        "a calibrating graph is begun at its reference: " + status.ToString());
    hm::application::ReleasePreparedModels();
    Expect(nothing_stands(), "and the release of what was prepared ends a making nobody took");
  }
  settings.remove("calibration-run-generation");
  document["stitching"].remove("stitch_frame_time");
  pipeline["source1"]["uri-list"][0] = right.string();
  begins_none("a pipeline whose list is not the configurator's");
  pipeline["source1"]["uri-list"][0] = "file://" + right.string();
  // An opener that gives no work, and none at all.
  {
    models::Makers none = makers;
    none.reader = [&](const ahead::Plan&) { return amd::Ahead<VaStereoLentReader>::Work(); };
    status = models::Prepare(pipeline, games, preparation, none);
    Expect(status.ok() && !compiled.reader_stood && nothing_stands(), "an opener that gives no work begins none");
    hm::application::ReleasePreparedModels();
    none.reader = nullptr;
    status = models::Prepare(pipeline, games, preparation, none);
    Expect(status.ok() && !compiled.reader_stood && nothing_stands(), "and preparation without an opener begins none");
    hm::application::ReleasePreparedModels();
  }
  // The launch's own makers are the device's (models::LaunchMakers): its opener opens the cameras on the
  // device's render node, and its detector compiles on the device. They are asked where a device is, by
  // amd_reader_ahead_graph_test, and not here: asked here, this test would begin a real reader on a card
  // wherever one is in reach.

  ahead::KeepPlays(std::nullopt);
  unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
  fs::remove(inference);
  application.stage_contexts[0].clear();
}

int main() {
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-resolved-document-" + std::to_string(getpid()));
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
  // The preparation loads plugins, so GStreamer starts as it does in a launch: before any side is asked.
  gst_init(nullptr, nullptr);
  TheDocument(games);
  TheContextOfAPart(games);
  TheSteps(games);
  ModelPreparation(games);
  WithAStandInForTheVaPlugin([&] { TheReaderBegunAhead(games, root); });
  TheDevice(games);
  TheArchivesOfAStage(games);
  TheScoreboardsMapping(games);
  // What keeps this test off a card: no row loads GStreamer's VA plugin or asks the GPU's runtime, and no
  // row begins a reader with the launch's own opener. Where a card is in reach, either would leave one of
  // these open.
  Expect(OpenDeviceFiles() == 0, "this process has no device's file open: " + std::to_string(OpenDeviceFiles()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
