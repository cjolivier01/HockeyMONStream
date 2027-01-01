// hstream-shifts sheet: one of a game's lists with its corrections applied, as a sheet for a spreadsheet
// program: one row a shift that stands, its start and end as positions in one archive of the game in whole
// seconds. A person changes the sheet and hands it to `correct --sheet`, whose part of the work is here too:
// the sheet read, and its statements as one correction for `correct` to append.
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/program/ProgramFileOutput.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSheet.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-shifts/Commands.h"
#include "src/apps/hstream-shifts/Sheet.h"
#include "src/apps/hstream-shifts/Shown.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

// How long a command whose output is not ready for more waits before it looks for a stop again.
constexpr int kStopLookMs = 100;
// How many names a sheet is tried under where other commands take each in turn.
constexpr int kMaximumAttempts = 1000;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts sheet: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; no sheet was written" : std::string(status.message()));
  return ExitStatusOf(status);
}

// The names in a directory, as far as they can be read.
std::vector<std::string> Entries(const fs::path& directory) {
  std::vector<std::string> names;
  std::error_code error;
  for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
    names.push_back(entry->path().filename().string());
  return names;
}

// A new file that holds these bytes: written into a temporary of its directory, synchronized, and given its
// name without replacing a file. AlreadyExists where the name is taken, and nothing is written then. `named`
// says whether the file has its name where a step after that failed: every byte was written and synchronized
// before, so the file is whole, and it is not this command's to take back.
absl::Status WriteNewFile(const fs::path& destination, std::string_view bytes, bool* named) {
  *named = false;
  auto output = program::ProgramFileOutput::Create(destination);
  if (!output.ok())
    return output.status();
  // The mode any new file of this user gets; the temporary is private. A filesystem that keeps no modes is
  // no reason to fail.
  const mode_t mask = ::umask(0);
  ::umask(mask);
  ::fchmod((*output)->fd(), 0666 & ~mask);
  while (!bytes.empty()) {
    const ssize_t count = ::write((*output)->fd(), bytes.data(), bytes.size());
    if (count >= 0)
      bytes.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnavailableError(std::strerror(errno));
    if (StopRequested())
      return absl::CancelledError("");
  }
  struct stat file {};
  const bool known = ::fstat((*output)->fd(), &file) == 0;
  const absl::Status committed = (*output)->Commit(StopRequested);
  struct stat entry {};
  *named = !committed.ok() && known && ::lstat(destination.c_str(), &entry) == 0 && S_ISREG(entry.st_mode) &&
      entry.st_dev == file.st_dev && entry.st_ino == file.st_ino;
  if (committed.ok() && !(*output)->uncleaned_temporary().empty())
    Say((*output)->uncleaned_temporary());
  return committed;
}

// Whether a path is a directory or lies below it, both as they are once every link is followed.
bool Inside(const fs::path& path, const fs::path& directory) {
  const fs::path relative = path.lexically_relative(directory);
  return !relative.empty() && *relative.begin() != "..";
}
} // namespace

absl::Status PrintChecked(std::string_view text) {
  while (!text.empty()) {
    if (StopRequested())
      return absl::CancelledError("");
    struct pollfd output {};
    output.fd = STDOUT_FILENO;
    output.events = POLLOUT;
    const int ready = ::poll(&output, 1, kStopLookMs);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    // A piece a pipe that is ready takes whole and at once: behind a pipe the command waits where it sees a
    // stop, not inside a write.
    const ssize_t count = ::write(STDOUT_FILENO, text.data(), std::min<size_t>(text.size(), PIPE_BUF));
    if (count >= 0)
      text.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnknownError(std::string("cannot write to the standard output: ") + std::strerror(errno));
  }
  return absl::OkStatus();
}

void CheckSheetWords(const Arguments& arguments) {
  if (!arguments.Value("--sheet")) {
    if (arguments.Flag("--apply"))
      throw UsageError{"--apply goes with --sheet FILE: it appends the statements the sheet gives"};
    return;
  }
  if (arguments.Value("--sheet")->empty())
    throw UsageError{"--sheet names the sheet a person changed"};
  for (const char* other :
       {"--video", "--player", "--confirm", "--drop", "--give", "--to", "--on", "--off", "--same-as", "--clock"})
    if (arguments.Value(other))
      throw UsageError{std::string("--sheet names every player and time itself: it goes without ") + other};
  for (const char* other : {"--undo", "--redo"})
    if (arguments.Flag(other))
      throw UsageError{std::string("--sheet names every player and time itself: it goes without ") + other};
}

