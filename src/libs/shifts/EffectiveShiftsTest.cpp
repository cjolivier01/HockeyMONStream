// What a person's statements leave of a list's shifts: the rules of EffectiveShifts as a table, the six cases
// the rules were written for, and the sets of time below them. Every player, number and time is made up.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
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

constexpr CorrectionSettings kSettings{0.5, 6000};

// A time in seconds where it is a whole number of them, else in milliseconds with `ms` after it.
std::string T(int64_t ms) {
  return ms % 1000 == 0 ? std::to_string(ms / 1000) : std::to_string(ms) + "ms";
}

// A list's shift with what a detection says of it.
struct Listed {
  int64_t start_s, end_s;
  double confidence = 1;
  bool inferred = false;
  int reads = -1; // none stated
};

ShiftList List(const std::vector<Listed>& shifts, const std::string& kind = "detected") {
  ShiftList list;
  list.source.kind = kind;
  Player player;
  player.side = "home";
  player.number = "17";
  for (const Listed& listed : shifts) {
    Shift shift;
    shift.start_ms = listed.start_s * 1000;
    shift.end_ms = listed.end_s * 1000;
    shift.confidence = listed.confidence;
    shift.inferred = listed.inferred;
    if (listed.reads >= 0)
      shift.reads = listed.reads;
    player.shifts.push_back(shift);
  }
  list.players.push_back(player);
  return list;
}

Statement Say(StatementKind kind, int64_t start_ms, int64_t end_ms, const std::string& number = "17") {
  Statement statement;
  statement.action = 1;
  statement.kind = kind;
  statement.side = "home";
  statement.number = number;
  statement.start_ms = start_ms;
  statement.end_ms = end_ms;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}
Statement On(int64_t start_s, int64_t end_s, const std::string& number = "17") {
  return Say(StatementKind::kOn, start_s * 1000, end_s * 1000, number);
}
Statement Off(int64_t start_s, int64_t end_s, const std::string& number = "17") {
  return Say(StatementKind::kOffSpan, start_s * 1000, end_s * 1000, number);
}
Statement Drop(int64_t start_s, int64_t end_s, const std::string& number = "17") {
  return Say(StatementKind::kOffShift, start_s * 1000, end_s * 1000, number);
}
Statement Undone(Statement statement) {
  statement.undone = true;
  return statement;
}

Corrections Of(const std::vector<Statement>& statements) {
  Corrections corrections;
  corrections.revision = 1;
  corrections.statements = statements;
  return corrections;
}

// A player's shifts on one line: `1:0-60 detected, 2:90-150 dropped`.
std::string Shifts(const EffectivePlayer* player) {
  if (!player)
    return "no such player";
  std::string text;
  for (const EffectiveShift& shift : player->shifts)
    text += (text.empty() ? "" : ", ") + std::to_string(shift.number) + ":" + T(shift.start_ms) + "-" +
        T(shift.end_ms) + " " + ShiftStateName(shift.state);
  return text.empty() ? "none" : text;
}
std::string Spans(const std::vector<Span>& set) {
  std::string text;
  for (const Span& span : set)
    text += (text.empty() ? "" : ", ") + T(span.start_ms) + "-" + T(span.end_ms);
  return text.empty() ? "none" : text;
}
std::string Effects(const EffectiveList& effective) {
  std::string text;
  for (const StatementEffect effect : effective.statements)
    text += effect == StatementEffect::kUndone ? 'u' : effect == StatementEffect::kChanged ? 'c' : 's';
  return text;
}

struct Row {
  std::string name;
  std::vector<Listed> list;
  std::vector<Statement> statements;
  std::string shifts; // of home:17
  std::string off_time;
  std::string effects; // one letter a statement: c changed, s satisfied, u undone
};

void Check(const Row& row, const CorrectionSettings& settings = kSettings) {
  const ShiftList list = List(row.list);
  const EffectiveList effective = EffectiveShifts(list, Of(row.statements), settings);
  const EffectivePlayer* player = FindPlayer(effective, {"home", "17"});
  same(Shifts(player), row.shifts, row.name + ": the shifts");
  same(player ? Spans(player->off_time) : "no such player", row.off_time, row.name + ": the off-time");
  same(Effects(effective), row.effects, row.name + ": what each statement did");
}

