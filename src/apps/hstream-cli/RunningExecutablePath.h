#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace hm::pipeline_internal {

// The file this process runs, as the kernel names it, or else the command it was started by when
// that names a path. Nothing when neither can be read.
inline std::optional<std::filesystem::path> running_executable_path(const char* argv0) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (ec && argv0 && std::string(argv0).find('/') != std::string::npos) {
    exe = fs::canonical(argv0, ec);
  }
  if (ec || exe.empty())
    return std::nullopt;
  return exe;
}

} // namespace hm::pipeline_internal
