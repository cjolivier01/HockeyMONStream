#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>

#include <gstnvdsmeta.h>

#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/DetectionBenchmark.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

constexpr char kMaskBuilder[] = "create_dsfieldmask_bin";
// The name a tracker's count of the objects it has passed on is kept under, on the tracker.
constexpr char kTrackObservations[] = "hstream-amd-track-observations";
// The name a detector carries once its `src` pad has the probe that gives its objects their border: a
// kept detector is housed in a bin again with its pads, and with them the probe (PreparedDetector.h).
constexpr char kBordersGiven[] = "hstream-amd-detector-borders";
// How a refusal of the AMD application's begins (Refusal.h).
constexpr char kRefusal[] = "The AMD application does not yet support ";

absl::Status NothingHanded() {
  return absl::InvalidArgumentError("no configuration or no bin was handed to the builder");
}

// A new bin named `bin_name` that holds `element` alone, under `element_name`, and shows the element's
// pads `sink` and `src` as its own. The caller's reference to `element`, floating or not, is used up
// either way: the bin holds the element, or the reference is let go.
absl::StatusOr<GstElement*> BinAround(GstElement* element, const char* bin_name, const char* element_name) {
  if (g_object_is_floating(element))
    gst_object_ref_sink(element);
  GstElement* bin = gst_bin_new(bin_name);
  absl::Status built;
  if (!gst_object_set_name(GST_OBJECT(element), element_name) || !gst_bin_add(GST_BIN(bin), element))
    built = absl::InternalError(std::string("Cannot put ") + element_name + " into " + bin_name);
  for (const char* name : {"sink", "src"}) {
    if (!built.ok())
      break;
    const auto missing = [&] {
      return absl::InternalError(std::string(element_name) + " has no pad " + name + " for " + bin_name + " to show");
    };
    GstPad* pad = gst_element_get_static_pad(element, name);
    if (!pad) {
      built = missing();
      break;
    }
    if (!gst_element_add_pad(bin, gst_ghost_pad_new(name, pad)))
      built = missing();
    gst_object_unref(pad);
  }
  gst_object_unref(element);
  if (!built.ok()) {
    gst_object_unref(bin);
    return built;
  }
  return bin;
}

// Houses the element a maker made in its bin and writes the builder's struct: whole, and only where both
// succeed. What the maker refused is handed on, and so is a bin that could not be made around the
// element. `member` is the struct's own name for the element.
template <class Bin>
absl::Status House(
    const absl::StatusOr<GstElement*>& made,
    const char* bin_name,
    const char* element_name,
    Bin* bin,
    GstElement* Bin::* member) {
  if (!made.ok())
    return made.status();
  const auto around = BinAround(*made, bin_name, element_name);
  if (!around.ok())
    return around.status();
  *bin = Bin{};
  bin->bin = *around;
  bin->*member = *made;
  return absl::OkStatus();
}

// One of the mask's two ratios, as the number NVIDIA's element is given for the property: its text read
// as a double and narrowed. A number too small to hold is the nearest one that can be held, as there.
absl::StatusOr<float> Ratio(const hm::gst::PluginProperty& property) {
  const char* text = property.value.c_str();
  char* end = nullptr;
  const double value = std::strtod(text, &end);
  if (property.value.empty() || end != text + property.value.size() || !std::isfinite(value) ||
      std::abs(value) > std::numeric_limits<float>::max())
    return absl::InvalidArgumentError(
        "pipeline.ds-fieldmask.properties." + property.name + " is not a finite number: " + property.value);
  return static_cast<float>(value);
}

// Gives what leaves a detector, or a tracker, its border (GiveDetectionBorders); `data` is the detector's
// component.
GstPadProbeReturn GiveBorders(GstPad*, GstPadProbeInfo* info, gpointer data) {
  GiveDetectionBorders(gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info)), GPOINTER_TO_INT(data));
  return GST_PAD_PROBE_OK;
}

// Counts the objects on each buffer that leaves a tracker: for the bin, and for the run's record, whose
// last line says how many track observations the run had (RunRecord.h).
GstPadProbeReturn CountTracks(GstPad*, GstPadProbeInfo* info, gpointer data) {
  guint64 objects = 0;
  if (NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info)))
    for (GList* frame = batch->frame_meta_list; frame; frame = frame->next)
      objects += static_cast<NvDsFrameMeta*>(frame->data)->num_obj_meta;
  static_cast<std::atomic<guint64>*>(data)->fetch_add(objects, std::memory_order_relaxed);
  run::TrackObservations(objects);
  return GST_PAD_PROBE_OK;
}
} // namespace

guint GiveDetectionBorders(NvDsBatchMeta* batch, int component) {
  if (!batch)
    return 0;
  guint given = 0;
  nvds_acquire_meta_lock(batch);
  for (GList* frame = batch->frame_meta_list; frame; frame = frame->next)
    for (GList* node = static_cast<const NvDsFrameMeta*>(frame->data)->obj_meta_list; node; node = node->next) {
      auto* object = static_cast<NvDsObjectMeta*>(node->data);
      if (object->unique_component_id != component)
        continue;
      NvOSD_RectParams& rect = object->rect_params;
      rect.border_width = 3;
      rect.border_color = NvOSD_ColorParams{1, 0, 0, 1};
      rect.has_bg_color = 0;
      ++given;
    }
  nvds_release_meta_lock(batch);
  return given;
}