void Rules() {
  const std::vector<Row> rows = {
      {"no statement leaves a list as it is",
       {{0, 60}, {90, 150}},
       {},
       "1:0-60 detected, 2:90-150 detected",
       "none",
       ""},

      // on
      {"an on over nothing makes a shift", {{0, 60}}, {On(100, 130)}, "1:0-60 detected, 2:100-130 added", "none", "c"},
      {"an on before the others is numbered where it stands",
       {{60, 120}},
       {On(10, 40)},
       "1:10-40 added, 2:60-120 detected",
       "none",
       "c"},
      {"an on over most of a shift confirms it and changes no shift",
       {{0, 60}},
       {On(0, 30)},
       "1:0-60 confirmed",
       "none",
       "s"},
      {"an on over less than half of a shift leaves it what it was",
       {{0, 60}},
       {On(0, 29)},
       "1:0-60 detected",
       "none",
       "s"},
      {"an on that reaches past a shift lengthens it", {{0, 60}}, {On(50, 80)}, "1:0-80 edited", "none", "c"},
      {"an on that lengthens a shift and covers half of the result confirms it",
       {{0, 60}},
       {On(20, 100)},
       "1:0-100 confirmed",
       "none",
       "c"},
      {"an on that touches a shift's end is joined to it", {{0, 60}}, {On(60, 70)}, "1:0-70 edited", "none", "c"},
      {"an on that touches a shift's start is joined to it", {{10, 60}}, {On(0, 10)}, "1:0-60 edited", "none", "c"},
      {"an on a millisecond away from a shift stands beside it",
       {{0, 60}},
       {Say(StatementKind::kOn, 60001, 70000)},
       "1:0-60 detected, 2:60001ms-70 added",
       "none",
       "c"},
      {"an on over a gap joins the two shifts beside it",
       {{0, 30}, {40, 70}},
       {On(30, 40)},
       "1:0-70 edited",
       "none",
       "c"},
      {"an on over three shifts joins all of them",
       {{0, 10}, {20, 30}, {40, 50}, {80, 90}},
       {On(5, 45)},
       "1:0-50 confirmed, 2:80-90 detected",
       "none",
       "c"},
      {"two ons that touch are one shift", {}, {On(0, 10), On(10, 20)}, "1:0-20 added", "none", "cc"},
      {"the same on twice changes nothing the second time", {}, {On(0, 10), On(0, 10)}, "1:0-10 added", "none", "cs"},
      {"an on inside the first of two shifts changes neither, whatever order they are kept in",
       {{0, 60}, {100, 160}},
       {On(10, 20)},
       "1:0-60 detected, 2:100-160 detected",
       "none",
       "s"},
      {"an on that joins two shifts of the list that lie over each other makes them one that is neither",
       {{10, 20}, {10, 60}},
       {On(12, 15)},
       "1:10-60 edited",
       "none",
       "c"},

      // off, scope span
      {"an off in the middle of a shift leaves two",
       {{0, 60}},
       {Off(20, 40)},
       "1:0-20 edited, 2:40-60 edited",
       "20-40",
       "c"},
      {"an off over the end of a shift ends it earlier", {{0, 60}}, {Off(47, 60)}, "1:0-47 edited", "47-60", "c"},
      {"an off over the start of a shift begins it later", {{0, 60}}, {Off(0, 13)}, "1:13-60 edited", "0-13", "c"},
      {"an off over a whole shift takes it out of the list, and the next moves up",
       {{0, 60}, {90, 150}},
       {Off(0, 60)},
       "1:90-150 detected",
       "0-60",
       "c"},
      {"an off wider than a shift takes it out too", {{10, 50}}, {Off(0, 60)}, "none", "0-60", "c"},
      {"an off cuts every shift it reaches",
       {{0, 30}, {40, 70}},
       {Off(20, 50)},
       "1:0-20 edited, 2:50-70 edited",
       "20-50",
       "c"},
      {"a piece of five seconds goes with the cut", {{0, 60}}, {Off(5, 60)}, "none", "5-60", "c"},
      {"a piece of six seconds stays", {{0, 60}}, {Off(6, 60)}, "1:0-6 edited", "6-60", "c"},
      {"a piece a millisecond under six seconds goes",
       {{0, 60}},
       {Say(StatementKind::kOffSpan, 5999, 60000)},
       "none",
       "5999ms-60",
       "c"},
      {"both pieces can go", {{0, 60}}, {Off(4, 57)}, "none", "4-57", "c"},
      {"a short piece a person spoke for stays", {{0, 60}}, {On(0, 60), Off(3, 60)}, "1:0-3 confirmed", "3-60", "sc"},
      {"a short piece a person spoke for half of stays, and one he spoke for less of goes",
       {{0, 60}},
       {On(2, 6), Off(4, 56)},
       "1:0-4 confirmed",
       "4-56",
       "sc"},
      {"a short piece a person spoke for two fifths of goes", {{0, 60}}, {On(0, 2), Off(5, 60)}, "none", "5-60", "sc"},
      {"what was said of a shift goes when the shift is dropped, and is not there for a later piece",
       {{0, 60}},
       {On(0, 60), Drop(0, 60), On(30, 60), Off(3, 60)},
       "none",
       "3-60",
       "sccc"},
      {"an off beside a shift changes nothing", {{0, 60}}, {Off(60, 90)}, "1:0-60 detected", "60-90", "s"},
      {"an off over nothing changes nothing and is still off-time", {}, {Off(10, 20)}, "none", "10-20", "s"},

      // off, scope shift
      {"a drop of a shift keeps it in the list",
       {{0, 60}, {90, 150}},
       {Drop(0, 60)},
       "1:0-60 dropped, 2:90-150 detected",
       "0-60",
       "c"},
      {"a drop that covers half of a shift drops it whole", {{0, 60}}, {Drop(30, 90)}, "1:0-60 dropped", "0-90", "c"},
      {"a drop that covers less than half of a shift cuts its span out",
       {{0, 60}},
       {Say(StatementKind::kOffShift, 30001, 90000)},
       "1:0-30001ms edited",
       "30001ms-90",
       "c"},
      {"a drop over two shifts drops the one it covers most of and cuts the other",
       {{0, 60}, {70, 170}},
       {Drop(0, 100)},
       "1:0-60 dropped, 2:100-170 edited",
       "0-100",
       "c"},
      {"a drop over two shifts it covers most of drops both",
       {{0, 60}, {70, 100}},
       {Drop(20, 90)},
       "1:0-60 dropped, 2:70-100 dropped",
       "0-100",
       "c"},
      {"a second drop of a dropped shift changes nothing",
       {{0, 60}},
       {Drop(0, 60), Drop(0, 60)},
       "1:0-60 dropped",
       "0-60",
       "cs"},
      {"an off over a dropped shift does not cut it",
       {{0, 60}},
       {Drop(0, 60), Off(20, 40)},
       "1:0-60 dropped",
       "0-60",
       "cs"},
      {"a drop beside a shift changes nothing", {{0, 60}}, {Drop(60, 120)}, "1:0-60 detected", "60-120", "s"},

      // the order of the file: a later statement wins where two speak of the same time
      {"an off after an on cuts what the on made",
       {},
       {On(0, 60), Off(20, 40)},
       "1:0-20 added, 2:40-60 added",
       "20-40",
       "cc"},
      {"an on after an off puts back what the off cut",
       {{0, 60}},
       {Off(20, 40), On(0, 60)},
       "1:0-60 confirmed",
       "none",
       "cc"},
      {"an on after an off over part of it leaves the rest off",
       {{0, 60}},
       {Off(20, 40), On(25, 30)},
       "1:0-20 edited, 2:25-30 confirmed, 3:40-60 edited",
       "20-25, 30-40",
       "cc"},
      {"a drop after a confirmation drops the shift",
       {{0, 60}},
       {On(0, 60), Drop(0, 60)},
       "1:0-60 dropped",
       "0-60",
       "sc"},

      // a drop and the word that follows it
      {"an on over a dropped shift takes it back whole",
       {{0, 60}},
       {Drop(0, 60), On(0, 60)},
       "1:0-60 confirmed",
       "none",
       "cc"},
      {"an on over half of a dropped shift takes it back whole",
       {{0, 60}},
       {Drop(0, 60), On(30, 60)},
       "1:0-60 confirmed",
       "none",
       "cc"},
      {"an on over less than half of a dropped shift stands beside it",
       {{0, 60}},
       {Drop(0, 60), On(50, 55)},
       "1:0-60 dropped, 2:50-55 confirmed",
       "0-50, 55-60",
       "cc"},
      {"an on that only touches a dropped shift does not take it back",
       {{0, 60}},
       {Drop(0, 60), On(60, 80)},
       "1:0-60 dropped, 2:60-80 added",
       "0-60",
       "cc"},
      {"an on takes a dropped shift back and joins what it touches",
       {{0, 60}, {70, 100}},
       {Drop(0, 60), On(20, 70)},
       "1:0-100 confirmed",
       "none",
       "cc"},

      // undone statements
      {"an undone statement is not applied",
       {{0, 60}},
       {Undone(Drop(0, 60)), Off(40, 60)},
       "1:0-40 edited",
       "40-60",
       "uc"},
  };
  for (const Row& row : rows)
    Check(row);
}

