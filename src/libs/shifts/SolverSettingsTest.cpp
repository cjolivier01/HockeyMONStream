// Holds the shift solver's settings two ways: the bundled baseline resolves to the numbers the measured
// program ran with, each written out here once more; and a key that is missing or is not what it has to be
// is refused by its name, with what it has to be.
// usage: solver_settings_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverSettings.h"

#include <cstdlib>
#include <functional>
#include <iostream>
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
bool Refuses(const absl::Status& status, const std::string& words) {
  if (status.code() == absl::StatusCode::kInvalidArgument && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}

// One number of a block: its key, what the measured program ran with, and what the resolver takes for it.
struct Key {
  const char* name;
  double value;
  int low, high;
  bool above; // the lowest itself is refused
  bool whole; // a whole number
  std::function<double(const SolverFrontSettings&)> front;
  std::function<double(const SolverPathsSettings&)> paths;
};
#define FRONT(member) [](const SolverFrontSettings& s) { return static_cast<double>(s.member); }, nullptr
#define PATHS(member) nullptr, [](const SolverPathsSettings& s) { return static_cast<double>(s.member); }

const std::vector<Key> kFront = {
    {"min_confidence.pinned", 0.8, 0, 1, false, false, FRONT(min_confidence.pinned)},
    {"min_confidence.stock", 0.65, 0, 1, false, false, FRONT(min_confidence.stock)},
    {"colour_ridge", 0.1, 0, 1000, true, false, FRONT(colour_ridge)},
    {"colour_min_labels", 20, 1, 1000000, false, true, FRONT(colour_min_labels)},
    {"colour_temper", 0.5, 0, 1000, false, false, FRONT(colour_temper)},
    {"colour_look_cap", 3.0, 0, 1000, false, false, FRONT(colour_look_cap)},
};
const std::vector<Key> kPaths = {
    {"iou_cut", 0.30, 0, 1, true, false, PATHS(iou_cut)},
    {"contact_merge_s", 0.5, 0, 3600, false, false, PATHS(contact_merge_s)},
    {"p_stay_into", 0.95, 0, 1, false, false, PATHS(p_stay_into)},
    {"p_stay_out", 0.90, 0, 1, false, false, PATHS(p_stay_out)},
    {"p_other", 0.30, 0, 1, false, false, PATHS(p_other)},
    {"park_window_s", 10.0, 0, 3600, true, false, PATHS(park_window_s)},
    {"park_range_bh", 0.6, 0, 1000, false, false, PATHS(park_range_bh)},
    {"park_play_share", 0.8, 0, 1, false, false, PATHS(park_play_share)},
    {"park_penalty", 30.0, 0, 1000, false, false, PATHS(park_penalty)},
    {"conf_hi", 0.95, 0, 1, false, false, PATHS(conf_hi)},
    {"w_segment_cap", 8.0, 0, 1000, false, false, PATHS(w_segment_cap)},
    {"conf_min_stock", 0.5, 0, 1, false, false, PATHS(conf_min_stock)},
    {"w2_stock_min", 1.5, 0, 1000, false, false, PATHS(w2_stock_min)},
    {"hit_rate.pinned", 0.05, 0, 1, true, false, PATHS(hit_rate.pinned)},
    {"hit_rate.stock", 0.03, 0, 1, true, false, PATHS(hit_rate.stock)},
    {"invented_floor", 2e-4, 0, 1, true, false, PATHS(invented_floor)},
    {"rate_prior_looks", 500.0, 0, 1000000, true, false, PATHS(rate_prior_looks)},
    {"w1_scale", 0.4, 0, 1000, false, false, PATHS(w1_scale)},
    {"w1_cap", 4.0, 0, 1000, false, false, PATHS(w1_cap)},
    {"w1_hi_bonus", 0.5, 0, 1000, false, false, PATHS(w1_hi_bonus)},
    {"sure_body", 0.95, 0, 1, false, false, PATHS(sure_body)},
    {"colour_segment_cap", 6.0, 0, 1000, false, false, PATHS(colour_segment_cap)},
    {"discover_confidence", 0.8, 0, 1, false, false, PATHS(discover_confidence)},
    {"discover_min_looks", 12, 0, 1000000, false, true, PATHS(discover_min_looks)},
    {"discover_min_segments", 4, 0, 1000000, false, true, PATHS(discover_min_segments)},
    {"discover_colour", 3.0, 0, 1000, false, false, PATHS(discover_colour)},
    {"discover_max_explained", 0.3, 0, 1, false, false, PATHS(discover_max_explained)},
    {"discover_digit_ratio", 0.5, 0, 1000, false, false, PATHS(discover_digit_ratio)},
    {"discover_other_team_share", 0.25, 0, 1000, false, false, PATHS(discover_other_team_share)},
    {"discover_rounds", 6, 0, 100, false, true, PATHS(discover_rounds)},
    {"replace_max_stay_s", 60.0, 0, 86400, false, false, PATHS(replace_max_stay_s)},
    {"node_min", 0.5, 0, 1, false, false, PATHS(node_min)},
    {"same_stay_g50_s", 35.0, 0, 3600, false, false, PATHS(same_stay_g50_s)},
    {"same_stay_slope_s", 7.0, 0, 3600, true, false, PATHS(same_stay_slope_s)},
    {"bridge_min", 0.45, 0, 1, false, false, PATHS(bridge_min)},
    {"extend_min", 0.7, 0, 1, false, false, PATHS(extend_min)},
    {"snap_start_s", 22.0, 0, 3600, false, false, PATHS(snap_start_s)},
    {"exit_lag_s", 3.5, 0, 3600, false, false, PATHS(exit_lag_s)},
    {"exit_entry_after_s", 1.0, 0, 3600, false, false, PATHS(exit_entry_after_s)},
    {"min_shift_s", 3.0, 0, 3600, false, false, PATHS(min_shift_s)},
};

// The solver's section alone, copied, so that a case can change it.
YAML::Node Section(const YAML::Node& baseline) {
  YAML::Node root;
  root["shifts"]["solver"] = YAML::Clone(baseline["shifts"]["solver"]);
  return root;
}
// The map a block's key stands in, and the key's last name: `hit_rate.stock` stands in the map `hit_rate`.
std::pair<YAML::Node, std::string> Place(YAML::Node root, const char* block, const std::string& key) {
  YAML::Node map = root["shifts"]["solver"][block];
  const size_t point = key.find('.');
  if (point == std::string::npos)
    return {map, key};
  return {map[key.substr(0, point)], key.substr(point + 1)};
}

std::string Must(const std::string& name, const Key& key) {
  if (key.whole)
    return name + " must be a whole number from " + std::to_string(key.low) + " to " + std::to_string(key.high);
  if (key.above)
    return name + " must be a number above " + std::to_string(key.low) + " and at most " + std::to_string(key.high);
  return name + " must be a number from " + std::to_string(key.low) + " to " + std::to_string(key.high);
}

void TheBlock(const YAML::Node& baseline, const char* block, const std::vector<Key>& keys) {
  const auto resolve = [block](const YAML::Node& root) {
    return std::string(block) == "front" ? ResolveSolverFrontSettings(root).status()
                                         : ResolveSolverPathsSettings(root).status();
  };
  const auto value = [block](const YAML::Node& root, const Key& key) {
    return std::string(block) == "front" ? key.front(Take(ResolveSolverFrontSettings(root), "the front block"))
                                         : key.paths(Take(ResolveSolverPathsSettings(root), "the paths block"));
  };
  for (const Key& key : keys) {
    const std::string name = std::string("shifts.solver.") + block + "." + key.name;
    // The baseline's value is the measured program's.
    Expect(value(baseline, key) == key.value, name + " is what the measured program ran with");

    // Without the key.
    {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first.remove(place.second);
      Expect(Refuses(resolve(root), name + " is missing"), name + " is missing");
    }
    const auto with = [&](const std::string& text) {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first[place.second] = text;
      return root;
    };
    // What is no number, or is one that two versions of YAML read apart.
    for (const char* text :
         {"x",
          "-1",
          "+1",
          "1e3",
          "2e-4",
          ".5",
          "5.",
          "1,5",
          "0x10",
          "1 ",
          " 1",
          "1.5.2",
          "007",
          "01",
          "00.5",
          "1_000",
          "~",
          "",
          "true",
          "1234567890",
          "0.1234567890",
          "inf",
          "nan",
          "123456789012345678901234567890",
          "0.123456789012345678901234567890"})
      Expect(Refuses(resolve(with(text)), Must(name, key)), name + " as '" + text + "' is refused");
    // A list and a map are no number.
    {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first[place.second] = YAML::Load("[1, 2]");
      Expect(Refuses(resolve(root), Must(name, key)), name + " as a list is refused");
      place.first[place.second] = YAML::Load("{a: 1}");
      Expect(Refuses(resolve(root), Must(name, key)), name + " as a map is refused");
    }
    // The range: its lowest and its highest, and just outside.
    const std::string low = std::to_string(key.low), high = std::to_string(key.high);
    if (key.above || (key.whole && key.low > 0)) {
      Expect(
          Refuses(resolve(with(key.whole ? std::to_string(key.low - 1) : low)), Must(name, key)),
          name + " at the lowest that is refused");
    } else {
      Expect(resolve(with(low)).ok(), name + " takes its lowest");
      Expect(value(with(low), key) == key.low, name + " reads its lowest");
    }
    Expect(resolve(with(high)).ok() && value(with(high), key) == key.high, name + " takes its highest");
    Expect(Refuses(resolve(with(std::to_string(key.high + 1))), Must(name, key)), name + " above its highest");
    if (key.whole) {
      Expect(Refuses(resolve(with("2.0")), Must(name, key)), name + " takes no fraction");
      Expect(Refuses(resolve(with("2.5")), Must(name, key)), name + " takes no half");
      Expect(resolve(with(std::to_string(key.low))).ok(), name + " takes its lowest whole number");
      Expect(value(with("17"), key) == 17, name + " reads a whole number");
    } else {
      Expect(Refuses(resolve(with(high + ".000000001")), Must(name, key)), name + " a little above its highest");
      Expect(value(with("0.125"), key) == 0.125, name + " reads a fraction");
      Expect(value(with("0.000000001"), key) == 1e-9, name + " reads nine decimals");
      Expect(value(with("1"), key) == 1.0, name + " reads a whole number");
      Expect(value(with("1.0"), key) == 1.0, name + " reads a whole number with a point");
      Expect(value(with("0.65"), key) == 0.65, name + " reads 0.65 as the nearest number to it");
    }
  }
  // Without the block, and with something else in its place: the block's first key is missing.
  const std::string first =
      std::string("shifts.solver.") + block + (std::string(block) == "front" ? ".readers" : ".iou_cut");
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"].remove(block);
    Expect(Refuses(resolve(root), first + " is missing"), std::string("Without the block ") + block);
    root["shifts"]["solver"][block] = "text";
    Expect(Refuses(resolve(root), first + " is missing"), std::string("With text for the block ") + block);
    root["shifts"]["solver"][block] = YAML::Load("[1, 2]");
    Expect(Refuses(resolve(root), first + " is missing"), std::string("With a list for the block ") + block);
  }
  Expect(Refuses(resolve(YAML::Node()), first + " is missing"), "Without anything");
  Expect(Refuses(resolve(YAML::Load("shifts: 3")), first + " is missing"), "With a number for the section");
  Expect(Refuses(resolve(YAML::Load("shifts: {solver: 3}")), first + " is missing"), "With a number for the solver");
  Expect(Refuses(resolve(YAML::Load("[shifts]")), first + " is missing"), "With a list for everything");
}

