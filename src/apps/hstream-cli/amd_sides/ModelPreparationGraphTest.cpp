// The detector's way through the one application's seams on a device (unit 25): model preparation compiles
// the launch's detector, keeps it and writes the document; the application's three builders, asked with the
// bins of a context as the application asks them, make Program's detection out of it; and frames pass.
// The contexts are the application's own (an HmApp whose configurator has loaded the baseline and a game of
// this test's, handed to the preview side as the application hands them); the model is the small one of
// ProgramBinsTestDevice.h; no launch is made.
//
// What it holds:
// - PrepareModels compiles the detector of the document's section, keeps it, writes the inference file's
//   own name into the section, takes `workspace-size` out and fits Program's size; the builder of the
//   detector's bin then takes the kept detector and says nothing;
// - the tracker's builder reads its tuning and the detector's component from the context its bin belongs
//   to: the section's component where it names one, the inference file's own where it names none;
// - frames pass the three bins the seams made, the tracker's count is the run's record's
//   `track-observations`, and nothing is checked of the detector's device;
// - a pipeline that is built again with nothing kept makes its detector in the builder, which says so;
// - ReleasePreparedModels lets a detector go that no builder took;
// - a launch whose MIOpen cannot keep its kernels is refused before anything is compiled, and one that is
//   told to stop while its detector is compiled keeps nothing;
// - the tracker's builder refuses a launch without the detector. Under a replay of detections it reads the
//   recording, so it is asked with one where no device is needed: create_tracking_bin through the application's
//   contexts in PlayingSidesTest.cpp, BuildReplayTrackerBin itself in ReplayTrackerTest.cpp;
// - the detection benchmark's two answers (unit 31c): what a benchmark of the section measures, no record
//   before a detector is prepared, the record with the model the kept detector says it runs, and the
//   benchmark's last record with the count of what left the detector.
// docs/gpu-backend-one-application-plan.md, units 25 and 31c.
#include <gst/gst.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestDevice.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;
using bins_test::Said;

int failures = 0;
int checked = 0;
std::atomic<int> complaints{0};

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What `call` prints on stdout while it runs.
std::string Printed(const std::function<void()>& call) {
  std::fflush(stdout);
  FILE* file = std::tmpfile();
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(file), STDOUT_FILENO);
  call();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// What an application gives its preview object, with stages of this test's (as amd_resolved_document_test
// makes one).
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

// A context whose configurator has loaded the baseline and the game `name` under HM_GAME_DIR.
std::shared_ptr<HmApp> Context(const std::string& name) {
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cout << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  return context;
}

std::atomic<int> ended{0};
void Watch(GstElement* element) {
  g_object_weak_ref(G_OBJECT(element), [](gpointer, GObject*) { ++ended; }, nullptr);
}

// The pipeline's sections of a launch that detects, for the test's inference file.
YAML::Node Pipeline(const std::string& detector) {
  return YAML::Load(
      "primary-gie: {enable: 1, gpu-id: 0, batch-size: 2, workspace-size: 4096, " + detector +
      "config-file: detector.yaml}\n"
      "ds-fieldmask: {enable: 1, gpu-id: 0}\n"
      "tracker: {enable: 1, gpu-id: 0}\n"
      "hmplaycropper: {enable: 1, gpu-id: 0, output-width: \"5792\", output-height: \"3258\"}\n");
}

// The detector's section as the application's parser leaves it in a context, from the document model
// preparation wrote.
void ParseDetector(const YAML::Node& section, std::string* file, NvDsGieConfig* config) {
  *config = NvDsGieConfig{};
  *file = section["config-file"].as<std::string>();
  config->enable = TRUE;
  config->config_file_path = const_cast<gchar*>(file->c_str());
  config->gpu_id = section["gpu-id"].as<guint>();
  config->is_gpu_id_set = TRUE;
  if (const YAML::Node interval = section["interval"]; interval.IsDefined()) {
    config->interval = interval.as<gint>();
    config->is_interval_set = TRUE;
  }
  if (const YAML::Node id = section["gie-unique-id"]; id.IsDefined()) {
    config->unique_id = id.as<guint>();
    config->is_unique_id_set = TRUE;
  }
}

// One stage of the application with one context: its preview object, its context, and the pipeline's
// document.
struct Stage {
  Application application;
  std::unique_ptr<hm::application::Preview> preview;
  std::shared_ptr<HmApp> context;
  YAML::Node pipeline;
  std::string detector_file;

