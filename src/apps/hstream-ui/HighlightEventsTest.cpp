// The goals of a scripted scoreboard timeline as highlight clips: which file belongs to an archive, where each clip
// is placed, and what a plan takes of them once, after edits and after a clip was removed.
#include "src/apps/hstream-ui/HighlightEvents.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <iostream>

namespace {
using hm::ui::ArchiveEntry;
using hm::ui::HighlightInterval;
using hm::ui::HighlightPlan;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}
bool write_text(const QString& path, const QByteArray& contents) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(contents) == contents.size();
}

// A board read once a second.
struct Board {
  qint64 second = 0, clock_ms = 900'000;
  int home = 0, away = 0;
  bool running = false;
  QByteArray text;
  void Emit() {
    const QJsonObject fields{
        {"home_score", home},
        {"away_score", away},
        {"period", 1},
        {"game_clock", QJsonObject{{"display", "-"}, {"milliseconds", clock_ms}}}};
    text += QJsonDocument(
                QJsonObject{
                    {"schema", "hstream-scoreboard-reading-v1"},
                    {"layout", "test"},
                    {"time_ns", second * 1'000'000'000},
                    {"fields", fields}})
                .toJson(QJsonDocument::Compact) +
        "\n";
  }
  void Run(int seconds) {
    for (int i = 0; i < seconds; ++i) {
      ++second;
      if (running)
        clock_ms -= 1000;
      Emit();
    }
  }
};
// A goal the clock stopped for at second 110, shown at 115, and one the clock ran through, shown at 205.
QByteArray Game(const QByteArray& header) {
  Board board;
  board.text = header;
  board.Emit();
  board.Run(10);
  board.running = true;
  board.Run(100);
  board.running = false;
  board.Run(4);
  board.home = 1;
  board.Run(30);
  board.running = true;
  board.Run(60);
  board.away = 1;
  board.Run(60);
  return board.text;
}
const QByteArray kHeader = R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"game","start_time_ms":0})"
                           "\n";
} // namespace

