#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

// What the shift solver takes from the configuration: the `shifts.solver` section of the bundled baseline,
// one resolver a block. Nothing here has a value of its own: a key that is missing or that is not what it
// has to be is refused by its name. The members are named as their keys are, and the keys as the measured
// program named its parameters; docs/shift-detection.md says what each does. The numbers that were fitted
// on labelled games are not keys: they are the model the section names (SolverModel.h).
namespace hm::shifts {

// The two readers the solver knows by name. `stock` is the reader the product scans with.
inline constexpr char kSolverStockReader[] = "stock";
inline constexpr char kSolverPinnedReader[] = "pinned";

// A value for each reader.
struct SolverByReader {
  double pinned = 0, stock = 0;
  // The value of the reader of that name; 0 for another name.
  double Of(std::string_view reader) const;
};

// `shifts.solver.model`: the id of the model file.
absl::StatusOr<std::string> ResolveSolverModelId(const YAML::Node& baseline);

// `shifts.solver.front`: what a read is, and the two teams' colour.
struct SolverFrontSettings {
  // The readers whose reads are used, in order; and the bands a reader's text may come from, in order.
  std::vector<std::string> readers, rules;
  // The confidence a text must reach to be a read.
  SolverByReader min_confidence;
  // The colour model: the ridge of its discriminant, the labelled looks a team needs before one is fitted,
  // and the scale and the bound of a look's log-odds.
  double colour_ridge = 0;
  int64_t colour_min_labels = 0;
  double colour_temper = 0, colour_look_cap = 0;
};
absl::StatusOr<SolverFrontSettings> ResolveSolverFrontSettings(const YAML::Node& baseline);

// `shifts.solver.paths`: decoder T, the discovery of numbers the roster lacks and the replacement of
// listed ones.
struct SolverPathsSettings {
  // Segments.
  double iou_cut = 0, contact_merge_s = 0;
  // The chains and the prior.
  double p_stay_into = 0, p_stay_out = 0, p_other = 0;
  // People who stand.
  double park_window_s = 0, park_range_bh = 0, park_play_share = 0, park_penalty = 0;
  // Reads of two-digit numbers.
  double conf_hi = 0, w_segment_cap = 0, conf_min_stock = 0, w2_stock_min = 0;
  // Reads of one-digit numbers and of 10.
  SolverByReader hit_rate;
  double invented_floor = 0, rate_prior_looks = 0, w1_scale = 0, w1_cap = 0, w1_hi_bonus = 0, sure_body = 0;
  // Colour.
  double colour_segment_cap = 0;
  // Numbers the roster lacks.
  double discover_confidence = 0;
  int64_t discover_min_looks = 0, discover_min_segments = 0;
  double discover_colour = 0, discover_max_explained = 0, discover_digit_ratio = 0, discover_other_team_share = 0;
  int64_t discover_rounds = 0;
  // Listed numbers a discovered one replaces.
  double replace_max_stay_s = 0;
  // From a player's segments to his stays.
  double node_min = 0, same_stay_g50_s = 0, same_stay_slope_s = 0, bridge_min = 0, extend_min = 0;
  double snap_start_s = 0, exit_lag_s = 0, exit_entry_after_s = 0, min_shift_s = 0;
};
absl::StatusOr<SolverPathsSettings> ResolveSolverPathsSettings(const YAML::Node& baseline);

// `shifts.solver.presence`: decoder P, how probably each skater is on in each second.
struct SolverPresenceSettings {
  // A lower and an upper bound, written as a list of two numbers, the lower first.
  struct Bounds {
    double low = 0, high = 0;
  };
  // Sightings: reads of one number on one tracker id.
  double chain_gap_s = 0, contest_margin_s = 0, colour_sighting_cap = 0;
  // A stay on the ice and a rest: the mean length of a stay, the phases each passes through, and how many
  // skaters a team has on.
  double shift_mean_s = 0;
  int64_t shift_phases = 0, rest_phases = 0, skaters_on = 0;
  // Changes: the share of them at stoppages, and the most probable a change is in one second.
  double boundary_at_stoppage = 0, switch_cap = 0;
  // The seconds before a period's start and after its end that belong to it.
  double period_lead_s = 0, period_tail_s = 0;
  // The price that keeps a team's count at `skaters_on`.
  int64_t price_iterations = 0;
  double price_step = 0, price_step_halves_after = 0, price_min_stretch_s = 0;
  Bounds price_bounds;
  // Team-mates change together.
  double sync_beta = 0;
  int64_t sync_window_s = 0;
  double sync_damping = 0;
  // Each player's own rates of being sighted.
  double player_prior_sightings = 0;
  Bounds player_multiplier_bounds;
  // Who else is on.
  double mate_weight = 0, mate_clip = 0, mate_smoothing_s = 0, mate_source_min_sightings = 0;
  int64_t mate_rounds = 0;
  double mate_damping = 0;
  // The probability from which a skater is shown in a second.
  double on_threshold = 0;
};
absl::StatusOr<SolverPresenceSettings> ResolveSolverPresenceSettings(const YAML::Node& baseline);

// `shifts.solver.lineup`: decoder L, the set of five skaters of a team that is on the ice.
struct SolverLineupSettings {
  // Time: the length of a step, how long before its first faceoff a period begins, and how long after a
  // whistle a stoppage's free change comes.
  double step_seconds = 0, pre_period_s = 0, stop_change_after_s = 0;
  // A swap on the fly: the entering rate it is priced against, what every swap costs more (below 0: less),
  // what a swap soon after another costs less and how soon that is, and what leaving costs more the more
  // lately the player was read: two bounds in seconds, the nearer first, and the cost under each.
  double fly_enter_ref = 0, fly_extra_cost = 0, fly_burst_bonus = 0, fly_burst_window_s = 0;
  double fly_exit_recent_s[2] = {0, 0}, fly_exit_recent_cost[2] = {0, 0};
  // The rest everybody has had when a period begins.
  double rest_at_period_start_s = 0;
  // The line prior: its weight, the seconds that smooth an affinity, its bound, and the read evidence a
  // stay needs to count for one.
  double line_weight = 0, line_smooth_s = 0, line_clip = 0, line_min_evidence = 0;
  // Reads: the share of his own rate at which a player is read as a number that differs from his in one
  // digit, and as one digit of his; the share of a number's reads taken for background before the first
  // decode; the least background; the instants that pull a rate to its first guess; what silence costs.
  SolverByReader confuse_sub, confuse_trunc;
  double bg_share_two_digit = 0, bg_share_weak = 0, bg_floor = 0, rate_prior_instants = 0;
  double silence_weight = 0, silence_shape = 0;
  // The most skaters of a team the decoder takes.
  int64_t max_skaters = 0;
};
absl::StatusOr<SolverLineupSettings> ResolveSolverLineupSettings(const YAML::Node& baseline);

// `shifts.solver.vote`: how the three decoders' answers become shifts.
struct SolverVoteSettings {
  // The decoders that must show a skater in a second for him to be shown; with fewer decoders at work than
  // this, all of them, and one at least.
  int64_t votes_needed = 0;
  // The clean-up of a skater's seconds: a hole of `merge_gap_s` seconds or less between two shown pieces is
  // closed, then a piece shorter than `min_shift_s` seconds is dropped.
  double merge_gap_s = 0, min_shift_s = 0;
  // A stretch of play in which fewer skaters of a team are shown than a team has on the ice is reported
  // from this many seconds on.
  double unnamed_min_s = 0;
};
absl::StatusOr<SolverVoteSettings> ResolveSolverVoteSettings(const YAML::Node& baseline);

// `shifts.solver.suggest`: a roster from the evidence alone, for a game or a side nobody typed one for.
struct SolverSuggestSettings {
  // The stock reader's confidence from which a look counts here, whatever the solver's floor is.
  double confidence = 0;
  // A sighting counts when its number is read on its tracker id at this many instants or more; a
  // sighting's reads lie `chain_gap_s` seconds or less apart, and another number read on the id within
  // `contest_margin_s` seconds contests it.
  int64_t min_reads = 0;
  double chain_gap_s = 0, contest_margin_s = 0;
  // The two sides are told apart by the colour of the looks of the counting sightings of two-digit numbers
  // other than 10: with fewer such looks than `min_looks` nothing is suggested, and the split into two
  // settles in `rounds` rounds at most.
  int64_t min_looks = 0, rounds = 0;
  // A sighting belongs to a side when this share of its looks do.
  double side_share = 0;
  // A two-digit number other than 10 is suggested for a side with this many sightings there in this many
  // different minutes; a one-digit number or 10 needs more of both.
  int64_t min_sightings = 0, min_minutes = 0, weak_min_sightings = 0, weak_min_minutes = 0;
  // And not where a number the side shows more often stands on the ids of this share of its sightings.
  double max_shared = 0;
};
absl::StatusOr<SolverSuggestSettings> ResolveSolverSuggestSettings(const YAML::Node& baseline);

// The whole of `shifts.solver`: the model's id and every block. InvalidArgument names the first key, in
// the order of the blocks here, that is missing or is not what it has to be.
struct SolverSettings {
  std::string model;
  SolverFrontSettings front;
  SolverPathsSettings paths;
  SolverPresenceSettings presence;
  SolverLineupSettings lineup;
  SolverVoteSettings vote;
  SolverSuggestSettings suggest;
  // Every value the section holds, a line each as `key=text`, a key in a map named with a point and a
  // list's entry with its place in brackets, the lines in the order of their bytes: what a shift list
  // records the hash of, so that two lists made with other settings can be told apart.
  std::string text;
};
absl::StatusOr<SolverSettings> ResolveSolverSettings(const YAML::Node& baseline);

} // namespace hm::shifts
