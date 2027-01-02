// What a person's one command says of a game's shifts: how a number and a time become a span of game time,
// through a video's sidecar and through the list; the statements each verb appends; what a list then shows;
// and that undoing brings the list back and redoing brings the correction back. Every player, number and
// time is made up.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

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

constexpr CorrectionSettings kCorrect{0.5, 6000};
constexpr char kStamp[] = "2026-12-29T18:04:11Z";
constexpr char kReviewFile[] = "game-a-shifts-home-17-program_4k-3-review-v1.mp4";
VideoSettings Video() {
  VideoSettings settings;
  settings.trim_to_play = true;
  settings.lead_in_ms = 3000;
  settings.tail_ms = 5000;
  settings.maximum_stoppage_ms = 60000;
  settings.merge_gap_ms = 30000;
  settings.include_inferred = false;
  settings.minimum_confidence = 0.5;
  settings.routes = {"program_4k"};
  return settings;
}

Shift Found(int64_t start_s, int64_t end_s, double confidence = 1, bool inferred = false) {
  Shift shift;
  shift.start_ms = start_s * 1000;
  shift.end_ms = end_s * 1000;
  shift.confidence = confidence;
  shift.inferred = inferred;
  return shift;
}
Candidate Maybe(int64_t start_s, int64_t end_s, double confidence) {
  Candidate candidate;
  candidate.start_ms = start_s * 1000;
  candidate.end_ms = end_s * 1000;
  candidate.confidence = confidence;
  candidate.decoder = "presence";
  return candidate;
}

// A list that names its archive, which begins five minutes into the game: home:17 with three shifts and two
// candidates, home:71 with one shift, away:9 with one, and home:22, whose one shift no video would hold.
constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
ShiftList List() {
  ShiftList list;
  list.source.kind = "detected";
  list.source.archive.emplace();
  list.source.archive->name = kArchive;
  list.bounds = "stay";
  list.clock.origin_ns = 300'000'000'000;
  list.clock.origin_source = "launch.start-time-ns";
  Player player;
  player.side = "home";
  player.number = "17";
  player.shifts = {Found(400, 460, 0.93), Found(500, 560, 0.41), Found(700, 760, 0.7)};
  player.candidates = {Maybe(600, 640, 0.38), Maybe(800, 830, 0.2)};
  list.players.push_back(player);
  player = Player{};
  player.side = "home";
  player.number = "71";
  player.shifts = {Found(900, 960)};
  list.players.push_back(player);
  player.number = "22";
  player.shifts = {Found(1000, 1060, 0.9, true)};
  list.players.push_back(player);
  player.side = "away";
  player.number = "9";
  player.shifts = {Found(400, 470)};
  list.players.push_back(player);
  return list;
}

VideoClip Row(int64_t number, int64_t start_s, int64_t end_s) {
  VideoClip row;
  row.shift = number;
  row.stay_start_ms = start_s * 1000;
  row.stay_end_ms = end_s * 1000;
  return row;
}

// A review file of home:17: shifts 2 and 3 and candidate c1, in two ranges: game time 495 to 565 s at the
// video's start, and 595 to 765 s from 70 s on.
PublishedVideo ReviewFile() {
  PublishedVideo video;
  video.file_name = kReviewFile;
  video.present = true;
  video.sidecar.side = "home";
  video.sidecar.number = "17";
  video.sidecar.form = "review";
  video.sidecar.created_utc = "2026-12-29T19:30:02Z";
  video.sidecar.duration_ms = 240000;
  video.sidecar.ranges = {{495000, 565000, 0}, {595000, 765000, 70000}};
  video.sidecar.clips = {Row(2, 500, 560), Row(3, 700, 760)};
  video.sidecar.candidates = {Row(1, 600, 640)};
  return video;
}

struct Game {
  ShiftList list = List();
  Corrections corrections;
  EffectiveList effective;
  std::vector<PublishedVideo> videos;
  VideoSettings video = Video();
  CorrectionContext context;
  Game() {
    Refresh();
  }
  // The context points into the game, so a game is not copied: it is begun again where it stands.
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;
  void Reset() {
    list = List();
    corrections = Corrections{};
    videos.clear();
    Refresh();
  }
  void Refresh() {
    effective = EffectiveShifts(list, corrections, kCorrect);
    context.list = &list;
    context.list_name = "shifts-3";
    context.effective = &effective;
    context.videos = &videos;
    context.video = &video;
  }
};

CorrectionRequest Through(const PublishedVideo* video, CorrectionVerb verb, const std::string& handle) {
  CorrectionRequest request;
  request.video = video;
  request.verb = verb;
  if (const auto parsed = ParseShiftHandle(handle))
    request.handle = *parsed;
  request.created_utc = kStamp;
  return request;
}
CorrectionRequest Of(const std::string& player, CorrectionVerb verb, const std::string& handle = "") {
  CorrectionRequest request = Through(nullptr, verb, handle);
  request.player = *ParsePlayerKey(player);
  return request;
}

