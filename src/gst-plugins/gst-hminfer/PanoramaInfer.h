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

} // namespace hm::program
