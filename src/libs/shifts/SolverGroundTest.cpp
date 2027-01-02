// Holds the ground the shift solver stands on to its own description: how it rounds, what the first of
// equals is, which seconds an interval covers, where a time lies in the play, who a roster lists and in
// which order, and what it takes of an evidence file's tables. Every number here is made up.
#include "hstream/src/libs/shifts/SolverGround.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace hm::shifts;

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
// A refusal is held to its code and to every word of its message.
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() == code && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}
bool Negative(double value) {
  return std::signbit(value);
}

void TheRounding() {
  // Halves go to the even neighbour, both ways from zero.
  const std::pair<double, double> halves[] = {
      {12.5, 12}, {13.5, 14}, {0.5, 0}, {1.5, 2}, {2.5, 2}, {3.5, 4}, {-0.5, 0}, {-1.5, -2}, {-2.5, -2}, {-3.5, -4}};
  for (const auto& [value, rounded] : halves)
    Expect(RoundHalfEven(value) == rounded, "The half " + std::to_string(value) + " goes to the even neighbour");
  Expect(Negative(RoundHalfEven(-0.5)) || RoundHalfEven(-0.5) == 0, "Half below zero is zero");
  // Anything else goes to the nearer one.
  const std::pair<double, double> others[] = {
      {12.4999, 12},
      {12.5001, 13},
      {13.4999, 13},
      {13.5001, 14},
      {7, 7},
      {-7, -7},
      {-1.4999, -1},
      {-1.5001, -2},
      {0.2, 0},
      {0.8, 1},
      {-0.2, 0},
      {-0.8, -1},
      {4.995004995004995, 5}};
  for (const auto& [value, rounded] : others)
    Expect(RoundHalfEven(value) == rounded, "The number " + std::to_string(value) + " goes to the nearer whole one");
  // A number too large to have a fraction is itself.
  Expect(RoundHalfEven(9007199254740993.0) == 9007199254740993.0, "A number without a fraction is itself");
  Expect(RoundHalfEven(1e300) == 1e300, "A huge number is itself");

  // To a number of decimals: the double's own value decides, and a true half goes to the even digit.
  Expect(RoundDecimals(2.675, 2) == 2.67, "2.675 is a little under its name: 2.67");
  Expect(RoundDecimals(0.125, 2) == 0.12, "0.125 is a true half: the even digit, 0.12");
  Expect(RoundDecimals(0.375, 2) == 0.38, "0.375 is a true half: the even digit, 0.38");
  Expect(RoundDecimals(0.95425, 4) == 0.9543, "0.95425 is a little over its name: 0.9543");
  Expect(RoundDecimals(0.99834, 4) == 0.9983, "0.99834 to four decimals");
  Expect(RoundDecimals(0.99835001, 4) == 0.9984, "0.99835001 to four decimals");
  Expect(RoundDecimals(21.849999, 1) == 21.8, "21.849999 to one decimal");
  Expect(RoundDecimals(21.85001, 1) == 21.9, "21.85001 to one decimal");
  Expect(RoundDecimals(-8.04, 1) == -8.0, "-8.04 to one decimal");
  Expect(RoundDecimals(0.25, 1) == 0.2, "0.25 is a true half: 0.2");
  Expect(RoundDecimals(0.75, 1) == 0.8, "0.75 is a true half: 0.8");
  Expect(RoundDecimals(-0.04, 1) == 0.0 && Negative(RoundDecimals(-0.04, 1)), "A little under zero stays under zero");
  Expect(RoundDecimals(3.0, 2) == 3.0, "A whole number is itself");
  Expect(RoundDecimals(1234.5678, 0) == 1235.0, "No decimals at all");
  Expect(std::isnan(RoundDecimals(std::numeric_limits<double>::quiet_NaN(), 2)), "No number stays none");
  Expect(
      RoundDecimals(std::numeric_limits<double>::infinity(), 2) == std::numeric_limits<double>::infinity(),
      "Infinity stays");
  Expect(
      RoundDecimals(-std::numeric_limits<double>::infinity(), 2) == -std::numeric_limits<double>::infinity(),
      "And so does the other one");
  Expect(RoundDecimals(1e300, 2) == 1e300, "A huge number is itself to any decimals");
  Expect(RoundDecimals(1.5, 600) == 1.5, "More decimals than a number can be written with: the number itself");
  // A double is written whole with 17 decimals: at 17 and more it is itself, at 16 it is rounded.
  const double whole = 0.12345678901234568;
  Expect(
      RoundDecimals(whole, 17) == whole && RoundDecimals(whole, 30) == whole,
      "At 17 decimals and at 30 a number of 17 is itself");
  Expect(
      RoundDecimals(whole, 16) == 0.1234567890123457 && RoundDecimals(whole, 16) != whole,
      "At 16 decimals it is rounded in its last");

  // The first of equals.
  const double values[] = {1.0, 5.0, 3.0, 5.0, 5.0};
  Expect(FirstMaximum(values, 5) == 1, "The first of three largest");
  Expect(FirstMaximum(values, 1) == 0, "One value is the largest");
  Expect(FirstMaximum(values + 2, 3) == 1, "The first of two largest, after a smaller one");
  Expect(FirstMaximum(values, 0) == 0, "No value: the first place");
  const double falling[] = {9.0, 8.0, 7.0};
  Expect(FirstMaximum(falling, 3) == 0, "The first value where it is the largest");
  const double rising[] = {7.0, 8.0, 9.0};
  Expect(FirstMaximum(rising, 3) == 2, "The last value where it is the largest");
  const double equal[] = {4.0, 4.0, 4.0};
  Expect(FirstMaximum(equal, 3) == 0, "All equal: the first");
}

