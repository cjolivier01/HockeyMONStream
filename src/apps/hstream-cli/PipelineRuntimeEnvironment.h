#pragma once

#include <filesystem>

namespace hm::pipeline_internal {

// DeepStream selects the legacy or replacement nvstreammux implementation
// from this process environment before constructing the pipeline.
bool configure_streammux_runtime_environment();

// The directory that holds this launch's GStreamer registry: `gstreamer-1.0`
// under the launch's runtime cache, unless the launcher names another one in
// HSTREAM_GST_REGISTRY_DIR. A launcher that gives each run a private runtime
// cache names the registry directory its other launches keep, because a new
// registry means a scan of every plugin. GStreamer checks each entry it reads
// against the plugin file it describes, so the named directory is trusted only
// as far as it exists: one that is not absolute, or that neither exists nor
// can be created, is ignored and the launch keeps its own.
std::filesystem::path select_registry_directory(const std::filesystem::path& cache_root);

} // namespace hm::pipeline_internal
