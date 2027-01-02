// Holds decoder P of the shift solver three ways. To its description, rule by rule, on looks, reads and
// probabilities made by hand: which reads are one sighting, what contests a sighting, a sighting's mark and
// weight, what a second with and without a sighting says, a chain's probabilities against counting every way
// it can go, a step of the price, the sync, what a team-mate tells, a skater's own multipliers, the clean-up
// of a mask, each at the number where the rule turns. To the program it was ported from: every run of
// solver_presence_cases.py goes through the front end, decoder T and decoder P, and that program's table has
// to come out again. And to what the cases are for: the claims of the measured program's own test, as far
// as they are this decoder's.
// usage: solver_presence_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverPresence.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "src/libs/shifts/testdata/SolverCases.h"
#include "src/libs/shifts/testdata/SolverPresenceCases.h"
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
std::string Show(double value) {
  return std::to_string(value);
}

SolverFrontSettings front_baseline;
SolverPathsSettings paths_baseline;
SolverPresenceSettings baseline;
SolverModel model;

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

// Looks and reads made by hand, with a front end over them: a look is a tracker id at an instant with a
// colour, a read a reader's text and confidence on a look. The stock reader reads from 0.65; with `second`
// the other reader is in use too, from 0.8.
struct Seen {
  SolverEvidence evidence;
  SolverFront front;

  explicit Seen(bool second = false) {
    front.evidence = &evidence;
    for (const auto& [name, floor] : {std::pair{"stock", 0.65}, std::pair{"pinned", 0.8}}) {
      SolverReads reads;
      reads.reader = name;
      reads.floor = floor;
      front.reads.push_back(reads);
      if (!second)
        break;
    }
  }
  Seen(const Seen&) = delete;
  Seen& operator=(const Seen&) = delete;

  // A look of a tracker id at a time; looks are given in time order.
  size_t Look(double t, uint64_t track, double z = 0.0) {
    if (evidence.instant_t.empty() || evidence.instant_t.back() != t)
      evidence.instant_t.push_back(t);
    evidence.look_instant.push_back(static_cast<int64_t>(evidence.instant_t.size()) - 1);
    evidence.look_t.push_back(t);
    evidence.look_track.push_back(track);
    evidence.look_in_source.push_back(true);
    front.z.push_back(z);
    for (auto& reads : front.reads) {
      reads.text.push_back(SolverText());
      reads.confidence.push_back(0.0);
    }
    return evidence.looks() - 1;
  }
  Seen& Stock(size_t look, const char* text, double confidence = 0.9) {
    front.reads[0].text[look] = *SolverText::Of(text);
    front.reads[0].confidence[look] = confidence;
    return *this;
  }
  Seen& Pinned(size_t look, const char* text, double confidence = 0.9) {
    front.reads[1].text[look] = *SolverText::Of(text);
    front.reads[1].confidence[look] = confidence;
    return *this;
  }
  // A look that the stock reader reads.
  size_t Read(double t, uint64_t track, const char* text, double z = 0.0) {
    const size_t look = Look(t, track, z);
    Stock(look, text);
    return look;
  }
  SolverSightings Sightings(const SolverPresenceSettings& settings = baseline) const {
    return PresenceSightings(front, settings);
  }
};

std::vector<SolverIdentity> Listed(
    std::initializer_list<int> a_skaters,
    std::initializer_list<int> b_skaters = {},
    std::initializer_list<int> a_goalies = {},
    std::initializer_list<int> b_goalies = {}) {
  SolverRoster roster;
  roster.a.skaters = a_skaters;
  roster.a.goalies = a_goalies;
  roster.b.skaters = b_skaters;
  roster.b.goalies = b_goalies;
  return Take(SolverIdentities(roster), "a roster");
}

// One sighting as a line: its id, number, first and last time, reads, stock reads and contest.
std::string Line(const SolverSightings& s, size_t i) {
  return std::to_string(s.track[i]) + " " + std::to_string(s.number[i]) + " " + std::to_string(s.t0[i]) + " " +
      std::to_string(s.t1[i]) + " " + std::to_string(s.reads[i]) + " " + std::to_string(s.stock[i]) + " " +
      std::to_string(s.contest[i]);
}
std::string Lines(const SolverSightings& s) {
  std::string all;
  for (size_t i = 0; i < s.size(); ++i)
    all += Line(s, i) + "\n";
  return all;
}

// ---- The seconds of a period.

void TheActiveSeconds() {
  SolverPresenceSettings settings = baseline;
  Expect(settings.period_lead_s == 30 && settings.period_tail_s == 10, "A period has 30 s before it and 10 s after it");
  const auto count = [](const std::vector<bool>& mask) { return std::count(mask.begin(), mask.end(), true); };
  {
    const auto active = PresenceActive({{100.5, 200.25}}, settings, 400);
    Expect(
        active.size() == 400 && !active[69] && active[70] && active[210] && !active[211] && count(active) == 141,
        "From 30 s before its start, rounded down, up to 10 s after its end, rounded up: 70.5 to 210.25 is 70 to 210");
  }
  {
    const auto active = PresenceActive({{100.0, 200.0}}, settings, 400);
    Expect(
        !active[69] && active[70] && active[209] && !active[210] && count(active) == 140,
        "Whole bounds: second 70 is the first and second 210 is none");
  }
  {
    const auto active = PresenceActive({{10.0, 50.0}}, settings, 55);
    Expect(count(active) == 55, "A period that reaches past both ends of the grid is cut to it");
  }
  {
    const auto active = PresenceActive({{40.0, 50.0}, {120.0, 130.0}}, settings, 200);
    Expect(
        active[10] && active[59] && !active[60] && !active[89] && active[90] && active[139] && !active[140] &&
            !active[9] && count(active) == 100,
        "Two periods: the seconds of each, and none between them");
  }
  Expect(count(PresenceActive({}, settings, 77)) == 77, "No period detected: every second counts");
  Expect(
      count(PresenceActive({{100.0, 200.0}}, settings, 50)) == 50,
      "A period that covers no second of the grid is as none: every second counts");
  Expect(
      count(PresenceActive({{100.0, 200.0}}, settings, 70)) == 70 &&
          count(PresenceActive({{100.0, 200.0}}, settings, 71)) == 1,
      "Also one that begins right after the grid's last second; a second later it covers that second alone");
  {
    settings.period_lead_s = 0;
    settings.period_tail_s = 0;
    const auto active = PresenceActive({{10.5, 20.5}}, settings, 40);
    Expect(
        !active[9] && active[10] && active[20] && !active[21] && count(active) == 11,
        "Without lead and tail a period still counts from its start's second to its end's");
    settings.period_lead_s = 0.5;
    settings.period_tail_s = 0.5;
    const auto wider = PresenceActive({{10.5, 20.5}}, settings, 40);
    Expect(wider[10] && wider[20] && !wider[21] && !wider[9] && count(wider) == 11, "10.0 to 21.0 is seconds 10 to 20");
    settings.period_lead_s = 0.75;
    settings.period_tail_s = 0.75;
    const auto widest = PresenceActive({{10.5, 20.5}}, settings, 40);
    Expect(
        widest[9] && widest[21] && !widest[22] && !widest[8] && count(widest) == 13,
        "9.75 to 21.25 is seconds 9 to 21");
  }
  Expect(PresenceActive({{1.0, 2.0}}, baseline, 0).empty(), "A grid of no second has none");
}

// ---- P1 and P2: reads, and the sightings they make.

void TheSightings() {
  Expect(baseline.chain_gap_s == 5 && baseline.contest_margin_s == 5, "Five seconds join reads and contest a sighting");
  {
    // Rows of two ids and two numbers, given in time order: sightings come by id, number and time.
    Seen seen;
    seen.Read(1.0, 7, "12");
    seen.Read(1.5, 3, "12");
    seen.Read(2.0, 7, "12");
    seen.Read(2.5, 7, "34");
    seen.Read(7.0, 7, "12");
    seen.Read(12.5, 7, "12");
    const auto s = seen.Sightings();
    Expect(
        Lines(s) ==
            "3 12 1.500000 1.500000 1 1 0\n"
            "7 12 1.000000 7.000000 3 3 1\n"
            "7 12 12.500000 12.500000 1 1 0\n"
            "7 34 2.500000 2.500000 1 1 3\n",
        "Sightings by tracker id, number and time; reads 5 s apart are one sighting, 5.5 s apart two:\n" + Lines(s));
    Expect(
        s.Usable(0) && s.Usable(1) && s.Usable(2) && !s.Usable(3),
        "A sighting read less often than its contest does not count");
  }
  {
    // The gap at its number: 7.0 - 2.0 is 5 to the bit, and the next double after 12 is more than 5 after 7.
    Seen at, over;
    for (const double t : {2.0, 7.0, 12.0})
      at.Read(t, 1, "12");
    Expect(
        7.0 - 2.0 == baseline.chain_gap_s && 12.0 - 7.0 == baseline.chain_gap_s, "The reads lie 5 s apart to the bit");
    Expect(at.Sightings().size() == 1 && at.Sightings().reads[0] == 3, "Reads exactly the gap apart are one sighting");
    const double later = std::nextafter(12.0, 13.0);
    for (const double t : {2.0, 7.0, later})
      over.Read(t, 1, "12");
    const auto s = over.Sightings();
    Expect(
        s.size() == 2 && s.reads[0] == 2 && s.reads[1] == 1 && s.t1[0] == 7.0 && s.t0[1] == later,
        "A read a little more than the gap after the one before begins a sighting");
    SolverPresenceSettings wider = baseline;
    wider.chain_gap_s = later - 7.0;
    Expect(over.Sightings(wider).size() == 1, "The gap is the setting's");
    wider.chain_gap_s = 0;
    Expect(at.Sightings(wider).size() == 3, "With no gap every read at another time is a sighting");
  }
  {
    // What a row is: a text at its reader's floor or above.
    Seen seen;
    seen.Stock(seen.Look(1.0, 1), "12", 0.65);
    seen.Stock(seen.Look(2.0, 1), "12", std::nextafter(0.65, 0.0));
    seen.Stock(seen.Look(3.0, 1), "12", 1.0);
    seen.Look(4.0, 1);
    const auto s = seen.Sightings();
    Expect(
        s.size() == 1 && s.reads[0] == 2 && s.t0[0] == 1.0 && s.t1[0] == 3.0,
        "A text under its reader's floor is no read");
    // A text of nothing is no number, also where the floor lets everything through.
    seen.front.reads[0].floor = 0.0;
    const auto all = seen.Sightings();
    Expect(
        all.size() == 1 && all.reads[0] == 3 && all.t1[0] == 3.0,
        "At a floor of 0 every text is a read, and a look without a text is none");
  }
  {
    // Two readers. One number on one look is one row, and the stock reader's where it is among them.
    Seen seen(true);
    size_t look = seen.Look(1.0, 1);
    seen.Stock(look, "12").Pinned(look, "12");
    look = seen.Look(2.0, 1);
    seen.Pinned(look, "12");
    look = seen.Look(3.0, 1);
    seen.Stock(look, "12").Pinned(look, "13");
    look = seen.Look(4.0, 1);
    seen.Stock(look, "7").Pinned(look, "07");
    look = seen.Look(5.0, 1);
    seen.Pinned(look, "07", 0.79);
    look = seen.Look(6.0, 1);
    seen.Pinned(look, "07", 0.8);
    const auto s = seen.Sightings();
    Expect(
        Lines(s) ==
            "1 7 4.000000 6.000000 2 1 3\n"
            "1 12 1.000000 3.000000 3 2 1\n"
            "1 13 3.000000 3.000000 1 0 3\n",
        "Two readers that give one number on a look are one read; 07 and 7 are one number; each reader has "
        "its floor:\n" +
            Lines(s));
  }
  {
    // Colour: the looks' values summed and bounded.
    Seen seen;
    for (const double t : {1.0, 2.0, 3.0}) {
      seen.Read(t, 1, "12", 2.5);
      seen.Read(t + 0.5, 2, "12", -2.5);
    }
    seen.Read(4.0, 3, "12", 1.25);
    seen.Read(5.0, 3, "12", 0.5);
    const auto s = seen.Sightings();
    Expect(baseline.colour_sighting_cap == 6, "A sighting's colour stays inside 6");
    Expect(
        s.size() == 3 && s.colour[0] == 6.0 && s.colour[1] == -6.0 && s.colour[2] == 1.75,
        "7.5 is kept at 6, -7.5 at -6, and 1.75 is itself");
    SolverPresenceSettings narrow = baseline;
    narrow.colour_sighting_cap = 1.5;
    const auto bounded = seen.Sightings(narrow);
    Expect(
        bounded.colour[0] == 1.5 && bounded.colour[1] == -1.5 && bounded.colour[2] == 1.5,
        "The bound is the setting's");
  }
  {
    // A sighting's colour is the difference of two running sums over all rows, as the measured program
    // takes it: after a row of 0.1, a look of 3 and one of -3 do not sum to nothing.
    Seen seen;
    seen.Read(1.0, 1, "55", 0.1);
    seen.Read(2.0, 2, "12", 3.0);
    seen.Read(3.0, 2, "12", -3.0);
    const double before = 0.0 + 0.1;
    const double after = (before + 3.0) + -3.0;
    Expect(after - before != 0.0, "The running sum does not come back to where it was");
    const auto s = seen.Sightings();
    Expect(
        s.size() == 2 && s.colour[0] == 0.1 && s.colour[1] == after - before,
        "A sighting's colour is the difference of the running sums");
    // Without the row before it they do.
    Seen alone;
    alone.Read(2.0, 2, "12", 3.0);
    alone.Read(3.0, 2, "12", -3.0);
    Expect(alone.Sightings().colour[0] == 0.0, "From nothing, 3 and -3 are nothing");
  }
  {
    // The contest's window: 5 s before the first read to 5 s after the last, both ends counted.
    const auto contest = [](double first, double last, const SolverPresenceSettings& settings = baseline) {
      Seen seen;
      // The sighting of 12 at 20 s and 21 s, and reads of 34 around it, each a sighting of its own.
      std::vector<std::pair<double, const char*>> reads = {{20.0, "12"}, {21.0, "12"}, {first, "34"}, {last, "34"}};
      std::sort(reads.begin(), reads.end());
      for (const auto& read : reads)
        seen.Read(read.first, 5, read.second);
      const auto s = seen.Sightings(settings);
      return s.number[0] == 12 && s.reads[0] == 2 ? s.contest[0] : -1;
    };
    Expect(20.0 - 5.0 == 15.0 && 21.0 + 5.0 == 26.0, "The window's ends are whole");
    Expect(
        contest(15.0, 26.0) == 2,
        "A read exactly 5 s before the first and one exactly 5 s after the last both contest");
    Expect(contest(std::nextafter(15.0, 0.0), 26.0) == 1, "A read a little earlier does not");
    Expect(contest(15.0, std::nextafter(26.0, 30.0)) == 1, "Nor one a little later");
    Expect(contest(std::nextafter(15.0, 0.0), std::nextafter(26.0, 30.0)) == 0, "Outside the window nothing contests");
    SolverPresenceSettings wider = baseline;
    wider.contest_margin_s = 6;
    Expect(contest(14.0, 27.0, wider) == 2 && contest(14.0, 27.0) == 0, "The margin is the setting's");
  }
  {
    // What contests: reads of another number on the same id, of a two-digit number other than 10 or by the
    // stock reader; the most of any one number, not of all together.
    Seen seen(true);
    const auto pinned = [&](double t, uint64_t track, const char* text) { seen.Pinned(seen.Look(t, track), text); };
    seen.Read(20.0, 5, "12");
    seen.Read(21.0, 5, "12");
    pinned(22.0, 5, "10");
    pinned(22.5, 5, "7");
    pinned(23.0, 5, "07");
    auto s = seen.Sightings();
    const auto of = [&s](int number) {
      for (size_t i = 0; i < s.size(); ++i)
        if (s.number[i] == number)
          return s.contest[i];
      return int64_t{-1};
    };
    Expect(of(12) == 0, "A 10 and a one-digit number that only the other reader gives contest nothing");
    Expect(of(10) == 2 && of(7) == 2, "The stock reader's 12 contests them: twice");
    pinned(23.5, 5, "11");
    pinned(24.0, 5, "99");
    s = seen.Sightings();
    Expect(of(12) == 1, "An 11 and a 99 of the other reader contest, each once: the most of one number is 1, not 2");
    const auto counts = [&s](int number) {
      bool usable = false;
      for (size_t i = 0; i < s.size(); ++i)
        usable = usable || (s.number[i] == number && s.Usable(i));
      return usable;
    };
    pinned(24.5, 5, "99");
    s = seen.Sightings();
    Expect(of(12) == 2 && counts(12), "Two reads of 99 against two of 12: the sighting still counts");
    pinned(25.0, 5, "99");
    s = seen.Sightings();
    Expect(of(12) == 3 && !counts(12), "Three reads of another number against two: the sighting does not count");
    // The stock reader's 10 and one-digit numbers contest too.
    Seen stock;
    stock.Read(20.0, 5, "12");
    stock.Read(21.0, 5, "10");
    stock.Read(22.0, 5, "7");
    stock.Read(23.0, 5, "7");
    Expect(
        stock.Sightings().number[2] == 12 && stock.Sightings().contest[2] == 2,
        "The stock reader's 7, twice, and its 10, once");
  }
  {
    // Not what contests: the same number in another sighting of the id, and any number on another id.
    Seen seen;
    seen.Read(20.0, 5, "12");
    seen.Read(21.0, 6, "34");
    seen.Read(22.0, 6, "34");
    seen.Read(26.0, 5, "12");
    const auto s = seen.Sightings();
    Expect(
        s.size() == 3 && s.contest == std::vector<int64_t>({0, 0, 0}),
        "A number is not contested by itself six seconds later, nor by a number on another id");
  }
}

