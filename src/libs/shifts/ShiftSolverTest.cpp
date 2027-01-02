// Holds the shift solver, whole, four ways. To the program it was ported from: every run of
// solver_vote_cases.py goes through the front end and the three decoders once and through the vote, and
// that program's table has to come out again: the same shifts, candidates and unnamed stretches second for
// second, the same confidences to the three decimals a list keeps. To what that program's own test claims,
// case for case, on the made-up games. To the roster suggestion's table. And to the list a solve writes: which
// player is which, where the solver's seconds lie in game time, what binds the list to its run and its
// roster, on evidence made by hand and on the made-up games.
// The boxes worked out by hand at the three cameras that were looked for (ATurnedPicture) hold the list
// writer's -ffp-contract=off: each camera puts a box on half a pixel to the last place, where a fused product
// gives the other pixel. The suggestion's is held by three cases of TheTwoGroups: a body exactly in the middle
// of the two sides' means and two bodies exactly across the direction are the first side's, and a fused
// product puts one on the second. The vote's option is held by solver_vote_test.
// usage: shift_solver_test BASELINE.yaml
#include "hstream/src/libs/shifts/ShiftSolver.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/recording/ProgramView.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/SolverSuggest.h"
#include "hstream/src/libs/shifts/SolverVote.h"
#include "src/libs/shifts/testdata/SolverCases.h"
#include "src/libs/shifts/testdata/SolverVoteCases.h"
#include "yaml-cpp/yaml.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  // A test that is wrong all over says so once, and not in a file without end.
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
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() == code && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}
bool Near(double a, double b, double tolerance = 1e-9) {
  return std::fabs(a - b) <= tolerance * std::max(1.0, std::fabs(b));
}

SolverSettings baseline;
SolverModel model;

// ---- The made-up games, solved once each.

struct Made {
  SolverCaseGame game;
  Evidence evidence;
  SolverEvidence view;
};
const Made& GameOf(const std::string& name) {
  static std::map<std::string, Made> made;
  static const auto games = SolverCaseGames();
  const auto found = made.find(name);
  if (found != made.end())
    return found->second;
  Made& game = made[name];
  game.game = MakeSolverCaseGame(games.at(name));
  game.evidence = SolverCaseEvidence(game.game);
  game.view = Take(MakeSolverEvidence(game.evidence), name + ": the evidence");
  return game;
}
SolverCaseRun RunOf(const std::string& name) {
  for (const auto& run : SolverCaseRuns())
    if (run.name == name)
      return run;
  std::cerr << "FAILED: no run is called " << name << '\n';
  std::exit(1);
}
// The baseline's settings; for a run with both readers, with the second reader in use too.
SolverSettings SettingsOf(const SolverCaseRun& run) {
  SolverSettings settings = baseline;
  if (run.both) {
    settings.front.readers = {"pinned", "stock"};
    settings.front.min_confidence.pinned = 0.8;
    settings.front.min_confidence.stock = 0.65;
  }
  return settings;
}
struct Solved {
  const Made* made = nullptr;
  SolverCaseRun run;
  SolverSolution solution;
};
// A run of the made-up games through the whole solver, once.
const Solved& SolvedOf(const std::string& name) {
  static std::map<std::string, Solved> solved;
  const auto found = solved.find(name);
  if (found != solved.end())
    return found->second;
  Solved& made = solved[name];
  made.run = RunOf(name);
  made.made = &GameOf(made.run.game);
  made.solution = Take(
      SolveShifts(made.made->view, SolverCaseRoster(made.run, made.made->game), SettingsOf(made.run), model),
      name + ": the solver");
  return made;
}

// ---- The measured solver's table.

int64_t Thousandths(double value) {
  return std::llround(RoundDecimals(value, 3) * 1000.0);
}

// The vote of a run of the table: the run of the made-up games it is made of, with the settings it changes
// and the decoders it takes.
SolverVote VoteOf(const SolverVoteCaseRunRow& row, size_t* settings_changed, size_t* decoders_left_out) {
  const std::string name = row.run;
  const Solved& base = SolvedOf(row.of);
  SolverVoteSettings settings = baseline.vote;
  for (const auto& changed : kSolverVoteCaseSettings) {
    if (name != changed.run)
      continue;
    ++*settings_changed;
    const std::string key = changed.key;
    if (key == "votes_needed")
      settings.votes_needed = static_cast<int64_t>(changed.value);
    else if (key == "merge_gap_s")
      settings.merge_gap_s = changed.value;
    else if (key == "min_shift_s")
      settings.min_shift_s = changed.value;
    else if (key == "unnamed_min_s")
      settings.unnamed_min_s = changed.value;
    else
      Expect(false, name + ": the table changes a setting the test does not know, " + key);
  }
  SolverBallots ballots = SolverBallotsOf(base.solution.paths, base.solution.presence, base.solution.lineup, settings);
  for (const auto& takes : kSolverVoteCaseDecoders) {
    if (name != takes.run)
      continue;
    // A decoder a run leaves out has no mask and no say, and without decoder P there is no posterior.
    const auto leave_out = [&](SolverBallots::Decoder* decoder) {
      decoder->ran = false;
      decoder->masks.clear();
      ++*decoders_left_out;
    };
    if (!takes.lineup)
      leave_out(&ballots.lineup);
    if (!takes.paths)
      leave_out(&ballots.paths);
    if (!takes.presence) {
      leave_out(&ballots.presence);
      ballots.posterior.clear();
    }
  }
  return TakeVote(ballots, settings, model.vote);
}

void TheMeasuredSolver() {
  const auto runs = SolverCaseRuns();
  Expect(kSolverVoteCaseRuns.size() > runs.size(), "The table has every run of the made-up games, and more of its own");
  for (size_t i = 0; i < std::min(runs.size(), kSolverVoteCaseRuns.size()); ++i)
    Expect(
        runs[i].name == kSolverVoteCaseRuns[i].run && runs[i].name == kSolverVoteCaseRuns[i].of,
        "The table's run " + std::to_string(i) + " is the made-up games' " + runs[i].name);
  size_t settings_changed = 0, decoders_left_out = 0, shifts = 0, candidates = 0, unnamed = 0, inferred = 0;
  size_t never_read = 0, of_each_decoder[3] = {0, 0, 0}, without_a_decoder = 0, rows = 0;
  double least_margin = 1.0;
  for (const auto& row : kSolverVoteCaseRuns) {
    const std::string name = row.run;
    const Solved& base = SolvedOf(row.of);
    const SolverVote vote = VoteOf(row, &settings_changed, &decoders_left_out);
    const std::vector<SolverSkater>& skaters = base.solution.paths.skaters;
    Expect(vote.seconds == row.seconds, name + ": the grid's seconds, " + std::to_string(vote.seconds));
    const auto had = [&](SolverDecoder decoder) {
      return std::find(vote.decoders.begin(), vote.decoders.end(), decoder) != vote.decoders.end();
    };
    Expect(
        had(SolverDecoder::kLineup) == row.lineup && had(SolverDecoder::kPaths) == row.paths &&
            had(SolverDecoder::kPresence) == row.presence,
        name + ": which decoders had a say");
    without_a_decoder += vote.decoders.size() < 3;
    Expect(skaters.size() == row.skaters, name + ": the skaters, " + std::to_string(skaters.size()));
    SolverCaseDigest unnamed_digest;
    for (const SolverUnnamed& stretch : vote.unnamed) {
      unnamed_digest.Add(static_cast<int64_t>(SolverTeamName(stretch.team)));
      unnamed_digest.Add(stretch.start);
      unnamed_digest.Add(stretch.end);
      unnamed_digest.Add(stretch.slots);
    }
    Expect(
        vote.unnamed.size() == row.unnamed && unnamed_digest.value() == row.unnamed_digest,
        name + ": the unnamed stretches, " + std::to_string(vote.unnamed.size()));
    unnamed += vote.unnamed.size();
    std::vector<const SolverVoteCaseSkaterRow*> of_run;
    for (const auto& skater : kSolverVoteCaseSkaters)
      if (name == skater.run)
        of_run.push_back(&skater);
    Expect(of_run.size() == skaters.size(), name + ": a row of the table a skater");
    size_t run_shifts = 0, run_candidates = 0;
    for (size_t i = 0; i < std::min(of_run.size(), skaters.size()); ++i) {
      const SolverVoteCaseSkaterRow& want = *of_run[i];
      const std::string who = name + ", " + std::string(1, want.team) + " " + std::to_string(want.number);
      ++rows;
      Expect(
          SolverTeamName(skaters[i].team) == want.team && skaters[i].number == want.number,
          who + ": the skaters stand in the measured program's order");
      Expect(vote.never_read[i] == want.never_read, who + ": whether he is never read");
      never_read += vote.never_read[i];
      SolverCaseDigest places, rounded;
      double confidence = 0, votes = 0, posterior = 0;
      for (const SolverVotedShift& shift : vote.shifts[i]) {
        places.Add(shift.start);
        places.Add(shift.end);
        places.Add(shift.reads);
        rounded.Add(Thousandths(shift.confidence));
        rounded.Add(Thousandths(shift.votes));
        rounded.Add(Thousandths(shift.posterior));
        confidence += shift.confidence;
        votes += shift.votes;
        posterior += shift.posterior;
        inferred += shift.inferred();
        // How far a value lies from the middle between two of its three-decimal neighbours, where another
        // machine's last digit could round it the other way.
        // The mean votes are a count over a count, which every machine rounds alike.
        for (const double value : {shift.confidence, shift.posterior})
          least_margin = std::min(least_margin, std::fabs(value * 1000.0 - std::floor(value * 1000.0) - 0.5));
      }
      Expect(
          vote.shifts[i].size() == want.shifts && places.value() == want.places,
          who + ": his shifts, their starts, ends and reads: " + std::to_string(vote.shifts[i].size()));
      Expect(
          rounded.value() == want.rounded, who + ": his shifts' confidences, votes and posteriors to three decimals");
      Expect(
          Near(confidence, want.confidence) && Near(votes, want.votes) && Near(posterior, want.posterior),
          who + ": the sums of his shifts' confidences, votes and posteriors");
      SolverCaseDigest candidate_places, candidate_rounded;
      double candidate_confidence = 0, candidate_posterior = 0;
      for (const SolverCandidate& candidate : vote.candidates[i]) {
        candidate_places.Add(candidate.start);
        candidate_places.Add(candidate.end);
        candidate_places.Add(static_cast<int64_t>(candidate.decoder));
        candidate_places.Add(candidate.reads);
        candidate_rounded.Add(Thousandths(candidate.confidence));
        candidate_rounded.Add(Thousandths(candidate.posterior));
        candidate_confidence += candidate.confidence;
        candidate_posterior += candidate.posterior;
        ++of_each_decoder[static_cast<size_t>(candidate.decoder)];
      }
      Expect(
          vote.candidates[i].size() == want.candidates && candidate_places.value() == want.candidate_places,
          who +
              ": his candidates, their starts, ends, decoders and reads: " + std::to_string(vote.candidates[i].size()));
      Expect(
          candidate_rounded.value() == want.candidate_rounded,
          who + ": his candidates' confidences and posteriors to three decimals");
      Expect(
          Near(candidate_confidence, want.candidate_confidence) && Near(candidate_posterior, want.candidate_posterior),
          who + ": the sums of his candidates' confidences and posteriors");
      run_shifts += vote.shifts[i].size();
      run_candidates += vote.candidates[i].size();
    }
    Expect(run_shifts == row.shifts && run_candidates == row.candidates, name + ": the shifts and candidates in all");
    shifts += run_shifts;
    candidates += run_candidates;
  }
  std::cout << "the vote: " << rows << " skaters, " << shifts << " shifts (" << inferred << " inferred), " << candidates
            << " candidates (" << of_each_decoder[0] << " of decoder L, " << of_each_decoder[1] << " of T, "
            << of_each_decoder[2] << " of P), " << unnamed << " unnamed stretches, " << never_read << " never read, "
            << settings_changed << " settings changed, " << decoders_left_out << " decoders left out, "
            << without_a_decoder << " runs without a decoder; least margin " << least_margin << "\n";
  // What the table's runs try, so that a table that grew thin is seen.
  Expect(
      rows == 630 && shifts == 1493 && candidates == 451, "The table holds hundreds of skaters, shifts and candidates");
  Expect(
      unnamed == 11 && inferred == 5 && never_read == 3, "And unnamed stretches, inferred shifts and unread skaters");
  Expect(
      of_each_decoder[0] == 151 && of_each_decoder[1] == 44 && of_each_decoder[2] == 256,
      "Each decoder has candidates of its own");
  Expect(settings_changed == 9 && decoders_left_out == 10, "The runs that change a setting or leave a decoder out");
  Expect(without_a_decoder == 9, "Runs in which fewer than three decoders had a say");
  // No value of the table lies where the last digit of an exponential decides its third decimal.
  Expect(least_margin > 1e-9, "No confidence stands on the middle between two three-decimal numbers");
}

// ---- What the measured program's own test claims, case for case.

// Seconds as that test marks them: an interval sets the seconds from its start to its end, each rounded to
// the nearest whole number, a half to the even one.
std::vector<bool> Marked(const std::vector<std::pair<double, double>>& intervals) {
  std::vector<bool> mask(4000, false);
  for (const auto& [start, end] : intervals) {
    const int64_t a = std::max<int64_t>(0, static_cast<int64_t>(RoundHalfEven(start)));
    const int64_t b = std::min<int64_t>(4000, static_cast<int64_t>(RoundHalfEven(end)));
    for (int64_t s = a; s < b; ++s)
      mask[static_cast<size_t>(s)] = true;
  }
  return mask;
}
int64_t Count(const std::vector<bool>& mask) {
  return std::count(mask.begin(), mask.end(), true);
}
std::vector<bool> And(const std::vector<bool>& a, const std::vector<bool>& b) {
  std::vector<bool> both(a.size());
  for (size_t i = 0; i < a.size(); ++i)
    both[i] = a[i] && b[i];
  return both;
}
std::vector<bool> Or(const std::vector<bool>& a, const std::vector<bool>& b) {
  std::vector<bool> either(a.size());
  for (size_t i = 0; i < a.size(); ++i)
    either[i] = a[i] || b[i];
  return either;
}
std::vector<bool> Not(const std::vector<bool>& a) {
  std::vector<bool> other(a.size());
  for (size_t i = 0; i < a.size(); ++i)
    other[i] = !a[i];
  return other;
}

// A solved run as that test looks at it.
struct Looked {
  const Solved* solved = nullptr;
  std::vector<bool> play;

  explicit Looked(const std::string& name) : solved(&SolvedOf(name)) {
    std::vector<std::pair<double, double>> stretches;
    for (const auto& stretch : solved->made->view.play)
      stretches.emplace_back(stretch.start, stretch.end);
    play = Marked(stretches);
  }
  const SolverVote& vote() const {
    return solved->solution.vote;
  }
  const std::vector<SolverSkater>& skaters() const {
    return solved->solution.paths.skaters;
  }
  // A skater's place among the skaters; -1 for somebody the prediction does not hold.
  int64_t Index(char team, int number) const {
    for (size_t i = 0; i < skaters().size(); ++i)
      if (SolverTeamName(skaters()[i].team) == team && skaters()[i].number == number)
        return static_cast<int64_t>(i);
    return -1;
  }
  // The seconds a skater is shown in.
  std::vector<bool> Shown(char team, int number) const {
    std::vector<std::pair<double, double>> shifts;
    const int64_t i = Index(team, number);
    if (i >= 0)
      for (const SolverVotedShift& shift : vote().shifts[static_cast<size_t>(i)])
        shifts.emplace_back(static_cast<double>(shift.start), static_cast<double>(shift.end));
    return Marked(shifts);
  }
  // The seconds he was on the ice, as the game was made.
  std::vector<bool> Truth(char team, int number) const {
    std::vector<std::pair<double, double>> stays;
    const auto found = solved->made->game.truth.find({team, number});
    if (found != solved->made->game.truth.end())
      for (const auto& stay : found->second)
        stays.emplace_back(static_cast<double>(stay.first) / 1000.0, static_cast<double>(stay.second) / 1000.0);
    return Marked(stays);
  }
  // Over every skater of the game and of the prediction, in play: the seconds shown and true, shown and
  // not true, true and not shown; and their F1.
  struct Score {
    int64_t tp = 0, fp = 0, fn = 0;
    double f1() const {
      return 2.0 * static_cast<double>(tp) / static_cast<double>(std::max<int64_t>(1, 2 * tp + fp + fn));
    }
  };
  Score F1() const {
    std::set<SolverCasePlayer> keys;
    for (const auto& entry : solved->made->game.truth)
      keys.insert(entry.first);
    for (const SolverSkater& skater : skaters())
      keys.insert({SolverTeamName(skater.team), skater.number});
    Score score;
    for (const auto& [team, number] : keys) {
      const std::vector<bool> truth = And(Truth(team, number), play), shown = And(Shown(team, number), play);
      score.tp += Count(And(truth, shown));
      score.fp += Count(And(shown, Not(truth)));
      score.fn += Count(And(truth, Not(shown)));
    }
    return score;
  }
};

std::string Three(double value) {
  return std::to_string(RoundDecimals(value, 3)).substr(0, 5);
}

void TheCases() {
  // 1. Two lines a team, alternating at stoppages: every skater's shifts are found, to the second in play.
  {
    const Looked looked("two_lines");
    const auto score = looked.F1();
    Expect(score.f1() > 0.97, "two_lines: cell F1 " + Three(score.f1()));
    Expect(looked.skaters().size() == 20, "two_lines: twenty skaters");
    bool every = true, confident = true;
    for (const auto& shifts : looked.vote().shifts) {
      every = every && !shifts.empty();
      for (const SolverVotedShift& shift : shifts)
        confident = confident && shift.confidence > 0.9 && !shift.inferred();
    }
    Expect(every, "two_lines: every skater has a shift");
    Expect(confident, "two_lines: a clear shift is confident and no guess");
    Expect(
        looked.vote().decoders ==
            std::vector<SolverDecoder>({SolverDecoder::kLineup, SolverDecoder::kPaths, SolverDecoder::kPresence}),
        "two_lines: all three decoders had a say");
  }
  // 2. The solver is deterministic: the same evidence gives the same answer.
  {
    const SolverCaseRun run = RunOf("same_twice");
    const Made& made = GameOf(run.game);
    const auto once = Take(SolveShifts(made.view, SolverCaseRoster(run, made.game), baseline, model), "same_twice");
    const auto twice = Take(SolveShifts(made.view, SolverCaseRoster(run, made.game), baseline, model), "same_twice");
    bool same = once.vote.shifts.size() == twice.vote.shifts.size() && once.vote.shifts.size() == 20;
    size_t compared = 0;
    for (size_t i = 0; same && i < once.vote.shifts.size(); ++i) {
      same = once.vote.shifts[i].size() == twice.vote.shifts[i].size() &&
          once.vote.candidates[i].size() == twice.vote.candidates[i].size();
      for (size_t k = 0; same && k < once.vote.shifts[i].size(); ++k) {
        const SolverVotedShift& a = once.vote.shifts[i][k];
        const SolverVotedShift& b = twice.vote.shifts[i][k];
        same = a.start == b.start && a.end == b.end && a.reads == b.reads && a.confidence == b.confidence &&
            a.votes == b.votes && a.posterior == b.posterior;
        ++compared;
      }
    }
    Expect(same && compared == 30, "same_twice: the same evidence twice gives the same shifts, bit for bit");
  }
  // 3. 17 is worn by both teams: colour gives each read to its team.
  {
    const Looked looked("number_on_both_teams");
    for (const char team : {'A', 'B'}) {
      const std::vector<bool> shown = And(looked.Shown(team, 17), looked.play);
      const std::vector<bool> truth = And(looked.Truth(team, 17), looked.play);
      Expect(
          static_cast<double>(Count(And(shown, truth))) > 0.9 * static_cast<double>(Count(truth)) &&
              static_cast<double>(Count(And(shown, Not(truth)))) < 0.1 * static_cast<double>(Count(truth)),
          std::string("number_on_both_teams: ") + team +
              " 17 in its own stretches: " + std::to_string(Count(And(shown, truth))) + " of " +
              std::to_string(Count(truth)) + " s, " + std::to_string(Count(And(shown, Not(truth)))) + " false");
    }
  }
  // 4. A 13 leaves 23 s into the third stretch and A 21 comes on 2 s later, on the fly. Decoder T puts 21's
  // start at his first tracked second and 13's end 3.5 s after it; the vote needs a second decoder, which
  // waits for 21's first reads: both boundaries land within 15 s.
  {
    const Looked looked("change_on_the_fly");
    const double s0 = looked.solved->made->view.play[2].start, e0 = looked.solved->made->view.play[2].end;
    const auto& paths = looked.solved->solution.paths;
    std::vector<double> t_13, t_21, off, on;
    for (const SolverPathShift& shift : paths.shifts[static_cast<size_t>(looked.Index('A', 13))])
      if (shift.start < s0 + 23 && s0 + 23 < shift.end + 30)
        t_13.push_back(shift.end);
    for (const SolverPathShift& shift : paths.shifts[static_cast<size_t>(looked.Index('A', 21))])
      if (s0 < shift.start && shift.start < e0)
        t_21.push_back(shift.start);
    Expect(
        !t_21.empty() && std::fabs(t_21[0] - (s0 + 25)) <= 1.0, "change_on_the_fly: decoder T has 21 on at the swap");
    Expect(
        !t_13.empty() && std::fabs(t_13[0] - (s0 + 25 + 3.5)) <= 1.0,
        "change_on_the_fly: decoder T has 13 off three and a half seconds after it");
    for (const SolverVotedShift& shift : looked.vote().shifts[static_cast<size_t>(looked.Index('A', 13))])
      if (static_cast<double>(shift.start) < s0 + 23 && s0 + 23 < static_cast<double>(shift.end) + 30)
        off.push_back(static_cast<double>(shift.end));
    for (const SolverVotedShift& shift : looked.vote().shifts[static_cast<size_t>(looked.Index('A', 21))])
      if (s0 < static_cast<double>(shift.start) && static_cast<double>(shift.start) < e0)
        on.push_back(static_cast<double>(shift.start));
    Expect(
        !off.empty() && -3 <= off[0] - (s0 + 23) && off[0] - (s0 + 23) <= 15,
        "change_on_the_fly: the vote has 13 off within fifteen seconds of his leaving");
    Expect(
        !on.empty() && -3 <= on[0] - (s0 + 25) && on[0] - (s0 + 25) <= 15,
        "change_on_the_fly: the vote has 21 on within fifteen seconds of his coming");
  }
  // 5. The roster lists A 99, who is not there: no shift of his, and he is reported as never read.
  {
    const Looked looked("roster_line_nobody_wears");
    const int64_t i = looked.Index('A', 99);
    Expect(i >= 0 && looked.vote().shifts[static_cast<size_t>(i)].empty(), "roster_line_nobody_wears: 99 has no shift");
    Expect(i >= 0 && looked.vote().never_read[static_cast<size_t>(i)], "roster_line_nobody_wears: 99 is never read");
    Expect(looked.F1().f1() > 0.95, "roster_line_nobody_wears: cell F1 " + Three(looked.F1().f1()));
  }
  // 6. The roster prints 75 where 21 is worn: 21 is discovered and named, 75 is taken off.
  {
    const Looked looked("number_the_roster_lacks");
    const auto& paths = looked.solved->solution.paths;
    Expect(
        paths.discovered.size() == 1 && paths.discovered[0].team == SolverTeam::kA && paths.discovered[0].number == 21,
        "number_the_roster_lacks: 21 is discovered for team A, and nothing for team B");
    Expect(
        paths.replaced[0] == std::vector<int>({75}) && paths.replaced[1].empty(),
        "number_the_roster_lacks: 75 is taken off");
    const std::vector<bool> truth = And(looked.Truth('A', 21), looked.play);
    Expect(
        looked.Index('A', 21) >= 0 &&
            static_cast<double>(Count(And(looked.Shown('A', 21), truth))) > 0.9 * static_cast<double>(Count(truth)),
        "number_the_roster_lacks: 21 is shown where he plays");
    Expect(looked.Index('A', 75) < 0, "number_the_roster_lacks: 75 is no player of the prediction");
  }
  // 7. A 15's number is never read: what is shown for him is inferred; nobody else is shown in his place
  // for long; his time is shown, unnamed or a candidate.
  {
    const Looked looked("player_never_read");
    const size_t i = static_cast<size_t>(looked.Index('A', 15));
    Expect(looked.vote().never_read[i], "player_never_read: 15 is never read");
    bool inferred = true;
    for (const SolverVotedShift& shift : looked.vote().shifts[i])
      inferred = inferred && shift.inferred();
    Expect(inferred, "player_never_read: a shift without a read is inferred");
    const std::vector<bool> truth = And(looked.Truth('A', 15), looked.play);
    int64_t others_false = 0;
    for (const SolverSkater& skater : looked.skaters())
      if (skater.team == SolverTeam::kA && skater.number != 15)
        others_false +=
            Count(And(And(looked.Shown('A', skater.number), looked.play), Not(looked.Truth('A', skater.number))));
    Expect(
        static_cast<double>(others_false) < 0.1 * static_cast<double>(Count(truth)),
        "player_never_read: " + std::to_string(others_false) + " s of team-mates shown wrongly");
    std::vector<std::pair<double, double>> unnamed, candidates;
    for (const SolverUnnamed& stretch : looked.vote().unnamed)
      if (stretch.team == SolverTeam::kA)
        unnamed.emplace_back(static_cast<double>(stretch.start), static_cast<double>(stretch.end));
    for (const SolverCandidate& candidate : looked.vote().candidates[i])
      candidates.emplace_back(static_cast<double>(candidate.start), static_cast<double>(candidate.end));
    const int64_t covered = Count(And(truth, Or(looked.Shown('A', 15), Or(Marked(unnamed), Marked(candidates)))));
    Expect(
        static_cast<double>(covered) > 0.9 * static_cast<double>(Count(truth)),
        "player_never_read: of his " + std::to_string(Count(truth)) + " s, " + std::to_string(covered) +
            " are shown, unnamed or a candidate");
  }
  // 8. Team A's goalie stands in his crease all game and is read `1`: he is never a player of the
  // prediction, and no skater gets his time.
  {
    const Looked looked("goalie_stands");
    Expect(looked.Index('A', 1) < 0, "goalie_stands: the goalie is no skater of the prediction");
    bool listed = false;
    for (const SolverIdentity& identity : looked.solved->solution.paths.front.identities)
      listed = listed || (identity.team == SolverTeam::kA && identity.number == 1 && identity.goalie);
    Expect(listed, "goalie_stands: he is listed as a goalie");
    Expect(looked.F1().f1() > 0.95, "goalie_stands: cell F1 " + Three(looked.F1().f1()));
  }
  // 9. A body that stands still all game and reads `12`: decoder T does not take it for the skater A 12
  // in the stretches he does not play.
  {
    const Looked looked("standing_body");
    std::vector<std::pair<double, double>> shifts;
    for (const SolverPathShift& shift :
         looked.solved->solution.paths.shifts[static_cast<size_t>(looked.Index('A', 12))])
      shifts.emplace_back(shift.start, shift.end);
    const int64_t wrong = Count(And(And(Marked(shifts), looked.play), Not(looked.Truth('A', 12))));
    Expect(wrong <= 5, "standing_body: decoder T shows A 12 for " + std::to_string(wrong) + " s he does not play");
  }
  // 10. A 18 is read as `13` one time in five: A 13 gets no shift in the stretches only 18 plays.
  {
    const Looked looked("misread_team_mate");
    const std::vector<bool> shown = And(looked.Shown('A', 13), looked.play),
                            truth = And(looked.Truth('A', 13), looked.play);
    Expect(Count(And(shown, Not(truth))) <= 10, "misread_team_mate: A 13 is not shown while only 18 plays");
    Expect(
        static_cast<double>(Count(And(shown, truth))) > 0.9 * static_cast<double>(Count(truth)),
        "misread_team_mate: A 13 is shown where he plays");
  }
  // 11. A 7 (one digit) plays in place of A 14: he is named, with the lower confidence a one-digit number
  // gets.
  {
    const Looked looked("one_digit_number");
    const std::vector<bool> truth = And(looked.Truth('A', 7), looked.play);
    Expect(
        static_cast<double>(Count(And(looked.Shown('A', 7), truth))) > 0.9 * static_cast<double>(Count(truth)),
        "one_digit_number: A 7 is shown where he plays");
    const auto mean = [&](int number) {
      double sum = 0;
      int64_t count = 0;
      for (size_t i = 0; i < looked.skaters().size(); ++i)
        if (looked.skaters()[i].number == number)
          for (const SolverVotedShift& shift : looked.vote().shifts[i]) {
            sum += shift.confidence;
            ++count;
          }
      return sum / static_cast<double>(std::max<int64_t>(1, count));
    };
    Expect(mean(7) > 0 && mean(7) < mean(11), "one_digit_number: 7 is less sure than 11, " + Three(mean(7)));
  }
  // 12. A burst of reads every 45 s only: most of the ice time is still found, and what is lost is mostly
  // missing.
  {
    const Looked looked("few_reads");
    const auto score = looked.F1();
    Expect(score.f1() > 0.85, "few_reads: cell F1 " + Three(score.f1()));
    Expect(
        static_cast<double>(score.fp) < 0.5 * static_cast<double>(score.fn) + 200,
        "few_reads: what is lost is mostly missing, not wrong");
  }
  // 13. Both teams list the same ten numbers: no number tells the teams apart and no colour model is fitted.
  {
    const Looked looked("no_colour_labels");
    Expect(!looked.solved->solution.paths.front.fitted(), "no_colour_labels: it runs, and no colour model is fitted");
  }
  // 14. An empty roster, and a game without detected play: an empty prediction, no error.
  {
    const Looked empty("empty_roster");
    Expect(empty.skaters().empty() && empty.vote().unnamed.empty(), "empty_roster: no player and nothing unnamed");
    const Looked no_play("no_play");
    bool none = no_play.skaters().size() == 20;
    for (const auto& shifts : no_play.vote().shifts)
      none = none && shifts.empty();
    Expect(none, "no_play: twenty skaters and no shift");
  }
  // 15. Team B has four skaters in all: the solver runs and names them.
  {
    const Looked looked("short_bench");
    for (const int number : {31, 32, 33, 34})
      Expect(
          static_cast<double>(Count(And(looked.Shown('B', number), looked.play))) >
              0.9 * static_cast<double>(Count(looked.play)),
          "short_bench: B " + std::to_string(number) + " is on all game");
  }
  // 16. With the second reader in use, which reads nothing here: the same shifts as with the stock reader
  // alone.
  {
    const Looked one("one_reader"), both("both_readers");
    bool same = one.skaters() == both.skaters() && !one.skaters().empty();
    for (size_t i = 0; same && i < one.skaters().size(); ++i) {
      same = one.vote().shifts[i].size() == both.vote().shifts[i].size();
      for (size_t k = 0; same && k < one.vote().shifts[i].size(); ++k)
        same = one.vote().shifts[i][k].start == both.vote().shifts[i][k].start &&
            one.vote().shifts[i][k].end == both.vote().shifts[i][k].end;
    }
    Expect(same, "both_readers: a second reader that reads nothing changes no shift");
  }
}

