// What a player's video shows of his shifts: the rules of PlanClips as a table, which shifts a video holds,
// the titles, and the plan's hash. Every player, number and time is made up.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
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
// An archive that begins with the game and is an hour long.
constexpr ArchiveTimes kHour{0, 0, 3'600'000};

std::string T(int64_t ms) {
  return ms % 1000 == 0 ? std::to_string(ms / 1000) : std::to_string(ms) + "ms";
}

struct Listed {
  int64_t start_s, end_s;
  double confidence = 1;
  bool inferred = false;
};

// A list of one player, home:17, in seconds; with play where `play` holds stretches.
ShiftList List(
    const std::vector<Listed>& shifts,
    const std::vector<std::pair<int64_t, int64_t>>& play = {},
    const std::string& bounds = "stay") {
  ShiftList list;
  list.source.kind = "detected";
  list.bounds = bounds;
  Player player;
  player.side = "home";
  player.number = "17";
  for (const Listed& listed : shifts) {
    Shift shift;
    shift.start_ms = listed.start_s * 1000;
    shift.end_ms = listed.end_s * 1000;
    shift.confidence = listed.confidence;
    shift.inferred = listed.inferred;
    player.shifts.push_back(shift);
  }
  list.players.push_back(player);
  if (!play.empty()) {
    list.play.emplace();
    for (const auto& [start, end] : play)
      list.play->push_back({start * 1000, end * 1000});
  }
  return list;
}

Statement Say(StatementKind kind, int64_t start_s, int64_t end_s) {
  Statement statement;
  statement.action = 1;
  statement.kind = kind;
  statement.side = "home";
  statement.number = "17";
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}
Statement On(int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOn, start_s, end_s);
}
Statement Off(int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOffSpan, start_s, end_s);
}
Statement Drop(int64_t start_s, int64_t end_s) {
  return Say(StatementKind::kOffShift, start_s, end_s);
}

ClipPlan Plan(
    const ShiftList& list,
    const std::vector<Statement>& statements = {},
    const VideoSettings& settings = Video(),
    Inclusion inclusion = Inclusion::kCertain,
    const ArchiveTimes& archive = kHour,
    const ReviewSettings& review = {}) {
  Corrections corrections;
  corrections.statements = statements;
  const EffectiveList effective = EffectiveShifts(list, corrections, kCorrect);
  return PlanClips(*FindPlayer(effective, {"home", "17"}), list, settings, inclusion, archive, review);
}

// The ranges of a plan on one line: `97-205, 297-405`.
std::string Ranges(const ClipPlan& plan) {
  std::string text;
  for (const ClipRange& range : plan.ranges)
    text += (text.empty() ? "" : ", ") + T(range.start_ms) + "-" + T(range.end_ms);
  return text.empty() ? "none" : text;
}
// Its clips: the shift's number, or a candidate's after a `c`, where the clip begins and the range it lies in:
// `1@97/0, c2@297/1`.
std::string Clips(const ClipPlan& plan) {
  std::string text;
  for (const Clip& clip : plan.clips)
    text += (text.empty() ? "" : ", ") +
        (clip.candidate > 0 ? "c" + std::to_string(clip.candidate) : std::to_string(clip.shift)) + "@" +
        T(clip.start_ms) + "/" + std::to_string(clip.range);
  return text.empty() ? "none" : text;
}

struct Row {
  std::string name;
  std::vector<Listed> shifts;
  std::vector<std::pair<int64_t, int64_t>> play;
  std::vector<Statement> statements;
  std::string ranges;
  std::string clips;
};

void Check(const Row& row, const VideoSettings& settings = Video(), const ArchiveTimes& archive = kHour) {
  const ClipPlan plan = Plan(List(row.shifts, row.play), row.statements, settings, Inclusion::kCertain, archive);
  same(Ranges(plan), row.ranges, row.name + ": the ranges");
  if (!row.clips.empty())
    same(Clips(plan), row.clips, row.name + ": the clips");
}

const std::vector<std::pair<int64_t, int64_t>> kTwoStretches = {{100, 200}, {230, 300}};

