#include "hstream/src/libs/gpu/vaapi/VaRuntime.h"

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
fs::path Runtime(const fs::path& cache, const std::string& name, const std::string& core) {
  const auto prefix = cache / name;
  fs::create_directories(prefix / "lib");
  fs::create_directories(prefix / "plugins");
  std::ofstream(prefix / "lib/libgstva-1.0.so.0") << "library";
  std::ofstream(prefix / "plugins/libgstva.so") << "plugin";
  std::ofstream(prefix / "build-info.txt") << "GStreamer VA source: gst-plugins-bad " << core << "\n"
                                           << "GStreamer core: " << core << "\nGStreamer VA: " << core << "\n";
  return prefix;
}

hm::gpu::VaRuntimeQuery Query(const fs::path& cache) {
  return {"", cache, "26.04", "1.28.2"};
}

hm::gpu::VaRuntimeSelection Find(const hm::gpu::VaRuntimeQuery& query) {
  const auto found = hm::gpu::FindVaRuntime(query);
  Check(found.ok(), "Selection failed: " + std::string(found.status().message()));
  return *found;
}
} // namespace

int main() {
  char directory[] = "/tmp/hstream-va-runtime-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary cache\n";
    return 1;
  }
  const fs::path root(directory);
  int result = 0;
  try {
    const auto cache = root / "hstream";
    fs::create_directories(cache);

    auto found = Find(Query(cache));
    Check(
        found.prefix.empty() && found.note.find("none is installed") != std::string::npos,
        "An empty cache must select nothing and say so");

    const auto first = Runtime(cache, "gstva-26.04-r1", "1.28.2");
    Check(Find(Query(cache)).prefix == first, "The only usable revision was not selected");

    // Numeric, not lexical: r10 is newer than r2.
    Runtime(cache, "gstva-26.04-r2", "1.28.2");
    const auto tenth = Runtime(cache, "gstva-26.04-r10", "1.28.2");
    Check(Find(Query(cache)).prefix == tenth, "The highest recipe revision was not selected");

    // Another release's runtime is built against a different GStreamer.
    Runtime(cache, "gstva-24.04-r99", "1.24.2");
    Check(Find(Query(cache)).prefix == tenth, "A runtime for another OS release was selected");
    auto other = Query(cache);
    other.os_version = "24.04";
    other.gstreamer_core = "1.24.2";
    Check(Find(other).prefix == cache / "gstva-24.04-r99", "Each OS release must select its own runtime");

    // Names that only resemble a revision are never candidates.
    Runtime(cache, "gstva-26.04-r11x", "1.28.2");
    Runtime(cache, "gstva-26.04-r", "1.28.2");
    Runtime(cache, "gstva-26.04-r12.partial", "1.28.2");
    Check(Find(Query(cache)).prefix == tenth, "A malformed directory name was treated as a revision");

    // A newer recipe that cannot be used must not hide an older one that can.
    Runtime(cache, "gstva-26.04-r11", "1.26.0");
    Check(Find(Query(cache)).prefix == tenth, "A runtime built for another GStreamer core was selected");
    const auto incomplete = Runtime(cache, "gstva-26.04-r12", "1.28.2");
    fs::remove(incomplete / "plugins/libgstva.so");
    Check(Find(Query(cache)).prefix == tenth, "A runtime without its plugin was selected");

    // After a system upgrade every cached runtime is stale. Say which and why.
    auto upgraded = Query(cache);
    upgraded.gstreamer_core = "1.30.0";
    found = Find(upgraded);
    Check(
        found.prefix.empty() && found.note.find("was built for GStreamer") != std::string::npos &&
            found.note.find("not 1.30.0") != std::string::npos,
        "A stale cache must select nothing and name the mismatch");

    // An explicit prefix wins over the cache and is never second-guessed.
    const auto chosen = Runtime(root, "elsewhere", "1.28.2");
    auto explicit_query = Query(cache);
    explicit_query.explicit_prefix = chosen.string();
    Check(Find(explicit_query).prefix == chosen, "The explicit runtime did not win");

    // An unusable explicit prefix is an error, not a fallback to the cache.
    fs::remove(chosen / "lib/libgstva-1.0.so.0");
    auto broken = hm::gpu::FindVaRuntime(explicit_query);
    Check(
        !broken.ok() && broken.status().message().find("libgstva-1.0.so.0") != std::string::npos,
        "An unusable explicit runtime must fail and name what is missing");
    explicit_query.explicit_prefix = "relative/runtime";
    Check(!hm::gpu::FindVaRuntime(explicit_query).ok(), "A relative explicit runtime must be rejected");
    explicit_query.explicit_prefix = (root / "missing").string();
    Check(!hm::gpu::FindVaRuntime(explicit_query).ok(), "A missing explicit runtime must be rejected");

    // Without a cache location or a release there is nothing to search.
    auto nowhere = Query({});
    found = Find(nowhere);
    Check(found.prefix.empty() && !found.note.empty(), "A missing cache location must select nothing");
    auto unknown = Query(cache);
    unknown.os_version.clear();
    found = Find(unknown);
    Check(
        found.prefix.empty() && found.note.find("VERSION_ID") != std::string::npos,
        "An unknown OS release must select nothing");
    Check(Find(Query(root / "absent")).prefix.empty(), "A cache that does not exist must select nothing");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
