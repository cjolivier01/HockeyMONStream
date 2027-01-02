#include "hstream/src/libs/assets/AssetManager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <curl/curl.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <poll.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

extern char** environ;

namespace hm::assets {

absl::Status internal::fsync_asset_parent_directory(const std::filesystem::path& target) {
  if (const char* injected = std::getenv("HM_TEST_ASSET_DIRECTORY_FSYNC_FAILURE");
      injected != nullptr && std::string(injected) == "1") {
    return absl::InternalError("Injected asset directory fsync failure");
  }
  const int directory = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory < 0)
    return absl::InternalError("Unable to open asset directory for fsync: " + std::string(std::strerror(errno)));
  if (::fsync(directory) != 0) {
    const std::string message = std::strerror(errno);
    ::close(directory);
    return absl::InternalError("Unable to fsync asset directory: " + message);
  }
  if (::close(directory) != 0)
    return absl::InternalError("Unable to close asset directory after fsync: " + std::string(std::strerror(errno)));
  return absl::OkStatus();
}

namespace {

namespace fs = std::filesystem;

constexpr size_t kMaximumGithubTokenBytes = 16 * 1024;
constexpr auto kChildReapTimeout = std::chrono::milliseconds(500);

std::string trim_whitespace(std::string value) {
  const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c); });
  const auto last =
      std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) { return std::isspace(c); }).base();
  if (first >= last)
    return {};
  return std::string(first, last);
}

bool is_github_token_environment_variable(const char* value) {
  return std::strncmp(value, "GH_TOKEN=", std::strlen("GH_TOKEN=")) == 0 ||
      std::strncmp(value, "GITHUB_TOKEN=", std::strlen("GITHUB_TOKEN=")) == 0;
}

bool reap_child_until(pid_t child, int* status, std::chrono::steady_clock::time_point deadline) {
  while (true) {
    const pid_t waited = ::waitpid(child, status, WNOHANG);
    if (waited == child) {
      if (WIFEXITED(*status) || WIFSIGNALED(*status))
        return true;
      continue;
    }
    if (waited < 0) {
      if (errno == EINTR)
        continue;
      return errno == ECHILD;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline)
      return false;
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    ::poll(nullptr, 0, static_cast<int>(std::min(remaining, std::chrono::milliseconds(10)).count()));
  }
}

class AsyncChildReaper {
 public:
  bool Start() {
    try {
      worker_ = std::thread([this]() { Run(); });
      return true;
    } catch (const std::system_error&) {
      return false;
    }
  }

  bool Reserve() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (child_count_ + reservations_ >= children_.size())
      return false;
    ++reservations_;
    return true;
  }

  void Release() {
    std::lock_guard<std::mutex> lock(mutex_);
    --reservations_;
  }

  void Adopt(pid_t child) {
    std::lock_guard<std::mutex> lock(mutex_);
    --reservations_;
    children_[child_count_++] = child;
    condition_.notify_one();
  }

 private:
  void Run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
      condition_.wait(lock, [this]() { return child_count_ != 0; });
      for (size_t index = 0; index < child_count_;) {
        int status = 0;
        const pid_t waited = ::waitpid(children_[index], &status, WNOHANG);
        const bool terminal = waited == children_[index] && (WIFEXITED(status) || WIFSIGNALED(status));
        const bool unavailable = waited < 0 && errno != EINTR;
        if (terminal || unavailable) {
          children_[index] = children_[--child_count_];
          continue;
        }
        ++index;
      }
      if (child_count_ != 0)
        condition_.wait_for(lock, std::chrono::milliseconds(10));
    }
  }

  std::array<pid_t, 128> children_{};
  size_t child_count_{0};
  size_t reservations_{0};
  std::mutex mutex_;
  std::condition_variable condition_;
  std::thread worker_;
};

AsyncChildReaper* async_child_reaper() {
  static AsyncChildReaper* reaper = []() {
    auto* candidate = new (std::nothrow) AsyncChildReaper;
    if (candidate == nullptr || !candidate->Start()) {
      delete candidate;
      return static_cast<AsyncChildReaper*>(nullptr);
    }
    // The process owns this persistent worker. Intentionally retain it so its
    // joinable thread object is never destroyed during static teardown.
    return candidate;
  }();
  return reaper;
}