void TrimLeadInAndTail() {
  const std::vector<Row> rows = {
      // Rule 1 and 2: an edge in a stoppage moves to the play; then the lead-in and the tail.
      {"both edges in a stoppage", {{90, 210}}, kTwoStretches, {}, "97-205", "1@97/0"},
      {"both edges in play", {{150, 250}}, kTwoStretches, {}, "147-255", "1@147/0"},
      {"the start in a stoppage and the end in play", {{90, 150}}, kTwoStretches, {}, "97-155", ""},
      {"the start in play and the end in a stoppage", {{150, 210}}, kTwoStretches, {}, "147-205", ""},
      {"a start at a whistle lies in the stoppage after it", {{200, 250}}, kTwoStretches, {}, "227-255", ""},
      {"a start at a puck drop lies in play", {{230, 250}}, kTwoStretches, {}, "227-255", ""},
      {"an end at a puck drop lies in the stoppage before it", {{150, 230}}, kTwoStretches, {}, "147-205", ""},
      {"an end at a whistle lies in play", {{150, 200}}, kTwoStretches, {}, "147-205", ""},
      {"a stay over two stretches keeps the stoppage between them", {{90, 310}}, kTwoStretches, {}, "97-305", ""},
      {"a stay with no play inside it is kept as it is", {{205, 225}}, kTwoStretches, {}, "202-230", ""},
      {"a stay that only touches a stretch has no play inside it", {{200, 230}}, kTwoStretches, {}, "197-235", ""},
      {"a stay before all play is kept as it is", {{10, 60}}, kTwoStretches, {}, "7-65", ""},
      {"a list without play moves nothing", {{90, 210}}, {}, {}, "87-215", ""},
      // The rule is the same for a shift a person confirmed and one he added.
      {"a confirmed shift is trimmed as a detected one", {{90, 210}}, kTwoStretches, {On(90, 210)}, "97-205", ""},
      {"an added shift is trimmed as a detected one", {}, kTwoStretches, {On(90, 210)}, "97-205", ""},
      {"an added shift in a stoppage is kept as it is", {}, kTwoStretches, {On(205, 225)}, "202-230", ""},
  };
  for (const Row& row : rows)
    Check(row);

  // The key off, as --no-trim sets it for one call: nothing moves, and the lead-in and the tail stay.
  VideoSettings untrimmed = Video();
  untrimmed.trim_to_play = false;
  Check({"without the trim", {{90, 210}}, kTwoStretches, {}, "87-215", ""}, untrimmed);
  // Other lengths, and none.
  VideoSettings other = Video();
  other.lead_in_ms = 1500;
  other.tail_ms = 250;
  Check(
      {"a lead-in of a second and a half and a tail of a quarter",
       {{90, 210}},
       kTwoStretches,
       {},
       "98500ms-200250ms",
       ""},
      other);
  other.lead_in_ms = other.tail_ms = 0;
  Check({"no lead-in and no tail", {{90, 210}}, kTwoStretches, {}, "100-200", ""}, other);
}

void LongStoppages() {
  const std::vector<std::pair<int64_t, int64_t>> play = {{100, 200}, {300, 400}, {430, 500}};
  // Rule 3: a stoppage of more than a minute inside the clip is cut down to the tail and the lead-in.
  Check({"a stoppage of a hundred seconds is cut", {{100, 400}}, play, {}, "97-205, 297-405", "1@97/0"});
  Check({"and an ordinary one beside it is kept", {{100, 500}}, play, {}, "97-205, 297-505", "1@97/0"});
  Check({"a stoppage the stay begins in is no stoppage inside it", {{250, 400}}, play, {}, "297-405", ""});
  Check({"nor is one the stay ends in", {{100, 250}}, play, {}, "97-205", ""});
  // Exactly a minute is not longer than a minute.
  Check({"a stoppage of exactly the most is kept", {{100, 400}}, {{100, 200}, {260, 400}}, {}, "97-405", ""});
  Check({"a second more is cut", {{100, 400}}, {{100, 200}, {261, 400}}, {}, "97-205, 258-405", ""});
  // The key is the stoppage's most; the tail and the lead-in are what is left of it.
  VideoSettings settings = Video();
  settings.maximum_stoppage_ms = 20000;
  Check(
      {"a most of twenty seconds cuts the ordinary one too", {{100, 500}}, play, {}, "97-205, 297-405, 427-505", ""},
      settings);
  settings.maximum_stoppage_ms = 5000;
  settings.lead_in_ms = 20000;
  settings.tail_ms = 15000;
  // A stoppage of 30 s that tail and lead-in fill is not cut, however short the most: nothing would go.
  Check({"a stoppage the tail and the lead-in fill is kept", {{300, 500}}, play, {}, "280-515", ""}, settings);
  expect(
      Plan(List({{300, 500}}, play), {}, settings).clips[0].length_ms == 235000,
      "And the clip is as long as its one range: nothing is counted twice");
  // Without the trim the stay keeps its edges, and a long stoppage inside it is still cut.
  settings = Video();
  settings.trim_to_play = false;
  Check({"without the trim a long stoppage is still cut", {{90, 410}}, play, {}, "87-205, 297-415", ""}, settings);
  // But not one the untrimmed stay begins in, or ends in: only a stoppage with play of the stay on both sides.
  Check({"an untrimmed stay that begins in a long stoppage", {{250, 410}}, play, {}, "247-415", ""}, settings);
  Check({"an untrimmed stay that ends in a long stoppage", {{90, 250}}, play, {}, "87-255", ""}, settings);
  // A list without play knows no stoppage.
  Check({"a list without play has no stoppage to cut", {{100, 400}}, {}, {}, "97-405", ""});
}