void TheNumbers() {
  for (int number = -1; number <= 100; ++number) {
    Expect(
        IsTwoDigitNumber(number) == (number >= 11 && number <= 99),
        "Two digits other than 10: " + std::to_string(number));
    Expect(IsWeakNumber(number) == (number >= 0 && number <= 10), "One digit, or 10: " + std::to_string(number));
  }
  // A text keeps its characters.
  const auto seven = SolverText::Of("7"), oh_seven = SolverText::Of("07");
  Expect(seven && oh_seven && *seven != *oh_seven, "7 and 07 are two texts");
  Expect(*seven == SolverText::OfNumber(7), "7 is how a roster spells seven");
  Expect(*oh_seven != SolverText::OfNumber(7), "07 is not");
  Expect(seven->value() == 7 && oh_seven->value() == 7, "Both are worth seven");
  Expect(seven->length() == 1 && oh_seven->length() == 2, "One character, two characters");
  Expect(seven->str() == "7" && oh_seven->str() == "07", "Each is written as it was read");
  Expect(!seven->empty() && !oh_seven->empty(), "Neither is nothing");
  const auto ten = SolverText::Of("10"), seventeen = SolverText::Of("17"), zero = SolverText::Of("0"),
             zeros = SolverText::Of("00"), ninety_nine = SolverText::Of("99"), eleven = SolverText::Of("11");
  Expect(ten && ten->length() == 2 && ten->value() == 10 && ten->str() == "10", "10 is two characters");
  Expect(*ten == SolverText::OfNumber(10), "10 as a roster spells it");
  Expect(seventeen && *seventeen == SolverText::OfNumber(17), "17");
  Expect(seventeen->str() == "17" && seventeen->value() == 17 && seventeen->length() == 2, "17 as written");
  Expect(eleven && eleven->str() == "11" && eleven->value() == 11, "11");
  Expect(ninety_nine && *ninety_nine == SolverText::OfNumber(99) && ninety_nine->value() == 99, "99");
  Expect(ninety_nine->str() == "99", "99 as written");
  Expect(zero && *zero == SolverText::OfNumber(0) && zero->str() == "0" && zero->length() == 1, "0 is a number");
  Expect(zero->value() == 0 && !zero->empty(), "0 is one character and not nothing");
  Expect(
      zeros && *zeros != *zero && zeros->length() == 2 && zeros->value() == 0 && zeros->str() == "00",
      "00 is another text");
  Expect(SolverText::OfNumber(9).str() == "9" && SolverText::OfNumber(9).length() == 1, "9 is one character");
  Expect(SolverText::OfNumber(10).length() == 2, "10 is two");
  // Nothing, and what is no text.
  const auto nothing = SolverText::Of("");
  Expect(nothing && nothing->empty() && *nothing == SolverText() && nothing->str().empty(), "Nothing is a text");
  Expect(nothing->length() == 0 && nothing->value() == 0, "Nothing has no character, and the value 0");
  Expect(SolverText().empty(), "A text made of nothing is nothing");
  for (const char* text : {"123", "1a", "a", "a1", " 7", "7 ", "-1", "1.", "/", ":", "0x"})
    Expect(!SolverText::Of(text), std::string("No text of one or two digits: ") + text);
  Expect(SolverText::Of("9") && SolverText::Of("0"), "The first and the last digit are digits");
}

