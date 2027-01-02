// A sheet of a game's shifts: what is written, what is read back of a sheet as a spreadsheet saves it, and the
// statements that come of what a person changed: none for a sheet that comes back as it was written, however
// it is spelled, and for each kind of change the ones docs/shift-videos.md names. A table made outside this
// library (testdata/shift_sheet_cases.py) then says, for lists and edits made by formula, what each list has
// to show once its sheet's statements are applied. Every player, number and time is made up.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftCsv.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftSheet.h"
#include "src/libs/shifts/testdata/ShiftSheetCases.h"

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
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

constexpr CorrectionSettings kCorrect{0.5, 6000};
constexpr char kStamp[] = "2026-12-31T18:04:11Z";
constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
const std::string kHash(64, 'a');
constexpr char kAgain[] = ": write the sheet again with `hstream-shifts sheet`";
constexpr char kNoTime[] = "is not a time in whole seconds: seconds, M:SS or H:MM:SS, such as 754, 12:34 or 0:12:34";

Player Of(const std::string& side, const std::string& number, std::vector<std::pair<int64_t, int64_t>> shifts) {
  Player player;
  player.side = side;
  player.number = number;
  for (const auto& [start, end] : shifts) {
    Shift shift;
    shift.start_ms = start;
    shift.end_ms = end;
    player.shifts.push_back(shift);
  }
  return player;
}

// A detected list whose archive begins five minutes into the game: home:07 with one shift, home:17 with
// three, home:71 and away:9 with one each. Three of the bounds lie between two seconds.
ShiftList List() {
  ShiftList list;
  list.source.kind = "detected";
  list.bounds = "stay";
  list.clock.origin_ns = 300'000'000'000;
  list.periods = {{1, 300000, 1500000}, {2, 1500000, 2700000}};
  list.players = {
      Of("home", "07", {{400300, 460900}}),
      Of("home", "17", {{812500, 871000}, {1102250, 1160750}, {1500000, 1560000}}),
      Of("home", "71", {{900000, 960000}}),
      Of("away", "9", {{400000, 470000}})};
  return list;
}

SheetSource Source(int64_t revision = 0, int64_t start_ms = 300000, int64_t length_ms = 3600000) {
  SheetSource source;
  source.list_name = "shifts-3";
  source.list_sha256 = kHash;
  source.corrections_revision = revision;
  source.archive_name = kArchive;
  source.archive_start_ms = start_ms;
  source.archive_length_ms = length_ms;
  return source;
}
SheetGame Game(int64_t revision = 0) {
  return {"shifts-3", kHash, revision};
}

RosterPlayer Wears(const std::string& number) {
  RosterPlayer player;
  player.number = number;
  return player;
}
Roster Numbers(std::vector<std::string> home, std::vector<std::string> away) {
  Roster roster;
  for (const std::string& number : home)
    roster.home.push_back(Wears(number));
  for (const std::string& number : away)
    roster.away.push_back(Wears(number));
  return roster;
}
// The game's roster: the list's numbers and home:22 and away:12, who have no shift.
Roster TheRoster() {
  return Numbers({"4", "07", "17", "22", "71"}, {"9", "12"});
}

Statement Stated(StatementKind kind, const std::string& side, const std::string& number, int64_t start, int64_t end) {
  Statement statement;
  statement.action = 1;
  statement.kind = kind;
  statement.side = side;
  statement.number = number;
  statement.start_ms = start;
  statement.end_ms = end;
  statement.created_utc = "2026-12-30T10:00:00Z";
  return statement;
}

std::string Text(const Statement& statement) {
  const char* kind = statement.kind == StatementKind::kOn ? "on"
      : statement.kind == StatementKind::kOffSpan         ? "off-span"
                                                          : "off-shift";
  return std::string(kind) + " " + statement.side + ":" + statement.number + " " + std::to_string(statement.start_ms) +
      "-" + std::to_string(statement.end_ms);
}

// A sheet as it was printed, and what a person and a spreadsheet make of it.
struct Edited {
  std::vector<std::string> first; // the first line's cells
  std::vector<std::vector<std::string>> rows; // the header, then the rows
  explicit Edited(const std::string& text) {
    std::vector<std::vector<std::string>> lines;
    for (size_t at = 0; at < text.size();) {
      const size_t end = text.find('\n', at);
      std::vector<std::string> cells;
      const std::string line = text.substr(at, end - at);
      for (size_t cell = 0; cell <= line.size();) {
        const size_t comma = std::min(line.find(',', cell), line.size());
        cells.push_back(line.substr(cell, comma - cell));
        cell = comma + 1;
      }
      lines.push_back(cells);
      at = end + 1;
    }
    first = lines[0];
    rows.assign(lines.begin() + 1, lines.end());
  }
  size_t Column(const std::string& name) const {
    for (size_t i = 0; i < rows[0].size(); ++i)
      if (rows[0][i] == name)
        return i;
    std::cerr << "FAIL: the sheet has no column " << name << '\n';
    std::exit(1);
  }
  // The row that was written with an id.
  size_t Row(int64_t id) const {
    for (size_t i = 1; i < rows.size(); ++i)
      if (rows[i][0] == std::to_string(id))
        return i;
    std::cerr << "FAIL: the sheet has no row " << id << '\n';
    std::exit(1);
  }
  Edited& Set(int64_t id, const std::string& column, const std::string& text) {
    rows[Row(id)][Column(column)] = text;
    return *this;
  }
  Edited& Remove(int64_t id) {
    rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(Row(id)));
    return *this;
  }
  Edited& Add(const std::string& side, const std::string& number, const std::string& start, const std::string& end) {
    std::vector<std::string> cells(rows[0].size());
    cells[Column("side")] = side;
    cells[Column("number")] = number;
    cells[Column("start")] = start;
    cells[Column("end")] = end;
    rows.push_back(cells);
    return *this;
  }
  // The file a spreadsheet saves:
  //   0  as it was written: commas, a line end after each line
  //   1  a byte order mark, CR LF, every row padded with empty cells to the widest, empty rows at the end
  //   2  every cell in quotes, a CR alone after each line, no line end after the last
  //   3  the columns in another order with a column of the person's own between them, whose cells hold a
  //      comma, a quote and a line end; the rows from the last to the first. A spreadsheet moves the cells
  //      of a column together, so the cells of the first line go with their columns: the format's name, which
  //      was written into the first column, stands in the last.
  //   4  rows that hold nothing put in, each as wide as the widest row, so that such a row is commas alone: two
  //      before the first line, one between it and the names of the columns, one after every row. The first
  //      line is the file's third, the names its fifth, and the rows its sixth, eighth and so on.
  std::string Saved(int way = 0) const {
    std::vector<std::vector<std::string>> lines{first};
    lines.insert(lines.end(), rows.begin(), rows.end());
    if (way == 4) {
      lines = {{}, {}, first, {}, rows[0]};
      for (size_t i = 1; i < rows.size(); ++i) {
        lines.push_back(rows[i]);
        lines.push_back({});
      }
    }
    if (way == 3) {
      size_t columns = first.size();
      for (const auto& row : rows)
        columns = std::max(columns, row.size());
      std::vector<std::vector<std::string>> moved;
      for (size_t i = 0; i <= rows.size(); ++i) {
        // The first line, the names of the columns, then the rows from the last.
        std::vector<std::string> cells = i == 0 ? first : rows[i == 1 ? 0 : rows.size() - i + 1];
        cells.resize(columns);
        std::reverse(cells.begin(), cells.end());
        cells.insert(cells.begin() + 2, i == 0 ? "" : i == 1 ? "notes" : i % 2 ? "" : "a \"note\", of\nmine");
        moved.push_back(cells);
      }
      lines = moved;
    }
    size_t widest = 0;
    for (const auto& line : lines)
      widest = std::max(widest, line.size());
    std::string text = way == 1 ? "\xef\xbb\xbf" : "";
    for (size_t i = 0; i < lines.size(); ++i) {
      std::vector<std::string> cells = lines[i];
      if (way == 1 || way == 4)
        cells.resize(widest + (way == 1 ? 2 : 0));
      std::string line;
      for (size_t cell = 0; cell < cells.size(); ++cell) {
        std::string written = csv::Cell(cells[cell]);
        if (way == 2 && (written.empty() || written.front() != '"'))
          written = "\"" + written + "\"";
        line += (cell == 0 ? "" : ",") + written;
      }
      text += line + (way == 1 ? "\r\n" : way == 2 ? (i + 1 == lines.size() ? "" : "\r") : "\n");
    }
    if (way == 1)
      text += std::string(widest + 1, ',') + "\r\n" + "\r\n";
    return text;
  }
};

// What comes of a sheet: its statements in their order, what became of its rows, and its notes; or the
// refusal.
std::string Planned(const absl::StatusOr<SheetPlan>& plan) {
  if (!plan.ok())
    return Said(plan.status());
  std::string text;
  for (const Statement& statement : plan->statements)
    text += (text.empty() ? "" : "; ") + Text(statement);
  text += (text.empty() ? "nothing" : std::string()) + " | " + std::to_string(plan->rows) +
      " rows: " + std::to_string(plan->unchanged) + " unchanged, " + std::to_string(plan->moved) + " moved, " +
      std::to_string(plan->given) + " given, " + std::to_string(plan->added) + " added; " +
      std::to_string(plan->removed) + " removed";
  for (const std::string& note : plan->notes)
    text += " | " + note;
  return text;
}

// The time each player has in a list with its corrections: the shifts that stand, joined where they touch.
std::map<std::pair<std::string, std::string>, std::vector<Span>> Standing(const EffectiveList& effective) {
  std::map<std::pair<std::string, std::string>, std::vector<Span>> time;
  for (const EffectivePlayer& player : effective.players)
    for (const EffectiveShift& shift : player.shifts)
      if (shift.state != ShiftState::kDropped)
        AddSpan(&time[{player.side, player.number}], shift.start_ms, shift.end_ms);
  return time;
}
std::string Spans(const std::vector<Span>& spans) {
  std::string text;
  for (const Span& span : spans)
    text += (text.empty() ? "" : " ") + std::to_string(span.start_ms) + "-" + std::to_string(span.end_ms);
  return text.empty() ? "nothing" : text;
}

// One list and its corrections, the sheet written of them, and what comes of the sheet as it is given back.
struct Fixture {
  ShiftList list = List();
  Corrections corrections;
  SheetSource source = Source();
  Roster roster = TheRoster();
  bool has_roster = true;

  std::string Printed() const {
    const auto printed = PrintSheet(source, list, EffectiveShifts(list, corrections, kCorrect));
    if (!printed.ok()) {
      std::cerr << "FAIL: the sheet is not printed: " << Said(printed.status()) << '\n';
      std::exit(1);
    }
    return printed->text;
  }
  Edited Sheet() const {
    return Edited(Printed());
  }
  absl::StatusOr<SheetPlan> Plan(const std::string& text) const {
    const auto sheet = ParseSheet(text);
    if (!sheet.ok())
      return sheet.status();
    return PlanSheet(
        *sheet,
        {source.list_name, source.list_sha256, source.corrections_revision},
        list,
        corrections,
        kCorrect,
        has_roster ? &roster : nullptr,
        kStamp);
  }
  std::string Comes(const Edited& edited, int way = 0) const {
    return Planned(Plan(edited.Saved(way)));
  }
  // What the list shows of a player once the sheet's statements are appended to the game's corrections.
  std::string Shows(const Edited& edited, const std::string& side, const std::string& number) const {
    const auto plan = Plan(edited.Saved());
    if (!plan.ok())
      return Said(plan.status());
    Corrections with = corrections;
    with.statements.insert(with.statements.end(), plan->statements.begin(), plan->statements.end());
    return Spans(Standing(EffectiveShifts(list, with, kCorrect))[{side, number}]);
  }
};

