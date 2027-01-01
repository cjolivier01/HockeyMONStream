#include "hstream/src/libs/shifts/ShiftNumbersRead.h"

#include <algorithm>
#include <map>

namespace hm::shifts {

std::vector<ReadNumber> NumbersRead(const Evidence& evidence, double minimum_confidence) {
  // Each look's surer read: the larger confidence; of two as sure, the one that comes first.
  std::map<std::string, int64_t> counted;
  size_t at = 0;
  while (at < evidence.reads.size()) {
    const EvidenceRead& first = evidence.reads[at];
    const EvidenceRead* surest = nullptr;
    for (; at < evidence.reads.size() && evidence.reads[at].k == first.k && evidence.reads[at].ordinal == first.ordinal;
         ++at) {
      const EvidenceRead& read = evidence.reads[at];
      if (read.overlay || read.text.empty())
        continue;
      if (surest == nullptr || read.confidence > surest->confidence)
        surest = &read;
    }
    if (surest != nullptr && surest->confidence >= minimum_confidence)
      ++counted[surest->text];
  }
  std::vector<ReadNumber> numbers;
  for (const auto& [text, looks] : counted)
    numbers.push_back({text, looks});
  std::stable_sort(
      numbers.begin(), numbers.end(), [](const ReadNumber& a, const ReadNumber& b) { return a.looks > b.looks; });
  return numbers;
}

std::string NumbersSummary(const std::vector<ReadNumber>& numbers, size_t most) {
  std::string said = "numbers read, with the looks that read each (" + std::to_string(numbers.size()) +
      (numbers.size() == 1 ? " number" : " numbers");
  if (numbers.size() > most)
    said += ", the " + std::to_string(most) + " read most";
  said += "):";
  for (size_t i = 0; i < numbers.size() && i < most; ++i)
    said += " " + numbers[i].text + ":" + std::to_string(numbers[i].looks);
  return said;
}

} // namespace hm::shifts
