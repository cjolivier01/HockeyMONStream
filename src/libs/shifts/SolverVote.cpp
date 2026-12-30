#include "hstream/src/libs/shifts/SolverVote.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace hm::shifts {
namespace {

// The reads a shift's confidence counts: more say no more.
constexpr int64_t kMostReadsCounted = 20;
// What decoder P's probability is taken to be where decoder P did not run.
constexpr double kNoPosterior = 0.5;

double Logistic(double x) {
  return 1.0 / (1.0 + std::exp(-x));
}

// The seconds of a piece that are play, or all its seconds where none is.
std::vector<int64_t> PlaySecondsOf(const SolverPiece& piece, const std::vector<bool>& play) {
  std::vector<int64_t> seconds;
  for (int64_t s = piece.start; s < piece.end; ++s)
    if (play[static_cast<size_t>(s)])
      seconds.push_back(s);
  if (seconds.empty())
    for (int64_t s = piece.start; s < piece.end; ++s)
      seconds.push_back(s);
  return seconds;
}

// Decoder P's mean probability over those seconds, added as the measured program's array library adds a
// row; 0.5 without decoder P.
double MeanPosterior(const SolverBallots& ballots, size_t skater, const std::vector<int64_t>& seconds) {
  if (ballots.posterior.empty())
    return kNoPosterior;
  std::vector<double> values;
  values.reserve(seconds.size());
  for (const int64_t s : seconds)
    values.push_back(ballots.posterior[skater * static_cast<size_t>(ballots.seconds) + static_cast<size_t>(s)]);
  return LineupSum(values.data(), values.size()) / static_cast<double>(values.size());
}

} // namespace

const char* SolverDecoderName(SolverDecoder decoder) {
  switch (decoder) {
    case SolverDecoder::kLineup:
      return "lineup";
    case SolverDecoder::kPaths:
      return "paths";
    case SolverDecoder::kPresence:
      return "presence";
  }
  return "";
}

std::vector<SolverPiece> MaskPieces(const std::vector<bool>& mask) {
  std::vector<SolverPiece> pieces;
  for (auto first = std::find(mask.begin(), mask.end(), true); first != mask.end();) {
    const auto past = std::find(first, mask.end(), false);
    pieces.push_back({first - mask.begin(), past - mask.begin()});
    first = std::find(past, mask.end(), true);
  }
  return pieces;
}

SolverVote TakeVote(const SolverBallots& ballots, const SolverVoteSettings& settings, const SolverModel::Vote& model) {
  const size_t seconds = static_cast<size_t>(std::max<int64_t>(ballots.seconds, 0));
  const size_t skaters = ballots.skaters.size();
  SolverVote vote;
  vote.seconds = static_cast<int64_t>(seconds);
  for (const SolverDecoder decoder : {SolverDecoder::kLineup, SolverDecoder::kPaths, SolverDecoder::kPresence})
    if (ballots.Of(decoder).ran)
      vote.decoders.push_back(decoder);
  // V3. With fewer decoders than the vote asks for, all that are there, and one at least.
  vote.needed =
      std::min<int64_t>(settings.votes_needed, std::max<int64_t>(1, static_cast<int64_t>(vote.decoders.size())));

  vote.shown.resize(skaters);
  vote.shifts.resize(skaters);
  vote.candidates.resize(skaters);
  vote.never_read.assign(skaters, false);
  const auto& confidence = model.confidence_weights;
  const auto& candidate_weights = model.candidate_weights;
  for (size_t i = 0; i < skaters; ++i) {
    // The decoders that show him, a second each.
    std::vector<int64_t> votes(seconds, 0);
    for (const SolverDecoder decoder : vote.decoders) {
      const std::vector<bool>& mask = ballots.Of(decoder).masks[i];
      for (size_t s = 0; s < seconds; ++s)
        votes[s] += mask[s] ? 1 : 0;
    }
    // The instants that read his number, a second each.
    std::vector<int64_t> reads(seconds, 0);
    for (const int64_t second : ballots.read_seconds[i])
      if (second >= 0 && second < vote.seconds)
        ++reads[static_cast<size_t>(second)];
    vote.never_read[i] = ballots.read_seconds[i].empty();
    const auto reads_in = [&reads](const SolverPiece& piece) {
      int64_t count = 0;
      for (int64_t s = piece.start; s < piece.end; ++s)
        count += reads[static_cast<size_t>(s)];
      return count;
    };

    std::vector<bool> enough(seconds, false);
    for (size_t s = 0; s < seconds; ++s)
      enough[s] = votes[s] >= vote.needed;
    vote.shown[i] = CleanedMask(enough, settings.merge_gap_s, settings.min_shift_s);

    // V4. Each piece of what is shown is a shift.
    const bool weak = IsWeakNumber(ballots.skaters[i].number);
    for (const SolverPiece& piece : MaskPieces(vote.shown[i])) {
      const std::vector<int64_t> counted = PlaySecondsOf(piece, ballots.play);
      SolverVotedShift shift;
      shift.start = piece.start;
      shift.end = piece.end;
      shift.reads = reads_in(piece);
      int64_t sum = 0;
      for (const int64_t s : counted)
        sum += votes[static_cast<size_t>(s)];
      shift.votes = static_cast<double>(sum) / static_cast<double>(counted.size());
      shift.posterior = MeanPosterior(ballots, i, counted);
      shift.confidence = Logistic(
          confidence.bias + confidence.votes_minus_2 * (shift.votes - 2.0) + confidence.posterior * shift.posterior +
          confidence.log1p_reads * std::log1p(static_cast<double>(std::min(shift.reads, kMostReadsCounted))) +
          confidence.weak_number * (weak ? 1.0 : 0.0));
      vote.shifts[i].push_back(shift);
    }

    // V5. What exactly one decoder shows where he is not shown: holes are not closed, short pieces go.
    for (const SolverDecoder decoder : vote.decoders) {
      const std::vector<bool>& mask = ballots.Of(decoder).masks[i];
      std::vector<bool> alone(seconds, false);
      for (size_t s = 0; s < seconds; ++s)
        alone[s] = mask[s] && votes[s] == 1 && !vote.shown[i][s];
      for (const SolverPiece& piece : MaskPieces(CleanedMask(alone, 0, settings.min_shift_s))) {
        SolverCandidate candidate;
        candidate.start = piece.start;
        candidate.end = piece.end;
        candidate.decoder = decoder;
        candidate.reads = reads_in(piece);
        candidate.posterior = MeanPosterior(ballots, i, PlaySecondsOf(piece, ballots.play));
        candidate.confidence = Logistic(
            candidate_weights.bias + candidate_weights.posterior * candidate.posterior +
            candidate_weights.by_presence * (decoder == SolverDecoder::kPresence ? 1.0 : 0.0));
        vote.candidates[i].push_back(candidate);
      }
    }
    // By start, and of two that start together the decoder whose name comes first.
    std::stable_sort(
        vote.candidates[i].begin(), vote.candidates[i].end(), [](const SolverCandidate& a, const SolverCandidate& b) {
          return a.start != b.start ? a.start < b.start : a.decoder < b.decoder;
        });
  }

  // V6. Per team, the play in which fewer of its skaters are shown than a team has on.
  for (const SolverTeam team : {SolverTeam::kA, SolverTeam::kB}) {
    std::vector<int64_t> missing(seconds, kSolverSkatersOn);
    bool any = false;
    for (size_t i = 0; i < skaters; ++i) {
      if (ballots.skaters[i].team != team)
        continue;
      any = true;
      for (size_t s = 0; s < seconds; ++s)
        missing[s] -= vote.shown[i][s] ? 1 : 0;
    }
    if (!any)
      continue;
    std::vector<bool> open(seconds, false);
    for (size_t s = 0; s < seconds; ++s)
      open[s] = missing[s] > 0 && ballots.play[s];
    for (const SolverPiece& piece : MaskPieces(open)) {
      if (static_cast<double>(piece.end - piece.start) < settings.unnamed_min_s)
        continue;
      int64_t sum = 0;
      for (int64_t s = piece.start; s < piece.end; ++s)
        sum += missing[static_cast<size_t>(s)];
      const double mean = static_cast<double>(sum) / static_cast<double>(piece.end - piece.start);
      vote.unnamed.push_back({team, piece.start, piece.end, static_cast<int64_t>(RoundHalfEven(mean))});
    }
  }
  return vote;
}

