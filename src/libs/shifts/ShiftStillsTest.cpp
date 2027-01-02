// Stills: which look a shift has, the crop around a look's box, the key pictures around a shift, the grid
// and where it is written. The pictures are drawn here by formula behind a stand-in for the archive's reader,
// and the archives are written by hand: no picture of anybody, on every host. Every game, player, number and
// time is made up.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <libavutil/log.h>
}

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStills.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace fs = std::filesystem;
using namespace hm;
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
bool Holds(const absl::Status& status, absl::StatusCode code, const std::string& part) {
  return status.code() == code && status.message().find(part) != std::string_view::npos;
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-stills-XXXXXX";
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
// Every path below a directory, sorted, with a blank between two.
std::string Tree(const fs::path& directory) {
  std::vector<std::string> paths;
  for (const auto& entry : fs::recursive_directory_iterator(directory))
    paths.push_back(entry.path().lexically_relative(directory).string());
  std::sort(paths.begin(), paths.end());
  std::string text;
  for (const std::string& path : paths)
    text += (text.empty() ? "" : " ") + path;
  return text;
}

constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
constexpr CorrectionSettings kCorrect{0.5, 6000};
const PlayerKey kPlayer{"home", "17"};

// A grid whose cells are 60 by 80: a box of 20 by 40 with half its height around it is such a cell to the
// pixel, so a crop of it is a copy.
StillSettings Shape() {
  StillSettings settings;
  settings.columns = 3;
  settings.cell_width = 60;
  settings.cell_height = 80;
  settings.caption_height = 20;
  settings.gap = 4;
  settings.margin = 0.5;
  settings.around_ms = 2000;
  return settings;
}

// ---- A made-up list.

Look LookAt(int64_t time_ms, int64_t sample_id, double confidence, const std::string& text = "17") {
  Look look;
  look.time_ms = time_ms;
  look.sample_id = sample_id;
  look.box = {1000, 500, 40, 80};
  look.archive_box = {100, 120, 20, 40};
  look.text = text;
  look.confidence = confidence;
  return look;
}
Shift Found(int64_t start_s, int64_t end_s, int64_t reads = 0, std::optional<Look> look = std::nullopt) {
  Shift shift;
  shift.start_ms = start_s * 1000;
  shift.end_ms = end_s * 1000;
  shift.confidence = 0.9;
  shift.reads = reads;
  shift.inferred = reads == 0;
  shift.best_look = std::move(look);
  return shift;
}
Candidate Maybe(int64_t start_s, int64_t end_s, int64_t reads = 0, std::optional<Look> look = std::nullopt) {
  Candidate candidate;
  candidate.start_ms = start_s * 1000;
  candidate.end_ms = end_s * 1000;
  candidate.decoder = "paths";
  candidate.confidence = 0.4;
  candidate.reads = reads;
  candidate.best_look = std::move(look);
  return candidate;
}
Player Of(
    const std::string& side,
    const std::string& number,
    std::vector<Shift> shifts,
    std::vector<Candidate> maybe = {}) {
  Player player;
  player.side = side;
  player.number = number;
  player.shifts = std::move(shifts);
  player.candidates = std::move(maybe);
  return player;
}
// A detection's list of game-a, whose own archive is the 4K copy of run 3: 160 by 96, 360 pictures.
ShiftList Detected(std::vector<Player> players) {
  ShiftList list;
  list.created_utc = "2026-12-30T12:00:00Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.clock.origin_ns = 300'000'000'000;
  list.clock.origin_source = "launch.start-time-ns";
  list.source.kind = "detected";
  list.source.database = "game-a_telemetry-3.db";
  list.source.run_id = "0f000000-0000-4000-8000-000000000001";
  list.source.sample_count = 362;
  ArchiveRecord archive;
  archive.name = kArchive;
  archive.route = "program_4k";
  archive.pairing = "name";
  list.source.archive = archive;
  list.players = std::move(players);
  return list;
}

Statement Say(StatementKind kind, const std::string& player, int64_t start_s, int64_t end_s) {
  Statement statement;
  statement.action = 1;
  statement.kind = kind;
  statement.side = player.substr(0, player.find(':'));
  statement.number = player.substr(player.find(':') + 1);
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}
Statement On(const std::string& player, int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOn, player, start_s, end_s);
}
Statement Off(const std::string& player, int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOffSpan, player, start_s, end_s);
}
Statement Drop(const std::string& player, int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOffShift, player, start_s, end_s);
}

// The cells of a player under some statements, one a line: NAME STATE START-END and then what it shows:
// `read SAMPLE CONFIDENCE`, `place SAMPLE of SIDE:NUMBER`, or why it shows nothing.
std::string Cells(const ShiftList& list, const std::vector<Statement>& statements, const PlayerKey& player = kPlayer) {
  Corrections corrections;
  corrections.statements = statements;
  const EffectiveList effective = EffectiveShifts(list, corrections, kCorrect);
  const auto cells = PlanStills(list, corrections, effective, player);
  if (!cells.ok())
    return Said(cells.status());
  std::string text;
  for (const StillCell& cell : *cells) {
    text += StillCellName(cell) + " " + (cell.candidate ? "candidate" : ShiftStateName(cell.state)) + " " +
        std::to_string(cell.start_ms / 1000) + "-" + std::to_string(cell.end_ms / 1000) + " ";
    if (cell.kind == StillKind::kRead)
      text += "read " + std::to_string(cell.look.sample_id) + " " + std::to_string(cell.look.confidence).substr(0, 4);
    else if (cell.kind == StillKind::kPlace)
      text += "place " + std::to_string(cell.look.sample_id) + " of " + cell.read_as.side + ":" + cell.read_as.number;
    else
      text += std::string("none: ") + StillReasonWords(cell.reason);
    expect((cell.kind == StillKind::kNone) == (cell.reason != StillReason::kNone), "A cell has a look or a reason");
    expect(cell.kind == StillKind::kPlace || cell.read_as.side.empty(), "Only a place was read as another's");
    text += "\n";
  }
  return text;
}

void WhichLook() {
  // One player's list: a shift with a look, a guess, a shift whose reads the list kept no look of, and two
  // candidates, one with a look.
  const ShiftList list = Detected(
      {Of("home",
          "17",
          {Found(10, 70, 5, LookAt(20000, 601, 0.97)), Found(100, 160), Found(200, 260, 3)},
          {Maybe(300, 320, 2, LookAt(305000, 9151, 0.88)), Maybe(400, 420)}),
       Of("home", "23", {Found(500, 560, 4, LookAt(510000, 15301, 0.91, "23"))}),
       Of("home", "31", {})});
  same(
      Cells(list, {}),
      "1 detected 10-70 read 601 0.97\n"
      "2 detected 100-160 none: no read of the number\n"
      "3 detected 200-260 none: read outside the picture\n"
      "c1 candidate 300-320 read 9151 0.88\n"
      "c2 candidate 400-420 none: no read of the number\n",
      "a list as it was detected");
  // A player the list holds and who has no shift has no cell; one nobody speaks of is refused.
  same(Cells(list, {}, {"home", "31"}), "", "a player without a shift");
  // A shift a person joined out of two that have no look says why by both: reads of which the list kept no
  // look, though the second is a guess; and a look that was cut away, though the second has none. A candidate
  // with reads and no look says so too.
  const ShiftList pairs = Detected(
      {Of("home",
          "17",
          {Found(600, 630, 3), Found(640, 670), Found(700, 730, 5, LookAt(705000, 21151, 0.9)), Found(740, 770)},
          {Maybe(800, 820, 2)})});
  same(
      Cells(pairs, {On("home:17", 600, 670), On("home:17", 700, 770), Off("home:17", 700, 710)}),
      "1 confirmed 600-670 none: read outside the picture\n"
      "2 confirmed 710-770 none: its look was cut away\n"
      "c1 candidate 800-820 none: read outside the picture\n",
      "two joined shifts without a look, and a candidate with reads");
  // Two looks that are as sure, in one shift a person joined: the earlier, which the list holds second (a
  // candidate's, after the shifts').
  const ShiftList as_sure = Detected(
      {Of("home",
          "17",
          {Found(530, 560, 3, LookAt(540000, 16201, 0.9))},
          {Maybe(500, 530, 2, LookAt(510000, 15301, 0.9))})});
  same(
      Cells(as_sure, {On("home:17", 500, 560)}), "1 confirmed 500-560 read 15301 0.90\n", "two looks that are as sure");
  // The earlier one decides between two that are as sure, and between no others: the same two with the
  // candidate's look the less sure show the shift's, which is the later one and the one the list holds first.
  ShiftList less_sure = as_sure;
  less_sure.players[0].candidates[0].best_look->confidence = 0.8;
  same(
      Cells(less_sure, {On("home:17", 500, 560)}),
      "1 confirmed 500-560 read 16201 0.90\n",
      "an earlier look that is less sure");
  same(Cells(list, {}, {"away", "9"}), "NOT_FOUND: the list holds no player away:9", "a player nobody speaks of");

  // What a statement makes of the first shift, whose look lies at second 20; the rest of the list stays.
  const std::string rest =
      "2 detected 100-160 none: no read of the number\n"
      "3 detected 200-260 none: read outside the picture\n"
      "c1 candidate 300-320 read 9151 0.88\n"
      "c2 candidate 400-420 none: no read of the number\n";
  // A shift a person dropped keeps its number and its look.
  same(Cells(list, {Drop("home:17", 10, 70)}), "1 dropped 10-70 read 601 0.97\n" + rest, "a shift that was dropped");
  // A statement that is undone says nothing.
  Statement undone = Drop("home:17", 10, 70);
  undone.undone = true;
  same(Cells(list, {undone}), "1 detected 10-70 read 601 0.97\n" + rest, "an undone statement");
  // He came on later than that: what is left of the shift does not hold the look any more.
  same(
      Cells(list, {Off("home:17", 10, 25)}),
      "1 edited 25-70 none: its look was cut away\n" + rest,
      "a shift cut down to after its look");
  // He left earlier, and after the look: the shift keeps it.
  same(
      Cells(list, {Off("home:17", 30, 70)}),
      "1 edited 10-30 read 601 0.97\n" + rest,
      "a shift cut down around its look");
  // A look lies in its shift from the shift's first millisecond up to its last: at the end it is outside.
  same(
      Cells(list, {Off("home:17", 20, 70)}),
      "1 edited 10-20 none: its look was cut away\n" + rest,
      "a look at the very end of what is left");
  same(
      Cells(list, {Off("home:17", 10, 20)}),
      "1 edited 20-70 read 601 0.97\n" + rest,
      "a look at the very start of what is left");

  // A candidate a person confirmed is a shift, which shows the candidate's look; the candidate is answered.
  same(
      Cells(list, {On("home:17", 300, 320)}),
      "1 detected 10-70 read 601 0.97\n"
      "2 detected 100-160 none: no read of the number\n"
      "3 detected 200-260 none: read outside the picture\n"
      "4 added 300-320 read 9151 0.88\n"
      "c2 candidate 400-420 none: no read of the number\n",
      "a candidate that was confirmed");
  // A shift a person added where the list found nothing.
  const std::string shifts =
      "1 detected 10-70 read 601 0.97\n"
      "2 detected 100-160 none: no read of the number\n"
      "3 detected 200-260 none: read outside the picture\n";
  same(
      Cells(list, {On("home:17", 600, 640)}),
      shifts +
          "4 added 600-640 none: added by hand\n"
          "c1 candidate 300-320 read 9151 0.88\n"
          "c2 candidate 400-420 none: no read of the number\n",
      "a shift that was added");
  // A candidate that was dropped is answered, and has no cell.
  same(
      Cells(list, {Off("home:17", 300, 320)}),
      shifts + "c2 candidate 400-420 none: no read of the number\n",
      "a candidate that was dropped");

  // Two shifts that a person's word joins: the surer of their two looks; of two as sure, the earlier.
  const ShiftList two = Detected(
      {Of("home", "17", {Found(10, 70, 5, LookAt(20000, 601, 0.90)), Found(80, 140, 5, LookAt(90000, 2701, 0.95))})});
  same(Cells(two, {On("home:17", 60, 90)}), "1 edited 10-140 read 2701 0.95\n", "the surer of two looks");
  const ShiftList even = Detected(
      {Of("home", "17", {Found(10, 70, 5, LookAt(20000, 601, 0.95)), Found(80, 140, 5, LookAt(90000, 2701, 0.95))})});
  same(Cells(even, {On("home:17", 60, 90)}), "1 edited 10-140 read 601 0.95\n", "the earlier of two as sure");
  // A shift's look before a candidate's of the same sureness and time is the first of the two.
  const ShiftList both = Detected(
      {Of("home", "17", {Found(10, 70, 5, LookAt(20000, 601, 0.95))}, {Maybe(5, 25, 2, LookAt(20000, 602, 0.95))})});
  same(
      Cells(both, {On("home:17", 5, 70)}),
      "1 confirmed 5-70 read 601 0.95\n",
      "a shift's look and a candidate's that are as sure and as early");
}