void Joins() {
  const std::vector<std::pair<int64_t, int64_t>> play = {{100, 150}, {170, 220}, {250, 300}};
  // Rule 4: two stays closer than half a minute are one range, and what lies between their clips is shown.
  Check(
      {"two stays twenty seconds apart are one range",
       {{100, 150}, {170, 220}},
       play,
       {},
       "97-225",
       "1@97/0, 2@167/0"});
  Check(
      {"two stays thirty seconds apart are two",
       {{100, 150}, {180, 220}},
       {{100, 150}, {180, 220}},
       {},
       "97-155, 177-225",
       "1@97/0, 2@177/1"});
  Statement a_millisecond_more = On(150, 151);
  a_millisecond_more.end_ms = 150001;
  Check(
      {"a millisecond under thirty seconds joins",
       {{100, 150}, {180, 220}},
       {{100, 150}, {180, 220}},
       {a_millisecond_more},
       "97-225",
       ""});
  // What is shown between two joined clips reaches from the tail of the first to the lead-in of the second,
  // also where the stays were trimmed far back.
  Check(
      {"two stays that end and begin deep in one stoppage",
       {{90, 165}, {168, 230}},
       play,
       {},
       "97-225",
       "1@97/0, 2@167/0"});
  // The exception: a whole stretch of play between the two stays. He sat that one out.
  const std::vector<std::pair<int64_t, int64_t>> short_stretch = {{100, 150}, {155, 170}, {175, 220}};
  Check(
      {"a whole stretch of play between two stays keeps them apart",
       {{100, 150}, {175, 220}},
       short_stretch,
       {},
       "97-155, 172-225",
       "1@97/0, 2@172/1"});
  Check(
      {"a stretch that begins in the first stay does not", {{100, 160}, {175, 220}}, short_stretch, {}, "97-225", ""});
  Check({"a stretch that ends in the second stay does not", {{100, 150}, {165, 220}}, short_stretch, {}, "97-225", ""});
  Check(
      {"a stretch that fills the gap exactly does",
       {{100, 155}, {170, 220}},
       short_stretch,
       {},
       "97-155, 172-225",
       ""});
  // Three stays in a row are one range; the gap is measured from the latest stay before.
  Check({"three stays in a row", {{100, 150}, {160, 200}, {210, 240}}, {}, {}, "97-245", "1@97/0, 2@157/0, 3@207/0"});
  // Ranges that touch or overlap after lead-in and tail are one range, whatever the gap's key.
  VideoSettings no_join = Video();
  no_join.merge_gap_ms = 0;
  Check({"clips that overlap are one range", {{100, 150}, {156, 200}}, {}, {}, "97-205", "1@97/0, 2@153/0"}, no_join);
  Check({"clips that touch are one range", {{100, 150}, {158, 200}}, {}, {}, "97-205", "1@97/0, 2@155/0"}, no_join);
  Check(
      {"clips a second apart are two", {{100, 150}, {159, 200}}, {}, {}, "97-155, 156-205", "1@97/0, 2@156/1"},
      no_join);
  no_join.merge_gap_ms = 9001;
  Check({"a gap key just over the gap joins them", {{100, 150}, {159, 200}}, {}, {}, "97-205", ""}, no_join);
  no_join.merge_gap_ms = 9000;
  Check({"a gap key of exactly the gap does not", {{100, 150}, {159, 200}}, {}, {}, "97-155, 156-205", ""}, no_join);
}

// Rule 5: a video never shows time a person removed.
void OffTime() {
  const std::vector<std::pair<int64_t, int64_t>> play = {{100, 200}};
  // An off of five seconds inside a stay would lie under the tail before it and the lead-in after it.
  Check(
      {"an off of five seconds inside a stay",
       {{100, 200}},
       play,
       {Off(140, 145)},
       "97-140, 145-205",
       "1@97/0, 2@145/1"});
  // One of twenty seconds would be shown as the gap between two stays that close.
  Check(
      {"an off of twenty seconds inside a stay",
       {{100, 200}},
       play,
       {Off(140, 160)},
       "97-140, 160-205",
       "1@97/0, 2@160/1"});
  // A lead-in and a tail stop at the edge of off-time beside the stay.
  Check({"a lead-in stops at off-time before the stay", {{100, 200}}, play, {Off(90, 99)}, "99-205", ""});
  Check({"a tail stops at off-time after the stay", {{100, 200}}, play, {Off(202, 210)}, "97-202", ""});
  Check(
      {"off-time farther than the lead-in changes nothing",
       {{100, 200}},
       play,
       {Off(80, 97), Off(205, 220)},
       "97-205",
       ""});
  // A dropped shift between two stays that close: nothing is joined across it.
  const ClipPlan plan = Plan(List({{100, 150}, {152, 168}, {170, 220}}), {Drop(152, 168)});
  same(Ranges(plan), "97-152, 168-225", "a dropped shift between two stays");
  same(Clips(plan), "1@97/0, 3@168/1", "the clips keep the numbers the list gave them");
  expect(plan.shifts == 3 && plan.dropped == 1 && plan.not_taken == 0, "The dropped shift is counted");
  expect(
      !plan.ranges[0].not_before_ms && plan.ranges[0].not_after_ms == 152000 &&
          plan.ranges[1].not_before_ms == 168000 && !plan.ranges[1].not_after_ms,
      "Each range says where the off-time beside it ends and begins");
  // A range knows the off-time beside it however far it lies.
  const ClipPlan far = Plan(List({{500, 560}}), {Off(10, 20), Off(900, 950)});
  expect(
      far.ranges.size() == 1 && far.ranges[0].not_before_ms == 20000 && far.ranges[0].not_after_ms == 900000,
      "The nearest off-time before and after a range");
  // Off-time that a later on took back is none.
  Check({"an off a later on took back", {{100, 200}}, play, {Off(140, 160), On(100, 200)}, "97-205", "1@97/0"});
  // A list whose shifts overlap can leave a shift under another's dropped time: nothing of it is shown.
  const ClipPlan under = Plan(List({{100, 160}, {150, 158}}), {Drop(100, 140)});
  same(Ranges(under), "none", "a shift that lies under another shift's dropped time");
  expect(under.clips.empty() && under.shifts == 2 && under.dropped == 2 && under.outside == 0, "It is no clip");
  // Or under a part of it: that part is cut out of the shift, and its lead-in stops at the edge.
  const ClipPlan partly = Plan(List({{0, 60}, {50, 100}}), {Drop(0, 40)});
  same(Ranges(partly), "60-105", "a shift that lies partly under another shift's dropped time");
  same(Clips(partly), "2@60/0", "it is shown from where that time ends");
  expect(partly.shifts == 2 && partly.dropped == 1, "And only the dropped shift is counted as dropped");
}

