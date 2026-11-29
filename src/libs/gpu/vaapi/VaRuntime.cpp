#include "hstream/src/libs/gpu/vaapi/VaRuntime.h"

#include <gst/gst.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

namespace hm::gpu {
namespace {
namespace fs = std::filesystem;

constexpr char kExplicit[] = "HSTREAM_AMD_VA_RUNTIME";
constexpr char kActive[] = "HSTREAM_AMD_VA_RUNTIME_ACTIVE";
constexpr char kCoreLine[] = "GStreamer core: ";

bool IsFile(const fs::path& path) {
  std::error_code error;
  return fs::is_regular_file(path, error);
}

// Empty when the prefix is usable, otherwise what is wrong with it.
std::string Unusable(const fs::path& prefix, const std::string& gstreamer_core) {
  if (!IsFile(prefix / "lib/libgstva-1.0.so.0"))
    return "it has no lib/libgstva-1.0.so.0";
  if (!IsFile(prefix / "plugins/libgstva.so"))
    return "it has no plugins/libgstva.so";
  std::ifstream info(prefix / "build-info.txt");
  for (std::string line; std::getline(info, line);) {
    if (line.rfind(kCoreLine, 0) != 0)
      continue;
    const auto built = line.substr(sizeof(kCoreLine) - 1);
    return built == gstreamer_core ? "" : "it was built for GStreamer " + built + ", not " + gstreamer_core;
  }
  return "its build-info.txt does not name a GStreamer core";
}

// The recipe revision of "gstva-<os>-r<N>", or nothing for any other name.
std::optional<unsigned long> Revision(const std::string& name, const std::string& os_version) {
  const std::string stem = "gstva-" + os_version + "-r";
  if (name.size() <= stem.size() || name.compare(0, stem.size(), stem) != 0)
    return std::nullopt;
  const auto digits = name.substr(stem.size());
  if (digits.size() > 9 || digits.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  return std::stoul(digits);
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
} // namespace

absl::StatusOr<VaRuntimeSelection> FindVaRuntime(const VaRuntimeQuery& query) {
  if (!query.explicit_prefix.empty()) {
    const fs::path prefix(query.explicit_prefix);
    if (!prefix.is_absolute())
      return absl::InvalidArgumentError(std::string(kExplicit) + " must be an absolute path: " + prefix.string());
    if (const auto problem = Unusable(prefix, query.gstreamer_core); !problem.empty())
      return absl::FailedPreconditionError(
          std::string(kExplicit) + " names an unusable VA runtime, " + prefix.string() + ": " + problem);
    return VaRuntimeSelection{prefix, ""};
  }
  if (query.cache_root.empty())
    return VaRuntimeSelection{{}, "neither XDG_CACHE_HOME nor HOME is set"};
  if (query.os_version.empty())
    return VaRuntimeSelection{{}, "os-release has no VERSION_ID"};

  std::optional<unsigned long> newest;
  fs::path selected;
  std::string rejected;
  std::error_code error;
  for (fs::directory_iterator entry(query.cache_root, error), end; !error && entry != end; entry.increment(error)) {
    const auto revision = Revision(entry->path().filename().string(), query.os_version);
    if (!revision || (newest && *revision <= *newest))
      continue;
    if (const auto problem = Unusable(entry->path(), query.gstreamer_core); !problem.empty()) {
      // A newer recipe that cannot be used must not hide an older one that can.
      rejected = entry->path().string() + " was skipped because " + problem;
      continue;
    }
    newest = revision;
    selected = entry->path();
  }
  if (newest)
    return VaRuntimeSelection{selected, ""};
  if (!rejected.empty())
    return VaRuntimeSelection{{}, rejected};
  return VaRuntimeSelection{
      {}, "none is installed for release " + query.os_version + " under " + query.cache_root.string()};
}

absl::Status UseVaRuntime(char** argv, std::string* note) {
  note->clear();
  // Set by the first pass. The loader has already chosen the libraries.
  if (!Environment(kActive).empty())
    return absl::OkStatus();

  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  VaRuntimeQuery query;
  query.explicit_prefix = Environment(kExplicit);
  query.cache_root = CacheRoot();
  query.os_version = OsVersion();
  query.gstreamer_core = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
  auto selection = FindVaRuntime(query);
  if (!selection.ok())
    return selection.status();
  if (selection->prefix.empty()) {
    *note = selection->note;
    return absl::OkStatus();
  }

  const auto library = (selection->prefix / "lib").string();
  const auto plugins = (selection->prefix / "plugins").string();
  const auto library_path = Environment("LD_LIBRARY_PATH");
  // GStreamer prefers the versioned variable; inherit the legacy one once.
  const auto versioned = Environment("GST_PLUGIN_PATH_1_0");
  const auto plugin_path = versioned.empty() ? Environment("GST_PLUGIN_PATH") : versioned;
  const bool supplied = Contains(library_path, library) && Contains(plugin_path, plugins);
  if (::setenv(kActive, selection->prefix.c_str(), 1) != 0)
    return absl::InternalError(std::string("Cannot record the active VA runtime: ") + std::strerror(errno));
  // A caller that already launched through the runtime's own `run` script
  // chose these libraries before this process started.
  if (supplied)
    return absl::OkStatus();

  if (::setenv("LD_LIBRARY_PATH", Prepended(library, library_path).c_str(), 1) != 0 ||
      ::setenv("GST_PLUGIN_PATH_1_0", Prepended(plugins, plugin_path).c_str(), 1) != 0)
    return absl::InternalError(std::string("Cannot select the private VA runtime: ") + std::strerror(errno));
  // /proc/self/exe is the running binary even when argv[0] is a bare name.
  // argv is passed through so runfiles and usage text keep their program name.
  ::execv("/proc/self/exe", argv);
  return absl::InternalError(
      "Cannot re-execute with the private VA runtime " + selection->prefix.string() + ": " + std::strerror(errno));
}

} // namespace hm::gpu
