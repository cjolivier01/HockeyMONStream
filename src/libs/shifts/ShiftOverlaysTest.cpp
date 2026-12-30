// What a run drew into its own picture. The rectangles are bounds stated from numbers, so the test draws
// what they bound: the brand mark and the generated scoreboard as draw_display draws them, alone and beside a
// real board, over a table of sizes, scales, names and positions, and holds every command inside. And what a
// launch says, key by key, with each key that is absent.
#include "hstream/src/libs/shifts/ShiftOverlays.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "hstream/src/libs/draw_display/Scorebug.h"
#include "hstream/src/libs/draw_display/Watermark.h"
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

// The launch with one piece replaced.
RunLaunch Changed(const std::string& from, const std::string& to) {
  std::string text = kLaunch;
  const size_t at = text.find(from);
  if (at == std::string::npos) {
    ++failures;
    std::cerr << "FAIL: the test's launch has no `" << from << "`\n";
    return {};
  }
  text.replace(at, from.size(), to);
  const auto launch = ReadRunLaunch(text);
  Check(launch.ok(), "the changed launch is read: " + std::string(launch.status().message()));
  return launch.ok() ? *launch : RunLaunch{};
}

void Launches() {
  const auto launch = ReadRunLaunch(kLaunch);
  Check(launch.ok(), "a launch is read: " + std::string(launch.status().message()));
  if (!launch.ok())
    return;
  Check(launch->archived && !launch->no_crop && launch->drew.empty(), "it drew nothing on its players");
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

  // What a launch drew, each by its key.
  const auto drew = [](const std::string& from, const std::string& to) {
    const RunLaunch changed = Changed(from, to);
    std::string all;
    for (const std::string& what : changed.drew)
      all += what + "|";
    return all;
  };
  Check(
      drew("plot-player-tracking: 0", "plot-player-tracking: 1") ==
          "boxes on the tracked players (plot-player-tracking)|",
      "boxes");
  Check(
      drew("plot-play-tracking: 0", "plot-play-tracking: true") == "the play tracker's marks (plot-play-tracking)|",
      "the play tracker's marks");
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
  Check(Changed("no-crop: 0", "no-crop: 1").no_crop, "a launch without the Program crop");
  Check(!Changed("no-crop: 0", "no-crop: false").no_crop, "and one with it");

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
  // A launch whose keys stand under what is no map states none of them.
  for (const char* text : {"resolved: 7\n", "resolved:\n  pipeline: none\n", "resolved:\n  pipeline: [a, b]\n"}) {
    const auto stated = ReadRunLaunch(text);
    Check(
        stated.ok() && stated->archived && !stated->scoreboard.shown && stated->drew.empty() && !stated->no_crop &&
            stated->output_width == 0 && !stated->offset_left_ns,
        std::string("a launch that is `") + text + "` states nothing: " + std::string(stated.status().message()));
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

} // namespace

int main() {
  BrandMark();
  GeneratedScoreboard();
  BothScoreboards();
  RealScoreboard();
  Meeting();
  Launches();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_overlays_test: every check passed\n";
  return 0;
}
