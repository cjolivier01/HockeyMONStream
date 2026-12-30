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

} // namespace hm::shifts
