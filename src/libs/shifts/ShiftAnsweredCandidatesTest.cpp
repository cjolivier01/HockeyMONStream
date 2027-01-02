// The candidates a person answered: which answer each has, which action gave it and to whom it was given, and
// that a candidate's number never moves: not with an answer, not with its undo, not with its redo. The
// statements are made as `correct` makes them, through the plan of a verb and the edits of the corrections'
// document, and read back from the bytes a save would write. Every player is made up.
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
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

// The baseline's values.
constexpr CorrectionSettings kCorrect{0.5, 6000};

Player Of(const std::string& side, const std::string& number, const std::vector<std::pair<int64_t, int64_t>>& shifts) {
  Player player;
  player.side = side;
  player.number = number;
  for (const auto& [start_s, end_s] : shifts) {
    Shift shift;
    shift.start_ms = start_s * 1000;
    shift.end_ms = end_s * 1000;
    player.shifts.push_back(shift);
  }
  return player;
}
Candidate Maybe(int64_t start_s, int64_t end_s) {
  Candidate candidate;
  candidate.start_ms = start_s * 1000;
  candidate.end_ms = end_s * 1000;
  candidate.confidence = 0.4;
  candidate.decoder = "presence";
  return candidate;
}
// home:17 with two shifts and four candidates, the last inside his second shift; away:9 with one shift.
ShiftList TheList() {
  ShiftList list;
  list.source.kind = "detected";
  list.bounds = "stay";
  Player first = Of("home", "17", {{0, 60}, {500, 560}});
  first.candidates = {Maybe(100, 140), Maybe(200, 230), Maybe(300, 360), Maybe(510, 540)};
  list.players = {first, Of("away", "9", {{0, 50}})};
  return list;
}

Statement Say(int64_t action, StatementKind kind, const std::string& player, int64_t start_s, int64_t end_s) {
  Statement statement;
  statement.action = action;
  statement.kind = kind;
  statement.side = player.substr(0, player.find(':'));
  statement.number = player.substr(player.find(':') + 1);
  statement.start_ms = start_s * 1000;
  statement.end_ms = end_s * 1000;
  statement.created_utc = "2027-01-01T00:00:00Z";
  return statement;
}

// What became of each of a player's candidates, as one text: `c1 open, c2 confirmed by 1, c3 given to away:9
// by 3, c4 in a shift`. Each candidate is said with the span the list has for its number.
std::string Rows(const ShiftList& list, const Corrections& corrections, const PlayerKey& key = {"home", "17"}) {
  const EffectiveList effective = EffectiveShifts(list, corrections, kCorrect);
  const EffectivePlayer* player = FindPlayer(effective, key);
  const Player* listed = player ? ListedPlayer(list, *player) : nullptr;
  if (!listed)
    return "no such player";
  const auto open = OpenCandidates(*listed, *player);
  const auto answered = AnsweredCandidates(*listed, *player, corrections);
  std::string text;
  for (size_t i = 0; i < listed->candidates.size(); ++i) {
    const int number = static_cast<int>(i) + 1;
    std::string what;
    size_t found = 0;
    for (const NumberedCandidate& row : open)
      if (row.number == number) {
        expect(row.candidate == &listed->candidates[i], "an open candidate is the list's of its number");
        what = "open";
        ++found;
      }
    for (const AnsweredCandidate& row : answered)
      if (row.candidate.number == number) {
        expect(row.candidate.candidate == &listed->candidates[i], "an answered candidate is the list's of its number");
        what = std::string(CandidateAnswerName(row.answer)) +
            (row.answer == CandidateAnswer::kGiven ? " to " + row.given_to.side + ":" + row.given_to.number : "") +
            " by " + std::to_string(row.action);
        expect(
            row.answer == CandidateAnswer::kGiven || (row.given_to.side.empty() && row.given_to.number.empty()),
            "only a candidate that was given names who got it");
        ++found;
      }
    // Open, answered, or held by a shift of the list's own: exactly one of the three.
    expect(found <= 1, "a candidate is open or answered, never both: c" + std::to_string(number));
    if (found == 0)
      what = "in a shift";
    text += (text.empty() ? "" : ", ") + ("c" + std::to_string(number)) + " " + what;
  }
  // The answered ones stand in the list's order.
  for (size_t i = 1; i < answered.size(); ++i)
    expect(answered[i - 1].candidate.number < answered[i].candidate.number, "answered candidates in the list's order");
  return text;
}

Corrections Of(const std::vector<Statement>& statements) {
  Corrections corrections;
  corrections.statements = statements;
  return corrections;
}

