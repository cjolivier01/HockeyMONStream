#include "hstream/src/libs/program/ProgramFileOutput.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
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
struct CloseDirectory {
  int fd;
  ~CloseDirectory() {
    if (fd >= 0)
      close(fd);
  }
};
} // namespace
struct ProgramFileOutput::Impl {
  int directory{-1}, file{-1};
  std::string name;
  std::string temporary_name;
  std::string quarantine_name;
  dev_t temporary_device{};
  ino_t temporary_inode{};
  bool temporary_quarantined{false};
  bool committed{false};
  std::string uncleaned;

  void CloseFile() {
    if (file >= 0)
      close(file);
    file = -1;
  }
  // True when nothing of ours is left. A silly-renamed tombstone inside the
  // quarantine makes the rmdir fail ENOTEMPTY while the unlink that created
  // it returned 0, so this result is the only sign that cleanup did not
  // finish. NFS retires the tombstone asynchronously, so a later attempt
  // usually succeeds; callers report, they do not fail an archive over it.
  bool RemoveQuarantine() {
    if (directory < 0 || quarantine_name.empty())
      return true;
    if (unlinkat(directory, quarantine_name.c_str(), AT_REMOVEDIR) && errno != ENOENT)
      return false;
    quarantine_name.clear();
    return true;
  }
  absl::Status RetireQuarantine() {
    const auto name = quarantine_name;
    return RemoveQuarantine() ? absl::OkStatus()
                              : absl::UnavailableError("Program output cleanup directory remains: " + name);
  }
  absl::Status DiscardTemporary() {
    if (temporary_name.empty())
      return absl::OkStatus();
    // Unreachable while every exit that clears quarantine_name clears
    // temporary_name first, which is the invariant the two passes rely on.
    if (quarantine_name.empty())
      return absl::UnavailableError("Program output cleanup quarantine is unavailable");
    const int quarantine = openat(directory, quarantine_name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (quarantine < 0)
      return Error("Cannot open Program output cleanup quarantine");
    CloseDirectory close_quarantine{quarantine};
    if (!temporary_quarantined) {
      // Rename into the open quarantine descriptor. Naming the destination
      // through the parent resolved the quarantine component on every call,
      // so a missing quarantine also returned ENOENT and the handler below
      // reported a leaked temporary as a clean one. Against the descriptor
      // that only remains possible if the directory is removed between the
      // openat above and here, which nothing but a third party inside a 0700
      // mkdtemp directory can do.
      if (renameat(directory, temporary_name.c_str(), quarantine, "entry")) {
        if (errno != ENOENT)
          return Error("Cannot quarantine Program output temporary");
        // ENOENT does not prove the temporary is gone. NFS RENAME is not
        // idempotent, so a retransmission of a call that already succeeded
        // reports it too, as does the destructor's retry after a rename that
        // failed locally but landed on the server. Believe it only when the
        // quarantine does not already hold our inode, or the whole partial
        // MP4 stays in a directory nothing looks at again.
        struct stat moved{};
        if (fstatat(quarantine, "entry", &moved, AT_SYMLINK_NOFOLLOW) || !S_ISREG(moved.st_mode) ||
            moved.st_dev != temporary_device || moved.st_ino != temporary_inode) {
          temporary_name.clear();
          close_quarantine.fd = -1;
          close(quarantine);
          return RetireQuarantine();
        }
      }
      temporary_quarantined = true;
    }
    struct stat entry{};
    if (fstatat(quarantine, "entry", &entry, AT_SYMLINK_NOFOLLOW)) {
      // Gone means this pass is done, for the same reason the rename above
      // cannot trust its own ENOENT: NFS REMOVE is not idempotent either, so
      // a retry after an unlink that failed locally and landed on the server
      // arrives here with nothing left to inspect.
      if (errno != ENOENT)
        return Error("Cannot inspect quarantined Program output temporary");
      temporary_name.clear();
      close_quarantine.fd = -1;
      close(quarantine);
      return RetireQuarantine();
    }
    if (S_ISREG(entry.st_mode) && entry.st_dev == temporary_device && entry.st_ino == temporary_inode) {
      // Only our own inode is deleted, from the private quarantine. A racing
      // replacement at the original pathname is not part of this operation.
      if (unlinkat(quarantine, "entry", 0))
        return Error("Cannot remove quarantined Program output temporary");
    } else {
      // Restore a captured replacement without overwriting a newer entry at
      // its original pathname. EEXIST leaves the captured file in quarantine.
      if (linkat(quarantine, "entry", directory, temporary_name.c_str(), 0)) {
        if (errno != EEXIST)
          return Error("Cannot restore replaced Program output temporary");
      } else if (unlinkat(quarantine, "entry", 0)) {
        return Error("Cannot retire restored Program output temporary link");
      }
    }
    temporary_name.clear();
    // Close before the rmdir, as the ENOENT arm above also does: a directory
    // held open is not removable on every filesystem.
    close_quarantine.fd = -1;
    close(quarantine);
    return RetireQuarantine();
  }
  ~Impl() {
    CloseFile();
    // Close first so NFS does not retain a silly-renamed temporary on ordinary
    // cancellation and teardown. A fatal process exit cannot run this cleanup.
    DiscardTemporary().IgnoreError();
    RemoveQuarantine();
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
    auto quarantine_pattern = "/proc/self/fd/" + std::to_string(impl->directory) + "/.hstream-program-cleanup-XXXXXX";
    std::vector<char> quarantine(quarantine_pattern.begin(), quarantine_pattern.end());
    quarantine.push_back('\0');
    if (!mkdtemp(quarantine.data()))
      return Error("Cannot create Program output cleanup quarantine");
    impl->quarantine_name = std::filesystem::path(quarantine.data()).filename().string();
    // Keep the final name invisible until Commit. mkostemp uses O_EXCL and mode
    // 0600, and the pinned directory keeps this temporary beside its output.
    auto pattern = "/proc/self/fd/" + std::to_string(impl->directory) + "/.hstream-program-output-XXXXXX";
    std::vector<char> temporary(pattern.begin(), pattern.end());
    temporary.push_back('\0');
    impl->file = mkostemp(temporary.data(), O_CLOEXEC);
    if (impl->file >= 0) {
      const auto name = std::filesystem::path(temporary.data()).filename().string();
      struct stat identity{};
      if (fstat(impl->file, &identity)) {
        // Cleanup matches on this identity, so an unidentified temporary must
        // be retired here. Recording its name first would instead leave the
        // destructor comparing against a zero identity, taking its restore
        // branch, and linking the partial file back under its hidden name.
        const auto failure = Error("Cannot identify Program output temporary");
        impl->CloseFile();
        unlinkat(impl->directory, name.c_str(), 0);
        return failure;
      }
      impl->temporary_device = identity.st_dev;
      impl->temporary_inode = identity.st_ino;
      impl->temporary_name = name;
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
const std::string& ProgramFileOutput::uncleaned_temporary() const {
  return impl_->uncleaned;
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
    // NFS silly-renames an open unlinked file, leaving a tombstone that keeps
    // the quarantine from being removed and survives beside the archive.
    // Close every descriptor owned by this writer, remove the matching
    // temporary inode, then reopen the published file for the publication
    // supervisor. All writers have finished before Commit.
    impl_->CloseFile();
    // Retiring the temporary is janitorial: the archive is already durably at
    // its final name, and what a failure leaves behind is a hidden link to
    // the file just published, or the quarantine directory, both of which the
    // destructor retries. On NFS these are the calls most likely to meet
    // ESTALE, so failing the run here would discard a complete recording for
    // a condition that usually clears itself moments later. Record it for the
    // caller to report instead. Only failing to prove what was published,
    // below, is worth the run.
    if (const auto cleanup = impl_->DiscardTemporary(); !cleanup.ok()) {
      // Name what is left and where, since the point of reporting it is that
      // an operator has to find a dotfile they have no other pointer to. Once
      // the rename has run the file is the quarantine's entry, not the
      // temporary beside the archive, and the two have different names.
      impl_->uncleaned = std::string(cleanup.message());
      if (impl_->temporary_quarantined && !impl_->quarantine_name.empty())
        impl_->uncleaned += "; held as " + impl_->quarantine_name + "/entry beside " + impl_->name;
      else if (!impl_->temporary_name.empty())
        impl_->uncleaned += "; temporary " + impl_->temporary_name + " remains beside " + impl_->name;
    }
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