// Rule 6: a range is cut off where the archive's pictures begin and end.
void Archive() {
  const std::vector<std::pair<int64_t, int64_t>> play = {{100, 200}};
  Check(
      {"a clip that begins before the archive", {{90, 210}}, play, {}, "100-205", "1@100/0"},
      Video(),
      {100000, 100000, 3'600'000});
  Check({"a clip that ends after the archive", {{90, 210}}, play, {}, "97-200", "1@97/0"}, Video(), {0, 0, 200000});
  Check(
      {"pictures that begin after the archive's own start", {{90, 210}}, play, {}, "98500ms-205", "1@98500ms/0"},
      Video(),
      {0, 98500, 3'600'000});
  // A shift with no picture in the archive is left out and counted; the others keep their numbers.
  const ClipPlan plan =
      Plan(List({{10, 40}, {300, 360}, {900, 950}}), {}, Video(), Inclusion::kCertain, {0, 100000, 600000});
  same(Ranges(plan), "297-365", "shifts before and after the archive");
  same(Clips(plan), "2@297/0", "the one shift the archive has");
  expect(plan.shifts == 3 && plan.outside == 2 && plan.dropped == 0 && plan.not_taken == 0, "Two are outside");
  // A range that ends exactly where the pictures begin holds none.
  const ClipPlan edge = Plan(List({{10, 95}}), {}, Video(), Inclusion::kCertain, {0, 100000, 600000});
  expect(edge.ranges.empty() && edge.clips.empty() && edge.outside == 1, "A clip that ends where the pictures begin");
  // A clip a long stoppage cut in two, whose first part the archive lacks, begins with its second.
  const ClipPlan late =
      Plan(List({{100, 400}}, {{100, 200}, {300, 400}}), {}, Video(), Inclusion::kCertain, {0, 250000, 600000});
  same(Ranges(late), "297-405", "the part the archive has");
  same(Clips(late), "1@297/0", "the clip begins where its pictures do");
  expect(late.clips[0].length_ms == 108000, "Its length is what is cut of it");
}

// In a list of clips each interval is what is cut, as it stands.
void ClipBounds() {
  const ShiftList list = List({{100, 150}, {150, 160}, {170, 180}, {175, 190}, {300, 310}}, {{100, 400}}, "clip");
  const ClipPlan plan = Plan(list);
  same(Ranges(plan), "100-160, 170-190, 300-310", "intervals as they stand; what touches or overlaps is one range");
  same(Clips(plan), "1@100/0, 2@150/0, 3@170/1, 4@175/1, 5@300/2", "one clip an interval");
  // No lead-in, no tail, no trim and no join, whatever the keys say; a person's off still cuts.
  const ClipPlan cut = Plan(list, {Off(120, 130)});
  same(Ranges(cut), "100-120, 130-160, 170-190, 300-310", "an off cuts a clip");
  // Nothing is joined across twenty seconds, and nothing trimmed to the play.
  const ClipPlan apart = Plan(List({{90, 110}, {130, 150}}, {{100, 400}}, "clip"));
  same(Ranges(apart), "90-110, 130-150", "two clips twenty seconds apart");
  // Nor is a long stoppage cut out of a clip.
  const ClipPlan whole = Plan(List({{100, 400}}, {{100, 200}, {300, 400}}, "clip"));
  same(Ranges(whole), "100-400", "a clip with a long stoppage inside it");
}

void Inclusion_() {
  // Six shifts: sure; unsure; inferred; edited by a cut; lengthened by an on; dropped. And one a person adds.
  const ShiftList list =
      List({{0, 60}, {100, 160, 0.4}, {200, 260, 0.9, true}, {300, 360, 0.3}, {400, 460, 0.3}, {500, 560}});
  const std::vector<Statement> statements = {Off(350, 360), On(460, 480), Drop(500, 560), On(600, 660)};
  ClipPlan plan = Plan(list, statements);
  same(Clips(plan), "1@0/0, 5@397/1, 7@597/2", "a player's video: the sure, the lengthened and the added");
  expect(
      plan.shifts == 7 && plan.dropped == 1 && plan.not_taken == 3 && plan.outside == 0, "What was left out, counted");
  plan = Plan(list, statements, Video(), Inclusion::kAll);
  same(Clips(plan), "1@0/0, 2@97/1, 3@197/2, 4@297/3, 5@397/4, 7@597/5", "with the uncertain: all but the dropped");
  expect(plan.dropped == 1 && plan.not_taken == 0, "Only the dropped is left out");
  plan = Plan(list, statements, Video(), Inclusion::kUncertain);
  same(Clips(plan), "2@97/0, 3@197/1, 4@297/2", "a review file: exactly what a player's video leaves out");
  expect(plan.dropped == 1 && plan.not_taken == 3, "A review file leaves out what the player's video holds");

  // The two keys.
  VideoSettings settings = Video();
  settings.include_inferred = true;
  same(Clips(Plan(list, statements, settings)), "1@0/0, 3@197/1, 5@397/2, 7@597/3", "inferred shifts taken");
  settings = Video();
  settings.minimum_confidence = 0.3;
  same(Clips(Plan(list, statements, settings)), "1@0/0, 2@97/1, 4@297/2, 5@397/3, 7@597/4", "a lower least confidence");
  settings.minimum_confidence = 0.41;
  same(Clips(Plan(list, statements, settings)), "1@0/0, 5@397/1, 7@597/2", "a least confidence just above a shift's");
  settings.minimum_confidence = 0.4;
  same(
      Clips(Plan(list, statements, settings)),
      "1@0/0, 2@97/1, 5@397/2, 7@597/3",
      "a least confidence a shift has exactly");
  settings.minimum_confidence = 0;
  settings.include_inferred = true;
  same(
      Clips(Plan(list, statements, settings)),
      "1@0/0, 2@97/1, 3@197/2, 4@297/3, 5@397/4, 7@597/5",
      "everything taken by the keys: still not the dropped");

  // Shift by shift.
  VideoSettings video = Video();
  EffectiveShift shift;
  shift.state = ShiftState::kDetected;
  shift.confidence = 0.5;
  expect(InPlayersVideo(shift, video), "A detected shift at the least confidence is in");
  shift.confidence = 0.499;
  expect(!InPlayersVideo(shift, video), "One below it is out");
  shift.state = ShiftState::kImported;
  expect(!InPlayersVideo(shift, video), "An imported shift goes by the same rule");
  shift.confidence = 1;
  shift.inferred = true;
  expect(!InPlayersVideo(shift, video), "An inferred shift is out, however sure");
  for (const ShiftState state : {ShiftState::kAdded, ShiftState::kConfirmed}) {
    shift.state = state;
    shift.confidence = 0;
    expect(InPlayersVideo(shift, video), "A shift a person spoke for is in, whatever the detection said");
  }
  shift.state = ShiftState::kEdited;
  shift.said_on_ms = 1;
  expect(InPlayersVideo(shift, video), "An edited shift with an on in it is in");
  shift.said_on_ms = 0;
  expect(!InPlayersVideo(shift, video), "An edited shift without one goes by the detection's rule");
  shift.confidence = 0.9;
  shift.inferred = false;
  expect(InPlayersVideo(shift, video), "And is in where that rule takes it");
  shift.state = ShiftState::kDropped;
  shift.said_on_ms = 60000;
  video.include_inferred = true;
  video.minimum_confidence = 0;
  expect(!InPlayersVideo(shift, video), "A dropped shift is in no video");
}

