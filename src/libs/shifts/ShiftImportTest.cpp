// Shift lists from a table, from one player's list of times and from a detector's document. Every game, player,
// number and time here is made up; SOMEBODY stands where a sheet holds a person's name.
#include <unistd.h>

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftImport.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"

using namespace hm::shifts;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

// A request for a file whose times are game time.
ImportRequest Game(const std::string& format, const std::string& text) {
  ImportRequest request;
  request.format = format;
  request.text = text;
  request.game_id = "game-a";
  request.created_utc = "2026-12-29T03:12:45Z";
  request.clock = "game";
  return request;
}
// The same for times that are positions in an archive that begins five minutes into the game.
ImportRequest Archive(const std::string& format, const std::string& text) {
  ImportRequest request = Game(format, text);
  request.clock = "archive";
  ArchiveRecord archive;
  archive.name = "game-a-program_4k_output-with-audio-3.mp4";
  archive.route = "program_4k";
  archive.size = 16000000000;
  archive.start_time_ms = 300000;
  request.archive = archive;
  request.origin_ns = 300000000000;
  request.origin_source = "launch.start-time-ns";
  return request;
}

// What an import refuses, as one line.
std::string Refused(const ImportRequest& request) {
  const auto list = ImportShifts(request);
  return list.ok() ? "imported" : Said(list.status());
}
std::string Refused(const std::string& format, const std::string& text) {
  return Refused(Game(format, text));
}

// A player's shifts as one line: start-end pairs in milliseconds.
std::string Shifts(const Player& player) {
  std::string text = player.side + ":" + player.number + (player.role.empty() ? "" : " " + player.role);
  for (const Shift& shift : player.shifts)
    text += " " + std::to_string(shift.start_ms) + "-" + std::to_string(shift.end_ms);
  return text;
}
std::string Shifts(const ShiftList& list) {
  std::string text;
  for (const Player& player : list.players)
    text += (text.empty() ? "" : " | ") + Shifts(player);
  return text;
}

