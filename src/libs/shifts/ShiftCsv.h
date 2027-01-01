#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"

// Comma-separated values as a spreadsheet program saves them and as another repository's tool writes them: the
// text a sheet of shifts is read back from (ShiftSheet.h), and the league's rows (ShiftRows.h). Nothing here
// knows what a cell means. docs/shift-videos.md describes the two files.
namespace hm::shifts::csv {

struct Record {
  // The line of the file the record begins on, from 1: what a spreadsheet numbers the row with, unless a cell
  // before it holds a line end.
  size_t line = 0;
  // Its cells, without the empty ones at its end: a spreadsheet pads every row to the widest.
  std::vector<std::string> cells;
};

// The records of a text. A byte order mark before the first is passed over. A record ends at a line end,
// which is LF, CR LF or a CR alone, or with the text. A cell in double quotes runs to its closing quote, over
// separators and line ends, and two quotes inside it are one; any other cell loses the blanks and tabs at its
// two ends. A record without a cell that holds something is left out: a spreadsheet ends a file with such
// rows. InvalidArgument, by the line the record begins on, for a quote that is not closed and for anything
// but blanks between a closing quote and the next separator.
absl::StatusOr<std::vector<Record>> Read(std::string_view text, char separator = ',');

// A cell as it is written: in double quotes, with each quote inside it doubled, where it holds a comma, a
// quote or a line end or has a blank at one of its ends; as it is otherwise.
std::string Cell(std::string_view text);

// The cells of one record with commas between them and a line end after the last.
std::string Line(const std::vector<std::string>& cells);

} // namespace hm::shifts::csv
