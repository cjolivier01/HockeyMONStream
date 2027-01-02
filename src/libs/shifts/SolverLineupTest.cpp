// Holds decoder L of the shift solver three ways. To its description, rule by rule, on games made by hand:
// how time is cut into steps, how a table by age is read, which sets of five there are and in which order,
// what a swap takes, in which order a sum is added, what an event is, who is left out of a roster too long,
// and what the decoder refuses. To the program it was ported from: every made-up game of solver_cases.py
// goes through the front end, decoder T's repairs of the roster and decoder L, and that program's table of
// decoder L has to come out again, the decoded set of every step of every round with it. And to what the
// cases are for: the claims of the measured program's own test, as far as they are this decoder's.
// TheDecodesArithmetic, TheStaysWorth, three ages of TheAgeTable and two rates of TheRounds hold the
// library's -ffp-contract=off: a score of a team of five, what a stay's reads are worth, a table's value and
// a rate are worked out once more, a product and a sum each, and the library's are those to the bit, which a
// product fused into the sum after it does not give.
// TheReadsOfAStep holds the order in which what a step's reads say for a set is added: every set's score in
// a period of one step is worked out the same way, the reads added one after the other for a team of six,
// seven or eight and as a row for a team of five, and the library's best score and sum are those to the bit.
// The decoder adds seven rows the way LineupSum adds one. TheReadsOfAStep and TheDecodesArithmetic hold one of
// them, what a step's reads say for a team that is one set, and TheRows the other six: for each there is a
// game in which the row added one value after the other is another double, and a set, a score or an affinity
// of the decode, worked out by hand, turns on it.
// usage: solver_lineup_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverLineup.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/SolverPaths.h"
#include "src/libs/shifts/testdata/SolverCases.h"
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
// What a number came out as and what it was to be, for a failed expectation.
std::string Told(double got, double want) {
  char text[96];
  std::snprintf(text, sizeof text, " (%.17g, wanted %.17g)", got, want);
  return text;
}

SolverFrontSettings front_baseline;
SolverPathsSettings paths_baseline;
SolverLineupSettings lineup_baseline;
SolverModel model;

const SolverTeam kA = SolverTeam::kA, kB = SolverTeam::kB;
const SolverLineupChange kNone = SolverLineupChange::kNone, kFly = SolverLineupChange::kFly,
                         kFree = SolverLineupChange::kFree;

// ---- The table of what the measured program's decoder L answered.

struct LineupRunRow {
  const char* run;
  bool ran;
  size_t steps;
  uint64_t steps_digest;
  size_t channels, texts, events;
  uint64_t events_digest;
};
struct LineupTeamRow {
  const char* run;
  char team;
  size_t players;
};
struct LineupSetsRow {
  const char* run;
  char team;
  size_t decode; // the first, second or third
  uint64_t digest;
};
struct LineupScoresRow {
  const char* run;
  char team;
  size_t decode, periods;
  double best, total;
};
struct LineupRatesRow {
  const char* run;
  char team;
  double rates, backgrounds, affinities;
};
struct LineupLeftOutRow {
  const char* run;
  char team;
  int number;
};
struct LineupSkaterRow {
  const char* run;
  char team;
  int number;
  size_t stays;
  uint64_t digest;
};

#define SOLVER_LINEUP_CASE_RUN(...)
#define SOLVER_LINEUP_CASE_TEAM(...)
#define SOLVER_LINEUP_CASE_SETS(...)
#define SOLVER_LINEUP_CASE_SCORES(...)
#define SOLVER_LINEUP_CASE_RATES(...)
#define SOLVER_LINEUP_CASE_LEFT_OUT(...)
#define SOLVER_LINEUP_CASE_SKATER(...)

