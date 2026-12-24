#pragma once

#include <algorithm>
#include <optional>
#include <string_view>

namespace hm::scoreboard {
// Lowest to highest precedence within one configuration layer.
inline constexpr const char* kPositionPaths[] = {
    "rink.scoreboard.position",
    "pipeline.hmplaycropper.scoreboard_position",
    "pipeline.hmplaycropper.scoreboard-position",
    "pipeline.hmplaycropper.properties.scoreboard_position",
    "pipeline.hmplaycropper.properties.scoreboard-position",
    "pipeline.hmplaycropper.private-properties.scoreboard_position",
    "pipeline.hmplaycropper.private-properties.scoreboard-position"};

inline constexpr const char* kScalePaths[] = {
    "rink.scoreboard.scoreboard_scale",
    "pipeline.hmplaycropper.scoreboard_scale",
    "pipeline.hmplaycropper.scoreboard-scale",
    "pipeline.hmplaycropper.properties.scoreboard_scale",
    "pipeline.hmplaycropper.properties.scoreboard-scale",
    "pipeline.hmplaycropper.private-properties.scoreboard_scale",
    "pipeline.hmplaycropper.private-properties.scoreboard-scale"};

// rink.scoreboard.readings.per_second is a whole number of readings a second, from 1 to this.
inline constexpr int kMaximumReadingsPerSecond = 1000;

struct Orientation {
  bool horizontal{};
  bool vertical{};
};

enum class Position { kUpperLeft, kUpperCenter, kUpperRight };

inline std::optional<Position> ParsePosition(std::string_view value) {
  if (value == "upper-left")
    return Position::kUpperLeft;
  if (value == "upper-center")
    return Position::kUpperCenter;
  if (value == "upper-right")
    return Position::kUpperRight;
  return std::nullopt;
}

inline int HorizontalOffset(Position position, int output_width, int scoreboard_width) {
  const int available = std::max(0, output_width - scoreboard_width);
  return position == Position::kUpperRight ? available : position == Position::kUpperCenter ? available / 2 : 0;
}
} // namespace hm::scoreboard
