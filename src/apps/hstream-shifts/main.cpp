// hstream-shifts: cuts archives, keeps the lists of a game's shifts and its roster, cuts a video a player from
// a list, takes a person's corrections, and finds a run's shifts: a scan of its Program archive, then a solve.
// docs/shift-videos.md describes what a person does with it.
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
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
    {"scan", kScanSynopsis, kScanSummary, RunScanProgram},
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
    {"stills", kStillsSynopsis, kStillsSummary, RunStillsProgram},
};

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
} // namespace
} // namespace hm::shifts_tool

int main(int argc, char** argv) {
  using namespace hm::shifts_tool;
  const std::vector<std::string> words(argv + 1, argv + argc);
  if (words.empty()) {
    PrintUsage(std::cerr);
    return kUsage;
  }
  if (words[0] == "--help" || words[0] == "-h") {
    // The usage that was asked for is what this run is for: it ends well only when all of it is written.
    std::ostringstream usage;
    PrintUsage(usage);
    const absl::Status printed = PrintCommandResult(usage.str(), "the usage");
    if (!printed.ok())
      std::cerr << "hstream-shifts: " + std::string(printed.message()) + "\n";
    return printed.ok() ? kDone : ExitStatusOf(printed);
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
  return RunCommand(command, words, 1);
}
