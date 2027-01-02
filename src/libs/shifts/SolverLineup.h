#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverFront.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// Decoder L of the shift solver, "lineup": which five skaters of a team are on the ice. A state is a set of
// five of the team's skaters, and the decoder finds the best sequence of sets through the game, among all
// sets of five. Inside a play stretch the set changes by one player leaving and one entering, on the fly;
// once in each stoppage, shortly after the whistle, it may change freely. What speaks for a set is the
// numbers read: a read of a player's number in his team's colour while he is in the set, and his silence
// against him. What a change costs comes from how long each player has been on or has rested. It decodes
// three times, each time with read rates measured on the decode before, and from the second time on two
// players who were decoded on together count for each other. It always shows five, so it places a player
// whose number is never read by who else is on, and it is wrong by one during a penalty.
// docs/shift-detection.md, "The solver".
namespace hm::shifts {

// ---- Steps: the grid of time the decoder walks.

// What may change the set before a step.
enum class SolverLineupChange {
  kNone, // nothing: the first step of a period and of a play stretch, and most steps of a stoppage
  kFly, // one swap on the fly: every other step of a play stretch
  kFree, // the free change of a stoppage: at most one step of each
};

struct SolverLineupStep {
  // A step of a play stretch; of a stoppage otherwise.
  bool play = false;
  SolverLineupChange before = SolverLineupChange::kNone;
  // The first step of a period.
  bool first = false;
  // Its instants, from the first up to but not including the second.
  int64_t i0 = 0, i1 = 0;
  // Its span in seconds: from its first instant's time (a segment's first step: from the segment's start)
  // to the next step's start (a segment's last: to the segment's end).
  double t0 = 0, t1 = 0;
  // A step of a stoppage: the seconds from its start to the faceoff. 0 in play.
  double to_faceoff = 0;
};
// The steps, a period after the other and in time order inside a period: where two periods overlap, the
// later one's steps come after all of the earlier one's. A period's play stretches are those that start in
// it; the period is a stoppage from `pre_period_s` before its first faceoff, then play and stoppage in turn
// up to its last whistle. Each of these segments' instants (those from its start up to but not including
// its end) are cut, in order, into steps of as many instants as the game has in `step_seconds`, at least
// one; the last may be shorter. A stoppage's free change stands before the first of its steps whose first
// instant lies `stop_change_after_s` or more after the stoppage's start, or before its last step where none
// lies that late; where that step is the period's first, nothing stands before it and the stoppage has no
// free change. A period without a play stretch and a segment without an instant have no step.
std::vector<SolverLineupStep> LineupSteps(const SolverEvidence& evidence, const SolverLineupSettings& settings);

// ---- A sum.

// The sum of a row of values, added in the order the measured program's array library adds a row: fewer
// than eight values one after the other; up to 128 as eight interleaved partial sums that are then added in
// pairs, the values past the last whole eight one after the other; more than 128 as the sum of two halves,
// the first a whole number of eights. Which of two sets is the better can hang on a sum's last place, so
// what that program's library adds as a row the decoder adds this way. One sum that is a row here is not
// always one there: what a step's reads of a channel say for a set. The program holds those values as an
// array of sets by reads, which lies read by read unless it is one row, and the library adds such an array
// a read at a time. So the decoder adds them one read after the other for a team of more than one set, and
// this way for a team that is one set.
double LineupSum(const double* values, size_t count);

// ---- A table by age.

// The ages a table holds a value for: the whole seconds from 0 up to this many.
inline constexpr size_t kSolverLineupAges = 900;
// The model's knots as a value a whole second: on the straight line between the two knots beside it, and
// the first knot's value before the first, the last one's after the last. The table has one knot at least.
std::vector<double> LineupAgeTable(const SolverAgeTable& knots);

// ---- The sets of five.

// Every set of five of a team's players, and every set of four, each in the order of their members (the
// sets that hold player 0 first, among them those that hold 1, and so on). A swap is one member leaving,
// which leaves a set of four, and one entering.
class SolverLineupLattice {
 public:
  static constexpr size_t kOnIce = 5;
  // The most players a lattice takes: 53,130 sets, the most whose number fits the sixteen bits in which a
  // decode keeps where each set came from.
  static constexpr size_t kMostPlayers = 25;

  // `players` is 5 to kMostPlayers.
  explicit SolverLineupLattice(size_t players);

  size_t players() const {
    return players_;
  }
  size_t sets() const {
    return members_.size();
  }
  // A set's members, ascending.
  const std::array<uint8_t, kOnIce>& Members(size_t set) const {
    return members_[set];
  }
  bool Has(size_t set, size_t player) const {
    return ((mask_[set] >> player) & 1u) != 0;
  }
  size_t fours() const {
    return super_.size() / supersets();
  }
  // The set of four that a set is without its j-th member.
  uint32_t Without(size_t set, size_t j) const {
    return sub_[set * kOnIce + j];
  }
  // The sets of five that hold a set of four: one for each player it lacks. They stand in the order in
  // which the sets of five lose their first member to it, then their second, and so on; within each, in
  // the sets' own order.
  size_t supersets() const {
    return players_ - (kOnIce - 1);
  }
  uint32_t Superset(size_t four, size_t m) const {
    return super_[four * supersets() + m];
  }
  // The member that superset has more.
  uint8_t Extra(size_t four, size_t m) const {
    return extra_[four * supersets() + m];
  }

