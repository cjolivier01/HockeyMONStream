#include "hstream/src/libs/shifts/ShiftSheet.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "hstream/src/libs/shifts/ShiftCsv.h"
#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
using grammar::Digit;

constexpr int64_t kSecond = 1000; // in milliseconds
constexpr int64_t kMaximumRevision = int64_t{1} << 40;
// What the hash of a sheet's rows begins with, so that it is the hash of nothing else.
constexpr char kRowsHashed[] = "hstream-shift-sheet-rows-v1\n";
// How often the statements are put right before the sheet is given up: each round ends one thing the rules
// of EffectiveShifts do to a statement. Rows over shifts of one player that overlap in a pile can need more
// rounds than these, and such a sheet is given up: shift_sheet_test holds one that needs nine.
constexpr int kMaximumRounds = 8;
constexpr size_t kMaximumNotes = 16;
// A list as it was written holds no more shifts than a sheet may have rows. What a game's corrections leave
// standing of it has no such bound, since one cut through shifts of one player that overlap can leave a piece
// more of each: PrintSheet counts the rows it writes.
static_assert(kMaximumSheetRows >= 2 * kMaximumPlayersASide * kMaximumShiftsAPlayer);
constexpr char kWriteAgain[] = ": write the sheet again with `hstream-shifts sheet`";
constexpr char kSaveAs[] = ": save the sheet as comma-separated values in UTF-8";

// The columns a sheet is read back by. It is written with four more, which are for a person to read.
enum Column { kId, kSide, kNumber, kStart, kEnd, kColumns };
constexpr const char* kColumnNames[kColumns] = {"id", "side", "number", "start", "end"};
constexpr char kHeader[] = "id,side,number,start,end,at,shift,period,state\n";

// What the first line gives after the format's name, each as NAME=VALUE.
enum Given { kList, kListHash, kCorrections, kArchive, kStartMs, kLengthMs, kRows, kGivens };
constexpr const char* kGivenNames[kGivens] =
    {"list", "list_sha256", "corrections", "archive", "start_ms", "length_ms", "rows"};

absl::Status Refuse(const std::string& what) {
  return absl::InvalidArgumentError(what);
}
std::string At(size_t line, Column column) {
  return "line " + std::to_string(line) + ", column " + kColumnNames[column] + ": ";
}

bool AllDigits(std::string_view text) {
  for (const char character : text)
    if (!Digit(character))
      return false;
  return !text.empty();
}
// The number digits write; below zero for what is none or has more than `maximum_digits`.
int64_t Whole(std::string_view text, size_t maximum_digits) {
  if (!AllDigits(text) || text.size() > maximum_digits)
    return -1;
  int64_t value = 0;
  for (const char digit : text)
    value = value * 10 + (digit - '0');
  return value;
}
// A cell without the fraction of zeros a spreadsheet may give a whole number: `7.0` is `7`. A fraction that
// holds another digit stays, and makes the cell no whole number.
std::string_view WithoutZeroFraction(std::string_view text) {
  const size_t point = text.find('.');
  if (point == std::string_view::npos || point + 1 >= text.size())
    return text;
  for (const char digit : text.substr(point + 1))
    if (digit != '0')
      return text;
  return text.substr(0, point);
}

// A position as a cell holds one, in whole seconds: seconds, M:SS or H:MM:SS, each with a fraction only of
// zeros; or a time of day on a twelve-hour clock, H:MM:SS AM or H:MM PM, which is what a spreadsheet writes
// where it took what was typed for one. `without_seconds` says that the cell shows hours and minutes and no
// seconds: H:MM:00, or a time of day that has none.
struct CellTime {
  int64_t seconds = 0;
  bool without_seconds = false;
};
std::optional<CellTime> CellSeconds(std::string_view cell) {
  // The mark of a twelve-hour clock, after the time and at most one blank.
  int half = -1;
  if (cell.size() > 2 && (cell.back() == 'M' || cell.back() == 'm')) {
    const char mark = cell[cell.size() - 2];
    half = mark == 'A' || mark == 'a' ? 0 : mark == 'P' || mark == 'p' ? 1 : -1;
    if (half < 0)
      return std::nullopt;
    cell.remove_suffix(2);
    if (cell.back() == ' ')
      cell.remove_suffix(1);
  }
  cell = WithoutZeroFraction(cell);
  const auto colons = std::count(cell.begin(), cell.end(), ':');
  auto time = ParseTime(half < 0 || colons == 2 ? cell : std::string(cell) + ":00");
  if (!time || *time % kSecond != 0)
    return std::nullopt;
  CellTime read;
  read.seconds = *time / kSecond;
  read.without_seconds = (half >= 0 && colons == 1) || (colons == 2 && read.seconds % 60 == 0);
  if (half >= 0) {
    // Twelve o'clock is the hour before one: 12:05 AM is five minutes, 12:05 PM twelve hours and five.
    const int64_t hour = read.seconds / 3600;
    if (colons < 1 || hour < 1 || hour > 12)
      return std::nullopt;
    read.seconds += (hour == 12 ? -12 : 0) * 3600 + half * 12 * 3600;
  }
  return read;
}
// A player's number as a cell holds one: one or two digits, with a fraction of zeros or without, or u1 to
// u9 in either case. Empty for anything else.
std::string CellNumber(std::string_view cell) {
  if (cell.size() == 2 && (cell[0] == 'u' || cell[0] == 'U') && cell[1] >= '1' && cell[1] <= '9')
    return std::string("u") + cell[1];
  const std::string_view digits = WithoutZeroFraction(cell);
  return AllDigits(digits) && digits.size() <= 2 ? std::string(digits) : std::string();
}
// Whether a cell shows a number: the same text, or the number without the zero it begins with, which is how
// a spreadsheet shows `07`. A cell with a zero before it shows no number that has none: nothing adds one.
bool ShowsNumber(const std::string& cell, const std::string& number) {
  return cell == number || (number[0] == '0' && cell == number.substr(1));
}