void TheClock() {
  // Three stretches, given out of order.
  const SolverClock clock({{100, 150}, {10, 60}, {200, 230}});
  Expect(
      clock.stretches().size() == 3 && clock.stretches()[0].start == 10 && clock.stretches()[1].start == 100 &&
          clock.stretches()[2].start == 200,
      "The stretches stand in time order");
  using Place = SolverClock::Place;
  Expect(clock.Where(5) == Place{-1, false}, "Before the first faceoff: no stretch");
  Expect(clock.Where(10) == Place{0, true}, "A faceoff's own time is in its stretch");
  Expect(clock.Where(9.999) == Place{-1, false}, "Just before it is not");
  Expect(clock.Where(35) == Place{0, true}, "In the first stretch");
  Expect(clock.Where(60) == Place{0, true}, "A whistle's own time is in its stretch");
  Expect(clock.Where(60.001) == Place{0, false}, "Just after it: the stoppage, with the stretch before it");
  Expect(clock.Where(99.999) == Place{0, false}, "The stoppage lasts up to the next faceoff");
  Expect(clock.Where(100) == Place{1, true}, "The second stretch");
  Expect(clock.Where(175) == Place{1, false}, "The second stoppage");
  Expect(clock.Where(230) == Place{2, true}, "The last whistle");
  Expect(clock.Where(1000) == Place{2, false}, "After the last whistle: the last stretch's stoppage");
  Expect(
      clock.InPlay(35) && !clock.InPlay(75) && !clock.InPlay(5) && clock.InPlay(60) && clock.InPlay(200),
      "In play is inside a stretch");
  Expect(clock.Played(5) == 0, "No play before the first faceoff");
  Expect(clock.Played(10) == 0, "None at the faceoff");
  Expect(clock.Played(35) == 25, "25 s into the first stretch");
  Expect(clock.Played(60) == 50, "The whole first stretch at its whistle");
  Expect(clock.Played(80) == 50, "No more in the stoppage");
  Expect(clock.Played(100) == 50, "Nor at the next faceoff");
  Expect(clock.Played(120) == 70, "20 s into the second stretch");
  Expect(clock.Played(175) == 100, "Two stretches");
  Expect(clock.Played(215) == 115, "15 s into the third");
  Expect(clock.Played(1000) == 130, "All of it");
  // Two stretches that begin together: the one that ends first stands first, whichever was given first.
  const SolverClock twins({{10, 30}, {10, 20}});
  Expect(twins.stretches()[0].end == 20 && twins.stretches()[1].end == 30, "Equal starts: by the end");
  Expect(twins.Where(10) == Place{1, true}, "The later of two that have begun");
  const SolverClock in_order({{10, 20}, {10, 30}});
  Expect(in_order.stretches()[0].end == 20 && in_order.stretches()[1].end == 30, "Equal starts, given in order");
  // The start goes before the end: a stretch that begins later stands later, though it ends earlier.
  const SolverClock nested({{20, 30}, {10, 60}, {15, 40}});
  Expect(
      nested.stretches()[0].start == 10 && nested.stretches()[1].start == 15 && nested.stretches()[2].start == 20,
      "By the start first, whatever the ends");
  // No play at all.
  const SolverClock none;
  Expect(
      none.Where(5) == Place{-1, false} && none.Played(5) == 0 && !none.InPlay(5) && none.stretches().empty(),
      "A game without play has no stretch and no play");
  const SolverClock made_of_none{std::vector<SolverSpan>()};
  Expect(made_of_none.Played(77) == 0, "The same when it is made of no stretch");
}

