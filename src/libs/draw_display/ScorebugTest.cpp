#include "hstream/src/libs/draw_display/Scorebug.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using hm::draw_display::AppendScorebug;
using hm::draw_display::FitScoreboardPair;
using hm::draw_display::analytics::CommandList;
using hm::draw_display::analytics::detail::Kind;
using hm::scoreboard::Observation;
using hm::scoreboard::Position;

void Require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string Glyphs(const CommandList& commands, std::optional<uint32_t> rgb = std::nullopt) {
  std::string result;
  for (size_t i = 0; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    if (command.kind == Kind::kGlyph) {
      const auto& c = command.color;
      const auto packed =
          (std::lround(c.red * 255) << 16) | (std::lround(c.green * 255) << 8) | std::lround(c.blue * 255);
      if (!rgb || packed == *rgb)
        result += char(32 + command.glyph % 96);
    }
  }
  return result;
}

void CheckFrame(const CommandList& commands, int width, int height) {
  Require(!commands.empty() && commands.rejected() == 0, "No usable graphic");
  const auto& plate = commands.data()[0];
  Require(plate.kind == Kind::kFill, "Missing plate");
  Require(plate.x0 >= 0 && plate.x1 <= width && plate.y0 >= 0 && plate.y1 <= height, "Plate outside frame");
  for (size_t i = 1; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    Require(
        command.x0 >= plate.x0 - .01 && command.x1 <= plate.x1 + .01 && command.y0 >= plate.y0 - .01 &&
            command.y1 <= plate.y1 + .01,
        "Content outside plate");
    if (command.kind == Kind::kGlyph) {
      for (size_t j = 1; j < i; ++j) {
        const auto& other = commands.data()[j];
        if (other.kind == Kind::kGlyph)
          Require(
              std::min(command.x1, other.x1) - std::max(command.x0, other.x0) < .01 ||
                  std::min(command.y1, other.y1) - std::max(command.y0, other.y0) < .01,
              "Overlapping text");
      }
    }
  }
}
} // namespace

