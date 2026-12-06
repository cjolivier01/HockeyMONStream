#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"

#include <algorithm>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
namespace {
int Rank(const config::ProgramConfiguration& config, const std::string& path) {
  const auto found = config.ranks.find(path);
  return found == config.ranks.end() ? 0 : found->second;
}

absl::StatusOr<bool> Flag(const YAML::Node& node, const std::string& path) {
  bool value = false;
  if (node.IsScalar() && (node.Scalar() == "0" || node.Scalar() == "1"))
    return node.Scalar() == "1";
  if (node.IsScalar() && YAML::convert<bool>::decode(node, value))
    return value;
  return absl::InvalidArgumentError(path + " must be a boolean");
}

std::string Dashed(std::string name) {
  std::replace(name.begin(), name.end(), '_', '-');
  return name;
}

// One switch of one shared element.
absl::StatusOr<bool> Switch(
    const config::ProgramConfiguration& config,
    const std::vector<std::string>& canonical,
    const std::string& element,
    const std::string& name) {
  const std::string settings = "pipeline." + element;
  const std::string own = settings + "." + name;
  // Every spelling of the name in one of the element's maps.
  const auto spelled = [&](const std::string& place) {
    std::vector<std::pair<std::string, YAML::Node>> found;
    const auto map = get_node(config.values, place);
    if (map && map->IsMap())
      for (const auto& entry : *map)
        if (entry.first.IsScalar() && Dashed(entry.first.as<std::string>()) == name)
          found.emplace_back(entry.first.as<std::string>(), entry.second);
    return found;
  };
  for (const auto& [key, value] : spelled(settings))
    if (key != name)
      return absl::InvalidArgumentError(settings + "." + key + " must be spelled with dashes: " + name);
  for (const auto& [key, value] : spelled(settings + ".properties"))
    return absl::InvalidArgumentError(settings + ".properties." + key + " is not read there; set " + own);

  bool enabled = false;
  int on = -1, off = -1;
  for (const auto& path : canonical) {
    const auto value = get_node(config.values, path);
    if (!value || !value->IsDefined())
      return absl::InvalidArgumentError("The effective configuration is missing " + path);
    const auto flag = Flag(*value, path);
    if (!flag.ok())
      return flag.status();
    int& rank = *flag ? on : off;
    rank = std::max(rank, Rank(config, path));
    enabled = enabled || *flag;
  }
  const int mapped = enabled ? on : off;
  const auto direct = get_node(config.values, own);
  if (direct && direct->IsDefined() && Rank(config, own) >= mapped) {
    const auto flag = Flag(*direct, own);
    if (!flag.ok())
      return flag.status();
    enabled = *flag;
  }

  const auto privately = spelled(settings + ".private-properties");
  if (privately.size() > 1)
    return absl::InvalidArgumentError(
        settings + ".private-properties holds " + name + " under two spellings: " + privately[0].first + " and " +
        privately[1].first);
  for (const auto& [key, value] : privately) {
    if (!value.IsScalar() || (value.Scalar() != "0" && value.Scalar() != "1"))
      return absl::InvalidArgumentError(settings + ".private-properties." + key + " must be 0 or 1");
    enabled = value.Scalar() == "1";
  }
  return enabled;
}
} // namespace

absl::StatusOr<ProgramDiagnosticDrawing> ResolveProgramDiagnosticDrawing(const config::ProgramConfiguration& config) {
  try {
    const std::vector<std::string> players = {"plot.debug_play_tracker", "plot.plot_individual_player_tracking"};
    const std::vector<std::string> play = {"plot.debug_play_tracker", "plot.plot_moving_boxes"};
    const auto player_tracking = Switch(config, players, "hmplaycropper", "plot-player-tracking");
    if (!player_tracking.ok())
      return player_tracking.status();
    const auto tracker_draw = Switch(config, play, "ds-playtracker", "draw");
    if (!tracker_draw.ok())
      return tracker_draw.status();
    const auto play_tracking = Switch(config, play, "hmplaycropper", "plot-play-tracking");
    if (!play_tracking.ok())
      return play_tracking.status();
    ProgramDiagnosticDrawing drawing;
    drawing.player_tracking = *player_tracking;
    drawing.tracker_draw = *tracker_draw;
    drawing.play_tracking = *play_tracking;
    return drawing;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid diagnostic drawing selection: ") + error.what());
  }
}

DiagnosticDrawingProperties DrawingProperties(const ProgramDiagnosticDrawing& drawing) {
  DiagnosticDrawingProperties properties;
  if (drawing.tracker_draw)
    properties.play_tracker += ";draw=1";
  if (drawing.player_tracking)
    properties.play_tracker += ";color-players=1";
  if (drawing.play_tracking)
    properties.cropper += ";plot-play-tracking=1";
  if (drawing.player_tracking)
    properties.cropper += ";plot-player-tracking=1";
  return properties;
}
} // namespace hm::program
