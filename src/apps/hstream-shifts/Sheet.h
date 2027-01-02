#pragma once

#include <filesystem>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftCorrect.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftSheet.h"
#include "src/apps/hstream-shifts/Commands.h"
#include "src/apps/hstream-shifts/Shown.h"

// What `correct` asks of a sheet a person gives back (Sheet.cpp, which also holds the command `sheet`): the
// words `--sheet FILE [--apply]` go with, the file read before anything of the game is, and the sheet's
// statements as the one correction `correct` then appends and saves as it saves a verb's.
namespace hm::shifts_tool {

// A UsageError for a command line that has `--sheet` beside a word it does not go with, or `--apply` without
// it: a sheet names every player and time itself.
void CheckSheetWords(const Arguments& arguments);

// A sheet as `correct --sheet FILE` reads it.
struct SheetFile {
  std::string path;
  shifts::Sheet sheet;
};
// Each fault with the file's path before it: NotFound for a file that is not there, InvalidArgument for one
// that is larger than a sheet or is no sheet, by what it is or by the line and the column.
absl::StatusOr<SheetFile> ReadSheetFile(const std::string& path);

// What a sheet says against the list as the game shows it, as one correction: the statements, whom they speak of, and
// what is said of them, a line a statement under a line that counts the sheet's rows. Its notes (rows of one player
// that overlap or touch, a time without seconds, a number without its zero) are said on the standard error.
// FailedPrecondition where the list or the corrections are not the ones the sheet was written for; InvalidArgument for
// a row that cannot be read against the game, by its line, and by its column where one cell is at fault; Internal
// where PlanSheet gives the sheet up after its rounds: each with the file's path before it.
absl::StatusOr<shifts::PlannedCorrection> PlanSheetCorrection(
    const SheetFile& file,
    const std::filesystem::path& game,
    const ShownList& shown,
    const shifts::CorrectionSettings& correct,
    const std::string& created_utc);

} // namespace hm::shifts_tool
