// hstream-shifts solve, detect and what `roster --suggest` prints: from a run's evidence and the game's roster
// to the run's shift list; the scan and then the solve in one command, the scan in the program the tool
// starts for one (ScanProgram.cpp) and the solve here; and a roster from the evidence alone, for a game
// nobody typed one for. A solve and a suggestion start no program.
#include <dirent.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftNumbersRead.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverSettings.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

constexpr char kEvidenceSuffix[] = ".evidence";
// How many of the numbers that were read most a suggestion names beside its two sides.
constexpr size_t kSummaryNumbers = 40;

void Say(const std::string& command, const std::string& text) {
  std::cerr << "hstream-shifts " + command + ": " + text + "\n";
}

int Fail(const std::string& command, const absl::Status& status) {
  Say(command, absl::IsCancelled(status) ? "stopped; nothing was written" : std::string(status.message()));
  return ExitStatusOf(status);
}

std::string OneDecimal(double value) {
  char text[32];
  std::snprintf(text, sizeof text, "%.1f", value);
  return text;
}

// The most memory the process held, in megabytes of a million bytes: the kernel counts it in units of 1024
// bytes.
double PeakResidentMegabytes() {
  struct rusage usage {};
  ::getrusage(RUSAGE_SELF, &usage);
  return static_cast<double>(usage.ru_maxrss) * 1024.0 / 1e6;
}

