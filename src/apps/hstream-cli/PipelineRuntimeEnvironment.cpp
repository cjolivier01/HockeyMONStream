#include "PipelineRuntimeEnvironment.h"

#include <cstdlib>
#include <system_error>

bool hm::pipeline_internal::configure_streammux_runtime_environment() {
  const char* configured = std::getenv("USE_NEW_NVSTREAMMUX");
  if (configured && *configured)
    return true;

  // DeepStream 9.1's legacy mux rejects the native 8K source caps used by
  // stitching. Preserve a nonempty caller override for older releases and
  // diagnostics, but make every direct hstream-cli launch safe by default.
  return ::setenv("USE_NEW_NVSTREAMMUX", "yes", /*overwrite=*/1) == 0;
}

std::filesystem::path hm::pipeline_internal::select_registry_directory(const std::filesystem::path& cache_root) {
  namespace fs = std::filesystem;
  const fs::path own = cache_root / "gstreamer-1.0";
  const char* named = std::getenv("HSTREAM_GST_REGISTRY_DIR");
  if (!named || !*named)
    return own;
  const fs::path directory(named);
  if (!directory.is_absolute())
    return own;
  std::error_code error;
  fs::create_directories(directory, error);
  if (error || !fs::is_directory(directory, error) || error)
    return own;
  return directory;
}