  // The best value of each set after at most one swap, and the set it came from. `out(set, player)` is
  // what it costs more that this member leaves this set; `in(set, player)` what it costs more that this
  // player enters, as the set he enters from sees it; `cost` what a swap costs whoever it is.
  //
  // In two stages. For each set of four: the superset whose value less its extra member's leaving cost is
  // largest, the first of equals in the supersets' order. For each set and each of its members: that best
  // value of the set without him, less his entering cost in the superset it came from; the largest, the
  // first of equals in the members' order, less `cost`. A set takes that value, and the superset as its
  // source, only where it is larger than its own; otherwise it keeps its value and is its own source. The
  // superset can be the set itself, whose member then left and entered again: the set has the larger value
  // and is its own source all the same.
  template <class Out, class In>
  void Swap(std::vector<double>* value, double cost, const Out& out, const In& in, std::vector<uint32_t>* source)
      const {
    std::vector<double>& v = *value;
    const size_t up = supersets();
    // What each set of four keeps between the two stages.
    std::vector<double> best_of(fours());
    std::vector<uint32_t> from_of(fours());
    for (size_t four = 0; four < best_of.size(); ++four) {
      const uint32_t* sets = super_.data() + four * up;
      const uint8_t* extra = extra_.data() + four * up;
      double best = v[sets[0]] - out(sets[0], extra[0]);
      uint32_t from = sets[0];
      for (size_t m = 1; m < up; ++m) {
        const double left = v[sets[m]] - out(sets[m], extra[m]);
        if (left > best) {
          best = left;
          from = sets[m];
        }
      }
      best_of[four] = best;
      from_of[four] = from;
    }
    source->resize(v.size());
    for (size_t set = 0; set < v.size(); ++set) {
      const uint32_t* without = sub_.data() + set * kOnIce;
      double best = best_of[without[0]] - in(from_of[without[0]], members_[set][0]);
      uint32_t from = from_of[without[0]];
      for (size_t j = 1; j < kOnIce; ++j) {
        const double entered = best_of[without[j]] - in(from_of[without[j]], members_[set][j]);
        if (entered > best) {
          best = entered;
          from = from_of[without[j]];
        }
      }
      best -= cost;
      if (best > v[set]) {
        v[set] = best;
        (*source)[set] = from;
      } else {
        (*source)[set] = static_cast<uint32_t>(set);
      }
    }
  }

 private:
  size_t players_;
  std::vector<std::array<uint8_t, kOnIce>> members_;
  std::vector<uint32_t> mask_; // a set's members as bits
  std::vector<uint32_t> sub_; // sets by kOnIce
  std::vector<uint32_t> super_; // fours by supersets()
  std::vector<uint8_t> extra_;
};

// ---- The decoder.

// What the decoder worked out on the way: for tests, and for holding the port to the measured program
// step by step. Nothing of it is the decoder's answer.
struct SolverLineupTrace {
  std::vector<SolverLineupStep> steps;
  // The readers that are channels, in the order they are in use: those with a read anywhere in the game.
  std::vector<std::string> channels;
  // The texts an event can be of: the skaters' numbers of both teams, the one-digit ones first and each
  // kind by value, then a placeholder for each empty place of a team with fewer than five.
  std::vector<std::string> vocabulary;
  // A look read by a channel as a text of the vocabulary, inside a step; by look, then by channel.
  struct Event {
    int64_t look = 0;
    int32_t channel = 0, text = 0, step = 0;
    // How probably the look's sweater is team A's.
    double weight_a = 0;
  };
  std::vector<Event> events;

  // What one decode of a team started from and what it found.
  struct Round {
    // The channels the decode read, by their places among `channels`.
    std::vector<size_t> use;
    // By channel: each player's read rate, an instant on the ice; and each text's rate whoever is on.
    std::vector<std::vector<double>> rate, background;
    // The affinity of each two players, player by player.
    std::vector<double> affinity;
    // The set of each step.
    std::vector<uint32_t> decoded;
    // A period each: the score of its best final set, and the scores of all its final sets added in the
    // sets' order.
    std::vector<double> best, total;
  };
  struct Team {
    // Its players in the lattice's order: the skaters it kept, as their numbers are spelled, then its
    // placeholders.
    std::vector<std::string> players;
    // By channel, then by player and text: how often a player on the ice is read as the text, over how
    // often he is read as his own number.
    std::vector<std::vector<double>> share;
    std::array<Round, 3> rounds;
  };
  std::array<Team, 2> teams;
};

struct SolverLineup {
  // Whether the decoder has an answer: there was a skater and there was an instant. Where it has none it
  // has no say in the vote; where it has one and found no step to walk, it shows nobody.
  bool ran = false;
  // Each skater's stays on the ice, for each identity of the front end that is no goalie, in their order.
  // A stay runs from the start of the first step that has him in his team's set to the end of the last,
  // inside one period. A skater's stays stand a period after the other and in time order inside a period:
  // where two periods overlap, a stay of the later one can begin before a stay of the earlier one ends.
  std::vector<std::vector<SolverSpan>> stays;
  // The skaters of a team with more than `max_skaters` that the decoder left out, a team each, in the
  // roster's order: those whose number is read at the fewest instants. They have no stay.
  std::array<std::vector<int>, 2> left_out;
};
// `front` is the front end for the final list of players, as SolvePaths returns it. InvalidArgument names
// a setting or a table of the model the decoder cannot run with; Cancelled when `cancelled` said so, which
// it is asked at every step of every decode.
absl::StatusOr<SolverLineup> SolveLineup(
    const SolverFront& front,
    const SolverLineupSettings& settings,
    const SolverModel::Lineup& model,
    const SolverCancelled& cancelled = {},
    SolverLineupTrace* trace = nullptr);

} // namespace hm::shifts
