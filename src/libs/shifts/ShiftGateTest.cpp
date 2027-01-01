// The gate: its ten numbers and its threshold held to what the scanner that was measured computed with numpy
// for made-up looks (testdata/shift_scan_cases.inc), the embedded model's numbers, and every refusal of a
// model's file.
// The table's last six quantiles (Thresholds) hold the library's -ffp-contract=off: on each of them the
// interpolation's product fused into the sum after it gives another threshold.
#include "hstream/src/libs/shifts/ShiftGate.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "src/libs/shifts/testdata/ShiftScanCases.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

// A model's file with one piece replaced.
std::string Model(const std::string& from = "", const std::string& to = "") {
  std::string text = R"json({
  "id": "gate-test",
  "inputs": ["log_h", "log_h2", "speed", "speed2", "vy", "vy_towards", "vx", "cover", "score", "in_torso"],
  "fit": {
    "mean": [0, 1, 2, 3, 4, 5, 6, 7, 8, 9],
    "scale": [1, 2, 4, 8, 1, 2, 4, 8, 1, 2],
    "coefficient": [1, -1, 0.5, -0.5, 2, -2, 0.25, -0.25, 4, -4],
    "intercept": 3
  }
})json";
  if (!from.empty()) {
    const size_t at = text.find(from);
    if (at == std::string::npos) {
      ++failures;
      std::cerr << "FAIL: the test's model has no " << from << '\n';
      return text;
    }
    text.replace(at, from.size(), to);
  }
  return text;
}

void Refuses(const std::string& from, const std::string& to, const std::string& message) {
  const auto model = ParseGateModel(Model(from, to));
  Check(
      absl::IsInvalidArgument(model.status()) && model.status().message() == message,
      "a model with `" + to + "` is refused with `" + message + "`: " + std::string(model.status().message()));
}

void Models() {
  Check(GateModelIds() == std::vector<std::string>{"gate-v1"}, "this build holds gate-v1");
  const auto model = LoadGateModel("gate-v1");
  Check(model.ok(), "which loads: " + std::string(model.status().message()));
  if (model.ok()) {
    Check(model->id == "gate-v1", "under its id");
    Check(model->mean[0] == 5.7585074010820705 && model->mean[9] == 0.7802247597798182, "its first and last mean");
    Check(model->scale[0] == 0.5799828764913253 && model->scale[9] == 0.40962958775277725, "its scales");
    Check(
        model->coefficient[0] == 5.554696629235811 && model->coefficient[1] == -5.313970547140263 &&
            model->coefficient[9] == 2.6814082792526257,
        "its coefficients");
    Check(model->intercept == -4.803031529115122, "its intercept");
    // Every number of the fit, as text of its bits: an edit of the file changes this.
    std::string bits;
    for (const auto* numbers : {&model->mean, &model->scale, &model->coefficient})
      for (const double number : *numbers)
        bits += std::to_string(BitsOf(number)) + " ";
    bits += std::to_string(BitsOf(model->intercept));
    Check(
        json::Sha256Hex(bits) == "0dfe413547528a8a9b195baff835bcf0cfec01ac3c02f28d89e763d6946b9f54",
        "the fit's digest: " + json::Sha256Hex(bits));
  }
  const auto absent = LoadGateModel("gate-v9");
  Check(
      absl::IsNotFound(absent.status()) &&
          absent.status().message() == "This build holds no gate model gate-v9 (it holds gate-v1)",
      "an id the build lacks is refused by name: " + std::string(absent.status().message()));
  Check(absl::IsNotFound(LoadGateModel("").status()), "and so is no id");

  const auto test = ParseGateModel(Model());
  Check(test.ok() && test->id == "gate-test" && test->intercept == 3.0, "a model's file is read");
  Check(GateInputNames()[0] == std::string("log_h") && GateInputNames()[9] == std::string("in_torso"), "the names");

  const auto garbage = ParseGateModel("{");
  Check(
      absl::IsInvalidArgument(garbage.status()) && garbage.status().message().substr(0, 21) == "gate model: not JSON:",
      "text that is no JSON: " + std::string(garbage.status().message()));
  const auto list = ParseGateModel("[1]");
  Check(
      list.status().message() == "gate model: the document is not a JSON object",
      "a list: " + std::string(list.status().message()));
  Refuses("\"id\": \"gate-test\",", "", "gate model: id is not a name");
  Refuses("\"gate-test\"", "7", "gate model: id is not a name");
  Refuses("\"gate-test\"", "\"\"", "gate model: id is not a name");
  Refuses("\"inputs\"", "\"outputs\"", "gate model: inputs does not name the 10 numbers this library computes");
  Refuses("\"score\", ", "", "gate model: inputs does not name the 10 numbers this library computes");
  Refuses(
      "\"log_h\", \"log_h2\"",
      "\"log_h2\", \"log_h\"",
      "gate model: inputs[0] is not log_h, the number this library computes there");
  Refuses("\"cover\"", "8", "gate model: inputs[7] is not cover, the number this library computes there");
  Refuses("\"fit\": {", "\"fat\": {", "gate model: fit is not an object");
  Refuses("\"fit\": {", "\"fit\": 5, \"fat\": {", "gate model: fit is not an object");
  Refuses("\"mean\"", "\"mien\"", "gate model: fit.mean is missing");
  Refuses(
      "[0, 1, 2, 3, 4, 5, 6, 7, 8, 9]",
      "[0, 1, 2, 3, 4, 5, 6, 7, 8]",
      "gate model: fit.mean is not a list of 10 numbers");
  Refuses("[0, 1, 2, 3, 4, 5, 6, 7, 8, 9]", "7", "gate model: fit.mean is not a list of 10 numbers");
  Refuses("[0, 1, 2, 3", "[0, 1, \"2\", 3", "gate model: fit.mean[2] is not a number");
  Refuses("\"scale\"", "\"scales\"", "gate model: fit.scale is missing");
  Refuses(
      "[1, 2, 4, 8, 1, 2, 4, 8, 1, 2]", "[1, 2, 4, 0, 1, 2, 4, 8, 1, 2]", "gate model: fit.scale[3] is not above zero");
  Refuses(
      "[1, 2, 4, 8, 1, 2, 4, 8, 1, 2]",
      "[1, 2, 4, 8, 1, 2, 4, 8, 1, -2]",
      "gate model: fit.scale[9] is not above zero");
  Refuses(
      "[1, 2, 4, 8, 1, 2, 4, 8, 1, 2]", "[0, 2, 4, 8, 1, 2, 4, 8, 1, 2]", "gate model: fit.scale[0] is not above zero");
  Refuses("\"coefficient\"", "\"coefficients\"", "gate model: fit.coefficient is missing");
  Refuses("-0.25, 4, -4]", "-0.25, 4, null]", "gate model: fit.coefficient[9] is not a number");
  Refuses("\"intercept\": 3", "\"intercept\": \"3\"", "gate model: fit.intercept is not a number");
  Refuses(",\n    \"intercept\": 3", "", "gate model: fit.intercept is not a number");
  // A number too large for a double is no number of a model, whichever layer says so.
  for (const auto& [from, to] :
       {std::pair<std::string, std::string>{"\"intercept\": 3", "\"intercept\": 1e999"},
        std::pair<std::string, std::string>{"[0, 1, 2, 3", "[0, 1, 1e999, 3"}}) {
    const auto model = ParseGateModel(Model(from, to));
    Check(
        absl::IsInvalidArgument(model.status()) && model.status().message().rfind("gate model: ", 0) == 0,
        "a model with `" + to + "` is refused: " + std::string(model.status().message()));
  }
}

