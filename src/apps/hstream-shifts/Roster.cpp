// hstream-shifts roster: a game's roster, the numbers each side wore: typed a side at a time, taken from
// another game, or shown; and what another source calls one of its players.
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSteps.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts roster: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; the roster was not changed" : std::string(status.message()));
  return EndWith(status);
}

// A roster as a person reads it and could type it again, a side a line.
std::string Shown(const shifts::Roster& roster) {
  std::string text = "roster revision " + std::to_string(roster.revision) +
      (roster.own.empty() ? ", no own side" : ", own side " + roster.own) + "\n";
  for (const char* side : {"home", "away"}) {
    const std::string players = shifts::PrintRosterSide(roster.side(side));
    text += std::string(side) + ":" + (players.empty() ? "" : " " + players) + "\n";
  }
  // What another source calls a player, which a side as it is typed does not say.
  for (const char* side : {"home", "away"}) {
    std::string known;
    for (const shifts::RosterPlayer& player : roster.side(side)) {
      if (!player.scoresheet.empty())
        known += (known.empty() ? "" : ", ") + player.number + " is " + player.scoresheet + " on the scoresheet";
      if (!player.analyst.empty())
        known += (known.empty() ? "" : ", ") + player.number + " is " + player.analyst + " in the analyst's table";
    }
    if (!known.empty())
      text += std::string(side) + ", known as: " + known + "\n";
  }
  return text;
}

// --known-as SOURCE SIDE:NUMBER=OTHER: under which number a scoresheet or an analyst's table lists a player.
struct KnownAs {
  std::string source;
  shifts::PlayerKey player;
  std::string other; // empty: the entry is taken away
};
constexpr char kHowKnownAsIsWritten[] =
    "--known-as is SOURCE SIDE:NUMBER=OTHER, such as scoresheet home:22=52: SOURCE is scoresheet or analyst, OTHER "
    "the one or two digits that source lists the player under, and nothing after the = takes the entry away";
KnownAs ParseKnownAs(const std::string& source, const std::string& entry) {
  KnownAs known;
  known.source = source;
  const size_t equals = entry.find('=');
  const auto player = shifts::ParsePlayerKey(entry.substr(0, equals));
  if ((source != "scoresheet" && source != "analyst") || equals == std::string::npos || !player)
    throw UsageError{kHowKnownAsIsWritten};
  known.player = *player;
  known.other = entry.substr(equals + 1);
  bool digits = known.other.size() <= 2;
  for (const char digit : known.other)
    digits = digits && digit >= '0' && digit <= '9';
  if (!digits)
    throw UsageError{kHowKnownAsIsWritten};
  return known;
}
} // namespace