const std::vector<LineupRunRow> kLineupRuns = {
#undef SOLVER_LINEUP_CASE_RUN
#define SOLVER_LINEUP_CASE_RUN(run, ran, steps, steps_digest, channels, texts, events, events_digest) \
  {#run, ran, steps, steps_digest, channels, texts, events, events_digest},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_RUN
#define SOLVER_LINEUP_CASE_RUN(...)
};
const std::vector<LineupTeamRow> kLineupTeams = {
#undef SOLVER_LINEUP_CASE_TEAM
#define SOLVER_LINEUP_CASE_TEAM(run, team, players) {#run, team, players},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_TEAM
#define SOLVER_LINEUP_CASE_TEAM(...)
};
const std::vector<LineupSetsRow> kLineupSets = {
#undef SOLVER_LINEUP_CASE_SETS
#define SOLVER_LINEUP_CASE_SETS(run, team, decode, digest) {#run, team, decode, digest},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_SETS
#define SOLVER_LINEUP_CASE_SETS(...)
};
const std::vector<LineupScoresRow> kLineupScores = {
#undef SOLVER_LINEUP_CASE_SCORES
#define SOLVER_LINEUP_CASE_SCORES(run, team, decode, periods, best, total) {#run, team, decode, periods, best, total},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_SCORES
#define SOLVER_LINEUP_CASE_SCORES(...)
};
const std::vector<LineupRatesRow> kLineupRates = {
#undef SOLVER_LINEUP_CASE_RATES
#define SOLVER_LINEUP_CASE_RATES(run, team, rates, backgrounds, affinities) \
  {#run, team, rates, backgrounds, affinities},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_RATES
#define SOLVER_LINEUP_CASE_RATES(...)
};
const std::vector<LineupLeftOutRow> kLineupLeftOut = {
#undef SOLVER_LINEUP_CASE_LEFT_OUT
#define SOLVER_LINEUP_CASE_LEFT_OUT(run, team, number) {#run, team, number},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_LEFT_OUT
#define SOLVER_LINEUP_CASE_LEFT_OUT(...)
};
const std::vector<LineupSkaterRow> kLineupSkaters = {
#undef SOLVER_LINEUP_CASE_SKATER
#define SOLVER_LINEUP_CASE_SKATER(run, team, number, stays, digest) {#run, team, number, stays, digest},
#include "src/libs/shifts/testdata/solver_lineup_cases.inc"
#undef SOLVER_LINEUP_CASE_SKATER
#define SOLVER_LINEUP_CASE_SKATER(...)
};

// ---- A game made by hand: instants, play, periods, and what a reader read on each look.

struct Hand {
  SolverEvidence evidence;
  SolverFront front;

  Hand() {
    front.reads.resize(1);
    front.reads[0].reader = "stock";
    front.reads[0].floor = 0.65;
  }
  Hand(const Hand&) = delete;

  // A second reader, in use before the stock reader or after it.
  Hand& Second(bool before) {
    SolverReads pinned;
    pinned.reader = "pinned";
    pinned.floor = 0.8;
    pinned.text.assign(evidence.looks(), SolverText());
    pinned.confidence.assign(evidence.looks(), 0.0);
    front.reads.insert(before ? front.reads.begin() : front.reads.end(), pinned);
    return *this;
  }
  // `count` instants, the first at `first`, `apart` seconds apart.
  Hand& Instants(double first, double apart, size_t count) {
    for (size_t i = 0; i < count; ++i)
      evidence.instant_t.push_back(first + apart * static_cast<double>(i));
    return *this;
  }
  Hand& Play(double start, double end) {
    evidence.play.push_back({start, end});
    return *this;
  }
  Hand& Period(double start, double end) {
    evidence.periods.push_back({start, end});
    return *this;
  }
  Hand& Skaters(SolverTeam team, const std::vector<int>& numbers) {
    for (const int number : numbers)
      front.identities.push_back({team, number, false});
    return *this;
  }
  Hand& Goalie(SolverTeam team, int number) {
    front.identities.push_back({team, number, true});
    return *this;
  }
  // A look at an instant, with its colour's log-odds for team A: looks are given in the order of their
  // instants. And what a reader read on the last look given.
  Hand& Look(size_t instant, double z = 0.0) {
    evidence.look_instant.push_back(static_cast<int64_t>(instant));
    evidence.look_t.push_back(evidence.instant_t[instant]);
    front.z.push_back(z);
    for (auto& reader : front.reads) {
      reader.text.push_back(SolverText());
      reader.confidence.push_back(0.0);
    }
    return *this;
  }
  Hand& Read(const char* text, double confidence, const char* reader = "stock") {
    for (auto& reads : front.reads)
      if (reads.reader == reader) {
        reads.text.back() = *SolverText::Of(text);
        reads.confidence.back() = confidence;
      }
    return *this;
  }
  // A look of team A's colour, or of team B's, that the stock reader reads surely.
  Hand& Seen(size_t instant, SolverTeam team, const char* text) {
    return Look(instant, team == kA ? 3.0 : -3.0).Read(text, 0.9);
  }
  const SolverFront& Front() {
    front.evidence = &evidence;
    return front;
  }
  SolverLineup Solve(const SolverLineupSettings& settings, SolverLineupTrace* trace = nullptr) {
    return Take(SolveLineup(Front(), settings, model.lineup, {}, trace), "a game made by hand");
  }
};

// A step as a line, for a failed expectation.
std::string Show(const SolverLineupStep& step) {
  return std::string(step.play ? "play" : "stop") + (step.first ? " first" : "") +
      (step.before == kFly        ? " fly"
           : step.before == kFree ? " free"
                                  : "") +
      " [" + std::to_string(step.i0) + "," + std::to_string(step.i1) + ") " + std::to_string(step.t0) + ".." +
      std::to_string(step.t1) + " to faceoff " + std::to_string(step.to_faceoff);
}
bool Same(const SolverLineupStep& a, const SolverLineupStep& b) {
  return a.play == b.play && a.before == b.before && a.first == b.first && a.i0 == b.i0 && a.i1 == b.i1 &&
      a.t0 == b.t0 && a.t1 == b.t1 && a.to_faceoff == b.to_faceoff;
}
void ExpectSteps(
    const std::vector<SolverLineupStep>& got,
    const std::vector<SolverLineupStep>& want,
    const std::string& what) {
  bool same = got.size() == want.size();
  for (size_t j = 0; same && j < got.size(); ++j)
    same = Same(got[j], want[j]);
  Expect(same, what);
  if (same)
    return;
  for (size_t j = 0; j < std::max(got.size(), want.size()); ++j)
    std::cerr << "  step " << j << ": " << (j < got.size() ? Show(got[j]) : "none") << "   wanted "
              << (j < want.size() ? Show(want[j]) : "none") << '\n';
}
SolverLineupStep Step(bool play, SolverLineupChange before, bool first, int64_t i0, int64_t i1, double t0, double t1) {
  SolverLineupStep step;
  step.play = play;
  step.before = before;
  step.first = first;
  step.i0 = i0;
  step.i1 = i1;
  step.t0 = t0;
  step.t1 = t1;
  return step;
}
// A step of a stoppage that ends at `faceoff`.
SolverLineupStep Stop(
    SolverLineupChange before,
    bool first,
    int64_t i0,
    int64_t i1,
    double t0,
    double t1,
    double faceoff) {
  SolverLineupStep step = Step(false, before, first, i0, i1, t0, t1);
  step.to_faceoff = faceoff - t0;
  return step;
}

void TheSteps() {
  SolverLineupSettings settings = lineup_baseline;
  {
    // No instant, no step; and one instant in a stretch of play is one step.
    Hand none;
    none.Play(10, 16).Period(10, 16);
    Expect(LineupSteps(none.evidence, settings).empty(), "Without an instant there is no step");
    Hand one;
    one.Instants(12.0, 0.5, 1).Play(10, 16).Period(10, 16);
    ExpectSteps(
        LineupSteps(one.evidence, settings), {Step(true, kNone, true, 0, 1, 10.0, 16.0)}, "One instant: one step");
  }
  // One period: a faceoff at 10, a whistle at 16, a faceoff at 20, a whistle at 24. An instant every half
  // second from 0.25 on, so two a second; a step of 1 second holds two instants.
  settings.step_seconds = 1.0;
  settings.pre_period_s = 3.0;
  settings.stop_change_after_s = 1.0;
  {
    Hand hand;
    hand.Instants(0.25, 0.5, 60).Play(10, 16).Play(20, 24).Period(10, 24);
    // Instant i is at 0.25 + i / 2: the stoppage before the first faceoff, from 7, holds instants 14 to 19.
    const std::vector<SolverLineupStep> want = {
        Stop(kNone, true, 14, 16, 7.0, 8.25, 10),
        Stop(kFree, false, 16, 18, 8.25, 9.25, 10),
        Stop(kNone, false, 18, 20, 9.25, 10.0, 10),
        Step(true, kNone, false, 20, 22, 10.0, 11.25),
        Step(true, kFly, false, 22, 24, 11.25, 12.25),
        Step(true, kFly, false, 24, 26, 12.25, 13.25),
        Step(true, kFly, false, 26, 28, 13.25, 14.25),
        Step(true, kFly, false, 28, 30, 14.25, 15.25),
        Step(true, kFly, false, 30, 32, 15.25, 16.0),
        Stop(kNone, false, 32, 34, 16.0, 17.25, 20),
        Stop(kFree, false, 34, 36, 17.25, 18.25, 20),
        Stop(kNone, false, 36, 38, 18.25, 19.25, 20),
        Stop(kNone, false, 38, 40, 19.25, 20.0, 20),
        Step(true, kNone, false, 40, 42, 20.0, 21.25),
        Step(true, kFly, false, 42, 44, 21.25, 22.25),
        Step(true, kFly, false, 44, 46, 22.25, 23.25),
        Step(true, kFly, false, 46, 48, 23.25, 24.0)};
    ExpectSteps(
        LineupSteps(hand.evidence, settings),
        want,
        "A period is a stoppage before its first faceoff, then play and stoppage in turn; a step runs from "
        "its first instant to the next step's, a segment's first from the segment's start and its last to "
        "the segment's end");
  }
  // How many instants a step holds: the game's instants a second times the step's seconds, to the nearest
  // whole number, the even one of two that are equally near, and one at least.
  const auto in_a_step = [&](double step_seconds) {
    Hand hand;
    hand.Instants(0.25, 0.5, 60).Play(10, 28).Period(10, 28);
    SolverLineupSettings with = settings;
    with.step_seconds = step_seconds;
    const auto steps = LineupSteps(hand.evidence, with);
    // The play stretch's second step is a whole one.
    return steps.at(steps.size() - 2).i1 - steps.at(steps.size() - 2).i0;
  };
  {
    // 60 instants span 29.5 s: two a second to the bit.
    Hand hand;
    hand.Instants(0.25, 0.5, 60);
    Expect(59.0 / (hand.evidence.instant_t.back() - hand.evidence.instant_t.front()) == 2.0, "Two instants a second");
  }
  Expect(in_a_step(1.25) == 2, "2.5 instants a step are 2: the even one of two equally near");
  Expect(in_a_step(1.75) == 4, "3.5 instants a step are 4: the even one");
  Expect(in_a_step(1.26) == 3, "2.52 instants a step are 3");
  Expect(in_a_step(0.2) == 1, "0.4 instants a step are 1: a step holds an instant at least");
  Expect(in_a_step(0.0) == 1, "And so with a step of no length");
  {
    // A single instant has no rate: one instant a second is taken.
    Hand hand;
    hand.Instants(10.5, 0.5, 1).Play(10, 12).Period(10, 12);
    ExpectSteps(
        LineupSteps(hand.evidence, settings),
        {Step(true, kNone, true, 0, 1, 10.0, 12.0)},
        "One instant in all is one step");
    Hand none;
    none.Play(10, 12).Period(10, 12);
    Expect(LineupSteps(none.evidence, settings).empty(), "No instant, no step");
  }
  {
    // An instant at a faceoff's own time is the play's; one at a whistle's own time the stoppage's.
    Hand hand;
    hand.Instants(8.0, 1.0, 9).Play(10, 12).Play(14, 16).Period(10, 16);
    SolverLineupSettings with = settings;
    with.step_seconds = 8.0; // eight instants a step: a segment is one step
    with.pre_period_s = 2.0;
    ExpectSteps(
        LineupSteps(hand.evidence, with),
        {Stop(kNone, true, 0, 2, 8.0, 10.0, 10),
         Step(true, kNone, false, 2, 4, 10.0, 12.0),
         Stop(kFree, false, 4, 6, 12.0, 14.0, 14),
         Step(true, kNone, false, 6, 8, 14.0, 16.0)},
        "A segment's instants are those from its start up to but not including its end; the instant at the "
        "last whistle is no segment's");
  }
  {
    // The free change: the first step of a stoppage whose first instant lies stop_change_after_s after the
    // whistle or later; the last step where none does.
    const auto change_at = [&](double after) {
      Hand hand;
      hand.Instants(0.25, 0.5, 60).Play(4, 10).Play(16, 20).Period(4, 20);
      SolverLineupSettings with = settings;
      with.stop_change_after_s = after;
      std::vector<int64_t> at;
      const auto steps = LineupSteps(hand.evidence, with);
      for (size_t j = 0; j < steps.size(); ++j)
        if (steps[j].before == kFree)
          at.push_back(steps[j].i0);
      return at;
    };
    // The stoppage before the first faceoff (1 to 4, instants 2 to 7, steps from 2, 4 and 6) and the one
    // from 10 to 16 (instants 20 to 31, steps from 20, 22, ..., 30).
    Expect(change_at(1.25) == std::vector<int64_t>({4, 22}), "The step whose first instant is exactly that late");
    Expect(change_at(1.2501) == std::vector<int64_t>({6, 24}), "A little more, and it is the next step");
    Expect(
        change_at(0.25) == std::vector<int64_t>({20}), "The period's first step would have it: nothing has it there");
    Expect(change_at(0.2501) == std::vector<int64_t>({4, 22}), "And the step after the first has it");
    Expect(change_at(100) == std::vector<int64_t>({6, 30}), "Where no step is that late, the stoppage's last");
    Expect(change_at(5.25) == std::vector<int64_t>({6, 30}), "The last step by its own right is the last all the same");
  }
  {
    // A period's stretches are those that start in it, to a millionth of a second.
    Hand hand;
    hand.Instants(0.25, 0.5, 200).Play(20 - 2e-6, 30).Play(40, 50).Play(60 + 2e-6, 70).Period(20, 60);
    const auto steps = LineupSteps(hand.evidence, settings);
    Expect(
        !steps.empty() && steps.front().t0 == 37.0,
        "A stretch that starts two millionths before the period is not its");
    Expect(!steps.empty() && steps.back().t1 == 50.0, "And neither is one that starts two millionths after it");
    Hand at;
    at.Instants(0.25, 0.5, 200).Play(20 - 1e-6, 30).Play(40, 50).Play(60 + 1e-6, 70).Period(20, 60);
    const auto in = LineupSteps(at.evidence, settings);
    Expect(!in.empty() && in.front().t0 == 20 - 1e-6 - 3.0, "One that starts a millionth before it is");
    Expect(!in.empty() && in.back().t1 == 70.0, "And one that starts a millionth after it");
  }
  {
    // Two periods: each begins with its own first step; a period without play has none; play in no period
    // has none.
    Hand hand;
    hand.Instants(0.25, 0.5, 200).Play(10, 14).Play(50, 54).Play(80, 84).Period(10, 14).Period(30, 40).Period(50, 54);
    const auto steps = LineupSteps(hand.evidence, settings);
    std::vector<double> firsts;
    for (const auto& step : steps)
      if (step.first)
        firsts.push_back(step.t0);
    Expect(firsts == std::vector<double>({7.0, 47.0}), "A first step for each period that has play");
    Expect(!steps.empty() && steps.back().t1 == 54.0, "The stretch outside every period has no step");
    Expect(steps.size() == 2 * (3 + 4), "Three steps of stoppage and four of play, twice");
    // The stoppage before a period's first faceoff does not begin before the game.
    Hand early;
    early.Instants(0.25, 0.5, 30).Play(2, 6).Period(2, 6);
    const auto from_zero = LineupSteps(early.evidence, settings);
    Expect(!from_zero.empty() && from_zero.front().t0 == 0.0 && from_zero.front().to_faceoff == 2.0, "It begins at 0");
  }
  {
    // A stoppage without an instant has no step: the period's first step is then the first of the play, and
    // nothing changes before it.
    Hand hand;
    hand.Instants(10.25, 0.5, 20).Play(10, 14).Play(14.1, 18).Period(10, 18);
    const auto steps = LineupSteps(hand.evidence, settings);
    Expect(steps.size() == 8, "Four steps a stretch");
    Expect(
        !steps.empty() && steps.front().play && steps.front().first && steps.front().before == kNone,
        "The first step of the period is a step of play");
    Expect(
        steps.size() == 8 && steps[4].play && steps[4].before == kNone && steps[4].t0 == 14.1,
        "The second stretch begins with no swap");
    Expect(steps.size() == 8 && steps[3].t1 == 14.0, "And the first one's last step ends at its whistle");
  }
}

void TheSum() {
  // A number so large that anything under 128 added to it is lost, and comes back when the number is taken
  // away again: where a sum loses its small values says in which order it was added. Each expectation here
  // is what the measured program's array library answers for the same row.
  const double big = 1152921504606846976.0; // 2 to the 60th
  Expect(big + 127.0 == big && (big + 127.0) - big == 0.0, "A small value added to the large one is lost");
  // A row of ones with other values at some places.
  const auto row = [](size_t count, std::vector<std::pair<size_t, double>> at) {
    std::vector<double> values(count, 1.0);
    for (const auto& value : at)
      values[value.first] = value.second;
    return values;
  };
  const auto sum = [](const std::vector<double>& values) { return LineupSum(values.data(), values.size()); };
  {
    // Under eight values: one after the other.
    Expect(
        sum({big, 1, 1, 1, 1, -big, 4}) == 4.0,
        "Seven values are added in order: the ones beside the large one are lost");
    Expect(sum({}) == 0.0 && sum({big}) == big && sum({1, 2}) == 3.0, "None is 0, one is itself");
  }
  {
    // Eight to 128: eight interleaved partial sums. Values eight places apart share one, so the large
    // value and its opposite cancel there and the ones of the other seven are kept.
    Expect(sum(row(16, {{3, big}, {11, -big}})) == 14.0, "Sixteen values: each with the one eight places on");
    Expect(sum(row(16, {{0, big}, {8, -big}})) == 14.0, "And so the first with the ninth");
    Expect(
        sum(row(24, {{0, big}, {16, -big}})) == 21.0,
        "24 values: the first with the 17th, and the ninth between them is lost");
    // The partial sums are added in pairs: the first with the second and the third with the fourth, those
    // two, the same of the other four, and the two halves.
    Expect(sum({big, -big, 1, 1, 1, 1, 1, 1}) == 6.0, "The first two partial sums are added first: nothing is lost");
    Expect(
        sum({big, 1, -big, 1, 1, 1, 1, 1}) == 4.0,
        "Then the first pair with the second: the two ones beside them are lost");
    Expect(sum({big, 1, 1, 1, -big, 1, 1, 1}) == 0.0, "Then the two halves: three ones are lost in each");
    // The values past the last whole eight are added in order, after the eights.
    Expect(
        sum(row(11, {{8, big}, {10, -big}})) == 0.0,
        "Eleven values: the eight and the ninth to eleventh in order, all lost");
    Expect(
        sum(row(11, {{0, big}, {8, -big}})) == 2.0,
        "The ninth value is added after the eight, not into the first partial sum");
    Expect(sum(row(15, {{0, big}, {8, -big}})) == 6.0, "Nor is it with fifteen values");
    Expect(sum(row(23, {{0, big}, {16, -big}})) == 6.0, "Nor the 17th with 23");
    Expect(
        sum(row(20, {{0, big}, {8, -big}, {16, 0.5}})) == 17.5,
        "With twenty, the ninth is, and the last four come after");
    Expect(sum(row(9, {{0, big}, {8, -big}})) == 0.0, "Nine values: eight, and one after them");
  }
  {
    // 128 values are still eight partial sums; 129 are two halves, the first of 64.
    Expect(sum(row(128, {{5, big}, {125, -big}})) == 112.0, "128 values: value 5 and value 125 share a partial sum");
    Expect(sum(row(129, {{5, big}, {125, -big}})) == 0.0, "129 values: they are in two halves, and everything is lost");
    Expect(sum(row(129, {{5, big}, {61, -big}})) == 121.0, "Value 5 and value 61 share one in the first half of 64");
    Expect(sum(row(129, {{64, big}, {128, -big}})) == 64.0, "The second half of 65 is 64 in eights and one after them");
    // 300 values: halves of 144 and 156; the first is cut again into 72 and 72, the second into 72 and 84.
    Expect(
        sum(row(300, {{0, big}, {64, -big}})) == 291.0,
        "300 values: value 0 and value 64 share a partial sum of the first 72");
    Expect(sum(row(300, {{0, big}, {72, -big}})) == 156.0, "Value 72 begins the second 72");
    Expect(sum(row(300, {{0, big}, {136, -big}})) == 156.0, "And value 136 lies in it");
    Expect(
        sum(row(300, {{144, big}, {208, -big}})) == 291.0,
        "Value 144 begins the second half, whose first part is 72 too");
    Expect(sum(row(300, {{144, big}, {216, -big}})) == 144.0, "And value 216 its second part");
  }
}

void TheAgeTable() {
  // Values that are whole 64ths, so that every line between two knots is exact.
  const SolverAgeTable knots = {{{4.0, 0.25}}, {{8.0, 0.75}}, {{16.0, 0.5}}};
  const std::vector<double> table = LineupAgeTable(knots);
  Expect(table.size() == 900 && kSolverLineupAges == 900, "A value a whole second up to 900");
  Expect(table[0] == 0.25 && table[3] == 0.25, "Before the first knot, its value");
  Expect(table[4] == 0.25 && table[8] == 0.75 && table[16] == 0.5, "At a knot, its value");
  Expect(table[5] == 0.375 && table[6] == 0.5 && table[7] == 0.625, "Between two knots, on the line between them");
  Expect(table[12] == 0.625 && table[15] == 0.53125, "And on the next line");
  Expect(table[17] == 0.5 && table[899] == 0.5, "After the last knot, its value");
  const std::vector<double> one = LineupAgeTable({{{20.0, 0.3}}});
  Expect(one[0] == 0.3 && one[20] == 0.3 && one[899] == 0.3, "One knot is one value");
  // Knots between two whole seconds: the line is read at the whole seconds.
  const std::vector<double> between = LineupAgeTable({{{0.5, 0.25}}, {{2.5, 0.75}}});
  Expect(
      between[0] == 0.25 && between[1] == 0.375 && between[2] == 0.625 && between[3] == 0.75, "Knots at half seconds");
  // The model's own first table at a few ages, by its arithmetic.
  const std::vector<double> leave = LineupAgeTable(model.lineup.stop_leave_by_age);
  Expect(
      leave[0] == 0.078 && leave[5] == 0.078 && leave[150] == 0.725 && leave[899] == 0.725,
      "The model's table at its ends");
  Expect(leave[10] == (0.148 - 0.078) / (15.0 - 5.0) * (10.0 - 5.0) + 0.078, "And between its first two knots");
  // Three ages that were looked for: at each the slope times the seconds, fused into the sum after it, gives
  // another double than the product and the sum each by itself, which is what the measured program's
  // interpolation gives.
  Expect(
      leave[14] == (0.148 - 0.078) / (15.0 - 5.0) * (14.0 - 5.0) + 0.078 &&
          leave[18] == (0.339 - 0.148) / (25.0 - 15.0) * (18.0 - 15.0) + 0.148 &&
          leave[30] == (0.511 - 0.339) / (37.5 - 25.0) * (30.0 - 25.0) + 0.339,
      "At 14, 18 and 30 s: the slope times the seconds, then the knot's value added");
  Expect(
      leave[38] == (0.675 - 0.511) / (52.5 - 37.5) * (38.0 - 37.5) + 0.511, "And just after a knot at a half second");
}

// The sets of `size` of `players`, in the order of their members, made here by counting.
std::vector<std::vector<uint8_t>> SetsOf(size_t players, size_t size) {
  std::vector<std::vector<uint8_t>> sets;
  for (uint32_t mask = 0; mask < (1u << players); ++mask) {
    std::vector<uint8_t> set;
    for (size_t p = 0; p < players; ++p)
      if ((mask >> p) & 1u)
        set.push_back(static_cast<uint8_t>(p));
    if (set.size() == size)
      sets.push_back(set);
  }
  std::sort(sets.begin(), sets.end());
  return sets;
}

void TheLattice() {
  Expect(
      SolverLineupLattice::kOnIce == 5 && SolverLineupLattice::kMostPlayers == 25,
      "Five on the ice, 25 players at most");
  {
    const SolverLineupLattice five(5);
    Expect(
        five.players() == 5 && five.sets() == 1 && five.fours() == 5 && five.supersets() == 1,
        "Five players are one set");
    Expect(five.Members(0) == (std::array<uint8_t, 5>{0, 1, 2, 3, 4}), "All five");
    // Without its first member the set is {1,2,3,4}, the last of the sets of four.
    Expect(five.Without(0, 0) == 4 && five.Without(0, 4) == 0, "The sets of four, in their order");
    Expect(five.Superset(4, 0) == 0 && five.Extra(4, 0) == 0 && five.Extra(0, 0) == 4, "Each has the one set above it");
  }
  for (const size_t players : {size_t{6}, size_t{7}, size_t{9}, size_t{12}}) {
    const SolverLineupLattice lattice(players);
    const auto fives = SetsOf(players, 5), fours = SetsOf(players, 4);
    const std::string of = std::to_string(players) + " players: ";
    Expect(lattice.sets() == fives.size() && lattice.fours() == fours.size(), of + "as many sets as there are");
    Expect(lattice.supersets() == players - 4, of + "a set of four has a superset for each player it lacks");
    bool members = true, has = true, without = true;
    for (size_t set = 0; set < fives.size() && set < lattice.sets(); ++set) {
      for (size_t j = 0; j < 5; ++j) {
        members = members && lattice.Members(set)[j] == fives[set][j];
        std::vector<uint8_t> four = fives[set];
        four.erase(four.begin() + static_cast<int64_t>(j));
        without = without && fours[lattice.Without(set, j)] == four;
      }
      for (size_t p = 0; p < players; ++p)
        has = has && lattice.Has(set, p) == (std::find(fives[set].begin(), fives[set].end(), p) != fives[set].end());
    }
    Expect(members, of + "the sets stand in the order of their members");
    Expect(has, of + "who is in a set");
    Expect(without, of + "a set without its j-th member is that set of four");
    // The supersets of a set of four: first the sets that lose their first member to it, in the sets'
    // order, then those that lose their second, and so on.
    bool order = true;
    for (size_t four = 0; four < fours.size() && four < lattice.fours(); ++four) {
      std::vector<std::pair<uint32_t, uint8_t>> want;
      for (size_t j = 0; j < 5; ++j)
        for (size_t set = 0; set < fives.size(); ++set) {
          std::vector<uint8_t> rest = fives[set];
          rest.erase(rest.begin() + static_cast<int64_t>(j));
          if (rest == fours[four])
            want.emplace_back(static_cast<uint32_t>(set), fives[set][j]);
        }
      order = order && want.size() == lattice.supersets();
      for (size_t m = 0; order && m < want.size(); ++m)
        order = lattice.Superset(four, m) == want[m].first && lattice.Extra(four, m) == want[m].second;
    }
    Expect(order, of + "a set of four's supersets, in their order, with the member each has more");
  }
  {
    // Six players by hand: set i lacks player 5 - i.
    const SolverLineupLattice six(6);
    Expect(six.Members(1) == (std::array<uint8_t, 5>{0, 1, 2, 3, 5}), "The second set of six players");
    Expect(six.Members(5) == (std::array<uint8_t, 5>{1, 2, 3, 4, 5}), "And the last");
    // {1,2,3,4} is the eleventh set of four. Above it: {0,1,2,3,4}, which loses its first member to it,
    // then {1,2,3,4,5}, which loses its last.
    Expect(six.Without(0, 0) == 10 && six.Without(5, 4) == 10, "Two sets lose a member to {1,2,3,4}");
    Expect(six.Superset(10, 0) == 0 && six.Extra(10, 0) == 0, "The one that loses its first member comes first");
    Expect(six.Superset(10, 1) == 5 && six.Extra(10, 1) == 5, "Then the one that loses its last");
    // {2,3,4,5} is the last. Above it: {0,2,3,4,5} and {1,2,3,4,5}, which both lose their first member:
    // in the sets' order.
    Expect(
        six.Superset(14, 0) == 4 && six.Extra(14, 0) == 0 && six.Superset(14, 1) == 5 && six.Extra(14, 1) == 1,
        "Two that lose the same member stand in the sets' order");
  }
  {
    const SolverLineupLattice most(25);
    Expect(most.sets() == 53130 && most.fours() == 12650, "25 players are 53,130 sets");
    Expect(most.Members(53129) == (std::array<uint8_t, 5>{20, 21, 22, 23, 24}), "The last holds the last five");
    Expect(most.Has(53129, 24) && !most.Has(53129, 19) && most.Has(0, 0) && !most.Has(0, 5), "With a player 24");
  }
}

void TheSwap() {
  const SolverLineupLattice six(6);
  const auto free = [](uint32_t, uint8_t) { return 0.0; };
  std::vector<uint32_t> source;
  const std::vector<uint32_t> own = {0, 1, 2, 3, 4, 5};
  {
    // A swap costs 1 and nothing else: nobody swaps, since no set is worth 1 more than another.
    std::vector<double> value = {0.0, 0.5, 0.0, 0.25, 0.0, 0.75};
    const std::vector<double> before = value;
    six.Swap(&value, 1.0, free, free, &source);
    Expect(value == before && source == own, "No swap where none pays");
    // A swap costs nothing: each set takes the best set's value, which is one swap away from every set of
    // six players, and that set is its source.
    six.Swap(&value, 0.0, free, free, &source);
    Expect(value == std::vector<double>(6, 0.75), "A free swap takes each set to the best one's value");
    Expect(source == std::vector<uint32_t>({5, 5, 5, 5, 5, 5}), "From the best one; the best one from itself");
  }
  {
    // A value that only equals a set's own is not taken: the set stays its own source.
    std::vector<double> value(6, 1.0);
    six.Swap(&value, 0.0, free, free, &source);
    Expect(value == std::vector<double>(6, 1.0) && source == own, "A swap that gains nothing is no swap");
    // One that gains the least there is, is.
    value = {1.0, 1.0, 1.0, 1.0, 1.0, 1.0 + 1e-15};
    six.Swap(&value, 0.0, free, free, &source);
    Expect(source == std::vector<uint32_t>({5, 5, 5, 5, 5, 5}), "A swap that gains a little is one");
  }
  {
    // The cost of leaving is the leaving member's in the set he leaves. Leaving set 0 is free for player 4
    // alone; from set 0, set 1 ({0,1,2,3,5}) is reached by player 4 leaving and player 5 entering.
    std::vector<double> value = {5.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    const auto out = [](uint32_t set, uint8_t player) { return set == 0 && player != 4 ? 10.0 : 0.0; };
    six.Swap(&value, 0.5, out, free, &source);
    Expect(
        value == std::vector<double>({5.0, 4.5, 0.0, 0.0, 0.0, 0.0}),
        "Only the set that player 4 leaves for is reached");
    Expect(source == std::vector<uint32_t>({0, 0, 2, 3, 4, 5}), "From set 0");
  }
  {
    // The cost of entering is read in the set the swap comes from.
    std::vector<double> value = {5.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    const auto in = [](uint32_t set, uint8_t player) { return set == 0 && player == 5 ? 1.0 : 100.0; };
    six.Swap(&value, 0.0, free, in, &source);
    Expect(
        value == std::vector<double>({5.0, 4.0, 4.0, 4.0, 4.0, 4.0}),
        "Player 5 enters from set 0 into every other set");
    Expect(source == std::vector<uint32_t>({0, 0, 0, 0, 0, 0}), "Each from set 0");
  }
  {
    // Two supersets of a set of four that are equally good: the first in the supersets' order is the
    // source. {1,2,3,4} is below set 0 (first) and set 5; with every value equal and entering priced by
    // the source, the source shows in what a set gains.
    std::vector<double> value = {1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
    const auto in = [](uint32_t set, uint8_t) { return -1.0 - 0.125 * static_cast<double>(set); };
    six.Swap(&value, 0.0, free, in, &source);
    // Every set of four has two supersets, both worth 1: its source is the first of them. A set then gains
    // most through the member whose set of four came from the highest set. The first supersets, member by
    // member:
    //   set 0 {0,1,2,3,4}: sets 0, 0, 0, 0, 0   (it loses each member before the other superset loses its 5)
    //   set 1 {0,1,2,3,5}: sets 1, 1, 1, 1, 0   ({0,1,2,5} is below sets 1 and 2, which both lose their
    //                                            fourth member: the earlier set; {0,1,2,3} below 0 and 1)
    //   set 2 {0,1,2,4,5}: sets 2, 2, 2, 1, 0
    //   set 3 {0,1,3,4,5}: sets 3, 3, 2, 1, 0
    //   set 4 {0,2,3,4,5}: sets 4, 3, 2, 1, 0
    //   set 5 {1,2,3,4,5}: sets 4, 3, 2, 1, 0   ({2,3,4,5} is below sets 4 and 5, which both lose their
    //                                            first member)
    Expect(
        value == std::vector<double>({2.0, 2.125, 2.25, 2.375, 2.5, 2.5}),
        "Of two supersets that are equally good the first in their order is the source");
    Expect(
        source == std::vector<uint32_t>({0, 1, 2, 3, 4, 4}), "A set that swaps a member for himself is its own source");
  }
  {
    // Ties, counted out. All values 0, leaving and entering free, a swap pays 1 (it costs -1).
    std::vector<double> value(6, 0.0);
    six.Swap(&value, -1.0, free, free, &source);
    Expect(value == std::vector<double>(6, 1.0), "Every set gains the 1");
    // Each set's first member gives the source: the first superset of the set without him.
    //   set 0 {0,1,2,3,4} without 0 = {1,2,3,4}: supersets set 0 (loses its first), set 5: source 0
    //   set 1 {0,1,2,3,5} without 0 = {1,2,3,5}: supersets set 1 (first member), set 5 (fifth): source 1
    //   set 5 {1,2,3,4,5} without 1 = {2,3,4,5}: supersets set 4 {0,2,3,4,5} (first member), set 5 (first
    //     member too, later in the sets' order): source 4
    Expect(source == std::vector<uint32_t>({0, 1, 2, 3, 4, 4}), "Of equal sources the first member's first superset");
  }
  {
    // The largest over a set's members, the first of equals: here the second and the fourth member gain
    // the same and more than the others.
    std::vector<double> value(6, 0.0);
    // Set 5's members come from the sets 4, 3, 2, 1, 0 (above). Its second member, player 2, gains 1 by
    // entering from set 3, and its fourth, player 4, by entering from set 1.
    const auto in = [](uint32_t set, uint8_t player) {
      return (set == 3 && player == 2) || (set == 1 && player == 4) ? -1.0 : 0.0;
    };
    six.Swap(&value, 0.0, free, in, &source);
    Expect(value[5] == 1.0 && source[5] == 3, "Of two members who gain the same, the earlier one's source");
  }
}

// ---- The decoder on games made by hand.

// The members of a team's set at a step of a round, as the numbers or placeholders they are.
std::vector<std::string> SetAt(const SolverLineupTrace& trace, size_t team, size_t round, size_t step) {
  const auto& traced = trace.teams[team];
  const SolverLineupLattice lattice(traced.players.size());
  std::vector<std::string> names;
  for (const uint8_t player : lattice.Members(traced.rounds[round].decoded.at(step)))
    names.push_back(traced.players[player]);
  return names;
}

void TheAnswer() {
  const SolverLineupSettings settings = lineup_baseline;
  {
    // Nobody to place, or no instant: the decoder has no answer.
    Hand none;
    none.Instants(0.25, 0.5, 100).Play(10, 40).Period(10, 40).Goalie(kA, 30);
    const SolverLineup lineup = none.Solve(settings);
    Expect(!lineup.ran && lineup.stays.empty(), "Without a skater the decoder has no answer; a goalie is none");
    Hand blind;
    blind.Play(10, 40).Period(10, 40).Skaters(kA, {11, 12, 13, 14, 15});
    const SolverLineup unseen = blind.Solve(settings);
    Expect(!unseen.ran && unseen.stays.size() == 5, "Without an instant it has none either");
    // With both and without play it has one: nobody is shown.
    Hand idle;
    idle.Instants(0.25, 0.5, 100).Skaters(kA, {11, 12, 13, 14, 15});
    SolverLineupTrace trace;
    const SolverLineup still = idle.Solve(settings, &trace);
    bool nobody = still.stays.size() == 5;
    for (const auto& stays : still.stays)
      nobody = nobody && stays.empty();
    Expect(still.ran && nobody && trace.steps.empty(), "Without play it has an answer: nobody is on");
    // One skater and one instant are enough for that.
    Hand least;
    least.Instants(0.25, 0.5, 1).Skaters(kB, {7});
    const SolverLineup one = least.Solve(settings);
    Expect(one.ran && one.stays.size() == 1 && one.stays[0].empty(), "One skater and one instant: an answer");
  }
  {
    // A team of exactly five is on from the first step of a period to its last, and so is a team of three
    // with its two placeholders. The stays are a period each.
    Hand hand;
    hand.Instants(0.25, 0.5, 250).Play(30, 50).Play(60, 70).Play(100, 120).Period(30, 70).Period(100, 120);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Goalie(kA, 30).Skaters(kB, {7, 21, 22}).Goalie(kB, 1);
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    Expect(lineup.ran && lineup.stays.size() == 8, "A stay list for each skater of both teams, none for a goalie");
    // Three decodes of each team, each with a set for every step and two scores for each of the two periods.
    bool thrice = !trace.steps.empty();
    for (const auto& team : trace.teams)
      for (const auto& round : team.rounds)
        thrice =
            thrice && round.decoded.size() == trace.steps.size() && round.best.size() == 2 && round.total.size() == 2;
    Expect(thrice, "Two teams, and three decodes of each: a set for every step and a score for each period");
    bool whole = lineup.stays.size() == 8;
    for (const auto& stays : lineup.stays)
      whole = whole && stays.size() == 2 && stays[0].start == 10.0 && stays[0].end == 70.0 && stays[1].start == 80.0 &&
          stays[1].end == 120.0;
    Expect(whole, "Each is on from twenty seconds before a period's first faceoff to its last whistle");
    Expect(lineup.left_out[0].empty() && lineup.left_out[1].empty(), "Nobody is left out");
    Expect(
        trace.teams[0].players == std::vector<std::string>({"11", "12", "13", "14", "15"}) &&
            trace.teams[1].players == std::vector<std::string>({"7", "21", "22", "x0", "x1"}),
        "A team of three has two placeholders");
    Expect(
        trace.vocabulary == std::vector<std::string>({"7", "11", "12", "13", "14", "15", "21", "22", "x0", "x1"}),
        "The texts: the one-digit numbers first, each kind by value, the placeholders last");
    Expect(trace.channels.empty() && trace.events.empty(), "Nothing was read: no channel, no event");
    // The masks the vote takes: second s is covered when start <= s + 0.5 < end.
    const std::vector<bool> mask = SecondsMask(lineup.stays[0], SolverSeconds(hand.evidence.instant_t));
    Expect(
        mask.size() == 126 && !mask[9] && mask[10] && mask[69] && !mask[70] && !mask[79] && mask[80] && mask[119] &&
            !mask[120],
        "The stays as seconds");
  }
  {
    // Six skaters of whom five are read all the time: those five are on, the sixth never.
    Hand hand;
    hand.Instants(0.25, 0.5, 200).Play(30, 90).Period(30, 90);
    hand.Skaters(kA, {11, 12, 13, 14, 15, 16}).Skaters(kB, {31, 32, 33, 34, 35});
    const char* read[] = {"11", "12", "13", "15", "16"};
    for (size_t i = 0; i < 200; ++i)
      hand.Seen(i, kA, read[i % 5]);
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    Expect(lineup.stays[3].empty(), "The skater who is never read has no stay");
    bool on = true;
    for (const size_t s : {size_t{0}, size_t{1}, size_t{2}, size_t{4}, size_t{5}})
      on = on && lineup.stays[s].size() == 1 && lineup.stays[s][0].start == 10.0 && lineup.stays[s][0].end == 90.0;
    Expect(on, "The five who are read are on throughout");
    Expect(trace.channels == std::vector<std::string>({"stock"}), "The stock reader is the one channel");
    Expect(
        SetAt(trace, 0, 2, 0) == std::vector<std::string>({"11", "12", "13", "15", "16"}),
        "The third decode's set at the first step");
  }
}

void TheLineChange() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0; // four instants a step
  // Ten skaters in two lines, no number of one line a digit away from a number of the other. A period whose
  // stoppage before the faceoff is ten steps and whose play is ten. In the first step every look reads a
  // number of the first line; from the second step on, of the second. The free change stands before the
  // second step: the whole line changes there, five swaps in a row, and the walk back from the period's
  // end has to pass that step and no other.
  Hand hand;
  hand.Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
  hand.Skaters(kA, {11, 22, 33, 44, 55, 60, 66, 77, 88, 99}).Skaters(kB, {71, 72, 73, 74, 75});
  const char* first_line[] = {"11", "22", "33", "44", "55"};
  const char* second_line[] = {"60", "66", "77", "88", "99"};
  for (size_t i = 20; i < 100; ++i)
    for (size_t k = 0; k < 5; ++k)
      hand.Seen(i, kA, i < 24 ? first_line[k] : second_line[k]);
  SolverLineupTrace trace;
  const SolverLineup lineup = hand.Solve(settings, &trace);
  Expect(
      trace.steps.size() == 20 && trace.steps[1].before == kFree && trace.steps[2].before == kNone &&
          trace.steps[10].before == kNone && trace.steps[11].before == kFly,
      "The free change stands before the second step, nothing before the others of the stoppage");
  for (size_t round = 0; round < 3; ++round) {
    const auto& decoded = trace.teams[0].rounds[round].decoded;
    bool second = decoded.size() == 20;
    for (size_t j = 1; second && j < 20; ++j)
      second = decoded[j] == 251;
    Expect(
        second && decoded[0] == 0,
        "Decode " + std::to_string(round + 1) +
            ": the first line in the first step, the second line from the free change on");
  }
  bool first = true, second = true;
  for (size_t s = 0; s < 5; ++s)
    first = first && lineup.stays[s].size() == 1 && lineup.stays[s][0].start == 10.0 && lineup.stays[s][0].end == 12.25;
  for (size_t s = 5; s < 10; ++s)
    second =
        second && lineup.stays[s].size() == 1 && lineup.stays[s][0].start == 12.25 && lineup.stays[s][0].end == 50.0;
  Expect(first, "The first line's stays end where the second step begins");
  Expect(second, "And the second line's begin there and last to the whistle");
}

void ThePeriods() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0; // four instants a step
  settings.pre_period_s = 0.0; // a period begins at its first faceoff
  {
    // Two periods of one step each, six skaters, nothing read: every set scores alike, and the first of the
    // sets, the roster's first five, is each period's.
    Hand hand;
    hand.Instants(0.25, 0.5, 100).Play(30, 31).Play(40, 41).Period(30, 31).Period(40, 41);
    hand.Skaters(kA, {11, 22, 33, 44, 55, 60}).Skaters(kB, {71, 72, 73, 74, 75});
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    Expect(
        trace.steps.size() == 2 && trace.steps[0].first && trace.steps[1].first && trace.steps[0].play &&
            trace.steps[1].play,
        "Two periods of one step each: both steps are a period's first");
    for (size_t round = 0; round < 3; ++round) {
      const auto& traced = trace.teams[0].rounds[round];
      Expect(
          traced.decoded == std::vector<uint32_t>({0, 0}),
          "Decode " + std::to_string(round + 1) + ": where every set scores alike a period's set is the first");
      Expect(
          traced.best == std::vector<double>({0.0, 0.0}) && traced.total == std::vector<double>({0.0, 0.0}),
          "Decode " + std::to_string(round + 1) + ": nothing read and one step: every set ends at 0");
    }
    bool five = true;
    for (size_t s = 0; s < 5; ++s)
      five = five && lineup.stays[s].size() == 2 && lineup.stays[s][0].start == 30.0 &&
          lineup.stays[s][0].end == 31.0 && lineup.stays[s][1].start == 40.0 && lineup.stays[s][1].end == 41.0;
    Expect(five && lineup.stays[5].empty(), "The first five are on in both periods, a stay each; the sixth never");
  }
  {
    // A period of fifteen steps in which the first five are read at every instant, then a period of one step
    // in which the sixth alone is read. No number is a digit away from another, and the first five are read
    // equally often, so in the first decode they are worth the same: in the one step the sixth is on, and
    // the five sets that hold him score alike, of which the first has the roster's first four. Nothing of
    // the first period's score reaches the second: there the first five lead by all their reads.
    Hand hand;
    hand.Instants(0.25, 0.5, 200).Play(30, 60).Play(80, 82).Period(30, 60).Period(80, 82);
    hand.Skaters(kA, {11, 22, 33, 44, 55, 60}).Skaters(kB, {71, 72, 73, 74, 75});
    const char* first_line[] = {"11", "22", "33", "44", "55"};
    for (size_t i = 60; i < 120; ++i)
      for (const char* number : first_line)
        hand.Seen(i, kA, number);
    for (size_t i = 160; i < 164; ++i)
      for (size_t k = 0; k < 3; ++k)
        hand.Seen(i, kA, "60");
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    bool cut = trace.steps.size() == 16 && trace.steps[0].first && trace.steps[15].first;
    for (size_t j = 1; cut && j < 15; ++j)
      cut = !trace.steps[j].first;
    Expect(cut, "Sixteen steps: fifteen of the first period, one of the second");
    const SolverLineupLattice lattice(6);
    for (size_t round = 0; round < 3; ++round) {
      const auto& decoded = trace.teams[0].rounds[round].decoded;
      bool first_five = decoded.size() == 16;
      for (size_t j = 0; first_five && j < 15; ++j)
        first_five = decoded[j] == 0;
      Expect(first_five, "Decode " + std::to_string(round + 1) + ": the first five throughout the first period");
      Expect(
          decoded.size() == 16 && lattice.Has(decoded[15], 5),
          "Decode " + std::to_string(round + 1) + ": the sixth in the second period's one step");
      Expect(
          trace.teams[0].rounds[round].best.size() == 2 && trace.teams[0].rounds[round].total.size() == 2,
          "Decode " + std::to_string(round + 1) + ": a best score and a sum of scores for each period");
    }
    Expect(
        trace.teams[0].rounds[0].decoded.size() == 16 && trace.teams[0].rounds[0].decoded[15] == 1,
        "The first decode: of the equal sets with the sixth, the first");
    Expect(
        lineup.stays[5].size() == 1 && lineup.stays[5][0].start == 80.0 && lineup.stays[5][0].end == 82.0,
        "The sixth's one stay is the second period");
    bool first = true;
    for (size_t s = 0; s < 5; ++s)
      first = first && !lineup.stays[s].empty() && lineup.stays[s][0].start == 30.0 && lineup.stays[s][0].end == 60.0;
    Expect(first, "Each of the first five has the first period as a stay: no stay runs on into the next period");
  }
  {
    // A period inside another: the stretch of play from 60 to 70 starts in both, and its instants, with
    // those of the stoppage before it, belong to the later period's steps, which come after all of the first
    // period's. So the looks at 60 to 70 lie in later steps than the looks at 90 to 95, and the events of a
    // step are not those of neighbouring looks. Each of the first five is read at every instant of the
    // first two stretches; in the third, the sixth is read in the first's place.
    SolverLineupSettings baseline = lineup_baseline;
    baseline.step_seconds = 2.0;
    Hand hand;
    hand.Instants(0.25, 0.5, 200).Play(30, 40).Play(60, 70).Play(90, 95).Period(10, 100).Period(55, 75);
    hand.Skaters(kA, {11, 12, 13, 14, 15, 16}).Skaters(kB, {31, 32, 33, 34, 35});
    for (size_t i = 60; i < 190; ++i) {
      if ((i >= 80 && i < 120) || (i >= 140 && i < 180))
        continue;
      for (const char* number : {"12", "13", "14", "15"})
        hand.Seen(i, kA, number);
      hand.Seen(i, kA, i < 180 ? "11" : "16");
    }
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(baseline, &trace);
    bool cut = trace.steps.size() == 58 && trace.steps[0].first && trace.steps[43].first;
    for (size_t j = 1; cut && j < 58; ++j)
      cut = j == 43 || !trace.steps[j].first;
    Expect(cut, "43 steps of the outer period, then 15 of the inner");
    Expect(
        trace.events.size() == 250 && trace.events[0].step == 10 && trace.events[99].step == 14 &&
            trace.events[100].step == 53 && trace.events[199].step == 57 && trace.events[200].step == 40 &&
            trace.events[249].step == 42,
        "The events in their looks' order: the looks at 60 to 70 lie in the inner period's steps");
    const SolverLineupLattice lattice(6);
    for (size_t round = 0; round < 3; ++round) {
      const auto& decoded = trace.teams[0].rounds[round].decoded;
      bool outer = decoded.size() == 58, inner = decoded.size() == 58;
      for (size_t j = 0; outer && j < 15; ++j)
        outer = decoded[j] == 0;
      for (size_t j = 40; outer && j < 43; ++j)
        outer = decoded[j] == 5;
      for (size_t j = 43; inner && j < 58; ++j)
        inner = decoded[j] == 0;
      Expect(
          outer,
          "Decode " + std::to_string(round + 1) +
              ": the outer period begins with the first five and ends with the sixth in the first's place");
      Expect(inner, "Decode " + std::to_string(round + 1) + ": the inner period has the first five throughout");
    }
    Expect(
        !lineup.stays[5].empty() && lineup.stays[5].back().end == 95.0,
        "The sixth's last stay runs to the outer period's last whistle");
  }
}

void TheEvents() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0; // four instants a step
  // Team A lists 7, 11, 12, 13, 14 and a goalie 30; team B lists 11, 21, 22, 23, 24. An instant every half
  // second; the period's steps cover instants 20 to 99.
  const auto game = [](Hand* hand) {
    hand->Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
    hand->Skaters(kA, {7, 11, 12, 13, 14}).Goalie(kA, 30).Skaters(kB, {11, 21, 22, 23, 24});
  };
  {
    Hand hand;
    game(&hand);
    hand.Look(10).Read("11", 0.9); // look 0: before the period's first step: no event
    hand.Look(20).Read("11", 0.65); // look 1: at the floor: an event
    hand.Look(20).Read("12", 0.6499); // look 2: under the floor: none
    hand.Look(21).Read("30", 0.9); // look 3: a goalie's number is no text of the vocabulary
    hand.Look(22).Read("07", 0.9); // look 4: 07 is not 7
    hand.Look(23).Read("7", 0.9); // look 5: 7 is
    hand.Look(24).Read("99", 0.9); // look 6: nobody's number
    hand.Look(25); // look 7: nothing read
    hand.Look(26, 3.0).Read("21", 0.9); // look 8: the other team's number is an event too
    hand.Look(99).Read("24", 0.9); // look 9: the last instant of the last step
    hand.Look(100).Read("24", 0.9); // look 10: after it: none
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    std::vector<std::vector<int64_t>> events;
    for (const auto& event : trace.events)
      events.push_back({event.look, event.channel, event.text, event.step});
    // Texts: 7, 11, 12, 13, 14, 21, 22, 23, 24. Steps of four instants from instant 20.
    Expect(
        events == std::vector<std::vector<int64_t>>({{1, 0, 1, 0}, {5, 0, 0, 0}, {8, 0, 5, 1}, {9, 0, 8, 19}}),
        "An event is a look inside a step whose read, from the floor on, is a skater's number of either team");
    Expect(trace.steps.size() == 20 && trace.steps.front().i0 == 20 && trace.steps.back().i1 == 100, "The steps");
    Expect(
        trace.events.size() == 4 && trace.events[0].weight_a == 0.5 &&
            trace.events[2].weight_a == 1.0 / (1.0 + std::exp(-3.0)),
        "An event's weight for team A is how probably its look's sweater is A's");
  }
  {
    // A skater who wears 0 is read as 0 and as nothing else: not as 00, not as 07, not as no text at all.
    Hand hand;
    hand.Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
    hand.Skaters(kA, {0, 11, 12, 13, 14}).Skaters(kB, {21, 22, 23, 24, 25});
    hand.front.reads[0].floor = 0.0; // so that a look without a text counts as a read of it
    hand.Look(20).Read("00", 0.9);
    hand.Look(21).Read("07", 0.9);
    hand.Look(22);
    hand.Look(23).Read("0", 0.9);
    hand.Look(24).Read("0", 0.0);
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(
        trace.events.size() == 2 && trace.events[0].look == 3 && trace.events[0].text == 0 && trace.events[1].look == 4,
        "A text that spells no number is nobody's, a 0 among the numbers or not");
    Expect(trace.vocabulary.front() == "0", "0 is a text");
    // And a look whose read does not reach the floor is no read of 0 either.
    Hand floored;
    floored.Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
    floored.Skaters(kA, {0, 11, 12, 13, 14}).Skaters(kB, {21, 22, 23, 24, 25});
    floored.Look(20).Read("0", 0.9);
    floored.Look(21).Read("11", 0.5);
    floored.Look(22);
    SolverLineupTrace under;
    floored.Solve(settings, &under);
    Expect(
        under.events.size() == 1 && under.events[0].look == 0 && under.events[0].text == 0,
        "A read under the floor, and no read at all, are no event where a skater wears 0");
  }
  {
    // A reader that reads nothing at its floor is no channel; one that reads anything is, whatever it reads.
    Hand hand;
    game(&hand);
    hand.Second(true);
    hand.Look(30).Read("11", 0.9).Read("11", 0.79, "pinned");
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(trace.channels == std::vector<std::string>({"stock"}), "The second reader read nothing at its floor");
    Hand both;
    game(&both);
    both.Second(true);
    both.Look(30).Read("11", 0.9).Read("99", 0.8, "pinned");
    both.Look(31).Read("12", 0.9).Read("12", 0.9, "pinned");
    SolverLineupTrace two;
    both.Solve(settings, &two);
    Expect(
        two.channels == std::vector<std::string>({"pinned", "stock"}), "A read of nobody's number makes it a channel");
    std::vector<std::vector<int64_t>> events;
    for (const auto& event : two.events)
      events.push_back({event.look, event.channel, event.text});
    Expect(
        events == std::vector<std::vector<int64_t>>({{0, 1, 1}, {1, 0, 2}, {1, 1, 2}}),
        "The events by look, and of one look by channel, in the readers' order");
    Hand after;
    game(&after);
    after.Second(false);
    after.Look(31).Read("12", 0.9).Read("12", 0.9, "pinned");
    SolverLineupTrace other;
    after.Solve(settings, &other);
    Expect(
        other.channels == std::vector<std::string>({"stock", "pinned"}),
        "The channels in the order the readers are in use");
  }
}

void TheLookAlikes() {
  SolverLineupSettings settings = lineup_baseline;
  // What a player on the ice is read as, beside his own number. Team A wears 7, 10, 17, 18, 27 and 71; team
  // B 1, 77 and 88, and has two placeholders.
  Hand hand;
  hand.Second(false);
  hand.Instants(0.25, 0.5, 60).Play(10, 20).Period(10, 20);
  hand.Skaters(kA, {7, 10, 17, 18, 27, 71}).Skaters(kB, {1, 77, 88});
  hand.Look(5).Read("17", 0.9).Read("17", 0.9, "pinned");
  SolverLineupTrace trace;
  hand.Solve(settings, &trace);
  const std::vector<std::string> texts = {"1", "7", "10", "17", "18", "27", "71", "77", "88", "x0", "x1"};
  Expect(
      trace.vocabulary == texts && trace.channels == std::vector<std::string>({"stock", "pinned"}),
      "The texts and the two channels");
  Expect(
      trace.teams[0].players == std::vector<std::string>({"7", "10", "17", "18", "27", "71"}) &&
          trace.teams[1].players == std::vector<std::string>({"1", "77", "88", "x0", "x1"}),
      "The players");
  // The share of a team's player for a text, with one reader's two shares: `s` for a text of two characters
  // of which exactly one is his, `t` for a text that is one character of his two.
  const double s = 0.019, t = 0.11, o = 1.0;
  // The columns: 1, 7, 10, 17, 18, 27, 71, 77, 88, x0, x1.
  const std::vector<std::vector<double>> a = {
      {0, o, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // 7: a one-digit number looks like no other
      {t, 0, o, s, s, 0, 0, 0, 0, s, 0}, // 10: x0 ends as 10 does
      {t, t, s, o, s, s, 0, s, 0, 0, 0}, // 17: 71 has both digits in other places
      {t, 0, s, s, o, 0, 0, 0, s, 0, 0}, // 18
      {0, t, 0, s, 0, o, 0, s, 0, 0, 0}, // 27
      {t, t, 0, 0, 0, 0, o, s, 0, 0, s}}; // 71: x1 ends as 71 does
  const std::vector<std::vector<double>> b = {
      {o, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // 1
      {0, t, 0, s, 0, s, s, o, 0, 0, 0}, // 77
      {0, 0, 0, 0, s, 0, 0, 0, o, 0, 0}, // 88
      {0, 0, s, 0, 0, 0, 0, 0, 0, o, s}, // x0: a placeholder is two characters like any
      {t, 0, 0, 0, 0, 0, s, 0, 0, s, o}}; // x1
  const auto flat = [](const std::vector<std::vector<double>>& rows, double sub, double trunc) {
    std::vector<double> values;
    for (const auto& row : rows)
      for (const double value : row)
        values.push_back(value == 0.019 ? sub : value == 0.11 ? trunc : value);
    return values;
  };
  Expect(trace.teams[0].share.size() == 2 && trace.teams[1].share.size() == 2, "A table a channel");
  Expect(
      trace.teams[0].share[0] == flat(a, 0.019, 0.11),
      "Team A, the stock reader: his own number, a number that differs in one of two digits, one digit of his two");
  Expect(trace.teams[1].share[0] == flat(b, 0.019, 0.11), "Team B, with its placeholders");
  Expect(
      trace.teams[0].share[1] == flat(a, 0.044, 0.1) && trace.teams[1].share[1] == flat(b, 0.044, 0.1),
      "The second reader has shares of its own");
}

void TheFirstRates() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0;
  // No colour model: every look is as probably team A's as team B's, so every event weighs a half for both.
  // The period's steps hold 80 instants.
  Hand hand;
  hand.Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
  hand.Skaters(kA, {7, 10, 12, 13, 17, 21}).Skaters(kB, {12, 31, 32, 33, 34});
  for (size_t i = 0; i < 8; ++i)
    hand.Look(20 + 4 * i).Read("12", 0.9);
  for (size_t i = 0; i < 4; ++i)
    hand.Look(60 + i).Read("7", 0.9);
  for (size_t i = 0; i < 6; ++i)
    hand.Look(70 + i).Read("10", 0.9);
  hand.Look(80).Read("31", 0.9);
  SolverLineupTrace trace;
  hand.Solve(settings, &trace);
  // Texts: 7, 10, 12, 13, 17, 21, 31, 32, 33, 34.
  Expect(trace.vocabulary.size() == 10 && trace.vocabulary[0] == "7" && trace.vocabulary[1] == "10", "The texts");
  const auto& a = trace.teams[0].rounds[0];
  const auto& b = trace.teams[1].rounds[0];
  Expect(a.rate.size() == 1 && a.rate[0].size() == 6 && b.rate[0].size() == 5, "A rate a player");
  // Team A, six players: a player is taken to be on 5/6 of the time. 12 was read 8 times at a half: 4.
  const double instants = 80.0, share_a = 5.0 / 6.0;
  Expect(
      a.rate[0][2] == (1.0 - 0.1) * 4.0 / (instants * share_a),
      "A two-digit number: nine tenths of its reads are its wearer's");
  Expect(a.rate[0][0] == (1.0 - 0.5) * 2.0 / (instants * share_a), "A one-digit number: half of them");
  Expect(a.rate[0][1] == (1.0 - 0.5) * 3.0 / (instants * share_a), "And so of 10");
  Expect(a.rate[0][3] == 0.0 && a.rate[0][4] == 0.0, "A number that is never read has no rate");
  // Team B, five players, on all the time.
  Expect(b.rate[0][0] == (1.0 - 0.1) * 4.0 / (instants * 1.0), "The other team's 12 has the same reads");
  Expect(b.rate[0][1] == (1.0 - 0.1) * 0.5 / (instants * 1.0), "And its 31 one read at a half");
  // Backgrounds: the floor, and for a team's own numbers the rest of their reads an instant.
  Expect(a.background[0][2] == 0.0002 + 0.1 * 4.0 / instants, "A tenth of a two-digit number's reads is background");
  Expect(a.background[0][0] == 0.0002 + 0.5 * 2.0 / instants, "Half of a one-digit number's");
  Expect(
      a.background[0][6] == 0.0002 && a.background[0][3] == 0.0002,
      "A text nobody of the team wears, or nobody reads: the floor");
  Expect(b.background[0][0] == 0.0002 && b.background[0][2] == 0.0002 + 0.1 * 4.0 / instants, "Team B does not wear 7");
  Expect(
      std::all_of(a.affinity.begin(), a.affinity.end(), [](double x) { return x == 0.0; }) && a.affinity.size() == 36,
      "No affinity before the first decode");
}

void TheRounds() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0;
  // No colour model: every event weighs a half for both teams. The period's steps hold 80 instants.
  const auto ice = [](Hand* hand) { hand->Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50); };
  const double instants = 80.0, floor = 0.0002, prior = 100.0;
  {
    // Two teams of five: each is one set, on at every step. A player who is on all game has no instant off
    // the ice, so nothing is taken from his reads, and his number's background falls to the floor.
    Hand hand;
    ice(&hand);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
    for (size_t i = 0; i < 8; ++i)
      hand.Look(20 + 4 * i).Read("12", 0.9);
    hand.Look(60).Read("31", 0.9).Look(61).Read("31", 0.9);
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    const auto& a = trace.teams[0].rounds;
    const auto& b = trace.teams[1].rounds;
    Expect(
        a[0].use == std::vector<size_t>({0}) && a[1].use == a[0].use && a[2].use == a[0].use && b[2].use == a[0].use,
        "With one channel every decode reads it");
    // Texts: 11, 12, 13, 14, 15, 31, ... 12 is read eight times at a half.
    const double first = (1.0 - 0.1) * 4.0 / (instants * 1.0);
    Expect(a[0].rate[0][1] == first, "The first decode starts from the first guess");
    Expect(
        a[1].rate[0][1] == (4.0 + prior * first) / (instants + prior),
        "The second from the reads while he was decoded on, pulled to the first guess with the weight of 100 instants");
    Expect(
        a[2].rate[0] == a[1].rate[0] && a[2].background[0] == a[1].background[0],
        "The third from the same, of the same sets");
    Expect(a[1].rate[0][0] == 0.0 && a[1].rate[0][4] == 0.0, "A player who is never read keeps no rate");
    Expect(a[1].background[0][1] == floor, "His own number's background: never read while he was off, so the floor");
    Expect(a[0].background[0][1] == floor + 0.1 * 4.0 / instants, "Where the first guess had a tenth of its reads");
    Expect(a[1].background[0][5] == 1.0 / instants, "A number the team does not wear: its reads an instant, all game");
    Expect(a[1].background[0][0] == floor && a[1].background[0][6] == floor, "And the floor where there is none");
    Expect(b[1].background[0][1] == 4.0 / instants, "For the other team 12 is such a number");
    Expect(
        b[1].rate[0][0] == (1.0 + prior * ((1.0 - 0.1) * 1.0 / instants)) / (instants + prior),
        "And 31, read twice at a half, is its own");
    bool one_set = true;
    for (const auto& round : a)
      for (const uint32_t set : round.decoded)
        one_set = one_set && set == 0;
    Expect(one_set && a[2].decoded.size() == 20, "A team of five is its one set at every step");
  }
  {
    // Six skaters of whom five are read all game and the sixth twice: the five are on, and the sixth's two
    // reads fall while he is decoded off. They are his number's background, and he keeps his first guess.
    Hand hand;
    ice(&hand);
    hand.Skaters(kA, {11, 12, 13, 14, 15, 16}).Skaters(kB, {31, 32, 33, 34, 35});
    const char* read[] = {"11", "12", "13", "14", "15"};
    for (size_t i = 20; i < 100; ++i) {
      hand.Look(i).Read(read[i % 5], 0.9);
      if (i == 60 || i == 61)
        hand.Look(i).Read("16", 0.9);
    }
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    const auto& a = trace.teams[0].rounds;
    bool five = true;
    for (const uint32_t set : a[0].decoded)
      five = five && set == 0;
    Expect(five && lineup.stays[5].empty(), "The five who are read all game are on at every step of the first decode");
    const double share = 5.0 / 6.0;
    const double first_11 = (1.0 - 0.1) * 8.0 / (instants * share), first_16 = (1.0 - 0.1) * 1.0 / (instants * share);
    Expect(
        a[0].rate[0][0] == first_11 && a[0].rate[0][5] == first_16,
        "The first guesses: sixteen reads and two, at a half");
    // 11 was on for all 80 instants: all his reads count, and none is background.
    Expect(
        a[1].rate[0][0] == (8.0 + prior * first_11) / (instants + prior), "A player on all game keeps all his reads");
    // 16 was on for none: his reads over the 80 instants he was off are his number's background, nothing is
    // left for him, and with no instant on the ice his rate is his first guess.
    Expect(
        a[1].background[0][5] == 1.0 / (instants - 0.0),
        "A number's background: its reads while its wearer was decoded off");
    Expect(
        a[1].rate[0][5] == (0.0 + prior * first_16) / (0.0 + prior),
        "With no instant on the ice a player's rate is his first guess");
    Expect(a[1].background[0][0] == floor, "And the background of a number whose wearer was never off is the floor");
    // For team B, which wears none of these numbers, each is a background: all its reads an instant.
    Expect(
        trace.teams[1].rounds[1].background[0][0] == 8.0 / instants &&
            trace.teams[1].rounds[1].background[0][5] == 1.0 / instants,
        "For the other team each of these numbers is background");
  }
  {
    // A step an instant, and the free change before a period's second step. Ten skaters in two lines, no
    // number a digit away from another. In the first instant each of the first line is read three times and
    // 60, of the second line, once; from the second instant on each of the second line is read twice. The
    // second line comes on at the free change: 60 is decoded off for one instant of the 80, in which he was
    // read once.
    SolverLineupSettings single = settings;
    single.step_seconds = 0.5;
    single.stop_change_after_s = 0.5;
    Hand hand;
    ice(&hand);
    hand.Skaters(kA, {11, 22, 33, 44, 55, 60, 66, 77, 88, 99}).Skaters(kB, {71, 72, 73, 74, 75});
    for (const char* number : {"11", "22", "33", "44", "55"})
      for (size_t k = 0; k < 3; ++k)
        hand.Look(20).Read(number, 0.9);
    hand.Look(20).Read("60", 0.9);
    for (size_t i = 21; i < 100; ++i)
      for (const char* number : {"60", "66", "77", "88", "99"})
        for (size_t k = 0; k < 2; ++k)
          hand.Look(i).Read(number, 0.9);
    SolverLineupTrace trace;
    hand.Solve(single, &trace);
    const auto& a = trace.teams[0].rounds;
    bool lines =
        trace.steps.size() == 80 && trace.steps[1].before == kFree && a[0].decoded.size() == 80 && a[0].decoded[0] == 0;
    for (size_t j = 1; lines && j < 80; ++j)
      lines = a[0].decoded[j] == 251;
    Expect(lines, "The first decode: the first line in the first step, the second line from the second on");
    // 60: 159 reads at a half, 79.5; the one while he was off is a half, in his one instant off.
    const double first = (1.0 - 0.1) * 79.5 / (instants * 0.5);
    Expect(a[0].rate[0][5] == first, "60's first guess");
    const double off_rate = 0.5 / 1.0, on = 79.0, exposure = 79.0;
    Expect(a[1].background[0][5] == off_rate, "His number's background: his reads in the one instant he was off");
    Expect(
        a[1].rate[0][5] == ((on - off_rate * exposure) + prior * first) / (exposure + prior),
        "And his rate: his reads while on, less that background over his instants on");
  }
  {
    // The same two lines with the free change before the period's fourth step: the first line is read in
    // the first three instants, in which 60 is read four times while he is decoded off. His number's
    // background is two thirds of a read an instant, and that times his 77 instants on is no whole number:
    // what is left for him is one product and one difference, each by itself. (Looked for: with four reads
    // in three instants and a first guess that weighs 83 instants, the product fused into the difference
    // gives his rate another double.)
    SolverLineupSettings single = settings;
    single.step_seconds = 0.5;
    single.stop_change_after_s = 1.5;
    single.rate_prior_instants = 83;
    Hand hand;
    ice(&hand);
    hand.Skaters(kA, {11, 22, 33, 44, 55, 60, 66, 77, 88, 99}).Skaters(kB, {71, 72, 73, 74, 75});
    for (size_t i = 20; i < 23; ++i)
      for (const char* number : {"11", "22", "33", "44", "55"})
        for (size_t k = 0; k < 3; ++k)
          hand.Look(i).Read(number, 0.9);
    for (const size_t i : {20, 20, 21, 22})
      hand.Look(i).Read("60", 0.9);
    for (size_t i = 23; i < 100; ++i)
      for (const char* number : {"60", "66", "77", "88", "99"})
        for (size_t k = 0; k < 2; ++k)
          hand.Look(i).Read(number, 0.9);
    SolverLineupTrace trace;
    hand.Solve(single, &trace);
    const auto& a = trace.teams[0].rounds;
    bool lines = trace.steps.size() == 80 && trace.steps[3].before == kFree && a[0].decoded.size() == 80;
    for (size_t j = 0; lines && j < 80; ++j)
      lines = a[0].decoded[j] == (j < 3 ? 0u : 251u);
    Expect(lines, "The first decode: the first line in the first three steps, the second line from the fourth on");
    // 60: 154 reads while on and four while off, at a half each.
    const double first = (1.0 - 0.1) * 79.0 / (instants * 0.5);
    Expect(a[0].rate[0][5] == first, "60's first guess, of all his reads");
    const double off_rate = 2.0 / 3.0, on = 77.0, exposure = 77.0;
    Expect(a[1].background[0][5] == off_rate, "His number's background: two reads in his three instants off");
    Expect(
        a[1].rate[0][5] == ((on - off_rate * exposure) + 83.0 * first) / (exposure + 83.0),
        "And his rate: his reads while on, less that background over his instants on, to the bit");
  }
  {
    // The first guess's weight is the setting's, and the weight times the guess is one product, added to the
    // reads by itself. (Looked for: at 59 and at 113 instants the product, fused into that sum, gives another
    // double; at the baseline's 100 it does not.)
    for (const double weight : {59.0, 113.0}) {
      SolverLineupSettings other = settings;
      other.rate_prior_instants = weight;
      Hand hand;
      ice(&hand);
      hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
      for (size_t i = 0; i < 8; ++i)
        hand.Look(20 + 4 * i).Read("12", 0.9);
      SolverLineupTrace trace;
      hand.Solve(other, &trace);
      const double first = (1.0 - 0.1) * 4.0 / (instants * 1.0);
      Expect(
          trace.teams[0].rounds[1].rate[0][1] == (4.0 + weight * first) / (instants + weight),
          "A first guess with the weight of " + std::to_string(static_cast<int>(weight)) + " instants, to the bit");
    }
  }
  {
    // Two readers that both read: the first decode reads the stock reader alone and the second reader's
    // rates are measured on it; the second decode reads the second reader alone and the stock reader's
    // rates are measured on it; the third reads both. In whichever order the readers are in use.
    for (const bool before : {true, false}) {
      Hand hand;
      ice(&hand);
      hand.Second(before);
      hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
      for (size_t i = 0; i < 8; ++i)
        hand.Look(20 + 4 * i).Read("12", 0.9).Read("12", 0.9, "pinned");
      SolverLineupTrace trace;
      hand.Solve(settings, &trace);
      const size_t stock = before ? 1 : 0, pinned = 1 - stock;
      const auto& a = trace.teams[0].rounds;
      const std::string order = before ? "The second reader first: " : "The stock reader first: ";
      Expect(
          trace.channels.size() == 2 && trace.channels[stock] == "stock" && trace.channels[pinned] == "pinned",
          order + "two channels");
      Expect(
          a[0].use == std::vector<size_t>({stock}) && a[1].use == std::vector<size_t>({pinned}) &&
              a[2].use == std::vector<size_t>({0, 1}),
          order + "the stock reader, then the other, then both");
      Expect(
          trace.teams[1].rounds[0].use == a[0].use && trace.teams[1].rounds[1].use == a[1].use &&
              trace.teams[1].rounds[2].use == a[2].use,
          order + "and so for team B");
      const double first = (1.0 - 0.1) * 4.0 / instants, measured = (4.0 + prior * first) / (instants + prior);
      Expect(a[0].rate[stock][1] == first && a[0].rate[pinned][1] == first, order + "both start from the first guess");
      Expect(
          a[1].rate[pinned][1] == measured && a[1].rate[stock][1] == first,
          order + "after the first decode the second reader's rates are measured, the stock reader's are not");
      Expect(
          a[2].rate[stock][1] == measured && a[2].rate[pinned][1] == measured,
          order + "after the second decode the stock reader's are");
    }
  }
}

// ---- The decode's arithmetic.

// The score of each period for team A where it has five skaters, worked out once more, each product and each
// sum by itself and in the decoder's order, from what a decode started from and what the trace holds of it:
// the steps, the events, both teams' rates, backgrounds and shares, team A's affinities and the sets team B
// was decoded as the round before. A team of five is one set at every step, so nothing is chosen, and the
// score is what every step adds: that nobody changed on the fly, what a change at a stoppage or on the fly
// would have cost where a member leaving and entering again scores higher, the silence of each player, the
// line's coherence, and each read. One channel.
std::vector<double> ScoresOfFiveByHand(
    const SolverLineupTrace& trace,
    size_t round,
    const SolverLineupSettings& settings) {
  const SolverLineupTrace::Team& team = trace.teams[0];
  const SolverLineupTrace::Team& other = trace.teams[1];
  const SolverLineupTrace::Round& mine = team.rounds[round];
  const SolverLineupTrace::Round& theirs_now = other.rounds[round];
  const size_t n = 5, others = other.players.size(), texts = trace.vocabulary.size(), count = trace.steps.size();
  const auto rho = [&](size_t player, size_t text) {
    return mine.rate[0][player] * team.share[0][player * texts + text];
  };
  const auto their_rho = [&](size_t player, size_t text) {
    return theirs_now.rate[0][player] * other.share[0][player * texts + text];
  };
  std::vector<int> wearer(texts, -1);
  for (size_t player = 0; player < n; ++player)
    for (size_t text = 0; text < texts; ++text)
      if (trace.vocabulary[text] == team.players[player])
        wearer[text] = static_cast<int>(player);

  // The tables by age.
  const std::vector<double> fly_leave = LineupAgeTable(model.lineup.fly_leave_by_age);
  const std::vector<double> fly_enter = LineupAgeTable(model.lineup.fly_enter_by_rest);
  const std::vector<double> leave = LineupAgeTable(model.lineup.stop_leave_by_age);
  const std::vector<double> enter = LineupAgeTable(model.lineup.stop_enter_by_rest);
  const auto stay_on = [&](size_t age) { return std::log1p(-leave[age]); };
  const auto stop_out = [&](size_t age) { return stay_on(age) - std::log(leave[age]); };
  const auto stop_in = [&](size_t age) { return std::log1p(-enter[age]) - std::log(enter[age]); };
  const double resting = static_cast<double>(1) * settings.fly_enter_ref;
  const auto fly_in = [&](size_t age) { return -std::log(fly_enter[age] / resting); };

  // The instants a second over all steps.
  double instants = 0.0;
  std::vector<double> durations;
  for (const SolverLineupStep& step : trace.steps) {
    instants += static_cast<double>(step.i1 - step.i0);
    durations.push_back(step.t1 - step.t0);
  }
  const double instants_a_second = instants / std::max(LineupSum(durations.data(), count), 1e-9);
  const double recent[] = {
      settings.fly_exit_recent_s[0] * instants_a_second, settings.fly_exit_recent_s[1] * instants_a_second};

  // What silence costs a player, and each text's rate from the set.
  std::vector<double> mu(n, 0.0), row(std::max(texts, n)), from_set(texts, 0.0), silence_ratio(n);
  for (size_t player = 0; player < n; ++player) {
    for (size_t text = 0; text < texts; ++text)
      row[text] = rho(player, text);
    const double read = LineupSum(row.data(), texts);
    for (size_t text = 0; text < texts; ++text)
      row[text] = mine.background[0][text] * std::log1p(row[text] / mine.background[0][text]);
    mu[player] += std::max(settings.silence_weight * read, LineupSum(row.data(), texts));
  }
  for (size_t player = 0; player < n; ++player)
    for (size_t text = 0; text < texts; ++text)
      from_set[text] += rho(player, text);
  for (size_t player = 0; player < n; ++player)
    silence_ratio[player] = mu[player] / settings.silence_shape;

  // What each event says whoever of team A is on: its own background, and team B's rate of the text, from
  // the set team B was decoded as the round before, or from its share of the time before its first decode.
  const SolverLineupLattice their_sets(others);
  std::vector<double> expected(texts);
  for (size_t text = 0; text < texts; ++text) {
    double all = 0.0;
    for (size_t player = 0; player < others; ++player)
      all += their_rho(player, text);
    expected[text] = theirs_now.background[0][text] + static_cast<double>(5) / static_cast<double>(others) * all;
  }
  std::vector<double> weight(trace.events.size()), constant(trace.events.size());
  std::vector<uint32_t> heard(count, 0);
  for (size_t e = 0; e < trace.events.size(); ++e) {
    const SolverLineupTrace::Event& event = trace.events[e];
    const size_t text = static_cast<size_t>(event.text), step = static_cast<size_t>(event.step);
    weight[e] = event.weight_a;
    if (weight[e] > 0.5)
      heard[step] |= 1u << (wearer[text] + 1);
    double theirs = 0.0;
    if (round == 0) {
      theirs = expected[text];
    } else {
      for (const uint8_t player : their_sets.Members(other.rounds[round - 1].decoded[step]))
        theirs += their_rho(player, text);
      theirs = theirs_now.background[0][text] + theirs;
    }
    constant[e] = weight[e] * mine.background[0][text] + (1.0 - weight[e]) * theirs;
  }

  // The line's coherence: the affinities of the set's pairs.
  double pairs = 0.0;
  for (size_t p = 0; p < n; ++p)
    for (size_t q = 0; q < n; ++q)
      pairs += mine.affinity[p * n + q];
  const double coherence = settings.line_weight * 0.5 * pairs;

  // The walk, a period at a time.
  std::vector<double> scores;
  for (size_t begin = 0; begin < count;) {
    size_t end = begin + 1;
    while (end < count && !trace.steps[end].first)
      ++end;
    double value = 0.0, last_fly = std::numeric_limits<double>::infinity();
    double since[n] = {};
    int32_t read_at[n] = {}, now = 0;
    uint16_t age[n] = {};
    // A member leaves and enters again where that scores higher: the best of the five, less the swap's cost.
    const auto swap =
        [&](double cost, const std::function<double(size_t)>& out, const std::function<double(size_t)>& in) {
          double best = (value - out(0)) - in(0);
          for (size_t player = 1; player < n; ++player) {
            const double entered = (value - out(player)) - in(player);
            if (entered > best)
              best = entered;
          }
          best -= cost;
          if (best > value)
            value = best;
        };
    for (size_t j = begin; j < end; ++j) {
      const SolverLineupStep& step = trace.steps[j];
      const int32_t in_step = static_cast<int32_t>(step.i1 - step.i0);
      const double duration = step.t1 - step.t0;
      if (j == begin) {
        for (double& seconds : since)
          seconds = -step.to_faceoff;
      } else {
        const double elapsed = step.t0 - trace.steps[j - 1].t0;
        for (size_t player = 0; player < n; ++player) {
          since[player] += elapsed;
          age[player] = static_cast<uint16_t>(std::min(std::max(since[player], 0.0), 899.0));
        }
        last_fly += elapsed;
        if (step.play) {
          for (size_t player = 0; player < n; ++player)
            row[player] = fly_leave[age[player]];
          value = value - duration * LineupSum(row.data(), n);
        }
        if (step.before == kFly) {
          const auto out = [&](size_t player) {
            const double quiet = static_cast<double>(now - read_at[player]);
            const double read_lately = quiet < recent[0] ? settings.fly_exit_recent_cost[0]
                : quiet < recent[1]                      ? settings.fly_exit_recent_cost[1]
                                                         : 0.0;
            const double burst = last_fly < settings.fly_burst_window_s ? settings.fly_burst_bonus : 0.0;
            return (-std::log(fly_leave[age[player]]) + read_lately) - burst;
          };
          swap(settings.fly_extra_cost - std::log(duration), out, [&](size_t player) { return fly_in(age[player]); });
        } else if (step.before == kFree) {
          for (size_t player = 0; player < n; ++player)
            row[player] = stay_on(age[player]);
          value = value + LineupSum(row.data(), n);
          swap(
              0.0,
              [&](size_t player) { return stop_out(age[player]); },
              [&](size_t player) { return stop_in(age[player]); });
          last_fly = std::numeric_limits<double>::infinity();
        }
      }
      // Silence, then who was heard, the line, and the reads.
      for (size_t player = 0; player < n; ++player) {
        const double quiet = static_cast<double>(now - read_at[player]);
        row[player] = mu[player] / (1.0 + quiet * silence_ratio[player]);
      }
      value = value - static_cast<double>(in_step) * LineupSum(row.data(), n);
      now += in_step;
      for (size_t player = 0; player < n; ++player)
        if ((heard[j] >> (player + 1)) & 1u)
          read_at[player] = now;
      if (step.play)
        value = value + duration * coherence;
      std::vector<double> said;
      for (size_t e = 0; e < trace.events.size(); ++e)
        if (static_cast<size_t>(trace.events[e].step) == j)
          said.push_back(std::log(constant[e] + weight[e] * from_set[static_cast<size_t>(trace.events[e].text)]));
      value = value + LineupSum(said.data(), said.size());
    }
    scores.push_back(value);
    begin = end;
  }
  return scores;
}

// What the reads of one of team A's five are worth for his stay, as the affinities count it after the first
// decode, worked out once more from the trace: for each event of his number, in the events' order, the
// logarithm of one plus its weight times his rate over what the event says whoever is on, which is the
// weight times his number's background and the rest of one times team B's rate of the text; added a step
// at a time, then over the steps. A team of five is one set, so his stay is the whole period.
double StayWorthByHand(const SolverLineupTrace& trace, size_t player) {
  const SolverLineupTrace::Team& team = trace.teams[0];
  const SolverLineupTrace::Team& other = trace.teams[1];
  // The rates the second decode starts from are those the first decode left.
  const SolverLineupTrace::Round& mine = team.rounds[1];
  const SolverLineupTrace::Round& theirs = other.rounds[1];
  const size_t others = other.players.size(), texts = trace.vocabulary.size();
  std::vector<double> evidence(trace.steps.size(), 0.0);
  for (const SolverLineupTrace::Event& event : trace.events) {
    const size_t text = static_cast<size_t>(event.text);
    if (trace.vocabulary[text] != team.players[player])
      continue;
    double all = 0.0;
    for (size_t p = 0; p < others; ++p)
      all += theirs.rate[0][p] * other.share[0][p * texts + text];
    const double expected = theirs.background[0][text] + static_cast<double>(5) / static_cast<double>(others) * all;
    const double weight = event.weight_a;
    const double rest = weight * mine.background[0][text] + (1.0 - weight) * expected;
    evidence[static_cast<size_t>(event.step)] += std::log1p(weight * mine.rate[0][player] / rest);
  }
  double worth = 0.0;
  for (const double of_step : evidence)
    worth += of_step;
  return worth;
}

// A made-up game for the decode's arithmetic: team A's five against six of team B, instants `apart` seconds
// apart, play from 30 s to `play_end` after the stoppage before it. At each instant a sequence puts up to
// `most` looks, each of one of six colours, which reads a number of the team of its colour four times in
// five and a number of the other team otherwise. With `most` 0 nobody is read in the period: one look reads
// a number at the game's first instant, ten seconds before the period's stoppage, so that there is a reader.
void DecodeGame(uint64_t seed, double apart, double play_end, int64_t most, Hand* hand) {
  const size_t count = static_cast<size_t>(60.0 / apart);
  hand->Instants(0.25, apart, count).Play(30, play_end).Period(30, play_end);
  hand->Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35, 36});
  if (most == 0) {
    hand->Look(0, 1.3).Read("11", 0.9);
    return;
  }
  SolverCaseRng sequence(seed);
  const double colours[] = {1.3, 0.4, -0.7, -1.1, 2.1, -2.3};
  const char* numbers[] = {"11", "12", "13", "14", "15", "31", "32", "33", "34", "35", "36"};
  for (size_t i = 0; i < count; ++i) {
    const int64_t looks = sequence.Below(most + 1);
    for (int64_t k = 0; k < looks; ++k) {
      const double z = colours[sequence.Below(6)];
      const bool own = sequence.Below(5) < 4;
      const bool of_a = (z > 0) == own;
      hand->Look(i, z).Read(numbers[of_a ? sequence.Below(5) : 5 + sequence.Below(6)], 0.9);
    }
  }
}