absl::StatusOr<SheetFile> ReadSheetFile(const std::string& path) {
  const auto text = shifts::json::ReadFile(path, shifts::kMaximumSheetBytes, "a sheet of shifts");
  if (!text.ok())
    return text.status();
  auto sheet = shifts::ParseSheet(*text);
  if (!sheet.ok())
    return absl::Status(sheet.status().code(), path + ": " + std::string(sheet.status().message()));
  SheetFile file;
  file.path = path;
  file.sheet = std::move(*sheet);
  return file;
}

absl::StatusOr<shifts::PlannedCorrection> PlanSheetCorrection(
    const SheetFile& file,
    const fs::path& game,
    const ShownList& shown,
    const shifts::CorrectionSettings& correct,
    const std::string& created_utc) {
  // The list's bytes as they stand: the caller holds the game's shift lock, under which nobody changes them.
  const auto list_text =
      shifts::json::ReadFile(shifts::ListPath(game, shown.chosen.name), shifts::kMaximumShiftListBytes, "a shift list");
  if (!list_text.ok())
    return list_text.status();
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  if (!roster.ok())
    return roster.status();
  shifts::SheetGame now;
  now.list_name = shown.chosen.name;
  now.list_sha256 = shifts::json::Sha256Hex(*list_text);
  now.corrections_revision = shown.corrections.corrections.revision;
  const auto plan = shifts::PlanSheet(
      file.sheet,
      now,
      shown.list,
      shown.corrections.corrections,
      correct,
      roster->sha256.empty() ? nullptr : &roster->roster,
      created_utc);
  if (!plan.ok())
    return absl::Status(plan.status().code(), file.path + ": " + std::string(plan.status().message()));
  for (const std::string& note : plan->notes)
    std::cerr << "hstream-shifts correct: " + note + "\n";
  shifts::PlannedCorrection planned;
  planned.statements = plan->statements;
  planned.players = plan->players;
  const shifts::SheetSource& source = file.sheet.source;
  planned.said = "sheet " + file.path + " of the list " + source.list_name + ", positions in " + source.archive_name +
      ": " + Counted(plan->rows, "row", "rows") + ", " + std::to_string(plan->unchanged) + " as written, " +
      std::to_string(plan->moved) + " moved, " + std::to_string(plan->given) + " given away, " +
      std::to_string(plan->added) + " added; " + std::to_string(plan->removed) + " removed";
  for (const shifts::Statement& statement : plan->statements)
    planned.said += "\n  " + shifts::DescribeStatement(statement);
  planned.said += "\n" + Counted(plan->statements.size(), "statement", "statements");
  return planned;
}