void TheMarks() {
  const auto& names = SolverMarkNames();
  for (int64_t reads = 1; reads <= 5; ++reads)
    for (int64_t stock = 0; stock <= reads; ++stock) {
      const std::string name = std::to_string(std::min<int64_t>(reads, 3)) + "," +
          std::to_string(std::min<int64_t>(stock, std::min<int64_t>(2, reads)));
      Expect(
          SolverSightingMark(reads, stock) < names.size() && names[SolverSightingMark(reads, stock)] == name,
          "A sighting of " + std::to_string(reads) + " reads, " + std::to_string(stock) +
              " by the stock reader, is marked " + name);
    }
  Expect(SolverSightingMark(1, 0) == 0 && SolverSightingMark(3, 2) == 7, "The marks stand in the model's order");
  const auto& classes = SolverNumberClassNames();
  for (int number = 0; number <= 99; ++number)
    Expect(
        classes[SolverNumberClass(number)] ==
            std::string(
                number < 10        ? "one"
                    : number == 10 ? "ten"
                                   : "two"),
        "The class of " + std::to_string(number));
}

// ---- P3: a skater's evidence.

// Sightings written down, an entry each: number, first and last time, reads, stock reads, colour, contest.
SolverSightings Written(
    std::initializer_list<std::tuple<int, double, double, int64_t, int64_t, double, int64_t>> entries) {
  SolverSightings sightings;
  for (const auto& [number, t0, t1, reads, stock, colour, contest] : entries) {
    sightings.track.push_back(sightings.size() + 1);
    sightings.number.push_back(number);
    sightings.t0.push_back(t0);
    sightings.t1.push_back(t1);
    sightings.reads.push_back(reads);
    sightings.stock.push_back(stock);
    sightings.colour.push_back(colour);
    sightings.contest.push_back(contest);
  }
  return sightings;
}

void ASkatersSightings() {
  SolverEvidence evidence;
  SolverFront front;
  front.evidence = &evidence;
  front.identities = Listed({12, 7, 20}, {12, 34}, {}, {7});
  const SolverSightings sightings = Written(
      {{12, 10.9, 12.1, 2, 2, 1.5, 0},
       {12, 30.0, 30.0, 1, 0, -1.5, 1},
       {12, 40.0, 41.0, 2, 1, 6.0, 3},
       {34, 50.0, 52.0, 3, 1, -6.0, 0},
       {12, 55.5, 56.5, 4, 3, 0.0, 4},
       {7, 60.0, 60.0, 1, 1, 0.25, 0},
       {12, 61.0, 61.0, 1, 1, 0.0, 2}});
  const auto covered = [](const SolverSkaterSightings& own) {
    std::string seconds;
    for (size_t second = 0; second < own.covered.size(); ++second)
      if (own.covered[second])
        seconds += std::to_string(second) + " ";
    return seconds;
  };

  // With a colour model: the logistic of the sighting's colour towards his team.
  front.colour.fitted = true;
  {
    const auto own = SkaterSightings(front, sightings, {SolverTeam::kA, 12}, 70);
    Expect(
        own.sighting == std::vector<size_t>({0, 1, 4}),
        "The sightings of his number that are not read less often than their contest, in their order");
    Expect(
        own.weight.size() == 3 && own.weight[0] == 1.0 / (1.0 + std::exp(-1.5)) &&
            own.weight[1] == 1.0 / (1.0 + std::exp(1.5)) && own.weight[2] == 0.5,
        "Team A: the logistic of the colour");
    Expect(own.mark == std::vector<size_t>({4, 0, 7}), "Their marks: 2,2 and 1,0 and 3,2");
    Expect(
        own.first == std::vector<int64_t>({10, 30, 55}) && own.last == std::vector<int64_t>({12, 30, 56}),
        "The seconds of the first and of the last read");
    Expect(
        covered(own) == "10 11 12 ",
        "A sighting more probably his team's than not covers its seconds; one at a half does not");
    Expect(own.covered.size() == 70, "A second each");
  }
  {
    const auto own = SkaterSightings(front, sightings, {SolverTeam::kB, 12}, 70);
    Expect(
        own.weight.size() == 3 && own.weight[0] == 1.0 / (1.0 + std::exp(1.5)) &&
            own.weight[1] == 1.0 / (1.0 + std::exp(-1.5)) && own.weight[2] == 0.5,
        "Team B: the logistic of the colour the other way");
    Expect(covered(own) == "30 ", "And the other sighting covers");
  }
  Expect(
      SkaterSightings(front, sightings, {SolverTeam::kA, 20}, 70).size() == 0 &&
          covered(SkaterSightings(front, sightings, {SolverTeam::kA, 20}, 70)).empty(),
      "A number nobody read has no sighting and nothing covered");

  // Without one: 1 for a number only his team lists, a half for a number both list, goalies counted.
  front.colour.fitted = false;
  {
    const auto shared = SkaterSightings(front, sightings, {SolverTeam::kA, 12}, 70);
    Expect(
        shared.weight == std::vector<double>({0.5, 0.5, 0.5}) && covered(shared).empty(),
        "A number both teams list: a half, and nothing covered");
    const auto goalie = SkaterSightings(front, sightings, {SolverTeam::kA, 7}, 70);
    Expect(
        goalie.weight == std::vector<double>({0.5}) && covered(goalie).empty(),
        "Also where the other team lists it for a goalie");
    const auto alone = SkaterSightings(front, sightings, {SolverTeam::kB, 34}, 70);
    Expect(
        alone.weight == std::vector<double>({1.0}) && covered(alone) == "50 51 52 ",
        "A number his team alone lists: 1, and covered");
    front.identities = Listed({12, 7, 20}, {34});
    const auto own = SkaterSightings(front, sightings, {SolverTeam::kA, 12}, 70);
    Expect(
        own.weight == std::vector<double>({1.0, 1.0, 1.0}) && covered(own) == "10 11 12 30 55 56 ",
        "The same number once only his team lists it");
  }
  {
    // The seconds are cut to the grid.
    front.colour.fitted = true;
    const auto own = SkaterSightings(front, sightings, {SolverTeam::kA, 12}, 12);
    Expect(
        own.first == std::vector<int64_t>({10, 11, 11}) && own.last == std::vector<int64_t>({11, 11, 11}) &&
            covered(own) == "10 11 ",
        "A sighting past the grid's last second lies in that second");
    const auto early = SkaterSightings(front, Written({{12, -1.5, -0.5, 2, 2, 3.0, 0}}), {SolverTeam::kA, 12}, 5);
    Expect(
        early.first == std::vector<int64_t>({0}) && early.last == std::vector<int64_t>({0}) && covered(early) == "0 ",
        "And one before its first in the first");
  }
}

// Rates that are whole fractions: mark m has (m + 1) / 64 on the ice and (m + 1) / 1024 off it, so that every
// mark's ratio is 16; the last mark is seen four times as often off the ice as on it.
SolverSightingRates WholeRates() {
  SolverSightingRates rates{};
  for (size_t m = 0; m < kSolverMarks; ++m)
    rates[m] = {static_cast<double>(m + 1) / 64.0, static_cast<double>(m + 1) / 1024.0};
  rates[7] = {1.0 / 64.0, 1.0 / 16.0};
  return rates;
}

void ASkatersLogOdds() {
  const SolverSightingRates rates = WholeRates();
  // 29/64 on the ice and 28/1024 + 64/1024 off it.
  const double absent = -(29.0 / 64.0 - 92.0 / 1024.0);
  SolverSkaterSightings own;
  own.covered = Mask("0001110000");
  own.sighting = {0, 1};
  own.weight = {0.75, 0.25};
  own.mark = {2, 0};
  own.first = {3, 5};
  own.last = {5, 5};
  const std::vector<bool> always(10, true);
  {
    const auto odds = SkaterLogOdds(own, rates, 1.0, 1.0, always);
    Expect(odds.size() == 10, "A value a second");
    Expect(
        odds[0] == absent && odds[2] == absent && odds[6] == absent && odds[9] == absent,
        "A second no sighting covers: the rates on the ice less those off it, against him");
    Expect(
        odds[3] == std::log(12.25) / 3.0 && odds[4] == odds[3],
        "A sighting's weight * 16 + 1 - weight, as a logarithm, spread over its three seconds");
    Expect(odds[5] == std::log(12.25) / 3.0 + std::log(4.75), "Two sightings in one second add");
  }
  {
    // His own multipliers scale the rates: 2 on the ice and 4 off it halve every ratio.
    const auto odds = SkaterLogOdds(own, rates, 2.0, 4.0, always);
    Expect(odds[0] == -(2.0 * 29.0 / 64.0 - 4.0 * 92.0 / 1024.0), "The multipliers scale what absence says");
    Expect(
        odds[3] == std::log(0.75 * 8.0 + 0.25) / 3.0 && odds[5] == odds[3] + std::log(0.25 * 8.0 + 0.75),
        "And each sighting's ratio");
  }
  {
    // Outside the periods nothing counts against him; what counts for him stays.
    SolverSkaterSightings against = own;
    against.sighting = {0, 1, 2};
    against.weight = {0.75, 0.25, 0.75};
    against.mark = {2, 0, 7};
    against.first = {3, 5, 8};
    against.last = {5, 5, 8};
    against.covered = Mask("0001110010");
    const std::vector<bool> active = Mask("0110101101");
    const auto odds = SkaterLogOdds(against, rates, 1.0, 1.0, active);
    const double poor = std::log(0.75 * 0.25 + 0.25);
    Expect(poor < 0, "A mark seen more often off the ice than on it speaks against him");
    Expect(
        odds[0] == 0.0 && odds[9] == absent && odds[1] == absent && odds[7] == absent,
        "Absence counts inside a period and not outside one");
    Expect(
        odds[3] == std::log(12.25) / 3.0 && odds[5] == std::log(12.25) / 3.0 + std::log(4.75),
        "A sighting counts for him outside a period too");
    Expect(odds[8] == 0.0, "A sighting that speaks against him says nothing outside a period");
    const auto inside = SkaterLogOdds(against, rates, 1.0, 1.0, always);
    Expect(inside[8] == poor, "Inside one it does");
  }
  {
    // A skater nobody saw.
    SolverSkaterSightings unseen;
    unseen.covered = Mask("00000");
    const auto odds = SkaterLogOdds(unseen, rates, 1.0, 1.0, Mask("11011"));
    Expect(
        odds == std::vector<double>({absent, absent, 0.0, absent, absent}),
        "Without a sighting every second of a period counts against him alike");
  }
}

