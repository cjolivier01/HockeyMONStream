#include "hstream/src/libs/stitching/TransactionState.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hm::stitching {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaximumRinkConfigRollbackBytes = 16ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumRinkMaskRollbackBytes = 128ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumStitchedSnapshotRollbackBytes = 512ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumOwnershipMarkerBytes = 16 * 1024;

struct RecoveryMarkerNames {
  const char* protocol;
  const char* pending;
};

RecoveryMarkerNames recovery_marker_names(TransactionJournalKind kind) {
  switch (kind) {
    case TransactionJournalKind::kRink:
      return {".hstream-rink-journal-v1", ".hstream-rink-recovery-pending"};
    case TransactionJournalKind::kStitch:
      return {".hstream-stitch-journal-v1", ".hstream-stitch-recovery-pending"};
  }
  return {nullptr, nullptr};
}

absl::StatusOr<bool> regular_empty_marker_exists(int root_descriptor, const char* name) {
  struct stat metadata{};
  if (::fstatat(root_descriptor, name, &metadata, AT_SYMLINK_NOFOLLOW) == 0) {
    if (!S_ISREG(metadata.st_mode) || metadata.st_size != 0)
      return absl::FailedPreconditionError("Invalid transaction recovery marker: " + std::string(name));
    return true;
  }
  if (errno == ENOENT)
    return false;
  return absl::InternalError(
      "Unable to inspect transaction recovery marker " + std::string(name) + ": " + std::strerror(errno));
}

