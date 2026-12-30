// hstream-shifts: cuts and, with later commands, finds and corrects the shifts of a game's players.
// docs/shift-videos.md describes what a person does with it.
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <csignal>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
struct Command {
  const char* name;
  const char* synopsis;
  const char* summary;
  int (*run)(const std::vector<std::string>& arguments);
};
const Command kCommands[] = {
    {"cut",
     "cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]",
     "Copies the time ranges RANGES.txt lists out of SOURCE.mp4 into the new file OUT.mp4, without decoding.",
     Cut},
};

volatile sig_atomic_t stop_signal = 0;
bool follow_stdin = false;
bool input_stopped = false;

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

void PrintUsage(std::ostream& out) {
  out << "Usage: hstream-shifts COMMAND ... [--follow-stdin]\n";
  for (const Command& command : kCommands)
    out << "  hstream-shifts " << command.synopsis << "\n      " << command.summary << "\n";
  // What an installed tool can say of itself: the document that has the details is a file of the source tree.
  out << "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
         "and at the end of its standard input.\n"
         "Exit statuses: 0 done, 1 failed, 64 a command line the tool does not take, 65 an input refused,\n"
         "69 something needed is not there, 130 stopped.\n";
}
} // namespace

bool StopRequested() {
  if (follow_stdin)
    ReadInput();
  return stop_signal != 0 || input_stopped;
}

int ExitStatusOf(const absl::Status& status) {
  switch (status.code()) {
    case absl::StatusCode::kCancelled:
      return kStopped;
    case absl::StatusCode::kNotFound:
      return kMissing;
    case absl::StatusCode::kInvalidArgument:
    case absl::StatusCode::kFailedPrecondition:
    case absl::StatusCode::kAlreadyExists:
      return kRefused;
    default:
      return kFailed;
  }
}
} // namespace hm::shifts_tool

int main(int argc, char** argv) {
  using namespace hm::shifts_tool;
  const std::vector<std::string> words(argv + 1, argv + argc);
  if (words.empty()) {
    PrintUsage(std::cerr);
    return kUsage;
  }
  if (words[0] == "--help" || words[0] == "-h") {
    PrintUsage(std::cout);
    return kDone;
  }
  const Command* command = nullptr;
  for (const Command& known : kCommands)
    if (words[0] == known.name)
      command = &known;
  if (!command) {
    std::cerr << "hstream-shifts: unknown command\n";
    PrintUsage(std::cerr);
    return kUsage;
  }
  const std::string synopsis = std::string("Usage: hstream-shifts ") + command->synopsis + " [--follow-stdin]\n";
  const auto complain = [&](const std::string& text) {
    std::cerr << std::string("hstream-shifts ") + command->name + ": " + text + "\n";
  };
  // What every command takes is read here; the rest is the command's. After `--` every word is a file.
  std::vector<std::string> arguments;
  bool options = true;
  for (size_t i = 1; i < words.size(); ++i) {
    if (options && (words[i] == "--help" || words[i] == "-h")) {
      std::cout << synopsis + command->summary + "\n";
      return kDone;
    }
    if (options && words[i] == "--follow-stdin") {
      follow_stdin = true;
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
  // Whoever reads this command's output may go away; the command's result is its file and its status.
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
