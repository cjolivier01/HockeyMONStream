// Reads timelines of a scripted board and checks what is derived from each: where a goal is anchored, what is not a
// goal, which rows are penalties, and where a period and its play begin and end.
#include "hstream/src/libs/scoreboard/GameTimeline.h"

#include <unistd.h>

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/runtime_worker/Json.h"
#include "yaml-cpp/yaml.h"

namespace {
using hm::runtime_worker::Json;
using namespace hm::scoreboard;
constexpr int64_t kSecond = 1'000'000'000;

void Check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
template <typename T>
std::string Show(const T& value) {
  std::ostringstream text;
  text << value;
  return text.str();
}
template <typename T>
std::string Show(const std::optional<T>& value) {
  return value ? Show(*value) : "nothing";
}
std::string Show(const std::vector<std::string>& values) {
  std::string text;
  for (const auto& value : values)
    text += (text.empty() ? "" : ", ") + value;
  return "[" + text + "]";
}
template <typename A, typename B>
void Equal(const A& actual, const B& expected, const std::string& what) {
  if (!(actual == expected))
    throw std::runtime_error(what + ": " + Show(actual) + ", expected " + Show(expected));
}

// The baseline's times.
GameEventSettings Settings() {
  GameEventSettings settings{};
  settings.confirm_ns = 5 * kSecond;
  settings.correction_ns = 20 * kSecond;
  settings.standing_ns = 5 * kSecond / 2;
  settings.gap_ns = 10 * kSecond;
  settings.lead_ns = 5 * kSecond;
  settings.stop_age_ns = 90 * kSecond;
  settings.clock_slack_ms = 1500;
  settings.penalty_slack_ms = 3000;
  settings.penalty_unread_ns = 60 * kSecond;
  settings.penalty_memory_ns = 600 * kSecond;
  settings.shortest_period_ms = 60'000;
  settings.board_reset_ns = 120 * kSecond;
  settings.misread_ns = 120 * kSecond;
  settings.period_named_ns = 30 * kSecond;
  settings.timeout_ns = 180 * kSecond;
  return settings;
}

// A board read once a second. Clocks count down while the game clock runs.
struct Board {
  std::map<std::string, std::optional<int64_t>> fields;
  std::string text;
  int64_t second = 0;
  bool running = false;
  int every = 1;

  void Emit() {
    Json record, values;
    record.Set("schema", kReadingSchema);
    record.Set("layout", "test");
    record.Set("time_ns", second * kSecond);
    for (const auto& [name, value] : fields) {
      if (!value) {
        values.Null(name.c_str());
      } else if (name.size() > 6 && name.compare(name.size() - 6, 6, "_clock") == 0) {
        Json clock;
        clock.Set("display", ClockText(*value));
        clock.Set("milliseconds", *value);
        values.Set(name.c_str(), clock);
      } else {
        values.Set(name.c_str(), *value);
      }
    }
    record.Set("fields", values);
    text += record.Dump() + "\n";
  }
  // The next `seconds` readings.
  void Run(int seconds) {
    for (int i = 0; i < seconds; ++i) {
      ++second;
      if (running) {
        for (auto& [name, value] : fields) {
          const bool clock = name.size() > 6 && name.compare(name.size() - 6, 6, "_clock") == 0;
          if (clock && value && *value > 0)
            *value = std::max<int64_t>(0, *value - 1000);
        }
        // A penalty that ran out leaves its row dark.
        for (auto& [name, value] : fields) {
          if (name.find("_penalty_") != std::string::npos && value && *value == 0)
            value.reset();
        }
        if (fields["game_clock"] == 0)
          running = false;
      }
      if (second % every == 0)
        Emit();
    }
  }
  // Seconds pass with nothing read.
  void Unread(int seconds) {
    const int saved = every;
    every = 1 << 30;
    Run(seconds);
    every = saved;
  }
  GameEvents Events(const GameEventSettings& settings = Settings()) const {
    auto timeline = ParseTimeline(text);
    Check(timeline.ok(), timeline.status().ToString());
    auto events = DeriveGameEvents(*timeline, settings);
    Check(events.ok(), events.status().ToString());
    return *events;
  }
};
Board Game(int64_t clock_ms = 900'000) {
  Board board;
  board.fields = {{"home_score", 0}, {"away_score", 0}, {"period", 1}, {"game_clock", clock_ms}};
  board.Emit();
  return board;
}
std::vector<GameEvent> Of(const GameEvents& events, const std::string& kind) {
  std::vector<GameEvent> result;
  for (const auto& event : events.events)
    if (event.kind == kind)
      result.push_back(event);
  return result;
}

void ReadsTimelines() {
  const std::string header = R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"game","start_time_ms":600000})";
  const auto reading = [](int64_t ns, const std::string& fields) {
    return R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":)" + std::to_string(ns) +
        R"(,"fields":)" + fields + "}";
  };
  const auto timeline = ParseTimeline(
      header + "\n" + reading(2 * kSecond, R"({"home_score":1})") + "\n\n" +
      reading(kSecond, R"({"home_score":null,"game_clock":{"display":"7:43","milliseconds":463000}})") + "\n" +
      reading(2 * kSecond, R"({"home_score":2})") + "\n");
  Check(timeline.ok(), timeline.status().ToString());
  Check(timeline->header.has_value(), "header");
  Equal(timeline->header->game_id, "game", "game");
  Equal(timeline->header->start_time_ms, 600000, "start");
  Equal(timeline->layout, "test", "layout");
  Equal(timeline->readings.size(), size_t(2), "readings of one time are one reading");
  Equal(timeline->readings[0].time_ns, kSecond, "ordered by time");
  Equal(timeline->readings[0].fields.at("home_score"), std::optional<int64_t>(), "a field without a value");
  Equal(timeline->readings[0].fields.at("game_clock"), std::optional<int64_t>(463000), "a clock in milliseconds");
  Equal(timeline->readings[1].fields.at("home_score"), std::optional<int64_t>(2), "the later line of a time stands");

  const auto plain = ParseTimeline(reading(0, "{}") + "\n");
  Check(plain.ok() && !plain->header, "the offline reader's lines are a timeline without a header");
  // Numbers a JSON reader keeps exactly, and no more fields than a layout can have.
  const std::string most = std::to_string(kMaximumTimelineNumber), more = std::to_string(kMaximumTimelineNumber + 1);
  Check(ParseTimeline(reading(kMaximumTimelineNumber, R"({"home_score":)" + most + "}")).ok(), "the largest numbers");
  std::string fields = "{";
  for (size_t i = 0; i < kMaximumReadingFields + 1; ++i)
    fields += (i ? "," : "") + std::string("\"f") + std::to_string(i) + "\":1";
  fields += "}";
  for (const std::string& text :
       {std::string(R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":)") + more +
            R"(,"fields":{}})",
        reading(0, R"({"home_score":)" + more + "}"),
        reading(0, R"({"game_clock":{"display":"x","milliseconds":)" + more + "}}"),
        reading(0, fields)}) {
    const auto refused = ParseTimeline(text);
    Check(
        !refused.ok() && refused.status().message().find("line") != std::string::npos,
        "refuses: " + text.substr(0, 90));
  }
  for (const std::string& text :
       {header + "\n" + header,
        reading(0, "{}") + "\n" + header,
        std::string(R"({"schema":"other"})"),
        std::string("not json"),
        reading(0, R"({"home_score":"1"})"),
        reading(0, R"({"home_score":-1})"),
        reading(-1, "{}"),
        reading(0, "{}") + "\n" +
            R"({"schema":"hstream-scoreboard-reading-v1","layout":"other","time_ns":1,"fields":{}})"}) {
    const auto refused = ParseTimeline(text);
    Check(!refused.ok() && refused.status().message().find("line") != std::string::npos, "refuses: " + text);
  }
}

void RecordsAndWrites() {
  Board board = Game();
  board.Run(3);
  TimelineRecorder recorder(1 << 20);
  std::istringstream lines(board.text);
  for (std::string line; std::getline(lines, line);)
    Check(recorder.Append(line).ok(), "appends a reading");
  Equal(recorder.readings(), size_t(4), "readings");
  Check(!recorder.Append("{}").ok(), "refuses a line that is no reading");
  Check(!recorder.Append(R"({"schema":"hstream-game-event-v1","time_ns":1})").ok(), "refuses another record");
  Check(!recorder.Append(R"({"schema":"hstream-scoreboard-reading-v1"})").ok(), "refuses a reading without its time");
  Check(
      !recorder.Append(R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"g","start_time_ms":0})").ok(),
      "refuses a header");
  Check(!recorder.Append(board.text).ok(), "refuses several lines");
  // It keeps only what a reader takes, so a reader takes every line of a file it wrote.
  const auto reading = [](const std::string& layout, const std::string& fields) {
    return R"({"schema":"hstream-scoreboard-reading-v1","layout":")" + layout + R"(","time_ns":9000000000,"fields":)" +
        fields + "}";
  };
  std::string many = "{";
  for (size_t i = 0; i < kMaximumReadingFields + 1; ++i)
    many += (i ? "," : "") + std::string("\"f") + std::to_string(i) + "\":1";
  many += "}";
  Check(!recorder.Append(reading("test", many)).ok(), "refuses a reading of more fields than a reader takes");
  Check(
      !recorder.Append(reading("test", R"({"home_score":)" + std::to_string(kMaximumTimelineNumber + 1) + "}")).ok(),
      "refuses a number a reader refuses");
  Check(!recorder.Append(reading("test", R"({"home_score":"1"})")).ok(), "refuses a value that is no number");
  Check(!recorder.Append(reading("other", R"({"home_score":1})")).ok(), "refuses a reading of another layout");
  const std::string named_otherwise =
      R"({"schema":"hstream-game-event-v1","layout":"test","time_ns":9000000000,"fields":{"home_score":1}})";
  Check(!recorder.Append(named_otherwise).ok(), "refuses what is a reading in all but its record's name");
  Equal(recorder.readings(), size_t(4), "and keeps none of them");

  const auto directory = std::filesystem::temp_directory_path() / ("game-timeline-test-" + std::to_string(::getpid()));
  std::filesystem::create_directories(directory);
  const std::string path = (directory / "timeline.jsonl").string();
  const auto written = recorder.Write(path, {"game", 5000});
  Check(written.ok(), written.status().ToString());
  Equal(*written, size_t(4), "says how many readings it wrote");
  Check(!recorder.Write(path, {"game", 5000}).ok(), "refuses an existing file");
  const auto read = ReadTimeline(path, 1 << 20);
  Check(read.ok(), read.status().ToString());
  Equal(read->header->game_id, "game", "game");
  Equal(read->header->start_time_ms, 5000, "start");
  Equal(read->readings.size(), size_t(4), "read back");
  Check(!ReadTimeline(path, 16).ok(), "refuses a file over its limit");
  Check(!ReadTimeline(path + ".absent", 16).ok(), "refuses a missing file");

  TimelineRecorder editable(1 << 20, true);
  Check(
      editable.Append(reading("first", "{}")).ok() && editable.Append(reading("second", "{}")).ok(),
      "An edited run refused the replacement layout");
  const auto edited = (directory / "edited.jsonl").string();
  const auto count = editable.Write(edited, {"game", 0});
  const auto mixed = ReadTimeline(edited, 1 << 20);
  Check(
      count.ok() && *count == 2 && mixed.ok() && mixed->layout.empty(),
      "Could not read back a run that switched layouts");

  // A recorder at its limit drops and counts.
  std::istringstream again(board.text);
  std::string first;
  std::getline(again, first);
  TimelineRecorder small(first.size() + 1);
  Check(small.Append(first).ok() && small.Append(first).ok(), "appends at the limit");
  Equal(small.readings(), size_t(1), "kept");
  Equal(small.dropped(), size_t(1), "dropped");

  // The file a recorder writes is no larger than its limit, header and all, so the reader it is written for takes
  // it whatever the limit: the readings the header leaves no room for are dropped and counted.
  for (size_t limit = 1024; limit < 1024 + 2 * first.size(); limit += 7) {
    TimelineRecorder full(limit);
    size_t appended = 0;
    while (!full.dropped()) {
      Check(full.Append(first).ok(), "appends");
      ++appended;
    }
    const std::string file = (directory / ("limit-" + std::to_string(limit) + ".jsonl")).string();
    const auto kept = full.Write(file, {"a-game-with-a-long-name-to-take-room", 123456789});
    Check(kept.ok(), kept.status().ToString());
    Equal(*kept + full.dropped(), appended, "every reading is written or counted as dropped");
    Check(std::filesystem::file_size(file) <= limit, "the file is within the limit");
    const auto back = ReadTimeline(file, limit);
    Check(back.ok(), "a reader with the recorder's limit takes its file: " + back.status().ToString());
    Equal(back->readings.size(), std::min<size_t>(*kept, 1), "and reads what it holds");
  }
  Check(!TimelineRecorder(16).Write((directory / "no-room.jsonl").string(), {"game", 0}).ok(), "no room for a header");
  std::filesystem::remove_all(directory);
}

void AnchorsGoalAtClockStop() {
  Board board = Game();
  board.Run(10); // 15:00 stands before the faceoff
  board.running = true;
  board.Run(137); // down to 12:43 at second 147
  board.running = false;
  board.Run(4);
  board.fields["home_score"] = 1; // the scorer is four seconds behind the whistle
  board.Run(30);
  board.running = true;
  board.Run(20);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  const auto& goal = goals[0];
  Equal(goal.id, "goal:home:1-0", "id");
  Equal(goal.side, "home", "side");
  Equal(goal.time_ns, 147 * kSecond, "anchored where the clock stopped");
  Equal(goal.seen_ns, 152 * kSecond, "seen when the score changed");
  Check(goal.at_clock_stop && !goal.uncertain, "at a stop");
  Equal(goal.clock_ms, std::optional<int64_t>(763000), "the clock of the stop");
  Equal(goal.period, std::optional<int64_t>(1), "period");
  Equal(goal.home_score, std::optional<int64_t>(1), "home");
  Equal(goal.away_score, std::optional<int64_t>(0), "away");
  Equal(EventLabel(goal, "Bears", "Wave"), "Goal: Bears, 1-0, period 1 at 12:43", "label");
  Equal(EventLabel(goal, "", ""), "Goal: home, 1-0, period 1 at 12:43", "label without names");
}

void LeadsGoalOfRunningClock() {
  Board board = Game();
  board.running = true;
  board.Run(100);
  board.fields["away_score"] = 1;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].id, "goal:away:0-1", "id");
  Equal(goals[0].seen_ns, 101 * kSecond, "seen");
  Equal(goals[0].time_ns, 96 * kSecond, "the play is taken to be five seconds before the board changed");
  Check(!goals[0].at_clock_stop, "the clock ran");
  Equal(goals[0].clock_ms, std::optional<int64_t>(799000), "the clock at the change");
}

void StopThatOnePressBegins() {
  // The score changes with the reading before the clock is seen to stand.
  Board board = Game();
  board.running = true;
  board.Run(50);
  board.fields["home_score"] = 1;
  board.Run(1);
  board.running = false;
  board.Run(20);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Check(goals[0].at_clock_stop, "the stop that follows within the standing time is the goal's");
  Equal(goals[0].time_ns, 51 * kSecond, "not later than the board's change");

  // The clock counts one reading more after the score changed, and stands from the next: still that stop. Three
  // readings more, and the clock ran through the goal.
  const auto after = [](int seconds) {
    Board board = Game();
    board.running = true;
    board.Run(50);
    board.fields["home_score"] = 1;
    board.Run(seconds);
    board.running = false;
    board.Run(20);
    const auto goals = Of(board.Events(), "goal");
    Equal(goals.size(), size_t(1), "goals");
    return goals[0];
  };
  const auto soon = after(2);
  Check(soon.at_clock_stop, "a clock that stands within the standing time of the change stopped for the goal");
  Equal(soon.time_ns, 51 * kSecond, "the goal is no later than the board's change");
  Equal(soon.clock_ms, std::optional<int64_t>(848000), "the clock of the stop");
  const auto late = after(4);
  Check(!late.at_clock_stop, "a clock that counts on for longer ran through the goal");
  Equal(late.time_ns, 46 * kSecond, "which is then taken to be five seconds before the change");
}

void IgnoresValueThatDoesNotHold() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1; // four readings over three seconds: a goal holds for five
  board.Run(4);
  board.fields["home_score"] = 0;
  board.Run(60);
  board.fields["away_score"] = 7; // not one above: holds less than a correction's time
  board.Run(15);
  board.fields["away_score"] = 0;
  board.Run(60);
  Equal(Of(board.Events(), "goal").size(), size_t(0), "goals");

  // A score that flashes and then holds is a goal from where it held. Counted from its flash it would be a goal
  // the board took back and gave again, which reads as a misread and stays where it first showed.
  Board flash = Game();
  flash.running = true;
  flash.Run(30);
  flash.fields["home_score"] = 1;
  flash.Run(3);
  flash.fields["home_score"] = 0;
  flash.Run(10);
  flash.fields["home_score"] = 1;
  flash.Run(30);
  const auto goals = Of(flash.Events(), "goal");
  Equal(goals.size(), size_t(1), "a goal after a flash");
  Equal(goals[0].seen_ns, 44 * kSecond, "is seen where the score held, not where it flashed");

  // A score that shows two more for ten seconds and then one more: the two did not hold for a correction's time,
  // so the goal is the one, seen where the board first showed it.
  Board twice = Game();
  twice.running = true;
  twice.Run(30);
  twice.fields["home_score"] = 2;
  twice.Run(10);
  twice.fields["home_score"] = 1;
  twice.Run(30);
  const auto one = Of(twice.Events(), "goal");
  Equal(one.size(), size_t(1), "a goal after a score that did not hold");
  Equal(one[0].count, int64_t(1), "is one goal");
  Equal(one[0].seen_ns, 41 * kSecond, "seen where the board showed the score it kept");
}

void PlacesGoalsOfAClockThatStoodLong() {
  // A shootout: the clock stands at nothing from the period's end, and each goal is shown minutes later. The clock
  // did not stop for them, so each is placed by when the board changed, and each has a place of its own.
  Board board = Game(60'000);
  board.Run(5);
  board.running = true;
  board.Run(65); // the period runs out at second 65
  board.Run(120);
  board.fields["home_score"] = 1;
  board.Run(90);
  board.fields["away_score"] = 1;
  board.Run(90);
  board.fields["home_score"] = 2;
  board.Run(30);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(3), "goals");
  for (const auto& goal : goals) {
    Check(!goal.at_clock_stop, "a clock that stood for minutes did not stop for the goal");
    Equal(goal.time_ns, goal.seen_ns - 5 * kSecond, "the goal is placed before the board's change");
  }
  Check(goals[0].time_ns < goals[1].time_ns && goals[1].time_ns < goals[2].time_ns, "each goal has its own place");
  // Each goal carries the score it left, the other side's too.
  Equal(goals[1].home_score, std::optional<int64_t>(1), "the away goal's home score");
  Equal(goals[1].away_score, std::optional<int64_t>(1), "the away goal's own score");
  Equal(goals[2].home_score, std::optional<int64_t>(2), "the second home goal's own score");
  Equal(goals[2].away_score, std::optional<int64_t>(1), "the second home goal's away score");
  Equal(goals[2].id, std::string("goal:home:2-1"), "and its name");
  // A stop no older than the bound is the goal's: the scorer is a minute behind the whistle.
  Board slow = Game();
  slow.running = true;
  slow.Run(100);
  slow.running = false;
  slow.Run(60);
  slow.fields["home_score"] = 1;
  slow.Run(30);
  const auto late = Of(slow.Events(), "goal");
  Equal(late.size(), size_t(1), "a goal entered a minute late");
  Check(late[0].at_clock_stop, "is still at its whistle");
  Equal(late[0].time_ns, 100 * kSecond, "where the clock stopped");
}

void ScoreFollowsACorrectionOfTheOpening() {
  // The timeline opens at 3-1; the home score is put right to 2, which takes no goal of the timeline away; the
  // away team scores and the board shows 2-2.
  Board board = Game();
  board.fields["home_score"] = 3;
  board.fields["away_score"] = 1;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(60);
  board.fields["home_score"] = 2;
  board.Run(60);
  board.fields["away_score"] = 2;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].id, "goal:away:2-2", "the score a goal left follows a correction of what the timeline opened with");
  Equal(goals[0].home_score, std::optional<int64_t>(2), "home");
  // Only the timeline's first game opened with a score. A goal taken back in a later game, below that score,
  // changes nothing in the first.
  Board later = Game();
  later.fields["away_score"] = 2;
  later.text.clear();
  later.Emit();
  later.running = true;
  later.Run(60);
  later.fields["home_score"] = 1; // 1-2
  later.Run(60);
  later.fields["home_score"] = 0; // the board is set for the next game
  later.fields["away_score"] = 0;
  later.Run(300);
  later.fields["away_score"] = 1;
  later.Run(60);
  later.fields["away_score"] = 0; // taken back, five minutes after the board was set
  later.Run(60);
  const auto first_game = Of(later.Events(), "goal");
  Equal(first_game.size(), size_t(1), "the first game's goal stands and the second game's was taken back");
  Equal(first_game[0].id, "goal:home:1-2", "a later game's correction leaves the first game's opening score");
  // The same correction read wrong and put back changes nothing.
  Board misread = Game();
  misread.fields["home_score"] = 3;
  misread.fields["away_score"] = 1;
  misread.text.clear();
  misread.Emit();
  misread.running = true;
  misread.Run(60);
  misread.fields["home_score"] = 2;
  misread.Run(30);
  misread.fields["home_score"] = 3;
  misread.Run(60);
  misread.fields["away_score"] = 2;
  misread.Run(60);
  const auto kept = Of(misread.Events(), "goal");
  Equal(kept.size(), size_t(1), "goals");
  Equal(kept[0].id, "goal:away:3-2", "a score read wrong and put back leaves the opening score as it was");
}

