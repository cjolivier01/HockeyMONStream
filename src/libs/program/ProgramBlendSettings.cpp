#include "hstream/src/libs/program/ProgramBlendSettings.h"

#include <algorithm>
#include <string_view>
#include <vector>

#include "absl/strings/str_split.h"
#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
namespace {
constexpr std::array<const char*, 10> kBlendPaths = {
    "stitching.blend_mode",
    "stitching.blend_feather_fraction",
    "pipeline.hmstitcher.blend-mode",
    "pipeline.hmstitcher.blend_mode",
    "pipeline.hmstitcher.blend-feather-fraction",
    "pipeline.hmstitcher.blend_feather_fraction",
    "pipeline.hmstitcher.private-properties.blend-mode",
    "pipeline.hmstitcher.private-properties.blend_mode",
    "pipeline.hmstitcher.private-properties.blend-feather-fraction",
    "pipeline.hmstitcher.private-properties.blend_feather_fraction"};

constexpr std::array<const char*, 5> kMinimizePaths = {
    "stitching.minimize_blend",
    "pipeline.hmstitcher.minimize-blend",
    "pipeline.hmstitcher.minimize_blend",
    "pipeline.hmstitcher.private-properties.minimize-blend",
    "pipeline.hmstitcher.private-properties.minimize_blend"};

void CopyBlendValue(YAML::Node layer, const std::string& path, const YAML::Node& value) {
  const std::vector<std::string> keys = absl::StrSplit(path, '.');
  for (size_t i = 0; i + 1 < keys.size(); ++i)
    layer.reset(layer[keys[i]]);
  layer[keys.back()] = YAML::Clone(value);
}
template <size_t N>
absl::StatusOr<std::vector<YAML::Node>> ResolveLayers(
    const std::array<const char*, N>& paths,
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks) {
  std::vector<YAML::Node> layers(4);
  for (auto& layer : layers)
    layer = YAML::Node(YAML::NodeType::Map);
  for (const char* path : paths) {
    for (size_t i = 0; i < saved.size(); ++i) {
      if (const auto value = get_node(saved[i], path))
        CopyBlendValue(layers[i], path, *value);
    }
    if (const auto value = get_node(effective, path)) {
      const auto found = ranks.find(path);
      const int rank = found == ranks.end() ? 0 : std::max(0, found->second);
      if (static_cast<size_t>(rank) >= layers.size())
        return absl::InvalidArgumentError("Invalid blend configuration rank for " + std::string(path));
      CopyBlendValue(layers[rank], path, *value);
    }
  }

  return layers;
}
} // namespace

absl::StatusOr<RankedBlendSettings> ResolveProgramBlendSettings(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks) {
  auto resolved = ResolveLayers(kBlendPaths, saved, effective, ranks);
  if (!resolved.ok())
    return resolved.status();
  const auto& layers = *resolved;

  auto settings = stitching::ResolveBlendSettings(layers);
  if (!settings.ok())
    return settings.status();
  RankedBlendSettings result{*settings};
  for (size_t rank = 0; rank < layers.size(); ++rank) {
    for (const char* path : kBlendPaths) {
      const auto value = get_node(layers[rank], path);
      if (value && !value->IsNull()) {
        int& selected =
            std::string_view(path).find("feather") == std::string_view::npos ? result.mode_rank : result.feather_rank;
        selected = static_cast<int>(rank);
      }
    }
  }
  return result;
}
absl::StatusOr<RankedMinimizeBlendSettings> ResolveProgramMinimizeBlendSettings(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks) {
  auto layers = ResolveLayers(kMinimizePaths, saved, effective, ranks);
  if (!layers.ok())
    return layers.status();
  auto enabled = stitching::ResolveMinimizeBlend(*layers);
  if (!enabled.ok())
    return enabled.status();
  RankedMinimizeBlendSettings result{*enabled, 0};
  for (size_t rank = 0; rank < layers->size(); ++rank) {
    for (const char* path : kMinimizePaths) {
      const auto value = get_node((*layers)[rank], path);
      if (value && !value->IsNull())
        result.rank = static_cast<int>(rank);
    }
  }
  return result;
}
} // namespace hm::program
