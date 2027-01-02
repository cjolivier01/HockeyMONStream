#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftImport.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"

// The league's shift rows as a source of shifts: `stats/shift_rows.csv`, which the owner's stats tool writes
// from his sheets, one row a shift of one team's players. The format is another repository's: HockeyMONWeb's
// `scripts/parse_stats_inputs.py` writes it in `_write_shift_rows_csv`. docs/shift-videos.md says what is
// read of it.
//
// A row holds a person's name in its `Player` cell, and its `Import Key` is a hash over that name. Neither
// cell is read: the two columns are found by nobody, so nothing of them is stored, said or logged, and a row
// that is refused is named by its line.
namespace hm::shifts {

// The file's first line as that function writes it.
inline constexpr char kShiftRowsHeader[] =
    "Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key";

struct ShiftRowsRequest {
  // Whose shifts the rows are: home | away. The file is one team's and does not say which.
  std::string side;
  // The game's roster, or null for a game without one: it says which of the side's players a scoresheet lists
  // under another number than the one he wears (`known_as.scoresheet`).
  const Roster* roster = nullptr;
};

// What was read of a file of shift rows.
struct ShiftRowsRead {
  // Its shifts as a table the import reads (ShiftImport.h, format `table`): the columns side, number, start
  // and end, each shift on the line its row has in the file and every other line empty, so that what the
  // import refuses of the table it refuses by the file's own line.
  std::string table;
  size_t rows = 0; // the rows the file holds
  size_t kept = 0; // those that are a shift of the table
  // Rows whose two video cells are empty: they have no place in an archive, and are counted and left out.
  size_t without_video = 0;
  // The numbers of the file that the roster knows a player by, who wears another: {the file's, the one worn},
  // each once, in the order the file has them.
  std::vector<std::pair<std::string, std::string>> known_as;
};
// The columns are found by their names, wherever they stand: `Jersey #`, `Video Seconds` and `Video Seconds
// End`. Of a row, the jersey is the sheet's number, one or two digits: it is the number worn unless the roster
// knows a player of the side by it on the scoresheet, who is then the player. The two video cells are
// positions in an archive: seconds, or [[H:]MM:]SS[.mmm].
// InvalidArgument, by the line, for a file whose first line lacks one of the three columns or names one
// twice, and for a row that is no shift: one video cell without the other, a cell that is no time, an end at
// or before its start, a jersey that is no number; and where the roster knows two players of the side by one
// number of the file.
absl::StatusOr<ShiftRowsRead> ReadShiftRows(std::string_view text, const ShiftRowsRequest& request);

// The list of an import of such a file: `request` as `ImportShifts` takes it, with the format `rows`, the
// file's bytes as its text and the archive the video seconds are positions in. An interval is a clip, cut as
// it stands, unless the request says otherwise. InvalidArgument as `ReadShiftRows` and `ImportShifts` give it,
// for a request on game time, and for a file none of whose rows has its video seconds.
struct ImportedShiftRows {
  ShiftList list;
  ShiftRowsRead read;
};
absl::StatusOr<ImportedShiftRows> ImportShiftRows(const ImportRequest& request, const ShiftRowsRequest& rows);

} // namespace hm::shifts