void TheSeconds() {
  Expect(SolverSeconds({}) == 1, "No instant: one second");
  Expect(SolverSeconds({0.0}) == 1, "An instant at zero: one second");
  Expect(SolverSeconds({0.25, 99.25}) == 101, "The last instant's time rounded up, and one");
  Expect(SolverSeconds({0.25, 99.0}) == 100, "A whole second is itself, and one");
  Expect(SolverSeconds({0.25, 99.0001}) == 101, "A little over rounds up");
  Expect(SolverSeconds({500.5, 3.0}) == 4, "The last instant counts, not the latest");

  using Pair = std::pair<int64_t, int64_t>;
  // An interval covers second s when start <= s + 0.5 < end.
  Expect(SecondsCovered(10.5, 12.5, 100) == Pair{10, 12}, "From half past ten to half past twelve: 10 and 11");
  Expect(SecondsCovered(10.4, 12.6, 100) == Pair{10, 13}, "A little wider: 10, 11 and 12");
  Expect(SecondsCovered(10.6, 12.4, 100) == Pair{11, 12}, "A little narrower: 11 alone");
  Expect(SecondsCovered(10.5, 11.5, 100) == Pair{10, 11}, "One second exactly: the start's half counts, the end's not");
  Expect(SecondsCovered(10.6, 11.4, 100) == Pair{0, 0}, "No middle of a second inside: none");
  Expect(SecondsCovered(10.5, 10.5, 100) == Pair{0, 0}, "An empty interval: none");
  Expect(SecondsCovered(12.5, 10.5, 100) == Pair{0, 0}, "A backward interval: none");
  Expect(SecondsCovered(-3.0, 2.5, 100) == Pair{0, 2}, "Cut at the grid's start");
  Expect(SecondsCovered(98.2, 250.0, 100) == Pair{98, 100}, "Cut at the grid's end");
  Expect(SecondsCovered(-5.0, -1.0, 100) == Pair{0, 0}, "Before the grid: none");
  Expect(SecondsCovered(100.5, 120.0, 100) == Pair{0, 0}, "After the grid: none");
  Expect(SecondsCovered(99.5, 120.0, 100) == Pair{99, 100}, "The grid's last second");
  Expect(SecondsCovered(0.0, 0.6, 100) == Pair{0, 1}, "The grid's first second");
  Expect(SecondsCovered(-0.5, 0.5, 100) == Pair{0, 0}, "Up to the first second's middle: none");
  Expect(SecondsCovered(1.0, 5.0, 0) == Pair{0, 0}, "A grid of no second covers none");

  const auto mask = SecondsMask({{10.5, 12.5}, {12.4, 13.6}, {50.0, 49.0}, {97.7, 200.0}}, 100);
  Expect(mask.size() == 100, "A mask has one entry a second");
  for (size_t s = 0; s < mask.size(); ++s)
    Expect(mask[s] == ((s >= 10 && s <= 13) || s >= 98), "Second " + std::to_string(s) + " of three intervals");
  Expect(SecondsMask({}, 7) == std::vector<bool>(7, false), "No interval: nothing is covered");
  Expect(SecondsMask({{0, 10}}, 0).empty(), "A grid of no second has no mask");
  Expect(SecondsMask({{0, 10}}, -3).empty(), "Nor has a grid of fewer");

  // Play: from a stretch's rounded start up to its rounded end, halves to the even second.
  const auto play = PlaySeconds({{12.5, 14.5}, {20.4, 22.6}, {30.5, 31.5}, {97.0, 300.0}, {-4.0, 1.4}}, 100);
  Expect(play.size() == 100, "Play has one entry a second");
  for (size_t s = 0; s < play.size(); ++s)
    Expect(
        play[s] == (s == 0 || s == 12 || s == 13 || s == 20 || s == 21 || s == 22 || s == 30 || s == 31 || s >= 97),
        "Second " + std::to_string(s) + " of five stretches");
  Expect(PlaySeconds({{5.2, 5.4}}, 10) == std::vector<bool>(10, false), "A stretch inside one rounding: no second");
  Expect(PlaySeconds({{8.0, 3.0}}, 10) == std::vector<bool>(10, false), "A backward stretch: no second");
  Expect(PlaySeconds({{1, 2}}, 0).empty() && PlaySeconds({{1, 2}}, -1).empty(), "No grid, no play");
}

