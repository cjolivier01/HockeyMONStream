#pragma once

#include <filesystem>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// Whether a list is old: what would make a list now, which `CheckList` holds a list to (ShiftReview.h), and
// the one comparison that costs a read, of the list with the evidence the game holds now. A list records
// what it was solved with: the solver's version, the hash of the baseline's `shifts.solver` section, the
// number of the scanner that read its evidence, and the evidence file's name and hash. After a package that
// changes the solver or its settings, or after a scan anew, the list still stands in the game; this says so.
// docs/shift-programs.md, "Whether a list is old".
namespace hm::shifts {

// What would make a list now, of this build and of a solver section that was resolved: this build's solver
// (`kSolverVersion`) and scanner (`kScannerVersion`), and the hash a solve records of the section.
ListMadeNow MadeNow(const SolverSettings& solver);
// The same of this build alone, for a caller that has no solver section at hand: the solver and the scanner,
// and no hash, so that whether a list's settings are the ones of now is unknown. `list` falls back to it
// under a baseline whose solver section does not resolve: it showed a list under such a baseline before it
// asked whether the list is old, and still does; `solve` is the command that refuses that baseline.
ListMadeNow MadeNowOfBuild();
// The same of a baseline: its `shifts.solver` section resolved. A key that is missing or is not what it has
// to be is refused by its name, with the baseline's file after it, as a fault of the configuration
// (ShiftRefusal.h).
absl::StatusOr<ListMadeNow> ReadMadeNow(const baseline_config::BaselineConfig& baseline);
// The same of the baseline this process uses (`baseline_config::load`), with what that load refuses.
absl::StatusOr<ListMadeNow> ReadMadeNow();

// Whether a list is of the evidence the game holds now: the hash of the file's bytes is the hash the list
// records. It reads the evidence file whole, 83 to 156 MB: a window calls it on a worker, and `list` only
// where it is asked to (`--check-evidence`). Unknown where the list records no evidence, as an import does
// not, and where the game holds no file of the name the list records: there is nothing to hold the list to,
// and that is not "old". Unknown, as a status, where the file cannot be read.
absl::StatusOr<MadeWith> CheckListEvidence(const std::filesystem::path& game, const ShiftList& list);

} // namespace hm::shifts
