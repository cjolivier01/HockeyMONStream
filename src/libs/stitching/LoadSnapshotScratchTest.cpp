#include "hstream/src/libs/stitching/LoadSnapshotScratch.h"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using hm::stitching::LoadSnapshotScratch;

namespace {

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAILED: " << message << '\n';
  return condition;
}

// A refusal is printed in a log line. A reader that keeps lines by status code
// must not find one in it.
bool names_no_status_code(const std::string& text) {
  for (const char* code :
       {"CANCELLED",
        "UNKNOWN",
        "INVALID_ARGUMENT",
        "DEADLINE_EXCEEDED",
        "NOT_FOUND",
        "ALREADY_EXISTS",
        "PERMISSION_DENIED",
        "RESOURCE_EXHAUSTED",
        "FAILED_PRECONDITION",
        "ABORTED",
        "OUT_OF_RANGE",
        "UNIMPLEMENTED",
        "INTERNAL",
        "UNAVAILABLE",
        "DATA_LOSS",
        "UNAUTHENTICATED"}) {
    if (text.find(code) != std::string::npos)
      return false;
  }
  return text.find('\n') == std::string::npos;
}

// Why Create refuses these candidates, or nothing when it accepts one.
std::string refusal_of(uint64_t bytes, const std::vector<fs::path>& candidates) {
  std::string refusal;
  return LoadSnapshotScratch::Create(bytes, candidates, &refusal) ? std::string() : refusal;
}

unsigned long filesystem_type(const fs::path& directory) {
  struct statfs filesystem{};
  return ::statfs(directory.c_str(), &filesystem) == 0 ? static_cast<unsigned long>(filesystem.f_type) : 0UL;
}

fs::path user_root(const fs::path& candidate) {
  return candidate / LoadSnapshotScratch::UserDirectoryName();
}

size_t snapshot_count(const fs::path& candidate) {
  size_t count = 0;
  std::error_code error;
  for (fs::directory_iterator it(user_root(candidate), error), end; !error && it != end; it.increment(error))
    ++count;
  return count;
}

// Starts a process that owns one snapshot holding one file, and reports its
// directory. It dies with this test, as the lock holder below does.
pid_t start_owner(const fs::path& candidate, fs::path* directory) {
  int report[2];
  if (::pipe(report) != 0)
    return -1;
  const pid_t child = ::fork();
  if (child == 0) {
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    ::close(report[0]);
    auto scratch = LoadSnapshotScratch::Create(1, {candidate});
    std::string path = scratch ? scratch->directory().string() : std::string();
    if (scratch)
      std::ofstream(scratch->directory() / "mapping_0000.tif") << "abandoned artifact\n";
    path.push_back('\n');
    if (::write(report[1], path.data(), path.size()) < 0)
      ::_exit(2);
    ::close(report[1]);
    for (;;)
      ::pause();
  }
  ::close(report[1]);
  std::string path;
  char byte = 0;
  while (child > 0 && ::read(report[0], &byte, 1) == 1 && byte != '\n')
    path.push_back(byte);
  ::close(report[0]);
  *directory = path;
  return child;
}

// Starts a process that holds the lock of `candidate`'s per-user directory, as
// a load does while it creates its snapshot directory.
pid_t start_lock_holder(const fs::path& candidate) {
  int report[2];
  if (::pipe(report) != 0)
    return -1;
  const pid_t child = ::fork();
  if (child == 0) {
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    ::close(report[0]);
    const int descriptor = ::open(user_root(candidate).c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    const char locked = descriptor >= 0 && ::flock(descriptor, LOCK_EX) == 0 ? '1' : '0';
    if (::write(report[1], &locked, 1) < 0)
      ::_exit(2);
    ::close(report[1]);
    for (;;)
      ::pause();
  }
  ::close(report[1]);
  char locked = '0';
  const bool reported = child > 0 && ::read(report[0], &locked, 1) == 1;
  ::close(report[0]);
  if (child > 0 && (!reported || locked != '1')) {
    ::kill(child, SIGKILL);
    ::waitpid(child, nullptr, 0);
    return -1;
  }
  return child;
}

} // namespace

