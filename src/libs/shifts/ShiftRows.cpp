#include "hstream/src/libs/shifts/ShiftRows.h"

#include "hstream/src/libs/shifts/ShiftCsv.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
// The three columns that are read, by the names the writer gives them.
enum Column { kJersey, kVideoStart, kVideoEnd, kColumns };
constexpr const char* kColumnNames[kColumns] = {"Jersey #", "Video Seconds", "Video Seconds End"};
constexpr char kTableHeader[] = "side,number,start,end";
constexpr char kNotATime[] = " is not a time: seconds or [[H:]MM:]SS[.mmm]";

absl::Status Refuse(const std::string& what) {
  return absl::InvalidArgumentError(what);
}

// A number as a scoresheet lists one: one or two digits.
bool IsListedNumber(std::string_view text) {
  if (text.empty() || text.size() > 2)
    return false;
  for (const char character : text)
    if (character < '0' || character > '9')
      return false;
  return true;
}
} // namespace

absl::StatusOr<ShiftRowsRead> ReadShiftRows(std::string_view text, const ShiftRowsRequest& request) {
  if (!IsSide(request.side))
    return Refuse("the rows of a file of shift rows are one side's: home or away");
  const auto records = csv::Read(text);
  if (!records.ok())
    return records.status();
  if (records->empty())
    return Refuse("holds no header: a file of shift rows names its columns in its first line");
  const csv::Record& header = (*records)[0];
  const std::string in_header = "line " + std::to_string(header.line);
  size_t column[kColumns];
  for (int known = 0; known < kColumns; ++known) {
    column[known] = std::string::npos;
    for (size_t i = 0; i < header.cells.size(); ++i) {
      if (header.cells[i] != kColumnNames[known])
        continue;
      if (column[known] != std::string::npos)
        return Refuse(in_header + " names the column `" + kColumnNames[known] + "` twice");
      column[known] = i;
    }
    if (column[known] == std::string::npos)
      return Refuse(
          in_header + " names no column `" + kColumnNames[known] + "`: a file of shift rows has the columns " +
          kShiftRowsHeader);
  }

  ShiftRowsRead read;
  // The table's lines by the file's: its header stands on the first, which a row never does.
  std::vector<std::string> lines(header.line + 1);
  lines[1] = kTableHeader;
  const std::vector<RosterPlayer> none;
  const std::vector<RosterPlayer>& players = request.roster ? request.roster->side(request.side) : none;
  for (size_t at = 1; at < records->size(); ++at) {
    const csv::Record& record = (*records)[at];
    const std::string where = "line " + std::to_string(record.line);
    const auto cell = [&](Column known) {
      return column[known] < record.cells.size() ? record.cells[column[known]] : std::string();
    };
    ++read.rows;
    const std::string first = cell(kVideoStart), last = cell(kVideoEnd);
    if (first.empty() && last.empty()) {
      ++read.without_video;
      continue;
    }
    if (first.empty() || last.empty())
      return Refuse(where + " has one of its two video times and not the other");
    const auto start = ParseTime(first), end = ParseTime(last);
    if (!start)
      return Refuse(where + ": the video start" + kNotATime);
    if (!end)
      return Refuse(where + ": the video end" + kNotATime);
    if (*end <= *start)
      return Refuse(where + " ends at or before its start");
    const std::string jersey = cell(kJersey);
    if (!IsListedNumber(jersey))
      return Refuse(where + ": the jersey is not a number of one or two digits");
    // The player a scoresheet lists under that number, where the roster knows one; else whoever wears it.
    std::string worn = jersey;
    const RosterPlayer* known = nullptr;
    for (const RosterPlayer& player : players) {
      if (player.scoresheet != jersey)
        continue;
      if (known)
        return Refuse(
            where + ": the roster knows two players by that number on the scoresheet, " + request.side + ":" +
            known->number + " and " + request.side + ":" + player.number +
            ": `hstream-shifts roster GAME --known-as scoresheet` says which one it is");
      known = &player;
    }
    if (known && known->number != jersey) {
      worn = known->number;
      bool said = false;
      for (const auto& before : read.known_as)
        said = said || before.first == jersey;
      if (!said)
        read.known_as.emplace_back(jersey, worn);
    }
    // Each record lies on a later line than the one before it.
    lines.resize(record.line + 1);
    lines[record.line] = request.side + "," + worn + "," + FormatTime(*start) + "," + FormatTime(*end);
    ++read.kept;
  }
  for (size_t line = 1; line < lines.size(); ++line)
    read.table += lines[line] + "\n";
  return read;
}

absl::StatusOr<ImportedShiftRows> ImportShiftRows(const ImportRequest& request, const ShiftRowsRequest& rows) {
  if (request.clock != "archive")
    return Refuse("the video seconds of shift rows are positions in an archive: the import names the archive");
  if (request.text.size() > kMaximumImportBytes)
    return Refuse("is larger than a file of shifts (" + std::to_string(kMaximumImportBytes) + " bytes at most)");
  auto read = ReadShiftRows(request.text, rows);
  if (!read.ok())
    return read.status();
  if (read->kept == 0)
    return Refuse(
        "holds no row with its two video times: of its " + std::to_string(read->rows) +
        (read->rows == 1 ? " row" : " rows") + " none has a place in an archive");
  // The rest is the import of a table: the clock, the players in a list's order, a list's limits and rules.
  ImportRequest table = request;
  table.format = "table";
  table.text = read->table;
  if (table.bounds.empty())
    table.bounds = "clip";
  auto list = ImportShifts(table);
  if (!list.ok())
    return list.status();
  ImportedShiftRows imported;
  imported.list = std::move(*list);
  // The list is of the file that was given, and says so: its format and the hash of its bytes.
  imported.list.source.format = "rows";
  imported.list.source.sha256 = json::Sha256Hex(request.text);
  if (const absl::Status rules = ValidateShiftList(imported.list); !rules.ok())
    return rules;
  imported.read = std::move(*read);
  return imported;
}

} // namespace hm::shifts
