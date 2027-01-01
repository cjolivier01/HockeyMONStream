// The detector's way through the one application's seams on a device (unit 25): model preparation compiles
// the launch's detector, keeps it and writes the document; the application's three builders, asked with the
// bins of a context as the application asks them, make Program's detection out of it; and frames pass.
// The contexts are the application's own (an HmApp whose configurator has loaded the baseline and a game of
// this test's, handed to the preview side as the application hands them); the model is the small one of
// ProgramBinsTestDevice.h; no launch is made.
//
// What it holds:
// - PrepareModels compiles the detector of the document's section, keeps it, writes the inference file's
//   own name into the section, takes `workspace-size` out and writes Program's size; the builder of the
//   detector's bin then takes the kept detector and says nothing;
// - the tracker's builder reads its tuning and the detector's component from the context its bin belongs
//   to: the section's component where it names one, the inference file's own where it names none;
// - frames pass the three bins the seams made, the tracker's count is the run's record's
//   `track-observations`, and nothing is checked of the detector's device;
// - a section that names an interval is prepared as any other's, and its frames pass: the detector reads
//   one and passes that many by (unit 31b);
// - a pipeline that is built again is given the kept detector, the same element, and nothing is made or
//   said for it (unit 25b); one that is built with nothing kept makes its detector in the builder, which
//   says so;
// - ReleasePreparedModels lets a detector go that no builder took, keeps one that stands in a bin, and
//   lets that go once its pipeline is gone;
// - the kept detector's lives: frames through its bin; the pipeline told to stop while frames are under
//   way, and destroyed; a second pipeline around the same element; the same frames again, with what a
//   fresh element detects on them to the bit, round after round; the model cache asked once in all of it;
//   and the card's memory read before, between and after;
// - a launch whose MIOpen cannot keep its kernels is refused before anything is compiled, and one that is
//   told to stop while its detector is compiled keeps nothing;
// - the tracker's builder refuses a launch without the detector. Under a replay of detections it reads the
//   recording, so it is asked with one where no device is needed: create_tracking_bin through the application's
//   contexts in PlayingSidesTest.cpp, BuildReplayTrackerBin itself in ReplayTrackerTest.cpp;
// - the detection benchmark's two answers (unit 31c): what a benchmark of the section measures, no record
//   before a detector is prepared, the record with the model the kept detector says it runs, and the
//   benchmark's last record with the count of what left the detector.
// docs/gpu-backend-one-application-plan.md, units 25, 25b and 31c.
#include <gst/gst.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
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
      "hmplaycropper: {enable: 1, gpu-id: 0, output-width: \"7466\", output-height: \"4200\"}\n");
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
// objects are expected under and `said` what the detector's builder is expected to say. `kept` says that
// the detector is the kept one, which outlives its pipeline: the mask and the tracker end with it, and
// the detector does not. `once_built` is called when the bins stand and before a frame flows, where the
// application releases what was prepared. Returns the detector's element, for its address alone.
GstElement* BuildAndPlay(
    const char* told,
    Stage& stage,
    const bins_test::Game& game,
    const bins_test::Panorama& panorama,
    unsigned frames,
    int component,
    const std::string& said,
    bool kept = false,
    const std::function<void()>& once_built = {}) {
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
    return nullptr;
  GstElement* infer = pipeline.common_elements.primary_gie_bin.primary_gie;
  if (once_built)
    once_built();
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
  // The kept detector is watched by the caller: it does not end here.
  if (!kept)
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
  Expect(
      ended == (kept ? 2 : 3),
      say +
          (kept ? "the mask and the tracker end with their pipeline, and the kept detector does not: "
                : "the three elements end with their pipeline: ") +
          std::to_string(ended));
  // The run's last record: the pictures the sinks counted (none here) and the tracker's observations.
  amd::run::EndOut();
  const std::string record = Printed([] { amd::run::SayComplete(true); });
  Expect(
      record == "HSTREAM_AMD_COMPLETE frames=0 track-observations=" + std::to_string(tracked) + "\n",
      say + "the run's record says the tracker's count: " + record);
  pipeline.common_elements.primary_gie_bin = NvDsPrimaryGieBin{};
  pipeline.common_elements.tracker_bin = NvDsTrackerBin{};
  pipeline.dsfieldmask_bin = NvDsDsFieldMaskBin{};
  return infer;
}

