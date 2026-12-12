#include "TensorRtModelCache.h"

#include "OnnxExternalData.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "absl/status/status.h"
#include "hstream/src/libs/assets/AssetManager.h"

namespace hm::pipeline {
namespace {

namespace fs = std::filesystem;

struct HeldEngineLock {
  fs::path path;
  int descriptor{-1};
};

struct ExternalModelFile {
  fs::path relative_path;
  fs::path source;
  std::string sha256;
};

std::vector<HeldEngineLock>& held_engine_locks() {
  static std::vector<HeldEngineLock> locks;
  return locks;
}

bool enabled(const YAML::Node& section) {
  const YAML::Node value = section["enable"];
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

fs::path resolve_path(const std::string& raw, const fs::path& base) {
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

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return value;
}

bool is_yaml(const fs::path& path) {
  const std::string extension = lowercase(path.extension().string());
  return extension == ".yaml" || extension == ".yml";
}

enum class InferencePropertyKind {
  kOther,
  kPath,
  kPathList,
};

InferencePropertyKind inference_property_kind(const std::string& raw_key) {
  const std::string key = lowercase(raw_key);
  if (key == "op-tensor-files")
    return InferencePropertyKind::kPathList;
  if (key == "model-engine-file" || key == "labelfile-path" || key == "int8-calib-file" || key == "ip-tensor-file" ||
      key == "mean-file" || key == "custom-lib-path" || key == "custom-network-config" || key == "model-file" ||
      key == "proto-file" || key == "uff-file" || key == "tlt-encoded-model" || key == "onnx-file") {
    return InferencePropertyKind::kPath;
  }
  return InferencePropertyKind::kOther;
}

std::vector<std::string> split_path_list(const std::string& value) {
  std::vector<std::string> paths;
  size_t begin = 0;
  while (true) {
    const size_t separator = value.find(';', begin);
    paths.push_back(value.substr(begin, separator - begin));
    if (separator == std::string::npos)
      return paths;
    begin = separator + 1;
  }
}

std::string join_path_list(const std::vector<std::string>& paths) {
  std::ostringstream joined;
  for (size_t index = 0; index < paths.size(); ++index) {
    if (index != 0)
      joined << ';';
    joined << paths[index];
  }
  return joined.str();
}

bool is_home_prefixed_path(const std::string& value) {
  return value == "$HOME" || value == "${HOME}" || value == "~" || value.rfind("$HOME/", 0) == 0 ||
      value.rfind("${HOME}/", 0) == 0 || value.rfind("~/", 0) == 0;
}

bool inference_paths_require_expansion(const YAML::Node& properties) {
  if (!properties || !properties.IsMap())
    return false;
  for (const auto& property : properties) {
    if (!property.first.IsScalar() || !property.second.IsScalar())
      continue;
    const InferencePropertyKind kind = inference_property_kind(property.first.as<std::string>());
    if (kind == InferencePropertyKind::kOther)
      continue;
    const std::string value = property.second.as<std::string>();
    const std::vector<std::string> paths =
        kind == InferencePropertyKind::kPathList ? split_path_list(value) : std::vector<std::string>{value};
    if (std::any_of(paths.begin(), paths.end(), is_home_prefixed_path))
      return true;
  }
  return false;
}

bool is_loader_resolved_custom_library(const std::string& raw_key, const std::string& value) {
  return lowercase(raw_key) == "custom-lib-path" && !value.empty() && fs::path(value).parent_path().empty();
}

std::optional<fs::path> staged_custom_library_path(const std::string& raw_key, const std::string& value) {
  if (!is_loader_resolved_custom_library(raw_key, value))
    return std::nullopt;
  const char* directory = std::getenv("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR");
  if (!directory || !*directory)
    return std::nullopt;
  const fs::path candidate = fs::path(directory) / value;
  std::error_code error;
  if (!fs::is_regular_file(candidate, error) || error)
    return std::nullopt;
  return fs::absolute(candidate).lexically_normal();
}

void relocate_inference_paths(YAML::Node properties, const fs::path& base, bool include_model_engine) {
  if (!properties || !properties.IsMap())
    return;
  for (auto property : properties) {
    const std::string key = property.first.as<std::string>();
    const InferencePropertyKind kind = inference_property_kind(key);
    if ((!include_model_engine && lowercase(key) == "model-engine-file") || !property.second.IsScalar() ||
        kind == InferencePropertyKind::kOther) {
      continue;
    }
    const std::string value = property.second.as<std::string>();
    if (const auto staged = staged_custom_library_path(key, value); staged.has_value()) {
      properties[key] = staged->string();
      continue;
    }
    if (is_loader_resolved_custom_library(key, value))
      continue;
    std::vector<std::string> paths =
        kind == InferencePropertyKind::kPathList ? split_path_list(value) : std::vector<std::string>{value};
    for (std::string& path : paths) {
      if (!path.empty())
        path = fs::absolute(resolve_path(path, base)).lexically_normal().string();
    }
    properties[key] = kind == InferencePropertyKind::kPathList ? join_path_list(paths) : paths.front();
  }
}

absl::Status ensure_owned_temporary_root(const fs::path& directory) {
  if (::mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST)
    return absl::InternalError(
        "Unable to create private TensorRT temporary root: " + std::string(std::strerror(errno)));
  const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (descriptor < 0)
    return absl::PermissionDeniedError("TensorRT temporary root is not a no-follow directory: " + directory.string());
  struct stat status{};
  if (::fstat(descriptor, &status) != 0 || !S_ISDIR(status.st_mode) || status.st_uid != ::getuid()) {
    ::close(descriptor);
    return absl::PermissionDeniedError(
        "TensorRT temporary root is not owned by the current user: " + directory.string());
  }
  if (::fchmod(descriptor, 0700) != 0) {
    const std::string message = std::strerror(errno);
    ::close(descriptor);
    return absl::InternalError("Unable to protect TensorRT temporary root: " + message);
  }
  if (::close(descriptor) != 0)
    return absl::InternalError("Unable to close TensorRT temporary root");
  return absl::OkStatus();
}

absl::StatusOr<fs::path> cache_root() {
  if (const char* configured = std::getenv("HSTREAM_TENSORRT_CACHE_DIR"); configured && *configured)
    return fs::absolute(configured).lexically_normal();
  if (const char* home = std::getenv("HOME"); home && *home)
    return (fs::path(home) / ".hstream/tensorrt").lexically_normal();
  const fs::path private_root = fs::path("/tmp") / ("hstream-" + std::to_string(::getuid()));
  auto status = ensure_owned_temporary_root(private_root);
  if (!status.ok())
    return status;
  return private_root / "tensorrt";
}

absl::Status ensure_owned_directory(const fs::path& directory, bool private_cache = true) {
  std::error_code error;
  fs::create_directories(directory, error);
  if (error)
    return absl::InternalError("Unable to create TensorRT cache directory: " + error.message());
  if (!fs::is_directory(directory, error) || error)
    return absl::FailedPreconditionError("TensorRT cache path is not a directory: " + directory.string());
  const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (descriptor < 0)
    return absl::PermissionDeniedError("TensorRT cache directory may not be a symlink: " + directory.string());
  struct stat status{};
  if (::fstat(descriptor, &status) != 0 || !S_ISDIR(status.st_mode) || status.st_uid != ::getuid()) {
    ::close(descriptor);
    return absl::PermissionDeniedError(
        "TensorRT cache directory is not owned by the current user: " + directory.string());
  }
  if (private_cache && ::fchmod(descriptor, 0700) != 0) {
    const std::string message = std::strerror(errno);
    ::close(descriptor);
    return absl::InternalError("Unable to protect TensorRT cache directory: " + message);
  }
  if (::close(descriptor) != 0)
    return absl::InternalError("Unable to close TensorRT cache directory");
  return absl::OkStatus();
}

absl::Status publish_model_file(const fs::path& source, const fs::path& target, const std::string& expected_hash) {
  std::error_code error;
  const fs::file_status source_status = fs::symlink_status(source, error);
  if (error || fs::is_symlink(source_status))
    return absl::PermissionDeniedError("Packaged ONNX model may not be a symlink: " + source.string());
  const fs::file_status target_status = fs::symlink_status(target, error);
  if (!error && fs::is_regular_file(target_status) && !fs::is_symlink(target_status)) {
    error.clear();
    if (fs::equivalent(source, target, error) && !error)
      return absl::OkStatus();
    error.clear();
    auto target_hash = hm::assets::AssetManager::Sha256(target);
    if (target_hash.ok() && *target_hash == expected_hash)
      return absl::OkStatus();
  }

  // A shared home can have simultaneous publishers with the same PID on
  // different hosts. Reserve a private directory before creating the hard link.
  const std::string pattern = (target.parent_path() / ("." + target.filename().string() + ".XXXXXX")).string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  if (!::mkdtemp(writable.data()))
    return absl::InternalError("Unable to stage cached ONNX model: " + std::string(std::strerror(errno)));
  struct StagingDirectory {
    fs::path path;
    ~StagingDirectory() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } staging{fs::path(writable.data())};
  const fs::path temporary = staging.path / target.filename();
  error.clear();
  fs::create_hard_link(source, temporary, error);
  if (error) {
    error.clear();
    fs::copy_file(source, temporary, fs::copy_options::none, error);
  }
  if (error) {
    const std::string message = error.message();
    std::error_code cleanup_error;
    fs::remove(temporary, cleanup_error);
    return absl::InternalError("Unable to copy packaged ONNX model into TensorRT cache: " + message);
  }
  auto temporary_hash = hm::assets::AssetManager::Sha256(temporary);
  if (!temporary_hash.ok() || *temporary_hash != expected_hash) {
    fs::remove(temporary);
    return temporary_hash.ok() ? absl::DataLossError("Cached ONNX model hash mismatch") : temporary_hash.status();
  }
  const int model_fd = ::open(temporary.c_str(), O_RDONLY | O_CLOEXEC);
  if (model_fd < 0 || ::fsync(model_fd) != 0) {
    const std::string message = std::strerror(errno);
    if (model_fd >= 0)
      ::close(model_fd);
    fs::remove(temporary);
    return absl::InternalError("Unable to sync cached ONNX model: " + message);
  }
  if (::close(model_fd) != 0) {
    fs::remove(temporary);
    return absl::InternalError("Unable to close cached ONNX model: " + std::string(std::strerror(errno)));
  }
  fs::rename(temporary, target, error);
  if (error) {
    fs::remove(temporary);
    return absl::InternalError("Unable to publish cached ONNX model: " + error.message());
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> inference_build_digest(
    const YAML::Node& inference,
    const YAML::Node& section,
    const YAML::Node& pipeline,
    const std::string& section_name,
    const fs::path& inference_path,
    const std::vector<ExternalModelFile>& external_files) {
  std::ostringstream fingerprint;
  fingerprint << "inference:\n"
              << inference << "\npipeline-section:\n"
              << section << "\napplication:\n"
              << pipeline["application"] << "\nsection-name:\n"
              << section_name << '\n';
  const YAML::Node properties = inference["property"];
  if (properties && properties.IsMap()) {
    for (const auto& property : properties) {
      if (!property.first.IsScalar() || !property.second.IsScalar())
        continue;
      const std::string key = property.first.as<std::string>();
      const InferencePropertyKind kind = inference_property_kind(key);
      if (lowercase(key) == "model-engine-file" || kind == InferencePropertyKind::kOther)
        continue;
      const std::string value = property.second.as<std::string>();
      if (is_loader_resolved_custom_library(key, value)) {
        // Keep the logical loader-resolved name stable across PID-scoped
        // staging directories, while still invalidating the engine when the
        // actual parser contents change.
        fingerprint << "input:" << key << '=' << value << '\n';
        const auto staged = staged_custom_library_path(key, value);
        if (!staged.has_value())
          continue;
        auto hash = hm::assets::AssetManager::Sha256(*staged);
        if (!hash.ok())
          return hash.status();
        fingerprint << "sha256:" << *hash << '\n';
        continue;
      }
      const std::vector<std::string> paths =
          kind == InferencePropertyKind::kPathList ? split_path_list(value) : std::vector<std::string>{value};
      for (size_t index = 0; index < paths.size(); ++index) {
        const fs::path input = resolve_path(paths[index], inference_path.parent_path());
        std::error_code error;
        const bool regular_file = fs::is_regular_file(input, error) && !error;
        fs::path identity = fs::absolute(input).lexically_normal();
        if (regular_file) {
          // Private run HOME directories may alias the same shared model cache.
          // Key the actual file and its bytes, not the disposable launch path.
          identity = fs::canonical(input, error);
          if (error)
            return absl::FailedPreconditionError("Unable to resolve TensorRT input: " + error.message());
        }
        fingerprint << "input:" << key;
        if (kind == InferencePropertyKind::kPathList)
          fingerprint << '[' << index << ']';
        fingerprint << '=' << identity.string() << '\n';
        if (regular_file) {
          auto hash = hm::assets::AssetManager::Sha256(identity);
          if (!hash.ok())
            return hash.status();
          fingerprint << "sha256:" << *hash << '\n';
        }
      }
    }
  }
  for (const auto& file : external_files)
    fingerprint << "external-tensor:" << file.relative_path << '\n' << file.sha256 << '\n';
  return hm::assets::AssetManager::Sha256Bytes(fingerprint.str());
}

unsigned scalar_unsigned(
    const YAML::Node& preferred,
    const YAML::Node& fallback,
    const char* key,
    unsigned default_value) {
  for (const YAML::Node& node : {preferred, fallback}) {
    if (!node || !node[key] || !node[key].IsScalar())
      continue;
    try {
      return node[key].as<unsigned>();
    } catch (...) {
    }
  }
  return default_value;
}

bool scalar_bool(const YAML::Node& node, const char* key, bool default_value) {
  if (!node || !node[key] || !node[key].IsScalar())
    return default_value;
  try {
    return node[key].as<bool>();
  } catch (...) {
    try {
      return node[key].as<int>() != 0;
    } catch (...) {
      return default_value;
    }
  }
}

std::string network_mode_name(unsigned mode) {
  switch (mode) {
    case 0:
      return "fp32";
    case 1:
      return "int8";
    case 2:
      return "fp16";
    case 3:
      return "best";
    default:
      return "UNKNOWN";
  }
}

unsigned inference_gpu(const YAML::Node& properties, const YAML::Node& section, const YAML::Node& pipeline) {
  unsigned gpu = scalar_unsigned({}, properties, "gpu-id", 0);
  gpu = scalar_unsigned(pipeline["application"], {}, "global-gpu-id", gpu);
  return scalar_unsigned(section, {}, "gpu-id", gpu);
}

unsigned inference_batch(
    const YAML::Node& properties,
    const YAML::Node& section,
    const YAML::Node& pipeline,
    bool secondary,
    unsigned fallback) {
  const YAML::Node application = pipeline["application"];
  unsigned batch_size = scalar_unsigned(section, properties, "batch-size", fallback);
  if (scalar_bool(application, "use-nvmultiurisrcbin", false) && section["batch-size"] &&
      section["batch-size"].IsScalar()) {
    const char* batch_key = secondary ? "sgie-batch-size" : "max-batch-size";
    batch_size = scalar_unsigned(application, {}, batch_key, batch_size);
  }
  return batch_size;
}

fs::path derived_engine_path(
    const fs::path& cached_onnx,
    const YAML::Node& properties,
    const YAML::Node& section,
    const YAML::Node& pipeline,
    bool secondary,
    const std::string& mode_override = {}) {
  const YAML::Node application = pipeline["application"];
  const unsigned batch_size = inference_batch(properties, section, pipeline, secondary, 1);
  unsigned gpu_id = scalar_unsigned({}, properties, "gpu-id", 0);
  gpu_id = scalar_unsigned(application, {}, "global-gpu-id", gpu_id);
  gpu_id = scalar_unsigned(section, {}, "gpu-id", gpu_id);
  std::string device = "gpu" + std::to_string(gpu_id);
  if (scalar_bool(properties, "enable-dla", false))
    device = "dla" + std::to_string(scalar_unsigned({}, properties, "use-dla-core", 0));
  return fs::path(
      cached_onnx.string() + "_b" + std::to_string(batch_size) + "_" + device + "_" +
      (mode_override.empty() ? network_mode_name(scalar_unsigned({}, properties, "network-mode", 0)) : mode_override) +
      ".engine");
}

absl::Status acquire_engine_lock(const fs::path& path, const std::function<bool()>& cancelled = {}) {
  if (cancelled && cancelled())
    return absl::CancelledError("TensorRT engine preparation cancelled");
  for (const auto& lock : held_engine_locks())
    if (lock.path == path)
      return absl::OkStatus();
  const int descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (descriptor < 0)
    return absl::InternalError("Unable to open TensorRT engine lock: " + std::string(std::strerror(errno)));
  struct stat status{};
  if (::fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) || status.st_uid != ::getuid()) {
    ::close(descriptor);
    return absl::PermissionDeniedError("TensorRT engine lock is not a user-owned regular file: " + path.string());
  }
  while (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
    if (cancelled && cancelled()) {
      ::close(descriptor);
      return absl::CancelledError("TensorRT engine preparation cancelled while waiting for its cache lock");
    }
    if (errno == EINTR || errno == EWOULDBLOCK) {
      ::poll(nullptr, 0, 50);
      continue;
    }
    const std::string message = std::strerror(errno);
    ::close(descriptor);
    return absl::InternalError("Unable to lock TensorRT engine cache: " + message);
  }
  if (cancelled && cancelled()) {
    ::close(descriptor);
    return absl::CancelledError("TensorRT engine preparation cancelled");
  }
  held_engine_locks().push_back({path, descriptor});
  return absl::OkStatus();
}

void release_engine_locks() {
  for (auto& lock : held_engine_locks()) {
    if (lock.descriptor < 0)
      continue;
    while (::flock(lock.descriptor, LOCK_UN) != 0 && errno == EINTR) {
    }
    ::close(lock.descriptor);
    lock.descriptor = -1;
  }
  held_engine_locks().clear();
}

absl::Status publish_yaml(const fs::path& target, const YAML::Node& config) {
  std::ostringstream serialized;
  serialized << config << '\n';
  const std::string contents = serialized.str();
  std::string temporary_pattern = (target.parent_path() / ("." + target.filename().string() + ".XXXXXX")).string();
  const int fd = ::mkostemp(temporary_pattern.data(), O_CLOEXEC);
  if (fd < 0)
    return absl::InternalError("Unable to create TensorRT runtime config: " + std::string(std::strerror(errno)));
  const fs::path temporary = temporary_pattern;
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t written = ::write(fd, contents.data() + offset, contents.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0) {
      const std::string message = std::strerror(errno);
      ::close(fd);
      fs::remove(temporary);
      return absl::InternalError("Unable to write TensorRT runtime config: " + message);
    }
    offset += static_cast<size_t>(written);
  }
  if (::fsync(fd) != 0) {
    const std::string message = std::strerror(errno);
    ::close(fd);
    fs::remove(temporary);
    return absl::InternalError("Unable to sync TensorRT runtime config: " + message);
  }
  if (::close(fd) != 0) {
    fs::remove(temporary);
    return absl::InternalError("Unable to close TensorRT runtime config: " + std::string(std::strerror(errno)));
  }
  std::error_code error;
  fs::rename(temporary, target, error);
  if (error) {
    fs::remove(temporary);
    return absl::InternalError("Unable to publish TensorRT runtime config: " + error.message());
  }
  const int directory_fd = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory_fd < 0)
    return absl::InternalError("Unable to open TensorRT cache directory for sync");
  const int sync_status = ::fsync(directory_fd);
  const int sync_error = errno;
  ::close(directory_fd);
  if (sync_status != 0)
    return absl::InternalError("Unable to sync TensorRT cache directory: " + std::string(std::strerror(sync_error)));
  return absl::OkStatus();
}

absl::Status publish_relocated_runtime_config(
    YAML::Node section,
    const YAML::Node& inference,
    const fs::path& inference_path) {
  auto root = cache_root();
  if (!root.ok())
    return root.status();
  auto root_status = ensure_owned_directory(*root);
  if (!root_status.ok())
    return root_status;
  const fs::path runtime_configs = *root / "runtime-configs";
  auto directory_status = ensure_owned_directory(runtime_configs);
  if (!directory_status.ok())
    return directory_status;
  std::ostringstream identity;
  identity << inference_path << '\n' << inference;
  auto digest = hm::assets::AssetManager::Sha256Bytes(identity.str());
  if (!digest.ok())
    return digest.status();
  const fs::path runtime_config = runtime_configs / (digest->substr(0, 32) + ".yaml");
  auto publish_status = publish_yaml(runtime_config, inference);
  if (!publish_status.ok())
    return publish_status;
  section["config-file"] = runtime_config.string();
  return absl::OkStatus();
}

absl::StatusOr<YAML::Node> bf16_source_identity(
    const fs::path& onnx,
    const std::string& declared_sha256,
    const YAML::Node& previous) {
  std::error_code error;
  const auto canonical = fs::weakly_canonical(onnx.parent_path(), error) / onnx.filename();
  if (error)
    return absl::FailedPreconditionError("Cannot resolve BF16 source identity: " + error.message());
  YAML::Node identity;
  identity["path"] = canonical.string();
  identity["declared-sha256"] = declared_sha256;
  if (!fs::exists(canonical, error) && !error) {
    // Offline reuse still binds the selected source path and declared digest.
    if (previous && previous.IsMap() && previous["path"].IsScalar() && previous["declared-sha256"].IsScalar() &&
        previous["sha256"].IsScalar() && previous["path"].as<std::string>() == canonical.string() &&
        previous["declared-sha256"].as<std::string>() == declared_sha256)
      return YAML::Clone(previous);
    return absl::NotFoundError("Selected BF16 source has no cached identity");
  }
  auto hash = hm::assets::AssetManager::Sha256(canonical);
  if (!hash.ok())
    return hash.status();
  identity["sha256"] = *hash;
  auto external = OnnxExternalDataFiles(canonical);
  if (!external.ok())
    return external.status();
  for (const auto& relative : *external) {
    auto tensor_hash = hm::assets::AssetManager::Sha256(canonical.parent_path() / relative);
    if (!tensor_hash.ok())
      return tensor_hash.status();
    identity["external"][relative.string()] = *tensor_hash;
  }
  return identity;
}

absl::Status prepare_bf16_engine(
    fs::path& engine,
    const YAML::Node& inference,
    const fs::path& inference_path,
    const YAML::Node& section,
    const YAML::Node& pipeline,
    bool secondary,
    const TensorRtModelCacheOptions& options) {
  if (options.cancelled && options.cancelled())
    return absl::CancelledError("BF16 engine preparation cancelled");
  auto root = cache_root();
  if (!root.ok())
    return root.status();
  auto status = ensure_owned_directory(*root);
  if (!status.ok())
    return status;
  // Private web homes resolve to the same model directory. All GIE builds use
  // one cache lock so opposite primary/secondary ordering cannot deadlock.
  std::error_code error;
  engine = fs::weakly_canonical(engine.parent_path(), error) / engine.filename();
  if (error)
    return absl::FailedPreconditionError("Cannot resolve BF16 engine cache: " + error.message());
  status = acquire_engine_lock(*root / "engine-build.lock", options.cancelled);
  if (!status.ok())
    return status;
  const auto properties = inference["property"];
  hm::inference::Bf16EngineOptions build_options{
      inference_gpu(properties, section, pipeline),
      inference_batch(properties, section, pipeline, secondary, 0),
      std::nullopt,
      options.cancelled,
      options.progress};
  if (!build_options.batch)
    return absl::InvalidArgumentError("BF16 preparation requires a positive configured batch-size");
  if (properties["workspace-size"])
    build_options.workspace_mib = properties["workspace-size"].as<unsigned>();
  status = options.validate_bf16(engine, build_options);
  if (absl::IsCancelled(status))
    return status;
  const fs::path provenance = engine.string() + ".source.yaml";
  const bool tracked = fs::exists(fs::symlink_status(provenance, error));
  // Externally prepared engines retain the existing engine-only/offline path.
  // Engines built here always have a source record, including interrupted builds.
  if (status.ok() && !tracked)
    return status;
  YAML::Node previous;
  if (tracked && fs::is_regular_file(fs::symlink_status(provenance, error))) {
    try {
      previous = YAML::LoadFile(provenance.string());
    } catch (const YAML::Exception&) {
      // A damaged record requires preparation, never adoption of an unknown source.
    }
  }
  if (!properties["onnx-file"] || !properties["onnx-file"].IsScalar())
    return absl::FailedPreconditionError("Cannot rebuild selected BF16 engine without its source ONNX: " + engine.string());
  auto onnx = resolve_path(properties["onnx-file"].as<std::string>(), inference_path.parent_path());
  auto assets = hm::assets::AssetManager::DeclaredAssets(inference, fs::absolute(inference_path));
  if (!assets.ok())
    return assets.status();
  const hm::assets::AssetSpec* selected_asset = nullptr;
  for (const auto& asset : *assets) {
    if (asset.target.lexically_normal() == onnx.lexically_normal())
      selected_asset = &asset;
  }
  const std::string declared_sha256 = selected_asset ? selected_asset->sha256 : "";
  const YAML::Node previous_source = previous && previous.IsMap() ? previous["source"] : YAML::Node();
  auto identity = bf16_source_identity(onnx, declared_sha256, previous_source);
  if (status.ok() && identity.ok() && previous && previous.IsMap() && previous["engine-sha256"].IsScalar() &&
      YAML::Dump(*identity) == YAML::Dump(previous_source)) {
    auto engine_hash = hm::assets::AssetManager::Sha256(engine);
    if (engine_hash.ok() && *engine_hash == previous["engine-sha256"].as<std::string>())
      return status;
  }
  const std::string message = "Preparing selected BF16 detector engine: " + engine.string() +
      (status.ok() ? " (selected source or cached identity changed)" : " (" + std::string(status.message()) + ")");
  if (options.progress)
    options.progress(message);
  else
    std::cout << message << '\n';
  if (selected_asset) {
    auto verified = hm::assets::AssetManager::EnsureCacheAsset(*selected_asset, {}, options.cancelled);
    if (!verified.ok())
      return verified.status();
    onnx = verified->target;
  }
  identity = bf16_source_identity(onnx, declared_sha256, {});
  if (!identity.ok())
    return identity.status();
  // A configured engine may live in a shared models/project directory. Keep
  // its permissions while retaining the ownership and no-follow checks.
  status = ensure_owned_directory(engine.parent_path(), false);
  if (!status.ok())
    return status;
  YAML::Node record;
  record["source"] = *identity;
  record["engine-sha256"] = "pending";
  // Persist intent first: a crash after engine publication cannot make a newly
  // built engine look like an untracked, externally prepared engine.
  status = publish_yaml(provenance, record);
  if (!status.ok())
    return status;
  status = options.build_bf16(onnx, engine, build_options);
  if (!status.ok())
    return status;
  auto engine_hash = hm::assets::AssetManager::Sha256(engine);
  if (!engine_hash.ok())
    return engine_hash.status();
  record["engine-sha256"] = *engine_hash;
  return publish_yaml(provenance, record);
}

absl::Status prepare_inference_config(
    YAML::Node section,
    const YAML::Node& pipeline,
    const std::string& section_name,
    const fs::path& config_directory,
    const GpuNameProvider& gpu_name,
    const TensorRtModelCacheOptions& options) {
  if (!enabled(section) || !section["config-file"] || !section["config-file"].IsScalar())
    return absl::OkStatus();
  const fs::path inference_path = resolve_path(section["config-file"].as<std::string>(), config_directory);
  const YAML::Node workspace_override = section["workspace-size"];
  if (!is_yaml(inference_path)) {
    section.remove("workspace-size");
    return absl::OkStatus();
  }
  YAML::Node inference;
  try {
    inference = YAML::LoadFile(inference_path.string());
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to read inference config " + inference_path.string() + ": " + exception.what());
  }
  YAML::Node properties = inference["property"];
  bool inference_property_override = false;
  if (workspace_override && workspace_override.IsDefined()) {
    if (!workspace_override.IsScalar())
      return absl::InvalidArgumentError("Inference workspace-size override must be a positive integer in MiB");
    try {
      if (workspace_override.as<unsigned>() == 0)
        return absl::InvalidArgumentError("Inference workspace-size override must be a positive integer in MiB");
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError("Inference workspace-size override must be a positive integer in MiB");
    }
    if (!properties || !properties.IsMap())
      return absl::InvalidArgumentError("Inference workspace-size override requires a property map");
    properties["workspace-size"] = YAML::Clone(workspace_override);
    section.remove("workspace-size");
    inference_property_override = true;
  }
  bool expanded_gpu_path = false;
  for (auto node : {properties, section}) {
    if (!node || !node["model-engine-file"] || !node["model-engine-file"].IsScalar())
      continue;
    const auto value = node["model-engine-file"].as<std::string>();
    if (value.find("{gpu}") == std::string::npos)
      continue;
    auto name = gpu_name(inference_gpu(properties, section, pipeline));
    if (!name.ok())
      return name.status();
    node["model-engine-file"] = hm::inference::ResolveGpuEnginePath(value, *name);
    expanded_gpu_path = true;
  }
  const YAML::Node required_precision = inference["hstream-prebuilt-precision"];
  if (required_precision &&
      (!required_precision.IsScalar() ||
       (required_precision.as<std::string>() != "bf16" && required_precision.as<std::string>() != "int8"))) {
    return absl::InvalidArgumentError("hstream-prebuilt-precision must be bf16 or int8");
  }
  if (required_precision &&
      (!properties || !properties.IsMap() || !properties["model-engine-file"] ||
       !properties["model-engine-file"].IsScalar()))
    return absl::InvalidArgumentError("hstream-prebuilt-precision requires property.model-engine-file");
  if (properties && properties.IsMap() && properties["model-engine-file"] &&
      properties["model-engine-file"].IsScalar()) {
    const bool overridden = section["model-engine-file"] && section["model-engine-file"].IsScalar();
    fs::path engine = overridden
        ? resolve_path(section["model-engine-file"].as<std::string>(), config_directory)
        : resolve_path(properties["model-engine-file"].as<std::string>(), inference_path.parent_path());
    const bool legacy_bf16 = lowercase(engine.filename().string()).find("_bf16.engine") != std::string::npos;
    if (required_precision || legacy_bf16) {
      const std::string precision = required_precision ? required_precision.as<std::string>() : "bf16";
      std::error_code error;
      if (required_precision && precision == "bf16") {
        auto status = prepare_bf16_engine(
            engine, inference, inference_path, section, pipeline, section_name.rfind("secondary-gie", 0) == 0, options);
        if (!status.ok())
          return status;
      }
      if (!fs::is_regular_file(engine, error) || error || fs::file_size(engine, error) == 0 || error) {
        return absl::NotFoundError(
            "Prepared " + precision + " detector engine is missing or empty: " + engine.string() +
            "; see docs/detection-precision.md for preparation with the matching TensorRT runtime");
      }
      // A prebuilt precision is a contract. On a deserialization failure,
      // nvinfer must fail instead of rebuilding FP32 from the original ONNX.
      relocate_inference_paths(properties, inference_path.parent_path(), true);
      properties["model-engine-file"] = engine.string();
      for (const char* key :
           {"onnx-file",
            "model-file",
            "proto-file",
            "uff-file",
            "tlt-encoded-model",
            "custom-network-config",
            "engine-create-func-name",
            "int8-calib-file"})
        properties.remove(key);
      inference.remove("pretrained-assets");
      inference.remove("hstream-prebuilt-precision");
      if (overridden)
        section["model-engine-file"] = engine.string();
      return publish_relocated_runtime_config(section, inference, inference_path);
    }
  }
  std::optional<fs::path> staged_custom_library;
  if (properties && properties.IsMap() && properties["custom-lib-path"] && properties["custom-lib-path"].IsScalar()) {
    staged_custom_library =
        staged_custom_library_path("custom-lib-path", properties["custom-lib-path"].as<std::string>());
  }
  const bool relocated_runtime_config_required = expanded_gpu_path || inference_property_override ||
      staged_custom_library.has_value() || inference_paths_require_expansion(properties);
  auto publish_relocated_config = [&]() -> absl::Status {
    if (!relocated_runtime_config_required)
      return absl::OkStatus();
    // DeepStream does not expand HOME spellings in inference YAML. Publishing
    // a runtime config is also required for a staged parser. Moving either
    // kind of config changes the base for every relative file property, so
    // anchor all path inputs to the original inference-config directory.
    relocate_inference_paths(properties, inference_path.parent_path(), true);
    return publish_relocated_runtime_config(section, inference, inference_path);
  };
  if (!properties || !properties.IsMap() || !properties["onnx-file"] || !properties["model-engine-file"] ||
      !properties["onnx-file"].IsScalar() || !properties["model-engine-file"].IsScalar()) {
    return publish_relocated_config();
  }

  const fs::path onnx_path = resolve_path(properties["onnx-file"].as<std::string>(), inference_path.parent_path());
  std::error_code error;
  if (!fs::is_regular_file(onnx_path, error) || error)
    return absl::NotFoundError("Configured ONNX model does not exist: " + onnx_path.string());
  if (scalar_unsigned({}, properties, "network-mode", 0) == 1) {
    if (!properties["int8-calib-file"] || !properties["int8-calib-file"].IsScalar()) {
      return absl::InvalidArgumentError(
          "Configured INT8 TensorRT inference requires an int8-calib-file; run ./run.sh --models-int8-calibrate first");
    }
    const fs::path calib_path =
        resolve_path(properties["int8-calib-file"].as<std::string>(), inference_path.parent_path());
    error.clear();
    if (!fs::is_regular_file(calib_path, error) || error) {
      return absl::NotFoundError(
          "Configured INT8 calibration table is unavailable: " + calib_path.string() +
          "; run ./run.sh --models-int8-calibrate first");
    }
  }
  const bool section_engine_override = section["model-engine-file"] && section["model-engine-file"].IsScalar();
  const fs::path configured_engine = section_engine_override
      ? resolve_path(section["model-engine-file"].as<std::string>(), config_directory)
      : resolve_path(properties["model-engine-file"].as<std::string>(), inference_path.parent_path());
  if (configured_engine.filename().empty())
    return absl::InvalidArgumentError("TensorRT model-engine-file must name an engine file");
  error.clear();
  if (fs::is_regular_file(configured_engine, error) && !error)
    return publish_relocated_config();
  if (lowercase(configured_engine.filename().string()).find("_bf16.engine") != std::string::npos) {
    return absl::NotFoundError(
        "Configured prebuilt BF16 TensorRT engine is unavailable: " + configured_engine.string() +
        "; run ./run.sh --models-bf16-build first");
  }
  // model-engine-file is a load path, not DeepStream's serialization target.
  // Even when the source ONNX directory is writable, stage it in the shared
  // cache and load the filename DeepStream derives from that staged path.
  fs::path model_source = onnx_path;
  if (::access(onnx_path.parent_path().c_str(), W_OK) == 0) {
    // Development aliases were supported before writable models were cached.
    // Resolve them before linking so the cached ONNX is never itself a symlink.
    model_source = fs::canonical(onnx_path, error);
    if (error)
      return absl::NotFoundError("Unable to resolve ONNX model: " + error.message());
  }
  auto external_paths = OnnxExternalDataFiles(model_source);
  if (!external_paths.ok())
    return external_paths.status();
  std::vector<ExternalModelFile> external_files;
  for (const auto& relative : *external_paths) {
    const fs::path source = fs::canonical(model_source.parent_path() / relative, error);
    if (error || !fs::is_regular_file(source, error) || error)
      return absl::NotFoundError("ONNX external tensor file is unavailable: " + relative.string());
    auto hash = hm::assets::AssetManager::Sha256(source);
    if (!hash.ok())
      return hash.status();
    external_files.push_back({relative, source, *hash});
  }
  auto build_digest =
      inference_build_digest(inference, section, pipeline, section_name, inference_path, external_files);
  if (!build_digest.ok())
    return build_digest.status();
  auto model_hash = hm::assets::AssetManager::Sha256(model_source);
  if (!model_hash.ok())
    return model_hash.status();
  auto root = cache_root();
  if (!root.ok())
    return root.status();
  auto root_status = ensure_owned_directory(*root);
  if (!root_status.ok())
    return root_status;
  auto device_name = gpu_name(inference_gpu(properties, section, pipeline));
  if (!device_name.ok())
    return device_name.status();
  const fs::path model_directory =
      *root / (model_hash->substr(0, 16) + "-" + build_digest->substr(0, 16) + "-" + *device_name);
  auto directory_status = ensure_owned_directory(model_directory);
  if (!directory_status.ok())
    return directory_status;

  // DeepStream derives serialization from the ONNX name, so tag the staged
  // model as well as its output. No engine for a different GPU is ever probed.
  const fs::path cached_onnx =
      model_directory / (onnx_path.stem().string() + "_" + *device_name + onnx_path.extension().string());
  auto model_status = publish_model_file(model_source, cached_onnx, *model_hash);
  if (!model_status.ok())
    return model_status;

  relocate_inference_paths(properties, inference_path.parent_path(), false);
  properties["onnx-file"] = cached_onnx.string();
  const bool secondary = section_name.rfind("secondary-gie", 0) == 0;
  fs::path cached_engine = derived_engine_path(cached_onnx, properties, section, pipeline, secondary);
  auto lock_status = acquire_engine_lock(*root / "engine-build.lock", options.cancelled);
  if (!lock_status.ok())
    return lock_status;
  if (scalar_unsigned({}, properties, "network-mode", 0) == 3) {
    // BEST resolves to a concrete precision during TensorRT build. Reuse the
    // concrete filename DeepStream emitted on a previous run when present.
    for (const char* candidate_mode : {"int8", "fp16", "fp32"}) {
      const fs::path candidate =
          derived_engine_path(cached_onnx, properties, section, pipeline, secondary, candidate_mode);
      std::error_code candidate_error;
      if (fs::is_regular_file(candidate, candidate_error) && !candidate_error) {
        cached_engine = candidate;
        break;
      }
    }
  }
  properties["model-engine-file"] = cached_engine.string();
  if (section_engine_override)
    section["model-engine-file"] = cached_engine.string();

  // Parser paths are launch-local even when their contents share one engine.
  // Keep each effective runtime config stable while another runner starts.
  auto runtime_digest = hm::assets::AssetManager::Sha256Bytes(YAML::Dump(inference));
  if (!runtime_digest.ok()) {
    release_engine_locks();
    return runtime_digest.status();
  }
  const fs::path runtime_config =
      model_directory / (inference_path.stem().string() + "." + *runtime_digest + ".runtime.yaml");
  for (const auto& file : external_files) {
    const fs::path target = model_directory / file.relative_path;
    const auto overlaps = [&](const fs::path& output) {
      const fs::path relative = target.lexically_relative(output);
      return !relative.empty() && *relative.begin() != "..";
    };
    bool conflict = overlaps(cached_onnx) || overlaps(runtime_config) || overlaps(cached_engine) ||
        overlaps(model_directory /
                 ("." + runtime_config.filename().string() + "." + std::to_string(::getpid()) + ".tmp"));
    for (const char* mode : {"fp32", "fp16", "int8"})
      conflict |= overlaps(derived_engine_path(cached_onnx, properties, section, pipeline, secondary, mode));
    if (conflict) {
      release_engine_locks();
      return absl::InvalidArgumentError(
          "ONNX external tensor location conflicts with cache output: " + target.string());
    }
    auto status = ensure_owned_directory(target.parent_path());
    if (!status.ok()) {
      release_engine_locks();
      return status;
    }
    status = publish_model_file(file.source, target, file.sha256);
    if (!status.ok()) {
      release_engine_locks();
      return status;
    }
  }

  auto publish_status = publish_yaml(runtime_config, inference);
  if (!publish_status.ok()) {
    release_engine_locks();
    return publish_status;
  }
  section["config-file"] = runtime_config.string();
  error.clear();
  const bool engine_exists = fs::is_regular_file(cached_engine, error) && !error;
  std::cout << "TensorRT engine cache " << (engine_exists ? "hit: " : "miss: ") << cached_engine << '\n';
  if (!engine_exists)
    std::cout << "DeepStream will build and save this engine before video starts; later runs reuse it.\n";
  return absl::OkStatus();
}

} // namespace

absl::Status PrepareTensorRtModelCache(
    YAML::Node pipeline,
    const fs::path& config_directory,
    const GpuNameProvider& gpu_name,
    const TensorRtModelCacheOptions& options) {
  if (!pipeline || !pipeline.IsMap())
    return absl::OkStatus();
  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("primary-gie", 0) != 0 && name.rfind("secondary-gie", 0) != 0)
      continue;
    auto status = prepare_inference_config(entry.second, pipeline, name, config_directory, gpu_name, options);
    if (!status.ok()) {
      release_engine_locks();
      return status;
    }
  }
  return absl::OkStatus();
}

void ReleaseTensorRtModelCacheLocks() {
  release_engine_locks();
}

} // namespace hm::pipeline
