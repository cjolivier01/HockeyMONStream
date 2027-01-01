#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

// What the rules of the shift documents are written with: the first fault of a document's rules, said by the
// member's place and what it has to be, and what a reader says of a document that is not its own. The list,
// a game's corrections and a video's sidecar say these in the same words.
namespace hm::shifts::rules {

// A member of an array by its place: `players[3]`.
inline std::string At(const std::string& place, size_t index) {
  return place + "[" + std::to_string(index) + "]";
}

// The rules, one fault kept: the first.
class Rules {
 public:
  absl::Status status() const {
    return fault_;
  }
  void Require(bool holds, const std::string& place, const std::string& what) {
    if (!holds && fault_.ok())
      fault_ = absl::InvalidArgumentError(place + " " + what);
  }
  // The rule of a free text: a line or a file's name, which neither is unless it is UTF-8. A text that is not
  // UTF-8 is said to be that, whatever else its member has to be: the person who gave it sees what to change.
  void Text(bool holds, const std::string& place, std::string_view text, const std::string& what) {
    Require(holds, place, grammar::IsUtf8(text) ? what : "must be UTF-8");
  }
  void Range(const std::string& place, int64_t value, int64_t low, int64_t high) {
    Require(
        value >= low && value <= high,
        place,
        "must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
  }
  void Range(const std::string& place, const std::optional<int64_t>& value, int64_t low, int64_t high) {
    if (value)
      Range(place, *value, low, high);
  }
  void Share(const std::string& place, double value, double high = 1.0) {
    Require(value >= 0 && value <= high, place, "must be a number from 0 to " + std::to_string(static_cast<int>(high)));
  }
  void Share(const std::string& place, const std::optional<double>& value, double high = 1.0) {
    if (value)
      Share(place, *value, high);
  }
  // A span of game time inside a day that has a length.
  void SpanOf(const std::string& place, int64_t start_ms, int64_t end_ms) {
    Range(place + ".start_ms", start_ms, 0, kMaximumTimeMs);
    Range(place + ".end_ms", end_ms, 0, kMaximumTimeMs);
    Require(start_ms < end_ms, place + ".end_ms", "must be after " + place + ".start_ms");
  }
  void Limit(const std::string& place, size_t size, size_t maximum) {
    Require(size <= maximum, place, "holds more than " + std::to_string(maximum) + " entries");
  }
  void Number(const std::string& place, const std::string& number) {
    Require(IsPlayerNumber(number), place, "must be a player's number: one or two digits, or u1 to u9");
  }
  void Side(const std::string& place, const std::string& side) {
    Require(IsSide(side), place, "must be home or away");
  }
  void Hash(const std::string& place, const std::string& hash) {
    Require(grammar::IsHash(hash), place, "must be a SHA-256 as 64 hexadecimal digits");
  }
  void File(const std::string& place, const std::string& name) {
    Text(grammar::IsFileName(name), place, name, "must be a file's name without a path");
  }
  void Stamp(const std::string& place, const std::string& stamp) {
    Require(grammar::IsUtcStamp(stamp), place, "must be a time written YYYY-MM-DDTHH:MM:SSZ");
  }

 private:
  absl::Status fault_;
};

// Whether a document is an object of the schema a reader reads; InvalidArgument where it is not, said of
// `what` the reader reads, such as "a shift list". The document's own schema is repeated only where it is a
// schema's name: small letters, digits and hyphens, 64 at most.
inline absl::Status CheckSchema(const json::Node& document, const std::string& what, const char* schema) {
  if (!document.IsObject())
    return absl::InvalidArgumentError("is not " + what + ": it is not an object");
  const json::Node stated = document.Member("schema");
  if (stated.IsText() && stated.text() == schema)
    return absl::OkStatus();
  const std::string reads = std::string("this build reads ") + schema;
  if (!stated.IsText())
    return absl::InvalidArgumentError("is not " + what + ": it has no schema, and " + reads);
  const std::string name = stated.text();
  bool plain = !name.empty() && name.size() <= 64;
  for (const char character : name)
    plain = plain && (grammar::Small(character) || grammar::Digit(character) || character == '-');
  return absl::InvalidArgumentError(
      plain ? "is not " + what + " this build reads: its schema is " + name + ", and " + reads
            : "is not " + what + ": its schema is no schema's name, and " + reads);
}

} // namespace hm::shifts::rules