// The memory in use on the AMD card, both of its counters together (dedicated memory and what it has of
// the system's), in MiB; -1 where the counters cannot be read. It is the card's, not this process's:
// whatever else uses the card is in it.
long CardMemory() {
  std::error_code ignored;
  for (const auto& entry : fs::directory_iterator("/sys/class/drm", ignored)) {
    const fs::path device = entry.path() / "device";
    std::string vendor;
    std::ifstream(device / "vendor") >> vendor;
    if (vendor != "0x1002")
      continue;
    long long vram = -1, gtt = -1;
    std::ifstream(device / "mem_info_vram_used") >> vram;
    std::ifstream(device / "mem_info_gtt_used") >> gtt;
    if (vram >= 0 && gtt >= 0)
      return static_cast<long>((vram + gtt) >> 20);
  }
  return -1;
}

// What the detector left on a frame, to the bit: each object's component and class, and its confidence
// and its box as the bytes they are. Empty for a frame without an object.
std::string Detections(GstBuffer* buffer) {
  NvDsFrameMeta* frame = bins_test::FrameOf(buffer);
  if (!frame)
    return "no frame";
  std::string text;
  for (GList* node = frame->obj_meta_list; node; node = node->next) {
    const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
    const float values[] = {
        object->confidence,
        object->rect_params.left,
        object->rect_params.top,
        object->rect_params.width,
        object->rect_params.height,
        object->detector_bbox_info.org_bbox_coords.left,
        object->detector_bbox_info.org_bbox_coords.top,
        object->detector_bbox_info.org_bbox_coords.width,
        object->detector_bbox_info.org_bbox_coords.height,
    };
    char words[64];
    std::snprintf(words, sizeof words, "%d/%d", object->unique_component_id, object->class_id);
    text += words;
    for (const float value : values) {
      guint32 bits = 0;
      std::memcpy(&bits, &value, sizeof bits);
      std::snprintf(words, sizeof words, " %08x", bits);
      text += words;
    }
    text += ";";
  }
  return text;
}

GstPadProbeReturn CountBuffer(GstPad*, GstPadProbeInfo*, gpointer count) {
  ++*static_cast<std::atomic<long>*>(count);
  return GST_PAD_PROBE_OK;
}

// One life of the stage's detector, in a pipeline of the detector's bin alone.
struct Life {
  bool built = false;
  // The detector's element, for its address alone: the life is over when this is read.
  GstElement* element = nullptr;
  // What the detector's builder said on stderr.
  std::string said;
  // What the detector left on each of the life's first frames.
  std::vector<std::string> detected;
  // The first error of the life: a frame that did not pass, or what an element posted.
  std::string error;
  // Whether a frame was inside the detector's bin when the pipeline was told to stop.
  bool under_way = false;
  // How many frames had entered the bin by then.
  long entered = 0;
  // How long the detector's builder took, in milliseconds.
  double built_ms = 0;
};

// The detector's builder asked as the application asks it; `frames` frames through the detector's bin,
// with what each carries kept; and the life's end. With `mid_stream` frames then go on from another
// thread, and the pipeline is told to stop and is destroyed while they are under way, as a calibration's
// graph goes down where its calibration completes. `once_built` is called when the bin stands and before
// a frame flows.
Life LiveOnce(
    Stage& stage,
    const bins_test::Game& game,
    const bins_test::Panorama& panorama,
    unsigned frames,
    bool mid_stream,
    const std::function<void()>& once_built = {}) {
  Life life;
  NvDsPrimaryGieBin& bin = stage.context->pipeline.common_elements.primary_gie_bin;
  gboolean made = FALSE;
  const auto began = std::chrono::steady_clock::now();
  life.said = Said([&] { made = create_primary_gie_bin(&stage.context->config.primary_gie_config, &bin); });
  life.built_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
  if (!made || !bin.bin) {
    life.error = "the detector's bin was not built";
    return life;
  }
  life.built = true;
  life.element = bin.primary_gie;
  if (once_built)
    once_built();
  // The frames that enter the detector's bin, and the ones that leave it.
  std::atomic<long> in{0}, out{0};
  const auto count = [&bin](const char* name, std::atomic<long>* counter) {
    GstPad* pad = gst_element_get_static_pad(bin.bin, name);
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, CountBuffer, counter, nullptr);
    gst_object_unref(pad);
  };
  count("sink", &in);
  count("src", &out);
  {
    bins_test::Graph graph({bin.bin});
    if (!graph.open)
      life.error = "the detector's bin does not play: " + bins_test::BusError(graph.pipeline);
    for (unsigned number = 0; life.error.empty() && number < frames; ++number) {
      graph.ends.Forget();
      const GstFlowReturn flow = graph.ends.Push(panorama.Frame(game, number));
      if (flow != GST_FLOW_OK || graph.ends.received.size() != 1) {
        life.error = "frame " + std::to_string(number) + " did not pass (" + gst_flow_get_name(flow) +
            "): " + bins_test::BusError(graph.pipeline);
        break;
      }
      life.detected.push_back(Detections(graph.ends.received.front()));
    }
    if (mid_stream && life.error.empty()) {
      const long before = in;
      std::atomic<bool> stop{false};
      std::thread pusher([&] {
        for (unsigned number = frames; !stop; ++number) {
          graph.ends.Forget();
          if (graph.ends.Push(panorama.Frame(game, number)) != GST_FLOW_OK)
            break;
        }
      });
      // Until frames are under way again, and then until one is inside the detector's bin: the pipeline
      // is told to stop there.
      const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (in < before + 3 && std::chrono::steady_clock::now() < limit)
        std::this_thread::yield();
      while (in <= out && std::chrono::steady_clock::now() < limit)
        std::this_thread::yield();
      life.under_way = in > out;
      gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      stop = true;
      pusher.join();
      life.entered = in;
    }
    if (life.error.empty())
      life.error = bins_test::BusError(graph.pipeline);
  }
  bin = NvDsPrimaryGieBin{};
  return life;
}

