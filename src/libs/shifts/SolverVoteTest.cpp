// Holds the vote of the shift solver's decoders to its description, rule by rule, on masks made by hand: how
// many decoders must show a skater, what the clean-up closes and drops, which seconds a shift's votes and
// posterior are taken over, which reads it counts, each weight of its confidence, what a candidate is, and
// the stretches nobody is named for, each at the number where the rule turns. What the whole solver makes of
// the made-up games is shift_solver_test's.
// The confidences that are held to the bit (TheConfidence, TheCandidates) hold the library's
// -ffp-contract=off: a weight's product fused into the sum after it gives another confidence there.
// usage: solver_vote_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverVote.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "yaml-cpp/yaml.h"

namespace {
using namespace hm::shifts;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  if (++failures >= 200) {
    std::cerr << "200 expectations failed: the test stops here\n";
    std::exit(1);
  }
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  if (!value.ok()) {
    std::cerr << "FAILED: " << what << ": " << value.status().ToString() << '\n';
    std::exit(1);
  }
  return std::move(*value);
}
bool Near(double a, double b) {
  return std::fabs(a - b) <= 1e-15 * std::max(1.0, std::fabs(b));
}

// A mask from a text of 1 and 0, a second each; and back.
std::vector<bool> Mask(const std::string& text) {
  std::vector<bool> mask;
  for (const char c : text)
    mask.push_back(c == '1');
  return mask;
}
std::string Text(const std::vector<bool>& mask) {
  std::string text;
  for (const bool on : mask)
    text.push_back(on ? '1' : '0');
  return text;
}
std::string Pieces(const std::vector<SolverPiece>& pieces) {
  std::string text;
  for (const SolverPiece& piece : pieces)
    text += std::to_string(piece.start) + "-" + std::to_string(piece.end) + " ";
  return text;
}

// The vote's settings as the measured program had them: two votes, holes of three closed, pieces under
// five dropped, unnamed stretches from five seconds.
SolverVoteSettings Settings() {
  SolverVoteSettings settings;
  settings.votes_needed = 2;
  settings.merge_gap_s = 3;
  settings.min_shift_s = 5;
  settings.unnamed_min_s = 5;
  return settings;
}
// A model whose every weight is 0: a confidence of one half, until a case sets a weight.
SolverModel::Vote Flat() {
  return SolverModel::Vote();
}

// Ballots of one skater, team A number 17 unless said, over the seconds of the first mask: all play,
// nothing read, no posterior.
struct Ballots {
  SolverBallots ballots;
  explicit Ballots(size_t seconds, int number = 17) {
    ballots.seconds = static_cast<int64_t>(seconds);
    ballots.play.assign(seconds, true);
    ballots.skaters = {{SolverTeam::kA, number}};
    ballots.read_seconds.resize(1);
  }
  Ballots& Lineup(const std::string& mask) {
    ballots.lineup.ran = true;
    ballots.lineup.masks = {Mask(mask)};
    return *this;
  }
  Ballots& Paths(const std::string& mask) {
    ballots.paths.ran = true;
    ballots.paths.masks = {Mask(mask)};
    return *this;
  }
  Ballots& Presence(const std::string& mask) {
    ballots.presence.ran = true;
    ballots.presence.masks = {Mask(mask)};
    return *this;
  }
  Ballots& Play(const std::string& mask) {
    ballots.play = Mask(mask);
    return *this;
  }
  Ballots& Posterior(std::vector<double> values) {
    ballots.posterior = std::move(values);
    return *this;
  }
  Ballots& Reads(std::vector<int64_t> seconds) {
    ballots.read_seconds[0] = std::move(seconds);
    return *this;
  }
};

void ThePieces() {
  Expect(MaskPieces({}).empty(), "No second, no piece");
  Expect(MaskPieces(Mask("0000")).empty(), "Nothing set, no piece");
  Expect(Pieces(MaskPieces(Mask("1111"))) == "0-4 ", "All set is one piece, up to and not including its end");
  Expect(Pieces(MaskPieces(Mask("1001101"))) == "0-1 3-5 6-7 ", "Pieces at both ends and between");
  Expect(Pieces(MaskPieces(Mask("0110"))) == "1-3 ", "A piece inside");
  Expect(Pieces(MaskPieces(Mask("01"))) == "1-2 ", "A piece of the last second");
  Expect(
      std::string(SolverDecoderName(SolverDecoder::kLineup)) == "lineup" &&
          std::string(SolverDecoderName(SolverDecoder::kPaths)) == "paths" &&
          std::string(SolverDecoderName(SolverDecoder::kPresence)) == "presence",
      "The decoders' names, in the order of the names");
  Expect(
      SolverDecoder::kLineup < SolverDecoder::kPaths && SolverDecoder::kPaths < SolverDecoder::kPresence,
      "The decoders stand in the order of their names");
}