// ---- The roster suggestion's table.

SolverSuggestSettings SuggestSettingsOf(const std::string& name, size_t* changed) {
  using S = SolverSuggestSettings;
  static const std::map<std::string, double S::*> numbers = {
      {"confidence", &S::confidence},
      {"chain_gap_s", &S::chain_gap_s},
      {"contest_margin_s", &S::contest_margin_s},
      {"side_share", &S::side_share},
      {"max_shared", &S::max_shared}};
  static const std::map<std::string, int64_t S::*> wholes = {
      {"min_reads", &S::min_reads},
      {"min_looks", &S::min_looks},
      {"rounds", &S::rounds},
      {"min_sightings", &S::min_sightings},
      {"min_minutes", &S::min_minutes},
      {"weak_min_sightings", &S::weak_min_sightings},
      {"weak_min_minutes", &S::weak_min_minutes}};
  SolverSuggestSettings settings = baseline.suggest;
  for (const auto& row : kSolverSuggestCaseSettings) {
    if (name != row.name)
      continue;
    ++*changed;
    if (numbers.count(row.key))
      settings.*numbers.at(row.key) = row.value;
    else if (wholes.count(row.key))
      settings.*wholes.at(row.key) = static_cast<int64_t>(row.value);
    else
      Expect(false, name + ": the table changes a setting of the suggestion the test does not know, " + row.key);
  }
  return settings;
}

using Side = std::map<int, std::pair<int64_t, int64_t>>; // a number's sightings and minutes
Side SideOf(const std::vector<SolverSuggestedNumber>& numbers) {
  Side side;
  for (const SolverSuggestedNumber& number : numbers)
    side[number.number] = {number.sightings, number.minutes};
  return side;
}

void TheMeasuredSuggestion() {
  Expect(kSolverSuggestCases.size() == 27, "The table's cases of the suggestion");
  size_t changed = 0, known_cases = 0, found = 0, numbers = 0, weak = 0, turned = 0, empty_sides = 0;
  for (const auto& row : kSolverSuggestCases) {
    const std::string name = row.name;
    const Made& made = GameOf(row.game);
    const SolverSuggestSettings settings = SuggestSettingsOf(name, &changed);
    std::vector<int> known;
    bool has_known = false;
    for (const auto& of : kSolverSuggestCaseKnown)
      if (name == of.name) {
        const SolverRoster roster = SolverCaseRoster(RunOf(of.run), made.game);
        known = (of.team == 'A' ? roster.a : roster.b).skaters;
        has_known = true;
        ++known_cases;
      }
    const SolverSuggestion suggestion = Take(
        SuggestRoster(made.view, baseline.front, settings, has_known ? &known : nullptr), name + ": the suggestion");
    Expect(suggestion.found == row.found, name + ": whether two sides were found");
    // The suggestion reads with the stock reader alone, whichever readers the solver is set to use.
    SolverFrontSettings both = baseline.front;
    both.readers = {"pinned", "stock"};
    both.min_confidence.pinned = 0.5;
    both.min_confidence.stock = 0.5;
    const auto with_both = SuggestRoster(made.view, both, settings, has_known ? &known : nullptr);
    Expect(
        with_both.ok() && with_both->found == suggestion.found &&
            SideOf(with_both->sides[0]) == SideOf(suggestion.sides[0]) &&
            SideOf(with_both->sides[1]) == SideOf(suggestion.sides[1]),
        name + ": the same suggestion where the solver uses two readers and other floors");
    found += suggestion.found;
    std::array<Side, 2> want;
    for (const auto& number : kSolverSuggestCaseNumbers)
      if (name == number.name)
        want[static_cast<size_t>(number.side)][number.number] = {number.sightings, number.minutes};
    Expect(want[0].size() == row.one && want[1].size() == row.other, name + ": the table's rows of the two sides");
    const std::array<Side, 2> got = {SideOf(suggestion.sides[0]), SideOf(suggestion.sides[1])};
    // Nothing in a game says which side is which. Which of the two stands first hangs on the sign of the
    // direction the looks' colours vary most in, which is this port's to choose: its largest part is above
    // 0. With that rule the sides stand as the measured program has them in every case of the table.
    const bool straight = got[0] == want[0] && got[1] == want[1];
    const bool other_way = got[0] == want[1] && got[1] == want[0];
    Expect(
        straight,
        name + ": the two sides' numbers with their sightings and minutes, in the table's order: " +
            SuggestedSideText(suggestion.sides[0]) + " | " + SuggestedSideText(suggestion.sides[1]));
    turned += !straight && other_way;
    for (const auto& side : suggestion.sides) {
      numbers += side.size();
      empty_sides += side.empty();
      for (size_t i = 0; i < side.size(); ++i) {
        weak += side[i].number <= 10;
        Expect(
            i == 0 || side[i - 1].sightings > side[i].sightings ||
                (side[i - 1].sightings == side[i].sightings && side[i - 1].number < side[i].number),
            name + ": a side's numbers stand by falling sightings, then by rising number");
      }
    }
  }
  Expect(changed == 19 && known_cases == 2, "The cases that change a setting or know a team");
  Expect(
      found == 26 && numbers == 307 && weak >= 3, "Sides were found, with hundreds of numbers, weak ones among them");
  Expect(empty_sides >= 8, "And sides without a number");
  std::cout << "the suggestion: " << numbers << " numbers in " << found << " cases, " << turned
            << " with the two sides the other way round\n";

  // 17. Without a roster: both teams' numbers are found from the reads and colours alone, and nothing else.
  {
    const Made& made = GameOf("number_the_roster_lacks");
    const SolverSuggestion suggestion =
        Take(SuggestRoster(made.view, baseline.front, baseline.suggest), "suggest_roster");
    std::array<std::set<int>, 2> worn, suggested;
    for (const auto& entry : made.game.truth)
      worn[entry.first.first == 'A' ? 0 : 1].insert(entry.first.second);
    for (size_t side = 0; side < 2; ++side)
      for (const SolverSuggestedNumber& number : suggestion.sides[side])
        suggested[side].insert(number.number);
    Expect(
        worn[0].size() == 10 && worn[1].size() == 10 &&
            ((suggested[0] == worn[0] && suggested[1] == worn[1]) ||
             (suggested[0] == worn[1] && suggested[1] == worn[0])),
        "suggest_roster: twenty numbers in two sides, and nothing else");
  }
  // An evidence the stock reader did not read: the suggestion has nothing to read with, and says so.
  {
    Evidence evidence = GameOf("same_twice").evidence;
    evidence.meta.erase("reader.stock");
    for (EvidenceRead& read : evidence.reads)
      if (read.reader == "stock")
        read.reader = "pinned";
    const SolverEvidence view = Take(MakeSolverEvidence(evidence), "an evidence of another reader");
    Expect(
        absl::IsFailedPrecondition(SuggestRoster(view, baseline.front, baseline.suggest).status()),
        "An evidence without the stock reader's reads suggests nothing and is refused");
  }
}

// The two sides on colours set by hand: ten bodies, each with one number read at two instants half a second
// apart in each of ten minutes. Two colour numbers vary, the rest are 0.5 for everybody. Two bodies wear
// a dark sweater (0 and 0.50 in the two numbers) and four a light one (1 and 0.52), so the groups differ in
// size and the second number's spread is a fiftieth of the first's. Four more bodies wear one-digit numbers,
// which are placed by the two groups' means and have no part in finding them.
struct Body {
  int number;
  // The sweater's first two colour numbers.
  float first, second;
  // What the first number is higher by at the second of a minute's two instants and lower by at the first;
  // and a third number that varies with the body, where it is not the 0.5 of every other number.
  float wobble = 0.0F, third = 0.5F;
  // The colour lacks a number: no pixel of its region lies in the picture.
  bool lacking = false;
  // Another number that is read on the body in its first minutes, as a reader misreads one; and in how many
  // of the ten minutes the body is seen at all.
  int other = -1, other_minutes = 0, minutes = 10;
};
Evidence BodiesEvidence(const std::vector<Body>& bodies);