void TakesPartOfAStepBack() {
  // Two goals shown at once, and one of them taken back: one goal stands.
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.Unread(60);
  board.fields["home_score"] = 2;
  board.Run(60);
  board.fields["home_score"] = 1;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].count, int64_t(1), "a step of two with one taken back is one goal");
  Equal(goals[0].id, "goal:home:1-0", "id");
}

void TakesGoalBack() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  board.fields["away_score"] = 1;
  board.Run(60);
  board.fields["home_score"] = 2; // given
  board.Run(40);
  board.fields["home_score"] = 1; // and taken back
  board.Run(200);
  board.fields["away_score"] = 2;
  board.Run(30);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(3), "the goal that was taken back is none");
  Equal(goals[0].id, "goal:home:1-0", "first");
  Equal(goals[1].id, "goal:away:1-1", "second");
  Equal(goals[2].id, "goal:away:1-2", "the score a later goal left counts no goal that was taken back");
}

void TakesOnlyGoalBack() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(40);
  board.fields["home_score"] = 0;
  board.Run(200);
  Equal(Of(board.Events(), "goal").size(), size_t(0), "a game's only goal, taken back, is none");
}

void UndoesFallThatWasReadWrong() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  board.fields["home_score"] = 2;
  board.Run(60);
  board.fields["home_score"] = 0; // a digit read wrong for half a minute
  board.Run(30);
  board.fields["home_score"] = 2;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(2), "goals");
  Equal(goals[0].seen_ns, 31 * kSecond, "the first goal is where it was");
  Equal(goals[1].seen_ns, 91 * kSecond, "the second goal is where it was");
  Equal(goals[1].id, "goal:home:2-0", "id");
}

void BeginsAnotherGame() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  board.fields["away_score"] = 1;
  board.Run(60);
  board.fields["home_score"] = 2;
  board.Run(60);
  board.running = false;
  board.fields["home_score"] = 0; // the board is set for the next game
  board.fields["away_score"] = 0;
  board.fields["game_clock"] = 900'000;
  board.Run(300);
  board.running = true;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  board.fields["away_score"] = 1;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(5), "the goals of the game before stand");
  Equal(goals[2].id, "goal:home:2-1", "the last goal of the first game");
  Equal(goals[3].id, "goal:home:1-0#2", "the second game counts from nothing, and its goal is told from the first's");
  Equal(goals[4].id, "goal:away:1-1#2", "so is the next");
}

void TellsAnotherGameFromACorrection() {
  // One score from three to nothing while the other is at nothing. With the period back at one, the board was set
  // for another game and the goals stand. With the period where it was, a scorer took them back.
  const auto play = [](bool period_goes_back) {
    Board board = Game();
    board.fields["period"] = 3;
    board.text.clear();
    board.Emit();
    board.running = true;
    for (int goal = 1; goal <= 3; ++goal) {
      board.Run(40);
      board.fields["home_score"] = goal;
    }
    board.Run(60);
    board.running = false;
    board.fields["home_score"] = 0;
    board.Run(30);
    if (period_goes_back)
      board.fields["period"] = 1; // half a minute after the score: within the time a board is reset in
    board.fields["game_clock"] = 900'000;
    board.Run(60);
    board.running = true;
    board.Run(30);
    board.fields["home_score"] = 1;
    board.Run(60);
    return Of(board.Events(), "goal");
  };
  const auto another = play(true);
  Equal(another.size(), size_t(4), "the goals of the game before stand");
  Equal(another[2].id, "goal:home:3-0", "its last goal");
  Equal(another[3].id, "goal:home:1-0#2", "the next game counts from nothing");
  const auto corrected = play(false);
  Equal(corrected.size(), size_t(1), "goals a scorer took back are none");
  Equal(corrected[0].id, "goal:home:1-0", "and the goal after them is the first");

  // The period that goes back has to do so near the score's fall. A goal taken back in period 1 of a timeline
  // that opened in period 3, and one taken back in period 2 of a board that is set to period 1 five minutes
  // later, are goals taken back.
  for (const bool before : {true, false}) {
    Board board = Game();
    board.fields["period"] = before ? 3 : 2;
    board.text.clear();
    board.Emit();
    board.Run(10);
    if (before)
      board.fields["period"] = 1;
    board.Run(200);
    board.running = true;
    board.Run(30);
    board.fields["home_score"] = 1;
    board.Run(40);
    board.fields["home_score"] = 0; // waved off
    board.Run(300);
    if (!before)
      board.fields["period"] = 1;
    board.Run(60);
    Equal(
        Of(board.Events(), "goal").size(),
        size_t(0),
        before ? "a period that went back long before a goal was taken back" : "a period that goes back long after");
  }

  // Both scores set to nothing: another game when the two are within the reset time of each other, two
  // corrections when they are not.
  const auto reset = [](int apart) {
    Board board = Game();
    board.running = true;
    board.Run(30);
    board.fields["home_score"] = 1;
    board.Run(60);
    board.fields["away_score"] = 1;
    board.Run(60);
    board.fields["home_score"] = 0;
    board.Run(apart);
    board.fields["away_score"] = 0;
    board.Run(60);
    return Of(board.Events(), "goal").size();
  };
  Equal(reset(60), size_t(2), "two scores set to nothing a minute apart are a board set for another game");
  Equal(reset(300), size_t(0), "five minutes apart they are two goals taken back");
}

void MarksChangeAcrossGap() {
  Board board = Game();
  board.running = true;
  board.Run(30);
  board.Unread(200);
  board.fields["home_score"] = 2;
  board.fields["game_clock"] = 600'000;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Check(goals[0].uncertain, "the time of a change between readings far apart is not known");
  Equal(goals[0].count, int64_t(2), "a score that rose by two is one event of two goals");
  Equal(goals[0].id, "goal:home:2-0", "id");
  Check(EventLabel(goals[0], "A", "B").find("(time uncertain)") != std::string::npos, "label");
}

void CountsFromOpeningScore() {
  Board board = Game();
  board.fields["home_score"] = 2;
  board.fields["away_score"] = 1;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(60);
  board.fields["home_score"] = 3;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "the score a timeline opens with is no goal");
  Equal(goals[0].id, "goal:home:3-1", "id");
}

