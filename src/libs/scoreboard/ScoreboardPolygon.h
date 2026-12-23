#pragma once

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace hm::scoreboard {
// The scoreboard's four corners in one stitched output, in that output's pixels, x then y.
using Polygon = std::array<std::array<float, 2>, 4>;

// Reads the polygon from the text it travels as: the play cropper's
// `scoreboard-perspective-polygon`, the stitcher's `scoreboard-ungraded-polygon` and the scoreboard
// value of a stitched frame's output epoch. That is eight finite numbers between commas, x then y
// for each corner. Any other text is no polygon.
inline std::optional<Polygon> ParsePolygon(std::string_view text) {
  Polygon polygon{};
  size_t begin = 0;
  for (size_t index = 0; index < 8; ++index) {
    // The last number takes the rest of the text, so a ninth one fails its parse.
    const size_t end = index == 7 ? text.size() : text.find(',', begin);
    if (end == std::string_view::npos)
      return std::nullopt;
    const std::string number(text.substr(begin, end - begin));
    char* rest = nullptr;
    errno = 0;
    const float value = std::strtof(number.c_str(), &rest);
    // Nothing read, as for an empty number or one of white space alone, is no number.
    if (rest == number.c_str() || errno == ERANGE || !std::isfinite(value))
      return std::nullopt;
    while (*rest == ' ' || (*rest >= '\t' && *rest <= '\r'))
      ++rest;
    if (*rest != '\0')
      return std::nullopt;
    polygon[index / 2][index % 2] = value;
    begin = end + 1;
  }
  return polygon;
}

// Eight zeros are how the text says that the scoreboard is off.
inline bool IsDisabledPolygon(const Polygon& polygon) {
  for (const auto& point : polygon)
    if (point[0] != 0.0f || point[1] != 0.0f)
      return false;
  return true;
}
} // namespace hm::scoreboard
