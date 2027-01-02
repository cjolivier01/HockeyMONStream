// The shape of a sheet of stills: every value comes from the baseline's `shifts.stills`, and a key that is
// missing or that is not what it has to be is refused by its name.
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "yaml-cpp/yaml.h"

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

// The block as the baseline ships it.
constexpr char kShipped[] =
    "shifts:\n"
    "  stills:\n"
    "    columns: 6\n"
    "    cell_width: 240\n"
    "    cell_height: 320\n"
    "    caption_height: 24\n"
    "    gap: 6\n"
    "    margin: 0.25\n"
    "    around_seconds: 5\n";

// The shipped block with one key given another value; `-` takes the key away.
YAML::Node With(const std::string& key, const std::string& value) {
  YAML::Node config = YAML::Load(kShipped);
  if (value == "-")
    config["shifts"]["stills"].remove(key);
  else
    config["shifts"]["stills"][key] = YAML::Load(value);
  return config;
}

void Shipped(const std::string& baseline_path) {
  // The baseline that ships resolves, to the values the block states.
  const YAML::Node baseline = YAML::LoadFile(baseline_path);
  const auto stills = ResolveStillSettings(baseline);
  expect(stills.ok(), "The shipped baseline resolves: " + Said(stills.status()));
  if (!stills.ok())
    return;
  expect(stills->columns == 6, "Six cells a row");
  expect(stills->cell_width == 240 && stills->cell_height == 320, "A cell of 240 by 320 pixels");
  expect(stills->caption_height == 24 && stills->gap == 6, "Strips of 24 pixels, six pixels between two cells");
  expect(stills->margin == 0.25, "A quarter of the box's larger side around it");
  expect(stills->around_ms == 5000, "Five seconds around a shift");
  // Every key the block holds is one that is read: a key without a reader would be a value nothing uses.
  expect(baseline["shifts"]["stills"].size() == 7, "The baseline's shifts.stills holds the seven keys that are read");
  // The same text as this test states it.
  const auto again = ResolveStillSettings(YAML::Load(kShipped));
  expect(
      again.ok() && again->columns == stills->columns && again->cell_width == stills->cell_width &&
          again->cell_height == stills->cell_height && again->caption_height == stills->caption_height &&
          again->gap == stills->gap && again->margin == stills->margin && again->around_ms == stills->around_ms,
      "The block as the test states it is the shipped one");
}

void Keys() {
  struct Key {
    const char* name;
    // What the refusal says the key has to be.
    const char* must;
    std::vector<std::string> taken, refused;
  };
  // What is no number, for every key; and what is a number and no whole one, for the keys that count.
  const std::vector<std::string> no_number = {
      "",
      "soon",
      "-1",
      "+1",
      "1e2",
      "0x10",
      "1_0",
      "1:30",
      ".5",
      "[1]",
      "{a: 1}",
      "1 2",
      "~",
      "0b1",
      "1,5",
      "'1 '",
      "1./",
      "1.a",
      "1.5x",
      "1.5.5",
      "18446744073709551616",
      "100000000000000000000",
      "true"};
  const std::vector<std::string> not_whole = {"5.", "5.0", "5.5", "1.2345"};
  const std::vector<Key> keys = {
      {"columns", "must be a whole number from 1 to 32", {"1", "6", "32", "007"}, {"0", "33", "1000000000"}},
      {"cell_width",
       "must be a whole number of pixels from 32 to 1024",
       {"32", "240", "1024"},
       {"0", "31", "1025", "2048"}},
      {"cell_height",
       "must be a whole number of pixels from 32 to 1024",
       {"32", "320", "1024"},
       {"0", "31", "1025", "4096"}},
      {"caption_height",
       "must be a whole number of pixels from 8 to 128",
       {"8", "24", "128"},
       {"0", "7", "129", "1000"}},
      {"gap", "must be a whole number of pixels from 0 to 64", {"0", "6", "64"}, {"65", "100"}},
      {"margin",
       "must be a number from 0 to 4",
       {"0", "0.25", "0.125", "1", "4", "4.000"},
       {"4.001", "5", "1.2345", "5."}},
      {"around_seconds",
       "must be a number of seconds from 0 to 600",
       {"0", "5", "2.5", "600"},
       {"600.001", "601", "3600", "1.2345", "5."}},
  };
  for (const Key& key : keys) {
    const std::string name = std::string("shifts.stills.") + key.name;
    // Without the key, the resolver says that it is missing, by its name.
    const absl::Status missing = ResolveStillSettings(With(key.name, "-")).status();
    expect(
        absl::IsInvalidArgument(missing) && missing.message() == name + " is missing",
        "A missing key is refused by its name: " + Said(missing));
    for (const std::string& value : key.taken)
      expect(ResolveStillSettings(With(key.name, value)).ok(), name + " takes " + value);
    std::vector<std::string> refused = key.refused;
    refused.insert(refused.end(), no_number.begin(), no_number.end());
    if (std::string(key.must).find("whole") != std::string::npos)
      refused.insert(refused.end(), not_whole.begin(), not_whole.end());
    for (const std::string& value : refused) {
      const absl::Status status = ResolveStillSettings(With(key.name, value)).status();
      expect(
          absl::IsInvalidArgument(status) && status.message() == name + " " + key.must,
          name + " refuses [" + value + "] by its name and what it has to be: " + Said(status));
    }
  }
  // What each becomes.
  expect(ResolveStillSettings(With("columns", "12"))->columns == 12, "Twelve cells a row");
  expect(ResolveStillSettings(With("cell_width", "100"))->cell_width == 100, "A cell's width");
  expect(ResolveStillSettings(With("cell_height", "200"))->cell_height == 200, "A cell's height");
  expect(ResolveStillSettings(With("caption_height", "40"))->caption_height == 40, "A strip's height");
  expect(ResolveStillSettings(With("gap", "0"))->gap == 0, "No gap");
  expect(ResolveStillSettings(With("margin", "0.125"))->margin == 0.125, "An eighth around the box");
  expect(ResolveStillSettings(With("around_seconds", "2.5"))->around_ms == 2500, "2.5 s is 2500 ms");
  // A block that is none.
  const absl::Status none = ResolveStillSettings(YAML::Load("shifts: {video: {}}")).status();
  expect(
      absl::IsInvalidArgument(none) && none.message() == "shifts.stills.columns is missing",
      "A baseline without the block: " + Said(none));
  const absl::Status scalar = ResolveStillSettings(YAML::Load("shifts: {stills: 7}")).status();
  expect(absl::IsInvalidArgument(scalar), "A block that is no map: " + Said(scalar));
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_still_settings_test BASELINE.yaml\n";
    return EXIT_FAILURE;
  }
  Shipped(argv[1]);
  Keys();
  if (ok)
    std::cout << "shift_still_settings_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