// The kept detector's lives (unit 25b). A fresh element's word on `frames` frames first, from a stage of
// its own. Then a stage whose detector is prepared once and lives `rounds` lives and one more: each is a
// pipeline of the detector's bin alone, built by the application's builder; its frames carry what the
// fresh element's did, to the bit; and it ends in mid-stream, told to stop while frames are under way
// and destroyed. The builder is given the same element every time and says nothing; the application's two
// releases stand where the application has them; the model cache is asked once, at the preparation; and
// the card's memory is read before, after the preparation, in every life and after the release.
void TheKeptDetectorsLives(
    const char* told,
    const fs::path& directory,
    const std::string& detector,
    const bins_test::Game& game,
    const bins_test::Panorama& panorama,
    unsigned frames,
    int rounds) {
  const std::string say = std::string(told) + ": ";
  std::vector<std::string> fresh;
  {
    Stage stage("seams", detector);
    const absl::Status prepared = stage.Prepare(directory);
    Expect(
        prepared.ok(), say + "a detector of its own is prepared for the fresh element's word: " + prepared.ToString());
    if (!prepared.ok())
      return;
    stage.Parse(game);
    const Life life = LiveOnce(stage, game, panorama, frames, false);
    Expect(life.built && life.error.empty() && life.said.empty(), say + "the fresh element lives: " + life.error);
    fresh = life.detected;
    hm::application::ReleasePreparedModels();
  }
  size_t objects = 0;
  for (const std::string& frame : fresh)
    for (const char mark : frame)
      objects += mark == ';';
  Expect(fresh.size() == frames, say + "the fresh element said its word on every frame");
  // Without an object on the frames, the lives' frames would be held to nothing.
  Expect(objects > 0, say + "the fresh element finds objects on the frames: " + std::to_string(objects));
  std::cout << "LIVES " << told << ": a fresh element finds " << objects << " objects on " << fresh.size() << " frames"
            << std::endl;

  const long before = CardMemory();
  Stage stage("seams", detector);
  absl::Status prepared;
  std::string lines = Said([&] { prepared = stage.Prepare(directory); });
  Expect(prepared.ok(), say + "the detector is prepared: " + prepared.ToString());
  if (!prepared.ok())
    return;
  stage.Parse(game);
  GstElement* kept = amd::TakeDetector(stage.request());
  Expect(kept != nullptr, say + "and kept");
  if (!kept)
    return;
  ended = 0;
  Watch(kept);
  amd::KeepDetector(stage.request(), kept);
  gst_object_unref(kept);
  const long with_model = CardMemory();
  long least = -1, most = -1;
  int lives = 0, same_element = 0, silent = 0, to_the_bit = 0, clean = 0, under_way = 0;
  // The rounds: lives that followed one told to stop with a frame inside the detector, and whose frames
  // carry the fresh element's word.
  int followed = 0;
  bool stopped_inside = false;
  std::string first_error, first_difference;
  std::vector<double> makings;
  // The first life and `rounds` more; more again, to three times as many, until `rounds` rounds are in.
  for (int round = 0; round <= rounds || (followed < rounds && round <= 3 * rounds); ++round) {
    // The application releases what was prepared once its first pipeline has its models, before it plays.
    const std::function<void()> release = [] { hm::application::ReleasePreparedModels(); };
    const Life life = LiveOnce(stage, game, panorama, frames, true, round == 0 ? release : std::function<void()>());
    ++lives;
    lines += life.said;
    makings.push_back(life.built_ms);
    same_element += life.built && life.element == kept;
    silent += life.said.empty();
    clean += life.error.empty();
    under_way += life.under_way;
    if (!life.error.empty() && first_error.empty())
      first_error = "life " + std::to_string(round) + ": " + life.error;
    followed += stopped_inside && life.built && life.error.empty() && life.detected == fresh;
    stopped_inside = life.under_way;
    if (life.detected == fresh)
      ++to_the_bit;
    else if (first_difference.empty())
      first_difference = "life " + std::to_string(round) + ": " + std::to_string(life.detected.size()) + " frames" +
          (life.detected.empty() ? std::string()
                                 : ", the first: " + life.detected.front() + " against " + fresh.front());
    const long now = CardMemory();
    least = least < 0 || now < least ? now : least;
    most = now > most ? now : most;
    if (ended != 0 || !life.built)
      break;
  }
  Expect(lives > rounds, say + "the detector lived " + std::to_string(lives) + " lives");
  Expect(
      same_element == lives,
      say + "every pipeline's builder was given the same element: " + std::to_string(same_element));
  Expect(silent == lives, say + "and said nothing, of a detector or of the model cache: " + std::to_string(silent));
  Expect(clean == lives, say + "no frame was refused and no element posted an error: " + first_error);
  Expect(
      to_the_bit == lives,
      say + "every life's frames carry what a fresh element detects, to the bit: " + std::to_string(to_the_bit) +
          " of " + std::to_string(lives) + " " + first_difference);
  Expect(
      followed >= rounds,
      say + "at least " + std::to_string(rounds) +
          " lives followed one that was told to stop with a frame inside the detector, and detect the same: " +
          std::to_string(followed));
  Expect(ended == 0, say + "the kept detector outlived every pipeline");
  // The model cache's lines of the preparation and of every life: one question.
  size_t questions = 0;
  for (size_t at = lines.find("MIGraphX cache "); at != std::string::npos; at = lines.find("MIGraphX cache ", at + 1))
    ++questions;
  Expect(questions == 1, say + "the model cache was asked once in all of it: " + std::to_string(questions));
  // The pass ends: the release finds the detector free and lets it go, and the model with it.
  hm::application::ReleasePreparedModels();
  Expect(ended == 1, say + "the release at the pass's end lets the detector go: " + std::to_string(ended));
  const long released = CardMemory();
  std::cout << "LIVES " << told << ": " << lives << " lives, " << under_way
            << " told to stop with a frame inside the detector, " << followed
            << " of them followed by a life that detects the same; the card's memory in MiB: before " << before
            << ", with the model " << with_model << ", in the lives " << least << " to " << most << ", released "
            << released << std::endl;
  // Where the model is large enough for the card's counters to show it: no life stands higher than
  // another by half the model, so no second model stands in any and no life leaves its memory behind; and
  // the release gives the model's memory back. What a detector takes at its first frame beside its model
  // is in every life's reading alike.
  const long model = with_model - before;
  if (before >= 0 && model >= 64) {
    Expect(
        most - least < model / 2,
        say + "no life stands above another by a model: " + std::to_string(least) + " to " + std::to_string(most) +
            " MiB with a model of " + std::to_string(model));
    Expect(
        released - before < model / 2,
        say + "the release gives the model's memory back: " + std::to_string(released) + " MiB after " +
            std::to_string(before) + " before");
  }
  // A reading, not a check: the builder's time with the kept element, and with nothing kept, where it
  // loads the detector from the model cache.
  {
    const Life loaded = LiveOnce(stage, game, panorama, frames, false);
    Expect(
        loaded.built && loaded.error.empty() && loaded.detected == fresh &&
            loaded.said.find("none was kept for it") != std::string::npos,
        say + "a pipeline built with nothing kept makes its detector, says so, and detects the same: " + loaded.error);
    std::sort(makings.begin(), makings.end());
    char words[160];
    std::snprintf(
        words,
        sizeof words,
        "the builder's time with the kept element %.2f ms (median of %zu, %.2f to %.2f), with a load from the cache %.1f ms",
        makings[makings.size() / 2],
        makings.size(),
        makings.front(),
        makings.back(),
        loaded.built_ms);
    std::cout << "LIVES " << told << ": " << words << std::endl;
  }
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
  // The launch's maker requires the VA plugin where it has a model cache: a stand-in, in this empty registry.
  Expect(bins_test::RegisterVaPluginStandIn(), "a stand-in for the VA plugin is registered");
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

  // A section that names an interval (unit 31b): its detector is prepared as any other's, passes that many
  // frames by after each one it reads, and the tracker carries its tracks over them.
  {
    Stage stage("seams", "interval: 1, gie-unique-id: 7, ");
    const absl::Status prepared = stage.Prepare(directory);
    Expect(prepared.ok(), "a launch whose detector passes frames by is prepared: " + prepared.ToString());
    const YAML::Node section = stage.pipeline["primary-gie"];
    Expect(
        section["config-file"].Scalar() == inference.string() && section["interval"].as<int>() == 1,
        "its section keeps the interval and names the inference file by its own name");
    stage.Parse(*game);
    Expect(
        stage.request().interval == 1 && stage.request() == stage.section_request(directory),
        "the application's parse asks for the detector that was prepared, with its interval");
    // The detector is the kept one, which outlives its pipeline (unit 25b); the release behind it lets it go.
    BuildAndPlay("an interval of one", stage, *game, panorama, 6, 7, "", true);
    hm::application::ReleasePreparedModels();
    Expect(
        amd::TakeDetector(stage.request()) == nullptr,
        "an interval of one: the release behind the pipeline empties the slot");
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
        "Program's size is the launcher's box, in place of the configurator's 7466 by 4200: " +
            cropper["output-width"].Scalar() + " by " + cropper["output-height"].Scalar());
    stage.Parse(*game);
    // The kept detector is the one the builder is given: taken and kept again here to be told from another.
    GstElement* kept = amd::TakeDetector(stage.request());
    Expect(kept != nullptr, "the detector is kept for the request the application's parse gives");
    if (kept) {
      amd::KeepDetector(stage.request(), kept);
      gst_object_unref(kept);
      // The application's order: the pipeline is built, what was prepared is released, and it plays.
      GstElement* first = BuildAndPlay(
          "prepared", stage, *game, panorama, 6, 7, "", true, [] { hm::application::ReleasePreparedModels(); });
      Expect(first == kept, "the first pipeline's detector is the kept one");
      // The application builds the pipeline again without preparing again: the builder is given the same
      // element, makes nothing and says nothing.
      GstElement* again = BuildAndPlay("built again", stage, *game, panorama, 4, 7, "", true);
      Expect(again == kept, "the pipeline built again has the same detector");
      // The pass ends: the release behind the pipelines' destruction lets it go.
      ended = 0;
      Watch(kept);
      hm::application::ReleasePreparedModels();
      Expect(ended == 1, "the release at the pass's end lets the kept detector go");
      Expect(amd::TakeDetector(stage.request()) == nullptr, "and the slot is empty");
    }
    // A pipeline that is built with nothing kept: the builder makes the detector, and says so.
    BuildAndPlay("built with nothing kept", stage, *game, panorama, 4, 7, builds);
  }
  // A section that names no component: the detector's is its inference file's own, and the tracker's
  // builder finds the same.
  {
    Stage stage("seams", "");
    const absl::Status prepared = stage.Prepare(directory);
    Expect(prepared.ok(), "a section without a component is prepared: " + prepared.ToString());
    stage.Parse(*game);
    BuildAndPlay("the file's component", stage, *game, panorama, 4, 1, "", true);
    // The kept detector outlived its pipeline; the release behind it lets it go.
    hm::application::ReleasePreparedModels();
    Expect(amd::TakeDetector(stage.request()) == nullptr, "the release behind the pipeline empties the slot");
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
  // The kept detector's lives, ended in mid-stream, with the test's model; and with a detector of the
  // account's own where the run names its model (HSTREAM_AMD_TEST_ONNX: the shipped FP16 file's settings
  // over that model, in a configuration directory of its own), whose size the card's counters show.
  TheKeptDetectorsLives("the test's model", directory, "gie-unique-id: 5, ", *game, panorama, 4, 20);
  if (const char* onnx = g_getenv("HSTREAM_AMD_TEST_ONNX"); onnx && *onnx) {
    const fs::path real = root / "configuration-of-a-model";
    fs::create_directories(real);
    YAML::Node settings = YAML::LoadFile(argv[1]);
    settings.remove("pretrained-assets");
    settings["property"].remove("labelfile-path");
    settings["property"]["onnx-file"] = std::string(onnx);
    // Every proposal counts as a detection here: the test's frames show no player, and a life's frames
    // are held to a fresh element's by what the detector leaves on them.
    settings["class-attrs-all"]["pre-cluster-threshold"] = 0;
    std::ofstream(real / "detector.yaml") << settings << "\n";
    TheKeptDetectorsLives("the run's model", real, "", *game, panorama, 3, 20);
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
