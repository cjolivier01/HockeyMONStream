// Holds the play detector three ways. To the program it was ported from: a made-up game of tracked boxes
// goes through both, and the table that program wrote has to come out again, stretch for stretch and, in
// between, bit for bit. To its model: each number of play-v1 has a case that comes out otherwise with
// another number. And to its own description: the grid by time, the signals of made-up boxes, the inputs
// of made-up signals, the picker's choices. No game here is a real one.
#include "hstream/src/libs/shifts/PlayStretches.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "src/libs/shifts/testdata/PlayStretchesCases.h"

namespace {
using namespace hm::shifts;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  ++failures;
  std::cerr << "FAILED: " << what << '\n';
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  if (!value.ok()) {
    std::cerr << "FAILED: " << what << ": " << value.status().ToString() << '\n';
    std::exit(1);
  }
  return std::move(*value);
}
bool Near(double a, double b, double tolerance = 1e-9) {
  return std::fabs(a - b) <= tolerance * std::max(1.0, std::fabs(b));
}
std::string Show(double value) {
  std::ostringstream text;
  text << std::setprecision(17) << value;
  return text.str();
}
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  return status.code() == code && status.message().find(words) != std::string_view::npos;
}

constexpr int64_t kPeriodNs = 100100000;
constexpr double kDt = 0.1001;
const double kNaN = std::numeric_limits<double>::quiet_NaN();

PlayModel Model() {
  return Take(LoadPlayModel("play-v1"), "play-v1 loads");
}
size_t Column(const std::string& name) {
  const auto& names = PlayInputNames();
  for (size_t i = 0; i < names.size(); ++i)
    if (name == names[i])
      return i;
  std::cerr << "FAILED: no input is named " << name << '\n';
  std::exit(1);
}
std::vector<double> Times(size_t n) {
  std::vector<double> times(n);
  for (size_t i = 0; i < n; ++i)
    times[i] = static_cast<double>(static_cast<int64_t>(i) * kPeriodNs) / 1e9;
  return times;
}
// Signals that hold one value everywhere.
PlaySignals Flat(size_t n, double speed, double still, double count) {
  PlaySignals signals;
  signals.time_s = Times(n);
  signals.count.assign(n, count);
  signals.speed25.assign(n, speed);
  signals.speed50.assign(n, speed);
  signals.speed90.assign(n, speed);
  signals.still.assign(n, still);
  signals.fast.assign(n, 0.0);
  signals.polarization.assign(n, 0.5);
  signals.x_mean.assign(n, 0.5);
  return signals;
}
std::vector<std::pair<size_t, size_t>> RunsOf(const std::vector<bool>& mask) {
  std::vector<std::pair<size_t, size_t>> runs;
  for (size_t i = 0; i < mask.size(); ++i) {
    if (!mask[i])
      continue;
    const size_t first = i;
    while (i < mask.size() && mask[i])
      ++i;
    runs.emplace_back(first, i);
  }
  return runs;
}

// ---- The model.

// A model as the text of its file, a member a line, so that a case can change one.
std::string Text(const PlayModel& model) {
  std::ostringstream out;
  out << std::setprecision(17);
  const auto numbers = [&out](const char* name, const std::vector<double>& values) {
    out << "\"" << name << "\": [";
    for (size_t i = 0; i < values.size(); ++i)
      out << (i ? ", " : "") << values[i];
    out << "]";
  };
  out << "{\n\"id\": \"" << model.id << "\",\n";
  out << "\"sampling\": {\"period_ns\": " << model.period_ns << ",\n\"exact_within_ns\": " << model.exact_within_ns
      << ",\n\"fitted_step\": " << model.fitted_step << "},\n";
  out << "\"inputs\": [";
  for (size_t i = 0; i < model.inputs.size(); ++i)
    out << (i ? ", " : "") << "\"" << model.inputs[i] << "\"";
  out << "],\n\"fit\": {\n";
  numbers("mean", model.mean);
  out << ",\n";
  numbers("scale", model.scale);
  out << ",\n";
  numbers("coefficient", model.coefficient);
  out << ",\n\"intercept\": " << model.intercept << "},\n";
  out << "\"decode\": {\"switch_penalty\": " << model.decode.switch_penalty
      << ",\n\"minimum_stoppage_seconds\": " << model.decode.minimum_stoppage_seconds
      << ",\n\"minimum_play_seconds\": " << model.decode.minimum_play_seconds
      << ",\n\"count_guard_ratio\": " << model.decode.count_guard_ratio << "},\n";
  out << "\"setup\": {\"speed_below\": " << model.setup.speed_below
      << ",\n\"still_share_above\": " << model.setup.still_share_above << ",\n\"seconds\": " << model.setup.seconds
      << "},\n";
  out << "\"periods\": {\"minimum_gap_seconds\": " << model.periods.minimum_gap_seconds
      << ",\n\"blip_seconds\": " << model.periods.blip_seconds
      << ",\n\"guard_ratio\": " << model.periods.count_guard_ratio << ",\n\"windows\": [";
  for (size_t i = 0; i < model.periods.windows.size(); ++i)
    out << (i ? ", " : "") << "[" << model.periods.windows[i][0] << ", " << model.periods.windows[i][1] << "]";
  out << "],\n\"centre_limit\": " << model.periods.centre_limit
      << ",\n\"centre_seconds\": " << model.periods.centre_seconds << "}\n}\n";
  std::string text = out.str();
  // The file calls both guards count_guard_ratio; the lines above tell them apart for the cases.
  const size_t at = text.find("\"guard_ratio\"");
  return text.replace(at, std::strlen("\"guard_ratio\""), "\"count_guard_ratio\"");
}
std::string Replaced(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  if (at == std::string::npos) {
    std::cerr << "FAILED: the model's text holds no " << from << '\n';
    std::exit(1);
  }
  return text.replace(at, from.size(), to);
}