void Places() {
  // 23 has a shift with a look; 17 is a player the reader cannot see.
  const ShiftList list = Detected(
      {Of("home", "17", {Found(600, 660)}),
       Of("home",
          "23",
          {Found(500, 560, 4, LookAt(510000, 15301, 0.91, "23"))},
          {Maybe(700, 720, 2, LookAt(705000, 21151, 0.8, "23"))}),
       Of("away", "23", {Found(800, 860, 4, LookAt(810000, 24301, 0.93, "23"))}),
       Of("home", "u1", {})});
  // A shift that was given: it is not 23, it is 17. The look that read 23 there is now a place of 17's shift.
  const std::vector<Statement> given = {Drop("home:23", 500, 560), On("home:17", 500, 560)};
  same(
      Cells(list, given),
      "1 added 500-560 place 15301 of home:23\n2 detected 600-660 none: no read of the number\n",
      "a shift that was given");
  same(
      Cells(list, given, {"home", "23"}),
      "1 dropped 500-560 read 15301 0.91\nc1 candidate 700-720 read 21151 0.80\n",
      "and whom it was taken from");
  // To a player without a number, who never has a read of his own.
  same(
      Cells(list, {Drop("home:23", 500, 560), On("home:u1", 500, 560)}, {"home", "u1"}),
      "1 added 500-560 place 15301 of home:23\n",
      "a shift given to a player whose sweater shows no number");
  // Across the sides, for a number both wear.
  same(
      Cells(list, {Drop("away:23", 800, 860), On("home:23", 800, 860)}, {"home", "23"}),
      "1 detected 500-560 read 15301 0.91\n"
      "2 added 800-860 place 24301 of away:23\n"
      "c1 candidate 700-720 read 21151 0.80\n",
      "a shift given to the other side's player of the number");
  // A candidate's look is a place as a shift's is.
  const std::string guess = "detected 600-660 none: no read of the number\n";
  same(
      Cells(list, {Off("home:23", 700, 720), On("home:17", 700, 720)}),
      "1 " + guess + "2 added 700-720 place 21151 of home:23\n",
      "a candidate that was given");
  // It takes both words. On for the one alone: the other is still said to be there, and the look is his.
  same(Cells(list, {On("home:17", 500, 560)}), "1 added 500-560 none: added by hand\n2 " + guess, "on without off");
  // Off for the other alone: nobody says that the one was on the ice then.
  same(Cells(list, {Drop("home:23", 500, 560)}), "1 detected 600-660 none: no read of the number\n", "off without on");
  // A shift of his own that a detection found there, which no read supports, is nothing a person said.
  const ShiftList guessed = Detected(
      {Of("home", "17", {Found(500, 560)}), Of("home", "23", {Found(500, 560, 4, LookAt(510000, 15301, 0.91, "23"))})});
  same(
      Cells(guessed, {Drop("home:23", 500, 560)}),
      "1 detected 500-560 none: no read of the number\n",
      "a guess beside a dropped shift");
  // What says that he was there is a word of his own, one that stands, at the look's own moment. His guess
  // holds the other's look here whatever is said, so nothing but the word decides.
  const std::string no_word = "1 detected 500-560 none: no read of the number\n";
  same(Cells(guessed, {Drop("home:23", 500, 560), On("home:29", 900, 960)}), no_word, "an on of another, elsewhere");
  same(Cells(guessed, {Drop("home:23", 500, 560), On("home:29", 500, 560)}), no_word, "an on of another number");
  same(Cells(guessed, {Drop("home:23", 500, 560), On("away:17", 500, 560)}), no_word, "an on of the other side's 17");
  Statement taken_back = On("home:17", 500, 560);
  taken_back.undone = true;
  same(Cells(guessed, {Drop("home:23", 500, 560), taken_back}), no_word, "an on that was taken back, over a guess");
  same(
      Cells(guessed, {Drop("home:23", 500, 560), On("home:17", 520, 560)}),
      "1 confirmed 500-560 none: no read of the number\n",
      "an on inside his guess that begins after the look");
  same(
      Cells(guessed, {Drop("home:23", 500, 560), On("home:17", 500, 505)}),
      no_word,
      "an on inside his guess that ends before the look");
  // A player the list does not hold at all, whom a person's word alone puts on the ice.
  same(
      Cells(guessed, {Drop("home:23", 500, 560), On("home:u2", 500, 560)}, {"home", "u2"}),
      "1 added 500-560 place 15301 of home:23\n",
      "a shift given to a player the list does not hold");
  // The words have to hold at the look's own time: an `on` that ends before it gives no place.
  same(
      Cells(list, {Drop("home:23", 500, 560), On("home:17", 500, 509)}),
      "1 added 500-509 none: added by hand\n2 " + guess,
      "an on that ends before the look");
  // The look lies at second 510: an `on` up to it does not hold it, and one from it does.
  same(
      Cells(list, {Drop("home:23", 500, 560), On("home:17", 500, 510)}),
      "1 added 500-510 none: added by hand\n2 " + guess,
      "an on that ends at the look");
  same(
      Cells(list, {Drop("home:23", 500, 560), On("home:17", 510, 560)}),
      "1 added 510-560 place 15301 of home:23\n2 " + guess,
      "an on that begins at the look");
  // And so for the other's off-time: it has to hold the look's own moment.
  same(
      Cells(list, {Off("home:23", 500, 510), On("home:17", 500, 560)}),
      "1 added 500-560 none: added by hand\n2 " + guess,
      "an off of the other that ends at the look");
  same(
      Cells(list, {Off("home:23", 510, 560), On("home:17", 500, 560)}),
      "1 added 500-560 place 15301 of home:23\n2 " + guess,
      "an off of the other that begins at the look");
  // A later word of his own takes the place back.
  same(
      Cells(list, {Drop("home:23", 500, 560), On("home:17", 500, 560), Off("home:17", 504, 516)}),
      "1 added 500-504 none: added by hand\n2 added 516-560 none: added by hand\n3 " + guess,
      "a place that his own later off covers");
  // An undone on is no word.
  Statement undone = On("home:17", 500, 560);
  undone.undone = true;
  same(
      Cells(list, {Drop("home:23", 500, 560), undone}),
      "1 detected 600-660 none: no read of the number\n",
      "an undone on");
  // A read of his own goes before a place; of two places the surer.
  const ShiftList own = Detected(
      {Of("home", "17", {Found(500, 560, 2, LookAt(520000, 15901, 0.7))}),
       Of("home", "23", {Found(500, 560, 4, LookAt(510000, 15301, 0.91, "23"))}),
       Of("home", "29", {Found(500, 560, 4, LookAt(530000, 16501, 0.99, "29"))})});
  const std::vector<Statement> all = {Drop("home:23", 500, 560), Drop("home:29", 500, 560), On("home:17", 500, 560)};
  same(Cells(own, all), "1 confirmed 500-560 read 15901 0.70\n", "a read of his own before a place");
  ShiftList unread = own;
  unread.players[0].shifts[0] = Found(500, 560);
  same(Cells(unread, all), "1 confirmed 500-560 place 16501 of home:29\n", "the surer of two places");
  // The surer one, not the earlier and not the one the list holds last: here the two looks have changed
  // players, so the surer is the later one and stands first in the list.
  ShiftList surer_first = unread;
  surer_first.players[1].shifts[0].best_look = LookAt(530000, 16501, 0.99, "23");
  surer_first.players[2].shifts[0].best_look = LookAt(510000, 15301, 0.91, "29");
  same(
      Cells(surer_first, all),
      "1 confirmed 500-560 place 16501 of home:23\n",
      "the surer of two places, which the list holds first and which is the later one");
  // A dropped shift of his shows no place: nobody says he was there.
  same(
      Cells(unread, {Drop("home:23", 500, 560), On("home:17", 500, 560), Drop("home:17", 500, 560)}),
      "1 dropped 500-560 none: no read of the number\n",
      "a dropped shift has no place");
  // Nor does it where a later `on` of his own stands inside it and is too short to take the drop back. At
  // the other's look his last word is then an `on`, and the shift is dropped all the same: it shows no
  // place, and the time the `on` covers is a shift of its own, which shows it.
  same(
      Cells(
          unread,
          {Drop("home:23", 500, 560), Drop("home:29", 500, 560), Drop("home:17", 500, 560), On("home:17", 525, 540)}),
      "1 dropped 500-560 none: no read of the number\n2 confirmed 525-540 place 16501 of home:29\n",
      "a dropped shift with an on inside it has no place");
}

void Imports() {
  // An import's list holds no looks, whatever its members say: nothing of it is a sample of an archive.
  ShiftList list = Detected({Of(
      "home", "17", {Found(10, 70, 5, LookAt(20000, 601, 0.97))}, {Maybe(300, 320, 2, LookAt(305000, 9151, 0.88))})});
  list.source.kind = "imported";
  list.players[0].shifts[0].inferred = false;
  same(
      Cells(list, {On("home:17", 600, 640)}),
      "1 imported 10-70 none: imported: no look\n"
      "2 added 600-640 none: added by hand\n"
      "c1 candidate 300-320 none: imported: no look\n",
      "an import's list");
  // A player only statements name.
  same(
      Cells(list, {On("away:9", 600, 640)}, {"away", "9"}),
      "1 added 600-640 none: added by hand\n",
      "a player a statement names");
  // The words fit a cell: each is short.
  for (const StillReason reason :
       {StillReason::kImported,
        StillReason::kAdded,
        StillReason::kNoRead,
        StillReason::kNotInPicture,
        StillReason::kTakenOut})
    expect(
        std::string(StillReasonWords(reason)).size() >= 8 && std::string(StillReasonWords(reason)).size() <= 26,
        std::string("Words that fit a cell: ") + StillReasonWords(reason));
  same(StillReasonWords(StillReason::kNone), "", "a cell with a look has no reason");
  StillCell cell;
  cell.number = 5;
  same(StillCellName(cell), "5", "a shift's name");
  cell.candidate = true;
  same(StillCellName(cell), "c5", "a candidate's name");
}

// ---- Pictures by formula.

// Picture `sample` of a made-up archive: the pixel at (x, y) is red x, green y, blue the sample, each modulo 256.
class Drawn : public StillPictures {
 public:
  int width = 320, height = 240;
  std::vector<int64_t> asked;
  // Red stripes in place of the formula's red: every third column 255, the two between 0.
  bool stripes = false;
  // What a read of a sample is refused with; nothing: it is drawn.
  std::function<absl::Status(int64_t)> refuse;
  absl::StatusOr<media::RgbPicture> Read(int64_t sample) override {
    asked.push_back(sample);
    if (refuse)
      if (const absl::Status refused = refuse(sample); !refused.ok())
        return refused;
    media::RgbPicture picture;
    picture.width = width;
    picture.height = height;
    // Rows that are longer than their pixels, as a decoder's can be.
    picture.stride = 3 * width + 5;
    picture.pixels.assign(static_cast<size_t>(picture.stride) * static_cast<size_t>(height), 0);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        uint8_t* pixel = &picture.pixels[static_cast<size_t>(y) * picture.stride + 3 * static_cast<size_t>(x)];
        pixel[0] = stripes ? (x % 3 == 0 ? 255 : 0) : static_cast<uint8_t>(x);
        pixel[1] = static_cast<uint8_t>(y);
        pixel[2] = static_cast<uint8_t>(sample);
      }
    return picture;
  }
};

