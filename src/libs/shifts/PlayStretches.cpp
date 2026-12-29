#include "hstream/src/libs/shifts/PlayStretches.h"

#include <json-glib/json-glib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <unordered_map>
#include <utility>

#include "absl/strings/str_cat.h"
#include "src/libs/shifts/PlayModelV1.h"

namespace hm::shifts {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// The models this build holds: an id and the text of its file.
struct EmbeddedModel {
  const char* id;
  const char* text;
};
constexpr EmbeddedModel kModels[] = {{"play-v1", kPlayModelV1}};

// The inputs this library computes, in the order ComputePlayInputs writes them. A model's `inputs` must be
// these.
constexpr std::array<const char*, kPlayInputs> kInputNames = {
    "v1",
    "v3",
    "v7",
    "v15",
    "v_rise3",
    "v_rise8",
    "v_fmax10",
    "v_pmax10",
    "v_fmax25",
    "v_pmax25",
    "v25_1",
    "v25_3",
    "v25_7",
    "v90_1",
    "v90_3",
    "v90_7",
    "still_1",
    "still_3",
    "still_7",
    "fast_1",
    "fast_3",
    "fast_7",
    "pol_1",
    "pol_3",
    "pol_7",
    "v_fmin6",
    "v_pmin6",
    "v_fmin12",
    "v_pmin12",
    "v_fmin25",
    "v_pmin25",
    "v_fmin45",
    "v_pmin45",
    "still_fmax12",
    "still_fmax25",
    "still_pmax12",
    "still_pmax25",
    "t_next_setup",
    "t_last_setup",
    "vmax_to_next_setup",
    "vmax_from_last_setup",
    "in_setup",
    "n3",
    "n10",
    "n_rise8",
    "n_vs_past20",
    "n_vs_fut20",
    "n_pmax15",
};

// What a speed is. These belong to the inputs' definition, as their names do, not to a fit.
constexpr size_t kSpeedBaseline = 5; // grid samples between the two boxes of a speed: half a second
constexpr double kSpeedShortest = 0.3, kSpeedLongest = 0.8; // seconds the two boxes may lie apart
constexpr double kSmallestHeight = 1.0; // a box has a speed when it is higher than this many pixels
constexpr double kStillBelow = 0.35, kFastAbove = 1.0; // body heights a second
constexpr double kSlowestMeanSpeed = 1e-6; // below it nobody moves and the polarization means nothing
// The inputs' limits: how far the time to the next set-up and since the last one is counted, and the window
// that stands in where no set-up is in reach.
constexpr double kNextSetupLimit = 90.0, kLastSetupLimit = 150.0, kSetupSpeedWindow = 60.0;
// A probability is held this far from 0 and from 1 before its log-odds are taken.
constexpr double kProbabilityFloor = 1e-4;
// No grid is finer than this: an input's window is up to 150 s of samples, which the library holds in memory.
constexpr int64_t kShortestPeriodNs = 1000000;
// What stands in for a break's centre-ice cue where no sample lies in its last seconds, and for the run's
// own x where it has no play.
constexpr double kNoCentreCue = 0.5;

// ---- numpy's arithmetic, so that every sum and quantile rounds as the measured detector's did.

// numpy's sum of doubles: pairwise, with eight running sums a block.
double PairwiseSum(const double* a, size_t n) {
  if (n < 8) {
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i)
      sum += a[i];
    return sum;
  }
  if (n <= 128) {
    double r[8];
    for (size_t j = 0; j < 8; ++j)
      r[j] = a[j];
    size_t i = 8;
    for (; i < n - n % 8; i += 8)
      for (size_t j = 0; j < 8; ++j)
        r[j] += a[i + j];
    double sum = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
    for (; i < n; ++i)
      sum += a[i];
    return sum;
  }
  size_t half = n / 2;
  half -= half % 8;
  return PairwiseSum(a, half) + PairwiseSum(a + half, n - half);
}
double Mean(const std::vector<double>& values) {
  return PairwiseSum(values.data(), values.size()) / static_cast<double>(values.size());
}
// numpy's median: the middle value, or the mean of the two middle ones. NaN for no value and for a NaN.
double Median(std::vector<double> values) {
  if (values.empty())
    return kNaN;
  for (const double value : values)
    if (std::isnan(value))
      return kNaN;
  std::sort(values.begin(), values.end());
  const size_t n = values.size();
  return n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2.0;
}
// numpy's percentile of ascending values, method "linear". `q` is a share, not a percentage.
double Quantile(const std::vector<double>& ascending, double q) {
  const size_t n = ascending.size();
  const double place = static_cast<double>(n - 1) * q;
  if (place >= static_cast<double>(n - 1))
    return ascending[n - 1];
  const double below = std::floor(place);
  const double weight = place - below;
  const double a = ascending[static_cast<size_t>(below)], b = ascending[static_cast<size_t>(below) + 1];
  const double step = b - a;
  return weight >= 0.5 ? b - step * (1 - weight) : a + step * weight;
}
// Python's sum of floats since 3.12: Neumaier's compensated sum.
double CompensatedSum(const std::vector<double>& values) {
  if (values.empty())
    return 0.0;
  double sum = values[0], lost = 0.0;
  for (size_t i = 1; i < values.size(); ++i) {
    const double x = values[i], next = sum + x;
    lost += std::fabs(sum) >= std::fabs(x) ? (sum - next) + x : (x - next) + sum;
    sum = next;
  }
  return lost != 0.0 && std::isfinite(lost) ? sum + lost : sum;
}
// Python's round(seconds, 2), as whole hundredths: the nearest hundredth of the double's exact value, the
// even one of two that are equally near. 0 for a time no clock has.
int64_t Hundredths(double seconds) {
  if (!(std::fabs(seconds) < 9e9))
    return 0;
  char text[32];
  const auto written = std::to_chars(text, text + sizeof text, seconds, std::chars_format::fixed, 2);
  int64_t value = 0;
  bool negative = false;
  for (const char* at = text; at != written.ptr; ++at) {
    if (*at == '-')
      negative = true;
    else if (*at != '.')
      value = value * 10 + (*at - '0');
  }
  return negative ? -value : value;
}
// A value as a single-precision number holds it: the measured detector kept its per-sample signals so.
double Single(double value) {
  return static_cast<double>(static_cast<float>(value));
}
// Python's int(round(x)) for the lengths of windows: half goes to the even number.
size_t Frames(double seconds, double dt) {
  return static_cast<size_t>(std::max(1.0, std::nearbyint(seconds / dt)));
}

