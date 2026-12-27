#include "hstream/src/libs/common/ProcessGuard.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <optional>
#include <sstream>

namespace hm::process_guard {
namespace {
pid_t scope_pid = 0;
volatile sig_atomic_t interrupted = 0;
void stop(int number) {
  interrupted = number;
}
absl::Status error(const char* message) {
  return absl::InternalError(std::string(message) + ": " + std::strerror(errno));
}
struct Descriptor {
  int value;
  ~Descriptor() {
    if (value >= 0)
      ::close(value);
  }
};
absl::Status write_byte(int descriptor, off_t offset, char value) {
  ssize_t count;
  do {
    count = ::pwrite(descriptor, &value, 1, offset);
  } while (count < 0 && errno == EINTR);
  if (count != 1 || ::fsync(descriptor) != 0)
    return error("Cannot persist process guard state");
  return absl::OkStatus();
}
absl::StatusOr<std::pair<pid_t, uint64_t>> process(pid_t pid) {
  std::ifstream input("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  if (!std::getline(input, line))
    return absl::NotFoundError("Process identity disappeared");
  const auto end = line.rfind(')');
  if (end == std::string::npos)
    return absl::UnavailableError("Invalid process identity");
  std::istringstream fields(line.substr(end + 2));
  std::string value;
  pid_t parent = 0;
  uint64_t start = 0;
  for (int index = 3; index <= 22; ++index) {
    if (!(fields >> value))
      return absl::UnavailableError("Incomplete process identity");
    if (index == 4)
      parent = std::stol(value);
    if (index == 22)
      start = std::stoull(value);
  }
  return std::pair<pid_t, uint64_t>{parent, start};
}
} // namespace

bool Enabled() {
  int enabled = 0;
  return scope_pid == ::getpid() && ::prctl(PR_GET_CHILD_SUBREAPER, &enabled) == 0 && enabled;
}

absl::Status Enable() {
  if (Enabled())
    return absl::OkStatus();
  siginfo_t status{};
  if (::waitid(P_ALL, 0, &status, WEXITED | WNOHANG | WNOWAIT) == 0 || errno != ECHILD)
    return absl::FailedPreconditionError("Child proof must be established before any command is launched");
  if (::prctl(PR_SET_CHILD_SUBREAPER, 1) != 0)
    return error("Cannot establish process descendant ownership");
  struct sigaction child_status {};
  child_status.sa_handler = SIG_DFL;
  ::sigemptyset(&child_status.sa_mask);
  if (::sigaction(SIGCHLD, &child_status, nullptr) != 0)
    return error("Cannot retain process descendant exit statuses");
  scope_pid = ::getpid();
  return absl::OkStatus();
}

absl::StatusOr<bool> Reap(Deadline deadline) {
  if (!Enabled())
    return absl::FailedPreconditionError("No isolated process descendant scope is active");
  for (;;) {
    const pid_t child = ::waitpid(-1, nullptr, WNOHANG);
    if (child > 0) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      continue;
    }
    if (child == 0)
      return false;
    if (errno == EINTR) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      continue;
    }
    if (errno == ECHILD)
      return true;
    return error("Cannot prove process descendants stopped");
  }
}

absl::Status Signal(int number, Deadline deadline) {
  if (!Enabled())
    return absl::FailedPreconditionError("No isolated process descendant scope is active");
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
  try {
    if (std::chrono::steady_clock::now() >= deadline)
      return absl::OkStatus();
    // Only direct children need signaling. Escaped grandchildren become direct
    // children when their parent exits, and the next pass discovers them. The
    // kernel ECHILD check, never this enumeration, proves final shutdown.
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
      if (std::chrono::steady_clock::now() >= deadline)
        break;
      const auto name = entry.path().filename().string();
      if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
        continue;
      const pid_t pid = std::stol(name);
      const auto before = process(pid);
      if (!before.ok() || before->first != ::getpid())
        continue;
      if (std::chrono::steady_clock::now() >= deadline)
        break;
      Descriptor pinned{static_cast<int>(::syscall(SYS_pidfd_open, pid, 0))};
      if (pinned.value < 0) {
        if (errno == ESRCH)
          continue;
        return error("Cannot pin process descendant");
      }
      if (std::chrono::steady_clock::now() >= deadline)
        break;
      const auto current = process(pid);
      if (!current.ok() || *current != *before)
        continue;
      if (std::chrono::steady_clock::now() >= deadline)
        break;
      if (::syscall(SYS_pidfd_send_signal, pinned.value, number, nullptr, 0) != 0 && errno != ESRCH)
        return error("Cannot signal process descendant");
    }
    return absl::OkStatus();
  } catch (const std::exception& exception) {
    return absl::UnavailableError("Cannot inspect process descendants: " + std::string(exception.what()));
  }