void ASkatersMultipliers() {
  const SolverSightingRates rates = WholeRates();
  const double rate_on = 29.0 / 64.0, rate_off = 92.0 / 1024.0;
  SolverPresenceSettings settings = baseline;
  Expect(
      settings.player_prior_sightings == 5 && settings.player_multiplier_bounds.low == 0.1 &&
          settings.player_multiplier_bounds.high == 4,
      "A prior of five sightings, and multipliers from 0.1 to 4");
  const std::vector<double> posterior = {0.5, 0.25, 0.75, 1.0, 0.5, 0.25, 0.125, 0.0, 0.5, 0.5};
  const std::vector<bool> play = Mask("0011111100");
  SolverSkaterSightings own;
  own.covered = Mask("0001100000");
  own.sighting = {0, 1, 2};
  own.weight = {0.5, 1.0, 0.75};
  own.mark = {2, 0, 0};
  own.first = {3, 0, 6};
  own.last = {4, 1, 6};
  // The sighting of seconds 3 and 4 has him on by (1.0 + 0.5) / 2; the one of second 6 by 0.125; the one that
  // begins outside play does not count. Open are the play seconds 2, 5, 6 and 7.
  const double seen_on = 0.5 * 0.75 + 0.75 * 0.125, seen_off = 0.5 * 0.25 + 0.75 * 0.875;
  const double open_on = 0.75 + 0.25 + 0.125 + 0.0, open_off = 4.0 - open_on;
  const auto mult = SkaterMultipliers(own, rates, posterior.data(), play, settings);
  Expect(
      mult[0] == (seen_on + 5.0) / (rate_on * open_on + 5.0),
      "On the ice: what was seen of him over what the model expects, each with the prior");
  Expect(mult[1] == (seen_off + 5.0) / (rate_off * open_off + 5.0), "Off the ice likewise");
  Expect(
      mult[0] > 0.1 && mult[0] < 1.0 && mult[1] > 1.0 && mult[1] < 4.0,
      "Both inside their bounds here, one under 1 and one over it");
  {
    // The share of a sighting is the difference of two running sums of the probabilities.
    const std::vector<double> uneven = {0.1, 0.2, 0.3, 0.4, 0.7, 0.25, 0.125, 0.0, 0.5, 0.5};
    double before3 = 0.0;
    for (size_t second = 0; second < 3; ++second)
      before3 += uneven[second];
    const double before5 = (before3 + 0.4) + 0.7;
    const double before6 = before5 + 0.25, before7 = before6 + 0.125;
    const double share = (before5 - before3) / 2.0;
    Expect(share != (0.4 + 0.7) / 2.0, "The difference of the running sums is not the two seconds' own sum");
    const auto of = SkaterMultipliers(own, rates, uneven.data(), play, settings);
    Expect(
        of[0] == (0.5 * share + 0.75 * (before7 - before6) + 5.0) / (rate_on * (0.3 + 0.25 + 0.125 + 0.0) + 5.0),
        "A sighting's share is taken from the running sums, as the measured program takes it");
  }
  {
    // The running sums begin at nothing: probabilities as small as these would be lost in sums that began
    // anywhere else.
    const std::vector<double> faint(10, 1e-20);
    SolverSkaterSightings one;
    one.covered = Mask("0000000000");
    one.sighting = {0};
    one.weight = {1.0};
    one.mark = {0};
    one.first = {2};
    one.last = {3};
    settings.player_prior_sightings = 1e-30;
    double before2 = 0.0, before4 = 0.0, all = 0.0;
    for (size_t second = 0; second < 10; ++second) {
      all += 1e-20;
      if (second == 1)
        before2 = all;
      if (second == 3)
        before4 = all;
    }
    const double share = (before4 - before2) / 2.0;
    const auto of = SkaterMultipliers(one, rates, faint.data(), Mask("1111111111"), settings);
    Expect(
        share > 0.9e-20 && of[0] == (share + 1e-30) / (rate_on * all + 1e-30) && of[0] > 0.2 && of[0] < 0.25,
        "A probability of 1e-20 a second counts: seen on by about 1e-20 against 0.45 * 1e-19 expected");
    Expect(of[1] == ((1.0 - share) + 1e-30) / (rate_off * (10.0 - all) + 1e-30), "And off by what is left of 1");
    settings.player_prior_sightings = 5;
  }
  {
    // The bounds.
    settings.player_prior_sightings = 0.03125;
    const auto low = SkaterMultipliers(
        SolverSkaterSightings{{}, {}, {}, {}, {}, Mask("0000000000")},
        rates,
        posterior.data(),
        Mask("1111111111"),
        settings);
    Expect(low[0] == 0.1 && low[1] == 0.1, "Nothing seen in ten open seconds: both at the lower bound");
    SolverSkaterSightings many;
    many.covered = Mask("0000000000");
    for (size_t k = 0; k < 40; ++k) {
      many.sighting.push_back(k);
      many.weight.push_back(1.0);
      many.mark.push_back(0);
      many.first.push_back(3);
      many.last.push_back(3);
    }
    const auto high = SkaterMultipliers(many, rates, posterior.data(), Mask("0001000000"), settings);
    Expect(high[0] == 4.0, "Forty sightings in one open second: the upper bound");
    settings.player_multiplier_bounds = {0.5, 2.0};
    const auto inside = SkaterMultipliers(many, rates, posterior.data(), Mask("0001000000"), settings);
    const auto under = SkaterMultipliers(
        SolverSkaterSightings{{}, {}, {}, {}, {}, Mask("0000000000")},
        rates,
        posterior.data(),
        Mask("1111111111"),
        settings);
    Expect(inside[0] == 2.0 && under[0] == 0.5 && under[1] == 0.5, "The bounds are the setting's");
  }
  {
    // A covered second is not open, and a second outside play neither.
    settings = baseline;
    SolverSkaterSightings unseen;
    unseen.covered = Mask("0001100000");
    const auto of = SkaterMultipliers(unseen, rates, posterior.data(), play, settings);
    Expect(
        of[0] == 5.0 / (rate_on * open_on + 5.0) && of[1] == 5.0 / (rate_off * open_off + 5.0),
        "Open are the play seconds no sighting covers");
  }
  {
    // The grid's first second counts like any other: with play from it, the sighting of seconds 0 and 1
    // has him on by (0.5 + 0.25) / 2, and the seconds 0 and 1 are open too.
    const std::vector<bool> early = Mask("1111111100");
    const double on = 0.5 * 0.75 + 1.0 * 0.375 + 0.75 * 0.125, off = 0.5 * 0.25 + 1.0 * 0.625 + 0.75 * 0.875;
    const double open = 0.5 + 0.25 + 0.75 + 0.25 + 0.125 + 0.0;
    const auto of = SkaterMultipliers(own, rates, posterior.data(), early, settings);
    Expect(
        of[0] == (on + 5.0) / (rate_on * open + 5.0) && of[1] == (off + 5.0) / (rate_off * (6.0 - open) + 5.0),
        "A sighting in the grid's first second counts, and that second is open");
  }
}

// ---- P4: the chain.

// The posteriors of a chain by going through every way it can pass through the seconds.
struct Counted {
  std::vector<double> posterior, changes;
};
Counted EveryWay(
    const SolverPresenceChain& chain,
    const std::vector<double>& log_odds,
    const std::vector<double>& on,
    const std::vector<double>& off) {
  const size_t rest = static_cast<size_t>(chain.rest_phases), stay = static_cast<size_t>(chain.shift_phases);
  const size_t states = rest + stay, seconds = log_odds.size();
  const auto step = [&](size_t from, size_t to, size_t t) {
    if (from < rest - 1)
      return to == from ? 1.0 - chain.rest_advance : to == from + 1 ? chain.rest_advance : 0.0;
    if (from == rest - 1)
      return to == rest ? on[t] : to == from ? 1.0 - on[t] : 0.0;
    if (from < states - 1)
      return to == from ? 1.0 - chain.shift_advance : to == from + 1 ? chain.shift_advance : 0.0;
    // The last phase of a stay: it stays, or becomes the first of a rest. With one phase of each the two
    // changes go between the same two states.
    return to == 0 ? off[t] : to == from ? 1.0 - off[t] : 0.0;
  };
  Counted counted;
  counted.posterior.assign(seconds, 0.0);
  counted.changes.assign(seconds, 0.0);
  double total = 0.0;
  std::vector<size_t> at(seconds, 0);
  while (true) {
    double weight = at[0] < rest ? (1.0 - chain.on_share) / static_cast<double>(rest)
        : at[0] == rest          ? chain.on_share
                                 : 0.0;
    for (size_t t = 0; t < seconds && weight > 0; ++t) {
      if (t > 0)
        weight *= step(at[t - 1], at[t], t);
      if (at[t] >= rest)
        weight *= std::exp(std::min(std::max(log_odds[t], -40.0), 40.0));
    }
    total += weight;
    for (size_t t = 0; t < seconds; ++t) {
      if (at[t] >= rest)
        counted.posterior[t] += weight;
      if (t > 0 && ((at[t - 1] == rest - 1 && at[t] == rest) || (at[t - 1] == states - 1 && at[t] == 0)))
        counted.changes[t] += weight;
    }
    size_t t = 0;
    while (t < seconds && ++at[t] == states)
      at[t++] = 0;
    if (t == seconds)
      break;
  }
  for (size_t t = 0; t < seconds; ++t) {
    counted.posterior[t] /= total;
    counted.changes[t] /= total;
  }
  return counted;
}

