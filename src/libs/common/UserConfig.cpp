#include "hstream/src/libs/common/UserConfig.h"

#include <fcntl.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"

namespace hm::user_config {
namespace {

namespace fs = std::filesystem;

bool same_file(const struct stat& left, const struct stat& right) {
  return left.st_dev == right.st_dev && left.st_ino == right.st_ino && left.st_size == right.st_size &&
      left.st_mtim.tv_sec == right.st_mtim.tv_sec && left.st_mtim.tv_nsec == right.st_mtim.tv_nsec &&
      left.st_ctim.tv_sec == right.st_ctim.tv_sec && left.st_ctim.tv_nsec == right.st_ctim.tv_nsec;
}

bool bounded_yaml(const YAML::Node& value, size_t depth, size_t& remaining) {
  if (depth > 64 || remaining == 0)
    return false;
  --remaining;
  if (value.IsMap()) {
    std::set<std::string> keys;
    for (const auto& entry : value) {
      if (!entry.first.IsScalar() || !keys.insert(entry.first.Scalar()).second ||
          !bounded_yaml(entry.second, depth + 1, remaining))
        return false;
    }
  } else if (value.IsSequence()) {
    for (const auto& entry : value)
      if (!bounded_yaml(entry, depth + 1, remaining))
        return false;
  }
  return true;
}

absl::StatusOr<std::optional<Snapshot>> frozen_snapshot() {
  const char* supplied = std::getenv("HSTREAM_USER_CONFIG_SNAPSHOT");
  if (!supplied)
    return std::optional<Snapshot>();
  const fs::path path(supplied);
  if (!path.is_absolute() || path.lexically_normal() != path)
    return absl::InvalidArgumentError("HSTREAM_USER_CONFIG_SNAPSHOT must name an absolute normalized file");
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return absl::InvalidArgumentError(absl::StrCat("Cannot open frozen user configuration: ", std::strerror(errno)));
  struct Close {
    int fd;
    ~Close() {
      ::close(fd);
    }
  } close{fd};
  struct stat before{}, after{}, named{};
  constexpr size_t kMaximumSnapshotBytes = 4 * 1024 * 1024;
  if (::fstat(fd, &before) != 0 || !S_ISREG(before.st_mode) || before.st_size < 0 ||
      static_cast<uint64_t>(before.st_size) > kMaximumSnapshotBytes)
    return absl::InvalidArgumentError("Frozen user configuration must be a regular file of at most 4 MiB");
  std::string contents(static_cast<size_t>(before.st_size), '\0');
  size_t consumed = 0;
  while (consumed < contents.size()) {
    const auto count = ::read(fd, contents.data() + consumed, contents.size() - consumed);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::InvalidArgumentError("Frozen user configuration changed while reading");
    consumed += static_cast<size_t>(count);
  }
  if (::fstat(fd, &after) != 0 || ::lstat(path.c_str(), &named) != 0 || !same_file(before, after) ||
      !same_file(after, named) || !S_ISREG(named.st_mode))
    return absl::InvalidArgumentError("Frozen user configuration changed while reading");
  try {
    const auto document = YAML::Load(contents);
    size_t remaining = 100000;
    if (!document.IsMap() || document.size() != 3 || !bounded_yaml(document, 0, remaining) ||
        !document["schema"].IsScalar() || document["schema"].as<int>() != 1 || !document["source_path"].IsScalar() ||
        !document["values"].IsMap())
      return absl::InvalidArgumentError("Invalid frozen user configuration envelope");
    const fs::path source(document["source_path"].as<std::string>());
    if (!source.empty() && (!source.is_absolute() || source.lexically_normal() != source))
      return absl::InvalidArgumentError("Frozen user configuration provenance must be absolute or empty");
    return std::optional<Snapshot>(Snapshot{YAML::Clone(document["values"]), source});
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Invalid frozen user configuration: ", error.what()));
  }
}

absl::Status sync_directory(const fs::path& directory) {
  const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return absl::InternalError(
        absl::StrCat("Failed to open directory ", directory.string(), " for sync: ", std::strerror(errno)));
  }
  if (::fsync(fd) != 0) {
    const int saved_errno = errno;
    ::close(fd);
    return absl::InternalError(
        absl::StrCat("Failed to sync directory ", directory.string(), ": ", std::strerror(saved_errno)));
  }
  if (::close(fd) != 0) {
    return absl::InternalError(
        absl::StrCat("Failed to close directory ", directory.string(), " after sync: ", std::strerror(errno)));
  }
  return absl::OkStatus();
}

absl::StatusOr<fs::path> home_directory() {
  const char* home = ::getenv("HOME");
  if (!home || !*home) {
    return absl::FailedPreconditionError("HOME is not set; cannot resolve per-user HStream paths");
  }
  return fs::path(home);
}

absl::Status write_new_file(const fs::path& path, const std::string& contents) {
  std::string temporary_pattern = path.string() + ".tmp.XXXXXX";
  std::vector<char> temporary_name(temporary_pattern.begin(), temporary_pattern.end());
  temporary_name.push_back('\0');
  const int fd = ::mkstemp(temporary_name.data());
  if (fd < 0) {
    return absl::InternalError(
        absl::StrCat("Failed to create a temporary user config beside ", path.string(), ": ", std::strerror(errno)));
  }
  const fs::path temporary_path(temporary_name.data());
  ::fcntl(fd, F_SETFD, FD_CLOEXEC);

  size_t written = 0;
  while (written < contents.size()) {
    const ssize_t result = ::write(fd, contents.data() + written, contents.size() - written);
    if (result < 0 && errno == EINTR)
      continue;
    if (result <= 0) {
      const int saved_errno = errno;
      ::close(fd);
      std::error_code ignored;
      fs::remove(temporary_path, ignored);
      return absl::InternalError(absl::StrCat("Failed to write ", path.string(), ": ", std::strerror(saved_errno)));
    }
    written += static_cast<size_t>(result);
  }
  if (::fsync(fd) != 0) {
    const int saved_errno = errno;
    ::close(fd);
    std::error_code ignored;
    fs::remove(temporary_path, ignored);
    return absl::InternalError(absl::StrCat("Failed to sync ", path.string(), ": ", std::strerror(saved_errno)));
  }
  if (::close(fd) != 0) {
    const int saved_errno = errno;
    std::error_code ignored;
    fs::remove(temporary_path, ignored);
    return absl::InternalError(absl::StrCat("Failed to close ", path.string(), ": ", std::strerror(saved_errno)));
  }
  if (::link(temporary_path.c_str(), path.c_str()) != 0 && errno != EEXIST) {
    const int saved_errno = errno;
    std::error_code ignored;
    fs::remove(temporary_path, ignored);
    return absl::InternalError(absl::StrCat("Failed to publish ", path.string(), ": ", std::strerror(saved_errno)));
  }
  std::error_code ignored;
  fs::remove(temporary_path, ignored);
  return sync_directory(path.parent_path());
}

absl::Status ensure_first_run_file(const fs::path& path) {
  std::error_code ec;
  if (fs::exists(path, ec))
    return absl::OkStatus();
  if (ec)
    return absl::InternalError(absl::StrCat("Failed to inspect ", path.string(), ": ", ec.message()));

  const fs::path parent = path.parent_path();
  bool parent_created = false;
  if (::mkdir(parent.c_str(), S_IRWXU) == 0) {
    parent_created = true;
  } else if (errno != EEXIST) {
    return absl::InternalError(absl::StrCat("Failed to create ", parent.string(), ": ", std::strerror(errno)));
  }
  if (!fs::is_directory(parent, ec) || ec) {
    return absl::InternalError(absl::StrCat("User config parent is not a directory: ", parent.string()));
  }
  if (parent_created) {
    const absl::Status home_sync = sync_directory(parent.parent_path());
    if (!home_sync.ok())
      return home_sync;
  }

  YAML::Node initial(YAML::NodeType::Map);
  auto home = home_directory();
  if (!home.ok())
    return home.status();
  initial[kPathsKey][kOutputRootKey] = (*home / "hstream_output").string();
  return write_new_file(path, YAML::Dump(initial) + "\n");
}

absl::StatusOr<fs::path> configured_path(
    const YAML::Node& config,
    const char* environment_name,
    const char* config_key,
    const char* default_leaf) {
  const char* environment_value = ::getenv(environment_name);
  if (environment_value && *environment_value)
    return fs::path(environment_value);

  auto home = home_directory();
  if (!home.ok())
    return home.status();
  if (config && config.IsMap()) {
    const YAML::Node paths = config[kPathsKey];
    const YAML::Node value = paths && paths.IsMap() ? paths[config_key] : YAML::Node();
    if (value && value.IsScalar()) {
      const std::string configured = value.as<std::string>();
      if (!configured.empty()) {
        if (configured == "~")
          return *home;
        if (configured.size() > 1 && configured[0] == '~' && configured[1] == '/')
          return *home / configured.substr(2);
        const fs::path configured_path(configured);
        return configured_path.is_absolute() ? configured_path : *home / configured_path;
      }
    }
  }
  return *home / default_leaf;
}

} // namespace

