// A correction, its undo and redo, and a roster edit, each as one step: what a step that is done leaves and
// answers, a step with nothing to do, a step that is asked to write nothing, what a step refuses where the
// game changed since its caller's table was drawn, the shift lock held by another with and without waiting, a
// stop, an owner of the game, a document that changes between a step's look and its lock, a save whose
// file or directory cannot be flushed, and the other game's roster a roster step copies from, which the step
// leaves as it was handed. The test stands in for the system's `fsync`, so that the flush of one
// file or directory can fail. Every game, player and number is made up.
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftSteps.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace fs = std::filesystem;
using namespace hm::shifts;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-steps-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}
std::string Slurp(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}
void Spit(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// Every path below a directory, sorted, on one line.
std::string Tree(const fs::path& directory) {
  std::vector<std::string> paths;
  for (const auto& entry : fs::recursive_directory_iterator(directory))
    paths.push_back(entry.path().lexically_relative(directory).string());
  std::sort(paths.begin(), paths.end());
  std::string text;
  for (const std::string& path : paths)
    text += (text.empty() ? "" : " ") + path;
  return text;
}

// The directory or file whose flush the stand-in for `fsync` fails; empty: none.
std::string unflushable;

constexpr CorrectionSettings kCorrect{0.5, 6000};
constexpr char kStamp[] = "2026-12-29T18:04:11Z";
// An owner's record, as an operation that runs leaves one.
constexpr char kOwner[] =
    "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
    "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
    "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n";
constexpr char kOwned[] =
    "ABORTED: an operation owns this game: pipeline made-up-run on host-a, process 4242, since 2026-12-29T00:00:00Z. "
    "Try again when it has ended; if it has died, the desktop's Review ownership releases the game";

// The baseline's values.
VideoSettings Video() {
  VideoSettings settings;
  settings.trim_to_play = true;
  settings.lead_in_ms = 3000;
  settings.tail_ms = 5000;
  settings.maximum_stoppage_ms = 60000;
  settings.merge_gap_ms = 30000;
  settings.include_inferred = false;
  settings.minimum_confidence = 0.5;
  settings.routes = {"program_4k"};
  return settings;
}

int game_count = 0;
fs::path NewGame(const fs::path& scratch) {
  const fs::path game = scratch / ("root-" + std::to_string(++game_count)) / "game-a";
  fs::create_directories(game);
  return game;
}

struct S {
  int64_t start_s, end_s;
};
Player Of(const std::string& side, const std::string& number, const std::vector<S>& shifts) {
  Player player;
  player.side = side;
  player.number = number;
  for (const S& given : shifts) {
    Shift shift;
    shift.start_ms = given.start_s * 1000;
    shift.end_ms = given.end_s * 1000;
    player.shifts.push_back(shift);
  }
  return player;
}
ShiftList Imported(std::vector<Player> players) {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.source.kind = "imported";
  list.source.format = "table";
  list.source.sha256 = std::string(64, 'a');
  list.players = std::move(players);
  return list;
}
// The list every game of these cases has: home:17 with two shifts, away:9 with one.
ShiftList TheList() {
  return Imported({Of("home", "17", {{10, 40}, {100, 130}}), Of("away", "9", {{20, 50}})});
}
void SaveList(const fs::path& game, const ShiftList& list, const std::string& name = "imported-first") {
  const auto text = PrintShiftList(list);
  const auto lock = ShiftLock::Take(game, Waiting{});
  expect(text.ok() && lock.ok(), "a list is saved under the lock");
  if (text.ok() && lock.ok())
    expect((*lock)->Save(name + ".json", *text).ok(), name + " is saved");
}
fs::path GameWithList(const fs::path& scratch) {
  const fs::path game = NewGame(scratch);
  SaveList(game, TheList());
  return game;
}

// How a step of these cases waits: half a second of patience, and what it is told kept.
struct Told {
  std::vector<std::string> notes;
  int waits = 0, asked = 0;
};
StepHow How(Told* told = nullptr) {
  StepHow how;
  how.patience = std::chrono::milliseconds(500);
  if (told) {
    how.note = [told](const std::string& note) { told->notes.push_back(note); };
    how.waiting.told = [told] { ++told->waits; };
    how.waiting.cancelled = [told] {
      ++told->asked;
      return false;
    };
  }
  return how;
}

// A person's word: he was, or was not, on the ice from one second of the game to another.
CorrectionStep Word(
    const fs::path& game,
    bool on,
    int64_t start_s,
    int64_t end_s,
    const std::string& player = "home:17") {
  CorrectionStep step;
  step.game = game;
  step.request.verb = on ? CorrectionVerb::kOn : CorrectionVerb::kOff;
  step.request.player = *ParsePlayerKey(player);
  step.request.typed = {start_s * 1000, end_s * 1000};
  step.request.game_clock = true;
  step.request.created_utc = kStamp;
  return step;
}
CorrectionStep Back(const fs::path& game, bool undo) {
  CorrectionStep step;
  step.game = game;
  step.action = undo ? CorrectionStep::Action::kUndo : CorrectionStep::Action::kRedo;
  return step;
}
absl::StatusOr<CorrectionStepResult> Run(const CorrectionStep& step, const StepHow& how = How()) {
  return RunCorrectionStep(step, kCorrect, Video(), how);
}

// The rows of a game's inventory for its shift directory, as `path:producer`, on one line.
std::string Inventory(const fs::path& game) {
  const auto text =
      json::ReadFile(hm::game_storage::StateDirectory(game) / "manifest.json", size_t{1} << 24, "an inventory");
  if (!text.ok())
    return Said(text.status());
  const auto document = json::Parse(*text);
  if (!document.ok())
    return Said(document.status());
  std::string rows;
  const json::Node entries = document->Member("files");
  for (size_t i = 0; i < entries.Size(); ++i) {
    const json::Node entry = entries.Element(i);
    const std::string path = entry.Member("path").text();
    if (path.rfind("_hockeymon/shifts/", 0) == 0 && entry.Member("kind").text() == "file" &&
        path.find("/.lock") == std::string::npos)
      rows += (rows.empty() ? "" : " ") + path.substr(18) + ":" + entry.Member("producer").text();
  }
  return rows;
}

std::string States(const EffectiveList& effective, const std::string& player) {
  const EffectivePlayer* found = FindPlayer(effective, *ParsePlayerKey(player));
  std::string text;
  if (found)
    for (const EffectiveShift& shift : found->shifts)
      text += (text.empty() ? "" : " ") + std::to_string(shift.start_ms / 1000) + "-" +
          std::to_string(shift.end_ms / 1000) + ":" + ShiftStateName(shift.state);
  return text;
}
std::string Names(const std::vector<PlayerKey>& players) {
  std::string text;
  for (const PlayerKey& player : players)
    text += (text.empty() ? "" : " ") + PlayerName(player);
  return text;
}

// A statement of these cases, in seconds of the game.
Statement Row(StatementKind kind, const std::string& side, const std::string& number, int64_t start_s, int64_t end_s) {
  Statement statement;
  statement.kind = kind;
  statement.side = side;
  statement.number = number;
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = kStamp;
  return statement;
}
// Appends one action to a game's corrections as a command does, without a step.
void Append(const fs::path& game, const std::vector<Statement>& statements) {
  const auto lock = ShiftLock::Take(game, Waiting{});
  const auto loaded = LoadCorrections(CorrectionsPath(game));
  expect(lock.ok() && loaded.ok(), "the corrections are loaded under the lock");
  if (!lock.ok() || !loaded.ok())
    return;
  json::Node tree = CorrectionsTreeToEdit(*loaded);
  AppendAction(&tree, loaded->corrections, statements, Clock{});
  expect(SaveCorrections(lock->get(), game, *loaded, tree).ok(), "an action is appended");
}

// ---- A correction.

void ACorrection(const fs::path& scratch) {
  const fs::path game = GameWithList(scratch);
  const fs::path file = CorrectionsPath(game);

  // Done: the word is resolved against the list, appended, saved, and the inventory lists the corrections.
  Told told;
  auto done = Run(Word(game, true, 60, 90), How(&told));
  expect(done.ok(), "a word is a step: " + Said(done.status()));
  if (!done.ok())
    return;
  expect(done->outcome == StepOutcome::kSaved, "it is saved");
  same(
      done->said,
      "home:17 on the ice from 00:01:00.000 to 00:01:30.000 of the game, 30.000 s\n",
      "what the step says of its word");
  same(Names(done->players), "home:17", "whom it speaks of");
  same(done->chosen.name, "imported-first", "the list it worked on");
  expect(done->list.players.size() == 2, "the list itself");
  same(States(done->before, "home:17"), "10-40:imported 100-130:imported", "his shifts before the step");
  same(States(done->after, "home:17"), "10-40:imported 60-90:added 100-130:imported", "and after it");
  expect(done->videos.empty() && done->failed_after.empty(), "a game without videos; nothing failed after the save");
  expect(
      told.notes.empty() && told.waits == 0, "a game's first correction takes nothing on trust and waits for nobody");
  expect(told.asked == 1, "a stop is asked for once, before the save");
  auto loaded = LoadCorrections(file);
  expect(
      loaded.ok() && loaded->corrections.revision == 1 && loaded->corrections.statements.size() == 1,
      "the corrections hold the statement");
  if (loaded.ok() && loaded->corrections.statements.size() == 1) {
    const Statement& statement = loaded->corrections.statements[0];
    expect(
        statement.action == 1 && statement.kind == StatementKind::kOn && statement.side == "home" &&
            statement.number == "17" && statement.start_ms == 60000 && statement.end_ms == 90000 &&
            statement.created_utc == kStamp && !statement.undone,
        "as the word said it");
  }
  same(
      Inventory(game),
      "corrections.json:shifts imported-first.json:shifts",
      "the inventory lists the corrections, under the producer");
  same(
      Tree(ShiftDirectory(game)),
      ".lock corrections.json imported-first.json work",
      "the shift directory holds the two documents");

  // Nothing to do: the list says that already, and nothing is written. From now on one clock is on trust,
  // which the step says when it has read the two documents.
  const std::string before = Slurp(file);
  const std::string inventory = Slurp(hm::game_storage::StateDirectory(game) / "manifest.json");
  told = Told{};
  auto again = Run(Word(game, true, 60, 90), How(&told));
  expect(
      again.ok() && again->outcome == StepOutcome::kNothingToDo,
      "the same word again has nothing to do: " + Said(again.status()));
  if (again.ok()) {
    same(again->said, done->said, "it says what it resolved all the same");
    same(again->chosen.name, "imported-first", "and on which list");
    same(States(again->after, "home:17"), States(again->before, "home:17"), "the shifts are as they were");
    expect(again->failed_after.empty(), "nothing failed");
  }
  same(Slurp(file), before, "nothing is written");
  same(
      Slurp(hm::game_storage::StateDirectory(game) / "manifest.json"), inventory, "and the inventory is not refreshed");
  expect(
      told.notes.size() == 1 && told.notes[0].find("taken on trust") != std::string::npos,
      "that a clock is taken on trust is said");
  expect(told.asked == 0, "a step that writes nothing asks for no stop");
  // A word inside what is spoken for already is the same.
  again = Run(Word(game, true, 70, 80));
  expect(
      again.ok() && again->outcome == StepOutcome::kNothingToDo && Slurp(file) == before, "a word inside his own word");

  // Asked to write nothing: the step says what it would write.
  CorrectionStep planned = Word(game, false, 10, 40);
  planned.apply = false;
  auto plan = Run(planned);
  expect(
      plan.ok() && plan->outcome == StepOutcome::kPlanned,
      "a step that is asked to write nothing: " + Said(plan.status()));
  if (plan.ok()) {
    same(
        plan->said,
        "home:17 not on the ice from 00:00:10.000 to 00:00:40.000 of the game, 30.000 s\n",
        "what it would say");
    same(States(plan->after, "home:17"), "60-90:added 100-130:imported", "what it would leave");
  }
  same(Slurp(file), before, "nothing is written by it");
  planned = Word(game, true, 60, 90);
  planned.apply = false;
  plan = Run(planned);
  expect(
      plan.ok() && plan->outcome == StepOutcome::kNothingToDo,
      "what would change nothing is nothing to do, asked either way");

  // A second word, of two players; then undo and redo, which go by action.
  CorrectionStep give = Word(game, true, 0, 0);
  give.request = CorrectionRequest{};
  give.request.verb = CorrectionVerb::kGive;
  give.request.player = {"home", "17"};
  give.request.handle = {false, 1};
  give.request.other = {"home", "71"};
  give.request.created_utc = kStamp;
  auto given = Run(give);
  expect(given.ok() && given->outcome == StepOutcome::kSaved, "a shift is given away: " + Said(given.status()));
  if (given.ok()) {
    same(Names(given->players), "home:17 home:71", "a gift speaks of two players");
    expect(
        given->said.rfind("shift 1 of home:17 in the list imported-first: ", 0) == 0 &&
            given->said.find(": given to home:71\n") != std::string::npos,
        "what a gift says: " + given->said);
    same(States(given->after, "home:17"), "10-40:dropped 60-90:added 100-130:imported", "the giver's shift is dropped");
    same(States(given->after, "home:71"), "10-40:added", "the other player gains it");
  }
  auto undone = Run(Back(game, true));
  expect(
      undone.ok() && undone->outcome == StepOutcome::kSaved,
      "the last command is taken back: " + Said(undone.status()));
  if (undone.ok()) {
    same(
        undone->said,
        "took back action 2, 2 statements:\n  home:17: the shift found from 00:00:10.000 to 00:00:40.000 is not his\n"
        "  home:71 on the ice from 00:00:10.000 to 00:00:40.000\n",
        "what an undo says");
    same(Names(undone->players), "home:17 home:71", "whom the action spoke of");
    same(States(undone->before, "home:17"), "10-40:dropped 60-90:added 100-130:imported", "before the undo");
    same(States(undone->after, "home:17"), "10-40:imported 60-90:added 100-130:imported", "after it");
    same(States(undone->after, "home:71"), "", "the other player is without a shift again");
  }
  loaded = LoadCorrections(file);
  expect(
      loaded.ok() && loaded->corrections.revision == 3 && loaded->corrections.statements.size() == 3 &&
          loaded->corrections.statements[1].undone && loaded->corrections.statements[2].undone &&
          !loaded->corrections.statements[0].undone,
      "the statements stay in the file, marked");
  auto redone = Run(Back(game, false));
  expect(redone.ok() && redone->outcome == StepOutcome::kSaved, "and brought back: " + Said(redone.status()));
  if (redone.ok()) {
    expect(
        redone->said.rfind("brought back action 2, 2 statements:\n  home:17: the shift found", 0) == 0,
        "what a redo says: " + redone->said);
    same(States(redone->after, "home:71"), "10-40:added", "the gift stands again");
  }
  same(
      Said(Run(Back(game, false)).status()),
      "NOT_FOUND: the game's corrections hold no action that was undone and can be brought back: there is nothing to "
      "redo",
      "a second redo has nothing to bring back");
  // One statement is one statement.
  undone = Run(Back(game, true));
  undone = Run(Back(game, true));
  expect(
      undone.ok() &&
          undone->said == "took back action 1, 1 statement:\n  home:17 on the ice from 00:01:00.000 to 00:01:30.000\n",
      "an action of one statement: " + (undone.ok() ? undone->said : Said(undone.status())));
  const auto nothing_left = Run(Back(game, true));
  expect(
      nothing_left.status().code() == absl::StatusCode::kNotFound,
      "with every action taken back there is nothing to take back: " + Said(nothing_left.status()));

  // What the plan refuses is the step's answer, after what the person should read was said; nothing is written.
  const std::string now = Slurp(file);
  told = Told{};
  CorrectionStep none = give;
  none.request.handle = {false, 99};
  const auto refused = Run(none, How(&told));
  expect(
      refused.status().code() == absl::StatusCode::kInvalidArgument,
      "a shift the player has not: " + Said(refused.status()));
  expect(told.notes.size() == 1, "what is taken on trust was said before the refusal");
  same(Slurp(file), now, "a refused step writes nothing");
  CorrectionStep nobody = Word(game, true, 60, 90);
  nobody.request.verb = CorrectionVerb::kSameAs;
  nobody.request.other = {"away", "88"};
  same(
      Said(Run(nobody).status()),
      "NOT_FOUND: the list imported-first holds no player away:88",
      "a player the list has not");

  // Statements a caller plans against what the step read, as a sheet's are: one action.
  CorrectionStep sheet;
  sheet.game = game;
  sheet.action = CorrectionStep::Action::kStatements;
  std::string read_list;
  sheet.statements = [&](const ShownList& shown) -> absl::StatusOr<PlannedCorrection> {
    read_list = shown.chosen.name + " of " + std::to_string(shown.effective.players.size()) + " players, revision " +
        std::to_string(shown.corrections.corrections.revision);
    PlannedCorrection planned;
    for (const char* player : {"away:9", "home:17"}) {
      Statement statement;
      statement.kind = StatementKind::kOffSpan;
      statement.side = std::string(player).substr(0, 4);
      statement.number = std::string(player).substr(5);
      statement.start_ms = 100'000;
      statement.end_ms = 130'000;
      statement.created_utc = kStamp;
      planned.statements.push_back(statement);
      planned.players.push_back(*ParsePlayerKey(player));
    }
    planned.said = "a sheet's two rows";
    return planned;
  };
  const auto sheeted = Run(sheet);
  expect(
      sheeted.ok() && sheeted->outcome == StepOutcome::kSaved,
      "a caller's statements are appended: " + Said(sheeted.status()));
  same(
      read_list,
      "imported-first of 2 players, revision 6",
      "they are planned against what the step read under the lock");
  if (sheeted.ok()) {
    same(sheeted->said, "a sheet's two rows\n", "what the caller says of them, with its line end");
    same(Names(sheeted->players), "away:9 home:17", "whom the caller names");
    same(States(sheeted->after, "home:17"), "10-40:imported", "they are applied");
  }
  loaded = LoadCorrections(file);
  expect(
      loaded.ok() && loaded->corrections.statements.size() == 5 && loaded->corrections.statements[3].action == 3 &&
          loaded->corrections.statements[4].action == 3,
      "as one action");
  sheet.statements = [](const ShownList&) -> absl::StatusOr<PlannedCorrection> {
    return absl::FailedPreconditionError("the sheet was written for another list");
  };
  same(
      Said(Run(sheet).status()),
      "FAILED_PRECONDITION: the sheet was written for another list",
      "what the caller's plan refuses is the step's answer");

  // Which list: by name, by run, by the game's choice; a list the game has not.
  SaveList(game, TheList(), "shifts-4");
  CorrectionStep of_run = Word(game, true, 200, 230);
  of_run.run = 4;
  auto on_run = Run(of_run);
  expect(on_run.ok() && on_run->chosen.name == "shifts-4", "a run's list by its number: " + Said(on_run.status()));
  CorrectionStep named = Word(game, true, 300, 330);
  named.list = "imported-first";
  auto on_named = Run(named);
  expect(on_named.ok() && on_named->chosen.name == "imported-first", "a list by its name");
  auto chosen = Run(Word(game, true, 400, 430));
  expect(chosen.ok() && chosen->chosen.name == "shifts-4", "the game's choice is its detection");
  named.list = "imported-other";
  same(Said(Run(named).status()), "NOT_FOUND: the game has no list imported-other", "a list the game has not");
  of_run.run = 5;
  same(Said(Run(of_run).status()), "NOT_FOUND: the game has no list of run 5", "a run the game has no list of");

  // Whom an undone action spoke of: each player once, in the order first named, and two players of one number
  // on two sides are two players.
  const fs::path crowd = GameWithList(scratch);
  CorrectionStep rows;
  rows.game = crowd;
  rows.action = CorrectionStep::Action::kStatements;
  rows.statements = [](const ShownList&) -> absl::StatusOr<PlannedCorrection> {
    PlannedCorrection planned;
    planned.statements = {
        Row(StatementKind::kOffSpan, "home", "17", 100, 130),
        Row(StatementKind::kOffSpan, "away", "9", 20, 50),
        Row(StatementKind::kOn, "home", "17", 200, 230),
        Row(StatementKind::kOn, "away", "17", 300, 330)};
    planned.said = "four rows";
    return planned;
  };
  expect(Run(rows).ok(), "an action of four statements about three players");
  const auto crowd_undone = Run(Back(crowd, true));
  expect(crowd_undone.ok(), "it is taken back: " + Said(crowd_undone.status()));
  if (crowd_undone.ok())
    same(Names(crowd_undone->players), "home:17 away:9 away:17", "whom an undone action spoke of, each once");
  const auto crowd_redone = Run(Back(crowd, false));
  expect(crowd_redone.ok(), "and brought back: " + Said(crowd_redone.status()));
  if (crowd_redone.ok())
    same(Names(crowd_redone->players), "home:17 away:9 away:17", "whom a redone action speaks of");

  // One player is given another's shifts: the ones a video of the other holds, by the video's settings.
  CorrectionStep like = Word(GameWithList(scratch), true, 0, 0, "home:71");
  like.request.verb = CorrectionVerb::kSameAs;
  like.request.other = {"home", "17"};
  const auto alike = Run(like);
  expect(alike.ok() && alike->outcome == StepOutcome::kSaved, "the shifts of another player: " + Said(alike.status()));
  if (alike.ok()) {
    same(alike->said, "home:71 on the ice for the 2 shifts a video of home:17 holds\n", "what that says");
    same(States(alike->after, "home:71"), "10-40:added 100-130:added", "he has them");
  }

  // Undo and redo are written whatever they leave of the shifts. A word said twice: taking the second back
  // changes no shift, and the corrections still have to say that it is taken back.
  const fs::path twice = GameWithList(scratch);
  expect(Run(Word(twice, true, 200, 230)).ok(), "a word");
  Append(twice, {Row(StatementKind::kOn, "home", "17", 200, 230)});
  const auto second_back = Run(Back(twice, true));
  expect(
      second_back.ok() && second_back->outcome == StepOutcome::kSaved &&
          SameShifts(second_back->before, second_back->after),
      "an undo that changes no shift is saved all the same: " + Said(second_back.status()));
  loaded = LoadCorrections(CorrectionsPath(twice));
  expect(
      loaded.ok() && loaded->corrections.revision == 3 && loaded->corrections.statements.size() == 2 &&
          !loaded->corrections.statements[0].undone && loaded->corrections.statements[1].undone,
      "the corrections say that the second is taken back");
  const auto second_again = Run(Back(twice, false));
  expect(
      second_again.ok() && second_again->outcome == StepOutcome::kSaved &&
          SameShifts(second_again->before, second_again->after),
      "and so is the redo: " + Said(second_again.status()));
  loaded = LoadCorrections(CorrectionsPath(twice));
  expect(
      loaded.ok() && loaded->corrections.revision == 4 && !loaded->corrections.statements[1].undone,
      "the corrections say that it stands again");

  // The game's videos are read under the lock, handed back, and what a number is resolved through: the newest
  // video of the player shows his first shift where the list no longer has it.
  const fs::path filmed = GameWithList(scratch);
  const std::string video_name = "game-a-shifts-home-17-program_4k-3-v1.mp4";
  VideoSidecar sidecar;
  sidecar.side = "home";
  sidecar.number = "17";
  sidecar.form = "copy";
  sidecar.created_utc = kStamp;
  sidecar.duration_ms = 30'000;
  sidecar.plan_sha256 = std::string(64, 'b');
  sidecar.archive_name = "game-a-program_4k_output-with-audio-3.mp4";
  sidecar.list_name = "imported-first.json";
  sidecar.list_sha256 = std::string(64, 'c');
  sidecar.ranges = {{11'000, 41'000, 0}};
  VideoClip clip;
  clip.shift = 1;
  clip.id = "shift:home:17:11";
  clip.stay_start_ms = 11'000;
  clip.stay_end_ms = 41'000;
  clip.title = "Shift 1 of 2";
  sidecar.clips = {clip};
  const auto sidecar_text = PrintVideoSidecar(sidecar);
  expect(sidecar_text.ok(), "a video's sidecar: " + Said(sidecar_text.status()));
  if (sidecar_text.ok()) {
    Spit(filmed / kVideoDirectory / video_name, "a video");
    Spit(filmed / kVideoDirectory / (video_name + kVideoSidecarSuffix), *sidecar_text);
    CorrectionStep drop = Word(filmed, true, 0, 0);
    drop.request = CorrectionRequest{};
    drop.request.verb = CorrectionVerb::kDrop;
    drop.request.player = {"home", "17"};
    drop.request.handle = {false, 1};
    drop.request.created_utc = kStamp;
    const auto moved = Run(drop);
    expect(
        moved.status().code() == absl::StatusCode::kFailedPrecondition &&
            moved.status().message().find(": the list changed since that video was cut. ") != std::string_view::npos &&
            moved.status().message().find(" in " + video_name + ", the newest video of his") != std::string_view::npos,
        "a number the player's newest video shows elsewhere: " + Said(moved.status()));
    expect(!fs::exists(CorrectionsPath(filmed)), "nothing is written");
    const auto timed = Run(Word(filmed, true, 200, 230));
    expect(
        timed.ok() && timed->videos.size() == 1 && timed->videos[0].file_name == video_name && timed->videos[0].present,
        "the step hands back the game's videos as it found them: " + Said(timed.status()));
  }
}

// ---- What a step refuses.

void WhereTheGameChanged(const fs::path& scratch) {
  const fs::path game = GameWithList(scratch);
  const fs::path file = CorrectionsPath(game);

  // A table is drawn; the step is told what it was drawn from.
  auto shown = OpenShownList(game, "", std::nullopt, kCorrect);
  expect(shown.ok(), "the list is shown: " + Said(shown.status()));
  if (!shown.ok())
    return;
  CorrectionStep step = Word(game, true, 60, 90);
  step.drawn_from = &*shown;
  // The basis names the list: another name beside it is not read.
  step.list = "imported-other";
  step.run = 7;
  auto done = Run(step);
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved && done->chosen.name == "imported-first",
      "a step on what the table was drawn from: " + Said(done.status()));
  expect(
      shown->corrections.sha256.empty() && !shown->corrections.document &&
          shown->effective.players[0].shifts.size() == 2,
      "what the table was drawn from is as it was");

  // The corrections changed since: the step's own save was the change. Refused as a competing save is, with
  // nothing written.
  const std::string saved = Slurp(file);
  CorrectionStep second = Word(game, false, 100, 130);
  second.drawn_from = &*shown;
  same(
      Said(Run(second).status()),
      "ABORTED: Another editor saved these corrections. Reopen before saving.",
      "a word said of an older table");
  same(Slurp(file), saved, "nothing is written");
  // Read again, the same word is a step.
  auto reopened = OpenShownList(game, "", std::nullopt, kCorrect);
  second.drawn_from = &*reopened;
  done = Run(second);
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved,
      "the same word on the table drawn anew: " + Said(done.status()));
  expect(
      reopened->corrections.corrections.statements.size() == 1 && json::Print(reopened->corrections.document) == saved,
      "the basis is only compared: its tree is what was loaded");
  // Undo and redo are steps of the same kind.
  CorrectionStep back = Back(game, true);
  back.drawn_from = &*reopened;
  same(
      Said(Run(back).status()),
      "ABORTED: Another editor saved these corrections. Reopen before saving.",
      "an undo of an older table");
  reopened = OpenShownList(game, "", std::nullopt, kCorrect);
  back.drawn_from = &*reopened;
  done = Run(back);
  expect(
      done.ok() && done->said.rfind("took back action 2, 1 statement:", 0) == 0,
      "an undo of the table as it stands: " + Said(done.status()));
  // Corrections that are gone since are a change too, and so are corrections a game gained.
  reopened = OpenShownList(game, "", std::nullopt, kCorrect);
  const std::string kept = Slurp(file);
  fs::remove(file);
  second.drawn_from = &*reopened;
  same(
      Said(Run(second).status()),
      "ABORTED: Another editor saved these corrections. Reopen before saving.",
      "corrections that are gone since");
  expect(!fs::exists(file), "nothing is written in their place");
  second.drawn_from = &*shown;
  Spit(file, kept);
  same(
      Said(Run(second).status()),
      "ABORTED: Another editor saved these corrections. Reopen before saving.",
      "corrections a game gained since");

  // The list changed since: a solve or an import replaced it. Refused by the list's name, nothing written.
  reopened = OpenShownList(game, "", std::nullopt, kCorrect);
  ShiftList other = TheList();
  other.players[0].shifts[0].end_ms = 41'000;
  SaveList(game, other);
  second.drawn_from = &*reopened;
  const std::string before = Slurp(file);
  same(
      Said(Run(second).status()),
      "ABORTED: The list imported-first changed since it was read. Reopen before saving.",
      "a list that was replaced since");
  same(Slurp(file), before, "nothing is written");
  CorrectionStep undo = Back(game, false);
  undo.drawn_from = &*reopened;
  same(
      Said(Run(undo).status()),
      "ABORTED: The list imported-first changed since it was read. Reopen before saving.",
      "a redo of a list that was replaced");
  // The same bytes under the same name are the same list.
  SaveList(game, TheList());
  done = Run(second);
  expect(done.ok(), "a list written again with its own bytes is the list that was read: " + Said(done.status()));
  // A list that is gone since is said as a list the game has not.
  reopened = OpenShownList(game, "", std::nullopt, kCorrect);
  fs::remove(ListPath(game, "imported-first"));
  second.drawn_from = &*reopened;
  same(Said(Run(second).status()), "NOT_FOUND: the game has no list imported-first", "a list that is gone since");

  // A writer that ignores the lock changes the corrections while the step holds it: what cannot be read of them
  // when the step compares them is the step's answer. The step has just said that a clock is taken on trust,
  // and the case changes the file there.
  const fs::path racing = GameWithList(scratch);
  const fs::path raced = CorrectionsPath(racing);
  expect(Run(Word(racing, true, 60, 90)).ok(), "a first correction");
  const auto table = OpenShownList(racing, "", std::nullopt, kCorrect);
  const std::string good = Slurp(raced);
  CorrectionStep late = Word(racing, false, 100, 130);
  late.drawn_from = &*table;
  StepHow noted = How();
  noted.note = [&](const std::string&) { Spit(raced, std::string(kMaximumCorrectionsBytes + 1, ' ')); };
  same(
      Said(Run(late, noted).status()),
      "INVALID_ARGUMENT: " + raced.string() + " is larger than a game's corrections (" +
          std::to_string(kMaximumCorrectionsBytes) + " bytes at most)",
      "corrections that cannot be read when the step compares them");
  Spit(raced, good);
  expect(Run(late).ok(), "read as they were again, the step is done");

  // A list that does not read is refused by its file, under the lock, and nothing is written.
  const fs::path torn = GameWithList(scratch);
  const fs::path torn_list = ListPath(torn, "imported-first");
  Spit(torn_list, "{ not a list");
  const auto unread = Run(Word(torn, true, 60, 90));
  expect(
      !unread.ok() && unread.status().message().rfind(torn_list.string() + ": ", 0) == 0,
      "a list that does not read: " + Said(unread.status()));
  expect(!fs::exists(CorrectionsPath(torn)), "nothing is written");

  // A caller without a table is refused for neither: the step works on what the game holds.
  const fs::path plain = GameWithList(scratch);
  expect(
      Run(Word(plain, true, 60, 90)).ok() && Run(Word(plain, false, 100, 130)).ok() && Run(Back(plain, true)).ok(),
      "three steps of a caller that shows nothing first");
}

