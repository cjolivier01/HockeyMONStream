#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::gpu {

// Two private builds stand in for installed libraries on AMD. Both are chosen
// when the process starts, because the dynamic loader reads its search path
// before main() and never again. The plugin path GStreamer reads at
// initialisation is set in the same step.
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
  // it later, when a plugin loads. Read as the loader reads it: colons and
  // semicolons separate entries, and an entry with a $ token is unknowable.
  std::string library_path;
  AmdLoadedLibraries loaded;
};

struct AmdRuntimeSelection {
  // Empty when no private VA runtime is selected. The process then runs with
  // whatever VA library and plugin its environment already provides.
  std::filesystem::path va;
  // `va`'s library is the one in effect: the one the loader mapped, or for a
  // program that has not mapped it yet, the first one LD_LIBRARY_PATH provides.
  bool va_in_use{false};
  // Empty when no private MIGraphX core is selected.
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
//     choice is kept wherever the prefix is, in the cache or not. A private
//     runtime is recognised by the build-info.txt its recipe wrote; a prefix
//     without one is treated like any other directory.
//  3. The highest recipe revision in the cache that is usable.
// Usable means:
//  - VA: built for the running GStreamer core. In the cache its name is
//    gstva-<release>-r<N>.
//  - MIGraphX: containing the core library this process loads, built against
//    the SDK whose own API library the process loaded, and recording the hash
//    of the SDK core it was built from. That hash is checked against the core
//    the SDK provides now, found beside its API library, not against a
//    recorded path or the loaded core: a path and a file name survive the SDK
//    being replaced in place, or its symlink moving to another build, and a
//    stale file can outlive both. In the cache its name is migraphx-core-r<N>.
// Files and directories are compared by identity, never by path text.
// A program that does not load MIGraphX never gets a core. A private runtime
// that is in effect, cannot be used and has nothing above to replace it is an
// error: its library is mapped, or will be, so selecting nothing would not fall
// back to the installed one.
absl::StatusOr<AmdRuntimeSelection> FindAmdRuntime(const AmdRuntimeQuery& query);

// What this process loaded, from the dynamic loader's own list.
AmdLoadedLibraries LoadedAmdLibraries();

// Selects for `query` and makes the result the one the loader and GStreamer
// choose: moves the runtimes to the front of LD_LIBRARY_PATH and of the plugin
// path GStreamer reads, and re-executes the program once. Returns when nothing
// needs to change. After the re-execution it checks the result and fails if a
// selected runtime still lost, rather than letting the pipeline fail later for
// no stated reason. On failure the environment is left as it was found, except
// that the re-execution marker is always removed. `notes` receives
// AmdRuntimeSelection::notes.
absl::Status ApplyAmdRuntime(
    const AmdRuntimeQuery& query,
    char** argv,
    std::vector<std::string>* notes,
    std::filesystem::path* selected_va_plugin = nullptr);

// ApplyAmdRuntime for this process. Call first in main(), before any thread
// exists.
absl::Status UseAmdRuntime(
    char** argv,
    std::vector<std::string>* notes,
    std::filesystem::path* selected_va_plugin = nullptr);

// Whether `name`, a value of LIBVA_DRIVER_NAME, is one this backend must not
// obey. The backend decodes and encodes on the AMD GPU's render node, where
// libva takes Mesa's driver from the node's kernel driver. The variable
// replaces that choice for every node the process opens. A session set up for
// an NVIDIA desktop names `nvidia`, and the VA plugin then finds no decoder on
// the AMD node. Every value is such a one but `radeonsi`, which libva would
// choose itself. The empty value is one too: libva looks for a driver of that
// name and finds none.
bool ForeignVaDriverName(const std::string& name);

// Removes such a LIBVA_DRIVER_NAME from this process, and so from the ones it
// starts. Call with UseAmdRuntime, before any thread exists and before
// GStreamer scans its plugins. Returns what it did, for the startup log, or
// nothing where it left the environment alone.
std::optional<std::string> UseAmdVaDriver();

// Check the plugin registry after gst_init. A selected private plugin must load
// from that exact file, even if the registry also contains a system copy.
absl::Status RequireAmdGstPlugin(const char* name, const std::filesystem::path& expected = {});

} // namespace hm::gpu