void TheSheetThatIsWritten() {
  Fixture made;
  const std::string rows =
      "1,home,07,100,161\n2,home,17,512,571\n3,home,17,802,861\n4,home,17,1200,1260\n"
      "5,home,71,600,660\n6,away,9,100,170\n";
  const std::string hash = json::Sha256Hex("hstream-shift-sheet-rows-v1\nstart_ms=300000\nlength_ms=3600000\n" + rows);
  same(
      made.Printed(),
      std::string("hstream-shift-sheet-v1,list=shifts-3,list_sha256=") + kHash + ",corrections=0,archive=" + kArchive +
          ",start_ms=300000,length_ms=3600000,rows=" + hash +
          "\n"
          "id,side,number,start,end,at,shift,period,state\n"
          "1,home,07,100,161,0:01:40,1,1,detected\n"
          "2,home,17,512,571,0:08:32,1,1,detected\n"
          "3,home,17,802,861,0:13:22,2,1,detected\n"
          "4,home,17,1200,1260,0:20:00,3,2,detected\n"
          "5,home,71,600,660,0:10:00,1,1,detected\n"
          "6,away,9,100,170,0:01:40,1,1,detected\n",
      "A sheet: the first line, the columns, a row a shift with whole seconds that hold it");
  const auto printed = PrintSheet(made.source, made.list, EffectiveShifts(made.list, made.corrections, kCorrect));
  expect(printed.ok() && printed->rows == 6 && printed->players == 4 && printed->outside == 0, "What a sheet holds");

  // What a person said already is in the sheet: a dropped shift has no row, a shift a statement made has
  // one, and the states say which is which. A list without periods leaves the column empty.
  made.corrections.revision = 2;
  made.corrections.statements = {
      Stated(StatementKind::kOffShift, "home", "71", 900000, 960000),
      Stated(StatementKind::kOn, "home", "22", 1000000, 1030000),
      Stated(StatementKind::kOn, "home", "17", 812500, 871000),
      Stated(StatementKind::kOffSpan, "home", "17", 1150000, 1160750)};
  made.source = Source(2);
  made.list.periods.clear();
  const std::string with = made.Printed();
  same(
      with.substr(with.find('\n') + 1),
      "id,side,number,start,end,at,shift,period,state\n"
      "1,home,07,100,161,0:01:40,1,,detected\n"
      "2,home,17,512,571,0:08:32,1,,confirmed\n"
      "3,home,17,802,850,0:13:22,2,,edited\n"
      "4,home,17,1200,1260,0:20:00,3,,detected\n"
      "5,away,9,100,170,0:01:40,1,,detected\n"
      "6,home,22,700,730,0:11:40,1,,added\n",
      "A sheet of a list with corrections");
  expect(with.find(",corrections=2,") != std::string::npos, "The corrections' revision in the first line");

  // An archive that begins later and is ten minutes long: two shifts lie outside it and have no row, and two
  // begin before it and show its first second.
  Fixture late;
  late.source = Source(0, 450000, 600000);
  const auto short_one = PrintSheet(late.source, late.list, EffectiveShifts(late.list, late.corrections, kCorrect));
  expect(short_one.ok() && short_one->rows == 4 && short_one->players == 4 && short_one->outside == 2, "Outside");
  const std::string late_text = late.Printed();
  same(
      late_text.substr(late_text.find('\n') + 1),
      "id,side,number,start,end,at,shift,period,state\n"
      "1,home,07,0,11,0:00:00,1,1,detected\n"
      "2,home,17,362,421,0:06:02,1,1,detected\n"
      "3,home,71,450,510,0:07:30,1,1,detected\n"
      "4,away,9,0,20,0:00:00,1,1,detected\n",
      "A sheet of an archive that holds part of the game");
  // The rows a sheet states a hash of are the rows it has: a shift without a row is not among them.
  expect(
      late_text.find(
          ",rows=" +
          json::Sha256Hex("hstream-shift-sheet-rows-v1\nstart_ms=450000\nlength_ms=600000\n"
                          "1,home,07,0,11\n2,home,17,362,421\n3,home,71,450,510\n4,away,9,0,20\n") +
          "\n") != std::string::npos,
      "The hash of the rows of a sheet that leaves shifts out");
  // An end past the archive's shows the second that holds the archive's end.
  late.source = Source(0, 450000, 450500);
  const std::string cut = late.Printed();
  expect(cut.find("3,home,71,450,451,") != std::string::npos, "An end is not past the archive's: " + cut);

  // Past an hour the column a person reads says the hour, the minute and the second.
  Fixture long_game;
  long_game.list.players = {Of("home", "17", {{3900000, 3910000}, {4023000, 4083500}, {7485000, 7499000}})};
  long_game.source = Source(0, 300000, 7200000);
  const std::string long_text = long_game.Printed();
  same(
      long_text.substr(long_text.find('\n') + 1),
      "id,side,number,start,end,at,shift,period,state\n"
      "1,home,17,3600,3610,1:00:00,1,,detected\n"
      "2,home,17,3723,3784,1:02:03,2,,detected\n"
      "3,home,17,7185,7199,1:59:45,3,,detected\n",
      "A sheet of shifts past the first hour");

  // A shift's period is the first it has time in. Before the first period, and between two, it has none.
  Fixture gaps;
  gaps.list.periods = {{1, 300000, 1000000}, {2, 1200000, 2700000}};
  gaps.list.players = {Of(
      "home", "17", {{100000, 160000}, {950000, 1250000}, {1050000, 1100000}, {2650000, 2750000}, {2700000, 2760000}})};
  gaps.source = Source(0, 0, 3600000);
  const std::string gaps_text = gaps.Printed();
  same(
      gaps.Comes(gaps.Sheet()),
      "nothing | 5 rows: 5 unchanged, 0 moved, 0 given, 0 added; 0 removed",
      "Shifts of the list that overlap are two rows, and nothing is said of rows that are as they were written");
  same(
      gaps_text.substr(gaps_text.find('\n') + 1),
      "id,side,number,start,end,at,shift,period,state\n"
      "1,home,17,100,160,0:01:40,1,,detected\n"
      "2,home,17,950,1250,0:15:50,2,1,detected\n"
      "3,home,17,1050,1100,0:17:30,3,,detected\n"
      "4,home,17,2650,2750,0:44:10,4,2,detected\n"
      "5,home,17,2700,2760,0:45:00,5,,detected\n",
      "Periods with time between them");

  // An archive's name with a comma and a quote in it is one cell all the same.
  Fixture named;
  named.source.archive_name = "a \"game\", of mine.mp4";
  const auto read = ParseSheet(named.Printed());
  same(read.ok() ? read->source.archive_name : Said(read.status()), "a \"game\", of mine.mp4", "An archive's name");

  // What is no source is refused before anything is written.
  const auto refused = [](SheetSource source, const std::string& what) {
    const ShiftList list = List();
    const auto printed = PrintSheet(source, list, EffectiveShifts(list, {}, kCorrect));
    same(Said(printed.status()), "INVALID_ARGUMENT: " + what, what);
  };
  SheetSource source = Source();
  source.list_name = "two words";
  refused(source, "a sheet is of a list, by the list's name");
  source = Source();
  source.list_sha256 = "abc";
  refused(source, "a sheet states its list's SHA-256 as 64 hexadecimal digits");
  refused(Source(-1), "a sheet states the revision of the game's corrections");
  refused(Source((int64_t{1} << 40) + 1), "a sheet states the revision of the game's corrections");
  source = Source();
  source.archive_name = "a/b.mp4";
  refused(source, "a sheet names its archive by the archive's file name, in UTF-8");
  source.archive_name = "\xe9.mp4";
  refused(source, "a sheet names its archive by the archive's file name, in UTF-8");
  refused(Source(0, -1), "a sheet's archive begins within a day of game time");
  refused(Source(0, 86400001), "a sheet's archive begins within a day of game time");
  refused(Source(0, 0, 0), "a sheet's archive has a length, of a day at most");
  refused(Source(0, 0, 86400001), "a sheet's archive has a length, of a day at most");
  // And each bound itself is a source.
  for (const SheetSource& bound :
       {Source(int64_t{1} << 40), Source(0, 86400000), Source(0, 0, 86400000), Source(0, 0, 1)}) {
    const ShiftList list = List();
    const auto printed = PrintSheet(bound, list, EffectiveShifts(list, {}, kCorrect));
    same(Said(printed.status()), "OK", "A source at a bound");
  }
}

void ASheetThatComesBackAsItWas() {
  const Fixture made;
  const std::string nothing = "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  for (int way = 0; way < 5; ++way)
    same(made.Comes(made.Sheet(), way), nothing, "A sheet nobody touched, saved way " + std::to_string(way));
  // The list's bounds lie between two seconds and the sheet holds whole ones: what a cell shows stands for
  // the list's own time, however a spreadsheet spells it.
  Edited spelled = made.Sheet();
  spelled.Set(1, "number", "7").Set(1, "start", "1:40").Set(1, "end", "0:02:41").Set(1, "side", "Home");
  spelled.Set(2, "start", "512.0").Set(2, "end", "00:09:31").Set(2, "number", "17.00").Set(2, "id", "2.0");
  spelled.Set(3, "start", "13:22").Set(3, "end", "861.000").Set(3, "side", "HOME");
  spelled.Set(6, "start", "100.00000").Set(6, "end", "2:50");
  // A cell that shows hours and minutes without seconds is said where it changed, not where it still shows
  // what was written: ten and eleven minutes.
  spelled.Set(5, "start", "0:10:00").Set(5, "end", "12:11:00 AM");
  for (int way = 0; way < 5; ++way)
    same(made.Comes(spelled, way), nothing, "Cells spelled another way, saved way " + std::to_string(way));
  // A row without its id that shows what a row was written with is that row.
  Edited again = made.Sheet();
  again.Remove(6).Add("away", "9", "100", "170").Remove(1).Add("home", "7", "1:40", "161");
  same(made.Comes(again), nothing, "Rows put back without their ids");
  // And without a roster: the list's own numbers are known.
  Fixture bare;
  bare.has_roster = false;
  same(bare.Comes(spelled), nothing, "A game without a roster");
  // The rows' order is the person's.
  Edited sorted = made.Sheet();
  std::reverse(sorted.rows.begin() + 1, sorted.rows.end());
  same(made.Comes(sorted), nothing, "Rows in another order");
}

