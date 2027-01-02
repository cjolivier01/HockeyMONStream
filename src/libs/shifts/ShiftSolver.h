#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverSettings.h"
#include "hstream/src/libs/shifts/SolverSuggest.h"
#include "hstream/src/libs/shifts/SolverVote.h"

// From a run's evidence and a game's roster to the run's shift list: the solver's answer as the document
// `list`, `correct` and `video` read. The solver knows two teams, A and B, by the numbers they wear, and
// seconds of the run's clock; a list knows the roster's two sides, the numbers as the roster spells them,
// and game time. This is where the one becomes the other, and where the list gets what binds it to its run,
// its archive, its evidence and its roster. Nothing here knows a game's layout: a caller names the evidence
// and the roster and places the list. docs/shift-detection.md, "The solver", and docs/shift-videos.md
// describe the list.
namespace hm::shifts {

// ---- The roster, as the solver takes it.

// A side's players as the solver knows them. `home` is the solver's team A and `away` its team B: the names
// say nothing of which sweater is which.
struct SolverSide {
  // What the solver is given: the dressed players who wear a number, by its value.
  SolverRosterTeam team;
  // The roster's own spelling of each of those numbers, by value: `07` for 7 where the roster says so. A
  // number without an entry is spelled as its value.
  std::vector<std::string> spelled = std::vector<std::string>(100);
  // The dressed players the solver cannot be given, who are listed without a shift: a sweater that shows
  // no number a reader reads (`u1` to `u9`).
  std::vector<std::string> unreadable;
  // The roster lists nobody of this side.
  bool empty = true;

