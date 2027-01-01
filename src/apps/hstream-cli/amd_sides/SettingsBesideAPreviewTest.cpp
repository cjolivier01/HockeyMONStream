// What a line with the render sink and the sink that discards is refused of unit 31b's settings
// (SettingsBesideAPreview.h): a framed camera and a detector's interval, each by its own words; that a preview
// alone or beside archives is refused none of the four; that the sink that discards alone, and a line with a
// third sink, are no line of this reading; what is passed over beside the sink that discards (a setting that
// is off, the rink map and the launcher's bitrate key, which need an archive); which of two is said; what the
// launcher's resolver refuses in its words; a setting that does not convert; an interval and a framed camera
// that the game's own settings or the account's name; and that the reading makes nothing.
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked.
//
//   SettingsBesideAPreviewTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, units 31b and 31e.
#include <set>
#include <string>
#include <tuple>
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
    "a preview and the sink that discards beside a camera framed by the rink map "
    "(pipeline.ds-playtracker.private-properties.rink-camera-enable with RENDER and FAKE)";
const std::string kBesideAnInterval =
    "a preview and the sink that discards beside a detector that passes frames by "
    "(pipeline.primary-gie.interval with RENDER and FAKE)";
// A preview that stands alone, and one beside each archive and beside the four: lines whose launches play.
const std::vector<const Sinks*> kPlayed{&kAlone, &kProgram, &kCopy, &kMobile, &kStitched, &kFour};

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
  Refused({kFramed}, kDiscards, kBesideFraming, "a framed camera beside a preview and the sink that discards");
  Refused(
      {kFramed, std::string(kSettings) + "rink-camera-frame-goals=1"},
      kDiscards,
      kBesideFraming,
      "with an adjustment named");
  Played({std::string(kSettings) + "rink-camera-enable=0"}, kDiscards, "framing named off is no framing");
  Played({std::string(kSettings) + "rink-camera-adaptive-zoom=1"}, kDiscards, "an adjustment with framing off is none");
  // A preview alone or beside archives plays a framed camera.
  for (const Sinks* sinks : kPlayed)
    Played({kFramed}, *sinks, "a framed camera beside a preview that stands alone or beside archives");
  // What the launcher's resolver refuses of the settings, in its words, framed or not, beside the sink that
  // discards. On any other line this reading says nothing of them: the readings before it have.
  const std::vector<std::string> unadjusted{
      kFramed,
      std::string(kSettings) + "rink-camera-anticipate=0",
      std::string(kSettings) + "rink-camera-frame-goals=0",
      std::string(kSettings) + "rink-camera-adaptive-zoom=0"};
  Refused(
      {std::string(kSettings) + "rink-camera-anticipation=1"},
      kDiscards,
      std::string(kLaunchers) +
          "pipeline.ds-playtracker.private-properties.rink-camera-anticipation is not a rink-framing setting",
      "a name of the group that is no setting");
  Refused(
      unadjusted,
      kDiscards,
      std::string(kLaunchers) + "Select a rink-framing adjustment or turn off rink-aware framing",
      "framing with every adjustment off");
  Played(unadjusted, kAlone, "of a preview alone this reading says nothing, also of what the resolver refuses");
}

void TestTheInterval() {
  Refused({kInterval}, kDiscards, kBesideAnInterval, "an interval of one beside a preview and the sink that discards");
  // The admission bounds the number before this is asked; here any number that is not nought is an interval.
  Refused({"pipeline.primary-gie.interval=4"}, kDiscards, kBesideAnInterval, "an interval of four");
  Refused({"pipeline.primary-gie.interval=-1"}, kDiscards, kBesideAnInterval, "a number below nought is not nought");
  Played({"pipeline.primary-gie.interval=0"}, kDiscards, "an interval of nought is none");
  Played({}, kDiscards, "the structural file's own interval is nought");
  // The structural file names an interval. A configuration that names none passes no frame by.
  amd::ProgramLaunch unnamed = Resolved();
  Expect(
      unnamed.configuration.values["pipeline"]["primary-gie"].remove("interval"),
      "the test's configuration names the detector's interval");
  const auto none = amd::SettingsNotPlayedBesideAPreview(unnamed, kDiscards);
  Expect(!none, "a configuration that names no interval has none: " + Text(none));
  // A preview alone or beside archives plays an interval.
  for (const Sinks* sinks : kPlayed)
    Played({kInterval}, *sinks, "an interval beside a preview that stands alone or beside archives");
  const auto worded = Beside({"pipeline.primary-gie.interval=often"}, kDiscards);
  Expect(
      Text(worded).rfind("a Program launch whose settings do not read: ", 0) == 0,
      "an interval that is no number is a setting that does not read: " + Text(worded));
  Played({"pipeline.primary-gie.interval=often"}, kAlone, "which a preview alone is not asked here");
}

