#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverFront.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverPaths.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// Decoder P of the shift solver, "presence": for each skater and each second, how probably he is on the
// ice. The reads of one number on one tracker id are joined into sightings. A skater is a chain that is on
// or off second by second, with stays and rests of likely lengths and changes that are cheap in a stoppage;
// his sightings come at one rate while he is on and at a much smaller one while he is off, so a sighting
// speaks for him and a second without one a little against him. Three things a team shares are found
// together with its chains, pass after pass: a price that holds the team's count to the skaters it has on,
// a sync that lets team-mates change together, and what the well-read team-mates tell about who is on with
// them. docs/shift-detection.md, "The solver".
//
// The steps are functions of their own so that each rule has its test; SolvePresence is the decoder.
namespace hm::shifts {

// ---- The seconds that belong to a period.

// A period counts from `period_lead_s` before its start, rounded down, up to `period_tail_s` after its
// end, rounded up. Every second counts where no period was detected.
std::vector<bool> PresenceActive(
    const std::vector<SolverSpan>& periods,
    const SolverPresenceSettings& settings,
    int64_t seconds);

// ---- Sightings: runs of reads of one number on one tracker id. They depend on no roster.

// One entry a sighting, by tracker id, then by the number, then by time.
struct SolverSightings {
  std::vector<uint64_t> track;
  // What the texts read spell as a number: 7 for 7 and for 07. A number nobody wears is kept: it still
  // says that the id shows another number.
  std::vector<int> number;
  // The times of its first and of its last read.
  std::vector<double> t0, t1;
  // Its reads, a look each, and those of them the stock reader gave.
  std::vector<int64_t> reads, stock;
  // The summed colour log-odds of its looks, bounded.
  std::vector<double> colour;
  // The most reads any one other number has on the id from `contest_margin_s` before the sighting to as
  // long after it, among the reads that can contest: those of a two-digit number other than 10, and those
  // the stock reader gave.
  std::vector<int64_t> contest;

  size_t size() const {
    return track.size();
  }
  // A sighting counts unless another number is read more often on its id around it.
  bool Usable(size_t sighting) const {
    return contest[sighting] <= reads[sighting];
  }
};
// A read of a reader in use is a row; two readers that give one number on one look are one row. The rows
// are ordered by tracker id and number, those of one id and number as the looks stand, which is by time,
// and a sighting is a run of one id and one number whose rows lie `chain_gap_s` or less apart, one after
// the other.
SolverSightings PresenceSightings(const SolverFront& front, const SolverPresenceSettings& settings);

// A sighting's mark, as the model's rate table orders them (SolverMarkNames): its reads, of which 3 stand
// for any more, and how many of them the stock reader gave, of which 2 stand for any more.
size_t SolverSightingMark(int64_t reads, int64_t stock);

// ---- A skater's evidence.

// The class of number the model's rates are kept by (SolverNumberClassNames): two digits other than 10,
// 10, one digit.
size_t SolverNumberClass(int number);

// The usable sightings of a skater's number, in the sightings' order.
struct SolverSkaterSightings {
  std::vector<size_t> sighting;
  // How probably each shows his team's sweater.
  std::vector<double> weight;
  std::vector<size_t> mark;
  // The seconds each lies in, the first and the last, cut to the grid.
  std::vector<int64_t> first, last;
  // Per second of the grid: inside a sighting that more probably than not shows his team's sweater. No
  // further sighting is expected there.
  std::vector<bool> covered;