std::string github_token_from_cli(std::chrono::milliseconds timeout) {
  int output[2];
  if (::pipe2(output, O_CLOEXEC | O_NONBLOCK) != 0)
    return {};

  posix_spawn_file_actions_t actions;
  if (::posix_spawn_file_actions_init(&actions) != 0) {
    ::close(output[0]);
    ::close(output[1]);
    return {};
  }
  const bool actions_ok = ::posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO) == 0 &&
      ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0 &&
      ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
      ::posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1) == 0;
  if (!actions_ok) {
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(output[0]);
    ::close(output[1]);
    return {};
  }

  posix_spawnattr_t attributes;
  if (::posix_spawnattr_init(&attributes) != 0) {
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(output[0]);
    ::close(output[1]);
    return {};
  }
  const bool attributes_ok = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
      ::posix_spawnattr_setpgroup(&attributes, 0) == 0;
  if (!attributes_ok) {
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(output[0]);
    ::close(output[1]);
    return {};
  }

  char executable[] = "gh";
  char auth[] = "auth";
  char token[] = "token";
  char hostname_option[] = "--hostname";
  char hostname[] = "github.com";
  char* arguments[] = {executable, auth, token, hostname_option, hostname, nullptr};
  std::vector<std::string> environment_storage;
  for (char** variable = environ; variable != nullptr && *variable != nullptr; ++variable)
    if (!is_github_token_environment_variable(*variable))
      environment_storage.emplace_back(*variable);
  std::vector<char*> environment;
  environment.reserve(environment_storage.size() + 1);
  for (std::string& variable : environment_storage)
    environment.push_back(variable.data());
  environment.push_back(nullptr);
  AsyncChildReaper* reaper = async_child_reaper();
  if (reaper == nullptr || !reaper->Reserve()) {
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(output[0]);
    ::close(output[1]);
    return {};
  }
  pid_t child = -1;
  const int spawn_status = ::posix_spawnp(&child, executable, &actions, &attributes, arguments, environment.data());
  ::posix_spawnattr_destroy(&attributes);
  ::posix_spawn_file_actions_destroy(&actions);
  ::close(output[1]);
  if (spawn_status != 0) {
    reaper->Release();
    ::close(output[0]);
    return {};
  }

  std::string result;
  bool output_closed = false;
  bool child_exited = false;
  bool failed = false;
  bool force_stop = false;
  int child_status = 0;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!output_closed || !child_exited) {
    if (!output_closed) {
      std::array<char, 1024> buffer{};
      while (true) {
        if (std::chrono::steady_clock::now() >= deadline) {
          failed = true;
          force_stop = true;
          break;
        }
        const ssize_t count = ::read(output[0], buffer.data(), buffer.size());
        if (count > 0) {
          if (result.size() + static_cast<size_t>(count) > kMaximumGithubTokenBytes) {
            failed = true;
            force_stop = true;
            break;
          }
          result.append(buffer.data(), static_cast<size_t>(count));
          continue;
        }
        if (count == 0) {
          output_closed = true;
          break;
        }
        if (errno == EINTR)
          continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
          failed = true;
          output_closed = true;
        }
        break;
      }
    }
    if (force_stop)
      break;

    if (!child_exited) {
      const pid_t waited = ::waitpid(child, &child_status, WNOHANG);
      if (waited == child) {
        child_exited = WIFEXITED(child_status) || WIFSIGNALED(child_status);
      } else if (waited < 0 && errno != EINTR) {
        failed = true;
        child_exited = true;
      }
    }
    if (output_closed && child_exited)
      break;

    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      failed = true;
      force_stop = true;
      break;
    }
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    const int timeout = static_cast<int>(std::min(remaining, std::chrono::milliseconds(50)).count());
    if (output_closed)
      ::poll(nullptr, 0, timeout);
    else {
      pollfd descriptor{output[0], POLLIN | POLLHUP, 0};
      ::poll(&descriptor, 1, timeout);
    }
  }
  if (force_stop) {
    ::kill(-child, SIGKILL);
    if (!child_exited) {
      ::kill(child, SIGKILL);
      child_exited = reap_child_until(child, &child_status, std::chrono::steady_clock::now() + kChildReapTimeout);
      if (!child_exited) {
        reaper->Adopt(child);
        reaper = nullptr;
      }
    }
  }
  if (reaper != nullptr)
    reaper->Release();
  ::close(output[0]);

  if (failed || !child_exited || !WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)
    return {};
  result = trim_whitespace(std::move(result));
  if (std::any_of(result.begin(), result.end(), [](unsigned char c) { return std::isspace(c); }))
    return {};
  return result;
}

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
  return value;
}

bool is_yaml(const fs::path& path) {
  const std::string extension = lowercase(path.extension().string());
  return extension == ".yaml" || extension == ".yml";
}

std::string expand_environment(const std::string& raw) {
  std::string result;
  size_t index = 0;
  if (!raw.empty() && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/')) {
    if (const char* home = std::getenv("HOME"); home != nullptr)
      result += home;
    index = 1;
  }
  while (index < raw.size()) {
    if (raw[index] != '$') {
      result.push_back(raw[index++]);
      continue;
    }
    size_t begin = index + 1;
    size_t end = begin;
    if (begin < raw.size() && raw[begin] == '{') {
      ++begin;
      end = raw.find('}', begin);
      if (end == std::string::npos) {
        result.push_back(raw[index++]);
        continue;
      }
      index = end + 1;
    } else {
      while (end < raw.size() && (std::isalnum(static_cast<unsigned char>(raw[end])) || raw[end] == '_'))
        ++end;
      index = end;
    }
    const std::string name = raw.substr(begin, end - begin);
    if (const char* value = std::getenv(name.c_str()); value != nullptr)
      result += value;
  }
  return result;
}

fs::path resolve_path(const std::string& raw, const fs::path& base) {
  fs::path result(expand_environment(raw));
  if (!result.is_absolute())
    result = base / result;
  return result.lexically_normal();
}

bool enabled(const YAML::Node& node) {
  if (!node || !node.IsMap())
    return true;
  const YAML::Node value = node["enable"];
  if (!value || !value.IsScalar())
    return true;
  try {
    return value.as<int>() != 0;
  } catch (...) {
    try {
      return value.as<bool>();
    } catch (...) {
      return true;
    }
  }
}