// Why a video leaves a shift out: a value for each state, and never another answer than `InPlayersVideo`'s.
void Reasons() {
  same(LeftOutName(LeftOut::kInVideo), "", "a shift the video holds has no reason");
  same(LeftOutName(LeftOut::kDropped), "dropped", "a dropped shift");
  same(LeftOutName(LeftOut::kNoRead), "no-read", "a shift without a read");
  same(LeftOutName(LeftOut::kUnsure), "unsure", "an unsure shift");

  const VideoSettings video = Video();
  const auto why = [&](ShiftState state, double confidence, bool inferred, int64_t said_on_ms = 0) {
    EffectiveShift shift;
    shift.state = state;
    shift.confidence = confidence;
    shift.inferred = inferred;
    shift.said_on_ms = said_on_ms;
    return std::string(LeftOutName(WhyLeftOut(shift, video)));
  };
  for (const ShiftState found : {ShiftState::kDetected, ShiftState::kImported}) {
    same(why(found, 0.5, false), "", "a shift at the least confidence is in the video");
    same(why(found, 0.499, false), "unsure", "one below it is left out as unsure");
    same(why(found, 1, true), "no-read", "one without a read is left out for the read, however sure");
    same(why(found, 0.1, true), "no-read", "one without a read that is unsure too is left out for the read");
  }
  for (const ShiftState spoken : {ShiftState::kAdded, ShiftState::kConfirmed}) {
    same(why(spoken, 0, true), "", "a shift a person spoke for is in the video, whatever the detection said");
  }
  same(why(ShiftState::kEdited, 0, true, 1), "", "an edited shift with an on in it is in the video");
  same(why(ShiftState::kEdited, 0.2, false), "unsure", "an edited shift without one goes by the detection's rule");
  same(why(ShiftState::kEdited, 0.9, true), "no-read", "by its read as well");
  same(why(ShiftState::kEdited, 0.9, false), "", "and is in the video where that rule takes it");
  same(why(ShiftState::kDropped, 1, false, 60000), "dropped", "a dropped shift is dropped, whatever else it is");
  same(why(ShiftState::kDropped, 0, true), "dropped", "also one that is unsure and has no read");

  // A video that takes shifts without a read leaves none out for the read.
  VideoSettings with_inferred = video;
  with_inferred.include_inferred = true;
  EffectiveShift guess;
  guess.state = ShiftState::kDetected;
  guess.inferred = true;
  guess.confidence = 0.9;
  expect(WhyLeftOut(guess, with_inferred) == LeftOut::kInVideo, "a sure guess is in a video that takes guesses");
  guess.confidence = 0.2;
  expect(WhyLeftOut(guess, with_inferred) == LeftOut::kUnsure, "an unsure guess is left out there as unsure");

  // Every state, with and without a read, at every confidence around the least and with and without an `on`:
  // the reason is none exactly where the video holds the shift.
  for (const VideoSettings& settings : {video, with_inferred})
    for (const ShiftState state :
         {ShiftState::kDetected,
          ShiftState::kImported,
          ShiftState::kAdded,
          ShiftState::kConfirmed,
          ShiftState::kEdited,
          ShiftState::kDropped})
      for (const bool inferred : {false, true})
        for (const double confidence : {0.0, 0.499, 0.5, 1.0})
          for (const int64_t said_on_ms : {int64_t{0}, int64_t{1}}) {
            EffectiveShift shift;
            shift.state = state;
            shift.confidence = confidence;
            shift.inferred = inferred;
            shift.said_on_ms = said_on_ms;
            expect(
                (WhyLeftOut(shift, settings) == LeftOut::kInVideo) == InPlayersVideo(shift, settings),
                std::string("the reason and the inclusion agree for a shift that is ") + ShiftStateName(state));
          }
}

