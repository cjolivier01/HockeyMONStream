// Where a game keeps its shift documents: names, the lock, saves, which list a command reads, a run's origin
// from its six sources, an archive's start, and what ties a list to a run. Every game, run and number is made up.
#include <fcntl.h>
#include <sqlite3.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "yaml-cpp/yaml.h"

namespace fs = std::filesystem;
using namespace hm::shifts;
namespace operation = hm::game_operation;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-storage-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

void Write(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << bytes;
}
std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}

// The names directly in a directory, sorted.
std::vector<std::string> Listed(const fs::path& directory) {
  std::vector<std::string> names;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(directory, error))
    names.push_back(entry.path().filename().string());
  std::sort(names.begin(), names.end());
  return names;
}
std::string Joined(const std::vector<std::string>& names) {
  std::string text;
  for (const auto& name : names)
    text += (text.empty() ? "" : " ") + name;
  return text;
}

// A recording as a run leaves one: the shipped schema, one run a call, and the configuration the run archived.
void Record(
    const fs::path& path,
    const std::string& run,
    const std::string& game,
    int samples,
    const std::string& configuration,
    bool completed = true) {
  if (!fs::exists(path)) {
    fs::create_directories(path.parent_path());
    sqlite3* created = nullptr;
    sqlite3_open(path.c_str(), &created);
    sqlite3_close(created);
    hm::recording::Database made(path.string(), true);
    made.Exec(hm::recording::Schema());
  }
  hm::recording::Database database(path.string(), true);
  hm::recording::Statement insert(
      database.get(),
      "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed,sample_count) "
      "VALUES(?,?,'2026-12-01T01:25:00Z','hstream','','',?,?)");
  insert.Bind(1, run);
  insert.Bind(2, game);
  insert.Bind(3, completed ? 1 : 0);
  insert.Bind(4, samples);
  insert.Execute();
  if (configuration.empty())
    return;
  hm::recording::Statement event(
      database.get(), "INSERT INTO config_events VALUES(?,1,0,'run-configuration','','','run.yaml',?)");
  event.Bind(1, run);
  event.Bind(2, configuration);
  event.Execute();
}

// A managed run's receipt, as publication leaves one: absolute destinations, of a place the game may have left.
std::string Receipt(const std::string& state, int64_t start_ms, const std::vector<std::string>& files) {
  std::string text = "schema: 1\nid: made-up\ngame_dir: /somewhere/else/game-a\nstate: " + state +
      "\nstart_time_ms: " + std::to_string(start_ms) + "\ngeneration: 3\nartifacts:\n";
  for (const std::string& file : files)
    text += "  - kind: program-4k\n    destination: /somewhere/else/game-a/" + file + "\n    published: true\n";
  return text;
}

std::string Sidecar(int64_t start_ms) {
  return "{\"schema\": 1, \"start_time_ms\": " + std::to_string(start_ms) + "}\n";
}

// How many descriptors this process holds open, the one that counts them included.
size_t Descriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}

// An origin as one line: its time, its source, and what was noted.
std::string Found(const absl::StatusOr<Origin>& origin) {
  if (!origin.ok())
    return Said(origin.status());
  std::string text = std::to_string(origin->ns) + " " + origin->source;
  for (const std::string& note : origin->notes)
    text += " | " + note;
  return text;
}

void Names() {
  // A list's name from its database's: what stands between `_telemetry` and the extension.
  const std::vector<std::vector<std::string>> databases = {
      {"game-a_telemetry-3.db", "shifts-3", "", "3"},
      {"hstream_telemetry-3.db", "shifts-3", "", "3"},
      {"hm_telemetry-12.db", "shifts-12", "", "12"},
      {"game-a_telemetry--frame135-8.db", "shifts--frame135-8", "frame135", "8"},
      {"game-a_telemetry--lookahead-7.db", "shifts--lookahead-7", "lookahead", "7"},
      {"game-a_telemetry--lookahead_trial_2-31.db", "shifts--lookahead_trial_2-31", "lookahead_trial_2", "31"},
      // A label is letters of either case, digits and underscores.
      {"game-a_telemetry--Frame135-8.db", "shifts--Frame135-8", "Frame135", "8"},
      {"game-a_telemetry--AZ_az_09-8.db", "shifts--AZ_az_09-8", "AZ_az_09", "8"},
      {"game-a_telemetry-44288.db", "shifts-44288", "", "44288"},
      {"game-a_telemetry-0007.db", "shifts-0007", "", "7"},
      {"game-a_telemetry-3.sqlite", "shifts-3", "", "3"},
      {"game-a_telemetry-3.sqlite3", "shifts-3", "", "3"},
      // The two older stems may have no number, and a label without one.
      {"hm_telemetry.db", "shifts", "", "0"},
      {"hstream_telemetry.db", "shifts", "", "0"},
      {"hstream_telemetry--old.db", "shifts--old", "old", "0"},
      // A game id can hold the word itself: the last `_telemetry` the rest of the name fits is the run's.
      {"a_telemetry-test_telemetry-3.db", "shifts-3", "", "3"},
      {"a_telemetry--x_telemetry-3.db", "shifts-3", "", "3"},
      {"a_telemetry--x_telemetryfoo-3.db", "shifts--x_telemetryfoo-3", "x_telemetryfoo", "3"},
      {"hm_telemetry_telemetry-3.db", "shifts-3", "", "3"},
      {"game a_telemetry-9223372036854775807.db", "shifts-9223372036854775807", "", "9223372036854775807"},
  };
  for (const auto& row : databases) {
    const auto list = ListNameForDatabase(row[0]);
    expect(
        list && list->name == row[1] && !list->imported && list->label == row[2] && std::to_string(list->run) == row[3],
        "The list of the database " + row[0] + " must be named " + row[1] + ", not " + (list ? list->name : "nothing"));
    // The name a database gives is a list's name, read back as it was made.
    const auto back = list ? ParseListName(list->name) : std::nullopt;
    expect(
        back && back->label == row[2] && std::to_string(back->run) == row[3],
        "The list's name must read back: " + row[1]);
  }
  for (const std::string& name : std::vector<std::string>{
           "game-a_telemetry.db",
           "game-a_telemetry--label.db",
           "_telemetry-3.db",
           "telemetry-3.db",
           "game-a_telemetry-3.mp4",
           "game-a_telemetry-3",
           "game-a_telemetry-3.DB",
           "game-a_telemetry-3.db.bak",
           "game-a_telemetry-x.db",
           "game-a_telemetry--.db",
           "game-a_telemetry---3.db",
           "game-a_telemetry-3-4.db",
           "game-a_telemetry--a-b-3.db",
           "game-a_telemetry-.db",
           "game-a-telemetry-3.db",
           "hm_telemetry-.db",
           "hstreamx_telemetry.db",
           "game-a_telemetry-9223372036854775808.db",
           "game-a_telemetry-3.sqlite.db",
           "game-a_telemetry-3.sqlite3.sqlite",
           "game-a_telemetry-3.db.sqlite3",
           "game-a_telemetry33.db",
           "game-a_telemetryx3.db",
           "game-a_telemetry--a{b-3.db",
           "game-a_telemetry--a[b-3.db",
           "game-a_telemetry--a@b-3.db",
           "game-a_telemetry--a`b-3.db",
           "game-a_telemetry--a/b-3.db",
           "game-a_telemetry--a:b-3.db",
           "game-a_telemetry--a.b-3.db",
           "game-a_telemetry-3/.db",
           "game-a_telemetry-3:.db",
           "",
           ".db",
           "shifts-3.json",
           "game-a_scoreboard-3.jsonl"})
    expect(!ListNameForDatabase(name), "No telemetry database's name: [" + name + "]");

  // A list's name: a detection's or an import's.
  for (const std::string& name : std::vector<std::string>{
           "shifts-3",
           "shifts",
           "shifts--frame135-8",
           "shifts--old",
           "shifts-0",
           "imported-a",
           "imported-final",
           "imported-2026_table-b",
           "imported-imported-a",
           "imported-0",
           "shifts--Frame135-8",
           "shifts--AZ_az_09-1",
           "imported-z9",
           "imported-9z"})
    expect(ParseListName(name).has_value(), "A list's name: " + name);
  expect(ParseListName("imported-final")->imported && !ParseListName("shifts-3")->imported, "An import's name says so");
  for (const std::string& name : std::vector<std::string>{
           "",
           "shift-3",
           "shifts3",
           "shifts-",
           "shifts--",
           "shifts-x",
           "shifts---3",
           "shifts-3-4",
           "Shifts-3",
           "shifts-3.json",
           "imported",
           "imported-",
           "imported-A",
           "imported--a",
           "imported-_a",
           "imported-a b",
           "imported-a/b",
           "roster",
           "corrections",
           "../shifts-3",
           "shifts-3/x",
           "shifts-99999999999999999999",
           "shifts33",
           "shiftsx3",
           "shifts--a{-3",
           "shifts--a[-3",
           "shifts--a@-3",
           "shifts--a`-3",
           "shifts--a/-3",
           "shifts--a:-3",
           "shifts-3:",
           "shifts-/3",
           "imported-" + std::string(33, 'a')})
    expect(!ParseListName(name), "No list's name: [" + name + "]");

  // An import's name is typed by a person: a small letter or a digit, then small letters, digits, underscores
  // and hyphens, 32 in all.
  for (const std::string& name : std::vector<std::string>{
           "a", "0", "final", "table-2", "a_b", "2026-12-29", std::string(32, 'a'), "a-", "a_", "z", "9", "az09", "9z"})
    expect(IsImportName(name), "An import's name: " + name);
  for (const std::string& name : std::vector<std::string>{
           "",   "-a", "_a", "A",  "aB", "a b", "a.b", "a/b", "é", std::string(33, 'a'), "a\n", "SOMEBODY", "a{", "a`",
           "a:", "a@", "a[", "{a", "`a", "/a",  ":a",  "Z",   "aZ"})
    expect(!IsImportName(name), "No import's name: [" + name + "]");
  expect(ImportedListName("final") == "imported-final", "An import's list is named for it");
  expect(
      ListPath("/games/game-a", "imported-final") == fs::path("/games/game-a/_hockeymon/shifts/imported-final.json") &&
          ShiftDirectory("/games/game-a") == fs::path("/games/game-a/_hockeymon/shifts"),
      "A list stands in the game's shift directory");
}

