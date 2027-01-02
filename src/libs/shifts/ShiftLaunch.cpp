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

// A key's text. What is not there is no scalar, and what is no scalar has no text.
std::string Text(const YAML::Node& node) {
  return node.IsScalar() ? node.Scalar() : std::string();
}

// A whole number of 64 bits, written in decimal digits with or without a sign.
std::optional<int64_t> Whole(const std::string& text) {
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
std::optional<int64_t> Whole(const YAML::Node& node) {
  return Whole(Text(node));
}

// The last part of a path: a launch names files where they stood on the host that ran it.
std::string FileName(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// A number as a launch writes a scale: digits with a point. 0 for anything else.
double Scale(const std::string& text) {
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

// Whether a switch is plainly on: one of the words a launch writes for that. The Program crop is such a
// switch, and a launch that states it any other way counts as one without the crop.
bool PlainlyOn(const YAML::Node& node) {
  if (!node.IsScalar())
    return false;
  const std::string text = Lower(node.Scalar());
  return text == "1" || text == "true" || text == "yes" || text == "on" || text == "y";
}

// One place where a section of the pipeline states a setting: the key as the document spells it, with the
// group it stands in, and its value.
struct Stated {
  std::string key;
  YAML::Node value;
};

// Every place where a section states the setting `name`, which is spelled with dashes: the section's own
// key, and the same name among its `properties` and its `private-properties`, each with dashes or with
// underscores.
std::vector<Stated> Places(const YAML::Node& section, const std::string& name) {
  std::vector<Stated> places;
  const auto among = [&](const YAML::Node& map, const char* group) {
    if (!map.IsMap())
      return;
    for (const auto& entry : map) {
      if (!entry.first.IsScalar())
        continue;
      std::string dashed = entry.first.Scalar();
      std::replace(dashed.begin(), dashed.end(), '_', '-');
      if (dashed == name)
        places.push_back({group + entry.first.Scalar(), entry.second});
    }
  };
  among(section, "");
  among(At(section, {"properties"}), "properties.");
  among(At(section, {"private-properties"}), "private-properties.");
  return places;
}

// The first of the places that turns a switch on; null where none does.
const Stated* FirstOn(const std::vector<Stated>& places) {
  for (const Stated& place : places)
    if (On(place.value))
      return &place;
  return nullptr;
}

// The texts a launch gives one setting of the scoreboard, each once, in the order of the places. A place
// without a value is none. One whose value is no text is stated and says nothing: the empty text.
struct Texts {
  std::vector<std::string> values;
  bool without_value = false;
  void Add(const YAML::Node& node) {
    if (!node.IsDefined())
      return;
    if (node.IsNull()) {
      without_value = true;
      return;
    }
    const std::string text = Text(node);
    if (std::find(values.begin(), values.end(), text) == values.end())
      values.push_back(text);
  }
  // The one text, none where the launch states none, and the texts joined where they differ: a joined text
  // is no size and no position, and such a one is read as the widest.
  std::string Joined() const {
    std::string joined;
    for (const std::string& value : values)
      joined += (&value == &values.front() ? "" : "|") + value;
    return joined;
  }
};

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
  // The two documents this reader knows have this schema and the launch's settings under `resolved`.
  const YAML::Node resolved = At(root, {"resolved"});
  if (Text(At(root, {"schema"})) != "hstream-run-configuration-v1" || !resolved.IsMap()) {
    launch.other_kind = true;
    launch.overlay_keys = "a launch configuration of another kind";
    return launch;
  }
  launch.archived = true;
  // The AMD launcher archives its lowest layer, the baseline with the structural file's settings, as
  // `input-layers.defaults`. The configurator archives a `baseline` there and no `defaults`.
  launch.amd_launcher = At(root, {"input-layers", "defaults"}).IsMap();
  const YAML::Node cropper = At(resolved, {"pipeline", "hmplaycropper"});
  const YAML::Node analytics = At(resolved, {"pipeline", "player-analytics"});
  // A canonical setting counts beside the cropper's places in the AMD launcher's document, where that launcher
  // chooses between them when it starts, and in either document for a setting that no place states.
  const auto canonical_counts = [&](const std::vector<Stated>& places) {
    return launch.amd_launcher || places.empty();
  };

  const std::vector<Stated> crop = Places(cropper, "no-crop");
  if (const Stated* on = FirstOn(crop)) {
    launch.no_crop = true;
    launch.no_crop_key = on->key;
  } else if (const YAML::Node cropped = At(resolved, {"apply_camera", "crop_output_image"});
             canonical_counts(crop) && cropped.IsDefined() && !PlainlyOn(cropped)) {
    launch.no_crop = true;
    launch.no_crop_key = "apply_camera.crop_output_image";
  }
  // The players' boxes, by the cropper's switch for them, which two canonical switches map onto. The cropper
  // draws them into the Program picture.
  {
    const std::vector<Stated> places = Places(cropper, "plot-player-tracking");
    std::string key;
    if (const Stated* on = FirstOn(places))
      key = on->key;
    else if (canonical_counts(places))
      for (const char* canonical : {"debug_play_tracker", "plot_individual_player_tracking"})
        if (key.empty() && On(At(resolved, {"plot", canonical})))
          key = std::string("plot.") + canonical;
    if (!key.empty())
      launch.drew.push_back("boxes on the tracked players (" + key + ")");
  }
  // The play tracker's marks reach the picture by the play tracker's own `show`: with it on, that element
  // draws what each frame carries as drawing into the panorama, in place, and the cropper cuts the Program
  // picture out of that panorama. Its own marks are such a drawing where its `draw` is on; this reader does
  // not ask what the frames carried. A play tracker that is handed its private settings as one text may be
  // told to show by it. The AMD launcher gives its play tracker no `show`, whatever its document states, so
  // the section is read in the configurator's document alone. The cropper's `plot-play-tracking` is not
  // read, nor are the canonical switches that map onto it and onto the play tracker's `draw` read for the
  // marks: the cropper reads that key for the window its own `show` opens, and nothing of it is in the
  // Program picture.
  if (!launch.amd_launcher) {
    const YAML::Node tracker = At(resolved, {"pipeline", "ds-playtracker"});
    const std::vector<Stated> shows = Places(tracker, "show");
    if (const Stated* on = FirstOn(shows))
      launch.drew.push_back(
          "whatever drawing the frames carried, which the play tracker's own show puts into the panorama "
          "(ds-playtracker." +
          on->key + ")");
    for (const Stated& text : Places(tracker, "plugin-private-config"))
      if (!text.value.IsNull()) {
        launch.drew.push_back(
            "whatever the play tracker's settings say as one text, which a scan does not read (ds-playtracker." +
            text.key + ")");
        break;
      }
  }
  // An analytics layer is drawn only where its feature runs.
  for (const auto& [feature, layer] :
       {std::pair{"pose", "draw-pose"},
        std::pair{"jersey", "draw-jerseys"},
        std::pair{"action", "draw-actions"},
        std::pair{"team", "draw-teams"}})
    if (On(At(analytics, {feature, "enable"})) && On(At(analytics, {layer})))
      launch.drew.push_back(std::string("labels of the ") + feature + " analytics (player-analytics." + layer + ")");
  if (On(At(resolved, {"output", "rink-map", "enable"})))
    launch.drew.push_back("a rink map burnt into the picture (output.rink-map.enable)");
  // The sample application's own drawing element stands before the sinks and draws the boxes and labels of
  // the objects it is given.
  if (On(At(resolved, {"pipeline", "osd", "enable"})))
    launch.drew.push_back("the boxes and labels of the application's drawing element (pipeline.osd.enable)");
  // A launch can hand the cropper its private settings as one text (`properties.plugin-private-config`, in
  // the NVIDIA application), which then stands in place of the private settings that application makes from
  // the section's keys: the crop's, the boxes' and the scoreboard's among them. This reader does not take such
  // a text apart, wherever in the section it stands, so nothing it reads says what that cropper was given.
  for (const Stated& text : Places(cropper, "plugin-private-config"))
    if (!text.value.IsNull()) {
      launch.cropper_text_key = text.key;
      break;
    }

  ScoreboardLaunch& board = launch.scoreboard;
  board.shown = FirstOn(Places(cropper, "show-scoreboard")) != nullptr;
  const YAML::Node settings = At(resolved, {"rink", "scoreboard"});
  // What the launch gives one of the scoreboard's settings: the cropper's places, the canonical key where it
  // counts, and, where one of them has no value in the AMD launcher's document, the structural defaults'
  // canonical key, which is what that launcher takes for a setting without a value.
  const auto stated = [&](const char* name, const char* canonical) {
    Texts texts;
    const std::vector<Stated> places = Places(cropper, name);
    for (const Stated& place : places)
      texts.Add(place.value);
    if (canonical_counts(places))
      texts.Add(At(settings, {canonical}));
    if (launch.amd_launcher && texts.without_value)
      texts.Add(At(root, {"input-layers", "defaults", "rink", "scoreboard", canonical}));
    return texts;
  };
  board.projected_width = stated("scoreboard-projected-width", "projected_width").Joined();
  board.projected_height = stated("scoreboard-projected-height", "projected_height").Joined();
  // The largest scale the launch states: 1 where it states none.
  const Texts scales = stated("scoreboard-scale", "scoreboard_scale");
  std::string scale_text = "unstated";
  board.scale = 1.0;
  for (const std::string& value : scales.values)
    if (&value == &scales.values.front() || Scale(value) > board.scale) {
      board.scale = Scale(value);
      scale_text = value;
    }
  if (const Texts positions = stated("scoreboard-position", "position"); !positions.values.empty())
    board.position = positions.Joined();
  if (const YAML::Node display = At(settings, {"display"}); display.IsDefined())
    board.display = Text(display);
  // The names widen a generated scoreboard. Without them it is taken at its widest.
  const YAML::Node home = At(settings, {"teams", "home", "name"}), away = At(settings, {"teams", "away", "name"});
  if (home.IsScalar() && away.IsScalar()) {
    board.longest_team_name = std::min<size_t>(std::max(home.Scalar().size(), away.Scalar().size()), 24);
    board.team_icon = !Text(At(settings, {"teams", "home", "icon"})).empty() ||
        !Text(At(settings, {"teams", "away", "icon"})).empty();
  }
  // The Program output's size, where the cropper's section states one width and one height. The application
  // takes the last of its own key's two spellings and sets the section's `properties` after that, so places
  // that differ state no size here: the picture's own stands in, which gives the larger rectangles. The AMD
  // launcher resolves its output's size when it starts, and its document does not hold it.
  const auto side = [&](const char* name) -> std::optional<int64_t> {
    Texts texts;
    for (const Stated& place : Places(cropper, name))
      texts.Add(place.value);
    return texts.values.size() == 1 && !texts.without_value ? Whole(texts.values[0]) : std::nullopt;
  };
  const auto width = side("output-width"), height = side("output-height");
  if (!launch.amd_launcher && width && height && *width > 0 && *height > 0 && *width <= 65536 && *height <= 65536) {
    launch.output_width = static_cast<int>(*width);
    launch.output_height = static_cast<int>(*height);
  }
  launch.overlay_keys = "output=" +
      (launch.output_width ? std::to_string(launch.output_width) + "x" + std::to_string(launch.output_height)
                           : std::string("unstated")) +
      " show-scoreboard=" + (board.shown ? "1" : "0") + " display=" + board.display + " position=" + board.position +
      " scoreboard-scale=" + scale_text +
      " scoreboard-projected-width=" + (board.projected_width.empty() ? "unstated" : board.projected_width) +
      " scoreboard-projected-height=" + (board.projected_height.empty() ? "unstated" : board.projected_height) +
      " team-name-bytes=" + std::to_string(board.longest_team_name) + " team-icon=" + (board.team_icon ? "1" : "0");

  // The detector: the inference file the launch names, and that file as the launch archived it.
  const YAML::Node detector = At(resolved, {"pipeline", "primary-gie"});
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

  const YAML::Node stitcher = At(resolved, {"pipeline", "hmstitcher"});
  launch.offset_left_ns = Whole(At(stitcher, {"left-frame-offset-ns"}));
  launch.offset_right_ns = Whole(At(stitcher, {"right-frame-offset-ns"}));
  const YAML::Node starts = At(resolved, {"stitching", "input_start_times"});
  if (starts.IsMap())
    for (const auto& entry : starts)
      if (entry.first.IsScalar() && entry.second.IsScalar())
        launch.source_starts.emplace_back(FileName(entry.first.Scalar()), entry.second.Scalar());
  const auto first = [&](const char* side) {
    const YAML::Node chapters = At(resolved, {"game", "videos", side});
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
