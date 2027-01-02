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
// detector's candidates nobody has answered, what `list` says of one player, the checks that find a wrong
// list fast, and which clock `list` shows the times of a list's shifts, candidates and checks on and a typed
// time is taken on. Nothing here reads a file. docs/shift-videos.md has each rule with what it is for.
namespace hm::shifts {

// How many skaters a side has on the ice at most: the game's rule, and what a detector assumes.
inline constexpr int kSkatersOnTheIce = 5;

// Where `list` counts the times of a list's shifts, candidates and checks from, and where a time a person
// types for a player of the list is counted from: the game time of the first picture of the list's own
// archive, where the list names that archive and states where it begins, since a position in it is what a
// player shows while the archive plays. No value for any other list, one that states where its run begins and
// names no archive among them: those times are game time. `list` prints by this where a shift and a candidate
// begin (`--player`, `--review`) and, among the checks of its default view, where the longest stretch with
// more skaters named than a side has begins and ends; `correct --player` takes a typed time by it, so the two
// count from one origin. The other times `list` prints do not go by it: where the archive or the run begins
// and the periods' line, both of the default view, are game time for every list, `--format times` prints
// positions in the archive a video of the player would be cut from, and `--format chapters` positions in a
// video.
std::optional<int64_t> ArchiveOriginMs(const ShiftList& list);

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

// The checks that find a wrong list fast. Each is a question for a person, not a fault.
struct ListChecks {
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
// side's skaters, is not asked for a shift, and is not asked about a stay that is long or soon.
ListChecks CheckList(
    const ShiftList& list,
    const EffectiveList& effective,
    const Roster* roster,
    const VideoSettings& video,
    const ReviewSettings& review);

// Whether two effective lists say the same of every player: the same shifts with the same states and the
// same time spoken for, and the same off-time. A correction after which they do changes nothing.
bool SameShifts(const EffectiveList& left, const EffectiveList& right);

} // namespace hm::shifts
