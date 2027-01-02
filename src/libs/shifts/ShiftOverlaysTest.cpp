// What a run drew into its own picture. The rectangles are bounds stated from numbers, so the test draws
// what they bound: the brand mark and the generated scoreboard as draw_display draws them, alone and beside a
// real board, over a table of sizes, scales, names and positions, and holds every command inside. And what a
// launch says, key by key, with each key that is absent, in each of the two documents a run archives: the
// configurator's, as text, and the AMD launcher's, which that launcher's own functions make here and whose
// reading is held to what the same launcher hands its cropper for the launch.
#include "hstream/src/libs/shifts/ShiftOverlays.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/draw_display/Scorebug.h"
#include "hstream/src/libs/draw_display/Watermark.h"
#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramRunConfiguration.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/shifts/ShiftLaunch.h"

namespace {
using namespace hm::shifts;
using hm::draw_display::analytics::CommandList;
using hm::scoreboard::Position;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

struct Size {
  int width, height;
};
constexpr Size kSizes[] = {
    {1920, 1080},
    {3840, 2160},
    {3838, 2160},
    {7678, 4320},
    {7680, 4320},
    {1280, 720},
    {2560, 1440},
    {960, 540},
    {1000, 1000},
    {4096, 1716}};

// Whether every command lies inside the rectangle, to a hundredth of a pixel.
bool Inside(const CommandList& commands, const OverlayRectangle& rectangle, int width, int height, std::string* why) {
  const double left = rectangle.left * width - 0.01, right = rectangle.right * width + 0.01;
  const double top = rectangle.top * height - 0.01, bottom = rectangle.bottom * height + 0.01;
  for (size_t i = 0; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    const double x0 = std::min(command.x0, command.x1), x1 = std::max(command.x0, command.x1);
    const double y0 = std::min(command.y0, command.y1), y1 = std::max(command.y0, command.y1);
    if (x0 < left || x1 > right || y0 < top || y1 > bottom) {
      *why = "command " + std::to_string(i) + " spans " + std::to_string(x0) + ".." + std::to_string(x1) + " by " +
          std::to_string(y0) + ".." + std::to_string(y1) + ", outside " + std::to_string(left) + ".." +
          std::to_string(right) + " by " + std::to_string(top) + ".." + std::to_string(bottom);
      return false;
    }
  }
  return true;
}

std::string Named(const Size& size) {
  return std::to_string(size.width) + "x" + std::to_string(size.height);
}

void BrandMark() {
  // An output without a width or without a height has no mark: a rectangle of nothing.
  for (const Size& none : {Size{0, 1080}, Size{1920, 0}}) {
    const OverlayRectangle nothing = BrandMarkRectangle(none.width, none.height);
    Check(
        nothing.name == "brand" && nothing.left == 0 && nothing.right == 0 && nothing.top == 0 && nothing.bottom == 0,
        "no mark in an output of " + std::to_string(none.width) + " by " + std::to_string(none.height));
  }
  for (const Size& size :
       {Size{1920, 1080},
        Size{3840, 2160},
        Size{7678, 4320},
        Size{1280, 720},
        Size{3338, 1878},
        Size{400, 300},
        Size{300, 100},
        Size{640, 80},
        Size{200, 200}}) {
    CommandList commands;
    Check(
        hm::draw_display::AppendWatermark(&commands, size.width, size.height) && !commands.empty(),
        "the mark is drawn");
    const OverlayRectangle rectangle = BrandMarkRectangle(size.width, size.height);
    std::string why;
    Check(Inside(commands, rectangle, size.width, size.height, &why), "the brand mark at " + Named(size) + ": " + why);
    Check(rectangle.name == "brand" && rectangle.bottom == 1.0, "it reaches the bottom edge");
    // It is no wider than the mark and a pixel either side, and no higher than the mark and a pixel.
    Check(
        (rectangle.right - rectangle.left) * size.width <= 319.0 + 2.01 &&
            (rectangle.bottom - rectangle.top) * size.height <= 111.0 + 1.01,
        "the rectangle at " + Named(size) + " is the mark's size");
  }
  // At 1920 by 1080: 319 wide from 350.9 before the right edge, 111 high, a pixel wider on each side.
  const OverlayRectangle full = BrandMarkRectangle(1920, 1080);
  Check(std::fabs(full.left * 1920 - (1920 - 350.9 - 1)) < 1e-9, "its left edge");
  Check(std::fabs(full.right * 1920 - (1920 - 31.9 + 1)) < 1e-9, "its right edge");
  Check(std::fabs(full.top * 1080 - (1080 - 111 - 1)) < 1e-9, "its top edge");
  // The same share of a picture of any size: a copy of the Program picture shows the mark at the same place.
  const OverlayRectangle output = BrandMarkRectangle(7678, 4320);
  Check(output.left > full.left && output.top > full.top, "in a larger output it is a smaller share");
  const OverlayRectangle none = BrandMarkRectangle(0, 100);
  Check(none.left == 0 && none.right == 0 && none.bottom == 0, "no output, no rectangle");
}

hm::scoreboard::Observation Board(bool penalties) {
  hm::scoreboard::Observation observation{};
  observation.fields = {
      {"home_score", "10"},
      {"away_score", "11"},
      {"home_shots", "123"},
      {"away_shots", "45"},
      {"period", "3"},
      {"game_clock", "19:59"}};
  if (penalties) {
    observation.fields["home_penalty_1_player"] = "27";
    observation.fields["home_penalty_1_clock"] = "1:59";
    observation.fields["home_penalty_2_player"] = "9";
    observation.fields["home_penalty_2_clock"] = "0:30";
    observation.fields["home_penalty_3_player"] = "8";
    observation.fields["home_penalty_3_clock"] = "0:10";
    // A fourth penalty of one side. The board shows two rows and a line that counts the rest, so with four a
    // board that shows a third row is a line higher than this one.
    observation.fields["home_penalty_4_player"] = "12";
    observation.fields["home_penalty_4_clock"] = "0:05";
    observation.fields["away_penalty_1_player"] = "5";
    observation.fields["away_penalty_1_clock"] = "1:00";
  }
  return observation;
}

struct Names {
  const char* home;
  const char* away;
  bool icon;
};
constexpr Names kNames[] = {
    {"HOME", "AWAY", false},
    {"H", "A", false},
    {"A Much Longer Home Name", "AWAY", false},
    {"HOME", "Twenty Four Letters Long", true},
    {"HOME", "AWAY", true}};
constexpr double kScales[] = {0.75, 1.0, 1.5, 2.0};
constexpr Position kPositions[] = {Position::kUpperLeft, Position::kUpperCenter, Position::kUpperRight};
constexpr const char* kPositionNames[] = {"upper-left", "upper-center", "upper-right"};

hm::scoreboard::Teams Labels(const Names& names) {
  hm::scoreboard::Teams labels{{names.home, 0xf0f7ff, nullptr}, {names.away, 0xf0f7ff, nullptr}};
  if (names.icon) {
    auto icon = std::make_shared<hm::scoreboard::TeamIcon>();
    icon->width = icon->height = 2;
    icon->rgba.assign(16, 255);
    labels.away.icon = icon;
  }
  return labels;
}

ScoreboardLaunch Launch(const Names& names, const char* display, const char* position, double scale) {
  ScoreboardLaunch launch;
  launch.shown = true;
  launch.display = display;
  launch.position = position;
  launch.scale = scale;
  launch.projected_width = "%10";
  launch.projected_height = "%20";
  launch.longest_team_name = std::max(std::string(names.home).size(), std::string(names.away).size());
  launch.team_icon = names.icon;
  return launch;
}

void GeneratedScoreboard() {
  size_t drawn = 0;
  for (const Size& size : kSizes) {
    for (const Names& names : kNames) {
      for (const double scale : kScales) {
        for (size_t p = 0; p < 3; ++p) {
          for (const bool penalties : {false, true}) {
            CommandList commands;
            const std::string row = Named(size) + " scale " + std::to_string(scale) + " " + kPositionNames[p] +
                " names " + names.home + "/" + names.away;
            if (!hm::draw_display::AppendScorebug(
                    &commands, Board(penalties), Labels(names), size.width, size.height, kPositions[p], scale, 0, 0) ||
                commands.empty())
              continue;
            ++drawn;
            const auto rectangles =
                ScoreboardRectangles(Launch(names, "generated", kPositionNames[p], scale), size.width, size.height);
            Check(rectangles.size() == 1 && rectangles[0].name == "generated-scoreboard", row + ": one rectangle");
            std::string why;
            if (rectangles.size() == 1)
              Check(
                  Inside(commands, rectangles[0], size.width, size.height, &why),
                  "generated alone, " + row + ": " + why);
          }
        }
      }
    }
  }
  Check(drawn >= 1000, "the generated scoreboard was drawn in " + std::to_string(drawn) + " of the table's rows");

  // A launch that states no names takes the widest plate there is.
  ScoreboardLaunch widest = Launch(kNames[0], "generated", "upper-left", 1.0);
  ScoreboardLaunch short_names = widest;
  widest.longest_team_name = 24;
  widest.team_icon = true;
  Check(
      ScoreboardRectangles(widest, 1920, 1080)[0].right > ScoreboardRectangles(short_names, 1920, 1080)[0].right,
      "longer names and an icon widen the bound");
  const ScoreboardLaunch unstated;
  Check(unstated.longest_team_name == 24 && unstated.team_icon, "which is what a launch without names gets");

  // The bound is no wider than the drawing can be. At 1920 by 1080 and scale 1 the zoom is 1 and the margin
  // 14: names of four characters or fewer add nothing, each character past four adds 14 pixels and an icon 28;
  // alone and centred the scoreboard is its own width, with a pixel either side.
  const ScoreboardLaunch four = Launch(kNames[0], "generated", "upper-left", 1.0);
  const double right = ScoreboardRectangles(four, 1920, 1080)[0].right * 1920;
  Check(
      std::fabs(right - (354 + 14 + 1)) < 1e-9, "the generated scoreboard at the upper left: " + std::to_string(right));
  ScoreboardLaunch one = four, six = four, icon = four, centred = four;
  one.longest_team_name = 1;
  six.longest_team_name = 6;
  icon.team_icon = true;
  centred.position = "upper-center";
  Check(ScoreboardRectangles(one, 1920, 1080)[0].right * 1920 == right, "a name of one character is as wide as four");
  Check(
      std::fabs(ScoreboardRectangles(six, 1920, 1080)[0].right * 1920 - (right + 28)) < 1e-9,
      "two characters past four are 28 pixels");
  Check(
      std::fabs(ScoreboardRectangles(icon, 1920, 1080)[0].right * 1920 - (right + 28)) < 1e-9, "an icon is 28 pixels");
  const OverlayRectangle middle = ScoreboardRectangles(centred, 1920, 1080)[0];
  Check(
      std::fabs(middle.left * 1920 - (783 - 1)) < 1e-9 && std::fabs(middle.right * 1920 - (783 + 354 + 1)) < 1e-9,
      "centred it is 354 wide and a pixel either side: " + std::to_string(middle.left * 1920) + " to " +
          std::to_string(middle.right * 1920));
}

void BothScoreboards() {
  size_t drawn = 0;
  for (const Size& size : kSizes) {
    for (const Names& names : kNames) {
      for (const double scale : kScales) {
        for (size_t p = 0; p < 3; ++p) {
          const ScoreboardLaunch launch = Launch(names, "both", kPositionNames[p], scale);
          // The real board as the cropper sizes it from the launch: the scale times a tenth by a fifth.
          const int real_width = static_cast<int>(scale * static_cast<int>(0.10F * size.width));
          const int real_height = static_cast<int>(scale * static_cast<int>(0.20F * size.height));
          const hm::scoreboard::Teams labels = Labels(names);
          const auto pair = hm::draw_display::FitScoreboardPair(
              size.width, size.height, kPositions[p], scale, real_width, real_height, labels);
          if (!pair)
            continue;
          const std::string row = Named(size) + " scale " + std::to_string(scale) + " " + kPositionNames[p] +
              " names " + names.home + "/" + names.away;
          const auto rectangles = ScoreboardRectangles(launch, size.width, size.height);
          Check(rectangles.size() == 1 && rectangles[0].name == "scoreboards", row + ": one rectangle for the pair");
          if (rectangles.size() != 1)
            continue;
          const OverlayRectangle& bound = rectangles[0];
          // The real board, where the pair puts it.
          Check(
              pair->real_left >= bound.left * size.width - 0.01 &&
                  pair->real_left + pair->real_width <= bound.right * size.width + 0.01 &&
                  pair->real_height <= bound.bottom * size.height + 0.01,
              "the real board beside the generated one, " + row);
          for (const bool penalties : {false, true}) {
            CommandList commands;
            if (!hm::draw_display::AppendScorebug(
                    &commands,
                    Board(penalties),
                    labels,
                    size.width,
                    size.height,
                    kPositions[p],
                    scale,
                    pair->real_width,
                    pair->real_height) ||
                commands.empty())
              continue;
            ++drawn;
            std::string why;
            Check(
                Inside(commands, bound, size.width, size.height, &why),
                "generated beside a real board, " + row + ": " + why);
          }
        }
      }
    }
  }
  Check(drawn >= 500, "the pair was drawn in " + std::to_string(drawn) + " of the table's rows");
}

void RealScoreboard() {
  // The cropper scales the projected size and then shrinks one side to the board's own shape, never the other
  // way; it puts the board at the top, where its position says, by its real width.
  for (const Size& size : kSizes) {
    for (const double scale : kScales) {
      for (size_t p = 0; p < 3; ++p) {
        ScoreboardLaunch launch = Launch(kNames[0], "real", kPositionNames[p], scale);
        const auto rectangles = ScoreboardRectangles(launch, size.width, size.height);
        const std::string row = Named(size) + " scale " + std::to_string(scale) + " " + kPositionNames[p];
        Check(rectangles.size() == 1 && rectangles[0].name == "scoreboard", row + ": one rectangle");
        if (rectangles.size() != 1)
          continue;
        const OverlayRectangle& bound = rectangles[0];
        const int widest = static_cast<int>(scale * static_cast<int>(0.10F * size.width));
        const int highest = static_cast<int>(scale * static_cast<int>(0.20F * size.height));
        bool inside = bound.top == 0 && highest <= bound.bottom * size.height;
        for (int width = 2; width <= widest; ++width) {
          const int left = hm::scoreboard::HorizontalOffset(kPositions[p], size.width, width);
          inside = inside && left >= bound.left * size.width - 1e-9 && left + width <= bound.right * size.width + 1e-9;
        }
        Check(inside, "a real board of any width up to the scaled projected one, " + row);
        Check(
            (bound.right - bound.left) * size.width <= scale * 0.10 * size.width + 2.01 &&
                bound.bottom * size.height <= scale * 0.20 * size.height + 1.01,
            row + ": the rectangle is the scaled projected size and a pixel");
      }
    }
  }
  // By hand: a tenth by a fifth of 7678 by 4320 at scale 1.
  ScoreboardLaunch launch = Launch(kNames[0], "real", "upper-left", 1.0);
  OverlayRectangle left = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(
      left.left == 0 && std::fabs(left.right * 7678 - 768.8) < 1e-9 && std::fabs(left.bottom * 4320 - 865.0) < 1e-9,
      "upper left");
  launch.position = "upper-right";
  OverlayRectangle right = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(std::fabs(right.left * 7678 - (7678 - 767.8 - 1)) < 1e-9 && right.right == 1.0, "upper right");
  launch.position = "upper-center";
  OverlayRectangle centre = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(
      std::fabs(centre.left * 7678 - ((7678 - 767.8) / 2 - 1)) < 1e-9 &&
          std::fabs(centre.right * 7678 - ((7678 + 767.8) / 2 + 1)) < 1e-9,
      "upper centre");
  launch.position = "somewhere";
  OverlayRectangle anywhere = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(
      anywhere.left == 0 && anywhere.right == 1.0 && anywhere.name == "scoreboard",
      "a position nobody knows is the whole top");
  Check(
      ScoreboardRectangles(launch, 7678, 4320).size() == 1 && std::fabs(anywhere.bottom * 4320 - 865.0) < 1e-9,
      "one rectangle, as high as the board and a pixel");
  // Sizes in pixels, sizes that are none, and no size.
  launch.position = "upper-left";
  launch.projected_width = "640";
  launch.projected_height = "360";
  launch.scale = 2.0;
  OverlayRectangle pixels = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(std::fabs(pixels.right * 7678 - 1281) < 1e-9 && std::fabs(pixels.bottom * 4320 - 721) < 1e-9, "pixels, scaled");
  launch.projected_width = "wide";
  launch.projected_height = "%";
  OverlayRectangle unreadable = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(unreadable.right == 1.0 && unreadable.bottom == 1.0, "a size that is none is the whole extent");
  launch.projected_width = "640px";
  launch.projected_height = "%20 or so";
  OverlayRectangle trailing = ScoreboardRectangles(launch, 7678, 4320)[0];
  Check(trailing.right == 1.0 && trailing.bottom == 1.0, "and so is a number with something after it");
  launch.projected_width = launch.projected_height = "";
  launch.scale = 1.0;
  OverlayRectangle eighth = ScoreboardRectangles(launch, 8000, 4000)[0];
  Check(
      std::fabs(eighth.right * 8000 - 1001) < 1e-9 && std::fabs(eighth.bottom * 4000 - 501) < 1e-9,
      "no size is an eighth");
  launch.scale = 0;
  Check(std::fabs(ScoreboardRectangles(launch, 8000, 4000)[0].right * 8000 - 1001) < 1e-9, "a scale that is none is 1");
  launch.scale = std::numeric_limits<double>::infinity();
  Check(std::fabs(ScoreboardRectangles(launch, 8000, 4000)[0].right * 8000 - 1001) < 1e-9, "and so is one without end");
  // Nothing where nothing is shown.
  launch.shown = false;
  Check(ScoreboardRectangles(launch, 7678, 4320).empty(), "no scoreboard, no rectangle");
  launch.shown = true;
  launch.display = "none";
  Check(ScoreboardRectangles(launch, 7678, 4320).empty(), "a display of none, no rectangle");
  launch.display = "real";
  Check(ScoreboardRectangles(launch, 0, 4320).empty(), "no output, no rectangle");
  Check(ScoreboardRectangles(launch, 7678, 0).empty(), "nor for an output without a height");
  // A size of nothing and a size below nothing are no sizes: the whole extent.
  for (const char* size : {"0", "-5", "%0", "%-20"}) {
    launch.projected_width = launch.projected_height = size;
    const auto whole = ScoreboardRectangles(launch, 7678, 4320);
    Check(
        whole.size() == 1 && whole[0].right == 1.0 && whole[0].bottom == 1.0,
        std::string("a size of `") + size + "` is the whole extent");
  }
}

void Meeting() {
  const OverlayRectangle rectangle{"brand", 0.5, 0.5, 0.75, 1.0};
  Check(MeetsOverlay(rectangle, {110, 60, 120, 70}, 200, 100), "a band inside it");
  Check(MeetsOverlay(rectangle, {90, 40, 101, 51}, 200, 100), "a band over its corner");
  Check(!MeetsOverlay(rectangle, {90, 40, 100, 51}, 200, 100), "a band that ends at its left edge");
  Check(!MeetsOverlay(rectangle, {90, 40, 101, 50}, 200, 100), "a band that ends at its top edge");
  Check(!MeetsOverlay(rectangle, {150, 60, 160, 70}, 200, 100), "a band that begins at its right edge");
  Check(MeetsOverlay(rectangle, {149, 60, 160, 70}, 200, 100), "a band one pixel inside its right edge");
  Check(MeetsOverlay(rectangle, {0, 0, 200, 100}, 200, 100), "a band that covers it");
  Check(!MeetsOverlay(rectangle, {0, 0, 50, 50}, 200, 100), "a band far from it");
  // A rectangle at the picture's top, as a scoreboard's is: what lies below it does not meet it.
  const OverlayRectangle top{"scoreboard", 0.0, 0.0, 0.5, 0.25};
  Check(MeetsOverlay(top, {10, 10, 20, 20}, 200, 100), "a band inside a rectangle at the top");
  Check(MeetsOverlay(top, {10, 24, 20, 40}, 200, 100), "a band one pixel inside its bottom edge");
  Check(!MeetsOverlay(top, {10, 25, 20, 40}, 200, 100), "a band that begins at its bottom edge");
  Check(!MeetsOverlay(top, {10, 60, 20, 70}, 200, 100), "a band below it");
}

constexpr char kLaunch[] = R"yaml(
schema: hstream-run-configuration-v1
launch:
  start-time-ns: 171000000000
resolved:
  output:
    rink-map:
      enable: false
  rink:
    scoreboard:
      position: upper-right
      display: both
      teams:
        home:
          name: Greens
          icon: ""
        away:
          name: The Other Side
          icon: aGVsbG8
  stitching:
    input_start_times:
      /recordings/game-a/LEFT0001.MP4: 1.5
      RIGHT0001.MP4: 0
  game:
    videos:
      left: [/recordings/game-a/LEFT0001.MP4, LEFT0002.MP4]
      right: [RIGHT0001.MP4]
  pipeline:
    hmplaycropper:
      show-scoreboard: 1
      no-crop: 0
      plot-play-tracking: 0
      plot-player-tracking: 0
      scoreboard-projected-width: "%10"
      scoreboard-projected-height: "%20"
      scoreboard-scale: 1.5
      output-width: 7678
      output-height: 4320
    ds-playtracker:
      show: 0
      draw: 0
    hmstitcher:
      left-frame-offset-ns: 18227309
      right-frame-offset-ns: "0"
    primary-gie:
      config-file: /cache/config_infer_detector_fp16.runtime.yaml
      model-engine-file: /cache/detector_fp16.engine
    player-analytics:
      pose:
        enable: false
      draw-pose: true
      team:
        enable: true
      draw-teams: false
referenced-files:
  - path: /cache/config_infer_detector_fp16.runtime.yaml
    status: captured
    contents: |
      property:
        labelfile-path: /models/labels_three.txt
        num-detected-classes: 3
)yaml";