void HowManyMustShowHim() {
  const std::string on = "11111111", off = "00000000";
  // Three decoders: two must.
  {
    const SolverVote vote = TakeVote(Ballots(8).Lineup(on).Paths(on).Presence(off).ballots, Settings(), Flat());
    Expect(vote.needed == 2 && vote.decoders.size() == 3, "Of three decoders two must show him");
    Expect(Text(vote.shown[0]) == on, "Two of three show him: shown");
    Expect(
        vote.decoders ==
            std::vector<SolverDecoder>({SolverDecoder::kLineup, SolverDecoder::kPaths, SolverDecoder::kPresence}),
        "The decoders that had a say, by name");
    Expect(vote.seconds == 8, "The grid's seconds");
  }
  {
    const SolverVote vote = TakeVote(Ballots(8).Lineup(on).Paths(off).Presence(off).ballots, Settings(), Flat());
    Expect(Text(vote.shown[0]) == off && vote.shifts[0].empty(), "One of three shows him: not shown");
  }
  // Two decoders: both must. One decoder: it alone. None: nobody is shown.
  {
    const SolverVote vote = TakeVote(Ballots(8).Lineup(on).Presence(on).ballots, Settings(), Flat());
    Expect(vote.needed == 2 && Text(vote.shown[0]) == on, "Of two decoders both must show him");
    Expect(
        vote.decoders == std::vector<SolverDecoder>({SolverDecoder::kLineup, SolverDecoder::kPresence}),
        "A decoder that could not run has no say");
    const SolverVote one = TakeVote(Ballots(8).Lineup(on).Presence(off).ballots, Settings(), Flat());
    Expect(Text(one.shown[0]) == off, "One of two is not enough");
  }
  {
    const SolverVote vote = TakeVote(Ballots(8).Paths(on).ballots, Settings(), Flat());
    Expect(vote.needed == 1 && Text(vote.shown[0]) == on, "With one decoder at work, it alone shows him");
    Expect(vote.candidates[0].empty(), "And what it shows is no candidate");
  }
  {
    const SolverVote vote = TakeVote(Ballots(8).ballots, Settings(), Flat());
    Expect(vote.needed == 1 && vote.decoders.empty(), "With no decoder at work one would be needed");
    Expect(Text(vote.shown[0]) == off && vote.shifts[0].empty(), "And nobody is shown");
  }
  // The setting: one vote, three votes, three votes of two decoders.
  {
    SolverVoteSettings settings = Settings();
    settings.votes_needed = 1;
    const SolverVote one = TakeVote(Ballots(8).Lineup(off).Paths(on).Presence(off).ballots, settings, Flat());
    Expect(one.needed == 1 && Text(one.shown[0]) == on, "A vote of one: any decoder shows him");
    settings.votes_needed = 3;
    const SolverVote three = TakeVote(Ballots(8).Lineup(on).Paths(on).Presence(off).ballots, settings, Flat());
    Expect(three.needed == 3 && Text(three.shown[0]) == off, "A vote of three: two are not enough");
    const SolverVote all = TakeVote(Ballots(8).Lineup(on).Paths(on).Presence(on).ballots, settings, Flat());
    Expect(Text(all.shown[0]) == on, "A vote of three: all three show him");
    const SolverVote of_two = TakeVote(Ballots(8).Lineup(on).Presence(on).ballots, settings, Flat());
    Expect(of_two.needed == 2 && Text(of_two.shown[0]) == on, "A vote of three with two decoders asks for both");
  }
}

