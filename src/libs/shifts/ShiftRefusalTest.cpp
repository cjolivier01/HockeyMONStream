// Why a shift command refused, as a word a program acts on: the list of the words and their spellings, the
// mark a status carries one by, what kind of answer a status is and the exit status that says so, the line a
// command says a word in, the lines of a stage that is told from outside how far it is, and the library's
// refusals that carry a word, each asked where its status is made.
// The list is held to the table of docs/shift-programs.md, both ways: the test is given that file. Every game
// and player is made up.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "absl/strings/cord.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "hstream/src/libs/shifts/ShiftWorkDirectory.h"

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
// The word an answer carries, as it is spelled; `none` for an answer without one.
std::string WordOf(const absl::Status& status) {
  const auto word = RefusalOf(status);
  return word ? RefusalWord(*word) : "none";
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-refusal-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

// Every code a status can have.
const absl::StatusCode kCodes[] = {
    absl::StatusCode::kCancelled,
    absl::StatusCode::kUnknown,
    absl::StatusCode::kInvalidArgument,
    absl::StatusCode::kDeadlineExceeded,
    absl::StatusCode::kNotFound,
    absl::StatusCode::kAlreadyExists,
    absl::StatusCode::kPermissionDenied,
    absl::StatusCode::kResourceExhausted,
    absl::StatusCode::kFailedPrecondition,
    absl::StatusCode::kAborted,
    absl::StatusCode::kOutOfRange,
    absl::StatusCode::kUnimplemented,
    absl::StatusCode::kInternal,
    absl::StatusCode::kUnavailable,
    absl::StatusCode::kDataLoss,
    absl::StatusCode::kUnauthenticated,
};

// ---- The words.

void Words() {
  // The list holds every word once, in the enum's own order, so that none is left out of it.
  const size_t count = std::size(kRefusals);
  expect(count == static_cast<size_t>(Refusal::kListChangedSinceVideo) + 1, "the list holds every word");
  std::set<std::string> spellings;
  for (size_t i = 0; i < count; ++i) {
    const Refusal word = kRefusals[i];
    const std::string spelling = RefusalWord(word);
    expect(static_cast<size_t>(word) == i, "the list is in the enum's order at " + spelling);
    // Small letters with hyphens between them.
    bool spelled = !spelling.empty() && spelling.front() != '-' && spelling.back() != '-';
    for (const char character : spelling)
      spelled = spelled && ((character >= 'a' && character <= 'z') || character == '-');
    expect(spelled && spelling.find("--") == std::string::npos, "a word is small letters and hyphens: " + spelling);
    expect(spellings.insert(spelling).second, "a word is spelled once: " + spelling);
    expect(RefusalFromWord(spelling) == word, "a spelling is its word's: " + spelling);
  }
  for (const char* none : {"", "no", "no-roster ", " no-roster", "No-Roster", "no_roster", "no-rosters", "refused"})
    expect(!RefusalFromWord(none), std::string("no word is spelled `") + none + "`");
  // The spellings other programs name: each is what it was asked to be.
  same(RefusalWord(Refusal::kTooFewLooks), "too-few-looks", "the word of an archive with too few looks");
  same(RefusalWord(Refusal::kCorrectionsOtherClock), "corrections-other-clock", "the word of another clock");
  same(RefusalWord(Refusal::kListChangedSinceVideo), "list-changed-since-video", "the word of a changed list");
}

// ---- The mark.

void Marks() {
  const absl::Status plain = absl::FailedPreconditionError("nothing says where the run begins");
  expect(!RefusalOf(plain) && !RefusalOf(absl::OkStatus()), "an answer nobody marked has no word");
  const absl::Status marked = Refused(Refusal::kGameStartWanted, plain);
  expect(RefusalOf(marked) == Refusal::kGameStartWanted, "a marked answer has its word: " + WordOf(marked));
  same(Said(marked), Said(plain), "the mark changes neither the code nor the sentence");
  expect(!RefusalOf(plain), "marking makes a new answer: the one it was given stays as it was");
  // An answer that is OK refuses nothing.
  const absl::Status fine = Refused(Refusal::kNoRoster, absl::OkStatus());
  expect(fine.ok() && !RefusalOf(fine), "an answer that is OK takes no word");
  // One word an answer: a second replaces the first.
  same(WordOf(Refused(Refusal::kLockHeld, marked)), "lock-held", "a second word replaces the first");
  // Every word travels.
  for (const Refusal word : kRefusals)
    expect(RefusalOf(Refused(word, plain)) == word, std::string("the word travels: ") + RefusalWord(word));

  // Another sentence for the same answer: the code and every mark stay.
  absl::Status carrying = marked;
  carrying.SetPayload("made-up/another-mark", absl::Cord("kept"));
  const absl::Status reworded = Reworded(carrying, "slow.mp4: nothing says where the run begins");
  same(Said(reworded), "FAILED_PRECONDITION: slow.mp4: nothing says where the run begins", "a reworded answer");
  same(WordOf(reworded), "game-start-wanted", "a reworded answer keeps its word");
  const auto other = reworded.GetPayload("made-up/another-mark");
  expect(other && *other == "kept", "a reworded answer keeps every other mark");
  expect(!RefusalOf(Reworded(plain, "in other words")), "an answer without a word has none when it is reworded");
  same(Said(Reworded(absl::NotFoundError("a"), "b")), "NOT_FOUND: b", "the code is the answer's own");
}

// ---- What kind of answer a status is.

void Classes() {
  // The tool's table of exit statuses, which its usage prints.
  const std::vector<std::tuple<AnswerClass, const char*, int>> table = {
      {AnswerClass::kDone, "done", 0},
      {AnswerClass::kFailed, "failed", 1},
      {AnswerClass::kUsage, "usage", 64},
      {AnswerClass::kRefused, "refused", 65},
      {AnswerClass::kMissing, "missing", 69},
      {AnswerClass::kTryLater, "try-later", 75},
      {AnswerClass::kConfiguration, "configuration", 78},
      {AnswerClass::kStopped, "stopped", 130},
  };
  for (const auto& [answer, word, exit_status] : table) {
    same(AnswerClassWord(answer), word, "a class's word");
    expect(ExitStatusOfClass(answer) == exit_status, std::string("the exit status of ") + word);
    expect(AnswerClassOfExitStatus(exit_status) == answer, std::string("the class of the exit status of ") + word);
  }
  for (const int none : {-1, 2, 63, 66, 70, 77, 126, 129, 131, 137, 255})
    expect(!AnswerClassOfExitStatus(none), "no class has the exit status " + std::to_string(none));

  // By the code, as the tool's exit status always was.
  expect(AnswerClassOf(absl::OkStatus()) == AnswerClass::kDone, "an answer that is OK is done");
  for (const absl::StatusCode code : kCodes) {
    AnswerClass wanted = AnswerClass::kFailed;
    if (code == absl::StatusCode::kCancelled)
      wanted = AnswerClass::kStopped;
    else if (code == absl::StatusCode::kNotFound)
      wanted = AnswerClass::kMissing;
    else if (
        code == absl::StatusCode::kInvalidArgument || code == absl::StatusCode::kFailedPrecondition ||
        code == absl::StatusCode::kAlreadyExists)
      wanted = AnswerClass::kRefused;
    else if (code == absl::StatusCode::kAborted)
      wanted = AnswerClass::kTryLater;
    const absl::Status status(code, "a made-up answer");
    same(
        AnswerClassWord(AnswerClassOf(status)),
        AnswerClassWord(wanted),
        "the class of " + std::string(absl::StatusCodeToString(code)));
    // A word says why, not what kind: the class is the code's, but for the two words below.
    same(
        AnswerClassWord(AnswerClassOf(Refused(Refusal::kGameOwned, status))),
        AnswerClassWord(wanted),
        "the class of a worded " + std::string(absl::StatusCodeToString(code)));
    // A fault of the configuration is one whatever code its resolver gave it.
    const absl::Status fault = ConfigurationFault(status);
    expect(IsConfigurationFault(fault) && !IsConfigurationFault(status), "a fault is marked, and only the fault");
    same(Said(fault), Said(status), "the mark of a fault changes neither the code nor the sentence");
    same(
        AnswerClassWord(AnswerClassOf(fault)),
        "configuration",
        "the class of a baseline's fault with " + std::string(absl::StatusCodeToString(code)));
    // What this computer lacks for a scan is missing, whatever code the library answered with.
    for (const Refusal lack : {Refusal::kNoDecoder, Refusal::kNoModel})
      same(
          AnswerClassWord(AnswerClassOf(Refused(lack, status))),
          "missing",
          std::string("the class of ") + RefusalWord(lack) + " with " + std::string(absl::StatusCodeToString(code)));
  }
  expect(!IsConfigurationFault(ConfigurationFault(absl::OkStatus())), "an answer that is OK is no fault");
  // A fault keeps a word it carried, and a word keeps the fault.
  const absl::Status both = Refused(Refusal::kNoRoster, ConfigurationFault(absl::InvalidArgumentError("a key")));
  expect(IsConfigurationFault(both) && RefusalOf(both) == Refusal::kNoRoster, "two marks stand beside each other");
}

// ---- The line.

void Lines() {
  for (const Refusal word : kRefusals) {
    const std::string spelling = RefusalWord(word);
    const std::string line = FormatRefusalLine({spelling, std::nullopt});
    same(line, "HSTREAM_SHIFTS refused=" + spelling, "a refusal's line");
    const auto read = ParseRefusalLine(line);
    expect(read && read->word == spelling && !read->player, "a refusal's line is read back: " + line);
    expect(read && RefusalFromWord(read->word) == word, "and its word is the refusal's: " + line);
    expect(!ParseProgressLine(line), "a refusal's line is no progress line: " + line);
  }
  const std::string of_player = FormatRefusalLine({"nothing-to-cut", PlayerKey{"home", "07"}});
  same(of_player, "HSTREAM_SHIFTS refused=nothing-to-cut player=home:07", "a player's line");
  auto read = ParseRefusalLine(of_player + "\n");
  expect(
      read && read->word == "nothing-to-cut" && read->player && read->player->side == "home" &&
          read->player->number == "07",
      "a player's line is read back, with its line end");
  // A word this build does not know is read all the same: its reader shows the sentence.
  read = ParseRefusalLine("HSTREAM_SHIFTS refused=a-word-of-2028");
  expect(read && read->word == "a-word-of-2028" && !RefusalFromWord(read->word), "a later build's word is read");
  read = ParseRefusalLine("HSTREAM_SHIFTS refused=" + std::string(64, 'a'));
  expect(read && read->word.size() == 64, "a word of 64 characters is read");
  for (const std::string& none :
       {std::string(""),
        std::string("HSTREAM_SHIFTS refused="),
        std::string("HSTREAM_SHIFTS refused=No-roster"),
        std::string("HSTREAM_SHIFTS refused=-no-roster"),
        std::string("HSTREAM_SHIFTS refused=9-lives"),
        std::string("HSTREAM_SHIFTS refused=no_roster"),
        std::string("HSTREAM_SHIFTS refused=no-roster "),
        std::string("HSTREAM_SHIFTS refused=no-roster  player=home:7"),
        std::string("HSTREAM_SHIFTS refused=no-roster player=home"),
        std::string("HSTREAM_SHIFTS refused=no-roster player=home:7 player=home:8"),
        std::string("HSTREAM_SHIFTS refused=no-roster done=1"),
        std::string("HSTREAM_SHIFTS refused=no-roster\n\n"),
        std::string(" HSTREAM_SHIFTS refused=no-roster"),
        std::string("HSTREAM_SHIFTS  refused=no-roster"),
        std::string("hstream-shifts scan: HSTREAM_SHIFTS refused=no-roster"),
        std::string("HSTREAM_SHIFTS refuses=no-roster"),
        std::string("hstream_shifts refused=no-roster"),
        std::string("HSTREAM_SHIFTS_refused=no-roster"),
        std::string("HSTREAM_SHIFTS stage=scan done=1 total=2"),
        "HSTREAM_SHIFTS refused=" + std::string(65, 'a')})
    expect(!ParseRefusalLine(none), "no refusal's line: `" + none + "`");

  // One reader for a stream that holds both kinds of line: each line is of one grammar or of neither.
  ToolLine either = ParseToolLine("HSTREAM_SHIFTS refused=no-room\n");
  expect(either.refusal && either.refusal->word == "no-room" && !either.progress, "a refusal's line, of the two");
  either = ParseToolLine("HSTREAM_SHIFTS stage=model done=4096 total=95708748\n");
  expect(
      either.progress && either.progress->stage == "model" && either.progress->done == 4096 &&
          either.progress->total == 95708748 && !either.refusal,
      "a progress line, of the two");
  for (const std::string& none :
       {std::string(""),
        std::string("hstream-shifts video: the list imported-first holds no player home:99"),
        std::string("HSTREAM_SHIFTS refused=no-room done=1 total=2"),
        std::string("HSTREAM_SHIFTS stage=scan refused=no-room"),
        std::string("HSTREAM_SHIFTS")}) {
    either = ParseToolLine(none);
    expect(!either.progress && !either.refusal, "a line of neither grammar: `" + none + "`");
  }
}

// ---- A stage that is told from outside how far it is, as the fetch of a model is.

void Stage() {
  std::vector<std::string> said;
  std::chrono::steady_clock::time_point now{};
  const auto step = [&](int ms) { now += std::chrono::milliseconds(ms); };
  {
    StageTeller teller("model", [&](const std::string& line) { said.push_back(line); }, [&] { return now; });
    expect(said.empty(), "a stage nobody tells anything of says no line");
    // The first word of it is said at once, whatever it is.
    teller.Told(0, 0, false);
    expect(said.size() == 1 && said.back() == "HSTREAM_SHIFTS stage=model done=0 total=0", "the first word is said");
    // Then at most one line a second: a second after the line before, not after the word before.
    teller.Told(10, 100, false);
    step(999);
    teller.Told(20, 100, false);
    expect(said.size() == 1, "within a second of a line nothing more is said");
    step(1);
    teller.Told(30, 100, false);
    expect(said.size() == 2 && said.back() == "HSTREAM_SHIFTS stage=model done=30 total=100", "a second later");
    teller.Told(40, 100, false);
    step(999);
    teller.Told(45, 100, false);
    expect(said.size() == 2, "and the second counts from that line");
    step(5000);
    teller.Told(50, 100, false);
    expect(said.size() == 3 && said.back() == "HSTREAM_SHIFTS stage=model done=50 total=100", "after a long wait");
    // The last word is said at once, however soon after a line, and nothing after it.
    step(1);
    teller.Told(100, 100, true);
    expect(said.size() == 4 && said.back() == "HSTREAM_SHIFTS stage=model done=100 total=100", "the last word");
    step(10000);
    teller.Told(100, 100, true);
    teller.Told(5, 100, false);
    expect(said.size() == 4, "a stage that is through says nothing more");
  }
  for (const std::string& line : said) {
    const auto read = ParseProgressLine(line + "\n");
    expect(read && read->stage == "model" && !read->player && !read->seconds, "a stage's line is a progress line");
  }
  // A stage whose first word is its last says one line.
  said.clear();
  StageTeller brief("model", [&](const std::string& line) { said.push_back(line); }, [&] { return now; });
  brief.Told(7, 7, true);
  brief.Told(7, 7, true);
  expect(said == std::vector<std::string>{"HSTREAM_SHIFTS stage=model done=7 total=7"}, "a stage of one word");
  // A word that is not the last is not taken for it, whatever it counts: a server's reply that sends a
  // client elsewhere is whole before the file's first byte.
  said.clear();
  StageTeller redirected("model", [&](const std::string& line) { said.push_back(line); }, [&] { return now; });
  redirected.Told(170, 170, false);
  step(1000);
  redirected.Told(1000, 95708748, false);
  redirected.Told(95708748, 95708748, true);
  expect(
      said ==
          std::vector<std::string>{
              "HSTREAM_SHIFTS stage=model done=170 total=170",
              "HSTREAM_SHIFTS stage=model done=1000 total=95708748",
              "HSTREAM_SHIFTS stage=model done=95708748 total=95708748"},
      "counts that meet before the last word end nothing");
  // Without a clock of the test's the steady clock is asked: the first word and the last are said.
  said.clear();
  StageTeller timed("scan", [&](const std::string& line) { said.push_back(line); });
  timed.Told(1, 2, false);
  timed.Told(1, 2, false);
  timed.Told(2, 2, true);
  expect(
      said ==
          std::vector<std::string>{
              "HSTREAM_SHIFTS stage=scan done=1 total=2", "HSTREAM_SHIFTS stage=scan done=2 total=2"},
      "a stage on the steady clock");
}

// ---- The document's table.

// A column of a table of the document: the table is the first after the line `heading`, its first two lines
// are its head, and each row's cell is taken without its blanks and its code marks.
std::vector<std::string> ColumnOf(const std::string& document, const std::string& heading, size_t column) {
  std::vector<std::string> cells;
  std::istringstream lines(document);
  std::string line;
  bool after_heading = false;
  size_t rows = 0;
  while (std::getline(lines, line)) {
    if (line == heading) {
      after_heading = true;
      continue;
    }
    if (!after_heading)
      continue;
    if (line.rfind("| ", 0) != 0) {
      // The text between the heading and its table is passed over; the first line after the rows ends it.
      if (rows > 0)
        break;
      continue;
    }
    if (++rows <= 2)
      continue;
    // The cells lie between ` | `.
    std::vector<std::string> row;
    size_t at = 2;
    while (at <= line.size()) {
      const size_t next = line.find(" | ", at);
      const size_t stop = next == std::string::npos ? line.rfind(" |") : next;
      row.push_back(line.substr(at, stop == std::string::npos || stop < at ? std::string::npos : stop - at));
      if (next == std::string::npos)
        break;
      at = next + 3;
    }
    std::string cell = column < row.size() ? row[column] : std::string();
    if (cell.size() >= 2 && cell.front() == '`' && cell.back() == '`')
      cell = cell.substr(1, cell.size() - 2);
    cells.push_back(cell);
  }
  return cells;
}

void Document(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  const std::string document = text.str();
  expect(!document.empty(), "the document is given to the test: " + file.string());
  // The table of the words: the header's list, both ways and in its order.
  const std::vector<std::string> listed = ColumnOf(document, "## Why a command refused: the words", 0);
  std::string in_header, in_document;
  for (const Refusal word : kRefusals)
    in_header += std::string(RefusalWord(word)) + " ";
  for (const std::string& word : listed) {
    in_document += word + " ";
    expect(RefusalFromWord(word).has_value(), "the document's table has a word the header lacks: " + word);
  }
  for (const Refusal word : kRefusals) {
    bool found = false;
    for (const std::string& of_document : listed)
      found = found || of_document == RefusalWord(word);
    expect(found, std::string("the header has a word the document's table lacks: ") + RefusalWord(word));
  }
  same(in_document, in_header, "the document's table of words is the header's list, in its order");
  // The table of the classes: each word with its exit status.
  const std::vector<std::string> classes = ColumnOf(document, "## What kind of answer: the exit status", 0);
  const std::vector<std::string> statuses = ColumnOf(document, "## What kind of answer: the exit status", 1);
  expect(classes.size() == 8 && statuses.size() == 8, "the document's table of classes has eight rows");
  for (size_t i = 0; i < classes.size() && i < statuses.size(); ++i) {
    bool known = false;
    for (const AnswerClass answer :
         {AnswerClass::kDone,
          AnswerClass::kFailed,
          AnswerClass::kUsage,
          AnswerClass::kRefused,
          AnswerClass::kMissing,
          AnswerClass::kTryLater,
          AnswerClass::kConfiguration,
          AnswerClass::kStopped})
      if (classes[i] == AnswerClassWord(answer)) {
        known = true;
        same(statuses[i], std::to_string(ExitStatusOfClass(answer)), "the document's exit status of " + classes[i]);
      }
    expect(known, "the document's table names a class the header lacks: " + classes[i]);
  }
}

// ---- The refusals that carry a word, where each status is made.

Player ListedPlayer17() {
  Player player;
  player.side = "home";
  player.number = "17";
  Shift shift;
  shift.start_ms = 60'000;
  shift.end_ms = 100'000;
  player.shifts.push_back(shift);
  return player;
}

void Sites(const fs::path& root) {
  // A run whose start nothing records, and a solve of evidence that states none: a game start is wanted.
  RunOriginRequest origin;
  origin.database = root / "game-a" / "game-a_telemetry-3.db";
  const auto begun = FindRunOrigin(origin);
  same(WordOf(begun.status()), "game-start-wanted", "a run that records no start: " + Said(begun.status()));
  expect(absl::IsFailedPrecondition(begun.status()), "and its code is as it was");
  origin.person_ns = 90'000'000'000;
  expect(FindRunOrigin(origin).ok(), "a person's word for the start is taken");
  const auto clock = SolveClockOf(Evidence{}, std::nullopt);
  same(WordOf(clock.status()), "game-start-wanted", "evidence that states no start: " + Said(clock.status()));
  Evidence stated;
  stated.meta[evidence_key::kOriginNs] = "1000000000";
  const auto differing = SolveClockOf(stated, 2'000'000'000);
  expect(
      absl::IsFailedPrecondition(differing.status()) && !RefusalOf(differing.status()),
      "a start that differs from the stated one is another refusal, without the word: " + Said(differing.status()));

  // No place for a scan's work: none of the candidates, a named place that is none, one that cannot hold it.
  WorkDirectoryRequest work;
  work.candidates = {root / "not-there"};
  same(WordOf(ChooseWorkDirectory(work).status()), "no-work-directory", "no candidate qualifies");
  same(WordOf(CheckNamedWorkDirectory("relative/place")), "no-work-directory", "a named place that is no full path");
  work.named = root / "not-there";
  same(WordOf(ChooseWorkDirectory(work).status()), "no-work-directory", "a named place that is not there");
  const fs::path closed = root / "closed";
  fs::create_directories(closed);
  ::chmod(closed.c_str(), 0555);
  work.named = closed;
  const auto unwritable = ChooseWorkDirectory(work);
  // Whoever may write anywhere makes the per-user directory all the same.
  if (::geteuid() != 0)
    same(WordOf(unwritable.status()), "no-work-directory", "a named place that cannot hold the work");
  ::chmod(closed.c_str(), 0755);

  // The game's lock held by another, asked without a wait; and a game an operation owns is the storage test's.
  const fs::path game = root / "game-a";
  fs::create_directories(game);
  {
    const auto held = ShiftLock::Take(game, {});
    expect(held.ok(), "the lock is taken: " + Said(held.status()));
    Waiting no_wait;
    no_wait.wait = false;
    const auto second = ShiftLock::Take(game, no_wait);
    same(WordOf(second.status()), "lock-held", "a held lock, asked without a wait: " + Said(second.status()));
    expect(absl::IsAborted(second.status()), "and its code is as it was");
  }

  // A game without evidence, by its run and by its list's name.
  same(WordOf(FindGameEvidence(game, std::nullopt).status()), "no-evidence", "a game without evidence");
  same(WordOf(FindGameEvidence(game, 3).status()), "no-evidence", "a game without evidence of a run");
  same(WordOf(FindGameEvidence(game, "shifts-3", std::nullopt).status()), "no-evidence", "none of a list's name");
  same(WordOf(FindGameEvidence(game, "", 3).status()), "no-evidence", "no name: the run's number is asked");
  const auto misnamed = FindGameEvidence(game, "no list's name", std::nullopt);
  expect(
      absl::IsInvalidArgument(misnamed.status()) && !RefusalOf(misnamed.status()),
      "a name that is no list's is refused as `list` refuses it, without the word: " + Said(misnamed.status()));

  // A roster the solver cannot take, and one that lists nobody.
  Roster roster;
  roster.home = {{"7"}, {"07"}};
  const auto clash = SolverSidesOf(roster);
  same(WordOf(clash.status()), "roster-numbers-clash", "two dressed numbers of one value: " + Said(clash.status()));
  roster.home[1].dressed = false;
  expect(SolverSidesOf(roster).ok(), "one of the two marked as not dressed is taken");
  Evidence evidence;
  evidence.meta = {
      {evidence_key::kGameId, "game-a"},
      {evidence_key::kRunId, "00000000-0000-4000-8000-000000000001"},
      {evidence_key::kDatabaseName, "game-a_telemetry-3.db"},
      {evidence_key::kRunSamples, "10"},
  };
  const auto nobody = SolveToList(evidence, Roster{}, SolverSettings{}, SolverModel{}, SolveRequest{});
  same(WordOf(nobody.status()), "no-roster", "a roster that lists nobody: " + Said(nobody.status()));
  expect(absl::IsNotFound(nobody.status()), "and its code is as it was");

  // The own team of a game without a roster, of a roster without an own side, and of an own side nobody plays
  // for.
  LoadedRoster loaded;
  same(WordOf(OwnTeam(loaded).status()), "no-roster", "the own team without a roster");
  loaded.sha256 = std::string(64, 'a');
  same(WordOf(OwnTeam(loaded).status()), "no-roster", "the own team of a roster without an own side");
  loaded.roster.own = "home";
  loaded.roster.home = {{"31", true}};
  same(WordOf(OwnTeam(loaded).status()), "no-roster", "the own team of a side that lists a goalie alone");
  loaded.roster.home.push_back({"17"});
  expect(OwnTeam(loaded).ok(), "a dressed skater makes a team");

  // A player the list does not hold: for a video, for a correction, for whose shifts to take over.
  ShiftList list;
  list.bounds = "stay";
  list.players.push_back(ListedPlayer17());
  CorrectionSettings correct;
  VideoSettings video;
  const EffectiveList effective = EffectiveShifts(list, Corrections{}, correct);
  VideoSource source;
  source.list_name = "shifts-3";
  source.effective = effective;
  const auto unplanned = PlanPlayerVideo(source, {"home", "99"}, video, Inclusion::kCertain);
  same(WordOf(unplanned.status()), "player-not-listed", "a video of nobody the list holds");
  expect(absl::IsNotFound(unplanned.status()), "and its code is as it was");
  std::vector<PublishedVideo> videos;
  CorrectionContext context;
  context.list = &list;
  context.list_name = "shifts-3";
  context.effective = &effective;
  context.videos = &videos;
  context.video = &video;
  CorrectionRequest request;
  request.verb = CorrectionVerb::kConfirm;
  request.player = {"home", "99"};
  request.handle = {false, 1};
  same(WordOf(PlanCorrection(request, context).status()), "player-not-listed", "a correction of nobody listed");
  request.verb = CorrectionVerb::kSameAs;
  request.player = {"home", "17"};
  request.other = {"away", "4"};
  same(WordOf(PlanCorrection(request, context).status()), "player-not-listed", "the shifts of nobody listed");

  // A number taken through the list that the player's newest video holds as another span.
  PublishedVideo cut;
  cut.file_name = "game-a-shifts-home-17-program_4k-3-v1.mp4";
  cut.sidecar.side = "home";
  cut.sidecar.number = "17";
  VideoClip row;
  row.shift = 1;
  row.stay_start_ms = 50'000;
  row.stay_end_ms = 90'000;
  cut.sidecar.clips.push_back(row);
  videos.push_back(cut);
  request.verb = CorrectionVerb::kConfirm;
  request.handle = {false, 1};
  const auto moved = PlanCorrection(request, context);
  same(WordOf(moved.status()), "list-changed-since-video", "a shift the newest video holds otherwise");
  expect(absl::IsFailedPrecondition(moved.status()), "and its code is as it was");
  videos[0].sidecar.clips[0].stay_start_ms = 60'000;
  videos[0].sidecar.clips[0].stay_end_ms = 100'000;
  expect(PlanCorrection(request, context).ok(), "a video that holds the very span lets the number through");

  // Corrections made on another clock than the list's.
  Clock theirs, its;
  theirs.first_chapters = {"left-1.mp4", "right-1.mp4"};
  its.first_chapters = {"left-2.mp4", "right-2.mp4"};
  bool compared = false;
  const absl::Status another = CheckSameClock(theirs, its, &compared);
  same(WordOf(another), "corrections-other-clock", "another clock: " + Said(another));
  expect(absl::IsFailedPrecondition(another) && compared, "and its code is as it was");
  expect(CheckSameClock(theirs, theirs, &compared).ok(), "one clock is one clock");

  // A document that changed since it was read, under the rule of a competing save.
  LoadedCorrections read_corrections;
  same(
      WordOf(CheckNoCompetingSave(read_corrections, std::string("{}"))),
      "changed-since-read",
      "corrections another editor saved");
  expect(CheckNoCompetingSave(read_corrections, std::nullopt).ok(), "no file then and none now is no change");
  LoadedRoster read_roster;
  same(
      WordOf(CheckNoCompetingRosterSave(read_roster, std::string("{}"))),
      "changed-since-read",
      "a roster another saved");
  expect(CheckNoCompetingRosterSave(read_roster, std::nullopt).ok(), "no roster then and none now is no change");

  // A baseline that lacks the keys: a fault of the configuration, whatever code the resolver gave it.
  hm::baseline_config::BaselineConfig baseline;
  baseline.path = root / "baseline.yaml";
  const auto settings = ReadShiftSettings(baseline, false);
  expect(
      !settings.ok() && IsConfigurationFault(settings.status()) &&
          AnswerClassOf(settings.status()) == AnswerClass::kConfiguration,
      "a baseline without the shift keys is a fault of the configuration: " + Said(settings.status()));
  expect(
      settings.status().message().find("(the baseline is " + baseline.path.string() + ")") != std::string::npos,
      "and it names the baseline's file: " + Said(settings.status()));
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_refusal_test DOCUMENT\n";
    return 2;
  }
  const fs::path root = Scratch();
  Words();
  Marks();
  Classes();
  Lines();
  Stage();
  Document(argv[1]);
  Sites(root);
  fs::remove_all(root);
  if (ok)
    std::cout << "shift_refusal_test passed\n";
  return ok ? 0 : 1;
}