void TheLockAndAStop(const fs::path& scratch) {
  const fs::path game = GameWithList(scratch);
  const fs::path file = CorrectionsPath(game);
  const std::string lock_file = (ShiftDirectory(game) / ".lock").string();

  // Another shift command holds the lock. Without waiting the step is told to try later, at once.
  auto held = ShiftLock::Take(game, Waiting{});
  expect(held.ok(), "the lock is held");
  StepHow how = How();
  how.waiting.wait = false;
  same(
      Said(Run(Word(game, true, 60, 90), how).status()),
      "ABORTED: another shift command holds this game's shift lock, " + lock_file,
      "the lock held, and no waiting");
  expect(!fs::exists(file), "nothing is written");
  // Waiting, a stop ends the wait.
  Told told;
  how = How(&told);
  how.waiting.cancelled = [&] { return ++told.asked >= 3; };
  same(
      Said(Run(Word(game, true, 60, 90), how).status()),
      "CANCELLED: stopped while waiting for the shift lock",
      "a stop while the lock is waited for");
  expect(told.asked == 3 && !fs::exists(file), "the wait asked for a stop until it was told one; nothing is written");
  // Waiting, the step is done when the lock is free; it is told once a second that it waits.
  told = Told{};
  how = How(&told);
  const auto began = std::chrono::steady_clock::now();
  how.waiting.cancelled = [&] {
    ++told.asked;
    if (held->get() && std::chrono::steady_clock::now() - began > std::chrono::milliseconds(1300))
      held->reset();
    return false;
  };
  auto done = Run(Word(game, true, 60, 90), how);
  expect(done.ok() && done->outcome == StepOutcome::kSaved, "a step that waited is done: " + Said(done.status()));
  expect(told.waits >= 1 && told.asked > 3, "it was told that it waits");
  expect(fs::exists(file), "and has written");

  // A stop that comes before the save: the step has the lock and has planned, and writes nothing.
  const std::string before = Slurp(file);
  how = How();
  int asked = 0;
  how.waiting.cancelled = [&] { return ++asked >= 1; };
  same(
      Said(Run(Word(game, false, 100, 130), how).status()),
      "CANCELLED: stopped before anything was written",
      "a stop before the save");
  same(Slurp(file), before, "nothing is written");
  expect(asked == 1, "the stop was asked for once");
  // The lock is free again afterwards: a step that was refused under it has given it back.
  how = How();
  how.waiting.wait = false;
  expect(Run(Word(game, false, 100, 130), how).ok(), "the lock is given back by a step that was stopped");

  // An operation owns the game: nothing is written, whatever the step.
  Spit(hm::game_storage::StateDirectory(game) / "game-operation.yaml", kOwner);
  const std::string owned = Slurp(file);
  same(Said(Run(Word(game, true, 200, 230)).status()), kOwned, "a game an operation owns");
  same(Said(Run(Back(game, true)).status()), kOwned, "an undo in such a game");
  same(Slurp(file), owned, "nothing is written");
  fs::remove(hm::game_storage::StateDirectory(game) / "game-operation.yaml");

  // A step that is refused for its list leaves a game without private state as it was.
  const fs::path bare = NewGame(scratch);
  Spit(bare / "notes.txt", "a game");
  for (const CorrectionStep& step : {Word(bare, true, 60, 90), Back(bare, true), Back(bare, false)})
    same(Said(Run(step).status()), "NOT_FOUND: the game has no shift list", "a game without a list");
  same(Tree(bare), "notes.txt", "a game without state gains none");
}

