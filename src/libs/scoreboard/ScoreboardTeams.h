#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace hm::scoreboard {
struct TeamLabel {
  std::string name;
  uint32_t rgb; // 0xRRGGBB
};
struct Teams {
  TeamLabel home, away;
};

inline constexpr std::size_t kMaximumTeamNameLength = 24;

inline constexpr bool ValidTeamName(std::string_view value) {
  const auto alphanumeric = [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  };
  if (value.empty() || value.size() > kMaximumTeamNameLength || !alphanumeric(value.front()) || value.back() == ' ')
    return false;
  for (char c : value)
    if (!alphanumeric(c) && std::string_view(" .&'()-").find(c) == std::string_view::npos)
      return false;
  return true;
}

inline constexpr bool ValidTeamColor(std::string_view value) {
  if (value.size() != 7 || value.front() != '#')
    return false;
  for (char c : value.substr(1))
    if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F') && !(c >= 'a' && c <= 'f'))
      return false;
  return true;
}
} // namespace hm::scoreboard