void TheModel() {
  Expect(PlayModelIds() == std::vector<std::string>{"play-v1"}, "This build holds play-v1 and no other play model");
  const PlayModel model = Model();
  Expect(model.id == "play-v1", "The model says which it is");
  Expect(model.period_ns == 100100000, "The grid is one sample every 1001/10000 s");
  Expect(model.exact_within_ns == 50000, "A sample is on the grid within a twentieth of a millisecond");
  Expect(model.fitted_step == 6, "The fit was made on runs of six samples a period");
  Expect(
      model.inputs.size() == kPlayInputs && model.mean.size() == kPlayInputs && model.scale.size() == kPlayInputs &&
          model.coefficient.size() == kPlayInputs,
      "The fit has 48 inputs");
  for (size_t i = 0; i < kPlayInputs && i < model.inputs.size(); ++i)
    Expect(model.inputs[i] == PlayInputNames()[i], "Input " + std::to_string(i) + " is the one the library computes");
  // The fit's 145 numbers, by their bits.
  uint64_t digest = testdata::kPlayCaseDigestSeed;
  for (const auto* values : {&model.mean, &model.scale, &model.coefficient})
    for (const double value : *values)
      digest = testdata::PlayCaseDigest(digest, value);
  digest = testdata::PlayCaseDigest(digest, model.intercept);
  Expect(digest == 0xdb13253d62ae0dc3ull, "The fit is the one that was measured, number for number");
  Expect(model.intercept == 1.4240872451979592, "The intercept is the fit's");
  Expect(model.decode.switch_penalty == 9.0, "A change between play and stoppage costs 9");
  Expect(model.decode.minimum_stoppage_seconds == 8.0, "The shortest stoppage is 8 s");
  Expect(model.decode.minimum_play_seconds == 3.0, "The shortest play is 3 s");
  Expect(model.decode.count_guard_ratio == 0.6, "Play needs 0.6 of the usual number of boxes");
  Expect(
      model.setup.speed_below == 0.25 && model.setup.still_share_above == 0.6 && model.setup.seconds == 1.5,
      "A set-up is 1.5 s below 0.25 body heights a second with 0.6 of the people still");
  Expect(model.periods.minimum_gap_seconds == 45.0, "A break is a gap of 45 s or more");
  Expect(model.periods.blip_seconds == 0.0, "No stretch is too short to end a break");
  Expect(model.periods.count_guard_ratio == 0.6, "The picker guards its stretches by 0.6 too");
  Expect(
      model.periods.windows.size() == 2 && model.periods.windows[0] == std::array<double, 2>{0.22, 0.45} &&
          model.periods.windows[1] == std::array<double, 2>{0.55, 0.8},
      "The breaks are looked for at 22 to 45 % and at 55 to 80 % of the play");
  Expect(
      model.periods.centre_limit == 0.08 && model.periods.centre_seconds == 3.0,
      "A faceoff is at centre ice within 0.08 canvas widths over 3 s");

  // A model the build lacks is refused by its name, and the ones it holds are said.
  const auto missing = LoadPlayModel("play-v2");
  Expect(
      Refuses(missing.status(), absl::StatusCode::kNotFound, "play-v2") &&
          missing.status().message().find("play-v1") != std::string_view::npos,
      "A model id the build lacks is refused by name: " + missing.status().ToString());
  Expect(LoadPlayModel("").status().code() == absl::StatusCode::kNotFound, "No id is no model");

  // The text of a model reads back as the model.
  const std::string text = Text(model);
  const PlayModel again = Take(ParsePlayModel(text), "the model's own text reads");
  Expect(
      again.id == model.id && again.period_ns == model.period_ns && again.exact_within_ns == model.exact_within_ns &&
          again.fitted_step == model.fitted_step && again.inputs == model.inputs && again.mean == model.mean &&
          again.scale == model.scale && again.coefficient == model.coefficient && again.intercept == model.intercept &&
          again.decode.switch_penalty == model.decode.switch_penalty &&
          again.decode.minimum_stoppage_seconds == model.decode.minimum_stoppage_seconds &&
          again.decode.minimum_play_seconds == model.decode.minimum_play_seconds &&
          again.decode.count_guard_ratio == model.decode.count_guard_ratio &&
          again.setup.speed_below == model.setup.speed_below &&
          again.setup.still_share_above == model.setup.still_share_above &&
          again.setup.seconds == model.setup.seconds &&
          again.periods.minimum_gap_seconds == model.periods.minimum_gap_seconds &&
          again.periods.blip_seconds == model.periods.blip_seconds &&
          again.periods.count_guard_ratio == model.periods.count_guard_ratio &&
          again.periods.windows == model.periods.windows && again.periods.centre_limit == model.periods.centre_limit &&
          again.periods.centre_seconds == model.periods.centre_seconds,
      "A model written out and read again is the same model");

  // What a model's text lacks or holds wrongly is named.
  struct Case {
    std::string from, to, words;
  };
  const std::vector<Case> cases = {
      {"\"id\"", "\"name\"", "play model: id is missing"},
      {"\"id\": \"play-v1\"", "\"id\": 1", "play model: id is not text"},
      {"\"sampling\"", "\"sampled\"", "play model: sampling is missing"},
      {"\"sampling\": {\"period_ns\": 100100000,\n\"exact_within_ns\": 50000,\n\"fitted_step\": 6}",
       "\"sampling\": 4",
       "play model: sampling is not an object"},
      {"\"fitted_step\"", "\"step\"", "play model: sampling.fitted_step is missing"},
      {"\"fitted_step\": 6", "\"fitted_step\": 0", "play model: sampling.fitted_step is not a number of samples"},
      {"\"fitted_step\": 6", "\"fitted_step\": 6.5", "play model: sampling.fitted_step is not a whole number"},
      {"\"period_ns\"", "\"period\"", "play model: sampling.period_ns is missing"},
      {"\"period_ns\": 100100000",
       "\"period_ns\": 100100000.5",
       "play model: sampling.period_ns is not a whole number"},
      {"\"period_ns\": 100100000",
       "\"period_ns\": \"100100000\"",
       "play model: sampling.period_ns is not a whole number"},
      {"\"period_ns\": 100100000", "\"period_ns\": 999999", "play model: sampling.period_ns is not a grid's period"},
      {"\"period_ns\": 100100000",
       "\"period_ns\": -100100000",
       "play model: sampling.period_ns is not a grid's period"},
      {"\"exact_within_ns\"", "\"within\"", "play model: sampling.exact_within_ns is missing"},
      {"\"exact_within_ns\": 50000",
       "\"exact_within_ns\": -1",
       "play model: sampling.exact_within_ns is not a length of time"},
      {"\"inputs\"", "\"input\"", "play model: inputs is missing"},
      {"\"inputs\": [", "\"inputs\": 3, \"other\": [", "play model: inputs is not a list"},
      {"\"v7\"", "\"v8\"", "play model: inputs[2] is not v7, the input this library computes there"},
      {"\"v1\", ", "", "play model: inputs does not name the 48 inputs this library computes"},
      {"\"v1\"", "17", "play model: inputs[0] is not text"},
      {"\"fit\"", "\"fits\"", "play model: fit is missing"},
      {"\"mean\"", "\"means\"", "play model: fit.mean is missing"},
      {"\"mean\": [", "\"mean\": [1, ", "play model: fit.mean does not hold a number for each of the 48 inputs"},
      {"\"mean\": [", "\"mean\": 2, \"other\": [", "play model: fit.mean is not a list"},
      {"\"scale\": [", "\"scale\": [\"wide\", ", "play model: fit.scale does not hold a number for each"},
      {"\"scale\"", "\"scales\"", "play model: fit.scale is missing"},
      {"\"coefficient\"", "\"coefficients\"", "play model: fit.coefficient is missing"},
      {"\"intercept\"", "\"intercepts\"", "play model: fit.intercept is missing"},
      {"\"intercept\": ", "\"intercept\": \"none\", \"other\": ", "play model: fit.intercept is not a number"},
      {"\"decode\"", "\"decoding\"", "play model: decode is missing"},
      {"\"switch_penalty\"", "\"penalty\"", "play model: decode.switch_penalty is missing"},
      {"\"minimum_stoppage_seconds\"", "\"stoppage\"", "play model: decode.minimum_stoppage_seconds is missing"},
      {"\"minimum_play_seconds\"", "\"play\"", "play model: decode.minimum_play_seconds is missing"},
      {"\"count_guard_ratio\": 0.59999999999999998},",
       "\"guard\": 0.6},",
       "play model: decode.count_guard_ratio is missing"},
      {"\"setup\"", "\"setups\"", "play model: setup is missing"},
      {"\"speed_below\"", "\"speed\"", "play model: setup.speed_below is missing"},
      {"\"still_share_above\"", "\"still\"", "play model: setup.still_share_above is missing"},
      {"\"seconds\": 1.5", "\"length\": 1.5", "play model: setup.seconds is missing"},
      {"\"periods\"", "\"period\"", "play model: periods is missing"},
      {"\"minimum_gap_seconds\"", "\"gap\"", "play model: periods.minimum_gap_seconds is missing"},
      {"\"blip_seconds\"", "\"blip\"", "play model: periods.blip_seconds is missing"},
      {"\"count_guard_ratio\": 0.59999999999999998,\n\"windows\"",
       "\"guard\": 0.6,\n\"windows\"",
       "play model: periods.count_guard_ratio is missing"},
      {"\"centre_limit\"", "\"centre\"", "play model: periods.centre_limit is missing"},
      {"\"centre_seconds\"", "\"centre_time\"", "play model: periods.centre_seconds is missing"},
      {"\"windows\"", "\"window\"", "play model: periods.windows is missing"},
      {"\"windows\": [", "\"windows\": 2, \"other\": [", "play model: periods.windows is not a list"},
      {"[0.22, 0.45000000000000001]", "[0.22, 0.45, 0.5]", "play model: periods.windows[0] is not a pair of shares"},
      {"[0.55000000000000004, 0.80000000000000004]",
       "[\"half\", 0.8]",
       "play model: periods.windows[1][0] is not a number"},
  };
  for (const Case& row : cases) {
    const auto refused = ParsePlayModel(Replaced(text, row.from, row.to));
    Expect(
        Refuses(refused.status(), absl::StatusCode::kInvalidArgument, row.words),
        "A model with " + row.to + " for " + row.from + " is refused with \"" + row.words +
            "\": " + refused.status().ToString());
  }
  // A number that is text, in its place.
  const auto worded = ParsePlayModel(Replaced(text, "\"scale\": [" + Show(model.scale[0]), "\"scale\": [\"wide\""));
  Expect(
      Refuses(worded.status(), absl::StatusCode::kInvalidArgument, "play model: fit.scale[0] is not a number"),
      "A scale that is no number is refused by its place: " + worded.status().ToString());
  // A scale of nothing: the fifth input's.
  PlayModel flat = model;
  flat.scale[5] = 0.0;
  Expect(
      Refuses(
          ParsePlayModel(Text(flat)).status(),
          absl::StatusCode::kInvalidArgument,
          "play model: fit.scale[5] is nothing an input can be divided by"),
      "A scale of zero is refused by its place");
  Expect(
      Refuses(ParsePlayModel("{ not json").status(), absl::StatusCode::kInvalidArgument, "play model: not JSON"),
      "Text that is no JSON is refused");
  Expect(
      Refuses(ParsePlayModel("[1, 2]").status(), absl::StatusCode::kInvalidArgument, "play model: not a JSON object"),
      "JSON that is no object is refused");
  // The finest grid a model may have is a millisecond.
  Expect(
      Take(ParsePlayModel(Replaced(text, "\"period_ns\": 100100000", "\"period_ns\": 1000000")), "a fine grid")
              .period_ns == 1000000,
      "A model with a grid of a millisecond reads");
  // A whole number is a number: the file may write 9 for 9.0.
  const PlayModel whole = Take(
      ParsePlayModel(Replaced(text, "\"switch_penalty\": 9", "\"switch_penalty\": 7")),
      "a penalty written as a whole number reads");
  Expect(whole.decode.switch_penalty == 7.0, "A whole number reads as the number it is");
}

// ---- The grid.

std::vector<int64_t> Run(size_t samples, int64_t numerator, int64_t denominator) {
  // Sample i at i * numerator / denominator seconds, to the nearest nanosecond.
  std::vector<int64_t> pts(samples);
  for (size_t i = 0; i < samples; ++i)
    pts[i] = std::llround(
        static_cast<long double>(i) * 1e9L * static_cast<long double>(numerator) /
        static_cast<long double>(denominator));
  return pts;
}

