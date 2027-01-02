// The evidence of a game's run as a solve finds it: which file of the shift directory it is, by the run's
// number or as the game's only one, and the file read whole with the hash of what was read, refused where the
// file is another by the time it is read. The test stands in for the system's `stat`, so that a file can
// change exactly between the two looks the read takes. Every game and run is made up.
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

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
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-game-evidence-XXXXXX";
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

// What the stand-in for `stat` does before the second look at one file. The looks the change itself takes are
// not counted.
std::string watched;
int looks = 0;
bool changing = false;
std::function<void()> before_second_look;

// A complete evidence file of a made-up run, published as a scan publishes one.
void MakeEvidence(const fs::path& file, const std::string& run = "00000000-0000-4000-8000-000000000001") {
  fs::create_directories(file.parent_path());
  const fs::path work = file.string() + ".work", part = file.string() + ".part";
  const EvidenceMeta binding = {
      {evidence_key::kRunId, run},
      {evidence_key::kGameId, "game-a"},
      {evidence_key::kDatabaseName, "game-a_telemetry-3.db"},
      {evidence_key::kArchiveName, "game-a-program_4k_output-with-audio-3.mp4"},
  };
  auto writer = EvidenceWriter::Open(work, binding);
  expect(writer.ok(), "a work file opens: " + Said(writer.status()));
  if (!writer.ok())
    return;
  expect((*writer)->WriteTracks({}, {}, {}).ok(), "its tracks are written");
  expect((*writer)->Complete().ok(), "it is completed");
  writer->reset();
  const absl::Status published = PublishEvidence(work, part, file);
  expect(published.ok(), "it is published: " + Said(published));
  fs::remove(work);
}

// How many descriptors this process has open.
size_t OpenDescriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}