absl::Status BuildDetectorBin(const NvDsGieConfig* config, const DetectorMaker& make, NvDsPrimaryGieBin* bin) {
  if (!config || !bin)
    return NothingHanded();
  const auto request = DetectorRequestOfConfig(*config);
  if (!request.ok())
    return request.status();
  const absl::StatusOr<GstElement*> detector = DetectorFor(*request, make);
  if (detector.ok()) {
    // The component the detector's objects carry: the detector's own word, and for an element that is no
    // panorama detector the section's, where it names one. What leaves the detector is given its border
    // there, before the bin's pad: the mask and the tracker see it. The probe is the element's, once: a
    // kept detector that is housed again comes with it.
    std::optional<int> component = request->component;
    if (const auto model = hm::program::DescribePanoramaInfer(*detector); model.ok())
      component = model->component_id;
    GstPad* out = component && !g_object_get_data(G_OBJECT(*detector), kBordersGiven)
        ? gst_element_get_static_pad(*detector, "src")
        : nullptr;
    if (out) {
      gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, GiveBorders, GINT_TO_POINTER(*component), nullptr);
      g_object_set_data(G_OBJECT(*detector), kBordersGiven, GINT_TO_POINTER(1));
      gst_object_unref(out);
    }
    // A detection benchmark's launch counts what leaves its detector, once an element (DetectionBenchmark.h).
    if (component)
      benchmark::CountDetections(*detector, *component);
  }
  const absl::Status housed = House(detector, "primary_gie_bin", "primary_gie", bin, &NvDsPrimaryGieBin::primary_gie);
  // The kept detector stands in its bin, or the bin could not be made and the reference was let go: either
  // way it is no builder's any more (PreparedDetector.h). The pointer is only compared there.
  if (detector.ok())
    DetectorHoused(*detector);
  return housed;
}

absl::StatusOr<MaskRatios> MaskRatiosOf(const NvDsDsFieldMaskConfig& config) {
  std::optional<float> raise, lower;
  for (const hm::gst::PluginProperty& property : config.plugin_properties) {
    if (property.name == "require-existing-mask")
      continue;
    std::optional<float>* ratio = property.name == "raise-bbox-center-by-height-ratio" ? &raise
        : property.name == "lower-bbox-bottom-by-height-ratio"                         ? &lower
                                                                                       : nullptr;
    if (!ratio)
      return Unsupported(kMaskBuilder, ("the field mask's property " + property.name).c_str());
    const auto read = Ratio(property);
    if (!read.ok())
      return read.status();
    *ratio = *read;
  }
  if (!raise)
    return absl::InvalidArgumentError("pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio is not set");
  if (!lower)
    return absl::InvalidArgumentError("pipeline.ds-fieldmask.properties.lower-bbox-bottom-by-height-ratio is not set");
  return MaskRatios{*raise, *lower};
}

absl::Status BuildFieldMaskBin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin) {
  if (!config || !bin)
    return NothingHanded();
  const auto ratios = MaskRatiosOf(*config);
  if (!ratios.ok())
    return ratios.status();
  const fs::path mask(config->detection_mask_file);
  if (mask.empty())
    return absl::InvalidArgumentError("pipeline.ds-fieldmask.detection-mask names no rink mask");
  const fs::path game = mask.parent_path().parent_path();
  if (game.empty() || hm::game_storage::StatePath(game, "rink_mask_0.png") != mask)
    return absl::InvalidArgumentError(
        "pipeline.ds-fieldmask.detection-mask is not a game's saved rink mask: " + mask.string());
  return House(
      hm::program::CreateSavedFieldMask(
          game, ratios->raise_bbox_center_by_height_ratio, ratios->lower_bbox_bottom_by_height_ratio),
      "dsfieldmask_bin",
      "dsfieldmask0",
      bin,
      &NvDsDsFieldMaskBin::elem_dsfieldmask);
}

absl::Status BuildTrackerBin(
    const NvDsTrackerConfig* config,
    const hm::tracking::TrackerConfig& tuning,
    int component,
    NvDsTrackerBin* bin) {
  if (!config || !bin)
    return NothingHanded();
  // The tracker by the rule the start-up asks before the game is claimed (CalibrationLaunch.h): one
  // function for both.
  if (const absl::Status refused = TrackerRefused(*config); !refused.ok())
    return refused;
  const auto tracker = hm::program::CreatePanoramaTracker(tuning, component);
  if (tracker.ok()) {
    // The count of what the tracker passes on, kept on the tracker and freed with it.
    auto* observed = new std::atomic<guint64>(0);
    g_object_set_data_full(G_OBJECT(*tracker), kTrackObservations, observed, [](gpointer data) {
      delete static_cast<std::atomic<guint64>*>(data);
    });
    GstPad* out = gst_element_get_static_pad(*tracker, "src");
    // An object the tracker makes itself, on a frame the detector passed by, leaves the bin with the
    // border its class's detected objects have, as one leaves the SDK's tracker element.
    gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, GiveBorders, GINT_TO_POINTER(component), nullptr);
    gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, CountTracks, observed, nullptr);
    gst_object_unref(out);
  }
  return House(tracker, "tracking_bin", "tracking_tracker", bin, &NvDsTrackerBin::tracker);
}

guint64 TrackObservations(const NvDsTrackerBin& bin) {
  const gpointer observed = bin.tracker ? g_object_get_data(G_OBJECT(bin.tracker), kTrackObservations) : nullptr;
  return observed ? static_cast<std::atomic<guint64>*>(observed)->load(std::memory_order_relaxed) : 0;
}

gboolean Built(const char* function, const char* what, const absl::Status& status) {
  if (status.ok())
    return TRUE;
  const std::string words(status.message());
  const bool refusal = absl::IsUnimplemented(status) && words.rfind(kRefusal, 0) == 0;
  const std::string line = (refusal ? words
                                    : std::string("The AMD application could not make ") + what + " (" + function +
                                    "): " + status.ToString()) +
      "\n";
  std::fputs(line.c_str(), stderr);
  return FALSE;
}

} // namespace hm::application::amd
