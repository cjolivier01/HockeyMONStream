// The league's shift rows as a source of shifts. The format is another repository's: HockeyMONWeb's
// `scripts/parse_stats_inputs.py` writes `stats/shift_rows.csv` in `_write_shift_rows_csv`, and the file below
// is typed from one that function wrote for made-up players (five of them, called Skater A to Skater E). What
// is read of it, what is counted and left out, what the roster says of a number, what is refused and by which
// line, and that nothing of a `Player` cell or of an `Import Key` is stored or said.
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftImport.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftRows.h"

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

// What `_write_shift_rows_csv` writes first: the nine columns, in its order.
constexpr char kWrittenHeader[] =
    "Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key";
// The file that function wrote, byte for byte: its lines end in CR LF, a jersey has no zero before it (the
// sheet's 07 is 7), the times are whole seconds, and a shift the sheet gave no video times has two empty cells.
const std::string kWritten = std::string(kWrittenHeader) +
    "\r\n"
    "17,Skater A,1,690,645,512,571,shift_spreadsheet,d9cac27a9c6a1e7d7ddaad1f2d59ba99aa169d57\r\n"
    "17,Skater A,1,900,850,100,161,shift_spreadsheet,871a0afd741672009374c809f0736a11bbe4e12c\r\n"
    "52,Skater C,1,800,750,220,275,shift_spreadsheet,e7927d3eb7bc804a9ee255b17e5d48c171df00c2\r\n"
    "7,Skater B,1,850,800,165,220,shift_spreadsheet,c4bfb12a07ce1a6752abc952f4c05f7453ace422\r\n"
    "9,Skater D,1,750,690,275,340,shift_spreadsheet,63e88619f654f43faf58ed3c447ae3fac277faa1\r\n"
    "17,Skater A,2,900,860,1200,1260,shift_spreadsheet,e810564cc989761825a9c74ec5c90e2e8a3d0d69\r\n"
    "31,Skater E,2,600,550,,,shift_spreadsheet,4d3ccb85e4634ab54005181f1476994c3ca01eff\r\n"
    "7,Skater B,2,720,665,1325,1380,shift_spreadsheet,64f0e5c8e7c512f85144a847dab048ae05caf722\r\n"
    "9,Skater D,3,540,495,,,shift_spreadsheet,c5e225440d09bf995b4dbe8dbbc87fe091bfc17f\r\n";
// Its hash, as `sha256sum` gave it for the written file.
constexpr char kWrittenHash[] = "e42830f6093d41394f26bcac773d58988969578ce9bdc6c38d2472e8736ccafd";

RosterPlayer Wears(const std::string& number, const std::string& scoresheet = "") {
  RosterPlayer player;
  player.number = number;
  player.scoresheet = scoresheet;
  return player;
}
// A roster whose home side wears 07, 17, 22 and 9: the scoresheet lists 07 as 7 and 22 as 52.
Roster TheRoster() {
  Roster roster;
  roster.home = {Wears("07", "7"), Wears("17"), Wears("22", "52"), Wears("9"), Wears("31")};
  roster.away = {Wears("52")};
  return roster;
}

ShiftRowsRequest Home(const Roster* roster = nullptr) {
  ShiftRowsRequest request;
  request.side = "home";
  request.roster = roster;
  return request;
}

// A request for a file whose video seconds are positions in an archive that begins five minutes into the game.
ImportRequest Request(const std::string& text) {
  ImportRequest request;
  request.format = "rows";
  request.text = text;
  request.game_id = "game-a";
  request.created_utc = "2026-12-31T18:04:11Z";
  request.clock = "archive";
  ArchiveRecord archive;
  archive.name = "game-a-program_4k_output-with-audio-3.mp4";
  archive.route = "program_4k";
  archive.start_time_ms = 300000;
  request.archive = archive;
  request.origin_ns = 300000000000;
  request.origin_source = "sidecar";
  return request;
}

