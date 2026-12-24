#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/scoreboard/ReadingCell.h"

namespace hm::scoreboard {
struct Observation {
  std::string layout;
  uint64_t time_ns;
  // Missing keys are unsupported. An empty optional is present but unreadable.
  std::map<std::string, std::optional<std::string>> fields;
  std::string JsonLine() const;
};

struct ReadingFormat {
  std::string pattern;
  std::vector<int> digits, dots, dark_dots, blank_digits;
};
struct ReadingLayout {
  std::string name;
  int width, height;
  bool red_only{false};
  ClockRegistration registration;
  std::vector<ReadingCell> cells;
  std::map<std::string, std::vector<ReadingFormat>> fields;
  static absl::StatusOr<ReadingLayout> Parse(const std::string& json);
  // One code for each cell and two strengths, as the kernel returns them: every cell's strength in the light it
  // is read by, then every cell's in the camera's.
  Observation Decode(uint64_t time_ns, const std::vector<int8_t>& glyphs, const std::vector<uint8_t>& strengths) const;
};

} // namespace hm::scoreboard