  Stage(const std::string& game, const std::string& detector) {
    preview = application.MakePreview();
    context = Context(game);
    application.stage_contexts[0].push_back(context);
    YAML::Node document = context->configurator().config();
    document["pipeline"] = Pipeline(detector);
    pipeline.reset(document["pipeline"]);
  }
  absl::Status Prepare(const fs::path& directory, std::function<bool()> cancelled = [] { return false; }) {
    hm::application::ModelPreparation preparation;
    preparation.announce = [](const char*) {};
    preparation.cancelled = std::move(cancelled);
    return hm::application::PrepareModels(pipeline, directory, preparation);
  }
  // What the application's parse of the document leaves in the context.
  void Parse(const bins_test::Game& game) {
    ParseDetector(pipeline["primary-gie"], &detector_file, &context->config.primary_gie_config);
    context->config.tracker_config.enable = TRUE;
    NvDsDsFieldMaskConfig& mask = context->config.dsfieldmask_config;
    mask.enable = TRUE;
    g_strlcpy(mask.detection_mask_file, game.mask.c_str(), sizeof mask.detection_mask_file);
    mask.plugin_properties = {
        {"raise-bbox-center-by-height-ratio", "0"},
        {"lower-bbox-bottom-by-height-ratio", "0"},
    };
  }
  amd::DetectorRequest request() const {
    return *amd::DetectorRequestOfConfig(context->config.primary_gie_config);
  }
  // The request of the document's section, for a stage whose document model preparation did not write.
  amd::DetectorRequest section_request(const fs::path& directory) const {
    return *amd::DetectorRequestOfSection(pipeline["primary-gie"], directory);
  }
};

// The three builders asked as the application asks them, from downstream to upstream, with the bins of
// the stage's context; then `frames` frames through the three bins. `component` is the one the detector's
// objects are expected under and `said` what the detector's builder is expected to say.
void BuildAndPlay(
    const char* told,
    Stage& stage,
    const bins_test::Game& game,
    const bins_test::Panorama& panorama,
    unsigned frames,
    int component,
    const std::string& said) {
  const std::string say = std::string(told) + ": ";
  NvDsPipeline& pipeline = stage.context->pipeline;
  NvDsConfig& config = stage.context->config;
  gboolean tracker = FALSE, mask = FALSE, detector = FALSE;
  const std::string before = Said([&] {
    tracker = create_tracking_bin(&config.tracker_config, &pipeline.common_elements.tracker_bin);
    mask = create_dsfieldmask_bin(&config.dsfieldmask_config, &pipeline.dsfieldmask_bin);
  });
  const std::string spoken = Said([&] {
    detector = create_primary_gie_bin(&config.primary_gie_config, &pipeline.common_elements.primary_gie_bin);
  });
  Expect(tracker && mask && detector && before.empty(), say + "the three builders make their bins: " + before + spoken);
  // A builder that makes its detector says its one line; the launch's model cache then says its own, and
  // it is a hit: model preparation compiled the same program into the cache, so the builder's detector is
  // a parse, a hash and a load.
  const std::string hit = "MIGraphX cache hit: ";
  const std::string more = spoken.size() >= said.size() ? spoken.substr(said.size()) : std::string();
  Expect(
      spoken.rfind(said, 0) == 0 &&
          (said.empty() ? more.empty()
                        : more.rfind(hit, 0) == 0 && more.size() == hit.size() + 65 && more.back() == '\n' &&
                   more.find_first_not_of("0123456789abcdef", hit.size()) == more.size() - 1),
      say + "the detector's builder says: " + spoken);
  if (!tracker || !mask || !detector)
    return;
  GstElement* infer = pipeline.common_elements.primary_gie_bin.primary_gie;
  const auto model = hm::program::DescribePanoramaInfer(infer);
  Expect(
      model.ok() && model->component_id == component,
      say + "the detector's component: " +
          (model.ok() ? std::to_string(model->component_id) : model.status().ToString()));
  std::set<unsigned> seen;
  Expect(
      hm::application::CheckDetectorDevice(*stage.context, seen).ok() && seen.empty(),
      say + "nothing is checked of the detector's device");
  ended = 0;
  Watch(infer);
  Watch(pipeline.dsfieldmask_bin.elem_dsfieldmask);
  Watch(pipeline.common_elements.tracker_bin.tracker);
  amd::run::Begin({});
  guint64 tracked = 0;
  {
    bins_test::Graph graph(
        {pipeline.common_elements.primary_gie_bin.bin,
         pipeline.dsfieldmask_bin.bin,
         pipeline.common_elements.tracker_bin.bin});
    Expect(
        graph.open, say + "the bins link in the application's order and play: " + bins_test::BusError(graph.pipeline));
    for (unsigned number = 0; number < frames; ++number) {
      graph.ends.Forget();
      const GstFlowReturn flow = graph.ends.Push(panorama.Frame(game, number));
      Expect(flow == GST_FLOW_OK, say + "a frame passes: " + bins_test::BusError(graph.pipeline));
      if (flow != GST_FLOW_OK || graph.ends.received.size() != 1)
        break;
      NvDsFrameMeta* frame = bins_test::FrameOf(graph.ends.received.front());
      for (GList* node = frame->obj_meta_list; node; node = node->next) {
        const auto* object = static_cast<NvDsObjectMeta*>(node->data);
        Expect(object->unique_component_id == component, say + "a tracked object is the detector's");
      }
      tracked += frame->num_obj_meta;
    }
    Expect(tracked > 0, say + "the detector's one detection is tracked over the frames: " + std::to_string(tracked));
    Expect(
        amd::TrackObservations(pipeline.common_elements.tracker_bin) == tracked,
        say + "the bin has counted what its tracker passed on");
    Expect(bins_test::BusError(graph.pipeline).empty(), say + "no element posted an error");
  }
  Expect(ended == 3, say + "the three elements end with their pipeline: " + std::to_string(ended));
  // The run's last record: the pictures the sinks counted (none here) and the tracker's observations.
  amd::run::EndOut();
  const std::string record = Printed([] { amd::run::SayComplete(true); });
  Expect(
      record == "HSTREAM_AMD_COMPLETE frames=0 track-observations=" + std::to_string(tracked) + "\n",
      say + "the run's record says the tracker's count: " + record);
  pipeline.common_elements.primary_gie_bin = NvDsPrimaryGieBin{};
  pipeline.common_elements.tracker_bin = NvDsTrackerBin{};
  pipeline.dsfieldmask_bin = NvDsDsFieldMaskBin{};
}
} // namespace