int Sheet(const std::vector<std::string>& words) {
  const Arguments arguments(words, {"--shifts", "--run", "--route", "--archive", "--out", "--game-id"}, {});
  if (arguments.plain().size() != 1)
    throw UsageError{"sheet takes a game directory"};
  const fs::path game = arguments.plain()[0];
  shifts::VideoSourceRequest request;
  request.game = game;
  request.list = arguments.Value("--shifts").value_or("");
  if (const auto run = arguments.Value("--run")) {
    if (!request.list.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    request.run = RunNumber(*run);
  }
  request.route = arguments.Value("--route").value_or("");
  request.archive = arguments.Value("--archive").value_or("");
  if (arguments.Value("--route") && arguments.Value("--archive"))
    throw UsageError{"--route names a kind of archive and --archive a file: one of the two"};
  if (arguments.Value("--route") && !shifts::IsVideoRoute(request.route))
    throw UsageError{"--route is program_4k, program, program_mobile or stitched"};
  if (arguments.Value("--archive") && request.archive.empty())
    throw UsageError{"--archive names a file of the game directory"};
  const auto out = arguments.Value("--out");
  if (out && (out->empty() || fs::path(*out).filename().empty()))
    throw UsageError{"--out names the file the sheet is written to"};
  request.game_id = GameIdOf(game, arguments.Value("--game-id"));

  // Every value comes from the baseline, and none has a fallback here. A sheet that goes where --out says
  // is no write into the game, and does not ask how long a busy game is waited for.
  const auto settings = ReadShiftSettings("sheet", !out);
  if (!settings)
    return kConfiguration;
  request.routes = settings->video.routes;
  request.correct = settings->correct;
  request.review = settings->review;

  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  if (out) {
    // A sheet is changed by hand, which is what it is for. Directly in the game directory a .csv is taken
    // for one of the game's results by the web service, which then refuses the game once the file changes;
    // under the game's private state every file is one the game keeps.
    const fs::path root = fs::weakly_canonical(game, error);
    const fs::path named = fs::path(*out).has_parent_path() ? fs::path(*out).parent_path() : fs::path(".");
    if (!fs::is_directory(named, error))
      return Fail(absl::NotFoundError(*out + " cannot be written: " + named.string() + " is not a directory"));
    const fs::path directory = fs::weakly_canonical(named, error);
    if (directory == root)
      return Fail(absl::InvalidArgumentError(
          *out +
          " lies directly in the game directory, where a .csv is taken for one of the game's results: a sheet "
          "goes under " +
          (game / shifts::kVideoDirectory).string() +
          ", which is where it is written without --out, or outside the game"));
    if (Inside(directory, root / "_hockeymon"))
      return Fail(absl::InvalidArgumentError(
          *out + " lies in the game's private state, which holds what the game keeps: a sheet goes under " +
          (game / shifts::kVideoDirectory).string() + " or outside the game"));
  }
  auto source = shifts::OpenVideoSource(request);
  if (!source.ok())
    return Fail(source.status());
  for (const std::string& note : source->notes)
    Say(note);

  shifts::SheetSource of;
  of.list_name = source->list_name;
  of.list_sha256 = source->list_sha256;
  of.corrections_revision = source->corrections_revision;
  of.archive_name = source->archive_name;
  of.archive_start_ms = source->times.start_ms;
  of.archive_length_ms = source->times.end_ms - source->times.start_ms;
  const auto printed = shifts::PrintSheet(of, source->list, source->effective);
  if (!printed.ok())
    return Fail(printed.status());
  if (StopRequested())
    return Fail(absl::CancelledError(""));

  fs::path written;
  absl::Status status;
  bool named = false;
  if (out) {
    written = *out;
    status = WriteNewFile(written, printed->text, &named);
    if (absl::IsAlreadyExists(status))
      return Fail(absl::AlreadyExistsError(*out + " exists, and sheet does not replace a file"));
  } else {
    // The sheet's name: the game directory's own as the command was given it, cleaned, as a video has it,
    // then the list, then the first version no entry of the directory has.
    std::string directory = game.lexically_normal().filename().string();
    if (directory.empty() || directory == "." || directory == "..")
      directory = fs::weakly_canonical(game, error).filename().string();
    const std::string cleaned = shifts::FileComponent(directory);
    if (cleaned.empty())
      return Fail(absl::InvalidArgumentError(
          "the name of the game directory gives a sheet no name: it holds no letter and no digit; --out names a file"));
    const std::string prefix = cleaned + "-sheet-" + source->list_name;
    if (const absl::Status free = shifts::CheckGameIsFree(game, settings->patience, StopRequested); !free.ok())
      return Fail(free);
    // GAME/shifts, a directory of the game itself, where the players' videos are.
    const fs::path sheets = game / shifts::kVideoDirectory;
    struct stat entry {};
    if ((::mkdir(sheets.c_str(), 0777) != 0 && errno != EEXIST) || ::lstat(sheets.c_str(), &entry) != 0)
      return Fail(absl::UnknownError("cannot make " + sheets.string() + ": " + std::strerror(errno)));
    if (!S_ISDIR(entry.st_mode))
      return Fail(absl::FailedPreconditionError(
          sheets.string() +
          " is a symbolic link or no directory: a sheet is written into a directory of the game itself"));
    int64_t version = shifts::HighestVersion(Entries(sheets), prefix);
    for (int attempt = 0;; ++attempt) {
      written = sheets / (prefix + "-v" + std::to_string(++version) + ".csv");
      status = WriteNewFile(written, printed->text, &named);
      // A name that appeared meanwhile is passed over.
      if (!absl::IsAlreadyExists(status) || attempt >= kMaximumAttempts)
        break;
    }
  }
  if (named) {
    Say(written.string() + " holds the whole sheet and has its name, but a step after that failed: " +
        std::string(status.message()) + ". The file is left as it is");
    return kFailed;
  }
  if (absl::IsCancelled(status))
    return Fail(status);
  if (!status.ok())
    return Fail(absl::Status(status.code(), "cannot write " + written.string() + ": " + std::string(status.message())));

  std::string said = "wrote " + written.string() + ": " + Counted(printed->rows, "shift", "shifts") + " of " +
      Counted(printed->players, "player", "players") + " in the list " + source->list_name +
      (source->corrections_revision > 0
           ? ", with the game's corrections of revision " + std::to_string(source->corrections_revision)
           : std::string(", of a game without corrections")) +
      "\n" + "its times are whole seconds of " + source->archive_name + ", which begins at " +
      shifts::FormatTime(source->times.start_ms) + " of the game (" + source->start_source + ")\n";
  if (printed->outside > 0)
    said += Counted(printed->outside, "shift lies", "shifts lie") + " outside that archive and " +
        (printed->outside == 1 ? "has" : "have") + " no row\n";
  if (const absl::Status printed_all = PrintChecked(said); !printed_all.ok()) {
    Say(absl::IsCancelled(printed_all) ? "stopped after the sheet was written: " + written.string()
                                       : written.string() + " is written; " + std::string(printed_all.message()));
    return ExitStatusOf(printed_all);
  }
  return kDone;
}
} // namespace hm::shifts_tool
