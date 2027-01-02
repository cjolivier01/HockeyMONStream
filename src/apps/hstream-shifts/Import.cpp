// hstream-shifts import: makes a game's shift list from a table of shifts, from one player's list of times,
// from the document a detector writes or from the league's shift rows.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/shifts/ShiftImport.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftRows.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts import: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; nothing was imported" : std::string(status.message()));
  return ExitStatusOf(status);
}

// The file to import, whole. It may come through a pipe; the two signals that stop the tool end a wait for it.
absl::StatusOr<std::string> ReadInput(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int code = errno;
    if (code == EINTR)
      return absl::CancelledError("");
    return code == ENOENT || code == ENOTDIR ? absl::NotFoundError(path + " is not there")
                                             : absl::UnknownError("cannot open " + path + ": " + std::strerror(code));
  }
  struct Closing {
    int fd;
    ~Closing() {
      ::close(fd);
    }
  } closing{fd};
  std::string text;
  while (text.size() <= shifts::kMaximumImportBytes) {
    char buffer[65536];
    const auto count = ::read(fd, buffer, sizeof(buffer));
    if (count < 0) {
      const int code = errno;
      return code == EINTR ? absl::CancelledError("")
                           : absl::UnknownError("cannot read " + path + ": " + std::strerror(code));
    }
    if (count == 0)
      break;
    text.append(buffer, static_cast<size_t>(count));
  }
  return text;
}

// TEAM=SIDE,TEAM=SIDE.
std::vector<std::pair<std::string, std::string>> ParseTeams(const std::string& text) {
  std::vector<std::pair<std::string, std::string>> teams;
  for (size_t at = 0; at <= text.size();) {
    const size_t end = std::min(text.find(',', at), text.size());
    const std::string pair = text.substr(at, end - at);
    const size_t equals = pair.find('=');
    if (equals == std::string::npos || equals == 0 || !shifts::IsSide(pair.substr(equals + 1)))
      throw UsageError{"--teams gives each team of the document its side: A=home,B=away"};
    teams.emplace_back(pair.substr(0, equals), pair.substr(equals + 1));
    at = end + 1;
  }
  return teams;
}

// --format rows: the league's shift rows, one side's, read against the game's roster, which says which of
// its players a scoresheet lists under another number. `read` is what the file was read as.
absl::StatusOr<shifts::ShiftList> ImportRows(
    const shifts::ImportRequest& request,
    const shifts::LoadedRoster& roster,
    const std::string& side,
    shifts::ShiftRowsRead* read) {
  shifts::ShiftRowsRequest rows;
  rows.side = side;
  // A game without a roster has one that holds no player, which says nothing of a number.
  rows.roster = &roster.roster;
  auto imported = shifts::ImportShiftRows(request, rows);
  if (!imported.ok())
    return imported.status();
  *read = std::move(imported->read);
  return std::move(imported->list);
}

// What is said of a file of shift rows beside its list: how many of its rows have no place in an archive and
// are left out, and which of its numbers the roster knows as a player who wears another. Numbers and counts,
// and nothing else of the file.
std::string RowsSaid(const shifts::ShiftRowsRead& read, const std::string& side) {
  std::string said = "of the file's " + std::to_string(read.rows) + (read.rows == 1 ? " row, " : " rows, ") +
      std::to_string(read.kept) + (read.kept == 1 ? " is a shift" : " are shifts") + " of the list";
  if (read.without_video > 0)
    said += " and " + std::to_string(read.without_video) + (read.without_video == 1 ? " has" : " have") +
        " no video times and " + (read.without_video == 1 ? "is" : "are") + " left out";
  said += "\n";
  for (const auto& [listed, worn] : read.known_as)
    said +=
        "the file's " + listed + " is " + side + ":" + worn + ", by what the roster says a scoresheet lists him as\n";
  return said;
}
} // namespace

