#include "hstream/src/libs/publication/RunBrowseLink.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <string>

namespace hm::publication {
namespace {
namespace fs = std::filesystem;
constexpr char kViewerTarget[] = "../.hstream-run-browser/current";

bool same_link(const fs::path& left, const fs::path& right) {
  struct stat a{}, b{};
  return ::lstat(left.c_str(), &a) == 0 && S_ISLNK(a.st_mode) && ::lstat(right.c_str(), &b) == 0 &&
      a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

// Moving away an exact public link lets us check which entry we actually got,
// even if another process replaced it between the identity check and rename.
void remove_viewer(const fs::path& latest, const fs::path& anchor, const fs::path& holding) {
  if (!same_link(latest, anchor) || ::mkdir(holding.c_str(), 0700) != 0)
    return;
  const auto moved = holding / "entry";
  if (::rename(latest.c_str(), moved.c_str()) == 0) {
    if (same_link(moved, anchor)) {
      ::unlink(moved.c_str());
    } else if (
        ::renameat2(AT_FDCWD, moved.c_str(), AT_FDCWD, latest.c_str(), RENAME_NOREPLACE) != 0 &&
        ::linkat(AT_FDCWD, moved.c_str(), AT_FDCWD, latest.c_str(), 0) == 0) {
      // NFS may lack RENAME_NOREPLACE. Hard links also restore files and
      // symlinks exclusively. Keep a contested entry intact in holding.
      ::unlink(moved.c_str());
    }
  }
  ::rmdir(holding.c_str());
}
} // namespace

void UpdateRunBrowseLink(const std::filesystem::path& work, bool removed) {
  const auto runs = work.parent_path();
  const auto id = work.filename();
  const auto latest = runs / "latest";
  const auto state = runs.parent_path() / ".hstream-run-browser";
  if (runs.filename() != "runs" || (!removed && ::mkdir(state.c_str(), 0700) != 0 && errno != EEXIST))
    return;
  struct stat directory{};
  if (::lstat(state.c_str(), &directory) != 0 || !S_ISDIR(directory.st_mode) || directory.st_uid != ::geteuid() ||
      (directory.st_mode & 0077))
    return;
  // Different game roots can share the same output root and game basename.
  // Their publication locks are independent, while this shortcut is shared.
  const int fd = ::open((state / "lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
  if (fd < 0)
    return;
  struct Lock {
    int fd;
    ~Lock() {
      ::close(fd);
    }
  } lock{fd};
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0)
    return;

  const auto anchor = state / "viewer";
  const auto current = state / "current";
  const auto target = fs::path("../runs") / id;
  std::error_code error;
  const auto previous = fs::read_symlink(current, error);
  if (error && error != std::errc::no_such_file_or_directory)
    return;
  const bool has_previous = !error;
  if (has_previous &&
      (previous.parent_path() != "../runs" || !same_link(current, state / (previous.filename().string() + ".link"))))
    return;
  const auto pin = state / (id.string() + ".link");
  if (removed) {
    if (previous == target) {
      remove_viewer(latest, anchor, state / (id.string() + ".retiring"));
      if (fs::read_symlink(anchor, error) == kViewerTarget && !same_link(latest, anchor))
        ::unlink(anchor.c_str());
      ::unlink(current.c_str());
      ::unlink(pin.c_str());
    }
    return;
  }

  // The public name is installed exclusively. Once installed, atomically
  // switch a link inside the private directory, never rename over runs/latest.
  struct stat viewer{};
  if (::lstat(latest.c_str(), &viewer) == 0) {
    if (!same_link(latest, anchor))
      return;
  } else if (errno != ENOENT) {
    return;
  }
  if (::symlink(kViewerTarget, anchor.c_str()) != 0 && errno != EEXIST)
    return;
  if (fs::read_symlink(anchor, error) != kViewerTarget || error)
    return;
  if (previous != target) {
    if (::symlink(target.c_str(), pin.c_str()) != 0)
      return;
    const auto next = state / (id.string() + ".next");
    if (::linkat(AT_FDCWD, pin.c_str(), AT_FDCWD, next.c_str(), 0) != 0) {
      ::unlink(pin.c_str());
      return;
    }
    if (::rename(next.c_str(), current.c_str()) != 0) {
      ::unlink(next.c_str());
      ::unlink(pin.c_str());
      return;
    }
    if (has_previous)
      ::unlink((state / (previous.filename().string() + ".link")).c_str());
  }
  if (::linkat(AT_FDCWD, anchor.c_str(), AT_FDCWD, latest.c_str(), 0) != 0 && !same_link(latest, anchor)) {
    ::unlink(current.c_str());
    ::unlink(pin.c_str());
  }
}
} // namespace hm::publication