void TheTwoGroups() {
  const std::vector<Body> bodies = {
      {11, 0.0F, 0.50F},
      {12, 0.0F, 0.50F},
      {21, 1.0F, 0.52F},
      {22, 1.0F, 0.52F},
      {23, 1.0F, 0.52F},
      {24, 1.0F, 0.52F},
      // Just on the dark side of the middle between the two groups, and just on the light side of it. A mean
      // taken over one look too many, or the groups' two sizes confused, moves the middle past the second.
      {5, 0.48F, 0.51F},
      {6, 0.505F, 0.51F},
      // Near the light group in the first number and with the dark group in the second, and the other way
      // round: each is nearer its second number's group once both numbers are brought to one spread, and
      // nearer the other as the numbers stand.
      {7, 0.9F, 0.50F},
      {8, 0.1F, 0.52F}};
  const Evidence evidence = BodiesEvidence(bodies);
  const SolverEvidence view = Take(MakeSolverEvidence(evidence), "the evidence of ten bodies");
  SolverSuggestSettings settings = baseline.suggest;
  settings.weak_min_sightings = 5;
  settings.weak_min_minutes = 4;
  const SolverSuggestion suggestion = Take(SuggestRoster(view, baseline.front, settings), "two groups by hand");
  Expect(suggestion.found, "Two sides are found");
  // The dark sweaters lie below the looks' mean in both numbers, so they are the first side.
  Expect(
      SuggestedSideText(suggestion.sides[0]) == "5,7,11,12" &&
          SuggestedSideText(suggestion.sides[1]) == "6,8,21,22,23,24",
      "A look goes to the nearer group's mean, by numbers of one spread: " + SuggestedSideText(suggestion.sides[0]) +
          " | " + SuggestedSideText(suggestion.sides[1]));
  for (const auto& side : suggestion.sides)
    for (const SolverSuggestedNumber& number : side)
      Expect(number.sightings == 10 && number.minutes == 10, "Ten sightings in ten minutes each");
  // The same looks where the grouping may take one round: the first guess is the side of the mean each look
  // lies on along the direction they vary most in, which is right here.
  settings.rounds = 1;
  const SolverSuggestion once = Take(SuggestRoster(view, baseline.front, settings), "two groups in one round");
  Expect(
      SuggestedSideText(once.sides[0]) == "5,7,11,12" && SuggestedSideText(once.sides[1]) == "6,8,21,22,23,24",
      "One round is enough where the first guess is right");
  // Fewer looks of two-digit numbers than are asked for: nothing is suggested. As many as are asked for: two sides.
  settings.min_looks = 121;
  Expect(!Take(SuggestRoster(view, baseline.front, settings), "too few looks").found, "120 looks where 121 are asked");
  settings.min_looks = 120;
  Expect(Take(SuggestRoster(view, baseline.front, settings), "looks enough").found, "120 looks where 120 are asked");

  // Which group stands first hangs on the sign of the direction the looks vary most in, and the sign is the
  // one that puts the direction's largest part above 0. Here the first colour number has by far the widest
  // spread as it stands and is the least told by the sweater: it wobbles by 0.3 around 0.7 for the dark
  // bodies and around 0.3 for the light ones, while the second and the third number say the sweater exactly,
  // low for dark and high for light. So the largest part of the direction is the second number's, and the
  // dark bodies, low in it, are the first side.
  {
    const std::vector<Body> wobbling = {
        {11, 0.7F, 0.50F, 0.3F, 0.50F},
        {12, 0.7F, 0.50F, 0.3F, 0.50F},
        {21, 0.3F, 0.52F, 0.3F, 0.52F},
        {22, 0.3F, 0.52F, 0.3F, 0.52F},
        {23, 0.3F, 0.52F, 0.3F, 0.52F},
        {24, 0.3F, 0.52F, 0.3F, 0.52F}};
    const SolverEvidence wobbly = Take(MakeSolverEvidence(BodiesEvidence(wobbling)), "bodies that wobble");
    const SolverSuggestion sides = Take(SuggestRoster(wobbly, baseline.front, baseline.suggest), "a wobbling number");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "11,12" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23,24",
        "The first side is the one low in the direction's largest part: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
  }
  // Where the direction is not found. The first colour number wobbles as above and says nothing of the
  // sweater at all: 0.2 and 0.8 for everybody. It is the widest number as it stands and varies with no
  // other, so the search, which begins at the widest number's column, never leaves that column
  // (`WidestDirection` says so), although the looks vary twice as much along the second and the third
  // number together, which say the sweater. The first guess splits the looks by the instant, each look is
  // nearest its own instant's mean, every sighting has a look on either side, and no number is suggested.
  {
    const std::vector<Body> alone = {
        {11, 0.5F, 0.50F, 0.3F, 0.45F},
        {12, 0.5F, 0.50F, 0.3F, 0.45F},
        {13, 0.5F, 0.50F, 0.3F, 0.45F},
        {21, 0.5F, 0.52F, 0.3F, 0.55F},
        {22, 0.5F, 0.52F, 0.3F, 0.55F},
        {23, 0.5F, 0.52F, 0.3F, 0.55F}};
    const SolverEvidence across = Take(MakeSolverEvidence(BodiesEvidence(alone)), "a widest number of its own");
    const SolverSuggestion sides = Take(SuggestRoster(across, baseline.front, baseline.suggest), "a column across");
    Expect(
        sides.found && sides.sides[0].empty() && sides.sides[1].empty(),
        "A widest number that varies with no other keeps the search from the sweaters' direction: " +
            SuggestedSideText(sides.sides[0]) + " | " + SuggestedSideText(sides.sides[1]));
    // The same bodies where the first number is a hundredth higher on the light sweaters, so that it varies
    // with the sweater a little: the direction is found, and the two sides with it.
    std::vector<Body> shared = alone;
    for (Body& body : shared)
      if (body.number > 20)
        body.first = 0.51F;
    const SolverEvidence found = Take(MakeSolverEvidence(BodiesEvidence(shared)), "a widest number that shares");
    const SolverSuggestion told = Take(SuggestRoster(found, baseline.front, baseline.suggest), "a column that shares");
    Expect(
        told.found && SuggestedSideText(told.sides[0]) == "11,12,13" && SuggestedSideText(told.sides[1]) == "21,22,23",
        "The least share of the widest number in the sweaters' direction finds it: " +
            SuggestedSideText(told.sides[0]) + " | " + SuggestedSideText(told.sides[1]));
  }
  // A sighting whose looks are divided between the two sides belongs to neither: a body that is dark at one
  // of a minute's two instants and light at the other is suggested for no side.
  {
    const std::vector<Body> some = {
        {11, 0.0F, 0.50F},
        {12, 0.0F, 0.50F},
        {21, 1.0F, 0.52F},
        {22, 1.0F, 0.52F},
        {23, 1.0F, 0.52F},
        {24, 1.0F, 0.52F},
        {44, 0.5F, 0.51F, 0.5F}};
    const SolverEvidence divided = Take(MakeSolverEvidence(BodiesEvidence(some)), "a body of both colours");
    const SolverSuggestion sides = Take(SuggestRoster(divided, baseline.front, baseline.suggest), "a divided sighting");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "11,12" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23,24",
        "A sighting of both colours is on no side: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
    // The share that puts a sighting on a side is reached where it is met exactly. Asked for a half, the
    // body's sightings, half on the second side, are the second side's.
    SolverSuggestSettings share = baseline.suggest;
    share.side_share = 0.5;
    const SolverSuggestion half = Take(SuggestRoster(divided, baseline.front, share), "a share of a half");
    Expect(
        SuggestedSideText(half.sides[0]) == "11,12" && SuggestedSideText(half.sides[1]) == "21,22,23,24,44",
        "A sighting with exactly the share of the second side's looks is the second side's: " +
            SuggestedSideText(half.sides[0]) + " | " + SuggestedSideText(half.sides[1]));
    // Asked for every look, a sighting none of whose looks is the second side's is the first side's.
    share.side_share = 1.0;
    const SolverSuggestion every = Take(SuggestRoster(divided, baseline.front, share), "a share of all");
    Expect(
        SuggestedSideText(every.sides[0]) == "11,12" && SuggestedSideText(every.sides[1]) == "21,22,23,24",
        "A sighting with none of the second side's looks is the first side's where every look is asked for: " +
            SuggestedSideText(every.sides[0]) + " | " + SuggestedSideText(every.sides[1]));
  }
  // The two rules at the number where each turns, on bodies that were looked for: in each of these three
  // cases a product that is fused into the sum after it puts a body on the other side, so they hold the
  // target's -ffp-contract=off. First the nearer mean. A body whose colour is exactly the middle of the two
  // sweaters' is as far from one side's mean as from the other's; the second side's is not the nearer, so
  // the body is the first side's. (One dark sweater and four light ones: with the product of the spread's
  // sum fused, the middle body comes out nearer the second side.)
  {
    const std::vector<Body> middle = {
        {11, 0.0F, 0.50F},
        {21, 0.65625F, 0.50F},
        {22, 0.65625F, 0.50F},
        {23, 0.65625F, 0.50F},
        {24, 0.65625F, 0.50F},
        {5, 0.328125F, 0.50F}};
    const SolverEvidence view = Take(MakeSolverEvidence(BodiesEvidence(middle)), "a body in the middle");
    const SolverSuggestion sides = Take(SuggestRoster(view, baseline.front, baseline.suggest), "a body in the middle");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "5,11" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23,24",
        "A body exactly in the middle of the two sides' means is the first side's: " +
            SuggestedSideText(sides.sides[0]) + " | " + SuggestedSideText(sides.sides[1]));
  }
  // Then the first guess. Two colour numbers that vary together give a direction of two equal parts, and two
  // bodies whose colours lie on either side of the looks' mean, as far above it in one number as below it in
  // the other, lie exactly across that direction: neither is beyond the middle, so both are the first
  // side's at the first guess and stay there, each nearer that side's mean once it is of it. Twice, with
  // other sweaters and the two bodies last and first: with a product fused (of the scatter, of the
  // direction's length, of the direction itself, or of a look's place along it) the two parts come out
  // unequal or a place comes out beyond the middle, and one of the two bodies or both go to the second side.
  {
    const std::vector<Body> last = {
        {11, 0.0F, 0.0F},
        {12, 0.0F, 0.0F},
        {21, 0.625F, 0.625F},
        {22, 0.625F, 0.625F},
        {23, 0.625F, 0.625F},
        {31, 0.421875F, 0.328125F},
        {32, 0.328125F, 0.421875F}};
    const SolverEvidence view = Take(MakeSolverEvidence(BodiesEvidence(last)), "two bodies across the direction");
    const SolverSuggestion sides =
        Take(SuggestRoster(view, baseline.front, baseline.suggest), "two bodies across the direction");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "11,12,31,32" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23",
        "Two bodies exactly across the direction are the first side's: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
    const std::vector<Body> first = {
        {31, 0.109375F, 0.078125F},
        {32, 0.078125F, 0.109375F},
        {11, 0.0F, 0.0F},
        {12, 0.0F, 0.0F},
        {13, 0.0F, 0.0F},
        {21, 0.1875F, 0.1875F},
        {22, 0.1875F, 0.1875F},
        {23, 0.1875F, 0.1875F}};
    const SolverEvidence other = Take(MakeSolverEvidence(BodiesEvidence(first)), "two bodies across, first");
    const SolverSuggestion again =
        Take(SuggestRoster(other, baseline.front, baseline.suggest), "two bodies across, first");
    Expect(
        again.found && SuggestedSideText(again.sides[0]) == "11,12,13,31,32" &&
            SuggestedSideText(again.sides[1]) == "21,22,23",
        "And with other sweaters, the two bodies first: " + SuggestedSideText(again.sides[0]) + " | " +
            SuggestedSideText(again.sides[1]));
  }
  // A number that a side shows on the tracker ids of a number it shows more often is that number misread:
  // the body that wears 15 is read as 5 in its first four minutes and as 15 in the six after them, so 5
  // stands on the id of 15 in all four of its sightings and is not suggested, and 15, which the side shows
  // more often, is. And a one-digit number needs more sightings than a two-digit one: 9 and 31 are each seen
  // in nine minutes, which is enough for 31 and one short for 9.
  {
    const std::vector<Body> some = {
        {11, 0.0F, 0.50F},
        {12, 0.0F, 0.50F},
        {15, 0.0F, 0.50F, 0.0F, 0.5F, false, 5, 4},
        {9, 0.0F, 0.50F, 0.0F, 0.5F, false, -1, 0, 9},
        {21, 1.0F, 0.52F},
        {22, 1.0F, 0.52F},
        {23, 1.0F, 0.52F},
        {31, 1.0F, 0.52F, 0.0F, 0.5F, false, -1, 0, 9}};
    const SolverEvidence misread = Take(MakeSolverEvidence(BodiesEvidence(some)), "a number misread");
    SolverSuggestSettings few = baseline.suggest;
    few.weak_min_sightings = 4;
    few.weak_min_minutes = 4;
    SolverSuggestion sides = Take(SuggestRoster(misread, baseline.front, few), "a number misread on an id");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "9,11,12,15" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23,31",
        "A number on the ids of a number the side shows more often is not suggested: " +
            SuggestedSideText(sides.sides[0]) + " | " + SuggestedSideText(sides.sides[1]));
    // Where sharing an id rules nothing out, 5 is a number like another; where it rules out a number all of
    // whose sightings share one, 5 is that number, at exactly the share.
    few.max_shared = 1.01;
    sides = Take(SuggestRoster(misread, baseline.front, few), "no rule against a shared id");
    Expect(SuggestedSideText(sides.sides[0]) == "5,9,11,12,15", "Without the rule 5 is suggested too");
    few.max_shared = 1.0;
    sides = Take(SuggestRoster(misread, baseline.front, few), "every sighting on a shared id");
    Expect(
        SuggestedSideText(sides.sides[0]) == "9,11,12,15",
        "A number all of whose sightings share an id is not suggested where all is the share asked for: " +
            SuggestedSideText(sides.sides[0]));
    // With the baseline's thresholds a one-digit number needs ten sightings in six minutes.
    sides = Take(SuggestRoster(misread, baseline.front, baseline.suggest), "the baseline's thresholds");
    Expect(
        SuggestedSideText(sides.sides[0]) == "11,12,15" && SuggestedSideText(sides.sides[1]) == "21,22,23,31",
        "Nine sightings are enough for 31 and one short for 9: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
  }
  // The evidence's first look and its first read count like every other: the body of both colours stands
  // first here, dark at the first instant, and one sighting in one minute is asked for. With its first look
  // or its first read left out, its first sighting would be all light and it would be the second side's.
  {
    const std::vector<Body> some = {
        {44, 0.5F, 0.51F, 0.5F},
        {11, 0.0F, 0.50F},
        {12, 0.0F, 0.50F},
        {21, 1.0F, 0.52F},
        {22, 1.0F, 0.52F},
        {23, 1.0F, 0.52F},
        {24, 1.0F, 0.52F}};
    const SolverEvidence divided = Take(MakeSolverEvidence(BodiesEvidence(some)), "a body of both colours, first");
    SolverSuggestSettings once = baseline.suggest;
    once.min_sightings = 1;
    once.min_minutes = 1;
    const SolverSuggestion sides = Take(SuggestRoster(divided, baseline.front, once), "one sighting is enough");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "11,12" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23,24",
        "The first look and the first read of the evidence count for their sighting: " +
            SuggestedSideText(sides.sides[0]) + " | " + SuggestedSideText(sides.sides[1]));
  }
  // Two numbers on one id that the side shows equally often: neither is the other misread, and both are
  // suggested. The body is read as 5 in its first five minutes and as 15 in its last five.
  {
    const std::vector<Body> some = {
        {11, 0.0F, 0.50F},
        {12, 0.0F, 0.50F},
        {15, 0.0F, 0.50F, 0.0F, 0.5F, false, 5, 5},
        {21, 1.0F, 0.52F},
        {22, 1.0F, 0.52F},
        {23, 1.0F, 0.52F}};
    const SolverEvidence level = Take(MakeSolverEvidence(BodiesEvidence(some)), "two numbers as often on an id");
    SolverSuggestSettings few = baseline.suggest;
    few.weak_min_sightings = 4;
    few.weak_min_minutes = 4;
    const SolverSuggestion sides = Take(SuggestRoster(level, baseline.front, few), "as often on one id");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "5,11,12,15" &&
            SuggestedSideText(sides.sides[1]) == "21,22,23",
        "Two numbers a side shows equally often on one id are both suggested: " + SuggestedSideText(sides.sides[0]) +
            " | " + SuggestedSideText(sides.sides[1]));
  }
  // Numbers that are known and that neither side holds say nothing of which side is the known team's: the
  // two sides stay in their order, and the suggestion says that the known numbers did not tell them apart.
  {
    const std::vector<int> known = {98, 99};
    const SolverSuggestion sides =
        Take(SuggestRoster(view, baseline.front, settings, &known), "known numbers nobody wears");
    Expect(
        SuggestedSideText(sides.sides[0]) == "5,7,11,12" && SuggestedSideText(sides.sides[1]) == "6,8,21,22,23,24",
        "The sides keep their order where neither holds more of the known numbers: " +
            SuggestedSideText(sides.sides[0]) + " | " + SuggestedSideText(sides.sides[1]));
    Expect(!sides.known_first, "Known numbers that neither side holds do not say which side is the known team's");
    // Nor do known numbers of which each side holds as many: one of each here, and one nobody wears.
    const std::vector<int> one_each = {11, 21, 99};
    const SolverSuggestion level =
        Take(SuggestRoster(view, baseline.front, settings, &one_each), "one known number a side");
    Expect(
        !level.known_first && SuggestedSideText(level.sides[0]) == "5,7,11,12" &&
            SuggestedSideText(level.sides[1]) == "6,8,21,22,23,24",
        "Known numbers of which each side holds as many say nothing, and the sides keep their order");
    // The side that holds more of them is the known team's and stands first: the side that stood first, and
    // the one that stood second.
    const std::vector<int> more_dark = {11, 12, 21};
    const SolverSuggestion dark = Take(SuggestRoster(view, baseline.front, settings, &more_dark), "more on the first");
    Expect(
        dark.known_first && SuggestedSideText(dark.sides[0]) == "5,7,11,12" &&
            SuggestedSideText(dark.sides[1]) == "6,8,21,22,23,24",
        "The first side holds more of the known numbers: it is the known team's, and stays first");
    const std::vector<int> more_light = {11, 21, 22};
    const SolverSuggestion light =
        Take(SuggestRoster(view, baseline.front, settings, &more_light), "more on the second");
    Expect(
        light.known_first && SuggestedSideText(light.sides[0]) == "6,8,21,22,23,24" &&
            SuggestedSideText(light.sides[1]) == "5,7,11,12",
        "The second side holds more of the known numbers: it is the known team's, and stands first");
    // Without known numbers nothing is said of a team.
    Expect(!suggestion.known_first && !once.known_first, "A suggestion without known numbers names no known side");
  }
  // The first colour number is the same for everybody: the direction is found all the same, from the
  // numbers that vary.
  {
    const std::vector<Body> level = {
        {11, 0.5F, 0.50F, 0.0F, 0.2F},
        {12, 0.5F, 0.50F, 0.0F, 0.2F},
        {21, 0.5F, 0.52F, 0.0F, 0.9F},
        {22, 0.5F, 0.52F, 0.0F, 0.9F},
        {23, 0.5F, 0.52F, 0.0F, 0.9F}};
    const SolverEvidence flat = Take(MakeSolverEvidence(BodiesEvidence(level)), "a first number that never varies");
    const SolverSuggestion sides = Take(SuggestRoster(flat, baseline.front, baseline.suggest), "a level first number");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "11,12" && SuggestedSideText(sides.sides[1]) == "21,22,23",
        "Two sides where the first colour number says nothing: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
  }
  // A look whose colour lacks a number has no part in the two groups and belongs to no side: a body all of
  // whose looks lack one is suggested for neither, however often its number is read.
  {
    std::vector<Body> some = bodies;
    some.push_back({33, 0.0F, 0.50F, 0.0F, 0.5F, true});
    const SolverEvidence lacking = Take(MakeSolverEvidence(BodiesEvidence(some)), "a body without a whole colour");
    settings.min_looks = 40;
    const SolverSuggestion sides =
        Take(SuggestRoster(lacking, baseline.front, settings), "a colour that lacks a number");
    Expect(
        sides.found && SuggestedSideText(sides.sides[0]) == "5,7,11,12" &&
            SuggestedSideText(sides.sides[1]) == "6,8,21,22,23,24",
        "A body whose colour lacks a number is on no side: " + SuggestedSideText(sides.sides[0]) + " | " +
            SuggestedSideText(sides.sides[1]));
    settings.min_looks = 121;
    Expect(
        !Take(SuggestRoster(lacking, baseline.front, settings), "its looks do not count").found,
        "And its looks are none of the looks the two groups are found from");
    // Whichever number it lacks: the first of them, or the last.
    settings.min_looks = 40;
    for (const size_t lacked : {size_t{0}, kEvidenceColourValues - 1}) {
      Evidence other = BodiesEvidence(some);
      for (EvidenceLook& look : other.looks)
        if (look.ordinal == static_cast<int64_t>(some.size() - 1)) {
          look.colour[40] = 0.5F;
          look.colour[lacked] = std::numeric_limits<float>::quiet_NaN();
        }
      const SolverEvidence without = Take(MakeSolverEvidence(other), "a body without one colour number");
      const SolverSuggestion of_other =
          Take(SuggestRoster(without, baseline.front, settings), "a colour that lacks one number");
      Expect(
          of_other.found && SuggestedSideText(of_other.sides[0]) == "5,7,11,12" &&
              SuggestedSideText(of_other.sides[1]) == "6,8,21,22,23,24",
          "A body whose colour lacks number " + std::to_string(lacked) +
              " is on no side: " + SuggestedSideText(of_other.sides[0]) + " | " + SuggestedSideText(of_other.sides[1]));
    }
  }
}

// Bodies seen at two instants half a second apart in each of ten minutes, each with its number read by the
// stock reader and its sweater's two colour numbers; every other colour number is 0.5.
Evidence BodiesEvidence(const std::vector<Body>& bodies) {
  Evidence evidence;
  evidence.meta = {{"reader.stock", "made-up"}, {"band.band", "made-up"}, {"band.torso", "made-up"}};
  for (int64_t minute = 0; minute < 10; ++minute)
    for (const int64_t half : {0, 1}) {
      EvidenceInstant instant;
      instant.k = static_cast<int64_t>(evidence.instants.size());
      instant.frame = instant.k * 30;
      instant.sample_id = instant.frame + 1;
      instant.pts_ns = minute * 60'000'000'000 + half * 500'000'000;
      instant.archive_pts_ns = instant.pts_ns;
      const int64_t before = static_cast<int64_t>(evidence.looks.size());
      evidence.instants.push_back(instant);
      for (size_t body = 0; body < bodies.size(); ++body) {
        if (minute >= bodies[body].minutes)
          continue;
        EvidenceLook look;
        look.k = instant.k;
        look.ordinal = static_cast<int64_t>(body);
        look.track_id = 100 + body;
        look.left = 100.0 * static_cast<double>(body);
        look.top = 100;
        look.width = 60;
        look.height = 150;
        look.score = 0.9;
        look.source_height = 150;
        look.in_source = true;
        look.inside_box = 1;
        look.colour.fill(0.5F);
        look.colour[0] = bodies[body].first + (half == 1 ? bodies[body].wobble : -bodies[body].wobble);
        look.colour[1] = bodies[body].second;
        look.colour[2] = bodies[body].third;
        if (bodies[body].lacking)
          look.colour[40] = std::numeric_limits<float>::quiet_NaN();
        evidence.looks.push_back(look);
        EvidenceRead read;
        read.k = instant.k;
        read.ordinal = look.ordinal;
        read.reader = "stock";
        read.band = "torso";
        read.inside = 1;
        read.text = std::to_string(minute < bodies[body].other_minutes ? bodies[body].other : bodies[body].number);
        read.confidence = 0.95;
        evidence.reads.push_back(read);
      }
      evidence.instants.back().looks = static_cast<int64_t>(evidence.looks.size()) - before;
    }
  return evidence;
}

// ---- The list a solve writes.