std::string Shifts(const ShiftList& list) {
  std::string text;
  for (const Player& player : list.players) {
    text += (text.empty() ? "" : " | ") + player.side + ":" + player.number;
    for (const Shift& shift : player.shifts)
      text += " " + std::to_string(shift.start_ms) + "-" + std::to_string(shift.end_ms);
  }
  return text;
}
std::string Known(const ShiftRowsRead& read) {
  std::string text;
  for (const auto& [listed, worn] : read.known_as)
    text += (text.empty() ? "" : ", ") + listed + " is " + worn;
  return text;
}

// What a file is read as, or the refusal.
std::string Refused(const std::string& text, const Roster* roster = nullptr) {
  const auto read = ReadShiftRows(text, Home(roster));
  return read.ok() ? "read" : Said(read.status());
}
// A file of the writer's columns with these rows, each without its line end.
std::string File(const std::vector<std::string>& rows) {
  std::string text = std::string(kWrittenHeader) + "\r\n";
  for (const std::string& row : rows)
    text += row + "\r\n";
  return text;
}

void TheWritersFile() {
  same(kShiftRowsHeader, kWrittenHeader, "The header as the writer writes it");
  expect(kWritten.compare(0, std::string(kWrittenHeader).size(), kShiftRowsHeader) == 0, "The file begins with it");
  same(json::Sha256Hex(kWritten), kWrittenHash, "The file is the one the writer wrote");

  // Without a roster a jersey is the number worn.
  auto read = ReadShiftRows(kWritten, Home());
  expect(read.ok(), "The writer's file reads: " + Said(read.status()));
  if (!read.ok())
    return;
  same(
      read->table,
      "side,number,start,end\n"
      "home,17,00:08:32.000,00:09:31.000\n"
      "home,17,00:01:40.000,00:02:41.000\n"
      "home,52,00:03:40.000,00:04:35.000\n"
      "home,7,00:02:45.000,00:03:40.000\n"
      "home,9,00:04:35.000,00:05:40.000\n"
      "home,17,00:20:00.000,00:21:00.000\n"
      "\n"
      "home,7,00:22:05.000,00:23:00.000\n",
      "The table: each shift on its row's line, a row that is left out before it as an empty line");
  expect(read->rows == 9 && read->kept == 7 && read->without_video == 2, "Nine rows, seven kept, two without video");
  same(Known(*read), "", "No roster says what a number is known as");

  // The roster knows two of the file's numbers as players who wear another, and says nothing of 31, whose one
  // row has no video times.
  const Roster roster = TheRoster();
  read = ReadShiftRows(kWritten, Home(&roster));
  expect(read.ok() && read->rows == 9 && read->kept == 7 && read->without_video == 2, "The same counts with a roster");
  if (read.ok()) {
    same(Known(*read), "52 is 22, 7 is 07", "What the roster knows the file's numbers as, in the file's order");
    expect(
        read->table.find("home,22,00:03:40.000,00:04:35.000\n") != std::string::npos &&
            read->table.find("home,07,00:02:45.000,00:03:40.000\n") != std::string::npos &&
            read->table.find("home,07,00:22:05.000,00:23:00.000\n") != std::string::npos &&
            read->table.find("home,52,") == std::string::npos && read->table.find("home,7,") == std::string::npos,
        "The players the roster knows by the sheet's numbers: " + read->table);
  }
  // The other side's roster says nothing of this side's numbers.
  ShiftRowsRequest away;
  away.side = "away";
  away.roster = &roster;
  read = ReadShiftRows(kWritten, away);
  expect(read.ok() && Known(*read).empty() && read->table.find("away,52,00:03:40.000") != std::string::npos, "Away");

  // The list of an import: the shifts as clips in game time, and of the file its format and its hash.
  const auto imported = ImportShiftRows(Request(kWritten), Home(&roster));
  expect(imported.ok(), "The writer's file is imported: " + Said(imported.status()));
  if (!imported.ok())
    return;
  const ShiftList& list = imported->list;
  same(
      Shifts(list),
      "home:07 465000-520000 1625000-1680000 | home:9 575000-640000 | home:17 400000-461000 812000-871000 "
      "1500000-1560000 | home:22 520000-575000",
      "The players home first and by number, each player's shifts by time, the archive's start added");
  expect(
      list.bounds == "clip" && list.source.kind == "imported" && list.source.format == "rows" &&
          list.source.sha256 == kWrittenHash && list.game_id == "game-a" && list.created_utc == "2026-12-31T18:04:11Z",
      "An interval is a clip, and the list is of the file that was given");
  expect(
      list.source.archive && list.source.archive->name == "game-a-program_4k_output-with-audio-3.mp4" &&
          list.clock.origin_ns == 300000000000 && list.clock.origin_source == "sidecar",
      "The archive and the clock as the request gave them");
  expect(imported->read.kept == 7 && imported->read.without_video == 2, "What was read comes with the list");
  // Neither a name nor a key is in the list, nor anything else of the two columns.
  const auto printed = PrintShiftList(list);
  expect(printed.ok(), "The list prints: " + Said(printed.status()));
  if (printed.ok())
    for (const char* kept_out : {"Skater", "skater", "d9cac27a", "871a0afd", "shift_spreadsheet", "Import", "Player"})
      expect(printed->find(kept_out) == std::string::npos, std::string("The list holds ") + kept_out);
  // An interval is a stay where the request says so.
  ImportRequest stays = Request(kWritten);
  stays.bounds = "stay";
  const auto as_stays = ImportShiftRows(stays, Home());
  expect(as_stays.ok() && as_stays->list.bounds == "stay", "A request that says what an interval is");
}