void TheGrid() {
  const PlayModel model = Model();
  {
    // 59.94 frames a second: every sixth sample, each on its place.
    const auto pts = Run(1000, 1001, 60000);
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "a 59.94 run has a grid");
    bool sixth = grid.samples.size() == 167;
    for (size_t k = 0; sixth && k < grid.samples.size(); ++k)
      sixth = grid.samples[k] == 6 * k && pts[grid.samples[k]] == static_cast<int64_t>(k) * kPeriodNs;
    Expect(sixth, "At 59.94 the grid is every sixth sample, and the last three samples of 1000 have no period");
    Expect(grid.exact && grid.largest_offset_ns == 0, "At 59.94 every sample is on the grid");
    Expect(grid.step == 6 && grid.step == model.fitted_step, "And the run is of the rate the model was fitted on");
    Expect(
        grid.frame_period_ns == 16683333,
        "The run's own period is the median step: " + std::to_string(grid.frame_period_ns));
  }
  {
    // 29.97: every third.
    const auto pts = Run(500, 1001, 30000);
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "a 29.97 run has a grid");
    bool third = grid.samples.size() == 167;
    for (size_t k = 0; third && k < grid.samples.size(); ++k)
      third = grid.samples[k] == 3 * k && pts[grid.samples[k]] == static_cast<int64_t>(k) * kPeriodNs;
    Expect(third, "At 29.97 the grid is every third sample");
    Expect(grid.exact && grid.largest_offset_ns == 0, "At 29.97 every sample is on the grid");
    Expect(grid.step == 3, "By a step of three: a rate the model was not fitted on");
    Expect(grid.frame_period_ns == 33366667 || grid.frame_period_ns == 33366666, "The period of a 29.97 run");
  }
  {
    // 60.00: the nearest samples are every sixth, a tenth of a millisecond early each, and the caller is told.
    const auto pts = Run(1000, 1, 60);
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "a 60.00 run has a grid");
    bool sixth = grid.samples.size() == 167;
    for (size_t k = 0; sixth && k < grid.samples.size(); ++k)
      sixth = grid.samples[k] == 6 * k;
    Expect(sixth, "At 60.00 the nearest samples are every sixth");
    Expect(
        !grid.exact && grid.largest_offset_ns == 100000 && grid.step == 6,
        "At 60.00 the grid is not exact: off by " + std::to_string(grid.largest_offset_ns) + " ns");
    // The same run is on the grid for a model that allows a tenth of a millisecond, and not for one a
    // nanosecond stricter.
    PlayModel loose = model;
    loose.exact_within_ns = 100000;
    Expect(Take(SelectPlayGrid(loose, pts), "loose").exact, "A sample within the model's allowance is on the grid");
    loose.exact_within_ns = 99999;
    Expect(!Take(SelectPlayGrid(loose, pts), "strict").exact, "A sample past the allowance is not");
  }
  {
    // 25 frames a second: 120 ms is nearer to 100.1 ms than 80 ms is, so every third sample, far off.
    const auto pts = Run(100, 1, 25);
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "a 25.00 run has a grid");
    bool third = grid.samples.size() == 34;
    for (size_t k = 0; third && k < grid.samples.size(); ++k)
      third = grid.samples[k] == 3 * k;
    Expect(third, "At 25 frames a second the nearest samples are every third");
    Expect(
        !grid.exact && grid.largest_offset_ns == 19900000 && grid.frame_period_ns == 40000000,
        "At 25 frames a second each is 19.9 ms off");
  }
  {
    // Two samples equally near: the earlier. And a sample a nanosecond nearer wins.
    const PlayGrid tie = Take(SelectPlayGrid(model, {0, 100099000, 100101000}), "a tie");
    Expect(tie.samples == std::vector<size_t>{0, 1}, "Of two samples equally near the earlier is taken");
    const PlayGrid later = Take(SelectPlayGrid(model, {0, 100098999, 100101000}), "no tie");
    Expect(later.samples[1] == 2, "The nearer sample is taken, the later one too");
  }
  {
    // The run's end. Seven samples at 60.00: the last lies a tenth of a millisecond before its place and is
    // taken. Six: the last lies a whole frame before it and is not.
    Expect(
        Take(SelectPlayGrid(model, Run(7, 1, 60)), "seven").samples == std::vector<size_t>({0, 6}),
        "A last sample within half a frame of its place is taken");
    Expect(
        Take(SelectPlayGrid(model, Run(6, 1, 60)), "six").samples == std::vector<size_t>{0},
        "A last sample further away is not");
    // A run whose frame is 100 ns: exactly half a frame before its place is still taken, a nanosecond more
    // is not.
    Expect(
        Take(SelectPlayGrid(model, {0, 100, 200, 100099950}), "half").samples.size() == 2,
        "Half a frame before its place counts");
    Expect(
        Take(SelectPlayGrid(model, {0, 100, 200, 100099951}), "less than half").samples.size() == 2,
        "Less than half a frame before its place counts");
    Expect(
        Take(SelectPlayGrid(model, {0, 100, 200, 100099949}), "more than half").samples.size() == 1,
        "More than half a frame before its place does not");
  }
  {
    // A hole of five seconds: the grid goes on with the first sample after it, and says how far off that is.
    auto pts = Run(60, 1001, 60000);
    for (size_t i = 25; i < pts.size(); ++i)
      pts[i] += 5000000000;
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "a run with a hole has a grid");
    Expect(grid.samples == std::vector<size_t>({0, 6, 12, 18, 24, 25, 31, 37, 43, 49, 55}), "The grid crosses a hole");
    Expect(
        !grid.exact && grid.largest_offset_ns == pts[25] - (pts[24] + kPeriodNs) && grid.step == 0,
        "And says how far its worst sample is off, and that its step is not one number");
  }
  Expect(Take(SelectPlayGrid(model, {}), "empty").samples.empty(), "A run without a sample has no grid");
  const PlayGrid one = Take(SelectPlayGrid(model, {42}), "one sample");
  Expect(
      one.samples == std::vector<size_t>{0} && one.frame_period_ns == 0 && one.exact && one.step == 0,
      "A run of one sample has that sample, no period and no step");
  // A step that changes once and comes back is still not one number.
  Expect(
      Take(SelectPlayGrid(model, {0, 100100000, 100100001, 200200001, 300300001}), "an odd run").step == 0 &&
          Take(SelectPlayGrid(model, {0, 100100000, 200200000}), "an even run").step == 1,
      "The step is one number only where it is the same every time");
  Expect(
      Refuses(SelectPlayGrid(model, {0, 5, 5}).status(), absl::StatusCode::kInvalidArgument, "Sample 2"),
      "A sample that does not lie after the one before it is refused by its number");
  Expect(
      Refuses(SelectPlayGrid(model, {0, 5, 4}).status(), absl::StatusCode::kInvalidArgument, "Sample 2"),
      "So is one that lies before it");
}

// ---- The signals of made-up boxes.

// A body that moves `dx`, `dy` pixels a sample from (x, y), `height` high.
struct Body {
  uint64_t id;
  double x, y, dx, dy, height;
  size_t from = 0, until = static_cast<size_t>(-1), every = 1;
};
PlayTracks Tracks(size_t samples, const std::vector<Body>& bodies, int64_t step_ns = kPeriodNs) {
  PlayTracks tracks;
  tracks.canvas_width = 1000;
  for (size_t k = 0; k < samples; ++k) {
    tracks.pts_ns.push_back(static_cast<int64_t>(k) * step_ns);
    for (const Body& body : bodies)
      if (k >= body.from && k < body.until && (k - body.from) % body.every == 0)
        tracks.boxes.push_back(
            {k,
             body.id,
             body.x + body.dx * static_cast<double>(k) - 20,
             body.y + body.dy * static_cast<double>(k) - body.height,
             40,
             body.height});
  }
  return tracks;
}
bool Single(double value) {
  return std::isnan(value) || static_cast<double>(static_cast<float>(value)) == value;
}