absl::Status ensure_empty_marker(int root_descriptor, const char* name) {
  auto exists = regular_empty_marker_exists(root_descriptor, name);
  if (!exists.ok())
    return exists.status();
  if (*exists)
    return absl::OkStatus();

  static std::atomic<uint64_t> temporary_sequence{0};
  const std::string temporary = "." + std::string(name) + ".tmp-" + std::to_string(::getpid()) + "-" +
      std::to_string(temporary_sequence.fetch_add(1, std::memory_order_relaxed));
  const int descriptor =
      ::openat(root_descriptor, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (descriptor < 0)
    return absl::InternalError("Unable to create transaction recovery marker: " + std::string(std::strerror(errno)));
  struct TemporaryCleanup {
    int root_descriptor;
    int descriptor;
    std::string name;
    ~TemporaryCleanup() {
      if (descriptor >= 0)
        ::close(descriptor);
      if (!name.empty())
        ::unlinkat(root_descriptor, name.c_str(), 0);
    }
  } cleanup{root_descriptor, descriptor, temporary};
  if (::fsync(descriptor) != 0)
    return absl::InternalError("Unable to sync transaction recovery marker: " + std::string(std::strerror(errno)));
  if (::close(descriptor) != 0) {
    cleanup.descriptor = -1;
    return absl::InternalError("Unable to close transaction recovery marker: " + std::string(std::strerror(errno)));
  }
  cleanup.descriptor = -1;
  if (::linkat(root_descriptor, temporary.c_str(), root_descriptor, name, 0) != 0) {
    if (errno != EEXIST)
      return absl::InternalError("Unable to publish transaction recovery marker: " + std::string(std::strerror(errno)));
    auto raced = regular_empty_marker_exists(root_descriptor, name);
    if (!raced.ok() || !*raced)
      return raced.ok() ? absl::FailedPreconditionError("Invalid transaction recovery marker") : raced.status();
  }
  if (::unlinkat(root_descriptor, temporary.c_str(), 0) != 0)
    return absl::InternalError("Unable to remove temporary recovery marker: " + std::string(std::strerror(errno)));
  cleanup.name.clear();
  if (::fsync(root_descriptor) != 0)
    return absl::InternalError("Unable to sync transaction recovery marker: " + std::string(std::strerror(errno)));
  return absl::OkStatus();
}

absl::Status clear_empty_marker(int root_descriptor, const char* name) {
  auto exists = regular_empty_marker_exists(root_descriptor, name);
  if (!exists.ok())
    return exists.status();
  if (!*exists)
    return absl::OkStatus();
  if (::unlinkat(root_descriptor, name, 0) != 0)
    return absl::InternalError("Unable to clear transaction recovery marker: " + std::string(std::strerror(errno)));
  if (::fsync(root_descriptor) != 0)
    return absl::InternalError(
        "Unable to sync cleared transaction recovery marker: " + std::string(std::strerror(errno)));
  return absl::OkStatus();
}

absl::Status synchronize_protocol_marker(int root_descriptor, const char* name) {
  struct stat root_metadata{};
  if (::fstat(root_descriptor, &root_metadata) != 0)
    return absl::InternalError("Unable to inspect transaction recovery root: " + std::string(std::strerror(errno)));
  const int descriptor = ::openat(root_descriptor, name, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::InternalError(
        "Unable to open transaction recovery protocol marker: " + std::string(std::strerror(errno)));
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat marker_metadata{};
  if (::fstat(descriptor, &marker_metadata) != 0 || !S_ISREG(marker_metadata.st_mode) || marker_metadata.st_size != 0)
    return absl::FailedPreconditionError("Invalid transaction recovery protocol marker: " + std::string(name));
  timespec times[2] = {};
  times[0].tv_nsec = UTIME_OMIT;
  times[1] = root_metadata.st_mtim;
  if (::futimens(descriptor, times) != 0 || ::fsync(descriptor) != 0)
    return absl::InternalError(
        "Unable to synchronize transaction recovery protocol marker: " + std::string(std::strerror(errno)));
  struct stat verified_root{};
  if (::fstat(root_descriptor, &verified_root) != 0 || root_metadata.st_mtim.tv_sec != verified_root.st_mtim.tv_sec ||
      root_metadata.st_mtim.tv_nsec != verified_root.st_mtim.tv_nsec) {
    return absl::AbortedError("Transaction recovery root changed while synchronizing its protocol marker");
  }
  return absl::OkStatus();
}

absl::StatusOr<int> open_recovery_root(const fs::path& root) {
  const int descriptor = ::open(root.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError(
        "Unable to open transaction recovery root: " + std::string(std::strerror(errno)));
  return descriptor;
}

size_t maximum_rink_rollback_bytes(const fs::path& source) {
  const std::string name = source.filename().string();
  if (name == "config.yaml")
    return kMaximumRinkConfigRollbackBytes;
  if (name == "s.png")
    return kMaximumStitchedSnapshotRollbackBytes;
  if (is_rink_mask_artifact_name(name))
    return kMaximumRinkMaskRollbackBytes;
  return 0;
}

absl::Status fsync_directory(const fs::path& directory) {
  const std::string filename = directory.filename().string();
  const bool pinned_self_descriptor = directory.parent_path() == fs::path("/proc/self/fd") && !filename.empty() &&
      std::all_of(filename.begin(), filename.end(), [](unsigned char value) { return std::isdigit(value); });
  const int flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | (pinned_self_descriptor ? 0 : O_NOFOLLOW);
  const int descriptor = ::open(directory.c_str(), flags);
  if (descriptor < 0) {
    return absl::InternalError(
        "Unable to open transaction directory for fsync: " + directory.string() + ": " + std::strerror(errno));
  }
  const int result = ::fsync(descriptor);
  const int saved_errno = errno;
  ::close(descriptor);
  if (result != 0) {
    return absl::InternalError(
        "Unable to fsync transaction directory " + directory.string() + ": " + std::strerror(saved_errno));
  }
  return absl::OkStatus();
}

bool same_inode(const struct stat& first, const struct stat& second) {
  return first.st_dev == second.st_dev && first.st_ino == second.st_ino;
}

bool same_file_snapshot(const struct stat& first, const struct stat& second) {
  return same_inode(first, second) && first.st_mode == second.st_mode && first.st_size == second.st_size &&
      first.st_mtim.tv_sec == second.st_mtim.tv_sec && first.st_mtim.tv_nsec == second.st_mtim.tv_nsec &&
      first.st_ctim.tv_sec == second.st_ctim.tv_sec && first.st_ctim.tv_nsec == second.st_ctim.tv_nsec;
}

absl::Status verify_directory_binding(int parent_descriptor, const std::string& name, int directory_descriptor) {
  struct stat expected{};
  struct stat current{};
  if (::fstat(directory_descriptor, &expected) != 0 || !S_ISDIR(expected.st_mode))
    return absl::InternalError("Unable to inspect pinned transaction directory: " + std::string(std::strerror(errno)));
  if (::fstatat(parent_descriptor, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) != 0) {
    return absl::AbortedError(
        "Transaction directory binding changed during recovery: " + std::string(std::strerror(errno)));
  }
  if (!S_ISDIR(current.st_mode) || !same_inode(expected, current))
    return absl::AbortedError("Transaction directory binding changed during recovery: " + name);
  return absl::OkStatus();
}

bool is_nfs_tombstone_name(const std::string& name) {
  return name.size() > 4 && name.compare(0, 4, ".nfs") == 0 &&
      std::all_of(name.begin() + 4, name.end(), [](unsigned char value) { return std::isxdigit(value); });
}

enum class CleanedDirectoryContents { kEmpty, kNfsTombstones, kOtherEntries };

absl::StatusOr<CleanedDirectoryContents> inspect_cleaned_directory(int directory_descriptor) {
  // Open a fresh file description so enumeration cannot inherit a previous
  // cleanup iterator's offset or buffered directory entries.
  const int iterator_descriptor =
      ::openat(directory_descriptor, ".", O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK);
  if (iterator_descriptor < 0)
    return absl::InternalError("Unable to inspect cleaned transaction directory: " + std::string(std::strerror(errno)));
  DIR* iterator = ::fdopendir(iterator_descriptor);
  if (iterator == nullptr) {
    const int saved_errno = errno;
    ::close(iterator_descriptor);
    return absl::InternalError(
        "Unable to enumerate cleaned transaction directory: " + std::string(std::strerror(saved_errno)));
  }
  struct IteratorCleanup {
    DIR* iterator;
    ~IteratorCleanup() {
      ::closedir(iterator);
    }
  } cleanup{iterator};
  CleanedDirectoryContents contents = CleanedDirectoryContents::kEmpty;
  while (true) {
    errno = 0;
    dirent* entry = ::readdir(iterator);
    if (entry == nullptr) {
      if (errno != 0)
        return absl::InternalError(
            "Unable to enumerate cleaned transaction directory: " + std::string(std::strerror(errno)));
      return contents;
    }
    const std::string name(entry->d_name);
    if (name == "." || name == "..")
      continue;
    if (!is_nfs_tombstone_name(name))
      return CleanedDirectoryContents::kOtherEntries;
    struct stat metadata{};
    if (::fstatat(directory_descriptor, name.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno == ENOENT)
        continue;
      return absl::InternalError("Unable to inspect remaining NFS entry: " + std::string(std::strerror(errno)));
    }
    if (!S_ISREG(metadata.st_mode))
      return CleanedDirectoryContents::kOtherEntries;
    contents = CleanedDirectoryContents::kNfsTombstones;
  }
}

absl::Status remove_empty_pinned_directory(int parent_descriptor, const std::string& name, int directory_descriptor) {
  constexpr size_t kMaximumAttempts = 4;
  const auto started = std::chrono::steady_clock::now();
  const auto empty_deadline = started + std::chrono::milliseconds(500);
  // Desktop file-monitor references have kept deleted NFS markers alive for
  // over five seconds. Give only regular NFS tombstones a longer, bounded grace.
  const auto nfs_deadline = started + std::chrono::seconds(8);
  const auto wait_until_empty = [&]() -> absl::Status {
    while (true) {
      auto binding = verify_directory_binding(parent_descriptor, name, directory_descriptor);
      if (!binding.ok())
        return binding;
      auto contents = inspect_cleaned_directory(directory_descriptor);
      if (!contents.ok())
        return contents.status();
      if (*contents == CleanedDirectoryContents::kEmpty)
        return absl::OkStatus();
      const auto deadline = *contents == CleanedDirectoryContents::kNfsTombstones ? nfs_deadline : empty_deadline;
      if (std::chrono::steady_clock::now() >= deadline)
        return absl::AbortedError("Transaction directory remains nonempty after cleanup: " + name);
      // NFS may retain a silly-renamed .nfs entry while another reader or a
      // filesystem monitor releases its reference. Wait for it to disappear;
      // never unlink entries that appeared after the original cleanup pass.
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  };
  for (size_t attempt = 0; attempt < kMaximumAttempts; ++attempt) {
    auto binding = verify_directory_binding(parent_descriptor, name, directory_descriptor);
    if (!binding.ok())
      return binding;
    if (attempt != 0) {
      auto empty = wait_until_empty();
      if (!empty.ok())
        return empty;
      binding = verify_directory_binding(parent_descriptor, name, directory_descriptor);
      if (!binding.ok())
        return binding;
    }
    const char* failure = std::getenv("HM_TEST_TRANSACTION_RMDIR_FAILURE");
    if (attempt == 0 && failure != nullptr && std::strcmp(failure, "nonempty") == 0) {
      const int descriptor = ::openat(
          directory_descriptor,
          ".injected-concurrent-entry",
          O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
          0600);
      if (descriptor < 0)
        return absl::InternalError("Unable to inject concurrent transaction entry");
      ::close(descriptor);
    }
    const bool inject_not_empty = failure != nullptr &&
        (std::strcmp(failure, "exhausted") == 0 || (attempt == 0 && std::strcmp(failure, "transient") == 0));
    if (!inject_not_empty && ::unlinkat(parent_descriptor, name.c_str(), AT_REMOVEDIR) == 0)
      return absl::OkStatus();
    const int removal_errno = inject_not_empty ? ENOTEMPTY : errno;
    if (removal_errno != ENOTEMPTY || attempt + 1 == kMaximumAttempts) {
      return absl::InternalError(
          "Unable to remove recovered transaction " + name + ": " + std::strerror(removal_errno));
    }
    // NFS can transiently report ENOTEMPTY after the last unlink. Retry only
    // the empty-directory removal, never deletion of newly appearing entries.
    auto empty = wait_until_empty();
    if (!empty.ok())
      return empty;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return absl::InternalError("Transaction directory removal exhausted retries");
}

absl::Status remove_directory_contents_no_follow(int directory_descriptor, std::string_view retained_entry_name = {}) {
  const int iterator_descriptor = ::dup(directory_descriptor);
  if (iterator_descriptor < 0)
    return absl::InternalError(
        "Unable to duplicate transaction directory descriptor: " + std::string(std::strerror(errno)));
  DIR* iterator = ::fdopendir(iterator_descriptor);
  if (iterator == nullptr) {
    const int saved_errno = errno;
    ::close(iterator_descriptor);
    return absl::InternalError("Unable to enumerate transaction directory: " + std::string(std::strerror(saved_errno)));
  }
  struct IteratorCleanup {
    DIR* iterator;
    ~IteratorCleanup() {
      ::closedir(iterator);
    }
  } cleanup{iterator};
  ::rewinddir(iterator);

  size_t removed_entries = 0;
  while (true) {
    errno = 0;
    dirent* entry = ::readdir(iterator);
    if (entry == nullptr) {
      if (errno != 0)
        return absl::InternalError("Unable to enumerate transaction directory: " + std::string(std::strerror(errno)));
      break;
    }
    const std::string name(entry->d_name);
    if (name == "." || name == "..")
      continue;
    if (!retained_entry_name.empty() && name == retained_entry_name)
      continue;
    struct stat metadata{};
    if (::fstatat(directory_descriptor, name.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno == ENOENT && is_nfs_tombstone_name(name))
        continue;
      return absl::AbortedError("Transaction entry changed during cleanup: " + name + ": " + std::strerror(errno));
    }
    if (S_ISDIR(metadata.st_mode)) {
      const int child_descriptor =
          ::openat(directory_descriptor, name.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK);
      if (child_descriptor < 0)
        return absl::AbortedError("Transaction directory changed during cleanup: " + name);
      struct ChildCleanup {
        int descriptor;
        ~ChildCleanup() {
          ::close(descriptor);
        }
      } child_cleanup{child_descriptor};
      struct stat opened_metadata{};
      if (::fstat(child_descriptor, &opened_metadata) != 0 || !same_inode(metadata, opened_metadata))
        return absl::AbortedError("Transaction directory changed during cleanup: " + name);
      auto status = remove_directory_contents_no_follow(child_descriptor);
      if (!status.ok())
        return status;
      status = remove_empty_pinned_directory(directory_descriptor, name, child_descriptor);
      if (!status.ok())
        return status;
    } else {
      const char* busy_entry = std::getenv("HM_TEST_TRANSACTION_BUSY_NFS_ENTRY");
      const bool inject_busy = busy_entry != nullptr && name == busy_entry;
      if (inject_busy || ::unlinkat(directory_descriptor, name.c_str(), 0) != 0) {
        const int removal_errno = inject_busy ? EBUSY : errno;
        if (S_ISREG(metadata.st_mode) && is_nfs_tombstone_name(name) &&
            (removal_errno == EBUSY || removal_errno == ENOENT)) {
          // A prior cleanup can leave an NFS silly-rename held by a reader.
          // Let the kernel remove it, then use the bounded empty-directory
          // check below (also for nested directories) before removing its parent.
          continue;
        }
        return absl::InternalError("Unable to remove transaction entry " + name + ": " + std::strerror(removal_errno));
      }
    }
    ++removed_entries;
    if (!retained_entry_name.empty()) {
      const char* interrupt_after = std::getenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY");
      if (interrupt_after != nullptr &&
          removed_entries == static_cast<size_t>(std::strtoull(interrupt_after, nullptr, 10))) {
        return absl::InternalError("Injected transaction cleanup interruption");
      }
    }
  }
  if (::fsync(directory_descriptor) != 0)
    return absl::InternalError("Unable to sync cleaned transaction directory: " + std::string(std::strerror(errno)));
  return absl::OkStatus();
}

} // namespace

bool is_rink_mask_artifact_name(std::string_view name) {
  if (name == kRinkMaskPaintArtifact)
    return true;
  constexpr std::string_view prefix = "rink_mask_";
  constexpr std::string_view suffix = ".png";
  if (name.size() <= prefix.size() + suffix.size() || name.compare(0, prefix.size(), prefix) != 0 ||
      name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
    return false;
  }
  const auto index = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
  return (index.size() == 1 || index.front() != '0') &&
      std::all_of(index.begin(), index.end(), [](unsigned char value) { return std::isdigit(value); });
}

PinnedDirectory::~PinnedDirectory() {
  if (descriptor_ >= 0)
    ::close(descriptor_);
}

PinnedDirectory::PinnedDirectory(PinnedDirectory&& other) noexcept : descriptor_(other.descriptor_) {
  other.descriptor_ = -1;
}

PinnedDirectory& PinnedDirectory::operator=(PinnedDirectory&& other) noexcept {
  if (this == &other)
    return *this;
  if (descriptor_ >= 0)
    ::close(descriptor_);
  descriptor_ = other.descriptor_;
  other.descriptor_ = -1;
  return *this;
}

absl::StatusOr<PinnedDirectory> PinnedDirectory::Open(const fs::path& path, const std::string& description) {
  // The caller-selected game directory may itself be a symlink. Follow that
  // boundary once and pin the resolved directory; children are opened no-follow.
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError("Unable to open " + description + ": " + std::strerror(errno));
  return PinnedDirectory(descriptor);
}

absl::StatusOr<std::optional<PinnedDirectory>> PinnedDirectory::OpenChild(
    const std::string& name,
    const std::string& description) const {
  if (descriptor_ < 0 || fs::path(name).filename() != name || name == "." || name == "..")
    return absl::InvalidArgumentError("Invalid child directory name: " + name);
  const int descriptor =
      ::openat(descriptor_, name.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT)
      return std::optional<PinnedDirectory>();
    return absl::FailedPreconditionError("Unable to open " + description + ": " + std::strerror(errno));
  }
  return std::optional<PinnedDirectory>(PinnedDirectory(descriptor));
}

fs::path PinnedDirectory::path() const {
  return fs::path("/proc/self/fd") / std::to_string(descriptor_);
}

PinnedRinkRollbackArtifact::~PinnedRinkRollbackArtifact() {
  if (descriptor_ >= 0)
    ::close(descriptor_);
}

PinnedRinkRollbackArtifact::PinnedRinkRollbackArtifact(PinnedRinkRollbackArtifact&& other) noexcept
    : descriptor_(other.descriptor_), name_(std::move(other.name_)), size_(other.size_) {
  other.descriptor_ = -1;
  other.size_ = 0;
}

PinnedRinkRollbackArtifact& PinnedRinkRollbackArtifact::operator=(PinnedRinkRollbackArtifact&& other) noexcept {
  if (this == &other)
    return *this;
  if (descriptor_ >= 0)
    ::close(descriptor_);
  descriptor_ = other.descriptor_;
  name_ = std::move(other.name_);
  size_ = other.size_;
  other.descriptor_ = -1;
  other.size_ = 0;
  return *this;
}

absl::StatusOr<PinnedRinkRollbackArtifact> PinnedRinkRollbackArtifact::Open(
    const PinnedDirectory& directory,
    const std::string& name) {
  if (fs::path(name).filename() != name || name == "." || name == "..")
    return absl::InvalidArgumentError("Invalid rink rollback artifact name: " + name);
  const size_t maximum_bytes = maximum_rink_rollback_bytes(name);
  if (maximum_bytes == 0)
    return absl::FailedPreconditionError("Unrecognized rink rollback artifact: " + name);
  const int descriptor = ::openat(directory.descriptor(), name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError("Unable to pin rink rollback artifact " + name + ": " + std::strerror(errno));
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
      static_cast<uint64_t>(metadata.st_size) > maximum_bytes) {
    ::close(descriptor);
    return absl::FailedPreconditionError("Rink rollback artifact is invalid or oversized: " + name);
  }
  return PinnedRinkRollbackArtifact(descriptor, name, static_cast<uint64_t>(metadata.st_size));
}

absl::Status remove_pinned_directory(
    const PinnedDirectory& parent,
    const std::string& name,
    const PinnedDirectory& directory,
    std::string_view ownership_marker_name) {
  auto status = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
  if (!status.ok())
    return status;
  const fs::path marker_path(ownership_marker_name);
  if (marker_path.has_parent_path()) {
    // Candidate games keep their ownership config in private state. Preserve
    // the entire pinned marker directory until its siblings have been retired,
    // then use the ordinary leaf-marker protocol for that directory itself.
    if (marker_path.parent_path() != "_hockeymon" || marker_path.filename() != "config.yaml")
      return absl::InvalidArgumentError("Unsupported nested transaction ownership marker");
    const std::string child_name = marker_path.parent_path().string();
    auto child = directory.OpenChild(child_name, "candidate game state");
    if (!child.ok())
      return child.status();
    if (!*child)
      return absl::FailedPreconditionError("Candidate game has no state directory");
    auto contents = read_bounded_regular_file_no_follow(
        (**child).path() / marker_path.filename(), kMaximumOwnershipMarkerBytes, "candidate ownership config");
    if (!contents.ok())
      return contents.status();
    status = remove_directory_contents_no_follow(directory.descriptor(), child_name);
    if (!status.ok())
      return status;
    status = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
    if (!status.ok())
      return status;
    status = remove_pinned_directory(directory, child_name, **child, marker_path.filename().string());
    if (!status.ok())
      return status;
    status = remove_empty_pinned_directory(parent.descriptor(), name, directory.descriptor());
    if (!status.ok()) {
      // A late entry or transient filesystem error must not orphan the
      // candidate after its last ownership record has been removed.
      auto restored = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
      if (restored.ok() && ::mkdirat(directory.descriptor(), child_name.c_str(), 0700) != 0)
        restored =
            absl::InternalError("Unable to restore candidate state directory: " + std::string(std::strerror(errno)));
      if (restored.ok()) {
        auto replacement = directory.OpenChild(child_name, "restored candidate state");
        if (!replacement.ok())
          restored = replacement.status();
        else if (!*replacement)
          restored = absl::AbortedError("Restored candidate state disappeared");
        else {
          restored = write_owned_directory_marker((**replacement).path(), marker_path.filename().string(), *contents);
          if (restored.ok())
            restored = fsync_directory((**replacement).path());
        }
      }
      if (restored.ok())
        restored = fsync_directory(directory.path());
      if (!restored.ok())
        return absl::InternalError(
            std::string(status.message()) +
            "; unable to restore candidate ownership: " + std::string(restored.message()));
      return status;
    }
    return fsync_directory(parent.path());
  }
  std::string marker_contents;
  if (!ownership_marker_name.empty()) {
    auto contents = read_bounded_regular_file_no_follow(
        directory.path() / ownership_marker_name, kMaximumOwnershipMarkerBytes, "transaction ownership marker");
    if (!contents.ok())
      return contents.status();
    marker_contents = std::move(*contents);
  }
  status = remove_directory_contents_no_follow(directory.descriptor(), ownership_marker_name);
  if (!status.ok())
    return status;
  status = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
  if (!status.ok())
    return status;
  const auto restore_ownership = [&](const absl::Status& failure) {
    if (ownership_marker_name.empty())
      return failure;
    auto restored = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
    if (restored.ok())
      restored = write_owned_directory_marker(directory.path(), ownership_marker_name, marker_contents);
    if (restored.ok() && ::fsync(directory.descriptor()) != 0)
      restored = absl::InternalError("Unable to sync restored ownership marker: " + std::string(std::strerror(errno)));
    if (!restored.ok()) {
      return absl::InternalError(
          std::string(failure.message()) +
          "; unable to restore transaction ownership: " + std::string(restored.message()));
    }
    return failure;
  };
  if (!ownership_marker_name.empty()) {
    if (::unlinkat(directory.descriptor(), std::string(ownership_marker_name).c_str(), 0) != 0) {
      return absl::InternalError("Unable to remove transaction ownership marker: " + std::string(std::strerror(errno)));
    }
    if (::fsync(directory.descriptor()) != 0) {
      return restore_ownership(
          absl::InternalError(
              "Unable to sync transaction ownership-marker removal: " + std::string(std::strerror(errno))));
    }
    status = verify_directory_binding(parent.descriptor(), name, directory.descriptor());
    if (!status.ok())
      return restore_ownership(status);
  }
  status = remove_empty_pinned_directory(parent.descriptor(), name, directory.descriptor());
  if (!status.ok())
    return restore_ownership(status);
  if (::fsync(parent.descriptor()) != 0)
    return absl::InternalError("Unable to sync recovered transaction removal: " + std::string(std::strerror(errno)));
  return absl::OkStatus();
}

absl::StatusOr<std::string> read_bounded_regular_file_no_follow(
    const fs::path& path,
    size_t maximum_bytes,
    const std::string& description) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError("Unable to open " + description + ": " + std::strerror(errno));
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
      static_cast<uint64_t>(metadata.st_size) > maximum_bytes) {
    return absl::FailedPreconditionError("Invalid " + description);
  }
  std::string contents(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::read(descriptor, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Unable to read " + description);
    offset += static_cast<size_t>(count);
  }
  struct stat verified_metadata{};
  if (::fstat(descriptor, &verified_metadata) != 0 || !same_file_snapshot(metadata, verified_metadata))
    return absl::AbortedError(description + " changed while it was being read");
  return contents;
}

absl::Status write_owned_directory_marker(
    const fs::path& directory,
    std::string_view marker_name,
    std::string_view contents) {
  const fs::path path = directory / marker_name;
  const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (descriptor < 0)
    return absl::InternalError(
        "Unable to create work-directory ownership marker: " + std::string(std::strerror(errno)));
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::write(descriptor, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0) {
      const int saved_errno = errno;
      ::close(descriptor);
      ::unlink(path.c_str());
      return absl::InternalError(
          "Unable to write work-directory ownership marker: " + std::string(std::strerror(saved_errno)));
    }
    offset += static_cast<size_t>(count);
  }
  if (::fsync(descriptor) != 0) {
    const int saved_errno = errno;
    ::close(descriptor);
    ::unlink(path.c_str());
    return absl::InternalError(
        "Unable to sync work-directory ownership marker: " + std::string(std::strerror(saved_errno)));
  }
  if (::close(descriptor) != 0) {
    const int saved_errno = errno;
    ::unlink(path.c_str());
    return absl::InternalError(
        "Unable to close work-directory ownership marker: " + std::string(std::strerror(saved_errno)));
  }
  return absl::OkStatus();
}

absl::StatusOr<bool> owned_directory_marker_matches(
    const fs::path& directory,
    std::string_view marker_name,
    std::string_view contents) {
  const fs::path path = directory / marker_name;
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT || errno == ELOOP || errno == EACCES)
      return false;
    return absl::FailedPreconditionError(
        "Unable to open work-directory ownership marker: " + std::string(std::strerror(errno)));
  }
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
      static_cast<uint64_t>(metadata.st_size) != contents.size()) {
    return false;
  }
  std::string actual(contents.size(), '\0');
  size_t offset = 0;
  while (offset < actual.size()) {
    const ssize_t count = ::read(descriptor, actual.data() + offset, actual.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Unable to read work-directory ownership marker");
    offset += static_cast<size_t>(count);
  }
  struct stat verified{};
  if (::fstat(descriptor, &verified) != 0 || metadata.st_dev != verified.st_dev || metadata.st_ino != verified.st_ino ||
      metadata.st_size != verified.st_size || metadata.st_mtim.tv_sec != verified.st_mtim.tv_sec ||
      metadata.st_mtim.tv_nsec != verified.st_mtim.tv_nsec) {
    return absl::AbortedError("Work-directory ownership marker changed while it was being read");
  }
  return actual == contents;
}