void TheHeader() {
  const std::string row = "17,Skater A,1,690,645,512,571,shift_spreadsheet,d9cac27a\n";
  const std::string one = "side,number,start,end\nhome,17,00:08:32.000,00:09:31.000\n";
  const auto table = [](const std::string& text) {
    const auto read = ReadShiftRows(text, Home());
    return read.ok() ? read->table : Said(read.status());
  };
  same(table(std::string(kWrittenHeader) + "\n" + row), one, "Lines that end in LF");
  same(table("\xef\xbb\xbf" + std::string(kWrittenHeader) + "\r\n" + row), one, "A byte order mark");
  // The columns are found by their names: moved, with columns of another name between them, each cell in
  // quotes.
  same(
      table("Import Key,Video Seconds End,Later,Player,Video Seconds,Jersey #\nd9cac27a,571,x,Skater A,512,17\n"),
      one,
      "The columns in another order, fewer of them and one more");
  same(
      table("\"Jersey #\",\"Player\",\"Video Seconds\",\"Video Seconds End\"\r\n"
            "\"17\",\"Skater, A\",\"512\",\"571\"\r\n"),
      one,
      "Every cell in quotes, and a name with a comma");
  same(table(" Jersey # ,Video Seconds\t, Video Seconds End\n17,512,571\n"), one, "Blanks around a name");
  // A column that is missing or has another name is said by the name it should have, and the header's own
  // text is not repeated.
  const std::string columns = std::string(": a file of shift rows has the columns ") + kWrittenHeader;
  same(
      Refused("Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key\n"),
      "INVALID_ARGUMENT: line 1 names no column `Jersey #`" + columns,
      "No jersey column");
  same(
      Refused("Jersey,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key\n"),
      "INVALID_ARGUMENT: line 1 names no column `Jersey #`" + columns,
      "A jersey column of another name");
  same(
      Refused("jersey #,Player,Video Seconds,Video Seconds End\n"),
      "INVALID_ARGUMENT: line 1 names no column `Jersey #`" + columns,
      "A name in small letters is another name");
  same(
      Refused("Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds End,Source,Import Key\n"),
      "INVALID_ARGUMENT: line 1 names no column `Video Seconds`" + columns,
      "No column for the video start");
  same(
      Refused("Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Source,Import Key\n"),
      "INVALID_ARGUMENT: line 1 names no column `Video Seconds End`" + columns,
      "No column for the video end");
  same(
      Refused("Jersey #;Player;Video Seconds;Video Seconds End\n17;Skater A;512;571\n"),
      "INVALID_ARGUMENT: line 1 names no column `Jersey #`" + columns,
      "A file separated by semicolons");
  same(
      Refused("Jersey #,Video Seconds,Video Seconds End,Jersey #\n"),
      "INVALID_ARGUMENT: line 1 names the column `Jersey #` twice",
      "A column twice");
  same(
      Refused("Jersey #,Video Seconds,Video Seconds End,Player,Video Seconds\n"),
      "INVALID_ARGUMENT: line 1 names the column `Video Seconds` twice",
      "Another column twice");
  same(
      Refused(""),
      "INVALID_ARGUMENT: holds no header: a file of shift rows names its columns in its first line",
      "An empty file");
  same(
      Refused("\r\n\r\n"),
      "INVALID_ARGUMENT: holds no header: a file of shift rows names its columns in its first line",
      "A file of empty lines");
  // A header after empty lines is the header, and the rows keep the file's lines.
  same(
      Refused("\n\n" + std::string(kWrittenHeader) + "\n\n17,Skater A,1,690,645,512,,shift_spreadsheet,d9cac27a\n"),
      "INVALID_ARGUMENT: line 5 has one of its two video times and not the other",
      "The file's own line after empty ones");
  same(
      table("\n\n" + std::string(kWrittenHeader) + "\n\n" + row),
      "side,number,start,end\n\n\n\nhome,17,00:08:32.000,00:09:31.000\n",
      "A header on the third line");
  same(
      Refused(std::string(kWrittenHeader) + "\n\"17,Skater A"),
      "INVALID_ARGUMENT: line 2 has a quote that is not closed",
      "A quote");
}

