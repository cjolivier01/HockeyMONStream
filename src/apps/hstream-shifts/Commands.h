#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"

// hstream-shifts, the command-line tool for shift videos. Each command is one source file; main.cpp
// names them, and Commands.cpp reads what every command takes, watches for a stop and runs the command.
// The tool is two programs: hstream-shifts, and hstream-shifts-scan, which is the `scan` command alone
// (ScanMain.cpp) and is started by the tool.
namespace hm::shifts_tool {

// One table of exit statuses for every command, so that a caller can tell "try again" from "wrong". The
// numbers are the shift library's (`ExitStatusOfClass`, ShiftRefusal.h), which a program that starts a command
// reads them by.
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
// The status a library's answer ends a command with: the number of the answer's class (`AnswerClassOf`,
// ShiftRefusal.h), so that a program that calls the library itself and one that starts a command read one
// answer alike.
int ExitStatusOf(const absl::Status& status);

// Says why the command refuses, for a program that reads it: one line on the standard error,
// `HSTREAM_SHIFTS refused=WORD`, flushed, where the answer carries a refusal's word (ShiftRefusal.h). A command
// calls this directly after it has said the answer's sentence. The line is said at most once a process: a
// command has one reason for its end. An answer without a word says no line.
void SayRefusal(const absl::Status& status);
// The same of a refusal the command makes itself.
void SayRefusal(shifts::Refusal word);
// The line of one player's video that a command goes on past: `HSTREAM_SHIFTS refused=WORD player=SIDE:NUMBER`,
// one for each such player.
void SayRefusal(shifts::Refusal word, const shifts::PlayerKey& player);
// The end of a command that a library's answer ends, called when the answer's sentence is said:
// `SayRefusal`, then `ExitStatusOf`.
int EndWith(const absl::Status& status);

// Whether the command was asked to stop: by SIGINT or SIGTERM and, where it was started with
// --follow-stdin, by a line `q` or `quit` or the end of its standard input. It never blocks, so a
// command asks before every piece of long work.
bool StopRequested();

// Writes what a command prints as its result to the standard output, such as the text of a `list`, the plan of a dry
// run, a roster that is shown or a synopsis that was asked for. Such a command ends well only when all of it is
// written: a write that fails is the command's failure, Unknown, "cannot write WHAT to the standard output: " and the
// system's word. A stop is looked for before every piece, and every tenth of a second while the output is not ready for
// one, as the pipe to a pager is that nobody scrolls: Cancelled, "stopped before WHAT was printed to its end". A piece
// is at most PIPE_BUF bytes, which a pipe that is ready takes whole and at once: behind a pipe the command waits where
// it sees a stop, not inside a write. A command whose result is a file says its lines without this, and goes on where
// nobody reads them; `sheet` leaves its file and says where it is with this all the same.
absl::Status PrintCommandResult(std::string_view text, const std::string& what);

// Whether a signal has asked the command to stop, without a look at the standard input: for a command that
// hands its standard input to a program it starts, and leaves it unread.
bool StopSignalled();

// Whether the command was started with --no-wait: where it would wait for another shift command's lock
// on the game, it ends with kTryLater instead.
bool NoWait();
// Whether the command was started with --follow-stdin. A command that starts a program for its work hands
// the switch on with its standard input, and does not read that input itself meanwhile.
bool FollowsStdin();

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

// A command: its name, its synopsis as the usage shows it after the tool's name, a line that says what it
// does, and the function that is given its words.
struct Command {
  const char* name;
  const char* synopsis;
  const char* summary;
  int (*run)(const std::vector<std::string>& arguments);
};
// Runs a command on a command line's words from `first` on: takes out what every command takes (--help,
// --follow-stdin, --no-wait), watches for a stop, sees to the three standard descriptors and gives the
// command the rest. The status is the command's; a UsageError is said with the command's synopsis.
int RunCommand(const Command* command, const std::vector<std::string>& words, size_t first);

// What more than one command asks. `NowUtc`, `GameIdOf` and `AdmissionPatience` are the library's answers
// (ShiftShown.h), as a command takes them.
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
// list GAME [--shifts NAME | --run N] [--player SIDE:NUMBER | --review N | --json] [--check-evidence] ...
int List(const std::vector<std::string>& arguments);
// video GAME (--player SIDE:NUMBER ... | --own | --team SIDE) ...
int Video(const std::vector<std::string>& arguments);
// roster GAME [--set SIDE=LIST ...] [--own SIDE] [--copy-from OTHER_GAME] [--known-as SOURCE SIDE:NUMBER=OTHER ...]
// [--show] | roster GAME --suggest [--shifts NAME | --run N] [--json]
int Roster(const std::vector<std::string>& arguments);
// correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | ...) | correct GAME (--undo | --redo) |
// correct GAME --sheet FILE [--apply]
int Correct(const std::vector<std::string>& arguments);

// scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture] ...
// The scan is a program of its own, hstream-shifts-scan: it decodes pictures and runs the number reader, and
// the tool is to start without the libraries of either. `Scan` is the command, in that program.
// `RunScanProgram` is the tool's `scan` and the scan of its `detect`: it starts that program, which stands
// beside the tool's own file, with the command's words, this command's standard input, output and error and
// the stops it is sent, and ends with the program's status; with kMissing, by name, where the program is not
// there.
inline constexpr char kScanSynopsis[] =
    "scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture]\n"
    "      [--restart] [--work-dir DIR] [--game-start TIME] [--game-id ID]\n"
    "  hstream-shifts scan --can-scan";
inline constexpr char kScanSummary[] =
    "Reads the sweater numbers of a finished run from its Program archive and its telemetry into the game's "
    "evidence file.";
int Scan(const std::vector<std::string>& arguments);
int RunScanProgram(const std::vector<std::string>& arguments);
// solve GAME [--shifts NAME | --run N] ... | solve --evidence FILE --roster FILE --out FILE ...
int Solve(const std::vector<std::string>& arguments);
// detect GAME [--run N] ...: the scan, through `RunScanProgram`, and then the solve in this process where the
// game has a roster. It ends with the scan's status where that is not kDone, and with kStopped where a stop
// is there when the scan has ended.
int Detect(const std::vector<std::string>& arguments);
// sheet GAME [--shifts NAME | --run N] [--route KIND | --archive FILE] [--out FILE] [--game-id ID]
int Sheet(const std::vector<std::string>& arguments);

// What `roster GAME --suggest` prints, and `detect` for a game without a roster: the numbers the evidence of the game's
// run shows again and again on each of two sweater colours, as a roster is typed, and with `numbers_read` every number
// the scan read, which a scan that has just run has said itself. `command` is the command that says it. The status the
// command ends with: done, or what kept it from that, such as a key of the baseline, evidence that is missing or of
// more than one run with no number to say which, a file that cannot be read, a suggestion that cannot be printed whole.
// `list` names the run by its list's name, as `list --shifts` names a list; empty: by `run`, or the game's only
// evidence. With `as_json` the suggestion is printed as one document for a program (docs/shift-programs.md),
// which holds the numbers read whatever `numbers_read` says.
int PrintRosterSuggestion(
    const std::string& command,
    const std::filesystem::path& game,
    const std::string& list,
    const std::optional<int64_t>& run,
    bool numbers_read,
    bool as_json);

} // namespace hm::shifts_tool