void TheChain() {
  // Seconds made by formula: what each says, and how probable the two changes are at it.
  const auto inputs =
      [](size_t seconds, std::vector<double>* log_odds, std::vector<double>* on, std::vector<double>* off) {
        for (size_t t = 0; t < seconds; ++t) {
          log_odds->push_back(static_cast<double>((t * 7 + 3) % 11) * 0.75 - 3.5);
          on->push_back(0.03125 + 0.0625 * static_cast<double>((t * 5 + 1) % 7));
          off->push_back(0.015625 + 0.125 * static_cast<double>((t * 3 + 2) % 4));
        }
      };
  struct Shape {
    int64_t rest, stay;
    size_t seconds;
  };
  for (const Shape& shape :
       {Shape{1, 1, 9}, Shape{2, 1, 8}, Shape{1, 2, 8}, Shape{2, 3, 6}, Shape{5, 3, 5}, Shape{3, 4, 5}}) {
    SolverPresenceChain chain;
    chain.rest_phases = shape.rest;
    chain.shift_phases = shape.stay;
    chain.rest_advance = 0.3125;
    chain.shift_advance = 0.1875;
    chain.on_share = 0.375;
    std::vector<double> log_odds, on, off;
    inputs(shape.seconds, &log_odds, &on, &off);
    const Counted counted = EveryWay(chain, log_odds, on, off);
    std::vector<double> posterior(shape.seconds, -1.0), changes(shape.seconds, -1.0);
    PresencePosteriors(
        chain,
        log_odds.data(),
        on.data(),
        off.data(),
        static_cast<int64_t>(shape.seconds),
        posterior.data(),
        changes.data());
    const std::string which =
        std::to_string(shape.rest) + " phases of a rest and " + std::to_string(shape.stay) + " of a stay";
    bool same = true, changing = true, moved = false;
    for (size_t t = 0; t < shape.seconds; ++t) {
      same = same && Near(posterior[t], counted.posterior[t], 1e-12);
      changing = changing && Near(changes[t], counted.changes[t], 1e-12);
      moved = moved || (t > 0 && changes[t] > 0.01);
    }
    Expect(same, which + ": how probably he is on, against every way the chain can go");
    Expect(changing && moved, which + ": how probably he changes, against every way the chain can go");
    Expect(changes[0] == 0.0, which + ": no change into the first second");
  }
  {
    // What a second says is taken inside 40 either way. One second, of a skater so rarely on that e to 40 makes
    // him as probably on as off, and of one so rarely off that e to -40 still leaves him on one time in twenty-seven.
    SolverPresenceChain chain;
    const double on = 0.5, off = 0.5;
    const auto of = [&](double share, double log_odds) {
      chain.on_share = share;
      double posterior = -1, changes = -1;
      PresencePosteriors(chain, &log_odds, &on, &off, 1, &posterior, &changes);
      return posterior;
    };
    const double seldom = std::ldexp(1.0, -58), mostly = std::nextafter(1.0, 0.0);
    Expect(of(seldom, 40.0) > 0.4 && of(seldom, 40.0) < 0.5, "A share of 2 to -58 against e to 40");
    Expect(
        of(seldom, 1000.0) == of(seldom, 40.0) && of(seldom, std::nextafter(40.0, 41.0)) == of(seldom, 40.0),
        "A second that says more than 40 says 40");
    Expect(of(seldom, std::nextafter(40.0, 0.0)) < of(seldom, 40.0), "And a little under 40 is not 40");
    Expect(of(mostly, -40.0) > 0.03 && of(mostly, -40.0) < 0.04, "A share one step under 1 against e to -40");
    Expect(
        of(mostly, -1000.0) == of(mostly, -40.0) && of(mostly, std::nextafter(-40.0, -41.0)) == of(mostly, -40.0),
        "A second that says less than -40 says -40");
    Expect(of(mostly, std::nextafter(-40.0, 0.0)) > of(mostly, -40.0), "And a little over -40 is not -40");
  }
  {
    // A long chain: each second is brought to a sum of 1, so the numbers do not run out.
    SolverPresenceChain chain;
    chain.rest_phases = 5;
    chain.shift_phases = 3;
    chain.rest_advance = 0.0625;
    chain.shift_advance = 0.03125;
    chain.on_share = 0.25;
    const size_t seconds = 20000;
    std::vector<double> log_odds(seconds), on(seconds, 0.125), off(seconds, 0.0625);
    for (size_t t = 0; t < seconds; ++t)
      log_odds[t] = (t / 500) % 2 ? 40.0 : -40.0;
    std::vector<double> posterior(seconds), changes(seconds);
    PresencePosteriors(
        chain, log_odds.data(), on.data(), off.data(), static_cast<int64_t>(seconds), posterior.data(), changes.data());
    bool sound = true;
    for (size_t t = 0; t < seconds; ++t)
      sound = sound && posterior[t] >= 0 && posterior[t] <= 1 && changes[t] >= 0 && changes[t] <= 1;
    Expect(sound, "Twenty thousand seconds at e to 40 and e to -40: every probability is one");
    Expect(
        posterior[250] < 1e-12 && posterior[750] > 1 - 1e-12 && posterior[19750] > 1 - 1e-12,
        "Off where the seconds say off, on where they say on");
    double came = 0.0;
    for (size_t t = 490; t < 510; ++t)
      came += changes[t];
    Expect(Near(came, 1.0, 1e-9), "He comes on once, where the seconds turn");
  }
  {
    // What brings a second to a sum of 1 is the sum of every phase, the first one too, and of the phases
    // alone. One phase of a rest and one of a stay, seconds that say off as loudly as a second can.
    SolverPresenceChain chain;
    chain.on_share = 0.5;
    {
      // No change is open: the rest holds everything from the first second on, and the stay's part runs
      // out of the numbers a double has. He is off for certain in each of the 25 seconds, and changes in
      // none.
      const size_t seconds = 25;
      const std::vector<double> loud(seconds, -40.0), closed(seconds, 0.0);
      std::vector<double> posterior(seconds, -1.0), changes(seconds, -1.0);
      PresencePosteriors(
          chain,
          loud.data(),
          closed.data(),
          closed.data(),
          static_cast<int64_t>(seconds),
          posterior.data(),
          changes.data());
      Expect(
          posterior == std::vector<double>(seconds, 0.0) && changes == std::vector<double>(seconds, 0.0),
          "Twenty-five seconds at e to -40 with no change open: off in each, a 0 and no other number");
    }
    {
      // A rest ends at each second as probably as not, and a stay never: what the seconds after one say of
      // a rest halves with each second, 1,200 times over, and is still a number.
      const size_t seconds = 1200;
      const std::vector<double> loud(seconds, -40.0), half(seconds, 0.5), closed(seconds, 0.0);
      std::vector<double> posterior(seconds, -1.0), changes(seconds, -1.0);
      PresencePosteriors(
          chain,
          loud.data(),
          half.data(),
          closed.data(),
          static_cast<int64_t>(seconds),
          posterior.data(),
          changes.data());
      bool sound = true;
      for (size_t t = 0; t < seconds; ++t)
        sound = sound && posterior[t] >= 0 && posterior[t] < 1e-15 && changes[t] >= 0 && changes[t] < 1e-15;
      Expect(sound, "Twelve hundred seconds at e to -40 with a rest that ends half the time: off in each");
      Expect(
          Near(posterior[seconds - 1], std::exp(-40.0), 1e-30) && Near(changes[seconds - 1], std::exp(-40.0), 1e-30),
          "And in the last one as probably on as e to -40 leaves him, having come on at it");
    }
  }
  {
    // One second.
    SolverPresenceChain chain;
    chain.rest_phases = 5;
    chain.shift_phases = 3;
    chain.on_share = 0.25;
    const double log_odds = std::log(3.0), on = 0.5, off = 0.5;
    double posterior = -1, changes = -1;
    PresencePosteriors(chain, &log_odds, &on, &off, 1, &posterior, &changes);
    Expect(
        Near(posterior, 0.25 * 3.0 / (0.25 * 3.0 + 0.75), 1e-14) && changes == 0.0,
        "A grid of one second: the share on, weighed");
  }
}

void TheChainOfATeam() {
  SolverPresenceSettings settings = baseline;
  Expect(
      settings.skaters_on == 5 && settings.shift_mean_s == 82 && settings.shift_phases == 3 &&
          settings.rest_phases == 5,
      "Five skaters on, stays of 82 s in three phases, rests in five");
  {
    // Ten skaters: half of them are on, so a rest is as long as a stay.
    const auto chain = PresenceChainOf(10, settings);
    Expect(chain.rest_phases == 5 && chain.shift_phases == 3, "The phases are the settings'");
    Expect(chain.on_share == 0.5, "Five of ten are on");
    Expect(chain.shift_advance == 3.0 / 82.0, "A stay's phase passes three times in 82 s");
    Expect(chain.rest_advance == 5.0 / (82.0 * (1.0 - 0.5) / 0.5), "A rest lasts 82 s too, in five phases");
    // Twenty: a quarter is on, and a rest is three times a stay.
    const auto large = PresenceChainOf(20, settings);
    Expect(
        large.on_share == 0.25 && large.rest_advance == 5.0 / (82.0 * (1.0 - 0.25) / 0.25),
        "Five of twenty: a rest of 246 s");
    Expect(large.shift_advance == 3.0 / 82.0, "A stay is as long for any team");
  }
  for (const size_t skaters : {size_t{0}, size_t{1}, size_t{5}, size_t{6}})
    Expect(
        PresenceChainOf(skaters, settings).on_share == 5.0 / 6.0,
        "A team of " + std::to_string(skaters) + " counts as one more than are on");
  Expect(PresenceChainOf(7, settings).on_share == 5.0 / 7.0, "A team of seven counts as seven");
  {
    // The share on is taken inside 0.05 and 0.9.
    Expect(5.0 / 100.0 == 0.05 && PresenceChainOf(100, settings).on_share == 0.05, "Five of a hundred are 0.05");
    Expect(PresenceChainOf(99, settings).on_share == 5.0 / 99.0, "Five of ninety-nine are more");
    Expect(
        5.0 / 101.0 < 0.05 && PresenceChainOf(101, settings).on_share == 0.05,
        "Five of a hundred and one are taken as 0.05");
    Expect(
        PresenceChainOf(101, settings).rest_advance == 5.0 / (82.0 * (1.0 - 0.05) / 0.05),
        "And the rest's length follows");
    settings.skaters_on = 9;
    Expect(9.0 / 10.0 == 0.9 && PresenceChainOf(3, settings).on_share == 0.9, "Nine of ten are 0.9");
    settings.skaters_on = 8;
    Expect(PresenceChainOf(3, settings).on_share == 8.0 / 9.0, "Eight of nine are less");
    settings.skaters_on = 10;
    Expect(10.0 / 11.0 > 0.9 && PresenceChainOf(3, settings).on_share == 0.9, "Ten of eleven are taken as 0.9");
    Expect(PresenceChainOf(40, settings).on_share == 0.25, "The skaters on are the setting's");
  }
  {
    settings = baseline;
    settings.shift_mean_s = 40;
    settings.shift_phases = 4;
    settings.rest_phases = 2;
    const auto chain = PresenceChainOf(10, settings);
    Expect(
        chain.rest_phases == 2 && chain.shift_phases == 4 && chain.shift_advance == 0.1 &&
            chain.rest_advance == 2.0 / 40.0,
        "The mean stay and the phases are the settings'");
  }
}

void WhereChangesFall() {
  SolverPresenceSettings settings = baseline;
  Expect(settings.boundary_at_stoppage == 0.8, "Four changes in five fall into a stoppage");
  {
    // Half of the periods' seconds are play.
    const auto shares = PresenceChangeShares(Mask("1100"), Mask("1111"), settings);
    Expect(
        shares.play == (1.0 - 0.8) / 0.5 && shares.stoppage == 0.8 / 0.5,
        "A fifth of the changes in half of the seconds, and four fifths in the other half");
  }
  {
    // Only the periods' seconds count.
    const auto shares = PresenceChangeShares(Mask("11001111"), Mask("01110000"), settings);
    Expect(
        shares.play == (1.0 - 0.8) / (1.0 - 2.0 / 3.0) && shares.stoppage == 0.8 / (2.0 / 3.0),
        "Of three seconds of a period two are no play");
  }
  const auto in = [&](size_t seconds, bool one_is_play) {
    std::vector<bool> play(seconds, !one_is_play), active(seconds, true);
    play[0] = one_is_play;
    return PresenceChangeShares(play, active, settings);
  };
  {
    // A share is not taken under 0.001: the stoppages'.
    Expect(1.0 / 1000.0 == 1e-3, "One second in a thousand is 0.001");
    Expect(
        in(1000, false).stoppage == 0.8 / 1e-3 && in(1001, false).stoppage == 0.8 / 1e-3 &&
            in(5000, false).stoppage == 0.8 / 1e-3,
        "One second in a thousand that is no play, or in more: a share of 0.001");
    Expect(in(999, false).stoppage == 0.8 / (1.0 / 999.0), "One in 999 is its own share");
    // And the play's.
    Expect(
        1.0 - 999.0 / 1000.0 > 1e-3 && in(1000, true).play == (1.0 - 0.8) / (1.0 - 999.0 / 1000.0),
        "One play second in a thousand: its own share, a little over 0.001");
    Expect(
        1.0 - 1000.0 / 1001.0 < 1e-3 && in(1001, true).play == (1.0 - 0.8) / 1e-3, "One in a thousand and one: 0.001");
    Expect(
        in(4, false).play == (1.0 - 0.8) / (1.0 - 0.25) && in(4, true).stoppage == 0.8 / 0.75,
        "The other kind's share at the same time");
  }
  {
    // A game without play, one that is all play, and seconds of no period at all.
    const auto none = PresenceChangeShares(Mask("0000"), Mask("1111"), settings);
    Expect(
        none.stoppage == 0.8 && none.play == (1.0 - 0.8) / 1e-3,
        "No play: every change falls evenly into the seconds there are");
    const auto all = PresenceChangeShares(Mask("1111"), Mask("1111"), settings);
    Expect(all.play == 1.0 - 0.8 && all.stoppage == 0.8 / 1e-3, "All play");
    const auto one = PresenceChangeShares(Mask("1011"), Mask("0100"), settings);
    Expect(
        one.stoppage == 0.8 && one.play == (1.0 - 0.8) / 1e-3, "One second of a period, which is no play: all of it");
    const auto outside = PresenceChangeShares(Mask("0101"), Mask("0000"), settings);
    Expect(outside.play == 1.0 - 0.8 && outside.stoppage == 0.8 / 1e-3, "No second of a period: as all play");
    settings.boundary_at_stoppage = 0.25;
    const auto other = PresenceChangeShares(Mask("1100"), Mask("1111"), settings);
    Expect(other.play == 0.75 / 0.5 && other.stoppage == 0.25 / 0.5, "The share at stoppages is the setting's");
  }
}

void TheStretchShares() {
  SolverPresenceSettings settings = baseline;
  Expect(settings.price_min_stretch_s == 10, "A play stretch pays as one of ten seconds at least");
  {
    const auto shares = PresenceStretchShares(Mask("01111111111110011110"), settings);
    Expect(
        shares.size() == 20 && shares[0] == 0.0 && shares[13] == 0.0 && shares[14] == 0.0 && shares[19] == 0.0,
        "Nothing outside play");
    Expect(shares[1] == 1.0 / 12.0 && shares[12] == 1.0 / 12.0, "A second of a stretch of twelve pays a twelfth");
    Expect(shares[15] == 1.0 / 10.0 && shares[18] == 1.0 / 10.0, "A second of a stretch of four pays a tenth");
  }
  {
    const auto shares = PresenceStretchShares(Mask("11111111110111111111"), settings);
    Expect(
        shares[0] == 0.1 && shares[9] == 0.1 && shares[10] == 0.0 && shares[11] == 1.0 / 10.0 &&
            shares[19] == 1.0 / 10.0,
        "Stretches of ten and of nine, at both ends of the grid");
    settings.price_min_stretch_s = 9.5;
    const auto shorter = PresenceStretchShares(Mask("11111111110111111111"), settings);
    Expect(shorter[0] == 0.1 && shorter[11] == 1.0 / 9.5, "The least length is the setting's");
    settings.price_min_stretch_s = 0;
    const auto own = PresenceStretchShares(Mask("11111111110111111111"), settings);
    Expect(own[0] == 0.1 && own[11] == 1.0 / 9.0, "Without one a stretch pays by its own length");
  }
  Expect(
      PresenceStretchShares(Mask("0000"), settings) == std::vector<double>(4, 0.0) &&
          PresenceStretchShares({}, settings).empty(),
      "A game without play, and no second at all");
}

