#include "hstream/src/libs/scoreboard/Reading.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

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
  digits[home.digits[1]] = 0;
  digits[clock.digits[1]] = 5;
  digits[clock.digits[2]] = 9;
  for (int i : clock.dots)
    digits[i] = 1;
  const auto record = Json::Parse(layout->Decode(75, digits).JsonLine());
  const auto values = record.Get("fields");
  Check(
      record.Integer("time_ns", 75, 75) == 75 && values.Integer("home_score", 0, 0) == 0,
      "Lost game time or visible zero");
  Check(values.Get("away_penalty_2_clock").Integer("milliseconds", 59000, 59000) == 59000, "Wrong clock units");
  digits[clock.digits[1]] = 6;
  Check(!layout->Decode(0, digits).fields.at("away_penalty_2_clock"), "Accepted 0:69");
  digits[home.digits[0]] = 1;
  digits[home.digits[1]] = hm::scoreboard::kBlank;
  Check(!layout->Decode(0, digits).fields.at("home_score"), "Accepted trailing blank");
  auto doc = Json::Parse(kLayout);
  doc.Set("clock_registration_radius", int64_t(32));
  auto no_clock = ReadingLayout::Parse(doc.Dump());
  Check(no_clock.ok() && !no_clock->registration.count, "A penalty clock must not anchor a board");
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
  auto config = YAML::Load("{rink: {scoreboard: {display: real, readings: {sample_ms: 1000, layout: null}}}}");
  auto board = config["rink"]["scoreboard"];
  auto options = ResolveReadingSettings(config);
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
  options = ResolveReadingSettings(config);
  std::filesystem::remove_all(dir);
  Check(
      options.ok() && options->profile == kLayout && options->display == hm::scoreboard::DisplayMode::kGenerated,
      "Encoded absolute draft path failed");
  board["readings"]["layout"] = "file://another-host/path";
  Check(!ResolveReadingSettings(config).ok(), "Accepted remote file URI");
  board["display"] = "real";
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
  board["readings"]["layout"] = "managed:missing";
  Check(!ResolveReadingSettings(config).ok(), "Accepted a missing named layout");
  board["readings"]["layout"] = YAML::Node();
  board["readings"]["sample_ms"] = 0;
  Check(!ResolveReadingSettings(config).ok(), "Accepted a zero sample interval");
}
} // namespace
int main() {
  try {
    CheckFields();
    CheckClockErrors();
    CheckSettings();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
}
