#include "hstream/src/libs/scoreboard/Reading.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/runtime_worker/Json.h"

namespace {
using hm::runtime_worker::Json;
using hm::scoreboard::ReadingLayout;
using hm::scoreboard::ResolveReadingSettings;
void Check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}
const char* kLayout = R"({"schema":"hstream-scoreboard-layout-v1","name":"Test Arena","size":[60,40],"fields":{
"home_score":{"number":{"digits":[[1,1,7,11],[10,1,7,11]]}},
"away_penalty_2_clock":{"m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[18,2,1,2],[18,7,1,2]]}}
}})";
void CheckFields() {
  auto layout = ReadingLayout::Parse(kLayout);
  Check(layout.ok() && layout->cells.size() == 6, "Expected duplicate digit to share a sample");
  const auto& home = layout->fields.at("home_score").front();
  const auto& clock = layout->fields.at("away_penalty_2_clock").front();
  std::vector<int8_t> digits(layout->cells.size(), hm::scoreboard::kBlank);
  // Every cell equally bright in either light: none is under half of another.
  const std::vector<uint8_t> even(2 * layout->cells.size(), 100);
  digits[home.digits[1]] = 0;
  digits[clock.digits[1]] = 5;
  digits[clock.digits[2]] = 9;
  for (int i : clock.dots)
    digits[i] = 1;
  const auto record = Json::Parse(layout->Decode(75, digits, even).JsonLine());
  const auto values = record.Get("fields");
  Check(
      record.Integer("time_ns", 75, 75) == 75 && values.Integer("home_score", 0, 0) == 0,
      "Lost game time or visible zero");
  Check(values.Get("away_penalty_2_clock").Integer("milliseconds", 59000, 59000) == 59000, "Wrong clock units");
  const auto unsized = layout->Decode(0, digits, {}).fields;
  Check(unsized.size() == 2 && !unsized.at("home_score"), "Decoded cells without their strengths");
  const std::vector<uint8_t> one_each(layout->cells.size(), 100);
  Check(!layout->Decode(0, digits, one_each).fields.at("home_score"), "Decoded cells with one strength each");
  digits[clock.digits[1]] = 6;
  Check(!layout->Decode(0, digits, even).fields.at("away_penalty_2_clock"), "Accepted 0:69");
  digits[home.digits[0]] = 1;
  digits[home.digits[1]] = hm::scoreboard::kBlank;
  Check(!layout->Decode(0, digits, even).fields.at("home_score"), "Accepted trailing blank");
  // A lit leading zero is not part of a number: a score that reads 0 and 5 is 5, as the offline reader has it.
  digits[home.digits[0]] = 0;
  digits[home.digits[1]] = 5;
  Check(layout->Decode(0, digits, even).fields.at("home_score") == "5", "Kept the leading zero of a number");
  Check(!layout->registration.local_count, "A layout that does not register re-centred a field");
  auto doc = Json::Parse(kLayout);
  doc.Set("clock_registration_radius", int64_t(32));
  auto no_clock = ReadingLayout::Parse(doc.Dump());
  Check(
      no_clock.ok() && !no_clock->registration.count && !no_clock->registration.local_count &&
          no_clock->cells.size() == 6,
      "A penalty clock must not anchor a board");
  for (const char* invalid : {"-1", "33", "true", "1.5", "null"}) {
    auto text = std::string(kLayout);
    text.insert(1, std::string(R"("clock_registration_radius":)") + invalid + ",");
    Check(!ReadingLayout::Parse(text).ok(), "Accepted an invalid clock registration radius");
  }
  doc.Set("name", false);
  Check(!ReadingLayout::Parse(doc.Dump()).ok(), "Accepted a non-string layout name");
  auto digits_outside = std::string(kLayout);
  digits_outside.replace(digits_outside.find("[30,1,7,11]"), 11, "[55,1,7,11]");
  Check(!ReadingLayout::Parse(digits_outside).ok(), "Accepted cell outside board");
}
// A score of three digits, and a clock whose last digit is unused while it shows tenths.
const char* kDimLayout = R"({"schema":"hstream-scoreboard-layout-v1","name":"Dim","size":[100,40],"fields":{
"home_score":{"number":{"digits":[[1,1,7,11],[10,1,7,11],[19,1,7,11]]}},
"game_clock":{
"ss.t":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11]],"dots":[[49,10,1,2]],"blank_digits":[[62,1,7,11]]},
"mm:ss":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11],[62,1,7,11]],"dots":[[49,3,1,2],[49,8,1,2]]}}
}})";
void CheckDimDigits() {
  using hm::scoreboard::kBlank;
  using hm::scoreboard::kUnreadable;
  const auto layout = ReadingLayout::Parse(kDimLayout);
  Check(layout.ok(), "Cannot parse the layout for dim digits");
  const auto& score = layout->fields.at("home_score").front().digits;
  const auto& tenths = layout->fields.at("game_clock").at(0);
  const auto& colon = layout->fields.at("game_clock").at(1);
  // A cell's code, its strength in the light it is read by, and its strength in the camera's where that is
  // another: only on a board of red LEDs.
  struct Cell {
    int8_t code;
    int strength;
    int seen{-1};
  };
  // What a field reads when its cells, in the order given, hold these codes and strengths.
  const auto read = [&](const char* field, const std::vector<int>& cells, const std::vector<Cell>& values) {
    const size_t count = layout->cells.size();
    std::vector<int8_t> codes(count, 0);
    std::vector<uint8_t> strengths(2 * count, 0);
    for (size_t i = 0; i < cells.size(); ++i) {
      codes[cells[i]] = values[i].code;
      strengths[cells[i]] = static_cast<uint8_t>(values[i].strength);
      strengths[count + cells[i]] = static_cast<uint8_t>(values[i].seen < 0 ? values[i].strength : values[i].seen);
    }
    return layout->Decode(0, codes, strengths).fields.at(field).value_or("unknown");
  };
  const auto home = [&](Cell hundreds, Cell tens, Cell ones) {
    return read("home_score", score, {hundreds, tens, ones});
  };
  const Cell blank{kBlank, 0};
  // Under half of the next numeral an unknown cell is blank. At half it is not.
  Check(home(blank, {kUnreadable, 49}, {7, 100}) == "7", "A leading cell at 0.49 of its neighbour was not blank");
  Check(home(blank, {kUnreadable, 51}, {7, 100}) == "unknown", "A leading cell at 0.51 of its neighbour was blank");
  Check(home(blank, {kUnreadable, 50}, {7, 100}) == "unknown", "A leading cell at half of its neighbour was blank");
  Check(home(blank, {kUnreadable, 0}, {7, 1}) == "7", "A dark cell beside a dim numeral was not blank");
  // The neighbour's glow read as a 1, and a lit 1.
  Check(home(blank, {1, 30}, {5, 200}) == "5", "Glow read as a leading 1");
  Check(home(blank, {1, 180}, {5, 200}) == "15", "Lost a lit leading digit");
  // Each dim cell is compared with the next numeral, also past a cell that is blank.
  Check(home({kUnreadable, 10}, {kUnreadable, 20}, {7, 100}) == "7", "Stopped at the first dim cell");
  Check(home({kUnreadable, 30}, blank, {7, 100}) == "7", "Did not look past a blank cell for the next numeral");
  Check(home({kUnreadable, 10}, {kUnreadable, 60}, {7, 100}) == "unknown", "Took a bright unknown cell for blank");
  Check(home({1, 60}, {5, 100}, {5, 200}) == "155", "Compared a digit with a numeral that is not the next one");
  Check(home({1, 60}, {kUnreadable, 100}, {5, 200}) == "unknown", "Went on past a cell that is not blank");
  // Only leading cells: after a lit digit nothing is changed, however dim.
  Check(home({5, 200}, {1, 10}, {7, 100}) == "517", "Changed a cell after a lit digit");
  // The last digit is never changed, however dim.
  Check(home(blank, {5, 200}, {1, 10}) == "51", "Changed the last digit");
  Check(home(blank, {5, 200}, {kUnreadable, 10}) == "unknown", "Read a number without its last digit");
  // Nothing to compare with: no numeral to the right.
  Check(home({kUnreadable, 0}, {kUnreadable, 0}, {kUnreadable, 0}) == "unknown", "Read a number from no numeral");
  Check(home({3, 10}, blank, blank) == "unknown", "Accepted trailing blanks");
  // A cell that left the board is unknown, not dark.
  Check(home(blank, {kUnreadable, hm::scoreboard::kOffBoard}, {7, 100}) == "unknown", "A cell off the board was blank");
  // A board of red LEDs: a clear lit digit is 226 by its red light and 79 in the camera's, and one under a white
  // reflection 39 and 196. Under half in both lights a cell is blank, and in neither it stays.
  Check(home(blank, {1, 20, 10}, {8, 226, 79}) == "8", "A cell dim in both lights was not blank");
  Check(
      home(blank, {1, 39, 196}, {8, 39, 196}) == "18", "Lost a lit digit under the reflection its neighbour is under");
  // Under half in one light alone it is unknown, whatever it reads: the reflection is across this digit, or
  // across the next.
  Check(home(blank, {1, 39, 196}, {8, 226, 79}) == "unknown", "A lit digit under a reflection was blank or read");
  Check(home(blank, {1, 226, 79}, {8, 39, 196}) == "unknown", "A lit digit beside a reflection was blank or read");
  Check(home(blank, {kUnreadable, 49, 50}, {7, 100}) == "unknown", "A cell at half in the camera's light was blank");
  Check(
      home(blank, {kUnreadable, 50, 49}, {7, 100}) == "unknown", "A cell at half by the light it is read by was blank");
  Check(home(blank, {kUnreadable, 49, 49}, {7, 100}) == "7", "A cell under half in both lights was not blank");
  // Nothing left of such a digit is read past it.
  Check(
      home({kUnreadable, 10}, {1, 39, 196}, {8, 226, 79}) == "unknown",
      "Read a number past a digit under a reflection");

  // Minutes and seconds: only the colon is lit. The last digit stays, though
  // the tenths format, which is not showing, would take it for its unused one.
  const auto lamps = [&](Cell a, Cell b, Cell c, Cell d, bool colon_lit, bool decimal) {
    auto cells = colon.digits;
    auto values = std::vector<Cell>{a, b, c, d};
    for (int dot : colon.dots) {
      cells.push_back(dot);
      values.push_back({int8_t(colon_lit), 0});
    }
    cells.push_back(tenths.dots.front());
    values.push_back({int8_t(decimal), 0});
    return read("game_clock", cells, values);
  };
  const auto clock = [&](Cell a, Cell b, Cell c, Cell d, bool decimal) { return lamps(a, b, c, d, !decimal, decimal); };
  Check(clock({1, 200}, {2, 200}, {3, 200}, {4, 20}, false) == "12:34", "Changed the last digit of a clock");
  Check(
      clock({kUnreadable, 20}, {2, 200}, {3, 200}, {4, 200}, false) == "2:34",
      "A dim leading clock digit was not blank");
  // With every lamp lit both formats read, each from its own view of the
  // cells: what the tenths format takes for its unused digit is still the
  // last digit of the minutes and seconds.
  Check(
      lamps({1, 200}, {2, 200}, {3, 200}, {4, 20}, true, true) == "unknown",
      "One format's blank digit was blank for another format");
  // Tenths: the unused digit is blank under half of the dimmest numeral.
  Check(clock({4, 200}, {5, 200}, {3, 100}, {kUnreadable, 49}, true) == "45.3", "A dim unused digit was not blank");
  Check(clock({4, 200}, {5, 200}, {3, 100}, {kUnreadable, 50}, true) == "unknown", "An unused digit at half was blank");
  Check(clock({4, 200}, {5, 200}, {3, 100}, {1, 20}, true) == "45.3", "Glow read as a numeral in the unused digit");
  Check(clock({4, 200}, {5, 200}, {3, 100}, {8, 200}, true) == "unknown", "Took a lit unused digit for blank");
  Check(clock({4, 200}, {5, 200}, {3, 90}, {kUnreadable, 49}, true) == "unknown", "Compared with a brighter numeral");
  // A leading cell that the rule made blank is no numeral to compare with.
  Check(clock({1, 10}, {5, 200}, {3, 200}, {kUnreadable, 8}, true) == "5.3", "Compared with a cell that is blank");
  Check(
      clock({kUnreadable, 200}, {kUnreadable, 200}, {kUnreadable, 200}, {kUnreadable, 0}, true) == "unknown",
      "Read tenths from no numeral");
  Check(
      clock({4, 200}, {5, 200}, {3, 100}, {kUnreadable, hm::scoreboard::kOffBoard}, true) == "unknown",
      "An unused digit off the board was blank");
  // In both lights, each with its own dimmest numeral: the 5 at 90 by the light the cells are read by, the 3 at
  // 80 in the camera's.
  const Cell four{4, 200, 100}, five{5, 90, 200}, three{3, 100, 80};
  Check(
      clock(four, five, three, {kUnreadable, 44, 39}, true) == "45.3",
      "An unused digit dim in both lights was not blank");
  Check(
      clock(four, five, three, {kUnreadable, 45, 39}, true) == "unknown",
      "An unused digit at half by one light was blank");
  Check(
      clock(four, five, three, {kUnreadable, 44, 40}, true) == "unknown",
      "An unused digit at half by the other was blank");
}
// A penalty clock in minutes and seconds and a score of two digits, with these further properties of each format.
std::string DeadLayout(const std::string& clock, const std::string& score) {
  return R"({"schema":"hstream-scoreboard-layout-v1","name":"Dead","size":[100,40],"fields":{)"
         R"("home_penalty_1_clock":{"m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],)"
         R"("dots":[[18,2,1,2],[18,7,1,2]])" +
      clock + R"(}},"home_score":{"number":{"digits":[[50,1,7,11],[60,1,7,11]])" + score + "}}}}";
}
// A layout names the segments of a digit that never light: one string of the letters a to g for each digit box.
void CheckDeadSegmentsOfALayout() {
  const auto dead = [](const std::string& entries) { return R"(,"dead_segments":)" + entries; };
  // The minutes' upper left, the middle of the seconds' tens and the top of the seconds' ones, as glyph bits.
  const auto layout = ReadingLayout::Parse(DeadLayout(dead(R"(["f","g","a"])"), dead(R"(["","bdg"])")));
  Check(layout.ok(), "Refused a layout with dead segments");
  const auto masks = [&](const char* field) {
    std::vector<int> result;
    for (int cell : layout->fields.at(field).front().digits)
      result.push_back(layout->cells[cell].dead);
    return result;
  };
  Check(masks("home_penalty_1_clock") == std::vector<int>{32, 64, 1}, "Wrong dead segments for a clock's digits");
  Check(masks("home_score") == std::vector<int>{0, 2 + 8 + 64}, "Wrong dead segments for a number's digits");
  for (const auto& cell : layout->cells)
    Check(!cell.dot || !cell.dead, "A separator has dead segments");
  // Without the key, and with an empty string for every digit, a layout is the one it was before the key.
  const auto plain = ReadingLayout::Parse(DeadLayout("", ""));
  const auto whole = ReadingLayout::Parse(DeadLayout(dead(R"(["","",""])"), dead(R"(["",""])")));
  Check(plain.ok() && whole.ok() && plain->cells.size() == whole->cells.size(), "Empty entries changed the cells");
  for (size_t i = 0; i < plain->cells.size(); ++i) {
    const auto &a = plain->cells[i], &b = whole->cells[i];
    Check(
        a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.dot == b.dot && a.anchor == b.anchor && !a.dead &&
            !b.dead,
        "Empty entries changed a cell");
  }
  // One entry for each digit box, each the letters a to g at most once.
  struct Refused {
    const char *entries, *message;
  };
  const char* count = "Dead segments need one entry for each digit";
  const char* letters = "Dead segments are the letters a to g, each at most once";
  const char* dark = "Dead segments leave a numeral with no working segment";
  for (const Refused& refused :
       {Refused{R"(["f","g"])", count},
        Refused{R"(["f","g","a",""])", count},
        Refused{R"([])", count},
        Refused{R"(["h","",""])", letters},
        Refused{R"(["A","",""])", letters},
        Refused{R"(["a b","",""])", letters},
        Refused{R"(["aa","",""])", letters},
        Refused{R"(["aga","",""])", letters},
        // Every segment of a numeral: of 1, of 2 and of 5. Its digit would look dark.
        Refused{R"(["","bc",""])", dark},
        Refused{R"(["","","abdeg"])", dark},
        Refused{R"(["acdfg","",""])", dark},
        Refused{R"(["abcdefg","",""])", dark},
        // Not a list of strings.
        Refused{R"("fga")", "Expected array"},
        Refused{R"(null)", "Expected array"},
        Refused{R"([1,2,3])", "Expected string"},
        Refused{R"([["f"],"",""])", "Expected string"}}) {
    const auto parsed = ReadingLayout::Parse(DeadLayout(dead(refused.entries), ""));
    const std::string message(parsed.status().message());
    Check(!parsed.ok(), (std::string("Accepted the dead segments ") + refused.entries).c_str());
    Check(
        message == std::string("Home penalty 1 clock (m:ss): ") + refused.message,
        (std::string("The dead segments ") + refused.entries + " were refused with: " + message).c_str());
  }
  Check(
      !ReadingLayout::Parse(DeadLayout("", dead(R"(["a"])"))).ok(), "Accepted a number with one entry for two digits");
  // All but two segments can be dead while every numeral still lights one of the two.
  Check(ReadingLayout::Parse(DeadLayout(dead(R"(["adefg","acdef",""])"), "")).ok(), "Refused b and c, or b and g");
  // A box read with other dead segments is another cell: here the unused digit of a tenths format, which has
  // none, on the box of a digit that has one. Two formats that agree on a box's dead segments share its cell.
  const auto shared = ReadingLayout::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Shared","size":[100,40],"fields":{"game_clock":{)"
      R"("mm:ss":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11],[62,1,7,11]],"dots":[[49,3,1,2],[49,8,1,2]],)"
      R"("dead_segments":["","g","","a"]},)"
      R"("ss.t":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11]],"dots":[[49,10,1,2]],"blank_digits":[[62,1,7,11]],)"
      R"("dead_segments":["","g",""]}}}})");
  Check(shared.ok(), "Refused two formats with dead segments");
  const auto& colon = shared->fields.at("game_clock").at(0);
  const auto& tenths = shared->fields.at("game_clock").at(1);
  Check(
      colon.digits[1] == tenths.digits[1] && shared->cells[colon.digits[1]].dead == 64,
      "Two formats that agree on a digit's dead segments do not share its cell");
  Check(
      colon.digits[3] != tenths.blank_digits[0] && shared->cells[colon.digits[3]].dead == 1 &&
          shared->cells[tenths.blank_digits[0]].dead == 0 && shared->cells.size() == 4 + 3 + 1,
      "A digit with a dead segment and an unused digit on its box are one cell");
  // A field that follows a colon of its own keeps its digits' dead segments on the cells it reads.
  auto anchored = Json::Parse(DeadLayout(dead(R"(["f","g","a"])"), ""));
  auto fields = anchored.Get("fields");
  fields.Set(
      "game_clock",
      Json::Parse(R"({"m:ss":{"digits":[[10,21,7,11],[20,21,7,11],[30,21,7,11]],"dots":[[18,23,1,2],[18,28,1,2]]}})"));
  anchored.Set("fields", fields);
  anchored.Set("clock_registration_radius", int64_t{4});
  const auto followed = ReadingLayout::Parse(anchored.Dump());
  Check(followed.ok() && followed->registration.local_count == 1, "Expected one row to follow its colon");
  std::vector<int> kept;
  for (int cell : followed->fields.at("home_penalty_1_clock").front().digits) {
    Check(followed->cells[cell].anchor == 1, "A digit with dead segments left its row's anchor");
    kept.push_back(followed->cells[cell].dead);
  }
  Check(kept == std::vector<int>{32, 64, 1}, "A row that follows its colon lost its dead segments");
  // Such a row reads a box with other dead segments as another cell too: the last digit of its minutes and
  // seconds, which has no top bar, and the unused digit of its tenths on the same box.
  auto row = Json::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Row","size":[100,60],)"
      R"("clock_registration_radius":4,"fields":{}})");
  Json board;
  board.Set(
      "game_clock",
      Json::Parse(R"({"m:ss":{"digits":[[10,41,7,11],[20,41,7,11],[30,41,7,11]],"dots":[[18,43,1,2],[18,48,1,2]]}})"));
  board.Set(
      "home_penalty_1_clock",
      Json::Parse(
          R"({"mm:ss":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11],[62,1,7,11]],"dots":[[49,3,1,2],[49,8,1,2]],)"
          R"("dead_segments":["","","","a"]},)"
          R"("ss.t":{"digits":[[30,1,7,11],[40,1,7,11],[52,1,7,11]],"dots":[[49,10,1,2]],)"
          R"("blank_digits":[[62,1,7,11]]}})"));
  row.Set("fields", board);
  const auto anchored_row = ReadingLayout::Parse(row.Dump());
  Check(anchored_row.ok() && anchored_row->registration.local_count == 1, "Expected the row to follow its colon");
  const auto& row_formats = anchored_row->fields.at("home_penalty_1_clock");
  const int last = row_formats[0].digits[3], unused = row_formats[1].blank_digits[0];
  Check(
      last != unused && anchored_row->cells[last].dead == 1 && anchored_row->cells[unused].dead == 0 &&
          anchored_row->cells[last].anchor == 1 && anchored_row->cells[unused].anchor == 1,
      "A row that follows its colon reads a digit and an unused digit on its box as one cell");
}
// The layout rules that count boxes hold as they did for a layout without the key, and refuse what
// scripts/scoreboard_layout_catalog.py refuses: read_scoreboard_test.py holds the same cases.
void CheckDeadSegmentsBesideOtherLayoutRules() {
  const auto refusal = [](const std::string& text) {
    const auto parsed = ReadingLayout::Parse(text);
    return parsed.ok() ? std::string("accepted") : std::string(parsed.status().message());
  };
  // An implicit decimal needs its blank digit on a box of its own, whatever is dead in the digit that has the
  // box: with dead segments the digit is another cell than the blank digit, and still the same box.
  const std::string boxes[] = {"[30,1,7,11]", "[40,1,7,11]", "[52,1,7,11]", "[62,1,7,11]"};
  const auto implicit = [&](const std::string& blank, const std::string& dead) {
    return R"({"schema":"hstream-scoreboard-layout-v1","name":"Implicit","size":[100,40],"fields":{"game_clock":{)"
           R"("ss.t":{"digits":[)" +
        boxes[0] + "," + boxes[1] + "," + boxes[2] + R"(],"dark_dots":[[49,3,1,2],[49,8,1,2]],"blank_digits":[)" +
        blank + R"(],"implicit_decimal":true)" + dead + "}}}}";
  };
  const std::string separate = "Game clock (ss.t): Implicit decimal requires a separate blank digit";
  for (const char* dead :
       {"",
        R"(,"dead_segments":["","",""])",
        R"(,"dead_segments":["a","",""])",
        R"(,"dead_segments":["","g",""])",
        R"(,"dead_segments":["","","f"])",
        R"(,"dead_segments":["a","g","f"])"}) {
    for (int digit = 0; digit < 3; ++digit)
      Check(
          refusal(implicit(boxes[digit], dead)) == separate,
          (std::string("A blank digit on the box of digit ") + std::to_string(digit) + " with " + dead + ": " +
           refusal(implicit(boxes[digit], dead)))
              .c_str());
    Check(refusal(implicit(boxes[3], dead)) == "accepted", "Refused a blank digit on a box of its own");
    Check(refusal(implicit(boxes[3] + "," + boxes[1], dead)) == separate, "One of two blank digits on a digit's box");
    // A box is its place and its size: one pixel narrower than the first digit's, it is another box.
    Check(refusal(implicit("[30,1,6,11]", dead)) == "accepted", "Refused a blank digit narrower than a digit's box");
  }
  // How many digits a number has is refused before what is dead in them.
  const auto number = [](const std::string& digits, const std::string& dead) {
    return R"({"schema":"hstream-scoreboard-layout-v1","name":"Number","size":[100,40],"fields":{"home_score":{)"
           R"("number":{"digits":[)" +
        digits + R"(],"dead_segments":)" + dead + "}}}}";
  };
  Check(refusal(number("", R"(["f"])")) == "Home score (number): Display has no digits", "A number without digits");
  Check(
      refusal(number("[10,1,7,11],[20,1,7,11],[30,1,7,11],[40,1,7,11]", R"(["","",""])")) ==
          "Home score (number): Too many cells in display",
      "A number of four digits with three entries");
  // A box read with other dead segments is another cell of the 512 a layout may have. Each penalty clock here has
  // four formats over the same four digit boxes and three lamps: 7 cells whole, 15 when each format names another
  // dead segment. 35 rows are 245 cells, or 525.
  const auto rows = [](int count, bool dead) {
    std::string text = R"({"schema":"hstream-scoreboard-layout-v1","name":"Limit","size":[400,1000],"fields":{)";
    for (int n = 0; n < count; ++n) {
      const std::string y = std::to_string(2 + 12 * n), top = std::to_string(3 + 12 * n);
      const std::string low = std::to_string(8 + 12 * n), point = "[[80," + std::to_string(10 + 12 * n) + ",2,2]]";
      std::vector<std::string> digits;
      for (int i = 0; i < 4; ++i)
        digits.push_back("[" + std::to_string(10 + 12 * i) + "," + y + ",8,10]");
      const std::string colon = "[[70," + top + ",2,2],[70," + low + ",2,2]]";
      const auto format = [&](const char* pattern, int first, int size, const std::string& dots, char letter) {
        std::string spec = std::string("\"") + pattern + "\":{\"digits\":[", entries;
        for (int i = first; i < first + size; ++i) {
          spec += (i > first ? "," : "") + digits[i];
          entries += std::string(i > first ? "," : "") + "\"" + letter + "\"";
        }
        return spec + "],\"dots\":" + dots + (dead ? ",\"dead_segments\":[" + entries + "]" : "") + "}";
      };
      text += std::string(n ? "," : "") + "\"" + (n % 2 ? "away" : "home") + "_penalty_" + std::to_string(n / 2 + 1) +
          "_clock\":{" + format("m:ss", 0, 3, colon, 'a') + "," + format("mm:ss", 0, 4, colon, 'd') + "," +
          format("s.t", 0, 2, point, 'e') + "," + format("ss.t", 0, 3, point, 'f') + "}";
    }
    return text + "}}";
  };
  const auto whole = ReadingLayout::Parse(rows(35, false)), under = ReadingLayout::Parse(rows(34, true));
  Check(whole.ok() && whole->cells.size() == 245, "Expected 245 cells for 35 whole rows");
  Check(under.ok() && under->cells.size() == 510, "Expected 510 cells for 34 rows with dead segments");
  Check(
      refusal(rows(35, true)) == "Home penalty 18 clock (m:ss): Scoreboard profile exceeds 512 distinct cells",
      ("35 rows with dead segments: " + refusal(rows(35, true))).c_str());
}
// A digit with dead segments shows some numerals alike: its code stands for all of them, and the field reads every
// text they allow.
void CheckDeadSegmentsLeaveAlternatives() {
  using hm::scoreboard::kBlank;
  using hm::scoreboard::kUnreadable;
  using hm::scoreboard::NumeralClass;
  using Texts = std::vector<std::string>;
  // The class of a numeral, as the numerals it holds.
  const auto numerals = [](int numeral, int dead) {
    std::string result;
    for (int other = 0; other < 10; ++other)
      if ((NumeralClass(numeral, dead) >> other) & 1)
        result += char('0' + other);
    return result;
  };
  for (int numeral = 0; numeral < 10; ++numeral)
    Check(numerals(numeral, 0) == std::string(1, char('0' + numeral)), "A whole digit shows two numerals alike");
  // Without its top bar a 7 is a 1, without its middle bar an 8 is a 0, without its upper left stroke a 9 is a 3.
  Check(numerals(1, 1) == "17" && numerals(7, 1) == "17" && numerals(8, 1) == "8", "Wrong classes without the top");
  Check(
      numerals(0, 64) == "08" && numerals(8, 64) == "08" && numerals(1, 64) == "1", "Wrong classes without the middle");
  Check(numerals(3, 32) == "39" && numerals(9, 32) == "39" && numerals(4, 32) == "4", "Wrong classes without f");
  // With only the two right strokes and the upper left one working, four numerals light all three.
  Check(numerals(0, 1 + 8 + 16 + 64) == "0489" && numerals(3, 1 + 8 + 16 + 64) == "137", "Wrong classes with b, c, f");
  for (int dead = 0; dead < 128; ++dead)
    for (int numeral = 0; numeral < 10; ++numeral)
      for (int other = 0; other < 10; ++other)
        Check(
            (((NumeralClass(numeral, dead) >> other) & 1) != 0) ==
                (((hm::scoreboard::Glyph(numeral) ^ hm::scoreboard::Glyph(other)) & ~dead & 127) == 0),
            "A class is not the numerals with the same working segments");

  const auto dead = [](const std::string& entries) { return R"(,"dead_segments":)" + entries; };
  const auto layout = ReadingLayout::Parse(DeadLayout(dead(R"(["f","g","a"])"), dead(R"(["adeg","adeg"])")));
  Check(layout.ok(), "Cannot parse the layout with dead segments");
  const auto& clock = layout->fields.at("home_penalty_1_clock").front();
  const auto& score = layout->fields.at("home_score").front();
  const size_t count = layout->cells.size();
  const std::vector<uint8_t> even(2 * count, 100);
  // What the two fields read when the clock's lamps are lit and the digits hold these codes.
  const auto decode = [&](const std::vector<int8_t>& clock_codes, const std::vector<int8_t>& score_codes) {
    std::vector<int8_t> codes(count, kBlank);
    for (int dot : clock.dots)
      codes[dot] = 1;
    for (size_t i = 0; i < clock_codes.size(); ++i)
      codes[clock.digits[i]] = clock_codes[i];
    for (size_t i = 0; i < score_codes.size(); ++i)
      codes[score.digits[i]] = score_codes[i];
    return layout->Decode(7, codes, even);
  };
  // A field's value and its alternatives: one of the two is empty.
  const auto reads = [&](const hm::scoreboard::Observation& read, const char* field, const Texts& expected) {
    const auto& value = read.fields.at(field);
    const auto alternatives = read.alternatives.count(field) ? read.alternatives.at(field) : Texts{};
    if (expected.size() == 1)
      return value == expected.front() && alternatives.empty();
    return !value && alternatives == expected;
  };
  const char* penalty = "home_penalty_1_clock";
  // Every digit in a class of one: a plain read, with no alternatives.
  Check(reads(decode({2, 5, 9}, {}), penalty, {"2:59"}), "A clock whose digits have one numeral each has alternatives");
  // The last digit is 1 or 7.
  Check(reads(decode({1, 5, 1}, {}), penalty, {"1:51", "1:57"}), "Lost the alternatives of a 1 without a top bar");
  // The tens are 0 or 8, and a clock has no 80 seconds: one text is left, and that is a plain read.
  Check(reads(decode({1, 0, 5}, {}), penalty, {"1:05"}), "Kept seconds of 85, or lost 1:05");
  // The minutes are 3 or 9.
  Check(reads(decode({3, 0, 0}, {}), penalty, {"3:00", "9:00"}), "Lost the alternatives of a 3 without f");
  // Every choice of one numeral for each digit, less what the format rules out, lowest first.
  Check(
      reads(decode({3, 0, 1}, {}), penalty, {"3:01", "3:07", "9:01", "9:07"}),
      "Wrong alternatives for three digits with two numerals each");
  // A code stands for its class whichever of its numerals it names, and the kernel names the lowest.
  Check(
      reads(decode({9, 8, 7}, {}), penalty, {"3:01", "3:07", "9:01", "9:07"}), "A class depends on the numeral named");
  // Nothing else changes: an unreadable digit, a dark lamp, a blank digit after a lit one.
  Check(reads(decode({1, kUnreadable, 1}, {}), penalty, {}), "Read a clock past an unreadable digit");
  Check(reads(decode({1, 5, kBlank}, {}), penalty, {}), "Read a clock with a blank last digit");
  Check(reads(decode({kBlank, 5, 1}, {}), penalty, {}), "Read a clock without its minutes");
  // A number: with a, d, e and g dead a 5 is a 6, a 1 is a 3 or a 7, and a 0 is a 4, an 8 or a 9. A leading zero
  // is no part of a number, and a blank leading digit is none either.
  const char* home = "home_score";
  Check(reads(decode({}, {kBlank, 5}), home, {"5", "6"}), "Wrong alternatives for a number of one lit digit");
  Check(reads(decode({}, {kBlank, 1}), home, {"1", "3", "7"}), "Wrong alternatives for a class of three");
  Check(
      reads(decode({}, {0, 5}), home, {"5", "6", "45", "46", "85", "86", "95", "96"}),
      "Lost a read of eight alternatives, or kept a leading zero");
  // More than eight are no read: nine, and twelve.
  Check(reads(decode({}, {1, 1}), home, {}), "Kept nine alternatives");
  Check(reads(decode({}, {0, 1}), home, {}), "Kept twelve alternatives");
  Check(reads(decode({}, {5, kBlank}), home, {}), "Read a number with a blank last digit");
  // A field with alternatives has no value: nothing of them is in the record.
  const auto read = decode({1, 5, 1}, {kBlank, 5});
  Check(!read.fields.at(penalty) && !read.fields.at(home) && read.alternatives.size() == 2, "Expected two fields");
  const auto record = Json::Parse(read.JsonLine());
  Check(
      record.Get("fields").Get(penalty).Dump() == "null" && record.Get("fields").Get(home).Dump() == "null" &&
          record.Dump().find("1:57") == std::string::npos && record.Dump().find("alternatives") == std::string::npos,
      "A record carries a read's alternatives");
  // A dim leading digit is blank whatever class its code stands for: the tens of the score, a ninth as bright.
  {
    std::vector<int8_t> codes(count, kBlank);
    std::vector<uint8_t> strengths(2 * count, 0);
    codes[score.digits[0]] = 0;
    codes[score.digits[1]] = 5;
    for (const size_t light : {size_t{0}, count}) {
      strengths[light + score.digits[0]] = 20;
      strengths[light + score.digits[1]] = 180;
    }
    Check(
        reads(layout->Decode(0, codes, strengths), home, {"5", "6"}), "A dim leading digit with a class was not blank");
  }
  // Two formats that both read are competing interpretations, also when one of them has alternatives.
  const auto two = ReadingLayout::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Two","size":[100,40],"fields":{"game_clock":{)"
      R"("m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[18,2,1,2],[18,7,1,2]],)"
      R"("dead_segments":["","","a"]},)"
      R"("s.t":{"digits":[[20,1,7,11],[30,1,7,11]],"dots":[[28,10,1,2]]}}}})");
  // Three digits and two lamps, then the tenths format's own lamp and its view of the last digit.
  Check(two.ok() && two->cells.size() == 7, "Expected the last digit as two cells");
  {
    const auto& formats = two->fields.at("game_clock");
    std::vector<int8_t> codes(two->cells.size(), kBlank);
    const std::vector<uint8_t> level(2 * two->cells.size(), 100);
    for (int dot : formats[0].dots)
      codes[dot] = 1;
    codes[formats[1].dots[0]] = 0;
    codes[formats[0].digits[0]] = 2;
    codes[formats[0].digits[1]] = 3;
    codes[formats[0].digits[2]] = 1;
    codes[formats[1].digits[1]] = 1;
    auto minutes = two->Decode(0, codes, level);
    Check(reads(minutes, "game_clock", {"2:31", "2:37"}), "One format with alternatives did not read");
    codes[formats[1].dots[0]] = 1;
    auto both = two->Decode(0, codes, level);
    Check(reads(both, "game_clock", {}), "Two formats read, one of them with alternatives");
  }
  // A clock in tenths has no 60 seconds either. A whole tens digit that reads 6 gives no value. One without its
  // lower left stroke shows 5 and 6 alike, and the 5 alone is left: a plain read.
  for (const bool whole : {true, false}) {
    const auto seconds = ReadingLayout::Parse(
        std::string(R"({"schema":"hstream-scoreboard-layout-v1","name":"Tenths","size":[100,40],"fields":{)") +
        R"("game_clock":{"ss.t":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[28,10,1,2]])" +
        (whole ? "" : dead(R"(["e","",""])")) + "}}}}");
    Check(seconds.ok() && seconds->cells.size() == 4, "Cannot parse a clock in tenths");
    const auto& format = seconds->fields.at("game_clock").front();
    const std::vector<uint8_t> level(2 * seconds->cells.size(), 100);
    const auto tens = [&](int8_t code) {
      std::vector<int8_t> codes(seconds->cells.size(), kBlank);
      codes[format.dots[0]] = 1;
      codes[format.digits[0]] = code;
      codes[format.digits[1]] = 3;
      codes[format.digits[2]] = 2;
      return seconds->Decode(0, codes, level);
    };
    Check(reads(tens(5), "game_clock", {"53.2"}), "Lost 53.2, or left it between 53.2 and 63.2");
    Check(reads(tens(6), "game_clock", whole ? Texts{} : Texts{"53.2"}), "Kept 63 seconds in tenths, or lost 53.2");
  }
}
// A game clock, then nine penalty clocks, each with a colon, in the order given.
std::string PenaltyLayout(const std::vector<int>& order, const char* radius) {
  std::string text = R"({"schema":"hstream-scoreboard-layout-v1","name":"Rows","size":[100,200],)";
  text += radius;
  // The game clock shares its first digit with the first penalty row and its colon with none.
  text += R"("fields":{"home_score":{"number":{"digits":[[60,1,7,11],[70,1,7,11]]}},"game_clock":{)"
          R"("m:ss":{"digits":[[10,20,7,11],[70,20,7,11],[80,20,7,11]],"dots":[[68,22,1,2],[68,27,1,2]]},)"
          R"("s.t":{"digits":[[70,20,7,11],[80,20,7,11]],"dots":[[78,30,1,2]]}})";
  for (int n : order) {
    const auto y = std::to_string(20 * n);
    const auto dot = "[18," + std::to_string(20 * n + 2) + ",1,2],[18," + std::to_string(20 * n + 7) + ",1,2]";
    text += ",\"home_penalty_" + std::to_string(n) + "_clock\":{\"m:ss\":{\"digits\":[[10," + y + ",7,11],[20," + y +
        ",7,11],[30," + y + ",7,11]],\"dots\":[" + dot + "]}}";
  }
  return text + "}}";
}
void CheckFieldAnchors() {
  const std::vector<int> order{9, 1, 2, 3, 4, 5, 6, 7, 8};
  const auto layout = ReadingLayout::Parse(PenaltyLayout(order, R"("clock_registration_radius":12,)"));
  Check(layout.ok(), "Cannot parse the layout with penalty rows");
  const auto& registration = layout->registration;
  Check(registration.count == 1 && registration.local_count == 8, "Expected the game clock and eight local anchors");
  const auto anchor = [&](int cell) { return layout->cells[cell].anchor; };
  // The fields anchor in the order of the document; the ninth stays with the game clock.
  for (size_t i = 0; i < order.size(); ++i) {
    const auto& format = layout->fields.at("home_penalty_" + std::to_string(order[i]) + "_clock").front();
    const int expected = i < 8 ? static_cast<int>(i) + 1 : 0;
    for (const auto* cells : {&format.digits, &format.dots})
      for (int cell : *cells)
        Check(anchor(cell) == expected, "A penalty row's cell follows the wrong anchor");
    if (i < 8)
      Check(
          registration.locals[i][0] == format.dots[0] && registration.locals[i][1] == format.dots[1] &&
              layout->cells[format.dots[0]].y == 20 * order[i] + 2 && layout->cells[format.dots[1]].dot,
          "A local anchor is not its field's colon");
  }
  // A box that the game clock and a penalty row both read is two cells.
  const auto& clock = layout->fields.at("game_clock");
  const auto& row = layout->fields.at("home_penalty_1_clock").front();
  const auto& shared = layout->cells[row.digits[0]];
  const auto& kept = layout->cells[clock[0].digits[0]];
  Check(
      row.digits[0] != clock[0].digits[0] && shared.x == kept.x && shared.y == kept.y && kept.anchor == 0,
      "A shared box follows one anchor");
  for (const auto& format : clock)
    for (const auto* cells : {&format.digits, &format.dots})
      for (int cell : *cells)
        Check(anchor(cell) == 0, "The game clock follows a local anchor");
  Check(
      registration.formats[0].dots[0] == clock[0].dots[0] && layout->cells[clock[0].dots[0]].x == 68,
      "The game clock's anchor lost its lamps");
  for (int cell : layout->fields.at("home_score").front().digits)
    Check(anchor(cell) == 0, "A score follows a local anchor");
  // 2 score digits, 9 rows of 5, the game clock's 3 digits and 3 lamps: no cell is left unread.
  Check(layout->cells.size() == 2 + 9 * 5 + 6, "Kept a cell that no field reads");

  // Without a radius nothing registers, and the shared box is one cell again.
  const auto plain = ReadingLayout::Parse(PenaltyLayout(order, ""));
  Check(
      plain.ok() && !plain->registration.local_count && plain->cells.size() == 2 + 9 * 5 + 5,
      "A layout without a radius re-centred a field");
  for (const auto& cell : plain->cells)
    Check(cell.anchor == 0, "A layout without a radius has a cell on a local anchor");

  // The first format with a colon is the anchor, and every format of the field follows it.
  const auto two = ReadingLayout::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Two","size":[100,40],"clock_registration_radius":4,"fields":{
"game_clock":{"s.t":{"digits":[[60,1,7,11],[70,1,7,11]],"dots":[[68,10,1,2]]}},
"away_penalty_1_clock":{
"s.t":{"digits":[[20,1,7,11],[30,1,7,11]],"dots":[[28,10,1,2]]},
"mm:ss":{"digits":[[1,1,7,11],[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[18,3,1,2],[18,8,1,2]]},
"m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[19,3,1,2],[19,8,1,2]]}}
}})");
  Check(two.ok() && two->registration.local_count == 1, "Expected one local anchor");
  const auto& formats = two->fields.at("away_penalty_1_clock");
  Check(
      two->registration.locals[0][0] == formats[1].dots[0] && two->cells[formats[1].dots[0]].x == 18,
      "The anchor is not the first format with a colon");
  for (const auto& format : formats)
    for (const auto* cells : {&format.digits, &format.dots})
      for (int cell : *cells)
        Check(two->cells[cell].anchor == 1, "A format of an anchored field stays with the game clock");
}
// The kernel's registration scratch: a score for each translation of the game clock, an offset pair for the game
// clock and one for each field that follows a colon of its own, then whether the game clock's lamps were found.
void CheckRegistrationScratch() {
  using hm::scoreboard::RegistrationFound;
  using hm::scoreboard::RegistrationScores;
  using hm::scoreboard::RegistrationScratch;
  const auto sizes = [](const absl::StatusOr<ReadingLayout>& layout) {
    Check(layout.ok(), "Cannot parse a layout for the registration scratch");
    const auto& registration = layout->registration;
    return std::array<int, 3>{
        RegistrationScores(registration), RegistrationFound(registration), RegistrationScratch(registration)};
  };
  const std::vector<int> order{9, 1, 2, 3, 4, 5, 6, 7, 8};
  // A radius of 12 and eight rows: 25 x 25 scores, nine pairs, then the flag.
  Check(
      sizes(ReadingLayout::Parse(PenaltyLayout(order, R"("clock_registration_radius":12,)"))) ==
          std::array<int, 3>{625, 643, 644},
      "Wrong scratch for a game clock and eight rows");
  // Nothing registers without a radius, and the kernel has no scratch then.
  Check(
      sizes(ReadingLayout::Parse(PenaltyLayout(order, "")))[2] == 0,
      "A layout without a radius has a registration scratch");
  // A game clock alone: its scores, its pair and the flag.
  const auto alone = ReadingLayout::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Alone","size":[100,40],"clock_registration_radius":4,)"
      R"("fields":{"game_clock":{"s.t":{"digits":[[60,1,7,11],[70,1,7,11]],"dots":[[68,10,1,2]]}}}})");
  Check(sizes(alone) == std::array<int, 3>{81, 83, 84}, "Wrong scratch for a game clock alone");
  // A game clock with no lamp to register on, only an implicit decimal, and two rows: no scores. The pairs
  // remain for the rows, and the flag says that the game clock was not found.
  const auto lampless = ReadingLayout::Parse(
      R"({"schema":"hstream-scoreboard-layout-v1","name":"Rows only","size":[100,60],"clock_registration_radius":4,)"
      R"("fields":{"game_clock":{"ss.t":{"implicit_decimal":true,"digits":[[40,1,7,11],[50,1,7,11],[62,1,7,11]],)"
      R"("dark_dots":[[59,3,1,2],[59,8,1,2]],"blank_digits":[[72,1,7,11]]}},)"
      R"("home_penalty_1_clock":{"m:ss":{"digits":[[10,21,7,11],[20,21,7,11],[30,21,7,11]],)"
      R"("dots":[[18,23,1,2],[18,28,1,2]]}},)"
      R"("away_penalty_1_clock":{"m:ss":{"digits":[[10,41,7,11],[20,41,7,11],[30,41,7,11]],)"
      R"("dots":[[18,43,1,2],[18,48,1,2]]}}}})");
  Check(
      lampless.ok() && !lampless->registration.count && lampless->registration.local_count == 2,
      "Expected two rows and no game clock lamp");
  Check(sizes(lampless) == std::array<int, 3>{0, 6, 7}, "Wrong scratch for rows without a game clock lamp");
}
void CheckClockErrors() {
  auto check = [&](const char* pattern, const char* boxes, std::initializer_list<const char*> details) {
    auto doc = Json::Parse(kLayout);
    Json formats;
    formats.Set(pattern, Json::Parse(boxes));
    auto fields = doc.Get("fields");
    fields.Set("away_penalty_1_clock", formats);
    doc.Set("fields", fields);
    auto layout = ReadingLayout::Parse(doc.Dump());
    const std::string message(layout.status().message());
    Check(
        !layout.ok() && message.find(std::string("Away penalty 1 clock (") + pattern + ")") == 0,
        "Missing failing field and clock format");
    for (const auto* text : details)
      Check(message.find(text) != std::string::npos, "Clock diagnostic lost box counts or instructions");
  };
  check(
      "m:ss",
      R"({"digits":[[1,1,7,11]],"dots":[]})",
      {"1 of 3 Digit boxes", "0 of 2 Lit separator boxes", "upper and lower colon dots"});
  check("mm:ss", R"({"dots":[[1,1,1,1]]})", {"0 of 4 Digit boxes", "1 of 2 Lit separator boxes"});
  check(
      "s.t",
      R"({"digits":[],"dots":[[1,1,1,1],[2,1,1,1],[3,1,1,1]]})",
      {"0 of 2 Digit boxes", "3 of 1 Lit separator boxes", "decimal point", "Remove the extra boxes"});
  check(
      "ss.t",
      R"({"implicit_decimal":true,"digits":[],"dots":[[1,1,1,1]]})",
      {"0 of 3 Digit boxes", "1 of 0 Lit separator boxes", "Leave Lit separator empty"});
  check(
      "s.t",
      R"({"implicit_decimal":true,"digits":[[1,1,7,11],[10,1,7,11]],"dark_dots":[[1,1,1,1]]})",
      {"1 of 2 Dark separator boxes", "0 Blank digit boxes", "both unlit colon dots"});
}
void CheckSettings() {
  // The shipped baseline publishes three readings a second, and reads no board without a rink's layout.
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), "Cannot load the baseline");
  auto options = ResolveReadingSettings(baseline->values);
  Check(
      options.ok() && options->per_second == 3 && !options->log_readings && options->profile.empty() &&
          options->display == hm::scoreboard::DisplayMode::kReal,
      "The baseline does not resolve to three readings a second of the real board");
  Check(
      options.ok() && options->record_timeline && options->record_max_bytes == 67108864,
      "The baseline does not resolve to a run that keeps its timeline, of at most 64 MiB");
  auto config = YAML::Load(
      "{rink: {scoreboard: {display: real, readings: {per_second: 1, log: false, record: false, "
      "record_max_bytes: 67108864, layout: null}}}}");
  auto board = config["rink"]["scoreboard"];
  options = ResolveReadingSettings(config);
  Check(options.ok() && options->profile.empty(), "Default should leave reader off");
  board["readings"]["layout"] = "";
  Check(ResolveReadingSettings(config).ok(), "Cannot request disabled readings from the command line");
  board["display"] = "generated";
  Check(!ResolveReadingSettings(config).ok(), "Generated display without a calibrated layout");
  auto pattern = (std::filesystem::temp_directory_path() / "scoreboard-fields-XXXXXX").string();
  Check(mkdtemp(pattern.data()) != nullptr, "Cannot create private test directory");
  const std::filesystem::path dir(pattern);
  const auto path = dir / "arena,=layout.json";
  std::ofstream(path) << kLayout;
  board["readings"]["layout"] = "file://" + dir.string() + "/arena%2C%3Dlayout.json";
  const auto missing_teams = ResolveReadingSettings(config).status();
  board["teams"] = YAML::Clone(baseline->values["rink"]["scoreboard"]["teams"]);
  options = ResolveReadingSettings(config);
  // The interval's former key, beside a layout read from a file.
  const std::string former = "rink.scoreboard.readings.sample_ms", rate = "rink.scoreboard.readings.per_second";
  const auto names = [](const absl::Status& status, const std::string& key) {
    return !status.ok() && status.message().find(key) != absl::string_view::npos;
  };
  for (const bool enabled : {false, true}) {
    board["readings"]["log"] = enabled;
    const auto logging = ResolveReadingSettings(config);
    Check(logging.ok() && logging->log_readings == enabled, "Lost the explicit reading logging choice");
  }
  for (const char* invalid : {"null", "invalid", "1", "[]", "{}"}) {
    board["readings"]["log"] = YAML::Load(invalid);
    Check(
        names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.log"),
        "Accepted an invalid reading logging choice");
  }
  board["readings"].remove("log");
  Check(
      names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.log"),
      "Accepted a missing reading logging choice");
  board["readings"]["log"] = false;
  // Whether the run keeps its readings, and how many bytes of them.
  for (const bool enabled : {false, true}) {
    board["readings"]["record"] = enabled;
    const auto keeping = ResolveReadingSettings(config);
    Check(keeping.ok() && keeping->record_timeline == enabled, "Lost the explicit choice to keep the readings");
  }
  for (const char* invalid : {"null", "invalid", "1", "[]", "{}"}) {
    board["readings"]["record"] = YAML::Load(invalid);
    Check(
        names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.record must"),
        "Accepted an invalid choice to keep the readings");
  }
  board["readings"].remove("record");
  Check(
      names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.record must"),
      "Accepted a missing choice to keep the readings");
  board["readings"]["record"] = false;
  for (const char* bytes : {"1024", "67108864"}) {
    board["readings"]["record_max_bytes"] = YAML::Load(bytes);
    const auto bounded = ResolveReadingSettings(config);
    Check(bounded.ok() && bounded->record_max_bytes == std::stoull(bytes), "Lost a bound the reader accepts");
  }
  for (const char* invalid : {"null", "many", "1023", "67108865", "-1", "1.5", "[]"}) {
    board["readings"]["record_max_bytes"] = YAML::Load(invalid);
    Check(
        names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.record_max_bytes"),
        "Accepted an invalid bound of the kept readings");
  }
  board["readings"].remove("record_max_bytes");
  Check(
      names(ResolveReadingSettings(config).status(), "rink.scoreboard.readings.record_max_bytes"),
      "Accepted a missing bound of the kept readings");
  board["readings"]["record_max_bytes"] = 67108864;
  Check(names(missing_teams, "rink.scoreboard.teams.home.name"), "Generated display accepted missing team labels");
  Check(
      options.ok() && options->teams && options->teams->home.name == "HOME" && options->teams->away.name == "AWAY" &&
          options->teams->home.rgb == 0xf0f7ff && options->teams->away.rgb == 0xf0f7ff,
      "The shipped graphic changed its team labels or colors");
  for (const char* side : {"home", "away"}) {
    const auto path = std::string("rink.scoreboard.teams.") + side;
    auto team = board["teams"][side];
    const auto original = YAML::Clone(team);
    for (const char* name :
         {"",
          "-Bears",
          " Jets",
          "Jets ",
          "Ice,Bears",
          "A/B",
          "A=B",
          "A;B",
          "A\nB",
          "Städt",
          "0123456789012345678901234"}) {
      team["name"] = name;
      Check(names(ResolveReadingSettings(config).status(), path + ".name"), "Accepted an invalid team name");
    }
    team["name"] = "O'Brien & Sons (U18)-AAA";
    for (const char* color : {"#abc", "FFFFFF", "#zz0000", "#ffffff00", "#123456 "}) {
      team["color"] = color;
      Check(names(ResolveReadingSettings(config).status(), path + ".color"), "Accepted an invalid team color");
    }
    team.remove("color");
    Check(names(ResolveReadingSettings(config).status(), path + ".color"), "Accepted a missing team color");
    team["color"] = "#00eAfF";
    const auto custom = ResolveReadingSettings(config);
    Check(
        custom.ok() && custom->teams &&
            (std::string_view(side) == "home" ? custom->teams->home : custom->teams->away).rgb == 0x00eaff,
        "A 24-character name or mixed-case color did not resolve");
    team = original;
  }
  board["readings"]["sample_ms"] = 1000;
  const auto file_layout = ResolveReadingSettings(config).status();
  board["readings"].remove("sample_ms");
  std::filesystem::remove_all(dir);
  Check(
      options.ok() && options->profile == kLayout && options->display == hm::scoreboard::DisplayMode::kGenerated,
      "Encoded absolute draft path failed");
  Check(names(file_layout, former) && names(file_layout, rate), "A layout file was read beside the former key");
  board["readings"]["layout"] = "file://another-host/path";
  Check(!ResolveReadingSettings(config).ok(), "Accepted remote file URI");
  board["display"] = "real";
  board.remove("teams"); // Real and hidden displays can still read without team settings.
  board["readings"]["layout"] = YAML::Node();
  Json catalog, profiles, rinks;
  catalog.Set("version", int64_t{1});
  profiles.Set("north", Json::Parse(kLayout));
  rinks.Set("oak-rink", "managed:north");
  catalog.Set("rinks", rinks);
  catalog.Set("layouts", profiles);
  board["readings"]["catalog"] = catalog.Dump();
  board["readings"]["layout"] = "@rink";
  Check(ResolveReadingSettings(config)->profile.empty(), "Inherited a layout without a rink");
  config["stitching"]["rink_config"] = "oak-rink";
  Check(!ResolveReadingSettings(config)->profile.empty(), "Lost the rink layout");
  board["readings"]["layout"] = YAML::Node();
  Check(ResolveReadingSettings(config)->profile.empty(), "Explicit off did not override the rink");
  config["stitching"]["rink_config"] = "another-rink";
  board["readings"]["layout"] = "managed:north";
  Check(!ResolveReadingSettings(config)->profile.empty(), "Lost the explicit game layout");
  board["display"] = "none";
  board["teams"] = "unused";
  const auto hidden = ResolveReadingSettings(config);
  Check(hidden.ok() && !hidden->profile.empty() && !hidden->teams, "Team labels interfered with hidden readings");
  board["display"] = "real";
  board["readings"]["layout"] = "managed:missing";
  Check(!ResolveReadingSettings(config).ok(), "Accepted a missing named layout");
  // The rate is a whole number from 1 to 1000, with a layout in use and without one.
  for (const bool reading : {false, true}) {
    board["readings"]["layout"] = reading ? YAML::Node("managed:north") : YAML::Node();
    for (const auto& [text, value] : {std::pair{"1", 1}, std::pair{"60", 60}, std::pair{"1000", 1000}}) {
      board["readings"]["per_second"] = text;
      options = ResolveReadingSettings(config);
      Check(options.ok() && options->per_second == uint64_t(value), "Lost a rate the reader accepts");
      Check(options->profile.empty() != reading, "A rate changed which layout is in use");
    }
    // Twenty digits are more than any number the rate could be read into holds. A sign and a space are no
    // digits, before the number or after it.
    for (const char* text :
         {"0", "1001", "1.5", "-1", "1e2", "0x10", "ten", "", "99999999999999999999", "+5", " 5", "5 "}) {
      board["readings"]["per_second"] = text;
      Check(names(ResolveReadingSettings(config).status(), rate), "Accepted a rate that is not 1 to 1000 in digits");
    }
    board["readings"]["per_second"] = YAML::Node();
    Check(names(ResolveReadingSettings(config).status(), rate), "Accepted a null rate");
    board["readings"].remove("per_second");
    Check(names(ResolveReadingSettings(config).status(), rate), "Accepted a configuration without a rate");
    board["readings"]["per_second"] = 1;
  }
  // The reader itself takes the same range and refuses the rest by the same name.
  for (const uint64_t accepted : {1, 1000})
    Check(hm::scoreboard::Reader::Create(kLayout, accepted, false).ok(), "The reader refused a rate from 1 to 1000");
  for (const uint64_t refused : {0, 1001})
    Check(
        names(hm::scoreboard::Reader::Create(kLayout, refused, false).status(), rate),
        "The reader took a rate out of range");
  // A configuration that still carries the interval's former key is refused where a board is read, and the
  // refusal names both keys. A null still carries the key. A run that reads no board never read it.
  for (const auto& value : {YAML::Node(1000), YAML::Node()}) {
    board["readings"]["sample_ms"] = value;
    board["readings"]["layout"] = "managed:north";
    const auto refused = ResolveReadingSettings(config).status();
    Check(names(refused, former) && names(refused, rate), "The former key was read or ignored beside a layout");
    board["readings"]["layout"] = YAML::Node();
    options = ResolveReadingSettings(config);
    Check(options.ok() && options->profile.empty(), "The former key stopped a run that reads no board");
  }
}
} // namespace
int main() {
  try {
    CheckFields();
    const auto adjusted = hm::scoreboard::AlignedReadingProfile(kLayout, {3, 4, 36, 22});
    Check(adjusted.ok(), "Could not scale game layout");
    const auto aligned = ReadingLayout::Parse(*adjusted);
    Check(aligned.ok() && aligned->cells.size() == 6, "Shared pixels split across formats");
    const auto& digit = aligned->cells[aligned->fields.at("home_score")[0].digits[0]];
    Check(digit.x == 3 && digit.y == 4 && digit.w == 7 && digit.h == 22, "Wrong fitted digit");
    const auto& dot = aligned->cells[aligned->fields.at("away_penalty_2_clock")[0].dots[0]];
    Check(dot.x == 20 && dot.y == 6 && dot.w == 1 && dot.h == 4, "Wrong fitted separator");
    Check(!hm::scoreboard::AlignedReadingProfile(kLayout, {0, 0, 2, 2}).ok(), "Accepted collapsed digit boxes");
    CheckDimDigits();
    CheckDeadSegmentsOfALayout();
    CheckDeadSegmentsBesideOtherLayoutRules();
    CheckDeadSegmentsLeaveAlternatives();
    CheckFieldAnchors();
    CheckRegistrationScratch();
    CheckClockErrors();
    CheckSettings();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
}