void TheLists(const YAML::Node& baseline) {
  const SolverFrontSettings front = Take(ResolveSolverFrontSettings(baseline), "the front block");
  Expect(front.readers == std::vector<std::string>({"stock"}), "The stock reader alone is in use");
  Expect(front.rules == std::vector<std::string>({"torso", "band"}), "Both bands, the torso first");
  const auto with = [&](const char* key, const char* yaml) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["front"][key] = YAML::Load(yaml);
    return root;
  };
  const std::string readers =
      "shifts.solver.front.readers must be a list of the readers in use, in order: one or both of stock and pinned, "
      "each once";
  const std::string rules =
      "shifts.solver.front.rules must be a list of the bands a reader's text may come from, in order: one or more "
      "names, each once";
  for (const char* yaml :
       {"[]",
        "stock",
        "[stock, stock]",
        "[stock, other]",
        "[other]",
        "[[stock]]",
        "[pinned, stock, pinned]",
        "{stock: 1}",
        "[\"\"]",
        "[stock, ~]",
        "[Stock]",
        "[stock, \"\"]"})
    Expect(
        Refuses(ResolveSolverFrontSettings(with("readers", yaml)).status(), readers),
        std::string("Readers as ") + yaml + " are refused");
  Expect(
      Take(ResolveSolverFrontSettings(with("readers", "[pinned, stock]")), "both readers").readers ==
          std::vector<std::string>({"pinned", "stock"}),
      "Both readers, in the order given");
  Expect(
      Take(ResolveSolverFrontSettings(with("readers", "[stock, pinned]")), "both readers").readers ==
          std::vector<std::string>({"stock", "pinned"}),
      "And in the other order");
  Expect(
      Take(ResolveSolverFrontSettings(with("readers", "[pinned]")), "one reader").readers ==
          std::vector<std::string>({"pinned"}),
      "The second reader alone");
  for (const char* yaml :
       {"[]", "band", "[band, band]", "[[band]]", "{band: 1}", "[\"\"]", "[band, torso, band]", "[band, ~]"})
    Expect(
        Refuses(ResolveSolverFrontSettings(with("rules", yaml)).status(), rules),
        std::string("Rules as ") + yaml + " are refused");
  Expect(
      Take(ResolveSolverFrontSettings(with("rules", "[band]")), "one band").rules == std::vector<std::string>({"band"}),
      "One band");
  Expect(
      Take(ResolveSolverFrontSettings(with("rules", "[chest, back, legs]")), "three bands").rules ==
          std::vector<std::string>({"chest", "back", "legs"}),
      "A band has any name");
  for (const char* key : {"readers", "rules"}) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["front"].remove(key);
    Expect(
        Refuses(ResolveSolverFrontSettings(root).status(), std::string("shifts.solver.front.") + key + " is missing"),
        std::string("Without ") + key);
  }
  // A map of readers that is something else: its first reader is missing.
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["front"]["min_confidence"] = "0.8";
    Expect(
        Refuses(ResolveSolverFrontSettings(root).status(), "shifts.solver.front.min_confidence.pinned is missing"),
        "A number where each reader has one");
    root = Section(baseline);
    root["shifts"]["solver"]["paths"]["hit_rate"] = YAML::Load("[0.05, 0.03]");
    Expect(
        Refuses(ResolveSolverPathsSettings(root).status(), "shifts.solver.paths.hit_rate.pinned is missing"),
        "A list where each reader has a number");
  }
  // The first fault is the one that is told.
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["paths"]["p_other"] = "x";
    root["shifts"]["solver"]["paths"].remove("min_shift_s");
    Expect(
        Refuses(ResolveSolverPathsSettings(root).status(), "shifts.solver.paths.p_other must be a number from 0 to 1"),
        "Of two faults the first is told");
  }

  SolverByReader each;
  each.pinned = 0.25;
  each.stock = 0.75;
  Expect(
      each.Of("pinned") == 0.25 && each.Of("stock") == 0.75 && each.Of("other") == 0.0 && each.Of("") == 0.0,
      "A value for each of the two readers, and none for another");
  Expect(
      std::string(kSolverStockReader) == "stock" && std::string(kSolverPinnedReader) == "pinned",
      "The two readers' names");
}