void TheSignals() {
  {
    // Four bodies: one at a body height a second, one still, one fast the other way, one slow across.
    const PlayTracks tracks = Tracks(
        20,
        {{1, 120, 600, 10, 0, 100}, {2, 320, 600, 0, 0, 100}, {3, 800, 600, -20, 0, 100}, {4, 500, 500, 0, 3, 100}});
    const PlaySignals signals = Take(ComputePlaySignals(tracks), "four bodies have signals");
    Expect(signals.samples() == 20, "A signal a sample");
    bool none = true, counted = true, single = true;
    for (size_t k = 0; k < 20; ++k) {
      counted = counted && signals.count[k] == 4;
      for (const auto* signal :
           {&signals.speed25,
            &signals.speed50,
            &signals.speed90,
            &signals.still,
            &signals.fast,
            &signals.polarization,
            &signals.x_mean}) {
        single = single && Single((*signal)[k]);
        if (k < 5 && signal != &signals.x_mean)
          none = none && std::isnan((*signal)[k]);
      }
      Expect(signals.time_s[k] == static_cast<double>(static_cast<int64_t>(k) * kPeriodNs) / 1e9, "A sample's time");
    }
    Expect(counted, "Every sample counts its four boxes");
    Expect(none, "No box has a speed before the sixth sample");
    Expect(single, "Every signal is a single-precision number");
    // Speeds: a displacement over five samples, over the height and the time between.
    const double time = 5 * kDt, v1 = 50 / (100 * time), v3 = 100 / (100 * time), v4 = 15 / (100 * time);
    // Ascending: 0, v4, v1, v3. numpy's quantiles of four values: three quarters of the way from the
    // first to the second, halfway from the second to the third, 0.7 of the way from the third to the fourth.
    const double q25 = v4 - (v4 - 0) * 0.25, q50 = v1 - (v1 - v4) * 0.5, q90 = v3 - (v3 - v1) * (1 - 0.7);
    const double mean = (v1 + 0 + v3 + v4) / 4, polarization = std::hypot(v1 - v3, v4) / 4 / mean;
    for (size_t k = 5; k < 20; ++k) {
      Expect(
          Near(signals.speed25[k], q25, 1e-6) && Near(signals.speed50[k], q50, 1e-6) &&
              Near(signals.speed90[k], q90, 1e-6),
          "The quartile, median and ninth decile of four speeds at sample " + std::to_string(k) + ": " +
              Show(signals.speed25[k]) + " " + Show(signals.speed50[k]) + " " + Show(signals.speed90[k]));
      Expect(signals.still[k] == 0.5 && signals.fast[k] == 0.25, "Two of four are still and one is fast");
      Expect(Near(signals.polarization[k], polarization, 1e-6), "The polarization of four velocities");
      const double x = (120 + 10.0 * k + 320 + 800 - 20.0 * k + 500) / 4 / 1000;
      Expect(Near(signals.x_mean[k], x, 1e-6), "The mean x in canvas widths");
    }
  }
  {
    // What is still and what is fast: 0.35 and 1.0 body heights a second, neither included.
    const double time = 5 * kDt;
    const auto one = [&](double speed) {
      const PlayTracks tracks = Tracks(6, {{1, 100, 600, speed * 100 * time / 5, 0, 100}});
      return Take(ComputePlaySignals(tracks), "one body has signals");
    };
    Expect(one(0.3499).still[5] == 1 && one(0.3501).still[5] == 0, "Still is below 0.35 body heights a second");
    Expect(one(1.0001).fast[5] == 1 && one(0.9999).fast[5] == 0, "Fast is above 1.0 body heights a second");
    Expect(Near(one(0.7).speed50[5], 0.7, 1e-6) && one(0.7).polarization[5] == 1, "One body's speed and polarization");
  }
  {
    // The two boxes of a speed are five samples apart, not four and not six.
    const PlayTracks tracks = Tracks(
        20,
        {{1, 100, 600, 10, 0, 100, 0, 20, 5},
         {2, 300, 600, 10, 0, 100, 0, 20, 4},
         {3, 500, 600, 10, 0, 100, 0, 20, 6}});
    const PlaySignals signals = Take(ComputePlaySignals(tracks), "sparse bodies have signals");
    const double speed = 50 / (100 * 5 * kDt);
    // Sample 10: body 1 was there at 5. Sample 12: only bodies 2 (at 8) and 3 (at 6): neither five back.
    Expect(Near(signals.speed50[10], speed, 1e-6) && signals.count[10] == 1, "A box five samples back gives a speed");
    Expect(signals.count[12] == 2 && std::isnan(signals.speed50[12]), "A box four or six samples back gives none");
    // Sample 20 would be body 1's and body 2's; at 16 body 2 is alone, its last box four samples back.
    Expect(signals.count[16] == 1 && std::isnan(signals.speed50[16]), "An id's older boxes do not stand in");
  }
  {
    // An id that was there five samples back and in between has its speed from the box five back.
    PlayTracks tracks = Tracks(8, {{1, 100, 600, 10, 0, 100}});
    tracks.boxes.erase(tracks.boxes.begin() + 1); // the id misses sample 1
    const PlaySignals signals = Take(ComputePlaySignals(tracks), "a body with a hole has signals");
    Expect(
        std::isnan(signals.speed50[6]) && !std::isnan(signals.speed50[5]) && !std::isnan(signals.speed50[7]),
        "A hole five samples back is no speed, and the samples around it have theirs");
    Expect(signals.count[1] == 0 && std::isnan(signals.x_mean[1]), "A sample without a box has no x");
  }
  {
    // A box has a speed when it is more than a pixel high.
    const auto high = [](double height) {
      return Take(ComputePlaySignals(Tracks(6, {{1, 100, 600, 1, 0, height}})), "a low body has signals").speed50[5];
    };
    Expect(std::isnan(high(1.0)) && !std::isnan(high(1.001)), "A box a pixel high has no speed");
    // And the height five samples back is not asked: only that the two heights make a length.
    PlayTracks tracks = Tracks(6, {{1, 100, 600, 1, 0, 100}});
    tracks.boxes[0].height = 0.5;
    Expect(!std::isnan(Take(ComputePlaySignals(tracks), "low before").speed50[5]), "The earlier box may be low");
    tracks.boxes[0].height = -100;
    Expect(
        std::isnan(Take(ComputePlaySignals(tracks), "no length").speed50[5]),
        "Two heights that make no length give no speed");
  }
  {
    // The time between the two boxes: more than 0.3 s and less than 0.8 s.
    const auto timed = [](int64_t step_ns) {
      return Take(ComputePlaySignals(Tracks(6, {{1, 100, 600, 10, 0, 100}}, step_ns)), "another grid").speed50[5];
    };
    Expect(std::isnan(timed(60000000)) && !std::isnan(timed(60000001)), "0.3 s between the boxes is too short");
    Expect(std::isnan(timed(160000000)) && !std::isnan(timed(159999999)), "0.8 s between the boxes is too long");
  }
  {
    // Nobody moves: speeds of nothing, and no polarization. A crawl above a millionth of a body height a
    // second has one.
    const PlaySignals still =
        Take(ComputePlaySignals(Tracks(8, {{1, 100, 600, 0, 0, 100}, {2, 300, 600, 0, 0, 100}})), "");
    Expect(
        still.speed50[6] == 0 && still.still[6] == 1 && std::isnan(still.polarization[6]),
        "Bodies that stand have speed 0 and no polarization");
    const double crawl = 1e-6 * 100 * 5 * kDt / 5;
    Expect(
        std::isnan(Take(ComputePlaySignals(Tracks(8, {{1, 100, 600, crawl * 0.9, 0, 100}})), "").polarization[6]) &&
            !std::isnan(Take(ComputePlaySignals(Tracks(8, {{1, 100, 600, crawl * 1.2, 0, 100}})), "").polarization[6]),
        "The polarization begins above a millionth of a body height a second");
  }
  {
    // One id twice in a sample: each of its boxes has its speed against the box five samples back.
    PlayTracks tracks = Tracks(6, {{1, 100, 600, 10, 0, 100}});
    PlayBox twin = tracks.boxes.back();
    twin.left += 50;
    tracks.boxes.push_back(twin);
    const PlaySignals signals = Take(ComputePlaySignals(tracks), "a twin has signals");
    const double time = 5 * kDt;
    Expect(
        signals.count[5] == 2 && Near(signals.speed50[5], (50 / (100 * time) + 100 / (100 * time)) / 2, 1e-6),
        "A second box under one id has a speed of its own");
  }
  // What is wrong with the input is said.
  PlayTracks tracks = Tracks(6, {{1, 100, 600, 10, 0, 100}});
  const auto refused = [](PlayTracks changed, const std::string& words) {
    const auto signals = ComputePlaySignals(changed);
    return Refuses(signals.status(), absl::StatusCode::kInvalidArgument, words);
  };
  PlayTracks changed = tracks;
  changed.canvas_width = 0;
  Expect(refused(changed, "no width"), "A canvas without width is refused");
  changed.canvas_width = std::numeric_limits<double>::infinity();
  Expect(refused(changed, "no width"), "So is a canvas without end");
  changed = tracks;
  changed.pts_ns[3] = changed.pts_ns[2];
  Expect(refused(changed, "Grid sample 3"), "A sample that does not lie after the one before it is refused");
  changed = tracks;
  changed.boxes[2].sample = 6;
  Expect(refused(changed, "Tracked box 2 is of sample 6, and the grid has 6"), "A box of a sample that is not there");
  changed = tracks;
  changed.boxes[3].sample = 1;
  Expect(refused(changed, "Tracked box 3 is of a sample before box 2's"), "Boxes out of order");
  for (double PlayBox::*member : {&PlayBox::left, &PlayBox::top, &PlayBox::width, &PlayBox::height}) {
    changed = tracks;
    changed.boxes[4].*member = kNaN;
    Expect(refused(changed, "Tracked box 4 holds a number that is not finite"), "A box that holds no number");
  }
}

// ---- The inputs of made-up signals.

void TheInputs() {
  const PlayModel model = Model();
  const size_t n = 2000;
  // A ramp: sample i holds i, times a number of its own for each signal, so that a column says which
  // signal it is made from, how long its window is and which way the window looks.
  PlaySignals ramp;
  ramp.time_s = Times(n);
  for (size_t i = 0; i < n; ++i) {
    const double value = static_cast<double>(i);
    ramp.speed50.push_back(value);
    ramp.speed25.push_back(2 * value);
    ramp.speed90.push_back(3 * value);
    ramp.still.push_back(5 * value);
    ramp.fast.push_back(7 * value);
    ramp.polarization.push_back(11 * value);
    ramp.count.push_back(value / static_cast<double>(n));
    ramp.x_mean.push_back(0.5);
  }
  const std::vector<double> inputs = Take(ComputePlayInputs(model, ramp), "a ramp has inputs");
  Expect(inputs.size() == n * kPlayInputs, "48 inputs a sample");
  const auto at = [&](const char* name, size_t i) { return inputs[i * kPlayInputs + Column(name)]; };
  // The mean of a window of k samples centred on the first sample, whose left half is the first value again.
  const auto edge = [](double k) { return ((k - 1) / 2) * ((k - 1) / 2 + 1) / 2 / k; };
  const size_t i = 1000;
  const double x = 1000;
  const struct {
    const char* name;
    double middle, first;
  } boxes[] = {
      {"v1", x, edge(11)},
      {"v3", x, edge(31)},
      {"v7", x, edge(71)},
      {"v15", x, edge(151)},
      {"v25_1", 2 * x, 2 * edge(11)},
      {"v25_3", 2 * x, 2 * edge(31)},
      {"v25_7", 2 * x, 2 * edge(71)},
      {"v90_1", 3 * x, 3 * edge(11)},
      {"v90_3", 3 * x, 3 * edge(31)},
      {"v90_7", 3 * x, 3 * edge(71)},
      {"still_1", 5 * x, 5 * edge(11)},
      {"still_3", 5 * x, 5 * edge(31)},
      {"still_7", 5 * x, 5 * edge(71)},
      {"fast_1", 7 * x, 7 * edge(11)},
      {"fast_3", 7 * x, 7 * edge(31)},
      {"fast_7", 7 * x, 7 * edge(71)},
      {"pol_1", 11 * x, 11 * edge(11)},
      {"pol_3", 11 * x, 11 * edge(31)},
      {"pol_7", 11 * x, 11 * edge(71)},
      {"n3", x / n, edge(31) / n},
      {"n10", x / n, edge(101) / n},
  };
  for (const auto& box : boxes)
    Expect(
        Near(at(box.name, i), box.middle, 1e-7) && Near(at(box.name, 0), box.first, 1e-7),
        std::string("The centred mean ") + box.name + ": " + Show(at(box.name, i)) + " in the middle, " +
            Show(at(box.name, 0)) + " at the first sample, where " + Show(box.first) + " is due");
  // The mean of the next k samples less the mean of the last k: k for a ramp.
  Expect(Near(at("v_rise3", i), 30, 1e-7) && Near(at("v_rise8", i), 80, 1e-7), "The rise over 3 s and over 8 s");
  Expect(Near(at("n_rise8", i), 80.0 / n, 1e-7), "The count's rise over 8 s");
  Expect(
      Near(at("n_vs_past20", i), 100.5 / n, 1e-7) && Near(at("n_vs_fut20", i), -99.5 / n, 1e-7),
      "The count against 20 s before and after: " + Show(at("n_vs_past20", i) * n) + " " +
          Show(at("n_vs_fut20", i) * n));
  // The largest value ahead on a rising ramp is the window's last sample; the smallest behind is its first.
  Expect(
      Near(at("v_fmax10", i), x + 99, 1e-7) && Near(at("v_fmax25", i), x + 249, 1e-7),
      "The largest 3 s speed in the next 10 s and 25 s");
  Expect(
      Near(at("v_pmin6", i), x - 59, 1e-7) && Near(at("v_pmin12", i), x - 119, 1e-7) &&
          Near(at("v_pmin25", i), x - 249, 1e-7) && Near(at("v_pmin45", i), x - 449, 1e-7),
      "The lowest 2 s speed in the last 6, 12, 25 and 45 s");
  Expect(
      Near(at("still_fmax12", i), 5 * (x + 119), 1e-7) && Near(at("still_fmax25", i), 5 * (x + 249), 1e-7),
      "The largest still share in the next 12 s and 25 s");
  // And the other way on a rising ramp is the sample itself.
  for (const char* name : {"v_pmax10", "v_pmax25", "v_fmin6", "v_fmin12", "v_fmin25", "v_fmin45"})
    Expect(Near(at(name, i), x, 1e-7), std::string(name) + " of a rising ramp is the sample's own value");
  Expect(
      Near(at("still_pmax12", i), 5 * x, 1e-7) && Near(at("still_pmax25", i), 5 * x, 1e-7) &&
          Near(at("n_pmax15", i), x / n, 1e-7),
      "The largest value behind on a rising ramp is the sample's own");
  // At the run's end a window ahead is cut: the largest value is the last sample's mean.
  Expect(
      Near(at("v_fmax10", n - 1), at("v3", n - 1), 1e-12) && Near(at("v_pmin6", 30), edge(21), 1e-9),
      "A window is cut at the run's ends");

  // The same falling: the windows behind show their length.
  PlaySignals fall = ramp;
  for (size_t j = 0; j < n; ++j) {
    const double value = static_cast<double>(n - j);
    fall.speed50[j] = value;
    fall.still[j] = 5 * value;
    fall.count[j] = value / static_cast<double>(n) / 4;
  }
  const std::vector<double> falling = Take(ComputePlayInputs(model, fall), "a falling ramp has inputs");
  const auto down = [&](const char* name, size_t j) { return falling[j * kPlayInputs + Column(name)]; };
  const double y = static_cast<double>(n - i);
  Expect(
      Near(down("v_pmax10", i), y + 99, 1e-7) && Near(down("v_pmax25", i), y + 249, 1e-7),
      "The largest 3 s speed in the last 10 s and 25 s");
  Expect(
      Near(down("v_fmin6", i), y - 59, 1e-7) && Near(down("v_fmin12", i), y - 119, 1e-7) &&
          Near(down("v_fmin25", i), y - 249, 1e-7) && Near(down("v_fmin45", i), y - 449, 1e-7),
      "The lowest 2 s speed in the next 6, 12, 25 and 45 s");
  Expect(
      Near(down("still_pmax12", i), 5 * (y + 119), 1e-7) && Near(down("still_pmax25", i), 5 * (y + 249), 1e-7),
      "The largest still share in the last 12 s and 25 s");
  Expect(Near(down("n_pmax15", i), (y + 149) / n / 4, 1e-7), "The largest count in the last 15 s");

  // The count is taken against the run's usual count: the median of the samples that have any, and 1 where
  // that is less.
  PlaySignals crowd = Flat(600, 1.0, 0.1, 12);
  for (size_t j = 0; j < 100; ++j)
    crowd.count[j] = 0; // do not count toward the usual number
  for (size_t j = 100; j < 200; ++j)
    crowd.count[j] = 6;
  const std::vector<double> counted = Take(ComputePlayInputs(model, crowd), "a crowd has inputs");
  Expect(
      Near(counted[400 * kPlayInputs + Column("n3")], 1.0) && Near(counted[150 * kPlayInputs + Column("n3")], 0.5) &&
          Near(counted[50 * kPlayInputs + Column("n3")], 0.0),
      "The count is a share of the run's usual count");
  const std::vector<double> few = Take(ComputePlayInputs(model, Flat(600, 1.0, 0.1, 0.5)), "half a body");
  Expect(Near(few[300 * kPlayInputs + Column("n3")], 0.5), "A usual count below one counts as one");

  // Gaps in a signal are filled along time: a straight line between the values on either side, the nearest
  // value at the run's ends.
  PlaySignals holes = Flat(400, 1.0, 0.1, 12);
  for (size_t j = 0; j < 400; ++j)
    holes.fast[j] = j < 100 || j >= 300 ? kNaN : (j < 180 ? 2.0 : j < 220 ? kNaN : 6.0);
  const std::vector<double> filled = Take(ComputePlayInputs(model, holes), "signals with gaps have inputs");
  const auto fast = [&](size_t j) { return filled[j * kPlayInputs + Column("fast_1")]; };
  Expect(Near(fast(50), 2.0) && Near(fast(350), 6.0), "A gap at an end takes the nearest value");
  // Between sample 179 (2.0) and sample 220 (6.0): 41 steps of 4/41. The mean of eleven around 200.
  Expect(Near(fast(200), 2.0 + 4.0 * 21 / 41, 1e-9), "A gap in the middle is a straight line: " + Show(fast(200)));

  Expect(Take(ComputePlayInputs(model, PlaySignals()), "no sample").empty(), "No sample, no input");
  PlaySignals short_one = Flat(10, 1.0, 0.1, 12);
  short_one.fast.pop_back();
  Expect(
      ComputePlayInputs(model, short_one).status().code() == absl::StatusCode::kInvalidArgument,
      "Signals of different lengths are refused");
  // A model needs a grid of a millisecond or more: the windows are counted in its samples.
  PlayModel gridless = model;
  gridless.period_ns = 999999;
  Expect(
      Refuses(
          ComputePlayInputs(gridless, Flat(10, 1.0, 0.1, 12)).status(),
          absl::StatusCode::kInvalidArgument,
          "no grid") &&
          Refuses(
              ComputePlayInputs(PlayModel(), Flat(10, 1.0, 0.1, 12)).status(),
              absl::StatusCode::kInvalidArgument,
              "no grid"),
      "A model without a grid has no inputs");
  gridless.period_ns = 1000000;
  Expect(ComputePlayInputs(gridless, Flat(10, 1.0, 0.1, 12)).ok(), "A grid of a millisecond is one");
}