int main() {
  try {
    Observation obs{};
    CommandList commands;
    hm::scoreboard::Teams labels{{"HOME", 0xf0f7ff}, {"AWAY", 0xf0f7ff}};
    const auto render = [&] {
      commands.Clear();
      Require(AppendScorebug(&commands, obs, labels, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Draw failed");
    };
    render();
    Require(commands.empty(), "Empty observation must clear the graphic");
    obs.fields = {
        {"home_score", "0"},
        {"away_score", "111"},
        {"home_shots", "123"},
        {"away_shots", std::nullopt},
        {"period", "2"},
        {"game_clock", "43.9"},
        {"home_penalty_2_player", "27"},
        {"home_penalty_2_clock", "0:00"},
        {"away_penalty_1_player", std::nullopt},
        {"away_penalty_1_clock", "1:30"},
        {"home_penalty_1_player", std::nullopt},
        {"home_penalty_1_clock", std::nullopt}};
    render();
    CheckFrame(commands, 1920, 1080);
    Require(Glyphs(commands) == "HOMESOG1230AWAYSOG-111PERIOD243.9PENH2#270:00A1#-1:30", "Field rendering");
    obs.fields["home_penalty_9_player"] = "5";
    obs.fields["home_penalty_11_player"] = "1";
    obs.fields["away_penalty_99_clock"] = "99:59";
    obs.fields["away_penalty_99_player"] = "999";
    render();
    Require(Glyphs(commands).find("H2#270:00H9#5+1MORE") != std::string::npos, "Penalty order or overflow");
    Require(Glyphs(commands).find("A99#99999:59") != std::string::npos, "Largest slot, shirt number and clock");
    labels = {{"O'Brien & Sons (U18)-AAA", 0x04213c}, {"South. Eastern Ice Bears", 0x09fac8}};
    obs.fields["away_penalty_3_player"] = "42";
    render();
    CheckFrame(commands, 1920, 1080);
    Require(
        Glyphs(commands, labels.home.rgb) == "O'Brien&Sons(U18)-AAA" &&
            Glyphs(commands, labels.away.rgb) == "South.EasternIceBears",
        "Full names in their chosen colors");
    const auto& name_plate = commands.data()[2];
    const auto& first_letter = commands.data()[3];
    Require(
        name_plate.kind == Kind::kFill && name_plate.color.red == 1 && name_plate.color.green == 1 &&
            name_plate.color.blue == 1 && first_letter.y1 - first_letter.y0 == 21,
        "A dark long name needs a light plate, not smaller letters");
    Observation timer{};
    timer.fields = {{"period", "3"}, {"game_clock", "0.1"}};
    for (const auto position : {Position::kUpperLeft, Position::kUpperCenter, Position::kUpperRight}) {
      commands.Clear();
      Require(AppendScorebug(&commands, obs, labels, 640, 480, position, 1, 0, 0), "Single graphic placement");
      const auto& single = commands.data()[0];
      Require(single.y0 > 0, "Single graphic lost top margin");
      if (position == Position::kUpperCenter)
        Require(std::abs(single.x1 + single.x0 - 640) < .1, "Single center anchor");
      else if (position == Position::kUpperLeft)
        Require(single.x0 < 16, "Single left anchor");
      else
        Require(single.x1 > 624, "Single right anchor");
      for (const auto& [width, height] : {std::pair{1920, 1080}, {641, 361}, {176, 72}, {80, 180}}) {
        for (const int requested : {width / 10, width}) {
          const auto pair = FitScoreboardPair(width, height, position, 1, requested, height, labels);
          Require(pair && pair->real_height > 1 && pair->real_width > 1, "Missing real inset");
          Require(
              std::abs(double(pair->real_height) - double(pair->real_width) * height / requested) <= 1,
              "Inset lost its aspect");
          for (const auto* sample : {&obs, &timer}) {
            commands.Clear();
            Require(
                AppendScorebug(
                    &commands, *sample, labels, width, height, position, 1, pair->real_width, pair->real_height),
                "Cannot place fitted pair");
            CheckFrame(commands, width, height);
            const auto& plate = commands.data()[0];
            Require(
                plate.y0 == 0 && plate.x0 == pair->graphic_left &&
                    std::abs(plate.x1 - plate.x0 - pair->graphic_width) < .01,
                "Unstable panel slot");
            const int real_end = pair->real_left + pair->real_width;
            if (position == Position::kUpperRight)
              Require(real_end == width && plate.x1 + .99 <= pair->real_left, "Right pair has no horizontal gap");
            else {
              Require(real_end + 1 <= plate.x0, "Pair has no horizontal gap");
              if (position == Position::kUpperLeft)
                Require(pair->real_left == 0, "Pair lost left anchor");
              else
                Require(std::abs(plate.x1 + pair->real_left - width) < 1.01, "Visible pair lost center anchor");
            }
          }
        }
      }
      const auto normal = FitScoreboardPair(1920, 1080, position, 1, 192, 94, labels);
      Require(normal && normal->real_width == 192 && normal->real_height == 94, "Normal inset resized");
    }
    const auto tiny = FitScoreboardPair(5, 2, Position::kUpperRight, 1, 5, 2, labels);
    Require(tiny && tiny->real_width == 2 && tiny->graphic_width == 2 && tiny->real_left == 3, "Minimum fit");
    commands.Clear();
    Require(AppendScorebug(&commands, obs, labels, 5, 2, Position::kUpperRight, 1, 2, 2), "Tiny paired graphic");
    CheckFrame(commands, 5, 2);
    commands.Clear();
    Require(AppendScorebug(&commands, obs, labels, 1, 1, Position::kUpperLeft, 1, 0, 0), "Tiny standalone graphic");
    CheckFrame(commands, 1, 1);
    Require(!FitScoreboardPair(2, 2, Position::kUpperLeft, 1, 2, 2, labels), "Impossible inset fit");
    obs.fields = {{"period", std::nullopt}, {"game_clock", "0.0"}};
    render();
    Require(Glyphs(commands) == "PERIOD-0.0", "Sparse layout invented fields");
    obs.fields = {{"away_penalty_2_player", std::nullopt}, {"away_penalty_2_clock", std::nullopt}};
    render();
    Require(Glyphs(commands) == "PEN-", "Uncertain penalties must not show zeros");
    obs.fields["away_penalty_2_player"] = "999";
    obs.fields["away_penalty_2_clock"] = "12:34";
    render();
    CheckFrame(commands, 1920, 1080);
    Require(Glyphs(commands) == "PENSouth.EasternIceBears2#99912:34", "Unpaired penalty lost its team name");
    commands.Clear();
    Require(
        !AppendScorebug(&commands, obs, labels, 640, 480, Position::kUpperLeft, 1, 640, 480) && commands.empty(),
        "No free pixels");
    Require(
        !AppendScorebug(&commands, obs, labels, 640, 480, Position::kUpperRight, 1, 0, 100) && commands.empty(),
        "Invalid inset");
    CommandList small(1, 1);
    Require(!AppendScorebug(&small, obs, labels, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Command budget ignored");
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