void Titles() {
  ShiftList list =
      List({{100, 150}, {700, 760, 0.41}, {1300, 1360}, {2000, 2060}}, {{100, 150}, {700, 760}, {1300, 1360}});
  list.periods = {{1, 100000, 1000000}, {2, 1200000, 2100000}};
  ClipPlan plan = Plan(list, {Drop(1300, 1360)}, Video(), Inclusion::kAll);
  expect(plan.clips.size() == 3, "Three clips of four shifts");
  same(plan.clips[0].title, "Shift 1 of 4 \xC2\xB7 Period 1", "a title");
  same(plan.clips[1].title, "Shift 2 of 4 \xC2\xB7 Period 1", "the second shift");
  // The number is the shift's place in the list, where a dropped shift keeps its place: from 2 to 4.
  same(plan.clips[2].title, "Shift 4 of 4 \xC2\xB7 Period 2", "the shift after a dropped one");
  expect(plan.clips[0].period == 1 && plan.clips[2].period == 2, "The period is the clip's too");
  expect(
      plan.clips[1].state == ShiftState::kDetected && plan.clips[1].confidence == 0.41 &&
          plan.clips[1].stay_start_ms == 700000 && plan.clips[1].stay_end_ms == 760000 &&
          plan.clips[1].length_ms == 68000,
      "A clip keeps its shift's state, confidence and stay, and how much is cut for it");
  // A shift between the periods has none; a list without periods names none.
  list.periods = {{1, 100000, 600000}, {3, 1900000, 2100000}};
  plan = Plan(list, {}, Video(), Inclusion::kAll);
  same(plan.clips[1].title, "Shift 2 of 4", "a shift in no period");
  same(plan.clips[3].title, "Shift 4 of 4 \xC2\xB7 Period 3", "a period by its own number");
  expect(plan.clips[1].period == 0, "No period is 0");
  // The period is the one the clip's play begins in: a stay that begins in the intermission before it.
  ShiftList early = List({{580, 760}}, {{100, 150}, {700, 760}});
  early.periods = {{1, 100000, 600000}, {2, 700000, 1000000}};
  same(Plan(early).clips[0].title, "Shift 1 of 1 \xC2\xB7 Period 2", "a stay that begins before its period");
  // Untrimmed, the same stay begins in the first period.
  VideoSettings untrimmed = Video();
  untrimmed.trim_to_play = false;
  same(
      Plan(early, {}, untrimmed).clips[0].title,
      "Shift 1 of 1 \xC2\xB7 Period 1",
      "the first period that shares time with it");

  // A review file's titles say where the clip begins in the archive and how sure the shift is.
  list.periods = {{1, 100000, 1000000}};
  plan = Plan(list, {}, Video(), Inclusion::kUncertain, {300000, 300000, 3'600'000});
  expect(plan.clips.size() == 1, "One uncertain shift");
  same(plan.clips[0].title, "Shift 2 of 4 \xC2\xB7 Period 1 \xC2\xB7 00:06:37 \xC2\xB7 0.41", "a review file's title");
  // Hours, and a confidence rounded to two decimals.
  ShiftList late = List({{40000, 40060, 0.125}});
  plan = Plan(late, {}, Video(), Inclusion::kUncertain, {0, 0, 86'400'000});
  same(plan.clips[0].title, "Shift 1 of 1 \xC2\xB7 11:06:37 \xC2\xB7 0.12", "past ten hours, without a period");
  // The first second of the second hour.
  plan = Plan(List({{3603, 3660, 0.3}}), {}, Video(), Inclusion::kUncertain, {0, 0, 86'400'000});
  same(plan.clips[0].title, "Shift 1 of 1 \xC2\xB7 01:00:00 \xC2\xB7 0.30", "an hour into the archive");
}

// A list with candidates for its player, in seconds.
struct Maybe {
  int64_t start_s, end_s;
  double confidence;
};
ShiftList WithCandidates(ShiftList list, const std::vector<Maybe>& candidates) {
  for (const Maybe& maybe : candidates) {
    Candidate candidate;
    candidate.start_ms = maybe.start_s * 1000;
    candidate.end_ms = maybe.end_s * 1000;
    candidate.confidence = maybe.confidence;
    candidate.decoder = "presence";
    list.players[0].candidates.push_back(candidate);
  }
  return list;
}
ClipPlan Review(
    const ShiftList& list,
    const std::vector<Statement>& statements = {},
    const VideoSettings& settings = Video(),
    const ArchiveTimes& archive = kHour) {
  return Plan(list, statements, settings, Inclusion::kUncertain, archive, ReviewSettings{0.8, 300000});
}

