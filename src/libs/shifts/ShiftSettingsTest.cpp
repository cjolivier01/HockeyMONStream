// The settings of the shift commands: every value comes from the baseline's `shifts` section, and a key that
// is missing or that is not what it has to be is refused by its name.
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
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

// The section as the baseline ships it.
constexpr char kShipped[] =
    "shifts:\n"
    "  video:\n"
    "    trim_to_play: true\n"
    "    lead_in_seconds: 3\n"
    "    tail_seconds: 5\n"
    "    maximum_stoppage_seconds: 60\n"
    "    merge_gap_seconds: 30\n"
    "    include_inferred: false\n"
    "    routes: [program_4k, program, program_mobile, stitched]\n"
    "    minimum_confidence: 0.5\n"
    "  correct:\n"
    "    drop_share: 0.5\n"
    "    minimum_piece_seconds: 6\n"
    "  review:\n"
    "    below: 0.8\n"
    "    long_shift_seconds: 300\n";

// The shipped section with one key of a block given another value; `-` takes the key away.
YAML::Node With(const char* block, const std::string& key, const std::string& value) {
  YAML::Node config = YAML::Load(kShipped);
  if (value == "-")
    config["shifts"][block].remove(key);
  else
    config["shifts"][block][key] = YAML::Load(value);
  return config;
}

// What a block's resolver says of a configuration.
absl::Status Resolved(const char* block, const YAML::Node& config) {
  if (std::string(block) == "video")
    return ResolveVideoSettings(config).status();
  if (std::string(block) == "review")
    return ResolveReviewSettings(config).status();
  return ResolveCorrectionSettings(config).status();
}

void Shipped(const std::string& baseline_path) {
  // The baseline that ships resolves, to the values the section states.
  const YAML::Node baseline = YAML::LoadFile(baseline_path);
  const auto video = ResolveVideoSettings(baseline);
  const auto correct = ResolveCorrectionSettings(baseline);
  const auto review = ResolveReviewSettings(baseline);
  expect(
      video.ok() && correct.ok() && review.ok(),
      "The shipped baseline resolves: " + Said(video.status()) + ", " + Said(correct.status()) + ", " +
          Said(review.status()));
  if (!video.ok() || !correct.ok() || !review.ok())
    return;
  expect(video->trim_to_play, "The trim is on");
  expect(video->lead_in_ms == 3000 && video->tail_ms == 5000, "Three seconds before, five after");
  expect(
      video->maximum_stoppage_ms == 60000 && video->merge_gap_ms == 30000,
      "A minute of stoppage, half a minute of gap");
  expect(
      !video->include_inferred && video->minimum_confidence == 0.5,
      "No inferred shifts, and a least confidence of a half");
  expect(
      video->routes == std::vector<std::string>({"program_4k", "program", "program_mobile", "stitched"}),
      "The 4K copy first");
  expect(correct->drop_share == 0.5 && correct->minimum_piece_ms == 6000, "Half a shift, six seconds");
  expect(review->below == 0.8 && review->long_shift_ms == 300000, "For review under 0.8, and five minutes are long");
  // Every key the three blocks hold is one that is read: a key without a reader would be a value nothing uses.
  expect(baseline["shifts"]["video"].size() == 8, "The baseline's shifts.video holds the eight keys that are read");
  expect(baseline["shifts"]["correct"].size() == 2, "And shifts.correct the two");
  expect(baseline["shifts"]["review"].size() == 2, "And shifts.review its two");
  expect(baseline["shifts"].size() == 3, "The section holds the three blocks that have a reader");
  // The same text as this test states it.
  const YAML::Node stated = YAML::Load(kShipped);
  const auto again = ResolveVideoSettings(stated);
  expect(
      again.ok() && again->lead_in_ms == video->lead_in_ms && again->routes == video->routes &&
          again->minimum_confidence == video->minimum_confidence,
      "The section as the test states it is the shipped one");
}

