// The player scan's graph for AMD (ScanGraph.h).
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <utility>

#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"
#include "src/apps/hstream-cli/PlayerFrameDetectorIdentity.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/deepstream_app.h"
#include "yaml-cpp/yaml.h"

namespace hm::application::amd::scan {
namespace {
namespace fs = std::filesystem;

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

// The stitcher's rotation as the scan says it: the angle the stitcher is given. The application holds the
// launch's rotation as a float and gives its stitcher that float written at six significant digits
// (apps-common/HmStitcherRotation.h); the angle is the number that text names, and not the float, which for
// 17.3 is 17.299999. The start-up opens a launch only at an angle six digits hold (TurnedLaunch.h,
// AngleNotNamed), so the number is the one the launch's settings resolve, which is what the AMD launcher's
// scan says and gives its stitcher (unit 31h). A nought is the number 0.0 also where it was written -0.0,
// as the launcher's resolver reads one (program/CalibrationGraphSettings.cpp): the section keeps the sign
// its parser read, and the scan's report prints what it is told.
double RotationOf(float degrees) {
  return degrees == 0 ? 0.0 : hm::gst::HmStitcherRotationGiven(degrees);
}

class Graph final : public hm::pipeline::PlayerFrameScanGraph {
 public:
  Graph(AppCtx* app, const ModelOf& model)
      : app_(app),
        rotation_(RotationOf(app->config.hmsticher_config.post_stitch_rotate_degrees)),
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

std::shared_ptr<hm::pipeline::PlayerFrameScanGraph> GraphOf(AppCtx* app, const ModelOf& model) {
  return app ? std::make_shared<Graph>(app, model) : nullptr;
}

} // namespace hm::application::amd::scan