absl::StatusOr<fs::path> file_path() {
  auto home = home_directory();
  if (!home.ok())
    return home.status();
  return *home / ".hstream" / "hstream.yaml";
}

namespace {
absl::StatusOr<YAML::Node> load_preferences(bool create) {
  auto frozen = frozen_snapshot();
  if (!frozen.ok())
    return frozen.status();
  if (*frozen)
    return (**frozen).values;
  // Managed launchers own runtime scratch, not the execution user's settings.
  // Apply this here so every reader, including both Program backends and the
  // publication supervisor, keeps the same read-only preference policy.
  const char* managed = std::getenv("HSTREAM_JOB_MANAGED_RUNTIME");
  create = create && (!managed || std::strcmp(managed, "1") != 0);
  auto path = file_path();
  if (!path.ok()) {
    // Explicit environment roots remain usable in non-login automation where
    // HOME is deliberately absent. Callers that need a default path will get
    // the original HOME error from game_root()/output_root().
    const char* home = ::getenv("HOME");
    const char* game_root = ::getenv("HM_GAME_DIR");
    if ((!home || !*home) && game_root && *game_root)
      return YAML::Node(YAML::NodeType::Map);
    return path.status();
  }
  if (create) {
    const absl::Status created = ensure_first_run_file(*path);
    if (!created.ok())
      return created;
  } else {
    std::error_code error;
    const auto status = fs::symlink_status(*path, error);
    if (error == std::errc::no_such_file_or_directory || (!error && status.type() == fs::file_type::not_found))
      return YAML::Node(YAML::NodeType::Map);
    if (error)
      return absl::InternalError(absl::StrCat("Failed to inspect ", path->string(), ": ", error.message()));
  }

  try {
    YAML::Node config = YAML::LoadFile(path->string());
    if (!config || config.IsNull())
      return YAML::Node(YAML::NodeType::Map);
    if (!config.IsMap())
      return absl::InvalidArgumentError(absl::StrCat("User config must be a YAML map: ", path->string()));
    return config;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Failed to load user config ", path->string(), ": ", error.what()));
  }
}

} // namespace