absl::Status remove_owned_directory(
    const fs::path& directory,
    std::string_view marker_name,
    std::string_view marker_contents) {
  if (directory.empty() || directory.filename().empty() || marker_name.empty())
    return absl::InvalidArgumentError("Invalid owned work-directory removal request");
  auto parent = PinnedDirectory::Open(directory.parent_path(), "owned work-directory parent");
  if (!parent.ok())
    return parent.status();
  auto child = parent->OpenChild(directory.filename().string(), "owned work directory");
  if (!child.ok())
    return child.status();
  if (!child->has_value())
    return absl::OkStatus();
  auto owned = owned_directory_marker_matches((**child).path(), marker_name, marker_contents);
  if (!owned.ok())
    return owned.status();
  if (!*owned)
    return absl::FailedPreconditionError("Refusing to remove a work directory without a valid ownership marker");
  return remove_pinned_directory(*parent, directory.filename().string(), **child, marker_name);
}

namespace {
std::atomic<uint64_t> snapshot_reflink_requests{0};
} // namespace

bool reflink_snapshot_file(int destination, int source) {
  snapshot_reflink_requests.fetch_add(1, std::memory_order_relaxed);
  return ::ioctl(destination, FICLONE, source) == 0;
}

uint64_t snapshot_reflink_requests_for_testing() {
  return snapshot_reflink_requests.load(std::memory_order_relaxed);
}