std::string Plural(int64_t count, const char* one, const char* many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string Joined(const std::vector<std::string>& numbers) {
  std::string text;
  for (const std::string& number : numbers)
    text += (text.empty() ? "" : ", ") + number;
  return text;
}

// The evidence of a game's run: of the run of that number or, without one, the game's only evidence.
struct GameEvidence {
  fs::path file; // GAME/_hockeymon/shifts/shifts[--label]-N.evidence
  std::string name; // the file's name
  std::string list_name; // the list of that run, without `.json`: shifts[--label]-N
};
// NotFound where the game has none, or none of that number; FailedPrecondition, which names them, where the
// game has the evidence of more than one run and no number says which, and where two labels carry the number.
absl::StatusOr<GameEvidence> FindGameEvidence(const fs::path& game, const std::optional<int64_t>& run) {
  const fs::path directory = shifts::ShiftDirectory(game);
  std::vector<std::pair<int64_t, std::string>> found;
  if (DIR* listing = ::opendir(directory.c_str())) {
    const size_t suffix = std::strlen(kEvidenceSuffix);
    while (const dirent* entry = ::readdir(listing)) {
      const std::string name = entry->d_name;
      if (name.size() <= suffix || name.compare(name.size() - suffix, suffix, kEvidenceSuffix) != 0)
        continue;
      const auto parsed = shifts::ParseListName(name.substr(0, name.size() - suffix));
      if (parsed && !parsed->imported)
        found.emplace_back(parsed->run, name);
    }
    ::closedir(listing);
  }
  std::sort(found.begin(), found.end());
  std::vector<std::string> names;
  for (const auto& [number, name] : found)
    if (!run || number == *run)
      names.push_back(name);
  if (names.empty())
    return absl::NotFoundError(
        game.string() + " has no evidence" + (run ? " of run " + std::to_string(*run) : std::string()) +
        ": `hstream-shifts scan` reads a run's numbers into one");
  if (names.size() > 1)
    return absl::FailedPreconditionError(
        game.string() +
        (run ? " has the evidence of more than one run of the number " + std::to_string(*run)
             : std::string(" has the evidence of more than one run")) +
        ": " + Joined(names) +
        (run ? ". Solve one of them by its file: --evidence FILE --roster FILE --out FILE"
             : ". Say which with --run N"));
  GameEvidence evidence;
  evidence.name = names[0];
  evidence.file = directory / evidence.name;
  evidence.list_name = evidence.name.substr(0, evidence.name.size() - std::strlen(kEvidenceSuffix));
  return evidence;
}

// An evidence file read whole, with the hash of the bytes that were read: where the file changed between the
// hashing and the reading, Aborted.
struct ReadWhole {
  shifts::Evidence evidence;
  std::string sha256;
};
absl::StatusOr<ReadWhole> ReadEvidenceWhole(const fs::path& file) {
  const auto identity = [&file](struct stat* status) { return ::stat(file.c_str(), status) == 0; };
  struct stat before {
  }, after{};
  if (!identity(&before))
    return absl::NotFoundError(file.string() + " is not there: " + std::strerror(errno));
  auto hash = shifts::FileSha256(file);
  if (!hash.ok())
    return hash.status();
  auto evidence = shifts::ReadEvidence(file);
  if (!evidence.ok())
    return evidence.status();
  if (!identity(&after) || before.st_ino != after.st_ino || before.st_size != after.st_size ||
      before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec)
    return absl::AbortedError(file.string() + " changed while it was read: a scan published it anew. Solve again");
  ReadWhole read;
  read.evidence = std::move(*evidence);
  read.sha256 = std::move(*hash);
  return read;
}

// The solver's part of the baseline. Every value comes from there, and none has a fallback here: a status of
// its own says which, for a command that ends with it.
struct Settings {
  shifts::SolverSettings solver;
  shifts::SolverModel model;
};
std::optional<Settings> ReadSettings(
    const std::string& command,
    const baseline_config::BaselineConfig& baseline,
    int* status) {
  auto solver = shifts::ResolveSolverSettings(baseline.values);
  if (!solver.ok()) {
    Say(command, std::string(solver.status().message()) + " (the baseline is " + baseline.path.string() + ")");
    *status = kConfiguration;
    return std::nullopt;
  }
  auto model = shifts::LoadSolverModel(solver->model);
  if (!model.ok()) {
    Say(command,
        std::string(model.status().message()) + " (shifts.solver.model of the baseline " + baseline.path.string() +
            ")");
    *status = ExitStatusOf(model.status());
    return std::nullopt;
  }
  Settings settings;
  settings.solver = std::move(*solver);
  settings.model = std::move(*model);
  return settings;
}

// A time a person gives as game time: [[H:]MM:]SS[.mmm], within a day.
int64_t GameTime(const std::optional<std::string>& text, const char* option) {
  const int64_t time = shifts::ParseTime(*text).value_or(-1);
  if (time < 0 || time > shifts::kMaximumTimeMs)
    throw UsageError{std::string(option) + " is a game time: [[H:]MM:]SS[.mmm]"};
  return time;
}

// Writes a file whole beside its place and renames it there: a list of that name is replaced, and a write
// that fails leaves none half written.
absl::Status WriteWhole(const fs::path& file, const std::string& bytes) {
  const fs::path staged = file.string() + ".writing-" + std::to_string(::getpid());
  const auto failed = [&](const std::string& what) {
    const std::string why = std::strerror(errno);
    ::unlink(staged.c_str());
    return absl::UnknownError(file.string() + " cannot be " + what + ": " + why);
  };
  const int fd = ::open(staged.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0)
    return failed("made");
  size_t written = 0;
  while (written < bytes.size()) {
    const ssize_t count = ::write(fd, bytes.data() + written, bytes.size() - written);
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0) {
      const int error = errno;
      ::close(fd);
      errno = error;
      return failed("written");
    }
    written += static_cast<size_t>(count);
  }
  if (::fsync(fd) != 0) {
    const int error = errno;
    ::close(fd);
    errno = error;
    return failed("written");
  }
  if (::close(fd) != 0)
    return failed("written");
  if (::rename(staged.c_str(), file.c_str()) != 0)
    return failed("put in its place");
  return absl::OkStatus();
}

// Whether the roster lists a number on a side as not dressed. By the number's value, which is what the
// solver knows of one: a roster's `x07` is the solver's 7.
bool MarkedNotDressed(const shifts::Roster& roster, const char* side, const std::string& number) {
  // One or two digits; -1 for anything else, as the `u1` of a sweater that shows no number.
  const auto value = [](const std::string& text) {
    if (text.empty() || text.size() > 2)
      return -1;
    int of = 0;
    for (const char digit : text) {
      if (digit < '0' || digit > '9')
        return -1;
      of = of * 10 + (digit - '0');
    }
    return of;
  };
  const int looked_for = value(number);
  for (const shifts::RosterPlayer& player : roster.side(side))
    if (!player.dressed && looked_for >= 0 && value(player.number) == looked_for)
      return true;
  return false;
}