// The statements of a plan on one line: `off-shift home:17 500-560, on home:71 500-560`, in seconds.
std::string Statements(const std::vector<Statement>& statements) {
  std::string text;
  for (const Statement& statement : statements)
    text += (text.empty() ? "" : ", ") +
        std::string(
                statement.kind == StatementKind::kOn            ? "on"
                    : statement.kind == StatementKind::kOffSpan ? "off-span"
                                                                : "off-shift") +
        " " + statement.side + ":" + statement.number + " " + std::to_string(statement.start_ms / 1000) + "-" +
        std::to_string(statement.end_ms / 1000);
  return text;
}
std::string Players(const std::vector<PlayerKey>& players) {
  std::string text;
  for (const PlayerKey& player : players)
    text += (text.empty() ? "" : " ") + player.side + ":" + player.number;
  return text;
}

// What a plan is: its statements, whom they speak of, and what the command says; or what refuses it.
std::string Planned(const CorrectionRequest& request, const Game& game) {
  const auto plan = PlanCorrection(request, game.context);
  if (!plan.ok())
    return Said(plan.status());
  for (const Statement& statement : plan->statements)
    expect(statement.created_utc == kStamp, "Each statement has the command's time");
  return Statements(plan->statements) + " | " + Players(plan->players) + " | " + plan->said;
}

void Handles() {
  const auto shift = ParseShiftHandle("5");
  expect(shift && !shift->candidate && shift->number == 5, "5 is shift 5");
  const auto candidate = ParseShiftHandle("c3");
  expect(candidate && candidate->candidate && candidate->number == 3, "c3 is candidate 3");
  expect(ParseShiftHandle("999999")->number == 999999 && ParseShiftHandle("c999999")->number == 999999, "Six digits");
  expect(ParseShiftHandle("05")->number == 5, "A zero before a number");
  for (const std::string text :
       {"",
        "c",
        "0",
        "c0",
        "00",
        "-1",
        "+1",
        "1234567",
        "c1234567",
        "5c",
        "C3",
        "cc3",
        "1.5",
        " 5",
        "5 ",
        "five",
        "c-3",
        "3c3"})
    expect(!ParseShiftHandle(text), "[" + text + "] names no shift and no candidate");

  const auto span = ParseTimeSpan("00:01:00-00:01:30");
  expect(span && span->start_ms == 60000 && span->end_ms == 90000, "A span of two times");
  expect(ParseTimeSpan("10-20")->end_ms == 20000 && ParseTimeSpan("1:00.5-1:01")->start_ms == 60500, "Two more");
  expect(ParseTimeSpan("0-0.001")->end_ms == 1, "The shortest span");
  for (const std::string text :
       {"",
        "10",
        "10-",
        "-10",
        "-",
        "20-10",
        "10-10",
        "10-20-30",
        "a-b",
        "10 - 20",
        "10-20 ",
        "10--20",
        "1:60-2:00",
        "10–20"})
    expect(!ParseTimeSpan(text), "[" + text + "] is no span");

  Statement statement;
  statement.side = "home";
  statement.number = "71";
  statement.start_ms = 2817000;
  statement.end_ms = 2889000;
  same(DescribeStatement(statement), "home:71 on the ice from 00:46:57.000 to 00:48:09.000", "an on, described");
  statement.kind = StatementKind::kOffSpan;
  same(DescribeStatement(statement), "home:71 not on the ice from 00:46:57.000 to 00:48:09.000", "an off of a span");
  statement.kind = StatementKind::kOffShift;
  same(
      DescribeStatement(statement),
      "home:71: the shift found from 00:46:57.000 to 00:48:09.000 is not his",
      "an off of a shift");
}