SolverBallots SolverBallotsOf(
    const SolverPaths& paths,
    const SolverPresence& presence,
    const SolverLineup& lineup,
    const SolverVoteSettings& settings) {
  const SolverEvidence& evidence = *paths.front.evidence;
  const size_t skaters = paths.skaters.size();
  SolverBallots ballots;
  ballots.seconds = SolverSeconds(evidence.instant_t);
  ballots.play = PlaySeconds(evidence.play, ballots.seconds);
  ballots.skaters = paths.skaters;
  // V1. Decoder T's and decoder L's stays as the seconds they cover; decoder P's seconds, cleaned up.
  ballots.paths.ran = paths.ran;
  ballots.presence.ran = presence.ran;
  ballots.lineup.ran = lineup.ran;
  for (size_t i = 0; i < skaters; ++i) {
    if (paths.ran)
      ballots.paths.masks.push_back(PathMask(paths.shifts[i], ballots.seconds));
    if (presence.ran)
      ballots.presence.masks.push_back(PresenceMask(presence, i, settings.merge_gap_s, settings.min_shift_s));
    if (lineup.ran)
      ballots.lineup.masks.push_back(SecondsMask(lineup.stays[i], ballots.seconds));
    std::vector<int64_t> read_seconds;
    for (const int64_t instant : OwnReadInstants(paths.front, paths.skaters[i].team, paths.skaters[i].number))
      read_seconds.push_back(static_cast<int64_t>(std::floor(evidence.instant_t[static_cast<size_t>(instant)])));
    ballots.read_seconds.push_back(std::move(read_seconds));
  }
  if (presence.ran)
    ballots.posterior = presence.posterior;
  return ballots;
}

absl::StatusOr<SolverSolution> SolveShifts(
    const SolverEvidence& evidence,
    const SolverRoster& roster,
    const SolverSettings& settings,
    const SolverModel& model,
    const SolverCancelled& cancelled,
    const SolverTold& told) {
  constexpr int kSteps = 4;
  const auto tell = [&told](int done) {
    if (told)
      told(done, kSteps);
  };
  SolverSolution solution;
  tell(0);
  auto paths = SolvePaths(evidence, roster, settings.front, settings.paths, model, cancelled);
  if (!paths.ok())
    return paths.status();
  solution.paths = std::move(*paths);
  tell(1);
  auto presence =
      SolvePresence(solution.paths.front, solution.paths.skaters, settings.presence, model.presence, cancelled);
  if (!presence.ok())
    return presence.status();
  solution.presence = std::move(*presence);
  tell(2);
  auto lineup = SolveLineup(solution.paths.front, settings.lineup, model.lineup, cancelled);
  if (!lineup.ok())
    return lineup.status();
  solution.lineup = std::move(*lineup);
  tell(3);
  if (cancelled && cancelled())
    return SolverStopped();
  solution.vote = TakeVote(
      SolverBallotsOf(solution.paths, solution.presence, solution.lineup, settings.vote), settings.vote, model.vote);
  tell(kSteps);
  return solution;
}

} // namespace hm::shifts