// What a solve says of one side of its list.
std::string SideLine(
    const shifts::ShiftList& list,
    const char* side,
    const shifts::SolveResult& result,
    const shifts::Roster& roster) {
  const std::optional<shifts::TeamReport>& report = std::string(side) == "home" ? list.home : list.away;
  int64_t skaters = 0, shifts = 0;
  for (const shifts::Player& player : list.players)
    if (player.side == side && player.role != "goalie") {
      ++skaters;
      shifts += static_cast<int64_t>(player.shifts.size());
    }
  std::vector<shifts::Span> unnamed;
  for (const shifts::UnnamedRow& row : list.unnamed)
    if (row.side == side)
      unnamed.push_back({row.start_ms, row.end_ms});
  const int64_t play = list.play ? shifts::CoveredMilliseconds(*list.play) : 0;
  std::string line =
      std::string(side) + ": " + Plural(skaters, "skater", "skaters") + ", " + Plural(shifts, "shift", "shifts");
  if (play > 0)
    line += "; fewer than five named in " +
        OneDecimal(100.0 * static_cast<double>(shifts::CoveredMilliseconds(unnamed)) / static_cast<double>(play)) +
        "% of the play";
  if (result.suggested_side == side)
    line += result.colours_untold ? "; nobody on the roster, and nothing says which of the two sweater colours is its"
        : result.suggested.empty()
        ? "; nobody on the roster and no number to suggest"
        : "; nobody on the roster, its numbers taken from the evidence: " + shifts::SuggestedSideText(result.suggested);
  if (report) {
    // The numbers the solver found worn beyond the roster it was given: those the roster does not list, and
    // those it lists as not dressed, which the solver is not given.
    std::vector<std::string> discovered, marked;
    for (const shifts::DiscoveredNumber& number : report->discovered)
      (MarkedNotDressed(roster, side, number.number) ? marked : discovered).push_back(number.number);
    if (!discovered.empty())
      line += "; worn and not on the roster: " + Joined(discovered);
    if (!marked.empty())
      line += "; worn, and on the roster as not dressed: " + Joined(marked);
    if (!report->replaced.empty())
      line += "; on the roster, hardly seen and taken off for " +
          std::string(report->discovered.size() == 1 ? "it" : "them") + ": " + Joined(report->replaced);
    if (!report->never_read.empty())
      line += "; never read: " + Joined(report->never_read);
  }
  return line + "\n";
}

// A step of the solve as the tool's progress line.
void SaySolveStep(int done, int total) {
  std::cout << "HSTREAM_SHIFTS stage=solve done=" + std::to_string(done) + " total=" + std::to_string(total) + "\n"
            << std::flush;
}
} // namespace

