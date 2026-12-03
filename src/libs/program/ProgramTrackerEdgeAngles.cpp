#include "hstream/src/libs/program/ProgramTrackerEdgeAngles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
namespace {
constexpr const char* kCanonical = "rink.camera.fixed_edge_rotation_angle";
constexpr const char* kStage = "pipeline.ds-playtracker.";
constexpr std::array<const char*, 3> kAngle{
    "fixed-edge-rotation-angle",
    "fixed-edge-rotation-angle-left",
    "fixed-edge-rotation-angle-right"};

float Degrees(const YAML::Node& node) {
  const auto value = node.as<float>();
  if (!std::isfinite(value))
    throw std::invalid_argument("Fixed-edge camera rotation must be finite");
  return value;
}
int ExplicitRank(const config::ProgramConfiguration& config, const std::string& path) {
  const auto found = config.ranks.find(path);
  return found == config.ranks.end() ? -1 : found->second;
}
std::string Underscored(std::string key) {
  std::replace(key.begin(), key.end(), '-', '_');
  return key;
}

// The native configurator materializes canonical angles into the typed stage
// first. A native generic value that wins over a pair owns both sides unless
// an equally or more explicit native side is present.
YAML::Node TrackerStage(const config::ProgramConfiguration& config) {
  auto stage = YAML::Clone(config.values["pipeline"]["ds-playtracker"]);
  const auto canonical = get_node(config.values, kCanonical);
  if (!canonical ||
      (!canonical->IsNull() && !canonical->IsScalar() && !(canonical->IsSequence() && canonical->size() == 2)))
    throw std::invalid_argument("Camera edge rotation requires null, an angle or [left, right]");
  if (!canonical->IsNull()) {
    if (canonical->IsSequence()) {
      Degrees((*canonical)[0]);
      Degrees((*canonical)[1]);
    } else {
      Degrees(*canonical);
    }
  }
  const int source = std::max(0, ExplicitRank(config, kCanonical));
  const auto rank = [&](unsigned i) { return ExplicitRank(config, std::string(kStage) + kAngle[i]); };
  const auto replace = [&](unsigned i) {
    const int destination = rank(i);
    return destination < source && !(destination < 0 && source == 0 && stage[kAngle[i]].IsDefined());
  };
  if (canonical->IsSequence() && !replace(0)) {
    for (unsigned i : {1U, 2U})
      if (rank(0) >= 1 && rank(i) < rank(0))
        stage.remove(kAngle[i]);
  } else if (canonical->IsSequence()) {
    stage.remove(kAngle[0]);
    for (unsigned i : {1U, 2U})
      if (replace(i))
        stage[kAngle[i]] = (*canonical)[i - 1];
  } else {
    if (!canonical->IsNull() && replace(0))
      stage[kAngle[0]] = *canonical;
    if (source > 0)
      for (unsigned i = canonical->IsNull() ? 0 : 1; i < kAngle.size(); ++i)
        if (replace(i))
          stage.remove(kAngle[i]);
  }
  return stage;
}
using Entry = std::pair<size_t, float>;
std::optional<Entry> Angle(const std::string& key, const YAML::Node& value) {
  auto where = std::find(kAngle.begin(), kAngle.end(), key);
  if (where == kAngle.end())
    return {};
  return Entry{static_cast<size_t>(where - kAngle.begin()), Degrees(value)};
}
void Apply(std::pair<float, float>& angles, const Entry& value) {
  if (value.first != 2)
    angles.first = value.second;
  if (value.first != 1)
    angles.second = value.second;
}
} // namespace

absl::StatusOr<std::pair<float, float>> ResolveProgramTrackerEdgeAngles(
    const config::ProgramConfiguration& config,
    const YAML::Node& baseline) {
  try {
    auto stage = TrackerStage(config);
    const auto backend =
        stitching::ParseMappingBackend(config.values["stitching"]["mapping_backend"].as<std::string>());
    if (!backend.ok())
      return backend.status();
    if (*backend == stitching::MappingBackend::kNona) {
      const auto framing = stitching::read_stitch_projection_framing(config.values);
      if (!framing.ok())
        return framing.status();
      if (framing->has_leveling_rotation()) {
        for (const auto* key : kAngle) {
          stage[key] = 0.f;
          stage.remove(Underscored(key));
          for (const auto* bag : {"properties", "private-properties"}) {
            auto properties = stage[bag];
            if (properties.IsMap()) {
              properties.remove(key);
              properties.remove(Underscored(key));
            }
          }
        }
      }
    }
    const auto fallback = get_node(baseline, kCanonical);
    if (!fallback || (!fallback->IsScalar() && !(fallback->IsSequence() && fallback->size() == 2)))
      return absl::InvalidArgumentError("Missing baseline fixed-edge camera angle");
    std::pair<float, float> angles = fallback->IsSequence()
        ? std::make_pair(Degrees((*fallback)[0]), Degrees((*fallback)[1]))
        : std::make_pair(Degrees(*fallback), Degrees(*fallback));
    std::array<std::optional<float>, 3> typed{};
    std::array<bool, 3> typed_after_private{};
    std::vector<Entry> private_values;
    for (size_t i = 0; i < kAngle.size(); ++i) {
      const auto dashed = stage[kAngle[i]];
      const auto node = dashed.IsDefined() ? dashed : stage[Underscored(kAngle[i])];
      if (node.IsDefined()) {
        typed[i] = Degrees(node);
        private_values.emplace_back(i, *typed[i]);
      }
    }
    for (const auto item : stage["private-properties"]) {
      if (auto entry = Angle(item.first.as<std::string>(), item.second))
        private_values.push_back(*entry);
    }
    // create_dsplaytracker_bin sets the serialized private configuration before
    // applying typed properties. A replacement private string supersedes the
    // earlier string. GstVideoPrep reapplies surviving typed keys generic first.
    for (const auto item : stage["properties"]) {
      auto name = item.first.as<std::string>();
      std::replace(name.begin(), name.end(), '_', '-');
      if (name == "plugin-private-config") {
        private_values.clear();
        typed_after_private.fill(false);
        std::string_view properties = item.second.Scalar();
        while (!properties.empty()) {
          const size_t end = properties.find(';');
          auto pair = properties.substr(0, end);
          const size_t equal = pair.find('=');
          if (!pair.empty() && (equal == pair.npos || pair.find('=', equal + 1) != pair.npos))
            return absl::InvalidArgumentError("Malformed camera plugin-private-config");
          if (!pair.empty()) {
            if (auto entry = Angle(std::string(pair.substr(0, equal)), YAML::Node(std::string(pair.substr(equal + 1)))))
              private_values.push_back(*entry);
          }
          if (end == properties.npos)
            break;
          properties.remove_prefix(end + 1);
        }
      } else if (auto entry = Angle(name, item.second)) {
        typed[entry->first] = entry->second;
        typed_after_private[entry->first] = true;
      }
    }
    std::array<bool, 3> private_keys{};
    for (auto value : private_values) {
      Apply(angles, value);
      private_keys[value.first] = true;
    }
    for (size_t i = 0; i < kAngle.size(); ++i)
      if (typed[i] && (typed_after_private[i] || !private_keys[i]))
        Apply(angles, {i, *typed[i]});
    return angles;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid Program tracker edge rotation: ") + error.what());
  }
}
} // namespace hm::program