int Import(const std::vector<std::string>& words) {
  const Arguments arguments(
      words,
      {"--name",
       "--format",
       "--player",
       "--side",
       "--clock",
       "--archive",
       "--archive-start",
       "--bounds",
       "--teams",
       "--game-id"},
      {});
  if (arguments.plain().size() != 2)
    throw UsageError{"import takes a game directory and the file to import"};
  const fs::path game = arguments.plain()[0];
  const std::string file = arguments.plain()[1];
  const auto name = arguments.Value("--name");
  if (!name || !shifts::IsImportName(*name))
    throw UsageError{
        "--name names the import: a small letter or a digit, then up to 31 small letters, digits, underscores "
        "and hyphens"};
  // The game's inventory tells what a file is by its name. A list has to be listed as a shift document.
  if (const auto conflict = shifts::FindImportNameConflict(*name))
    throw UsageError{
        "--name holds `" + conflict->word + "`: the game's inventory lists a file with that in its name as " +
        conflict->role + " state, not as a shift document. Give the import another name"};
  shifts::ImportRequest request;
  request.format = arguments.Value("--format").value_or("");
  if (request.format != "table" && request.format != "times" && request.format != "list" && request.format != "rows")
    throw UsageError{"--format is table, times, list or rows"};
  if (const auto player = arguments.Value("--player")) {
    if (request.format != "times")
      throw UsageError{"--player goes with --format times: the other formats name their players themselves"};
    request.player = shifts::ParsePlayerKey(*player);
    if (!request.player)
      throw UsageError{"--player is SIDE:NUMBER, such as home:17"};
  } else if (request.format == "times") {
    throw UsageError{"--format times needs --player SIDE:NUMBER: whose shifts the times are"};
  }
  if (const auto teams = arguments.Value("--teams")) {
    if (request.format != "list")
      throw UsageError{"--teams goes with --format list"};
    request.teams = ParseTeams(*teams);
  }
  // A file of shift rows is one team's and does not say which.
  const auto side = arguments.Value("--side");
  if (side.has_value() != (request.format == "rows"))
    throw UsageError{
        "--format rows and --side SIDE go together: the rows are one side's, and the file does not say whose"};
  if (side && !shifts::IsSide(*side))
    throw UsageError{"--side is home or away"};
  request.bounds = arguments.Value("--bounds").value_or("");
  if (!request.bounds.empty() && request.bounds != "stay" && request.bounds != "clip")
    throw UsageError{"--bounds is stay or clip"};
  // No start is assumed: the person says which clock the file's times are on.
  request.clock = arguments.Value("--clock").value_or("");
  if (request.clock != "game" && request.clock != "archive")
    throw UsageError{"--clock says what the file's times are: game, or archive with --archive FILE"};
  const auto archive = arguments.Value("--archive");
  const auto archive_start = arguments.Value("--archive-start");
  if ((request.clock == "archive") != archive.has_value())
    throw UsageError{"--clock archive and --archive FILE go together"};
  if (request.format == "rows" && request.clock != "archive")
    throw UsageError{"--format rows takes --clock archive: the file's video seconds are positions in an archive"};
  if (archive_start && !archive)
    throw UsageError{"--archive-start goes with --archive"};
  std::optional<int64_t> typed_start;
  if (archive_start) {
    typed_start = shifts::ParseTime(*archive_start);
    if (!typed_start || *typed_start > shifts::kMaximumTimeMs)
      throw UsageError{"--archive-start is a time of the game: [[H:]MM:]SS[.mmm]"};
  }
  request.game_id = GameIdOf(game, arguments.Value("--game-id"));

  const auto baseline = baseline_config::load();
  std::string fault = baseline.ok() ? std::string() : std::string(baseline.status().message());
  const auto patience = baseline.ok() ? AdmissionPatience(*baseline, &fault) : std::nullopt;
  if (!patience) {
    Say(fault);
    return kConfiguration;
  }
  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  auto text = ReadInput(file);
  if (!text.ok())
    return Fail(text.status());
  if (text->size() > shifts::kMaximumImportBytes)
    return Fail(absl::InvalidArgumentError(
        file + " is larger than a file of shifts (" + std::to_string(shifts::kMaximumImportBytes) + " bytes at most)"));
  request.text = std::move(*text);
  request.created_utc = NowUtc();

  std::vector<std::string> notes;
  if (archive) {
    // An archive is named by its file name in the game directory; a path there is taken for its last part.
    const fs::path given = *archive;
    shifts::ArchiveRecord record;
    record.name = given.filename().string();
    if (record.name.empty() || (given.has_parent_path() && !fs::equivalent(given.parent_path(), game, error)))
      return Fail(absl::InvalidArgumentError(
          *archive + " is not a file of the game directory: an archive is named by its file name there"));
    shifts::ArchiveStartRequest start;
    start.game = game;
    start.game_id = request.game_id;
    start.archive_name = record.name;
    start.person_ms = typed_start;
    const auto origin = shifts::FindArchiveStart(start);
    if (!origin.ok())
      return Fail(
          absl::IsFailedPrecondition(origin.status())
              ? absl::FailedPreconditionError(std::string(origin.status().message()) + ": give it with --archive-start")
              : origin.status());
    notes = origin->notes;
    record.start_time_ms = origin->ns / 1'000'000;
    if (const auto parsed = recording::ParsePublishedArchiveName(request.game_id, record.name))
      record.route = parsed->route;
    struct stat status {};
    if (::stat((game / record.name).c_str(), &status) == 0 && S_ISREG(status.st_mode))
      record.size = static_cast<int64_t>(status.st_size);
    else
      notes.push_back(record.name + " is not in the game directory now: the list names it and its start");
    request.archive = record;
    request.origin_ns = origin->ns;
    request.origin_source = origin->source;
  }

  // A file of shift rows is read against the game's roster, where the game has one.
  shifts::LoadedRoster roster;
  if (request.format == "rows") {
    auto loaded = shifts::LoadRoster(shifts::RosterPath(game));
    if (!loaded.ok())
      return Fail(loaded.status());
    roster = std::move(*loaded);
  }
  shifts::ShiftRowsRead rows;
  auto list = request.format == "rows" ? ImportRows(request, roster, *side, &rows) : shifts::ImportShifts(request);
  if (!list.ok())
    return Fail(absl::Status(list.status().code(), file + ": " + std::string(list.status().message())));
  const auto document = shifts::PrintShiftList(*list);
  if (!document.ok())
    return Fail(absl::Status(document.status().code(), file + ": " + std::string(document.status().message())));
  if (StopRequested())
    return Fail(absl::CancelledError(""));

  const std::string list_name = shifts::ImportedListName(*name);
  shifts::Waiting waiting;
  waiting.wait = !NoWait();
  waiting.cancelled = StopRequested;
  waiting.told = [] { Say("waiting for another shift command that changes this game"); };
  const absl::Status written = shifts::WriteDocument(game, list_name + ".json", *document, *patience, waiting);
  if (!written.ok())
    return Fail(written);

  size_t count = 0;
  for (const shifts::Player& player : list->players)
    count += player.shifts.size();
  for (const std::string& note : notes)
    Say(note);
  std::string said = "imported " + std::to_string(count) + (count == 1 ? " shift" : " shifts") + " of " +
      std::to_string(list->players.size()) + (list->players.size() == 1 ? " player" : " players") + " as " + list_name +
      ": " + shifts::ListPath(game, list_name).string() + "\n";
  if (request.archive)
    said += "its times were positions in " + request.archive->name + ", which begins at " +
        shifts::FormatTime(*request.archive->start_time_ms) + " of the game (" + request.origin_source + ")\n";
  if (request.format == "rows")
    said += RowsSaid(rows, *side);
  std::cout << said << std::flush;
  return kDone;
}
} // namespace hm::shifts_tool