absl::StatusOr<YAML::Node> load_preferences_or_create() {
  return load_preferences(true);
}

absl::StatusOr<fs::path> defaults_path() {
  auto home = home_directory();
  if (!home.ok())
    return home.status();
  return *home / ".config" / "hstream-ui" / "defaults.yaml";
}

absl::StatusOr<fs::path> active_file_path() {
  auto frozen = frozen_snapshot();
  if (!frozen.ok())
    return frozen.status();
  if (*frozen)
    return (**frozen).path;
  auto path = defaults_path();
  if (!path.ok())
    return path.status();
  std::error_code error;
  const auto status = fs::symlink_status(*path, error);
  if (error == std::errc::no_such_file_or_directory || (!error && status.type() == fs::file_type::not_found))
    return file_path();
  if (error)
    return absl::InternalError(absl::StrCat("Failed to inspect ", path->string(), ": ", error.message()));
  return path;
}

absl::StatusOr<YAML::Node> load_defaults() {
  auto frozen = frozen_snapshot();
  if (!frozen.ok())
    return frozen.status();
  if (*frozen)
    return (**frozen).values;
  auto path = defaults_path();
  if (!path.ok()) {
    const char* game_root = std::getenv("HM_GAME_DIR");
    if (game_root && *game_root)
      return YAML::Node(YAML::NodeType::Map);
    return path.status();
  }
  std::error_code error;
  const auto status = fs::symlink_status(*path, error);
  if (error == std::errc::no_such_file_or_directory || (!error && status.type() == fs::file_type::not_found))
    return YAML::Node(YAML::NodeType::Map);
  if (error)
    return absl::InternalError(absl::StrCat("Failed to inspect ", path->string(), ": ", error.message()));
  try {
    auto config = YAML::LoadFile(path->string());
    if (!config || config.IsNull())
      return YAML::Node(YAML::NodeType::Map);
    if (!config.IsMap())
      return absl::InvalidArgumentError(absl::StrCat("UI defaults must be a YAML map: ", path->string()));
    return config;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Failed to load UI defaults ", path->string(), ": ", error.what()));
  }
}