void FindsPenalties() {
  Board board = Game();
  for (const char* name :
       {"home_penalty_1_clock",
        "home_penalty_1_player",
        "home_penalty_2_clock",
        "home_penalty_2_player",
        "away_penalty_1_clock",
        "away_penalty_1_player"})
    board.fields[name] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(100); // 13:20
  board.running = false;
  board.Run(3);
  board.fields["home_penalty_1_clock"] = 120'000;
  board.fields["home_penalty_1_player"] = 17;
  board.Run(20);
  board.running = true;
  board.Run(30); // 1:30 left
  // The row goes unread for twenty seconds of play and is read again: the same penalty.
  const auto clock = board.fields["home_penalty_1_clock"];
  board.fields["home_penalty_1_clock"] = std::nullopt;
  board.Run(20);
  board.fields["home_penalty_1_clock"] = *clock - 20'000;
  board.Run(10); // 1:00 left
  // A second penalty while the first runs.
  board.running = false;
  board.Run(3);
  board.fields["home_penalty_2_clock"] = 120'000;
  board.fields["home_penalty_2_player"] = 4;
  board.Run(20);
  board.running = true;
  board.Run(60); // the first runs out
  // The second moves up a row: no new penalty.
  board.fields["home_penalty_1_clock"] = board.fields["home_penalty_2_clock"];
  board.fields["home_penalty_1_player"] = 4;
  board.fields["home_penalty_2_clock"] = std::nullopt;
  board.fields["home_penalty_2_player"] = std::nullopt;
  board.Run(30);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(2), "penalties");
  Equal(penalties[0].side, "home", "side");
  Equal(penalties[0].player, std::optional<int64_t>(17), "player");
  Equal(penalties[0].penalty_ms, std::optional<int64_t>(120'000), "its clock");
  Equal(penalties[0].time_ns, 100 * kSecond, "anchored at the whistle");
  Check(penalties[0].at_clock_stop, "at a stop");
  Equal(penalties[0].id, "penalty:home:1:800", "id");
  Equal(EventLabel(penalties[0], "Bears", "Wave"), "Penalty: Bears #17, 2:00, period 1 at 13:20", "label");
  Equal(penalties[1].player, std::optional<int64_t>(4), "second player");
  Equal(penalties[1].penalty_ms, std::optional<int64_t>(120'000), "second clock");
}

// A board with two penalty rows for the home team and one for the away team, all dark, stopped at 13:20.
Board PenaltyBoard() {
  Board board = Game();
  for (const char* name :
       {"home_penalty_1_clock",
        "home_penalty_1_player",
        "home_penalty_2_clock",
        "home_penalty_2_player",
        "away_penalty_1_clock",
        "away_penalty_1_player"})
    board.fields[name] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(3);
  return board;
}

void TellsPenaltiesOfOneLengthApart() {
  // Two minors to one team at one whistle. The second row lights with the first, or seconds after it.
  for (const int apart : {0, 1, 3, 10, 25}) {
    Board board = PenaltyBoard();
    board.fields["home_penalty_1_clock"] = 120'000;
    board.fields["home_penalty_1_player"] = 17;
    board.Run(apart);
    board.fields["home_penalty_2_clock"] = 120'000;
    board.fields["home_penalty_2_player"] = 4;
    board.Run(30 - apart);
    board.running = true;
    board.Run(60);
    const auto penalties = Of(board.Events(), "penalty");
    Equal(penalties.size(), size_t(2), "two minors at one whistle, the rows " + std::to_string(apart) + " s apart");
    Equal(penalties[0].player, std::optional<int64_t>(17), "the first");
    Equal(penalties[1].player, std::optional<int64_t>(4), "the second");
    Equal(penalties[0].id, "penalty:home:1:800", "id");
    Equal(penalties[1].id, "penalty:home:1:800#2", "the second of one whistle is told from the first");
  }
  // A minor that lights while a double minor in the other row has two minutes left.
  Board board = PenaltyBoard();
  board.fields["home_penalty_1_clock"] = 240'000;
  board.Run(10);
  board.running = true;
  board.Run(120); // the double minor is down to 2:00
  board.running = false;
  board.Run(3);
  board.fields["home_penalty_2_clock"] = 120'000;
  board.Run(20);
  board.running = true;
  board.Run(30);
  Equal(
      Of(board.Events(), "penalty").size(), size_t(2), "a minor beside a penalty that shows the same time is one more");
}

void FollowsARowThatLightsAgain() {
  // A penalty runs out, and seconds later the row shows the next one.
  for (const int dark : {1, 3, 6}) {
    Board board = PenaltyBoard();
    board.fields["home_penalty_1_clock"] = 20'000;
    board.Run(10);
    board.running = true;
    board.Run(20); // it runs out and the row goes dark
    board.running = false;
    board.Run(dark);
    board.fields["home_penalty_1_clock"] = 120'000;
    board.Run(20);
    Equal(
        Of(board.Events(), "penalty").size(),
        size_t(2),
        "a penalty in a row that went dark " + std::to_string(dark) + " s before");
  }
  // A board that shows a penalty's length for a few seconds and then nothing: each showing is a penalty, though
  // the row lights at the value it last showed. The game clock tells them apart: it ran in between.
  for (const int played : {30, 200}) {
    Board brief = PenaltyBoard();
    brief.fields["home_penalty_1_clock"] = 120'000;
    brief.Run(7);
    brief.fields["home_penalty_1_clock"] = std::nullopt;
    brief.running = true;
    brief.Run(played);
    brief.running = false;
    brief.Run(3);
    brief.fields["home_penalty_1_clock"] = 120'000;
    brief.Run(7);
    brief.fields["home_penalty_1_clock"] = std::nullopt;
    brief.Run(30);
    Equal(
        Of(brief.Events(), "penalty").size(),
        size_t(2),
        "a row that shows a length again after " + std::to_string(played) + " s of play shows another penalty");
  }
  // A row that goes unread for a long stretch of play and comes back with the game time taken off is the penalty
  // it was: the game clock says so, however long the row went unread.
  Board major = PenaltyBoard();
  major.fields["home_penalty_1_clock"] = 300'000;
  major.Run(10);
  major.running = true;
  major.Run(20);
  const auto left = major.fields["home_penalty_1_clock"];
  major.fields["home_penalty_1_clock"] = std::nullopt;
  major.Run(100);
  major.fields["home_penalty_1_clock"] = *left - 100'000;
  major.Run(30);
  Equal(Of(major.Events(), "penalty").size(), size_t(1), "a row unread for a hundred seconds of play is its penalty");
  // A row that goes unread across a whistle at which the scorer puts time back: the game clock shows two seconds
  // more than when the row was last read, so it says nothing, and the row is its penalty because its clock fell no
  // faster than time went.
  Board put_back = PenaltyBoard();
  put_back.fields["home_penalty_1_clock"] = 120'000;
  put_back.Run(10);
  put_back.running = true;
  put_back.Run(20); // 13:00, the penalty at 1:40
  put_back.fields["home_penalty_1_clock"] = std::nullopt;
  put_back.Run(2);
  put_back.running = false;
  put_back.Run(3);
  put_back.fields["game_clock"] = 782'000;
  put_back.Run(25);
  put_back.fields["home_penalty_1_clock"] = 98'000;
  put_back.Run(10);
  Equal(Of(put_back.Events(), "penalty").size(), size_t(1), "a row unread across a whistle at which time is put back");
  // Where the game clock is not read, a row is taken for the penalty it showed for a minute and no longer.
  for (const int unread : {40, 90}) {
    Board board = PenaltyBoard();
    board.fields["game_clock"] = std::nullopt;
    board.Run(20);
    board.fields["home_penalty_1_clock"] = 120'000;
    board.Run(10);
    board.fields["home_penalty_1_clock"] = std::nullopt;
    board.Run(unread);
    board.fields["home_penalty_1_clock"] = 90'000;
    board.Run(10);
    Equal(
        Of(board.Events(), "penalty").size(),
        size_t(unread == 40 ? 1 : 2),
        "without a game clock, a row unread for " + std::to_string(unread) + " s");
  }
  // A row that goes unread while the game clock stands is its penalty when it comes back, unless it was last
  // seen longer ago than a penalty is remembered.
  for (const int unread : {300, 700}) {
    Board board = PenaltyBoard();
    board.fields["home_penalty_1_clock"] = 100'000;
    board.Run(10);
    board.fields["home_penalty_1_clock"] = std::nullopt;
    board.Run(unread);
    board.fields["home_penalty_1_clock"] = 100'000;
    board.Run(10);
    Equal(
        Of(board.Events(), "penalty").size(),
        size_t(unread == 300 ? 1 : 2),
        "a row unread for " + std::to_string(unread) + " s of a standing clock");
  }
  // A clock that stays lit at its length while the game clock runs waits for another penalty to end: it is one
  // penalty, however long it waits.
  Board waits = PenaltyBoard();
  waits.fields["home_penalty_1_clock"] = 120'000;
  waits.Run(10);
  waits.running = true;
  for (int second = 0; second < 60; ++second) {
    waits.Run(1);
    waits.fields["home_penalty_1_clock"] = 120'000; // the board holds it
  }
  Equal(Of(waits.Events(), "penalty").size(), size_t(1), "a clock that waits is one penalty");
}

void MarksPenaltyAcrossGap() {
  Board board = PenaltyBoard();
  board.Unread(120);
  board.fields["home_penalty_1_clock"] = 100'000;
  board.Run(20);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(1), "a row lit when the readings come back");
  Check(penalties[0].uncertain, "began at a time that is not known");
  Board seen = PenaltyBoard();
  seen.Run(120);
  seen.fields["home_penalty_1_clock"] = 100'000;
  seen.Run(20);
  Check(!Of(seen.Events(), "penalty").at(0).uncertain, "a row seen to light began then");
}

void IgnoresPenaltyRowThatFlashes() {
  // A row lit for less than the confirmation time is a misread, or a clock the scorer took back.
  Board board = Game();
  board.fields["home_penalty_1_clock"] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(60);
  board.fields["home_penalty_1_clock"] = 120'000;
  board.Run(3);
  board.fields["home_penalty_1_clock"] = std::nullopt;
  board.Run(60);
  Equal(Of(board.Events(), "penalty").size(), size_t(0), "a row that flashes is no penalty");
  // Two flashes are no penalty either, though the second comes five seconds after the first began: a row counts
  // from where it last lit.
  Board twice = Game();
  twice.fields["home_penalty_1_clock"] = std::nullopt;
  twice.text.clear();
  twice.Emit();
  twice.Run(60);
  for (int flash = 0; flash < 2; ++flash) {
    twice.fields["home_penalty_1_clock"] = 120'000;
    twice.Run(2);
    twice.fields["home_penalty_1_clock"] = std::nullopt;
    twice.Run(3);
  }
  twice.Run(60);
  Equal(Of(twice.Events(), "penalty").size(), size_t(0), "a row that flashes twice is no penalty");
  // The same row lit for the confirmation time is one.
  board.fields["home_penalty_1_clock"] = 120'000;
  board.Run(8);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(1), "a row that stays lit is a penalty");
  Equal(penalties[0].seen_ns, 124 * kSecond, "seen from its first reading");
}

void IgnoresPenaltyOnBoardAtStart() {
  Board board = Game();
  board.fields["away_penalty_1_clock"] = 90'000;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(120);
  Equal(Of(board.Events(), "penalty").size(), size_t(0), "a penalty a timeline opens with did not start in it");
}

void FindsPeriodsAndPlay() {
  Board board = Game(120'000); // two-minute periods
  board.Run(10);
  board.running = true;
  board.Run(60);
  board.running = false; // a whistle at 1:00
  board.Run(15);
  board.running = true;
  board.Run(60); // to 0:00, where the clock stops by itself
  board.Run(30);
  board.fields["game_clock"] = 120'000;
  board.Run(60);
  board.fields["period"] = 2; // the scorer names the period as play begins
  board.running = true;
  board.Run(40);
  const auto events = board.Events();
  const auto starts = Of(events, "period-start");
  const auto ends = Of(events, "period-end");
  Equal(starts.size(), size_t(2), "period starts");
  Equal(starts[0].time_ns, 10 * kSecond, "the first period starts with the last reading of the standing clock");
  Equal(starts[0].id, "period-start:1", "first id");
  Equal(starts[1].time_ns, 235 * kSecond, "the second period");
  Equal(starts[1].id, "period-start:2", "second id");
  Equal(EventLabel(starts[1], "", ""), "Period 2 starts", "label");
  Equal(ends.size(), size_t(1), "period ends");
  Equal(ends[0].time_ns, 145 * kSecond, "the period ends where the clock first shows nothing left");
  Equal(ends[0].id, "period-end:1", "end id");
  Equal(events.play.size(), size_t(3), "stretches of play");
  Equal(events.play[0].begin_ns, 10 * kSecond, "play begins at the faceoff");
  Equal(events.play[0].end_ns, 70 * kSecond, "and ends with the whistle");
  Equal(events.play[1].begin_ns, 85 * kSecond, "second begin");
  Equal(events.play[1].end_ns, 145 * kSecond, "second end");
  Equal(events.play[2].begin_ns, 235 * kSecond, "third begin");
}

void CountdownWithoutPeriodIsNoPlay() {
  // A warm-up, a two-minute period, the minute the board counts down after it, and the next period. The board
  // names a period only while one is played.
  Board board = Game(260'000);
  board.fields["period"] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.running = true;
  board.Run(262); // the warm-up runs out at second 260
  board.fields["game_clock"] = 120'000;
  board.fields["period"] = 1;
  board.Run(20);
  board.running = true;
  board.Run(121); // nothing left at second 402
  board.Run(1);
  board.fields["game_clock"] = 60'000; // set two seconds after the period ran out: nothing left never stood
  board.fields["period"] = std::nullopt;
  board.Run(5);
  board.running = true;
  board.Run(61);
  board.Run(2);
  board.fields["game_clock"] = 120'000;
  board.fields["period"] = 2;
  board.Run(20);
  board.running = true;
  board.Run(30);
  const auto events = board.Events();
  const auto starts = Of(events, "period-start");
  const auto ends = Of(events, "period-end");
  Equal(starts.size(), size_t(2), "a countdown the board names no period for starts none");
  Equal(starts[0].id, "period-start:1", "first");
  Equal(starts[0].time_ns, 282 * kSecond, "first start");
  Equal(starts[1].id, "period-start:2", "second");
  Equal(starts[1].time_ns, 492 * kSecond, "second start");
  Equal(ends.size(), size_t(1), "and ends none");
  Equal(ends[0].id, "period-end:1", "end");
  Equal(ends[0].time_ns, 402 * kSecond, "a period ends where nothing is left, however briefly the board shows it");
  Equal(events.play.size(), size_t(2), "the warm-up and the minute between periods are not play");
  Equal(events.play[0].begin_ns, 282 * kSecond, "play begins with the period");
  Equal(events.play[0].end_ns, 402 * kSecond, "and ends with it");
  Equal(events.play[1].begin_ns, 492 * kSecond, "the second period's play");
}

void ClockPutRightStartsNoPeriod() {
  Board board = Game();
  board.Run(10);
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(5);
  board.fields["game_clock"] = 840'000; // put back to fourteen minutes by hand, in the period the board names
  board.Run(10);
  board.running = true;
  board.Run(30);
  const auto events = board.Events();
  Equal(Of(events, "period-start").size(), size_t(1), "a clock put right to a whole minute starts no period");
  Equal(events.play.size(), size_t(2), "and the play after it is the period's");

  // The clock is put right to fourteen minutes a second before the play goes on, and from then on the board's
  // period digit shows another number. The clock was not seen standing there, so no period starts: the one in hand
  // goes on, whatever the digit says.
  Board unseen = Game();
  unseen.Run(10);
  unseen.running = true;
  unseen.Run(100);
  unseen.running = false;
  unseen.Run(5);
  unseen.fields["game_clock"] = 840'000;
  unseen.fields["period"] = 2;
  unseen.Run(1);
  unseen.running = true;
  unseen.Run(30);
  unseen.running = false;
  unseen.Run(5);
  const auto starts = Of(unseen.Events(), "period-start");
  Equal(starts.size(), size_t(1), "a clock put right that was not seen standing starts no period");
  Equal(starts[0].id, "period-start:1", "the period in hand");
  Equal(unseen.Events().play.size(), size_t(2), "and the play after it counts");
}

void FaceoffIsNoPeriodStart() {
  Board board = Game();
  board.running = true;
  board.Run(60); // 14:00 exactly at a whistle
  board.running = false;
  board.Run(10);
  board.running = true;
  board.Run(30);
  Equal(Of(board.Events(), "period-start").size(), size_t(0), "a faceoff at a whole minute begins no period");

  // Nor does one where the scorer moves the period's number on too early: the clock was not set.
  Board early = Game();
  early.Run(10);
  early.running = true;
  early.Run(60); // 14:00 at a whistle
  early.running = false;
  early.fields["period"] = 2;
  early.Run(10);
  early.running = true;
  early.Run(30);
  const auto starts = Of(early.Events(), "period-start");
  Equal(starts.size(), size_t(1), "a clock that was not set starts no period, whatever number the board shows");
  Equal(starts[0].id, "period-start:1", "the one period");
}

void PeriodStartsAtAWholeMinute() {
  // After a period the board counts two and a half minutes down while it already names the next period. That is
  // no period: one starts with the clock at a whole minute.
  const auto play = [](int64_t set_to) {
    Board board = Game(60'000);
    board.Run(10);
    board.running = true;
    board.Run(62); // the period runs out
    board.Run(10);
    board.fields["game_clock"] = set_to;
    board.fields["period"] = 2;
    board.Run(10);
    board.running = true;
    board.Run(40);
    return board.Events();
  };
  const auto countdown = play(150'000);
  Equal(Of(countdown, "period-start").size(), size_t(1), "a clock set between two minutes starts no period");
  Equal(countdown.play.size(), size_t(1), "and its countdown is no play");
  const auto period = play(120'000);
  Equal(
      Of(period, "period-start").size(), size_t(2), "a clock set to a whole minute starts the period the board names");
  Equal(period.play.size(), size_t(2), "whose play counts");
  // Less than the shortest period is a countdown too.
  Board short_clock = Game(60'000);
  short_clock.Run(10);
  short_clock.running = true;
  short_clock.Run(62);
  short_clock.Run(10);
  short_clock.fields["game_clock"] = 30'000;
  short_clock.fields["period"] = 2;
  short_clock.Run(10);
  short_clock.running = true;
  short_clock.Run(20);
  Equal(Of(short_clock.Events(), "period-start").size(), size_t(1), "half a minute is no period");
  // Nor is a whole minute below the shortest period: two minutes, where a period is at least three.
  auto settings = Settings();
  settings.shortest_period_ms = 180'000;
  Board minutes = Game(240'000);
  minutes.Run(10);
  minutes.running = true;
  minutes.Run(242);
  minutes.Run(10);
  minutes.fields["game_clock"] = 120'000;
  minutes.fields["period"] = 2;
  minutes.Run(10);
  minutes.running = true;
  minutes.Run(40);
  Equal(Of(minutes.Events(settings), "period-start").size(), size_t(1), "two minutes are no period of three or more");
  Equal(Of(minutes.Events(), "period-start").size(), size_t(2), "and are one where a minute is enough");
  // A whole minute the clock shows in passing starts nothing. Twenty seconds after a two-minute period the scorer
  // sets the clock for the next, with the board's period at 2: to 3:00 or to 1:00 for `shown` readings, and then
  // to 2:00, from which play begins half a minute later. The period starts at the last reading of the 2:00 its
  // play begins from, with that clock.
  for (const int64_t passing : {180'000, 60'000}) {
    for (const int shown : {1, 2}) {
      Board keyed = Game(120'000);
      keyed.Run(10);
      keyed.running = true;
      keyed.Run(120);
      keyed.Run(20);
      keyed.fields["period"] = 2;
      keyed.fields["game_clock"] = passing;
      keyed.Run(shown);
      keyed.fields["game_clock"] = 120'000;
      keyed.Run(30);
      keyed.running = true;
      keyed.Run(120);
      keyed.Run(5);
      const std::string which =
          ", " + ClockText(passing) + " shown for " + std::to_string(shown) + " s before the clock is set to 2:00";
      const auto starts = Of(keyed.Events(), "period-start");
      Equal(starts.size(), size_t(2), "a whole minute shown in passing starts no period of its own" + which);
      Equal(starts[1].id, "period-start:2", "the period the board names" + which);
      Equal(starts[1].time_ns, (150 + shown + 30) * kSecond, "starts where its play begins" + which);
      Equal(starts[1].clock_ms, std::optional<int64_t>(120'000), "with the clock it begins from" + which);
      double played = 0;
      for (const auto& stretch : keyed.Events().play)
        played += static_cast<double>(stretch.end_ns - stretch.begin_ns) / kSecond;
      Equal(played, 240.0, "and its play counts" + which);
    }
  }
  // After the last period the scorer sets the board for another game, 3:00 for two readings and then 2:00, which
  // stands until the timeline ends: no period of which nothing is played.
  Board next_game = Game(120'000);
  next_game.Run(10);
  next_game.running = true;
  next_game.Run(120);
  next_game.Run(20);
  next_game.fields["game_clock"] = 180'000;
  next_game.Run(2);
  next_game.fields["game_clock"] = 120'000;
  next_game.Run(60);
  Equal(Of(next_game.Events(), "period-start").size(), size_t(1), "a clock set and never run from starts no period");
}

void PeriodIsNamedSoonAfterItStarts() {
  // The board shows no period until some time into the play.
  const auto play = [](int named_after) {
    Board board = Game(120'000);
    board.fields["period"] = std::nullopt;
    board.text.clear();
    board.Emit();
    board.Run(10);
    board.running = true;
    board.Run(named_after);
    board.fields["period"] = 1;
    board.Run(100 - named_after);
    return board.Events();
  };
  const auto soon = play(20);
  Equal(Of(soon, "period-start").size(), size_t(1), "a period named twenty seconds into its play is that period");
  Equal(Of(soon, "period-start")[0].id, "period-start:1", "by the number the board then shows");
  Equal(soon.play.size(), size_t(1), "and its play counts");
  const auto late = play(40);
  Equal(Of(late, "period-start").size(), size_t(0), "play the board names no period for within the time is none");
  Equal(late.play.size(), size_t(0), "and counts for nothing");
  // A board whose period digit changes a quarter of a minute into the play: the period is the first number it
  // shows once the play has gone on for the confirmation time.
  Board changes = Game(120'000);
  changes.Run(10);
  changes.running = true;
  changes.Run(15);
  changes.fields["period"] = 2;
  changes.Run(85);
  const auto starts = Of(changes.Events(), "period-start");
  Equal(starts.size(), size_t(1), "one period starts where its digit changes in the first half minute");
  Equal(starts[0].id, "period-start:1", "named by the first number the board shows after the confirmation time");
}

void FindsAPeriodWhoseStartWentUnread() {
  // Nothing is read for a minute around the clock's reset. The clock is seen set, standing, and then running.
  Board board = Game(120'000);
  board.Run(10);
  board.running = true;
  board.Run(122); // the first period runs out
  board.Run(5);
  board.Unread(60);
  board.fields["game_clock"] = 120'000;
  board.fields["period"] = 2;
  board.Run(10);
  board.running = true;
  board.Run(60);
  const auto events = board.Events();
  const auto starts = Of(events, "period-start");
  Equal(starts.size(), size_t(2), "a period whose clock was set while nothing was read still starts");
  Equal(starts[1].id, "period-start:2", "the second");
  Equal(events.play.size(), size_t(2), "and its play counts");

  // The readings come back with the next period already in play: its play counts, and it has no start.
  Board running = Game(120'000);
  running.Run(10);
  running.running = true;
  running.Run(122);
  running.Run(5);
  running.Unread(60);
  running.fields["game_clock"] = 100'000;
  running.fields["period"] = 2;
  running.running = true;
  running.Run(60);
  const auto later = running.Events();
  Equal(Of(later, "period-start").size(), size_t(1), "a period that began unread has no start");
  Equal(later.play.size(), size_t(2), "and its play counts from where it is read");
  Equal(later.play[1].begin_ns, 198 * kSecond, "which is the first reading after the gap");
}

void GivesEventsInOrderWithTheBoardsPeriod() {
  // A goal and a penalty in a period, then the period's end: events come by their time, whatever their kind.
  Board board = PenaltyBoard();
  board.fields["home_penalty_1_clock"] = 120'000;
  board.Run(10);
  board.running = true;
  board.Run(60);
  board.running = false;
  board.Run(4);
  board.fields["away_score"] = 1;
  board.Run(20);
  board.running = true;
  board.Run(800); // the period runs out
  const auto events = board.Events().events;
  std::vector<std::string> kinds;
  for (size_t i = 0; i < events.size(); ++i) {
    kinds.push_back(events[i].kind);
    Check(i == 0 || events[i - 1].time_ns <= events[i].time_ns, "events are ordered by time");
  }
  Check(
      kinds == std::vector<std::string>({"penalty", "goal", "period-end"}),
      "a penalty, a goal and the period's end, in the order they happened");

  // An event's period is the one the board showed around it. With the period dark for longer than that, none.
  Board dark = Game();
  dark.running = true;
  dark.Run(30);
  dark.fields["period"] = std::nullopt;
  dark.Run(60);
  dark.fields["home_score"] = 1;
  dark.Run(60);
  const auto unnamed = Of(dark.Events(), "goal");
  Equal(unnamed.size(), size_t(1), "a goal");
  Equal(unnamed[0].period, std::optional<int64_t>(), "with the period dark for a minute has none");
  Equal(EventLabel(unnamed[0], "Bears", "Wave"), "Goal: Bears, 1-0, at 13:29", "and its label names none");
  Board shown = Game();
  shown.running = true;
  shown.Run(30);
  shown.fields["period"] = std::nullopt;
  shown.Run(20);
  shown.fields["home_score"] = 1;
  shown.Run(60);
  Equal(Of(shown.Events(), "goal").at(0).period, std::optional<int64_t>(1), "dark for twenty seconds, it has the last");
  // The period the board shows after an event counts as near as the one before it.
  for (const int after : {20, 60}) {
    Board next = Game();
    next.running = true;
    next.Run(30);
    next.fields["period"] = std::nullopt;
    next.Run(60);
    next.fields["home_score"] = 1;
    next.Run(after);
    next.fields["period"] = 2;
    next.Run(60);
    Equal(
        Of(next.Events(), "goal").at(0).period,
        after == 20 ? std::optional<int64_t>(2) : std::optional<int64_t>(),
        "the period first shown " + std::to_string(after) + " s after a goal");
  }
}

void StrayClockReadingChangesNothing() {
  Board board = Game();
  board.Run(10);
  board.running = true;
  board.Run(40);
  const auto clock = board.fields["game_clock"];
  board.fields["game_clock"] = 1'140'000; // one reading of a clock the board did not show
  board.Emit();
  ++board.second;
  board.fields["game_clock"] = *clock - 1000;
  board.Emit();
  board.Run(40);
  const auto events = board.Events();
  Equal(events.play.size(), size_t(1), "one stretch of play");
  Equal(Of(events, "period-start").size(), size_t(1), "one period start");
}

double PlaySeconds(const GameEvents& events) {
  int64_t total = 0;
  for (const auto& play : events.play)
    total += play.end_ns - play.begin_ns;
  return static_cast<double>(total) / kSecond;
}

// A five-minute period with an away penalty row, played for `played` seconds from second 10 and read standing for
// ten seconds after the whistle.
Board StoppedAfter(int played) {
  Board board = Game(300'000);
  for (const char* name : {"away_penalty_1_clock", "away_penalty_1_player"})
    board.fields[name] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.Run(10);
  board.running = true;
  board.Run(played);
  board.running = false;
  board.Run(10);
  return board;
}
// The game clock counts something else down for `seconds`, a second a reading, while nothing else on the board
// runs.
void CountDown(Board& board, int seconds) {
  for (int i = 0; i < seconds; ++i) {
    board.fields["game_clock"] = *board.fields["game_clock"] - 1000;
    board.Run(1);
  }
}

void TimeoutIsNoPlay() {
  // The board counts a one-minute timeout down on its game clock, with its period digit dark or lit, and then
  // shows the clock it left: 2:00, which the countdown begins below, or 0:30, which it begins above. A goal is
  // entered and a penalty lights while it counts.
  for (const bool names_period : {false, true}) {
    for (const int played : {180, 270}) {
      Board board = StoppedAfter(played);
      const int whistle = 10 + played;
      const int64_t left = 300'000 - played * 1000;
      if (!names_period)
        board.fields["period"] = std::nullopt;
      board.fields["game_clock"] = 60'000;
      CountDown(board, 21);
      board.fields["home_score"] = 1;
      CountDown(board, 5);
      board.fields["away_penalty_1_clock"] = 120'000;
      board.fields["away_penalty_1_player"] = 22;
      CountDown(board, 34); // 0:00
      board.Run(3);
      board.fields["period"] = 1;
      board.fields["game_clock"] = left;
      board.Run(5);
      board.running = true;
      board.Run(static_cast<int>(left / 1000));
      board.running = false;
      board.Run(5);
      const std::string which = std::string(names_period ? ", the period lit" : ", the period dark") + ", " +
          std::to_string(left / 1000) + " s left";
      const auto events = board.Events();
      Equal(Of(events, "period-start").size(), size_t(1), "a timeout starts no period" + which);
      const auto ends = Of(events, "period-end");
      Equal(ends.size(), size_t(1), "the timeout's 0:00 ends no period" + which);
      Equal(
          ends[0].time_ns, (whistle + 78 + left / 1000) * kSecond, "the period ends where its own clock does" + which);
      Equal(PlaySeconds(events), 300.0, "the countdown is no play" + which);
      const auto goals = Of(events, "goal");
      Equal(goals.size(), size_t(1), "goals" + which);
      Equal(goals[0].seen_ns, (whistle + 32) * kSecond, "the goal is entered in the timeout" + which);
      Equal(goals[0].time_ns, whistle * kSecond, "and anchored at its whistle" + which);
      Check(goals[0].at_clock_stop, "which is a stop of the game clock" + which);
      Equal(goals[0].clock_ms, std::optional<int64_t>(left), "with the game clock that stood" + which);
      const auto penalties = Of(events, "penalty");
      Equal(penalties.size(), size_t(1), "penalties" + which);
      Equal(penalties[0].time_ns, whistle * kSecond, "the penalty is anchored at the whistle" + which);
      Equal(penalties[0].clock_ms, std::optional<int64_t>(left), "with the game clock that stood" + which);
      Equal(penalties[0].penalty_ms, std::optional<int64_t>(120'000), "and its own clock" + which);
      Equal(penalties[0].id, "penalty:away:1:" + std::to_string(left / 1000), "its id" + which);
    }
  }
  // Play that began again before the next reading: the clock comes back a second below the one it left, on a
  // board that names its period all the while.
  Board resumed = StoppedAfter(180);
  resumed.fields["game_clock"] = 60'000;
  CountDown(resumed, 60);
  resumed.Run(3);
  resumed.fields["game_clock"] = 120'000;
  resumed.running = true;
  resumed.Run(120); // the first reading after the timeout shows 1:59
  resumed.Run(5);
  Equal(Of(resumed.Events(), "period-start").size(), size_t(1), "a clock that comes back running starts no period");
  Equal(Of(resumed.Events(), "period-end").size(), size_t(1), "and is the one it left");
  Equal(PlaySeconds(resumed.Events()), 180.0 + 120.0, "its play goes on from the last reading before it ran");

  // A countdown that takes longer than `timeout_seconds` to come back is not taken for a timeout. Where the board
  // names no period while it counts it is still no play, but an event in it has the countdown's clock.
  const auto longer = [](bool names_period, int timeout_seconds) {
    Board board = StoppedAfter(180);
    if (!names_period)
      board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    CountDown(board, 21);
    board.fields["home_score"] = 1;
    CountDown(board, 39);
    board.Run(3);
    board.fields["period"] = 1;
    board.fields["game_clock"] = 120'000;
    board.Run(5);
    board.running = true;
    board.Run(120);
    board.running = false;
    board.Run(5);
    auto settings = Settings();
    settings.timeout_ns = timeout_seconds * kSecond;
    return board.Events(settings);
  };
  const auto unnamed = longer(false, 30);
  Equal(Of(unnamed, "period-end").size(), size_t(1), "an unnamed countdown ends no period");
  Equal(PlaySeconds(unnamed), 300.0, "and is no play");
  Check(!Of(unnamed, "goal")[0].at_clock_stop, "but its events are not anchored at the whistle");
  Equal(Of(unnamed, "goal")[0].clock_ms, std::optional<int64_t>(38'000), "and have its clock");
  const auto named = longer(true, 30);
  Equal(Of(named, "period-end").size(), size_t(2), "a countdown the board names a period for, too long for a timeout");
  // The time counts from the last reading of the clock at the value it left: this one is back 64 s after it.
  Check(Of(longer(false, 64), "goal")[0].at_clock_stop, "a clock back after exactly the time a timeout may take");
  Check(!Of(longer(false, 63), "goal")[0].at_clock_stop, "and one back a second later than that");

  // A clock that comes back at another value than the one it left did not stand there, whether it comes back
  // higher or more than the slack lower: the countdown is still no play where the board names no period, and a goal
  // in it has the clock the board showed.
  for (const int64_t back_at : {180'000, 118'000}) {
    Board other = StoppedAfter(180);
    other.fields["period"] = std::nullopt;
    other.fields["game_clock"] = 60'000;
    CountDown(other, 21);
    other.fields["home_score"] = 1;
    CountDown(other, 39);
    other.Run(3);
    other.fields["period"] = 1;
    other.fields["game_clock"] = back_at;
    other.Run(5);
    other.running = true;
    other.Run(static_cast<int>(back_at / 1000));
    other.Run(5);
    const std::string which = ", the clock back at " + std::to_string(back_at / 1000) + " s";
    const auto events = other.Events();
    Equal(
        PlaySeconds(events),
        180.0 + static_cast<double>(back_at / 1000),
        "play before and after a countdown that ends at another clock" + which);
    Equal(Of(events, "goal")[0].clock_ms, std::optional<int64_t>(38'000), "a goal in it has its clock" + which);
    Check(!Of(events, "goal")[0].at_clock_stop, "and no whistle" + which);
  }
}

void CountdownTheBoardDoesNotNameIsNoPlay() {
  // A two-minute period whose last second goes unread. The board then counts the minute before the next period on
  // the same clock, at once and with no period named, and sets the clock for period 2.
  Board board = Game(120'000);
  board.Run(10);
  board.running = true;
  board.Run(119); // 0:01 at second 129
  board.Unread(1);
  board.fields["period"] = std::nullopt;
  board.fields["game_clock"] = 60'000;
  board.running = true;
  board.Run(60); // 0:00 at second 190
  board.Run(5);
  board.fields["period"] = 2;
  board.fields["game_clock"] = 120'000;
  board.Run(10); // stands at 2:00 until second 205
  board.running = true;
  board.Run(120);
  board.Run(5);
  const auto events = board.Events();
  const auto starts = Of(events, "period-start");
  Equal(starts.size(), size_t(2), "two periods");
  Equal(starts[1].id, "period-start:2", "the second");
  Equal(starts[1].time_ns, 205 * kSecond, "starts where its clock does");
  const auto ends = Of(events, "period-end");
  Equal(ends.size(), size_t(1), "the countdown's 0:00 ends no period, and the first period's own went unread");
  Equal(ends[0].id, "period-end:2", "the end is the second period's");
  Equal(PlaySeconds(events), 119.0 + 120.0, "the countdown between is no play");

  // The same in the middle of a period: with 7:43 left the board counts ten minutes of something else down, for
  // longer than a timeout takes and with no period named, and puts the clock back. The period in hand goes on. The
  // board shows the period again as it puts the clock back, or a reading earlier, with the countdown stopped.
  for (const bool digit_first : {false, true}) {
    Board middle = Game(600'000);
    middle.Run(10);
    middle.running = true;
    middle.Run(137);
    middle.running = false;
    middle.Run(5);
    middle.fields["period"] = std::nullopt;
    middle.fields["game_clock"] = 600'000;
    middle.Run(5);
    middle.running = true;
    middle.Run(200);
    middle.running = false;
    if (digit_first) {
      middle.Run(1);
      middle.fields["period"] = 1;
      middle.Run(1);
    }
    middle.fields["period"] = 1;
    middle.fields["game_clock"] = 463'000;
    middle.Run(5);
    middle.running = true;
    middle.Run(463);
    middle.Run(5);
    const std::string which = digit_first ? ", the period shown before the clock is put back" : "";
    const auto went_on = middle.Events();
    Equal(
        Of(went_on, "period-start").size(),
        size_t(1),
        "an unnamed countdown from a whole minute starts no period" + which);
    const auto its_end = Of(went_on, "period-end");
    Equal(its_end.size(), size_t(1), "the period in hand ends" + which);
    Equal(its_end[0].id, "period-end:1", "as the period it was" + which);
    Equal(PlaySeconds(went_on), 137.0 + 463.0, "and the countdown in it is no play" + which);
  }

  // With 7:43 left the board counts 45 s of something else down with no period named, and then shows 7:50: another
  // clock than it left, so no timeout. Part of the countdown goes unread: a quarter of a minute at its start or in
  // its middle, or all but its last three seconds. It is a countdown all the same: no play, and its 0:00 ends
  // nothing.
  for (const int kind : {0, 1, 2}) {
    const bool start_unread = kind != 1;
    Board hole = Game(600'000);
    hole.Run(10);
    hole.running = true;
    hole.Run(137);
    hole.running = false;
    hole.Run(5);
    hole.fields["period"] = std::nullopt;
    hole.fields["game_clock"] = 45'000;
    hole.Run(1);
    hole.running = true;
    if (kind == 2) {
      hole.Unread(42);
      hole.Run(3);
    } else if (start_unread) {
      hole.Unread(15);
      hole.Run(30);
    } else {
      hole.Run(15);
      hole.Unread(15);
      hole.Run(15);
    }
    hole.Run(5);
    hole.fields["period"] = 1;
    hole.fields["game_clock"] = 470'000;
    hole.Run(5);
    hole.running = true;
    hole.Run(470);
    hole.Run(5);
    const std::string which = kind == 2 ? ", all but its last seconds unread"
        : start_unread                  ? ", its start unread"
                                        : ", its middle unread";
    const auto events = hole.Events();
    Equal(PlaySeconds(events), 137.0 + 470.0, "a countdown that readings went unread in is no play" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "its 0:00 ends no period" + which);
    Equal(ends[0].id, "period-end:1", "the period in hand ends" + which);
    Equal(ends[0].time_ns, (10 + 137 + 5 + 46 + 5 + 5 + 470) * kSecond, "where its own clock does" + which);
  }
}

void TimePutBackIsTheSameStoppage() {
  // A whistle at second 110 with 13:20 on the clock. The clock is set while it stands, and the goal is entered
  // after: its whistle is where the clock first stopped, and its clock is the one the board has when it shows it.
  const auto after_correction = [](int stood, int64_t set_to) {
    Board board = Game();
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.running = false;
    board.Run(stood);
    board.fields["game_clock"] = set_to;
    board.Run(6);
    board.fields["home_score"] = 1;
    board.Run(30);
    board.running = true;
    board.Run(20);
    const auto goals = Of(board.Events(), "goal");
    Equal(goals.size(), size_t(1), "goals");
    return goals[0];
  };
  for (const int stood : {5, 10, 40}) {
    const auto goal = after_correction(stood, 802'000);
    const std::string which = ", two seconds put back after " + std::to_string(stood) + " s";
    Equal(goal.seen_ns, (110 + stood + 7) * kSecond, "seen" + which);
    Equal(goal.time_ns, 110 * kSecond, "anchored where the clock first stopped" + which);
    Check(goal.at_clock_stop, "at a stop" + which);
    Equal(goal.clock_ms, std::optional<int64_t>(802'000), "with the clock as it was put right" + which);
  }
  const auto taken_off = after_correction(10, 795'000);
  Equal(taken_off.time_ns, 110 * kSecond, "time taken off the clock leaves the whistle where it was");
  Equal(taken_off.clock_ms, std::optional<int64_t>(795'000), "with the clock as it was put right");
  // The stoppage's age counts from its whistle: a clock put right 100 s into it did not stop there for the goal.
  const auto late = after_correction(100, 802'000);
  Check(!late.at_clock_stop, "a stoppage that began too long before is not the goal's");
  Equal(late.time_ns, (217 - 5) * kSecond, "and the goal is placed by the board's change");

  // The goal entered first and the clock put right after it: the same whistle, with the clock the board had.
  Board board = Game();
  board.Run(10);
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(4);
  board.fields["home_score"] = 1;
  board.Run(10);
  board.fields["game_clock"] = 802'000;
  board.Run(30);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].time_ns, 110 * kSecond, "the whistle");
  Equal(goals[0].clock_ms, std::optional<int64_t>(800'000), "the clock when the board showed the goal");
}

void PlayAfterUnreadReadingsIsThePeriodsTheBoardNames() {
  // Readings stop with 8:00 left in period 1 and come back with 6:00 left in period 2: the clock is no higher than
  // it was, so nothing says that it was set, and the play that follows is the period's the board names then.
  const auto come_back = [](std::optional<int64_t> named) {
    Board board = Game(600'000);
    board.Run(10);
    board.running = true;
    board.Run(120);
    board.Unread(770);
    board.fields["period"] = named;
    board.fields["game_clock"] = 360'000;
    board.running = true;
    board.Run(360);
    board.Run(5);
    return board.Events();
  };
  const auto events = come_back(2);
  Equal(Of(events, "period-start").size(), size_t(1), "the second period's start went unread");
  const auto ends = Of(events, "period-end");
  Equal(ends.size(), size_t(1), "one end");
  Equal(ends[0].id, "period-end:2", "of the period the board names after the readings come back");
  Equal(ends[0].period, std::optional<int64_t>(2), "its period");
  Equal(PlaySeconds(events), 120.0 + 359.0, "and the play after them counts");
  // Where the board names none then, nothing tells that play from a countdown of something else, as in a timeout
  // whose start went unread: it is no play, and its 0:00 ends nothing. The period in hand stays in hand.
  const auto unnamed = come_back(std::nullopt);
  Equal(Of(unnamed, "period-end").size(), size_t(0), "unnamed play after unread readings ends no period");
  Equal(PlaySeconds(unnamed), 120.0, "and is no play");
  // The same where the clock stood through the unread readings, at 8:01 on both sides of them.
  Board stood = Game(600'000);
  stood.Run(10);
  stood.running = true;
  stood.Run(119);
  stood.running = false;
  stood.Run(5);
  stood.Unread(40);
  stood.fields["period"] = 2;
  stood.Run(5);
  stood.running = true;
  stood.Run(481);
  stood.Run(5);
  const auto after_stand = Of(stood.Events(), "period-end");
  Equal(after_stand.size(), size_t(1), "one end");
  Equal(after_stand[0].id, "period-end:2", "of the period the board names after readings the clock stood through");

  // Readings that stop with 1:00 left and come back in play with 4:59: the clock is higher than it was, so it was
  // set while nothing was read. That play is the period's the board names then, and no play where it names none.
  const auto set_meanwhile = [](std::optional<int64_t> named) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(60);
    board.Unread(200);
    board.fields["period"] = named;
    board.fields["game_clock"] = 300'000;
    board.running = true;
    board.Run(300);
    board.Run(5);
    return board.Events();
  };
  const auto named_then = set_meanwhile(2);
  Equal(PlaySeconds(named_then), 60.0 + 299.0, "play after a reset that went unread, for the period the board names");
  Equal(Of(named_then, "period-start").size(), size_t(1), "which has no start");
  Equal(Of(named_then, "period-end").at(0).id, "period-end:2", "and ends as that period");
  const auto named_none = set_meanwhile(std::nullopt);
  Equal(PlaySeconds(named_none), 60.0, "a clock set meanwhile that runs with no period named is no play");
  Equal(Of(named_none, "period-end").size(), size_t(0), "and its 0:00 ends nothing");

  // The same reset with the clock read at its whole minute before it runs: readings stop with 0:30 left in
  // period 1 and come back `before` seconds ahead of period 2's play, with 2:00 on the clock. The reset ended the
  // period in hand unseen, so the whole minute need not have been seen standing: period 2 starts at its last
  // reading.
  for (const int before : {1, 2, 3, 5}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(90);
    board.Unread(60);
    board.running = false;
    board.fields["period"] = 2;
    board.fields["game_clock"] = 120'000;
    board.Run(before);
    board.running = true;
    board.Run(120);
    board.Run(5);
    const std::string which = ", read at its whole minute for " + std::to_string(before) + " s";
    const auto events = board.Events();
    const auto starts = Of(events, "period-start");
    Equal(starts.size(), size_t(2), "a period starts from a whole minute after a reset that went unread" + which);
    Equal(starts[1].id, "period-start:2", "the period the board names" + which);
    Equal(starts[1].time_ns, (160 + before) * kSecond, "at the last reading of its whole minute" + which);
    Equal(starts[1].uncertain, false, "which is read" + which);
    Equal(Of(events, "period-end").at(0).id, "period-end:2", "and it ends as that period" + which);
    Equal(PlaySeconds(events), 90.0 + 120.0, "with its play" + which);
  }

  // The same reset where what runs from the whole minute is the count between two periods, which the board names
  // no period for: readings stop with 0:20 left in period 1 and come back at the count's 1:00, or a second or two
  // into it, or for one reading, at its 1:00 or 13 s into it, before more of them go unread: some of the count,
  // the rest of it so that the clock is next read at the count's 0:00, or that 0:00 and some of period 2's minute
  // as well. The reset ended period 1 unseen whichever of those is read first. Period 2's digit then goes unread
  // through its first stretch of play, so it has no start; what it plays after its first whistle is its own, and
  // so is its end.
  struct Back {
    int into; // Seconds of the count that pass before its first reading.
    bool once; // That reading is one reading, of the clock as it then shows; `unread` seconds go unread after it.
    int unread;
  };
  for (const Back back :
       {Back{0, true, 0},
        Back{1, false, 0},
        Back{2, false, 0},
        Back{0, true, 10},
        Back{0, true, 20},
        Back{0, true, 40},
        Back{0, true, 59},
        Back{0, true, 60},
        Back{0, true, 62},
        Back{0, true, 70},
        Back{13, true, 30},
        Back{13, true, 47},
        Back{13, true, 55}}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.Unread(22); // Period 1's last 20 s and the two seconds of its 0:00.
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    if (back.once && back.into == 0)
      board.Emit();
    board.running = true;
    board.Unread(back.into);
    if (back.once && back.into > 0)
      board.Emit();
    // The board's next `seconds`, the first of them unread while any of the unread ones are left.
    int unread = back.unread;
    const auto pass = [&](int seconds) {
      const int hidden = std::min(unread, seconds);
      board.Unread(hidden);
      board.Run(seconds - hidden);
      unread -= hidden;
    };
    pass(60 - back.into);
    pass(2);
    board.fields["period"] = 2;
    board.fields["game_clock"] = 120'000;
    pass(30);
    board.fields["period"] = std::nullopt;
    board.running = true;
    board.Run(40);
    board.running = false;
    board.Run(5);
    board.fields["period"] = 2;
    board.Run(5);
    board.running = true;
    board.Run(80);
    board.Run(5);
    const std::string which = !back.once || (back.into == 0 && back.unread == 0)
        ? ", the readings back " + std::to_string(back.into) + " s into the count"
        : back.into == 0 ? ", the count's 1:00 read and its next " + std::to_string(back.unread) + " s unread"
                         : ", the count read once " + std::to_string(back.into) + " s into it and its next " +
            std::to_string(back.unread) + " s unread";
    const auto events = board.Events();
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "one period ends after a reset that went unread and an unnamed count" + which);
    Equal(ends[0].id, "period-end:2", "the period the board names for the play after the count" + which);
    Equal(PlaySeconds(events), 100.0 + 80.0, "whose play after its first whistle counts, and no count" + which);
  }
  // The same where period 1's clock was seen standing before the readings stop, at a whistle with 0:20 left: the
  // reset that went unread is one from a value seen standing, and what the clock does from the count's 1:00, read
  // once, ends period 1 unseen all the same.
  {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.running = false;
    board.Run(5);
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    board.Emit();
    board.running = true;
    board.Unread(60);
    board.Run(2);
    board.fields["period"] = 2;
    board.fields["game_clock"] = 120'000;
    board.Run(30);
    board.fields["period"] = std::nullopt;
    board.running = true;
    board.Run(40);
    board.running = false;
    board.Run(5);
    board.fields["period"] = 2;
    board.Run(5);
    board.running = true;
    board.Run(80);
    board.Run(5);
    const auto events = board.Events();
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "one period ends after a reset that went unread from a value seen standing");
    Equal(ends[0].id, "period-end:2", "the period the board names for the play after the count that followed it");
    Equal(PlaySeconds(events), 100.0 + 80.0, "whose play after its first whistle counts, and no count before it");
  }
  // The same where the clock is keyed to the count's 1:00 after the reset, through another value, with every
  // reading there: the reset left the clock at the value it is first read at. That value is a 0:30, from which the
  // clock is keyed up, read once, twice with 15 s unread between, or standing for 5 s with every reading there; or
  // a 2:00, from which it is keyed down, read once. Where the 1:00 is then read once before the count goes unread
  // whole, it is a value the clock was set to since that reset, and the count from it ended period 1 unseen as
  // above. Where the 1:00 is seen standing, the clock was set as far as the readings show: the period in hand goes
  // on through the count, and with period 2's digit unread through its first stretch, as above, what is played
  // after that stretch ends as period 1.
  struct Keyed {
    const char* what;
    int64_t first_ms;
    int unread; // Seconds unread between the first value's two readings, or none.
    int stood; // Seconds the first value is read standing after its first reading, or none.
    int minute; // Seconds the count's 1:00 is read for before the count goes unread: one reading, or a stand.
    const char* ends;
  };
  for (const Keyed& keyed :
       {Keyed{"up from a 0:30 read once", 30'000, 0, 0, 1, "period-end:2"},
        Keyed{"up from a 0:30 read twice", 30'000, 15, 0, 1, "period-end:2"},
        Keyed{"up from a 0:30 seen standing", 30'000, 0, 5, 1, "period-end:2"},
        Keyed{"down from a 2:00 read once", 120'000, 0, 0, 1, "period-end:2"},
        Keyed{"up from a 0:30 read once, and seen standing there", 30'000, 0, 0, 5, "period-end:1"},
        Keyed{"down from a 2:00 read once, and seen standing there", 120'000, 0, 0, 5, "period-end:1"}}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.Unread(22);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = keyed.first_ms;
    board.Emit();
    if (keyed.unread) {
      board.Unread(keyed.unread);
      board.Emit();
    }
    board.Run(keyed.stood);
    board.fields["game_clock"] = 60'000;
    board.Run(keyed.minute);
    board.running = true;
    board.Unread(60);
    board.Run(2);
    board.fields["period"] = 2;
    board.fields["game_clock"] = 120'000;
    board.Run(30);
    board.fields["period"] = std::nullopt;
    board.running = true;
    board.Run(40);
    board.running = false;
    board.Run(5);
    board.fields["period"] = 2;
    board.Run(5);
    board.running = true;
    board.Run(80);
    board.Run(5);
    const std::string which = std::string(", the clock keyed to the count's 1:00 ") + keyed.what;
    const auto events = board.Events();
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "one period ends after a reset that went unread and an unread count" + which);
    Equal(
        ends[0].id,
        keyed.ends,
        "the period the board names for the play after a count from a value read once, the one in hand after a "
        "count from a value seen standing" +
            which);
    Equal(PlaySeconds(events), 100.0 + 80.0, "whose play after its first whistle counts, and no count" + which);
  }
  // The reset is answered for once the clock is read below the minute it left, with a period in hand: period 2's
  // 5:00 is read once with its digit lit, 15 s of play go unread, and the clock is read once at 4:45 and, 20 s
  // later, once at 4:25. Period 2 starts unseen at the first of those readings. The second leaves a value that was
  // read once, by a fall that went unread, and ends nothing: period 2 is played out in three stretches with its
  // digit unread through two of them or through all three, and what follows its first whistle is its play, with
  // its end.
  for (const int dark : {2, 3}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.Unread(22);
    board.fields["period"] = 2;
    board.fields["game_clock"] = 300'000;
    board.Emit();
    board.running = true;
    board.Unread(15);
    board.Emit();
    board.Unread(20);
    board.Emit();
    int stretch = 0;
    for (const int seconds : {40, 60, 165}) {
      board.fields["period"] = ++stretch <= dark ? std::optional<int64_t>() : std::optional<int64_t>(2);
      board.running = true;
      board.Run(seconds);
      board.running = false;
      board.Run(5);
    }
    const std::string which = ", the period unread through " + std::to_string(dark) + " stretches";
    const auto events = board.Events();
    const auto starts = Of(events, "period-start");
    Equal(
        starts.size(),
        size_t(2),
        "a period whose minute was read once starts where its clock is read below it" + which);
    Equal(starts[1].id, "period-start:2", "as the period the board names there" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "and its later readings after unread play end nothing" + which);
    Equal(ends[0].id, "period-end:2", "it ends as itself" + which);
    Equal(PlaySeconds(events), 100.0 + 60.0 + 165.0, "with its play after its first whistle" + which);
  }
  // Any lower value read after readings that went unread clears the state, whatever the clock is read lower from
  // and by how much: the clock no longer shows what the reset left it at. The period's own clock is put right while
  // nothing is read and seen standing there, and then twice read lower with readings unread before each: once, and
  // then standing at a whistle. From a 4:30, no whole minute, play takes it to 3:40 in 50 s and to 3:00 in 40 s
  // more. From a 4:00 the scorer keys it down to 3:00 and to 2:00, 15 s apart, which is more than that time
  // accounts for. The first fall is from a value seen standing and ends nothing, and it clears the state: the
  // second, from a value read once, is no count read once and ends nothing either. The reset itself is answered
  // for only by play that is read, so the whistle's whole minute, seen standing, is one the clock was set back to:
  // the stretch from it, which the board names no period for, starts none and leaves the period in hand, as a
  // count from a minute seen standing does. The period is played out in three stretches with its digit unread
  // through two of them or through all three, and the two after that first one are its play, with its end. From a
  // whistle at no whole minute the first stretch would end the period unseen, as unnamed play after any reset
  // that went unread does: a limit.
  struct Lower {
    const char* what;
    int64_t right_ms; // What the reset leaves the clock at.
    bool played; // The clock runs through the unread readings; otherwise it is keyed down a minute in each.
    int first, second; // Seconds unread before each of the two lower values.
    int stretch; // Seconds of each of the three stretches.
  };
  for (const Lower& lower :
       {Lower{"from a 4:30 by play", 270'000, true, 50, 40, 60},
        Lower{"from a 4:00 keyed down a minute at a time", 240'000, false, 15, 15, 40}}) {
    for (const int dark : {2, 3}) {
      Board board = Game(300'000);
      board.Run(10);
      board.running = true;
      board.Run(100);
      board.running = false;
      board.Unread(15);
      board.fields["game_clock"] = lower.right_ms;
      board.Run(5);
      board.running = lower.played;
      board.Unread(lower.first);
      if (!lower.played)
        board.fields["game_clock"] = lower.right_ms - 60'000;
      board.Emit();
      board.Unread(lower.second);
      if (!lower.played)
        board.fields["game_clock"] = lower.right_ms - 120'000;
      board.running = false;
      board.Run(5);
      for (int stretch = 1; stretch <= 3; ++stretch) {
        board.fields["period"] = stretch <= dark ? std::optional<int64_t>() : std::optional<int64_t>(1);
        board.running = true;
        board.Run(lower.stretch);
        board.running = false;
        board.Run(5);
      }
      const std::string which = std::string(", the clock read lower ") + lower.what + ", the period unread through " +
          std::to_string(dark) + " stretches";
      const auto events = board.Events();
      Equal(
          Of(events, "period-start").size(),
          size_t(1),
          "a clock read lower twice after an unread reset starts no period" + which);
      const auto ends = Of(events, "period-end");
      Equal(ends.size(), size_t(1), "and the period in hand ends once after it" + which);
      Equal(ends[0].id, "period-end:1", "as itself" + which);
      Equal(PlaySeconds(events), 100.0 + 2 * lower.stretch, "with the play of its second and third stretch" + which);
    }
  }
  // Only a reset that went unread is one. A clock put right with every reading there is none, to more or to less,
  // and neither is a whistle that is read, standing or once on either side of unread readings, before the clock is
  // put right: the period's clock is put right from 3:20 with the next reading, read for a second, and 30 s of
  // play go unread before a whistle that is seen standing. The period in hand goes on, with its digit unread
  // through two or all three of the stretches that play it out. The first of them, right after the unread
  // readings, is no play, and the two after its whistle are the period's, with its end.
  struct Read {
    const char* what;
    int stood; // Seconds the whistle's 3:20 is read standing before the clock is put right, or none.
    int unread; // Seconds unread at the whistle before its 3:20 is read once more, or none.
    int64_t right_ms; // What the clock is put right to.
    int first; // Seconds of the first of the three stretches; the other two are of 60 s.
  };
  for (const Read& read :
       {Read{"from 3:20 to 3:30", 0, 0, 210'000, 60},
        Read{"from 3:20 to 3:10", 0, 0, 190'000, 40},
        Read{"to 3:30 from a 3:20 seen standing", 5, 0, 210'000, 60},
        Read{"to 3:30 from a 3:20 read on either side of unread readings", 0, 15, 210'000, 60}}) {
    for (const int dark : {2, 3}) {
      Board board = Game(300'000);
      board.Run(10);
      board.running = true;
      board.Run(100);
      board.running = false;
      board.Run(read.stood);
      if (read.unread) {
        board.Unread(read.unread);
        board.Emit();
      }
      board.fields["game_clock"] = read.right_ms;
      board.Run(1);
      board.running = true;
      board.Unread(30);
      board.running = false;
      board.Run(5);
      for (int stretch = 1; stretch <= 3; ++stretch) {
        board.fields["period"] = stretch <= dark ? std::optional<int64_t>() : std::optional<int64_t>(1);
        board.running = true;
        board.Run(stretch == 1 ? read.first : 60);
        board.running = false;
        board.Run(5);
      }
      const std::string which = std::string(", the clock put right ") + read.what + ", the period unread through " +
          std::to_string(dark) + " stretches";
      const auto events = board.Events();
      Equal(
          Of(events, "period-start").size(),
          size_t(1),
          "a clock put right with its reading there starts no period" + which);
      const auto ends = Of(events, "period-end");
      Equal(ends.size(), size_t(1), "and the period in hand ends once after it" + which);
      Equal(ends[0].id, "period-end:1", "as itself" + which);
      Equal(PlaySeconds(events), 100.0 + 60.0 + 60.0, "with the play of its second and third stretch" + which);
    }
  }
  // The same count where it was a timeout's: the clock is set back to what period 1 had left, and the board
  // names period 1 again. The period that ended unseen goes on from there, with no second start, also where the
  // count's readings after its 1:00 went unread.
  for (const int unread : {0, 20}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.running = false;
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    board.Emit();
    board.running = true;
    board.Unread(unread);
    board.Run(60 - unread);
    board.Run(2);
    board.fields["period"] = 1;
    board.fields["game_clock"] = 20'000;
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.Run(5);
    const std::string which = ", the count's next " + std::to_string(unread) + " s unread";
    const auto events = board.Events();
    Equal(
        Of(events, "period-start").size(),
        size_t(1),
        "a period that ended unseen before a count has one start" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "it ends once" + which);
    Equal(ends[0].id, "period-end:1", "as itself, where the board names it again after the count" + which);
    Equal(PlaySeconds(events), 100.0 + 20.0, "with its play before the count and after it" + which);
  }
  // The minute of such a count read once, unread while it still shows and then seen standing is a minute seen
  // standing: the period in hand goes on, as above.
  {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(60);
    board.Unread(30);
    board.running = false;
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 180'000;
    board.Emit();
    board.Unread(15);
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.running = false;
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.running = false;
    board.Run(5);
    const auto events = board.Events();
    Equal(Of(events, "period-start").size(), size_t(1), "an unnamed count from a minute that stood unread starts none");
    Equal(PlaySeconds(events), 60.0 + 20.0, "and the period in hand goes on after it");
  }
  // A count from a minute seen standing that goes unread whole, to its 0:00: the period in hand goes on through it
  // too. Another minute then stands and runs with no period named, which starts none, and what is played after the
  // whistle that follows is the period's in hand. The clock ran down to that 0:00, which no reset left it at: the
  // same where readings go unread once more after it.
  for (const int after : {0, 15}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.Unread(22);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    board.Run(5);
    board.running = true;
    board.Unread(60);
    board.Run(2);
    board.Unread(after);
    board.fields["game_clock"] = 120'000;
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.running = false;
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.running = false;
    board.Run(5);
    const std::string which = ", " + std::to_string(after) + " s unread after the count's 0:00";
    const auto events = board.Events();
    Equal(Of(events, "period-start").size(), size_t(1), "counts from minutes seen standing start no period" + which);
    Equal(PlaySeconds(events), 100.0 + 20.0, "and the period in hand goes on after them" + which);
  }
  // The same count where it was a timeout's: the game clock comes back at a whole minute, seen standing with the
  // period lit, and the period goes unread while the clock runs, through two of the three stretches that play it
  // out or through all three. The period in hand goes on: the stretches after the first whistle are its play and
  // its 0:00 is its end, with readings unread after the count's 0:00 as without.
  for (const int after : {0, 15}) {
    for (const int dark : {2, 3}) {
      Board board = Game(300'000);
      board.Run(10);
      board.running = true;
      board.Run(230);
      board.Unread(10);
      board.running = false;
      board.Unread(5);
      board.fields["period"] = std::nullopt;
      board.fields["game_clock"] = 120'000;
      board.Run(5);
      board.running = true;
      board.Unread(120);
      board.Run(2);
      board.Unread(after);
      board.fields["period"] = 1;
      board.fields["game_clock"] = 60'000;
      board.Run(5);
      for (int stretch = 1; stretch <= 3; ++stretch) {
        board.fields["period"] = stretch <= dark ? std::optional<int64_t>() : std::optional<int64_t>(1);
        board.running = true;
        board.Run(20);
        board.running = false;
        board.Run(5);
      }
      const std::string which = ", " + std::to_string(after) +
          " s unread after the count's 0:00 and the period unread through " + std::to_string(dark) + " stretches";
      const auto events = board.Events();
      Equal(
          Of(events, "period-start").size(),
          size_t(1),
          "a timeout's count from a minute seen standing starts no period" + which);
      const auto ends = Of(events, "period-end");
      Equal(ends.size(), size_t(1), "the period in hand ends once after it" + which);
      Equal(ends[0].id, "period-end:1", "as itself" + which);
      Equal(PlaySeconds(events), 230.0 + 20.0 + 20.0, "with its play after the first whistle that follows" + which);
    }
  }
  // A count that went unread whole after the one reading of its minute, where it was a timeout's and the period's
  // clock comes back at a whole minute with the period named: the period goes on from there, with no second start.
  {
    Board board = Game(300'000);
    board.Run(10);
    board.running = true;
    board.Run(240);
    board.running = false;
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 120'000;
    board.Emit();
    board.running = true;
    board.Unread(120);
    board.Run(2);
    board.fields["period"] = 1;
    board.fields["game_clock"] = 60'000;
    board.Run(5);
    board.running = true;
    board.Run(60);
    board.Run(5);
    const auto events = board.Events();
    Equal(
        Of(events, "period-start").size(), size_t(1), "a period that ended unseen before an unread count starts once");
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "and ends once");
    Equal(ends[0].id, "period-end:1", "as itself, where the board names it again at a whole minute");
    Equal(PlaySeconds(events), 240.0 + 60.0, "with its play before the count and after it");
  }
  // Where the board is not read to name the period again before its 0:00, nothing tells such a timeout from the
  // count between two periods: the period has no end, and what it plays after the count is no play, in the
  // stretch that follows the clock's return and in the one after a whistle. A limit.
  {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.running = false;
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 60'000;
    board.Emit();
    board.running = true;
    board.Run(60);
    board.Run(2);
    board.fields["game_clock"] = 20'000;
    board.Run(5);
    board.running = true;
    board.Run(10);
    board.running = false;
    board.Run(5);
    board.running = true;
    board.Run(10);
    board.Run(5);
    const auto events = board.Events();
    Equal(Of(events, "period-end").size(), size_t(0), "a period that ended unseen and is not named again has no end");
    Equal(PlaySeconds(events), 100.0, "and what it plays after the count is not counted");
  }
  // A timeout counted down from no whole minute after a reset that went unread reads the same way, whether its
  // first value is seen standing or read once. A limit.
  for (const int stand : {0, 5}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(100);
    board.running = false;
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 30'000;
    if (stand)
      board.Run(stand);
    else
      board.Emit();
    board.running = true;
    board.Run(30);
    board.Run(2);
    board.fields["game_clock"] = 20'000;
    board.Run(5);
    board.running = true;
    board.Run(10);
    board.running = false;
    board.Run(5);
    board.running = true;
    board.Run(10);
    board.Run(5);
    const std::string which = ", its 0:30 read for " + std::to_string(stand) + " s";
    const auto events = board.Events();
    Equal(
        Of(events, "period-end").size(),
        size_t(0),
        "a period that an unnamed count from no whole minute ended has no end" + which);
    Equal(PlaySeconds(events), 100.0, "and what it plays after the count is not counted" + which);
  }
  // The period's own clock, read once at the value a reset that went unread left it at, before more goes unread:
  // put right to no whole minute and played on; put right to no whole minute and then, a second time, to more; or
  // put right to a whole minute and then to a lower one. Nothing tells any of them from a count read once, and the
  // period in hand ends unseen: it goes on where the board names it again, here in the third stretch, and what is
  // played before that is not counted. A limit.
  struct Right {
    const char* what;
    int played;
    int64_t first_ms;
    bool played_on;
    int64_t stands_ms;
  };
  for (const Right& right :
       {Right{"put right from 4:40 to 4:50 and played on", 20, 290'000, true, 240'000},
        Right{"put right from 3:20 to 3:30 and then to 4:00", 100, 210'000, false, 240'000},
        Right{"put right from 3:20 to 4:00 and then to 3:00", 100, 240'000, false, 180'000}}) {
    Board board = Game(300'000);
    board.Run(10);
    board.running = true;
    board.Run(right.played);
    board.running = false;
    board.Unread(15);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = right.first_ms;
    board.Emit();
    board.running = right.played_on;
    board.Unread(50);
    board.running = false;
    board.fields["game_clock"] = right.stands_ms;
    board.Run(5);
    const int last = static_cast<int>(right.stands_ms / 1000) - 120;
    for (int stretch = 1; stretch <= 3; ++stretch) {
      if (stretch == 3)
        board.fields["period"] = 1;
      board.running = true;
      board.Run(stretch == 3 ? last : 60);
      board.running = false;
      board.Run(5);
    }
    const std::string which = std::string(", the period's clock ") + right.what + " while nothing was read";
    const auto events = board.Events();
    Equal(
        Of(events, "period-start").size(),
        size_t(1),
        "a period whose clock was read once after an unread reset starts once" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "and ends once" + which);
    Equal(ends[0].id, "period-end:1", "as itself, where the board names it again" + which);
    Equal(
        PlaySeconds(events),
        right.played + static_cast<double>(last),
        "with the play the board names it for, and none before that" + which);
  }
  // Where the whole minute of such a count is seen standing, the clock was set as far as the readings show, and
  // the period in hand goes on through the count: play after it that the board names no period for is its play.
  // The same where the count's first seconds go unread after the stand.
  for (const int unread : {0, 15}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(60);
    board.Unread(30);
    board.running = false;
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = 180'000;
    board.Run(5);
    board.running = true;
    board.Unread(unread);
    board.Run(20);
    board.running = false;
    board.Run(5);
    board.running = true;
    board.Run(20);
    board.running = false;
    board.Run(5);
    const std::string which = ", the count's first " + std::to_string(unread) + " s unread";
    const auto events = board.Events();
    Equal(
        Of(events, "period-start").size(),
        size_t(1),
        "an unnamed count from a minute seen standing starts none" + which);
    Equal(PlaySeconds(events), 60.0 + 20.0, "and the period in hand goes on after it" + which);
  }
}

void ClockPutRightWhereThePeriodIsReadLate() {
  // Period 2: the clock is put right to 8:00 at a whistle, a whole minute, while the period digit goes unread for
  // fifty seconds. The board names the period again while the play goes on, and it is the one in hand.
  Board board = Game(600'000);
  board.fields["period"] = 2;
  board.text.clear();
  board.Emit();
  board.Run(10);
  board.running = true;
  board.Run(130); // 7:50
  board.running = false;
  board.Run(5);
  board.fields["game_clock"] = 480'000;
  board.fields["period"] = std::nullopt;
  board.Run(10);
  board.running = true;
  board.Run(40);
  board.fields["period"] = 2;
  board.Run(440);
  board.Run(5);
  const auto events = board.Events();
  Equal(Of(events, "period-start").size(), size_t(1), "the clock put right starts no period");
  const auto ends = Of(events, "period-end");
  Equal(ends.size(), size_t(1), "the period ends");
  Equal(ends[0].id, "period-end:2", "as the period it was");
  Equal(PlaySeconds(events), 130.0 + 480.0, "and all its play counts");
  // A board that names no period for the rest of that play: a countdown of something else, and no play.
  Board dark = Game(600'000);
  dark.Run(10);
  dark.running = true;
  dark.Run(130);
  dark.running = false;
  dark.Run(5);
  dark.fields["game_clock"] = 480'000;
  dark.fields["period"] = std::nullopt;
  dark.Run(10);
  dark.running = true;
  dark.Run(480);
  dark.Run(5);
  Equal(PlaySeconds(dark.Events()), 130.0, "a clock set to a whole minute that runs unnamed is no play");
  Equal(Of(dark.Events(), "period-end").size(), size_t(0), "and its 0:00 ends nothing");
  // Three seconds of play after the clock was put right, with the period digit unread: too short to say that the
  // board names no period, so they count.
  Board brief = Game(600'000);
  brief.Run(10);
  brief.running = true;
  brief.Run(130);
  brief.running = false;
  brief.Run(5);
  brief.fields["game_clock"] = 475'000;
  brief.fields["period"] = std::nullopt;
  brief.Run(5);
  brief.running = true;
  brief.Run(3);
  brief.running = false;
  brief.Run(5);
  brief.fields["period"] = 1;
  brief.Run(5);
  brief.running = true;
  brief.Run(472);
  brief.Run(5);
  Equal(PlaySeconds(brief.Events()), 130.0 + 3.0 + 472.0, "a faceoff and a whistle while the period goes unread");
  // Twenty seconds of play after an ordinary whistle, the clock not set, with the period digit unread throughout:
  // nothing says that the board counts anything else, and the play is the period's in hand.
  Board plain = Game(600'000);
  plain.Run(10);
  plain.running = true;
  plain.Run(130);
  plain.running = false;
  plain.Run(5);
  plain.fields["period"] = std::nullopt;
  plain.Run(5);
  plain.running = true;
  plain.Run(20);
  plain.running = false;
  plain.Run(5);
  plain.fields["period"] = 1;
  plain.Run(5);
  plain.running = true;
  plain.Run(450);
  plain.Run(5);
  Equal(PlaySeconds(plain.Events()), 130.0 + 20.0 + 450.0, "play of a clock that was not set, the period unread");
}

void WhatTheClockDidBeforeEarlierPlaySaysNothingOfLaterPlay() {
  // What the clock did before play that came earlier says nothing of what follows that play. Each board but the
  // third has 20 s of play after an ordinary whistle during which the period digit is unread, for longer than
  // `period_named_seconds`; the third has a countdown after a period's end.

  // Period 2 begins from a clock set back to 10:00. Later the clock stops at 8:00, a whole minute, and runs on.
  Board second = Game(120'000);
  second.Run(10);
  second.running = true;
  second.Run(120);
  second.Run(5);
  second.fields["period"] = 2;
  second.fields["game_clock"] = 600'000;
  second.Run(10);
  second.running = true;
  second.Run(120);
  second.running = false;
  second.Run(5);
  second.fields["period"] = std::nullopt;
  second.Run(5);
  second.running = true;
  second.Run(20);
  second.running = false;
  second.Run(15);
  second.fields["period"] = 2;
  second.Run(5);
  second.running = true;
  second.Run(460);
  second.Run(5);
  Equal(
      PlaySeconds(second.Events()),
      120.0 + 120.0 + 20.0 + 460.0,
      "play from a whole minute in a period that began with the clock set back");
  Equal(Of(second.Events(), "period-end").size(), size_t(2), "both periods end");

  // The readings stop in period 1 and come back in period 2's play, with the clock higher than it was.
  Board unread = Game(120'000);
  unread.Run(10);
  unread.running = true;
  unread.Run(60);
  unread.Unread(200);
  unread.fields["period"] = 2;
  unread.fields["game_clock"] = 500'000;
  unread.running = true;
  unread.Run(60);
  unread.running = false;
  unread.Run(5);
  unread.fields["period"] = std::nullopt;
  unread.Run(5);
  unread.running = true;
  unread.Run(20);
  unread.running = false;
  unread.Run(15);
  unread.fields["period"] = 2;
  unread.Run(5);
  unread.running = true;
  unread.Run(420);
  unread.Run(5);
  Equal(
      PlaySeconds(unread.Events()),
      60.0 + 59.0 + 20.0 + 420.0,
      "play in a period whose start went unread with the clock's reset");

  // Twenty seconds of period 1 go unread in play, and it ends. Then the board counts 45 s down, which is no whole
  // minute, with its period digit lit: no period is open, and that is no play.
  Board gap = Game(120'000);
  gap.Run(10);
  gap.running = true;
  gap.Run(30);
  gap.Unread(20);
  gap.Run(70);
  gap.Run(5);
  gap.fields["game_clock"] = 45'000;
  gap.Run(5);
  gap.running = true;
  gap.Run(45);
  gap.Run(5);
  Equal(PlaySeconds(gap.Events()), 30.0 + 69.0, "a countdown after a period that had unread readings in it");
  Equal(Of(gap.Events(), "period-end").size(), size_t(1), "and its 0:00 ends nothing");

  // Twenty seconds of period 1 go unread in play. The play the readings come back in is named, and counts. After
  // the next whistle the digit is unread through 20 s of play: the readings that went unread came before the play
  // that came earlier, and this play is the period's.
  Board earlier = Game(600'000);
  earlier.Run(10);
  earlier.running = true;
  earlier.Run(30);
  earlier.Unread(20);
  earlier.Run(70);
  earlier.running = false;
  earlier.Run(5);
  earlier.fields["period"] = std::nullopt;
  earlier.Run(5);
  earlier.running = true;
  earlier.Run(20);
  earlier.running = false;
  earlier.Run(15);
  earlier.fields["period"] = 1;
  earlier.Run(5);
  earlier.running = true;
  earlier.Run(460);
  earlier.Run(5);
  Equal(
      PlaySeconds(earlier.Events()),
      30.0 + 69.0 + 20.0 + 460.0,
      "play after a whistle that followed play read after unread readings, the period unread");

  // Two seconds are put back on the clock at a whistle while the period digit is unread, and stay unread through
  // the 20 s of play that follow: by the rule that is a countdown of something else. After the next whistle the
  // digit is still unread: nothing says that the board counts anything else then, and that play is the period's.
  Board put_right = Game(600'000);
  put_right.Run(10);
  put_right.running = true;
  put_right.Run(130);
  put_right.running = false;
  put_right.Run(5);
  put_right.fields["game_clock"] = 472'000;
  put_right.fields["period"] = std::nullopt;
  put_right.Run(5);
  put_right.running = true;
  put_right.Run(20);
  put_right.running = false;
  put_right.Run(5);
  put_right.running = true;
  put_right.Run(20);
  put_right.running = false;
  put_right.Run(15);
  put_right.fields["period"] = 1;
  put_right.Run(5);
  put_right.running = true;
  put_right.Run(432);
  put_right.Run(5);
  Equal(
      PlaySeconds(put_right.Events()),
      130.0 + 20.0 + 432.0,
      "play after a whistle that followed play taken for a countdown, the period unread");
}

void ATimeoutIsKnownThroughUnreadReadingsAndMoreThanOnce() {
  // The first seconds of a timeout's countdown go unread, for longer than `gap_seconds`: the clock that stood at
  // 2:00 is next read counting something else down. It stood all the while. A goal is entered in the countdown.
  for (const int unread : {12, 20, 40}) {
    Board board = StoppedAfter(180);
    board.fields["period"] = std::nullopt;
    board.Unread(unread);
    board.fields["game_clock"] = 60'000 - unread * 1000;
    CountDown(board, 4);
    board.fields["home_score"] = 1;
    CountDown(board, 56 - unread);
    board.Run(3);
    board.fields["period"] = 1;
    board.fields["game_clock"] = 120'000;
    board.Run(5);
    board.running = true;
    board.Run(120);
    board.running = false;
    board.Run(5);
    const std::string which = ", the countdown's first " + std::to_string(unread) + " s unread";
    const auto events = board.Events();
    Equal(PlaySeconds(events), 300.0, "the countdown is no play" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "its 0:00 ends no period" + which);
    Equal(ends[0].time_ns, (200 + 60 + 8 + 120) * kSecond, "the period ends where its own clock does" + which);
    const auto goals = Of(events, "goal");
    Equal(goals.size(), size_t(1), "goals" + which);
    Equal(goals[0].time_ns, 190 * kSecond, "a goal in it is anchored at the whistle" + which);
    Equal(goals[0].clock_ms, std::optional<int64_t>(120'000), "with the game clock that stood" + which);
  }
  // Two timeouts in one stoppage, the second one to three seconds after the first, on a board that keeps its
  // period lit: the clock is read standing at the value it left for that long between them.
  for (const int between : {1, 2, 3}) {
    Board twice = StoppedAfter(180);
    for (int timeout = 0; timeout < 2; ++timeout) {
      twice.fields["game_clock"] = 60'000;
      CountDown(twice, 60);
      twice.Run(3);
      twice.fields["game_clock"] = 120'000;
      twice.Run(between);
    }
    twice.Run(4);
    twice.running = true;
    twice.Run(120);
    twice.running = false;
    twice.Run(5);
    const std::string which = ", " + std::to_string(between) + " s apart";
    const auto events = twice.Events();
    Equal(PlaySeconds(events), 300.0, "two countdowns in one stoppage are no play" + which);
    const auto ends = Of(events, "period-end");
    Equal(ends.size(), size_t(1), "and their 0:00 ends no period" + which);
    Equal(
        ends[0].time_ns,
        (200 + 2 * (63 + between) + 4 + 120) * kSecond,
        "the period ends where its own clock does" + which);
    Equal(Of(events, "period-start").size(), size_t(1), "and none starts" + which);
  }

  // A countdown of which one reading is read, in its middle, and a goal that is on the board when the clock is
  // read again at the value it left: one reading of something else is enough to know the timeout by.
  Board once = StoppedAfter(180);
  once.Unread(25);
  once.fields["period"] = std::nullopt;
  once.fields["game_clock"] = 35'000;
  once.Run(1);
  once.Unread(30);
  once.fields["period"] = 1;
  once.fields["game_clock"] = 120'000;
  once.fields["home_score"] = 1;
  once.Run(5);
  once.running = true;
  once.Run(120);
  once.running = false;
  once.Run(5);
  const auto read_once = once.Events();
  Equal(PlaySeconds(read_once), 300.0, "a countdown read once is no play");
  Equal(Of(read_once, "period-end").size(), size_t(1), "and ends no period");
  const auto goals = Of(read_once, "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].seen_ns, 257 * kSecond, "the goal is seen where the readings come back");
  Equal(goals[0].time_ns, 190 * kSecond, "and anchored at the whistle before the timeout");
  Equal(goals[0].clock_ms, std::optional<int64_t>(120'000), "with the game clock that stood");
}

void ACountdownAfterAPeriodsEndIsNoTimeout() {
  // A two-minute period ends. The board counts a minute down with its period dark, a goal is entered in it, and
  // after half a minute the scorer clears the clock to 0:00. The clock is back at the value it stood at, as after
  // a timeout, but a clock that stood at nothing left had no period to go back to: the goal is entered while the
  // clock counts, at no stop.
  Board board = Game(120'000);
  board.Run(10);
  board.running = true;
  board.Run(120); // 0:00 at second 130
  board.Run(5);
  board.fields["period"] = std::nullopt;
  board.fields["game_clock"] = 60'000;
  CountDown(board, 21);
  board.fields["home_score"] = 1;
  CountDown(board, 9);
  board.fields["game_clock"] = 0;
  board.Run(5);
  board.fields["period"] = 2;
  board.fields["game_clock"] = 120'000;
  board.Run(5);
  board.running = true;
  board.Run(120);
  board.Run(5);
  const auto events = board.Events();
  const auto goals = Of(events, "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].seen_ns, 157 * kSecond, "the goal is entered in the countdown");
  Check(!goals[0].at_clock_stop, "which is no stop of the game clock");
  Equal(goals[0].time_ns, (157 - 5) * kSecond, "so it is placed by the board's change");
  Equal(goals[0].clock_ms, std::optional<int64_t>(38'000), "with the clock the board showed");
  Equal(PlaySeconds(events), 240.0, "the countdown is no play");
  Equal(Of(events, "period-end").size(), size_t(2), "and ends no period");
}

void APeriodStartsWhereItsFirstSecondsGoUnread() {
  // The clock stands at 2:00 for a period, and the first quarter of a minute of its play goes unread: the readings
  // come back with 1:44 and the period named. The period starts from the whole minute the clock stood at, where the
  // readings come back and at a time that is not known. So for a timeline's first period and for one after another.
  // The same where forty seconds go unread, longer than the board is given to name a period: the board names it
  // with the first reading that comes back.
  for (const int kind : {0, 1, 2, 3}) {
    const bool second = kind & 1;
    const int unread = kind & 2 ? 40 : 15;
    Board board = Game(120'000);
    if (second) {
      board.Run(10);
      board.running = true;
      board.Run(120);
      board.Run(5);
      board.fields["period"] = 2;
      board.fields["game_clock"] = 120'000;
    }
    board.Run(10);
    const int64_t stood_until = board.second;
    board.running = true;
    board.Unread(unread);
    board.Run(120 - unread);
    board.Run(5);
    const std::string which = std::string(second ? ", the second period" : ", the first period") + ", " +
        std::to_string(unread) + " s unread";
    const auto events = board.Events();
    const auto starts = Of(events, "period-start");
    Equal(starts.size(), size_t(second ? 2 : 1), "a period whose first seconds went unread starts" + which);
    Equal(starts.back().id, std::string(second ? "period-start:2" : "period-start:1"), "as the board names it" + which);
    Equal(starts.back().time_ns, (stood_until + unread + 1) * kSecond, "where the readings come back" + which);
    Check(starts.back().uncertain, "at a time that is not known" + which);
    Equal(starts.back().clock_ms, std::optional<int64_t>(120'000), "from the whole minute it stood at" + which);
    Equal(PlaySeconds(events), (second ? 120.0 : 0.0) + 119.0 - unread, "its play counts from there" + which);
    Equal(Of(events, "period-end").size(), size_t(second ? 2 : 1), "and it ends" + which);
  }
  // The second period's clock is set and read at 2:00 twice, for less than a stand takes, before the readings
  // stop. With no period in hand that is enough: the clock was set to that whole minute.
  Board briefly = Game(120'000);
  briefly.Run(10);
  briefly.running = true;
  briefly.Run(120);
  briefly.Run(5);
  briefly.fields["period"] = 2;
  briefly.fields["game_clock"] = 120'000;
  briefly.Run(2);
  briefly.running = true;
  briefly.Unread(15);
  briefly.Run(105);
  briefly.Run(5);
  const auto brief_starts = Of(briefly.Events(), "period-start");
  Equal(brief_starts.size(), size_t(2), "a period whose clock was read only briefly before its start went unread");
  Equal(brief_starts[1].id, "period-start:2", "starts as the board names it");
  Check(brief_starts[1].uncertain, "at a time that is not known");
  Equal(PlaySeconds(briefly.Events()), 120.0 + 104.0, "and its play counts from where the readings come back");
  // The first nine seconds of the period's play and the whistle after them go unread: the readings come back with
  // the clock standing at 1:51. The period starts all the same, and its play counts from the next faceoff.
  for (const bool second : {false, true}) {
    Board board = Game(120'000);
    if (second) {
      board.Run(10);
      board.running = true;
      board.Run(120);
      board.Run(5);
      board.fields["period"] = 2;
      board.fields["game_clock"] = 120'000;
    }
    board.Run(10);
    const int64_t stood_until = board.second;
    board.running = true;
    board.Unread(9);
    board.running = false;
    board.Unread(6);
    board.Run(10);
    board.running = true;
    board.Run(111);
    board.Run(5);
    const std::string which = second ? ", the second period" : ", the first period";
    const auto events = board.Events();
    const auto starts = Of(events, "period-start");
    Equal(starts.size(), size_t(second ? 2 : 1), "a period whose first play and whistle went unread starts" + which);
    Equal(starts.back().time_ns, (stood_until + 16) * kSecond, "where the readings come back" + which);
    Check(starts.back().uncertain, "at a time that is not known" + which);
    Equal(starts.back().clock_ms, std::optional<int64_t>(120'000), "from the whole minute it stood at" + which);
    Equal(PlaySeconds(events), (second ? 120.0 : 0.0) + 111.0, "its play counts from the next faceoff" + which);
    Equal(Of(events, "period-end").size(), size_t(second ? 2 : 1), "and it ends" + which);
  }
  // The second period's clock is set with every reading there, and the readings come back in play with its digit
  // still dark, seven seconds before a whistle. The board shows the period in the stoppage, twenty-six seconds
  // after the clock began to run: that names the period, and the seven seconds are its play, though no period was
  // named in them.
  Board dark = Game(120'000);
  dark.Run(10);
  dark.running = true;
  dark.Run(120);
  dark.Run(5);
  dark.fields["period"] = std::nullopt;
  dark.fields["game_clock"] = 120'000;
  dark.Run(10);
  dark.running = true;
  dark.Unread(15);
  dark.Run(8);
  dark.running = false;
  dark.Run(2);
  dark.fields["period"] = 2;
  dark.Run(5);
  dark.running = true;
  dark.Run(97);
  dark.Run(5);
  Equal(Of(dark.Events(), "period-start").size(), size_t(2), "a period named in the stoppage after its first play");
  Equal(PlaySeconds(dark.Events()), 120.0 + 7.0 + 97.0, "has that play, though the board named none in it");
  // Where the clock began to run is its own account: the readings stop while it stands at 2:00, and it runs for
  // only the last ten of forty unread seconds. The board shows the period ten seconds after the readings come
  // back, twenty-one after the clock began: within the time it is given.
  Board waited = Game(120'000);
  waited.Run(10);
  waited.running = true;
  waited.Run(120);
  waited.Run(5);
  waited.fields["period"] = std::nullopt;
  waited.fields["game_clock"] = 120'000;
  waited.Run(10);
  waited.Unread(30);
  waited.running = true;
  waited.Unread(10);
  waited.Run(10);
  waited.fields["period"] = 2;
  waited.Run(99);
  waited.Run(5);
  Equal(Of(waited.Events(), "period-start").size(), size_t(2), "a period named in time of where its clock began");
  Equal(PlaySeconds(waited.Events()), 120.0 + 109.0, "has its play from where the readings come back");
  // The board shows the period ten seconds later than that, more than `period_named_seconds` after the clock began
  // to run: no period starts from the clock's whole minute, as for a start that was read.
  Board late = Game(120'000);
  late.Run(10);
  late.running = true;
  late.Run(120);
  late.Run(5);
  late.fields["period"] = std::nullopt;
  late.fields["game_clock"] = 120'000;
  late.Run(10);
  late.running = true;
  late.Unread(15);
  late.Run(8);
  late.running = false;
  late.Run(12);
  late.fields["period"] = 2;
  late.Run(5);
  late.running = true;
  late.Run(97);
  late.Run(5);
  Equal(Of(late.Events(), "period-start").size(), size_t(1), "a period named too long after its clock began to run");
  Equal(PlaySeconds(late.Events()), 120.0 + 97.0, "starts nowhere, and its play counts from the next faceoff");
  // With a period in hand and 0:30 left, the board sets its clock to 1:00 with no period shown, and the start of
  // that countdown goes unread. The board names no period for it: a countdown of something else, which is no play
  // and whose 0:00 ends nothing. It comes back too late for a timeout.
  Board counted = Game(300'000);
  counted.Run(10);
  counted.running = true;
  counted.Run(270);
  counted.running = false;
  counted.Run(5);
  counted.fields["period"] = std::nullopt;
  counted.fields["game_clock"] = 60'000;
  counted.Run(5);
  counted.running = true;
  counted.Unread(15);
  counted.Run(45);
  counted.Run(5);
  counted.fields["period"] = 1;
  counted.fields["game_clock"] = 30'000;
  counted.Run(5);
  counted.running = true;
  counted.Run(30);
  counted.Run(5);
  auto brief_timeouts = Settings();
  brief_timeouts.timeout_ns = 30 * kSecond;
  const auto no_play = counted.Events(brief_timeouts);
  Equal(PlaySeconds(no_play), 270.0 + 30.0, "a countdown from a whole minute whose start went unread is no play");
  Equal(Of(no_play, "period-end").size(), size_t(1), "and its 0:00 ends no period");
  Equal(Of(no_play, "period-end").at(0).time_ns, 390 * kSecond, "the period ends where its own clock does");
  // Play after a whistle at 1:00 in a period whose start was not found, the faceoff unread: the clock was not set
  // to that whole minute, so no period starts there.
  Board faceoff = Game(120'000);
  faceoff.fields["period"] = std::nullopt;
  faceoff.text.clear();
  faceoff.Emit();
  faceoff.running = true;
  faceoff.Run(60);
  faceoff.running = false;
  faceoff.fields["period"] = 1;
  faceoff.Run(10);
  faceoff.running = true;
  faceoff.Unread(15);
  faceoff.Run(45);
  faceoff.Run(5);
  Equal(Of(faceoff.Events(), "period-start").size(), size_t(0), "a clock that was not set starts no period unread");
  Equal(PlaySeconds(faceoff.Events()), 44.0, "and its play counts for the period the board names");
  // After a period the board counts two and a half minutes down while it already names the next one, and the start
  // of that countdown goes unread: it stood at no whole minute, so no period starts and it is no play.
  Board between = Game(60'000);
  between.Run(10);
  between.running = true;
  between.Run(62);
  between.Run(10);
  between.fields["game_clock"] = 150'000;
  between.fields["period"] = 2;
  between.Run(10);
  between.running = true;
  between.Unread(15);
  between.Run(40);
  Equal(Of(between.Events(), "period-start").size(), size_t(1), "a clock that stood between two minutes starts none");
  Equal(between.Events().play.size(), size_t(1), "and its countdown is no play, its start unread or not");
  // A clock that comes back lower than the unread time accounts for was set meanwhile, and did not run from the
  // whole minute it stood at: that play is the period's the board names, and has no start.
  Board set = Game(120'000);
  set.Run(10);
  set.Unread(15);
  set.fields["game_clock"] = 50'000;
  set.running = true;
  set.Run(50);
  set.Run(5);
  Equal(Of(set.Events(), "period-start").size(), size_t(0), "a clock set while nothing was read starts no period");
  Equal(PlaySeconds(set.Events()), 49.0, "and its play counts for the period the board names");
  // A timeline whose one reading of 2:00 is followed, a quarter of a minute later, by a clock that runs: the clock
  // was not seen standing, so the timeline opens in play, which has no start.
  Board opens = Game(120'000);
  opens.running = true;
  opens.Unread(15);
  opens.Run(105);
  opens.Run(5);
  Equal(Of(opens.Events(), "period-start").size(), size_t(0), "a whole minute that was not seen standing starts none");
  Equal(PlaySeconds(opens.Events()), 104.0, "and the play is the period's the board names");
}

void APeriodGoesOnAfterATimeoutWhoseStartWentUnread() {
  // A five-minute period. Readings stop two seconds before a whistle with 0:30 left and come back in a timeout's
  // countdown, on a board that shows no period while it counts: the clock is higher than it was, a reset that went
  // unread, and with no period named the period in hand is taken to have ended. Then the clock is put back to 0:30
  // with the period named, `named` here: where that is the period that was in hand, it goes on.
  const auto after_timeout = [](int64_t named, bool then_counts_with_it_lit, int left = 30) {
    Board board = Game(300'000);
    board.Run(10);
    board.running = true;
    board.Run(298 - left);
    board.Unread(2);
    board.running = false;
    board.Unread(10);
    board.fields["period"] = std::nullopt;
    board.fields["game_clock"] = (left + 30) * 1000; // the countdown, read from above the clock to below it
    CountDown(board, 50);
    board.Run(3);
    board.fields["period"] = named;
    board.fields["game_clock"] = left * 1000;
    board.Run(5);
    board.running = true;
    board.Run(left);
    board.Run(5);
    if (then_counts_with_it_lit) {
      // After the period the board counts two and a half minutes down with its period still lit.
      board.fields["game_clock"] = 150'000;
      board.Run(5);
      board.running = true;
      board.Run(40);
    }
    return board.Events();
  };
  const auto went_on = after_timeout(1, false);
  Equal(PlaySeconds(went_on), 268.0 + 30.0, "the period goes on where the board names it again");
  const auto ends = Of(went_on, "period-end");
  Equal(ends.size(), size_t(1), "and ends");
  Equal(ends[0].id, "period-end:1", "as the period it was");
  Equal(ends[0].time_ns, 378 * kSecond, "where its clock runs out");
  Equal(Of(went_on, "period-start").size(), size_t(1), "without another start");
  // Another period's number is no reason: with no period in hand, a clock set back to no whole minute is a
  // countdown, whatever the board shows.
  const auto another = after_timeout(2, false);
  Equal(PlaySeconds(another), 268.0, "a clock set back while the board names another period is a countdown");
  Equal(Of(another, "period-end").size(), size_t(0), "and its 0:00 ends nothing");
  // Once the period is in hand again nothing is remembered: the countdown after its end is no play, though the
  // board names the same period for it.
  const auto later = after_timeout(1, true);
  Equal(PlaySeconds(later), 268.0 + 30.0, "a countdown after the period's end is no play");
  Equal(Of(later, "period-end").size(), size_t(1), "and ends nothing");
  // The same with two minutes left, a whole minute: the period goes on, and starts no second time.
  const auto whole = after_timeout(1, false, 120);
  Equal(PlaySeconds(whole), 178.0 + 120.0, "the period goes on from a whole minute too");
  Equal(Of(whole, "period-start").size(), size_t(1), "without a second start");
  Equal(Of(whole, "period-end").at(0).id, "period-end:1", "and ends as the period it was");
  const auto whole_other = after_timeout(2, false, 120);
  Equal(Of(whole_other, "period-start").size(), size_t(2), "where the board names another period, that one starts");
  Equal(Of(whole_other, "period-start")[1].id, "period-start:2", "as the board names it");
  // The reset is answered for once the clock is read running. The clock is put right to 4:30 while nothing is read
  // and is read running from there with the period named, which goes on. Later readings go unread while the clock
  // runs, and the period digit is dark from then to the period's end: what is read running right after the unread
  // readings is not counted, and the rest, after a whistle, is the period's in hand, with its end.
  Board board = Game(300'000);
  board.Run(10);
  board.running = true;
  board.Run(60);
  board.running = false;
  board.Unread(15);
  board.fields["game_clock"] = 270'000;
  board.running = true;
  board.Run(30);
  board.Unread(15);
  board.fields["period"] = std::nullopt;
  board.Run(40);
  board.running = false;
  board.Run(5);
  board.running = true;
  board.Run(185);
  board.Run(5);
  const auto ran_on = board.Events();
  Equal(Of(ran_on, "period-start").size(), size_t(1), "a period that went on after an unread reset starts once");
  const auto ran_on_ends = Of(ran_on, "period-end");
  Equal(ran_on_ends.size(), size_t(1), "and ends once, after readings that went unread while it ran");
  Equal(ran_on_ends[0].id, "period-end:1", "as itself");
  Equal(PlaySeconds(ran_on), 60.0 + 29.0 + 185.0, "with its play but for what is read right after the unread readings");
  // What the clock does with no period in hand takes nothing from the period that ended unseen. Readings stop with
  // 3:20 left and come back 15 s later in a count that is read running from 4:49 with no period named, which ends
  // period 1 unseen. Readings go unread again, the clock is at 5:30 for one reading, and 20 s later at 5:10 for one
  // more: a second count, as far as anything shows. The board then names period 1 again, with 3:00 seen standing,
  // and it goes on from there with no second start.
  Board twice = Game(300'000);
  twice.Run(10);
  twice.running = true;
  twice.Run(100);
  twice.running = false;
  twice.Unread(5);
  twice.fields["period"] = std::nullopt;
  twice.fields["game_clock"] = 300'000;
  twice.running = true;
  twice.Unread(10);
  twice.Run(10);
  twice.Unread(30);
  twice.running = false;
  twice.fields["game_clock"] = 330'000;
  twice.Emit();
  twice.running = true;
  twice.Unread(20);
  twice.Emit();
  twice.running = false;
  twice.fields["period"] = 1;
  twice.fields["game_clock"] = 180'000;
  twice.Run(5);
  twice.running = true;
  twice.Run(180);
  twice.Run(5);
  const auto counted_twice = twice.Events();
  Equal(
      Of(counted_twice, "period-start").size(),
      size_t(1),
      "a period that ended unseen starts once, whatever goes unread before the board names it again");
  const auto counted_twice_ends = Of(counted_twice, "period-end");
  Equal(counted_twice_ends.size(), size_t(1), "and ends once");
  Equal(counted_twice_ends[0].id, "period-end:1", "as itself");
  Equal(PlaySeconds(counted_twice), 100.0 + 180.0, "with its play before the two counts and after them");
}

void ACountdownReachedThroughUnreadReadingsIsNoPlay() {
  // A five-minute period. Readings stop in play with 1:00 left. A whistle at 0:52 and the start of a one-minute
  // timeout follow unread, and the readings come back in the timeout's countdown, below where the clock was, with
  // no period shown. Nothing shows that the clock was set, and only a period the board names would tell play from
  // this: it is no play, however little of it is read, and its 0:00 ends nothing. The clock is then put back to
  // 0:52 with the period shown, and the period goes on to its end. `lit`: the first of the readings that come back
  // still shows the period, as a board does in a countdown's first second. That names nothing for a clock that
  // runs on past the confirmation time.
  for (const int read : {39, 3}) {
    for (const bool lit : {false, true}) {
      if (lit && read == 3)
        continue;
      Board board = Game(300'000);
      board.Run(10);
      board.running = true;
      board.Run(240);
      board.Unread(8);
      board.running = false;
      board.Unread(61 - read);
      if (!lit)
        board.fields["period"] = std::nullopt;
      board.fields["game_clock"] = (read + 1) * 1000;
      CountDown(board, 1);
      board.fields["period"] = std::nullopt;
      CountDown(board, read);
      board.Run(3);
      board.fields["period"] = 1;
      board.fields["game_clock"] = 52'000;
      board.Run(5);
      board.running = true;
      board.Run(52);
      board.Run(5);
      const std::string which =
          ", " + std::to_string(read) + " s of the countdown read" + (lit ? ", the period shown in the first" : "");
      const auto events = board.Events();
      Equal(
          PlaySeconds(events),
          240.0 + 52.0,
          "a timeout's countdown reached through unread readings is no play" + which);
      const auto ends = Of(events, "period-end");
      Equal(ends.size(), size_t(1), "and its 0:00 ends nothing" + which);
      Equal(ends[0].id, "period-end:1", "the period in hand ends" + which);
      Equal(ends[0].time_ns, 380 * kSecond, "where its own clock runs out" + which);
      Equal(Of(events, "period-start").size(), size_t(1), "and no period starts" + which);
    }
  }
  // The same across a period's end: readings stop with 0:20 left in a two-minute period and come back in the
  // minute the board counts after it, at 0:19. That countdown is no play and its 0:00 is not the period's end,
  // which went unread; the next period starts as the board names it. `read`: the seconds of that countdown that
  // are read. With none, the readings come back as it shows 0:00, for two readings, the second of them with the
  // next period's number, which a board lights before it sets its clock: a clock that only shows 0:00 played
  // nothing, that number names nothing for it, and the period starts where its own clock runs.
  for (const int read : {19, 0}) {
    Board after = Game(120'000);
    after.Run(10);
    after.running = true;
    after.Run(100);
    after.Unread(66 + 19 - read);
    after.fields["period"] = std::nullopt;
    after.fields["game_clock"] = (read + 1) * 1000;
    CountDown(after, read + 1);
    if (read > 0)
      after.Run(3);
    after.fields["period"] = 2;
    if (read == 0)
      after.Run(1);
    after.fields["game_clock"] = 120'000;
    after.Run(10);
    after.running = true;
    after.Run(120);
    after.Run(5);
    const std::string which = ", " + std::to_string(read) + " s of the countdown read";
    const auto events = after.Events();
    std::vector<std::string> ids;
    for (const auto& event : events.events)
      ids.push_back(event.id);
    Equal(
        ids,
        std::vector<std::string>({"period-start:1", "period-start:2", "period-end:2"}),
        "the countdown after a period, reached through unread readings, ends nothing" + which);
    Equal(PlaySeconds(events), 100.0 + 120.0, "and is no play" + which);
  }
}

void APeriodsLastSecondsReachedThroughUnreadReadingsAreItsPlay() {
  // A two-minute period. Readings stop in play with 0:30 left and come back with `left` seconds left, no more than
  // the confirmation time: the play that is read runs out before a later reading of the period could be gone by,
  // and is the period's the board shows where the readings come back. The period ends at its 0:00. `clock_only`:
  // only the game clock went unread. `dark`: the board shows no period from its 0:00 on.
  for (const int left : {5, 4, 1}) {
    for (const bool clock_only : {false, true}) {
      for (const bool dark : {false, true}) {
        Board board = Game(120'000);
        board.Run(10);
        board.running = true;
        board.Run(90);
        if (clock_only) {
          const int64_t clock = *board.fields["game_clock"];
          board.fields["game_clock"] = std::nullopt;
          board.Run(29 - left);
          board.fields["game_clock"] = clock - (29 - left) * 1000;
        } else {
          board.Unread(29 - left);
        }
        board.Run(left);
        if (dark)
          board.fields["period"] = std::nullopt;
        board.Run(1);
        board.Run(5);
        const std::string which = ", " + std::to_string(left) + " s left" + (clock_only ? ", the period read" : "") +
            (dark ? ", no period shown from 0:00" : "");
        const auto events = board.Events();
        Equal(PlaySeconds(events), 90.0 + left, "a period's last seconds after unread readings are its play" + which);
        const auto ends = Of(events, "period-end");
        Equal(ends.size(), size_t(1), "and the period ends" + which);
        Equal(ends[0].id, "period-end:1", "as the period the board shows where the readings come back" + which);
        Equal(ends[0].time_ns, 130 * kSecond, "at its 0:00" + which);
        Equal(Of(events, "period-start").size(), size_t(1), "and no period starts" + which);
      }
    }
  }
  // Short play after unread readings that a whistle stops is the period's as well: the readings come back with
  // 0:17 left, the whistle is at 0:15, and the period is played out after ten seconds.
  Board whistle = Game(120'000);
  whistle.Run(10);
  whistle.running = true;
  whistle.Run(90);
  whistle.Unread(12);
  whistle.Run(3);
  whistle.running = false;
  whistle.Run(10);
  whistle.running = true;
  whistle.Run(15);
  whistle.Run(5);
  const auto stopped = whistle.Events();
  Equal(PlaySeconds(stopped), 90.0 + 2.0 + 15.0, "short play after unread readings, up to a whistle, counts");
  Equal(Of(stopped, "period-end").size(), size_t(1), "and the period ends once");
  // Play that short is the period's the board shows where it begins without unread readings before it as well. A
  // timeline opens in play three seconds before a whistle, in period 2: those seconds count, and the period is in
  // hand from them on, so that a digit bumped at the whistle changes nothing.
  Board opens = Game(100'000);
  opens.fields["period"] = 2;
  opens.text.clear();
  opens.Emit();
  opens.running = true;
  opens.Run(3);
  opens.running = false;
  opens.Run(5);
  opens.fields["period"] = 3;
  opens.Run(5);
  opens.running = true;
  opens.Run(97);
  opens.Run(5);
  const auto opened = opens.Events();
  Equal(PlaySeconds(opened), 100.0, "play that opens a timeline and stops within the confirmation time counts");
  const auto ends = Of(opened, "period-end");
  Equal(ends.size(), size_t(1), "one end");
  Equal(ends[0].id, "period-end:2", "of the period the board showed where that play began");
}

void ReadingsThatGoUnreadInACountdownMakeItNoPlay() {
  // A two-minute period ends. The board counts a minute down before the next, with its period dark, and sets the
  // clock for period 2. Part of the countdown goes unread: its middle; its start, with the clock's setting, and
  // all but its last seconds; its start after the clock was read standing at 1:00, which is where a period's
  // clock would stand; or all of it after that, so that the clock is next read at 0:00 with period 2 already
  // shown. The board shows period 2 when it sets the clock, or a reading earlier, while the clock still shows the
  // countdown's 0:00.
  for (const int kind : {0, 1, 2, 3, 4, 5, 6, 7}) {
    const int unread = kind % 4;
    const bool digit_first = kind >= 4;
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(120);
    board.Run(5);
    board.fields["period"] = std::nullopt;
    if (unread == 1) {
      board.Unread(45);
      board.fields["game_clock"] = 20'000;
      CountDown(board, 20);
    } else if (unread == 2) {
      board.fields["game_clock"] = 60'000;
      board.Run(5);
      board.Unread(40);
      board.fields["game_clock"] = 20'000;
      CountDown(board, 20);
    } else if (unread == 3) {
      board.fields["game_clock"] = 60'000;
      board.Run(5);
      board.Unread(60);
      board.fields["game_clock"] = 0;
      board.fields["period"] = 2;
      board.Run(1);
    } else {
      board.fields["game_clock"] = 60'000;
      board.Run(5);
      CountDown(board, 25);
      board.Unread(20);
      board.fields["game_clock"] = 15'000;
      CountDown(board, 15);
    }
    if (digit_first) {
      board.Run(1);
      board.fields["period"] = 2;
      board.Run(1);
    } else {
      board.Run(5);
      board.fields["period"] = 2;
    }
    board.fields["game_clock"] = 120'000;
    board.Run(10);
    const int64_t begins = board.second;
    board.running = true;
    board.Run(120);
    board.Run(5);
    const char* const unread_part[] = {
        ", its middle unread",
        ", its start unread",
        ", its start unread after the clock stood",
        ", all of it unread after the clock stood"};
    const std::string which =
        std::string(unread_part[unread]) + (digit_first ? ", the next period shown before the clock is set" : "");
    const auto events = board.Events();
    std::vector<std::string> ids;
    for (const auto& event : events.events)
      ids.push_back(event.id);
    Equal(
        ids,
        std::vector<std::string>({"period-start:1", "period-end:1", "period-start:2", "period-end:2"}),
        "a countdown between two periods" + which);
    Equal(PlaySeconds(events), 240.0, "is no play" + which);
    Equal(
        Of(events, "period-start")[1].time_ns, begins * kSecond, "and the period starts where its clock runs" + which);
    Check(!Of(events, "period-start")[1].uncertain, "at a time that is known" + which);
  }
  // The board's period digit is still lit as the countdown begins, and goes dark two seconds into it: readings of
  // the countdown's first `confirm_seconds` name no period for it.
  Board lit = Game(120'000);
  lit.Run(10);
  lit.running = true;
  lit.Run(120);
  lit.Run(5);
  lit.fields["game_clock"] = 60'000;
  lit.Run(5);
  CountDown(lit, 2);
  lit.fields["period"] = std::nullopt;
  CountDown(lit, 58);
  lit.Run(5);
  lit.fields["period"] = 2;
  lit.fields["game_clock"] = 120'000;
  lit.Run(10);
  lit.running = true;
  lit.Run(120);
  lit.Run(5);
  Equal(PlaySeconds(lit.Events()), 240.0, "a digit that goes dark as a countdown begins names no period for it");
  Equal(Of(lit.Events(), "period-end").size(), size_t(2), "and its 0:00 ends nothing");
}

void APeriodStartsFromAClockReadOnlyBriefly() {
  // The clock is set to 2:00 for period 2 and read there one, two or three times before the puck drops: less than
  // a stand takes. The period starts at the last reading of its whole minute.
  for (const int shown : {1, 2, 3}) {
    Board board = Game(120'000);
    board.Run(10);
    board.running = true;
    board.Run(120);
    board.Run(20);
    board.fields["period"] = 2;
    board.fields["game_clock"] = 120'000;
    board.Run(shown);
    board.running = true;
    board.Run(120);
    board.Run(5);
    const std::string which = ", 2:00 read " + std::to_string(shown) + " times";
    const auto events = board.Events();
    const auto starts = Of(events, "period-start");
    Equal(starts.size(), size_t(2), "two periods" + which);
    Equal(starts[1].id, "period-start:2", "the second" + which);
    Equal(starts[1].time_ns, (150 + shown) * kSecond, "starts at the last reading of its whole minute" + which);
    Equal(PlaySeconds(events), 240.0, "and all its play counts" + which);
    Equal(Of(events, "period-end").size(), size_t(2), "and it ends" + which);
  }
  // The clock stands at 2:00 for half a minute and is put right to 3:00 a second before play.
  Board put_right = Game(120'000);
  put_right.Run(10);
  put_right.running = true;
  put_right.Run(120);
  put_right.Run(20);
  put_right.fields["period"] = 2;
  put_right.fields["game_clock"] = 120'000;
  put_right.Run(30);
  put_right.fields["game_clock"] = 180'000;
  put_right.Run(1);
  put_right.running = true;
  put_right.Run(180);
  put_right.Run(5);
  const auto starts = Of(put_right.Events(), "period-start");
  Equal(starts.size(), size_t(2), "a clock put right as the period begins starts it");
  Equal(starts[1].clock_ms, std::optional<int64_t>(180'000), "from the clock it was put right to");
  Equal(PlaySeconds(put_right.Events()), 120.0 + 180.0, "and all its play counts");
}

void ATimelineThatOpensInACountdownTakesThePlayAfterItsNextWhistle() {
  // The timeline opens twenty seconds before the end of a timeout, with the board's period dark. The clock then
  // shows the 1:53 it stood at, in period 3, and runs for 30 s, stops, and runs out. No period is in hand when
  // the clock is set back, to no whole minute: the play up to the next whistle is not known for a period's.
  Board board;
  board.fields = {{"home_score", 0}, {"away_score", 0}, {"period", std::nullopt}, {"game_clock", 20'000}};
  board.Emit();
  CountDown(board, 20);
  board.Run(3);
  board.fields["period"] = 3;
  board.fields["game_clock"] = 113'000;
  board.Run(5);
  board.running = true;
  board.Run(30);
  board.running = false;
  board.Run(5);
  board.running = true;
  board.Run(83);
  board.Run(5);
  const auto events = board.Events();
  Equal(Of(events, "period-start").size(), size_t(0), "no period starts");
  Equal(PlaySeconds(events), 83.0, "the play after the next whistle is the period's the board names");
  const auto ends = Of(events, "period-end");
  Equal(ends.size(), size_t(1), "one end");
  Equal(ends[0].id, "period-end:3", "of that period");
}

void OpensInPlayWithoutAStartAndKeepsThePeriodInHand() {
  // The timeline's first reading has 15:00 on a clock that already runs: play of the period the board names, and
  // no start, which only a clock seen standing at its whole minute gives. A minute in, at a whistle, the board's
  // digit is bumped to 2 with the clock left alone: the period in hand goes on, whatever the digit says.
  Board board = Game(900'000);
  board.running = true;
  board.Run(60);
  board.running = false;
  board.Run(5);
  board.fields["period"] = 2;
  board.Run(5);
  board.running = true;
  board.Run(840);
  board.Run(5);
  const auto events = board.Events();
  Equal(Of(events, "period-start").size(), size_t(0), "a clock that runs when the timeline opens starts nothing");
  Equal(PlaySeconds(events), 900.0, "its play is the period's the board names");
  const auto ends = Of(events, "period-end");
  Equal(ends.size(), size_t(1), "one end");
  Equal(ends[0].id, "period-end:1", "of the period in hand, though the digit changed in it");
}

void OneReadingOfPlayBetweenTwoStandsIsTwoStoppages() {
  // A whistle at second 110, the clock standing for 40 s, one second of play, and a whistle again. The goal entered
  // five seconds later is the second whistle's.
  Board board = Game();
  board.Run(10);
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(40);
  board.running = true;
  board.Run(1);
  board.running = false;
  board.Run(5);
  board.fields["home_score"] = 1;
  board.Run(30);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].time_ns, 151 * kSecond, "anchored at the whistle after the second of play");
  Equal(goals[0].clock_ms, std::optional<int64_t>(799'000), "with that stoppage's clock");

  // The clock has stood for 100 s, too long to have stopped for a goal, when the board shows one. A second of
  // play later it stands again: that stop, which the one press began, is the goal's.
  Board late = Game();
  late.Run(10);
  late.running = true;
  late.Run(100);
  late.running = false;
  late.Run(99);
  late.fields["home_score"] = 1;
  late.Run(1);
  late.running = true;
  late.Run(1);
  late.running = false;
  late.Run(30);
  const auto shown = Of(late.Events(), "goal");
  Equal(shown.size(), size_t(1), "goals");
  Check(shown[0].at_clock_stop, "the stop that begins within the standing time of the change is the goal's");
  Equal(shown[0].time_ns, 210 * kSecond, "which is no later than the board's change");
  Equal(shown[0].clock_ms, std::optional<int64_t>(799'000), "with the clock of the stop that began");
}

void AnUndoneFallLeavesGoalsOfOneReadingAndCutStepsAsTheyWere() {
  const auto ids = [](const Board& board) {
    std::vector<std::string> result;
    for (const auto& goal : Of(board.Events(), "goal"))
      result.push_back(goal.id + "x" + std::to_string(goal.count));
    return result;
  };
  // Each team scores while the board goes unread for a minute, so both goals are first seen in one reading. Four
  // minutes later one score reads nothing for 25 s and is back.
  for (const char* misread : {"", "home_score", "away_score"}) {
    Board board = Game();
    board.Run(10);
    board.Unread(60);
    board.fields["home_score"] = 1;
    board.fields["away_score"] = 1;
    board.Run(240);
    if (*misread) {
      board.fields[misread] = 0;
      board.Run(25);
      board.fields[misread] = 1;
    }
    board.Run(40);
    Equal(
        ids(board),
        std::vector<std::string>({"goal:home:1-0x1", "goal:away:1-1x1"}),
        std::string("two goals of one reading keep their order, misread: ") + misread);
  }
  // Two home goals while the board goes unread are one step of two. The score reads 1 for 25 s and is back: the
  // step that was cut is whole again.
  Board step = Game();
  step.Run(10);
  step.Unread(60);
  step.fields["home_score"] = 2;
  step.Run(60);
  step.fields["away_score"] = 1;
  step.Run(60);
  step.fields["home_score"] = 1;
  step.Run(25);
  step.fields["home_score"] = 2;
  step.Run(40);
  Equal(
      ids(step),
      std::vector<std::string>({"goal:home:2-0x2", "goal:away:2-1x1"}),
      "a step of two that a misread cut is a step of two again");
}

void DerivesStopsAndPenaltiesInTimeThatGrowsWithThem() {
  // Many stops of the clock and then many penalties, with no change of score: the work must not grow with the
  // product of the two. Twice the timeline may take a little more than twice the processor time, not four times.
  const auto seconds = [](int size) {
    Timeline timeline;
    timeline.layout = "test";
    int64_t now = 0;
    for (int stop = 0; stop < size; ++stop) {
      for (int twice = 0; twice < 2; ++twice) {
        TimelineReading reading;
        reading.time_ns = now;
        reading.fields["game_clock"] = 900'000 - (stop % 800) * 1000;
        timeline.readings.push_back(std::move(reading));
        now += 3 * kSecond;
      }
    }
    for (int reading_number = 0; reading_number < size; ++reading_number) {
      TimelineReading reading;
      reading.time_ns = now;
      for (const char* row :
           {"home_penalty_1_clock", "home_penalty_2_clock", "away_penalty_1_clock", "away_penalty_2_clock"})
        reading.fields[row] = 60'000 + (reading_number / 2) * 1000;
      timeline.readings.push_back(std::move(reading));
      now += 5 * kSecond;
    }
    double best = 1e9;
    size_t penalties = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
      const std::clock_t began = std::clock();
      const auto events = DeriveGameEvents(timeline, Settings());
      best = std::min(best, static_cast<double>(std::clock() - began) / CLOCKS_PER_SEC);
      Check(events.ok(), events.status().ToString());
      penalties = Of(*events, "penalty").size();
    }
    Check(penalties > static_cast<size_t>(size), "the timeline has more penalties than stops");
    return best;
  };
  const double once = seconds(20'000), twice = seconds(40'000);
  Check(
      twice < 3 * once + 0.05,
      "twice the stops and penalties took " + Show(twice) + " s of processor time against " + Show(once) + " s");
}

void FollowsAPenaltyWhileTheGameClockGoesUnread() {
  // The game clock goes unread for some seconds of play while the penalty's row is read at every reading.
  for (const int unread : {2, 4, 5, 6, 8, 12, 20}) {
    Board board = PenaltyBoard();
    board.fields["home_penalty_1_clock"] = 120'000;
    board.fields["home_penalty_1_player"] = 17;
    board.Run(20);
    board.running = true;
    board.Run(10);
    const int64_t clock = *board.fields["game_clock"];
    board.fields["game_clock"] = std::nullopt;
    board.Run(unread);
    board.fields["game_clock"] = clock - unread * 1000;
    board.Run(30);
    Equal(
        Of(board.Events(), "penalty").size(),
        size_t(1),
        "one penalty, the game clock unread for " + std::to_string(unread) + " s of play");
  }
}

void ReportsThePenaltyClockItsRowFirstShowed() {
  // A penalty that shows in play, as a waiting one does when a row frees: its clock runs while it is confirmed.
  Board board = PenaltyBoard();
  board.running = true;
  board.Run(10);
  board.fields["home_penalty_1_clock"] = 120'000;
  board.fields["home_penalty_1_player"] = 9;
  board.Run(30);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(1), "penalties");
  Equal(penalties[0].penalty_ms, std::optional<int64_t>(119'000), "the clock the row first showed");
  Check(!penalties[0].at_clock_stop, "in play");
}

void ReportsThePlayerItsRowShowsWhenItCounts() {
  // The row lights with its player's number half drawn, 8 for one reading, and then shows 18.
  Board board = PenaltyBoard();
  board.fields["home_penalty_1_clock"] = 120'000;
  board.fields["home_penalty_1_player"] = 8;
  board.Run(1);
  board.fields["home_penalty_1_player"] = 18;
  board.Run(30);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(1), "penalties");
  Equal(penalties[0].player, std::optional<int64_t>(18), "the number its row shows once the penalty counts");
}

void AClockStandsThroughUnreadReadings() {
  // A whistle at second 110 with 13:20 left. Two readings later the board goes unread for a quarter of a minute;
  // when it is read again the clock shows what it did, and the goal is on the board.
  Board board = Game();
  board.Run(10);
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(2);
  board.Unread(15);
  board.fields["home_score"] = 1;
  board.Run(20);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "goals");
  Equal(goals[0].seen_ns, 128 * kSecond, "seen where the readings come back");
  Check(goals[0].uncertain, "at a time that is not known");
  Check(goals[0].at_clock_stop, "at a stop of the clock");
  Equal(goals[0].time_ns, 110 * kSecond, "which began before the readings stopped");
  Equal(goals[0].clock_ms, std::optional<int64_t>(800'000), "with the clock that stood");
}

void ARowAtNothingIsDark() {
  Board board = PenaltyBoard();
  board.fields["home_penalty_1_clock"] = 0;
  board.fields["away_penalty_1_clock"] = 0;
  board.Run(30);
  Equal(Of(board.Events(), "penalty").size(), size_t(0), "a row that shows 0:00 is no penalty");
}

void FollowsAPenaltyAcrossAnIntermission() {
  // A minor with a minute left when the period ends. Its row is read all through the intermission, and the game
  // clock is set back for the next period: the row's clock stands while the game clock goes up.
  Board board = Game(120'000);
  for (const char* name : {"home_penalty_1_clock", "home_penalty_1_player"})
    board.fields[name] = std::nullopt;
  board.text.clear();
  board.Emit();
  board.Run(10);
  board.running = true;
  board.Run(60);
  board.running = false;
  board.Run(3);
  board.fields["home_penalty_1_clock"] = 120'000;
  board.fields["home_penalty_1_player"] = 17;
  board.Run(20);
  board.running = true;
  board.Run(60); // the period ends with 1:00 of the penalty left
  board.Run(30);
  board.fields["period"] = 2;
  board.fields["game_clock"] = 120'000;
  board.Run(10);
  board.running = true;
  board.Run(30);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(1), "a penalty carried into the next period is one penalty");
  Equal(penalties[0].period, std::optional<int64_t>(1), "of the period it began in");
}

void APenaltyClockDoesNotRiseWhereNoGameClockSays() {
  // A board whose game clock is not read. One penalty runs out, and three seconds on the row shows the next.
  Board board;
  board.fields = {
      {"home_score", 0},
      {"away_score", 0},
      {"home_penalty_1_clock", std::nullopt},
      {"home_penalty_1_player", std::nullopt}};
  board.Emit();
  board.Run(5);
  board.fields["home_penalty_1_clock"] = 30'000;
  board.fields["home_penalty_1_player"] = 7;
  board.running = true;
  board.Run(30); // runs out
  board.Run(3);
  board.fields["home_penalty_1_clock"] = 120'000;
  board.fields["home_penalty_1_player"] = 9;
  board.Run(20);
  const auto penalties = Of(board.Events(), "penalty");
  Equal(penalties.size(), size_t(2), "a row that shows more than the penalty before it had left is another penalty");
  Equal(penalties[1].player, std::optional<int64_t>(9), "the second");
}

void AFallThatLeavesGoalsIsNoOtherGame() {
  // The away team's only goal is taken back, and half a minute on the home score is put right from 3 to 1. One
  // score went to nothing and the other fell beside it, but not to nothing: no board was set for another game.
  Board board = Game();
  board.Run(10);
  for (const int score : {1, 2, 3}) {
    board.fields["home_score"] = score;
    board.Run(30);
  }
  board.fields["away_score"] = 1;
  board.Run(30);
  board.fields["away_score"] = 0;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  const auto goals = Of(board.Events(), "goal");
  Equal(goals.size(), size_t(1), "the goals above the corrected scores were not goals");
  Equal(goals[0].id, "goal:home:1-0", "the one that stands");
}

void ACorrectionLeavesAnEarlierGamesGoals() {
  // A game ends 2-1 and the board is set for the next. In that one the home team's second goal is taken back.
  Board board = Game();
  board.Run(10);
  board.fields["home_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 2;
  board.Run(30);
  board.fields["away_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 0;
  board.fields["away_score"] = 0;
  board.Run(60);
  board.fields["home_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 2;
  board.Run(30);
  board.fields["home_score"] = 1;
  board.Run(60);
  std::vector<std::string> ids;
  for (const auto& goal : Of(board.Events(), "goal"))
    ids.push_back(goal.id);
  Equal(
      ids,
      std::vector<std::string>({"goal:home:1-0", "goal:home:2-0", "goal:away:2-1", "goal:home:1-0#2"}),
      "a goal taken back in the second game leaves the first game's");

  // Three games: 1-1, then 3-1, and in the third the home team's second goal is taken back. The game in hand is
  // the one that began where the board was last set to nothing, and the second game's goals stand too.
  Board day = Game();
  day.Run(10);
  for (const int home : {1, 3}) {
    for (int score = 1; score <= home; ++score) {
      day.fields["home_score"] = score;
      day.Run(30);
    }
    day.fields["away_score"] = 1;
    day.Run(30);
    day.fields["home_score"] = 0;
    day.fields["away_score"] = 0;
    day.Run(60);
  }
  day.fields["home_score"] = 1;
  day.Run(30);
  day.fields["home_score"] = 2;
  day.Run(30);
  day.fields["home_score"] = 1;
  day.Run(60);
  ids.clear();
  for (const auto& goal : Of(day.Events(), "goal"))
    ids.push_back(goal.id);
  Equal(
      ids,
      std::vector<std::string>(
          {"goal:home:1-0",
           "goal:away:1-1",
           "goal:home:1-0#2",
           "goal:home:2-0",
           "goal:home:3-0",
           "goal:away:3-1",
           "goal:home:1-0#3"}),
      "a goal taken back in the third game leaves the second game's");
}

void AMisreadThatLookedLikeAnotherGameIsUndone() {
  // 2-1, and for 25 s both scores read nothing: a board set for another game, until both are back. The game goes
  // on from 2-1, and a later correction still reaches its goals.
  Board board = Game();
  board.Run(10);
  board.fields["home_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 2;
  board.Run(30);
  board.fields["away_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 0;
  board.fields["away_score"] = 0;
  board.Run(25);
  board.fields["home_score"] = 2;
  board.fields["away_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 3;
  board.Run(30);
  const auto ids = [&] {
    std::vector<std::string> result;
    for (const auto& goal : Of(board.Events(), "goal"))
      result.push_back(goal.id);
    return result;
  };
  Equal(
      ids(),
      std::vector<std::string>({"goal:home:1-0", "goal:home:2-0", "goal:away:2-1", "goal:home:3-1"}),
      "scores read wrong together are no other game");
  board.fields["home_score"] = 1;
  board.Run(60);
  Equal(
      ids(),
      std::vector<std::string>({"goal:home:1-0", "goal:away:1-1"}),
      "a correction after them takes back the goals it would have");

  // A game ends 1-3, the board is set for the next, and a minute later the home team scores. Its score is back at
  // what it showed, the other is not: that is the next game's first goal. The away score was read wrong for 25 s
  // early in the first game, and came back then; that is not this board coming back.
  Board next = Game();
  next.Run(10);
  next.fields["home_score"] = 1;
  next.Run(30);
  next.fields["away_score"] = 1;
  next.Run(30);
  next.fields["away_score"] = 0;
  next.Run(25);
  next.fields["away_score"] = 1;
  next.Run(30);
  next.fields["away_score"] = 2;
  next.Run(30);
  next.fields["away_score"] = 3;
  next.Run(150);
  next.fields["home_score"] = 0;
  next.fields["away_score"] = 0;
  next.Run(60);
  next.fields["home_score"] = 1;
  next.Run(30);
  std::vector<std::string> games;
  for (const auto& goal : Of(next.Events(), "goal"))
    games.push_back(goal.id);
  Equal(
      games,
      std::vector<std::string>({"goal:home:1-0", "goal:away:1-1", "goal:away:1-2", "goal:away:1-3", "goal:home:1-0#2"}),
      "a score back at what it showed, on a board set for another game, is that game's goal");

  // A game ends 1-0 in period 3 and the board is set for the next: one score to nothing, and the period back at 1.
  // A minute later the home team scores.
  Board shutout = Game();
  shutout.fields["period"] = 3;
  shutout.text.clear();
  shutout.Emit();
  shutout.Run(10);
  shutout.fields["home_score"] = 1;
  shutout.Run(30);
  shutout.fields["home_score"] = 0;
  shutout.fields["period"] = 1;
  shutout.Run(60);
  shutout.fields["home_score"] = 1;
  shutout.Run(30);
  games.clear();
  for (const auto& goal : Of(shutout.Events(), "goal"))
    games.push_back(goal.id);
  Equal(
      games,
      std::vector<std::string>({"goal:home:1-0", "goal:home:1-0#2"}),
      "and so it is where the other score had nothing to fall from");
}

void AnUndoneFallPutsGoalsBackInTheirOrder() {
  // 2-0, then 2-1. The home score reads nothing for 25 s and is back: its two goals come back before the away
  // team's, as the board showed them.
  Board board = Game();
  board.Run(10);
  board.fields["home_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 2;
  board.Run(30);
  board.fields["away_score"] = 1;
  board.Run(30);
  board.fields["home_score"] = 0;
  board.Run(25);
  board.fields["home_score"] = 2;
  board.Run(40);
  std::vector<std::string> ids;
  for (const auto& goal : Of(board.Events(), "goal"))
    ids.push_back(goal.id);
  Equal(
      ids,
      std::vector<std::string>({"goal:home:1-0", "goal:home:2-0", "goal:away:2-1"}),
      "goals a misread took away come back in the order the board showed them");
}

void BoundsATimeline() {
  const auto reading = [](int64_t ns, const std::string& fields) {
    return R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":)" + std::to_string(ns) +
        R"(,"fields":)" + fields + "}";
  };
  // A line is at most kMaximumTimelineLineBytes: a reading padded to that is read, one byte more is refused, by a
  // reader and by a recorder.
  const std::string line = reading(0, R"({"home_score":1})");
  const std::string most = line + std::string(kMaximumTimelineLineBytes - line.size(), ' ');
  Check(ParseTimeline(most + "\n" + reading(kSecond, "{}")).ok(), "a line of the most bytes");
  const auto longer = ParseTimeline(reading(0, "{}") + "\n" + most + " ");
  Check(
      !longer.ok() && longer.status().message().find("line 2") != std::string::npos,
      "a longer line is refused by its number: " + longer.status().ToString());
  Check(!ParseTimeline(std::string(kMaximumTimelineLineBytes + 1, ' ')).ok(), "a longer line of nothing too");
  TimelineRecorder recorder(1 << 20);
  Check(recorder.Append(line).ok(), "a recorder takes a reading");
  Check(!recorder.Append(most + " ").ok() && recorder.readings() == 1, "and not a line a reader would refuse");

  // Events are derived from at most kMaximumScoreChanges changes of score: a score that climbs by one every six
  // seconds, read when it changes and five seconds on.
  const auto climb = [&](size_t values) {
    std::string text;
    for (size_t value = 0; value < values; ++value) {
      const std::string fields = R"({"home_score":)" + std::to_string(value) + "}";
      text += reading(static_cast<int64_t>(value) * 6 * kSecond, fields) + "\n";
      text += reading((static_cast<int64_t>(value) * 6 + 5) * kSecond, fields) + "\n";
    }
    const auto timeline = ParseTimeline(text);
    Check(timeline.ok(), timeline.status().ToString());
    return DeriveGameEvents(*timeline, Settings());
  };
  const auto most_changes = climb(kMaximumScoreChanges);
  Check(most_changes.ok(), most_changes.status().ToString());
  Equal(most_changes->events.size(), kMaximumScoreChanges - 1, "every change but the opening score is a goal");
  const auto more = climb(kMaximumScoreChanges + 1);
  Check(
      !more.ok() && more.status().message().find("changes of score") != std::string::npos,
      "one change more is refused: " + more.status().ToString());
}

void ResolvesSettings() {
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), baseline.status().ToString());
  const auto resolved = ResolveGameEventSettings(baseline->values);
  Check(resolved.ok(), resolved.status().ToString());
  const auto expected = Settings();
  Equal(resolved->confirm_ns, expected.confirm_ns, "confirm");
  Equal(resolved->correction_ns, expected.correction_ns, "correction");
  Equal(resolved->standing_ns, expected.standing_ns, "standing");
  Equal(resolved->gap_ns, expected.gap_ns, "gap");
  Equal(resolved->lead_ns, expected.lead_ns, "lead");
  Equal(resolved->stop_age_ns, expected.stop_age_ns, "the age of a stop");
  Equal(resolved->clock_slack_ms, expected.clock_slack_ms, "the clock's slack");
  Equal(resolved->penalty_slack_ms, expected.penalty_slack_ms, "a penalty clock's slack");
  Equal(resolved->penalty_unread_ns, expected.penalty_unread_ns, "a penalty row unread");
  Equal(resolved->penalty_memory_ns, expected.penalty_memory_ns, "a penalty row remembered");
  Equal(resolved->shortest_period_ms, expected.shortest_period_ms, "the shortest period");
  Equal(resolved->board_reset_ns, expected.board_reset_ns, "a board reset");
  Equal(resolved->misread_ns, expected.misread_ns, "a misread");
  Equal(resolved->period_named_ns, expected.period_named_ns, "the period named");
  Equal(resolved->timeout_ns, expected.timeout_ns, "a timeout");
  // Every time is in the baseline, and none has another source: a configuration without one is refused by name.
  const std::vector<std::pair<const char*, bool>> keys = {
      {"confirm_seconds", true},
      {"correction_seconds", true},
      {"clock_standing_seconds", true},
      {"gap_seconds", true},
      {"running_clock_lead_seconds", false},
      {"clock_stop_age_seconds", true},
      {"clock_slack_seconds", false},
      {"penalty_slack_seconds", false},
      {"penalty_unread_seconds", false},
      {"penalty_memory_seconds", true},
      {"shortest_period_seconds", true},
      {"board_reset_seconds", false},
      {"misread_seconds", false},
      {"period_named_seconds", true},
      {"timeout_seconds", false}};
  Equal(baseline->values["rink"]["scoreboard"]["events"].size(), keys.size(), "the baseline's times are the ones read");
  for (const auto& [key, positive] : keys) {
    for (const char* value : {"", "-1", "soon", "4000", "[1]"}) {
      YAML::Node config = YAML::Clone(baseline->values);
      if (*value)
        config["rink"]["scoreboard"]["events"][key] = YAML::Load(value);
      else
        config["rink"]["scoreboard"]["events"].remove(key);
      const auto refused = ResolveGameEventSettings(config);
      Check(
          !refused.ok() && refused.status().message().find(key) != std::string::npos,
          std::string("names ") + key + " for " + (*value ? value : "a missing key"));
    }
    // Nothing is a setting for a time that may be none, and for no other.
    YAML::Node config = YAML::Clone(baseline->values);
    config["rink"]["scoreboard"]["events"][key] = 0;
    Equal(ResolveGameEventSettings(config).ok(), !positive, std::string(key) + " of nothing");
  }
}

void WritesClocks() {
  Equal(ClockText(463'000), "7:43", "minutes and seconds");
  Equal(ClockText(59'900), "0:59", "rounded down");
  Equal(ClockText(0), "0:00", "nothing left");
}
} // namespace

int main() {
  struct Case {
    const char* name;
    void (*run)();
  };
  const Case cases[] = {
      {"ReadsTimelines", ReadsTimelines},
      {"RecordsAndWrites", RecordsAndWrites},
      {"AnchorsGoalAtClockStop", AnchorsGoalAtClockStop},
      {"LeadsGoalOfRunningClock", LeadsGoalOfRunningClock},
      {"StopThatOnePressBegins", StopThatOnePressBegins},
      {"IgnoresValueThatDoesNotHold", IgnoresValueThatDoesNotHold},
      {"PlacesGoalsOfAClockThatStoodLong", PlacesGoalsOfAClockThatStoodLong},
      {"ScoreFollowsACorrectionOfTheOpening", ScoreFollowsACorrectionOfTheOpening},
      {"TakesPartOfAStepBack", TakesPartOfAStepBack},
      {"TellsAnotherGameFromACorrection", TellsAnotherGameFromACorrection},
      {"TakesGoalBack", TakesGoalBack},
      {"TakesOnlyGoalBack", TakesOnlyGoalBack},
      {"UndoesFallThatWasReadWrong", UndoesFallThatWasReadWrong},
      {"BeginsAnotherGame", BeginsAnotherGame},
      {"MarksChangeAcrossGap", MarksChangeAcrossGap},
      {"CountsFromOpeningScore", CountsFromOpeningScore},
      {"FindsPenalties", FindsPenalties},
      {"TellsPenaltiesOfOneLengthApart", TellsPenaltiesOfOneLengthApart},
      {"FollowsARowThatLightsAgain", FollowsARowThatLightsAgain},
      {"MarksPenaltyAcrossGap", MarksPenaltyAcrossGap},
      {"IgnoresPenaltyRowThatFlashes", IgnoresPenaltyRowThatFlashes},
      {"IgnoresPenaltyOnBoardAtStart", IgnoresPenaltyOnBoardAtStart},
      {"FindsPeriodsAndPlay", FindsPeriodsAndPlay},
      {"CountdownWithoutPeriodIsNoPlay", CountdownWithoutPeriodIsNoPlay},
      {"ClockPutRightStartsNoPeriod", ClockPutRightStartsNoPeriod},
      {"FaceoffIsNoPeriodStart", FaceoffIsNoPeriodStart},
      {"PeriodStartsAtAWholeMinute", PeriodStartsAtAWholeMinute},
      {"PeriodIsNamedSoonAfterItStarts", PeriodIsNamedSoonAfterItStarts},
      {"FindsAPeriodWhoseStartWentUnread", FindsAPeriodWhoseStartWentUnread},
      {"GivesEventsInOrderWithTheBoardsPeriod", GivesEventsInOrderWithTheBoardsPeriod},
      {"StrayClockReadingChangesNothing", StrayClockReadingChangesNothing},
      {"TimeoutIsNoPlay", TimeoutIsNoPlay},
      {"CountdownTheBoardDoesNotNameIsNoPlay", CountdownTheBoardDoesNotNameIsNoPlay},
      {"TimePutBackIsTheSameStoppage", TimePutBackIsTheSameStoppage},
      {"PlayAfterUnreadReadingsIsThePeriodsTheBoardNames", PlayAfterUnreadReadingsIsThePeriodsTheBoardNames},
      {"ClockPutRightWhereThePeriodIsReadLate", ClockPutRightWhereThePeriodIsReadLate},
      {"WhatTheClockDidBeforeEarlierPlaySaysNothingOfLaterPlay",
       WhatTheClockDidBeforeEarlierPlaySaysNothingOfLaterPlay},
      {"ATimeoutIsKnownThroughUnreadReadingsAndMoreThanOnce", ATimeoutIsKnownThroughUnreadReadingsAndMoreThanOnce},
      {"ACountdownAfterAPeriodsEndIsNoTimeout", ACountdownAfterAPeriodsEndIsNoTimeout},
      {"APeriodStartsWhereItsFirstSecondsGoUnread", APeriodStartsWhereItsFirstSecondsGoUnread},
      {"APeriodGoesOnAfterATimeoutWhoseStartWentUnread", APeriodGoesOnAfterATimeoutWhoseStartWentUnread},
      {"ACountdownReachedThroughUnreadReadingsIsNoPlay", ACountdownReachedThroughUnreadReadingsIsNoPlay},
      {"APeriodsLastSecondsReachedThroughUnreadReadingsAreItsPlay",
       APeriodsLastSecondsReachedThroughUnreadReadingsAreItsPlay},
      {"ReadingsThatGoUnreadInACountdownMakeItNoPlay", ReadingsThatGoUnreadInACountdownMakeItNoPlay},
      {"APeriodStartsFromAClockReadOnlyBriefly", APeriodStartsFromAClockReadOnlyBriefly},
      {"ATimelineThatOpensInACountdownTakesThePlayAfterItsNextWhistle",
       ATimelineThatOpensInACountdownTakesThePlayAfterItsNextWhistle},
      {"OpensInPlayWithoutAStartAndKeepsThePeriodInHand", OpensInPlayWithoutAStartAndKeepsThePeriodInHand},
      {"OneReadingOfPlayBetweenTwoStandsIsTwoStoppages", OneReadingOfPlayBetweenTwoStandsIsTwoStoppages},
      {"AnUndoneFallLeavesGoalsOfOneReadingAndCutStepsAsTheyWere",
       AnUndoneFallLeavesGoalsOfOneReadingAndCutStepsAsTheyWere},
      {"DerivesStopsAndPenaltiesInTimeThatGrowsWithThem", DerivesStopsAndPenaltiesInTimeThatGrowsWithThem},
      {"FollowsAPenaltyWhileTheGameClockGoesUnread", FollowsAPenaltyWhileTheGameClockGoesUnread},
      {"ReportsThePenaltyClockItsRowFirstShowed", ReportsThePenaltyClockItsRowFirstShowed},
      {"ReportsThePlayerItsRowShowsWhenItCounts", ReportsThePlayerItsRowShowsWhenItCounts},
      {"AClockStandsThroughUnreadReadings", AClockStandsThroughUnreadReadings},
      {"ARowAtNothingIsDark", ARowAtNothingIsDark},
      {"FollowsAPenaltyAcrossAnIntermission", FollowsAPenaltyAcrossAnIntermission},
      {"APenaltyClockDoesNotRiseWhereNoGameClockSays", APenaltyClockDoesNotRiseWhereNoGameClockSays},
      {"AFallThatLeavesGoalsIsNoOtherGame", AFallThatLeavesGoalsIsNoOtherGame},
      {"ACorrectionLeavesAnEarlierGamesGoals", ACorrectionLeavesAnEarlierGamesGoals},
      {"AMisreadThatLookedLikeAnotherGameIsUndone", AMisreadThatLookedLikeAnotherGameIsUndone},
      {"AnUndoneFallPutsGoalsBackInTheirOrder", AnUndoneFallPutsGoalsBackInTheirOrder},
      {"BoundsATimeline", BoundsATimeline},
      {"ResolvesSettings", ResolvesSettings},
      {"WritesClocks", WritesClocks},
  };
  int failed = 0;
  for (const auto& test : cases) {
    try {
      test.run();
    } catch (const std::exception& error) {
      std::cerr << test.name << ": " << error.what() << "\n";
      ++failed;
    }
  }
  return failed ? 1 : 0;
}
