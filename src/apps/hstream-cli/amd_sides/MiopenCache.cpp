#include "src/apps/hstream-cli/amd_sides/MiopenCache.h"

#include <glib.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

// Whether the process may make an entry in the directory `path`: write it and search it.
bool TakesAnEntry(const fs::path& path) {
  return ::access(path.c_str(), W_OK | X_OK) == 0;
}

// Why the kernel databases of `directory`, which is there, cannot all be written; nothing where they can.
// `shown` is how the directory is named in the words.
std::optional<std::string> Databases(const fs::path& directory, const std::string& shown) {
  std::error_code error;
  for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error)) {
    if (entry->path().extension() != ".ukdb" || !entry->is_regular_file(error))
      continue;
    if (::access(entry->path().c_str(), R_OK | W_OK) != 0)
      return "its kernel database " + shown + entry->path().filename().string() + " cannot be written";
  }
  if (error)
    return shown.empty() ? std::string("it cannot be read") : "its directory " + shown + " cannot be read";
  return std::nullopt;
}

// Whether a directory's name begins as a version of the library does: digits, a dot, digits, a dot, digits.
bool NamedAsAVersion(const std::string& name) {
  size_t at = 0;
  for (int part = 0; part < 3; ++part) {
    const size_t digits = name.find_first_not_of("0123456789", at);
    if (digits == at || (part < 2 && (digits == std::string::npos || name[digits] != '.')))
      return false;
    at = digits == std::string::npos ? name.size() : digits + 1;
  }
  return true;
}
} // namespace

fs::path MiopenKernelCache() {
  if (const char* named = std::getenv("MIOPEN_CUSTOM_CACHE_DIR"); named && *named)
    return named;
  // The home as the environment names it now, which is what a library reads; the account's where it
  // names none.
  const char* home = std::getenv("HOME");
  return fs::path(home && *home ? home : g_get_home_dir()) / ".cache" / "miopen";
}

std::optional<std::string> MiopenCannotKeepKernels(const fs::path& named) {
  std::error_code error;
  // A name that does not begin at the root begins where the process stands.
  const fs::path directory = fs::absolute(named, error).lexically_normal();
  const fs::file_status status = fs::status(directory, error);
  if (fs::exists(status)) {
    if (!fs::is_directory(status))
      return "it is not a directory";
    if (!TakesAnEntry(directory))
      return "it cannot be written";
    if (auto databases = Databases(directory, ""))
      return databases;
    for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error)) {
      const std::string name = entry->path().filename().string();
      if (!NamedAsAVersion(name) || !entry->is_directory(error))
        continue;
      if (!TakesAnEntry(entry->path()))
        return "its directory " + name + " cannot be written";
      if (auto databases = Databases(entry->path(), name + "/"))
        return databases;
    }
    return error ? std::optional<std::string>("it cannot be read") : std::nullopt;
  }
  // It is not there: MIOpen makes it, below the nearest directory that is.
  for (fs::path above = directory.parent_path(); !above.empty(); above = above.parent_path()) {
    const fs::file_status found = fs::status(above, error);
    if (fs::exists(found)) {
      if (!fs::is_directory(found))
        return "it is not there and " + above.string() + " is not a directory";
      if (!TakesAnEntry(above))
        return "it is not there and cannot be made: " + above.string() + " cannot be written";
      return std::nullopt;
    }
    if (above == above.parent_path())
      break;
  }
  return "it is not there and no directory above it is";
}

absl::Status RequireMiopenKernelCache() {
  // A name MIOpen does not take as it is written.
  if (const char* named = std::getenv("MIOPEN_CUSTOM_CACHE_DIR"); named && std::strchr(named, '~'))
    return absl::FailedPreconditionError(
        std::string("MIOPEN_CUSTOM_CACHE_DIR names ") + named +
        ": MIOpen reads each `~` of a name as the account's home, and the directory it then keeps its kernel "
        "cache in is not looked at here. Name the directory by its full path (hm::application::PrepareModels)");
  const fs::path directory = MiopenKernelCache();
  const auto why = MiopenCannotKeepKernels(directory);
  if (!why)
    return absl::OkStatus();
  return absl::FailedPreconditionError(
      "MIOpen cannot keep its kernel cache in " + directory.string() + " (" + *why +
      "): a model would run without it and give wrong results. Name a directory the launch can write in "
      "MIOPEN_CUSTOM_CACHE_DIR (hm::application::PrepareModels)");
}

} // namespace hm::application::amd
