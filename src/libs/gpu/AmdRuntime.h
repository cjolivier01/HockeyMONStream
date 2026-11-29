#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::gpu {

// Two private builds stand in for installed libraries on AMD. Both are chosen
// when the process starts, because the dynamic loader and the GStreamer
// registry read their search paths before main() can change them.
//
//  - The patched GStreamer VA library and plugin written by
//    scripts/build_amd_gstreamer.sh: linear DMA-BUF, descriptor ownership and
//    HEVC Main10 signalling.
//  - The MIGraphX core written by scripts/build_amd_migraphx.sh, which loads
//    its GPU module privately. Without it that module's LLVM symbols collide
//    with Mesa's in any process that also decodes or renders.

// Everything selection depends on, passed in so it can be tested without
// touching the process environment or the installed system.
struct AmdRuntimeQuery {
  // HSTREAM_AMD_VA_RUNTIME and HSTREAM_AMD_MIGRAPHX_RUNTIME. Empty when unset.
  std::string explicit_va;
  std::string explicit_migraphx;
  // The per-user HStream cache, ${XDG_CACHE_HOME:-$HOME/.cache}/hstream.
  // Empty when neither variable is set.
  std::filesystem::path cache_root;
  // VERSION_ID from os-release, for example "26.04".
  std::string os_version;
  // The GStreamer core this process loaded, "major.minor.micro".
  std::string gstreamer_core;
  // The MIGraphX core this process loaded, for example
  // /opt/rocm-6.4.1/lib/migraphx/lib/libmigraphx.so.2012000. Empty when the
  // program does not use MIGraphX; nothing is then selected for it.
  std::filesystem::path migraphx_core;
};

struct AmdRuntimeSelection {
  // Empty when the installed GStreamer VA plugin is used unchanged.
  std::filesystem::path va;
  // Empty when the installed MIGraphX core is used unchanged.
  std::filesystem::path migraphx;
  // The SDK the private core was built against; its libraries follow the core.
  std::filesystem::path migraphx_sdk;
  // Why a private runtime was not selected, for the startup log. A missing
  // VA runtime is always explained. A missing MIGraphX core is explained only
  // when one was found and rejected, because not every SDK needs one.
  std::vector<std::string> notes;
};

// An explicit prefix must be usable; an unusable one is an error, never a
// silent fallback. Otherwise the highest recipe revision in the cache that
// matches this system: for VA, gstva-<release>-r<N> built for the running
// GStreamer core; for MIGraphX, migraphx-core-r<N> built against the SDK the
// loaded core comes from and containing that same library.
absl::StatusOr<AmdRuntimeSelection> FindAmdRuntime(const AmdRuntimeQuery& query);

// Puts the selected runtimes first on LD_LIBRARY_PATH and GST_PLUGIN_PATH_1_0
// and re-executes the program once. Returns when no re-execution is needed:
// this is the re-executed process, the caller already launched through the
// runtimes' own `run` scripts, or nothing was selected.
absl::Status ApplyAmdRuntime(const AmdRuntimeSelection& selection, char** argv);

// Selects for this process and applies. Call first in main(), before any
// thread exists. `notes` receives AmdRuntimeSelection::notes.
absl::Status UseAmdRuntime(char** argv, std::vector<std::string>* notes);

} // namespace hm::gpu
