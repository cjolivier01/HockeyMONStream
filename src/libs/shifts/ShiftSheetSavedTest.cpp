// A sheet of shifts as a spreadsheet program gave it back. testdata/sheets holds the sheet this library writes
// for the list below, and the files LibreOffice made of it (README.md there says how, and with which version):
// through its own file formats with its defaults, with every text cell in quotes, with a byte order mark, with
// every cell read the way a typed cell is, and with a person's changes typed into it under two locales. The
// test reads those files. It holds that the sheet in the directory is the one the library writes, that a sheet
// nobody changed gives no statement however it was saved, that the changes a person typed give the statements
// they are, and that the three ways of saving that lose the sheet are refused by name.
//
//   shift_sheet_saved_test DIRECTORY/written.csv    the test
//   shift_sheet_saved_test --written                prints the sheet, for a spreadsheet program to be given
//
// Every player, number and time is made up.
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftSheet.h"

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
// A hash a spreadsheet would read as a number, were the cell not `list_sha256=` and the hash.
constexpr char kHash[] = "12345e6789012345678901234567890123456789012345678901234567890123";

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

// An imported list of six shifts in the first minute of an archive that begins five minutes into the game and
// is an hour long. Five of the bounds lie between two seconds, one number begins with a zero, and one player
// has no number.
ShiftList List() {
  ShiftList list;
  list.source.kind = "imported";
  list.bounds = "stay";
  list.players = {
      Of("home", "07", {{312200, 330000}}),
      Of("home", "17", {{310500, 325250}, {340000, 345750}}),
      Of("home", "22", {{320000, 328400}}),
      Of("away", "9", {{305000, 350001}}),
      Of("away", "u1", {{331500, 336000}})};
  return list;
}
SheetSource Source() {
  SheetSource source;
  source.list_name = "imported-first";
  source.list_sha256 = kHash;
  source.archive_name = "game-a-program_4k_output-with-audio-3.mp4";
  source.archive_start_ms = 300000;
  source.archive_length_ms = 3600000;
  return source;
}

std::string Written() {
  const ShiftList list = List();
  const auto printed = PrintSheet(Source(), list, EffectiveShifts(list, Corrections{}, kCorrect));
  if (!printed.ok()) {
    std::cerr << "FAIL: the sheet is not printed: " << Said(printed.status()) << '\n';
    std::exit(1);
  }
  return printed->text;
}

