#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace hm::pipeline_internal {

// The file a configuration names for one of its assets: `raw` with a leading $HOME, ${HOME} or ~ read as
// the home directory, from `base` where it is not absolute, and normalised by its text alone. The
// application's own files and the sides of its seams read a pipeline document's file names by this.
inline std::filesystem::path resolve_asset_config_path(const std::string& raw, const std::filesystem::path& base) {
  namespace fs = std::filesystem;
  fs::path path;
  const char* home = std::getenv("HOME");
  if (home != nullptr && *home != '\0' && (raw == "$HOME" || raw == "${HOME}" || raw == "~")) {
    path = home;
  } else if (home != nullptr && *home != '\0' && raw.rfind("$HOME/", 0) == 0) {
    path = fs::path(home) / raw.substr(6);
  } else if (home != nullptr && *home != '\0' && raw.rfind("${HOME}/", 0) == 0) {
    path = fs::path(home) / raw.substr(8);
  } else if (home != nullptr && *home != '\0' && raw.rfind("~/", 0) == 0) {
    path = fs::path(home) / raw.substr(2);
  } else {
    path = raw;
  }
  if (!path.is_absolute())
    path = base / path;
  return path.lexically_normal();
}

} // namespace hm::pipeline_internal