void AfterTheName(const fs::path& scratch) {
  const fs::path game = GameWithList(scratch);
  const fs::path file = CorrectionsPath(game);
  const fs::path shifts = ShiftDirectory(game);
  const std::string unflushed = file.string() +
      " holds the whole document and has its name, but a step after that failed: cannot synchronize " +
      shifts.string() + ": Input/output error. The file is left as it is";
  expect(Run(Word(game, true, 60, 90)).ok(), "a first word");

  // The flush of the directory fails after the corrections have their name: they are saved, the step goes on
  // as after a save and says what failed.
  unflushable = shifts.string();
  auto done = Run(Word(game, false, 100, 130));
  unflushable.clear();
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved, "a save whose flush fails is a save: " + Said(done.status()));
  if (done.ok()) {
    expect(done->failed_after.size() == 1, "one thing failed after the name");
    if (done->failed_after.size() == 1)
      same(done->failed_after[0], unflushed, "what failed");
    same(States(done->after, "home:17"), "10-40:imported 60-90:added", "the result is the step's");
    same(
        done->said,
        "home:17 not on the ice from 00:01:40.000 to 00:02:10.000 of the game, 30.000 s\n",
        "and what it says");
  }
  auto loaded = LoadCorrections(file);
  expect(
      loaded.ok() && loaded->corrections.revision == 2 && loaded->corrections.statements.size() == 2,
      "the corrections hold the statement");
  same(
      Inventory(game), "corrections.json:shifts imported-first.json:shifts", "the inventory is refreshed all the same");
  same(Tree(shifts / "work"), "", "nothing is left in the work directory");
  // So with an undo.
  unflushable = shifts.string();
  done = Run(Back(game, true));
  unflushable.clear();
  expect(
      done.ok() && done->failed_after.size() == 1 && done->failed_after[0] == unflushed &&
          done->said.rfind("took back action 2", 0) == 0,
      "an undo whose flush fails is taken back, and says so: " + Said(done.status()));

  // The inventory cannot be refreshed: the corrections are saved, and the step says that.
  fs::remove(hm::game_storage::StateDirectory(game) / ".manifest.lock");
  fs::create_directory(hm::game_storage::StateDirectory(game) / ".manifest.lock");
  done = Run(Word(game, true, 200, 230));
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved && done->failed_after.size() == 1,
      "a save the inventory does not list: " + Said(done.status()));
  if (done.ok() && done->failed_after.size() == 1)
    expect(
        done->failed_after[0].rfind(
            "the corrections are saved, but the game's inventory could not be refreshed: ", 0) == 0 &&
            done->failed_after[0].size() > 80,
        "what failed: " + done->failed_after[0]);
  // Both: each is said, the flush first.
  unflushable = shifts.string();
  done = Run(Word(game, true, 300, 330));
  unflushable.clear();
  expect(done.ok() && done->failed_after.size() == 2, "both failures: " + Said(done.status()));
  if (done.ok() && done->failed_after.size() == 2) {
    same(done->failed_after[0], unflushed, "the flush first");
    expect(
        done->failed_after[1].rfind(
            "the corrections are saved, but the game's inventory could not be refreshed: ", 0) == 0,
        "then the inventory");
  }
  loaded = LoadCorrections(file);
  expect(loaded.ok() && loaded->corrections.statements.size() == 4, "every one of those steps wrote its statement");
  // A step that writes nothing does not look at the inventory.
  auto again = Run(Word(game, true, 300, 330));
  expect(
      again.ok() && again->outcome == StepOutcome::kNothingToDo && again->failed_after.empty(),
      "a step with nothing to do fails at nothing");
  CorrectionStep planned = Word(game, true, 500, 530);
  planned.apply = false;
  again = Run(planned);
  expect(
      again.ok() && again->outcome == StepOutcome::kPlanned && again->failed_after.empty(),
      "nor does a step that is asked to write nothing");

  // What the save refuses of the document is the step's answer, asked to write or not: corrections that
  // hold as many statements as a document may.
  const fs::path full = GameWithList(scratch);
  {
    const auto lock = ShiftLock::Take(full, Waiting{});
    auto none = LoadCorrections(CorrectionsPath(full));
    json::Node tree = CorrectionsTreeToEdit(*none);
    // One word said as often as a document holds statements: the list that is made of them stays one shift,
    // so that no case here pays for thousands.
    Statement statement;
    statement.kind = StatementKind::kOn;
    statement.side = "away";
    statement.number = "9";
    statement.start_ms = 1'000'000;
    statement.end_ms = 1'000'010;
    statement.created_utc = kStamp;
    const std::vector<Statement> many(kMaximumStatements, statement);
    AppendAction(&tree, none->corrections, many, Clock{});
    expect(
        SaveCorrections(lock->get(), full, *none, tree).ok(), "corrections of as many statements as a document holds");
  }
  const std::string at_the_limit = Slurp(CorrectionsPath(full));
  CorrectionStep one_more = Word(full, true, 60, 90);
  const auto too_many = Run(one_more);
  expect(
      too_many.status().code() == absl::StatusCode::kInvalidArgument,
      "one statement more is refused by the save: " + Said(too_many.status()));
  one_more.apply = false;
  same(
      Said(Run(one_more).status()),
      Said(too_many.status()),
      "and by a step that is asked to write nothing, in the save's words");
  same(Slurp(CorrectionsPath(full)), at_the_limit, "nothing is written either way");
  // What is not written is not held to the document's rules: a word the list says already is nothing to do in
  // corrections that are full, asked to write or not.
  CorrectionStep said_already = Word(full, true, 0, 0, "away:9");
  said_already.request.typed = {1'000'000, 1'000'010};
  for (const bool apply : {false, true}) {
    said_already.apply = apply;
    const auto nothing = Run(said_already);
    expect(
        nothing.ok() && nothing->outcome == StepOutcome::kNothingToDo,
        "a word that changes nothing, in corrections that are full: " + Said(nothing.status()));
  }
  // A stop goes before the save and what it refuses: the step that is told to stop asks the save nothing.
  one_more.apply = true;
  StepHow stopping = How();
  int asked = 0;
  stopping.waiting.cancelled = [&] { return ++asked >= 1; };
  same(
      Said(Run(one_more, stopping).status()),
      "CANCELLED: stopped before anything was written",
      "a stop before a save that would be refused");
  same(Slurp(CorrectionsPath(full)), at_the_limit, "and nothing is written");
}