int main() {
  bool ok = true;
  QTemporaryDir directory;
  const QString game = directory.filePath("game");
  QDir().mkpath(game);
  ArchiveEntry archive;
  archive.game_id = "game";
  archive.generation = 3;
  archive.start_time_known = true;
  archive.start_time_ms = 0;

  // Which file is an archive's.
  ok &= expect(hm::ui::ScoreboardTimelinePath(game, archive).isEmpty(), "a run that kept no readings has no timeline");
  for (const char* other :
       {"game_scoreboard-2.jsonl",
        "game2_scoreboard-3.jsonl",
        "game_scoreboard-3.json",
        "other-game_scoreboard-3.jsonl",
        "game_scoreboard-13.jsonl"})
    ok &= expect(write_text(QDir(game).filePath(other), "x"), "write another run's file");
  ok &= expect(hm::ui::ScoreboardTimelinePath(game, archive).isEmpty(), "another game's or number's file is not it");
  const QString path = QDir(game).filePath("game_scoreboard-3.jsonl");
  ok &= expect(write_text(path, Game(kHeader)), "write the timeline");
  ok &= expect(hm::ui::ScoreboardTimelinePath(game, archive) == path, "the file of the archive's game and number");
  {
    ArchiveEntry labelled = archive;
    labelled.generation = 8;
    const QString with_label = QDir(game).filePath("game_scoreboard-camera_trial_2-8.jsonl");
    ok &= expect(write_text(with_label, "x"), "write a labelled timeline");
    ok &=
        expect(hm::ui::ScoreboardTimelinePath(game, labelled) == with_label, "an output label sits before the number");
    // A run that planned its camera has the label `lookahead`, or `lookahead_label`.
    for (const auto& [number, name] :
         {std::pair<int, const char*>{21, "game_scoreboard-lookahead-21.jsonl"},
          {22, "game_scoreboard-lookahead_camera_trial_2-22.jsonl"}}) {
      ArchiveEntry planned = archive;
      planned.generation = number;
      ok &= expect(hm::ui::ScoreboardTimelinePath(game, planned).isEmpty(), "no timeline of that number yet");
      ok &= expect(write_text(QDir(game).filePath(name), "x"), "write a planned run's timeline");
      ok &= expect(
          hm::ui::ScoreboardTimelinePath(game, planned) == QDir(game).filePath(name),
          "a planned run's label sits before the number");
    }
    // A label is one word behind one dash and never a number: none of these is the timeline of run 23.
    ArchiveEntry other = archive;
    other.generation = 23;
    for (const char* name :
         {"game_scoreboard--trial-23.jsonl", "game_scoreboard-a-b-23.jsonl", "game_scoreboard-7-23.jsonl"})
      ok &= expect(write_text(QDir(game).filePath(name), "x"), "write another name");
    ok &= expect(
        hm::ui::ScoreboardTimelinePath(game, other).isEmpty(), "two dashes, two words and two numbers are no label");
    ArchiveEntry unnumbered = archive;
    unnumbered.generation = 0;
    ok &= expect(hm::ui::ScoreboardTimelinePath(game, unnumbered).isEmpty(), "a legacy archive has no number to match");
  }

  // The goals as clips.
  ok &= expect(
      write_text(
          QDir(game).filePath("_hockeymon/config.yaml"),
          "rink:\n  scoreboard:\n    teams:\n      home: {name: Bears}\n      away: {name: Wave}\n"),
      "write the game's team names");
  const auto goals = hm::ui::LoadScoreboardGoalClips(path, game, archive, 0);
  ok &= expect(goals.error.isEmpty() && goals.clips.size() == 2, "two goals, two clips");
  if (goals.clips.size() == 2) {
    const auto& stopped = goals.clips[0];
    ok &= expect(stopped.event_id == "goal:home:1-0", "the first goal's event");
    ok &= expect(stopped.label == "Goal: Bears, 1-0, period 1 at 13:20", "labelled with the game's team name");
    ok &= expect(
        stopped.event_mode && stopped.event_ms == 110'000 && stopped.duration_ms == 20'000 &&
            stopped.start_ms == 95'000 && stopped.end_ms == 115'000,
        "a goal the clock stopped for is three quarters into twenty seconds, at the stop");
    const auto& running = goals.clips[1];
    ok &= expect(running.event_id == "goal:away:1-1", "the second goal's event");
    ok &= expect(running.label == "Goal: Wave, 1-1, period 1 at 12:19", "the away team's name");
    ok &= expect(
        running.event_mode && running.event_ms == 200'000 && running.duration_ms == 30'000 &&
            running.start_ms == 177'500 && running.end_ms == 207'500,
        "a goal the clock ran through gets thirty seconds, five before the board changed");
  }
  {
    const auto late = hm::ui::LoadScoreboardGoalClips(path, game, archive, 100'000);
    ok &= expect(
        late.clips.size() == 2 && !late.clips[0].event_mode && late.clips[0].start_ms == 100'000 &&
            late.clips[0].end_ms == 115'000 && late.clips[0].event_id == "goal:home:1-0",
        "a clip does not begin before the archive does");
    ok &= expect(late.clips.size() == 2 && late.clips[1].event_mode, "a later clip is unchanged");
    const auto past = hm::ui::LoadScoreboardGoalClips(path, game, archive, 150'000);
    ok &= expect(
        past.clips.size() == 1 && past.clips[0].event_id == "goal:away:1-1", "a goal before the start has no clip");
  }
  {
    ArchiveEntry other_start = archive;
    other_start.start_time_ms = 60'000;
    ok &= expect(
        !hm::ui::LoadScoreboardGoalClips(path, game, other_start, 0).error.isEmpty(),
        "a timeline of a run with another start is refused");
    ArchiveEntry unknown_start = archive;
    unknown_start.start_time_known = false;
    unknown_start.start_time_ms = 60'000;
    ok &= expect(
        hm::ui::LoadScoreboardGoalClips(path, game, unknown_start, 0).clips.size() == 2,
        "an archive whose start is not known takes the timeline of its number");
    const QString foreign = QDir(game).filePath("foreign.jsonl");
    ok &= expect(
        write_text(
            foreign,
            Game(
                R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"another","start_time_ms":0})"
                "\n")),
        "write another game's timeline");
    ok &= expect(
        !hm::ui::LoadScoreboardGoalClips(foreign, game, archive, 0).error.isEmpty(),
        "another game's timeline is refused");
    const QString plain = QDir(game).filePath("plain.jsonl");
    ok &= expect(write_text(plain, Game({})), "write the offline reader's lines");
    ok &= expect(
        hm::ui::LoadScoreboardGoalClips(plain, game, archive, 0).clips.size() == 2,
        "the offline reader's lines, without a header, are a timeline");
    ok &= expect(
        !hm::ui::LoadScoreboardGoalClips(QDir(game).filePath("absent.jsonl"), game, archive, 0).error.isEmpty(),
        "a missing file is an error");
    {
      // A goal whose id a plan would refuse gets no clip: a plan that held it could not be saved. Scores of sixteen
      // digits name one, and the goal before it, whose id a plan takes, keeps its clip.
      QByteArray text;
      const auto read = [&](int second, const char* home) {
        text += QByteArray(R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":)") +
            QByteArray::number(qint64(second) * 1'000'000'000) + R"(,"fields":{"home_score":)" + home +
            R"(,"away_score":9007199254740992}})" + "\n";
      };
      for (int second = 0; second < 180; ++second)
        read(second, second < 20 ? "0" : second < 80 ? "1" : "9007199254740992");
      const QString long_scores = QDir(game).filePath("long-scores.jsonl");
      ok &= expect(write_text(long_scores, text), "write a timeline of sixteen-digit scores");
      const auto named = hm::ui::LoadScoreboardGoalClips(long_scores, game, archive, 0);
      ok &= expect(
          named.error.isEmpty() && named.clips.size() == 1 && named.clips[0].event_id == "goal:home:1-9007199254740992",
          "a goal whose id a plan would refuse gets no clip");
    }
    const QString broken = QDir(game).filePath("broken.jsonl");
    ok &= expect(write_text(broken, "not a timeline\n"), "write a broken file");
    ok &=
        expect(!hm::ui::LoadScoreboardGoalClips(broken, game, archive, 0).error.isEmpty(), "a broken file is an error");
    // A timeline whose scores settle on more values than the rules take is refused, and the error says why.
    QByteArray endless;
    for (int value = 0; value <= 4200; ++value)
      for (const int at : {0, 5})
        endless += QByteArray(R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":)") +
            QByteArray::number((qint64(value) * 10 + at) * 1'000'000'000) + R"(,"fields":{"home_score":)" +
            QByteArray::number(value) + "}}\n";
    const QString refused = QDir(game).filePath("endless.jsonl");
    ok &= expect(write_text(refused, endless), "write a timeline of thousands of goals");
    const auto none = hm::ui::LoadScoreboardGoalClips(refused, game, archive, 0);
    ok &= expect(
        none.clips.isEmpty() && none.error.contains("changes of score"),
        "a timeline the rules refuse gives no clip and says why");
  }
  {
    // The two clip lengths are the baseline's, which has no compiled-in fallback. A configuration root of the
    // test's own gives the lengths in turn: other lengths than the shipped ones, then none, then values that are no
    // length.
    QTemporaryDir config;
    ok &= expect(config.isValid(), "a configuration root of the test's own");
    const QByteArray rules =
        "confirm_seconds: 5, correction_seconds: 20, clock_standing_seconds: 2.5, gap_seconds: 10, "
        "running_clock_lead_seconds: 5, clock_stop_age_seconds: 90, clock_slack_seconds: 1.5, "
        "penalty_slack_seconds: 3, penalty_unread_seconds: 60, penalty_memory_seconds: 600, "
        "shortest_period_seconds: 60, board_reset_seconds: 120, misread_seconds: 120, period_named_seconds: 30, "
        "timeout_seconds: 180";
    const auto load = [&](const QByteArray& lengths) {
      const bool written = write_text(
          config.filePath("baseline.yaml"),
          "rink: {scoreboard: {teams: {home: {name: Bears}, away: {name: Wave}}, events: {" + rules + "}}}\n" +
              lengths + "\n");
      if (!expect(written, "write the test's own baseline"))
        return hm::ui::ScoreboardGoalClips{};
      return hm::ui::LoadScoreboardGoalClips(path, game, archive, 0);
    };
    const auto section = [](const QByteArray& lengths) -> QByteArray {
      return "hstream_ui: {highlights: {" + lengths + "}}";
    };
    const bool had_root = qEnvironmentVariableIsSet("HM_CONFIG_ROOT");
    const QByteArray previous_root = qgetenv("HM_CONFIG_ROOT");
    ok &= expect(qputenv("HM_CONFIG_ROOT", config.path().toUtf8()), "name the test's own configuration root");
    const auto own = load(section("goal_seconds: 12, unanchored_goal_seconds: 18"));
    ok &= expect(
        own.error.isEmpty() && own.clips.size() == 2 && own.clips[0].duration_ms == 12'000 &&
            own.clips[1].duration_ms == 18'000,
        "the clips' lengths are the baseline's two");
    const auto bounds = load(section("goal_seconds: 600, unanchored_goal_seconds: 0.5"));
    ok &= expect(
        bounds.error.isEmpty() && bounds.clips.size() == 2 && bounds.clips[0].duration_ms == 600'000 &&
            bounds.clips[1].duration_ms == 500,
        "a length is above nothing and at most ten minutes");
    const auto refused = [&](const QByteArray& lengths, const char* key) {
      const auto result = load(lengths);
      return result.clips.isEmpty() && result.error.contains(QString("hstream_ui.highlights.") + key);
    };
    ok &= expect(
        refused(section("unanchored_goal_seconds: 18"), "goal_seconds"),
        "a baseline without the length of a goal's clip is refused by the key");
    ok &= expect(
        refused(section("goal_seconds: 12"), "unanchored_goal_seconds"),
        "a baseline without the length of a goal the clock ran through is refused by the key");
    ok &= expect(refused("hstream_ui: {}", "goal_seconds"), "a baseline without highlight settings is refused");
    ok &= expect(refused("", "goal_seconds"), "a baseline without any setting of the desktop's is refused");
    for (const char* value : {"0", "-20", "600.5", "soon", "null", "[20]"}) {
      ok &= expect(
          refused(section(QByteArray("goal_seconds: ") + value + ", unanchored_goal_seconds: 18"), "goal_seconds"),
          "a goal's clip length that is no length is refused by the key");
      ok &= expect(
          refused(
              section(QByteArray("goal_seconds: 12, unanchored_goal_seconds: ") + value), "unanchored_goal_seconds"),
          "the other clip length that is no length is refused by the key");
    }
    ok &= expect(
        had_root ? qputenv("HM_CONFIG_ROOT", previous_root) : qunsetenv("HM_CONFIG_ROOT"),
        "leave the test's own configuration root");
    const auto shipped = hm::ui::LoadScoreboardGoalClips(path, game, archive, 0);
    ok &= expect(
        shipped.clips.size() == 2 && shipped.clips[0].duration_ms == 20'000 && shipped.clips[1].duration_ms == 30'000,
        "the baseline the test started with gives the clips its lengths again");
  }

  // What a plan takes.
  HighlightPlan plan;
  plan.playback_start_ms = 0;
  HighlightInterval title;
  title.is_card = true;
  title.label = "Title";
  HighlightInterval early, late;
  early.label = "Early";
  early.event_mode = false;
  early.start_ms = 10'000;
  early.end_ms = 20'000;
  late.label = "Late";
  late.event_mode = false;
  late.start_ms = 150'000;
  late.end_ms = 160'000;
  plan.intervals = {title, early, late};
  ok &= expect(hm::ui::MergeEventClips(&plan, goals.clips) == 2, "a plan takes both goals");
  ok &= expect(
      plan.intervals.size() == 5 && plan.intervals[0].label == "Title" && plan.intervals[1].label == "Early" &&
          plan.intervals[2].event_id == "goal:home:1-0" && plan.intervals[3].label == "Late" &&
          plan.intervals[4].event_id == "goal:away:1-1",
      "each goal falls in after the last clip that begins no later");
  ok &= expect(hm::ui::MergeEventClips(&plan, goals.clips) == 0 && plan.intervals.size() == 5, "and takes them once");
  plan.intervals[2].label = "Renamed";
  plan.intervals[2].event_mode = false;
  plan.intervals[2].start_ms = 100'000;
  ok &= expect(hm::ui::MergeEventClips(&plan, goals.clips) == 0, "an edited clip is still its goal's");
  plan.dismissed_events.append(plan.intervals[4].event_id);
  plan.intervals.removeAt(4);
  ok &= expect(
      hm::ui::MergeEventClips(&plan, goals.clips) == 0 && plan.intervals.size() == 4, "a removed goal stays removed");
  {
    HighlightPlan cards;
    cards.playback_start_ms = 0;
    cards.intervals = {title};
    ok &= expect(
        hm::ui::MergeEventClips(&cards, goals.clips) == 2 && cards.intervals[0].label == "Title" &&
            cards.intervals[1].event_id == "goal:home:1-0",
        "goals follow the cards that open a reel");
    HighlightPlan later;
    later.playback_start_ms = 0;
    later.intervals = {title, late};
    ok &= expect(
        hm::ui::MergeEventClips(&later, {goals.clips[0]}) == 1 && later.intervals[1].event_id == "goal:home:1-0" &&
            later.intervals[2].label == "Late",
        "a goal before every clip goes before the first clip, after the opening cards");
    // An older build saves a plan without the events' ids: the clip of the goal's moment is still the goal's.
    HighlightPlan stripped;
    stripped.playback_start_ms = 0;
    stripped.intervals = goals.clips;
    for (auto& item : stripped.intervals)
      item.event_id.clear();
    ok &= expect(hm::ui::MergeEventClips(&stripped, goals.clips) == 0, "a clip at a goal's moment is not added twice");
    // Two goals the board showed at one whistle are placed at one moment, and each has its clip.
    QVector<HighlightInterval> whistle = {goals.clips[0], goals.clips[0]};
    whistle[1].event_id = "goal:away:1-1";
    whistle[1].label = "Goal: Wave, 1-1";
    HighlightPlan both;
    both.playback_start_ms = 0;
    ok &= expect(
        hm::ui::MergeEventClips(&both, whistle) == 2 && both.intervals.size() == 2 &&
            both.intervals[0].event_id == "goal:home:1-0" && both.intervals[1].event_id == "goal:away:1-1",
        "two goals of one moment are two clips");
    ok &= expect(hm::ui::MergeEventClips(&both, whistle) == 0, "each once");
    // A reel holds a thousand items and takes no goal past that.
    HighlightPlan full;
    full.playback_start_ms = 0;
    for (int i = 0; i < 999; ++i)
      full.intervals.append(early);
    ok &= expect(
        hm::ui::MergeEventClips(&full, goals.clips) == 1 && full.intervals.size() == 1000,
        "a reel takes goals up to its thousand items and no more");
  }
  {
    // The timeline of an archive is the file of exactly its name.
    ArchiveEntry numbered = archive;
    QTemporaryDir other_names;
    ok &= expect(other_names.isValid(), "a directory for other names");
    for (const char* name :
         {"game-42_scoreboard-3.jsonl.bak",
          "game-42_scoreboard-3.jsonl~",
          "old-game-42_scoreboard-3.jsonl",
          "game-42_scoreboard-31.jsonl",
          "game-42_scoreboard.jsonl"})
      ok &= expect(write_text(other_names.filePath(name), "x"), "write a file of another name");
    numbered.game_id = "game-42";
    numbered.generation = 3;
    ok &= expect(
        hm::ui::ScoreboardTimelinePath(other_names.path(), numbered).isEmpty(),
        "a file whose name only contains the timeline's is not the archive's timeline");
    ok &= expect(write_text(other_names.filePath("game-42_scoreboard-3.jsonl"), "x"), "write the timeline's name");
    ok &= expect(
        QFileInfo(hm::ui::ScoreboardTimelinePath(other_names.path(), numbered)).fileName() ==
            "game-42_scoreboard-3.jsonl",
        "the file of the archive's game and number is");
  }

  // The plan keeps the events with its clips, and the removed ones.
  const QString saved = QDir(game).filePath("_hockeymon/highlights.json");
  QString error;
  ok &= expect(hm::ui::SaveHighlightPlan(saved, plan, &error), "save a plan with events");
  HighlightPlan reopened;
  ok &= expect(hm::ui::LoadHighlightPlan(saved, &reopened, &error), "load it");
  ok &= expect(
      reopened.intervals.size() == 4 && reopened.intervals[2].event_id == "goal:home:1-0" &&
          reopened.intervals[1].event_id.isEmpty() && reopened.dismissed_events == QStringList{"goal:away:1-1"},
      "a plan keeps each clip's event and the events removed");
  ok &= expect(hm::ui::MergeEventClips(&reopened, goals.clips) == 0, "a reopened plan takes nothing again");
  {
    HighlightPlan authored;
    authored.playback_start_ms = 0;
    authored.intervals = {title, early};
    const QString plain = QDir(game).filePath("_hockeymon/authored.json");
    ok &= expect(hm::ui::SaveHighlightPlan(plain, authored, &error), "save a plan the author made alone");
    QFile file(plain);
    ok &= expect(file.open(QIODevice::ReadOnly), "read the authored plan");
    const QByteArray text = file.readAll();
    ok &= expect(
        !text.contains("event_id") && !text.contains("dismissed_events"),
        "a plan without scoreboard events is written as it always was");
  }
  // A saved row with its event id as it was written, and with four values that are no event id.
  {
    HighlightPlan one;
    one.playback_start_ms = 0;
    HighlightInterval row = early;
    row.event_id = "goal:home:1-0#2";
    one.intervals = {row};
    const QString written = QDir(game).filePath("_hockeymon/event.json");
    ok &= expect(hm::ui::SaveHighlightPlan(written, one, &error), "save a plan with an event");
    QFile file(written);
    ok &= expect(file.open(QIODevice::ReadOnly), "read the plan with an event");
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    for (const QJsonValue& event :
         {QJsonValue("goal:home:1-0#2"), QJsonValue(7), QJsonValue("Goal home"), QJsonValue(""), QJsonValue()}) {
      QJsonArray rows = root.value("intervals").toArray();
      QJsonObject first = rows.at(0).toObject();
      first.insert("event_id", event);
      rows.replace(0, first);
      QJsonObject document = root;
      document.insert("intervals", rows);
      ok &= expect(write_text(written, QJsonDocument(document).toJson()), "write the row");
      const bool valid = event.isString() && event.toString().startsWith("goal:");
      HighlightPlan loaded;
      const bool taken = hm::ui::LoadHighlightPlan(written, &loaded, &error);
      ok &= expect(
          taken == valid &&
              (!valid || (loaded.intervals.size() == 1 && loaded.intervals[0].event_id == "goal:home:1-0#2")),
          valid ? "a row's event id is read" : "an invalid event id is refused");
    }
  }
  // The same plan with a list of removed events, and with three values that are none.
  for (const char* removed :
       {R"("dismissed_events": ["goal:home:1-0"])",
        R"("dismissed_events": "goal:home:1-0")",
        R"("dismissed_events": [7])",
        R"("dismissed_events": ["Goal home"])"}) {
    const bool valid = QByteArray(removed).contains("[\"goal:home:1-0\"]");
    const QString written = QDir(game).filePath("_hockeymon/removed.json");
    ok &= expect(
        write_text(
            written, QByteArray(R"({"schema":2,"base_name":"reel","archive_path":"","intervals":[],)") + removed + "}"),
        "write a plan with removed events");
    HighlightPlan loaded;
    const bool taken = hm::ui::LoadHighlightPlan(written, &loaded, &error);
    ok &= expect(
        taken == valid && (!valid || loaded.dismissed_events == QStringList{"goal:home:1-0"}),
        valid ? "a plan's removed events are read" : "invalid removed events are refused");
  }
  {
    // A plan remembers at most a thousand removed events.
    const auto document = [](int count) {
      QJsonArray removed;
      for (int i = 0; i < count; ++i)
        removed.append(QString("goal:home:%1-0").arg(i + 1));
      return QJsonDocument(
                 QJsonObject{
                     {"schema", 2},
                     {"base_name", "reel"},
                     {"archive_path", ""},
                     {"intervals", QJsonArray()},
                     {"dismissed_events", removed}})
          .toJson();
    };
    const QString written = QDir(game).filePath("_hockeymon/many-removed.json");
    HighlightPlan loaded;
    ok &= expect(write_text(written, document(1000)), "write a thousand removed events");
    ok &= expect(
        hm::ui::LoadHighlightPlan(written, &loaded, &error) && loaded.dismissed_events.size() == 1000,
        "a thousand removed events are read");
    ok &= expect(write_text(written, document(1001)), "write one more");
    ok &= expect(!hm::ui::LoadHighlightPlan(written, &loaded, &error), "one more than a thousand is refused");
  }
  return ok ? 0 : 1;
}