void TheRoster() {
  SolverRoster roster;
  roster.a.skaters = {17, 4, 17, 30, 9, 4};
  roster.a.goalies = {30, 1, 30};
  roster.b.skaters = {8, 17};
  roster.b.goalies = {35};
  const auto identities = Take(SolverIdentities(roster), "a roster");
  const std::vector<SolverIdentity> expected = {
      {SolverTeam::kA, 17, false},
      {SolverTeam::kA, 4, false},
      {SolverTeam::kA, 9, false},
      {SolverTeam::kA, 30, true},
      {SolverTeam::kA, 1, true},
      {SolverTeam::kB, 8, false},
      {SolverTeam::kB, 17, false},
      {SolverTeam::kB, 35, true}};
  Expect(
      identities == expected,
      "A's skaters, A's goalies, B's skaters, B's goalies; a number once; a goalie's number is no skater's");
  Expect(Take(SolverIdentities(SolverRoster()), "an empty roster").empty(), "An empty roster lists nobody");
  SolverRoster only_b;
  only_b.b.skaters = {0, 99};
  const auto of_b = Take(SolverIdentities(only_b), "team B alone");
  Expect(
      of_b.size() == 2 && of_b[0] == SolverIdentity{SolverTeam::kB, 0, false} &&
          of_b[1] == SolverIdentity{SolverTeam::kB, 99, false},
      "0 and 99 are numbers, and a team may be empty");
  // A goalie's number on the other team is that team's skater all the same.
  SolverRoster across;
  across.a.goalies = {30};
  across.b.skaters = {30};
  const auto both = Take(SolverIdentities(across), "a number on both teams");
  Expect(both.size() == 2 && both[0].goalie && !both[1].goalie, "A's goalie 30 and B's skater 30");

  const auto refused = [](SolverRoster wrong, const std::string& words) {
    Expect(Refuses(SolverIdentities(wrong).status(), absl::StatusCode::kInvalidArgument, words), words);
  };
  SolverRoster wrong;
  wrong.a.skaters = {17, 100};
  refused(wrong, "The roster's team A lists 100: a number worn is 0 to 99");
  wrong = SolverRoster();
  wrong.a.goalies = {-1};
  refused(wrong, "The roster's team A lists -1: a number worn is 0 to 99");
  wrong = SolverRoster();
  wrong.b.skaters = {7, 1000, 8};
  refused(wrong, "The roster's team B lists 1000: a number worn is 0 to 99");
  wrong = SolverRoster();
  wrong.b.goalies = {31, 255};
  refused(wrong, "The roster's team B lists 255: a number worn is 0 to 99");
  Expect(SolverTeamName(SolverTeam::kA) == 'A' && SolverTeamName(SolverTeam::kB) == 'B', "The teams' names");
  Expect(
      Refuses(SolverStopped(), absl::StatusCode::kCancelled, "The solve was stopped"), "What a stopped solve answers");
}

// The colour number at a place of one of Small()'s looks: the look's hundred, and the place. No two places
// of the four looks hold one value.
float SmallColour(size_t look, size_t place) {
  return static_cast<float>(100 * (look + 1) + place);
}

