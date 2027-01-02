// A game's shifts as a person is shown them: the settings' one read, a game's lists as a set, a list with the
// game's corrections applied and the clocks held to each other, the four things said of a video, who a team is
// in its two meanings, the time nobody was named for, the two checks of what a list was made from, the period a
// shift is shown with, and the sentences. The archives are MP4s written by hand (SyntheticMp4.h). Every game,
// player and number is made up.
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "yaml-cpp/yaml.h"

namespace fs = std::filesystem;
using namespace hm::shifts;
namespace media = hm::media;
namespace baseline_config = hm::baseline_config;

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
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-shown-XXXXXX";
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
void Spit(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
constexpr CorrectionSettings kCorrect{0.5, 6000};
constexpr ReviewSettings kReview{0.8, 300000};
const PlayerKey kPlayer{"home", "17"};

// The baseline's values, with no gap that joins two shifts.
VideoSettings Video() {
  VideoSettings settings;
  settings.trim_to_play = true;
  settings.lead_in_ms = 3000;
  settings.tail_ms = 5000;
  settings.maximum_stoppage_ms = 60000;
  settings.merge_gap_ms = 0;
  settings.include_inferred = false;
  settings.minimum_confidence = 0.5;
  settings.routes = {"program_4k", "program", "program_mobile", "stitched"};
  return settings;
}
ShiftSettings Settings() {
  ShiftSettings settings;
  settings.video = Video();
  settings.correct = kCorrect;
  settings.review = kReview;
  settings.patience = std::chrono::milliseconds(1000);
  return settings;
}

int game_count = 0;
// A game directory named game-a, with one archive of a minute where a test asks for one.
fs::path NewGame(const fs::path& scratch, bool archive = false, const std::string& name = "game-a") {
  const fs::path game = scratch / ("root-" + std::to_string(++game_count)) / name;
  fs::create_directories(game);
  if (archive) {
    // A minute at 30 pictures a second, an IDR picture every third of a second.
    media::test::SyntheticMp4 shape;
    shape.pictures = 1800;
    shape.index_first = true;
    Spit(game / kArchive, media::test::MakeSyntheticMp4(shape));
  }
  return game;
}

// A list's shift, in seconds.
struct S {
  int64_t start_s, end_s;
  double confidence = 1;
  bool inferred = false;
};
Player Of(const std::string& side, const std::string& number, const std::vector<S>& shifts) {
  Player player;
  player.side = side;
  player.number = number;
  for (const S& given : shifts) {
    Shift shift;
    shift.start_ms = given.start_s * 1000;
    shift.end_ms = given.end_s * 1000;
    shift.confidence = given.confidence;
    shift.inferred = given.inferred;
    player.shifts.push_back(shift);
  }
  return player;
}
// An imported list of stays. With an archive it states where the archive begins, as an import leaves it.
ShiftList Imported(std::vector<Player> players, bool archive = false) {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.source.kind = "imported";
  list.source.format = "table";
  list.source.sha256 = std::string(64, 'a');
  if (archive) {
    ArchiveRecord record;
    record.name = kArchive;
    record.start_time_ms = 0;
    list.source.archive = record;
    list.clock.origin_ns = 0;
    list.clock.origin_source = "sidecar";
  }
  list.players = std::move(players);
  return list;
}

// Writes a document of the game's shift directory as a command does: under the lock.
void Save(const fs::path& game, const std::string& file, const std::string& bytes) {
  const auto lock = ShiftLock::Take(game, Waiting{});
  expect(lock.ok(), "the shift lock is taken: " + Said(lock.status()));
  if (lock.ok()) {
    const absl::Status saved = (*lock)->Save(file, bytes);
    expect(saved.ok(), file + " is saved: " + Said(saved));
  }
}
void SaveList(const fs::path& game, const ShiftList& list, const std::string& name = "imported-first") {
  const auto text = PrintShiftList(list);
  expect(text.ok(), "the list is one: " + Said(text.status()));
  if (text.ok())
    Save(game, name + ".json", *text);
}
Statement Say(StatementKind kind, const std::string& player, int64_t start_s, int64_t end_s) {
  Statement statement;
  statement.kind = kind;
  statement.side = player.substr(0, player.find(':'));
  statement.number = player.substr(player.find(':') + 1);
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}
// Appends one action to a game's corrections as `correct` does, against a list's clock.
void Correct(const fs::path& game, const std::vector<Statement>& statements, const Clock& clock = {}) {
  const auto lock = ShiftLock::Take(game, Waiting{});
  auto loaded = LoadCorrections(CorrectionsPath(game));
  expect(lock.ok() && loaded.ok(), "the corrections are loaded under the lock");
  if (!lock.ok() || !loaded.ok())
    return;
  json::Node tree = CorrectionsTreeToEdit(*loaded);
  AppendAction(&tree, loaded->corrections, statements, clock);
  const absl::Status saved = SaveCorrections(lock->get(), game, *loaded, tree);
  expect(saved.ok(), "the corrections are saved: " + Said(saved));
}

std::string Names(const std::vector<PlayerKey>& players) {
  std::string text;
  for (const PlayerKey& player : players)
    text += (text.empty() ? "" : " ") + PlayerName(player);
  return text;
}
std::string Names(const std::vector<ListName>& lists) {
  std::string text;
  for (const ListName& list : lists)
    text += (text.empty() ? "" : " ") + list.name;
  return text;
}

// ---- What more than one command asks.

void Asked(const fs::path& baseline_file) {
  // The time it is, as a document writes it.
  const std::time_t before = std::time(nullptr);
  const std::string now = NowUtc();
  const std::time_t after = std::time(nullptr);
  struct tm parts {};
  expect(
      now.size() == 20 && ::strptime(now.c_str(), "%Y-%m-%dT%H:%M:%SZ", &parts) != nullptr,
      "a time as written: " + now);
  const std::time_t said = ::timegm(&parts);
  expect(said >= before && said <= after, "the time it is, in UTC: " + now);
  for (const size_t at : {size_t{4}, size_t{7}})
    expect(now.size() == 20 && now[at] == '-', "the date's hyphens");
  expect(now.size() == 20 && now[10] == 'T' && now[13] == ':' && now[16] == ':' && now[19] == 'Z', "the time's marks");

  // A game's id is what is stated, else its directory's name.
  const std::string none = "INVALID_ARGUMENT: the game's id cannot be read from its directory: give --game-id";
  const std::vector<std::pair<std::string, std::string>> named = {
      {"/games/game-a", "game-a"},
      {"/games/game-a/", "game-a"},
      {"game-a", "game-a"},
      {"./game-a", "game-a"},
      {"/games/other/../game-a", "game-a"},
      {"/games/game-a/.", "game-a"},
      {"a b", "a b"},
  };
  for (const auto& [path, id] : named) {
    const auto found = GameIdOf(path, std::nullopt);
    expect(found.ok() && *found == id, "the id of " + path + " is " + id + ": " + Said(found.status()));
  }
  for (const char* path : {"", ".", "..", "/", "game-a/..", "./", "/games/.."})
    same(Said(GameIdOf(path, std::nullopt).status()), none, std::string("the id of `") + path + "`");
  const auto stated = GameIdOf("/", std::string("game-b"));
  expect(stated.ok() && *stated == "game-b", "a stated id is the id, whatever the directory");
  expect(*GameIdOf("/games/game-a", std::string("game-b")) == "game-b", "a stated id goes before the directory's name");
  for (const char* id : {"", ".", ".."})
    same(
        Said(GameIdOf("/games/game-a", std::string(id)).status()),
        none,
        std::string("a stated id `") + id + "` is none");

  // How long a busy admission is asked again.
  baseline_config::BaselineConfig baseline;
  baseline.path = baseline_file;
  const std::string fault = "INVALID_ARGUMENT: workflow.poll_interval_ms of the baseline (" + baseline_file.string() +
      ") must be a whole number of milliseconds from 1 to 60000";
  const auto patience_of = [&](const std::string& yaml) {
    baseline.values = YAML::Load(yaml);
    return AdmissionPatience(baseline);
  };
  for (const auto& [text, ms] : std::vector<std::pair<std::string, int>>{
           {"1", 1}, {"250", 250}, {"00250", 250}, {"60000", 60000}, {"\"75\"", 75}, {"0060", 60}}) {
    const auto patience = patience_of("workflow: {poll_interval_ms: " + text + "}");
    expect(patience.ok() && patience->count() == ms, "a patience of " + text + " ms: " + Said(patience.status()));
  }
  for (const char* text :
       {"0",
        "60001",
        "99999",
        "100000",
        "000250",
        "-1",
        "+5",
        "1.5",
        "2e3",
        "0x10",
        "abc",
        "\"\"",
        "~",
        "[250]",
        "{ms: 250}",
        "250 ",
        "2 50",
        "true"}) {
    const auto patience = patience_of(std::string("workflow: {poll_interval_ms: ") + text + "}");
    const bool fine = std::string(text) == "250 ";
    same(Said(patience.status()), fine ? "OK" : fault, std::string("a patience written `") + text + "`");
  }
  same(Said(patience_of("workflow: {}").status()), fault, "a baseline without the key");
  same(Said(patience_of("workflow: 250").status()), fault, "a workflow that is no map");
  same(Said(patience_of("workflow: [1, 2]").status()), fault, "a workflow that is a list");
  same(Said(patience_of("other: 1").status()), fault, "a baseline without the section");
  same(Said(patience_of("").status()), fault, "an empty baseline");
  same(Said(patience_of("[1, 2]").status()), fault, "a baseline that is a list");
}

// ---- The settings.

bool Same(const ShiftSettings& left, const ShiftSettings& right) {
  return left.video.trim_to_play == right.video.trim_to_play && left.video.lead_in_ms == right.video.lead_in_ms &&
      left.video.tail_ms == right.video.tail_ms && left.video.maximum_stoppage_ms == right.video.maximum_stoppage_ms &&
      left.video.merge_gap_ms == right.video.merge_gap_ms &&
      left.video.include_inferred == right.video.include_inferred &&
      left.video.minimum_confidence == right.video.minimum_confidence && left.video.routes == right.video.routes &&
      left.correct.drop_share == right.correct.drop_share &&
      left.correct.minimum_piece_ms == right.correct.minimum_piece_ms && left.review.below == right.review.below &&
      left.review.long_shift_ms == right.review.long_shift_ms && left.patience == right.patience;
}

void TheSettings(const fs::path& baseline_file) {
  baseline_config::BaselineConfig baseline;
  baseline.path = baseline_file;
  baseline.values = YAML::LoadFile(baseline_file.string());
  const std::string where = " (the baseline is " + baseline_file.string() + ")";

  // The shipped baseline: each block is what its own resolver reads, and the patience the poll interval.
  const auto read = ReadShiftSettings(baseline, true);
  expect(read.ok(), "the shipped baseline is read: " + Said(read.status()));
  if (read.ok()) {
    ShiftSettings wanted;
    wanted.video = *ResolveVideoSettings(baseline.values);
    wanted.correct = *ResolveCorrectionSettings(baseline.values);
    wanted.review = *ResolveReviewSettings(baseline.values);
    wanted.patience = *AdmissionPatience(baseline);
    expect(Same(*read, wanted), "the three blocks and the patience are the resolvers' own");
    expect(read->patience.count() > 0 && !read->video.routes.empty() && read->review.long_shift_ms > 0, "and are read");
    // A caller that writes nothing does not ask for the patience.
    const auto reader = ReadShiftSettings(baseline, false);
    wanted.patience = std::chrono::milliseconds(0);
    expect(reader.ok() && Same(*reader, wanted), "a reader's settings have no patience");
  }

  // A key that is missing or malformed is refused by its name, with the baseline's file; of several, the first
  // block's; the patience after the blocks, and only for a caller that writes.
  // A changed copy of the baseline. The copy is a struct of its own: a YAML node that is assigned to changes
  // for every handle on it.
  const auto copy = [&] {
    baseline_config::BaselineConfig changed;
    changed.path = baseline.path;
    changed.values = YAML::Clone(baseline.values);
    return changed;
  };
  const auto without = [&](const std::vector<std::pair<std::string, std::string>>& keys, bool writes) {
    baseline_config::BaselineConfig changed = copy();
    for (const auto& [block, key] : keys) {
      if (block == "workflow")
        changed.values["workflow"].remove(key);
      else
        changed.values["shifts"][block].remove(key);
    }
    return Said(ReadShiftSettings(changed, writes).status());
  };
  const std::string video = "INVALID_ARGUMENT: shifts.video.tail_seconds is missing" + where;
  const std::string correct = "INVALID_ARGUMENT: shifts.correct.drop_share is missing" + where;
  const std::string review = "INVALID_ARGUMENT: shifts.review.below is missing" + where;
  const std::string patience = "INVALID_ARGUMENT: workflow.poll_interval_ms of the baseline (" +
      baseline_file.string() + ") must be a whole number of milliseconds from 1 to 60000";
  same(without({{"video", "tail_seconds"}}, false), video, "a key of the video's block");
  same(without({{"correct", "drop_share"}}, false), correct, "a key of the corrections' block");
  same(without({{"review", "below"}}, false), review, "a key of the review's block");
  same(
      without({{"video", "tail_seconds"}, {"correct", "drop_share"}, {"review", "below"}}, true),
      video,
      "three faults: the video's is said");
  same(
      without({{"correct", "drop_share"}, {"review", "below"}}, true), correct, "two faults: the corrections' is said");
  same(
      without({{"review", "below"}, {"workflow", "poll_interval_ms"}}, true),
      review,
      "a block's fault goes before the patience's");
  same(without({{"workflow", "poll_interval_ms"}}, true), patience, "a writer without the poll interval");
  same(without({{"workflow", "poll_interval_ms"}}, false), "OK", "a reader does not ask for the poll interval");
  same(without({}, true), "OK", "nothing taken out");
  {
    baseline_config::BaselineConfig changed = copy();
    changed.values["shifts"]["review"]["below"] = "much";
    same(
        Said(ReadShiftSettings(changed, false).status()),
        "INVALID_ARGUMENT: shifts.review.below must be a number from 0 to 1" + where,
        "a key that is not what it has to be");
  }

  // The baseline this process uses is read once, and what its load refuses is the answer.
  const auto own = ReadShiftSettings(true);
  expect(own.ok() && read.ok() && Same(*own, *read), "the process's baseline gives the same: " + Said(own.status()));
  const std::string before = std::getenv("HM_CONFIG_ROOT") ? std::getenv("HM_CONFIG_ROOT") : "";
  ::setenv("HM_CONFIG_ROOT", "/nowhere/no-configuration-here", 1);
  const auto refused = ReadShiftSettings(false);
  const auto loaded = baseline_config::load();
  expect(!refused.ok() && !loaded.ok(), "a configuration directory that is not there is refused");
  same(Said(refused.status()), Said(loaded.status()), "in the words of the baseline's load");
  if (before.empty())
    ::unsetenv("HM_CONFIG_ROOT");
  else
    ::setenv("HM_CONFIG_ROOT", before.c_str(), 1);
}

// ---- A game's lists as a set.

void GameLists(const fs::path& scratch) {
  const fs::path game = NewGame(scratch);
  expect(Lists(game).empty(), "a game without private state has no list");
  same(
      Said(ChooseAmong(Lists(game), "", std::nullopt).status()),
      "NOT_FOUND: the game has no shift list",
      "and no choice");
  const ShiftList list = Imported({Of("home", "17", {{10, 40}})});
  SaveList(game, list, "imported-b");
  SaveList(game, list, "imported-a");
  // Every file that is named as a list is, by name; nothing else of the directory.
  const fs::path shifts = ShiftDirectory(game);
  for (const char* other :
       {"roster.json", "corrections.json", "notes.json", "shifts-3.evidence", "imported-A.json", "shifts-x.json"})
    Spit(shifts / other, "{}");
  fs::create_directories(shifts / "shifts-9.json");
  fs::create_symlink(shifts / "imported-a.json", shifts / "imported-link.json");
  auto lists = Lists(game);
  same(Names(lists), "imported-a imported-b", "two imports, by name; no directory, no link, no other document");
  expect(
      lists.size() == 2 && lists[0].imported && lists[1].imported && lists[0].run == 0,
      "each says that it is an import");
  same(
      Said(ChooseAmong(lists, "", std::nullopt).status()),
      "INVALID_ARGUMENT: the game has 2 imported lists and no detected one: name one of imported-a, imported-b",
      "two imports leave a choice");

  SaveList(game, list, "shifts-3");
  SaveList(game, list, "shifts--frame135-8");
  lists = Lists(game);
  same(Names(lists), "imported-a imported-b shifts--frame135-8 shifts-3", "detections beside the imports, by name");
  expect(
      lists.size() == 4 && !lists[2].imported && lists[2].label == "frame135" && lists[2].run == 8,
      "a detection says its label and its run");
  expect(
      lists.size() == 4 && !lists[3].imported && lists[3].label.empty() && lists[3].run == 3,
      "and its run alone where it has no label");
  // The game's choice among the very lists that were listed: the detection of the highest number.
  auto chosen = ChooseAmong(lists, "", std::nullopt);
  expect(
      chosen.ok() && chosen->name == "shifts--frame135-8",
      "the game's choice is the newest detection: " + Said(chosen.status()));
  const auto of_game = ChooseList(game, "", std::nullopt);
  expect(of_game.ok() && chosen.ok() && of_game->name == chosen->name, "which is what a command that names none reads");
  chosen = ChooseAmong(lists, "", 3);
  expect(chosen.ok() && chosen->name == "shifts-3", "a run's list by its number");
  chosen = ChooseAmong(lists, "imported-b", std::nullopt);
  expect(chosen.ok() && chosen->name == "imported-b" && chosen->imported, "a list by its name");
  same(
      Said(ChooseAmong(lists, "imported-c", std::nullopt).status()),
      "NOT_FOUND: the game has no list imported-c",
      "a name the set lacks");
  same(Said(ChooseAmong(lists, "", 4).status()), "NOT_FOUND: the game has no list of run 4", "a run the set lacks");
  // The choice is made of the lists it is given, not of the game's: a set without the detections chooses
  // otherwise.
  lists.resize(1);
  chosen = ChooseAmong(lists, "", std::nullopt);
  expect(chosen.ok() && chosen->name == "imported-a", "the only list of a set is its choice");
  expect(
      ChooseAmong({}, "shifts-3", std::nullopt).status().code() == absl::StatusCode::kNotFound,
      "an empty set holds no list");
}

// ---- A list as it is shown.

void Shown(const fs::path& scratch) {
  const fs::path game = NewGame(scratch);
  same(
      Said(OpenShownList(game, "", std::nullopt, kCorrect).status()),
      "NOT_FOUND: the game has no shift list",
      "a game without a list");
  ShiftList list = Imported({Of("home", "17", {{10, 40}, {100, 130}}), Of("away", "9", {{20, 50}})});
  SaveList(game, list);

  // Without corrections: the list as it was written.
  auto shown = OpenShownList(game, "", std::nullopt, kCorrect);
  expect(shown.ok(), "a list without corrections is shown: " + Said(shown.status()));
  if (!shown.ok())
    return;
  same(shown->chosen.name, "imported-first", "the game's one list is its choice");
  same(shown->list_sha256, json::Sha256Hex(Slurp(ListPath(game, "imported-first"))), "the hash is of the list's bytes");
  expect(
      shown->corrections.sha256.empty() && shown->corrections.corrections.revision == 0,
      "a game without corrections has none");
  expect(shown->notes.empty(), "and nothing is taken on trust");
  expect(
      shown->effective.players.size() == 2 && shown->effective.players[0].shifts.size() == 2 &&
          shown->effective.players[0].shifts[1].state == ShiftState::kImported,
      "the shifts are the list's");
  expect(shown->list.players.size() == 2 && shown->list.players[1].number == "9", "the list is read");

  // With corrections: they are applied. Neither states a clock member, so one clock is taken on trust.
  Correct(game, {Say(StatementKind::kOffShift, "home:17", 100, 130), Say(StatementKind::kOn, "away:9", 200, 230)});
  shown = OpenShownList(game, "imported-first", std::nullopt, kCorrect);
  expect(shown.ok(), "a list with corrections is shown: " + Said(shown.status()));
  if (!shown.ok())
    return;
  same(shown->corrections.sha256, json::Sha256Hex(Slurp(CorrectionsPath(game))), "the corrections as they were loaded");
  expect(
      shown->corrections.corrections.revision == 1 && shown->corrections.corrections.statements.size() == 2,
      "their statements");
  expect(
      shown->effective.players[0].shifts.size() == 2 &&
          shown->effective.players[0].shifts[1].state == ShiftState::kDropped,
      "a dropped shift is shown as dropped");
  expect(
      shown->effective.players[1].shifts.size() == 2 &&
          shown->effective.players[1].shifts[1].state == ShiftState::kAdded,
      "an added shift is shown");
  expect(shown->notes.size() == 1, "one thing is taken on trust");
  if (shown->notes.size() == 1)
    same(
        shown->notes[0],
        "the game's corrections and the list imported-first state nothing of their clocks that can be compared: that "
        "they are on one clock is taken on trust",
        "what is taken on trust");
  // The settings decide what a statement does: a share no statement reaches drops nothing.
  const auto strict = OpenShownList(game, "", std::nullopt, CorrectionSettings{1.0, 6000});
  expect(
      strict.ok() && strict->effective.players[0].shifts[1].state == ShiftState::kDropped,
      "a statement over a whole shift drops it at any share");

  // A list that is not there, by name and by run; a document that is no list.
  same(
      Said(OpenShownList(game, "imported-second", std::nullopt, kCorrect).status()),
      "NOT_FOUND: the game has no list imported-second",
      "a list by a name the game lacks");
  same(
      Said(OpenShownList(game, "", 3, kCorrect).status()),
      "NOT_FOUND: the game has no list of run 3",
      "a run the game has no list of");
  same(
      Said(OpenShownList(game, "a list", std::nullopt, kCorrect).status()),
      "INVALID_ARGUMENT: a list is named imported-NAME, or shifts with its run's label and number, such as shifts-3; "
      "what was given is neither",
      "a name that is no list's");
  Spit(ListPath(game, "imported-broken"), "{\"schema\": \"another\"}");
  const auto broken = OpenShownList(game, "imported-broken", std::nullopt, kCorrect);
  expect(
      broken.status().code() == absl::StatusCode::kInvalidArgument &&
          broken.status().message().rfind(ListPath(game, "imported-broken").string() + ": ", 0) == 0,
      "a document that is no list is refused with its file's path: " + Said(broken.status()));
  Spit(ListPath(game, "imported-words"), "no JSON");
  const auto words = OpenShownList(game, "imported-words", std::nullopt, kCorrect);
  expect(
      !words.ok() && words.status().message().rfind(ListPath(game, "imported-words").string() + ": ", 0) == 0,
      "a file that is no JSON too: " + Said(words.status()));
  // A list larger than a list may be is refused by its size, in the read's words.
  const fs::path huge = ListPath(game, "imported-huge");
  Spit(huge, std::string(kMaximumShiftListBytes + 1, ' '));
  same(
      Said(OpenShownList(game, "imported-huge", std::nullopt, kCorrect).status()),
      "INVALID_ARGUMENT: " + huge.string() + " is larger than a shift list (" + std::to_string(kMaximumShiftListBytes) +
          " bytes at most)",
      "a list that is too large");
  fs::remove(huge);
  Spit(CorrectionsPath(game), "no JSON");
  const auto spoiled = OpenShownList(game, "imported-first", std::nullopt, kCorrect);
  expect(
      spoiled.status().code() == absl::StatusCode::kDataLoss &&
          spoiled.status().message().rfind(CorrectionsPath(game).string() + ": is not JSON", 0) == 0,
      "corrections that do not read are no corrections to apply: " + Said(spoiled.status()));

  // Clocks. Corrections made against a list that states its cameras' first chapters are held to the chapters
  // of every list they are applied to.
  const fs::path timed = NewGame(scratch);
  ShiftList detected = Imported({Of("home", "17", {{10, 40}})});
  detected.clock.first_chapters = {"left-1.mp4", "right-1.mp4"};
  detected.clock.frame_rate = std::pair<int64_t, int64_t>{30, 1};
  detected.clock.left_offset_ns = 0;
  detected.clock.right_offset_ns = 40'000'000;
  SaveList(timed, detected, "shifts-3");
  Correct(timed, {Say(StatementKind::kOn, "home:17", 60, 90)}, detected.clock);
  shown = OpenShownList(timed, "", std::nullopt, kCorrect);
  expect(
      shown.ok() && shown->notes.empty(),
      "a list on the corrections' clock is shown, and nothing is on trust: " + Said(shown.status()));
  expect(shown.ok() && shown->effective.players[0].shifts.size() == 2, "with the corrections applied");
  // Another run of the recording, synchronized a frame apart: the same clock.
  ShiftList again = detected;
  again.clock.right_offset_ns = 40'000'000 + 33'333'333;
  SaveList(timed, again, "shifts-4");
  shown = OpenShownList(timed, "shifts-4", std::nullopt, kCorrect);
  expect(shown.ok() && shown->notes.empty(), "an offset within a frame is the same clock: " + Said(shown.status()));
  // Other cameras' chapters, and an offset two frames away: another clock, and nothing is shown.
  ShiftList other = detected;
  other.clock.first_chapters = {"left-7.mp4", "right-1.mp4"};
  SaveList(timed, other, "shifts-5");
  same(
      Said(OpenShownList(timed, "shifts-5", std::nullopt, kCorrect).status()),
      "FAILED_PRECONDITION: the list is on another clock than the game's corrections were made on: the cameras' first "
      "chapters are others. The corrections are not applied to it",
      "a list of other chapters");
  ShiftList apart = detected;
  apart.clock.right_offset_ns = 40'000'000 + 70'000'000;
  SaveList(timed, apart, "shifts-6");
  const auto refused = OpenShownList(timed, "shifts-6", std::nullopt, kCorrect);
  expect(
      refused.status().code() == absl::StatusCode::kFailedPrecondition &&
          refused.status().message().find("right_offset_ns is 110000000 in the list and 40000000 in the corrections") !=
              std::string_view::npos,
      "an offset two frames away says by how much the clocks differ: " + Said(refused.status()));
  // A list that states nothing of its clock beside such corrections: on trust again.
  SaveList(timed, Imported({Of("home", "17", {{10, 40}})}), "imported-plain");
  shown = OpenShownList(timed, "imported-plain", std::nullopt, kCorrect);
  expect(
      shown.ok() && shown->notes.size() == 1 &&
          shown->notes[0].find("the list imported-plain state nothing") != std::string::npos,
      "a list without a clock is taken on trust, by its name");
}

// ---- Times and periods.

void TimesAndPeriods() {
  ShiftList list = Imported({Of("home", "17", {{10, 40}})});
  ShownTimes times = TimesOf(list);
  expect(times.origin_ms == 0, "a list without an archive counts from the game's start");
  same(times.said, "times are game time", "and says so");
  list.clock.origin_ns = 754'000'000'000;
  times = TimesOf(list);
  expect(
      times.origin_ms == 0 && times.said == "times are game time",
      "an origin without an archive is a run's, not a player's");
  ArchiveRecord record;
  record.name = kArchive;
  list.source.archive = record;
  times = TimesOf(list);
  expect(times.origin_ms == 754'000, "with its archive a list counts from where the archive begins, in milliseconds");
  same(times.said, std::string("times are positions in ") + kArchive, "and names the archive");
  list.clock.origin_ns = 754'000'999'999;
  expect(TimesOf(list).origin_ms == 754'000, "an origin is cut to its millisecond");
  list.clock.origin_ns.reset();
  expect(
      TimesOf(list).origin_ms == 0 && TimesOf(list).said == "times are game time",
      "an archive without an origin gives no position");

  // The period a span is shown with: the first it overlaps.
  list.periods = {{1, 0, 1'200'000}, {2, 1'500'000, 2'700'000}, {3, 3'000'000, 4'200'000}};
  const auto period = [&](int64_t start_s, int64_t end_s) {
    const Period* found = FirstPeriodOverlapped(list, start_s * 1000, end_s * 1000);
    return found ? found->number : int64_t{0};
  };
  expect(period(10, 40) == 1, "a span inside a period");
  expect(period(1190, 1600) == 1, "a span over two periods is shown with the first");
  expect(period(1200, 1500) == 0, "a span in the intermission, which touches both, overlaps none");
  expect(period(1199, 1201) == 1, "a span that ends just inside the intermission");
  expect(period(1499, 1501) == 2, "a span that begins in the intermission is shown with the period it reaches");
  expect(period(1500, 1501) == 2, "a span from a period's first moment");
  expect(period(2700, 2800) == 0, "a span from a period's end on is not in it");
  expect(period(2699, 2700) == 2, "a span up to a period's end is");
  expect(period(0, 5000) == 1, "a span over the whole game");
  expect(period(4200, 5000) == 0 && period(5000, 6000) == 0, "a span after the last period");
  expect(
      FirstPeriodOverlapped(list, 1'500'000, 1'500'001) == &list.periods[1],
      "the period itself is answered, of the list");
  list.periods.clear();
  expect(period(10, 40) == 0, "a list without periods has none");
  // Another rule than a clip's title: a stay that begins in an intermission and is played in the next period.
  list.periods = {{1, 0, 1'200'000}, {2, 1'500'000, 2'700'000}};
  list.play = std::vector<Span>{{0, 1'200'000}, {1'500'000, 2'700'000}};
  list.players = {Of("home", "17", {{1190, 1600}})};
  const EffectiveList effective = EffectiveShifts(list, Corrections{}, kCorrect);
  const ClipPlan plan =
      PlanClips(effective.players[0], list, Video(), Inclusion::kCertain, ArchiveTimes{0, 0, 4'200'000}, kReview);
  expect(
      plan.clips.size() == 1 && plan.clips[0].period == 1 && period(1190, 1600) == 1,
      "a stay over an intermission: both rules say the first period");
  list.players = {Of("home", "17", {{1300, 1600}})};
  const EffectiveList late = EffectiveShifts(list, Corrections{}, kCorrect);
  const ClipPlan played =
      PlanClips(late.players[0], list, Video(), Inclusion::kCertain, ArchiveTimes{0, 0, 4'200'000}, kReview);
  expect(
      played.clips.size() == 1 && played.clips[0].period == 2 && period(1300, 1600) == 2,
      "a stay from an intermission on: both say the period it is played in");
  list.periods = {{1, 0, 1'400'000}, {2, 1'500'000, 2'700'000}};
  const ClipPlan trimmed =
      PlanClips(late.players[0], list, Video(), Inclusion::kCertain, ArchiveTimes{0, 0, 4'200'000}, kReview);
  expect(
      trimmed.clips.size() == 1 && trimmed.clips[0].period == 2 && period(1300, 1600) == 1,
      "where a period runs on past its play, a clip is titled by the play its stay is cut to and the shown span "
      "by what it overlaps");
}

// ---- Whether a video is current.

void Videos(const fs::path& scratch) {
  same(VideoStateName(VideoState::kNone), "none", "no video");
  same(VideoStateName(VideoState::kCurrent), "current", "a current video");
  same(VideoStateName(VideoState::kOutOfDate), "out of date", "a video a cut would write otherwise");
  same(VideoStateName(VideoState::kNotChecked), "not checked", "a video whose archive does not open");
  same(VideoStateWord(true), "current", "the word of a current video");
  same(VideoStateWord(false), "out of date", "the word of an older one");
  same(VideoStateWord(std::nullopt), "not checked", "the word of one that could not be checked");

  const fs::path game = NewGame(scratch, true);
  const ShiftList list = Imported({Of("home", "17", {{8, 20}, {30, 41}})}, true);
  SaveList(game, list);
  VideoSourceRequest request;
  request.game = game;
  request.game_id = "game-a";
  request.routes = Video().routes;
  request.correct = kCorrect;
  const auto source = OpenVideoSource(request);
  expect(source.ok(), "the game's archive opens: " + Said(source.status()));
  if (!source.ok())
    return;
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(plan.ok(), "the player's video is planned: " + Said(plan.status()));
  if (!plan.ok())
    return;
  VideoExport how;
  how.patience = std::chrono::milliseconds(1000);
  how.created_utc = "2026-12-29T19:30:02Z";
  const auto exported = ExportPlayerVideo(*source, *plan, how);
  expect(exported.ok() && exported->outcome == VideoOutcome::kWritten, "the video is cut: " + Said(exported.status()));
  const PublishedVideos found = ListVideos(game);
  expect(found.videos.size() == 1 && found.videos[0].present, "the game has one video");
  if (found.videos.size() != 1)
    return;
  const PublishedVideo& video = found.videos[0];
  const ShiftSettings settings = Settings();

  // The list as it stands: a cut made now would write the video again. Asked twice, the archive is opened once.
  const EffectiveList& as_cut = source->effective;
  VideoStates states(game, "imported-first", settings);
  expect(states.Current(video, as_cut) == std::optional<bool>(true), "a video of the list as it stands is current");
  expect(states.StateOf(&video, as_cut) == VideoState::kCurrent, "the same as one of the four");
  expect(states.StateOf(nullptr, as_cut) == VideoState::kNone, "no video is none");
  // The list as a correction leaves it: a cut made now would write another video.
  Corrections corrections;
  corrections.statements = {Say(StatementKind::kOffShift, "home:17", 30, 41)};
  corrections.statements[0].action = 1;
  const EffectiveList dropped = EffectiveShifts(list, corrections, kCorrect);
  expect(
      states.Current(video, dropped) == std::optional<bool>(false),
      "a video of a shift that was dropped since is out of date");
  expect(states.StateOf(&video, dropped) == VideoState::kOutOfDate, "the same as one of the four");
  expect(states.Current(video, as_cut) == std::optional<bool>(true), "and current again for the list as it was");
  // A statement that leaves the plan as it was leaves the video current: the time is not in a clip.
  corrections.statements = {Say(StatementKind::kOffSpan, "home:17", 50, 55)};
  corrections.statements[0].action = 1;
  expect(
      states.Current(video, EffectiveShifts(list, corrections, kCorrect)) == std::optional<bool>(true),
      "a correction outside its clips leaves a video current");
  expect(states.unchecked().empty(), "nothing went unchecked");
  // The settings are part of the plan: a longer tail is another cut.
  ShiftSettings longer = settings;
  longer.video.tail_ms = 7000;
  VideoStates with_longer_tail(game, "imported-first", longer);
  expect(
      with_longer_tail.Current(video, as_cut) == std::optional<bool>(false),
      "a video cut with other settings is out of date");

  // A video cut from another archive of the list's run is held to that archive, which begins where the list's
  // clock does: the game's id is what says that the two archives are of one run.
  const std::string other_route = "game-a-program_mobile_output-with-audio-3.mp4";
  fs::copy_file(game / kArchive, game / other_route);
  VideoSourceRequest of_route = request;
  of_route.archive = other_route;
  const auto route_source = OpenVideoSource(of_route);
  expect(route_source.ok(), "the run's other archive opens: " + Said(route_source.status()));
  if (route_source.ok()) {
    const auto route_plan = PlanPlayerVideo(*route_source, kPlayer, Video(), Inclusion::kCertain);
    expect(route_plan.ok(), "a video of it is planned: " + Said(route_plan.status()));
    if (route_plan.ok()) {
      const auto cut = ExportPlayerVideo(*route_source, *route_plan, how);
      expect(cut.ok() && cut->outcome == VideoOutcome::kWritten, "and cut: " + Said(cut.status()));
    }
    const PublishedVideos both = ListVideos(game);
    const PublishedVideo* of_the_route = nullptr;
    for (const PublishedVideo& one : both.videos)
      if (one.sidecar.archive_name == other_route)
        of_the_route = &one;
    expect(of_the_route != nullptr, "the game has a video of the other archive");
    VideoStates of_both(game, "imported-first", settings);
    if (of_the_route)
      expect(
          of_both.Current(*of_the_route, as_cut) == std::optional<bool>(true),
          "a video cut from the run's other archive is current");
    expect(of_both.unchecked().empty(), "and nothing went unchecked");
  }
  // The cases below have a game with the one archive again.
  fs::remove(game / other_route);

  // A review file is held to its own plan, which the review settings are part of: the shifts a person is
  // shown to look at.
  const fs::path unsure_game = NewGame(scratch, true);
  SaveList(unsure_game, Imported({Of("home", "17", {{8, 20, 0.7}, {30, 41}})}, true));
  VideoSourceRequest for_review = request;
  for_review.game = unsure_game;
  for_review.review = kReview;
  const auto review_source = OpenVideoSource(for_review);
  expect(review_source.ok(), "the game of an unsure shift opens: " + Said(review_source.status()));
  if (review_source.ok()) {
    const auto review_plan = PlanPlayerVideo(*review_source, kPlayer, Video(), Inclusion::kUncertain);
    expect(review_plan.ok(), "a review file is planned: " + Said(review_plan.status()));
    if (review_plan.ok()) {
      const auto cut = ExportPlayerVideo(*review_source, *review_plan, how);
      expect(cut.ok() && cut->outcome == VideoOutcome::kWritten, "and cut: " + Said(cut.status()));
    }
    const PublishedVideos reviewed = ListVideos(unsure_game);
    expect(reviewed.videos.size() == 1 && reviewed.videos[0].sidecar.form == "review", "the game has one review file");
    if (reviewed.videos.size() == 1) {
      VideoStates of_review(unsure_game, "imported-first", settings);
      expect(
          of_review.Current(reviewed.videos[0], review_source->effective) == std::optional<bool>(true),
          "a review file of the list as it stands is current");
      ShiftSettings stricter = settings;
      stricter.review.below = 0.6;
      VideoStates of_stricter(unsure_game, "imported-first", stricter);
      expect(
          of_stricter.Current(reviewed.videos[0], review_source->effective) == std::optional<bool>(false),
          "with other review settings a cut would hold other shifts: it is out of date");
    }
  }

  // The archive is gone: who asks anew cannot tell, and says why in one line however many videos of that
  // archive are asked for.
  fs::rename(game / kArchive, game / "elsewhere.mp4");
  VideoStates later(game, "imported-first", settings);
  expect(!later.Current(video, as_cut).has_value(), "a video whose archive is gone cannot be checked");
  expect(later.StateOf(&video, as_cut) == VideoState::kNotChecked, "the same as one of the four");
  expect(!later.Current(video, dropped).has_value(), "whatever the list");
  expect(later.unchecked().size() == 1, "one line an archive says why");
  if (later.unchecked().size() == 1)
    expect(
        later.unchecked()[0].rfind(
            std::string("whether the videos cut from ") + kArchive + " are current is not checked: ", 0) == 0 &&
            later.unchecked()[0].size() >
                std::string("whether the videos cut from  are current is not checked: ").size() +
                    std::string(kArchive).size(),
        "the line names the archive and the reason: " + later.unchecked()[0]);
  fs::rename(game / "elsewhere.mp4", game / kArchive);
  // A second archive's video has a line of its own.
  PublishedVideo of_other = video;
  of_other.sidecar.archive_name = "game-a-program_output-with-audio-3.mp4";
  expect(
      !later.Current(of_other, as_cut).has_value() && later.unchecked().size() == 2,
      "each archive that does not open has its line");
  // A list the game has not: the source does not open.
  VideoStates of_no_list(game, "imported-other", settings);
  expect(
      !of_no_list.Current(video, as_cut).has_value() && of_no_list.unchecked().size() == 1 &&
          of_no_list.unchecked()[0].find("the game has no list imported-other") != std::string::npos,
      "a list that is not there is said");
  // A directory whose name is no game's id: the archives are named by the id.
  VideoStates nameless(".", "imported-first", settings);
  expect(!nameless.Current(video, as_cut).has_value(), "a game without an id cannot be checked");
  expect(nameless.unchecked().size() == 1, "and says so once");
  if (nameless.unchecked().size() == 1)
    same(
        nameless.unchecked()[0],
        std::string("whether the videos cut from ") + kArchive +
            " are current is not checked: the game's id cannot be read from its directory, and the archives are "
            "named by it",
        "what a game without an id says");

  // Which video a player's line speaks of: the newest that is there and is no review file.
  const auto made = [](const std::string& name,
                       const std::string& side,
                       const std::string& number,
                       const std::string& form,
                       bool present,
                       const std::string& archive = kArchive) {
    PublishedVideo made;
    made.file_name = name;
    made.present = present;
    made.sidecar.side = side;
    made.sidecar.number = number;
    made.sidecar.form = form;
    made.sidecar.archive_name = archive;
    return made;
  };
  EffectivePlayer player;
  player.side = "home";
  player.number = "17";
  const std::vector<PublishedVideo> videos = {
      made("v1", "home", "17", "copy", true),
      made("other-side", "away", "17", "copy", true),
      made("v2", "home", "17", "copy", true),
      made("other-number", "home", "71", "copy", true),
      made("v3-of-another-archive", "home", "17", "copy", true, "game-a-program_output-with-audio-3.mp4"),
      made("review", "home", "17", "review", true),
      made("gone", "home", "17", "copy", false),
  };
  const PublishedVideo* newest = NewestVideo(videos, player);
  expect(newest == &videos[4], "the newest video of the player that is there and is no review file");
  newest = NewestVideo(videos, player, kArchive);
  expect(newest == &videos[2], "the newest that was cut from a named archive");
  expect(
      NewestVideo(videos, player, "game-a-stitched_output-with-audio-3.mp4") == nullptr,
      "none of an archive he has no video of");
  player.number = "71";
  expect(NewestVideo(videos, player) == &videos[3], "another player's");
  player.side = "away";
  expect(NewestVideo(videos, player) == nullptr, "a player without a video has none");
  player.number = "17";
  expect(NewestVideo(videos, player) == &videos[1], "the side is part of who a player is");
  expect(NewestVideo({}, player) == nullptr, "a game without videos");
  const std::vector<PublishedVideo> only_review = {
      made("review", "home", "17", "review", true), made("gone", "home", "17", "copy", false)};
  player.side = "home";
  expect(NewestVideo(only_review, player) == nullptr, "a review file and a video that is gone are no video of his");
}

// ---- Who a team is.

void Teams() {
  // The own team: the roster's dressed skaters of the own side, in the roster's order.
  LoadedRoster roster;
  same(
      Said(OwnTeam(roster).status()),
      "NOT_FOUND: the game has no roster, which says whose videos --own cuts: `hstream-shifts roster GAME --set "
      "SIDE=LIST --own SIDE` types one",
      "a game without a roster");
  roster.sha256 = std::string(64, 'b');
  roster.roster.home = {{"22"}, {"4"}, {"31", true}, {"9", false, false}, {"u1"}};
  roster.roster.away = {{"7"}, {"30", true}};
  same(
      Said(OwnTeam(roster).status()),
      "NOT_FOUND: the game's roster does not say which side is the owner's: `hstream-shifts roster GAME --own SIDE` "
      "does",
      "a roster without an own side");
  roster.roster.own = "home";
  auto team = OwnTeam(roster);
  expect(team.ok(), "the own team: " + Said(team.status()));
  same(
      team.ok() ? Names(*team) : "",
      "home:22 home:4 home:u1",
      "its dressed skaters: no goalie, nobody who is not dressed");
  roster.roster.own = "away";
  team = OwnTeam(roster);
  same(team.ok() ? Names(*team) : "", "away:7", "the other side as the own one");
  roster.roster.away = {{"30", true}, {"8", false, false}};
  same(
      Said(OwnTeam(roster).status()),
      "NOT_FOUND: the game's roster lists no dressed skater of its own side, away",
      "an own side of a goalie and a player who is not dressed");
  roster.roster.away.clear();
  same(
      Said(OwnTeam(roster).status()),
      "NOT_FOUND: the game's roster lists no dressed skater of its own side, away",
      "an own side without players");

  // A side's team: every player of the side with a shift, but its goalies, in the list's order; a player only
  // a statement gave a shift among them, and one whose every shift is dropped too: he is of the list.
  ShiftList list = Imported(
      {Of("home", "22", {{10, 40}}),
       Of("away", "9", {{20, 50}}),
       Of("home", "31", {{0, 600}}),
       Of("home", "4", {}),
       Of("home", "8", {{60, 90}})});
  list.players[2].role = "goalie";
  Corrections corrections;
  corrections.statements = {
      Say(StatementKind::kOn, "home:71", 100, 130), Say(StatementKind::kOffShift, "home:8", 60, 90)};
  const EffectiveList effective = EffectiveShifts(list, corrections, kCorrect);
  team = TeamOf(effective, "home", "shifts-3");
  same(team.ok() ? Names(*team) : Said(team.status()), "home:22 home:8 home:71", "a side's team");
  team = TeamOf(effective, "away", "shifts-3");
  same(team.ok() ? Names(*team) : Said(team.status()), "away:9", "the other side's");
  const EffectiveList of_one_side =
      EffectiveShifts(Imported({Of("home", "22", {{10, 40}}), Of("away", "9", {})}), Corrections{}, kCorrect);
  same(
      Said(TeamOf(of_one_side, "away", "shifts-3").status()),
      "NOT_FOUND: the list shifts-3 holds no shift of a away player",
      "a side without a shift");
  EffectiveList goalies = EffectiveShifts(
      Imported({Of("home", "22", {{10, 40}}), Of("away", "30", {{0, 600}}), Of("away", "9", {})}),
      Corrections{},
      kCorrect);
  same(
      Names(*TeamOf(goalies, "away", "imported-first")),
      "away:30",
      "a player with a shift is of the team until the list calls him a goalie");
  goalies.players[1].role = "goalie";
  same(
      Said(TeamOf(goalies, "away", "imported-first").status()),
      "NOT_FOUND: the list imported-first holds no shift of a away player",
      "a side whose goalie alone has a shift, by the list's name");
  same(
      Said(TeamOf(EffectiveList{}, "home", "shifts-3").status()),
      "NOT_FOUND: the list shifts-3 holds no shift of a home player",
      "an empty list");
}

// ---- The time nobody was named for.

void Unnamed() {
  ShiftList list = Imported({Of("home", "17", {{10, 40}})});
  expect(UnnamedTimes(list).empty(), "a list without such rows has no such time");
  UnnamedTime none = UnnamedTimeOf(list, "home");
  expect(none.side == "home" && none.stretches == 0 && none.length_ms == 0, "a side without a row has none");
  expect(!UnnamedPercentOfPlay(list, none).has_value(), "a list without play has no share of it");

  const auto row = [](const std::string& side, int64_t start_s, int64_t end_s) {
    UnnamedRow row;
    row.side = side;
    if (side.empty())
      row.number = "12";
    row.start_ms = start_s * 1000;
    row.end_ms = end_s * 1000;
    return row;
  };
  // Two empty places at one time are two stretches and one time; what touches is added up.
  list.unnamed = {
      row("away", 0, 30),
      row("home", 10, 40),
      row("home", 20, 60),
      row("", 500, 510),
      row("home", 60, 70),
      row("home", 100, 110),
      row("away", 100, 130)};
  const auto unnamed = UnnamedTimes(list);
  expect(unnamed.size() == 3, "three sides have such time");
  if (unnamed.size() == 3) {
    expect(
        unnamed[0].side == "home" && unnamed[0].stretches == 4 && unnamed[0].length_ms == 70'000,
        "home first: four stretches over 70 s, what two share counted once");
    expect(unnamed[1].side == "away" && unnamed[1].stretches == 2 && unnamed[1].length_ms == 60'000, "then away");
    expect(
        unnamed[2].side.empty() && unnamed[2].stretches == 1 && unnamed[2].length_ms == 10'000,
        "then the numbers both sides wear");
  }
  const UnnamedTime home = UnnamedTimeOf(list, "home");
  expect(home.stretches == 4 && home.length_ms == 70'000, "a side asked by itself");
  // Its share of the play, in percent: a list's play with what two stretches share counted once.
  list.play = std::vector<Span>{{0, 100'000}, {50'000, 200'000}, {300'000, 400'000}};
  auto share = UnnamedPercentOfPlay(list, home);
  expect(share.has_value() && *share == 100.0 * 70000.0 / 300000.0, "a side's share of the play");
  share = UnnamedPercentOfPlay(list, UnnamedTimeOf(list, "away"));
  expect(share.has_value() && *share == 20.0, "the other side's");
  share = UnnamedPercentOfPlay(list, UnnamedTime{"home"});
  expect(share.has_value() && *share == 0.0, "a side that lacks nobody has a share of nought");
  list.play = std::vector<Span>{};
  expect(!UnnamedPercentOfPlay(list, home).has_value(), "a list whose play is no stretch has no share");
  list.play = std::vector<Span>{{5000, 5000}};
  expect(!UnnamedPercentOfPlay(list, home).has_value(), "nor one whose play has no length");
  list.play = std::vector<Span>{{5000, 5001}};
  share = UnnamedPercentOfPlay(list, home);
  expect(share.has_value() && *share == 100.0 * 70000.0, "a play of one millisecond is a play");
  // A side only, in a list that has rows of the other.
  list.unnamed = {row("away", 0, 30)};
  expect(UnnamedTimes(list).size() == 1 && UnnamedTimes(list)[0].side == "away", "a side without a row is not listed");
}

// ---- The sentences.

void Sentences() {
  same(PlayerName(PlayerKey{"home", "17"}), "home:17", "a player's name");
  same(PlayerName(PlayerKey{"away", "u3"}), "away:u3", "a player without a number");
  EffectivePlayer effective;
  effective.side = "away";
  effective.number = "07";
  same(PlayerName(effective), "away:07", "an effective player's name");
  same(Counted(0, "shift", "shifts"), "0 shifts", "none");
  same(Counted(1, "shift", "shifts"), "1 shift", "one");
  same(Counted(2, "shift", "shifts"), "2 shifts", "two");
  same(Counted(1, "statement applies", "statements apply"), "1 statement applies", "one of two words");

  // A player's line.
  ShiftList stays = Imported({});
  ShiftList clips = stays;
  clips.bounds = "clip";
  ShiftList played = stays;
  played.play = std::vector<Span>{{0, 100}};
  PlayerSummary summary;
  same(PlayerWords(summary, stays, false), "no shifts", "a player without a shift");
  same(PlayerWords(summary, stays, true), "goalie, no shifts", "a goalie without one");
  summary.candidates = 1;
  same(PlayerWords(summary, stays, false), "no shifts, 1 candidate", "a player of one candidate");
  summary.candidates = 3;
  same(PlayerWords(summary, stays, true), "goalie, no shifts, 3 candidates", "a goalie of three");
  summary = PlayerSummary{};
  summary.shifts = 1;
  summary.in_video = 1;
  summary.on_ice_ms = 41'500;
  summary.read_ms = 41'500;
  summary.in_play_ms = 30'000;
  same(PlayerWords(summary, stays, false), "1 shift, on ice 00:00:41.500", "one shift of a list of stays");
  same(PlayerWords(summary, clips, false), "1 shift, clips 00:00:41.500", "the same in a list of clips");
  same(
      PlayerWords(summary, played, false),
      "1 shift, on ice 00:00:41.500, in play 00:00:30.000",
      "with the list's play");
  same(PlayerWords(summary, played, true), "goalie, 1 shift, on ice 00:00:41.500, in play 00:00:30.000", "a goalie's");
  summary.shifts = 14;
  summary.in_video = 14;
  summary.on_ice_ms = 754'000;
  summary.read_ms = 753'999;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, read 99%",
      "a share of reads is rounded down");
  summary.read_ms = 0;
  summary.unread = 2;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, read 0%, 2 without a read",
      "shifts no read supports");
  summary.read_ms = 754'000;
  summary.unread = 0;
  summary.in_video = 11;
  summary.uncertain = 3;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 11: 3 uncertain",
      "what a video leaves out");
  summary.in_video = 10;
  summary.dropped = 1;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 10: 3 uncertain, 1 dropped",
      "and why");
  summary.uncertain = 1;
  summary.in_video = 12;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 12: 1 uncertain, 1 dropped",
      "one uncertain shift is said");
  summary.uncertain = 0;
  summary.in_video = 13;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 13: 1 dropped",
      "a dropped shift alone");
  summary.to_review = 1;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 13: 1 dropped, 1 to review",
      "one shift to review is said");
  summary.to_review = 4;
  summary.candidates = 2;
  same(
      PlayerWords(summary, stays, false),
      "14 shifts, on ice 00:12:34.000, video holds 13: 1 dropped, 4 to review, 2 candidates",
      "what is left to look at");
  summary.in_video = 14;
  summary.dropped = 0;
  summary.candidates = 0;
  summary.read_ms = 377'000;
  summary.unread = 1;
  same(
      PlayerWords(summary, played, true),
      "goalie, 14 shifts, on ice 00:12:34.000, in play 00:00:30.000, read 50%, 1 without a read, 4 to review",
      "everything a line can say, in its order");

  // The checks' sentences, in the order they are shown.
  ListChecks checks;
  const ShownTimes game_time{0, "times are game time"};
  expect(CheckSentences(checks, stays, game_time).empty(), "a list nothing is asked of has no sentence");
  checks.asserted_archive = kArchive;
  checks.roster_changed = true;
  checks.without_shift = {{"home", "4"}, {"away", "7"}};
  checks.not_dressed_with_shift = {{"home", "9"}};
  checks.not_on_roster = {{"away", "88"}};
  ListChecks::Crowded crowded;
  crowded.side = "home";
  crowded.stretches = 2;
  crowded.total_ms = 12'500;
  crowded.longest = {761'000, 770'000};
  crowded.most = 7;
  checks.crowded = {crowded};
  checks.back_soon = {{{"home", "17"}, 3, 4, 2070}};
  checks.long_shifts = {{{"away", "7"}, 2, 301'000}};
  const std::vector<std::string> wanted = {
      std::string("the archive ") + kArchive + " was paired with the run on a person's word, not by its name",
      "the roster's numbers changed since this list was made with them",
      "home:4 is on the roster and has no shift",
      "away:7 is on the roster and has no shift",
      "home:9 is on the roster as not dressed and has a shift",
      "away:88 has a shift and is not on the roster",
      "home: more than 5 skaters named in 2 stretches, 00:00:12.500 in all; the longest from 00:12:41.000 to "
      "00:12:50.000; 7 at most",
      "home:17: shifts 3 and 4 are 2.070 s apart",
      "away:7: shift 2 lasts 00:05:01.000",
  };
  const auto sentences = CheckSentences(checks, stays, game_time);
  expect(sentences.size() == wanted.size(), "a sentence a check");
  for (size_t i = 0; i < wanted.size() && i < sentences.size(); ++i)
    same(sentences[i], wanted[i], "check " + std::to_string(i + 1));
  // In a list that carries play a side is crowded in play; times are counted from where the person's times
  // are; one stretch is one stretch.
  checks = ListChecks{};
  crowded.stretches = 1;
  checks.crowded = {crowded};
  checks.back_soon = {{{"away", "u2"}, 11, 12, 29'999}, {{"home", "5"}, 1, 2, 0}, {{"home", "6"}, 2, 3, 2000}};
  const auto in_archive = CheckSentences(checks, played, ShownTimes{754'000, "times are positions in an archive"});
  expect(in_archive.size() == 4, "four sentences");
  if (in_archive.size() == 4) {
    same(in_archive[3], "home:6: shifts 2 and 3 are 2.000 s apart", "a gap of whole seconds");
    same(
        in_archive[0],
        "home: more than 5 skaters named in 1 stretch of play, 00:00:12.500 in all; the longest from 00:00:07.000 to "
        "00:00:16.000; 7 at most",
        "a crowded side in a list with play, in positions of the archive");
    same(in_archive[1], "away:u2: shifts 11 and 12 are 29.999 s apart", "a gap of almost half a minute");
    same(in_archive[2], "home:5: shifts 1 and 2 are 0.000 s apart", "two shifts that touch");
  }
  checks = ListChecks{};
  checks.roster_changed = true;
  same(
      CheckSentences(checks, stays, game_time).at(0),
      "the roster's numbers changed since this list was made with them",
      "a changed roster alone");
}

// ---- The two checks of what a list was made from.

void WhatAListWasMadeFrom() {
  const VideoSettings video = Video();
  ShiftList list = Imported({Of("home", "17", {{10, 40}})}, true);
  const EffectiveList effective = EffectiveShifts(list, Corrections{}, kCorrect);
  Roster roster;
  roster.revision = 3;
  roster.home = {{"17"}};
  ListChecks checks = CheckList(list, effective, &roster, video, kReview);
  expect(
      checks.asserted_archive.empty() && !checks.roster_changed, "a list that says nothing of either is asked neither");
  // An archive by how it was paired with the run.
  for (const char* pairing : {"", "name", "receipt"}) {
    list.source.archive->pairing = pairing;
    expect(
        CheckList(list, effective, &roster, video, kReview).asserted_archive.empty(),
        std::string("an archive paired by `") + pairing + "` is not asked about");
  }
  list.source.archive->pairing = "asserted";
  same(
      CheckList(list, effective, &roster, video, kReview).asserted_archive,
      kArchive,
      "an archive paired on a person's word is named");
  same(CheckList(list, effective, nullptr, video, kReview).asserted_archive, kArchive, "with a roster or without");
  list.source.archive.reset();
  expect(
      CheckList(list, effective, &roster, video, kReview).asserted_archive.empty(),
      "a list without an archive has none to ask about");

  // The roster the list was made with, by the hash of its numbers.
  Generator generator;
  list.source.generator = generator;
  expect(
      !CheckList(list, effective, &roster, video, kReview).roster_changed,
      "a list that records no roster is not asked");
  list.source.generator->roster_sha256 = RosterSha256(roster);
  expect(!CheckList(list, effective, &roster, video, kReview).roster_changed, "the roster the list was made with");
  Roster own = roster;
  own.own = "home";
  own.revision = 9;
  expect(
      !CheckList(list, effective, &own, video, kReview).roster_changed,
      "a roster that says its own side since has the same numbers");
  Roster more = roster;
  more.home.push_back({"22"});
  expect(CheckList(list, effective, &more, video, kReview).roster_changed, "a roster of one number more has changed");
  Roster goalie = roster;
  goalie.home[0].goalie = true;
  expect(
      CheckList(list, effective, &goalie, video, kReview).roster_changed,
      "a number that is a goalie's now has changed");
  expect(
      !CheckList(list, effective, nullptr, video, kReview).roster_changed,
      "a game without a roster has none that changed");
  list.source.generator.reset();
  expect(!CheckList(list, effective, &more, video, kReview).roster_changed, "a list without what made it is not asked");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_shown_test BASELINE\n";
    return 2;
  }
  const fs::path baseline = fs::absolute(argv[1]);
  const fs::path scratch = Scratch();
  Asked(baseline);
  TheSettings(baseline);
  GameLists(scratch);
  Shown(scratch);
  TimesAndPeriods();
  Videos(scratch);
  Teams();
  Unnamed();
  Sentences();
  WhatAListWasMadeFrom();
  fs::remove_all(scratch);
  return ok ? 0 : 1;
}
