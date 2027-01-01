// Comma-separated values as a spreadsheet program saves them: records and cells, quotes, line ends of every
// kind, what is dropped at a record's end, and what is refused by its line.
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftCsv.h"

using namespace hm::shifts;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}

// The records of a text on one line: `3: a|b|c` for each, with `/` between them; a line end in a cell as `\n`.
std::string Read(const std::string& text) {
  const auto records = csv::Read(text);
  if (!records.ok())
    return std::string(absl::StatusCodeToString(records.status().code())) + ": " +
        std::string(records.status().message());
  std::string said;
  for (const csv::Record& record : *records) {
    said += (said.empty() ? "" : " / ") + std::to_string(record.line) + ":";
    for (size_t i = 0; i < record.cells.size(); ++i) {
      std::string cell = record.cells[i];
      for (size_t at = cell.find('\n'); at != std::string::npos; at = cell.find('\n', at + 2))
        cell.replace(at, 1, "\\n");
      said += (i == 0 ? " " : "|") + cell;
    }
  }
  return said;
}
} // namespace

int main() {
  same(Read(""), "", "No text has no record");
  same(Read("a,b,c\n1,2,3\n"), "1: a|b|c / 2: 1|2|3", "Records and cells");
  same(Read("a,b,c\n1,2,3"), "1: a|b|c / 2: 1|2|3", "No line end after the last record");
  same(Read("a,b\r\n1,2\r\n"), "1: a|b / 2: 1|2", "CR LF");
  same(Read("a,b\r1,2\r"), "1: a|b / 2: 1|2", "A CR alone");
  same(Read("a,b\n\r\n\r1,2\n"), "1: a|b / 4: 1|2", "Lines of each kind are counted");
  same(
      Read("\xef\xbb\xbf"
           "a,b\n"),
      "1: a|b",
      "A byte order mark is passed over");
  same(Read("a,\xef\xbb\xbf\n"), "1: a|\xef\xbb\xbf", "Only before the first record");
  // Cells.
  same(
      Read("  a , b\t,\tc c  \n"), "1: a|b|c c", "A cell loses the blanks and tabs at its ends and keeps those inside");
  same(Read("a,,c\n"), "1: a||c", "An empty cell between two");
  same(Read("a,b,,,\n"), "1: a|b", "The empty cells at a record's end are dropped");
  same(Read(",,c\n"), "1: ||c", "And those at its start are kept");
  same(Read("a\n,,,\n\n  \n\t,\nb\n"), "1: a / 6: b", "A record without a cell that holds something is left out");
  same(Read("a,b,"), "1: a|b", "A separator at the text's end");
  // Quotes.
  same(Read("\"a,b\",c\n"), "1: a,b|c", "A separator in quotes");
  same(Read("\"say \"\"a\"\"\",b\n"), "1: say \"a\"|b", "Two quotes in a quoted cell are one");
  same(Read("\"\",b\n"), "1: |b", "An empty quoted cell");
  same(Read("\"  a  \",b\n"), "1:   a  |b", "Blanks in quotes stay");
  same(Read("  \"a\"  ,b\n"), "1: a|b", "Blanks around the quotes go");
  same(
      Read("\"one\ntwo\",b\nc\n"), "1: one\\ntwo|b / 3: c", "A line end in quotes, and the line the next record is on");
  same(Read("\"one\r\ntwo\rthree\",b\r\nc\n"), "1: one\\ntwo\\nthree|b / 4: c", "Line ends of each kind in quotes");
  same(Read("a\"b,c\n"), "1: a\"b|c", "A quote inside a cell that began without one is a character");
  same(Read("\"1\",\"2\",\"3\"\n"), "1: 1|2|3", "Every cell in quotes");
  same(Read("\"a\""), "1: a", "A quoted cell at the text's end");
  same(Read("\"a\n\",b\nc\n"), "1: a\\n|b / 3: c", "A line end just before the closing quote");
  same(Read("\"a\r\n\r\nb\",c\n"), "1: a\\n\\nb|c", "Two line ends in a row in quotes");
  same(Read("\"a\n\"\"b\"\"\"\n"), "1: a\\n\"b\"", "A doubled quote after a line end");
  same(Read("\"a\"\"\"\n"), "1: a\"", "A doubled quote just before the closing one");
  same(Read("a,  \n"), "1: a", "Blanks alone after the last separator");
  same(Read("a,b  "), "1: a|b", "Blanks at the text's end");
  same(Read("a,  "), "1: a", "Blanks alone at the text's end");
  same(Read("a\r"), "1: a", "A CR at the text's end");
  same(Read("\"a\r"), "INVALID_ARGUMENT: line 1 has a quote that is not closed", "A CR at the end of a cell left open");
  // What is refused, by the line the record begins on.
  same(Read("a\n\"b,c\nd\n"), "INVALID_ARGUMENT: line 2 has a quote that is not closed", "A quote that is not closed");
  same(
      Read("a\nb\n\"c\" d,e\n"),
      "INVALID_ARGUMENT: line 3 has text between a closing quote and the next cell",
      "Text after a quote");
  same(Read("\"a\"\"\n"), "INVALID_ARGUMENT: line 1 has a quote that is not closed", "A doubled quote closes nothing");
  // A comma parts the cells, and nothing else does.
  same(Read("a;b,c;d\n"), "1: a;b|c;d", "Semicolons");
  same(Read("a \t b\tc\n"), "1: a \t b\tc", "Tabs are blanks at a cell's ends and bytes inside it");

  // What is written.
  same(csv::Cell("plain"), "plain", "A cell as it is");
  same(csv::Cell(""), "", "An empty cell");
  same(csv::Cell("a,b"), "\"a,b\"", "A comma");
  same(csv::Cell("say \"a\""), "\"say \"\"a\"\"\"", "A quote");
  same(csv::Cell("one\ntwo"), "\"one\ntwo\"", "A line end");
  same(csv::Cell("one\rtwo"), "\"one\rtwo\"", "A CR");
  same(csv::Cell(" a"), "\" a\"", "A blank at the start");
  same(csv::Cell("a\t"), "\"a\t\"", "A tab at the end");
  same(csv::Cell("\ta"), "\"\ta\"", "A tab at the start");
  same(csv::Cell("a "), "\"a \"", "A blank at the end");
  same(csv::Cell(" "), "\" \"", "A blank alone");
  same(csv::Cell("a b"), "a b", "A blank inside");
  same(csv::Line({"1", "a,b", "", "say \"a\""}), "1,\"a,b\",,\"say \"\"a\"\"\"\n", "A line");
  same(csv::Line({}), "\n", "A line without a cell");
  // What is written is read back.
  const std::vector<std::string> cells = {" a", "b,c", "say \"d\"", "one\ntwo", "", "e "};
  same(Read(csv::Line(cells) + csv::Line({"next"})), "1:  a|b,c|say \"d\"|one\\ntwo||e  / 3: next", "There and back");

  if (ok)
    std::cout << "shift_csv_test: all passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