void Choice(const fs::path& root) {
  const fs::path game = root / "choice";
  fs::create_directories(game);
  const auto chosen = [&](const std::string& named = "", std::optional<int64_t> run = std::nullopt) {
    const auto list = ChooseList(game, named, run);
    return list.ok() ? list->name : Said(list.status());
  };
  expect(chosen() == "NOT_FOUND: the game has no shift list", "A game without state has no list: " + chosen());
  fs::create_directories(ShiftDirectory(game) / "work");
  // What is no list is passed over: the lock, the other documents, the work directory, a directory with a
  // list's name, a file without the extension.
  Write(ShiftDirectory(game) / ".lock", "");
  Write(ShiftDirectory(game) / "roster.json", "{}");
  Write(ShiftDirectory(game) / "corrections.json", "{}");
  Write(ShiftDirectory(game) / "work" / "imported-z.json.tmp", "{}");
  Write(ShiftDirectory(game) / "shifts-9", "{}");
  Write(ShiftDirectory(game) / "shifts-9.evidence", "x");
  Write(ShiftDirectory(game) / "shifts-999.yaml", "{}");
  Write(ShiftDirectory(game) / "imported-q.jsno", "{}");
  Write(ShiftDirectory(game) / "imported-q.JSON", "{}");
  fs::create_directories(ShiftDirectory(game) / "shifts-8.json");
  fs::create_symlink(ShiftDirectory(game) / "roster.json", ShiftDirectory(game) / "shifts-7.json");
  expect(chosen() == "NOT_FOUND: the game has no shift list", "What is no list is no choice: " + chosen());
  expect(chosen("imported-a") == "NOT_FOUND: the game has no list imported-a", "A named list that is not there");
  expect(chosen("", 3) == "NOT_FOUND: the game has no list of run 3", "A run without a list");

  // One import is the game's only list; a second leaves a choice, which is named.
  Write(ListPath(game, "imported-a"), "{}");
  expect(chosen() == "imported-a", "The game's only list is an import: " + chosen());
  Write(ListPath(game, "imported-b"), "{}");
  expect(
      chosen() ==
          "INVALID_ARGUMENT: the game has 2 imported lists and no detected one: name one of imported-a, imported-b",
      "Two imports and nothing named: " + chosen());
  expect(chosen("imported-b") == "imported-b" && chosen("imported-a") == "imported-a", "A named import");

  // A detection comes before every import, and of two detections the one of the higher number.
  Write(ListPath(game, "shifts-3"), "{}");
  expect(chosen() == "shifts-3", "A detection is chosen before an import: " + chosen());
  Write(ListPath(game, "shifts--frame135-12"), "{}");
  Write(ListPath(game, "shifts-0100"), "{}");
  Write(ListPath(game, "shifts"), "{}");
  expect(chosen() == "shifts-0100", "The detection of the highest number, read as a number: " + chosen());
  expect(
      chosen("", 12) == "shifts--frame135-12" && chosen("", 3) == "shifts-3" && chosen("", 0) == "shifts",
      "A run's list");
  expect(chosen("shifts-3") == "shifts-3" && chosen("shifts") == "shifts", "A named detection");
  expect(chosen("", 4) == "NOT_FOUND: the game has no list of run 4", "A run that has none");
  // Two lists of one number are a choice the command does not make.
  Write(ListPath(game, "shifts--other-100"), "{}");
  expect(
      chosen() ==
          "INVALID_ARGUMENT: the game has more than one list of its highest run, 100: name one of shifts--other-100, shifts-0100",
      "Two lists of the highest run: " + chosen());
  expect(
      chosen("", 100) ==
          "INVALID_ARGUMENT: the game has more than one list of run 100: name one of shifts--other-100, shifts-0100",
      "Two lists of one run: " + chosen("", 100));
  expect(chosen("shifts--other-100") == "shifts--other-100", "One of them, named");
  // A detection without a number is run 0, and it comes before an import like any other.
  const fs::path unnumbered = root / "choice-unnumbered";
  Write(ListPath(unnumbered, "shifts"), "{}");
  Write(ListPath(unnumbered, "imported-a"), "{}");
  const auto of_unnumbered = ChooseList(unnumbered, "", std::nullopt);
  expect(
      of_unnumbered.ok() && of_unnumbered->name == "shifts" && of_unnumbered->run == 0,
      "A detection without a number is chosen: " + Said(of_unnumbered.status()));
  // The names of a choice are said in their order, whatever order the directory gives them in.
  const fs::path many = root / "choice-many";
  for (const char* name : {"c", "a", "e", "b", "d", "h", "f", "g", "k", "i", "j", "l"})
    Write(ListPath(many, std::string("imported-") + name), "{}");
  const auto of_many = ChooseList(many, "", std::nullopt);
  expect(
      Said(of_many.status()) ==
          "INVALID_ARGUMENT: the game has 12 imported lists and no detected one: name one of imported-a, imported-b, "
          "imported-c, imported-d, imported-e, imported-f, imported-g, imported-h, imported-i, imported-j, imported-k, "
          "imported-l",
      "A choice names its lists in order: " + Said(of_many.status()));
  // What is given as a name has to be one.
  for (const std::string& name :
       std::vector<std::string>{"../../config", "shifts-3.json", "roster", "imported-A", "SOMEBODY"})
    expect(
        chosen(name) ==
            "INVALID_ARGUMENT: a list is named imported-NAME, or shifts with its run's label and number, "
            "such as shifts-3; what was given is neither",
        "What is no list's name is refused without being repeated: " + chosen(name));
}

void Locks(const fs::path& root) {
  const fs::path game = root / "locks";
  fs::create_directories(game);
  Waiting no_wait;
  no_wait.wait = false;
  // Taking the lock makes the game's private state and the shift directory.
  {
    auto lock = ShiftLock::Take(game, {});
    expect(lock.ok(), "The lock of a game without state must be taken: " + Said(lock.status()));
    expect(
        Joined(Listed(game)) == "_hockeymon" && Joined(Listed(game / "_hockeymon")) == "shifts" &&
            Joined(Listed(ShiftDirectory(game))) == ".lock",
        "Taking the lock makes the state directory, the shift directory and the lock: " +
            Joined(Listed(ShiftDirectory(game))));
    struct stat status {};
    expect(
        ::stat((ShiftDirectory(game) / ".lock").c_str(), &status) == 0 && (status.st_mode & 0777) == 0600 &&
            ::stat(ShiftDirectory(game).c_str(), &status) == 0 && (status.st_mode & 0777) == 0700,
        "The lock and its directory are the user's alone");
    // While it is held nobody else gets it: at once with no wait, and after a wait that is told and can be stopped.
    const auto second = ShiftLock::Take(game, no_wait);
    expect(
        Said(second.status()) ==
            "ABORTED: another shift command holds this game's shift lock, " + (ShiftDirectory(game) / ".lock").string(),
        "A held lock is refused at once without a wait: " + Said(second.status()));
    // The wait is past a second here and nobody asked to be told of it: a waiter need not be.
    int checks = 0;
    Waiting stopped;
    stopped.cancelled = [&] { return ++checks >= 24; };
    const auto began = std::chrono::steady_clock::now();
    const auto given_up = ShiftLock::Take(game, stopped);
    expect(
        Said(given_up.status()) == "CANCELLED: stopped while waiting for the shift lock" && checks == 24 &&
            std::chrono::steady_clock::now() - began >= std::chrono::milliseconds(1100),
        "A wait for the lock ends when the command is stopped: " + Said(given_up.status()));
  }
  // Let go, it is taken again; and a waiter gets it when the holder lets go, having said that it waits.
  auto held = ShiftLock::Take(game, no_wait);
  expect(held.ok(), "A lock that was let go is taken again");
  std::atomic<int> told{0};
  const auto began = std::chrono::steady_clock::now();
  // The holder lets go at the second telling, or after ten seconds without one, so that the wait ends.
  std::thread release([&] {
    while (told.load() < 2 && std::chrono::steady_clock::now() - began < std::chrono::seconds(10))
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    held->reset();
  });
  Waiting patient;
  std::chrono::steady_clock::duration first{}, second{};
  patient.told = [&] {
    (told.load() == 0 ? first : second) = std::chrono::steady_clock::now() - began;
    ++told;
  };
  auto waited = ShiftLock::Take(game, patient);
  release.join();
  const auto took = std::chrono::steady_clock::now() - began;
  expect(
      waited.ok() && told.load() == 2 && took < std::chrono::seconds(10),
      "A waiter gets the lock when it is free, having said that it waits: " + Said(waited.status()));
  // Once a second: the first time after a second, the next a second later, with room for a busy host.
  expect(
      first >= std::chrono::milliseconds(950) && first < std::chrono::milliseconds(1900) &&
          second - first >= std::chrono::milliseconds(950) && second - first < std::chrono::milliseconds(1900),
      "A waiter says once a second that it waits: after " +
          std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(first).count()) + " ms and " +
          std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(second).count()) + " ms");
  waited->reset();

  // The shift directory has to be the game's own: a link in its place is refused, and nothing is written
  // through it.
  const fs::path linked = root / "linked";
  fs::create_directories(linked / "_hockeymon");
  fs::create_directories(root / "elsewhere");
  fs::create_directory_symlink(root / "elsewhere", ShiftDirectory(linked));
  const auto through = ShiftLock::Take(linked, {});
  expect(
      through.status().code() == absl::StatusCode::kFailedPrecondition &&
          through.status().message().find(ShiftDirectory(linked).string() + " is not a directory of the game") == 0 &&
          Listed(root / "elsewhere").empty(),
      "A shift directory that is a link is refused: " + Said(through.status()));
  const fs::path filed = root / "filed";
  Write(filed / "_hockeymon" / "shifts", "a file");
  expect(
      ShiftLock::Take(filed, {}).status().code() == absl::StatusCode::kFailedPrecondition,
      "A file in the shift directory's place is refused");
  // A lock that is no file.
  const fs::path odd = root / "odd";
  fs::create_directories(ShiftDirectory(odd) / ".lock");
  // (Asked once: a lock that was given by mistake would be waited for by a second question.)
  const std::string of_odd = Said(ShiftLock::Take(odd, {}).status());
  expect(
      of_odd == "FAILED_PRECONDITION: cannot open the shift lock " + (ShiftDirectory(odd) / ".lock").string(),
      "A directory in the lock's place is refused: " + of_odd);
  // Private state that cannot be opened: the game's storage says so, and nothing is made. (Whoever may open
  // anything is not asked.)
  if (::geteuid() != 0) {
    const fs::path closed = root / "closed";
    fs::create_directories(closed / "_hockeymon");
    ::chmod((closed / "_hockeymon").c_str(), 0300);
    const absl::Status of_closed = ShiftLock::Take(closed, {}).status();
    ::chmod((closed / "_hockeymon").c_str(), 0700);
    expect(
        !of_closed.ok() && of_closed.message().find("Permission denied") != std::string::npos &&
            Listed(closed / "_hockeymon").empty(),
        "Private state that cannot be opened: " + Said(of_closed));
  }
  // Private state that takes no new entry: the shift directory cannot be made, which is said. And a shift
  // directory that takes none: the lock cannot be.
  if (::geteuid() != 0) {
    const fs::path fixed = root / "fixed";
    fs::create_directories(fixed / "_hockeymon");
    ::chmod((fixed / "_hockeymon").c_str(), 0500);
    const std::string of_fixed = Said(ShiftLock::Take(fixed, {}).status());
    ::chmod((fixed / "_hockeymon").c_str(), 0700);
    expect(
        of_fixed == "UNKNOWN: cannot make " + ShiftDirectory(fixed).string() + ": Permission denied",
        "A shift directory that cannot be made: " + of_fixed);
    fs::create_directories(ShiftDirectory(fixed));
    ::chmod(ShiftDirectory(fixed).c_str(), 0500);
    const std::string of_lockless = Said(ShiftLock::Take(fixed, {}).status());
    ::chmod(ShiftDirectory(fixed).c_str(), 0700);
    expect(
        of_lockless == "FAILED_PRECONDITION: cannot open the shift lock " + (ShiftDirectory(fixed) / ".lock").string(),
        "A lock that cannot be made: " + of_lockless);
  }
  // Nor is a pipe in the lock's place a lock: it is refused and let go.
  const fs::path piped = root / "piped";
  fs::create_directories(ShiftDirectory(piped));
  expect(::mkfifo((ShiftDirectory(piped) / ".lock").c_str(), 0600) == 0, "A pipe can be made in the lock's place");
  const std::string of_piped = Said(ShiftLock::Take(piped, {}).status());
  expect(
      of_piped == "FAILED_PRECONDITION: cannot open the shift lock " + (ShiftDirectory(piped) / ".lock").string(),
      "A pipe in the lock's place is refused: " + of_piped);
  // A game is its directory, not its private state, and has to be there.
  expect(!ShiftLock::Take(game / "_hockeymon", {}).ok(), "A game's private state is not a game");
  expect(
      !ShiftLock::Take(root / "absent", {}).ok() && !fs::exists(root / "absent"),
      "A game that is not there gets no state");
}

