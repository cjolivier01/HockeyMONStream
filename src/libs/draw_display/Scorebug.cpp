#include "hstream/src/libs/draw_display/Scorebug.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <string>
#include <string_view>

namespace hm::draw_display {
namespace {
using analytics::Color;
using analytics::TextWeight;
using scoreboard::Position;

constexpr Color kNavy{.044F, .082F, .15F, .97F};
constexpr Color kIce{.94F, .97F, 1, 1};
constexpr Color kMuted{.73F, .79F, .85F, 1};
constexpr Color kGold{1, .79F, .38F, 1};
constexpr Color kHome{.26F, .86F, .94F, 1};
constexpr Color kAway{1, .48F, .41F, 1};
constexpr float kTeamsWidth = 212;
constexpr float kNameSize = 21;
constexpr float kIconWidth = 28;
constexpr float kIconSize = 24;
constexpr float kClockWidth = 142;
constexpr float kRowHeight = 38;
constexpr float kPenaltyHeight = 23;
constexpr size_t kVisiblePenaltyRows = 2;
constexpr float kFullWidth = kTeamsWidth + kClockWidth;
constexpr float kCoreHeight = 2 * kRowHeight;
// The extra band reports entries beyond the two displayed slots on either side.
constexpr float kFullHeight = kCoreHeight + (kVisiblePenaltyRows + 1) * kPenaltyHeight;

// Four monospace cells fit the original name panel. Keep the same type size and move
// shots, scores and the clock together when either name needs more cells.
float ExtraNameWidth(const scoreboard::Teams& labels) {
  const int length = std::max(labels.home.name.size(), labels.away.name.size());
  const float icons = labels.home.icon || labels.away.icon ? kIconWidth : 0;
  return std::max(0, length - 4) * (kNameSize * 2 / 3) + icons;
}

Color NameColor(uint32_t rgb) {
  return {((rgb >> 16) & 255) / 255.F, ((rgb >> 8) & 255) / 255.F, (rgb & 255) / 255.F, 1};
}

std::optional<Color> ContrastPlate(Color ink) {
  // Bright lettering needs no change to the board's navy or the score row's usual tint.
  const float light = .2126F * ink.red * ink.red + .7152F * ink.green * ink.green + .0722F * ink.blue * ink.blue;
  if (light < .20F)
    return Color{1, 1, 1, 1};
  if (light < .40F)
    return Color{0, 0, 0, 1};
  return std::nullopt;
}

std::string_view Field(const scoreboard::Observation& observation, const char* key) {
  const auto it = observation.fields.find(key);
  if (it == observation.fields.end())
    return {};
  return it->second ? std::string_view(*it->second) : "-";
}

struct Penalty {
  int slot = 0;
  std::string_view player, clock;
  std::string Label(std::string_view prefix) const {
    std::string result(prefix);
    result += std::to_string(slot);
    if (!player.empty())
      result.append("  #").append(player);
    if (!clock.empty())
      result.append("  ").append(clock);
    return result;
  }
};

struct Penalties {
  std::array<std::array<Penalty, kVisiblePenaltyRows>, 2> rows{};
  std::array<size_t, 2> count{};
  bool configured = false;
  size_t Lines() const {
    const auto total = std::max(count[0], count[1]);
    if (!total)
      return configured ? 1 : 0;
    return std::min(total, kVisiblePenaltyRows) + (total > kVisiblePenaltyRows);
  }
};

Penalties ReadPenalties(const scoreboard::Observation& observation) {
  Penalties result;
  std::array<std::map<int, Penalty>, 2> sides;
  for (const auto& [key, value] : observation.fields) {
    const std::string_view name(key);
    const auto side = name.compare(0, 13, "home_penalty_") == 0 ? 0 : 1;
    if (side == 1 && name.compare(0, 13, "away_penalty_") != 0)
      continue;
    int slot = 0;
    const char* end = key.data() + key.size();
    const auto parsed = std::from_chars(key.data() + 13, end, slot);
    if (parsed.ec != std::errc{} || slot < 1 || slot > 99)
      continue;
    const std::string_view suffix(parsed.ptr, end - parsed.ptr);
    if (suffix != "_player" && suffix != "_clock")
      continue;
    result.configured = true;
    auto& row = sides[side][slot];
    row.slot = slot;
    (suffix == "_player" ? row.player : row.clock) = value ? std::string_view(*value) : "-";
  }
  for (size_t side = 0; side != sides.size(); ++side) {
    for (const auto& entry : sides[side]) {
      const auto& row = entry.second;
      if ((row.player.empty() || row.player == "-") && (row.clock.empty() || row.clock == "-"))
        continue;
      if (result.count[side] < kVisiblePenaltyRows)
        result.rows[side][result.count[side]] = row;
      ++result.count[side];
    }
  }
  return result;
}

struct Rect {
  float x, y, w, h;
};

double PreferredZoom(float full_w, float board_w, float board_h, int w, int h, double scale) {
  // Reserve compositor tiles for the largest penalty panel and the watermark.
  constexpr double tile_pixels = analytics::kTileSize * analytics::kTileSize;
  const double max_zoom = std::sqrt(.75 * analytics::kMaximumActiveTiles * tile_pixels / (full_w * kFullHeight));
  return std::min<double>({w / board_w, h / board_h, max_zoom, std::max(.74, std::min(w / 1920., h / 1080.)) * scale});
}

Rect PlaceGraphic(float full_w, float board_w, float board_h, int w, int h, Position anchor, double scale) {
  const float desired = PreferredZoom(full_w, board_w, board_h, w, h, scale);
  const float margin = std::min(14.F * desired, std::min(w, h) * .02F);
  const float zoom = std::min({desired, (w - 2 * margin) / board_w, (h - 2 * margin) / board_h});
  const float width = zoom * board_w, available = w - 2 * margin - width;
  const float left = anchor == Position::kUpperCenter ? available / 2 : anchor == Position::kUpperRight ? available : 0;
  return {margin + left, margin, width, zoom * board_h};
}

enum class InsetSize { kRequested, kFitted };

std::optional<ScoreboardPair> PlacePair(
    int width,
    int height,
    Position position,
    double scale,
    int real_width,
    int real_height,
    InsetSize input,
    float full_w) {
  if (real_width < 2 || real_width > width || real_height < 2 || real_height > height || !std::isfinite(scale) ||
      scale <= 0 ||
      (position != Position::kUpperLeft && position != Position::kUpperCenter && position != Position::kUpperRight))
    return std::nullopt;
  const double zoom = PreferredZoom(full_w, full_w, kFullHeight, width, height, scale);
  const int gap = std::max(1, int(std::lround(std::min(14 * zoom, .02 * std::min(width, height)))));
  const int available = width - gap;
  if (available < 4)
    return std::nullopt;
  const int graphic_target = std::max(2, int(std::floor(full_w * zoom)));
  const int64_t wanted = int64_t(real_width) + graphic_target;
  if (input == InsetSize::kRequested && wanted > available) {
    // Shrink both boards proportionally. Keep at least two pixels on each
    // side so the camera's perspective transform still has distinct corners.
    const int fitted = std::clamp(int(int64_t(real_width) * available / wanted), 2, available - 2);
    real_height = std::max(2, int((int64_t(real_height) * fitted + real_width / 2) / real_width));
    real_width = fitted;
  }
  const int graphic_width = std::min(graphic_target, available - real_width);
  if (graphic_width < 2)
    return std::nullopt;
  const int start = scoreboard::HorizontalOffset(position, width, real_width + gap + graphic_width);
  if (position == Position::kUpperRight)
    return ScoreboardPair{start + graphic_width + gap, real_width, real_height, start, graphic_width};
  return ScoreboardPair{start, real_width, real_height, start + real_width + gap, graphic_width};
}
} // namespace

std::optional<ScoreboardPair> FitScoreboardPair(
    int width,
    int height,
    Position position,
    double scale,
    int real_width,
    int real_height,
    const scoreboard::Teams& labels) {
  return PlacePair(
      width,
      height,
      position,
      scale,
      real_width,
      real_height,
      InsetSize::kRequested,
      kFullWidth + ExtraNameWidth(labels));
}

bool AppendScorebug(
    analytics::CommandList* commands,
    const scoreboard::Observation& observation,
    const scoreboard::Teams& labels,
    int width,
    int height,
    Position position,
    double scale,
    int real_width,
    int real_height) {
  if (!commands || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0 || real_width < 0 ||
      real_height < 0 || real_width > width || real_height > height || ((real_width == 0) != (real_height == 0)) ||
      (position != Position::kUpperLeft && position != Position::kUpperRight && position != Position::kUpperCenter))
    return false;
  const std::array<std::string_view, 2> scores{Field(observation, "home_score"), Field(observation, "away_score")};
  const std::array<std::string_view, 2> shots{Field(observation, "home_shots"), Field(observation, "away_shots")};
  const auto clock = Field(observation, "game_clock");
  const auto period = Field(observation, "period");
  const int teams = (!scores[0].empty() || !shots[0].empty()) + (!scores[1].empty() || !shots[1].empty());
  const bool timer = !clock.empty() || !period.empty();
  const auto penalties = ReadPenalties(observation);
  if (!teams && !timer && !penalties.configured)
    return true;
  // Paint the entire reserved width in Both mode, even for a clock-only layout.
  // Its visible edges and the real board stay anchored as penalties light up.
  const float extra = ExtraNameWidth(labels);
  const float full_w = kFullWidth + extra;
  const float board_w =
      (real_width || penalties.configured) ? full_w : (teams ? kTeamsWidth + extra : 0) + (timer ? kClockWidth : 0);
  const float team_w = teams ? board_w - (timer ? kClockWidth : 0) : 0;
  const float core_h = std::max(teams * kRowHeight, timer ? kCoreHeight : 0.F);
  const float board_h = core_h + penalties.Lines() * kPenaltyHeight;
  Rect bounds;
  if (real_width) {
    const auto pair = PlacePair(width, height, position, scale, real_width, real_height, InsetSize::kFitted, full_w);
    if (!pair)
      return false;
    bounds = {float(pair->graphic_left), 0, float(pair->graphic_width), pair->graphic_width * board_h / board_w};
  } else {
    bounds = PlaceGraphic(full_w, board_w, board_h, width, height, position, scale);
  }
  const float zoom = bounds.w / board_w;
  if (zoom <= 0)
    return false;
  bool ok = true;
  const auto fill = [&](float x, float y, float w, float h, Color color) {
    ok = commands->AddFill(
             bounds.x + x * zoom, bounds.y + y * zoom, bounds.x + (x + w) * zoom, bounds.y + (y + h) * zoom, color) &&
        ok;
  };
  const auto text = [&](float x, float y, float size, std::string_view value, Color color, TextWeight weight) {
    ok = commands->AddText(bounds.x + x * zoom, bounds.y + y * zoom, size * zoom, value, color, weight) && ok;
  };
  const auto image = [&](float x, float y, float w, float h, const std::shared_ptr<const scoreboard::TeamIcon>& icon) {
    ok = commands->AddImage(
             bounds.x + x * zoom,
             bounds.y + y * zoom,
             bounds.x + (x + w) * zoom,
             bounds.y + (y + h) * zoom,
             {icon->rgba.data(), icon->width, icon->height, icon}) &&
        ok;
  };
  const auto bold = TextWeight::kBold;
  const auto regular = TextWeight::kRegular;
  fill(0, 0, board_w, board_h, kNavy);
  float y = 0;
  for (int side = 0; side < 2; ++side) {
    if (scores[side].empty() && shots[side].empty())
      continue;
    const float row_h = core_h / teams;
    const float mid = y + row_h / 2;
    const Color ink = side == 0 ? kHome : kAway;
    fill(0, y, 5, row_h, ink);
    const auto& label = side == 0 ? labels.home : labels.away;
    const auto name_color = NameColor(label.rgb);
    const auto tint = side == 0 ? Color{.09F, .22F, .29F, 1} : Color{.24F, .15F, .20F, 1};
    fill(5, y, 66 + extra, row_h, ContrastPlate(name_color).value_or(tint));
    if (label.icon) {
      const float w =
          label.icon->width >= label.icon->height ? kIconSize : kIconSize * label.icon->width / label.icon->height;
      const float h =
          label.icon->height >= label.icon->width ? kIconSize : kIconSize * label.icon->height / label.icon->width;
      image(10 + (kIconSize - w) / 2, mid - h / 2, w, h, label.icon);
    }
    text(12 + (label.icon ? kIconWidth : 0), mid - 11, kNameSize, label.name, name_color, bold);
    if (!shots[side].empty()) {
      text(82 + extra, mid - 8, 15, "SOG", kMuted, regular);
      text(114 + extra, mid - 9, 17, shots[side], kIce, bold);
    }
    const float score_size = scores[side].size() > 2 ? 25 : 31;
    text(
        team_w - 10 - scores[side].size() * score_size * 2 / 3,
        mid - score_size / 2,
        score_size,
        scores[side],
        kIce,
        bold);
    y += row_h;
    if (y < core_h)
      fill(5, y - 1, team_w - 5, 1, {.25F, .32F, .40F, 1});
  }
  if (timer) {
    const float middle = (board_w + team_w) / 2;
    fill(team_w, 0, board_w - team_w, core_h, {.035F, .065F, .105F, 1});
    fill(team_w, 0, board_w - team_w, 3, kGold);
    if (!period.empty()) {
      const std::string label = "PERIOD " + std::string(period);
      const float size = clock.empty() ? 19 : 15;
      text(middle - label.size() * size / 3, clock.empty() ? (core_h - size) / 2 : 9, size, label, kMuted, bold);
    }
    if (!clock.empty()) {
      const float size = 34;
      text(middle - clock.size() * size / 3, period.empty() ? (core_h - size) / 2 : 31, size, clock, kGold, bold);
    }
  }
  if (penalties.configured) {
    fill(0, core_h, board_w, 1, {.23F, .32F, .40F, 1});
    text(9, core_h + 4, 14, "PEN", kMuted, bold);
    if (!penalties.count[0] && !penalties.count[1])
      text(49, core_h + 4, 15, "-", kMuted, regular);
    const bool paired = penalties.count[0] && penalties.count[1];
    for (size_t side = 0; side < penalties.rows.size(); ++side) {
      const float x = paired && side == 1 ? 203 : 49;
      // A single column names its team. With two columns, H/A identify the slots even
      // when both chosen names have the same initial.
      const auto& team = side == 0 ? labels.home : labels.away;
      const auto ink = side == 0 ? kHome : kAway;
      for (size_t r = 0; r < std::min(penalties.count[side], kVisiblePenaltyRows); ++r) {
        const auto& penalty = penalties.rows[side][r];
        const float top = core_h + 3 + r * kPenaltyHeight;
        if (paired) {
          text(x, top, 14, penalty.Label(side == 0 ? "H" : "A"), ink, bold);
        } else {
          constexpr float size = 17, advance = size * 2 / 3;
          const float name_width = team.name.size() * advance;
          const auto color = NameColor(team.rgb);
          if (const auto plate = ContrastPlate(color))
            fill(x - 2, top - 1, name_width + 4, size + 2, *plate);
          text(x, top, size, team.name, color, bold);
          text(x + name_width + advance, top, size, penalty.Label(""), ink, bold);
        }
      }
      if (penalties.count[side] > kVisiblePenaltyRows) {
        const std::string more = "+" + std::to_string(penalties.count[side] - kVisiblePenaltyRows) + " MORE";
        text(x, core_h + 4 + kVisiblePenaltyRows * kPenaltyHeight, 14, more, ink, regular);
      }
    }
  }
  return ok;
}
} // namespace hm::draw_display