std::array<int, 3> At(const media::RgbPicture& picture, int x, int y) {
  const uint8_t* pixel = &picture.pixels[static_cast<size_t>(y) * picture.stride + 3 * static_cast<size_t>(x)];
  return {pixel[0], pixel[1], pixel[2]};
}
std::string Rgb(const std::array<int, 3>& colour) {
  return std::to_string(colour[0]) + "," + std::to_string(colour[1]) + "," + std::to_string(colour[2]);
}
std::string Rgb(const std::array<uint8_t, 3>& colour) {
  return Rgb(std::array<int, 3>{colour[0], colour[1], colour[2]});
}
std::string Region(const StillRegion& region) {
  return std::to_string(region.left) + "," + std::to_string(region.top) + " " + std::to_string(region.width) + "x" +
      std::to_string(region.height);
}
std::string Box(const std::array<int, 4>& box) {
  return std::to_string(box[0]) + "," + std::to_string(box[1]) + " " + std::to_string(box[2]) + "x" +
      std::to_string(box[3]);
}

// A cell with a read whose box lies at a place of the archive's picture.
StillCell Read(int number, int64_t sample_id, std::array<int64_t, 4> archive_box) {
  StillCell cell;
  cell.number = number;
  cell.start_ms = 10000;
  cell.end_ms = 70000;
  cell.kind = StillKind::kRead;
  cell.look = LookAt(20000, sample_id, 0.97);
  cell.look.archive_box = archive_box;
  return cell;
}
StillCell Empty(int number, StillReason reason) {
  StillCell cell;
  cell.number = number;
  cell.start_ms = 10000;
  cell.end_ms = 70000;
  cell.reason = reason;
  return cell;
}

void Regions() {
  const StillSettings settings = Shape();
  // A box of 20 by 40 with half of its larger side around it is 60 by 80: a cell's shape as it stands.
  same(
      Region(StillCropRegion({100, 120, 20, 40}, 320, 240, settings)), "80,100 60x80", "a box in the picture's middle");
  // A box that is wider than a cell's shape gets the height it lacks, one that is higher the width: nothing
  // is stretched, and the box stays in the middle.
  same(Region(StillCropRegion({100, 100, 40, 20}, 320, 240, settings)), "80,57 80x107", "a wide box");
  same(Region(StillCropRegion({100, 100, 10, 40}, 320, 240, settings)), "75,80 60x80", "a narrow box");
  // No margin: the box itself, widened to the cell's shape.
  StillSettings tight = settings;
  tight.margin = 0;
  same(Region(StillCropRegion({100, 120, 20, 40}, 320, 240, tight)), "95,120 30x40", "no margin");
  // A square box is wider than a cell's shape, three to four, and narrower than four to three: the side
  // that lacks is the height, and the region keeps the whole width of the box and its margin.
  same(Region(StillCropRegion({100, 100, 40, 40}, 320, 240, settings)), "80,67 80x107", "a square box");
  same(Region(StillCropRegion({100, 100, 40, 40}, 320, 240, tight)), "100,93 40x53", "a square box, no margin");
  // At an edge the region is moved inside the picture: the box is then off its middle.
  same(Region(StillCropRegion({0, 0, 20, 40}, 320, 240, settings)), "0,0 60x80", "a box in the upper left corner");
  same(
      Region(StillCropRegion({300, 200, 20, 40}, 320, 240, settings)),
      "260,160 60x80",
      "a box in the lower right corner");
  same(
      Region(StillCropRegion({-10, 100, 20, 40}, 320, 240, settings)),
      "0,80 60x80",
      "a box that hangs over the left edge");
  same(
      Region(StillCropRegion({150, 230, 20, 40}, 320, 240, settings)),
      "130,160 60x80",
      "one that hangs over the lower edge");
  // A region that just fits is not moved, and one a pixel further is, by that pixel.
  same(
      Region(StillCropRegion({20, 20, 20, 40}, 320, 240, settings)),
      "0,0 60x80",
      "a region that begins at the picture's first pixel");
  same(Region(StillCropRegion({280, 180, 20, 40}, 320, 240, settings)), "260,160 60x80", "one that ends at its last");
  same(
      Region(StillCropRegion({281, 181, 20, 40}, 320, 240, settings)),
      "260,160 60x80",
      "one that would end a pixel past it");
  // A region larger than the picture is centred on it and reaches over it on both sides.
  same(
      Region(StillCropRegion({10, 10, 200, 400}, 320, 240, settings)),
      "-140,-280 600x800",
      "a box larger than the picture");
  same(
      Region(StillCropRegion({100, 0, 20, 200}, 320, 240, settings)),
      "0,-80 300x400",
      "a region higher than the picture alone");
  same(
      Region(StillCropRegion({0, 100, 300, 20}, 320, 240, settings)),
      "-140,-280 600x800",
      "a region wider and higher than the picture");
  // A box of no size is one pixel's.
  same(Region(StillCropRegion({50, 50, 0, 0}, 320, 240, tight)), "50,50 1x1", "a box without a size");
}

void Crops() {
  const StillSettings settings = Shape();
  Drawn drawn;
  // Three cells in the list's order: their samples are read in the samples' order, the cell without a look
  // is not read, and each crop stands at its cell's place.
  const std::vector<StillCell> cells = {
      Read(1, 31, {100, 120, 20, 40}),
      Empty(2, StillReason::kNoRead),
      Read(3, 11, {0, 0, 20, 40}),
      Read(4, 31, {200, 100, 20, 40})};
  std::vector<std::pair<size_t, size_t>> told;
  const auto crops =
      ReadStillCrops(cells, drawn, settings, {}, [&](size_t done, size_t total) { told.push_back({done, total}); });
  expect(crops.ok(), "Crops of pictures by formula: " + Said(crops.status()));
  if (!crops.ok())
    return;
  expect(
      drawn.asked == std::vector<int64_t>({10, 30}),
      "Each picture is read once, by rising sample: picture n is sample n + 1");
  expect(
      told == std::vector<std::pair<size_t, size_t>>({{0, 2}, {1, 2}, {2, 2}}),
      "The reading says how far it is: nothing of two, one, two");
  expect(crops->size() == 4, "A crop a cell");
  {
    Drawn again;
    std::vector<std::pair<size_t, size_t>> counted;
    const auto four = ReadStillCrops(
        {Read(1, 31, {0, 0, 20, 40}),
         Read(2, 11, {0, 0, 20, 40}),
         Read(3, 21, {0, 0, 20, 40}),
         Read(4, 31, {9, 9, 20, 40})},
        again,
        settings,
        {},
        [&](size_t done, size_t total) { counted.push_back({done, total}); });
    expect(
        four.ok() && again.asked == std::vector<int64_t>({10, 20, 30}) &&
            counted == std::vector<std::pair<size_t, size_t>>({{0, 3}, {1, 3}, {2, 3}, {3, 3}}),
        "Four cells of three pictures: three are read and counted");
  }
  // A crop of a region of a cell's size is a copy: its pixel (i, j) is the picture's at the region's.
  const StillCrop& first = (*crops)[0];
  expect(
      first.picture.width == 60 && first.picture.height == 80 && first.picture.stride == 180 &&
          first.picture.pixels.size() == 180u * 80u,
      "A crop has a cell's size, its rows packed");
  same(Rgb(At(first.picture, 0, 0)), "80,100,30", "the crop's first pixel is the region's");
  same(Rgb(At(first.picture, 59, 79)), "139,179,30", "and its last");
  same(Rgb(At(first.picture, 20, 20)), "100,120,30", "the box's first pixel lies a margin in");
  same(Box(first.box), "20,20 20x40", "the look's box in the crop");
  expect(first.cell.number == 1 && first.cell.kind == StillKind::kRead, "The crop keeps its cell");
  // The cell without a look: no pixel.
  expect(
      (*crops)[1].picture.pixels.empty() && (*crops)[1].picture.width == 0 && (*crops)[1].cell.number == 2,
      "A cell without a look has no picture");
  // A box in the picture's corner: the region was moved inside, so the box is off the crop's middle.
  same(Rgb(At((*crops)[2].picture, 0, 0)), "0,0,10", "a crop at the picture's corner begins at the corner");
  same(Box((*crops)[2].box), "0,0 20x40", "and its box lies in the crop's corner");
  // The fourth shares the first one's picture.
  same(Rgb(At((*crops)[3].picture, 0, 0)), "180,80,30", "a second crop of one picture");

  // A region larger than the picture: the picture is shown whole, smaller, with the grid's ground beside it.
  {
    Drawn small;
    small.width = 30;
    small.height = 20;
    const auto shown = ReadStillCrops({Read(1, 8, {5, 0, 20, 40})}, small, settings);
    expect(shown.ok(), "A box larger than its picture: " + Said(shown.status()));
    if (shown.ok()) {
      const media::RgbPicture& picture = (*shown)[0].picture;
      // The region is 60 by 80 around the box's middle, centred on a picture of 30 by 20: 15 pixels of ground
      // left and right, 30 above and below.
      same(Rgb(At(picture, 0, 40)), Rgb(kStillGround), "ground left of the picture");
      same(Rgb(At(picture, 59, 40)), Rgb(kStillGround), "ground right of it");
      same(Rgb(At(picture, 30, 0)), Rgb(kStillGround), "ground above it");
      same(Rgb(At(picture, 30, 79)), Rgb(kStillGround), "ground below it");
      same(Rgb(At(picture, 15, 30)), "0,0,7", "the picture's first pixel, where the ground ends");
      same(Rgb(At(picture, 44, 49)), "29,19,7", "and its last");
      same(Rgb(At(picture, 14, 30)), Rgb(kStillGround), "a pixel left of the picture's first");
      same(Rgb(At(picture, 45, 49)), Rgb(kStillGround), "a pixel right of its last");
      same(Box((*shown)[0].box), "20,30 20x40", "the box where the picture lies in the crop");
    }
  }
  // A crop that is made smaller or larger shows the same place: a picture of one colour a sample stays that
  // colour in its blue, and the box scales with it.
  {
    StillSettings larger = settings;
    larger.cell_width = 120;
    larger.cell_height = 160;
    const auto twice = ReadStillCrops({Read(1, 31, {100, 120, 20, 40})}, drawn, larger);
    expect(
        twice.ok() && (*twice)[0].picture.width == 120 && (*twice)[0].picture.height == 160, "A cell twice as large");
    if (twice.ok()) {
      same(Box((*twice)[0].box), "40,40 40x80", "the box in a crop twice as large");
      const auto middle = At((*twice)[0].picture, 60, 80);
      expect(
          std::abs(middle[0] - 110) <= 1 && std::abs(middle[1] - 140) <= 1 && middle[2] == 30,
          "The middle stays the middle: " + Rgb(middle));
    }
    StillSettings smaller = settings;
    smaller.cell_width = 30;
    smaller.cell_height = 40;
    const auto half = ReadStillCrops({Read(1, 31, {100, 120, 20, 40})}, drawn, smaller);
    expect(half.ok() && (*half)[0].picture.width == 30 && (*half)[0].picture.height == 40, "A cell half as large");
    if (half.ok()) {
      same(Box((*half)[0].box), "10,10 10x20", "the box in a crop half as large");
      const auto middle = At((*half)[0].picture, 15, 20);
      // Each pixel of the smaller crop is the mean of the four it stands for.
      expect(
          std::abs(middle[0] - 110) <= 1 && std::abs(middle[1] - 140) <= 1 && middle[2] == 30,
          "A pixel is the mean of what it stands for: " + Rgb(middle));
    }
  }

  // Stripes three pixels apart, in a crop a third the size: each of its pixels is the mean of the nine it
  // stands for, a third of the stripe's red, where a pixel taken at one place would be all or nothing.
  {
    Drawn striped;
    striped.stripes = true;
    StillSettings tight = settings;
    tight.margin = 0;
    const auto third = ReadStillCrops({Read(1, 31, {0, 0, 180, 240})}, striped, tight);
    expect(third.ok(), "A crop a third the size: " + Said(third.status()));
    if (third.ok()) {
      int low = 255, high = 0;
      for (int y = 0; y < 80; ++y)
        for (int x = 0; x < 60; ++x) {
          low = std::min(low, At((*third)[0].picture, x, y)[0]);
          high = std::max(high, At((*third)[0].picture, x, y)[0]);
        }
      expect(
          low >= 84 && high <= 86, "Every pixel is the mean: " + std::to_string(low) + " to " + std::to_string(high));
      same(Box((*third)[0].box), "0,0 60x80", "a box that is the whole crop");
    }
    // A box one pixel wide, and one a pixel high, in crops a third the size: the box stays a pixel.
    const auto thin = ReadStillCrops({Read(1, 31, {100, 0, 1, 240}), Read(2, 31, {0, 100, 180, 1})}, striped, tight);
    expect(thin.ok(), "Thin boxes: " + Said(thin.status()));
    if (thin.ok()) {
      same(Box((*thin)[0].box), "30,0 1x80", "a box a pixel wide");
      same(Box((*thin)[1].box), "0,33 60x1", "a box a pixel high");
    }
  }
  // A stop between two pictures: the first is read, the second is not, and nothing is returned.
  {
    Drawn stopped;
    int asked = 0;
    const auto none = ReadStillCrops(cells, stopped, settings, [&] { return ++asked > 1; });
    same(Said(none.status()), "CANCELLED: stopped before every picture was read", "a stop between two pictures");
    expect(
        stopped.asked == std::vector<int64_t>({10}) && asked == 2,
        "One picture was read before the stop, and the stop was asked for before each");
    // A stop before the first: no picture is read.
    Drawn unread;
    expect(
        absl::IsCancelled(ReadStillCrops(cells, unread, settings, [] { return true; }).status()) &&
            unread.asked.empty(),
        "A stop before the first picture");
    // Cells without a look are not stopped: there is nothing to wait for.
    const auto empty = ReadStillCrops({Empty(1, StillReason::kAdded)}, unread, settings, [] { return true; });
    expect(empty.ok() && empty->size() == 1 && unread.asked.empty(), "No picture, no stop: " + Said(empty.status()));
  }
  // What the archive's reader refuses is said with the cell's name before it, and ends the reading.
  {
    Drawn refusing;
    refusing.refuse = [](int64_t sample) {
      return sample == 30 ? absl::FailedPreconditionError("video sample 30 is not a sync sample") : absl::OkStatus();
    };
    const auto refused = ReadStillCrops(cells, refusing, settings);
    same(
        Said(refused.status()),
        "FAILED_PRECONDITION: the look of shift 1: video sample 30 is not a sync sample",
        "a look whose sample is no key picture");
    std::vector<StillCell> candidate = {Read(2, 31, {0, 0, 20, 40})};
    candidate[0].candidate = true;
    same(
        Said(ReadStillCrops(candidate, refusing, settings).status()),
        "FAILED_PRECONDITION: the look of candidate c2: video sample 30 is not a sync sample",
        "a candidate's look");
  }
  // A reader that gives what is no picture is not believed.
  {
    class Broken : public StillPictures {
     public:
      media::RgbPicture picture;
      absl::StatusOr<media::RgbPicture> Read(int64_t) override {
        return picture;
      }
    } broken;
    const std::vector<StillCell> one = {Read(1, 31, {0, 0, 20, 40})};
    same(
        Said(ReadStillCrops(one, broken, settings).status()),
        "INTERNAL: the look of shift 1: the picture that was read is no picture",
        "a picture of no size");
    broken.picture.width = 4;
    broken.picture.height = 4;
    broken.picture.stride = 12;
    broken.picture.pixels.assign(47, 0);
    expect(
        absl::IsInternal(ReadStillCrops(one, broken, settings).status()),
        "A picture that lacks a byte of its last row");
    broken.picture.pixels.assign(48, 0);
    expect(ReadStillCrops(one, broken, settings).ok(), "A picture of exactly its rows");
    broken.picture.stride = 11;
    expect(absl::IsInternal(ReadStillCrops(one, broken, settings).status()), "Rows shorter than their pixels");
  }
  // No cell: no crop, and nothing is read.
  {
    Drawn unread;
    const auto none = ReadStillCrops({}, unread, settings);
    expect(none.ok() && none->empty() && unread.asked.empty(), "No cell");
  }
}

