// hstream-shifts correct: what a person says of a game's shifts, one command a word: this shift is his, it is
// not, it is another player's, he was on from here to there, he was not. Each appends statements to the
// game's corrections, and the last can be taken back and brought back. A sheet that a person changed gives
// its statements the same way, all of them as one command's (`--sheet`; Sheet.cpp reads it).
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-shifts/Commands.h"
#include "src/apps/hstream-shifts/Sheet.h"
#include "src/apps/hstream-shifts/Shown.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts correct: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; nothing was written" : std::string(status.message()));
  return ExitStatusOf(status);
}

// The video a person names: a path, or the name of a file under GAME/shifts; the video or its sidecar.
absl::StatusOr<shifts::PublishedVideo> NamedVideo(const fs::path& game, const std::string& named) {
  const std::string suffix = shifts::kVideoSidecarSuffix;
  fs::path sidecar = fs::path(named).has_parent_path() ? fs::path(named) : game / shifts::kVideoDirectory / named;
  const std::string name = sidecar.filename().string();
  if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
    sidecar += suffix;
  auto read = shifts::ReadVideoSidecar(sidecar);
  if (absl::IsNotFound(read.status()))
    return absl::NotFoundError(
        sidecar.string() + " is not there: a video is corrected through the sidecar that was written beside it");
  if (!read.ok())
    return read.status();
  shifts::PublishedVideo video;
  video.file_name = sidecar.filename().string().substr(0, sidecar.filename().string().size() - suffix.size());
  video.sidecar = std::move(*read);
  return video;
}

// What the statements leave of the players they speak of, and which of their videos a cut made now would
// no longer write as they are.
std::string Report(
    const std::vector<shifts::PlayerKey>& players,
    const shifts::ShiftList& list,
    const shifts::EffectiveList& before,
    const shifts::EffectiveList& after,
    const std::vector<shifts::PublishedVideo>& videos,
    const ShiftSettings& settings,
    VideoStates* states) {
  std::string text;
  for (const shifts::PlayerKey& key : players) {
    const shifts::EffectivePlayer* player = shifts::FindPlayer(after, key);
    text += PlayerName(key) + ": " +
        (player ? PlayerWords(
                      shifts::Summarize(*player, list, settings.video, settings.review), list, player->role == "goalie")
                : std::string("no shifts")) +
        "\n";
  }
  for (const shifts::PublishedVideo& video : videos) {
    bool named = false;
    for (const shifts::PlayerKey& key : players)
      named = named || (key.side == video.sidecar.side && key.number == video.sidecar.number);
    if (!named || !video.present)
      continue;
    const std::optional<bool> was = states->Current(video, before);
    const std::optional<bool> is = states->Current(video, after);
    if (!was || !is)
      continue;
    if (*was && !*is)
      text += "out of date: " + video.file_name + "\n";
    else if (!*was && *is)
      text += "current again: " + video.file_name + "\n";
  }
  return text;
}

// The players some statements speak of, each once, in the order they are first named.
std::vector<shifts::PlayerKey> PlayersOf(const std::vector<shifts::Statement>& statements, int64_t action) {
  std::vector<shifts::PlayerKey> players;
  for (const shifts::Statement& statement : statements) {
    bool known = statement.action != action;
    for (const shifts::PlayerKey& player : players)
      known = known || (player.side == statement.side && player.number == statement.number);
    if (!known)
      players.push_back({statement.side, statement.number});
  }
  return players;
}
} // namespace

