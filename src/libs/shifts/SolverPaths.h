#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverFront.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// Decoder T of the shift solver, "paths": who each tracked body is, and from each player's bodies his stays
// on the ice. Every tracker id is cut into segments wherever its box touches another box; an id's
// consecutive segments are chained; every segment gets a roster identity, or nobody's, from the numbers read
// on it, its colour and whether it stands still; a player's segments, in time order, become stays whose ends
// are set from the play. From its first results come the numbers the roster lacks and the listed numbers
// they replace, after which the list of identities is final for all three decoders.
// docs/shift-detection.md, "The solver".
namespace hm::shifts {

// The spacing of the ten-a-second tracks, in seconds.
inline constexpr double kSolverTrackStep = 0.1001;

// ---- Segments: pieces of tracker ids that hold one body. They depend on no roster.

// One entry a segment, ordered by tracker id and then by time.
struct SolverPathSegments {
  std::vector<uint64_t> id;
  // Its rows of the ten-a-second tracks, whether those rows are in contact with another box, and the times
  // of its first and its last row.
  std::vector<int64_t> rows;
  std::vector<bool> contact;
  std::vector<double> t0, t1;
  // Its rows that stand still, over its rows inside a play stretch (over 1 where it has none).
  std::vector<double> parked;
  // The id's segment before it, which it probably continues; -1 for an id's first. And how probably: 0 for
  // a segment without a parent.
  std::vector<int64_t> parent;
  std::vector<double> stay;
  // The segments in the order of their first rows' times, equal times in the segments' own order: a
  // parent stands before its children.
  std::vector<size_t> order;
  // Each look's segment; -1 for a look that has none.
  std::vector<int64_t> look_segment;

  size_t size() const {
    return id.size();
  }
};
absl::StatusOr<SolverPathSegments> CutPathSegments(
    const SolverEvidence& evidence,
    const SolverPathsSettings& settings,
    const SolverCancelled& cancelled = {});

// ---- Identities of the segments.

// The exact posteriors of a chain model. A node without a parent draws its identity from `prior`; a node
// with one copies its parent's identity with probability `stay[node]` and draws from `prior` otherwise.
// `evidence` holds, row by row, the logarithm of each node's evidence for each of `columns` identities, up
// to a constant a row; it becomes the posteriors, each row summing to 1. There is a row for each entry of
// `parent`, and at least one column. `order` lists the nodes, parents before children.
void ChainPosteriors(
    std::vector<double>* evidence,
    size_t columns,
    const std::vector<int64_t>& parent,
    const std::vector<double>& stay,
    const std::vector<double>& prior,
    const std::vector<size_t>& order);

// The weight of a read of a number by a reader, at the reader's floor and at the sure confidence.
struct SolverReadWeight {
  bool has = false;
  double floor = 0, sure = 0;
};
struct SolverPathBeliefs {
  // Nobody of the roster first (an official, anybody unlisted), then the front's identities in their order.
  size_t columns = 0;
  // A segment's posterior of each column, row by row; and the segment's looks that read the column's number.
  std::vector<double> posterior;
  std::vector<int32_t> reads;
  // A segment's colour: the summed log-odds of its looks inside the picture, bounded.
  std::vector<double> colour;
  // The weights the reads were taken with, by reader (pinned, stock) and number.
  std::array<std::array<SolverReadWeight, 100>, 2> weights{};