void TheCleanUpOfWhatIsShown() {
  // A hole of three seconds is closed, one of four is not; the two pieces of five stay.
  {
    const std::string two = "1111100011111", four = "11111000011111";
    const SolverVote closed = TakeVote(Ballots(13).Lineup(two).Paths(two).ballots, Settings(), Flat());
    Expect(Text(closed.shown[0]) == "1111111111111", "A hole of three seconds is closed");
    Expect(
        closed.shifts[0].size() == 1 && closed.shifts[0][0].start == 0 && closed.shifts[0][0].end == 13, "One shift");
    const SolverVote open = TakeVote(Ballots(14).Lineup(four).Paths(four).ballots, Settings(), Flat());
    Expect(Text(open.shown[0]) == four && open.shifts[0].size() == 2, "A hole of four seconds stays: two shifts");
    Expect(open.shifts[0][1].start == 9 && open.shifts[0][1].end == 14, "The second shift from its first second on");
  }
  // A piece of five seconds stays, one of four is dropped.
  {
    const SolverVote five = TakeVote(Ballots(7).Lineup("0111110").Paths("0111110").ballots, Settings(), Flat());
    Expect(Text(five.shown[0]) == "0111110" && five.shifts[0].size() == 1, "A piece of five seconds is a shift");
    const SolverVote four = TakeVote(Ballots(7).Lineup("0111100").Paths("0111100").ballots, Settings(), Flat());
    Expect(Text(four.shown[0]) == "0000000" && four.shifts[0].empty(), "A piece of four seconds is none");
    // What the vote drops for being short is no candidate either: two decoders showed it.
    Expect(four.candidates[0].empty(), "And no candidate: two decoders showed it");
  }
  // Two short pieces a short hole apart are one shift: the hole is closed before the short are dropped.
  {
    const std::string mask = "1110011";
    const SolverVote vote = TakeVote(Ballots(7).Lineup(mask).Paths(mask).ballots, Settings(), Flat());
    Expect(Text(vote.shown[0]) == "1111111", "Holes are closed before short pieces are dropped");
  }
  // The settings: a hole of one closed and no more; a piece of two kept.
  {
    SolverVoteSettings settings = Settings();
    settings.merge_gap_s = 1;
    settings.min_shift_s = 2;
    const std::string mask = "110110011010";
    const SolverVote vote = TakeVote(Ballots(12).Lineup(mask).Paths(mask).ballots, settings, Flat());
    Expect(Text(vote.shown[0]) == "111110011110", "The clean-up takes the vote's own gap and shortest piece");
  }
  // The seconds are the agreeing seconds: where the two decoders show other seconds, nothing is shown.
  {
    const SolverVote vote = TakeVote(Ballots(10).Lineup("1111100000").Paths("0000011111").ballots, Settings(), Flat());
    Expect(Text(vote.shown[0]) == "0000000000", "Two decoders that show other seconds show nothing together");
    Expect(
        vote.candidates[0].size() == 2 && vote.candidates[0][0].decoder == SolverDecoder::kLineup &&
            vote.candidates[0][1].decoder == SolverDecoder::kPaths,
        "Each one's seconds are a candidate, in time order");
  }
}