void collect_child_configs(const YAML::Node& node, const fs::path& base, std::vector<fs::path>* children) {
  if (!node || !enabled(node))
    return;
  if (node.IsMap()) {
    for (const auto& entry : node) {
      const std::string key = entry.first.as<std::string>();
      if (key == "config-file" && entry.second.IsScalar()) {
        fs::path child = resolve_path(entry.second.as<std::string>(), base);
        if (is_yaml(child))
          children->push_back(std::move(child));
      } else {
        collect_child_configs(entry.second, base, children);
      }
    }
  } else if (node.IsSequence()) {
    for (const YAML::Node& child : node)
      collect_child_configs(child, base, children);
  }
}

void normalize_specs(const YAML::Node& node, std::vector<YAML::Node>* specs) {
  if (!node)
    return;
  if (node.IsSequence()) {
    for (const YAML::Node& child : node)
      if (child.IsMap())
        normalize_specs(child, specs);
    return;
  }
  if (!node.IsMap())
    return;
  if (node["url"] || node["source"] || node["command"] || node["generate-command"] || node["generate_command"]) {
    specs->push_back(node);
    return;
  }
  for (const auto& entry : node)
    normalize_specs(entry.second, specs);
}

absl::StatusOr<AssetSpec> make_spec(const YAML::Node& node, const YAML::Node& config, const fs::path& path) {
  AssetSpec result;
  result.declaring_config = path;
  result.name = node["name"] ? node["name"].as<std::string>() : "unnamed asset";
  if (node["command"] || node["generate-command"] || node["generate_command"] || node["onnx-dynamic-batch"] ||
      node["onnx_dynamic_batch"]) {
    return absl::UnimplementedError(
        path.string() + ": runtime asset generation/mutation is forbidden; publish a checksummed artifact instead");
  }
  const YAML::Node url = node["url"] ? node["url"] : node["source"];
  if (!url || !url.IsScalar())
    return absl::InvalidArgumentError(path.string() + ": asset has no URL");
  result.url = url.as<std::string>();
  if (result.url.rfind("https://", 0) != 0)
    return absl::InvalidArgumentError(path.string() + ": asset URL must use HTTPS");
  if (!node["sha256"] || !node["sha256"].IsScalar())
    return absl::InvalidArgumentError(path.string() + ": remote asset requires sha256");
  result.sha256 = lowercase(node["sha256"].as<std::string>());
  if (result.sha256.size() != 64 ||
      !std::all_of(result.sha256.begin(), result.sha256.end(), [](unsigned char c) { return std::isxdigit(c); }))
    return absl::InvalidArgumentError(path.string() + ": sha256 must contain 64 hexadecimal characters");
  const YAML::Node on_demand = node["on-demand"] ? node["on-demand"] : node["on_demand"];
  if (on_demand) {
    if (!on_demand.IsScalar())
      return absl::InvalidArgumentError(path.string() + ": asset on-demand must be a boolean scalar");
    try {
      result.on_demand = on_demand.as<bool>();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError(path.string() + ": asset on-demand must be a boolean scalar");
    }
  }
  const YAML::Node redistributable = node["redistributable"];
  if (redistributable) {
    if (!redistributable.IsScalar())
      return absl::InvalidArgumentError(path.string() + ": asset redistributable must be a boolean scalar");
    try {
      result.redistributable = redistributable.as<bool>();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError(path.string() + ": asset redistributable must be a boolean scalar");
    }
  }

  std::string raw_target;
  if (node["path"])
    raw_target = node["path"].as<std::string>();
  else if (node["file"])
    raw_target = node["file"].as<std::string>();
  else if (node["property"]) {
    const std::string property = node["property"].as<std::string>();
    if (!config["property"] || !config["property"][property])
      return absl::InvalidArgumentError(path.string() + ": asset property does not exist: " + property);
    raw_target = config["property"][property].as<std::string>();
  } else {
    return absl::InvalidArgumentError(path.string() + ": asset needs path, file, or property");
  }
  result.target = resolve_path(raw_target, path.parent_path());
  std::error_code canonical_error;
  const fs::path canonical_target = fs::weakly_canonical(result.target, canonical_error);
  if (!canonical_error)
    result.target = canonical_target;
  return result;
}

bool path_is_under(const fs::path& path, const fs::path& root) {
  auto path_part = path.begin();
  for (auto root_part = root.begin(); root_part != root.end(); ++root_part, ++path_part)
    if (path_part == path.end() || *path_part != *root_part)
      return false;
  return true;
}

std::vector<fs::path> allowed_roots(const AssetSpec& spec) {
  std::vector<fs::path> roots = {
      (spec.declaring_config.parent_path().parent_path() / "pretrained").lexically_normal(),
      "/mnt/data/pretrained",
      "/opt/hstream/pretrained",
  };
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    roots.push_back((fs::path(home) / ".hstream/models").lexically_normal());
    roots.push_back((fs::path(home) / ".hstream/player-models").lexically_normal());
  }
  if (const char* extra = std::getenv("HSTREAM_ASSET_ROOTS"); extra != nullptr) {
    std::istringstream values(extra);
    std::string value;
    while (std::getline(values, value, ':'))
      if (!value.empty())
        roots.push_back(fs::path(value).lexically_normal());
  }
  return roots;
}

