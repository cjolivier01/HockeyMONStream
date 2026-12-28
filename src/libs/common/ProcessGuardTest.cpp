#include "hstream/src/libs/common/ProcessGuard.h"
#include "hstream/src/libs/common/GameOperationOwner.h"

#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace op = hm::game_operation;
namespace fs = std::filesystem;
void require(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
void check(absl::Status value) {
  if (!value.ok())
    throw std::runtime_error(value.ToString());
}
template <typename T>
T take(absl::StatusOr<T> value) {
  check(value.status());
  return std::move(*value);
}
template <typename Condition>
void eventually(Condition condition, const char* message) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  do {
    if (condition())
      return;
    ::poll(nullptr, 0, 10);
  } while (std::chrono::steady_clock::now() < deadline);
  throw std::runtime_error(message);
}
struct Pipe {
  int descriptors[2];
  Pipe() {
    require(::pipe(descriptors) == 0, "cannot create fixture pipe");
  }
  ~Pipe() {
    ::close(descriptors[0]);
    ::close(descriptors[1]);
  }
  template <typename T>
  void send(const T& value) {
    require(::write(descriptors[1], &value, sizeof(value)) == sizeof(value), "cannot signal fixture");
  }
  template <typename T>
  T receive(const char* message = "fixture did not become ready") {
    struct pollfd ready {
      descriptors[0], POLLIN, 0
    };
    int status;
    do {
      status = ::poll(&ready, 1, 5000);
    } while (status < 0 && errno == EINTR);
    require(status > 0 && (ready.revents & POLLIN), message);
    T value{};
    require(::read(descriptors[0], &value, sizeof(value)) == sizeof(value), "cannot read fixture");
    return value;
  }
};
struct Child {
  pid_t pid{-1};
  ~Child() {
    if (pid <= 0)
      return;
    ::kill(pid, SIGKILL);
    while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
    }
  }
  int wait() {
    int status = 0;
    require(::waitpid(pid, &status, 0) == pid, "cannot reap fixture");
    pid = -1;
    return status;
  }
  int wait_bounded(const char* message = "guard did not retire paused descendants within five seconds") {
    int status = 0;
    eventually(
        [&] {
          pid_t result;
          do {
            result = ::waitpid(pid, &status, WNOHANG);
          } while (result < 0 && errno == EINTR);
          require(result >= 0, "cannot reap bounded fixture");
          return result == pid;
        },
        message);
    pid = -1;
    return status;
  }
};
Child launch(const std::string& executable, const std::vector<std::string>& args, bool new_session = false) {
  std::vector<char*> argv{const_cast<char*>(executable.c_str())};
  for (const auto& argument : args)
    argv.push_back(const_cast<char*>(argument.c_str()));
  argv.push_back(nullptr);
  const pid_t pid = ::fork();
  require(pid >= 0, "cannot fork fixture");
  if (!pid) {
    if (new_session && ::setsid() < 0)
      ::_exit(126);
    ::execv(executable.c_str(), argv.data());
    ::_exit(127);
  }
  return Child{pid};
}
struct Admission {
  fs::path game;
  op::Owner owner;
  explicit Admission(const fs::path& path, bool supervised = true)
      : game(path), owner(op::LocalOwner("pipeline", "guard-test", take(op::NewToken()))) {
    fs::create_directory(game);
    auto lock = take(op::Lock::Acquire(game));
    check(lock->Claim(owner));
    op::RegisterAuthorization(game, owner.token);
    if (supervised)
      check(op::EnableSupervisedChildProof(owner.token));
  }
  ~Admission() {
    op::ForgetAuthorization(game, owner.token);
  }
  op::SupervisedCommand prepare(
      const std::vector<std::string>& command,
      int64_t grace_ms = 1000,
      int64_t poll_ms = 10) {
    return take(op::PrepareSupervisedCommand(game, owner.token, grace_ms, poll_ms, command));
  }
  void release() {
    check(op::ReleaseLocal(game, owner.token, true));
  }
};
volatile sig_atomic_t signalled = 0;
int resume_receipt = -1;
int resume_output = -1;
off_t resume_state_offset = 0;
void signal_fixture(int) {
  signalled = 1;
}
void resumed_fixture(int) {
  char state = '?';
  if (::pread(resume_receipt, &state, 1, resume_state_offset) != 1)
    state = '!';
  if (::write(resume_output, &state, 1) != 1)
    ::_exit(126);
}
// Makes the kernel refuse sigtimedwait() to this process and to what it
// launches, as a sandbox's system call filter can. False where this process
// may not install a filter.
bool refuse_sigtimedwait() {
  sock_filter filter[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_rt_sigtimedwait, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  const sock_fprog program{sizeof(filter) / sizeof(filter[0]), filter};
  return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}
int cadence_output = -1;
volatile sig_atomic_t cadence_signals = 0;
// Reports when each SIGTERM arrives, and leaves at the second.
void cadence_fixture(int) {
  timespec now{};
  ::clock_gettime(CLOCK_MONOTONIC, &now);
  const int64_t arrived = static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
  if (::write(cadence_output, &arrived, sizeof(arrived)) != sizeof(arrived))
    ::_exit(126);
  if (++cadence_signals == 2)
    ::_exit(0);
}

int worker(int argc, char** argv) {
  const int output = std::stoi(argv[2]);
  if (std::string(argv[1]) == "--worker-cadence") {
    // Leaves the guard two descendants and exits. The first dies of its first
    // SIGTERM; the second, forked with the handler in place, reports its two.
    const pid_t mortal = ::fork();
    require(mortal >= 0, "cannot fork the mortal cadence descendant");
    if (!mortal)
      for (;;)
        ::pause();
    cadence_output = output;
    ::signal(SIGTERM, cadence_fixture);
    const pid_t reporter = ::fork();
    require(reporter >= 0, "cannot fork the reporting cadence descendant");
    if (!reporter)
      for (;;)
        ::pause();
    return 3;
  }
  if (std::string(argv[1]) == "--worker-bystander") {
    // A process with no children of its own: any SIGCHLD it reports was sent to it. It reports each as 'C' and
    // leaves at SIGTERM with 'T'. Both stay blocked and are taken one at a time, and it looks for a SIGCHLD
    // once more before it leaves: one sent before the SIGTERM is reported before the 'T' however closely the
    // two follow each other, which two handlers would not promise.
    sigset_t watched;
    sigset_t wake;
    ::sigemptyset(&watched);
    ::sigaddset(&watched, SIGCHLD);
    ::sigaddset(&watched, SIGTERM);
    ::sigemptyset(&wake);
    ::sigaddset(&wake, SIGCHLD);
    require(::sigprocmask(SIG_BLOCK, &watched, nullptr) == 0, "cannot hold the bystander's signals");
    const auto report = [output](char seen) { require(::write(output, &seen, 1) == 1, "bystander report failed"); };
    const pid_t own = ::getpid();
    require(::write(output, &own, sizeof(own)) == sizeof(own), "bystander ready failed");
    for (;;) {
      const int number = ::sigwaitinfo(&watched, nullptr);
      if (number == SIGCHLD)
        report('C');
      if (number != SIGTERM)
        continue;
      const timespec at_once{};
      if (::sigtimedwait(&wake, nullptr, &at_once) == SIGCHLD)
        report('C');
      report('T');
      return 0;
    }
  }
  if (std::string(argv[1]) == "--worker-mask") {
    // Whether the guard handed its own SIGCHLD mask to the command.
    sigset_t mask;
    require(::sigprocmask(SIG_BLOCK, nullptr, &mask) == 0, "cannot read the worker signal mask");
    const char blocked = ::sigismember(&mask, SIGCHLD) ? '1' : '0';
    require(::write(output, &blocked, 1) == 1, "worker mask report failed");
    return 0;
  }
  const pid_t own = ::getpid();
  ::signal(SIGTERM, signal_fixture);
  if (argc > 3 && std::string(argv[1]) == "--worker-wait") {
    resume_receipt = ::open(argv[3], O_RDONLY);
    struct stat metadata {};
    require(
        resume_receipt >= 0 && ::fstat(resume_receipt, &metadata) == 0 && metadata.st_size > 0,
        "cannot open fixture receipt for Resume ordering check");
    resume_output = output;
    resume_state_offset = metadata.st_size - 1;
    ::signal(SIGCONT, resumed_fixture);
  }
  require(::write(output, &own, sizeof(own)) == sizeof(own), "worker ready failed");
  if (std::string(argv[1]) == "--worker-wait") {
    for (;;)
      ::pause();
  }
  while (!signalled)
    ::pause();
  const pid_t helper = ::fork();
  require(helper >= 0, "worker fork failed");
  if (!helper) {
    require(::setsid() >= 0 && ::prctl(PR_SET_DUMPABLE, 0) == 0, "cannot detach hidden helper");
    ::signal(SIGTERM, SIG_IGN);
    const pid_t child = ::getpid();
    require(::write(output, &child, sizeof(child)) == sizeof(child), "hidden helper ready failed");
    for (;;)
      ::pause();
  }
  return 0; // The new detached child is adopted while the guard retires root.
}

char process_state(pid_t pid) {
  std::ifstream input("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  require(bool(std::getline(input, line)), "fixture process disappeared before pause verification");
  const auto end = line.rfind(')');
  require(end != std::string::npos && end + 2 < line.size(), "invalid fixture process state");
  return line[end + 2];
}

void paused_retirement(
    const fs::path& root,
    const std::string& guard,
    const std::string& self,
    bool parent_death,
    bool during_pause = false) {
  Admission admission(
      root /
      (during_pause       ? "pause-parent-death"
           : parent_death ? "paused-parent-death"
                          : "paused-force-cancel"));
  Pipe worker_ready, guard_ready;
  auto command = admission.prepare({self, "--worker-wait", std::to_string(worker_ready.descriptors[1])});
  command.arguments.push_back(command.arguments[1]);
  Child launching_parent;
  auto process = [&]() -> Child {
    if (!parent_death)
      return launch(guard, command.arguments, true);
    launching_parent.pid = ::fork();
    require(launching_parent.pid >= 0, "cannot fork guard launching parent");
    if (!launching_parent.pid) {
      auto arguments = command.arguments;
      for (size_t index = 0; index + 1 < arguments.size(); ++index)
        if (arguments[index] == "--parent-pid")
          arguments[index + 1] = std::to_string(::getpid());
      auto supervisor = launch(guard, arguments, true);
      guard_ready.send(supervisor.pid);
      for (;;)
        ::pause();
    }
    return Child{guard_ready.receive<pid_t>()};
  }();
  // The launcher names the guard's process. Here that is this test's own child, which a request wakes, or with
  // parent_death the child of another process: the wake is then nothing and the guard's 10 ms reading serves.
  check(op::SupervisedCommandStarted(admission.owner.token, command.id, process.pid));
  Child survivor{worker_ready.receive<pid_t>()};
  require(
      ::getpgid(survivor.pid) == survivor.pid && ::getpgid(process.pid) != survivor.pid,
      "guard must remain outside the worker pause group");
  check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGSTOP));
  if (!during_pause) {
    eventually(
        [&] { return take(op::SupervisedCommandPaused(admission.owner.token, command.id)); },
        "guard did not acknowledge worker pause");
    require(process_state(survivor.pid) == 'T', "guard acknowledged a worker that was not stopped");
    for (int index = 0; index < 10; ++index) {
      require(process_state(process.pid) != 'T', "worker pause must never stop the guard");
      require(process_state(survivor.pid) == 'T', "worker must remain paused");
      ::poll(nullptr, 0, 10);
    }
    if (!parent_death) {
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGCONT));
      require(worker_ready.receive<char>() == 'R', "worker Resume cannot observe stale Pause acknowledgement");
      eventually(
          [&] {
            return !take(op::SupervisedCommandPaused(admission.owner.token, command.id)) &&
                process_state(survivor.pid) != 'T';
          },
          "guard did not resume paused worker");
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGSTOP));
      eventually(
          [&] { return take(op::SupervisedCommandPaused(admission.owner.token, command.id)); },
          "guard did not acknowledge repeated worker pause");
    }
  }
  require(!take(op::SupervisedCommandStopped(admission.owner.token, command.id)), "paused work cannot prove cleanup");
  if (parent_death) {
    require(::kill(launching_parent.pid, SIGKILL) == 0, "cannot kill guard launching parent");
    require(WIFSIGNALED(launching_parent.wait_bounded()), "guard launching parent must have been killed");
  } else
    check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGKILL));
  const int status = process.wait_bounded();
  require(WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGKILL, "guard must report paused worker termination");
  require(::kill(survivor.pid, 0) == -1 && errno == ESRCH, "guard must reap paused worker before completion");
  survivor.pid = -1;
  check(op::SupervisedCommandFinished(admission.owner.token, command.id));
  require(take(op::SupervisedCommandStopped(admission.owner.token, command.id)), "paused retirement proof missing");
  admission.release();
}
} // namespace

