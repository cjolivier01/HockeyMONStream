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
// Holds the ID of the process that re-executed itself. A child inherits the
// variable but not the ID, so it selects for itself instead of being mistaken
// for the re-executed process.
constexpr char kReexecuted[] = "HSTREAM_AMD_RUNTIME_PID";
constexpr char kGstVa[] = "libgstva-1.0.so.0";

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

// The same file, however each path reaches it: symlinks and hard links count.
bool SameFile(const fs::path& first, const fs::path& second) {
  if (first.empty() || second.empty())
    return false;
  std::error_code error;
  return fs::equivalent(first, second, error) && !error;
}

// `file` resolves to somewhere below `root`.
bool Below(const fs::path& file, const fs::path& root) {
  std::error_code error;
  const auto resolved = fs::weakly_canonical(file, error);
  if (error)
    return false;
  const auto base = fs::weakly_canonical(root, error);
  if (error)
    return false;
  const auto relative = resolved.lexically_relative(base);
  return !relative.empty() && relative.native().rfind("..", 0) != 0;
}

// The prefix of the private runtime that provides `library`, as the recipes
// lay one out: <prefix>/lib/<name>, beside a build-info.txt that has `key`.
// Empty for a library from anywhere else, the installed one included.
fs::path PrivatePrefix(const fs::path& library, const std::string& key) {
  if (library.empty())
    return {};
  std::error_code error;
  const auto absolute = fs::absolute(library, error);
  if (error)
    return {};
  const auto prefix = absolute.lexically_normal().parent_path().parent_path();
  if (!SameFile(library, prefix / "lib" / library.filename()) || !BuildInfo(prefix, key))
    return {};
  return prefix;
}

// Lower-case hexadecimal SHA-256 of the file, or empty when it cannot be read.
std::string Sha256(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return "";
  GChecksum* checksum = g_checksum_new(G_CHECKSUM_SHA256);
  std::string buffer(1 << 20, '\0');
  while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || input.gcount() > 0)
    g_checksum_update(checksum, reinterpret_cast<const guchar*>(buffer.data()), input.gcount());
  std::string digest = input.bad() ? "" : g_checksum_get_string(checksum);
  g_checksum_free(checksum);
  return digest;
}

// Empty when the prefix is usable, otherwise what is wrong with it.
std::string UnusableVa(const fs::path& prefix, const AmdRuntimeQuery& query) {
  if (!IsFile(prefix / "lib" / kGstVa))
    return std::string("it has no lib/") + kGstVa;
  if (!IsFile(prefix / "plugins/libgstva.so"))
    return "it has no plugins/libgstva.so";
  const auto built = BuildInfo(prefix, "GStreamer core: ");
  if (!built)
    return "its build-info.txt does not name a GStreamer core";
  return *built == query.gstreamer_core ? "" : "it was built for GStreamer " + *built + ", not " + query.gstreamer_core;
}

// The core library the SDK itself provides to this process. That is the loaded
// core, unless a private one is loaded in its place: then it is the file of
// that name beside the API library, or in the nested directory AMD's packages
// use. Empty when it cannot be found.
fs::path SdkCore(const AmdLoadedLibraries& loaded, bool private_core_loaded) {
  if (!private_core_loaded)
    return loaded.migraphx_core;
  const auto name = loaded.migraphx_core.filename();
  const auto directory = loaded.migraphx_api.parent_path();
  for (const auto& candidate : {directory / "migraphx/lib" / name, directory / name})
    if (IsFile(candidate))
      return candidate;
  return {};
}