void TheModel(const YAML::Node& baseline) {
  Expect(Take(ResolveSolverModelId(baseline), "the model's id") == "solver-v1", "The baseline names solver-v1");
  Expect(Refuses(ResolveSolverModelId(YAML::Node()).status(), "shifts.solver.model is missing"), "No model named");
  Expect(
      Refuses(
          ResolveSolverModelId(YAML::Load("shifts: {solver: {front: {}}}")).status(), "shifts.solver.model is missing"),
      "A solver section without a model");
  Expect(
      Refuses(ResolveSolverModelId(YAML::Load("shifts: {solver: [model]}")).status(), "shifts.solver.model is missing"),
      "A list for the solver section");
  for (const char* yaml :
       {"shifts: {solver: {model: [a]}}",
        "shifts: {solver: {model: {a: b}}}",
        "shifts: {solver: {model: \"\"}}",
        "shifts: {solver: {model: }}"})
    Expect(
        Refuses(
            ResolveSolverModelId(YAML::Load(yaml)).status(), "shifts.solver.model must be the id of a solver model"),
        std::string("A model named as in ") + yaml);
  Expect(
      Take(ResolveSolverModelId(YAML::Load("shifts: {solver: {model: other-7}}")), "another id") == "other-7",
      "Any text is an id here; whether the build holds it is the model's to say");
}

// ---- `shifts.solver.presence`: decoder P.

// One number of the block: its key, what the measured program ran with, and what the resolver takes for it.
struct PresenceKey {
  const char* name;
  double value;
  int low, high;
  bool above; // the lowest itself is refused
  bool whole; // a whole number
  std::function<double(const SolverPresenceSettings&)> get;
};
#define PRESENCE(member) [](const SolverPresenceSettings& s) { return static_cast<double>(s.member); }

const std::vector<PresenceKey> kPresence = {
    {"chain_gap_s", 5.0, 0, 3600, false, false, PRESENCE(chain_gap_s)},
    {"contest_margin_s", 5.0, 0, 3600, false, false, PRESENCE(contest_margin_s)},
    {"colour_sighting_cap", 6.0, 0, 1000, false, false, PRESENCE(colour_sighting_cap)},
    {"shift_mean_s", 82.0, 0, 3600, true, false, PRESENCE(shift_mean_s)},
    {"shift_phases", 3, 1, 100, false, true, PRESENCE(shift_phases)},
    {"rest_phases", 5, 1, 100, false, true, PRESENCE(rest_phases)},
    {"skaters_on", 5, 1, 100, false, true, PRESENCE(skaters_on)},
    {"boundary_at_stoppage", 0.8, 0, 1, false, false, PRESENCE(boundary_at_stoppage)},
    {"switch_cap", 0.5, 0, 1, false, false, PRESENCE(switch_cap)},
    {"period_lead_s", 30.0, 0, 3600, false, false, PRESENCE(period_lead_s)},
    {"period_tail_s", 10.0, 0, 3600, false, false, PRESENCE(period_tail_s)},
    {"price_iterations", 30, 1, 1000, false, true, PRESENCE(price_iterations)},
    {"price_step", 1.0, 0, 1000, false, false, PRESENCE(price_step)},
    {"price_step_halves_after", 20.0, 0, 1000000, true, false, PRESENCE(price_step_halves_after)},
    {"price_min_stretch_s", 10.0, 0, 3600, false, false, PRESENCE(price_min_stretch_s)},
    {"sync_beta", 3.0, 0, 1000, false, false, PRESENCE(sync_beta)},
    {"sync_window_s", 6, 0, 60, false, true, PRESENCE(sync_window_s)},
    {"sync_damping", 0.5, 0, 1, false, false, PRESENCE(sync_damping)},
    {"player_prior_sightings", 5.0, 0, 1000000, true, false, PRESENCE(player_prior_sightings)},
    {"mate_weight", 0.8, 0, 1000, false, false, PRESENCE(mate_weight)},
    {"mate_clip", 3.0, 0, 1000, false, false, PRESENCE(mate_clip)},
    {"mate_smoothing_s", 60.0, 0, 86400, false, false, PRESENCE(mate_smoothing_s)},
    {"mate_source_min_sightings", 10.0, 0, 1000000, false, false, PRESENCE(mate_source_min_sightings)},
    {"mate_rounds", 2, 0, 10, false, true, PRESENCE(mate_rounds)},
    {"mate_damping", 0.5, 0, 1, false, false, PRESENCE(mate_damping)},
    {"on_threshold", 0.45, 0, 1, false, false, PRESENCE(on_threshold)},
};

// The block's two pairs of bounds: the key, what the measured program ran with, what an end may be, and the
// member.
struct PresenceBounds {
  const char* name;
  double low_value, high_value;
  int low, high;
  bool above; // an end of 0 is refused, and so a minus sign
  SolverPresenceSettings::Bounds SolverPresenceSettings::*member;
};
const std::vector<PresenceBounds> kPresenceBounds = {
    {"price_bounds", -3.0, 20.0, -1000, 1000, false, &SolverPresenceSettings::price_bounds},
    {"player_multiplier_bounds", 0.1, 4.0, 0, 1000, true, &SolverPresenceSettings::player_multiplier_bounds},
};

