#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <glib.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

void Write(const fs::path& path, const std::string& content) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << content;
}

std::string Sha256(const std::string& content) {
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, content.c_str(), -1);
  std::string result(digest);
  g_free(digest);
  return result;
}

// A prefix shaped like the one scripts/build_amd_gstreamer.sh writes.
fs::path VaRuntime(const fs::path& cache, const std::string& name, const std::string& core) {
  const auto prefix = cache / name;
  Write(prefix / "lib/libgstva-1.0.so.0", "library");
  Write(prefix / "plugins/libgstva.so", "plugin");
  Write(
      prefix / "build-info.txt",
      "GStreamer VA source: gst-plugins-bad " + core + "\nGStreamer core: " + core + "\nGStreamer VA: " + core + "\n");
  return prefix;
}

constexpr char kCore[] = "libmigraphx.so.2012000";
constexpr char kSdkCoreContent[] = "the SDK core";

// An installed SDK: the API library, and the core a private build replaces.
struct Sdk {
  fs::path root, api, core;
};
Sdk MakeSdk(const fs::path& root) {
  Sdk sdk{root, root / "lib/libmigraphx_c.so.3", root / "lib/migraphx/lib" / kCore};
  Write(sdk.api, "api");
  Write(sdk.core, kSdkCoreContent);
  return sdk;
}

// A prefix shaped like the one scripts/build_amd_migraphx.sh writes. The hash
// is of the SDK core the private build was made from.
fs::path Core(
    const fs::path& cache,
    const std::string& name,
    const std::string& library,
    const Sdk& sdk,
    const std::string& built_from = kSdkCoreContent) {
  const auto prefix = cache / name;
  Write(prefix / "lib" / library, "private core");
  Write(
      prefix / "build-info.txt",
      "MIGraphX source: ROCm 6.4.1, 2.12.0, 7a810363\nSDK: " + sdk.root.string() + "\nSDK core: " + sdk.core.string() +
          "\nSDK core SHA256: " + Sha256(built_from) + "\n");
  return prefix;
}

hm::gpu::AmdRuntimeQuery Query(const fs::path& cache) {
  hm::gpu::AmdRuntimeQuery query;
  query.cache_root = cache;
  query.os_version = "26.04";
  query.gstreamer_core = "1.28.2";
  return query;
}

hm::gpu::AmdRuntimeQuery Query(const fs::path& cache, const Sdk& sdk) {
  auto query = Query(cache);
  query.loaded.migraphx_api = sdk.api;
  query.loaded.migraphx_core = sdk.core;
  return query;
}

hm::gpu::AmdRuntimeSelection Find(const hm::gpu::AmdRuntimeQuery& query) {
  const auto found = hm::gpu::FindAmdRuntime(query);
  Check(found.ok(), "Selection failed: " + std::string(found.status().message()));
  return *found;
}

bool Noted(const hm::gpu::AmdRuntimeSelection& selection, const std::string& text) {
  for (const auto& note : selection.notes)
    if (note.find(text) != std::string::npos)
      return true;
  return false;
}