// A spreadsheet moves the cells of a column together, the first line's among them. The format's name is
// written into the first column, which is the column `id`: it stands wherever that column was moved to, and
// behind an empty cell where a column was put before it.
void ColumnsThatMoved() {
  const Fixture made;
  // A sheet's lines as a spreadsheet has them, each as wide as the widest, with the columns in another order.
  // The sheet is written with nine columns, 0 to 8: a column 9 is one of the person's own, with a name in the
  // line of names, a note in every row and nothing in the first line.
  const auto moved = [](const Edited& sheet, const std::vector<size_t>& order, bool quoted) {
    std::vector<std::vector<std::string>> lines{sheet.first};
    lines.insert(lines.end(), sheet.rows.begin(), sheet.rows.end());
    size_t columns = 0;
    for (const auto& line : lines)
      columns = std::max(columns, line.size());
    std::string text;
    for (size_t i = 0; i < lines.size(); ++i) {
      lines[i].resize(columns);
      for (size_t place = 0; place < order.size(); ++place) {
        const std::string cell = order[place] < columns ? lines[i][order[place]] : i == 1 ? "notes" : i > 1 ? "x" : "";
        text += (place == 0 ? "" : ",") + (quoted && !cell.empty() ? "\"" + cell + "\"" : cell);
      }
      text += "\n";
    }
    return text;
  };
  const std::vector<std::pair<std::vector<size_t>, std::string>> layouts = {
      {{1, 2, 3, 4, 5, 6, 7, 8, 0}, "the column id moved behind the last"},
      {{1, 2, 3, 4, 0, 5, 6, 7, 8}, "the column id moved behind the column end"},
      {{9, 0, 1, 2, 3, 4, 5, 6, 7, 8}, "a column of the person's own put before the first"},
      {{0, 2, 1, 3, 4, 5, 6, 7, 8}, "the columns side and number in each other's place"}};
  const std::string nothing = "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  const Edited changed = made.Sheet().Set(2, "start", "500").Remove(5);
  for (const auto& [order, what] : layouts)
    for (const bool quoted : {false, true}) {
      const std::string how = what + (quoted ? ", its cells in quotes" : "");
      same(Planned(made.Plan(moved(made.Sheet(), order, quoted))), nothing, "A sheet nobody touched but for " + how);
      same(
          Planned(made.Plan(moved(changed, order, quoted))),
          "off-shift home:71 900000-960000; on home:17 800000-812500 | 5 rows: 4 unchanged, 1 moved, 0 given, 0 added; "
          "1 removed",
          "A changed sheet with " + how);
    }
  // The first line begins with whatever column stands first, and with an empty cell before a column that was
  // put there.
  const std::string last = moved(made.Sheet(), layouts[0].first, false);
  expect(last.rfind("list=shifts-3,", 0) == 0, "The moved sheet's first line begins with its list: " + last);
  expect(
      last.substr(0, last.find('\n')).find(",,hstream-shift-sheet-v1") != std::string::npos,
      "and ends with the format's name behind the empty cell of the ninth column: " + last);
  const std::string put_before = moved(made.Sheet(), layouts[2].first, false);
  expect(put_before.rfind(",hstream-shift-sheet-v1,list=shifts-3,", 0) == 0, "An empty cell first: " + put_before);

  // What such a file is that is no sheet is said of it all the same.
  const auto unread = [&](std::string text, char separator, const std::string& what) {
    std::replace(text.begin(), text.end(), ',', separator);
    same(Said(ParseSheet(text).status()), "INVALID_ARGUMENT: " + what, what);
  };
  for (const size_t layout : {size_t{0}, size_t{2}})
    for (const bool quoted : {false, true}) {
      const std::string text = moved(made.Sheet(), layouts[layout].first, quoted);
      unread(text, ';', "is separated by semicolons: save the sheet as comma-separated values");
      unread(text, '\t', "is separated by tabs: save the sheet as comma-separated values");
      unread(
          text,
          '|',
          "is no sheet of shifts this build reads: a cell of its first line is more than hstream-shift-sheet-v1, or "
          "its cells are not separated by commas");
    }
  // The column id deleted: its cell of the first line went with it, and so did the format's name.
  unread(
      moved(made.Sheet(), {1, 2, 3, 4, 5, 6, 7, 8}, false),
      ',',
      "is no sheet of shifts: no cell of its first line is hstream-shift-sheet-v1");
  // A column that is not read deleted: the cell of the first line that stood in it is gone too. The ninth
  // column, state, holds none, and may go.
  unread(
      moved(made.Sheet(), {0, 1, 2, 3, 4, 6, 7, 8}, false),
      ',',
      "line 1 gives no start_ms: it is not the first line `hstream-shifts sheet` wrote");
  same(
      Planned(made.Plan(moved(made.Sheet(), {0, 1, 2, 3, 4, 5, 6, 7}, false))),
      nothing,
      "The column state deleted, which holds no cell of the first line");
  // The name twice is the name and a cell that is no NAME=VALUE.
  unread(
      "list=shifts-3,hstream-shift-sheet-v1,hstream-shift-sheet-v1\n",
      ',',
      "line 1, cell 3 is not NAME=VALUE, as the cells of a sheet's first line are");
  // A cell of the first line that holds the name inside another text, before the cell that is the name: the
  // cell between commas says what the file is, whatever stands beside the name elsewhere.
  for (const char* archive : {"hstream-shift-sheet-v1.mp4", "a;hstream-shift-sheet-v1;b.mp4"}) {
    Fixture named;
    named.source.archive_name = archive;
    same(
        Planned(named.Plan(moved(named.Sheet(), {4, 0, 1, 2, 3, 5, 6, 7, 8}, false))),
        nothing,
        std::string("An archive whose name holds the format's name, in a column before it: ") + archive);
  }
  unread(
      "later=a\thstream-shift-sheet-v1\tb,hstream-shift-sheet-v1,list=shifts-3\n",
      ',',
      "line 1 gives no list_sha256: it is not the first line `hstream-shifts sheet` wrote");
}

// A row that holds nothing is not read, wherever it stands: a spreadsheet saves a row a person put in as its
// separators alone, and a sheet's first line is the first line that holds a cell. Way 4 of a saved sheet has such
// rows before the first line, behind it and among the rows; here are the forms a line without a cell has, before
// the first line.
void RowsThatHoldNothing() {
  const Fixture made;
  const std::string sheet = made.Printed();
  const std::string nothing = "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  const Edited changed = made.Sheet().Set(2, "start", "500").Remove(5);
  const std::string statements =
      "off-shift home:71 900000-960000; on home:17 800000-812500 | 5 rows: 4 unchanged, 1 moved, 0 given, 0 added; "
      "1 removed";
  // A text with its lines ended another way.
  const auto ended = [](std::string text, const std::string& end) {
    for (size_t at = text.find('\n'); at != std::string::npos; at = text.find('\n', at + end.size()))
      text.replace(at, 1, end);
    return text;
  };
  const std::vector<std::pair<std::string, std::string>> rows = {
      {",,,,,,,,", "a row of empty cells"},
      {"\"\",\"\",\"\"", "a row of empty cells in quotes"},
      {"", "an empty line"},
      {" \t , \t", "a line of blanks and tabs"}};
  const std::vector<std::pair<std::string, std::string>> ends = {{"\n", "LF"}, {"\r\n", "CR LF"}, {"\r", "CR"}};
  for (const auto& [row, what] : rows)
    for (const auto& [end, ended_by] : ends)
      for (const std::string mark : {"", "\xef\xbb\xbf"})
        for (const int count : {1, 3}) {
          std::string before;
          for (int i = 0; i < count; ++i)
            before += row + "\n";
          const std::string how = what + ", " + std::to_string(count) + " of it, before the first line; lines ended " +
              ended_by + (mark.empty() ? "" : ", behind a mark");
          same(Planned(made.Plan(mark + ended(before + sheet, end))), nothing, "A sheet nobody touched, " + how);
          same(Planned(made.Plan(mark + ended(before + changed.Saved(), end))), statements, "A changed sheet, " + how);
        }
  // The columns moved as well: the line behind the row begins with the cells of other columns.
  same(
      Planned(made.Plan(",,,,,,,,,\n" + made.Sheet().Saved(3))),
      nothing,
      "A row of empty cells before the first line of a sheet whose columns moved");

  // A line is said by its number in the file: behind lines that hold nothing each is further down.
  const auto unread = [&](const std::string& text, const std::string& what, const std::string& of) {
    same(Said(ParseSheet(text).status()), "INVALID_ARGUMENT: " + what, of);
  };
  same(
      made.Comes(made.Sheet().Set(2, "start", "abc"), 4),
      std::string("INVALID_ARGUMENT: line 8, column start: ") + kNoTime,
      "A row that cannot be read, among rows that hold nothing");
  unread(
      ",,,\n\nhstream-shift-sheet-v1\n",
      "line 3 gives no list: it is not the first line `hstream-shifts sheet` wrote",
      "A first line that gives nothing, behind two lines that hold nothing");
  std::string renamed = sheet;
  renamed.replace(renamed.find(",start,"), 7, ",begin,");
  unread(
      ",,,,,,,,\n" + renamed,
      "line 3 names no column start: a sheet's second line names id, side, number, start and end",
      "The names of the columns, behind a row that holds nothing");

  // What a file is that is no sheet is said of it behind such rows too. A row that holds nothing is saved as the
  // file's separators, which are semicolons or tabs there, with empty pairs of quotes between them where every
  // cell is put in quotes.
  const auto separated = [](std::string text, char separator) {
    std::replace(text.begin(), text.end(), ',', separator);
    return text;
  };
  for (const char* before : {",,,,,,,,\n", "\n", ",,,,,,,,\n\n,,,,,,,,\n", "\"\",\"\",\"\"\n"}) {
    unread(
        separated(before + sheet, ';'),
        "is separated by semicolons: save the sheet as comma-separated values",
        "Semicolons, behind lines that hold nothing");
    unread(
        separated(before + sheet, '\t'),
        "is separated by tabs: save the sheet as comma-separated values",
        "Tabs, behind lines that hold nothing");
  }

  // A line that holds a cell is the first line, and what stands behind it is not looked at: behind a title, a
  // file separated by semicolons is said to be no sheet, and not to be separated by them. A mark's bytes on a
  // line of their own are such a line: they are a mark only where the text begins.
  const std::string no_sheet = "is no sheet of shifts: no cell of its first line is hstream-shift-sheet-v1";
  unread(
      separated("Shifts of game-a,,,,,,,,\n" + sheet, ';'), no_sheet, "A title before a sheet separated by semicolons");
  unread(
      "\n\xef\xbb\xbf\n" + separated(sheet, ';'),
      no_sheet,
      "A mark's bytes on a line of their own before a sheet separated by semicolons");
  // A line of semicolons before a sheet separated by commas holds no cell to the look, which passes over it, and
  // is a cell to the reader of the cells, whose first line it is: that reader says what the file is.
  unread(";;;;;;;;\n" + sheet, no_sheet, "A line of semicolons before a sheet separated by commas");
  // Lines that hold nothing and no line behind them, with a line end after the last and without.
  for (const char* alone : {",,,\n,,,\n", ",,,\n,,,", "\r\n\r\n", "\n", " ", ","})
    unread(alone, no_sheet, "Lines that hold nothing, alone");
}