void Tables() {
  // A table as a sheet exports it: a header that names the columns in any order and in any case, a column of
  // names and one of notes that are not read, quoted cells that hold the separator, times as seconds and as
  // clock times, a comment, an empty line, a row that leaves its optional cells out.
  const std::string table =
      "Player,Side,Number,Start,End,Notes,Confidence,Inferred,Reads\n"
      "\"SOMEBODY, A.\",home,17,812.5,00:14:31,\"left early, SOMEBODY said\",0.93,false,7\n"
      "# the second period\n"
      "\n"
      "SOMEBODY B,away,07,5,1:05,,,,\n"
      "\"SOMEBODY \"\"C\"\"\",home,17,0:18:22,0:19:20.500,,0.41,true,0\n"
      "SOMEBODY D,home,u1,100,160\n"
      "SOMEBODY E,home,4,1500,1560,x,1,1,12\n";
  const auto imported = ImportShifts(Game("table", table));
  expect(imported.ok(), "A table must be imported: " + Said(imported.status()));
  if (imported.ok()) {
    const ShiftList& list = *imported;
    expect(
        Shifts(list) ==
            "home:4 1500000-1560000 | home:17 812500-871000 1102000-1160500 | home:u1 100000-160000 | "
            "away:07 5000-65000",
        "The players of a table stand home first, by number, each player's shifts by time: " + Shifts(list));
    const Player& seventeen = list.players[1];
    expect(
        seventeen.shifts[0].confidence == 0.93 && !seventeen.shifts[0].inferred && seventeen.shifts[0].reads == 7 &&
            seventeen.shifts[1].confidence == 0.41 && seventeen.shifts[1].inferred && seventeen.shifts[1].reads == 0 &&
            list.players[0].shifts[0].confidence == 1.0 && list.players[0].shifts[0].inferred &&
            list.players[0].shifts[0].reads == 12 && list.players[3].shifts[0].confidence == 1.0 &&
            !list.players[3].shifts[0].inferred && !list.players[3].shifts[0].reads && !list.players[2].shifts[0].reads,
        "The optional columns are read where a row fills them, and a confidence is 1 where it gives none");
    expect(
        list.bounds == "stay" && list.game_id == "game-a" && list.created_utc == "2026-12-29T03:12:45Z" &&
            list.source.kind == "imported" && list.source.format == "table" &&
            list.source.sha256 == json::Sha256Hex(table) && !list.source.archive && !list.clock.origin_ns &&
            list.clock.origin_source.empty() && !list.play && list.periods.empty() && list.play_source.empty() &&
            list.unnamed.empty() && !list.home && !list.away,
        "An import of game times says what it is and names no archive and no clock");
    // No column but the named ones is read: no name and no note is in the list.
    const auto text = PrintShiftList(list);
    expect(
        text.ok() && text->find("SOMEBODY") == std::string::npos && text->find("left early") == std::string::npos &&
            text->find("Notes") == std::string::npos,
        "A column that holds names is never stored");
  }

  // The whole document of the smallest table, with its times as positions in an archive: the archive's start
  // is added to each, and the list names the archive and where its start was read.
  const auto small = ImportShifts(Archive("table", "side\tnumber\tstart\tend\nhome\t17\t512.5\t9:31\n"));
  const auto printed = small.ok() ? PrintShiftList(*small) : absl::StatusOr<std::string>(small.status());
  const std::string document =
      "{\n"
      "  \"schema\" : \"hstream-shifts-v1\",\n"
      "  \"created_utc\" : \"2026-12-29T03:12:45Z\",\n"
      "  \"game_id\" : \"game-a\",\n"
      "  \"bounds\" : \"stay\",\n"
      "  \"clock\" : {\n"
      "    \"origin_ns\" : 300000000000,\n"
      "    \"origin_source\" : \"launch.start-time-ns\"\n"
      "  },\n"
      "  \"source\" : {\n"
      "    \"kind\" : \"imported\",\n"
      "    \"format\" : \"table\",\n"
      "    \"sha256\" : \"" +
      json::Sha256Hex("side\tnumber\tstart\tend\nhome\t17\t512.5\t9:31\n") +
      "\",\n"
      "    \"archive\" : {\n"
      "      \"name\" : \"game-a-program_4k_output-with-audio-3.mp4\",\n"
      "      \"route\" : \"program_4k\",\n"
      "      \"size\" : 16000000000,\n"
      "      \"start_time_ms\" : 300000\n"
      "    }\n"
      "  },\n"
      "  \"players\" : [\n"
      "    {\n"
      "      \"side\" : \"home\",\n"
      "      \"number\" : \"17\",\n"
      "      \"shifts\" : [\n"
      "        {\n"
      "          \"start_ms\" : 812500,\n"
      "          \"end_ms\" : 871000,\n"
      "          \"confidence\" : 1.0,\n"
      "          \"inferred\" : false\n"
      "        }\n"
      "      ]\n"
      "    }\n"
      "  ]\n"
      "}\n";
  expect(
      printed.ok() && *printed == document,
      "The smallest table must be imported as this document:\n" + (printed.ok() ? *printed : Said(printed.status())));
  // Without a start of its own the list's clock begins at the archive's start.
  ImportRequest no_origin = Archive("table", "side,number,start,end\nhome,17,0,1\n");
  no_origin.origin_ns = 1;
  no_origin.origin_ns.reset();
  no_origin.origin_source = "person";
  const auto typed = ImportShifts(no_origin);
  expect(
      typed.ok() && typed->clock.origin_ns == 300000000000 && typed->clock.origin_source == "person",
      "An archive's start is the list's origin");
  // With one, the origin is the list's to the nanosecond, and the archive's start is what moves the times.
  ImportRequest finer = Archive("table", "side,number,start,end\nhome,17,0,1\n");
  finer.origin_ns = 300000999999;
  const auto fine = ImportShifts(finer);
  expect(
      fine.ok() && fine->clock.origin_ns == 300000999999 && Shifts(*fine) == "home:17 300000-301000",
      "A list's origin is kept as it was found");

  // Separators and line ends: tabs where the header holds one, else commas; either system's line end; a byte
  // order mark before the header; blanks around a cell.
  const std::string expected = "home:17 10000-20000 | away:4 30000-40000";
  for (const std::string& same : std::vector<std::string>{
           "side,number,start,end\nhome,17,10,20\naway,4,30,40\n",
           "side,number,start,end\r\nhome,17,10,20\r\naway,4,30,40\r\n",
           "side,number,start,end\nhome,17,10,20\naway,4,30,40",
           "\xef\xbb\xbfside,number,start,end\nhome,17,10,20\naway,4,30,40\n",
           "side\tnumber\tstart\tend\nhome\t17\t10\t20\naway\t4\t30\t40\n",
           " side , number , start , end \n home , 17 , 10 , 20 \n away , 4 , 30 , 40 \n",
           "\"side\",\"number\",\"start\",\"end\"\n\"home\",\"17\",\"10\",\"20\"\n\"away\" , \"4\" ,\"30\",\"40\"\n",
           "SIDE,Number,START,End\nhome,17,10,20\naway,4,30,40\n",
           "end,start,number,side\n20,10,17,home\n40,30,4,away\n",
           "x,side,y,number,z,start,end,w\n1,home,2,17,3,10,20,4\n1,away,2,4,3,30,40\n",
           "\n# a table\nside,number,start,end\n\n  \t \nhome,17,10,20\n  # between rows\naway,4,30,40\n\n",
           "side,number,start,end,confidence,inferred,reads\naway,4,30,40\nhome,17,10,20,,,\n",
           "side,number,start,end\naway,4,0:30,00:00:40.000\nhome,17,00:10,20.0\n",
       }) {
    const auto list = ImportShifts(Game("table", same));
    expect(
        list.ok() && Shifts(*list) == expected,
        "A table written another way must be the same list: " + (list.ok() ? Shifts(*list) : Said(list.status())));
  }
  // The optional cells at their edges: a confidence of nothing and of everything, written each way it can be;
  // inferred in its four words; a count of nothing and of nine digits.
  const auto edges = ImportShifts(Game(
      "table",
      "side,number,start,end,confidence,inferred,reads\n"
      "home,1,0,10,0,0,0\n"
      "home,2,0,10,1,1,999999999\n"
      "home,3,0,10,00,false,007\n"
      "home,4,0,10,01,true,\n"
      "home,5,0,10,0.000000001,,\n"
      "home,6,0,10,1.000000000,,\n"
      "home,7,0,10,0.999999999,,\n"
      "home,8,0,10,1.0,,\n"));
  expect(edges.ok(), "The optional cells at their edges must be imported: " + Said(edges.status()));
  if (edges.ok()) {
    const auto& players = edges->players;
    const auto of = [&](size_t i) { return players[i].shifts[0]; };
    expect(
        players.size() == 8 && of(0).confidence == 0.0 && !of(0).inferred && of(0).reads == 0 &&
            of(1).confidence == 1.0 && of(1).inferred && of(1).reads == 999999999 && of(2).confidence == 0.0 &&
            !of(2).inferred && of(2).reads == 7 && of(3).confidence == 1.0 && of(3).inferred && !of(3).reads &&
            of(4).confidence == 0.000000001 && of(5).confidence == 1.0 && of(6).confidence == 0.999999999 &&
            of(7).confidence == 1.0,
        "The optional cells are read at their edges");
    expect(of(0).start_ms == 0 && of(0).end_ms == 10000, "A shift can begin at the game's first millisecond");
  }
  // The order of a side's players: by the number as a number, a zero before it second, the sweaters without a
  // number last.
  const auto ordered = ImportShifts(Game(
      "table",
      "side,number,start,end\n"
      "home,u2,0,1\nhome,10,0,1\nhome,7,0,1\nhome,07,0,1\nhome,u1,0,1\nhome,00,0,1\nhome,0,0,1\nhome,17,0,1\n"
      "home,99,0,1\nhome,9,0,1\nhome,u9,0,1\nhome,1,0,1\nhome,20,0,1\nhome,19,0,1\naway,u1,0,1\naway,2,0,1\n"));
  expect(ordered.ok(), "Players in any order must be imported: " + Said(ordered.status()));
  if (ordered.ok()) {
    std::string order;
    for (const Player& player : ordered->players)
      order += (order.empty() ? "" : " ") + player.side.substr(0, 1) + player.number;
    expect(
        order == "h0 h00 h1 h07 h7 h9 h10 h17 h19 h20 h99 hu1 hu2 hu9 a2 au1",
        "The players of a side stand by number: " + order);
  }
  // A header with a tab is a table of tabs, in which a comma is part of a cell.
  expect(
      Refused("table", "side\tnumber\tstart\tend\nhome,17\t10\t20\t30\n") ==
          "INVALID_ARGUMENT: line 2: the side is not home or away",
      "A comma is no separator in a table of tabs");

  // What a table refuses, each row by its line. A cell that cannot be read is not repeated.
  const std::string header = "side,number,start,end,confidence,inferred,reads\n";
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"home,17,10,20\nHome,17,30,40\n", "line 3: the side is not home or away"},
      {",17,10,20\n", "line 2: the side is not home or away"},
      {"SOMEBODY,17,10,20\n", "line 2: the side is not home or away"},
      {"home,17 SOMEBODY,10,20\n", "line 2: the number is not a player's number: one or two digits, or u1 to u9"},
      {"home,,10,20\n", "line 2: the number is not a player's number: one or two digits, or u1 to u9"},
      {"home,117,10,20\n", "line 2: the number is not a player's number: one or two digits, or u1 to u9"},
      {"home,#17,10,20\n", "line 2: the number is not a player's number: one or two digits, or u1 to u9"},
      {"home,17,SOMEBODY,20\n", "line 2: the start is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,,20\n", "line 2: the start is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,10.0005,20\n", "line 2: the start is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,-10,20\n", "line 2: the start is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,10,2O\n", "line 2: the end is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,10\n", "line 2: the end is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond"},
      {"home,17,20,10\n", "line 2 ends at or before its start"},
      {"home,17,10,20\n\n# x\nhome,17,10,10\n", "line 5 ends at or before its start"},
      {"home,17,10,24:00:00.001\n", "line 2 is past a day of game time"},
      {"home,17,24:00:00.001,24:00:01\n", "line 2 is past a day of game time"},
      {"home,17,10,20,high\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,1.5\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,.5\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,0.\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,-0.5\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,1e0\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,93%\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,0.9300000000\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,001\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,000\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,0.5/\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,0.5:\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,/\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,:\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,1.000000001\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,2\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,10\n", "line 2: the confidence is not a number from 0 to 1"},
      {"home,17,10,20,,maybe\n", "line 2: inferred is not true or false"},
      {"home,17,10,20,,TRUE\n", "line 2: inferred is not true or false"},
      {"home,17,10,20,,,many\n", "line 2: reads is not a count"},
      {"home,17,10,20,,,-1\n", "line 2: reads is not a count"},
      {"home,17,10,20,,,1.5\n", "line 2: reads is not a count"},
      {"home,17,10,20,,,1234567890\n", "line 2: reads is not a count"},
      {"home,17,10,20,,,,extra\n", "line 2 has more cells than the header names columns"},
      {"SOMEBODY, A.,home,17,10,20\n", "line 2: the side is not home or away"},
      {"home,17,10,20,,,,SOMEBODY, A.\n", "line 2 has more cells than the header names columns"},
      // Two quotes inside a quoted cell are one quote, which no cell that is read may hold.
      {"home,\"1\"\"7\",10,20\n", "line 2: the number is not a player's number: one or two digits, or u1 to u9"},
      {"\"ho\"\"me\",17,10,20\n", "line 2: the side is not home or away"},
      {"home,\"17,10,20\n", "line 2 has a quote that is not closed"},
      {"home,\"17\"x,10,20\n", "line 2 has a quote that is not closed"},
      {"home,17,10,20\naway,\"4\n", "line 3 has a quote that is not closed"},
  };
  for (const auto& [rows, said] : refused)
    expect(
        Refused("table", header + rows) == "INVALID_ARGUMENT: " + said,
        "A row that cannot be read must be refused by its line: " + said + ", not " + Refused("table", header + rows));
  for (const auto& [rows, said] : refused)
    expect(
        Refused("table", header + rows).find("SOMEBODY") == std::string::npos,
        "A refusal must not repeat a cell: " + said);
  // The header.
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"", "holds no header: a table names its columns in its first line"},
      {"\n# nothing\n \n", "holds no header: a table names its columns in its first line"},
      {"number,start,end\n17,10,20\n",
       "line 1 names no column side: a table's header names side, number, start and end"},
      {"side,start,end\n", "line 1 names no column number: a table's header names side, number, start and end"},
      {"side,number,end\n", "line 1 names no column start: a table's header names side, number, start and end"},
      {"# a table\n\nside,number,start\n",
       "line 3 names no column end: a table's header names side, number, start and end"},
      {"home,17,10,20\naway,4,30,40\n",
       "line 1 names no column side: a table's header names side, number, start and end"},
      {"side,number,start,end,side\n", "line 1 names the column side twice"},
      {"side,number,start,end,Reads,reads\n", "line 1 names the column reads twice"},
      {"side,number,\"start,end\n", "line 1 has a quote that is not closed"},
      {"side,number,start,end\n", "holds no shift"},
      {"side,number,start,end\n# none\n", "holds no shift"},
      {"side;number;start;end\nhome;17;10;20\n",
       "line 1 names no column side: a table's header names side, number, start and end"},
  };
  for (const auto& [text, said] : headers)
    expect(
        Refused("table", text) == "INVALID_ARGUMENT: " + said,
        "A table without its header must be refused: " + said + ", not " + Refused("table", text));

  // The limits: 256 shifts a player and 64 players a side, and one more of either by the line that brings it.
  std::string many = "side,number,start,end\n";
  for (int i = 0; i < 256; ++i)
    many += "home,17," + std::to_string(i * 10) + "," + std::to_string(i * 10 + 5) + "\n";
  const auto full = ImportShifts(Game("table", many));
  expect(
      full.ok() && full->players.size() == 1 && full->players[0].shifts.size() == 256,
      "A player's 256 shifts are imported");
  expect(
      Refused("table", many + "away,4,1,2\nhome,17,5000,5005\n") ==
          "INVALID_ARGUMENT: line 259 is one shift more than a player may have (256): home:17",
      "The 257th shift of a player is refused by its line: " +
          Refused("table", many + "away,4,1,2\nhome,17,5000,5005\n"));
  std::string crowd = "side,number,start,end\n";
  for (int i = 0; i < 64; ++i)
    crowd += "away," + std::to_string(i) + ",10,20\n";
  const auto side = ImportShifts(Game("table", crowd + "home,64,10,20\naway,7,30,40\n"));
  expect(side.ok() && side->players.size() == 65, "A side's 64 players are imported, and more shifts of them");
  expect(
      Refused("table", crowd + "away,64,10,20\n") ==
          "INVALID_ARGUMENT: line 66 is of more players than a side may have (64)",
      "The 65th player of a side is refused by its line: " + Refused("table", crowd + "away,64,10,20\n"));
  // Positions in an archive: its start is added, and a time that then passes a day is refused.
  const auto shifted = ImportShifts(Archive("table", "side,number,start,end\nhome,17,23:54:59,23:55:00\n"));
  expect(
      shifted.ok() && Shifts(*shifted) == "home:17 86399000-86400000",
      "A position in an archive is game time by the archive's start");
  expect(
      Refused(Archive("table", "side,number,start,end\nhome,17,23:54:59,23:55:00.001\n")) ==
          "INVALID_ARGUMENT: line 2 is past a day of game time",
      "With the archive's start a time can pass a day");
  // A file of more than four megabytes is something else.
  expect(
      Refused("table", "side,number,start,end\nhome,17,10,20\n#" + std::string(kMaximumImportBytes, 'x')) ==
          "INVALID_ARGUMENT: is larger than a file of shifts (4194304 bytes at most)",
      "A file above the largest size is refused");
  expect(
      Refused("table", "side,number,start,end\nhome,17,10,20\n#" + std::string(kMaximumImportBytes - 37, 'x')) ==
          "imported",
      "A file of the largest size is imported");
}

