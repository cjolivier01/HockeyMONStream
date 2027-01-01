#include "hstream/src/libs/shifts/ShiftCsv.h"

#include <algorithm>
#include <utility>

namespace hm::shifts::csv {
namespace {
bool LineEnd(char character) {
  return character == '\n' || character == '\r';
}
} // namespace

absl::StatusOr<std::vector<Record>> Read(std::string_view text) {
  if (text.substr(0, 3) == "\xef\xbb\xbf")
    text.remove_prefix(3);
  // What a cell loses at its ends.
  const auto blank = [](char character) { return character == ' ' || character == '\t'; };
  const auto ends_cell = [&](size_t at) { return at >= text.size() || text[at] == ',' || LineEnd(text[at]); };
  std::vector<Record> records;
  size_t at = 0, line = 1;
  // Steps over one line end, which a CR and the LF after it are together.
  const auto end_line = [&] {
    if (text.substr(at, 2) == "\r\n")
      ++at;
    ++at;
    ++line;
  };
  while (at < text.size()) {
    Record record;
    record.line = line;
    bool holds = false;
    // One record: cells up to a line end that no quote holds, or to the text's end.
    while (true) {
      std::string cell;
      // Past the blanks before the cell; at the text's end where nothing else follows.
      const size_t begin = std::min(text.find_first_not_of(" \t", at), text.size());
      if (text.substr(begin, 1) == "\"") {
        at = begin + 1;
        while (true) {
          if (at >= text.size())
            return absl::InvalidArgumentError(
                "line " + std::to_string(record.line) + " has a quote that is not closed");
          if (text[at] == '"') {
            if (text.substr(at + 1, 1) == "\"") {
              cell.push_back('"');
              at += 2;
              continue;
            }
            ++at;
            break;
          }
          if (LineEnd(text[at])) {
            // A line end inside a cell is kept as one LF, however the file ends its lines.
            cell.push_back('\n');
            end_line();
            continue;
          }
          cell.push_back(text[at++]);
        }
        for (; !ends_cell(at); ++at)
          if (!blank(text[at]))
            return absl::InvalidArgumentError(
                "line " + std::to_string(record.line) + " has text between a closing quote and the next cell");
      } else {
        size_t end = begin;
        while (!ends_cell(end))
          ++end;
        size_t last = end;
        while (last > begin && blank(text[last - 1]))
          --last;
        cell.assign(text.substr(begin, last - begin));
        at = end;
      }
      holds = holds || !cell.empty();
      record.cells.push_back(std::move(cell));
      // A comma has another cell after it, which is empty where the text ends there.
      if (text.substr(at, 1) != ",")
        break;
      ++at;
    }
    // The record ended at a line end or with the text: either way the next one begins past it.
    end_line();
    while (!record.cells.empty() && record.cells.back().empty())
      record.cells.pop_back();
    if (holds)
      records.push_back(std::move(record));
  }
  return records;
}

std::string Cell(std::string_view text) {
  bool quoted =
      !text.empty() && (text.front() == ' ' || text.front() == '\t' || text.back() == ' ' || text.back() == '\t');
  for (const char character : text)
    quoted = quoted || character == ',' || character == '"' || LineEnd(character);
  if (!quoted)
    return std::string(text);
  std::string cell = "\"";
  for (const char character : text) {
    if (character == '"')
      cell.push_back('"');
    cell.push_back(character);
  }
  return cell + "\"";
}

std::string Line(const std::vector<std::string>& cells) {
  std::string line;
  for (size_t i = 0; i < cells.size(); ++i)
    line += (i == 0 ? "" : ",") + Cell(cells[i]);
  return line + "\n";
}

} // namespace hm::shifts::csv