// ---- The set-up's three numbers, through the inputs that are made from it.

void TheSetup() {
  const PlayModel model = Model();
  const size_t next = Column("t_next_setup"), last = Column("t_last_setup"), in = Column("in_setup");
  const auto inputs_of = [&](const PlaySignals& signals) { return Take(ComputePlayInputs(model, signals), "inputs"); };
  {
    // Speed 1 with a block of zeros, everybody still throughout. The second's mean is below 0.25 where at
    // least nine of its eleven samples are zeros: a block of Z gives Z - 6 quiet samples from the block's
    // fourth sample on. 21 zeros are 15 quiet samples, 1.5015 s: a set-up. 20 are 14: none.
    const auto block = [&](size_t zeros) {
      PlaySignals signals = Flat(400, 1.0, 1.0, 12);
      for (size_t i = 200; i < 200 + zeros; ++i)
        signals.speed50[i] = 0;
      return inputs_of(signals);
    };
    const std::vector<double> long_enough = block(21), too_short = block(20);
    const auto at = [](const std::vector<double>& inputs, size_t i, size_t column) {
      return inputs[i * kPlayInputs + column];
    };
    Expect(
        Near(at(long_enough, 100, next), 117 * kDt) && at(long_enough, 217, next) == 0 &&
            at(long_enough, 218, next) == 90.0,
        "The time to the next set-up runs to its last sample: " + Show(at(long_enough, 100, next)));
    Expect(
        at(long_enough, 202, last) == 150.0 && at(long_enough, 203, last) == 0 &&
            Near(at(long_enough, 300, last), 97 * kDt),
        "The time since the last set-up runs from its first sample");
    Expect(
        at(too_short, 100, next) == 90.0 && at(too_short, 300, last) == 150.0,
        "Fourteen quiet samples are no set-up: 1.4 s is less than 1.5 s");
    bool quiet = at(long_enough, 202, in) == 0 && at(long_enough, 218, in) == 0;
    for (size_t i = 203; i <= 217; ++i)
      quiet = quiet && at(long_enough, i, in) == 1;
    Expect(quiet, "The fifteen quiet samples say so themselves");
    Expect(
        at(too_short, 203, in) == 1 && at(too_short, 216, in) == 1 && at(too_short, 217, in) == 0,
        "A quiet sample says so whether or not its run is a set-up");
  }
  {
    // The speed's threshold and the still share's, on a plateau a second and more inside the block.
    const auto plateau = [&](double speed, double still) {
      PlaySignals signals = Flat(400, 1.0, 0.0, 12);
      for (size_t i = 180; i < 220; ++i) {
        signals.speed50[i] = speed;
        signals.still[i] = still;
      }
      return inputs_of(signals)[200 * kPlayInputs + in];
    };
    Expect(plateau(0.2499, 0.61) == 1 && plateau(0.2501, 0.61) == 0, "Quiet is a median speed below 0.25");
    Expect(plateau(0.2499, 0.6001) == 1 && plateau(0.2499, 0.5999) == 0, "And more than 0.6 of the people still");
  }
  {
    // How far the two times count: 90 s ahead and 150 s behind.
    PlaySignals signals = Flat(4000, 1.0, 1.0, 12);
    for (size_t i = 2000; i < 2021; ++i)
      signals.speed50[i] = 0;
    const std::vector<double> inputs = inputs_of(signals);
    // The set-up is samples 2003 to 2017.
    Expect(
        Near(inputs[(2017 - 899) * kPlayInputs + next], 899 * kDt) && inputs[(2017 - 900) * kPlayInputs + next] == 90.0,
        "The time to the next set-up stops at 90 s");
    Expect(
        Near(inputs[(2003 + 1498) * kPlayInputs + last], 1498 * kDt) &&
            inputs[(2003 + 1499) * kPlayInputs + last] == 150.0,
        "The time since the last set-up stops at 150 s");
  }
  {
    // The largest 3 s speed up to the next set-up and since the last one. Two set-ups (samples 3003 to 3017
    // and 3603 to 3617) and five bursts of 3.1 s at speed 3.
    PlaySignals signals = Flat(6000, 1.0, 1.0, 12);
    for (const size_t start : {3000u, 3600u})
      for (size_t i = start; i < start + 21; ++i)
        signals.speed50[i] = 0;
    for (const size_t start : {1500u, 2850u, 3300u, 4000u, 5200u})
      for (size_t i = start; i < start + 31; ++i)
        signals.speed50[i] = 3;
    const std::vector<double> inputs = inputs_of(signals);
    const size_t to = Column("vmax_to_next_setup"), from = Column("vmax_from_last_setup"), v3 = Column("v3");
    const auto at = [&](size_t i, size_t column) { return inputs[i * kPlayInputs + column]; };
    Expect(
        Near(at(1515, v3), 3.0) && Near(at(3315, v3), 3.0) && at(1514, v3) < 2.99,
        "A burst's 3 s speed is 3 at its middle");
    // Between the two set-ups the burst at 3300 lies ahead and then behind.
    Expect(Near(at(3100, to), 3.0) && Near(at(3400, to), 1.0), "Up to the next set-up: the burst while it lies ahead");
    Expect(Near(at(3100, from), 1.0) && Near(at(3400, from), 3.0), "Since the last set-up: the burst once it is past");
    Expect(Near(at(3018, to), 3.0) && Near(at(3602, from), 3.0), "Two set-ups share the whole stretch between them");
    // Inside a set-up the speed is the set-up's own.
    Expect(at(3010, to) == at(3010, v3) && at(3010, to) < 0.5, "Inside a set-up the speed is its own");
    // A set-up reaches 90 s back, 899 samples, and no further: the burst at 2850 is seen from sample 2104
    // and not from 2103, whose next 60 s do not reach it.
    Expect(Near(at(2104, to), 3.0) && Near(at(2103, to), 1.0), "A set-up reaches 90 s back and no further");
    // Out of reach the next 60 s stand in, 599 samples: the burst's middle at 1515 is seen from 917 on.
    Expect(
        Near(at(917, to), 3.0) && at(916, to) < 2.99 && Near(at(886, to), 1.0),
        "Out of a set-up's reach the next 60 s stand in: " + Show(at(917, to)) + " " + Show(at(916, to)));
    // Behind a set-up: 150 s of "since", 1499 samples, then the last 60 s.
    Expect(
        Near(at(3618 + 1498, from), 3.0) && Near(at(3618 + 1499, from), 1.0),
        "A set-up is behind for 150 s: " + Show(at(3618 + 1498, from)) + " " + Show(at(3618 + 1499, from)));
    Expect(Near(at(5215 + 598, from), 3.0) && at(5215 + 599, from) < 2.99, "Then the last 60 s stand in");
    // And before the first set-up of all.
    Expect(Near(at(1515 + 598, from), 3.0) && at(1515 + 599, from) < 2.99, "Before any set-up the last 60 s stand in");
  }
  {
    // On a grid of an eighth of a second the lengths are exact: twelve quiet samples are 1.5 s and a set-up,
    // eleven are not. A second's mean is nine samples there; a block of Z zeros gives Z - 4 quiet samples.
    PlayModel eighth = model;
    eighth.period_ns = 125000000;
    const auto block = [&](size_t zeros) {
      PlaySignals signals = Flat(400, 1.0, 1.0, 12);
      for (size_t i = 200; i < 200 + zeros; ++i)
        signals.speed50[i] = 0;
      return Take(ComputePlayInputs(eighth, signals), "inputs")[100 * kPlayInputs + next];
    };
    Expect(Near(block(16), (213 - 100) * 0.125) && block(15) == 90.0, "A set-up of exactly 1.5 s is one");
  }
}

