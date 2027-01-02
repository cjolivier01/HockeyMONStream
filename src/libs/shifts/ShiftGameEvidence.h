#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"

// The evidence of a game's run as a solve finds and reads it: which file of the game's shift directory it is,
// and the file read whole with the hash of what was read. `ShiftEvidence.h` knows no game directory; this
// does. It reads an evidence file and lists a directory: what links it needs neither a decoder nor the number
// reader.
namespace hm::shifts {

// The evidence of a game's run: of the run of that number or, without one, the game's only evidence.
struct GameEvidence {
  std::filesystem::path file; // GAME/_hockeymon/shifts/shifts[--label]-N.evidence
  std::string name; // the file's name
  std::string list_name; // the list of that run, without `.json`: shifts[--label]-N
};
// NotFound where the game has none, or none of that number; FailedPrecondition, which names them, where the
// game has the evidence of more than one run and no number says which, and where two labels carry the number.
absl::StatusOr<GameEvidence> FindGameEvidence(const std::filesystem::path& game, const std::optional<int64_t>& run);

// An evidence file read whole, with the hash of the bytes that were read: where the file changed between the
// hashing and the reading, Aborted.
struct WholeEvidence {
  Evidence evidence;
  std::string sha256;
};
absl::StatusOr<WholeEvidence> ReadEvidenceWhole(const std::filesystem::path& file);

} // namespace hm::shifts
