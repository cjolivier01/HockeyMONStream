#include "hstream/src/libs/program/ProgramFileOutput.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"

namespace hm::program {
namespace {
absl::Status Error(const char* operation) {
  const auto code = errno;
  const auto detail = std::string(operation) + ": " + std::strerror(code);
  return code == EEXIST ? absl::AlreadyExistsError(detail) : absl::UnavailableError(detail);
}
bool UnnamedTemporaryFilesUnsupported(int code) {
  return code == EOPNOTSUPP || code == EINVAL || code == EISDIR || code == ENOENT || code == ENOSYS;
}
} // namespace
struct ProgramFileOutput::Impl {
  int directory{-1}, file{-1};
  std::string name;
  std::string temporary_name;
  dev_t temporary_device{};
  ino_t temporary_inode{};
  bool committed{false};

  void CloseFile() {
    if (file >= 0)
      close(file);
    file = -1;
  }
  absl::Status DiscardTemporary() {
    if (temporary_name.empty())
      return absl::OkStatus();
    struct stat entry{};
    if (fstatat(directory, temporary_name.c_str(), &entry, AT_SYMLINK_NOFOLLOW)) {
      if (errno == ENOENT) {
        temporary_name.clear();
        return absl::OkStatus();
      }
      return Error("Cannot inspect Program output temporary");
    }
    // A replaced pathname is somebody else's file. The open descriptor still
    // identifies our output, but it does not authorize removing this entry.
    if (S_ISREG(entry.st_mode) && entry.st_dev == temporary_device && entry.st_ino == temporary_inode &&
        unlinkat(directory, temporary_name.c_str(), 0)) {
      return Error("Cannot remove Program output temporary");
    }
    temporary_name.clear();
    return absl::OkStatus();
  }
  ~Impl() {
    CloseFile();
    // Close first so NFS does not retain a silly-renamed temporary on ordinary
    // cancellation and teardown. A fatal process exit cannot run this cleanup.
    DiscardTemporary().IgnoreError();
    if (directory >= 0)
      close(directory);
  }
};
ProgramFileOutput::ProgramFileOutput(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ProgramFileOutput::~ProgramFileOutput() = default;
absl::StatusOr<std::unique_ptr<ProgramFileOutput>> ProgramFileOutput::Create(const std::filesystem::path& destination) {
  return Create(destination, false);
}
absl::StatusOr<std::unique_ptr<ProgramFileOutput>> ProgramFileOutput::Create(
    const std::filesystem::path& destination,
    bool force_named_temporary) {
  if (destination.empty() || destination.filename().empty() || destination.filename() == "." ||
      destination.filename() == "..")
    return absl::InvalidArgumentError("Program output requires a filename");
  auto impl = std::make_unique<Impl>();
  const auto parent = destination.has_parent_path() ? destination.parent_path() : std::filesystem::path(".");
  impl->directory = open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (impl->directory < 0)
    return Error("Cannot open Program output directory");
  impl->name = destination.filename().string();
  struct stat entry{};
  if (!fstatat(impl->directory, impl->name.c_str(), &entry, AT_SYMLINK_NOFOLLOW))
    return absl::AlreadyExistsError("Program output already exists");
  if (errno != ENOENT)
    return Error("Cannot inspect Program output destination");
  if (!force_named_temporary)
    impl->file = openat(impl->directory, ".", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
  if (impl->file < 0 && (force_named_temporary || UnnamedTemporaryFilesUnsupported(errno))) {
    // Keep the final name invisible until Commit. mkostemp uses O_EXCL and mode
    // 0600, and the pinned directory keeps this temporary beside its output.
    auto pattern = "/proc/self/fd/" + std::to_string(impl->directory) + "/.hstream-program-output-XXXXXX";
    std::vector<char> temporary(pattern.begin(), pattern.end());
    temporary.push_back('\0');
    impl->file = mkostemp(temporary.data(), O_CLOEXEC);
    if (impl->file >= 0) {
      impl->temporary_name = std::filesystem::path(temporary.data()).filename().string();
      struct stat identity{};
      if (fstat(impl->file, &identity)) {
        const auto saved_errno = errno;
        impl->CloseFile();
        unlinkat(impl->directory, impl->temporary_name.c_str(), 0);
        impl->temporary_name.clear();
        errno = saved_errno;
        return Error("Cannot identify Program output temporary");
      }
      impl->temporary_device = identity.st_dev;
      impl->temporary_inode = identity.st_ino;
    }
  }
  if (impl->file < 0)
    return Error("Cannot create Program output temporary file");
  return std::unique_ptr<ProgramFileOutput>(new ProgramFileOutput(std::move(impl)));
}
int ProgramFileOutput::fd() const {
  return impl_->file;
}
bool ProgramFileOutput::uses_named_temporary() const {
  return !impl_->temporary_name.empty();
}
absl::Status ProgramFileOutput::Commit(const std::function<bool()>& cancelled, const std::filesystem::path& game) {
  if (impl_->committed)
    return absl::FailedPreconditionError("Program output is already published");
  if (cancelled && cancelled())
    return absl::CancelledError("Program cancelled before publication");
  if (fsync(impl_->file))
    return Error("Cannot flush completed Program output");
  if (cancelled && cancelled())
    return absl::CancelledError("Program cancelled while flushing output");
  // Link the open inode, whether it is unnamed or still has its hidden name.
  // Replacing a named temporary's pathname cannot redirect this publication.
  const auto descriptor = "/proc/self/fd/" + std::to_string(impl_->file);
  if (linkat(AT_FDCWD, descriptor.c_str(), impl_->directory, impl_->name.c_str(), AT_SYMLINK_FOLLOW))
    return Error("Cannot publish completed Program output");
  impl_->committed = true;
  if (!impl_->temporary_name.empty()) {
    // NFS silly-renames an open unlinked file, which would leak a tombstone into
    // the game inventory below. Close every descriptor owned by this writer,
    // remove the matching temporary inode, then reopen the published file for
    // the publication supervisor. All writers have finished before Commit.
    impl_->CloseFile();
    const auto cleanup = impl_->DiscardTemporary();
    if (!cleanup.ok())
      return absl::UnavailableError(
          "Program output is published but temporary cleanup failed: " + std::string(cleanup.message()));
    impl_->file = openat(impl_->directory, impl_->name.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (impl_->file < 0)
      return Error("Program output is published but cannot be reopened");
    struct stat identity{};
    if (fstat(impl_->file, &identity))
      return Error("Cannot identify published Program output");
    if (!S_ISREG(identity.st_mode) || identity.st_dev != impl_->temporary_device ||
        identity.st_ino != impl_->temporary_inode) {
      return absl::UnavailableError("Published Program output changed while it was reopened");
    }
  }
  if (fsync(impl_->directory))
    return Error("Program output is published but directory flush failed");
  if (!game.empty()) {
    namespace fs = std::filesystem;
    std::error_code error;
    const auto root = fs::canonical(game, error);
    if (error)
      return absl::UnavailableError(
          "Program output is published but game inventory root is unavailable: " + error.message());
    // The destination directory remains pinned even if its original alias or
    // pathname changes while the encoder runs. Inventory the committed file's
    // actual directory, without claiming an external export as game state.
    const auto directory = fs::canonical("/proc/self/fd/" + std::to_string(impl_->directory), error);
    if (error)
      return absl::UnavailableError(
          "Program output is published but inventory path is unavailable: " + error.message());
    const auto relative = (directory / impl_->name).lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..") {
      if (*relative.begin() == "_hockeymon")
        return game_storage::RefreshManifest(root, "amd-program");
      return game_storage::RegisterPublished(root, relative, "amd-program");
    }
  }
  return absl::OkStatus();
}
} // namespace hm::program