void Finding(const fs::path& root) {
  const fs::path game = root / "game-a";
  fs::create_directories(game);
  const fs::path shifts = ShiftDirectory(game);
  const std::string how = ": `hstream-shifts scan` reads a run's numbers into one";

  // A game without private state, and one whose shift directory holds none.
  same(
      Said(FindGameEvidence(game, std::nullopt).status()),
      "NOT_FOUND: " + game.string() + " has no evidence" + how,
      "a game without a shift directory");
  same(
      Said(FindGameEvidence(game, 4).status()),
      "NOT_FOUND: " + game.string() + " has no evidence of run 4" + how,
      "the same, a run named");
  fs::create_directories(shifts);
  // What is no run's evidence by its name is passed over: an import's, a list, a work file, a name that is no
  // list's, the suffix alone, and a run's list name before nine other characters than the suffix.
  for (const char* name :
       {"imported-a.evidence",
        "shifts-3.json",
        "shifts-3.evidence-work",
        "notes.evidence",
        ".evidence",
        "shifts-3.evidence.part",
        "shifts-x.evidence",
        "shifts-4-evidence",
        "evidence"})
    std::ofstream(shifts / name) << "x";
  const size_t open_before = OpenDescriptors();
  same(
      Said(FindGameEvidence(game, std::nullopt).status()),
      "NOT_FOUND: " + game.string() + " has no evidence" + how,
      "a directory that holds other files alone");
  same(
      Said(FindGameEvidence(game, 4).status()),
      "NOT_FOUND: " + game.string() + " has no evidence of run 4" + how,
      "a file that only begins as the evidence of run 4 is none");
  expect(OpenDescriptors() == open_before, "the search leaves no directory open");

  // The game's only evidence, with a number and without one.
  MakeEvidence(shifts / "shifts-3.evidence");
  for (const std::optional<int64_t>& run : {std::optional<int64_t>(), std::optional<int64_t>(3)}) {
    const auto found = FindGameEvidence(game, run);
    expect(found.ok(), "the game's only evidence is found: " + Said(found.status()));
    if (found.ok()) {
      same(found->file.string(), (shifts / "shifts-3.evidence").string(), "its file");
      same(found->name, "shifts-3.evidence", "its name");
      same(found->list_name, "shifts-3", "the list of its run");
    }
  }
  same(
      Said(FindGameEvidence(game, 8).status()),
      "NOT_FOUND: " + game.string() + " has no evidence of run 8" + how,
      "another run's is not there");
  same(
      Said(FindGameEvidence(game, 30).status()),
      "NOT_FOUND: " + game.string() + " has no evidence of run 30" + how,
      "a number is compared whole");

  // Two runs: the number says which; without one the command is told both, by rising number.
  MakeEvidence(shifts / "shifts--frame135-8.evidence");
  same(
      Said(FindGameEvidence(game, std::nullopt).status()),
      "FAILED_PRECONDITION: " + game.string() +
          " has the evidence of more than one run: shifts-3.evidence, shifts--frame135-8.evidence. Say which with "
          "--run N",
      "two runs and no number");
  auto found = FindGameEvidence(game, 8);
  expect(found.ok(), "the run of a label is found by its number: " + Said(found.status()));
  if (found.ok()) {
    same(found->name, "shifts--frame135-8.evidence", "a labelled run's evidence");
    same(found->list_name, "shifts--frame135-8", "a labelled run's list");
    same(found->file.string(), (shifts / "shifts--frame135-8.evidence").string(), "a labelled run's file");
  }
  found = FindGameEvidence(game, 3);
  expect(found.ok() && found->name == "shifts-3.evidence", "the other run by its number");

  // Two labels of one number: nothing but the files themselves tells them apart.
  MakeEvidence(shifts / "shifts-8.evidence");
  same(
      Said(FindGameEvidence(game, 8).status()),
      "FAILED_PRECONDITION: " + game.string() +
          " has the evidence of more than one run of the number 8: shifts--frame135-8.evidence, shifts-8.evidence. "
          "Solve one of them by its file: --evidence FILE --roster FILE --out FILE",
      "two labels of one number");
  same(
      Said(FindGameEvidence(game, std::nullopt).status()),
      "FAILED_PRECONDITION: " + game.string() +
          " has the evidence of more than one run: shifts-3.evidence, shifts--frame135-8.evidence, "
          "shifts-8.evidence. Say which with --run N",
      "three files and no number");

  // A database without a number has a list without one: its evidence is run 0's.
  const fs::path older = root / "game-b";
  MakeEvidence(ShiftDirectory(older) / "shifts.evidence");
  found = FindGameEvidence(older, std::nullopt);
  expect(found.ok() && found->list_name == "shifts" && found->name == "shifts.evidence", "evidence without a number");
  found = FindGameEvidence(older, 0);
  expect(found.ok() && found->list_name == "shifts", "it is the evidence of run 0");
  expect(FindGameEvidence(older, 1).status().code() == absl::StatusCode::kNotFound, "and of no other run");
}