void Times() {
  // One player's list, as the tool that cuts ranges takes it: a start and an end a line.
  ImportRequest request =
      Archive("times", "00:00:01 00:00:02\n# the second shift\n\n  \t\n00:02.5\t00:00:03\r\n3.25 3.5\n");
  request.player = PlayerKey{"home", "17"};
  const auto imported = ImportShifts(request);
  expect(imported.ok(), "A list of times must be imported: " + Said(imported.status()));
  if (imported.ok())
    expect(
        Shifts(*imported) == "home:17 301000-302000 302500-303000 303250-303500" && imported->bounds == "clip" &&
            imported->source.format == "times" &&
            imported->source.archive->name == "game-a-program_4k_output-with-audio-3.mp4" &&
            imported->clock.origin_ns == 300000000000,
        "The lines of a list of times are one player's clips: " + Shifts(*imported));
  // Lines out of order are put in order, and lines that overlap stay as they are: they are cut as they stand.
  request.text = "10 20\n5 15\n5 12\n30 40\n";
  const auto overlapping = ImportShifts(request);
  expect(
      overlapping.ok() && Shifts(*overlapping) == "home:17 305000-312000 305000-315000 310000-320000 330000-340000",
      "Lines are ordered by their start: " + (overlapping.ok() ? Shifts(*overlapping) : Said(overlapping.status())));
  // What an interval is can be said: a list of stays.
  request.bounds = "stay";
  const auto stays = ImportShifts(request);
  expect(stays.ok() && stays->bounds == "stay", "A list of times can be a list of stays");
  request.bounds = "";
  // Game time needs no archive.
  ImportRequest game = Game("times", "0:13:32.5 0:14:31\n");
  game.player = PlayerKey{"away", "u1"};
  const auto direct = ImportShifts(game);
  expect(
      direct.ok() && Shifts(*direct) == "away:u1 812500-871000" && !direct->source.archive,
      "Game times are taken as they are");

  // The player is the request's: without one, or with one that is none, nothing is imported.
  game.player.reset();
  expect(
      Refused(game) == "INVALID_ARGUMENT: a list of times is one player's: the import names the player",
      "A list of times needs its player");
  game.player = PlayerKey{"home", "117"};
  expect(
      Refused(game) == "INVALID_ARGUMENT: a list of times is one player's: the import names the player",
      "A player has a number");
  game.player = PlayerKey{"left", "17"};
  expect(
      Refused(game) == "INVALID_ARGUMENT: a list of times is one player's: the import names the player",
      "A player has a side");
  game.player = PlayerKey{"home", "17"};
  const std::string not_a_range =
      " is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55";
  for (const auto& [text, said] : std::vector<std::pair<std::string, std::string>>{
           {"00:00:01 00:00:02\n\nSOMEBODY 00:00:03\n", "line 3" + not_a_range},
           {"00:00:01 00:00:02 00:00:01.5\n", "line 1" + not_a_range},
           {"# first\n00:00:01\n", "line 2" + not_a_range},
           {"00:00:01 00:00:02 # shift 1\n", "line 1" + not_a_range},
           {"1 2\n1,5 3\n", "line 2" + not_a_range},
           {"1:60 2:00\n", "line 1" + not_a_range},
           {"1 2.0005\n", "line 1" + not_a_range},
           {"home 17\n", "line 1" + not_a_range},
           {"00:00:01 00:00:02\n00:00:03 00:00:02\n", "line 2 ends at or before its start"},
           {"1 1\n", "line 1 ends at or before its start"},
           {"1 24:00:00.001\n", "line 1 is past a day of game time"},
           {"", "holds no shift"},
           {"# no times\n\n", "holds no shift"},
       }) {
    game.text = text;
    expect(
        Refused(game) == "INVALID_ARGUMENT: " + said,
        "A list of times that cannot be read must be refused by its line: " + said + ", not " + Refused(game));
    expect(Refused(game).find("SOMEBODY") == std::string::npos, "A refusal must not repeat the line");
  }
  std::string many;
  for (int i = 0; i < 257; ++i)
    many += std::to_string(i * 10) + " " + std::to_string(i * 10 + 5) + "\n";
  game.text = many;
  expect(
      Refused(game) == "INVALID_ARGUMENT: line 257 is one shift more than a player may have (256): home:17",
      "The 257th line is refused");
}

