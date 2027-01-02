#include "hstream/src/libs/shifts/ShiftGate.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "src/libs/shifts/GateModelV1.h"

namespace hm::shifts {
namespace {

struct EmbeddedModel {
  const char* id;
  const char* text;
};
constexpr EmbeddedModel kModels[] = {{"gate-v1", kGateModelV1}};

constexpr std::array<const char*, kGateInputs> kInputNames =
    {"log_h", "log_h2", "speed", "speed2", "vy", "vy_towards", "vx", "cover", "score", "in_torso"};

// What the ten numbers are. These belong to their definition, as their names do, not to a fit.
constexpr double kSmallestHeight = 1.0; // a height below a pixel counts as one
constexpr double kSmallestArea = 1.0; // and an area below a square pixel
constexpr double kLargestSpeed = 6.0; // body heights a second, of the whole speed and across the picture
constexpr double kLargestVerticalSpeed = 3.0; // either way

absl::Status Refused(const std::string& member, const std::string& what) {
  return absl::InvalidArgumentError("gate model: " + member + " " + what);
}

// A member that is a list of kGateInputs numbers.
absl::Status Numbers(const json::Node& fit, const char* name, std::array<double, kGateInputs>* numbers) {
  const json::Node list = fit.Member(name);
  const std::string member = std::string("fit.") + name;
  if (!list)
    return Refused(member, "is missing");
  // What is no list has no elements.
  if (list.Size() != kGateInputs)
    return Refused(member, "is not a list of " + std::to_string(kGateInputs) + " numbers");
  for (size_t i = 0; i < kGateInputs; ++i) {
    const json::Node number = list.Element(i);
    if (!number.IsNumber() || !std::isfinite(number.real()))
      return Refused(member + "[" + std::to_string(i) + "]", "is not a number");
    (*numbers)[i] = number.real();
  }
  return absl::OkStatus();
}

// numpy.nan_to_num with nan=0: what is no number is 0, and an infinity the largest number of its sign.
double Finite(double value) {
  if (std::isnan(value))
    return 0.0;
  if (std::isinf(value))
    return value > 0 ? std::numeric_limits<double>::max() : std::numeric_limits<double>::lowest();
  return value;
}
double Held(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

} // namespace

const std::array<const char*, kGateInputs>& GateInputNames() {
  return kInputNames;
}

std::vector<std::string> GateModelIds() {
  std::vector<std::string> ids;
  for (const EmbeddedModel& model : kModels)
    ids.emplace_back(model.id);
  return ids;
}

absl::StatusOr<GateModel> LoadGateModel(std::string_view id) {
  std::string held;
  for (const EmbeddedModel& model : kModels) {
    if (id == model.id)
      return ParseGateModel(model.text);
    held += (held.empty() ? "" : ", ") + std::string(model.id);
  }
  return absl::NotFoundError("This build holds no gate model " + std::string(id) + " (it holds " + held + ")");
}

absl::StatusOr<GateModel> ParseGateModel(std::string_view text) {
  const auto root = json::Parse(text);
  if (!root.ok())
    return absl::InvalidArgumentError("gate model: not JSON: " + std::string(root.status().message()));
  if (!root->IsObject())
    return Refused("the document", "is not a JSON object");
  GateModel model;
  const json::Node id = root->Member("id");
  if (!id || !id.IsText() || id.text().empty())
    return Refused("id", "is not a name");
  model.id = id.text();
  // The inputs are code: a model fitted on other numbers, or on these in another order, is another library's.
  const json::Node inputs = root->Member("inputs");
  if (!inputs || !inputs.IsArray() || inputs.Size() != kGateInputs)
    return Refused("inputs", "does not name the " + std::to_string(kGateInputs) + " numbers this library computes");
  for (size_t i = 0; i < kGateInputs; ++i) {
    const json::Node name = inputs.Element(i);
    if (!name.IsText() || name.text() != kInputNames[i])
      return Refused(
          "inputs[" + std::to_string(i) + "]",
          std::string("is not ") + kInputNames[i] + ", the number this library computes there");
  }
  const json::Node fit = root->Member("fit");
  if (!fit || !fit.IsObject())
    return Refused("fit", "is not an object");
  for (const auto& [name, numbers] :
       {std::pair{"mean", &model.mean}, std::pair{"scale", &model.scale}, std::pair{"coefficient", &model.coefficient}})
    if (const absl::Status status = Numbers(fit, name, numbers); !status.ok())
      return status;
  for (size_t i = 0; i < kGateInputs; ++i)
    if (!(model.scale[i] > 0))
      return Refused("fit.scale[" + std::to_string(i) + "]", "is not above zero");
  const json::Node intercept = fit.Member("intercept");
  if (!intercept || !intercept.IsNumber() || !std::isfinite(intercept.real()))
    return Refused("fit.intercept", "is not a number");
  model.intercept = intercept.real();
  return model;
}

void GateInputs(const GateLook* looks, size_t count, double* inputs) {
  for (size_t i = 0; i < count; ++i) {
    const GateLook& look = looks[i];
    const double height = std::max(look.box.height, kSmallestHeight);
    const double speed = Held(Finite(static_cast<double>(look.speed_heights)), 0.0, kLargestSpeed);
    const double down =
        Held(Finite(static_cast<double>(look.velocity_y)) / height, -kLargestVerticalSpeed, kLargestVerticalSpeed);
    const double across = Held(std::fabs(Finite(static_cast<double>(look.velocity_x))) / height, 0.0, kLargestSpeed);
    // How much of this box the box that covers it most covers.
    double covered = 0.0;
    const double left = look.box.left, top = look.box.top;
    const double right = look.box.left + look.box.width, bottom = look.box.top + look.box.height;
    for (size_t j = 0; j < count; ++j) {
      if (j == i)
        continue;
      const CanvasBox& other = looks[j].box;
      const double width = std::max(std::min(right, other.left + other.width) - std::max(left, other.left), 0.0);
      const double tall = std::max(std::min(bottom, other.top + other.height) - std::max(top, other.top), 0.0);
      covered = std::max(covered, width * tall);
    }
    const double cover = covered / std::max(look.box.width * look.box.height, kSmallestArea);
    const double log_height = std::log(std::max(static_cast<double>(look.source_height), kSmallestHeight));
    double* row = inputs + i * kGateInputs;
    row[0] = log_height;
    row[1] = log_height * log_height;
    row[2] = speed;
    row[3] = speed * speed;
    row[4] = down;
    row[5] = std::max(down, 0.0);
    row[6] = across;
    row[7] = cover;
    row[8] = static_cast<double>(look.score);
    row[9] = static_cast<double>(look.in_torso);
  }
}

double GateScore(const GateModel& model, const double* inputs) {
  double score = 0.0;
  for (size_t i = 0; i < kGateInputs; ++i)
    score += (inputs[i] - model.mean[i]) / model.scale[i] * model.coefficient[i];
  return score + model.intercept;
}

double GateThreshold(std::vector<double> scores, double share) {
  if (scores.empty())
    return std::numeric_limits<double>::quiet_NaN();
  std::sort(scores.begin(), scores.end());
  const double count = static_cast<double>(scores.size());
  const double quantile = 1.0 - share;
  // numpy's place of a quantile among `count` ascending values, method "linear".
  const double place = (count - 1) * quantile;
  if (place >= count - 1)
    return scores.back();
  if (place < 0)
    return scores.front();
  const double below = std::floor(place);
  const double weight = place - below;
  const double a = scores[static_cast<size_t>(below)], b = scores[static_cast<size_t>(below) + 1];
  const double step = b - a;
  // numpy's interpolation between two values: from the nearer one.
  return weight >= 0.5 ? b - step * (1 - weight) : a + step * weight;
}

} // namespace hm::shifts
