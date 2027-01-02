// Tests of hm::run_command. With --benchmark the same binary prints the time
// one call takes instead; see docs/calibration-wall-time.md.
#include "hstream/src/libs/common/Process.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern char** environ;

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Environment = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

const Environment kPath{{"PATH", "/usr/bin:/bin"}};

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAILED: " << message << '\n';
  return condition;
}

double milliseconds_since(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

bool never() {
  return false;
}

struct Run {
  int code{0};
  Lines out;
  Lines err;
  double ms{0};
};

Run run(
    const std::vector<std::string>& command,
    const std::function<bool()>& cancelled = {},
    const std::string& directory = {},
    const Environment& environment = kPath,
    int input = -1) {
  Run result;
  const auto start = Clock::now();
  result.code = hm::run_command(
      command,
      directory,
      environment,
      [&](const std::string& error, const std::string& output) {
        if (!error.empty())
          result.err.push_back(error);
        if (!output.empty())
          result.out.push_back(output);
      },
      cancelled,
      input);
  result.ms = milliseconds_since(start);
  return result;
}

std::vector<std::string> shell(const std::string& script) {
  return {"/bin/sh", "-c", script};
}

std::string describe(const Run& result) {
  std::string text = "code " + std::to_string(result.code) + " after " + std::to_string(result.ms) + " ms";
  for (const auto& line : result.out)
    text += " out[" + line.substr(0, 80) + "]";
  for (const auto& line : result.err)
    text += " err[" + line.substr(0, 80) + "]";
  return text;
}

// A killed process stays a zombie until whoever inherited it reaps it.
bool gone(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  std::string content;
  if (!std::getline(stat, content))
    return true;
  const size_t name_end = content.rfind(')');
  if (name_end == std::string::npos || name_end + 2 >= content.size())
    return true;
  return content[name_end + 2] == 'Z' || content[name_end + 2] == 'X';
}

bool eventually_gone(pid_t pid) {
  const auto deadline = Clock::now() + std::chrono::seconds(5);
  while (!gone(pid)) {
    if (Clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}

pid_t pid_from(const Lines& lines) {
  return lines.empty() ? -1 : static_cast<pid_t>(std::atol(lines.front().c_str()));
}

// True from `delay` after the tool's first line of output, which a script
// prints once what the test waits for exists.
std::function<bool()> after_first_line(const Run& result, std::chrono::milliseconds delay) {
  auto seen = std::make_shared<Clock::time_point>();
  auto started = std::make_shared<bool>(false);
  return [&result, delay, seen, started] {
    if (result.out.empty())
      return false;
    if (!*started) {
      *started = true;
      *seen = Clock::now();
    }
    return Clock::now() - *seen >= delay;
  };
}

// Like run(), with a cancellation callback that can see the lines so far.
template <typename MakeCancelled>
Run run_cancelled(const std::vector<std::string>& command, MakeCancelled make_cancelled, int input = -1) {
  Run result;
  const std::function<bool()> cancelled = make_cancelled(result);
  const auto start = Clock::now();
  result.code = hm::run_command(
      command,
      {},
      kPath,
      [&](const std::string& error, const std::string& output) {
        if (!error.empty())
          result.err.push_back(error);
        if (!output.empty())
          result.out.push_back(output);
      },
      cancelled,
      input);
  result.ms = milliseconds_since(start);
  return result;
}

// What this process writes to its own standard error during `action`. A child
// that has not redirected its streams yet writes there too.
template <typename Action>
std::string own_stderr(Action action) {
  std::cerr.flush();
  const int capture = ::memfd_create("process-test-stderr", MFD_CLOEXEC);
  const int saved = ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
  if (capture < 0 || saved < 0 || ::dup2(capture, STDERR_FILENO) < 0) {
    action();
    return "<standard error could not be captured>";
  }
  action();
  std::cerr.flush();
  ::dup2(saved, STDERR_FILENO);
  ::close(saved);
  const off_t size = ::lseek(capture, 0, SEEK_END);
  std::string text(size > 0 ? static_cast<size_t>(size) : 0, '\0');
  if (!text.empty() && ::pread(capture, text.data(), text.size(), 0) != static_cast<ssize_t>(text.size()))
    text = "<standard error could not be read>";
  ::close(capture);
  return text;
}

std::set<int> open_descriptors() {
  std::set<int> result;
  DIR* directory = ::opendir("/proc/self/fd");
  if (!directory)
    return result;
  while (const dirent* entry = ::readdir(directory)) {
    char* end = nullptr;
    const long value = std::strtol(entry->d_name, &end, 10);
    if (end != entry->d_name && *end == '\0' && value != ::dirfd(directory))
      result.insert(static_cast<int>(value));
  }
  ::closedir(directory);
  return result;
}

std::string self() {
  return fs::read_symlink("/proc/self/exe").string();
}

// --child-descriptors: the descriptors this process was started with.
int child_descriptors() {
  for (const int descriptor : open_descriptors())
    std::cout << descriptor << '\n';
  return 0;
}

// --child-group: this process and its process group.
int child_group() {
  std::cout << ::getpid() << ' ' << ::getpgrp() << '\n';
  return 0;
}

// --child-quiet-exit: leaves a word without a newline on each stream, closes
// both, and exits with 3 when its standard input ends. Left alone it goes
// after 20 s.
int child_quiet_exit() {
  ::alarm(20);
  const char word[] = "closing";
  if (::write(STDOUT_FILENO, word, sizeof(word) - 1) < 0 || ::write(STDERR_FILENO, word, sizeof(word) - 1) < 0)
    return 4;
  ::close(STDOUT_FILENO);
  ::close(STDERR_FILENO);
  char byte = 0;
  while (::read(STDIN_FILENO, &byte, 1) < 0 && errno == EINTR) {
  }
  ::_exit(3);
}

// What SIGINT does to this process as it stands: ignored, the default, or a handler of its own.
const char* interrupt_disposition() {
  struct sigaction now{};
  ::sigaction(SIGINT, nullptr, &now);
  return now.sa_handler == SIG_IGN ? "ignored" : now.sa_handler == SIG_DFL ? "default" : "handled";
}

volatile sig_atomic_t child_interrupts = 0;
volatile sig_atomic_t child_terminated = 0;

void handle(int number, void (*handler)(int)) {
  struct sigaction action{};
  action.sa_handler = handler;
  ::sigemptyset(&action.sa_mask);
  ::sigaction(number, &action, nullptr);
}

// --child-interrupt MODE: a command that holds something, as a run that has claimed a game does. It says
// how it was started, "started PID GROUP PARENT DISPOSITION" with what SIGINT did to it then, and goes on
// as MODE says. Left alone it goes after 30 s.
//   orderly   handles SIGINT from its start: takes 300 ms, says "released" and exits 130
//   late      has no handler until 1.5 s after the file MARK is there (its caller makes it when it
//             cancels), says "handler" when it has one, then as orderly
//   counts    handles SIGINT from its start, goes on for 2.5 s behind the first, says how many came and
//             exits 130
//   deaf      ignores SIGINT; at SIGTERM says "terminated" and exits 143
//   stubborn  ignores both
//   leaves    as orderly, after it has started a helper in its group that keeps this command's output
//             open, ignores SIGINT as the command's start gave it and goes at SIGTERM, or after 30 s
//   leaves-apart  as leaves, but the helper has closed this command's output and makes the file
//             MARK.left when it is terminated, and the command closes its own output half a second
//             before it goes, so that its caller has read the end of both streams when it reaps it
int child_interrupt(const std::string& mode, const std::string& mark) {
  ::alarm(30);
  std::cout << "started " << ::getpid() << ' ' << ::getpgrp() << ' ' << ::getppid() << ' ' << interrupt_disposition()
            << std::endl;
  const auto nap = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
  const auto count = +[](int) { child_interrupts = child_interrupts + 1; };
  if (mode == "leaves" || mode == "leaves-apart") {
    const pid_t helper = ::fork();
    if (helper < 0)
      return 5;
    if (helper == 0) {
      ::alarm(30);
      ::signal(SIGINT, SIG_IGN);
      if (mode == "leaves-apart") {
        static std::string left;
        left = mark + ".left";
        const auto noted = +[](int) {
          const int file = ::open(left.c_str(), O_WRONLY | O_CREAT, 0600);
          if (file >= 0)
            ::close(file);
          ::_exit(0);
        };
        handle(SIGTERM, noted);
        ::close(STDOUT_FILENO);
        ::close(STDERR_FILENO);
      }
      for (;;)
        ::pause();
    }
    handle(SIGINT, count);
  }
  if (mode == "late") {
    // What the start gave holds until here: the default ends this process at an interrupt, as it
    // ends a run that has claimed and has not reached its loop. The wait begins at the caller's
    // cancellation, so the first interrupt comes before the handler however busy the host is.
    while (!fs::exists(mark))
      nap(10);
    const auto ready = Clock::now() + std::chrono::milliseconds(1500);
    while (Clock::now() < ready)
      nap(10);
    handle(SIGINT, count);
    std::cout << "handler" << std::endl;
  } else if (mode == "orderly" || mode == "counts") {
    handle(SIGINT, count);
  } else if (mode != "leaves" && mode != "leaves-apart") {
    ::signal(SIGINT, SIG_IGN);
    if (mode == "stubborn")
      ::signal(SIGTERM, SIG_IGN);
    else
      handle(SIGTERM, +[](int) { child_terminated = 1; });
  }
  while (!child_interrupts && !child_terminated)
    nap(10);
  if (child_terminated) {
    std::cout << "terminated" << std::endl;
    return 143;
  }
  if (mode == "counts") {
    nap(2500);
    std::cout << "interrupts " << child_interrupts << std::endl;
  } else {
    nap(300);
  }
  std::cout << "released" << std::endl;
  if (mode == "leaves-apart") {
    ::close(STDOUT_FILENO);
    ::close(STDERR_FILENO);
    nap(500);
  }
  return 130;
}

// --child-arguments ARGUMENT...: its own name and each argument, a line each, in hexadecimal.
int child_arguments(int argc, char** argv) {
  const auto hex = [](const char* text) {
    std::string result;
    char digits[3];
    for (const char* byte = text; *byte; ++byte) {
      std::snprintf(digits, sizeof(digits), "%02x", static_cast<unsigned char>(*byte));
      result += digits;
    }
    return result.empty() ? std::string("-") : result;
  };
  std::cout << hex(argv[0]) << '\n';
  for (int index = 2; index < argc; ++index)
    std::cout << hex(argv[index]) << '\n';
  return 0;
}

// --child-variables NAME...: each named variable of the environment, "NAME=VALUE" with the value in
// hexadecimal, or "NAME unset".
int child_variables(int argc, char** argv) {
  for (int index = 2; index < argc; ++index) {
    const char* value = std::getenv(argv[index]);
    if (!value) {
      std::cout << argv[index] << " unset\n";
      continue;
    }
    std::cout << argv[index] << '=';
    char digits[3];
    for (const char* byte = value; *byte; ++byte) {
      std::snprintf(digits, sizeof(digits), "%02x", static_cast<unsigned char>(*byte));
      std::cout << digits;
    }
    std::cout << '\n';
  }
  return 0;
}

// --child-disposition: what SIGINT does to this process.
int child_disposition() {
  std::cout << interrupt_disposition() << '\n';
  return 0;
}

// --child-helpers: starts a helper before it has a handler for SIGINT and one behind it, and says what
// SIGINT does to each: "before DISPOSITION", "after DISPOSITION".
int child_helpers() {
  const auto helper = [](const char* when) {
    std::string said = "none";
    const int code = hm::run_command(
        {fs::read_symlink("/proc/self/exe").string(), "--child-disposition"},
        {},
        {},
        [&](const std::string&, const std::string& line) {
          if (!line.empty())
            said = line;
        });
    std::cout << when << ' ' << (code == 0 ? said : "failed") << std::endl;
  };
  helper("before");
  handle(SIGINT, +[](int) {});
  helper("after");
  return 0;
}

bool test_output_and_exit_code() {
  bool ok = true;
  const Run both = run(shell("printf 'one\\ntwo'; printf 'problem\\n' >&2; exit 42"));
  ok = expect(both.code == 42, "the tool's exit code is returned: " + describe(both)) && ok;
  ok = expect(both.out == Lines{"one", "two"}, "stdout lines, the last without a newline: " + describe(both)) && ok;
  ok = expect(both.err == Lines{"problem"}, "stderr lines reach the callback's first argument") && ok;
  const Run killed = run(shell("kill -KILL $$"));
  ok = expect(killed.code == -1, "a tool ended by a signal gives -1: " + describe(killed)) && ok;
  ok = expect(run({}).code == -1, "an empty command gives -1") && ok;
  return ok;
}

bool test_environment() {
  bool ok = true;
  Run given = run({"/usr/bin/env"}, {}, {}, {{"FIRST", "1"}, {"SECOND", "two words"}});
  std::sort(given.out.begin(), given.out.end());
  ok = expect(
           given.code == 0 && given.out == Lines{"FIRST=1", "SECOND=two words"},
           "the tool gets the given environment and nothing else: " + describe(given)) &&
      ok;
  const Run empty = run({"/usr/bin/env"}, {}, {}, {});
  ok = expect(empty.code == 0 && empty.out.empty(), "an empty environment stays empty: " + describe(empty)) && ok;
  return ok;
}

bool test_working_directory(const fs::path& scratch) {
  bool ok = true;
  const Run where = run({"/bin/pwd", "-P"}, {}, scratch.string());
  ok = expect(
           where.code == 0 && where.out == Lines{scratch.string()},
           "the tool runs in the working directory: " + describe(where)) &&
      ok;
  const fs::path tool = scratch / "tool";
  std::ofstream(tool) << "#!/bin/sh\necho relative\n";
  fs::permissions(tool, fs::perms::owner_all);
  const Run relative = run({"./tool"}, {}, scratch.string());
  ok = expect(
           relative.code == 0 && relative.out == Lines{"relative"},
           "a relative program is looked up in the working directory: " + describe(relative)) &&
      ok;
  return ok;
}

bool test_input(const fs::path& scratch) {
  bool ok = true;
  const fs::path file = scratch / "input.txt";
  std::ofstream(file) << "first\nsecond\n";
  const int input = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
  if (!expect(input >= 0, "cannot open the input fixture"))
    return false;
  const Run copied = run({"/bin/cat"}, {}, {}, kPath, input);
  ok = expect(
           copied.code == 0 && copied.out == Lines{"first", "second"},
           "a borrowed descriptor becomes the tool's standard input: " + describe(copied)) &&
      ok;
  ok = expect(::fcntl(input, F_GETFD) != -1, "the caller's descriptor stays open") && ok;

  // Standard input itself, marked close-on-exec: the tool still gets it.
  ::lseek(input, 0, SEEK_SET);
  const int saved = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
  ok = expect(::dup3(input, STDIN_FILENO, O_CLOEXEC) == STDIN_FILENO, "cannot replace standard input") && ok;
  const Run same = run({"/bin/cat"}, {}, {}, kPath, STDIN_FILENO);
  if (saved >= 0) {
    ::dup2(saved, STDIN_FILENO);
    ::close(saved);
  } else {
    ::close(STDIN_FILENO);
  }
  ok = expect(
           same.code == 0 && same.out == Lines{"first", "second"},
           "standard input passed as the input descriptor survives the exec: " + describe(same)) &&
      ok;

  // A number no descriptor has: the pipes run_command opens take the lowest free ones.
  const int unused = ::fcntl(input, F_DUPFD_CLOEXEC, 200);
  ::close(input);
  if (!expect(unused >= 0, "cannot reserve a descriptor number"))
    return false;
  ::close(unused);
  Run invalid;
  const std::string complaint = own_stderr([&] { invalid = run({"/bin/cat"}, {}, {}, kPath, unused); });
  ok = expect(
           invalid.code == 127 && invalid.out.empty() && invalid.err.empty() && complaint == "dup2 stdin failed\n",
           "an invalid input descriptor: exit 127 and one line on this process's standard error: " + describe(invalid) +
               " stderr[" + complaint + "]") &&
      ok;
  return ok;
}

// A tool that cannot be started reads to the caller as a tool that exited 127
// after one line on its standard error.
bool test_failing_exec(const fs::path& scratch) {
  bool ok = true;
  const auto failed = [](const Run& result) {
    return result.code == 127 && result.out.empty() && result.err == Lines{"execve failed"};
  };
  const std::string missing = (scratch / "no-such-tool").string();
  for (const bool cancellable : {false, true}) {
    Run result;
    const std::string complaint =
        own_stderr([&] { result = run({missing, "argument"}, cancellable ? never : std::function<bool()>()); });
    ok = expect(
             failed(result) && complaint.empty(),
             std::string("a missing executable, ") + (cancellable ? "cancellable: " : "not cancellable: ") +
                 describe(result) + " stderr[" + complaint + "]") &&
        ok;
  }
  const fs::path plain = scratch / "not-executable";
  std::ofstream(plain) << "#!/bin/sh\necho ran\n";
  fs::permissions(plain, fs::perms::owner_read | fs::perms::owner_write);
  const Run denied = run({plain.string()});
  ok = expect(failed(denied), "a file without execute permission: " + describe(denied)) && ok;
  const Run directory = run({scratch.string()});
  ok = expect(failed(directory), "a directory as the program: " + describe(directory)) && ok;
  // No interpreter line and not a binary: execve() refuses it, and no shell is tried instead.
  const fs::path text = scratch / "no-interpreter";
  std::ofstream(text) << "echo ran\n";
  fs::permissions(text, fs::perms::owner_all);
  const Run unrecognized = run({text.string()});
  ok = expect(failed(unrecognized), "an executable text file without an interpreter line: " + describe(unrecognized)) &&
      ok;
  // A name without a slash is a file of the working directory: PATH, which has a `true`, is not searched.
  const Run bare = run({"true"}, {}, scratch.string());
  ok = expect(failed(bare), "a program name without a slash is not looked for in PATH: " + describe(bare)) && ok;
  return ok;
}

// The one failure that is not a child's: no process could be made. -1, nothing
// for the callback, and the reason on this process's own standard error.
bool test_no_process() {
  rlimit saved{};
  if (!expect(::getrlimit(RLIMIT_NPROC, &saved) == 0, "cannot read the process limit"))
    return false;
  rlimit none = saved;
  none.rlim_cur = 0;
  bool ok = true;
  for (const bool cancellable : {false, true}) {
    if (!expect(::setrlimit(RLIMIT_NPROC, &none) == 0, "cannot lower the process limit"))
      return false;
    Run result;
    const std::string complaint =
        own_stderr([&] { result = run({"/bin/true"}, cancellable ? never : std::function<bool()>()); });
    ::setrlimit(RLIMIT_NPROC, &saved);
    if (result.code == 0) {
      std::cerr << "note: this process may exceed its process limit (root, or a capability); "
                   "the case of a process that cannot be made proves nothing here\n";
      return ok;
    }
    ok = expect(
             result.code == -1 && result.out.empty() && result.err.empty() && complaint.rfind("posix_spawn: ", 0) == 0,
             std::string("no process can be made, ") + (cancellable ? "cancellable: " : "not cancellable: ") +
                 describe(result) + " stderr[" + complaint + "]") &&
        ok;
  }
  return ok;
}

// A working directory that cannot be entered: exit 127, nothing for the
// callback, and one line on this process's own standard error.
bool test_failing_directory(const fs::path& scratch) {
  bool ok = true;
  const fs::path file = scratch / "a-file";
  std::ofstream(file) << "not a directory\n";
  const fs::path closed = scratch / "closed";
  fs::create_directory(closed);
  fs::permissions(closed, fs::perms::none);
  struct Case {
    const char* name;
    std::string program;
    std::string directory;
  };
  std::vector<Case> cases{
      {"a missing working directory", "/bin/true", (scratch / "no-such-directory").string()},
      {"a file as the working directory", "/bin/true", file.string()},
      {"a missing working directory and a missing program",
       (scratch / "no-such-tool").string(),
       (scratch / "no-such-directory").string()},
  };
  // Root enters a directory whatever its mode says.
  if (::geteuid() != 0)
    cases.push_back({"a working directory without search permission", "/bin/true", closed.string()});
  for (const Case& item : cases)
    for (const bool cancellable : {false, true}) {
      Run result;
      const std::string complaint = own_stderr(
          [&] { result = run({item.program}, cancellable ? never : std::function<bool()>(), item.directory); });
      ok = expect(
               result.code == 127 && result.out.empty() && result.err.empty() && complaint == "chdir failed\n",
               std::string(item.name) + (cancellable ? ", cancellable: " : ", not cancellable: ") + describe(result) +
                   " stderr[" + complaint + "]") &&
          ok;
    }
  fs::permissions(closed, fs::perms::owner_all);
  return ok;
}

// The tool gets its three standard streams and whatever this process leaves
// inheritable, and none of the descriptors the call itself opens.
bool test_descriptors(const fs::path& scratch) {
  bool ok = true;
  const fs::path file = scratch / "descriptor.txt";
  std::ofstream(file) << "x\n";
  const int inheritable = ::open(file.c_str(), O_RDONLY);
  const int private_one = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
  const int input = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
  if (!expect(inheritable >= 0 && private_one >= 0 && input >= 0, "cannot open the descriptor fixtures"))
    return false;
  std::set<int> inherited;
  for (const int descriptor : open_descriptors()) {
    const int flags = ::fcntl(descriptor, F_GETFD);
    if (flags != -1 && !(flags & FD_CLOEXEC))
      inherited.insert(descriptor);
  }
  ok = expect(inherited.count(inheritable) == 1 && inherited.count(private_one) == 0, "the fixtures are as opened") &&
      ok;
  for (const bool cancellable : {false, true})
    for (const bool with_input : {false, true}) {
      std::set<int> expected = inherited;
      expected.insert({STDOUT_FILENO, STDERR_FILENO});
      if (with_input)
        expected.insert(STDIN_FILENO);
      const Run listed =
          run({self(), "--child-descriptors"},
              cancellable ? never : std::function<bool()>(),
              {},
              kPath,
              with_input ? input : -1);
      std::set<int> seen;
      for (const auto& line : listed.out)
        seen.insert(std::atoi(line.c_str()));
      std::string difference;
      for (const int descriptor : seen)
        if (!expected.count(descriptor))
          difference += " +" + std::to_string(descriptor);
      for (const int descriptor : expected)
        if (!seen.count(descriptor))
          difference += " -" + std::to_string(descriptor);
      ok = expect(
               listed.code == 0 && difference.empty(),
               std::string("the tool's descriptors") + (cancellable ? ", cancellable" : ", not cancellable") +
                   (with_input ? ", with input:" : ", without input:") + difference + " " + describe(listed)) &&
          ok;
    }
  ::close(inheritable);
  ::close(private_one);
  ::close(input);
  return ok;
}

// A cancellable tool leads a process group of its own, which is what a
// cancellation signals. Any other tool stays in the caller's group.
bool test_process_group() {
  bool ok = true;
  const auto ids = [](const Run& result) {
    long pid = -1, group = -2;
    if (result.out.size() == 1)
      std::sscanf(result.out.front().c_str(), "%ld %ld", &pid, &group);
    return std::pair<long, long>(pid, group);
  };
  const Run plain = run({self(), "--child-group"});
  ok = expect(
           plain.code == 0 && ids(plain).second == ::getpgrp(),
           "a tool without a cancellation callback stays in the caller's process group: " + describe(plain)) &&
      ok;
  const Run cancellable = run({self(), "--child-group"}, never);
  ok = expect(
           cancellable.code == 0 && ids(cancellable).first > 0 && ids(cancellable).first == ids(cancellable).second,
           "a cancellable tool leads its own process group: " + describe(cancellable)) &&
      ok;
  return ok;
}

// More than a pipe holds, on both streams at once. The writers end by
// themselves: nothing here depends on SIGPIPE, which a caller may have ignored.
bool test_large_output() {
  bool ok = true;
  const size_t count = 200000;
  for (const bool cancellable : {false, true}) {
    const Run result =
        run(shell("seq 200000 | sed 's/.*/out/' & seq 200000 | sed 's/.*/err/' >&2; wait"),
            cancellable ? never : std::function<bool()>());
    const bool complete = result.code == 0 && result.out.size() == count && result.err.size() == count &&
        std::all_of(result.out.begin(), result.out.end(), [](const std::string& line) { return line == "out"; }) &&
        std::all_of(result.err.begin(), result.err.end(), [](const std::string& line) { return line == "err"; });
    ok = expect(
             complete,
             std::string("800 kB on each stream arrives whole, ") + (cancellable ? "cancellable" : "not cancellable") +
                 ": code " + std::to_string(result.code) + ", " + std::to_string(result.out.size()) + " and " +
                 std::to_string(result.err.size()) + " lines") &&
        ok;
  }
  return ok;
}

// The call returns when the tool exits, not at the next cancellation tick.
// This tool leaves an unfinished line on each stream, closes both and waits to
// be told to exit. An unfinished line reaches the callback when its stream
// ends, so once both are here the call has nothing but the tool's exit left
// to wait for, and the next time it asks, the callback tells the tool to go.
// A wait in 100 ms ticks alone sleeps a whole tick after asking before it
// looks for the exit, and a loop that does not end with the tool sleeps one
// more after finding it: neither returns within 100 ms of the telling,
// whatever the load. Load can only delay the return, so one call in time is
// enough.
bool test_exit_is_noticed() {
  const int probe = static_cast<int>(::syscall(SYS_pidfd_open, ::getpid(), 0));
  if (probe < 0) {
    std::cerr << "note: this kernel gives no pidfd (" << std::strerror(errno)
              << "); a tool's exit is found at the next cancellation tick and the case proves nothing here\n";
    return true;
  }
  ::close(probe);
  double best = 1e9;
  for (int attempt = 0; attempt < 30 && best >= 80.0; ++attempt) {
    int control[2];
    if (!expect(::pipe2(control, O_CLOEXEC) == 0, "cannot make the pipe that tells the tool to exit"))
      return false;
    bool told = false;
    Clock::time_point told_at;
    const Run result = run_cancelled(
        {self(), "--child-quiet-exit"},
        [&](const Run& so_far) {
          return std::function<bool()>([&] {
            if (!told && !so_far.out.empty() && !so_far.err.empty()) {
              told = true;
              told_at = Clock::now();
              ::close(control[1]);
            }
            return false;
          });
        },
        control[0]);
    const double ms = told ? milliseconds_since(told_at) : -1.0;
    ::close(control[0]);
    if (!told)
      ::close(control[1]);
    if (!expect(
            result.code == 3 && told,
            "a tool that closes its streams and exits with 3 when it is told to: " + describe(result)))
      return false;
    best = std::min(best, ms);
  }
  return expect(
      best < 80.0,
      "a tool's exit is noticed when it happens: the best of 30 calls returned " + std::to_string(best) +
          " ms after the tool was told to exit");
}

// A tool that closes both streams and keeps running is waited for, and can be cancelled.
bool test_closed_streams() {
  bool ok = true;
  for (const bool cancellable : {false, true}) {
    const Run result = run(shell("exec >&- 2>&-; sleep 0.3; exit 7"), cancellable ? never : std::function<bool()>());
    ok = expect(
             result.code == 7 && result.ms >= 300.0,
             std::string("a tool that closed its streams is waited for, ") +
                 (cancellable ? "cancellable: " : "not cancellable: ") + describe(result)) &&
        ok;
  }
  const auto start = Clock::now();
  const Run stopped = run(shell("exec >&- 2>&-; sleep 20"), [start] { return milliseconds_since(start) >= 100.0; });
  ok = expect(
           stopped.code == -1 && stopped.ms < 10000.0,
           "a tool that closed its streams can be cancelled: " + describe(stopped)) &&
      ok;
  return ok;
}

// The tool has exited and something it started still holds the streams: the
// call reads them to their end, and a cancellation reaches what holds them.
bool test_grandchild_holds_streams() {
  bool ok = true;
  for (const bool cancellable : {false, true}) {
    const Run result = run(shell("(sleep 0.3; echo late) & exit 5"), cancellable ? never : std::function<bool()>());
    ok = expect(
             result.code == 5 && result.out == Lines{"late"} && result.ms >= 300.0,
             std::string("output written after the tool exited is kept, ") +
                 (cancellable ? "cancellable: " : "not cancellable: ") + describe(result)) &&
        ok;
  }
  // The shell has exited long before the cancellation; its exit code stands.
  const Run stopped = run_cancelled(shell("sleep 20 & echo $!; exit 0"), [](const Run& result) {
    return after_first_line(result, std::chrono::milliseconds(200));
  });
  const pid_t holder = pid_from(stopped.out);
  ok = expect(
           stopped.code == 0 && holder > 0 && stopped.ms < 10000.0,
           "a cancellation ends a call that only waits for inherited streams: " + describe(stopped)) &&
      ok;
  ok = expect(holder > 0 && eventually_gone(holder), "the process holding the streams was ended") && ok;
  return ok;
}

// Cancellation signals the tool's whole process group: SIGTERM, and SIGKILL
// 500 ms later for whatever is left. A caller's time limit is a cancellation.
bool test_cancellation() {
  bool ok = true;
  const Run stopped = run_cancelled(shell("sleep 20 & echo $!; wait"), [](const Run& result) {
    return after_first_line(result, std::chrono::milliseconds(50));
  });
  const pid_t helper = pid_from(stopped.out);
  ok = expect(
           stopped.code == -1 && helper > 0 && stopped.ms < 10000.0,
           "cancelling a tool that waits for a helper: " + describe(stopped)) &&
      ok;
  ok = expect(helper > 0 && eventually_gone(helper), "cancellation ended the helper the tool started") && ok;

  // The first signal is the one a process can handle, and the whole group gets it: this tool and
  // its helper each say so and end their own way. The helper's first line is its process, printed
  // once it handles the signal.
  Run asked = run_cancelled(
      shell(
          "trap 'echo tool-term; exit 9' TERM; "
          "sh -c 'trap \"echo helper-term; exit 0\" TERM; echo $$; sleep 20 & wait' & wait"),
      [](const Run& result) { return after_first_line(result, std::chrono::milliseconds(50)); });
  const pid_t asked_helper = pid_from(asked.out);
  if (!asked.out.empty())
    std::sort(asked.out.begin() + 1, asked.out.end());
  ok = expect(
           asked.code == 9 && asked_helper > 0 && asked.out.size() == 3 && asked.out[1] == "helper-term" &&
               asked.out[2] == "tool-term",
           "a cancelled tool and its helper get SIGTERM, and the tool's own exit code stands: " + describe(asked)) &&
      ok;
  ok = expect(asked_helper > 0 && eventually_gone(asked_helper), "the helper that handled SIGTERM has ended") && ok;

  Clock::time_point requested;
  bool cancelled = false;
  Run stubborn;
  stubborn.code = hm::run_command(
      shell("trap '' TERM; sleep 20 & echo $!; wait"),
      {},
      kPath,
      [&](const std::string&, const std::string& output) {
        if (!output.empty())
          stubborn.out.push_back(output);
      },
      [&] {
        if (!cancelled && !stubborn.out.empty()) {
          cancelled = true;
          requested = Clock::now();
        }
        return cancelled;
      });
  stubborn.ms = cancelled ? milliseconds_since(requested) : -1.0;
  const pid_t ignoring = pid_from(stubborn.out);
  ok = expect(
           stubborn.code == -1 && ignoring > 0 && stubborn.ms >= 500.0 && stubborn.ms < 3000.0,
           "a group that ignores SIGTERM is killed 500 ms after the cancellation: " + describe(stubborn)) &&
      ok;
  ok = expect(ignoring > 0 && eventually_gone(ignoring), "the kill reached the helper that ignored SIGTERM") && ok;

  // A quiet tool is waited for in 100 ms ticks, and the callback is asked at each.
  int asked_in_time = 0;
  const auto start = Clock::now();
  const Run limited = run({"/bin/sleep", "20"}, [&] {
    const bool over = milliseconds_since(start) >= 500.0;
    asked_in_time += !over;
    return over;
  });
  ok = expect(
           limited.code == -1 && limited.ms >= 490.0 && limited.ms < 10000.0,
           "a time limit in the cancellation callback ends a quiet tool: " + describe(limited)) &&
      ok;
  ok = expect(
           asked_in_time >= 3,
           "the callback is asked while the tool is quiet: " + std::to_string(asked_in_time) +
               " times in the 500 ms before the limit") &&
      ok;
  return ok;
}

// A command that needs longer than a tool's half second to end a cancellation gets the time its
// caller names. It ends its own way, the call returns when it has, and only a group that is still
// there after that time is killed.
bool test_kill_delay() {
  bool ok = true;
  // After SIGTERM this command takes 2.5 s, then says so and exits 7.
  const auto slow = shell("trap 'sleep 2.5; echo released; exit 7' TERM; echo ready; while :; do sleep 0.05; done");
  const auto cancelled_run = [](const std::vector<std::string>& command, std::chrono::milliseconds kill_after) {
    Run result;
    bool cancelled = false;
    Clock::time_point requested;
    const auto output = [&](const std::string&, const std::string& line) {
      if (!line.empty())
        result.out.push_back(line);
    };
    const auto is_cancelled = [&] {
      if (!cancelled && !result.out.empty()) {
        cancelled = true;
        requested = Clock::now();
      }
      return cancelled;
    };
    result.code = kill_after.count() ? hm::run_command(command, {}, kPath, output, is_cancelled, kill_after)
                                     : hm::run_command(command, {}, kPath, output, is_cancelled);
    result.ms = cancelled ? milliseconds_since(requested) : -1.0;
    return result;
  };
  const Run killed = cancelled_run(slow, std::chrono::milliseconds(0));
  ok = expect(
           killed.code == -1 && killed.out == Lines{"ready"} && killed.ms >= 500.0 && killed.ms < 2500.0,
           "a command that needs 2.5 s is killed by the call that gives a tool half a second: " + describe(killed)) &&
      ok;
  const Run patient = cancelled_run(slow, std::chrono::milliseconds(10000));
  ok =
      expect(
          patient.code == 7 && patient.out == Lines{"ready", "released"} && patient.ms >= 2500.0 && patient.ms < 9000.0,
          "the same command ends its own way when the caller gives it ten seconds, and the call returns then: " +
              describe(patient)) &&
      ok;
  const Run stubborn = cancelled_run(shell("trap '' TERM; sleep 20 & echo $!; wait"), std::chrono::milliseconds(1500));
  const pid_t ignoring = pid_from(stubborn.out);
  ok =
      expect(
          stubborn.code == -1 && ignoring > 0 && stubborn.ms >= 1500.0 && stubborn.ms < 5000.0,
          "a group that ignores SIGTERM is killed after the time the caller gave, not before: " + describe(stubborn)) &&
      ok;
  ok = expect(ignoring > 0 && eventually_gone(ignoring), "that kill reached the helper that ignored SIGTERM") && ok;
  return ok;
}

// A command that ends an interrupt in order and dies of a termination with what it holds is first
// asked by an interrupt, for the time its caller names. It is started with the interrupt ignored and
// the interrupt is repeated, so that one that comes before the command has its handler is lost and a
// later one is taken. A caller that names no such time starts and cancels its command as before.
bool test_interrupt_first(const fs::path& scratch) {
  using std::chrono::milliseconds;
  bool ok = true;
  // One run of a command, cancelled once it has said how it was started. What it took is counted
  // from the cancellation, which also makes the file `mark`, for a command that waits for it.
  const fs::path mark = scratch / "cancelled";
  const auto cancelled_command =
      [&mark](const std::vector<std::string>& command, milliseconds kill_after, milliseconds interrupt_for) {
        Run result;
        bool cancelled = false;
        Clock::time_point requested;
        fs::remove(mark);
        result.code = hm::run_command(
            command,
            {},
            kPath,
            [&](const std::string&, const std::string& line) {
              if (!line.empty())
                result.out.push_back(line);
            },
            [&] {
              if (!cancelled && !result.out.empty()) {
                cancelled = true;
                requested = Clock::now();
                std::ofstream(mark) << "cancelled\n";
              }
              return cancelled;
            },
            kill_after,
            interrupt_for);
        result.ms = cancelled ? milliseconds_since(requested) : -1.0;
        return result;
      };
  // This binary as the command, in one of the modes of --child-interrupt.
  const auto cancelled_run = [&](const std::string& mode, milliseconds kill_after, milliseconds interrupt_for) {
    return cancelled_command({self(), "--child-interrupt", mode, mark.string()}, kill_after, interrupt_for);
  };
  const auto has = [](const Run& result, const std::string& line) {
    return std::find(result.out.begin(), result.out.end(), line) != result.out.end();
  };
  // "started PID GROUP PARENT DISPOSITION"
  struct Started {
    long pid = -1, group = -2, parent = -3;
    std::string disposition;
  };
  const auto started = [](const Run& result) {
    Started value;
    char disposition[16] = "";
    if (!result.out.empty())
      std::sscanf(
          result.out.front().c_str(), "started %ld %ld %ld %15s", &value.pid, &value.group, &value.parent, disposition);
    value.disposition = disposition;
    return value;
  };
  const milliseconds ten_seconds(10000);

  // It ends in order at the interrupt: its own exit code, and the call returns when it has ended.
  const Run orderly = cancelled_run("orderly", ten_seconds, ten_seconds);
  ok = expect(
           orderly.code == 130 && has(orderly, "released") && orderly.ms >= 300.0 && orderly.ms < 5000.0,
           "a command that ends an interrupt in order is asked by one and ends its own way: " + describe(orderly)) &&
      ok;
  // The shell that ignored the interrupt became the command: it is this process's own child and leads
  // the group the cancellation signals.
  const Started first = started(orderly);
  ok = expect(
           first.pid > 0 && first.pid == first.group && first.parent == ::getpid() && first.disposition == "ignored",
           "that command is the process that was started, in its own group, with the interrupt ignored: " +
               describe(orderly)) &&
      ok;
  // The caller that names no time for an interrupt: the command has the default, as before, and is
  // asked by a termination, for which this one has no handler.
  const Run plain = cancelled_run("orderly", ten_seconds, milliseconds(0));
  const Started plainly = started(plain);
  ok = expect(
           plain.code == -1 && !has(plain, "released") && plainly.disposition == "default" &&
               plainly.pid == plainly.group && plainly.parent == ::getpid() && plain.ms < 5000.0,
           "without a time for an interrupt the command is started as before and asked by a termination: " +
               describe(plain)) &&
      ok;

  // No handler yet when the first interrupt comes: it is lost, and a later one is taken.
  const Run late = cancelled_run("late", ten_seconds, ten_seconds);
  ok = expect(
           late.code == 130 && has(late, "handler") && has(late, "released") && late.ms >= 1000.0 && late.ms < 8000.0,
           "an interrupt that comes before the command has its handler does not end it, and a repeat is taken: " +
               describe(late)) &&
      ok;
  // The interrupt is repeated, about once a second, to a command that has not ended.
  const Run counts = cancelled_run("counts", ten_seconds, ten_seconds);
  int interrupts = -1;
  for (const auto& line : counts.out)
    std::sscanf(line.c_str(), "interrupts %d", &interrupts);
  ok = expect(
           counts.code == 130 && interrupts >= 2 && interrupts <= 4,
           "the interrupt is repeated about once a second while the command goes on: " + describe(counts)) &&
      ok;

  // It ignores the interrupt: the termination comes when the interrupt's time is over, not before.
  const Run deaf = cancelled_run("deaf", ten_seconds, milliseconds(1500));
  ok = expect(
           deaf.code == 143 && has(deaf, "terminated") && deaf.ms >= 1500.0 && deaf.ms < 8000.0,
           "a command that ignores the interrupt is asked by a termination after the interrupt's time: " +
               describe(deaf)) &&
      ok;
  // It ignores both: killed when both times are over.
  const Run stubborn = cancelled_run("stubborn", milliseconds(1500), milliseconds(1000));
  ok = expect(
           stubborn.code == -1 && stubborn.ms >= 2500.0 && stubborn.ms < 9000.0,
           "a command that ignores both is killed after the interrupt's time and the termination's: " +
               describe(stubborn)) &&
      ok;

  // The interrupt goes to the command's group. A wrapper that starts the program which holds something
  // and waits for it ignores the interrupt, as it was started; the program takes it.
  const Run wrapped = cancelled_command(
      {"/bin/sh", "-c", "\"$0\" --child-interrupt orderly; exit $?", self()}, ten_seconds, ten_seconds);
  ok = expect(
           wrapped.code == 130 && has(wrapped, "released") && wrapped.ms >= 300.0 && wrapped.ms < 5000.0,
           "the interrupt goes to the command's whole group, so a program that a wrapper started takes it: " +
               describe(wrapped)) &&
      ok;

  // It ends in order and leaves a helper in its group that ignores the interrupt and keeps the output
  // open. The interrupt's time is the command's: what it left is terminated at once.
  const Run leaves = cancelled_run("leaves", ten_seconds, ten_seconds);
  ok = expect(
           leaves.code == 130 && has(leaves, "released") && leaves.ms >= 300.0 && leaves.ms < 5000.0,
           "what a command that ended in order left in its group is terminated at once: " + describe(leaves)) &&
      ok;
  // The same with a helper that holds neither of the command's streams, which have both ended when
  // the command is reaped: that is another way out of the caller's wait, and what the command left is
  // terminated there too, as the termination at the cancellation reached it before there was an
  // interrupt's time. The helper makes a file when it is terminated; left alone it goes after 30 s
  // and makes none.
  const fs::path left = mark.string() + ".left";
  fs::remove(left);
  const Run apart = cancelled_run("leaves-apart", ten_seconds, ten_seconds);
  const auto looked = Clock::now();
  while (!fs::exists(left) && milliseconds_since(looked) < 5000.0)
    std::this_thread::sleep_for(milliseconds(10));
  ok = expect(
           apart.code == 130 && has(apart, "released") && fs::exists(left),
           "what a command that ended in order left in its group is terminated though it holds none of the "
           "command's output: " +
               describe(apart)) &&
      ok;

  // The shell reads none of the arguments: each arrives as it was given.
  const std::vector<std::string> odd{
      "with a space",
      "a \"double\" quote",
      "it's single",
      "two\nlines",
      "-leading-dash",
      "--",
      "",
      "$HOME",
      "back\\slash",
      "*",
      "semi;colon",
      "tab\there",
      "`date`",
      "$(id)"};
  const auto echoed = [&](milliseconds interrupt_for) {
    std::vector<std::string> command{self(), "--child-arguments"};
    command.insert(command.end(), odd.begin(), odd.end());
    Run result;
    result.code = hm::run_command(
        command,
        {},
        kPath,
        [&](const std::string&, const std::string& line) { result.out.push_back(line); },
        never,
        ten_seconds,
        interrupt_for);
    return result;
  };
  const auto hex = [](const std::string& text) {
    std::string result;
    char digits[3];
    for (const unsigned char byte : text) {
      std::snprintf(digits, sizeof(digits), "%02x", byte);
      result += digits;
    }
    return result.empty() ? std::string("-") : result;
  };
  Lines expected{hex(self())};
  for (const auto& argument : odd)
    expected.push_back(hex(argument));
  const Run through_shell = echoed(ten_seconds);
  const Run direct = echoed(milliseconds(0));
  ok = expect(
           through_shell.code == 0 && through_shell.out == expected,
           "the arguments of a command that is asked by an interrupt arrive unquoted and unsplit: " +
               describe(through_shell)) &&
      ok;
  ok = expect(direct.code == 0 && direct.out == expected, "as they do without: " + describe(direct)) && ok;

  // Nor does the shell read these four variables: each arrives with the value it was given, whatever
  // its text, and one that was not given stays unset. (No row gives a variable that is the shell's
  // own: dash sets PWD and, where the environment names them, IFS, OPTIND and PPID. Nor one whose name
  // is no shell's, as an exported bash function's, which dash leaves out and bash keeps.)
  const Environment given{
      {"PATH", "/usr/bin:/bin"}, {"PLAIN", "1"}, {"EMPTY", ""}, {"ODD", "it's \"two\"\nlines $HOME `id` *; #"}};
  const auto variables = [&](milliseconds interrupt_for) {
    Run result;
    result.code = hm::run_command(
        {self(), "--child-variables", "PLAIN", "EMPTY", "ODD", "ABSENT"},
        {},
        given,
        [&](const std::string&, const std::string& line) { result.out.push_back(line); },
        never,
        ten_seconds,
        interrupt_for);
    return result;
  };
  const Lines arrived{"PLAIN=" + hex("1"), "EMPTY=", "ODD=" + hex(given.at("ODD")), "ABSENT unset"};
  const Run shell_variables = variables(ten_seconds);
  const Run direct_variables = variables(milliseconds(0));
  ok = expect(
           shell_variables.code == 0 && shell_variables.out == arrived,
           "the environment of a command that is asked by an interrupt arrives as it was given: " +
               describe(shell_variables)) &&
      ok;
  ok = expect(
           direct_variables.code == 0 && direct_variables.out == arrived,
           "as it does without: " + describe(direct_variables)) &&
      ok;

  // What the command starts before it has a handler of its own inherits the ignored interrupt, and
  // what it starts behind one has the default again.
  Run helpers;
  helpers.code = hm::run_command(
      {self(), "--child-helpers"},
      {},
      kPath,
      [&](const std::string&, const std::string& line) { helpers.out.push_back(line); },
      never,
      ten_seconds,
      ten_seconds);
  ok = expect(
           helpers.code == 0 && helpers.out == Lines{"before ignored", "after default"},
           "a helper started before the command's handler ignores the interrupt, one started behind it does not: " +
               describe(helpers)) &&
      ok;

  // The shell that is to start the command cannot be started: one argument of eight mebibytes, which
  // is longer than the kernel takes for one string with pages of 4 KiB and of 64 KiB (32 pages). The
  // line of the failed start names the shell. That the command is not then started without the shell
  // is not held here: such a start would carry the same argument and be refused the same way. It is
  // read from run(), which returns where its one spawn fails.
  for (const bool interrupted : {true, false}) {
    Run refused;
    const std::string complaint = own_stderr([&] {
      refused.code = hm::run_command(
          {"/bin/true", std::string(8 * 1024 * 1024, 'x')},
          scratch.string(),
          kPath,
          [&](const std::string& error, const std::string& line) {
            if (!line.empty())
              refused.out.push_back(line);
            if (!error.empty())
              refused.err.push_back(error);
          },
          never,
          ten_seconds,
          interrupted ? ten_seconds : std::chrono::milliseconds(0));
    });
    ok = expect(
             refused.code == 127 && refused.out.empty() &&
                 refused.err == Lines{interrupted ? "execve failed: /bin/sh" : "execve failed"} && complaint.empty(),
             std::string("a start the kernel refuses, ") +
                 (interrupted ? "asked by an interrupt first: the line of the failed start names the shell: "
                              : "asked by a termination: ") +
                 describe(refused) + " stderr[" + complaint + "]") &&
        ok;
  }

  // A name without a slash is a file of the working directory here too, and PATH is not searched.
  const fs::path tool = scratch / "tool";
  std::ofstream(tool) << "#!/bin/sh\necho \"ran as $0\"\n";
  fs::permissions(tool, fs::perms::owner_all);
  const auto named = [&](const std::string& name, milliseconds interrupt_for = milliseconds(10000)) {
    Run result;
    result.code = hm::run_command(
        {name},
        scratch.string(),
        kPath,
        [&](const std::string& error, const std::string& line) {
          if (!line.empty())
            result.out.push_back(line);
          if (!error.empty())
            result.err.push_back(error);
        },
        never,
        ten_seconds,
        interrupt_for);
    return result;
  };
  const Run local = named("tool");
  ok = expect(
           local.code == 0 && local.out == Lines{"ran as ./tool"},
           "a name without a slash is the working directory's file: " + describe(local)) &&
      ok;
  // The start without the shell runs the same file: posix_spawn() searches no PATH either.
  const Run spawned = named("tool", milliseconds(0));
  ok = expect(
           spawned.code == 0 && spawned.out == Lines{"ran as tool"},
           "as it is without a time for an interrupt, where no shell starts it: " + describe(spawned)) &&
      ok;
  const Run bare = named("true");
  ok = expect(
           (bare.code == 126 || bare.code == 127) && bare.out.empty() && !bare.err.empty(),
           "and is not looked for in PATH, which has a `true`: the shell says that it cannot run it: " +
               describe(bare)) &&
      ok;
  // An executable text file with no interpreter line, which execve() refuses and no shell is tried
  // for without a time for an interrupt: the shell that starts the command runs it as a script.
  const fs::path script = scratch / "no-line";
  std::ofstream(script) << "echo \"run by the shell\"\n";
  fs::permissions(script, fs::perms::owner_all);
  const Run scripted = named(script.string());
  ok = expect(
           scripted.code == 0 && scripted.out == Lines{"run by the shell"},
           "an executable text file without an interpreter line is run by the shell as a script: " +
               describe(scripted)) &&
      ok;
  // A name that begins with a dash is no option of the shell's `exec`, with a slash in it or without.
  fs::copy_file(tool, scratch / "-tool");
  fs::create_directories(scratch / "-odd place");
  fs::copy_file(tool, scratch / "-odd place" / "tool");
  const Run dashed = named("-tool");
  ok = expect(
           dashed.code == 0 && dashed.out == Lines{"ran as ./-tool"},
           "a name that begins with a dash is the working directory's file: " + describe(dashed)) &&
      ok;
  const Run below = named("-odd place/tool");
  ok = expect(
           below.code == 0 && below.out == Lines{"ran as ./-odd place/tool"},
           "and so is one below a directory whose name begins with a dash: " + describe(below)) &&
      ok;
  return ok;
}

// Calls from several threads at once keep their own output and exit code.
bool test_concurrent_callers() {
  std::atomic<int> failures{0};
  std::vector<std::thread> callers;
  for (int caller = 0; caller < 8; ++caller)
    callers.emplace_back([caller, &failures] {
      for (int index = 0; index < 20; ++index) {
        const std::string token = "caller-" + std::to_string(caller) + "-" + std::to_string(index);
        const Run result =
            run(shell("echo " + token + "; echo " + token + " >&2; exit " + std::to_string(index % 5)),
                caller % 2 ? never : std::function<bool()>());
        if (result.code != index % 5 || result.out != Lines{token} || result.err != Lines{token})
          ++failures;
      }
    });
  for (auto& caller : callers)
    caller.join();
  return expect(failures == 0, std::to_string(failures) + " of 160 concurrent calls lost their output or exit code");
}

// fork() runs the handlers registered with pthread_atfork(); a start that
// does not copy the caller's address space runs none.
std::atomic<int> fork_handlers{0};

void count_fork_handler() {
  ++fork_handlers;
}

std::string first_line(const char* path) {
  std::ifstream file(path);
  std::string line;
  std::getline(file, line);
  return line;
}

// --benchmark [--resident-mb=N] [--calls=N] [TOOL [ARGUMENT...]]
//
// Milliseconds per call of run_command around a tool that does nothing, with
// and without a cancellation callback. --resident-mb makes this process hold
// that much touched memory in 4 KiB pages first, which is what a fork() pays
// for. Nothing is asserted: compare two builds, at a low load.
int benchmark(int argc, char** argv) {
  size_t resident_mb = 0;
  int calls = 50;
  std::vector<std::string> tool;
  for (int index = 2; index < argc; ++index) {
    const std::string argument = argv[index];
    if (tool.empty() && argument.rfind("--resident-mb=", 0) == 0)
      resident_mb = std::strtoull(argument.c_str() + 14, nullptr, 10);
    else if (tool.empty() && argument.rfind("--calls=", 0) == 0)
      calls = std::max(1, std::atoi(argument.c_str() + 8));
    else
      tool.push_back(argument);
  }
  if (tool.empty())
    tool = {"/bin/true"};
  if (resident_mb != 0) {
    const size_t size = resident_mb << 20;
    void* ballast = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ballast == MAP_FAILED) {
      std::cerr << "cannot map " << resident_mb << " MB: " << std::strerror(errno) << '\n';
      return 1;
    }
    ::madvise(ballast, size, MADV_NOHUGEPAGE);
    std::memset(ballast, 1, size);
  }
  Environment environment;
  for (char** entry = environ; entry && *entry; ++entry) {
    const std::string item(*entry);
    const size_t separator = item.find('=');
    if (separator != std::string::npos)
      environment[item.substr(0, separator)] = item.substr(separator + 1);
  }
  environment["LC_ALL"] = "C";
  std::string resident = "unknown";
  std::ifstream status("/proc/self/status");
  for (std::string line; std::getline(status, line);)
    if (line.rfind("VmRSS:", 0) == 0)
      resident = line.substr(line.find_first_not_of(" \t", 6));
  std::cout << "run_command benchmark: tool=" << tool.front() << " calls=" << calls << " resident=" << resident
            << " load=" << first_line("/proc/loadavg") << '\n';
  for (const bool cancellable : {false, true}) {
    std::vector<double> ms;
    int failures = 0;
    for (int call = 0; call < calls; ++call) {
      const auto start = Clock::now();
      const int code = hm::run_command(
          tool,
          {},
          environment,
          [](const std::string&, const std::string&) {},
          cancellable ? never : std::function<bool()>());
      ms.push_back(milliseconds_since(start));
      failures += code != 0;
    }
    std::sort(ms.begin(), ms.end());
    std::printf(
        "  %-28s min %7.2f  median %7.2f  mean %7.2f  max %7.2f ms%s\n",
        cancellable ? "cancellation callback" : "no cancellation callback",
        ms.front(),
        ms[ms.size() / 2],
        std::accumulate(ms.begin(), ms.end(), 0.0) / ms.size(),
        ms.back(),
        failures ? "  (the tool failed)" : "");
  }
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "--child-descriptors")
    return child_descriptors();
  if (mode == "--child-group")
    return child_group();
  if (mode == "--child-quiet-exit")
    return child_quiet_exit();
  if (mode == "--child-interrupt")
    return child_interrupt(argc > 2 ? argv[2] : "", argc > 3 ? argv[3] : "");
  if (mode == "--child-variables")
    return child_variables(argc, argv);
  if (mode == "--child-arguments")
    return child_arguments(argc, argv);
  if (mode == "--child-disposition")
    return child_disposition();
  if (mode == "--child-helpers")
    return child_helpers();
  if (mode == "--benchmark")
    return benchmark(argc, argv);

  const char* base = std::getenv("TEST_TMPDIR");
  std::string pattern = std::string(base && *base ? base : "/tmp") + "/process-test-XXXXXX";
  if (!::mkdtemp(pattern.data())) {
    std::cerr << "cannot create a scratch directory\n";
    return 1;
  }
  const fs::path scratch = fs::canonical(pattern);
  ::pthread_atfork(count_fork_handler, nullptr, nullptr);
  const std::set<int> descriptors = open_descriptors();

  bool ok = true;
  ok = test_output_and_exit_code() && ok;
  ok = test_environment() && ok;
  ok = test_working_directory(scratch) && ok;
  ok = test_input(scratch) && ok;
  ok = test_failing_exec(scratch) && ok;
  ok = test_failing_directory(scratch) && ok;
  ok = test_no_process() && ok;
  ok = test_descriptors(scratch) && ok;
  ok = test_process_group() && ok;
  ok = test_large_output() && ok;
  ok = test_exit_is_noticed() && ok;
  ok = test_closed_streams() && ok;
  ok = test_grandchild_holds_streams() && ok;
  ok = test_cancellation() && ok;
  ok = test_kill_delay() && ok;
  ok = test_interrupt_first(scratch) && ok;
  ok = test_concurrent_callers() && ok;
  ok = expect(
           fork_handlers == 0,
           "tools are started without fork(): " + std::to_string(fork_handlers) + " fork handlers ran") &&
      ok;
  // What the calls above left in this process: every kind of call was among them.
  const std::set<int> remaining = open_descriptors();
  ok = expect(
           remaining == descriptors,
           "the calls leave no descriptor open in the caller: " + std::to_string(descriptors.size()) + " before, " +
               std::to_string(remaining.size()) + " after") &&
      ok;
  errno = 0;
  ok = expect(
           ::waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD, "the calls leave no child of the caller behind") &&
      ok;

  std::error_code error;
  fs::remove_all(scratch, error);
  if (ok)
    std::cout << "process_test: PASS\n";
  return ok ? 0 : 1;
}