// A small evidence: three instants, four looks, reads by two readers in two bands, six rows of tracks.
Evidence Small() {
  Evidence evidence;
  evidence.meta = {{"reader.stock", "x"}, {"band.band", "x"}, {"run.id", "x"}, {"reader.", "x"}, {"band.", "x"}};
  const int64_t times[] = {250000000, 750000000, 1250000000};
  for (int64_t k = 0; k < 3; ++k) {
    EvidenceInstant instant;
    instant.k = k;
    instant.pts_ns = times[k];
    evidence.instants.push_back(instant);
  }
  const auto look = [&](int64_t k, int64_t ordinal, uint64_t track, bool in_source) {
    EvidenceLook made;
    made.k = k;
    made.ordinal = ordinal;
    made.track_id = track;
    made.in_source = in_source;
    for (size_t place = 0; place < made.colour.size(); ++place)
      made.colour[place] = SmallColour(evidence.looks.size(), place);
    evidence.looks.push_back(made);
  };
  look(0, 0, 7, true);
  look(0, 3, 0xFFFFFFFFFFFFFFF0ull, false);
  look(2, 1, 7, true);
  look(2, 2, 9, true);
  const auto read = [&](int64_t k,
                        int64_t ordinal,
                        const char* reader,
                        const char* band,
                        const char* text,
                        double confidence,
                        bool overlay = false) {
    EvidenceRead made;
    made.k = k;
    made.ordinal = ordinal;
    made.reader = reader;
    made.band = band;
    made.text = text;
    made.confidence = confidence;
    made.overlay = overlay;
    evidence.reads.push_back(made);
  };
  read(0, 0, "stock", "band", "17", 0.9);
  read(0, 0, "stock", "torso", "7", 0.4);
  read(0, 3, "stock", "band", "", 0.0);
  read(2, 1, "stock", "band", "07", 0.7);
  read(2, 2, "stock", "band", "44", 0.99, true);
  read(2, 2, "pinned", "band", "4", 0.8);
  const auto track = [&](int64_t sample, int64_t ordinal, int64_t pts_ns, uint64_t id, double left) {
    EvidenceTrack row;
    row.sample_id = sample;
    row.ordinal = ordinal;
    row.pts_ns = pts_ns;
    row.track_id = id;
    row.left = left;
    row.top = left + 1;
    row.width = 60;
    row.height = 150;
    evidence.tracks10.push_back(row);
  };
  track(1, 0, 0, 7, 100);
  track(1, 1, 0, 9, 200);
  track(7, 0, 100100000, 7, 110);
  track(7, 1, 100100000, 9, 210);
  track(13, 0, 200200000, 9, 220);
  track(13, 1, 200200000, 7, 120);
  evidence.play = {{50000000000, 60010000000}, {7010000000, 12340000000}};
  evidence.periods = {{2, 50000000000, 60010000000}, {1, 7010000000, 12340000000}};
  return evidence;
}