void Saves(const fs::path& root) {
  const fs::path game = root / "saves";
  fs::create_directories(game);
  const fs::path shifts = ShiftDirectory(game);
  auto lock = ShiftLock::Take(game, {});
  expect(lock.ok(), "The lock must be taken");
  if (!lock.ok())
    return;
  // A document is written whole, is the user's alone, and leaves nothing in the work directory.
  expect((*lock)->Save("imported-a.json", "{\"first\": 1}\n").ok(), "A document must be saved");
  struct stat status {};
  expect(
      Read(shifts / "imported-a.json") == "{\"first\": 1}\n" &&
          Joined(Listed(shifts)) == ".lock imported-a.json work" && Listed(shifts / "work").empty() &&
          ::stat((shifts / "imported-a.json").c_str(), &status) == 0 && (status.st_mode & 0777) == 0600 &&
          ::stat((shifts / "work").c_str(), &status) == 0 && (status.st_mode & 0777) == 0700,
      "A saved document stands whole in the shift directory: " + Joined(Listed(shifts)));
  // A second save replaces it, and one of nothing leaves an empty document.
  expect(
      (*lock)->Save("imported-a.json", "{\"second\": 2}\n").ok() &&
          Read(shifts / "imported-a.json") == "{\"second\": 2}\n",
      "A save replaces the document before it");
  expect(
      (*lock)->Save("empty.json", "").ok() && fs::file_size(shifts / "empty.json") == 0, "An empty document is saved");
  expect((*lock)->Save("one.json", "x").ok() && Read(shifts / "one.json") == "x", "A document of one byte is saved");
  fs::remove(shifts / "one.json");
  const std::string large(3 << 20, 'x');
  expect(
      (*lock)->Save("large.json", large).ok() && Read(shifts / "large.json") == large,
      "A large document is saved whole");
  // The files and links a process that died left in the work directory are removed by the next save: a save
  // writes its temporary there under this lock.
  Write(shifts / "work" / "imported-a.json.tmp", "half a docu");
  Write(shifts / "work" / "something-else", "left");
  fs::create_symlink(root / "nowhere", shifts / "work" / "a-link");
  expect(
      (*lock)->Save("imported-b.json", "{}").ok() && Listed(shifts / "work").empty() &&
          Read(shifts / "imported-a.json") == "{\"second\": 2}\n",
      "A save removes the files and links that were left in the work directory: " + Joined(Listed(shifts / "work")));
  // A directory there with its files is what an export staged, and a save removes it as well. A directory that
  // lies deeper is nothing a command made: it stays with what it holds, and so does the directory above it,
  // without its files. Where that one has the name of a document's temporary it is in that document's way, and
  // its save fails by the system's word.
  Write(shifts / "work" / "a-directory" / "inside", "left");
  fs::create_directories(shifts / "work" / "an-empty-directory");
  Write(shifts / "work" / "two-deep" / "deeper" / "inside", "kept");
  Write(shifts / "work" / "two-deep" / "beside", "left");
  fs::create_directories(shifts / "work" / "imported-c.json.tmp" / "deeper");
  expect(
      (*lock)->Save("imported-b.json", "{\"again\": 3}\n").ok() &&
          Read(shifts / "imported-b.json") == "{\"again\": 3}\n" &&
          Joined(Listed(shifts / "work")) == "imported-c.json.tmp two-deep" &&
          Joined(Listed(shifts / "work" / "two-deep")) == "deeper" &&
          Read(shifts / "work" / "two-deep" / "deeper" / "inside") == "kept",
      "A save removes a directory of the work directory with its files and leaves what lies deeper: " +
          Joined(Listed(shifts / "work")) + "; " + Joined(Listed(shifts / "work" / "two-deep")));
  const absl::Status in_the_way = (*lock)->Save("imported-c.json", "{}");
  expect(
      Said(in_the_way) ==
              "UNKNOWN: cannot create " + (shifts / "work" / "imported-c.json.tmp").string() + ": File exists" &&
          !fs::exists(shifts / "imported-c.json") &&
          fs::is_directory(shifts / "work" / "imported-c.json.tmp" / "deeper"),
      "A directory in a temporary's place that holds a directory fails that document's save: " + Said(in_the_way));
  fs::remove_all(shifts / "work" / "two-deep");
  fs::remove_all(shifts / "work" / "imported-c.json.tmp");
  // A document has a plain name: not the lock's, not the work directory's, no path.
  for (const std::string& name :
       std::vector<std::string>{"", ".lock", ".hidden.json", "work", "sub/list.json", "../config.yaml", "/tmp/x"})
    expect(
        Said((*lock)->Save(name, "{}")) == "INVALID_ARGUMENT: a shift document has a plain file name",
        "No document's name: [" + name + "]: " + Said((*lock)->Save(name, "{}")));
  expect(
      Joined(Listed(shifts)) == ".lock empty.json imported-a.json imported-b.json large.json work",
      "Nothing else was written: " + Joined(Listed(shifts)));
  // A save that cannot put its document into place leaves the place as it was and nothing in the work directory.
  fs::create_directories(shifts / "taken.json" / "inside");
  const absl::Status blocked = (*lock)->Save("taken.json", "{}");
  expect(
      blocked.code() == absl::StatusCode::kUnknown &&
          blocked.message().find("cannot put " + (shifts / "taken.json").string() + " into place: ") == 0 &&
          fs::is_directory(shifts / "taken.json" / "inside") && Listed(shifts / "work").empty(),
      "A save that cannot finish leaves nothing behind: " + Said(blocked));
  // The work directory has to be the game's own directory.
  fs::remove(shifts / "work");
  Write(shifts / "work", "a file");
  const absl::Status no_work = (*lock)->Save("imported-c.json", "{}");
  expect(
      Said(no_work) ==
              "FAILED_PRECONDITION: " + (shifts / "work").string() +
                  " is not a directory of the game: Not a directory" &&
          !fs::exists(shifts / "imported-c.json"),
      "A file in the work directory's place is refused: " + Said(no_work));
  fs::remove(shifts / "work");
  fs::create_directories(root / "outside");
  fs::create_directory_symlink(root / "outside", shifts / "work");
  const absl::Status linked_work = (*lock)->Save("imported-c.json", "{}");
  expect(
      linked_work.code() == absl::StatusCode::kFailedPrecondition &&
          linked_work.message().find((shifts / "work").string() + " is not a directory of the game: ") == 0 &&
          !fs::exists(shifts / "imported-c.json") && Listed(root / "outside").empty(),
      "A work directory that is a link is refused, and nothing is written through it: " + Said(linked_work));
  fs::remove(shifts / "work");

  // A document the file system takes four kilobytes of and no more: the save says that it could not write,
  // and leaves neither the document nor its beginning.
  struct rlimit unlimited {};
  ::getrlimit(RLIMIT_FSIZE, &unlimited);
  struct rlimit little = unlimited;
  little.rlim_cur = 4096;
  ::signal(SIGXFSZ, SIG_IGN);
  ::setrlimit(RLIMIT_FSIZE, &little);
  const absl::Status cut_short = (*lock)->Save("imported-d.json", large);
  ::setrlimit(RLIMIT_FSIZE, &unlimited);
  ::signal(SIGXFSZ, SIG_DFL);
  expect(
      Said(cut_short) ==
              "UNKNOWN: cannot write " + (shifts / "work" / "imported-d.json.tmp").string() + ": File too large" &&
          !fs::exists(shifts / "imported-d.json") && Listed(shifts / "work").empty(),
      "A document that cannot be written whole is not saved: " + Said(cut_short));
  expect(
      (*lock)->Save("imported-d.json", large).ok() && Read(shifts / "imported-d.json") == large,
      "And is saved whole once it can be");
  // A work directory, and a shift directory, that take no new entry. (Whoever may write anywhere is not asked.)
  if (::geteuid() != 0) {
    ::chmod((shifts / "work").c_str(), 0500);
    const absl::Status uncreated = (*lock)->Save("imported-e.json", "{}");
    ::chmod((shifts / "work").c_str(), 0700);
    expect(
        Said(uncreated) ==
                "UNKNOWN: cannot create " + (shifts / "work" / "imported-e.json.tmp").string() +
                    ": Permission denied" &&
            !fs::exists(shifts / "imported-e.json"),
        "A document that cannot be begun is not saved: " + Said(uncreated));
    fs::remove(shifts / "work");
    ::chmod(shifts.c_str(), 0500);
    const absl::Status unmade = (*lock)->Save("imported-e.json", "{}");
    ::chmod(shifts.c_str(), 0700);
    expect(
        Said(unmade) == "UNKNOWN: cannot make " + (shifts / "work").string() + ": Permission denied",
        "A work directory that cannot be made: " + Said(unmade));
  }
}