// The document a detector writes: teams called A and B, times in seconds of the archive, a report a team.
const char kDocument[] = R"json({
  "game": "a-game-of-some-name", "clock": "archive_seconds", "solver": "made-up-1.0",
  "teams": {
    "A": {"told_apart_by": "a made-up rule", "skaters": ["5", "17"], "goalies_not_predicted": ["31"],
          "discovered_not_on_roster": [{"number": "21", "stock_looks": 37, "segments_with_two_looks": 9, "explained_by_listed": 0.12}],
          "listed_but_replaced": ["75"], "never_read": ["99"]},
    "B": {"told_apart_by": "a made-up rule", "skaters": ["8"], "goalies_not_predicted": [], "discovered_not_on_roster": [],
          "listed_but_replaced": [], "never_read": []},
    "colour": {"labelled_A": 2071, "fitted": true, "chest_Lab_A": [45.4, -2.1, 24.4]}
  },
  "players": [
    {"team": "B", "number": "8", "shifts": [], "candidates": []},
    {"team": "A", "number": "17", "not_on_the_roster": true,
     "shifts": [{"start": 512.0, "end": 571.0, "confidence": 0.93, "inferred": false, "reads": 7, "review": false, "votes": 2.8, "posterior": 0.91},
                {"start": 242.0, "end": 317.0, "confidence": 0.657, "inferred": true, "reads": 0, "review": true, "votes": 2.0, "posterior": 0.866}],
     "candidates": [{"start": 600.0, "end": 612.0, "decoder": "presence", "confidence": 0.349, "reads": 0, "posterior": 0.775},
                    {"start": 184.0, "end": 242.0, "decoder": "paths", "confidence": 0.339, "reads": 1, "posterior": 0.188}]},
    {"team": "A", "number": "5", "shifts": [{"start": 0.0, "end": 58.0, "confidence": 0.976, "inferred": false, "reads": 15}], "candidates": []}
  ],
  "unnamed": [{"team": "A", "start": 7.0, "end": 26.0, "slots": 1}, {"team": "B", "start": 40.0, "end": 70.0, "slots": 2},
              {"number": "11", "start": 100.0, "end": 160.0, "reads": 6}],
  "play": [[7.01, 70.47], [100.1, 181.38]],
  "periods": [[7.01, 994.39], [1086.89, 2436.13]],
  "decoders": ["lineup", "paths", "presence"],
  "notes": "a note of SOMEBODY's that is not kept"
})json";

ImportRequest Detected(const std::string& text = kDocument) {
  ImportRequest request = Archive("list", text);
  request.teams = {{"A", "home"}, {"B", "away"}};
  return request;
}

// The detector's document with one piece of its text replaced.
std::string Changed(const std::string& from, const std::string& to) {
  std::string text = kDocument;
  const size_t at = text.find(from);
  if (at == std::string::npos)
    return "the test's document has no " + from;
  text.replace(at, from.size(), to);
  return Refused(Detected(text));
}

// A detector's document whose candidates stand at other places than a list has them. Its players are away 5,
// home 30 and home 7, and a list's are home 7, home 30 and away 5; home 7's candidates begin at 50 and then at
// 41, and a list has them by their starts. `first` and `last` are the JSON of two decoders: of away 5's
// candidate, which is players[0].candidates[0] here and players[2].candidates[0] in a list, and of home 7's
// second, which is players[2].candidates[1] here and players[0].candidates[0] in a list.
std::string Unordered(const std::string& first, const std::string& last) {
  return "{\"clock\": \"archive_seconds\", \"players\": ["
         "{\"team\": \"B\", \"number\": \"5\", \"shifts\": [{\"start\": 10, \"end\": 20}], "
         "\"candidates\": [{\"start\": 50, \"end\": 60, \"decoder\": " +
      first +
      ", \"confidence\": 0.5}]}, "
      "{\"team\": \"A\", \"number\": \"30\", \"shifts\": [{\"start\": 10, \"end\": 20}]}, "
      "{\"team\": \"A\", \"number\": \"7\", \"shifts\": [{\"start\": 30, \"end\": 40}], "
      "\"candidates\": [{\"start\": 50, \"end\": 60, \"decoder\": \"lineup\", \"confidence\": 0.5}, "
      "{\"start\": 41, \"end\": 45, \"decoder\": " +
      last + ", \"confidence\": 0.5}]}]}";
}

