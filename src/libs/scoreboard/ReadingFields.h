#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/scoreboard/ReadingCell.h"

namespace hm::scoreboard {
// A digit with dead segments can leave one read of a field between several texts. Up to this many are kept; a
// read with more is no read.
inline constexpr size_t kMaximumAlternatives = 8;
struct Observation {
  std::string layout;
  uint64_t time_ns;
  // Missing keys are unsupported. An empty optional is present but unreadable.
  std::map<std::string, std::optional<std::string>> fields;
  // One read's fields that a digit with dead segments leaves between two to kMaximumAlternatives texts, each with
  // those texts. Such a field has no value in `fields`. A published observation has none, and no record carries
  // them.
  std::map<std::string, std::vector<std::string>> alternatives;
  std::string JsonLine() const;
};

// Map half-open cell edges from the catalog's bounding rectangle to the game's.
using LayoutBox = std::array<int, 4>;
LayoutBox MapLayoutBox(LayoutBox cell, LayoutBox source, LayoutBox target);
absl::StatusOr<std::string> AlignedReadingProfile(const std::string& profile, LayoutBox target);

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
  // is read by, then every cell's in the camera's. A digit's code stands for its class, and a field has a text for
  // every choice of one numeral of each class that its format allows: one text is its value, several are its
  // alternatives.
  Observation Decode(uint64_t time_ns, const std::vector<int8_t>& glyphs, const std::vector<uint8_t>& strengths) const;
};

} // namespace hm::scoreboard