void Owners(const fs::path& root) {
  const auto patience = std::chrono::milliseconds(300);
  // A game without private state has no owner, and the look makes nothing.
  const fs::path fresh = root / "fresh";
  fs::create_directories(fresh);
  expect(
      CheckGameIsFree(fresh, patience, {}).ok() && Listed(fresh).empty(),
      "A game without state is free, and stays without");
  // A game with state and no owner is free.
  const fs::path game = root / "owned";
  fs::create_directories(game / "_hockeymon");
  expect(
      CheckGameIsFree(game, patience, {}).ok(),
      "A game nobody owns is free: " + Said(CheckGameIsFree(game, patience, {})));

  // While somebody holds the game's admission, as a save of its settings does for a moment, the look is made
  // again until the patience is over.
  {
    auto admission = operation::Lock::Acquire(game);
    expect(admission.ok(), "The test must hold the admission");
    const auto began = std::chrono::steady_clock::now();
    const absl::Status busy = CheckGameIsFree(game, patience, {});
    const auto took = std::chrono::steady_clock::now() - began;
    expect(
        Said(busy) ==
                "ABORTED: the game's admission stayed busy for 300 ms: something is changing the game's settings. Try again" &&
            took >= patience && took < std::chrono::seconds(5),
        "A busy admission is asked again for the patience and no longer: " + Said(busy));
    // No patience: one look.
    const auto once = std::chrono::steady_clock::now();
    expect(
        CheckGameIsFree(game, std::chrono::milliseconds(0), {}).code() == absl::StatusCode::kAborted &&
            std::chrono::steady_clock::now() - once < std::chrono::milliseconds(250),
        "Without patience a busy admission is refused at once");
    // A stop ends the asking.
    int asked = 0;
    const absl::Status stopped = CheckGameIsFree(game, std::chrono::seconds(30), [&] { return ++asked >= 2; });
    expect(
        Said(stopped) == "CANCELLED: stopped while the game's admission was busy" && asked == 2,
        "A stop ends the asking: " + Said(stopped));
    // Let go inside the patience, the game is free.
    std::thread release([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      admission->reset();
    });
    const absl::Status freed = CheckGameIsFree(game, std::chrono::seconds(30), {});
    release.join();
    expect(freed.ok(), "An admission let go inside the patience leaves the game free: " + Said(freed));
  }

  // An owner's record that cannot be read leaves a game neither free nor busy: what the look found is said at
  // once, and a command writes nothing.
  const fs::path unread = root / "owner-unread";
  Write(unread / "_hockeymon" / "game-operation.yaml", "");
  const auto asked_at = std::chrono::steady_clock::now();
  const absl::Status of_unread = CheckGameIsFree(unread, std::chrono::seconds(2), {});
  expect(
      Said(of_unread) == "FAILED_PRECONDITION: Game operation owner is not a bounded regular file" &&
          std::chrono::steady_clock::now() - asked_at < std::chrono::milliseconds(1500),
      "An owner's record that cannot be read is said at once: " + Said(of_unread));
  expect(
      Said(WriteDocument(unread, "imported-a.json", "{}", std::chrono::seconds(2), {})) == Said(of_unread) &&
          !fs::exists(ShiftDirectory(unread)),
      "And nothing is written beside it");

  // An operation that owns the game stops a write at once, with its record and where it is released; its
  // token is nobody's to read.
  const auto token = operation::NewToken();
  expect(token.ok(), "The test must have a token");
  operation::Owner owner = operation::LocalOwner("pipeline", "made-up-run", token.ok() ? *token : "");
  owner.host = "host-a";
  owner.process_id = 4242;
  owner.started_unix_ms = 1798502400000;
  {
    auto admission = operation::Lock::Acquire(game);
    expect(admission.ok() && (*admission)->Claim(owner).ok(), "The test must claim the game");
  }
  const auto began = std::chrono::steady_clock::now();
  const absl::Status owned = CheckGameIsFree(game, std::chrono::seconds(30), {});
  expect(
      Said(owned) ==
              "ABORTED: an operation owns this game: pipeline made-up-run on host-a, process 4242, since "
              "2026-12-29T00:00:00Z. Try again when it has ended; if it has died, the desktop's Review "
              "ownership releases the game" &&
          std::chrono::steady_clock::now() - began < std::chrono::seconds(5),
      "An owner stops a write, with its record: " + Said(owned));
  expect(RefusalOf(owned) == Refusal::kGameOwned, "An owner's refusal carries the word of an owned game");
  expect(token.ok() && owned.message().find(*token) == std::string::npos, "The owner's token is not said");

  // One document written by a command: refused while the game is owned, and nothing of the shift directory is made.
  const absl::Status refused = WriteDocument(game, "imported-a.json", "{}", patience, {});
  expect(
      refused.code() == absl::StatusCode::kAborted && !fs::exists(ShiftDirectory(game)),
      "A document is not written into an owned game: " + Said(refused));
  {
    auto admission = operation::Lock::Acquire(game);
    expect(
        admission.ok() && (*admission)->Release(owner.token, owner.revision, true).ok(),
        "The test must release the game");
  }
  expect(CheckGameIsFree(game, patience, {}).ok(), "A released game is free");
}

std::string Inventory(const fs::path& game) {
  // The rows of the game's inventory under the shift directory, one a line: path, kind, role, producer.
  std::string text;
  const YAML::Node inventory = YAML::LoadFile(hm::game_storage::StatePath(game, "manifest.json").string());
  for (const auto& entry : inventory["files"]) {
    const std::string path = entry["path"].as<std::string>();
    if (path.rfind("_hockeymon/shifts", 0) == 0)
      text += path + " " + entry["kind"].as<std::string>() + " " + entry["role"].as<std::string>() + " " +
          entry["producer"].as<std::string>() + "\n";
  }
  return text;
}

void Documents(const fs::path& root) {
  // The first document of a game makes its private state; the inventory then lists what the shift directory
  // holds, by the roles it gives every game's state, with this producer.
  const fs::path game = root / "game-a";
  fs::create_directories(game);
  Write(game / "game-a_telemetry-3.db", "a recording");
  const auto patience = std::chrono::milliseconds(300);
  const absl::Status written = WriteDocument(game, "imported-a.json", "{\"a\": 1}\n", patience, {});
  expect(written.ok(), "A document must be written into a game without state: " + Said(written));
  expect(
      Joined(Listed(game)) == "_hockeymon game-a_telemetry-3.db" &&
          Joined(Listed(game / "_hockeymon")) == ".manifest.lock manifest.json shifts" &&
          Joined(Listed(ShiftDirectory(game))) == ".lock imported-a.json work" &&
          Read(ListPath(game, "imported-a")) == "{\"a\": 1}\n",
      "The game's root gains nothing but its state directory: " + Joined(Listed(game / "_hockeymon")));
  expect(
      Inventory(game) ==
          "_hockeymon/shifts directory saved-state shifts\n"
          "_hockeymon/shifts/.lock file recovery shifts\n"
          "_hockeymon/shifts/imported-a.json file saved-state shifts\n"
          "_hockeymon/shifts/work directory temporary shifts\n",
      "The inventory lists the shift directory with its roles and its producer:\n" + Inventory(game));
  // A second document, and the first again: the inventory keeps who made a row first.
  expect(
      WriteDocument(game, "imported-b.json", "{}", patience, {}).ok() &&
          WriteDocument(game, "imported-a.json", "{\"a\": 2}\n", patience, {}).ok() &&
          Read(ListPath(game, "imported-a")) == "{\"a\": 2}\n" &&
          Inventory(game) ==
              "_hockeymon/shifts directory saved-state shifts\n"
              "_hockeymon/shifts/.lock file recovery shifts\n"
              "_hockeymon/shifts/imported-a.json file saved-state shifts\n"
              "_hockeymon/shifts/imported-b.json file saved-state shifts\n"
              "_hockeymon/shifts/work directory temporary shifts\n",
      "A second document is listed beside the first:\n" + Inventory(game));
  // A command that is stopped, or that does not wait for a held lock, writes nothing.
  Waiting stopped;
  stopped.cancelled = [] { return true; };
  expect(
      Said(WriteDocument(game, "imported-c.json", "{}", patience, stopped)) ==
              "CANCELLED: stopped before anything was written" &&
          !fs::exists(ListPath(game, "imported-c")),
      "A stopped command writes nothing: " + Said(WriteDocument(game, "imported-c.json", "{}", patience, stopped)));
  // A document that cannot be saved is said as the save says it, and the inventory is left as it was.
  const std::string listed_before = Inventory(game);
  expect(
      Said(WriteDocument(game, ".hidden.json", "{}", patience, {})) ==
              "INVALID_ARGUMENT: a shift document has a plain file name" &&
          Inventory(game) == listed_before,
      "A document that is not saved is not listed");
  // A document that is saved where the inventory cannot be refreshed: both are said.
  const fs::path unlisted = root / "unlisted";
  fs::create_directories(unlisted / "_hockeymon" / ".manifest.lock");
  const absl::Status of_unlisted = WriteDocument(unlisted, "imported-a.json", "{}", patience, {});
  expect(
      of_unlisted.code() == absl::StatusCode::kUnknown &&
          of_unlisted.message().find("imported-a.json is saved, but the game's inventory could not be refreshed: ") ==
              0 &&
          Read(ListPath(unlisted, "imported-a")) == "{}",
      "A saved document whose inventory could not be refreshed: " + Said(of_unlisted));
  auto held = ShiftLock::Take(game, {});
  Waiting no_wait;
  no_wait.wait = false;
  expect(
      WriteDocument(game, "imported-c.json", "{}", patience, no_wait).code() == absl::StatusCode::kAborted &&
          !fs::exists(ListPath(game, "imported-c")),
      "A command that does not wait writes nothing while the lock is held");
}

void ListedNames(const fs::path& root) {
  // The game's inventory tells what a file is by parts of its name. An import whose document it would list as
  // something else than it lists the shift directory is found, with what it would be listed as and the part
  // of the name that does it: the shortest such part, and the first of two as short.
  const auto found = [](const std::string& name) {
    const auto conflict = FindImportNameConflict(name);
    return conflict ? conflict->word + " " + conflict->role : std::string("none");
  };
  const std::vector<std::pair<std::string, std::string>> names = {
      {"journal", "journal recovery"},
      {"2026-journal-b", "journal recovery"},
      {"journals", "journal recovery"},
      {"recovery", "recovery recovery"},
      {"a_recovery_1", "recovery recovery"},
      {"hstream-finalize-1", "hstream-finalize- recovery"},
      {"a-hstream-finalize-", "hstream-finalize- recovery"},
      {"recovery-journal", "journal recovery"},
      {"journal-recovery", "journal recovery"},
      {"journaljournal", "journal recovery"},
      {"hstream-finalize-recovery", "recovery recovery"},
      {"xrecoveryjournalx", "journal recovery"},
      {std::string(25, 'a') + "journal", "journal recovery"},
      // What only comes near a word the inventory knows, or holds one where the inventory looks for it
      // at a name's beginning or as the whole name, is an import's name like any other.
      {"a", "none"},
      {"final", "none"},
      {"journa", "none"},
      {"ournal", "none"},
      {"jour-nal", "none"},
      {"recover", "none"},
      {"ecovery", "none"},
      {"hstream-finalize", "none"},
      {"hstream_finalize-1", "none"},
      {"finalize-1", "none"},
      {"lock", "none"},
      {"a-lock", "none"},
      {"work", "none"},
      {"hstream-job-1", "none"},
      {"hstream-runtime", "none"},
      {"hstream-stitch-1", "none"},
      {"hstream-rink-1", "none"},
      {"play_tracker_config", "none"},
      {"manifest", "none"},
      {std::string(32, 'j'), "none"}};
  for (const auto& [name, said] : names)
    expect(
        IsImportName(name) && found(name) == said,
        "What the inventory makes of an import named " + name + ": " + found(name) + ", expected " + said);

  // The answers are the inventory's own: each of those documents, written into a game, is listed with the
  // role that was foretold, and a name without a conflict with the role of the shift directory.
  const fs::path game = root / "listed-names";
  fs::create_directories(game);
  for (const auto& [name, said] : names)
    expect(
        WriteDocument(game, ImportedListName(name) + ".json", "{}", std::chrono::milliseconds(300), {}).ok(),
        "A document named for " + name + " must be written");
  const YAML::Node inventory = YAML::LoadFile(hm::game_storage::StatePath(game, "manifest.json").string());
  std::map<std::string, std::string> roles;
  for (const auto& entry : inventory["files"])
    roles[entry["path"].as<std::string>()] = entry["role"].as<std::string>();
  const std::string directory = roles["_hockeymon/shifts"];
  expect(directory == "saved-state", "The shift directory is listed as saved state: " + directory);
  for (const auto& [name, said] : names) {
    const std::string listed = roles["_hockeymon/shifts/" + ImportedListName(name) + ".json"];
    const auto conflict = FindImportNameConflict(name);
    expect(
        conflict ? listed == conflict->role && listed != directory : listed == directory,
        "The inventory lists the document of an import named " + name + " as " + listed + "; foretold: " + found(name));
  }
}