void ThePresenceBlock(const YAML::Node& baseline) {
  // Each key the baseline holds under the block has its row above: none is unread.
  Expect(
      baseline["shifts"]["solver"]["presence"].size() == kPresence.size() + kPresenceBounds.size(),
      "The presence block holds its twenty-six numbers and two pairs of bounds, and nothing else");
  const auto resolve = [](const YAML::Node& root) { return ResolveSolverPresenceSettings(root).status(); };
  const auto settings = [](const YAML::Node& root) {
    return Take(ResolveSolverPresenceSettings(root), "the presence block");
  };
  const auto with_yaml = [&](const std::string& key, const std::string& yaml) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["presence"][key] = YAML::Load(yaml);
    return root;
  };
  const auto with = [&](const std::string& key, const std::string& text) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["presence"][key] = text;
    return root;
  };
  const auto without = [&](const std::string& key) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["presence"].remove(key);
    return root;
  };
  // What is no number, or is one that two versions of YAML read apart.
  const std::vector<const char*> no_numbers = {
      "x",
      "-1",
      "+1",
      "1e3",
      "2e-4",
      ".5",
      "5.",
      "1,5",
      "0x10",
      "1 ",
      " 1",
      "1.5.2",
      "007",
      "01",
      "00.5",
      "1_000",
      "~",
      "",
      "true",
      "1234567890",
      "0.1234567890",
      "inf",
      "nan",
      "123456789012345678901234567890",
      "0.123456789012345678901234567890"};

  for (const PresenceKey& key : kPresence) {
    const std::string name = std::string("shifts.solver.presence.") + key.name;
    const std::string must =
        Must(name, Key{key.name, key.value, key.low, key.high, key.above, key.whole, nullptr, nullptr});
    const auto value = [&](const YAML::Node& root) { return key.get(settings(root)); };
    Expect(value(baseline) == key.value, name + " is what the measured program ran with");
    Expect(Refuses(resolve(without(key.name)), name + " is missing"), name + " is missing");
    for (const char* text : no_numbers)
      Expect(Refuses(resolve(with(key.name, text)), must), name + " as '" + text + "' is refused");
    Expect(Refuses(resolve(with_yaml(key.name, "[1, 2]")), must), name + " as a list is refused");
    Expect(Refuses(resolve(with_yaml(key.name, "{a: 1}")), must), name + " as a map is refused");
    // The range: its lowest and its highest, and just outside.
    const std::string low = std::to_string(key.low), high = std::to_string(key.high);
    if (key.above || (key.whole && key.low > 0)) {
      Expect(
          Refuses(resolve(with(key.name, key.whole ? std::to_string(key.low - 1) : low)), must),
          name + " at the lowest that is refused");
    } else {
      Expect(resolve(with(key.name, low)).ok() && value(with(key.name, low)) == key.low, name + " takes its lowest");
    }
    Expect(resolve(with(key.name, high)).ok() && value(with(key.name, high)) == key.high, name + " takes its highest");
    Expect(Refuses(resolve(with(key.name, std::to_string(key.high + 1))), must), name + " above its highest");
    if (key.whole) {
      Expect(Refuses(resolve(with(key.name, "2.0")), must), name + " takes no fraction");
      Expect(Refuses(resolve(with(key.name, "2.5")), must), name + " takes no half");
      Expect(
          resolve(with(key.name, low)).ok() && value(with(key.name, low)) == key.low,
          name + " takes its lowest whole number");
      Expect(value(with(key.name, "7")) == 7, name + " reads a whole number");
    } else {
      Expect(Refuses(resolve(with(key.name, high + ".000000001")), must), name + " a little above its highest");
      Expect(value(with(key.name, "0.125")) == 0.125, name + " reads a fraction");
      Expect(value(with(key.name, "0.000000001")) == 1e-9, name + " reads nine decimals");
      Expect(value(with(key.name, "1")) == 1.0, name + " reads a whole number");
      Expect(value(with(key.name, "1.0")) == 1.0, name + " reads a whole number with a point");
      Expect(value(with(key.name, "0.65")) == 0.65, name + " reads 0.65 as the nearest number to it");
    }
  }

  // The two pairs of bounds: a list of two numbers, the lower first.
  for (const PresenceBounds& key : kPresenceBounds) {
    const std::string name = std::string("shifts.solver.presence.") + key.name;
    const std::string must = name +
        (key.above
             ? " must be a list of two numbers above 0 and at most " + std::to_string(key.high)
             : " must be a list of two numbers from " + std::to_string(key.low) + " to " + std::to_string(key.high)) +
        ", the lower first";
    const auto bounds = [&](const YAML::Node& root) { return settings(root).*key.member; };
    Expect(
        bounds(baseline).low == key.low_value && bounds(baseline).high == key.high_value,
        name + " is what the measured program ran with");
    Expect(Refuses(resolve(without(key.name)), name + " is missing"), name + " is missing");
    for (const char* yaml :
         {"3",
          "[]",
          "[1]",
          "[1, 2, 3]",
          "{low: 1, high: 2}",
          "[[1], 2]",
          "[1, [2]]",
          "[1, {a: 2}]",
          "[x, 2]",
          "[1, x]",
          "[~, 2]",
          "[1, ~]",
          "[1e0, 2]",
          "[1, 2e0]",
          "[+1, 2]",
          "[01, 2]",
          "[1, 2.]",
          "[.5, 2]",
          "[\"\", 2]",
          "[--1, 2]",
          "[1-, 2]",
          "[\"- 1\", 2]",
          "[\"-\", 2]",
          "[2, 1]",
          "[1, 0.999999999]",
          "[1, 1001]",
          "[1, 1000.000000001]",
          "[1001, 1001]"})
      Expect(Refuses(resolve(with_yaml(key.name, yaml)), must), name + " as " + yaml + " is refused");
    Expect(
        bounds(with_yaml(key.name, "[1, 2]")).low == 1.0 && bounds(with_yaml(key.name, "[1, 2]")).high == 2.0,
        name + " reads the lower bound first");
    Expect(
        bounds(with_yaml(key.name, "[0.125, 0.125]")).low == 0.125 &&
            bounds(with_yaml(key.name, "[0.125, 0.125]")).high == 0.125,
        name + " takes two bounds that are one number");
    Expect(
        bounds(with_yaml(key.name, "[0.000000001, 1000]")).low == 1e-9 &&
            bounds(with_yaml(key.name, "[0.000000001, 1000]")).high == 1000.0,
        name + " takes its highest, and nine decimals");
    if (key.above) {
      // No bound of 0, and so none below it.
      for (const char* yaml : {"[0, 2]", "[0, 0]", "[0.0, 2]", "[-1, 2]", "[-0.1, 4]", "[-2, -1]", "[-0, 2]"})
        Expect(Refuses(resolve(with_yaml(key.name, yaml)), must), name + " as " + yaml + " is refused");
    } else {
      // Bounds below 0 are written with a minus sign.
      Expect(
          bounds(with_yaml(key.name, "[-1000, -0.5]")).low == -1000.0 &&
              bounds(with_yaml(key.name, "[-1000, -0.5]")).high == -0.5,
          name + " takes its lowest, and two bounds below 0");
      Expect(
          bounds(with_yaml(key.name, "[0, 0]")).low == 0.0 && bounds(with_yaml(key.name, "[-0, 0]")).high == 0.0,
          name + " takes 0 for both");
      for (const char* yaml : {"[-1001, 0]", "[-1000.000000001, 0]", "[-0.5, -1]", "[0, -1]", "[-1, -1001]"})
        Expect(Refuses(resolve(with_yaml(key.name, yaml)), must), name + " as " + yaml + " is refused");
    }
  }

  // Without the block, and with something else in its place: the block's first key is missing.
  const std::string first = "shifts.solver.presence.chain_gap_s is missing";
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"].remove("presence");
    Expect(Refuses(resolve(root), first), "Without the block presence");
    root["shifts"]["solver"]["presence"] = "text";
    Expect(Refuses(resolve(root), first), "With text for the block presence");
    root["shifts"]["solver"]["presence"] = YAML::Load("[1, 2]");
    Expect(Refuses(resolve(root), first), "With a list for the block presence");
  }
  Expect(Refuses(resolve(YAML::Node()), first), "Without anything, for the presence block");
  Expect(
      Refuses(resolve(YAML::Load("shifts: {solver: 3}")), first),
      "With a number for the solver, for the presence block");

  // The first fault is the one that is told, whichever kind of key it is in.
  const auto faults = [&](std::initializer_list<std::pair<const char*, const char*>> changed) {
    YAML::Node root = Section(baseline);
    for (const auto& [key, yaml] : changed)
      root["shifts"]["solver"]["presence"][key] = YAML::Load(yaml);
    return resolve(root);
  };
  const std::string price =
      "shifts.solver.presence.price_bounds must be a list of two numbers from -1000 to 1000, the lower first";
  const std::string multiplier =
      "shifts.solver.presence.player_multiplier_bounds must be a list of two numbers above 0 and at most 1000, the "
      "lower first";
  Expect(
      Refuses(
          faults({{"price_min_stretch_s", "x"}, {"price_bounds", "[2, 1]"}}),
          "shifts.solver.presence.price_min_stretch_s must be a number from 0 to 3600"),
      "A number before the first pair is told before the pair");
  Expect(
      Refuses(faults({{"price_bounds", "[2, 1]"}, {"sync_beta", "x"}}), price),
      "The first pair is told before a number after it");
  Expect(
      Refuses(faults({{"price_bounds", "[2, 1]"}, {"player_multiplier_bounds", "[2, 1]"}}), price),
      "And before the second pair");
  Expect(
      Refuses(
          faults({{"player_prior_sightings", "0"}, {"player_multiplier_bounds", "[2, 1]"}}),
          "shifts.solver.presence.player_prior_sightings must be a number above 0 and at most 1000000"),
      "A number between the pairs is told before the second pair");
  Expect(
      Refuses(faults({{"player_multiplier_bounds", "[2, 1]"}, {"on_threshold", "2"}}), multiplier),
      "The second pair is told before a number after it");
  Expect(
      Refuses(faults({{"on_threshold", "2"}}), "shifts.solver.presence.on_threshold must be a number from 0 to 1"),
      "And the last number where both pairs are sound");
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["presence"].remove("price_bounds");
    root["shifts"]["solver"]["presence"].remove("chain_gap_s");
    Expect(Refuses(resolve(root), first), "A missing number before a missing pair");
  }
}

