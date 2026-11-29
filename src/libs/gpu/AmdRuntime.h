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

// The libraries the loader actually mapped. A directory being on a search
// path does not say which copy won; these do. When a library is mapped more
// than once, this is the first, the one symbol lookup uses. Each is empty when
// the program has not loaded that library.
struct AmdLoadedLibraries {
  // libgstva-1.0.so.0.
  std::filesystem::path gstva;
  // libmigraphx_c.so.N. Always the SDK's: a private core replaces one library.
  std::filesystem::path migraphx_api;
  // libmigraphx.so or libmigraphx.so.N, from the SDK or from a private core.
  std::filesystem::path migraphx_core;
};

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
  // LD_LIBRARY_PATH. A library the program has not mapped yet is found through
  // it later, when a plugin loads.
  std::string library_path;
  AmdLoadedLibraries loaded;
};

struct AmdRuntimeSelection {
  // Empty when the installed GStreamer VA plugin is used unchanged.
  std::filesystem::path va;
  // `va`'s library is the one in effect: the one the loader mapped, or for a
  // program that has not mapped it yet, the first one LD_LIBRARY_PATH provides.
  bool va_in_use{false};
  // Empty when the installed MIGraphX core is used unchanged.
  std::filesystem::path migraphx;
  // The SDK the private core was built against; its libraries follow the core.
  std::filesystem::path migraphx_sdk;
  // The loaded MIGraphX core is `migraphx`'s own file.
  bool migraphx_in_use{false};
  // Why a private runtime was not selected, for the startup log. A missing VA
  // runtime is always explained. A missing MIGraphX core is explained only
  // when candidates exist and none is usable, because not every SDK needs one.
  std::vector<std::string> notes;
};

// Each runtime is taken from the first of these that applies:
//  1. The explicit prefix. It must be usable; an unusable one is an error,
//     never a silent fallback.
//  2. A private runtime that is already in effect, when it is usable. The
//     caller started through its `run` script or exported its paths, and that
//     choice is kept wherever the prefix is, in the cache or not.
//  3. The highest recipe revision in the cache that is usable.
// Usable means:
//  - VA: built for the running GStreamer core. In the cache its name is
//    gstva-<release>-r<N>.
//  - MIGraphX: containing the core library this process loads, built against
//    the SDK the process loaded MIGraphX's API from, and recording the hash of
//    the SDK core it was built from. That hash is checked against the core the
//    SDK provides now, not against a recorded path: a path and a file name
//    survive the SDK being replaced in place, or its symlink moving to another
//    build, and a stale file can outlive both. In the cache its name is
//    migraphx-core-r<N>.
// A program that does not load MIGraphX never gets a core. A private runtime
// that is in effect, cannot be used and has nothing above to replace it is an
// error: its library is mapped, or will be, so selecting nothing would not fall
// back to the installed one.
absl::StatusOr<AmdRuntimeSelection> FindAmdRuntime(const AmdRuntimeQuery& query);

// Makes the selected runtimes the ones the loader and GStreamer choose: moves
// them to the front of LD_LIBRARY_PATH and of the plugin path GStreamer reads,
// and re-executes the program once. Returns when nothing needs to change.
// After the re-execution it checks the result and fails if a selected runtime
// still lost, rather than letting the pipeline fail later for no stated reason.
// On failure the environment is left as it was found, except that a
// re-execution marker inherited from another process is always removed.
absl::Status ApplyAmdRuntime(const AmdRuntimeSelection& selection, char** argv);

// What this process loaded, from the dynamic loader's own list.
AmdLoadedLibraries LoadedAmdLibraries();

// Selects for this process and applies. Call first in main(), before any
// thread exists. `notes` receives AmdRuntimeSelection::notes.
absl::Status UseAmdRuntime(char** argv, std::vector<std::string>* notes);

} // namespace hm::gpu