namespace {

absl::Status snapshot_open_regular_file_for_rollback(
    int source_fd,
    const fs::path& source,
    const fs::path& destination,
    bool force_portable_fallback,
    size_t maximum_bytes,
    std::optional<uint64_t> expected_bytes) {
  const fs::path temporary = destination.parent_path() / ("." + destination.filename().string() + ".hstream-partial");
  std::error_code error;
  fs::remove(temporary, error);
  if (error)
    return absl::InternalError("Unable to remove incomplete rollback artifact: " + error.message());
  struct DestinationCleanup {
    fs::path path;
    ~DestinationCleanup() {
      if (path.empty())
        return;
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } destination_cleanup{temporary};
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      if (descriptor >= 0)
        ::close(descriptor);
    }
  };
  const auto publish = [&]() -> absl::Status {
    std::error_code rename_error;
    fs::rename(temporary, destination, rename_error);
    if (rename_error)
      return absl::InternalError("Unable to atomically publish rollback artifact: " + rename_error.message());
    destination_cleanup.path.clear();
    return absl::OkStatus();
  };

  struct stat metadata{};
  if (::fstat(source_fd, &metadata) != 0) {
    return absl::InternalError(
        "Unable to inspect opened rollback source " + source.string() + ": " + std::strerror(errno));
  }
  if (!S_ISREG(metadata.st_mode) || metadata.st_size < 0 || static_cast<uint64_t>(metadata.st_size) > maximum_bytes ||
      (expected_bytes.has_value() && static_cast<uint64_t>(metadata.st_size) != *expected_bytes)) {
    return absl::FailedPreconditionError("Rollback source is invalid or oversized: " + source.string());
  }

