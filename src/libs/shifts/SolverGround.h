#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"

// The ground the shift solver's three decoders stand on: its conventions of rounding and of time, the roster
// as it takes one, the evidence as it reads it, and how it is stopped. docs/shift-detection.md, "The solver".
//
// The solver is a port of a program that was written and measured in Python with numpy. Where that program
// rounds, orders or breaks a tie, the port does the same, so that the two can be compared shift for shift;
// the functions here are those rules, each with its test.
namespace hm::shifts {

// ---- Stopping.

// Asked between pieces of work. True stops the solve, which then answers SolverStopped(). A function that
// is empty never stops it.
using SolverCancelled = std::function<bool()>;
absl::Status SolverStopped();

// ---- Rounding, and the first of equals.

// The nearest whole number, the even one of two that are equally near: 12.5 is 12, 13.5 is 14.
double RoundHalfEven(double value);
// The nearest number of that many decimals to the value as the double holds it, the even one of two that
// are equally near: what the measured program's reports are rounded with.
double RoundDecimals(double value, int digits);
// The index of the largest of `count` values, the first of several that are equally large. 0 for no value.
size_t FirstMaximum(const double* values, size_t count);

// ---- Numbers.

// A number the readers can be trusted on: two digits other than 10.
bool IsTwoDigitNumber(int number);
// A number the readers are weak on: one digit, or 10.
bool IsWeakNumber(int number);

// What a reader read on a look: one or two digits as it gave them, or nothing. Texts compare as their
// characters do, so 7 and 07 are two texts, and a roster's number is spelled without a leading zero.
class SolverText {
 public:
  constexpr SolverText() = default; // nothing
  // The text of one or two digits. nullopt for anything else; the empty text is SolverText().
  static std::optional<SolverText> Of(std::string_view digits);
  // A roster number as it is spelled, 0 to 99.
  static constexpr SolverText OfNumber(int number) {
    return SolverText(static_cast<int16_t>((number < 10 ? 100 : 200) + number));
  }

  constexpr bool empty() const {
    return code_ == 0;
  }
  constexpr int length() const {
    return code_ / 100;
  }
  // The text as a decimal number: 7 for 7 and for 07.
  constexpr int value() const {
    return code_ % 100;
  }
  // Two characters other than 10. 07 is two characters.
  constexpr bool two_digit() const {
    return length() == 2 && code_ != 210;
  }
  constexpr bool leading_zero() const {
    return length() == 2 && value() < 10;
  }
  std::string str() const;

  friend constexpr bool operator==(SolverText a, SolverText b) {
    return a.code_ == b.code_;
  }
  friend constexpr bool operator!=(SolverText a, SolverText b) {
    return a.code_ != b.code_;
  }

 private:
  constexpr explicit SolverText(int16_t code) : code_(code) {}
  int16_t code_ = 0; // the length times 100, plus the value
};

// ---- Time. All of the solver's times are seconds on the run's archive clock.

struct SolverSpan {
  double start = 0, end = 0;
};

// The detected play stretches, each from its faceoff to its whistle, in time order.
class SolverClock {
 public:
  SolverClock() = default;
  // The stretches are put in order of their starts here.
  explicit SolverClock(std::vector<SolverSpan> play);

  struct Place {
    int64_t stretch = -1; // the stretch `t` lies in or after; -1 before the first
    bool inside = false; // `t` lies in it, its whistle included
    friend bool operator==(const Place& a, const Place& b) {
      return a.stretch == b.stretch && a.inside == b.inside;
    }
  };
  // A time in a stoppage has the index of the stretch before it.
  Place Where(double t) const;
  // The seconds of detected play before `t`.
  double Played(double t) const;
  bool InPlay(double t) const {
    return Where(t).inside;
  }
  const std::vector<SolverSpan>& stretches() const {
    return play_;
  }

