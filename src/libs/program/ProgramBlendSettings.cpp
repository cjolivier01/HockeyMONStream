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

// Lowest first in the order one layer's spellings outrank each other: the canonical key, the
// stitcher's private properties, the stitcher's own key. ResolveProgramUseCudaPanoN depends on it.
constexpr std::array<const char*, 5> kUseCudaPanoNPaths = {
    "stitching.use_cuda_pano_n",
    "pipeline.hmstitcher.private-properties.use_cuda_pano_n",
    "pipeline.hmstitcher.private-properties.use-cuda-pano-n",
    "pipeline.hmstitcher.use_cuda_pano_n",
    "pipeline.hmstitcher.use-cuda-pano-n"};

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
        return absl::InvalidArgumentError("Invalid configuration rank for " + std::string(path));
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

// The highest layer that names the setting decides, by the last of kUseCudaPanoNPaths it names.
// The rule is written out here and not beside the blend's in StitchingAlgorithms.cpp, because
// HockeyMONWeb's contract fingerprints that file and this setting has nothing for a browser to
// carry.
absl::StatusOr<RankedStitcherSwitch> ResolveProgramUseCudaPanoN(
    const std::array<YAML::Node, 3>& saved,
    const YAML::Node& effective,
    const std::map<std::string, int>& ranks) {
  auto layers = ResolveLayers(kUseCudaPanoNPaths, saved, effective, ranks);
  if (!layers.ok())
    return layers.status();
  YAML::Node selected(YAML::NodeType::Undefined);
  const char* selected_path = nullptr;
  int rank = 0;
  for (size_t layer = 0; layer < layers->size(); ++layer) {
    for (const char* path : kUseCudaPanoNPaths) {
      const auto value = get_node((*layers)[layer], path);
      if (value && !value->IsNull()) {
        selected.reset(*value);
        selected_path = path;
        rank = static_cast<int>(layer);
      }
    }
  }
  if (!selected.IsDefined())
    return absl::InvalidArgumentError("Effective baseline requires stitching.use_cuda_pano_n");
  try {
    const auto text = selected.as<std::string>();
    return RankedStitcherSwitch{text == "1" ? true : text == "0" ? false : selected.as<bool>(), rank};
  } catch (const YAML::Exception&) {
    // The spelling that held the value, and the value where it is text.
    return absl::InvalidArgumentError(
        std::string(selected_path) + (selected.IsScalar() ? " is '" + selected.Scalar() + "'" : " is not a value") +
        ": it has to be true or false");
  }
}
} // namespace hm::program