int Solve(const std::vector<std::string>& words) {
  const Arguments arguments(words, {"--run", "--evidence", "--roster", "--out", "--game-start", "--from", "--to"}, {});
  const auto evidence_named = arguments.Value("--evidence"), roster_named = arguments.Value("--roster"),
             out_named = arguments.Value("--out");
  const bool by_files = evidence_named || roster_named || out_named;
  if (by_files && !(evidence_named && roster_named && out_named))
    throw UsageError{
        "--evidence FILE, --roster FILE and --out FILE go together: a solve without a game takes all three"};
  if (by_files && (!arguments.plain().empty() || arguments.Value("--run")))
    throw UsageError{
        "a solve takes a game directory, with --run N where it has more than one run's evidence, or the three files "
        "and no game"};
  if (!by_files && arguments.plain().size() != 1)
    throw UsageError{"solve takes a game directory, or --evidence FILE --roster FILE --out FILE"};
  if (by_files && (evidence_named->empty() || roster_named->empty() || out_named->empty()))
    throw UsageError{"--evidence, --roster and --out each name a file"};
  if (!by_files && arguments.Value("--game-start"))
    throw UsageError{
        "--game-start goes with --evidence: the evidence a scan left in a game states where its run begins"};
  std::optional<int64_t> run;
  if (const auto text = arguments.Value("--run"))
    run = RunNumber(*text);
  shifts::SolveRequest request;
  if (const auto text = arguments.Value("--game-start"))
    request.origin_ns = GameTime(text, "--game-start") * 1'000'000;
  if (const auto text = arguments.Value("--from"))
    request.from_ms = GameTime(text, "--from");
  if (const auto text = arguments.Value("--to"))
    request.to_ms = GameTime(text, "--to");
  if (request.from_ms && request.to_ms && *request.to_ms <= *request.from_ms)
    throw UsageError{"--to is a game time after --from"};

  // Every value comes from the baseline, and none has a fallback here.
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    Say("solve", std::string(baseline.status().message()));
    return kConfiguration;
  }
  int status = kDone;
  const auto settings = ReadSettings("solve", *baseline, &status);
  if (!settings)
    return status;
  std::optional<std::chrono::milliseconds> patience;
  if (!by_files) {
    std::string fault;
    patience = AdmissionPatience(*baseline, &fault);
    if (!patience) {
      Say("solve", fault);
      return kConfiguration;
    }
  }

  // The evidence, the roster and where the list goes.
  fs::path evidence_file, roster_file, list_file, game;
  std::string list_name;
  if (by_files) {
    evidence_file = *evidence_named;
    roster_file = *roster_named;
    list_file = *out_named;
    request.evidence_name = evidence_file.filename().string();
  } else {
    game = arguments.plain()[0];
    std::error_code error;
    if (!fs::is_directory(game, error))
      return Fail("solve", absl::NotFoundError(game.string() + " is not a game directory"));
    const auto found = FindGameEvidence(game, run);
    if (!found.ok())
      return Fail("solve", found.status());
    evidence_file = found->file;
    request.evidence_name = found->name;
    list_name = found->list_name;
    roster_file = shifts::RosterPath(game);
    list_file = shifts::ListPath(game, list_name);
    // A first look for an owner of the game, before the seconds of a solve: the look that counts is the
    // one before the write.
    if (const absl::Status free = shifts::CheckGameIsFree(game, *patience, StopRequested); !free.ok())
      return Fail("solve", free);
  }
  const auto roster = shifts::LoadRoster(roster_file);
  if (!roster.ok())
    return Fail("solve", roster.status());
  if (roster->sha256.empty())
    return Fail(
        "solve",
        absl::NotFoundError(
            by_files ? roster_file.string() + " is not there: --roster names a roster's file"
                     : "the game has no roster: `hstream-shifts roster GAME --set SIDE=LIST` types a side of one, and "
                       "`roster GAME --suggest` prints the numbers the evidence shows"));

  const auto began = std::chrono::steady_clock::now();
  auto read = ReadEvidenceWhole(evidence_file);
  if (!read.ok())
    return Fail("solve", read.status());
  request.evidence_sha256 = read->sha256;
  request.created_utc = NowUtc();
  const auto solving = std::chrono::steady_clock::now();
  // A line before each of the solver's four steps and one when the last is through.
  const auto solved = shifts::SolveToList(
      read->evidence, roster->roster, settings->solver, settings->model, request, StopRequested, SaySolveStep);
  if (!solved.ok())
    return Fail("solve", solved.status());
  const shifts::ShiftList& list = solved->list;
  const auto bytes = shifts::PrintShiftList(list);
  if (!bytes.ok())
    return Fail(
        "solve",
        absl::Status(
            bytes.status().code(), "the list does not keep a list's rules: " + std::string(bytes.status().message())));
  const auto solved_at = std::chrono::steady_clock::now();
  if (StopRequested())
    return Fail("solve", absl::CancelledError(""));

  if (by_files) {
    if (const absl::Status written = WriteWhole(list_file, *bytes); !written.ok())
      return Fail("solve", written);
  } else {
    // The owner check, the lock, the save, the inventory.
    shifts::Waiting waiting;
    waiting.wait = !NoWait();
    waiting.cancelled = StopRequested;
    waiting.told = [] { Say("solve", "waiting for another shift command that changes this game"); };
    if (const absl::Status written = shifts::WriteDocument(game, list_name + ".json", *bytes, *patience, waiting);
        !written.ok())
      return Fail("solve", written);
  }

  std::string said = "solved " + request.evidence_name + " with the roster of revision " +
      std::to_string(roster->roster.revision) + ": " + Plural(solved->skaters, "skater", "skaters") + ", " +
      Plural(solved->shifts, "shift", "shifts") + " of which " + std::to_string(solved->inferred) +
      " without a read, " + Plural(solved->candidates, "candidate", "candidates") + ": " + list_file.string() + "\n";
  said += SideLine(list, "home", *solved, roster->roster) + SideLine(list, "away", *solved, roster->roster);
  for (const std::string& warning : list.warnings)
    said += "warning: " + warning + "\n";
  // How a command answers two of those warnings. The list itself names no command: it is to be shown in a
  // window and on a page as well, and none shows it yet.
  const std::string of_game = by_files ? std::string("GAME") : game.string();
  if (!solved->suggested_side.empty())
    said += "`hstream-shifts roster " + of_game + " --set " + solved->suggested_side + "=LIST` says who played for " +
        solved->suggested_side + "\n";
  for (const shifts::Player& player : list.players)
    if (!player.number.empty() && player.number[0] == 'u') {
      said += "`hstream-shifts correct " + of_game +
          " --player SIDE:NUMBER --same-as SIDE:NUMBER`, or `--on A-B`, gives a player without a number a shift\n";
      break;
    }
  said += "reading the evidence took " + OneDecimal(std::chrono::duration<double>(solving - began).count()) +
      " s, the solve " + OneDecimal(std::chrono::duration<double>(solved_at - solving).count()) + " s; peak memory " +
      OneDecimal(PeakResidentMegabytes()) + " MB\n";
  std::cout << said << std::flush;
  return kDone;
}

