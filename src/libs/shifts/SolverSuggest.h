#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// A roster from the evidence alone: which numbers each of the two teams wears, as far as the reads can say.
// It is no part of the solver: it makes a roster the solver then takes, for a game nobody typed one for, or
// for the side of one that nobody typed. The two sides are told apart by colour alone: the looks that carry a
// repeated read of a two-digit number are split in two by their sweaters' colour. A number is suggested for
// a side that shows it again and again, in several minutes of the game, unless it is another number of the
// side misread. It finds most of the numbers worn and a few nobody wore, and a goalie's number is among
// them: a person confirms it. docs/shift-detection.md, "Without a roster".
namespace hm::shifts {

struct SolverSuggestedNumber {
  int number = 0;
  // The sightings of it that count on its side, and the different minutes of the game they begin in.
  int64_t sightings = 0, minutes = 0;
  friend bool operator==(const SolverSuggestedNumber& a, const SolverSuggestedNumber& b) {
    return a.number == b.number && a.sightings == b.sightings && a.minutes == b.minutes;
  }
};

struct SolverSuggestion {
  // False where the evidence holds too few looks of repeated reads of two-digit numbers to tell two sides
  // apart: no side has a number then.
  bool found = false;
  // The two sides' numbers, each side's by falling sightings and then by rising number. Nothing says which
  // side is which team: with known numbers the first side is the one that holds more of them, and the
  // first of the two where both hold as many.
  std::array<std::vector<SolverSuggestedNumber>, 2> sides;
  // Whether known numbers said which side is the known team's: one side holds more of them than the other,
  // and it stands first. False where both hold as many of them, none among that, and without known
  // numbers: the order of the two sides then says nothing of a team.
  bool known_first = false;
};

// The steps, with the stock reader alone, from `confidence` on, whatever the solver's floor is:
//   1. Sightings, as decoder P makes them: the reads of one number on one tracker id that lie `chain_gap_s`
//      or less apart. A sighting counts when no other number is read more often on its id within
//      `contest_margin_s` of it, and it holds `min_reads` reads or more.
//   2. The looks of the counting sightings of two-digit numbers other than 10, as far as they have a whole
//      colour, each colour number standardised over them, are split in two: begun from the side of their
//      mean each lies on along the direction they vary most in, then each look to the nearer of the two
//      groups' means, until no look changes its group, for `rounds` rounds at most. With fewer such looks
//      than `min_looks` nothing is suggested. The direction is found by multiplying the looks' scatter into
//      its widest column, which misses it where that column stands across it (SolverSuggest.cpp,
//      `WidestDirection`): a made-up game can be so, and its first guess is then another.
//   3. Every look with a whole colour goes to the nearer of the two means; a sighting belongs to a side when
//      `side_share` of its looks that have one do.
//   4. A side's numbers, by falling count of its counting sightings: a number is taken with `min_sightings`
//      sightings that begin in `min_minutes` different minutes, a one-digit number or 10 with
//      `weak_min_sightings` in `weak_min_minutes`, unless a number the side shows in more sightings stands
//      on the tracker ids of `max_shared` of its sightings or more.
// `front` gives the bands a reader's text may come from; its readers and floors are not used. `known`, where
// it is given, holds the numbers of a team whose roster is known. FailedPrecondition for an evidence that
// does not know the stock reader or one of the bands.
absl::StatusOr<SolverSuggestion> SuggestRoster(
    const SolverEvidence& evidence,
    const SolverFrontSettings& front,
    const SolverSuggestSettings& settings,
    const std::vector<int>* known = nullptr);

} // namespace hm::shifts
