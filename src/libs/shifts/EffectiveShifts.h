#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"

// A list's shifts as a person's statements leave them. This is how whatever shows a person shifts or cuts
// them reads a list: never without the game's corrections applied. (`hstream-shifts list` still prints a list
// as it was written; `video` reads through this.) The function is pure. A statement names a span of game time
// and no shift, so it is applied to whatever list is read, a later detection's too. Its span holds under any
// list: an `off`'s is off-time and an `on`'s is time on the ice, until a later statement says otherwise. A
// shift that an `off` of scope `shift` dropped is dropped under another list too while the statement covers
// `drop_share` of the shift it finds there. Where it finds the shift so much longer, or so far from where it
// was, that it covers less, the shift is not dropped: the statement cuts its span out of it, as an `off` of
// scope `span` does. docs/shift-videos.md has the rules with what each is for.
//
// For each player, from the list's shifts in game order, his statements that are not undone are applied in
// the order of the file:
//
//   on          Its span becomes time on the ice. It is joined into one shift with every shift it touches or
//               overlaps that is not dropped. A dropped shift of which it covers at least `drop_share` is
//               taken back whole and joined too; one it covers less of stays dropped, and the span stands
//               beside it as a shift of its own.
//   off, span   Its span is cut out of every shift that is not dropped, exactly. A piece that is left
//               shorter than `minimum_piece_ms` goes with it, unless `on` statements speak for at least half
//               of that piece: a person's word is no leftover of two detections.
//   off, shift  Every shift that is not dropped and of which the span covers at least `drop_share` is dropped
//               whole: it stays in the list, with its number, as dropped. From any other shift the span is
//               cut as above.
//
// A later statement wins where two speak of the same time, because it is applied later.
namespace hm::shifts {

// What became of a shift.
enum class ShiftState {
  kDetected, // a detection's shift that no statement changed
  kImported, // an import's shift that no statement changed
  kAdded, // it overlaps no shift of the list: it is there because a person said so
  kConfirmed, // it overlaps a shift of the list, and `on` statements speak for at least half of it
  kEdited, // it overlaps a shift of the list, is not confirmed, and a statement moved one of its ends
  kDropped, // a person said that the shift found here is not this player's
};
// detected | imported | added | confirmed | edited | dropped
const char* ShiftStateName(ShiftState state);

struct EffectiveShift {
  // Its place among all of the player's shifts in game order, from 1. A dropped shift keeps its place, so
  // dropping, confirming and giving away renumber nothing.
  int number = 0;
  int64_t start_ms = 0, end_ms = 0;
  ShiftState state = ShiftState::kDetected;
  // Of the list's shifts it overlaps: the lowest confidence, whether no read supports any of them, and their
  // reads together where one states them. A shift no statement changed has its own. An added shift, which
  // overlaps none, has confidence 1 and is not inferred.
  double confidence = 1;
  bool inferred = false;
  std::optional<int64_t> reads;
  // How much of it `on` statements speak for: time an `on` covers that no later `off` took. An `off` takes
  // what was said in its span, in the whole of a shift it drops, and in a short piece that goes with its cut.
  // So what was said in a shift before it was dropped does not come back when a later `on` takes the shift
  // back. 0 for a dropped shift.
  int64_t said_on_ms = 0;
};

struct EffectivePlayer {
  std::string side, number;
  std::string role; // the list's; empty for a player only statements name
  std::vector<EffectiveShift> shifts;
  // Every moment an `off` of his covers, with the whole of each shift one dropped, less what a later `on`
  // took back: ascending and apart. No video shows any of it.
  std::vector<Span> off_time;
};

// What a statement did when it was applied.
enum class StatementEffect {
  kUndone, // it is undone and was not applied
  kChanged, // it made, joined, lengthened, cut, removed or dropped a shift, or took one back
  // It changed no shift: the list as it stood agreed with it already. It is kept and still holds: its time is
  // spoken for, or is off-time, whatever a later list finds there.
  kSatisfied,
};

struct EffectiveList {
  // The list's players in the list's order, then the players that only statements gave a shift, home before
  // away and by number.
  std::vector<EffectivePlayer> players;
  // One for each statement of the corrections, in the order of the file.
  std::vector<StatementEffect> statements;
};

EffectiveList EffectiveShifts(
    const ShiftList& list,
    const Corrections& corrections,
    const CorrectionSettings& settings);

// The player of a key in an effective list; null where it holds none.
const EffectivePlayer* FindPlayer(const EffectiveList& effective, const PlayerKey& key);

// A set of game time, as an off-time is one: spans in ascending order that neither touch nor overlap. Adding
// a span joins it with what it touches; removing one cuts it out of what it overlaps; a span that ends at or
// before its start is none.
void AddSpan(std::vector<Span>* set, int64_t start_ms, int64_t end_ms);
void RemoveSpan(std::vector<Span>* set, int64_t start_ms, int64_t end_ms);
// How much of a span the set covers.
int64_t CoveredOf(const std::vector<Span>& set, int64_t start_ms, int64_t end_ms);

} // namespace hm::shifts