// ---- An edit of the roster.

RosterStep Sides(const fs::path& game, const std::string& home, const std::string& away = "") {
  RosterStep step;
  step.game = game;
  if (!home.empty())
    step.sides.emplace_back("home", *ParseRosterSide(home));
  if (!away.empty())
    step.sides.emplace_back("away", *ParseRosterSide(away));
  return step;
}
std::string Side(const Roster& roster, const std::string& side) {
  return PrintRosterSide(roster.side(side));
}

void ARoster(const fs::path& scratch) {
  const fs::path game = NewGame(scratch);
  const fs::path file = RosterPath(game);

  // Done: a side is typed, the roster saved, the inventory refreshed.
  RosterStep step = Sides(game, "4,8,17,g31");
  step.own = "home";
  auto done = RunRosterStep(step, How());
  expect(done.ok() && done->outcome == StepOutcome::kSaved, "a roster is typed: " + Said(done.status()));
  if (!done.ok())
    return;
  expect(
      done->roster.revision == 1 && done->roster.own == "home" && done->failed_after.empty(),
      "its first revision, with its own side");
  same(Side(done->roster, "home"), "4,8,17,g31", "the side as it was saved");
  auto loaded = LoadRoster(file);
  expect(
      loaded.ok() && loaded->roster.revision == 1 && Side(loaded->roster, "home") == "4,8,17,g31" &&
          loaded->roster.own == "home",
      "the file holds it");
  same(Inventory(game), "roster.json:shifts", "the inventory lists the roster");

  // Nothing to do: the roster says that already.
  const std::string before = Slurp(file);
  const std::string inventory = Slurp(hm::game_storage::StateDirectory(game) / "manifest.json");
  auto again = RunRosterStep(step, How());
  expect(again.ok() && again->outcome == StepOutcome::kNothingToDo, "the same edit again: " + Said(again.status()));
  if (again.ok())
    expect(
        again->roster.revision == 1 && Side(again->roster, "home") == "4,8,17,g31" && again->failed_after.empty(),
        "the roster as the game holds it");
  same(Slurp(file), before, "nothing is written");
  same(
      Slurp(hm::game_storage::StateDirectory(game) / "manifest.json"), inventory, "and the inventory is not refreshed");
  RosterStep own_again;
  own_again.game = game;
  own_again.own = "home";
  again = RunRosterStep(own_again, How());
  expect(again.ok() && again->outcome == StepOutcome::kNothingToDo && Slurp(file) == before, "the own side said again");

  // The edit's order: the own side, the other game's players, the sides typed, what another source calls a
  // player, of the sides as the step leaves them.
  const fs::path other_game = NewGame(scratch);
  RosterStep other = Sides(other_game, "7,9", "22,44,g1");
  other.own = "away";
  expect(RunRosterStep(other, How()).ok(), "another game's roster");
  const auto other_roster = LoadRoster(RosterPath(other_game));
  RosterStep copy;
  copy.game = game;
  copy.own = "away";
  copy.copy_from = &*other_roster;
  copy.copy_from_name = other_game.string();
  copy.known_as = {{"scoresheet", {"away", "22"}, "52"}};
  done = RunRosterStep(copy, How());
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved,
      "the other game's own players are copied: " + Said(done.status()));
  if (done.ok()) {
    expect(
        done->roster.revision == 2 && done->roster.own == "away", "the own side is said first, and is where they go");
    same(Side(done->roster, "away"), "22,44,g1", "the other game's own side, here on the own side");
    same(Side(done->roster, "home"), "4,8,17,g31", "the other side stays");
    expect(
        done->roster.away[0].scoresheet == "52",
        "what a scoresheet calls a copied player is said of the side as the step leaves it");
  }
  // A side typed in the same step goes over what was copied.
  RosterStep both = copy;
  both.known_as.clear();
  both.sides.emplace_back("away", *ParseRosterSide("3,5"));
  done = RunRosterStep(both, How());
  expect(
      done.ok() && Side(done->roster, "away") == "3,5",
      "a side typed in the step goes over the copied one: " + Said(done.status()));

  // What the edit refuses is the step's answer, with nothing written.
  const std::string kept = Slurp(file);
  RosterStep unknown;
  unknown.game = game;
  unknown.known_as = {{"scoresheet", {"home", "99"}, "12"}};
  const auto refused = RunRosterStep(unknown, How());
  expect(
      refused.status().code() == absl::StatusCode::kNotFound, "a player the side has not: " + Said(refused.status()));
  RosterStep ownerless;
  ownerless.game = other_game;
  const auto no_own = LoadRoster(file);
  RosterStep from_ownerless = Sides(NewGame(scratch), "");
  from_ownerless.copy_from = &*no_own;
  from_ownerless.copy_from_name = "the-other-game";
  same(
      Said(RunRosterStep(from_ownerless, How()).status()),
      "FAILED_PRECONDITION: this game's roster says no own side to copy the other game's own players to: say it with "
      "--own SIDE",
      "a copy into a game that says no own side");
  expect(
      !fs::exists(hm::game_storage::StateDirectory(from_ownerless.game)),
      "a step refused for its edit leaves a game without state as it was");
  // The other game's roster says no own side: refused by the other game's name.
  const fs::path sideless = NewGame(scratch);
  expect(RunRosterStep(Sides(sideless, "1,2"), How()).ok(), "a roster without an own side");
  const auto sideless_roster = LoadRoster(RosterPath(sideless));
  RosterStep from_sideless;
  from_sideless.game = game;
  from_sideless.copy_from = &*sideless_roster;
  from_sideless.copy_from_name = "the-other-game";
  const auto no_side = RunRosterStep(from_sideless, How());
  expect(
      no_side.status().code() == absl::StatusCode::kFailedPrecondition &&
          no_side.status().message().rfind("the-other-game: ", 0) == 0,
      "a copy from a roster without an own side is refused by that game's name: " + Said(no_side.status()));
  same(Slurp(file), kept, "nothing is written by a refused edit");

  // A table is drawn from the roster; the step is refused where the roster changed since, as a competing save
  // is, before it takes the lock and under it.
  const auto drawn = LoadRoster(file);
  RosterStep edit = Sides(game, "4,8,17,22,g31");
  edit.drawn_from = &*drawn;
  done = RunRosterStep(edit, How());
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved,
      "an edit of the roster the table was drawn from: " + Said(done.status()));
  expect(drawn->roster.home.size() == 4 && json::Print(drawn->document) == kept, "the basis is only compared");
  const std::string saved = Slurp(file);
  edit = Sides(game, "4,8");
  edit.drawn_from = &*drawn;
  same(
      Said(RunRosterStep(edit, How()).status()),
      "ABORTED: Another editor saved this roster. Reopen before saving.",
      "an edit of an older table");
  same(Slurp(file), saved, "nothing is written");
  // An edit that would change nothing is refused all the same: the table is not the game's roster.
  edit = Sides(game, "4,8,17,22,g31");
  edit.drawn_from = &*drawn;
  same(
      Said(RunRosterStep(edit, How()).status()),
      "ABORTED: Another editor saved this roster. Reopen before saving.",
      "an older table whose edit the game has already");
  const auto fresh = LoadRoster(file);
  edit.drawn_from = &*fresh;
  again = RunRosterStep(edit, How());
  expect(
      again.ok() && again->outcome == StepOutcome::kNothingToDo, "the same on the table drawn anew has nothing to do");
  // A game that had no roster when the table was drawn, and has one now.
  const fs::path young = NewGame(scratch);
  const auto none = LoadRoster(RosterPath(young));
  expect(none.ok() && none->sha256.empty(), "a game without a roster loads as one without");
  RosterStep first = Sides(young, "1,2");
  first.drawn_from = &*none;
  expect(RunRosterStep(first, How()).ok(), "the first roster, on a table that showed none");
  first = Sides(young, "1,2,3");
  first.drawn_from = &*none;
  same(
      Said(RunRosterStep(first, How()).status()),
      "ABORTED: Another editor saved this roster. Reopen before saving.",
      "a roster the game gained since");
  // The roster changes between the step's first look and its lock: refused under the lock.
  const auto looked = LoadRoster(RosterPath(young));
  first.drawn_from = &*looked;
  auto held = ShiftLock::Take(young, Waiting{});
  StepHow how = How();
  bool changed = false;
  how.waiting.cancelled = [&] {
    if (!changed) {
      // Another editor's save, while this step waits for the lock.
      Spit(RosterPath(young), Slurp(file));
      changed = true;
      held->reset();
    }
    return false;
  };
  same(
      Said(RunRosterStep(first, how).status()),
      "ABORTED: Another editor saved this roster. Reopen before saving.",
      "a roster that changed while the step waited for the lock");
  expect(changed && Slurp(RosterPath(young)) == Slurp(file), "the other editor's roster stands");

  // The lock, a stop, an owner.
  held = ShiftLock::Take(game, Waiting{});
  how = How();
  how.waiting.wait = false;
  same(
      Said(RunRosterStep(Sides(game, "6"), how).status()),
      "ABORTED: another shift command holds this game's shift lock, " + (ShiftDirectory(game) / ".lock").string(),
      "the lock held, and no waiting");
  how = How();
  int asked = 0;
  how.waiting.cancelled = [&] { return ++asked >= 2; };
  same(
      Said(RunRosterStep(Sides(game, "6"), how).status()),
      "CANCELLED: stopped while waiting for the shift lock",
      "a stop while the lock is waited for");
  held->reset();
  asked = 0;
  how.waiting.cancelled = [&] { return ++asked >= 1; };
  same(
      Said(RunRosterStep(Sides(game, "6"), how).status()),
      "CANCELLED: stopped before anything was written",
      "a stop before the save");
  expect(asked == 1, "asked for once");
  same(Slurp(file), saved, "nothing is written by any of the three");
  Spit(hm::game_storage::StateDirectory(game) / "game-operation.yaml", kOwner);
  same(Said(RunRosterStep(Sides(game, "6"), How()).status()), kOwned, "a game an operation owns");
  fs::remove(hm::game_storage::StateDirectory(game) / "game-operation.yaml");
  same(Slurp(file), saved, "nothing is written");

  // After the name: the flush of the directory, the inventory, and both.
  const fs::path shifts = ShiftDirectory(game);
  const std::string unflushed = file.string() +
      " holds the whole document and has its name, but a step after that failed: cannot synchronize " +
      shifts.string() + ": Input/output error. The file is left as it is";
  unflushable = shifts.string();
  done = RunRosterStep(Sides(game, "6"), How());
  unflushable.clear();
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved && done->failed_after.size() == 1,
      "a roster whose flush fails is saved: " + Said(done.status()));
  if (done.ok() && done->failed_after.size() == 1) {
    same(done->failed_after[0], unflushed, "what failed");
    expect(done->roster.revision == 5 && Side(done->roster, "home") == "6", "the roster as it was saved");
  }
  expect(Side(LoadRoster(file)->roster, "home") == "6", "the file holds it");
  fs::remove(hm::game_storage::StateDirectory(game) / ".manifest.lock");
  fs::create_directory(hm::game_storage::StateDirectory(game) / ".manifest.lock");
  done = RunRosterStep(Sides(game, "6,7"), How());
  expect(
      done.ok() && done->failed_after.size() == 1 &&
          done->failed_after[0].rfind("the roster is saved, but the game's inventory could not be refreshed: ", 0) == 0,
      "a roster the inventory does not list: " + Said(done.status()));
  unflushable = shifts.string();
  done = RunRosterStep(Sides(game, "6,7,8"), How());
  unflushable.clear();
  expect(
      done.ok() && done->failed_after.size() == 2 && done->failed_after[0] == unflushed &&
          done->failed_after[1].rfind("the roster is saved, but", 0) == 0,
      "both, the flush first: " + Said(done.status()));
  again = RunRosterStep(Sides(game, "6,7,8"), How());
  expect(
      again.ok() && again->outcome == StepOutcome::kNothingToDo && again->failed_after.empty(),
      "an edit with nothing to do fails at nothing");
  // Before the name: the staged roster cannot be synchronized. Nothing is saved, and the step fails with that.
  const fs::path staged = shifts / "work" / "roster.json.tmp";
  unflushable = staged.string();
  const auto unsynced = RunRosterStep(Sides(game, "6,7,8,9"), How());
  unflushable.clear();
  expect(
      !unsynced.ok() &&
          unsynced.status().message().find("cannot synchronize " + staged.string()) != std::string_view::npos,
      "a roster whose staged file cannot be synchronized is not saved: " + Said(unsynced.status()));
  expect(Side(LoadRoster(file)->roster, "home") == "6,7,8", "the roster is as it was");
  same(Tree(shifts / "work"), "", "nothing is left in the work directory");
}