void TestTheLine() {
  // The reading is of one line, the render sink and the sink that discards and no third. The sink that
  // discards alone has no preview, and a line with a third sink is none the start-up opens: of either the
  // reading says nothing.
  const Sinks discards_alone{"FAKE"}, with_an_archive{"FAKE", "RENDER", "ENCODE_FILE"};
  for (const Sinks* sinks : {&discards_alone, &with_an_archive}) {
    Played({kFramed}, *sinks, "a framed camera on a line that is not a preview and the sink that discards alone");
    Played({kInterval}, *sinks, "an interval on such a line");
    Played({kFramed, kInterval, kMap, kKey}, *sinks, "the four together on such a line");
  }
}

void TestTheMapAndTheKey() {
  // The rink map on an archive and the launcher's bitrate key are played beside a preview and archives, and
  // beside a preview alone and beside the sink that discards they have no archive: nothing is refused of
  // either on any line, whatever the map's own settings are.
  for (const Sinks* sinks : {&kAlone, &kDiscards, &kProgram, &kCopy, &kMobile, &kStitched, &kFour}) {
    Played({kMap}, *sinks, "the rink map named beside a preview");
    Played({kKey}, *sinks, "the launcher's bitrate key named beside a preview");
    Played({kMap, "output.rink-map.size=huge"}, *sinks, "the map's settings are not read here");
    Played({kKey, "pipeline.sink2.codec=1"}, *sinks, "nor the archives the key stands beside");
    Played({}, *sinks, "a preview with nothing of the four");
  }
}

void TestWhichIsSaid() {
  // One line with more than one of the four: framing before the interval, and nothing for the other two.
  Refused({kFramed, kInterval, kMap, kKey}, kDiscards, kBesideFraming, "the four together: framing is said");
  Refused({kInterval, kMap, kKey}, kDiscards, kBesideAnInterval, "the last three together: the interval is said");
  Played({kMap, kKey}, kDiscards, "the last two together: nothing is said");
  Played({kFramed, kInterval, kMap, kKey}, kFour, "the four together beside a preview and the four archives");
  // Each refusal is of the pattern the refusals beside a preview and the sink that discards have.
  for (const std::string* words : {&kBesideFraming, &kBesideAnInterval}) {
    const std::string end = " with RENDER and FAKE)";
    Expect(
        words->rfind("a preview and the sink that discards beside ", 0) == 0 && words->size() > end.size() &&
            words->compare(words->size() - end.size(), end.size(), end) == 0,
        "the words begin and end as the refusals beside the sink that discards do: " + *words);
  }
}

void TestALowerLayer(const Tree& tree) {
  // An interval, and a framed camera, that a layer below the launch's own names: the game's own settings, and
  // the account's. The launch's line names neither and the launch has it all the same: refused beside the sink
  // that discards, played beside a preview alone and beside an archive, and nothing written by the readings.
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  for (const fs::path& layer : {tree.settings, account}) {
    const std::string of = layer == tree.settings ? "the game's own settings name" : "the account's settings name";
    const YAML::Node kept = YAML::LoadFile(layer.string());
    YAML::Node passes = YAML::Clone(kept);
    passes["pipeline"]["primary-gie"]["interval"] = 1;
    YAML::Node frames = YAML::Clone(kept);
    frames["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"] = 1;
    for (const auto& [holds, words, what] :
         {std::tuple<YAML::Node, std::string, std::string>{passes, kBesideAnInterval, "an interval "},
          std::tuple<YAML::Node, std::string, std::string>{frames, kBesideFraming, "a framed camera "}}) {
      Write(layer, holds);
      const std::string written = Listing(tree.root);
      Refused({}, kDiscards, words, (what + of + ", beside a preview and the sink that discards").c_str());
      Played({}, kAlone, (what + of + ", beside a preview alone").c_str());
      Played({}, kProgram, (what + of + ", beside a preview and the Program archive").c_str());
      Expect(Listing(tree.root) == written, "the readings wrote nothing, with " + what + of);
    }
    Write(layer, kept);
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
  TestTheLine();
  TestTheMapAndTheKey();
  TestWhichIsSaid();
  Expect(Listing(tree.root) == before, "the readings left the test's tree as it was");
  TestALowerLayer(tree);
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
