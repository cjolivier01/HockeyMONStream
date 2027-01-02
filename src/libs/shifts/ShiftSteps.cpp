#include "hstream/src/libs/shifts/ShiftSteps.h"

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftReview.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

// The players some statements speak of, each once, in the order they are first named.
std::vector<PlayerKey> PlayersOf(const std::vector<Statement>& statements, int64_t action) {
  std::vector<PlayerKey> players;
  for (const Statement& statement : statements) {
    bool known = statement.action != action;
    for (const PlayerKey& player : players)
      known = known || (player.side == statement.side && player.number == statement.number);
    if (!known)
      players.push_back({statement.side, statement.number});
  }
  return players;
}

// What a document's file holds now, as a save reads it before it writes: no value where there is no file.
absl::StatusOr<std::optional<std::string>> BytesNow(const fs::path& file, size_t maximum, const std::string& what) {
  auto bytes = json::ReadFile(file, maximum, what);
  if (bytes.ok())
    return std::optional<std::string>(std::move(*bytes));
  if (absl::IsNotFound(bytes.status()))
    return std::optional<std::string>();
  return bytes.status();
}

bool Stopped(const StepHow& how) {
  return how.waiting.cancelled && how.waiting.cancelled();
}
} // namespace

absl::StatusOr<CorrectionStepResult> RunCorrectionStep(
    const CorrectionStep& step,
    const CorrectionSettings& correct,
    const VideoSettings& video,
    const StepHow& how) {
  const fs::path& game = step.game;
  // The list the caller's table shows, by its name: a name goes before a run (`ChooseList`).
  const std::string named = step.drawn_from ? step.drawn_from->chosen.name : step.list;
  const std::optional<int64_t>& run = step.run;
  const bool undo = step.action == CorrectionStep::Action::kUndo, redo = step.action == CorrectionStep::Action::kRedo;
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;
  // Which list is asked before the lock as well: taking the lock makes the game's private state and its shift
  // directory, and a step that is refused for the list leaves a game without them as it was.
  if (const auto chosen = ChooseList(game, named, run); !chosen.ok())
    return chosen.status();
  CorrectionStepResult result;
  {
    // The corrections are read, changed and saved under the lock, so no other command's save lies between.
    auto lock = ShiftLock::Take(game, how.waiting);
    if (!lock.ok())
      return lock.status();
    auto shown = OpenShownList(game, named, run, correct);
    if (!shown.ok())
      return shown.status();
    if (how.note)
      for (const std::string& note : shown->notes)
        how.note(note);
    if (step.drawn_from) {
      // Under the lock nobody changes the documents: are they still the ones the caller's table was drawn from?
      if (shown->list_sha256 != step.drawn_from->list_sha256)
        return absl::AbortedError(
            "The list " + shown->chosen.name + " changed since it was read. Reopen before saving.");
      const auto now = BytesNow(CorrectionsPath(game), kMaximumCorrectionsBytes, "a game's corrections");
      if (!now.ok())
        return now.status();
      if (const absl::Status unchanged = CheckNoCompetingSave(step.drawn_from->corrections, *now); !unchanged.ok())
        return unchanged;
    }
    result.videos = ListVideos(game).videos;
    const Corrections& loaded = shown->corrections.corrections;
    json::Node tree = CorrectionsTreeToEdit(shown->corrections);
    Corrections edited = loaded;
    if (undo || redo) {
      const auto action = undo ? UndoAction(&tree, loaded) : RedoAction(&tree, loaded);
      if (!action.ok())
        return action.status();
      size_t count = 0;
      for (Statement& statement : edited.statements)
        if (statement.action == *action) {
          statement.undone = undo;
          result.said += "  " + DescribeStatement(statement) + "\n";
          ++count;
        }
      result.said = std::string(undo ? "took back" : "brought back") + " action " + std::to_string(*action) + ", " +
          Counted(count, "statement", "statements") + ":\n" + result.said;
      result.players = PlayersOf(edited.statements, *action);
    } else {
      CorrectionContext context;
      context.list = &shown->list;
      context.list_name = shown->chosen.name;
      context.effective = &shown->effective;
      context.videos = &result.videos;
      context.video = &video;
      const auto plan = step.action == CorrectionStep::Action::kStatements ? step.statements(*shown)
                                                                           : PlanCorrection(step.request, context);
      if (!plan.ok())
        return plan.status();
      AppendAction(&tree, loaded, plan->statements, shown->list.clock);
      // The list as it reads with them: what a statement does depends on neither its action's number nor on
      // what can be brought back.
      edited.statements.insert(edited.statements.end(), plan->statements.begin(), plan->statements.end());
      result.said = plan->said + "\n";
      result.players = plan->players;
    }
    result.after = EffectiveShifts(shown->list, edited, correct);
    // A word that changes nothing in the list is not written: the list says it already. What takes an action
    // back or brings one back is written whatever it leaves of the shifts.
    const bool writes = undo || redo || !SameShifts(shown->effective, result.after);
    result.outcome = !writes ? StepOutcome::kNothingToDo : step.apply ? StepOutcome::kSaved : StepOutcome::kPlanned;
    if (writes && !step.apply) {
      // The step says what it would write, so it refuses what the save would refuse before it writes:
      // corrections that cannot hold these statements, in the save's own words.
      if (const auto saved = PrintCorrectionsForSave(shown->corrections, tree); !saved.ok())
        return saved.status();
    }
    if (writes && step.apply) {
      if (Stopped(how))
        return absl::CancelledError("stopped before anything was written");
      if (const absl::Status written = SaveCorrections(lock->get(), game, shown->corrections, tree); !written.ok()) {
        // Corrections that have their name are saved, whatever failed after that: the step says what failed,
        // goes on as after a save, and its caller fails. Told only that it failed, a person takes back a
        // second command.
        if (!SavedUnflushed(written))
          return written;
        result.failed_after.push_back(std::string(written.message()));
      }
    }
    result.chosen = shown->chosen;
    result.list = std::move(shown->list);
    result.before = std::move(shown->effective);
  }
  // Once, when the step has written, and outside the lock: a refresh rescans all of the game's state.
  if (result.outcome == StepOutcome::kSaved)
    if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok())
      result.failed_after.push_back(
          "the corrections are saved, but the game's inventory could not be refreshed: " +
          std::string(refreshed.message()));
  return result;
}