  const int destination_fd =
      ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, metadata.st_mode & 0777);
  if (destination_fd < 0) {
    return absl::InternalError(
        "Unable to create rollback artifact " + temporary.string() + ": " + std::strerror(errno));
  }
  DescriptorCleanup destination_descriptor_cleanup{destination_fd};
  if (const char* delay = std::getenv("HM_TEST_ROLLBACK_PRE_COPY_DELAY_MS")) {
    const uint64_t delay_ms = std::strtoull(delay, nullptr, 10);
    if (delay_ms > 0)
      ::usleep(std::min<uint64_t>(delay_ms, 10'000) * 1000);
  }
  // A small file is copied: see kMaximumCopiedSnapshotBytes.
  const bool try_reflink =
      !force_portable_fallback && static_cast<uint64_t>(metadata.st_size) > kMaximumCopiedSnapshotBytes;
  const bool cloned = try_reflink && reflink_snapshot_file(destination_fd, source_fd);
  const std::string copy_cause =
      try_reflink && !cloned ? " after reflink (" + std::string(std::strerror(errno)) + ") failed" : std::string();
  if (!cloned) {
    if (::lseek(source_fd, 0, SEEK_SET) < 0 || ::ftruncate(destination_fd, 0) != 0 ||
        ::lseek(destination_fd, 0, SEEK_SET) < 0) {
      return absl::InternalError(
          "Unable to reset rollback files for portable copy: " + std::string(std::strerror(errno)));
    }
    std::array<unsigned char, 64 * 1024> buffer{};
    uint64_t remaining = static_cast<uint64_t>(metadata.st_size);
    while (remaining > 0) {
      const size_t requested = static_cast<size_t>(std::min<uint64_t>(buffer.size(), remaining));
      const ssize_t count = ::read(source_fd, buffer.data(), requested);
      if (count < 0 && errno == EINTR)
        continue;
      if (count < 0) {
        return absl::InternalError(
            "Unable to read rollback source" + copy_cause + ": " + std::string(std::strerror(errno)));
      }
      if (count == 0)
        return absl::AbortedError("Rollback source was truncated while creating an independent snapshot");
      size_t written = 0;
      while (written < static_cast<size_t>(count)) {
        const ssize_t result = ::write(destination_fd, buffer.data() + written, static_cast<size_t>(count) - written);
        if (result < 0 && errno == EINTR)
          continue;
        if (result <= 0) {
          return absl::InternalError(
              "Unable to write rollback artifact" + copy_cause + ": " + std::string(std::strerror(errno)));
        }
        written += static_cast<size_t>(result);
      }
      remaining -= static_cast<uint64_t>(count);
    }
  }

  struct stat source_after{};
  struct stat destination_metadata{};
  if (::fstat(source_fd, &source_after) != 0 || ::fstat(destination_fd, &destination_metadata) != 0 ||
      source_after.st_dev != metadata.st_dev || source_after.st_ino != metadata.st_ino ||
      source_after.st_size != metadata.st_size || source_after.st_mtim.tv_sec != metadata.st_mtim.tv_sec ||
      source_after.st_mtim.tv_nsec != metadata.st_mtim.tv_nsec ||
      source_after.st_ctim.tv_sec != metadata.st_ctim.tv_sec ||
      source_after.st_ctim.tv_nsec != metadata.st_ctim.tv_nsec || destination_metadata.st_size != metadata.st_size) {
    return absl::AbortedError("Rollback source changed while creating an independent snapshot");
  }

  timespec times[2] = {};
  times[0].tv_nsec = UTIME_OMIT;
  times[1] = metadata.st_mtim;
  const int mode_result = ::fchmod(destination_fd, metadata.st_mode & 07777);
  const bool mode_restored = mode_result == 0 || errno == EOPNOTSUPP || errno == ENOTSUP || errno == EPERM;
  if (!mode_restored || ::futimens(destination_fd, times) != 0 || ::fsync(destination_fd) != 0) {
    return absl::InternalError("Unable to preserve rollback artifact metadata: " + std::string(std::strerror(errno)));
  }
  destination_descriptor_cleanup.descriptor = -1;
  if (::close(destination_fd) != 0)
    return absl::InternalError("Unable to close rollback artifact: " + std::string(std::strerror(errno)));
  return publish();
}

} // namespace