int main(int argc, char** argv) {
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root = fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) /
      ("model-preparation-graph-" + std::to_string(getpid()));
  fs::remove_all(root);
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  fs::create_directories(root / "tmp");
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("TMPDIR", (root / "tmp").c_str(), TRUE);
  g_setenv("HM_GAME_DIR", games.c_str(), TRUE);
  // A managed reader makes no first-run preferences in the home.
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  g_unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  // MIOpen's kernel cache: a directory of this run's own that it can write.
  const fs::path kernels = root / "miopen";
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", kernels.c_str(), TRUE);
  // A registry of this program's own with nothing to scan: the three elements register themselves.
  const std::string registry = (root / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " config_infer_yolov8_hockey_fp16.yaml" << std::endl;
    return 2;
  }
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cout << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);

  // The files a launch's configuration directory holds: the inference file and its model.
  const fs::path directory = root / "configuration";
  fs::create_directories(directory);
  const fs::path inference = fs::canonical(bins_test::WriteDetectorFiles(directory, argv[1]));
  const auto game = bins_test::MakeGame(games / "seams");
  Expect(game.ok(), "the test's game is made: " + game.status().ToString());
  bins_test::Panorama panorama;
  const bool pictured = panorama.Create();
  Expect(pictured, "the panorama is made on the device");
  if (!game.ok() || !pictured) {
    std::cout << checked << " checks, " << failures << " failed" << std::endl;
    return 1;
  }
  const std::string builds = "The AMD application prepares the detector of " + inference.string() +
      " as its bin is built: none was kept for it\n";

  // A section that names an interval: a detector that passes frames by is refused before anything is
  // compiled, and nothing is kept or written for it.
  {
    Stage stage("seams", "interval: 1, gie-unique-id: 7, ");
    const absl::Status refused = stage.Prepare(directory);
    Expect(
        absl::IsUnimplemented(refused) &&
            refused.message() ==
                "The AMD application does not yet support a detector that passes frames by "
                "(pipeline.primary-gie.interval is 1) (hm::application::PrepareModels)",
        "a launch whose detector passes frames by is refused by its key: " + refused.ToString());
    Expect(
        amd::TakeDetector(stage.section_request(directory)) == nullptr &&
            stage.pipeline["primary-gie"]["config-file"].Scalar() == "detector.yaml" &&
            stage.pipeline["primary-gie"]["workspace-size"].IsDefined(),
        "nothing is kept for it and its section is as it was");
  }
  // Model preparation's way: the section names an interval of nought and a component of its own.
  {
    Stage stage("seams", "interval: 0, gie-unique-id: 7, ");
    const absl::Status prepared = stage.Prepare(directory);
    Expect(prepared.ok(), "model preparation compiles the launch's detector on the device: " + prepared.ToString());
    const YAML::Node section = stage.pipeline["primary-gie"];
    Expect(
        section["config-file"].Scalar() == inference.string() && !section["workspace-size"].IsDefined() &&
            section["interval"].as<int>() == 0 && section["gie-unique-id"].as<int>() == 7 &&
            section["batch-size"].as<int>() == 2 && section["enable"].as<int>() == 1,
        "the section names the inference file by its own name, has no workspace-size, and keeps its other keys");
    const YAML::Node cropper = stage.pipeline["hmplaycropper"];
    Expect(
        cropper["output-width"].Scalar() == "3840" && cropper["output-height"].Scalar() == "2160",
        "Program's size is fitted inside the launcher's");
    stage.Parse(*game);
    // The kept detector is the one the builder takes: taken and kept again here to be watched.
    GstElement* kept = amd::TakeDetector(stage.request());
    Expect(kept != nullptr, "the detector is kept for the request the application's parse gives");
    if (kept) {
      amd::KeepDetector(stage.request(), kept);
      gst_object_unref(kept);
      BuildAndPlay("prepared", stage, *game, panorama, 6, 7, "");
      Expect(amd::TakeDetector(stage.request()) == nullptr, "the slot is empty once the builder took the detector");
    }
    // The application builds the pipeline again without preparing again: the builder makes the detector.
    BuildAndPlay("built again", stage, *game, panorama, 4, 7, builds);
  }
  // A section that names no component: the detector's is its inference file's own, and the tracker's
  // builder finds the same.
  {
    Stage stage("seams", "");
    const absl::Status prepared = stage.Prepare(directory);
    Expect(prepared.ok(), "a section without a component is prepared: " + prepared.ToString());
    stage.Parse(*game);
    BuildAndPlay("the file's component", stage, *game, panorama, 4, 1, "");
  }
  // A detector no builder took is let go when the application releases what was prepared.
  {
    Stage stage("seams", "gie-unique-id: 3, ");
    Expect(stage.Prepare(directory).ok(), "a detector is prepared");
    stage.Parse(*game);
    GstElement* kept = amd::TakeDetector(stage.request());
    Expect(kept != nullptr, "and kept");
    if (kept) {
      ended = 0;
      Watch(kept);
      amd::KeepDetector(stage.request(), kept);
      gst_object_unref(kept);
      Expect(ended == 0, "a kept detector lives");
      hm::application::ReleasePreparedModels();
      Expect(ended == 1, "releasing what was prepared lets it go");
      hm::application::ReleasePreparedModels();
      Expect(amd::TakeDetector(stage.request()) == nullptr, "and a second release finds nothing");
    }
  }
  // MIOpen's cache: looked at before anything is compiled.
  {
    Stage stage("seams", "");
    const fs::path file = root / "not-a-directory";
    std::ofstream(file) << "x";
    g_setenv("MIOPEN_CUSTOM_CACHE_DIR", file.c_str(), TRUE);
    const absl::Status refused = stage.Prepare(directory);
    g_setenv("MIOPEN_CUSTOM_CACHE_DIR", kernels.c_str(), TRUE);
    Expect(
        absl::IsFailedPrecondition(refused) &&
            refused.message().find(
                "MIOpen cannot keep its kernel cache in " + file.string() + " (it is not a directory)") == 0,
        "a launch whose MIOpen cannot keep its kernels is refused: " + refused.ToString());
    Expect(
        amd::TakeDetector(stage.section_request(directory)) == nullptr &&
            stage.pipeline["primary-gie"]["config-file"].Scalar() == "detector.yaml" &&
            stage.pipeline["primary-gie"]["workspace-size"].IsDefined(),
        "nothing is kept for it and its section is as it was");
  }
  // A stop while the detector is compiled.
  {
    Stage stage("seams", "");
    const absl::Status stopped = stage.Prepare(directory, [] { return true; });
    Expect(absl::IsCancelled(stopped), "a launch told to stop while its detector is prepared: " + stopped.ToString());
    Expect(
        amd::TakeDetector(stage.section_request(directory)) == nullptr &&
            stage.pipeline["primary-gie"]["config-file"].Scalar() == "detector.yaml",
        "keeps nothing and writes nothing");
  }
  // What the tracker's builder refuses of a launch: one without the detector. A launch that replays a recording's
  // detections is not refused for replaying; it is refused where the recording's detector interval reaches the
  // tracker's lost-frame budget (ReplayTracker.h). It is asked with a recording in the tests the head comment names.
  {
    Stage stage("seams", "");
    stage.context->config.primary_gie_config.enable = FALSE;
    stage.context->config.tracker_config.enable = TRUE;
    NvDsTrackerBin& bin = stage.context->pipeline.common_elements.tracker_bin;
    gboolean made = TRUE;
    const std::string said = Said([&] { made = create_tracking_bin(&stage.context->config.tracker_config, &bin); });
    Expect(
        !made && !bin.bin &&
            said == "The AMD application does not yet support tracking without the detector (create_tracking_bin)\n",
        "a launch without the detector has no tracker's bin: " + said);
  }
  // The detection benchmark's two answers on the device (unit 31c), asked around model preparation as the
  // application asks them, and the count of what leaves the detector. Last of all: from its record on, the
  // launch is a detection benchmark's for the rest of the process.
  {
    Stage stage("seams", "interval: 0, gie-unique-id: 7, ");
    const auto selected = hm::application::SelectedBenchmarkDetector(stage.pipeline["primary-gie"], directory);
    Expect(
        selected.ok() && *selected == "config=detector.yaml precision=fp32 tiled=0",
        "what a benchmark of the section measures: " + (selected.ok() ? *selected : selected.status().ToString()));
    const std::string words = selected.ok() ? *selected : std::string();
    // Before the detector is prepared there is none to say a record of: nothing is said.
    absl::Status reported;
    std::string record = Printed(
        [&] { reported = hm::application::ReportDetectionBenchmark(stage.pipeline["primary-gie"], directory, words); });
    Expect(
        absl::IsFailedPrecondition(reported) && record.empty() &&
            reported.message() == "The detection benchmark's record: no detector is kept for " + inference.string(),
        "no record before a detector is prepared: " + reported.ToString() + " " + record);
    Expect(stage.Prepare(directory).ok(), "the benchmark's detector is prepared");
    // The record names the model the kept detector says it runs: the inference file's own.
    const std::string onnx = YAML::LoadFile(inference.string())["property"]["onnx-file"].as<std::string>();
    record = Printed(
        [&] { reported = hm::application::ReportDetectionBenchmark(stage.pipeline["primary-gie"], directory, words); });
    Expect(
        reported.ok() &&
            record ==
                "HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=detector.yaml precision=fp32 "
                "tiled=0 sink=discard model=" +
                    onnx + "\n",
        "the benchmark's record on the device: " + reported.ToString() + " " + record);
    stage.Parse(*game);
    // The detector's bin of a benchmark's launch counts what leaves its detector: frames through the bin
    // alone, and the benchmark's last record after the run's.
    NvDsPipeline& pipeline = stage.context->pipeline;
    gboolean detector = FALSE;
    const std::string spoken = Said([&] {
      detector =
          create_primary_gie_bin(&stage.context->config.primary_gie_config, &pipeline.common_elements.primary_gie_bin);
    });
    Expect(detector && spoken.empty(), "the benchmark's detector bin takes the kept detector: " + spoken);
    if (detector) {
      amd::run::Begin({});
      guint64 detected = 0;
      {
        bins_test::Graph graph({pipeline.common_elements.primary_gie_bin.bin});
        Expect(graph.open, "the detector's bin plays alone: " + bins_test::BusError(graph.pipeline));
        for (unsigned number = 0; number < 5; ++number) {
          graph.ends.Forget();
          const GstFlowReturn flow = graph.ends.Push(panorama.Frame(*game, number));
          Expect(flow == GST_FLOW_OK, "a frame passes the detector: " + bins_test::BusError(graph.pipeline));
          if (flow != GST_FLOW_OK || graph.ends.received.size() != 1)
            break;
          NvDsFrameMeta* frame = bins_test::FrameOf(graph.ends.received.front());
          for (GList* node = frame->obj_meta_list; node; node = node->next)
            detected += static_cast<NvDsObjectMeta*>(node->data)->unique_component_id == 7;
        }
        Expect(detected > 0, "the detector detects on the frames: " + std::to_string(detected));
      }
      amd::run::EndOut();
      const std::string last = Printed([] { amd::run::SayComplete(true); });
      Expect(
          last ==
              "HSTREAM_AMD_COMPLETE frames=0 track-observations=0\n"
              "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=0 detections=" +
                  std::to_string(detected) + "\n",
          "the benchmark's last record says what left the detector: " + last);
      pipeline.common_elements.primary_gie_bin = NvDsPrimaryGieBin{};
    }
  }
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  hm::application::ReleasePreparedModels();
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
