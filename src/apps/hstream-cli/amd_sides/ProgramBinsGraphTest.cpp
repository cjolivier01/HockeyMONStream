// The three bins of Program's detection for AMD in one graph on a device (ProgramBins.h): the detector's
// bin with the AMD launcher's detector in it, made by the launch's maker, then the mask's and the tracker's.
// amd_program_bins_test holds the bins with a stand-in for the detector; this holds what only a device
// shows.
//
// The model is the twelve-value Reshape model the detector's own test compiles
// (gst-hminfer/PanoramaInputTest.cpp) under the settings of the FP16 inference file this test is handed,
// so nothing is fetched: its output is its input, read as two predictions. The panorama is four fields of
// one colour each, chosen so that the first prediction is a detection over the panorama's first quarter
// and the second is none. The game is ProgramBinsTestGraph.h's.
//
// Held: model preparation's way (a detector made, kept and taken by the builder with nothing said) and the
// builder's own (nothing kept: it makes the detector and says so); that the detector runs with the
// request's interval and component in place of the file's; a model cache; a device that is not there; the
// frames through the three bins, with the tracks the launcher's tracker gives by itself for what the
// detector found and the mask left, and the bin's count of them; what the application reads at the
// detector's bin; and that every element ends with its pipeline.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <glib/gstdio.h>
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <nvbufsurface.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestDevice.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"