void Documents() {
  const auto imported = ImportShifts(Detected());
  expect(imported.ok(), "A detector's document must be imported: " + Said(imported.status()));
  if (imported.ok()) {
    const ShiftList& list = *imported;
    // Teams A and B are the sides the person gave them; times are the archive's seconds, made game time by
    // its start, exactly; the goalie is a player of that role without a shift.
    expect(
        Shifts(list) == "home:5 300000-358000 | home:17 542000-617000 812000-871000 | home:31 goalie | away:8",
        "A document's players stand as a table's: " + Shifts(list));
    const Player& seventeen = list.players[1];
    expect(
        seventeen.shifts[0].confidence == 0.657 && seventeen.shifts[0].inferred && seventeen.shifts[0].reads == 0 &&
            seventeen.shifts[0].votes == 2.0 && seventeen.shifts[0].posterior == 0.866 &&
            seventeen.shifts[1].confidence == 0.93 && seventeen.shifts[1].votes == 2.8 &&
            seventeen.shifts[1].posterior == 0.91 && !list.players[0].shifts[0].votes &&
            !list.players[0].shifts[0].posterior && list.players[0].shifts[0].reads == 15,
        "A shift keeps what the detector says of it: its confidence, its reads, its votes and its posterior");
    expect(
        seventeen.candidates.size() == 2 && seventeen.candidates[0].start_ms == 484000 &&
            seventeen.candidates[0].end_ms == 542000 && seventeen.candidates[0].decoder == "paths" &&
            seventeen.candidates[0].confidence == 0.339 && seventeen.candidates[0].reads == 1 &&
            seventeen.candidates[0].posterior == 0.188 && seventeen.candidates[1].decoder == "presence" &&
            seventeen.candidates[1].start_ms == 900000,
        "A player's candidates are kept, in the order of their starts");
    expect(
        list.unnamed.size() == 3 && list.unnamed[0].side == "home" && list.unnamed[0].start_ms == 307000 &&
            list.unnamed[0].end_ms == 326000 && list.unnamed[0].empty_places == 1 && list.unnamed[1].side == "away" &&
            list.unnamed[1].empty_places == 2 && list.unnamed[2].side.empty() && list.unnamed[2].number == "11" &&
            list.unnamed[2].reads == 6 && !list.unnamed[2].empty_places,
        "What was not named keeps its side, or its number, and its empty places");
    expect(
        list.play && list.play->size() == 2 && (*list.play)[0].start_ms == 307010 && (*list.play)[0].end_ms == 370470 &&
            (*list.play)[1].start_ms == 400100 && (*list.play)[1].end_ms == 481380 && list.play_source == "imported" &&
            list.periods.size() == 2 && list.periods[0].number == 1 && list.periods[0].start_ms == 307010 &&
            list.periods[0].end_ms == 1294390 && list.periods[1].number == 2 && list.periods[1].end_ms == 2736130,
        "Play and periods are converted to the millisecond, the periods numbered in their order");
    expect(
        list.home && list.home->decided_by == "a made-up rule" && list.home->discovered.size() == 1 &&
            list.home->discovered[0].number == "21" && list.home->discovered[0].looks == 37 &&
            list.home->discovered[0].segments == 9 && list.home->discovered[0].explained == 0.12 &&
            list.home->replaced == std::vector<std::string>{"75"} &&
            list.home->never_read == std::vector<std::string>{"99"} && !list.home->sweater_rgb &&
            !list.home->matched_numbers && list.away && list.away->decided_by == "a made-up rule" &&
            list.away->discovered.empty() && list.away->replaced.empty(),
        "A team's report is kept under its side");
    expect(
        list.bounds == "stay" && list.source.format == "list" && list.source.sha256 == json::Sha256Hex(kDocument) &&
            list.source.archive->start_time_ms == 300000 && list.clock.origin_source == "launch.start-time-ns",
        "A document's list says what it was imported from");
    // The detector's own name for the game and its note are not kept, and nothing of the colour model.
    const auto text = PrintShiftList(list);
    expect(
        text.ok() && text->find("SOMEBODY") == std::string::npos &&
            text->find("a-game-of-some-name") == std::string::npos && text->find("made-up-1.0") == std::string::npos &&
            text->find("Lab") == std::string::npos && text->find("review") == std::string::npos,
        "What a list has no member for is not kept");
    // And the list reads back as a list.
    expect(text.ok() && ParseShiftList(*text).ok(), "An imported document is a list that is read");
  }

  // The sides are the person's to give: the other way round, the same players are the other side's.
  ImportRequest swapped = Detected();
  swapped.teams = {{"A", "away"}, {"B", "home"}};
  const auto other = ImportShifts(swapped);
  expect(
      other.ok() &&
          Shifts(*other) == "home:8 | away:5 300000-358000 | away:17 542000-617000 812000-871000 | away:31 goalie" &&
          other->away->never_read == std::vector<std::string>{"99"} && other->unnamed[0].side == "away",
      "The teams' sides are as the person states them: " + (other.ok() ? Shifts(*other) : Said(other.status())));
  // No guess is made: a document whose teams are A and B is not imported without their sides.
  ImportRequest sideless = Detected();
  sideless.teams.clear();
  expect(
      Refused(sideless) == "INVALID_ARGUMENT: players[0].team names a team the import was given no side for",
      "Without the teams' sides nothing is imported: " + Refused(sideless));
  ImportRequest half = Detected();
  half.teams = {{"A", "home"}};
  expect(
      Refused(half) == "INVALID_ARGUMENT: players[0].team names a team the import was given no side for",
      "Each team needs its side");
  // A document whose teams are named home and away needs none.
  std::string named = kDocument;
  for (const auto& [from, to] :
       std::vector<std::pair<std::string, std::string>>{{"\"A\"", "\"home\""}, {"\"B\"", "\"away\""}})
    for (size_t at = named.find(from); at != std::string::npos; at = named.find(from, at + to.size()))
      named.replace(at, from.size(), to);
  ImportRequest plain = Detected(named);
  plain.teams.clear();
  const auto same = ImportShifts(plain);
  expect(
      same.ok() && imported.ok() && Shifts(*same) == Shifts(*imported) && same->home &&
          same->home->never_read == std::vector<std::string>{"99"},
      "Teams named home and away are the sides: " + Said(same.status()));
  // What the person gives has to be a side for each team, once.
  for (const auto& teams : std::vector<std::vector<std::pair<std::string, std::string>>>{
           {{"A", "home"}, {"B", "home"}}, {{"A", "home"}, {"A", "away"}}}) {
    ImportRequest twice = Detected();
    twice.teams = teams;
    expect(
        Refused(twice) == "INVALID_ARGUMENT: each team is given one side, and each side one team",
        "A side is one team's");
  }
  for (const auto& teams :
       std::vector<std::vector<std::pair<std::string, std::string>>>{{{"A", "left"}, {"B", "away"}}, {{"", "home"}}}) {
    ImportRequest wrong = Detected();
    wrong.teams = teams;
    expect(Refused(wrong) == "INVALID_ARGUMENT: a team is given the side home or away", "A side is home or away");
  }

  // The clock the document declares has to be the clock the person stated.
  ImportRequest game = Detected();
  game.clock = "game";
  game.archive.reset();
  expect(
      Refused(game) ==
          "INVALID_ARGUMENT: clock: the document's times are archive_seconds, and the import was told --clock game",
      "A document of archive times is not imported as game times: " + Refused(game));
  std::string on_game_clock = kDocument;
  on_game_clock.replace(on_game_clock.find("archive_seconds"), 15, "game_seconds");
  expect(
      Refused(Detected(on_game_clock)) ==
          "INVALID_ARGUMENT: clock: the document's times are game_seconds, and the import was told --clock archive",
      "A document of game times is not imported as archive times");
  game.text = on_game_clock;
  const auto direct = ImportShifts(game);
  expect(
      direct.ok() &&
          Shifts(*direct) == "home:5 0-58000 | home:17 242000-317000 512000-571000 | home:31 goalie | away:8" &&
          !direct->source.archive && !direct->clock.origin_ns,
      "A document of game times is imported as it stands: " + (direct.ok() ? Shifts(*direct) : Said(direct.status())));

  // What a document refuses, each by its member. A text that cannot be read is not repeated.
  const std::string time = " is not a time in seconds, to the millisecond";
  const std::string number = " is not a player's number: one or two digits, or u1 to u9";
  const std::vector<std::vector<std::string>> refused = {
      {"\"clock\": \"archive_seconds\"", "\"clock\": \"frames\"", "clock must be archive_seconds or game_seconds"},
      {"\"clock\": \"archive_seconds\"", "\"clock\": 1", "clock must be text of at most 64 bytes"},
      {"\"clock\": \"archive_seconds\",", "", "clock is missing"},
      {"\"players\": [", "\"more\": [", "players is missing"},
      {"\"players\": [", "\"players\": 7, \"more\": [", "players must be a list"},
      {"{\"team\": \"B\", \"number\": \"8\"", "7, {\"team\": \"B\", \"number\": \"8\"", "players[0] must be an object"},
      {"{\"team\": \"B\", \"number\": \"8\"",
       "{\"team\": \"C\", \"number\": \"8\"",
       "players[0].team names a team the import was given no side for"},
      {"{\"team\": \"B\", \"number\": \"8\"",
       "{\"team\": 2, \"number\": \"8\"",
       "players[0].team must be text of at most 64 bytes"},
      {"{\"team\": \"B\", \"number\": \"8\"", "{\"number\": \"8\"", "players[0].team is missing"},
      {"\"number\": \"17\"", "\"number\": \"17 SOMEBODY\"", "players[1].number" + number},
      {"\"number\": \"17\"", "\"number\": 17", "players[1].number must be text of at most 64 bytes"},
      {"\"number\": \"17\",", "", "players[1].number is missing"},
      {"\"number\": \"5\", \"shifts\"",
       "\"number\": \"17\", \"shifts\"",
       "players[2].number is of a player the document already holds"},
      {"\"number\": \"8\", \"shifts\": [], ", "\"number\": \"8\", ", "players[0].shifts is missing"},
      {"\"number\": \"8\", \"shifts\": []", "\"number\": \"8\", \"shifts\": {}", "players[0].shifts must be a list"},
      {"\"number\": \"8\", \"shifts\": []",
       "\"number\": \"8\", \"shifts\": [5]",
       "players[0].shifts[0] must be an object"},
      {"{\"start\": 512.0,", "{", "players[1].shifts[0].start is missing"},
      {"\"start\": 512.0", "\"start\": \"00:08:32\"", "players[1].shifts[0].start must be a number from 0 to 86400000"},
      {"\"start\": 512.0", "\"start\": -1", "players[1].shifts[0].start must be a number from 0 to 86400000"},
      {"\"start\": 512.0", "\"start\": 512.0005", "players[1].shifts[0].start" + time},
      {"\"end\": 571.0", "\"end\": 571.00049", "players[1].shifts[0].end" + time},
      {"\"end\": 571.0", "\"end\": 512.0", "players[1].shifts[0].end is at or before its start"},
      {"\"end\": 571.0", "\"end\": 86100.001", "players[1].shifts[0].end is past a day of game time"},
      {"\"end\": 571.0", "\"end\": 86400001", "players[1].shifts[0].end must be a number from 0 to 86400000"},
      {"\"end\": 571.0", "\"end\": -0.5", "players[1].shifts[0].end must be a number from 0 to 86400000"},
      {"\"start\": 512.0", "\"start\": 86400001", "players[1].shifts[0].start must be a number from 0 to 86400000"},
      {"\"confidence\": 0.93", "\"confidence\": 1.5", "players[1].shifts[0].confidence must be a number from 0 to 1"},
      {"\"confidence\": 0.93",
       "\"confidence\": \"high\"",
       "players[1].shifts[0].confidence must be a number from 0 to 1"},
      {"\"inferred\": false, \"reads\": 7",
       "\"inferred\": 0, \"reads\": 7",
       "players[1].shifts[0].inferred must be true or false"},
      {"\"reads\": 7", "\"reads\": -1", "players[1].shifts[0].reads must be a whole number from 0 to 1099511627776"},
      {"\"reads\": 7", "\"reads\": 7.5", "players[1].shifts[0].reads must be a whole number from 0 to 1099511627776"},
      {"\"votes\": 2.8", "\"votes\": 17", "players[1].shifts[0].votes must be a number from 0 to 16"},
      {"\"posterior\": 0.91", "\"posterior\": 1.01", "players[1].shifts[0].posterior must be a number from 0 to 1"},
      {"\"candidates\": [{\"start\": 600.0",
       "\"candidates\": 5, \"x\": [{\"start\": 600.0",
       "players[1].candidates must be a list"},
      {"{\"start\": 600.0, \"end\": 612.0",
       "{\"start\": 612.0, \"end\": 612.0",
       "players[1].candidates[0].end is at or before its start"},
      {"\"decoder\": \"presence\", ", "", "players[1].candidates[0].decoder is missing"},
      {"\"decoder\": \"presence\", \"confidence\": 0.349",
       "\"decoder\": \"presence\"",
       "players[1].candidates[0].confidence is missing"},
      {"\"decoder\": \"paths\", \"confidence\": 0.339",
       "\"decoder\": \"paths\", \"confidence\": 2",
       "players[1].candidates[1].confidence must be a number from 0 to 1"},
      // A fault of a row is said of the document's member, at the document's place: the list puts its players in
      // another order than the document has them, and a player's candidates in the order of their starts, in
      // which `paths` comes before `presence`.
      {"\"decoder\": \"paths\"",
       "\"decoder\": \"The Paths Decoder\"",
       "players[1].candidates[1].decoder must name the decoder that showed it"},
      {"\"decoder\": \"presence\"",
       "\"decoder\": \"" + std::string(33, 'd') + "\"",
       "players[1].candidates[0].decoder must be text of at most 32 bytes"},
      {"\"decoder\": \"presence\", \"confidence\": 0.349, \"reads\": 0",
       "\"decoder\": \"presence\", \"confidence\": 0.349, \"reads\": 1099511627777",
       "players[1].candidates[0].reads must be a whole number from 0 to 1099511627776"},
      {"\"inferred\": false, \"reads\": 7",
       "\"inferred\": false, \"reads\": 1099511627777",
       "players[1].shifts[0].reads must be a whole number from 0 to 1099511627776"},
      {"{\"team\": \"A\", \"start\": 7.0",
       "{\"team\": \"C\", \"start\": 7.0",
       "unnamed[0].team names a team the import was given no side for"},
      {"{\"number\": \"11\", \"start\": 100.0", "{\"start\": 100.0", "unnamed[2].number is missing"},
      {"{\"number\": \"11\", \"start\": 100.0",
       "{\"number\": \"eleven\", \"start\": 100.0",
       "unnamed[2].number" + number},
      {"\"end\": 26.0, \"slots\": 1", "\"end\": 7.0, \"slots\": 1", "unnamed[0].end is at or before its start"},
      {"\"end\": 26.0, \"slots\": 1",
       "\"end\": 26.0, \"slots\": 0",
       "unnamed[0].slots must be a whole number from 1 to 9"},
      {"\"end\": 160.0, \"reads\": 6",
       "\"end\": 160.0, \"reads\": \"6\"",
       "unnamed[2].reads must be a whole number from 0 to 1099511627776"},
      {"\"unnamed\": [{", "\"unnamed\": 5, \"x\": [{", "unnamed must be a list"},
      {"[7.01, 70.47]", "[7.01, 70.47, 1]", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "[7.01]", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "7.01", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "[\"7.01\", 70.47]", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "[7.01, \"70.47\"]", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "[7.01, null]", "play[0] must be two times: a start and an end"},
      {"[7.01, 70.47]", "[7.0105, 70.47]", "play[0][0]" + time},
      {"[7.01, 70.47]", "[70.47, 7.01]", "play[0][1] is at or before its start"},
      {"[100.1, 181.38]", "[100.1, 181.3805]", "play[1][1]" + time},
      {"[100.1, 181.38]", "[60.0, 181.38]", "play[1][0] must not be before the end of the stretch before it"},
      {"\"play\": [[", "\"play\": {}, \"x\": [[", "play must be a list"},
      {"[1086.89, 2436.13]", "[1086.89]", "periods[1] must be two times: a start and an end"},
      {"[1086.89, 2436.13]", "[1086.89, 2436.1301]", "periods[1][1]" + time},
      {"[1086.89, 2436.13]",
       "[900.0, 2436.13]",
       "periods[1].start_ms must not be before the end of the period before it"},
      {"\"teams\": {", "\"teams\": 5, \"x\": {", "teams must be an object"},
      {"\"A\": {\"told_apart_by\"", "\"A\": 5, \"x\": {\"told_apart_by\"", "teams.A must be an object"},
      {"\"A\": {\"told_apart_by\": \"a made-up rule\"",
       "\"A\": {\"told_apart_by\": 5",
       "teams.A.told_apart_by must be text of at most 1024 bytes"},
      {"\"A\": {\"told_apart_by\": \"a made-up rule\"",
       "\"A\": {\"told_apart_by\": \"two\\nlines\"",
       "teams.A.told_apart_by must be a line of at most 256 characters"},
      {"\"A\": {\"told_apart_by\": \"a made-up rule\"",
       "\"A\": {\"told_apart_by\": \"" + std::string(257, 'x') + "\"",
       "teams.A.told_apart_by must be a line of at most 256 characters"},
      {"\"A\": {\"told_apart_by\": \"a made-up rule\"",
       "\"A\": {\"told_apart_by\": \"a rule\\u007f\"",
       "teams.A.told_apart_by must be a line of at most 256 characters"},
      {"\"A\": {\"told_apart_by\": \"a made-up rule\"",
       "\"A\": {\"told_apart_by\": \"a rule\\u001f\"",
       "teams.A.told_apart_by must be a line of at most 256 characters"},
      {"[{\"number\": \"21\"", "[{\"number\": \"121\"", "teams.A.discovered_not_on_roster[0].number" + number},
      {"\"stock_looks\": 37",
       "\"stock_looks\": 1099511627777",
       "teams.A.discovered_not_on_roster[0].stock_looks must be a whole number from 0 to 1099511627776"},
      {"\"segments_with_two_looks\": 9",
       "\"segments_with_two_looks\": 1099511627777",
       "teams.A.discovered_not_on_roster[0].segments_with_two_looks must be a whole number from 0 to 1099511627776"},
      {"\"segments_with_two_looks\": 9",
       "\"segments_with_two_looks\": -1",
       "teams.A.discovered_not_on_roster[0].segments_with_two_looks must be a whole number from 0 to 1099511627776"},
      {"\"stock_looks\": 37",
       "\"stock_looks\": -1",
       "teams.A.discovered_not_on_roster[0].stock_looks must be a whole number from 0 to 1099511627776"},
      {"\"explained_by_listed\": 0.12",
       "\"explained_by_listed\": 12",
       "teams.A.discovered_not_on_roster[0].explained_by_listed must be a number from 0 to 1"},
      {"\"listed_but_replaced\": [\"75\"]",
       "\"listed_but_replaced\": [\"SOMEBODY\"]",
       "teams.A.listed_but_replaced[0]" + number},
      {"\"listed_but_replaced\": [\"75\"]",
       "\"listed_but_replaced\": [75]",
       "teams.A.listed_but_replaced[0] must be text of at most 64 bytes"},
      {"\"never_read\": [\"99\"]", "\"never_read\": \"99\"", "teams.A.never_read must be a list"},
      {"\"never_read\": [\"99\"]", "\"never_read\": [\"99\", \"x9\"]", "teams.A.never_read[1]" + number},
      {"\"goalies_not_predicted\": [\"31\"]",
       "\"goalies_not_predicted\": [\"17\"]",
       "teams.A.goalies_not_predicted names a number the document gives shifts"},
      {"\"goalies_not_predicted\": [\"31\"]",
       "\"goalies_not_predicted\": [\"g31\"]",
       "teams.A.goalies_not_predicted[0]" + number},
      {"\"goalies_not_predicted\": []",
       "\"goalies_not_predicted\": [\"8\"]",
       "teams.B.goalies_not_predicted names a number the document gives shifts"},
  };
  for (const auto& row : refused)
    expect(
        Changed(row[0], row[1]) == "INVALID_ARGUMENT: " + row[2],
        "A document that cannot be read must be refused by its member: " + row[2] + ", not " + Changed(row[0], row[1]));
  for (const auto& row : refused)
    expect(
        Changed(row[0], row[1]).find("SOMEBODY") == std::string::npos,
        "A refusal must not repeat the document: " + row[2]);
  // A candidate's decoder is named by a word, and the reader asks that of the row where the document has it.
  // In a document whose candidates stand at other places than a list has them, the fault is said at the
  // document's place.
  const auto unordered = ImportShifts(Detected(Unordered("\"paths\"", "\"presence\"")));
  expect(
      unordered.ok() && Shifts(*unordered) == "home:7 330000-340000 | home:30 310000-320000 | away:5 310000-320000" &&
          unordered->players[0].candidates.size() == 2 && unordered->players[0].candidates[0].decoder == "presence" &&
          unordered->players[0].candidates[1].decoder == "lineup" && unordered->players[2].candidates.size() == 1 &&
          unordered->players[2].candidates[0].decoder == "paths",
      "A document's rows stand in a list in the list's order: " +
          (unordered.ok() ? Shifts(*unordered) : Said(unordered.status())));
  const std::string no_word = "INVALID_ARGUMENT: players[2].candidates[1].decoder must name the decoder that showed it";
  expect(
      Refused(Detected(Unordered("\"paths\"", "\"Not A Word\""))) == no_word,
      "A decoder that is no word is refused where the document has it: " +
          Refused(Detected(Unordered("\"paths\"", "\"Not A Word\""))));
  expect(
      Refused(Detected(Unordered("\"\"", "\"presence\""))) ==
          "INVALID_ARGUMENT: players[0].candidates[0].decoder must name the decoder that showed it",
      "A decoder without a name is refused where the document has it: " +
          Refused(Detected(Unordered("\"\"", "\"presence\""))));
  // The reader has the list's rule for a decoder's name: it takes a name where a list takes it and refuses
  // every other name at the document's place. The names are every text of one printable ASCII character, each
  // of those characters behind `a`, and three names of 32 bytes, the most a name has.
  std::vector<std::string> names = {std::string(32, 'd'), "d" + std::string(31, '-'), std::string(31, 'd') + "D"};
  for (char character = 0x20; character < 0x7f; ++character) {
    names.push_back(std::string(1, character));
    names.push_back(std::string("a") + character);
  }
  size_t words = 0;
  if (unordered.ok()) {
    for (const std::string& name : names) {
      // The list with this name where the document's last decoder stands in it.
      ShiftList list = *unordered;
      list.players[0].candidates[0].decoder = name;
      const bool word = ValidateShiftList(list).ok();
      words += word;
      std::string quoted = "\"";
      for (const char character : name)
        quoted += std::string(character == '"' || character == '\\' ? "\\" : "") + character;
      const std::string said = Refused(Detected(Unordered("\"paths\"", quoted + "\"")));
      expect(
          said == (word ? "imported" : no_word),
          "The reader takes a decoder's name exactly where a list does: " + quoted + "\" is " + said);
    }
  }
  // The words among the 193 names: the 26 small letters; the 39 names that have a small letter, a digit, a
  // point, an underscore or a hyphen behind `a`; and two of the three of 32 bytes.
  expect(
      names.size() == 193 && words == 67,
      "The names that are words: " + std::to_string(words) + " of " + std::to_string(names.size()));
  // A text that is not JSON, and JSON that is no document.
  expect(
      Refused(Detected("{\"clock\": \"archive_seconds\", \"players\": [}")) ==
          "INVALID_ARGUMENT: is not JSON: byte 42: a value is expected here",
      "A text that is not JSON is refused by the byte: " +
          Refused(Detected("{\"clock\": \"archive_seconds\", \"players\": [}")));
  expect(Refused(Detected("[]")) == "INVALID_ARGUMENT: the document must be an object", "A list is no document");
  expect(
      Refused(Detected("{\"clock\": \"archive_seconds\", \"players\": []}")) == "INVALID_ARGUMENT: holds no shift",
      "A document without a shift is refused");
  // More than a list may hold.
  std::string shifts;
  for (int i = 0; i < 257; ++i)
    shifts += std::string(i ? ", " : "") + "{\"start\": " + std::to_string(i * 10) +
        ", \"end\": " + std::to_string(i * 10 + 5) + "}";
  expect(
      Refused(Detected(
          "{\"clock\": \"archive_seconds\", \"players\": [{\"team\": \"A\", \"number\": \"17\", \"shifts\": [" +
          shifts + "]}]}")) == "INVALID_ARGUMENT: players[0].shifts holds more than 256 entries",
      "More shifts than a player may have");
  std::string crowd;
  for (int i = 0; i < 65; ++i)
    crowd += std::string(i ? ", " : "") + "{\"team\": \"A\", \"number\": \"" + std::to_string(i) +
        "\", \"shifts\": [{\"start\": 1, \"end\": 2}]}";
  expect(
      Refused(Detected("{\"clock\": \"archive_seconds\", \"players\": [" + crowd + "]}")) ==
          "INVALID_ARGUMENT: players[64] is of more players than a side may have (64)",
      "More players than a side may have");
  // Sixty-four of each side are imported, and one player more than two sides may have is refused as the list
  // is: before any player is read.
  const auto many = [](int count) {
    std::string players;
    for (int i = 0; i < count; ++i)
      players += std::string(i ? ", " : "") + "{\"team\": \"" + (i % 2 ? "A" : "B") + "\", \"number\": \"" +
          std::to_string(i / 2) + "\", \"shifts\": [{\"start\": 1, \"end\": 2}]}";
    return "{\"clock\": \"archive_seconds\", \"players\": [" + players + "]}";
  };
  const auto both_sides = ImportShifts(Detected(many(128)));
  expect(
      both_sides.ok() && both_sides->players.size() == 128,
      "Sixty-four players of each side are imported: " + Said(both_sides.status()));
  expect(
      Refused(Detected(many(129))) == "INVALID_ARGUMENT: players holds more than 128 entries",
      "More players than two sides may have: " + Refused(Detected(many(129))));

  // The edges a document's members may stand at: a shift from the first half second, counts of nothing and of
  // the most, a report's text of 256 characters.
  const std::string at_edges =
      "{\"clock\": \"archive_seconds\", \"players\": [{\"team\": \"A\", \"number\": \"17\", \"shifts\": "
      "[{\"start\": 0, \"end\": 0.5, \"reads\": 0, \"votes\": 0, \"posterior\": 0, \"confidence\": 0}, "
      "{\"start\": 1, \"end\": 2, \"reads\": 1099511627776, \"votes\": 16, \"posterior\": 1, \"confidence\": 1}], "
      "\"candidates\": [{\"start\": 0, \"end\": 0.001, \"decoder\": \"" +
      std::string(32, 'd') +
      "\", \"confidence\": 0, \"reads\": 1099511627776, \"posterior\": 1}]}], "
      "\"unnamed\": [{\"team\": \"A\", \"start\": 0, \"end\": 1, \"slots\": 9, \"reads\": 0}, "
      "{\"team\": \"B\", \"start\": 0, \"end\": 1, \"slots\": 1}], "
      "\"teams\": {\"A\": {\"told_apart_by\": \"" +
      std::string(256, 'r') +
      "\", \"discovered_not_on_roster\": [{\"number\": \"21\", \"stock_looks\": 0, \"segments_with_two_looks\": 0, "
      "\"explained_by_listed\": 0}, {\"number\": \"22\", \"stock_looks\": 1099511627776, "
      "\"segments_with_two_looks\": 1099511627776, \"explained_by_listed\": 1}]}}}";
  ImportRequest from_zero = Detected(at_edges);
  from_zero.archive->start_time_ms = 0;
  from_zero.origin_ns = 0;
  const auto edged = ImportShifts(from_zero);
  expect(edged.ok(), "A document at its edges must be imported: " + Said(edged.status()));
  if (edged.ok()) {
    const Player& player = edged->players[0];
    expect(
        player.shifts[0].start_ms == 0 && player.shifts[0].end_ms == 500 && player.shifts[0].reads == 0 &&
            player.shifts[0].votes == 0.0 && player.shifts[0].posterior == 0.0 && player.shifts[0].confidence == 0.0 &&
            player.shifts[1].reads == (int64_t{1} << 40) && player.shifts[1].votes == 16.0 &&
            player.shifts[1].posterior == 1.0 && player.candidates[0].end_ms == 1 &&
            player.candidates[0].decoder.size() == 32 && player.candidates[0].reads == (int64_t{1} << 40) &&
            edged->unnamed[0].empty_places == 9 && edged->unnamed[1].empty_places == 1 &&
            edged->home->decided_by.size() == 256 && edged->home->discovered[0].looks == 0 &&
            edged->home->discovered[0].segments == 0 && edged->home->discovered[0].explained == 0.0 &&
            edged->home->discovered[1].looks == (int64_t{1} << 40) && edged->home->discovered[1].explained == 1.0,
        "A document's members are read at their edges");
  }
  // A goalie is a player too: the one that would be a side's sixty-fifth is refused.
  std::string side_full;
  for (int i = 0; i < 64; ++i)
    side_full += std::string(i ? ", " : "") + "{\"team\": \"A\", \"number\": \"" + std::to_string(i) +
        "\", \"shifts\": [{\"start\": 1, \"end\": 2}]}";
  expect(
      Refused(Detected(
          "{\"clock\": \"archive_seconds\", \"players\": [" + side_full +
          "], \"teams\": {\"A\": {\"goalies_not_predicted\": [\"99\"]}}}")) ==
          "INVALID_ARGUMENT: teams.A.goalies_not_predicted makes more players than a side may have",
      "A goalie that would be a side's sixty-fifth player");
  // A document says what it has: players alone, or with play, or with periods, or with one team's report.
  const std::string players =
      "\"clock\": \"archive_seconds\", \"players\": [{\"team\": \"A\", \"number\": \"17\", "
      "\"shifts\": [{\"start\": 1, \"end\": 2}]}]";
  const auto alone = ImportShifts(Detected("{" + players + "}"));
  expect(
      alone.ok() && !alone->play && alone->periods.empty() && alone->play_source.empty() && !alone->home &&
          !alone->away && alone->unnamed.empty() && alone->players[0].candidates.empty() &&
          alone->players[0].shifts[0].confidence == 1.0 && !alone->players[0].shifts[0].inferred &&
          !alone->players[0].shifts[0].reads && !alone->players[0].shifts[0].votes &&
          !alone->players[0].shifts[0].posterior,
      "A document of players alone is a list of players alone: " + Said(alone.status()));
  const auto with_play = ImportShifts(Detected("{" + players + ", \"play\": [[0.5, 3]]}"));
  expect(
      with_play.ok() && with_play->play && with_play->play->size() == 1 && with_play->periods.empty() &&
          with_play->play_source == "imported",
      "A document with play and no periods: " + Said(with_play.status()));
  const auto no_play = ImportShifts(Detected("{" + players + ", \"play\": []}"));
  expect(
      no_play.ok() && no_play->play && no_play->play->empty() && no_play->play_source == "imported",
      "A document that says there was no play: " + Said(no_play.status()));
  const auto with_periods = ImportShifts(Detected("{" + players + ", \"periods\": [[0.5, 3]]}"));
  expect(
      with_periods.ok() && !with_periods->play && with_periods->periods.size() == 1 &&
          with_periods->play_source == "imported",
      "A document with periods and no play: " + Said(with_periods.status()));
  const auto one_team = ImportShifts(Detected("{" + players + ", \"teams\": {\"B\": {\"never_read\": [\"4\"]}}}"));
  expect(
      one_team.ok() && !one_team->home && one_team->away && one_team->away->decided_by.empty() &&
          one_team->away->never_read == std::vector<std::string>{"4"},
      "A document with one team's report: " + Said(one_team.status()));
  const auto no_report = ImportShifts(Detected("{" + players + ", \"teams\": {}}"));
  expect(no_report.ok() && !no_report->home && !no_report->away, "A document whose teams say nothing");
}