// A number of seconds as a sentence has it.
std::string Seconds(int64_t seconds) {
  return std::to_string(seconds) + (seconds == 1 ? " second" : " seconds");
}

// H:MM:SS of a position in whole seconds, as a player shows it.
std::string OnAClock(int64_t seconds) {
  const auto two = [](int64_t value) { return std::to_string(100 + value).substr(1); };
  return std::to_string(seconds / 3600) + ":" + two(seconds / 60 % 60) + ":" + two(seconds % 60);
}

absl::Status CheckSource(const SheetSource& source) {
  if (!grammar::IsIdentifier(source.list_name, 255))
    return Refuse("a sheet is of a list, by the list's name");
  if (!grammar::IsHash(source.list_sha256))
    return Refuse("a sheet states its list's SHA-256 as 64 hexadecimal digits");
  if (source.corrections_revision < 0 || source.corrections_revision > kMaximumRevision)
    return Refuse("a sheet states the revision of the game's corrections");
  if (!grammar::IsFileName(source.archive_name))
    return Refuse("a sheet names its archive by the archive's file name, in UTF-8");
  if (source.archive_start_ms < 0 || source.archive_start_ms > kMaximumTimeMs)
    return Refuse("a sheet's archive begins within a day of game time");
  if (source.archive_length_ms < 1 || source.archive_length_ms > kMaximumTimeMs)
    return Refuse("a sheet's archive has a length, of a day at most");
  return absl::OkStatus();
}

// The last whole second a position in the archive can be: the one that holds its end.
int64_t LastSecond(const SheetSource& source) {
  return (source.archive_length_ms + kSecond - 1) / kSecond;
}

// A shift that stands, as a sheet has it.
struct Written {
  PlayerKey player;
  int64_t start_ms = 0, end_ms = 0; // the list's own
  int number = 0; // among the player's shifts
  ShiftState state = ShiftState::kDetected;
  // Whether it has a row: some of it lies in the archive. What its two cells then show: the second its start
  // lies in and the second that holds its end, neither outside the archive.
  bool shown = false;
  int64_t start_s = 0, end_s = 0;
};
std::vector<Written> WrittenRows(const SheetSource& source, const EffectiveList& effective) {
  const int64_t origin = source.archive_start_ms, end = origin + source.archive_length_ms;
  std::vector<Written> rows;
  for (const EffectivePlayer& player : effective.players)
    for (const EffectiveShift& shift : player.shifts) {
      if (shift.state == ShiftState::kDropped)
        continue;
      Written row;
      row.player = {player.side, player.number};
      row.start_ms = shift.start_ms;
      row.end_ms = shift.end_ms;
      row.number = shift.number;
      row.state = shift.state;
      row.shown = shift.end_ms > origin && shift.start_ms < end;
      if (row.shown) {
        row.start_s = shift.start_ms <= origin ? 0 : (shift.start_ms - origin) / kSecond;
        row.end_s = std::min(LastSecond(source), (shift.end_ms - origin + kSecond - 1) / kSecond);
      }
      rows.push_back(std::move(row));
    }
  return rows;
}

// The five cells of a row that are read back.
std::vector<std::string> Cells(int64_t id, const Written& row) {
  return {
      std::to_string(id), row.player.side, row.player.number, std::to_string(row.start_s), std::to_string(row.end_s)};
}

