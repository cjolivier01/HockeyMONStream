// hstream-shifts scan, as the tool runs it: in a program of its own, hstream-shifts-scan, which stands beside
// the tool. A scan decodes pictures and runs the number reader; the two libraries that takes, libavcodec and
// ONNX Runtime, are that program's, so that every other command starts without them. `stills` reads pictures
// too, and runs in the same program, started the same way.
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
constexpr char kScanProgram[] = "hstream-shifts-scan";

// Starts the program for one of its commands and ends with its status. `command` is the command's name in
// what is said here, `what` says why the command needs the program, and `first` holds the words that stand
// before every other word the program is given: none for a scan, whose words are the program's own.
int RunProgram(
    const std::string& command,
    const std::string& what,
    const std::vector<std::string>& first,
    const std::vector<std::string>& arguments) {
  const auto Say = [&](const std::string& text) { std::cerr << "hstream-shifts " + command + ": " + text + "\n"; };
  // The program is the file of that name beside this program's own file, wherever the tool was started from
  // and whatever PATH holds: the two are built together and installed together.
  std::error_code unreadable;
  const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", unreadable);
  if (unreadable) {
    Say(what + ", " + kScanProgram +
        ", beside this one, and where this one stands cannot be read (/proc/self/exe: " + unreadable.message() + ")");
    return kFailed;
  }
  const std::string program = (self.parent_path() / kScanProgram).string();
  if (::access(program.c_str(), F_OK) != 0 && (errno == ENOENT || errno == ENOTDIR)) {
    Say(program + " is not there: " + what + ", which is built and installed beside hstream-shifts");
    return kMissing;
  }
  // The command's words, with the two every command takes as this command was given them.
  std::vector<std::string> words = {program};
  words.insert(words.end(), first.begin(), first.end());
  if (FollowsStdin())
    words.emplace_back("--follow-stdin");
  if (NoWait())
    words.emplace_back("--no-wait");
  words.insert(words.end(), arguments.begin(), arguments.end());
  std::vector<char*> argv;
  for (std::string& word : words)
    argv.push_back(word.data());
  argv.push_back(nullptr);

  // From here to the end of the wait the two signals that stop a command, and the one that says the program
  // has ended, are taken where this function asks for them: none is lost between two of its steps.
  sigset_t watched, before;
  sigemptyset(&watched);
  sigaddset(&watched, SIGINT);
  sigaddset(&watched, SIGTERM);
  sigaddset(&watched, SIGCHLD);
  sigprocmask(SIG_BLOCK, &watched, &before);
  // Whoever started the tool may have told it to ignore its children's ends, and a child's status is then
  // gone when it ends.
  struct sigaction children {};
  struct sigaction children_before {};
  children.sa_handler = SIG_DFL;
  sigaction(SIGCHLD, &children, &children_before);
  const auto restore = [&] {
    sigaction(SIGCHLD, &children_before, nullptr);
    sigprocmask(SIG_SETMASK, &before, nullptr);
  };
  // A stop that came before the signals were blocked went to the tool's own answer to one, which tells no
  // program: no program is started after it. One that comes from here on waits until it is taken below and
  // sent on. The standard input is not looked at: it is the program's.
  if (StopSignalled()) {
    restore();
    Say("stopped; nothing was written");
    return kStopped;
  }

  // What this command has said so far is out before the program says its first line into the same output.
  std::cout << std::flush;
  // What keeps the program from starting comes back through a pipe that a started program closes.
  int failure[2];
  if (::pipe2(failure, O_CLOEXEC) != 0) {
    Say(std::string("cannot start ") + program + ": " + std::strerror(errno));
    restore();
    return kFailed;
  }
  const pid_t tool = ::getpid();
  const pid_t child = ::fork();
  if (child < 0) {
    Say(std::string("cannot start ") + program + ": " + std::strerror(errno));
    ::close(failure[0]);
    ::close(failure[1]);
    restore();
    return kFailed;
  }
  if (child == 0) {
    // The scan ends with the tool: a tool that is killed passes no stop on, so the system sends one. A tool
    // that is gone already gets no scan.
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (::getppid() != tool)
      ::_exit(kStopped);
    // Until the program watches for a stop itself, one ends it: this process has the tool's own answer to a
    // stop, which would take the signal and tell nobody.
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    sigaction(SIGCHLD, &children_before, nullptr);
    sigprocmask(SIG_SETMASK, &before, nullptr);
    ::execv(program.c_str(), argv.data());
    const int error = errno;
    if (::write(failure[1], &error, sizeof(error)) < 0) {
    }
    ::_exit(kFailed);
  }
  ::close(failure[1]);
  int error = 0;
  ssize_t told = 0;
  do {
    told = ::read(failure[0], &error, sizeof(error));
  } while (told < 0 && errno == EINTR);
  ::close(failure[0]);

  // The program has this command's standard input, output and error, and says every line of the scan. A stop
  // that is sent to the tool is the scan's: it is passed on, and the scan says what it kept and ends.
  int status = 0, stop = 0;
  while (true) {
    const pid_t ended = ::waitpid(child, &status, WNOHANG);
    if (ended == child)
      break;
    if (ended < 0 && errno != EINTR) {
      Say(std::string("cannot wait for ") + program + ": " + std::strerror(errno));
      restore();
      return kFailed;
    }
    // The program has not ended, so its number is still its own.
    const struct timespec second = {1, 0};
    const int signal = ::sigtimedwait(&watched, nullptr, &second);
    if (signal == SIGINT || signal == SIGTERM) {
      ::kill(child, signal);
      stop = signal;
    }
  }
  restore();
  // The stop was the tool's too: a command that goes on after the scan is to see it.
  if (stop != 0)
    ::raise(stop);

  if (told == static_cast<ssize_t>(sizeof(error))) {
    Say(std::string("cannot start ") + program + ": " + std::strerror(error));
    return kFailed;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  // A stop that reached the program before it watched for one ended it where it stood: before its first line.
  if (WTERMSIG(status) == SIGINT || WTERMSIG(status) == SIGTERM) {
    Say("stopped; nothing was written");
    return kStopped;
  }
  Say(std::string(kScanProgram) + " was ended by signal " + std::to_string(WTERMSIG(status)) + " (" +
      ::strsignal(WTERMSIG(status)) + ")");
  return kFailed;
}
} // namespace

int RunScanProgram(const std::vector<std::string>& arguments) {
  // A scan's words are the program's own, so the first of them is the program's first word where neither of
  // the two switches stands before it, and the program reads `kStillsWord` there as its other command. No
  // scan takes that word: it is refused here in the words the scan has for it in every other place, and no
  // program is started.
  if (!arguments.empty() && arguments[0] == kStillsWord)
    throw UsageError{std::string("unknown option ") + kStillsWord};
  return RunProgram("scan", "the scan is a program of its own", {}, arguments);
}

int RunStillsProgram(const std::vector<std::string>& arguments) {
  return RunProgram("stills", "a grid of stills is made by the scan's program", {kStillsWord}, arguments);
}
} // namespace hm::shifts_tool
