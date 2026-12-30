// What a line with the render sink is refused of unit 31b's four settings (SettingsBesideAPreview.h): each of
// the four by its own words, what is passed over (a setting that is off, the rink map on a line that writes
// no archive, a key that decides no archive's bitrate), which of two is said, what the launcher's resolvers
// refuse in their words, a setting that does not convert, and that the reading makes nothing.
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked.
//
//   SettingsBesideAPreviewTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include <set>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/SettingsBesideAPreview.h"

namespace {
using namespace launch_test;
using Sinks = std::set<std::string>;

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kSettings[] = "pipeline.ds-playtracker.private-properties.";
// A preview alone, beside the sink that discards, and beside each archive.
const Sinks kAlone{"RENDER"}, kDiscards{"RENDER", "FAKE"};
const Sinks kProgram{"RENDER", "ENCODE_FILE"}, kCopy{"RENDER", "ENCODE_PROGRAM_4K_FILE"};
const Sinks kMobile{"RENDER", "ENCODE_PROGRAM_MOBILE_FILE"}, kStitched{"RENDER", "ENCODE_STITCHED_FILE"};
const Sinks kFour{
    "RENDER", "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};

const std::string kFramed = std::string(kSettings) + "rink-camera-enable=1";
const std::string kInterval = "pipeline.primary-gie.interval=1";
const std::string kMap = "output.rink-map.enable=true";
const std::string kKey = "runtime.amd.output.bitrate_kbps=20000";

const std::string kBesideFraming =
    "a preview beside a camera framed by the rink map "
    "(pipeline.ds-playtracker.private-properties.rink-camera-enable with the render sink)";
const std::string kBesideAnInterval =
    "a preview beside a detector that passes frames by (pipeline.primary-gie.interval with the render sink)";
const std::string kBesideTheMap =
    "a preview beside the rink map on an archive (output.rink-map.enable with the render sink)";
const std::string kBesideTheKey =
    "a preview beside an archive at the launcher's bitrate key "
    "(runtime.amd.output.bitrate_kbps with the render sink)";

std::optional<std::string> Beside(const std::vector<std::string>& options, const Sinks& sinks) {
  return amd::SettingsNotPlayedBesideAPreview(Resolved(options), sinks);
}

void Refused(const std::vector<std::string>& options, const Sinks& sinks, const std::string& words, const char* why) {
  const auto said = Beside(options, sinks);
  Expect(said == words, std::string(why) + ": " + Text(said));
}

void Played(const std::vector<std::string>& options, const Sinks& sinks, const char* why) {
  const auto said = Beside(options, sinks);
  Expect(!said, std::string(why) + ": " + Text(said));
}

void TestFraming() {
  Refused({kFramed}, kAlone, kBesideFraming, "a framed camera beside a preview alone");
  Refused({kFramed}, kDiscards, kBesideFraming, "beside a preview and the sink that discards");
  Refused({kFramed}, kFour, kBesideFraming, "beside a preview and the four archives");
  Refused(
      {kFramed, std::string(kSettings) + "rink-camera-frame-goals=1"},
      kAlone,
      kBesideFraming,
      "with an adjustment named");
  Played({std::string(kSettings) + "rink-camera-enable=0"}, kAlone, "framing named off is no framing");
  Played({std::string(kSettings) + "rink-camera-adaptive-zoom=1"}, kAlone, "an adjustment with framing off is none");
  // What the launcher's resolver refuses of the settings, in its words, framed or not.
  Refused(
      {std::string(kSettings) + "rink-camera-anticipation=1"},
      kAlone,
      std::string(kLaunchers) +
          "pipeline.ds-playtracker.private-properties.rink-camera-anticipation is not a rink-framing setting",
      "a name of the group that is no setting");
  Refused(
      {kFramed,
       std::string(kSettings) + "rink-camera-anticipate=0",
       std::string(kSettings) + "rink-camera-frame-goals=0",
       std::string(kSettings) + "rink-camera-adaptive-zoom=0"},
      kAlone,
      std::string(kLaunchers) + "Select a rink-framing adjustment or turn off rink-aware framing",
      "framing with every adjustment off");
}

void TestTheInterval() {
  Refused({kInterval}, kAlone, kBesideAnInterval, "an interval of one beside a preview alone");
  Refused({"pipeline.primary-gie.interval=4"}, kProgram, kBesideAnInterval, "an interval of four beside an archive");
  // The admission bounds the number before this is asked; here any number that is not nought is an interval.
  Refused({"pipeline.primary-gie.interval=-1"}, kAlone, kBesideAnInterval, "a number below nought is not nought");
  Played({"pipeline.primary-gie.interval=0"}, kAlone, "an interval of nought is none");
  Played({}, kAlone, "the structural file's own interval is nought");
  const auto worded = Beside({"pipeline.primary-gie.interval=often"}, kAlone);
  Expect(
      Text(worded).rfind("a Program launch whose settings do not read: ", 0) == 0,
      "an interval that is no number is a setting that does not read: " + Text(worded));
}

void TestTheMap() {
  for (const Sinks* sinks : {&kProgram, &kCopy, &kMobile, &kStitched, &kFour})
    Refused({kMap}, *sinks, kBesideTheMap, "the rink map beside a preview and an archive");
  // A line that writes no archive has nothing to draw the map on.
  Played({kMap}, kAlone, "the rink map named beside a preview alone");
  Played({kMap}, kDiscards, "and beside a preview and the sink that discards");
  Played({"output.rink-map.enable=false"}, kFour, "the rink map named off");
  Played({}, kFour, "a preview beside the four archives, with nothing of the four");
  // Settings the map's own resolver refuses, in its words, with archives and without.
  for (const Sinks* sinks : {&kFour, &kAlone})
    Refused(
        {kMap, "output.rink-map.size=huge"},
        *sinks,
        std::string(kLaunchers) + "Invalid output.rink-map size, position or pool-frames (2..32)",
        "the map's settings as its resolver refuses them");
}

void TestTheKey() {
  Refused({kKey}, kProgram, kBesideTheKey, "the key beside a preview and the Program archive");
  Refused({kKey}, kCopy, kBesideTheKey, "beside a preview and the 4K copy");
  Refused({kKey}, kFour, kBesideTheKey, "beside a preview and the four archives");
  // A key that decides no archive's bitrate changes nothing: the launcher reads it for neither the mobile
  // copy nor the stitched archive, a line without an archive has none, and an archive's own bitrate outranks
  // it.
  Played({kKey}, kMobile, "the key beside the mobile copy alone");
  Played({kKey}, kStitched, "the key beside the stitched archive alone");
  Played({kKey}, kAlone, "the key beside a preview alone");
  Played({kKey}, kDiscards, "the key beside a preview and the sink that discards");
  Played({kKey, "pipeline.sink2.bitrate=30000000"}, kProgram, "the Program archive's own bitrate beside the key");
  Played({kKey, "pipeline.sink6.bitrate=30000000"}, kCopy, "the copy's own bitrate beside the key");
  Refused(
      {kKey, "pipeline.sink6.bitrate=30000000"},
      kFour,
      kBesideTheKey,
      "the copy's own bitrate leaves the Program archive's to the key");
  // What the launcher's resolver of its archives refuses of a line with the key, in its words.
  Refused(
      {kKey, "pipeline.sink2.codec=1"},
      kProgram,
      std::string(kLaunchers) + "AMD archives require a nonnegative sink ID and hardware HEVC",
      "the key beside an H.264 Program archive");
}

void TestWhichIsSaid() {
  // One line with more than one of the four: the first of framing, the interval, the map and the key.
  Refused({kFramed, kInterval, kMap, kKey}, kFour, kBesideFraming, "the four together: framing is said");
  Refused({kInterval, kMap, kKey}, kFour, kBesideAnInterval, "the last three together: the interval is said");
  Refused({kMap, kKey}, kFour, kBesideTheMap, "the last two together: the map is said");
  // Each refusal is of the pattern a preview's other refusals have.
  for (const std::string* words : {&kBesideFraming, &kBesideAnInterval, &kBesideTheMap, &kBesideTheKey}) {
    const std::string end = " with the render sink)";
    Expect(
        words->rfind("a preview beside ", 0) == 0 && words->size() > end.size() &&
            words->compare(words->size() - end.size(), end.size(), end) == 0,
        "the words begin and end as a preview's refusals do: " + *words);
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-settings-beside-a-preview", argv + 1);
  const auto plain = amd::ProgramLaunchNotPlayed(Resolved());
  Expect(!plain, "the one application plays Program of the test's game: " + Text(plain));
  // The game has its map's file, so that a framed launch is one the readings before this one play.
  std::ofstream(tree.state / "rink-map.yaml") << "a map's file\n";
  const std::string before = Listing(tree.root);

  TestFraming();
  TestTheInterval();
  TestTheMap();
  TestTheKey();
  TestWhichIsSaid();
  Expect(Listing(tree.root) == before, "the readings left the test's tree as it was");
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
