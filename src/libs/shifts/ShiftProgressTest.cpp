// The progress lines of the shift commands: what the grammar's writer writes, that its reader reads a grid of
// such lines back as what was written and takes none of a table of other texts for one, and what a long copy's
// writer says from its two threads and when. Every player and number is made up.
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"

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

ProgressLine Line(
    const std::string& stage,
    uint64_t done,
    uint64_t total,
    const std::optional<PlayerKey>& player = {},
    const std::optional<int64_t>& seconds = {}) {
  ProgressLine line;
  line.stage = stage;
  line.player = player;
  line.done = done;
  line.total = total;
  line.seconds = seconds;
  return line;
}

bool Same(const ProgressLine& left, const ProgressLine& right) {
  return left.stage == right.stage && left.player.has_value() == right.player.has_value() &&
      (!left.player || (left.player->side == right.player->side && left.player->number == right.player->number)) &&
      left.done == right.done && left.total == right.total && left.seconds == right.seconds;
}

const uint64_t kMost = std::numeric_limits<uint64_t>::max();
const int64_t kMostSeconds = std::numeric_limits<int64_t>::max();

// ---- The grammar.

void WhatIsWritten() {
  same(FormatProgressLine(Line("cut", 0, 10)), "HSTREAM_SHIFTS stage=cut done=0 total=10", "a cut's line");
  same(
      FormatProgressLine(Line("video", 5, 10, PlayerKey{"home", "17"})),
      "HSTREAM_SHIFTS stage=video player=home:17 done=5 total=10",
      "a player's video");
  same(
      FormatProgressLine(Line("publish", 10, 10, PlayerKey{"away", "u3"}, 2)),
      "HSTREAM_SHIFTS stage=publish player=away:u3 done=10 total=10 seconds=2",
      "a step that counts its seconds");
  same(
      FormatProgressLine(Line("discard", 3, 10, {}, 0)),
      "HSTREAM_SHIFTS stage=discard done=3 total=10 seconds=0",
      "seconds that are nought are said");
  same(FormatProgressLine(Line("scan", 7718, 7718)), "HSTREAM_SHIFTS stage=scan done=7718 total=7718", "a scan's line");
  same(FormatProgressLine(Line("solve", 0, 4)), "HSTREAM_SHIFTS stage=solve done=0 total=4", "a solve's line");
  same(
      FormatProgressLine(Line("telemetry", kMost, kMost, {}, kMostSeconds)),
      "HSTREAM_SHIFTS stage=telemetry done=18446744073709551615 total=18446744073709551615 "
      "seconds=9223372036854775807",
      "the largest numbers");
  ProgressLine fresh;
  fresh.stage = "cut";
  same(FormatProgressLine(fresh), "HSTREAM_SHIFTS stage=cut done=0 total=0", "a line nobody counted into");
}