void TheRows() {
  const auto row = [](const std::string& jersey, const std::string& start, const std::string& end) {
    return jersey + ",Skater A,1,690,645," + start + "," + end + ",shift_spreadsheet,d9cac27a";
  };
  // The video cells: whole seconds as the writer writes them, and a time as a person writes one.
  auto read = ReadShiftRows(File({row("17", "0:08:32", "571.5"), row("17", "12:05", "1:02:03.250")}), Home());
  same(
      read.ok() ? read->table : Said(read.status()),
      "side,number,start,end\nhome,17,00:08:32.000,00:09:31.500\nhome,17,00:12:05.000,01:02:03.250\n",
      "Times as seconds and as clock times");
  // Rows without video times are counted and left out, whatever else they hold; a file of nothing else has no
  // shift.
  read = ReadShiftRows(
      File({row("17", "", ""), row("", "", ""), row("no number", " ", "\t"), row("17", "512", "571")}), Home());
  expect(
      read.ok() && read->rows == 4 && read->kept == 1 && read->without_video == 3 &&
          read->table == "side,number,start,end\n\n\n\nhome,17,00:08:32.000,00:09:31.000\n",
      "Three rows without video times: " + (read.ok() ? read->table : Said(read.status())));
  same(
      Said(ImportShiftRows(Request(File({row("17", "", ""), row("9", "", "")})), Home()).status()),
      "INVALID_ARGUMENT: holds no row with its two video times: of its 2 rows none has a place in an archive",
      "A file whose rows all lack their video times");
  same(
      Said(ImportShiftRows(Request(File({row("17", "", "")})), Home()).status()),
      "INVALID_ARGUMENT: holds no row with its two video times: of its 1 row none has a place in an archive",
      "One such row");
  same(
      Said(ImportShiftRows(Request(File({})), Home()).status()),
      "INVALID_ARGUMENT: holds no row with its two video times: of its 0 rows none has a place in an archive",
      "A header alone");
  // What is no shift is refused by its line, and nothing of the row is repeated.
  const std::vector<std::pair<std::string, std::string>> refused = {
      {row("17", "512", ""), "line 3 has one of its two video times and not the other"},
      {row("17", "", "571"), "line 3 has one of its two video times and not the other"},
      {row("17", "soon", "571"), "line 3: the video start is not a time: seconds or [[H:]MM:]SS[.mmm]"},
      {row("17", "-5", "571"), "line 3: the video start is not a time: seconds or [[H:]MM:]SS[.mmm]"},
      {row("17", "512", "9:5"), "line 3: the video end is not a time: seconds or [[H:]MM:]SS[.mmm]"},
      {row("17", "512", "571.2345"), "line 3: the video end is not a time: seconds or [[H:]MM:]SS[.mmm]"},
      {row("17", "571", "571"), "line 3 ends at or before its start"},
      {row("17", "571", "512"), "line 3 ends at or before its start"},
      {row("", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("A7", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("123", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("u1", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("7.0", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("-7", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("7-", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("+7", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
      {row("7 7", "512", "571"), "line 3: the jersey is not a number of one or two digits"},
  };
  for (const auto& [line, what] : refused) {
    const std::string said = Refused(File({row("9", "100", "161"), line}));
    same(said, "INVALID_ARGUMENT: " + what, what);
    expect(said.find("Skater") == std::string::npos && said.find("d9cac27a") == std::string::npos, "No name: " + said);
  }
  // A row with fewer cells than the header has empty ones, and one with more has cells nobody reads.
  same(
      Refused(File({"17,Skater A,1,690,645,512"})),
      "INVALID_ARGUMENT: line 2 has one of its two video times and not the other",
      "A short row");
  same(Refused(File({"17,Skater A,1,690,645"})), "read", "A shorter row has no video times");
  same(Refused(File({row("17", "512", "571") + ",more,and more"})), "read", "A long row");

  // A roster that knows two players of the side by one number of the file cannot say whose the row is; one
  // that knows two by a number the file does not have is not asked.
  Roster roster;
  roster.home = {Wears("22", "52"), Wears("25", "52"), Wears("4", "9"), Wears("17", "17")};
  same(
      Refused(File({row("17", "512", "571"), row("52", "600", "660")}), &roster),
      "INVALID_ARGUMENT: line 3: the roster knows two players by that number on the scoresheet, home:22 and home:25: "
      "`hstream-shifts roster GAME --known-as scoresheet` says which one it is",
      "Two players known by one number of the file");
  read = ReadShiftRows(
      File({row("17", "512", "571"), row("9", "600", "660"), row("9", "700", "760"), row("4", "800", "860")}),
      Home(&roster));
  expect(read.ok(), "Two players known by a number the file lacks: " + Said(read.status()));
  if (read.ok()) {
    // 9 on the sheet is the player who wears 4; 4 on the sheet is whoever wears 4, who is the same player; and
    // a player the roster knows by the number he wears is said nowhere.
    same(Known(*read), "9 is 4", "A number said once, and not where it is the number worn");
    same(
        read->table,
        "side,number,start,end\nhome,17,00:08:32.000,00:09:31.000\nhome,4,00:10:00.000,00:11:00.000\n"
        "home,4,00:11:40.000,00:12:40.000\nhome,4,00:13:20.000,00:14:20.000\n",
        "The sheet's number and the number worn");
  }
  // Every digit is a jersey's, zero among them.
  read = ReadShiftRows(File({row("0", "512", "571"), row("10", "600", "660"), row("00", "700", "760")}), Home());
  expect(read.ok(), "Jerseys with a zero: " + Said(read.status()));
  if (read.ok())
    same(
        read->table,
        "side,number,start,end\nhome,0,00:08:32.000,00:09:31.000\nhome,10,00:10:00.000,00:11:00.000\n"
        "home,00,00:11:40.000,00:12:40.000\n",
        "0, 10 and 00 are three numbers");
  // What the roster knows a number of the file as is said once, whatever stands between two rows of it.
  roster.home = {Wears("22", "52"), Wears("07", "7")};
  read = ReadShiftRows(
      File({row("52", "512", "571"), row("7", "600", "660"), row("52", "700", "760"), row("7", "800", "860")}),
      Home(&roster));
  expect(read.ok(), "A number in several rows: " + Said(read.status()));
  if (read.ok())
    same(Known(*read), "52 is 22, 7 is 07", "Each once, in the order the file first has them");
  // A number one player wears and the scoresheet lists another under is the other's: what the roster says of
  // the scoresheet is what was asked.
  roster.home = {Wears("52"), Wears("22", "52")};
  read = ReadShiftRows(File({row("52", "512", "571"), row("22", "600", "660")}), Home(&roster));
  expect(read.ok(), "A number that is worn and known: " + Said(read.status()));
  if (read.ok()) {
    same(Known(*read), "52 is 22", "The player the scoresheet lists under it");
    same(
        read->table,
        "side,number,start,end\nhome,22,00:08:32.000,00:09:31.000\nhome,22,00:10:00.000,00:11:00.000\n",
        "Both rows are his: the sheet's 22 is whoever wears 22");
  }
  same(
      Said(ReadShiftRows(kWritten, ShiftRowsRequest{}).status()),
      "INVALID_ARGUMENT: the rows of a file of shift rows are one side's: home or away",
      "No side");
}

void TheImport() {
  // The video seconds are positions in an archive: on game time they are not imported.
  ImportRequest on_game_time = Request(kWritten);
  on_game_time.clock = "game";
  on_game_time.archive.reset();
  same(
      Said(ImportShiftRows(on_game_time, Home()).status()),
      "INVALID_ARGUMENT: the video seconds of shift rows are positions in an archive: the import names the archive",
      "Game time");
  ImportRequest no_archive = Request(kWritten);
  no_archive.archive.reset();
  same(
      Said(ImportShiftRows(no_archive, Home()).status()),
      "INVALID_ARGUMENT: times that are positions in an archive need that archive and its start",
      "No archive");
  same(
      Said(ImportShiftRows(Request(std::string(kMaximumImportBytes + 1, ' ')), Home()).status()),
      "INVALID_ARGUMENT: is larger than a file of shifts (4194304 bytes at most)",
      "A file that is too large");
  // What a list may hold is the import's to say, and it says it by the file's own line: the 257th shift of
  // a player stands on line 258, and the row on line 2 has no video times.
  std::vector<std::string> rows = {"17,Skater A,1,690,645,,,shift_spreadsheet,d9cac27a"};
  for (int i = 0; i < 256; ++i)
    rows.push_back("17,Skater A,1,690,645," + std::to_string(10 * i) + "," + std::to_string(10 * i + 5) + ",x,y");
  rows.push_back("9,Skater D,1,690,645,,,x,y");
  rows.push_back("9,Skater D,1,690,645,100,161,x,y");
  expect(ImportShiftRows(Request(File(rows)), Home()).ok(), "As many shifts as a player may have");
  rows.push_back("17,Skater A,1,690,645,5000,5005,x,y");
  same(
      Said(ImportShiftRows(Request(File(rows)), Home()).status()),
      "INVALID_ARGUMENT: line 261 is one shift more than a player may have (256): home:17",
      "One shift more than a player may have, by the file's line");
  // A time past a day of game time, likewise.
  same(
      Said(ImportShiftRows(
               Request(File({"9,Skater D,1,690,645,100,161,x,y", "17,Skater A,1,1,2,86300,86390,x,y"})), Home())
               .status()),
      "INVALID_ARGUMENT: line 3 is past a day of game time",
      "A video time past the day");
}
} // namespace

int main() {
  TheWritersFile();
  TheHeader();
  TheRows();
  TheImport();
  if (ok)
    std::cout << "shift_rows_test: all passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