void ARosterThatChanged(const fs::path& scratch) {
  // A roster that only says its own side so far has its two sides to come: it is saved with both, empty.
  const fs::path owned_only = NewGame(scratch);
  RosterStep only_own;
  only_own.game = owned_only;
  only_own.own = "away";
  auto done = RunRosterStep(only_own, How());
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved && done->roster.own == "away" && done->roster.home.empty() &&
          done->roster.away.empty(),
      "a roster of an own side alone: " + Said(done.status()));
  expect(Slurp(RosterPath(owned_only)).find("\"teams\"") != std::string::npos, "the document has its sides, empty");

  // What another source calls a player: every entry of a step.
  const fs::path called = NewGame(scratch);
  RosterStep names = Sides(called, "4,8,17");
  names.known_as = {{"scoresheet", {"home", "4"}, "44"}, {"analyst", {"home", "8"}, "88"}};
  done = RunRosterStep(names, How());
  expect(
      done.ok() && done->roster.home.size() == 3 && done->roster.home[0].scoresheet == "44" &&
          done->roster.home[1].analyst == "88",
      "two entries of what other sources call a player: " + Said(done.status()));

  // What the save would refuse of the document is refused before the lock is taken: a game without private
  // state gains none.
  const fs::path bare = NewGame(scratch);
  RosterStep north;
  north.game = bare;
  north.own = "north";
  const auto no_such_side = RunRosterStep(north, How());
  expect(
      no_such_side.status().code() == absl::StatusCode::kInvalidArgument &&
          no_such_side.status().message().rfind("the roster to save: ", 0) == 0,
      "an own side that is no side: " + Said(no_such_side.status()));
  expect(!fs::exists(hm::game_storage::StateDirectory(bare)), "a step the save would refuse leaves no state");

  // A roster that does not read is refused by its file.
  const fs::path torn = NewGame(scratch);
  const fs::path torn_file = RosterPath(torn);
  Spit(torn_file, "{ not a roster");
  const auto unread = RunRosterStep(Sides(torn, "1,2"), How());
  expect(
      !unread.ok() && unread.status().message().rfind(torn_file.string() + ": ", 0) == 0,
      "a roster that does not read: " + Said(unread.status()));
  same(Slurp(torn_file), "{ not a roster", "it is left as it is");

  // The table's roster is gone with the game's private state: refused before the lock, so the game gains no
  // state for the asking.
  const fs::path emptied = NewGame(scratch);
  expect(RunRosterStep(Sides(emptied, "1,2"), How()).ok(), "a roster");
  const auto had = LoadRoster(RosterPath(emptied));
  fs::remove_all(hm::game_storage::StateDirectory(emptied));
  RosterStep stale = Sides(emptied, "1,2,3");
  stale.drawn_from = &*had;
  same(
      Said(RunRosterStep(stale, How()).status()),
      "ABORTED: Another editor saved this roster. Reopen before saving.",
      "a roster that is gone since the table was drawn");
  expect(!fs::exists(hm::game_storage::StateDirectory(emptied)), "a step refused before the lock leaves no state");

  // The table's roster cannot be read any more: what the read refuses is the step's answer.
  const fs::path grown = NewGame(scratch);
  const fs::path grown_file = RosterPath(grown);
  expect(RunRosterStep(Sides(grown, "1,2"), How()).ok(), "a roster");
  const auto small = LoadRoster(grown_file);
  Spit(grown_file, std::string(kMaximumRosterBytes + 1, ' '));
  RosterStep on_grown = Sides(grown, "1,2,3");
  on_grown.drawn_from = &*small;
  same(
      Said(RunRosterStep(on_grown, How()).status()),
      "INVALID_ARGUMENT: " + grown_file.string() + " is larger than a game's roster (" +
          std::to_string(kMaximumRosterBytes) + " bytes at most)",
      "a roster that cannot be read when the step compares it");

  // Another command saves between the step's first look and its lock. The step reads the roster again under
  // the lock, and what it finds there is its answer: a roster that does not read, and an edit the roster as it
  // now stands refuses.
  const fs::path raced = NewGame(scratch);
  const fs::path raced_file = RosterPath(raced);
  RosterStep own_home = Sides(raced, "1,2");
  own_home.own = "home";
  expect(RunRosterStep(own_home, How()).ok(), "a roster with an own side");
  const std::string with_own = Slurp(raced_file);
  const fs::path elsewhere = NewGame(scratch);
  RosterStep theirs = Sides(elsewhere, "", "22,44");
  theirs.own = "away";
  expect(RunRosterStep(theirs, How()).ok(), "another game's roster");
  const auto their_roster = LoadRoster(RosterPath(elsewhere));
  const fs::path sideless = NewGame(scratch);
  expect(RunRosterStep(Sides(sideless, "1,2"), How()).ok(), "a roster without an own side");
  const std::string without_own = Slurp(RosterPath(sideless));
  // What the other command leaves, written while the step waits for the lock that a case holds.
  const auto between = [&](const std::string& left, const RosterStep& step) {
    auto held = ShiftLock::Take(raced, Waiting{});
    StepHow how = How();
    bool written = false;
    how.waiting.cancelled = [&] {
      if (!written) {
        Spit(raced_file, left);
        written = true;
        held->reset();
      }
      return false;
    };
    const auto answer = RunRosterStep(step, how);
    expect(written, "the other command wrote while the step waited");
    return answer;
  };
  RosterStep copy;
  copy.game = raced;
  copy.copy_from = &*their_roster;
  copy.copy_from_name = "the-other-game";
  same(
      Said(between(without_own, copy).status()),
      "FAILED_PRECONDITION: this game's roster says no own side to copy the other game's own players to: say it with "
      "--own SIDE",
      "an edit that the roster as another command left it refuses");
  same(Slurp(raced_file), without_own, "the other command's roster stands");
  Spit(raced_file, with_own);
  const auto torn_under = between("{ not a roster", Sides(raced, "1,2,3"));
  expect(
      !torn_under.ok() && torn_under.status().message().rfind(raced_file.string() + ": ", 0) == 0,
      "a roster that stopped reading between the look and the lock: " + Said(torn_under.status()));
  same(Slurp(raced_file), "{ not a roster", "it is left as it is");
  Spit(raced_file, with_own);
  const auto copied = between(with_own, copy);
  expect(
      copied.ok() && copied->outcome == StepOutcome::kSaved && Side(copied->roster, "home") == "22,44",
      "the same edit on a roster that is as it was: " + Said(copied.status()));
}