void ReviewFiles() {
  // Which shifts a review file holds: what a video leaves out, what is under the bar, what no read supports;
  // never what a person spoke for or dropped.
  const ShiftList list = List(
      {{0, 60},
       {100, 160, 0.4},
       {200, 260, 0.9, true},
       {300, 360, 0.7},
       {400, 460, 0.8},
       {500, 560, 0.79},
       {600, 660, 0.6}});
  ClipPlan plan = Review(list);
  same(Clips(plan), "2@97/0, 3@197/1, 4@297/2, 6@497/3, 7@597/4", "a review file: left out, unread, or under 0.8");
  expect(plan.shifts == 7 && plan.not_taken == 2 && plan.dropped == 0 && plan.candidates == 0, "Two are sure");
  plan = Review(list, {On(300, 360), Drop(600, 660)});
  same(Clips(plan), "2@97/0, 3@197/1, 6@497/2", "without a shift a person confirmed and one he dropped");
  expect(plan.not_taken == 3 && plan.dropped == 1, "The confirmed one is not for review; the dropped one is dropped");
  // The bar is the setting's: with none, a review file is what a player's video leaves out.
  plan = Plan(list, {}, Video(), Inclusion::kUncertain, kHour, ReviewSettings{0, 300000});
  same(Clips(plan), "2@97/0, 3@197/1", "a bar of zero");
  plan = Plan(list, {}, Video(), Inclusion::kUncertain, kHour, ReviewSettings{1, 300000});
  same(Clips(plan), "2@97/0, 3@197/1, 4@297/2, 5@397/3, 6@497/4, 7@597/5", "a bar of one: all but the surest");
  // A player's video does not read the bar.
  same(
      Clips(Plan(list, {}, Video(), Inclusion::kCertain, kHour, ReviewSettings{1, 300000})),
      Clips(Plan(list)),
      "a player's video under another bar");
  same(
      Clips(Plan(list, {}, Video(), Inclusion::kAll, kHour, ReviewSettings{1, 300000})),
      Clips(Plan(list, {}, Video(), Inclusion::kAll)),
      "and one with the uncertain shifts");

  // Beside them the candidates nobody answered, each cut as a stay and titled by what a correction names it.
  const ShiftList with = WithCandidates(List({{0, 60}, {100, 160, 0.4}}), {{200, 240, 0.38}, {300, 320, 0.2}});
  plan = Review(with);
  same(Clips(plan), "2@97/0, c1@197/1, c2@297/2", "a shift for review and two candidates");
  same(Ranges(plan), "97-165, 197-245, 297-325", "each with its lead-in and its tail");
  expect(plan.shifts == 2 && plan.not_taken == 1 && plan.candidates == 2 && plan.outside == 0, "Counted apart");
  expect(plan.clips.size() == 3, "Three clips");
  if (plan.clips.size() == 3) {
    same(plan.clips[0].title, "Shift 2 of 2 \xC2\xB7 00:01:37 \xC2\xB7 0.40", "the shift's title");
    same(plan.clips[1].title, "Candidate c1 \xC2\xB7 00:03:17 \xC2\xB7 0.38", "a candidate's title");
    same(plan.clips[2].title, "Candidate c2 \xC2\xB7 00:04:57 \xC2\xB7 0.20", "the second candidate's");
    expect(
        plan.clips[1].candidate == 1 && plan.clips[1].shift == 0 && plan.clips[0].candidate == 0 &&
            plan.clips[0].shift == 2,
        "A clip is of a shift or of a candidate");
    expect(
        plan.clips[1].stay_start_ms == 200000 && plan.clips[1].stay_end_ms == 240000 &&
            plan.clips[1].confidence == 0.38 && plan.clips[1].length_ms == 48000,
        "A candidate's clip says what it is of");
  }
  ShiftList periods = with;
  periods.periods = {{1, 100000, 250000}, {2, 290000, 1000000}};
  plan = Review(periods);
  same(plan.clips[1].title, "Candidate c1 \xC2\xB7 Period 1 \xC2\xB7 00:03:17 \xC2\xB7 0.38", "with its period");
  same(plan.clips[2].title, "Candidate c2 \xC2\xB7 Period 2 \xC2\xB7 00:04:57 \xC2\xB7 0.20", "and the next one's");
  // No other video shows a candidate.
  plan = Plan(with, {}, Video(), Inclusion::kAll, kHour, ReviewSettings{0.8, 300000});
  same(Clips(plan), "1@0/0, 2@97/1", "a video with the uncertain shifts has no candidates");
  expect(plan.candidates == 0, "And counts none");
  expect(
      Plan(with, {}, Video(), Inclusion::kCertain, kHour, ReviewSettings{0.8, 300000}).candidates == 0,
      "Nor a player's");
  // A candidate a person took is a shift of his video, one he refused is off-time; the other keeps its number.
  plan = Review(with, {On(200, 240)});
  same(Clips(plan), "2@97/0, c2@297/1", "after the first candidate was taken");
  expect(plan.shifts == 3 && plan.candidates == 1, "It is a shift now");
  plan = Review(with, {Off(300, 320)});
  same(Clips(plan), "2@97/0, c1@197/1", "after the second was refused");
  // The clips stand by where each begins, whichever kind they are.
  plan = Review(WithCandidates(List({{0, 60}, {100, 160, 0.4}}), {{70, 90, 0.5}}));
  same(Clips(plan), "c1@67/0, 2@97/1", "a candidate before a shift");
  same(Ranges(plan), "67-95, 97-165", "two ranges two seconds apart");
  // Two that touch after lead-in and tail are one range.
  plan = Review(WithCandidates(List({{0, 60}, {100, 160, 0.4}}), {{165, 200, 0.5}}));
  same(Clips(plan), "2@97/0, c1@162/0", "a candidate right after a shift");
  same(Ranges(plan), "97-205", "one range");
  // Of a shift and a candidate that begin together the shift stands first.
  VideoSettings long_lead = Video();
  long_lead.lead_in_ms = 10000;
  plan = Review(WithCandidates(List({{0, 60}, {100, 160, 0.4}}), {{96, 99, 0.5}}), {Off(80, 95)}, long_lead);
  same(Clips(plan), "2@95/0, c1@95/0", "both begin where the player's off-time ends");
  // A candidate is cut as a stay is: its edges move to the play, and a long stoppage inside it is cut out.
  ShiftList played = WithCandidates(List({{0, 60}}, {{210, 220}, {300, 330}}), {{200, 340, 0.5}});
  plan = Review(played);
  same(Ranges(plan), "207-225, 297-335", "a candidate over a long stoppage");
  same(Clips(plan), "c1@207/0", "one clip in two ranges");
  expect(plan.clips[0].length_ms == 56000, "Eighteen seconds and thirty-eight");
  // No range enters the player's off-time: a candidate of which less than half was refused shows the rest.
  plan = Review(WithCandidates(List({{0, 60}}), {{200, 260, 0.5}}), {Off(240, 260)});
  same(Ranges(plan), "197-240", "a candidate whose last third a person refused");
  expect(plan.ranges[0].not_after_ms == 240000, "Its range stops at the off-time");
  // One whose play lies wholly in off-time has nothing to show, though it is still open.
  plan = Review(WithCandidates(List({{0, 60}}, {{280, 300}}), {{200, 300, 0.5}}), {Off(275, 300)});
  same(Clips(plan), "none", "a candidate whose play a person refused");
  expect(plan.candidates == 1 && plan.outside == 0, "It is counted as open, and not as outside the archive");
  // One the archive has no picture of is outside it.
  plan = Review(with, {}, Video(), {0, 0, 150000});
  same(Clips(plan), "2@97/0", "an archive that ends before the candidates");
  expect(plan.candidates == 2 && plan.outside == 2, "Both are outside");
  // In a list of clips a candidate is cut as it stands.
  plan = Review(WithCandidates(List({{0, 60}}, {}, "clip"), {{200, 240, 0.5}}));
  same(Ranges(plan), "200-240", "a candidate of a list of clips");
}