// ---- Decoding: each number of the model's `decode` block.

std::vector<double> LogOdds(std::initializer_list<std::pair<size_t, double>> pieces) {
  std::vector<double> log_odds;
  for (const auto& [samples, value] : pieces)
    log_odds.insert(log_odds.end(), samples, value);
  return log_odds;
}

void TheDecoding() {
  const PlayModel model = Model();
  using Runs = std::vector<std::pair<size_t, size_t>>;
  {
    // The switch penalty. Forty samples that speak for play by L each, in a stoppage: play pays twice the
    // penalty, 18, and gains 40 L.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{200, -1}, {40, 0.46}, {200, -1}}))) == Runs{{200, 240}},
        "Evidence of 18.4 for play outweighs two changes at 9");
    Expect(RunsOf(DecodePlay(model, LogOdds({{200, -1}, {40, 0.44}, {200, -1}}))).empty(), "Evidence of 17.6 does not");
    // And the other way round: a stoppage inside play.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{200, 1}, {100, -0.19}, {200, 1}}))) == Runs{{0, 200}, {300, 500}},
        "Evidence of 19 for a stoppage outweighs two changes");
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{200, 1}, {100, -0.17}, {200, 1}}))) == Runs{{0, 500}},
        "Evidence of 17 does not");
    PlayModel cheap = model;
    cheap.decode.switch_penalty = 8.5;
    Expect(
        RunsOf(DecodePlay(cheap, LogOdds({{200, -1}, {40, 0.44}, {200, -1}}))) == Runs{{200, 240}},
        "A model with a cheaper change decodes otherwise");
  }
  {
    // The shortest stoppage: 8 s. 79 samples are 7.9 s and are bridged; 80 are 8.008 s and stay.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{100, 8}, {79, -8}, {100, 8}}))) == Runs{{0, 279}},
        "A stoppage of 7.9 s between two plays is play");
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{100, 8}, {80, -8}, {100, 8}}))) == Runs{{0, 100}, {180, 280}},
        "A stoppage of 8.008 s stays");
    // A stoppage at either end of the run is never bridged.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{20, -8}, {100, 8}, {30, -8}, {100, 8}, {20, -8}}))) == Runs{{20, 250}},
        "The stoppages at a run's two ends stay, however short");
    PlayModel none = model;
    none.decode.minimum_stoppage_seconds = 0;
    Expect(
        RunsOf(DecodePlay(none, LogOdds({{100, 8}, {30, -8}, {100, 8}}))) == Runs{{0, 100}, {130, 230}},
        "A model without a shortest stoppage bridges none");
  }
  {
    // The shortest play: 3 s. 29 samples are 2.9 s and go; 30 are 3.003 s and stay.
    Expect(RunsOf(DecodePlay(model, LogOdds({{100, -8}, {29, 8}, {100, -8}}))).empty(), "A play of 2.9 s is none");
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{100, -8}, {30, 8}, {100, -8}}))) == Runs{{100, 130}},
        "A play of 3.003 s stays");
    // Short stoppages are bridged first: two plays of 2 s with 3 s between them are one of 7 s.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{100, -8}, {20, 8}, {30, -8}, {20, 8}, {100, -8}}))) == Runs{{100, 170}},
        "Stoppages are bridged before short plays are dropped");
    PlayModel none = model;
    none.decode.minimum_play_seconds = 0;
    Expect(
        RunsOf(DecodePlay(none, LogOdds({{100, -8}, {5, 8}, {100, -8}}))) == Runs{{100, 105}},
        "A model without a shortest play drops none");
  }
  {
    // The two lengths themselves, on a grid of an eighth of a second: a stoppage of exactly 8 s stays, a
    // play of exactly 3 s stays.
    PlayModel eighth = model;
    eighth.period_ns = 125000000;
    Expect(
        RunsOf(DecodePlay(eighth, LogOdds({{100, 8}, {64, -8}, {100, 8}}))) == Runs{{0, 100}, {164, 264}} &&
            RunsOf(DecodePlay(eighth, LogOdds({{100, 8}, {63, -8}, {100, 8}}))) == Runs{{0, 263}},
        "A stoppage of exactly 8 s is long enough");
    Expect(
        RunsOf(DecodePlay(eighth, LogOdds({{100, -8}, {24, 8}, {100, -8}}))) == Runs{{100, 124}} &&
            RunsOf(DecodePlay(eighth, LogOdds({{100, -8}, {23, 8}, {100, -8}}))).empty(),
        "A play of exactly 3 s is long enough");
  }
  {
    // Where neither state is ahead, a change is not made, and a run begins in the state its first sample
    // speaks for; with nothing to say, in a stoppage.
    Expect(RunsOf(DecodePlay(model, LogOdds({{50, 0}}))).empty(), "Evidence of nothing is a stoppage");
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{50, 1}}))) == Runs{{0, 50}}, "A run of play is play from its first sample");
    Expect(DecodePlay(model, {}).empty(), "No sample, no play");
    // Exactly 18: staying wins a tie.
    Expect(
        RunsOf(DecodePlay(model, LogOdds({{200, -1}, {36, 0.5}, {200, -1}}))).empty(),
        "Evidence that just pays for two changes changes nothing");
  }
  {
    // The count guard: 0.6 of the usual count. A hundred samples of ten, then thirty of 5.9 or of 6.1.
    const auto guarded = [&](double few) {
      std::vector<bool> play(250, false);
      std::vector<double> count(250, 10);
      for (size_t i = 0; i < 100; ++i)
        play[i] = true;
      for (size_t i = 150; i < 180; ++i) {
        play[i] = true;
        count[i] = few;
      }
      return RunsOf(GuardPlay(count, play, model.decode.count_guard_ratio));
    };
    Expect(guarded(5.9) == Runs{{0, 100}}, "A stretch at 0.59 of the usual count is taken out");
    Expect(guarded(6.1) == Runs{{0, 100}, {150, 180}}, "A stretch at 0.61 stays");
    // The stretch's median counts, not its mean: fourteen samples of nothing among thirty do not take it out.
    std::vector<bool> play(250, false);
    std::vector<double> count(250, 10);
    for (size_t i = 0; i < 100; ++i)
      play[i] = true;
    for (size_t i = 150; i < 180; ++i) {
      play[i] = true;
      count[i] = i < 164 ? 0 : 10;
    }
    Expect(RunsOf(GuardPlay(count, play, 0.6)).size() == 2, "The guard looks at a stretch's median count");
    count[164] = 0;
    count[165] = 0;
    Expect(RunsOf(GuardPlay(count, play, 0.6)).size() == 1, "And takes the stretch out once most of it is empty");
    Expect(
        GuardPlay({1, 2}, {true, true, true}, 0.6) == std::vector<bool>({true, true, true}),
        "Counts of another length change nothing");
    Expect(
        GuardPlay({}, {}, 0.6).empty() && RunsOf(GuardPlay(count, std::vector<bool>(250, false), 0.6)).empty(),
        "No play, nothing to guard");
  }
  {
    // The log-odds: the standardised inputs times the coefficients, plus the intercept, between the
    // log-odds of 0.0001 and of 0.9999.
    std::vector<double> inputs(3 * kPlayInputs);
    for (size_t j = 0; j < kPlayInputs; ++j) {
      inputs[j] = model.mean[j]; // every input at its mean: the intercept
      inputs[kPlayInputs + j] = model.mean[j] + (j == 7 ? 2 * model.scale[j] : 0); // one input two scales up
      inputs[2 * kPlayInputs + j] = model.mean[j] + 100 * model.scale[j] * (model.coefficient[j] > 0 ? 1 : -1);
    }
    const std::vector<double> log_odds = PlayLogOdds(model, inputs);
    Expect(
        log_odds.size() == 3 && Near(log_odds[0], model.intercept, 1e-12), "At the mean of every input: the intercept");
    Expect(Near(log_odds[1], model.intercept + 2 * model.coefficient[7], 1e-12), "An input counts by its coefficient");
    Expect(Near(log_odds[2], std::log(0.9999 / 0.0001), 1e-9), "Log-odds stop at those of 0.9999");
    for (size_t j = 0; j < kPlayInputs; ++j)
      inputs[j] = model.mean[j] - 100 * model.scale[j] * (model.coefficient[j] > 0 ? 1 : -1);
    Expect(Near(PlayLogOdds(model, inputs)[0], std::log(0.0001 / 0.9999), 1e-9), "And at those of 0.0001");
    Expect(PlayLogOdds(PlayModel(), inputs).empty(), "A model without a fit answers nothing");
  }
}