void WhatAShiftSays() {
  // Votes and posterior over the play seconds: seconds 2 to 5 of a shift from 0 to 8.
  {
    Ballots made(8);
    made.Lineup("11111111").Paths("11111111").Presence("00110000").Play("00111100");
    made.Posterior({0.9, 0.9, 0.5, 0.25, 0.75, 1.0, 0.1, 0.1});
    const SolverVote vote = TakeVote(made.ballots, Settings(), Flat());
    Expect(vote.shifts[0].size() == 1, "One shift");
    const SolverVotedShift& shift = vote.shifts[0][0];
    Expect(shift.start == 0 && shift.end == 8, "The shift runs into the stoppages beside its play");
    Expect(shift.votes == 2.5, "The mean votes over the shift's play seconds: 3, 3, 2 and 2");
    Expect(shift.posterior == 0.625, "The mean posterior over the shift's play seconds");
    Expect(shift.confidence == 0.5, "With every weight at 0 the confidence is one half");
  }
  // A shift without a play second: over all its seconds.
  {
    Ballots made(8);
    made.Lineup("11111111").Paths("11111100").Presence("11000000").Play("00000000");
    made.Posterior({1, 1, 0, 0, 0, 0, 0.5, 0.5});
    const SolverVote vote = TakeVote(made.ballots, Settings(), Flat());
    Expect(vote.shifts[0].size() == 1 && vote.shifts[0][0].end == 6, "A shift of six seconds without play");
    Expect(vote.shifts[0][0].votes == 14.0 / 6.0, "Its votes over all its seconds");
    Expect(vote.shifts[0][0].posterior == 2.0 / 6.0, "Its posterior over all its seconds");
  }
  // One play second is enough to count that second alone.
  {
    Ballots made(8);
    made.Lineup("11111111").Paths("11111111").Presence("00000001").Play("00000001");
    made.Posterior({0, 0, 0, 0, 0, 0, 0, 0.75});
    const SolverVote vote = TakeVote(made.ballots, Settings(), Flat());
    Expect(vote.shifts[0][0].votes == 3.0 && vote.shifts[0][0].posterior == 0.75, "One play second counts alone");
  }
  // Without decoder P the posterior is one half.
  {
    const SolverVote vote = TakeVote(Ballots(6).Lineup("111111").Paths("111111").ballots, Settings(), Flat());
    Expect(vote.shifts[0][0].posterior == 0.5 && vote.shifts[0][0].votes == 2.0, "No decoder P: a posterior of 0.5");
  }
  // Reads: the instants of the shift's seconds, its first among them and the second after its last not.
  {
    Ballots made(12);
    made.Lineup("001111110000").Paths("001111110000").Reads({1, 2, 2, 5, 7, 8, 11, 12, 400, -3});
    const SolverVote vote = TakeVote(made.ballots, Settings(), Flat());
    const SolverVotedShift& shift = vote.shifts[0][0];
    Expect(shift.start == 2 && shift.end == 8, "The shift");
    Expect(shift.reads == 4, "Reads in its seconds 2, 2, 5 and 7 count; those in 1 and 8 do not");
    Expect(!shift.inferred() && !vote.never_read[0], "A shift with a read is not inferred");
  }
  {
    Ballots made(8);
    made.Lineup("11111111").Paths("11111111").Reads({9});
    const SolverVote vote = TakeVote(made.ballots, Settings(), Flat());
    Expect(vote.shifts[0][0].reads == 0 && vote.shifts[0][0].inferred(), "No read inside it: inferred");
    Expect(!vote.never_read[0], "A skater read outside the grid is not one who is never read");
    const SolverVote never = TakeVote(Ballots(8).Lineup("11111111").Paths("11111111").ballots, Settings(), Flat());
    Expect(never.never_read[0], "No read at all: never read");
  }
}

