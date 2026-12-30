// Holds the shift solver, whole, four ways. To the program it was ported from: every run of
// solver_vote_cases.py goes through the front end and the three decoders once and through the vote, and
// that program's table has to come out again: the same shifts, candidates and unnamed stretches second for
// second, the same confidences to the three decimals a list keeps. To what that program's own test claims,
// case for case, on the made-up games. To the roster suggestion's table. And to the list a solve writes: which
// player is which, where the solver's seconds lie in game time, what binds the list to its run and its
// roster, on evidence made by hand and on the made-up games.
// usage: shift_solver_test BASELINE.yaml
#include "hstream/src/libs/shifts/ShiftSolver.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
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
    found += suggestion.found;
    std::array<Side, 2> want;
    for (const auto& number : kSolverSuggestCaseNumbers)
      if (name == number.name)
        want[static_cast<size_t>(number.side)][number.number] = {number.sightings, number.minutes};
    Expect(want[0].size() == row.one && want[1].size() == row.other, name + ": the table's rows of the two sides");
    const std::array<Side, 2> got = {SideOf(suggestion.sides[0]), SideOf(suggestion.sides[1])};
    // Nothing says which side is which: where no team is known the two may stand the other way round.
    const bool straight = got[0] == want[0] && got[1] == want[1];
    const bool other_way = got[0] == want[1] && got[1] == want[0];
    Expect(
        has_known ? straight : (straight || other_way),
        name + ": the two sides' numbers with their sightings and minutes: " + SuggestedSideText(suggestion.sides[0]) +
            " | " + SuggestedSideText(suggestion.sides[1]));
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
  Expect(!SolveClockOf(evidence, std::nullopt).ok(), "An origin before the game is none");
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
    Expect(PlayerOf(list, "home", "99") == nullptr, "one_digit_number: a player who is not dressed is not listed");
    Expect(
        list.players[10].number == "1" && list.players[11].number == "u1" && list.players[12].number == "u2" &&
            list.players[13].side == "away",
        "one_digit_number: a side's skaters, then its goalies, then its sweaters without a number");
    Expect(
        Warns(
            list,
            "home: 2 players wear no number a reader reads and have no shift here: `correct --same-as` or `--on` "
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
    Expect(
        Warns(
            result.list,
            "of the solver's three decoders only these had a say: lineup, presence: the evidence holds no play, no "
            "tracked box or no look"),
        "no_play: the list says which decoders had a say");
    Expect(ValidateShiftList(result.list).ok(), "no_play: a list all the same");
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
        Warns(list, "the run drew into its own picture and was scanned on a person's word"),
        "The list says a drawn picture was allowed");
    Expect(
        Warns(list, "the run's frame rate is one the play model was not fitted on"),
        "And a frame rate the play model does not know");
    Expect(Warns(list, "the run's detector was a BF16 engine"), "And a detector that boxes bodies twice");
    Expect(list.warnings.size() == 3, "Three warnings");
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
            "sweaters, a goalie's among them as a skater's. `roster --set away=LIST` says who played"),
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
}

void ATurnedPicture() {
  // Every instant's picture turned by ten degrees about the camera's centre: a look's box in the picture has
  // its centre where recording/ProgramView.h puts it, and stands upright.
  Evidence evidence = Scanned("same_twice");
  for (EvidenceInstant& instant : evidence.instants)
    instant.angle_deg = 10;
  const SolveResult result =
      Take(SolveToList(evidence, RosterOf(kHome, kAway), baseline, model, Request()), "a turned picture");
  // The same angle as the edges of a canvas of 8000 make it: twenty degrees at the left edge, the camera's
  // centre half way to the middle.
  hm::recording::ProgramView view;
  view.canvas_width = 8000;
  view.canvas_height = 1000;
  view.left = 0;
  view.top = 0;
  view.width = 4000;
  view.height = 1000;
  view.edge_left = 20;
  view.edge_right = 0;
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
      Expect(seen != nullptr, "A turned picture: the look's box is a look's of its instant");
      if (!seen)
        continue;
      const auto centre = hm::recording::ProgramFraction(
          view, hm::recording::ProgramRoute::kProgram, seen->left + seen->width / 2, seen->top + seen->height / 2);
      Expect(
          look.archive_box[0] == std::llround(centre.x * 2000 - 15) &&
              look.archive_box[1] == std::llround(centre.y * 500 - 37.5) && look.archive_box[2] == 30 &&
              look.archive_box[3] == 75,
          "A turned picture: the box's centre is turned as the picture is, and the box stands upright");
      moved +=
          look.archive_box[0] != std::llround(seen->left / 2) || look.archive_box[1] != std::llround(seen->top / 2);
      ++looks;
    }
  Expect(
      looks == 30 && moved >= 29,
      "Every look of the turned picture lies elsewhere than in the picture that is not turned");
}

void AFilesHash() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string file = std::string(scratch ? scratch : "/tmp") + "/shift_solver_test.bytes";
  std::string bytes;
  for (size_t i = 0; i < (size_t{3} << 20) + 5; ++i)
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
  std::remove(file.c_str());
  Expect(absl::IsNotFound(FileSha256(file).status()), "A file that is not there");
  Expect(
      absl::IsUnknown(FileSha256(std::string(scratch ? scratch : "/tmp")).status()),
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
  TheSides();
  TheClock();
  TheList();
  TheListsOfOtherGames();
  ASideNobodyTyped();
  WhatASolveRefuses();
  BetweenTwoGameTimes();
  ATurnedPicture();
  AFilesHash();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "shift_solver_test: all expectations hold\n";
  return 0;
}