// ---- P5, P6, P8: what a team shares.

void ThePrice() {
  SolverPresenceSettings settings = baseline;
  Expect(
      settings.skaters_on == 5 && settings.price_bounds.low == -3 && settings.price_bounds.high == 20,
      "Five skaters on, and a price from -3 to 20");
  const std::vector<double> count = {5.0, 6.0, 4.0, 7.0, 0.0, 8.0, 11.0, -1.0};
  const std::vector<bool> play = Mask("11101111");
  std::vector<double> price = {1.0, 1.0, 1.0, 1.0, -2.75, 19.5, 17.0, 20.0};
  MovePresencePrice(count.data(), play, 0.5, settings, price.data());
  Expect(price[0] == 1.0, "Five on: the price stays");
  Expect(price[1] == 1.5 && price[2] == 0.5, "One too many raises it by the step, one too few lowers it");
  Expect(price[3] == 0.0, "Outside play there is no price");
  Expect(price[4] == -3.0 && price[5] == 20.0, "It stays inside its bounds");
  Expect(price[6] == 20.0 && price[7] == 17.0, "Exactly at a bound it is the bound, and it comes back from one");
  settings.skaters_on = 4;
  settings.price_bounds = {-0.25, 0.75};
  price = {0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.0};
  MovePresencePrice(count.data(), play, 0.125, settings, price.data());
  Expect(
      price == std::vector<double>({0.125, 0.25, 0.0, 0.0, -0.25, 0.5, 0.75, -0.25}),
      "The count held to, the step and the bounds are the settings'");
}