absl::Status validate_target(const AssetSpec& spec, bool selected_target = false) {
  const fs::path target = fs::absolute(spec.target).lexically_normal();
  bool allowed = selected_target;
  for (const fs::path& root : allowed_roots(spec)) {
    std::error_code root_error;
    fs::path canonical_root = fs::weakly_canonical(fs::absolute(root), root_error);
    if (root_error)
      canonical_root = fs::absolute(root).lexically_normal();
    if (path_is_under(target, canonical_root)) {
      allowed = true;
      break;
    }
  }
  if (!allowed)
    return absl::PermissionDeniedError("Asset target is outside approved roots: " + target.string());
  std::error_code error;
  if (fs::is_symlink(fs::symlink_status(target, error)))
    return absl::PermissionDeniedError("Asset target may not be a symlink: " + target.string());
  fs::path current;
  for (const fs::path& part : target.parent_path()) {
    current /= part;
    if (!fs::exists(current, error)) {
      error.clear();
      continue;
    }
    if (fs::is_symlink(fs::symlink_status(current, error)))
      return absl::PermissionDeniedError("Asset parent may not contain symlinks: " + current.string());
  }
  return absl::OkStatus();
}

struct DownloadState {
  FILE* file;
  size_t received;
  size_t maximum;
  std::function<bool()> cancelled;
  FetchTold told;
};

int download_progress(void* opaque, curl_off_t total, curl_off_t received, curl_off_t, curl_off_t) {
  const auto* state = static_cast<DownloadState*>(opaque);
  return internal::report_transfer(state->cancelled, state->told, total, received);
}

size_t write_download(char* data, size_t size, size_t count, void* opaque) {
  auto* state = static_cast<DownloadState*>(opaque);
  const size_t bytes = size * count;
  if (bytes > state->maximum - state->received)
    return 0;
  const size_t written = std::fwrite(data, 1, bytes, state->file);
  state->received += written;
  return written;
}

absl::Status download(
    const AssetSpec& spec,
    int file_descriptor,
    size_t maximum,
    size_t* received,
    const std::function<bool()>& cancelled = {},
    const FetchTold& told = {}) {
  FILE* file = ::fdopen(file_descriptor, "wb");
  if (!file) {
    ::close(file_descriptor);
    return absl::InternalError("Unable to create temporary asset stream");
  }
  DownloadState state{file, 0, maximum, cancelled, told};
  CURL* curl = curl_easy_init();
  if (!curl) {
    std::fclose(file);
    return absl::InternalError("Unable to initialize HTTPS client");
  }
  struct curl_slist* headers = nullptr;
  const bool github_api = spec.url.rfind("https://api.github.com/", 0) == 0;
  bool github_token_available = false;
  if (github_api) {
    headers = curl_slist_append(headers, "Accept: application/octet-stream");
    const std::string token = internal::github_token();
    if (!token.empty()) {
      github_token_available = true;
      headers = curl_slist_append(headers, ("Authorization: Bearer " + token).c_str());
    }
  }
  curl_easy_setopt(curl, CURLOPT_URL, spec.url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "hstream-assets/1");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
  curl_easy_setopt(curl, CURLOPT_UNRESTRICTED_AUTH, 0L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 900L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_download);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, download_progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &state);
  const CURLcode result = curl_easy_perform(curl);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  const bool flushed = std::fflush(file) == 0 && ::fsync(::fileno(file)) == 0;
  std::fclose(file);
  if (result == CURLE_ABORTED_BY_CALLBACK || (cancelled && cancelled()))
    return absl::CancelledError("Asset download cancelled");
  if (result != CURLE_OK) {
    std::string message = "Asset download failed: " + std::string(curl_easy_strerror(result));
    if (github_api && !github_token_available)
      message += "; authenticate with gh or set GH_TOKEN/GITHUB_TOKEN when accessing private GitHub release assets";
    return absl::UnavailableError(message);
  }
  if (!flushed)
    return absl::InternalError("Unable to durably flush downloaded asset");
  *received = state.received;
  return absl::OkStatus();
}