int Correct(const std::vector<std::string>& words) {
  const Arguments arguments(
      words,
      {"--sheet",
       "--video",
       "--player",
       "--confirm",
       "--drop",
       "--give",
       "--to",
       "--on",
       "--off",
       "--same-as",
       "--clock",
       "--shifts",
       "--run"},
      {"--undo", "--redo", "--apply"});
  if (arguments.plain().size() != 1)
    throw UsageError{"correct takes a game directory"};
  const fs::path game = arguments.plain()[0];
  // correct GAME --sheet FILE [--apply]: a sheet names every player and time itself (Sheet.h).
  CheckSheetWords(arguments);
  const auto sheet_name = arguments.Value("--sheet");

  // One word a command.
  shifts::CorrectionRequest request;
  struct Verb {
    const char* option;
    shifts::CorrectionVerb verb;
  };
  const Verb verbs[] = {
      {"--confirm", shifts::CorrectionVerb::kConfirm},
      {"--drop", shifts::CorrectionVerb::kDrop},
      {"--give", shifts::CorrectionVerb::kGive},
      {"--on", shifts::CorrectionVerb::kOn},
      {"--off", shifts::CorrectionVerb::kOff},
      {"--same-as", shifts::CorrectionVerb::kSameAs}};
  const bool undo = arguments.Flag("--undo"), redo = arguments.Flag("--redo");
  std::string said_with;
  int given = undo + redo + sheet_name.has_value();
  for (const Verb& verb : verbs)
    if (arguments.Value(verb.option)) {
      ++given;
      request.verb = verb.verb;
      said_with = verb.option;
    }
  if (given != 1)
    throw UsageError{
        "correct takes one of --confirm, --drop, --give, --on, --off and --same-as, or --undo, or --redo, or --sheet "
        "FILE"};
  const auto video_name = arguments.Value("--video");
  const auto player_text = arguments.Value("--player");
  const auto to = arguments.Value("--to");
  const auto clock = arguments.Value("--clock");
  if (undo || redo || sheet_name) {
    if (video_name || player_text || to || clock)
      throw UsageError{
          std::string(undo ? "--undo" : "--redo") +
          " takes back or brings back a whole command: it names no video, no player and no time"};
  } else {
    if (video_name.has_value() == player_text.has_value())
      throw UsageError{"correct takes whose shifts: --video FILE, a video of his, or --player SIDE:NUMBER"};
    if (video_name && video_name->empty())
      throw UsageError{"--video names a video of the game's shifts directory"};
    if (player_text) {
      const auto player = shifts::ParsePlayerKey(*player_text);
      if (!player)
        throw UsageError{"--player is SIDE:NUMBER, such as home:17"};
      request.player = *player;
    }
    const std::string value = *arguments.Value(said_with);
    const bool numbered = request.verb == shifts::CorrectionVerb::kConfirm ||
        request.verb == shifts::CorrectionVerb::kDrop || request.verb == shifts::CorrectionVerb::kGive;
    const bool timed = request.verb == shifts::CorrectionVerb::kOn || request.verb == shifts::CorrectionVerb::kOff;
    if (numbered) {
      const auto handle = shifts::ParseShiftHandle(value);
      if (!handle)
        throw UsageError{said_with + " takes a shift's number, such as 5, or a candidate's, such as c3"};
      request.handle = *handle;
    } else if (timed) {
      const auto span = shifts::ParseTimeSpan(value);
      if (!span)
        throw UsageError{said_with + " takes A-B: two times written [[H:]MM:]SS[.mmm], the second after the first"};
      request.typed = *span;
    }
    if ((request.verb == shifts::CorrectionVerb::kGive) != to.has_value())
      throw UsageError{"--give K --to SIDE:NUMBER gives a shift to another player: the two go together"};
    const auto other = request.verb == shifts::CorrectionVerb::kGive ? to
        : request.verb == shifts::CorrectionVerb::kSameAs            ? std::optional<std::string>(value)
                                                                     : std::nullopt;
    if (other) {
      const auto parsed = shifts::ParsePlayerKey(*other);
      if (!parsed)
        throw UsageError{std::string(to ? "--to" : "--same-as") + " is SIDE:NUMBER, such as home:71"};
      request.other = *parsed;
    }
    if (clock && *clock != "game")
      throw UsageError{"--clock is game: the two times are game time"};
    if (clock && !timed)
      throw UsageError{"--clock goes with --on and --off"};
    request.game_clock = clock.has_value();
  }
  std::string named = arguments.Value("--shifts").value_or("");
  std::optional<int64_t> run;
  if (const auto text = arguments.Value("--run")) {
    if (!named.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    run = RunNumber(*text);
  }

  const auto settings = ReadShiftSettings("correct", true);
  if (!settings)
    return kConfiguration;
  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  // A sheet is read before anything of the game is. The list it was written for is the list it corrects;
  // where the command names another, the sheet is refused for it.
  std::optional<SheetFile> sheet;
  if (sheet_name) {
    auto read = ReadSheetFile(*sheet_name);
    if (!read.ok())
      return Fail(read.status());
    sheet = std::move(*read);
    if (named.empty() && !run)
      named = sheet->sheet.source.list_name;
  }
  // The video a person watched says whose shifts and which list.
  shifts::PublishedVideo watched;
  if (video_name) {
    auto video = NamedVideo(game, *video_name);
    if (!video.ok())
      return Fail(video.status());
    watched = std::move(*video);
    request.video = &watched;
    // The list the video was cut from, where none is named and the game still has it.
    const std::string cut_from = watched.sidecar.list_name.substr(0, watched.sidecar.list_name.rfind(".json"));
    if (named.empty() && !run && fs::exists(shifts::ListPath(game, cut_from), error))
      named = cut_from;
  }
  request.created_utc = NowUtc();

  shifts::Waiting waiting;
  waiting.wait = !NoWait();
  waiting.cancelled = StopRequested;
  waiting.told = [] { Say("waiting for another shift command that changes this game"); };
  if (const absl::Status free = shifts::CheckGameIsFree(game, settings->patience, waiting.cancelled); !free.ok())
    return Fail(free);
  // Which list is asked before the lock as well: taking the lock makes the game's private state and its shift
  // directory, and a command that is refused for the list leaves a game without them as it was.
  if (const auto chosen = shifts::ChooseList(game, named, run); !chosen.ok())
    return Fail(chosen.status());
  std::string said;
  std::vector<shifts::PlayerKey> players;
  shifts::ShiftList list;
  std::string list_name;
  shifts::EffectiveList before, after;
  std::vector<shifts::PublishedVideo> videos;
  int status = kDone;
  {
    // The corrections are read, changed and saved under the lock, so no other command's save lies between.
    auto lock = shifts::ShiftLock::Take(game, waiting);
    if (!lock.ok())
      return Fail(lock.status());
    auto shown = OpenShownList(game, named, run, settings->correct);
    if (!shown.ok())
      return Fail(shown.status());
    for (const std::string& note : shown->notes)
      Say(note);
    videos = shifts::ListVideos(game).videos;
    const shifts::Corrections& loaded = shown->corrections.corrections;
    shifts::json::Node tree = shifts::CorrectionsTreeToEdit(shown->corrections);
    shifts::Corrections edited = loaded;
    if (undo || redo) {
      const auto action = undo ? shifts::UndoAction(&tree, loaded) : shifts::RedoAction(&tree, loaded);
      if (!action.ok())
        return Fail(action.status());
      size_t count = 0;
      for (shifts::Statement& statement : edited.statements)
        if (statement.action == *action) {
          statement.undone = undo;
          said += "  " + shifts::DescribeStatement(statement) + "\n";
          ++count;
        }
      said = std::string(undo ? "took back" : "brought back") + " action " + std::to_string(*action) + ", " +
          Counted(count, "statement", "statements") + ":\n" + said;
      players = PlayersOf(edited.statements, *action);
    } else {
      shifts::CorrectionContext context;
      context.list = &shown->list;
      context.list_name = shown->chosen.name;
      context.effective = &shown->effective;
      context.videos = &videos;
      context.video = &settings->video;
      const auto plan = sheet ? PlanSheetCorrection(*sheet, game, *shown, settings->correct, request.created_utc)
                              : shifts::PlanCorrection(request, context);
      if (!plan.ok())
        return Fail(plan.status());
      shifts::AppendAction(&tree, loaded, plan->statements, shown->list.clock);
      // The list as it reads with them: what a statement does depends on neither its action's number nor on
      // what can be brought back.
      edited.statements.insert(edited.statements.end(), plan->statements.begin(), plan->statements.end());
      said = plan->said + "\n";
      players = plan->players;
    }
    after = shifts::EffectiveShifts(shown->list, edited, settings->correct);
    // A sheet's statements are said, and appended only where the command says so.
    if (sheet) {
      const bool same = shifts::SameShifts(shown->effective, after);
      if (same || !arguments.Flag("--apply")) {
        // Without --apply the command says what --apply would do, so it refuses what --apply would refuse
        // before it writes: corrections that cannot hold these statements, in the save's own words.
        if (!same)
          if (const auto saved = shifts::PrintCorrectionsForSave(shown->corrections, tree); !saved.ok())
            return Fail(saved.status());
        // Nothing is written, so the lock is given back before the result is printed: a reader of the standard
        // output who takes no line holds this command, and no other command that changes the game with it. The
        // notes of the list and of the sheet have gone to the standard error by then, under the lock.
        lock->reset();
        // What is said of a sheet that writes nothing is the command's result: it goes through the tool's
        // writer of one (Commands.h), which fails where a write fails and stops where the command is asked to.
        const absl::Status printed = PrintCommandResult(
            said +
                (same ? "the list " + shown->chosen.name + " says that already: nothing is written\n"
                      : std::string("nothing is written without --apply\n")),
            "what the sheet says");
        if (!printed.ok())
          Say(std::string(printed.message()));
        return printed.ok() ? kDone : ExitStatusOf(printed);
      }
    }
    // A word that changes nothing in the list is not written: the list says it already.
    if (!undo && !redo && shifts::SameShifts(shown->effective, after)) {
      std::cout << said + "the list " + shown->chosen.name + " says that already: nothing is written\n" << std::flush;
      return kDone;
    }
    if (StopRequested())
      return Fail(absl::CancelledError(""));
    if (const absl::Status written = shifts::SaveCorrections(lock->get(), game, shown->corrections, tree);
        !written.ok()) {
      // Corrections that have their name are saved, whatever failed after that: the command says what failed,
      // goes on as after a save, and fails. Told only that it failed, a person takes back a second command.
      if (!shifts::SavedUnflushed(written))
        return Fail(written);
      Say(std::string(written.message()));
      status = kFailed;
    }
    list = std::move(shown->list);
    list_name = shown->chosen.name;
    before = std::move(shown->effective);
  }
  // Once, when the command has written, and outside the lock: a refresh rescans all of the game's state.
  if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok()) {
    Say("the corrections are saved, but the game's inventory could not be refreshed: " +
        std::string(refreshed.message()));
    status = kFailed;
  }
  VideoStates states(game, list_name, *settings);
  const std::string report = Report(players, list, before, after, videos, *settings, &states);
  for (const std::string& unchecked : states.unchecked())
    Say(unchecked);
  std::cout << said + report << std::flush;
  return status;
}
} // namespace hm::shifts_tool