// ---- Key pictures.

// An index as far as the key pictures are asked of it: two pictures a second, every picture a key picture or
// the ones listed.
media::Mp4Index Indexed(size_t pictures, std::vector<uint32_t> sync = {}) {
  media::Mp4Index index;
  index.width = 320;
  index.height = 240;
  index.video.timescale = 1000;
  for (size_t i = 0; i <= pictures; ++i)
    index.video.decode_time.push_back(500 * i);
  index.video.size.assign(pictures, 100);
  index.video.offset.assign(pictures, 0);
  index.video.duration.assign(pictures, 500);
  index.video.every_sample_syncs = sync.empty();
  index.video.sync = std::move(sync);
  return index;
}

std::string Around(const std::vector<KeyPicture>& pictures) {
  std::string text;
  for (const KeyPicture& picture : pictures)
    text += (text.empty() ? "" : " ") + std::to_string(picture.sample) + "@" + std::to_string(picture.time_ms) +
        (picture.look ? "*" : "");
  return text;
}

void KeyPictures() {
  const StillSettings settings = Shape();
  // A shift from 10 s to 12 s of the game, in an archive that begins at 5 s: its pictures from two seconds
  // before it up to two seconds after it, which are the archive's pictures 6 to 17.
  StillCell cell = Read(1, 12, {100, 120, 20, 40});
  cell.start_ms = 10000;
  cell.end_ms = 12000;
  const media::Mp4Index every = Indexed(40);
  same(
      Around(KeyPicturesAround(every, 5000, cell, settings)),
      "6@8000 7@8500 8@9000 9@9500 10@10000 11@10500* 12@11000 13@11500 14@12000 15@12500 16@13000 17@13500",
      "the key pictures around a shift, its look's among them");
  // A shift at the archive's beginning: its first picture is among them.
  StillCell first = Read(1, 2, {100, 120, 20, 40});
  first.start_ms = 5000;
  first.end_ms = 6000;
  same(
      Around(KeyPicturesAround(every, 5000, first, settings)),
      "0@5000 1@5500* 2@6000 3@6500 4@7000 5@7500",
      "the key pictures around a shift at the archive's beginning");
  {
    class Broken : public StillPictures {
     public:
      absl::StatusOr<media::RgbPicture> Read(int64_t) override {
        return media::RgbPicture();
      }
    } broken;
    same(
        Said(ReadKeyPicture({6, 8000, false}, cell, broken, 0).status()),
        "INTERNAL: the picture that was read is no picture",
        "a key picture that is no picture");
  }
  // Only the pictures a decoder can begin on, where not every one is.
  same(
      Around(KeyPicturesAround(Indexed(40, {0, 7, 11, 17, 18, 39}), 5000, cell, settings)),
      "7@8500 11@10500* 17@13500",
      "the sync samples among them");
  // A cell without a look has its pictures all the same, and none is marked.
  StillCell unread = Empty(1, StillReason::kNoRead);
  unread.start_ms = 100000;
  unread.end_ms = 110000;
  same(
      Around(KeyPicturesAround(Indexed(40, {0, 7, 11, 17, 18, 39}), 5000, unread, settings)),
      "",
      "a shift outside the archive");
  unread.start_ms = 10000;
  unread.end_ms = 12000;
  same(Around(KeyPicturesAround(Indexed(40, {11}), 5000, unread, settings)), "11@10500", "a shift without a look");
  // Nothing around it: the shift's own pictures.
  StillSettings none = settings;
  none.around_ms = 0;
  same(Around(KeyPicturesAround(every, 5000, cell, none)), "10@10000 11@10500* 12@11000 13@11500", "no time around it");
  // A sync sample the archive does not have is passed over.
  same(
      Around(KeyPicturesAround(Indexed(12, {11, 12, 40}), 5000, cell, settings)),
      "11@10500*",
      "a sync sample past the last picture");

  // One of them, whole: the picture as the reader gives it, and the look's box where it is the look's.
  Drawn drawn;
  const std::vector<KeyPicture> around = KeyPicturesAround(every, 5000, cell, settings);
  const auto whole = ReadKeyPicture(around[5], cell, drawn, 0);
  expect(
      whole.ok() && whole->picture.width == 320 && whole->picture.height == 240,
      "A key picture, whole: " + Said(whole.status()));
  if (whole.ok()) {
    same(Rgb(At(whole->picture, 319, 239)), "63,239,11", "its last pixel");
    expect(whole->box.has_value(), "The look's picture has the look's box");
    if (whole->box)
      same(Box(*whole->box), "100,120 20x40", "the box in the whole picture");
    expect(whole->picture.stride == 3 * 320, "Its rows are packed");
  }
  const auto other = ReadKeyPicture(around[4], cell, drawn, 0);
  expect(other.ok() && !other->box, "Another picture of the shift has no box");
  // Scaled down to a longest side, and the box with it; never up.
  const auto small = ReadKeyPicture(around[5], cell, drawn, 80);
  expect(small.ok() && small->picture.width == 80 && small->picture.height == 60, "A key picture, a quarter as large");
  if (small.ok() && small->box)
    same(Box(*small->box), "25,30 5x10", "the box in the smaller picture");
  const auto same_size = ReadKeyPicture(around[5], cell, drawn, 320);
  expect(same_size.ok() && same_size->picture.width == 320, "A longest side the picture has already");
  const auto not_larger = ReadKeyPicture(around[5], cell, drawn, 4000);
  expect(
      not_larger.ok() && not_larger->picture.width == 320 && not_larger->picture.height == 240,
      "A key picture is never made larger");
  // A higher picture is bounded by its height.
  Drawn high;
  high.width = 100;
  high.height = 400;
  const auto bounded = ReadKeyPicture(around[5], cell, high, 100);
  expect(
      bounded.ok() && bounded->picture.width == 25 && bounded->picture.height == 100,
      "The longer side is the one that is bounded");
  same(
      Said(ReadKeyPicture(around[5], cell, drawn, -1).status()),
      "INVALID_ARGUMENT: the longest side of a key picture is a number of pixels, or 0 for all of it",
      "a side below nothing");
  // The reader's refusal is the answer.
  Drawn refusing;
  refusing.refuse = [](int64_t) { return absl::DataLossError("does not decode"); };
  same(
      Said(ReadKeyPicture(around[5], cell, refusing, 0).status()),
      "DATA_LOSS: does not decode",
      "a key picture that does not decode");
  // A cell without a look marks no picture, whatever the picture says.
  KeyPicture marked = around[5];
  expect(ReadKeyPicture(marked, unread, drawn, 0)->box == std::nullopt, "No look, no box");
}

// ---- The grid.

StillCrop Flat(StillCell cell, const StillSettings& settings, std::array<uint8_t, 3> colour, std::array<int, 4> box) {
  StillCrop crop;
  crop.cell = std::move(cell);
  crop.picture.width = settings.cell_width;
  crop.picture.height = settings.cell_height;
  crop.picture.stride = 3 * settings.cell_width;
  for (int i = 0; i < settings.cell_width * settings.cell_height; ++i)
    crop.picture.pixels.insert(crop.picture.pixels.end(), colour.begin(), colour.end());
  crop.box = box;
  return crop;
}
StillCrop Blank(StillCell cell) {
  StillCrop crop;
  crop.cell = std::move(cell);
  return crop;
}
// How many pixels of a rectangle of a picture are nearer to the colour of what is written than to the ground.
// Where the bright pixels of a rectangle lie: the first and last column and row that hold one, as
// "LEFT-RIGHT TOP-BOTTOM", and how many runs of rows hold some (the lines of what is written).
struct Lit {
  int left = 1 << 20, right = -1, top = 1 << 20, bottom = -1, lines = 0;
};
Lit LitIn(const media::RgbPicture& picture, int left, int top, int width, int height) {
  Lit lit;
  bool in_line = false;
  for (int y = top; y < top + height; ++y) {
    bool any = false;
    for (int x = left; x < left + width; ++x)
      if (At(picture, x, y)[0] > 150 && At(picture, x, y)[1] > 150 && At(picture, x, y)[2] > 150) {
        any = true;
        lit.left = std::min(lit.left, x);
        lit.right = std::max(lit.right, x);
        lit.top = std::min(lit.top, y);
        lit.bottom = std::max(lit.bottom, y);
      }
    lit.lines += any && !in_line;
    in_line = any;
  }
  return lit;
}
std::string Where(const Lit& lit) {
  return std::to_string(lit.left) + "-" + std::to_string(lit.right) + " " + std::to_string(lit.top) + "-" +
      std::to_string(lit.bottom) + " in " + std::to_string(lit.lines);
}
int Written(const media::RgbPicture& picture, int left, int top, int width, int height) {
  int count = 0;
  for (int y = top; y < top + height; ++y)
    for (int x = left; x < left + width; ++x)
      count += At(picture, x, y)[0] > 150 && At(picture, x, y)[1] > 150 && At(picture, x, y)[2] > 150;
  return count;
}