void EachKindOfChange() {
  const Fixture made;
  const auto comes = [&](const Edited& edited, const std::string& wanted, const std::string& what) {
    same(made.Comes(edited), wanted, what);
    // A spreadsheet's way of saving changes nothing of it.
    same(made.Comes(edited, 1), wanted, what + ", saved with a byte order mark and CR LF");
    same(made.Comes(edited, 2), wanted, what + ", saved with every cell in quotes");
    same(made.Comes(edited, 4), wanted, what + ", saved with rows that hold nothing put in");
  };
  comes(
      made.Sheet().Set(2, "start", "500"),
      "on home:17 800000-812500 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "A start moved earlier: on over what was added, from the whole second to the list's own start");
  comes(
      made.Sheet().Set(2, "start", "520"),
      "off-span home:17 812500-820000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "A start moved later: off, scope span, over what was cut");
  comes(
      made.Sheet().Set(3, "end", "14:30"),
      "on home:17 1160750-1170000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end moved later");
  comes(
      made.Sheet().Set(3, "end", "850"),
      "off-span home:17 1150000-1160750 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end moved earlier");
  comes(
      made.Sheet().Set(3, "start", "790").Set(3, "end", "850"),
      "off-span home:17 1150000-1160750; on home:17 1090000-1102250 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; "
      "0 removed",
      "Both moved: what is cut before what is added");
  comes(
      made.Sheet().Set(4, "start", "1300").Set(4, "end", "1330"),
      "off-shift home:17 1500000-1560000; on home:17 1600000-1630000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 "
      "added; 0 removed",
      "A row moved to other time altogether: the shift that was found is not his, and he was on elsewhere");
  comes(
      made.Sheet().Remove(5),
      "off-shift home:71 900000-960000 | 5 rows: 5 unchanged, 0 moved, 0 given, 0 added; 1 removed",
      "A deleted row: off, scope shift, over the shift");
  comes(
      made.Sheet().Add("home", "22", "700", "12:10"),
      "on home:22 1000000-1030000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "An added row: on over it");
  comes(
      made.Sheet().Set(2, "number", "71"),
      "off-shift home:17 812500-871000; on home:71 812500-871000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "A number changed: the shift is given away, with the list's own times");
  comes(
      made.Sheet().Set(6, "side", "home").Set(6, "number", "22"),
      "off-shift away:9 400000-470000; on home:22 400000-470000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "A side and a number changed");
  comes(
      made.Sheet().Set(2, "number", "22").Set(2, "end", "580"),
      "off-shift home:17 812500-871000; on home:22 812500-880000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "Given away and moved");
  // Two and more together: every off before the first on, each by where it begins.
  comes(
      made.Sheet().Remove(5).Set(3, "end", "870").Add("home", "22", "700", "730").Set(1, "start", "110"),
      "off-span home:07 400300-410000; off-shift home:71 900000-960000; on home:22 1000000-1030000; on home:17 "
      "1160750-1170000 | 6 rows: 3 unchanged, 2 moved, 0 given, 1 added; 1 removed",
      "Four changes together");
  // Every statement is of the time that was given, and none is undone.
  const auto plan = made.Plan(made.Sheet().Remove(5).Add("home", "22", "700", "730").Saved());
  bool stamped = plan.ok() && plan->statements.size() == 2;
  for (size_t i = 0; stamped && i < plan->statements.size(); ++i)
    stamped = plan->statements[i].created_utc == kStamp && !plan->statements[i].undone;
  expect(stamped, "The statements' stamp");
  std::string players;
  for (const PlayerKey& player : plan->players)
    players += player.side + ":" + player.number + " ";
  same(players, "home:71 home:22 ", "Whom a sheet's statements speak of");
}

void WhatTheListThenShows() {
  const Fixture made;
  // A row cut down to less than the piece the rules let go with a cut: the piece is said, so that it stays.
  same(
      made.Comes(made.Sheet().Set(2, "end", "515")),
      "off-span home:17 815000-871000; on home:17 812500-815000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 "
      "removed",
      "A row cut down to two and a half seconds");
  same(
      made.Shows(made.Sheet().Set(2, "end", "515"), "home", "17"),
      "812500-815000 1102250-1160750 1500000-1560000",
      "What the list shows of a row cut down to two and a half seconds");
  // Rows of one player that overlap are one shift, and the sheet's reader is told.
  same(
      made.Comes(made.Sheet().Add("home", "17", "560", "600")),
      "on home:17 871000-900000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed | lines 4 and 9 overlap or "
      "touch: the list shows them as one shift of home:17",
      "A row added over another row of the player");
  same(
      made.Comes(made.Sheet().Set(2, "number", "71").Set(2, "end", "600")),
      "off-shift home:17 812500-871000; on home:71 812500-900000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed | lines 4 and 7 overlap or touch: the list shows them as one shift of home:71",
      "A shift given to a player whose own shift it then touches");
  same(
      made.Shows(made.Sheet().Set(2, "number", "71").Set(2, "end", "600"), "home", "71"),
      "812500-960000",
      "The two as one shift");
  // A row that is deleted and a row that is added inside it are a row that was cut at both ends.
  same(
      made.Comes(made.Sheet().Remove(2).Add("home", "17", "520", "560")),
      "off-span home:17 812500-820000; off-span home:17 860000-871000 | 6 rows: 5 unchanged, 0 moved, 0 given, 1 "
      "added; 1 removed",
      "A row deleted and a shorter one added in its place");
  // Statements of one kind over the same time stand home before away, and a side's by number, whatever the
  // order of the rows.
  same(
      made.Comes(
          made.Sheet().Add("away", "12", "700", "730").Add("home", "4", "700", "730").Add("home", "22", "700", "730")),
      "on home:22 1000000-1030000; on home:4 1000000-1030000; on away:12 1000000-1030000 | 9 rows: 6 unchanged, 0 "
      "moved, 0 given, 3 added; 0 removed",
      "Three rows added over one time");
  // Each row is held against the row before it that reaches furthest, not against the row just before it.
  Edited inside = made.Sheet();
  inside.Add("home", "22", "100", "300").Add("home", "22", "150", "200").Add("home", "22", "250", "280");
  same(
      made.Comes(inside),
      "on home:22 400000-600000 | 9 rows: 6 unchanged, 0 moved, 0 given, 3 added; 0 removed | lines 9 and 10 overlap "
      "or touch: the list shows them as one shift of home:22 | lines 9 and 11 overlap or touch: the list shows them "
      "as one shift of home:22",
      "A long row and two short ones inside it");
  // Statements of one kind stand by the time they begin at, whichever player the list has first.
  same(
      made.Comes(made.Sheet().Remove(4).Remove(6)),
      "off-shift away:9 400000-470000; off-shift home:17 1500000-1560000 | 4 rows: 4 unchanged, 0 moved, 0 given, 0 "
      "added; 2 removed",
      "Two rows deleted: the earlier one first");
  same(
      made.Comes(made.Sheet().Set(4, "start", "1210").Set(6, "end", "160")),
      "off-span away:9 460000-470000; off-span home:17 1500000-1510000 | 6 rows: 4 unchanged, 2 moved, 0 given, 0 "
      "added; 0 removed",
      "Two rows cut: the earlier one first");
  same(
      made.Comes(made.Sheet().Add("home", "22", "700", "730").Add("away", "12", "100", "130")),
      "on away:12 400000-430000; on home:22 1000000-1030000 | 8 rows: 6 unchanged, 0 moved, 0 given, 2 added; 0 "
      "removed",
      "Two rows added: the earlier one first");
  // Two of one side at one time stand by their numbers as text, whichever row comes first.
  same(
      made.Comes(made.Sheet().Add("away", "9", "700", "730").Add("away", "12", "700", "730")),
      "on away:12 1000000-1030000; on away:9 1000000-1030000 | 8 rows: 6 unchanged, 0 moved, 0 given, 2 added; 0 "
      "removed",
      "Two rows of away's added over one time");
  same(
      made.Comes(made.Sheet().Add("away", "12", "700", "730").Add("away", "9", "700", "730")),
      "on away:12 1000000-1030000; on away:9 1000000-1030000 | 8 rows: 6 unchanged, 0 moved, 0 given, 2 added; 0 "
      "removed",
      "And in the other order of rows");
  // The same of two players the list has no shift of, whose order among the players is the rows' own.
  Fixture wider;
  wider.roster = Numbers({"4", "07", "17", "22", "71"}, {"9", "12", "30"});
  const std::string two_of_away =
      "on away:12 1000000-1030000; on away:30 1000000-1030000 | 8 rows: 6 unchanged, 0 moved, 0 given, 2 added; 0 "
      "removed";
  same(
      wider.Comes(wider.Sheet().Add("away", "12", "700", "730").Add("away", "30", "700", "730")),
      two_of_away,
      "Two rows of away's players without a shift, added over one time");
  same(
      wider.Comes(wider.Sheet().Add("away", "30", "700", "730").Add("away", "12", "700", "730")),
      two_of_away,
      "And in the other order of rows");
  // The same number on both sides is two players.
  Fixture both;
  both.list.players.push_back(Of("home", "9", {{400000, 470000}}));
  std::swap(both.list.players[3], both.list.players[4]);
  const auto two = PrintSheet(both.source, both.list, EffectiveShifts(both.list, both.corrections, kCorrect));
  expect(two.ok() && two->rows == 7 && two->players == 5, "A 9 on each side: seven rows of five players");
  same(
      both.Comes(both.Sheet().Remove(7)),
      "off-shift away:9 400000-470000 | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 1 removed",
      "The row of away's 9 deleted");
  same(both.Shows(both.Sheet().Remove(7), "home", "9"), "400000-470000", "Home's 9 keeps his shift");
  same(both.Shows(both.Sheet().Remove(7), "away", "9"), "nothing", "And away's has none");
  {
    // Both deleted: the statements speak of two players.
    const auto plan = both.Plan(both.Sheet().Remove(6).Remove(7).Saved());
    expect(
        plan.ok() && plan->players.size() == 2 && plan->players[0].side == "home" && plan->players[0].number == "9" &&
            plan->players[1].side == "away" && plan->players[1].number == "9",
        "Whom the statements speak of: home's 9 and away's");
  }
  // A row given to a player who has a row of his own at that time: the two are one shift of his, which is
  // said though neither cell of the given row changed.
  same(
      both.Comes(both.Sheet().Set(7, "side", "home")),
      "off-shift away:9 400000-470000 | 7 rows: 6 unchanged, 0 moved, 1 given, 0 added; 0 removed | lines 8 and 9 "
      "overlap or touch: the list shows them as one shift of home:9",
      "A row given to the other side's player of the same number");
  // Two players whose shifts are given to each other.
  same(
      made.Comes(
          made.Sheet().Set(1, "side", "away").Set(1, "number", "9").Set(6, "side", "home").Set(6, "number", "7")),
      "off-span away:9 400000-400300; off-span away:9 460900-470000; on home:07 400000-400300; on home:07 "
      "460900-470000 | 6 rows: 4 unchanged, 0 moved, 2 given, 0 added; 0 removed",
      "Two shifts at one time given to each other: each player loses and gains what the two do not share");
  same(
      made.Shows(
          made.Sheet().Set(1, "side", "away").Set(1, "number", "9").Set(6, "side", "home").Set(6, "number", "7"),
          "away",
          "9"),
      "400300-460900",
      "What the other player then has");

  // A shift that was dropped earlier and a row added over most of it: the rules take the dropped shift back
  // whole, and what the row does not cover is cut again.
  Fixture dropped;
  dropped.corrections.revision = 1;
  dropped.corrections.statements = {Stated(StatementKind::kOffShift, "home", "71", 900000, 960000)};
  dropped.source = Source(1);
  same(
      dropped.Comes(dropped.Sheet().Add("home", "71", "605", "655")),
      "on home:71 905000-955000; off-span home:71 900000-905000; off-span home:71 955000-960000 | 6 rows: 5 unchanged, "
      "0 moved, 0 given, 1 added; 0 removed",
      "A row added over most of a shift that was dropped");
  same(dropped.Shows(dropped.Sheet().Add("home", "71", "605", "655"), "home", "71"), "905000-955000", "What it shows");
  // A row over less than half of it stands beside the dropped shift, which stays dropped.
  same(
      dropped.Comes(dropped.Sheet().Add("home", "71", "605", "625")),
      "on home:71 905000-925000 | 6 rows: 5 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "A row added over a third of a shift that was dropped");

  // The same where a row's end is moved over most of a dropped shift that follows it: what stands then begins
  // where the row does and ends where the dropped shift did, and the time past the row's end is cut.
  Fixture follows;
  follows.corrections.revision = 1;
  follows.corrections.statements = {Stated(StatementKind::kOffShift, "home", "17", 1102250, 1160750)};
  follows.source = Source(1);
  same(
      follows.Comes(follows.Sheet().Set(2, "end", "840")),
      "on home:17 871000-1140000; off-span home:17 1140000-1160750 | 5 rows: 4 unchanged, 1 moved, 0 given, 0 added; 0 "
      "removed",
      "An end moved over most of a shift that was dropped");
  same(
      follows.Shows(follows.Sheet().Set(2, "end", "840"), "home", "17"),
      "812500-1140000 1500000-1560000",
      "What the list shows of it");

  // Two players' dropped shifts taken back at once: what is cut again stands by its time, the earlier player's
  // first, whichever of the two the list has first.
  Fixture pair;
  pair.corrections.revision = 1;
  pair.corrections.statements = {
      Stated(StatementKind::kOffShift, "home", "17", 1102250, 1160750),
      Stated(StatementKind::kOffShift, "home", "71", 900000, 960000)};
  pair.source = Source(1);
  same(
      pair.Comes(pair.Sheet().Add("home", "17", "810", "850").Add("home", "71", "605", "655")),
      "on home:71 905000-955000; on home:17 1110000-1150000; off-span home:71 900000-905000; off-span home:71 "
      "955000-960000; off-span home:17 1102250-1110000; off-span home:17 1150000-1160750 | 6 rows: 4 unchanged, 0 "
      "moved, 0 given, 2 added; 0 removed",
      "Rows added over most of two players' dropped shifts");

  // Shifts that have no row, because they lie outside the archive, stay the player's whatever is done to
  // his other rows; and a cell that shows the archive's first second stands for a start before it.
  Fixture late;
  late.source = Source(0, 450000, 600000);
  same(
      late.Comes(late.Sheet().Remove(2)),
      "off-shift home:17 812500-871000 | 3 rows: 3 unchanged, 0 moved, 0 given, 0 added; 1 removed",
      "A deleted row of a player with shifts outside the archive");
  same(late.Shows(late.Sheet().Remove(2), "home", "17"), "1102250-1160750 1500000-1560000", "They stay");
  same(
      late.Comes(late.Sheet().Set(1, "end", "15")),
      "on home:07 460900-465000 | 4 rows: 3 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end moved in a row whose shift begins before the archive does");
  same(
      late.Comes(late.Sheet().Set(1, "start", "5")),
      "off-span home:07 400300-455000; on home:07 455000-460900 | 4 rows: 3 unchanged, 1 moved, 0 given, 0 added; 0 "
      "removed",
      "A start moved off the archive's first second, which leaves less than the rules keep of a cut");
  same(
      late.Comes(late.Sheet().Set(1, "end", "601")),
      "INVALID_ARGUMENT: line 3, column end: lies past the archive's end, which is at 600 seconds",
      "An end past the archive's");
  same(
      late.Comes(late.Sheet().Add("home", "22", "601", "610")),
      "INVALID_ARGUMENT: line 7, column start: lies past the archive's end, which is at 600 seconds",
      "A start past the archive's end");
  // An archive that begins late in a day's game time and runs past the day: a row past the day is refused.
  Fixture night;
  night.list.players = {Of("home", "17", {{86000000, 86100000}})};
  night.list.periods.clear();
  night.source = Source(0, 85000000, 3600000);
  same(
      night.Comes(night.Sheet().Set(1, "end", "1400")),
      "on home:17 86100000-86400000 | 1 rows: 0 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end at the day's last millisecond");
  same(
      night.Comes(night.Sheet().Set(1, "end", "1401")),
      "INVALID_ARGUMENT: line 3, column end: lies past the day a game's time is held to",
      "An end past the day");
  same(
      late.Comes(late.Sheet().Add("home", "22", "590", "600")),
      "on home:22 1040000-1050000 | 5 rows: 4 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "A row up to the archive's last second");
}

// A row without its id is the written row whose four cells it shows, where no other row is that row; any other
// row without an id is a new shift, whose two cells are whole seconds.
void RowsWithoutTheirIds() {
  const Fixture made;
  // A copy of a row beside the row itself: the row has its id, and the copy is a row that was added.
  same(
      made.Comes(made.Sheet().Add("home", "17", "1200", "1260")),
      "nothing | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed | lines 6 and 9 overlap or touch: the list "
      "shows them as one shift of home:17",
      "A row copied without its id");
  // Two shifts of one player at one time are two rows, and two rows without ids are the two.
  Fixture twice;
  twice.list.players = {Of("home", "17", {{1500000, 1560500}, {1500000, 1560500}})};
  same(
      twice.Comes(
          twice.Sheet().Remove(1).Remove(2).Add("home", "17", "1200", "1261").Add("home", "17", "1200", "1261")),
      "nothing | 2 rows: 2 unchanged, 0 moved, 0 given, 0 added; 0 removed",
      "Two rows that show the same, both without their ids");
  // A row that differs from the written one in its end, in its start, in its number: a new shift, in whole
  // seconds, and the written row is gone.
  same(
      made.Comes(made.Sheet().Remove(2).Add("home", "17", "512", "600")),
      "on home:17 812000-812500; on home:17 871000-900000 | 6 rows: 5 unchanged, 0 moved, 0 given, 1 added; 1 removed",
      "Without its id and with another end");
  same(
      made.Comes(made.Sheet().Remove(2).Add("home", "17", "500", "571")),
      "on home:17 800000-812500 | 6 rows: 5 unchanged, 0 moved, 0 given, 1 added; 1 removed",
      "Without its id and with another start");
  same(
      made.Comes(made.Sheet().Remove(2).Add("home", "71", "512", "571")),
      "off-shift home:17 812500-871000; on home:71 812000-871000 | 6 rows: 5 unchanged, 0 moved, 0 given, 1 added; 1 "
      "removed",
      "Without its id and with another number");
  // And in its side: the other side's player of that number has a row of his own at that time.
  Fixture both;
  both.list.players.push_back(Of("home", "9", {{400000, 470000}}));
  std::swap(both.list.players[3], both.list.players[4]);
  same(
      both.Comes(both.Sheet().Remove(7).Add("home", "9", "100", "170")),
      "off-shift away:9 400000-470000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 1 removed | lines 8 and 9 "
      "overlap or touch: the list shows them as one shift of home:9",
      "Without its id and with the other side");
}

// What is said of a sheet is said sixteen times at most for each kind, and then how many more there are.
void ManyNotes() {
  // One player with twenty shifts of fifty seconds, four minutes apart, in an archive of two hours.
  Fixture many;
  std::vector<std::pair<int64_t, int64_t>> shifts;
  for (int64_t i = 0; i < 20; ++i)
    shifts.push_back({300000 + i * 240000, 300000 + i * 240000 + 50000});
  many.list.players = {Of("home", "07", shifts)};
  many.list.periods.clear();
  many.source = Source(0, 300000, 7200000);
  const auto notes = [&](const Edited& edited) {
    const auto plan = many.Plan(edited.Saved());
    return plan.ok() ? plan->notes : std::vector<std::string>{Said(plan.status())};
  };
  // Every end typed as the minute after its start: H:MM:00.
  const auto minute = [](int64_t row) {
    const int64_t minutes = row * 4 + 1;
    return std::to_string(minutes / 60) + ":" + std::to_string(100 + minutes % 60).substr(1) + ":00";
  };
  Edited minutes = many.Sheet();
  for (int64_t i = 0; i < 20; ++i)
    minutes.Set(i + 1, "end", minute(i));
  auto said = notes(minutes);
  expect(
      said.size() == 17,
      "Twenty times without seconds: sixteen notes and one more, not " + std::to_string(said.size()));
  same(
      said.empty() ? "" : said.front(),
      "line 3, column end: shows hours and minutes without seconds and is read as 60 seconds. A spreadsheet writes "
      "minutes and seconds that way where it takes them for a time of day: if that is what was typed, the time is 1 "
      "second",
      "The first of them");
  same(said.size() < 17 ? "" : said[15].substr(0, 20), "line 18, column end:", "The sixteenth is of the sixteenth row");
  same(said.empty() ? "" : said.back(), "and 4 more times that show hours and minutes without seconds", "The rest");
  // Sixteen of them are sixteen notes and no more.
  Edited sixteen = many.Sheet();
  for (int64_t i = 0; i < 16; ++i)
    sixteen.Set(i + 1, "end", minute(i));
  said = notes(sixteen);
  expect(said.size() == 16 && said.back().rfind("line 18, column end:", 0) == 0, "Sixteen times without seconds");

  // Every row's end moved past the next row's start: nineteen pairs of rows that overlap.
  Edited over = many.Sheet();
  for (int64_t i = 0; i < 19; ++i)
    over.Set(i + 1, "end", std::to_string((i + 1) * 240 + 10));
  said = notes(over);
  expect(
      said.size() == 17, "Nineteen pairs that overlap: sixteen notes and one more, not " + std::to_string(said.size()));
  same(
      said.empty() ? "" : said.front(),
      "lines 3 and 4 overlap or touch: the list shows them as one shift of home:07",
      "The first pair");
  same(said.empty() ? "" : said.back(), "and 3 more pairs of rows that overlap or touch", "The rest of the pairs");

  // A 7 in every row, on a side that has a 7 beside the 07.
  many.roster = Numbers({"07", "7"}, {});
  Edited sevens = many.Sheet();
  for (int64_t i = 0; i < 20; ++i)
    sevens.Set(i + 1, "number", "7");
  said = notes(sevens);
  expect(
      said.size() == 17,
      "Twenty numbers of two players: sixteen notes and one more, not " + std::to_string(said.size()));
  same(
      said.empty() ? "" : said.back(),
      "and 4 more numbers that two players of a side show as",
      "The rest of the numbers");
  const auto plan = many.Plan(sevens.Saved());
  expect(plan.ok() && plan->statements.empty() && plan->unchanged == 20, "And every row is as it was written");

  // The side that has the two numbers is the row's own: away's 7 says nothing of home's 07.
  Fixture sides;
  sides.list.players.push_back(Of("away", "07", {{500000, 560000}}));
  sides.roster = Numbers({"07", "17", "71"}, {"9", "07", "7"});
  const std::string nothing = "nothing | 7 rows: 7 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  same(sides.Comes(sides.Sheet().Set(1, "number", "7")), nothing, "Home's 07 as 7, where away has a 7");
  same(
      sides.Comes(sides.Sheet().Set(7, "number", "7")),
      nothing +
          " | line 9, column number: shows 7, which is how a spreadsheet shows the 07 the row was written with, "
          "and is the number of away:7 too: the row stays a shift of away:07. `correct --give` gives one to "
          "away:7",
      "Away's 07 as 7, where away has a 7");
}

// A time a spreadsheet took for a time of day and wrote back on a twelve-hour clock, and a time that shows
// hours and minutes and no seconds, which is what it makes of minutes and seconds.
void TimesOfDay() {
  const Fixture made;
  const std::string moved = " | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed";
  // 0:08:20 typed comes back as 12:08:20 AM: 500 seconds.
  same(made.Comes(made.Sheet().Set(2, "start", "12:08:20 AM")), "on home:17 800000-812500" + moved, "A time of day");
  same(made.Comes(made.Sheet().Set(2, "start", "12:08:20 am")), "on home:17 800000-812500" + moved, "In small letters");
  same(made.Comes(made.Sheet().Set(2, "start", "12:08:20AM")), "on home:17 800000-812500" + moved, "Without a blank");
  same(made.Comes(made.Sheet().Set(2, "start", "00:08:20")), "on home:17 800000-812500" + moved, "On a day's clock");
  // One o'clock is an hour; past noon it is twelve more, and noon itself is twelve.
  same(
      made.Comes(made.Sheet().Set(4, "end", "12:20:55 AM")),
      "off-span home:17 1555000-1560000" + moved,
      "Twenty minutes and 55 seconds past midnight are 1255 seconds");
  same(
      made.Comes(made.Sheet().Set(4, "end", "01:00:05 AM")),
      "INVALID_ARGUMENT: line 6, column end: lies past the archive's end, which is at 3600 seconds",
      "One in the morning is an hour, which is past the end of an archive of an hour");
  Fixture long_one;
  long_one.source = Source(0, 300000, 86000000);
  const auto at = [&](const char* cell) {
    const auto sheet = ParseSheet(long_one.Sheet().Add("home", "22", "10", cell).Saved());
    return sheet.ok() ? std::to_string(sheet->rows.back().end_s) + (sheet->rows.back().end_without_seconds ? " x" : "")
                      : Said(sheet.status());
  };
  same(at("12:00:05 AM"), "5", "Midnight and five seconds");
  same(at("01:02:03 AM"), "3723", "One in the morning");
  same(at("11:59:59 AM"), "43199", "A second before noon");
  same(at("12:00:01 PM"), "43201", "A second after noon");
  same(at("01:02:03 PM"), "46923", "One in the afternoon");
  same(at("11:59:59 PM"), "86399", "A second before midnight");
  same(at("1:02:03 pm"), "46923", "An hour of one digit, in small letters");
  // Hours and minutes without seconds, each marked as that.
  same(at("12:34:00 PM"), "45240 x", "Noon and 34 minutes");
  same(at("12:45:00 AM"), "2700 x", "A quarter to one in the morning");
  same(at("1:10 PM"), "47400 x", "A time of day without its seconds");
  same(at("12:50 AM"), "3000 x", "Fifty minutes past midnight without its seconds");
  same(at("1:10 AM"), "4200 x", "Ten past one in the morning without its seconds");
  same(at("01:10:00"), "4200 x", "Hours and minutes on a day's clock");
  same(at("83:20:00"), "300000 x", "More hours than a day has");
  same(at("1:10:01"), "4201", "With a second it is a time like any");
  same(at("1:10"), "70", "Two fields are minutes and seconds");
  same(at("4200"), "4200", "Seconds are seconds");
  same(at("1:10:00.0"), "4200 x", "A fraction of zeros changes nothing of it");
  const std::string no_time = std::string("INVALID_ARGUMENT: line 9, column end: ") + kNoTime;
  for (const char* cell :
       {"13:00:00 PM",
        "0:12:34 AM",
        "00:12:34 PM",
        "5 PM",
        "PM",
        "AM",
        "12:34:56 XM",
        "12:34:56 M",
        "12:34:56 AMM",
        "12:34:56  AM",
        "12:34:56 A",
        "12:60:00 AM",
        "1:2:3 AM",
        "12:34:56.5 AM",
        // Minutes alone before the mark, which would be hours if they were read as minutes and seconds.
        "120 PM",
        "90 AM",
        "1PM",
        "M",
        "m",
        " M",
        // A point with nothing after it is no fraction of zeros.
        "754.",
        "12:34.",
        "12:34:56. AM"})
    same(at(cell), no_time, std::string("No time of day: ") + cell);

  // A changed cell of that kind is read as it stands and said: it may be minutes and seconds.
  Fixture hour;
  hour.source = Source(0, 300000, 7200000);
  same(
      hour.Comes(hour.Sheet().Set(4, "end", "01:10:00")),
      "on home:17 1560000-4500000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed | line 6, column end: "
      "shows hours and minutes without seconds and is read as 4200 seconds. A spreadsheet writes minutes and seconds "
      "that way where it takes them for a time of day: if that is what was typed, the time is 70 seconds",
      "An end that shows an hour and ten minutes");
  same(
      hour.Comes(hour.Sheet().Set(1, "start", "12:01:00 AM")),
      "on home:07 360000-400300 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed | line 3, column start: "
      "shows hours and minutes without seconds and is read as 60 seconds. A spreadsheet writes minutes and seconds "
      "that way where it takes them for a time of day: if that is what was typed, the time is 1 second",
      "A start that shows a minute past midnight");
  // With its seconds, or as seconds, it is said nowhere.
  same(
      hour.Comes(hour.Sheet().Set(4, "end", "01:10:01")),
      "on home:17 1560000-4501000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end with its seconds");
  same(
      hour.Comes(hour.Sheet().Set(4, "end", "4200")),
      "on home:17 1560000-4500000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "An end in seconds");
  // More of them than are said one by one.
  Edited many = hour.Sheet();
  for (int i = 0; i < 20; ++i)
    many.Add("home", "22", std::to_string(2000 + 60 * i), "0:" + std::to_string(34 + i) + ":00");
  const auto plan = hour.Plan(many.Saved());
  expect(
      plan.ok() && plan->notes.size() == 17 &&
          plan->notes.back() == "and 4 more times that show hours and minutes without seconds",
      "Twenty such times: " + Planned(plan));
}

void Numbers() {
  Fixture made;
  const std::string nothing = "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  // A spreadsheet shows 07 as 7. Where the side has no 7 that is 07; where it has both, a row that was
  // written for 07 still is 07: an unedited cell is no correction.
  same(made.Comes(made.Sheet().Set(1, "number", "7")), nothing, "07 comes back as 7");
  same(
      made.Comes(made.Sheet().Add("home", "7", "700", "730")),
      "on home:07 1000000-1030000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "A 7 that is added on a side with 07 alone is 07");
  same(
      made.Comes(made.Sheet().Set(2, "number", "7")),
      "off-shift home:17 812500-871000; on home:07 812500-871000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "A shift given to 7 on a side with 07 alone");
  // On a side that has both the cell cannot say which it means. The row stays 07's, and a note says so, since
  // a person who typed the 7 to give the shift away gets nothing of it.
  made.roster = Numbers({"7", "07", "17", "22", "71"}, {"9"});
  same(
      made.Comes(made.Sheet().Set(1, "number", "7")),
      nothing +
          " | line 3, column number: shows 7, which is how a spreadsheet shows the 07 the row was written "
          "with, and is the number of home:7 too: the row stays a shift of home:07. `correct --give` gives one "
          "to home:7",
      "07 comes back as 7 on a side that has both");
  same(made.Comes(made.Sheet()), nothing, "And nothing is said of a 07 that still shows its zero");
  same(
      made.Comes(made.Sheet().Add("home", "7", "700", "730")),
      "on home:7 1000000-1030000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "A 7 that is added on a side with both is 7");
  same(
      made.Comes(made.Sheet().Add("home", "07", "700", "730")),
      "on home:07 1000000-1030000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "And 07 is 07");
  // Nothing puts a zero before a number: 017 and 007 are no numbers, and 09 is none the game knows.
  made.roster = TheRoster();
  same(
      made.Comes(made.Sheet().Set(6, "number", "09")),
      "INVALID_ARGUMENT: line 8, column number: is a number neither the game's roster nor the list has on that side",
      "A zero put before a number");
  same(
      made.Comes(made.Sheet().Add("home", "99", "700", "730")),
      "INVALID_ARGUMENT: line 9, column number: is a number neither the game's roster nor the list has on that side",
      "A number on no roster");
  same(
      made.Comes(made.Sheet().Set(2, "side", "away")),
      "INVALID_ARGUMENT: line 4, column number: is a number neither the game's roster nor the list has on that side",
      "A number of the other side");
  same(
      made.Comes(made.Sheet().Set(2, "number", "12")),
      "INVALID_ARGUMENT: line 4, column number: is a number neither the game's roster nor the list has on that side",
      "A number the other side's roster holds");
  same(
      made.Comes(made.Sheet().Add("away", "12", "700", "730")),
      "on away:12 1000000-1030000 | 7 rows: 6 unchanged, 0 moved, 0 given, 1 added; 0 removed",
      "A number the roster holds and the list does not");
  // A 7 is the side's 07 and no other number that ends in 7: on a side with 17 and neither it is nobody's.
  Fixture plain;
  plain.list.players = {Of("home", "17", {{812500, 871000}}), Of("home", "22", {{900000, 960000}})};
  plain.has_roster = false;
  same(
      plain.Comes(plain.Sheet().Add("home", "7", "700", "730")),
      "INVALID_ARGUMENT: line 5, column number: is a number neither the game's roster nor the list has on that side",
      "A 7 on a side with 17 and 22");
  same(
      plain.Comes(plain.Sheet().Set(2, "number", "2")),
      "INVALID_ARGUMENT: line 4, column number: is a number neither the game's roster nor the list has on that side",
      "A 2 on a side with 22");
  // What is no number at all is said as that, whatever the side has.
  for (const char* cell : {"ua", "u:", "u0", "u10", "uu", "1u", "117", "7a", "-7", "7.5", "", " "})
    same(
        made.Comes(made.Sheet().Set(2, "number", cell)),
        "INVALID_ARGUMENT: line 4, column number: is not a player's number: one or two digits, or u1 to u9",
        std::string("No number: ") + cell);
  // A sweater without a number, in either case.
  made.roster = Numbers({"07", "17", "71", "u1"}, {"9"});
  same(
      made.Comes(made.Sheet().Set(2, "number", "U1")),
      "off-shift home:17 812500-871000; on home:u1 812500-871000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "A shift given to a sweater without a number");
  // Without a roster a number is one the list holds.
  made.has_roster = false;
  same(
      made.Comes(made.Sheet().Set(2, "number", "71")),
      "off-shift home:17 812500-871000; on home:71 812500-871000 | 6 rows: 5 unchanged, 0 moved, 1 given, 0 added; 0 "
      "removed",
      "A game without a roster: a number of the list");
  same(
      made.Comes(made.Sheet().Set(2, "number", "22")),
      "INVALID_ARGUMENT: line 4, column number: is a number neither the game's roster nor the list has on that side",
      "A game without a roster: another number");
}

void WhatIsRefused() {
  const Fixture made;
  const auto refused = [&](const Edited& edited, const std::string& what) {
    same(made.Comes(edited), "INVALID_ARGUMENT: " + what, what);
  };
  for (const char* cell :
       {"abc", "8:3", "1:2:3", "1.5", "754.25", "-5", "+5", "1e3", "", "12:60", "1:00:00:00", "5 s"}) {
    refused(made.Sheet().Set(2, "start", cell), std::string("line 4, column start: ") + kNoTime);
    refused(made.Sheet().Set(3, "end", cell), std::string("line 5, column end: ") + kNoTime);
  }
  for (const char* cell : {"guests", "", "h", "home team"})
    refused(made.Sheet().Set(2, "side", cell), "line 4, column side: is not home or away");
  for (const char* cell : {"", "abc", "007", "123", "u0", "u10", "1.5", "-7", "17a"})
    refused(
        made.Sheet().Set(2, "number", cell),
        "line 4, column number: is not a player's number: one or two digits, or u1 to u9");
  for (const char* cell : {"0", "x", "1.5", "-2", "2b", "1234567890"})
    refused(
        made.Sheet().Set(2, "id", cell),
        "line 4, column id: is not the number a row of the sheet was written with; a row that was added has none");
  refused(
      made.Sheet().Set(3, "id", "2"),
      "line 5, column id: is the row that line 4 is already: a row that was added has none");
  refused(
      made.Sheet().Set(3, "id", "7"),
      "line 5, column id: is no row the sheet was written with: it was written with 6; a row that was added has none");
  refused(made.Sheet().Set(2, "end", "512"), "line 4 ends at or before its start");
  refused(made.Sheet().Set(2, "start", "571"), "line 4 ends at or before its start");
  refused(made.Sheet().Add("home", "22", "700", "700"), "line 9 ends at or before its start");
  refused(made.Sheet().Add("home", "22", "710", "700"), "line 9 ends at or before its start");
  refused(
      made.Sheet().Set(2, "end", "3601"), "line 4, column end: lies past the archive's end, which is at 3600 seconds");
  // The first refusal is the sheet's: nothing is planned of its other rows.
  refused(
      made.Sheet().Remove(5).Set(2, "start", "abc").Add("home", "22", "700", "730"),
      std::string("line 4, column start: ") + kNoTime);

  // What is no sheet, by what it is.
  const auto unread = [&](const std::string& text, const std::string& what) {
    same(Said(ParseSheet(text).status()), "INVALID_ARGUMENT: " + what, what);
  };
  const std::string sheet = made.Printed();
  std::string other = sheet;
  std::replace(other.begin(), other.end(), ',', ';');
  unread(other, "is separated by semicolons: save the sheet as comma-separated values");
  std::replace(other.begin(), other.end(), ';', '\t');
  unread(other, "is separated by tabs: save the sheet as comma-separated values");
  unread(
      "\"hstream-shift-sheet-v1\";\"list=shifts-3\"\n",
      "is separated by semicolons: save the sheet as comma-separated values");
  std::replace(other.begin(), other.end(), '\t', '|');
  const std::string more_than =
      "is no sheet of shifts this build reads: a cell of its first line is more than hstream-shift-sheet-v1, or its "
      "cells are not separated by commas";
  unread(other, more_than);
  unread("hstream-shift-sheet-v10,list=shifts-3\n", more_than);
  // A blank before the name is more than the name: no spreadsheet puts one there.
  unread(" " + sheet, more_than);
  const std::string no_sheet = "is no sheet of shifts: no cell of its first line is hstream-shift-sheet-v1";
  unread("", no_sheet);
  unread("id,side,number,start,end\n1,home,17,512,571\n", no_sheet);
  unread("hstream-shift-sheet-v2,list=shifts-3\n", no_sheet);
  unread("PK\x03\x04 a spreadsheet's own file", no_sheet);
  // The name is looked for in the first line and in no line after it.
  unread("list=shifts-3\nhstream-shift-sheet-v1,list=shifts-3\n", no_sheet);
  const std::string not_text =
      "is not UTF-8 text, and UTF-16 by its look: save the sheet as comma-separated values in UTF-8";
  unread(std::string("\xff\xfeh\0s\0", 6), not_text);
  unread(std::string("\xfe\xff\0h\0s", 6), not_text);
  unread(sheet + std::string(1, '\0'), not_text);
  // The mark of either byte order says it alone, and so does a byte of zero without one.
  unread("\xff\xfe", not_text);
  unread("\xfe\xff", not_text);
  unread("\xff\xfe" + sheet, not_text);
  unread("\xfe\xff" + sheet, not_text);
  unread(std::string("h\0s\0", 4), not_text);
  // A quote after a first cell that began without one is no end of the cell.
  unread("hstream-shift-sheet-v1\",list=shifts-3\n", more_than);
  unread("\"hstream-shift-sheet-v1", "line 1 has a quote that is not closed");
  // A cell in quotes that holds the name and more, which the cells say once they are read.
  for (const char* more :
       {"\"hstream-shift-sheet-v1,list=shifts-3\",x\n",
        "\"hstream-shift-sheet-v1\nlist=shifts-3\"\n",
        "list=shifts-3,\"x,hstream-shift-sheet-v1,y\"\n"})
    unread(more, no_sheet);
  // The first cell alone is a first line that gives nothing, however the line ends.
  for (const char* alone :
       {"hstream-shift-sheet-v1\n",
        "hstream-shift-sheet-v1\r\n",
        "hstream-shift-sheet-v1\r",
        "hstream-shift-sheet-v1",
        "\"hstream-shift-sheet-v1\"\n",
        "\xef\xbb\xbfhstream-shift-sheet-v1\n"})
    unread(alone, "line 1 gives no list: it is not the first line `hstream-shifts sheet` wrote");
  unread("\"hstream-shift-sheet-v1,list=shifts-3\n", "line 1 has a quote that is not closed");
  unread("hstream-shift-sheet-v1,\"list=shifts-3\" x\n", "line 1 has text between a closing quote and the next cell");
  unread(std::string(kMaximumSheetBytes + 1, ' '), "is larger than a sheet of shifts (4194304 bytes at most)");

  // The first line.
  const size_t line_end = sheet.find('\n');
  const std::string first = sheet.substr(0, line_end), rest = sheet.substr(line_end);
  const std::string not_first = " is not the first line `hstream-shifts sheet` wrote: ";
  const auto with_first = [&](const std::string& from, const std::string& to, const std::string& what) {
    std::string changed = first;
    const size_t at = changed.find(from);
    if (at == std::string::npos) {
      expect(false, "the first line holds no " + from);
      return;
    }
    changed.replace(at, from.size(), to);
    unread(changed + rest, what);
  };
  for (const char* name : {"list", "list_sha256", "corrections", "archive", "start_ms", "length_ms", "rows"})
    with_first(
        std::string(",") + name + "=",
        std::string(",not_") + name + "=",
        std::string("line 1 gives no ") + name + ": it is not the first line `hstream-shifts sheet` wrote");
  with_first(",corrections=0", ",corrections=0,corrections=1", "line 1 gives corrections twice");
  with_first(
      ",corrections=0", ",corrections", "line 1, cell 4 is not NAME=VALUE, as the cells of a sheet's first line are");
  with_first("list=shifts-3", "list=two words", "line 1" + not_first + "a sheet is of a list, by the list's name");
  with_first(
      "list=shifts-3",
      "list=" + std::string(256, 'a'),
      "line 1" + not_first + "a sheet is of a list, by the list's name");
  {
    // A name of 255 characters is a list's, though not this game's.
    std::string changed = first;
    changed.replace(changed.find("list=shifts-3"), 13, "list=" + std::string(255, 'a'));
    same(
        Said(made.Plan(changed + rest).status()),
        "FAILED_PRECONDITION: the sheet was written for the list " + std::string(255, 'a') +
            ", and the list to correct is shifts-3",
        "A list's name of 255 characters");
  }
  with_first(kHash, "abc", "line 1" + not_first + "a sheet states its list's SHA-256 as 64 hexadecimal digits");
  with_first(
      "corrections=0",
      "corrections=many",
      "line 1" + not_first + "a sheet states the revision of the game's corrections");
  with_first(
      "corrections=0",
      "corrections=-1",
      "line 1" + not_first + "a sheet states the revision of the game's corrections");
  with_first(
      std::string("archive=") + kArchive,
      "archive=",
      "line 1" + not_first + "a sheet names its archive by the archive's file name, in UTF-8");
  with_first(
      "start_ms=300000",
      "start_ms=300000.5",
      "line 1" + not_first + "a sheet's archive begins within a day of game time");
  with_first(
      "length_ms=3600000", "length_ms=0", "line 1" + not_first + "a sheet's archive has a length, of a day at most");
  with_first(",rows=", ",rows=x", "line 1" + not_first + "rows= is no SHA-256");
  // A cell a later build adds is passed over, and so are empty cells between the others.
  std::string more = first + ",,later=what a later build says," + rest;
  same(made.Comes(Edited(sheet)), Planned(made.Plan(more)), "A cell of the first line this build does not know");
  unread(first + "\n", "holds no line that names its columns: a sheet's second line does");

  // The columns.
  const auto with_header = [&](const std::string& from, const std::string& to, const std::string& what) {
    std::string changed = sheet;
    const size_t at = changed.find(from, line_end);
    changed.replace(at, from.size(), to);
    unread(changed, what);
  };
  for (const char* name : {"id", "side", "number", "start", "end"}) {
    const std::string cell = std::string(name) + ",";
    with_header(
        std::string(name) == "end" ? "end," : cell,
        "other,",
        std::string("line 2 names no column ") + name +
            ": a sheet's second line names id, side, number, start and end");
  }
  with_header("at,shift", "start,shift", "line 2 names the column start twice");
  with_header("at,shift", "ID,shift", "line 2 names the column id twice");
  // The names are read in either case, and the columns the sheet is written with for reading may go.
  std::string capitals = sheet;
  capitals.replace(capitals.find("id,side,number,start,end,at,shift,period,state"), 46, "ID,Side,NUMBER,START,End,,,,");
  same(Planned(made.Plan(capitals)), "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed", "Capitals");
  // A side is read in either case too.
  same(
      made.Comes(made.Sheet().Set(6, "side", "AWAY").Set(1, "side", "Home")),
      "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed",
      "A side in capitals");
  // A row that holds its id and nothing else is a row with nothing in its cells, not a row that is gone; and a
  // row that ends before its last cells is one whose last cells are empty.
  same(
      made.Comes(made.Sheet().Set(3, "side", "").Set(3, "number", "").Set(3, "start", "").Set(3, "end", "")),
      "INVALID_ARGUMENT: line 5, column side: is not home or away",
      "A row with an id alone");
  same(
      Planned(made.Plan(made.Printed().replace(
          made.Printed().find("\n2,home,17,512,571,0:08:32,1,1,detected\n"), 40, "\n2,home,17,512\n"))),
      std::string("INVALID_ARGUMENT: line 4, column end: ") + kNoTime,
      "A row that ends after its start cell");
  same(
      Planned(made.Plan(
          made.Printed().replace(made.Printed().find("\n2,home,17,512,571,0:08:32,1,1,detected\n"), 40, "\n2,home\n"))),
      "INVALID_ARGUMENT: line 4, column number: is not a player's number: one or two digits, or u1 to u9",
      "A row that ends after its side");
  // A row of which none of the five cells holds anything is the person's own.
  same(
      Planned(made.Plan(sheet + ",,,,,a note\n")),
      "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed",
      "A row of notes");
  // More rows than a sheet may have.
  std::string many = sheet;
  for (size_t i = 0; i < kMaximumSheetRows; ++i)
    many += ",home,22,700,730\n";
  unread(many, "holds more rows than a sheet may (65536)");
}

void AnotherListOrOtherCorrections() {
  const Fixture made;
  const auto sheet = ParseSheet(made.Printed());
  if (!sheet.ok()) {
    expect(false, "the sheet reads");
    return;
  }
  const Roster roster = TheRoster();
  const auto with = [&](const SheetGame& game, const ShiftList& list, const Corrections& corrections) {
    return Said(PlanSheet(*sheet, game, list, corrections, kCorrect, &roster, kStamp).status());
  };
  same(with(Game(), made.list, made.corrections), "OK", "The list and the corrections the sheet was written for");
  same(
      with({"shifts-4", kHash, 0}, made.list, made.corrections),
      "FAILED_PRECONDITION: the sheet was written for the list shifts-3, and the list to correct is shifts-4",
      "A sheet of another list");
  same(
      with({"shifts-3", std::string(64, 'b'), 0}, made.list, made.corrections),
      std::string("FAILED_PRECONDITION: the list shifts-3 changed since the sheet was written") + kAgain,
      "The list was made again");
  same(
      with(Game(2), made.list, made.corrections),
      std::string("FAILED_PRECONDITION: the game's corrections changed since the sheet was written, from revision 0 "
                  "to 2") +
          kAgain,
      "The corrections were saved since");
  // What the hashes and the revision do not say is held by the rows themselves: a list that shows other
  // shifts, corrections of that revision that say something else, another rule for a statement, another
  // start of the archive in the first line.
  const std::string rows = std::string(
                               "FAILED_PRECONDITION: the sheet's rows are not the rows this build writes for "
                               "the list and the corrections as they stand") +
      kAgain;
  ShiftList other = made.list;
  other.players[1].shifts[0].end_ms += 1000;
  same(with(Game(), other, made.corrections), rows, "A list of that hash that shows another shift");
  other = made.list;
  other.players[1].shifts[0].start_ms += 1;
  same(with(Game(), other, made.corrections), "OK", "A shift moved inside its second shows the same row");
  Corrections said;
  said.statements = {Stated(StatementKind::kOffShift, "home", "71", 900000, 960000)};
  same(with(Game(), made.list, said), rows, "Corrections of that revision that say something else");
  std::string moved = made.Printed();
  moved.replace(moved.find("start_ms=300000"), 15, "start_ms=301000");
  const auto tampered = ParseSheet(moved);
  same(
      tampered.ok()
          ? Said(PlanSheet(*tampered, Game(), made.list, made.corrections, kCorrect, &roster, kStamp).status())
          : Said(tampered.status()),
      rows,
      "A first line that states another start of the archive");

  // A game's corrections hold so many statements and no more.
  Corrections full;
  for (size_t i = 0; i < kMaximumStatements - 1; ++i) {
    full.statements.push_back(Stated(StatementKind::kOn, "home", "22", 1000000, 1030000));
    full.statements.back().undone = true;
  }
  const auto one = ParseSheet(made.Sheet().Remove(5).Saved());
  const auto two = ParseSheet(made.Sheet().Remove(5).Remove(6).Saved());
  expect(one.ok() && two.ok(), "the two sheets read");
  same(Said(PlanSheet(*one, Game(), made.list, full, kCorrect, &roster, kStamp).status()), "OK", "The last statement");
  same(
      Said(PlanSheet(*two, Game(), made.list, full, kCorrect, &roster, kStamp).status()),
      "FAILED_PRECONDITION: the sheet asks for 2 statements, and the game's corrections hold 4095 of the 4096 a game "
      "may have",
      "One statement too many");
}

// A sheet that is written is one that is read back: it has no more rows and no more bytes than a sheet may.
// What stands of a list has no bound of its own. A list's shifts of one player may overlap, and one cut through
// a pile of them leaves a piece more of each: the tool's test makes such a list and cuts it. Here the shifts
// that stand are given as PrintSheet is given them.
void NoMoreThanASheetHolds() {
  const SheetSource source = Source();
  // One player's shifts of half a second, as many as a sheet may have rows: they are written and read back.
  // One shift more, and no sheet is written.
  EffectiveList most;
  most.players.emplace_back();
  most.players[0].side = "home";
  most.players[0].number = "17";
  const auto of_shifts = [&](size_t shifts) {
    std::vector<EffectiveShift>& stand = most.players[0].shifts;
    for (size_t i = stand.size(); i < shifts; ++i) {
      const int64_t start = 300000 + 1000 * static_cast<int64_t>(i % 3000);
      stand.push_back({static_cast<int>(i) + 1, start, start + 500});
    }
    return PrintSheet(source, ShiftList(), most);
  };
  const auto full = of_shifts(kMaximumSheetRows);
  expect(
      full.ok() && full->rows == kMaximumSheetRows && full->players == 1,
      "A sheet of as many rows as one may have: " + Said(full.status()));
  if (full.ok()) {
    const auto read = ParseSheet(full->text);
    expect(read.ok() && read->rows.size() == kMaximumSheetRows, "It is read back: " + Said(read.status()));
  }
  same(
      Said(of_shifts(kMaximumSheetRows + 1).status()),
      "FAILED_PRECONDITION: the list has 65537 shifts that stand in the archive, and a sheet holds 65536 rows at most",
      "One shift more than a sheet has rows");

  // The same of bytes. A list that keeps its rules comes to the rows first, so these players have numbers
  // longer than any list's, which PrintSheet does not ask about: 28000 rows of more than a hundred bytes, and
  // one row of a player whose number makes the sheet as long as it is wanted.
  EffectiveList wide;
  for (char digit = '1'; digit <= '4'; ++digit) {
    EffectivePlayer player;
    player.side = "home";
    player.number = std::string(100, digit);
    for (int shift = 0; shift < 7000; ++shift) {
      EffectiveShift made;
      made.number = shift + 1;
      made.start_ms = 300000 + 1000 * (shift % 3000);
      made.end_ms = made.start_ms + 500;
      player.shifts.push_back(made);
    }
    wide.players.push_back(player);
  }
  EffectivePlayer last;
  last.side = "away";
  last.shifts.push_back({1, 300000, 300500});
  wide.players.push_back(last);
  const auto of_length = [&](size_t number) {
    wide.players.back().number = std::string(number, '9');
    return PrintSheet(source, ShiftList(), wide);
  };
  const auto one = of_length(1);
  if (!one.ok() || one->text.size() >= kMaximumSheetBytes) {
    expect(false, "the wide sheet is under four megabytes: " + Said(one.status()));
    return;
  }
  const size_t fills = 1 + kMaximumSheetBytes - one->text.size();
  const auto largest = of_length(fills);
  expect(
      largest.ok() && largest->text.size() == kMaximumSheetBytes && largest->rows == 28001,
      "A sheet of as many bytes as one may have: " + Said(largest.status()));
  same(
      Said(of_length(fills + 1).status()),
      "FAILED_PRECONDITION: the list's sheet would be 4194305 bytes, and a sheet holds 4194304 at most",
      "A sheet of one byte more");
}

// The loop that holds a sheet's statements to the rules of a list makes eight rounds, and then gives the sheet
// up. Rows over shifts of one player that overlap in a pile can need more.
void MoreRoundsThanAreMade() {
  // Ten shifts of one player within seventeen seconds, and the second of them dropped before: by the rules
  // that drops three more, of which the statement's span covers half or more, and leaves nothing of the first,
  // whose two pieces are shorter than a cut keeps.
  Fixture pile;
  pile.has_roster = false;
  pile.list.periods.clear();
  pile.list.players = {
      Of("home",
         "7",
         {{322244, 331061},
          {324368, 327496},
          {325185, 329438},
          {325793, 328840},
          {326237, 327839},
          {327649, 329033},
          {328379, 329962},
          {329033, 331267},
          {329481, 332061},
          {329604, 338557}})};
  pile.corrections.revision = 1;
  pile.corrections.statements = {Stated(StatementKind::kOffShift, "home", "7", 324368, 327496)};
  pile.source = Source(1, 300000, 60000);
  const std::string written = pile.Printed();
  same(
      written.substr(written.find('\n') + 1),
      "id,side,number,start,end,at,shift,period,state\n"
      "1,home,7,27,30,0:00:27,5,,detected\n"
      "2,home,7,28,30,0:00:28,6,,detected\n"
      "3,home,7,29,32,0:00:29,7,,detected\n"
      "4,home,7,29,33,0:00:29,8,,detected\n"
      "5,home,7,29,39,0:00:29,9,,detected\n",
      "The sheet of a pile of shifts, four of them dropped");
  // The five rows deleted, and two rows in their place.
  const auto rows = [](Edited sheet, size_t count) {
    sheet.rows.resize(1);
    sheet.Add("home", "7", "27", "37");
    if (count > 1)
      sheet.Add("home", "7", "19", "26");
    return sheet;
  };
  same(
      pile.Comes(rows(pile.Sheet(), 2)),
      "INTERNAL: the sheet's rows cannot be said as corrections that make the list show them",
      "A sheet that needs more rounds than are made");
  // The same two rows in two sheets, one after the other, are said: the first row, and once its statements are
  // the game's, the second beside it.
  for (size_t count = 1; count <= 2; ++count) {
    const auto plan = pile.Plan(rows(pile.Sheet(), count).Saved());
    if (!plan.ok() || plan->statements.empty()) {
      expect(false, "a sheet with " + std::to_string(count) + " of the two rows is said: " + Planned(plan));
      return;
    }
    pile.corrections.statements.insert(
        pile.corrections.statements.end(), plan->statements.begin(), plan->statements.end());
    pile.source.corrections_revision = ++pile.corrections.revision;
  }
  same(
      Spans(Standing(EffectiveShifts(pile.list, pile.corrections, kCorrect))[{"home", "7"}]),
      "319000-326000 327000-337000",
      "What the list shows once the two sheets are applied: the time of the two rows");
}

// The table: for each case the list, the corrections and the sheet's edits, and the time each player has to
// have once the sheet's statements are applied.
void TheTable() {
  using testdata::SheetCaseKind;
  using testdata::SheetCaseRow;
  const size_t count = sizeof(testdata::kSheetCaseRows) / sizeof(testdata::kSheetCaseRows[0]);
  size_t cases = 0, with_statements = 0, statements = 0, unchanged = 0;
  for (size_t begin = 0; begin < count;) {
    size_t end = begin;
    while (end < count && testdata::kSheetCaseRows[end].number == testdata::kSheetCaseRows[begin].number)
      ++end;
    const int number = testdata::kSheetCaseRows[begin].number;
    const std::string name = "case " + std::to_string(number);
    Fixture made;
    made.list = ShiftList();
    made.list.source.kind = "imported";
    made.list.bounds = "stay";
    made.roster = Roster();
    made.corrections.revision = 3;
    bool says_the_same = false;
    std::map<std::pair<std::string, std::string>, std::vector<Span>> wanted;
    for (size_t i = begin; i < end; ++i) {
      const SheetCaseRow& row = testdata::kSheetCaseRows[i];
      switch (row.kind) {
        case SheetCaseKind::archive:
          made.source = Source(3, row.first, row.second);
          break;
        case SheetCaseKind::shift: {
          if (made.list.players.empty() || made.list.players.back().side != row.side ||
              made.list.players.back().number != row.player)
            made.list.players.push_back(Of(row.side, row.player, {}));
          Shift shift;
          shift.start_ms = row.first;
          shift.end_ms = row.second;
          made.list.players.back().shifts.push_back(shift);
          break;
        }
        case SheetCaseKind::said_on:
          made.corrections.statements.push_back(
              Stated(StatementKind::kOn, row.side, row.player, row.first, row.second));
          break;
        case SheetCaseKind::said_off_span:
          made.corrections.statements.push_back(
              Stated(StatementKind::kOffSpan, row.side, row.player, row.first, row.second));
          break;
        case SheetCaseKind::said_off_shift:
          made.corrections.statements.push_back(
              Stated(StatementKind::kOffShift, row.side, row.player, row.first, row.second));
          break;
        case SheetCaseKind::roster:
          (std::string(row.side) == "home" ? made.roster.home : made.roster.away).push_back(Wears(row.player));
          break;
        case SheetCaseKind::same:
          says_the_same = true;
          break;
        case SheetCaseKind::want:
          wanted[{row.side, row.player}].push_back({row.first, row.second});
          break;
        default:
          break;
      }
    }
    // The sheet, and what the case does to it. How it is saved goes round with the cases.
    Edited sheet = made.Sheet();
    for (size_t i = begin; i < end; ++i) {
      const SheetCaseRow& row = testdata::kSheetCaseRows[i];
      const std::string text = row.text;
      if (row.kind == SheetCaseKind::remove) {
        sheet.Remove(row.first);
      } else if (row.kind == SheetCaseKind::set) {
        const size_t equals = text.find('=');
        sheet.Set(row.first, text.substr(0, equals), text.substr(equals + 1));
      } else if (row.kind == SheetCaseKind::add) {
        const size_t blank = text.find(' ');
        sheet.Add(row.side, row.player, text.substr(0, blank), text.substr(blank + 1));
      }
    }
    const auto plan = made.Plan(sheet.Saved(number % 4));
    begin = end;
    ++cases;
    if (!plan.ok()) {
      expect(false, name + ": " + Said(plan.status()));
      continue;
    }
    if (says_the_same) {
      expect(plan->statements.empty(), name + ": a sheet that says what the list says gives " + Planned(plan));
      ++unchanged;
    }
    with_statements += !plan->statements.empty();
    statements += plan->statements.size();
    // Applied through EffectiveShifts, the statements show what the sheet shows.
    Corrections with = made.corrections;
    with.statements.insert(with.statements.end(), plan->statements.begin(), plan->statements.end());
    const EffectiveList shown = EffectiveShifts(made.list, with, kCorrect);
    auto stands = Standing(shown);
    for (const auto& [player, spans] : wanted) {
      same(
          Spans(stands[player]), Spans(spans), name + ": what the list shows of " + player.first + ":" + player.second);
      stands.erase(player);
    }
    for (const auto& [player, spans] : stands)
      expect(spans.empty(), name + ": " + player.first + ":" + player.second + " has " + Spans(spans) + " and no row");
    // And a sheet written of that list comes back without a statement.
    Fixture after = made;
    after.corrections = with;
    after.corrections.revision = 4;
    after.source.corrections_revision = 4;
    const auto again = after.Plan(after.Printed());
    expect(again.ok() && again->statements.empty(), name + ": the sheet of the corrected list gives " + Planned(again));
  }
  // The table is the one the script writes: so many cases, so many of them without a statement.
  expect(cases == 150, "the table holds 150 cases, not " + std::to_string(cases));
  expect(unchanged == 29, "29 of its sheets say what their lists say, not " + std::to_string(unchanged));
  expect(with_statements == cases - unchanged, "every other sheet gives a statement");
  expect(statements > 300, "the table's sheets give " + std::to_string(statements) + " statements");
}
} // namespace

int main() {
  TheSheetThatIsWritten();
  ASheetThatComesBackAsItWas();
  ColumnsThatMoved();
  RowsThatHoldNothing();
  EachKindOfChange();
  WhatTheListThenShows();
  RowsWithoutTheirIds();
  ManyNotes();
  TimesOfDay();
  Numbers();
  WhatIsRefused();
  AnotherListOrOtherCorrections();
  NoMoreThanASheetHolds();
  MoreRoundsThanAreMade();
  TheTable();
  if (ok)
    std::cout << "shift_sheet_test: all passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