absl::Status ensure_one(
    const AssetSpec& spec,
    const Limits& limits,
    size_t* total,
    const std::function<bool()>& cancelled = {},
    bool selected_target = false,
    const FetchTold& told = {}) {
  if (cancelled && cancelled())
    return absl::CancelledError("Asset preparation cancelled");
  auto status = validate_target(spec, selected_target);
  if (!status.ok())
    return status;
  std::error_code error;
  // Packaged assets live under root-owned /opt/hstream and are intentionally
  // read-only to ordinary users. Hash an existing immutable file before
  // attempting to create a sibling lock; atomic publishers cannot change the
  // inode being read underneath this verification.
  if (fs::is_regular_file(spec.target, error) && !error && fs::file_size(spec.target, error) > 0 && !error &&
      fs::file_size(spec.target, error) <= limits.maximum_asset_bytes && !error) {
    auto hash = AssetManager::Sha256(spec.target, cancelled);
    if (!hash.ok() && absl::IsCancelled(hash.status()))
      return hash.status();
    if (hash.ok() && *hash == spec.sha256)
      return absl::OkStatus();
  }
  error.clear();
  fs::create_directories(spec.target.parent_path(), error);
  if (error)
    return absl::PermissionDeniedError("Unable to create asset directory: " + error.message());

  const fs::path lock_path = spec.target.string() + ".lock";
  const int lock = ::open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (lock < 0)
    return absl::InternalError("Unable to open asset lock: " + lock_path.string());
  struct Close {
    int fd;
    ~Close() {
      ::close(fd);
    }
  } lock_cleanup{lock};
  while (::flock(lock, LOCK_EX | LOCK_NB) != 0) {
    if (errno != EWOULDBLOCK && errno != EINTR)
      return absl::InternalError("Unable to lock asset target");
    if (cancelled && cancelled())
      return absl::CancelledError("Asset lock wait cancelled");
    ::poll(nullptr, 0, 50);
  }
  if (fs::is_regular_file(spec.target, error) && !error && fs::file_size(spec.target, error) > 0 && !error &&
      fs::file_size(spec.target, error) <= limits.maximum_asset_bytes && !error) {
    auto hash = AssetManager::Sha256(spec.target, cancelled);
    if (!hash.ok() && absl::IsCancelled(hash.status()))
      return hash.status();
    if (hash.ok() && *hash == spec.sha256)
      return absl::OkStatus();
    std::cerr << "Cached asset checksum mismatch; downloading a verified replacement: " << spec.target << '\n';
  }

  std::string pattern = (spec.target.parent_path() / ("." + spec.target.filename().string() + ".XXXXXX")).string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  const int fd = ::mkostemp(writable.data(), O_CLOEXEC);
  if (fd < 0)
    return absl::InternalError("Unable to create temporary asset file");
  const fs::path temporary(writable.data());
  struct Remove {
    fs::path path;
    ~Remove() {
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } temporary_cleanup{temporary};
  // Flushed: whoever reads this through a pipe is told before the fetch, which can take minutes, not after it.
  std::cout << "Downloading pretrained asset: " << spec.target << '\n' << std::flush;
  size_t received = 0;
  const size_t remaining = limits.maximum_total_bytes - std::min(*total, limits.maximum_total_bytes);
  // download takes ownership of the descriptor and closes it with its FILE stream.
  status = download(spec, fd, std::min(limits.maximum_asset_bytes, remaining), &received, cancelled, told);
  if (!status.ok())
    return status;
  if (told)
    told({received, received, true});
  *total += received;
  auto hash = AssetManager::Sha256(temporary, cancelled);
  if (!hash.ok())
    return hash.status();
  if (*hash != spec.sha256)
    return absl::DataLossError("Downloaded asset checksum mismatch for " + spec.target.string());
  status = validate_target(spec, selected_target);
  if (!status.ok())
    return status;
  if (::chmod(temporary.c_str(), 0644) != 0)
    return absl::InternalError("Unable to set asset permissions");
  fs::rename(temporary, spec.target, error);
  if (error)
    return absl::InternalError("Unable to publish asset: " + error.message());
  return internal::fsync_asset_parent_directory(spec.target);
}

} // namespace

int internal::report_transfer(
    const std::function<bool()>& cancelled,
    const FetchTold& told,
    int64_t total_bytes,
    int64_t received_bytes) {
  try {
    if (cancelled && cancelled())
      return 1;
    if (told)
      told(
          {received_bytes > 0 ? static_cast<uint64_t>(received_bytes) : 0,
           total_bytes > 0 ? static_cast<uint64_t>(total_bytes) : 0,
           false});
    return 0;
  } catch (...) {
    return 1;
  }
}

std::string internal::github_token(std::chrono::milliseconds cli_timeout) {
  for (const char* name : {"GH_TOKEN", "GITHUB_TOKEN"}) {
    if (const char* token = std::getenv(name); token != nullptr && *token != '\0') {
      std::string result = trim_whitespace(token);
      if (!result.empty() &&
          !std::any_of(result.begin(), result.end(), [](unsigned char c) { return std::isspace(c); }))
        return result;
    }
  }
  return github_token_from_cli(cli_timeout);
}

absl::StatusOr<std::vector<AssetSpec>> discover_impl(
    const std::vector<fs::path>& configs,
    const AssetManager::ConfigTransform& transform,
    const Limits& limits) {
  struct Pending {
    fs::path path;
    size_t depth;
  };
  std::vector<Pending> pending;
  for (const fs::path& path : configs)
    pending.push_back({fs::absolute(path).lexically_normal(), 0});
  std::set<fs::path> visited;
  std::vector<AssetSpec> assets;
  for (size_t cursor = 0; cursor < pending.size(); ++cursor) {
    const Pending item = pending[cursor];
    if (item.depth > limits.maximum_recursion_depth)
      return absl::ResourceExhaustedError("Asset config recursion is too deep");
    std::error_code error;
    const fs::path canonical = fs::weakly_canonical(item.path, error);
    if (error || !fs::is_regular_file(canonical)) {
      return absl::NotFoundError("Asset config does not exist or is not a regular file: " + item.path.string());
    }
    if (!visited.insert(canonical).second)
      continue;
    if (visited.size() > limits.maximum_configs)
      return absl::ResourceExhaustedError("Too many asset config files");
    YAML::Node config;
    try {
      config = YAML::LoadFile(canonical.string());
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError("Unable to parse asset config " + canonical.string() + ": " + exception.what());
    }
    if (transform)
      transform(config);
    auto declarations = AssetManager::DeclaredAssets(config, canonical, limits);
    if (!declarations.ok())
      return declarations.status();
    for (auto& spec : *declarations) {
      assets.push_back(std::move(spec));
      if (assets.size() > limits.maximum_assets)
        return absl::ResourceExhaustedError("Too many pretrained assets");
    }
    std::vector<fs::path> children;
    collect_child_configs(config, canonical.parent_path(), &children);
    for (const fs::path& child : children)
      pending.push_back({child, item.depth + 1});
  }
  return assets;
}