void TheEvidence() {
  const SolverEvidence view = Take(MakeSolverEvidence(Small()), "a small evidence");
  Expect(view.instants() == 3 && view.looks() == 4 && view.tracks() == 6, "Three instants, four looks, six rows");
  Expect(view.instant_t == std::vector<double>({0.25, 0.75, 1.25}), "Times are seconds");
  Expect(view.look_instant == std::vector<int64_t>({0, 0, 2, 2}), "Each look's instant");
  Expect(view.look_t == std::vector<double>({0.25, 0.25, 1.25, 1.25}), "A look's time is its instant's");
  Expect(view.look_track == std::vector<uint64_t>({7, 0xFFFFFFFFFFFFFFF0ull, 7, 9}), "A tracker id keeps its 64 bits");
  Expect(view.look_in_source == std::vector<bool>({true, false, true, true}), "Inside the picture or not");
  Expect(view.look_colour.size() == 4 * kEvidenceColourValues, "69 colour numbers a look");
  // Every one of the 276 at its own place: the look's, and the place among the look's 69.
  size_t misplaced = 0;
  for (size_t at = 0; at < view.look_colour.size(); ++at)
    misplaced += view.look_colour[at] == SmallColour(at / kEvidenceColourValues, at % kEvidenceColourValues) ? 0 : 1;
  Expect(
      misplaced == 0,
      "Each of a look's 69 colour numbers stands at its place, look after look: " + std::to_string(misplaced) +
          " do not");

  // The reads, by reader and band; nothing where a look has no row; a read on something the run drew is left out.
  Expect(view.reads.size() == 3, "Three pairs of reader and band have rows");
  const SolverBandReads* band = view.Reads("stock", "band");
  const SolverBandReads* torso = view.Reads("stock", "torso");
  const SolverBandReads* pinned = view.Reads("pinned", "band");
  Expect(band && torso && pinned, "Each pair is found by its names");
  Expect(
      !view.Reads("stock", "legs") && !view.Reads("other", "band") && !view.Reads("pinned", "torso") &&
          !view.Reads("band", "stock"),
      "A pair without a row is not there");
  if (band && torso && pinned) {
    Expect(
        band->reader == "stock" && band->band == "band" && torso->band == "torso" && pinned->reader == "pinned",
        "A column knows its reader and its band");
    Expect(band->text.size() == 4 && band->confidence.size() == 4, "A column has an entry a look");
    Expect(band->text[0] == SolverText::OfNumber(17) && band->confidence[0] == 0.9, "The band's 17");
    Expect(band->text[1].empty() && band->confidence[1] == 0.0, "A row of no text");
    Expect(band->text[2].str() == "07" && band->confidence[2] == 0.7, "07 keeps its zero");
    Expect(band->text[3].empty() && band->confidence[3] == 0.0, "A read on what the run drew itself is withheld");
    Expect(torso->text[0] == SolverText::OfNumber(7) && torso->confidence[0] == 0.4, "The torso's 7");
    Expect(torso->text[1].empty() && torso->text[2].empty() && torso->text[3].empty(), "No torso row: nothing");
    Expect(torso->confidence[1] == 0.0 && torso->confidence[3] == 0.0, "And no confidence");
    Expect(pinned->text[3] == SolverText::OfNumber(4) && pinned->confidence[3] == 0.8, "The second reader's 4");
    Expect(pinned->text[0].empty() && pinned->confidence[0] == 0.0, "Which read nothing else");
  }
  Expect(view.readers == std::vector<std::string>({"pinned", "stock"}), "The readers the evidence knows");
  Expect(view.bands == std::vector<std::string>({"band", "torso"}), "The bands the evidence knows");

  Expect(view.track_sample == std::vector<int64_t>({1, 1, 7, 7, 13, 13}), "The tracks' samples");
  Expect(view.track_t == std::vector<double>({0.0, 0.0, 0.1001, 0.1001, 0.2002, 0.2002}), "Their times");
  Expect(view.track_id == std::vector<uint64_t>({7, 9, 7, 9, 9, 7}), "Their ids, in the file's order");
  Expect(
      view.track_box[5].left == 120 && view.track_box[5].top == 121 && view.track_box[5].width == 60 &&
          view.track_box[5].height == 150 && view.track_box[1].left == 200,
      "Their boxes");
  // Play and periods come out in time order, whatever the order they were given in.
  Expect(
      view.play.size() == 2 && view.play[0].start == 7.01 && view.play[0].end == 12.34 && view.play[1].start == 50.0 &&
          view.play[1].end == 60.01,
      "Play in time order, in seconds");
  Expect(
      view.periods.size() == 2 && view.periods[0].start == 7.01 && view.periods[1].end == 60.01,
      "Periods in time order");
  Expect(
      view.clock.InPlay(10.0) && !view.clock.InPlay(20.0) && view.clock.Where(55.0).stretch == 1,
      "The clock is of the play");

  // Declared in the meta rows alone.
  Evidence declared = Small();
  declared.reads.clear();
  declared.meta["reader.pinned"] = "x";
  declared.meta["band.torso"] = "x";
  declared.meta["band.legs"] = "x";
  const SolverEvidence quiet = Take(MakeSolverEvidence(declared), "an evidence without reads");
  Expect(
      quiet.reads.empty() && quiet.readers == std::vector<std::string>({"pinned", "stock"}) &&
          quiet.bands == std::vector<std::string>({"band", "legs", "torso"}),
      "A reader and a band that the meta rows declare are known without a read");
  // Nothing at all.
  const SolverEvidence empty = Take(MakeSolverEvidence(Evidence()), "an empty evidence");
  Expect(
      empty.instants() == 0 && empty.looks() == 0 && empty.tracks() == 0 && empty.reads.empty() &&
          empty.readers.empty() && empty.bands.empty() && empty.play.empty() && empty.periods.empty(),
      "An empty evidence is an empty view");
  // Two instants at one time are in order; an instant without a look is passed over.
  Evidence same = Small();
  same.instants[1].pts_ns = same.instants[0].pts_ns;
  Expect(MakeSolverEvidence(same).ok(), "Two instants of one time are in order");

  const auto refused = [](const Evidence& wrong, const std::string& words) {
    Expect(Refuses(MakeSolverEvidence(wrong).status(), absl::StatusCode::kInvalidArgument, words), words);
  };
  Evidence wrong = Small();
  wrong.instants[1].k = 2;
  refused(wrong, "Instant 1 of the evidence is numbered 2");
  wrong = Small();
  wrong.instants[0].k = 1;
  refused(wrong, "Instant 0 of the evidence is numbered 1");
  wrong = Small();
  wrong.instants[2].pts_ns = 700000000;
  refused(wrong, "Instant 2 of the evidence lies before instant 1");
  wrong = Small();
  wrong.instants[1].pts_ns = 249999999;
  refused(wrong, "Instant 1 of the evidence lies before instant 0");
  wrong = Small();
  wrong.looks[3].k = 3;
  refused(wrong, "Look 3 of the evidence is of no instant");
  wrong = Small();
  wrong.looks[0].k = -1;
  refused(wrong, "Look 0 of the evidence is of no instant");
  wrong = Small();
  wrong.looks[1].ordinal = 0;
  refused(wrong, "Look 1 of the evidence is out of order");
  wrong = Small();
  wrong.looks[2].k = 0;
  wrong.looks[2].ordinal = 3;
  refused(wrong, "Look 2 of the evidence is out of order");
  wrong = Small();
  wrong.looks[2].k = 0;
  wrong.looks[2].ordinal = 2;
  refused(wrong, "Look 2 of the evidence is out of order");
  wrong = Small();
  wrong.looks[1].k = 2;
  wrong.looks[1].ordinal = 0;
  wrong.looks[2].k = 1;
  refused(wrong, "Look 2 of the evidence is out of order");
  wrong = Small();
  wrong.reads[1].ordinal = 1;
  refused(wrong, "Read 1 of the evidence is of no look");
  wrong = Small();
  wrong.reads[3].k = 1;
  refused(wrong, "Read 3 of the evidence is of no look");
  wrong = Small();
  wrong.reads[0].k = 3;
  refused(wrong, "Read 0 of the evidence is of no look");
  wrong = Small();
  wrong.reads[0].k = 1000000000;
  refused(wrong, "Read 0 of the evidence is of no look");
  // The first instant without a look: a read of it is of no look, and the looks of the next are found.
  Evidence late = Small();
  late.looks.erase(late.looks.begin(), late.looks.begin() + 2);
  late.reads.erase(late.reads.begin(), late.reads.begin() + 3);
  Expect(MakeSolverEvidence(late).ok(), "An evidence whose first instant has no look");
  late.reads[0].k = 0;
  refused(late, "Read 0 of the evidence is of no look");
  wrong = Small();
  wrong.reads[0].k = -1;
  refused(wrong, "Read 0 of the evidence is of no look");
  wrong = Small();
  wrong.reads[5].ordinal = 9;
  refused(wrong, "Read 5 of the evidence is of no look");
  wrong = Small();
  wrong.reads[4].text = "123";
  refused(wrong, "Read 4 of the evidence: its text is not one or two digits");
  wrong = Small();
  wrong.reads[0].text = "1x";
  refused(wrong, "Read 0 of the evidence: its text is not one or two digits");
  wrong = Small();
  wrong.reads[2].band = "torso";
  wrong.reads[2].ordinal = 0;
  refused(wrong, "Read 2 of the evidence is a second read of one look by one reader in one band");
  wrong = Small();
  wrong.reads[5].reader = "stock";
  refused(wrong, "Read 5 of the evidence is a second read of one look by one reader in one band");
  wrong = Small();
  wrong.tracks10[4].sample_id = 6;
  refused(wrong, "Row 4 of the ten-a-second tracks is of a sample before row 3's");
  wrong = Small();
  wrong.tracks10[1].sample_id = 0;
  refused(wrong, "Row 1 of the ten-a-second tracks is of a sample before row 0's");
  // No row's time lies before the time of the row before it: not inside one sample, by a nanosecond, and
  // not from one sample to the next.
  wrong = Small();
  wrong.tracks10[3].pts_ns = 100099999;
  refused(wrong, "Row 3 of the ten-a-second tracks lies before row 2");
  wrong = Small();
  wrong.tracks10[4].pts_ns = 0;
  wrong.tracks10[5].pts_ns = 0;
  refused(wrong, "Row 4 of the ten-a-second tracks lies before row 3");
}

} // namespace

int main() {
  TheRounding();
  TheNumbers();
  TheClock();
  TheSeconds();
  TheRoster();
  TheEvidence();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_ground_test: all expectations hold\n";
  return 0;
}