void Grids() {
  const StillSettings settings = Shape();
  // The shape: as many columns as there are cells, up to three; a strip at the top; a caption under each cell.
  const auto shape = [&](size_t cells) {
    const auto made = StillGridShapeOf(cells, settings);
    return made.ok() ? std::to_string(made->columns) + "x" + std::to_string(made->rows) + " " +
            std::to_string(made->width) + "x" + std::to_string(made->height)
                     : Said(made.status());
  };
  same(shape(1), "1x1 68x132", "a grid of one cell");
  same(shape(2), "2x1 132x132", "of two");
  same(shape(3), "3x1 196x132", "of a full row");
  same(shape(4), "3x2 196x236", "of a full row and one");
  same(shape(6), "3x2 196x236", "of two full rows");
  same(shape(7), "3x3 196x340", "of two full rows and one");
  same(shape(0), "INVALID_ARGUMENT: a grid of stills has a cell at least", "of no cell");
  // Where a cell's picture lies.
  const StillGridShape four = *StillGridShapeOf(4, settings);
  same(Region(StillCellPlace(0, four, settings)), "4,28 60x80", "the first cell");
  same(Region(StillCellPlace(2, four, settings)), "132,28 60x80", "the last of the first row");
  same(Region(StillCellPlace(3, four, settings)), "4,132 60x80", "the first of the second row");
  // A grid of more pixels than a grid may have is refused by the two keys that make it so.
  StillSettings huge = settings;
  huge.cell_width = 1024;
  huge.cell_height = 1024;
  huge.columns = 32;
  same(
      Said(StillGridShapeOf(512, huge).status()),
      "INVALID_ARGUMENT: a grid of 512 cells of 1024x1024 pixels would be 32900x16796 pixels, and a grid has "
      "100000000 at most: smaller cells make one (shifts.stills.cell_width, shifts.stills.cell_height)",
      "a grid that is too large");
  huge.columns = 1;
  // One column of such cells is 1,032 pixels wide: 92 rows are 99,530,208 pixels, and 93 are 100,611,744.
  expect(StillGridShapeOf(92, huge).ok(), "A grid just under the most pixels");
  expect(!StillGridShapeOf(93, huge).ok(), "And one just over it");

  // Four cells: a read, a place, a dropped shift without a look, a candidate.
  StillCell place = Read(2, 31, {0, 0, 20, 40});
  place.kind = StillKind::kPlace;
  place.state = ShiftState::kAdded;
  place.read_as = {"home", "23"};
  StillCell dropped = Empty(3, StillReason::kNoRead);
  dropped.state = ShiftState::kDropped;
  StillCell candidate = Read(1, 61, {0, 0, 20, 40});
  candidate.candidate = true;
  const std::vector<StillCrop> crops = {
      Flat(Read(1, 31, {0, 0, 20, 40}), settings, {10, 20, 30}, {20, 20, 20, 40}),
      Flat(place, settings, {40, 50, 60}, {-10, 30, 30, 100}),
      Blank(dropped),
      Flat(candidate, settings, {70, 80, 90}, {20, 20, 20, 40})};
  StillGrid grid;
  grid.title = "home:17  shifts-3";
  grid.archive_start_ms = 5000;
  const auto drawn = DrawStillGrid(crops, grid, settings);
  expect(drawn.ok(), "A grid of four cells: " + Said(drawn.status()));
  if (!drawn.ok())
    return;
  const media::RgbPicture& picture = *drawn;
  expect(
      picture.width == 196 && picture.height == 236 && picture.stride == 588 && picture.pixels.size() == 588u * 236u,
      "The grid has its shape's size");
  // The ground: the grid's corners, between two cells, and where the second row has no cell.
  for (const auto& [x, y] : std::vector<std::pair<int, int>>{
           {0, 0}, {195, 235}, {65, 60}, {100, 26}, {100, 180}, {170, 200}, {3, 28}, {64, 28}})
    same(Rgb(At(picture, x, y)), Rgb(kStillGround), "ground at " + std::to_string(x) + "," + std::to_string(y));
  // The first cell: its crop, and its box outlined in the read's colour just outside what it bounds.
  same(Rgb(At(picture, 4, 28)), "10,20,30", "the first cell's first pixel");
  same(Rgb(At(picture, 63, 107)), "10,20,30", "its last");
  same(Rgb(At(picture, 4 + 30, 28 + 40)), "10,20,30", "inside its box, the crop");
  same(Rgb(At(picture, 4 + 20, 28 + 20)), "10,20,30", "the box's own first pixel is the crop's");
  same(Rgb(At(picture, 4 + 19, 28 + 19)), Rgb(kStillReadBox), "the outline, a pixel outside the box");
  same(Rgb(At(picture, 4 + 18, 28 + 18)), Rgb(kStillReadBox), "the outline, two pixels outside");
  same(Rgb(At(picture, 4 + 17, 28 + 17)), "10,20,30", "three pixels outside the box, the crop again");
  same(Rgb(At(picture, 4 + 40, 28 + 60)), Rgb(kStillReadBox), "the outline past the box's last pixel");
  same(Rgb(At(picture, 4 + 41, 28 + 61)), Rgb(kStillReadBox), "two pixels past it");
  same(Rgb(At(picture, 4 + 42, 28 + 62)), "10,20,30", "three pixels past it");
  same(Rgb(At(picture, 4 + 30, 28 + 19)), Rgb(kStillReadBox), "the outline's upper edge");
  same(Rgb(At(picture, 4 + 19, 28 + 40)), Rgb(kStillReadBox), "its left edge");
  same(Rgb(At(picture, 4 + 30, 28 + 60)), Rgb(kStillReadBox), "its lower edge");
  same(Rgb(At(picture, 4 + 30, 28 + 61)), Rgb(kStillReadBox), "the lower edge's second row");
  same(Rgb(At(picture, 4 + 30, 28 + 62)), "10,20,30", "under the lower edge, the crop");
  same(Rgb(At(picture, 4 + 40, 28 + 40)), Rgb(kStillReadBox), "its right edge");
  // The second cell is a place: its box and a frame around its picture are the place's colour. The box
  // reaches over the cell's edges, and nothing is drawn outside the cell.
  const int second = 4 + 64;
  same(Rgb(At(picture, second, 28)), Rgb(kStillPlaceBox), "a place's frame, at the cell's corner");
  same(Rgb(At(picture, second + 2, 28 + 50)), Rgb(kStillPlaceBox), "the frame's third pixel");
  same(Rgb(At(picture, second + 3, 28 + 10)), "40,50,60", "inside the frame, the crop");
  same(Rgb(At(picture, second + 59, 28 + 79)), Rgb(kStillPlaceBox), "the frame at the cell's last pixel");
  same(Rgb(At(picture, second + 10, 28 + 29)), Rgb(kStillPlaceBox), "a place's box is outlined in the place's colour");
  same(Rgb(At(picture, second + 21, 28 + 60)), Rgb(kStillPlaceBox), "its right edge, inside the cell");
  same(Rgb(At(picture, second + 60, 28 + 40)), Rgb(kStillGround), "right of the cell, the ground");
  same(Rgb(At(picture, second + 10, 28 + 80 + 19)), Rgb(kStillGround), "under the caption, nothing of the box");
  // The third cell has no look: the colour of an empty cell, with words in it, and the frame of a dropped shift.
  const int third = 4 + 128;
  same(Rgb(At(picture, third, 28)), Rgb(kStillDropped), "a dropped shift's frame");
  same(Rgb(At(picture, third + 30, 28 + 79)), Rgb(kStillDropped), "the frame's lower edge");
  same(Rgb(At(picture, third + 30, 28 + 77)), Rgb(kStillDropped), "three rows of it");
  same(Rgb(At(picture, third + 59, 28 + 40)), Rgb(kStillDropped), "its right edge");
  same(Rgb(At(picture, third + 30, 28)), Rgb(kStillDropped), "its upper edge");
  same(Rgb(At(picture, third + 3, 28 + 3)), Rgb(kStillEmptyCell), "a cell without a look");
  expect(Written(picture, third + 3, 28 + 3, 54, 74) > 40, "The cell says why it has no look");
  // The candidate, in the second row: a read, and no frame.
  same(Rgb(At(picture, 4, 132)), "70,80,90", "the candidate's first pixel");
  same(Rgb(At(picture, 4 + 19, 132 + 19)), Rgb(kStillReadBox), "the candidate's box");
  // The captions and the title are written: each strip holds what is written, and the ground.
  expect(Written(picture, 4, 4, 188, 20) > 60, "The title is written");
  for (const int left : {4, second, third})
    expect(Written(picture, left, 108, 60, 20) > 20, "A caption in the first row at " + std::to_string(left));
  expect(Written(picture, 4, 212, 60, 20) > 20, "The candidate's caption");
  expect(Written(picture, 68, 212, 124, 20) == 0, "No caption where there is no cell");
  // What a caption says: the name; what became of a shift; the look's position in the archive, what was read
  // and how surely, or that it is a place and whom the list read there.
  same(StillCaption(crops[0].cell, 5000), "1  00:15  17 .97", "a read's caption");
  same(StillCaption(crops[1].cell, 5000), "2 added  00:15  place, read home:23", "a place's caption");
  same(StillCaption(crops[2].cell, 5000), "3 dropped", "the caption of a dropped shift without a look");
  same(StillCaption(crops[3].cell, 5000), "c1  00:15  17 .97", "a candidate's caption");
  StillCell late = Read(12, 31, {0, 0, 20, 40});
  late.look.time_ms = 3'725'999;
  late.look.confidence = 1;
  late.look.text = "7";
  late.state = ShiftState::kConfirmed;
  same(StillCaption(late, 0), "12 confirmed  1:02:05  7 1.00", "a look past the first hour, as sure as can be");
  late.look.time_ms = 3'599'999;
  late.look.confidence = 0.005;
  late.state = ShiftState::kImported;
  same(StillCaption(late, 0), "12  59:59  7 .01", "a look at the hour's last second, and an import's shift");
  late.look.time_ms = 3'600'000;
  same(StillCaption(late, 0), "12  1:00:00  7 .01", "a look at the hour");
  late.look.time_ms = 120'000;
  same(StillCaption(late, 0), "12  02:00  7 .01", "a look at two minutes");
  late.look.time_ms = 7'322'000;
  same(StillCaption(late, 0), "12  2:02:02  7 .01", "a look past the second hour");
  late.look.time_ms = 1000;
  late.state = ShiftState::kEdited;
  same(StillCaption(late, 5000), "12 edited  00:00  7 .01", "a look before the archive begins is at its start");
  // Where the letters lie. The title and a caption begin a few pixels inside their strip's left edge and stand
  // in its middle; the words of a cell without a look stand in the cell's middle, on as many lines as they need.
  // The letters are a font's, so each place is held to a few pixels and not to one.
  const auto between = [](int value, int low, int high) { return value >= low && value <= high; };
  const Lit title = LitIn(picture, 0, 0, 196, 28);
  expect(
      title.lines == 1 && between(title.left, 6, 11) && title.right < 192 && title.top >= 4 && title.bottom <= 23 &&
          between(title.top + title.bottom, 2 * 14 - 6, 2 * 14 + 6),
      "The title begins a few pixels in and stands in its strip's middle: " + Where(title));
  // A caption that is wider than its strip is written smaller: it ends where the strip does.
  const Lit caption = LitIn(picture, 0, 108, 66, 20);
  expect(
      caption.lines == 1 && between(caption.left, 6, 11) && between(caption.right, 56, 63) &&
          between(caption.top + caption.bottom, 2 * 118 - 6, 2 * 118 + 6),
      "A caption fills its strip and no more: " + Where(caption));
  const Lit words = LitIn(picture, third, 28, 60, 80);
  expect(
      words.lines >= 3 && between(words.left + words.right, 2 * third + 59 - 6, 2 * third + 59 + 6) &&
          between(words.top + words.bottom, 2 * 28 + 79 - 10, 2 * 28 + 79 + 10) && words.left > third &&
          words.right < third + 59,
      "The words of a cell without a look stand in its middle, on several lines: " + Where(words));
  // A line that is too long for its strip is written smaller, as far as it goes, and never outside the strip.
  StillGrid wordy = grid;
  wordy.title = "a title of more letters than a grid of one cell has room for at its top";
  const auto narrow = DrawStillGrid({crops[0]}, wordy, settings);
  expect(narrow.ok(), "A grid of one cell under a long title: " + Said(narrow.status()));
  if (narrow.ok()) {
    const Lit shrunk = LitIn(*narrow, 0, 0, 68, 28);
    expect(
        shrunk.lines == 1 && between(shrunk.left, 6, 11) && between(shrunk.right, 56, 63) && shrunk.top >= 4 &&
            shrunk.bottom <= 23 && between(shrunk.top + shrunk.bottom, 2 * 14 - 6, 2 * 14 + 6),
        "A long title is written smaller and inside its strip: " + Where(shrunk));
  }
  // Without a title the top strip is the ground.
  const auto untitled = DrawStillGrid(crops, StillGrid(), settings);
  expect(untitled.ok() && Written(*untitled, 4, 4, 188, 20) == 0, "A grid without a title");

  // A crop that is no cell's picture is refused by its cell.
  std::vector<StillCrop> wrong = crops;
  wrong[0].picture.width = 59;
  same(
      Said(DrawStillGrid(wrong, grid, settings).status()),
      "INVALID_ARGUMENT: the crop of 1 is not a cell's picture: it is 59x80 and a cell is 60x80",
      "a crop of another size");
  wrong = crops;
  wrong[0].picture.height = 79;
  same(
      Said(DrawStillGrid(wrong, grid, settings).status()),
      "INVALID_ARGUMENT: the crop of 1 is not a cell's picture: it is 60x79 and a cell is 60x80",
      "a crop of another height");
  wrong = crops;
  wrong[3].picture.pixels.pop_back();
  expect(absl::IsInvalidArgument(DrawStillGrid(wrong, grid, settings).status()), "A crop that lacks a byte");
  same(
      Said(DrawStillGrid({}, grid, settings).status()),
      "INVALID_ARGUMENT: a grid of stills has a cell at least",
      "no crop");
  // A grid with nothing between its cells, and cells as small as a grid's may be.
  StillSettings tight = settings;
  tight.gap = 0;
  tight.cell_width = 32;
  tight.cell_height = 32;
  tight.caption_height = 8;
  std::vector<StillCrop> little = {
      Flat(Read(1, 31, {0, 0, 2, 2}), tight, {1, 2, 3}, {0, 0, 32, 32}), Blank(Empty(2, StillReason::kAdded))};
  const auto packed = DrawStillGrid(little, grid, tight);
  expect(packed.ok() && packed->width == 64 && packed->height == 48, "A grid without gaps: " + Said(packed.status()));
  // And one whose strips are higher than its cells: nothing is written outside a strip.
  tight.caption_height = 128;
  little[0] = Flat(Read(1, 31, {0, 0, 2, 2}), tight, {1, 2, 3}, {0, 0, 32, 32});
  const auto tall = DrawStillGrid(little, grid, tight);
  expect(tall.ok() && tall->height == 128 + 32 + 128, "A grid of tall strips: " + Said(tall.status()));

  // The grid as a PNG, read back: the same pixels, red first.
  const auto png = EncodeStillPng(picture);
  expect(png.ok() && png->size() > 100 && png->compare(0, 8, "\x89PNG\r\n\x1a\n") == 0, "A PNG: " + Said(png.status()));
  if (png.ok()) {
    const std::vector<uint8_t> bytes(png->begin(), png->end());
    const cv::Mat read = cv::imdecode(bytes, cv::IMREAD_COLOR);
    expect(read.cols == 196 && read.rows == 236 && read.channels() == 3, "The PNG has the grid's size");
    bool equal = read.cols == 196 && read.rows == 236;
    for (int y = 0; equal && y < 236; ++y)
      for (int x = 0; equal && x < 196; ++x) {
        const cv::Vec3b pixel = read.at<cv::Vec3b>(y, x);
        equal = At(picture, x, y) == std::array<int, 3>{pixel[2], pixel[1], pixel[0]};
      }
    expect(equal, "The PNG holds the grid's pixels");
  }
  same(
      Said(EncodeStillPng(media::RgbPicture()).status()),
      "INVALID_ARGUMENT: a picture without a size or without its rows has no PNG",
      "a PNG of no picture");
}

