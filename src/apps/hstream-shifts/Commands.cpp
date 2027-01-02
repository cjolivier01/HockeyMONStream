// What the programs of the shift tool share: what Commands.h declares, which is the words every command takes,
// the stop a command watches for, and the run of one command on its words.
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftProgress.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
volatile sig_atomic_t stop_signal = 0;
bool follow_stdin = false;
bool no_wait = false;
bool input_stopped = false;
// Whether the line of why the command refuses is said: it is said once.
bool refusal_said = false;

// The tool's table of exit statuses is the library's table of classes.
static_assert(kDone == shifts::ExitStatusOfClass(shifts::AnswerClass::kDone));
static_assert(kFailed == shifts::ExitStatusOfClass(shifts::AnswerClass::kFailed));
static_assert(kUsage == shifts::ExitStatusOfClass(shifts::AnswerClass::kUsage));
static_assert(kRefused == shifts::ExitStatusOfClass(shifts::AnswerClass::kRefused));
static_assert(kMissing == shifts::ExitStatusOfClass(shifts::AnswerClass::kMissing));
static_assert(kTryLater == shifts::ExitStatusOfClass(shifts::AnswerClass::kTryLater));
static_assert(kConfiguration == shifts::ExitStatusOfClass(shifts::AnswerClass::kConfiguration));
static_assert(kStopped == shifts::ExitStatusOfClass(shifts::AnswerClass::kStopped));

// A refusal's line, whole and at once: the standard error is not buffered, and a line is one write.
void SayRefusalLine(const shifts::RefusalLine& line) {
  std::cerr << shifts::FormatRefusalLine(line) + "\n" << std::flush;
}

void Stop(int signal) {
  stop_signal = signal;
}

// A file gets the lowest number that is free when it is opened. Were a command to run with a
// standard descriptor closed, a file of the command would get that number, and what the tool says
// there would be written into a file that is open for writing: with more than one of the three
// closed, into a cut's own output. So each of the three that is closed is opened on /dev/null before
// a command runs: what the tool says there is dropped, and such an input has ended. False where
// /dev/null cannot be opened.
bool OpenStandardDescriptors() {
  for (int descriptor = STDIN_FILENO; descriptor <= STDERR_FILENO; ++descriptor)
    // The descriptors below this one are open by now, so the lowest free number is its own.
    if (::fcntl(descriptor, F_GETFD) < 0 && ::open("/dev/null", O_RDWR) != descriptor)
      return false;
  return true;
}

// Reads what standard input holds now. A stop is a whole line `q` or `quit`, as either system ends its
// lines, or the end of the input: whoever started the command went away. An input that cannot be read
// is an input that ended.
void ReadInput() {
  static std::string line;
  while (!input_stopped) {
    struct pollfd input {};
    input.fd = STDIN_FILENO;
    input.events = POLLIN;
    if (::poll(&input, 1, 0) <= 0)
      return;
    char buffer[4096];
    const auto count = ::read(STDIN_FILENO, buffer, sizeof(buffer));
    input_stopped = count <= 0;
    for (ssize_t i = 0; i < count; ++i) {
      if (buffer[i] != '\n') {
        // No command is longer than this; a longer line only has to stay unequal to one.
        if (line.size() < 8)
          line.push_back(buffer[i]);
        continue;
      }
      input_stopped |= line == "q" || line == "quit" || line == "q\r" || line == "quit\r";
      line.clear();
    }
  }
}
// How long a command whose output is not ready for more of its result waits before it looks for a stop again.
// A signal ends the wait at once; this is how soon a line `q`, or the end of an input that is followed, is
// seen.
constexpr int kStopLookMs = 100;

bool Named(std::initializer_list<const char*> names, const std::string& word) {
  for (const char* name : names)
    if (word == name)
      return true;
  return false;
}

// A command's synopsis with the two switches every command takes: after each of its forms, since a command
// of two forms takes them in both.
std::string WithSwitches(const std::string& synopsis) {
  const std::string switches = " [--no-wait] [--follow-stdin]", next_form = "\n  hstream-shifts ";
  std::string text;
  size_t from = 0;
  for (size_t at; (at = synopsis.find(next_form, from)) != std::string::npos; from = at + next_form.size())
    text += synopsis.substr(from, at - from) + switches + next_form;
  return text + synopsis.substr(from) + switches;
}
} // namespace

Arguments::Arguments(
    const std::vector<std::string>& words,
    std::initializer_list<const char*> with_value,
    std::initializer_list<const char*> flags) {
  bool options = true;
  for (size_t i = 0; i < words.size(); ++i) {
    const std::string& word = words[i];
    if (!options || word.size() < 2 || word[0] != '-') {
      plain_.push_back(word);
      continue;
    }
    if (word == "--") {
      options = false;
      continue;
    }
    const size_t equals = word.find('=');
    const std::string name = word.substr(0, equals);
    if (Named(flags, name)) {
      if (equals != std::string::npos)
        throw UsageError{name + " takes no value"};
      if (Flag(name))
        throw UsageError{name + " is given twice"};
      flags_.push_back(name);
      continue;
    }
    if (!Named(with_value, name))
      throw UsageError{"unknown option " + name};
    if (Value(name))
      throw UsageError{name + " is given twice"};
    if (equals != std::string::npos) {
      values_.emplace_back(name, word.substr(equals + 1));
    } else if (i + 1 < words.size()) {
      values_.emplace_back(name, words[++i]);
    } else {
      throw UsageError{name + " needs a value"};
    }
  }
}