void TheDecodesArithmetic() {
  const SolverLineupSettings settings = lineup_baseline;
  // Team A's score in each of the three decodes against the score worked out by hand.
  const auto by_hand = [&](const SolverLineupTrace& trace, const std::string& game) {
    for (size_t round = 0; round < 3; ++round) {
      const std::vector<double> scores = ScoresOfFiveByHand(trace, round, settings);
      const std::vector<double>& best = trace.teams[0].rounds[round].best;
      Expect(
          best.size() == 1 && scores.size() == 1 && best[0] == scores[0],
          game + ", decode " + std::to_string(round + 1) +
              ": the score of team A's one set worked out by hand, to the bit" +
              (best.size() == 1 && scores.size() == 1 ? Told(best[0], scores[0]) : std::string()));
      Expect(trace.teams[0].rounds[round].total == best, game + ": with one set the scores' sum is that score");
    }
  };
  const char* ours[] = {"11", "12", "13", "14", "15"};
  {
    // Team A's five against six of team B, on the baseline's steps: a stoppage of ten steps with its free
    // change before the second, then ten steps of play. The looks have a colour, so no event weighs a half.
    // Each of team A is read in the stoppage and in the play, and some looks of the other colour read team
    // A's numbers. Team B's first five are read through the first half of the play; in the second half its
    // sixth skater is read in the fifth's place.
    Hand hand;
    hand.Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35, 36});
    const char* first_half[] = {"31", "32", "33", "34", "35"};
    const char* second_half[] = {"31", "32", "33", "34", "36"};
    for (size_t i = 20; i < 100; ++i) {
      if (i % 3 == 0)
        hand.Look(i, 1.3).Read(ours[i % 5], 0.9);
      if (i % 7 == 2)
        hand.Look(i, 0.4).Read(ours[(i / 7) % 5], 0.9);
      if (i % 11 == 5)
        hand.Look(i, -0.7).Read(ours[(i / 11) % 5], 0.9);
      if (i >= 60)
        for (size_t k = 0; k < 5; ++k)
          hand.Look(i, -1.1).Read((i < 80 ? first_half : second_half)[k], 0.9);
    }
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(
        trace.steps.size() == 20 && trace.steps[1].before == kFree && trace.steps[10].play &&
            trace.steps[11].before == kFly && trace.channels.size() == 1 && trace.teams[0].players.size() == 5,
        "Twenty steps, a free change and changes on the fly, one channel, five of team A");
    bool varied = false;
    for (const uint32_t set : trace.teams[1].rounds[0].decoded)
      varied = varied || set != trace.teams[1].rounds[0].decoded[0];
    Expect(varied, "Team B is decoded as more than one set");
    by_hand(trace, "Twenty steps");
  }
  {
    // The same teams with half a second of play, in one step: two of team A whose stays count have played
    // half a second together, which is more than chance in a game counted as one second, so the second and
    // the third decode start from an affinity and the line's coherence adds to the score.
    Hand hand;
    hand.Instants(0.25, 0.5, 120).Play(30, 30.5).Period(30, 30.5);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35, 36});
    for (size_t i = 20; i < 61; ++i) {
      if (i % 3 == 0)
        hand.Look(i, 1.3).Read(ours[i % 2], 0.9);
      if (i % 7 == 2)
        hand.Look(i, 0.4).Read(ours[2 + (i / 7) % 3], 0.9);
      if (i % 4 == 1)
        hand.Look(i, -1.1).Read(i % 8 == 1 ? "31" : "36", 0.9);
    }
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(
        trace.steps.size() == 11 && trace.steps[10].play && trace.steps[10].t1 - trace.steps[10].t0 == 0.5,
        "Ten steps of the stoppage and one of play, half a second long");
    double together = 0.0;
    for (const double affinity : trace.teams[0].rounds[1].affinity)
      together += std::fabs(affinity);
    Expect(together > 0.0, "The second decode starts from affinities that are not all nothing");
    by_hand(trace, "Half a second of play");
  }
  // Games that were looked for among some thousands that a sequence makes (DecodeGame): in each, one product
  // of the decode or another, fused alone into the sum after it, gives team A's score another double. What
  // each tells: the other team's rate of a text and this team's own in what an event says whoever is on, and
  // the read itself; each text's rate from the set, and from the set the other team was decoded as; a
  // player's silence, the longer he has gone unread, and the step's instants of it; the other team's rates
  // of a text added up.
  struct Game {
    uint64_t seed;
    double apart, play_end;
    int64_t most;
  };
  for (const Game& game :
       {Game{173, 0.3, 50, 1}, Game{52, 0.3, 30.7, 1}, Game{330, 0.7, 30.9, 2}, Game{52, 0.5, 30.5, 3}}) {
    Hand hand;
    DecodeGame(game.seed, game.apart, game.play_end, game.most, &hand);
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    by_hand(
        trace,
        "Made-up game " + std::to_string(game.seed) + " with instants " + std::to_string(game.apart) + " s apart");
  }
  // Two games in which nobody is read in the period, with every stay counted: a score is then so small that
  // a product of seconds shows in it. In 10.2 s of play, that nobody changes on the fly during a step; in
  // 0.595 s of play, which is more together than chance in a game counted as a second, the line's coherence.
  SolverLineupSettings counted = settings;
  counted.line_min_evidence = 0.0;
  for (const Game& game : {Game{1, 0.7, 40.2, 0}, Game{1, 0.3, 30.595, 0}}) {
    Hand hand;
    DecodeGame(game.seed, game.apart, game.play_end, game.most, &hand);
    SolverLineupTrace trace;
    hand.Solve(counted, &trace);
    Expect(trace.events.empty() && trace.channels.size() == 1, "Nobody is read in the period, and there is a reader");
    for (size_t round = 0; round < 3; ++round) {
      const std::vector<double> scores = ScoresOfFiveByHand(trace, round, counted);
      Expect(
          trace.teams[0].rounds[round].best == scores && scores.size() == 1 && scores[0] < 0.0,
          "A period of play to " + std::to_string(game.play_end) + " s in which nobody is read, decode " +
              std::to_string(round + 1) + ": the score worked out by hand, to the bit");
    }
    if (game.play_end < 31) {
      double together = 0.0;
      for (const double affinity : trace.teams[0].rounds[1].affinity)
        together += std::fabs(affinity);
      Expect(together > 0.0, "With under a second of play the second decode starts from affinities");
    }
  }
}