#else
  return absl::UnimplementedError("Process descendant signaling requires pidfd support");
#endif
}

absl::Status Retire(int64_t grace_ms, int64_t poll_ms) {
  if (grace_ms <= 0 || poll_ms <= 0 || poll_ms > grace_ms || grace_ms > 24 * 60 * 60 * 1000LL)
    return absl::InvalidArgumentError("Invalid explicit process cleanup timing");
  using Clock = std::chrono::steady_clock;
  const auto term_deadline = Clock::now() + std::chrono::milliseconds(grace_ms);
  const auto kill_deadline = term_deadline + std::chrono::milliseconds(grace_ms);
  for (;;) {
    const auto phase_deadline = Clock::now() < term_deadline ? term_deadline : kill_deadline;
    const auto stopped = Reap(phase_deadline);
    if (!stopped.ok())
      return stopped.status();
    if (*stopped)
      return absl::OkStatus();
    if (Clock::now() >= kill_deadline)
      return absl::DeadlineExceededError("Cannot prove isolated descendants stopped; game stays reserved");
    const auto signalled = Signal(Clock::now() >= term_deadline ? SIGKILL : SIGTERM, phase_deadline);
    if (!signalled.ok())
      return signalled;
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(phase_deadline - Clock::now()).count();
    if (remaining > 0)
      ::poll(nullptr, 0, static_cast<int>(std::min(poll_ms, remaining)));
  }
}

std::string ReceiptHeader(const std::string& token, const std::string& nonce) {
  return "hstream-process-guard-v2\n" + token + "\n" + nonce + "\n";
}

absl::StatusOr<char> ReadReceipt(int descriptor, const std::filesystem::path& path, const std::string& header) {
  struct stat pinned {
  }, named{};
  if (::fstat(descriptor, &pinned) != 0 || ::lstat(path.c_str(), &named) != 0 || !S_ISREG(pinned.st_mode) ||
      !S_ISREG(named.st_mode) || pinned.st_uid != ::geteuid() || (pinned.st_mode & 0777) != 0600 ||
      pinned.st_dev != named.st_dev || pinned.st_ino != named.st_ino ||
      pinned.st_size != static_cast<off_t>(header.size() + 2))
    return absl::FailedPreconditionError("Process guard receipt identity changed; cleanup needs recovery");
  std::string contents(header.size() + 2, '\0');
  ssize_t count;
  do {
    count = ::pread(descriptor, contents.data(), contents.size(), 0);
  } while (count < 0 && errno == EINTR);
  if (count != static_cast<ssize_t>(contents.size()) || contents.compare(0, header.size(), header) != 0 ||
      std::string("0TIKSU").find(contents[header.size()]) == std::string::npos ||
      std::string("PRSCF").find(contents.back()) == std::string::npos)
    return absl::FailedPreconditionError("Invalid process guard receipt; cleanup needs recovery");
  return contents.back();
}

absl::Status RequestSignal(int descriptor, const std::filesystem::path& path, const std::string& header, int number) {
  const auto state = ReadReceipt(descriptor, path, header);
  if (!state.ok())
    return state.status();
  if (*state == 'C')
    return absl::OkStatus();
  if (*state == 'F')
    return absl::FailedPreconditionError("Process guard could not prove cleanup");
  const char request = number == SIGKILL ? 'K'
      : number == SIGINT                 ? 'I'
      : number == SIGTERM                ? 'T'
      : number == SIGSTOP                ? 'S'
      : number == SIGCONT                ? 'U'
                                         : '\0';
  if (!request)
    return absl::InvalidArgumentError("Unsupported process guard signal");
  char previous = 0;
  if (::pread(descriptor, &previous, 1, header.size()) != 1)
    return error("Cannot inspect process guard request");
  if ((request == 'S' || request == 'U') && (previous == 'T' || previous == 'I' || previous == 'K'))
    return absl::FailedPreconditionError("Cancelled command cannot be paused or resumed");
  if (previous == 'K')
    return absl::OkStatus();
  return write_byte(descriptor, header.size(), request);
}