// The hash of the rows a sheet is written with, and of where its archive begins and ends: what a sheet that
// comes back is held to, so that a row is compared with the row that was written and with nothing else.
std::string RowsHash(const SheetSource& source, const std::vector<Written>& rows) {
  std::string text = kRowsHashed;
  text += "start_ms=" + std::to_string(source.archive_start_ms) + "\n";
  text += "length_ms=" + std::to_string(source.archive_length_ms) + "\n";
  int64_t id = 0;
  for (const Written& row : rows)
    if (row.shown)
      text += csv::Line(Cells(++id, row));
  return json::Sha256Hex(text);
}

// The period a span begins in, as `list` says it: the first it overlaps; 0 where the list has none for it.
int64_t PeriodOf(const ShiftList& list, int64_t start_ms, int64_t end_ms) {
  for (const Period& period : list.periods)
    if (period.start_ms < end_ms && period.end_ms > start_ms)
      return period.number;
  return 0;
}

bool LineEnd(char character) {
  return character == '\n' || character == '\r';
}

constexpr std::string_view kMark = "\xef\xbb\xbf"; // a byte order mark, in UTF-8

// Whether a line holds no cell. The reader of the cells is asked, which leaves a record that holds none out, so
// that the look at a sheet's first line and that reader begin on one line. A spreadsheet saves a row that holds
// nothing as its separators alone, and a file that is no sheet may be separated by semicolons or tabs: each of
// the two is taken for a comma here, so that such a file is said to be what it is behind such a row too. A line of
// semicolons before a sheet separated by commas is passed over here and is a cell to the reader, which then says
// that the file is no sheet. The mark's bytes are a cell anywhere but where the text begins, and the reader
// would pass them over at the beginning of what it is given.
bool HoldsNoCell(std::string_view line) {
  if (line.substr(0, kMark.size()) == kMark)
    return false;
  std::string commas(line);
  for (char& character : commas)
    if (character == ';' || character == '\t')
      character = ',';
  const auto records = csv::Read(commas);
  return records.ok() && records->empty();
}

// What a file is whose first line does not hold the format's name as a sheet's does, where that can be told; OK
// for one whose first line holds it as a cell between commas. The first line is the first that holds a cell: a
// row put before it that holds nothing is passed over, as the reader of the cells passes it over. The name is
// written into the line's first cell, which stands in the column `id`, and a spreadsheet moves the cells of a
// column together: so it is looked for in every place of the line, and the line may begin with the cells of
// other columns.
absl::Status CheckFirstLine(std::string_view text) {
  if (text.substr(0, 2) == "\xff\xfe" || text.substr(0, 2) == "\xfe\xff" || text.find('\0') != std::string_view::npos)
    return Refuse(std::string("is not UTF-8 text, and UTF-16 by its look") + kSaveAs);
  if (text.substr(0, kMark.size()) == kMark)
    text.remove_prefix(kMark.size());
  std::string_view line = text.substr(0, std::min(text.find_first_of("\r\n"), text.size()));
  while (line.size() < text.size() && HoldsNoCell(line)) {
    // Past the line and the character that ends it. Behind a CR the LF of one line end is left, which ends a
    // line of nothing that the next turn passes over.
    text.remove_prefix(line.size() + 1);
    line = text.substr(0, std::min(text.find_first_of("\r\n"), text.size()));
  }
  const std::string_view format = kSheetFormat;
  bool named = false, semicolons = false, tabs = false;
  for (size_t at = line.find(format); at != std::string_view::npos; at = line.find(format, at + 1)) {
    named = true;
    // What stands before the name and after it, past the two quotes of a cell in quotes: what separates the
    // cells, or an end of the line, which is said as a line end here.
    const bool quoted = at > 0 && line[at - 1] == '"';
    const size_t begin = quoted ? at - 1 : at;
    size_t end = at + format.size();
    if (quoted && line.substr(end, 1) == "\"")
      ++end;
    const char before = begin > 0 ? line[begin - 1] : '\n', after = end < line.size() ? line[end] : '\n';
    const auto a_cell_between = [&](char separator) {
      return (before == separator || LineEnd(before)) && (after == separator || LineEnd(after));
    };
    if (a_cell_between(','))
      return absl::OkStatus();
    semicolons = semicolons || a_cell_between(';');
    tabs = tabs || a_cell_between('\t');
  }
  if (semicolons)
    return Refuse("is separated by semicolons: save the sheet as comma-separated values");
  if (tabs)
    return Refuse("is separated by tabs: save the sheet as comma-separated values");
  if (!named)
    return Refuse(std::string("is no sheet of shifts: no cell of its first line is ") + kSheetFormat);
  return Refuse(
      std::string("is no sheet of shifts this build reads: a cell of its first line is more than ") + kSheetFormat +
      ", or its cells are not separated by commas");
}