// The cases the rules were written for.
void Cases() {
  // A drop survives a new detection. The drop was said of the shift as it was, 10 to 70 s; the next detection
  // finds it from 9 to 71 s.
  Check({"a drop survives a detection two seconds longer", {{9, 71}}, {Drop(10, 70)}, "1:9-71 dropped", "9-71", "c"});
  Check({"and one two seconds shorter", {{11, 69}}, {Drop(10, 70)}, "1:11-69 dropped", "10-70", "c"});
  // A confirmation survives it too: the on joins the longer shift and still covers most of it.
  Check(
      {"a confirmation survives a detection two seconds longer",
       {{8, 70}},
       {On(10, 70)},
       "1:8-70 confirmed",
       "none",
       "s"});
  // A trim stays a trim: "he left earlier", an off over the last 13 s of a shift of 60 s. A detection that
  // ends the shift two seconds later leaves a piece under the minimum, which goes.
  Check({"a trim", {{0, 60}}, {Off(47, 60)}, "1:0-47 edited", "47-60", "c"});
  Check(
      {"a trim stays a trim after a detection two seconds longer",
       {{0, 62}},
       {Off(47, 60)},
       "1:0-47 edited",
       "47-60",
       "c"});
  // A long detected stay that holds a wrong shift: a new detection joins a dropped shift, 0 to 60 s, and a
  // real one, 90 to 150 s, into one stay. The old drop covers 40 % of it: not dropped, the span is cut out.
  Check({"a long stay that holds a dropped shift", {{0, 150}}, {Drop(0, 60)}, "1:60-150 edited", "0-60", "c"});
  // An off in the middle of a stay leaves two shifts, with off-time between them that no video joins across.
  Check({"an off in the middle of a stay", {{0, 60}}, {Off(25, 35)}, "1:0-25 edited, 2:35-60 edited", "25-35", "c"});
  // A drop taken back by a later word, and a short on inside a dropped shift, which does not take it back.
  Check({"a drop taken back", {{0, 60}}, {Drop(0, 60), On(0, 60)}, "1:0-60 confirmed", "none", "cc"});
  Check(
      {"a short on inside a dropped shift",
       {{0, 60}},
       {Drop(0, 60), On(50, 55)},
       "1:0-60 dropped, 2:50-55 confirmed",
       "0-50, 55-60",
       "cc"});
}