void Origins(const fs::path& root) {
  const std::string argued =
      "game-at-launch: {hstream_ui: {playback_start_time: '00:05:50', job: {arguments: "
      "[--game-id=game-a, '--stitch-frame-time=00:05:50', '--start-time=00:05:50', -t=60]}}}\n";
  const auto origin = [&](const fs::path& game,
                          const std::string& database,
                          std::optional<int64_t> person = std::nullopt,
                          const std::string& run = "") {
    RunOriginRequest request;
    request.game = game;
    request.game_id = "game-a";
    request.database = game / database;
    request.run_id = run;
    request.person_ns = person;
    return Found(FindRunOrigin(request));
  };
  const std::string none =
      "FAILED_PRECONDITION: the game time at which the run of game-a_telemetry-3.db begins is not "
      "recorded: its database states no launch time, and no completed receipt and no sidecar of its "
      "archives states one";

  // 1 and 2: the run's archived launch. The first sample's own time comes before the start that was asked
  // for, where a run recorded both.
  const fs::path both = root / "origin-both";
  Record(
      both / "game-a_telemetry-3.db",
      "run-a",
      "game-a",
      300000,
      "launch: {start-time-ns: 300000000000, first-sample-time-ns: 300016683333}\n" + argued);
  Write(both / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 111000, {"game-a_telemetry-3.db"}));
  Write(both / "game-a-program_4k_output-with-audio-3.mp4", "video");
  Write(both / "game-a-program_4k_output-with-audio-3.mp4.hstream-archive.json", Sidecar(222000));
  expect(
      origin(both, "game-a_telemetry-3.db") == "300016683333 launch.first-sample-time-ns",
      "The first sample's own time is the origin: " + origin(both, "game-a_telemetry-3.db"));
  // An origin read from a database names the run it is the origin of and how many samples the run has.
  {
    RunOriginRequest request;
    request.game = both;
    request.game_id = "game-a";
    request.database = both / "game-a_telemetry-3.db";
    const auto of_run = FindRunOrigin(request);
    expect(
        of_run.ok() && of_run->run_id == "run-a" && of_run->sample_count == 300000,
        "An origin names its run and the run's samples");
  }
  const fs::path asked = root / "origin-asked";
  Record(
      asked / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: 300000000000}\n" + argued);
  Write(asked / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 111000, {"game-a_telemetry-3.db"}));
  expect(
      origin(asked, "game-a_telemetry-3.db") == "300000000000 launch.start-time-ns",
      "The start that was asked for is the origin: " + origin(asked, "game-a_telemetry-3.db"));
  // A launch time that is no whole number is not used, and the next source is asked.
  const fs::path spelled = root / "origin-spelled";
  Record(
      spelled / "game-a_telemetry-3.db",
      "run-a",
      "game-a",
      300000,
      "launch: {first-sample-time-ns: 3.0e11, start-time-ns: '0x10'}\n" + argued);
  expect(
      origin(spelled, "game-a_telemetry-3.db") ==
          "350000000000 launch-arguments | the run's launch.first-sample-time-ns is no whole number of nanoseconds "
          "within a day of game time and is not used | the run's launch.start-time-ns is no whole number of nanoseconds "
          "within a day of game time and is not used",
      "A launch time that is no whole number is passed over: " + origin(spelled, "game-a_telemetry-3.db"));
  // What a launch states in another shape than a number in digits is passed over the same way, and so is a time
  // past a day of game time: a start is never past a day, and nothing multiplies what a file states unasked.
  const std::string not_first =
      " | the run's launch.first-sample-time-ns is no whole number of nanoseconds within a day of game time and is "
      "not used";
  const std::string not_asked =
      " | the run's launch.start-time-ns is no whole number of nanoseconds within a day of game time and is not used";
  int shape = 0;
  for (const std::string& stated : std::vector<std::string>{
           "''",
           "[300000000000]",
           "{ns: 300000000000}",
           "~",
           "-1",
           "+300000000000",
           "' 300000000000'",
           "300000000000.0",
           "86400000000001",
           "9223372036854775807",
           "9223372036854775808",
           "18446744073709551616",
           "99999999999999999999999999"}) {
    const fs::path game = root / ("origin-shape-" + std::to_string(shape++));
    Record(
        game / "game-a_telemetry-3.db",
        "run-a",
        "game-a",
        300000,
        "launch: {first-sample-time-ns: " + stated + ", start-time-ns: " + stated + "}\n" + argued);
    expect(
        origin(game, "game-a_telemetry-3.db") == "350000000000 launch-arguments" + not_first + not_asked,
        "A launch time written " + stated + " is passed over: " + origin(game, "game-a_telemetry-3.db"));
  }
  const fs::path day = root / "origin-day";
  Record(day / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: 86400000000000}\n");
  expect(
      origin(day, "game-a_telemetry-3.db") == "86400000000000 launch.start-time-ns",
      "A launch at the last nanosecond of a day is an origin: " + origin(day, "game-a_telemetry-3.db"));
  const fs::path first_only = root / "origin-first-only";
  Record(
      first_only / "game-a_telemetry-3.db",
      "run-a",
      "game-a",
      300000,
      "launch: {first-sample-time-ns: soon, start-time-ns: 300000000000}\n");
  expect(
      origin(first_only, "game-a_telemetry-3.db") == "300000000000 launch.start-time-ns" + not_first,
      "A first sample's time that is none leaves the start that was asked for: " +
          origin(first_only, "game-a_telemetry-3.db"));

  // 3: an older desktop's archive. The argument is matched by its name, and compared with the saved start as
  // a time.
  const fs::path legacy = root / "origin-legacy";
  Record(legacy / "hstream_telemetry-3.db", "run-a", "game-a", 300000, argued);
  Write(legacy / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 111000, {"hstream_telemetry-3.db"}));
  expect(
      origin(legacy, "hstream_telemetry-3.db") == "350000000000 launch-arguments",
      "The older launch argument is the origin: " + origin(legacy, "hstream_telemetry-3.db"));
  const auto with_launch = [&](const std::string& name, const std::string& saved, const std::string& arguments) {
    const fs::path game = root / name;
    Record(
        game / "game-a_telemetry-3.db",
        "run-a",
        "game-a",
        300000,
        "game-at-launch: {hstream_ui: {" + saved + "job: {arguments: [" + arguments + "]}}}\n");
    return origin(game, "game-a_telemetry-3.db");
  };
  // A saved start that a YAML 1.1 writer left as a number of seconds is the same time.
  expect(
      with_launch("origin-respelled", "playback_start_time: 61.028999999999996, ", "'--start-time=00:01:01.029'") ==
          "61029000000 launch-arguments",
      "A saved start respelled as a number is compared as a time");
  expect(
      with_launch("origin-respelled-hours", "playback_start_time: 36000, ", "'--start-time=10:00:00'") ==
          "36000000000000 launch-arguments",
      "A saved start of ten hours respelled as an integer is compared as a time");
  expect(
      with_launch("origin-seconds", "playback_start_time: '5.5', ", "'--start-time=00:00:05.500'") ==
          "5500000000 launch-arguments",
      "Two spellings of one time are one time");
  expect(
      with_launch("origin-zero", "playback_start_time: '00:00:00', ", "'--start-time=0'") == "0 launch-arguments",
      "A start of zero that was asked for is an origin");
  const std::string unused =
      "; the run's launch has a --start-time argument that is not the playback start saved with it: it is not used";
  expect(
      with_launch("origin-differs", "playback_start_time: '00:05:51', ", "'--start-time=00:05:50'") == none + unused,
      "An argument that is not the saved start is not used");
  expect(
      with_launch("origin-unsaved", "", "'--start-time=00:05:50'") == none + unused,
      "An argument without a saved start is not used");
  expect(
      with_launch(
          "origin-twice", "playback_start_time: '00:05:50', ", "'--start-time=00:05:50', '--start-time=00:05:50'") ==
          none + unused,
      "Two start arguments are not one");
  expect(
      with_launch("origin-no-time", "playback_start_time: 'later', ", "'--start-time=later'") == none + unused,
      "An argument that is no time is not used");
  // What is no time equals nothing, a start of zero included.
  expect(
      with_launch("origin-no-time-zero", "playback_start_time: '00:00:00', ", "'--start-time=later'") == none + unused,
      "An argument that is no time is not the saved start of zero");
  expect(
      with_launch("origin-twice-zero", "playback_start_time: '0', ", "'--start-time=0', '--start-time=0'") ==
          none + unused,
      "Two start arguments of zero are not one");
  expect(
      with_launch("origin-zero-saved-no-time", "playback_start_time: 'later', ", "'--start-time=0'") == none + unused,
      "A saved start that is no time is not an argument of zero");
  expect(
      with_launch("origin-zero-saved-list", "playback_start_time: [0], ", "'--start-time=0'") == none + unused,
      "A saved start that is a list is not an argument of zero");
  expect(
      with_launch("origin-zero-unsaved", "", "'--start-time=0'") == none + unused,
      "An argument of zero without a saved start is not used");
  expect(
      with_launch("origin-past-a-day", "playback_start_time: '24:00:00.001', ", "'--start-time=24:00:00.001'") ==
          none + "; the run's launch has a --start-time argument past a day of game time: it is not used",
      "An argument past a day of game time is not used");
  expect(
      with_launch("origin-a-day", "playback_start_time: '24:00:00', ", "'--start-time=24:00:00'") ==
          "86400000000000 launch-arguments",
      "An argument of a whole day is an origin");
  // The stitch frame time has the same text and is another option; a start typed apart from its option is not read.
  expect(
      with_launch(
          "origin-other-option",
          "playback_start_time: '00:05:50', ",
          "'--stitch-frame-time=00:05:50', '--start-time', '00:05:50'") == none,
      "Another option with the same time is not the start");
  expect(with_launch("origin-not-a-list", "playback_start_time: '00:05:50', ", "") == none, "No arguments, no start");

  // 4: a completed receipt whose artifacts name the database, by file name.
  const fs::path receipt = root / "origin-receipt";
  Record(receipt / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {stage-index: 0}\n");
  Write(
      receipt / "_hockeymon" / "hstream-job-1.yaml",
      Receipt("complete", 372000, {"game-a-program_4k_output-with-audio-3.mp4", "game-a_telemetry-3.db"}));
  Write(receipt / "_hockeymon" / "hstream-job-2.yaml", Receipt("admitted", 111000, {"game-a_telemetry-3.db"}));
  Write(
      receipt / "_hockeymon" / "hstream-job-3.yaml",
      Receipt("complete", 111000, {"game-a_telemetry-4.db", "other-game-a_telemetry-3.db"}));
  Write(receipt / "_hockeymon" / "hstream-job-4.yaml", "state: complete\nartifacts: [: not YAML");
  Write(receipt / "_hockeymon" / "hstream-job-5.yml", Receipt("complete", 111000, {"game-a_telemetry-3.db"}));
  Write(receipt / "_hockeymon" / "other-job-6.yaml", Receipt("complete", 111000, {"game-a_telemetry-3.db"}));
  Write(
      receipt / "_hockeymon" / "hstream-job-7.yaml",
      "state: complete\nstart_time_ms: soon\nartifacts:\n  - destination: game-a_telemetry-3.db\n");
  Write(receipt / "_hockeymon" / "work" / "hstream-job-8.yaml", Receipt("complete", 111000, {"game-a_telemetry-3.db"}));
  Write(receipt / "game-a-program_4k_output-with-audio-3.mp4", "video");
  Write(receipt / "game-a-program_4k_output-with-audio-3.mp4.hstream-archive.json", Sidecar(222000));
  expect(
      origin(receipt, "game-a_telemetry-3.db") == "372000000000 receipt",
      "A completed receipt that names the database states the origin: " + origin(receipt, "game-a_telemetry-3.db"));
  // Two completed receipts that state two starts for one database: neither is used, and that is said.
  Write(receipt / "_hockeymon" / "hstream-job-9.yaml", Receipt("complete", 373000, {"game-a_telemetry-3.db"}));
  expect(
      origin(receipt, "game-a_telemetry-3.db") ==
          "222000000000 sidecar | completed receipts name game-a_telemetry-3.db with 2 different starts: none of them is used",
      "Receipts that disagree are not used: " + origin(receipt, "game-a_telemetry-3.db"));
  Write(receipt / "_hockeymon" / "hstream-job-9.yaml", Receipt("complete", 372000, {"game-a_telemetry-3.db"}));
  expect(origin(receipt, "game-a_telemetry-3.db") == "372000000000 receipt", "Receipts that agree are one start");
  // A receipt whose start is past a day of game time states none, whatever the number: said, and not used.
  const std::string late =
      " | a completed receipt names game-a_telemetry-3.db with a start past a day of game time: it is not used";
  for (const int64_t start : {int64_t{86400001}, int64_t{18446744073709}, std::numeric_limits<int64_t>::max()}) {
    Write(receipt / "_hockeymon" / "hstream-job-9.yaml", Receipt("complete", start, {"game-a_telemetry-3.db"}));
    expect(
        origin(receipt, "game-a_telemetry-3.db") == "372000000000 receipt" + late,
        "A receipt's start past a day is not used: " + origin(receipt, "game-a_telemetry-3.db"));
  }
  fs::remove(receipt / "_hockeymon" / "hstream-job-9.yaml");
  // A receipt is read up to four megabytes; a larger one, and a directory of a receipt's name, say nothing.
  const fs::path sized = root / "origin-receipt-size";
  std::string padded = Receipt("complete", 372000, {"game-a_telemetry-3.db"}) + "# ";
  padded += std::string((size_t{4} << 20) - padded.size(), 'x');
  Write(sized / "_hockeymon" / "hstream-job-1.yaml", padded);
  fs::create_directories(sized / "_hockeymon" / "hstream-job-0.yaml");
  expect(
      origin(sized, "game-a_telemetry-3.db") == "372000000000 receipt",
      "A receipt of four megabytes is read: " + origin(sized, "game-a_telemetry-3.db"));
  Write(sized / "_hockeymon" / "hstream-job-1.yaml", padded + "x");
  expect(
      origin(sized, "game-a_telemetry-3.db") == none,
      "A receipt above four megabytes is not read: " + origin(sized, "game-a_telemetry-3.db"));
  const fs::path midnight = root / "origin-receipt-day";
  Write(midnight / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 86400000, {"game-a_telemetry-3.db"}));
  expect(
      origin(midnight, "game-a_telemetry-3.db") == "86400000000000 receipt",
      "A receipt's start of a whole day is an origin: " + origin(midnight, "game-a_telemetry-3.db"));

  // 5: the sidecar of an archive with the database's label and number.
  const fs::path sidecar = root / "origin-sidecar";
  Record(sidecar / "game-a_telemetry--trial-3.db", "run-a", "game-a", 300000, "");
  Write(sidecar / "game-a-program_4k_output-with-audio--trial-3.mp4", "video");
  Write(sidecar / "game-a-program_4k_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(596000));
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4", "video");
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(596000));
  // Archives of another label or number, and another game's, are other runs'.
  for (const char* other :
       {"game-a-program_4k_output-with-audio-3.mp4",
        "game-a-program_4k_output-with-audio--trial-4.mp4",
        "game-a-program_4k_output-with-audio--other-3.mp4",
        "other-program_4k_output-with-audio--trial-3.mp4"}) {
    Write(sidecar / other, "video");
    Write(sidecar / (std::string(other) + ".hstream-archive.json"), Sidecar(111000));
  }
  Write(sidecar / "game-a-tracking_output-with-audio--trial-3.mp4", "video");
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db") == "596000000000 sidecar",
      "The sidecar of the run's archive states the origin: " + origin(sidecar, "game-a_telemetry--trial-3.db"));
  // Highlights can write a typed start into one sidecar: two sidecars of one run that disagree are not used.
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(600000));
  const std::string disagree = " | the sidecars of the run's archives state 2 different starts: none of them is used";
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db") ==
          "FAILED_PRECONDITION: the game time at which the run of game-a_telemetry--trial-3.db begins is not recorded: its "
          "database states no launch time, and no completed receipt and no sidecar of its archives states one; the "
          "sidecars of the run's archives state 2 different starts: none of them is used",
      "Sidecars that disagree are not used: " + origin(sidecar, "game-a_telemetry--trial-3.db"));
  // 6: the person's word, where nothing is recorded; with it what was noted is kept.
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db", 601000000000) == "601000000000 person" + disagree,
      "The person's word is the last source: " + origin(sidecar, "game-a_telemetry--trial-3.db", 601000000000));
  // A sidecar whose start is past a day of game time states none; the run's other sidecar still does.
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(86400001));
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db") ==
          "596000000000 sidecar | a sidecar of the run's archives states a start past a day of game time: it is not used",
      "A sidecar's start past a day is not used: " + origin(sidecar, "game-a_telemetry--trial-3.db"));
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(999999999999999));
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db") ==
          "596000000000 sidecar | a sidecar of the run's archives states a start past a day of game time: it is not used",
      "The largest start a sidecar can state is not used: " + origin(sidecar, "game-a_telemetry--trial-3.db"));
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(86400000));
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db").rfind("FAILED_PRECONDITION: ", 0) == 0,
      "A sidecar's start of a whole day is a start, and here another than the first sidecar's");
  Write(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4.hstream-archive.json", Sidecar(600000));
  // The person's word is a time within a day too.
  for (const int64_t word : {int64_t{-1}, int64_t{86400000000001}, std::numeric_limits<int64_t>::max()})
    expect(
        origin(sidecar, "game-a_telemetry--trial-3.db", word) ==
            "INVALID_ARGUMENT: the start given for the run is no time within a day of game time",
        "A word past a day is refused: " + origin(sidecar, "game-a_telemetry--trial-3.db", word));
  expect(
      origin(sidecar, "game-a_telemetry--trial-3.db", 86400000000000) == "86400000000000 person" + disagree,
      "A word of a whole day is an origin");

  // No start is assumed, zero least of all.
  const fs::path silent = root / "origin-silent";
  Record(silent / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {stage-index: 0}\n");
  expect(
      origin(silent, "game-a_telemetry-3.db") == none,
      "A run that states no start has none: " + origin(silent, "game-a_telemetry-3.db"));
  expect(origin(silent, "game-a_telemetry-3.db", 0) == "0 person", "Zero is an origin only as the person's word");
  // A person's word beside a recorded origin: the same to the millisecond, or a refusal with both.
  expect(
      origin(asked, "game-a_telemetry-3.db", 300000000000) == "300000000000 launch.start-time-ns",
      "A word that agrees leaves the record");
  expect(
      origin(both, "game-a_telemetry-3.db", 300016999999) == "300016683333 launch.first-sample-time-ns",
      "Agreement is to the millisecond");
  expect(
      origin(asked, "game-a_telemetry-3.db", 301000000000) ==
          "INVALID_ARGUMENT: the start given for the run, 00:05:01.000, is not its recorded start, 00:05:00.000 (launch.start-time-ns)",
      "A word against the record is refused with both: " + origin(asked, "game-a_telemetry-3.db", 301000000000));

  // The database need not be there any more: a receipt and a sidecar still name it.
  expect(
      fs::remove(receipt / "game-a_telemetry-3.db") &&
          origin(receipt, "game-a_telemetry-3.db") == "372000000000 receipt",
      "A receipt outlives its database");
  expect(
      fs::remove(sidecar / "game-a_telemetry--trial-3.db") &&
          fs::remove(sidecar / "game-a-stitched_output-with-audio--trial-3.mp4") &&
          origin(sidecar, "game-a_telemetry--trial-3.db") == "596000000000 sidecar",
      "A sidecar outlives its database: " + origin(sidecar, "game-a_telemetry--trial-3.db"));
  // Without a game only the database is asked.
  RunOriginRequest alone;
  alone.game_id = "game-a";
  alone.database = asked / "game-a_telemetry-3.db";
  expect(Found(FindRunOrigin(alone)) == "300000000000 launch.start-time-ns", "A database alone states its launch");
  alone.database = receipt / "game-a_telemetry-3.db";
  expect(!FindRunOrigin(alone).ok(), "Without a game no receipt is read");
  // Nor is the directory the process stands in a game: standing in one whose receipt names the database, a
  // request without a game still reads no receipt.
  const fs::path stood = fs::current_path();
  fs::current_path(receipt);
  alone.database = "game-a_telemetry-3.db";
  const std::string of_alone = Found(FindRunOrigin(alone));
  fs::current_path(stood);
  expect(of_alone == none, "Without a game the directory the process stands in is not asked: " + of_alone);

  // Which run: the database's one completed run of the game, or the one that is named.
  const fs::path runs = root / "origin-runs";
  Record(runs / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: 300000000000}\n");
  Record(runs / "game-a_telemetry-3.db", "run-other", "game-b", 5, "launch: {start-time-ns: 1000000000}\n");
  Record(runs / "game-a_telemetry-3.db", "run-unfinished", "game-a", 5, "launch: {start-time-ns: 2000000000}\n", false);
  expect(
      origin(runs, "game-a_telemetry-3.db") == "300000000000 launch.start-time-ns",
      "The game's one completed run is the run");
  expect(
      origin(runs, "game-a_telemetry-3.db", std::nullopt, "run-other") == "1000000000 launch.start-time-ns",
      "A named run is the run, whatever its game");
  expect(
      origin(runs, "game-a_telemetry-3.db", std::nullopt, "run-unfinished") ==
          "NOT_FOUND: " + (runs / "game-a_telemetry-3.db").string() + " holds no completed run run-unfinished",
      "A run that did not complete is none");
  expect(
      origin(runs, "game-a_telemetry-3.db", std::nullopt, "run-z") ==
          "NOT_FOUND: " + (runs / "game-a_telemetry-3.db").string() + " holds no completed run run-z",
      "A run that is not there");
  Record(runs / "game-a_telemetry-3.db", "run-b", "game-a", 7, "launch: {start-time-ns: 3000000000}\n");
  expect(
      origin(runs, "game-a_telemetry-3.db") ==
          "FAILED_PRECONDITION: " + (runs / "game-a_telemetry-3.db").string() +
              " holds more than one completed run of the game game-a: name the run",
      "Two completed runs of the game leave a choice: " + origin(runs, "game-a_telemetry-3.db"));
  expect(
      origin(runs, "game-a_telemetry-3.db", std::nullopt, "run-b") == "3000000000 launch.start-time-ns",
      "One of them, named");
  const fs::path foreign = root / "origin-foreign";
  Record(foreign / "game-a_telemetry-3.db", "run-other", "game-b", 5, "launch: {start-time-ns: 1000000000}\n");
  expect(
      origin(foreign, "game-a_telemetry-3.db") ==
          "NOT_FOUND: " + (foreign / "game-a_telemetry-3.db").string() + " holds no completed run of the game game-a",
      "Another game's run is not this game's");
  // A file that is no recording is damage, not a missing origin.
  const fs::path broken = root / "origin-broken";
  Write(broken / "game-a_telemetry-3.db", "this is no database");
  const std::string damaged = origin(broken, "game-a_telemetry-3.db");
  expect(
      damaged.rfind(
          "DATA_LOSS: " + (broken / "game-a_telemetry-3.db").string() + " cannot be read as a telemetry database: ",
          0) == 0,
      "A file that is no recording is damage: " + damaged);
  // So is a database that is not a telemetry database, though it holds tables of the same names.
  const fs::path other = root / "origin-other-database";
  fs::create_directories(other);
  {
    sqlite3* made = nullptr;
    sqlite3_open((other / "game-a_telemetry-3.db").c_str(), &made);
    sqlite3_exec(
        made,
        "CREATE TABLE runs(run_id TEXT, game_id TEXT, completed INTEGER, sample_count INTEGER);"
        "CREATE TABLE config_events(run_id TEXT, event_id INTEGER, kind TEXT, artifact_contents TEXT);"
        "INSERT INTO runs VALUES('run-a','game-a',1,5);"
        "INSERT INTO config_events VALUES('run-a',1,'run-configuration','launch: {start-time-ns: 1000000000}');",
        nullptr,
        nullptr,
        nullptr);
    sqlite3_close(made);
  }
  const std::string foreign_kind = origin(other, "game-a_telemetry-3.db");
  expect(
      foreign_kind ==
          "DATA_LOSS: " + (other / "game-a_telemetry-3.db").string() +
              " cannot be read as a telemetry database: Unsupported hockey telemetry database schema",
      "A database of another kind is damage: " + foreign_kind);
  // A run that archived two launch configurations, or one that is no YAML, states no launch.
  const fs::path twice = root / "origin-twice-archived";
  Record(twice / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: 300000000000}\n");
  {
    hm::recording::Database database((twice / "game-a_telemetry-3.db").string(), true);
    database.Exec(
        "INSERT INTO config_events VALUES('run-a',2,0,'run-configuration','','','run.yaml','launch: {start-time-ns: 1}')");
  }
  expect(
      origin(twice, "game-a_telemetry-3.db") ==
          none + "; the run archived more than one launch configuration: none of them is used",
      "Two archived configurations are not one: " + origin(twice, "game-a_telemetry-3.db"));
  const fs::path unreadable = root / "origin-unreadable";
  Record(unreadable / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: [");
  expect(
      origin(unreadable, "game-a_telemetry-3.db") ==
          none + "; the run's archived launch configuration cannot be read and is not used",
      "A configuration that is no YAML states nothing: " + origin(unreadable, "game-a_telemetry-3.db"));
}

void Archives(const fs::path& root) {
  const auto start =
      [&](const fs::path& game, const std::string& archive, std::optional<int64_t> person = std::nullopt) {
        ArchiveStartRequest request;
        request.game = game;
        request.game_id = "game-a";
        request.archive_name = archive;
        request.person_ms = person;
        return Found(FindArchiveStart(request));
      };
  const std::string archive = "game-a-program_4k_output-with-audio-3.mp4";
  // A completed receipt that names the archive comes first.
  const fs::path game = root / "start-all";
  Write(game / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 372000, {archive, "game-a_telemetry-3.db"}));
  Record(game / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "launch: {start-time-ns: 300000000000}\n");
  Write(game / archive, "video");
  Write(game / (archive + ".hstream-archive.json"), Sidecar(222000));
  expect(
      start(game, archive) == "372000000000 receipt",
      "A receipt that names the archive states its start: " + start(game, archive));
  // Without one: the origin of the run whose database the archive's name pairs it with.
  fs::remove(game / "_hockeymon" / "hstream-job-1.yaml");
  expect(
      start(game, archive) == "300000000000 launch.start-time-ns",
      "The run of the paired database states the start: " + start(game, archive));
  // What the receipts could not say is kept beside what the database says.
  Write(game / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 372000, {archive}));
  Write(game / "_hockeymon" / "hstream-job-2.yaml", Receipt("complete", 373000, {archive}));
  expect(
      start(game, archive) ==
          "300000000000 launch.start-time-ns | completed receipts name " + archive +
              " with 2 different starts: none of them is used",
      "Receipts that disagree are said beside the database's start: " + start(game, archive));
  fs::remove(game / "_hockeymon" / "hstream-job-1.yaml");
  fs::remove(game / "_hockeymon" / "hstream-job-2.yaml");
  // The pairing is by name, the labelled database before the one without the label, and the first that is there.
  const std::string labelled = "game-a-program_4k_output-with-audio--trial-3.mp4";
  expect(
      start(game, labelled) == "300000000000 launch.start-time-ns",
      "An archive with a label pairs with the database of its number");
  Record(game / "game-a_telemetry--trial-3.db", "run-t", "game-a", 5, "launch: {start-time-ns: 400000000000}\n");
  expect(
      start(game, labelled) == "400000000000 launch.start-time-ns" &&
          start(game, archive) == "300000000000 launch.start-time-ns",
      "The labelled database comes first for the labelled archive");
  // A paired database that states no start: its own sources 4 and 5 are asked, which find the archive's sidecar.
  const fs::path quiet = root / "start-quiet";
  Record(quiet / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "");
  Write(quiet / archive, "video");
  Write(quiet / (archive + ".hstream-archive.json"), Sidecar(222000));
  expect(
      start(quiet, archive) == "222000000000 sidecar",
      "The archive's sidecar states its start: " + start(quiet, archive));
  // No database at all: the archive's own sidecar.
  const fs::path bare = root / "start-bare";
  Write(bare / archive, "video");
  Write(bare / (archive + ".hstream-archive.json"), Sidecar(171000));
  expect(
      start(bare, archive) == "171000000000 sidecar",
      "An archive without a database has its sidecar: " + start(bare, archive));
  // A file that is no published archive has a receipt that names it, its sidecar or the person's word.
  Write(bare / "game-a-reel.mp4.hstream-archive.json", Sidecar(5000));
  expect(start(bare, "game-a-reel.mp4") == "5000000000 sidecar", "Any file's sidecar states its start");
  // It has no run's database, whatever its name ends in. The pairing reads the number at the end of any name,
  // and gives a name without one the database of an older stem that has none: this game has the databases such
  // names pair with, of the runs 1, 3 and 17 and an older one without a number, each with its own start.
  const fs::path others = root / "start-others";
  Record(others / "game-a_telemetry-1.db", "run-1", "game-a", 5, "launch: {start-time-ns: 100000000000}\n");
  Record(others / "game-a_telemetry-3.db", "run-3", "game-a", 5, "launch: {start-time-ns: 300000000000}\n");
  Record(others / "game-a_telemetry-17.db", "run-17", "game-a", 5, "launch: {start-time-ns: 600000000000}\n");
  Record(others / "hstream_telemetry.db", "run-old", "game-a", 5, "launch: {start-time-ns: 500000000000}\n");
  // The game's archives begin where their runs do: a name with a number, with a label, with its extension in
  // capitals, and without a number.
  for (const auto& [name, begins] : std::vector<std::pair<std::string, std::string>>{
           {"game-a-program_4k_output-with-audio-3.mp4", "300000000000"},
           {"game-a-tracking_output-with-audio--trial-1.mp4", "100000000000"},
           {"game-a-stitched_output-17.MP4", "600000000000"},
           {"game-a-tracking_output-with-audio.mp4", "500000000000"}})
    expect(
        start(others, name) == begins + " launch.start-time-ns",
        "An archive of the game begins where its run does: " + name + ": " + start(others, name));
  // Files that are none: two reels of Program 3 as Highlights names them, a player's video, a note, a name
  // without an extension, another game's archive, an archive's name with another extension, without one and
  // with something after it, two names without a number, and a master of the older pipeline, which is named
  // without the game's id, with a number and without one.
  for (const std::string& name : std::vector<std::string>{
           "game-a-highlights-program-3-1.mp4",
           "game-a-highlights-program-3-17.mp4",
           "player-17.mp4",
           "notes-3.txt",
           "x-3",
           "game-b-program_4k_output-with-audio-3.mp4",
           "game-a-program_4k_output-with-audio-3.mov",
           "game-a-program_4k_output-with-audio-3",
           "game-a-program_4k_output-with-audio-3.mp4.part",
           "my-video.mp4",
           "notes.txt",
           "tracking_output-with-audio-3.mp4",
           "tracking_output-with-audio.mp4"}) {
    expect(
        start(others, name) ==
            "FAILED_PRECONDITION: the game time at which " + name +
                " begins is not recorded: no completed receipt names it and it has no sidecar that states a start; its "
                "name is not that of an archive of the game game-a, so no run's database is asked. No start is assumed",
        "A file that is no archive of the game is of no run: " + name + ": " + start(others, name));
    expect(
        start(others, name, 0) == "0 person" && start(others, name, 350000) == "350000000000 person",
        "Its start is the person's word: " + name + ": " + start(others, name, 0));
  }
  // Its own sidecar states its start, and a word against that is refused with the sidecar's start, not a run's.
  const std::string reel = "game-a-highlights-program-3-1.mp4";
  Write(others / (reel + ".hstream-archive.json"), Sidecar(222000));
  expect(
      start(others, reel) == "222000000000 sidecar", "Such a file's sidecar states its start: " + start(others, reel));
  expect(start(others, reel, 222000) == "222000000000 sidecar", "A word that agrees with it leaves the sidecar");
  expect(
      start(others, reel, 100000) ==
          "INVALID_ARGUMENT: the start given for " + reel +
              ", 00:01:40.000, is not its recorded start, 00:03:42.000 (sidecar)",
      "A word that is the start of the run its name ends in is against its sidecar: " + start(others, reel, 100000));
  // A completed receipt names files, and one that names such a file states its start before its sidecar.
  Write(others / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 372000, {reel}));
  expect(start(others, reel) == "372000000000 receipt", "A receipt that names any file states its start");
  // Nothing recorded: the person's word, and without it no start: none is assumed.
  const fs::path nothing = root / "start-nothing";
  fs::create_directories(nothing);
  expect(start(nothing, archive, 350000) == "350000000000 person", "The person's word is the last source");
  expect(start(nothing, archive, 0) == "0 person", "Zero is a start only as the person's word");
  expect(
      start(nothing, archive) ==
          "FAILED_PRECONDITION: the game time at which " + archive +
              " begins is not recorded: no completed receipt names it, no database of its run states a start and it has "
              "no sidecar that does. No start is assumed",
      "An archive whose start nothing states has none: " + start(nothing, archive));
  // What was looked at and could not be used is said with the refusal.
  const fs::path noted = root / "start-noted";
  Record(noted / "game-a_telemetry-3.db", "run-other", "game-b", 5, "launch: {start-time-ns: 1000000000}\n");
  Write(noted / (archive + ".hstream-archive.json"), "{\"schema\": 2}");
  const std::string refused = start(noted, archive);
  expect(
      refused.find(
          "No start is assumed; the database the archive's name pairs it with gives no start: " +
          (noted / "game-a_telemetry-3.db").string() +
          " holds no completed run of the game game-a; Unsupported archive sidecar schema at ") != std::string::npos,
      "What could not be used is said: " + refused);
  expect(
      start(noted, archive, 350000).rfind("350000000000 person | the database", 0) == 0,
      "And kept beside the person's word");
  // A start past a day of game time is none: the sidecar's, and the person's.
  const fs::path past = root / "start-past";
  Write(past / (archive + ".hstream-archive.json"), Sidecar(86400001));
  expect(
      start(past, archive) ==
          "FAILED_PRECONDITION: the game time at which " + archive +
              " begins is not recorded: no completed receipt names it, no database of its run states a start and it has "
              "no sidecar that does. No start is assumed; the archive's sidecar states a start past a day of game time: "
              "it is not used",
      "A sidecar's start past a day is not used: " + start(past, archive));
  Write(past / (archive + ".hstream-archive.json"), Sidecar(999999999999999));
  expect(
      start(past, archive, 5000) ==
          "5000000000 person | the archive's sidecar states a start past a day of game time: it is not used",
      "The largest start a sidecar can state is not used: " + start(past, archive, 5000));
  Write(past / (archive + ".hstream-archive.json"), Sidecar(86400000));
  expect(start(past, archive) == "86400000000000 sidecar", "A sidecar's start of a whole day is a start");
  for (const int64_t word : {int64_t{-1}, int64_t{86400001}, std::numeric_limits<int64_t>::max()})
    expect(
        start(nothing, archive, word) ==
                "INVALID_ARGUMENT: the start given for " + archive + " is no time within a day of game time" &&
            start(bare, archive, word) ==
                "INVALID_ARGUMENT: the start given for " + archive + " is no time within a day of game time",
        "A word past a day is refused: " + start(nothing, archive, word));
  expect(start(nothing, archive, 86400000) == "86400000000000 person", "A word of a whole day is a start");
  // A person's word beside a recorded start: the same, or a refusal with both.
  expect(start(bare, archive, 171000) == "171000000000 sidecar", "A word that agrees leaves the record");
  expect(
      start(bare, archive, 0) ==
          "INVALID_ARGUMENT: the start given for " + archive +
              ", 00:00:00.000, is not its recorded start, 00:02:51.000 (sidecar)",
      "A word against the record is refused with both: " + start(bare, archive, 0));
}