// A grid of the writer's lines is read back as what was written, with its line end and without, and what is
// read is written again as the same text.
void ReadBack() {
  const std::vector<std::string> stages = {
      "telemetry",
      "scan",
      "solve",
      "video",
      "cut",
      "publish",
      "discard",
      "a",
      "z9",
      "x0",
      "two_words",
      "two-words",
      std::string(32, 'q')};
  const std::vector<std::optional<PlayerKey>> players = {
      std::nullopt,
      PlayerKey{"home", "17"},
      PlayerKey{"away", "7"},
      PlayerKey{"away", "07"},
      PlayerKey{"home", "00"},
      PlayerKey{"home", "u1"},
      PlayerKey{"away", "u9"}};
  const std::vector<uint64_t> numbers = {
      0, 1, 9, 10, 99, 100, 4096, 1'000'000'007, uint64_t{1} << 53, kMost - 1, kMost};
  const std::vector<std::optional<int64_t>> lengths = {
      std::nullopt, 0, 1, 59, 60, 86400, kMostSeconds - 1, kMostSeconds};
  size_t lines = 0;
  for (const std::string& stage : stages)
    for (const auto& player : players)
      for (const uint64_t done : numbers)
        for (const uint64_t total : {numbers[0], numbers[3], done, kMost})
          for (const auto& seconds : lengths) {
            const ProgressLine written = Line(stage, done, total, player, seconds);
            const std::string text = FormatProgressLine(written);
            const auto read = ParseProgressLine(text);
            const auto with_end = ParseProgressLine(text + "\n");
            if (!read || !Same(*read, written) || !with_end || !Same(*with_end, written) ||
                FormatProgressLine(*read) != text) {
              expect(false, "a line the writer writes is not read back as it was written: " + text);
              return;
            }
            ++lines;
          }
  expect(lines == stages.size() * players.size() * numbers.size() * 4 * lengths.size(), "every line was tried");
}

void WhatIsNoProgressLine() {
  const std::string line = "HSTREAM_SHIFTS stage=video player=home:17 done=5 total=10 seconds=2";
  expect(ParseProgressLine(line).has_value(), "the line the cases below change is one");
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"", "an empty text"},
      {"\n", "a line end alone"},
      {"HSTREAM_SHIFTS", "the record's name alone"},
      {"HSTREAM_SHIFTS stage=", "no stage"},
      {"HSTREAM_SHIFTS stage=cut", "a stage alone"},
      {"HSTREAM_SHIFTS stage=cut done=1", "no total"},
      {"HSTREAM_SHIFTS stage=cut total=1", "no done"},
      {"HSTREAM_SHIFTS stage=cut total=2 done=1", "the two counts the other way round"},
      {"HSTREAM_SHIFTS stage= done=1 total=2", "an empty stage"},
      {"HSTREAM_SHIFTS  stage=cut done=1 total=2", "two blanks after the record's name"},
      {"HSTREAM_SHIFTS stage=cut  done=1 total=2", "two blanks before a field"},
      {"HSTREAM_SHIFTS stage=cut done=1  total=2", "two blanks between the counts"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 ", "a blank at the end"},
      {" HSTREAM_SHIFTS stage=cut done=1 total=2", "a blank at the start"},
      {"HSTREAM_SHIFTS stage=cut\tdone=1 total=2", "a tab for a blank"},
      {"hstream_shifts stage=cut done=1 total=2", "the record's name in small letters"},
      {"HSTREAM_SHIFT stage=cut done=1 total=2", "another record's name"},
      {"HSTREAM_SHIFTS stage=Cut done=1 total=2", "a capital in the stage"},
      {"HSTREAM_SHIFTS stage=9cut done=1 total=2", "a stage that begins with a digit"},
      {"HSTREAM_SHIFTS stage=_cut done=1 total=2", "a stage that begins with an underscore"},
      {"HSTREAM_SHIFTS stage=cu.t done=1 total=2", "a point in the stage"},
      {"HSTREAM_SHIFTS stage=cu{t done=1 total=2", "a brace in the stage"},
      {"HSTREAM_SHIFTS stage={cut done=1 total=2", "a stage that begins with a brace"},
      {"HSTREAM_SHIFTS stage=cut~ done=1 total=2", "a tilde in the stage"},
      {"HSTREAM_SHIFTS stage=cut done=x total=2", "a count that is a letter"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=x", "a total that is a letter"},
      {"HSTREAM_SHIFTS stage=cut 1 total=2", "a count without its name"},
      {"HSTREAM_SHIFTS stage=cut done=1 2", "a total without its name"},
      {"HSTREAM_SHIFTS stage=" + std::string(33, 'q') + " done=1 total=2", "a stage of 33 letters"},
      {"HSTREAM_SHIFTS stage=cut done= total=2", "a count without a digit"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=", "a total without a digit"},
      {"HSTREAM_SHIFTS stage=cut done=01 total=2", "a zero before a digit"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=00", "two zeros"},
      {"HSTREAM_SHIFTS stage=cut done=-1 total=2", "a count below zero"},
      {"HSTREAM_SHIFTS stage=cut done=+1 total=2", "a sign"},
      {"HSTREAM_SHIFTS stage=cut done=1.0 total=2", "a fraction"},
      {"HSTREAM_SHIFTS stage=cut done=1e3 total=2", "an exponent"},
      {"HSTREAM_SHIFTS stage=cut done=0x10 total=2", "another base"},
      {"HSTREAM_SHIFTS stage=cut done=18446744073709551616 total=2", "a count one past the largest"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=18446744073709551616", "a total one past the largest"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=99999999999999999999", "a total of twenty digits"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 seconds=9223372036854775808", "seconds one past the largest"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 seconds=", "seconds without a digit"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 seconds=-1", "seconds below zero"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 seconds=03", "seconds with a zero before a digit"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 seconds=3 seconds=3", "seconds twice"},
      {"HSTREAM_SHIFTS stage=cut seconds=3 done=1 total=2", "seconds before the counts"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 more=3", "a field the grammar does not have"},
      {"HSTREAM_SHIFTS stage=cut more=3 done=1 total=2", "such a field before the counts"},
      {"HSTREAM_SHIFTS stage=cut done=1 total=2 and then some", "words after the line"},
      {"HSTREAM_SHIFTS stage=video player= done=1 total=2", "a player without a name"},
      {"HSTREAM_SHIFTS stage=video player=home done=1 total=2", "a side alone"},
      {"HSTREAM_SHIFTS stage=video player=both:17 done=1 total=2", "a side that is none"},
      {"HSTREAM_SHIFTS stage=video player=home:123 done=1 total=2", "a number of three digits"},
      {"HSTREAM_SHIFTS stage=video player=home:u0 done=1 total=2", "a number that is none"},
      {"HSTREAM_SHIFTS stage=video player=home:17 player=home:17 done=1 total=2", "a player twice"},
      {"HSTREAM_SHIFTS stage=video done=1 player=home:17 total=2", "a player after a count"},
      {"HSTREAM_SHIFTS stage=video done=1 total=2 player=home:17", "a player at the end"},
      {"HSTREAM_SHIFTS player=home:17 stage=video done=1 total=2", "a player before the stage"},
      {line + "\r\n", "a line end of two characters"},
      {line + "\n\n", "two line ends"},
      {"\n" + line, "a line end before the line"},
      {line + "\n" + line, "two lines"},
      {line.substr(0, line.size() - 1), "a field without its value"},
      {line.substr(0, line.size() - 2), "a field's name alone"},
      {"home:17: wrote game-a-shifts-home-17-program_4k-3-v1.mp4", "what a command says beside its progress"},
  };
  for (const auto& [text, what] : cases)
    expect(!ParseProgressLine(text).has_value(), what + " is no progress line: " + text);

  // What the writer writes of these eleven, each with a stage, a player or seconds that are none, is a text no
  // reader takes for a line.
  for (const ProgressLine& written :
       {Line("", 1, 2),
        Line("Cut", 1, 2),
        Line("two words", 1, 2),
        Line("cut done=1 total=2", 3, 4),
        Line("cut done=1 total=2 seconds=5", 3, 4),
        Line("cut", 1, 2, {}, -1),
        Line("video", 1, 2, PlayerKey{"both", "17"}),
        Line("video", 1, 2, PlayerKey{"home", "123"}),
        Line("video", 1, 2, PlayerKey{"home", "17 done=1 total=2"}),
        Line("video", 1, 2, PlayerKey{"home", "17 done=1 total=2 seconds=3"}),
        Line("video", 1, 2, PlayerKey{"", ""})})
    expect(
        !ParseProgressLine(FormatProgressLine(written)).has_value(),
        "a stage or a player that is none gives no line: " + FormatProgressLine(written));
  // The writer does not check what it is given, and one stage that is none is written as a text that is a
  // line: a stage's word, a blank and a player's field, in a line without a player of its own, reads back as
  // the line of that word and that player. So a caller gives a stage's word.
  for (const auto& [written, read_as] :
       {std::pair{Line("cut player=home:4", 5, 6), Line("cut", 5, 6, PlayerKey{"home", "4"})},
        std::pair{Line("publish player=away:9", 7, 7, {}, 3), Line("publish", 7, 7, PlayerKey{"away", "9"}, 3)}}) {
    const auto read = ParseProgressLine(FormatProgressLine(written));
    expect(
        !IsProgressStage(written.stage) && read && Same(*read, read_as),
        "a stage that holds a player's field reads back as another line: " + FormatProgressLine(written));
  }

  for (const char* word :
       {"cut", "video", "publish", "discard", "telemetry", "scan", "solve", "a", "z", "a-b", "a_b", "a1", "a0", "a9z"})
    expect(IsProgressStage(word), std::string(word) + " is a stage's word");
  expect(IsProgressStage(std::string(32, 'a')), "a word of 32 letters is a stage's");
  for (const char* word :
       {"", "A", "1a", "-a", "_a", "a b", "a.b", "a=b", "caf\xC3\xA9", "a\n", "a{", "{a", "a~", "a`"})
    expect(!IsProgressStage(word), std::string("`") + word + "` is no stage's word");
  expect(!IsProgressStage(std::string(33, 'a')), "a word of 33 letters is no stage's");
  expect(!IsProgressStage(std::string_view("a\0b", 3)), "a word with a zero byte is no stage's");
}

// ---- The writer.

using Clock = std::chrono::steady_clock;

// What a writer said: each line with the function it was given to and when.
struct Said {
  struct Line {
    char by = 0; // 't' for the working thread's, 'r' for the second thread's
    std::string text;
    Clock::time_point at;
  };
  std::mutex mutex;
  std::vector<Line> lines;

  ProgressOutput Output() {
    ProgressOutput output;
    output.tell = [this](const std::string& line) {
      const std::lock_guard<std::mutex> lock(mutex);
      lines.push_back({'t', line, Clock::now()});
    };
    output.repeat = [this](const std::string& line) {
      const std::lock_guard<std::mutex> lock(mutex);
      lines.push_back({'r', line, Clock::now()});
    };
    return output;
  }
  std::vector<Line> Lines() {
    const std::lock_guard<std::mutex> lock(mutex);
    return lines;
  }
  // The lines one thread said of one stage.
  std::vector<Line> Of(char by, const std::string& stage) {
    std::vector<Line> found;
    for (const Line& line : Lines()) {
      const auto read = ParseProgressLine(line.text);
      if (line.by == by && read && read->stage == stage)
        found.push_back(line);
    }
    return found;
  }
  // Waits until the second thread has said a line of a stage; false after half a minute without one.
  bool Await(const std::string& stage) {
    for (int i = 0; i < 3000; ++i) {
      if (!Of('r', stage).empty())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  }
};

void Pause(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// The one line the working thread has said of a stage so far, as it reads back.
void SaidAtOnce(Said* said, const std::string& stage, uint64_t done, bool timed, const std::string& what) {
  const auto lines = said->Of('t', stage);
  expect(lines.size() == 1, what + ": said at once, by the thread that works, and once");
  if (lines.size() != 1)
    return;
  const auto read = ParseProgressLine(lines[0].text);
  expect(lines[0].text.back() == '\n', what + ": a whole line with its line end");
  expect(
      read->done == done && read->total == 100 && read->seconds.has_value() == timed && (!timed || *read->seconds == 0),
      what + ": " + lines[0].text);
  expect(read->player && read->player->side == "home" && read->player->number == "17", what + ": names the player");
}

void TheCopyOfAVideo() {
  Said said;
  const auto second = std::chrono::milliseconds(1000);
  Clock::time_point begun, published, discarded;
  {
    begun = Clock::now();
    ProgressWriter writer(100, said.Output(), "video", PlayerKey{"home", "17"});
    // Bytes before the last are said by nobody at once: the second thread says the line of the moment after
    // a second.
    writer.Copied(40);
    expect(said.Of('t', "video").empty(), "bytes before the last are not said by the thread that works");
    expect(said.Await("video"), "the second thread says a line after a second of the copy");
    // The last byte is said at once, by the thread that works, and never again.
    writer.Copied(100);
    SaidAtOnce(&said, "video", 100, false, "the copy's last byte");
    Pause(2300);
    // The commit is said at once, with its seconds, and again after each second of it.
    published = Clock::now();
    writer.Publish();
    SaidAtOnce(&said, "publish", 100, true, "that the commit has begun");
    expect(said.Await("publish"), "the second thread says the commit again after a second of it");
    // What is given up is said only when that takes a second.
    discarded = Clock::now();
    writer.Discard();
    expect(said.Of('t', "discard").empty(), "that the copy is given up is not said by the thread that works");
    expect(said.Await("discard"), "the second thread says the removal after a second of it");
  }
  // The writer is gone, and its thread with it.
  const size_t ended = said.Lines().size();
  Pause(1300);
  const auto lines = said.Lines();
  expect(lines.size() == ended, "a writer that is gone says nothing");

  // Every line is a progress line of the player's; the stages come in their order; the second thread says a
  // step's line no sooner than a second after the step began, with the bytes of the moment, and never the
  // copy's last byte.
  int stage = 0;
  for (const Said::Line& line : lines) {
    const auto read = ParseProgressLine(line.text);
    if (!read || !read->player || read->player->side != "home" || read->player->number != "17" || read->total != 100) {
      expect(false, "the writer's line is no progress line of the player's video: " + line.text);
      continue;
    }
    const int of = read->stage == "video" ? 0 : read->stage == "publish" ? 1 : read->stage == "discard" ? 2 : 3;
    expect(of < 3 && of >= stage, "the stages come in their order: " + line.text);
    stage = of;
    expect(read->seconds.has_value() == (of != 0), "a step after the copy counts its seconds: " + line.text);
    if (line.by != 'r')
      continue;
    const Clock::time_point step = of == 0 ? begun : of == 1 ? published : discarded;
    expect(line.at - step >= second, "the second thread's line comes a second into its step: " + line.text);
    expect(read->done == (of == 0 ? 40u : 100u), "the second thread says the bytes of the moment: " + line.text);
    expect(of == 0 || *read->seconds >= 1, "and the seconds its step has lasted: " + line.text);
  }
  expect(said.Of('t', "video").size() == 1 && said.Of('t', "publish").size() == 1, "two lines of the working thread");
  // One line a second, not one after the other: the copy was waited for once, then completed; the commit lasted
  // until its first repeated line, the removal until its own.
  expect(
      said.Of('r', "video").size() <= 2 && said.Of('r', "publish").size() <= 2 && said.Of('r', "discard").size() <= 2,
      "the second thread says a step's line once a second: " + std::to_string(said.Of('r', "video").size()) + ", " +
          std::to_string(said.Of('r', "publish").size()) + " and " + std::to_string(said.Of('r', "discard").size()));
}

// The signals this process took when it began, before any writer was made.
sigset_t at_start;

// The writer's own thread: what it says of a copy that has not begun, which signals it takes, what the thread
// that makes a writer keeps, and how soon a writer is gone.
void TheSecondThread() {
  sigset_t after, seen;
  sigemptyset(&seen);
  std::mutex mutex;
  std::vector<std::string> repeated;
  ProgressOutput output;
  output.tell = [](const std::string&) {};
  output.repeat = [&](const std::string& line) {
    const std::lock_guard<std::mutex> lock(mutex);
    if (repeated.empty())
      pthread_sigmask(SIG_SETMASK, nullptr, &seen);
    repeated.push_back(line);
  };
  const auto said_one = [&] {
    const std::lock_guard<std::mutex> lock(mutex);
    return !repeated.empty();
  };
  Clock::time_point leaving;
  {
    ProgressWriter writer(9, output);
    pthread_sigmask(SIG_SETMASK, nullptr, &after);
    for (int i = 0; i < 3000 && !said_one(); ++i)
      Pause(10);
    leaving = Clock::now();
  }
  // The writer's thread was in the middle of a second: it is woken, not waited for.
  expect(Clock::now() - leaving < std::chrono::milliseconds(500), "a writer is gone at once");
  const std::lock_guard<std::mutex> lock(mutex);
  expect(
      repeated.size() == 1 && repeated[0] == "HSTREAM_SHIFTS stage=cut done=0 total=9\n",
      "before its first byte a copy says that it has none, once: " + std::to_string(repeated.size()) + " lines");
  // Held to the process's first mask and not to the one before this writer: the cases before this one made
  // writers too, and a writer that kept a signal from its maker would have done so there already.
  bool kept = true, blocked = true;
  for (int number = 1; number < NSIG; ++number) {
    kept = kept && sigismember(&at_start, number) == sigismember(&after, number);
    // Two signals cannot be blocked, and the C library keeps two for itself.
    if (number != SIGKILL && number != SIGSTOP && number != 32 && number != 33)
      blocked = blocked && sigismember(&seen, number) == 1;
  }
  expect(kept, "the thread that makes a writer keeps the signals it takes");
  expect(blocked, "the writer's own thread takes no signal");
}

void ACut() {
  // A cut names no player, and its stage is `cut` where none is given.
  Said said;
  const auto begun = Clock::now();
  {
    ProgressWriter writer(7, said.Output());
    writer.Copied(7);
    writer.Publish();
  }
  expect(Clock::now() - begun < std::chrono::milliseconds(500), "a cut that lasts no second is over in none");
  const auto lines = said.Lines();
  expect(lines.size() == 2, "a cut that lasts no second says its last byte and its commit");
  if (lines.size() == 2) {
    same(lines[0].text, "HSTREAM_SHIFTS stage=cut done=7 total=7\n", "a cut's last byte");
    same(lines[1].text, "HSTREAM_SHIFTS stage=publish done=7 total=7 seconds=0\n", "a cut's commit");
    expect(lines[0].by == 't' && lines[1].by == 't', "both are the working thread's");
  }
  // A copy of nothing is complete before its first byte.
  Said nothing;
  {
    ProgressWriter writer(0, nothing.Output());
    writer.Copied(0);
  }
  expect(
      nothing.Lines().size() == 1 && nothing.Lines()[0].text == "HSTREAM_SHIFTS stage=cut done=0 total=0\n",
      "a copy of no byte says that it is complete");
  // More than the total is the last byte too.
  Said more;
  {
    ProgressWriter writer(5, more.Output());
    writer.Copied(6);
  }
  expect(
      more.Lines().size() == 1 && more.Lines()[0].text == "HSTREAM_SHIFTS stage=cut done=6 total=5\n",
      "a count past the total is said at once");
}

// A process that may start no thread still says what the working thread says.
void WithoutASecondThread() {
  if (::geteuid() == 0) {
    std::cerr << "SKIPPED: the limit on a user's processes does not bind the superuser\n";
    return;
  }
  const pid_t child = ::fork();
  if (child == 0) {
    struct rlimit none {
      1, 1
    };
    if (::setrlimit(RLIMIT_NPROC, &none) != 0)
      ::_exit(3);
    // Where the limit does not bind this process, the case shows nothing.
    try {
      std::thread([] {}).join();
      ::_exit(77);
    } catch (const std::system_error&) {
    }
    std::vector<std::string> lines;
    {
      ProgressWriter writer(3, ProgressToCallback([&](const std::string& line) { lines.push_back(line); }));
      writer.Copied(3);
      writer.Publish();
    }
    ::_exit(
        lines.size() == 2 && lines[0] == "HSTREAM_SHIFTS stage=cut done=3 total=3\n" &&
                lines[1] == "HSTREAM_SHIFTS stage=publish done=3 total=3 seconds=0\n"
            ? 0
            : 4);
  }
  int status = -1;
  expect(child > 0 && ::waitpid(child, &status, 0) == child, "the process without a second thread ended");
  if (WIFEXITED(status) && WEXITSTATUS(status) == 77) {
    std::cerr << "SKIPPED: this process may start a thread whatever its limit on processes says\n";
    return;
  }
  expect(
      WIFEXITED(status) && WEXITSTATUS(status) == 0,
      "a writer that can start no thread says the working thread's lines (status " + std::to_string(status) + ")");
}

// ---- Where the lines go.

void ToAStream() {
  int ends[2];
  if (::pipe2(ends, O_NONBLOCK | O_CLOEXEC) != 0) {
    expect(false, "cannot make a pipe");
    return;
  }
  const auto read_all = [&] {
    std::string text;
    char buffer[4096];
    for (ssize_t count; (count = ::read(ends[0], buffer, sizeof(buffer))) > 0;)
      text.append(buffer, static_cast<size_t>(count));
    return text;
  };
  std::ostringstream stream;
  const ProgressOutput output = ProgressToStream(stream, ends[1]);
  // The working thread's line goes to the stream; the second thread's to the descriptor.
  output.tell("first\n");
  same(stream.str(), "first\n", "the working thread's line is written to the stream");
  same(read_all(), "", "and not to the descriptor");
  output.repeat("second\n");
  same(read_all(), "second\n", "the second thread's line is written to the descriptor");
  same(stream.str(), "first\n", "and not to the stream");
  // A descriptor that takes nothing now is passed over, at once.
  const std::string filler(4096, 'x');
  while (::write(ends[1], filler.data(), filler.size()) > 0) {
  }
  const auto began = std::chrono::steady_clock::now();
  output.repeat("third\n");
  expect(std::chrono::steady_clock::now() - began < std::chrono::seconds(5), "a full output is not waited for");
  expect(read_all().find("third") == std::string::npos, "and the line is not written to it");
  // An output whose reader is gone is no reason to end.
  ::close(ends[0]);
  output.repeat("fourth\n");
  output.repeat("fifth\n");
  ::close(ends[1]);

  // The same of an output that waits for its reader, as a command's standard output does: a full one is passed
  // over, where a write would not come back. Such a write ends this test by its alarm.
  int waits[2];
  if (::pipe2(waits, O_NONBLOCK | O_CLOEXEC) != 0) {
    expect(false, "cannot make a second pipe");
    return;
  }
  while (::write(waits[1], filler.data(), filler.size()) > 0) {
  }
  ::fcntl(waits[1], F_SETFL, ::fcntl(waits[1], F_GETFL) & ~O_NONBLOCK);
  const ProgressOutput waiting = ProgressToStream(stream, waits[1]);
  ::alarm(20);
  waiting.repeat("sixth\n");
  ::alarm(0);
  std::string held;
  char buffer[4096];
  for (ssize_t count; (count = ::read(waits[0], buffer, sizeof(buffer))) > 0;)
    held.append(buffer, static_cast<size_t>(count));
  expect(!held.empty() && held.find("sixth") == std::string::npos, "a full output that waits is passed over too");
  // With room again it takes the line.
  waiting.repeat("seventh\n");
  held.clear();
  for (ssize_t count; (count = ::read(waits[0], buffer, sizeof(buffer))) > 0;)
    held.append(buffer, static_cast<size_t>(count));
  same(held, "seventh\n", "and takes a line when it has room");
  ::close(waits[0]);
  ::close(waits[1]);

  // One callback takes the lines of both threads.
  std::vector<std::string> said;
  const ProgressOutput callback = ProgressToCallback([&](const std::string& line) { said.push_back(line); });
  callback.tell("one\n");
  callback.repeat("two\n");
  expect(said == std::vector<std::string>{"one\n", "two\n"}, "a callback is given every line");
}
} // namespace

int main() {
  pthread_sigmask(SIG_SETMASK, nullptr, &at_start);
  // A write to a pipe nobody reads answers with an error, as in a command.
  std::signal(SIGPIPE, SIG_IGN);
  WhatIsWritten();
  ReadBack();
  WhatIsNoProgressLine();
  // The writer's cases take seconds and read its lines with the reader: they are not asked of a grammar that
  // is wrong.
  if (!ok)
    return 1;
  ACut();
  ToAStream();
  WithoutASecondThread();
  TheSecondThread();
  TheCopyOfAVideo();
  return ok ? 0 : 1;
}