absl::StatusOr<std::vector<AssetSpec>> AssetManager::DeclaredAssets(
    const YAML::Node& document,
    const fs::path& origin,
    const Limits& limits) {
  if (!origin.is_absolute())
    return absl::InvalidArgumentError("Asset snapshot origin must be absolute");
  if (!document.IsMap())
    return absl::InvalidArgumentError("Asset configuration must be a YAML map");
  try {
    std::vector<YAML::Node> specs;
    for (const char* key : {"pretrained-assets", "assets", "downloads"})
      normalize_specs(document[key], &specs);
    if (specs.size() > limits.maximum_assets)
      return absl::ResourceExhaustedError("Too many pretrained assets");
    std::vector<AssetSpec> result;
    for (const auto& node : specs) {
      auto spec = make_spec(node, document, origin);
      if (!spec.ok())
        return spec.status();
      result.push_back(std::move(*spec));
    }
    return result;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid asset declarations: " + std::string(error.what()));
  }
}

absl::StatusOr<std::vector<AssetSpec>> AssetManager::Discover(
    const std::vector<fs::path>& configs,
    const Limits& limits) {
  return discover_impl(configs, {}, limits);
}

absl::StatusOr<std::vector<AssetSpec>> AssetManager::Discover(
    const std::vector<fs::path>& configs,
    const ConfigTransform& transform,
    const Limits& limits) {
  return discover_impl(configs, transform, limits);
}

absl::StatusOr<std::vector<AssetSpec>> AssetManager::DiscoverPackageAssets(
    const std::vector<fs::path>& configs,
    const Limits& limits) {
  auto assets = Discover(configs, limits);
  if (!assets.ok())
    return assets.status();
  assets->erase(
      std::remove_if(assets->begin(), assets->end(), [](const AssetSpec& spec) { return !spec.redistributable; }),
      assets->end());
  return assets;
}

absl::Status AssetManager::Ensure(const std::vector<fs::path>& configs, const Limits& limits) {
  auto assets = Discover(configs, limits);
  if (!assets.ok())
    return assets.status();
  static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (initialized != CURLE_OK)
    return absl::InternalError("Unable to initialize HTTPS asset manager");
  size_t total = 0;
  for (const AssetSpec& spec : *assets) {
    auto status = ensure_one(spec, limits, &total);
    if (!status.ok())
      return status;
  }
  return absl::OkStatus();
}

absl::Status AssetManager::Ensure(
    const std::vector<fs::path>& configs,
    const ConfigTransform& transform,
    const Limits& limits) {
  auto assets = Discover(configs, transform, limits);
  if (!assets.ok())
    return assets.status();
  static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (initialized != CURLE_OK)
    return absl::InternalError("Unable to initialize HTTPS asset manager");
  size_t total = 0;
  for (const AssetSpec& spec : *assets) {
    auto status = ensure_one(spec, limits, &total);
    if (!status.ok())
      return status;
  }
  return absl::OkStatus();
}

absl::Status AssetManager::EnsureRequired(const std::vector<fs::path>& configs, const Limits& limits) {
  return EnsureRequired(configs, ConfigTransform{}, limits);
}

absl::Status AssetManager::EnsureRequired(
    const std::vector<fs::path>& configs,
    const ConfigTransform& transform,
    const Limits& limits,
    const std::function<bool()>& cancelled) {
  auto assets = Discover(configs, transform, limits);
  if (!assets.ok())
    return assets.status();
  static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (initialized != CURLE_OK)
    return absl::InternalError("Unable to initialize HTTPS asset manager");
  size_t total = 0;
  for (const AssetSpec& spec : *assets) {
    if (spec.on_demand)
      continue;
    auto status = ensure_one(spec, limits, &total, cancelled);
    if (!status.ok())
      return status;
  }
  return absl::OkStatus();
}

namespace {

bool equivalent_named_declaration(const AssetSpec& left, const AssetSpec& right) {
  return left.name == right.name && left.url == right.url && left.sha256 == right.sha256 &&
      left.target == right.target && left.on_demand == right.on_demand && left.redistributable == right.redistributable;
}

absl::StatusOr<std::map<std::string, AssetSpec>> select_named_assets(
    const std::vector<AssetSpec>& assets,
    const std::set<std::string>& requested) {
  std::map<std::string, AssetSpec> selected;
  for (const AssetSpec& spec : assets) {
    if (!requested.count(spec.name))
      continue;
    const auto existing = selected.find(spec.name);
    if (existing == selected.end()) {
      selected.emplace(spec.name, spec);
      continue;
    }
    if (!equivalent_named_declaration(existing->second, spec)) {
      return absl::InvalidArgumentError(
          "Conflicting pretrained asset declarations named " + spec.name + " in " +
          existing->second.declaring_config.string() + " and " + spec.declaring_config.string());
    }
  }
  std::ostringstream missing;
  bool first = true;
  for (const std::string& name : requested) {
    if (selected.count(name))
      continue;
    if (!first)
      missing << ", ";
    missing << name;
    first = false;
  }
  if (!first)
    return absl::NotFoundError("Requested pretrained asset declarations were not found: " + missing.str());
  return selected;
}

fs::path normalized_asset_path(const fs::path& path) {
  fs::path result = fs::absolute(path).lexically_normal();
  std::error_code error;
  const fs::path canonical = fs::weakly_canonical(result, error);
  if (!error)
    result = canonical;
  return result;
}

absl::Status verify_alternate_target(
    const AssetSpec& declaration,
    const fs::path& target,
    const std::function<bool()>& cancelled) {
  std::error_code error;
  if (!fs::is_regular_file(target, error) || error)
    return absl::NotFoundError("Required pretrained asset is unavailable: " + target.string());
  auto hash = AssetManager::Sha256(target, cancelled);
  if (!hash.ok())
    return hash.status();
  if (*hash != declaration.sha256) {
    return absl::DataLossError(
        "Pretrained asset checksum mismatch for runtime target " + target.string() + " selected by " +
        declaration.name);
  }
  return absl::OkStatus();
}

} // namespace