// The score of each of team A's sets after a period that is one step of play, worked out once more from what
// a decode started from and what the trace holds of it, each product and each sum by itself: the silence of
// the set's five players, the affinities of its pairs, and what each of the step's reads says for the set.
// Those last values are added one read after the other where team A has more than one set, which is any team
// of more than five, and as a row is added (LineupSum) where it is one set: the order in which the measured
// program's array library adds them in either case. Nothing changes the set before a period's first step,
// so no swap and no age is in the score, and nobody has gone unread yet. One channel.
std::vector<double> ScoresOfAStepByHand(
    const SolverLineupTrace& trace,
    size_t round,
    const SolverLineupSettings& settings) {
  const SolverLineupTrace::Team& team = trace.teams[0];
  const SolverLineupTrace::Team& other = trace.teams[1];
  const SolverLineupTrace::Round& mine = team.rounds[round];
  const SolverLineupTrace::Round& theirs_now = other.rounds[round];
  const size_t n = team.players.size(), others = other.players.size(), texts = trace.vocabulary.size();
  const SolverLineupLattice sets(n), their_sets(others);
  const SolverLineupStep& step = trace.steps[0];
  const auto rho = [&](size_t player, size_t text) {
    return mine.rate[0][player] * team.share[0][player * texts + text];
  };
  const auto their_rho = [&](size_t player, size_t text) {
    return theirs_now.rate[0][player] * other.share[0][player * texts + text];
  };

  // What silence costs a player.
  std::vector<double> mu(n), row(std::max(texts, n));
  for (size_t player = 0; player < n; ++player) {
    for (size_t text = 0; text < texts; ++text)
      row[text] = rho(player, text);
    const double read = LineupSum(row.data(), texts);
    for (size_t text = 0; text < texts; ++text)
      row[text] = mine.background[0][text] * std::log1p(row[text] / mine.background[0][text]);
    mu[player] = std::max(settings.silence_weight * read, LineupSum(row.data(), texts));
  }

  // What each event says whoever of team A is on: its own background, and team B's rate of the text, from
  // the set team B was decoded as the round before, or from its share of the time before its first decode.
  std::vector<double> expected(texts);
  for (size_t text = 0; text < texts; ++text) {
    double all = 0.0;
    for (size_t player = 0; player < others; ++player)
      all += their_rho(player, text);
    expected[text] = theirs_now.background[0][text] + static_cast<double>(5) / static_cast<double>(others) * all;
  }
  std::vector<double> weight(trace.events.size()), constant(trace.events.size());
  for (size_t e = 0; e < trace.events.size(); ++e) {
    const size_t text = static_cast<size_t>(trace.events[e].text);
    weight[e] = trace.events[e].weight_a;
    double theirs = 0.0;
    if (round == 0) {
      theirs = expected[text];
    } else {
      for (const uint8_t player : their_sets.Members(other.rounds[round - 1].decoded[0]))
        theirs += their_rho(player, text);
      theirs = theirs_now.background[0][text] + theirs;
    }
    constant[e] = weight[e] * mine.background[0][text] + (1.0 - weight[e]) * theirs;
  }

  const double instants = static_cast<double>(step.i1 - step.i0), duration = step.t1 - step.t0;
  const double pair_weight = settings.line_weight * 0.5;
  std::vector<double> scores;
  for (size_t set = 0; set < sets.sets(); ++set) {
    // Each text's rate from the set, its players' silence, which is each one's whole cost where nobody has
    // gone unread, and the affinities of its pairs.
    std::vector<double> from_set(texts, 0.0), silence(n, 0.0);
    double pairs = 0.0;
    for (const uint8_t player : sets.Members(set)) {
      for (size_t text = 0; text < texts; ++text)
        from_set[text] += rho(player, text);
      silence[player] = mu[player];
      for (const uint8_t with : sets.Members(set))
        pairs += mine.affinity[player * n + with];
    }
    double value = 0.0;
    value = value - instants * LineupSum(silence.data(), n);
    if (step.play)
      value = value + duration * (pair_weight * pairs);
    std::vector<double> said;
    for (size_t e = 0; e < trace.events.size(); ++e)
      said.push_back(std::log(constant[e] + weight[e] * from_set[static_cast<size_t>(trace.events[e].text)]));
    double reads = 0.0;
    if (sets.sets() == 1) {
      reads = LineupSum(said.data(), said.size());
    } else {
      for (const double of_a_read : said)
        reads += of_a_read;
    }
    scores.push_back(value + reads);
  }
  return scores;
}