int PrintRosterSuggestion(
    const std::string& command,
    const std::filesystem::path& game,
    const std::optional<int64_t>& run,
    bool numbers_read) {
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    Say(command, std::string(baseline.status().message()));
    return kConfiguration;
  }
  const auto solver = shifts::ResolveSolverSettings(baseline->values);
  if (!solver.ok()) {
    Say(command, std::string(solver.status().message()) + " (the baseline is " + baseline->path.string() + ")");
    return kConfiguration;
  }
  const auto scan = shifts::ResolveScanSettings(baseline->values);
  if (!scan.ok()) {
    Say(command, std::string(scan.status().message()) + " (the baseline is " + baseline->path.string() + ")");
    return kConfiguration;
  }
  const auto found = FindGameEvidence(game, run);
  if (!found.ok())
    return Fail(command, found.status());
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  if (!roster.ok())
    return Fail(command, roster.status());
  const auto evidence = shifts::ReadEvidence(found->file);
  if (!evidence.ok())
    return Fail(command, evidence.status());
  const auto made = shifts::SuggestGameRoster(*evidence, roster->roster, *solver);
  if (!made.ok())
    return Fail(command, made.status());
  const shifts::SolverSuggestion& suggestion = made->suggestion;
  const std::string place = game.string();
  std::string said;
  if (!suggestion.found) {
    said = found->name +
        " shows too few repeated reads of two-digit numbers for two sides to be told apart by their sweaters: no "
        "roster is suggested\n";
  } else {
    const auto side = [](const std::vector<shifts::SolverSuggestedNumber>& numbers) {
      return numbers.empty() ? std::string("no number") : shifts::SuggestedSideText(numbers);
    };
    said = "the numbers " + found->name + " shows again and again, on each of two sweater colours:\n";
    // The sides as a roster is typed, as far as either has a number.
    std::string typed;
    const auto type = [&](const std::string& name, const std::vector<shifts::SolverSuggestedNumber>& numbers) {
      if (!numbers.empty())
        typed += " --set " + name + "=" + shifts::SuggestedSideText(numbers);
    };
    if (made->first_is.empty()) {
      said += "  one side:  " + side(suggestion.sides[0]) + "\n  the other: " + side(suggestion.sides[1]) + "\n";
      type("home", suggestion.sides[0]);
      type("away", suggestion.sides[1]);
      if (!typed.empty())
        said +=
            "nothing says which of the two is home. A goalie's number is among them as a skater's: type it as "
            "g and the number. As they stand:\n";
    } else {
      said +=
          "  on the sweaters of " + made->first_is + ", which the roster lists: " + side(suggestion.sides[0]) + "\n";
      said += "  on the other sweaters: " + side(suggestion.sides[1]) + "\n";
      type(made->first_is == "home" ? "away" : "home", suggestion.sides[1]);
      if (!typed.empty())
        said += "a goalie's number is among them as a skater's: type it as g and the number. As they stand:\n";
    }
    said += typed.empty() ? "no number shows often enough for a side to be typed from it\n"
                          : "  hstream-shifts roster " + place + typed + "\n";
  }
  // The numbers the scan read at `shifts.scan.summary_confidence` or above, the 40 read most with their looks,
  // most read first: what the two sides were taken from, and what they left out.
  if (numbers_read) {
    const auto numbers = shifts::NumbersRead(*evidence, scan->summary_confidence);
    said += numbers.empty()
        ? "no number was read with a confidence of " + shifts::NumberText(scan->summary_confidence) + " or more\n"
        : shifts::NumbersSummary(numbers, kSummaryNumbers) + "\n";
  }
  // The suggestion is what the command was asked for: it ends well only when all of it is written.
  if (const absl::Status printed = PrintCommandResult(said, "the suggestion"); !printed.ok()) {
    Say(command, std::string(printed.message()));
    return ExitStatusOf(printed);
  }
  return kDone;
}