namespace {
YAML::Node overlay_defaults(const YAML::Node& lower, const YAML::Node& upper) {
  if (!lower.IsMap() || !upper.IsMap())
    return YAML::Clone(upper);
  YAML::Node result = YAML::Clone(lower);
  for (const auto& entry : upper) {
    const auto key = entry.first.as<std::string>();
    const YAML::Node previous = result[key];
    result[key] = overlay_defaults(previous, entry.second);
  }
  return result;
}
} // namespace

namespace {
// Capture the named layout catalog with the user layer. A managed worker
// receives these bytes in its immutable snapshot, including rink assignments.
absl::StatusOr<Snapshot> with_scoreboard_catalog(Snapshot snapshot, const fs::path& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ENOENT)
      return snapshot;
    return absl::InvalidArgumentError(absl::StrCat("Cannot open scoreboard layout catalog: ", std::strerror(errno)));
  }
  struct Close {
    int fd;
    ~Close() {
      ::close(fd);
    }
  } close{fd};
  struct stat info{};
  if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > 512 * 1024)
    return absl::InvalidArgumentError("Expected a regular scoreboard catalog file of at most 512 KiB");
  std::string contents(info.st_size, '\0');
  size_t used = 0;
  while (used < contents.size()) {
    const auto count = ::read(fd, contents.data() + used, contents.size() - used);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::DataLossError("Incomplete scoreboard layout catalog");
    used += count;
  }
  try {
    snapshot.values["rink"]["scoreboard"]["readings"]["catalog"] = contents;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Invalid scoreboard user configuration: ", error.what()));
  }
  return snapshot;
}

absl::StatusOr<Snapshot> load_snapshot_impl(bool create) {
  auto frozen = frozen_snapshot();
  if (!frozen.ok())
    return frozen.status();
  if (*frozen)
    return **frozen;
  auto preferences = load_preferences(create);
  if (!preferences.ok())
    return preferences.status();
  const auto legacy = file_path();
  if (!legacy.ok())
    return Snapshot{*preferences, {}}; // Explicit non-login roots; no HOME-backed document.
  const auto active = active_file_path();
  if (!active.ok())
    return active.status();
  const auto path = defaults_path();
  if (!path.ok())
    return path.status();
  const auto catalog = path->parent_path() / "scoreboard-layouts.json";
  if (*active == *legacy)
    return with_scoreboard_catalog(Snapshot{*preferences, *legacy}, catalog);
  auto defaults = load_defaults();
  if (!defaults.ok())
    return defaults.status();
  try {
    // Saving Defaults explicitly opts into baseline + defaults + game tuning.
    // Do not merge older tuning aliases back into that layer, including after
    // Reset publishes {}. Keep the legacy document intact for compatibility.
    YAML::Node paths(YAML::NodeType::Map);
    if ((*preferences)[kPathsKey])
      paths[kPathsKey] = YAML::Clone((*preferences)[kPathsKey]);
    return with_scoreboard_catalog(Snapshot{overlay_defaults(paths, *defaults), *active}, catalog);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Invalid UI defaults overlay: ", error.what()));
  }
}

} // namespace

absl::StatusOr<Snapshot> load_snapshot_or_create() {
  return load_snapshot_impl(true);
}

absl::StatusOr<Snapshot> load_snapshot() {
  return load_snapshot_impl(false);
}

absl::StatusOr<YAML::Node> load_or_create() {
  auto snapshot = load_snapshot_or_create();
  if (!snapshot.ok())
    return snapshot.status();
  return snapshot->values;
}

absl::StatusOr<fs::path> game_root(const YAML::Node& config) {
  return configured_path(config, "HM_GAME_DIR", kGameRootKey, "Videos");
}

absl::StatusOr<fs::path> output_root(const YAML::Node& config) {
  return configured_path(config, "HM_OUTPUT_WORK_DIR", kOutputRootKey, "hstream_output");
}

} // namespace hm::user_config