// ---- The archive and the game.

int game_count = 0;
// A game directory named game-a that holds one archive written by hand: 360 pictures of 160 by 96.
fs::path NewGame(const std::string& name = "game-a") {
  static const fs::path scratch = Scratch();
  const fs::path game = scratch / ("root-" + std::to_string(++game_count)) / name;
  fs::create_directories(game);
  media::test::SyntheticMp4 shape;
  shape.index_first = true;
  Spit(game / kArchive, media::test::MakeSyntheticMp4(shape));
  return game;
}
// The list as the game's run 3, with what it knew of its archive; through the shift lock, as a solve saves it.
void SaveList(const fs::path& game, ShiftList list, const std::string& name = "shifts-3") {
  if (list.source.archive && list.source.kind == "detected") {
    const auto index = media::ReadMp4Index(game / kArchive);
    list.source.archive->size = static_cast<int64_t>(index->file_size);
    list.source.archive->frames = static_cast<int64_t>(index->video.samples());
    list.source.archive->width = index->width;
    list.source.archive->height = index->height;
  }
  const auto text = PrintShiftList(list);
  if (!text.ok())
    throw std::runtime_error("the made-up list breaks a rule: " + Said(text.status()));
  auto lock = ShiftLock::Take(game, Waiting());
  if (!lock.ok() || !(*lock)->Save(name + ".json", *text).ok())
    throw std::runtime_error("cannot save the made-up list");
}
GameStillsRequest Request(const fs::path& game) {
  GameStillsRequest request;
  request.game = game;
  request.game_id = "game-a";
  request.correct = kCorrect;
  return request;
}
ShiftList OnePlayer() {
  return Detected({Of("home", "17", {Found(310, 370, 5, LookAt(320000, 601, 0.97))})});
}

void Archives() {
  const fs::path game = NewGame();
  SaveList(game, OnePlayer());
  const auto stills = OpenGameStills(Request(game));
  expect(stills.ok(), "A game's stills: " + Said(stills.status()));
  if (!stills.ok())
    return;
  expect(
      stills->list_name == "shifts-3" && stills->archive_name == kArchive && stills->archive_path == game / kArchive &&
          stills->route == "program_4k" && stills->generation == 3 && stills->archive_start_ms == 300000 &&
          stills->effective.players.size() == 1 && stills->notes.empty() && stills->game == game,
      "The list, its own archive by name, the archive's route and number, where it begins");
  same(
      StillsPrefix(game, *stills, kPlayer),
      "game-a-shifts-home-17-program_4k-3-stills",
      "a grid's name before its version");
  same(
      StillsPrefix(game / ".", *stills, {"away", "u1"}),
      "game-a-shifts-away-u1-program_4k-3-stills",
      "of a game named with a point at its end");
  same(StillsFileName("p-stills", 12), "p-stills-v12.png", "a grid's file name");
  // The name is a video's with the form `stills`, which no video has: no version of a video is taken for it.
  expect(
      HighestVersion(
          {"game-a-shifts-home-17-program_4k-3-v7.mp4",
           "game-a-shifts-home-17-program_4k-3-review-v9.mp4",
           "game-a-shifts-home-17-program_4k-3-stills-v2.png"},
          "game-a-shifts-home-17-program_4k-3-stills") == 2,
      "A grid's versions are its own");
  // An archive under the older pipeline's name, without the game's id before it: its route and its number
  // are read all the same, and the grid's name is the game's.
  {
    const fs::path older = NewGame();
    const char* const name = "program_4k_output-with-audio-3.mp4";
    fs::copy_file(older / kArchive, older / name);
    ShiftList list = OnePlayer();
    list.source.archive->name = name;
    SaveList(older, list);
    const auto named = OpenGameStills(Request(older));
    expect(named.ok(), "A game whose archive has the older name: " + Said(named.status()));
    if (named.ok()) {
      expect(
          named->archive_name == name && named->archive_path == older / name && named->route == "program_4k" &&
              named->generation == 3,
          "The older name's route and number: " + named->route + " " + std::to_string(named->generation));
      same(
          StillsPrefix(older, *named, kPlayer),
          "game-a-shifts-home-17-program_4k-3-stills",
          "a grid's name for an archive of the older name");
    }
  }
  // An archive whose name is no published archive's: the grid's name says `archive` where a route would stand.
  {
    const fs::path odd = NewGame();
    fs::copy_file(odd / kArchive, odd / "clip.mp4");
    ShiftList list = OnePlayer();
    list.source.archive->name = "clip.mp4";
    SaveList(odd, list);
    const auto named = OpenGameStills(Request(odd));
    expect(named.ok(), "A game whose archive has a name of its own: " + Said(named.status()));
    if (named.ok())
      same(
          StillsPrefix(odd, *named, kPlayer),
          "game-a-shifts-home-17-archive-stills",
          "a grid's name for an archive that is named as no run's");
  }
  // A game named by a point, from inside it, and by two from a directory of it: the directory's own name.
  {
    const fs::path here = fs::current_path();
    fs::current_path(game);
    same(StillsPrefix(".", *stills, kPlayer), "game-a-shifts-home-17-program_4k-3-stills", "a game named `.`");
    fs::create_directories(game / "shifts");
    fs::current_path(game / "shifts");
    same(StillsPrefix("..", *stills, kPlayer), "game-a-shifts-home-17-program_4k-3-stills", "a game named `..`");
    fs::current_path(here);
  }
  // A list or corrections that cannot be read: said by the reader, and nothing is opened.
  {
    const fs::path torn = NewGame();
    SaveList(torn, OnePlayer());
    Spit(torn / "_hockeymon" / "shifts" / "corrections.json", "not a document");
    const auto unread = OpenGameStills(Request(torn));
    expect(!unread.ok(), "Corrections that are no document are refused");
    Spit(torn / "_hockeymon" / "shifts" / "shifts-3.json", "not a list");
    const auto unlisted = OpenGameStills(Request(torn));
    expect(!unlisted.ok(), "A list that is no document is refused");
  }
  // An import's list that names an archive, and a detection's that names none: neither has an archive that was
  // scanned, and that is said before a file is looked for.
  {
    const std::string none =
        "NOT_FOUND: the list shifts-3 names no archive that was scanned: only a detection's list holds looks, and "
        "a still is cut out of the archive its list was scanned from";
    GameStills imported = *stills;
    imported.list.source.kind = "imported";
    same(Said(ReadGameStillArchive(imported).status()), none, "an import's list that names an archive");
    GameStills nameless = *stills;
    nameless.archive_name.clear();
    same(Said(ReadGameStillArchive(nameless).status()), none, "a detection's list without an archive's name");
  }
  // The index of the list's own archive, held to what the list knew.
  const auto index = ReadGameStillArchive(*stills);
  expect(
      index.ok() && index->width == 160 && index->height == 96 && index->video.samples() == 360,
      "The archive's index: " + Said(index.status()));
  if (!index.ok())
    return;
  expect(CheckStillArchive(stills->list, kArchive, *index).ok(), "The list's own archive shows its looks");
  // Another archive of the run: refused by both names.
  same(
      Said(CheckStillArchive(stills->list, "game-a-program_8k_output-with-audio-3.mp4", *index)),
      "FAILED_PRECONDITION: game-a-program_8k_output-with-audio-3.mp4 is not the archive the list's looks are of, "
      "which is game-a-program_4k_output-with-audio-3.mp4: a look names a sample of the archive that was scanned "
      "and its box is in that archive's pixels, so no other archive of the run can show it",
      "another archive of the run");
  // The same name, and another file: its bytes, its pictures, their size.
  const std::string another = std::string("FAILED_PRECONDITION: ") + kArchive + " has ";
  media::Mp4Index changed = *index;
  changed.file_size += 1;
  same(
      Said(CheckStillArchive(stills->list, kArchive, changed)),
      another + std::to_string(changed.file_size) + " bytes and had " + std::to_string(index->file_size) +
          " when the list was made: it is another file",
      "an archive of another size");
  changed = *index;
  changed.video.size.pop_back();
  same(
      Said(CheckStillArchive(stills->list, kArchive, changed)),
      another + "359 pictures and had 360 when the list was made: it is another file",
      "an archive of fewer pictures");
  changed = *index;
  changed.width = 320;
  same(
      Said(CheckStillArchive(stills->list, kArchive, changed)),
      another + "pictures of 320x96 and had 160x96 when the list was made: it is another file",
      "an archive of wider pictures");
  changed = *index;
  changed.height = 95;
  expect(
      absl::IsFailedPrecondition(CheckStillArchive(stills->list, kArchive, changed)), "An archive of lower pictures");
  // What a list did not record is not compared.
  ShiftList bare = stills->list;
  bare.source.archive->size.reset();
  bare.source.archive->frames.reset();
  bare.source.archive->width.reset();
  changed = *index;
  changed.file_size += 1;
  changed.video.size.pop_back();
  changed.width = 320;
  expect(CheckStillArchive(bare, kArchive, changed).ok(), "A list that recorded nothing of its archive but its name");
  // An import's list, and a list without an archive, have no looks to show.
  const std::string none =
      "FAILED_PRECONDITION: the list names no archive that was scanned: only a detection's list holds looks, and "
      "each is a sample and a box of the archive it was scanned from";
  ShiftList imported = stills->list;
  imported.source.kind = "imported";
  same(Said(CheckStillArchive(imported, kArchive, *index)), none, "an import's list");
  ShiftList without = stills->list;
  without.source.archive.reset();
  same(Said(CheckStillArchive(without, kArchive, *index)), none, "a list without an archive");

  // The pictures of the archive: a reader, where this build decodes the archive's codec in software, and the
  // refusal of a build that does not otherwise, in words that say where stills are made.
  const std::string where =
      ". Stills are cut out of published files: make them on a desktop that holds the game. list, correct and "
      "video work here";
  const auto unimplemented = [](const absl::Status& status, const std::string& part) {
    return Holds(status, absl::StatusCode::kUnimplemented, part);
  };
  const auto pictures = OpenStillPictures(game / kArchive, *index);
  if (media::KeyframeReader::DecodesInSoftware(index->codec)) {
    const auto gone = OpenStillPictures(game / "none.mp4", *index);
    expect(
        !gone.ok() && !absl::IsUnimplemented(gone.status()) &&
            gone.status().message().find("none.mp4") != std::string_view::npos,
        "An archive that is not there is said by its name: " + Said(gone.status()));
  }
  if (media::KeyframeReader::DecodesInSoftware(index->codec)) {
    expect(pictures.ok(), "This build decodes: " + Said(pictures.status()));
    expect(CheckStillDecoder().ok(), "And says so before anything is opened");
  } else {
    // The reader's own refusal, whose words its own test holds, between whose pictures they are and where
    // stills are made: the whole sentence.
    const auto reader = media::KeyframeReader::Open(game / kArchive, *index);
    const std::string reason(reader.status().message());
    const std::string ends = "): the key-frame reader decodes on the CPU";
    expect(
        unimplemented(reader.status(), "libavcodec here has no software decoder for H.264 (") &&
            reason.size() > ends.size() && reason.compare(reason.size() - ends.size(), ends.size(), ends) == 0,
        "The reader's refusal: " + Said(reader.status()));
    same(
        Said(pictures.status()),
        "UNIMPLEMENTED: this build cannot decode the archive's pictures: " + reason + where,
        "a build without a software decoder for the archive's codec");
    std::cout << "NOTE: this build decodes no H.264 in software: the archive's pictures are refused by name\n";
  }
  // Before anything is opened: refused where the build decodes neither codec.
  const bool either = media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kH264) ||
      media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kHevc);
  const absl::Status decoder = CheckStillDecoder();
  expect(decoder.ok() == either, "Whether this build decodes at all: " + Said(decoder));