int main(int argc, char** argv) {
  try {
    if (argc > 2 && std::string(argv[1]).rfind("--worker-", 0) == 0)
      return worker(argc, argv);
    require(argc == 2, "expected guard executable argument");
    const std::string guard = fs::absolute(argv[1]), self = fs::canonical("/proc/self/exe");
    // Test-only adoption contains a guard killed before it can write proof.
    // Production Qt neither enables global scope nor reaps unrelated children.
    require(::prctl(PR_SET_CHILD_SUBREAPER, 1) == 0, "cannot contain test descendants");
    char pattern[] = "/tmp/hstream-process-guard-XXXXXX";
    const char* directory = ::mkdtemp(pattern);
    require(directory, "cannot create guard fixtures");
    const fs::path root(directory);
    struct Cleanup {
      fs::path path;
      ~Cleanup() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
      }
    } cleanup{root};
    {
      Admission admission(root / "no-proof", false);
      require(!op::LocalChildrenStopped(admission.owner.token).ok(), "a process scan cannot authorize cleanup");
      require(!op::ReleaseLocal(admission.game, admission.owner.token, true).ok(), "unscoped local release must fail");
      require(take(op::Inspect(admission.game)).has_value(), "missing kernel proof must retain admission");
    }
    {
      Admission admission(root / "unlaunched");
      const auto command = admission.prepare({"/bin/true"});
      require(!take(op::LocalChildrenStopped(admission.owner.token)), "unlaunched permit must fence release");
      check(op::CancelUnlaunchedSupervisedCommand(admission.owner.token, command.id));
      admission.release();
    }
    {
      Pipe ready;
      Child unrelated{::fork()};
      require(unrelated.pid >= 0, "cannot fork unrelated child");
      if (!unrelated.pid) {
        ::prctl(PR_SET_DUMPABLE, 0);
        ready.send(::getpid());
        for (;;)
          ::pause();
      }
      require(ready.receive<pid_t>() == unrelated.pid, "unexpected unrelated child");
      Admission admission(root / "unrelated-child");
      const auto command = admission.prepare({"/bin/sh", "-c", "exit 7"});
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      const int status = process.wait();
      require(WIFEXITED(status) && WEXITSTATUS(status) == 7, "guard must preserve worker exit status");
      require(take(op::LocalChildrenStopped(admission.owner.token)), "guard must acknowledge exact shutdown");
      check(op::SignalLocalChildren(admission.owner.token, SIGKILL));
      admission.release();
      require(::kill(unrelated.pid, 0) == 0, "unrelated Qt child must remain alive and unreaped");
    }
    {
      Admission admission(root / "fork-during-retirement");
      Pipe ready;
      const auto command = admission.prepare({self, "--worker-fork", std::to_string(ready.descriptors[1])});
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      const pid_t worker = ready.receive<pid_t>();
      require(worker > 0, "worker identity missing");
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGTERM));
      Child survivor{ready.receive<pid_t>()};
      const int hidden = ::open(("/proc/" + std::to_string(survivor.pid) + "/environ").c_str(), O_RDONLY);
      require(hidden < 0 && (errno == EACCES || errno == EPERM), "detached descendant must be unreadable");
      require(
          !take(op::LocalChildrenStopped(admission.owner.token)),
          "a newly forked detached survivor must block release");
      require(
          !op::ReleaseLocal(admission.game, admission.owner.token, true).ok(),
          "fork-at-exit race cannot clear admission");
      require(
          !op::CancelUnlaunchedSupervisedCommand(admission.owner.token, command.id).ok(),
          "launched permit cannot be canceled");
      // A duplicate supervisor cannot consume the same permit while work lives.
      auto duplicate = launch(guard, command.arguments);
      const int rejected = duplicate.wait();
      require(WIFEXITED(rejected) && WEXITSTATUS(rejected) == 125, "duplicate supervisor must fail before launch");
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGKILL));
      const int status = process.wait();
      require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "guard must preserve completed root status");
      require(
          ::kill(survivor.pid, 0) == -1 && errno == ESRCH, "guard must reap hidden detached child before completion");
      survivor.pid = -1;
      admission.release();
    }
    {
      Admission admission(root / "killed-guard");
      Pipe ready;
      const auto command = admission.prepare({self, "--worker-wait", std::to_string(ready.descriptors[1])});
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      Child survivor{ready.receive<pid_t>()};
      require(::kill(process.pid, SIGKILL) == 0, "cannot kill guard fixture");
      require(WIFSIGNALED(process.wait()), "guard must have exited abnormally");
      require(::kill(survivor.pid, 0) == 0, "fixture survivor must outlive killed guard");
      require(!take(op::LocalChildrenStopped(admission.owner.token)), "killed guard cannot prove cleanup");
      check(op::SupervisedCommandFinished(admission.owner.token, command.id));
      require(
          !op::LocalChildrenStopped(admission.owner.token).ok(),
          "lost guard must report recovery instead of pending work");
      require(
          !op::ReleaseLocal(admission.game, admission.owner.token, true).ok(),
          "missing receipt must preserve durable claim");
    }
    {
      Admission admission(root / "replaced-proof");
      const auto command = admission.prepare({"/bin/true"});
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      require(WIFEXITED(process.wait()), "guard failed");
      const fs::path receipt(command.arguments[1]);
      fs::rename(receipt, receipt.string() + ".old");
      fs::copy_file(receipt.string() + ".old", receipt);
      require(!op::LocalChildrenStopped(admission.owner.token).ok(), "replaced receipt cannot authorize cleanup");
      require(
          !op::ReleaseLocal(admission.game, admission.owner.token, true).ok(),
          "proof path replacement must retain claim");
    }
    paused_retirement(root, guard, self, true);
    paused_retirement(root, guard, self, false);
    // Parent death can race the request itself; no UI-side SIGCONT is needed
    // to make cancellation visible while the guard applies worker SIGSTOP.
    paused_retirement(root, guard, self, true, true);
    {
      // A request must not wait for the guard's next reading of its receipt, ten seconds away here: the launcher
      // wakes the guard it started. Every wait below ends at the event it waits for and gives up after five
      // seconds, half that interval, so only a wake can meet it.
      Admission admission(root / "request-wakes-guard");
      Pipe ready;
      auto command = admission.prepare({self, "--worker-wait", std::to_string(ready.descriptors[1])}, 20000, 10000);
      command.arguments.push_back(command.arguments[1]);
      auto process = launch(guard, command.arguments, true);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id, process.pid));
      Child survivor{ready.receive<pid_t>()};
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGSTOP));
      eventually(
          [&] { return take(op::SupervisedCommandPaused(admission.owner.token, command.id)); },
          "a Pause request waited for the guard's next reading of its receipt");
      require(process_state(survivor.pid) == 'T', "guard acknowledged a worker that was not stopped");
      // The guard has acknowledged the Pause and sleeps again, so this request falls between two readings.
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGCONT));
      require(
          ready.receive<char>("a Resume request waited for the guard's next reading of its receipt") == 'R',
          "worker Resume cannot observe stale Pause acknowledgement");
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGKILL));
      const int status = process.wait_bounded("a kill request waited for the guard's next reading of its receipt");
      require(WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGKILL, "guard must report the killed worker");
      require(::kill(survivor.pid, 0) == -1 && errno == ESRCH, "guard must reap the killed worker before completion");
      survivor.pid = -1;
      check(op::SupervisedCommandFinished(admission.owner.token, command.id));
      require(take(op::SupervisedCommandStopped(admission.owner.token, command.id)), "woken guard left no proof");
      admission.release();
    }
    {
      // The request to every command of an operation, which the dialogs make when they are cancelled or closed
      // and the main window when it retires an operation, wakes a command's guard as the request to that one
      // command does.
      Admission admission(root / "operation-request-wakes-guard");
      Pipe ready;
      const auto command =
          admission.prepare({self, "--worker-wait", std::to_string(ready.descriptors[1])}, 20000, 10000);
      auto process = launch(guard, command.arguments, true);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id, process.pid));
      Child survivor{ready.receive<pid_t>()};
      check(op::SignalLocalChildren(admission.owner.token, SIGKILL));
      const int status =
          process.wait_bounded("an operation-wide kill waited for the guard's next reading of its receipt");
      require(WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGKILL, "guard must report the killed worker");
      require(::kill(survivor.pid, 0) == -1 && errno == ESRCH, "guard must reap the killed worker before completion");
      survivor.pid = -1;
      check(op::SupervisedCommandFinished(admission.owner.token, command.id));
      require(take(op::SupervisedCommandStopped(admission.owner.token, command.id)), "woken guard left no proof");
      admission.release();
    }
    {
      // The number is forgotten when the exit is recorded: afterwards it can name another child of the launcher,
      // which Wake() would signal. A bystander stands in for such a child, in a session of its own so that it
      // hears only what is sent to it by its number. A request reaches it while it is the recorded process, and
      // by neither path once the exit is recorded.
      Admission admission(root / "forgets-guard");
      const auto command = admission.prepare({"/bin/true"}, 20000, 10000);
      Pipe near;
      Child own = launch(self, {"--worker-bystander", std::to_string(near.descriptors[1])}, true);
      require(near.receive<pid_t>() == own.pid, "unexpected bystander");
      check(op::SupervisedCommandStarted(admission.owner.token, command.id, own.pid));
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGSTOP));
      require(
          near.receive<char>("a request did not reach the recorded process") == 'C',
          "the recorded process saw another signal than the wake");
      check(op::SupervisedCommandFinished(admission.owner.token, command.id));
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGCONT));
      check(op::SignalLocalChildren(admission.owner.token, SIGTERM));
      require(::kill(own.pid, SIGTERM) == 0, "cannot end the bystander");
      require(near.receive<char>() == 'T', "a request after the recorded exit still signalled the forgotten process");
    }
    {
      // Wake() is for a guard its caller launched and has not reaped. The caller's own running child gets the
      // signal; a process that is not its child gets none, whoever asks.
      Pipe near;
      Child own = launch(self, {"--worker-bystander", std::to_string(near.descriptors[1])});
      require(near.receive<pid_t>() == own.pid, "unexpected bystander");
      hm::process_guard::Wake(own.pid);
      require(
          near.receive<char>("Wake() did not reach the caller's own running child") == 'C',
          "the caller's own child saw another signal than the wake");
      pid_t stranger = 0;
      {
        Pipe far;
        Child keeper{::fork()};
        require(keeper.pid >= 0, "cannot fork the stranger's parent");
        if (!keeper.pid) {
          // Stays, so that its child is not handed to this test, which adopts orphans.
          auto inner = launch(self, {"--worker-bystander", std::to_string(far.descriptors[1])});
          inner.pid = -1;
          for (;;)
            ::pause();
        }
        stranger = far.receive<pid_t>();
        hm::process_guard::Wake(stranger);
        require(::kill(stranger, SIGTERM) == 0, "cannot end the stranger");
        require(far.receive<char>() == 'T', "Wake() signalled a process that is not the caller's child");
      }
      // Its parent is gone now, so what is left of the stranger has come to this test.
      eventually(
          [&] {
            const pid_t reaped = ::waitpid(stranger, nullptr, WNOHANG);
            return reaped == stranger || (reaped < 0 && errno == ECHILD);
          },
          "cannot reap the stranger");
      // A child that has exited keeps its status for its owner, and a number that is no process is nothing.
      Child gone{::fork()};
      require(gone.pid >= 0, "cannot fork the exiting child");
      if (!gone.pid)
        ::_exit(9);
      const pid_t exited = gone.pid;
      eventually([&] { return process_state(exited) == 'Z'; }, "exiting child did not exit");
      hm::process_guard::Wake(exited);
      int left = 0;
      const pid_t collected = ::waitpid(exited, &left, 0);
      gone.pid = -1;
      require(
          collected == exited && WIFEXITED(left) && WEXITSTATUS(left) == 9,
          "Wake() took an exited child's status from its owner");
      hm::process_guard::Wake(exited);
      // Zero and a negative number name nobody: not the caller's group, as kill() would take them, in which the
      // first bystander still listens. A request for a command whose guard was never named passes zero.
      require(::getpgid(own.pid) == ::getpgrp(), "the bystander left the caller's group");
      hm::process_guard::Wake(0);
      hm::process_guard::Wake(-1);
      hm::process_guard::Wake(-::getpgrp());
      require(::kill(own.pid, SIGTERM) == 0, "cannot end the bystander");
      require(near.receive<char>() == 'T', "Wake() of zero or a negative number signalled a process");
    }
    {
      Admission admission(root / "old-receipt-version");
      const auto command = admission.prepare({"/bin/true"});
      // A separately packaged guard/UI revision cannot silently accept Pause
      // with the old protocol that did not isolate worker process groups.
      std::fstream receipt(command.arguments[1], std::ios::in | std::ios::out | std::ios::binary);
      const std::string old_header = "hstream-process-guard-v1\n";
      receipt.write(old_header.data(), old_header.size());
      receipt.close();
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      const int status = process.wait_bounded();
      require(WIFEXITED(status) && WEXITSTATUS(status) == 125, "Old receipt version must fail before worker launch");
      require(!op::LocalChildrenStopped(admission.owner.token).ok(), "Old receipt cannot authorize cleanup");
    }
    {
      Admission admission(root / "pause-after-cancel");
      const auto command = admission.prepare({"/bin/false"});
      check(op::SignalSupervisedCommand(admission.owner.token, command.id, SIGINT));
      require(
          !op::SignalSupervisedCommand(admission.owner.token, command.id, SIGSTOP).ok(),
          "Pause must not replace queued cancellation");
      require(
          !op::SignalSupervisedCommand(admission.owner.token, command.id, SIGCONT).ok(),
          "Resume must not replace queued cancellation");
      auto process = launch(guard, command.arguments);
      check(op::SupervisedCommandStarted(admission.owner.token, command.id));
      const int status = process.wait_bounded();
      require(
          WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGINT,
          "Pause/Resume must preserve startup cancellation without launching work");
      admission.release();
    }
    {
      Admission admission(root / "many-sequential-commands");
      struct rlimit original {};
      require(::getrlimit(RLIMIT_NOFILE, &original) == 0, "cannot inspect descriptor limit");
      struct RestoreLimit {
        struct rlimit value;
        ~RestoreLimit() {
          ::setrlimit(RLIMIT_NOFILE, &value);
        }
      } restore{original};
      struct rlimit limited {
        64, original.rlim_max
      };
      require(::setrlimit(RLIMIT_NOFILE, &limited) == 0, "cannot bound descriptor fixture");
      for (int index = 0; index < 80; ++index) {
        const auto command = admission.prepare({"/bin/true"});
        auto process = launch(guard, command.arguments);
        check(op::SupervisedCommandStarted(admission.owner.token, command.id));
        const int status = process.wait();
        require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "sequential guarded command failed");
        require(take(op::SupervisedCommandStopped(admission.owner.token, command.id)), "exact command proof missing");
      }
      admission.release();
    }
    {
      // argv[0] can name a replaced installation path. Execute the inode the
      // caller actually verified, retaining the original name as argv[0].
      const auto receipt = root / "descriptor-execution";
      const std::string token(32, 'a'), nonce(32, 'b');
      const auto header = hm::process_guard::ReceiptHeader(token, nonce);
      std::ofstream(receipt) << header << "0P";
      require(::chmod(receipt.c_str(), 0600) == 0, "cannot prepare descriptor receipt");
      const int executable = ::open("/bin/true", O_RDONLY | O_CLOEXEC);
      require(executable >= 0, "cannot pin fixture executable");
      const auto parent = ::getpid();
      Child child;
      child.pid = ::fork();
      require(child.pid >= 0, "cannot launch descriptor fixture");
      if (!child.pid) {
        const auto result = hm::process_guard::Run(receipt, token, nonce, parent, 100, 10, {"/bin/false"}, executable);
        ::_exit(result.ok() ? *result : 125);
      }
      ::close(executable);
      const int status = child.wait_bounded();
      require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "guard executed pathname instead of pinned inode");
      const int proof = ::open(receipt.c_str(), O_RDONLY | O_CLOEXEC);
      require(proof >= 0, "cannot read descriptor retirement proof");
      require(take(hm::process_guard::ReadReceipt(proof, receipt, header)) == 'C', "descriptor task did not retire");
      ::close(proof);
    }
    {
      // The guard sleeps between readings of its control receipt, ten seconds
      // here. A child's exit must end that sleep: the root's, and an adopted
      // descendant's during retirement. Completion is still the kernel's
      // answer that no children remain.
      const std::string token(32, 'c'), nonce(32, 'd');
      const auto header = hm::process_guard::ReceiptHeader(token, nonce);
      int index = 0;
      int64_t poll_ms = 10000;
      bool refuse_wait = false;
      const auto prompt = [&](const std::vector<std::string>& command, int expected, const char* message) {
        const auto receipt = root / ("prompt-exit-" + std::to_string(index++));
        std::ofstream(receipt) << header << "0P";
        require(::chmod(receipt.c_str(), 0600) == 0, "cannot prepare prompt-exit receipt");
        const auto parent = ::getpid();
        const auto started = std::chrono::steady_clock::now();
        Child child;
        child.pid = ::fork();
        require(child.pid >= 0, "cannot launch prompt-exit guard");
        if (!child.pid) {
          if (refuse_wait && !refuse_sigtimedwait())
            ::_exit(124);
          const auto result = hm::process_guard::Run(receipt, token, nonce, parent, 20000, poll_ms, command);
          ::_exit(result.ok() ? *result : 125);
        }
        int status = 0;
        pid_t reaped = 0;
        while (reaped == 0 && std::chrono::steady_clock::now() - started < std::chrono::seconds(4)) {
          reaped = ::waitpid(child.pid, &status, WNOHANG);
          if (reaped == 0)
            ::poll(nullptr, 0, 10);
        }
        require(reaped == child.pid, message);
        child.pid = -1;
        require(
            WIFEXITED(status) && WEXITSTATUS(status) == expected, "prompt guard must preserve the root exit status");
        const int proof = ::open(receipt.c_str(), O_RDONLY | O_CLOEXEC);
        require(proof >= 0, "cannot read prompt-exit proof");
        require(take(hm::process_guard::ReadReceipt(proof, receipt, header)) == 'C', "prompt exit did not retire");
        ::close(proof);
      };
      prompt({"/bin/sh", "-c", "sleep 0.2; exit 7"}, 7, "guard waited out its poll interval after its root had exited");
      // The shell exits at once and leaves a descendant, which the guard adopts and retires.
      prompt(
          {"/bin/sh", "-c", "sleep 30 & exit 3"},
          3,
          "guard waited out its poll interval after an adopted descendant had exited");
      // The command must not inherit the mask the guard waits with.
      Pipe mask;
      prompt({self, "--worker-mask", std::to_string(mask.descriptors[1])}, 0, "guard did not report its mask worker");
      require(mask.receive<char>() == '0', "guard handed its blocked SIGCHLD to the command");
      // A child's exit must not bring the next retirement signal forward over
      // a descendant that already has it. The worker leaves two: one dies of
      // its first SIGTERM, which wakes the guard, and the other reports when
      // its first two arrive. They stay a poll interval apart, one second here.
      Pipe cadence;
      poll_ms = 1000;
      prompt(
          {self, "--worker-cadence", std::to_string(cadence.descriptors[1])},
          3,
          "guard did not retire its cadence descendants");
      const auto first = cadence.receive<int64_t>();
      const auto second = cadence.receive<int64_t>();
      require(second - first >= 500000000LL, "guard hurried a retirement signal after a descendant had exited");
      // Where the kernel refuses sigtimedwait() the guard must still sleep
      // between its readings and report its command. Its command sleeps a
      // second here; a guard that spun instead would burn that second.
      Child probe;
      probe.pid = ::fork();
      require(probe.pid >= 0, "cannot probe for system call filters");
      if (!probe.pid)
        ::_exit(refuse_sigtimedwait() ? 0 : 1);
      int filters = 0;
      require(::waitpid(probe.pid, &filters, 0) == probe.pid, "cannot reap the system call filter probe");
      probe.pid = -1;
      if (WIFEXITED(filters) && WEXITSTATUS(filters) == 0) {
        const auto used = [] {
          rusage usage{};
          require(::getrusage(RUSAGE_CHILDREN, &usage) == 0, "cannot read the guard's processor time");
          return std::chrono::seconds(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
              std::chrono::microseconds(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
        };
        poll_ms = 200;
        refuse_wait = true;
        const auto before = used();
        prompt({"/bin/sh", "-c", "sleep 1; exit 5"}, 5, "guard did not report its command without sigtimedwait");
        refuse_wait = false;
        require(used() - before < std::chrono::milliseconds(300), "guard spun while sigtimedwait was refused");
        // A wake cannot end a sleep that is not made on the signal. It stays pending in such a guard and harms
        // nothing: the request is served at the next reading, a fifth of a second here, as before there was a wake.
        const auto receipt = root / "refused-wait-request";
        std::ofstream(receipt) << header << "0P";
        require(::chmod(receipt.c_str(), 0600) == 0, "cannot prepare the refused-wait receipt");
        const int request = ::open(receipt.c_str(), O_RDWR | O_CLOEXEC);
        require(request >= 0, "cannot open the refused-wait receipt");
        const auto parent = ::getpid();
        Pipe started;
        Child plain;
        plain.pid = ::fork();
        require(plain.pid >= 0, "cannot launch the refused-wait guard");
        if (!plain.pid) {
          if (!refuse_sigtimedwait())
            ::_exit(124);
          const auto result = hm::process_guard::Run(
              receipt,
              token,
              nonce,
              parent,
              20000,
              200,
              {self, "--worker-wait", std::to_string(started.descriptors[1])});
          ::_exit(result.ok() ? *result : 125);
        }
        (void)started.receive<pid_t>();
        check(hm::process_guard::RequestSignal(request, receipt, header, SIGKILL));
        hm::process_guard::Wake(plain.pid);
        const int ended =
            plain.wait_bounded("a guard that sleeps the plain way did not serve a request it was woken for");
        require(
            WIFEXITED(ended) && WEXITSTATUS(ended) == 128 + SIGKILL,
            "the refused-wait guard must report its killed command");
        require(
            take(hm::process_guard::ReadReceipt(request, receipt, header)) == 'C',
            "the refused-wait request did not retire");
        ::close(request);
      } else {
        std::cout << "No system call filter may be installed here: the refused sigtimedwait case did not run\n";
      }
    }
    std::cout << "Process guard kernel shutdown and receipt checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