ShiftList Detected(const std::string& run, int64_t samples, int64_t origin_ns) {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.clock.origin_ns = origin_ns;
  list.clock.origin_source = "launch.start-time-ns";
  list.source.kind = "detected";
  list.source.database = "game-a_telemetry-3.db";
  list.source.run_id = run;
  list.source.sample_count = samples;
  return list;
}

void Bindings(const fs::path& root) {
  const fs::path game = root / "binding";
  const fs::path database = game / "game-a_telemetry-3.db";
  Record(database, "run-a", "game-a", 300000, "launch: {start-time-ns: 300000000000}\n");
  const auto bound = [&](const ShiftList& list) { return Said(CheckRunBinding(list, game, database)); };
  expect(
      bound(Detected("run-a", 300000, 300000000000)) == "OK",
      "The list of the run is the run's: " + bound(Detected("run-a", 300000, 300000000000)));
  expect(bound(Detected("run-a", 300000, 300000999999)) == "OK", "A clock is compared at whole milliseconds");
  expect(
      bound(Detected("run-b", 300000, 300000000000)) ==
          "FAILED_PRECONDITION: " + database.string() +
              " holds no completed run run-b: the list was made from another run, run-b",
      "Another run: " + bound(Detected("run-b", 300000, 300000000000)));
  expect(
      bound(Detected("run-a", 299999, 300000000000)) ==
          "FAILED_PRECONDITION: the run run-a of " + database.string() +
              " has 300000 samples, and the list was made from 299999",
      "Another number of samples: " + bound(Detected("run-a", 299999, 300000000000)));
  expect(
      bound(Detected("run-a", 300000, 300001000000)) ==
          "FAILED_PRECONDITION: the run run-a begins at 00:05:00.000 (launch.start-time-ns), and the list's clock at "
          "00:05:00.001 (launch.start-time-ns)",
      "Another clock: " + bound(Detected("run-a", 300000, 300001000000)));
  ShiftList clockless = Detected("run-a", 300000, 0);
  clockless.clock.origin_ns.reset();
  clockless.clock.origin_source.clear();
  expect(
      bound(clockless) == "FAILED_PRECONDITION: the list states no origin, so it is the list of no run",
      "A list without an origin");
  ShiftList imported = Detected("run-a", 300000, 300000000000);
  imported.source.kind = "imported";
  expect(
      bound(imported) == "INVALID_ARGUMENT: only a detected list is the list of a run",
      "An import is the list of no run");
  expect(
      Said(CheckRunBinding(Detected("run-a", 300000, 300000000000), game, game / "game-a_telemetry-4.db")) ==
          "NOT_FOUND: " + (game / "game-a_telemetry-4.db").string() + " is not there",
      "A database that is not there cannot bind");

  // A run whose own launch states nothing is bound through the game's other sources, which need the game and
  // its id: a receipt that names the database, and the sidecar of the run's archive.
  const fs::path receipted = root / "binding-receipt";
  Record(receipted / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "");
  Write(receipted / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 372000, {"game-a_telemetry-3.db"}));
  expect(
      Said(CheckRunBinding(Detected("run-a", 300000, 372000000000), receipted, receipted / "game-a_telemetry-3.db")) ==
          "OK",
      "A run whose start a receipt states is bound: " +
          Said(CheckRunBinding(
              Detected("run-a", 300000, 372000000000), receipted, receipted / "game-a_telemetry-3.db")));
  const fs::path sidecarred = root / "binding-sidecar";
  Record(sidecarred / "game-a_telemetry-3.db", "run-a", "game-a", 300000, "");
  Write(sidecarred / "game-a-program_4k_output-with-audio-3.mp4", "video");
  Write(sidecarred / "game-a-program_4k_output-with-audio-3.mp4.hstream-archive.json", Sidecar(596000));
  expect(
      Said(CheckRunBinding(
          Detected("run-a", 300000, 596000000000), sidecarred, sidecarred / "game-a_telemetry-3.db")) == "OK",
      "A run whose start a sidecar states is bound: " +
          Said(CheckRunBinding(
              Detected("run-a", 300000, 596000000000), sidecarred, sidecarred / "game-a_telemetry-3.db")));
  // A run that states no start anywhere, and a database that is none, bind nothing and say why.
  const fs::path startless = root / "binding-startless";
  Record(startless / "game-a_telemetry-3.db", "run-a", "game-a", 0, "");
  const std::string of_startless =
      Said(CheckRunBinding(Detected("run-a", 0, 0), startless, startless / "game-a_telemetry-3.db"));
  expect(
      of_startless.rfind(
          "FAILED_PRECONDITION: the game time at which the run of game-a_telemetry-3.db begins is not ", 0) == 0,
      "A run without a start binds no list: " + of_startless);
  Write(startless / "game-a_telemetry-4.db", "this is no database");
  const std::string of_broken =
      Said(CheckRunBinding(Detected("run-a", 0, 0), startless, startless / "game-a_telemetry-4.db"));
  expect(
      of_broken.rfind(
          "DATA_LOSS: " + (startless / "game-a_telemetry-4.db").string() + " cannot be read as a telemetry database: ",
          0) == 0,
      "A database that is none binds no list: " + of_broken);
  // A list that states no number of samples is not the list of a run without samples.
  Write(startless / "_hockeymon" / "hstream-job-1.yaml", Receipt("complete", 0, {"game-a_telemetry-3.db"}));
  ShiftList countless = Detected("run-a", 0, 0);
  expect(
      Said(CheckRunBinding(countless, startless, startless / "game-a_telemetry-3.db")) == "OK",
      "A run without samples and its list of none: " +
          Said(CheckRunBinding(countless, startless, startless / "game-a_telemetry-3.db")));
  countless.source.sample_count.reset();
  expect(
      Said(CheckRunBinding(countless, startless, startless / "game-a_telemetry-3.db")) ==
          "FAILED_PRECONDITION: the run run-a of " + (startless / "game-a_telemetry-3.db").string() +
              " has 0 samples, and the list was made from 0",
      "A list without a number of samples: " +
          Said(CheckRunBinding(countless, startless, startless / "game-a_telemetry-3.db")));

  // The list's own archive: its name and, where the list recorded one, its size.
  ShiftList list = Detected("run-a", 300000, 300000000000);
  expect(
      Said(CheckArchiveBinding(list, game)) == "INVALID_ARGUMENT: the list names no archive",
      "A list without an archive");
  ArchiveRecord archive;
  archive.name = "game-a-program_4k_output-with-audio-3.mp4";
  list.source.archive = archive;
  expect(
      Said(CheckArchiveBinding(list, game)) == "NOT_FOUND: " + (game / archive.name).string() + " is not there",
      "An archive that is not there");
  Write(game / archive.name, "12345");
  expect(CheckArchiveBinding(list, game).ok(), "An archive of the name is the list's where the list recorded no size");
  list.source.archive->size = 5;
  expect(CheckArchiveBinding(list, game).ok(), "An archive of the name and the size is the list's");
  list.source.archive->size = 6;
  expect(
      Said(CheckArchiveBinding(list, game)) ==
          "FAILED_PRECONDITION: " + (game / archive.name).string() +
              " has 5 bytes and had 6 when the list was made: it is another file",
      "An archive of another size is another file: " + Said(CheckArchiveBinding(list, game)));
  fs::remove(game / archive.name);
  fs::create_directories(game / archive.name);
  expect(
      Said(CheckArchiveBinding(list, game)) ==
          "FAILED_PRECONDITION: " + (game / archive.name).string() + " is not a file",
      "A directory of the archive's name is no archive");
  // A game that cannot be looked into is not a game without the archive.
  Write(root / "binding-file", "a file where a game should be");
  expect(
      Said(CheckArchiveBinding(list, root / "binding-file")) ==
          "UNKNOWN: cannot look at " + (root / "binding-file" / archive.name).string() + ": Not a directory",
      "An archive that cannot be looked at: " + Said(CheckArchiveBinding(list, root / "binding-file")));
  // A link of the archive's name is no archive either: the list's archive is a file of the game.
  fs::remove_all(game / archive.name);
  Write(game / "elsewhere.mp4", "12345");
  fs::create_symlink(game / "elsewhere.mp4", game / archive.name);
  expect(
      Said(CheckArchiveBinding(list, game)) ==
          "FAILED_PRECONDITION: " + (game / archive.name).string() + " is not a file",
      "A link of the archive's name is no archive");
}
} // namespace

int main() {
  // A wait that does not end, as for a lock that a fault gave twice, ends the test: the whole of it takes seconds.
  ::alarm(90);
  const fs::path root = Scratch();
  // Each part gives back every descriptor it opened: a lock, a directory, a listing, a database.
  const size_t open = Descriptors();
  const auto part = [&](const char* name, const std::function<void()>& run) {
    run();
    expect(
        Descriptors() == open,
        std::string(name) + " must leave no descriptor open: " + std::to_string(Descriptors()) + " are, " +
            std::to_string(open) + " were");
  };
  part("The names", [] { Names(); });
  part("The choice of a list", [&] { Choice(root); });
  part("The locks", [&] { Locks(root); });
  part("The saves", [&] { Saves(root); });
  part("The look for an owner", [&] { Owners(root); });
  part("A document's write", [&] { Documents(root); });
  part("The names the inventory knows", [&] { ListedNames(root); });
  part("A run's origin", [&] { Origins(root); });
  part("An archive's start", [&] { Archives(root); });
  part("The bindings", [&] { Bindings(root); });
  fs::remove_all(root);
  return ok ? 0 : 1;
}
