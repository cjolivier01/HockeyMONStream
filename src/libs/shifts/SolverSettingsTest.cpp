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
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_settings_test: all expectations hold\n";
  return 0;
}