namespace {
namespace fs = std::filesystem;
using bins_test::AddFrame;
using bins_test::BusError;
using bins_test::FrameOf;
using bins_test::Game;
using bins_test::Graph;
using bins_test::kHeight;
using bins_test::kWidth;
using bins_test::Panorama;
using bins_test::Said;
using hm::application::amd::BuildDetectorBin;
using hm::application::amd::BuildFieldMaskBin;
using hm::application::amd::BuildTrackerBin;
using hm::application::amd::DetectorMaker;
using hm::application::amd::DetectorRequest;
using hm::application::amd::DetectorRequestOfConfig;
using hm::application::amd::KeepDetector;
using hm::application::amd::PanoramaDetectorMaker;
using hm::application::amd::ReleaseDetector;
using hm::application::amd::TakeDetector;
using hm::application::amd::TrackObservations;
using hm::detection::Proposal;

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

std::atomic<int> ended{0};
GstElement* Watched(GstElement* element) {
  g_object_weak_ref(G_OBJECT(element), [](gpointer, GObject*) { ++ended; }, nullptr);
  return element;
}

constexpr int kDevice = 0;
constexpr size_t kIoBytes = 4096;
constexpr hm::tracking::TrackerConfig kTuning{.1f, .6f, .7f, .8f, .5f, .7f, true, 2, 2, 16, 4096};
const char kRaise[] = "raise-bbox-center-by-height-ratio";
const char kLower[] = "lower-bbox-bottom-by-height-ratio";

// The detector's section as the application parses it, for the test's inference file.
struct Section {
  std::string file;
  NvDsGieConfig config{};
  explicit Section(const fs::path& inference) : file(inference.string()) {
    config.config_file_path = const_cast<gchar*>(file.c_str());
    config.gpu_id = kDevice;
    config.is_gpu_id_set = TRUE;
  }
  DetectorRequest request() const {
    return *DetectorRequestOfConfig(config);
  }
};

void MaskConfig(const Game& game, NvDsDsFieldMaskConfig* config) {
  *config = NvDsDsFieldMaskConfig{};
  g_strlcpy(config->detection_mask_file, game.mask.c_str(), sizeof config->detection_mask_file);
  config->plugin_properties = {{kRaise, "0"}, {kLower, "0"}};
}

// What leaves the detector's bin, as the application's probe there sees it.
struct Detected {
  int buffers = 0;
  int snapshots = 0;
  int component = 0;
  // The detector's objects, and how many of them carry the border the SDK's detector element gives.
  int objects = 0;
  int bordered = 0;
  std::vector<int> inferred;
  std::vector<std::vector<Proposal>> boxes;
};
GstPadProbeReturn ApplicationsProbe(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto* detected = static_cast<Detected*>(data);
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
  NvDsFrameMeta* frame = FrameOf(GST_PAD_PROBE_INFO_BUFFER(info));
  if (!batch || !frame)
    return GST_PAD_PROBE_OK;
  ++detected->buffers;
  detected->inferred.push_back(frame->bInferDone);
  // In a recording run the application asks for a snapshot of the detections here; the detector made it.
  if (hm::detection_snapshot::find_meta(batch, frame) && hm::detection_snapshot::add_meta(batch, detected->component))
    ++detected->snapshots;
  std::vector<Proposal> boxes;
  for (GList* node = g_list_last(frame->obj_meta_list); node; node = node->prev) {
    const auto* object = static_cast<NvDsObjectMeta*>(node->data);
    const auto& r = object->rect_params;
    if (object->unique_component_id == detected->component) {
      ++detected->objects;
      detected->bordered += r.border_width == 3 && r.border_color.red == 1 && r.border_color.green == 0 &&
          r.border_color.blue == 0 && r.border_color.alpha == 1 && r.has_bg_color == 0;
    }
    if (object->unique_component_id == detected->component)
      boxes.push_back(
          {r.left,
           r.top,
           r.left + r.width,
           r.top + r.height,
           object->confidence,
           object->class_id,
           static_cast<uint32_t>(boxes.size())});
  }
  detected->boxes.push_back(std::move(boxes));
  return GST_PAD_PROBE_OK;
}

// The three bins in one graph, for a detector's section: `frames` frames through them.
void PlayTheThree(
    const char* told,
    const Game& game,
    const Panorama& panorama,
    Section& section,
    const DetectorMaker& make,
    unsigned frames,
    int component,
    const std::vector<int>& inferred) {
  const std::string say = std::string(told) + ": ";
  auto mask_config = std::make_unique<NvDsDsFieldMaskConfig>();
  MaskConfig(game, mask_config.get());
  NvDsTrackerConfig tracking{};
  NvDsPrimaryGieBin detector{};
  NvDsDsFieldMaskBin mask;
  NvDsTrackerBin tracker{};
  absl::Status first;
  Said([&] { first = BuildDetectorBin(&section.config, make, &detector); });
  const absl::Status second = BuildFieldMaskBin(mask_config.get(), &mask);
  const absl::Status third = BuildTrackerBin(&tracking, kTuning, component, &tracker);
  Expect(
      first.ok() && second.ok() && third.ok(),
      say + "the three bins are built: " + first.ToString() + second.ToString() + third.ToString());
  if (!first.ok() || !second.ok() || !third.ok()) {
    for (GstElement* bin : {detector.bin, mask.bin, tracker.bin})
      if (bin)
        gst_object_unref(bin);
    return;
  }
  Expect(GST_IS_BASE_TRANSFORM(detector.primary_gie), say + "the detector is an element a seek's recovery can arm");
  const auto model = hm::program::DescribePanoramaInfer(detector.primary_gie);
  Expect(model.ok() && model->component_id == component, say + "the detector's component is the section's");
  ended = 0;
  Watched(detector.primary_gie);
  Watched(mask.elem_dsfieldmask);
  Watched(tracker.tracker);
  Detected detected;
  detected.component = component;
  {
    Graph graph({detector.bin, mask.bin, tracker.bin});
    Expect(graph.open, say + "the three bins link in the application's order and play: " + BusError(graph.pipeline));
    GstPad* out = gst_element_get_static_pad(detector.bin, "src");
    gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, ApplicationsProbe, &detected, nullptr);
    gst_object_unref(out);
    auto alone = hm::tracking::NativeTracker::Create(kTuning);
    guint64 expected = 0;
    std::set<guint64> identities;
    for (unsigned number = 0; number < frames; ++number) {
      graph.ends.Forget();
      const GstFlowReturn flow = graph.ends.Push(panorama.Frame(game, number));
      Expect(flow == GST_FLOW_OK, say + "a frame passes the three: " + BusError(graph.pipeline));
      if (flow != GST_FLOW_OK || graph.ends.received.size() != 1 || detected.boxes.size() != number + 1)
        break;
      NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
      const std::vector<Proposal>& found = detected.boxes.back();
      if (detected.inferred.back()) {
        Expect(found.size() == 1, say + "the detector finds the one detection: " + std::to_string(found.size()));
        if (found.size() == 1)
          Expect(
              found[0].left == 0 && found[0].top == 0 && std::fabs(found[0].right - kWidth / 2) < 0.01f &&
                  std::fabs(found[0].bottom - kHeight / 2) < 0.01f &&
                  std::fabs(found[0].confidence - 254 / 255.f) < 0.01f && found[0].class_id == 0,
              say + "over the panorama's first quarter, with the score the panorama gives it: " +
                  std::to_string(found[0].right) + " " + std::to_string(found[0].bottom) + " " +
                  std::to_string(found[0].confidence));
      } else {
        Expect(found.empty(), say + "a frame the detector passes by has no detection");
      }
      using Rink = hm::fieldmask::FieldMaskPayload;
      Expect(Rink::get_payload<Rink>(frame) != nullptr, say + "the mask's bin attaches the rink");
      // The launcher's tracker by itself, on what the detector found: the mask leaves it.
      const auto tracks = detected.inferred.back() ? (*alone)->Update(number, found) : (*alone)->PredictSkipped(number);
      Expect(tracks.ok(), say + "the tracker by itself tracks the frame");
      if (!tracks.ok())
        break;
      std::set<guint64> ids, wanted;
      for (GList* node = frame->obj_meta_list; node; node = node->next)
        ids.insert(static_cast<NvDsObjectMeta*>(node->data)->object_id);
      for (const auto& track : *tracks)
        wanted.insert(track.id);
      Expect(
          frame->num_obj_meta == tracks->size() && ids == wanted,
          say + "frame " + std::to_string(number) + " carries the tracks the tracker gives by itself: " +
              std::to_string(frame->num_obj_meta) + " and " + std::to_string(tracks->size()));
      expected += tracks->size();
      identities.insert(ids.begin(), ids.end());
    }
    Expect(detected.inferred == inferred, say + "the detector reads the frames its interval says");
    Expect(
        detected.buffers == static_cast<int>(frames) && detected.snapshots == detected.buffers,
        say + "the application's probe finds each batch, and the snapshot the detector made of it");
    Expect(expected > 0 && identities.size() == 1, say + "the one detection is one track over the frames");
    Expect(
        detected.objects > 0 && detected.bordered == detected.objects,
        say + "every object that leaves the detector's bin carries the detector's border: " +
            std::to_string(detected.bordered) + " of " + std::to_string(detected.objects));
    Expect(
        TrackObservations(tracker) == expected,
        say + "the bin has counted what its tracker passed on: " + std::to_string(TrackObservations(tracker)) + " of " +
            std::to_string(expected));
    Expect(BusError(graph.pipeline).empty(), say + "no element posted an error");
    Expect(ended == 0, say + "the three elements live while their pipeline does");
  }
  Expect(ended == 3, say + "and end with it: " + std::to_string(ended));
}
} // namespace