// A dropped shift keeps its place, so dropping does not renumber the shifts a person is looking at.
void Numbering() {
  const std::vector<Listed> list = {{0, 60}, {100, 160}, {200, 260}, {300, 360}};
  Check(
      {"the second of four dropped",
       list,
       {Drop(100, 160)},
       "1:0-60 detected, 2:100-160 dropped, 3:200-260 detected, 4:300-360 detected",
       "100-160",
       "c"});
  Check(
      {"then the fourth, by the number it still has",
       list,
       {Drop(100, 160), Drop(300, 360)},
       "1:0-60 detected, 2:100-160 dropped, 3:200-260 detected, 4:300-360 dropped",
       "100-160, 300-360",
       "cc"});
  // What renumbers: a shift added before others, and one cut in two.
  Check(
      {"an added shift moves the later ones up",
       list,
       {On(70, 90)},
       "1:0-60 detected, 2:70-90 added, 3:100-160 detected, 4:200-260 detected, 5:300-360 detected",
       "none",
       "c"});
  Check(
      {"a shift cut in two moves the later ones up",
       list,
       {Off(120, 140)},
       "1:0-60 detected, 2:100-120 edited, 3:140-160 edited, 4:200-260 detected, 5:300-360 detected",
       "120-140",
       "c"});
}

// Undo and redo are marks in the file: what is undone is skipped, and a redo clears the mark of the action
// that was undone last.
void UndoAndRedo() {
  const ShiftList list = List({{0, 60}, {100, 160}});
  const auto action = [](int64_t number, Statement statement, bool undone) {
    statement.action = number;
    statement.undone = undone;
    return statement;
  };
  // Two actions, both undone: the first gave a shift away (two statements), the second trimmed one.
  Corrections corrections =
      Of({action(1, Drop(0, 60), true), action(1, On(0, 60, "71"), true), action(2, Off(140, 160), true)});
  corrections.redo = {1, 2};
  expect(
      ValidateCorrections(corrections).ok(), "Two undone actions, both in the list of what was undone, are a document");
  EffectiveList effective = EffectiveShifts(list, corrections, kSettings);
  same(Shifts(FindPlayer(effective, {"home", "17"})), "1:0-60 detected, 2:100-160 detected", "two undone actions");
  expect(FindPlayer(effective, {"home", "71"}) == nullptr, "An undone on gives nobody a shift");
  same(Effects(effective), "uuu", "two undone actions: what each statement did");
  // A redo brings back the action that was undone last: the second.
  corrections.statements[2].undone = false;
  corrections.redo = {1};
  expect(ValidateCorrections(corrections).ok(), "After a redo the document still holds");
  effective = EffectiveShifts(list, corrections, kSettings);
  same(Shifts(FindPlayer(effective, {"home", "17"})), "1:0-60 detected, 2:100-140 edited", "after one redo");
  same(Effects(effective), "uuc", "after one redo: what each statement did");
  // A second redo brings back the first.
  corrections.statements[0].undone = corrections.statements[1].undone = false;
  corrections.redo.clear();
  effective = EffectiveShifts(list, corrections, kSettings);
  same(Shifts(FindPlayer(effective, {"home", "17"})), "1:0-60 dropped, 2:100-140 edited", "after two redos");
  same(Shifts(FindPlayer(effective, {"home", "71"})), "1:0-60 added", "after two redos, who was given the shift");
  same(Effects(effective), "ccc", "after two redos: what each statement did");
}