// The launch with pieces replaced, each where it first stands.
std::string Edited(const std::vector<std::pair<std::string, std::string>>& edits) {
  std::string text = kLaunch;
  for (const auto& [from, to] : edits) {
    const size_t at = text.find(from);
    if (at == std::string::npos) {
      ++failures;
      std::cerr << "FAIL: the test's launch has no `" << from << "`\n";
      continue;
    }
    text.replace(at, from.size(), to);
  }
  return text;
}

RunLaunch Read(const std::string& text) {
  const auto launch = ReadRunLaunch(text);
  Check(launch.ok(), "the changed launch is read: " + std::string(launch.status().message()));
  return launch.ok() ? *launch : RunLaunch{};
}

// The launch with one piece replaced.
RunLaunch Changed(const std::string& from, const std::string& to) {
  return Read(Edited({{from, to}}));
}

// What a launch drew, each thing with a bar after it.
std::string Drew(const RunLaunch& launch) {
  std::string all;
  for (const std::string& what : launch.drew)
    all += what + "|";
  return all;
}

void Launches() {
  const auto launch = ReadRunLaunch(kLaunch);
  Check(launch.ok(), "a launch is read: " + std::string(launch.status().message()));
  if (!launch.ok())
    return;
  Check(launch->archived && !launch->no_crop && launch->drew.empty(), "it drew nothing on its players");
  Check(launch->cropper_text_key.empty(), "and its cropper's settings are the section's keys");
  Check(!launch->other_kind && !launch->amd_launcher, "and it is the configurator's document");
  Check(launch->scoreboard.shown && launch->scoreboard.display == "both", "it shows both scoreboards");
  Check(launch->scoreboard.position == "upper-right" && launch->scoreboard.scale == 1.5, "at the upper right, scaled");
  Check(
      launch->scoreboard.projected_width == "%10" && launch->scoreboard.projected_height == "%20",
      "of a tenth by a fifth");
  Check(
      launch->scoreboard.longest_team_name == 14 && launch->scoreboard.team_icon,
      "the longer name's bytes, and an icon");
  Check(launch->output_width == 7678 && launch->output_height == 4320, "the output's size");
  Check(
      launch->overlay_keys ==
          "output=7678x4320 show-scoreboard=1 display=both position=upper-right scoreboard-scale=1.5 "
          "scoreboard-projected-width=%10 scoreboard-projected-height=%20 team-name-bytes=14 team-icon=1",
      "the keys as one line, without a name: " + launch->overlay_keys);
  Check(!launch->bf16_detector, "no BF16 detector");
  Check(
      launch->detector_labels == "labels_three.txt" && launch->detector_classes == 3,
      "the label file's name and count");
  Check(launch->offset_left_ns == 18227309 && launch->offset_right_ns == 0, "both offsets, a number and decimal text");
  Check(
      launch->source_starts.size() == 2 && launch->source_starts[0].first == "LEFT0001.MP4" &&
          launch->source_starts[0].second == "1.5" && launch->source_starts[1].first == "RIGHT0001.MP4",
      "the source starts by chapter name, without where the chapter stood");
  Check(
      launch->first_chapter_left == "LEFT0001.MP4" && launch->first_chapter_right == "RIGHT0001.MP4",
      "the first chapters");

  // The rectangles: shares of the output the launch states.
  const auto rectangles = LaunchRectangles(*launch, 3840, 2160);
  Check(
      rectangles.size() == 2 && rectangles[0].name == "brand" && rectangles[1].name == "scoreboards",
      "the mark and the pair");
  if (rectangles.size() == 2) {
    const OverlayRectangle of_output = BrandMarkRectangle(7678, 4320);
    Check(rectangles[0].left == of_output.left && rectangles[0].top == of_output.top, "as shares of 7678 by 4320");
  }
  RunLaunch unstated = Changed("      output-width: 7678\n      output-height: 4320\n", "");
  Check(unstated.output_width == 0 && unstated.output_height == 0, "no output size");
  const auto of_picture = LaunchRectangles(unstated, 3840, 2160);
  Check(
      !of_picture.empty() && of_picture[0].left == BrandMarkRectangle(3840, 2160).left &&
          of_picture[0].left < rectangles[0].left,
      "then as shares of the picture's own size, which is the larger rectangle");
  Check(unstated.overlay_keys.rfind("output=unstated ", 0) == 0, "and the keys say so: " + unstated.overlay_keys);
  // An output's size is stated by both sides, each from 1 to 65536; any other is none.
  for (const auto& [from, to] :
       {std::pair<std::string, std::string>{"      output-width: 7678\n", ""},
        {"      output-height: 4320\n", ""},
        {"output-width: 7678", "output-width: 0"},
        {"output-width: 7678", "output-width: -5"},
        {"output-width: 7678", "output-width: 65537"},
        {"output-height: 4320", "output-height: 0"},
        {"output-height: 4320", "output-height: -5"},
        {"output-height: 4320", "output-height: 65537"}}) {
    const RunLaunch odd = Changed(from, to);
    Check(
        odd.output_width == 0 && odd.output_height == 0 && odd.overlay_keys.rfind("output=unstated ", 0) == 0,
        "`" + to + "` in place of `" + from + "` states no output size: " + odd.overlay_keys);
  }
  const RunLaunch largest = Changed(
      "      output-width: 7678\n      output-height: 4320\n",
      "      output-width: 65536\n      output-height: 65536\n");
  Check(largest.output_width == 65536 && largest.output_height == 65536, "the largest output a launch states");
  // The application takes the last of the key's two spellings and sets the section's typed properties after
  // it: a side that two places state differently is stated by neither, and one they state alike is stated.
  const std::string sides = "      output-width: 7678\n      output-height: 4320\n";
  for (const char* second :
       {"      output_width: 1280\n",
        "      properties:\n        output-width: 1280\n",
        "      properties:\n        output_height: 720\n",
        "      output_height:\n"}) {
    const RunLaunch two = Changed(sides, sides + second);
    Check(
        two.output_width == 0 && two.output_height == 0 && two.overlay_keys.rfind("output=unstated ", 0) == 0,
        std::string("an output whose side stands a second time as `") + second + "` states no size");
  }
  const RunLaunch alike =
      Changed(sides, sides + "      output_width: 7678\n      properties:\n        output-height: 4320\n");
  Check(alike.output_width == 7678 && alike.output_height == 4320, "two places that state one size state it");

  // What a launch drew, each by its key.
  const auto drew = [](const std::string& from, const std::string& to) { return Drew(Changed(from, to)); };
  Check(
      drew("plot-player-tracking: 0", "plot-player-tracking: 1") ==
          "boxes on the tracked players (plot-player-tracking)|",
      "boxes");
  // The cropper's switch for the play tracker's marks is the switch of the window its own show opens: nothing
  // of it is in the Program picture, and it is not read.
  Check(drew("plot-play-tracking: 0", "plot-play-tracking: true") == "", "the switch of the cropper's own window");
  // The marks reach the picture by the play tracker's own show, which draws what each frame carries into the
  // panorama: in whichever place of its section that switch is on, and whatever its draw says. Its draw alone
  // puts nothing into the picture.
  const std::string tracker = "      show: 0\n      draw: 0\n";
  const std::string shown =
      "whatever drawing the frames carried, which the play tracker's own show puts into the panorama (ds-playtracker.";
  Check(drew(tracker, "      show: 1\n      draw: 1\n") == shown + "show)|", "the play tracker's show with its draw");
  Check(drew(tracker, "      show: 1\n      draw: 0\n") == shown + "show)|", "its show without its draw");
  Check(drew(tracker, "      show: 0\n      draw: 1\n") == "", "its draw without its show");
  Check(
      drew(tracker, tracker + "      private-properties:\n        show: 1\n") == shown + "private-properties.show)|",
      "its show by a private property");
  Check(
      drew(tracker, tracker + "      properties:\n        show: true\n") == shown + "properties.show)|",
      "its show by a typed property");
  Check(drew(tracker, tracker + "      private-properties:\n        show: 0\n") == "", "a private show that is off");
  Check(drew(tracker, "      show: [1]\n      draw: 0\n") != "", "a show nobody can read counts as on");
  // A play tracker that is handed its private settings as one text may be told to show by it.
  Check(
      drew(tracker, tracker + "      properties:\n        plugin-private-config: draw=1;show=1\n") ==
          "whatever the play tracker's settings say as one text, which a scan does not read "
          "(ds-playtracker.properties.plugin-private-config)|",
      "a play tracker whose settings are one text");
  Check(
      drew(tracker, tracker + "      properties:\n        plugin-private-config:\n") == "",
      "a text of the play tracker's that is not there is none");
  Check(drew("    ds-playtracker:\n" + tracker, "") == "", "a launch without the play tracker's section drew nothing");
  Check(
      Drew(Read(Edited({{"plot-player-tracking: 0", "plot-player-tracking: 1"}, {tracker, "      show: 1\n"}}))) ==
          "boxes on the tracked players (plot-player-tracking)|" + shown + "show)|",
      "the boxes and the play tracker's drawing, in that order");
  Check(
      drew("enable: false\n      draw-pose: true", "enable: true\n      draw-pose: true") ==
          "labels of the pose analytics (player-analytics.draw-pose)|",
      "an analytics layer whose feature runs");
  Check(
      drew("draw-teams: false", "draw-teams: true") == "labels of the team analytics (player-analytics.draw-teams)|",
      "teams");
  Check(
      drew("draw-pose: true", "draw-pose: true\n      draw-actions: true") == "",
      "a layer whose feature does not run draws nothing");
  Check(
      drew("draw-teams: false", "draw-teams: false\n      jersey:\n        enable: 1\n      draw-jerseys: 1") ==
          "labels of the jersey analytics (player-analytics.draw-jerseys)|",
      "jersey numbers");
  Check(
      drew("draw-teams: false", "draw-teams: false\n      action:\n        enable: true\n      draw-actions: yes") ==
          "labels of the action analytics (player-analytics.draw-actions)|",
      "actions");
  Check(
      drew("rink-map:\n      enable: false", "rink-map:\n      enable: true") ==
          "a rink map burnt into the picture (output.rink-map.enable)|",
      "a rink map");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking: [1]") != "", "a switch nobody can read counts as on");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking: off") == "", "off is off");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking: No") == "", "and so is No");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking: False") == "", "and so is False");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking:") == "", "a key without a value is off");
  Check(drew("plot-player-tracking: 0", "plot-player-tracking: \"\"") == "", "and so is one whose value is no text");
  const RunLaunch uncropped = Changed("no-crop: 0", "no-crop: 1");
  Check(uncropped.no_crop && uncropped.no_crop_key == "no-crop", "a launch without the Program crop, by its key");
  const RunLaunch cropped = Changed("no-crop: 0", "no-crop: false");
  Check(!cropped.no_crop && cropped.no_crop_key.empty(), "and one with it");

  // The cropper's other places. The application reads a key of the section under either spelling and hands
  // the cropper the section's private properties after its own keys, where the last entry wins: a switch that
  // one of those places turns on is on, and the place is named as the launch spells it.
  const std::string after = "      no-crop: 0\n";
  Check(
      drew(after, after + "      private-properties:\n        plot-player-tracking: 1\n") ==
          "boxes on the tracked players (private-properties.plot-player-tracking)|",
      "boxes by the cropper's private properties");
  Check(
      drew(after, after + "      private-properties:\n        plot_play_tracking: true\n") == "",
      "the switch of the cropper's own window among its private properties");
  Check(
      drew(after, after + "      plot_player_tracking: 1\n") == "boxes on the tracked players (plot_player_tracking)|",
      "boxes by the cropper's own key spelled with underscores, beside the one with dashes that is off");
  Check(
      drew(after, after + "      properties:\n        plot-player-tracking: 1\n") ==
          "boxes on the tracked players (properties.plot-player-tracking)|",
      "boxes by the cropper's typed properties");
  Check(
      drew(after, after + "      private-properties:\n        plot-player-tracking: 0\n        no_crop: 0\n") == "",
      "private properties that are off");
  const RunLaunch private_crop = Changed(after, after + "      private-properties:\n        no_crop: 1\n");
  Check(
      private_crop.no_crop && private_crop.no_crop_key == "private-properties.no_crop",
      "no crop by a private property: " + private_crop.no_crop_key);
  Check(
      Changed(
          "      show-scoreboard: 1\n",
          "      show-scoreboard: 0\n      private-properties:\n        show_scoreboard: 1\n")
          .scoreboard.shown,
      "a scoreboard that a private property shows");
  // The sample application's own drawing element, which the shipped structural file leaves off.
  const std::string stitcher = "    hmstitcher:\n";
  Check(
      drew(stitcher, "    osd:\n      enable: 1\n" + stitcher) ==
          "the boxes and labels of the application's drawing element (pipeline.osd.enable)|",
      "the application's drawing element");
  Check(drew(stitcher, "    osd:\n      enable: 0\n" + stitcher) == "", "and the same element switched off");
  // A cropper that is handed its private settings as one text, which stands in place of the private settings
  // made from its section's keys: nothing is read of it, and it is no drawing that a person could allow.
  struct OneText {
    const char* place;
    const char* key;
  };
  for (const OneText& text :
       {OneText{
            "      properties:\n        plugin_private_config: show=0;no-crop=1;show-scoreboard=1\n",
            "properties.plugin_private_config"},
        OneText{
            "      private-properties:\n        plugin-private-config: \"\"\n",
            "private-properties.plugin-private-config"},
        OneText{"      plugin-private-config: no-crop=1\n", "plugin-private-config"}}) {
    const RunLaunch one_text = Changed(after, after + text.place);
    Check(
        one_text.cropper_text_key == text.key && one_text.drew.empty() && !one_text.no_crop,
        std::string("a cropper whose settings are one text, as `") + text.key + "`: " + one_text.cropper_text_key +
            Drew(one_text));
  }
  Check(
      Changed(after, after + "      properties:\n        plugin-private-config:\n").cropper_text_key.empty(),
      "a text that is not there is none");

  // The canonical switches. In the configurator's document the cropper's own key is the mapping's result, so
  // a canonical switch beside it says nothing more.
  const std::string output = "  output:\n";
  const std::string canonical =
      "  plot:\n    debug_play_tracker: false\n    plot_individual_player_tracking: true\n"
      "    plot_moving_boxes: true\n  apply_camera:\n    crop_output_image: false\n";
  const RunLaunch beside = Changed(output, canonical + output);
  Check(beside.drew.empty() && !beside.no_crop, "canonical switches beside the cropper's own keys: " + Drew(beside));
  // A key that no place of the cropper states is read from them.
  const std::string drawing_keys = "      plot-play-tracking: 0\n      plot-player-tracking: 0\n";
  const RunLaunch unmapped = Read(Edited({{output, canonical + output}, {drawing_keys, ""}, {after, ""}}));
  Check(
      Drew(unmapped) == "boxes on the tracked players (plot.plot_individual_player_tracking)|",
      "the players' canonical switch where the cropper states neither key, and nothing for the moving boxes: " +
          Drew(unmapped));
  Check(
      unmapped.no_crop && unmapped.no_crop_key == "apply_camera.crop_output_image",
      "and the canonical crop, which is the other way round: " + unmapped.no_crop_key);
  const RunLaunch debugged = Read(Edited(
      {{output,
        "  plot:\n    debug_play_tracker: true\n    plot_individual_player_tracking: false\n"
        "    plot_moving_boxes: false\n" +
            output},
       {drawing_keys, ""}}));
  Check(
      Drew(debugged) == "boxes on the tracked players (plot.debug_play_tracker)|",
      "the debug switch draws the boxes: " + Drew(debugged));
  const RunLaunch one_stated =
      Read(Edited({{output, canonical + output}, {drawing_keys, "      plot-player-tracking: 0\n"}}));
  Check(
      Drew(one_stated).empty(),
      "the boxes' key the cropper states stands, and the moving boxes switch says nothing of the picture: " +
          Drew(one_stated));
  // The crop is on where its canonical switch is plainly on; stated any other way, the picture counts as the
  // whole canvas.
  const auto canonical_crop = [&](const std::string& value) {
    return Read(Edited({{output, "  apply_camera:\n    crop_output_image: " + value + "\n" + output}, {after, ""}}));
  };
  for (const char* on : {"true", "True", "yes", "on", "1", "y"})
    Check(!canonical_crop(on).no_crop, std::string("a canonical crop of `") + on + "` crops");
  for (const char* off : {"false", "False", "no", "off", "0", "n", "maybe", "[true]", ""})
    Check(canonical_crop(off).no_crop, std::string("a canonical crop of `") + off + "` does not");
  Check(!Changed(after, "").no_crop, "a launch that states the crop nowhere is cropped");

  // The detector.
  Check(Changed("detector_fp16.engine", "detector_BF16.engine").bf16_detector, "a BF16 engine by its name");
  Check(
      Changed("config_infer_detector_fp16.runtime.yaml\n      model", "config_infer_detector_bf16.yaml\n      model")
          .bf16_detector,
      "a BF16 inference file by its name");
  Check(
      Changed("num-detected-classes: 3", "num-detected-classes: 3\n        hstream-prebuilt-precision: bf16")
          .bf16_detector,
      "a BF16 inference file by what it declares");

  // Each key that is absent, read as the product was before the key.
  const RunLaunch old_board = Changed("      position: upper-right\n      display: both\n", "");
  Check(
      old_board.scoreboard.position == "upper-left" && old_board.scoreboard.display == "real",
      "without position and display: a real board at the upper left");
  const RunLaunch no_names = Changed("          name: Greens\n", "");
  Check(
      no_names.scoreboard.longest_team_name == 24 && no_names.scoreboard.team_icon, "without names: the widest plate");
  const RunLaunch one_name = Changed("          name: The Other Side\n", "");
  Check(
      one_name.scoreboard.longest_team_name == 24 && one_name.scoreboard.team_icon,
      "without the away side's name alone: the widest plate too");
  const RunLaunch no_scale = Changed("      scoreboard-scale: 1.5\n", "");
  Check(no_scale.scoreboard.scale == 1.0, "without a scale: 1");
  Check(
      no_scale.overlay_keys.find("scoreboard-scale=unstated") != std::string::npos,
      "and the keys say that it is unstated");
  const RunLaunch no_board = Changed("      show-scoreboard: 1\n", "");
  Check(
      !no_board.scoreboard.shown && LaunchRectangles(no_board, 3840, 2160).size() == 1,
      "without show-scoreboard: none");
  Check(
      no_board.overlay_keys.find(" show-scoreboard=0 ") != std::string::npos,
      "and the keys say so: " + no_board.overlay_keys);
  Check(
      Changed("      scoreboard-projected-width: \"%10\"\n", "")
              .overlay_keys.find(" scoreboard-projected-width=unstated ") != std::string::npos,
      "a projected width that is not stated");
  // The scoreboard's settings in the cropper's other places. Where two places differ, the one that marks
  // more is taken: the larger scale, and for a size or a position a text that is neither, which is read as
  // the whole width or height and the whole top.
  const std::string scale = "      scoreboard-scale: 1.5\n";
  const RunLaunch two_scales = Changed(scale, scale + "      private-properties:\n        scoreboard_scale: 2.5\n");
  Check(
      two_scales.scoreboard.scale == 2.5 && two_scales.overlay_keys.find(" scoreboard-scale=2.5 ") != std::string::npos,
      "the larger of two scales: " + two_scales.overlay_keys);
  const RunLaunch smaller = Changed(scale, scale + "      private-properties:\n        scoreboard-scale: 0.5\n");
  Check(
      smaller.scoreboard.scale == 1.5 && smaller.overlay_keys.find(" scoreboard-scale=1.5 ") != std::string::npos,
      "and not the smaller: " + smaller.overlay_keys);
  const std::string width = "      scoreboard-projected-width: \"%10\"\n";
  const RunLaunch two_widths =
      Changed(width, width + "      private-properties:\n        scoreboard-projected-width: 400\n");
  const auto widest = LaunchRectangles(two_widths, 3840, 2160);
  Check(
      two_widths.scoreboard.projected_width == "%10|400" && widest.size() == 2 && widest[1].left == 0.0 &&
          widest[1].right == 1.0,
      "two widths that differ are the whole width: " + two_widths.overlay_keys);
  const RunLaunch same_width =
      Changed(width, width + "      private-properties:\n        scoreboard_projected_width: \"%10\"\n");
  Check(same_width.scoreboard.projected_width == "%10", "two places that state one width state it");
  // The cropper's own position is what the run used; the canonical one is read where the cropper states none.
  const RunLaunch placed = Changed(scale, scale + "      scoreboard-position: upper-center\n");
  Check(placed.scoreboard.position == "upper-center", "the cropper's own position: " + placed.scoreboard.position);
  const RunLaunch two_places = Changed(
      scale,
      scale +
          "      scoreboard-position: upper-center\n      private-properties:\n"
          "        scoreboard_position: upper-left\n");
  const auto top = LaunchRectangles(two_places, 3840, 2160);
  Check(
      two_places.scoreboard.position == "upper-center|upper-left" && top.size() == 2 && top[1].left == 0.0 &&
          top[1].right == 1.0,
      "two positions that differ are the whole top: " + two_places.overlay_keys);
  // The canonical scale and sizes are read where the cropper states none, and not beside its own.
  const std::string canonical_board =
      "      position: upper-right\n      scoreboard_scale: 0.75\n      projected_width: \"%30\"\n";
  const RunLaunch board_beside = Changed("      position: upper-right\n", canonical_board);
  Check(
      board_beside.scoreboard.scale == 1.5 && board_beside.scoreboard.projected_width == "%10",
      "canonical scoreboard settings beside the cropper's own");
  const RunLaunch board_alone =
      Read(Edited({{"      position: upper-right\n", canonical_board}, {scale, ""}, {width, ""}}));
  Check(
      board_alone.scoreboard.scale == 0.75 && board_alone.scoreboard.projected_width == "%30" &&
          board_alone.scoreboard.projected_height == "%20",
      "canonical scoreboard settings where the cropper states none: " + board_alone.overlay_keys);
  const RunLaunch no_offsets =
      Changed("      left-frame-offset-ns: 18227309\n      right-frame-offset-ns: \"0\"\n", "      x: 1\n");
  Check(!no_offsets.offset_left_ns && !no_offsets.offset_right_ns, "without offsets: none");
  const RunLaunch no_starts = Changed(
      "    input_start_times:\n      /recordings/game-a/LEFT0001.MP4: 1.5\n      RIGHT0001.MP4: 0\n", "    x: 1\n");
  Check(no_starts.source_starts.empty(), "without source starts: none");
  const RunLaunch no_map = Changed("  output:\n    rink-map:\n      enable: false\n", "");
  Check(no_map.drew.empty(), "without the rink map's key: no rink map");

  // An offset below zero keeps its sign; a scale with two points is none.
  Check(
      Changed("left-frame-offset-ns: 18227309", "left-frame-offset-ns: -18227309").offset_left_ns == -18227309,
      "an offset below zero");
  Check(
      !Changed("left-frame-offset-ns: 18227309", "left-frame-offset-ns: [18227309]").offset_left_ns, "a list is none");
  Check(Changed("scoreboard-scale: 1.5", "scoreboard-scale: 1.2.5").scoreboard.scale == 0, "a scale with two points");
  Check(Changed("scoreboard-scale: 1.5", "scoreboard-scale: 1.5x").scoreboard.scale == 0, "nor one with a letter");
  Check(
      Changed("scoreboard-scale: 1.5", "scoreboard-scale: 2").scoreboard.scale == 2 &&
          Changed("scoreboard-scale: 1.5", "scoreboard-scale: 2.").scoreboard.scale == 2,
      "a scale without a point, and one that ends in its point");
  // A whole number is digits, with a sign before them or without: no letter, no point, and no more than 63
  // bits hold.
  for (const char* text : {"1822x309", "1.5", "18 227", "9223372036854775808", "-", ""}) {
    Check(
        !Changed("left-frame-offset-ns: 18227309", std::string("left-frame-offset-ns: \"") + text + "\"")
             .offset_left_ns,
        std::string("an offset of `") + text + "` is none");
  }
  Check(
      Changed("left-frame-offset-ns: 18227309", "left-frame-offset-ns: 9223372036854775807").offset_left_ns ==
          INT64_MAX,
      "the largest offset 63 bits hold");
  // An icon of either side widens the generated scoreboard; none does not.
  Check(!Changed("icon: aGVsbG8", "icon: \"\"").scoreboard.team_icon, "no icon on either side");
  const RunLaunch home_icon = Changed(
      "          icon: \"\"\n        away:\n          name: The Other Side\n          icon: aGVsbG8\n",
      "          icon: aGk\n        away:\n          name: The Other Side\n          icon: \"\"\n");
  Check(
      home_icon.scoreboard.team_icon && home_icon.overlay_keys.find("team-icon=1") != std::string::npos,
      "an icon of the home side alone");
  Check(
      Changed("icon: aGVsbG8", "icon: \"\"").overlay_keys.find("team-icon=0") != std::string::npos,
      "and the keys say which");
  Check(
      Changed("      scoreboard-projected-height: \"%20\"\n", "")
              .overlay_keys.find("scoreboard-projected-height=unstated ") != std::string::npos,
      "a projected height that is not stated");
  // The detector's labels are those of the inference file the launch names, whichever file stands last; a
  // launch that names none takes none, whatever it archived; a BF16 engine named inside the file counts.
  const RunLaunch two_files = Changed(
      "        num-detected-classes: 3\n",
      "        num-detected-classes: 3\n  - path: /cache/another.yaml\n    contents: |\n      property:\n"
      "        labelfile-path: /models/labels_other.txt\n        num-detected-classes: 9\n");
  Check(
      two_files.detector_labels == "labels_three.txt" && two_files.detector_classes == 3,
      "another archived file after it changes nothing: " + two_files.detector_labels);
  const RunLaunch pathless = [&] {
    std::string text = kLaunch;
    const auto cut = [&](const std::string& piece) {
      const size_t at = text.find(piece);
      if (at == std::string::npos) {
        ++failures;
        std::cerr << "FAIL: the test's launch has no `" << piece << "`\n";
        return;
      }
      text.erase(at, piece.size());
    };
    cut("      config-file: /cache/config_infer_detector_fp16.runtime.yaml\n");
    cut("path: /cache/config_infer_detector_fp16.runtime.yaml\n    ");
    const auto read = ReadRunLaunch(text);
    Check(read.ok(), "a launch that names no inference file is read");
    return read.ok() ? *read : RunLaunch{};
  }();
  Check(
      pathless.detector_labels.empty() && pathless.detector_classes == 0,
      "a launch that names no inference file takes no archived file for it: " + pathless.detector_labels);
  Check(
      Changed("num-detected-classes: 3", "num-detected-classes: 3\n        model-engine-file: /c/d_gpu0_bf16.engine")
          .bf16_detector,
      "a BF16 engine named in the inference file");
  // Archived files that are a map and no list name no inference file.
  const RunLaunch mapped = Changed(
      "referenced-files:\n  - path: /cache/config_infer_detector_fp16.runtime.yaml\n    status: captured\n",
      "referenced-files:\n  first:\n    path: /cache/config_infer_detector_fp16.runtime.yaml\n    status: captured\n");
  Check(mapped.detector_labels.empty() && mapped.detector_classes == 0, "archived files that are a map");
  // A source start whose time is no text, and one whose chapter is no text, are none; a camera without a
  // chapter has no first one.
  const RunLaunch odd_starts = Changed(
      "      /recordings/game-a/LEFT0001.MP4: 1.5\n      RIGHT0001.MP4: 0\n",
      "      /recordings/game-a/LEFT0001.MP4: [1.5]\n      ? [a, b]\n      : 2\n      RIGHT0001.MP4: 0\n");
  Check(
      odd_starts.source_starts.size() == 1 && odd_starts.source_starts[0].first == "RIGHT0001.MP4" &&
          odd_starts.source_starts[0].second == "0",
      "a start that is a list, and one of a chapter that is a list: " +
          std::to_string(odd_starts.source_starts.size()));
  Check(Changed("right: [RIGHT0001.MP4]", "right: []").first_chapter_right.empty(), "a camera with no chapters");
  // Source starts and chapters that are not written as a launch writes them are none.
  Check(
      Changed(
          "    input_start_times:\n      /recordings/game-a/LEFT0001.MP4: 1.5\n      RIGHT0001.MP4: 0\n",
          "    input_start_times: [1.5, 0]\n")
          .source_starts.empty(),
      "source starts that are a list");
  Check(
      Changed("left: [/recordings/game-a/LEFT0001.MP4, LEFT0002.MP4]", "left: {0: LEFT0001.MP4}")
          .first_chapter_left.empty(),
      "chapters that are a map");
  // A run that archived nothing, and a text that is no launch.
  const auto nothing = ReadRunLaunch("");
  Check(
      nothing.ok() && !nothing->archived && !nothing->scoreboard.shown && nothing->drew.empty() && !nothing->no_crop &&
          nothing->scoreboard.display == "real" && nothing->scoreboard.position == "upper-left" &&
          nothing->overlay_keys == "no launch archived",
      "a run that archived no launch: every key absent");
  Check(nothing.ok() && LaunchRectangles(*nothing, 3840, 2160).size() == 1, "which leaves the brand mark");
  Check(nothing.ok() && !nothing->other_kind && !nothing->amd_launcher, "and is no document of any kind");
  // A launch whose keys stand under what is no map states none of them.
  for (const char* settings : {"resolved:\n  pipeline: none\n", "resolved:\n  pipeline: [a, b]\n", "resolved: {}\n"}) {
    const auto stated = ReadRunLaunch(std::string("schema: hstream-run-configuration-v1\n") + settings);
    Check(
        stated.ok() && stated->archived && !stated->other_kind && !stated->scoreboard.shown && stated->drew.empty() &&
            !stated->no_crop && stated->output_width == 0 && !stated->offset_left_ns,
        std::string("a launch whose settings are `") + settings +
            "` states nothing: " + std::string(stated.status().message()));
  }
  // A document of another kind is not read, whatever it says: one without the schema, one of another schema,
  // one whose settings are no map, and settings written out without the envelope.
  for (const char* text :
       {"resolved:\n  pipeline:\n    hmplaycropper:\n      plot-player-tracking: 1\n      no-crop: 1\n"
        "      show-scoreboard: 1\n    hmstitcher:\n      left-frame-offset-ns: 5\n",
        "schema: hstream-run-configuration-v2\nresolved:\n  pipeline:\n    hmplaycropper:\n      no-crop: 1\n",
        "schema: [hstream-run-configuration-v1]\nresolved:\n  plot:\n    debug_play_tracker: true\n",
        "schema: hstream-run-configuration-v1\nresolved: 7\n",
        "schema: hstream-run-configuration-v1\n",
        "game:\n  videos:\n    left: [a.mp4]\nplot:\n  plot_individual_player_tracking: true\n"
        "apply_camera:\n  crop_output_image: false\n"}) {
    const auto other = ReadRunLaunch(text);
    Check(
        other.ok() && other->other_kind && !other->archived && !other->amd_launcher && other->drew.empty() &&
            !other->no_crop && !other->scoreboard.shown && !other->offset_left_ns &&
            other->overlay_keys == "a launch configuration of another kind" &&
            LaunchRectangles(*other, 3840, 2160).size() == 1,
        std::string("a document of another kind is not read: `") + text + "`");
  }
  const auto broken = ReadRunLaunch("a: [1,");
  Check(
      absl::IsFailedPrecondition(broken.status()) &&
          broken.status().message() ==
              "the run's archived launch configuration cannot be read, so nothing says what the run drew into its "
              "picture",
      "a launch that cannot be read is refused: " + std::string(broken.status().message()));
  const auto list = ReadRunLaunch("- 1\n- 2\n");
  Check(
      absl::IsFailedPrecondition(list.status()) &&
          list.status().message() ==
              "the run's archived launch configuration is no document, so nothing says what the run drew into its "
              "picture",
      "and so is one that is no document: " + std::string(list.status().message()));
}

