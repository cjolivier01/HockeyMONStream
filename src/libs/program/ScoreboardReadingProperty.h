#pragma once

#include "hstream/src/libs/scoreboard/Reading.h"

namespace hm::program {
// The resolved layout and graphic labels travel together. The property list reserves semicolon and equals.
std::string EncodeReadingProperty(const scoreboard::ReadingSettings& settings);
absl::StatusOr<scoreboard::ReadingSettings> DecodeReadingProperty(const std::string& property);
} // namespace hm::program