constexpr char kRunId[] = "0f000000-0000-4000-8000-00000000000a";
constexpr char kHash[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr int64_t kOriginNs = 300'000'000'000;

// A made-up game's evidence as a scan states it: the run, the archive and the clock in its meta rows, and a
// Program camera of the whole canvas at every instant, which a picture of half the canvas's size shows.
Evidence Scanned(const std::string& game) {
  Evidence evidence = GameOf(game).evidence;
  evidence.meta["game.id"] = "game-a";
  evidence.meta["run.id"] = kRunId;
  evidence.meta["database.name"] = "game-a_telemetry-3.db";
  evidence.meta["run.samples"] = "21000";
  evidence.meta["run.frame_period_ns"] = "16683333";
  evidence.meta["origin.ns"] = std::to_string(kOriginNs);
  evidence.meta["origin.source"] = "launch.start-time-ns";
  evidence.meta["archive.name"] = "game-a-program_4k_output-with-audio-3.mp4";
  evidence.meta["archive.route"] = "program_4k";
  evidence.meta["archive.pairing"] = "name";
  evidence.meta["archive.frames"] = "20998";
  evidence.meta["archive.size"] = "123456789";
  evidence.meta["archive.width"] = "2000";
  evidence.meta["archive.height"] = "500";
  evidence.meta["offset.left_ns"] = "18227309";
  evidence.meta["offset.right_ns"] = "0";
  evidence.meta["source_start.GX010001.MP4"] = "00:00:01.500";
  evidence.meta["source_start.GX010002.MP4"] = "0";
  evidence.meta["first_chapter.left"] = "GX010001.MP4";
  evidence.meta["first_chapter.right"] = "GX010002.MP4";
  evidence.meta["scanner.version"] = "scan-1";
  evidence.meta["play.model"] = "play-v1";
  for (EvidenceInstant& instant : evidence.instants) {
    instant.camera_left = 0;
    instant.camera_top = 0;
    instant.camera_width = 4000;
    instant.camera_height = 1000;
  }
  return evidence;
}
Roster RosterOf(const std::string& home, const std::string& away) {
  Roster roster;
  roster.revision = 3;
  roster.own = "home";
  roster.home = Take(ParseRosterSide(home), "a roster's home side");
  roster.away = Take(ParseRosterSide(away), "a roster's away side");
  return roster;
}
SolveRequest Request() {
  SolveRequest request;
  request.created_utc = "2026-12-30T12:00:00Z";
  request.evidence_name = "shifts-3.evidence";
  request.evidence_sha256 = kHash;
  return request;
}
const Player* PlayerOf(const ShiftList& list, const std::string& side, const std::string& number) {
  for (const Player& player : list.players)
    if (player.side == side && player.number == number)
      return &player;
  return nullptr;
}
bool Warns(const ShiftList& list, const std::string& words) {
  for (const std::string& warning : list.warnings)
    if (warning.find(words) != std::string::npos)
      return true;
  return false;
}
// Whether one of the list's warnings is this sentence and nothing more.
bool WarnsWhole(const ShiftList& list, const std::string& sentence) {
  return std::find(list.warnings.begin(), list.warnings.end(), sentence) != list.warnings.end();
}
int64_t ShiftsOf(const ShiftList& list) {
  int64_t shifts = 0;
  for (const Player& player : list.players)
    shifts += static_cast<int64_t>(player.shifts.size());
  return shifts;
}
// A list's text with another list's origin in the two places that state one: what of a list does not depend
// on the part of a millisecond its run begins at.
std::string TextAtTheOriginOf(ShiftList list, const ShiftList& other) {
  list.clock.origin_ns = other.clock.origin_ns;
  if (list.source.archive && other.source.archive)
    list.source.archive->start_time_ms = other.source.archive->start_time_ms;
  return Take(PrintShiftList(list), "a list's text");
}
constexpr char kHome[] = "11,12,13,14,15,16,17,18,19,21";
constexpr char kAway[] = "31,32,33,34,35,36,37,38,39,41";

void TheSides() {
  // Numbers by value, goalies apart, the unreadable apart, the undressed nowhere.
  {
    const SolverSides sides = Take(SolverSidesOf(RosterOf("4,07,17,g31,u1,x9,u2,00", "")), "a roster");
    Expect(sides.home.team.skaters == std::vector<int>({4, 7, 17, 0}), "A side's dressed skaters, by value, in order");
    Expect(sides.home.team.goalies == std::vector<int>({31}), "Its goalies");
    Expect(sides.home.unreadable == std::vector<std::string>({"u1", "u2"}), "The sweaters without a number");
    Expect(
        sides.home.Spell(7) == "07" && sides.home.Spell(0) == "00" && sides.home.Spell(4) == "4" &&
            sides.home.Spell(31) == "31",
        "A number is spelled as the roster spells it");
    Expect(sides.home.Spell(9) == "9" && sides.home.Spell(21) == "21", "And one the roster lacks as its value");
    Expect(!sides.home.empty && sides.away.empty, "A side with players; a side nobody typed");
    Expect(sides.away.team.skaters.empty() && sides.away.team.goalies.empty(), "Nobody typed: nobody");
  }
  {
    const SolverSides sides = Take(SolverSidesOf(RosterOf("x9,x07", "12")), "a roster");
    Expect(sides.home.team.skaters.empty() && !sides.home.empty, "A side of players who are not dressed is typed");
    Expect(sides.away.team.skaters == std::vector<int>({12}), "The other side");
  }
  // Two dressed players of one value.
  Expect(
      Refuses(
          SolverSidesOf(RosterOf("4,7,07", "")).status(),
          absl::StatusCode::kInvalidArgument,
          "The roster lists home:7 and home:07 as dressed: a read cannot tell the two apart, so they are one "
          "number to the solver. Mark one of them as not dressed, or take it out"),
      "7 and 07 of one side are refused");
  Expect(
      Refuses(
          SolverSidesOf(RosterOf("", "g0,00")).status(),
          absl::StatusCode::kInvalidArgument,
          "The roster lists away:0 and away:00 as dressed: a read cannot tell the two apart, so they are one "
          "number to the solver. Mark one of them as not dressed, or take it out"),
      "A goalie and a skater of one value are refused");
  Expect(SolverSidesOf(RosterOf("7,x07", "7")).ok(), "One of them not dressed, and the other side's 7: taken");
}

void TheClock() {
  // To the nearest millisecond, a half upwards.
  SolveClock clock;
  clock.origin_ns = 300'000'000'000;
  clock.first_sample_ns = 250'000'000;
  Expect(clock.Ms(250'000'000) == 300'000, "The first sample lies at the origin");
  Expect(clock.SecondMs(10) == 309'750, "A second of the grid, less the first sample's time");
  Expect(clock.Ms(250'499'999) == 300'000 && clock.Ms(250'500'000) == 300'001, "A half millisecond goes upwards");
  Expect(clock.Ms(249'500'000) == 300'000 && clock.Ms(249'499'999) == 299'999, "Also before the first sample");
  clock.origin_ns = 0;
  clock.first_sample_ns = 0;
  Expect(clock.Ms(-1'400'000) == -1 && clock.Ms(-1'500'000) == -1 && clock.Ms(-1'600'000) == -2, "And below zero");
  Expect(clock.Ms(-500'000) == 0 && clock.Ms(-500'001) == -1 && clock.Ms(499'999) == 0, "Around zero");

  Evidence evidence;
  evidence.meta["origin.ns"] = "5000000000";
  evidence.meta["origin.source"] = "sidecar";
  // No instant: the run's clock begins at 0.
  {
    const SolveClock made = Take(SolveClockOf(evidence, std::nullopt), "a clock without an instant");
    Expect(made.origin_ns == 5'000'000'000 && made.first_sample_ns == 0, "The origin the evidence states");
  }
  EvidenceInstant instant;
  instant.frame = 0;
  instant.sample_id = 1;
  instant.pts_ns = 123'000'000;
  evidence.instants.push_back(instant);
  Expect(
      Take(SolveClockOf(evidence, std::nullopt), "a clock").first_sample_ns == 123'000'000,
      "The first sample's time is the time of the instant that shows the archive's first picture");
  // A first instant that is a later picture: its time less its pictures' periods.
  evidence.instants[0].frame = 30;
  evidence.instants[0].pts_ns = 1'000'000'000;
  Expect(
      Refuses(
          SolveClockOf(evidence, std::nullopt).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence's first instant is not the archive's first picture, and it does not state the run's frame "
          "period: the time of the run's first sample cannot be had"),
      "A later first picture without a frame period is refused");
  evidence.meta["run.frame_period_ns"] = "16683333";
  Expect(
      Take(SolveClockOf(evidence, std::nullopt), "a clock").first_sample_ns == 1'000'000'000 - 30 * 16'683'333,
      "A later first picture: its time less thirty frame periods");
  evidence.meta["run.frame_period_ns"] = "0";
  Expect(!SolveClockOf(evidence, std::nullopt).ok(), "A frame period of nothing is none");
  evidence.meta["run.frame_period_ns"] = "x";
  Expect(!SolveClockOf(evidence, std::nullopt).ok(), "A frame period that is no number is none");
  evidence.instants[0].frame = 0;
  // A person's word: taken where the evidence states none, refused where it states another.
  Expect(Take(SolveClockOf(evidence, int64_t{5'000'000'000}), "a clock").origin_ns == 5'000'000'000, "The same word");
  Expect(
      Refuses(
          SolveClockOf(evidence, int64_t{6'000'000'000}).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence states that its run begins at 5000000000 ns of the game (sidecar), and the start that was "
          "given is 6000000000 ns: leave the start out, or scan the run again with it"),
      "Another start than the evidence's is refused");
  evidence.meta.erase("origin.ns");
  Expect(
      Refuses(
          SolveClockOf(evidence, std::nullopt).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence does not state the game time at which its run begins: say it with --game-start TIME"),
      "No origin and no word");
  Expect(Take(SolveClockOf(evidence, int64_t{7'000'000}), "a clock").origin_ns == 7'000'000, "A person's word alone");
  evidence.meta["origin.ns"] = "-1";
  Expect(
      Refuses(
          SolveClockOf(evidence, std::nullopt).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence states a game time before 0 for the start of its run"),
      "An origin before the game is none");
  evidence.meta["origin.ns"] = "0";
  Expect(Take(SolveClockOf(evidence, std::nullopt), "a clock from 0").origin_ns == 0, "A run that begins the game");
  // A first instant before the archive's first picture is none; a frame period of a nanosecond is one.
  evidence.meta["run.frame_period_ns"] = "1";
  evidence.instants[0].frame = 30;
  Expect(
      Take(SolveClockOf(evidence, std::nullopt), "a period of a nanosecond").first_sample_ns == 1'000'000'000 - 30,
      "A frame period of one nanosecond");
  evidence.instants[0].frame = -1;
  Expect(
      absl::IsFailedPrecondition(SolveClockOf(evidence, std::nullopt).status()),
      "A first instant before the archive's first picture");
  evidence.instants[0].frame = 0;
  evidence.meta["origin.ns"] = "12.5";
  Expect(
      Take(SolveClockOf(evidence, int64_t{7'000'000}), "a clock").origin_ns == 7'000'000,
      "An origin that is no whole number is not stated");
}

void TheList() {
  // A plain game, both sides typed.
  const Evidence evidence = Scanned("two_lines");
  const Roster roster = RosterOf(kHome, kAway);
  std::vector<std::pair<int, int>> said;
  const SolveResult result = Take(
      SolveToList(
          evidence,
          roster,
          baseline,
          model,
          Request(),
          {},
          [&](int done, int total) { said.push_back({done, total}); }),
      "two_lines as a list");
  const ShiftList& list = result.list;
  const Solved& solved = SolvedOf("two_lines");
  const SolverVote& vote = solved.solution.vote;
  Expect(ValidateShiftList(list).ok(), "The list keeps a list's rules: " + ValidateShiftList(list).ToString());
  Expect(
      said == std::vector<std::pair<int, int>>({{0, 4}, {1, 4}, {2, 4}, {3, 4}, {4, 4}}),
      "A solve says each of its four steps, and the end");
  // The run, the archive, the evidence and the generator.
  Expect(list.created_utc == "2026-12-30T12:00:00Z" && list.game_id == "game-a" && list.bounds == "stay", "The head");
  Expect(
      list.source.kind == "detected" && list.source.database == "game-a_telemetry-3.db" &&
          list.source.run_id == kRunId && list.source.sample_count == 21000 && list.source.format.empty() &&
          list.source.sha256.empty(),
      "The run the list was detected in");
  Expect(list.source.archive.has_value(), "The archive the evidence was scanned from");
  if (list.source.archive) {
    const ArchiveRecord& archive = *list.source.archive;
    Expect(
        archive.name == "game-a-program_4k_output-with-audio-3.mp4" && archive.route == "program_4k" &&
            archive.pairing == "name" && archive.frames == 20998 && archive.size == 123456789 &&
            archive.start_time_ms == 300000 && archive.width == 2000 && archive.height == 500,
        "The archive as the evidence states it, beginning at the run's origin");
  }
  Expect(
      list.source.evidence && list.source.evidence->name == "shifts-3.evidence" &&
          list.source.evidence->sha256 == kHash &&
          list.source.evidence->looks == static_cast<int64_t>(evidence.looks.size()),
      "The evidence by its name, its hash and its looks");
  Expect(list.source.generator.has_value(), "The generator");
  if (list.source.generator) {
    const Generator& generator = *list.source.generator;
    Expect(
        generator.revision == "solve-1" && generator.solver == "solver-v1" && generator.play_model == "play-v1" &&
            generator.scanner == 1,
        "The solver's version, its model, the play model and the scanner's number");
    Expect(
        generator.parameters_sha256 == json::Sha256Hex(baseline.text) && generator.parameters_sha256.size() == 64,
        "The hash of the solver's settings");
    Expect(generator.roster_sha256 == RosterSha256(roster), "The hash of the roster's numbers");
  }
  // The clock.
  Expect(
      list.clock.origin_ns == kOriginNs && list.clock.origin_source == "launch.start-time-ns" &&
          list.clock.frame_rate == std::pair<int64_t, int64_t>(60000, 1001) && list.clock.left_offset_ns == 18227309 &&
          list.clock.right_offset_ns == 0,
      "The clock: the origin, the frame rate, the stitcher's two offsets");
  Expect(
      list.clock.first_chapters == std::vector<std::string>({"GX010001.MP4", "GX010002.MP4"}),
      "The cameras' first chapters, the left one first");
  Expect(
      list.clock.input_start_times && list.clock.input_start_times.Names().size() == 2 &&
          list.clock.input_start_times.Member("GX010001.MP4").text() == "00:00:01.500" &&
          list.clock.input_start_times.Member("GX010002.MP4").text() == "0",
      "The cameras' starts as the launch wrote them");
  // Play and periods, in game time: the first instant, the archive's first picture, lies 250 ms into the
  // run's clock, so the run's second 10 is 9.75 s after the origin.
  Expect(list.play_source == "telemetry" && list.play && list.play->size() == 5, "The play, from the telemetry");
  if (list.play && !list.play->empty())
    Expect(
        (*list.play)[0].start_ms == 300000 + 10000 - 250 && (*list.play)[0].end_ms == 300000 + 60000 - 250,
        "A play stretch in game time");
  Expect(
      list.periods.size() == 1 && list.periods[0].number == 1 && list.periods[0].start_ms == 309750 &&
          list.periods[0].end_ms == 300000 + 340000 - 250,
      "The period in game time");
  // The players: home's skaters as the roster has them, then away's.
  Expect(list.players.size() == 20 && result.skaters == 20, "Twenty players");
  const std::vector<int> numbers = {11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 31, 32, 33, 34, 35, 36, 37, 38, 39, 41};
  int64_t shifts = 0, candidates = 0, looks = 0, inferred = 0, first_second = 0;
  for (size_t i = 0; i < std::min<size_t>(list.players.size(), 20); ++i) {
    const Player& player = list.players[i];
    const std::string who = player.side + ":" + player.number;
    Expect(
        player.side == (i < 10 ? "home" : "away") && player.number == std::to_string(numbers[i]) && player.role.empty(),
        who + " stands where the roster has him");
    Expect(
        player.shifts.size() == vote.shifts[i].size() && player.candidates.size() == vote.candidates[i].size(),
        who + ": the vote's shifts and candidates");
    for (size_t k = 0; k < std::min(player.shifts.size(), vote.shifts[i].size()); ++k) {
      const Shift& shift = player.shifts[k];
      const SolverVotedShift& voted = vote.shifts[i][k];
      // A shift that begins in the grid's first second begins with the run: the first sample lies a quarter
      // of a second into that second.
      Expect(
          shift.start_ms == std::max<int64_t>(300000, 300000 + voted.start * 1000 - 250) &&
              shift.end_ms == 300000 + voted.end * 1000 - 250,
          who + ": a shift's seconds in game time");
      first_second += voted.start == 0;
      Expect(
          shift.confidence == RoundDecimals(voted.confidence, 3) && shift.votes == RoundDecimals(voted.votes, 3) &&
              shift.posterior == RoundDecimals(voted.posterior, 3),
          who + ": a shift's confidence, votes and posterior to three decimals");
      Expect(shift.reads == voted.reads && shift.inferred == (voted.reads == 0), who + ": a shift's reads");
      Expect(shift.best_look.has_value() == (voted.reads > 0), who + ": a look for a shift with a read, none without");
      inferred += shift.inferred;
      if (shift.best_look) {
        const Look& look = *shift.best_look;
        ++looks;
        Expect(look.time_ms >= shift.start_ms && look.time_ms < shift.end_ms, who + ": the look lies in its shift");
        Expect(look.text == player.number, who + ": the look reads his number");
        Expect(look.confidence >= 0.65 && look.confidence <= 1.0, who + ": the look counts as a read");
        Expect(look.sample_id >= 1 && (look.sample_id - 1) % 30 == 0, who + ": the look's sample is an instant's");
        // The picture shows the whole canvas at half its size.
        Expect(
            look.box[2] == 60 && look.box[3] == 150 && look.archive_box[2] == 30 && look.archive_box[3] == 75,
            who + ": the look's box on the canvas and in the picture");
        Expect(
            std::llabs(look.archive_box[0] * 2 - look.box[0]) <= 2 &&
                std::llabs(look.archive_box[1] * 2 - look.box[1]) <= 2,
            who + ": the box in the picture lies at half the canvas's place");
      }
    }
    for (size_t k = 0; k < std::min(player.candidates.size(), vote.candidates[i].size()); ++k) {
      const Candidate& candidate = player.candidates[k];
      const SolverCandidate& found = vote.candidates[i][k];
      Expect(
          candidate.start_ms == 300000 + found.start * 1000 - 250 &&
              candidate.end_ms == 300000 + found.end * 1000 - 250 &&
              candidate.decoder == SolverDecoderName(found.decoder) && candidate.reads == found.reads &&
              candidate.confidence == RoundDecimals(found.confidence, 3) &&
              candidate.posterior == RoundDecimals(found.posterior, 3),
          who + ": a candidate as the vote has it");
    }
    shifts += static_cast<int64_t>(player.shifts.size());
    candidates += static_cast<int64_t>(player.candidates.size());
  }
  Expect(
      result.shifts == shifts && shifts == 50 && result.candidates == candidates && candidates == 14 &&
          result.inferred == inferred && result.seconds == 346,
      "What a solve counts: the shifts, the candidates, the guesses, the seconds");
  Expect(looks == 50 && inferred == 0, "Every shift of this game has a read, and so a look");
  Expect(first_second == 10, "Ten shifts begin in the grid's first second, and so with the run");
  // The same run where it begins at the game's first millisecond: those ten shifts begin at 0.
  {
    Evidence at_zero = evidence;
    at_zero.meta["origin.ns"] = "0";
    const ShiftList from_zero = Take(SolveToList(at_zero, roster, baseline, model, Request()), "a run from 0").list;
    int64_t at_the_start = 0;
    for (const Player& player : from_zero.players)
      for (const Shift& shift : player.shifts)
        at_the_start += shift.start_ms == 0;
    Expect(at_the_start == 10, "A shift that begins with a run that begins at 0 of the game begins at 0");
  }
  // The surest look: of the looks in the shift that read him, none is surer, and the first of the surest.
  {
    const Player& player = list.players[0];
    const SolverVotedShift& voted = vote.shifts[0][0];
    double best = 0;
    int64_t best_sample = 0;
    const SolverReads& stock = solved.solution.paths.front.reads[0];
    for (size_t look = 0; look < solved.made->view.looks(); ++look) {
      const double t = solved.made->view.look_t[look];
      if (std::floor(t) < static_cast<double>(voted.start) || std::floor(t) >= static_cast<double>(voted.end))
        continue;
      if (!stock.Counts(look) || !(stock.text[look] == SolverText::OfNumber(11)) ||
          !(solved.solution.paths.front.z[look] > 0))
        continue;
      if (stock.confidence[look] > best) {
        best = stock.confidence[look];
        best_sample = evidence.instants[static_cast<size_t>(evidence.looks[look].k)].sample_id;
      }
    }
    Expect(
        player.shifts[0].best_look && best > 0 && player.shifts[0].best_look->confidence == best &&
            player.shifts[0].best_look->sample_id == best_sample,
        "The look is the surest read of his number in the shift, the first of those as sure");
  }
  // The two sides.
  Expect(list.home && list.away, "A report a side");
  if (list.home && list.away) {
    Expect(
        list.home->decided_by ==
                "the colour of the sweaters, learnt in this game from the looks that read a number only one side's "
                "roster lists" &&
            list.away->decided_by == list.home->decided_by,
        "How the sides were told apart");
    Expect(list.home->matched_numbers == 10 && list.away->matched_numbers == 10, "Every number was read");
    Expect(list.home->sweater_rgb && list.away->sweater_rgb, "A colour a side");
    if (list.home->sweater_rgb && list.away->sweater_rgb) {
      const auto& dark = *list.home->sweater_rgb;
      const auto& light = *list.away->sweater_rgb;
      Expect(
          std::llabs(dark[0] - 40) <= 3 && std::llabs(dark[1] - 45) <= 3 && std::llabs(dark[2] - 70) <= 4,
          "Home's sweaters are the dark ones the game was made with");
      Expect(
          std::llabs(light[0] - 215) <= 9 && std::llabs(light[1] - 215) <= 9 && std::llabs(light[2] - 210) <= 9,
          "Away's are the light ones");
    }
    Expect(
        list.home->discovered.empty() && list.home->replaced.empty() && list.home->never_read.empty(),
        "Nothing found beyond the roster, nothing taken off it, nobody unread");
  }
  Expect(list.unnamed.empty() && list.off_roster.empty() && list.warnings.empty(), "Nothing unnamed, no warning");
  Expect(result.suggested_side.empty() && result.suggested.empty() && result.unnamed == 0, "No side was suggested");
  // The list as its file's text, and read again.
  {
    const std::string text = Take(PrintShiftList(list), "the list's text");
    const ShiftList read = Take(ParseShiftList(text), "the list read again");
    Expect(Take(PrintShiftList(read), "the text again") == text, "The list's text reads back as it was written");
    const SolveResult again = Take(SolveToList(evidence, roster, baseline, model, Request()), "the same again");
    Expect(Take(PrintShiftList(again.list), "the second text") == text, "The same solve twice writes the same bytes");
    Expect(
        text.find("\"best_look\"") != std::string::npos && text.find("\"candidates\"") != std::string::npos &&
            text.find("\"roster_sha256\"") != std::string::npos && text.find("\"sweater_rgb\"") != std::string::npos,
        "The text holds the looks, the candidates, the roster's hash and the sweaters' colour");
  }
}

void TheListsOfOtherGames() {
  // A number the roster lacks, and the listed one it replaces.
  {
    const SolveResult result = Take(
        SolveToList(
            Scanned("number_the_roster_lacks"),
            RosterOf("11,12,13,14,15,16,17,18,19,75", kAway),
            baseline,
            model,
            Request()),
        "number_the_roster_lacks as a list");
    const ShiftList& list = result.list;
    Expect(ValidateShiftList(list).ok(), "number_the_roster_lacks: a list");
    Expect(
        list.home && list.home->discovered.size() == 1 && list.home->discovered[0].number == "21" &&
            list.home->discovered[0].looks.value_or(0) >= 12 && list.home->discovered[0].segments.value_or(0) >= 4 &&
            list.home->discovered[0].explained.has_value(),
        "number_the_roster_lacks: 21 is reported as found, with what it was found on");
    Expect(
        list.home && list.home->replaced == std::vector<std::string>({"75"}),
        "number_the_roster_lacks: 75 as replaced");
    Expect(
        list.away && list.away->discovered.empty() && list.away->replaced.empty(),
        "number_the_roster_lacks: away as typed");
    Expect(PlayerOf(list, "home", "75") == nullptr, "number_the_roster_lacks: 75 is no player of the list");
    const Player* found = PlayerOf(list, "home", "21");
    Expect(found && found->shifts.size() >= 3, "number_the_roster_lacks: 21 is a player with his shifts");
    Expect(
        list.players.size() == 20 && list.players[9].side == "home" && list.players[9].number == "21" &&
            list.players[8].number == "19",
        "number_the_roster_lacks: a number found beyond the roster stands last of its side");
    // The same game where the roster lists 21 and marks him as not dressed. The mark keeps him from the
    // solver, which is given the roster without him and finds his number worn all the same: the list is
    // the one above but for the hash of the roster, with 21 and his shifts, found beyond the roster, and 75
    // taken off for him. A command that reads the roster says that he is marked (`list`, and the line
    // `solve` says of a side).
    const SolveResult marked = Take(
        SolveToList(
            Scanned("number_the_roster_lacks"),
            RosterOf("11,12,13,14,15,16,17,18,19,75,x21", kAway),
            baseline,
            model,
            Request()),
        "number_the_roster_lacks with 21 marked as not dressed");
    const Player* worn = PlayerOf(marked.list, "home", "21");
    Expect(
        worn && found && worn->shifts.size() == found->shifts.size() && worn->shifts.size() >= 3,
        "number_the_roster_lacks: a number the roster marks as not dressed is listed where the solver finds it worn");
    Expect(
        marked.list.home && marked.list.home->discovered.size() == 1 &&
            marked.list.home->discovered[0].number == "21" &&
            marked.list.home->replaced == std::vector<std::string>({"75"}),
        "number_the_roster_lacks: he is reported as found, and 75 as taken off for him");
    ShiftList unmarked = list, as_marked = marked.list;
    Expect(
        unmarked.source.generator && as_marked.source.generator &&
            unmarked.source.generator->roster_sha256 != as_marked.source.generator->roster_sha256,
        "number_the_roster_lacks: the two rosters have two hashes");
    if (unmarked.source.generator && as_marked.source.generator)
      as_marked.source.generator->roster_sha256 = unmarked.source.generator->roster_sha256;
    Expect(
        Take(PrintShiftList(as_marked), "the marked list's text") == Take(PrintShiftList(unmarked), "the list's text"),
        "number_the_roster_lacks: the mark changes nothing else of the list, and no warning is stored for it");
  }
  // A goalie, a sweater without a number, a player who is not dressed, a number spelled with a zero.
  {
    const SolveResult result = Take(
        SolveToList(
            Scanned("one_digit_number"),
            RosterOf("11,12,13,07,15,16,17,18,19,21,g1,u1,x99,u2", "31,32,33,34,35,36,37,38,39,10,g30"),
            baseline,
            model,
            Request()),
        "one_digit_number as a list");
    const ShiftList& list = result.list;
    Expect(ValidateShiftList(list).ok(), "one_digit_number: a list: " + ValidateShiftList(list).ToString());
    Expect(
        list.players.size() == 24 && result.skaters == 20,
        "one_digit_number: twenty skaters, two goalies, two without a number");
    const Player* seven = PlayerOf(list, "home", "07");
    Expect(
        seven && !seven->shifts.empty() && PlayerOf(list, "home", "7") == nullptr,
        "one_digit_number: 7 is listed as the roster spells him, 07");
    if (seven && !seven->shifts.empty() && seven->shifts[0].best_look)
      Expect(seven->shifts[0].best_look->text == "7", "one_digit_number: and his look reads what the reader read, 7");
    const Player* goalie = PlayerOf(list, "home", "1");
    Expect(
        goalie && goalie->role == "goalie" && goalie->shifts.empty() && goalie->candidates.empty(),
        "one_digit_number: a goalie is listed without a shift");
    Expect(
        PlayerOf(list, "away", "30") && PlayerOf(list, "away", "30")->role == "goalie",
        "one_digit_number: away's goalie too");
    const Player* bare = PlayerOf(list, "home", "u1");
    Expect(
        bare && bare->role.empty() && bare->shifts.empty() && PlayerOf(list, "home", "u2"),
        "one_digit_number: a sweater without a number is listed without a shift");
    Expect(
        PlayerOf(list, "home", "99") == nullptr,
        "one_digit_number: a player who is not dressed, whose number nobody wears, is not listed");
    Expect(
        list.players[10].number == "1" && list.players[11].number == "u1" && list.players[12].number == "u2" &&
            list.players[13].side == "away",
        "one_digit_number: a side's skaters, then its goalies, then its sweaters without a number");
    Expect(
        Warns(
            list,
            "home: 2 players wear no number a reader reads and have no shift here: only a person's correction "
            "gives one"),
        "one_digit_number: the list says that two players cannot be read");
    Expect(list.warnings.size() == 1, "one_digit_number: and nothing else");
    const SolveResult one = Take(
        SolveToList(
            Scanned("one_digit_number"),
            RosterOf("11,12,13,7,15,16,17,18,19,21,u5", "31,32,33,34,35,36,37,38,39,10"),
            baseline,
            model,
            Request()),
        "one_digit_number with one sweater without a number");
    Expect(
        Warns(one.list, "home: 1 player wears no number a reader reads and has no shift here"),
        "one_digit_number: one such player");
  }
  // A skater who is never read.
  {
    const SolveResult result = Take(
        SolveToList(Scanned("player_never_read"), RosterOf(kHome, kAway), baseline, model, Request()),
        "player_never_read as a list");
    Expect(
        result.list.home && result.list.home->never_read == std::vector<std::string>({"15"}),
        "player_never_read: 15 is reported as never read");
    Expect(
        result.list.home && result.list.home->matched_numbers == 9 && result.list.away->matched_numbers == 10,
        "player_never_read: nine of home's numbers were read");
    const Player* unread = PlayerOf(result.list, "home", "15");
    bool guesses = unread != nullptr;
    for (size_t i = 0; unread && i < unread->shifts.size(); ++i)
      guesses = guesses && unread->shifts[i].inferred && !unread->shifts[i].best_look && unread->shifts[i].reads == 0;
    Expect(guesses, "player_never_read: his shifts are guesses, without a look");
    Expect(result.inferred > 0, "player_never_read: the guesses are counted");
  }
  // A side with four skaters: one place is empty in all of the play.
  {
    const SolveResult result = Take(
        SolveToList(Scanned("short_bench"), RosterOf(kHome, "31,32,33,34"), baseline, model, Request()),
        "short_bench as a list");
    const SolverVote& vote = SolvedOf("short_bench").solution.vote;
    Expect(
        result.list.unnamed.size() == 3 && result.unnamed == 3 && vote.unnamed.size() == 3,
        "short_bench: three unnamed stretches");
    for (size_t i = 0; i < std::min<size_t>(result.list.unnamed.size(), vote.unnamed.size()); ++i) {
      const UnnamedRow& row = result.list.unnamed[i];
      Expect(
          row.side == "away" && row.number.empty() && !row.reads && row.empty_places == 1 &&
              row.start_ms == 300000 + vote.unnamed[i].start * 1000 - 250 &&
              row.end_ms == 300000 + vote.unnamed[i].end * 1000 - 250,
          "short_bench: an unnamed stretch has its side, its place and its seconds in game time");
    }
    Expect(ValidateShiftList(result.list).ok(), "short_bench: a list");
  }
  // No colour model.
  {
    const SolveResult result = Take(
        SolveToList(Scanned("no_colour_labels"), RosterOf(kHome, kHome), baseline, model, Request()),
        "no_colour_labels as a list");
    Expect(
        result.list.home &&
            result.list.home->decided_by ==
                "the roster alone: too few looks read a number only one side's roster lists for the colours of the "
                "sweaters to be learnt" &&
            !result.list.home->sweater_rgb && !result.list.away->sweater_rgb,
        "no_colour_labels: told apart by the roster alone, and no colour");
    Expect(
        Warns(
            result.list,
            "the two sides' sweaters could not be told apart by colour: too few looks read a number only one side's "
            "roster lists. A number both sides wear cannot be placed"),
        "no_colour_labels: the list says so");
  }
  // No play: two decoders had a say, and the list says so; no shift.
  {
    const SolveResult result =
        Take(SolveToList(Scanned("no_play"), RosterOf(kHome, kAway), baseline, model, Request()), "no_play as a list");
    Expect(
        result.shifts == 0 && result.list.play && result.list.play->empty() && result.list.periods.empty(),
        "no_play: no play, no period, no shift");
    // The sentence whole: it names no command, as no warning does.
    Expect(
        WarnsWhole(
            result.list,
            "of the solver's three decoders only these had a say: lineup, presence: the evidence holds no play, no "
            "tracked box or no look"),
        "no_play: the list says which decoders had a say");
    Expect(ValidateShiftList(result.list).ok(), "no_play: a list all the same");
  }
  // Play and looks and no tracked box, and play and tracks and no look: decoder T has no say without either,
  // the other two have theirs, and the sentence is that one.
  for (const bool tracked : {false, true}) {
    Evidence evidence = Scanned("same_twice");
    if (tracked) {
      evidence.looks.clear();
      evidence.reads.clear();
    } else {
      evidence.tracks10.clear();
    }
    const std::string what = tracked ? "An evidence without a look" : "An evidence without a tracked box";
    const SolveResult result = Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), what);
    Expect(
        !evidence.instants.empty() && result.list.play && result.list.play->size() == 3 &&
            WarnsWhole(
                result.list,
                "of the solver's three decoders only these had a say: lineup, presence: the evidence holds no play, "
                "no tracked box or no look"),
        what + ": the list says which decoders had a say");
  }
  // An evidence without an instant: no decoder has a say, and the list says so and holds the roster's players
  // without a shift. Two game times hold no less of it than it has, so they are not refused.
  {
    Evidence evidence = Scanned("same_twice");
    evidence.instants.clear();
    evidence.looks.clear();
    evidence.reads.clear();
    evidence.tracks10.clear();
    evidence.play.clear();
    evidence.periods.clear();
    const SolveResult result = Take(
        SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "an evidence without an instant");
    Expect(
        result.shifts == 0 && result.candidates == 0 && result.list.players.size() == 20,
        "No instant: the roster's players, and no shift");
    Expect(
        WarnsWhole(
            result.list,
            "of the solver's three decoders none had a say: the evidence holds no play, no tracked box or no look"),
        "No instant: the list says that no decoder had a say");
    Expect(ValidateShiftList(result.list).ok(), "No instant: a list all the same");
    SolveRequest between = Request();
    between.from_ms = 300000;
    between.to_ms = 400000;
    const auto cut = SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, between);
    Expect(
        cut.ok() && cut->shifts == 0 &&
            Warns(cut->list, "solved between two game times a person gave: what the evidence holds outside them"),
        "No instant, between two game times: the same list, and not a refusal: " + cut.status().ToString());
  }
  // A roster that gives the solver no skater, on evidence that holds play, tracks and looks. Decoders P and L
  // have nobody to find, and the list says that and not a want of the evidence. A goalie is somebody on the
  // roster to decoder T, which has a say beside him and finds no number; a sweater without a number and a
  // player who is not dressed are not given to the solver, and with them alone no decoder has a say. The
  // goalies' numbers, 30 and 40, are numbers nobody wears. The sentences whole.
  {
    const std::string paths_alone = "of the solver's three decoders only these had a say: paths: ";
    const std::string none = "of the solver's three decoders none had a say: ";
    const std::string no_skater = "the roster gives the solver no skater";
    const std::string nobody = "the roster gives the solver no skater and no goalie";
    const std::string lacking = "the evidence holds no play, no tracked box or no look";
    const auto decoders = [](const ShiftList& list) {
      std::vector<std::string> said;
      for (const std::string& warning : list.warnings)
        if (warning.rfind("of the solver's three decoders", 0) == 0)
          said.push_back(warning);
      return said;
    };
    struct Typed {
      const char* game;
      const char* home;
      const char* away;
      std::string sentence;
    };
    // The third roster is of ten minutes in which every number shows again and again: a typed side without
    // a skater tells nothing of the sweaters, so the side nobody typed gets no number, and nobody is solved.
    for (const Typed& typed : std::vector<Typed>{
             {"same_twice", "g30", "g40", paths_alone + no_skater},
             {"same_twice", "g30", "", paths_alone + no_skater},
             {"number_the_roster_lacks", "g30", "", paths_alone + no_skater},
             {"same_twice", "u1,x21,g30", "u2", paths_alone + no_skater},
             {"same_twice", "u1", "", none + nobody},
             {"same_twice", "x17,x18", "", none + nobody},
             {"number_the_roster_lacks", "u1", "x31", none + nobody}}) {
      const std::string what =
          std::string(typed.game) + " with home typed as " + typed.home + " and away as [" + typed.away + "]";
      const Evidence evidence = Scanned(typed.game);
      const SolveResult result =
          Take(SolveToList(evidence, RosterOf(typed.home, typed.away), baseline, model, Request()), what);
      Expect(
          result.skaters == 0 && result.shifts == 0 && result.candidates == 0 && !evidence.looks.empty() &&
              !evidence.tracks10.empty() && result.list.play && !result.list.play->empty() &&
              result.list.play->size() == evidence.play.size(),
          what + ": no skater is solved, on evidence with looks and tracks whose play the list states");
      Expect(
          decoders(result.list) == std::vector<std::string>({typed.sentence}),
          what + ": the list says which decoders had a say, and why: " +
              (decoders(result.list).empty() ? std::string("nothing") : decoders(result.list)[0]));
      Expect(ValidateShiftList(result.list).ok(), what + ": a list: " + ValidateShiftList(result.list).ToString());
    }
    // Both at once: no skater, and an evidence without play, or without an instant.
    const SolveResult still =
        Take(SolveToList(Scanned("no_play"), RosterOf("g30", "g40"), baseline, model, Request()), "goalies, no play");
    Expect(
        decoders(still.list) == std::vector<std::string>({none + no_skater + ", and " + lacking}),
        "Two goalies and no play: no decoder had a say, for both reasons");
    Evidence empty = Scanned("same_twice");
    empty.instants.clear();
    empty.looks.clear();
    empty.reads.clear();
    empty.tracks10.clear();
    empty.play.clear();
    empty.periods.clear();
    const SolveResult bare =
        Take(SolveToList(empty, RosterOf("u1", "u2"), baseline, model, Request()), "nobody to solve, no instant");
    Expect(
        decoders(bare.list) == std::vector<std::string>({none + nobody + ", and " + lacking}),
        "Nobody the solver is given and no instant: no decoder had a say, for both reasons");
    // The longest the sentence gets is a warning a list takes, and it names no command and no option.
    const std::string longest = none + nobody + ", and " + lacking;
    Expect(
        longest.size() <= 256 && longest.find('`') == std::string::npos && longest.find("--") == std::string::npos,
        "The sentence at its longest: " + std::to_string(longest.size()) + " characters");
  }
  // What a scan noted of its run.
  {
    Evidence evidence = Scanned("same_twice");
    evidence.meta["allowed.drawn_picture"] = "1";
    evidence.meta["play.rate_unfitted"] = "1";
    evidence.meta["detector.bf16"] = "1";
    evidence.meta["scanner.version"] = "by hand 2.1";
    evidence.meta["run.frame_period_ns"] = "33366666";
    evidence.meta.erase("first_chapter.left");
    evidence.meta.erase("source_start.GX010001.MP4");
    evidence.meta.erase("source_start.GX010002.MP4");
    evidence.meta.erase("offset.left_ns");
    evidence.meta.erase("archive.width");
    const SolveResult result =
        Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "same_twice with notes");
    const ShiftList& list = result.list;
    Expect(
        list.warnings ==
            std::vector<std::string>(
                {"the run drew into its own picture and was scanned on a person's word: a number that was drawn may "
                 "have been read",
                 "the run's frame rate is one the play model was not fitted on: the play and the periods are less "
                 "sure",
                 "the run's detector was a BF16 engine, which boxes some bodies twice: the solver was measured to "
                 "score lower on such a run"}),
        "The list says a drawn picture was allowed, a frame rate the play model does not know and a detector that "
        "boxes bodies twice, and nothing else");
    Expect(
        list.source.generator && !list.source.generator->scanner, "A scanner's version of another form has no number");
    Expect(list.clock.frame_rate == std::pair<int64_t, int64_t>(30000, 1001), "29.97 frames a second");
    Expect(
        list.clock.first_chapters.empty() && !list.clock.input_start_times && !list.clock.left_offset_ns &&
            list.clock.right_offset_ns == 0,
        "What the evidence does not state of the clock, the list does not");
    bool looks = false;
    for (const Player& player : list.players)
      for (const Shift& shift : player.shifts)
        looks = looks || shift.best_look.has_value();
    Expect(!looks && result.shifts == 30, "Without the picture's size no shift has a look");
    Expect(
        list.source.archive && !list.source.archive->width && list.source.archive->height == 500,
        "And the archive's record lacks it");
    for (const auto& [period, rate] : std::vector<std::pair<const char*, std::optional<std::pair<int64_t, int64_t>>>>{
             {"16666666", std::pair<int64_t, int64_t>(60, 1)},
             {"20000000", std::pair<int64_t, int64_t>(50, 1)},
             {"16683333", std::pair<int64_t, int64_t>(60000, 1001)},
             {"12345678", std::pair<int64_t, int64_t>(1000000, 12346)},
             {"0", std::nullopt},
             {"-5", std::nullopt},
             {"2000000000000", std::nullopt}}) {
      evidence.meta["run.frame_period_ns"] = period;
      Expect(
          Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "a frame period")
                  .list.clock.frame_rate == rate,
          std::string("The frame rate of a period of ") + period + " ns");
    }
    for (const auto& [version, number] : std::vector<std::pair<const char*, std::optional<int64_t>>>{
             {"scan-1", 1},
             {"scan-12", 12},
             {"scan-", std::nullopt},
             {"scan-1x", std::nullopt},
             {"scan", std::nullopt},
             {"scan-1234567890", std::nullopt},
             {"scan-007", 7}}) {
      evidence.meta["scanner.version"] = version;
      Expect(
          Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "a scanner")
                  .list.source.generator->scanner == number,
          std::string("The scanner's number of ") + version);
    }
  }
}

void ASideNobodyTyped() {
  // Away's numbers from the evidence, home's known.
  {
    const Evidence evidence = Scanned("number_the_roster_lacks");
    const std::vector<int> home = {11, 12, 13, 14, 15, 16, 17, 18, 19, 21};
    const SolverSuggestion suggestion = Take(
        SuggestRoster(GameOf("number_the_roster_lacks").view, baseline.front, baseline.suggest, &home),
        "the suggestion");
    const SolveResult result =
        Take(SolveToList(evidence, RosterOf(kHome, ""), baseline, model, Request()), "a side nobody typed");
    Expect(result.suggested_side == "away" && result.suggested.size() == 10, "Away's ten numbers are the suggestion's");
    Expect(
        SuggestedSideText(result.suggested) == SuggestedSideText(suggestion.sides[1]),
        "The side that is not the known one");
    Expect(SuggestedSideText(result.suggested) == "31,32,33,34,35,36,37,38,39,41", "Which are the numbers away wears");
    std::vector<std::string> away;
    for (const Player& player : result.list.players)
      if (player.side == "away")
        away.push_back(player.number);
    Expect(
        away == std::vector<std::string>({"31", "32", "33", "34", "35", "36", "37", "38", "39", "41"}),
        "They are the list's players of away, by rising number");
    Expect(
        Warns(
            result.list,
            "the roster lists no player of away: its 10 numbers are what the evidence shows on the other "
            "sweaters, a goalie's among them as a skater's. A solve with away on the roster takes the roster's "
            "numbers instead"),
        "The list says where away's numbers come from");
    Expect(result.list.warnings.size() == 1 && result.shifts >= 70, "And is a list like any other");
    Expect(ValidateShiftList(result.list).ok(), "A list");
    // The roster's hash is of the roster as it was typed, with nobody of away.
    Expect(
        result.list.source.generator->roster_sha256 == RosterSha256(RosterOf(kHome, "")),
        "The roster's hash is of what was typed");
    // The other way round: home's numbers from the evidence.
    const SolveResult other =
        Take(SolveToList(evidence, RosterOf("", kAway), baseline, model, Request()), "home not typed");
    Expect(
        other.suggested_side == "home" && SuggestedSideText(other.suggested) == "11,12,13,14,15,16,17,18,19,21",
        "Home's numbers from the evidence");
    Expect(Warns(other.list, "the roster lists no player of home: its 10 numbers are"), "And the list says so of home");
    Expect(PlayerOf(other.list, "home", "21") && PlayerOf(other.list, "away", "41"), "Both sides' players are listed");
    // One number: the sentence for one.
    SolverSettings one = baseline;
    one.suggest.min_sightings = 15;
    one.suggest.min_minutes = 1;
    const SolveResult few = Take(SolveToList(evidence, RosterOf(kHome, ""), one, model, Request()), "few numbers");
    if (few.suggested.size() == 1)
      Expect(
          Warns(few.list, "the roster lists no player of away: its 1 number is what the evidence shows"), "One number");
  }
  // A side nobody typed, and nothing to suggest for it.
  {
    const SolveResult result =
        Take(SolveToList(Scanned("same_twice"), RosterOf(kHome, ""), baseline, model, Request()), "nothing to suggest");
    Expect(result.suggested_side == "away" && result.suggested.empty(), "No number is suggested for away");
    Expect(
        Warns(
            result.list,
            "the roster lists no player of away, and the evidence shows no number often enough on the other "
            "sweaters to suggest one: away has no player, and a number both sides wear cannot be placed"),
        "The list says that away has no player");
    bool home_only = !result.list.players.empty();
    for (const Player& player : result.list.players)
      home_only = home_only && player.side == "home";
    Expect(home_only && result.list.away && result.list.away->matched_numbers == 0, "Only home's players are listed");
  }
  // The typed side wears the light sweaters, which stand second where nothing is known: its numbers are the
  // known ones all the same, and the other side gets the dark sweaters' numbers.
  {
    const Evidence evidence = Scanned("number_the_roster_lacks");
    const RosterSuggestion light = Take(SuggestGameRoster(evidence, RosterOf(kAway, ""), baseline), "home in light");
    Expect(
        light.first_is == "home" && SuggestedSideText(light.suggestion.sides[0]) == "31,32,33,34,35,36,37,38,39,41" &&
            SuggestedSideText(light.suggestion.sides[1]) == "11,12,13,14,15,16,17,18,19,21",
        "A typed home side in the light sweaters is the first side");
    const RosterSuggestion away = Take(SuggestGameRoster(evidence, RosterOf("", kHome), baseline), "away in dark");
    Expect(
        away.first_is == "away" && SuggestedSideText(away.suggestion.sides[0]) == "11,12,13,14,15,16,17,18,19,21",
        "A typed away side in the dark sweaters is the first side");
    const SolveResult solved =
        Take(SolveToList(evidence, RosterOf(kAway, ""), baseline, model, Request()), "home in light, away not typed");
    Expect(
        solved.suggested_side == "away" && SuggestedSideText(solved.suggested) == "11,12,13,14,15,16,17,18,19,21",
        "The side nobody typed gets the numbers of the sweaters the typed side does not wear");
    const SolveResult other =
        Take(SolveToList(evidence, RosterOf("", kHome), baseline, model, Request()), "away in dark, home not typed");
    Expect(
        other.suggested_side == "home" && SuggestedSideText(other.suggested) == "31,32,33,34,35,36,37,38,39,41",
        "Whichever side that is");
  }
  // One number to suggest: the sentence for one. Two bodies in dark sweaters and one in a light one.
  {
    Evidence evidence = BodiesEvidence({{11, 0.0F, 0.50F}, {12, 0.0F, 0.50F}, {21, 1.0F, 0.52F}});
    evidence.meta["game.id"] = "game-a";
    evidence.meta["run.id"] = kRunId;
    evidence.meta["database.name"] = "game-a_telemetry-3.db";
    evidence.meta["run.samples"] = "600";
    evidence.meta["origin.ns"] = "0";
    // The chests' colours: forty looks of the dark sweaters and twenty of the light one. The evidence's first
    // look, a dark one, has a chest of its own, which moves the dark side's mean by one in each of the three.
    for (EvidenceLook& look : evidence.looks) {
      const bool dark = look.track_id < 102;
      look.colour[4] = dark ? 200.0F : 20.0F;
      look.colour[5] = dark ? 100.0F : 30.0F;
      look.colour[6] = dark ? 50.0F : 40.0F;
    }
    evidence.looks[0].colour[4] = 240.0F;
    evidence.looks[0].colour[5] = 140.0F;
    evidence.looks[0].colour[6] = 90.0F;
    const SolveResult one =
        Take(SolveToList(evidence, RosterOf("11,12", ""), baseline, model, Request()), "one number");
    Expect(
        one.list.home && one.list.home->sweater_rgb == std::array<int64_t, 3>({201, 101, 51}) && one.list.away &&
            one.list.away->sweater_rgb == std::array<int64_t, 3>({20, 30, 40}),
        "A side's colour is the mean of its own looks' chests, of forty looks and of twenty, the first look among "
        "them");
    Expect(one.suggested_side == "away" && SuggestedSideText(one.suggested) == "21", "One number is suggested");
    Expect(
        one.list.warnings.size() >= 1 &&
            one.list.warnings[0] ==
                "the roster lists no player of away: its 1 number is what the evidence shows on the other sweaters, "
                "a goalie's among them as a skater's. A solve with away on the roster takes the roster's numbers "
                "instead",
        "The list says so of one number");
    Expect(PlayerOf(one.list, "away", "21") != nullptr && one.shifts == 0, "He is listed; nothing tracks him here");
    Expect(
        WarnsWhole(
            one.list,
            "of the solver's three decoders only these had a say: lineup, presence: the evidence holds no play, no "
            "tracked box or no look"),
        "And the list says which decoders had a say without tracks and play");
    // The run has no origin of its own to begin before: a list of this evidence is one a reader takes.
    Expect(ValidateShiftList(one.list).ok() && !one.list.source.archive, "A list without an archive's record");
  }
  // A typed side whose numbers do not say which sweaters are its. The sweaters that show more of the typed
  // side's numbers again and again are taken for its own; where neither colour does, a number on either may
  // be a team-mate's of the typed players, so the side nobody typed gets none, and the list says why. Once
  // with a typed player of each team, 17 in the dark sweaters and 37 in the light ones, whose number is read
  // in the run's first two minutes alone, which is too seldom for it to be suggested. The dark sweaters
  // stand first where nothing is known: taken for the typed side's, they would give 37's own team-mates to
  // the other side.
  {
    const auto untold = [](const std::string& typed, const std::string& open) {
      return "the roster lists no player of " + open + ", and the evidence does not say which sweaters are " + typed +
          "'s: as many of " + typed + "'s skaters' numbers show again and again on the one colour as on the other. " +
          open + " has no player, and a number both sides wear cannot be placed";
    };
    const auto only = [](const ShiftList& list, const std::string& side, const std::string& number) {
      return list.players.size() == 1 && list.players[0].side == side && list.players[0].number == number;
    };
    for (const int number : {17, 37}) {
      const std::string text = std::to_string(number);
      Evidence evidence = Scanned("number_the_roster_lacks");
      std::vector<EvidenceRead> early;
      for (const EvidenceRead& read : evidence.reads)
        if (read.text != text || evidence.instants[static_cast<size_t>(read.k)].pts_ns < 120'000'000'000)
          early.push_back(read);
      const size_t taken_out = evidence.reads.size() - early.size();
      evidence.reads = early;
      const RosterSuggestion said = Take(SuggestGameRoster(evidence, RosterOf(text, ""), baseline), text + " typed");
      const auto holds = [&](size_t side) {
        for (const SolverSuggestedNumber& row : said.suggestion.sides[side])
          if (row.number == number)
            return true;
        return false;
      };
      Expect(
          taken_out > 20 && said.suggestion.found &&
              said.suggestion.sides[0].size() + said.suggestion.sides[1].size() == 19 && !holds(0) && !holds(1),
          text + ": read in two minutes alone, it is suggested for neither side, and every other number is");
      Expect(
          SuggestedSideText(said.suggestion.sides[0]).rfind("11,12,13", 0) == 0,
          text + ": the dark sweaters stand first: " + SuggestedSideText(said.suggestion.sides[0]));
      Expect(
          said.first_is.empty() && !said.suggestion.known_first,
          text + ": a typed number that neither side holds does not say which side is the typed one");
      const SolveResult solved =
          Take(SolveToList(evidence, RosterOf(text, ""), baseline, model, Request()), text + " typed as home");
      Expect(
          solved.suggested_side == "away" && solved.suggested.empty() && solved.colours_untold,
          text + ": no number is taken for the side nobody typed: " + SuggestedSideText(solved.suggested));
      Expect(
          !solved.list.warnings.empty() && solved.list.warnings[0] == untold("home", "away"),
          text + ": the list says that nothing told which sweaters are home's: " +
              (solved.list.warnings.empty() ? std::string() : solved.list.warnings[0]));
      Expect(
          only(solved.list, "home", text) && ValidateShiftList(solved.list).ok(),
          text + ": the typed player alone is listed: " + ValidateShiftList(solved.list).ToString());
      const SolveResult other =
          Take(SolveToList(evidence, RosterOf("", text), baseline, model, Request()), text + " typed as away");
      Expect(
          other.suggested_side == "home" && other.suggested.empty() && other.colours_untold &&
              !other.list.warnings.empty() && other.list.warnings[0] == untold("away", "home") &&
              only(other.list, "away", text) && ValidateShiftList(other.list).ok(),
          text + ": and so where he is typed as away");
    }
    // A typed side with a number of each team, both suggested: each colour shows one of them, which says
    // as little. A third number, of the dark team, tells: the light sweaters are the other side's.
    const Evidence evidence = Scanned("number_the_roster_lacks");
    const SolveResult level =
        Take(SolveToList(evidence, RosterOf("17,37", ""), baseline, model, Request()), "one number of each team");
    Expect(
        level.suggested.empty() && level.colours_untold && !level.list.warnings.empty() &&
            level.list.warnings[0] == untold("home", "away"),
        "A typed side that holds one number of each colour does not say which sweaters are its");
    Expect(
        Take(SuggestGameRoster(evidence, RosterOf("17,37", ""), baseline), "one number of each team").first_is.empty(),
        "And a suggestion names no side for it");
    const SolveResult told =
        Take(SolveToList(evidence, RosterOf("16,17,37", ""), baseline, model, Request()), "two numbers to one");
    Expect(
        !told.colours_untold && SuggestedSideText(told.suggested) == "31,32,33,34,35,36,37,38,39,41",
        "Two typed numbers on one colour and one on the other: the other colour's numbers are the other side's: " +
            SuggestedSideText(told.suggested));
    Expect(
        Take(SuggestGameRoster(evidence, RosterOf("16,17,37", ""), baseline), "two numbers to one").first_is == "home",
        "And a suggestion names the typed side");
    // Nothing is untold where the evidence shows no number on either colour, and where both sides are typed.
    const SolveResult none =
        Take(SolveToList(Scanned("same_twice"), RosterOf(kHome, ""), baseline, model, Request()), "nothing to suggest");
    Expect(!none.colours_untold && none.suggested.empty(), "No number on either colour: nothing to tell");
    Expect(
        !Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "both typed").colours_untold,
        "Both sides typed: nothing to tell");
  }
  // What a suggestion cannot be made from: rows a table rules out, and an evidence the stock reader did not
  // read while the solver reads with another.
  {
    Evidence broken = Scanned("number_the_roster_lacks");
    broken.instants[3].k = 9;
    Expect(
        absl::IsInvalidArgument(SuggestGameRoster(broken, RosterOf(kHome, ""), baseline).status()),
        "A suggestion from rows a table rules out");
    Evidence unread = Scanned("second_reader");
    unread.meta.erase("reader.stock");
    std::vector<EvidenceRead> pinned;
    for (const EvidenceRead& read : unread.reads)
      if (read.reader != "stock")
        pinned.push_back(read);
    unread.reads = pinned;
    SolverSettings other = baseline;
    other.front.readers = {"pinned"};
    Expect(
        absl::IsFailedPrecondition(SuggestGameRoster(unread, RosterOf(kHome, ""), other).status()),
        "A suggestion from an evidence the stock reader did not read");
    Expect(
        absl::IsFailedPrecondition(SolveToList(unread, RosterOf(kHome, ""), other, model, Request()).status()),
        "And a solve of a side nobody typed from such an evidence");
    Expect(
        SolveToList(unread, RosterOf(kHome, kAway), other, model, Request()).ok(),
        "With both sides typed the same evidence is solved by the reader it has");
  }
  // SuggestGameRoster: which side is the listed one.
  {
    const Evidence evidence = Scanned("number_the_roster_lacks");
    const RosterSuggestion known = Take(SuggestGameRoster(evidence, RosterOf("", kAway), baseline), "away known");
    Expect(
        known.first_is == "away" && SuggestedSideText(known.suggestion.sides[0]) == "31,32,33,34,35,36,37,38,39,41",
        "The first side is the typed one, away");
    Expect(SuggestedSideText(known.suggestion.sides[1]) == "11,12,13,14,15,16,17,18,19,21", "And the second the other");
    const RosterSuggestion home = Take(SuggestGameRoster(evidence, RosterOf(kHome, ""), baseline), "home known");
    Expect(
        home.first_is == "home" && SuggestedSideText(home.suggestion.sides[1]) == "31,32,33,34,35,36,37,38,39,41",
        "With home typed the first side is home");
    const RosterSuggestion none = Take(SuggestGameRoster(evidence, Roster(), baseline), "no roster");
    Expect(
        none.first_is.empty() && none.suggestion.found && none.suggestion.sides[0].size() == 10,
        "Without a roster nothing says which side is which");
    const RosterSuggestion both = Take(SuggestGameRoster(evidence, RosterOf(kHome, kAway), baseline), "both typed");
    Expect(both.first_is.empty() && both.suggestion.sides[1].size() == 10, "Nor with both sides typed");
    Expect(
        !SuggestGameRoster(evidence, RosterOf("7,07", ""), baseline).ok(),
        "A roster the solver cannot take is refused here too");
    Expect(
        SuggestedSideText({{21, 5, 4}, {7, 9, 6}, {13, 5, 5}}) == "7,13,21" && SuggestedSideText({}).empty(),
        "A side as a person types it");
  }
}

void WhatASolveRefuses() {
  const Roster roster = RosterOf(kHome, kAway);
  // Nobody listed.
  Expect(
      Refuses(
          SolveToList(Scanned("same_twice"), Roster(), baseline, model, Request()).status(),
          absl::StatusCode::kNotFound,
          "The roster lists no player of either side: `hstream-shifts roster GAME --set SIDE=LIST` types a side, and "
          "`roster GAME --suggest` prints the numbers the evidence shows"),
      "A roster without a player");
  Expect(
      absl::IsInvalidArgument(
          SolveToList(Scanned("same_twice"), RosterOf("7,07", kAway), baseline, model, Request()).status()),
      "A roster with one number twice");
  // What a list must state of its run.
  for (const char* key : {"game.id", "run.id", "database.name", "run.samples"}) {
    Evidence evidence = Scanned("same_twice");
    evidence.meta.erase(key);
    Expect(
        Refuses(
            SolveToList(evidence, roster, baseline, model, Request()).status(),
            absl::StatusCode::kInvalidArgument,
            std::string("The evidence does not state its ") + key),
        std::string("An evidence without ") + key);
  }
  // And what it states has to be what a list can state: evidence a scan made of a game whose id, or whose
  // files' names, are no text is refused before anything is solved, in the words a scan of it is refused in.
  for (const auto& [key, value, rule] : std::vector<std::array<std::string, 3>>{
           {"game.id", "game-\xe9", "game_id must be UTF-8"},
           {"archive.name", "game-\xe9-program_4k_output-with-audio-3.mp4", "source.archive.name must be UTF-8"},
           {"database.name", "game-\xe9_telemetry-3.db", "source.database must be UTF-8"},
           {"first_chapter.left", "GX\xc3.MP4", "clock.first_chapters[0] must be UTF-8"}}) {
    Evidence evidence = Scanned("same_twice");
    evidence.meta["first_chapter.left"] = "GX010001.MP4";
    evidence.meta["first_chapter.right"] = "GX010002.MP4";
    Expect(SolveToList(evidence, roster, baseline, model, Request()).ok(), "Chapters a list can state: " + key);
    evidence.meta[key] = value;
    int steps = 0;
    const auto refused =
        SolveToList(evidence, roster, baseline, model, Request(), [] { return false; }, [&](int, int) { ++steps; });
    Expect(
        Refuses(refused.status(), absl::StatusCode::kInvalidArgument, "a shift list cannot state this run: " + rule) &&
            steps == 0,
        "An evidence whose " + key + " no list can state: " + refused.status().ToString());
  }
  // No sentence a solve stores in a list names a command or an option: a list is to be shown where nobody
  // types, in a window and on a page. Five of the sentences are in this list and are looked through here: a
  // side nobody typed without a number, the colours, a sweater without a number, a drawn picture and the two
  // game times. Each of the others is compared whole where its case stands: the numbers a side nobody typed
  // was solved with and the colours that told nothing of it (ASideNobodyTyped), the decoders that had a say
  // and the scan's other two notes (TheListsOfOtherGames).
  {
    Evidence between = Scanned("same_twice");
    between.meta["allowed.drawn_picture"] = "1";
    SolveRequest window = Request();
    window.from_ms = 300000;
    const SolveResult warned = Take(
        SolveToList(between, RosterOf("11,12,13,14,15,16,17,18,19,21,u1", ""), baseline, model, window),
        "a list with many warnings");
    Expect(
        warned.list.warnings.size() == 5,
        "A list with five warnings: it has " + std::to_string(warned.list.warnings.size()));
    for (const std::string& warning : warned.list.warnings)
      Expect(
          warning.find('`') == std::string::npos && warning.find("--") == std::string::npos &&
              warning.find("hstream-shifts") == std::string::npos,
          "A warning names no command and no option: " + warning);
  }
  // The origin: the evidence's, or a person's word.
  {
    Evidence evidence = Scanned("same_twice");
    evidence.meta.erase("origin.ns");
    evidence.meta.erase("origin.source");
    Expect(
        absl::IsFailedPrecondition(SolveToList(evidence, roster, baseline, model, Request()).status()),
        "An evidence without an origin and no word for one");
    SolveRequest request = Request();
    request.origin_ns = 60'000'000'000;
    const SolveResult result = Take(SolveToList(evidence, roster, baseline, model, request), "a person's origin");
    Expect(
        result.list.clock.origin_ns == 60'000'000'000 && result.list.clock.origin_source == "person" &&
            result.list.source.archive->start_time_ms == 60000,
        "A person's word for the origin is the list's, and says whose it is");
    Expect(result.list.play && (*result.list.play)[0].start_ms == 60000 + 10000 - 250, "And the times count from it");
    request.origin_ns = 1;
    Expect(
        absl::IsFailedPrecondition(SolveToList(Scanned("same_twice"), roster, baseline, model, request).status()),
        "A word that is not the evidence's origin");
  }
  // A stop.
  {
    int asked = 0;
    const auto status =
        SolveToList(Scanned("same_twice"), roster, baseline, model, Request(), [&] { return ++asked > 0; }).status();
    Expect(Refuses(status, absl::StatusCode::kCancelled, "The solve was stopped"), "A solve that is stopped");
    Expect(asked >= 1, "The solve asked whether to stop");
  }
  // A stop at the solve's last question, which comes after the three decoders and before the vote.
  {
    const Evidence evidence = Scanned("same_twice");
    int questions = 0;
    Take(
        SolveToList(
            evidence,
            roster,
            baseline,
            model,
            Request(),
            [&] {
              ++questions;
              return false;
            }),
        "a solve that is asked and never stopped");
    Expect(questions > 10, "The solve asks again and again whether to stop");
    int asked = 0;
    std::vector<int> told;
    const auto status = SolveToList(
                            evidence,
                            roster,
                            baseline,
                            model,
                            Request(),
                            [&] { return ++asked == questions; },
                            [&](int done, int) { told.push_back(done); })
                            .status();
    Expect(absl::IsCancelled(status) && asked == questions, "A stop at the last question stops the solve");
    Expect(told == std::vector<int>({0, 1, 2, 3}), "Stopped before the vote, it does not say that it is through");
  }
  // A model a decoder cannot run with: the decoder's refusal is the solve's.
  {
    SolverModel no_rate = model;
    no_rate.presence.rate_init[0][0][0] = 0.0;
    Expect(
        Refuses(
            SolveToList(Scanned("same_twice"), roster, baseline, no_rate, Request()).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with the model's presence.rate_init.two.1,0: a rate has to be above 0"),
        "A model whose rate decoder P cannot run with");
    SolverModel no_table = model;
    no_table.lineup.stop_leave_by_age.clear();
    Expect(
        Refuses(
            SolveToList(Scanned("same_twice"), roster, baseline, no_table, Request()).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder L cannot run with the model's table stop_leave_by_age: it has no knot"),
        "A model whose table decoder L cannot run with");
  }
  // A reader the evidence does not know.
  {
    SolverSettings settings = baseline;
    settings.front.readers = {"other"};
    Expect(
        absl::IsFailedPrecondition(SolveToList(Scanned("same_twice"), roster, settings, model, Request()).status()),
        "A reader in use that the evidence does not know");
  }
  // Evidence whose rows a table rules out.
  {
    Evidence evidence = Scanned("same_twice");
    evidence.instants[3].k = 9;
    Expect(
        absl::IsInvalidArgument(SolveToList(evidence, roster, baseline, model, Request()).status()),
        "An instant out of its number");
  }
}

void BetweenTwoGameTimes() {
  const Evidence evidence = Scanned("two_lines");
  const Roster roster = RosterOf(kHome, kAway);
  SolveRequest request = Request();
  // From 100 s to 180.5 s after the run's origin: the run's seconds 100.25 to 180.75, each in a stretch of
  // play. The grid's second 180 is half inside: a shift that holds it is cut at the game time.
  request.from_ms = 300000 + 100000;
  request.to_ms = 300000 + 180500;
  const SolveResult result = Take(SolveToList(evidence, roster, baseline, model, request), "between two game times");
  const ShiftList& list = result.list;
  Expect(ValidateShiftList(list).ok(), "Between two game times: a list");
  // A decoder lets a stay begin in the stoppage before the first play it sees, and the grid has a second
  // after the last instant: the list cuts both to the two game times.
  bool inside = result.shifts > 10;
  int64_t at_the_start = 0, at_the_end = 0;
  for (const Player& player : list.players) {
    for (const Shift& shift : player.shifts) {
      inside = inside && shift.start_ms >= 400000 && shift.end_ms <= 480500 && shift.end_ms > shift.start_ms;
      at_the_start += shift.start_ms == 400000;
      at_the_end += shift.end_ms == 480500;
      if (shift.best_look)
        inside = inside && shift.best_look->time_ms >= shift.start_ms && shift.best_look->time_ms < shift.end_ms;
    }
    for (const Candidate& candidate : player.candidates)
      inside = inside && candidate.start_ms >= 400000 && candidate.end_ms <= 480500;
  }
  Expect(inside, "Every shift lies between the two game times");
  Expect(
      at_the_start >= 5 && at_the_end >= 5,
      "Shifts that reach the two game times are cut there: " + std::to_string(at_the_start) + " and " +
          std::to_string(at_the_end));
  Expect(
      list.play && list.play->size() == 2 && (*list.play)[0].start_ms == 400000 &&
          (*list.play)[0].end_ms == 300000 + 130000 - 250 && (*list.play)[1].start_ms == 300000 + 150000 - 250 &&
          (*list.play)[1].end_ms == 480500,
      "The play is cut to the two game times");
  Expect(
      list.periods.size() == 1 && list.periods[0].start_ms == 400000 && list.periods[0].end_ms == 480500,
      "And the period");
  Expect(
      Warns(list, "solved between two game times a person gave: what the evidence holds outside them was left out"),
      "The list says so");
  Expect(
      list.source.evidence->looks == static_cast<int64_t>(evidence.looks.size()),
      "The evidence's record is of the whole file");
  const SolveResult whole = Take(SolveToList(evidence, roster, baseline, model, Request()), "the whole");
  Expect(result.shifts < whole.shifts && result.seconds < whole.seconds, "Fewer shifts than the whole game's");
  // One bound alone.
  request.to_ms.reset();
  const SolveResult from = Take(SolveToList(evidence, roster, baseline, model, request), "from a game time on");
  Expect(from.list.play && from.list.play->size() == 4 && from.shifts > result.shifts, "From a game time on");
  request.from_ms.reset();
  request.to_ms = 300000 + 200000;
  const SolveResult to = Take(SolveToList(evidence, roster, baseline, model, request), "up to a game time");
  Expect(to.list.play && to.list.play->size() == 3 && (*to.list.play)[0].start_ms == 309750, "Up to a game time");
  request.from_ms = 500000;
  request.to_ms = 500000;
  Expect(
      Refuses(
          SolveToList(evidence, roster, baseline, model, request).status(),
          absl::StatusCode::kInvalidArgument,
          "The game time a solve ends at is not after the one it begins at"),
      "An end that is not after its start");
  // Two game times with nothing of the run between them: refused with where the run lies, which is from
  // five minutes of the game on.
  request.from_ms = 2 * 3600 * 1000;
  request.to_ms = 3 * 3600 * 1000;
  const std::string nothing =
      "The evidence holds nothing between the two game times: its run lies from 00:05:00.000 to 00:10:44.500 of the "
      "game";
  const absl::Status after = SolveToList(evidence, roster, baseline, model, request).status();
  Expect(
      Refuses(after, absl::StatusCode::kInvalidArgument, nothing),
      "Two game times after the run: " + std::string(after.message()));
  request.from_ms = 0;
  request.to_ms = 299000;
  const absl::Status before = SolveToList(evidence, roster, baseline, model, request).status();
  Expect(
      Refuses(before, absl::StatusCode::kInvalidArgument, nothing),
      "Two game times before the run: " + std::string(before.message()));
  // A period that lies outside the two game times is not in the list, and one they cut is cut. Two periods
  // here: the first two stretches of play, and the rest.
  {
    Evidence halves = evidence;
    Expect(halves.play.size() >= 4, "The game has four stretches of play");
    if (halves.play.size() >= 4) {
      const auto game_ms = [](int64_t run_ns) { return 300000 + run_ns / 1000000 - 250; };
      halves.periods = {
          {1, halves.play[0].start_ns, halves.play[1].end_ns}, {2, halves.play[2].start_ns, halves.play.back().end_ns}};
      SolveRequest first = Request();
      first.to_ms = game_ms(halves.play[1].end_ns) + 1000;
      const ShiftList early = Take(SolveToList(halves, roster, baseline, model, first), "the first period").list;
      Expect(
          early.periods.size() == 1 && early.periods[0].number == 1 &&
              early.periods[0].end_ms == game_ms(halves.play[1].end_ns) && ValidateShiftList(early).ok(),
          "Up to a game time between two periods: the first period, whole");
      SolveRequest second = Request();
      second.from_ms = game_ms(halves.play[2].start_ns) + 2000;
      const ShiftList late = Take(SolveToList(halves, roster, baseline, model, second), "the second period").list;
      Expect(
          late.periods.size() == 1 && late.periods[0].number == 2 && late.periods[0].start_ms == *second.from_ms &&
              late.periods[0].end_ms == game_ms(halves.play.back().end_ns) && ValidateShiftList(late).ok(),
          "From a game time inside the second period: that period, from the game time on");
      Expect(
          late.play && late.play->size() == halves.play.size() - 2 && (*late.play)[0].start_ms == *second.from_ms,
          "And the play from that game time on, its first stretch cut");
      // One game time alone is two game times to the list: it says so either way.
      const std::string said =
          "solved between two game times a person gave: what the evidence holds outside them was left out";
      Expect(
          early.warnings == std::vector<std::string>({said}) && late.warnings == std::vector<std::string>({said}),
          "A list solved up to a game time says so, and one solved from a game time on");
      // Up to the very game time at which the second period begins: nothing of that period and of its play
      // is left, and the list holds neither.
      SolveRequest touching = Request();
      touching.to_ms = game_ms(halves.play[2].start_ns);
      const ShiftList until =
          Take(SolveToList(halves, roster, baseline, model, touching), "up to a period's start").list;
      Expect(
          until.periods.size() == 1 && until.periods[0].number == 1 && until.play && until.play->size() == 2 &&
              ValidateShiftList(until).ok(),
          "Up to the game time a period begins at: nothing of that period, and nothing of its play");
    }
  }
  // One instant between them is a run to solve, however short.
  request.from_ms = 300000;
  request.to_ms = 300100;
  const auto instant = SolveToList(evidence, roster, baseline, model, request);
  Expect(instant.ok() && instant->shifts == 0, "Two game times that hold the run's first instant alone");

  // A run whose origin is a frame's time, as a launch states the time of its first pair: no bound of the
  // play is a whole millisecond of game time then, and the list states each to the nearest. A solve from a
  // whistle as the list states it, or up to a puck drop as the list states it, cuts a piece shorter than a
  // millisecond off the play beside it: the end of the stretch before a whistle where the origin lies above
  // its millisecond, the start of the stretch after a puck drop where it lies below. The piece has no
  // millisecond between its two ends and is in no list, and neither is the period it is all of. Two
  // periods, the first two stretches of play and the rest; the whistle ends the first, the puck drop
  // begins the second. The two origins are 10,250 and 10,270 frames of 1001/60000 s: a sixth of a
  // millisecond above a millisecond, and a sixth below one.
  //   The solver is not given the piece either. Each run has a twin: the same evidence at the whole
  // millisecond its game times round to, where the same game time cuts at the whistle, and at the puck
  // drop, itself, and leaves nothing. The whistle ends a period and the puck drop begins one, and no instant
  // and no tracked box lies within a millisecond of either, so with the piece out the two cuts hold the same
  // evidence: a solve of the run is the solve of its twin but for the origin the list states. Given the
  // piece, the decoders would take it for play and for a period, and place skaters by it.
  {
    const auto stretches = [](const std::vector<Span>& play, const std::vector<Span>& all, size_t first, size_t past) {
      bool same = play.size() == past - first;
      for (size_t i = 0; same && i < play.size(); ++i)
        same = play[i].start_ms == all[first + i].start_ms && play[i].end_ms == all[first + i].end_ms;
      return same;
    };
    const auto one_period = [](const std::vector<Period>& periods, const Period& period) {
      return periods.size() == 1 && periods[0].number == period.number && periods[0].start_ms == period.start_ms &&
          periods[0].end_ms == period.end_ms;
    };
    for (const int64_t origin : {int64_t{171'004'166'666}, int64_t{171'337'833'333}}) {
      const std::string what = "A run that begins at " + std::to_string(origin) + " ns of the game";
      Evidence framed = evidence;
      framed.meta["origin.ns"] = std::to_string(origin);
      framed.meta["origin.source"] = "launch.first-sample-time-ns";
      Expect(framed.play.size() >= 4, what + ": four stretches of play");
      if (framed.play.size() < 4)
        continue;
      framed.periods = {
          {1, framed.play[0].start_ns, framed.play[1].end_ns}, {2, framed.play[2].start_ns, framed.play.back().end_ns}};
      const ShiftList whole = Take(SolveToList(framed, roster, baseline, model, Request()), what).list;
      Expect(
          whole.play && whole.play->size() == framed.play.size() && whole.periods.size() == 2 &&
              ValidateShiftList(whole).ok(),
          what + ": the whole run's list");
      if (!whole.play || whole.play->size() != framed.play.size() || whole.periods.size() != 2)
        continue;
      const std::vector<Span>& stated = *whole.play;
      // No bound of the play is a whole millisecond: the first stretch's start is a sixth of one off.
      const SolveClock clock = Take(SolveClockOf(framed, std::nullopt), what + ": the clock");
      const int64_t off =
          clock.origin_ns + framed.play[0].start_ns - clock.first_sample_ns - stated[0].start_ms * 1000000;
      Expect(
          off == 166'666 || off == -166'667,
          what + ": a bound lies a sixth of a millisecond off: " + std::to_string(off));
      SolveRequest from = Request();
      from.from_ms = stated[1].end_ms;
      const ShiftList after = Take(SolveToList(framed, roster, baseline, model, from), what + ", from a whistle").list;
      Expect(
          ValidateShiftList(after).ok(),
          what + ": from a whistle as the list states it, a list: " + ValidateShiftList(after).ToString());
      Expect(
          after.play && stretches(*after.play, stated, 2, stated.size()) && one_period(after.periods, whole.periods[1]),
          what + ": from the whistle that ends the first period on, the play after it and the second period");
      SolveRequest to = Request();
      to.to_ms = stated[2].start_ms;
      const ShiftList before =
          Take(SolveToList(framed, roster, baseline, model, to), what + ", up to a puck drop").list;
      Expect(
          ValidateShiftList(before).ok(),
          what + ": up to a puck drop as the list states it, a list: " + ValidateShiftList(before).ToString());
      Expect(
          before.play && stretches(*before.play, stated, 0, 2) && one_period(before.periods, whole.periods[0]),
          what + ": up to the puck drop that begins the second period, the play before it and the first period");
      const int64_t shifts = ShiftsOf(after) + ShiftsOf(before);
      Expect(shifts > 20, what + ": and the shifts of both parts: " + std::to_string(shifts));
      // What each cut holds of the stretch on the other side of its game time, on the run's clock: a sixth
      // of a millisecond of the stretch the whistle ends where the origin lies above its millisecond, and of
      // the stretch the puck drop begins where it lies below. The other cut of each run ends short of its
      // stretch by as much.
      const auto run_ns = [&clock](int64_t game_ms) {
        return game_ms * 1000000 - clock.origin_ns + clock.first_sample_ns;
      };
      const int64_t before_the_whistle = framed.play[1].end_ns - run_ns(*from.from_ms);
      const int64_t after_the_drop = run_ns(*to.to_ms) - framed.play[2].start_ns;
      Expect(
          (before_the_whistle == 166'666 && after_the_drop == -166'666) ||
              (before_the_whistle == -166'667 && after_the_drop == 166'667),
          what + ": one of its two cuts holds a sixth of a millisecond of the play beyond its game time: " +
              std::to_string(before_the_whistle) + " ns before the whistle, " + std::to_string(after_the_drop) +
              " ns after the puck drop");
      // The twin, and the same three solves of it.
      Evidence twin = framed;
      twin.meta["origin.ns"] = std::to_string((origin + 500'000) / 1'000'000 * 1'000'000);
      const ShiftList whole_twin =
          Take(SolveToList(twin, roster, baseline, model, Request()), what + ": its twin").list;
      Expect(
          whole_twin.clock.origin_ns.value_or(1) % 1'000'000 == 0 &&
              whole_twin.clock.origin_ns != whole.clock.origin_ns &&
              TextAtTheOriginOf(whole_twin, whole) == Take(PrintShiftList(whole), what + ": the list's text"),
          what + ": its twin at a whole millisecond is the same list but for the origin");
      const ShiftList after_twin =
          Take(SolveToList(twin, roster, baseline, model, from), what + ": its twin, from the whistle").list;
      Expect(
          TextAtTheOriginOf(after_twin, after) == Take(PrintShiftList(after), what + ": the list's text"),
          what + ": from the whistle on, the solve of its twin: " + std::to_string(ShiftsOf(after)) + " shifts, and " +
              std::to_string(ShiftsOf(after_twin)) + " of the twin");
      const ShiftList before_twin =
          Take(SolveToList(twin, roster, baseline, model, to), what + ": its twin, up to the puck drop").list;
      Expect(
          TextAtTheOriginOf(before_twin, before) == Take(PrintShiftList(before), what + ": the list's text"),
          what + ": up to the puck drop, the solve of its twin: " + std::to_string(ShiftsOf(before)) + " shifts, and " +
              std::to_string(ShiftsOf(before_twin)) + " of the twin");
    }
    // A period that goes on beyond the game time is cut there, and the piece is then play inside a period.
    // Given it, decoder L would take it for a stretch of that period and walk the stoppage before it as one
    // that ends with a faceoff. One period over all the play here, as the made-up game has it, at the origin
    // a sixth of a millisecond below a millisecond: a solve up to a puck drop as the list states it cuts the
    // period a sixth of a millisecond after that puck drop on the run's clock and leaves as much of the
    // stretch the puck drop begins, and the twin's cut lies at the puck drop itself. Nothing of the evidence
    // lies after either cut, where decoder P counts a period's last seconds, and the period holds the same
    // stretches of play on both, so with the piece out the solve of the run is the solve of its twin. Up to
    // each puck drop but the first.
    {
      const int64_t origin = 171'337'833'333;
      const std::string what = "A run of one period that begins at " + std::to_string(origin) + " ns of the game";
      Evidence framed = evidence;
      framed.meta["origin.ns"] = std::to_string(origin);
      framed.meta["origin.source"] = "launch.first-sample-time-ns";
      Evidence twin = framed;
      twin.meta["origin.ns"] = std::to_string((origin + 500'000) / 1'000'000 * 1'000'000);
      const ShiftList whole = Take(SolveToList(framed, roster, baseline, model, Request()), what).list;
      const bool one = framed.play.size() >= 4 && framed.periods.size() == 1 &&
          framed.periods[0].start_ns == framed.play.front().start_ns &&
          framed.periods[0].end_ns == framed.play.back().end_ns && whole.play &&
          whole.play->size() == framed.play.size() && whole.periods.size() == 1 && ValidateShiftList(whole).ok();
      Expect(one, what + ": one period over its four stretches of play or more, and the whole run's list");
      if (one) {
        const std::vector<Span>& stated = *whole.play;
        const SolveClock clock = Take(SolveClockOf(framed, std::nullopt), what + ": the clock");
        const SolveClock twin_clock = Take(SolveClockOf(twin, std::nullopt), what + ": its twin's clock");
        int64_t shifts = 0;
        for (size_t drop = 1; drop < stated.size(); ++drop) {
          const std::string at = what + ", up to puck drop " + std::to_string(drop + 1);
          SolveRequest to = Request();
          to.to_ms = stated[drop].start_ms;
          // What each cut holds of the stretch the puck drop begins, on the run's clock.
          const int64_t after_the_drop =
              *to.to_ms * 1000000 - clock.origin_ns + clock.first_sample_ns - framed.play[drop].start_ns;
          const int64_t after_the_twins =
              *to.to_ms * 1000000 - twin_clock.origin_ns + twin_clock.first_sample_ns - twin.play[drop].start_ns;
          Expect(
              after_the_drop == 166'667 && after_the_twins == 0,
              at + ": the cut holds a sixth of a millisecond of the play after it, and the twin's cut none: " +
                  std::to_string(after_the_drop) + " ns and " + std::to_string(after_the_twins) + " ns");
          const ShiftList before = Take(SolveToList(framed, roster, baseline, model, to), at).list;
          Expect(ValidateShiftList(before).ok(), at + ", a list: " + ValidateShiftList(before).ToString());
          Expect(
              before.play && stretches(*before.play, stated, 0, drop) &&
                  one_period(before.periods, Period{1, whole.periods[0].start_ms, *to.to_ms}),
              at + ": the play before it, and the period up to it");
          const ShiftList before_twin = Take(SolveToList(twin, roster, baseline, model, to), at + ": its twin").list;
          Expect(
              TextAtTheOriginOf(before_twin, before) == Take(PrintShiftList(before), at + ": the list's text"),
              at + ": the solve of its twin: " + std::to_string(ShiftsOf(before)) + " shifts, and " +
                  std::to_string(ShiftsOf(before_twin)) + " of the twin");
          shifts += ShiftsOf(before);
        }
        Expect(shifts > 40, what + ": and the shifts of its solves: " + std::to_string(shifts));
      }
    }
  }
}

// ---- The list's pieces at their edges, each worked out here apart from the solver.

// A run of a made-up game's evidence through the solver and to a list, both of the same evidence.
struct Whole {
  Evidence evidence;
  std::unique_ptr<SolverEvidence> view;
  SolverSolution solution;
  SolveResult result;
};
std::unique_ptr<Whole> WholeOf(Evidence evidence, const Roster& roster, const SolverSettings& settings) {
  auto whole = std::make_unique<Whole>();
  whole->evidence = std::move(evidence);
  whole->view = std::make_unique<SolverEvidence>(Take(MakeSolverEvidence(whole->evidence), "an evidence's view"));
  const SolverSides sides = Take(SolverSidesOf(roster), "a roster's sides");
  SolverRoster teams;
  teams.a = sides.home.team;
  teams.b = sides.away.team;
  whole->solution = Take(SolveShifts(*whole->view, teams, settings, model), "a solve");
  whole->result = Take(SolveToList(whole->evidence, roster, settings, model, Request()), "a list");
  return whole;
}

// A number of the list that lies in a range of whole numbers, as the list keeps a box.
int64_t Kept(double value, int64_t low, int64_t high) {
  if (std::isnan(value) || value < static_cast<double>(low))
    return low;
  if (value > static_cast<double>(high))
    return high;
  return std::llround(value);
}

// Every shift of the list shows the look it has to, or none: of the looks whose instants lie in the shift's
// seconds and that read the skater's number in his side's colour, by any reader in use, the one a reader is
// surest of, the first of those that are as sure; a look of an instant without a Program camera or without
// a sample is none. Says how many looks it held, and counts in `uneven` the shifts whose votes have more than
// three decimals before the list rounds them.
int64_t ExpectLooks(const std::string& what, const Whole& whole, int64_t* uneven = nullptr) {
  const SolverFront& front = whole.solution.paths.front;
  const SolverVote& vote = whole.solution.vote;
  const ShiftList& list = whole.result.list;
  const SolveClock clock = Take(SolveClockOf(whole.evidence, std::nullopt), what + ": the clock");
  int64_t held = 0;
  for (size_t i = 0; i < whole.solution.paths.skaters.size(); ++i) {
    const SolverSkater& skater = whole.solution.paths.skaters[i];
    const std::string who =
        what + ": " + (skater.team == SolverTeam::kA ? "home:" : "away:") + std::to_string(skater.number);
    const Player* player =
        PlayerOf(list, skater.team == SolverTeam::kA ? "home" : "away", std::to_string(skater.number));
    Expect(player != nullptr && player->shifts.size() == vote.shifts[i].size(), who + ": his shifts are in the list");
    if (player == nullptr || player->shifts.size() != vote.shifts[i].size())
      continue;
    for (size_t k = 0; k < player->shifts.size(); ++k) {
      const SolverVotedShift& voted = vote.shifts[i][k];
      const Shift& shift = player->shifts[k];
      Expect(
          shift.votes == RoundDecimals(voted.votes, 3) && shift.confidence == RoundDecimals(voted.confidence, 3) &&
              shift.posterior == RoundDecimals(voted.posterior, 3),
          who + ": the votes, the confidence and the posterior of shift " + std::to_string(k + 1) +
              " to three decimals");
      if (uneven && RoundDecimals(voted.votes, 4) != RoundDecimals(voted.votes, 3))
        ++*uneven;
      bool any = false;
      double surest = 0;
      size_t at = 0;
      for (size_t look = 0; look < whole.view->looks(); ++look) {
        const double second = std::floor(whole.view->look_t[look]);
        if (second < static_cast<double>(voted.start) || second >= static_cast<double>(voted.end))
          continue;
        if (front.fitted() && !(skater.team == SolverTeam::kA ? front.z[look] > 0 : front.z[look] < 0))
          continue;
        double confidence = -1;
        for (const SolverReads& reader : front.reads)
          if (reader.Counts(look) && reader.text[look] == SolverText::OfNumber(skater.number))
            confidence = std::max(confidence, reader.confidence[look]);
        const EvidenceInstant& instant = whole.evidence.instants[static_cast<size_t>(whole.evidence.looks[look].k)];
        const bool shown = std::isfinite(instant.camera_left) && std::isfinite(instant.camera_top) &&
            instant.camera_width > 0 && instant.camera_height > 0 && instant.sample_id >= 1;
        if (confidence < 0 || !shown)
          continue;
        if (!any || confidence > surest) {
          any = true;
          surest = confidence;
          at = look;
        }
      }
      Expect(shift.best_look.has_value() == any, who + ": whether shift " + std::to_string(k + 1) + " has a look");
      if (!shift.best_look || !any)
        continue;
      ++held;
      const EvidenceLook& seen = whole.evidence.looks[at];
      const EvidenceInstant& instant = whole.evidence.instants[static_cast<size_t>(seen.k)];
      const Look& look = *shift.best_look;
      Expect(
          look.confidence == surest && look.sample_id == instant.sample_id &&
              look.text == std::to_string(skater.number),
          who + ": the look of shift " + std::to_string(k + 1) + " is the surest read of his number in it");
      Expect(
          look.time_ms == std::min(std::max(clock.Ms(instant.pts_ns), shift.start_ms), shift.end_ms - 1),
          who + ": the look's game time, inside its shift");
      Expect(
          look.box ==
              std::array<int64_t, 4>(
                  {Kept(seen.left, -1000000, 1000000),
                   Kept(seen.top, -1000000, 1000000),
                   Kept(seen.width, 1, 1000000),
                   Kept(seen.height, 1, 1000000)}),
          who + ": the look's box on the canvas, in whole pixels and within a million");
      if (instant.angle_deg == 0) {
        const double sx = 2000.0 / instant.camera_width, sy = 500.0 / instant.camera_height;
        Expect(
            look.archive_box ==
                std::array<int64_t, 4>(
                    {Kept((seen.left - instant.camera_left) * sx, -1000000, 1000000),
                     Kept((seen.top - instant.camera_top) * sy, -1000000, 1000000),
                     Kept(seen.width * sx, 1, 1000000),
                     Kept(seen.height * sy, 1, 1000000)}),
            who + ": the look's box in the archive's picture");
      }
    }
  }
  return held;
}

// The colour a list states for each side: the mean chest colour of the looks the colour model puts on it.
void ExpectSweaters(const std::string& what, const Whole& whole) {
  const SolverFront& front = whole.solution.paths.front;
  const ShiftList& list = whole.result.list;
  for (const bool home : {true, false}) {
    const std::optional<TeamReport>& report = home ? list.home : list.away;
    std::array<double, 3> sum{};
    int64_t count = 0;
    for (size_t look = 0; look < whole.view->looks(); ++look)
      if (home ? front.z[look] > 0 : front.z[look] < 0) {
        ++count;
        for (size_t c = 0; c < 3; ++c)
          sum[c] += static_cast<double>(whole.evidence.looks[look].colour[4 + c]);
      }
    Expect(report.has_value(), what + ": a side's report");
    if (!report)
      continue;
    if (!front.fitted() || count == 0) {
      Expect(!report->sweater_rgb, what + ": no colour without a colour model");
      continue;
    }
    std::array<int64_t, 3> rgb{};
    for (size_t c = 0; c < 3; ++c)
      rgb[c] = Kept(sum[c] / static_cast<double>(count), 0, 255);
    Expect(
        report->sweater_rgb && *report->sweater_rgb == rgb,
        what + ": a side's colour is the mean chest colour of the looks on its side, from 0 to 255");
  }
}

void TheLooksAndTheColours() {
  const Roster roster = RosterOf(kHome, kAway);
  SolverSettings both = baseline;
  both.front.readers = {"pinned", "stock"};
  both.front.min_confidence.pinned = 0.8;
  both.front.min_confidence.stock = 0.65;
  // Every shift of whole games: one reader, a number both sides wear, two readers.
  int64_t held = 0, uneven = 0;
  for (const auto& [name, settings] : std::vector<std::pair<const char*, const SolverSettings*>>{
           {"two_lines", &baseline},
           {"number_on_both_teams", &baseline},
           {"near_colours", &baseline},
           {"no_colour_labels", &baseline},
           {"second_reader", &both},
           {"change_on_the_fly", &both}}) {
    const SolverCaseRun run = RunOf(name);
    const SolverRoster teams = SolverCaseRoster(run, GameOf(run.game).game);
    const auto text = [](const std::vector<int>& numbers) {
      std::string joined;
      for (const int number : numbers)
        joined += (joined.empty() ? "" : ",") + std::to_string(number);
      return joined;
    };
    const auto whole = WholeOf(Scanned(run.game), RosterOf(text(teams.a.skaters), text(teams.b.skaters)), *settings);
    held += ExpectLooks(name, *whole, &uneven);
    ExpectSweaters(name, *whole);
  }
  Expect(held > 150, "The looks of more than a hundred and fifty shifts were held");
  Expect(uneven > 0, "Shifts whose votes have more than three decimals were among them: " + std::to_string(uneven));

  // A Program camera that is not the whole canvas, and that pans and zooms from one instant to the next: a
  // look's box in the picture is where that instant's camera puts it.
  {
    Evidence evidence = Scanned("two_lines");
    for (EvidenceInstant& instant : evidence.instants) {
      instant.camera_left = 200 + static_cast<double>(instant.k % 7) * 35;
      instant.camera_top = 60 + static_cast<double>(instant.k % 3) * 20;
      instant.camera_width = 3000 + static_cast<double>(instant.k % 5) * 100;
      instant.camera_height = 750 + static_cast<double>(instant.k % 5) * 25;
    }
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    Expect(ExpectLooks("a camera that pans", *whole) == 50, "The looks under a camera that pans were held");
  }

  // An instant the picture cannot show a look of, each way it can be one: the surest look of a shift lies at
  // it, and the shift then shows another.
  const auto plain = WholeOf(Scanned("same_twice"), roster, baseline);
  const Player* first = PlayerOf(plain->result.list, "home", "11");
  Expect(first != nullptr && !first->shifts.empty() && first->shifts[0].best_look.has_value(), "A shift with a look");
  if (first == nullptr || first->shifts.empty() || !first->shifts[0].best_look)
    return;
  const int64_t sample = first->shifts[0].best_look->sample_id;
  size_t k = 0;
  while (k < plain->evidence.instants.size() && plain->evidence.instants[k].sample_id != sample)
    ++k;
  Expect(k < plain->evidence.instants.size(), "The look's instant");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const std::vector<std::pair<const char*, std::function<void(EvidenceInstant&)>>> hidden = {
      {"no camera's left edge", [nan](EvidenceInstant& instant) { instant.camera_left = nan; }},
      {"no camera's top edge", [nan](EvidenceInstant& instant) { instant.camera_top = nan; }},
      {"a camera without a width", [](EvidenceInstant& instant) { instant.camera_width = 0; }},
      {"a camera without a height", [](EvidenceInstant& instant) { instant.camera_height = 0; }},
      {"an instant without a sample", [](EvidenceInstant& instant) { instant.sample_id = 0; }}};
  for (const auto& [what, hide] : hidden) {
    Evidence evidence = Scanned("same_twice");
    hide(evidence.instants[k]);
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectLooks(what, *whole);
    const Player* player = PlayerOf(whole->result.list, "home", "11");
    Expect(
        player != nullptr && !player->shifts.empty() &&
            (!player->shifts[0].best_look || player->shifts[0].best_look->sample_id != sample),
        std::string(what) + ": the shift's look is not at that instant");
  }
  // And an instant the picture does show, at the edge of each of those rules: the run's first sample, and a
  // camera one pixel wide and one pixel high. The shift's look stays at it.
  const std::vector<std::pair<const char*, std::function<void(Evidence&)>>> kept = {
      // The run's first sample is this instant's alone: the evidence's first instant takes this one's.
      {"the run's first sample",
       [k, sample](Evidence& evidence) {
         if (k != 0)
           evidence.instants[0].sample_id = sample;
         evidence.instants[k].sample_id = 1;
       }},
      {"a camera one pixel wide", [k](Evidence& evidence) { evidence.instants[k].camera_width = 1; }},
      {"a camera one pixel high", [k](Evidence& evidence) { evidence.instants[k].camera_height = 1; }}};
  for (const auto& [what, keep] : kept) {
    Evidence evidence = Scanned("same_twice");
    keep(evidence);
    const int64_t at = evidence.instants[k].sample_id;
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectLooks(what, *whole);
    const Player* player = PlayerOf(whole->result.list, "home", "11");
    Expect(
        player != nullptr && !player->shifts.empty() && player->shifts[0].best_look &&
            player->shifts[0].best_look->sample_id == at,
        std::string(what) + ": the shift's look is at that instant still");
  }

  // A box beyond what a list keeps: the surest look of the game lies a long way off the canvas and is
  // smaller than a pixel.
  {
    Evidence evidence = Scanned("same_twice");
    size_t found = evidence.looks.size();
    for (size_t look = 0; look < evidence.looks.size(); ++look)
      if (evidence.looks[look].k == static_cast<int64_t>(k) &&
          Kept(evidence.looks[look].left, -1000000, 1000000) == first->shifts[0].best_look->box[0])
        found = look;
    Expect(found < evidence.looks.size(), "The look's own box");
    if (found < evidence.looks.size()) {
      evidence.looks[found].left = 2.5e6;
      evidence.looks[found].top = -2.5e6;
      evidence.looks[found].width = 0.2;
      evidence.looks[found].height = 0.3;
      const auto whole = WholeOf(std::move(evidence), roster, baseline);
      ExpectLooks("a box a long way off", *whole);
      const Player* player = PlayerOf(whole->result.list, "home", "11");
      Expect(
          player != nullptr && !player->shifts.empty() && player->shifts[0].best_look &&
              player->shifts[0].best_look->box == std::array<int64_t, 4>({1000000, -1000000, 1, 1}) &&
              player->shifts[0].best_look->archive_box == std::array<int64_t, 4>({1000000, -1000000, 1, 1}),
          "A box is kept within a million pixels and at a pixel's size at least");
      Expect(ValidateShiftList(whole->result.list).ok(), "And the list is one a reader takes");
    }
  }

  // Reads under the reader's floor are no reads: a player all of whose reads lie under it has no look, and a
  // number read with a zero before it is another text than his number.
  {
    Evidence evidence = Scanned("two_lines");
    for (EvidenceRead& read : evidence.reads)
      if (read.text == "15")
        read.confidence = 0.5;
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectLooks("reads under the floor", *whole);
    const Player* player = PlayerOf(whole->result.list, "home", "15");
    bool none = player != nullptr;
    for (size_t i = 0; player != nullptr && i < player->shifts.size(); ++i)
      none = none && !player->shifts[i].best_look && player->shifts[i].inferred;
    Expect(none, "A player whose reads all lie under the floor has no look and no read");
    Expect(
        whole->result.list.home && whole->result.list.home->never_read == std::vector<std::string>({"15"}),
        "And is reported as never read");
  }
  {
    Evidence evidence = Scanned("one_digit_number");
    for (EvidenceRead& read : evidence.reads)
      if (read.text == "7")
        read.text = "07";
    const auto whole = WholeOf(
        std::move(evidence), RosterOf("11,12,13,7,15,16,17,18,19,21", "31,32,33,34,35,36,37,38,39,10"), baseline);
    ExpectLooks("a zero before the number", *whole);
    Expect(
        whole->result.list.home && whole->result.list.home->never_read == std::vector<std::string>({"7"}),
        "A text with a zero before it is not his number");
  }

  // A side's own spelling: away's 07 is 07 in the list, whatever home writes or does not.
  {
    const SolveResult result = Take(
        SolveToList(
            Scanned("one_digit_number"),
            RosterOf("31,32,33,34,35,36,37,38,39,10", "11,12,13,07,15,16,17,18,19,21"),
            baseline,
            model,
            Request()),
        "away's 07");
    const Player* seven = PlayerOf(result.list, "away", "07");
    Expect(
        seven != nullptr && !seven->shifts.empty() && PlayerOf(result.list, "away", "7") == nullptr &&
            PlayerOf(result.list, "home", "07") == nullptr && PlayerOf(result.list, "home", "7") == nullptr,
        "A number is spelled as its own side's roster spells it");
  }

  // A number nobody wears, read once and very surely on a home body while home's 11 is on: it is nobody's
  // look, and 11's shift shows a look of 11.
  {
    const SolverVotedShift& on = plain->solution.vote.shifts[0][0];
    Evidence evidence = Scanned("same_twice");
    const std::string home = std::string(",") + kHome + ",";
    size_t changed = 0;
    for (size_t look = 0; look < evidence.looks.size() && changed == 0; ++look) {
      const double second = std::floor(plain->view->look_t[look]);
      if (second < static_cast<double>(on.start) || second >= static_cast<double>(on.end))
        continue;
      for (EvidenceRead& read : evidence.reads)
        if (read.k == evidence.looks[look].k && read.ordinal == evidence.looks[look].ordinal && read.text != "11" &&
            !read.text.empty() && home.find("," + read.text + ",") != std::string::npos) {
          read.text = "99";
          read.confidence = 0.9999;
          ++changed;
        }
    }
    Expect(changed > 0, "A read of another home number during the shift");
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectLooks("a number nobody wears", *whole);
    const Player* player = PlayerOf(whole->result.list, "home", "11");
    Expect(
        player != nullptr && !player->shifts.empty() && player->shifts[0].best_look &&
            player->shifts[0].best_look->text == "11" && player->shifts[0].best_look->confidence < 0.9999,
        "A sure read of a number nobody wears is not the look of a shift");
  }

  // A look whose colour lacks a number is on neither side, however surely it reads a number: it is no look of
  // a shift, and its chest, whatever its colour, is in neither side's colour.
  for (const auto& [side, number] : std::vector<std::pair<const char*, const char*>>{{"home", "11"}, {"away", "31"}}) {
    const std::string who = std::string(side) + ":" + number;
    const Player* before = PlayerOf(plain->result.list, side, number);
    Expect(
        before != nullptr && !before->shifts.empty() && before->shifts[0].best_look.has_value(), who + " has a look");
    if (before == nullptr || before->shifts.empty() || !before->shifts[0].best_look)
      continue;
    const int64_t shown = before->shifts[0].best_look->sample_id;
    Evidence evidence = Scanned("same_twice");
    size_t changed = 0;
    for (EvidenceLook& look : evidence.looks) {
      if (evidence.instants[static_cast<size_t>(look.k)].sample_id != shown)
        continue;
      bool his = false;
      for (EvidenceRead& read : evidence.reads)
        if (read.k == look.k && read.ordinal == look.ordinal && read.text == number) {
          read.confidence = 0.9999;
          his = true;
        }
      if (!his)
        continue;
      look.colour[40] = std::numeric_limits<float>::quiet_NaN();
      look.colour[4] = 1e6F;
      look.colour[5] = 1e6F;
      look.colour[6] = 1e6F;
      ++changed;
    }
    Expect(changed == 1, who + ": the look that was shown");
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectLooks(who + " without a whole colour", *whole);
    ExpectSweaters(who + " without a whole colour", *whole);
    const Player* player = PlayerOf(whole->result.list, side, number);
    Expect(
        player != nullptr && !player->shifts.empty() &&
            (!player->shifts[0].best_look || player->shifts[0].best_look->sample_id != shown),
        who + ": a look whose colour lacks a number is not the look of his shift");
  }

  // A side's colour stays within 0 and 255 whatever the colour numbers are.
  for (const float moved : {1000.0F, -1000.0F}) {
    Evidence evidence = Scanned("same_twice");
    for (EvidenceLook& look : evidence.looks)
      for (size_t c = 4; c < 7; ++c)
        look.colour[c] += moved;
    const auto whole = WholeOf(std::move(evidence), roster, baseline);
    ExpectSweaters(moved > 0 ? "chest colours above 255" : "chest colours below 0", *whole);
    const int64_t bound = moved > 0 ? 255 : 0;
    Expect(
        whole->result.list.home && whole->result.list.home->sweater_rgb &&
            *whole->result.list.home->sweater_rgb == std::array<int64_t, 3>({bound, bound, bound}),
        "A side's colour is kept from 0 to 255");
  }
}

// A roster made by hand, past the rules a roster's document keeps.
void NumbersThatAreNone() {
  for (const char* number : {"", "123", "1a", "-5", "a1", "5 "}) {
    for (const bool home : {true, false}) {
      Roster roster;
      RosterPlayer player;
      player.number = number;
      (home ? roster.home : roster.away).push_back(player);
      Expect(
          Refuses(
              SolverSidesOf(roster).status(),
              absl::StatusCode::kInvalidArgument,
              std::string("The roster's ") + (home ? "home" : "away") +
                  " side lists a number that is none: one or two digits"),
          std::string("A roster's number `") + number + "` is none");
    }
  }
  Roster roster;
  RosterPlayer player;
  player.number = "u";
  roster.home.push_back(player);
  player.number = "99";
  roster.home.push_back(player);
  player.number = "0";
  roster.home.push_back(player);
  const SolverSides sides = Take(SolverSidesOf(roster), "a roster made by hand");
  Expect(
      sides.home.unreadable == std::vector<std::string>({"u"}) && sides.home.team.skaters == std::vector<int>({99, 0}),
      "What begins with u shows no number; 99 and 0 are numbers");
}

// What a scan states of its run, at the edges of what a list takes of it.
void WhatAnEvidenceStates() {
  const Roster roster = RosterOf(kHome, kAway);
  const auto list_of = [&](const char* key, const char* value) {
    Evidence evidence = Scanned("same_twice");
    if (value != nullptr)
      evidence.meta[key] = value;
    else
      evidence.meta.erase(key);
    return Take(SolveToList(evidence, roster, baseline, model, Request()), std::string(key) + " changed").list;
  };
  // A frame period, as frames a second.
  using Rate = std::pair<int64_t, int64_t>;
  for (const auto& [period, rate] : std::vector<std::pair<const char*, std::optional<Rate>>>{
           {"1000000000", Rate(1, 1)},
           {"1001000000000", Rate(1, 1001)},
           {"1000", Rate(1000000, 1)},
           {"999", Rate(1000000, 1)},
           {"499", std::nullopt},
           {"1", std::nullopt},
           {"12345499", Rate(1000000, 12345)},
           {"12345500", Rate(1000000, 12346)},
           {"1000000499", Rate(1000000, 1000000)},
           {"1000000500", std::nullopt},
           {"99999999999999999999999", std::nullopt},
           {"16683333 ", std::nullopt}}) {
    const ShiftList list = list_of("run.frame_period_ns", period);
    Expect(list.clock.frame_rate == rate, std::string("A frame period of ") + period + " ns as frames a second");
  }
  // A scanner's version: `scan-` and up to nine digits.
  for (const auto& [version, number] : std::vector<std::pair<const char*, std::optional<int64_t>>>{
           {"scan-1", 1},
           {"scan-12", 12},
           {"scan-123456789", 123456789},
           {"scan-1234567890", std::nullopt},
           {"scan-", std::nullopt},
           {"scan", std::nullopt},
           {"scan-1x", std::nullopt},
           {"scan-+1", std::nullopt},
           {"scan-1 ", std::nullopt},
           {"Scan-1", std::nullopt},
           {"1", std::nullopt}}) {
    const ShiftList list = list_of("scanner.version", version);
    Expect(
        list.source.generator && list.source.generator->scanner == number,
        std::string("A scanner's version `") + version + "` as a number");
  }
  // A whole number a row states, or no number.
  for (const auto& [text, frames] : std::vector<std::pair<const char*, std::optional<int64_t>>>{
           {"20998", 20998},
           {"0", 0},
           {"99999999999999999999999", std::nullopt},
           {"12x", std::nullopt},
           {" 12", std::nullopt},
           {"1.5", std::nullopt}}) {
    const ShiftList list = list_of("archive.frames", text);
    Expect(
        list.source.archive && list.source.archive->frames == frames,
        std::string("An archive's frames stated as `") + text + "`");
  }
  // What the evidence does not state, the list does not.
  {
    const ShiftList list = list_of("run.frame_period_ns", nullptr);
    Expect(!list.clock.frame_rate, "No frame period: no frame rate");
    Expect(!list_of("archive.name", nullptr).source.archive, "No archive's name: no record of an archive");
    Expect(list_of("first_chapter.left", nullptr).clock.first_chapters.empty(), "One camera's first chapter is none");
    Expect(list_of("first_chapter.right", nullptr).clock.first_chapters.empty(), "The other's alone neither");
    Expect(
        list_of("first_chapter.left", "GX010009.MP4").clock.first_chapters ==
            std::vector<std::string>({"GX010009.MP4", "GX010002.MP4"}),
        "Both cameras' first chapters, left before right");
    // A camera's start is a row whose key goes on after `source_start.`.
    const ShiftList starts = list_of("source_start.", "x");
    Expect(
        starts.clock.input_start_times &&
            starts.clock.input_start_times.Names() == std::vector<std::string>({"GX010001.MP4", "GX010002.MP4"}),
        "The cameras' starts by their chapters, and no start without a chapter's name");
  }
  // The picture's size: a look needs both, each a pixel at least.
  const auto looks = [](const ShiftList& list) {
    int64_t count = 0;
    for (const Player& player : list.players)
      for (const Shift& shift : player.shifts)
        count += shift.best_look.has_value();
    return count;
  };
  Expect(looks(list_of("archive.width", "2000")) == 30, "With the picture's size every shift of this game has a look");
  for (const char* key : {"archive.width", "archive.height"}) {
    Expect(looks(list_of(key, nullptr)) == 0, std::string("Without ") + key + " no shift has a look");
    Expect(looks(list_of(key, "0")) == 0, std::string("With ") + key + " of nothing no shift has a look");
    Expect(looks(list_of(key, "1")) == 30, std::string("With ") + key + " of one pixel every shift has one");
  }
}

// The evidence between two times of the run's clock, cut here apart from the solver: the instants there with
// their looks and reads, numbered anew, the tracks there, the play and the periods cut to it.
Evidence CutByHand(const Evidence& evidence, int64_t from_ns, int64_t to_ns) {
  Evidence cut;
  cut.meta = evidence.meta;
  std::map<int64_t, int64_t> number;
  for (const EvidenceInstant& instant : evidence.instants)
    if (instant.pts_ns >= from_ns && instant.pts_ns <= to_ns) {
      number[instant.k] = static_cast<int64_t>(cut.instants.size());
      cut.instants.push_back(instant);
      cut.instants.back().k = number[instant.k];
    }
  for (const EvidenceLook& look : evidence.looks)
    if (number.count(look.k)) {
      cut.looks.push_back(look);
      cut.looks.back().k = number[look.k];
    }
  for (const EvidenceRead& read : evidence.reads)
    if (number.count(read.k)) {
      cut.reads.push_back(read);
      cut.reads.back().k = number[read.k];
    }
  for (const EvidenceTrack& row : evidence.tracks10)
    if (row.pts_ns >= from_ns && row.pts_ns <= to_ns)
      cut.tracks10.push_back(row);
  for (const EvidenceStretch& stretch : evidence.play)
    if (std::min(stretch.end_ns, to_ns) > std::max(stretch.start_ns, from_ns))
      cut.play.push_back({std::max(stretch.start_ns, from_ns), std::min(stretch.end_ns, to_ns)});
  for (const EvidencePeriod& period : evidence.periods)
    if (std::min(period.end_ns, to_ns) > std::max(period.start_ns, from_ns))
      cut.periods.push_back({period.number, std::max(period.start_ns, from_ns), std::min(period.end_ns, to_ns)});
  return cut;
}

// A solve between two game times is the solve of the evidence cut to them, with nothing reaching outside.
void TheEvidenceBetweenTwoGameTimes() {
  // Two pictures a second, so that an instant's picture and time say the same of the run's first sample
  // wherever the evidence begins.
  Evidence evidence = Scanned("two_lines");
  for (EvidenceInstant& instant : evidence.instants) {
    instant.frame = instant.k;
    instant.sample_id = instant.k + 1;
  }
  evidence.meta["run.frame_period_ns"] = "500000000";
  const Roster roster = RosterOf(kHome, kAway);
  const int64_t none = -1;
  int64_t shifts = 0;
  // The last two end at the very game time of an instant, the first of its second's two and the second of
  // them: the instant is inside.
  for (const auto& [from, to] : std::vector<std::pair<int64_t, int64_t>>{
           {400000, 480500},
           {none, 430250},
           {445000, none},
           {300000, 345678},
           {362750, 362750 + 1000},
           {none, 430000},
           {none, 430500}}) {
    const std::string what = "between " + std::to_string(from) + " and " + std::to_string(to);
    SolveRequest request = Request();
    if (from != none)
      request.from_ms = from;
    if (to != none)
      request.to_ms = to;
    const ShiftList cut_here = Take(SolveToList(evidence, roster, baseline, model, request), what).list;
    // The run's first sample is a quarter of a second into the run's clock, at five minutes of the game.
    const auto run_ns = [](int64_t game_ms) { return (game_ms - 300000 + 250) * 1000000; };
    const ShiftList of_cut = Take(
                                 SolveToList(
                                     CutByHand(
                                         evidence,
                                         from == none ? std::numeric_limits<int64_t>::min() : run_ns(from),
                                         to == none ? std::numeric_limits<int64_t>::max() : run_ns(to)),
                                     roster,
                                     baseline,
                                     model,
                                     Request()),
                                 what + ", cut by hand")
                                 .list;
    const int64_t earliest = from == none ? 300000 : from,
                  latest = to == none ? std::numeric_limits<int64_t>::max() : to;
    Expect(cut_here.players.size() == of_cut.players.size(), what + ": the same players");
    for (size_t i = 0; i < std::min(cut_here.players.size(), of_cut.players.size()); ++i) {
      const Player& here = cut_here.players[i];
      const Player& there = of_cut.players[i];
      const std::string who = what + ": " + here.side + ":" + here.number;
      // The other solve's shifts, kept between the two game times.
      std::vector<Shift> kept;
      for (Shift shift : there.shifts) {
        shift.start_ms = std::max(shift.start_ms, earliest);
        shift.end_ms = std::min(shift.end_ms, latest);
        if (shift.end_ms > shift.start_ms)
          kept.push_back(shift);
      }
      Expect(here.side == there.side && here.number == there.number, who + ": the same player");
      Expect(here.shifts.size() == kept.size(), who + ": as many shifts");
      for (size_t k = 0; k < std::min(here.shifts.size(), kept.size()); ++k) {
        const Shift& a = here.shifts[k];
        const Shift& b = kept[k];
        Expect(
            a.start_ms == b.start_ms && a.end_ms == b.end_ms && a.reads == b.reads && a.inferred == b.inferred &&
                a.confidence == b.confidence && a.votes == b.votes && a.posterior == b.posterior &&
                a.best_look.has_value() == b.best_look.has_value() &&
                (!a.best_look ||
                 (a.best_look->sample_id == b.best_look->sample_id &&
                  a.best_look->confidence == b.best_look->confidence)),
            who + ": shift " + std::to_string(k + 1) + " is the cut evidence's shift");
        Expect(a.start_ms >= earliest && a.end_ms <= latest, who + ": no shift reaches outside the two game times");
        ++shifts;
      }
      std::vector<Candidate> candidates;
      for (Candidate candidate : there.candidates) {
        candidate.start_ms = std::max(candidate.start_ms, earliest);
        candidate.end_ms = std::min(candidate.end_ms, latest);
        if (candidate.end_ms > candidate.start_ms)
          candidates.push_back(candidate);
      }
      Expect(here.candidates.size() == candidates.size(), who + ": as many candidates");
      for (size_t k = 0; k < std::min(here.candidates.size(), candidates.size()); ++k)
        Expect(
            here.candidates[k].start_ms == candidates[k].start_ms &&
                here.candidates[k].end_ms == candidates[k].end_ms &&
                here.candidates[k].decoder == candidates[k].decoder &&
                here.candidates[k].reads == candidates[k].reads &&
                here.candidates[k].confidence == candidates[k].confidence,
            who + ": candidate " + std::to_string(k + 1) + " is the cut evidence's");
    }
    Expect(
        cut_here.play && of_cut.play && cut_here.play->size() == of_cut.play->size() &&
            cut_here.periods.size() == of_cut.periods.size(),
        what + ": the play and the periods are the cut evidence's");
    for (size_t k = 0; cut_here.play && of_cut.play && k < std::min(cut_here.play->size(), of_cut.play->size()); ++k)
      Expect(
          (*cut_here.play)[k].start_ms == (*of_cut.play)[k].start_ms &&
              (*cut_here.play)[k].end_ms == (*of_cut.play)[k].end_ms,
          what + ": a stretch of play");
    for (size_t k = 0; k < std::min(cut_here.periods.size(), of_cut.periods.size()); ++k)
      Expect(
          cut_here.periods[k].number == of_cut.periods[k].number &&
              cut_here.periods[k].start_ms == of_cut.periods[k].start_ms &&
              cut_here.periods[k].end_ms == of_cut.periods[k].end_ms,
          what + ": a period");
    Expect(
        cut_here.home && of_cut.home && cut_here.away && of_cut.away &&
            cut_here.home->never_read == of_cut.home->never_read &&
            cut_here.away->never_read == of_cut.away->never_read &&
            cut_here.home->matched_numbers == of_cut.home->matched_numbers &&
            cut_here.away->matched_numbers == of_cut.away->matched_numbers &&
            cut_here.home->sweater_rgb == of_cut.home->sweater_rgb,
        what + ": who was read, and the sides' colours");
    Expect(
        cut_here.source.evidence && cut_here.source.evidence->looks == static_cast<int64_t>(evidence.looks.size()),
        what + ": the looks of the whole evidence");
  }
  Expect(shifts > 60, "Shifts of seven solves between two game times were held");

  // A shift's first second is the shift's, and the evidence's first look is a look like another. The evidence
  // cut by hand at a hundred seconds of the run begins in the play, so the shifts under way begin with it.
  // Its first look is of the body that wears home's 16, which no reader reads at that instant: here one
  // does, more surely than anywhere, and that look is the look of 16's shift.
  {
    Evidence begun =
        CutByHand(evidence, (400000 - 300000 + 250) * int64_t{1000000}, std::numeric_limits<int64_t>::max());
    const EvidenceLook first_look = begun.looks.front();
    EvidenceRead sure;
    sure.k = first_look.k;
    sure.ordinal = first_look.ordinal;
    sure.reader = "stock";
    sure.band = "band";
    sure.inside = 1;
    sure.text = "16";
    sure.confidence = 0.9999;
    begun.reads.insert(begun.reads.begin(), sure);
    const auto whole = WholeOf(std::move(begun), roster, baseline);
    const int64_t held = ExpectLooks("an evidence that begins in the play", *whole);
    // The shifts whose look lies in their first second.
    int64_t in_the_first_second = 0;
    for (size_t i = 0; i < whole->solution.paths.skaters.size(); ++i) {
      const SolverSkater& skater = whole->solution.paths.skaters[i];
      const Player* player =
          PlayerOf(whole->result.list, skater.team == SolverTeam::kA ? "home" : "away", std::to_string(skater.number));
      for (size_t k = 0; player != nullptr && k < player->shifts.size(); ++k) {
        if (!player->shifts[k].best_look)
          continue;
        for (const EvidenceInstant& instant : whole->evidence.instants)
          if (instant.sample_id == player->shifts[k].best_look->sample_id)
            in_the_first_second += instant.pts_ns / 1000000000 == whole->solution.vote.shifts[i][k].start;
      }
    }
    const Player* sixteen = PlayerOf(whole->result.list, "home", "16");
    Expect(
        first_look.k == 0 && sixteen != nullptr && !sixteen->shifts.empty() && sixteen->shifts[0].best_look &&
            sixteen->shifts[0].best_look->sample_id == whole->evidence.instants.front().sample_id &&
            sixteen->shifts[0].best_look->confidence == 0.9999 &&
            sixteen->shifts[0].best_look->box[0] == std::llround(first_look.left) &&
            sixteen->shifts[0].best_look->box[1] == std::llround(first_look.top),
        "The evidence's first look, at its first instant, is the look of the shift it is the surest read of");
    Expect(
        held > 10 && in_the_first_second >= 2,
        "Shifts whose surest look lies in their first second: " + std::to_string(in_the_first_second));
  }
}

// What no list states, the solver is not given, whatever the evidence holds and with no game time given. The
// evidence here is cut by hand, on the run's clock, at the game time a list states for the puck drop that
// begins the second period, where the run's origin lies a sixth of a millisecond below a millisecond: it ends
// with a sixth of a millisecond of play, which is all of the second period it holds. Solved whole, it gives
// the list of the same evidence without the two; and so with the piece of play alone, and with the period
// alone. Then the same cut of the evidence with one period over all its play, where the piece lies in a
// period that holds the play before it: solved whole, the list of the same evidence without the piece.
void WhatNoListStates() {
  const Roster roster = RosterOf(kHome, kAway);
  Evidence framed = Scanned("two_lines");
  framed.meta["origin.ns"] = "171337833333";
  framed.meta["origin.source"] = "launch.first-sample-time-ns";
  Expect(framed.play.size() >= 4, "What no list states: four stretches of play");
  if (framed.play.size() < 4)
    return;
  framed.periods = {
      {1, framed.play[0].start_ns, framed.play[1].end_ns}, {2, framed.play[2].start_ns, framed.play.back().end_ns}};
  const SolveClock clock = Take(SolveClockOf(framed, std::nullopt), "What no list states: the clock");
  const int64_t drop_ns = clock.Ms(framed.play[2].start_ns) * 1000000 - clock.origin_ns + clock.first_sample_ns;
  const Evidence with_both = CutByHand(framed, std::numeric_limits<int64_t>::min(), drop_ns);
  Expect(
      with_both.play.size() == 3 && with_both.play[2].end_ns - with_both.play[2].start_ns == 166'667 &&
          with_both.periods.size() == 2 && with_both.periods[1].end_ns - with_both.periods[1].start_ns == 166'667,
      "What no list states: the evidence cut by hand ends with 166,667 ns of play, which are its second period");
  if (with_both.play.size() != 3 || with_both.periods.size() != 2)
    return;
  Evidence without = with_both;
  without.play.pop_back();
  without.periods.pop_back();
  Evidence play_alone = with_both;
  play_alone.periods.pop_back();
  Evidence period_alone = with_both;
  period_alone.play.pop_back();
  const ShiftList reference =
      Take(SolveToList(without, roster, baseline, model, Request()), "What no list states: without the piece").list;
  Expect(
      reference.play && reference.play->size() == 2 && reference.periods.size() == 1 && ShiftsOf(reference) > 10 &&
          reference.warnings.empty(),
      "What no list states: the evidence without the piece is a run of two stretches, a period and its shifts");
  const std::string text = Take(PrintShiftList(reference), "What no list states: the list's text");
  for (const auto& [what, evidence] : std::vector<std::pair<std::string, const Evidence*>>{
           {"a piece of play and the period it is all of", &with_both},
           {"a piece of play", &play_alone},
           {"a period", &period_alone}}) {
    const auto solved = SolveToList(*evidence, roster, baseline, model, Request());
    Expect(solved.ok(), "Evidence that holds " + what + " shorter than a millisecond: " + solved.status().ToString());
    if (!solved.ok())
      continue;
    const absl::Status valid = ValidateShiftList(solved->list);
    Expect(valid.ok(), "Evidence that holds " + what + " shorter than a millisecond, a list: " + valid.ToString());
    if (!valid.ok())
      continue;
    Expect(
        Take(PrintShiftList(solved->list), "a list's text") == text,
        "Evidence that holds " + what + " shorter than a millisecond is solved as the evidence without it: " +
            std::to_string(ShiftsOf(solved->list)) + " shifts, and " + std::to_string(ShiftsOf(reference)) +
            " without it");
  }

  // And a piece of play in a period that holds the play before it, which is what a game time leaves where a
  // period goes on beyond it. One period over all the play, cut by hand at the same place: the evidence ends
  // with the piece of play, and its period ends there with it. Given the piece, decoder L would take it for
  // a stretch of that period and walk the stoppage before it as one that ends with a faceoff. Solved whole,
  // the evidence gives the list of the same evidence without the piece.
  Evidence one_period = framed;
  one_period.periods = {{1, one_period.play.front().start_ns, one_period.play.back().end_ns}};
  const Evidence in_a_period = CutByHand(one_period, std::numeric_limits<int64_t>::min(), drop_ns);
  const bool ends_with_it = in_a_period.play.size() == 3 && in_a_period.periods.size() == 1 &&
      in_a_period.play[2].end_ns - in_a_period.play[2].start_ns == 166'667 &&
      in_a_period.periods[0].start_ns == in_a_period.play[0].start_ns &&
      in_a_period.periods[0].end_ns == in_a_period.play[2].end_ns;
  Expect(
      ends_with_it,
      "What no list states: the evidence of one period cut by hand ends with 166,667 ns of play, and its period with "
      "them");
  if (!ends_with_it)
    return;
  Evidence before_the_piece = in_a_period;
  before_the_piece.play.pop_back();
  const ShiftList rest =
      Take(SolveToList(before_the_piece, roster, baseline, model, Request()), "What no list states: one period").list;
  Expect(
      rest.play && rest.play->size() == 2 && rest.periods.size() == 1 && rest.periods[0].end_ms == clock.Ms(drop_ns) &&
          ShiftsOf(rest) > 10 && rest.warnings.empty(),
      "What no list states: the evidence of one period without the piece is a run of two stretches in a period "
      "that goes on to the puck drop, and its shifts");
  const auto in_it = SolveToList(in_a_period, roster, baseline, model, Request());
  Expect(
      in_it.ok(),
      "Evidence that holds a piece of play shorter than a millisecond in a period: " + in_it.status().ToString());
  if (!in_it.ok())
    return;
  const absl::Status valid = ValidateShiftList(in_it->list);
  Expect(
      valid.ok(),
      "Evidence that holds a piece of play shorter than a millisecond in a period, a list: " + valid.ToString());
  if (!valid.ok())
    return;
  Expect(
      Take(PrintShiftList(in_it->list), "a list's text") == Take(PrintShiftList(rest), "a list's text"),
      "Evidence that holds a piece of play shorter than a millisecond in a period that holds the play before it is "
      "solved as the evidence without it: " +
          std::to_string(ShiftsOf(in_it->list)) + " shifts, and " + std::to_string(ShiftsOf(rest)) + " without it");
}

// A look's box in a picture of `width` by `height` as the list's writer works it out, once more by hand, a
// product and a sum each: the camera's box moved and scaled, the box's centre turned about the camera's
// centre, the box upright. With the left edge and the top as they are before they become whole pixels.
struct BoxByHand {
  std::array<int64_t, 4> box;
  double left, top;
};
BoxByHand ArchiveBoxByHand(const EvidenceLook& seen, const EvidenceInstant& instant, double width, double height) {
  const double scale_x = width / instant.camera_width, scale_y = height / instant.camera_height;
  const double box_width = seen.width * scale_x, box_height = seen.height * scale_y;
  const double angle = instant.angle_deg * M_PI / 180;
  const double cx = instant.camera_left + instant.camera_width / 2, cy = instant.camera_top + instant.camera_height / 2;
  const double x = seen.left + seen.width / 2 - cx, y = seen.top + seen.height / 2 - cy;
  const double x_cos = x * std::cos(angle), y_sin = y * std::sin(angle);
  const double x_sin = x * std::sin(angle), y_cos = y * std::cos(angle);
  const double turned_x = cx + x_cos - y_sin, turned_y = cy + x_sin + y_cos;
  const double across = (turned_x - instant.camera_left) * scale_x, down = (turned_y - instant.camera_top) * scale_y;
  const double left = across - box_width / 2, top = down - box_height / 2;
  return {{std::llround(left), std::llround(top), std::llround(box_width), std::llround(box_height)}, left, top};
}

void ATurnedPicture() {
  // Every instant's picture turned by ten degrees about the camera's centre: a look's box in the picture has
  // its centre where recording/ProgramView.h puts it, and stands upright. Once with a camera of half the
  // canvas from its left edge, once with a smaller camera that begins inside the canvas; both have their
  // centre half way to the canvas's middle.
  struct Camera {
    double left, top, width, height;
  };
  for (const Camera& camera : {Camera{0, 0, 4000, 1000}, Camera{500, 100, 3000, 750}}) {
    const std::string what = "A picture turned, the camera from " + std::to_string(static_cast<int>(camera.left));
    Evidence evidence = Scanned("same_twice");
    for (EvidenceInstant& instant : evidence.instants) {
      instant.angle_deg = 10;
      instant.camera_left = camera.left;
      instant.camera_top = camera.top;
      instant.camera_width = camera.width;
      instant.camera_height = camera.height;
    }
    const SolveResult result =
        Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "a turned picture");
    // The same angle as the edges of a canvas of 8000 make it: twenty degrees at the left edge, the camera's
    // centre half way to the middle.
    hm::recording::ProgramView view;
    view.canvas_width = 8000;
    view.canvas_height = 1000;
    view.left = camera.left;
    view.top = camera.top;
    view.width = camera.width;
    view.height = camera.height;
    view.edge_left = 20;
    view.edge_right = 0;
    // A look of 60 by 150 on the canvas, in a picture of 2000 by 500.
    const double scale_x = 2000 / camera.width, scale_y = 500 / camera.height;
    size_t looks = 0, moved = 0;
    for (const Player& player : result.list.players)
      for (const Shift& shift : player.shifts) {
        if (!shift.best_look)
          continue;
        const Look& look = *shift.best_look;
        // The box on the canvas is whole pixels of what the evidence holds to a quarter pixel.
        const EvidenceLook* seen = nullptr;
        for (const EvidenceLook& candidate : evidence.looks)
          if (evidence.instants[static_cast<size_t>(candidate.k)].sample_id == look.sample_id &&
              std::llround(candidate.left) == look.box[0] && std::llround(candidate.top) == look.box[1])
            seen = &candidate;
        Expect(seen != nullptr, what + ": the look's box is a look's of its instant");
        if (!seen)
          continue;
        const auto centre = hm::recording::ProgramFraction(
            view, hm::recording::ProgramRoute::kProgram, seen->left + seen->width / 2, seen->top + seen->height / 2);
        Expect(
            look.archive_box[0] == std::llround(centre.x * 2000 - 30 * scale_x) &&
                look.archive_box[1] == std::llround(centre.y * 500 - 75 * scale_y) &&
                look.archive_box[2] == std::llround(60 * scale_x) && look.archive_box[3] == std::llround(150 * scale_y),
            what + ": the box's centre is turned as the picture is, and the box stands upright");
        moved += look.archive_box[0] != std::llround((seen->left - camera.left) * scale_x) ||
            look.archive_box[1] != std::llround((seen->top - camera.top) * scale_y);
        ++looks;
      }
    Expect(
        looks == 30 && moved >= 29,
        what + ": every look of the turned picture lies elsewhere than in the picture that is not turned");
  }
  // The box once more by hand, to the pixel. At the two cameras above no box lies near half a pixel. The
  // other three cameras were looked for: each puts one look's box on half a pixel to the last place (its
  // top on 510.5; its left edge on 44.5; its left edge two last places below 880.5), where a product of the
  // turned place that is fused into the sum after it gives the pixel on the other side. These three hold the
  // target's -ffp-contract=off: the first the products of the turned point's y and of the top, the second
  // the first product of the turned point's x and the left edge's, the third the second product of x.
  struct Sought {
    Camera camera;
    size_t on_a_half;
  };
  for (const Sought& sought :
       {Sought{{0, 0, 4000, 1000}, 0},
        Sought{{500, 100, 3000, 750}, 0},
        Sought{{500, 99.98585019760873, 3000, 750}, 1},
        Sought{{496.9321820520462, 100, 3000, 750}, 1},
        Sought{{501.58230843670316, 100, 3000, 750}, 1}}) {
    const Camera& camera = sought.camera;
    char numbers[96];
    std::snprintf(numbers, sizeof numbers, "%.17g, %.17g", camera.left, camera.top);
    const std::string what = std::string("A picture turned, by hand, the camera from ") + numbers;
    Evidence evidence = Scanned("same_twice");
    for (EvidenceInstant& instant : evidence.instants) {
      instant.angle_deg = 10;
      instant.camera_left = camera.left;
      instant.camera_top = camera.top;
      instant.camera_width = camera.width;
      instant.camera_height = camera.height;
    }
    const SolveResult result =
        Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "a turned picture by hand");
    size_t looks = 0, on_a_half = 0;
    for (const Player& player : result.list.players)
      for (const Shift& shift : player.shifts) {
        if (!shift.best_look)
          continue;
        const Look& look = *shift.best_look;
        const EvidenceLook* seen = nullptr;
        for (const EvidenceLook& candidate : evidence.looks)
          if (evidence.instants[static_cast<size_t>(candidate.k)].sample_id == look.sample_id &&
              std::llround(candidate.left) == look.box[0] && std::llround(candidate.top) == look.box[1])
            seen = &candidate;
        Expect(seen != nullptr, what + ": the look's box is a look's of its instant");
        if (!seen)
          continue;
        const BoxByHand by_hand = ArchiveBoxByHand(*seen, evidence.instants[static_cast<size_t>(seen->k)], 2000, 500);
        Expect(
            look.archive_box == by_hand.box,
            what + ": the box is the one worked out by hand, at " + std::to_string(by_hand.left) + ", " +
                std::to_string(by_hand.top));
        // Within a million-millionth of half a pixel: a few last places of a number of some hundreds.
        for (const double edge : {by_hand.left, by_hand.top})
          on_a_half += std::fabs(edge - std::floor(edge) - 0.5) < 1e-12;
        ++looks;
      }
    Expect(looks == 30, what + ": thirty looks");
    Expect(
        on_a_half == sought.on_a_half,
        what + ": the boxes that lie on half a pixel to the last place, " + std::to_string(on_a_half));
  }
}

void AFilesHash() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string file = std::string(scratch ? scratch : "/tmp") + "/shift_solver_test.bytes";
  std::string bytes;
  // Three pieces of a megabyte and one byte more, which is a piece of its own.
  for (size_t i = 0; i < (size_t{3} << 20) + 1; ++i)
    bytes.push_back(static_cast<char>(i * 31 + i / 977));
  {
    FILE* out = std::fopen(file.c_str(), "wb");
    Expect(out && std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size(), "The test wrote a file");
    if (out)
      std::fclose(out);
  }
  Expect(
      Take(FileSha256(file), "a file's hash") == json::Sha256Hex(bytes),
      "A file's hash is the hash of its bytes, read in pieces");
  {
    FILE* out = std::fopen(file.c_str(), "wb");
    if (out)
      std::fclose(out);
  }
  Expect(
      Take(FileSha256(file), "an empty file's hash") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "The hash of a file without a byte");
  // What cannot be hashed, each by its own words: a name below a file, a file that is not there, a directory.
  Expect(
      Refuses(FileSha256(file + "/below").status(), absl::StatusCode::kUnknown, file + "/below: Not a directory"),
      "A name below a file cannot be opened, which is another failure than a file that is not there");
  std::remove(file.c_str());
  Expect(
      Refuses(FileSha256(file).status(), absl::StatusCode::kNotFound, file + ": No such file or directory"),
      "A file that is not there");
  const std::string directory = scratch ? scratch : "/tmp";
  Expect(
      Refuses(
          FileSha256(directory).status(), absl::StatusCode::kUnknown, directory + " cannot be read: Is a directory"),
      "A directory cannot be read as a file");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_solver_test BASELINE.yaml\n";
    return 2;
  }
  const YAML::Node baseline_yaml = YAML::LoadFile(argv[1]);
  baseline = Take(ResolveSolverSettings(baseline_yaml), "the baseline's solver section");
  model = Take(LoadSolverModel(baseline.model), "the model");
  TheMeasuredSolver();
  TheCases();
  TheMeasuredSuggestion();
  TheTwoGroups();
  TheSides();
  TheClock();
  TheList();
  TheListsOfOtherGames();
  ASideNobodyTyped();
  WhatASolveRefuses();
  BetweenTwoGameTimes();
  TheEvidenceBetweenTwoGameTimes();
  WhatNoListStates();
  TheLooksAndTheColours();
  NumbersThatAreNone();
  WhatAnEvidenceStates();
  ATurnedPicture();
  AFilesHash();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "shift_solver_test: all expectations hold\n";
  return 0;
}
