// The three bins of Program's detection for AMD (ProgramBins.h), without a device: how each bin is made
// (its names, its one element, its two pads, the struct written whole, the references), what each builder
// refuses or cannot make and in which words, that a builder which fails leaves its struct and nothing
// alive, and what the bins do in a graph: the mask's bin prunes with the two ratios its configuration
// names, each in its place; the tracker's bin tracks the detector's component, counts what it passes on
// and takes the two events a seek sends its member.
//
// The mask's and the tracker's elements are the AMD launcher's own, which need no device. The detector's is
// a stand-in that adds the detections a case names, by the function the launcher's detector adds them
// with; the detector itself, on a device, is amd_program_bins_graph_test's. The game is this test's own
// (ProgramBinsTestGraph.h). GStreamer scans no plugin: its registry is this test's and empty.
//
// And the border of what leaves the detector's bin: which objects get one, which do not, and that the bin
// gives it whether or not the buffer may be written.
// docs/gpu-backend-one-application-plan.md, units 25 and 27.
#include <glib/gstdio.h>
#include <gst-nvevent.h>
#include <gst/gst.h>
#include <unistd.h>

#include <atomic>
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
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace {
namespace fs = std::filesystem;
using bins_test::AddFrame;
using bins_test::BusError;
using bins_test::Ends;
using bins_test::FrameOf;
using bins_test::Game;
using bins_test::Graph;
using bins_test::NewStandInDetector;
using hm::application::amd::BuildDetectorBin;
using hm::application::amd::BuildFieldMaskBin;
using hm::application::amd::BuildTrackerBin;
using hm::application::amd::Built;
using hm::application::amd::DetectorMaker;
using hm::application::amd::DetectorRequest;
using hm::application::amd::DetectorRequestOfConfig;
using hm::application::amd::GiveDetectionBorders;
using hm::application::amd::KeepDetector;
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

// What `call` writes to a standard stream while it runs: stderr, or stdout where `stream` names it.
std::string Said(const std::function<void()>& call, FILE* stream = stderr) {
  std::fflush(stream);
  FILE* file = std::tmpfile();
  const int saved = dup(fileno(stream));
  dup2(fileno(file), fileno(stream));
  call();
  std::fflush(stream);
  dup2(saved, fileno(stream));
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

std::string Words(const char* function, const std::string& what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")";
}

bool Is(const absl::Status& status, absl::StatusCode code, const std::string& message) {
  return status.code() == code && status.message() == message;
}

// Elements that say when they end.
std::atomic<int> ended{0};
GstElement* Watched(GstElement* element) {
  g_object_weak_ref(G_OBJECT(element), [](gpointer, GObject*) { ++ended; }, nullptr);
  return element;
}

// An element's two pads say when they end, too: a builder that kept a reference to one would leave it.
std::atomic<int> pads_ended{0};
void WatchPads(GstElement* element) {
  pads_ended = 0;
  for (const char* name : {"sink", "src"}) {
    GstPad* pad = gst_element_get_static_pad(element, name);
    g_object_weak_ref(G_OBJECT(pad), [](gpointer, GObject*) { ++pads_ended; }, nullptr);
    gst_object_unref(pad);
  }
}

std::string NameOf(GstElement* element) {
  gchar* name = element ? gst_object_get_name(GST_OBJECT(element)) : nullptr;
  const std::string text = name ? name : "";
  g_free(name);
  return text;
}

// The element a bin's ghost pad `pad` stands for; null where the bin has no such ghost pad.
GstElement* Behind(GstElement* bin, const char* pad) {
  GstPad* ghost = gst_element_get_static_pad(bin, pad);
  GstPad* target = ghost && GST_IS_GHOST_PAD(ghost) ? gst_ghost_pad_get_target(GST_GHOST_PAD(ghost)) : nullptr;
  GstElement* owner = nullptr;
  if (target) {
    GstObject* parent = GST_OBJECT_PARENT(target);
    owner = parent && GST_IS_ELEMENT(parent) ? GST_ELEMENT(parent) : nullptr;
    gst_object_unref(target);
  }
  if (ghost)
    gst_object_unref(ghost);
  return owner;
}

// What every one of the three bins is: a new bin of that name, the application's to add to its pipeline,
// that holds `element` alone under its name and shows the element's two pads.
// `references` is how many hold the element: the bin alone, or the bin and the slot that keeps a detector.
void ExpectBin(
    GstElement* bin,
    GstElement* element,
    const char* bin_name,
    const char* element_name,
    int references = 1) {
  const std::string told = std::string(bin_name) + ": ";
  Expect(bin && GST_IS_BIN(bin) && NameOf(bin) == bin_name, told + "the bin has its name: " + NameOf(bin));
  if (!bin || !GST_IS_BIN(bin))
    return;
  Expect(g_object_is_floating(bin) && GST_OBJECT_REFCOUNT_VALUE(bin) == 1, told + "the bin is new, for its taker");
  Expect(element && NameOf(element) == element_name, told + "the element has its name: " + NameOf(element));
  Expect(element && GST_OBJECT_PARENT(element) == GST_OBJECT(bin), told + "the bin holds the element");
  Expect(GST_BIN_NUMCHILDREN(bin) == 1, told + "and nothing else");
  Expect(
      element && GST_OBJECT_REFCOUNT_VALUE(element) == references,
      told + "by a reference of its own: " + std::to_string(element ? GST_OBJECT_REFCOUNT_VALUE(element) : 0));
  Expect(GST_ELEMENT(bin)->numpads == 2, told + "the bin has two pads");
  Expect(Behind(bin, "sink") == element, told + "its pad sink is the element's");
  Expect(Behind(bin, "src") == element, told + "its pad src is the element's");
}

GstElement* const kStale = reinterpret_cast<GstElement*>(0x10);
const char kNothing[] = "no configuration or no bin was handed to the builder";

// --- The detector's bin -------------------------------------------------------------------------------

struct DetectorCase {
  std::string file;
  NvDsGieConfig config{};
  explicit DetectorCase(const fs::path& directory) : file((directory / "detector.yaml").string()) {
    std::ofstream(file) << "property: {}\n";
    config.config_file_path = const_cast<gchar*>(file.c_str());
    config.interval = 0;
    config.is_interval_set = TRUE;
    config.unique_id = 1;
    config.is_unique_id_set = TRUE;
  }
  DetectorRequest request() const {
    return *DetectorRequestOfConfig(config);
  }
  std::string line() const {
    return "The AMD application prepares the detector of " + fs::canonical(file).string() +
        " as its bin is built: none was kept for it\n";
  }
};

NvDsPrimaryGieBin StaleDetectorBin() {
  NvDsPrimaryGieBin bin{};
  bin.bin = bin.queue = bin.nvvidconv = bin.capsfilter = bin.primary_gie = kStale;
  return bin;
}
bool Untouched(const NvDsPrimaryGieBin& bin) {
  return bin.bin == kStale && bin.queue == kStale && bin.nvvidconv == kStale && bin.capsfilter == kStale &&
      bin.primary_gie == kStale;
}

void TestTheDetectorsBin(const fs::path& directory) {
  DetectorCase detector(directory);
  int made = 0;
  DetectorRequest asked;
  GstElement* product = nullptr;
  const DetectorMaker make = [&](const DetectorRequest& request) -> absl::StatusOr<GstElement*> {
    ++made;
    asked = request;
    product = Watched(NewStandInDetector());
    return product;
  };
  ReleaseDetector();

  // The detector model preparation kept is the bin's: nothing is made and nothing is said. The slot keeps
  // it beside the bin, and the bin of a pipeline that is built again gets the same element (unit 25b).
  {
    ended = 0;
    GstElement* kept = Watched(NewStandInDetector());
    KeepDetector(detector.request(), kept);
    NvDsPrimaryGieBin bin = StaleDetectorBin();
    absl::Status status;
    std::string said = Said([&] { status = BuildDetectorBin(&detector.config, make, &bin); });
    Expect(status.ok(), "the detector's bin is built around the kept detector: " + status.ToString());
    Expect(made == 0 && said.empty(), "nothing is made and nothing is said: " + said);
    Expect(bin.primary_gie == kept, "the bin's detector is the kept one");
    ExpectBin(bin.bin, bin.primary_gie, "primary_gie_bin", "primary_gie", 2);
    Expect(
        bin.queue == nullptr && bin.nvvidconv == nullptr && bin.capsfilter == nullptr,
        "the struct is written whole: NVIDIA's other members are null");
    Expect(ended == 0, "the detector lives in its bin");
    WatchPads(bin.primary_gie);
    // The probe that gives the detector's objects their border stands on the element's own pad.
    GstPad* out = gst_element_get_static_pad(kept, "src");
    const int probes = GST_PAD(out)->num_probes;
    Expect(probes == 1, "the detector's pad has the borders' probe: " + std::to_string(probes));
    // While this bin stands, a builder that asks again makes its own and says so.
    {
      NvDsPrimaryGieBin other{};
      said = Said([&] { status = BuildDetectorBin(&detector.config, make, &other); });
      Expect(
          status.ok() && made == 1 && said == detector.line() && other.primary_gie == product && product != kept,
          "a builder that asks while the first bin stands makes one and says so: " + said);
      gst_object_unref(other.bin);
      Expect(ended == 1, "and what it made ends with its bin");
    }
    // The application releases what was prepared once the pipeline has its models: the detector stands
    // in the bin and stays kept.
    ReleaseDetector();
    Expect(GST_OBJECT_REFCOUNT_VALUE(kept) == 2, "a release while the bin stands lets nothing go");
    // The pipeline is destroyed: the detector outlives its bin, with its pads.
    gst_object_unref(bin.bin);
    Expect(ended == 1 && pads_ended == 0, "the kept detector outlives its bin, with its two pads");
    Expect(
        GST_OBJECT_PARENT(kept) == nullptr && GST_OBJECT_REFCOUNT_VALUE(kept) == 1 && !gst_pad_is_linked(out),
        "it is in no bin, held by the slot alone, and its pads are linked to nothing");
    // The pipeline is built again: the same element in a new bin, nothing made, nothing said, and the
    // borders' probe once, not twice.
    made = 0;
    bin = StaleDetectorBin();
    said = Said([&] { status = BuildDetectorBin(&detector.config, make, &bin); });
    Expect(status.ok() && made == 0 && said.empty(), "a bin built again makes nothing and says nothing: " + said);
    Expect(bin.primary_gie == kept, "its detector is the same element");
    ExpectBin(bin.bin, bin.primary_gie, "primary_gie_bin", "primary_gie", 2);
    Expect(
        GST_PAD(out)->num_probes == probes,
        "the borders' probe is on the element once: " + std::to_string(GST_PAD(out)->num_probes));
    // And a third time.
    gst_object_unref(bin.bin);
    bin = StaleDetectorBin();
    said = Said([&] { status = BuildDetectorBin(&detector.config, make, &bin); });
    Expect(
        status.ok() && made == 0 && said.empty() && bin.primary_gie == kept && GST_PAD(out)->num_probes == probes,
        "and a third bin gets it the same way");
    gst_object_unref(out);
    gst_object_unref(bin.bin);
    Expect(ended == 1, "it is kept still when its last bin is gone");
    // The pass ends: the release finds it free and lets it go, and its pads with it.
    ReleaseDetector();
    Expect(ended == 2, "the release at the pass's end lets it go: " + std::to_string(ended));
    Expect(pads_ended == 2, "and so do its two pads: " + std::to_string(pads_ended));
    Expect(TakeDetector(detector.request()) == nullptr, "and the slot is empty");
    made = 0;
  }
  // Nothing is kept: the builder makes its detector and says so in one line.
  {
    ended = 0;
    NvDsPrimaryGieBin bin{};
    absl::Status status;
    const std::string said = Said([&] { status = BuildDetectorBin(&detector.config, make, &bin); });
    Expect(status.ok() && made == 1, "a builder with nothing kept makes its detector: " + status.ToString());
    Expect(asked == detector.request(), "from the request of its configuration");
    Expect(said == detector.line(), "and says so in one line: " + said);
    Expect(bin.primary_gie == product, "the bin's detector is the one it made");
    ExpectBin(bin.bin, bin.primary_gie, "primary_gie_bin", "primary_gie");
    gst_object_unref(bin.bin);
    Expect(ended == 1, "the detector it made ends with its bin");
  }
  // What is handed over as nothing.
  {
    NvDsPrimaryGieBin bin = StaleDetectorBin();
    made = 0;
    Expect(
        Is(BuildDetectorBin(nullptr, make, &bin), absl::StatusCode::kInvalidArgument, kNothing) && Untouched(bin),
        "no configuration is refused and the struct is as it was");
    Expect(
        Is(BuildDetectorBin(&detector.config, make, nullptr), absl::StatusCode::kInvalidArgument, kNothing),
        "no bin is refused");
    Expect(made == 0, "and nothing is made for either");
  }
  // What the request's reading refuses is the builder's refusal: nothing is made and nothing kept is taken.
  {
    ended = 0;
    made = 0;
    GstElement* kept = Watched(NewStandInDetector());
    KeepDetector(detector.request(), kept);
    DetectorCase refused(directory);
    refused.config.input_tensor_meta = TRUE;
    NvDsPrimaryGieBin bin = StaleDetectorBin();
    const absl::Status status = BuildDetectorBin(&refused.config, make, &bin);
    Expect(
        Is(status,
           absl::StatusCode::kUnimplemented,
           Words("create_primary_gie_bin", "a detector that is handed its input as a tensor (input-tensor-meta)")),
        "a configuration the detector does not do is refused: " + status.ToString());
    Expect(made == 0 && Untouched(bin), "nothing is made and the struct is as it was");
    Expect(TakeDetector(detector.request()) == kept && ended == 0, "what is kept is still kept");
    gst_object_unref(kept);
  }
  // A maker that fails.
  {
    const DetectorMaker fails = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
      return absl::InvalidArgumentError("Program detector preparation: no such model");
    };
    NvDsPrimaryGieBin bin = StaleDetectorBin();
    absl::Status status;
    Said([&] { status = BuildDetectorBin(&detector.config, fails, &bin); });
    Expect(
        Is(status, absl::StatusCode::kInvalidArgument, "Program detector preparation: no such model") && Untouched(bin),
        "a maker's failure is the builder's and the struct is as it was: " + status.ToString());
  }
  // An element that cannot stand in a bin of its own: nothing is left alive.
  const auto cannot = [&](const char* told, GstElement* element, const std::string& message) {
    ended = 0;
    Watched(element);
    const DetectorMaker hands = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> { return element; };
    NvDsPrimaryGieBin bin = StaleDetectorBin();
    absl::Status status;
    Said([&] { status = BuildDetectorBin(&detector.config, hands, &bin); });
    Expect(Is(status, absl::StatusCode::kInternal, message), std::string(told) + ": " + status.ToString());
    Expect(Untouched(bin), std::string(told) + ": the struct is as it was");
  };
  cannot("an element without pads", gst_bin_new(nullptr), "primary_gie has no pad sink for primary_gie_bin to show");
  Expect(ended == 1, "an element without pads is let go");
  GstElement* half = gst_bin_new(nullptr);
  gst_element_add_pad(half, gst_pad_new("sink", GST_PAD_SINK));
  cannot("an element with a pad sink alone", half, "primary_gie has no pad src for primary_gie_bin to show");
  Expect(ended == 1, "an element with one pad is let go");
  // An element that stands in somebody's bin already: it is not taken out, renamed or ended.
  {
    GstElement* owner = gst_bin_new("owner");
    GstElement* owned = NewStandInDetector();
    gst_object_set_name(GST_OBJECT(owned), "theirs");
    gst_bin_add(GST_BIN(owner), owned);
    cannot("an element in another bin", owned, "Cannot put primary_gie into primary_gie_bin");
    Expect(
        ended == 0 && GST_OBJECT_PARENT(owned) == GST_OBJECT(owner) && NameOf(owned) == "theirs" &&
            GST_OBJECT_REFCOUNT_VALUE(owned) == 1,
        "an element in another bin stays there, under its name, by its one reference");
    gst_object_unref(owner);
    Expect(ended == 1, "and ends with that bin");
  }
  ReleaseDetector();
}

// --- The field mask's bin -----------------------------------------------------------------------------

const char kRaise[] = "raise-bbox-center-by-height-ratio";
const char kLower[] = "lower-bbox-bottom-by-height-ratio";

// The mask's configuration as the application parses it for the game: the saved mask's file and the
// properties the configurator wrote.
void MaskConfig(const Game& game, hm::gst::PluginProperties properties, NvDsDsFieldMaskConfig* config) {
  *config = NvDsDsFieldMaskConfig{};
  config->enable = TRUE;
  config->unique_id = 76;
  g_strlcpy(config->detection_mask_file, game.mask.c_str(), sizeof config->detection_mask_file);
  config->plugin_properties = std::move(properties);
}

NvDsDsFieldMaskBin StaleMaskBin() {
  NvDsDsFieldMaskBin bin;
  bin.bin = bin.queue = bin.pre_conv = bin.cap_filter = bin.elem_dsfieldmask = kStale;
  return bin;
}
bool Untouched(const NvDsDsFieldMaskBin& bin) {
  return bin.bin == kStale && bin.queue == kStale && bin.pre_conv == kStale && bin.cap_filter == kStale &&
      bin.elem_dsfieldmask == kStale;
}

void TestTheMasksBin(const Game& game) {
  auto config = std::make_unique<NvDsDsFieldMaskConfig>();
  // The properties as the configurator writes them for the baseline's ratios.
  const hm::gst::PluginProperties written = {{kRaise, "-0.10000000000000001"}, {kLower, "0.10000000000000001"}};
  {
    ended = 0;
    MaskConfig(game, written, config.get());
    NvDsDsFieldMaskBin bin = StaleMaskBin();
    absl::Status status;
    const std::string said = Said([&] { status = BuildFieldMaskBin(config.get(), &bin); });
    Expect(status.ok() && said.empty(), "the mask's bin is built and nothing is said: " + status.ToString() + said);
    ExpectBin(bin.bin, bin.elem_dsfieldmask, "dsfieldmask_bin", "dsfieldmask0");
    Expect(
        bin.queue == nullptr && bin.pre_conv == nullptr && bin.cap_filter == nullptr,
        "the struct is written whole: NVIDIA's other members are null");
    if (status.ok()) {
      Watched(bin.elem_dsfieldmask);
      WatchPads(bin.elem_dsfieldmask);
      gst_object_unref(bin.bin);
      Expect(ended == 1, "the mask's element ends with its bin");
      Expect(pads_ended == 2, "and so do its two pads: " + std::to_string(pads_ended));
    }
  }
  const auto built = [&](const char* told, const hm::gst::PluginProperties& properties, gboolean required) {
    MaskConfig(game, properties, config.get());
    config->require_existing_mask = required;
    NvDsDsFieldMaskBin bin;
    const absl::Status status = BuildFieldMaskBin(config.get(), &bin);
    Expect(status.ok() && bin.bin && bin.elem_dsfieldmask, std::string(told) + ": " + status.ToString());
    if (bin.bin)
      gst_object_unref(bin.bin);
  };
  // What only NVIDIA's element reads is passed over, and `require-existing-mask` is accepted either way.
  MaskConfig(game, written, config.get());
  config->gpu_id = 3;
  config->nvbuf_memory_type = 2;
  config->unique_id = 9;
  {
    NvDsDsFieldMaskBin bin;
    const absl::Status status = BuildFieldMaskBin(config.get(), &bin);
    Expect(status.ok(), "a device, a memory type and an id of NVIDIA's change nothing: " + status.ToString());
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
  built("the configuration requires the saved mask", written, TRUE);
  built("the configuration does not require it", written, FALSE);
  built(
      "the property requires the saved mask, as the player scan writes it",
      {{kRaise, "0"}, {"require-existing-mask", "true"}, {kLower, "0"}},
      TRUE);
  built("the property does not require it", {{"require-existing-mask", "0"}, {kRaise, "0"}, {kLower, "0"}}, FALSE);
  built("the ratios in the other order", {{kLower, "0.1"}, {kRaise, "-0.1"}}, FALSE);
  built("a ratio named twice", {{kRaise, "0"}, {kLower, "0"}, {kRaise, "-0.5"}}, FALSE);
  built("ratios with an exponent and a sign", {{kRaise, "-1e-1"}, {kLower, "+0.1"}}, FALSE);
  // As NVIDIA's element takes the property: a number too small to hold is the nearest that can be held.
  built("ratios too small to hold", {{kRaise, "1e-400"}, {kLower, "-1e-400"}}, FALSE);

  const auto refused =
      [&](const char* told, const hm::gst::PluginProperties& properties, absl::StatusCode code, const std::string& m) {
        MaskConfig(game, properties, config.get());
        NvDsDsFieldMaskBin bin = StaleMaskBin();
        const absl::Status status = BuildFieldMaskBin(config.get(), &bin);
        Expect(Is(status, code, m), std::string(told) + ": " + status.ToString());
        Expect(Untouched(bin), std::string(told) + ": the struct is as it was");
      };
  const auto unset = [](const char* name) {
    return std::string("pipeline.ds-fieldmask.properties.") + name + " is not set";
  };
  const auto no_number = [](const char* name, const char* value) {
    return std::string("pipeline.ds-fieldmask.properties.") + name + " is not a finite number: " + value;
  };
  const absl::StatusCode invalid = absl::StatusCode::kInvalidArgument;
  // Another property than the three.
  refused(
      "a property this reader has not",
      {{kRaise, "0"}, {kLower, "0"}, {"draw", "1"}},
      absl::StatusCode::kUnimplemented,
      Words("create_dsfieldmask_bin", "the field mask's property draw"));
  refused(
      "a property this reader has not, ahead of a ratio that is no number",
      {{"gpu-id", "1"}, {kRaise, "low"}},
      absl::StatusCode::kUnimplemented,
      Words("create_dsfieldmask_bin", "the field mask's property gpu-id"));
  // A ratio that is not there.
  refused("no ratio to raise the centre by", {{kLower, "0"}}, invalid, unset(kRaise));
  refused("no ratio to lower the bottom by", {{kRaise, "0"}}, invalid, unset(kLower));
  refused("no ratio at all", {}, invalid, unset(kRaise));
  refused("the saved mask's property alone", {{"require-existing-mask", "1"}}, invalid, unset(kRaise));
  // A ratio that is no finite number, in the words of the property it is.
  for (const char* value : {"low", "", "0.1x", " ", "nan", "inf", "-inf", "1e400", "1e39", "-1e39", "0,1"}) {
    refused(
        "a ratio to raise by that is no number", {{kRaise, value}, {kLower, "0"}}, invalid, no_number(kRaise, value));
    refused(
        "a ratio to lower by that is no number", {{kRaise, "0"}, {kLower, value}}, invalid, no_number(kLower, value));
  }
  refused(
      "a ratio that is no number ahead of a property this reader has not",
      {{kRaise, "low"}, {"gpu-id", "1"}},
      invalid,
      no_number(kRaise, "low"));
  // The saved mask's file.
  const auto mask_refused = [&](const char* told, const std::string& file, const std::string& message) {
    MaskConfig(game, written, config.get());
    g_strlcpy(config->detection_mask_file, file.c_str(), sizeof config->detection_mask_file);
    NvDsDsFieldMaskBin bin = StaleMaskBin();
    const absl::Status status = BuildFieldMaskBin(config.get(), &bin);
    Expect(Is(status, invalid, message) && Untouched(bin), std::string(told) + ": " + status.ToString());
  };
  const std::string not_a_mask = "pipeline.ds-fieldmask.detection-mask is not a game's saved rink mask: ";
  mask_refused("no mask file", "", "pipeline.ds-fieldmask.detection-mask names no rink mask");
  for (const std::string& file :
       {(game.directory / "_hockeymon/other.png").string(),
        (game.directory / "rink_mask_0.png").string(),
        (game.directory / "state/rink_mask_0.png").string(),
        (game.directory / "_hockeymon/deeper/rink_mask_0.png").string(),
        std::string("rink_mask_0.png"),
        std::string("_hockeymon/rink_mask_0.png")})
    mask_refused("a file that is not a game's saved mask", file, not_a_mask + file);
  {
    // A game named from where the process stands is a game.
    MaskConfig(game, written, config.get());
    g_strlcpy(config->detection_mask_file, "game/_hockeymon/rink_mask_0.png", sizeof config->detection_mask_file);
    NvDsDsFieldMaskBin bin;
    const absl::Status status = BuildFieldMaskBin(config.get(), &bin);
    Expect(status.ok(), "a game named from where the process stands is taken: " + status.ToString());
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
  {
    MaskConfig(game, written, config.get());
    NvDsDsFieldMaskBin bin = StaleMaskBin();
    Expect(
        Is(BuildFieldMaskBin(nullptr, &bin), invalid, kNothing) && Untouched(bin),
        "no configuration is refused and the struct is as it was");
    Expect(Is(BuildFieldMaskBin(config.get(), nullptr), invalid, kNothing), "no bin is refused");
  }
}

// --- The tracker's bin --------------------------------------------------------------------------------

constexpr hm::tracking::TrackerConfig kTuning{.1f, .6f, .7f, .8f, .5f, .7f, true, 2, 2, 16, 4096};
constexpr int kComponent = 17;

NvDsTrackerBin StaleTrackerBin() {
  NvDsTrackerBin bin{};
  bin.bin = bin.tracker = kStale;
  return bin;
}
bool Untouched(const NvDsTrackerBin& bin) {
  return bin.bin == kStale && bin.tracker == kStale;
}

void TestTheTrackersBin() {
  // The configuration as the application parses the structural file's section: NVIDIA's tracker, its
  // library, its file and its sizes. None of it is this tracker's.
  gchar library[] = "/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so";
  gchar file[] = "/opt/nvidia/deepstream/deepstream/samples/configs/deepstream-app/config_tracker_NvDCF_perf.yml;";
  NvDsTrackerConfig parsed{};
  parsed.enable = TRUE;
  parsed.width = 960;
  parsed.height = 544;
  parsed.ll_lib_file = library;
  parsed.ll_config_file = file;
  parsed.gpu_id = 2;
  parsed.display_tracking_id = TRUE;
  parsed.user_meta_pool_size = 32;
  {
    ended = 0;
    NvDsTrackerBin bin = StaleTrackerBin();
    absl::Status status;
    const std::string said = Said([&] { status = BuildTrackerBin(&parsed, kTuning, kComponent, &bin); });
    Expect(status.ok() && said.empty(), "the tracker's bin is built and nothing is said: " + status.ToString() + said);
    ExpectBin(bin.bin, bin.tracker, "tracking_bin", "tracking_tracker");
    if (status.ok()) {
      Expect(TrackObservations(bin) == 0, "a tracker that has passed nothing on has counted nothing");
      Watched(bin.tracker);
      WatchPads(bin.tracker);
      gst_object_unref(bin.bin);
      Expect(ended == 1, "the tracker ends with its bin");
      Expect(pads_ended == 2, "and so do its two pads: " + std::to_string(pads_ended));
    }
  }
  {
    NvDsTrackerConfig bare{};
    NvDsTrackerBin bin{};
    const absl::Status status = BuildTrackerBin(&bare, kTuning, kComponent, &bin);
    Expect(status.ok(), "a configuration with nothing set is built too: " + status.ToString());
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
  const auto refused = [&](const char* told, const NvDsTrackerConfig& config, const std::string& what) {
    NvDsTrackerBin bin = StaleTrackerBin();
    const absl::Status status = BuildTrackerBin(&config, kTuning, kComponent, &bin);
    Expect(
        Is(status, absl::StatusCode::kUnimplemented, Words("create_tracking_bin", what)),
        std::string(told) + ": " + status.ToString());
    Expect(Untouched(bin), std::string(told) + ": the struct is as it was");
  };
  const char reid[] = "appearance reassociation (reid-enable)";
  const char tensor[] = "a tracker that is handed its input as a tensor (input-tensor-meta)";
  const char batches[] = "tracking in sub-batches (sub-batches)";
  gchar sub_batches[] = "0,1";
  gchar none[] = "";
  NvDsTrackerConfig config = parsed;
  config.reid_enable = TRUE;
  refused("appearance reassociation", config, reid);
  config = parsed;
  config.input_tensor_meta = TRUE;
  refused("an input tensor", config, tensor);
  config = parsed;
  config.sub_batches = sub_batches;
  refused("sub-batches", config, batches);
  config.input_tensor_meta = TRUE;
  refused("sub-batches and an input tensor", config, tensor);
  config.reid_enable = TRUE;
  refused("all three", config, reid);
  config = parsed;
  config.sub_batches = none;
  {
    NvDsTrackerBin bin{};
    const absl::Status status = BuildTrackerBin(&config, kTuning, kComponent, &bin);
    Expect(status.ok(), "sub-batches named as nothing are none: " + status.ToString());
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
  // What the launcher's tracker refuses of its component and its tuning, in its words.
  for (const int component : {0, -1}) {
    NvDsTrackerBin bin = StaleTrackerBin();
    const absl::Status status = BuildTrackerBin(&parsed, kTuning, component, &bin);
    Expect(
        Is(status, absl::StatusCode::kInvalidArgument, "Primary detector ID must be positive") && Untouched(bin),
        "a component that is no detector's is the tracker's refusal: " + status.ToString());
  }
  {
    hm::tracking::TrackerConfig tuning = kTuning;
    tuning.maximum_tracks = 0;
    NvDsTrackerBin bin = StaleTrackerBin();
    const absl::Status status = BuildTrackerBin(&parsed, tuning, kComponent, &bin);
    Expect(
        !status.ok() && status == hm::tracking::ValidateTrackerConfig(tuning) && Untouched(bin),
        "a tuning the tracker refuses is the tracker's refusal: " + status.ToString());
  }
  {
    NvDsTrackerBin bin = StaleTrackerBin();
    Expect(
        Is(BuildTrackerBin(nullptr, kTuning, kComponent, &bin), absl::StatusCode::kInvalidArgument, kNothing) &&
            Untouched(bin),
        "no configuration is refused and the struct is as it was");
    Expect(
        Is(BuildTrackerBin(&parsed, kTuning, kComponent, nullptr), absl::StatusCode::kInvalidArgument, kNothing),
        "no bin is refused");
  }
  // A bin this builder did not make has no count.
  {
    NvDsTrackerBin none_made{};
    Expect(TrackObservations(none_made) == 0, "a bin that was never built has counted nothing");
    GstElement* other = GST_ELEMENT(gst_object_ref_sink(NewStandInDetector()));
    NvDsTrackerBin foreign{};
    foreign.tracker = other;
    Expect(TrackObservations(foreign) == 0, "a tracker another builder made has no count here");
    gst_object_unref(other);
  }
}

// --- The bins in a graph ------------------------------------------------------------------------------

// Two detections of the game's panorama: one in its upper half, tested by where its bottom is, and one
// in its lower half, tested by where its centre is.
const Proposal kUpperBox{28, 0, 36, 20, .9f, 0, 0};
const Proposal kLowerBox{28, 30, 36, 50, .9f, 0, 1};

// A detector's stand-in in the detector's bin: it adds `boxes` to every frame as component `component`.
absl::Status StandInDetectorBin(
    const fs::path& directory,
    int component,
    const std::vector<Proposal>& boxes,
    NvDsPrimaryGieBin* bin) {
  DetectorCase detector(directory);
  const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    return NewStandInDetector([component, boxes](GstBuffer* buffer) {
      const absl::Status added =
          hm::detection::AddPanoramaDetections(gst_buffer_get_nvds_batch_meta(buffer), component, {}, boxes, true);
      Expect(added.ok(), "the stand-in adds its detections: " + added.ToString());
    });
  };
  absl::Status status;
  Said([&] { status = BuildDetectorBin(&detector.config, make, bin); });
  return status;
}

// The tops of the detections that leave the mask's bin, for a frame with the two, under two ratios; or for
// a frame with `boxes`.
std::set<int> Survivors(
    const Game& game,
    const fs::path& directory,
    hm::gst::PluginProperties properties,
    const std::vector<Proposal>& boxes = {kUpperBox, kLowerBox}) {
  auto config = std::make_unique<NvDsDsFieldMaskConfig>();
  MaskConfig(game, std::move(properties), config.get());
  NvDsPrimaryGieBin detector{};
  NvDsDsFieldMaskBin mask;
  const absl::Status first = StandInDetectorBin(directory, kComponent, boxes, &detector);
  const absl::Status second = BuildFieldMaskBin(config.get(), &mask);
  Expect(first.ok() && second.ok(), "the two bins are built: " + first.ToString() + second.ToString());
  if (!first.ok() || !second.ok())
    return {-1};
  Graph graph({detector.bin, mask.bin});
  Expect(graph.open, "the detector's and the mask's bin link and play: " + BusError(graph.pipeline));
  GstBuffer* buffer = gst_buffer_new();
  AddFrame(game, 0, buffer);
  const GstFlowReturn flow = graph.ends.Push(buffer);
  Expect(flow == GST_FLOW_OK, "a frame passes the mask's bin: " + BusError(graph.pipeline));
  std::set<int> tops;
  if (graph.ends.received.size() != 1)
    return {-1};
  NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
  for (GList* node = frame->obj_meta_list; node; node = node->next)
    tops.insert(static_cast<int>(static_cast<NvDsObjectMeta*>(node->data)->rect_params.top));
  using Rink = hm::fieldmask::FieldMaskPayload;
  const Rink* rink = Rink::get_payload<Rink>(frame);
  Expect(rink != nullptr, "the mask's bin attaches the rink to the frame");
  if (rink)
    Expect(
        rink->field_box() ==
                cv::Rect(bins_test::kIce.x, bins_test::kIce.y, bins_test::kIce.width - 1, bins_test::kIce.height - 1) &&
            rink->centroid() == cv::Point2f(31.5f, 32.0f),
        "the rink is the game's saved mask's");
  return tops;
}

void TestTheRatios(const Game& game, const fs::path& directory) {
  const std::set<int> both = {0, 30}, upper = {0}, lower = {30};
  Expect(Survivors(game, directory, {{kRaise, "0"}, {kLower, "0"}}) == both, "with no ratio both detections stay");
  Expect(
      Survivors(game, directory, {{kRaise, "-0.5"}, {kLower, "0"}}) == upper,
      "the ratio that raises the centre prunes the detection that is tested by its centre, and only that");
  Expect(
      Survivors(game, directory, {{kRaise, "0"}, {kLower, "0.5"}}) == lower,
      "the ratio that lowers the bottom prunes the detection that is tested by its bottom, and only that");
  Expect(
      Survivors(game, directory, {{kLower, "0.5"}, {kRaise, "0"}}) == lower,
      "a ratio is the property of its name, whichever comes first");
  Expect(Survivors(game, directory, {{kRaise, "-0.5"}, {kLower, "0.5"}}).empty(), "both ratios prune both detections");
  Expect(
      Survivors(game, directory, {{kRaise, "0"}, {kLower, "0"}, {kRaise, "-0.5"}}) == upper,
      "a ratio named twice is the later one");
  Expect(
      Survivors(game, directory, {{kRaise, "-0.10000000000000001"}, {kLower, "0.10000000000000001"}}) == both,
      "the baseline's ratios, as the configurator writes them, keep both");
  Expect(
      Survivors(game, directory, {{kRaise, "0"}, {"require-existing-mask", "0"}, {kLower, "0.5"}}) == lower,
      "a saved mask that is not required is still read and still prunes");
  // A ratio is the number that is written, past its third decimal. What a ratio moves a detection's bottom
  // by is the detection's height times the ratio, cut to whole rows. A detection 17 high stands with its
  // bottom at row 17, one row below the ice's first. 0.1176 of its height is 1.9992 rows, which is one: its
  // bottom is tested on the ice's first row. 0.1177 is 2.0009 rows, which is two: it is tested a row above
  // the ice. (0.117, the first three decimals of both, is 1.989 rows.)
  const Proposal seventeen{28, 0, 36, 17, .9f, 0, 0};
  Expect(
      Survivors(game, directory, {{kRaise, "0"}, {kLower, "0.1176"}}, {seventeen, kLowerBox}) == both,
      "a ratio of 0.1176 leaves a detection 17 high on the ice's first row");
  Expect(
      Survivors(game, directory, {{kRaise, "0"}, {kLower, "0.1177"}}, {seventeen, kLowerBox}) == lower,
      "a ratio of 0.1177 is not 0.117: the detection's bottom is tested a row above the ice");
}

// What the application reads of a detector's bin at its pad `src`: the batch, and in a recording run a
// snapshot of the detections, which is there already.
struct Probed {
  int buffers = 0;
  int snapshots = 0;
};
GstPadProbeReturn ApplicationsProbe(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto* probed = static_cast<Probed*>(data);
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
  if (batch) {
    ++probed->buffers;
    if (hm::detection_snapshot::add_meta(batch, kComponent))
      ++probed->snapshots;
  }
  return GST_PAD_PROBE_OK;
}

void TestTheThreeInOneGraph(const Game& game, const fs::path& directory) {
  auto config = std::make_unique<NvDsDsFieldMaskConfig>();
  MaskConfig(game, {{kRaise, "0"}, {kLower, "0.5"}}, config.get());
  NvDsTrackerConfig tracking{};
  NvDsPrimaryGieBin detector{};
  NvDsDsFieldMaskBin mask;
  NvDsTrackerBin tracker{};
  const absl::Status first = StandInDetectorBin(directory, kComponent, {kUpperBox, kLowerBox}, &detector);
  const absl::Status second = BuildFieldMaskBin(config.get(), &mask);
  const absl::Status third = BuildTrackerBin(&tracking, kTuning, kComponent, &tracker);
  Expect(
      first.ok() && second.ok() && third.ok(),
      "the three bins are built: " + first.ToString() + second.ToString() + third.ToString());
  if (!first.ok() || !second.ok() || !third.ok())
    return;
  ended = 0;
  Watched(detector.primary_gie);
  Watched(mask.elem_dsfieldmask);
  Watched(tracker.tracker);
  Probed probed;
  guint64 counted = 0;
  {
    Graph graph({detector.bin, mask.bin, tracker.bin});
    Expect(graph.open, "the three bins link in the application's order and play: " + BusError(graph.pipeline));
    GstPad* out = gst_element_get_static_pad(detector.bin, "src");
    Expect(out != nullptr, "the detector's bin has the pad the application probes");
    if (out) {
      gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, ApplicationsProbe, &probed, nullptr);
      gst_object_unref(out);
    }
    // The launcher's tracker by itself, given what the mask leaves of each frame: the lower detection.
    auto alone = hm::tracking::NativeTracker::Create(kTuning);
    Expect(alone.ok(), "the tracker by itself is made");
    const std::vector<Proposal> left = {{kLowerBox.left, kLowerBox.top, kLowerBox.right, kLowerBox.bottom, .9f, 0, 0}};
    guint64 expected = 0;
    std::set<guint64> identities;
    // A run begins: what the tracker's bin counts goes into the run's record too, for its last line.
    hm::application::amd::run::Begin({});
    const auto play = [&](unsigned frames, const char* told) {
      for (unsigned number = 0; number < frames; ++number) {
        GstBuffer* buffer = gst_buffer_new();
        AddFrame(game, number, buffer);
        graph.ends.Forget();
        const GstFlowReturn flow = graph.ends.Push(buffer);
        Expect(flow == GST_FLOW_OK, std::string(told) + ": a frame passes the three: " + BusError(graph.pipeline));
        if (flow != GST_FLOW_OK || graph.ends.received.size() != 1)
          return;
        NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
        const auto tracks = (*alone)->Update(number, left);
        Expect(tracks.ok(), "the tracker by itself tracks the frame");
        if (!tracks.ok())
          return;
        std::set<guint64> ids, wanted;
        for (GList* node = frame->obj_meta_list; node; node = node->next) {
          const auto* object = static_cast<NvDsObjectMeta*>(node->data);
          ids.insert(object->object_id);
          Expect(
              object->unique_component_id == kComponent && object->rect_params.top == kLowerBox.top,
              std::string(told) + ": what is tracked is the detector's detection the mask left");
        }
        for (const auto& track : *tracks)
          wanted.insert(track.id);
        Expect(
            frame->num_obj_meta == tracks->size() && ids == wanted,
            std::string(told) + ": frame " + std::to_string(number) +
                " carries the tracks the tracker gives by itself: " + std::to_string(frame->num_obj_meta) + " and " +
                std::to_string(tracks->size()));
        expected += tracks->size();
        identities.insert(ids.begin(), ids.end());
      }
    };
    play(6, "from the start");
    Expect(expected > 0 && identities.size() == 1, "the one detection is one track over the frames");
    Expect(
        TrackObservations(tracker) == expected,
        "the bin has counted what its tracker passed on: " + std::to_string(TrackObservations(tracker)) + " of " +
            std::to_string(expected));
    Expect(probed.buffers == 6 && probed.snapshots == 6, "the application's probe finds each batch and its snapshot");

    // The two events a seek sends the bin's member: the tracker starts its stream again, and both go on.
    const guint64 before = expected;
    const std::set<guint64> first_stream = identities;
    graph.ends.events.clear();
    Expect(
        gst_element_send_event(tracker.tracker, gst_nvevent_new_pad_deleted(0)) &&
            gst_element_send_event(tracker.tracker, gst_nvevent_new_pad_added(0)),
        "the tracker's member takes the two events of a seek");
    Expect(
        graph.ends.events.size() == 2 && graph.ends.events[0] == static_cast<GstEventType>(GST_NVEVENT_PAD_DELETED) &&
            graph.ends.events[1] == static_cast<GstEventType>(GST_NVEVENT_PAD_ADDED),
        "and passes both on in their order");
    (*alone)->Reset();
    identities.clear();
    play(4, "after the two events");
    Expect(expected > before, "the tracker tracks again after them");
    bool anew = !identities.empty();
    for (const guint64 id : identities)
      anew = anew && !first_stream.count(id);
    Expect(anew, "under identities the first stream did not have");
    Expect(TrackObservations(tracker) == expected, "and the count goes on over both streams");
    counted = TrackObservations(tracker);
    // The run's last record says the same count: no picture reached a sink here, and the tracks were counted.
    const std::string last = Said(
        [] {
          hm::application::amd::run::EndOut();
          hm::application::amd::run::SayComplete(true);
        },
        stdout);
    Expect(
        last.find("HSTREAM_AMD_COMPLETE frames=0 track-observations=" + std::to_string(expected) + "\n") !=
            std::string::npos,
        "the run's record has the tracks the bin counted: " + last);
    Expect(BusError(graph.pipeline).empty(), "no element posted an error");
    Expect(ended == 0, "the three elements live while their pipeline does");
  }
  Expect(ended == 3, "and end with it: " + std::to_string(ended));
  Expect(counted > 0, "the run counted tracks");
}

// --- The border of what leaves the detector's bin -----------------------------------------------------

// An object's border as the SDK's detector element gives one, and as the writer of detections leaves it.
bool Bordered(const NvDsObjectMeta& object) {
  const NvOSD_RectParams& rect = object.rect_params;
  return rect.border_width == 3 && rect.border_color.red == 1 && rect.border_color.green == 0 &&
      rect.border_color.blue == 0 && rect.border_color.alpha == 1 && rect.has_bg_color == 0;
}
bool Bare(const NvDsObjectMeta& object) {
  const NvOSD_RectParams& rect = object.rect_params;
  return rect.border_width == 0 && rect.border_color.red == 0 && rect.border_color.green == 0 &&
      rect.border_color.blue == 0 && rect.border_color.alpha == 0 && rect.has_bg_color == 0;
}

void TestTheBorder(const Game& game) {
  Expect(GiveDetectionBorders(nullptr, 7) == 0, "without a batch nothing is given a border");
  GstBuffer* buffer = gst_buffer_new();
  NvDsFrameMeta* frame = AddFrame(game, 0, buffer);
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(buffer);
  const std::vector<Proposal> boxes = {kUpperBox, kLowerBox};
  Expect(hm::detection::AddPanoramaDetections(batch, 7, {}, boxes, true).ok(), "two detections of component 7");
  // Another component's object, with a border and a background of its own.
  NvDsObjectMeta* other = nvds_acquire_obj_meta_from_pool(batch);
  other->unique_component_id = 9;
  other->rect_params.border_width = 5;
  other->rect_params.border_color = NvOSD_ColorParams{0, 0, 1, 0.5};
  other->rect_params.has_bg_color = 1;
  other->rect_params.bg_color = NvOSD_ColorParams{0, 1, 0, 1};
  nvds_add_obj_meta_to_frame(frame, other, nullptr);
  const auto others_own = [&] {
    const NvOSD_RectParams& rect = other->rect_params;
    return rect.border_width == 5 && rect.border_color.blue == 1 && rect.border_color.alpha == 0.5 &&
        rect.border_color.red == 0 && rect.has_bg_color == 1 && rect.bg_color.green == 1;
  };
  const auto count = [&](bool (*is)(const NvDsObjectMeta&)) {
    int found = 0;
    for (GList* node = frame->obj_meta_list; node; node = node->next) {
      const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
      found += object->unique_component_id == 7 && is(*object);
    }
    return found;
  };
  Expect(count(Bare) == 2, "the writer of detections gives an object no border");
  Expect(
      GiveDetectionBorders(batch, 8) == 0 && count(Bare) == 2 && others_own(),
      "a component no object carries: nothing is given, and nothing changes");
  // One of the two has a background, as an object can that something marked before.
  for (GList* node = frame->obj_meta_list; node; node = node->next)
    if (static_cast<NvDsObjectMeta*>(node->data)->rect_params.top == 30)
      static_cast<NvDsObjectMeta*>(node->data)->rect_params.has_bg_color = 1;
  Expect(GiveDetectionBorders(batch, 7) == 2, "each object of the component is given a border");
  Expect(count(Bordered) == 2, "width 3, red and opaque, no background");
  Expect(others_own(), "another component's object keeps what it had");
  std::set<int> tops;
  for (GList* node = frame->obj_meta_list; node; node = node->next) {
    const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
    const NvOSD_RectParams& rect = object->rect_params;
    if (object->unique_component_id != 7)
      continue;
    tops.insert(static_cast<int>(rect.top));
    Expect(
        rect.left == 28 && rect.width == 8 && rect.height == 20 && object->confidence == .9f && object->class_id == 0 &&
            object->object_id == UNTRACKED_OBJECT_ID && rect.bg_color.alpha == 0,
        "a border changes nothing else of an object");
  }
  Expect(tops == std::set<int>{0, 30}, "the two detections are the two that were added");
  Expect(GiveDetectionBorders(batch, 7) == 2 && count(Bordered) == 2, "given again, the same");
  // On a frame the detector passed by, too: what stands there is the tracker's own.
  for (GList* node = frame->obj_meta_list; node; node = node->next)
    static_cast<NvDsObjectMeta*>(node->data)->rect_params.border_width = 0;
  frame->bInferDone = FALSE;
  Expect(
      count(Bordered) == 0 && GiveDetectionBorders(batch, 7) == 2 && count(Bordered) == 2,
      "an object of the component on a frame the detector passed by is given one as well");
  gst_buffer_unref(buffer);
}

// What leaves a detector's bin whose stand-in adds two detections as `component`: how many of them carry
// the border, and how many are as the writer left them. `section` is the component the bin's section
// names, or 0 for a section that names none. With `shared` a second reference to the buffer is held while
// it passes, so that nothing may write it. `probes` is how many probes the detector's own `src` pad has
// once its bin is built: the one that gives the border, or none.
struct Left {
  int bordered = -1, bare = -1, probes = -1;
};
Left LeavesTheDetectorsBin(const Game& game, const fs::path& directory, int section, int component, bool shared) {
  DetectorCase detector(directory);
  detector.config.unique_id = section;
  detector.config.is_unique_id_set = section != 0;
  const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    return NewStandInDetector([component](GstBuffer* buffer) {
      const std::vector<Proposal> boxes = {kUpperBox, kLowerBox};
      const absl::Status added =
          hm::detection::AddPanoramaDetections(gst_buffer_get_nvds_batch_meta(buffer), component, {}, boxes, true);
      Expect(added.ok(), "the stand-in adds its detections: " + added.ToString());
    });
  };
  NvDsPrimaryGieBin bin{};
  absl::Status status;
  Said([&] { status = BuildDetectorBin(&detector.config, make, &bin); });
  Expect(status.ok(), "the detector's bin is built: " + status.ToString());
  if (!status.ok())
    return {};
  int probes = -1;
  if (GstPad* pad = gst_element_get_static_pad(bin.primary_gie, "src")) {
    probes = static_cast<int>(GST_PAD(pad)->num_probes);
    gst_object_unref(pad);
  }
  Graph graph({bin.bin});
  Expect(graph.open, "the detector's bin plays: " + BusError(graph.pipeline));
  GstBuffer* buffer = gst_buffer_new();
  AddFrame(game, 0, buffer);
  GstBuffer* second = shared ? gst_buffer_ref(buffer) : nullptr;
  const GstFlowReturn flow = graph.ends.Push(buffer);
  Expect(flow == GST_FLOW_OK, "a frame passes the detector's bin: " + BusError(graph.pipeline));
  Left left;
  if (graph.ends.received.size() == 1) {
    GstBuffer* out = graph.ends.received.front();
    Expect(out == buffer, "the detector's bin passes the buffer it was given");
    Expect(
        static_cast<bool>(gst_buffer_is_writable(out)) == !shared,
        shared ? "a buffer with a second reference may not be written" : "a buffer with one reference may be written");
    left = {0, 0};
    for (GList* node = FrameOf(out)->obj_meta_list; node; node = node->next) {
      const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
      left.bordered += Bordered(*object);
      left.bare += Bare(*object);
    }
  }
  left.probes = probes;
  if (second)
    gst_buffer_unref(second);
  return left;
}

void TestTheBinsBorder(const Game& game, const fs::path& directory) {
  Left left = LeavesTheDetectorsBin(game, directory, 5, 5, false);
  Expect(left.bordered == 2 && left.bare == 0, "what leaves the detector's bin carries the detector's border");
  Expect(left.probes == 1, "its pad has the one probe that gives it: " + std::to_string(left.probes));
  left = LeavesTheDetectorsBin(game, directory, 5, 5, true);
  Expect(
      left.bordered == 2 && left.bare == 0,
      "in a buffer nothing may write, too: the border goes where the detector wrote the objects");
  left = LeavesTheDetectorsBin(game, directory, 5, 6, false);
  Expect(left.bordered == 0 && left.bare == 2, "an object of another component than the detector's gets none");
  left = LeavesTheDetectorsBin(game, directory, 0, 5, false);
  Expect(
      left.bordered == 0 && left.bare == 2,
      "an element that is no panorama detector, in a section that names no component: nothing is given");
  Expect(left.probes == 0, "and no probe is put on its pad: " + std::to_string(left.probes));
}

// What leaves the tracker's bin on a frame the detector passed by is the tracker's own object, and it
// carries the border too: the detector reads the first two of four frames, for a section of component 5.
void TestTheTrackersBorder(const Game& game, const fs::path& directory) {
  for (const int tracked : {5, 6}) {
    DetectorCase section(directory);
    section.config.unique_id = 5;
    const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
      return NewStandInDetector([](GstBuffer* buffer) {
        const std::vector<Proposal> boxes = {kLowerBox};
        const bool reads = FrameOf(buffer)->frame_num < 2;
        const absl::Status added = hm::detection::AddPanoramaDetections(
            gst_buffer_get_nvds_batch_meta(buffer), 5, {}, reads ? boxes : std::vector<Proposal>(), reads);
        Expect(added.ok(), "the stand-in reads two frames and passes the others by: " + added.ToString());
      });
    };
    auto config = std::make_unique<NvDsDsFieldMaskConfig>();
    MaskConfig(game, {{kRaise, "0"}, {kLower, "0"}}, config.get());
    NvDsTrackerConfig tracking{};
    NvDsPrimaryGieBin detector{};
    NvDsDsFieldMaskBin mask;
    NvDsTrackerBin tracker{};
    absl::Status first;
    Said([&] { first = BuildDetectorBin(&section.config, make, &detector); });
    const absl::Status second = BuildFieldMaskBin(config.get(), &mask);
    const absl::Status third = BuildTrackerBin(&tracking, kTuning, tracked, &tracker);
    Expect(first.ok() && second.ok() && third.ok(), "the three bins are built for a detector that passes frames by");
    if (!first.ok() || !second.ok() || !third.ok())
      return;
    Graph graph({detector.bin, mask.bin, tracker.bin});
    Expect(graph.open, "the three bins play for it: " + BusError(graph.pipeline));
    int own = 0, own_bordered = 0;
    for (unsigned number = 0; number < 4; ++number) {
      GstBuffer* buffer = gst_buffer_new();
      AddFrame(game, number, buffer);
      graph.ends.Forget();
      Expect(graph.ends.Push(buffer) == GST_FLOW_OK, "a frame passes: " + BusError(graph.pipeline));
      if (graph.ends.received.size() != 1)
        return;
      NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
      for (GList* node = frame->obj_meta_list; node; node = node->next) {
        const auto* object = static_cast<const NvDsObjectMeta*>(node->data);
        if (number < 2) {
          Expect(Bordered(*object), "the detected object leaves the tracker's bin with the detector's border");
          continue;
        }
        // The tracker's own: the marker it gives an object no detector found on this frame.
        Expect(object->confidence == -0.1f, "on a frame the detector passed by the object is the tracker's own");
        ++own;
        own_bordered += Bordered(*object);
      }
    }
    if (tracked == 5)
      Expect(
          own == 2 && own_bordered == 2,
          "the tracker's own objects leave its bin with the detector's border: " + std::to_string(own_bordered) +
              " of " + std::to_string(own));
    else
      Expect(own == 0, "a tracker of another component makes no object of its own for this detector's");
  }
}

// The tracker tracks the component its builder was given and passes another component's objects by.
void TestTheComponent(const Game& game, const fs::path& directory) {
  for (const int tracked : {kComponent, kComponent + 1}) {
    auto config = std::make_unique<NvDsDsFieldMaskConfig>();
    MaskConfig(game, {{kRaise, "0"}, {kLower, "0"}}, config.get());
    NvDsTrackerConfig tracking{};
    NvDsPrimaryGieBin detector{};
    NvDsDsFieldMaskBin mask;
    NvDsTrackerBin tracker{};
    const absl::Status first = StandInDetectorBin(directory, kComponent, {kUpperBox}, &detector);
    const absl::Status second = BuildFieldMaskBin(config.get(), &mask);
    const absl::Status third = BuildTrackerBin(&tracking, kTuning, tracked, &tracker);
    Expect(first.ok() && second.ok() && third.ok(), "the three bins are built for a component");
    if (!first.ok() || !second.ok() || !third.ok())
      return;
    Graph graph({detector.bin, mask.bin, tracker.bin});
    Expect(graph.open, "the three bins play for a component: " + BusError(graph.pipeline));
    bool every_frame_tracked = true, any_tracked = false;
    for (unsigned number = 0; number < 4; ++number) {
      GstBuffer* buffer = gst_buffer_new();
      AddFrame(game, number, buffer);
      graph.ends.Forget();
      Expect(graph.ends.Push(buffer) == GST_FLOW_OK, "a frame passes: " + BusError(graph.pipeline));
      if (graph.ends.received.size() != 1)
        return;
      NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
      Expect(frame->num_obj_meta == (tracked == kComponent && number == 0 ? 0u : 1u), "one object leaves, or none");
      for (GList* node = frame->obj_meta_list; node; node = node->next) {
        const bool is_tracked = static_cast<NvDsObjectMeta*>(node->data)->object_id != UNTRACKED_OBJECT_ID;
        any_tracked = any_tracked || is_tracked;
        every_frame_tracked = every_frame_tracked && is_tracked;
      }
    }
    if (tracked == kComponent)
      Expect(any_tracked && every_frame_tracked, "the detector's component is tracked: what leaves has an identity");
    else
      Expect(!any_tracked, "another component's detection is passed by: it leaves as the detector gave it");
    Expect(
        TrackObservations(tracker) == (tracked == kComponent ? 3u : 4u),
        "the count is of the objects that leave: " + std::to_string(TrackObservations(tracker)));
  }
}

void TestBuilt() {
  gboolean built = FALSE;
  std::string said = Said([&] { built = Built("create_tracking_bin", "the tracker's bin", absl::OkStatus()); });
  Expect(built == TRUE && said.empty(), "a bin that was built is TRUE and nothing is said: " + said);
  const absl::Status refusal =
      hm::application::amd::Unsupported("create_tracking_bin", "appearance reassociation (reid-enable)");
  said = Said([&] { built = Built("create_tracking_bin", "the tracker's bin", refusal); });
  Expect(
      built == FALSE && said == Words("create_tracking_bin", "appearance reassociation (reid-enable)") + "\n",
      "a refusal is FALSE and is said in its own words alone: " + said);
  said = Said([&] {
    built = Built(
        "create_tracking_bin", "the tracker's bin", absl::InvalidArgumentError("Primary detector ID must be positive"));
  });
  Expect(
      built == FALSE &&
          said ==
              "The AMD application could not make the tracker's bin (create_tracking_bin): INVALID_ARGUMENT: Primary "
              "detector ID must be positive\n",
      "another failure is FALSE and is said with the bin and the function: " + said);
  said = Said([&] {
    built = Built(
        "create_primary_gie_bin", "the detector's bin", absl::UnimplementedError("AMD Program supports FP32 or FP16"));
  });
  Expect(
      built == FALSE &&
          said ==
              "The AMD application could not make the detector's bin (create_primary_gie_bin): UNIMPLEMENTED: AMD "
              "Program supports FP32 or FP16\n",
      "what another part does not implement is not the application's refusal by name: " + said);
  said = Said([&] {
    built = Built(
        "create_primary_gie_bin",
        "the detector's bin",
        absl::InvalidArgumentError("The AMD application does not yet support being asked like this"));
  });
  Expect(
      built == FALSE &&
          said ==
              "The AMD application could not make the detector's bin (create_primary_gie_bin): INVALID_ARGUMENT: The "
              "AMD application does not yet support being asked like this\n",
      "the refusal's words under another status are not a refusal: " + said);
}
} // namespace

int main(int argc, char** argv) {
  // A registry of this program's own with nothing to scan.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path directory =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("program-bins-" + std::to_string(getpid()));
  fs::remove_all(directory);
  fs::create_directories(directory / "game");
  const std::string registry = (directory / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  // The saved-mask reader loads a mask for the calibration this names; the test's game has none pending.
  g_unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  gst_init(&argc, &argv);
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cout << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  const auto game = bins_test::MakeGame(fs::canonical(directory / "game"));
  Expect(game.ok(), "the test's game is made: " + game.status().ToString());
  TestTheDetectorsBin(directory);
  TestTheTrackersBin();
  TestBuilt();
  if (game.ok()) {
    TestTheMasksBin(*game);
    TestTheBorder(*game);
    TestTheBinsBorder(*game, directory);
    TestTheTrackersBorder(*game, directory);
    TestTheRatios(*game, directory);
    TestTheComponent(*game, directory);
    TestTheThreeInOneGraph(*game, directory);
  }
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  fs::remove_all(directory);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