  size_t size() const {
    return sighting.size();
  }
};
// The weight is the logistic of the sighting's colour towards his team. Without a colour model it is 1
// for a number his team alone lists, as skater or goalie, and 0.5 for a number both list.
SolverSkaterSightings SkaterSightings(
    const SolverFront& front,
    const SolverSightings& sightings,
    const SolverSkater& skater,
    int64_t seconds);

// A class's rows of the model's rate table: a mark each, sightings a second on the ice and off it.
using SolverSightingRates = std::array<std::array<double, 2>, kSolverMarks>;

// Per second, the logarithm of what his sightings say for his being on over his being off, with his own
// multipliers of the rates on the ice and off it. A second that is not covered counts against him by the
// summed rates on the ice less those off it. A sighting adds the logarithm of
// weight * on / off + 1 - weight for its mark, spread evenly over its seconds. Outside the periods
// nothing counts against him.
std::vector<double> SkaterLogOdds(
    const SolverSkaterSightings& own,
    const SolverSightingRates& rates,
    double multiplier_on,
    double multiplier_off,
    const std::vector<bool>& active);

// His own multipliers of the rates on the ice and off it, from where his sightings fall under
// `posterior`, which holds how probably he is on in each second of the grid: the sightings whose first
// second is play, each by its weight and by how probably he is on over its seconds, and off; over the
// sightings the model expects in the play seconds that are not covered; drawn to 1 by
// `player_prior_sightings` and kept inside `player_multiplier_bounds`.
std::array<double, 2> SkaterMultipliers(
    const SolverSkaterSightings& own,
    const SolverSightingRates& rates,
    const double* posterior,
    const std::vector<bool>& play,
    const SolverPresenceSettings& settings);

// ---- One skater's chain.

// A rest passes through `rest_phases` phases and a stay on the ice through `shift_phases`, each phase
// into the next with one probability a second. The last phase of a rest becomes the first of a stay, and
// the last of a stay the first of a rest, with probabilities that differ second by second.
struct SolverPresenceChain {
  int64_t rest_phases = 1, shift_phases = 1;
  double rest_advance = 0, shift_advance = 0;
  // How probably he is on in the first second, in the first phase of a stay; a rest's phases share the
  // remainder evenly.
  double on_share = 0;
};
// The exact posteriors of one chain over the seconds of the grid. `log_odds` is the logarithm of what
// each second weighs for the phases of a stay over those of a rest, taken inside 40 either way; `on` and
// `off` are how probably a rest in its last phase becomes a stay, and a stay in its last phase a rest, at
// the change into each second. `posterior` receives how probably he is on in each second, and `changes`
// how probably he comes on or goes off at the change into it, which is 0 for the first second. All four
// hold a value a second, and there is one second at least.
void PresencePosteriors(
    const SolverPresenceChain& chain,
    const double* log_odds,
    const double* on,
    const double* off,
    int64_t seconds,
    double* posterior,
    double* changes);

// A team's chain, from the skaters it has. How probably one of them is on is `skaters_on` over their
// number, counted as one more than `skaters_on` at least, and is taken inside 0.05 and 0.9. A stay lasts
// `shift_mean_s` on average, and a rest as much longer as a skater is more often off than on.
SolverPresenceChain PresenceChainOf(size_t skaters, const SolverPresenceSettings& settings);

// How much more probably a change falls into a second of play, and into another second, than if changes
// fell evenly: `boundary_at_stoppage` of the changes fall into the periods' seconds that are not play and
// the others into their play, each share over that kind's share of the periods' seconds, which is not
// taken under 0.001.
struct SolverChangeShares {
  double play = 0, stoppage = 0;
};
SolverChangeShares PresenceChangeShares(
    const std::vector<bool>& play,
    const std::vector<bool>& active,
    const SolverPresenceSettings& settings);

// ---- What a team shares.

// What each second pays of the price of its play stretch, and of what the team-mates tell: one over the
// seconds of the run of play seconds it lies in, a run shorter than `price_min_stretch_s` counting as one
// of that length; nothing outside play.
std::vector<double> PresenceStretchShares(const std::vector<bool>& play, const SolverPresenceSettings& settings);

// One step of a team's price: per play second, towards a count of `skaters_on`, inside `price_bounds`;
// nothing outside play. `price` is what staying on for the whole play stretch of a second costs, and
// `count` the team's expected skaters on in each second.
void MovePresencePrice(
    const double* count,
    const std::vector<bool>& play,
    double step,
    const SolverPresenceSettings& settings,
    double* price);

// How much more probably a skater changes in each second because team-mates do: 1 plus `sync_beta` times
// the changes expected of them within `sync_window_s` either way, divided by its mean over the play
// seconds of the periods, and by its mean over their other seconds; 1 outside the periods. `others`
// holds, per second, the summed changes of his team-mates.
std::vector<double> PresenceSync(
    const double* others,
    const std::vector<bool>& play,
    const std::vector<bool>& active,
    const SolverPresenceSettings& settings);

// Whether a skater is one the readers know well enough to tell about his team-mates: a number of two
// digits other than 10, with sightings of two reads or more whose weights reach
// `mate_source_min_sightings` in all.
bool IsMateSource(const SolverSkater& skater, const SolverSkaterSightings& own, const SolverPresenceSettings& settings);

// What one such team-mate tells about a receiver, as two bounded logarithms: `on` for the seconds the
// team-mate is on and `off` for those he is off. From how probably each of the two is on over the play
// seconds: how often the team-mate is on while the receiver is, and while he is not, each held to the
// team-mate's own share of the play by `mate_smoothing_s`. Nothing without a second of play.
struct SolverMateSays {
  double on = 0, off = 0;
};
SolverMateSays MateSays(
    const double* receiver,
    const double* source,
    const std::vector<bool>& play,
    const SolverPresenceSettings& settings);

// ---- Decoder P.

struct SolverPresence {
  // Whether decoder P could run: there were skaters and instants. Without, it holds nothing below but the
  // seconds of the grid.
  bool ran = false;
  int64_t seconds = 0;
  // The seconds of play, and those of a period.
  std::vector<bool> play, active;
  // Per skater and second, a skater's seconds one after the other: how probably he is on; and whether
  // decoder P shows him, which is at `on_threshold` or more inside a period.
  std::vector<double> posterior;
  std::vector<bool> on;
  // Each skater's own multipliers of the rates on the ice and off it.
  std::vector<std::array<double, 2>> multipliers;

  double Posterior(size_t skater, int64_t second) const {
    return posterior[skater * static_cast<size_t>(seconds) + static_cast<size_t>(second)];
  }
  bool On(size_t skater, int64_t second) const {
    return on[skater * static_cast<size_t>(seconds) + static_cast<size_t>(second)];
  }
};
// `front` and `skaters` are SolvePaths' final ones. InvalidArgument names what the decoder cannot run
// with: a rate of the model that is not above 0, a stay or a rest of no phase, and phases that pass more
// often than once a second, which more phases than the stay's mean seconds make, or more of a rest's than
// the roster's size allows. Cancelled when `cancelled` said so.
absl::StatusOr<SolverPresence> SolvePresence(
    const SolverFront& front,
    const std::vector<SolverSkater>& skaters,
    const SolverPresenceSettings& settings,
    const SolverModel::Presence& model,
    const SolverCancelled& cancelled = {});

// ---- The mask the vote takes.

// The clean-up of a mask over the seconds grid: a hole of `gap` seconds or less between two shown pieces
// is closed, each hole as the mask has it before any is closed; then a piece shorter than `shortest`
// seconds is dropped.
std::vector<bool> CleanedMask(const std::vector<bool>& mask, double gap, double shortest);

// A skater's seconds as decoder P shows them to the vote: `on`, cleaned up. Of a decoder that ran: one
// that did not has no mask for the vote to count, and no second to ask for.
std::vector<bool> PresenceMask(const SolverPresence& presence, size_t skater, double gap, double shortest);

} // namespace hm::shifts
