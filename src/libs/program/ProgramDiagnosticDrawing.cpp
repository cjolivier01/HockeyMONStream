#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"

#include <algorithm>
#include <optional>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
namespace {
// The layer that wrote a value: the user's is 1, the game's 2 and the
// launch's 3. Nothing is recorded for the baseline or the structural file.
std::optional<int> Written(const config::ProgramConfiguration& config, const std::string& path) {
  const auto found = config.ranks.find(path);
  if (found == config.ranks.end())
    return std::nullopt;
  return found->second;
}

// A canonical switch, read as the NVIDIA mapping reads it: one of YAML's
// words for a boolean. A number is none of them.
absl::StatusOr<bool> Canonical(const YAML::Node& node, const std::string& path) {
  bool value = false;
  if (node.IsNull() || !node.IsScalar() || !YAML::convert<bool>::decode(node, value))
    return absl::InvalidArgumentError(path + " must be a boolean, true or false");
  return value;
}

// An element's own key, or its private property. The element reads a number
// there, and the desktop writes one of YAML's words for a boolean: its
// Program player boxes checkbox saves `plot-player-tracking: true` beside the
// canonical switch. This reader takes 0, 1 and those words, and refuses
// everything else, which is stricter than the element: it would read another
// number as on and text that is no number as off.
//
// The NVIDIA application takes 0, 1 and the words for these three switches
// too: their fields are booleans there, and it hands the element 1 or 0.
// Where the two still differ is every other value. Another number, or text
// that is no such word, is refused here; there the error is printed and the
// switch keeps what it had. A word in mixed case (`tRuE`) is refused here and
// read there. See docs/amd-gpu.md.
absl::StatusOr<bool> Numbered(const YAML::Node& node, const std::string& path) {
  if (!node.IsScalar())
    return absl::InvalidArgumentError(path + " must be 0 or 1, or true or false");
  if (node.Scalar() == "0" || node.Scalar() == "1")
    return node.Scalar() == "1";
  bool value = false;
  if (!YAML::convert<bool>::decode(node, value))
    return absl::InvalidArgumentError(path + " must be 0 or 1, or true or false");
  return value;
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
  // The element's two groups of properties are maps where they are written
  // at all. The NVIDIA application refuses any other form, and a switch in
  // one would otherwise go unseen here.
  for (const auto* group : {".properties", ".private-properties"}) {
    const auto map = get_node(config.values, settings + group);
    if (map && map->IsDefined() && !map->IsMap())
      return absl::InvalidArgumentError(settings + group + " must be a map");
  }
  for (const auto& [key, value] : spelled(settings))
    if (key != name)
      return absl::InvalidArgumentError(settings + "." + key + " must be spelled with dashes: " + name);
  for (const auto& [key, value] : spelled(settings + ".properties"))
    return absl::InvalidArgumentError(settings + ".properties." + key + " is not read there; set " + own);

  // The canonical switches' layers; the baseline's count as layer zero.
  std::vector<std::pair<std::string, int>> sources;
  int highest = 0;
  for (const auto& path : canonical) {
    const auto value = get_node(config.values, path);
    if (!value || !value->IsDefined())
      return absl::InvalidArgumentError("The effective configuration is missing " + path);
    sources.emplace_back(path, Written(config, path).value_or(0));
    highest = std::max(highest, sources.back().second);
  }
  // The element's own key stands against a mapped value of some layer where a
  // layer above the baseline wrote the key at that layer or a higher one. It
  // also stands where only the structural file wrote it, with a value, and
  // the mapped value is the baseline's.
  const auto direct = get_node(config.values, own);
  const bool written = direct && direct->IsDefined();
  const auto layer = Written(config, own);
  const auto stands = [&](int mapped) {
    return layer ? *layer >= mapped && *layer >= 1 : written && !direct->IsNull() && mapped == 0;
  };
  // The NVIDIA mapping asks this first of the higher of the two canonical
  // layers, and reads neither switch where the key stands against it: a
  // switch that is no boolean is then no error. Otherwise both switches are
  // read. The mapped value is on when either is, and has the layer of the
  // highest switch that is on, or of the highest one when neither is.
  bool enabled = false, own_key = stands(highest);
  if (!own_key) {
    int on = -1;
    for (const auto& [path, rank] : sources) {
      const auto flag = Canonical(*get_node(config.values, path), path);
      if (!flag.ok())
        return flag.status();
      if (*flag)
        on = std::max(on, rank);
      enabled = enabled || *flag;
    }
    own_key = stands(enabled ? on : highest);
  }
  if (own_key) {
    const auto flag = Numbered(*direct, own);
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
    const auto flag = Numbered(value, settings + ".private-properties." + key);
    if (!flag.ok())
      return flag.status();
    enabled = *flag;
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