// A made-up game that is one step: `skaters` of team A, numbered from 11, against five of team B, an instant
// every half second and play from 30 s to `play_end`, which is one step where a period begins at its
// faceoff. At each of the step's instants a sequence puts `looks` looks, each of one of six colours, and
// each reads a number of either team.
void OneStepGame(uint64_t seed, int64_t skaters, double play_end, int64_t looks, Hand* hand) {
  hand->Instants(0.25, 0.5, 80).Play(30, play_end).Period(30, play_end);
  std::vector<int> ours;
  for (int64_t i = 0; i < skaters; ++i)
    ours.push_back(static_cast<int>(11 + i));
  hand->Skaters(kA, ours).Skaters(kB, {31, 32, 33, 34, 35});
  SolverCaseRng sequence(seed);
  const double colours[] = {1.3, 0.4, -0.7, -1.1, 2.1, -2.3};
  for (size_t i = 60; hand->evidence.instant_t[i] < play_end; ++i)
    for (int64_t k = 0; k < looks; ++k) {
      const double z = colours[sequence.Below(6)];
      const int64_t who = sequence.Below(skaters + 5);
      hand->Look(i, z).Read(std::to_string(who < skaters ? 11 + who : 31 + (who - skaters)).c_str(), 0.9);
    }
}