// The private core replaces one library of one SDK. It is usable only beside
// the SDK it was built against, only as the library that SDK loads, and only
// while the core the SDK provides now is the one it was built from.
std::string UnusableMigraphx(
    const fs::path& prefix,
    const AmdRuntimeQuery& query,
    const fs::path& sdk_core,
    fs::path* sdk) {
  const auto library = query.loaded.migraphx_core.filename();
  if (!IsFile(prefix / "lib" / library))
    return "it has no lib/" + library.string();
  const auto built = BuildInfo(prefix, "SDK: ");
  if (!built || built->empty())
    return "its build-info.txt does not name an SDK";
  // The API library always comes from the SDK, whichever core is loaded.
  if (!Below(query.loaded.migraphx_api, *built))
    return "it was built against " + *built + ", not the SDK that provides " + query.loaded.migraphx_api.string();
  const auto recorded = BuildInfo(prefix, "SDK core SHA256: ");
  if (!recorded || recorded->empty())
    return "its build-info.txt does not record the SDK library it replaces";
  // Hash what the SDK provides now. A recorded path can name a file that is
  // still on disk after the SDK's symlink has moved to another build.
  if (sdk_core.empty())
    return "the SDK core it replaces cannot be found beside " + query.loaded.migraphx_api.string();
  const auto digest = Sha256(sdk_core);
  if (digest.empty())
    return "the SDK core it replaces, " + sdk_core.string() + ", cannot be read";
  if (digest != *recorded)
    return "the SDK core it replaces, " + sdk_core.string() + ", is not the one it was built from";
  std::error_code error;
  *sdk = fs::weakly_canonical(*built, error);
  return error ? "its SDK cannot be resolved" : "";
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

// A private runtime is in effect, cannot be used, and nothing replaces it. It
// is mapped, or will be, so selecting nothing would not fall back to the
// installed library.
absl::Status InUseError(const char* what, const fs::path& prefix, const std::string& problem, const char* target) {
  return absl::FailedPreconditionError(
      std::string("The private ") + what + " in use, " + prefix.string() + ", cannot be used: " + problem +
      ". Start without it, or build a current one with `make " + target + "`.");
}

// Unset and empty differ: GStreamer reads an empty GST_PLUGIN_PATH_1_0 as its
// plugin path and then ignores GST_PLUGIN_PATH.
std::optional<std::string> Variable(const char* name) {
  const char* value = std::getenv(name);
  return value ? std::optional<std::string>(value) : std::nullopt;
}

std::vector<std::string> Split(const std::string& search_path) {
  std::vector<std::string> entries;
  if (search_path.empty())
    return entries;
  for (size_t begin = 0; begin <= search_path.size();) {
    const auto end = std::min(search_path.find(':', begin), search_path.size());
    entries.push_back(search_path.substr(begin, end - begin));
    begin = end + 1;
  }
  return entries;
}

bool Contains(const std::vector<std::string>& entries, const std::string& directory) {
  return std::find(entries.begin(), entries.end(), directory) != entries.end();
}

// The file a later load of `name` gets: the first directory on the path that
// has one wins, however many list it. Empty when none does.
fs::path FirstProvider(const std::vector<std::string>& entries, const std::string& name) {
  for (const auto& entry : entries)
    if (IsFile(fs::path(entry) / name))
      return fs::path(entry) / name;
  return {};
}

// `front`, then every other entry in its original order.
std::string MovedToFront(const std::vector<std::string>& front, const std::vector<std::string>& entries) {
  std::string joined;
  auto append = [&joined](const std::string& entry) {
    if (!joined.empty())
      joined += ':';
    joined += entry;
  };
  for (const auto& entry : front)
    append(entry);
  for (const auto& entry : entries)
    if (!Contains(front, entry))
      append(entry);
  return joined;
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
  if (const auto cache = Variable("XDG_CACHE_HOME"); cache && !cache->empty())
    return fs::path(*cache) / "hstream";
  if (const auto home = Variable("HOME"); home && !home->empty())
    return fs::path(*home) / ".cache" / "hstream";
  return {};
}
} // namespace

AmdLoadedLibraries LoadedAmdLibraries() {
  AmdLoadedLibraries loaded;
  // The loader lists objects in the order symbol lookup searches them, so the
  // first mapping of a library is the one in use. Later ones are not recorded.
  ::dl_iterate_phdr(
      +[](struct dl_phdr_info* info, size_t, void* data) {
        auto* loaded = static_cast<AmdLoadedLibraries*>(data);
        if (!info->dlpi_name || !*info->dlpi_name)
          return 0;
        const fs::path path(info->dlpi_name);
        const auto name = path.filename().string();
        if (name.rfind("libgstva-1.0.so", 0) == 0) {
          if (loaded->gstva.empty())
            loaded->gstva = path;
        } else if (name.rfind("libmigraphx_c.so", 0) == 0) {
          if (loaded->migraphx_api.empty())
            loaded->migraphx_api = path;
        } else if (name == "libmigraphx.so" || name.rfind("libmigraphx.so.", 0) == 0) {
          // The unversioned name too: a preload can map the core through it.
          if (loaded->migraphx_core.empty())
            loaded->migraphx_core = path;
        }
        return 0;
      },
      &loaded);
  return loaded;
}