void TheConfidence() {
  const std::string on = "11111111";
  const auto confidence = [&](const SolverModel::Vote& model, Ballots& made) {
    return TakeVote(made.ballots, Settings(), model).shifts[0][0].confidence;
  };
  const auto logistic = [](double x) { return 1.0 / (1.0 + std::exp(-x)); };
  // The bias alone.
  {
    SolverModel::Vote model;
    model.confidence_weights.bias = -0.5;
    Ballots made(8);
    made.Lineup(on).Paths(on);
    Expect(Near(confidence(model, made), logistic(-0.5)), "The bias");
    Expect(Near(confidence(model, made), 0.37754066879814546), "The logistic of the bias, as a number");
  }
  // The votes less two: two votes add nothing, three add the weight, two and a half its half.
  {
    SolverModel::Vote model;
    model.confidence_weights.votes_minus_2 = 2;
    Ballots two(8), three(8), between(8);
    two.Lineup(on).Paths(on).Presence("00000000");
    three.Lineup(on).Paths(on).Presence(on);
    between.Lineup(on).Paths(on).Presence("11110000");
    Expect(confidence(model, two) == 0.5, "Two votes: nothing is added");
    Expect(Near(confidence(model, three), logistic(2.0)), "Three votes: the weight once");
    Expect(Near(confidence(model, between), logistic(1.0)), "Two and a half: half the weight");
  }
  // The posterior.
  {
    SolverModel::Vote model;
    model.confidence_weights.posterior = 4;
    Ballots made(8);
    made.Lineup(on).Paths(on).Presence(on).Posterior({0.25, 0.25, 0.25, 0.25, 0.25, 0.25, 0.25, 0.25});
    Expect(Near(confidence(model, made), logistic(1.0)), "The weight times the mean posterior");
    Ballots without(8);
    without.Lineup(on).Paths(on);
    Expect(Near(confidence(model, without), logistic(2.0)), "Without decoder P the weight times one half");
  }
  // The reads: the logarithm of one more, of which 20 stand for any more.
  {
    SolverModel::Vote model;
    model.confidence_weights.log1p_reads = 1;
    const auto with = [&](int64_t reads) {
      Ballots made(8);
      made.Lineup(on).Paths(on).Reads(std::vector<int64_t>(static_cast<size_t>(reads), 3));
      return confidence(model, made);
    };
    Expect(with(0) == 0.5, "No read adds nothing");
    Expect(Near(with(1), logistic(std::log(2.0))), "One read adds the logarithm of two");
    Expect(Near(with(1), 2.0 / 3.0), "Which makes two thirds");
    Expect(Near(with(19), logistic(std::log(20.0))), "Nineteen reads");
    Expect(Near(with(20), logistic(std::log(21.0))), "Twenty reads");
    Expect(with(21) == with(20) && with(500) == with(20), "More than twenty say no more");
    Expect(with(19) < with(20), "Twenty say more than nineteen");
  }
  // A number the readers are weak on: one digit, and 10.
  {
    SolverModel::Vote model;
    model.confidence_weights.weak_number = -1;
    for (const auto& [number, weak] :
         {std::pair{7, true}, std::pair{0, true}, std::pair{10, true}, std::pair{11, false}, std::pair{99, false}}) {
      Ballots made(8, number);
      made.Lineup(on).Paths(on);
      Expect(
          Near(confidence(model, made), weak ? logistic(-1.0) : 0.5),
          "The weight of a weak number, for " + std::to_string(number));
    }
  }
  // All of them together, as the measured program adds them.
  {
    SolverModel::Vote model;
    model.confidence_weights = {-0.6545, 1.8984, 1.8111, 0.5218, -0.6273};
    Ballots made(8, 7);
    made.Lineup(on).Paths(on).Presence("11111100").Reads({0, 1, 2});
    made.Posterior({0.9, 0.9, 0.9, 0.9, 0.5, 0.5, 0.25, 0.25});
    const double votes = 2.75, posterior = 5.1 / 8;
    const double sum = -0.6545 + 1.8984 * (votes - 2.0) + 1.8111 * posterior + 0.5218 * std::log1p(3.0) + -0.6273;
    const SolverVote vote = TakeVote(made.ballots, Settings(), model);
    Expect(vote.shifts[0][0].votes == votes, "The votes of the whole case");
    Expect(Near(vote.shifts[0][0].posterior, posterior), "The posterior of the whole case");
    Expect(Near(vote.shifts[0][0].confidence, logistic(sum)), "Every weight together");
  }
  // To the bit: the bias, then each weight's product added by itself, in that order, from the shift's own
  // votes and posterior. The second weights were looked for: with them each of the three products that is
  // not by one or nothing, fused alone into the sum after it, gives another confidence; with the measured
  // program's the votes' and the posterior's do.
  {
    const std::array<std::array<double, 5>, 2> weights = {
        {{-0.6545, 1.8984, 1.8111, 0.5218, -0.6273}, {1.1, -1.9, 0.8, -2.3, -0.4}}};
    for (const auto& w : weights) {
      SolverModel::Vote model;
      model.confidence_weights = {w[0], w[1], w[2], w[3], w[4]};
      Ballots made(8, 7);
      made.Lineup(on).Paths(on).Presence("11111100").Reads({0, 1, 2});
      made.Posterior({0.9, 0.9, 0.9, 0.9, 0.5, 0.5, 0.25, 0.25});
      const SolverVotedShift shift = TakeVote(made.ballots, Settings(), model).shifts[0][0];
      Expect(
          shift.confidence ==
              logistic(
                  w[0] + w[1] * (shift.votes - 2.0) + w[2] * shift.posterior + w[3] * std::log1p(3.0) + w[4] * 1.0),
          "Every weight together, to the bit, at a bias of " + std::to_string(w[0]));
    }
  }
}

