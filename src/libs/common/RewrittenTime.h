#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hm {

// What a YAML 1.1 writer leaves of a time.
//
// Native writes some times into a game's file as plain scalars: the reference
// that a calibration's claim binds, for one. The web service reads such a file
// with a YAML 1.1 library and writes it again, and YAML 1.1 reads a plain
// HH:MM:SS.mmm as a number in base 60. The file comes back with seconds in the
// time's place, summed in floating point: 61.028999999999996 for 00:01:01.029,
// 5.5 for 00:00:05.500, and the integer 36000 for 10:00:00, since whole seconds
// are read that way from ten hours. No saved file gives the text back, but the
// number still says which time it was and how that time was spelled.

// The milliseconds of a number of seconds that is a whole millisecond with
// float noise. `seconds` and `decimals` are the digits before and after the
// point: one to six of seconds, and up to twenty decimals. nullopt when the
// number is further from a whole millisecond than half a unit of its fifteenth
// digit, counted from the first digit of the seconds, or from the units digit
// below one second. Fifteen significant digits are what a double holds:
//
//   x  = the number in units of 1e-20 s, exactly
//   ms = floor((x + 5e16) / 1e17), the nearest millisecond
//   d  = the digits of `seconds` without leading zeros, at least one
//   accepted when |x - ms * 1e17| <= 5 * 10^(d + 4)
//
// The noise of a sum of a time's hours, minutes and seconds stays well inside
// that bound. A number that is really finer than a millisecond, to any digit
// somebody could have meant, is outside it.
std::optional<int64_t> NoisyMilliseconds(std::string_view seconds, std::string_view decimals);

// The [-]HH:MM:SS or [-]HH:MM:SS.mmm that such a writer replaced with the
// number `text`, or nullopt when `text` is no such number. Seconds with a
// decimal point stand for HH:MM:SS.mmm: up to three decimals as they are, more
// where NoisyMilliseconds reads them. An integer from 36000 stands for
// HH:MM:SS. Both below a day, and written as a number is: no leading zero, no
// exponent, no other sign than a minus. Seconds without a point below ten
// hours are not read: no writer leaves them of a time.
std::optional<std::string> RewrittenTimeSpelling(std::string_view text);

} // namespace hm
