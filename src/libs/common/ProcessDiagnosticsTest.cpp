#include "hstream/src/libs/common/ProcessDiagnostics.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace {
void require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}
std::string read(const fs::path& file) {
  std::ifstream input(file);
  return {std::istreambuf_iterator<char>(input), {}};
}
std::vector<fs::path> sessions(const fs::path& root) {
  std::vector<fs::path> result;
  for (const auto& entry : fs::directory_iterator(root))
    if (entry.is_directory() && entry.path().filename().string().rfind("run-", 0) == 0)
      result.push_back(entry.path());
  return result;
}
size_t unfinished_removals(const fs::path& root) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(root))
    count += entry.path().filename().string().rfind(".pruning-", 0) == 0;
  return count;
}
__attribute__((noinline)) void crash_leaf() {
  // Keep a non-leaf frame on ARM64 too; production vendor frames can differ.
  volatile pid_t pid = getpid();
  (void)pid;
  volatile uintptr_t fault_address = 0x150;
  *reinterpret_cast<volatile int*>(fault_address) = 1;
}
__attribute__((noinline)) void crash_parent() {
  crash_leaf();
}
int probe(const std::string& mode, const char* root, const char* executable) {
  setenv("HSTREAM_DIAGNOSTICS_DIR", root, 1);
  unsetenv("HSTREAM_DIAGNOSTICS_DISABLE");
  if (mode == "disabled")
    setenv("HSTREAM_DIAGNOSTICS_DISABLE", "1", 1);
  const bool ready = hm::diagnostics::Initialize("test", executable);
  if (mode == "unwritable" || mode == "disabled")
    return ready ? 9 : 0;
  require(ready, "initialize failed");
  hm::diagnostics::Breadcrumb("action", "before-probe");
  hm::diagnostics::Log("log", "before-probe");
  if (mode == "segv")
    crash_parent();
  if (mode == "worker") {
    std::thread worker(crash_parent);
    worker.join();
  }
  if (mode == "abort")
    std::abort();
  if (mode == "term")
    raise(SIGTERM);
  if (mode == "int")
    raise(SIGINT);
  if (mode == "fork") {
    const pid_t child = fork();
    require(child >= 0, "fork failed");
    if (child == 0) {
      hm::diagnostics::Breadcrumb("child", "MUST-NOT-APPEAR");
      hm::diagnostics::Log("child", "MUST-NOT-APPEAR");
      require(!hm::diagnostics::Initialize("child", executable), "child reused logger");
      require(hm::diagnostics::Directory().empty(), "child reused directory");
      raise(SIGABRT);
      _exit(10);
    }
    int status = 0;
    waitpid(child, &status, 0);
    require(WIFSIGNALED(status), "child did not crash");
  }
  if (mode == "rotate") {
    for (int round = 0; round < 4; ++round) {
      for (int line = 0; line < 100; ++line) {
        hm::diagnostics::Log("rotate", std::string(6000, 'a'));
        hm::diagnostics::Breadcrumb("rotate", std::string(6000, 'b'));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    }
    hm::diagnostics::Breadcrumb("action", "after-rotation");
  }
  if (mode == "blocked-writer") {
    hm::diagnostics::Finish(0);
    int fds[2];
    require(pipe(fds) == 0, "writer pipe failed");
    fcntl(fds[1], F_SETFL, O_NONBLOCK);
    const std::string fill(4096, 'x');
    while (write(fds[1], fill.data(), fill.size()) > 0) {
    }
    fcntl(fds[1], F_SETFL, 0);
    bool replaced = false;
    for (const auto& file : fs::directory_iterator("/proc/self/fd")) {
      std::error_code error;
      if (fs::read_symlink(file.path(), error) == fs::path(hm::diagnostics::Directory()) / "events.log") {
        require(dup2(fds[1], std::stoi(file.path().filename())) >= 0, "replace writer failed");
        replaced = true;
        break;
      }
    }
    require(replaced, "writer descriptor not found");
    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 100000; ++i)
      hm::diagnostics::Log("probe", "writer is blocked, producer must not wait");
    const auto micros =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count();
    std::cout << "100000 calls with blocked disk writer: " << micros << " us\n" << std::flush;
    hm::diagnostics::Breadcrumb("probe", "last-before-blocked-writer-crash");
    hm::diagnostics::Finish(0);
    require(std::chrono::steady_clock::now() - started < std::chrono::seconds(1), "producer/Finish blocked on disk");
    crash_parent();
  }
  if (mode == "hold") {
    std::ofstream(fs::path(root) / "ready") << getpid();
    for (;;)
      pause();
  }
  hm::diagnostics::Finish(0);
  return 0;
}
pid_t spawn(const char* executable, const std::string& mode, const fs::path& root, int stderr_fd = -1) {
  const pid_t child = fork();
  require(child >= 0, "fork failed");
  if (child == 0) {
    struct rlimit cores{0, 0};
    setrlimit(RLIMIT_CORE, &cores);
    if (stderr_fd >= 0)
      dup2(stderr_fd, STDERR_FILENO);
    else {
      const int quiet = open("/dev/null", O_WRONLY);
      dup2(quiet, STDERR_FILENO);
    }
    execl(executable, executable, "--probe", mode.c_str(), root.c_str(), nullptr);
    _exit(127);
  }
  return child;
}
int wait(pid_t child) {
  for (int i = 0; i < 120; ++i) {
    int status = 0;
    if (waitpid(child, &status, WNOHANG) == child)
      return status;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  kill(child, SIGKILL);
  waitpid(child, nullptr, 0);
  throw std::runtime_error("probe hung");
}
} // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 4 && std::string(argv[1]) == "--probe")
      return probe(argv[2], argv[3], argv[0]);
    // Locking differs between filesystems: NFS emulates flock with POSIX locks.
    // HSTREAM_DIAGNOSTICS_TEST_ROOT runs these cases on a chosen one.
    const char* chosen = std::getenv("HSTREAM_DIAGNOSTICS_TEST_ROOT");
    std::string temporary = std::string(chosen && *chosen ? chosen : "/tmp") + "/hstream-diagnostics-test-XXXXXX";
    require(mkdtemp(temporary.data()), "mkdtemp failed");
    const fs::path root = temporary;
    for (const auto& mode : {"segv", "worker", "abort", "term", "int", "fork", "rotate"}) {
      const auto folder = root / mode;
      const int status = wait(spawn(argv[0], mode, folder));
      const auto runs = sessions(folder);
      require(runs.size() == 1, "wrong session count");
      const auto& run = runs.front();
      const auto crash = read(run / "crash.txt");
      const auto events = read(run / "breadcrumbs.log");
      const std::string name = mode;
      if (name == "segv" || name == "worker" || name == "abort") {
        require(WIFSIGNALED(status) && WTERMSIG(status) == (name == "abort" ? SIGABRT : SIGSEGV), "wrong crash status");
        require(crash.find("fatal signal=") != std::string::npos, "missing persistent marker");
        require(crash.find("PC:") != std::string::npos, "missing native trace");
        if (name == "segv" || name == "worker")
          require(crash.find("crash_parent") != std::string::npos, "missing caller stack frame");
        require(read(run / "maps.txt").find("process_diagnostics_test") != std::string::npos, "missing process maps");
        require(crash.find("before-probe") != std::string::npos, "missing preceding breadcrumb");
      } else {
        require(crash.empty(), "normal signal or child polluted crash report");
        if (name == "term" || name == "int")
          require(
              WIFSIGNALED(status) && WTERMSIG(status) == (name == "term" ? SIGTERM : SIGINT), "normal signal changed");
        else
          require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "probe failed");
      }
      require(events.find("MUST-NOT-APPEAR") == std::string::npos, "fork wrote parent log");
      require(
          read(run / "process.txt").find("build-id=unavailable") == std::string::npos, "missing executable identity");
      struct stat attributes{};
      require(
          stat((run / "crash.txt").c_str(), &attributes) == 0 && (attributes.st_mode & 0777) == 0600,
          "file permissions");
      require(stat(run.c_str(), &attributes) == 0 && (attributes.st_mode & 0777) == 0700, "directory permissions");
      if (name == "rotate") {
        require(fs::exists(run / "events.log.1") && fs::exists(run / "breadcrumbs.log.1"), "rotation missing");
        require(events.find("after-rotation") != std::string::npos, "lost recent breadcrumb");
        for (const auto& file : {"events.log", "events.log.1", "breadcrumbs.log", "breadcrumbs.log.1"})
          require(
              fs::file_size(run / file) <= (std::string(file).find("events") == 0 ? 1024 * 1024 : 64 * 1024),
              "unbounded log");
      }
    }
    // A full stderr pipe must still leave evidence and terminate under watchdog.
    int pipe_fds[2];
    require(pipe(pipe_fds) == 0, "pipe failed");
    fcntl(pipe_fds[1], F_SETFL, O_NONBLOCK);
    std::string fill(4096, 'x');
    while (write(pipe_fds[1], fill.data(), fill.size()) > 0) {
    }
    fcntl(pipe_fds[1], F_SETFL, 0);
    const auto blocked = root / "blocked";
    const int blocked_status = wait(spawn(argv[0], "segv", blocked, pipe_fds[1]));
    require(WIFSIGNALED(blocked_status), "blocked stderr did not terminate");
    require(
        read(sessions(blocked).front() / "crash.txt").find("fatal signal=") != std::string::npos,
        "blocked stderr hid crash");
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    const auto blocked_writer = root / "blocked-writer";
    const int writer_status = wait(spawn(argv[0], "blocked-writer", blocked_writer));
    require(WIFSIGNALED(writer_status) && WTERMSIG(writer_status) == SIGSEGV, "blocked writer probe failed");
    require(
        read(sessions(blocked_writer).front() / "crash.txt").find("last-before-blocked-writer-crash") !=
            std::string::npos,
        "blocked writer lost recent breadcrumb");
    const auto contended = root / "contended";
    fs::create_directory(contended);
    const int held_lock = open((contended / ".retention-lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    require(held_lock >= 0 && flock(held_lock, LOCK_EX) == 0, "test retention lock failed");
    require(wait(spawn(argv[0], "contended", contended)) == 0, "retention lock stalled startup");
    close(held_lock);
    require(wait(spawn(argv[0], "unwritable", "/proc/hstream-cannot-create")) == 0, "filesystem failure broke startup");
    require(wait(spawn(argv[0], "disabled", root / "disabled")) == 0, "disable failed");
    require(!fs::exists(root / "disabled"), "disabled logger wrote files");
    const auto retention = root / "retention";
    const pid_t active = spawn(argv[0], "hold", retention);
    // A failed check below must not leave the held session running: it would
    // keep this test's output open for whoever is reading it.
    struct StopOnExit {
      pid_t child;
      ~StopOnExit() {
        if (child > 0) {
          kill(child, SIGKILL);
          waitpid(child, nullptr, 0);
        }
      }
    } held_session{active};
    for (int i = 0; i < 500 && !fs::exists(retention / "ready"); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    require(fs::exists(retention / "ready") && sessions(retention).size() == 1, "the held session did not start");
    const auto active_run = sessions(retention).front();
    fs::create_directory(retention / "run-000-unowned");
    for (int i = 0; i < 28; ++i)
      require(wait(spawn(argv[0], "normal", retention)) == 0, "retention probe failed");
    // Cleanup happens at startup: current + 24 inactive + held active + unowned.
    require(sessions(retention).size() == 27, "retention limit wrong");
    require(fs::exists(active_run / "process.txt"), "active session pruned");
    // wait() reaps it on every path, its timeout included.
    held_session.child = -1;
    kill(active, SIGTERM);
    wait(active);
    // A backlog, as a home on which pruning did not work would have: sessions
    // accumulate while the retention lock is held elsewhere. Each later start
    // removes a bounded number, oldest first, until 24 remain.
    const auto backlog = root / "backlog";
    fs::create_directory(backlog);
    const int busy = open((backlog / ".retention-lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    require(busy >= 0 && flock(busy, LOCK_EX) == 0, "test retention lock failed");
    for (int i = 0; i < 98; ++i)
      require(wait(spawn(argv[0], "normal", backlog)) == 0, "backlog probe failed");
    auto before = sessions(backlog);
    require(before.size() == 98, "a busy retention lock must skip pruning");
    std::sort(before.begin(), before.end());
    // Retention only reads the marker, so a marker it cannot write is no obstacle.
    require(chmod((before.front() / "owner").c_str(), 0400) == 0, "chmod failed");
    close(busy);
    require(wait(spawn(argv[0], "normal", backlog)) == 0, "backlog probe failed");
    // 98 finished and this one: the oldest 64 of the 74 stale ones go.
    require(sessions(backlog).size() == 35, "one start must prune a bounded part of a backlog");
    for (size_t i = 0; i < before.size(); ++i)
      require(fs::exists(before[i]) == (i >= 64), "a backlog must be pruned oldest first");
    require(wait(spawn(argv[0], "normal", backlog)) == 0, "backlog probe failed");
    // 35 finished and this one: the last 11 stale ones go.
    require(sessions(backlog).size() == 25, "a later start must finish pruning the backlog");
    require(unfinished_removals(backlog) == 0, "a completed removal left a renamed directory");
    // A removal that cannot finish. The session is renamed out of the way,
    // stays recognisable, and a later start finishes it. Root can remove
    // anything, so there is nothing to observe as root.
    if (geteuid() != 0) {
      const auto stuck = root / "stuck";
      fs::create_directory(stuck);
      const int held = open((stuck / ".retention-lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
      require(held >= 0 && flock(held, LOCK_EX) == 0, "test retention lock failed");
      for (int i = 0; i < 26; ++i)
        require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
      auto runs = sessions(stuck);
      std::sort(runs.begin(), runs.end());
      const auto locked = runs.front() / "locked";
      fs::create_directory(locked);
      std::ofstream(locked / "file") << "kept";
      // Whatever fails below, the directory must be removable again afterwards,
      // under the session's name or the one retention gave it.
      struct Unlock {
        fs::path root;
        ~Unlock() {
          std::error_code ignored;
          for (const auto& entry : fs::directory_iterator(root, ignored))
            chmod((entry.path() / "locked").c_str(), 0700);
        }
      } unlock{stuck};
      require(chmod(locked.c_str(), 0500) == 0, "chmod failed");
      close(held);
      require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
      // 26 finished: the two oldest are stale. One is removed, one cannot be.
      require(sessions(stuck).size() == 25, "a session whose removal failed must leave the sessions");
      require(unfinished_removals(stuck) == 1, "a failed removal must stay recognisable");
      for (const auto& entry : fs::directory_iterator(stuck))
        if (entry.path().filename().string().rfind(".pruning-", 0) == 0)
          require(chmod((entry.path() / "locked").c_str(), 0700) == 0, "chmod failed");
      // The prefix is retention's own: whatever directory of this user carries
      // it is removed, and anything else under it is left alone.
      fs::create_directory(stuck / ".pruning-left-by-hand");
      std::ofstream(stuck / ".pruning-a-file") << "kept";
      fs::create_directory_symlink(stuck, stuck / ".pruning-a-link");
      require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
      require(fs::exists(stuck / ".pruning-a-file") && fs::is_symlink(stuck / ".pruning-a-link"),
          "retention removed something that is not a directory");
      fs::remove(stuck / ".pruning-a-file");
      fs::remove(stuck / ".pruning-a-link");
      require(unfinished_removals(stuck) == 0, "a later start must finish a failed removal");
      require(sessions(stuck).size() == 25, "retention limit wrong after a failed removal");
      // More removals that cannot finish than one start retries, and one that
      // can. A start retries the 64 attempted longest ago and puts its own
      // date on what it still cannot remove, so that every one's turn comes.
      // The dates here run against the names, and the removable one has the
      // first name and the last date: only the order by date gives what is
      // checked below. They also lie ahead of the clock, as a clock set back
      // would leave them: an attempt dated by the clock alone would then sort
      // in front of everything not yet reached, for good.
      const auto date = [](const fs::path& directory) {
        struct stat attributes{};
        require(lstat(directory.c_str(), &attributes) == 0, "a removal that cannot finish was lost");
        return std::pair<long long, long>(attributes.st_mtim.tv_sec, attributes.st_mtim.tv_nsec);
      };
      const auto set_date = [](const fs::path& directory, time_t seconds) {
        const timespec times[2] = {{0, UTIME_OMIT}, {seconds, 0}};
        require(utimensat(AT_FDCWD, directory.c_str(), times, AT_SYMLINK_NOFOLLOW) == 0, "cannot date a directory");
      };
      const time_t base = time(nullptr) + 100000;
      std::vector<fs::path> blocked;
      for (int i = 0; i < 65; ++i) {
        blocked.push_back(stuck / (".pruning-blocked-" + std::to_string(200 - i)));
        fs::create_directories(blocked.back() / "locked");
        std::ofstream(blocked.back() / "locked" / "file") << "kept";
        require(chmod((blocked.back() / "locked").c_str(), 0500) == 0, "chmod failed");
        set_date(blocked.back(), base + i);
      }
      const auto removable = stuck / ".pruning-a-removable";
      fs::create_directory(removable);
      set_date(removable, base + 1000);
      const std::pair<long long, long> newest_before(base + 1000, 0);
      require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
      // The first start reaches exactly the 64 oldest. Each is dated later than
      // anything was before, and the other two are as they were.
      std::pair<long long, long> newest_after_first = newest_before;
      for (int i = 0; i < 64; ++i) {
        require(date(blocked[i]) > newest_before, "one start must retry the removals attempted longest ago, and date them");
        newest_after_first = std::max(newest_after_first, date(blocked[i]));
      }
      require(date(blocked[64]) == std::pair<long long, long>(base + 64, 0) && fs::exists(removable) &&
              date(removable) == newest_before,
          "one start must retry a bounded number of unfinished removals");
      require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
      // The second start begins with the two the first did not reach, and
      // dates what it attempts later again, even within the same second.
      require(!fs::exists(removable), "removals that cannot finish kept a later one from being retried");
      require(date(blocked[64]) > newest_after_first, "a later start must date its attempts after the earlier one's");
      require(unfinished_removals(stuck) == 65, "a removal that cannot finish was lost");
      // A session is not renamed over a directory that is in the way. A rename
      // would replace an empty one, and it need not be retention's, so a
      // session goes to a name that carries 64 random bits, which a directory
      // already there is as unlikely to have as to guess. The directory here
      // has the name a session's alone would give, and is dated after every
      // other leftover so that the 64 retries do not reach it: it must survive
      // the start that prunes that session.
      {
        auto finished = sessions(stuck);
        std::sort(finished.begin(), finished.end());
        const auto oldest = finished.front();
        const auto in_the_way = stuck / (".pruning-" + oldest.filename().string());
        fs::create_directory(in_the_way);
        std::pair<long long, long> newest(0, 0);
        for (const auto& directory : blocked)
          newest = std::max(newest, date(directory));
        set_date(in_the_way, static_cast<time_t>(newest.first) + 5000);
        require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
        require(fs::is_directory(in_the_way), "a session was renamed over a directory that was in the way");
        require(!fs::exists(oldest) && unfinished_removals(stuck) == 66, "a session was not pruned past a directory in the way");
        fs::remove(in_the_way);
      }
      // Dates that cannot be passed. Every leftover is given the date the
      // filesystem stores when asked for one near the end of time_t. Where the
      // filesystem's range ends earlier, that is its last date, and a later
      // one is stored as the same. Where it holds the whole range, the pass
      // cannot add its two seconds without overflow and dates by the clock,
      // which is earlier. Either way no attempt ends up dated later, and such
      // attempts must not use up the turns: the removable one, last by name,
      // is reached in the same start. If the request itself is refused, the
      // step is left out.
      const struct timespec beyond[2] = {{0, UTIME_OMIT}, {std::numeric_limits<time_t>::max() - 1, 0}};
      if (utimensat(AT_FDCWD, blocked[0].c_str(), beyond, AT_SYMLINK_NOFOLLOW) == 0) {
        const time_t last = static_cast<time_t>(date(blocked[0]).first);
        const auto last_by_name = stuck / ".pruning-zz-removable";
        fs::create_directory(last_by_name);
        set_date(last_by_name, last);
        for (const auto& directory : blocked)
          set_date(directory, last);
        require(date(last_by_name) == date(blocked[0]) && date(blocked[64]) == date(blocked[0]),
            "the filesystem did not keep one last date");
        require(wait(spawn(argv[0], "normal", stuck)) == 0, "stuck probe failed");
        require(!fs::exists(last_by_name), "attempts that could not be dated later used up the turns of the others");
        require(unfinished_removals(stuck) == 65, "a removal that cannot finish was lost");
      } else {
        std::cout << "a date near the end of time_t could not be set here; the case of dates that cannot be passed was not run\n";
      }
    }
    fs::remove_all(root);
    std::cout << "Process diagnostics tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
