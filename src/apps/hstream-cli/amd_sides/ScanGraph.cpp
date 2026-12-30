// The player scan's graph for AMD (ScanGraph.h).
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"

#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>
#include <utility>

#include "hstream/src/libs/program/ProgramDetectorSettings.h"
#include "src/apps/hstream-cli/PlayerFrameDetectorIdentity.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/deepstream_app.h"
#include "yaml-cpp/yaml.h"

namespace hm::application::amd::scan {
namespace {
namespace fs = std::filesystem;

// One of the mask's two ratios, as the number NVIDIA's element is given for the property: its text read
// as a double and narrowed. A number too small to hold is the nearest one that can be held, as there.
// The builder's own reading (ProgramBins.cpp), which amd_scan_text_test holds this to.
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

// What the scan says of the launch's detector, each a copy.
struct Detector {
  fs::path inference_file;
  std::string inference_text;
  hm::program::PanoramaInferModel model;
  fs::path labels;
  std::string settings;
};

// The detector of a context whose pipeline is built: its section as the builder of its bin read it, the
// inference file's text as it stands now, the housed element's word on what it runs, and the label file
// the inference file names, resolved as the detector's own start resolves it.
absl::StatusOr<Detector> DetectorOf(const NvDsGieConfig& config, GstElement* element, const ModelOf& model) {
  // The scan samples by its gate: the detector is on, and reads every picture it is given.
  const absl::Status every_picture =
      hm::pipeline::PlayerFrameScanError("requires the panorama's detector with interval zero");
  if (!config.enable)
    return every_picture;
  const auto request = DetectorRequestOfConfig(config);
  if (!request.ok())
    return request.status();
  if (!request->interval || *request->interval != 0)
    return every_picture;
  if (!element)
    return hm::pipeline::PlayerFrameScanError("analysis graph is missing inference, rink mask or stitching");
  const auto runs = model(element);
  if (!runs.ok())
    return runs.status();
  if (runs->program_key.empty())
    return absl::FailedPreconditionError(kScanNeedsTheModelCache);
  Detector detector;
  detector.inference_file = request->inference_file;
  detector.model = *runs;
  detector.settings = DetectorSettings(request->tiling);
  std::ifstream input(detector.inference_file, std::ios::binary);
  detector.inference_text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  if (!input.is_open() || input.bad())
    return absl::NotFoundError("The detector's inference file " + detector.inference_file.string() + " cannot be read");
  try {
    const YAML::Node inference = YAML::Load(detector.inference_text);
    if (const auto file = inference["property"]["labelfile-path"]; file && !file.IsNull())
      detector.labels =
          hm::program::ResolveDetectorAssetPath(file.as<std::string>(), detector.inference_file.parent_path());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("AMD player frame scan: ") + error.what());
  }
  return detector;
}

class Graph final : public hm::pipeline::PlayerFrameScanGraph {
 public:
  Graph(AppCtx* app, const ModelOf& model)
      : app_(app),
        rotation_(app->config.hmsticher_config.post_stitch_rotate_degrees),
        detector_(DetectorOf(
            app->config.primary_gie_config,
            app->pipeline.common_elements.primary_gie_bin.primary_gie,
            model)),
        ratios_(MaskRatiosOf(app->config.dsfieldmask_config)) {}

  double RotationDegrees() const override {
    return rotation_;
  }

  absl::StatusOr<std::string> DetectorModelIdentity() const override {
    if (!detector_.ok())
      return detector_.status();
    return hm::pipeline::PlayerFrameMigraphxModelIdentity(
        detector_->inference_file,
        detector_->inference_text,
        static_cast<uint32_t>(detector_->model.component_id),
        detector_->model.onnx,
        detector_->labels,
        detector_->settings);
  }

  absl::StatusOr<std::string> DetectorRuntimeIdentity() override {
    if (!detector_.ok())
      return detector_.status();
    return hm::pipeline::PlayerFrameMigraphxRuntimeIdentity(detector_->model.program_key);
  }

  int DetectorComponentId() const override {
    return detector_.ok() ? detector_->model.component_id : 0;
  }

  absl::StatusOr<Elements> Describe() override {
    GstElement* const pipeline = app_->pipeline.pipeline;
    GstElement* const detectors_bin = app_->pipeline.common_elements.primary_gie_bin.bin;
    GstElement* const detector = app_->pipeline.common_elements.primary_gie_bin.primary_gie;
    GstElement* const fieldmask = app_->pipeline.dsfieldmask_bin.bin;
    GstElement* const stitcher = app_->pipeline.hmstitcher_bin.elem_hmstitcher;
    if (!pipeline || !detectors_bin || !detector || !fieldmask || !stitcher)
      return hm::pipeline::PlayerFrameScanError("analysis graph is missing inference, rink mask or stitching");
    if (!ratios_.ok())
      return ratios_.status();
    guint width = 0;
    g_object_get(stitcher, "max-output-width", &width, nullptr);
    // The pairs the gate drops are counted from here on, at the bin's own pads: the gate is put at the
    // element's pad behind them.
    if (const auto counted = GatedPairs::Begin(detectors_bin); !counted.ok())
      return counted.status();
    return Elements{
        pipeline,
        detector,
        fieldmask,
        width,
        ratios_->raise_bbox_center_by_height_ratio,
        ratios_->lower_bbox_bottom_by_height_ratio,
        // The reader of a saved rink mask has no other mode.
        true};
  }

 private:
  AppCtx* const app_; // Read by Describe alone, while the graph stands.
  const double rotation_;
  const absl::StatusOr<Detector> detector_;
  const absl::StatusOr<MaskRatios> ratios_;
};
} // namespace

std::string DetectorSettings(const std::optional<hm::detection::TileInferenceSettings>& tiling) {
  std::ostringstream detector_settings;
  detector_settings << std::setprecision(17) << "tiling=";
  if (tiling)
    detector_settings << "overlap:" << tiling->overlap << ",merge-iou:" << tiling->merge_iou;
  else
    detector_settings << "off";
  return detector_settings.str();
}

absl::StatusOr<MaskRatios> MaskRatiosOf(const NvDsDsFieldMaskConfig& config) {
  std::optional<float> raise, lower;
  for (const hm::gst::PluginProperty& property : config.plugin_properties) {
    std::optional<float>* ratio = property.name == "raise-bbox-center-by-height-ratio" ? &raise
        : property.name == "lower-bbox-bottom-by-height-ratio"                         ? &lower
                                                                                       : nullptr;
    if (!ratio)
      continue;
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

std::shared_ptr<hm::pipeline::PlayerFrameScanGraph> GraphOf(AppCtx* app, const ModelOf& model) {
  return app ? std::make_shared<Graph>(app, model) : nullptr;
}

} // namespace hm::application::amd::scan
