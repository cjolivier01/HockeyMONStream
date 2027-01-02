#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"

// A sheet of a game's shifts: comma-separated values a person opens in a spreadsheet program, changes and
// hands back, as a second way to correct. It is written from a list with the game's corrections applied, one
// row a shift that stands, with where the shift begins and ends as positions in one archive in whole seconds.
// Read back, the rows are compared with the rows that were written, by value, and what differs becomes
// statements for the game's corrections. Nothing here reads or writes a file, looks at a clock or at the
// environment. docs/shift-videos.md describes the file and what a person may change in it.
//
//   hstream-shift-sheet-v1,list=shifts-3,list_sha256=...,corrections=12,archive=...,start_ms=300000,
//       length_ms=5400000,rows=...                                   (one line)
//   id,side,number,start,end,at,shift,period,state
//   1,home,17,513,571,0:08:33,4,1,detected
//
// The first line says what the sheet was written for. `id` numbers the rows as they were written; a row a
// person adds has none. `side`, `number`, `start` and `end` are what a person changes. The other columns
// are for reading and are not read back: where the shift begins as a player shows it, its number among the
// player's shifts, its period and what became of it.
//
// A list holds milliseconds and a sheet whole seconds: a start is written as the second it lies in and an end
// as the second that holds it, so that the two cells hold the shift whole. A cell that still shows what was
// written for its row is untouched, and the time it stands for stays the list's own, to the millisecond; a
// cell that shows anything else is the whole second it shows. So a sheet that comes back as it was written
// gives no statement, whatever a spreadsheet made of its text.
namespace hm::shifts {

inline constexpr char kSheetFormat[] = "hstream-shift-sheet-v1";
// A sheet of every shift a list may hold is under two megabytes; this bounds what is read of another file.
inline constexpr size_t kMaximumSheetBytes = size_t{4} << 20;
// Twice as many as a list may hold shifts. What a game's corrections leave standing of a list can be more,
// where a cut goes through shifts of one player that overlap: PrintSheet writes no sheet of more rows or of
// more bytes than these, so that a sheet that is written can be read.
inline constexpr size_t kMaximumSheetRows = 65536;

// What a sheet is written for, which its first line says.
struct SheetSource {
  std::string list_name; // without `.json`
  std::string list_sha256; // of the list's bytes
  int64_t corrections_revision = 0; // 0: the game has no corrections
  std::string archive_name; // the archive whose positions the times are
  int64_t archive_start_ms = 0; // the game time of its first picture
  int64_t archive_length_ms = 0; // how long it is
};

struct PrintedSheet {
  std::string text;
  size_t rows = 0, players = 0; // the shifts in it, and the players they are of
  // Shifts that stand and lie wholly outside the archive: they have no position in it and no row.
  size_t outside = 0;
};
// The sheet of a list as the game's corrections leave it. InvalidArgument for a source that is none: a list's
// or an archive's name that is no name, a hash that is none, an archive without a length. FailedPrecondition
// for a list of which more shifts stand in the archive than kMaximumSheetRows, or whose sheet would be larger
// than kMaximumSheetBytes: ParseSheet would not read it back.
absl::StatusOr<PrintedSheet> PrintSheet(
    const SheetSource& source,
    const ShiftList& list,
    const EffectiveList& effective);

// One row of a sheet as it was read.
struct SheetRow {
  size_t line = 0; // of the file
  std::optional<int64_t> id; // the row it was written as; none for a row a person added
  std::string side; // home | away
  std::string number; // one or two digits as the cell has them, or u1 to u9
  int64_t start_s = 0, end_s = 0; // positions in the archive
  // Whether the cell shows hours and minutes and no seconds, as a time of day does: `1:10:00`, `1:10 AM`.
  // A spreadsheet that takes what is typed for a time of day writes `1:10`, typed for a minute and ten
  // seconds, that way.
  bool start_without_seconds = false, end_without_seconds = false;
};
struct Sheet {
  SheetSource source; // what its first line says
  std::string rows_sha256; // the hash of the rows it was written with
  std::vector<SheetRow> rows;
};
// A sheet as a spreadsheet program saves it: with or without a byte order mark, its lines ended either way,
// cells in quotes or not, rows padded with empty cells, rows that hold nothing in any place, columns in any
// order with columns of the person's own among them. The first line is the first that holds a cell, so a row
// put before it that holds nothing is not read either. The cells of the first line move with their columns, so
// the format's name is the cell of that line that holds it, wherever it stands, and the line's other cells are
// read in any order, past empty ones. A number may come back without a zero it began with, a time as seconds,
// as M:SS or as H:MM:SS, each with a fraction of zeros or without, or as the time of day a spreadsheet makes of
// H:MM:SS that is typed (`12:12:34 AM` for 0:12:34). InvalidArgument for a file that is no sheet, by what it is
// where that can be told (separated by semicolons or tabs, UTF-16), and for a cell that cannot be read as its
// value, by its line and its column. No text of the file is repeated.
absl::StatusOr<Sheet> ParseSheet(std::string_view text);

// What the game holds when a sheet comes back.
struct SheetGame {
  std::string list_name, list_sha256;
  int64_t corrections_revision = 0;
};

struct SheetPlan {
  // The statements of one action, in the order they are appended. None for a sheet that shows what the list
  // shows.
  std::vector<Statement> statements;
  // Whom they speak of, each once, in the order they are first named.
  std::vector<PlayerKey> players;
  // What the person should read: a changed time that shows hours and minutes without seconds, which is
  // what a spreadsheet makes of minutes and seconds; rows of one player that overlap or touch, which the list
  // shows as one shift; a number without its zero on a side where a player wears that number too, whose row
  // stays the player's it was written for.
  std::vector<std::string> notes;
  // The sheet's rows by what became of them, and the rows it was written with that it no longer has.
  size_t rows = 0, unchanged = 0, moved = 0, given = 0, added = 0, removed = 0;
};
// The statements that make the list show what the sheet shows. A row's player is resolved against the
// numbers the game knows: the roster's and the list's. Then, for each player, the time the rows give him is
// compared with the time the list gives him:
//   a shift none of whose time he keeps            `off`, scope `shift`, over it
//   time he loses out of a shift he keeps part of  `off`, scope `span`, over it
//   time he gains                                  `on` over it
// with every `off` before the first `on`. So a deleted row is one statement, a row given to another player
// two, a moved start or end one, an added row one, and a row that was not touched none. Where the rules of
// `EffectiveShifts` would then show something else (a cut leaves a piece they let go, an `on` takes back a
// shift that was dropped earlier) the statements that put that right follow.
//
// FailedPrecondition where the list or the corrections are not the ones the sheet was written for, or the
// sheet's rows are not the rows this build writes for them: the sheet is to be written again. InvalidArgument
// for a row that cannot be read against the game, by its line, and by its column where one cell is at fault:
// an `id` the sheet was not written with or has twice, a number neither the game's roster nor the list has on
// that side, a time past the archive's end; and, by its line alone, a row that ends at or before its start.
// Nothing is planned for a sheet with one such row. Internal where the statements still do not make the list
// show the rows after they were put right eight times, which rows over shifts of one player that overlap in a
// pile can come to: the sheet is given up, and nothing is planned of it either.
// `roster` is null for a game without one.
absl::StatusOr<SheetPlan> PlanSheet(
    const Sheet& sheet,
    const SheetGame& game,
    const ShiftList& list,
    const Corrections& corrections,
    const CorrectionSettings& settings,
    const Roster* roster,
    const std::string& created_utc);

} // namespace hm::shifts