// ---- Decoder L's block: its plain numbers as the blocks above, and what is read apart: a number with a
// sign and two lists of two numbers.

struct LineupKey {
  const char* name;
  double value;
  int low, high;
  bool above; // the lowest itself is refused
  bool whole; // a whole number
  std::function<double(const SolverLineupSettings&)> get;
};
#define LINEUP(member) [](const SolverLineupSettings& s) { return static_cast<double>(s.member); }

const std::vector<LineupKey> kLineup = {
    {"step_seconds", 1.9, 0, 3600, false, false, LINEUP(step_seconds)},
    {"pre_period_s", 20.0, 0, 3600, false, false, LINEUP(pre_period_s)},
    {"stop_change_after_s", 1.0, 0, 3600, false, false, LINEUP(stop_change_after_s)},
    {"fly_enter_ref", 0.0035, 0, 1, true, false, LINEUP(fly_enter_ref)},
    {"fly_burst_bonus", 2.0, 0, 1000, false, false, LINEUP(fly_burst_bonus)},
    {"fly_burst_window_s", 10.0, 0, 3600, false, false, LINEUP(fly_burst_window_s)},
    {"rest_at_period_start_s", 150.0, 0, 3600, false, false, LINEUP(rest_at_period_start_s)},
    {"line_weight", 0.05, 0, 1000, false, false, LINEUP(line_weight)},
    {"line_smooth_s", 30.0, 0, 3600, true, false, LINEUP(line_smooth_s)},
    {"line_clip", 2.0, 0, 1000, false, false, LINEUP(line_clip)},
    {"line_min_evidence", 0.01, 0, 1000, false, false, LINEUP(line_min_evidence)},
    {"confuse_sub.pinned", 0.044, 0, 1, false, false, LINEUP(confuse_sub.pinned)},
    {"confuse_sub.stock", 0.019, 0, 1, false, false, LINEUP(confuse_sub.stock)},
    {"confuse_trunc.pinned", 0.10, 0, 1, false, false, LINEUP(confuse_trunc.pinned)},
    {"confuse_trunc.stock", 0.11, 0, 1, false, false, LINEUP(confuse_trunc.stock)},
    {"bg_share_two_digit", 0.1, 0, 1, false, false, LINEUP(bg_share_two_digit)},
    {"bg_share_weak", 0.5, 0, 1, false, false, LINEUP(bg_share_weak)},
    {"bg_floor", 2e-4, 0, 1, true, false, LINEUP(bg_floor)},
    {"rate_prior_instants", 100.0, 0, 1000000, true, false, LINEUP(rate_prior_instants)},
    {"silence_weight", 0.5, 0, 1000, false, false, LINEUP(silence_weight)},
    {"silence_shape", 4.0, 0, 1000, true, false, LINEUP(silence_shape)},
    {"max_skaters", 20, 5, 25, false, true, LINEUP(max_skaters)},
};