// ---- The period picker.

// A made-up run for the picker: play or not, a count and an x, a sample.
struct Scene {
  std::vector<bool> play;
  std::vector<double> count, x;
  Scene& Add(bool playing, size_t samples, double boxes = 10, double where = 0.5) {
    play.insert(play.end(), samples, playing);
    count.insert(count.end(), samples, boxes);
    x.insert(x.end(), samples, where);
    return *this;
  }
  Scene& Play(size_t samples, double boxes = 10, double where = 0.5) {
    return Add(true, samples, boxes, where);
  }
  Scene& Stop(size_t samples, double boxes = 10, double where = 0.5) {
    return Add(false, samples, boxes, where);
  }
  PlaySignals Signals(int64_t step_ns) const {
    PlaySignals signals = Flat(play.size(), 1.0, 0.1, 10);
    for (size_t i = 0; i < play.size(); ++i)
      signals.time_s[i] = static_cast<double>(static_cast<int64_t>(i) * step_ns) / 1e9;
    signals.count = count;
    signals.x_mean = x;
    return signals;
  }
  PlayDetection Detect(const PlayModel& model, int64_t step_ns = kPeriodNs) const {
    return PlayStretchesAndPeriods(model, Signals(step_ns), play);
  }
};
// Which stretch each period begins and ends with: {first stretch, last stretch} a period.
std::vector<std::pair<size_t, size_t>> Periods(const PlayDetection& detection) {
  std::vector<std::pair<size_t, size_t>> periods;
  for (size_t p = 0; p < detection.periods.size(); ++p) {
    size_t first = detection.play.size(), last = detection.play.size();
    for (size_t s = 0; s < detection.play.size(); ++s) {
      if (detection.play[s].start_ns == detection.periods[p].start_ns)
        first = s;
      if (detection.play[s].end_ns == detection.periods[p].end_ns)
        last = s;
    }
    if (detection.periods[p].number != static_cast<int>(p) + 1)
      first = last = detection.play.size() + 1; // a wrong number shows as a period of no stretch
    periods.emplace_back(first, last);
  }
  return periods;
}

void ThePicker() {
  const PlayModel model = Model();
  using Spans = std::vector<std::pair<size_t, size_t>>;
  {
    // Three periods of two plays each, a break of 50 s after each of the first two.
    const PlayDetection detection =
        Scene().Play(300).Stop(100).Play(300).Stop(500).Play(600).Stop(500).Play(300).Stop(100).Play(300).Detect(model);
    Expect(
        detection.play.size() == 5 && Periods(detection) == Spans({{0, 1}, {2, 2}, {3, 4}}),
        "Two breaks at a third and two thirds of the play make three periods");
    // The stretches themselves: from a stretch's first sample to one period after its last, in hundredths.
    Expect(
        detection.play[0].start_ns == 0 && detection.play[0].end_ns == 30030000000 &&
            detection.play[1].start_ns == 40040000000 && detection.play[1].end_ns == 70070000000,
        "A stretch runs from its first sample to one period after its last");
  }
  {
    // A break is a gap of 45 s: 449 samples are 44.94 s, 450 are 45.045 s.
    Expect(
        Periods(Scene().Play(600).Stop(449).Play(1200).Detect(model)) == Spans({{0, 1}}),
        "A gap of 44.9 s is no break");
    Expect(
        Periods(Scene().Play(600).Stop(450).Play(1200).Detect(model)) == Spans({{0, 0}, {1, 1}}),
        "A gap of 45.045 s is one");
  }
  {
    // The windows: a break is taken with 22 to 45 % or 55 to 80 % of the play before it.
    const auto periods = [&](size_t before) {
      return Scene().Play(before).Stop(500).Play(1000 - before).Detect(model).periods.size();
    };
    Expect(periods(210) == 1 && periods(230) == 2, "The first window opens at 22 % of the play");
    Expect(periods(440) == 2 && periods(460) == 1, "And closes at 45 %");
    Expect(periods(540) == 1 && periods(560) == 2, "The second window opens at 55 %");
    Expect(periods(790) == 2 && periods(810) == 1, "And closes at 80 %");
    // The edges themselves belong to a window, and a gap of exactly 45 s is a break. On a grid of an
    // eighth of a second every length is exact, so the shares are.
    PlayModel eighth = model;
    eighth.period_ns = 125000000;
    eighth.periods.windows = {{0.25, 0.5}};
    const auto exact = [&](size_t before, size_t gap, size_t after) {
      return Scene().Play(before).Stop(gap).Play(after).Detect(eighth, 125000000).periods.size();
    };
    Expect(exact(100, 500, 300) == 2 && exact(200, 500, 200) == 2, "A window's two edges are part of it");
    Expect(exact(99, 500, 301) == 1 && exact(201, 500, 199) == 1, "And what lies beyond them is not");
    Expect(exact(100, 360, 300) == 2 && exact(100, 359, 300) == 1, "A gap of exactly 45 s is a break");
    PlayModel other = model;
    other.periods.windows = {{0.05, 0.15}};
    Expect(
        Scene().Play(100).Stop(500).Play(900).Detect(other).periods.size() == 2 &&
            Scene().Play(300).Stop(500).Play(700).Detect(other).periods.size() == 1,
        "A model with another window finds another break");
  }
  {
    // Of two gaps in one window the longer is the break; of two equally long ones the first.
    Expect(
        Periods(Scene().Play(250).Stop(600).Play(100).Stop(500).Play(650).Detect(model)) == Spans({{0, 0}, {1, 2}}),
        "The longer gap of a window is the break");
    Expect(
        Periods(Scene().Play(250).Stop(500).Play(100).Stop(600).Play(650).Detect(model)) == Spans({{0, 1}, {2, 2}}),
        "Whichever of the two it is");
    PlayModel eighth = model;
    eighth.period_ns = 125000000;
    Expect(
        Periods(Scene().Play(250).Stop(500).Play(100).Stop(500).Play(650).Detect(eighth, 125000000)) ==
            Spans({{0, 0}, {1, 2}}),
        "Of two equally long gaps the first is the break");
  }
  {
    // A gap that ends with a faceoff at centre ice goes before a longer one that does not. The people's mean
    // x over the last 3 s of a gap, against 0.5 in play: 0.079 away is centre ice, 0.081 is not.
    const auto scene = [](double first, double second) {
      return Scene()
          .Play(250)
          .Stop(471)
          .Stop(29, 10, 0.5 + first)
          .Play(100)
          .Stop(571)
          .Stop(29, 10, 0.5 + second)
          .Play(650);
    };
    Expect(
        Periods(scene(0.079, 0.081).Detect(model)) == Spans({{0, 0}, {1, 2}}),
        "The shorter gap ends at centre ice and is the break");
    Expect(Periods(scene(0.079, 0.079).Detect(model)) == Spans({{0, 1}, {2, 2}}), "Both at centre ice: the longer");
    Expect(Periods(scene(0.081, 0.081).Detect(model)) == Spans({{0, 1}, {2, 2}}), "Neither at centre ice: the longer");
    Expect(Periods(scene(0.081, 0.079).Detect(model)) == Spans({{0, 1}, {2, 2}}), "The longer one at centre ice");
    Expect(Periods(scene(-0.079, 0.081).Detect(model)) == Spans({{0, 0}, {1, 2}}), "Either side of the centre counts");
    // The cue is taken over the gap's last 3 s: 29 samples. One sample far off pushes the mean 0.1 away
    // when it is among them, and does nothing when it is the sample before them.
    const auto one_off = [](size_t before_drop) {
      Scene scene;
      scene.Play(250).Stop(500).Play(100).Stop(571).Stop(29, 10, 0.7).Play(650);
      scene.x[750 - before_drop] = 0.5 + 2.9;
      return scene;
    };
    Expect(
        Periods(one_off(30).Detect(model)) == Spans({{0, 0}, {1, 2}}),
        "A sample more than 3 s before the faceoff does not count");
    Expect(Periods(one_off(29).Detect(model)) == Spans({{0, 1}, {2, 2}}), "A sample inside the last 3 s does");
    // What centre ice is: the median x of the people over the play, not the middle of the canvas.
    Scene shifted;
    shifted.Play(250, 10, 0.3)
        .Stop(471)
        .Stop(29, 10, 0.3)
        .Play(100, 10, 0.3)
        .Stop(571)
        .Stop(29, 10, 0.5)
        .Play(650, 10, 0.3);
    Expect(
        Periods(shifted.Detect(model)) == Spans({{0, 0}, {1, 2}}), "Centre ice is where the play's x has its median");
  }
  {
    // The picker guards its stretches by their count once more: a blip of play inside a break, with few
    // boxes, does not end the break for the picker. It stays a stretch of the play that was handed in.
    const auto blip = [&](const PlayModel& with, double boxes, size_t samples = 20) {
      return Scene().Play(600).Stop(200).Play(samples, boxes).Stop(300 - samples).Play(1200).Detect(with);
    };
    Expect(
        blip(model, 5.9).play.size() == 3 && Periods(blip(model, 5.9)) == Spans({{0, 0}, {2, 2}}),
        "A blip at 0.59 of the usual count does not split a break");
    Expect(Periods(blip(model, 6.1)) == Spans({{0, 2}}), "A blip at 0.61 does: two gaps of 20 s and 28 s are no break");
    PlayModel unguarded = model;
    unguarded.periods.count_guard_ratio = 0;
    Expect(Periods(blip(unguarded, 5.9)) == Spans({{0, 2}}), "A model without the picker's guard keeps every blip");
    // A model whose picker drops blips by length: 24 samples are 2.4 s, 25 are 2.5025 s.
    PlayModel dropping = model;
    dropping.periods.blip_seconds = 2.5;
    Expect(
        Periods(blip(dropping, 10, 24)) == Spans({{0, 0}, {2, 2}}) &&
            Periods(blip(dropping, 10, 25)) == Spans({{0, 2}}),
        "A model that drops blips of 2.5 s drops one of 2.4 s and keeps one of 2.5025 s");
    Expect(Periods(blip(model, 10, 24)) == Spans({{0, 2}}), "play-v1 drops no blip by its length");
    // A blip of exactly the length is dropped: twenty samples of an eighth of a second are 2.5 s.
    dropping.period_ns = 125000000;
    const auto exact = [&](size_t samples) {
      return Scene().Play(600).Stop(200).Play(samples).Stop(300 - samples).Play(1200).Detect(dropping, 125000000);
    };
    Expect(
        Periods(exact(20)) == Spans({{0, 0}, {2, 2}}) && Periods(exact(21)) == Spans({{0, 2}}),
        "A blip of exactly the length goes");
  }
  {
    // One break is two periods, none is one, and no play is no period.
    Expect(
        Periods(Scene().Play(300).Stop(500).Play(600).Detect(model)) == Spans({{0, 0}, {1, 1}}),
        "One break makes two periods, numbered 1 and 2");
    Expect(
        Periods(Scene().Stop(50).Play(300).Stop(100).Play(600).Stop(50).Detect(model)) == Spans({{0, 1}}),
        "No break makes one period from the first drop to the last whistle");
    const PlayDetection nothing = Scene().Stop(500).Detect(model);
    Expect(nothing.play.empty() && nothing.periods.empty(), "No play, no period");
    Expect(
        PlayStretchesAndPeriods(model, Flat(10, 1, 0, 10), std::vector<bool>(9, true)).play.empty(),
        "A mask of another length is no play");
  }
  {
    // A stretch's two ends are hundredths of a second as Python's round(x, 2) gives them: the nearest
    // hundredth of the number the double really is, the even one of two that are equally near.
    PlaySignals signals = Flat(12, 1, 0, 10);
    signals.time_s = {0.125, 0.25, 0.375, 0.8, 1.135, 2.0, 2.675, 3.0, 4.005, 4.5, 5.015, 6.0};
    std::vector<bool> play(12);
    for (size_t i = 0; i < 12; i += 2)
      play[i] = true;
    const PlayDetection detection = PlayStretchesAndPeriods(model, signals, play);
    const int64_t expected[6][2] = {{12, 23}, {38, 48}, {114, 124}, {267, 278}, {400, 411}, {501, 512}};
    bool same = detection.play.size() == 6;
    for (size_t i = 0; same && i < 6; ++i)
      same = detection.play[i].start_ns == expected[i][0] * 10000000 &&
          detection.play[i].end_ns == expected[i][1] * 10000000;
    Expect(same, "0.125 is 0.12, 0.375 is 0.38, 1.135 is 1.14, 2.675 is 2.67, 4.005 is 4.00 and 5.015 is 5.01");
    // A time no clock has rounds to nothing instead of to nonsense.
    signals.time_s[0] = kNaN;
    signals.time_s[2] = 1e300;
    const PlayDetection odd = PlayStretchesAndPeriods(model, signals, play);
    Expect(
        odd.play.size() == 6 && odd.play[0].start_ns == 0 && odd.play[1].start_ns == 0, "A time without a clock is 0");
  }
}

