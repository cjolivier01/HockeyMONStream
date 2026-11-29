#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <gst/gst.h>
#include <link.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <system_error>

namespace hm::gpu {
namespace {
namespace fs = std::filesystem;

constexpr char kExplicitVa[] = "HSTREAM_AMD_VA_RUNTIME";
constexpr char kExplicitMigraphx[] = "HSTREAM_AMD_MIGRAPHX_RUNTIME";
constexpr char kActive[] = "HSTREAM_AMD_RUNTIME_ACTIVE";

bool IsFile(const fs::path& path) {
  std::error_code error;
  return fs::is_regular_file(path, error);
}

// The value after `key` on the first build-info.txt line that starts with it.
std::optional<std::string> BuildInfo(const fs::path& prefix, const std::string& key) {
  std::ifstream info(prefix / "build-info.txt");
  for (std::string line; std::getline(info, line);) {
    if (line.rfind(key, 0) == 0)
      return line.substr(key.size());
  }
  return std::nullopt;
}

// Empty when the prefix is usable, otherwise what is wrong with it.
std::string UnusableVa(const fs::path& prefix, const AmdRuntimeQuery& query) {
  if (!IsFile(prefix / "lib/libgstva-1.0.so.0"))
    return "it has no lib/libgstva-1.0.so.0";
  if (!IsFile(prefix / "plugins/libgstva.so"))
    return "it has no plugins/libgstva.so";
  const auto built = BuildInfo(prefix, "GStreamer core: ");
  if (!built)
    return "its build-info.txt does not name a GStreamer core";
  return *built == query.gstreamer_core ? "" : "it was built for GStreamer " + *built + ", not " + query.gstreamer_core;
}

// The private core replaces one library of one SDK. It is usable only beside
// the SDK it was built against, and only if it is the library that SDK loads.
std::string UnusableMigraphx(const fs::path& prefix, const AmdRuntimeQuery& query, fs::path* sdk) {
  const auto library = query.migraphx_core.filename();
  if (!IsFile(prefix / "lib" / library))
    return "it has no lib/" + library.string();
  const auto built = BuildInfo(prefix, "SDK: ");
  if (!built || built->empty())
    return "its build-info.txt does not name an SDK";
  std::error_code error;
  const auto built_sdk = fs::weakly_canonical(*built, error);
  const auto loaded = error ? fs::path() : fs::weakly_canonical(query.migraphx_core, error);
  if (error)
    return "its SDK cannot be resolved";
  const auto relative = loaded.lexically_relative(built_sdk);
  if (relative.empty() || relative.native().rfind("..", 0) == 0)
    return "it was built against " + built_sdk.string() + ", not the SDK that provides " + loaded.string();
  *sdk = built_sdk;
  return "";
}

// The revision N of "<stem><N>", or nothing for any other name.
std::optional<unsigned long> Revision(const std::string& name, const std::string& stem) {
  if (name.size() <= stem.size() || name.compare(0, stem.size(), stem) != 0)
    return std::nullopt;
  const auto digits = name.substr(stem.size());
  if (digits.size() > 9 || digits.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  return std::stoul(digits);
}

struct Found {
  fs::path prefix;
  // The newest candidate that was rejected, and why. Empty when none was.
  std::string rejected;
};

// The highest usable revision of `stem` in the cache. A newer recipe that
// cannot be used must not hide an older one that can.
Found Newest(
    const fs::path& cache_root,
    const std::string& stem,
    const std::function<std::string(const fs::path&)>& unusable) {
  Found found;
  std::optional<unsigned long> newest, newest_rejected;
  std::error_code error;
  for (fs::directory_iterator entry(cache_root, error), end; !error && entry != end; entry.increment(error)) {
    const auto revision = Revision(entry->path().filename().string(), stem);
    if (!revision || (newest && *revision <= *newest))
      continue;
    if (const auto problem = unusable(entry->path()); !problem.empty()) {
      if (!newest_rejected || *revision > *newest_rejected) {
        newest_rejected = revision;
        found.rejected = entry->path().string() + " was skipped because " + problem;
      }
      continue;
    }
    newest = revision;
    found.prefix = entry->path();
  }
  return found;
}

absl::Status ExplicitError(const char* variable, const std::string& value, const std::string& problem) {
  return absl::FailedPreconditionError(std::string(variable) + " names an unusable runtime, " + value + ": " + problem);
}

std::string Environment(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

bool Contains(const std::string& search_path, const std::string& directory) {
  for (size_t begin = 0; begin <= search_path.size();) {
    const auto end = std::min(search_path.find(':', begin), search_path.size());
    if (search_path.compare(begin, end - begin, directory) == 0)
      return true;
    begin = end + 1;
  }
  return false;
}

std::string Prepended(const std::string& directory, const std::string& search_path) {
  return search_path.empty() ? directory : directory + ":" + search_path;
}

std::string OsVersion() {
  for (const char* path : {"/etc/os-release", "/usr/lib/os-release"}) {
    std::ifstream release(path);
    for (std::string line; std::getline(release, line);) {
      if (line.rfind("VERSION_ID=", 0) != 0)
        continue;
      auto value = line.substr(sizeof("VERSION_ID=") - 1);
      if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
        value = value.substr(1, value.size() - 2);
      return value;
    }
  }
  return "";
}

fs::path CacheRoot() {
  if (const auto cache = Environment("XDG_CACHE_HOME"); !cache.empty())
    return fs::path(cache) / "hstream";
  if (const auto home = Environment("HOME"); !home.empty())
    return fs::path(home) / ".cache" / "hstream";
  return {};
}

// The path of the already loaded shared object whose file name starts with
// `stem`, or empty. A program that links MIGraphX has its core mapped before
// main() runs.
fs::path LoadedLibrary(const char* stem) {
  struct Search {
    const char* stem;
    fs::path path;
  } search{stem, {}};
  ::dl_iterate_phdr(
      +[](struct dl_phdr_info* info, size_t, void* data) {
        auto* search = static_cast<Search*>(data);
        if (!info->dlpi_name || !*info->dlpi_name)
          return 0;
        const fs::path path(info->dlpi_name);
        if (path.filename().string().rfind(search->stem, 0) != 0)
          return 0;
        search->path = path;
        return 1;
      },
      &search);
  return search.path;
}
} // namespace

absl::StatusOr<AmdRuntimeSelection> FindAmdRuntime(const AmdRuntimeQuery& query) {
  AmdRuntimeSelection selection;

  if (!query.explicit_va.empty()) {
    const fs::path prefix(query.explicit_va);
    if (!prefix.is_absolute())
      return ExplicitError(kExplicitVa, query.explicit_va, "it is not an absolute path");
    if (const auto problem = UnusableVa(prefix, query); !problem.empty())
      return ExplicitError(kExplicitVa, query.explicit_va, problem);
    selection.va = prefix;
  } else if (query.cache_root.empty()) {
    selection.notes.push_back("no private VA runtime: neither XDG_CACHE_HOME nor HOME is set");
  } else if (query.os_version.empty()) {
    selection.notes.push_back("no private VA runtime: os-release has no VERSION_ID");
  } else {
    auto found = Newest(query.cache_root, "gstva-" + query.os_version + "-r", [&](const fs::path& prefix) {
      return UnusableVa(prefix, query);
    });
    selection.va = found.prefix;
    if (found.prefix.empty())
      selection.notes.push_back(
          "no private VA runtime: " +
          (found.rejected.empty()
               ? "none is installed for release " + query.os_version + " under " + query.cache_root.string()
               : found.rejected));
  }

  // A program that does not load MIGraphX has no core to replace, whatever
  // the environment says.
  if (query.migraphx_core.empty())
    return selection;
  if (!query.explicit_migraphx.empty()) {
    const fs::path prefix(query.explicit_migraphx);
    if (!prefix.is_absolute())
      return ExplicitError(kExplicitMigraphx, query.explicit_migraphx, "it is not an absolute path");
    if (const auto problem = UnusableMigraphx(prefix, query, &selection.migraphx_sdk); !problem.empty())
      return ExplicitError(kExplicitMigraphx, query.explicit_migraphx, problem);
    selection.migraphx = prefix;
  } else if (!query.cache_root.empty()) {
    fs::path sdk;
    auto found = Newest(query.cache_root, "migraphx-core-r", [&](const fs::path& prefix) {
      fs::path candidate_sdk;
      auto problem = UnusableMigraphx(prefix, query, &candidate_sdk);
      if (problem.empty())
        sdk = candidate_sdk;
      return problem;
    });
    selection.migraphx = found.prefix;
    if (!found.prefix.empty())
      selection.migraphx_sdk = sdk;
    else if (!found.rejected.empty())
      selection.notes.push_back("no private MIGraphX core: " + found.rejected);
  }
  return selection;
}

absl::Status ApplyAmdRuntime(const AmdRuntimeSelection& selection, char** argv) {
  // Set by the first pass. The loader has already chosen the libraries.
  if (!Environment(kActive).empty())
    return absl::OkStatus();
  if (selection.va.empty() && selection.migraphx.empty())
    return absl::OkStatus();

  auto library_path = Environment("LD_LIBRARY_PATH");
  // GStreamer prefers the versioned variable; inherit the legacy one once.
  const auto versioned = Environment("GST_PLUGIN_PATH_1_0");
  auto plugin_path = versioned.empty() ? Environment("GST_PLUGIN_PATH") : versioned;
  // A caller that launched through a runtime's own `run` script chose those
  // libraries before this process started.
  bool supplied = true;
  // Later entries are prepended first, so the VA runtime ends up leading.
  if (!selection.migraphx.empty()) {
    const auto core = (selection.migraphx / "lib").string();
    if (!Contains(library_path, core)) {
      supplied = false;
      // The SDK's own libraries follow the private core, as in its launcher:
      // the core loads the SDK's GPU module and API libraries by name.
      library_path = Prepended((selection.migraphx_sdk / "lib").string(), library_path);
      library_path = Prepended((selection.migraphx_sdk / "lib/migraphx/lib").string(), library_path);
      library_path = Prepended(core, library_path);
    }
  }
  if (!selection.va.empty()) {
    const auto library = (selection.va / "lib").string(), plugins = (selection.va / "plugins").string();
    if (!Contains(library_path, library) || !Contains(plugin_path, plugins)) {
      supplied = false;
      if (!Contains(library_path, library))
        library_path = Prepended(library, library_path);
      if (!Contains(plugin_path, plugins))
        plugin_path = Prepended(plugins, plugin_path);
    }
  }
  if (::setenv(kActive, "1", 1) != 0)
    return absl::InternalError(std::string("Cannot record the active AMD runtime: ") + std::strerror(errno));
  if (supplied)
    return absl::OkStatus();

  if (::setenv("LD_LIBRARY_PATH", library_path.c_str(), 1) != 0 ||
      (!selection.va.empty() && ::setenv("GST_PLUGIN_PATH_1_0", plugin_path.c_str(), 1) != 0))
    return absl::InternalError(std::string("Cannot select the private AMD runtime: ") + std::strerror(errno));
  // /proc/self/exe is the running binary even when argv[0] is a bare name.
  // argv is passed through so runfiles and usage text keep their program name.
  ::execv("/proc/self/exe", argv);
  return absl::InternalError(std::string("Cannot re-execute with the private AMD runtime: ") + std::strerror(errno));
}

absl::Status UseAmdRuntime(char** argv, std::vector<std::string>* notes) {
  notes->clear();
  if (!Environment(kActive).empty())
    return absl::OkStatus();
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  AmdRuntimeQuery query;
  query.explicit_va = Environment(kExplicitVa);
  query.explicit_migraphx = Environment(kExplicitMigraphx);
  query.cache_root = CacheRoot();
  query.os_version = OsVersion();
  query.gstreamer_core = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
  query.migraphx_core = LoadedLibrary("libmigraphx.so.");
  auto selection = FindAmdRuntime(query);
  if (!selection.ok())
    return selection.status();
  *notes = selection->notes;
  return ApplyAmdRuntime(*selection, argv);
}

} // namespace hm::gpu