// ---- The detector's own helpers.

// Fills NaN along the array: straight lines between the values on either side, the nearest value at the
// ends. An array that is all NaN stays so.
std::vector<double> FillNan(std::vector<double> x) {
  std::vector<size_t> good;
  for (size_t i = 0; i < x.size(); ++i)
    if (!std::isnan(x[i]))
      good.push_back(i);
  if (good.empty() || good.size() == x.size())
    return x;
  size_t next = 0; // the first good index after i
  for (size_t i = 0; i < x.size(); ++i) {
    if (next < good.size() && good[next] == i) {
      ++next;
      continue;
    }
    if (next == 0) {
      x[i] = x[good.front()];
    } else if (next == good.size()) {
      x[i] = x[good.back()];
    } else {
      const size_t left = good[next - 1], right = good[next];
      const double slope = (x[right] - x[left]) / (static_cast<double>(right) - static_cast<double>(left));
      x[i] = slope * (static_cast<double>(i) - static_cast<double>(left)) + x[left];
    }
  }
  return x;
}
// Running sums of `x` with `before` copies of its first value in front and `after` copies of its last
// value behind: sums[i] is the sum of the first i of them, each added to the sum before it.
std::vector<double> RunningSums(const std::vector<double>& x, size_t before, size_t after) {
  std::vector<double> sums;
  sums.reserve(x.size() + before + after + 1);
  double sum = 0.0;
  sums.push_back(sum);
  for (size_t i = 0; i < before; ++i)
    sums.push_back(sum += x.front());
  for (const double value : x)
    sums.push_back(sum += value);
  for (size_t i = 0; i < after; ++i)
    sums.push_back(sum += x.back());
  return sums;
}
std::vector<double> Differences(const std::vector<double>& sums, size_t n, size_t k) {
  std::vector<double> out(n);
  for (size_t i = 0; i < n; ++i)
    out[i] = (sums[i + k] - sums[i]) / static_cast<double>(k);
  return out;
}
// The mean over an odd number of samples centred on each sample.
std::vector<double> Box(const std::vector<double>& x, double seconds, double dt) {
  size_t k = Frames(seconds, dt);
  if (k % 2 == 0)
    ++k;
  if (k == 1)
    return x;
  return Differences(RunningSums(x, k / 2, k / 2), x.size(), k);
}
// The mean over the samples that follow each sample, itself included, and over those before it.
std::vector<double> Lead(const std::vector<double>& x, double seconds, double dt) {
  const size_t k = Frames(seconds, dt);
  return Differences(RunningSums(x, 0, k), x.size(), k);
}
std::vector<double> Lag(const std::vector<double>& x, double seconds, double dt) {
  const size_t k = Frames(seconds, dt);
  return Differences(RunningSums(x, k, 0), x.size(), k);
}
// The smallest or the largest of x[i - before .. i + after], cut at the array's ends.
std::vector<double> Extreme(const std::vector<double>& x, size_t before, size_t after, bool largest) {
  std::vector<double> out(x.size());
  for (size_t i = 0; i < x.size(); ++i) {
    const size_t first = i >= before ? i - before : 0, last = std::min(x.size() - 1, i + after);
    double value = x[first];
    for (size_t j = first + 1; j <= last; ++j)
      if (largest ? x[j] > value : x[j] < value)
        value = x[j];
    out[i] = value;
  }
  return out;
}
std::vector<double> FutureMin(const std::vector<double>& x, double seconds, double dt) {
  return Extreme(x, 0, Frames(seconds, dt) - 1, false);
}
std::vector<double> PastMin(const std::vector<double>& x, double seconds, double dt) {
  return Extreme(x, Frames(seconds, dt) - 1, 0, false);
}
std::vector<double> FutureMax(const std::vector<double>& x, double seconds, double dt) {
  return Extreme(x, 0, Frames(seconds, dt) - 1, true);
}
std::vector<double> PastMax(const std::vector<double>& x, double seconds, double dt) {
  return Extreme(x, Frames(seconds, dt) - 1, 0, true);
}
std::vector<double> Minus(std::vector<double> a, const std::vector<double>& b) {
  for (size_t i = 0; i < a.size(); ++i)
    a[i] -= b[i];
  return a;
}
// The runs of true: where each begins and one past where it ends.
std::vector<std::pair<size_t, size_t>> Runs(const std::vector<bool>& mask) {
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
std::vector<double> Where(const std::vector<double>& values, const std::vector<bool>& mask) {
  std::vector<double> out;
  for (size_t i = 0; i < values.size(); ++i)
    if (mask[i])
      out.push_back(values[i]);
  return out;
}
bool AllNan(const std::vector<double>& values) {
  return std::all_of(values.begin(), values.end(), [](double value) { return std::isnan(value); });
}
double Seconds(const PlayModel& model) {
  return static_cast<double>(model.period_ns) / 1e9;
}

// ---- Reading a model.

absl::Status Refused(const std::string& member, const char* why) {
  return absl::InvalidArgumentError(absl::StrCat("play model: ", member, " ", why));
}
absl::Status Member(JsonObject* object, const std::string& path, const char* name, JsonNode** node) {
  *node = json_object_get_member(object, name);
  return *node ? absl::OkStatus() : Refused(path + name, "is missing");
}
absl::Status Object(JsonObject* parent, const std::string& path, const char* name, JsonObject** object) {
  JsonNode* node = nullptr;
  if (const auto status = Member(parent, path, name, &node); !status.ok())
    return status;
  if (!JSON_NODE_HOLDS_OBJECT(node))
    return Refused(path + name, "is not an object");
  *object = json_node_get_object(node);
  return absl::OkStatus();
}
absl::Status NumberOf(JsonNode* node, const std::string& where, double* value) {
  if (!JSON_NODE_HOLDS_VALUE(node) ||
      (json_node_get_value_type(node) != G_TYPE_DOUBLE && json_node_get_value_type(node) != G_TYPE_INT64))
    return Refused(where, "is not a number");
  *value = json_node_get_double(node);
  return absl::OkStatus();
}
absl::Status Number(JsonObject* object, const std::string& path, const char* name, double* value) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  return NumberOf(node, path + name, value);
}
absl::Status Integer(JsonObject* object, const std::string& path, const char* name, int64_t* value) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  if (!JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
    return Refused(path + name, "is not a whole number");
  *value = json_node_get_int(node);
  return absl::OkStatus();
}
absl::Status Array(JsonObject* object, const std::string& path, const char* name, JsonArray** array) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  if (!JSON_NODE_HOLDS_ARRAY(node))
    return Refused(path + name, "is not a list");
  *array = json_node_get_array(node);
  return absl::OkStatus();
}
absl::Status Numbers(JsonObject* object, const std::string& path, const char* name, std::vector<double>* values) {
  JsonArray* array = nullptr;
  if (const auto status = Array(object, path, name, &array); !status.ok())
    return status;
  if (json_array_get_length(array) != kPlayInputs)
    return Refused(path + name, "does not hold a number for each of the 48 inputs");
  values->resize(kPlayInputs);
  for (guint i = 0; i < kPlayInputs; ++i)
    if (const auto status =
            NumberOf(json_array_get_element(array, i), absl::StrCat(path, name, "[", i, "]"), &(*values)[i]);
        !status.ok())
      return status;
  return absl::OkStatus();
}