// ---- Each answer, from statements as they stand in a file.

void Answers() {
  const ShiftList list = TheList();
  const StatementKind on = StatementKind::kOn, off = StatementKind::kOffSpan, drop = StatementKind::kOffShift;
  same(Rows(list, {}), "c1 open, c2 open, c3 open, c4 in a shift", "nobody answered anything");
  // It is him: an `on` over it.
  same(
      Rows(list, Of({Say(1, on, "home:17", 100, 140)})),
      "c1 confirmed by 1, c2 open, c3 open, c4 in a shift",
      "a candidate a person confirmed");
  // It is not him: an `off` over it.
  same(
      Rows(list, Of({Say(1, off, "home:17", 200, 230)})),
      "c1 open, c2 dropped by 1, c3 open, c4 in a shift",
      "a candidate a person dropped");
  // It is another player: the `off` and, in the same action, an `on` of that player over the very span.
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(1, on, "away:9", 300, 360)})),
      "c1 open, c2 open, c3 given to away:9 by 1, c4 in a shift",
      "a candidate a person gave away");
  // An `on` of another player that is another action's, or over another span, gives nothing away.
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(2, on, "away:9", 300, 360)})),
      "c1 open, c2 open, c3 dropped by 1, c4 in a shift",
      "an `on` of another action is no gift");
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(1, on, "away:9", 300, 359)})),
      "c1 open, c2 open, c3 dropped by 1, c4 in a shift",
      "an `on` over another span is no gift");
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(1, on, "away:9", 301, 360)})),
      "c1 open, c2 open, c3 dropped by 1, c4 in a shift",
      "an `on` that begins elsewhere is no gift");
  // A statement of the player himself in the action is no gift to himself.
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(1, on, "home:17", 300, 360)})),
      "c1 open, c2 open, c3 confirmed by 1, c4 in a shift",
      "the player's own later `on` takes the candidate");
  // The one who got it is the other statement's player, whoever he is: the player of the same number on the
  // other side too.
  same(
      Rows(list, Of({Say(1, off, "home:17", 300, 360), Say(1, on, "away:17", 300, 360)})),
      "c1 open, c2 open, c3 given to away:17 by 1, c4 in a shift",
      "a gift to the player of his number on the other side");
  // Half of an action undone, as a file written by hand can have it: the half that stands is a no, and no gift.
  Statement kept_off = Say(1, off, "home:17", 300, 360), taken_on = Say(1, on, "away:9", 300, 360);
  taken_on.undone = true;
  same(
      Rows(list, Of({kept_off, taken_on})),
      "c1 open, c2 open, c3 dropped by 1, c4 in a shift",
      "a gift whose `on` was undone");
  // A shift a person dropped does not stand, though it is still among the player's shifts. Of a candidate
  // inside it, what was then said on is the part a shift holds, and the rest lies in the off-time the drop
  // left: here 10 s of a yes against 20 s of a no.
  same(
      Rows(list, Of({Say(1, drop, "home:17", 500, 560), Say(2, on, "home:17", 505, 520)})),
      "c1 open, c2 open, c3 open, c4 dropped by 1",
      "a candidate in a dropped shift of which a part was said on");
  // A gift that was undone is no gift: the statements of an undone action say nothing.
  Statement undone_off = Say(1, off, "home:17", 300, 360), undone_on = Say(1, on, "away:9", 300, 360);
  undone_off.undone = undone_on.undone = true;
  same(Rows(list, Of({undone_off, undone_on})), "c1 open, c2 open, c3 open, c4 in a shift", "an undone gift");
  // The newest statement that says so is the one that answered: a later word wins, and its action is named.
  same(
      Rows(list, Of({Say(1, off, "home:17", 200, 230), Say(2, on, "home:17", 200, 230)})),
      "c1 open, c2 confirmed by 2, c3 open, c4 in a shift",
      "a no that was taken back by a yes");
  same(
      Rows(list, Of({Say(1, on, "home:17", 200, 230), Say(2, off, "home:17", 200, 230)})),
      "c1 open, c2 dropped by 2, c3 open, c4 in a shift",
      "a yes that was taken back by a no");
  same(
      Rows(list, Of({Say(1, off, "home:17", 200, 230), Say(2, off, "home:17", 190, 240)})),
      "c1 open, c2 dropped by 2, c3 open, c4 in a shift",
      "two words that say no: the newer is named");
  // Half of it answered is answered, as for an open candidate; less is not.
  same(
      Rows(list, Of({Say(1, off, "home:17", 100, 120)})),
      "c1 dropped by 1, c2 open, c3 open, c4 in a shift",
      "half of a candidate refused");
  same(
      Rows(list, Of({Say(1, off, "home:17", 100, 119)})), "c1 open, c2 open, c3 open, c4 in a shift", "less than half");
  // A quarter taken and a quarter refused: answered, and a no where the off-time holds as much as the shifts.
  same(
      Rows(list, Of({Say(1, on, "home:17", 300, 315), Say(2, off, "home:17", 345, 360)})),
      "c1 open, c2 open, c3 dropped by 2, c4 in a shift",
      "as much refused as taken is a no");
  same(
      Rows(list, Of({Say(1, on, "home:17", 300, 316), Say(2, off, "home:17", 345, 360)})),
      "c1 open, c2 open, c3 confirmed by 1, c4 in a shift",
      "more taken than refused is a yes");
  // A word said of a span, with no number, answers what it covers.
  same(
      Rows(list, Of({Say(7, off, "home:17", 90, 240)})),
      "c1 dropped by 7, c2 dropped by 7, c3 open, c4 in a shift",
      "one `off` over two candidates");
  // A shift that was dropped: its time is off-time, and a candidate inside it is refused with it.
  same(
      Rows(list, Of({Say(3, drop, "home:17", 500, 560)})),
      "c1 open, c2 open, c3 open, c4 dropped by 3",
      "a candidate inside a shift a person dropped");
  // A shift the list holds over a candidate answers nothing: nobody spoke. Another player's words do not either.
  same(
      Rows(
          list,
          Of({Say(1, on, "home:8", 100, 140), Say(2, off, "away:17", 200, 230), Say(3, off, "away:9", 300, 360)})),
      "c1 open, c2 open, c3 open, c4 in a shift",
      "statements of other players answer nothing of his");
  // The words.
  same(CandidateAnswerName(CandidateAnswer::kConfirmed), "confirmed", "the word of a yes");
  same(CandidateAnswerName(CandidateAnswer::kDropped), "dropped", "the word of a no");
  same(CandidateAnswerName(CandidateAnswer::kGiven), "given", "the word of a gift");
  // A player without candidates has none answered.
  const EffectiveList effective = EffectiveShifts(list, {}, kCorrect);
  expect(
      AnsweredCandidates(list.players[1], *FindPlayer(effective, {"away", "9"}), {}).empty(),
      "a player without candidates");
}

