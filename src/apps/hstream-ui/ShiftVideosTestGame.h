#pragma once

// Made-up games for the tests of the Shift videos dialog, written with the shift library itself: telemetry
// databases of completed runs, archives written by hand (SyntheticMp4.h), evidence, a roster, detected and
// imported lists, corrections, and videos cut from the archives. Every game, player, number and time is made
// up. And a listing of a game's tree (`Tree`), for the cases that hold that showing a game changes nothing
// of it.
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-ui/ShiftVideosModel.h"

namespace hm::ui::shift_videos::test {

namespace fs = std::filesystem;

inline bool ok = true;
inline void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
inline void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}
inline std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

inline fs::path Scratch(const std::string& name) {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = ((root && *root ? fs::path(root) : fs::temp_directory_path()) / (name + "-XXXXXX")).string();
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}
inline void Spit(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

inline constexpr char kGameId[] = "game-a";
inline constexpr char kArchive4k[] = "game-a-program_4k_output-with-audio-3.mp4";
inline constexpr char kArchiveMobile[] = "game-a-program_mobile_output-with-audio-3.mp4";
inline constexpr char kDatabase3[] = "game-a_telemetry-3.db";

// A game directory named game-a under a directory of its own.
inline fs::path NewGame(const fs::path& scratch, const std::string& under) {
  const fs::path game = scratch / under / kGameId;
  fs::create_directories(game);
  return game;
}

// A telemetry database of one completed run of the game: GAME_telemetry[--LABEL]-N.db.
inline void AddRecording(
    const fs::path& game,
    int generation,
    const std::string& run_id,
    const std::string& label = {},
    const std::string& started_utc = "2026-12-08T19:00:00Z") {
  const fs::path file = game / (std::string(kGameId) + "_telemetry" + label + "-" + std::to_string(generation) + ".db");
  Spit(file, "");
  recording::Database db(file.string(), true);
  db.Exec(recording::Schema());
  recording::Statement insert(
      db.get(),
      "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
      "VALUES(?,?,?,?,?,?,1)");
  insert.Bind(1, run_id);
  insert.Bind(2, std::string(kGameId));
  insert.Bind(3, started_utc);
  insert.Bind(4, std::string("hstream"));
  insert.Bind(5, std::string("{}"));
  insert.Bind(6, std::string("{}"));
  insert.Execute();
}

// An archive of a minute: 30 pictures a second, a key picture every third of a second.
inline void AddArchive(const fs::path& game, const std::string& name) {
  media::test::SyntheticMp4 shape;
  shape.pictures = 1800;
  shape.index_first = true;
  Spit(game / name, media::test::MakeSyntheticMp4(shape));
}

// The evidence of a run, published under the name a scan gives it, with what a scan noted. `archive` is the
// archive the evidence says it was read from; empty for evidence that names none.
inline void AddEvidence(
    const fs::path& game,
    const std::string& name,
    const shifts::EvidenceMeta& notes = {},
    const std::string& archive = kArchive4k) {
  const fs::path directory = shifts::ShiftDirectory(game);
  fs::create_directories(directory);
  const fs::path file = directory / name, work = directory / (name + ".work"), part = directory / (name + ".part");
  shifts::EvidenceMeta binding = {
      {shifts::evidence_key::kRunId, "run-three"},
      {shifts::evidence_key::kGameId, kGameId},
      {shifts::evidence_key::kDatabaseName, kDatabase3},
  };
  if (!archive.empty())
    binding[shifts::evidence_key::kArchiveName] = archive;
  auto writer = shifts::EvidenceWriter::Open(work, binding);
  expect(writer.ok(), "an evidence work file opens: " + Said(writer.status()));
  if (!writer.ok())
    return;
  expect((*writer)->WriteTracks({}, {}, {}).ok(), "its tracks are written");
  for (const auto& [key, value] : notes)
    expect((*writer)->SetMeta(key, value).ok(), "a note of the scan is set: " + key);
  expect((*writer)->Complete().ok(), "the evidence is completed");
  writer->reset();
  const absl::Status published = shifts::PublishEvidence(work, part, file);
  expect(published.ok(), "the evidence is published: " + Said(published));
  fs::remove(work);
}

// Saves the game's roster as `roster` does: the two sides as a person types them, and the owner's side.
inline void SetRoster(const fs::path& game, const std::string& home, const std::string& away, const std::string& own) {
  const auto lock = shifts::ShiftLock::Take(game, shifts::Waiting{});
  auto loaded = shifts::LoadRoster(shifts::RosterPath(game));
  expect(lock.ok() && loaded.ok(), "the roster is loaded under the lock");
  if (!lock.ok() || !loaded.ok())
    return;
  shifts::json::Node tree = shifts::RosterTreeToEdit(*loaded);
  for (const auto& [side, text] : {std::pair{"home", home}, std::pair{"away", away}}) {
    const auto players = shifts::ParseRosterSide(text);
    expect(players.ok(), std::string("a side reads: ") + side);
    if (players.ok())
      shifts::SetRosterSide(&tree, side, *players);
  }
  if (!own.empty())
    shifts::SetRosterOwn(&tree, own);
  const absl::Status saved = shifts::SaveRoster(lock->get(), game, *loaded, tree);
  expect(saved.ok(), "the roster is saved: " + Said(saved));
}

// Writes a list into the game's shift directory under the lock, as a command does.
inline void SaveList(const fs::path& game, const shifts::ShiftList& list, const std::string& name) {
  const auto text = shifts::PrintShiftList(list);
  expect(text.ok(), "the list " + name + " is one: " + Said(text.status()));
  const auto lock = shifts::ShiftLock::Take(game, shifts::Waiting{});
  expect(lock.ok(), "the shift lock is taken: " + Said(lock.status()));
  if (!text.ok() || !lock.ok())
    return;
  const absl::Status saved = (*lock)->Save(name + ".json", *text);
  expect(saved.ok(), name + " is saved: " + Said(saved));
}

inline shifts::Statement Say(shifts::StatementKind kind, const std::string& player, int64_t start_s, int64_t end_s) {
  shifts::Statement statement;
  statement.kind = kind;
  statement.side = player.substr(0, player.find(':'));
  statement.number = player.substr(player.find(':') + 1);
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}
// Appends one action to the game's corrections as `correct` does, against a list's clock.
inline void Correct(
    const fs::path& game,
    const std::vector<shifts::Statement>& statements,
    const shifts::Clock& clock) {
  const auto lock = shifts::ShiftLock::Take(game, shifts::Waiting{});
  auto loaded = shifts::LoadCorrections(shifts::CorrectionsPath(game));
  expect(lock.ok() && loaded.ok(), "the corrections are loaded under the lock");
  if (!lock.ok() || !loaded.ok())
    return;
  shifts::json::Node tree = shifts::CorrectionsTreeToEdit(*loaded);
  shifts::AppendAction(&tree, loaded->corrections, statements, clock);
  const absl::Status saved = shifts::SaveCorrections(lock->get(), game, *loaded, tree);
  expect(saved.ok(), "the corrections are saved: " + Said(saved));
}

// The baseline's video settings, as the dialog reads them.
inline shifts::ShiftSettings Settings() {
  const auto settings = shifts::ReadShiftSettings(false);
  expect(settings.ok(), "the baseline's shift settings read: " + Said(settings.status()));
  return settings.ok() ? *settings : shifts::ShiftSettings{};
}

// Cuts a video of a player from an archive of the game, as `video` does: his video, or his review file.
inline bool CutVideo(
    const fs::path& game,
    const std::string& list,
    const shifts::PlayerKey& player,
    shifts::Inclusion inclusion,
    const std::string& created_utc,
    const std::string& archive = {}) {
  const shifts::ShiftSettings settings = Settings();
  shifts::VideoSourceRequest request;
  request.game = game;
  request.game_id = kGameId;
  request.list = list;
  request.archive = archive;
  request.routes = settings.video.routes;
  request.correct = settings.correct;
  request.review = settings.review;
  const auto source = shifts::OpenVideoSource(request);
  expect(source.ok(), "the video's source opens: " + Said(source.status()));
  if (!source.ok())
    return false;
  const auto plan = shifts::PlanPlayerVideo(*source, player, settings.video, inclusion);
  expect(plan.ok(), "the video is planned: " + Said(plan.status()));
  if (!plan.ok())
    return false;
  shifts::VideoExport how;
  how.patience = std::chrono::milliseconds(1000);
  how.created_utc = created_utc;
  const auto exported = shifts::ExportPlayerVideo(*source, *plan, how);
  expect(
      exported.ok() && exported->outcome == shifts::VideoOutcome::kWritten,
      "the video of " + shifts::PlayerName(player) + " is cut: " + Said(exported.status()));
  return exported.ok();
}

// A list's shift, in seconds.
struct S {
  int64_t start_s, end_s;
  double confidence = 1;
  bool inferred = false;
  int64_t reads = -1; // below 0: the list states none
};
inline shifts::Player Of(
    const std::string& side,
    const std::string& number,
    const std::vector<S>& shifts,
    const std::string& role = {}) {
  shifts::Player player;
  player.side = side;
  player.number = number;
  player.role = role;
  for (const S& given : shifts) {
    shifts::Shift shift;
    shift.start_ms = given.start_s * 1000;
    shift.end_ms = given.end_s * 1000;
    shift.confidence = given.confidence;
    shift.inferred = given.inferred;
    if (given.reads >= 0)
      shift.reads = given.reads;
    player.shifts.push_back(shift);
  }
  return player;
}

// The list a detection of run 3 leaves: both sides, a goalie, a player without a number, shifts that are
// sure, unsure and without a read, two candidates of which one has no play in it, time nobody is named for,
// what the detection found of the roster, and a warning. `roster_sha256` is the roster it was made with.
inline shifts::ShiftList DetectedList(const std::string& roster_sha256) {
  shifts::ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = kGameId;
  list.bounds = "stay";
  list.clock.origin_ns = 0;
  list.clock.origin_source = "launch.start-time-ns";
  list.source.kind = "detected";
  list.source.database = kDatabase3;
  list.source.run_id = "run-three";
  list.source.started_utc = "2026-12-08T19:00:00Z";
  list.source.sample_count = 1800;
  shifts::ArchiveRecord archive;
  archive.name = kArchive4k;
  archive.route = "program_4k";
  archive.pairing = "name";
  list.source.archive = archive;
  list.source.evidence = shifts::EvidenceRecord{"shifts-3.evidence", std::string(64, 'b'), 120};
  shifts::Generator generator;
  generator.revision = "made-up";
  generator.solver = "solver-v1";
  generator.play_model = "play-v1";
  generator.roster_sha256 = roster_sha256;
  generator.scanner = 1;
  list.source.generator = generator;

  shifts::TeamReport home;
  home.decided_by = "the numbers read";
  home.sweater_rgb = std::array<int64_t, 3>{200, 160, 30};
  home.discovered = {shifts::DiscoveredNumber{"40", 31, 6, 0.1}};
  home.replaced = {"9"};
  home.never_read = {"22", "8"};
  list.home = home;
  shifts::TeamReport away;
  away.sweater_rgb = std::array<int64_t, 3>{20, 20, 24};
  list.away = away;

  list.play_source = "telemetry";
  list.periods = {{1, 0, 28000}, {2, 29000, 58000}};
  list.play = std::vector<shifts::Span>{{5000, 25000}, {30000, 50000}};

  shifts::Player seventeen =
      Of("home", "17", {{8, 20, 0.93, false, 12}, {30, 41, 0.41, false, 2}, {44, 52, 0.9, true}});
  seventeen.candidates = {
      shifts::Candidate{21000, 24000, "lineup", 0.6, 1, std::nullopt},
      shifts::Candidate{26000, 28500, "paths", 0.7, std::nullopt, std::nullopt},
  };
  list.players = {
      seventeen,
      Of("home", "4", {{6, 18, 0.95, false, 9}}),
      Of("home", "31", {}, "goalie"),
      Of("home", "u1", {}),
      Of("away", "5", {{10, 22, 0.88, false, 7}}),
      Of("away", "12", {{31, 40, 0.97, false, 5}, {42, 55, 0.85, false, 6}}),
  };
  list.unnamed = {
      shifts::UnnamedRow{"home", "", 12000, 16000, std::nullopt, 1},
      shifts::UnnamedRow{"home", "", 14000, 19000, std::nullopt, 1},
      shifts::UnnamedRow{"away", "", 33000, 36000, std::nullopt, 1},
  };
  list.warnings = {
      "home: 1 player wears no number a reader reads and has no shift here: only a person's correction "
      "gives one"};
  return list;
}

// A list that was imported from a table and states where its archive begins: two players, and a row of a
// number both sides wear.
inline shifts::ShiftList ImportedList() {
  shifts::ShiftList list;
  list.created_utc = "2026-12-30T10:00:00Z";
  list.game_id = kGameId;
  list.bounds = "stay";
  list.source.kind = "imported";
  list.source.format = "table";
  list.source.sha256 = std::string(64, 'a');
  shifts::ArchiveRecord archive;
  archive.name = kArchive4k;
  archive.start_time_ms = 2000;
  list.source.archive = archive;
  list.clock.origin_ns = 2'000'000'000;
  list.clock.origin_source = "sidecar";
  list.players = {Of("home", "17", {{8, 20}, {30, 41}}), Of("away", "5", {{10, 22}})};
  list.unnamed = {shifts::UnnamedRow{"", "7", 24000, 29000, 4, std::nullopt}};
  list.off_roster = {shifts::OffRosterRow{"66", "home", 14}, shifts::OffRosterRow{"3", "", 9}};
  return list;
}

// The game the tables are tested on: run 3 with its 4K copy and its mobile copy, its evidence, a roster, the
// detected list, five statements of a person (four after the first two cuts, one after the last), and videos
// in each of the four states.
//   home:17  his video was cut before he was corrected: out of date. An earlier version and a review file too.
//   home:4   cut after the corrections: current.
//   away:5   cut from the mobile copy, which is then taken away: not checked.
//   away:12  none.
inline fs::path FullGame(const fs::path& scratch, const std::string& under = "full") {
  const fs::path game = NewGame(scratch, under);
  AddRecording(game, 3, "run-three");
  AddArchive(game, kArchive4k);
  AddArchive(game, kArchiveMobile);
  AddEvidence(
      game,
      "shifts-3.evidence",
      {{shifts::evidence_key::kLooksPerSecond, "1.2"},
       {shifts::evidence_key::kLargestRotationDeg, "2.5"},
       {shifts::evidence_key::kInstantsSkipped, "3"},
       {shifts::evidence_key::kDetectorBf16, "1"}});
  SetRoster(game, "4,8,17,22,g31,u1,x9", "5,12", "home");
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  expect(roster.ok(), "the roster reads back");
  const shifts::ShiftList list = DetectedList(roster.ok() ? shifts::RosterSha256(roster->roster) : std::string());
  SaveList(game, list, "shifts-3");

  CutVideo(game, "shifts-3", {"home", "17"}, shifts::Inclusion::kCertain, "2026-12-29T19:30:01Z");
  CutVideo(game, "shifts-3", {"away", "5"}, shifts::Inclusion::kCertain, "2026-12-29T19:30:02Z", kArchiveMobile);
  // A person's four statements: the unsure shift of home:17 is his; a stay of home:4 the detection missed;
  // the second shift of away:12 is not his; and away:5 left three seconds earlier.
  Correct(
      game,
      {Say(shifts::StatementKind::kOn, "home:17", 30, 41),
       Say(shifts::StatementKind::kOn, "home:4", 36, 44),
       Say(shifts::StatementKind::kOffShift, "away:12", 42, 55),
       Say(shifts::StatementKind::kOffSpan, "away:5", 19, 22)},
      list.clock);
  CutVideo(game, "shifts-3", {"home", "17"}, shifts::Inclusion::kAll, "2026-12-29T19:31:00Z");
  CutVideo(game, "shifts-3", {"home", "17"}, shifts::Inclusion::kUncertain, "2026-12-29T19:31:30Z");
  CutVideo(game, "shifts-3", {"home", "4"}, shifts::Inclusion::kCertain, "2026-12-29T19:32:00Z");
  // One more statement after the cuts: home:17 was not on the ice for the last two seconds of his first
  // shift, so every video of his is out of date.
  Correct(game, {Say(shifts::StatementKind::kOffSpan, "home:17", 18, 20)}, list.clock);
  fs::remove(game / kArchiveMobile);
  return game;
}

// Reads a game as the dialog's worker does, and answers the two deliveries.
inline std::vector<std::shared_ptr<const Snapshot>> Read(const fs::path& game, const Choice& choice = {}) {
  std::vector<std::shared_ptr<const Snapshot>> delivered;
  ReadGame(
      game, choice, [&](std::shared_ptr<const Snapshot> snapshot) { delivered.push_back(std::move(snapshot)); }, {});
  return delivered;
}

// Every entry under `root`, and `root` itself, by its path from there: its kind, mode, inode, links and size,
// when it was last written, when its inode last changed, and for a file a hash of its bytes. Reading a file
// moves neither time. A write, a new name, a name that is gone and a changed mode each change a line, once
// the file system's clock has moved past the writes that made the tree (`PastItsWrites`).
inline std::map<std::string, std::string> Tree(const fs::path& root) {
  std::map<std::string, std::string> entries;
  const auto add = [&](const fs::path& path) {
    const std::string name = path == root ? std::string(".") : path.lexically_relative(root).string();
    struct stat status {};
    if (::lstat(path.c_str(), &status) != 0) {
      entries[name] = "cannot be read";
      return;
    }
    std::ostringstream text;
    text << (S_ISDIR(status.st_mode)       ? "directory"
                 : S_ISREG(status.st_mode) ? "file"
                                           : "other")
         << " mode " << std::oct << status.st_mode << std::dec << " inode " << status.st_ino << " links "
         << status.st_nlink << " size " << status.st_size << " written " << status.st_mtim.tv_sec << "."
         << status.st_mtim.tv_nsec << " changed " << status.st_ctim.tv_sec << "." << status.st_ctim.tv_nsec;
    if (S_ISREG(status.st_mode)) {
      std::ifstream in(path, std::ios::binary);
      const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      text << " hash " << std::hash<std::string>{}(bytes);
    }
    entries[name] = text.str();
  };
  add(root);
  for (const auto& entry : fs::recursive_directory_iterator(root))
    add(entry.path());
  return entries;
}
// Waits until a write made from now on gets another time than every write made so far. A file system stamps a
// write with a clock that moves in steps: a file of this function's own is written in `outside`, a directory
// of the same file system that is no part of a listed tree, until its stamp is later than its first one was.
inline void PastItsWrites(const fs::path& outside) {
  const fs::path file = outside / "the-file-systems-clock";
  const auto stamp = [&] {
    Spit(file, "written");
    struct stat status {};
    const bool read = ::stat(file.c_str(), &status) == 0;
    expect(read, "the file system's clock is read from " + file.string());
    return std::pair<int64_t, int64_t>(status.st_mtim.tv_sec, status.st_mtim.tv_nsec);
  };
  const auto first = stamp();
  bool moved = false;
  for (int tries = 0; tries < 500 && !moved; ++tries) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    moved = stamp() > first;
  }
  expect(moved, "the file system's clock moves within five seconds");
}
// What differs between two listings of one tree, a line a name; nothing where they are the same.
inline std::vector<std::string> Differences(
    const std::map<std::string, std::string>& before,
    const std::map<std::string, std::string>& after) {
  std::vector<std::string> lines;
  for (const auto& [name, said] : before) {
    const auto found = after.find(name);
    if (found == after.end())
      lines.push_back(name + " is gone");
    else if (found->second != said)
      lines.push_back(name + " was " + said + " and is " + found->second);
  }
  for (const auto& [name, said] : after)
    if (!before.count(name))
      lines.push_back(name + " is new: " + said);
  return lines;
}

} // namespace hm::ui::shift_videos::test