// ---- The AMD launcher's document.

// The entries of an element's private settings as a launcher writes them, `;key=value`: a key's last entry.
std::map<std::string, std::string> Entries(const std::string& text) {
  std::map<std::string, std::string> entries;
  size_t at = 0;
  while (at < text.size()) {
    const size_t end = std::min(text.find(';', at), text.size());
    const std::string entry = text.substr(at, end - at);
    if (const size_t equals = entry.find('='); equals != std::string::npos)
      entries[entry.substr(0, equals)] = entry.substr(equals + 1);
    at = end + 1;
  }
  return entries;
}

// The settings of one launch: the user's, the game's beside its videos, and the launch's options.
struct Layers {
  std::string user, game;
  std::vector<std::string> options;
};

// One launch as the AMD launcher resolves it, by that launcher's own functions, and as a scan reads the
// document the launcher archives for it.
struct AmdLaunch {
  // The launcher takes the launch: its three resolvers resolve it.
  bool taken = false;
  // What its cropper is handed: the players' boxes, no crop, and the scoreboard's entries.
  bool boxes = false, whole = false;
  std::map<std::string, std::string> board;
  // What it is handed of the play tracker's marks: the switch of the cropper's own window, and the drawing
  // entries of its play tracker. And whether one of the texts the launcher's resolvers make for the two
  // elements names a `show`.
  bool window_marks = false, shows = false;
  std::map<std::string, std::string> tracker;
  // The Program output's size.
  int width = 0, height = 0;
  // What a scan reads.
  RunLaunch read;
  // The two as words: B for boxes, W for the whole canvas.
  std::string Handed() const {
    return std::string(boxes ? "B" : "-") + (whole ? "W" : "-");
  }
  std::string Scanned() const {
    return std::string(Drew(read).find("boxes on the tracked players (") != std::string::npos ? "B" : "-") +
        (read.no_crop ? "W" : "-");
  }
};

