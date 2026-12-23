#pragma once

#include <gst/gst.h>

#include "hstream/src/libs/gpu/migraphx/MigraphxCacheConfig.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"

namespace hm::program {

// Compiles the selected model on the control thread, before graph playback.
// The element takes ownership of the model and its HIP stream.
absl::StatusOr<GstElement*> CreatePanoramaInfer(
    const std::filesystem::path& inference_file,
    const YAML::Node& inference,
    int device,
    size_t maximum_io_bytes,
    std::optional<gpu::MigraphxCacheConfig> cache,
    std::optional<detection::TileInferenceSettings> tiling,
    const std::function<bool()>& cancelled);

// What a prepared element detects with, for a caller that records it.
struct PanoramaInferModel {
  // The ONNX model the inference configuration resolved to.
  std::filesystem::path onnx;
  // The primary detector's component: its objects carry this ID.
  int component_id;
  // The compiled program's key in the model cache, which names the parsed
  // model with its weights, the precision, the GPU and the loaded runtime.
  // Empty where the launch compiled without a cache.
  std::string program_key;
};
// Fails for an element CreatePanoramaInfer did not make.
absl::StatusOr<PanoramaInferModel> DescribePanoramaInfer(GstElement* infer);

} // namespace hm::program