bool Arguments::Flag(const std::string& name) const {
  for (const std::string& flag : flags_)
    if (flag == name)
      return true;
  return false;
}

std::optional<std::string> Arguments::Value(const std::string& name) const {
  for (const auto& [option, value] : values_)
    if (option == name)
      return value;
  return std::nullopt;
}

std::string NowUtc() {
  return shifts::NowUtc();
}

std::string GameIdOf(const std::filesystem::path& game, const std::optional<std::string>& stated) {
  const auto id = shifts::GameIdOf(game, stated);
  if (!id.ok())
    throw UsageError{std::string(id.status().message())};
  return *id;
}

int64_t RunNumber(const std::string& text) {
  int64_t number = 0;
  bool digits = !text.empty() && text.size() <= 18;
  for (const char digit : text) {
    digits = digits && digit >= '0' && digit <= '9';
    number = number * 10 + (digit - '0');
  }
  if (!digits)
    throw UsageError{"--run is a run's number"};
  return number;
}

std::optional<std::chrono::milliseconds> AdmissionPatience(
    const baseline_config::BaselineConfig& baseline,
    std::string* fault) {
  const auto patience = shifts::AdmissionPatience(baseline);
  if (!patience.ok()) {
    *fault = std::string(patience.status().message());
    return std::nullopt;
  }
  return *patience;
}

bool StopRequested() {
  if (follow_stdin)
    ReadInput();
  return stop_signal != 0 || input_stopped;
}

absl::Status PrintCommandResult(std::string_view text, const std::string& what) {
  while (!text.empty()) {
    if (StopRequested())
      return absl::CancelledError("stopped before " + what + " was printed to its end");
    struct pollfd output {};
    output.fd = STDOUT_FILENO;
    output.events = POLLOUT;
    const int ready = ::poll(&output, 1, kStopLookMs);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    const ssize_t count = ::write(STDOUT_FILENO, text.data(), std::min<size_t>(text.size(), PIPE_BUF));
    if (count >= 0)
      text.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnknownError("cannot write " + what + " to the standard output: " + std::strerror(errno));
  }
  return absl::OkStatus();
}

bool StopSignalled() {
  return stop_signal != 0;
}

bool NoWait() {
  return no_wait;
}

bool FollowsStdin() {
  return follow_stdin;
}

int ExitStatusOf(const absl::Status& status) {
  return shifts::ExitStatusOfClass(shifts::AnswerClassOf(status));
}

void SayRefusal(shifts::Refusal word) {
  if (refusal_said)
    return;
  refusal_said = true;
  SayRefusalLine({shifts::RefusalWord(word), std::nullopt});
}

void SayRefusal(const absl::Status& status) {
  if (const auto word = shifts::RefusalOf(status))
    SayRefusal(*word);
}

void SayRefusal(shifts::Refusal word, const shifts::PlayerKey& player) {
  SayRefusalLine({shifts::RefusalWord(word), player});
}

int EndWith(const absl::Status& status) {
  SayRefusal(status);
  return ExitStatusOf(status);
}

int RunCommand(const Command* command, const std::vector<std::string>& words, size_t first) {
  const std::string synopsis = "Usage: hstream-shifts " + WithSwitches(command->synopsis) + "\n";
  const auto complain = [&](const std::string& text) {
    std::cerr << std::string("hstream-shifts ") + command->name + ": " + text + "\n";
  };
  // What every command takes is read here; the rest is the command's. After `--` every word is a file.
  std::vector<std::string> arguments;
  bool options = true;
  for (size_t i = first; i < words.size(); ++i) {
    if (options && (words[i] == "--help" || words[i] == "-h")) {
      // A synopsis that was asked for is the command's result: it ends well only when all of it is written.
      const absl::Status printed = PrintCommandResult(synopsis + command->summary + "\n", "the usage");
      if (!printed.ok())
        complain(std::string(printed.message()));
      return printed.ok() ? kDone : ExitStatusOf(printed);
    }
    if (options && words[i] == "--follow-stdin") {
      follow_stdin = true;
      continue;
    }
    if (options && words[i] == "--no-wait") {
      no_wait = true;
      continue;
    }
    options = options && words[i] != "--";
    arguments.push_back(words[i]);
  }
  // No SA_RESTART: a read that waits, as for ranges from a pipe, ends with the signal.
  struct sigaction action {};
  action.sa_handler = Stop;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
  // Whoever reads this command's output may go away. A command whose result is a file goes on: its result is
  // that file and its status. A command whose result is what it prints, as `list` and a dry run of `video`,
  // fails with the write's error instead (PrintCommandResult). `sheet` does both: it leaves its file, and
  // fails where it cannot say which file that is.
  std::signal(SIGPIPE, SIG_IGN);
  if (!OpenStandardDescriptors()) {
    complain("a standard descriptor is closed and /dev/null cannot be opened in its place");
    return kFailed;
  }
  try {
    return command->run(arguments);
  } catch (const UsageError& error) {
    complain(error.message);
    std::cerr << synopsis;
    return kUsage;
  } catch (const std::exception& error) {
    // Nothing a command does is known to throw. An error nobody foresaw still ends in a line and a status.
    complain(error.what());
    return kFailed;
  }
}
} // namespace hm::shifts_tool