// A statement that changes no shift any more is satisfied, and it still holds.
void Satisfied() {
  // The detection no longer finds the shift that was dropped: the drop has nothing to do, and its time stays
  // off-time, so the next detection that finds a shift there loses it again.
  EffectiveList effective = EffectiveShifts(List({{100, 160}}), Of({Drop(0, 60)}), kSettings);
  same(Effects(effective), "s", "a drop of a shift the list no longer has");
  same(Spans(FindPlayer(effective, {"home", "17"})->off_time), "0-60", "its time is off-time all the same");
  // The detection now finds the shift a person added: the on has nothing to add, and the shift is confirmed.
  effective = EffectiveShifts(List({{0, 60, 0.3, true}}), Of({On(0, 60)}), kSettings);
  same(Effects(effective), "s", "an on over a shift the list now has");
  same(Shifts(FindPlayer(effective, {"home", "17"})), "1:0-60 confirmed", "the shift is spoken for");
  expect(FindPlayer(effective, {"home", "17"})->shifts[0].said_on_ms == 60000, "All of it is spoken for");
  // The detection now ends the shift where the trim put its end.
  effective = EffectiveShifts(List({{0, 47}}), Of({Off(47, 60)}), kSettings);
  same(Effects(effective), "s", "a trim of a shift that ends there already");
  same(Shifts(FindPlayer(effective, {"home", "17"})), "1:0-47 detected", "the shift is the list's own");
}