// What the first line says.
absl::Status ReadFirstLine(const csv::Record& record, Sheet* sheet) {
  const std::string where = "line " + std::to_string(record.line);
  // The cell that is the format's name, wherever its column stands. A cell in quotes can hold the name and
  // more, which the look at the line's text does not see.
  size_t format = 0;
  while (format < record.cells.size() && record.cells[format] != kSheetFormat)
    ++format;
  if (format == record.cells.size())
    return Refuse(std::string("is no sheet of shifts: no cell of its first line is ") + kSheetFormat);
  std::optional<std::string> given[kGivens];
  for (size_t i = 0; i < record.cells.size(); ++i) {
    const std::string& cell = record.cells[i];
    if (i == format || cell.empty())
      continue;
    const size_t equals = cell.find('=');
    if (equals == std::string::npos)
      return Refuse(
          where + ", cell " + std::to_string(i + 1) + " is not NAME=VALUE, as the cells of a sheet's first line are");
    // A name this build does not know is one a later build added and an earlier one may pass over.
    for (int known = 0; known < kGivens; ++known) {
      if (cell.compare(0, equals, kGivenNames[known]) != 0)
        continue;
      if (given[known])
        return Refuse(where + " gives " + kGivenNames[known] + " twice");
      given[known] = cell.substr(equals + 1);
    }
  }
  for (int known = 0; known < kGivens; ++known)
    if (!given[known])
      return Refuse(
          where + " gives no " + kGivenNames[known] + ": it is not the first line `hstream-shifts sheet` wrote");
  SheetSource& source = sheet->source;
  source.list_name = *given[kList];
  source.list_sha256 = *given[kListHash];
  source.corrections_revision = Whole(*given[kCorrections], 13);
  source.archive_name = *given[kArchive];
  source.archive_start_ms = Whole(*given[kStartMs], 9);
  source.archive_length_ms = Whole(*given[kLengthMs], 9);
  sheet->rows_sha256 = *given[kRows];
  if (const absl::Status valid = CheckSource(source); !valid.ok())
    return Refuse(where + " is not the first line `hstream-shifts sheet` wrote: " + std::string(valid.message()));
  if (!grammar::IsHash(sheet->rows_sha256))
    return Refuse(where + " is not the first line `hstream-shifts sheet` wrote: rows= is no SHA-256");
  return absl::OkStatus();
}

Statement Say(StatementKind kind, const PlayerKey& player, const Span& span, const std::string& created_utc) {
  Statement statement;
  statement.kind = kind;
  statement.side = player.side;
  statement.number = player.number;
  statement.start_ms = span.start_ms;
  statement.end_ms = span.end_ms;
  statement.created_utc = created_utc;
  return statement;
}

// A set of game time without the time of another.
std::vector<Span> Without(std::vector<Span> set, const std::vector<Span>& other) {
  for (const Span& span : other)
    RemoveSpan(&set, span.start_ms, span.end_ms);
  return set;
}
// Statements in the order they are appended: by where they begin, then home before away and by number.
void InOrder(std::vector<Statement>* statements) {
  std::stable_sort(statements->begin(), statements->end(), [](const Statement& left, const Statement& right) {
    return std::tuple{left.start_ms, left.end_ms, left.side == "away", left.number} <
        std::tuple{right.start_ms, right.end_ms, right.side == "away", right.number};
  });
}

// A row of the sheet as it is held against the game.
struct Target {
  size_t line = 0;
  PlayerKey player;
  int64_t start_ms = 0, end_ms = 0;
  // Whether it is a row as it was written: the same player and the same two cells.
  bool as_written = false;
};

// What the rows say of one player, beside what the list says of him.
struct PlayerTime {
  std::vector<const Written*> shifts; // his shifts that stand, as the sheet was written with them
  std::vector<Span> wanted; // the time the rows give him, with the time of his shifts that have no row
  std::vector<const Target*> rows;
};
using PlayerName = std::pair<bool, std::string>; // away, number
PlayerName NameOf(const PlayerKey& player) {
  return {player.side == "away", player.number};
}
} // namespace