// A game that is one period of one step, held to ScoresOfAStepByHand: in each of the three decodes the
// decoder's best score and its sum of all sets' scores are those worked out by hand, to the bit, and its set is
// the first of those that score best.
void ExpectAStepByHand(const SolverLineupTrace& trace, const SolverLineupSettings& settings, const std::string& name) {
  for (size_t round = 0; round < 3; ++round) {
    const std::vector<double> scores = ScoresOfAStepByHand(trace, round, settings);
    size_t best = 0;
    double total = 0.0;
    for (size_t set = 0; set < scores.size(); ++set) {
      if (scores[set] > scores[best])
        best = set;
      total += scores[set];
    }
    const SolverLineupTrace::Round& traced = trace.teams[0].rounds[round];
    const std::string decode = name + ", decode " + std::to_string(round + 1);
    Expect(
        traced.best.size() == 1 && traced.best[0] == scores[best],
        decode + ": the best set's score worked out by hand, to the bit" +
            (traced.best.size() == 1 ? Told(traced.best[0], scores[best]) : std::string()));
    Expect(
        traced.total.size() == 1 && traced.total[0] == total,
        decode + ": the sum of every set's score worked out by hand, to the bit" +
            (traced.total.size() == 1 ? Told(traced.total[0], total) : std::string()));
    Expect(
        traced.decoded == std::vector<uint32_t>({static_cast<uint32_t>(best)}),
        decode + ": the set is the first of those that score best by hand");
  }
}

void TheReadsOfAStep() {
  // In which order what a step's reads say for a set is added: one read after the other for a team of more
  // than one set, as a row is added for a team that is one set. Each game is one period of one step of play
  // with twenty reads or more; from eight values on the two orders can give two doubles. Every set's score
  // is worked out by hand, in the order its team's number of sets asks for; the decoder's best score and its
  // sum of all sets' scores have to be those to the bit, and its set the first of those that score best, in
  // all three decodes. Team A has six, seven and eight skaters, which are 6, 21 and 56 sets, and five, which
  // are one; a step has 20 reads, 24, and 160, which a row adds in two halves; and where the play lasts 0.9 s
  // the second and the third decode start from affinities. The games were looked for among those a sequence
  // makes, on x86-64: in each, the other of the two orders gives each of the three decodes another best
  // score and another sum of all sets' scores.
  SolverLineupSettings settings = lineup_baseline;
  settings.pre_period_s = 0.0; // a period begins at its first faceoff
  struct Game {
    uint64_t seed;
    int64_t skaters;
    double play_end;
    int64_t looks;
  };
  for (const Game& game :
       {Game{218, 6, 30.9, 10},
        Game{116, 6, 32, 6},
        Game{2, 6, 32, 40},
        Game{283, 7, 30.9, 10},
        Game{101, 8, 32, 5},
        Game{1, 5, 30.9, 10},
        Game{1, 5, 32, 40}}) {
    Hand hand;
    OneStepGame(game.seed, game.skaters, game.play_end, game.looks, &hand);
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    const std::string name = "A step of " + std::to_string(trace.events.size()) + " reads for team A's " +
        std::to_string(game.skaters) + ", sequence " + std::to_string(game.seed);
    const bool one_step = trace.steps.size() == 1 && trace.steps[0].first && trace.steps[0].play &&
        trace.channels.size() == 1 && trace.teams[0].players.size() == static_cast<size_t>(game.skaters);
    Expect(
        one_step && trace.events.size() == static_cast<size_t>((trace.steps[0].i1 - trace.steps[0].i0) * game.looks) &&
            trace.events.size() >= 20,
        name + ": one period of one step of play, one channel, and every look of the step an event");
    if (!one_step)
      continue;
    if (game.play_end < 31) {
      bool affinities = true;
      for (const size_t round : {size_t{1}, size_t{2}}) {
        double together = 0.0;
        for (const double affinity : trace.teams[0].rounds[round].affinity)
          together += std::fabs(affinity);
        affinities = affinities && together > 0.0;
      }
      Expect(affinities, name + ": with under a second of play the second and the third decode start from affinities");
    }
    ExpectAStepByHand(trace, settings, name);
  }
}

void TheRows() {
  // Where the decoder adds a row of values it adds it as LineupSum does, which is how the measured program's
  // array library adds a row. The decoder has seven such sums. One, what a step's reads say for a team that is
  // one set, is held by TheReadsOfAStep and TheDecodesArithmetic. The other six are held here: a set's row by
  // age, the silence of a set's players, a player's read rate over the texts, what the background gives him
  // for his silence, the steps' seconds and the play's seconds. For each there is a game in which the row
  // added one value after the other is another double than LineupSum gives, and a set, a score or an affinity
  // of the decode turns on it.
  SolverLineupSettings at_faceoff = lineup_baseline;
  at_faceoff.pre_period_s = 0.0; // a period begins at its first faceoff
  {
    // A set's row by age: a value a player, at his place in the roster, from one table for the set's five and
    // from another for the others. The decoder adds it twice: where nobody changes at a stoppage's free
    // change, from the stoppage's tables, and where nobody changes on the fly in a step of play, from the
    // tables of play. Teams that nobody reads, no look at all. Nothing is read, so there is no channel, no
    // silence and no affinity, and a swap costs some nats where the sets lie last places apart: a set's score
    // is what nobody changing costs it, its row at the free change and the step's seconds times its row for
    // each step of play after the period's first step. Every set's row holds the same values, five of the one
    // and the rest of the other, at other places, and a row's sum depends on where its values stand. So the
    // sets do not end level: the decoder's set is the first of the best, and that is not the first set, which
    // ends under it. Four teams whose period is two steps of play tell the order of the row of play; a team of
    // eight whose period begins with two steps of a stoppage tells the order of the stoppage's row.
    const std::vector<double> fly_leave = LineupAgeTable(model.lineup.fly_leave_by_age);
    const std::vector<double> fly_enter = LineupAgeTable(model.lineup.fly_enter_by_rest);
    const std::vector<double> stop_leave = LineupAgeTable(model.lineup.stop_leave_by_age);
    const std::vector<double> stop_enter = LineupAgeTable(model.lineup.stop_enter_by_rest);
    struct Game {
      size_t players;
      double pre_period_s;
    };
    for (const Game& game : {Game{9, 0}, Game{10, 0}, Game{12, 0}, Game{13, 0}, Game{8, 4}}) {
      SolverLineupSettings settings = lineup_baseline;
      settings.pre_period_s = game.pre_period_s;
      Hand hand;
      hand.Instants(0.25, 0.5, 80).Play(30, 34).Period(30, 34);
      std::vector<int> ours;
      for (size_t i = 0; i < game.players; ++i)
        ours.push_back(static_cast<int>(11 + i));
      hand.Skaters(kA, ours).Skaters(kB, {61, 62, 63, 64, 65});
      SolverLineupTrace trace;
      hand.Solve(settings, &trace);
      const bool stoppage = game.pre_period_s > 0;
      const std::string name = "A team of " + std::to_string(game.players) + " that nobody reads, " +
          (stoppage ? "a stoppage and two steps of play" : "two steps of play");
      const std::vector<SolverLineupStep>& steps = trace.steps;
      const bool as_made = trace.events.empty() && trace.channels.empty() &&
          (stoppage ? steps.size() == 4 && !steps[0].play && steps[1].before == kFree && steps[2].play &&
                   steps[2].before == kNone && steps[3].before == kFly
                    : steps.size() == 2 && steps[0].play && steps[1].before == kFly);
      Expect(
          as_made,
          name +
              (stoppage ? ": two steps of a stoppage, the free change before the second, and two of play"
                        : ": one period of two steps of play") +
              ", no event and no channel");
      if (!as_made)
        continue;
      const SolverLineupLattice sets(game.players);
      std::vector<double> scores, row(game.players);
      for (size_t set = 0; set < sets.sets(); ++set) {
        // Everybody of the set is new at the period's first faceoff; everybody else has rested.
        double value = 0.0, on = -steps[0].to_faceoff, off = settings.rest_at_period_start_s;
        for (size_t j = 1; j < steps.size(); ++j) {
          on += steps[j].t0 - steps[j - 1].t0;
          off += steps[j].t0 - steps[j - 1].t0;
          // An age is whole seconds, and none before the faceoff.
          const size_t age_on = static_cast<size_t>(std::max(on, 0.0)), age_off = static_cast<size_t>(off);
          if (steps[j].before == kFree) {
            for (size_t player = 0; player < game.players; ++player)
              row[player] = sets.Has(set, player) ? std::log1p(-stop_leave[age_on]) : std::log1p(-stop_enter[age_off]);
            value = value + LineupSum(row.data(), game.players);
          }
          if (steps[j].play) {
            for (size_t player = 0; player < game.players; ++player)
              row[player] = sets.Has(set, player) ? fly_leave[age_on] : fly_enter[age_off];
            value = value - (steps[j].t1 - steps[j].t0) * LineupSum(row.data(), game.players);
          }
        }
        scores.push_back(value);
      }
      size_t best = 0;
      double total = 0.0;
      for (size_t set = 0; set < scores.size(); ++set) {
        if (scores[set] > scores[best])
          best = set;
        total += scores[set];
      }
      Expect(
          best != 0 && scores[best] > scores[0],
          name + ": by hand the first set scores under the best, which is set " + std::to_string(best));
      if (game.players == 9)
        Expect(
            sets.Members(best) == (std::array<uint8_t, 5>{0, 1, 2, 3, 8}),
            name + ": by hand the first of the best is the first four of the roster and the ninth");
      for (size_t round = 0; round < 3; ++round) {
        const SolverLineupTrace::Round& traced = trace.teams[0].rounds[round];
        const std::string decode = name + ", decode " + std::to_string(round + 1);
        Expect(
            traced.best.size() == 1 && traced.best[0] == scores[best],
            decode + ": the best set's score worked out by hand, to the bit" +
                (traced.best.size() == 1 ? Told(traced.best[0], scores[best]) : std::string()));
        Expect(
            traced.total.size() == 1 && traced.total[0] == total,
            decode + ": the sum of every set's score worked out by hand, to the bit" +
                (traced.total.size() == 1 ? Told(traced.total[0], total) : std::string()));
        Expect(
            traced.decoded == std::vector<uint32_t>(steps.size(), static_cast<uint32_t>(best)),
            decode + ": the set of every step is the first of those that score best by hand");
      }
    }
  }
  {
    // Three rows of a period's first step, on games of TheReadsOfAStep's kind, held to ScoresOfAStepByHand as
    // those are. The silence of a set's players is a row of a value a player, and LineupSum adds fewer than
    // eight values in order, so team A has nine, ten and twelve skaters, which are 126, 252 and 792 sets. A
    // player's read rate and what the background gives him are rows of a value a text, and his silence costs
    // the larger of two: the silence weight's share of the first, and the second. With the baseline's silence
    // weight either can be the larger, so the last two games have a silence weight of nothing: there it is
    // what the background gives him. The games were looked for among those a sequence makes, on x86-64: in
    // each of the first three the silence of a set's players added one value after the other gives each of the
    // three decodes another best score, and so does what the step's reads say for a set added as a row; in
    // the second a player's read rate added one value after the other does too; and in each of the last two
    // what the background gives a player does.
    struct Game {
      uint64_t seed;
      int64_t skaters;
      double play_end;
      int64_t looks;
      bool by_background;
    };
    for (const Game& game :
         {Game{2347, 9, 32, 6, false},
          Game{99, 10, 32, 6, false},
          Game{2157, 12, 32, 6, false},
          Game{1220, 6, 32, 10, true},
          Game{1457, 12, 32, 5, true}}) {
      SolverLineupSettings settings = at_faceoff;
      if (game.by_background)
        settings.silence_weight = 0.0;
      Hand hand;
      OneStepGame(game.seed, game.skaters, game.play_end, game.looks, &hand);
      SolverLineupTrace trace;
      hand.Solve(settings, &trace);
      const std::string name = std::string(game.by_background ? "No silence weight: a" : "A") + " step of " +
          std::to_string(trace.events.size()) + " reads for team A's " + std::to_string(game.skaters) + ", sequence " +
          std::to_string(game.seed);
      const bool one_step = trace.steps.size() == 1 && trace.steps[0].first && trace.steps[0].play &&
          trace.channels.size() == 1 && trace.teams[0].players.size() == static_cast<size_t>(game.skaters);
      Expect(
          one_step &&
              trace.events.size() == static_cast<size_t>((trace.steps[0].i1 - trace.steps[0].i0) * game.looks) &&
              trace.events.size() >= 20,
          name + ": one period of one step of play, one channel, and every look of the step an event");
      if (one_step)
        ExpectAStepByHand(trace, settings, name);
    }
  }
  {
    // The steps' seconds and the play's seconds, in one game. Team A's five against five of team B, an instant
    // every 0.7 s from 0.05 s on, and play from 0.7 s to 48.79 s, which is one step of the stoppage and 23 of
    // play. The period begins so early that the seconds of its first steps have last places a sum of 48 s
    // cannot hold: the steps' seconds round as they are added, and each of the two sums is another double as
    // a row than one step after the other.
    SolverLineupSettings settings = lineup_baseline;
    Hand hand;
    hand.Instants(0.05, 0.7, 73).Play(0.7, 48.79).Period(0.7, 48.79);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
    // All of team A's five are read at one instant, the second of the eighth step.
    for (const char* number : {"11", "12", "13", "14", "15"})
      hand.Seen(20, kA, number);
    double instants = 0.0, in_order = 0.0, play_in_order = 0.0;
    std::vector<double> seconds, play;
    for (const SolverLineupStep& step : LineupSteps(hand.evidence, settings)) {
      instants += static_cast<double>(step.i1 - step.i0);
      seconds.push_back(step.t1 - step.t0);
      in_order += seconds.back();
      if (step.play) {
        play.push_back(seconds.back());
        play_in_order += seconds.back();
      }
    }
    const double as_row = LineupSum(seconds.data(), seconds.size());
    const double play_as_row = LineupSum(play.data(), play.size());
    Expect(
        seconds.size() == 24 && play.size() == 23 && instants == 70.0 && as_row != in_order &&
            play_as_row != play_in_order,
        "A period from 0.7 s: the steps' seconds and the play's each add up to two doubles, as a row and one "
        "after the other");
    // The steps' seconds are what the game's instants a second are counted over, and the decoder reads that
    // count in one place: where it asks whether a read is recent, which is fewer instants old than
    // fly_exit_recent_s seconds hold. It asks that of a player who leaves on the fly. So a swap on the fly is
    // made so cheap here that before every step of the play but its first a member of team A's one set leaves
    // and enters again, and a read stays recent for the seconds six instants take at the instants a second
    // counted over the seconds added one step after the other. Six instants after the read, before the third
    // step after its own, the read is then recent by the count over the row's seconds, which is a last place
    // more, and is not by the other count: leaving costs the first of fly_exit_recent_cost more by the one and
    // the second by the other.
    settings.fly_extra_cost = -40.0;
    settings.fly_exit_recent_s[0] = 6.0 / (instants / in_order);
    Expect(
        6.0 < settings.fly_exit_recent_s[0] * (instants / as_row) &&
            !(6.0 < settings.fly_exit_recent_s[0] * (instants / in_order)),
        "A read six instants old is recent by the instants a second over the row's seconds and not by those over "
        "the seconds added one after the other");
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(
        trace.steps.size() == 24 && trace.channels.size() == 1 && trace.events.size() == 5 &&
            trace.teams[0].players.size() == 5,
        "A period from 0.7 s: 24 steps, one channel, an event for each of team A's five");
    for (size_t round = 0; round < 3; ++round) {
      const std::vector<double> scores = ScoresOfFiveByHand(trace, round, settings);
      const std::vector<double>& best = trace.teams[0].rounds[round].best;
      Expect(
          best.size() == 1 && scores.size() == 1 && best[0] == scores[0],
          "A period from 0.7 s, decode " + std::to_string(round + 1) +
              ": the score of team A's one set worked out by hand, to the bit" +
              (best.size() == 1 && scores.size() == 1 ? Told(best[0], scores[0]) : std::string()));
    }
    // The play's seconds are what two players' time together is held against. Each of team A's five is read,
    // so every stay counts, and each two are on together for all of the play: their seconds together are the
    // play's added step by step, the play's seconds are the same added as a row, and the affinity of two
    // players is the logarithm of a quotient that differs from 1 in its last places alone. With the row's
    // sum it is one double, with the sum step by step in its place another.
    const double smooth = settings.line_smooth_s;
    const double together = std::log((play_in_order + smooth) / (play_in_order * play_in_order / play_as_row + smooth));
    Expect(
        together != std::log((play_in_order + smooth) / (play_in_order * play_in_order / play_in_order + smooth)),
        "With the play's seconds added one after the other two players' affinity would be another double");
    std::vector<double> wanted(25, together);
    for (size_t player = 0; player < 5; ++player)
      wanted[player * 5 + player] = 0.0;
    for (const size_t round : {size_t{1}, size_t{2}})
      Expect(
          trace.teams[0].rounds[round].affinity == wanted,
          "A period from 0.7 s: decode " + std::to_string(round + 1) +
              " starts from affinities worked out by hand with the play's seconds added as a row, to the bit" +
              Told(trace.teams[0].rounds[round].affinity[1], together));
  }
}

void TheStaysWorth() {
  // A stay counts for the affinities from exactly what its reads are worth, and not a last place above it.
  // A made-up game of 0.7 s of play, in which two of team A whose stays count have an affinity. It was
  // looked for: either product of what an event says whoever is on, fused into the sum after it, gives the
  // stay of the player worth least another worth.
  const SolverLineupSettings settings = lineup_baseline;
  const auto solve = [](const SolverLineupSettings& with, SolverLineupTrace* trace) {
    Hand hand;
    DecodeGame(218, 0.3, 30.7, 1, &hand);
    hand.Solve(with, trace);
  };
  SolverLineupTrace trace;
  solve(settings, &trace);
  // The player of team A whose stay is worth the least above nothing, and one whose stay is worth more.
  double worth[5];
  size_t least = 5, more = 5;
  for (size_t player = 0; player < 5; ++player)
    worth[player] = StayWorthByHand(trace, player);
  for (size_t player = 0; player < 5; ++player)
    if (worth[player] > 0 && (least == 5 || worth[player] < worth[least]))
      least = player;
  for (size_t player = 0; player < 5; ++player)
    if (least < 5 && player != least && worth[player] > worth[least])
      more = player;
  Expect(least < 5 && more < 5, "Two of team A are read, one for more than the other");
  if (least == 5 || more == 5)
    return;
  for (const bool counts : {true, false}) {
    SolverLineupSettings at = settings;
    at.line_min_evidence = counts ? worth[least] : std::nextafter(worth[least], 2 * worth[least]);
    SolverLineupTrace second;
    solve(at, &second);
    Expect(
        (second.teams[0].rounds[1].affinity[least * 5 + more] != 0.0) == counts,
        counts ? "A stay counts where its reads are worth exactly what is asked, worked out by hand"
               : "And does not where a last place more is asked");
  }
}

void TheAffinities() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0;
  // Two teams of five, each its one set. Half a second of play, in one step. 11 and 12 are read in the
  // stoppage before it, so their stays count; nobody else is read. Each of the two has half a second of play,
  // and the two have it together; a game's play counts as one second at least.
  const auto game = [](Hand* hand) {
    hand->Instants(0.25, 0.5, 120).Play(30, 30.5).Period(30, 30.5);
    hand->Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
    hand->Seen(40, kA, "11").Seen(41, kA, "12");
  };
  const double smooth = 30.0;
  {
    Hand hand;
    game(&hand);
    SolverLineupTrace trace;
    hand.Solve(settings, &trace);
    Expect(
        trace.steps.size() == 11 && trace.steps[10].play && trace.steps[10].t1 - trace.steps[10].t0 == 0.5,
        "Ten steps of the stoppage and one of play, half a second long");
    const double together = std::log((0.5 + smooth) / (0.5 * 0.5 / 1.0 + smooth));
    std::vector<double> wanted(25, 0.0);
    wanted[0 * 5 + 1] = wanted[1 * 5 + 0] = together;
    for (const size_t round : {size_t{1}, size_t{2}})
      Expect(
          trace.teams[0].rounds[round].affinity == wanted,
          "Decode " + std::to_string(round + 1) +
              " starts from the affinities of the decode before: two players whose stays count, by their play" +
              " together; nothing for a player who is never read, and nothing for a player with himself");
    Expect(
        trace.teams[1].rounds[1].affinity == std::vector<double>(25, 0.0), "A team nobody of which is read has none");
    Expect(together > 0.008 && together < 0.009, "More together than chance: above 0");
  }
  {
    // The same where the period begins at its faceoff: the half second of play is the game's first step,
    // and the two are read in it.
    SolverLineupSettings at_once = settings;
    at_once.pre_period_s = 0.0;
    Hand hand;
    hand.Instants(0.25, 0.5, 120).Play(30, 30.5).Period(30, 30.5);
    hand.Skaters(kA, {11, 12, 13, 14, 15}).Skaters(kB, {31, 32, 33, 34, 35});
    hand.Seen(60, kA, "11").Seen(60, kA, "12");
    SolverLineupTrace trace;
    hand.Solve(at_once, &trace);
    std::vector<double> wanted(25, 0.0);
    wanted[0 * 5 + 1] = wanted[1 * 5 + 0] = std::log((0.5 + smooth) / (0.5 * 0.5 / 1.0 + smooth));
    Expect(
        trace.steps.size() == 1 && trace.steps[0].play && trace.teams[0].rounds[1].affinity == wanted,
        "A game of one step, of play: the two players' half second together counts");
  }
  {
    // An affinity is held inside the clip.
    SolverLineupSettings clipped = settings;
    clipped.line_clip = 0.005;
    Hand hand;
    game(&hand);
    SolverLineupTrace trace;
    hand.Solve(clipped, &trace);
    std::vector<double> wanted(25, 0.0);
    wanted[0 * 5 + 1] = wanted[1 * 5 + 0] = 0.005;
    Expect(trace.teams[0].rounds[1].affinity == wanted, "An affinity above the clip is the clip");
  }
  {
    // A stay counts where its reads are worth line_min_evidence: with the most the key takes, none does.
    SolverLineupSettings strict = settings;
    strict.line_min_evidence = 1000.0;
    Hand hand;
    game(&hand);
    SolverLineupTrace trace;
    hand.Solve(strict, &trace);
    Expect(
        trace.teams[0].rounds[1].affinity == std::vector<double>(25, 0.0),
        "Stays whose reads are worth less than line_min_evidence do not count");
  }
}

