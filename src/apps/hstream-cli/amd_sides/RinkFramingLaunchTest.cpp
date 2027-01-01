// What the start-up reads of a Program launch whose camera is framed by the rink map (RinkFramingLaunch.h):
// what the AMD launcher's resolver refuses of the play tracker's rink-framing settings, each in the resolver's
// words and for a launch that does not frame too, a game without a map's file in the words the launcher ends
// such a launch with, where the reading stands among the others of Program's line, and that the words are
// the ones the launcher's source, the configurator's and the map's own load have; and a framed launch that
// makes its alignment again (unit 30b).
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked. Every
// reading is held to writing nothing below the test's tree; the map's load, which takes the game's locks, is
// asked once at the end, for its own sentence.
//
//   RinkFramingLaunchTest BASELINE APPLICATION CAMERA INFERENCE AmdPipelineApp.cpp configurator.cpp
// docs/gpu-backend-one-application-plan.md, units 31b and 30b.
#include <string>
#include <vector>

#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/RinkFramingLaunch.h"

namespace {
using namespace launch_test;

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kSettings[] = "pipeline.ds-playtracker.private-properties.";

std::string Setting(const std::string& name, const std::string& value) {
  return std::string(kSettings) + name + "=" + value;
}
const std::string kFramed = Setting("rink-camera-enable", "1");

std::optional<std::string> Framing(const std::vector<std::string>& options, const fs::path& overlay = {}) {
  return amd::RinkFramingNotPlayed(Resolved(options, overlay));
}

void TestTheSettings(const Tree& tree) {
  // A launch that does not frame, and names nothing of the group: played.
  Expect(!Framing({}), "a launch that does not frame is played: " + Text(Framing({})));
  Expect(!Framing({Setting("rink-camera-enable", "0")}), "and one that names framing off");
  Expect(!Framing({Setting("rink-camera-enable", "false")}), "by either spelling");
  // What the launcher's resolver refuses, which it asks of every launch of its shared graph, framed or not.
  const auto refused = [&](const std::vector<std::string>& options, const std::string& words, const std::string& why) {
    const auto said = Framing(options);
    Expect(said == kLaunchers + words, why + ": " + Text(said));
  };
  const std::string group = "pipeline.ds-playtracker.private-properties";
  refused(
      {Setting("rink-camera-anticipation", "1")},
      group + ".rink-camera-anticipation is not a rink-framing setting",
      "a name of the group that is no setting, with framing off");
  refused(
      {kFramed, Setting("rink-camera-zoom", "1")},
      group + ".rink-camera-zoom is not a rink-framing setting",
      "and with framing on");
  refused(
      {"pipeline.ds-playtracker.rink-camera-enable=1"},
      "pipeline.ds-playtracker.rink-camera-enable is not read there; set " + group + ".rink-camera-enable",
      "a setting written beside the two groups");
  refused(
      {"pipeline.ds-playtracker.properties.rink-camera-frame-goals=1"},
      "pipeline.ds-playtracker.properties.rink-camera-frame-goals is not read there; set " + group +
          ".rink-camera-frame-goals",
      "a setting written among the typed properties");
  refused(
      {Setting("rink_camera_enable", "1")},
      group + ".rink_camera_enable must be spelled with dashes: rink-camera-enable",
      "a setting spelled with underscores");
  refused(
      {Setting("rink-camera-enable", "2")},
      group + ".rink-camera-enable must be 0, 1, false or true: 2",
      "a switch that is none");
  refused(
      {Setting("rink-camera-adaptive-zoom", "yes")},
      group + ".rink-camera-adaptive-zoom must be 0, 1, false or true: yes",
      "an adjustment that is none, with framing off");
  // Framing with no adjustment, in the words the NVIDIA configurator has too.
  refused(
      {kFramed,
       Setting("rink-camera-anticipate", "0"),
       Setting("rink-camera-frame-goals", "0"),
       Setting("rink-camera-adaptive-zoom", "0")},
      "Select a rink-framing adjustment or turn off rink-aware framing",
      "framing with every adjustment off");
  Expect(
      !Framing(
          {Setting("rink-camera-anticipate", "0"),
           Setting("rink-camera-frame-goals", "0"),
           Setting("rink-camera-adaptive-zoom", "0")}),
      "every adjustment off with framing off is no framing");
  // A group that is no map, which an overlay can make of it.
  const fs::path overlay = tree.root / "group.yaml";
  Write(overlay, YAML::Load("pipeline: {ds-playtracker: {properties: 3}}"));
  const auto typed = Framing({}, overlay);
  Expect(
      typed == std::string(kLaunchers) + "pipeline.ds-playtracker.properties must be a map",
      "the typed properties as no map: " + Text(typed));
  fs::remove(overlay);
}

void TestTheMap(const Tree& tree) {
  const fs::path map = tree.state / "rink-map.yaml";
  const std::string no_map = std::string(kLaunchers) +
      "Rink-aware framing cannot start: Save a reviewed rink map before using rink-aware framing or the mini-map. "
      "Open Rink map and goals to review and save the map, or turn off rink-aware framing.";
  // A launch that frames, of a game without the map's file: the launcher's sentence, before the claim.
  Expect(Framing({kFramed}) == no_map, "a framed launch of a game without a map: " + Text(Framing({kFramed})));
  Expect(!Framing({}), "the same game without framing is played");
  // The file as the load reads it first: a regular file, of the load's bound at most, and no link.
  fs::create_directory(map);
  Expect(Framing({kFramed}) == no_map, "a directory in the map's place is no map");
  fs::remove(map);
  std::ofstream(tree.root / "elsewhere.yaml") << "a map\n";
  fs::create_symlink(tree.root / "elsewhere.yaml", map);
  Expect(Framing({kFramed}) == no_map, "a link in the map's place is not followed");
  fs::remove(map);
  std::ofstream(map) << std::string(512 * 1024 + 1, 'x');
  Expect(Framing({kFramed}) == no_map, "a file past the load's bound is no map");
  fs::remove(map);
  std::ofstream(map) << std::string(512 * 1024, 'x');
  Expect(!Framing({kFramed}), "a file of the load's bound is read: " + Text(Framing({kFramed})));
  fs::remove(map);
  // With its file the launch is played by this reading: what the map holds is the load's to judge, once the
  // game is claimed.
  std::ofstream(map) << "not a map at all\n";
  Expect(!Framing({kFramed}), "a framed launch of a game that has a map's file is played: " + Text(Framing({kFramed})));
  Expect(
      !Framing({kFramed, Setting("rink-camera-frame-goals", "1"), Setting("rink-camera-adaptive-zoom", "true")}),
      "with every adjustment on");
  Expect(
      !Framing({kFramed, Setting("rink-camera-game-directory", "/elsewhere")}),
      "the game's directory is a name of the group a launch may hold: the application names its own");
  // Among the readings of Program's line: the admission is asked first, in its words, and a camera planned
  // over a recording beside framing is refused before either, in the shared words.
  const auto whole = [](const std::vector<std::string>& options) {
    return amd::ProgramLaunchNotPlayed(Resolved(options));
  };
  Expect(!whole({kFramed}), "Program's line with framing is played: " + Text(whole({kFramed})));
  const auto untracked = whole({kFramed, "pipeline.ds-playtracker.enable=0"});
  Expect(
      untracked ==
          std::string(
              "what the AMD launcher's admission refuses: AMD Program currently requires "
              "pipeline.ds-playtracker.enable=1"),
      "framing without the play tracker is the admission's to refuse: " + Text(untracked));
  const auto planned = whole(
      {kFramed,
       "telemetry.reuse.mode=tracks",
       "telemetry.reuse.database=game_telemetry-1.db",
       "telemetry.reuse.run_id=run",
       "rink.camera.look_ahead.enabled=true"});
  Expect(
      planned ==
          std::string(
              "a camera planned over a recording: The look-ahead camera and rink-aware framing both decide "
              "the Program frame: turn one of them off"),
      "a camera planned over a recording beside framing is refused in the shared words: " + Text(planned));
  const auto misspelled = whole({Setting("rink-camera-anticipation", "1")});
  Expect(
      misspelled ==
          std::string(kLaunchers) +
              "pipeline.ds-playtracker.private-properties.rink-camera-anticipation is not a rink-framing setting",
      "Program's line refuses a name that is no setting, with framing off: " + Text(misspelled));
  fs::remove(map);
  Expect(whole({kFramed}) == no_map, "and a framed launch of a game without a map: " + Text(whole({kFramed})));
  fs::remove(tree.root / "elsewhere.yaml");
}

// A framed launch that the start-up sees make its alignment (unit 30b): refused by the game's name and by why
// the alignment is made, whatever the game holds in the map's place; a launch that frames nothing, and one
// whose framing does not resolve, are not this question's.
void TestANewAlignment(const Tree& tree) {
  const auto over = [](const std::vector<std::string>& options, const std::string& why) {
    return amd::RinkFramingOverANewAlignment(Resolved(options), why);
  };
  const auto words = [&](const std::string& why) {
    return "a camera framed by the rink map on a launch that makes its alignment: the reviewed rink map of " +
        tree.game.filename().string() + " is of the alignment the launch replaces (" + why +
        "), and rink-aware framing could not start behind the calibration";
  };
  const std::string forced = "--force-reconfigure";
  Expect(over({kFramed}, forced) == words(forced), "a framed launch that is forced: " + Text(over({kFramed}, forced)));
  Expect(
      over({kFramed, Setting("rink-camera-adaptive-zoom", "true")}, "no saved cameras") == words("no saved cameras"),
      "with another adjustment, and why as it is given");
  Expect(!over({}, forced), "a launch that frames nothing: " + Text(over({}, forced)));
  Expect(!over({Setting("rink-camera-enable", "0")}, forced), "and one that names framing off");
  const std::vector<std::string> unresolved{Setting("rink-camera-enable", "2")};
  Expect(
      !over(unresolved, forced),
      "framing that does not resolve is the other question's: " + Text(over(unresolved, forced)));
  Expect(Framing(unresolved).has_value(), "which refuses it");
  // The map's file is not read: the answer is the same with one in its place.
  const fs::path map = tree.state / "rink-map.yaml";
  std::ofstream(map) << "not a map at all\n";
  Expect(over({kFramed}, forced) == words(forced), "the same of a game that has a map's file");
  Expect(!over({}, forced), "and nothing for a launch that frames nothing");
  fs::remove(map);
}

// A framed launch that the start-up sees frame its alignment again (unit 30g): refused by the game's name and
// by why the view is framed again, in a sentence of its own, whatever the game holds in the map's place; a
// launch that frames nothing, and one whose framing does not resolve, are not this question's.
void TestAViewFramedAgain(const Tree& tree) {
  const auto over = [](const std::vector<std::string>& options, const std::string& why) {
    return amd::RinkFramingOverAViewFramedAgain(Resolved(options), why);
  };
  const auto words = [&](const std::string& why) {
    return "a camera framed by the rink map on a launch that frames its alignment again: the reviewed rink map of " +
        tree.game.filename().string() + " is of the view the launch replaces (" + why +
        "), and rink-aware framing could not start behind the view edit";
  };
  const std::string pending = "a view edit is pending: the saved request to frame the alignment again";
  Expect(
      over({kFramed}, pending) == words(pending),
      "a framed launch of a game whose view edit is pending: " + Text(over({kFramed}, pending)));
  Expect(
      over({kFramed, Setting("rink-camera-adaptive-zoom", "true")}, "another view") == words("another view"),
      "with another adjustment, and why as it is given");
  Expect(
      over({kFramed}, pending) != amd::RinkFramingOverANewAlignment(Resolved({kFramed}), pending),
      "and not in the sentence of a launch that makes its alignment");
  Expect(!over({}, pending), "a launch that frames nothing: " + Text(over({}, pending)));
  Expect(!over({Setting("rink-camera-enable", "0")}, pending), "and one that names framing off");
  const std::vector<std::string> unresolved{Setting("rink-camera-enable", "2")};
  Expect(
      !over(unresolved, pending),
      "framing that does not resolve is the other question's: " + Text(over(unresolved, pending)));
  // The map's file is not read: the answer is the same with one in its place.
  const fs::path map = tree.state / "rink-map.yaml";
  std::ofstream(map) << "not a map at all\n";
  Expect(over({kFramed}, pending) == words(pending), "the same of a game that has a map's file");
  fs::remove(map);
}

void TestTheWords(const Tree& tree, char** sources) {
  // The launcher's sentence and the configurator's are one, around the load's reason for a missing file.
  const std::string launcher = Read(sources[0]), configurator = Read(sources[1]);
  const auto quoted = [](const char* words) { return "\"" + std::string(words) + "\""; };
  for (const auto& [name, text] :
       {std::pair<const char*, const std::string&>{"the launcher", launcher}, {"the configurator", configurator}}) {
    Expect(
        text.find(quoted(amd::kFramingCannotStart)) != std::string::npos,
        std::string(name) + " begins the sentence as the constant does");
    Expect(
        text.find(quoted(amd::kFramingReviewTheMap)) != std::string::npos,
        std::string(name) + " ends it as the constant does");
  }
  // The load's own reason for a game without the map's file: the load itself, asked of the test's game. It
  // takes the game's locks, which this test's listing is not held to any more.
  const auto loaded = hm::stitching::LoadPlaybackRinkMap(tree.game);
  Expect(
      absl::IsFailedPrecondition(loaded.status()) && loaded.status().message() == amd::kNoSavedRinkMap,
      "the map's load says a missing map as the constant does: " + loaded.status().ToString());
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 7) {
    std::cout << "expected the baseline, the application's file, the camera's, an inference file, and the sources of "
                 "the launcher and the configurator"
              << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-rink-framing-launch", argv + 1);
  const auto plain = amd::ProgramLaunchNotPlayed(Resolved());
  Expect(!plain, "the one application plays Program of the test's game: " + Text(plain));
  const std::string before = Listing(tree.root);

  TestTheSettings(tree);
  TestTheMap(tree);
  TestANewAlignment(tree);
  TestAViewFramedAgain(tree);
  Expect(Listing(tree.root) == before, "the readings left the test's tree as it was");
  TestTheWords(tree, argv + 5);
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