void TheCandidates() {
  SolverModel::Vote model;
  model.candidate_weights = {-1.0, 2.0, -0.5};
  const auto logistic = [](double x) { return 1.0 / (1.0 + std::exp(-x)); };
  // What one decoder alone shows where he is not shown, five seconds or more.
  {
    Ballots made(12);
    made.Lineup("111111000000").Paths("000000000000").Presence("000000111110");
    made.Posterior({0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.25, 0.25, 0.25, 0.25, 0.25, 0.25});
    made.Reads({0, 6, 6, 11});
    const SolverVote vote = TakeVote(made.ballots, Settings(), model);
    Expect(vote.shifts[0].empty(), "No shift");
    Expect(vote.candidates[0].size() == 2, "Two candidates");
    const SolverCandidate& first = vote.candidates[0][0];
    const SolverCandidate& second = vote.candidates[0][1];
    Expect(first.start == 0 && first.end == 6 && first.decoder == SolverDecoder::kLineup, "Decoder L's");
    Expect(second.start == 6 && second.end == 11 && second.decoder == SolverDecoder::kPresence, "Decoder P's");
    Expect(first.reads == 1 && second.reads == 2, "A candidate's reads are those of its seconds");
    Expect(first.posterior == 0.5 && second.posterior == 0.25, "A candidate's posterior over its play seconds");
    Expect(Near(first.confidence, logistic(-1.0 + 2.0 * 0.5)), "A candidate's confidence: the bias and the posterior");
    Expect(Near(second.confidence, logistic(-1.0 + 2.0 * 0.25 - 0.5)), "And what decoder P's own are worth less");
    // To the bit, with weights and posteriors that are not whole: the bias, then the posterior's product
    // added by itself, then what decoder P's own are worth less. The weights were looked for: with each of
    // them the posterior's product, fused into the sum after it, gives both candidates another confidence.
    for (const auto& w : {std::array<double, 3>{-0.2, 1.8, -1.9}, std::array<double, 3>{0.8, -2.5, -2.7}}) {
      SolverModel::Vote other;
      other.candidate_weights = {w[0], w[1], w[2]};
      made.Posterior({0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.7, 0.7, 0.7, 0.7, 0.7, 0.7});
      const SolverVote again = TakeVote(made.ballots, Settings(), other);
      Expect(
          again.candidates[0][0].confidence == logistic(w[0] + w[1] * again.candidates[0][0].posterior + w[2] * 0.0) &&
              again.candidates[0][1].confidence ==
                  logistic(w[0] + w[1] * again.candidates[0][1].posterior + w[2] * 1.0),
          "A candidate's confidence to the bit, at a bias of " + std::to_string(w[0]));
    }
  }
  // Five seconds are a candidate, four are none; a hole is not closed.
  {
    const SolverVote five =
        TakeVote(Ballots(6).Lineup("011111").Paths("000000").Presence("000000").ballots, Settings(), model);
    Expect(five.candidates[0].size() == 1, "Five seconds alone are a candidate");
    const SolverVote four =
        TakeVote(Ballots(6).Lineup("011110").Paths("000000").Presence("000000").ballots, Settings(), model);
    Expect(four.candidates[0].empty(), "Four seconds alone are none");
    const SolverVote hole = TakeVote(
        Ballots(11).Lineup("11111011111").Paths("00000000000").Presence("00000000000").ballots, Settings(), model);
    Expect(
        hole.candidates[0].size() == 2 && hole.candidates[0][0].end == 5 && hole.candidates[0][1].start == 6,
        "A hole of one second in what one decoder shows is not closed: two candidates");
    const SolverVote short_hole =
        TakeVote(Ballots(9).Lineup("111101111").Paths("000000000").Presence("000000000").ballots, Settings(), model);
    Expect(short_hole.candidates[0].empty(), "And two pieces of four beside a hole are none");
  }
  // Where the skater is shown, nothing is a candidate; where two decoders show him and the vote drops the
  // piece, neither is it.
  {
    Ballots made(16);
    made.Lineup("1111111111110000").Paths("1111110000000000").Presence("0000000000000000");
    const SolverVote vote = TakeVote(made.ballots, Settings(), model);
    Expect(vote.shifts[0].size() == 1 && vote.shifts[0][0].end == 6, "The shift two decoders agree on");
    Expect(
        vote.candidates[0].size() == 1 && vote.candidates[0][0].start == 6 && vote.candidates[0][0].end == 12,
        "What one of them shows beyond it is a candidate");
  }
  // A second the clean-up closed is shown: what one decoder shows there is no candidate.
  {
    Ballots made(13);
    made.Lineup("1111111111111").Paths("1111100011111").Presence("0000000000000");
    const SolverVote vote = TakeVote(made.ballots, Settings(), model);
    Expect(Text(vote.shown[0]) == "1111111111111", "The hole is closed");
    Expect(vote.candidates[0].empty(), "And decoder L's seconds in the hole are no candidate");
  }
  // In time order, whichever decoder's they are.
  {
    Ballots made(20);
    made.Lineup("00000000000000011111").Paths("00000001111100000000").Presence("11111000000000000000");
    made.Posterior(std::vector<double>(20, 0.0));
    const SolverVote vote = TakeVote(made.ballots, Settings(), model);
    Expect(
        vote.candidates[0].size() == 3 && vote.candidates[0][0].decoder == SolverDecoder::kPresence &&
            vote.candidates[0][1].decoder == SolverDecoder::kPaths &&
            vote.candidates[0][2].decoder == SolverDecoder::kLineup,
        "Candidates stand by their starts");
  }
  // The clean-up of candidates takes the vote's own shortest piece.
  {
    SolverVoteSettings settings = Settings();
    settings.min_shift_s = 2;
    const SolverVote vote =
        TakeVote(Ballots(6).Lineup("011010").Paths("000000").Presence("000000").ballots, settings, model);
    Expect(vote.candidates[0].size() == 1 && vote.candidates[0][0].end == 3, "A shortest piece of two seconds");
  }
}