// ---- The period picker's candidates.

struct Break {
  double start = 0, end = 0, length = 0;
  double share = 0; // of the run's play that lies before it
  double centre = 0; // how far the people stand from the run's own centre when it ends
};

} // namespace

const std::array<const char*, kPlayInputs>& PlayInputNames() {
  return kInputNames;
}

std::vector<std::string> PlayModelIds() {
  std::vector<std::string> ids;
  for (const auto& model : kModels)
    ids.emplace_back(model.id);
  return ids;
}

absl::StatusOr<PlayModel> LoadPlayModel(std::string_view id) {
  for (const auto& model : kModels) {
    if (id != model.id)
      continue;
    auto parsed = ParsePlayModel(model.text);
    if (parsed.ok() && parsed->id != id)
      return absl::InternalError(absl::StrCat("play model: the file of ", id, " says that it is ", parsed->id));
    return parsed;
  }
  std::string held;
  for (const auto& model : kModels)
    absl::StrAppend(&held, held.empty() ? "" : ", ", model.id);
  return absl::NotFoundError(absl::StrCat("This build holds no play model ", id, " (it holds ", held, ")"));
}

absl::StatusOr<PlayModel> ParsePlayModel(std::string_view json) {
  const std::unique_ptr<JsonParser, void (*)(JsonParser*)> parser(
      json_parser_new(), [](JsonParser* p) { g_object_unref(p); });
  GError* error = nullptr;
  if (!json_parser_load_from_data(parser.get(), json.data(), static_cast<gssize>(json.size()), &error)) {
    const std::string why = error ? error->message : "unknown error";
    g_clear_error(&error);
    return absl::InvalidArgumentError("play model: not JSON: " + why);
  }
  JsonNode* root = json_parser_get_root(parser.get());
  if (!root || !JSON_NODE_HOLDS_OBJECT(root))
    return absl::InvalidArgumentError("play model: not a JSON object");
  JsonObject* top = json_node_get_object(root);

  PlayModel model;
  JsonNode* node = nullptr;
  if (const auto status = Member(top, "", "id", &node); !status.ok())
    return status;
  if (!JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
    return Refused("id", "is not text");
  model.id = json_node_get_string(node);

  JsonObject* sampling = nullptr;
  if (const auto status = Object(top, "", "sampling", &sampling); !status.ok())
    return status;
  if (const auto status = Integer(sampling, "sampling.", "period_ns", &model.period_ns); !status.ok())
    return status;
  if (const auto status = Integer(sampling, "sampling.", "exact_within_ns", &model.exact_within_ns); !status.ok())
    return status;
  if (model.period_ns < kShortestPeriodNs)
    return Refused("sampling.period_ns", "is not a grid's period: it is less than a millisecond");
  if (model.exact_within_ns < 0)
    return Refused("sampling.exact_within_ns", "is not a length of time");
  if (const auto status = Integer(sampling, "sampling.", "fitted_step", &model.fitted_step); !status.ok())
    return status;
  if (model.fitted_step <= 0)
    return Refused("sampling.fitted_step", "is not a number of samples");

  JsonArray* inputs = nullptr;
  if (const auto status = Array(top, "", "inputs", &inputs); !status.ok())
    return status;
  for (guint i = 0; i < json_array_get_length(inputs); ++i) {
    JsonNode* name = json_array_get_element(inputs, i);
    if (!JSON_NODE_HOLDS_VALUE(name) || json_node_get_value_type(name) != G_TYPE_STRING)
      return Refused(absl::StrCat("inputs[", i, "]"), "is not text");
    model.inputs.emplace_back(json_node_get_string(name));
  }
  // The inputs are code: a model fitted on other inputs, or on these in another order, is another library's.
  if (model.inputs.size() != kPlayInputs)
    return Refused("inputs", "does not name the 48 inputs this library computes");
  for (size_t i = 0; i < kPlayInputs; ++i)
    if (model.inputs[i] != kInputNames[i])
      return Refused(
          absl::StrCat("inputs[", i, "]"),
          absl::StrCat("is not ", kInputNames[i], ", the input this library computes there").c_str());

  JsonObject* fit = nullptr;
  if (const auto status = Object(top, "", "fit", &fit); !status.ok())
    return status;
  if (const auto status = Numbers(fit, "fit.", "mean", &model.mean); !status.ok())
    return status;
  if (const auto status = Numbers(fit, "fit.", "scale", &model.scale); !status.ok())
    return status;
  if (const auto status = Numbers(fit, "fit.", "coefficient", &model.coefficient); !status.ok())
    return status;
  if (const auto status = Number(fit, "fit.", "intercept", &model.intercept); !status.ok())
    return status;
  for (size_t i = 0; i < kPlayInputs; ++i)
    if (!(std::fabs(model.scale[i]) > 0))
      return Refused(absl::StrCat("fit.scale[", i, "]"), "is nothing an input can be divided by");

  JsonObject* decode = nullptr;
  if (const auto status = Object(top, "", "decode", &decode); !status.ok())
    return status;
  for (const auto& [name, value] :
       {std::pair{"switch_penalty", &model.decode.switch_penalty},
        std::pair{"minimum_stoppage_seconds", &model.decode.minimum_stoppage_seconds},
        std::pair{"minimum_play_seconds", &model.decode.minimum_play_seconds},
        std::pair{"count_guard_ratio", &model.decode.count_guard_ratio}})
    if (const auto status = Number(decode, "decode.", name, value); !status.ok())
      return status;

  JsonObject* setup = nullptr;
  if (const auto status = Object(top, "", "setup", &setup); !status.ok())
    return status;
  for (const auto& [name, value] :
       {std::pair{"speed_below", &model.setup.speed_below},
        std::pair{"still_share_above", &model.setup.still_share_above},
        std::pair{"seconds", &model.setup.seconds}})
    if (const auto status = Number(setup, "setup.", name, value); !status.ok())
      return status;

  JsonObject* periods = nullptr;
  if (const auto status = Object(top, "", "periods", &periods); !status.ok())
    return status;
  for (const auto& [name, value] :
       {std::pair{"minimum_gap_seconds", &model.periods.minimum_gap_seconds},
        std::pair{"blip_seconds", &model.periods.blip_seconds},
        std::pair{"count_guard_ratio", &model.periods.count_guard_ratio},
        std::pair{"centre_limit", &model.periods.centre_limit},
        std::pair{"centre_seconds", &model.periods.centre_seconds}})
    if (const auto status = Number(periods, "periods.", name, value); !status.ok())
      return status;
  JsonArray* windows = nullptr;
  if (const auto status = Array(periods, "periods.", "windows", &windows); !status.ok())
    return status;
  for (guint i = 0; i < json_array_get_length(windows); ++i) {
    const std::string where = absl::StrCat("periods.windows[", i, "]");
    JsonNode* window = json_array_get_element(windows, i);
    if (!JSON_NODE_HOLDS_ARRAY(window) || json_array_get_length(json_node_get_array(window)) != 2)
      return Refused(where, "is not a pair of shares");
    std::array<double, 2> shares{};
    for (guint side = 0; side < 2; ++side)
      if (const auto status = NumberOf(
              json_array_get_element(json_node_get_array(window), side),
              absl::StrCat(where, "[", side, "]"),
              &shares[side]);
          !status.ok())
        return status;
    model.periods.windows.push_back(shares);
  }
  return model;
}

absl::StatusOr<PlayGrid> SelectPlayGrid(const PlayModel& model, const std::vector<int64_t>& pts_ns) {
  const size_t n = pts_ns.size();
  for (size_t i = 1; i < n; ++i)
    if (pts_ns[i] <= pts_ns[i - 1])
      return absl::InvalidArgumentError(absl::StrCat("Sample ", i, " of the run does not lie after sample ", i - 1));
  PlayGrid grid;
  if (n == 0)
    return grid;
  if (n > 1) {
    std::vector<int64_t> steps(n - 1);
    for (size_t i = 1; i < n; ++i)
      steps[i - 1] = pts_ns[i] - pts_ns[i - 1];
    const auto middle = steps.begin() + static_cast<std::ptrdiff_t>((steps.size() - 1) / 2);
    std::nth_element(steps.begin(), middle, steps.end());
    grid.frame_period_ns = *middle;
  }
  grid.samples.push_back(0);
  for (size_t last = 0;;) {
    const int64_t place = pts_ns[last] + model.period_ns;
    // The first sample at or after the place, and the one before it: the nearer of the two.
    const size_t after = static_cast<size_t>(
        std::lower_bound(pts_ns.begin() + static_cast<std::ptrdiff_t>(last) + 1, pts_ns.end(), place) - pts_ns.begin());
    size_t taken = after;
    if (after == n) {
      // The run ends before the place. Its last sample stands there only within half a frame of it:
      // otherwise the run has no sample for this period, and none for a later one.
      if (n - 1 == last || place - pts_ns[n - 1] > grid.frame_period_ns / 2)
        break;
      taken = n - 1;
    } else if (after - 1 > last && place - pts_ns[after - 1] <= pts_ns[after] - place) {
      taken = after - 1;
    }
    grid.largest_offset_ns = std::max(grid.largest_offset_ns, std::abs(pts_ns[taken] - place));
    // The step from one grid sample to the next, while it is the same every time.
    const int64_t step = static_cast<int64_t>(taken - last);
    grid.step = grid.samples.size() == 1 || grid.step == step ? step : -1;
    grid.samples.push_back(taken);
    last = taken;
  }
  grid.step = std::max<int64_t>(grid.step, 0);
  grid.exact = grid.largest_offset_ns <= model.exact_within_ns;
  return grid;
}

absl::StatusOr<PlaySignals> ComputePlaySignals(const PlayTracks& tracks) {
  const size_t n = tracks.pts_ns.size();
  if (!(tracks.canvas_width > 0) || !std::isfinite(tracks.canvas_width))
    return absl::InvalidArgumentError("The canvas of the tracked boxes has no width");
  for (size_t i = 1; i < n; ++i)
    if (tracks.pts_ns[i] <= tracks.pts_ns[i - 1])
      return absl::InvalidArgumentError(absl::StrCat("Grid sample ", i, " does not lie after sample ", i - 1));
  for (size_t i = 0; i < tracks.boxes.size(); ++i) {
    const PlayBox& box = tracks.boxes[i];
    if (box.sample >= n)
      return absl::InvalidArgumentError(
          absl::StrCat("Tracked box ", i, " is of sample ", box.sample, ", and the grid has ", n));
    if (i > 0 && box.sample < tracks.boxes[i - 1].sample)
      return absl::InvalidArgumentError(absl::StrCat("Tracked box ", i, " is of a sample before box ", i - 1, "'s"));
    if (!std::isfinite(box.left) || !std::isfinite(box.top) || !std::isfinite(box.width) || !std::isfinite(box.height))
      return absl::InvalidArgumentError(absl::StrCat("Tracked box ", i, " holds a number that is not finite"));
  }

  PlaySignals signals;
  signals.time_s.resize(n);
  for (size_t k = 0; k < n; ++k)
    signals.time_s[k] = static_cast<double>(tracks.pts_ns[k]) / 1e9;
  signals.count.assign(n, 0.0);
  for (auto* signal :
       {&signals.speed25,
        &signals.speed50,
        &signals.speed90,
        &signals.still,
        &signals.fast,
        &signals.polarization,
        &signals.x_mean})
    signal->assign(n, kNaN);

  // Where each id was in the last samples: the sample, the box's bottom centre and its height.
  struct Seen {
    size_t sample;
    double x, y, height;
  };
  std::unordered_map<uint64_t, std::vector<Seen>> history;
  std::vector<double> xs, speeds;
  for (size_t first = 0; first < tracks.boxes.size();) {
    const size_t k = tracks.boxes[first].sample;
    size_t end = first;
    xs.clear();
    speeds.clear();
    double sum_x = 0.0, sum_y = 0.0; // of the velocities
    for (; end < tracks.boxes.size() && tracks.boxes[end].sample == k; ++end) {
      const PlayBox& box = tracks.boxes[end];
      const double x = box.left + box.width / 2.0, y = box.top + box.height;
      xs.push_back(x / tracks.canvas_width);
      auto& past = history[box.track_id];
      // Nothing older than the baseline is of use; an id that skipped samples keeps holes.
      size_t old = 0;
      while (old < past.size() && past[old].sample + kSpeedBaseline < k)
        ++old;
      past.erase(past.begin(), past.begin() + static_cast<std::ptrdiff_t>(old));
      if (!past.empty() && past.front().sample + kSpeedBaseline == k && box.height > kSmallestHeight) {
        const Seen& before = past.front();
        const double dt = signals.time_s[k] - signals.time_s[before.sample];
        // The mean of the two heights times the time. Two heights that make no length give no speed: the
        // measured detector divides by whatever their sum is, and stops with an error where it is nothing.
        const double scale = 0.5 * (box.height + before.height) * dt;
        if (dt > kSpeedShortest && dt < kSpeedLongest && scale > 0) {
          const double vx = (x - before.x) / scale, vy = (y - before.y) / scale;
          speeds.push_back(std::hypot(vx, vy));
          sum_x += vx;
          sum_y += vy;
        }
      }
      past.push_back({k, x, y, box.height});
    }
    signals.count[k] = static_cast<double>(end - first);
    signals.x_mean[k] = Single(Mean(xs));
    if (!speeds.empty()) {
      const double mean_speed = Mean(speeds);
      const double moving = static_cast<double>(speeds.size());
      size_t still = 0, fast = 0;
      for (const double speed : speeds) {
        still += speed < kStillBelow;
        fast += speed > kFastAbove;
      }
      signals.still[k] = Single(static_cast<double>(still) / moving);
      signals.fast[k] = Single(static_cast<double>(fast) / moving);
      if (mean_speed > kSlowestMeanSpeed)
        signals.polarization[k] = Single(std::hypot(sum_x, sum_y) / moving / mean_speed);
      std::sort(speeds.begin(), speeds.end());
      signals.speed25[k] = Single(Quantile(speeds, 0.25));
      signals.speed50[k] = Single(Quantile(speeds, 0.5));
      signals.speed90[k] = Single(Quantile(speeds, 0.9));
    }
    first = end;
  }
  return signals;
}

absl::StatusOr<std::vector<double>> ComputePlayInputs(const PlayModel& model, const PlaySignals& signals) {
  const size_t n = signals.samples();
  for (const auto* signal :
       {&signals.count,
        &signals.speed25,
        &signals.speed50,
        &signals.speed90,
        &signals.still,
        &signals.fast,
        &signals.polarization,
        &signals.x_mean})
    if (signal->size() != n)
      return absl::InvalidArgumentError("The play signals do not hold one value a sample each");
  if (model.period_ns < kShortestPeriodNs)
    return absl::InvalidArgumentError("The play model has no grid of a millisecond or more");
  if (n == 0)
    return std::vector<double>();
  const double dt = Seconds(model);
  const std::vector<double> v = FillNan(signals.speed50), v25 = FillNan(signals.speed25),
                            v90 = FillNan(signals.speed90), still = FillNan(signals.still),
                            fast = FillNan(signals.fast), pol = FillNan(signals.polarization);
  // The number of tracked boxes against the run's usual number: the median over the samples that have any.
  std::vector<double> some;
  for (const double count : signals.count)
    if (count > 0)
      some.push_back(count);
  const double usual = Median(std::move(some));
  std::vector<double> crowd(n);
  for (size_t i = 0; i < n; ++i)
    crowd[i] = signals.count[i] / (usual > 1.0 ? usual : 1.0);

  std::vector<std::vector<double>> columns;
  columns.reserve(kPlayInputs);
  // speed: the median speed at four time scales, its rise, its largest value ahead and behind
  const std::vector<double> v1 = Box(v, 1.0, dt), v3 = Box(v, 3.0, dt);
  columns.push_back(v1);
  columns.push_back(v3);
  columns.push_back(Box(v, 7.0, dt));
  columns.push_back(Box(v, 15.0, dt));
  columns.push_back(Minus(Lead(v, 3.0, dt), Lag(v, 3.0, dt)));
  columns.push_back(Minus(Lead(v, 8.0, dt), Lag(v, 8.0, dt)));
  columns.push_back(FutureMax(v3, 10.0, dt));
  columns.push_back(PastMax(v3, 10.0, dt));
  columns.push_back(FutureMax(v3, 25.0, dt));
  columns.push_back(PastMax(v3, 25.0, dt));
  // spread: how the speeds differ between people
  for (const auto* signal : {&v25, &v90, &still, &fast, &pol})
    for (const double seconds : {1.0, 3.0, 7.0})
      columns.push_back(Box(*signal, seconds, dt));
  // setup: the still set-up before a puck drop
  const std::vector<double> v2 = Box(v, 2.0, dt);
  for (const double horizon : {6.0, 12.0, 25.0, 45.0}) {
    columns.push_back(FutureMin(v2, horizon, dt));
    columns.push_back(PastMin(v2, horizon, dt));
  }
  const std::vector<double> still2 = Box(still, 2.0, dt);
  columns.push_back(FutureMax(still2, 12.0, dt));
  columns.push_back(FutureMax(still2, 25.0, dt));
  columns.push_back(PastMax(still2, 12.0, dt));
  columns.push_back(PastMax(still2, 25.0, dt));
  // The set-ups: the first and the last sample of each run of quiet samples that is long enough.
  const std::vector<double> still1 = Box(still, 1.0, dt);
  std::vector<bool> quiet(n);
  for (size_t i = 0; i < n; ++i)
    quiet[i] = v1[i] < model.setup.speed_below && still1[i] > model.setup.still_share_above;
  std::vector<std::pair<size_t, size_t>> setups;
  for (const auto& [first, end] : Runs(quiet))
    if (static_cast<double>(end - first) * dt >= model.setup.seconds)
      setups.emplace_back(first, end - 1);
  std::vector<double> to_next(n, kNextSetupLimit), since_last(n, kLastSetupLimit);
  std::vector<double> fastest_to_next = FutureMax(v3, kSetupSpeedWindow, dt),
                      fastest_since_last = PastMax(v3, kSetupSpeedWindow, dt);
  if (!setups.empty()) {
    size_t next = 0; // the first set-up that ends at or after i
    size_t begun = 0; // how many set-ups begin at or before i
    for (size_t i = 0; i < n; ++i) {
      while (next < setups.size() && setups[next].second < i)
        ++next;
      while (begun < setups.size() && setups[begun].first <= i)
        ++begun;
      if (next < setups.size())
        to_next[i] = std::min(static_cast<double>(setups[next].second - i) * dt, kNextSetupLimit);
      if (begun > 0)
        since_last[i] = std::min(static_cast<double>(i - setups[begun - 1].first) * dt, kLastSetupLimit);
    }
    // The largest 3 s speed between a sample and the next set-up's start, no further back than the limit
    // and than the set-up before; inside a set-up, the speed itself.
    const size_t reach = Frames(kNextSetupLimit, dt);
    for (size_t s = 0; s < setups.size(); ++s) {
      const auto [first, last] = setups[s];
      size_t from = first > reach ? first - reach : 0;
      if (s > 0)
        from = std::max(from, setups[s - 1].second + 1);
      double largest = -std::numeric_limits<double>::infinity();
      for (size_t i = first; i > from; --i) {
        largest = std::max(largest, v3[i - 1]);
        fastest_to_next[i - 1] = largest;
      }
      for (size_t i = first; i <= last; ++i)
        fastest_to_next[i] = v3[i];
    }
    // The largest 3 s speed since the last set-up's end, up to the limit and to the next set-up.
    for (size_t s = 0; s < setups.size(); ++s) {
      size_t until = std::min(n, setups[s].second + 1 + Frames(kLastSetupLimit, dt));
      if (s + 1 < setups.size())
        until = std::min(until, setups[s + 1].first);
      double largest = -std::numeric_limits<double>::infinity();
      for (size_t i = setups[s].second + 1; i < until; ++i) {
        largest = std::max(largest, v3[i]);
        fastest_since_last[i] = largest;
      }
    }
  }
  columns.push_back(std::move(to_next));
  columns.push_back(std::move(since_last));
  columns.push_back(std::move(fastest_to_next));
  columns.push_back(std::move(fastest_since_last));
  std::vector<double> in_setup(n);
  for (size_t i = 0; i < n; ++i)
    in_setup[i] = quiet[i] ? 1.0 : 0.0;
  columns.push_back(std::move(in_setup));
  // count: how many people are tracked, against the run's usual number
  const std::vector<double> crowd3 = Box(crowd, 3.0, dt), crowd5 = Box(crowd, 5.0, dt);
  columns.push_back(crowd3);
  columns.push_back(Box(crowd, 10.0, dt));
  columns.push_back(Minus(Lead(crowd, 8.0, dt), Lag(crowd, 8.0, dt)));
  columns.push_back(Minus(crowd5, Lag(crowd, 20.0, dt)));
  columns.push_back(Minus(crowd5, Lead(crowd, 20.0, dt)));
  columns.push_back(PastMax(crowd3, 15.0, dt));

  std::vector<double> inputs(n * kPlayInputs);
  for (size_t j = 0; j < kPlayInputs; ++j)
    for (size_t i = 0; i < n; ++i)
      inputs[i * kPlayInputs + j] = columns[j][i];
  return inputs;
}

std::vector<double> PlayLogOdds(const PlayModel& model, const std::vector<double>& inputs) {
  if (model.mean.size() != kPlayInputs || model.scale.size() != kPlayInputs || model.coefficient.size() != kPlayInputs)
    return {};
  std::vector<double> log_odds(inputs.size() / kPlayInputs);
  for (size_t i = 0; i < log_odds.size(); ++i) {
    double z = 0.0;
    for (size_t j = 0; j < kPlayInputs; ++j)
      z += (inputs[i * kPlayInputs + j] - model.mean[j]) / model.scale[j] * model.coefficient[j];
    z += model.intercept;
    const double p = std::clamp(1.0 / (1.0 + std::exp(-z)), kProbabilityFloor, 1.0 - kProbabilityFloor);
    log_odds[i] = std::log(p / (1.0 - p));
  }
  return log_odds;
}

std::vector<bool> DecodePlay(const PlayModel& model, const std::vector<double>& log_odds) {
  const size_t n = log_odds.size();
  std::vector<bool> play(n);
  if (n == 0)
    return play;
  const double dt = Seconds(model), penalty = model.decode.switch_penalty;
  // The path through stoppage (0) and play (1) with the largest sum of half the log-odds, counted for play
  // and against stoppage, less the penalty for each change. `from[i][s]`: the state before state s at i.
  std::vector<std::array<bool, 2>> from(n);
  double stoppage = -0.5 * log_odds[0], playing = 0.5 * log_odds[0];
  for (size_t i = 1; i < n; ++i) {
    const double half = 0.5 * log_odds[i];
    const double stay_stopped = stoppage, stop = playing - penalty;
    const double stay_playing = playing, start = stoppage - penalty;
    from[i][0] = !(stay_stopped >= stop);
    from[i][1] = stay_playing >= start;
    stoppage = (from[i][0] ? stop : stay_stopped) - half;
    playing = (from[i][1] ? stay_playing : start) + half;
  }
  bool state = playing > stoppage;
  for (size_t i = n; i-- > 0;) {
    play[i] = state;
    state = from[i][state ? 1 : 0];
  }
  // A stoppage too short between two stretches of play is play; then a stretch too short is none.
  if (model.decode.minimum_stoppage_seconds > 0) {
    std::vector<bool> stopped(n);
    for (size_t i = 0; i < n; ++i)
      stopped[i] = !play[i];
    for (const auto& [first, end] : Runs(stopped))
      if (first > 0 && end < n && static_cast<double>(end - first) * dt < model.decode.minimum_stoppage_seconds)
        std::fill(
            play.begin() + static_cast<std::ptrdiff_t>(first), play.begin() + static_cast<std::ptrdiff_t>(end), true);
  }
  if (model.decode.minimum_play_seconds > 0)
    for (const auto& [first, end] : Runs(play))
      if (static_cast<double>(end - first) * dt < model.decode.minimum_play_seconds)
        std::fill(
            play.begin() + static_cast<std::ptrdiff_t>(first), play.begin() + static_cast<std::ptrdiff_t>(end), false);
  return play;
}

std::vector<bool> GuardPlay(const std::vector<double>& count, const std::vector<bool>& play, double ratio) {
  std::vector<bool> guarded = play;
  if (count.size() != play.size())
    return guarded;
  const std::vector<double> in_play = Where(count, play);
  if (in_play.empty())
    return guarded;
  const double level = Median(in_play);
  for (const auto& [first, end] : Runs(play)) {
    const std::vector<double> here(
        count.begin() + static_cast<std::ptrdiff_t>(first), count.begin() + static_cast<std::ptrdiff_t>(end));
    if (Median(here) < ratio * level)
      std::fill(
          guarded.begin() + static_cast<std::ptrdiff_t>(first),
          guarded.begin() + static_cast<std::ptrdiff_t>(end),
          false);
  }
  return guarded;
}

PlayDetection PlayStretchesAndPeriods(
    const PlayModel& model,
    const PlaySignals& signals,
    const std::vector<bool>& play) {
  PlayDetection detection;
  const size_t n = signals.samples();
  if (play.size() != n || signals.count.size() != n || signals.x_mean.size() != n)
    return detection;
  const double dt = Seconds(model);
  const std::vector<double>& t = signals.time_s;
  // A stretch runs from its first sample to one period after its last.
  const auto stretches_of = [&](const std::vector<bool>& mask) {
    std::vector<std::pair<double, double>> stretches;
    for (const auto& [first, end] : Runs(mask))
      stretches.emplace_back(t[first], t[end - 1] + dt);
    return stretches;
  };
  const auto stretches = stretches_of(play);
  for (const auto& [start, end] : stretches)
    detection.play.push_back({Hundredths(start) * 10000000, Hundredths(end) * 10000000});
  if (stretches.empty())
    return detection;

  // The breaks the picker may take: the gaps of the play, guarded once more and without its blips, that
  // are long enough. Each with the share of the play before it and how near centre ice it ends.
  std::vector<bool> kept =
      model.periods.count_guard_ratio > 0 ? GuardPlay(signals.count, play, model.periods.count_guard_ratio) : play;
  for (const auto& [first, end] : Runs(kept))
    if (static_cast<double>(end - first) * dt <= model.periods.blip_seconds)
      std::fill(
          kept.begin() + static_cast<std::ptrdiff_t>(first), kept.begin() + static_cast<std::ptrdiff_t>(end), false);
  const auto pieces = stretches_of(kept);
  std::vector<double> lengths;
  for (const auto& [start, end] : pieces)
    lengths.push_back(end - start);
  const double total = CompensatedSum(lengths);
  const std::vector<double> x = FillNan(signals.x_mean);
  const std::vector<double> x_in_play = Where(x, kept);
  const double usual_x = x_in_play.empty() ? kNoCentreCue : Median(x_in_play);
  std::vector<Break> breaks;
  double before = 0.0;
  for (size_t piece = 0; piece + 1 < pieces.size(); ++piece) {
    before += pieces[piece].second - pieces[piece].first;
    Break gap;
    gap.start = pieces[piece].second;
    gap.end = pieces[piece + 1].first;
    gap.length = gap.end - gap.start;
    if (gap.length < model.periods.minimum_gap_seconds)
      continue;
    gap.share = before / total;
    std::vector<double> last_seconds;
    for (size_t i = 0; i < n; ++i)
      if (t[i] >= gap.end - model.periods.centre_seconds && t[i] < gap.end)
        last_seconds.push_back(x[i]);
    gap.centre = last_seconds.empty() ? kNoCentreCue : std::fabs(Mean(last_seconds) - usual_x);
    breaks.push_back(gap);
  }
  // For each window the longest break that ends at centre ice, else the longest; the first of equals.
  std::vector<int64_t> bounds = {detection.play.front().start_ns};
  for (const auto& window : model.periods.windows) {
    const Break* picked = nullptr;
    bool central = false;
    for (const Break& gap : breaks) {
      if (!(window[0] <= gap.share && gap.share <= window[1]))
        continue;
      const bool at_centre = gap.centre < model.periods.centre_limit;
      if (!picked || (at_centre && !central) || (at_centre == central && gap.length > picked->length)) {
        picked = &gap;
        central = at_centre;
      }
    }
    if (picked) {
      bounds.push_back(Hundredths(picked->start) * 10000000);
      bounds.push_back(Hundredths(picked->end) * 10000000);
    }
  }
  bounds.push_back(detection.play.back().end_ns);
  for (size_t i = 0; i + 1 < bounds.size(); i += 2)
    detection.periods.push_back({static_cast<int>(i / 2) + 1, bounds[i], bounds[i + 1]});
  return detection;
}

absl::StatusOr<PlayDetection> DetectPlayFromSignals(const PlayModel& model, const PlaySignals& signals) {
  if (signals.samples() == 0)
    return PlayDetection();
  auto inputs = ComputePlayInputs(model, signals);
  if (!inputs.ok())
    return inputs.status();
  // An input without a value at every sample is no input: the fit would answer with nothing for the run.
  if (AllNan(signals.speed50))
    return absl::FailedPreconditionError(
        "No tracked box of this run keeps its id for half a second, so nothing has a speed: play cannot be estimated");
  if (AllNan(signals.polarization))
    return absl::FailedPreconditionError("Nobody moves at any sample of this run: play cannot be estimated");
  const std::vector<bool> decoded = DecodePlay(model, PlayLogOdds(model, *inputs));
  return PlayStretchesAndPeriods(model, signals, GuardPlay(signals.count, decoded, model.decode.count_guard_ratio));
}

absl::StatusOr<PlayDetection> DetectPlay(const PlayModel& model, const PlayTracks& tracks) {
  auto signals = ComputePlaySignals(tracks);
  if (!signals.ok())
    return signals.status();
  return DetectPlayFromSignals(model, *signals);
}

} // namespace hm::shifts
