// What a person is shown of a list to look at: which shifts are for review, which candidates are open, the
// two orders they are shown in, what is said of one player, the checks of a list, which clock `list` shows the
// times of a list's shifts, candidates and checks on, and when two lists say the same. Every player, number
// and time is made up.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"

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

constexpr CorrectionSettings kCorrect{0.5, 6000};
// The baseline's values.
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
constexpr ReviewSettings kReview{0.8, 300000};

// A list's shift, in seconds, and a candidate.
struct Listed {
  int64_t start_s, end_s;
  double confidence = 1;
  bool inferred = false;
};
Player Of(const std::string& side, const std::string& number, const std::vector<Listed>& shifts) {
  Player player;
  player.side = side;
  player.number = number;
  for (const Listed& listed : shifts) {
    Shift shift;
    shift.start_ms = listed.start_s * 1000;
    shift.end_ms = listed.end_s * 1000;
    shift.confidence = listed.confidence;
    shift.inferred = listed.inferred;
    player.shifts.push_back(shift);
  }
  return player;
}
Candidate Maybe(int64_t start_s, int64_t end_s, double confidence, const std::string& decoder = "presence") {
  Candidate candidate;
  candidate.start_ms = start_s * 1000;
  candidate.end_ms = end_s * 1000;
  candidate.confidence = confidence;
  candidate.decoder = decoder;
  return candidate;
}
ShiftList List(std::vector<Player> players) {
  ShiftList list;
  list.source.kind = "detected";
  list.bounds = "stay";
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
EffectiveList Effective(const ShiftList& list, const std::vector<Statement>& statements = {}) {
  Corrections corrections;
  corrections.statements = statements;
  return EffectiveShifts(list, corrections, kCorrect);
}

std::string Name(const PlayerKey& player) {
  return player.side + ":" + player.number;
}
std::string Names(const std::vector<PlayerKey>& players) {
  std::string text;
  for (const PlayerKey& player : players)
    text += (text.empty() ? "" : " ") + Name(player);
  return text.empty() ? "none" : text;
}

void WhichShifts() {
  // What is for review: nobody spoke for it, and it is left out of a video, less sure than 0.8, or unread.
  struct Row {
    const char* what;
    ShiftState state;
    double confidence;
    bool inferred;
    int64_t said_on_ms;
    bool for_review;
  };
  const Row rows[] = {
      {"A sure shift with a read", ShiftState::kDetected, 0.93, false, 0, false},
      {"One at the bar exactly is not under it", ShiftState::kDetected, 0.8, false, 0, false},
      {"One just under the bar", ShiftState::kDetected, 0.799, false, 0, true},
      {"One a video takes and review still shows", ShiftState::kDetected, 0.5, false, 0, true},
      {"One a video leaves out", ShiftState::kDetected, 0.41, false, 0, true},
      {"A sure one without a read", ShiftState::kDetected, 0.99, true, 0, true},
      {"An import's shift counts as a detection's", ShiftState::kImported, 0.6, false, 0, true},
      {"An import's sure shift", ShiftState::kImported, 1, false, 0, false},
      {"A dropped shift is answered", ShiftState::kDropped, 0.1, true, 0, false},
      {"An added one is a person's word", ShiftState::kAdded, 1, false, 60000, false},
      {"A confirmed one too, however unsure it was", ShiftState::kConfirmed, 0.2, true, 60000, false},
      {"A shift a person lengthened was looked at", ShiftState::kEdited, 0.2, true, 1000, false},
      {"By a millisecond too", ShiftState::kEdited, 0.2, true, 1, false},
      {"A shift that was only cut is judged as it was found: unsure", ShiftState::kEdited, 0.6, false, 0, true},
      {"And sure", ShiftState::kEdited, 0.9, false, 0, false},
  };
  for (const Row& row : rows) {
    EffectiveShift shift;
    shift.state = row.state;
    shift.confidence = row.confidence;
    shift.inferred = row.inferred;
    shift.said_on_ms = row.said_on_ms;
    expect(ForReview(shift, Video(), kReview) == row.for_review, row.what);
  }
  // The bar is the setting's, and so is what a video takes.
  EffectiveShift shift;
  shift.confidence = 0.9;
  expect(ForReview(shift, Video(), ReviewSettings{0.95, 1}), "A higher bar shows more");
  expect(!ForReview(shift, Video(), ReviewSettings{0, 1}), "A bar of zero shows only what a video leaves out");
  shift.confidence = 0.3;
  expect(ForReview(shift, Video(), ReviewSettings{0, 1}), "Which a shift under the video's least confidence is");
  VideoSettings all = Video();
  all.minimum_confidence = 0;
  expect(!ForReview(shift, all, ReviewSettings{0, 1}), "Unless the video takes every confidence");
  shift.inferred = true;
  all.include_inferred = true;
  expect(
      ForReview(shift, all, ReviewSettings{0, 1}), "A shift without a read is for review also where a video takes it");
}

std::string Open(const Player& listed, const EffectivePlayer& player) {
  std::string text;
  for (const NumberedCandidate& open : OpenCandidates(listed, player))
    text += (text.empty() ? "" : " ") + ("c" + std::to_string(open.number));
  return text.empty() ? "none" : text;
}

void Candidates() {
  Player player = Of("home", "17", {{0, 60}, {200, 260}});
  player.candidates = {Maybe(100, 140, 0.4), Maybe(300, 320, 0.2), Maybe(400, 460, 0.6)};
  const ShiftList list = List({player});
  const auto open = [&](const std::vector<Statement>& statements) {
    const EffectiveList effective = Effective(list, statements);
    return Open(list.players[0], *FindPlayer(effective, {"home", "17"}));
  };
  same(open({}), "c1 c2 c3", "the candidates nobody answered, by their place in the list");
  // An `on` over one answers it: a shift holds it. The others keep their numbers.
  same(open({On("home:17", 100, 140)}), "c2 c3", "a candidate a person took");
  // An `off` over one answers it too: it lies in his off-time.
  same(open({Off("home:17", 300, 320)}), "c1 c3", "a candidate a person refused");
  // Half of it answered is answered; less is not.
  same(open({On("home:17", 100, 120)}), "c2 c3", "half of a candidate taken");
  same(open({On("home:17", 100, 119)}), "c1 c2 c3", "less than half taken");
  same(open({Off("home:17", 430, 460)}), "c1 c2", "half of a candidate refused");
  same(open({Off("home:17", 431, 460)}), "c1 c2 c3", "less than half refused");
  // What a shift holds and what off-time holds count together.
  same(open({On("home:17", 400, 415), Off("home:17", 445, 460)}), "c1 c2", "a quarter taken and a quarter refused");
  // A dropped shift's time is off-time; a shift a later `on` took back is a shift again.
  same(open({On("home:17", 300, 320), Drop("home:17", 300, 320)}), "c1 c3", "a candidate that was taken and dropped");
  same(
      open({Off("home:17", 300, 320), On("home:17", 300, 320)}),
      "c1 c3",
      "a candidate that was refused and then taken is answered either way");
  // A dropped shift answers a candidate by the off-time its drop made, not by its span. What a later `on` takes
  // out of that off-time, and a later `off` then leaves as a short piece nobody spoke for, is neither a shift of
  // his nor off-time: a candidate there is open again, inside the dropped shift's span.
  Player one = Of("home", "9", {{10, 100}});
  one.candidates = {Maybe(26, 30, 0.4)};
  const ShiftList inside = List({one});
  const auto open_inside = [&](const std::vector<Statement>& statements) {
    const EffectiveList effective = Effective(inside, statements);
    return Open(inside.players[0], *FindPlayer(effective, {"home", "9"}));
  };
  same(open_inside({}), "none", "a candidate inside a standing shift");
  std::vector<Statement> words = {Drop("home:9", 10, 100)};
  same(open_inside(words), "none", "a candidate inside a dropped shift, whose time is off-time");
  for (const Statement& word : {On("home:9", 10, 30), Drop("home:9", 10, 30), On("home:9", 10, 22)})
    words.push_back(word);
  same(open_inside(words), "none", "a candidate inside a shift that was dropped and taken back");
  words.push_back(Off("home:9", 12, 26));
  same(open_inside(words), "c1", "a candidate inside a dropped shift, in time that is off-time no more");
  // Another player's statements answer nothing of his.
  same(open({On("home:8", 100, 140), Off("away:17", 300, 320)}), "c1 c2 c3", "statements of other players");
  // A player without candidates has none, and one only statements name is no player of the list.
  const ShiftList bare = List({Of("home", "4", {{0, 60}})});
  const EffectiveList effective = Effective(bare, {On("home:5", 10, 20)});
  expect(OpenCandidates(bare.players[0], effective.players[0]).empty(), "No candidates");
  expect(ListedPlayer(bare, effective.players[0]) == &bare.players[0], "The list's player of an effective one");
  expect(ListedPlayer(bare, *FindPlayer(effective, {"home", "5"})) == nullptr, "A player only statements name");
  // The same number on the other side is another player.
  EffectivePlayer away;
  away.side = "away";
  away.number = "4";
  expect(ListedPlayer(bare, away) == nullptr, "home:4 is not away:4");
}

void Orders() {
  Player first = Of("home", "17", {{0, 60, 0.7}, {100, 160, 0.4}, {200, 260, 0.95}});
  first.candidates = {Maybe(300, 330, 0.3), Maybe(400, 430, 0.6)};
  Player second = Of("away", "9", {{0, 60, 0.4}, {500, 560, 0.99, true}});
  second.candidates = {Maybe(350, 380, 0.6)};
  Player third = Of("home", "08", {{100, 150, 0.4}, {300, 360, 0.2}});
  third.candidates = {Maybe(400, 440, 0.6)};
  const ShiftList list = List({first, second, third});
  const EffectiveList effective = Effective(list);
  std::string shifts;
  for (const ShiftToReview& row : ShiftsToReview(effective, Video(), kReview))
    shifts += (shifts.empty() ? "" : " ") + row.player->side + ":" + row.player->number + "/" +
        std::to_string(row.shift->number);
  // The least sure first; of two as sure the earlier; of two at one time home before away, then the number.
  same(shifts, "home:08/2 away:9/1 home:08/1 home:17/2 home:17/1 away:9/2", "the shifts to review, in their order");
  std::string candidates;
  for (const CandidateToReview& row : CandidatesToReview(list, effective))
    candidates += (candidates.empty() ? "" : " ") + row.player->side + ":" + row.player->number + "/c" +
        std::to_string(row.candidate.number);
  // The surest first; of two as sure the earlier; of two at one time home before away, then the number.
  same(candidates, "away:9/c1 home:08/c1 home:17/c2 home:17/c1", "the candidates to review, in their order");
  // Answered ones leave both orders.
  const EffectiveList answered = Effective(list, {On("home:08", 300, 360), Off("away:9", 350, 380)});
  shifts.clear();
  for (const ShiftToReview& row : ShiftsToReview(answered, Video(), kReview))
    shifts += (shifts.empty() ? "" : " ") + row.player->side + ":" + row.player->number + "/" +
        std::to_string(row.shift->number);
  same(shifts, "away:9/1 home:08/1 home:17/2 home:17/1 away:9/2", "without the shift a person confirmed");
  expect(CandidatesToReview(list, answered).size() == 3, "And without the candidate a person refused");
  expect(ShiftsToReview(Effective(List({})), Video(), kReview).empty(), "A list without players has nothing to review");
  // In a list that carries play, the candidates with no play in them come after all the others, however sure:
  // a millisecond of play is play, and a candidate that ends where play begins has none.
  const auto ordered = [&](const std::vector<Span>& play) {
    ShiftList with = list;
    with.play = play;
    const EffectiveList kept = Effective(with);
    std::string order;
    for (const CandidateToReview& row : CandidatesToReview(with, kept))
      order += (order.empty() ? "" : " ") + row.player->side + ":" + row.player->number + "/c" +
          std::to_string(row.candidate.number) + (row.in_play ? "" : "-");
    return order;
  };
  same(ordered({{0, 600000}}), "away:9/c1 home:08/c1 home:17/c2 home:17/c1", "all in play: the order of the surest");
  same(
      ordered({{300000, 340000}}),
      "home:17/c1 away:9/c1- home:08/c1- home:17/c2-",
      "the one in play first, though it is the least sure");
  same(
      ordered({{0, 350000}, {429999, 500000}}),
      "home:08/c1 home:17/c2 home:17/c1 away:9/c1-",
      "a millisecond of play is play, and play that ends where a candidate begins is none of it");
  same(ordered({}), "away:9/c1- home:08/c1- home:17/c2- home:17/c1-", "a list whose play is empty has none in play");
  for (const CandidateToReview& row : CandidatesToReview(list, effective))
    expect(row.in_play, "A list that carries no play has no candidate out of it");
  // Two that are as sure and begin together: the home player's first, in both orders.
  Player ours = Of("home", "9", {{0, 60, 0.4}});
  ours.candidates = {Maybe(100, 130, 0.5)};
  Player theirs = Of("away", "9", {{0, 60, 0.4}});
  theirs.candidates = {Maybe(100, 130, 0.5)};
  for (const ShiftList& sides : {List({ours, theirs}), List({theirs, ours})}) {
    const EffectiveList both = Effective(sides);
    const auto first = ShiftsToReview(both, Video(), kReview);
    expect(first.size() == 2 && first[0].player->side == "home" && first[1].player->side == "away", "Home first");
    const auto maybe = CandidatesToReview(sides, both);
    expect(
        maybe.size() == 2 && maybe[0].player->side == "home" && maybe[1].player->side == "away", "And its candidate");
  }
  // A player only a person's statements name is no player of the list: he has shifts and no candidates.
  const EffectiveList named = Effective(list, {On("home:5", 700, 760)});
  expect(FindPlayer(named, {"home", "5"}) != nullptr, "The player a statement names is in the effective list");
  expect(CandidatesToReview(list, named).size() == 4, "And adds no candidate to the game's");
}

void Summaries() {
  Player player = Of("home", "17", {{0, 60, 0.9}, {100, 160, 0.4}, {200, 260, 0.9, true}, {300, 360, 0.7}, {400, 460}});
  player.candidates = {Maybe(500, 520, 0.5), Maybe(600, 620, 0.5)};
  ShiftList list = List({player});
  list.play.emplace();
  list.play->push_back({10000, 50000});
  list.play->push_back({110000, 130000});
  const auto summary = [&](const std::vector<Statement>& statements) {
    const EffectiveList effective = Effective(list, statements);
    return Summarize(*FindPlayer(effective, {"home", "17"}), list, Video(), kReview);
  };
  PlayerSummary of = summary({});
  expect(of.shifts == 5 && of.dropped == 0 && of.in_video == 3 && of.uncertain == 2, "Five shifts, three in a video");
  expect(of.unread == 1 && of.to_review == 3 && of.candidates == 2, "One a guess, three to review, two candidates");
  expect(of.on_ice_ms == 300000 && of.in_play_ms == 60000 && of.read_ms == 240000, "The three lengths");
  // A drop, a confirmation and a candidate that was taken.
  of = summary({Drop("home:17", 200, 260), On("home:17", 100, 160), On("home:17", 500, 520)});
  expect(of.shifts == 6 && of.dropped == 1 && of.in_video == 5 && of.uncertain == 0, "After three words");
  expect(of.unread == 0 && of.to_review == 1 && of.candidates == 1, "What is left to look at");
  expect(of.on_ice_ms == 260000 && of.read_ms == 260000 && of.in_play_ms == 60000, "A dropped shift is no ice time");
  // Without play the list has no time in play, and a player only statements name has what they say.
  list.play.reset();
  expect(summary({}).in_play_ms == 0, "A list without play");
  const EffectiveList named = Effective(list, {On("away:5", 0, 30)});
  of = Summarize(*FindPlayer(named, {"away", "5"}), list, Video(), kReview);
  expect(of.shifts == 1 && of.in_video == 1 && of.candidates == 0 && of.on_ice_ms == 30000, "A player a person named");
  // What two shifts share is counted once.
  const ShiftList overlapping = List({Of("home", "4", {{0, 60}, {30, 90}})});
  expect(
      Summarize(Effective(overlapping).players[0], overlapping, Video(), kReview).on_ice_ms == 90000,
      "Two shifts that overlap");
}

void Checks() {
  // Six home skaters at once for a while, one of them back within half a minute, and a stay of six minutes.
  std::vector<Player> players;
  for (const char* number : {"1", "2", "3", "4", "5"})
    players.push_back(Of("home", number, {{0, 100}}));
  players.push_back(Of("home", "6", {{40, 60}, {80, 95}, {200, 560}}));
  players.push_back(Of("home", "7", {{90, 98}}));
  Player goalie = Of("home", "30", {{0, 1000}});
  goalie.role = "goalie";
  players.push_back(goalie);
  players.push_back(Of("away", "9", {{0, 100}}));
  ShiftList list = List(players);
  const auto crowded = [](const ListChecks& checks) {
    std::string text;
    for (const ListChecks::Crowded& row : checks.crowded)
      text += (text.empty() ? "" : "; ") + row.side + " " + std::to_string(row.stretches) + " stretches " +
          std::to_string(row.total_ms) + " ms, longest " + std::to_string(row.longest.start_ms) + "-" +
          std::to_string(row.longest.end_ms) + ", most " + std::to_string(row.most);
    return text.empty() ? std::string("none") : text;
  };
  ListChecks checks = CheckList(list, Effective(list), nullptr, Video(), kReview);
  // 40-60 six on; 80-95 six, and seven from 90 to 95; 95-98 six again with number 7: one stretch from 80 to 98.
  same(crowded(checks), "home 2 stretches 38000 ms, longest 40000-60000, most 7", "more than five skaters, no play");
  expect(checks.back_soon.size() == 1, "One player is back soon");
  if (!checks.back_soon.empty())
    expect(
        Name(checks.back_soon[0].player) == "home:6" && checks.back_soon[0].first == 1 &&
            checks.back_soon[0].second == 2 && checks.back_soon[0].gap_ms == 20000,
        "Number 6, twenty seconds after he left");
  expect(checks.long_shifts.size() == 1, "One stay is long: the goalie's is in no check");
  if (!checks.long_shifts.empty())
    expect(
        Name(checks.long_shifts[0].player) == "home:6" && checks.long_shifts[0].shift == 3 &&
            checks.long_shifts[0].length_ms == 360000,
        "Number 6's third, six minutes");
  expect(
      checks.without_shift.empty() && checks.not_dressed_with_shift.empty() && checks.not_on_roster.empty(),
      "Without a roster nothing is checked against one");
  // A gap of the merge gap itself is not soon; a stay of the long length itself is long.
  VideoSettings narrow = Video();
  narrow.merge_gap_ms = 20000;
  expect(
      CheckList(list, Effective(list), nullptr, narrow, kReview).back_soon.empty(),
      "Twenty seconds are not under twenty");
  narrow.merge_gap_ms = 20001;
  expect(CheckList(list, Effective(list), nullptr, narrow, kReview).back_soon.size() == 1, "And are under 20.001");
  expect(
      CheckList(list, Effective(list), nullptr, Video(), ReviewSettings{0.8, 360000}).long_shifts.size() == 1,
      "Six minutes are long where six minutes are");
  expect(
      CheckList(list, Effective(list), nullptr, Video(), ReviewSettings{0.8, 360001}).long_shifts.empty(),
      "And not where more is asked");
  // In a list that carries play only the play counts: in a stoppage a change is under way.
  list.play.emplace();
  list.play->push_back({0, 45000});
  list.play->push_back({50000, 55000});
  list.play->push_back({92000, 93000});
  checks = CheckList(list, Effective(list), nullptr, Video(), kReview);
  same(crowded(checks), "home 3 stretches 11000 ms, longest 40000-45000, most 7", "more than five skaters, in play");
  // Play that begins where a crowd ends holds none of it: the six from 40 to 60 are in no play here.
  list.play = std::vector<Span>{{60000, 85000}};
  checks = CheckList(list, Effective(list), nullptr, Video(), kReview);
  same(crowded(checks), "home 1 stretches 5000 ms, longest 80000-85000, most 6", "play that touches a crowd");
  // The away side is counted as the home side is.
  {
    std::vector<Player> six;
    for (const char* number : {"1", "2", "3", "4", "5", "6"})
      six.push_back(Of("away", number, {{10, 30}}));
    const ShiftList away = List(six);
    same(
        crowded(CheckList(away, Effective(away), nullptr, Video(), kReview)),
        "away 1 stretches 20000 ms, longest 10000-30000, most 6",
        "six away skaters");
  }
  list.play = std::vector<Span>{{0, 45000}, {50000, 55000}, {92000, 93000}};
  // A dropped shift is no skater on the ice, and a goalie a roster names is none either.
  list.play.reset();
  checks =
      CheckList(list, Effective(list, {Drop("home:6", 40, 60), Drop("home:6", 80, 95)}), nullptr, Video(), kReview);
  same(crowded(checks), "home 1 stretches 8000 ms, longest 90000-98000, most 6", "after two drops");
  expect(checks.back_soon.empty(), "A dropped shift is no return to the ice");
  Roster roster;
  // Number 31 is a second goalie who never played: a goalie is not asked for a shift.
  roster.home = {
      {"1"}, {"2"}, {"3"}, {"4"}, {"5"}, {"6"}, {"7", true}, {"30", true}, {"31", true}, {"44"}, {"45", false, false}};
  roster.home[3].dressed = false;
  checks = CheckList(list, Effective(list), &roster, Video(), kReview);
  // Number 7 is a goalie by the roster: the stretch from 90 to 95 has six skaters, not seven, and 95 to 98 five.
  same(crowded(checks), "home 2 stretches 35000 ms, longest 40000-60000, most 6", "a goalie by the roster");
  same(Names(checks.without_shift), "home:44", "a dressed skater of the roster without a shift");
  same(Names(checks.not_dressed_with_shift), "home:4", "a player who is not dressed and has a shift");
  same(Names(checks.not_on_roster), "none", "every home player is on the roster, and the away side lists nobody");
  // A side whose roster lists players: who has a shift and is not on it.
  roster.away = {{"12"}};
  checks = CheckList(list, Effective(list), &roster, Video(), kReview);
  same(Names(checks.not_on_roster), "away:9", "a player with a shift whom the roster lacks");
  same(Names(checks.without_shift), "home:44 away:12", "and the one it lists who has none");
  // A player whose only shift was dropped has no shift.
  checks = CheckList(list, Effective(list, {Drop("away:9", 0, 100)}), &roster, Video(), kReview);
  same(Names(checks.not_on_roster), "none", "a player without a standing shift is not asked about");
  // Five skaters are no crowd, and two shifts that touch are one after the other.
  const ShiftList five = List(
      {Of("home", "1", {{0, 50}, {50, 100}}),
       Of("home", "2", {{0, 100}}),
       Of("home", "3", {{0, 100}}),
       Of("home", "4", {{0, 100}}),
       Of("home", "5", {{0, 50}}),
       Of("home", "6", {{50, 100}})});
  checks = CheckList(five, Effective(five), nullptr, Video(), kReview);
  expect(checks.crowded.empty(), "Five skaters, with one who leaves as another comes");
  expect(checks.back_soon.size() == 1 && checks.back_soon[0].gap_ms == 0, "A shift that begins where the last ended");
  expect(kSkatersOnTheIce == 5, "Five skaters a side");
  // Two shifts of one player that overlap, which a list may hold and an import keeps: he did not leave the ice
  // between them, so he is not back soon, by a millisecond or by fifty seconds, and not where one lies in another.
  Player by_a_millisecond = Of("home", "3", {{0, 100}, {100, 150}});
  by_a_millisecond.shifts[1].start_ms -= 1;
  const ShiftList overlapping =
      List({Of("home", "1", {{0, 100}, {50, 150}}), Of("home", "2", {{0, 300}, {100, 200}}), by_a_millisecond});
  checks = CheckList(overlapping, Effective(overlapping), nullptr, Video(), kReview);
  expect(checks.back_soon.empty(), "A shift that begins before the one before it ends is no return to the ice");
  // A goalie by the list is asked for no shift either, also where the roster lists his number without the
  // mark: the list calls him one. The same number on the other side is another player, and is asked.
  Player keeper = Of("home", "31", {});
  keeper.role = "goalie";
  const ShiftList kept = List({Of("home", "1", {{0, 100}}), keeper, Of("away", "9", {{0, 100}})});
  Roster typed;
  typed.home = {{"1"}, {"31"}, {"44"}};
  same(
      Names(CheckList(kept, Effective(kept), &typed, Video(), kReview).without_shift),
      "home:44",
      "a goalie by the list, whom the roster lists as a skater, without a shift");
  typed.away = {{"9"}, {"31"}};
  same(
      Names(CheckList(kept, Effective(kept), &typed, Video(), kReview).without_shift),
      "home:44 away:31",
      "the other side's 31 is no goalie of the list");
  // A player of the list who is no goalie, and a player only the roster has, are asked as before.
  typed.away.clear();
  keeper.role.clear();
  const ShiftList skater = List({Of("home", "1", {{0, 100}}), keeper});
  same(
      Names(CheckList(skater, Effective(skater), &typed, Video(), kReview).without_shift),
      "home:31 home:44",
      "a skater of the list without a shift");
}

// Which clock `list` shows the times of a list's shifts, candidates and checks on, and a typed time is taken on.
void Clocks() {
  ShiftList list = List({Of("home", "17", {{400, 460}})});
  expect(!ArchiveOriginMs(list), "A list that states nothing of a clock: game time");
  // Where its run begins, and no archive: still game time. `list --player` counts nothing from a run's origin.
  list.clock.origin_ns = 300'000'000'000;
  list.clock.origin_source = "launch.start-time-ns";
  expect(!ArchiveOriginMs(list), "A run's origin without an archive: game time");
  // The archive named as well: positions in it, counted from the origin in whole milliseconds.
  list.source.archive.emplace();
  list.source.archive->name = "game-a-program_4k_output-with-audio-3.mp4";
  expect(ArchiveOriginMs(list) == 300000, "An archive and where it begins: positions in it");
  list.clock.origin_ns = 300'000'999'999;
  expect(ArchiveOriginMs(list) == 300000, "A part of a millisecond is not counted");
  list.clock.origin_ns = 0;
  expect(ArchiveOriginMs(list) == 0, "An archive that begins with the game has positions too");
  // The archive without where it begins: game time.
  list.clock.origin_ns.reset();
  expect(!ArchiveOriginMs(list), "An archive whose start the list does not state: game time");
}

void Same() {
  const ShiftList list = List({Of("home", "17", {{0, 60}, {100, 160, 0.4}})});
  const EffectiveList plain = Effective(list);
  expect(SameShifts(plain, Effective(list)), "A list is the same as itself");
  expect(!SameShifts(plain, Effective(list, {On("away:5", 10, 20)})), "A new player's shift is a difference");
  expect(!SameShifts(plain, Effective(list, {On("home:17", 100, 160)})), "A confirmed shift is another state");
  expect(!SameShifts(plain, Effective(list, {On("home:17", 10, 20)})), "Time spoken for inside a shift");
  expect(!SameShifts(plain, Effective(list, {Off("home:17", 70, 80)})), "Off-time where no shift is");
  expect(!SameShifts(plain, Effective(list, {Drop("home:17", 0, 60)})), "A dropped shift");
  expect(!SameShifts(plain, Effective(list, {Off("home:17", 0, 10)})), "A shift that begins later");
  // The same word twice says nothing new.
  const EffectiveList once = Effective(list, {On("home:17", 100, 160)});
  expect(SameShifts(once, Effective(list, {On("home:17", 100, 160), On("home:17", 100, 160)})), "A word said twice");
  const EffectiveList dropped = Effective(list, {Drop("home:17", 0, 60)});
  expect(SameShifts(dropped, Effective(list, {Drop("home:17", 0, 60), Drop("home:17", 0, 60)})), "A drop said twice");
}
} // namespace

int main() {
  WhichShifts();
  Candidates();
  Orders();
  Summaries();
  Checks();
  Clocks();
  Same();
  if (ok)
    std::cout << "shift_review_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