void Hash() {
  const ClipPlan plan = Plan(List({{100, 150}, {700, 760}}));
  std::vector<Span> ranges;
  for (const ClipRange& range : plan.ranges)
    ranges.push_back({range.start_ms, range.end_ms});
  const std::string name = "game-a-program_4k_output-with-audio-3.mp4";
  const std::string hash = PlanSha256(name, 1000, 300000, ranges, plan.clips);
  // The digest is of bytes this test can state: a change of what is hashed is a change of every sidecar.
  same(hash, PlanSha256(name, 1000, 300000, ranges, plan.clips), "the same plan twice");
  expect(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == std::string::npos, "A SHA-256");
  // The bytes: two header lines, then one field a line as LENGTH:BYTES: the archive's name, size and start;
  // the number of ranges and each as "START END"; the number of clips and each clip's start and its title.
  //   hstream-shift-video-plan-v1 / ranges begin on IDR pictures / 41:game-a-...-3.mp4 / 4:1000 / 6:300000 /
  //   1:2 / 12:97000 155000 / 13:697000 765000 / 1:2 / 5:97000 / 12:Shift 1 of 2 / 6:697000 / 12:Shift 2 of 2
  same(hash, "f926709fde9e1a8ec3f4d7a597d870f989ba61072aabeddd5882836956adaee7", "the digest of this plan");
  expect(PlanSha256(name + "x", 1000, 300000, ranges, plan.clips) != hash, "Another archive name");
  expect(PlanSha256(name, 1001, 300000, ranges, plan.clips) != hash, "Another archive size");
  expect(PlanSha256(name, 1000, 300001, ranges, plan.clips) != hash, "Another archive start");
  std::vector<Span> other = ranges;
  other[0].start_ms += 1;
  expect(PlanSha256(name, 1000, 300000, other, plan.clips) != hash, "A range that begins a millisecond later");
  other = ranges;
  other[1].end_ms -= 1;
  expect(PlanSha256(name, 1000, 300000, other, plan.clips) != hash, "A range that ends a millisecond earlier");
  other = ranges;
  other.pop_back();
  expect(PlanSha256(name, 1000, 300000, other, plan.clips) != hash, "A range fewer");
  std::vector<Clip> clips = plan.clips;
  clips[1].title += "!";
  expect(PlanSha256(name, 1000, 300000, ranges, clips) != hash, "Another title");
  clips = plan.clips;
  clips[0].start_ms += 1;
  expect(PlanSha256(name, 1000, 300000, ranges, clips) != hash, "A clip that begins a millisecond later");
  clips = plan.clips;
  clips.pop_back();
  expect(PlanSha256(name, 1000, 300000, ranges, clips) != hash, "A clip fewer");
  // What moves between two fields changes the hash: a name's end is not a size's beginning.
  expect(PlanSha256("a", 11, 0, {}, {}) != PlanSha256("a1", 1, 0, {}, {}), "Fields do not run into each other");
  expect(PlanSha256("a\n1:1", 0, 0, {}, {}) != PlanSha256("a", 1, 0, {}, {}), "Nor does a line end in a name");
  // What is not hashed: a clip's confidence, state and length, which the title and the ranges stand for.
  clips = plan.clips;
  clips[0].confidence = 0.1;
  clips[0].length_ms += 5;
  expect(PlanSha256(name, 1000, 300000, ranges, clips) == hash, "A plan is its archive, its ranges and its titles");
}
} // namespace

int main() {
  TrimLeadInAndTail();
  LongStoppages();
  Joins();
  OffTime();
  Archive();
  ClipBounds();
  Inclusion_();
  Reasons();
  Titles();
  ReviewFiles();
  Hash();
  if (ok)
    std::cout << "shift_clips_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
