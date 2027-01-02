#pragma once

// Made-up lists, what a person changed in their sheets, and the time each player has to have afterwards:
// shift_sheet_cases.inc, which shift_sheet_cases.py writes without a line of the library. The script's head
// says what a sheet is by contract and what each kind of row means. Nothing here is of a real game.

#include <cstdint>

namespace hm::shifts::testdata {

enum class SheetCaseKind {
  archive, // first: the game time of the archive's first picture; second: its length
  shift, // a shift of the list
  said_on, // a statement the game's corrections hold before the sheet is written
  said_off_span,
  said_off_shift,
  roster, // a number the game's roster holds beside the list's
  remove, // the row with the id `first` is taken out
  set, // a cell of the row with the id `first` gets another text: COLUMN=TEXT
  add, // a row without an id: side and number are its cells, text is "START END"
  same, // the sheet says what the list says: no statement may come of it
  want, // time the player has to have afterwards
};

struct SheetCaseRow {
  int number; // the case's, from 1
  SheetCaseKind kind;
  const char* side;
  const char* player; // the number worn, or the cell's text for a row that is added
  int64_t first, second;
  const char* text;
};

inline constexpr SheetCaseRow kSheetCaseRows[] = {
#define SHEET_CASE_ROW(number, kind, side, player, first, second, text) \
  {number, SheetCaseKind::kind, side, player, first, second, text},
#include "src/libs/shifts/testdata/shift_sheet_cases.inc"
#undef SHEET_CASE_ROW
};

} // namespace hm::shifts::testdata
