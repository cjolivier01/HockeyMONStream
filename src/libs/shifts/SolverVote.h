#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverLineup.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverPaths.h"
#include "hstream/src/libs/shifts/SolverPresence.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// The vote of the shift solver's three decoders, and the solver whole. Each decoder shows a skater in some
// seconds and not in others; none is a refinement of another, and their wrong seconds are different
// seconds. So a skater is shown in a second where at least two of the three show him, and what is shown,
// cleaned up, is his shifts. A shift gets a confidence: how probably he is on for most of its play. What
// exactly one decoder shows is no shift: it is kept as a candidate, which is where the time on the ice that
// nobody is named for mostly lies. docs/shift-detection.md, "The vote".
namespace hm::shifts {

// The version of the solver, which a shift list states. A change that makes the solver give other shifts
// for the same evidence, roster, settings and model gets another version.
inline constexpr char kSolverVersion[] = "solve-1";

// The skaters a team has on the ice. The solver always assumes as many: during a penalty one of the
// skaters it shows is not there.
inline constexpr int64_t kSolverSkatersOn = 5;

// The three decoders, in the order of their names.
enum class SolverDecoder { kLineup = 0, kPaths = 1, kPresence = 2 };
inline constexpr size_t kSolverDecoders = 3;
// lineup | paths | presence
const char* SolverDecoderName(SolverDecoder decoder);

// A piece of a mask over the seconds grid: the seconds from `start` up to and not including `end`.
struct SolverPiece {
  int64_t start = 0, end = 0;
  friend bool operator==(const SolverPiece& a, const SolverPiece& b) {
    return a.start == b.start && a.end == b.end;
  }
};
// The pieces of a mask, in time order: each run of seconds that are set.
std::vector<SolverPiece> MaskPieces(const std::vector<bool>& mask);

// ---- What the vote is taken on.

struct SolverBallots {
  // The seconds of the grid, and which of them are play.
  int64_t seconds = 0;
  std::vector<bool> play;
  // Whom the decoders speak of.
  std::vector<SolverSkater> skaters;
  // A decoder that could run has a mask a skater over the seconds of the grid, in the skaters' order; one
  // that could not has none, and no say.
  struct Decoder {
    bool ran = false;
    std::vector<std::vector<bool>> masks;
  };
  Decoder lineup, paths, presence;
  // Decoder P's probability that a skater is on, a skater's seconds one after the other; nothing where
  // decoder P did not run.
  std::vector<double> posterior;
  // Per skater, the second of each instant at which a look of his team's colour reads his number: the
  // instant's time rounded down, ascending.
  std::vector<std::vector<int64_t>> read_seconds;

  const Decoder& Of(SolverDecoder decoder) const {
    return decoder == SolverDecoder::kLineup ? lineup : decoder == SolverDecoder::kPaths ? paths : presence;
  }
};

// ---- What the vote says.

struct SolverVotedShift {
  int64_t start = 0, end = 0; // seconds of the grid
  // Over the shift's play seconds, or over all its seconds where it has none: the mean number of decoders
  // that show the skater, and decoder P's mean probability that he is on, which is 0.5 without decoder P.
  double votes = 0, posterior = 0;
  // The instants inside the shift at which a look of his team's colour reads his number.
  int64_t reads = 0;
  // How probably he is on for more than half of the shift's play seconds, by the model's weights.
  double confidence = 0;
  // No read supports it.
  bool inferred() const {
    return reads == 0;
  }
};

// What exactly one decoder shows of a skater and the vote therefore drops.
struct SolverCandidate {
  int64_t start = 0, end = 0;
  SolverDecoder decoder = SolverDecoder::kLineup;
  double posterior = 0;
  int64_t reads = 0;
  double confidence = 0;
};

// A stretch of play in which fewer skaters of a team are shown than a team has on the ice.
struct SolverUnnamed {
  SolverTeam team = SolverTeam::kA;
  int64_t start = 0, end = 0;
  // The mean number of places nobody is shown in, as a whole number.
  int64_t slots = 0;
};

struct SolverVote {
  int64_t seconds = 0;
  // The decoders that had a say, in the order of their names; and how many of them must show a skater.
  std::vector<SolverDecoder> decoders;
  int64_t needed = 0;
  // Per skater: the seconds he is shown in, his shifts and his candidates in time order, and whether no
  // look of his team's colour reads his number at any instant.
  std::vector<std::vector<bool>> shown;
  std::vector<std::vector<SolverVotedShift>> shifts;
  std::vector<std::vector<SolverCandidate>> candidates;
  std::vector<bool> never_read;
  // Team A's stretches, then team B's, each in time order.
  std::vector<SolverUnnamed> unnamed;
};

// The vote.
//   A skater's votes in a second are the decoders whose masks show him. He is shown where at least
//   `votes_needed` of them do, or all of them where fewer decoders had a say, and one at least; what is
//   shown is cleaned up (CleanedMask, with `merge_gap_s` and `min_shift_s`), and each piece is a shift.
//   A shift's confidence is the logistic of the model's bias, plus its weight for votes times the mean
//   votes less 2, plus its weight for the posterior times the mean posterior, plus its weight for reads
//   times the logarithm of one more than the reads, of which 20 stand for any more, plus its weight for a
//   number the readers are weak on where the skater's is one.
//   A candidate is a piece of `min_shift_s` seconds or more of what one decoder alone shows where the
//   skater is not shown; its confidence is the logistic of the model's bias for candidates, plus its
//   weight times the mean posterior, plus its weight for decoder P where that is the decoder.
//   A team's unnamed stretches are the runs of play seconds of `unnamed_min_s` seconds or more in which
//   fewer of its skaters are shown than a team has on; a team without a skater has none.
// The masks and the posterior have a value for each skater and second, and the read seconds an entry for
// each skater: the caller sees to it.
SolverVote TakeVote(const SolverBallots& ballots, const SolverVoteSettings& settings, const SolverModel::Vote& model);

// ---- The solver whole.

struct SolverSolution {
  // The front end for the final identities, with the numbers the roster lacked and those taken off it;
  // the skaters, whom every vector of the vote is in the order of; decoder T's own shifts.
  SolverPaths paths;
  SolverPresence presence;
  SolverLineup lineup;
  SolverVote vote;
};

// Called before each of the solver's four steps and when the last is through: `done` of `total`.
using SolverTold = std::function<void(int done, int total)>;

// The ballots the three decoders' results make.
SolverBallots SolverBallotsOf(
    const SolverPaths& paths,
    const SolverPresence& presence,
    const SolverLineup& lineup,
    const SolverVoteSettings& settings);

// Solves a run: the front end and decoder T once, with the numbers the roster lacks and the listed
// numbers they replace; then decoder P and decoder L once each on the final identities; then the vote.
// `evidence` has to outlive the result, whose front end refers to it. The statuses are the decoders':
// InvalidArgument for a roster, a setting or a model one of them cannot run with, FailedPrecondition for a
// reader or a band in use that the evidence does not know, Cancelled when `cancelled` said so.
absl::StatusOr<SolverSolution> SolveShifts(
    const SolverEvidence& evidence,
    const SolverRoster& roster,
    const SolverSettings& settings,
    const SolverModel& model,
    const SolverCancelled& cancelled = {},
    const SolverTold& told = {});

} // namespace hm::shifts