int Detect(const std::vector<std::string>& words) {
  const Arguments arguments(words, {"--run", "--work-dir", "--game-id"}, {});
  if (arguments.plain().size() != 1)
    throw UsageError{"detect takes a game directory"};
  const std::string game = arguments.plain()[0];
  std::optional<int64_t> run;
  if (const auto text = arguments.Value("--run"))
    run = RunNumber(*text);
  // The scan, as `scan GAME` runs it, in the program the tool starts for a scan: a game that holds the run's
  // evidence already is not scanned again. The scan is that program's process and the solve is this one's;
  // a scan that does not end well ends the command with its status, a missing program among that.
  std::vector<std::string> scan = {"--", game};
  for (const char* option : {"--run", "--work-dir", "--game-id"})
    if (const auto value = arguments.Value(option))
      scan.insert(scan.begin(), {option, *value});
  if (const int scanned = RunScanProgram(scan); scanned != kDone)
    return scanned;
  // A stop is the whole command's. One that came while the program ran was sent on to it, and a scan that
  // was through by then ended well all the same; under --follow-stdin the program read the standard input,
  // and this process reads it from here on. Nothing is suggested or solved after either.
  if (StopRequested()) {
    Say("detect", "stopped after the scan, whose evidence is in the game; no list was written");
    return kStopped;
  }
  // The solve needs a roster: without one the evidence says which numbers to type. The numbers that were
  // read are the scan's own last line, and `roster --suggest` prints them for a scan that ran earlier.
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  if (!roster.ok())
    return Fail("detect", roster.status());
  if (roster->roster.home.empty() && roster->roster.away.empty()) {
    if (const int suggested = PrintRosterSuggestion("detect", game, run, false); suggested != kDone)
      return suggested;
    Say("detect",
        "the game has no roster, and shifts are found for the numbers of one: type it with `hstream-shifts roster " +
            game + " --set SIDE=LIST`, a side at least, and run `hstream-shifts solve " + game + "`");
    return kMissing;
  }
  std::vector<std::string> solve = {"--", game};
  if (const auto value = arguments.Value("--run"))
    solve.insert(solve.begin(), {"--run", *value});
  return Solve(solve);
}
} // namespace hm::shifts_tool