void TheSync() {
  SolverPresenceSettings settings = baseline;
  Expect(settings.sync_beta == 3 && settings.sync_window_s == 6, "Three times the changes expected within six seconds");
  settings.sync_window_s = 2;
  const std::vector<bool> all(10, true);
  {
    // One change expected at second 2: the seconds 0 to 4 are within two seconds of it.
    const std::vector<double> others = {0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const auto sync = PresenceSync(others.data(), Mask("1111110000"), all, settings);
    // Over the six play seconds the mean of 4, 4, 4, 4, 4, 1 is 3.5; over the other four it is 1.
    Expect(
        sync.size() == 10 && sync[0] == 4.0 / 3.5 && sync[4] == 4.0 / 3.5 && sync[5] == 1.0 / 3.5,
        "In play: 1 + 3 * the changes near, over its mean in play");
    Expect(sync[6] == 1.0 && sync[9] == 1.0, "Outside play: over its mean there, which is 1 here");
  }
  {
    // The window is cut at the grid's ends, and both of its ends count.
    const std::vector<double> others = {1, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    const auto sync = PresenceSync(others.data(), Mask("0000000000"), all, settings);
    // 4, 4, 4, 1, 1, 1, 1, 7, 7, 7: a mean of 3.7.
    const double mean = (4.0 + 4.0 + 4.0 + 1.0 + 1.0 + 1.0 + 1.0 + 7.0 + 7.0 + 7.0) / 10.0;
    Expect(
        sync[0] == 4.0 / mean && sync[2] == 4.0 / mean && sync[3] == 1.0 / mean && sync[6] == 1.0 / mean &&
            sync[7] == 7.0 / mean && sync[9] == 7.0 / mean,
        "A change counts for the seconds up to two away, both ends of the grid included");
    settings.sync_window_s = 0;
    const auto own = PresenceSync(others.data(), Mask("0000000000"), all, settings);
    const double narrow = (4.0 + 8.0 * 1.0 + 7.0) / 10.0;
    Expect(
        own[0] == 4.0 / narrow && own[1] == 1.0 / narrow && own[9] == 7.0 / narrow,
        "A window of nothing: the second's own changes");
    settings.sync_window_s = 2;
  }
  {
    // Seconds outside the periods are 1 and are in neither mean.
    const std::vector<double> others = {0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const auto sync = PresenceSync(others.data(), Mask("1111110000"), Mask("0011111100"), settings);
    // Play in a period: seconds 2 to 5, values 4, 4, 4, 1: a mean of 3.25. Not play: seconds 6 and 7.
    Expect(sync[0] == 1.0 && sync[1] == 1.0 && sync[8] == 1.0 && sync[9] == 1.0, "Outside the periods: 1");
    Expect(
        sync[2] == 4.0 / 3.25 && sync[5] == 1.0 / 3.25 && sync[6] == 1.0 && sync[7] == 1.0,
        "The means are over the periods' seconds");
  }
  {
    // No second of a kind: nothing to divide by.
    const std::vector<double> others = {1, 0, 0, 0};
    const auto no_play = PresenceSync(others.data(), Mask("0000"), Mask("1111"), settings);
    Expect(no_play[0] == 4.0 / 3.25 && no_play[2] == 4.0 / 3.25 && no_play[3] == 1.0 / 3.25, "A game without play");
    const auto no_period = PresenceSync(others.data(), Mask("1100"), Mask("0000"), settings);
    Expect(no_period == std::vector<double>({1.0, 1.0, 1.0, 1.0}), "And seconds of no period at all");
    settings.sync_beta = 2;
    const auto weaker = PresenceSync(others.data(), Mask("1111"), Mask("1111"), settings);
    Expect(weaker[0] == 3.0 / 2.5 && weaker[3] == 1.0 / 2.5, "The factor is the setting's");
  }
}

void TheMates() {
  SolverPresenceSettings settings = baseline;
  Expect(
      settings.mate_source_min_sightings == 10 && settings.mate_smoothing_s == 60 && settings.mate_clip == 3,
      "Ten sightings make a source; 60 s smooth and 3 bounds what he tells");
  {
    // A source: two digits other than 10, and sightings of two reads or more that weigh 10.
    const auto with = [](size_t sightings, double weight, size_t mark) {
      SolverSkaterSightings own;
      for (size_t k = 0; k < sightings; ++k) {
        own.sighting.push_back(k);
        own.weight.push_back(weight);
        own.mark.push_back(mark);
      }
      return own;
    };
    Expect(IsMateSource({SolverTeam::kA, 12}, with(10, 1.0, 2), settings), "Ten sightings of two reads: a source");
    Expect(!IsMateSource({SolverTeam::kA, 12}, with(9, 1.0, 7), settings), "Nine are not enough");
    Expect(IsMateSource({SolverTeam::kB, 99}, with(20, 0.5, 5), settings), "Twenty at a weight of a half are ten");
    Expect(!IsMateSource({SolverTeam::kB, 99}, with(19, 0.5, 5), settings), "Nineteen are nine and a half");
    Expect(
        !IsMateSource({SolverTeam::kA, 12}, with(30, 1.0, 1), settings) &&
            !IsMateSource({SolverTeam::kA, 12}, with(30, 1.0, 0), settings),
        "Sightings of one read do not count, however many");
    Expect(
        !IsMateSource({SolverTeam::kA, 10}, with(30, 1.0, 7), settings) &&
            !IsMateSource({SolverTeam::kA, 7}, with(30, 1.0, 7), settings),
        "A 10 and a one-digit number are no source");
    Expect(IsMateSource({SolverTeam::kA, 11}, with(30, 1.0, 7), settings), "An 11 is one");
    settings.mate_source_min_sightings = 9;
    Expect(IsMateSource({SolverTeam::kA, 12}, with(9, 1.0, 2), settings), "The number of sightings is the setting's");
    settings = baseline;
  }
  {
    // What a source tells: over the play seconds 0 to 3; seconds 4 and 5 are no play.
    const std::vector<double> receiver = {1.0, 1.0, 0.0, 0.0, 1.0, 1.0}, source = {1.0, 0.5, 0.5, 0.0, 1.0, 1.0};
    const std::vector<bool> play = Mask("111100");
    const auto says = MateSays(receiver.data(), source.data(), play, settings);
    // Both on 1.5 s, the receiver 2 s, the source 2 s of 4: a share of a half.
    const double while_on = (1.5 + 60.0 * 0.5) / (2.0 + 60.0), while_off = (0.5 + 60.0 * 0.5) / (2.0 + 60.0);
    Expect(
        says.on == std::log(while_on) - std::log(while_off),
        "On: how often the source is on while the receiver is, over while he is not");
    Expect(says.off == std::log(1.0 - while_on) - std::log(1.0 - while_off), "Off: the same of the source being off");
    Expect(
        says.on > 0 && says.off < 0, "A team-mate who is on with him speaks for him when on and against him when off");
    settings.mate_smoothing_s = 4;
    const auto less = MateSays(receiver.data(), source.data(), play, settings);
    Expect(less.on == std::log((1.5 + 2.0) / 6.0) - std::log((0.5 + 2.0) / 6.0), "The smoothing is the setting's");
    // Over other seconds of play they are another pair; and without play nothing is told.
    const auto later = MateSays(receiver.data(), source.data(), Mask("001111"), settings);
    Expect(
        later.on == std::log((2.0 + 4.0 * 0.625) / 6.0) - std::log((0.5 + 4.0 * 0.625) / 6.0),
        "Only the seconds of play count: of four, both are on two, the receiver two, the source two and a half");
    const auto none = MateSays(receiver.data(), source.data(), Mask("000000"), settings);
    Expect(none.on == 0.0 && none.off == 0.0, "Without a second of play nothing is told");
  }
  {
    // The bounds: shares inside 0.001 and 0.999, logarithms inside the clip.
    const std::vector<double> receiver = {1.0, 1.0, 0.0, 0.0}, source = {1.0, 1.0, 0.0, 0.0};
    const std::vector<bool> play = Mask("1111");
    settings = baseline;
    settings.mate_smoothing_s = 0;
    settings.mate_clip = 100;
    const auto says = MateSays(receiver.data(), source.data(), play, settings);
    Expect(
        says.on == std::log(1.0 - 1e-3) - std::log(1e-3) &&
            says.off == std::log(1.0 - (1.0 - 1e-3)) - std::log(1.0 - 1e-3),
        "Always together: the shares are kept at 0.999 and 0.001");
    settings.mate_clip = 3;
    const auto clipped = MateSays(receiver.data(), source.data(), play, settings);
    Expect(clipped.on == 3.0 && clipped.off == -3.0, "And what he tells inside 3 either way");
    const std::vector<double> never = {0.0, 0.0, 1.0, 1.0};
    const auto apart = MateSays(receiver.data(), never.data(), play, settings);
    Expect(apart.on == -3.0 && apart.off == 3.0, "Never together: the other way round");
    settings.mate_clip = 0.5;
    const auto narrow = MateSays(receiver.data(), source.data(), play, settings);
    Expect(narrow.on == 0.5 && narrow.off == -0.5, "The clip is the setting's");
  }
}

// ---- V2: the clean-up of a mask.

void TheCleanUp() {
  const auto clean = [](const std::string& mask, double gap, double shortest) {
    return Text(CleanedMask(Mask(mask), gap, shortest));
  };
  Expect(clean("111110001111100", 3, 5) == "111111111111100", "A hole of three seconds between two pieces is closed");
  Expect(clean("1111100001111100", 3, 5) == "1111100001111100", "One of four is not");
  Expect(
      clean("11100010001111", 3, 5) == "11111111111111",
      "Each hole is judged on the mask as it is: a piece of one second between two holes joins both sides");
  Expect(
      clean("0111100", 3, 5) == "0000000" && clean("0111110", 3, 5) == "0111110",
      "A piece of four seconds is dropped, one of five stays");
  Expect(
      clean("0110110", 3, 5) == "0111110",
      "Holes are closed before short pieces are dropped: two pieces of two make one of five");
  Expect(clean("0110110", 0, 5) == "0000000", "Without closing they are dropped");
  Expect(
      clean("0001111100", 3, 5) == "0001111100" && clean("1111100000", 3, 5) == "1111100000",
      "What lies before the first piece and after the last is no hole");
  Expect(
      clean("10011111", 3, 5) == "11111111" && clean("11111001", 3, 5) == "11111111",
      "A hole right after the mask's first second, or right before its last, is one");
  Expect(
      clean("111101111", 0.5, 0) == "111101111" && clean("111101111", 1, 0) == "111111111",
      "A hole of the gap's length is closed, a longer one is not");
  Expect(
      clean("11101111001", 3.5, 4.5) == "11111111111" && clean("1110000111", 3.5, 4.5) == "0000000000",
      "The two numbers need not be whole");
  Expect(clean("0101100111", 0, 0) == "0101100111", "Nothing to close and nothing to drop: the mask");
  Expect(
      clean("", 3, 5).empty() && clean("0000", 3, 5) == "0000" && clean("1", 3, 1) == "1" && clean("1", 3, 2) == "0",
      "An empty mask, an empty one of four seconds, a mask of one second");
}

// ---- Decoder P as a whole, on a game made by hand.

// A minute of two teams of three, looked at twice a second: each skater is read in three bursts.
struct Minute {
  Seen seen;
  std::vector<SolverSkater> skaters;
  Minute() {
    seen.front.identities = Listed({11, 12, 13}, {31, 32, 33});
    seen.front.colour.fitted = true;
    for (const auto& identity : seen.front.identities)
      skaters.push_back({identity.team, identity.number});
    for (int k = 0; k < 120; ++k) {
      const double t = 0.25 + 0.5 * k;
      for (size_t s = 0; s < skaters.size(); ++s) {
        const size_t look = seen.Look(t, s + 1, skaters[s].team == SolverTeam::kA ? 2.0 : -2.0);
        if ((k + 7 * static_cast<int>(s)) % 40 < 6)
          seen.Stock(look, std::to_string(skaters[s].number).c_str());
      }
    }
    seen.evidence.play = {{5.0, 25.0}, {35.0, 55.0}};
    seen.evidence.periods = {{5.0, 55.0}};
    seen.evidence.clock = SolverClock(seen.evidence.play);
  }
};

void TheDecoder() {
  Minute minute;
  const SolverFront& front = minute.seen.front;
  const auto presence = Take(SolvePresence(front, minute.skaters, baseline, model.presence), "a minute");
  Expect(presence.ran && presence.seconds == 61, "A minute of looks is a grid of 61 seconds");
  Expect(
      presence.posterior.size() == 6 * 61 && presence.on.size() == 6 * 61 && presence.multipliers.size() == 6 &&
          presence.play.size() == 61 && presence.active.size() == 61,
      "A value a skater and second");
  Expect(
      presence.play == PlaySeconds(minute.seen.evidence.play, 61) &&
          presence.active == PresenceActive(minute.seen.evidence.periods, baseline, 61),
      "The seconds of play and of the period");
  bool probabilities = true, shown = true, any = false;
  for (size_t s = 0; s < 6; ++s)
    for (int64_t second = 0; second < 61; ++second) {
      const double p = presence.Posterior(s, second);
      probabilities = probabilities && p > 0 && p < 1 && p == presence.posterior[s * 61 + static_cast<size_t>(second)];
      shown = shown &&
          presence.On(s, second) == (p >= baseline.on_threshold && presence.active[static_cast<size_t>(second)]);
      any = any || presence.On(s, second);
    }
  Expect(probabilities, "Each is a probability");
  Expect(shown && any, "A skater is shown where it reaches the threshold, inside the period");
  for (const auto& mult : presence.multipliers)
    Expect(
        mult[0] >= 0.1 && mult[0] <= 4 && mult[1] >= 0.1 && mult[1] <= 4,
        "A skater's multipliers lie inside their bounds");
  {
    // The threshold at its number: a posterior that is the threshold is shown.
    SolverPresenceSettings settings = baseline;
    settings.on_threshold = presence.Posterior(2, 30);
    const auto at =
        Take(SolvePresence(front, minute.skaters, settings, model.presence), "the threshold at a posterior");
    Expect(at.posterior == presence.posterior && at.On(2, 30), "A posterior exactly at the threshold is shown");
    settings.on_threshold = std::nextafter(presence.Posterior(2, 30), 1.0);
    const auto above =
        Take(SolvePresence(front, minute.skaters, settings, model.presence), "the threshold a little above");
    Expect(!above.On(2, 30), "And one a little under it is not");
    settings.on_threshold = 0;
    settings.period_lead_s = 0;
    settings.period_tail_s = 0;
    const auto inside = Take(SolvePresence(front, minute.skaters, settings, model.presence), "a threshold of 0");
    bool only = true;
    for (size_t s = 0; s < 6; ++s)
      for (int64_t second = 0; second < 61; ++second)
        only = only && inside.On(s, second) == (second >= 5 && second < 55);
    Expect(only, "Nobody is shown outside the period, whatever the threshold");
  }
  {
    // The mask the vote takes.
    for (size_t s = 0; s < 6; ++s) {
      std::vector<bool> row;
      for (int64_t second = 0; second < 61; ++second)
        row.push_back(presence.On(s, second));
      Expect(
          PresenceMask(presence, s, 3, 5) == CleanedMask(row, 3, 5),
          "A skater's mask is what the decoder shows of him, cleaned up");
      Expect(PresenceMask(presence, s, 0, 0) == row, "With nothing to close or drop it is what the decoder shows");
    }
  }
  {
    // The same evidence gives the same answer.
    const auto again = Take(SolvePresence(front, minute.skaters, baseline, model.presence), "a minute, again");
    Expect(
        again.posterior == presence.posterior && again.on == presence.on && again.multipliers == presence.multipliers,
        "The same twice");
  }
  {
    // Where it cannot run: no skater, no instant.
    const auto nobody = Take(SolvePresence(front, {}, baseline, model.presence), "no skater");
    Expect(
        !nobody.ran && nobody.seconds == 61 && nobody.posterior.empty() && nobody.on.empty() && nobody.play.empty() &&
            nobody.active.empty() && nobody.multipliers.empty(),
        "Without a skater it does not run, and holds the grid's seconds alone");
    Seen empty;
    empty.front.identities = Listed({11}, {31});
    const auto nothing =
        Take(SolvePresence(empty.front, {{SolverTeam::kA, 11}}, baseline, model.presence), "no instant");
    Expect(!nothing.ran && nothing.seconds == 1 && nothing.posterior.empty(), "Nor without an instant");
    // One instant is enough.
    Seen once;
    once.front.identities = Listed({11}, {31});
    once.Look(0.25, 1);
    const auto one = Take(SolvePresence(once.front, {{SolverTeam::kA, 11}}, baseline, model.presence), "one instant");
    Expect(
        one.ran && one.seconds == 2 && one.posterior.size() == 2, "With one instant it runs, on a grid of two seconds");
  }
  {
    // A game without play, without a period and without a read still runs.
    Seen bare;
    bare.front.identities = Listed({11, 12}, {31});
    for (int k = 0; k < 40; ++k)
      bare.Look(0.25 + 0.5 * k, 1);
    const std::vector<SolverSkater> skaters = {{SolverTeam::kA, 11}, {SolverTeam::kA, 12}, {SolverTeam::kB, 31}};
    const auto solved = Take(SolvePresence(bare.front, skaters, baseline, model.presence), "a bare game");
    Expect(
        solved.ran && solved.seconds == 21 && std::count(solved.active.begin(), solved.active.end(), true) == 21 &&
            std::count(solved.play.begin(), solved.play.end(), true) == 0,
        "No play, and every second of a period");
    bool even = true;
    for (int64_t second = 0; second < 21; ++second)
      even = even && solved.Posterior(0, second) == solved.Posterior(1, second) && solved.Posterior(0, second) > 0 &&
          solved.Posterior(0, second) < 1;
    Expect(even, "Two team-mates nobody read are on alike");
    for (const auto& mult : solved.multipliers)
      Expect(mult[0] == 1.0 && mult[1] == 1.0, "Without play nothing is learnt of a skater's own rates");
    // A grid shorter than the window in which team-mates change together.
    Seen brief;
    brief.front.identities = Listed({11, 12});
    for (int k = 0; k < 6; ++k)
      brief.Look(0.25 + 0.5 * k, 1);
    const auto few = Take(
        SolvePresence(brief.front, {{SolverTeam::kA, 11}, {SolverTeam::kA, 12}}, baseline, model.presence),
        "four seconds");
    Expect(
        few.ran && few.seconds == 4 && few.Posterior(0, 3) > 0 && few.Posterior(0, 3) < 1,
        "A grid of four seconds is solved");
  }
  {
    // Stopping: asked once before every pass, four rounds of thirty.
    int asked = 0;
    const auto whole = SolvePresence(front, minute.skaters, baseline, model.presence, [&asked] {
      ++asked;
      return false;
    });
    Expect(whole.ok() && asked == 120, "A solve that is never stopped asks once a pass: " + std::to_string(asked));
    Expect(whole.ok() && whole->posterior == presence.posterior, "And answers as one that nobody asks");
    for (const int stop_at : {1, 2, 61, 120}) {
      asked = 0;
      const auto stopped = SolvePresence(
          front, minute.skaters, baseline, model.presence, [&asked, stop_at] { return ++asked == stop_at; });
      Expect(
          Refuses(stopped.status(), absl::StatusCode::kCancelled, "The solve was stopped") && asked == stop_at,
          "Stopped at the question it was told to stop at: " + std::to_string(stop_at));
    }
    SolverPresenceSettings settings = baseline;
    settings.mate_weight = 0;
    asked = 0;
    Expect(
        SolvePresence(front, minute.skaters, settings, model.presence, [&asked] { return ++asked < 0; }).ok() &&
            asked == 60,
        "Without mates there are two rounds");
    settings = baseline;
    settings.mate_rounds = 3;
    settings.price_iterations = 7;
    asked = 0;
    Expect(
        SolvePresence(front, minute.skaters, settings, model.presence, [&asked] { return ++asked < 0; }).ok() &&
            asked == 35,
        "The rounds and the passes are the settings'");
  }
}

void WhatItCannotRunWith() {
  Minute minute;
  const SolverFront& front = minute.seen.front;
  const auto refuses =
      [&](const SolverPresenceSettings& settings, const SolverModel::Presence& rates, const std::string& words) {
        return Refuses(
            SolvePresence(front, minute.skaters, settings, rates).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with " + words);
      };
  {
    // A rate of the model that is not above 0.
    SolverModel::Presence rates = model.presence;
    rates.rate_init[0][4][1] = 0.0;
    Expect(
        refuses(baseline, rates, "the model's presence.rate_init.two.2,2: a rate has to be above 0"),
        "A rate of 0 off the ice");
    rates = model.presence;
    rates.rate_init[2][7][0] = -0.01;
    Expect(
        refuses(baseline, rates, "the model's presence.rate_init.one.3,2: a rate has to be above 0"),
        "A rate below 0 on the ice");
    rates = model.presence;
    rates.rate_init[1][0][0] = std::numeric_limits<double>::quiet_NaN();
    Expect(
        refuses(baseline, rates, "the model's presence.rate_init.ten.1,0: a rate has to be above 0"),
        "A rate that is no number");
    rates = model.presence;
    rates.rate_init[0][0] = {1e-300, 1e-300};
    Expect(SolvePresence(front, minute.skaters, baseline, rates).ok(), "Any rate above 0 is taken");
    // Also where there is nothing to solve.
    rates.rate_init[0][0][0] = 0.0;
    Expect(
        Refuses(
            SolvePresence(front, {}, baseline, rates).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with the model's presence.rate_init.two.1,0: a rate has to be above 0"),
        "A model is refused whether or not there is a skater");
  }
  {
    // A rest and a stay have a phase each.
    SolverPresenceSettings settings = baseline;
    settings.shift_phases = 0;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.rest_phases 5 and shift_phases 0: a rest and a stay have a phase each at least"),
        "A stay of no phase");
    settings = baseline;
    settings.rest_phases = 0;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.rest_phases 0 and shift_phases 3: a rest and a stay have a phase each at least"),
        "A rest of no phase");
    settings.rest_phases = -1;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.rest_phases -1 and shift_phases 3: a rest and a stay have a phase each at least"),
        "A rest of less than none");
    settings = baseline;
    settings.shift_phases = 1;
    settings.rest_phases = 1;
    Expect(SolvePresence(front, minute.skaters, settings, model.presence).ok(), "One phase each is a chain");
  }
  {
    // A phase passes into the next once a second at most: a stay of 82 s has 82 phases at most.
    SolverPresenceSettings settings = baseline;
    settings.shift_phases = 83;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.shift_phases 83 and shift_mean_s 82: a stay has a second for each of its "
            "phases at least"),
        "83 phases in 82 seconds");
    settings.shift_phases = 82;
    Expect(SolvePresence(front, minute.skaters, settings, model.presence).ok(), "82 phases in 82 seconds");
    settings = baseline;
    settings.shift_mean_s = 0;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.shift_phases 3 and shift_mean_s 0: a stay has a second for each of its "
            "phases at least"),
        "A stay of no length");
    settings.shift_mean_s = std::numeric_limits<double>::quiet_NaN();
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.shift_phases 3 and shift_mean_s nan: a stay has a second for each of its "
            "phases at least"),
        "A length that is no number");
  }
  {
    // A rest's phases too: three skaters of whom five are on rest 82 / 5 s, which five phases fit and
    // seventeen do not.
    SolverPresenceSettings settings = baseline;
    settings.rest_phases = 17;
    Expect(
        refuses(
            settings,
            model.presence,
            "shifts.solver.presence.rest_phases 17 for team A, which lists 3: a rest of 16.4 seconds has a second "
            "for each of its phases at least"),
        "Seventeen phases in a rest of 16.4 s");
    settings.rest_phases = 16;
    Expect(SolvePresence(front, minute.skaters, settings, model.presence).ok(), "Sixteen fit");
    // A larger team rests longer: of twelve skaters, five are on, and a rest is 82 * 7 / 5 s.
    Seen seen;
    std::vector<SolverSkater> twelve;
    for (int n = 11; n < 23; ++n)
      twelve.push_back({SolverTeam::kB, n});
    seen.front.identities = Listed({}, {11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22});
    seen.Look(0.25, 1);
    seen.Look(0.75, 1);
    settings.rest_phases = 100;
    Expect(
        SolvePresence(seen.front, twelve, settings, model.presence).ok(),
        "A hundred phases fit the rest of a team of twelve");
    twelve.resize(7);
    Expect(
        Refuses(
            SolvePresence(seen.front, twelve, settings, model.presence).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with shifts.solver.presence.rest_phases 100 for team B, which lists 7: a rest of "
            "32.8 seconds has a second for each of its phases at least"),
        "And not that of a team of seven; the team is named");
    // A rest that has exactly a second for each phase is taken: of ten skaters half are on, and a rest is as
    // long as a stay.
    std::vector<SolverSkater> ten;
    for (int n = 11; n < 21; ++n)
      ten.push_back({SolverTeam::kB, n});
    settings.rest_phases = 82;
    Expect(
        PresenceChainOf(10, settings).rest_advance == 1.0 &&
            SolvePresence(seen.front, ten, settings, model.presence).ok(),
        "82 phases in a rest of 82 s pass once a second, which is allowed");
    settings.rest_phases = 83;
    Expect(
        Refuses(
            SolvePresence(seen.front, ten, settings, model.presence).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with shifts.solver.presence.rest_phases 83 for team B, which lists 10: a rest of 82 "
            "seconds has a second for each of its phases at least"),
        "And 83 are not");
    settings.rest_phases = 100;
    twelve.resize(1);
    Expect(
        Refuses(
            SolvePresence(seen.front, twelve, settings, model.presence).status(),
            absl::StatusCode::kInvalidArgument,
            "Decoder P cannot run with shifts.solver.presence.rest_phases 100 for team B, which lists 1: a rest of "
            "16.4 seconds has a second for each of its phases at least"),
        "Nor that of a team of one");
  }
}