void Requests() {
  const std::string table = "side,number,start,end\nhome,17,10,20\n";
  // The format, the bounds and the clock are the request's, and each is one of a few words.
  expect(
      Refused("sheet", table) == "INVALID_ARGUMENT: an import's format is table, times or list",
      "A format the import does not take");
  expect(Refused("", table) == "INVALID_ARGUMENT: an import's format is table, times or list", "No format");
  ImportRequest bounds = Game("table", table);
  bounds.bounds = "clips";
  expect(Refused(bounds) == "INVALID_ARGUMENT: an interval is a stay or a clip", "What an interval is");
  bounds.bounds = "clip";
  const auto clips = ImportShifts(bounds);
  expect(clips.ok() && clips->bounds == "clip", "A table of clips");
  // No start is assumed: archive times need the archive and its start, and game times take no archive.
  ImportRequest clock = Game("table", table);
  clock.clock = "";
  expect(
      Refused(clock) == "INVALID_ARGUMENT: the clock of an import is game time, or an archive's with that archive",
      "No clock");
  clock.clock = "wall";
  expect(
      Refused(clock) == "INVALID_ARGUMENT: the clock of an import is game time, or an archive's with that archive",
      "A clock that is none");
  clock = Archive("table", table);
  clock.clock = "game";
  expect(
      Refused(clock) == "INVALID_ARGUMENT: the clock of an import is game time, or an archive's with that archive",
      "Game times with an archive");
  clock = Archive("table", table);
  clock.archive.reset();
  expect(
      Refused(clock) == "INVALID_ARGUMENT: times that are positions in an archive need that archive and its start",
      "Archive times without the archive");
  clock = Archive("table", table);
  clock.archive->start_time_ms.reset();
  expect(
      Refused(clock) == "INVALID_ARGUMENT: times that are positions in an archive need that archive and its start",
      "Archive times without the start");
  // An archive that begins at zero is an archive with a start.
  clock = Archive("table", table);
  clock.archive->start_time_ms = 0;
  clock.origin_ns = 0;
  const auto zero = ImportShifts(clock);
  expect(
      zero.ok() && Shifts(*zero) == "home:17 10000-20000" && zero->clock.origin_ns == 0,
      "A start of zero that was given is a start");
  // What the request says of the list has to keep the list's rules.
  ImportRequest request = Game("table", table);
  request.created_utc = "now";
  expect(
      Refused(request) == "INVALID_ARGUMENT: created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ",
      "The time of the import");
  request = Game("table", table);
  request.game_id = "";
  expect(
      Refused(request) == "INVALID_ARGUMENT: game_id must be the game's id: a line of at most 255 bytes",
      "The game of the import");
  request = Archive("table", table);
  request.archive->name = "elsewhere/archive.mp4";
  expect(
      Refused(request) == "INVALID_ARGUMENT: source.archive.name must be a file's name without a path",
      "An archive is named without a path");
  // A game's id is a directory's name and an archive's name a word of a command line: either holds any bytes.
  // What is not UTF-8 is refused by the member, since a list that held it would be a document no reader takes.
  request = Game("table", table);
  request.game_id = "game-\xe9";
  expect(Refused(request) == "INVALID_ARGUMENT: game_id must be UTF-8", "A game id in another encoding");
  request = Archive("table", table);
  request.archive->name = "x\xff.mp4";
  expect(
      Refused(request) == "INVALID_ARGUMENT: source.archive.name must be UTF-8", "An archive's name that is no text");
  // The same letter written in UTF-8 is a game's id and an archive's name like any other.
  request = Archive("table", table);
  request.game_id = "game-\xc3\xa9";
  request.archive->name = "game-\xc3\xa9-program_4k_output-with-audio-3.mp4";
  const auto accented = ImportShifts(request);
  expect(
      accented.ok() && accented->game_id == "game-\xc3\xa9" &&
          accented->source.archive->name == "game-\xc3\xa9-program_4k_output-with-audio-3.mp4",
      "A game id and an archive's name in UTF-8: " + Said(accented.status()));
}
} // namespace

int main() {
  // A read that does not end ends the test: the whole of it takes a second.
  ::alarm(60);
  Tables();
  Times();
  Documents();
  Requests();
  return ok ? 0 : 1;
}
