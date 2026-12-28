// How an AMD side reads the launch's resolved document (ResolvedDocument.h), and what model preparation
// makes of one: with contexts as the application holds them, each an HmApp whose configurator has loaded
// the baseline and a game of this test's, handed to the preview side as the application hands them.
// No launch is made and no GPU is asked: a context is loaded and its document written into here.
// docs/gpu-backend-one-application-plan.md, unit 23.
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/deepstream_app.h"

// The application's parser of the stitcher's section, which no header declares.
gboolean parse_hmstitcher_yaml(HmStitcherConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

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

// The steps of the preparation, each by itself (ModelSteps.h), before anything has loaded a plugin.
void TheSteps() {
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

  // No model.
  pipeline = YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1, reid-enable: 1}\n");
  status = models::NoModel(pipeline, false);
  Expect(
      absl::IsUnimplemented(status) &&
          status.message() ==
              "The AMD application does not yet support preparing the models of tracker.reid-enable"
              " (hm::application::PrepareModels)",
      "a section that runs a model is refused by its name: " + status.ToString());
  Expect(models::NoModel(pipeline, true).ok(), "a launch that replays recorded tracks runs no appearance model");
  pipeline["primary-gie"]["enable"] = 1;
  status = models::NoModel(pipeline, true);
  Expect(
      absl::IsUnimplemented(status) && status.message().find("the models of primary-gie ") != std::string_view::npos,
      "the detector's section first: " + status.ToString());
  Expect(models::NoModel(YAML::Node(), false).ok(), "no pipeline runs no model");
  Expect(NoGraphFactory(), "neither step loads a plugin");
}

void ModelPreparation(const fs::path& games) {
  using hm::application::PrepareModels;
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
  pipeline["primary-gie"]["enable"] = 1;
  absl::Status status = PrepareModels(pipeline, directory, preparation);
  Expect(
      absl::IsUnimplemented(status) && NoGraphFactory(), "a refused launch has loaded no plugin: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  announced.clear();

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

  // The calls of the cases below that go through a switch's or a flag's forms.
  size_t switches = 0;
  const auto refused = [&](const std::string& section) {
    return "The AMD application does not yet support preparing the models of " + section +
        " (hm::application::PrepareModels)";
  };
  // Each section that runs a model, on by itself: the refusal names it.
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
           {"primary-gie.enable", "1", "0", "primary-gie"},
           {"primary-gie.enable", "true", "0", "primary-gie"},
           // A flag that is no flag does not make a launch one that runs no model.
           {"primary-gie.enable", "maybe", "0", "primary-gie"},
           {"secondary-gie0.enable", "1", "0", "secondary-gie0"},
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
    ++switches;
  }
  // An inference section's flag: a number that is not 0 or a boolean that says yes enables it, and so does
  // a flag that is neither.
  for (const auto& [value, enabled] : std::vector<std::pair<std::string, bool>>{
           {"0", false},
           {"false", false},
           {"no", false},
           {"2", true},
           {"yes", true},
           {"~", true},
           {"[0]", true},
           {"0.5", true}}) {
    status = with("primary-gie.enable", YAML::Load(value), "0");
    Expect(
        enabled ? status.message() == refused("primary-gie") : status.ok(),
        "an inference section's flag that is " + value + ": " + status.ToString());
    ++switches;
  }
  // A section that is no map has no flag and no switch, and a key that is no text names no section: none
  // runs a model, and none stops the preparation.
  for (const std::string section : {"primary-gie", "secondary-gie0", "player-analytics", "tracker"}) {
    const YAML::Node kept = YAML::Clone(pipeline[section]);
    pipeline[section] = "text";
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a section " + section + " that is no map: " + status.ToString());
    pipeline[section] = kept;
    ++switches;
  }
  // A pipeline without the analytics, without the tracker or without one of the analytics' features has
  // none of their models.
  for (const std::string section : {"player-analytics", "tracker"}) {
    const YAML::Node kept = YAML::Clone(pipeline[section]);
    Expect(pipeline.remove(section), "the section " + section + " is taken out");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "a pipeline without " + section + ": " + status.ToString());
    pipeline[section] = kept;
    ++switches;
  }
  {
    const YAML::Node kept = YAML::Clone(pipeline["player-analytics"]["pose"]);
    Expect(pipeline["player-analytics"].remove("pose"), "a feature is taken out");
    status = PrepareModels(pipeline, directory, preparation);
    Expect(status.ok(), "the analytics without one of its features: " + status.ToString());
    pipeline["player-analytics"]["pose"] = kept;
    ++switches;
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
    switches += 3;
  }
  // An inference section without a flag is enabled, as the application's readers take it.
  pipeline["primary-gie"].remove("enable");
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.message() == refused("primary-gie"), "a detector's section without a flag: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  // The first section that runs a model is the one named.
  pipeline["primary-gie"]["enable"] = 1;
  pipeline["player-analytics"]["team"]["enable"] = 1;
  status = PrepareModels(pipeline, directory, preparation);
  Expect(status.message() == refused("primary-gie"), "the detector before the analytics: " + status.ToString());
  pipeline["primary-gie"]["enable"] = 0;
  pipeline["player-analytics"]["team"]["enable"] = 0;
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
    switches += 2;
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
    switches += 2;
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
      announced.size() == 20 + switches,
      "every call said its first line: " + std::to_string(announced.size()) + " of " + std::to_string(20 + switches));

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
  for (const char* section : {"source0", "source1", "streammux", "sink0"}) {
    pipeline[section]["gpu-id"] = 2;
    status = prepared();
    Expect(
        status.message() == refused(section, 2, 0), std::string(section) + " on another device: " + status.ToString());
    pipeline[section]["gpu-id"] = 0;
  }
  for (const char* section : {"source2", "sink1", "primary-gie", "tiled-display"}) {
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
           status.message() == refused("sink0", 0, 1)),
      "the launch on device 1 and its sections on 0: " + status.ToString());
  for (const char* section : {"source0", "source1", "streammux", "hmstitcher", "sink0"})
    pipeline[section]["gpu-id"] = 1;
  status = prepared();
  Expect(status.ok(), "the launch and its sections on device 1: " + status.ToString());
  document["runtime"]["amd"]["gpu_id"] = 0;
}
} // namespace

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
  TheSteps();
  ModelPreparation(games);
  TheDevice(games);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