void ReadingWhole(const fs::path& root) {
  const fs::path file = root / "read" / "shifts-3.evidence";
  MakeEvidence(file);
  const std::string bytes = Slurp(file);
  expect(bytes.size() > 100, "the made-up evidence has bytes");

  // The file as it stands: everything it holds, and the hash of its bytes.
  auto read = ReadEvidenceWhole(file);
  expect(read.ok(), "a published file is read whole: " + Said(read.status()));
  if (read.ok()) {
    same(read->sha256, json::Sha256Hex(bytes), "the hash is of the file's bytes");
    same(read->evidence.meta.at(evidence_key::kGameId), "game-a", "what the file holds is read");
    expect(read->evidence.instants.empty() && read->evidence.play.empty(), "a scan without instants has none");
  }
  same(Slurp(file), bytes, "a read leaves the file as it was");

  // What is not there, and what is no evidence.
  const fs::path absent = root / "read" / "absent.evidence";
  same(
      Said(ReadEvidenceWhole(absent).status()),
      "NOT_FOUND: " + absent.string() + " is not there: No such file or directory",
      "a file that is not there");
  const fs::path below = file / "below";
  same(
      Said(ReadEvidenceWhole(below).status()),
      "NOT_FOUND: " + below.string() + " is not there: Not a directory",
      "a path below a file");
  const fs::path words = root / "read" / "words.evidence";
  std::ofstream(words) << std::string(4096, 'x');
  expect(
      ReadEvidenceWhole(words).status().code() == absl::StatusCode::kFailedPrecondition &&
          ReadEvidenceWhole(words).status().message().find("is not a shift evidence file") != std::string_view::npos,
      "a file that is no evidence is refused as its reader refuses it: " + Said(ReadEvidenceWhole(words).status()));
  same(
      Said(ReadEvidenceWhole(root / "read").status()),
      "UNKNOWN: " + (root / "read").string() + " cannot be read: Is a directory",
      "a directory is refused where its bytes are hashed");

  // A file that is another by the second look, as a scan that publishes it anew leaves it: the list would
  // name one file's hash and hold another's shifts. Each of the five things the two looks compare, alone.
  const std::string changed =
      "ABORTED: " + file.string() + " changed while it was read: a scan published it anew. Solve again";
  struct stat first {};
  expect(::lstat(file.c_str(), &first) == 0, "the file is looked at");
  const auto times_as_before = [&](const fs::path& path, int64_t seconds = 0, long nanoseconds = 0) {
    struct timespec times[2] = {first.st_atim, first.st_mtim};
    times[1].tv_sec += seconds;
    times[1].tv_nsec += nanoseconds;
    expect(::utimensat(AT_FDCWD, path.c_str(), times, 0) == 0, "the file's times are set");
  };
  const std::vector<std::pair<std::string, std::function<void()>>> changes = {
      {"a file that is gone by the second look", [&] { fs::remove(file); }},
      {"another file of the same size and time",
       [&] {
         const fs::path copy = file.string() + ".copy";
         fs::copy_file(file, copy);
         times_as_before(copy);
         fs::rename(copy, file);
       }},
      {"the same file with more bytes and its old time",
       [&] {
         fs::resize_file(file, bytes.size() + 4096);
         times_as_before(file);
       }},
      {"the same file with fewer bytes and its old time",
       [&] {
         fs::resize_file(file, bytes.size() - 1);
         times_as_before(file);
       }},
      {"the same file a second later", [&] { times_as_before(file, 1); }},
      {"the same file a second earlier", [&] { times_as_before(file, -1); }},
      {"the same file a nanosecond later",
       [&] { times_as_before(file, 0, first.st_mtim.tv_nsec < 999999999 ? 1 : -1); }},
  };
  for (const auto& [what, change] : changes) {
    watched = file.string();
    looks = 0;
    before_second_look = change;
    const auto moved = ReadEvidenceWhole(file);
    before_second_look = nullptr;
    expect(looks == 2, what + ": the read looks at its file twice (" + std::to_string(looks) + ")");
    same(Said(moved.status()), changed, what);
    // As it was, for the next case.
    fs::remove(file);
    std::ofstream(file, std::ios::binary) << bytes;
    times_as_before(file);
    expect(::lstat(file.c_str(), &first) == 0, "the file is looked at again");
  }
  // A second look that finds the file as the first did: the read stands.
  watched = file.string();
  looks = 0;
  before_second_look = [&] { times_as_before(file); };
  read = ReadEvidenceWhole(file);
  before_second_look = nullptr;
  expect(read.ok() && looks == 2, "a file that did not change is read: " + Said(read.status()));
  watched.clear();
}
} // namespace

// The system's `stat`, with a call of the test's before the second look at the watched file.
extern "C" int stat(const char* path, struct stat* buffer) noexcept {
  if (!changing && !watched.empty() && watched == path && ++looks == 2 && before_second_look) {
    changing = true;
    before_second_look();
    changing = false;
  }
  return static_cast<int>(::syscall(SYS_newfstatat, AT_FDCWD, path, buffer, 0));
}

int main() {
  const fs::path root = Scratch();
  Finding(root);
  ReadingWhole(root);
  fs::remove_all(root);
  return ok ? 0 : 1;
}