int main(int argc, char** argv) {
  // A registry of this program's own with nothing to scan: the three elements register themselves.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path directory =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("program-bins-graph-" + std::to_string(getpid()));
  fs::remove_all(directory);
  fs::create_directories(directory / "game");
  const std::string registry = (directory / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  g_unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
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

  // The FP16 file's settings over the test's model: nothing to fetch, full precision as the detector's own
  // test runs the model, the file's interval of 0 and its component 1.
  const fs::path inference = bins_test::WriteDetectorFiles(directory, argv[1]);
  {
    const YAML::Node settings = YAML::LoadFile(inference.string());
    Expect(
        settings["property"]["interval"].as<int>() == 0 && settings["property"]["gie-unique-id"].as<int>() == 1,
        "the inference file's own interval is 0 and its component 1");
  }
  const auto game = bins_test::MakeGame(fs::canonical(directory / "game"));
  Expect(game.ok(), "the test's game is made: " + game.status().ToString());
  Panorama panorama;
  const bool pictured = panorama.Create();
  Expect(pictured, "the panorama is made on the device");
  if (game.ok() && pictured) {
    const DetectorMaker make = PanoramaDetectorMaker(kIoBytes, std::nullopt, {});
    ReleaseDetector();

    // Model preparation's way: the detector is made and kept, and the builder is given it and says nothing.
    // The slot keeps it beside the bin (unit 25b): it outlives a bin that is never played, and ends with
    // the release that finds it free.
    {
      Section section(inference);
      auto made = make(section.request());
      Expect(made.ok(), "the launch's maker makes the detector on the device: " + made.status().ToString());
      if (made.ok()) {
        GstElement* kept = *made;
        KeepDetector(section.request(), kept);
        NvDsPrimaryGieBin bin{};
        absl::Status status;
        const std::string said = Said([&] { status = BuildDetectorBin(&section.config, make, &bin); });
        Expect(
            status.ok() && bin.primary_gie == kept && said.empty(),
            "the builder is given the kept detector and says nothing: " + status.ToString() + said);
        if (bin.bin) {
          ended = 0;
          Watched(bin.primary_gie);
          ReleaseDetector();
          gst_object_unref(bin.bin);
          Expect(ended == 0, "a kept detector outlives a release while its bin stands, and the bin");
          ReleaseDetector();
          Expect(ended == 1, "and ends with the release that finds it in no bin");
        }
        Expect(TakeDetector(section.request()) == nullptr, "the slot is empty after it");
      }
    }
    // The builder's own way: nothing is kept, so it makes the detector and says so; then the frames.
    {
      Section section(inference);
      NvDsPrimaryGieBin bin{};
      absl::Status status;
      const std::string said = Said([&] { status = BuildDetectorBin(&section.config, make, &bin); });
      Expect(
          status.ok() &&
              said ==
                  "The AMD application prepares the detector of " + fs::canonical(inference).string() +
                      " as its bin is built: none was kept for it\n",
          "a builder with nothing kept makes its detector on the device and says so: " + status.ToString() + said);
      if (bin.bin)
        gst_object_unref(bin.bin);
      PlayTheThree("the file's interval and component", *game, panorama, section, make, 6, 1, {1, 1, 1, 1, 1, 1});
    }
    // The section's interval and component in place of the file's.
    {
      Section section(inference);
      section.config.interval = 1;
      section.config.is_interval_set = TRUE;
      section.config.unique_id = 7;
      section.config.is_unique_id_set = TRUE;
      PlayTheThree("the section's interval and component", *game, panorama, section, make, 6, 7, {1, 0, 1, 0, 1, 0});
    }
    // Through a model cache: the first detector is compiled into it, the second is the same program.
    {
      const hm::gpu::MigraphxCacheConfig cache{directory / "cache", size_t(64) << 20};
      const DetectorMaker cached = PanoramaDetectorMaker(kIoBytes, cache, {});
      Section section(inference);
      std::string keys[2];
      for (std::string& key : keys) {
        auto made = cached(section.request());
        Expect(made.ok(), "the launch's maker makes the detector through a model cache: " + made.status().ToString());
        if (!made.ok())
          continue;
        const auto described = hm::program::DescribePanoramaInfer(*made);
        key = described.ok() ? described->program_key : "";
        gst_object_unref(GST_ELEMENT(gst_object_ref_sink(*made)));
      }
      Expect(!keys[0].empty() && keys[0] == keys[1], "both are the one program of the cache: " + keys[0]);
      Expect(fs::exists(directory / "cache") && !fs::is_empty(directory / "cache"), "which the cache now holds");
      const auto uncached = make(section.request());
      if (uncached.ok()) {
        const auto described = hm::program::DescribePanoramaInfer(*uncached);
        Expect(described.ok() && described->program_key.empty(), "a detector made without a cache names no program");
        gst_object_unref(GST_ELEMENT(gst_object_ref_sink(*uncached)));
      }
      PlayTheThree("through a model cache", *game, panorama, section, cached, 4, 1, {1, 1, 1, 1});
    }
    // A device that is not there.
    {
      Section section(inference);
      section.config.gpu_id = 97;
      NvDsPrimaryGieBin bin{};
      bin.bin = bin.primary_gie = reinterpret_cast<GstElement*>(0x10);
      absl::Status status;
      Said([&] { status = BuildDetectorBin(&section.config, make, &bin); });
      Expect(
          !status.ok() && bin.bin == reinterpret_cast<GstElement*>(0x10) &&
              bin.primary_gie == reinterpret_cast<GstElement*>(0x10),
          "a detector for a device that is not there is not made, and the struct is as it was: " + status.ToString());
    }
  }
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  ReleaseDetector();
  fs::remove_all(directory);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
