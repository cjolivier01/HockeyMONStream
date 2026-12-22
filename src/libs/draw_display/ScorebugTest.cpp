#include "hstream/src/libs/draw_display/Scorebug.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using hm::draw_display::AppendScorebug;
using hm::draw_display::FitScorebugInset;
using hm::draw_display::analytics::CommandList;
using hm::draw_display::analytics::detail::Kind;
using hm::scoreboard::Observation;
using hm::scoreboard::Position;

void Require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string Glyphs(const CommandList& commands) {
  std::string result;
  for (size_t i = 0; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    if (command.kind == Kind::kGlyph)
      result += char(32 + command.glyph % 96);
  }
  return result;
}

void CheckFrame(const CommandList& commands, int width, int height, int inset_left, int inset_width, int inset_height) {
  Require(!commands.empty() && commands.rejected() == 0, "No usable graphic");
  const auto& plate = commands.data()[0];
  Require(plate.kind == Kind::kFill, "Missing plate");
  Require(plate.x0 >= 0 && plate.x1 <= width && plate.y0 >= 0 && plate.y1 <= height, "Plate outside frame");
  Require(
      plate.x1 <= inset_left || plate.x0 >= inset_left + inset_width || plate.y0 >= inset_height, "Inset collision");
  for (size_t i = 1; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    Require(
        command.x0 >= plate.x0 - .01 && command.x1 <= plate.x1 + .01 && command.y0 >= plate.y0 - .01 &&
            command.y1 <= plate.y1 + .01,
        "Content outside plate");
  }
}
} // namespace

int main() {
  try {
    Observation obs{};
    CommandList commands;
    const auto render = [&] {
      commands.Clear();
      Require(AppendScorebug(&commands, obs, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Draw failed");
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
    CheckFrame(commands, 1920, 1080, 0, 0, 0);
    Require(Glyphs(commands) == "HOMESOG1230AWAYSOG-111PERIOD243.9PENH2#270:00A1#-1:30", "Field rendering");
    obs.fields["home_penalty_9_player"] = "5";
    obs.fields["home_penalty_11_player"] = "1";
    obs.fields["away_penalty_99_clock"] = "99:59";
    obs.fields["away_penalty_99_player"] = "999";
    render();
    Require(Glyphs(commands).find("H2#270:00H9#5+1MORE") != std::string::npos, "Penalty order or overflow");
    Require(Glyphs(commands).find("A99#99999:59") != std::string::npos, "Largest slot, shirt number and clock");
    for (const auto position : {Position::kUpperLeft, Position::kUpperRight, Position::kUpperCenter}) {
      for (const auto& real : {std::pair{0, 0}, {300, 110}, {200, 480}, {640, 155}}) {
        commands.Clear();
        Require(AppendScorebug(&commands, obs, 640, 480, position, 1, real.first, real.second), "Dual placement");
        CheckFrame(
            commands, 640, 480, hm::scoreboard::HorizontalOffset(position, 640, real.first), real.first, real.second);
        if (real.first == 0) {
          const auto& plate = commands.data()[0];
          if (position == Position::kUpperCenter)
            Require(std::abs(plate.x1 + plate.x0 - 640) < .1, "Center anchor");
          else if (position == Position::kUpperLeft)
            Require(plate.x0 < 16, "Left anchor");
          else
            Require(plate.x1 > 624, "Right anchor");
        }
      }
    }
    // The fitted real plane stays stationary as the panel goes from a bare
    // timer to both teams' two populated penalty rows and their overflow.
    obs.fields["away_penalty_3_player"] = "42";
    Observation timer{};
    timer.fields = {{"period", "3"}, {"game_clock", "0.1"}};
    for (const auto position : {Position::kUpperLeft, Position::kUpperRight, Position::kUpperCenter}) {
      for (const auto& [width, height] : {std::pair{1920, 1080}, {640, 360}, {176, 72}, {80, 180}}) {
        const auto [w, h] = FitScorebugInset(width, height, position, 1, width, height);
        Require(w > 1 && h > 1 && w < width && h < height, "Full frame inset did not fit");
        Require(
            std::abs(double(w) - double(h) * width / height) <= 1. + double(width) / height, "Inset lost its aspect");
        for (const auto* sample : {&obs, &timer}) {
          commands.Clear();
          Require(AppendScorebug(&commands, *sample, width, height, position, 1, w, h), "Reserved panel does not fit");
          CheckFrame(commands, width, height, hm::scoreboard::HorizontalOffset(position, width, w), w, h);
        }
      }
      Require(FitScorebugInset(1920, 1080, position, 1, 192, 94) == std::pair{192, 94}, "Normal inset moved");
    }
    Require(FitScorebugInset(2, 2, Position::kUpperLeft, 1, 2, 2) == std::pair{0, 0}, "Impossible inset fit");
    obs.fields = {{"period", std::nullopt}, {"game_clock", "0.0"}};
    render();
    Require(Glyphs(commands) == "PERIOD-0.0", "Sparse layout invented fields");
    obs.fields = {{"away_penalty_2_player", std::nullopt}, {"away_penalty_2_clock", std::nullopt}};
    render();
    Require(Glyphs(commands) == "PEN-", "Uncertain penalties must not show zeros");
    commands.Clear();
    Require(
        !AppendScorebug(&commands, obs, 640, 480, Position::kUpperLeft, 1, 640, 480) && commands.empty(),
        "No free pixels");
    Require(
        !AppendScorebug(&commands, obs, 640, 480, Position::kUpperRight, 1, 0, 100) && commands.empty(),
        "Invalid inset");
    CommandList small(1, 1);
    Require(!AppendScorebug(&small, obs, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Command budget ignored");
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
