#include "hstream/src/libs/draw_display/Scorebug.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <tuple>

namespace {
using hm::draw_display::AppendScorebug;
using hm::draw_display::FitScoreboardPair;
using hm::draw_display::analytics::CommandList;
using hm::draw_display::analytics::detail::Command;
using hm::draw_display::analytics::detail::Kind;
using hm::scoreboard::Observation;
using hm::scoreboard::Position;

void Require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

uint32_t Rgb(hm::draw_display::analytics::Color c) {
  return (std::lround(c.red * 255) << 16) | (std::lround(c.green * 255) << 8) | std::lround(c.blue * 255);
}

std::string Glyphs(const CommandList& commands, std::optional<uint32_t> rgb = std::nullopt) {
  std::string result;
  for (size_t i = 0; i < commands.size(); ++i) {
    const auto& command = commands.data()[i];
    if (command.kind == Kind::kGlyph && (!rgb || Rgb(command.color) == *rgb))
      result += char(32 + command.glyph % 96);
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

void CheckPenaltyOnly(const hm::scoreboard::Teams& labels) {
  constexpr uint32_t home_accent = 0x42dbf0, away_accent = 0xff7a69;
  Observation obs{};
  CommandList commands;
  for (const bool home : {true, false}) {
    const auto& team = home ? labels.home : labels.away;
    const std::string key = home ? "home_penalty_99_" : "away_penalty_99_";
    obs.fields = {{key + "player", "999"}, {key + "clock", "12:34"}};
    auto letters = team.name;
    letters.erase(std::remove(letters.begin(), letters.end(), ' '), letters.end());
    for (const auto [width, height, inset] : {std::tuple{1920, 1080, 0}, {1, 1, 0}, {5, 2, 2}}) {
      commands.Clear();
      Require(
          AppendScorebug(&commands, obs, labels, width, height, Position::kUpperLeft, 1, inset, inset),
          "Penalty-only graphic did not fit");
      CheckFrame(commands, width, height);
      Require(!inset || commands.data()[0].x0 >= inset + 1, "Penalty panel crossed the real inset");
      Require(
          Glyphs(commands) == "PEN" + letters + "99#99912:34" && Glyphs(commands, team.rgb) == letters &&
              Glyphs(commands, home ? home_accent : away_accent) == "99#99912:34",
          "Single-sided penalty did not separate the team ink from the penalty details");
      const auto* first = commands.data();
      const auto* end = first + commands.size();
      const auto* plate =
          std::find_if(first, end, [](const auto& c) { return c.kind == Kind::kFill && Rgb(c.color) == 0xffffff; });
      Require(home == (plate != end), "Only the dark team name needs a light plate");
      if (plate != end) {
        for (auto* c = first; c != end; ++c) {
          if (c->kind != Kind::kGlyph)
            continue;
          if (Rgb(c->color) == team.rgb)
            Require(
                c > plate && c->x0 >= plate->x0 && c->x1 <= plate->x1 && c->y0 >= plate->y0 && c->y1 <= plate->y1,
                "Penalty name extends beyond its contrast plate");
          else
            Require(c->x1 <= plate->x0 || c->x0 >= plate->x1, "Penalty name plate covers other text");
        }
      }
    }
  }
  obs.fields["home_penalty_2_clock"] = "0:40";
  commands.Clear();
  Require(AppendScorebug(&commands, obs, labels, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Paired penalties");
  Require(
      Glyphs(commands) == "PENH20:40A99#99912:34" && Glyphs(commands, home_accent) == "H20:40" &&
          Glyphs(commands, away_accent) == "A99#99912:34",
      "Paired penalties must keep their side markers and accents");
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
    CheckPenaltyOnly(labels);
    commands.Clear();
    Require(
        !AppendScorebug(&commands, obs, labels, 640, 480, Position::kUpperLeft, 1, 640, 480) && commands.empty(),
        "No free pixels");
    Require(
        !AppendScorebug(&commands, obs, labels, 640, 480, Position::kUpperRight, 1, 0, 100) && commands.empty(),
        "Invalid inset");
    CommandList small(1, 1);
    Require(!AppendScorebug(&small, obs, labels, 1920, 1080, Position::kUpperLeft, 1, 0, 0), "Command budget ignored");
    const auto without_icon = FitScoreboardPair(1920, 1080, Position::kUpperLeft, 1, 192, 94, labels);
    auto icon = std::make_shared<hm::scoreboard::TeamIcon>();
    icon->width = 2;
    icon->height = 1;
    icon->rgba = {255, 0, 0, 255, 0, 255, 0, 255};
    labels.home.icon = icon;
    const auto with_icon = FitScoreboardPair(1920, 1080, Position::kUpperLeft, 1, 192, 94, labels);
    obs.fields = {{"home_score", "1"}, {"away_score", "2"}};
    render();
    Require(
        without_icon && with_icon && with_icon->graphic_width > without_icon->graphic_width,
        "Logo did not widen the board");
    size_t images = 0;
    const Command* sprite = nullptr;
    const Command* home_letter = nullptr;
    for (size_t i = 0; i < commands.size(); ++i) {
      const auto& command = commands.data()[i];
      if (command.kind == Kind::kImage) {
        ++images;
        sprite = &command;
      }
      if (!home_letter && sprite && command.kind == Kind::kGlyph)
        home_letter = &command;
    }
    Require(
        images == 1 && sprite && home_letter && sprite->x1 <= home_letter->x0 && commands.images().size() == 1 &&
            commands.images()[0].owner == icon,
        "Logo was not retained immediately left of the home name");
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