absl::StatusOr<std::vector<AssetSpec>> AssetManager::EnsureNamed(
    const std::vector<fs::path>& configs,
    const std::vector<std::string>& names,
    const Limits& limits) {
  if (names.empty())
    return std::vector<AssetSpec>();
  auto assets = Discover(configs, limits);
  if (!assets.ok())
    return assets.status();
  const std::set<std::string> requested(names.begin(), names.end());
  auto selected = select_named_assets(*assets, requested);
  if (!selected.ok())
    return selected.status();
  static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (initialized != CURLE_OK)
    return absl::InternalError("Unable to initialize HTTPS asset manager");
  size_t total = 0;
  std::vector<AssetSpec> verified;
  verified.reserve(selected->size());
  std::set<std::string> ensured;
  for (const std::string& name : names) {
    if (!ensured.insert(name).second)
      continue;
    const AssetSpec& spec = selected->at(name);
    auto status = ensure_one(spec, limits, &total);
    if (!status.ok())
      return status;
    verified.push_back(spec);
  }
  return verified;
}

absl::StatusOr<AssetSpec> AssetManager::EnsureNamedAtPath(
    const std::vector<fs::path>& configs,
    const std::string& name,
    const fs::path& target,
    const Limits& limits,
    const std::function<bool()>& cancelled) {
  return EnsureNamedAtPath(configs, ConfigTransform{}, name, target, limits, cancelled);
}

absl::StatusOr<AssetSpec> AssetManager::EnsureNamedAtPath(
    const std::vector<fs::path>& configs,
    const ConfigTransform& transform,
    const std::string& name,
    const fs::path& target,
    const Limits& limits,
    const std::function<bool()>& cancelled) {
  if (name.empty())
    return absl::InvalidArgumentError("Requested pretrained asset name may not be empty");
  if (target.empty())
    return absl::InvalidArgumentError("Requested pretrained asset runtime target may not be empty");
  auto assets = Discover(configs, transform, limits);
  if (!assets.ok())
    return assets.status();
  auto selected = select_named_assets(*assets, {name});
  if (!selected.ok())
    return selected.status();
  AssetSpec verified = selected->at(name);
  auto declaration_status = validate_target(verified);
  if (!declaration_status.ok())
    return declaration_status;
  const fs::path runtime_target = normalized_asset_path(target);
  if (runtime_target == normalized_asset_path(verified.target)) {
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK)
      return absl::InternalError("Unable to initialize HTTPS asset manager");
    size_t total = 0;
    auto status = ensure_one(verified, limits, &total, cancelled);
    if (!status.ok())
      return status;
  } else {
    auto status = verify_alternate_target(verified, runtime_target, cancelled);
    if (!status.ok())
      return status;
  }
  verified.target = runtime_target;
  return verified;
}

absl::Status AssetManager::EnsureAsset(
    const AssetSpec& spec,
    const Limits& limits,
    const std::function<bool()>& cancelled) {
  return EnsureAsset(spec, limits, cancelled, {});
}

absl::Status AssetManager::EnsureAsset(
    const AssetSpec& spec,
    const Limits& limits,
    const std::function<bool()>& cancelled,
    const FetchTold& told) {
  if (cancelled && cancelled())
    return absl::CancelledError("Asset preparation cancelled");
  if (!spec.target.is_absolute() || spec.target.filename().empty() || spec.url.rfind("https://", 0) != 0 ||
      spec.sha256.size() != 64 || !std::all_of(spec.sha256.begin(), spec.sha256.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      }))
    return absl::InvalidArgumentError("Selected asset requires HTTPS, lowercase SHA256 and an absolute target");
  static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (initialized != CURLE_OK)
    return absl::InternalError("Unable to initialize HTTPS asset manager");
  size_t total = 0;
  return ensure_one(spec, limits, &total, cancelled, true, told);
}

namespace {
absl::StatusOr<AssetSpec> resolve_cache_asset(const AssetSpec& spec, const std::function<bool()>& cancelled) {
  if (cancelled && cancelled())
    return absl::CancelledError("Asset preparation cancelled");
  const fs::path filename = spec.target.filename();
  if (!spec.target.is_absolute() || filename.empty() || filename == "." || filename == "..")
    return absl::InvalidArgumentError("Cache asset requires an absolute file target");
  std::error_code error;
  const fs::path parent = fs::weakly_canonical(spec.target.parent_path(), error);
  if (error)
    return absl::PermissionDeniedError("Unable to resolve asset cache directory: " + error.message());
  AssetSpec verified = spec;
  verified.target = parent / filename;
  // Do not use EnsureAsset's trusted selected-target exemption for cache
  // aliases. Resolve the directory first, then authorize the actual location.
  auto status = validate_target(verified);
  if (!status.ok())
    return status;
  return verified;
}
} // namespace