  // A number as a list names it.
  std::string Spell(int number) const;
};
struct SolverSides {
  SolverSide home, away;
};
// InvalidArgument where a side lists two dressed players whose numbers are one value, as `7` and `07` are:
// a read cannot tell them apart. A player who is not dressed is not the solver's.
absl::StatusOr<SolverSides> SolverSidesOf(const Roster& roster);

// ---- From the solver's seconds to game time.

// The run's clock against the game's: the game time of the run's first sample, and that sample's own time
// on the run's clock.
struct SolveClock {
  int64_t origin_ns = 0, first_sample_ns = 0;
  // Game time, in whole milliseconds, of a time on the run's clock, to the nearest; and of a second of the
  // solver's grid.
  int64_t Ms(int64_t run_ns) const;
  int64_t SecondMs(int64_t second) const {
    return Ms(second * 1'000'000'000);
  }
};
// The first sample's time is the time of the instant that shows the archive's first picture; where the
// scan's first instant is a later picture, it is that instant's time less its pictures' periods, which
// needs the run's frame period. `stated_origin_ns` is a person's word for the origin, for an evidence that
// states none. FailedPrecondition where the evidence states no origin and nobody says one, where the two
// differ, and where the first sample's time cannot be had.
absl::StatusOr<SolveClock> SolveClockOf(const Evidence& evidence, const std::optional<int64_t>& stated_origin_ns);

// ---- The solve.

struct SolveRequest {
  // When the list is made: YYYY-MM-DDTHH:MM:SSZ.
  std::string created_utc;
  // The evidence file by its name, as the list names it, and the SHA-256 of its bytes.
  std::string evidence_name, evidence_sha256;
  // A person's word for the game time of the run's first sample, for an evidence that states none.
  std::optional<int64_t> origin_ns;
  // Game time before which and after which nothing is solved: what the evidence holds outside is left
  // out, and no shift reaches outside, for an archive that begins before the game does or ends after it.
  std::optional<int64_t> from_ms, to_ms;
};

// What a solve says beside its list.
struct SolveResult {
  ShiftList list;
  // The side nobody typed, whose numbers were taken from the evidence, with those numbers; none where both
  // sides were typed.
  std::string suggested_side;
  std::vector<SolverSuggestedNumber> suggested;
  // True where the evidence shows numbers on two sweater colours and the typed side's numbers do not say
  // which of the two is its: no number was taken for the side nobody typed.
  bool colours_untold = false;
  // Counts for the line a command says.
  int64_t skaters = 0, shifts = 0, candidates = 0, inferred = 0, unnamed = 0;
  int64_t seconds = 0;
};

// Solves a run. The roster's home side is the solver's team A and its away side team B. A side the roster
// lists nobody of is solved with the numbers the evidence suggests for it (SuggestRoster, the other side's
// numbers known), and the list says so in a warning. Those are the numbers of the sweater colour that is not
// the typed side's, and the typed side's colour is the one on which more of its skaters' numbers are
// suggested. Where neither colour is, nothing says which is which and no number is taken: the warning says
// that where either colour has a suggested number, and that no number shows often enough where neither has. Every
// dressed player of the roster is in the list: a skater the solver took with his shifts and candidates, a
// goalie and a player whose sweater shows no number without any, a number the solver found beyond the roster
// last; a listed number the solver took off for a discovered one is in the side's report alone. A player the
// roster marks as not dressed is not given to the solver, which lists his number as one found beyond the
// roster where the reads show it worn all the same.
//   Times: a shift from second a up to second b of the solver's grid is from the game time of the run's
//   second a to that of second b, in whole milliseconds; a shift does not begin before the run's first
//   sample, and none reaches outside the two game times a request gives. Two game times between which the
//   evidence holds no instant are refused with the game times the run lies between. The play and the periods
//   are the evidence's, each end to the nearest millisecond; a stretch and a period whose two ends are one
//   millisecond then, as a game time can cut one, are in no list and are not given to the solver: the
//   decoders see the play and the periods the list states.
//   Numbers: a confidence, the mean votes and the mean posterior are kept to three decimals, rounded as
//   the measured program rounds them.
//   `best_look`: of the looks that count for the shift's reads, the one the reader is surest of, the
//   first of those that are as sure: its instant's game time and sample, its box on the canvas and in the
//   archive's picture, in whole pixels. A look whose instant has no Program camera has no place in the
//   picture and is passed over, and so is every look where the evidence states no picture size.
// NotFound where the roster lists no player of either side. InvalidArgument for a roster the solver cannot take, a
// setting or a model a decoder cannot run with, an evidence whose rows a table rules out or that lacks what a list must
// state of its run (`game.id`, `run.id`, `database.name`, `run.samples`), and one whose names a list cannot state
// (`CheckEvidenceNames`). FailedPrecondition for an evidence that states no origin where nobody says one, and for a
// reader or a band in use that the evidence does not know. Cancelled when `cancelled` said so.
absl::StatusOr<SolveResult> SolveToList(
    const Evidence& evidence,
    const Roster& roster,
    const SolverSettings& settings,
    const SolverModel& model,
    const SolveRequest& request,
    const SolverCancelled& cancelled = {},
    const SolverTold& told = {});

// A roster for the evidence of a run, as `roster --suggest` prints it: the two sides the evidence shows,
// and, where the roster lists one side's players and not the other's, which of the two is the listed one.
struct RosterSuggestion {
  SolverSuggestion suggestion;
  // home | away where the suggestion's first side is that side of the roster: the roster lists that side
  // alone, and the first side holds more of its skaters' numbers than the second. Empty where the roster
  // says nothing of either side, or of both, and where the listed side's numbers do not tell the two apart:
  // neither holds more of them than the other.
  std::string first_is;
};
absl::StatusOr<RosterSuggestion> SuggestGameRoster(
    const Evidence& evidence,
    const Roster& roster,
    const SolverSettings& settings);

// A side's suggested numbers as a person types a side: by rising value, with commas between them.
std::string SuggestedSideText(const std::vector<SolverSuggestedNumber>& numbers);

// The SHA-256 of a file's bytes as 64 hexadecimal digits, read a piece at a time. NotFound where the file is
// not there; Unknown where it cannot be read.
absl::StatusOr<std::string> FileSha256(const std::filesystem::path& file);

} // namespace hm::shifts
