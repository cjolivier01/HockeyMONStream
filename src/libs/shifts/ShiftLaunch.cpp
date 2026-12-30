#include "hstream/src/libs/shifts/ShiftLaunch.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>

#include "yaml-cpp/yaml.h"

namespace hm::shifts {
namespace {

// A member of a YAML document by its path, without adding what is not there.
YAML::Node At(const YAML::Node& node, std::initializer_list<const char*> path) {
  YAML::Node value = node;
  for (const char* name : path) {
    if (!value.IsMap())
      return YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node child = static_cast<const YAML::Node&>(value)[name];
    if (!child.IsDefined())
      return YAML::Node(YAML::NodeType::Undefined);
    value.reset(child);
  }
  return value;
}

std::string Lower(std::string text) {
  for (char& c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// Whether a switch is on. A key that is not there, that has no value, or whose value is 0 or false is off;
// anything else is on, a value nobody can read among it: what is not plainly off was drawn.
bool On(const YAML::Node& node) {
  if (!node.IsDefined() || node.IsNull())
    return false;
  if (!node.IsScalar())
    return true;
  const std::string text = Lower(node.Scalar());
  return !(text.empty() || text == "0" || text == "false" || text == "no" || text == "off");
}

// A whole number of 64 bits, written in decimal digits with or without a sign.
std::optional<int64_t> Whole(const YAML::Node& node) {
  if (!node.IsDefined() || !node.IsScalar())
    return std::nullopt;
  const std::string& text = node.Scalar();
  size_t at = 0;
  const bool negative = !text.empty() && text[0] == '-';
  at += negative;
  if (at == text.size())
    return std::nullopt;
  int64_t value = 0;
  for (; at < text.size(); ++at) {
    const char digit = text[at];
    if (digit < '0' || digit > '9' || value > (INT64_MAX - (digit - '0')) / 10)
      return std::nullopt;
    value = value * 10 + (digit - '0');
  }
  return negative ? -value : value;
}

// The last part of a path: a launch names files where they stood on the host that ran it.
std::string FileName(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string Text(const YAML::Node& node) {
  return node.IsDefined() && node.IsScalar() ? node.Scalar() : std::string();
}

// A number as a launch writes a scale: digits with a point. 0 for anything else.
double Scale(const YAML::Node& node) {
  const std::string text = Text(node);
  double value = 0, place = 0;
  for (const char c : text) {
    if (c == '.' && place == 0) {
      place = 1;
    } else if (c >= '0' && c <= '9') {
      value = value * 10 + (c - '0');
      place *= 10;
    } else {
      return 0;
    }
  }
  return text.empty() ? 0 : place > 1 ? value / place : value;
}

} // namespace

absl::StatusOr<RunLaunch> ReadRunLaunch(const std::string& text) {
  RunLaunch launch;
  // Before the keys existed: a real board at the upper left, no generated one.
  launch.scoreboard.display = "real";
  launch.scoreboard.position = "upper-left";
  if (text.empty()) {
    launch.overlay_keys = "no launch archived";
    return launch;
  }
  YAML::Node root;
  try {
    root = YAML::Load(text);
  } catch (const YAML::Exception&) {
    return absl::FailedPreconditionError(
        "the run's archived launch configuration cannot be read, so nothing says what the run drew into its picture");
  }
  if (!root.IsMap())
    return absl::FailedPreconditionError(
        "the run's archived launch configuration is no document, so nothing says what the run drew into its picture");
  launch.archived = true;
  const YAML::Node cropper = At(root, {"resolved", "pipeline", "hmplaycropper"});
  const YAML::Node analytics = At(root, {"resolved", "pipeline", "player-analytics"});

  launch.no_crop = On(At(cropper, {"no-crop"}));
  if (On(At(cropper, {"plot-player-tracking"})))
    launch.drew.push_back("boxes on the tracked players (plot-player-tracking)");
  if (On(At(cropper, {"plot-play-tracking"})))
    launch.drew.push_back("the play tracker's marks (plot-play-tracking)");
  // An analytics layer is drawn only where its feature runs.
  for (const auto& [feature, layer] : {std::pair{"pose", "draw-pose"},
                                       std::pair{"jersey", "draw-jerseys"},
                                       std::pair{"action", "draw-actions"},
                                       std::pair{"team", "draw-teams"}})
    if (On(At(analytics, {feature, "enable"})) && On(At(analytics, {layer})))
      launch.drew.push_back(std::string("labels of the ") + feature + " analytics (player-analytics." + layer + ")");
  if (On(At(root, {"resolved", "output", "rink-map", "enable"})))
    launch.drew.push_back("a rink map burnt into the picture (output.rink-map.enable)");

  ScoreboardLaunch& board = launch.scoreboard;
  board.shown = On(At(cropper, {"show-scoreboard"}));
  board.projected_width = Text(At(cropper, {"scoreboard-projected-width"}));
  board.projected_height = Text(At(cropper, {"scoreboard-projected-height"}));
  const YAML::Node scale = At(cropper, {"scoreboard-scale"});
  board.scale = scale.IsDefined() ? Scale(scale) : 1.0;
  const YAML::Node settings = At(root, {"resolved", "rink", "scoreboard"});
  if (const YAML::Node position = At(settings, {"position"}); position.IsDefined())
    board.position = Text(position);
  if (const YAML::Node display = At(settings, {"display"}); display.IsDefined())
    board.display = Text(display);
  // The names widen a generated scoreboard. Without them it is taken at its widest.
  const YAML::Node home = At(settings, {"teams", "home", "name"}), away = At(settings, {"teams", "away", "name"});
  if (home.IsDefined() && away.IsDefined() && home.IsScalar() && away.IsScalar()) {
    board.longest_team_name = std::min<size_t>(std::max(home.Scalar().size(), away.Scalar().size()), 24);
    board.team_icon = !Text(At(settings, {"teams", "home", "icon"})).empty() ||
        !Text(At(settings, {"teams", "away", "icon"})).empty();
  }
  const auto width = Whole(At(cropper, {"output-width"})), height = Whole(At(cropper, {"output-height"}));
  if (width && height && *width > 0 && *height > 0 && *width <= 65536 && *height <= 65536) {
    launch.output_width = static_cast<int>(*width);
    launch.output_height = static_cast<int>(*height);
  }
  launch.overlay_keys =
      "output=" + (launch.output_width ? std::to_string(launch.output_width) + "x" + std::to_string(launch.output_height)
                                       : std::string("unstated")) +
      " show-scoreboard=" + (board.shown ? "1" : "0") + " display=" + board.display + " position=" + board.position +
      " scoreboard-scale=" + (scale.IsDefined() ? Text(scale) : std::string("unstated")) +
      " scoreboard-projected-width=" + (board.projected_width.empty() ? "unstated" : board.projected_width) +
      " scoreboard-projected-height=" + (board.projected_height.empty() ? "unstated" : board.projected_height) +
      " team-name-bytes=" + std::to_string(board.longest_team_name) + " team-icon=" + (board.team_icon ? "1" : "0");

  // The detector: the inference file the launch names, and that file as the launch archived it.
  const YAML::Node detector = At(root, {"resolved", "pipeline", "primary-gie"});
  const std::string inference = Text(At(detector, {"config-file"}));
  const std::string engine = Text(At(detector, {"model-engine-file"}));
  launch.bf16_detector = Lower(FileName(inference)).find("bf16") != std::string::npos ||
      Lower(FileName(engine)).find("bf16") != std::string::npos;
  const YAML::Node files = At(root, {"referenced-files"});
  if (files.IsSequence() && !inference.empty()) {
    for (const YAML::Node& file : files) {
      if (Text(At(file, {"path"})) != inference)
        continue;
      try {
        const YAML::Node contents = YAML::Load(Text(At(file, {"contents"})));
        launch.detector_labels = FileName(Text(At(contents, {"property", "labelfile-path"})));
        launch.detector_classes = Whole(At(contents, {"property", "num-detected-classes"})).value_or(0);
        launch.bf16_detector = launch.bf16_detector ||
            Lower(Text(At(contents, {"property", "hstream-prebuilt-precision"}))) == "bf16" ||
            Lower(FileName(Text(At(contents, {"property", "model-engine-file"})))).find("bf16") != std::string::npos;
      } catch (const YAML::Exception&) {
        // An inference file that cannot be read says nothing.
      }
    }
  }

  const YAML::Node stitcher = At(root, {"resolved", "pipeline", "hmstitcher"});
  launch.offset_left_ns = Whole(At(stitcher, {"left-frame-offset-ns"}));
  launch.offset_right_ns = Whole(At(stitcher, {"right-frame-offset-ns"}));
  const YAML::Node starts = At(root, {"resolved", "stitching", "input_start_times"});
  if (starts.IsMap())
    for (const auto& entry : starts)
      if (entry.first.IsScalar() && entry.second.IsScalar())
        launch.source_starts.emplace_back(FileName(entry.first.Scalar()), entry.second.Scalar());
  const auto first = [&](const char* side) {
    const YAML::Node chapters = At(root, {"resolved", "game", "videos", side});
    return chapters.IsSequence() && chapters.size() > 0 ? FileName(Text(chapters[0])) : std::string();
  };
  launch.first_chapter_left = first("left");
  launch.first_chapter_right = first("right");
  return launch;
}

std::vector<OverlayRectangle> LaunchRectangles(const RunLaunch& launch, int picture_width, int picture_height) {
  const double width = launch.output_width ? launch.output_width : picture_width;
  const double height = launch.output_height ? launch.output_height : picture_height;
  std::vector<OverlayRectangle> rectangles = {BrandMarkRectangle(width, height)};
  for (OverlayRectangle& rectangle : ScoreboardRectangles(launch.scoreboard, width, height))
    rectangles.push_back(std::move(rectangle));
  return rectangles;
}

} // namespace hm::shifts