void TheLineup(const YAML::Node& baseline) {
  const char* block = "lineup";
  const auto resolve = [](const YAML::Node& root) { return ResolveSolverLineupSettings(root).status(); };
  const auto read = [](const YAML::Node& root) { return Take(ResolveSolverLineupSettings(root), "the lineup block"); };
  // Each key the baseline holds under the block is read here: none is unread.
  size_t held = 0;
  for (const auto& entry : baseline["shifts"]["solver"][block])
    held += entry.second.IsMap() ? entry.second.size() : 1;
  Expect(
      held == kLineup.size() + 3 && kLineup.size() == 22,
      "The lineup block holds its 22 plain numbers, one number with a sign and two lists, and nothing else");

  for (const LineupKey& key : kLineup) {
    const std::string name = std::string("shifts.solver.lineup.") + key.name;
    const Key as = {key.name, key.value, key.low, key.high, key.above, key.whole, nullptr, nullptr};
    // The baseline's value is the measured program's.
    Expect(key.get(read(baseline)) == key.value, name + " is what the measured program ran with");
    {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first.remove(place.second);
      Expect(Refuses(resolve(root), name + " is missing"), name + " is missing");
    }
    const auto with = [&](const std::string& text) {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first[place.second] = text;
      return root;
    };
    for (const char* text : {"x",    "-1",  "+1",    "1e3",        "2e-4",         ".5",   "5.",    "1,5", "0x10",
                             "1 ",   " 1",  "1.5.2", "007",        "01",           "00.5", "1_000", "~",   "",
                             "true", "inf", "nan",   "1234567890", "0.1234567890", "-0",   "-2"})
      Expect(Refuses(resolve(with(text)), Must(name, as)), name + " as '" + text + "' is refused");
    {
      YAML::Node root = Section(baseline);
      auto place = Place(root, block, key.name);
      place.first[place.second] = YAML::Load("[1, 2]");
      Expect(Refuses(resolve(root), Must(name, as)), name + " as a list is refused");
      place.first[place.second] = YAML::Load("{a: 1}");
      Expect(Refuses(resolve(root), Must(name, as)), name + " as a map is refused");
    }
    const std::string low = std::to_string(key.low), high = std::to_string(key.high);
    if (key.above || (key.whole && key.low > 0)) {
      Expect(
          Refuses(resolve(with(key.whole ? std::to_string(key.low - 1) : low)), Must(name, as)),
          name + " at the lowest that is refused");
    } else {
      Expect(resolve(with(low)).ok() && key.get(read(with(low))) == key.low, name + " takes its lowest");
    }
    Expect(resolve(with(high)).ok() && key.get(read(with(high))) == key.high, name + " takes its highest");
    Expect(Refuses(resolve(with(std::to_string(key.high + 1))), Must(name, as)), name + " above its highest");
    if (key.whole) {
      Expect(Refuses(resolve(with("7.0")), Must(name, as)), name + " takes no fraction");
      Expect(Refuses(resolve(with("7.5")), Must(name, as)), name + " takes no half");
      Expect(key.get(read(with(low))) == key.low, name + " takes its lowest whole number");
      Expect(key.get(read(with("17"))) == 17, name + " reads a whole number");
    } else {
      Expect(Refuses(resolve(with(high + ".000000001")), Must(name, as)), name + " a little above its highest");
      Expect(key.get(read(with("0.125"))) == 0.125, name + " reads a fraction");
      Expect(key.get(read(with("0.000000001"))) == 1e-9, name + " reads nine decimals");
      Expect(key.get(read(with("1"))) == 1.0 && key.get(read(with("1.0"))) == 1.0, name + " reads a whole number");
      Expect(key.get(read(with("0.65"))) == 0.65, name + " reads 0.65 as the nearest number to it");
    }
  }

  const auto with = [&](const char* key, const char* yaml) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"][block][key] = YAML::Load(yaml);
    return root;
  };
  const auto without = [&](const char* key) {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"][block].remove(key);
    return root;
  };

  // The one number with a sign: what a swap on the fly costs more, which the measured program has below 0.
  {
    const std::string name = "shifts.solver.lineup.fly_extra_cost";
    const std::string must = name + " must be a number from -1000 to 1000";
    Expect(read(baseline).fly_extra_cost == -2.0, name + " is what the measured program ran with");
    Expect(Refuses(resolve(without("fly_extra_cost")), name + " is missing"), name + " is missing");
    for (const char* text :
         {"x",
          "+1",
          "1e3",
          "-1e3",
          "- 2",
          "--2",
          "-",
          "\"\"",
          "-.5",
          "-5.",
          "5.",
          ".5",
          "-01",
          "-007",
          "~",
          "true",
          "-inf",
          "nan",
          "-x",
          "2-",
          "1-2",
          "-1,5",
          "-1001",
          "1001",
          "-1000.000000001",
          "1000.000000001",
          "-1234567890",
          "-0.1234567890",
          "[1, 2]",
          "{a: 1}",
          "[-2]"})
      Expect(Refuses(resolve(with("fly_extra_cost", text)), must), name + " as " + text + " is refused");
    const std::vector<std::pair<const char*, double>> taken = {
        {"-1000", -1000.0},
        {"1000", 1000.0},
        {"0", 0.0},
        {"-0", 0.0},
        {"-2.5", -2.5},
        {"2.5", 2.5},
        {"-0.125", -0.125},
        {"-0.000000001", -1e-9},
        {"-1000.0", -1000.0},
        {"-999.999999999", -999.999999999}};
    for (const auto& [text, value] : taken)
      Expect(read(with("fly_extra_cost", text)).fly_extra_cost == value, name + " reads " + text);
  }

  // The two lists of two numbers.
  struct List {
    const char* key;
    int high;
    double first, second;
    std::function<const double*(const SolverLineupSettings&)> get;
  };
  const std::vector<List> lists = {
      {"fly_exit_recent_s", 3600, 4.0, 8.0, [](const SolverLineupSettings& s) { return s.fly_exit_recent_s; }},
      {"fly_exit_recent_cost", 1000, 2.3, 1.0, [](const SolverLineupSettings& s) { return s.fly_exit_recent_cost; }}};
  for (const List& list : lists) {
    const char* key = list.key;
    const int high = list.high;
    const double first = list.first, second = list.second;
    const auto& get = list.get;
    const std::string name = std::string("shifts.solver.lineup.") + key;
    const std::string must = name + " must be a list of two numbers, each from 0 to " + std::to_string(high);
    const SolverLineupSettings settings = read(baseline);
    Expect(get(settings)[0] == first && get(settings)[1] == second, name + " is what the measured program ran with");
    Expect(Refuses(resolve(without(key)), name + " is missing"), name + " is missing");
    const std::string over = std::to_string(high + 1), top = std::to_string(high);
    for (const std::string& yaml :
         {std::string("4"),
          std::string("x"),
          std::string("[]"),
          std::string("[4]"),
          std::string("[4, 8, 9]"),
          std::string("{a: 4, b: 8}"),
          std::string("[x, 8]"),
          std::string("[4, x]"),
          std::string("[[4], 8]"),
          std::string("[4, [8]]"),
          std::string("[4, ~]"),
          std::string("[~, 8]"),
          std::string("[-1, 8]"),
          std::string("[4, -1]"),
          std::string("[4, 1e3]"),
          std::string("[4, 08]"),
          std::string("[4, .5]"),
          std::string("[4, 5.]"),
          std::string("[+4, 8]"),
          std::string("[4, \"\"]"),
          "[4, " + over + "]",
          "[" + over + ", 4]",
          "[4, " + top + ".000000001]",
          "[" + top + ".000000001, 4]",
          std::string("~")})
      Expect(Refuses(resolve(with(key, yaml.c_str())), must), name + " as " + yaml + " is refused");
    struct Taken {
      std::string yaml;
      double a, b;
    };
    const std::vector<Taken> taken = {
        {"[0, " + top + "]", 0.0, static_cast<double>(high)},
        {"[" + top + ", 0]", static_cast<double>(high), 0.0},
        {"[0.5, 0.125]", 0.5, 0.125},
        {"[7, 7]", 7.0, 7.0},
        {"[0.000000001, 1.0]", 1e-9, 1.0}};
    for (const Taken& one : taken) {
      const SolverLineupSettings read_back = read(with(key, one.yaml.c_str()));
      Expect(
          get(read_back)[0] == one.a && get(read_back)[1] == one.b,
          name + " reads " + one.yaml + ", the first number first");
    }
  }

  // The first fault in the order the keys are read is the one that is told, whichever kind of key has it.
  {
    const auto two = [&](const char* first, const char* first_yaml, const char* second, const char* second_yaml) {
      YAML::Node root = Section(baseline);
      root["shifts"]["solver"][block][first] = YAML::Load(first_yaml);
      root["shifts"]["solver"][block][second] = YAML::Load(second_yaml);
      return resolve(root);
    };
    const std::string signed_must = "shifts.solver.lineup.fly_extra_cost must be a number from -1000 to 1000";
    const std::string seconds_must =
        "shifts.solver.lineup.fly_exit_recent_s must be a list of two numbers, each from 0 to 3600";
    const std::string cost_must =
        "shifts.solver.lineup.fly_exit_recent_cost must be a list of two numbers, each from 0 to 1000";
    Expect(
        Refuses(
            two("fly_extra_cost", "x", "step_seconds", "x"),
            "shifts.solver.lineup.step_seconds must be a number from 0 to 3600"),
        "A plain number that is read before the signed one is told first");
    Expect(
        Refuses(
            two("fly_extra_cost", "x", "fly_enter_ref", "x"),
            "shifts.solver.lineup.fly_enter_ref must be a number above 0 and at most 1"),
        "And so the plain number just before it");
    Expect(
        Refuses(two("fly_extra_cost", "x", "fly_burst_bonus", "x"), signed_must),
        "The signed number before a plain one after it");
    Expect(Refuses(two("fly_extra_cost", "x", "fly_exit_recent_s", "x"), signed_must), "And before a list");
    Expect(
        Refuses(
            two("fly_exit_recent_s", "x", "fly_burst_window_s", "x"),
            "shifts.solver.lineup.fly_burst_window_s must be a number from 0 to 3600"),
        "A plain number before a list");
    Expect(
        Refuses(two("fly_exit_recent_s", "x", "rest_at_period_start_s", "x"), seconds_must),
        "A list before a plain number after it");
    Expect(
        Refuses(two("fly_exit_recent_s", "x", "fly_exit_recent_cost", "x"), seconds_must),
        "The first list before the second");
    Expect(
        Refuses(two("fly_exit_recent_cost", "x", "max_skaters", "x"), cost_must),
        "The second list before the last key");
    Expect(
        Refuses(
            two("max_skaters", "x", "silence_shape", "x"),
            "shifts.solver.lineup.silence_shape must be a number above 0 and at most 1000"),
        "And the last but one key before the last");
  }

  // A map of readers that is something else: its first reader is missing.
  Expect(
      Refuses(resolve(with("confuse_sub", "0.02")), "shifts.solver.lineup.confuse_sub.pinned is missing"),
      "A number where each reader has one");
  Expect(
      Refuses(resolve(with("confuse_trunc", "{pinned: 0.1}")), "shifts.solver.lineup.confuse_trunc.stock is missing"),
      "A map without the stock reader");

  // Without the block, and with something else in its place: the block's first key is missing.
  const std::string first = "shifts.solver.lineup.step_seconds is missing";
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"].remove(block);
    Expect(Refuses(resolve(root), first), "Without the lineup block");
    root["shifts"]["solver"][block] = "text";
    Expect(Refuses(resolve(root), first), "With text for the lineup block");
    root["shifts"]["solver"][block] = YAML::Load("[1, 2]");
    Expect(Refuses(resolve(root), first), "With a list for the lineup block");
  }
  Expect(Refuses(resolve(YAML::Node()), first), "Without anything, for decoder L");
  Expect(Refuses(resolve(YAML::Load("shifts: {solver: 3}")), first), "With a number for the solver, for decoder L");
}

