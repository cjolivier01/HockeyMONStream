// Replays recorded reads through the reading filter and checks each of its rules on a few reads.
// scripts/scoreboard_reading_filter_test.py holds the same cases for the offline reader's filter.
#include "hstream/src/libs/scoreboard/ReadingFilter.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "hstream/src/libs/runtime_worker/Json.h"

namespace {
using hm::runtime_worker::Json;
using hm::scoreboard::ReadingFilter;
using Text = std::optional<std::string>;
using Values = ReadingFilter::Values;
constexpr int64_t kMs = 1000000;
constexpr int64_t kTenth = 100 * kMs;
constexpr int64_t kInt64Max = std::numeric_limits<int64_t>::max();
constexpr int64_t kInt64Min = std::numeric_limits<int64_t>::min();
const Text kNone;

void Check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
std::string Show(const Text& text) {
  return text ? *text : "nothing";
}
std::string Show(const Values& values) {
  std::string result;
  for (const auto& [name, text] : values)
    result += " " + name + "=" + Show(text);
  return result;
}
void Equal(const Text& actual, const Text& expected, const std::string& what) {
  Check(actual == expected, what + ": published " + Show(actual) + ", expected " + Show(expected));
}
void Equal(const Values& actual, const Values& expected, const std::string& what) {
  Check(actual == expected, what + ": published" + Show(actual) + ", expected" + Show(expected));
}
std::string Ns(int64_t ns) {
  return std::to_string(ns) + " ns";
}

// One read of a field at milliseconds plus nanoseconds. Without a text the read gave no value.
struct ReadAt {
  int64_t ms;
  const char* text;
  int64_t ns{0};
};
using Sequence = std::vector<ReadAt>;
Sequence operator+(Sequence first, const Sequence& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}

// A filter with one field, taking times in milliseconds plus nanoseconds after origin.
struct One {
  explicit One(bool clock, int64_t origin = 0)
      : name(clock ? "game_clock" : "home_score"), origin(origin), filter({{name, clock}}) {}
  int64_t At(int64_t ms, int64_t ns = 0) const {
    return origin + ms * kMs + ns;
  }
  // A read that is not registered, as every read of a layout that does not register.
  void Read(int64_t ms, const std::string& text, int64_t ns = 0) {
    filter.Push(At(ms, ns), {{name, text}}, 0, 0, false);
  }
  // A read that found the game clock's lamps at this offset.
  void Registered(int64_t ms, const std::string& text, int dx, int dy, int64_t ns = 0) {
    filter.Push(At(ms, ns), {{name, text}}, dx, dy, true);
  }
  // A read that gave no value.
  void Miss(int64_t ms, int64_t ns = 0) {
    filter.Push(At(ms, ns), {}, 0, 0, false);
  }
  // A read that leaves the field between these texts.
  void Between(int64_t ms, const std::vector<std::string>& texts, int64_t ns = 0) {
    filter.Push(At(ms, ns), {}, 0, 0, false, {{name, texts}});
  }
  // A read that found the game clock's lamps at this offset and gave no value.
  void RegisteredMiss(int64_t ms, int dx, int dy, int64_t ns = 0) {
    filter.Push(At(ms, ns), {}, dx, dy, true);
  }
  One& Reads(const Sequence& reads) {
    for (const auto& read : reads) {
      if (read.text)
        Read(read.ms, read.text, read.ns);
      else
        Miss(read.ms, read.ns);
    }
    return *this;
  }
  Text Shown(int64_t ms, int64_t ns = 0) const {
    return filter.Publish(At(ms, ns)).at(name);
  }
  std::string name;
  int64_t origin;
  ReadingFilter filter;
};
One Clock(const Sequence& reads, int64_t origin = 0) {
  One field(true, origin);
  return field.Reads(reads);
}
One Number(const Sequence& reads) {
  One field(false);
  return field.Reads(reads);
}

// What a clock that reaches 0.0 at zero_ms shows at ms, in tenths.
std::string Tenths(int64_t zero_ms, int64_t ms) {
  const int64_t n = (zero_ms * kMs - 1 - ms * kMs) / kTenth;
  return std::to_string(n / 10) + "." + std::to_string(n % 10);
}
// 14 reads of one value, 16 ms apart up to last_ms: there the clock is found stopped.
Sequence Standing(const char* text, int64_t last_ms) {
  Sequence reads;
  for (int i = 0; i < 14; ++i)
    reads.push_back({last_ms - 16 * (13 - i), text});
  return reads;
}
// 10.0, 9.9 and 9.8 each last read where a clock that reaches 0.0 at 10,000 ms leaves them, and a first read of
// 9.7. The line runs 8 ms behind those reads: it shows 9.7 until 308 ms and 9.6 until 408 ms.
const Sequence kRunning{{0, "10.0"}, {100, "9.9"}, {200, "9.8"}, {210, "9.7"}};
// 1:00 confirmed, then 59.9. The line starts from the last read of 1:00 and shows 59.9 until 208 ms.
const Sequence kFromAMinute{{0, "1:00"}, {100, "1:00"}, {150, "59.9"}};

// The recorded sequences, by name: a file that is missing fails the test.
const std::vector<std::string> kVectorNames{
    "camera-shake.json",
    "dead-segments-carried.json",
    "dead-segments-first-sight.json",
    "dead-segments-running.json",
    "period-end.json",
    "tenths-begin.json",
    "tenths-eights.json",
    "tenths-late-reads.json",
    "tenths-restart-high.json",
    "tenths-restart.json",
    "tenths-running.json",
    "tenths-set-back.json",
    "tenths-shake.json",
    "tenths-stop.json",
    "two-penalties.json",
    "whole-seconds-shake.json",
    "whole-seconds-slow-change.json",
    "whole-seconds.json",
};

void ReplayRecordedReads(const std::string& path) {
  std::ifstream file(path);
  std::ostringstream text;
  text << file.rdbuf();
  Check(file.good(), "Cannot read " + path);
  const auto document = Json::Parse(text.str());
  Check(
      document.Get("columns").Dump() == R"(["time_ns","raw","offset","registered","read","published"])",
      path + ": unknown columns");
  std::vector<std::string> names;
  for (const auto& name : document.Get("fields").Items())
    names.push_back(name.Text());
  const auto clocks = document.Get("clock").Items();
  Check(clocks.size() == names.size(), path + ": expected a clock flag for each field");
  // Json reads no bare boolean or null, and their text is one word.
  std::map<std::string, bool> fields;
  for (size_t i = 0; i < names.size(); ++i)
    fields[names[i]] = clocks[i].Dump() == "true";
  ReadingFilter filter(fields);
  // A field's value is a text or null. What a read gave can also be a list of texts: its alternatives.
  const auto values = [&](const Json& column, ReadingFilter::Alternatives* alternatives) {
    const auto items = column.Items();
    Check(items.size() == names.size(), path + ": expected a value for each field");
    Values result;
    for (size_t i = 0; i < names.size(); ++i) {
      const auto text = items[i].Dump();
      if (alternatives && text.front() == '[') {
        for (const auto& choice : items[i].Items())
          (*alternatives)[names[i]].push_back(choice.Text());
        continue;
      }
      result[names[i]] = text == "null" ? kNone : Text(items[i].Text());
    }
    return result;
  };
  const auto frames = document.Get("frames").Items();
  Check(!frames.empty(), path + ": no frames");
  for (const auto& frame : frames) {
    const auto columns = frame.Items();
    Check(columns.size() == 6, path + ": expected time, raw, offset, registered, read and published");
    const int64_t time = columns[0].Integer();
    const auto at = path + " at " + std::to_string(time);
    const bool read = columns[4].Integer() != 0;
    Check(
        filter.Wants(time) == read,
        at + (read ? ": did not want a frame that was read" : ": wanted a frame that was not"));
    if (read) {
      const auto offset = columns[2].Items();
      Check(offset.size() == 2, at + ": expected an offset of two");
      ReadingFilter::Alternatives alternatives;
      const auto raw = values(columns[1], &alternatives);
      filter.Push(
          time,
          raw,
          static_cast<int>(offset[0].Integer()),
          static_cast<int>(offset[1].Integer()),
          columns[3].Integer() != 0,
          alternatives);
    }
    Equal(filter.Publish(time), values(columns[5], nullptr), at);
  }
}

void CheckFirstReadIsPublishedAsRead() {
  ReadingFilter filter({{"home_score", false}, {"period", false}, {"game_clock", true}});
  filter.Push(5000 * kMs, {{"home_score", "3"}, {"game_clock", "12:34"}}, 0, 0, false);
  Equal(
      filter.Publish(5000 * kMs), {{"home_score", "3"}, {"period", kNone}, {"game_clock", "12:34"}}, "The first read");
  // Only the first read. The period it did not give waits for an equal read like any later value.
  filter.Push(5100 * kMs, {{"home_score", "3"}, {"period", "2"}, {"game_clock", "12:34"}}, 0, 0, false);
  Equal(filter.Publish(5100 * kMs).at("period"), kNone, "A value first read in the second read");
  filter.Push(5200 * kMs, {{"home_score", "3"}, {"period", "2"}, {"game_clock", "12:34"}}, 0, 0, false);
  Equal(filter.Publish(5200 * kMs).at("period"), "2", "The same value 100 ms later");

  // For 260 ms, a number as long as a clock, also in tenths and wherever the board is.
  const std::pair<bool, const char*> cases[] = {{false, "3"}, {true, "12:34"}, {true, "19.8"}};
  for (const auto& [is_clock, text] : cases) {
    One field(is_clock);
    field.Registered(0, text, 9, -9);
    const auto what = std::string("A first read of ") + text;
    Equal(field.Shown(0), text, what);
    Equal(field.Shown(260), text, what + " after 260 ms");
    Equal(field.Shown(260, 1), kNone, what + " after more than 260 ms");
  }
}

void CheckGhostBetweenTwoValuesIsNeverPublished() {
  // 7 changing to 6 shows 8 for a few frames.
  const std::vector<std::string> clock_reads{"15:57", "15:57", "15:58", "15:56", "15:56"};
  const std::vector<std::string> clock_shown{"15:57", "15:57", "15:57", "15:56", "15:56"};
  const std::vector<std::string> score_reads{"2", "2", "8", "3", "3"};
  const std::vector<std::string> score_shown{"2", "2", "2", "2", "3"};
  for (const bool is_clock : {true, false}) {
    const auto& reads = is_clock ? clock_reads : score_reads;
    const auto& expected = is_clock ? clock_shown : score_shown;
    One field(is_clock);
    for (size_t i = 0; i < reads.size(); ++i) {
      field.Read(100 * i, reads[i]);
      Equal(field.Shown(100 * i), expected[i], "Read " + std::to_string(i) + " around a ghost of " + reads[2]);
    }
  }
}

void CheckNumberIsConfirmedByAnEqualRead95To260MsEarlier() {
  const std::pair<int64_t, bool> cases[] = {
      {95 * kMs - 1, false},
      {95 * kMs, true},
      {260 * kMs, true},
      {260 * kMs + 1, false},
  };
  for (const auto& [gap_ns, confirmed] : cases) {
    One score(false);
    score.Miss(0);
    score.Read(1000, "6");
    score.Read(1000, "6", gap_ns);
    Equal(score.Shown(1000, gap_ns), confirmed ? Text("6") : kNone, "An equal read " + Ns(gap_ns) + " earlier");
  }

  // By any read in that window, not only the one before.
  Equal(Number({{0, "5"}, {100, "6"}, {200, "7"}, {300, "6"}}).Shown(300), "6", "An equal read two reads earlier");
}

void CheckNumberIsPublished1000MsAfterItsNewestConfirmation() {
  auto score = Number({{0, "5"}, {100, "6"}, {200, "6"}});
  Equal(score.Shown(1200), "6", "A number 1,000 ms after its confirmation");
  Equal(score.Shown(1200, 1), kNone, "A number more than 1,000 ms after its confirmation");
  score.Read(300, "6");
  Equal(score.Shown(1300), "6", "A number 1,000 ms after its second confirmation");
  Equal(score.Shown(1300, 1), kNone, "A number more than 1,000 ms after its second confirmation");
}

void CheckWholeSecondsAreConfirmedByTheSameValueOrOneSecondMore() {
  struct Case {
    bool clock;
    const char *first, *second, *expected;
  };
  const Case cases[] = {
      {true, "15:57", "15:56", "15:56"},
      {true, "15:57", "15:55", "15:57"},
      {true, "15:57", "15:58", "15:57"},
      {true, "16:00", "15:59", "15:59"},
      {false, "7", "6", "7"},
  };
  for (const auto& c : cases) {
    One field(c.clock);
    field.Read(0, c.first);
    field.Read(100, c.second);
    Equal(field.Shown(100), c.expected, std::string(c.second) + " after " + c.first);
  }

  // By a read 95 to 460 ms earlier: a digit can take two reads to change.
  const std::pair<int64_t, bool> gaps[] = {
      {95 * kMs - 1, false},
      {95 * kMs, true},
      {460 * kMs, true},
      {460 * kMs + 1, false},
  };
  for (const auto& [gap_ns, confirmed] : gaps) {
    for (const char* first : {"15:57", "15:56"}) {
      One field(true);
      field.Miss(0);
      field.Read(1000, first);
      field.Read(1000, "15:56", gap_ns);
      Equal(
          field.Shown(1000, gap_ns),
          confirmed ? Text("15:56") : kNone,
          std::string("15:56 read ") + Ns(gap_ns) + " after " + first);
    }
  }

  // 6.0 is ten tenths above 0:05 and is not the second before it.
  Equal(Clock({{0, "0:09"}, {100, "6.0"}, {200, "0:05"}}).Shown(200), "0:09", "0:05 after 6.0");
  // The same time in another text is another value: 01:00 does not confirm 1:00.
  Equal(Clock({{0, "12:34"}, {100, "01:00"}, {200, "1:00"}}).Shown(200), "12:34", "1:00 after 01:00");

  // Published for 260 ms after its newest confirmation.
  auto field = Clock({{0, "12:34"}, {100, "12:34"}});
  Equal(field.Shown(360), "12:34", "A clock 260 ms after its confirmation");
  Equal(field.Shown(360, 1), kNone, "A clock more than 260 ms after its confirmation");
  field.Read(200, "12:33");
  Equal(field.Shown(460), "12:33", "A clock 260 ms after its second confirmation");
  Equal(field.Shown(460, 1), kNone, "A clock more than 260 ms after its second confirmation");
}

void CheckReadOfAMovingBoardCountsOnlyForWhatItRepeats() {
  // The value the field's reads confirmed: the read at 200 ms confirms it anew.
  {
    One score(false);
    score.Registered(0, "6", 0, 0);
    score.Registered(100, "6", 0, 0);
    score.Registered(200, "6", 5, 0);
    Equal(score.Shown(1200), "6", "A number repeated by a read of the moving board, 1000 ms later");
    Equal(score.Shown(1200, 1), kNone, "A number repeated by a read of the moving board, after 1000 ms");
  }

  // On a clock in whole seconds the second after it too, and no other value.
  struct Repeat {
    const char* text;
    Text at_200, at_460;
  };
  const Repeat repeats[] = {
      {"12:34", "12:34", "12:34"},
      {"12:33", "12:33", "12:33"},
      {"12:32", "12:34", kNone},
      {"12:35", "12:34", kNone},
  };
  for (const auto& c : repeats) {
    One field(true);
    field.Registered(0, "12:34", 0, 0);
    field.Registered(100, "12:34", 0, 0);
    field.Registered(200, c.text, 5, 0);
    Equal(field.Shown(200), c.at_200, std::string(c.text) + " read while the board moves, after 12:34");
    Equal(field.Shown(460), c.at_460, std::string(c.text) + " read while the board moves, 260 ms later");
    // The board has stopped by 300 ms. A read there needs the one at 200 ms to confirm it.
    field.Registered(300, c.text, 5, 0);
    Equal(field.Shown(300), c.at_200, std::string(c.text) + " read again once the board has stopped");
  }
  // A number has no value after it.
  {
    One score(false);
    score.Registered(0, "6", 0, 0);
    score.Registered(100, "6", 0, 0);
    score.Registered(200, "5", 5, 0);
    score.Registered(300, "5", 5, 0);
    Equal(score.Shown(300), "6", "5 read while the board moves, after 6");
  }

  // Only a value two reads confirmed: the first read after a reset is published, and not confirmed.
  {
    One score(false);
    score.Registered(0, "6", 0, 0);
    score.Registered(100, "6", 5, 0);
    Equal(score.Shown(260), "6", "A first read, 260 ms later");
    Equal(score.Shown(260, 1), kNone, "A first read repeated while the board moves");
  }

  // Confirmed at most 460 ms before. The board keeps moving, read without a value, until 500 ms. The read at
  // 660 ms is of a board that has stopped, and needs the one at 560 ms to confirm it.
  for (const int64_t ns : {0, 1}) {
    One score(false);
    score.Registered(0, "6", 0, 0);
    score.Registered(100, "6", 0, 0);
    const std::pair<int64_t, int> moving[] = {{200, 5}, {300, 0}, {400, 5}, {500, 0}};
    for (const auto& [ms, dx] : moving)
      score.RegisteredMiss(ms, dx, 0);
    score.Registered(560, "6", 5, 0, ns);
    score.Registered(660, "6", 5, 0, ns);
    Equal(score.Shown(1500, ns), ns ? kNone : Text("6"), "A number confirmed 460 ms and " + Ns(ns) + " before");
  }

  // Never tenths. 59.0 right after a confirmed 0:59 starts the tenths when the board is still.
  for (const int dx : {0, 5}) {
    One field(true);
    field.Registered(0, "0:59", 0, 0);
    field.Registered(100, "0:59", 0, 0);
    field.Registered(105, "59.0", dx, 0);
    Equal(field.Shown(105), dx ? "0:59" : "59.0", "59.0 after 0:59, the board " + std::to_string(dx) + " away");
  }
  // Nor against a clock held in tenths: 0:36 is 36.0, and two reads of it would end the tenths.
  for (const int dx : {0, 5}) {
    One field(true);
    for (const auto& read : Standing("36.0", 300))
      field.Registered(read.ms, read.text, 0, 0);
    field.Registered(400, "0:36", 0, 0);
    field.Registered(500, "0:36", dx, 0);
    Equal(field.Shown(500), dx ? "36.0" : "0:36", "0:36 after 36.0, the board " + std::to_string(dx) + " away");
  }

  // A read that did not find the clock's lamps says nothing about a moving board and repeats nothing.
  {
    One score(false);
    score.Registered(0, "6", 5, 0);
    score.Registered(100, "6", 5, 0);
    score.Read(200, "6");
    Equal(score.Shown(1100), "6", "A number, 1000 ms after its confirmation");
    Equal(score.Shown(1100, 1), kNone, "A number repeated by a read that did not find the lamps");
  }

  // Everything else such a read shows counts for nothing.
  struct Case {
    int dx, dy;
    bool kept;
  };
  const Case cases[] = {
      {4, 0, false},
      {3, 0, true},
      {0, 4, false},
      {0, -4, false},
      {-4, 0, false},
      {3, -3, true},
      {-3, 3, true},
  };
  for (const auto& c : cases) {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(100, "6", 0, 0);
    score.Registered(200, "6", c.dx, c.dy);
    Equal(
        score.Shown(200),
        c.kept ? "6" : "5",
        "A read after the board moved " + std::to_string(c.dx) + ", " + std::to_string(c.dy));
  }

  // Against every registered read of the last 120 ms: 4 pixels from the one at 0 ms, 2 from the one before.
  for (const int64_t ns : {0, 1}) {
    One score(false);
    score.Registered(0, "6", 0, 0);
    score.Registered(25, "7", 2, 0);
    score.Registered(120, "7", 4, 0, ns);
    Equal(score.Shown(120, ns), ns ? "7" : "6", "The board moved over 120 ms and " + Ns(ns));
  }
  // The newest of them too: at 50 ms the board is back where the read at 0 ms found it, and 4 pixels from where
  // the read at 25 ms did. Neither read of 6 before the one at 150 ms counts.
  {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(25, "6", 4, 0);
    score.Registered(50, "6", 0, 0);
    score.Registered(150, "6", 0, 0);
    Equal(score.Shown(150), "5", "The board moved and came back within 120 ms");
  }

  // With none in the last 120 ms, against the registered read before it, and no older one: the board moved to
  // (9, 9) by 100 ms and the read at 250 ms finds it there still.
  {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(100, "6", 9, 9);
    score.Registered(250, "6", 9, 9);
    score.Registered(350, "6", 9, 9);
    Equal(score.Shown(350), "6", "The board moved once and stayed");
  }
  // If that read is at most 260 ms old.
  for (const int64_t ns : {0, 1}) {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(100, "5", 0, 0);
    score.Registered(360, "6", 9, 9, ns);
    score.Registered(460, "6", 9, 9, ns);
    Equal(score.Shown(460, ns), ns ? "6" : "5", "The board moved over 260 ms and " + Ns(ns));
  }

  // The next read is compared with the discarded one: the board has stopped where it is now.
  One score(false);
  score.Registered(0, "5", 0, 0);
  const std::pair<int64_t, const char*> stopped[] = {{100, "5"}, {200, "5"}, {300, "6"}};
  for (const auto& [ms, expected] : stopped) {
    score.Registered(ms, "6", 5, 0);
    Equal(score.Shown(ms), expected, "The board moved and stopped, at " + std::to_string(ms) + " ms");
  }
}

void CheckReadWithAlternativesCountsOnlyForWhatItRepeats() {
  using Texts = std::vector<std::string>;
  // A penalty clock whose last digit shows 1 and 7 alike: 1:58 is confirmed, and the read after it is 1:51 or 1:57.
  // It counts for 1:57, the second after 1:58, and the reads after that for the 1:57 they repeat.
  {
    One field(true);
    field.Reads({{0, "1:58"}, {100, "1:58"}});
    field.Between(200, {"1:51", "1:57"});
    Equal(field.Shown(200), "1:57", "The alternative one second below the confirmed clock");
    // The clock stands at 1:57 for a minute: every read repeats it, and it stays published.
    for (int64_t ms = 300; ms <= 60200; ms += 100) {
      field.Between(ms, {"1:51", "1:57"});
      Equal(field.Shown(ms), "1:57", "A standing clock read with alternatives, at " + std::to_string(ms) + " ms");
    }
    Equal(field.Shown(60460), "1:57", "A clock 260 ms after a read with alternatives confirmed it");
    Equal(field.Shown(60460, 1), kNone, "A clock more than 260 ms after a read with alternatives confirmed it");
    // The plain 1:56 follows the 1:57 those reads counted for.
    field.Read(60300, "1:56");
    Equal(field.Shown(60300), "1:56", "The second after a value carried by alternatives");
  }
  // The same texts in another order, and one of them twice, are the same alternatives.
  for (const Texts& texts : {Texts{"1:57", "1:51"}, Texts{"1:51", "1:57", "1:57"}}) {
    One field(true);
    field.Reads({{0, "1:58"}, {100, "1:58"}});
    field.Between(200, texts);
    Equal(field.Shown(200), "1:57", "Alternatives in another order or with one repeated");
  }
  // Which alternative a read counts for, after 1:58 was confirmed at 100 ms.
  struct Case {
    Texts texts;
    Text at_200, at_361;
    const char* what;
  };
  const Case cases[] = {
      // The confirmed value itself.
      {{"1:52", "1:58"}, "1:58", "1:58", "The alternative that is the confirmed clock"},
      // None repeats: the read counts for nothing, and 1:58 runs out 260 ms after its confirmation.
      {{"1:51", "1:56"}, "1:58", kNone, "Alternatives of which none repeats"},
      {{"1:59", "2:58"}, "1:58", kNone, "Alternatives above the confirmed clock"},
      // More than one repeats, the value and the second after it: nothing says which.
      {{"1:57", "1:58"}, "1:58", kNone, "Alternatives of which two repeat"},
      {{"1:51", "1:57", "1:58"}, "1:58", kNone, "Three alternatives of which two repeat"},
      // No texts at all.
      {{}, "1:58", kNone, "A read with no alternative"},
      // One text that repeats is a read of it, and one that does not counts for nothing.
      {{"1:57"}, "1:57", "1:57", "A lone alternative that repeats"},
      {{"1:51"}, "1:58", kNone, "A lone alternative that does not repeat"},
  };
  for (const auto& c : cases) {
    One field(true);
    field.Reads({{0, "1:58"}, {100, "1:58"}});
    field.Between(200, c.texts);
    Equal(field.Shown(200), c.at_200, c.what);
    Equal(field.Shown(361), c.at_361, std::string(c.what) + ", 261 ms after the confirmation");
  }
  // A read that counts for nothing is a read without a value: the 1:51 a later plain read gives is not confirmed
  // by the reads before it that were left between 1:51 and 1:57.
  {
    One field(true);
    for (const int64_t ms : {0, 100, 200})
      field.Between(ms, {"1:51", "1:57"});
    field.Read(300, "1:51");
    Equal(field.Shown(300), kNone, "A value confirmed by reads with alternatives that counted for nothing");
    field.Read(400, "1:51");
    Equal(field.Shown(400), "1:51", "The second plain read of a value");
  }
  // It starts nothing: not as the first read after a reset, which a plain read would be published as, and not
  // however often it repeats itself.
  {
    One field(true);
    for (int64_t ms = 0; ms <= 2000; ms += 100) {
      field.Between(ms, {"1:51", "1:57"});
      Equal(field.Shown(ms), kNone, "Alternatives with no confirmed value, at " + std::to_string(ms) + " ms");
    }
    // The value a first read published was not confirmed, and alternatives do not repeat it.
    One first(true);
    first.Read(0, "1:57");
    first.Between(100, {"1:51", "1:57"});
    Equal(first.Shown(260), "1:57", "A first read, 260 ms later");
    Equal(first.Shown(260, 1), kNone, "A first read repeated by alternatives");
  }
  // The value was confirmed at most 460 ms before.
  for (const int64_t ns : {0, 1}) {
    One field(true);
    field.Reads({{0, "1:58"}, {100, "1:58"}});
    field.Between(560, {"1:51", "1:57"}, ns);
    Equal(
        field.Shown(560, ns), ns ? kNone : Text("1:57"), "Alternatives 460 ms and " + Ns(ns) + " after a confirmation");
  }
  // A value beside the alternatives is the read: the alternatives are not looked at.
  {
    ReadingFilter filter({{"game_clock", true}});
    filter.Push(0, {{"game_clock", "1:58"}}, 0, 0, false);
    filter.Push(100 * kMs, {{"game_clock", "1:58"}}, 0, 0, false);
    filter.Push(200 * kMs, {{"game_clock", "1:56"}}, 0, 0, false, {{"game_clock", {"1:51", "1:57"}}});
    filter.Push(300 * kMs, {{"game_clock", "1:56"}}, 0, 0, false, {{"game_clock", {"1:51", "1:57"}}});
    Equal(filter.Publish(300 * kMs).at("game_clock"), "1:56", "A value beside alternatives");
    // An empty value is none, and then the alternatives count.
    ReadingFilter empty({{"game_clock", true}});
    empty.Push(0, {{"game_clock", "1:58"}}, 0, 0, false);
    empty.Push(100 * kMs, {{"game_clock", "1:58"}}, 0, 0, false);
    empty.Push(200 * kMs, {{"game_clock", kNone}}, 0, 0, false, {{"game_clock", {"1:51", "1:57"}}});
    Equal(empty.Publish(200 * kMs).at("game_clock"), "1:57", "Alternatives beside an empty value");
  }
  // A lone text that does not repeat counts for nothing however often it comes: two plain reads of 1:51 would
  // confirm each other.
  {
    One field(true);
    field.Reads({{0, "1:58"}, {100, "1:58"}});
    field.Between(200, {"1:51"});
    field.Between(300, {"1:51"});
    Equal(field.Shown(300), "1:58", "A lone alternative that does not repeat, read twice");
    Equal(field.Shown(361), kNone, "A lone alternative that does not repeat, 261 ms after the confirmation");
  }
  // A number takes nothing from alternatives, the number its reads confirmed neither. After player 5, the 85 of a
  // tens digit without its middle bar reads 5 or 85: the 5 runs out a second after its last plain read, however
  // long the 85 stands.
  {
    One player(false);
    player.Reads({{0, "5"}, {100, "5"}});
    for (int64_t ms = 200; ms <= 3000; ms += 100)
      player.Between(ms, {"5", "85"});
    Equal(player.Shown(1100), "5", "A number, 1000 ms after its confirmation");
    Equal(player.Shown(1100, 1), kNone, "A number that alternatives repeated");
    Equal(player.Shown(3000), kNone, "A number among its alternatives for three seconds");
    One other(false);
    other.Reads({{0, "7"}, {100, "7"}});
    other.Between(200, {"6", "8"});
    Equal(other.Shown(1100), "7", "A number, 1000 ms after its confirmation");
    Equal(other.Shown(1100, 1), kNone, "A number that alternatives one below and one above it repeated");
  }
  // A clock's alternative with more digits than the confirmed text repeats nothing: its first digit was unlit and
  // has lit as a numeral that shows like 0. 85:23 after 5:23 reads 05:23 or 85:23, and 05:22 or 85:22 a second
  // later.
  {
    One field(true);
    field.Reads({{0, "5:23"}, {100, "5:23"}});
    for (int64_t ms = 200; ms <= 1100; ms += 100)
      field.Between(ms, {"05:23", "85:23"});
    Equal(field.Shown(360), "5:23", "A clock, 260 ms after its confirmation");
    Equal(field.Shown(361), kNone, "A clock that alternatives with a digit more repeated");
    One next(true);
    next.Reads({{0, "5:23"}, {100, "5:23"}});
    next.Between(200, {"05:22", "85:22"});
    Equal(next.Shown(361), kNone, "A clock moved on by alternatives with a digit more");
    // With as many digits or fewer it repeats: 10:00, then 9:59 or 9:53 with the first digit unlit.
    One fewer(true);
    fewer.Reads({{0, "10:00"}, {100, "10:00"}});
    fewer.Between(200, {"9:53", "9:59"});
    Equal(fewer.Shown(200), "9:59", "A clock moved on by alternatives with a digit less");
  }
  // Never in tenths: a clock that stands at 35.1 is not kept by reads left between 35.1 and 35.7, and they end
  // its run of equal reads like reads without a value.
  {
    One field(true);
    field.Reads(Standing("35.1", 300));
    Equal(field.Shown(300), "35.1", "A standing clock in tenths");
    for (const int64_t ms : {316, 332, 348})
      field.Between(ms, {"35.1", "35.7"});
    Equal(field.Shown(800), "35.1", "A standing clock, 500 ms after its last plain read");
    Equal(field.Shown(801), kNone, "A standing clock in tenths kept by alternatives");
    One broken(true);
    Sequence reads;
    for (int i = 0; i < 7; ++i)
      reads.push_back({15 * i, "36.0"});
    broken.Reads(reads);
    broken.Between(100, {"36.0", "36.6"});
    for (int i = 0; i < 7; ++i)
      broken.Read(110 + 15 * i, "36.0");
    Equal(broken.Shown(300), kNone, "14 equal reads around a read with alternatives");
  }
  // Nor against a clock held in tenths: 0:31 or 0:37 after a standing 37.0 counts for nothing.
  {
    One field(true);
    field.Reads(Standing("37.0", 300));
    field.Between(400, {"0:31", "0:37"});
    field.Between(500, {"0:31", "0:37"});
    Equal(field.Shown(500), "37.0", "Whole seconds with alternatives after tenths");
  }
  // A read of a moving board with alternatives counts for the one it repeats when it found the lamps, like a
  // plain read of that value, and for nothing when it did not find them while the board is elsewhere.
  {
    ReadingFilter moving({{"home_penalty_1_clock", true}});
    const char* name = "home_penalty_1_clock";
    moving.Push(0, {{name, "1:58"}}, 0, 0, true);
    moving.Push(100 * kMs, {{name, "1:58"}}, 0, 0, true);
    moving.Push(200 * kMs, {}, 5, 0, true, {{name, {"1:51", "1:57"}}});
    Equal(moving.Publish(200 * kMs).at(name), "1:57", "Alternatives read while the board moves");
    ReadingFilter elsewhere({{"home_penalty_1_clock", true}});
    elsewhere.Push(0, {{name, "1:58"}}, 9, 0, true);
    elsewhere.Push(100 * kMs, {{name, "1:58"}}, 9, 0, true);
    elsewhere.Push(200 * kMs, {}, 0, 0, false, {{name, {"1:51", "1:57"}}});
    Equal(elsewhere.Publish(200 * kMs).at(name), "1:58", "Alternatives read where the board is not");
    Equal(elsewhere.Publish(361 * kMs).at(name), kNone, "Alternatives read where the board is not, later");
  }
  // Each field by its own alternatives, and a name the filter does not have is ignored.
  {
    ReadingFilter filter({{"home_penalty_1_clock", true}, {"away_penalty_1_clock", true}});
    const Values first{{"home_penalty_1_clock", "1:58"}, {"away_penalty_1_clock", "0:42"}};
    filter.Push(0, first, 0, 0, false);
    filter.Push(100 * kMs, first, 0, 0, false);
    filter.Push(
        200 * kMs,
        {},
        0,
        0,
        false,
        {{"home_penalty_1_clock", {"1:51", "1:57"}},
         {"away_penalty_1_clock", {"0:41", "0:47"}},
         {"period", {"1", "7"}}});
    Equal(
        filter.Publish(200 * kMs),
        {{"home_penalty_1_clock", "1:57"}, {"away_penalty_1_clock", "0:41"}},
        "Two fields with alternatives");
  }
}

void CheckUnregisteredReadIsDiscardedWhenTheBoardIsElsewhere() {
  // Never registered: every read counts, whatever offset comes with it.
  ReadingFilter filter({{"home_score", false}});
  filter.Push(0, {{"home_score", "5"}}, 9, 9, false);
  filter.Push(100 * kMs, {{"home_score", "6"}}, 0, 0, false);
  filter.Push(200 * kMs, {{"home_score", "6"}}, -9, 4, false);
  Equal(filter.Publish(200 * kMs).at("home_score"), "6", "Reads of a board that never registered");
  // Nor does that offset say where the read was taken: 9 pixels from the layout's own position, the board is
  // elsewhere for a read that is not registered, whatever offset comes with it.
  ReadingFilter elsewhere({{"home_score", false}});
  elsewhere.Push(0, {{"home_score", "5"}}, 9, 0, true);
  for (const int64_t ms : {100, 200})
    elsewhere.Push(ms * kMs, {{"home_score", "6"}}, 9, 0, false);
  Equal(
      elsewhere.Publish(200 * kMs).at("home_score"),
      "5",
      "Unregistered reads that come with the offset of a board that is elsewhere");

  // Registered within 3 pixels of the layout's own position, or further.
  struct Case {
    int dx, dy;
    bool kept;
  };
  const Case cases[] = {{3, 0, true}, {4, 0, false}, {0, -4, false}, {-3, 3, true}, {-4, 0, false}};
  for (const auto& c : cases) {
    One score(false);
    score.Registered(0, "5", c.dx, c.dy);
    score.Read(100, "6");
    score.Read(200, "6");
    Equal(
        score.Shown(200),
        c.kept ? "6" : "5",
        "Unregistered reads of a board at " + std::to_string(c.dx) + ", " + std::to_string(c.dy));
  }

  // By the newest registered read, however old, until a newer one puts the board near its place.
  {
    One score(false);
    score.Registered(0, "5", 9, 0);
    score.Read(5000, "6");
    score.Read(5100, "6");
    Equal(score.Shown(5100), kNone, "Unregistered reads five seconds after the board was elsewhere");
    score.Registered(5200, "6", 1, 0);
    score.Read(5300, "6");
    Equal(score.Shown(5300), "6", "An unregistered read after the board came back");
  }

  // A registered read that is discarded still says where the board is.
  {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(100, "6", 9, 0);
    score.Read(200, "6");
    score.Read(300, "6");
    Equal(score.Shown(300), kNone, "Unregistered reads after a discarded read put the board elsewhere");
  }

  // A read that is not registered says nothing about where the board is: the registered reads either side of it
  // are compared with each other.
  {
    One score(false);
    score.Registered(0, "5", 9, 0);
    score.Read(100, "6");
    score.Registered(200, "6", 9, 0);
    score.Registered(300, "6", 9, 0);
    Equal(score.Shown(300), "6", "Registered reads either side of an unregistered one");
  }

  // A discarded read counts as a read without a value: 14 reads of a standing clock with one between them are
  // not 14 in a row.
  for (const bool between : {false, true}) {
    One field(true);
    field.Registered(0, "36.0", 9, 0);
    for (int i = 1; i < 14; ++i) {
      if (between && i == 7)
        field.Read(16 * i - 8, "36.0");
      field.Registered(16 * i, "36.0", 9, 0);
    }
    Equal(
        field.Shown(300),
        between ? kNone : Text("36.0"),
        between ? "14 reads around a discarded one" : "14 reads in a row");
  }
}

void CheckTenthsRunOnceThreeValuesAgree() {
  {
    One field(true);
    for (int64_t ms = 10; ms < 800; ms += 20) {
      field.Read(ms, Tenths(20000, ms));
      // The first read stands for 260 ms. The fourth value shows where three ran out.
      const Text expected = ms <= 270 ? Text("19.9") : ms < 310 ? kNone : Text(Tenths(20000, ms));
      Equal(field.Shown(ms), expected, "A running clock at " + std::to_string(ms) + " ms");
    }
    // Between reads the line counts on.
    Equal(field.Shown(897), "19.1", "A running clock 107 ms after its last read");
    Equal(field.Shown(898), "19.1", "A running clock 108 ms after its last read");
    Equal(field.Shown(898, 1), "19.0", "A running clock more than 108 ms after its last read");
  }

  // Two values are not enough.
  Equal(Clock({{0, "10.0"}, {100, "9.9"}, {200, "9.8"}}).Shown(300), kNone, "Two values that ran out");
  Equal(Clock({{0, "10.0"}, {100, "9.9"}, {200, "9.8"}, {300, "9.7"}}).Shown(300), "9.7", "Three values that ran out");

  // Different values: two spells of 10.0 and one of 9.9 that ran out within 40 ms are two.
  Equal(
      Clock({{0, "10.0"}, {10, "10.5"}, {20, "10.0"}, {100, "9.9"}, {120, "9.9"}, {200, "9.8"}}).Shown(300),
      kNone,
      "Two spells of one value and one of another");

  // Nor are more than three too many: the minute read between them only ends the first line.
  const Sequence three(kRunning.begin(), kRunning.begin() + 3);
  const auto again = Clock(three + Sequence{{300, "9.7"}, {310, "9.6"}, {320, "0:09"}, {420, "0:09"}, {430, "9.5"}});
  Equal(again.Shown(430), "9.5", "Four values that ran out");

  // Within 40 ms, and the clock runs through the latest of them, 8 ms on.
  for (const int64_t ns : {0, 1}) {
    const auto field = Clock({{0, "10.0"}, {120, "9.9"}, {240, "9.8", ns}, {300, "9.7"}});
    Equal(field.Shown(300), ns ? kNone : Text("9.7"), "Three values that ran out within 40 ms and " + Ns(ns));
  }
  {
    const auto field = Clock({{0, "10.0"}, {120, "9.9"}, {240, "9.8"}, {300, "9.7"}});
    Equal(field.Shown(348), "9.7", "8 ms after the latest of three values ran out");
    Equal(field.Shown(348, 1), "9.6", "More than 8 ms after the latest of three values ran out");
  }

  // From the reads of the last 700 ms.
  for (const int64_t ns : {0, 1}) {
    const auto field = Clock({{0, "10.0"}, {100, "9.9"}, {200, "9.8"}, {700, "9.3", ns}});
    Equal(field.Shown(700, ns), ns ? kNone : Text("9.3"), "A value that ran out 700 ms and " + Ns(ns) + " ago");
  }
}

void CheckSpellEndsAtItsLastRead() {
  // The last read of 10.0, not the first, agrees with 9.9 and 9.8.
  Equal(
      Clock({{0, "10.0"}, {41, "10.0"}, {141, "9.9"}, {241, "9.8"}, {300, "9.7"}}).Shown(300),
      "9.7",
      "A spell of two reads");
  // A read without a value does not end a spell: 10.0 ran out at 80 ms, where nothing agrees.
  const Sequence late{{80, "10.0"}, {100, "9.9"}, {200, "9.8"}, {300, "9.7"}};
  Equal(Clock(Sequence{{0, "10.0"}} + late).Shown(300), kNone, "A spell that ended late");
  Equal(Clock(Sequence{{0, "10.0"}, {20, nullptr}} + late).Shown(300), kNone, "A spell around a read without a value");
  // Another value does: the spell that ended at 0 ms agrees.
  Equal(Clock(Sequence{{0, "10.0"}, {20, "10.5"}} + late).Shown(300), "9.7", "Two spells around another value");
  // A value that is being read has not run out.
  Equal(Clock({{0, "10.0"}, {100, "9.9"}, {200, "9.8"}, {300, "10.0"}}).Shown(300), kNone, "A value read again");
}

void CheckLateEndIsLeftOut() {
  // Ghosts of 10.0, 9.9 and 9.8 agree on a line that reaches 0.0 at 10,250 ms. 9.7 and 9.6 were read before
  // that line reaches them.
  const Sequence two{{250, "10.0"}, {310, "9.7"}, {350, "9.9"}, {410, "9.6"}, {450, "9.8"}, {510, "9.5"}};
  Equal(Clock(Sequence{{0, nullptr}} + two).Shown(510), kNone, "Ends with two other values below their line");
  // Reads of one other value below the line leave it in.
  const Sequence one{{250, "10.0"}, {310, "9.7"}, {350, "9.9"}, {410, "9.7"}, {450, "9.8"}, {510, "9.7"}};
  Equal(Clock(Sequence{{0, nullptr}} + one).Shown(510), "9.7", "Ends with one other value below their line");
  // A value's own earlier reads are not below its line. 35.9 and 35.8 were read before the clock was set to 36.0
  // and stood, and each ran out again after it started: the two agree on a line 92 ms earlier.
  const Sequence before{{0, "35.9"}, {10, "35.8"}};
  const Sequence after{{316, "35.9"}, {330, "35.8"}, {416, "35.8"}, {420, "35.7"}};
  Equal(Clock(before + Standing("36.0", 308) + after).Shown(430), "35.7", "Two values read before the clock stood");
  // Below the line taken 25 ms later: 9.7 until 433 ms.
  for (const int64_t ns : {0, 1}) {
    const auto field = Clock({{0, nullptr}, {250, "10.0"}, {350, "9.9"}, {433, "9.7", ns}, {450, "9.8"}, {500, "9.6"}});
    Equal(field.Shown(500), ns ? Text("9.7") : kNone, "9.7 read at 433 ms and " + Ns(ns));
  }
}

void CheckEarliestOfEqualSetsIsTheLine() {
  // 10.0, 9.9 and 9.8 ran out within 40 ms, and so did 9.9, 9.8 and 9.7, 30 ms later.
  auto field = Clock({{0, "10.0"}, {100, "9.9"}, {130, "9.9"}, {200, "9.8"}, {240, "9.8"}, {300, "9.7"}, {370, "9.7"}});
  field.Read(380, "9.6");
  Equal(field.Shown(448), "9.6", "The earlier of two lines until it leaves 9.6");
  Equal(field.Shown(448, 1), "9.5", "The earlier of two lines once it has left 9.6");
  // A set of more values is not an equal one. 10.0, 9.9 and 9.8 ran out within 20 ms, and 9.9, 9.8, 9.7 and 9.6
  // within 40 ms, 30 ms later: the four are the line.
  auto four = Clock({{0, "10.0"}, {110, "9.9"}, {220, "9.8"}, {345, "9.7"}, {450, "9.6"}});
  Equal(four.Shown(528, 1), "9.4", "The line of three values once it has left 9.5");
  four.Read(460, "9.5");
  Equal(four.Shown(558), "9.5", "The line of four values until it leaves 9.5");
  Equal(four.Shown(558, 1), "9.4", "The line of four values once it has left 9.5");
}

void CheckLineUpTo25MsEarlierKeepsTheOneInUse() {
  // 59.9 and 59.8 ran out 25 ms before the line from 1:00 says, or 1 ns more.
  for (const int64_t ns : {0, -1}) {
    const auto field = Clock(kFromAMinute + Sequence{{175, "59.9", ns}, {275, "59.8", ns}, {300, "59.7"}});
    Equal(field.Shown(305), ns ? "59.7" : "59.8", "A line 25 ms and " + Ns(-ns) + " earlier");
  }
}

void CheckTwoValuesReplaceALineStartedFromOneOnlyWhenEarlier() {
  // Two values on a line 60 ms later.
  const auto later = Clock(kFromAMinute + Sequence{{260, "59.9"}, {360, "59.8"}, {400, "59.7"}});
  Equal(later.Shown(410), "59.6", "Two values on a later line");
  // A line that two values agreed on is not replaced by two others, whether it was taken up or kept.
  for (const int64_t ns : {-1, 0}) {
    auto field = Clock(kFromAMinute + Sequence{{175, "59.9", ns}, {275, "59.8", ns}, {300, "59.7"}, {400, "59.6"}});
    field.Read(410, "59.5");
    Equal(
        field.Shown(420),
        "59.6",
        std::string("Two more values on an earlier line, the first ") + (ns ? "taken" : "kept"));
  }
  // Two values that agree on exactly its end leave it a line started from one: 59.7 and 59.6, which ran out
  // 50 ms sooner, replace it.
  auto field = Clock(kFromAMinute + Sequence{{200, "59.9"}, {300, "59.8"}, {350, "59.7"}, {450, "59.6"}});
  Equal(field.Shown(460), "59.6", "A line started from one with two values on its end");
  field.Read(460, "59.5");
  Equal(field.Shown(460), "59.5", "Two values on an earlier line than one started from one");
  // A line that three values started is not one started from one: 9.6 and 9.4 agree on an earlier line and do
  // not replace it.
  Equal(
      Clock({{0, nullptr}, {150, "9.9"}, {210, "9.8"}, {310, "9.7"}, {330, "9.6"}, {530, "9.4"}}).Shown(530),
      "9.5",
      "Two values on an earlier line than one three values started");
}

void CheckThreeValuesReplaceTheLineInUse() {
  // Ghosts put the line 60 ms late. 9.7, 9.6 and 9.5 run out earlier.
  auto field = Clock({{60, "10.0"}, {160, "9.9"}, {260, "9.8"}, {270, "9.7"}});
  Equal(field.Shown(270), "9.7", "A late line");
  field.Reads({{300, "9.7"}, {400, "9.6"}, {500, "9.5"}});
  Equal(field.Shown(500), "9.5", "A late line with two values on an earlier one");
  field.Read(510, "9.4");
  Equal(field.Shown(510), "9.4", "A late line with three values on an earlier one");
}

void CheckLaterLineWaitsUntilBothShowTheSameValue() {
  // 59.9, 59.8 and 59.7 ran out 60 ms after the line in use says. At 520 ms that line shows 59.5 and the later
  // one 59.6 again.
  auto field = Clock(kFromAMinute + Sequence{{260, "59.9"}, {360, "59.8"}, {460, "59.7"}, {520, "59.6"}});
  Equal(field.Shown(520), "59.5", "A later line that would put the value back up");
  // The line in use lasts 500 ms from the read that waited.
  Equal(field.Shown(1020), "59.0", "A line 500 ms after a read that waited");
  Equal(field.Shown(1020, 1), kNone, "A line more than 500 ms after a read that waited");
  // At 580 ms both show 59.5, and the later one goes on showing it.
  field.Read(580, "59.5");
  Equal(field.Shown(610), "59.5", "A later line once both show the same value");
  Equal(field.Shown(668), "59.5", "A later line until it leaves 59.5");
  Equal(field.Shown(668, 1), "59.4", "A later line once it has left 59.5");

  // A whole tenth later it is taken at once.
  for (const int64_t ns : {0, 1}) {
    auto later = Clock({{0, "1:00"}, {100, "1:00", ns}, {150, "59.9"}, {300, "59.9"}, {400, "59.8"}, {500, "59.7"}});
    later.Read(510, "59.6");
    Equal(later.Shown(510), ns ? "59.5" : "59.6", "A line 100 ms less " + Ns(ns) + " later");
  }
}

void CheckClockStopsWhenItShowsAValueATenthAfterTheLineLeftIt() {
  const auto field = Clock(kRunning + Sequence{{300, "9.7"}, {408, "9.7"}});
  Equal(field.Shown(408), "9.7", "9.7 a tenth after the line left it");
  Equal(field.Shown(908), "9.7", "A stopped clock 500 ms after its last read");
  Equal(field.Shown(908, 1), kNone, "A stopped clock more than 500 ms after its last read");
  // Not 1 ns sooner.
  Equal(
      Clock(kRunning + Sequence{{300, "9.7"}, {408, "9.7", -1}}).Shown(408, -1),
      "9.6",
      "9.7 less than a tenth after the line left it");
  // In one run of reads: a read without a value between them begins another.
  Equal(
      Clock(kRunning + Sequence{{300, "9.7"}, {350, nullptr}, {408, "9.7"}}).Shown(408),
      "9.6",
      "9.7 a tenth after the line left it, in two runs");
  // That began before the line left: 9.6 at 408 ms, and not 1 ns later.
  for (const int64_t ns : {0, 1}) {
    Equal(
        Clock(kRunning + Sequence{{408, "9.6", ns}, {508, "9.6"}}).Shown(508),
        ns ? "9.5" : "9.6",
        "A run of 9.6 that began at 408 ms and " + Ns(ns));
  }
}

void CheckClockStopsWhen14ReadsInARowAgreeOver200Ms() {
  // Published at 300 ms, after the first read's 260 ms, only by the model.
  Sequence first;
  for (int i = 0; i < 13; ++i)
    first.push_back({15 * i, "36.0"});
  Equal(Clock(first + Sequence{{200, "36.0"}}).Shown(300), "36.0", "14 equal reads over 200 ms");
  Equal(Clock(first + Sequence{{200, "36.0", -1}}).Shown(300), kNone, "14 equal reads over less than 200 ms");
  Sequence thirteen;
  for (int i = 0; i < 13; ++i)
    thirteen.push_back({20 * i, "36.0"});
  Equal(Clock(thirteen).Shown(300), kNone, "13 equal reads over 240 ms");
  // Another value or a read without one among them begins the count again.
  Sequence rest;
  for (int i = 0; i < 7; ++i)
    rest.push_back({110 + 15 * i, "36.0"});
  for (const char* between : {"36.1", static_cast<const char*>(nullptr)}) {
    const auto reads = Sequence(first.begin(), first.begin() + 7) + Sequence{{100, between}} + rest;
    Equal(
        Clock(reads).Shown(300),
        kNone,
        between ? "14 equal reads around another value" : "14 equal reads around a read without a value");
  }

  // A stopped clock stays stopped while its value is read, for 500 ms after each such read.
  auto field = Clock(Standing("36.0", 1000));
  Equal(field.Shown(1000), "36.0", "A clock found stopped");
  Equal(field.Shown(1500), "36.0", "A stopped clock 500 ms after it was found so");
  Equal(field.Shown(1500, 1), kNone, "A stopped clock more than 500 ms after it was found so");
  field.Reads({{1100, nullptr}, {1500, "36.0"}});
  Equal(field.Shown(2000), "36.0", "A stopped clock 500 ms after another read of its value");
  Equal(field.Shown(2000, 1), kNone, "A stopped clock more than 500 ms after another read of its value");
  // Once the model is forgotten, one read of that value does not find the clock stopped.
  Equal(
      Clock(Standing("36.0", 1000) + Sequence{{1100, nullptr}, {1500, "36.0", 1}}).Shown(1500, 1),
      kNone,
      "A read of the value of a stopped clock that was forgotten");

  // 14 reads stop a clock whose line left their value before they began: the clock was set to 20.0.
  auto set = Standing("20.0", 500);
  Equal(Clock(kRunning + set).Shown(500), "20.0", "14 reads of 20.0 while the line shows 9.5");
  set.pop_back();
  Equal(Clock(kRunning + set).Shown(484), "9.5", "13 reads of 20.0 while the line shows 9.5");
}

void CheckValueEndingIn8NeedsALongerRunToStop() {
  // The 8 that becomes a 7 and the 7 that becomes a 6 still look like an 8, so 9.8 goes on being read while the
  // clock runs. The line shows 9.8 until 308 ms.
  const Sequence eight{{0, "10.1"}, {100, "10.0"}, {200, "9.9"}, {210, "9.8"}};
  // A tenth after the line left it, where any other value stops the clock, it runs on.
  Equal(
      Clock(eight + Sequence{{300, "9.8"}, {408, "9.8"}}).Shown(408, 1),
      "9.6",
      "9.8 a tenth after the line left it");
  // Two tenths and 40 ms after, it has stopped; not 1 ns sooner.
  Equal(
      Clock(eight + Sequence{{300, "9.8"}, {408, "9.8"}, {548, "9.8", -1}}).Shown(548, -1),
      "9.5",
      "9.8 less than two tenths and 40 ms after the line left it");
  Equal(
      Clock(eight + Sequence{{300, "9.8"}, {408, "9.8"}, {548, "9.8"}}).Shown(548),
      "9.8",
      "9.8 two tenths and 40 ms after the line left it");
  // Without a line 14 reads have to agree over 440 ms, where 200 ms is enough for another value.
  Sequence first;
  for (int i = 0; i < 13; ++i)
    first.push_back({34 * i, "36.8"});
  Equal(Clock(first + Sequence{{440, "36.8"}}).Shown(500), "36.8", "14 reads of 36.8 over 440 ms");
  Equal(Clock(first + Sequence{{440, "36.8", -1}}).Shown(500), kNone, "14 reads of 36.8 over less than 440 ms");
  Sequence quick;
  for (int i = 0; i < 13; ++i)
    quick.push_back({15 * i, "36.8"});
  Equal(Clock(quick + Sequence{{200, "36.8"}}).Shown(300), kNone, "14 reads of 36.8 over 200 ms");
}

void CheckValuesThatRanOutBeforeAStopStartNoLine() {
  // 10.0, 9.9 and 9.8 still agree on the line the clock left when it stopped at 9.7.
  const auto field = Clock(kRunning + Sequence{{300, "9.7"}, {408, "9.7"}, {420, "9.1"}});
  Equal(field.Shown(420), "9.7", "A stopped clock after a read of another value");
  // Before the newest read that found it stopped: ghosts of 36.3, 36.2 and 36.1 between the reads of a clock that
  // stands at 36.0 agree on a line, and each was followed by a read of 36.0.
  const Sequence ghosts{{1010, "36.3"}, {1020, "36.0"}, {1110, "36.2"}, {1120, "36.0"}, {1210, "36.1"}, {1220, "36.0"}};
  const auto standing = Clock(Standing("36.0", 1000) + ghosts + Sequence{{1230, "36.5"}});
  Equal(standing.Shown(1330), "36.0", "A stopped clock after ghosts that agree on a line");
  // The read that found the clock stopped is not before it: 36.0 ran out there. With 35.9 and 35.8, which ran
  // out 30 ms sooner, it is three values on the line that started from it. The two alone would put the line
  // 30 ms earlier, where it has left 35.8.
  const auto started =
      Clock(Standing("36.0", 1000) + Sequence{{1010, "35.9"}, {1070, "35.9"}, {1170, "35.8"}, {1180, "35.7"}});
  Equal(started.Shown(1180), "35.8", "The value a clock stopped at, with two that ran out sooner");
}

void CheckStoppedClockStartsFromItsLastRead() {
  const auto stopped = Standing("36.0", 1000);
  // One tenth lower: the line through the last read of 36.0 shows 35.9 until 1108 ms.
  {
    const auto field = Clock(stopped + Sequence{{1020, "35.9"}});
    Equal(field.Shown(1020), "35.9", "35.9 after 36.0");
    Equal(field.Shown(1108), "35.9", "35.9 until the line leaves it");
    Equal(field.Shown(1108, 1), "35.8", "35.8 once the line has left 35.9");
  }
  // Two tenths lower: 35.8 had begun by 1050 ms, so the line is the latest that shows it there.
  {
    const auto field = Clock(stopped + Sequence{{1050, "35.8"}});
    Equal(field.Shown(1050), "35.8", "35.8 after 36.0");
    Equal(field.Shown(1149, kMs - 1), "35.8", "35.8 until its line leaves it");
    Equal(field.Shown(1150), "35.7", "35.7 once its line has left 35.8");
  }
  // Not above the line: 36.1, and 35.9 once the line has left it.
  Equal(Clock(stopped + Sequence{{1020, "36.1"}}).Shown(1020), "36.0", "36.1 after 36.0");
  Equal(Clock(stopped + Sequence{{1108, "35.9"}}).Shown(1108), "35.9", "35.9 where the line still shows it");
  Equal(Clock(stopped + Sequence{{1108, "35.9", 1}}).Shown(1108, 1), "36.0", "35.9 where the line has left it");
  // Nor past its end: the line from a clock that stands at 0.1 ends at 1108 ms, and 0.0 is above it 1 ns later.
  Equal(Clock(Standing("0.1", 1000) + Sequence{{1108, "0.0"}}).Shown(1108), "0.0", "0.0 where the line ends");
  Equal(
      Clock(Standing("0.1", 1000) + Sequence{{1108, "0.0", 1}}).Shown(1108, 1), "0.1", "0.0 past the end of the line");
  // Not more than two tenths below it: 35.7 at 1008 ms would have begun over 200 ms too soon.
  Equal(Clock(stopped + Sequence{{1008, "35.7"}}).Shown(1008), "36.0", "35.7 more than two tenths below the line");
  Equal(Clock(stopped + Sequence{{1008, "35.7", 1}}).Shown(1008, 1), "35.7", "35.7 two tenths below the line");
  // From the last read of the value, also after the read that found the clock stopped.
  {
    const auto field = Clock(stopped + Sequence{{1100, "36.0"}, {1120, "35.9"}});
    Equal(field.Shown(1208), "35.9", "35.9 until the line from the last 36.0 leaves it");
    Equal(field.Shown(1208, 1), "35.8", "35.8 once the line from the last 36.0 has left 35.9");
  }
  // Of the value in tenths: a read of 0:05 is not one of a clock that stands at 5.0.
  {
    const auto field = Clock(Standing("5.0", 1000) + Sequence{{1050, "0:05"}, {1060, "4.9"}});
    Equal(field.Shown(1108), "4.9", "4.9 until the line from the last 5.0 leaves it");
    Equal(field.Shown(1108, 1), "4.8", "4.8 once the line from the last 5.0 has left 4.9");
  }
}

void CheckWholeSecondsStartTheTenths() {
  {
    const auto field = Clock(kFromAMinute);
    Equal(field.Shown(150), "59.9", "59.9 after 1:00");
    Equal(field.Shown(208), "59.9", "59.9 until the line from 1:00 leaves it");
    Equal(field.Shown(208, 1), "59.8", "59.8 once the line from 1:00 has left 59.9");
  }
  // From the last read of 1:00.
  {
    const auto field = Clock({{0, "1:00"}, {100, "1:00"}, {200, "1:00"}, {250, "59.9"}});
    Equal(field.Shown(308), "59.9", "59.9 until the line from the last 1:00 leaves it");
    Equal(field.Shown(308, 1), "59.8", "59.8 once the line from the last 1:00 has left 59.9");
  }
  // Only once they are confirmed: a first read is not.
  Equal(Clock({{0, "1:00"}, {50, "59.9"}}).Shown(50), "1:00", "59.9 after one read of 1:00");
  // And read in the last 700 ms.
  for (const int64_t ns : {0, 1}) {
    Equal(
        Clock({{0, "1:00"}, {100, "1:00"}, {800, "59.3", ns}}).Shown(800, ns),
        ns ? kNone : Text("59.3"),
        "59.3 read 700 ms and " + Ns(ns) + " after 1:00");
  }
  // Tenths that start no line leave the minutes their 260 ms.
  const auto field = Clock({{0, "12:35"}, {100, "12:35"}, {150, "45.3"}});
  Equal(field.Shown(360), "12:35", "12:35 260 ms after its confirmation, with 45.3 read since");
  Equal(field.Shown(360, 1), kNone, "12:35 more than 260 ms after its confirmation, with 45.3 read since");
  // A value confirmed in tenths is not whole seconds: after a clock that stood at 36.0, one read of 0:36 gives
  // 35.9 nothing to start from.
  Equal(
      Clock(Standing("36.0", 1000) + Sequence{{1600, "0:36"}, {1650, "35.9"}}).Shown(1650),
      kNone,
      "35.9 after 0:36 read once, the clock having stood at 36.0");
}

void CheckReadOfTheValueTheLineShowsKeepsIt() {
  // The model is forgotten 500 ms after the read that started it, and the clock is then unknown.
  {
    const auto field = Clock(kFromAMinute);
    Equal(field.Shown(650), "59.4", "A line 500 ms after it was started");
    Equal(field.Shown(650, 1), kNone, "A line more than 500 ms after it was started");
  }
  // A read of what the line shows keeps it another 500 ms.
  {
    const auto field = Clock(kFromAMinute + Sequence{{600, "59.5"}});
    Equal(field.Shown(1100), "59.0", "A line 500 ms after a read of what it shows");
    Equal(field.Shown(1100, 1), kNone, "A line more than 500 ms after a read of what it shows");
  }
  // A read of another value does not, and its own value is not published in its place.
  {
    const auto field = Clock(kFromAMinute + Sequence{{600, "59.6"}});
    Equal(field.Shown(650), "59.4", "A line 500 ms after it was started, with another value read since");
    Equal(field.Shown(650, 1), kNone, "A line more than 500 ms after it was started, with another value read since");
  }
  // Three values that still agree keep it too.
  auto field = Clock(kRunning);
  Equal(field.Shown(710), "9.2", "A line 500 ms after three values agreed on it");
  Equal(field.Shown(710, 1), kNone, "A line more than 500 ms after three values agreed on it");
  field.Read(700, "9.3");
  Equal(field.Shown(1200), "8.8", "A line 500 ms after three values agreed on it again");
  Equal(field.Shown(1200, 1), kNone, "A line more than 500 ms after three values agreed on it again");
}

void CheckZeroIsPublishedOnlyWhileItIsRead() {
  const Sequence ending{{0, "0.4"}, {100, "0.3"}, {200, "0.2"}, {210, "0.1"}};
  // The line reaches its last tenth at 308 ms. 0.1 is still what is read.
  auto field = Clock(ending);
  Equal(field.Shown(308), "0.1", "0.1 until the line leaves it");
  Equal(field.Shown(308, 1), kNone, "A line in its last tenth while 0.1 is read");
  field.Read(320, "0.0");
  Equal(field.Shown(320), "0.0", "A line in its last tenth while 0.0 is read");
  // Past the end of the line too.
  Equal(field.Shown(820), "0.0", "A line past its end while 0.0 is read");
  Equal(field.Shown(820, 1), kNone, "A line past its end more than 500 ms after the read of 0.0");
  // Not after a read without a value, nor after a read of another one.
  Equal(Clock(ending + Sequence{{320, "0.0"}, {330, nullptr}}).Shown(330), kNone, "0.0 and then no value");
  Equal(Clock(ending + Sequence{{320, "0.0"}, {330, "0.1"}}).Shown(330), kNone, "0.0 and then 0.1");
  // Nor is an older value published in its place: the first read, of 0.1, is 256 ms old here, within the 260 ms
  // a first read is published for.
  auto first = Clock(Standing("0.1", 208) + Sequence{{250, "0.0"}});
  Equal(first.Shown(256), "0.0", "A line in its last tenth while 0.0 is read, 256 ms after a first read of 0.1");
  first.Miss(255);
  Equal(first.Shown(256), kNone, "0.0 and then no value, 256 ms after a first read of 0.1");
  // A read of zero past the end is what the line shows, and keeps it.
  const auto past = Clock(Standing("0.2", 1000) + Sequence{{1020, "0.1"}, {1250, "0.0"}});
  Equal(past.Shown(1750), "0.0", "A line 500 ms after a read of 0.0 past its end");
  Equal(past.Shown(1750, 1), kNone, "A line more than 500 ms after a read of 0.0 past its end");
  // A clock that stopped at zero shows it.
  Equal(Clock(Standing("0.0", 1000)).Shown(1000), "0.0", "A clock stopped at 0.0");
}

void CheckZeroIsReadHoweverTheBoardSpellsIt() {
  // A board that lights a leading zero shows 00.4 down to 00.0. Zero is what is read there, and the clock is
  // published in the filter's own text.
  auto field = Clock(Sequence{{0, "00.4"}, {100, "00.3"}, {200, "00.2"}, {210, "00.1"}});
  Equal(field.Shown(308), "0.1", "00.1 until the line leaves it");
  Equal(field.Shown(308, 1), kNone, "A line in its last tenth while 00.1 is read");
  field.Read(320, "00.0");
  Equal(field.Shown(320), "0.0", "A line in its last tenth while 00.0 is read");
  Equal(field.Shown(820), "0.0", "A line past its end while 00.0 is read");
  // Zero in minutes and seconds is not what a clock in tenths shows: one read of 0:00 where the line ends
  // publishes nothing.
  const Sequence ending{{0, "0.4"}, {100, "0.3"}, {200, "0.2"}, {210, "0.1"}};
  Equal(Clock(ending + Sequence{{320, "0:00"}}).Shown(320), kNone, "0:00 where the line ends");
  // Such a board read at every frame of a 59.94 fps recording, from 01.9 down to 00.0, where it stands. The first
  // read is published as the board spells it, for 260 ms. Once the line gives a value, every frame publishes what
  // the board shows, and 0.0 from the first read of 00.0.
  One board(true);
  for (int frame = 0; frame < 200; ++frame) {
    const int64_t time = frame * int64_t{16683333};
    const int tenths = std::max(0, 19 - frame / 6);
    const auto shown = std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
    board.filter.Push(time, {{board.name, "0" + shown}}, 0, 0, false);
    const Text expected = frame < 16 ? Text("01.9") : frame < 18 ? kNone : Text(shown);
    Equal(board.filter.Publish(time).at(board.name), expected, "A lit leading zero at frame " + std::to_string(frame));
  }
}

void CheckWholeSecondsEndTheTenths() {
  // The next period. One read of 20:00 is not the display yet.
  auto field = Clock(Standing("0.0", 1000) + Sequence{{1050, "20:00"}});
  Equal(field.Shown(1050), "0.0", "The first read of 20:00");
  field.Read(1150, "20:00");
  Equal(field.Shown(1150), "20:00", "The second read of 20:00");
}

void CheckPublishingChangesNothing() {
  const auto reads =
      kRunning + Sequence{{300, "9.7"}, {408, "9.7"}, {430, "9.6"}, {530, "9.5"}, {630, "9.4"}, {640, "9.3"}};
  One asked(true), quiet(true);
  std::vector<std::pair<int64_t, int64_t>> times;
  for (int64_t ms = 0; ms < 1400; ms += 7)
    for (const int64_t ns : {0, 1})
      times.emplace_back(ms, ns);
  for (const auto& read : reads) {
    asked.Read(read.ms, read.text);
    quiet.Read(read.ms, read.text);
    // Later times first: what a later time gives leaves an earlier one as it was.
    for (auto at = times.rbegin(); at != times.rend(); ++at)
      asked.Shown(at->first, at->second);
  }
  for (const auto& [ms, ns] : times) {
    const auto at = "at " + std::to_string(ms) + " ms and " + Ns(ns);
    Equal(asked.Shown(ms, ns), quiet.Shown(ms, ns), "A filter that was asked before, " + at);
    Equal(asked.Shown(ms, ns), asked.Shown(ms, ns), "A filter asked twice, " + at);
  }
  Equal(quiet.Shown(640), "9.3", "The last read");
  Equal(quiet.Shown(1140), "8.8", "500 ms after the last read");
  Equal(quiet.Shown(1141), kNone, "501 ms after the last read");
  // A value that has run out at one time is still published at an earlier one: a first read, a number and a
  // clock in whole seconds.
  struct Held {
    One field;
    const char* text;
    int64_t last_ms;
  };
  const Held held[] = {
      {Number({{0, "5"}}), "5", 260},
      {Number({{0, "5"}, {100, "5"}}), "5", 1100},
      {Clock({{0, "12:34"}}), "12:34", 260},
      {Clock({{0, "12:34"}, {100, "12:34"}}), "12:34", 360},
  };
  for (const auto& [field, text, last_ms] : held) {
    const auto what = std::string(text) + " held until " + std::to_string(last_ms) + " ms";
    Equal(field.Shown(last_ms, 1), kNone, what + ", 1 ns later");
    Equal(field.Shown(last_ms), text, what + ", asked after it ran out");
    Equal(field.Shown(100), text, what + ", asked at 100 ms after it ran out");
  }
}

void CheckResetForgetsEverything() {
  ReadingFilter filter({{"home_score", false}, {"game_clock", true}});
  filter.Push(0, {{"home_score", "7"}, {"game_clock", "0:30"}}, 9, 9, true);
  Equal(filter.Publish(10 * kMs), {{"home_score", "7"}, {"game_clock", "0:30"}}, "Before a reset");
  filter.Reset();
  Equal(filter.Publish(10 * kMs), {{"home_score", kNone}, {"game_clock", kNone}}, "After a reset");
  Check(filter.Wants(10 * kMs), "A reset filter wants the next frame");
  // The next read is the first again, wherever the board is, and its own schedule starts.
  filter.Push(20 * kMs, {}, 0, 0, true);
  Check(!filter.Wants(30 * kMs), "A reset kept the last minute");
  Check(filter.Wants(120 * kMs), "A reset kept the read times");
  // The 7 read before the reset confirms nothing.
  filter.Push(120 * kMs, {{"home_score", "7"}}, 0, 0, true);
  Equal(filter.Publish(120 * kMs).at("home_score"), kNone, "A value read before a reset and after it");

  filter.Reset();
  filter.Push(130 * kMs, {{"home_score", "4"}, {"game_clock", "5:00"}}, -9, 0, true);
  Equal(filter.Publish(130 * kMs), {{"home_score", "4"}, {"game_clock", "5:00"}}, "The first read after a reset");

  // Where the board was is forgotten: reads that are not registered count again.
  One score(false);
  score.Registered(0, "5", 9, 0);
  score.filter.Reset();
  score.Reads({{100, "5"}, {200, "6"}, {300, "6"}});
  Equal(score.Shown(300), "6", "Unregistered reads after a reset");

  // So are a stopped clock and its value: 35.9 starts nothing, and 36.0 is a first read.
  auto stopped = Clock(Standing("36.0", 1000));
  stopped.filter.Reset();
  stopped.Reads({{1010, nullptr}, {1020, "35.9"}});
  Equal(stopped.Shown(1020), kNone, "35.9 after a clock that stopped before a reset");
  auto first = Clock(Standing("36.0", 1000));
  first.filter.Reset();
  first.Read(1016, "36.0");
  Equal(first.Shown(1276), "36.0", "36.0 260 ms after a reset");
  Equal(first.Shown(1276, 1), kNone, "36.0 more than 260 ms after a reset");
  // And the line a clock ran on.
  auto running = Clock(kRunning);
  running.filter.Reset();
  running.Reads({{220, nullptr}, {230, "9.7"}});
  Equal(running.Shown(230), kNone, "9.7 after a clock that ran before a reset");
  // A stop before the reset hides nothing that runs out after it, at earlier times either.
  auto earlier = Clock(Standing("36.0", 1000));
  earlier.filter.Reset();
  earlier.Reads(kRunning);
  Equal(earlier.Shown(210), "9.7", "A clock that runs after a reset, before the time it had stopped at");
}

void CheckFieldAbsentFromARead() {
  ReadingFilter filter({{"home_score", false}, {"away_score", false}});
  filter.Push(0, {{"home_score", "5"}, {"away_score", "1"}}, 0, 0, false);
  filter.Push(100 * kMs, {{"away_score", "1"}}, 0, 0, false);
  filter.Push(200 * kMs, {{"home_score", kNone}, {"away_score", "1"}, {"period", "2"}}, 0, 0, false);
  // The reads without it leave the value its hold, and a name the filter does not have is ignored.
  Equal(
      filter.Publish(200 * kMs), {{"home_score", "5"}, {"away_score", "1"}}, "After two reads without the home score");
  Equal(filter.Publish(260 * kMs), {{"home_score", "5"}, {"away_score", "1"}}, "260 ms after its only read");
  Equal(
      filter.Publish(260 * kMs + 1),
      {{"home_score", kNone}, {"away_score", "1"}},
      "More than 260 ms after its only read");
  Equal(filter.Publish(1200 * kMs), {{"home_score", kNone}, {"away_score", "1"}}, "1,000 ms after a confirmation");
  Equal(filter.Publish(1200 * kMs + 1), {{"home_score", kNone}, {"away_score", kNone}}, "After both holds");

  // The equal reads either side of a missing one confirm each other.
  Equal(
      Number({{0, "5"}, {100, "6"}, {200, nullptr}, {300, "6"}}).Shown(300),
      "6",
      "Equal reads either side of a missing one");
}

void CheckReadsAre100MsApart() {
  One score(false);
  const auto wants = [&](int64_t ms, int64_t ns = 0) { return score.filter.Wants(ms * kMs + ns); };
  Check(wants(0) && wants(123, 456789), "A filter with no read wants every frame");
  score.Read(1030, "5");
  Check(!wants(1030) && !wants(1130, -1) && wants(1130), "Expected the next read 100 ms after the first");
  // The times stay multiples of 100 ms from the first read, whenever the frames come.
  score.Read(1130, "5", 100000);
  Check(!wants(1230, -1) && wants(1230), "A late frame moved the read times");
  score.Read(1480, "5");
  Check(!wants(1530, -1) && wants(1530), "A read after a gap is followed at the next multiple");
  score.Read(1530, "5");
  Check(!wants(1630, -1), "A read on a multiple is followed 100 ms later");
  // A read the filter did not want, for an observation that was due, moves nothing.
  score.Read(1550, "5");
  Check(!wants(1630, -1) && wants(1630), "An extra read moved the read times");
  // Nor does a read at an earlier time.
  score.Read(1300, "5");
  Check(!wants(1630, -1) && wants(1630), "A read at an earlier time moved the read times");
}

void CheckEveryFrameIsReadInTheLastMinute() {
  const std::pair<const char*, bool> cases[] = {
      {"1:02", false},
      {"1:01", true},
      {"0:00", true},
      {"99.9", true},
      {"0.0", true},
  };
  for (const auto& [text, every] : cases) {
    ReadingFilter filter({{"game_clock", true}});
    filter.Push(0, {{"game_clock", text}}, 0, 0, false);
    Check(filter.Wants(1) == every, std::string("Wrong read times with the game clock at ") + text);
  }

  // For two seconds after the game clock last read so.
  ReadingFilter unread({{"game_clock", true}});
  unread.Push(0, {{"game_clock", "1:01"}}, 0, 0, false);
  unread.Push(2000 * kMs, {}, 0, 0, false);
  Check(unread.Wants(2000 * kMs) && !unread.Wants(2000 * kMs + 1), "Expected the last minute to be kept two seconds");

  // Until it reads above 1:01.
  ReadingFilter next_period({{"game_clock", true}});
  next_period.Push(0, {{"game_clock", "0.0"}}, 0, 0, false);
  next_period.Push(50 * kMs, {{"game_clock", "20:00"}}, 0, 0, false);
  Check(!next_period.Wants(60 * kMs), "A game clock at 20:00 is not in its last minute");

  // Not by a read that was discarded, nor by another clock.
  ReadingFilter moved({{"game_clock", true}});
  moved.Push(0, {{"game_clock", "5:00"}}, 0, 0, true);
  moved.Push(50 * kMs, {{"game_clock", "0:30"}}, 9, 0, true);
  Check(!moved.Wants(60 * kMs), "A read of a moving board set the last minute");
  // By a read of the moving board when it repeats the game clock: 1:01 follows the confirmed 1:02.
  ReadingFilter repeated({{"game_clock", true}});
  repeated.Push(0, {{"game_clock", "1:02"}}, 0, 0, true);
  repeated.Push(100 * kMs, {{"game_clock", "1:02"}}, 0, 0, true);
  repeated.Push(150 * kMs, {{"game_clock", "1:01"}}, 9, 0, true);
  Check(
      repeated.Wants(160 * kMs), "A read of a moving board that continued the game clock did not set the last minute");
  ReadingFilter elsewhere({{"game_clock", true}});
  elsewhere.Push(0, {{"game_clock", "5:00"}}, 9, 0, true);
  elsewhere.Push(50 * kMs, {{"game_clock", "0:30"}}, 0, 0, false);
  Check(!elsewhere.Wants(60 * kMs), "An unregistered read of a board that is elsewhere set the last minute");
  ReadingFilter penalty({{"game_clock", true}, {"home_penalty_1_clock", true}});
  penalty.Push(0, {{"game_clock", "5:00"}, {"home_penalty_1_clock", "0:30"}}, 0, 0, false);
  Check(!penalty.Wants(60 * kMs), "A penalty clock set the last minute");
}

void CheckTextThatIsNotAClockIsNoRead() {
  for (const char* text :
       {"", "5", "1:2:3", "1.2.3", "a:bc", ":30", "5.", "12345:00", "1:23456", "-1:30", " 5:30", "5:30\n"}) {
    One field(true);
    field.Read(0, "12:34");
    field.Read(100, text);
    field.Read(200, text);
    const auto what = std::string("A clock reading \"") + text + "\"";
    Equal(field.Shown(200), "12:34", what);
    Equal(field.Shown(261), kNone, what);
    // Nor does it put the reader in the last minute.
    Check(!field.filter.Wants(250 * kMs), what + " set the last minute");
  }
  One field(true);
  field.Read(0, "9999:9999");
  Equal(field.Shown(0), "9999:9999", "A clock of four digits each side");
  // Among the reads of a standing clock it ends their run like a read without a value.
  Sequence reads;
  for (int i = 0; i < 7; ++i)
    reads.push_back({15 * i, "36.0"});
  reads.push_back({100, "36"});
  for (int i = 0; i < 7; ++i)
    reads.push_back({110 + 15 * i, "36.0"});
  Equal(Clock(reads).Shown(300), kNone, "14 equal reads around text that is not a clock");
}

void CheckReadsAtOneTimeDoNotGrowTheWindow() {
  // A field keeps 512 reads. The 6 at 1000 ms confirms the one at 1150 ms unless 511 others came between.
  for (const int others : {510, 511}) {
    One score(false);
    score.Miss(0);
    score.Read(1000, "6");
    for (int i = 0; i < others; ++i)
      score.Read(1100, "7");
    score.Read(1150, "6");
    Equal(
        score.Shown(1150),
        others == 510 ? Text("6") : kNone,
        "A read " + std::to_string(others) + " reads after its equal");
  }

  // The filter keeps 512 registered offsets. The one at 1000 ms, 9 pixels from the others, makes every read up
  // to 1120 ms one of a moving board unless 512 others came between.
  for (const int others : {511, 512}) {
    One score(false);
    score.Registered(0, "5", 0, 0);
    score.Registered(1000, "5", 0, 0);
    for (int i = 0; i < others; ++i)
      score.Registered(1100, "7", 9, 0);
    score.Registered(1105, "7", 9, 0);
    score.Registered(1205, "7", 9, 0);
    Equal(
        score.Shown(1205),
        others == 512 ? Text("7") : kNone,
        "A read " + std::to_string(others) + " registered reads after the board moved");
  }
}

void CheckTimesAtEitherEndOf64Bits() {
  // A clock that runs, stops and starts again reads the same wherever its times begin.
  const auto reads =
      kRunning + Sequence{{300, "9.7"}, {408, "9.7"}, {430, "9.6"}, {530, "9.5"}, {630, "9.4"}, {640, "9.3"}};
  const auto shown = [&](int64_t origin) {
    const auto field = Clock(reads, origin);
    std::vector<Text> result;
    for (int64_t ms = 0; ms < 1200; ms += 7)
      result.push_back(field.Shown(ms));
    return result;
  };
  const auto expected = shown(0);
  Check(
      expected.front() == "10.0" && expected[1] == "10.0" && expected[2] == "10.0" && !expected.back() &&
          !expected[expected.size() - 2] && !expected[expected.size() - 3],
      "Expected 10.0 at first and nothing at last");
  for (const int64_t origin : {kInt64Max - 1200 * kMs, kInt64Min})
    Check(shown(origin) == expected, "A clock read differently from " + std::to_string(origin));

  // A line that ends past the top of them: the clock stood at 36.0 until 36,008 ms before it.
  const auto field = Clock(Standing("36.0", 1000) + Sequence{{1020, "35.9"}}, kInt64Max - 37008 * kMs);
  Equal(field.Shown(1108), "35.9", "35.9 until a line past the top leaves it");
  Equal(field.Shown(1108, 1), "35.8", "35.8 once a line past the top has left 35.9");
  Equal(field.Shown(1520), "35.4", "A line past the top 500 ms after it was started");
  Equal(field.Shown(1520, 1), kNone, "A line past the top more than 500 ms after it was started");

  // The next read is 100 ms after the first, also when that is past the top.
  One low(false, kInt64Min);
  low.Read(0, "5");
  Check(
      !low.filter.Wants(kInt64Min + 100 * kMs - 1) && low.filter.Wants(kInt64Min + 100 * kMs),
      "Expected the next read 100 ms after the lowest time");
  One high(false, kInt64Max - 50 * kMs);
  high.Read(0, "5");
  Check(!high.filter.Wants(kInt64Max), "Wanted a frame before the next read, which is past the top");
}

struct Case {
  const char* name;
  void (*run)();
};
const Case kCases[] = {
    {"FirstReadIsPublishedAsRead", CheckFirstReadIsPublishedAsRead},
    {"GhostBetweenTwoValuesIsNeverPublished", CheckGhostBetweenTwoValuesIsNeverPublished},
    {"NumberIsConfirmedByAnEqualRead95To260MsEarlier", CheckNumberIsConfirmedByAnEqualRead95To260MsEarlier},
    {"NumberIsPublished1000MsAfterItsNewestConfirmation", CheckNumberIsPublished1000MsAfterItsNewestConfirmation},
    {"WholeSecondsAreConfirmedByTheSameValueOrOneSecondMore",
     CheckWholeSecondsAreConfirmedByTheSameValueOrOneSecondMore},
    {"ReadOfAMovingBoardCountsOnlyForWhatItRepeats", CheckReadOfAMovingBoardCountsOnlyForWhatItRepeats},
    {"ReadWithAlternativesCountsOnlyForWhatItRepeats", CheckReadWithAlternativesCountsOnlyForWhatItRepeats},
    {"UnregisteredReadIsDiscardedWhenTheBoardIsElsewhere", CheckUnregisteredReadIsDiscardedWhenTheBoardIsElsewhere},
    {"TenthsRunOnceThreeValuesAgree", CheckTenthsRunOnceThreeValuesAgree},
    {"SpellEndsAtItsLastRead", CheckSpellEndsAtItsLastRead},
    {"LateEndIsLeftOut", CheckLateEndIsLeftOut},
    {"EarliestOfEqualSetsIsTheLine", CheckEarliestOfEqualSetsIsTheLine},
    {"LineUpTo25MsEarlierKeepsTheOneInUse", CheckLineUpTo25MsEarlierKeepsTheOneInUse},
    {"TwoValuesReplaceALineStartedFromOneOnlyWhenEarlier", CheckTwoValuesReplaceALineStartedFromOneOnlyWhenEarlier},
    {"ThreeValuesReplaceTheLineInUse", CheckThreeValuesReplaceTheLineInUse},
    {"LaterLineWaitsUntilBothShowTheSameValue", CheckLaterLineWaitsUntilBothShowTheSameValue},
    {"ClockStopsWhenItShowsAValueATenthAfterTheLineLeftIt", CheckClockStopsWhenItShowsAValueATenthAfterTheLineLeftIt},
    {"ClockStopsWhen14ReadsInARowAgreeOver200Ms", CheckClockStopsWhen14ReadsInARowAgreeOver200Ms},
    {"ValueEndingIn8NeedsALongerRunToStop", CheckValueEndingIn8NeedsALongerRunToStop},
    {"ValuesThatRanOutBeforeAStopStartNoLine", CheckValuesThatRanOutBeforeAStopStartNoLine},
    {"StoppedClockStartsFromItsLastRead", CheckStoppedClockStartsFromItsLastRead},
    {"WholeSecondsStartTheTenths", CheckWholeSecondsStartTheTenths},
    {"ReadOfTheValueTheLineShowsKeepsIt", CheckReadOfTheValueTheLineShowsKeepsIt},
    {"ZeroIsPublishedOnlyWhileItIsRead", CheckZeroIsPublishedOnlyWhileItIsRead},
    {"ZeroIsReadHoweverTheBoardSpellsIt", CheckZeroIsReadHoweverTheBoardSpellsIt},
    {"WholeSecondsEndTheTenths", CheckWholeSecondsEndTheTenths},
    {"PublishingChangesNothing", CheckPublishingChangesNothing},
    {"ResetForgetsEverything", CheckResetForgetsEverything},
    {"FieldAbsentFromARead", CheckFieldAbsentFromARead},
    {"ReadsAre100MsApart", CheckReadsAre100MsApart},
    {"EveryFrameIsReadInTheLastMinute", CheckEveryFrameIsReadInTheLastMinute},
    {"TextThatIsNotAClockIsNoRead", CheckTextThatIsNotAClockIsNoRead},
    {"ReadsAtOneTimeDoNotGrowTheWindow", CheckReadsAtOneTimeDoNotGrowTheWindow},
    {"TimesAtEitherEndOf64Bits", CheckTimesAtEitherEndOf64Bits},
};
} // namespace

// Runs every case and names each that fails.
int main(int argc, char** argv) {
  int failed = 0;
  const auto failure = [&](const std::string& name, const std::exception& error) {
    std::cerr << "FAILED " << name << ": " << error.what() << "\n";
    ++failed;
  };
  std::vector<std::string> names;
  for (int i = 1; i < argc; ++i) {
    const std::string path = argv[i];
    names.push_back(path.substr(path.find_last_of('/') + 1));
  }
  std::sort(names.begin(), names.end());
  if (names != kVectorNames)
    failure("RecordedReads", std::runtime_error("Expected the 18 recorded sequences as arguments"));
  for (int i = 1; i < argc; ++i) {
    try {
      ReplayRecordedReads(argv[i]);
    } catch (const std::exception& error) {
      failure("RecordedReads", error);
    }
  }
  for (const auto& test : kCases) {
    try {
      test.run();
    } catch (const std::exception& error) {
      failure(test.name, error);
    }
  }
  return failed ? 1 : 0;
}
