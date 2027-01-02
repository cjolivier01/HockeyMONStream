#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"

// What a person is shown of a list to look at and to correct: which shifts are for review, which of a
// detector's candidates nobody has answered, what `list` says of one player, and the checks that find a
// wrong list fast. Nothing here reads a file. docs/shift-videos.md has each rule with what it is for.
namespace hm::shifts {

// How many skaters a side has on the ice at most: the game's rule, and what a detector assumes.
inline constexpr int kSkatersOnTheIce = 5;

// Whether a person is shown a shift to look at: nobody spoke for it or dropped it, and a player's video
// leaves it out, it is less sure than `shifts.review.below`, or no read of the number supports it.
bool ForReview(const EffectiveShift& shift, const VideoSettings& video, const ReviewSettings& review);

// A candidate of the list: what exactly one of a detector's decoders shows, and its vote therefore drops.
// It is no shift. Its number is its place among the player's candidates in the list, from 1, written `c3`:
// no statement moves it.
struct NumberedCandidate {
  int number = 0;
  const Candidate* candidate = nullptr; // of the list, which the caller keeps
};
// The candidates of a player that nobody has answered: less than half of each lies in a shift of his that
// stands or in his off-time. A person answers one with an `on` over it, after which a shift holds it, or
// with an `off`, after which his off-time does.
std::vector<NumberedCandidate> OpenCandidates(const Player& listed, const EffectivePlayer& player);

// What a person answered of a candidate.
enum class CandidateAnswer {
  kConfirmed, // it is him: an `on` of his covers it, and a shift of his holds it
  kDropped, // it is not him: an `off` of his covers it, and it lies in his off-time
  kGiven, // it is another player: the `off` of his that covers it was said with an `on` of that player over the same
          // span
};
// confirmed | dropped | given
const char* CandidateAnswerName(CandidateAnswer answer);

struct AnsweredCandidate {
  NumberedCandidate candidate; // with the number it had before it was answered: no statement moves it
  CandidateAnswer answer = CandidateAnswer::kConfirmed;
  // The action whose statement answered it, which is the newest applied statement of the player's that says
  // so and overlaps it. An undo of that action opens the candidate again, where no older statement answers it.
  int64_t action = 0;
  PlayerKey given_to; // of an answer `kGiven`: who got it; else empty
};
// The candidates of a player that a person answered, in the list's order: those that are not open
// (`OpenCandidates`) and that a statement of the player's, applied and not undone, overlaps and answers. It is
// a "no" where his off-time holds at least as much of the candidate as his standing shifts do, and a "yes"
// otherwise; the action is that of the newest such statement of the matching kind. A candidate that is
// neither open nor answered lies in a shift the list itself holds: nobody spoke of it. So a table shows a
// candidate a person said no to, with who said what when, and can take the word back: its number is the one
// `correct` resolves, whatever was said of it.
std::vector<AnsweredCandidate> AnsweredCandidates(
    const Player& listed,
    const EffectivePlayer& player,
    const Corrections& corrections);

// The list's player of an effective one; null for a player only statements name.
const Player* ListedPlayer(const ShiftList& list, const EffectivePlayer& player);

// The shifts of a game to look at, the least sure first; of two that are as sure, the earlier first, then
// home before away and the lower number as text.
struct ShiftToReview {
  const EffectivePlayer* player = nullptr; // of the effective list, which the caller keeps
  const EffectiveShift* shift = nullptr;
};
std::vector<ShiftToReview> ShiftsToReview(
    const EffectiveList& effective,
    const VideoSettings& video,
    const ReviewSettings& review);

// The open candidates of a game, the surest first; of two that are as sure, the earlier first, then home
// before away and the lower number as text. In a list that carries play, the candidates with no play in them
// come after all the others: they lie in an intermission or after the last whistle, where a decoder is as
// sure as anywhere and nobody gains time on the ice. In one game they were the 20 surest of 411.
struct CandidateToReview {
  const EffectivePlayer* player = nullptr;
  NumberedCandidate candidate;
  bool in_play = true; // some of it lies in the list's play, or the list carries none
};
std::vector<CandidateToReview> CandidatesToReview(const ShiftList& list, const EffectiveList& effective);

// What `list` says of one player.
struct PlayerSummary {
  size_t shifts = 0; // all of them, the dropped among them
  size_t dropped = 0;
  size_t in_video = 0; // what a player's video holds
  size_t uncertain = 0; // what stands and a player's video leaves out
  size_t unread = 0; // what stands and no read of the number supports: a guess
  size_t to_review = 0;
  size_t candidates = 0; // open ones
  // Of the shifts that stand, with what two of them share counted once: the time on the ice, how much of it
  // lies in the list's play, and how much of it lies in shifts a read of the number supports.
  int64_t on_ice_ms = 0, in_play_ms = 0, read_ms = 0;
};
PlayerSummary Summarize(
    const EffectivePlayer& player,
    const ShiftList& list,
    const VideoSettings& video,
    const ReviewSettings& review);

// What would make a list now: what a list is held to where the question is whether it is old.
struct ListMadeNow {
  std::string solver; // the solver's version, as this build has it
  std::string parameters_sha256; // what a solve records of the baseline's `shifts.solver` section, as it is now
  std::optional<int64_t> scanner; // the number of the scanner this build runs
};
// Whether a list was made with what would make it now. Unknown is an answer of its own: the list does not
// record it, as an import does not and a list of an earlier build may not, or nobody said what it is now. A
// list that is unknown is not old.
enum class MadeWith { kUnknown, kSame, kOther };
// unknown | same | other
const char* MadeWithName(MadeWith made);

// The checks that find a wrong list fast. Each is a question for a person, not a fault.
struct ListChecks {
  // Whether the list is old. Of another solver than this build's, of other solver settings than the
  // baseline's now, of evidence another scanner read than this build's: the three cost nothing, and `CheckList`
  // answers them where it is told what is now. Of other evidence than the game holds now: that costs a read of
  // the whole evidence file, so it is asked apart (`CheckListEvidence`, ShiftListAge.h) and has no value
  // until somebody asked.
  struct Made {
    MadeWith solver = MadeWith::kUnknown, settings = MadeWith::kUnknown, scanner = MadeWith::kUnknown;
    std::optional<MadeWith> evidence;
  } made_with;
  // Of what the list was made from. The name of its archive, where that was paired with the run on a person's
  // word, not by its name or by a receipt. And whether the game's roster has other numbers now than the roster
  // the list was made with, where the list records that roster and the game has one.
  std::string asserted_archive;
  bool roster_changed = false;
  // Of the roster, where a side lists players: a dressed skater without a shift, a player who is marked as
  // not dressed and has one, and a player of the list with a shift whom the side's roster lacks.
  std::vector<PlayerKey> without_shift, not_dressed_with_shift, not_on_roster;
  // A side with more skaters named than a side has on the ice, in play where the list carries play: how many
  // stretches, how long together, the longest, and the most skaters named at once.
  struct Crowded {
    std::string side;
    size_t stretches = 0;
    int64_t total_ms = 0;
    Span longest;
    int most = 0;
  };
  std::vector<Crowded> crowded;
  // A player back on the ice sooner than `shifts.video.merge_gap_seconds` after he left it: two shifts that
  // are most often one stay found in two parts.
  struct BackSoon {
    PlayerKey player;
    int first = 0, second = 0; // the two shifts' numbers
    int64_t gap_ms = 0;
  };
  std::vector<BackSoon> back_soon;
  // A stay of `shifts.review.long_shift_seconds` or more.
  struct LongShift {
    PlayerKey player;
    int shift = 0;
    int64_t length_ms = 0;
  };
  std::vector<LongShift> long_shifts;
};
// `roster` is null for a game without one. A goalie, the list's or the roster's, is not counted among a
// side's skaters, is not asked for a shift, and is not asked about a stay that is long or soon. `now` is what
// would make a list now (`MadeNow`, ShiftListAge.h); null: whether the list is old is not asked, and the three
// answers are unknown.
ListChecks CheckList(
    const ShiftList& list,
    const EffectiveList& effective,
    const Roster* roster,
    const VideoSettings& video,
    const ReviewSettings& review,
    const ListMadeNow* now = nullptr);
// The three answers of `ListChecks::made_with` that cost nothing, by themselves.
ListChecks::Made MadeWithOf(const ShiftList& list, const ListMadeNow& now);

// Whether two effective lists say the same of every player: the same shifts with the same states and the
// same time spoken for, and the same off-time. A correction after which they do changes nothing.
bool SameShifts(const EffectiveList& left, const EffectiveList& right);

} // namespace hm::shifts