// Each state, and what a shift takes from the list's shifts it stands for.
void States() {
  const std::vector<Listed> listed = {{0, 60, 0.9, false, 7}, {100, 160, 0.4, true, 0}, {200, 260, 0.7, false}};
  for (const char* kind : {"detected", "imported"}) {
    const EffectiveList untouched = EffectiveShifts(List(listed, kind), Corrections{}, kSettings);
    const EffectivePlayer* player = FindPlayer(untouched, {"home", "17"});
    same(Shifts(player), std::string("1:0-60 ") + kind + ", 2:100-160 " + kind + ", 3:200-260 " + kind, kind);
    expect(
        player->shifts[0].confidence == 0.9 && !player->shifts[0].inferred && player->shifts[0].reads == 7 &&
            player->shifts[0].said_on_ms == 0,
        "An untouched shift has its own confidence, reads and mark");
    expect(
        player->shifts[1].confidence == 0.4 && player->shifts[1].inferred && player->shifts[1].reads == 0,
        "An inferred shift stays inferred");
    expect(!player->shifts[2].reads.has_value(), "A shift that states no reads has none");
    expect(player->role.empty() && player->side == "home" && player->number == "17", "The player is the list's");
  }
  // Joined: reads together, the lowest confidence, inferred only if all of them are.
  EffectiveList effective = EffectiveShifts(List(listed), Of({On(60, 100)}), kSettings);
  const EffectivePlayer* player = FindPlayer(effective, {"home", "17"});
  same(Shifts(player), "1:0-160 edited, 2:200-260 detected", "an on over the gap between two shifts");
  expect(
      player->shifts[0].confidence == 0.4 && !player->shifts[0].inferred && player->shifts[0].reads == 7 &&
          player->shifts[0].said_on_ms == 40000,
      "A joined shift has the lowest confidence, all the reads, and is inferred only if every part is");
  effective = EffectiveShifts(List({{0, 60, 0.5, true}, {70, 130, 0.6, true}}), Of({On(60, 70)}), kSettings);
  expect(FindPlayer(effective, {"home", "17"})->shifts[0].inferred, "Two inferred shifts joined are inferred");
  // Added: nothing of the list stands behind it.
  effective = EffectiveShifts(List(listed), Of({On(300, 330)}), kSettings);
  const EffectiveShift& added = FindPlayer(effective, {"home", "17"})->shifts[3];
  expect(
      added.state == ShiftState::kAdded && added.confidence == 1 && !added.inferred && !added.reads &&
          added.said_on_ms == 30000,
      "An added shift is sure, not inferred, and all of it is spoken for");
  // Cut: an edited piece takes what the shift it was cut from had.
  effective = EffectiveShifts(List(listed), Of({Off(120, 160)}), kSettings);
  const EffectiveShift& cut = FindPlayer(effective, {"home", "17"})->shifts[1];
  expect(
      cut.state == ShiftState::kEdited && cut.confidence == 0.4 && cut.inferred && cut.reads == 0 &&
          cut.said_on_ms == 0,
      "A cut shift keeps the confidence, the mark and the reads of the shift it was");
  // Dropped: no time of it is spoken for, whatever was said before.
  effective = EffectiveShifts(List(listed), Of({On(0, 60), Drop(0, 60)}), kSettings);
  const EffectiveShift& dropped = FindPlayer(effective, {"home", "17"})->shifts[0];
  expect(
      dropped.state == ShiftState::kDropped && dropped.said_on_ms == 0 && dropped.confidence == 0.9, "A dropped shift");
  // A word inside a dropped shift that takes less than half of it back stands beside it: the dropped shift
  // still has no time spoken for, and the word's own shift all of its own.
  effective = EffectiveShifts(List(listed), Of({Drop(0, 60), On(50, 55)}), kSettings);
  const EffectivePlayer* beside = FindPlayer(effective, {"home", "17"});
  same(
      Shifts(beside),
      "1:0-60 dropped, 2:50-55 confirmed, 3:100-160 detected, 4:200-260 detected",
      "a word in a dropped shift");
  expect(
      beside->shifts[0].said_on_ms == 0 && beside->shifts[1].said_on_ms == 5000,
      "No time of the dropped shift is spoken for; the five seconds beside it are");
  // A dropped shift that a later word takes back has only that word spoken for: not what was said in it before
  // it was dropped, not what was said and taken out again while it lay dropped, and not what was said in a
  // piece beside it that went.
  effective = EffectiveShifts(List({{0, 60}}), Of({On(40, 55), Drop(0, 36), On(0, 30)}), kSettings);
  const EffectivePlayer* back = FindPlayer(effective, {"home", "17"});
  same(Shifts(back), "1:0-60 confirmed", "a shift dropped and taken back");
  expect(back->shifts[0].said_on_ms == 30000, "What was said before the drop is not spoken for any more");
  effective = EffectiveShifts(List({{0, 60}}), Of({Drop(0, 60), On(40, 50), Off(40, 50), On(0, 30)}), kSettings);
  back = FindPlayer(effective, {"home", "17"});
  same(Shifts(back), "1:0-60 confirmed", "a shift taken back after a word in it was taken out");
  expect(back->shifts[0].said_on_ms == 30000, "A word that was taken out again is not spoken for");
  effective = EffectiveShifts(
      List({{0, 60}, {61, 121}}),
      Of({Drop(61, 121), Say(StatementKind::kOn, 60000, 62000), Off(0, 57), On(91, 121)}),
      kSettings);
  back = FindPlayer(effective, {"home", "17"});
  same(Shifts(back), "1:61-121 confirmed", "a shift taken back beside a piece that went");
  expect(back->shifts[0].said_on_ms == 30000, "What was said in a piece that went is not spoken for");
  // Two shifts of a list that lie over each other and that nothing touched each keep what is their own.
  effective = EffectiveShifts(List({{0, 60, 0.9, false, 7}, {30, 90, 0.4, true, 2}}), Corrections{}, kSettings);
  const EffectivePlayer* over = FindPlayer(effective, {"home", "17"});
  expect(
      over->shifts[0].confidence == 0.9 && !over->shifts[0].inferred && over->shifts[0].reads == 7 &&
          over->shifts[1].confidence == 0.4 && over->shifts[1].inferred && over->shifts[1].reads == 2,
      "Untouched shifts that overlap are each their own");
  // A shift put back exactly as it was by a person's word is not the list's untouched shift: a statement
  // moved its end, and an on lies in it.
  effective = EffectiveShifts(List(listed), Of({Off(40, 60), On(40, 60)}), kSettings);
  const EffectiveShift& restored = FindPlayer(effective, {"home", "17"})->shifts[0];
  expect(
      restored.state == ShiftState::kEdited && restored.start_ms == 0 && restored.end_ms == 60000 &&
          restored.said_on_ms == 20000,
      "A shift a person cut and put back is edited, with his word in it");
  for (const auto& [state, name] : std::vector<std::pair<ShiftState, std::string>>{
           {ShiftState::kDetected, "detected"},
           {ShiftState::kImported, "imported"},
           {ShiftState::kAdded, "added"},
           {ShiftState::kConfirmed, "confirmed"},
           {ShiftState::kEdited, "edited"},
           {ShiftState::kDropped, "dropped"}})
    same(ShiftStateName(state), name, "the name of a state");
}