void TestVa(const fs::path& root) {
  const auto cache = root / "va-cache";
  fs::create_directories(cache);

  auto found = Find(Query(cache));
  Check(found.va.empty() && Noted(found, "none is installed"), "An empty cache must select nothing and say so");

  const auto first = VaRuntime(cache, "gstva-26.04-r1", "1.28.2");
  found = Find(Query(cache));
  Check(found.va == first && found.notes.empty(), "The only usable revision was not selected quietly");

  // Numeric, not lexical: r10 is newer than r2.
  VaRuntime(cache, "gstva-26.04-r2", "1.28.2");
  const auto tenth = VaRuntime(cache, "gstva-26.04-r10", "1.28.2");
  Check(Find(Query(cache)).va == tenth, "The highest recipe revision was not selected");

  // Another release's runtime is built against a different GStreamer.
  VaRuntime(cache, "gstva-24.04-r99", "1.24.2");
  Check(Find(Query(cache)).va == tenth, "A runtime for another OS release was selected");
  auto other = Query(cache);
  other.os_version = "24.04";
  other.gstreamer_core = "1.24.2";
  Check(Find(other).va == cache / "gstva-24.04-r99", "Each OS release must select its own runtime");

  // Names that only resemble a revision are never candidates.
  VaRuntime(cache, "gstva-26.04-r11x", "1.28.2");
  VaRuntime(cache, "gstva-26.04-r", "1.28.2");
  VaRuntime(cache, "gstva-26.04-r12.partial", "1.28.2");
  Check(Find(Query(cache)).va == tenth, "A malformed directory name was treated as a revision");

  // A newer recipe that cannot be used must not hide an older one that can.
  // The rejection is not reported while something usable remains.
  VaRuntime(cache, "gstva-26.04-r11", "1.26.0");
  Check(Find(Query(cache)).va == tenth, "A runtime built for another GStreamer core was selected");
  const auto incomplete = VaRuntime(cache, "gstva-26.04-r12", "1.28.2");
  fs::remove(incomplete / "plugins/libgstva.so");
  found = Find(Query(cache));
  Check(found.va == tenth && found.notes.empty(), "A runtime without its plugin was selected, or noted needlessly");

  // When nothing is usable, the newest rejected candidate is the one named.
  auto upgraded = Query(cache);
  upgraded.gstreamer_core = "1.30.0";
  found = Find(upgraded);
  Check(
      found.va.empty() && Noted(found, "gstva-26.04-r12 was skipped") && Noted(found, "plugins/libgstva.so"),
      "An unusable cache must select nothing and name its newest candidate");
  // After a system upgrade a complete runtime is stale. Say for what.
  const auto stale = root / "stale-cache";
  VaRuntime(stale, "gstva-26.04-r1", "1.28.2");
  upgraded.cache_root = stale;
  found = Find(upgraded);
  Check(
      found.va.empty() && Noted(found, "was built for GStreamer 1.28.2, not 1.30.0"),
      "A stale runtime must be skipped and the mismatch named");

  // What the loader mapped decides whether the runtime is already in use; a
  // copy from anywhere else means it is not, wherever the path lists it.
  auto linked = Query(cache);
  Check(!Find(linked).va_in_use, "A program with no VA library in reach is not using the runtime");
  linked.loaded.gstva = "/usr/lib/x86_64-linux-gnu/libgstva-1.0.so.0";
  found = Find(linked);
  Check(found.va == tenth && !found.va_in_use, "The installed library is not the runtime's");
  linked.loaded.gstva = tenth / "lib/libgstva-1.0.so.0";
  Check(Find(linked).va_in_use, "The runtime's own library was not recognised as loaded");

  // A usable runtime the caller already put in effect is kept. Starting
  // through a launcher is a choice, so a newer one in the cache does not
  // replace it.
  linked.loaded.gstva = first / "lib/libgstva-1.0.so.0";
  found = Find(linked);
  Check(found.va == first && found.va_in_use && found.notes.empty(), "A runtime already in effect was replaced");
  // An explicit prefix still overrides a usable runtime that is in effect.
  const auto custom = VaRuntime(root / "custom", "gstva", "1.28.2");
  linked.explicit_va = custom.string();
  found = Find(linked);
  Check(found.va == custom && !found.va_in_use, "An explicit runtime must override the one in effect");
  linked.explicit_va.clear();
  // Keeping holds for a prefix outside the cache, which discovery never finds.
  auto launched = Query(root / "absent");
  launched.loaded.gstva = custom / "lib/libgstva-1.0.so.0";
  found = Find(launched);
  Check(
      found.va == custom && found.va_in_use && found.notes.empty(),
      "A runtime started through its own launcher, outside the cache, was not kept");
  // A program that has not mapped the library gets it from the search path
  // when a plugin loads. The first directory that has one decides.
  auto pending = Query(root / "absent");
  pending.library_path = (root / "no-such-directory").string() + ":" + (custom / "lib").string();
  found = Find(pending);
  Check(found.va == custom && found.va_in_use, "A runtime leading the search path was not recognised");
  Write(root / "plain/libgstva-1.0.so.0", "an unpatched copy");
  pending.library_path = (root / "plain").string() + ":" + (custom / "lib").string();
  Check(Find(pending).va.empty(), "A runtime behind another copy is not the one in effect");
  pending.cache_root = cache;
  found = Find(pending);
  Check(found.va == tenth && !found.va_in_use, "Another copy leading the search path must not count as the runtime");

  // The loader also separates entries with semicolons.
  pending.cache_root = root / "absent";
  pending.library_path = (root / "no-such-directory").string() + ";" + (custom / "lib").string();
  Check(Find(pending).va_in_use, "A semicolon-separated search path was not read as the loader reads it");
  // An entry the loader expands names a directory this code cannot know. A
  // runtime behind one is not known to lead, so it is not reported in use.
  pending.cache_root = cache;
  pending.library_path = "$ORIGIN/lib:" + (tenth / "lib").string();
  found = Find(pending);
  Check(found.va == tenth && !found.va_in_use, "A runtime behind an expanded entry must not count as leading");
  pending.library_path = (tenth / "lib").string() + ":$ORIGIN/lib";
  Check(Find(pending).va_in_use, "A runtime ahead of an expanded entry leads");

  // However a selection is spelled, it is reported one way, so the process
  // that re-executes arrives at the same prefix it started from.
  auto spelled = Query(root / "va-cache/.");
  Check(Find(spelled).va == tenth, "A cache root with a dot component must select the resolved prefix");
  spelled = Query(cache);
  spelled.explicit_va = (root / "custom/./gstva").string();
  Check(Find(spelled).va == custom, "An explicit prefix with a dot component must be resolved");
  // The same file under another name, as a hard link.
  fs::create_directories(root / "elsewhere-linked");
  fs::create_hard_link(custom / "lib/libgstva-1.0.so.0", root / "elsewhere-linked/libgstva-1.0.so.0");
  spelled.loaded.gstva = root / "elsewhere-linked/libgstva-1.0.so.0";
  found = Find(spelled);
  Check(found.va == custom && found.va_in_use, "A hard link to the runtime's library is that library");
  spelled.explicit_va.clear();
  fs::create_directory_symlink(custom, root / "custom-link");
  spelled.loaded.gstva = root / "custom-link/lib/libgstva-1.0.so.0";
  found = Find(spelled);
  Check(found.va == custom && found.va_in_use, "A runtime reached through a symlinked prefix was not recognised");

  // A runtime in effect that cannot be used gives way to a usable one.
  const auto outdated = VaRuntime(root / "outdated", "gstva", "1.24.2");
  auto stale_launch = Query(cache);
  stale_launch.loaded.gstva = outdated / "lib/libgstva-1.0.so.0";
  found = Find(stale_launch);
  Check(found.va == tenth && !found.va_in_use, "A stale runtime in effect was kept over a usable one");
  stale_launch.explicit_va = custom.string();
  Check(Find(stale_launch).va == custom, "An explicit runtime must replace a stale one in effect");
  // With nothing to replace it, startup stops: its library is what is mapped,
  // so selecting nothing would not fall back to the installed plugin.
  stale_launch.explicit_va.clear();
  stale_launch.cache_root = root / "absent";
  const auto unusable = hm::gpu::FindAmdRuntime(stale_launch);
  Check(
      !unusable.ok() && unusable.status().message().find("cannot be used") != std::string::npos &&
          unusable.status().message().find("was built for GStreamer 1.24.2, not 1.28.2") != std::string::npos,
      "A stale runtime in effect with no replacement must stop startup and say why");
  // The loader followed "link/.." through a symlink into that runtime. The
  // text of the path points somewhere else; the filesystem does not.
  fs::create_directories(outdated / "child");
  fs::create_directories(root / "launch");
  fs::create_directory_symlink(outdated / "child", root / "launch/link");
  stale_launch.loaded.gstva = root / "launch/link/../lib/libgstva-1.0.so.0";
  Check(
      !hm::gpu::FindAmdRuntime(stale_launch).ok(),
      "A stale runtime reached through a symlink and a parent component was not recognised");
  // Without its build-info.txt a prefix is not a recipe's. It is neither kept
  // as a runtime nor rejected as one.
  const auto bare = VaRuntime(root / "bare", "gstva", "1.24.2");
  fs::remove(bare / "build-info.txt");
  stale_launch.loaded.gstva = bare / "lib/libgstva-1.0.so.0";
  found = Find(stale_launch);
  Check(found.va.empty() && Noted(found, "no private VA runtime"), "A prefix without build-info.txt is not a runtime");
  // A runtime whose library is a symlink to a file kept elsewhere is still
  // that runtime's library, whichever of the two paths the loader reports.
  const auto shared = root / "shared/libgstva-1.0.so.0.2802.0";
  Write(shared, "patched library");
  const auto symlinked = VaRuntime(root / "symlink-cache", "gstva-26.04-r1", "1.28.2");
  fs::remove(symlinked / "lib/libgstva-1.0.so.0");
  fs::create_symlink(shared, symlinked / "lib/libgstva-1.0.so.0");
  auto through = Query(root / "symlink-cache");
  through.loaded.gstva = symlinked / "lib/libgstva-1.0.so.0";
  Check(Find(through).va_in_use, "A library reached through its symlink was not recognised");
  through.loaded.gstva = shared;
  Check(Find(through).va_in_use, "A library reported by its target path was not recognised");

  // An explicit prefix wins over the cache and is never second-guessed.
  const auto chosen = VaRuntime(root, "elsewhere", "1.28.2");
  auto explicit_query = Query(cache);
  explicit_query.explicit_va = chosen.string();
  Check(Find(explicit_query).va == chosen, "The explicit runtime did not win");

  // An unusable explicit prefix is an error, not a fallback to the cache.
  fs::remove(chosen / "lib/libgstva-1.0.so.0");
  auto broken = hm::gpu::FindAmdRuntime(explicit_query);
  Check(
      !broken.ok() && broken.status().message().find("HSTREAM_AMD_VA_RUNTIME") != std::string::npos &&
          broken.status().message().find("libgstva-1.0.so.0") != std::string::npos,
      "An unusable explicit runtime must fail, naming the variable and what is missing");
  explicit_query.explicit_va = "relative/runtime";
  Check(!hm::gpu::FindAmdRuntime(explicit_query).ok(), "A relative explicit runtime must be rejected");
  explicit_query.explicit_va = (root / "missing").string();
  Check(!hm::gpu::FindAmdRuntime(explicit_query).ok(), "A missing explicit runtime must be rejected");

  // Without a cache location or a release there is nothing to search.
  found = Find(Query({}));
  Check(found.va.empty() && Noted(found, "HOME"), "A missing cache location must select nothing");
  auto unknown = Query(cache);
  unknown.os_version.clear();
  found = Find(unknown);
  Check(found.va.empty() && Noted(found, "VERSION_ID"), "An unknown OS release must select nothing");
  Check(Find(Query(root / "absent")).va.empty(), "A cache that does not exist must select nothing");
}