// ---- The measured program's decoder P, on the made-up games.

// A game of SolverCases.h with what a run of it gives the front end and decoder T. With a faceoff, its
// first play stretch and its period begin at that second instead.
struct Made {
  SolverCaseGame game;
  SolverEvidence view;
};
const Made& GameOf(const std::string& name, int64_t faceoff = -1) {
  static std::map<std::pair<std::string, int64_t>, Made> made;
  static const auto games = SolverCaseGames();
  const auto found = made.find({name, faceoff});
  if (found != made.end())
    return found->second;
  Made& game = made[{name, faceoff}];
  game.game = MakeSolverCaseGame(games.at(name));
  Evidence evidence = SolverCaseEvidence(game.game);
  if (faceoff >= 0) {
    evidence.play.at(0).start_ns = faceoff * 1000000000;
    evidence.periods.at(0).start_ns = faceoff * 1000000000;
  }
  game.view = Take(MakeSolverEvidence(evidence), name + ": the evidence");
  return game;
}
SolverCaseRun RunOf(const std::string& name) {
  for (const auto& run : SolverCaseRuns())
    if (run.name == name)
      return run;
  std::cerr << "FAILED: no run is called " << name << '\n';
  std::exit(1);
}
// The front end and decoder T of a run, once.
const SolverPaths& PathsOf(const std::string& name, int64_t faceoff) {
  static std::map<std::pair<std::string, int64_t>, SolverPaths> solved;
  const auto found = solved.find({name, faceoff});
  if (found != solved.end())
    return found->second;
  const SolverCaseRun run = RunOf(name);
  const Made& made = GameOf(run.game, faceoff);
  SolverFrontSettings settings = front_baseline;
  if (run.both) {
    settings.readers = {"pinned", "stock"};
    settings.min_confidence.pinned = 0.8;
    settings.min_confidence.stock = 0.65;
  }
  return solved[{name, faceoff}] = Take(
             SolvePaths(made.view, SolverCaseRoster(run, made.game), settings, paths_baseline, model),
             name + ": decoder T");
}

// The baseline's settings with those a run of the table changes.
SolverPresenceSettings SettingsOf(const std::string& run, size_t* changed) {
  using S = SolverPresenceSettings;
  static const std::map<std::string, double S::*> numbers = {
      {"chain_gap_s", &S::chain_gap_s},
      {"contest_margin_s", &S::contest_margin_s},
      {"colour_sighting_cap", &S::colour_sighting_cap},
      {"shift_mean_s", &S::shift_mean_s},
      {"boundary_at_stoppage", &S::boundary_at_stoppage},
      {"switch_cap", &S::switch_cap},
      {"period_lead_s", &S::period_lead_s},
      {"period_tail_s", &S::period_tail_s},
      {"price_step", &S::price_step},
      {"price_step_halves_after", &S::price_step_halves_after},
      {"price_min_stretch_s", &S::price_min_stretch_s},
      {"sync_beta", &S::sync_beta},
      {"sync_damping", &S::sync_damping},
      {"player_prior_sightings", &S::player_prior_sightings},
      {"mate_weight", &S::mate_weight},
      {"mate_clip", &S::mate_clip},
      {"mate_smoothing_s", &S::mate_smoothing_s},
      {"mate_source_min_sightings", &S::mate_source_min_sightings},
      {"mate_damping", &S::mate_damping},
      {"on_threshold", &S::on_threshold}};
  static const std::map<std::string, int64_t S::*> wholes = {
      {"shift_phases", &S::shift_phases},
      {"rest_phases", &S::rest_phases},
      {"skaters_on", &S::skaters_on},
      {"price_iterations", &S::price_iterations},
      {"sync_window_s", &S::sync_window_s},
      {"mate_rounds", &S::mate_rounds}};
  static const std::map<std::string, S::Bounds S::*> pairs = {
      {"price_bounds", &S::price_bounds}, {"player_multiplier_bounds", &S::player_multiplier_bounds}};
  SolverPresenceSettings settings = baseline;
  for (const auto& row : kSolverPresenceCaseSettings) {
    if (run != row.run)
      continue;
    ++*changed;
    if (numbers.count(row.key))
      settings.*numbers.at(row.key) = row.value;
    else if (wholes.count(row.key))
      settings.*wholes.at(row.key) = static_cast<int64_t>(row.value);
    else if (pairs.count(row.key))
      settings.*pairs.at(row.key) = {row.value, row.second};
    else
      Expect(false, run + ": the table changes a setting the test does not know, " + row.key);
  }
  return settings;
}

struct Decoded {
  const SolverPaths* paths = nullptr;
  SolverPresenceSettings settings;
  SolverPresence presence;
};
// Decoder P of a run of the table, once.
const Decoded& DecodedOf(const char* run) {
  const std::string name = run;
  static std::map<std::string, Decoded> decoded;
  const auto found = decoded.find(name);
  if (found != decoded.end())
    return found->second;
  const SolverPresenceCaseRunRow* row = nullptr;
  for (const auto& candidate : kSolverPresenceCaseRuns)
    if (name == candidate.run)
      row = &candidate;
  if (!row) {
    std::cerr << "FAILED: the table has no run called " << name << '\n';
    std::exit(1);
  }
  Decoded& made = decoded[name];
  size_t changed = 0;
  int64_t faceoff = -1;
  for (const auto& moved : kSolverPresenceCaseFaceoffs)
    if (name == moved.run)
      faceoff = moved.second;
  made.paths = &PathsOf(row->of, faceoff);
  made.settings = SettingsOf(name, &changed);
  made.presence =
      Take(SolvePresence(made.paths->front, made.paths->skaters, made.settings, model.presence), name + ": decoder P");
  return made;
}

void TheMeasuredDecoder() {
  Expect(kSolverPresenceCaseCleanups.size() == 1, "The table says once what the clean-up is");
  const double gap = kSolverPresenceCaseCleanups.empty() ? 0 : kSolverPresenceCaseCleanups[0].gap;
  const double shortest = kSolverPresenceCaseCleanups.empty() ? 0 : kSolverPresenceCaseCleanups[0].shortest;
  Expect(
      gap == 3 && shortest == 5,
      "Holes of three seconds are closed and pieces under five dropped, as the measured program's vote does");
  const auto runs = SolverCaseRuns();
  Expect(
      kSolverPresenceCaseRuns.size() > runs.size(),
      "The table has every run of the made-up games, and more of its own");
  for (size_t i = 0; i < std::min(runs.size(), kSolverPresenceCaseRuns.size()); ++i)
    Expect(
        runs[i].name == kSolverPresenceCaseRuns[i].run && runs[i].name == kSolverPresenceCaseRuns[i].of,
        "The table's run " + std::to_string(i) + " is the made-up games' " + runs[i].name);
  size_t ran = 0, cells = 0, changed = 0, shown = 0, dropped = 0, read_by_two = 0, uncounted = 0, outside = 0,
         bounded = 0, from_the_start = 0;
  for (const auto& row : kSolverPresenceCaseRuns) {
    const std::string name = row.run;
    const Decoded& made = DecodedOf(row.run);
    SettingsOf(name, &changed);
    const SolverPresence& presence = made.presence;
    Expect(presence.ran == row.ran, name + ": whether decoder P ran");
    Expect(presence.seconds == row.seconds, name + ": the grid's seconds, " + std::to_string(presence.seconds));
    std::vector<const SolverPresenceCaseSkaterRow*> rows;
    for (const auto& skater : kSolverPresenceCaseSkaters)
      if (name == skater.run)
        rows.push_back(&skater);
    if (!presence.ran || !row.ran) {
      Expect(rows.empty(), name + ": a decoder that did not run has no skater's row");
      continue;
    }
    ++ran;
    Expect(
        std::count(presence.play.begin(), presence.play.end(), true) == row.play &&
            std::count(presence.active.begin(), presence.active.end(), true) == row.active,
        name + ": the seconds of play and of a period");
    outside += static_cast<size_t>(row.seconds - row.active);
    from_the_start += presence.play[0] ? 1 : 0;

    // The sightings, bit for bit; their colour to the digits two front ends share.
    const SolverSightings sightings = PresenceSightings(made.paths->front, made.settings);
    SolverCaseDigest digest;
    double colour = 0.0;
    for (size_t s = 0; s < sightings.size(); ++s) {
      digest.Add(sightings.track[s]);
      digest.Add(static_cast<int64_t>(sightings.number[s]));
      digest.Add(sightings.t0[s]);
      digest.Add(sightings.t1[s]);
      digest.Add(sightings.reads[s]);
      digest.Add(sightings.stock[s]);
      digest.Add(sightings.contest[s]);
      colour += sightings.colour[s];
      read_by_two += sightings.stock[s] > 0 && sightings.stock[s] < sightings.reads[s] ? 1 : 0;
      uncounted += sightings.Usable(s) ? 0 : 1;
      bounded += std::fabs(sightings.colour[s]) == made.settings.colour_sighting_cap ? 1 : 0;
    }
    Expect(sightings.size() == row.sightings, name + ": " + std::to_string(sightings.size()) + " sightings");
    Expect(digest.value() == row.digest, name + ": the sightings, bit for bit");
    Expect(Near(colour, row.colour), name + ": the sightings' colours, " + Show(colour));

    // Each skater.
    const std::vector<SolverSkater>& skaters = made.paths->skaters;
    Expect(skaters.size() == rows.size(), name + ": " + std::to_string(skaters.size()) + " skaters");
    for (size_t s = 0; s < std::min(rows.size(), skaters.size()); ++s) {
      const SolverPresenceCaseSkaterRow& want = *rows[s];
      const std::string who = name + ", " + std::string(1, want.team) + " " + std::to_string(want.number);
      Expect(
          SolverTeamName(skaters[s].team) == want.team && skaters[s].number == want.number,
          who + ": the skater at this place");
      const auto own = SkaterSightings(made.paths->front, sightings, skaters[s], presence.seconds);
      Expect(own.size() == want.sightings, who + ": his sightings, " + std::to_string(own.size()));
      Expect(std::count(own.covered.begin(), own.covered.end(), true) == want.covered, who + ": his covered seconds");
      Expect(
          Near(presence.multipliers[s][0], want.multiplier_on) && Near(presence.multipliers[s][1], want.multiplier_off),
          who + ": his multipliers, " + Show(presence.multipliers[s][0]) + " and " + Show(presence.multipliers[s][1]));
      double sum = 0.0, weighted = 0.0;
      SolverCaseDigest on, cleaned;
      int64_t on_seconds = 0, cleaned_seconds = 0;
      const std::vector<bool> mask = PresenceMask(presence, s, gap, shortest);
      for (int64_t second = 0; second < presence.seconds; ++second) {
        const double p = presence.Posterior(s, second);
        sum += p;
        weighted += p * static_cast<double>(second % 97 + 1);
        if (presence.On(s, second)) {
          on.Add(second);
          ++on_seconds;
        }
        if (mask[static_cast<size_t>(second)]) {
          cleaned.Add(second);
          ++cleaned_seconds;
        }
      }
      Expect(
          Near(sum, want.sum) && Near(weighted, want.weighted),
          who + ": his probabilities, " + Show(sum) + " and " + Show(weighted));
      Expect(
          on_seconds == want.on && on.value() == want.on_digest,
          who + ": the seconds he is shown, " + std::to_string(on_seconds));
      Expect(
          cleaned_seconds == want.cleaned && cleaned.value() == want.cleaned_digest,
          who + ": the seconds he is shown after the clean-up, " + std::to_string(cleaned_seconds));
      // The table's seconds do not hang on a probability's last digits.
      Expect(want.margin > 1e-7, who + ": no probability lies nearer the threshold than two programs may differ");
      cells += static_cast<size_t>(presence.seconds);
      shown += static_cast<size_t>(on_seconds);
      dropped += static_cast<size_t>(on_seconds != cleaned_seconds ? 1 : 0);
    }
  }
  Expect(
      ran == 30 && changed == kSolverPresenceCaseSettings.size() && changed == 61 && cells == 201666 &&
          shown == 101755 && dropped == 9 && read_by_two == 120 && uncounted == 440 && outside == 20 &&
          bounded == 5433 && from_the_start == 1,
      "The runs make decoder P run, with other settings, sightings of two readers, sightings that do not count, "
      "colours at their bound, seconds outside a period, play in the grid's first second and pieces to clean up: " +
          std::to_string(ran) + " ran, " + std::to_string(changed) + " settings changed, " + std::to_string(cells) +
          " cells, " + std::to_string(shown) + " shown, " + std::to_string(dropped) + " skaters cleaned up, " +
          std::to_string(read_by_two) + " sightings of two readers, " + std::to_string(uncounted) + " uncounted, " +
          std::to_string(outside) + " seconds outside, " + std::to_string(bounded) + " bounded, " +
          std::to_string(from_the_start) + " with play from the start");
}