int main() {
  bool ok = true;
  // The test needs a directory on local disk. Bazel's is one on an ordinary
  // host; TMPDIR and /var/tmp, the library's own later candidates, come next.
  fs::path root;
  for (const char* base :
       std::initializer_list<const char*>{std::getenv("TEST_TMPDIR"), std::getenv("TMPDIR"), "/var/tmp"}) {
    if (base == nullptr || *base == '\0')
      continue;
    std::string pattern = (fs::path(base) / "load-snapshot-scratch-test-XXXXXX").string();
    if (::mkdtemp(pattern.data()) == nullptr)
      continue;
    std::error_code error;
    fs::create_directory(fs::path(pattern) / "runtime", error);
    if (!error && LoadSnapshotScratch::Create(1, {fs::path(pattern) / "runtime"})) {
      root = pattern;
      break;
    }
    std::cout << "note: " << base << " (filesystem type 0x" << std::hex << filesystem_type(base) << std::dec
              << ") cannot hold snapshot scratch\n";
    fs::remove_all(pattern, error);
  }
  if (root.empty()) {
    // Nothing below can be shown on a host without such a directory: say so
    // instead of reporting a pass.
    std::cerr << "FAILED: none of TEST_TMPDIR, TMPDIR and /var/tmp can hold snapshot scratch, which is local disk "
                 "that keeps nanosecond timestamps\n";
    return 1;
  }
  const fs::path candidate = root / "runtime";

  // The first candidate that qualifies is used; ones that cannot be are passed over.
  {
    std::ofstream(root / "a-file") << "not a directory\n";
    auto scratch = LoadSnapshotScratch::Create(1, {root / "missing", "relative/path", root / "a-file", candidate});
    ok &= expect(scratch != nullptr, "a usable candidate after unusable ones must be chosen");
    if (scratch) {
      const fs::path directory = scratch->directory();
      struct stat snapshot{};
      struct stat parent{};
      ok &= expect(
          directory.parent_path() == user_root(candidate) && directory.filename().string().rfind("snapshot-", 0) == 0,
          "the snapshot must live in this user's directory under the candidate");
      ok &= expect(
          ::stat(directory.c_str(), &snapshot) == 0 && ::stat(directory.parent_path().c_str(), &parent) == 0 &&
              (snapshot.st_mode & 07777) == 0700 && (parent.st_mode & 07777) == 0700 && snapshot.st_uid == ::geteuid(),
          "the snapshot and its parent must be private to this user");
      std::ofstream(directory / "mapping_0000.tif") << "artifact\n";
      std::ofstream(directory / "seam_file.png") << "artifact\n";
      scratch.reset();
      ok &= expect(!fs::exists(directory), "releasing a snapshot must remove it and its files");
      ok &= expect(!fs::exists(root / "missing") && !fs::exists(user_root(root)), "unusable candidates stay untouched");
    }
    // Each candidate that is passed over is named with what is wrong with it,
    // in the order they were tried.
    const std::string why = refusal_of(1, {root / "missing", "relative/path", root / "a-file"});
    ok &= expect(
        why ==
            (root / "missing").string() +
                " is not an absolute path to a directory; relative/path is not an "
                "absolute path to a directory; " +
                (root / "a-file").string() + " is not an absolute path to a directory",
        "every refused candidate must be named with its reason: " + why);
    std::string untouched = "as it was";
    ok &= expect(
        LoadSnapshotScratch::Create(1, {candidate}, &untouched) != nullptr && untouched == "as it was",
        "a reason is written only when no candidate is used");
  }

  // A snapshot may take at most half of what is free.
  {
    struct statvfs space{};
    const bool measured = ::statvfs(candidate.c_str(), &space) == 0;
    const uint64_t available = measured ? static_cast<uint64_t>(space.f_bavail) * space.f_frsize : 0;
    ok &= expect(measured && available > 0, "the test directory must report its free space");
    ok &= expect(
        LoadSnapshotScratch::Create(available, {candidate}) == nullptr &&
            LoadSnapshotScratch::Create(std::numeric_limits<uint64_t>::max(), {candidate}) == nullptr,
        "a snapshot larger than half of the free space must be refused");
    ok &= expect(snapshot_count(candidate) == 0, "a refused snapshot must leave nothing behind");
    ok &=
        expect(LoadSnapshotScratch::Create(available / 4, {candidate}) != nullptr, "a snapshot that fits is accepted");
    ok &= expect(LoadSnapshotScratch::Create(1, {}) == nullptr, "no candidate means no scratch");
    ok &= expect(refusal_of(1, {}) == "no scratch directory was offered", "no candidate must be said so");
    const std::string full = refusal_of(available, {candidate});
    ok &= expect(
        full ==
                user_root(candidate).string() + " has less free space than twice the snapshot's " +
                    std::to_string(available) + " bytes" &&
            names_no_status_code(full),
        "a snapshot that does not fit must be refused for its size: " + full);
    ok &= expect(
        LoadSnapshotScratch::Create(available / 4 + 1, {}) == nullptr &&
            LoadSnapshotScratch::LastRequestedBytesForTesting() == available / 4 + 1,
        "the size of the latest request must be the one a test can read back");
  }

  // A per-user directory that others can enter, or that is a link, is not used.
  {
    const fs::path open_candidate = root / "open";
    fs::create_directories(user_root(open_candidate));
    ::chmod(user_root(open_candidate).c_str(), 0755);
    ok &= expect(
        LoadSnapshotScratch::Create(1, {open_candidate}) == nullptr && snapshot_count(open_candidate) == 0,
        "a per-user directory with group or other access must be refused");
    const fs::path linked_candidate = root / "linked";
    fs::create_directory(linked_candidate);
    fs::create_directory_symlink(user_root(candidate), user_root(linked_candidate));
    ok &= expect(
        LoadSnapshotScratch::Create(1, {linked_candidate}) == nullptr && snapshot_count(candidate) == 0,
        "a per-user directory that is a symbolic link must be refused");
    const std::string why = refusal_of(1, {open_candidate, linked_candidate});
    ok &= expect(
        why ==
                user_root(open_candidate).string() + " is open to other users; " +
                    user_root(linked_candidate).string() + " is a symbolic link" &&
            names_no_status_code(why),
        "a directory open to others and one that is a link must each be named with its reason: " + why);
    auto fallback = LoadSnapshotScratch::Create(1, {open_candidate, linked_candidate, candidate});
    ok &= expect(
        fallback && fallback->directory().parent_path() == user_root(candidate),
        "a refused candidate must give way to the next one");
  }

  // A per-user directory that belongs to somebody else is not used, even when
  // nobody else can enter it. The test cannot make one, so it names another
  // user as the one the directory has to belong to.
  {
    const fs::path foreign = root / "foreign";
    fs::create_directory(foreign);
    ok &= expect(LoadSnapshotScratch::Create(1, {foreign}) != nullptr, "the candidate must work for its owner");
    struct stat made{};
    ok &= expect(
        ::stat(user_root(foreign).c_str(), &made) == 0 && made.st_uid == ::geteuid() && (made.st_mode & 07777) == 0700,
        "the per-user directory must be this user's alone before the owner is changed");
    ::setenv("HM_TEST_STITCH_SCRATCH_OWNER", std::to_string(::geteuid() + 1).c_str(), 1);
    const std::string why = refusal_of(1, {foreign});
    ::unsetenv("HM_TEST_STITCH_SCRATCH_OWNER");
    ok &= expect(
        why == user_root(foreign).string() + " belongs to another user" && snapshot_count(foreign) == 0,
        "a per-user directory that another user owns must be refused, said so, and left empty: " + why);
    ok &= expect(
        LoadSnapshotScratch::Create(1, {foreign}) != nullptr,
        "the same directory must be accepted again by the user who owns it");
  }

  // Memory-backed filesystems are refused and left as they were.
  if (filesystem_type("/dev/shm") == 0x01021994UL) {
    const bool existed = fs::exists(user_root("/dev/shm"));
    ok &= expect(
        refusal_of(1, {"/dev/shm"}) == "/dev/shm is not on a local disk filesystem" &&
            fs::exists(user_root("/dev/shm")) == existed,
        "tmpfs must be refused as snapshot scratch and said to be no local disk");
  } else {
    std::cout << "note: /dev/shm is not tmpfs here; the tmpfs refusal was not exercised\n";
  }

  // Scratch that rounds timestamps is refused: the copies carry their sources'
  // modification times, which the load compares with the stills' in the game.
  {
    ::setenv("HM_TEST_STITCH_SCRATCH_TIMESTAMPS", "seconds", 1);
    const std::string why = refusal_of(1, {candidate});
    ::unsetenv("HM_TEST_STITCH_SCRATCH_TIMESTAMPS");
    ok &= expect(
        why == user_root(candidate).string() + " does not keep timestamps to the nanosecond" &&
            snapshot_count(candidate) == 0,
        "scratch that keeps whole-second timestamps must be refused, said so, and left empty: " + why);
    ok &= expect(
        LoadSnapshotScratch::Create(1, {candidate}) != nullptr,
        "the same scratch must be accepted when it gives back the nanoseconds it was given");
  }

  // A snapshot whose owner is alive survives another load; one whose owner died is removed by the next.
  {
    fs::path owned;
    const pid_t owner = start_owner(candidate, &owned);
    ok &= expect(owner > 0 && !owned.empty() && fs::is_regular_file(owned / "mapping_0000.tif"), "owner must start");
    auto during = LoadSnapshotScratch::Create(1, {candidate});
    ok &= expect(
        during && fs::is_regular_file(owned / "mapping_0000.tif"), "a load must leave a living owner's snapshot alone");
    during.reset();
    if (owner > 0) {
      ::kill(owner, SIGKILL);
      int status = 0;
      ::waitpid(owner, &status, 0);
    }
    ok &= expect(fs::is_directory(owned), "a killed owner leaves its snapshot behind");
    auto after = LoadSnapshotScratch::Create(1, {candidate});
    ok &= expect(after && !fs::exists(owned), "the next load must remove a dead owner's snapshot");
    ok &= expect(snapshot_count(candidate) == 1, "only the new snapshot remains");
  }

  // The per-user directory is this host's. Its name ends in the key that names
  // the host, so a node never looks at what another node keeps on a filesystem
  // both mount: where locks are local to a node, it could not tell a snapshot
  // in use there from an abandoned one.
  {
    const std::string name = LoadSnapshotScratch::UserDirectoryName();
    const std::string prefix = "hstream-stitch-load-" + std::to_string(::geteuid()) + "-";
    const std::string key = name.size() > prefix.size() ? name.substr(prefix.size()) : std::string();
    ok &= expect(
        name.rfind(prefix, 0) == 0 && key.size() == 16 &&
            key.find_first_not_of("0123456789abcdef") == std::string::npos,
        "the per-user directory must be named by the user and by 16 hexadecimal digits for the host");
    const fs::path shared = root / "shared";
    fs::create_directory(shared);
    fs::path owned;
    const pid_t owner = start_owner(shared, &owned);
    ok &= expect(owner > 0 && fs::path(owned).parent_path() == shared / name, "this host's owner must start");
    if (owner > 0) {
      ::kill(owner, SIGKILL);
      ::waitpid(owner, nullptr, 0);
    }
    // The key is the first 16 digits of the SHA-256 of the host's name, the
    // one a launch's library staging is named with.
    ::setenv("HM_TEST_STITCH_SCRATCH_HOST", "example-host", 1);
    const std::string other_name = LoadSnapshotScratch::UserDirectoryName();
    auto other_host = LoadSnapshotScratch::Create(1, {shared});
    const bool other_host_placed = other_host && other_host->directory().parent_path() == shared / other_name;
    other_host.reset();
    ::unsetenv("HM_TEST_STITCH_SCRATCH_HOST");
    ok &= expect(other_name == prefix + "8f1f0466fc41bb15", "the host's key must be the start of its name's SHA-256");
    ok &= expect(
        other_host_placed && other_name != name && fs::is_regular_file(owned / "mapping_0000.tif"),
        "a load on another host must use its own directory and leave this host's snapshot alone, abandoned or not");
    auto this_host = LoadSnapshotScratch::Create(1, {shared});
    ok &= expect(this_host && !fs::exists(owned), "this host's next load must remove the snapshot its dead owner left");
  }

  // What a dead process left under one candidate is removed by the next load,
  // whichever candidate that load uses for its own copy. Nothing is created
  // under a candidate that holds nothing, and a per-user directory whose lock
  // is held is left to its holder without waiting.
  {
    const fs::path first = root / "sweep-first";
    const fs::path later = root / "sweep-later";
    const fs::path unused = root / "sweep-unused";
    for (const fs::path& directory : {first, later, unused})
      fs::create_directory(directory);
    fs::path abandoned;
    const pid_t dead = start_owner(later, &abandoned);
    fs::path alive;
    const pid_t living = start_owner(later, &alive);
    ok &= expect(dead > 0 && living > 0 && fs::is_directory(abandoned) && fs::is_directory(alive), "owners must start");
    if (dead > 0) {
      ::kill(dead, SIGKILL);
      ::waitpid(dead, nullptr, 0);
    }
    auto chosen = LoadSnapshotScratch::Create(1, {first, later, unused});
    ok &= expect(
        chosen && chosen->directory().parent_path() == user_root(first),
        "the first candidate must still be the one that is used");
    ok &= expect(
        !fs::exists(abandoned), "a load must remove a dead owner's snapshot under a candidate it does not use itself");
    ok &= expect(
        fs::is_regular_file(alive / "mapping_0000.tif"), "a living owner's snapshot under another candidate must stay");
    ok &= expect(!fs::exists(user_root(unused)), "nothing is created under a candidate that is only looked at");
    chosen.reset();

    fs::path second_abandoned;
    const pid_t second_dead = start_owner(later, &second_abandoned);
    if (second_dead > 0) {
      ::kill(second_dead, SIGKILL);
      ::waitpid(second_dead, nullptr, 0);
    }
    const pid_t holder = start_lock_holder(later);
    ok &= expect(second_dead > 0 && holder > 0, "a process must hold the lock of the candidate that is only looked at");
    const auto started = std::chrono::steady_clock::now();
    auto during = LoadSnapshotScratch::Create(1, {first, later});
    const auto took = std::chrono::steady_clock::now() - started;
    // The candidate that is used waits a second for a held lock. One that is
    // only looked at must not: a second's wait would show here.
    ok &= expect(
        during && fs::is_directory(second_abandoned) && took < std::chrono::milliseconds(900),
        "a held lock under another candidate must be left alone and not waited for");
    during.reset();
    for (const pid_t process : {holder, living}) {
      if (process > 0) {
        ::kill(process, SIGKILL);
        ::waitpid(process, nullptr, 0);
      }
    }
    auto after = LoadSnapshotScratch::Create(1, {first, later});
    ok &= expect(
        after && !fs::exists(second_abandoned) && !fs::exists(alive),
        "once the lock is free the next load must remove what the dead owners left");
  }

  // A per-user directory whose lock another process keeps is waited for briefly, then passed over.
  {
    const fs::path busy = root / "busy";
    fs::create_directory(busy);
    ok &= expect(LoadSnapshotScratch::Create(1, {busy}) != nullptr, "the candidate must work while nobody holds it");
    const pid_t holder = start_lock_holder(busy);
    ok &= expect(holder > 0, "a process must take the per-user directory's lock");
    const auto started = std::chrono::steady_clock::now();
    auto passed_over = LoadSnapshotScratch::Create(1, {busy, candidate});
    const auto waited = std::chrono::steady_clock::now() - started;
    ok &= expect(
        passed_over && passed_over->directory().parent_path() == user_root(candidate),
        "a candidate whose lock is held must give way to the next one");
    ok &= expect(
        waited >= std::chrono::milliseconds(500) && waited < std::chrono::seconds(20),
        "a held lock must be waited for, and not without a bound");
    ok &= expect(
        refusal_of(1, {busy}) == user_root(busy).string() + " stayed locked by another process",
        "a held lock and no other candidate means no scratch, and the lock is the reason given");
    ok &= expect(snapshot_count(busy) == 0, "a candidate that was passed over must hold no snapshot");
    if (holder > 0) {
      ::kill(holder, SIGKILL);
      ::waitpid(holder, nullptr, 0);
    }
    auto released = LoadSnapshotScratch::Create(1, {busy, candidate});
    ok &= expect(
        released && released->directory().parent_path() == user_root(busy),
        "the candidate must be used again once its lock is free");
  }

  // The documented order: the launch's runtime directory, the environment's
  // scratch, /var/tmp. Managed runs use only supervisor-owned directories.
  {
    ::unsetenv("HSTREAM_JOB_MANAGED_RUNTIME");
    ::unsetenv("HSTREAM_WORKER_SCRATCH_DIR");
    ::setenv("HSTREAM_RUNTIME_CACHE_DIR", "/runtime/cache", 1);
    ::setenv("TMPDIR", "/job/scratch", 1);
    const auto both = LoadSnapshotScratch::Candidates();
    ::setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
    const auto managed = LoadSnapshotScratch::Candidates();
    ::setenv("HSTREAM_WORKER_SCRATCH_DIR", candidate.c_str(), 1);
    const auto worker = LoadSnapshotScratch::Candidates();
    auto scratch = LoadSnapshotScratch::Create(1);
    ok &= expect(
        worker == std::vector<fs::path>{"/runtime/cache", candidate} && scratch &&
            scratch->directory().parent_path() == user_root(candidate),
        "an unusable runtime directory can fall back to the worker's scratch");
    ::setenv("HSTREAM_JOB_MANAGED_RUNTIME", "0", 1);
    const auto unmanaged = LoadSnapshotScratch::Candidates();
    ::unsetenv("HSTREAM_WORKER_SCRATCH_DIR");
    ::unsetenv("HSTREAM_RUNTIME_CACHE_DIR");
    ::setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
    const auto managed_without_runtime = LoadSnapshotScratch::Candidates();
    ::unsetenv("HSTREAM_JOB_MANAGED_RUNTIME");
    ::setenv("TMPDIR", "", 1);
    const auto neither = LoadSnapshotScratch::Candidates();
    ::unsetenv("TMPDIR");
    ok &= expect(
        both == std::vector<fs::path>{"/runtime/cache", "/job/scratch", "/var/tmp"} && unmanaged == both &&
            neither == std::vector<fs::path>{"/var/tmp"},
        "candidates must be the runtime directory, TMPDIR and /var/tmp, in that order");
    ok &= expect(
        managed == std::vector<fs::path>{"/runtime/cache"} && managed_without_runtime.empty(),
        "a managed run must be offered its supervisor's runtime directory and nothing else");
  }

  std::error_code error;
  fs::remove_all(root, error);
  if (error) {
    std::cerr << "cannot remove " << root << ": " << error.message() << '\n';
    ok = false;
  }
  return ok ? 0 : 1;
}