AmdLaunch Launched(const YAML::Node& baseline, const YAML::Node& structural, const Layers& layers) {
  AmdLaunch launch;
  const std::string game = "{game: {videos: {left: [/recordings/game-a/LEFT0001.MP4], right: [RIGHT0001.MP4]}}" +
      (layers.game.empty() ? "" : ", " + layers.game) + "}";
  const auto config = hm::config::ResolveProgramConfiguration(
      baseline,
      YAML::Load(layers.user.empty() ? "{}" : "{" + layers.user + "}"),
      YAML::Load(game),
      structural,
      layers.options);
  Check(config.ok(), "the launch's settings resolve: " + config.status().ToString());
  if (!config.ok())
    return launch;
  const auto drawing = hm::program::ResolveProgramDiagnosticDrawing(*config);
  const auto output = hm::program::ResolveProgramOutputConfig(*config);
  if (drawing.ok() && output.ok()) {
    const auto board =
        hm::program::ResolveScoreboardCropperProperties(*config, "/games/game-a", output->width, output->height);
    if (board.ok()) {
      launch.taken = true;
      // As program/StreamingProgram.cpp hands them to the cropper and to the play tracker.
      const auto properties = hm::program::DrawingProperties(*drawing);
      const auto cropper = Entries(properties.cropper);
      launch.tracker = Entries(properties.play_tracker);
      launch.boxes = cropper.count("plot-player-tracking") != 0 && cropper.at("plot-player-tracking") == "1";
      launch.window_marks = cropper.count("plot-play-tracking") != 0 && cropper.at("plot-play-tracking") == "1";
      launch.whole = output->render.no_crop;
      launch.board = Entries(board->text);
      launch.shows = cropper.count("show") + launch.tracker.count("show") + launch.board.count("show") != 0;
      launch.width = output->width;
      launch.height = output->height;
    }
  }
  // The archive, as src/apps/hstream-cli/AmdPipelineApp.cpp makes it, and its text, which is what a run stores.
  hm::program::ProgramRunRecord record;
  record.start_ns = 171000000000;
  record.camera_start_ns = {18227309, 0};
  record.telemetry_directory = "/telemetry";
  record.application_file = "/configs/structural.yaml";
  record.camera_file = "/configs/camera.yaml";
  record.inference_file = "/configs/detector.yaml";
  const YAML::Node archive = hm::program::ProgramRunConfiguration(*config, YAML::Load(game), record);
  launch.read = Read(YAML::Dump(archive) + "\n");
  return launch;
}