#ifdef HSTREAM_TEST_NO_SOFTWARE_DECODER
  // This program is the one that stands in for a build without a software decoder: it has to be one.
  expect(!either, "The stand-in for a build without a software decoder decodes");
#endif
  if (!either) {
    // The whole sentence: the decoders libavcodec has for the two codecs, which all decode on hardware, by name,
    // or that it has none at all.
    std::string h264, hevc;
    media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kH264, &h264);
    media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kHevc, &hevc);
    const std::string others = h264.empty() ? hevc : hevc.empty() ? h264 : h264 + ", " + hevc;
    same(
        Said(decoder),
        "UNIMPLEMENTED: this build cannot decode an archive's pictures: libavcodec here has no software decoder "
        "for H.264 or for HEVC (" +
            (others.empty() ? std::string("it has no decoder for either at all")
                            : "it has " + others + ", which decode on hardware") +
            ")" + where,
        "the refusal before anything is opened");
  }
#ifdef HSTREAM_TEST_NO_SOFTWARE_DECODER
  // And in this program, whose libavcodec lists no decoder, both sentences to the letter.
  same(
      Said(decoder),
      "UNIMPLEMENTED: this build cannot decode an archive's pictures: libavcodec here has no software decoder for "
      "H.264 or for HEVC (it has no decoder for either at all)" +
          where,
      "the refusal before anything is opened, where libavcodec lists no decoder");
  same(
      Said(pictures.status()),
      "UNIMPLEMENTED: this build cannot decode the archive's pictures: libavcodec here has no software decoder for "
      "H.264 (it has no decoder for it at all): the key-frame reader decodes on the CPU" +
          where,
      "the refusal of the archive's pictures, where libavcodec lists no decoder");
#endif

  // The game's archive as the list does not know it: gone, and another file of its name.
  const fs::path elsewhere = NewGame();
  SaveList(elsewhere, OnePlayer());
  const auto there = OpenGameStills(Request(elsewhere));
  std::ofstream(elsewhere / kArchive, std::ios::binary | std::ios::app) << "more";
  expect(
      Holds(
          ReadGameStillArchive(*there).status(),
          absl::StatusCode::kFailedPrecondition,
          "when the list was made: it is another file"),
      "An archive that grew since the list was made: " + Said(ReadGameStillArchive(*there).status()));
  fs::remove(elsewhere / kArchive);
  expect(
      Holds(
          ReadGameStillArchive(*there).status(), absl::StatusCode::kNotFound, std::string(kArchive) + " is not there"),
      "An archive that is gone: " + Said(ReadGameStillArchive(*there).status()));
  // A game whose list is an import's: the list opens, and no archive is read for it.
  const fs::path imports = NewGame();
  ShiftList of_import = OnePlayer();
  of_import.source = Source();
  of_import.source.kind = "imported";
  of_import.source.format = "table";
  of_import.source.sha256 = std::string(64, 'a');
  of_import.players[0].shifts[0] = Found(310, 370, 0);
  of_import.players[0].shifts[0].inferred = false;
  SaveList(imports, of_import, "imported-first");
  const auto imported_stills = OpenGameStills(Request(imports));
  expect(
      imported_stills.ok() && imported_stills->archive_name.empty() && imported_stills->route.empty(),
      "An import's list names no archive: " + Said(imported_stills.status()));
  if (imported_stills.ok()) {
    same(
        Said(ReadGameStillArchive(*imported_stills).status()),
        "NOT_FOUND: the list imported-first names no archive that was scanned: only a detection's list holds looks, "
        "and a still is cut out of the archive its list was scanned from",
        "the archive of an import's list");
    same(
        StillsPrefix(imports, *imported_stills, kPlayer),
        "game-a-shifts-home-17-archive-stills",
        "a grid of a list without an archive");
  }
  // A game without the list that was asked for, and a game directory whose name gives a file no name.
  GameStillsRequest other_run = Request(game);
  other_run.run = 4;
  expect(
      absl::IsNotFound(OpenGameStills(other_run).status()),
      "A run the game has no list of: " + Said(OpenGameStills(other_run).status()));
  other_run.run.reset();
  other_run.list = "shifts-3";
  expect(OpenGameStills(other_run).ok(), "A list by its name");
  const fs::path nameless = NewGame("+++");
  same(StillsPrefix(nameless, *stills, kPlayer), "", "a game directory without a letter or a digit");
  // An archive whose name is no published archive's: the route a video's name has for it.
  GameStills odd = *stills;
  odd.route.clear();
  odd.generation = 0;
  same(StillsPrefix(game, odd, kPlayer), "game-a-shifts-home-17-archive-stills", "an archive of no route");
  // Corrections made on another clock are not applied: the list is not shown.
  const fs::path clocks = NewGame();
  ShiftList timed = OnePlayer();
  timed.clock.first_chapters = {"GX010001.MP4", "GX010002.MP4"};
  SaveList(clocks, timed);
  const auto corrected = [&](const std::string& text) {
    auto lock = ShiftLock::Take(clocks, Waiting());
    expect(lock.ok() && (*lock)->Save("corrections.json", text).ok(), "The made-up corrections are saved");
  };
  corrected(
      "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"clock\": {\"first_chapters\": "
      "[\"GX019999.MP4\", \"GX010002.MP4\"]}, \"statements\": []}\n");
  expect(
      absl::IsFailedPrecondition(OpenGameStills(Request(clocks)).status()),
      "Corrections of another clock: " + Said(OpenGameStills(Request(clocks)).status()));
  // And corrections that state nothing of their clock are applied, which is said.
  corrected(
      "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 2, \"clock\": {}, \"statements\": [{\"action\": 1, "
      "\"kind\": \"off\", \"scope\": \"shift\", \"side\": \"home\", \"number\": \"17\", \"start_ms\": 310000, "
      "\"end_ms\": 370000, \"created_utc\": \"2026-12-29T18:04:11Z\"}]}\n");
  const auto trusted = OpenGameStills(Request(clocks));
  expect(
      trusted.ok() && trusted->notes.size() == 1 && trusted->corrections.statements.size() == 1,
      "Corrections without a clock: " + Said(trusted.status()));
  if (trusted.ok()) {
    same(
        trusted->notes[0],
        "the game's corrections and the list shifts-3 state nothing of their clocks that can be compared: that they "
        "are on one clock is taken on trust",
        "what is taken on trust");
    expect(trusted->effective.players[0].shifts[0].state == ShiftState::kDropped, "The corrections are applied");
  }
}

constexpr char kOwner[] =
    "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
    "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
    "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n";

