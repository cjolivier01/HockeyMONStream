// NVIDIA's side of ModelPreparation.h but for the low-memory profile's detector, which is
// DeepStreamLowMemoryDetector.cpp, and the detection benchmark's record, which is
// DeepStreamDetectionBenchmark.cpp: TensorRT engines through the per-user model cache, the player
// models through the native builder, the INT8 frame sampler, and the check of nvinfer's own
// preprocessing on a detector's device.
//
// What a launch's preparation does, in order. The inference sections of the pipeline document
// (primary-gie, secondary-gie*) are prepared first: each enabled one gets its model staged in the
// cache under a name that carries the device's, a runtime inference file beside it, and the cache's
// lock, which is kept until ReleasePreparedModels: DeepStream writes an engine while nvinfer
// initialises. Then the player analytics' and the tracker's appearance models are fetched and
// built. An error of the first ends the call before the second.
#include "ModelPreparation.h"

#include <glib.h>

#include "Int8FrameSampler.h"
#include "PlayerModelCache.h"
#include "TensorRtModelCache.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"

namespace hm::application {

absl::Status PrepareModels(
    YAML::Node pipeline,
    const std::filesystem::path& config_directory,
    const ModelPreparation& preparation) {
  preparation.announce("Preparing TensorRT models and engine caches");
  hm::pipeline::TensorRtModelCacheOptions detector_options;
  detector_options.cancelled = preparation.cancelled;
  detector_options.progress = [](const std::string& message) { g_print("%s\n", message.c_str()); };
  HM_RETURN_IF_ERROR(
      hm::pipeline::PrepareTensorRtModelCache(
          pipeline, config_directory, hm::inference::TensorRtGpuName, detector_options));
  hm::pipeline::PlayerModelCacheOptions options;
  options.recorded_tracks = preparation.recorded_tracks;
  options.cancelled = preparation.cancelled;
  options.progress = [&preparation](const std::string& message) {
    if (g_getenv("HSTREAM_UI_PARENT_PID"))
      preparation.announce(message.c_str());
    else
      g_print("Player models: %s\n", message.c_str());
  };
  HM_RETURN_IF_ERROR(hm::pipeline::PreparePlayerModelCache(pipeline, config_directory, options));
  return absl::OkStatus();
}

void ReleasePreparedModels() {
  hm::pipeline::ReleaseTensorRtModelCacheLocks();
}

absl::Status CheckDetectorDevice(const _AppCtx& app, std::set<unsigned>& checked) {
  auto* detector = app.pipeline.common_elements.primary_gie_bin.primary_gie;
  if (!detector || app.config.primary_gie_config.plugin_type != NV_DS_GIE_PLUGIN_INFER)
    return absl::OkStatus();
  guint gpu_id{};
  gboolean tensor_input{};
  g_object_get(detector, "gpu-id", &gpu_id, "input-tensor-meta", &tensor_input, nullptr);
  if (!tensor_input && !checked.count(gpu_id)) {
    HM_RETURN_IF_ERROR(hm::pipeline::CheckDetectorPreprocessing(gpu_id));
    checked.insert(gpu_id);
  }
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<FrameSampler>> CreateFrameSampler(
    _AppCtx* app,
    const std::filesystem::path& game,
    const std::filesystem::path& output,
    uint64_t duration_ns,
    size_t count,
    int width,
    int height) {
  return hm::pipeline::Int8FrameSampler::Create(app, game, output, duration_ns, count, width, height);
}

absl::Status VerifyFrameSamples(const std::filesystem::path& directory) {
  return hm::pipeline::Int8FrameSampler::Verify(directory);
}

} // namespace hm::application
