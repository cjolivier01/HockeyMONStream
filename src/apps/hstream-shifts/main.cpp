// hstream-shifts: cuts archives, keeps the lists of a game's shifts and its roster, cuts a video a player from
// a list, takes a person's corrections, and finds a run's shifts: a scan of its Program archive, then a solve.
// docs/shift-videos.md describes what a person does with it.
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <csignal>
#include <ctime>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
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
    {"import",
     "import GAME --name NAME FILE --format table|times|list|rows [--player SIDE:NUMBER] [--side SIDE]\n"
     "      (--clock game | --clock archive --archive FILE [--archive-start TIME]) [--bounds stay|clip]\n"
     "      [--teams TEAM=SIDE,TEAM=SIDE] [--game-id ID]",
     "Makes the game's list imported-NAME from a table of shifts, a player's list of times, a detector's document "
     "or the league's shift rows.",
     Import},
    {"list",
     "list GAME [--shifts NAME | --run N] [--player SIDE:NUMBER | --review N | --json]\n"
     "      [--format times|chapters --player SIDE:NUMBER [--archive FILE] [--game-id ID]]",
     "Prints a list of the game with its corrections applied: each player's shifts, what to check, what to review.",
     List},
    {"video",
     "video GAME (--player SIDE:NUMBER ... | --own | --team SIDE) [--shifts NAME | --run N]\n"
     "      [--route KIND | --archive FILE] [--include-uncertain | --only-uncertain] [--no-trim] [--dry-run]\n"
     "      [--game-id ID]",
     "Cuts one video a player out of an archive of the game: the clips of his shifts, into GAME/shifts/.",
     Video},
    {"roster",
     "roster GAME [--set SIDE=LIST ...] [--own SIDE] [--copy-from OTHER_GAME]\n"
     "      [--known-as SOURCE SIDE:NUMBER=OTHER ...] [--show]\n"
     "  hstream-shifts roster GAME --suggest [--run N]",
     "Types, copies or shows the game's roster: the numbers each side wore, which side is the owner's, and what a "
     "scoresheet or an analyst's table calls a player; or prints the numbers a scan read, as a roster to type.",
     Roster},
    {"correct",
     "correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | --drop K | --give K --to SIDE:NUMBER |\n"
     "      --on A-B | --off A-B | --same-as SIDE:NUMBER) [--clock game] [--shifts NAME | --run N]\n"
     "  hstream-shifts correct GAME (--undo | --redo) [--shifts NAME | --run N]\n"
     "  hstream-shifts correct GAME --sheet FILE [--apply] [--shifts NAME | --run N]",
     "Says of a shift that it is the player's, is not, or is another's, or when he was on the ice; or takes that "
     "back; or says what a sheet that a person changed says.",
     Correct},
    {"scan",
     "scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture]\n"
     "      [--restart] [--work-dir DIR] [--game-start TIME] [--game-id ID]",
     "Reads the sweater numbers of a finished run from its Program archive and its telemetry into the game's "
     "evidence file.",
     Scan},
    {"solve",
     "solve GAME [--run N] [--from TIME] [--to TIME]\n"
     "  hstream-shifts solve --evidence FILE --roster FILE --out FILE [--game-start TIME] [--from TIME] [--to TIME]",
     "Finds each player's shifts from a run's evidence and the game's roster, and writes them as the run's list.",
     Solve},
    {"detect",
     "detect GAME [--run N] [--work-dir DIR] [--game-id ID]",
     "Scans a finished run and solves it; for a game without a roster it prints the numbers to type one from.",
     Detect},
    {"sheet",
     "sheet GAME [--shifts NAME | --run N] [--route KIND | --archive FILE] [--out FILE] [--game-id ID]",
     "Writes a list of the game with its corrections applied as a sheet for a spreadsheet program, into "
     "GAME/shifts/: `correct --sheet` takes it back.",
     Sheet},
};

volatile sig_atomic_t stop_signal = 0;
bool follow_stdin = false;
bool no_wait = false;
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
  out << "Usage: hstream-shifts COMMAND ... [--no-wait] [--follow-stdin]\n";
  for (const Command& command : kCommands)
    out << "  hstream-shifts " << command.synopsis << "\n      " << command.summary << "\n";
  // What an installed tool can say of itself: the document that has the details is a file of the source tree.
  out << "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
         "and at the end of its standard input. A command that changes a game waits while another shift\n"
         "command changes the same game; with --no-wait it ends with status 75 instead.\n"
         "Exit statuses: 0 done, 1 failed, 64 a command line the tool does not take, 65 an input refused,\n"
         "69 something needed is not there, 75 try again later, 78 a baseline key is missing or malformed,\n"
         "130 stopped.\n";
}

bool Named(std::initializer_list<const char*> names, const std::string& word) {
  for (const char* name : names)
    if (word == name)
      return true;
  return false;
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
  const std::time_t now = std::time(nullptr);
  struct tm parts {};
  char text[32] = "";
  if (::gmtime_r(&now, &parts))
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return text;
}

std::string GameIdOf(const std::filesystem::path& game, const std::optional<std::string>& stated) {
  // A game is its directory, and its id the directory's name unless the command says otherwise.
  const std::filesystem::path normal = game.lexically_normal();
  const std::string id =
      stated.value_or((normal.filename().empty() ? normal.parent_path().filename() : normal.filename()).string());
  if (id.empty() || id == "." || id == "..")
    throw UsageError{"the game's id cannot be read from its directory: give --game-id"};
  return id;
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
  int64_t interval = 0;
  bool usable = false;
  try {
    const YAML::Node workflow = baseline.values["workflow"];
    const YAML::Node node = workflow.IsMap() ? workflow["poll_interval_ms"] : YAML::Node(YAML::NodeType::Undefined);
    if (node.IsDefined() && node.IsScalar()) {
      const std::string& text = node.Scalar();
      usable = !text.empty() && text.size() <= 5;
      for (const char digit : text) {
        usable = usable && digit >= '0' && digit <= '9';
        interval = interval * 10 + (digit - '0');
      }
    }
  } catch (const YAML::Exception&) {
    usable = false;
  }
  if (!usable || interval < 1 || interval > 60000) {
    *fault = "workflow.poll_interval_ms of the baseline (" + baseline.path.string() +
        ") must be a whole number of milliseconds from 1 to 60000";
    return std::nullopt;
  }
  return std::chrono::milliseconds(interval);
}

bool StopRequested() {
  if (follow_stdin)
    ReadInput();
  return stop_signal != 0 || input_stopped;
}

bool NoWait() {
  return no_wait;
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
    case absl::StatusCode::kAborted:
      return kTryLater;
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
  const std::string synopsis =
      std::string("Usage: hstream-shifts ") + command->synopsis + " [--no-wait] [--follow-stdin]\n";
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
  // that file and its status. `list`, whose result is what it prints, fails with the write's error instead.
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