void Published() {
  const fs::path game = NewGame();
  SaveList(game, OnePlayer());
  const fs::path grids = game / "shifts", state = game / "_hockeymon";
  const std::string prefix = "game-a-shifts-home-17-program_4k-3-stills";
  const std::string png = "\x89PNG made-up bytes";
  StillsPublication how;
  // The first grid is version 1, the next the next; what stands in the directory under other names does not
  // count, and nothing is left where it was staged.
  auto written = PublishGameStills(game, prefix, png, how);
  expect(written.ok() && *written == grids / (prefix + "-v1.png"), "The first grid: " + Said(written.status()));
  same(Slurp(grids / (prefix + "-v1.png")), png, "the grid's bytes");
  Spit(grids / "game-a-shifts-home-17-program_4k-3-v7.mp4", "a video");
  Spit(grids / "game-a-shifts-home-18-program_4k-3-stills-v5.png", "another player's grid");
  written = PublishGameStills(game, prefix, png + "2", how);
  expect(written.ok() && written->filename() == prefix + "-v2.png", "The second grid: " + Said(written.status()));
  same(Slurp(grids / (prefix + "-v1.png")), png, "the first grid stays as it was");
  same(Tree(state / "shifts" / "work"), "", "nothing is left where the grid was staged");
  // A version that is taken, by whatever: the one after it.
  Spit(grids / (prefix + "-v3.png.part"), "somebody's");
  fs::create_directory(grids / (prefix + "-v4.png"));
  written = PublishGameStills(game, prefix, png, how);
  expect(
      written.ok() && written->filename() == prefix + "-v5.png",
      "A grid after names that are taken: " + Said(written.status()));
  // A name that appears between the look at the directory and the link is passed over, and not replaced.
  // While the grid waits for its name it is staged under the game's private state: it is the one file of
  // `work/` there, whole, and the directory of the players' files holds what it held before.
  std::vector<std::string> tried, staged;
  std::string held = Tree(grids);
  how.before_publish = [&](const std::string& name) {
    tried.push_back(name);
    staged.push_back(
        "work holds [" + Tree(state / "shifts" / "work") + "], which is [" +
        Slurp(state / "shifts" / "work" / "stills.png") + "]; shifts " +
        (Tree(grids) == held ? "is as it was" : "holds [" + Tree(grids) + "]"));
    if (tried.size() == 1) {
      Spit(grids / name, "a grid that came first");
      held = Tree(grids);
    }
  };
  written = PublishGameStills(game, prefix, png, how);
  expect(
      written.ok() && written->filename() == prefix + "-v7.png" &&
          tried == std::vector<std::string>({prefix + "-v6.png", prefix + "-v7.png"}),
      "A name that was taken meanwhile: " + Said(written.status()));
  same(Slurp(grids / (prefix + "-v6.png")), "a grid that came first", "the grid that came first is not replaced");
  const std::string under_work = "work holds [stills.png], which is [" + png + "]; shifts is as it was";
  same(
      staged.size() == 2 ? staged[0] + "\n" + staged[1] : std::to_string(staged.size()) + " names were tried",
      under_work + "\n" + under_work,
      "where a grid is staged before each name it tries");
  same(Tree(state / "shifts" / "work"), "", "and it has left there when it has its name");
  how.before_publish = nullptr;
  // A file that a command that died left where a grid is staged goes with the next one.
  Spit(state / "shifts" / "work" / "stills.png", "left by a command that died");
  written = PublishGameStills(game, prefix, png, how);
  expect(
      written.ok() && written->filename() == prefix + "-v8.png",
      "After a command that died: " + Said(written.status()));
  same(Slurp(*written), png, "its own bytes, not the dead command's");

  // A stop: nothing is written, and nothing is left.
  const std::string before = Tree(game);
  how.waiting.cancelled = [] { return true; };
  written = PublishGameStills(game, prefix, png, how);
  same(Said(written.status()), "CANCELLED: stopped before the grid was written", "a stop before the grid has its name");
  same(Tree(game), before, "a stopped grid leaves the game as it was");
  how.waiting.cancelled = nullptr;

  // An operation owns the game: nothing is written, and the owner's record is said.
  Spit(state / "game-operation.yaml", kOwner);
  written = PublishGameStills(game, prefix, png, how);
  expect(
      Holds(written.status(), absl::StatusCode::kAborted, "an operation owns this game: pipeline made-up-run"),
      "A game an operation owns: " + Said(written.status()));
  // The owner is looked for before the shift lock is asked for, and again under it.
  const int lock = ::open((state / "shifts" / ".lock").c_str(), O_RDWR);
  expect(lock >= 0 && ::flock(lock, LOCK_EX) == 0, "The shift lock is held");
  how.waiting.wait = false;
  written = PublishGameStills(game, prefix, png, how);
  expect(
      Holds(written.status(), absl::StatusCode::kAborted, "an operation owns this game"),
      "An owner and a held lock: " + Said(written.status()));
  fs::remove(state / "game-operation.yaml");
  // The lock alone, without waiting: try again later.
  written = PublishGameStills(game, prefix, png, how);
  expect(
      absl::IsAborted(written.status()) && !Holds(written.status(), absl::StatusCode::kAborted, "owns"),
      "A held lock, without waiting: " + Said(written.status()));
  // Waiting for it: an owner that came during the wait is found under the lock.
  how.waiting.wait = true;
  bool came = false;
  how.waiting.told = [&] {
    if (!came) {
      Spit(state / "game-operation.yaml", kOwner);
      ::flock(lock, LOCK_UN);
    }
    came = true;
  };
  written = PublishGameStills(game, prefix, png, how);
  expect(
      came && Holds(written.status(), absl::StatusCode::kAborted, "an operation owns this game"),
      "An owner that came during the wait for the lock: " + Said(written.status()));
  ::close(lock);
  fs::remove(state / "game-operation.yaml");
  how.waiting.told = nullptr;
  same(Tree(game), before, "what was refused left the game as it was");

  // GAME/shifts as a symbolic link, and as a file: refused by name, nothing written through it.
  const fs::path linked = NewGame();
  SaveList(linked, OnePlayer());
  const fs::path elsewhere = linked.parent_path() / "elsewhere";
  fs::create_directory(elsewhere);
  fs::create_directory_symlink(elsewhere, linked / "shifts");
  written = PublishGameStills(linked, prefix, png, how);
  same(
      Said(written.status()),
      "FAILED_PRECONDITION: " + (linked / "shifts").string() +
          " is a symbolic link or no directory: a grid of stills is written into a directory of the game itself",
      "a shifts that is a symbolic link");
  expect(fs::is_empty(elsewhere), "Nothing is written through the link");
  same(Tree(linked / "_hockeymon" / "shifts" / "work"), "", "and nothing is left staged");
  fs::remove(linked / "shifts");
  Spit(linked / "shifts", "a file");
  expect(absl::IsFailedPrecondition(PublishGameStills(linked, prefix, png, how).status()), "A shifts that is a file");
  // A game without private state: the first grid makes it, as the first document would.
  const fs::path fresh = NewGame();
  written = PublishGameStills(fresh, prefix, png, how);
  expect(
      written.ok() && fs::is_regular_file(fresh / "shifts" / (prefix + "-v1.png")),
      "A game without private state: " + Said(written.status()));
  same(Tree(fresh / "_hockeymon" / "shifts"), ".lock work", "what the first grid makes of the private state");
  // The grid is a file of the mode a new file of this user gets.
  const mode_t mask = ::umask(0);
  ::umask(mask);
  expect(
      (fs::status(*written).permissions() & fs::perms::all) == static_cast<fs::perms>(0666 & ~mask),
      "The grid has a new file's mode");
}

void Outputs() {
  const fs::path game = NewGame();
  const fs::path grids = game / "shifts";
  fs::create_directories(grids);
  fs::create_directories(game / "_hockeymon" / "shifts");
  const fs::path outside = game.parent_path() / "outside";
  fs::create_directory(outside);
  const auto check = [&](const fs::path& file) { return Said(CheckStillsOutput(game, file)); };
  same(check(outside / "grid.png"), "OK", "a picture outside the game");
  same(check(grids / "grid.png"), "OK", "one under the game's shifts");
  same(check(game / "grid.png"), "OK", "one in the game directory");
  same(check(outside / "grid.PNG"), "OK", "an ending in capital letters");
  // A name that is no picture's.
  for (const char* name : {"grid", "grid.jpg", "grid.png.txt", ".png", "grid.pngx"})
    same(
        check(outside / name),
        "INVALID_ARGUMENT: " + (outside / name).string() + " does not end in .png: a grid of stills is a PNG picture",
        std::string("a name that is no PNG's: ") + name);
  // A directory that is not there.
  same(
      check(outside / "none" / "grid.png"),
      "NOT_FOUND: " + (outside / "none" / "grid.png").string() + " cannot be written: " + (outside / "none").string() +
          " is not a directory",
      "a directory that is not there");
  // The game's private state, at any depth and however it is named.
  const std::string kept =
      " lies in the game's private state, which holds what the game keeps: a grid of stills goes under " +
      grids.string() + ", which is where it is written without --out, or outside the game";
  for (const fs::path& file :
       {game / "_hockeymon" / "grid.png",
        game / "_hockeymon" / "shifts" / "grid.png",
        game / "shifts" / ".." / "_hockeymon" / "shifts" / "grid.png"})
    same(check(file), "INVALID_ARGUMENT: " + file.string() + kept, "a picture in the game's private state");
  fs::create_directory_symlink(game / "_hockeymon" / "shifts", outside / "link");
  same(
      check(outside / "link" / "grid.png"),
      "INVALID_ARGUMENT: " + (outside / "link" / "grid.png").string() + kept,
      "a link into the private state");
  // A directory whose name begins as the private state's is none of it.
  fs::create_directory(game / "_hockeymon2");
  same(check(game / "_hockeymon2" / "grid.png"), "OK", "a directory that is named nearly as the private state");
  // A game whose private state is itself a link to a directory elsewhere: what lies in that directory lies in
  // the game's private state, whether the link names it or the directory's own path does.
  const fs::path linked = NewGame();
  const fs::path led_to = linked.parent_path() / "state-elsewhere";
  fs::create_directories(led_to / "shifts");
  fs::create_directory_symlink(led_to, linked / "_hockeymon");
  const std::string kept_there =
      " lies in the game's private state, which holds what the game keeps: a grid of stills goes under " +
      (linked / "shifts").string() + ", which is where it is written without --out, or outside the game";
  for (const fs::path& file :
       {linked / "_hockeymon" / "grid.png",
        linked / "_hockeymon" / "shifts" / "grid.png",
        led_to / "grid.png",
        led_to / "shifts" / "grid.png"})
    same(
        Said(CheckStillsOutput(linked, file)),
        "INVALID_ARGUMENT: " + file.string() + kept_there,
        "a picture in a private state that is a link");
  same(Said(CheckStillsOutput(linked, linked / "grid.png")), "OK", "a picture in the game whose state is a link");
  same(
      Said(CheckStillsOutput(linked, linked.parent_path() / "grid.png")),
      "OK",
      "a picture beside the directory that link leads to");
  // The stem of a video beside it, by each ending another program's cleaning takes for a video's, in small and
  // in capital letters.
  for (const char* video : {"clip.mp4", "clip.mkv", "clip.m4v", "clip.mov", "clip.avi", "clip.MP4", "clip.Mov"}) {
    Spit(outside / video, "a video");
    same(
        check(outside / "clip.png"),
        "INVALID_ARGUMENT: " + (outside / "clip.png").string() + " has the name of the video " + video +
            " beside it but for its ending, and a picture that is named as a video is removed when another program "
            "cleans the game directory of extracted frames: give the grid another name",
        std::string("the stem of ") + video);
    fs::remove(outside / video);
  }
  // What is no video beside it, and a video of another stem, are nothing.
  for (const char* other :
       {"clip.json",
        "clip.mp4.hstream-shift-video.json",
        "clip.png",
        "clip",
        "clip2.mp4",
        "cli.mp4",
        "clip.mp4x",
        "clip.mp3"}) {
    Spit(outside / other, "a file");
    same(check(outside / "clip.png"), "OK", std::string("beside ") + other);
    fs::remove(outside / other);
  }
  // A name of two points: its stem is what stands before the last.
  Spit(outside / "a.b.mp4", "a video");
  expect(absl::IsInvalidArgument(CheckStillsOutput(game, outside / "a.b.png")), "A stem with a point in it");
  same(check(outside / "a.png"), "OK", "the part before the first point is no stem");
  // A name in the directory the command stands in.
  const fs::path here = fs::current_path();
  fs::current_path(outside);
  same(Said(CheckStillsOutput(game, "grid.png")), "OK", "a name without a directory");
  expect(
      absl::IsInvalidArgument(CheckStillsOutput(game, "a.b.png")),
      "A name without a directory, beside a video of its stem");
  fs::current_path(here);
  // A player video's own name: what `video` writes under GAME/shifts.
  Spit(grids / "game-a-shifts-home-17-program_4k-3-v1.mp4", "a video");
  expect(
      absl::IsInvalidArgument(CheckStillsOutput(game, grids / "game-a-shifts-home-17-program_4k-3-v1.png")),
      "The stem of a player's video");
  same(
      check(grids / "game-a-shifts-home-17-program_4k-3-stills-v1.png"),
      "OK",
      "a grid's own name beside the player's video");
}

} // namespace

int main() {
  // A step that does not end ends the test.
  ::alarm(120);
  // The archives here are written by hand, and their parameter sets make libavcodec talk when a reader is
  // opened on one.
  av_log_set_level(AV_LOG_FATAL);
  WhichLook();
  Places();
  Imports();
  Regions();
  Crops();
  KeyPictures();
  Grids();
  Archives();
  Published();
  Outputs();
  if (ok)
    std::cout << "shift_stills_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
