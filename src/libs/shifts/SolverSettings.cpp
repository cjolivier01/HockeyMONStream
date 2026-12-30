#include "hstream/src/libs/shifts/SolverSettings.h"

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_split.h"

namespace hm::shifts {
namespace {

// A member of the baseline by its path, without adding what is not there. No node where a part of the path
// is missing or stands under something that is no map.
YAML::Node At(const YAML::Node& node, std::initializer_list<const char*> path) {
  YAML::Node value = node;
  for (const char* name : path) {
    if (!value.IsMap())
      return YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node child = static_cast<const YAML::Node&>(value)[name];
    if (!child.IsDefined())
      return YAML::Node(YAML::NodeType::Undefined);
    value.reset(child);
  }
  return value;
}

// How many digits a number may have before its point and after it.
constexpr size_t kMostDigits = 9;

// The digits a text has from `at` on, as many as there are; `at` moves past them. A text's element at its
// size is a zero character, which is no digit and so ends them.
size_t Digits(const std::string& text, size_t* at) {
  const size_t first = *at;
  while (text[*at] >= '0' && text[*at] <= '9')
    ++*at;
  return *at - first;
}

// The digits a number begins with: one to nine, and no 0 before another digit, which one version of YAML
// reads as a number of base eight. 0 for anything else.
size_t WholeDigits(const std::string& text, size_t* at) {
  const size_t digits = Digits(text, at);
  if (digits > kMostDigits || (digits > 1 && text[0] == '0'))
    return 0;
  return digits;
}

// A number written in digits, with a point and more digits where it has a fraction, and nothing else: no
// sign, no exponent, no other base, none of the spellings two versions of YAML read apart. nullopt for
// anything else.
std::optional<double> Decimal(const std::string& text) {
  size_t at = 0;
  if (WholeDigits(text, &at) == 0)
    return std::nullopt;
  if (at < text.size()) {
    if (text[at++] != '.')
      return std::nullopt;
    const size_t fraction = Digits(text, &at);
    if (fraction == 0 || fraction > kMostDigits || at != text.size())
      return std::nullopt;
  }
  double value = 0;
  absl::SimpleAtod(text, &value);
  return value;
}

// The keys of one block of `shifts.solver`, each read once. The first fault is kept; what is read after
// it is not used.
class Block {
 public:
  Block(const YAML::Node& baseline, const char* block)
      : node_(At(baseline, {"shifts", "solver", block})), name_(std::string("shifts.solver.") + block) {}
  absl::Status status() const {
    return fault_;
  }
  // A number from 0 to `high`, which is as low as a number without a sign goes; with `above` 0 itself is
  // refused.
  double Number(const std::string& key, int64_t high, bool above = false) {
    // What is no number is in no range.
    const double value = Decimal(Scalar(key)).value_or(std::numeric_limits<double>::quiet_NaN());
    if (!(value <= static_cast<double>(high)) || (above && value == 0))
      Fail(
          key,
          above ? "must be a number above 0 and at most " + std::to_string(high)
                : "must be a number from 0 to " + std::to_string(high));
    return value;
  }
  // A whole number from `low` to `high`.
  int64_t Whole(const std::string& key, int64_t low, int64_t high) {
    const std::string text = Scalar(key);
    size_t at = 0;
    int64_t value = -1;
    if (WholeDigits(text, &at) > 0 && at == text.size())
      value = std::stoll(text);
    if (value < low || value > high)
      Fail(key, "must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
    return value;
  }
  // A number for each of the two readers.
  SolverByReader ByReader(const std::string& key, int64_t high, bool above = false) {
    SolverByReader values;
    values.pinned = Number(key + "." + kSolverPinnedReader, high, above);
    values.stock = Number(key + "." + kSolverStockReader, high, above);
    return values;
  }
  // A list of one or more names, each once. With `readers`, each is one of the two readers.
  std::vector<std::string> Names(const std::string& key, bool readers) {
    const YAML::Node list = Member(key);
    std::vector<std::string> names;
    bool usable = list.IsSequence() && list.size() > 0;
    for (size_t i = 0; usable && i < list.size(); ++i) {
      // An entry that is no scalar has no text, and no text is no name.
      const std::string name = list[i].Scalar();
      usable = !name.empty() && std::find(names.begin(), names.end(), name) == names.end() &&
          (!readers || name == kSolverStockReader || name == kSolverPinnedReader);
      names.push_back(name);
    }
    if (!usable)
      Fail(
          key,
          readers ? "must be a list of the readers in use, in order: one or both of stock and pinned, each once"
                  : "must be a list of the bands a reader's text may come from, in order: one or more names, each "
                    "once");
    return names;
  }

 private:
  void Fail(const std::string& key, const std::string& what) {
    if (fault_.ok())
      fault_ = absl::InvalidArgumentError(name_ + "." + key + " " + what);
  }
  // A key of the block, or of a map in it where the key holds a point.
  YAML::Node Member(const std::string& key) {
    YAML::Node member = node_;
    for (const absl::string_view name : absl::StrSplit(key, '.'))
      member.reset(At(member, {std::string(name).c_str()}));
    if (!member.IsDefined())
      Fail(key, "is missing");
    return member;
  }
  // A key's text. A list, a map and a key with nothing after it have none, and neither has a key that is
  // missing: no reader takes an empty text.
  std::string Scalar(const std::string& key) {
    return Member(key).Scalar();
  }

  YAML::Node node_;
  std::string name_;
  absl::Status fault_;
};

} // namespace

double SolverByReader::Of(std::string_view reader) const {
  if (reader == kSolverPinnedReader)
    return pinned;
  if (reader == kSolverStockReader)
    return stock;
  return 0.0;
}

absl::StatusOr<std::string> ResolveSolverModelId(const YAML::Node& baseline) {
  const YAML::Node model = At(baseline, {"shifts", "solver", "model"});
  if (!model.IsDefined())
    return absl::InvalidArgumentError("shifts.solver.model is missing");
  if (model.Scalar().empty())
    return absl::InvalidArgumentError("shifts.solver.model must be the id of a solver model");
  return model.Scalar();
}

absl::StatusOr<SolverFrontSettings> ResolveSolverFrontSettings(const YAML::Node& baseline) {
  Block block(baseline, "front");
  SolverFrontSettings settings;
  settings.readers = block.Names("readers", true);
  settings.rules = block.Names("rules", false);
  settings.min_confidence = block.ByReader("min_confidence", 1);
  settings.colour_ridge = block.Number("colour_ridge", 1000, true);
  settings.colour_min_labels = block.Whole("colour_min_labels", 1, 1000000);
  settings.colour_temper = block.Number("colour_temper", 1000);
  settings.colour_look_cap = block.Number("colour_look_cap", 1000);
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<SolverPathsSettings> ResolveSolverPathsSettings(const YAML::Node& baseline) {
  Block block(baseline, "paths");
  SolverPathsSettings settings;
  settings.iou_cut = block.Number("iou_cut", 1, true);
  settings.contact_merge_s = block.Number("contact_merge_s", 3600);
  settings.p_stay_into = block.Number("p_stay_into", 1);
  settings.p_stay_out = block.Number("p_stay_out", 1);
  settings.p_other = block.Number("p_other", 1);
  settings.park_window_s = block.Number("park_window_s", 3600, true);
  settings.park_range_bh = block.Number("park_range_bh", 1000);
  settings.park_play_share = block.Number("park_play_share", 1);
  settings.park_penalty = block.Number("park_penalty", 1000);
  settings.conf_hi = block.Number("conf_hi", 1);
  settings.w_segment_cap = block.Number("w_segment_cap", 1000);
  settings.conf_min_stock = block.Number("conf_min_stock", 1);
  settings.w2_stock_min = block.Number("w2_stock_min", 1000);
  settings.hit_rate = block.ByReader("hit_rate", 1, true);
  settings.invented_floor = block.Number("invented_floor", 1, true);
  settings.rate_prior_looks = block.Number("rate_prior_looks", 1000000, true);
  settings.w1_scale = block.Number("w1_scale", 1000);
  settings.w1_cap = block.Number("w1_cap", 1000);
  settings.w1_hi_bonus = block.Number("w1_hi_bonus", 1000);
  settings.sure_body = block.Number("sure_body", 1);
  settings.colour_segment_cap = block.Number("colour_segment_cap", 1000);
  settings.discover_confidence = block.Number("discover_confidence", 1);
  settings.discover_min_looks = block.Whole("discover_min_looks", 0, 1000000);
  settings.discover_min_segments = block.Whole("discover_min_segments", 0, 1000000);
  settings.discover_colour = block.Number("discover_colour", 1000);
  settings.discover_max_explained = block.Number("discover_max_explained", 1);
  settings.discover_digit_ratio = block.Number("discover_digit_ratio", 1000);
  settings.discover_other_team_share = block.Number("discover_other_team_share", 1000);
  settings.discover_rounds = block.Whole("discover_rounds", 0, 100);
  settings.replace_max_stay_s = block.Number("replace_max_stay_s", 86400);
  settings.node_min = block.Number("node_min", 1);
  settings.same_stay_g50_s = block.Number("same_stay_g50_s", 3600);
  settings.same_stay_slope_s = block.Number("same_stay_slope_s", 3600, true);
  settings.bridge_min = block.Number("bridge_min", 1);
  settings.extend_min = block.Number("extend_min", 1);
  settings.snap_start_s = block.Number("snap_start_s", 3600);
  settings.exit_lag_s = block.Number("exit_lag_s", 3600);
  settings.exit_entry_after_s = block.Number("exit_entry_after_s", 3600);
  settings.min_shift_s = block.Number("min_shift_s", 3600);
  if (!block.status().ok())
    return block.status();
  return settings;
}

namespace {
namespace presence {

// A bound: a number as every other of the section is written, or one with a minus sign before it, which a
// range that begins at 0 then refuses. nullopt for anything else. A text's element at its size is a zero
// character, which is no minus sign.
std::optional<double> Bound(const std::string& text) {
  if (text[0] != '-')
    return Decimal(text);
  const std::optional<double> value = Decimal(text.substr(1));
  return value ? std::optional<double>(-*value) : std::nullopt;
}

// A key of `shifts.solver.presence` that holds two bounds: a list of two numbers from `low` to `high`, the
// first no larger than the second. With `above`, a bound of 0 is refused.
absl::Status Bounds(
    const YAML::Node& baseline,
    const char* key,
    int64_t low,
    int64_t high,
    bool above,
    SolverPresenceSettings::Bounds* bounds) {
  const std::string name = std::string("shifts.solver.presence.") + key;
  const YAML::Node list = At(baseline, {"shifts", "solver", "presence", key});
  if (!list.IsDefined())
    return absl::InvalidArgumentError(name + " is missing");
  // What is no number is in no range; an entry that is no scalar has no text, and no text is no number.
  double values[] = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
  if (list.IsSequence() && list.size() == 2)
    for (size_t i = 0; i < 2; ++i)
      values[i] = Bound(list[i].Scalar()).value_or(std::numeric_limits<double>::quiet_NaN());
  const auto inside = [&](double value) {
    return value >= static_cast<double>(low) && value <= static_cast<double>(high) && !(above && value == 0);
  };
  if (!inside(values[0]) || !inside(values[1]) || values[0] > values[1])
    return absl::InvalidArgumentError(
        name +
        (above ? " must be a list of two numbers above 0 and at most " + std::to_string(high)
               : " must be a list of two numbers from " + std::to_string(low) + " to " + std::to_string(high)) +
        ", the lower first");
  bounds->low = values[0];
  bounds->high = values[1];
  return absl::OkStatus();
}

} // namespace presence
} // namespace

absl::StatusOr<SolverPresenceSettings> ResolveSolverPresenceSettings(const YAML::Node& baseline) {
  Block block(baseline, "presence");
  SolverPresenceSettings settings;
  settings.chain_gap_s = block.Number("chain_gap_s", 3600);
  settings.contest_margin_s = block.Number("contest_margin_s", 3600);
  settings.colour_sighting_cap = block.Number("colour_sighting_cap", 1000);
  settings.shift_mean_s = block.Number("shift_mean_s", 3600, true);
  settings.shift_phases = block.Whole("shift_phases", 1, 100);
  settings.rest_phases = block.Whole("rest_phases", 1, 100);
  settings.skaters_on = block.Whole("skaters_on", 1, 100);
  settings.boundary_at_stoppage = block.Number("boundary_at_stoppage", 1);
  settings.switch_cap = block.Number("switch_cap", 1);
  settings.period_lead_s = block.Number("period_lead_s", 3600);
  settings.period_tail_s = block.Number("period_tail_s", 3600);
  settings.price_iterations = block.Whole("price_iterations", 1, 1000);
  settings.price_step = block.Number("price_step", 1000);
  settings.price_step_halves_after = block.Number("price_step_halves_after", 1000000, true);
  settings.price_min_stretch_s = block.Number("price_min_stretch_s", 3600);
  // The first fault is the one that is told, whichever kind of key it is in.
  absl::Status fault = block.status();
  if (fault.ok())
    fault = presence::Bounds(baseline, "price_bounds", -1000, 1000, false, &settings.price_bounds);
  settings.sync_beta = block.Number("sync_beta", 1000);
  settings.sync_window_s = block.Whole("sync_window_s", 0, 60);
  settings.sync_damping = block.Number("sync_damping", 1);
  settings.player_prior_sightings = block.Number("player_prior_sightings", 1000000, true);
  if (fault.ok())
    fault = block.status();
  if (fault.ok())
    fault = presence::Bounds(baseline, "player_multiplier_bounds", 0, 1000, true, &settings.player_multiplier_bounds);
  settings.mate_weight = block.Number("mate_weight", 1000);
  settings.mate_clip = block.Number("mate_clip", 1000);
  settings.mate_smoothing_s = block.Number("mate_smoothing_s", 86400);
  settings.mate_source_min_sightings = block.Number("mate_source_min_sightings", 1000000);
  settings.mate_rounds = block.Whole("mate_rounds", 0, 10);
  settings.mate_damping = block.Number("mate_damping", 1);
  settings.on_threshold = block.Number("on_threshold", 1);
  if (fault.ok())
    fault = block.status();
  if (!fault.ok())
    return fault;
  return settings;
}

namespace {

// Decoder L's block holds two things `Block` does not read: a number that lies below 0, and
// lists of two numbers. They are read here, beside the block's reader. A fault found here is kept only
// where `fault` holds none yet.
void LineupFault(const char* key, const std::string& what, absl::Status* fault) {
  if (fault->ok())
    *fault = absl::InvalidArgumentError(std::string("shifts.solver.lineup.") + key + " " + what);
}

// A number from `low`, which lies below 0, to `high`: written as every number is, after a minus sign where
// it lies below 0.
double LineupSigned(const YAML::Node& lineup, const char* key, int64_t low, int64_t high, absl::Status* fault) {
  const YAML::Node node = At(lineup, {key});
  // What is missing has no text either, and is told as missing: a fault after the first is not kept.
  if (!node.IsDefined())
    LineupFault(key, "is missing", fault);
  const std::string text = node.Scalar();
  const bool below = text.compare(0, 1, "-") == 0;
  // What is no number is in no range.
  const double size = Decimal(below ? text.substr(1) : text).value_or(std::numeric_limits<double>::quiet_NaN());
  const double value = below ? -size : size;
  if (!(value >= static_cast<double>(low) && value <= static_cast<double>(high)))
    LineupFault(key, "must be a number from " + std::to_string(low) + " to " + std::to_string(high), fault);
  return value;
}

// A list of two numbers, each from 0 to `high`.
void LineupPair(const YAML::Node& lineup, const char* key, int64_t high, double* values, absl::Status* fault) {
  const YAML::Node node = At(lineup, {key});
  // What is missing is no list either, and is told as missing.
  if (!node.IsDefined())
    LineupFault(key, "is missing", fault);
  bool usable = node.IsSequence() && node.size() == 2;
  for (size_t i = 0; usable && i < 2; ++i) {
    // An entry that is no scalar has no text, and no text is no number.
    values[i] = Decimal(node[i].Scalar()).value_or(std::numeric_limits<double>::quiet_NaN());
    usable = values[i] <= static_cast<double>(high);
  }
  if (!usable)
    LineupFault(key, "must be a list of two numbers, each from 0 to " + std::to_string(high), fault);
}

} // namespace

absl::StatusOr<SolverLineupSettings> ResolveSolverLineupSettings(const YAML::Node& baseline) {
  Block block(baseline, "lineup");
  const YAML::Node lineup = At(baseline, {"shifts", "solver", "lineup"});
  // The first fault in the order the keys are read. The block's reader keeps its own first; before a key
  // is read here, that one is taken over, so that a later fault of this kind does not go before it.
  absl::Status fault;
  const auto so_far = [&] {
    if (fault.ok())
      fault = block.status();
  };
  SolverLineupSettings settings;
  settings.step_seconds = block.Number("step_seconds", 3600);
  settings.pre_period_s = block.Number("pre_period_s", 3600);
  settings.stop_change_after_s = block.Number("stop_change_after_s", 3600);
  settings.fly_enter_ref = block.Number("fly_enter_ref", 1, true);
  so_far();
  settings.fly_extra_cost = LineupSigned(lineup, "fly_extra_cost", -1000, 1000, &fault);
  settings.fly_burst_bonus = block.Number("fly_burst_bonus", 1000);
  settings.fly_burst_window_s = block.Number("fly_burst_window_s", 3600);
  so_far();
  LineupPair(lineup, "fly_exit_recent_s", 3600, settings.fly_exit_recent_s, &fault);
  LineupPair(lineup, "fly_exit_recent_cost", 1000, settings.fly_exit_recent_cost, &fault);
  settings.rest_at_period_start_s = block.Number("rest_at_period_start_s", 3600);
  settings.line_weight = block.Number("line_weight", 1000);
  settings.line_smooth_s = block.Number("line_smooth_s", 3600, true);
  settings.line_clip = block.Number("line_clip", 1000);
  settings.line_min_evidence = block.Number("line_min_evidence", 1000);
  settings.confuse_sub = block.ByReader("confuse_sub", 1);
  settings.confuse_trunc = block.ByReader("confuse_trunc", 1);
  settings.bg_share_two_digit = block.Number("bg_share_two_digit", 1);
  settings.bg_share_weak = block.Number("bg_share_weak", 1);
  settings.bg_floor = block.Number("bg_floor", 1, true);
  settings.rate_prior_instants = block.Number("rate_prior_instants", 1000000, true);
  settings.silence_weight = block.Number("silence_weight", 1000);
  settings.silence_shape = block.Number("silence_shape", 1000, true);
  settings.max_skaters = block.Whole("max_skaters", 5, 25);
  so_far();
  if (!fault.ok())
    return fault;
  return settings;
}

absl::StatusOr<SolverVoteSettings> ResolveSolverVoteSettings(const YAML::Node& baseline) {
  Block block(baseline, "vote");
  SolverVoteSettings settings;
  settings.votes_needed = block.Whole("votes_needed", 1, 3);
  settings.merge_gap_s = block.Number("merge_gap_s", 3600);
  settings.min_shift_s = block.Number("min_shift_s", 3600);
  settings.unnamed_min_s = block.Number("unnamed_min_s", 3600);
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<SolverSuggestSettings> ResolveSolverSuggestSettings(const YAML::Node& baseline) {
  Block block(baseline, "suggest");
  SolverSuggestSettings settings;
  settings.confidence = block.Number("confidence", 1);
  settings.min_reads = block.Whole("min_reads", 1, 1000);
  settings.chain_gap_s = block.Number("chain_gap_s", 3600);
  settings.contest_margin_s = block.Number("contest_margin_s", 3600);
  settings.min_looks = block.Whole("min_looks", 1, 1000000);
  settings.rounds = block.Whole("rounds", 1, 1000);
  settings.side_share = block.Number("side_share", 1);
  settings.min_sightings = block.Whole("min_sightings", 1, 1000000);
  settings.min_minutes = block.Whole("min_minutes", 1, 1000000);
  settings.weak_min_sightings = block.Whole("weak_min_sightings", 1, 1000000);
  settings.weak_min_minutes = block.Whole("weak_min_minutes", 1, 1000000);
  settings.max_shared = block.Number("max_shared", 1);
  if (!block.status().ok())
    return block.status();
  return settings;
}

namespace {

// Every value under a node, a line each: `key=text`, a key in a map named with a point and a list's entry
// with its place in brackets. What has no text, a key with nothing after it, is a line without one.
void SectionLines(const YAML::Node& node, const std::string& name, std::vector<std::string>* lines) {
  if (node.IsMap()) {
    for (const auto& entry : node)
      SectionLines(entry.second, name.empty() ? entry.first.Scalar() : name + "." + entry.first.Scalar(), lines);
  } else if (node.IsSequence()) {
    for (size_t i = 0; i < node.size(); ++i)
      SectionLines(node[i], name + "[" + std::to_string(i) + "]", lines);
  } else {
    lines->push_back(name + "=" + node.Scalar());
  }
}

} // namespace

absl::StatusOr<SolverSettings> ResolveSolverSettings(const YAML::Node& baseline) {
  SolverSettings settings;
  // Each block as it is resolved, or the first fault.
  absl::Status fault;
  const auto take = [&fault](auto resolved, auto* into) {
    if (!fault.ok())
      return;
    if (resolved.ok())
      *into = std::move(*resolved);
    else
      fault = resolved.status();
  };
  take(ResolveSolverModelId(baseline), &settings.model);
  take(ResolveSolverFrontSettings(baseline), &settings.front);
  take(ResolveSolverPathsSettings(baseline), &settings.paths);
  take(ResolveSolverPresenceSettings(baseline), &settings.presence);
  take(ResolveSolverLineupSettings(baseline), &settings.lineup);
  take(ResolveSolverVoteSettings(baseline), &settings.vote);
  take(ResolveSolverSuggestSettings(baseline), &settings.suggest);
  if (!fault.ok())
    return fault;
  std::vector<std::string> lines;
  SectionLines(At(baseline, {"shifts", "solver"}), "", &lines);
  std::sort(lines.begin(), lines.end());
  for (const std::string& line : lines)
    settings.text += line + "\n";
  return settings;
}

} // namespace hm::shifts
