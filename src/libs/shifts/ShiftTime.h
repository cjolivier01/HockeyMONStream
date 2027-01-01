#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Times as a person writes them and as a document holds them. A document holds game time, the position in
// the synchronized recording, in whole milliseconds; nothing here rounds.
namespace hm::shifts {

// The most a time of a document may be: a day.
inline constexpr int64_t kMaximumTimeMs = 86'400'000;

// The milliseconds of a time written `[[H:]MM:]SS[.mmm]`: seconds alone, minutes and seconds, or hours,
// minutes and seconds, with up to three digits of a second's fraction. The first field has six digits at
// most; after a colon a field has two digits and is under 60. nullopt for anything else: a sign, a blank,
// a fourth digit of the fraction, a point without a digit.
std::optional<int64_t> ParseTime(std::string_view text);

// HH:MM:SS.mmm, with as many digits for the hours as they need. A time before zero has a minus before it.
std::string FormatTime(int64_t milliseconds);

// The milliseconds of a number of seconds that is the double nearest to a whole number of milliseconds, as a
// time written with up to three decimals is once a JSON reader has read it: 7.01 is 7010. nullopt for a
// number that is finer than a millisecond, below zero, not finite, or above a thousand days.
std::optional<int64_t> SecondsToMilliseconds(double seconds);

} // namespace hm::shifts
