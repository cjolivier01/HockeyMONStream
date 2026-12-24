#include "hstream/src/libs/program/ProgramScoreboardConfig.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/draw_display/Scorebug.h"

namespace hm::program {
namespace {
int Rank(const config::ProgramConfiguration& config, const std::string& path) {
  const auto found = config.ranks.find(path);
  return found == config.ranks.end() ? 0 : found->second;
}
YAML::Node Select(const config::ProgramConfiguration& config, const std::vector<std::string>& paths) {
  YAML::Node selected;
  int rank = -1;
  for (const auto& path : paths) {
    const auto value = get_node(config.values, path);
    if (value && Rank(config, path) >= rank) {
      selected.reset(YAML::Clone(*value));
      rank = Rank(config, path);
    }
  }
  return selected;
}
YAML::Node CropSetting(
    const config::ProgramConfiguration& config,
    const std::string& canonical,
    const std::string& native) {
  std::vector<std::string> paths;
  if (!canonical.empty())
    paths.push_back(canonical);
  std::string underscored = native;
  std::replace(underscored.begin(), underscored.end(), '-', '_');
  for (const auto* bag : {"", "properties.", "private-properties."}) {
    paths.push_back("pipeline.hmplaycropper." + std::string(bag) + underscored);
    paths.push_back("pipeline.hmplaycropper." + std::string(bag) + native);
  }
  return Select(config, paths);
}
YAML::Node BaselineOnNull(
    const config::ProgramConfiguration& config,
    const YAML::Node& value,
    const std::string& canonical) {
  if (!value.IsNull())
    return value;
  const auto baseline = config.layers.empty() ? std::nullopt : get_node(config.layers.front(), canonical);
  if (!baseline || !baseline->IsScalar())
    throw std::invalid_argument("Scoreboard reset requires its baseline value: " + canonical);
  return *baseline;
}
bool Flag(const YAML::Node& node) {
  if (node.IsScalar() && (node.Scalar() == "0" || node.Scalar() == "1"))
    return node.Scalar() == "1";
  return node.as<bool>();
}
double Number(const std::string& value) {
  size_t parsed = 0;
  const double number = std::stod(value, &parsed);
  if (parsed != value.size() || !std::isfinite(number))
    throw std::invalid_argument("Scoreboard numeric settings must be finite");
  return number;
}
int Dimension(const YAML::Node& node, int extent, double scale, bool scale_first) {
  const auto value = node.as<std::string>();
  if (value.empty())
    throw std::invalid_argument("Scoreboard dimension cannot be empty");
  const bool percent = value[0] == '%';
  if (scale_first) {
    // The shared cropper's scoreboard camera scales a size and then drops its
    // fraction, in this order of operations.
    const double scaled = scale * Number(percent ? value.substr(1) : value) * (percent ? extent / 100.0 : 1.0);
    if (!std::isfinite(scaled) || scaled < 2 || scaled > extent)
      throw std::invalid_argument("Scoreboard dimension must fit within the output");
    return static_cast<int>(scaled);
  }
  const double pixels = Number(percent ? value.substr(1) : value) * (percent ? extent / 100.0 : 1.0);
  // Match native truncation before applying scale, while bounding every cast.
  if (pixels < 1 || pixels > INT32_MAX)
    throw std::invalid_argument("Scoreboard dimension exceeds integer pixels");
  const double scaled = std::trunc(pixels) * scale;
  if (scaled < 2 || scaled > extent)
    throw std::invalid_argument("Scoreboard dimension must fit within the output");
  return static_cast<int>(scaled);
}
// What a launch does with its board. `real` draws the board itself: the
// overlay's switch is on and the display shows the board. `recognize` reads
// it with a layout, with the overlay shown or hidden.
struct BoardUse {
  bool visible, real, recognize;
  // A launch that neither draws the board nor reads it has no scoreboard, and
  // no use for corners.
  bool DrawnOrRead() const {
    return real || recognize;
  }
};
BoardUse ResolveBoardUse(const config::ProgramConfiguration& config, const scoreboard::ReadingSettings* readings) {
  using Mode = scoreboard::DisplayMode;
  const bool visible = Flag(CropSetting(config, {}, "show-scoreboard"));
  const bool real = visible && (!readings || readings->display == Mode::kReal || readings->display == Mode::kBoth);
  const bool recognize = readings && !readings->profile.empty();
  return {visible, real, recognize};
}
} // namespace
absl::StatusOr<std::optional<ProgramScoreboardConfig>> ResolveProgramScoreboardConfig(
    const config::ProgramConfiguration& config,
    int output_width,
    int output_height,
    ScoreboardSizes sizes,
    const scoreboard::ReadingSettings* readings,
    bool layout_capture) {
  try {
    using Mode = scoreboard::DisplayMode;
    const auto use = ResolveBoardUse(config, readings);
    const bool visible = use.visible, real = use.real, recognize = use.recognize;
    if (!use.DrawnOrRead() && !layout_capture)
      return std::nullopt;
    if (output_width < 2 || output_height < 2)
      return absl::InvalidArgumentError("Scoreboard requires positive output dimensions");
    const auto camera = get_node(config.values, "rink.scoreboard.camera");
    const bool independent = camera && (*camera)["enabled"].as<bool>();
    const auto polygon = independent
        ? (*camera)["polygon"]
        : CropSetting(config, "rink.scoreboard.perspective_polygon", "scoreboard-perspective-polygon");
    // The shared cropper asks for corners nobody has saved. The default
    // renderer and the scoreboard camera's own crop have nobody to ask.
    const bool selects = sizes == ScoreboardSizes::kSharedCropper && !independent;
    if (polygon.IsNull() && !selects)
      return absl::FailedPreconditionError("AMD scoreboard requires a saved polygon; select it before playback");
    ProgramScoreboardConfig result;
    result.show_real = real;
    if (visible && recognize && (readings->display == Mode::kGenerated || readings->display == Mode::kBoth)) {
      if (!readings->teams)
        return absl::InvalidArgumentError("A generated scoreboard requires rink.scoreboard.teams");
      result.graphic_teams = readings->teams;
    }
    result.polygon = {};
    if (polygon.IsNull()) {
      result.corners = ScoreboardCorners::kUnselected;
    } else if (polygon.IsSequence() && polygon.size() == 4) {
      for (size_t i = 0; i < 4; ++i) {
        if (!polygon[i].IsSequence() || polygon[i].size() != 2)
          return absl::InvalidArgumentError("Scoreboard polygon requires four x,y points");
        for (size_t j = 0; j < 2; ++j)
          result.polygon[i][j] = polygon[i][j].as<float>();
      }
    } else if (polygon.IsScalar()) {
      std::istringstream values(polygon.Scalar());
      std::string token;
      for (size_t i = 0; i < 8; ++i) {
        if (!std::getline(values, token, ','))
          return absl::InvalidArgumentError("Scoreboard native polygon requires eight coordinates");
        result.polygon[i / 2][i % 2] = Number(token);
      }
      if (std::getline(values, token, ',') || polygon.Scalar().back() == ',')
        return absl::InvalidArgumentError("Scoreboard native polygon has extra coordinates");
    } else {
      return absl::InvalidArgumentError("Scoreboard polygon requires four x,y points");
    }
    bool disabled = true;
    for (const auto& point : result.polygon)
      for (const auto number : point) {
        if (!std::isfinite(number))
          return absl::InvalidArgumentError("Scoreboard polygon must be finite");
        disabled = disabled && number == 0;
      }
    if (independent) {
      const auto dimensions = (*camera)["source_dimensions"];
      if (!dimensions.IsSequence() || dimensions.size() != 2)
        return absl::InvalidArgumentError("Scoreboard camera needs its source dimensions");
      auto region = scoreboard::MakeCameraRegion(result.polygon, dimensions[0].as<int>(), dimensions[1].as<int>(), 2);
      if (!region.ok())
        return region.status();
      result.camera_region = *region;
      result.polygon = region->polygon;
    } else if (disabled && result.corners == ScoreboardCorners::kSaved) {
      // The four zeros switch the overlay off. The shared cropper keeps its
      // placement all the same: the operator can still ask it for corners.
      if (!selects)
        return std::nullopt;
      result.corners = ScoreboardCorners::kSwitchedOff;
    }
    // Saved corners are coordinates in one stitched output, which they name.
    const bool saved = !independent && result.corners == ScoreboardCorners::kSaved;
    const auto generation = get_node(config.values, "rink.stitched_output_generation");
    if (saved && (!generation || !generation->IsScalar() || generation->Scalar().empty()))
      return absl::FailedPreconditionError("Scoreboard requires a saved output-generation identity");
    if (saved)
      result.generation = generation->Scalar();
    const double scale =
        Number(BaselineOnNull(
                   config,
                   Select(config, {std::begin(scoreboard::kScalePaths), std::end(scoreboard::kScalePaths)}),
                   "rink.scoreboard.scoreboard_scale")
                   .as<std::string>());
    if (scale <= 0)
      return absl::InvalidArgumentError("Scoreboard scale must be positive");
    result.scale = scale;
    const auto width = BaselineOnNull(
        config,
        CropSetting(config, "rink.scoreboard.projected_width", "scoreboard-projected-width"),
        "rink.scoreboard.projected_width");
    const auto height = BaselineOnNull(
        config,
        CropSetting(config, "rink.scoreboard.projected_height", "scoreboard-projected-height"),
        "rink.scoreboard.projected_height");
    const bool scale_first = independent && sizes == ScoreboardSizes::kSharedCropper;
    if (real) {
      result.requested_width = Dimension(width, output_width, scale, scale_first);
      result.requested_height = Dimension(height, output_height, scale, scale_first);
    }
    result.projected_width = width.as<std::string>();
    result.projected_height = height.as<std::string>();
    const auto position = BaselineOnNull(
        config,
        Select(config, {std::begin(scoreboard::kPositionPaths), std::end(scoreboard::kPositionPaths)}),
        "rink.scoreboard.position");
    const auto parsed = position.IsScalar() ? scoreboard::ParsePosition(position.Scalar()) : std::nullopt;
    if (!parsed)
      return absl::InvalidArgumentError("Scoreboard position requires upper-left, upper-center or upper-right");
    result.position = *parsed;
    const auto flip = [&](const std::string& path) {
      return BaselineOnNull(config, Select(config, {path}), path).as<bool>();
    };
    result.flip = {flip("rink.scoreboard.flip_horizontal"), flip("rink.scoreboard.flip_vertical")};
    const auto filter = get_node(config.values, "rink.scoreboard.resize_filter");
    const auto sharpen = get_node(config.values, "rink.scoreboard.sharpen_amount");
    if (!filter || !sharpen)
      return absl::InvalidArgumentError("Scoreboard filter settings must come from the baseline");
    if (filter->as<std::string>() != "bilinear" || Number(sharpen->as<std::string>()) != 0)
      return absl::UnimplementedError("AMD scoreboard currently requires bilinear sampling without sharpening");
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid Program scoreboard configuration: ") + error.what());
  }
}
absl::Status FitCombinedScoreboardPlan(
    scoreboard::Plan& plan,
    scoreboard::Position position,
    double scale,
    const scoreboard::Teams& teams) {
  const auto pair = draw_display::FitScoreboardPair(
      plan.output_width, plan.output_height, position, scale, plan.width, plan.height, teams);
  if (!pair)
    return absl::InvalidArgumentError("Program output is too small for both scoreboards");
  plan.left = pair->real_left;
  const int width = pair->real_width, height = pair->real_height;
  if (width == plan.width && height == plan.height)
    return absl::OkStatus();
  const double sx = double(plan.width - 1) / (width - 1), sy = double(plan.height - 1) / (height - 1);
  for (int row = 0; row < 3; ++row) {
    plan.inverse[3 * row] *= sx;
    plan.inverse[3 * row + 1] *= sy;
  }
  plan.width = width;
  plan.height = height;
  return scoreboard::ValidatePlan(plan) ? absl::OkStatus()
                                        : absl::InvalidArgumentError("Invalid fitted scoreboard transform");
}
absl::StatusOr<bool> ProgramScoreboardUnselected(const config::ProgramConfiguration& config) {
  try {
    // Corners matter to a launch that draws the board or reads it: a reader
    // needs them as the overlay does, with the overlay hidden too. Reading
    // settings that do not resolve draw and read nothing, and the runner the
    // launch has refuses them by their own message.
    const auto readings = scoreboard::ResolveReadingSettings(config.values);
    if (!readings.ok() || !ResolveBoardUse(config, &*readings).DrawnOrRead())
      return false;
    const auto camera = get_node(config.values, "rink.scoreboard.camera");
    if (camera && (*camera)["enabled"].as<bool>())
      return false;
    return CropSetting(config, "rink.scoreboard.perspective_polygon", "scoreboard-perspective-polygon").IsNull();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid Program scoreboard configuration: ") + error.what());
  }
}
absl::StatusOr<scoreboard::Plan> PrepareProgramScoreboard(
    const ProgramScoreboardConfig& config,
    const std::string& generation,
    int source_width,
    int source_height,
    int output_width,
    int output_height) {
  if (!config.camera_region && (generation.empty() || generation != config.generation))
    return absl::FailedPreconditionError("Scoreboard polygon belongs to a different output generation");
  if (config.camera_region) {
    source_width = config.camera_region->width;
    source_height = config.camera_region->height;
  }
  auto plan = scoreboard::MakePlan(
      config.polygon,
      source_width,
      source_height,
      output_width,
      output_height,
      config.requested_width,
      config.requested_height,
      config.position,
      config.flip,
      config.graphic_teams.has_value());
  if (plan.ok() && config.graphic_teams) {
    const auto fit = FitCombinedScoreboardPlan(*plan, config.position, config.scale, *config.graphic_teams);
    if (!fit.ok())
      return fit;
  }
  return plan;
}
} // namespace hm::program