void ThroughAVideo() {
  Game game;
  const PublishedVideo review = ReviewFile();
  const std::string shift2 = std::string("shift 2 of ") + kReviewFile +
      ": home:17 from 00:08:20.000 to 00:09:20.000 of the game, 60.000 s, confidence 0.41: ";
  same(
      Planned(Through(&review, CorrectionVerb::kConfirm, "2"), game),
      "on home:17 500-560 | home:17 | " + shift2 + "confirmed",
      "it is him: on over shift 2 of that file");
  same(
      Planned(Through(&review, CorrectionVerb::kDrop, "2"), game),
      "off-shift home:17 500-560 | home:17 | " + shift2 + "dropped",
      "it is not him: off, scope shift");
  CorrectionRequest give = Through(&review, CorrectionVerb::kGive, "2");
  give.other = {"home", "71"};
  same(
      Planned(give, game),
      "off-shift home:17 500-560, on home:71 500-560 | home:17 home:71 | " + shift2 + "given to home:71",
      "it is 71: off for 17, on for 71");
  // The player a video is of is the video's, whoever else the request names.
  CorrectionRequest named = Through(&review, CorrectionVerb::kConfirm, "3");
  named.player = {"away", "9"};
  expect(Planned(named, game).find("on home:17 700-760 | home:17 | shift 3 of ") == 0, "The player is the video's");
  // A candidate: taken with an on, refused with an off over its time, which is no shift's.
  const std::string candidate = std::string("candidate c1 of ") + kReviewFile +
      ": home:17 from 00:10:00.000 to 00:10:40.000 of the game, 40.000 s, confidence 0.38: ";
  same(
      Planned(Through(&review, CorrectionVerb::kConfirm, "c1"), game),
      "on home:17 600-640 | home:17 | " + candidate + "confirmed",
      "a candidate taken");
  same(
      Planned(Through(&review, CorrectionVerb::kDrop, "c1"), game),
      "off-span home:17 600-640 | home:17 | " + candidate + "not his",
      "a candidate refused");
  give = Through(&review, CorrectionVerb::kGive, "c1");
  give.other = {"away", "9"};
  same(
      Planned(give, game),
      "off-span home:17 600-640, on away:9 600-640 | home:17 away:9 | " + candidate + "given to away:9",
      "a candidate given to another player");
  // A shift cannot be given to the player who has it.
  give.other = {"home", "17"};
  same(
      Planned(give, game),
      "INVALID_ARGUMENT: home:17 is the player the candidate c1 is of already",
      "a candidate given to its own player");
  give = Through(&review, CorrectionVerb::kGive, "2");
  give.other = {"home", "17"};
  same(Planned(give, game), "INVALID_ARGUMENT: home:17 is the player the shift 2 is of already", "and a shift");
  // What the video does not hold, with what it holds.
  same(
      Planned(Through(&review, CorrectionVerb::kDrop, "5"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no shift 5: it holds shifts 2 and 3",
      "a shift the video does not hold");
  same(
      Planned(Through(&review, CorrectionVerb::kDrop, "1"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no shift 1: it holds shifts 2 and 3",
      "a shift of the list that the video leaves out");
  same(
      Planned(Through(&review, CorrectionVerb::kConfirm, "c2"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no candidate c2: it holds candidate c1",
      "a candidate the video does not hold");
  PublishedVideo copy = review;
  copy.sidecar.candidates.clear();
  copy.sidecar.clips = {Row(1, 400, 460), Row(2, 500, 560), Row(3, 700, 760)};
  same(
      Planned(Through(&copy, CorrectionVerb::kConfirm, "c1"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no candidate c1: it holds no candidate",
      "a candidate asked of a video without candidates");
  same(
      Planned(Through(&copy, CorrectionVerb::kDrop, "4"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no shift 4: it holds shifts 1, 2 and 3",
      "three shifts, said with a comma and an and");
  copy.sidecar.clips = {Row(2, 500, 560)};
  same(
      Planned(Through(&copy, CorrectionVerb::kDrop, "4"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no shift 4: it holds shift 2",
      "one shift");
  copy.sidecar.clips.clear();
  same(
      Planned(Through(&copy, CorrectionVerb::kDrop, "4"), game),
      std::string("INVALID_ARGUMENT: ") + kReviewFile + " holds no shift 4: it holds no shift",
      "no shift at all");

  // The span is the one the person looked at, whatever the list holds now: a later detection found the shift
  // two seconds longer, and the statement still says what the video showed. The list has no shift of exactly
  // that span any more, so no confidence is said.
  game.list.players[0].shifts[1] = Found(498, 560, 0.5);
  game.Refresh();
  same(
      Planned(Through(&review, CorrectionVerb::kDrop, "2"), game),
      std::string("off-shift home:17 500-560 | home:17 | shift 2 of ") + kReviewFile +
          ": home:17 from 00:08:20.000 to 00:09:20.000 of the game, 60.000 s: dropped",
      "a number taken through the video after the list changed");

  // Times with a video are positions in it: 5 s into the first range is game time 500 s; 80 s is 10 s into
  // the second range, game time 605 s.
  game.Reset();
  CorrectionRequest on = Through(&review, CorrectionVerb::kOn, "");
  on.typed = {5000, 20000};
  same(
      Planned(on, game),
      "on home:17 500-515 | home:17 | home:17 on the ice from 00:08:20.000 to 00:08:35.000 of the game, 15.000 s",
      "a span typed as positions in the first range");
  CorrectionRequest off = Through(&review, CorrectionVerb::kOff, "");
  off.typed = {80000, 90000};
  same(
      Planned(off, game),
      "off-span home:17 605-615 | home:17 | home:17 not on the ice from 00:10:05.000 to 00:10:15.000 of the game, "
      "10.000 s",
      "a span typed as positions in the second range");
  // A span may begin with its range and end with it.
  off.typed = {0, 70000};
  expect(Planned(off, game).find("off-span home:17 495-565 |") == 0, "The whole first range");
  off.typed = {70000, 240000};
  expect(Planned(off, game).find("off-span home:17 595-765 |") == 0, "The whole second range");
  // Both ends have to lie in one range: the video shows other time between two.
  off.typed = {60000, 70001};
  same(
      Planned(off, game),
      std::string("INVALID_ARGUMENT: 00:01:00.000 and 00:01:10.001 lie in two ranges of ") + kReviewFile +
          ", which shows other time between them: say a span inside one range, 00:00:00.000 to 00:01:10.000, or "
          "give game time with --clock game",
      "a span over a join");
  off.typed = {240000, 250000};
  same(
      Planned(off, game),
      std::string("INVALID_ARGUMENT: 00:04:00.000 is no position in ") + kReviewFile + ", which is 00:04:00.000 long",
      "a position past the video's end");
  off.typed = {239999, 240001};
  expect(Planned(off, game).find("lie in two ranges") != std::string::npos, "An end past the video's end");
  // With --clock game the two times are game time, also with a video.
  off.typed = {600000, 610000};
  off.game_clock = true;
  expect(Planned(off, game).find("off-span home:17 600-610 |") == 0, "Game time with a video");
}

void ThroughTheList() {
  Game game;
  const std::string shift2 =
      "shift 2 of home:17 in the list shifts-3: from 00:08:20.000 to 00:09:20.000 of the game, 60.000 s, confidence "
      "0.41: ";
  same(
      Planned(Of("home:17", CorrectionVerb::kConfirm, "2"), game),
      "on home:17 500-560 | home:17 | " + shift2 + "confirmed",
      "shift 2 of the list as it stands");
  same(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game),
      "off-shift home:17 500-560 | home:17 | " + shift2 + "dropped",
      "dropped through the list");
  same(
      Planned(Of("home:17", CorrectionVerb::kConfirm, "c2"), game),
      "on home:17 800-830 | home:17 | candidate c2 of home:17 in the list shifts-3: from 00:13:20.000 to 00:13:50.000 "
      "of the game, 30.000 s, confidence 0.20: confirmed",
      "candidate 2 of the list");
  // What the list does not hold.
  same(
      Planned(Of("home:17", CorrectionVerb::kDrop, "4"), game),
      "INVALID_ARGUMENT: home:17 has no shift 4 in the list shifts-3: he has 3 shifts",
      "a shift past the player's last");
  same(
      Planned(Of("home:71", CorrectionVerb::kDrop, "2"), game),
      "INVALID_ARGUMENT: home:71 has no shift 2 in the list shifts-3: he has 1 shift",
      "said of one shift");
  same(
      Planned(Of("home:17", CorrectionVerb::kDrop, "c3"), game),
      "INVALID_ARGUMENT: home:17 has no candidate c3 in the list shifts-3: he has 2 candidates",
      "a candidate past the last");
  same(
      Planned(Of("home:71", CorrectionVerb::kConfirm, "c1"), game),
      "INVALID_ARGUMENT: home:71 has no candidate c1 in the list shifts-3: he has 0 candidates",
      "a candidate of a player without one");
  same(
      Planned(Of("home:44", CorrectionVerb::kConfirm, "1"), game),
      "NOT_FOUND: the list shifts-3 holds no player home:44",
      "a player the list does not hold");
  // The dropped shift stays in the list, and no other shift of his overlaps it, so the numbers after it stay:
  // shift 2 is still the one from 500 to 560.
  game.corrections.statements = PlanCorrection(Of("home:17", CorrectionVerb::kDrop, "1"), game.context)->statements;
  game.Refresh();
  expect(Planned(Of("home:17", CorrectionVerb::kConfirm, "2"), game).find("on home:17 500-560 |") == 0, "After a drop");
  // And the dropped one can still be named: a word over it takes it back.
  expect(
      Planned(Of("home:17", CorrectionVerb::kConfirm, "1"), game).find("on home:17 400-460 |") == 0, "A dropped shift");
  // A player only statements name has the shifts they gave him, and no candidates.
  CorrectionRequest add = Of("home:8", CorrectionVerb::kOn);
  add.typed = {100000, 160000};
  game.corrections.statements.push_back(PlanCorrection(add, game.context)->statements[0]);
  game.Refresh();
  expect(
      Planned(Of("home:8", CorrectionVerb::kDrop, "1"), game).find("off-shift home:8 400-460 |") == 0,
      "A named player");
  same(
      Planned(Of("home:8", CorrectionVerb::kDrop, "c1"), game),
      "INVALID_ARGUMENT: home:8 has no candidate c1 in the list shifts-3: he has 0 candidates",
      "who has no candidate");

  // The newest video of the player that holds the number has to hold the same span: the number is what a
  // person read off a screen.
  game.Reset();
  PublishedVideo old = ReviewFile();
  old.file_name = "game-a-shifts-home-17-program_4k-3-v1.mp4";
  old.sidecar.clips = {Row(2, 480, 540)};
  old.sidecar.candidates.clear();
  PublishedVideo newer = ReviewFile();
  PublishedVideo others = ReviewFile();
  others.sidecar.number = "71";
  others.sidecar.clips = {Row(2, 1, 2)};
  PublishedVideo without = ReviewFile();
  without.sidecar.clips = {Row(3, 700, 760)};
  game.videos = {old, newer, others, without};
  expect(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game).find("off-shift home:17 500-560 |") == 0,
      "The newest video that holds shift 2 agrees: one of another player and one without a shift 2 are passed over");
  game.videos = {newer, old};
  same(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game),
      "FAILED_PRECONDITION: shift 2 of home:17 is from 00:08:20.000 to 00:09:20.000 of the game in the list shifts-3 "
      "and from 00:08:00.000 to 00:09:00.000 in game-a-shifts-home-17-program_4k-3-v1.mp4, the newest video of his "
      "that holds a shift 2: the list changed since that video was cut. Name the video you watched with --video, or "
      "cut it again",
      "the newest video holds another shift 2");
  expect(
      Planned(Of("home:17", CorrectionVerb::kDrop, "3"), game).find("off-shift home:17 700-760 |") == 0,
      "Shift 3 agrees");
  // A span that differs at one end only is another span.
  old.sidecar.clips = {Row(2, 500, 561)};
  game.videos = {old};
  expect(
      absl::IsFailedPrecondition(PlanCorrection(Of("home:17", CorrectionVerb::kDrop, "2"), game.context).status()),
      "An end");
  old.sidecar.clips = {Row(2, 499, 560)};
  game.videos = {old};
  expect(
      absl::IsFailedPrecondition(PlanCorrection(Of("home:17", CorrectionVerb::kDrop, "2"), game.context).status()),
      "A start");
  // Candidates are looked up among a video's candidates, shifts among its shifts.
  PublishedVideo crossed = ReviewFile();
  crossed.sidecar.clips = {Row(1, 9, 10)};
  crossed.sidecar.candidates = {Row(2, 9, 10)};
  game.videos = {crossed};
  expect(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game).find("off-shift home:17 500-560 |") == 0,
      "Shift 2, not c2");
  same(
      Planned(Of("home:17", CorrectionVerb::kConfirm, "c2"), game),
      std::string("FAILED_PRECONDITION: candidate c2 of home:17 is from 00:13:20.000 to 00:13:50.000 of the game in "
                  "the list shifts-3 and from 00:00:09.000 to 00:00:10.000 in ") +
          kReviewFile +
          ", the newest video of his that holds a candidate c2: the list changed since that video was cut. Name the "
          "video you watched with --video, or cut it again",
      "a candidate that is another in the newest video");

  // Times with a player are positions in the list's own archive, which the list names and which begins 300 s
  // into the game: the clock `list --player` prints such a list's shifts on.
  game.Reset();
  expect(ArchiveOriginMs(game.list) == 300000, "The list names its archive and where it begins");
  CorrectionRequest on = Of("home:8", CorrectionVerb::kOn);
  on.typed = {912000, 978000};
  same(
      Planned(on, game),
      "on home:8 1212-1278 | home:8 | home:8 on the ice from 00:20:12.000 to 00:21:18.000 of the game, 66.000 s",
      "a shift the detector missed, typed as positions in the archive");
  on.game_clock = true;
  expect(Planned(on, game).find("on home:8 912-978 |") == 0, "The same as game time");
  CorrectionRequest off = Of("home:17", CorrectionVerb::kOff);
  off.typed = {100000, 113000};
  expect(
      Planned(off, game).find("off-span home:17 400-413 | home:17 | home:17 not on the ice from ") == 0,
      "He left earlier");
  // A time past the day a game's time is held to.
  on.game_clock = false;
  on.typed = {86'000'000, 86'100'001};
  same(
      Planned(on, game),
      "INVALID_ARGUMENT: 24:00:00.001 of the game lies past the day a game's time is held to",
      "a position that is past a day of game time");
  on.typed = {86'000'000, 86'100'000};
  expect(Planned(on, game).find("on home:8 86300-86400 |") == 0, "The day's last moment");
  // A list whose shifts `list --player` prints in game time takes game time only, and has to be told so. One
  // that states where its run begins and names no archive: a typed time is not counted from the run's origin.
  const std::string no_archive =
      "INVALID_ARGUMENT: the list shifts-3 names no archive whose positions the times could be: give game time with "
      "--clock game";
  game.list.source.archive.reset();
  game.Refresh();
  on.typed = {912000, 978000};
  expect(!ArchiveOriginMs(game.list), "A run's origin without an archive");
  same(Planned(on, game), no_archive, "a list that states its run's origin and names no archive");
  CorrectionRequest left = Of("home:17", CorrectionVerb::kOff);
  left.typed = {400000, 413000};
  same(Planned(left, game), no_archive, "and an off of such a list");
  on.game_clock = true;
  expect(Planned(on, game).find("on home:8 912-978 |") == 0, "Game time with such a list");
  left.game_clock = true;
  expect(Planned(left, game).find("off-span home:17 400-413 |") == 0, "Game time, as `list --player` prints it");
  // One that states nothing of where anything begins.
  game.list.clock.origin_ns.reset();
  game.list.clock.origin_source.clear();
  game.Refresh();
  on.game_clock = false;
  same(Planned(on, game), no_archive, "a list without an archive and without an origin");
  on.game_clock = true;
  expect(Planned(on, game).find("on home:8 912-978 |") == 0, "Game time with that list");
  // One that names its archive and not where it begins: said by the archive's name.
  game.list.source.archive.emplace();
  game.list.source.archive->name = kArchive;
  game.Refresh();
  on.game_clock = false;
  same(
      Planned(on, game),
      std::string("INVALID_ARGUMENT: the list shifts-3 does not say where its archive ") + kArchive +
          " begins, so the times can be no positions in it: give game time with --clock game",
      "a list that names its archive and not where it begins");
  on.game_clock = true;
  expect(Planned(on, game).find("on home:8 912-978 |") == 0, "Game time with it");
  // A number needs no clock: a shift of any of these lists is named as before.
  expect(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game).find("off-shift home:17 500-560 |") == 0,
      "A number through a list whose times are game time");

  // The same shifts as a line-mate: one on for each shift a video of his holds.
  game.Reset();
  CorrectionRequest mate = Of("home:9", CorrectionVerb::kSameAs);
  mate.other = {"home", "17"};
  same(
      Planned(mate, game),
      "on home:9 400-460, on home:9 700-760 | home:9 | home:9 on the ice for the 2 shifts a video of home:17 holds",
      "the same shifts as 17: the uncertain one is not taken");
  mate.other = {"home", "71"};
  same(
      Planned(mate, game),
      "on home:9 900-960 | home:9 | home:9 on the ice for the 1 shift a video of home:71 holds",
      "one shift");
  mate.other = {"home", "22"};
  same(
      Planned(mate, game),
      "FAILED_PRECONDITION: home:22 has no shift a video of his holds: there is nothing to take over",
      "a line-mate whose shifts are all guesses");
  mate.other = {"home", "44"};
  same(
      Planned(mate, game),
      "NOT_FOUND: the list shifts-3 holds no player home:44",
      "a line-mate the list does not hold");
  mate.other = {"home", "9"};
  same(Planned(mate, game), "INVALID_ARGUMENT: home:9 has his own shifts already", "the same shifts as himself");
  // A confirmed shift of the line-mate is one a video holds; a dropped one is not.
  game.corrections.statements = {
      PlanCorrection(Of("home:17", CorrectionVerb::kConfirm, "2"), game.context)->statements[0],
      PlanCorrection(Of("home:17", CorrectionVerb::kDrop, "1"), game.context)->statements[0]};
  game.Refresh();
  mate.other = {"home", "17"};
  expect(Planned(mate, game).find("on home:9 500-560, on home:9 700-760 |") == 0, "After a confirmation and a drop");
}

// A player's shifts on one line: `1:400-460 detected, 2:500-560 dropped`.
std::string Shown(const EffectiveList& effective, const std::string& player) {
  const EffectivePlayer* found = FindPlayer(effective, *ParsePlayerKey(player));
  if (!found)
    return "no such player";
  std::string text;
  for (const EffectiveShift& shift : found->shifts)
    text += (text.empty() ? "" : ", ") + std::to_string(shift.number) + ":" + std::to_string(shift.start_ms / 1000) +
        "-" + std::to_string(shift.end_ms / 1000) + " " + ShiftStateName(shift.state);
  return text.empty() ? "none" : text;
}
// Every player of a list, for a comparison of two lists byte for byte.
std::string Everybody(const EffectiveList& effective) {
  std::string text;
  for (const EffectivePlayer& player : effective.players)
    text += player.side + ":" + player.number + " " + Shown(effective, player.side + ":" + player.number) + "\n";
  return text;
}

// A game's corrections as a file would hold them: each command appended, saved and read again.
struct File {
  LoadedCorrections loaded;
  void Take(const json::Node& tree) {
    const auto text = PrintCorrectionsForSave(loaded, tree);
    expect(text.ok(), "The corrections print: " + Said(text.status()));
    if (!text.ok())
      return;
    loaded.corrections = *ParseCorrections(*text);
    loaded.document = *json::Parse(*text);
    loaded.sha256 = json::Sha256Hex(*text);
  }
};

void WhatAListThenShows() {
  const ShiftList list = List();
  const std::vector<PublishedVideo> videos;
  const VideoSettings video = Video();
  File file;
  const auto shown = [&] { return EffectiveShifts(list, file.loaded.corrections, kCorrect); };
  const auto correct = [&](const CorrectionRequest& request) {
    const EffectiveList effective = shown();
    CorrectionContext context;
    context.list = &list;
    context.list_name = "shifts-3";
    context.effective = &effective;
    context.videos = &videos;
    context.video = &video;
    const auto plan = PlanCorrection(request, context);
    expect(plan.ok(), "The correction is planned: " + Said(plan.status()));
    if (!plan.ok())
      return;
    json::Node tree = CorrectionsTreeToEdit(file.loaded);
    AppendAction(&tree, file.loaded.corrections, plan->statements, list.clock);
    file.Take(tree);
  };
  const std::string first = Everybody(shown());
  same(
      first,
      "home:17 1:400-460 detected, 2:500-560 detected, 3:700-760 detected\nhome:71 1:900-960 detected\nhome:22 "
      "1:1000-1060 detected\naway:9 1:400-470 detected\n",
      "the list before a word");
  std::vector<std::string> after;
  // One correction of each verb, each an action of its own.
  correct(Of("home:17", CorrectionVerb::kConfirm, "2"));
  same(Shown(shown(), "home:17"), "1:400-460 detected, 2:500-560 confirmed, 3:700-760 detected", "after --confirm 2");
  after.push_back(Everybody(shown()));
  correct(Of("home:17", CorrectionVerb::kDrop, "1"));
  same(Shown(shown(), "home:17"), "1:400-460 dropped, 2:500-560 confirmed, 3:700-760 detected", "after --drop 1");
  after.push_back(Everybody(shown()));
  CorrectionRequest give = Of("home:17", CorrectionVerb::kGive, "3");
  give.other = {"home", "71"};
  correct(give);
  same(Shown(shown(), "home:17"), "1:400-460 dropped, 2:500-560 confirmed, 3:700-760 dropped", "after --give 3: 17");
  same(Shown(shown(), "home:71"), "1:700-760 added, 2:900-960 detected", "after --give 3: 71");
  after.push_back(Everybody(shown()));
  CorrectionRequest on = Of("home:8", CorrectionVerb::kOn);
  on.typed = {912000, 978000};
  on.game_clock = true;
  correct(on);
  same(Shown(shown(), "home:8"), "1:912-978 added", "after --on: a player the list did not have");
  after.push_back(Everybody(shown()));
  CorrectionRequest off = Of("away:9", CorrectionVerb::kOff);
  off.typed = {450000, 470000};
  off.game_clock = true;
  correct(off);
  same(Shown(shown(), "away:9"), "1:400-450 edited", "after --off: he left earlier");
  after.push_back(Everybody(shown()));
  CorrectionRequest mate = Of("home:9", CorrectionVerb::kSameAs);
  mate.other = {"home", "71"};
  correct(mate);
  same(Shown(shown(), "home:9"), "1:700-760 added, 2:900-960 added", "after --same-as: both of 71's shifts");
  after.push_back(Everybody(shown()));
  correct(Of("home:17", CorrectionVerb::kConfirm, "c1"));
  same(
      Shown(shown(), "home:17"),
      "1:400-460 dropped, 2:500-560 confirmed, 3:600-640 added, 4:700-760 dropped",
      "after --confirm c1: a candidate becomes a shift, and the shift after it moves up");
  after.push_back(Everybody(shown()));
  expect(file.loaded.corrections.statements.size() == 9 && file.loaded.corrections.revision == 7, "Seven actions");
  expect(file.loaded.corrections.statements.back().action == 7, "Numbered as they came");
  expect(file.loaded.corrections.clock.origin_ns == std::nullopt, "The list's origin is not the game's");

  // Undo them all: after each the list shows what it showed before that word, and at the end its first bytes.
  for (size_t left = after.size(); left-- > 0;) {
    json::Node tree = CorrectionsTreeToEdit(file.loaded);
    const auto action = UndoAction(&tree, file.loaded.corrections);
    expect(
        action.ok() && *action == static_cast<int64_t>(left) + 1, "Undo takes back action " + std::to_string(left + 1));
    file.Take(tree);
    same(
        Everybody(shown()),
        left == 0 ? first : after[left - 1],
        "the list after undoing action " + std::to_string(left + 1));
  }
  same(Everybody(shown()), first, "every word undone: the list's first bytes");
  expect(file.loaded.corrections.statements.size() == 9, "Nothing was removed");
  // Redo them all: after each the list shows what it showed after that word.
  for (size_t next = 0; next < after.size(); ++next) {
    json::Node tree = CorrectionsTreeToEdit(file.loaded);
    const auto action = RedoAction(&tree, file.loaded.corrections);
    expect(
        action.ok() && *action == static_cast<int64_t>(next) + 1,
        "Redo brings back action " + std::to_string(next + 1));
    file.Take(tree);
    same(Everybody(shown()), after[next], "the list after redoing action " + std::to_string(next + 1));
  }
  expect(file.loaded.corrections.redo.empty(), "And nothing is left to bring back");
}
} // namespace

void Corners() {
  Game game;
  // The same number on the other side is another player: he can be given a shift, and be the line-mate.
  CorrectionRequest give = Of("home:17", CorrectionVerb::kGive, "2");
  give.other = {"away", "17"};
  expect(
      Planned(give, game).find("off-shift home:17 500-560, on away:17 500-560 | home:17 away:17 |") == 0,
      "A shift given to the other side's 17: " + Planned(give, game));
  CorrectionRequest with = Of("home:9", CorrectionVerb::kSameAs);
  with.other = {"away", "9"};
  same(
      Planned(with, game),
      "on home:9 400-470 | home:9 | home:9 on the ice for the 1 shift a video of away:9 holds",
      "the other side's 9 as the one he was on with");
  // A number below the first is refused like one past the last, also where no command line can ask for it.
  CorrectionRequest none = Of("home:17", CorrectionVerb::kDrop);
  none.handle = {false, 0};
  same(
      Planned(none, game), "INVALID_ARGUMENT: home:17 has no shift 0 in the list shifts-3: he has 3 shifts", "shift 0");
  none.handle = {true, -3};
  same(
      Planned(none, game),
      "INVALID_ARGUMENT: home:17 has no candidate c-3 in the list shifts-3: he has 2 candidates",
      "a candidate below the first");
  // One candidate is said as one.
  game.list.players[1].candidates = {Maybe(970, 990, 0.3)};
  game.Refresh();
  same(
      Planned(Of("home:71", CorrectionVerb::kConfirm, "c2"), game),
      "INVALID_ARGUMENT: home:71 has no candidate c2 in the list shifts-3: he has 1 candidate",
      "a player with one candidate");
  // A video of the other side's player with the same number is not his: its shift 2 is not asked.
  game.Reset();
  PublishedVideo other_side = ReviewFile();
  other_side.sidecar.side = "away";
  other_side.sidecar.clips = {Row(2, 1, 2)};
  game.videos = {other_side};
  expect(
      Planned(Of("home:17", CorrectionVerb::kDrop, "2"), game).find("off-shift home:17 500-560 |") == 0,
      "A video of away:17 says nothing of home:17's shift 2");

  // How sure the list is of what a video names is said only where the list still has exactly that: a shift or
  // a candidate with the video's span, of a player the list holds.
  const auto said = [&](const PublishedVideo& video, const std::string& handle) {
    const auto plan = PlanCorrection(Through(&video, CorrectionVerb::kConfirm, handle), game.context);
    return plan.ok() ? plan->said : Said(plan.status());
  };
  PublishedVideo cut = ReviewFile();
  cut.sidecar.clips = {Row(2, 500, 555), Row(3, 705, 760)};
  cut.sidecar.candidates = {Row(1, 600, 630), Row(2, 810, 830)};
  const std::string of = std::string(" of ") + kReviewFile + ": home:17 from ";
  same(said(cut, "2"), "shift 2" + of + "00:08:20.000 to 00:09:15.000 of the game, 55.000 s: confirmed", "another end");
  same(
      said(cut, "3"),
      "shift 3" + of + "00:11:45.000 to 00:12:40.000 of the game, 55.000 s: confirmed",
      "another start");
  same(
      said(cut, "c1"),
      "candidate c1" + of + "00:10:00.000 to 00:10:30.000 of the game, 30.000 s: confirmed",
      "a candidate with another end");
  same(
      said(cut, "c2"),
      "candidate c2" + of + "00:13:30.000 to 00:13:50.000 of the game, 20.000 s: confirmed",
      "a candidate with another start");
  // A video of a player the list does not hold: what it shows can still be said of him.
  PublishedVideo stranger = ReviewFile();
  stranger.sidecar.number = "55";
  const std::string of55 = std::string(" of ") + kReviewFile + ": home:55 from ";
  same(said(stranger, "2"), "shift 2" + of55 + "00:08:20.000 to 00:09:20.000 of the game, 60.000 s: confirmed", "55");
  same(
      said(stranger, "c1"),
      "candidate c1" + of55 + "00:10:00.000 to 00:10:40.000 of the game, 40.000 s: confirmed",
      "a candidate of a player the list does not hold");
  // And of a player only a person's statements name, who is no player of the list and has no candidates there.
  CorrectionRequest add = Of("home:55", CorrectionVerb::kOn);
  add.typed = {100000, 160000};
  game.corrections.statements = PlanCorrection(add, game.context)->statements;
  game.Refresh();
  same(
      said(stranger, "c1"),
      "candidate c1" + of55 + "00:10:00.000 to 00:10:40.000 of the game, 40.000 s: confirmed",
      "a candidate of a player only statements name");
}

int main() {
  Handles();
  ThroughAVideo();
  ThroughTheList();
  WhatAListThenShows();
  Corners();
  if (ok)
    std::cout << "shift_correct_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
