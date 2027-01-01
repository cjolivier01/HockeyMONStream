// hstream-shifts import: makes a game's shift list from a table of shifts, from one player's list of times
// or from the document a detector writes.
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

// The time it is, as a list writes when it was made.
std::string NowUtc() {
  const std::time_t now = std::time(nullptr);
  struct tm parts {};
  char text[32] = "";
  if (::gmtime_r(&now, &parts))
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return text;
}

// How long a busy game admission is asked again: the baseline's poll interval, which is the time the desktop's
// own claims give such a holder. The key has no fallback here.
std::optional<std::chrono::milliseconds> AdmissionPatience(std::string* fault) {
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    *fault = std::string(baseline.status().message());
    return std::nullopt;
  }
  int64_t interval = 0;
  bool usable = false;
  try {
    const YAML::Node workflow = baseline->values["workflow"];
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
    *fault = "workflow.poll_interval_ms of the baseline (" + baseline->path.string() +
        ") must be a whole number of milliseconds from 1 to 60000";
    return std::nullopt;
  }
  return std::chrono::milliseconds(interval);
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
} // namespace

int Import(const std::vector<std::string>& words) {
  const Arguments arguments(
      words,
      {"--name", "--format", "--player", "--clock", "--archive", "--archive-start", "--bounds", "--teams", "--game-id"},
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
  if (request.format != "table" && request.format != "times" && request.format != "list")
    throw UsageError{"--format is table, times or list"};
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
  if (archive_start && !archive)
    throw UsageError{"--archive-start goes with --archive"};
  std::optional<int64_t> typed_start;
  if (archive_start) {
    typed_start = shifts::ParseTime(*archive_start);
    if (!typed_start || *typed_start > shifts::kMaximumTimeMs)
      throw UsageError{"--archive-start is a time of the game: [[H:]MM:]SS[.mmm]"};
  }
  // A game is its directory, and its id the directory's name unless the command says otherwise.
  const fs::path normal = game.lexically_normal();
  request.game_id =
      arguments.Value("--game-id")
          .value_or((normal.filename().empty() ? normal.parent_path().filename() : normal.filename()).string());
  if (request.game_id.empty() || request.game_id == "." || request.game_id == "..")
    throw UsageError{"the game's id cannot be read from its directory: give --game-id"};

  std::string fault;
  const auto patience = AdmissionPatience(&fault);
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

  auto list = shifts::ImportShifts(request);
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
  std::cout << said << std::flush;
  return kDone;
}
} // namespace hm::shifts_tool