// ---- The whole detector, held to the program it was ported from.

void TheMeasuredDetector() {
  const PlayModel model = Model();
  const testdata::PlayCase game = testdata::MakePlayCaseGame();
  const auto& table = testdata::kPlayCaseGame;
  Expect(
      game.tracks.pts_ns.size() == table.samples && game.tracks.boxes.size() == table.boxes &&
          game.designed.size() == table.plays,
      "The made-up game has the table's samples, boxes and plays");
  Expect(game.rows_digest == table.rows_digest, "The made-up game is the one the table was written from, row for row");

  // The signals and the inputs, bit for bit as the measured detector had them.
  const PlaySignals signals = Take(ComputePlaySignals(game.tracks), "the made-up game has signals");
  uint64_t digest = testdata::kPlayCaseDigestSeed;
  for (size_t k = 0; k < signals.samples(); ++k)
    for (const double value :
         {signals.time_s[k],
          signals.count[k],
          signals.speed25[k],
          signals.speed50[k],
          signals.speed90[k],
          signals.still[k],
          signals.fast[k],
          signals.polarization[k],
          signals.x_mean[k]})
      digest = testdata::PlayCaseDigest(digest, value);
  Expect(
      digest == testdata::kPlayCaseSignalsDigest,
      "Every signal of every sample is the measured detector's, to the bit");
  const std::vector<double> inputs = Take(ComputePlayInputs(model, signals), "the made-up game has inputs");
  digest = testdata::kPlayCaseDigestSeed;
  for (const double value : inputs)
    digest = testdata::PlayCaseDigest(digest, value);
  Expect(
      digest == testdata::kPlayCaseInputsDigest, "Every input of every sample is the measured detector's, to the bit");

  // The stretches and the periods.
  const PlayDetection detection = Take(DetectPlay(model, game.tracks), "the made-up game has play");
  const size_t stretches = sizeof testdata::kPlayCaseStretches / sizeof testdata::kPlayCaseStretches[0];
  const size_t periods = sizeof testdata::kPlayCasePeriods / sizeof testdata::kPlayCasePeriods[0];
  bool same = detection.play.size() == stretches;
  for (size_t i = 0; same && i < stretches; ++i)
    same = detection.play[i].start_ns == testdata::kPlayCaseStretches[i].start * 10000000 &&
        detection.play[i].end_ns == testdata::kPlayCaseStretches[i].end * 10000000;
  Expect(same, "The play of the made-up game is the measured detector's, stretch for stretch");
  if (!same)
    for (const PlayStretch& stretch : detection.play)
      std::cerr << "  " << stretch.start_ns / 10000000 << " " << stretch.end_ns / 10000000 << '\n';
  same = detection.periods.size() == periods;
  for (size_t i = 0; same && i < periods; ++i)
    same = detection.periods[i].number == testdata::kPlayCasePeriods[i].number &&
        detection.periods[i].start_ns == testdata::kPlayCasePeriods[i].start * 10000000 &&
        detection.periods[i].end_ns == testdata::kPlayCasePeriods[i].end * 10000000;
  Expect(same, "And so are its periods");

  // What the detector makes of the game, against the game's own schedule: every play is found, its puck
  // drop within a second and a half, and three periods with the two breaks between them.
  Expect(detection.play.size() == game.designed.size(), "Each play of the schedule is one stretch");
  for (size_t i = 0; i < detection.play.size() && i < game.designed.size(); ++i) {
    const double drop = static_cast<double>(game.designed[i].first) * kDt;
    const double whistle = static_cast<double>(game.designed[i].second) * kDt;
    const double start = static_cast<double>(detection.play[i].start_ns) / 1e9;
    const double end = static_cast<double>(detection.play[i].end_ns) / 1e9;
    Expect(
        std::fabs(start - drop) <= 1.5 && end > start && end <= whistle + 2 && end >= whistle - 30,
        "Play " + std::to_string(i) + " is found where the schedule has it: " + Show(start) + " to " + Show(end) +
            " for " + Show(drop) + " to " + Show(whistle));
  }
  Expect(
      detection.periods.size() == 3 && detection.periods[0].end_ns == detection.play[4].end_ns &&
          detection.periods[1].start_ns == detection.play[5].start_ns &&
          detection.periods[1].end_ns == detection.play[9].end_ns &&
          detection.periods[2].start_ns == detection.play[10].start_ns,
      "Three periods of five plays, although the stoppage after the seventh play is the longest gap of all");

  // The game as a run's samples at 59.94 and at 29.97 frames a second: the grid takes the same instants, so
  // the detector is handed the same samples.
  for (const auto& [numerator, denominator, step] : {std::tuple{1001, 60000, 6}, std::tuple{1001, 30000, 3}}) {
    const auto pts = Run(
        (table.samples - 1) * static_cast<size_t>(step) + 1 + static_cast<size_t>(step) / 2, numerator, denominator);
    const PlayGrid grid = Take(SelectPlayGrid(model, pts), "the game's run has a grid");
    bool grid_same = grid.exact && grid.samples.size() == table.samples;
    for (size_t k = 0; grid_same && k < table.samples; ++k)
      grid_same = pts[grid.samples[k]] == game.tracks.pts_ns[k];
    Expect(grid_same, "A run of " + std::to_string(denominator) + "/1001 frames a second has the game's grid");
  }
}

// ---- What the detector refuses, and what it answers for nothing.

void TheRefusals() {
  const PlayModel model = Model();
  const PlayDetection nothing = Take(DetectPlay(model, PlayTracks{{}, {}, 1000}), "an empty run");
  Expect(nothing.play.empty() && nothing.periods.empty(), "A run without a sample has no play and no period");
  // Ids that never last half a second.
  PlayTracks fleeting;
  fleeting.canvas_width = 1000;
  for (size_t k = 0; k < 100; ++k) {
    fleeting.pts_ns.push_back(static_cast<int64_t>(k) * kPeriodNs);
    fleeting.boxes.push_back({k, 1000 + k, 100, 100, 40, 100});
  }
  Expect(
      Refuses(DetectPlay(model, fleeting).status(), absl::StatusCode::kFailedPrecondition, "keeps its id"),
      "A run whose ids never last half a second cannot be estimated, and is told so");
  // Bodies that never move.
  Expect(
      Refuses(
          DetectPlay(model, Tracks(100, {{1, 100, 600, 0, 0, 100}, {2, 300, 600, 0, 0, 100}})).status(),
          absl::StatusCode::kFailedPrecondition,
          "Nobody moves"),
      "A run in which nobody moves cannot be estimated");
  // What ComputePlaySignals refuses comes through.
  Expect(
      DetectPlay(model, PlayTracks{{0, 1}, {}, 0}).status().code() == absl::StatusCode::kInvalidArgument,
      "A canvas without width is refused by the whole detector too");
  PlaySignals uneven = Flat(100, 1.0, 0.1, 10);
  uneven.count.pop_back();
  Expect(
      DetectPlayFromSignals(model, uneven).status().code() == absl::StatusCode::kInvalidArgument,
      "Signals of different lengths are refused");
  // Signals that are fine give an answer: steady skating with nothing else is play or is not, and either
  // way it is an answer.
  Expect(DetectPlayFromSignals(model, Flat(600, 1.0, 0.1, 10)).ok(), "Flat signals have an answer");
  Expect(Take(DetectPlayFromSignals(model, PlaySignals()), "no signals").play.empty(), "No signals, no play");
}

} // namespace

int main() {
  TheModel();
  TheGrid();
  TheSignals();
  TheInputs();
  TheSetup();
  TheDecoding();
  ThePicker();
  TheMeasuredDetector();
  TheRefusals();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "play_stretches_test: all expectations hold\n";
  return 0;
}