void TheLongRoster() {
  SolverLineupSettings settings = lineup_baseline;
  settings.step_seconds = 2.0;
  settings.max_skaters = 6;
  // Eight skaters of team A and seven of team B, room for six of each.
  const auto game = [](Hand* hand) {
    hand->Instants(0.25, 0.5, 120).Play(30, 50).Period(30, 50);
    hand->Skaters(kA, {11, 12, 13, 14, 15, 16, 17, 18}).Skaters(kB, {31, 32, 33, 34, 35, 36, 37});
  };
  {
    // Team A's numbers on looks of its colour: 11 at no instant, 12 at two, 13 at two by three looks, 14 at
    // two, 15 at three, 16 at two, 17 at one, and 18 at one by two looks.
    Hand hand;
    game(&hand);
    hand.Seen(0, kA, "17"); // the game's first instant is one like any other
    hand.Seen(20, kA, "12").Seen(21, kA, "12");
    hand.Seen(22, kA, "13").Seen(22, kA, "13").Seen(23, kA, "13"); // two looks of one instant count once
    hand.Seen(24, kA, "14");
    hand.Seen(25, kA, "15").Seen(26, kA, "15").Seen(27, kA, "15");
    hand.Seen(28, kA, "16").Seen(29, kA, "16");
    hand.Seen(31, kB, "18").Seen(32, kB, "18").Seen(33, kB, "18").Seen(34, kB, "18"); // on the other team's colour
    hand.Look(35, 0.0).Read("11", 0.9).Look(36, 0.0).Read("11", 0.9).Look(37, 0.0).Read("11", 0.9); // on neither's
    hand.Seen(3, kA, "14"); // outside every step: it counts all the same
    hand.Seen(40, kA, "18").Seen(40, kA, "18"); // the cut turns on these: one instant, two looks
    SolverLineupTrace trace;
    const SolverLineup lineup = hand.Solve(settings, &trace);
    // By instants: 15 (3), 12, 13, 14, 16 (2 each), then 17 and 18 (1 each), of whom 17 is the earlier in the
    // roster, and 11 (0). By looks 18 would have two, and 17 would be left out in his place.
    Expect(
        lineup.left_out[0] == std::vector<int>({11, 18}),
        "Left out: 11, read at no instant of the team's colour, and 18, read at one as 17 is and later in the "
        "roster; his two looks of that instant count once");
    Expect(lineup.left_out[1] == std::vector<int>({37}), "Of seven who are never read, the last of the roster");
    Expect(
        trace.teams[0].players == std::vector<std::string>({"12", "13", "14", "15", "16", "17"}),
        "Those kept stand in the roster's order");
    Expect(
        lineup.stays.size() == 15 && lineup.stays[0].empty() && lineup.stays[7].empty() && lineup.stays[14].empty(),
        "Who is left out has no stay");
    Expect(
        std::find(trace.vocabulary.begin(), trace.vocabulary.end(), "11") == trace.vocabulary.end(),
        "And his number is no text");
  }
  {
    // A tie for the last place goes to the earlier of the roster.
    Hand hand;
    game(&hand);
    for (const char* number : {"11", "12", "13", "14", "15", "16", "17", "18"})
      hand.Seen(20, kA, number);
    hand.Seen(21, kA, "18").Seen(22, kA, "17");
    const SolverLineup lineup = hand.Solve(settings);
    Expect(lineup.left_out[0] == std::vector<int>({15, 16}), "Of six read equally often, the first four stay");
    // A read under the floor does not count; a look exactly between the teams is neither's.
    Hand under;
    game(&under);
    for (const char* number : {"11", "12", "13", "14", "15"})
      under.Seen(20, kA, number);
    under.Look(21, 3.0).Read("17", 0.6499);
    under.Look(22, 3.0).Read("18", 0.65);
    under.Look(23, 0.0).Read("17", 0.9);
    Expect(
        under.Solve(settings).left_out[0] == std::vector<int>({16, 17}),
        "18 is read at the floor, 17 below it and on no team's colour");
    // Team B's colour is the other side: a look just on its side counts for it, and a look of team A's
    // colour does not, however often it reads team B's number.
    Hand theirs;
    game(&theirs);
    theirs.Look(20, -1e-9).Read("37", 0.9);
    theirs.Seen(21, kA, "36").Seen(22, kA, "36");
    Expect(
        theirs.Solve(settings).left_out[1] == std::vector<int>({36}),
        "A look a little on team B's side reads a skater of team B; looks of team A's colour read none");
  }
  {
    // Exactly as many as there is room for: nobody is left out.
    SolverLineupSettings eight = settings;
    eight.max_skaters = 8;
    Hand hand;
    game(&hand);
    const SolverLineup lineup = hand.Solve(eight);
    Expect(lineup.left_out[0].empty() && lineup.left_out[1].empty(), "A roster of eight with room for eight");
    eight.max_skaters = 7;
    Expect(
        hand.Solve(eight).left_out[0] == std::vector<int>({18}) && hand.Solve(eight).left_out[1].empty(),
        "And of seven");
  }
}

void TheRefusals() {
  Hand hand;
  hand.Instants(0.25, 0.5, 100).Play(10, 40).Period(10, 40).Skaters(kA, {11, 12, 13, 14, 15});
  const auto refuses =
      [&](const SolverLineupSettings& settings, const SolverModel::Lineup& tables, const std::string& words) {
        return Refuses(SolveLineup(hand.Front(), settings, tables).status(), absl::StatusCode::kInvalidArgument, words);
      };
  Expect(
      SolveLineup(hand.Front(), lineup_baseline, model.lineup).ok(),
      "The baseline's settings and the model's tables are taken");
  // What the decoder divides by or takes the logarithm of.
  const std::vector<std::pair<const char*, double SolverLineupSettings::*>> divisors = {
      {"fly_enter_ref", &SolverLineupSettings::fly_enter_ref},
      {"line_smooth_s", &SolverLineupSettings::line_smooth_s},
      {"bg_floor", &SolverLineupSettings::bg_floor},
      {"rate_prior_instants", &SolverLineupSettings::rate_prior_instants},
      {"silence_shape", &SolverLineupSettings::silence_shape}};
  for (const auto& [name, member] : divisors) {
    SolverLineupSettings settings = lineup_baseline;
    settings.*member = 0.0;
    Expect(
        refuses(settings, model.lineup, std::string("Decoder L cannot run with ") + name + " at 0 or below"),
        std::string(name) + " at 0 is refused by name");
    settings.*member = -1.0;
    Expect(
        refuses(settings, model.lineup, std::string("Decoder L cannot run with ") + name + " at 0 or below"),
        std::string(name) + " below 0 is refused by name");
    settings.*member = std::nan("");
    Expect(
        refuses(settings, model.lineup, std::string("Decoder L cannot run with ") + name + " at 0 or below"),
        std::string(name) + " as no number is refused by name");
    settings.*member = 1e-9;
    Expect(SolveLineup(hand.Front(), settings, model.lineup).ok(), std::string(name) + " a little above 0 is taken");
  }
  for (const int64_t skaters : {int64_t{4}, int64_t{26}, int64_t{0}, int64_t{-1}}) {
    SolverLineupSettings settings = lineup_baseline;
    settings.max_skaters = skaters;
    Expect(
        refuses(settings, model.lineup, "Decoder L cannot run with max_skaters outside 5 to 25"),
        "max_skaters " + std::to_string(skaters) + " is refused by name");
  }
  for (const int64_t skaters : {int64_t{5}, int64_t{25}}) {
    SolverLineupSettings settings = lineup_baseline;
    settings.max_skaters = skaters;
    Expect(
        SolveLineup(hand.Front(), settings, model.lineup).ok(), "max_skaters " + std::to_string(skaters) + " is taken");
  }
  // Of two faults the first in this order is told.
  {
    SolverLineupSettings settings = lineup_baseline;
    settings.silence_shape = 0.0;
    settings.max_skaters = 30;
    Expect(
        refuses(settings, model.lineup, "Decoder L cannot run with silence_shape at 0 or below"),
        "A setting's fault before the roster's bound");
    SolverModel::Lineup tables = model.lineup;
    tables.fly_leave_by_age.clear();
    Expect(refuses(settings, tables, "Decoder L cannot run with silence_shape at 0 or below"), "And before a table's");
  }
  // The model's four tables.
  const std::vector<std::pair<const char*, SolverAgeTable SolverModel::Lineup::*>> tables = {
      {"stop_leave_by_age", &SolverModel::Lineup::stop_leave_by_age},
      {"stop_enter_by_rest", &SolverModel::Lineup::stop_enter_by_rest},
      {"fly_leave_by_age", &SolverModel::Lineup::fly_leave_by_age},
      {"fly_enter_by_rest", &SolverModel::Lineup::fly_enter_by_rest}};
  for (const auto& [name, member] : tables) {
    const std::string table = std::string("Decoder L cannot run with the model's table ") + name + ": ";
    SolverModel::Lineup changed = model.lineup;
    (changed.*member).clear();
    Expect(refuses(lineup_baseline, changed, table + "it has no knot"), std::string(name) + " without a knot");
    changed = model.lineup;
    (changed.*member)[3][0] = (changed.*member)[2][0];
    Expect(
        refuses(lineup_baseline, changed, table + "its knots do not ascend"),
        std::string(name) + " with two knots at one age");
    changed = model.lineup;
    (changed.*member)[8][0] = 1.0;
    Expect(
        refuses(lineup_baseline, changed, table + "its knots do not ascend"),
        std::string(name) + " with its last knot before the others");
    changed = model.lineup;
    (changed.*member)[1][0] = (changed.*member)[0][0];
    Expect(
        refuses(lineup_baseline, changed, table + "its knots do not ascend"),
        std::string(name) + " with its second knot at the first's age");
    changed = model.lineup;
    (changed.*member)[0][0] = (changed.*member)[1][0] + 1.0;
    Expect(
        refuses(lineup_baseline, changed, table + "its knots do not ascend"),
        std::string(name) + " with its first knot after the second");
    for (const double value : {0.0, 1.0, -0.1, 1.5, std::nan("")}) {
      changed = model.lineup;
      (changed.*member)[0][1] = value;
      Expect(
          refuses(lineup_baseline, changed, table + "it holds a value that is no probability between 0 and 1"),
          std::string(name) + " with the value " + std::to_string(value));
      changed = model.lineup;
      (changed.*member)[8][1] = value;
      Expect(
          refuses(lineup_baseline, changed, table + "it holds a value that is no probability between 0 and 1"),
          std::string(name) + " with the last value " + std::to_string(value));
    }
    changed = model.lineup;
    (changed.*member) = {{{30.0, 0.5}}};
    Expect(SolveLineup(hand.Front(), lineup_baseline, changed).ok(), std::string(name) + " of one knot is taken");
  }
}

// ---- The measured decoder: the table.

struct Solved {
  SolverCaseGame game;
  SolverEvidence view;
};
std::map<std::string, std::unique_ptr<Solved>> solved_games;
const Solved& GameOf(const std::string& name) {
  auto& entry = solved_games[name];
  if (!entry) {
    entry = std::make_unique<Solved>();
    entry->game = MakeSolverCaseGame(SolverCaseGames().at(name));
    entry->view = Take(MakeSolverEvidence(SolverCaseEvidence(entry->game)), name + ": the evidence");
  }
  return *entry;
}
SolverCaseRun RunOf(const std::string& name) {
  for (const auto& run : SolverCaseRuns())
    if (run.name == name)
      return run;
  std::cerr << "FAILED: no run is called " << name << '\n';
  std::exit(1);
}

// A run of the decoder: a run of solver_cases.py, and what is set otherwise for the decoder: its settings,
// its tables by age, and the game's periods, each from the first of its stretches of play to the last,
// counted from 0. A run that names no period has the game's one.
struct LineupRun {
  std::string name;
  SolverCaseRun base;
  SolverLineupSettings settings;
  std::vector<std::pair<size_t, size_t>> periods;
  // The four tables by age: the model's, but for a run that has its own.
  SolverModel::Lineup tables = model.lineup;
};
// The 22 runs of solver_cases.py, and the decoder's own seventeen: each a run of those with settings,
// tables or periods set otherwise.
std::vector<LineupRun> LineupRuns() {
  std::vector<LineupRun> runs;
  for (const auto& run : SolverCaseRuns())
    runs.push_back({run.name, run, lineup_baseline, {}, model.lineup});
  const auto extra = [&runs](const char* name, const char* base, std::vector<std::pair<size_t, size_t>> periods = {})
      -> SolverLineupSettings& {
    runs.push_back({name, RunOf(base), lineup_baseline, std::move(periods), model.lineup});
    return runs.back().settings;
  };
  // A roster of ten with room for seven.
  extra("roster_too_long", "two_lines").max_skaters = 7;
  // And with room for eight, read by two readers.
  extra("too_long_both_readers", "second_reader").max_skaters = 8;
  // No line prior.
  extra("no_line_prior", "change_on_the_fly").line_weight = 0.0;
  // A step of one instant.
  extra("one_instant_a_step", "same_twice").step_seconds = 0.5;
  // Steps of 4.2 s, and the free change six seconds into a stoppage.
  {
    SolverLineupSettings& settings = extra("long_steps", "few_reads");
    settings.step_seconds = 4.2;
    settings.stop_change_after_s = 6.0;
  }
  // Two periods, of two stretches of play and of three; and three periods under two readers, the first of
  // one stretch.
  extra("two_periods", "two_lines", {{0, 1}, {2, 4}});
  extra("three_periods", "second_reader", {{0, 0}, {1, 2}, {3, 4}});
  // A swap on the fly is cheaper for a minute after another: longer than a stoppage lasts, and longer than
  // a period's first faceoff is away.
  extra("long_burst_window", "change_on_the_fly", {{0, 2}, {3, 4}}).fly_burst_window_s = 60.0;
  // Whoever does not start a period has rested 880 s: twenty seconds on, his age is past the tables' end.
  extra("long_rest", "change_on_the_fly", {{0, 1}, {2, 4}}).rest_at_period_start_s = 880.0;
  // Steps of a minute: every stoppage and every stretch of play is one step, and two of the three periods
  // are two steps.
  extra("a_step_a_stretch", "misread_team_mate", {{0, 0}, {1, 1}, {2, 4}}).step_seconds = 60.0;
  // A period's steps begin thirty seconds before its first faceoff, ten before the period before it ends:
  // those ten seconds' instants are the later period's.
  extra("periods_overlap", "two_lines", {{0, 1}, {2, 4}}).pre_period_s = 30.0;
  // A stay counts for the affinities from 40 on, which about half the stays' reads are worth; from 0 on,
  // which a stay without a read is worth; and affinities held inside 0.3, which most are beyond.
  extra("much_line_evidence", "near_colours").line_min_evidence = 40.0;
  extra("any_line_evidence", "few_reads").line_min_evidence = 0.0;
  extra("tight_line_clip", "two_lines").line_clip = 0.3;
  // Silence costs a hundredth of a player's rate: less than what his number's background alone gives.
  extra("low_silence_weight", "few_reads").silence_weight = 0.01;
  // Steps of a second, and a swap on the fly cheaper for a second and a half after another: in the next
  // step and in no later one.
  {
    SolverLineupSettings& settings = extra("short_burst_window", "change_on_the_fly");
    settings.step_seconds = 0.9;
    settings.fly_burst_window_s = 1.5;
  }
  // Tables by age that turn at 0, 1, 2 and 3 s, where the model's are level, walked in steps of a second:
  // whether a player who has just changed is new, or a second old, shows in the scores. At a stoppage a new
  // player is likelier to leave and to enter than not, so a player who changed in one swap of a stoppage
  // gains by leaving and entering again in the next: the age he has between the swaps shows too.
  extra("steep_tables", "change_on_the_fly", {{0, 1}, {2, 4}}).step_seconds = 0.9;
  SolverModel::Lineup& steep = runs.back().tables;
  steep.stop_leave_by_age = {
      {0, 0.7}, {1, 0.05}, {2, 0.2}, {3, 0.1}, {25, 0.339}, {52.5, 0.675}, {90, 0.8}, {150, 0.725}};
  steep.stop_enter_by_rest = {
      {0, 0.6}, {1, 0.02}, {2, 0.1}, {3, 0.03}, {52.5, 0.163}, {105, 0.29}, {210, 0.43}, {480, 0.205}};
  steep.fly_leave_by_age = {
      {0, 0.004}, {1, 0.0002}, {2, 0.001}, {3, 0.0004}, {37.5, 0.00125}, {70, 0.00852}, {115, 0.01335}, {150, 0.01002}};
  steep.fly_enter_by_rest = {
      {0, 0.002},
      {1, 0.0001},
      {2, 0.0008},
      {3, 0.0002},
      {52.5, 0.00036},
      {105, 0.00288},
      {210, 0.00445},
      {480, 0.00317}};
  return runs;
}

struct LineupSolved {
  SolverEvidence view;
  SolverPaths paths;
  SolverLineup lineup;
  SolverLineupTrace trace;
};
std::map<std::string, std::unique_ptr<LineupSolved>> solved_runs;
const LineupSolved& Solve(const LineupRun& run) {
  auto& entry = solved_runs[run.name];
  if (!entry) {
    entry = std::make_unique<LineupSolved>();
    const Solved& made = GameOf(run.base.game);
    entry->view = made.view;
    if (!run.periods.empty()) {
      entry->view.periods.clear();
      for (const auto& period : run.periods)
        entry->view.periods.push_back({made.view.play.at(period.first).start, made.view.play.at(period.second).end});
    }
    SolverFrontSettings front = front_baseline;
    if (run.base.both)
      front.readers = {"pinned", "stock"};
    entry->paths = Take(
        SolvePaths(entry->view, SolverCaseRoster(run.base, made.game), front, paths_baseline, model),
        run.name + ": the front end and decoder T");
    entry->lineup =
        Take(SolveLineup(entry->paths.front, run.settings, run.tables, {}, &entry->trace), run.name + ": decoder L");
  }
  return *entry;
}
const LineupSolved& Solve(const std::string& name) {
  for (const auto& run : LineupRuns())
    if (run.name == name)
      return Solve(run);
  std::cerr << "FAILED: no run of the decoder is called " << name << '\n';
  std::exit(1);
}