void TestMigraphx(const fs::path& root) {
  const auto cache = root / "core-cache";
  fs::create_directories(cache);
  const auto sdk = MakeSdk(root / "rocm-6.4.1");

  // A program that does not load MIGraphX has nothing to replace, even when
  // the variable is exported for every program in the session.
  auto idle = Query(cache);
  idle.explicit_migraphx = (root / "missing").string();
  Check(Find(idle).migraphx.empty(), "A program without MIGraphX must not select a core");

  const auto query = Query(cache, sdk);
  // Not every SDK needs a private core, so its absence is not worth a note.
  auto found = Find(query);
  Check(found.migraphx.empty() && !Noted(found, "MIGraphX"), "No private core must be silent");

  const auto first = Core(cache, "migraphx-core-r1", kCore, sdk);
  found = Find(query);
  Check(
      found.migraphx == first && found.migraphx_sdk == sdk.root && !found.migraphx_in_use,
      "The matching core and its SDK were not selected");
  const auto second = Core(cache, "migraphx-core-r2", kCore, sdk);
  Check(Find(query).migraphx == second, "The highest core revision was not selected");

  // Half of MIGraphX is not MIGraphX: without both libraries there is nothing
  // to pair a core with. Candidates exist here and a variable names one, so
  // entering selection by mistake would show as a selection, a note about a
  // rejected candidate, or an error.
  for (const bool api_only : {true, false}) {
    auto partial = Query(cache);
    (api_only ? partial.loaded.migraphx_api : partial.loaded.migraphx_core) = api_only ? sdk.api : sdk.core;
    for (const auto& variable : {std::string(), second.string(), (root / "missing").string()}) {
      partial.explicit_migraphx = variable;
      found = Find(partial);
      Check(
          found.migraphx.empty() && !Noted(found, "MIGraphX"),
          std::string("A program with only the ") + (api_only ? "API library" : "core") +
              " must not enter core selection");
    }
  }

  // The compiled-model cache and other directories share the name stem.
  fs::create_directories(cache / "migraphx");
  Core(cache, "migraphx-core-r", kCore, sdk);
  Core(cache, "migraphx-core-r3-old", kCore, sdk);
  Check(Find(query).migraphx == second, "A directory that is not a revision was selected");

  // A core is bound to the SDK it was built against.
  const auto other = MakeSdk(root / "rocm-7.0.0");
  Core(cache, "migraphx-core-r3", kCore, other);
  found = Find(query);
  Check(found.migraphx == second && !Noted(found, "MIGraphX"), "A core built against another SDK was selected");
  // And to the exact library that SDK loads.
  Core(cache, "migraphx-core-r4", "libmigraphx.so.2013000", sdk);
  Check(Find(query).migraphx == second, "A core for another MIGraphX version was selected");

  // The SDK may be reached through a symlink such as /opt/rocm.
  fs::create_directory_symlink(sdk.root, root / "rocm");
  auto linked = query;
  linked.loaded.migraphx_api = root / "rocm/lib/libmigraphx_c.so.3";
  linked.loaded.migraphx_core = root / "rocm/lib/migraphx/lib" / kCore;
  found = Find(linked);
  Check(found.migraphx == second && found.migraphx_sdk == sdk.root, "An SDK reached through a symlink did not match");

  // Started through the core's own launcher: the loaded core is already the
  // private one, while the API library still comes from the SDK. That is the
  // runtime in use, not a mismatch.
  auto launched = query;
  launched.loaded.migraphx_core = second / "lib" / kCore;
  found = Find(launched);
  Check(found.migraphx == second && found.migraphx_in_use, "A core loaded through its launcher was not recognised");
  launched.explicit_migraphx = second.string();
  found = Find(launched);
  Check(found.migraphx == second && found.migraphx_in_use, "An explicit core rejected its own launcher");
  // An older usable core the caller started through is kept: the launcher was
  // a choice. An explicit prefix still overrides it.
  launched.explicit_migraphx.clear();
  launched.loaded.migraphx_core = first / "lib" / kCore;
  found = Find(launched);
  Check(found.migraphx == first && found.migraphx_in_use, "A core already in effect was replaced");
  launched.explicit_migraphx = second.string();
  found = Find(launched);
  Check(found.migraphx == second && !found.migraphx_in_use, "An explicit core must override the one in effect");
  // A core outside the cache, which discovery never finds, started through
  // its own launcher.
  const auto custom = Core(root / "custom-core", "core", kCore, sdk);
  auto elsewhere = Query(root / "absent", sdk);
  elsewhere.loaded.migraphx_core = custom / "lib" / kCore;
  found = Find(elsewhere);
  Check(
      found.migraphx == custom && found.migraphx_sdk == sdk.root && found.migraphx_in_use && !Noted(found, "MIGraphX"),
      "A core started through its own launcher, outside the cache, was not kept");

  // Some other copy of the core was put ahead of the SDK's. It is not what
  // the SDK provides, so candidates are still checked against the SDK's own
  // core, and a usable one replaces the copy.
  auto overridden = query;
  overridden.loaded.migraphx_core = root / "third-party" / kCore;
  Write(overridden.loaded.migraphx_core, "someone else's build");
  found = Find(overridden);
  Check(found.migraphx == second && !found.migraphx_in_use, "A foreign core must not stand in for the SDK's");
  overridden.explicit_migraphx = first.string();
  Check(Find(overridden).migraphx == first, "An explicit core must be accepted beside a foreign one");

  // The API library reached through a symlink to the file, as a link farm or
  // a runfiles tree would. The SDK's core is beside the file, not the link.
  fs::create_directories(root / "farm");
  fs::create_symlink(sdk.api, root / "farm/libmigraphx_c.so.3");
  auto farmed = Query(root / "absent", sdk);
  farmed.loaded.migraphx_api = root / "farm/libmigraphx_c.so.3";
  farmed.loaded.migraphx_core = custom / "lib" / kCore;
  found = Find(farmed);
  Check(found.migraphx == custom && found.migraphx_in_use, "An API library behind a file symlink lost its SDK");
  // Something else of the core's name sits beside the link. The SDK's core is
  // the one beside the real file.
  Write(root / "farm" / kCore, "not the SDK's core");
  found = Find(farmed);
  Check(found.migraphx == custom && found.migraphx_in_use, "A file beside the link was taken for the SDK's core");

  // An SDK root that is a real directory whose lib/ links into another tree.
  // The recorded root and the loaded library's real path share no prefix; the
  // library is the same file.
  const fs::path view = root / "rocm-view";
  fs::create_directories(view);
  fs::create_directory_symlink(sdk.root / "lib", view / "lib");
  const Sdk view_sdk{view, view / "lib/libmigraphx_c.so.3", view / "lib/migraphx/lib" / kCore};
  const auto view_core = Core(root / "view-cache", "migraphx-core-r1", kCore, view_sdk);
  found = Find(Query(root / "view-cache", sdk));
  Check(found.migraphx == view_core, "A core recorded against a view of the SDK must match the SDK itself");

  // A process whose API library comes from another SDK gets none of these.
  auto moved = Query(cache, other);
  fs::remove_all(cache / "migraphx-core-r3");
  found = Find(moved);
  Check(
      found.migraphx.empty() && Noted(found, "migraphx-core-r4") && Noted(found, "was skipped"),
      "A core for another SDK must be skipped and named");

  // An explicit core is validated against the loaded SDK the same way.
  auto explicit_query = query;
  explicit_query.explicit_migraphx = first.string();
  Check(Find(explicit_query).migraphx == first, "The explicit core did not win over a newer cached one");
  moved.explicit_migraphx = first.string();
  auto mismatch = hm::gpu::FindAmdRuntime(moved);
  Check(
      !mismatch.ok() && mismatch.status().message().find("HSTREAM_AMD_MIGRAPHX_RUNTIME") != std::string::npos,
      "An explicit core for another SDK must fail and name the variable");
  explicit_query.explicit_migraphx = "relative";
  Check(!hm::gpu::FindAmdRuntime(explicit_query).ok(), "A relative explicit core must be rejected");

  // Both runtimes are selected independently in one pass.
  const auto va = VaRuntime(cache, "gstva-26.04-r1", "1.28.2");
  found = Find(query);
  Check(found.va == va && found.migraphx == second && found.notes.empty(), "Both runtimes were not selected together");

  // The SDK is replaced in place by another build of the same version. Its
  // path and the library's name are unchanged; its contents are not, and a
  // core built from the old one must not be paired with it.
  fs::remove_all(cache / "migraphx-core-r4");
  Write(sdk.core, "a different build of the same version");
  found = Find(query);
  Check(
      found.migraphx.empty() && Noted(found, "is not the one it was built from"),
      "A core must be rejected after its SDK library changes in place");
  explicit_query.explicit_migraphx = second.string();
  Check(!hm::gpu::FindAmdRuntime(explicit_query).ok(), "An explicit core for a replaced SDK library must fail");

  // That stale core is already mapped, through its own launcher. Selecting
  // nothing would leave it running, so this is an error, not a fallback.
  auto stale_launch = query;
  stale_launch.loaded.migraphx_core = second / "lib" / kCore;
  auto mapped = hm::gpu::FindAmdRuntime(stale_launch);
  Check(
      !mapped.ok() && mapped.status().message().find(second.string() + ", cannot be used") != std::string::npos &&
          mapped.status().message().find("is not the one it was built from") != std::string::npos,
      "A rejected core that is already mapped must stop startup and say why");
  // A core prefix without its build-info.txt is not a recipe's: it is neither
  // kept as a private core nor refused as one.
  const auto bare = Core(root / "bare-core", "core", kCore, sdk);
  fs::remove(bare / "build-info.txt");
  auto unmarked = Query(root / "absent", sdk);
  unmarked.loaded.migraphx_core = bare / "lib" / kCore;
  found = Find(unmarked);
  Check(found.migraphx.empty() && !Noted(found, "MIGraphX"), "A prefix without build-info.txt is not a private core");
  // A usable core in the cache replaces it instead.
  const auto rebuilt = Core(cache, "migraphx-core-r5", kCore, sdk, "a different build of the same version");
  found = Find(stale_launch);
  Check(found.migraphx == rebuilt && !found.migraphx_in_use, "A stale core in effect was kept over a usable one");
  fs::remove_all(rebuilt);

  fs::remove(sdk.core);
  Check(Noted(Find(query), "cannot be read"), "A core whose SDK library is gone must be rejected");

  // The SDK's library name is a symlink that moves to another build, while
  // the build the core was made from stays on disk. Hashing a recorded path
  // would still find the old file; hashing what the SDK provides now does not.
  const fs::path moving = root / "rocm-moving";
  Sdk symlink_sdk{moving, moving / "lib/libmigraphx_c.so.3", moving / "lib/migraphx/lib" / kCore};
  Write(symlink_sdk.api, "api");
  Write(moving / "lib/migraphx/lib/core.build-a", "build a");
  Write(moving / "lib/migraphx/lib/core.build-b", "build b");
  fs::create_symlink("core.build-a", symlink_sdk.core);
  const auto moving_cache = root / "moving-cache";
  const auto built_from_a = Core(moving_cache, "migraphx-core-r1", kCore, symlink_sdk, "build a");
  Check(
      Find(Query(moving_cache, symlink_sdk)).migraphx == built_from_a, "A core must match the build it was made from");
  fs::remove(symlink_sdk.core);
  fs::create_symlink("core.build-b", symlink_sdk.core);
  found = Find(Query(moving_cache, symlink_sdk));
  Check(
      found.migraphx.empty() && Noted(found, "is not the one it was built from"),
      "A core must be rejected when the SDK's library moves to another build, even if the old build remains");

  // A layout that keeps the core beside the API library instead of nested.
  const fs::path flat = root / "rocm-flat";
  Sdk flat_sdk{flat, flat / "lib/libmigraphx_c.so.3", flat / "lib" / kCore};
  Write(flat_sdk.api, "api");
  Write(flat_sdk.core, kSdkCoreContent);
  const auto flat_core = Core(root / "flat-cache", "migraphx-core-r1", kCore, flat_sdk);
  auto flat_query = Query(root / "flat-cache", flat_sdk);
  Check(Find(flat_query).migraphx == flat_core, "A core beside the API library was not matched");
  flat_query.loaded.migraphx_core = flat_core / "lib" / kCore;
  Check(Find(flat_query).migraphx_in_use, "A launcher-loaded core must find the SDK's core beside the API library");

  // A core from before the SDK library was recorded cannot be verified.
  const auto fresh = MakeSdk(root / "rocm-fresh");
  const auto legacy = Core(root / "legacy-cache", "migraphx-core-r1", kCore, fresh);
  Write(legacy / "build-info.txt", "SDK: " + fresh.root.string() + "\n");
  found = Find(Query(root / "legacy-cache", fresh));
  Check(
      found.migraphx.empty() && Noted(found, "does not record the SDK library"),
      "A core that does not record what it replaces must be rejected");
}
} // namespace