void Inputs() {
  const auto model = LoadGateModel("gate-v1");
  if (!model.ok())
    return;
  size_t at = 0;
  for (const GateInstantCase& instant : kGateInstantCases) {
    std::vector<GateLook> looks;
    for (size_t i = 0; i < instant.looks; ++i) {
      const GateLookCase& c = kGateLookCases[at + i];
      Check(c.instant == instant.index, "the table's looks follow their instant");
      GateLook look;
      look.box = {c.box[0], c.box[1], c.box[2], c.box[3]};
      look.velocity_x = SingleOf(c.velocity_x);
      look.velocity_y = SingleOf(c.velocity_y);
      look.speed_heights = SingleOf(c.speed);
      look.source_height = SingleOf(c.source_height);
      look.score = SingleOf(c.score);
      look.in_torso = SingleOf(c.in_torso);
      looks.push_back(look);
    }
    std::vector<double> inputs(looks.size() * kGateInputs, -1.0);
    GateInputs(looks.data(), looks.size(), inputs.data());
    for (size_t i = 0; i < instant.looks; ++i) {
      const GateLookCase& c = kGateLookCases[at + i];
      const std::string row = "gate instant " + std::to_string(instant.index) + " look " + std::to_string(i);
      for (size_t input = 0; input < kGateInputs; ++input) {
        const double got = inputs[i * kGateInputs + input], wanted = DoubleOf(c.inputs[input]);
        // The logarithm is the platform's, and numpy has its own: the last bits may differ.
        const bool same =
            input < 2 ? std::fabs(got - wanted) <= 1e-15 * std::fabs(wanted) + 1e-300 : BitsOf(got) == c.inputs[input];
        Check(same, row + ": " + GateInputNames()[input]);
      }
      const double score = GateScore(*model, inputs.data() + i * kGateInputs), wanted = DoubleOf(c.gate_score);
      Check(std::fabs(score - wanted) < 1e-12 * (1 + std::fabs(wanted)), row + ": the score under gate-v1");
    }
    at += instant.looks;
  }
  Check(at == std::size(kGateLookCases) && at >= 25, "every look of the table was used");

  // By hand, with numbers that leave nothing to rounding.
  GateLook pair[2];
  pair[0].box = {0, 0, 10, 20};
  pair[0].velocity_x = -40;
  pair[0].velocity_y = 100;
  pair[0].speed_heights = 9;
  pair[0].source_height = 1;
  pair[0].score = 0.5F;
  pair[0].in_torso = 0.25F;
  pair[1].box = {5, 10, 10, 20};
  pair[1].velocity_x = pair[1].velocity_y = pair[1].speed_heights = std::nan("");
  pair[1].source_height = 0;
  pair[1].score = 1;
  pair[1].in_torso = 1;
  double inputs[2 * kGateInputs];
  GateInputs(pair, 2, inputs);
  Check(inputs[0] == 0.0 && inputs[1] == 0.0, "a height of a pixel has the logarithm 0");
  Check(inputs[2] == 6.0 && inputs[3] == 36.0, "the speed is capped at 6");
  Check(inputs[4] == 3.0 && inputs[5] == 3.0, "the feet's speed down the picture at 3");
  Check(inputs[6] == 2.0, "the speed across is 40 pixels over a height of 20");
  Check(inputs[7] == 0.25, "the other box covers a quarter of this one");
  Check(inputs[8] == 0.5 && inputs[9] == 0.25, "the score and the share as they are");
  const double* second = inputs + kGateInputs;
  Check(second[0] == 0.0, "a look without a place in the picture counts as a pixel high");
  Check(second[2] == 0.0 && second[4] == 0.0 && second[5] == 0.0 && second[6] == 0.0, "no velocity is no speed");
  Check(second[7] == 0.25, "and is covered by the first box as much");
  pair[0].velocity_y = -100;
  GateInputs(pair, 1, inputs);
  Check(inputs[4] == -3.0 && inputs[5] == 0.0, "away from the cameras: capped at -3, and no part towards them");
  Check(inputs[7] == 0.0, "a look alone is not covered");
  // A velocity that is an infinity is the cap of its sign, as numpy's nan_to_num and the clip after it give.
  const float infinity = std::numeric_limits<float>::infinity();
  pair[0].velocity_x = -infinity;
  pair[0].velocity_y = infinity;
  pair[0].speed_heights = infinity;
  GateInputs(pair, 1, inputs);
  Check(
      inputs[2] == 6.0 && inputs[4] == 3.0 && inputs[5] == 3.0 && inputs[6] == 6.0,
      "an infinite speed is 6, an infinite speed towards the cameras 3, an infinite speed across 6 either way");
  pair[0].velocity_y = -infinity;
  pair[0].speed_heights = -infinity;
  GateInputs(pair, 1, inputs);
  Check(
      inputs[2] == 0.0 && inputs[4] == -3.0 && inputs[5] == 0.0,
      "an infinite speed away from the cameras is -3, and a speed below every number none");

  const auto simple = ParseGateModel(Model());
  if (simple.ok()) {
    const double ones[kGateInputs] = {1, 3, 6, 11, 5, 7, 10, 15, 9, 11};
    // ((x - mean) / scale) * coefficient: 1, -1, 0.5, -0.5, 2, -2, 0.25, -0.25, 4, -4; and the intercept 3.
    Check(GateScore(*simple, ones) == 3.0, "a score by hand");
    const double zeros[kGateInputs] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    Check(GateScore(*simple, zeros) == 3.0, "at the means the score is the intercept");
    const double first[kGateInputs] = {2, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    Check(GateScore(*simple, first) == 5.0, "one number off its mean");
  }
}

void Thresholds() {
  Check(std::size(kQuantileCases) == 46, "the table has forty quantiles and the six that were looked for");
  for (const QuantileCase& c : kQuantileCases) {
    Sequence sequence(c.seed);
    std::vector<double> scores;
    for (size_t i = 0; i < c.count; ++i)
      scores.push_back(sequence.Double(-10.0, 10.0));
    Check(
        BitsOf(GateThreshold(scores, c.share)) == c.bits,
        "numpy's quantile of " + std::to_string(c.count) + " scores for a share of " + std::to_string(c.share));
  }
  Check(GateThreshold({1, 2, 3, 4}, 0.5) == 2.5, "half of four: between the second and the third");
  Check(GateThreshold({4, 1, 3, 2}, 0.5) == 2.5, "in any order");
  Check(GateThreshold({1, 2, 3, 4, 5}, 0.5) == 3.0, "half of five: the third, which is read");
  Check(GateThreshold({1, 2, 3, 4}, 1.0) == 1.0, "every look: the lowest score");
  Check(GateThreshold({1, 2, 3, 4}, 0.25) == 3.25, "a quarter");
  Check(GateThreshold({7}, 0.5) == 7.0, "one look is read");
  Check(GateThreshold({2, 2, 2, 2}, 0.5) == 2.0, "looks with one score are read together");
  Check(std::isnan(GateThreshold({}, 0.5)), "no looks, no threshold");
  // A share above 1, which the settings refuse, is every look as a share of 1 is.
  Check(GateThreshold({1, 2, 3, 4}, 1.5) == 1.0, "a share above 1: the lowest score");
}

} // namespace

int main() {
  Models();
  Inputs();
  Thresholds();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_gate_test: every check passed\n";
  return 0;
}