void TheUnnamedStretches() {
  // Six skaters of team A and one of team B over 12 seconds; who is shown is what two decoders both show.
  SolverBallots ballots;
  ballots.seconds = 12;
  ballots.play = Mask("111111011111");
  const std::vector<std::string> shown = {
      "111111111111", "111111111111", "111111111111", "111111111111", "000000000011", "000000000001", "111111111111"};
  for (size_t i = 0; i < shown.size(); ++i) {
    ballots.skaters.push_back({i < 6 ? SolverTeam::kA : SolverTeam::kB, static_cast<int>(11 + i)});
    ballots.lineup.masks.push_back(Mask(shown[i]));
    ballots.paths.masks.push_back(Mask(shown[i]));
    ballots.read_seconds.push_back({});
  }
  ballots.lineup.ran = ballots.paths.ran = true;
  SolverVoteSettings settings = Settings();
  settings.min_shift_s = 1;
  settings.merge_gap_s = 0;
  {
    const SolverVote vote = TakeVote(ballots, settings, Flat());
    // Team A: one place empty in seconds 0 to 9, none in 10 (five shown) and 11 (six shown). Second 6 is no
    // play, so the stretch ends there and the next has three seconds, which are too few. Team B's one
    // skater leaves four places empty in every second of play.
    Expect(vote.unnamed.size() == 3, "Team A's stretch of six seconds, and team B's of six and of five");
    Expect(
        vote.unnamed[0].team == SolverTeam::kA && vote.unnamed[0].start == 0 && vote.unnamed[0].end == 6 &&
            vote.unnamed[0].slots == 1,
        "A stretch of play with four of five shown: one place");
    Expect(
        vote.unnamed[1].team == SolverTeam::kB && vote.unnamed[1].start == 0 && vote.unnamed[1].end == 6 &&
            vote.unnamed[1].slots == 4,
        "A team with one skater shown has four places empty");
    Expect(
        vote.unnamed[2].team == SolverTeam::kB && vote.unnamed[2].start == 7 && vote.unnamed[2].end == 12,
        "A stretch of exactly five seconds is reported, after the second without play");
  }
  {
    settings.unnamed_min_s = 3;
    const SolverVote vote = TakeVote(ballots, settings, Flat());
    Expect(vote.unnamed.size() == 4, "From three seconds on: both teams' two stretches");
    Expect(
        vote.unnamed[1].team == SolverTeam::kA && vote.unnamed[1].start == 7 && vote.unnamed[1].end == 10,
        "Team A's second stretch ends where five are shown");
    Expect(
        vote.unnamed[3].team == SolverTeam::kB && vote.unnamed[3].start == 7 && vote.unnamed[3].end == 12,
        "Team B's second stretch runs to the grid's end");
    settings.unnamed_min_s = 4;
    Expect(TakeVote(ballots, settings, Flat()).unnamed.size() == 3, "From four seconds on team A's three are none");
    settings.unnamed_min_s = 7;
    Expect(TakeVote(ballots, settings, Flat()).unnamed.empty(), "From seven seconds on there is none");
  }
  // The places: the mean of the empty places, a half to the even number.
  {
    SolverBallots two;
    two.seconds = 4;
    two.play = Mask("1111");
    // Three skaters; in seconds 0 and 1 two are shown, in 2 and 3 three: 3, 3, 2, 2 places.
    const std::vector<std::string> masks = {"1111", "1111", "0011"};
    for (size_t i = 0; i < masks.size(); ++i) {
      two.skaters.push_back({SolverTeam::kB, static_cast<int>(31 + i)});
      two.lineup.masks.push_back(Mask(masks[i]));
      two.read_seconds.push_back({});
    }
    two.lineup.ran = true;
    SolverVoteSettings loose = Settings();
    loose.min_shift_s = 1;
    loose.merge_gap_s = 0;
    loose.unnamed_min_s = 1;
    const SolverVote vote = TakeVote(two, loose, Flat());
    Expect(vote.unnamed.size() == 1 && vote.unnamed[0].team == SolverTeam::kB, "One stretch of team B");
    Expect(vote.unnamed[0].slots == 2, "A mean of two and a half places is two: a half goes to the even number");
    two.lineup.masks[2] = Mask("0001");
    Expect(TakeVote(two, loose, Flat()).unnamed[0].slots == 3, "A mean of two and three quarters is three");
    two.lineup.masks[0] = Mask("0000");
    two.lineup.masks[1] = Mask("1100");
    two.lineup.masks[2] = Mask("1100");
    // 3, 3, 5, 5 places: a mean of 4. And 3, 3, 4, 4 with one more shown at the end: 3.5 goes to 4.
    Expect(TakeVote(two, loose, Flat()).unnamed[0].slots == 4, "A mean of four places");
    two.lineup.masks[0] = Mask("0011");
    Expect(TakeVote(two, loose, Flat()).unnamed[0].slots == 4, "A mean of three and a half is four");
  }
  // A team without a skater has no stretch.
  {
    SolverBallots none;
    none.seconds = 8;
    none.play = Mask("11111111");
    const SolverVote vote = TakeVote(none, Settings(), Flat());
    Expect(vote.unnamed.empty() && vote.shown.empty(), "Nobody listed: nothing unnamed");
  }
}

