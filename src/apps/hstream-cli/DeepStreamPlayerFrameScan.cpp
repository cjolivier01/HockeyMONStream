#include "DeepStreamPlayerFrameScan.h"

#include "PlayerFrameDetectorIdentity.h"
#include "deepstream_app.h"

namespace hm::pipeline {
namespace {
namespace fs = std::filesystem;

class Graph final : public PlayerFrameScanGraph {
 public:
  explicit Graph(AppCtx* app) : app_(app) {}

  double RotationDegrees() const override {
    return app_->config.hmsticher_config.post_stitch_rotate_degrees;
  }

  absl::StatusOr<std::string> DetectorModelIdentity() const override {
    const NvDsGieConfig& config = app_->config.primary_gie_config;
    if (!config.enable || !config.config_file_path || config.plugin_type != NV_DS_GIE_PLUGIN_INFER || config.interval)
      return PlayerFrameScanError("requires the ordinary nvinfer primary detector with interval zero");
    return PlayerFrameDetectorModelIdentity(
        config.config_file_path,
        config.unique_id,
        config.model_engine_file_path ? fs::path(config.model_engine_file_path) : fs::path{});
  }

  absl::StatusOr<std::string> DetectorRuntimeIdentity() override {
    // Engine construction during preroll is expected. Read the engine nvinfer
    // actually loaded while the graph is there, then hash these same bytes
    // again at shutdown, by the path kept here.
    if (engine_path_.empty()) {
      gchar* engine = nullptr;
      g_object_get(app_->pipeline.common_elements.primary_gie_bin.primary_gie, "model-engine-file", &engine, nullptr);
      if (engine)
        engine_path_ = engine;
      g_free(engine);
    }
    return PlayerFrameDetectorRuntimeIdentity(app_->config.primary_gie_config.config_file_path, engine_path_);
  }

  int DetectorComponentId() const override {
    return static_cast<int>(app_->config.primary_gie_config.unique_id);
  }

  absl::StatusOr<Elements> Describe() override {
    auto* detector = app_->pipeline.common_elements.primary_gie_bin.bin;
    auto* fieldmask = app_->pipeline.dsfieldmask_bin.bin;
    auto* filter = app_->pipeline.dsfieldmask_bin.elem_dsfieldmask;
    auto* stitcher = app_->pipeline.hmstitcher_bin.elem_hmstitcher;
    if (!detector || !fieldmask || !filter || !stitcher)
      return PlayerFrameScanError("analysis graph is missing inference, rink mask or stitching");
    guint width = 0;
    g_object_get(stitcher, "max-output-width", &width, nullptr);
    gfloat raise = 0, lower = 0;
    gboolean strict = FALSE;
    g_object_get(
        filter,
        "raise-bbox-center-by-height-ratio",
        &raise,
        "lower-bbox-bottom-by-height-ratio",
        &lower,
        "require-existing-mask",
        &strict,
        nullptr);
    return Elements{app_->pipeline.pipeline, detector, fieldmask, width, raise, lower, strict != FALSE};
  }

 private:
  AppCtx* app_;
  fs::path engine_path_;
};
} // namespace

std::shared_ptr<PlayerFrameScanGraph> DeepStreamPlayerFrameScanGraph(AppCtx* app) {
  return app ? std::make_shared<Graph>(app) : nullptr;
}

} // namespace hm::pipeline