// A VA driver the session names for every process is not this backend's to obey.
void TestVaDriver() {
  using hm::gpu::ForeignVaDriverName;
  using hm::gpu::UseAmdVaDriver;
  Check(!ForeignVaDriverName("radeonsi"), "The AMD driver's name was foreign");
  // libva takes an empty value for a name as well, and finds no driver of it.
  for (const char* name : {"nvidia", "iHD", "i965", "nouveau", "radeonsi ", "RADEONSI", ""})
    Check(ForeignVaDriverName(name), std::string("Another driver's name was taken: \"") + name + "\"");
  const auto value = [] {
    const char* found = ::getenv("LIBVA_DRIVER_NAME");
    return found ? std::optional<std::string>(found) : std::nullopt;
  };
  // Mesa's AMD driver and an unset variable are left as they are, and nothing is said.
  ::setenv("LIBVA_DRIVER_NAME", "radeonsi", 1);
  Check(!UseAmdVaDriver() && value() == std::string("radeonsi"), "The AMD driver's name was removed or reported");
  ::unsetenv("LIBVA_DRIVER_NAME");
  Check(!UseAmdVaDriver() && !value(), "An unset driver name was reported");
  // Another vendor's is removed, and the log is told which. So is an empty one.
  ::setenv("LIBVA_DRIVER_NAME", "nvidia", 1);
  auto said = UseAmdVaDriver();
  Check(
      said && said->find("LIBVA_DRIVER_NAME=nvidia is not used") == 0 && !value(),
      "Another vendor's driver name stayed in the environment, or its removal was not said");
  Check(!UseAmdVaDriver(), "A removal was reported twice");
  ::setenv("LIBVA_DRIVER_NAME", "", 1);
  said = UseAmdVaDriver();
  Check(
      said && said->find("LIBVA_DRIVER_NAME=\"\" is not used") == 0 && !value(),
      "An empty driver name stayed in the environment, or its removal was not said");
}

int main() {
  char directory[] = "/tmp/hstream-amd-runtime-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary cache\n";
    return 1;
  }
  // Selections are reported as the filesystem resolves them.
  const fs::path root = fs::canonical(directory);
  int result = 0;
  try {
    TestVa(root);
    TestMigraphx(root);
    TestVaDriver();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