// ---- `shifts.solver.vote` and `shifts.solver.suggest`: the vote of the three decoders, and a roster from
// the evidence alone.

// One number of either block: its key, what the measured program ran with, what the resolver takes for it,
// and how its block's resolver gives it.
struct VoteKey {
  const char* name;
  double value;
  int low, high;
  bool whole; // a whole number
  std::function<double(const SolverVoteSettings&)> vote;
  std::function<double(const SolverSuggestSettings&)> suggest;
};
#define VOTE(member) [](const SolverVoteSettings& s) { return static_cast<double>(s.member); }, nullptr
#define SUGGEST(member) nullptr, [](const SolverSuggestSettings& s) { return static_cast<double>(s.member); }

const std::vector<VoteKey> kVote = {
    {"votes_needed", 2, 1, 3, true, VOTE(votes_needed)},
    {"merge_gap_s", 3.0, 0, 3600, false, VOTE(merge_gap_s)},
    {"min_shift_s", 5.0, 0, 3600, false, VOTE(min_shift_s)},
    {"unnamed_min_s", 5.0, 0, 3600, false, VOTE(unnamed_min_s)},
};
const std::vector<VoteKey> kSuggest = {
    {"confidence", 0.8, 0, 1, false, SUGGEST(confidence)},
    {"chain_gap_s", 5.0, 0, 3600, false, SUGGEST(chain_gap_s)},
    {"min_reads", 2, 1, 1000, true, SUGGEST(min_reads)},
    {"contest_margin_s", 5.0, 0, 3600, false, SUGGEST(contest_margin_s)},
    {"min_looks", 40, 1, 1000000, true, SUGGEST(min_looks)},
    {"rounds", 50, 1, 1000, true, SUGGEST(rounds)},
    {"side_share", 0.7, 0, 1, false, SUGGEST(side_share)},
    {"min_sightings", 5, 1, 1000000, true, SUGGEST(min_sightings)},
    {"min_minutes", 4, 1, 1000000, true, SUGGEST(min_minutes)},
    {"weak_min_sightings", 10, 1, 1000000, true, SUGGEST(weak_min_sightings)},
    {"weak_min_minutes", 6, 1, 1000000, true, SUGGEST(weak_min_minutes)},
    {"max_shared", 0.4, 0, 1, false, SUGGEST(max_shared)},
};

void TheVoteOrTheSuggestion(const YAML::Node& baseline, const char* block, const std::vector<VoteKey>& keys) {
  const bool vote = std::string(block) == "vote";
  // Each key the baseline holds under the block has its row above: none is unread.
  Expect(
      baseline["shifts"]["solver"][block].size() == keys.size(),
      std::string("The block ") + block + " holds its numbers, each with a row here, and nothing else");
  const auto resolve = [vote](const YAML::Node& root) {
    return vote ? ResolveSolverVoteSettings(root).status() : ResolveSolverSuggestSettings(root).status();
  };
  const auto value = [vote](const YAML::Node& root, const VoteKey& key) {
    return vote ? key.vote(Take(ResolveSolverVoteSettings(root), "the vote block"))
                : key.suggest(Take(ResolveSolverSuggestSettings(root), "the suggest block"));
  };
  for (const VoteKey& key : keys) {
    const std::string name = std::string("shifts.solver.") + block + "." + key.name;
    const std::string must =
        Must(name, Key{key.name, key.value, key.low, key.high, false, key.whole, nullptr, nullptr});
    const auto with = [&](const std::string& text) {
      YAML::Node root = Section(baseline);
      root["shifts"]["solver"][block][key.name] = text;
      return root;
    };
    Expect(value(baseline, key) == key.value, name + " is what the measured program ran with");
    {
      YAML::Node root = Section(baseline);
      root["shifts"]["solver"][block].remove(key.name);
      Expect(Refuses(resolve(root), name + " is missing"), name + " is missing");
    }
    // What is no number, or is one that two versions of YAML read apart.
    for (const char* text :
         {"x",   "-1", "+1",   "1e3",   "2e-4", ".5", "5.",   "1,5",        "0x10",         "1 ",  " 1", "1.5.2",
          "007", "01", "00.5", "1_000", "~",    "",   "true", "1234567890", "0.1234567890", "inf", "nan"})
      Expect(Refuses(resolve(with(text)), must), name + " as '" + text + "' is refused");
    {
      YAML::Node root = Section(baseline);
      root["shifts"]["solver"][block][key.name] = YAML::Load("[1, 2]");
      Expect(Refuses(resolve(root), must), name + " as a list is refused");
      root["shifts"]["solver"][block][key.name] = YAML::Load("{a: 1}");
      Expect(Refuses(resolve(root), must), name + " as a map is refused");
    }
    // The range: its lowest and its highest, and just outside.
    const std::string low = std::to_string(key.low), high = std::to_string(key.high);
    Expect(resolve(with(low)).ok() && value(with(low), key) == key.low, name + " takes its lowest");
    Expect(resolve(with(high)).ok() && value(with(high), key) == key.high, name + " takes its highest");
    Expect(Refuses(resolve(with(std::to_string(key.high + 1))), must), name + " above its highest");
    if (key.whole) {
      Expect(Refuses(resolve(with(std::to_string(key.low - 1))), must), name + " below its lowest");
      Expect(Refuses(resolve(with("2.0")), must), name + " takes no fraction");
      Expect(Refuses(resolve(with("2.5")), must), name + " takes no half");
      Expect(value(with(std::to_string(key.low + 1)), key) == key.low + 1, name + " reads a whole number");
    } else {
      Expect(Refuses(resolve(with(high + ".000000001")), must), name + " a little above its highest");
      Expect(value(with("0.125"), key) == 0.125, name + " reads a fraction");
      Expect(value(with("0.000000001"), key) == 1e-9, name + " reads nine decimals");
      Expect(value(with("1"), key) == 1.0, name + " reads a whole number");
      Expect(value(with("1.0"), key) == 1.0, name + " reads a whole number with a point");
    }
  }
  // Without the block, and with something else in its place: the block's first key is missing.
  const std::string first = std::string("shifts.solver.") + block + "." + keys[0].name + " is missing";
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"].remove(block);
    Expect(Refuses(resolve(root), first), std::string("Without the block ") + block);
    root["shifts"]["solver"][block] = "text";
    Expect(Refuses(resolve(root), first), std::string("With text for the block ") + block);
    root["shifts"]["solver"][block] = YAML::Load("[1, 2]");
    Expect(Refuses(resolve(root), first), std::string("With a list for the block ") + block);
  }
  Expect(Refuses(resolve(YAML::Node()), first), std::string("Without anything, for the block ") + block);
  Expect(
      Refuses(resolve(YAML::Load("shifts: {solver: 3}")), first),
      std::string("With a number for the solver, for the block ") + block);
  // The first fault is the one that is told.
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"][block][keys[0].name] = "x";
    root["shifts"]["solver"][block].remove(keys.back().name);
    Expect(
        Refuses(
            resolve(root),
            Must(
                std::string("shifts.solver.") + block + "." + keys[0].name,
                Key{keys[0].name, keys[0].value, keys[0].low, keys[0].high, false, keys[0].whole, nullptr, nullptr})),
        std::string("Of two faults of the block ") + block + " the first is told");
  }
}