absl::StatusOr<AssetSpec> AssetManager::EnsureCacheAsset(
    const AssetSpec& spec,
    const Limits& limits,
    const std::function<bool()>& cancelled) {
  return EnsureCacheAsset(spec, limits, cancelled, {});
}

absl::StatusOr<AssetSpec> AssetManager::EnsureCacheAsset(
    const AssetSpec& spec,
    const Limits& limits,
    const std::function<bool()>& cancelled,
    const FetchTold& told) {
  auto verified = resolve_cache_asset(spec, cancelled);
  if (!verified.ok())
    return verified.status();
  auto status = EnsureAsset(*verified, limits, cancelled, told);
  if (!status.ok())
    return status;
  return verified;
}

absl::StatusOr<AssetSpec> AssetManager::VerifyCacheAsset(
    const AssetSpec& spec,
    const std::function<bool()>& cancelled) {
  auto verified = resolve_cache_asset(spec, cancelled);
  if (!verified.ok())
    return verified.status();
  std::error_code error;
  if (!fs::is_regular_file(verified->target, error) || error)
    return absl::NotFoundError("Cached pretrained asset is unavailable: " + verified->target.string());
  const auto hash = Sha256(verified->target, cancelled);
  if (!hash.ok())
    return hash.status();
  if (*hash != verified->sha256)
    return absl::DataLossError("Cached asset checksum mismatch: " + verified->target.string());
  return verified;
}

absl::Status AssetManager::Verify(const std::vector<fs::path>& configs, const Limits& limits) {
  auto assets = Discover(configs, limits);
  if (!assets.ok())
    return assets.status();
  for (const AssetSpec& spec : *assets) {
    auto status = validate_target(spec);
    if (!status.ok())
      return status;
    std::error_code error;
    if (!fs::is_regular_file(spec.target, error) || error) {
      return absl::NotFoundError("Required pretrained asset is unavailable: " + spec.target.string());
    }
    auto hash = Sha256(spec.target);
    if (!hash.ok())
      return hash.status();
    if (*hash != spec.sha256)
      return absl::DataLossError("Pretrained asset checksum mismatch for " + spec.target.string());
  }
  return absl::OkStatus();
}

absl::Status AssetManager::VerifyPackageAssets(const std::vector<fs::path>& configs, const Limits& limits) {
  auto assets = DiscoverPackageAssets(configs, limits);
  if (!assets.ok())
    return assets.status();
  for (const AssetSpec& spec : *assets) {
    auto status = validate_target(spec);
    if (!status.ok())
      return status;
    std::error_code error;
    if (!fs::is_regular_file(spec.target, error) || error) {
      return absl::NotFoundError("Required package asset is unavailable: " + spec.target.string());
    }
    auto hash = Sha256(spec.target);
    if (!hash.ok())
      return hash.status();
    if (*hash != spec.sha256)
      return absl::DataLossError("Package asset checksum mismatch for " + spec.target.string());
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> AssetManager::Sha256(const fs::path& path, const std::function<bool()>& cancelled) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return absl::NotFoundError("Unable to open asset for hashing: " + path.string());
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  if (!context || EVP_DigestInit_ex(context, EVP_sha256(), nullptr) != 1) {
    if (context)
      EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to initialize SHA256");
  }
  std::array<char, 1024 * 1024> buffer{};
  while (input) {
    if (cancelled && cancelled()) {
      EVP_MD_CTX_free(context);
      return absl::CancelledError("Asset checksum cancelled");
    }
    input.read(buffer.data(), buffer.size());
    const std::streamsize count = input.gcount();
    if (count > 0 && EVP_DigestUpdate(context, buffer.data(), static_cast<size_t>(count)) != 1) {
      EVP_MD_CTX_free(context);
      return absl::InternalError("Unable to update SHA256");
    }
  }
  if (!input.eof()) {
    EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to read asset while hashing");
  }
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned length = 0;
  if (EVP_DigestFinal_ex(context, digest.data(), &length) != 1) {
    EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to finalize SHA256");
  }
  EVP_MD_CTX_free(context);
  std::ostringstream value;
  value << std::hex << std::setfill('0');
  for (unsigned index = 0; index < length; ++index)
    value << std::setw(2) << static_cast<unsigned>(digest[index]);
  return value.str();
}

absl::StatusOr<std::string> AssetManager::Sha256Bytes(std::string_view contents) {
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  if (!context || EVP_DigestInit_ex(context, EVP_sha256(), nullptr) != 1) {
    if (context)
      EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to initialize SHA256");
  }
  if (EVP_DigestUpdate(context, contents.data(), contents.size()) != 1) {
    EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to update SHA256");
  }
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned length = 0;
  if (EVP_DigestFinal_ex(context, digest.data(), &length) != 1) {
    EVP_MD_CTX_free(context);
    return absl::InternalError("Unable to finalize SHA256");
  }
  EVP_MD_CTX_free(context);
  std::ostringstream value;
  value << std::hex << std::setfill('0');
  for (unsigned index = 0; index < length; ++index)
    value << std::setw(2) << static_cast<unsigned>(digest[index]);
  return value.str();
}

} // namespace hm::assets