// ---- What the cases are for: the measured program's own claims, as far as they are decoder P's.

struct Looked {
  const Decoded* decoded;
  const SolverCaseGame* game;
  std::vector<bool> play;
  explicit Looked(const char* name) : decoded(&DecodedOf(name)), game(&GameOf(RunOf(name).game).game) {
    play = Stretches(game->schedule);
  }
  std::vector<bool> Stretches(const std::vector<std::pair<int64_t, int64_t>>& milliseconds) const {
    std::vector<bool> mask(static_cast<size_t>(decoded->presence.seconds), false);
    for (const auto& [a, b] : milliseconds)
      for (auto s = static_cast<int64_t>(RoundHalfEven(static_cast<double>(a) / 1000.0));
           s < static_cast<int64_t>(RoundHalfEven(static_cast<double>(b) / 1000.0)) && s < decoded->presence.seconds;
           ++s)
        mask[static_cast<size_t>(s)] = true;
    return mask;
  }
  static std::vector<bool> And(std::vector<bool> a, const std::vector<bool>& b) {
    for (size_t i = 0; i < a.size(); ++i)
      a[i] = a[i] && b[i];
    return a;
  }
  // The play seconds a player was on, and those decoder P shows him after the vote's clean-up.
  std::vector<bool> Truth(char team, int number) const {
    const auto found = game->truth.find({team, number});
    return And(found == game->truth.end() ? std::vector<bool>(play.size(), false) : Stretches(found->second), play);
  }
  std::vector<bool> Shown(char team, int number) const {
    const auto& skaters = decoded->paths->skaters;
    for (size_t s = 0; s < skaters.size(); ++s)
      if (SolverTeamName(skaters[s].team) == team && skaters[s].number == number)
        return And(PresenceMask(decoded->presence, s, 3, 5), play);
    return std::vector<bool>(play.size(), false);
  }
  bool Has(char team, int number) const {
    for (const auto& skater : decoded->paths->skaters)
      if (SolverTeamName(skater.team) == team && skater.number == number)
        return true;
    return false;
  }
  static int64_t Count(const std::vector<bool>& mask) {
    return std::count(mask.begin(), mask.end(), true);
  }
  static int64_t In(const std::vector<bool>& a, const std::vector<bool>& b) {
    return Count(And(a, b));
  }
  static int64_t Out(const std::vector<bool>& a, const std::vector<bool>& b) {
    return Count(a) - In(a, b);
  }
  // Over every skater: seconds shown and true, shown and not true, true and not shown.
  std::array<int64_t, 3> Score() const {
    std::array<int64_t, 3> tally = {0, 0, 0};
    for (const auto& skater : decoded->paths->skaters) {
      const auto truth = Truth(SolverTeamName(skater.team), skater.number);
      const auto shown = Shown(SolverTeamName(skater.team), skater.number);
      tally[0] += In(truth, shown);
      tally[1] += Out(shown, truth);
      tally[2] += Out(truth, shown);
    }
    return tally;
  }
};

void TheCases() {
  {
    // Two lines a team, alternating at stoppages: every skater's shifts are found, to the second in play.
    const Looked game("two_lines");
    const auto tally = game.Score();
    Expect(
        tally[0] == 2500 && tally[1] == 0 && tally[2] == 0,
        "Two lines: decoder P shows every skater in each play second he is on, and in no other: " +
            std::to_string(tally[0]) + " right, " + std::to_string(tally[1]) + " wrong, " + std::to_string(tally[2]) +
            " missed");
    Expect(
        game.decoded->paths->skaters.size() == 20 && game.decoded->paths->front.fitted(),
        "Twenty skaters, a colour model");
  }
  {
    // The same evidence gives the same answer.
    const Decoded& a = DecodedOf("same_twice");
    const auto b = Take(SolvePresence(a.paths->front, a.paths->skaters, a.settings, model.presence), "the same, again");
    Expect(
        a.presence.posterior == b.posterior && a.presence.on == b.on && a.presence.multipliers == b.multipliers &&
            !a.presence.on.empty(),
        "The same twice");
  }
  {
    // 17 is worn by both teams: colour gives each sighting to its team.
    const Looked game("number_on_both_teams");
    for (const char team : {'A', 'B'}) {
      const auto truth = game.Truth(team, 17), shown = game.Shown(team, 17);
      Expect(
          Looked::Count(truth) >= 100 && Looked::In(shown, truth) == Looked::Count(truth) &&
              Looked::Out(shown, truth) == 0,
          std::string("Team ") + team + "'s 17 is shown in its own stretches and in no other");
    }
  }
  {
    // A 13 leaves 23 s into the third stretch and A 21 comes on 2 s later, on the fly. Decoder P knows
    // changes at stoppages better than changes in play: it keeps 13 on for 26 of the 27 s that are left of
    // the stretch, and shows 21 in the last of them alone.
    const Looked game("change_on_the_fly");
    const auto truth_13 = game.Truth('A', 13), truth_21 = game.Truth('A', 21);
    Expect(Looked::In(game.Shown('A', 13), truth_13) == Looked::Count(truth_13), "A 13 is shown while he is on");
    Expect(
        Looked::Out(game.Shown('A', 13), truth_13) > 20 && Looked::Out(game.Shown('A', 13), truth_13) <= 27,
        "And for most of the 27 s after he left: a change on the fly is this decoder's weakness");
    Expect(
        Looked::In(game.Shown('A', 21), truth_21) >= 100 && Looked::Out(game.Shown('A', 21), truth_21) == 0,
        "A 21 is shown in his own stretches, and never where he is not on");
    const auto tally = game.Score();
    Expect(tally[1] <= 27 && tally[2] <= 25, "Nobody else is wrong for it");
  }
  {
    // The roster lists A 99, who is not there: no second of his.
    const Looked game("roster_line_nobody_wears");
    Expect(
        game.Has('A', 99) && Looked::Count(game.Shown('A', 99)) == 0,
        "A listed number nobody wears is shown in no second of play");
    const auto tally = game.Score();
    Expect(tally[0] == 2500 && tally[1] == 0 && tally[2] == 0, "And everybody else as without him");
  }
  {
    // A 15's number is never read: decoder P places him from the count and from who else is on.
    const Looked game("player_never_read");
    const auto truth = game.Truth('A', 15), shown = game.Shown('A', 15);
    const auto own = SkaterSightings(
        game.decoded->paths->front,
        PresenceSightings(game.decoded->paths->front, game.decoded->settings),
        {SolverTeam::kA, 15},
        game.decoded->presence.seconds);
    Expect(own.size() == 0, "A 15 has no sighting");
    Expect(
        Looked::In(shown, truth) > 0.9 * Looked::Count(truth) && Looked::Out(shown, truth) < 0.1 * Looked::Count(truth),
        "And is shown in his own stretches all the same: " + std::to_string(Looked::In(shown, truth)) + " of " +
            std::to_string(Looked::Count(truth)) + " s, " + std::to_string(Looked::Out(shown, truth)) + " false");
    const auto tally = game.Score();
    Expect(tally[1] == 0, "Nobody is shown in his place");
  }
  {
    // Team A's goalie stands in his crease and is read: he is no skater, and no skater gets his time.
    const Looked game("goalie_stands");
    Expect(!game.Has('A', 1), "A goalie is none of decoder P's skaters");
    const auto tally = game.Score();
    Expect(tally[1] == 0 && tally[2] == 0, "And the skaters are shown as they play");
  }
  {
    // A body that stands still all game and reads 12: decoder P does not know standing from skating, and
    // shows A 12 for some of the time he does not play. Decoder T is the one that knows.
    const Looked game("standing_body");
    const auto truth = game.Truth('A', 12), shown = game.Shown('A', 12);
    Expect(Looked::In(shown, truth) == Looked::Count(truth), "A 12 is shown while he plays");
    Expect(
        Looked::Out(shown, truth) > 0 && Looked::Out(shown, truth) < 0.2 * Looked::Count(truth),
        "And for " + std::to_string(Looked::Out(shown, truth)) + " s that only the standing body speaks for");
  }
  {
    // A 18 is read as 13 one time in five: A 13 gets next to nothing in the stretches only 18 plays.
    const Looked game("misread_team_mate");
    const auto truth = game.Truth('A', 13), shown = game.Shown('A', 13);
    Expect(
        Looked::Out(shown, truth) <= 10 && Looked::In(shown, truth) > 0.9 * Looked::Count(truth),
        "A 13 is shown " + std::to_string(Looked::Out(shown, truth)) + " s while only 18 plays");
  }
  {
    // A one-digit number and a 10 are read like the others here: both are shown as they play.
    const Looked game("one_digit_number");
    for (const auto& [team, number] : {std::pair{'A', 7}, std::pair{'B', 10}}) {
      const auto truth = game.Truth(team, number), shown = game.Shown(team, number);
      Expect(
          Looked::Count(truth) >= 100 && Looked::In(shown, truth) == Looked::Count(truth) &&
              Looked::Out(shown, truth) == 0,
          std::string(1, team) + " " + std::to_string(number) + " is shown as he plays");
    }
  }
  {
    // A burst of reads every 45 s only: most of the ice time is still found.
    const Looked game("few_reads");
    const auto tally = game.Score();
    Expect(
        tally[0] > 0.98 * 2500 && tally[1] < 10,
        "Few reads: " + std::to_string(tally[0]) + " of 2500 s right, " + std::to_string(tally[1]) + " wrong");
  }
  {
    // Both teams list the same ten numbers: no colour model, every sighting at a half for each team.
    const Looked game("no_colour_labels");
    Expect(!game.decoded->paths->front.fitted(), "No colour model");
    const auto& presence = game.decoded->presence;
    bool same = true;
    for (size_t s = 0; s < 10; ++s)
      for (int64_t second = 0; second < presence.seconds; ++second)
        same = same && presence.On(s, second) == presence.On(s + 10, second);
    Expect(same, "A number both teams list is shown for both alike");
  }
  {
    // A game without detected play: decoder P runs, and shows skaters.
    const Looked game("no_play");
    const auto& presence = game.decoded->presence;
    Expect(
        presence.ran && std::count(presence.play.begin(), presence.play.end(), true) == 0 &&
            std::count(presence.on.begin(), presence.on.end(), true) > 1000,
        "Without play it runs and shows skaters");
  }
  {
    // Team B has four skaters in all: they are on all game.
    const Looked game("short_bench");
    for (const int number : {31, 32, 33, 34})
      Expect(
          Looked::Count(game.Shown('B', number)) == Looked::Count(game.play) && Looked::Count(game.play) == 150,
          "B " + std::to_string(number) + " is shown in every play second");
  }
  {
    // With the second reader in use, which reads nothing here: the same answer as with the stock reader alone.
    const Decoded& one = DecodedOf("one_reader");
    const Decoded& both = DecodedOf("both_readers");
    Expect(
        one.presence.posterior == both.presence.posterior && one.presence.on == both.presence.on &&
            !one.presence.on.empty(),
        "A second reader that reads nothing changes nothing");
  }
  {
    // An empty roster: nothing to run on.
    const Decoded& none = DecodedOf("empty_roster");
    Expect(!none.presence.ran && none.paths->skaters.empty(), "An empty roster: decoder P does not run");
  }
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_presence_test BASELINE.yaml\n";
    return 2;
  }
  const YAML::Node baseline_yaml = YAML::LoadFile(argv[1]);
  front_baseline = Take(ResolveSolverFrontSettings(baseline_yaml), "the baseline's front block");
  paths_baseline = Take(ResolveSolverPathsSettings(baseline_yaml), "the baseline's paths block");
  baseline = Take(ResolveSolverPresenceSettings(baseline_yaml), "the baseline's presence block");
  model = Take(LoadSolverModel(Take(ResolveSolverModelId(baseline_yaml), "the baseline's model")), "the model");
  TheActiveSeconds();
  TheSightings();
  TheMarks();
  ASkatersSightings();
  ASkatersLogOdds();
  ASkatersMultipliers();
  TheChain();
  TheChainOfATeam();
  WhereChangesFall();
  TheStretchShares();
  ThePrice();
  TheSync();
  TheMates();
  TheCleanUp();
  TheDecoder();
  WhatItCannotRunWith();
  TheMeasuredDecoder();
  TheCases();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_presence_test: all expectations hold\n";
  return 0;
}