// Players: the list's in the list's order, with their roles; then whoever statements alone gave a shift.
void Players() {
  ShiftList list = List({{0, 60}});
  Player goalie;
  goalie.side = "home";
  goalie.number = "30";
  goalie.role = "goalie";
  list.players.push_back(goalie);
  Player other;
  other.side = "away";
  other.number = "9";
  other.shifts.push_back({0, 45000});
  list.players.push_back(other);
  const Corrections corrections =
      Of({On(0, 60, "71"),
          Say(StatementKind::kOn, 5000, 9000, "u1"),
          Off(0, 10, "88"),
          [] {
            Statement away = On(10, 20, "12");
            away.side = "away";
            return away;
          }(),
          On(100, 110, "4")});
  const EffectiveList effective = EffectiveShifts(list, corrections, kSettings);
  std::string order;
  for (const EffectivePlayer& player : effective.players)
    order += player.side + ":" + player.number + (player.role.empty() ? "" : "(" + player.role + ")") + " ";
  same(order, "home:17 home:30(goalie) away:9 home:4 home:71 home:u1 away:12 ", "the order of the players");
  expect(FindPlayer(effective, {"home", "88"}) == nullptr, "A player whom statements give no shift is not listed");
  expect(FindPlayer(effective, {"away", "17"}) == nullptr, "A player is a side and a number");
  same(Shifts(FindPlayer(effective, {"away", "9"})), "1:0-45 detected", "another side's player with the same times");
  same(Shifts(FindPlayer(effective, {"home", "30"})), "none", "a goalie without shifts stays listed");
  same(Effects(effective), "ccscc", "what each statement did");
  // A statement speaks of its own player alone.
  same(
      Shifts(FindPlayer(effective, {"home", "17"})), "1:0-60 detected", "the neighbour of the players statements name");
  // Of two players only statements name, the home one stands first, whichever was named first and whatever
  // their numbers.
  Statement away = On(10, 20, "5");
  away.side = "away";
  const EffectiveList two = EffectiveShifts(List({}), Of({away, On(30, 40, "9")}), kSettings);
  order.clear();
  for (const EffectivePlayer& player : two.players)
    order += player.side + ":" + player.number + " ";
  same(order, "home:17 home:9 away:5 ", "home before away among the players statements name");
}

// The two settings: what share of a shift a drop has to cover, and how short a piece goes.
void Settings() {
  const CorrectionSettings strict{0.75, 0};
  Check(
      {"three quarters asked, two thirds covered: cut", {{0, 60}}, {Drop(0, 40)}, "1:40-60 edited", "0-40", "c"},
      strict);
  Check({"three quarters covered: dropped", {{0, 60}}, {Drop(0, 45)}, "1:0-60 dropped", "0-60", "c"}, strict);
  Check({"no shortest piece: a second stays", {{0, 60}}, {Off(1, 60)}, "1:0-1 edited", "1-60", "c"}, strict);
  Check(
      {"three quarters asked of an on that takes a drop back: two thirds do not",
       {{0, 60}},
       {Drop(0, 60), On(0, 40)},
       "1:0-60 dropped, 2:0-40 confirmed",
       "40-60",
       "cc"},
      strict);
  Check({"and three quarters do", {{0, 60}}, {Drop(0, 60), On(0, 45)}, "1:0-60 confirmed", "none", "cc"}, strict);
  // A share of nothing still asks that the on reaches the dropped shift: a millisecond of it is enough, a
  // word beside it is not.
  const CorrectionSettings any{0.0, 6000};
  Check(
      {"no share asked, an on beside the dropped shift",
       {{0, 60}},
       {Drop(0, 60), On(100, 110)},
       "1:0-60 dropped, 2:100-110 added",
       "0-60",
       "cc"},
      any);
  Check(
      {"no share asked, an on over its last millisecond",
       {{0, 60}},
       {Drop(0, 60), Say(StatementKind::kOn, 59999, 70000)},
       "1:0-70 edited",
       "none",
       "cc"},
      any);
  const CorrectionSettings long_pieces{0.5, 30000};
  Check({"a shortest piece of half a minute", {{0, 60}}, {Off(29, 31)}, "none", "29-31", "c"}, long_pieces);
  Check(
      {"a piece of exactly that stays", {{0, 61}}, {Off(30, 31)}, "1:0-30 edited, 2:31-61 edited", "30-31", "c"},
      long_pieces);
}

