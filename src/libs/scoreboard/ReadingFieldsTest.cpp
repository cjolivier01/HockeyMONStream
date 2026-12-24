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
  // The shipped baseline publishes one reading a second, and reads no board without a rink's layout.
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), "Cannot load the baseline");
  auto options = ResolveReadingSettings(baseline->values);
  Check(
      options.ok() && options->per_second == 1 && options->profile.empty() &&
          options->display == hm::scoreboard::DisplayMode::kReal,
      "The baseline does not resolve to one reading a second of the real board");
  auto config = YAML::Load("{rink: {scoreboard: {display: real, readings: {per_second: 1, layout: null}}}}");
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
    Check(hm::scoreboard::Reader::Create(kLayout, accepted).ok(), "The reader refused a rate from 1 to 1000");
  for (const uint64_t refused : {0, 1001})
    Check(
        names(hm::scoreboard::Reader::Create(kLayout, refused).status(), rate), "The reader took a rate out of range");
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
    CheckDimDigits();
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