// ---- A candidate's number does not move: across an answer, its undo and its redo, as `correct` makes them.

// The corrections as a save would write them after an edit of the tree, read back.
LoadedCorrections Saved(const LoadedCorrections& loaded, const json::Node& tree) {
  const auto text = PrintCorrectionsForSave(loaded, tree);
  expect(text.ok(), "the corrections print: " + Said(text.status()));
  LoadedCorrections next;
  if (!text.ok())
    return next;
  const auto parsed = ParseCorrections(*text);
  expect(parsed.ok(), "and read back: " + Said(parsed.status()));
  const auto document = json::Parse(*text);
  if (parsed.ok() && document.ok()) {
    next.corrections = *parsed;
    next.document = *document;
    next.sha256 = json::Sha256Hex(*text);
  }
  return next;
}

// One verb of a person on a candidate of home:17, planned against the list as it stands and appended.
LoadedCorrections Verb(
    const ShiftList& list,
    const LoadedCorrections& loaded,
    CorrectionVerb verb,
    int candidate,
    const PlayerKey& other = {}) {
  const EffectiveList effective = EffectiveShifts(list, loaded.corrections, kCorrect);
  const std::vector<PublishedVideo> videos;
  const VideoSettings video;
  CorrectionContext context;
  context.list = &list;
  context.list_name = "shifts-3";
  context.effective = &effective;
  context.videos = &videos;
  context.video = &video;
  CorrectionRequest request;
  request.verb = verb;
  request.player = {"home", "17"};
  request.handle = {true, candidate};
  request.other = other;
  request.created_utc = "2027-01-01T00:00:00Z";
  const auto plan = PlanCorrection(request, context);
  expect(plan.ok(), "a verb on c" + std::to_string(candidate) + " is planned: " + Said(plan.status()));
  if (!plan.ok())
    return loaded;
  // The span a number resolves to is the list's candidate of that number, whatever was said before.
  const Candidate& named = list.players[0].candidates[static_cast<size_t>(candidate) - 1];
  expect(
      plan->statements[0].start_ms == named.start_ms && plan->statements[0].end_ms == named.end_ms,
      "c" + std::to_string(candidate) + " resolves to the span the list has under that number");
  json::Node tree = CorrectionsTreeToEdit(loaded);
  AppendAction(&tree, loaded.corrections, plan->statements, list.clock);
  return Saved(loaded, tree);
}

