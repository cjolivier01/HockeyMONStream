#pragma once

#include "hstream/src/libs/scoreboard/Reading.h"

namespace hm::program {
// Pack the already resolved layout so every Program graph reads identical
// bytes. The property list reserves semicolon and equals as delimiters.
std::string EncodeReadingProperty(const scoreboard::ReadingSettings& settings);
absl::StatusOr<scoreboard::ReadingSettings> DecodeReadingProperty(const std::string& property);
} // namespace hm::program
