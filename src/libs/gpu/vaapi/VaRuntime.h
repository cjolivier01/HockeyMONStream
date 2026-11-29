#pragma once

#include <filesystem>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::gpu {

// Everything selection depends on, passed in so it can be tested without
// touching the process environment or the installed system.
struct VaRuntimeQuery {
  // HSTREAM_AMD_VA_RUNTIME. Empty when unset.
  std::string explicit_prefix;
  // The per-user HStream cache, ${XDG_CACHE_HOME:-$HOME/.cache}/hstream.
  // Empty when neither variable is set.
  std::filesystem::path cache_root;
  // VERSION_ID from os-release, for example "26.04".
  std::string os_version;
  // The GStreamer core this process loaded, "major.minor.micro".
  std::string gstreamer_core;
};

struct VaRuntimeSelection {
  // Empty when the installed GStreamer VA plugin is used unchanged.
  std::filesystem::path prefix;
  // Why no private runtime was selected. Empty when one was.
  std::string note;
};

// Selects the private GStreamer VA build written by
// scripts/build_amd_gstreamer.sh. An explicit prefix must be usable; an
// unusable one is an error, never a silent fallback. Otherwise the highest
// recipe revision under the cache for this OS release that was built against
// the running GStreamer core.
absl::StatusOr<VaRuntimeSelection> FindVaRuntime(const VaRuntimeQuery& query);

// Makes the private VA runtime the one this process uses. The dynamic loader
// and the GStreamer registry read their search paths before main() can change
// them, so this prepends the runtime to LD_LIBRARY_PATH and
// GST_PLUGIN_PATH_1_0 and re-executes the program once. It returns when no
// re-execution is needed: the runtime is already active, the caller already
// supplied it, or none is installed. `note` then says why none was selected.
// Call first in main(), before any thread exists.
absl::Status UseVaRuntime(char** argv, std::string* note);

} // namespace hm::gpu
