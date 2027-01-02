#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftNumbersRead.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/SolverSettings.h"
#include "hstream/src/libs/shifts/SolverSuggest.h"

// A roster from a run's evidence, as a value a program reads: the numbers each of two sweater colours shows
// again and again, which of the two is the side a roster lists, and every number the scan read.
// `hstream-shifts roster GAME --suggest` prints it in prose and, with `--json`, as the document below; a
// window that calls `ReadRosterSuggestion` shows the same of the same game. It reads an evidence file whole,
// 83 to 156 MB and about half a second: a window calls it on a worker. docs/shift-programs.md has the
// document member by member; docs/shift-detection.md, "Without a roster", says what a suggestion is worth.
namespace hm::shifts {

struct GameRosterSuggestion {
  // The evidence file it was made from, by its name in the game's shift directory; empty where the caller
  // read the evidence itself.
  std::string evidence_name;
  // False where the evidence holds too few looks of repeated reads of two-digit numbers for two sides to be
  // told apart by their sweaters: no side has a number then.
  bool found = false;
  // home | away where the first side is that side of the roster, which lists its players and not the
  // other's; empty where the roster lists neither side or both: nothing then says which of the two is home.
  std::string first_is;
  // The two sides' numbers, each with the sightings of it that count on its side and the different minutes of
  // the game they begin in: by falling sightings, then by rising number.
  std::array<std::vector<SolverSuggestedNumber>, 2> sides;
  // Every number the scan read, most read first, with the looks that read each: what the two sides were taken
  // from, and what they left out.
  std::vector<ReadNumber> numbers_read;

  // A side as a roster's side is typed and `roster --set SIDE=` takes it: its numbers by rising value with
  // commas between them; empty for a side without a number.
  std::string SideText(size_t side) const;
};

// The settings a suggestion is made with: the baseline's `shifts.solver` section and, of `shifts.scan`, the
// confidence from which a read counts among the numbers read.
struct SuggestionSettings {
  SolverSettings solver;
  double read_confidence = 0;
};
// Read from a baseline. A key that is missing or is not what it has to be is refused by its name, with the
// baseline's file after it, as a fault of the configuration (ShiftRefusal.h): no value has a fallback here.
absl::StatusOr<SuggestionSettings> ReadSuggestionSettings(const baseline_config::BaselineConfig& baseline);
// The same of the baseline this process uses (`baseline_config::load`), with what that load refuses.
absl::StatusOr<SuggestionSettings> ReadSuggestionSettings();

// The suggestion of an evidence that was read, against a roster: a roster that lists one side's players and
// not the other's says which of the two sides the first is. What `SuggestGameRoster` refuses: a roster the
// solver cannot take, an evidence that does not know the stock reader or one of the bands.
absl::StatusOr<GameRosterSuggestion> RosterSuggestionOf(
    const Evidence& evidence,
    const Roster& roster,
    const SuggestionSettings& settings);

// The suggestion of a game's run: the evidence of the list of that name or of the run of that number
// (`FindGameEvidence`), the game's roster as it stands, the evidence read whole. NotFound, with the word
// `no-evidence`, where the game holds none; what the roster's read and the evidence's read refuse; and what
// `RosterSuggestionOf` refuses. It writes nothing and takes no lock.
absl::StatusOr<GameRosterSuggestion> ReadRosterSuggestion(
    const std::filesystem::path& game,
    const std::string& list,
    const std::optional<int64_t>& run,
    const SuggestionSettings& settings);

// The document `roster GAME --suggest --json` prints, version 1:
//   {"version": 1, "evidence": NAME, "found": true | false, "first_is": "" | "home" | "away",
//    "sides": [[{"number": 17, "sightings": 40, "minutes": 12}, ...], [...]],
//    "texts": ["4,8,17", "9,12"],
//    "numbers_read": [{"text": "17", "looks": 40}, ...]}
// `sides` and `texts` have two entries always, the first side's first.
inline constexpr int64_t kRosterSuggestionVersion = 1;
json::Node RosterSuggestionDocument(const GameRosterSuggestion& suggestion);

} // namespace hm::shifts