std::string directory;
std::string File(const std::string& name) {
  std::ifstream file(directory + "/" + name, std::ios::binary);
  if (!file) {
    std::cerr << "FAIL: " << directory << "/" << name << " cannot be read\n";
    std::exit(1);
  }
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

// What comes of a file: its statements in their order, what became of its rows, and its notes; or the refusal.
std::string Comes(const std::string& name) {
  const auto sheet = ParseSheet(File(name));
  if (!sheet.ok())
    return Said(sheet.status());
  const ShiftList list = List();
  const auto plan =
      PlanSheet(*sheet, {Source().list_name, Source().list_sha256, 0}, list, Corrections{}, kCorrect, nullptr, kStamp);
  if (!plan.ok())
    return Said(plan.status());
  std::string text;
  for (const Statement& statement : plan->statements) {
    const char* kind = statement.kind == StatementKind::kOn ? "on"
        : statement.kind == StatementKind::kOffSpan         ? "off-span"
                                                            : "off-shift";
    text += std::string(text.empty() ? "" : "; ") + kind + " " + statement.side + ":" + statement.number + " " +
        std::to_string(statement.start_ms) + "-" + std::to_string(statement.end_ms);
  }
  text += (text.empty() ? "nothing" : std::string()) + " | " + std::to_string(plan->rows) +
      " rows: " + std::to_string(plan->unchanged) + " unchanged, " + std::to_string(plan->moved) + " moved, " +
      std::to_string(plan->given) + " given, " + std::to_string(plan->added) + " added; " +
      std::to_string(plan->removed) + " removed";
  for (const std::string& note : plan->notes)
    text += " | " + note;
  return text;
}

bool Holds(const std::string& text, const std::string& piece) {
  return text.find(piece) != std::string::npos;
}

void TheSheetThatWasGiven() {
  const std::string written = File("written.csv");
  same(written, Written(), "written.csv is the sheet this library writes for the list");
  // What the spreadsheet program was given: the cells it could take for something else.
  expect(Holds(written, std::string(",list_sha256=") + kHash + ","), "The first line holds the hash");
  expect(Holds(written, "\n1,home,07,12,30,0:00:12,1,,imported\n"), "A number that begins with a zero, a time");
  expect(Holds(written, "\n6,away,u1,31,36,0:00:31,1,,imported\n"), "A player without a number");
  same(Comes("written.csv"), "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed", "written.csv");
}

void SavedAndNotChanged() {
  const std::string nothing = "nothing | 6 rows: 6 unchanged, 0 moved, 0 given, 0 added; 0 removed";
  const std::string written = File("written.csv");
  for (const char* name :
       {"libreoffice-ods.csv",
        "libreoffice-xlsx.csv",
        "libreoffice-quoted.csv",
        "libreoffice-bom.csv",
        "libreoffice-detected.csv"}) {
    same(Comes(name), nothing, name);
    // None of them is the file it was given: each is another spelling of it.
    expect(File(name) != written, std::string(name) + " is not written.csv byte for byte");
  }
  // What each spelling is. Through its own formats LibreOffice pads the first line and drops a number's zero.
  const std::string ods = File("libreoffice-ods.csv");
  expect(
      Holds(ods, "rows=") && Holds(ods, ",\nid,side,number,start,end,at,shift,period,state\n"),
      "The first line comes back with an empty cell more");
  expect(Holds(ods, "\n1,home,7,12,30,0:00:12,1,,imported\n"), "07 comes back as 7, its times as they were");
  same(File("libreoffice-xlsx.csv"), ods, "Its two formats give one file");
  expect(
      Holds(File("libreoffice-quoted.csv"), "\n1,\"home\",7,12,30,\"0:00:12\",1,,\"imported\"\n"),
      "Quoted: the text cells, and no number");
  expect(
      File("libreoffice-bom.csv")
              .rfind(
                  "\xef\xbb\xbf"
                  "hstream-shift-sheet-v1,",
                  0) == 0,
      "A byte order mark");
  // Read the way a typed cell is, a time of the reading columns becomes a time of day; the cells that are read
  // back are whole seconds and stay.
  expect(
      Holds(File("libreoffice-detected.csv"), "\n1,home,7,12,30,12:00:12 AM,1,,imported\n"),
      "Every cell detected: the column `at` is a time of day, which nothing reads back");
}

void SavedInAWayThatLosesIt() {
  same(
      Comes("libreoffice-semicolons.csv"),
      "INVALID_ARGUMENT: is separated by semicolons: save the sheet as comma-separated values",
      "Semicolons");
  same(
      Comes("libreoffice-tabs.csv"),
      "INVALID_ARGUMENT: is separated by tabs: save the sheet as comma-separated values",
      "Tabs");
  same(
      Comes("libreoffice-utf16.csv"),
      "INVALID_ARGUMENT: is not UTF-8 text, and UTF-16 by its look: save the sheet as comma-separated values in UTF-8",
      "UTF-16");
}

void WhatAPersonTyped() {
  // typed.csv: the start of the row 2 typed as 0:00:08, the end of the row 3 as 50, the row 4 given to home:17,
  // the row 6 deleted, and a row added for home:07 from 0:00:41 to 0:00:55. The rows 2 and 4 are then one
  // player's and overlap.
  const std::string statements =
      "off-shift home:22 320000-328400; off-shift away:u1 331500-336000; on home:17 308000-310500; "
      "on home:17 325250-328400; on home:07 341000-355000; on home:17 345750-350000"
      " | 6 rows: 2 unchanged, 2 moved, 1 given, 1 added; 1 removed"
      " | lines 4 and 6 overlap or touch: the list shows them as one shift of home:17";
  same(Comes("typed.csv"), statements, "typed.csv, as it was typed");
  same(Comes("libreoffice-typed-en-us.csv"), statements, "Typed into LibreOffice, en-US");
  same(Comes("libreoffice-typed-en-gb.csv"), statements, "Typed into LibreOffice, en-GB");
  // What LibreOffice made of what was typed: a time of day under en-US, two digits an hour under en-GB.
  expect(Holds(File("libreoffice-typed-en-us.csv"), "\n2,home,17,12:00:08 AM,26,"), "en-US: 0:00:08 is 12:00:08 AM");
  expect(Holds(File("libreoffice-typed-en-us.csv"), "\n,home,7,12:00:41 AM,12:00:55 AM"), "en-US: the added row");
  expect(Holds(File("libreoffice-typed-en-gb.csv"), "\n2,home,17,00:00:08,26,"), "en-GB: 0:00:08 is 00:00:08");
  expect(Holds(File("libreoffice-typed-en-gb.csv"), "\n,home,7,00:00:41,00:00:55"), "en-GB: the added row");

  // typed-minutes.csv: the end of the row 3 typed as 0:50, fifty seconds. As it was typed it is fifty seconds. A
  // spreadsheet that takes what is typed for a time of day makes fifty minutes of it, and the sheet says fifty
  // minutes from then on: it is read as it stands, and a note says what it may have been.
  same(
      Comes("typed-minutes.csv"),
      "on home:17 345750-350000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed",
      "typed-minutes.csv, as it was typed");
  const std::string minutes =
      "on home:17 345750-3300000 | 6 rows: 5 unchanged, 1 moved, 0 given, 0 added; 0 removed"
      " | line 5, column end: shows hours and minutes without seconds and is read as 3000 seconds. A spreadsheet "
      "writes minutes and seconds that way where it takes them for a time of day: if that is what was typed, the "
      "time is 50 seconds";
  same(Comes("libreoffice-typed-minutes-en-us.csv"), minutes, "0:50 typed into LibreOffice, en-US");
  same(Comes("libreoffice-typed-minutes-en-gb.csv"), minutes, "0:50 typed into LibreOffice, en-GB");
  expect(Holds(File("libreoffice-typed-minutes-en-us.csv"), "\n3,home,17,40,12:50:00 AM,"), "en-US: 12:50:00 AM");
  expect(Holds(File("libreoffice-typed-minutes-en-gb.csv"), "\n3,home,17,40,00:50:00,"), "en-GB: 00:50:00");
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--written") {
    std::cout << Written();
    return 0;
  }
  if (argc != 2) {
    std::cerr << "usage: shift_sheet_saved_test DIRECTORY/written.csv | --written\n";
    return 2;
  }
  directory = argv[1];
  directory = directory.substr(0, directory.rfind('/'));
  TheSheetThatWasGiven();
  SavedAndNotChanged();
  SavedInAWayThatLosesIt();
  WhatAPersonTyped();
  if (ok)
    std::cout << "OK\n";
  return ok ? 0 : 1;
}