// A list may hold two shifts of one player that overlap; each is its own shift.
void OverlappingShifts() {
  Check(
      {"two shifts that overlap stay two", {{0, 60}, {50, 100}}, {}, "1:0-60 detected, 2:50-100 detected", "none", ""});
  Check({"an off cuts both", {{0, 60}, {50, 100}}, {Off(40, 70)}, "1:0-40 edited, 2:70-100 edited", "40-70", "c"});
  Check(
      {"a drop of the first cuts the second where its span reaches",
       {{0, 60}, {50, 100}},
       {Drop(0, 60)},
       "1:0-60 dropped, 2:60-100 edited",
       "0-60",
       "c"});
  Check({"an on inside both joins them", {{0, 60}, {50, 100}}, {On(52, 58)}, "1:0-100 edited", "none", "c"});
  // A drop whose span stops short of what the two share drops the first whole, and all of it is off-time, also
  // where the second lies over it.
  Check(
      {"a drop whose span stops short of the second leaves the second whole",
       {{0, 60}, {50, 100}},
       {Drop(0, 40)},
       "1:0-60 dropped, 2:50-100 detected",
       "0-60",
       "c"});
  // A later on elsewhere in the second is joined with it and takes back its own span. It speaks for none of
  // the dropped shift, so nothing of that comes back, whichever of the two statements stands first.
  Check(
      {"an on elsewhere in the second takes nothing of the drop back",
       {{0, 60}, {50, 100}},
       {Drop(0, 40), On(90, 95)},
       "1:0-60 dropped, 2:50-100 detected",
       "0-60",
       "cs"});
  Check(
      {"nor does it where it stands before the drop",
       {{0, 60}, {50, 100}},
       {On(90, 95), Drop(0, 40)},
       "1:0-60 dropped, 2:50-100 detected",
       "0-60",
       "sc"});
  // An on inside what the two share, too short to take the dropped shift back, takes back its span and no more
  // of the second shift.
  Check(
      {"an on inside what the two share takes back its own span",
       {{0, 60}, {50, 100}},
       {Drop(0, 40), On(52, 58)},
       "1:0-60 dropped, 2:50-100 detected",
       "0-52, 58-60",
       "cs"});
}

void Sets() {
  std::vector<Span> set;
  AddSpan(&set, 10, 20);
  AddSpan(&set, 40, 50);
  AddSpan(&set, 0, 5);
  same(Spans({{0, 5}, {10, 20}, {40, 50}}), Spans(set), "spans are kept in their order");
  AddSpan(&set, 20, 30);
  same(Spans(set), Spans({{0, 5}, {10, 30}, {40, 50}}), "a span that touches one is joined to it");
  AddSpan(&set, 5, 10);
  same(Spans(set), Spans({{0, 30}, {40, 50}}), "a span between two that it touches joins them");
  AddSpan(&set, 31, 39);
  same(Spans(set), Spans({{0, 30}, {31, 39}, {40, 50}}), "a span a millisecond from its neighbours stands alone");
  AddSpan(&set, 25, 45);
  same(Spans(set), Spans({{0, 50}}), "a span over several joins them all");
  AddSpan(&set, 60, 60);
  AddSpan(&set, 70, 65);
  same(Spans(set), Spans({{0, 50}}), "a span without a length is none");
  AddSpan(&set, 60, 70);
  same(Spans(set), Spans({{0, 50}, {60, 70}}), "a span after the last");

  expect(CoveredOf(set, 0, 100) == 60 && CoveredOf(set, 45, 65) == 10, "How much of a span a set covers");
  expect(CoveredOf(set, 50, 60) == 0 && CoveredOf(set, 100, 200) == 0, "What lies between the spans is not covered");
  expect(CoveredOf(set, 10, 20) == 10 && CoveredOf(set, 49, 51) == 1 && CoveredOf(set, 59, 61) == 1, "The edges");
  expect(CoveredOf({}, 0, 100) == 0, "An empty set covers nothing");

  RemoveSpan(&set, 10, 20);
  same(Spans(set), Spans({{0, 10}, {20, 50}, {60, 70}}), "a span cut out of the middle of one");
  RemoveSpan(&set, 45, 65);
  same(Spans(set), Spans({{0, 10}, {20, 45}, {65, 70}}), "a span cut out of two");
  RemoveSpan(&set, 0, 10);
  same(Spans(set), Spans({{20, 45}, {65, 70}}), "a whole span removed");
  RemoveSpan(&set, 45, 65);
  RemoveSpan(&set, 0, 20);
  RemoveSpan(&set, 70, 80);
  same(Spans(set), Spans({{20, 45}, {65, 70}}), "what touches a span takes nothing of it");
  RemoveSpan(&set, 30, 30);
  RemoveSpan(&set, 40, 25);
  same(Spans(set), Spans({{20, 45}, {65, 70}}), "a span without a length removes nothing");
  RemoveSpan(&set, 0, 100);
  same(Spans(set), "none", "everything removed");
}
} // namespace

int main() {
  Rules();
  Cases();
  Numbering();
  UndoAndRedo();
  Satisfied();
  States();
  Players();
  Settings();
  OverlappingShifts();
  Sets();
  if (ok)
    std::cout << "effective_shifts_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
