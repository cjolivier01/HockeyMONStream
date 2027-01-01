#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "hstream/src/libs/common/BaselineConfig.h"

// hstream-shifts, the command-line tool for shift videos. Each command is one source file; main.cpp
// names them, reads what every command takes and watches for a stop.
namespace hm::shifts_tool {

// One table of exit statuses for every command, so that a caller can tell "try again" from "wrong".
enum ExitStatus {
  kDone = 0,
  kFailed = 1, // an I/O error, a damaged file, an internal error
  kUsage = 64, // a command line the tool does not take
  kRefused = 65, // an input refused by name
  kMissing = 69, // something the command needs is not there
  // An operation owns the game, its admission stayed busy, or --no-wait met a held lock; and for a cut, its
  // source changed after its index was read.
  kTryLater = 75,
  kConfiguration = 78, // a baseline key is missing or malformed
  kStopped = 130, // a signal, a line `q` or `quit`, the end of input under --follow-stdin
};
// The status a library's answer ends a command with.
int ExitStatusOf(const absl::Status& status);

// Whether the command was asked to stop: by SIGINT or SIGTERM and, where it was started with
// --follow-stdin, by a line `q` or `quit` or the end of its standard input. It never blocks, so a
// command asks before every piece of long work.
bool StopRequested();

// Whether the command was started with --no-wait: where it would wait for another shift command's lock
// on the game, it ends with kTryLater instead.
bool NoWait();

// A command line a command does not take. main prints the message and, under it, the command's synopsis.
struct UsageError {
  std::string message;
};

// The words of a command line after the command's name, sorted into its options and the rest. An option
// that takes a value takes it as `--name VALUE` or as `--name=VALUE`. After `--` every word is no option.
// A word that looks like an option and is none of the command's, an option given twice, and one without
// its value are a UsageError.
class Arguments {
 public:
  Arguments(
      const std::vector<std::string>& words,
      std::initializer_list<const char*> with_value,
      std::initializer_list<const char*> flags);
  bool Flag(const std::string& name) const;
  std::optional<std::string> Value(const std::string& name) const;
  // What is no option, in its order.
  const std::vector<std::string>& plain() const {
    return plain_;
  }

 private:
  std::vector<std::pair<std::string, std::string>> values_;
  std::vector<std::string> flags_, plain_;
};

// What more than one command asks.
// The time it is, as a document writes when it was made: YYYY-MM-DDTHH:MM:SSZ.
std::string NowUtc();
// A game's id: what the command line states, else the name of the game's directory. A UsageError for a
// directory whose name is none.
std::string GameIdOf(const std::filesystem::path& game, const std::optional<std::string>& stated);
// A run's number as a game's files have it: digits. A UsageError for anything else.
int64_t RunNumber(const std::string& text);
// How long a busy game admission is asked again: `workflow.poll_interval_ms` of the baseline, the time the
// desktop's own claims give such a holder. The key has no fallback here: nullopt, with what is wrong in
// `fault`, where it is missing or no whole number of milliseconds from 1 to 60000.
std::optional<std::chrono::milliseconds> AdmissionPatience(
    const baseline_config::BaselineConfig& baseline,
    std::string* fault);

// cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]
int Cut(const std::vector<std::string>& arguments);
// import GAME --name NAME FILE --format table|times|list|rows ...
int Import(const std::vector<std::string>& arguments);
// list GAME [--shifts NAME | --run N] [--player SIDE:NUMBER | --review N | --json] ...
int List(const std::vector<std::string>& arguments);
// video GAME (--player SIDE:NUMBER ... | --own | --team SIDE) ...
int Video(const std::vector<std::string>& arguments);
// roster GAME [--set SIDE=LIST ...] [--own SIDE] [--copy-from OTHER_GAME] [--known-as SOURCE SIDE:NUMBER=OTHER ...]
// [--show] | roster GAME --suggest [--run N]
int Roster(const std::vector<std::string>& arguments);
// correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | ...) | correct GAME (--undo | --redo) |
// correct GAME --sheet FILE [--apply]
int Correct(const std::vector<std::string>& arguments);
// scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture] ...
int Scan(const std::vector<std::string>& arguments);
// solve GAME [--run N] ... | solve --evidence FILE --roster FILE --out FILE ...
int Solve(const std::vector<std::string>& arguments);
// detect GAME [--run N] ...: the scan, and then the solve where the game has a roster
int Detect(const std::vector<std::string>& arguments);
// sheet GAME [--shifts NAME | --run N] [--route KIND | --archive FILE] [--out FILE]
int Sheet(const std::vector<std::string>& arguments);

// What `roster GAME --suggest` prints, and `detect` for a game without a roster: the numbers the evidence of
// the game's run shows again and again on each of two sweater colours, as a roster is typed, and with
// `numbers_read` every number the scan read, which a scan that has just run has said itself. `command` is the
// command that says it. The status the command ends with: done; something missing where the game holds no
// evidence; a refusal where it holds more than one run's and no number says which.
int PrintRosterSuggestion(
    const std::string& command,
    const std::filesystem::path& game,
    const std::optional<int64_t>& run,
    bool numbers_read);

} // namespace hm::shifts_tool
