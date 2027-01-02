#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// The shift solver's fitted numbers: what was measured on games whose shifts somebody had written down, for
// all three decoders and for their vote. One JSON file under src/libs/shifts/models/, embedded when the
// library is built; the file says where each table comes from. A number that was tuned by hand or by a sweep is a
// baseline key (SolverSettings.h); the method's own numbers are in the code. docs/shift-detection.md, "The solver".
namespace hm::shifts {

// The classes of number decoder P's rates are kept by, and a sighting's marks, in the model's order.
inline constexpr size_t kSolverNumberClasses = 3; // two: two digits other than 10; ten; one: one digit
inline constexpr size_t kSolverMarks = 8; // 1,0  1,1  2,0  2,1  2,2  3,0  3,1  3,2
const std::array<const char*, kSolverNumberClasses>& SolverNumberClassNames();
const std::array<const char*, kSolverMarks>& SolverMarkNames();

// A table by age: [seconds, value] knots joined by straight lines, flat outside them. The seconds ascend.
using SolverAgeTable = std::vector<std::array<double, 2>>;

struct SolverModel {
  std::string id;

  // Decoder T. The weight of a look that reads a player's two-digit number (not 10): at the reader's floor
  // and at the confidence from which a read is a sure one; and what is added where both readers give it.
  // None is below 0: a read counts for its number, and is counted where it weighs more than nothing.
  struct Paths {
    std::array<double, 2> w2_pinned{}, w2_stock{};
    double w2_agree = 0;
  } paths;

  // Decoder P. Sightings a second of each mark, on the ice and off it, by class of number:
  // rate_init[class][mark] is {on, off}.
  struct Presence {
    std::array<std::array<std::array<double, 2>, kSolverMarks>, kSolverNumberClasses> rate_init{};
  } presence;

  // Decoder L. How likely a player who has been on for so long leaves at a stoppage, how likely one who has
  // rested for so long enters at one, and the same two for a second of play.
  struct Lineup {
    SolverAgeTable stop_leave_by_age, stop_enter_by_rest, fly_leave_by_age, fly_enter_by_rest;
  } lineup;

  // The vote. The weights of a shift's confidence and of a candidate's.
  struct Vote {
    struct Confidence {
      double bias = 0, votes_minus_2 = 0, posterior = 0, log1p_reads = 0, weak_number = 0;
    } confidence_weights;
    struct Candidate {
      double bias = 0, posterior = 0, by_presence = 0;
    } candidate_weights;
  } vote;
};

// The ids of the models this build holds.
std::vector<std::string> SolverModelIds();
// The model of that id. NotFound names an id this build does not hold.
absl::StatusOr<SolverModel> LoadSolverModel(std::string_view id);
// Reads a model's text, which is what LoadSolverModel does with the embedded file. InvalidArgument names the
// member that is missing or is not what it has to be.
absl::StatusOr<SolverModel> ParseSolverModel(std::string_view json);

} // namespace hm::shifts