void TheMeasuredDecoder() {
  const auto runs = LineupRuns();
  Expect(runs.size() == 39 && kLineupRuns.size() == runs.size(), "The table has a row for each of the 39 runs");
  size_t with_steps = 0, two_channels = 0, stays = 0, left_out = 0, periods = 0, several_periods = 0;
  for (const auto& run : runs) {
    const LineupSolved& solved = Solve(run);
    const SolverLineupTrace& trace = solved.trace;
    const auto row =
        std::find_if(kLineupRuns.begin(), kLineupRuns.end(), [&](const LineupRunRow& r) { return run.name == r.run; });
    if (row == kLineupRuns.end()) {
      Expect(false, run.name + ": the table has no row for the run");
      continue;
    }
    Expect(solved.lineup.ran == row->ran, run.name + ": whether the decoder has an answer");
    SolverCaseDigest steps;
    for (const auto& step : trace.steps) {
      steps.Add(static_cast<int64_t>(step.play ? 1 : 0));
      steps.Add(static_cast<int64_t>(step.before));
      steps.Add(static_cast<int64_t>(step.first ? 1 : 0));
      steps.Add(step.i0);
      steps.Add(step.i1);
      steps.Add(step.t0);
      steps.Add(step.t1);
      steps.Add(step.to_faceoff);
    }
    Expect(
        trace.steps.size() == row->steps && steps.value() == row->steps_digest, run.name + ": the steps, to the bit");
    SolverCaseDigest events;
    for (const auto& event : trace.events) {
      events.Add(event.look);
      events.Add(static_cast<int64_t>(event.channel));
      events.Add(static_cast<int64_t>(event.text));
      events.Add(static_cast<int64_t>(event.step));
    }
    Expect(
        trace.channels.size() == row->channels && trace.vocabulary.size() == row->texts &&
            trace.events.size() == row->events && events.value() == row->events_digest,
        run.name + ": the channels, the texts and the events");
    with_steps += trace.steps.empty() ? 0 : 1;
    two_channels += trace.channels.size() == 2 ? 1 : 0;
    size_t firsts = 0;
    for (const auto& step : trace.steps)
      firsts += step.first ? 1 : 0;
    periods += firsts;
    several_periods += firsts > 1 ? 1 : 0;

    for (const size_t t : {size_t{0}, size_t{1}}) {
      const char team = t == 0 ? 'A' : 'B';
      const auto of = std::find_if(kLineupTeams.begin(), kLineupTeams.end(), [&](const LineupTeamRow& r) {
        return run.name == r.run && r.team == team;
      });
      if (trace.steps.empty()) {
        Expect(of == kLineupTeams.end(), run.name + ": no row of a team where there is no step");
        continue;
      }
      if (of == kLineupTeams.end()) {
        Expect(false, run.name + ": the table has no row for team " + team);
        continue;
      }
      const auto& traced = trace.teams[t];
      Expect(traced.players.size() == of->players, run.name + ": team " + team + "'s players");
      double rates = 0.0, backgrounds = 0.0, affinities = 0.0;
      for (size_t round = 0; round < 3; ++round) {
        SolverCaseDigest decoded;
        for (const uint32_t set : traced.rounds[round].decoded)
          decoded.Add(static_cast<int64_t>(set));
        const auto sets = std::find_if(kLineupSets.begin(), kLineupSets.end(), [&](const LineupSetsRow& r) {
          return run.name == r.run && r.team == team && r.decode == round + 1;
        });
        Expect(
            sets != kLineupSets.end() && traced.rounds[round].decoded.size() == trace.steps.size() &&
                decoded.value() == sets->digest,
            run.name + ": team " + team + ", decode " + std::to_string(round + 1) + ": the set of every step");
        // What the sets were chosen by: the score the best set ends each period with, and every set's.
        const auto scores = std::find_if(kLineupScores.begin(), kLineupScores.end(), [&](const LineupScoresRow& r) {
          return run.name == r.run && r.team == team && r.decode == round + 1;
        });
        double best = 0.0, total = 0.0;
        for (const double score : traced.rounds[round].best)
          best += score;
        for (const double score : traced.rounds[round].total)
          total += score;
        Expect(
            scores != kLineupScores.end() && traced.rounds[round].best.size() == firsts &&
                traced.rounds[round].total.size() == firsts && scores->periods == firsts,
            run.name + ": team " + team + ", decode " + std::to_string(round + 1) + ": a score for each period");
        if (scores != kLineupScores.end()) {
          Expect(
              Near(best, scores->best),
              run.name + ": team " + team + ", decode " + std::to_string(round + 1) +
                  ": the scores of the sets the periods end with" + Told(best, scores->best));
          Expect(
              Near(total, scores->total),
              run.name + ": team " + team + ", decode " + std::to_string(round + 1) +
                  ": the scores every set ends the periods with" + Told(total, scores->total));
        }
        for (const auto& channel : traced.rounds[round].rate)
          for (const double rate : channel)
            rates += rate;
        for (const auto& channel : traced.rounds[round].background)
          for (const double rate : channel)
            backgrounds += rate;
        for (const double affinity : traced.rounds[round].affinity)
          affinities += std::fabs(affinity);
      }
      const auto sums = std::find_if(kLineupRates.begin(), kLineupRates.end(), [&](const LineupRatesRow& r) {
        return run.name == r.run && r.team == team;
      });
      if (sums == kLineupRates.end()) {
        Expect(false, run.name + ": the table has no row for team " + team + "'s rates");
        continue;
      }
      Expect(Near(rates, sums->rates), run.name + ": team " + team + "'s rates");
      Expect(Near(backgrounds, sums->backgrounds), run.name + ": team " + team + "'s backgrounds");
      Expect(Near(affinities, sums->affinities), run.name + ": team " + team + "'s affinities");
      std::vector<int> out;
      for (const auto& r : kLineupLeftOut)
        if (run.name == r.run && r.team == team)
          out.push_back(r.number);
      Expect(solved.lineup.left_out[t] == out, run.name + ": who of team " + team + " is left out");
      left_out += out.size();
    }

    std::vector<const LineupSkaterRow*> rows;
    for (const auto& r : kLineupSkaters)
      if (run.name == r.run)
        rows.push_back(&r);
    const auto& skaters = solved.paths.skaters;
    Expect(
        rows.size() == skaters.size() && solved.lineup.stays.size() == skaters.size(), run.name + ": a row a skater");
    for (size_t s = 0; s < std::min(rows.size(), skaters.size()); ++s) {
      const std::string who =
          run.name + ": " + SolverTeamName(skaters[s].team) + " " + std::to_string(skaters[s].number);
      Expect(
          rows[s]->team == SolverTeamName(skaters[s].team) && rows[s]->number == skaters[s].number,
          who + " stands where the table has him");
      SolverCaseDigest bounds;
      for (const auto& stay : solved.lineup.stays[s]) {
        bounds.Add(stay.start);
        bounds.Add(stay.end);
      }
      Expect(
          solved.lineup.stays[s].size() == rows[s]->stays && bounds.value() == rows[s]->digest,
          who + ": his stays, bound for bound");
      stays += solved.lineup.stays[s].size();
    }
  }
  // The table is of games that have something in them.
  Expect(
      with_steps == 37 && two_channels == 3 && periods == 46 && several_periods == 7 && stays > 1000 && left_out == 10,
      "37 runs with steps, three with two channels, 46 periods, seven runs with more than one, ten skaters left out");
}

// ---- What the cases are for.

// A mask over the seconds of a game: the seconds from a time in milliseconds up to another, each rounded.
std::vector<bool> Seconds(const std::vector<std::pair<int64_t, int64_t>>& spans_ms, int64_t seconds) {
  std::vector<bool> mask(static_cast<size_t>(seconds), false);
  for (const auto& span : spans_ms) {
    const int64_t first =
        std::max<int64_t>(static_cast<int64_t>(RoundHalfEven(static_cast<double>(span.first) / 1000.0)), 0);
    const int64_t past =
        std::min<int64_t>(static_cast<int64_t>(RoundHalfEven(static_cast<double>(span.second) / 1000.0)), seconds);
    for (int64_t s = first; s < past; ++s)
      mask[static_cast<size_t>(s)] = true;
  }
  return mask;
}
// Of a skater in a run: the seconds of play he was on, those of them he is shown, and the seconds of play
// he is shown and was not on.
struct Shown {
  int64_t on = 0, right = 0, wrong = 0;
};
Shown ShownOf(const std::string& run_name, SolverTeam team, int number) {
  const LineupSolved& solved = Solve(run_name);
  LineupRun run;
  for (const auto& r : LineupRuns())
    if (r.name == run_name)
      run = r;
  const Solved& made = GameOf(run.base.game);
  const int64_t seconds = SolverSeconds(made.view.instant_t);
  const std::vector<bool> play = PlaySeconds(made.view.play, seconds);
  const auto truth = made.game.truth.find({SolverTeamName(team), number});
  const std::vector<bool> was =
      Seconds(truth == made.game.truth.end() ? std::vector<std::pair<int64_t, int64_t>>() : truth->second, seconds);
  Shown shown;
  for (size_t s = 0; s < solved.paths.skaters.size(); ++s) {
    if (!(solved.paths.skaters[s] == SolverSkater{team, number}))
      continue;
    const std::vector<bool> mask = SecondsMask(solved.lineup.stays[s], seconds);
    for (int64_t second = 0; second < seconds; ++second) {
      const size_t at = static_cast<size_t>(second);
      if (!play[at])
        continue;
      shown.on += was[at] ? 1 : 0;
      shown.right += was[at] && mask[at] ? 1 : 0;
      shown.wrong += !was[at] && mask[at] ? 1 : 0;
    }
  }
  return shown;
}
// Whether everybody who played in a run is shown for nine tenths of his play and for at most `wrong`
// seconds beside it.
bool Everybody(const std::string& run_name, int64_t wrong) {
  const LineupSolved& solved = Solve(run_name);
  bool all = !solved.paths.skaters.empty();
  for (const auto& skater : solved.paths.skaters) {
    const Shown shown = ShownOf(run_name, skater.team, skater.number);
    if (10 * shown.right < 9 * shown.on || shown.wrong > wrong) {
      all = false;
      std::cerr << "  " << run_name << ": " << SolverTeamName(skater.team) << " " << skater.number << " on " << shown.on
                << ", shown and on " << shown.right << ", shown and not on " << shown.wrong << '\n';
    }
  }
  return all;
}

void TheCases() {
  // Two lines a team that take turns: every skater's stays are found.
  Expect(Everybody("two_lines", 10), "Two lines a team: each skater is shown while his line plays");
  // The same evidence twice gives the same answer.
  {
    const LineupSolved& first = Solve("same_twice");
    SolverLineupTrace trace;
    const SolverLineup again =
        Take(SolveLineup(first.paths.front, lineup_baseline, model.lineup, {}, &trace), "the same again");
    bool same = again.stays.size() == first.lineup.stays.size();
    for (size_t s = 0; same && s < again.stays.size(); ++s) {
      same = again.stays[s].size() == first.lineup.stays[s].size();
      for (size_t i = 0; same && i < again.stays[s].size(); ++i)
        same = again.stays[s][i].start == first.lineup.stays[s][i].start &&
            again.stays[s][i].end == first.lineup.stays[s][i].end;
    }
    Expect(same && trace.teams[0].rounds[2].decoded == first.trace.teams[0].rounds[2].decoded, "The same twice");
  }
  // 17 is worn by both teams: colour gives each read to its team.
  for (const SolverTeam team : {kA, kB}) {
    const Shown shown = ShownOf("number_on_both_teams", team, 17);
    Expect(
        shown.on > 0 && 10 * shown.right >= 9 * shown.on && 10 * shown.wrong <= shown.on,
        std::string("A number on both teams: team ") + SolverTeamName(team) + "'s 17 is shown in its own stretches");
  }
  // A 13 leaves 23 s into the third stretch and A 21 comes on two seconds later, on the fly.
  {
    const Shown off = ShownOf("change_on_the_fly", kA, 13), on = ShownOf("change_on_the_fly", kA, 21);
    Expect(
        off.on == 123 && off.right == off.on && off.wrong <= 10,
        "A change on the fly: 13 is shown to the change and at most ten seconds past it");
    Expect(on.on == 125 && on.on - on.right <= 10 && on.wrong == 0, "And 21 from at most ten seconds after it");
    // In the third stretch (150 to 200 s) the two share the place: neither is shown for all of it.
    const LineupSolved& solved = Solve("change_on_the_fly");
    const Solved& made = GameOf("change_on_the_fly");
    const int64_t seconds = SolverSeconds(made.view.instant_t);
    int64_t both = 0, neither = 0;
    for (size_t s = 0; s < solved.paths.skaters.size(); ++s)
      for (size_t r = 0; r < solved.paths.skaters.size(); ++r) {
        if (!(solved.paths.skaters[s] == SolverSkater{kA, 13}) || !(solved.paths.skaters[r] == SolverSkater{kA, 21}))
          continue;
        const auto left = SecondsMask(solved.lineup.stays[s], seconds),
                   came = SecondsMask(solved.lineup.stays[r], seconds);
        for (size_t second = 150; second < 200; ++second) {
          both += left[second] && came[second] ? 1 : 0;
          neither += !left[second] && !came[second] ? 1 : 0;
        }
      }
    Expect(both == 0 && neither == 0, "One of the two is on in every second of that stretch, never both");
  }
  // The roster lists A 99, who is not there.
  {
    const LineupSolved& solved = Solve("roster_line_nobody_wears");
    bool none = false;
    for (size_t s = 0; s < solved.paths.skaters.size(); ++s)
      if (solved.paths.skaters[s] == SolverSkater{kA, 99})
        none = solved.lineup.stays[s].empty();
    Expect(none, "A roster line nobody wears has no stay");
    Expect(Everybody("roster_line_nobody_wears", 10), "And the others are shown as before");
  }
  // The roster prints 75 where 21 is worn: decoder L runs on the repaired roster.
  {
    const LineupSolved& solved = Solve("number_the_roster_lacks");
    const Shown found = ShownOf("number_the_roster_lacks", kA, 21);
    Expect(found.on > 0 && 10 * found.right >= 9 * found.on, "A number the roster lacks: the discovered 21 is shown");
    Expect(
        std::find(solved.paths.skaters.begin(), solved.paths.skaters.end(), SolverSkater{kA, 75}) ==
            solved.paths.skaters.end(),
        "And 75, which made room, is no player of the decoder's");
  }
  // A 15's number is never read: the decoder places him by who else is on.
  {
    const Shown unread = ShownOf("player_never_read", kA, 15);
    Expect(
        unread.on == 150 && 10 * unread.right >= 9 * unread.on && unread.wrong <= 10,
        "A player who is never read is shown with his line");
    Expect(Everybody("player_never_read", 10), "And nobody is shown in his place for long");
  }
  // A goalie stands in his crease and is read: he is no player of the decoder's.
  Expect(Everybody("goalie_stands", 10), "A goalie who is read: no skater gets his time");
  // A body that stands all game and reads 12: this decoder does not know standing from skating.
  {
    const Shown standing = ShownOf("standing_body", kA, 12);
    Expect(
        standing.right == standing.on && standing.wrong > 50,
        "A standing body that reads a skater's number is taken for him");
  }
  // A 18 is read as 13 one time in five: A 13 is not shown in the stretches only 18 plays.
  {
    const Shown misread = ShownOf("misread_team_mate", kA, 13);
    Expect(
        misread.wrong <= 10 && 10 * misread.right >= 9 * misread.on,
        "A team-mate's misread number gives 13 no stay of its own");
  }
  // A one-digit number and a 10.
  {
    const Shown seven = ShownOf("one_digit_number", kA, 7), ten = ShownOf("one_digit_number", kB, 10);
    Expect(
        seven.on > 0 && 10 * seven.right >= 9 * seven.on && ten.on > 0 && 10 * ten.right >= 9 * ten.on,
        "A one-digit number and a 10 are shown");
  }
  Expect(Everybody("few_reads", 10), "A burst of reads every 45 s only: the lines are still found");
  // Both teams list the same numbers: no colour model, every read is as much one team's as the other's,
  // and the two teams are decoded alike.
  {
    const LineupSolved& solved = Solve("no_colour_labels");
    Expect(!solved.paths.front.fitted(), "Two teams with the same numbers: no colour model");
    Expect(
        !solved.trace.events.empty() &&
            std::all_of(
                solved.trace.events.begin(),
                solved.trace.events.end(),
                [](const auto& e) { return e.weight_a == 0.5; }),
        "Every read is as much one team's as the other's");
    Expect(Everybody("no_colour_labels", 10), "And both teams' lines are found all the same");
  }
  // Nothing to solve.
  {
    const LineupSolved& empty = Solve("empty_roster");
    Expect(!empty.lineup.ran && empty.lineup.stays.empty(), "An empty roster: the decoder has no answer");
    const LineupSolved& idle = Solve("no_play");
    bool nobody = idle.lineup.stays.size() == 20;
    for (const auto& stays : idle.lineup.stays)
      nobody = nobody && stays.empty();
    Expect(idle.lineup.ran && nobody, "No play: it has one, and nobody is on");
  }
  // Team B has four skaters in all.
  {
    bool all = true;
    for (const int number : {31, 32, 33, 34}) {
      const Shown shown = ShownOf("short_bench", kB, number);
      all = all && shown.on == 150 && shown.right == shown.on;
    }
    Expect(all, "A short bench: the four are on through all the play");
    Expect(Solve("short_bench").trace.teams[1].players.back() == "x0", "Beside a placeholder");
  }
  // The second reader configured and reading nothing: the same as the stock reader alone.
  {
    const LineupSolved& one = Solve("one_reader");
    const LineupSolved& both = Solve("both_readers");
    bool same = one.lineup.stays.size() == both.lineup.stays.size();
    for (size_t s = 0; same && s < one.lineup.stays.size(); ++s) {
      same = one.lineup.stays[s].size() == both.lineup.stays[s].size();
      for (size_t i = 0; same && i < one.lineup.stays[s].size(); ++i)
        same = one.lineup.stays[s][i].start == both.lineup.stays[s][i].start &&
            one.lineup.stays[s][i].end == both.lineup.stays[s][i].end;
    }
    Expect(
        same && both.trace.channels == std::vector<std::string>({"stock"}),
        "A second reader that reads nothing changes nothing");
  }
  // A roster too long: who is left out has no stay, and five of those kept are on at every step.
  {
    const LineupSolved& solved = Solve("roster_too_long");
    Expect(
        solved.lineup.left_out[0] == std::vector<int>({16, 17, 18}) &&
            solved.lineup.left_out[1] == std::vector<int>({36, 37, 39}),
        "A roster of ten with room for seven: three a team are left out");
    bool none = true;
    for (size_t s = 0; s < solved.paths.skaters.size(); ++s) {
      const auto& out = solved.lineup.left_out[static_cast<size_t>(solved.paths.skaters[s].team)];
      if (std::find(out.begin(), out.end(), solved.paths.skaters[s].number) != out.end())
        none = none && solved.lineup.stays[s].empty();
    }
    Expect(none, "They have no stay");
  }
}

void TheStopping() {
  const LineupSolved& solved = Solve("same_twice");
  const size_t steps = solved.trace.steps.size();
  // The decoder asks at every step of each of its six decodes.
  int64_t asked = 0;
  Expect(
      SolveLineup(solved.paths.front, lineup_baseline, model.lineup, [&] { return ++asked < 0; }).ok() &&
          asked == static_cast<int64_t>(6 * steps),
      "Whether to stop is asked once a step of every decode");
  for (const int64_t stop_at :
       {int64_t{1},
        int64_t{2},
        static_cast<int64_t>(steps),
        static_cast<int64_t>(steps) + 1,
        static_cast<int64_t>(6 * steps)}) {
    int64_t count = 0;
    Expect(
        Refuses(
            SolveLineup(solved.paths.front, lineup_baseline, model.lineup, [&] { return ++count >= stop_at; }).status(),
            absl::StatusCode::kCancelled,
            "The solve was stopped") &&
            count == stop_at,
        "Stopped at question " + std::to_string(stop_at) + ", it stops there");
  }
  // Where there is nothing to decode, nothing is asked.
  const LineupSolved& idle = Solve("no_play");
  Expect(
      SolveLineup(idle.paths.front, lineup_baseline, model.lineup, [] { return true; }).ok(), "No step, no question");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_lineup_test BASELINE.yaml\n";
    return 2;
  }
  const YAML::Node baseline = YAML::LoadFile(argv[1]);
  front_baseline = Take(ResolveSolverFrontSettings(baseline), "the baseline's front block");
  paths_baseline = Take(ResolveSolverPathsSettings(baseline), "the baseline's paths block");
  lineup_baseline = Take(ResolveSolverLineupSettings(baseline), "the baseline's lineup block");
  model = Take(LoadSolverModel(Take(ResolveSolverModelId(baseline), "the baseline's model")), "the model");
  TheSteps();
  TheSum();
  TheAgeTable();
  TheLattice();
  TheSwap();
  TheAnswer();
  TheLineChange();
  ThePeriods();
  TheEvents();
  TheLookAlikes();
  TheFirstRates();
  TheRounds();
  TheDecodesArithmetic();
  TheReadsOfAStep();
  TheRows();
  TheStaysWorth();
  TheAffinities();
  TheLongRoster();
  TheRefusals();
  TheMeasuredDecoder();
  TheCases();
  TheStopping();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_lineup_test: all expectations hold\n";
  return 0;
}