absl::StatusOr<AmdRuntimeSelection> FindAmdRuntime(const AmdRuntimeQuery& query) {
  AmdRuntimeSelection selection;

  // The VA library in effect: the one mapped, or for a program that has not
  // mapped it yet, the one a plugin will get from LD_LIBRARY_PATH.
  const auto gstva = query.loaded.gstva.empty() ? FirstProvider(Split(query.library_path), kGstVa) : query.loaded.gstva;
  // The runtime it belongs to, when the caller already put one in effect by
  // starting through its launcher or exporting its paths.
  const auto supplied_va = PrivatePrefix(gstva, "GStreamer core: ");
  const auto supplied_va_problem = supplied_va.empty() ? std::string() : UnusableVa(supplied_va, query);
  if (!query.explicit_va.empty()) {
    const fs::path prefix(query.explicit_va);
    if (!prefix.is_absolute())
      return ExplicitError(kExplicitVa, query.explicit_va, "it is not an absolute path");
    if (const auto problem = UnusableVa(prefix, query); !problem.empty())
      return ExplicitError(kExplicitVa, query.explicit_va, problem);
    selection.va = prefix;
  } else if (!supplied_va.empty() && supplied_va_problem.empty()) {
    selection.va = supplied_va;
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
  if (selection.va.empty() && !supplied_va.empty())
    return InUseError("VA runtime", supplied_va, supplied_va_problem, "private-amd-gstreamer");
  selection.va_in_use = !selection.va.empty() && SameFile(gstva, selection.va / "lib" / kGstVa);

  // A program that does not load MIGraphX has no core to replace, whatever
  // the environment says.
  if (query.loaded.migraphx_core.empty() || query.loaded.migraphx_api.empty())
    return selection;
  // The loaded core is already a private one when the caller started through
  // a core's launcher. The API library still comes from the SDK.
  const auto supplied_core = PrivatePrefix(query.loaded.migraphx_core, "SDK: ");
  const auto sdk_core = SdkCore(query.loaded, !supplied_core.empty());
  fs::path supplied_sdk;
  const auto supplied_core_problem =
      supplied_core.empty() ? std::string() : UnusableMigraphx(supplied_core, query, sdk_core, &supplied_sdk);
  if (!query.explicit_migraphx.empty()) {
    const fs::path prefix(query.explicit_migraphx);
    if (!prefix.is_absolute())
      return ExplicitError(kExplicitMigraphx, query.explicit_migraphx, "it is not an absolute path");
    if (const auto problem = UnusableMigraphx(prefix, query, sdk_core, &selection.migraphx_sdk); !problem.empty())
      return ExplicitError(kExplicitMigraphx, query.explicit_migraphx, problem);
    selection.migraphx = prefix;
  } else if (!supplied_core.empty() && supplied_core_problem.empty()) {
    selection.migraphx = supplied_core;
    selection.migraphx_sdk = supplied_sdk;
  } else if (!query.cache_root.empty()) {
    fs::path sdk;
    auto found = Newest(query.cache_root, "migraphx-core-r", [&](const fs::path& prefix) {
      fs::path candidate_sdk;
      auto problem = UnusableMigraphx(prefix, query, sdk_core, &candidate_sdk);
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
  if (selection.migraphx.empty() && !supplied_core.empty())
    return InUseError("MIGraphX core", supplied_core, supplied_core_problem, "private-amd-migraphx");
  selection.migraphx_in_use = !selection.migraphx.empty() &&
      SameFile(query.loaded.migraphx_core, selection.migraphx / "lib" / query.loaded.migraphx_core.filename());
  return selection;
}

absl::Status ApplyAmdRuntime(const AmdRuntimeSelection& selection, char** argv) {
  const std::string self = std::to_string(static_cast<long>(::getpid()));
  const auto marker = Variable(kReexecuted);
  const bool reexecuted = marker && *marker == self;
  // Whoever it named, it must not reach this process's children.
  if (marker)
    ::unsetenv(kReexecuted);

  const auto library_variable = Variable("LD_LIBRARY_PATH");
  const auto library_path = Split(library_variable.value_or(""));
  // GStreamer reads the versioned variable when it is set, even to nothing,
  // and the legacy one only otherwise.
  const auto versioned = Variable("GST_PLUGIN_PATH_1_0");
  const auto plugin_path = Split(versioned ? *versioned : Variable("GST_PLUGIN_PATH").value_or(""));

  std::vector<std::string> front;
  std::string lost;
  bool plugins_first = true;
  if (!selection.va.empty()) {
    if (!selection.va_in_use) {
      front.push_back((selection.va / "lib").string());
      lost += " the VA library";
    }
    // Plugins of the same name are taken in path order.
    plugins_first = !plugin_path.empty() && plugin_path.front() == (selection.va / "plugins").string();
  }
  if (!selection.migraphx.empty() && !selection.migraphx_in_use) {
    // The SDK's own libraries follow the private core, as in its launcher:
    // the core loads the SDK's GPU module and API libraries by name.
    front.push_back((selection.migraphx / "lib").string());
    front.push_back((selection.migraphx_sdk / "lib/migraphx/lib").string());
    front.push_back((selection.migraphx_sdk / "lib").string());
    lost += " the MIGraphX core";
  }
  if (front.empty() && plugins_first)
    return absl::OkStatus();
  if (reexecuted)
    return absl::FailedPreconditionError(
        "The private AMD runtime was put first on the search paths, but the process still did not get" +
        (lost.empty() ? std::string(" its plugin path") : lost) +
        ". LD_LIBRARY_PATH or GST_PLUGIN_PATH_1_0 is being overridden for this program.");

  // Every failure below leaves the environment as it was found.
  const auto restore = [&](const std::string& message, int error) {
    ::unsetenv(kReexecuted);
    library_variable ? ::setenv("LD_LIBRARY_PATH", library_variable->c_str(), 1) : ::unsetenv("LD_LIBRARY_PATH");
    versioned ? ::setenv("GST_PLUGIN_PATH_1_0", versioned->c_str(), 1) : ::unsetenv("GST_PLUGIN_PATH_1_0");
    return absl::InternalError(message + std::strerror(error));
  };
  if (::setenv(kReexecuted, self.c_str(), 1) != 0)
    return restore("Cannot mark the re-executed process: ", errno);
  if (!front.empty() && ::setenv("LD_LIBRARY_PATH", MovedToFront(front, library_path).c_str(), 1) != 0)
    return restore("Cannot select the private AMD runtime: ", errno);
  if (!selection.va.empty() &&
      ::setenv("GST_PLUGIN_PATH_1_0", MovedToFront({(selection.va / "plugins").string()}, plugin_path).c_str(), 1) != 0)
    return restore("Cannot select the private AMD runtime: ", errno);
  // /proc/self/exe is the running binary even when argv[0] is a bare name.
  // argv is passed through so runfiles and usage text keep their program name.
  ::execv("/proc/self/exe", argv);
  return restore("Cannot re-execute with the private AMD runtime: ", errno);
}

absl::Status UseAmdRuntime(char** argv, std::vector<std::string>* notes) {
  notes->clear();
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  AmdRuntimeQuery query;
  query.explicit_va = Variable(kExplicitVa).value_or("");
  query.explicit_migraphx = Variable(kExplicitMigraphx).value_or("");
  query.cache_root = CacheRoot();
  query.os_version = OsVersion();
  query.gstreamer_core = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
  query.library_path = Variable("LD_LIBRARY_PATH").value_or("");
  query.loaded = LoadedAmdLibraries();
  auto selection = FindAmdRuntime(query);
  if (!selection.ok())
    return selection.status();
  *notes = selection->notes;
  return ApplyAmdRuntime(*selection, argv);
}

} // namespace hm::gpu