void Keys() {
  struct Key {
    const char* block;
    const char* name;
    // What the refusal says the key has to be.
    const char* must;
    std::vector<std::string> taken, refused;
  };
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
      "5.",
      "1.2345",
      "[1]",
      "{a: 1}",
      "1 2",
      "~",
      "0b1",
      "1,5",
      "'1 '",
      // What stands after the point has to be digits: a character below them, one above them, one after them.
      "1./",
      "1.a",
      "1.5x",
      "1.5.5",
      // Two to the power of 64, which is zero to arithmetic that wraps, and a one with twenty zeros.
      "18446744073709551616",
      "100000000000000000000"};
  const std::vector<Key> keys = {
      {"video",
       "trim_to_play",
       "must be true or false",
       {"true", "false"},
       {"yes", "no", "on", "off", "1", "0", "True", "TRUE", "[true]", ""}},
      {"video",
       "lead_in_seconds",
       "must be a number of seconds from 0 to 60",
       {"0", "3", "0.5", "2.125", "60", "60.000", "007"},
       {"60.001", "61", "1000000000"}},
      {"video",
       "tail_seconds",
       "must be a number of seconds from 0 to 60",
       {"0", "5", "59.999", "60"},
       {"60.5", "3600"}},
      {"video",
       "maximum_stoppage_seconds",
       "must be a number of seconds above 0 and at most 86400",
       {"0.001", "60", "86400"},
       {"0", "0.000", "86400.001", "86401"}},
      {"video",
       "merge_gap_seconds",
       "must be a number of seconds from 0 to 3600",
       {"0", "30", "3600"},
       {"3600.001", "3601"}},
      {"video", "include_inferred", "must be true or false", {"true", "false"}, {"maybe", "y", "n", "2", "'false '"}},
      {"video",
       "minimum_confidence",
       "must be a number from 0 to 1",
       {"0", "0.5", "0.999", "1", "1.0"},
       {"1.001", "2", "50"}},
      {"correct",
       "drop_share",
       "must be a number above 0 and at most 1",
       {"0.001", "0.5", "1"},
       {"0", "0.0", "1.001", "2"}},
      {"correct",
       "minimum_piece_seconds",
       "must be a number of seconds from 0 to 3600",
       {"0", "6", "3600"},
       {"3600.5", "7200"}},
      {"review", "below", "must be a number from 0 to 1", {"0", "0.8", "0.999", "1", "1.000"}, {"1.001", "2", "80"}},
      {"review",
       "long_shift_seconds",
       "must be a number of seconds above 0 and at most 86400",
       {"0.001", "300", "86400"},
       {"0", "0.000", "86400.001", "90000"}},
  };
  for (const Key& key : keys) {
    const std::string name = std::string("shifts.") + key.block + "." + key.name;
    // Without the key, the resolver says that it is missing, by its name.
    const absl::Status missing = Resolved(key.block, With(key.block, key.name, "-"));
    expect(
        absl::IsInvalidArgument(missing) && missing.message() == name + " is missing",
        "A missing key is refused by its name: " + Said(missing));
    for (const std::string& value : key.taken)
      expect(Resolved(key.block, With(key.block, key.name, value)).ok(), name + " takes " + value);
    std::vector<std::string> refused = key.refused;
    if (std::string(key.must).find("number") != std::string::npos)
      refused.insert(refused.end(), no_number.begin(), no_number.end());
    for (const std::string& value : refused) {
      const absl::Status status = Resolved(key.block, With(key.block, key.name, value));
      expect(
          absl::IsInvalidArgument(status) && status.message() == name + " " + key.must,
          name + " refuses [" + value + "] by its name and what it has to be: " + Said(status));
    }
  }
  // What a number of seconds becomes: whole milliseconds, to the third decimal.
  expect(ResolveVideoSettings(With("video", "lead_in_seconds", "2.125"))->lead_in_ms == 2125, "2.125 s is 2125 ms");
  expect(ResolveVideoSettings(With("video", "lead_in_seconds", "0.5"))->lead_in_ms == 500, "0.5 s is 500 ms");
  expect(ResolveVideoSettings(With("video", "tail_seconds", "007"))->tail_ms == 7000, "Zeros before a number");
  // Each key's own value is what is resolved, and no other key's: another value than the shipped one.
  expect(
      ResolveVideoSettings(With("video", "maximum_stoppage_seconds", "90"))->maximum_stoppage_ms == 90000,
      "A longest stoppage of 90 s is 90000 ms");
  expect(
      ResolveVideoSettings(With("video", "merge_gap_seconds", "45"))->merge_gap_ms == 45000,
      "A merge gap of 45 s is 45000 ms");
  expect(
      ResolveCorrectionSettings(With("correct", "minimum_piece_seconds", "3.5"))->minimum_piece_ms == 3500,
      "A least piece of 3.5 s is 3500 ms");
  expect(
      ResolveVideoSettings(With("video", "minimum_confidence", "0.125"))->minimum_confidence == 0.125,
      "A share to three decimals");
  expect(ResolveCorrectionSettings(With("correct", "drop_share", "0.75"))->drop_share == 0.75, "Three quarters");
  expect(ResolveReviewSettings(With("review", "below", "0.625"))->below == 0.625, "Five eighths");
  expect(
      ResolveReviewSettings(With("review", "long_shift_seconds", "90.5"))->long_shift_ms == 90500,
      "A long shift to the millisecond");
  expect(ResolveVideoSettings(With("video", "trim_to_play", "false"))->trim_to_play == false, "The trim switched off");
  expect(ResolveVideoSettings(With("video", "include_inferred", "true"))->include_inferred, "Inferred shifts taken");

  // The routes: one or more of the four kinds, each once.
  const std::string routes = "shifts.video.routes";
  const std::string must =
      " must be a list of the kinds of archive a video is cut from, the first that is there: one or more of "
      "program_4k, program, program_mobile and stitched, each once";
  for (const std::string value :
       {"[]",
        "program_4k",
        "[program_4k, program_4k]",
        "[program_8k]",
        "[tracking]",
        "[program_4k, [program]]",
        "{program_4k: 1}",
        "[program_4k, '']",
        "",
        "[Program_4k]",
        "[program_4k, program, program_mobile, stitched, program]"}) {
    const absl::Status status = ResolveVideoSettings(With("video", "routes", value)).status();
    expect(
        absl::IsInvalidArgument(status) && status.message() == routes + must,
        routes + " refuses [" + value + "]: " + Said(status));
  }
  expect(
      ResolveVideoSettings(With("video", "routes", "-")).status().message() == routes + " is missing",
      "The routes are refused by their name when they are missing");
  expect(
      ResolveVideoSettings(With("video", "routes", "[stitched]"))->routes == std::vector<std::string>({"stitched"}),
      "One route");
  expect(
      ResolveVideoSettings(With("video", "routes", "[stitched, program_mobile, program, program_4k]"))->routes ==
          std::vector<std::string>({"stitched", "program_mobile", "program", "program_4k"}),
      "The routes in the order the baseline gives them");
  for (const char* kind : {"program_4k", "program", "program_mobile", "stitched"})
    expect(IsVideoRoute(kind), std::string(kind) + " is a kind of archive");
  for (const char* kind : {"", "program_8k", "tracking", "Program", "stitched "})
    expect(!IsVideoRoute(kind), std::string("[") + kind + "] is none");

  // The first fault is the one that is said: the keys are read in the order of the section.
  YAML::Node two = With("video", "tail_seconds", "soon");
  two["shifts"]["video"].remove("trim_to_play");
  expect(
      ResolveVideoSettings(two).status().message() == "shifts.video.trim_to_play is missing",
      "Of two faults the first is said");
  // A section that is none, and a configuration without one.
  for (const char* text :
       {"{}",
        "shifts: {}",
        "shifts: 5",
        "shifts: [video]",
        "shifts: {video: 5, correct: 6}",
        "shifts: {video: [], correct: []}",
        "shifts:",
        "other: {video: {trim_to_play: true}}"}) {
    const YAML::Node config = YAML::Load(text);
    expect(
        ResolveVideoSettings(config).status().message() == "shifts.video.trim_to_play is missing",
        std::string("A configuration without the section names its first key: ") + text);
    expect(
        ResolveCorrectionSettings(config).status().message() == "shifts.correct.drop_share is missing",
        std::string("And the first key of the other block: ") + text);
    expect(
        ResolveReviewSettings(config).status().message() == "shifts.review.below is missing",
        std::string("And of the third: ") + text);
  }
  // One block does not ask for the other's keys.
  expect(
      ResolveVideoSettings(YAML::Load("shifts: {video: {trim_to_play: true, lead_in_seconds: 3, tail_seconds: 5, "
                                      "maximum_stoppage_seconds: 60, merge_gap_seconds: 30, include_inferred: false, "
                                      "routes: [program], minimum_confidence: 0.5}}"))
          .ok(),
      "The video block alone resolves");
  expect(
      ResolveCorrectionSettings(YAML::Load("shifts: {correct: {drop_share: 0.5, minimum_piece_seconds: 6}}")).ok(),
      "The correct block alone resolves");
  expect(
      ResolveReviewSettings(YAML::Load("shifts: {review: {below: 0.8, long_shift_seconds: 300}}")).ok(),
      "The review block alone resolves");
  // Of the review block's two faults the first is said, too.
  YAML::Node both = With("review", "long_shift_seconds", "long");
  both["shifts"]["review"].remove("below");
  expect(
      ResolveReviewSettings(both).status().message() == "shifts.review.below is missing",
      "The review block's keys are read in the order of the section");
  // A key of a later build is passed over.
  expect(
      Resolved("video", With("video", "later_key", "anything")).ok(), "A key this build does not know is passed over");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_settings_test BASELINE.yaml\n";
    return EXIT_FAILURE;
  }
  Shipped(argv[1]);
  Keys();
  if (ok)
    std::cout << "shift_settings_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