void Wake(pid_t guard) {
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
  if (guard <= 0)
    return;
  // The descriptor stays one process whatever becomes of its number. Asked
  // through it, the kernel says whether that process is a child of this one
  // that has not been reaped (no error) and is still running (no status yet).
  // WNOWAIT leaves an exit status to its owner; __WALL counts a child whatever
  // signal it reports its exit with, which the library a launcher starts its
  // guard with chooses.
  Descriptor pinned{static_cast<int>(::syscall(SYS_pidfd_open, guard, 0))};
  if (pinned.value < 0)
    return;
  const auto by_descriptor = static_cast<idtype_t>(3); // P_PIDFD
  siginfo_t status{};
  if (::waitid(by_descriptor, pinned.value, &status, WEXITED | WNOHANG | WNOWAIT | __WALL) != 0 || status.si_pid != 0)
    return;
  (void)::syscall(SYS_pidfd_send_signal, pinned.value, SIGCHLD, nullptr, 0);
#else
  (void)guard;
#endif
}

absl::StatusOr<int> Run(
    const std::filesystem::path& receipt,
    const std::string& token,
    const std::string& nonce,
    int64_t parent_pid,
    int64_t grace_ms,
    int64_t poll_ms,
    const std::vector<std::string>& command,
    int executable_descriptor) {
  if (command.empty() || command.front().empty() || grace_ms <= 0 || poll_ms <= 0 || poll_ms > grace_ms ||
      grace_ms > 24 * 60 * 60 * 1000LL)
    return absl::InvalidArgumentError("Invalid process guard command or explicit cleanup timing");
  const auto enabled = Enable();
  if (!enabled.ok())
    return enabled;
  Descriptor record{::open(receipt.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC)};
  if (record.value < 0)
    return error("Cannot open process guard receipt");
  if (::flock(record.value, LOCK_EX | LOCK_NB) != 0)
    return absl::FailedPreconditionError("Process guard permit already has a supervisor");
  const auto header = ReceiptHeader(token, nonce);
  const auto initial = ReadReceipt(record.value, receipt, header);
  if (!initial.ok())
    return initial.status();
  if (*initial != 'P')
    return absl::FailedPreconditionError("Process guard permit was already consumed");
  const auto started = write_byte(record.value, header.size() + 1, 'R');
  if (!started.ok())
    return started;
  char initial_request = 0;
  if (::pread(record.value, &initial_request, 1, header.size()) != 1)
    return error("Cannot inspect process guard startup cancellation");
  if (initial_request == 'T' || initial_request == 'I' || initial_request == 'K') {
    const auto completed = write_byte(record.value, header.size() + 1, 'C');
    if (!completed.ok())
      return completed;
    return 128 + (initial_request == 'K' ? SIGKILL : initial_request == 'I' ? SIGINT : SIGTERM);
  }
  // The proof descriptor is CLOEXEC and is explicitly closed in the worker.
  // Only this subreaper can acknowledge the kernel's final ECHILD result.
  struct sigaction action {};
  action.sa_handler = stop;
  ::sigemptyset(&action.sa_mask);
  for (const int number : {SIGINT, SIGTERM, SIGHUP}) {
    if (::sigaction(number, &action, nullptr) != 0)
      return error("Cannot install process guard cancellation");
  }
  const pid_t parent = ::getppid();
  if (parent_pid <= 1 || parent_pid != parent)
    return absl::FailedPreconditionError("Process guard has lost its exact launching parent");
  if (const char* expected = ::getenv("HSTREAM_UI_PARENT_PID")) {
    if (std::to_string(parent) != expected)
      return absl::FailedPreconditionError("Stale process guard parent");
  }
  if (::prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || ::getppid() != parent)
    return absl::FailedPreconditionError("Process guard parent changed");
  const std::string own_pid = std::to_string(::getpid());
  if (::getenv("HSTREAM_UI_PARENT_PID"))
    ::setenv("HSTREAM_UI_PARENT_PID", own_pid.c_str(), 1);
  std::vector<char*> arguments;
  for (const auto& value : command)
    arguments.push_back(const_cast<char*>(value.c_str()));
  arguments.push_back(nullptr);
  // The loop below sleeps between readings of the control receipt. A child
  // that exits, stops or continues has to end that sleep, or every command
  // would last a whole number of poll intervals. SIGCHLD is raised for each
  // such change of the root and of every adopted descendant. Blocked, it stays
  // pending even with the default disposition Enable() set, and sigtimedwait()
  // takes it. Only the sleep changes: completion is still what waitpid()
  // reports, and the retirement signals keep their cadence. This process has
  // one thread; the command gets the mask back. A launcher that has written a
  // request sends the same signal (Wake), so the receipt is read at once; a
  // SIGCHLD from anywhere means no more than "look again".
  sigset_t child_changes, inherited_mask;
  ::sigemptyset(&child_changes);
  ::sigaddset(&child_changes, SIGCHLD);
  if (::sigprocmask(SIG_BLOCK, &child_changes, &inherited_mask) != 0)
    return error("Cannot wait for process guard child changes");
  struct RestoreMask {
    sigset_t mask;
    ~RestoreMask() {
      ::sigprocmask(SIG_SETMASK, &mask, nullptr);
    }
  } restore_mask{inherited_mask};
  const pid_t root = ::fork();
  if (root < 0) {
    (void)write_byte(record.value, header.size() + 1, 'C');
    return error("Cannot launch process guard worker");
  }
  if (!root) {
    ::close(record.value);
    // A signal mask survives exec. The command must see its children change.
    if (::sigprocmask(SIG_SETMASK, &inherited_mask, nullptr) != 0)
      ::_exit(127);
    // Pause targets only this group. The guard must stay runnable even when
    // its launching parent dies while it is applying the pause request.
    if (::setpgid(0, 0) != 0)
      ::_exit(127);
    for (const int number : {SIGINT, SIGTERM, SIGHUP})
      ::signal(number, SIG_DFL);
    if (executable_descriptor >= 0) {
      // A shebang interpreter reopens /dev/fd/N after exec. Keep this pinned
      // descriptor available in the execution child, without reopening its path.
      const int flags = ::fcntl(executable_descriptor, F_GETFD);
      if (flags < 0 || ::fcntl(executable_descriptor, F_SETFD, flags & ~FD_CLOEXEC) != 0)
        ::_exit(127);
      ::fexecve(executable_descriptor, arguments.data(), environ);
    } else
      ::execvp(arguments.front(), arguments.data());
    ::_exit(127);
  }
  int root_status = 0;
  bool root_finished = false;
  bool root_stopped = false;
  bool pause_sent = false;
  bool paused = false;
  const auto signal_group = [root](int number) -> absl::StatusOr<bool> {
    if (::kill(-root, number) == 0)
      return true;
    if (errno == ESRCH)
      return false;
    return error("Cannot signal guarded worker group");
  };
  using Clock = std::chrono::steady_clock;
  std::optional<Clock::time_point> retirement;
  int requested = 0;
  // The last retirement pass over the guard's children and its signal.
  Clock::time_point pass_at;
  int pass_signal = 0;
  for (;;) {
    bool no_children = false;
    // A busy reaper must yield to cancellation even before retirement starts.
    const auto now = Clock::now();
    const auto phase_deadline = retirement ? *retirement +
            std::chrono::milliseconds(now < *retirement + std::chrono::milliseconds(grace_ms) ? grace_ms : 2 * grace_ms)
                                           : now + std::chrono::milliseconds(poll_ms);
    bool observed = false;
    for (;;) {
      if (observed && Clock::now() >= phase_deadline)
        break;
      observed = true;
      int status = 0;
      const pid_t child = ::waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
      if (child > 0) {
        if (WIFSTOPPED(status) || WIFCONTINUED(status)) {
          if (child == root)
            root_stopped = WIFSTOPPED(status);
          continue;
        }
        if (child == root) {
          root_status = status;
          root_finished = true;
        }
        continue;
      }
      if (child < 0 && errno == EINTR)
        continue;
      if (child < 0 && errno == ECHILD)
        no_children = true;
      else if (child < 0)
        return error("Cannot reap guarded process descendants");
      break;
    }
    if (no_children) {
      if (!root_finished)
        return absl::FailedPreconditionError("Process guard lost its worker status");
      const auto completed = write_byte(record.value, header.size() + 1, 'C');
      if (!completed.ok())
        return completed;
      return WIFEXITED(root_status) ? WEXITSTATUS(root_status) : 128 + WTERMSIG(root_status);
    }
    char control = 0;
    if (::pread(record.value, &control, 1, header.size()) != 1)
      return error("Cannot read process guard cancellation");
    if (control == 'K')
      requested = SIGKILL;
    else if (requested != SIGKILL && (control == 'I' || interrupted == SIGINT))
      requested = SIGINT;
    else if (requested != SIGKILL && (control == 'T' || interrupted))
      requested = SIGTERM;
    if ((root_finished || requested) && !retirement)
      retirement = Clock::now();
    if (!retirement && control == 'S') {
      if (!pause_sent) {
        const auto sent = signal_group(SIGSTOP);
        if (!sent.ok())
          return sent.status();
        pause_sent = *sent;
      }
      // Publish Pause only after waitpid confirms the worker stopped. This
      // acknowledgement is separate from final descendant shutdown proof.
      if (pause_sent && root_stopped && !paused) {
        const auto acknowledged = write_byte(record.value, header.size() + 1, 'S');
        if (!acknowledged.ok())
          return acknowledged;
        paused = true;
      }
    } else if (pause_sent || root_stopped) {
      if (paused) {
        // Retire the old Pause proof before the worker can acknowledge Resume
        // and let its caller submit another Pause generation.
        const auto acknowledged = write_byte(record.value, header.size() + 1, 'R');
        if (!acknowledged.ok())
          return acknowledged;
        paused = false;
      }
      if (root_finished) {
        // Reaping root releases its PID; its former group number could now
        // identify unrelated work. Adopted children remain safe pidfd targets.
        const auto resumed = Signal(SIGCONT, phase_deadline);
        if (!resumed.ok())
          return resumed;
      } else {
        const auto resumed = signal_group(SIGCONT);
        if (!resumed.ok())
          return resumed.status();
      }
      pause_sent = false;
      root_stopped = false;
    }
    int64_t wait_ms = poll_ms;
    if (retirement) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - *retirement).count();
      if (elapsed >= 2 * grace_ms) {
        (void)write_byte(record.value, header.size() + 1, 'F');
        return absl::DeadlineExceededError("Process guard could not prove descendant shutdown; game stays reserved");
      }
      const int number = requested == SIGKILL || elapsed >= grace_ms ? SIGKILL : requested ? requested : SIGTERM;
      // A child's exit ends the sleep below early. It must not bring the next
      // pass forward over descendants that already have this signal: a pass
      // stays one per poll interval, and comes at once when the signal changes.
      if (number != pass_signal || Clock::now() - pass_at >= std::chrono::milliseconds(poll_ms)) {
        const auto signalled = Signal(number, phase_deadline);
        if (!signalled.ok())
          return signalled;
        pass_signal = number;
        pass_at = Clock::now();
      }
      wait_ms = std::clamp<int64_t>(
          poll_ms - std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - pass_at).count(), 0, poll_ms);
    }
    // Until a child changes, the launcher announces a request, a cancellation
    // signal arrives, or the control receipt is due for another reading or the
    // children for another pass, whichever comes first.
    const timespec wait{static_cast<time_t>(wait_ms / 1000), static_cast<long>(wait_ms % 1000) * 1000000L};
    // EAGAIN is the interval passing and EINTR a cancellation signal. Where the
    // call itself is refused, by a sandbox's system call filter for one, the
    // loop must still sleep: the plain way, and the child is then noticed at
    // the next reading, as it was before the guard watched its children.
    if (::sigtimedwait(&child_changes, nullptr, &wait) < 0 && errno != EAGAIN && errno != EINTR)
      ::poll(nullptr, 0, static_cast<int>(wait_ms));
  }
}
} // namespace hm::process_guard
