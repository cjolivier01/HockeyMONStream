#include "hstream/src/libs/stitching/LoadSnapshotScratch.h"

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include <dirent.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace hm::stitching {
namespace {

namespace fs = std::filesystem;

constexpr unsigned long kTmpfsSuperMagic = 0x01021994UL;
constexpr unsigned long kRamfsSuperMagic = 0x858458f6UL;
constexpr char kUserDirectoryPrefix[] = "hstream-stitch-load-";
constexpr char kSnapshotPrefix[] = "snapshot-";
// A per-user directory holds one entry per load in progress, plus what dead
// processes left. Cleanup looks at this many and leaves the rest for later.
constexpr size_t kMaximumInspectedEntries = 1024;
// The per-user directory's lock is held for the moment it takes to create one
// snapshot directory and remove abandoned ones. It is taken under a game's
// artifact lock, so it is waited for one second at most: a holder that is
// stopped must not hold up every load of this user on this host.
constexpr int kRootLockAttempts = 50;
constexpr useconds_t kRootLockRetryMicroseconds = 20'000;

std::atomic<uint64_t> last_requested_bytes{0};

struct Descriptor {
  int value{-1};
  ~Descriptor() {
    if (value >= 0)
      ::close(value);
  }
};

bool on_local_disk(const fs::path& directory) {
  struct statfs filesystem{};
  if (stitch_filesystem_class_has_unreliable_metadata(directory) || ::statfs(directory.c_str(), &filesystem) != 0)
    return false;
  const auto type = static_cast<unsigned long>(filesystem.f_type);
  return type != kTmpfsSuperMagic && type != kRamfsSuperMagic;
}

bool has_room(const fs::path& directory, uint64_t bytes) {
  struct statvfs space{};
  if (::statvfs(directory.c_str(), &space) != 0)
    return false;
  return bytes <= static_cast<uint64_t>(space.f_bavail) * space.f_frsize / 2;
}

// Whether `directory` gives back the nanoseconds of a modification time it is
// given. The copies in a snapshot carry their sources' times, and the load's
// dependency check compares them with the times of the two stills, which it
// reads through links to the game. A filesystem that rounds them (whole
// seconds on ext3 and on ext4 with 128-byte inodes) would make a project look
// older than a still written earlier in the same second, and a sound
// generation would load as not configured.
bool keeps_nanoseconds(int directory) {
  // HM_TEST_STITCH_SCRATCH_TIMESTAMPS=seconds stands in for such a filesystem,
  // which a test cannot make without mounting one.
  const char* test = std::getenv("HM_TEST_STITCH_SCRATCH_TIMESTAMPS");
  const bool rounded = test != nullptr && std::string_view(test) == "seconds";
  struct stat current{};
  if (::fstat(directory, &current) != 0)
    return false;
  constexpr long kProbeNanoseconds = 999'999'999;
  const timespec probe[2] = {{0, UTIME_OMIT}, {current.st_mtim.tv_sec, rounded ? 0 : kProbeNanoseconds}};
  struct stat stored{};
  return ::futimens(directory, probe) == 0 && ::fstat(directory, &stored) == 0 &&
      stored.st_mtim.tv_sec == current.st_mtim.tv_sec && stored.st_mtim.tv_nsec == kProbeNanoseconds;
}

// The first 16 hexadecimal digits of the SHA-256 of the host's name, or
// nothing when it cannot be computed. A launch's native library staging is
// named with the same key (runtime_host_key in DeepStreamApplicationStartup.cpp
// and HStreamWindow.cpp, docs/user-storage.md). HM_TEST_STITCH_SCRATCH_HOST names
// another host for a test, which runs on one.
std::string host_key() {
  std::string name;
  if (const char* test = std::getenv("HM_TEST_STITCH_SCRATCH_HOST"); test != nullptr && *test != '\0') {
    name = test;
  } else {
    char buffer[256] = {};
    name = ::gethostname(buffer, sizeof(buffer) - 1) == 0 ? buffer : "localhost";
  }
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int size = 0;
  if (EVP_Digest(name.data(), name.size(), digest, &size, EVP_sha256(), nullptr) != 1 || size < 8)
    return {};
  constexpr char kDigits[] = "0123456789abcdef";
  std::string key;
  for (size_t index = 0; index < 8; ++index) {
    key.push_back(kDigits[digest[index] >> 4]);
    key.push_back(kDigits[digest[index] & 0x0f]);
  }
  return key;
}

// The user a per-user directory has to belong to. HM_TEST_STITCH_SCRATCH_OWNER
// names another user, whom a test cannot become: with it a directory this
// user made is one that somebody else owns.
uid_t expected_owner() {
  if (const char* test = std::getenv("HM_TEST_STITCH_SCRATCH_OWNER"); test != nullptr && *test != '\0')
    return static_cast<uid_t>(std::strtoul(test, nullptr, 10));
  return ::geteuid();
}

// 0 when the lock was taken, EWOULDBLOCK when another process kept it for the
// whole wait, and otherwise the error that says the directory cannot be locked.
int lock_root(int descriptor) {
  for (int attempt = 0; attempt < kRootLockAttempts; ++attempt) {
    if (::flock(descriptor, LOCK_EX | LOCK_NB) == 0)
      return 0;
    if (errno != EWOULDBLOCK && errno != EINTR)
      return errno;
    ::usleep(kRootLockRetryMicroseconds);
  }
  return EWOULDBLOCK;
}

std::vector<std::string> entry_names(int directory, bool snapshots_only) {
  std::vector<std::string> names;
  // Listed through a descriptor of its own, closed on exec. A copy of
  // `directory` would share the lock that descriptor holds, and a child
  // process started during the listing would keep that lock.
  const int iterator_descriptor = ::openat(directory, ".", O_RDONLY | O_CLOEXEC | O_DIRECTORY);
  DIR* iterator = iterator_descriptor < 0 ? nullptr : ::fdopendir(iterator_descriptor);
  if (iterator == nullptr) {
    if (iterator_descriptor >= 0)
      ::close(iterator_descriptor);
    return names;
  }
  while (names.size() < kMaximumInspectedEntries) {
    const dirent* entry = ::readdir(iterator);
    if (entry == nullptr)
      break;
    const std::string name(entry->d_name);
    if (name == "." || name == ".." || (snapshots_only && name.rfind(kSnapshotPrefix, 0) != 0))
      continue;
    names.push_back(name);
  }
  ::closedir(iterator);
  return names;
}

// A snapshot directory is flat: the artifacts of one load and nothing else.
void remove_snapshot_files(int directory) {
  for (const std::string& name : entry_names(directory, /*snapshots_only=*/false))
    ::unlinkat(directory, name.c_str(), 0);
}

void remove_abandoned_snapshots(int root) {
  for (const std::string& name : entry_names(root, /*snapshots_only=*/true)) {
    Descriptor snapshot{::openat(root, name.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW)};
    if (snapshot.value < 0 || ::flock(snapshot.value, LOCK_EX | LOCK_NB) != 0)
      continue;
    remove_snapshot_files(snapshot.value);
    ::unlinkat(root, name.c_str(), AT_REMOVEDIR);
  }
}

// Removes the snapshots that dead processes left in `candidate`'s per-user
// directory, when there is one and it is this user's alone. A load that puts
// its copy under another candidate would otherwise never come back for them.
// Nothing is created, and nothing is waited for: a directory whose lock is
// held is being looked after by its holder.
void sweep_candidate(const fs::path& candidate, const std::string& user_directory) {
  std::error_code error;
  if (!candidate.is_absolute() || !fs::is_directory(candidate, error) || error || !on_local_disk(candidate))
    return;
  Descriptor root{::open((candidate / user_directory).c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW)};
  struct stat owner{};
  if (root.value < 0 || ::fstat(root.value, &owner) != 0 || owner.st_uid != expected_owner() ||
      (owner.st_mode & 0077) != 0 || ::flock(root.value, LOCK_EX | LOCK_NB) != 0) {
    return;
  }
  remove_abandoned_snapshots(root.value);
}

} // namespace

std::vector<fs::path> LoadSnapshotScratch::Candidates() {
  std::vector<fs::path> candidates;
  const auto add_environment_candidate = [&candidates](const char* variable) {
    if (const char* value = std::getenv(variable); value != nullptr && *value != '\0')
      candidates.emplace_back(value);
  };
  add_environment_candidate("HSTREAM_RUNTIME_CACHE_DIR");
  // A managed run's supervisor owns the run's scratch and removes that one
  // directory with the run. Nothing of such a run goes anywhere else on the
  // host, where a run that is killed would leave it.
  if (const char* managed = std::getenv("HSTREAM_JOB_MANAGED_RUNTIME");
      managed != nullptr && std::string_view(managed) == "1") {
    return candidates;
  }
  add_environment_candidate("TMPDIR");
  candidates.emplace_back("/var/tmp");
  return candidates;
}

std::string LoadSnapshotScratch::UserDirectoryName() {
  const std::string host = host_key();
  return host.empty() ? std::string() : kUserDirectoryPrefix + std::to_string(::geteuid()) + "-" + host;
}

std::unique_ptr<LoadSnapshotScratch> LoadSnapshotScratch::Create(
    uint64_t bytes,
    const std::vector<fs::path>& candidates,
    std::string* refusal) {
  last_requested_bytes.store(bytes, std::memory_order_relaxed);
  // One clause for each candidate that is passed over, in the order they were
  // tried. The caller prints it, so the words are plain: no status code and
  // no errno name, which a reader that keeps lines by such tokens would take
  // for the cause of a failure.
  std::string reasons;
  const auto refuse = [&reasons](const fs::path& where, const std::string& why) {
    reasons += (reasons.empty() ? "" : "; ") + where.string() + " " + why;
  };
  const auto system_error = [](int error) { return " (" + std::string(std::strerror(error)) + ")"; };
  const auto none = [&]() -> std::unique_ptr<LoadSnapshotScratch> {
    if (refusal != nullptr)
      *refusal = reasons.empty() ? "no scratch directory was offered" : reasons;
    return nullptr;
  };
  // Without a name for this host there is no directory that is this host's
  // alone, and so no scratch.
  const std::string user_directory = UserDirectoryName();
  if (user_directory.empty()) {
    reasons = "this host's name could not be hashed";
    return none();
  }
  // What dead processes left goes first, under every candidate: this load's
  // own copy may never be put where theirs was.
  for (const fs::path& candidate : candidates)
    sweep_candidate(candidate, user_directory);
  for (const fs::path& candidate : candidates) {
    std::error_code error;
    if (!candidate.is_absolute() || !fs::is_directory(candidate, error) || error) {
      refuse(candidate, "is not an absolute path to a directory");
      continue;
    }
    if (!on_local_disk(candidate)) {
      refuse(candidate, "is not on a local disk filesystem");
      continue;
    }
    const fs::path root = candidate / user_directory;
    if (::mkdir(root.c_str(), 0700) != 0 && errno != EEXIST) {
      refuse(root, "cannot be created" + system_error(errno));
      continue;
    }
    // A shared candidate such as /var/tmp is writable by everyone: accept only
    // a real directory that this user owns and nobody else can enter.
    Descriptor root_descriptor{::open(root.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW)};
    struct stat owner{};
    if (root_descriptor.value < 0 || ::fstat(root_descriptor.value, &owner) != 0) {
      const int open_error = errno;
      struct stat link{};
      const bool is_link = ::lstat(root.c_str(), &link) == 0 && S_ISLNK(link.st_mode);
      refuse(root, is_link ? "is a symbolic link" : "cannot be opened as a directory" + system_error(open_error));
      continue;
    }
    if (owner.st_uid != expected_owner()) {
      refuse(root, "belongs to another user");
      continue;
    }
    if ((owner.st_mode & 0077) != 0) {
      refuse(root, "is open to other users");
      continue;
    }
    if (const int lock_error = lock_root(root_descriptor.value); lock_error != 0) {
      refuse(
          root,
          lock_error == EWOULDBLOCK ? "stayed locked by another process"
                                    : "cannot be locked" + system_error(lock_error));
      continue;
    }
    // Room is judged after the cleanup, which may be what makes it.
    remove_abandoned_snapshots(root_descriptor.value);
    if (!on_local_disk(root)) {
      refuse(root, "is not on a local disk filesystem");
      continue;
    }
    if (!has_room(root, bytes)) {
      refuse(root, "has less free space than twice the snapshot's " + std::to_string(bytes) + " bytes");
      continue;
    }
    std::string pattern = (root / (std::string(kSnapshotPrefix) + "XXXXXX")).string();
    if (::mkdtemp(pattern.data()) == nullptr) {
      refuse(root, "cannot hold a new directory" + system_error(errno));
      continue;
    }
    const int descriptor = ::open(pattern.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
    const bool locked = descriptor >= 0 && ::flock(descriptor, LOCK_EX | LOCK_NB) == 0;
    if (!locked || !keeps_nanoseconds(descriptor)) {
      refuse(root, locked ? "does not keep timestamps to the nanosecond" : "gave a directory that cannot be locked");
      if (descriptor >= 0)
        ::close(descriptor);
      ::rmdir(pattern.c_str());
      continue;
    }
    return std::unique_ptr<LoadSnapshotScratch>(new LoadSnapshotScratch(std::move(pattern), descriptor));
  }
  return none();
}

uint64_t LoadSnapshotScratch::LastRequestedBytesForTesting() {
  return last_requested_bytes.load(std::memory_order_relaxed);
}

LoadSnapshotScratch::~LoadSnapshotScratch() {
  remove_snapshot_files(descriptor_);
  ::rmdir(directory_.c_str());
  ::close(descriptor_);
}

} // namespace hm::stitching