absl::StatusOr<RosterStepResult> RunRosterStep(const RosterStep& step, const StepHow& how) {
  const fs::path& game = step.game;
  const fs::path file = RosterPath(game);
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;
  // What the step does to the tree of a roster as it was read. What it refuses is the step's answer.
  const auto edit = [&](const LoadedRoster& loaded, json::Node* tree) {
    if (step.own)
      SetRosterOwn(tree, *step.own);
    if (step.copy_from) {
      // The other game's own players are this game's own players, whichever side they are on here.
      const std::string side = step.own ? *step.own : loaded.roster.own;
      if (side.empty())
        return absl::FailedPreconditionError(
            "this game's roster says no own side to copy the other game's own players to: say it with --own SIDE");
      // The copy puts the other roster's player nodes into the tree that is edited, and what follows marks
      // them there. So the players are copied from a tree this making of the edit has for itself: the roster
      // the caller handed stays as it was, and the edit under the lock starts from that roster as it was
      // loaded, not from what the try before the lock left of it.
      LoadedRoster other = *step.copy_from;
      if (other.document) {
        auto own_tree = json::Parse(json::Print(other.document));
        if (!own_tree.ok())
          return absl::Status(
              own_tree.status().code(),
              step.copy_from_name + ": the roster to copy from does not read back as it prints: " +
                  std::string(own_tree.status().message()));
        other.document = std::move(*own_tree);
      }
      if (const absl::Status copied = CopyRosterOwnSide(tree, side, other); !copied.ok())
        return absl::Status(copied.code(), step.copy_from_name + ": " + std::string(copied.message()));
    }
    for (const auto& [side, players] : step.sides)
      SetRosterSide(tree, side, players);
    // A roster that only says its own side so far has its two sides to come.
    if (!tree->Member("teams"))
      tree->Set("teams", json::Node::Object());
    // What another source calls a player, last: of the sides as this step leaves them.
    for (const RosterStep::KnownAs& entry : step.known_as)
      if (const absl::Status said = SetRosterKnownAs(tree, entry.source, entry.player, entry.other); !said.ok())
        return said;
    return absl::OkStatus();
  };
  // Whether the game's roster still is what the caller's table was drawn from.
  const auto unchanged = [&]() -> absl::Status {
    if (!step.drawn_from)
      return absl::OkStatus();
    const auto now = BytesNow(file, kMaximumRosterBytes, "a game's roster");
    if (!now.ok())
      return now.status();
    return CheckNoCompetingRosterSave(*step.drawn_from, *now);
  };
  {
    // The edit is tried before the lock, on the roster as it stands now and on a tree that is thrown away:
    // taking the lock makes the game's private state and its shift directory, and a step that is refused
    // leaves a game without them as it was.
    if (const absl::Status same = unchanged(); !same.ok())
      return same;
    const auto now = LoadRoster(file);
    if (!now.ok())
      return now.status();
    json::Node tried = RosterTreeToEdit(*now);
    absl::Status refused = edit(*now, &tried);
    if (refused.ok())
      refused = PrintRosterForSave(*now, tried).status();
    if (!refused.ok())
      return refused;
  }
  RosterStepResult result;
  {
    // The roster is read, changed and saved under the lock, so no other command's save lies between.
    auto lock = ShiftLock::Take(game, how.waiting);
    if (!lock.ok())
      return lock.status();
    const auto loaded = LoadRoster(file);
    if (!loaded.ok())
      return loaded.status();
    // Under the lock nobody changes the roster: is it still the one the caller's table was drawn from?
    if (const absl::Status same = unchanged(); !same.ok())
      return same;
    json::Node tree = RosterTreeToEdit(*loaded);
    // A new roster always changes: it gains its sides at least.
    const std::string before = json::Print(tree);
    if (const absl::Status refused = edit(*loaded, &tree); !refused.ok())
      return refused;
    if (json::Print(tree) == before) {
      result.outcome = StepOutcome::kNothingToDo;
      result.roster = loaded->roster;
      return result;
    }
    if (Stopped(how))
      return absl::CancelledError("stopped before anything was written");
    if (const absl::Status written = SaveRoster(lock->get(), game, *loaded, tree); !written.ok()) {
      // A roster that has its name is saved, whatever failed after that: the step says what failed, goes
      // on as after a save, and its caller fails.
      if (!SavedUnflushed(written))
        return written;
      result.failed_after.push_back(std::string(written.message()));
    }
    // What was saved, read from the tree that was written.
    result.roster = *ParseRoster(*PrintRosterForSave(*loaded, tree));
  }
  // Once, when the step has written, and outside the lock: a refresh rescans all of the game's state.
  if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok())
    result.failed_after.push_back(
        "the roster is saved, but the game's inventory could not be refreshed: " + std::string(refreshed.message()));
  return result;
}

} // namespace hm::shifts