void NumbersStay() {
  const ShiftList list = TheList();
  LoadedCorrections corrections;
  same(Rows(list, corrections.corrections), "c1 open, c2 open, c3 open, c4 in a shift", "before a word");

  // An answer: c2 is confirmed by action 1, and c1 and c3 keep their numbers.
  corrections = Verb(list, corrections, CorrectionVerb::kConfirm, 2);
  same(
      Rows(list, corrections.corrections),
      "c1 open, c2 confirmed by 1, c3 open, c4 in a shift",
      "after `--confirm c2`");
  // Its undo: c2 is open again, under its number.
  json::Node tree = CorrectionsTreeToEdit(corrections);
  auto action = UndoAction(&tree, corrections.corrections);
  expect(action.ok() && *action == 1, "the action is taken back");
  corrections = Saved(corrections, tree);
  same(Rows(list, corrections.corrections), "c1 open, c2 open, c3 open, c4 in a shift", "after its undo");
  // Its redo: answered again, by the same action.
  tree = CorrectionsTreeToEdit(corrections);
  action = RedoAction(&tree, corrections.corrections);
  expect(action.ok() && *action == 1, "the action is brought back");
  corrections = Saved(corrections, tree);
  same(Rows(list, corrections.corrections), "c1 open, c2 confirmed by 1, c3 open, c4 in a shift", "after its redo");

  // A no, and a gift: each under the number it had, each with the action that said it.
  corrections = Verb(list, corrections, CorrectionVerb::kDrop, 1);
  corrections = Verb(list, corrections, CorrectionVerb::kGive, 3, {"away", "9"});
  same(
      Rows(list, corrections.corrections),
      "c1 dropped by 2, c2 confirmed by 1, c3 given to away:9 by 3, c4 in a shift",
      "after a no and a gift");
  // The player who got it has no candidate of that number: the gift is a shift of his.
  same(Rows(list, corrections.corrections, {"away", "9"}), "", "the other player has no candidates");

  // A wrong no is taken back under the same number: `--confirm c1` resolves to the very span, and the newer
  // word is the answer.
  corrections = Verb(list, corrections, CorrectionVerb::kConfirm, 1);
  same(
      Rows(list, corrections.corrections),
      "c1 confirmed by 4, c2 confirmed by 1, c3 given to away:9 by 3, c4 in a shift",
      "a no taken back by a confirm of the same number");
  // Undo by undo, each candidate comes back under its number.
  for (const char* wanted :
       {"c1 dropped by 2, c2 confirmed by 1, c3 given to away:9 by 3, c4 in a shift",
        "c1 dropped by 2, c2 confirmed by 1, c3 open, c4 in a shift",
        "c1 open, c2 confirmed by 1, c3 open, c4 in a shift",
        "c1 open, c2 open, c3 open, c4 in a shift"}) {
    tree = CorrectionsTreeToEdit(corrections);
    expect(UndoAction(&tree, corrections.corrections).ok(), "an action is taken back");
    corrections = Saved(corrections, tree);
    same(Rows(list, corrections.corrections), wanted, "after one more undo");
  }
  // And redo by redo.
  for (const char* wanted :
       {"c1 open, c2 confirmed by 1, c3 open, c4 in a shift",
        "c1 dropped by 2, c2 confirmed by 1, c3 open, c4 in a shift",
        "c1 dropped by 2, c2 confirmed by 1, c3 given to away:9 by 3, c4 in a shift",
        "c1 confirmed by 4, c2 confirmed by 1, c3 given to away:9 by 3, c4 in a shift"}) {
    tree = CorrectionsTreeToEdit(corrections);
    expect(RedoAction(&tree, corrections.corrections).ok(), "an action is brought back");
    corrections = Saved(corrections, tree);
    same(Rows(list, corrections.corrections), wanted, "after one more redo");
  }
  // The list's candidates are where they were: nothing above wrote the list.
  const ShiftList again = TheList();
  for (size_t i = 0; i < list.players[0].candidates.size(); ++i)
    expect(
        list.players[0].candidates[i].start_ms == again.players[0].candidates[i].start_ms &&
            list.players[0].candidates[i].end_ms == again.players[0].candidates[i].end_ms,
        "a candidate's span is the list's");
}
} // namespace

int main() {
  Answers();
  NumbersStay();
  if (ok)
    std::cout << "shift_answered_candidates_test passed\n";
  return ok ? 0 : 1;
}