// What a scan reads of a launch is no less than what the launcher hands its cropper for it: boxes the cropper
// is told to draw into the Program picture are read as drawn, a cropper without the crop as one, and the
// scoreboard the cropper is given lies inside the rectangle a scan marks. And the entries the launcher's
// resolvers make for its cropper and its play tracker name no `show`: without its own the play tracker puts
// no marks into a picture, which is why a scan reads nothing of them in this document.
void Bounds(const std::string& name, const AmdLaunch& launch) {
  const RunLaunch& read = launch.read;
  Check(read.archived && read.amd_launcher && !read.other_kind, name + ": it is read as the AMD launcher's document");
  Check(read.output_width == 0 && read.output_height == 0, name + ": the output's size is not taken from it");
  Check(
      read.offset_left_ns == 18227309 && read.offset_right_ns == 0 && read.first_chapter_left == "LEFT0001.MP4" &&
          read.first_chapter_right == "RIGHT0001.MP4",
      name + ": the offsets, written as text, and the first chapters");
  if (!launch.taken)
    return;
  Check(!launch.shows, name + ": the launcher's entries for its cropper and its play tracker name no show");
  const std::string handed = launch.Handed(), scanned = launch.Scanned();
  for (size_t i = 0; i < handed.size(); ++i)
    Check(
        handed[i] == '-' || scanned[i] == handed[i],
        name + ": the cropper is handed " + handed + " and a scan reads " + scanned);
  const auto shown = launch.board.find("show-scoreboard");
  if (shown == launch.board.end() || shown->second != "1")
    return;
  Check(read.scoreboard.shown, name + ": the cropper shows a scoreboard, and a scan reads one");
  // The rectangle of what the cropper is handed lies inside the one a scan marks. The display and the team
  // names are read from the same keys by both.
  ScoreboardLaunch given = read.scoreboard;
  given.position = launch.board.at("scoreboard-position");
  given.scale = std::stod(launch.board.at("scoreboard-scale"));
  given.projected_width = launch.board.at("scoreboard-projected-width");
  given.projected_height = launch.board.at("scoreboard-projected-height");
  const auto marked = LaunchRectangles(read, launch.width, launch.height);
  for (const OverlayRectangle& drawn : ScoreboardRectangles(given, launch.width, launch.height)) {
    bool inside = false;
    for (const OverlayRectangle& rectangle : marked)
      inside = inside ||
          (rectangle.name == drawn.name && rectangle.left <= drawn.left && rectangle.right >= drawn.right &&
           rectangle.top <= drawn.top && rectangle.bottom >= drawn.bottom);
    Check(
        inside,
        name + ": the scoreboard the cropper is handed (" + given.position + ", scale " +
            launch.board.at("scoreboard-scale") + ", " + given.projected_width + " by " + given.projected_height +
            ") lies inside what a scan marks: " + read.overlay_keys);
  }
}