absl::StatusOr<PrintedSheet> PrintSheet(
    const SheetSource& source,
    const ShiftList& list,
    const EffectiveList& effective) {
  if (const absl::Status valid = CheckSource(source); !valid.ok())
    return valid;
  const std::vector<Written> rows = WrittenRows(source, effective);
  PrintedSheet printed;
  std::string body;
  std::set<PlayerName> players;
  int64_t id = 0;
  for (const Written& row : rows) {
    if (!row.shown) {
      ++printed.outside;
      continue;
    }
    std::vector<std::string> cells = Cells(++id, row);
    cells.push_back(OnAClock(row.start_s));
    cells.push_back(std::to_string(row.number));
    const int64_t period = PeriodOf(list, row.start_ms, row.end_ms);
    cells.push_back(period > 0 ? std::to_string(period) : std::string());
    cells.push_back(ShiftStateName(row.state));
    body += csv::Line(cells);
    players.insert(NameOf(row.player));
  }
  printed.rows = static_cast<size_t>(id);
  printed.players = players.size();
  // A sheet that is written is one that is read back: it has no more rows and no more bytes than ParseSheet
  // takes.
  if (printed.rows > kMaximumSheetRows)
    return absl::FailedPreconditionError(
        "the list has " + std::to_string(printed.rows) + " shifts that stand in the archive, and a sheet holds " +
        std::to_string(kMaximumSheetRows) + " rows at most");
  printed.text = csv::Line(
                     {kSheetFormat,
                      "list=" + source.list_name,
                      "list_sha256=" + source.list_sha256,
                      "corrections=" + std::to_string(source.corrections_revision),
                      "archive=" + source.archive_name,
                      "start_ms=" + std::to_string(source.archive_start_ms),
                      "length_ms=" + std::to_string(source.archive_length_ms),
                      "rows=" + RowsHash(source, rows)}) +
      kHeader + body;
  if (printed.text.size() > kMaximumSheetBytes)
    return absl::FailedPreconditionError(
        "the list's sheet would be " + std::to_string(printed.text.size()) + " bytes, and a sheet holds " +
        std::to_string(kMaximumSheetBytes) + " at most");
  return printed;
}

absl::StatusOr<Sheet> ParseSheet(std::string_view text) {
  if (text.size() > kMaximumSheetBytes)
    return Refuse("is larger than a sheet of shifts (" + std::to_string(kMaximumSheetBytes) + " bytes at most)");
  if (const absl::Status first = CheckFirstLine(text); !first.ok())
    return first;
  const auto records = csv::Read(text);
  if (!records.ok())
    return records.status();
  Sheet sheet;
  if (const absl::Status read = ReadFirstLine((*records)[0], &sheet); !read.ok())
    return read;
  if (records->size() < 2)
    return Refuse("holds no line that names its columns: a sheet's second line does");

  // Where each column stands. A column of another name is the person's own, or one of the four a sheet is
  // written with for reading: neither is read.
  const csv::Record& header = (*records)[1];
  size_t column[kColumns];
  std::fill(column, column + kColumns, std::string::npos);
  for (size_t i = 0; i < header.cells.size(); ++i) {
    std::string name = header.cells[i];
    for (char& character : name)
      if (character >= 'A' && character <= 'Z')
        character = static_cast<char>(character - 'A' + 'a');
    for (int known = 0; known < kColumns; ++known) {
      if (name != kColumnNames[known])
        continue;
      if (column[known] != std::string::npos)
        return Refuse("line " + std::to_string(header.line) + " names the column " + kColumnNames[known] + " twice");
      column[known] = i;
    }
  }
  for (int known = 0; known < kColumns; ++known)
    if (column[known] == std::string::npos)
      return Refuse(
          "line " + std::to_string(header.line) + " names no column " + kColumnNames[known] +
          ": a sheet's second line names id, side, number, start and end");

  for (size_t at = 2; at < records->size(); ++at) {
    const csv::Record& record = (*records)[at];
    const auto cell = [&](Column known) {
      return column[known] < record.cells.size() ? record.cells[column[known]] : std::string();
    };
    // A row whose five cells are empty is no shift's: what else it holds is the person's own.
    bool empty = true;
    for (int known = 0; known < kColumns; ++known)
      empty = empty && cell(static_cast<Column>(known)).empty();
    if (empty)
      continue;
    if (sheet.rows.size() >= kMaximumSheetRows)
      return Refuse("holds more rows than a sheet may (" + std::to_string(kMaximumSheetRows) + ")");
    SheetRow row;
    row.line = record.line;
    if (const std::string id = cell(kId); !id.empty()) {
      const int64_t number = Whole(WithoutZeroFraction(id), 9);
      if (number < 1)
        return Refuse(
            At(row.line, kId) + "is not the number a row of the sheet was written with; a row that was added has none");
      row.id = number;
    }
    row.side = cell(kSide);
    for (char& character : row.side)
      if (character >= 'A' && character <= 'Z')
        character = static_cast<char>(character - 'A' + 'a');
    if (!IsSide(row.side))
      return Refuse(At(row.line, kSide) + "is not home or away");
    row.number = CellNumber(cell(kNumber));
    if (row.number.empty())
      return Refuse(At(row.line, kNumber) + "is not a player's number: one or two digits, or u1 to u9");
    const auto start = CellSeconds(cell(kStart)), end = CellSeconds(cell(kEnd));
    constexpr char kNoTime[] =
        "is not a time in whole seconds: seconds, M:SS or H:MM:SS, such as 754, 12:34 or 0:12:34";
    if (!start)
      return Refuse(At(row.line, kStart) + kNoTime);
    if (!end)
      return Refuse(At(row.line, kEnd) + kNoTime);
    row.start_s = start->seconds;
    row.end_s = end->seconds;
    row.start_without_seconds = start->without_seconds;
    row.end_without_seconds = end->without_seconds;
    sheet.rows.push_back(std::move(row));
  }
  return sheet;
}