int Roster(const std::vector<std::string>& words) {
  // --set may be given once a side.
  std::vector<std::string> typed, rest;
  // --known-as SOURCE SIDE:NUMBER=OTHER takes two words, and may be given once a player and source.
  std::vector<KnownAs> known;
  bool options = true;
  for (size_t i = 0; i < words.size(); ++i) {
    const std::string& word = words[i];
    if (options && word == "--set") {
      if (i + 1 >= words.size())
        throw UsageError{"--set needs a value"};
      typed.push_back(words[++i]);
    } else if (options && word.rfind("--set=", 0) == 0) {
      typed.push_back(word.substr(6));
    } else if (options && word == "--known-as") {
      if (i + 2 >= words.size())
        throw UsageError{kHowKnownAsIsWritten};
      known.push_back(ParseKnownAs(words[i + 1], words[i + 2]));
      i += 2;
    } else {
      options = options && word != "--";
      rest.push_back(word);
    }
  }
  const Arguments arguments(rest, {"--own", "--copy-from", "--shifts", "--run"}, {"--show", "--suggest", "--json"});
  if (arguments.plain().size() != 1)
    throw UsageError{"roster takes a game directory"};
  const fs::path game = arguments.plain()[0];
  // --suggest prints what a scan read and changes nothing: it goes alone, but for which run and in which form.
  if (arguments.Flag("--suggest")) {
    if (!typed.empty() || !known.empty() || arguments.Value("--own") || arguments.Value("--copy-from") ||
        arguments.Flag("--show"))
      throw UsageError{
          "--suggest prints the numbers a scan read and writes nothing: it goes with --shifts NAME or --run N, and "
          "with --json, alone"};
    // The run is named by its number or, as `list` names a list, by its list's name.
    const std::string named = arguments.Value("--shifts").value_or("");
    std::optional<int64_t> run;
    if (const auto text = arguments.Value("--run")) {
      if (!named.empty())
        throw UsageError{"--shifts names a list and --run a run's: one of the two"};
      run = RunNumber(*text);
    }
    std::error_code missing;
    if (!fs::is_directory(game, missing))
      return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
    return PrintRosterSuggestion("roster", game, named, run, true, arguments.Flag("--json"));
  }
  if (arguments.Value("--run"))
    throw UsageError{"--run goes with --suggest: it names the run whose evidence is read"};
  if (arguments.Value("--shifts"))
    throw UsageError{"--shifts goes with --suggest: it names the list of the run whose evidence is read"};
  if (arguments.Flag("--json"))
    throw UsageError{"--json goes with --suggest: it prints the suggestion as a document for a program"};
  std::vector<std::pair<std::string, std::vector<shifts::RosterPlayer>>> sides;
  for (const std::string& text : typed) {
    const size_t equals = text.find('=');
    const std::string side = text.substr(0, equals);
    if (equals == std::string::npos || !shifts::IsSide(side))
      throw UsageError{"--set is SIDE=LIST, such as home=4,8,17,22,g31,u1,x9"};
    for (const auto& before : sides)
      if (before.first == side)
        throw UsageError{"--set names " + side + " twice"};
    const auto players = shifts::ParseRosterSide(text.substr(equals + 1));
    if (!players.ok())
      throw UsageError{"--set: " + std::string(players.status().message())};
    sides.emplace_back(side, *players);
  }
  const auto own = arguments.Value("--own");
  if (own && !shifts::IsSide(*own))
    throw UsageError{"--own is home or away"};
  const auto copy_from = arguments.Value("--copy-from");
  if (copy_from && copy_from->empty())
    throw UsageError{"--copy-from names another game's directory"};
  const bool changes = !sides.empty() || own || copy_from || !known.empty();

  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  const fs::path file = shifts::RosterPath(game);
  if (!changes) {
    const auto loaded = shifts::LoadRoster(file);
    if (!loaded.ok())
      return Fail(loaded.status());
    if (loaded->sha256.empty())
      return Fail(shifts::Refused(
          shifts::Refusal::kNoRoster,
          absl::NotFoundError(
              "the game has no roster: `hstream-shifts roster GAME --set SIDE=LIST` types a side of one")));
    // The roster that was asked for is the command's result: it ends well only when all of it is written. A
    // command that changes the roster says its lines below for whoever reads them: its result is the document.
    if (const absl::Status printed = PrintCommandResult(Shown(loaded->roster), "the roster"); !printed.ok()) {
      Say(std::string(printed.message()));
      return ExitStatusOf(printed);
    }
    return kDone;
  }

  // The one setting a command that writes into a game reads, which has no fallback here.
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    Say(std::string(baseline.status().message()));
    return kConfiguration;
  }
  std::string fault;
  const auto patience = AdmissionPatience(*baseline, &fault);
  if (!patience) {
    Say(fault);
    return kConfiguration;
  }
  // The other game's roster is read as any reader reads a document: whole, and without that game's lock.
  shifts::LoadedRoster other;
  if (copy_from) {
    if (!fs::is_directory(*copy_from, error))
      return Fail(absl::NotFoundError(*copy_from + " is not a game directory"));
    auto read = shifts::LoadRoster(shifts::RosterPath(*copy_from));
    if (!read.ok())
      return Fail(read.status());
    if (read->sha256.empty())
      return Fail(absl::NotFoundError(*copy_from + " has no roster to copy from"));
    other = std::move(*read);
  }

  // One step (ShiftSteps.h): the look for an owner of the game, the edit tried on the roster as it stands, the
  // shift lock, the roster read and changed under it, the save and the game's inventory.
  shifts::StepHow how;
  how.patience = *patience;
  how.waiting.wait = !NoWait();
  how.waiting.cancelled = StopRequested;
  how.waiting.told = [] { Say("waiting for another shift command that changes this game"); };
  shifts::RosterStep step;
  step.game = game;
  step.own = own;
  if (copy_from) {
    step.copy_from = &other;
    step.copy_from_name = *copy_from;
  }
  step.sides = sides;
  for (const KnownAs& entry : known)
    step.known_as.push_back({entry.source, entry.player, entry.other});
  const auto stepped = shifts::RunRosterStep(step, how);
  if (!stepped.ok())
    return Fail(stepped.status());
  if (stepped->outcome == shifts::StepOutcome::kNothingToDo) {
    std::cout << "the roster says that already: nothing is written\n" +
            (arguments.Flag("--show") ? Shown(stepped->roster) : "")
              << std::flush;
    return kDone;
  }
  // A roster that has its name is saved, whatever failed after that: the command says what failed, goes on
  // as after a save, and fails.
  int status = kDone;
  for (const std::string& failed : stepped->failed_after) {
    Say(failed);
    status = kFailed;
  }
  const shifts::Roster& saved = stepped->roster;
  std::cout << "saved the roster as revision " + std::to_string(saved.revision) + ": " + file.string() + "\n" +
          (arguments.Flag("--show") ? Shown(saved) : "")
            << std::flush;
  return status;
}
} // namespace hm::shifts_tool