absl::Status snapshot_regular_file_for_rollback(
    const fs::path& source,
    const fs::path& destination,
    bool force_portable_fallback,
    size_t maximum_bytes) {
  const int source_fd = ::open(source.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (source_fd < 0) {
    if (errno == ELOOP)
      return absl::FailedPreconditionError("Rollback source is a symbolic link: " + source.string());
    return absl::InternalError("Unable to open rollback source " + source.string() + ": " + std::strerror(errno));
  }
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{source_fd};
  return snapshot_open_regular_file_for_rollback(
      source_fd, source, destination, force_portable_fallback, maximum_bytes, std::nullopt);
}

absl::Status snapshot_rink_artifact_for_rollback(
    const PinnedRinkRollbackArtifact& source,
    const fs::path& destination,
    bool force_portable_fallback) {
  const size_t maximum_bytes = maximum_rink_rollback_bytes(source.name_);
  if (source.descriptor_ < 0 || maximum_bytes == 0)
    return absl::FailedPreconditionError("Invalid pinned rink rollback artifact: " + source.name_);
  return snapshot_open_regular_file_for_rollback(
      source.descriptor_, source.name_, destination, force_portable_fallback, maximum_bytes, source.size_);
}

absl::StatusOr<std::vector<PinnedRinkRollbackArtifact>> pin_rink_rollback_artifacts(
    const PinnedDirectory& directory,
    const std::vector<std::string>& names) {
  if (names.size() > kMaximumRinkTransactionArtifacts)
    return absl::ResourceExhaustedError("Rink transaction contains too many rollback artifacts");
  std::vector<PinnedRinkRollbackArtifact> artifacts;
  artifacts.reserve(names.size());
  uint64_t aggregate_bytes = 0;
  for (const std::string& name : names) {
    auto artifact = PinnedRinkRollbackArtifact::Open(directory, name);
    if (!artifact.ok())
      return artifact.status();
    if (artifact->size() > kMaximumRinkTransactionRollbackBytes - aggregate_bytes)
      return absl::ResourceExhaustedError("Rink transaction rollback artifacts exceed the aggregate byte limit");
    aggregate_bytes += artifact->size();
    artifacts.push_back(std::move(*artifact));
  }
  return artifacts;
}

absl::StatusOr<bool> transaction_recovery_scan_required(const fs::path& root, TransactionJournalKind kind) {
  auto opened = open_recovery_root(root);
  if (!opened.ok())
    return opened.status();
  const int descriptor = *opened;
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  const RecoveryMarkerNames names = recovery_marker_names(kind);
  auto protocol = regular_empty_marker_exists(descriptor, names.protocol);
  if (!protocol.ok())
    return protocol.status();
  auto pending = regular_empty_marker_exists(descriptor, names.pending);
  if (!pending.ok())
    return pending.status();
  const char* force = std::getenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN");
  if ((force != nullptr && std::strcmp(force, "1") == 0) || !*protocol || *pending)
    return true;
  struct stat root_metadata{};
  struct stat protocol_metadata{};
  if (::fstat(descriptor, &root_metadata) != 0 ||
      ::fstatat(descriptor, names.protocol, &protocol_metadata, AT_SYMLINK_NOFOLLOW) != 0) {
    return absl::InternalError(
        "Unable to compare transaction recovery protocol metadata: " + std::string(std::strerror(errno)));
  }
  return root_metadata.st_mtim.tv_sec != protocol_metadata.st_mtim.tv_sec ||
      root_metadata.st_mtim.tv_nsec != protocol_metadata.st_mtim.tv_nsec;
}

absl::StatusOr<bool> transaction_snapshot_readable(const fs::path& root, TransactionJournalKind kind) {
  auto opened = open_recovery_root(root);
  if (!opened.ok())
    return opened.status();
  const int descriptor = *opened;
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  const auto names = recovery_marker_names(kind);
  auto protocol = regular_empty_marker_exists(descriptor, names.protocol);
  if (!protocol.ok())
    return protocol.status();
  auto pending = regular_empty_marker_exists(descriptor, names.pending);
  if (!pending.ok())
    return pending.status();
  if (*pending)
    return false;
  struct stat root_metadata{}, protocol_metadata{};
  if (::fstat(descriptor, &root_metadata) != 0)
    return absl::InternalError("Unable to inspect advisory transaction root");
  if (*protocol) {
    if (::fstatat(descriptor, names.protocol, &protocol_metadata, AT_SYMLINK_NOFOLLOW) != 0)
      return absl::InternalError("Unable to inspect advisory transaction marker");
    if (root_metadata.st_mtim.tv_sec == protocol_metadata.st_mtim.tv_sec &&
        root_metadata.st_mtim.tv_nsec == protocol_metadata.st_mtim.tv_nsec)
      return true;
  }
  // Legacy roots have no marker; directory changes also require inspection.
  // The optional reader only checks names and never opens a possible journal.
  const int copy = ::dup(descriptor);
  if (copy < 0)
    return absl::InternalError("Unable to duplicate advisory transaction root");
  DIR* directory = ::fdopendir(copy);
  if (!directory) {
    ::close(copy);
    return absl::InternalError("Unable to list advisory transaction root");
  }
  struct DirectoryCleanup {
    DIR* directory;
    ~DirectoryCleanup() {
      ::closedir(directory);
    }
  } listing{directory};
  const std::string current = kind == TransactionJournalKind::kStitch ? "hstream-stitch-" : "hstream-rink-";
  const std::string legacy = "." + current;
  constexpr size_t maximum_entries = 4096;
  size_t entries = 0;
  for (;;) {
    errno = 0;
    const dirent* entry = ::readdir(directory);
    if (!entry) {
      if (errno != 0)
        return absl::InternalError("Unable to read advisory transaction directory");
      return true;
    }
    if (++entries > maximum_entries)
      return false;
    const std::string name(entry->d_name);
    if (name == names.protocol || name == names.pending)
      continue;
    if (name.rfind(legacy, 0) == 0)
      return false;
    if (name.rfind(current, 0) == 0 && name.size() == current.size() + 6 &&
        std::all_of(name.begin() + current.size(), name.end(), [](unsigned char c) { return std::isalnum(c); }))
      return false;
  }
}

absl::Status mark_transaction_recovery_pending(const fs::path& root, TransactionJournalKind kind) {
  auto opened = open_recovery_root(root);
  if (!opened.ok())
    return opened.status();
  const int descriptor = *opened;
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  const RecoveryMarkerNames names = recovery_marker_names(kind);
  auto status = ensure_empty_marker(descriptor, names.protocol);
  if (!status.ok())
    return status;
  return ensure_empty_marker(descriptor, names.pending);
}

absl::Status complete_transaction_recovery(const fs::path& root, TransactionJournalKind kind) {
  auto opened = open_recovery_root(root);
  if (!opened.ok())
    return opened.status();
  const int descriptor = *opened;
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  const RecoveryMarkerNames names = recovery_marker_names(kind);
  auto status = ensure_empty_marker(descriptor, names.protocol);
  if (!status.ok())
    return status;
  status = clear_empty_marker(descriptor, names.pending);
  if (!status.ok())
    return status;
  return synchronize_protocol_marker(descriptor, names.protocol);
}

absl::Status publish_transaction_state(const fs::path& transaction, const std::string& contents) {
  if (contents != "PREPARED\n" && contents != "BACKING_UP\n" && contents != "BACKED_UP\n" &&
      contents != "LEGACY_MIGRATE\n" && contents != "ROLLING_BACK\n" && contents != "COMMITTED\n" &&
      contents != "RESTORED\n" && contents != "ROLLED_BACK\n" && contents != "AWAITING_CONFIG\n") {
    return absl::InvalidArgumentError("Invalid transaction state contents");
  }

  std::string pattern = (transaction / ".state-XXXXXX").string();
  std::vector<char> writable_pattern(pattern.begin(), pattern.end());
  writable_pattern.push_back('\0');
  const int descriptor = ::mkstemp(writable_pattern.data());
  if (descriptor < 0) {
    return absl::InternalError("Unable to create temporary transaction state: " + std::string(std::strerror(errno)));
  }
  const fs::path temporary(writable_pattern.data());
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      if (path.empty())
        return;
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } cleanup{temporary};

  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t written = ::write(descriptor, contents.data() + offset, contents.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0) {
      const int saved_errno = errno;
      ::close(descriptor);
      return absl::InternalError("Unable to write transaction state: " + std::string(std::strerror(saved_errno)));
    }
    offset += static_cast<size_t>(written);
  }
  if (::fsync(descriptor) != 0) {
    const int saved_errno = errno;
    ::close(descriptor);
    return absl::InternalError("Unable to fsync transaction state: " + std::string(std::strerror(saved_errno)));
  }
  if (::close(descriptor) != 0) {
    return absl::InternalError("Unable to close transaction state: " + std::string(std::strerror(errno)));
  }

  std::error_code error;
  fs::rename(temporary, transaction / "state", error);
  if (error)
    return absl::InternalError("Unable to atomically publish transaction state: " + error.message());
  cleanup.path.clear();
  return fsync_directory(transaction);
}

} // namespace hm::stitching
