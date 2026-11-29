#include "hstream/src/libs/gpu/AmdRuntime.h"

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

// A prefix shaped like the one scripts/build_amd_gstreamer.sh writes.
fs::path VaRuntime(const fs::path& cache, const std::string& name, const std::string& core) {
  const auto prefix = cache / name;
  fs::create_directories(prefix / "lib");
  fs::create_directories(prefix / "plugins");
  std::ofstream(prefix / "lib/libgstva-1.0.so.0") << "library";
  std::ofstream(prefix / "plugins/libgstva.so") << "plugin";
  std::ofstream(prefix / "build-info.txt") << "GStreamer VA source: gst-plugins-bad " << core << "\n"
                                           << "GStreamer core: " << core << "\nGStreamer VA: " << core << "\n";
  return prefix;
}

// An installed SDK with a MIGraphX core, and the path a process loads it from.
fs::path Sdk(const fs::path& root, const std::string& library) {
  fs::create_directories(root / "lib/migraphx/lib");
  std::ofstream(root / "lib/migraphx/lib" / library) << "core";
  return root / "lib/migraphx/lib" / library;
}

// A prefix shaped like the one scripts/build_amd_migraphx.sh writes.
fs::path Core(const fs::path& cache, const std::string& name, const std::string& library, const fs::path& sdk) {
  const auto prefix = cache / name;
  fs::create_directories(prefix / "lib");
  std::ofstream(prefix / "lib" / library) << "private core";
  std::ofstream(prefix / "build-info.txt")
      << "MIGraphX source: ROCm 6.4.1, 2.12.0, 7a810363\nSDK: " << sdk.string() << "\n";
  return prefix;
}

hm::gpu::AmdRuntimeQuery Query(const fs::path& cache) {
  hm::gpu::AmdRuntimeQuery query;
  query.cache_root = cache;
  query.os_version = "26.04";
  query.gstreamer_core = "1.28.2";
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
  const std::string library = "libmigraphx.so.2012000";
  const auto sdk = root / "rocm-6.4.1";
  const auto loaded = Sdk(sdk, library);

  // A program that does not load MIGraphX has nothing to replace, even when
  // the variable is exported for every program in the session.
  auto idle = Query(cache);
  idle.explicit_migraphx = (root / "missing").string();
  auto found = Find(idle);
  Check(found.migraphx.empty(), "A program without MIGraphX must not select a core");

  auto query = Query(cache);
  query.migraphx_core = loaded;
  // Not every SDK needs a private core, so its absence is not worth a note.
  found = Find(query);
  Check(found.migraphx.empty() && !Noted(found, "MIGraphX"), "No private core must be silent");

  const auto first = Core(cache, "migraphx-core-r1", library, sdk);
  found = Find(query);
  Check(found.migraphx == first && found.migraphx_sdk == sdk, "The matching core and its SDK were not selected");
  const auto second = Core(cache, "migraphx-core-r2", library, sdk);
  Check(Find(query).migraphx == second, "The highest core revision was not selected");

  // The compiled-model cache and other directories share the name stem.
  fs::create_directories(cache / "migraphx");
  Core(cache, "migraphx-core-r", library, sdk);
  Core(cache, "migraphx-core-r3-old", library, sdk);
  Check(Find(query).migraphx == second, "A directory that is not a revision was selected");

  // A core is bound to the SDK it was built against.
  Core(cache, "migraphx-core-r3", library, root / "rocm-7.0.0");
  found = Find(query);
  Check(found.migraphx == second && !Noted(found, "MIGraphX"), "A core built against another SDK was selected");
  // And to the exact library that SDK loads.
  Core(cache, "migraphx-core-r4", "libmigraphx.so.2013000", sdk);
  Check(Find(query).migraphx == second, "A core for another MIGraphX version was selected");

  // The SDK may be reached through a symlink such as /opt/rocm.
  fs::create_directory_symlink(sdk, root / "rocm");
  auto linked = query;
  linked.migraphx_core = root / "rocm/lib/migraphx/lib" / library;
  found = Find(linked);
  Check(found.migraphx == second && found.migraphx_sdk == sdk, "An SDK reached through a symlink did not match");

  // After the SDK is replaced, the only cores left are for the old one.
  const auto replaced = Sdk(root / "rocm-7.0.0", library);
  auto moved = Query(cache);
  moved.migraphx_core = replaced;
  fs::remove_all(cache / "migraphx-core-r3");
  found = Find(moved);
  Check(
      found.migraphx.empty() && Noted(found, "migraphx-core-r4") && Noted(found, "was skipped"),
      "A core for a replaced SDK must be skipped and named");

  // An explicit core is validated against the loaded SDK the same way.
  query.explicit_migraphx = first.string();
  Check(Find(query).migraphx == first, "The explicit core did not win over a newer cached one");
  moved.explicit_migraphx = first.string();
  auto mismatch = hm::gpu::FindAmdRuntime(moved);
  Check(
      !mismatch.ok() && mismatch.status().message().find("HSTREAM_AMD_MIGRAPHX_RUNTIME") != std::string::npos,
      "An explicit core for another SDK must fail and name the variable");
  query.explicit_migraphx = "relative";
  Check(!hm::gpu::FindAmdRuntime(query).ok(), "A relative explicit core must be rejected");

  // Both runtimes are selected independently in one pass.
  const auto va = VaRuntime(cache, "gstva-26.04-r1", "1.28.2");
  query.explicit_migraphx.clear();
  found = Find(query);
  Check(found.va == va && found.migraphx == second && found.notes.empty(), "Both runtimes were not selected together");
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