 private:
  std::vector<SolverSpan> play_;
  std::vector<double> before_; // the play before each stretch, and after the last
};

// The grid of whole seconds: second s is [s, s + 1). There is one more second than the last instant's
// time rounded up, and one where there is no instant.
int64_t SolverSeconds(const std::vector<double>& instant_t);
// The seconds an interval [start, end) covers: the first, and one past the last, cut to the grid. It
// covers second s when start <= s + 0.5 < end. The two are equal where it covers none.
std::pair<int64_t, int64_t> SecondsCovered(double start, double end, int64_t seconds);
// A mask over the grid that is true in every second one of the intervals covers.
std::vector<bool> SecondsMask(const std::vector<SolverSpan>& intervals, int64_t seconds);
// The seconds of play: second s is play when it lies from a stretch's rounded start up to its rounded end.
std::vector<bool> PlaySeconds(const std::vector<SolverSpan>& play, int64_t seconds);

// ---- The roster, as the solver takes it.

// A and B are names only: nothing says which sweater is which.
enum class SolverTeam { kA = 0, kB = 1 };
char SolverTeamName(SolverTeam team);

// A team's skaters and goalies by the numbers they wear, 0 to 99. A number named twice counts once, and a
// goalie's number is no skater's of the same team. A team may be empty.
struct SolverRosterTeam {
  std::vector<int> skaters, goalies;
};
struct SolverRoster {
  SolverRosterTeam a, b;
};

struct SolverIdentity {
  SolverTeam team = SolverTeam::kA;
  int number = 0;
  bool goalie = false;
  friend bool operator==(const SolverIdentity& x, const SolverIdentity& y) {
    return x.team == y.team && x.number == y.number && x.goalie == y.goalie;
  }
};
// Everybody the roster lists, in the solver's order: A's skaters, A's goalies, B's skaters, B's goalies,
// each as the roster orders them. InvalidArgument names a number that is not 0 to 99.
absl::StatusOr<std::vector<SolverIdentity>> SolverIdentities(const SolverRoster& roster);

// ---- The evidence, as the solver reads it.

// What one reader read in one band, a look each: nothing and a confidence of 0 where it has no row.
struct SolverBandReads {
  std::string reader, band;
  std::vector<SolverText> text;
  std::vector<double> confidence;
};

struct SolverBox {
  double left = 0, top = 0, width = 0, height = 0;
};

// One run's evidence in the arrays the decoders walk. Built once from what ReadEvidence returns; it holds
// no reference to that.
struct SolverEvidence {
  // The instants' times, ascending.
  std::vector<double> instant_t;
  // The looks, by instant and then as telemetry orders them: each look's instant, its time (the
  // instant's), its tracker id, whether its box lies in the picture, and its 69 colour numbers.
  std::vector<int64_t> look_instant;
  std::vector<double> look_t;
  std::vector<uint64_t> look_track;
  std::vector<bool> look_in_source;
  std::vector<float> look_colour;
  // The reads, by reader and band. A read the scan marked as meeting something the run drew into its own
  // picture is not among them.
  std::vector<SolverBandReads> reads;
  // The readers and the bands the evidence knows: those its meta rows declare and those a read names.
  std::vector<std::string> readers, bands;
  // The ten-a-second tracks, by sample.
  std::vector<int64_t> track_sample;
  std::vector<double> track_t;
  std::vector<uint64_t> track_id;
  std::vector<SolverBox> track_box;
  // Play and periods, in time order.
  std::vector<SolverSpan> play, periods;
  SolverClock clock;

  size_t instants() const {
    return instant_t.size();
  }
  size_t looks() const {
    return look_instant.size();
  }
  size_t tracks() const {
    return track_sample.size();
  }
  // The reads of that reader in that band; nullptr where the evidence has none.
  const SolverBandReads* Reads(std::string_view reader, std::string_view band) const;
};
// InvalidArgument names what the tables rule out: an instant out of its number or before the one before
// it, a look out of order or of no instant, a read of no look, a second read of one look by one reader in
// one band, a text that is not one or two digits, a row of the tracks before the one before it.
absl::StatusOr<SolverEvidence> MakeSolverEvidence(const Evidence& evidence);

} // namespace hm::shifts