absl::StatusOr<SheetPlan> PlanSheet(
    const Sheet& sheet,
    const SheetGame& game,
    const ShiftList& list,
    const Corrections& corrections,
    const CorrectionSettings& settings,
    const Roster* roster,
    const std::string& created_utc) {
  const SheetSource& source = sheet.source;
  // The sheet is held to the list and the corrections it was written for: against others, every shift a
  // new detection moved and every word said since would come back as a correction.
  if (source.list_name != game.list_name)
    return absl::FailedPreconditionError(
        "the sheet was written for the list " + source.list_name + ", and the list to correct is " + game.list_name);
  if (source.list_sha256 != game.list_sha256)
    return absl::FailedPreconditionError(
        "the list " + game.list_name + " changed since the sheet was written" + kWriteAgain);
  if (source.corrections_revision != game.corrections_revision)
    return absl::FailedPreconditionError(
        "the game's corrections changed since the sheet was written, from revision " +
        std::to_string(source.corrections_revision) + " to " + std::to_string(game.corrections_revision) + kWriteAgain);
  const EffectiveList effective = EffectiveShifts(list, corrections, settings);
  const std::vector<Written> written = WrittenRows(source, effective);
  if (RowsHash(source, written) != sheet.rows_sha256)
    return absl::FailedPreconditionError(
        std::string("the sheet's rows are not the rows this build writes for the list and the corrections as they "
                    "stand") +
        kWriteAgain);

  // The numbers the game knows on each side: the roster's, and those of the players the list holds.
  std::set<std::string> known[2];
  for (const EffectivePlayer& player : effective.players)
    known[player.side == "away"].insert(player.number);
  if (roster)
    for (const char* side : {"home", "away"})
      for (const RosterPlayer& player : roster->side(side))
        known[std::string(side) == "away"].insert(player.number);
  // The number a cell names on a side: the one the game knows by that text, else the one it knows that is
  // the cell's number with a zero before it, which a spreadsheet does not show. Empty for a cell no number
  // of the side is.
  const auto resolve = [&](const SheetRow& row) {
    const std::set<std::string>& numbers = known[row.side == "away"];
    if (numbers.count(row.number) != 0)
      return row.number;
    for (const std::string& number : numbers)
      if (ShowsNumber(row.number, number))
        return number;
    return std::string();
  };
  const int64_t origin = source.archive_start_ms, last = LastSecond(source);
  constexpr char kNoNumber[] = "is a number neither the game's roster nor the list has on that side";
  const std::string past_end = "lies past the archive's end, which is at " + std::to_string(last) + " seconds";

  // The rows that were written, by the number each was written with.
  std::vector<const Written*> by_id;
  for (const Written& row : written)
    if (row.shown)
      by_id.push_back(&row);
  std::vector<size_t> claimed(by_id.size(), 0); // the line that has the row; 0 for none

  SheetPlan plan;
  plan.rows = sheet.rows.size();
  size_t doubtful = 0, two_players = 0;
  std::vector<Target> targets(sheet.rows.size());
  // The rows that say which row they are, first: what is left then is what a row without a number can be.
  for (int pass = 0; pass < 2; ++pass)
    for (size_t i = 0; i < sheet.rows.size(); ++i) {
      const SheetRow& row = sheet.rows[i];
      if (row.id.has_value() != (pass == 0))
        continue;
      Target& target = targets[i];
      target.line = row.line;
      if (row.start_s > last)
        return Refuse(At(row.line, kStart) + past_end);
      if (row.end_s > last)
        return Refuse(At(row.line, kEnd) + past_end);
      const Written* from = nullptr;
      if (row.id) {
        if (static_cast<size_t>(*row.id) > by_id.size())
          return Refuse(
              At(row.line, kId) + "is no row the sheet was written with: it was written with " +
              std::to_string(by_id.size()) + "; a row that was added has none");
        const size_t at = static_cast<size_t>(*row.id) - 1;
        if (claimed[at] != 0)
          return Refuse(
              At(row.line, kId) + "is the row that line " + std::to_string(claimed[at]) +
              " is already: a row that was added has none");
        claimed[at] = row.line;
        from = by_id[at];
      } else {
        // A row without a number that shows what a row was written with is that row.
        for (size_t at = 0; at < by_id.size() && !from; ++at)
          if (claimed[at] == 0 && by_id[at]->player.side == row.side &&
              ShowsNumber(row.number, by_id[at]->player.number) && by_id[at]->start_s == row.start_s &&
              by_id[at]->end_s == row.end_s) {
            claimed[at] = row.line;
            from = by_id[at];
          }
      }
      // Whose it is: the player it was written for where the two cells still show him, else whom they name.
      const bool same_player = from && from->player.side == row.side && ShowsNumber(row.number, from->player.number);
      target.player = {row.side, same_player ? from->player.number : resolve(row)};
      if (target.player.number.empty())
        return Refuse(At(row.line, kNumber) + kNoNumber);
      // A spreadsheet shows 07 as 7. On a side that has a 7 as well the cell cannot say which of the two it
      // means: the row stays the player's it was written for, which is the untouched cell, and that is said.
      if (same_player && row.number != from->player.number && known[row.side == "away"].count(row.number) != 0 &&
          ++two_players <= kMaximumNotes)
        plan.notes.push_back(
            At(row.line, kNumber) + "shows " + row.number + ", which is how a spreadsheet shows the " +
            from->player.number + " the row was written with, and is the number of " + row.side + ":" + row.number +
            " too: the row stays a shift of " + row.side + ":" + from->player.number +
            ". `correct --give` gives one to " + row.side + ":" + row.number);
      // A cell that still shows what was written stands for the list's own time; any other for its second.
      const bool same_start = from && from->start_s == row.start_s, same_end = from && from->end_s == row.end_s;
      target.start_ms = same_start ? from->start_ms : origin + row.start_s * kSecond;
      target.end_ms = same_end ? from->end_ms : origin + row.end_s * kSecond;
      if (target.end_ms <= target.start_ms)
        return Refuse("line " + std::to_string(row.line) + " ends at or before its start");
      if (target.end_ms > kMaximumTimeMs)
        return Refuse(At(row.line, kEnd) + "lies past the day a game's time is held to");
      target.as_written = same_player && same_start && same_end;
      // A changed time that shows hours and minutes and no seconds may be minutes and seconds that a
      // spreadsheet took for a time of day: it is read as it stands, and said.
      for (const auto& [changed, column, seconds] :
           {std::tuple{!same_start && row.start_without_seconds, kStart, row.start_s},
            std::tuple{!same_end && row.end_without_seconds, kEnd, row.end_s}})
        if (changed && ++doubtful <= kMaximumNotes)
          plan.notes.push_back(
              At(row.line, column) + "shows hours and minutes without seconds and is read as " + Seconds(seconds) +
              ". A spreadsheet writes minutes and seconds that way where it takes them for a time of day: if that "
              "is what was typed, the time is " +
              Seconds(seconds / 60));
      if (!from)
        ++plan.added;
      else if (!same_player)
        ++plan.given;
      else if (!target.as_written)
        ++plan.moved;
      else
        ++plan.unchanged;
    }
  for (const size_t line : claimed)
    plan.removed += line == 0;

  // Each player's shifts as the sheet was written with them, and the time the rows give him. A shift without
  // a row, which lies outside the archive, stays his.
  std::map<PlayerName, PlayerTime> times;
  std::vector<PlayerKey> order;
  const auto of = [&](const PlayerKey& player) -> PlayerTime& {
    const auto [place, is_new] = times.try_emplace(NameOf(player));
    if (is_new)
      order.push_back(player);
    return place->second;
  };
  for (const Written& row : written) {
    PlayerTime& time = of(row.player);
    time.shifts.push_back(&row);
    if (!row.shown)
      AddSpan(&time.wanted, row.start_ms, row.end_ms);
  }
  for (const Target& target : targets) {
    PlayerTime& time = of(target.player);
    time.rows.push_back(&target);
    AddSpan(&time.wanted, target.start_ms, target.end_ms);
  }

  // What the rows take from a player comes before what they give one: an `on` joins whatever it touches, and
  // would join a shift that an `off` after it then takes whole. A shift none of whose time he keeps is not
  // his; of a shift he keeps part of, the time he loses is cut.
  std::vector<Statement> offs;
  for (const PlayerKey& player : order) {
    const PlayerTime& time = times.at(NameOf(player));
    std::vector<Span> cut;
    for (const Written* shift : time.shifts) {
      const std::vector<Span> gone = Without({{shift->start_ms, shift->end_ms}}, time.wanted);
      if (gone.size() == 1 && gone[0].start_ms == shift->start_ms && gone[0].end_ms == shift->end_ms)
        offs.push_back(Say(StatementKind::kOffShift, player, gone[0], created_utc));
      else
        for (const Span& span : gone)
          AddSpan(&cut, span.start_ms, span.end_ms);
    }
    for (const Span& span : cut)
      offs.push_back(Say(StatementKind::kOffSpan, player, span, created_utc));
  }
  InOrder(&offs);
  plan.statements = std::move(offs);

  // Then the statements are held to what they are for: applied to the list, each player has to have the time
  // his rows give him. What he lacks is said, which is the time the rows give him first of all, and what the
  // rules make of a statement beyond the rows is cut, until he has it or the rounds are used up.
  for (int round = 0;; ++round) {
    Corrections with = corrections;
    with.statements.insert(with.statements.end(), plan.statements.begin(), plan.statements.end());
    const EffectiveList shown = EffectiveShifts(list, with, settings);
    std::vector<Statement> cuts, ons;
    for (const PlayerKey& player : order) {
      const PlayerTime& time = times.at(NameOf(player));
      std::vector<Span> stands;
      if (const EffectivePlayer* after = FindPlayer(shown, player))
        for (const EffectiveShift& shift : after->shifts)
          if (shift.state != ShiftState::kDropped)
            AddSpan(&stands, shift.start_ms, shift.end_ms);
      for (const Span& span : Without(stands, time.wanted))
        cuts.push_back(Say(StatementKind::kOffSpan, player, span, created_utc));
      for (const Span& span : Without(time.wanted, stands))
        ons.push_back(Say(StatementKind::kOn, player, span, created_utc));
    }
    if (cuts.empty() && ons.empty())
      break;
    if (round >= kMaximumRounds)
      return absl::InternalError("the sheet's rows cannot be said as corrections that make the list show them");
    InOrder(&cuts);
    InOrder(&ons);
    plan.statements.insert(plan.statements.end(), cuts.begin(), cuts.end());
    plan.statements.insert(plan.statements.end(), ons.begin(), ons.end());
  }
  if (corrections.statements.size() + plan.statements.size() > kMaximumStatements)
    return absl::FailedPreconditionError(
        "the sheet asks for " + std::to_string(plan.statements.size()) +
        " statements, and the game's corrections hold " + std::to_string(corrections.statements.size()) + " of the " +
        std::to_string(kMaximumStatements) + " a game may have");

  for (const Statement& statement : plan.statements) {
    bool named = false;
    for (const PlayerKey& player : plan.players)
      named = named || (player.side == statement.side && player.number == statement.number);
    if (!named)
      plan.players.push_back({statement.side, statement.number});
  }
  if (two_players > kMaximumNotes)
    plan.notes.push_back(
        "and " + std::to_string(two_players - kMaximumNotes) + " more numbers that two players of a side show as");
  if (doubtful > kMaximumNotes)
    plan.notes.push_back(
        "and " + std::to_string(doubtful - kMaximumNotes) + " more times that show hours and minutes without seconds");
  // Rows of one player that overlap or touch are one shift once they are his: said, since the list then has
  // one row where the sheet has two.
  size_t joined = 0;
  for (const PlayerKey& player : order) {
    std::vector<const Target*> rows = times.at(NameOf(player)).rows;
    std::stable_sort(rows.begin(), rows.end(), [](const Target* left, const Target* right) {
      return std::tuple{left->start_ms, left->end_ms} < std::tuple{right->start_ms, right->end_ms};
    });
    // Each row against the row before it that reaches furthest.
    const Target* reach = nullptr;
    for (const Target* row : rows) {
      if (reach && row->start_ms <= reach->end_ms && !(row->as_written && reach->as_written) &&
          ++joined <= kMaximumNotes)
        plan.notes.push_back(
            "lines " + std::to_string(std::min(reach->line, row->line)) + " and " +
            std::to_string(std::max(reach->line, row->line)) +
            " overlap or touch: the list shows them as one shift of " + player.side + ":" + player.number);
      if (!reach || row->end_ms > reach->end_ms)
        reach = row;
    }
  }
  if (joined > kMaximumNotes)
    plan.notes.push_back("and " + std::to_string(joined - kMaximumNotes) + " more pairs of rows that overlap or touch");
  return plan;
}

} // namespace hm::shifts
