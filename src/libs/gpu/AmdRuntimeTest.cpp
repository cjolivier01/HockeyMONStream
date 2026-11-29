#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <glib.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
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

// A prefix shaped like the one scripts/build_amd_migraphx.sh writes.
fs::path Core(const fs::path& cache, const std::string& name, const std::string& library, const Sdk& sdk) {
  const auto prefix = cache / name;
  Write(prefix / "lib" / library, "private core");
  Write(
      prefix / "build-info.txt",
      "MIGraphX source: ROCm 6.4.1, 2.12.0, 7a810363\nSDK: " + sdk.root.string() + "\nSDK core: " + sdk.core.string() +
          "\nSDK core SHA256: " + Sha256(kSdkCoreContent) + "\n");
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
  found = Find(linked);
  Check(!found.va_linked && !found.va_loaded, "A program that does not link the library has nothing loaded");
  linked.loaded.gstva = "/usr/lib/x86_64-linux-gnu/libgstva-1.0.so.0";
  found = Find(linked);
  Check(found.va == tenth && found.va_linked && !found.va_loaded, "The installed library is not the runtime's");
  linked.loaded.gstva = tenth / "lib/libgstva-1.0.so.0";
  found = Find(linked);
  Check(found.va_linked && found.va_loaded, "The runtime's own library was not recognised as loaded");
  linked.loaded.gstva = first / "lib/libgstva-1.0.so.0";
  Check(!Find(linked).va_loaded, "Another revision's library is not the selected runtime's");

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
      found.migraphx == first && found.migraphx_sdk == sdk.root && !found.migraphx_loaded,
      "The matching core and its SDK were not selected");
  const auto second = Core(cache, "migraphx-core-r2", kCore, sdk);
  Check(Find(query).migraphx == second, "The highest core revision was not selected");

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
  Check(found.migraphx == second && found.migraphx_loaded, "A core loaded through its launcher was not recognised");
  launched.explicit_migraphx = second.string();
  found = Find(launched);
  Check(found.migraphx == second && found.migraphx_loaded, "An explicit core rejected its own launcher");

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
      found.migraphx.empty() && Noted(found, "has changed since it was built"),
      "A core must be rejected after its SDK library changes in place");
  explicit_query.explicit_migraphx = second.string();
  Check(!hm::gpu::FindAmdRuntime(explicit_query).ok(), "An explicit core for a replaced SDK library must fail");
  fs::remove(sdk.core);
  Check(Noted(Find(query), "cannot be read"), "A core whose SDK library is gone must be rejected");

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

int main() {
  char directory[] = "/tmp/hstream-amd-runtime-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary cache\n";
    return 1;
  }
  const fs::path root(directory);
  int result = 0;
  try {
    TestVa(root);
    TestMigraphx(root);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