// The section whole: every block resolved, the first fault in the blocks' order, and the section's text.
void TheSection(const YAML::Node& baseline) {
  const SolverSettings settings = Take(ResolveSolverSettings(baseline), "the section");
  Expect(settings.model == "solver-v1", "The section's model");
  Expect(
      settings.front.readers == std::vector<std::string>({"stock"}) && settings.paths.iou_cut == 0.30 &&
          settings.presence.on_threshold == 0.45 && settings.lineup.max_skaters == 20 &&
          settings.vote.votes_needed == 2 && settings.suggest.min_looks == 40,
      "Every block of the section is resolved");
  // The text: every value a line, a key in a map with a point, a list's entry with its place, in the order
  // of the lines' bytes.
  size_t lines = 0;
  bool ordered = true;
  std::string before;
  for (size_t at = 0; at < settings.text.size();) {
    const size_t end = settings.text.find('\n', at);
    const std::string line = settings.text.substr(at, end - at);
    ordered = ordered && before < line && line.find('=') != std::string::npos;
    before = line;
    ++lines;
    at = end + 1;
  }
  size_t values = 1; // the model
  for (const char* block : {"front", "paths", "presence", "lineup", "vote", "suggest"})
    for (const auto& entry : baseline["shifts"]["solver"][block])
      values += entry.second.IsScalar() ? 1 : entry.second.size();
  Expect(lines == values && lines == 123, "The section's text has a line a value: " + std::to_string(lines));
  Expect(
      ordered && !settings.text.empty() && settings.text.back() == '\n', "The lines stand in the order of their bytes");
  for (const char* line :
       {"model=solver-v1\n",
        "front.readers[0]=stock\n",
        "front.rules[0]=torso\n",
        "front.rules[1]=band\n",
        "front.min_confidence.stock=0.65\n",
        "paths.iou_cut=0.3\n",
        "presence.price_bounds[0]=-3\n",
        "presence.price_bounds[1]=20\n",
        "lineup.fly_exit_recent_cost[0]=2.3\n",
        "lineup.confuse_trunc.pinned=0.1\n",
        "vote.votes_needed=2\n",
        "suggest.side_share=0.7\n"})
    Expect(
        ("\n" + settings.text).find(std::string("\n") + line) != std::string::npos,
        std::string("The section's text holds the line ") + line);
  // Another value is another text; a comment and the keys' order are none.
  {
    YAML::Node root = Section(baseline);
    root["shifts"]["solver"]["vote"]["merge_gap_s"] = "4";
    const SolverSettings other = Take(ResolveSolverSettings(root), "another gap");
    Expect(other.text != settings.text && other.vote.merge_gap_s == 4, "Another value gives another text");
    Expect(
        Take(ResolveSolverSettings(Section(baseline)), "the section alone").text == settings.text,
        "The section alone gives the same text");
    YAML::Node turned;
    for (const char* block : {"suggest", "vote", "lineup", "presence", "paths", "front", "model"})
      turned["shifts"]["solver"][block] = YAML::Clone(baseline["shifts"]["solver"][block]);
    Expect(
        Take(ResolveSolverSettings(turned), "the blocks in another order").text == settings.text,
        "The blocks' order changes nothing");
  }
  // The first fault, in the blocks' order: the model, the front end, decoder T, P, L, the vote, the suggestion.
  const std::vector<std::pair<const char*, std::string>> blocks = {
      {"model", "shifts.solver.model is missing"},
      {"front", "shifts.solver.front.readers is missing"},
      {"paths", "shifts.solver.paths.iou_cut is missing"},
      {"presence", "shifts.solver.presence.chain_gap_s is missing"},
      {"lineup", "shifts.solver.lineup.step_seconds is missing"},
      {"vote", "shifts.solver.vote.votes_needed is missing"},
      {"suggest", "shifts.solver.suggest.confidence is missing"}};
  for (size_t first = 0; first < blocks.size(); ++first) {
    YAML::Node root = Section(baseline);
    // This block and every later one are missing: the first is told.
    for (size_t i = first; i < blocks.size(); ++i)
      root["shifts"]["solver"].remove(blocks[i].first);
    Expect(
        Refuses(ResolveSolverSettings(root).status(), blocks[first].second),
        std::string("Without the blocks from ") + blocks[first].first + " on, the first is told");
    root = Section(baseline);
    root["shifts"]["solver"].remove(blocks[first].first);
    Expect(
        Refuses(ResolveSolverSettings(root).status(), blocks[first].second),
        std::string("Without the block ") + blocks[first].first + " alone");
  }
  Expect(
      Refuses(ResolveSolverSettings(YAML::Node()).status(), "shifts.solver.model is missing"),
      "Without anything, the section");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_settings_test BASELINE.yaml\n";
    return 2;
  }
  const YAML::Node baseline = YAML::LoadFile(argv[1]);
  // Each key the baseline holds under the two blocks has its row above: none is unread.
  size_t front = 0, paths = 0;
  for (const auto& entry : baseline["shifts"]["solver"]["front"])
    front += entry.second.IsMap() ? entry.second.size() : 1;
  for (const auto& entry : baseline["shifts"]["solver"]["paths"])
    paths += entry.second.IsMap() ? entry.second.size() : 1;
  Expect(front == kFront.size() + 2, "The front block holds its six numbers and two lists, and nothing else");
  Expect(paths == kPaths.size(), "The paths block holds its forty numbers, and nothing else");
  TheBlock(baseline, "front", kFront);
  TheBlock(baseline, "paths", kPaths);
  TheLists(baseline);
  TheModel(baseline);
  ThePresenceBlock(baseline);
  TheLineup(baseline);
  TheVoteOrTheSuggestion(baseline, "vote", kVote);
  TheVoteOrTheSuggestion(baseline, "suggest", kSuggest);
  TheSection(baseline);
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_settings_test: all expectations hold\n";
  return 0;
}