  double Posterior(size_t segment, size_t column) const {
    return posterior[segment * columns + column];
  }
  int32_t Reads(size_t segment, size_t column) const {
    return reads[segment * columns + column];
  }
  // The column a segment most probably is, the first of equals.
  size_t Best(size_t segment) const {
    return FirstMaximum(posterior.data() + segment * columns, columns);
  }
};
// Two passes: with the two-digit numbers alone; then with the one-digit numbers and 10 too, at weights
// measured in this game on the bodies the first pass is sure of.
absl::StatusOr<SolverPathBeliefs> InferPathIdentities(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathsSettings& settings,
    const SolverModel::Paths& model,
    const SolverCancelled& cancelled = {});

// ---- Numbers the roster lacks.

struct SolverDiscovery {
  SolverTeam team = SolverTeam::kA;
  int number = 0;
  int64_t looks = 0; // the stock reader's looks of it on bodies of the team's colour
  int64_t segments = 0; // the segments that hold two of them or more
  double explained = 0; // the share of them on bodies a listed number explains, to two decimals
  friend bool operator==(const SolverDiscovery& a, const SolverDiscovery& b) {
    return a.team == b.team && a.number == b.number && a.looks == b.looks && a.segments == b.segments &&
        a.explained == b.explained;
  }
};
// The two-digit numbers the stock reader keeps giving on bodies of one team's colour although that team
// does not list them and no listed number explains them: every candidate, by number and then team.
// Nothing without the stock reader, and nothing where `discover_min_looks` is 0.
std::vector<SolverDiscovery> DiscoverNumbers(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathBeliefs& beliefs,
    const SolverPathsSettings& settings);

// ---- Stays and shifts.

// A player's sightings joined: from the first one's start to the last one's end, and where the stay is
// taken to begin and to end once the play is known.
struct SolverPathStay {
  double first = 0, last = 0;
  double start = 0, end = 0;
  double p = 0; // the largest posterior among its segments
  int64_t reads = 0; // looks that read his number on them
};
// The stays of each of the front's identities, in time order; none for a goalie.
std::vector<std::vector<SolverPathStay>> PathStays(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathBeliefs& beliefs,
    const SolverPathsSettings& settings);

// A shift as decoder T sees it.
struct SolverPathShift {
  double start = 0, end = 0;
  double p = 0;
  int64_t reads = 0;
  friend bool operator==(const SolverPathShift& a, const SolverPathShift& b) {
    return a.start == b.start && a.end == b.end && a.p == b.p && a.reads == b.reads;
  }
};
// A player's stays as shifts: stays too short are dropped, and stays that touch or that only a stoppage
// separates are one shift.
std::vector<SolverPathShift> PathShifts(
    const std::vector<SolverPathStay>& stays,
    const SolverClock& clock,
    const SolverPathsSettings& settings);

// ---- Listed numbers that make room for the discovered ones.

struct SolverSkater {
  SolverTeam team = SolverTeam::kA;
  int number = 0;
  friend bool operator==(const SolverSkater& a, const SolverSkater& b) {
    return a.team == b.team && a.number == b.number;
  }
};
// For each number discovered on a team, the team's listed two-digit skater whom decoder T sees least, among
// those its shifts show for `replace_max_stay_s` or less in all: the fewest seconds first, then the fewest
// instants at which a look of the team's colour reads him, then the smaller number. A team each, in the
// order they are taken off; a discovered number is not taken off. `skaters` and `shifts` go together, entry
// for entry, and `front` is the one the shifts were made with.
std::array<std::vector<int>, 2> ReplacedNumbers(
    const SolverFront& front,
    const std::vector<SolverSkater>& skaters,
    const std::vector<std::vector<SolverPathShift>>& shifts,
    const std::vector<SolverDiscovery>& discovered,
    const SolverPathsSettings& settings);

// ---- The front end and decoder T together.

struct SolverPaths {
  // The front end for the final list of identities: the roster's, with the numbers discovered added at
  // its end and the listed numbers they replace taken out. Decoders P and L start from this.
  SolverFront front;
  // The numbers the roster lacked, in the order they were added, and the listed numbers taken off, a team each.
  std::vector<SolverDiscovery> discovered;
  std::array<std::vector<int>, 2> replaced;
  // The final identities that are no goalies, in their order.
  std::vector<SolverSkater> skaters;
  // Whether decoder T could run: there were tracks, play, somebody listed and looks.
  bool ran = false;
  // Decoder T's shifts of each skater; none for anybody where it did not run.
  std::vector<std::vector<SolverPathShift>> shifts;
};
// `evidence` has to outlive the result, whose front refers to it. InvalidArgument for a roster number that
// is not 0 to 99, and for a colour model without a solution, which a ridge above 0 rules out;
// FailedPrecondition for a reader or a band in use that the evidence does not know; Cancelled when
// `cancelled` said so.
absl::StatusOr<SolverPaths> SolvePaths(
    const SolverEvidence& evidence,
    const SolverRoster& roster,
    const SolverFrontSettings& front_settings,
    const SolverPathsSettings& paths_settings,
    const SolverModel& model,
    const SolverCancelled& cancelled = {});

// A skater's shifts of decoder T as a mask over the seconds grid.
std::vector<bool> PathMask(const std::vector<SolverPathShift>& shifts, int64_t seconds);

} // namespace hm::shifts
