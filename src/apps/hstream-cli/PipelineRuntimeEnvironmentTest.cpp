#include "PipelineRuntimeEnvironment.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <unistd.h>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}

bool environment_equals(const char* expected) {
  const char* value = std::getenv("USE_NEW_NVSTREAMMUX");
  return value && std::strcmp(value, expected) == 0;
}

bool registry_directory_selection() {
  namespace fs = std::filesystem;
  using hm::pipeline_internal::select_registry_directory;
  char pattern[] = "/tmp/pipeline-runtime-environment-XXXXXX";
  const char* created = ::mkdtemp(pattern);
  if (!expect(created != nullptr, "Cannot create a scratch directory"))
    return false;
  const fs::path root(created);
  const fs::path run = root / "run/runtime";
  const fs::path own = run / "gstreamer-1.0";
  const fs::path shared = root / "user/gstreamer-1.0";
  bool ok = true;

  ::unsetenv("HSTREAM_GST_REGISTRY_DIR");
  ok &= expect(select_registry_directory(run) == own, "A launch without a named directory keeps its own registry");
  ok &= expect(!fs::exists(own), "Selecting the launch's own registry directory must not create it");

  ::setenv("HSTREAM_GST_REGISTRY_DIR", "", /*overwrite=*/1);
  ok &= expect(select_registry_directory(run) == own, "An empty name keeps the launch's own registry");

  ::setenv("HSTREAM_GST_REGISTRY_DIR", shared.c_str(), /*overwrite=*/1);
  ok &= expect(select_registry_directory(run) == shared, "A named directory that can be created is used");
  ok &= expect(fs::is_directory(shared), "The named directory is created when it is missing");
  ok &= expect(select_registry_directory(run) == shared, "A named directory that exists is used");

  ::setenv("HSTREAM_GST_REGISTRY_DIR", "user/gstreamer-1.0", /*overwrite=*/1);
  ok &= expect(select_registry_directory(run) == own, "A relative name is ignored");

  // A name that cannot be a directory is ignored: the launch scans into its own registry.
  const fs::path file = root / "file";
  std::ofstream(file) << "not a directory\n";
  ::setenv("HSTREAM_GST_REGISTRY_DIR", file.c_str(), /*overwrite=*/1);
  ok &= expect(select_registry_directory(run) == own, "A name that is a file is ignored");
  ::setenv("HSTREAM_GST_REGISTRY_DIR", (file / "gstreamer-1.0").c_str(), /*overwrite=*/1);
  ok &= expect(select_registry_directory(run) == own, "A name below a file is ignored");

  ::unsetenv("HSTREAM_GST_REGISTRY_DIR");
  std::error_code error;
  fs::remove_all(root, error);
  return ok;
}

} // namespace

int main() {
  bool ok = true;

  ::unsetenv("USE_NEW_NVSTREAMMUX");
  ok &=
      expect(hm::pipeline_internal::configure_streammux_runtime_environment(), "Default streammux setup must succeed");
  ok &= expect(environment_equals("yes"), "An unset streammux selection must default to the replacement mux");

  ::setenv("USE_NEW_NVSTREAMMUX", "no", /*overwrite=*/1);
  ok &=
      expect(hm::pipeline_internal::configure_streammux_runtime_environment(), "Explicit streammux setup must succeed");
  ok &= expect(environment_equals("no"), "An explicit legacy-mux override must be preserved");

  ::setenv("USE_NEW_NVSTREAMMUX", "", /*overwrite=*/1);
  ok &= expect(hm::pipeline_internal::configure_streammux_runtime_environment(), "Empty streammux setup must succeed");
  ok &= expect(environment_equals("yes"), "An empty streammux selection must use the replacement mux");

  ok &= registry_directory_selection();

  return ok ? 0 : 1;
}