void TheBaseline(const YAML::Node& baseline) {
  const SolverVoteSettings settings = Take(ResolveSolverVoteSettings(baseline), "the baseline's vote block");
  Expect(
      settings.votes_needed == 2 && settings.merge_gap_s == 3 && settings.min_shift_s == 5 &&
          settings.unnamed_min_s == 5,
      "The baseline's vote is the measured program's");
  const SolverModel model = Take(LoadSolverModel(Take(ResolveSolverModelId(baseline), "the model's id")), "the model");
  Expect(
      model.vote.confidence_weights.bias == -0.6545 && model.vote.confidence_weights.votes_minus_2 == 1.8984 &&
          model.vote.confidence_weights.posterior == 1.8111 && model.vote.confidence_weights.log1p_reads == 0.5218 &&
          model.vote.confidence_weights.weak_number == -0.6273,
      "The model's weights of a shift's confidence are the measured program's");
  Expect(
      model.vote.candidate_weights.bias == -1.1909 && model.vote.candidate_weights.posterior == 2.7745 &&
          model.vote.candidate_weights.by_presence == -1.5817,
      "The model's weights of a candidate's confidence are the measured program's");
  Expect(kSolverSkatersOn == 5 && std::string(kSolverVersion) == "solve-1", "Five skaters a team; the version");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_vote_test BASELINE.yaml\n";
    return 2;
  }
  ThePieces();
  HowManyMustShowHim();
  TheCleanUpOfWhatIsShown();
  WhatAShiftSays();
  TheConfidence();
  TheCandidates();
  TheUnnamedStretches();
  TheBaseline(YAML::LoadFile(argv[1]));
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_vote_test: all expectations hold\n";
  return 0;
}
