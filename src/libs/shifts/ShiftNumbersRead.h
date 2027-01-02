#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftEvidence.h"

// What an evidence file's reads say were the numbers on the ice: the list a scan ends with, which a roster is
// typed from. It reads an evidence file's rows and nothing else, so what links it needs neither a decoder nor
// the number reader.
namespace hm::shifts {

// The numbers a scan read, most often first: a look counts for the number its surer band reads (the first
// band's where both are as sure), where that read's confidence is at least `minimum_confidence` and it
// carries no overlay mark.
struct ReadNumber {
  std::string text;
  int64_t looks = 0;
};
std::vector<ReadNumber> NumbersRead(const Evidence& evidence, double minimum_confidence);
// The line a scan ends with: how many numbers were read and, of the `most` read most, each with its looks:
// "numbers read, with the looks that read each (3 numbers): 17:40 4:12 88:1".
std::string NumbersSummary(const std::vector<ReadNumber>& numbers, size_t most);

} // namespace hm::shifts