void AmdLauncher(const YAML::Node& baseline, const YAML::Node& structural, const YAML::Node& streaming) {
  const std::string cropper = "pipeline.hmplaycropper.";
  const auto in_cropper = [](const std::string& keys) { return "pipeline: {hmplaycropper: {" + keys + "}}"; };
  // Each launch with what the launcher hands its cropper and what a scan reads: boxes, whole canvas.
  struct Row {
    const char* name;
    Layers layers;
    const char* handed;
    const char* scanned;
  };
  const Row rows[] = {
      {"the shipped settings", {}, "--", "--"},
      // The canonical switches, in each layer.
      {"the players' switch as an option", {"", "", {"plot.plot_individual_player_tracking=true"}}, "B-", "B-"},
      {"the debug switch in the user's settings", {"plot: {debug_play_tracker: true}", "", {}}, "B-", "B-"},
      {"the moving boxes switch in the game", {"", "plot: {plot_moving_boxes: true}", {}}, "--", "--"},
      {"a switch the game turns off again",
       {"plot: {plot_individual_player_tracking: true}", "plot: {plot_individual_player_tracking: false}", {}},
       "--",
       "--"},
      // The cropper's own key, and the same name among its private properties.
      {"the cropper's own key as an option", {"", "", {cropper + "plot-player-tracking=1"}}, "B-", "B-"},
      {"the cropper's own key in the game", {"", in_cropper("plot-play-tracking: true"), {}}, "--", "--"},
      {"a private property in the game",
       {"", in_cropper("private-properties: {plot-player-tracking: 1}"), {}},
       "B-",
       "B-"},
      // Two places that differ. The launcher takes one by the layers that wrote them; a scan does not
      // resolve the layers again and takes the one that is on.
      {"the own key off in the game, the switch on as an option",
       {"", in_cropper("plot-player-tracking: false"), {"plot.plot_individual_player_tracking=true"}},
       "B-",
       "B-"},
      {"the switch on in the game, the own key off as an option",
       {"", "plot: {plot_individual_player_tracking: true}", {cropper + "plot-player-tracking=0"}},
       "--",
       "B-"},
      {"a private property that is off, the switch on as an option",
       {"", in_cropper("private-properties: {plot-player-tracking: 0}"), {"plot.plot_individual_player_tracking=true"}},
       "--",
       "B-"},
      // The Program crop.
      {"no crop by the canonical switch as an option", {"", "", {"apply_camera.crop_output_image=false"}}, "-W", "-W"},
      {"no crop by the canonical switch in the user's settings",
       {"apply_camera: {crop_output_image: false}", "", {}},
       "-W",
       "-W"},
      {"no crop by the cropper's own key", {"", "", {cropper + "no-crop=1"}}, "-W", "-W"},
      {"no crop by a typed property in the game", {"", in_cropper("properties: {no-crop: 1}"), {}}, "-W", "-W"},
      {"no crop by a private property in the game",
       {"", in_cropper("private-properties: {no-crop: 1}"), {}},
       "-W",
       "-W"},
      {"the own key for the crop in the game, the switch against it as an option",
       {"", in_cropper("no-crop: 0"), {"apply_camera.crop_output_image=false"}},
       "-W",
       "-W"},
      {"the switch against the crop in the game, the own key for it as an option",
       {"", "apply_camera: {crop_output_image: false}", {cropper + "no-crop=0"}},
       "--",
       "-W"},
  };
  for (const Row& row : rows) {
    const AmdLaunch launch = Launched(baseline, structural, row.layers);
    Check(launch.taken, std::string(row.name) + ": the launcher takes the launch");
    Check(
        launch.Handed() == row.handed && launch.Scanned() == row.scanned,
        std::string(row.name) + ": the cropper is handed " + launch.Handed() + " and a scan reads " + launch.Scanned() +
            " (" + Drew(launch.read) + launch.read.no_crop_key + ")");
    Bounds(row.name, launch);
  }
  // Which key a scan names for each.
  const AmdLaunch debugged = Launched(baseline, structural, {"plot: {debug_play_tracker: true}", "", {}});
  Check(
      Drew(debugged.read) == "boxes on the tracked players (plot.debug_play_tracker)|",
      "the debug switch, by its name: " + Drew(debugged.read));
  const AmdLaunch uncropped = Launched(baseline, structural, {"", "", {"apply_camera.crop_output_image=false"}});
  Check(uncropped.read.no_crop_key == "apply_camera.crop_output_image", "the crop's switch, by its name");

  // The play tracker's marks. For the switches that ask for them the launcher hands its cropper
  // `plot-play-tracking`, which that element reads for the window its own show opens, and its play tracker
  // `draw`, with which it attaches its drawing to each frame. The entries it makes for the two elements name
  // no `show`, also where the launch states the play tracker's; what else program/StreamingProgram.cpp hands
  // them is written out there. So nothing puts the marks into a picture of that launcher's, and a scan reads
  // nothing drawn, whatever the play tracker's section states.
  struct TrackerRow {
    const char* name;
    Layers layers;
    // What the launcher hands: the cropper's window switch, and the play tracker's draw.
    bool window, draw;
  };
  const TrackerRow tracker_rows[] = {
      {"the moving boxes switch in the game", {"", "plot: {plot_moving_boxes: true}", {}}, true, true},
      {"the cropper's window switch in the game", {"", in_cropper("plot-play-tracking: true"), {}}, true, false},
      {"the play tracker's draw as an option", {"", "", {"pipeline.ds-playtracker.draw=1"}}, false, true},
      {"the play tracker's show as an option, with the moving boxes switch",
       {"", "", {"pipeline.ds-playtracker.show=1", "plot.plot_moving_boxes=true"}},
       true,
       true},
      {"the play tracker's show among its private properties in the game",
       {"", "pipeline: {ds-playtracker: {private-properties: {show: 1}}}", {}},
       false,
       false},
      {"the play tracker's settings as one text in the user's settings",
       {"pipeline: {ds-playtracker: {properties: {plugin-private-config: draw=1;show=1}}}", "", {}},
       false,
       false},
  };
  for (const TrackerRow& row : tracker_rows) {
    const AmdLaunch launch = Launched(baseline, structural, row.layers);
    Check(launch.taken, std::string(row.name) + ": the launcher takes the launch");
    Check(
        launch.window_marks == row.window && (launch.tracker.count("draw") != 0) == row.draw && !launch.shows,
        std::string(row.name) + ": the launcher hands its cropper the window switch " +
            (launch.window_marks ? "on" : "off") + ", its play tracker " + std::to_string(launch.tracker.size()) +
            " drawing entries, and a show: " + (launch.shows ? "yes" : "no"));
    Check(
        launch.read.drew.empty() && !launch.read.no_crop,
        std::string(row.name) + ": a scan reads nothing drawn: " + Drew(launch.read));
    Bounds(row.name, launch);
  }

  // The scoreboard. The shipped settings: shown, a real board of a tenth by a fifth at the upper left, scale 1,
  // and the rectangle is the one of those values.
  const AmdLaunch shipped = Launched(baseline, structural, {});
  Check(
      shipped.read.overlay_keys ==
          "output=unstated show-scoreboard=1 display=real position=upper-left scoreboard-scale=1.0 "
          "scoreboard-projected-width=%10 scoreboard-projected-height=%20 team-name-bytes=4 team-icon=0",
      "the shipped scoreboard, from the canonical keys: " + shipped.read.overlay_keys);
  Check(
      shipped.taken && shipped.width == 3840 && shipped.height == 2160 &&
          shipped.board.at("scoreboard-projected-width") == "%10" &&
          shipped.board.at("scoreboard-projected-height") == "%20" &&
          std::stod(shipped.board.at("scoreboard-scale")) == 1.0 &&
          shipped.board.at("scoreboard-position") == "upper-left",
      "which is what the launcher hands its cropper");
  const auto of_shipped = LaunchRectangles(shipped.read, 3840, 2160);
  Check(
      of_shipped.size() == 2 && of_shipped[1].name == "scoreboard" && of_shipped[1].left == 0.0 &&
          std::fabs(of_shipped[1].right * 3840 - 385) < 1e-9 && std::fabs(of_shipped[1].bottom * 2160 - 433) < 1e-9,
      "384 by 432 pixels of 3840 by 2160, and a pixel more on each side");
  struct Board {
    const char* name;
    Layers layers;
    // What a scan reads: the scale, the width and the position.
    double scale;
    const char* width;
    const char* position;
  };
  const std::string canonical = "rink: {scoreboard: {";
  const Board boards[] = {
      {"a canonical scale in the game", {"", canonical + "scoreboard_scale: 2}}", {}}, 2.0, "%10", "upper-left"},
      {"the cropper's own scale as an option", {"", "", {cropper + "scoreboard-scale=3"}}, 3.0, "%10", "upper-left"},
      // The launcher takes the canonical 2, of the higher layer, and the scan the larger of the two.
      {"the own scale in the user's settings, a canonical one as an option",
       {in_cropper("scoreboard-scale: 0.5"), "", {"rink.scoreboard.scoreboard_scale=2"}},
       2.0,
       "%10",
       "upper-left"},
      // The launcher takes the cropper's own 0.5, and the scan the canonical 1.0, which marks more.
      {"the own scale in the game, below the shipped one",
       {"", in_cropper("scoreboard-scale: 0.5"), {}},
       1.0,
       "%10",
       "upper-left"},
      // A scale without a value is the structural defaults' for the launcher, whatever a lower layer said.
      {"a scale the game resets",
       {canonical + "scoreboard_scale: 2}}", canonical + "scoreboard_scale: null}}", {}},
       1.0,
       "%10",
       "upper-left"},
      {"a canonical width in the game", {"", canonical + "projected_width: \"%15\"}}", {}}, 1.0, "%15", "upper-left"},
      {"the cropper's own width as an option, beside the canonical one",
       {"", "", {cropper + "scoreboard-projected-width=400"}},
       1.0,
       "400|%10",
       "upper-left"},
      {"a canonical position in the game", {"", canonical + "position: upper-right}}", {}}, 1.0, "%10", "upper-right"},
      {"a private position in the game, beside the canonical one",
       {"", in_cropper("private-properties: {scoreboard-position: upper-center}"), {}},
       1.0,
       "%10",
       "upper-center|upper-left"},
  };
  for (const Board& board : boards) {
    const AmdLaunch launch = Launched(baseline, structural, board.layers);
    Check(launch.taken, std::string(board.name) + ": the launcher takes the launch");
    Check(
        launch.read.scoreboard.scale == board.scale && launch.read.scoreboard.projected_width == board.width &&
            launch.read.scoreboard.position == board.position,
        std::string(board.name) + ": a scan reads " + launch.read.overlay_keys);
    Bounds(board.name, launch);
  }
  // A setting without a value is the structural defaults' for the launcher. Here the defaults are not what an
  // unstated setting is read as: a scale of 1.5, and the upper right.
  YAML::Node defaults = YAML::Clone(baseline);
  defaults["rink"]["scoreboard"]["scoreboard_scale"] = "1.5";
  defaults["rink"]["scoreboard"]["position"] = "upper-right";
  const AmdLaunch reset = Launched(
      defaults,
      structural,
      {canonical + "scoreboard_scale: 2, position: upper-center}}",
       canonical + "scoreboard_scale: null, position: null}}",
       {}});
  Check(
      reset.taken && std::stod(reset.board.at("scoreboard-scale")) == 1.5 &&
          reset.board.at("scoreboard-position") == "upper-right",
      "the launcher takes the defaults' scale and position for settings the game resets");
  Check(
      reset.read.scoreboard.scale == 1.5 && reset.read.scoreboard.position == "upper-right",
      "and so does a scan: " + reset.read.overlay_keys);
  Bounds("settings the game resets, with other defaults", reset);
  // The launcher resolves its output's size from settings of its own. A size the cropper's section states is
  // not the run's: a scan takes none from it, and its rectangles are shares of the picture's own size.
  const AmdLaunch sized =
      Launched(baseline, structural, {"", in_cropper("output-width: 1280, output-height: 720"), {}});
  Check(
      sized.taken && sized.width == 3840 && sized.height == 2160,
      "the launcher's output has the size of its own settings, whatever the cropper's section states");
  Check(
      sized.read.output_width == 0 && sized.read.output_height == 0 &&
          sized.read.overlay_keys.rfind("output=unstated ", 0) == 0,
      "and a scan takes no size from that section: " + sized.read.overlay_keys);
  Bounds("an output size in the cropper's section", sized);
  // A scoreboard the launch switches off is none for either.
  const AmdLaunch hidden = Launched(baseline, structural, {"", in_cropper("show-scoreboard: 0"), {}});
  Check(
      hidden.taken && hidden.board.at("show-scoreboard") == "0" && !hidden.read.scoreboard.shown &&
          LaunchRectangles(hidden.read, 3840, 2160).size() == 1,
      "a scoreboard the launch switches off");

  // The streaming runner's own structural file gives the same document for what a scan reads.
  for (const Layers& layers :
       {Layers{},
        Layers{"", "", {"plot.debug_play_tracker=true"}},
        Layers{"", "", {"apply_camera.crop_output_image=false"}},
        Layers{"", "rink: {scoreboard: {scoreboard_scale: 2}}", {}}}) {
    const AmdLaunch one = Launched(baseline, structural, layers), other = Launched(baseline, streaming, layers);
    Check(
        other.taken && other.Handed() == one.Handed() && other.Scanned() == one.Scanned() &&
            other.read.overlay_keys == one.read.overlay_keys,
        "the streaming runner's structural file: " + other.Handed() + " " + other.Scanned() + " " +
            other.read.overlay_keys);
    Bounds("with the streaming runner's structural file", other);
  }
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "usage: shift_overlays_test BASELINE STRUCTURAL STREAMING_STRUCTURAL\n";
    return 2;
  }
  BrandMark();
  GeneratedScoreboard();
  BothScoreboards();
  RealScoreboard();
  Meeting();
  Launches();
  AmdLauncher(YAML::LoadFile(argv[1]), YAML::LoadFile(argv[2]), YAML::LoadFile(argv[3]));
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_overlays_test: every check passed\n";
  return 0;
}