// A side's players with what a scoresheet calls each, as `22(52),g44,1`.
std::string Listed(const Roster& roster, const std::string& side) {
  std::string text;
  for (const RosterPlayer& player : roster.side(side))
    text += (text.empty() ? "" : ",") + PrintRosterSide({player}) +
        (player.scoresheet.empty() ? "" : "(" + player.scoresheet + ")");
  return text;
}

// The other game's roster a step copies from is only read. The copy puts that roster's players into the tree
// the step edits, and a side typed over them and what another source calls one of them mark those players:
// the step copies them from a tree of its own, each of the two times it makes its edit.
void TheRosterCopiedFrom(const fs::path& scratch) {
  // The other game: its own side is away, 22, 44 and a goalie.
  const fs::path other_game = NewGame(scratch);
  RosterStep typed = Sides(other_game, "", "22,44,g1");
  typed.own = "away";
  expect(RunRosterStep(typed, How()).ok(), "another game's roster");
  const std::string other_file = Slurp(RosterPath(other_game));
  const auto theirs = LoadRoster(RosterPath(other_game));
  expect(theirs.ok() && !theirs->sha256.empty(), "it is loaded once, for every step below");
  if (!theirs.ok())
    return;
  const std::string as_loaded = json::Print(theirs->document);
  const auto untouched = [&](const std::string& after) {
    same(json::Print(theirs->document), as_loaded, "the tree of the roster handed to copy from, after " + after);
    same(Slurp(RosterPath(other_game)), other_file, "the other game's file, after " + after);
  };
  // A step on a game that copies, and says nothing else yet.
  const auto copying = [&](const fs::path& game) {
    RosterStep step;
    step.game = game;
    step.copy_from = &*theirs;
    step.copy_from_name = "the-other-game";
    return step;
  };

  // Done. The step types the copied side over, which makes one of its players a goalie and takes the goalie's
  // role from another, and says what a scoresheet calls a third: three marks on players the other roster holds.
  const fs::path first = NewGame(scratch);
  RosterStep marking = copying(first);
  marking.own = "home";
  marking.sides.emplace_back("home", *ParseRosterSide("22,g44,1"));
  marking.known_as = {{"scoresheet", {"home", "22"}, "52"}};
  auto done = RunRosterStep(marking, How());
  expect(done.ok() && done->outcome == StepOutcome::kSaved, "a step that copies and marks: " + Said(done.status()));
  if (done.ok())
    same(Listed(done->roster, "home"), "22(52),g44,1", "the players copied, typed over and named");
  untouched("a step that is done");

  // The same roster handed to a second step, on another game, with no other word: the other game's own
  // players as its file has them, and nothing the first step said.
  RosterStep plain = copying(NewGame(scratch));
  plain.own = "home";
  done = RunRosterStep(plain, How());
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved, "a second step with the same roster: " + Said(done.status()));
  if (done.ok())
    same(Listed(done->roster, "home"), "22,44,g1", "what the second step copies is what the other game's file says");
  untouched("a second step");

  // Refused. Each of these steps has tried its edit, marks and all, before it is refused.
  RosterStep analyst = copying(first);
  analyst.known_as = {{"analyst", {"home", "44"}, "77"}};
  {
    // Another shift command holds the lock, and the step does not wait.
    const auto held = ShiftLock::Take(first, Waiting{});
    StepHow how = How();
    how.waiting.wait = false;
    same(
        Said(RunRosterStep(analyst, how).status()),
        "ABORTED: another shift command holds this game's shift lock, " + (ShiftDirectory(first) / ".lock").string(),
        "a copying step that finds the lock held");
    untouched("a step refused for the lock");
  }
  {
    // A stop before the save: the edit was made under the lock as well.
    StepHow how = How();
    int asked = 0;
    how.waiting.cancelled = [&] { return ++asked >= 1; };
    same(
        Said(RunRosterStep(analyst, how).status()),
        "CANCELLED: stopped before anything was written",
        "a copying step that is stopped before the save");
    untouched("a step that is stopped");
  }
  // Refused for its edit, after the copy and a first mark: the second entry names a player the side has not.
  RosterStep unknown = copying(first);
  unknown.known_as = {{"scoresheet", {"home", "22"}, "62"}, {"scoresheet", {"home", "99"}, "12"}};
  expect(
      RunRosterStep(unknown, How()).status().code() == absl::StatusCode::kNotFound,
      "a copying step whose second entry names nobody");
  untouched("a step refused for its edit");
  expect(Listed(LoadRoster(RosterPath(first))->roster, "home") == "22(52),g44,1", "none of the three wrote");

  // The edit is made twice, before the lock and under it, and the second making starts from the other roster
  // as it was loaded, not from what the first left of it. One player named twice for one source, and then
  // another player under the number the first was given first: each entry is applied in its turn. Started
  // from the first making's players, 44 would be known by 52 already when 22 is given 52 again.
  RosterStep renamed = copying(NewGame(scratch));
  renamed.own = "home";
  renamed.known_as = {
      {"scoresheet", {"home", "22"}, "52"}, {"scoresheet", {"home", "22"}, "53"}, {"scoresheet", {"home", "44"}, "52"}};
  done = RunRosterStep(renamed, How());
  expect(done.ok() && done->outcome == StepOutcome::kSaved, "a player named twice in one step: " + Said(done.status()));
  if (done.ok())
    same(
        Listed(done->roster, "home"), "22(53),44(52),g1", "each entry in its turn, on the players as they were loaded");
  untouched("a step that names a player twice");

  // Another command saves the game's roster between the step's look and its lock, and the own side is another
  // one under the lock: the players go to that side as they were loaded, without what the look said of the
  // side they went to then.
  const fs::path raced = NewGame(scratch);
  RosterStep own_home = Sides(raced, "22,44");
  own_home.own = "home";
  expect(RunRosterStep(own_home, How()).ok(), "a roster whose own side is home");
  const fs::path helper = NewGame(scratch);
  RosterStep own_away = Sides(helper, "22,44");
  own_away.own = "away";
  expect(RunRosterStep(own_away, How()).ok(), "the same players, and the own side away");
  const std::string meanwhile = Slurp(RosterPath(helper));
  RosterStep racing = copying(raced);
  racing.known_as = {{"scoresheet", {"home", "22"}, "52"}};
  {
    auto held = ShiftLock::Take(raced, Waiting{});
    StepHow how = How();
    bool written = false;
    how.waiting.cancelled = [&] {
      if (!written) {
        Spit(RosterPath(raced), meanwhile);
        written = true;
        held->reset();
      }
      return false;
    };
    done = RunRosterStep(racing, how);
    expect(written, "the other command wrote while the step waited");
  }
  expect(
      done.ok() && done->outcome == StepOutcome::kSaved, "a copy into a roster that changed: " + Said(done.status()));
  if (done.ok()) {
    expect(done->roster.own == "away", "the own side is the one the other command left");
    same(Listed(done->roster, "away"), "22,44,g1", "the other game's players, as they were loaded");
    same(Listed(done->roster, "home"), "22(52),44", "what the step said of home:22 is said of this game's player");
  }
  untouched("a step whose game changed between its look and its lock");

  // A tree that no document holds cannot be copied: the step is refused by the other game's name, before the
  // lock, and does not edit the tree it was handed in the copy's place.
  LoadedRoster nested = *theirs;
  nested.document = *json::Parse(as_loaded);
  json::Node deep = json::Node::Array();
  for (int depth = 0; depth < 80; ++depth) {
    json::Node outer = json::Node::Array();
    outer.Add(deep);
    deep = outer;
  }
  nested.document.Set("nested", deep);
  const std::string nested_before = json::Print(nested.document);
  RosterStep from_nested = copying(NewGame(scratch));
  from_nested.own = "home";
  from_nested.copy_from = &nested;
  from_nested.known_as = {{"scoresheet", {"home", "22"}, "52"}};
  const auto uncopied = RunRosterStep(from_nested, How());
  expect(
      uncopied.status().code() == absl::StatusCode::kInvalidArgument &&
          uncopied.status().message().rfind(
              "the-other-game: the roster to copy from does not read back as it prints: ", 0) == 0,
      "a roster to copy from whose tree no document holds: " + Said(uncopied.status()));
  same(json::Print(nested.document), nested_before, "it is left as it was handed");
  expect(
      !fs::exists(hm::game_storage::StateDirectory(from_nested.game)),
      "and the game without state gains none: the step was refused before the lock");

  // A roster that was loaded where the other game has no roster file has no tree to copy. It says no own
  // side, and the step is refused for that, as it is for a roster whose tree says none.
  const auto absent = LoadRoster(RosterPath(NewGame(scratch)));
  expect(absent.ok() && !absent->document, "a game without a roster is loaded without a tree");
  if (absent.ok()) {
    RosterStep from_absent = copying(NewGame(scratch));
    from_absent.own = "home";
    from_absent.copy_from = &*absent;
    same(
        Said(RunRosterStep(from_absent, How()).status()),
        "FAILED_PRECONDITION: the-other-game: the roster to copy from says no own side, so it does not say which of "
        "its players are the owner's",
        "a roster to copy from that has no tree");
  }
}
} // namespace

// The system's `fsync`, which fails for the one directory or file a case names.
extern "C" int fsync(int fd) {
  if (!unflushable.empty()) {
    std::error_code error;
    const fs::path of = fs::read_symlink("/proc/self/fd/" + std::to_string(fd), error);
    if (!error && of == unflushable) {
      errno = EIO;
      return -1;
    }
  }
  return static_cast<int>(::syscall(SYS_fsync, fd));
}

int main() {
  const fs::path scratch = Scratch();
  ACorrection(scratch);
  WhereTheGameChanged(scratch);
  TheLockAndAStop(scratch);
  AfterTheName(scratch);
  ARoster(scratch);
  ARosterThatChanged(scratch);
  TheRosterCopiedFrom(scratch);
  fs::remove_all(scratch);
  return ok ? 0 : 1;
}
