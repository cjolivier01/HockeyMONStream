// What the start-up reads of a Program launch before a game is claimed (ProgramLaunch.h): the launch
// resolved without writing anything, held equal to what the AMD launcher's own loader resolves for it;
// and what the one application does not play, each by its name, held to the loader's own choice of a
// launch's stages where the loader makes that choice.
//
// From unit 30a the start-up asks, of that reading, what holds whatever the calibration's state
// (ProgramNotPlayedWhateverItsCalibration), and decides a calibration by CalibrationLaunch.h.
// ProgramLaunchNotPlayed and SavedMapsAreOfAnotherCanvas are asked here as the reading of what the AMD
// launcher would play of a line, and LaunchNamesTheCalibration as the rule of a line that only plays: where
// a message below says what "the start-up says" of a game the launcher calibrates first, it is that
// reading's answer.
//
// The game is this test's own, of files that hold nothing, as the loader's own test makes one: no media is
// read and no GPU is asked. Given `--game ID [OPTION...]` and the environment of a launch, the comparison
// is made on that game instead: a private copy of a real one, on a host that has it.
//
// Two things stand between the start-up's document and the one the loader returns. An account that has no
// preferences yet: the loader makes the first-run file and the start-up does not, and the row of that
// account says by what the two then differ. And the one step of the loader's that writes into the
// document it resolved, the play tracker's edge angles (ProgramTrackerEdgeAngles.h): for a game leveled
// under the NONA backend the loader's own `rink.camera.fixed_edge_rotation_angle` is nought once it
// returns, whatever it resolved. So the two documents are compared after that step, which is applied to
// the start-up's as well (Compared); given `--game`, the test says of which value the comparison was.
//
// The settings a playback line may not name are held to the lists the calibration's own code keeps: the
// members of the calibration's claim, which the stitching library writes for this test; and, read from the
// two sources' text, which the test is given, the solve's inputs and the view's keys of the request to
// frame a saved alignment again (StitchingReframe.cpp, snapshot) and the configurator's own lists (the
// keys a view request publishes, the frame count's spellings, the bit depth's two keys, the width's
// spellings). A key added to one of them that a playback line may name, or that this test cannot place,
// fails here.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramTrackerEdgeAngles.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;
using hm::program::LaunchStages;

int failures = 0;
int checked = 0;
// Of the last two configurations Compared held to each other: the leaf the loader's angle step writes, as
// the start-up resolved it and as it stands in both documents after that step. Empty where none were.
std::string compared_after;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

void Write(const fs::path& path, const YAML::Node& value) {
  std::ofstream output(path);
  output << value << '\n';
}

// Every entry below a directory: its name, its kind, and for a file its size, its time and its bytes
// (the bytes of a file of at most `most` bytes). Two listings are equal where nothing was made, removed
// or written.
std::string Listing(const fs::path& root, uintmax_t most = UINTMAX_MAX) {
  std::map<std::string, std::string> entries;
  std::error_code error;
  for (fs::recursive_directory_iterator entry(root, fs::directory_options::skip_permission_denied, error), end;
       !error && entry != end;
       entry.increment(error)) {
    struct stat info{};
    if (lstat(entry->path().c_str(), &info) != 0)
      continue;
    std::string line = S_ISDIR(info.st_mode) ? "directory" : S_ISLNK(info.st_mode) ? "link" : "file";
    if (S_ISREG(info.st_mode)) {
      line += " " + std::to_string(info.st_size) + " " + std::to_string(info.st_mtim.tv_sec) + "." +
          std::to_string(info.st_mtim.tv_nsec);
      if (static_cast<uintmax_t>(info.st_size) <= most) {
        uint64_t hash = 1469598103934665603ull;
        std::ifstream input(entry->path(), std::ios::binary);
        char buffer[1 << 16];
        while (input.read(buffer, sizeof buffer) || input.gcount())
          for (std::streamsize index = 0; index < input.gcount(); ++index)
            hash = (hash ^ static_cast<unsigned char>(buffer[index])) * 1099511628211ull;
        line += " " + std::to_string(hash);
      }
    }
    entries[entry->path().lexically_relative(root).string()] = line;
  }
  std::string listing;
  for (const auto& [name, line] : entries)
    listing += name + ": " + line + "\n";
  return listing;
}

hm::program::AmdPipelineOptions Launch(
    const std::string& game,
    const std::vector<std::string>& options = {},
    const fs::path& overlay = {}) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = game;
  launch.options = options;
  launch.settings_overlay = overlay.string();
  return launch;
}

std::string Said(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("it plays");
}

// One launch as the start-up resolves it and as the launcher's loader does. The start-up's reading comes
// first and may write nothing below `watched`. Where the loader chooses to play Program, the two
// configurations are the same; where it chooses to calibrate first, the start-up says so too. Returns
// what the start-up says of the launch: nothing where the one application plays it.
//
// The two configurations are compared at one point: after the loader's angle step. The loader returns its
// document once it has resolved the play tracker's edge angles, and that step writes. It assigns the
// canonical angle's node into its copy of the play tracker's section, which in yaml-cpp makes the two
// one node; for a game leveled under the NONA backend it then sets the section's angles to nought, and
// `rink.camera.fixed_edge_rotation_angle` of the document it was given with them. The start-up resolves
// that step for nobody and decides nothing by that leaf, so its document keeps what was resolved. The
// step is applied to it here, by the loader's own function, before the two are compared: whatever the
// step writes, it writes into both.
// What the start-up's reading kept for the stitcher at the last comparison, in a few words.
std::string kept_stitcher;

std::optional<std::string> Compared(
    const std::string& game,
    const fs::path& application,
    const std::vector<std::string>& options,
    const fs::path& overlay,
    const fs::path& watched,
    uintmax_t most,
    const std::string& what) {
  const std::string before = Listing(watched, most);
  kept_stitcher.clear();
  const auto mine = amd::ResolveProgramLaunch(Launch(game, options, overlay));
  // What that reading kept for model preparation: what the AMD launcher gives its stitcher (unit 25b).
  const auto stitcher = amd::KeptLauncherStitcher();
  std::optional<std::string> refused;
  if (mine.ok())
    refused = amd::ProgramLaunchNotPlayed(*mine);
  Expect(Listing(watched, most) == before, what + ": the start-up's reading wrote nothing");
  const auto loaders =
      hm::program::LoadProgramLaunchConfig(game, application, options, overlay, LaunchStages::kProgramOrCalibration);
  if (!mine.ok()) {
    Expect(
        !loaders.ok(),
        what + ": what the start-up does not resolve, the loader does not either: " + mine.status().ToString() + " | " +
            loaders.status().ToString());
    return std::string(mine.status().message());
  }
  if (!loaders.ok()) {
    // The loader ends the launch for something it reads once its layers are merged: the start-up refuses
    // the launch in the loader's words.
    Expect(
        refused && *refused == "a Program launch the AMD launcher refuses: " + std::string(loaders.status().message()),
        what + ": what the loader refuses, the start-up refuses in its words: " + Said(refused) + " | " +
            loaders.status().ToString());
    return refused;
  }
  // The stitcher's output buffers and its workspace as the launcher's own loader has them: the count its
  // graph reads where it makes its stitcher (program/StreamingProgram.cpp), the setting it resolves, and
  // which of the workspace's two names a layer above the baseline uses, by the leaves the loader records.
  {
    std::optional<unsigned> buffers;
    try {
      const YAML::Node& values = loaders->configuration.values;
      buffers = values["pipeline"]["hmstitcher"]["num-output-buffers"].as<unsigned>();
    } catch (const std::exception&) {
    }
    const auto& ranks = loaders->configuration.ranks;
    const bool key = ranks.count("runtime.amd.compact_stitch_workspace") != 0;
    const bool property = ranks.count("pipeline.hmstitcher.private-properties.compact-workspace") != 0 ||
        ranks.count("pipeline.hmstitcher.private-properties.compact_workspace") != 0;
    const auto said = [](unsigned count, bool compact, bool key_named, bool property_named) {
      return std::to_string(count) + (compact ? " compact" : " plain") + (key_named ? " key" : "") +
          (property_named ? " named" : "");
    };
    kept_stitcher = stitcher
        ? said(stitcher->output_buffers, stitcher->compact_workspace, stitcher->key_named, stitcher->workspace_named)
        : std::string("nothing");
    Expect(
        buffers ? kept_stitcher == said(*buffers, loaders->amd.compact_stitch_workspace, key, property) : !stitcher,
        what + ": the reading keeps what the launcher gives its stitcher: " + kept_stitcher + " against " +
            (buffers ? said(*buffers, loaders->amd.compact_stitch_workspace, key, property) : std::string("no count")));
  }
  const bool calibrates = loaders->stages != LaunchStages::kProgram;
  const bool says_so = refused && refused->rfind("calibrating: ", 0) == 0;
  Expect(
      calibrates == says_so,
      what + ": the loader " + (calibrates ? "calibrates first" : "plays Program") +
          " and the start-up says: " + (refused ? *refused : "it plays"));
  Expect(mine->game == loaders->game, what + ": the game's directory");
  Expect(YAML::Dump(mine->saved) == YAML::Dump(loaders->saved_game), what + ": the saved settings as they were read");
  compared_after.clear();
  if (!calibrates) {
    const auto angle = [&] {
      const auto leaf = hm::get_node(mine->configuration.values, "rink.camera.fixed_edge_rotation_angle");
      return leaf ? YAML::Dump(*leaf) : std::string("not there");
    };
    const std::string resolved = angle();
    const auto baseline = hm::baseline_config::load();
    const bool stepped =
        baseline.ok() && hm::program::ResolveProgramTrackerEdgeAngles(mine->configuration, baseline->values).ok();
    compared_after = "rink.camera.fixed_edge_rotation_angle was " + resolved + " as the start-up resolved it and is " +
        angle() + " after that step";
    Expect(
        stepped && YAML::Dump(mine->configuration.values) == YAML::Dump(loaders->configuration.values),
        what + ": the resolved configuration is the loader's");
    bool layers = mine->configuration.layers.size() == loaders->configuration.layers.size();
    for (size_t index = 0; layers && index < mine->configuration.layers.size(); ++index)
      layers = YAML::Dump(mine->configuration.layers[index]) == YAML::Dump(loaders->configuration.layers[index]);
    Expect(layers, what + ": its layers are the loader's");
    Expect(mine->configuration.ranks == loaders->configuration.ranks, what + ": and so is each leaf's rank");
  }
  return refused;
}

// A source's text, and the pieces of it this test reads.
std::string TextOf(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

// The text from `begins` up to the first `ends` after it; nothing where either is not there.
std::string Between(const std::string& text, const std::string& begins, const std::string& ends) {
  const size_t from = text.find(begins);
  const size_t to = from == std::string::npos ? from : text.find(ends, from + begins.size());
  return to == std::string::npos ? std::string() : text.substr(from, to - from);
}

// The text from the last `begins` before `ends` up to `ends`; nothing where either is not there.
std::string Before(const std::string& text, const std::string& begins, const std::string& ends) {
  const size_t to = text.find(ends);
  const size_t from = to == std::string::npos ? to : text.rfind(begins, to);
  return from == std::string::npos ? std::string() : text.substr(from, to - from);
}

// Every first group a pattern matches in a text, in the text's order.
std::vector<std::string> Matches(const std::string& text, const std::string& pattern) {
  const std::regex expression(pattern);
  std::vector<std::string> found;
  for (std::sregex_iterator match(text.begin(), text.end(), expression), end; match != end; ++match)
    found.push_back((*match)[1].str());
  return found;
}

// The quoted words of a list written in a source, joined by `joint` where one is given.
std::vector<std::string> Quoted(const std::string& text) {
  return Matches(text, "\"([^\"]*)\"");
}

std::string Joined(const std::vector<std::string>& words, const std::string& joint) {
  std::string joined;
  for (const std::string& word : words)
    joined += (joined.empty() ? "" : joint) + word;
  return joined;
}

// A real game, named by the launch's own environment: the two readings of it.
int OnAGame(const std::string& game, const std::vector<std::string>& options) {
  const auto resolved = amd::ResolveProgramLaunch(Launch(game, options));
  if (!resolved.ok()) {
    std::cout << "the launch does not resolve: " << resolved.status() << std::endl;
    return 1;
  }
  const auto root = hm::baseline_config::resolve_root();
  if (!root.ok()) {
    std::cout << root.status() << std::endl;
    return 1;
  }
  // The game's own state, and its directory's entries: a file of more than 64 MiB by its size and time.
  const auto said =
      Compared(game, *root / "ds_hockey_app_config.yaml", options, {}, resolved->game, 64ull << 20, "the game " + game);
  std::cout << "the game " << game << ": "
            << (compared_after.empty()
                    ? std::string("the two configurations were not compared: the loader does not play Program")
                    : "the two configurations were compared after the loader's angle step: " + compared_after)
            << std::endl;
  std::cout << "the start-up says of the launch: " << Said(said) << std::endl;
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--game")
    return OnAGame(argv[2], {argv + 3, argv + argc});
  if (argc != 7) {
    std::cout << "expected the baseline, the application's file, the camera's, an inference file, and the "
                 "sources of the configurator and of the reframe request"
              << std::endl;
    return 2;
  }
  const std::string configurator_source = TextOf(argv[5]), reframe_source = TextOf(argv[6]);
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-program-launch-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const fs::path configs = root / "configs", games = root / "games", home = root / "home";
  const fs::path game = games / "game", state = game / "_hockeymon", settings = state / "config.yaml";
  for (const fs::path& directory : {configs, state, home})
    fs::create_directories(directory);
  fs::copy_file(argv[1], configs / "baseline.yaml");
  fs::copy_file(argv[2], configs / "ds_hockey_app_config.yaml");
  fs::copy_file(argv[3], configs / fs::path(argv[3]).filename());
  fs::copy_file(argv[4], configs / fs::path(argv[4]).filename());
  const fs::path application = configs / "ds_hockey_app_config.yaml";
  setenv("HOME", home.c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  for (const char* name : {"XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME", "HSTREAM_JOB_MANAGED_RUNTIME"})
    unsetenv(name);

  // A game no launch has settings for is a new game (unit 30a): it resolves, from the layers below a game,
  // with nothing saved, and nothing is made for it.
  auto none = amd::ResolveProgramLaunch(Launch("game"));
  Expect(none.ok(), "a game without saved settings resolves as a new game: " + none.status().ToString());
  Expect(
      none.ok() && none->saved.IsMap() && none->saved.size() == 0 && none->game == games / "game",
      "with nothing saved, under the games' root");
  Expect(!fs::exists(settings) && !fs::exists(home / ".hstream"), "and nothing was made for it");

  // A calibrated game as the loader's own test makes one: saved cameras, the alignment's files, the maps'
  // record, a rink mask and the frame it was made from; and a scoreboard that is switched off, as four
  // corners at nought say.
  YAML::Node saved = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 1.25, right: 0}}}\n"
      "rink: {mask_frame: {selection: '-00:00:01'}, camera: {zoom_in_aggressiveness: 41},"
      " scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}\n"
      "hstream_ui: {stitching_calibration: {status: complete, rink_mask_status: complete, invalidation_id: solve}}\n");
  for (const auto& name : hm::stitching::required_stitch_artifact_names())
    std::ofstream(state / name) << "metadata-only fixture";
  std::ofstream(state / "seam_file.png") << "seam";
  const fs::path provenance = state / hm::stitching::kStitchCanvasProvenanceArtifact;
  const auto write_canvas = [&](bool capped) {
    std::ofstream(provenance)
        << "version=2\nmax-output-width=" << (capped ? 1024 : 0)
        << "\nmax-canvas-dimension=0\nsource-canvas-width=2048\nsource-canvas-height=1024\ncanvas-width="
        << (capped ? 1024 : 2048) << "\ncanvas-height=" << (capped ? 512 : 1024)
        << "\nmax-output-width-applied=" << capped << "\nmax-canvas-dimension-applied=0\n";
  };
  write_canvas(false);
  const fs::path mask = state / "rink_mask_0.png";
  std::ofstream(mask) << "a mask";
  Write(settings, saved);
  const auto compared =
      [&](const std::string& what, const std::vector<std::string>& options = {}, const fs::path& overlay = {}) {
        return Compared("game", application, options, overlay, root, UINTMAX_MAX, what);
      };

  // An account that has no preferences yet. The start-up's reading makes none; the loader's makes the
  // first-run file, and the two configurations differ by nothing but what that file holds.
  {
    const std::string before = Listing(root);
    const auto mine = amd::ResolveProgramLaunch(Launch("game"));
    Expect(mine.ok(), "a calibrated game resolves in an account without preferences: " + mine.status().ToString());
    Expect(Listing(root) == before && !fs::exists(home / ".hstream"), "and the account still has none");
    const auto loaders =
        hm::program::LoadProgramLaunchConfig("game", application, {}, {}, LaunchStages::kProgramOrCalibration);
    Expect(loaders.ok(), "the loader resolves it too: " + loaders.status().ToString());
    if (mine.ok() && loaders.ok()) {
      YAML::Node own = YAML::Clone(mine->configuration.values), theirs = YAML::Clone(loaders->configuration.values);
      const bool same = YAML::Dump(own) == YAML::Dump(theirs);
      own.remove("paths");
      theirs.remove("paths");
      Expect(
          YAML::Dump(own) == YAML::Dump(theirs),
          "the two configurations differ by nothing outside `paths`, which the first-run file names");
      std::cout << "an account without preferences: the loader's configuration is "
                << (same ? "the start-up's" : "the start-up's but for `paths`") << std::endl;
    }
  }

  // From here the account has preferences, as the loader left or as written here.
  fs::create_directories(home / ".hstream");
  YAML::Node user = YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}");
  Write(home / ".hstream" / "hstream.yaml", user);
  compared("a calibrated game");
  const auto plays = compared("a calibrated game, asked again");
  Expect(!plays, "the one application plays Program of a calibrated game: " + Said(plays));

  // A game leveled under the NONA backend, as a real game is once its rink was leveled: its saved framing
  // turns the panorama about two axes. The loader plays Program of it, and its angle step writes the
  // canonical edge angle of the document it returns (Compared). The two documents are the same after that
  // step; the start-up's as it was resolved is not the loader's as it is returned.
  {
    YAML::Node leveled = YAML::Clone(saved);
    leveled["stitching"]["mapping_backend"] = "nona";
    leveled["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, -33.968, 4.298]");
    Write(settings, leveled);
    const auto said = compared("a game leveled under NONA");
    Expect(!said, "the one application plays Program of a game leveled under NONA: " + Said(said));
    Expect(
        !compared_after.empty(),
        "and its two configurations were compared after the loader's angle step: " + compared_after);
    Write(settings, saved);
  }

  // The launch's options and its overlay are layers of the loader's, in the loader's order.
  const fs::path overlay = root / "run,settings=1.yaml";
  Write(overlay, YAML::Load("rink: {camera: {zoom_in_aggressiveness: 77}}\nplayback: {start_seconds: 60}\n"));
  compared("a launch with options", {"hstream_ui.playback_start_time=00:01:02", "video_out.output_width=1920"});
  compared("a launch with an overlay", {}, overlay);
  compared(
      "a launch with both",
      {"rink.camera.zoom_in_aggressiveness=12", "pipeline.ds-playtracker.private-properties.telemetry-db-dir=/t"},
      overlay);
  // What the reading keeps of the stitcher's workspace (unit 25b): a launch that names nothing has the
  // baseline's key, which no layer names; an option, the account and the game each name it, on or off; and
  // the account's own word for the stitcher's property is told apart from the key.
  compared("a calibrated game, for its stitcher");
  Expect(kept_stitcher == "2 compact", "a launch that names nothing keeps the shipped answer: " + kept_stitcher);
  compared("the workspace's key switched off by an option", {"runtime.amd.compact_stitch_workspace=false"});
  Expect(kept_stitcher == "2 plain key", "an option names the key: " + kept_stitcher);
  compared(
      "the workspace's key named by an option with the baseline's value",
      {"runtime.amd.compact_stitch_workspace=true"});
  Expect(kept_stitcher == "2 compact key", "an option that says what the baseline says names it too: " + kept_stitcher);
  // The one private property of the stitcher a line may name (unit 28), its word for each frame's two camera
  // frames, names its own leaf: what the reading keeps for the stitcher is what it keeps without it, alone
  // and beside the key.
  const std::string pairs = "pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1";
  compared("a line that asks for the frames' pairs, for its stitcher", {pairs});
  Expect(
      kept_stitcher == "2 compact",
      "the frames' pairs name nothing of the stitcher's pool or workspace: " + kept_stitcher);
  compared(
      "the frames' pairs beside the workspace's key switched off",
      {pairs, "runtime.amd.compact_stitch_workspace=false"});
  Expect(kept_stitcher == "2 plain key", "and beside them the key is named as without them: " + kept_stitcher);
  {
    YAML::Node named = YAML::Clone(user);
    named["runtime"]["amd"]["compact_stitch_workspace"] = false;
    Write(home / ".hstream" / "hstream.yaml", named);
    compared("the workspace's key switched off by the account");
    Expect(kept_stitcher == "2 plain key", "the account names the key: " + kept_stitcher);
    named = YAML::Clone(user);
    named["pipeline"]["hmstitcher"]["private-properties"]["compact-workspace"] = 0;
    Write(home / ".hstream" / "hstream.yaml", named);
    compared("the stitcher's own property named by the account");
    Expect(kept_stitcher == "2 compact named", "the account names the stitcher's property: " + kept_stitcher);
    Write(home / ".hstream" / "hstream.yaml", user);
    YAML::Node game_names = YAML::Clone(saved);
    game_names["runtime"]["amd"]["compact_stitch_workspace"] = false;
    Write(settings, game_names);
    compared("the workspace's key switched off by the game");
    Expect(kept_stitcher == "2 plain key", "the game names the key: " + kept_stitcher);
    Write(settings, saved);
    compared("a calibrated game again, for its stitcher");
    Expect(kept_stitcher == "2 compact", "and without them the shipped answer again: " + kept_stitcher);
  }
  const auto unread = amd::ResolveProgramLaunch(Launch("game", {}, root / "no-overlay.yaml"));
  Expect(!unread.ok(), "an overlay that is not there does not resolve: " + unread.status().ToString());

  // What the loader chooses its stages by, each changed alone: the start-up says what the loader does.
  const auto calibrating = [](const std::string& why) {
    return "calibrating: the AMD launcher would calibrate game before it plays Program (" + why + ")";
  };
  const auto edited = [&](const std::string& what, const std::string& key, const YAML::Node& value) {
    YAML::Node changed = YAML::Clone(saved);
    YAML::Node at = changed;
    size_t begin = 0;
    for (size_t dot; (dot = key.find('.', begin)) != std::string::npos; begin = dot + 1)
      at.reset(at[key.substr(begin, dot - begin)]);
    at[key.substr(begin)] = value;
    Write(settings, changed);
    const auto said = compared(what);
    Write(settings, saved);
    return said;
  };
  Expect(
      edited("a pending calibration", "hstream_ui.stitching_calibration.status", YAML::Node("pending")) ==
          calibrating("the calibration is pending"),
      "a pending calibration is named");
  for (const char* state_of_mask : {"pending", "omitted"}) {
    const auto said = edited(
        std::string("a rink mask that is ") + state_of_mask,
        "hstream_ui.stitching_calibration.rink_mask_status",
        YAML::Node(state_of_mask));
    Expect(said == calibrating(std::string("the rink mask is ") + state_of_mask), "it is named: " + Said(said));
  }
  {
    const auto said = edited("no saved cameras", "game.videos.left", YAML::Node(YAML::NodeType::Null));
    Expect(said == calibrating("no saved cameras"), "a game without a camera's chapters: " + Said(said));
  }
  fs::remove(mask);
  Expect(compared("no rink mask") == calibrating("no saved rink mask"), "a game without a rink mask is named");
  std::ofstream(mask) << "a mask";
  fs::remove(state / "seam_file.png");
  Expect(
      compared("no seam") == calibrating("a file of the alignment is missing"),
      "a game without a file of its alignment is named");
  std::ofstream(state / "seam_file.png") << "seam";
  // The maps against the canvas the launch asks for.
  write_canvas(true);
  compared("maps capped at a width the launch does not ask for");
  compared("maps capped at the width the launch asks for", {"stitching.max_output_width=1024"});
  fs::remove(provenance);
  Expect(
      compared("maps without their record") == calibrating("a file of the alignment is missing"),
      "maps whose record is gone lack a file of the alignment");
  std::ofstream(provenance) << "not a record\n";
  {
    const auto said = compared("maps whose record does not read");
    Expect(
        said == std::string("a Program launch the AMD launcher refuses: Invalid canvas provenance format"),
        "a record of the maps that does not read is the launcher's own refusal: " + Said(said));
  }
  write_canvas(false);
  {
    const auto said = compared("a narrower canvas asked for", {"stitching.max_output_width=1024"});
    Expect(said == calibrating("the saved maps are of another canvas width"), "another canvas: " + Said(said));
  }
  // The mask against the frame time the launch asks for.
  compared("the same frame time, written another way", {"stitching.rink_mask_frame_time=-1"});
  {
    const auto said = compared("another frame time", {"stitching.rink_mask_frame_time=auto"});
    Expect(said == calibrating("the saved rink mask is of another frame time"), "another frame time: " + Said(said));
  }
  {
    // A time a worker wrote into the game from the account's own is taken back before the launch's applies.
    YAML::Node generated = YAML::Clone(saved);
    generated["stitching"]["rink_mask_frame_time"] = "-00:00:01";
    generated["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "-00:00:01";
    Write(settings, generated);
    compared("a generated frame time under the account's default");
    user["stitching"]["rink_mask_frame_time"] = "auto";
    Write(home / ".hstream" / "hstream.yaml", user);
    const auto said = compared("a generated frame time under an account that asks for another");
    Expect(
        said == calibrating("the saved rink mask is of another frame time"),
        "the account's time counts where the game's was generated: " + Said(said));
    user.remove("stitching");
    Write(home / ".hstream" / "hstream.yaml", user);
    Write(settings, saved);
  }

  // The mask against the frame it was made from. A mask whose recorded frame is another than its time, a
  // mask with no record of its frame (the automatic one made before frames were recorded, and one that is
  // not automatic), and a record that is no text.
  {
    const auto said = edited("a mask made from another frame", "rink.mask_frame.selection", YAML::Node("auto"));
    Expect(said == calibrating("the saved rink mask is of another frame time"), "its frame is another: " + Said(said));
  }
  {
    const auto said = edited("a record of the frame that is no text", "rink.mask_frame.selection", YAML::Load("[a]"));
    Expect(said == calibrating("the saved rink mask is of another frame time"), "no text: " + Said(said));
  }
  {
    YAML::Node legacy = YAML::Clone(saved);
    legacy["rink"].remove("mask_frame");
    Write(settings, legacy);
    const auto said = compared("a mask with no record of its frame, at a time that is not automatic");
    Expect(said == calibrating("the saved rink mask is of another frame time"), "no record: " + Said(said));
    legacy["stitching"]["rink_mask_frame_time"] = "auto";
    Write(settings, legacy);
    Expect(!compared("an automatic mask with no record of its frame"), "the automatic mask of before the record plays");
    Write(settings, saved);
  }
  // A time that does not read: the launch's, and the game's own under a launch that names another.
  {
    const auto said = compared("a frame time that is none", {"stitching.rink_mask_frame_time=sometime"});
    Expect(said && said->rfind("a Program launch the AMD launcher refuses: ", 0) == 0, "the launch's: " + Said(said));
    YAML::Node listed = YAML::Clone(saved);
    listed["stitching"]["rink_mask_frame_time"] = YAML::Load("[1]");
    Write(settings, listed);
    const auto own = compared("the game's frame time that is a list", {"stitching.rink_mask_frame_time=auto"});
    Expect(
        own ==
            std::string(
                "a Program launch the AMD launcher refuses: stitching.rink_mask_frame_time must be a "
                "time, auto or null"),
        "the game's own: " + Said(own));
    Write(settings, saved);
  }
  {
    // A rink a worker wrote into the game from the account's, with its catalog: taken back before the launch's
    // settings apply, so that the account's present rink, whose mask is made at another time, counts.
    const char* const generated_rink =
        "{rink_config: made-up, rink_configs: {made-up: {display_name: Made up, rotation_degrees: [0, 0, 0],"
        " rink_mask_frame_time: '-00:00:01'}}}";
    YAML::Node generated = YAML::Clone(saved);
    generated["stitching"] = YAML::Load(generated_rink);
    generated["hstream_ui"]["generated_stitching_rink_context"]["generated"] = YAML::Load(generated_rink);
    generated["hstream_ui"]["generated_stitching_rink_context"]["previous"] = YAML::Node(YAML::NodeType::Map);
    Write(settings, generated);
    Expect(!compared("a generated rink under an account that names none"), "the generated rink's own time plays");
    user["stitching"] = YAML::Load(
        "{rink_config: other, rink_configs: {other: {display_name: Other, rotation_degrees: [0, 0, 0],"
        " rink_mask_frame_time: auto}}}");
    Write(home / ".hstream" / "hstream.yaml", user);
    const auto said = compared("a generated rink under an account that names another");
    Expect(
        said == calibrating("the saved rink mask is of another frame time"),
        "the account's rink counts where the game's was generated: " + Said(said));
    user.remove("stitching");
    Write(home / ".hstream" / "hstream.yaml", user);
    Write(settings, saved);
  }
  // A state of the calibration that is no text: the loader's reader ends the launch, and so does this one.
  {
    const auto said =
        edited("a state that is a list", "hstream_ui.stitching_calibration.rink_mask_status", YAML::Load("[pending]"));
    Expect(
        said && said->rfind("a Program launch the AMD launcher refuses: Program startup configuration: ", 0) == 0,
        "a state that is no text: " + Said(said));
  }
  {
    // A game that says nothing of its mask's state has one that is neither pending nor omitted.
    YAML::Node silent = YAML::Clone(saved);
    silent["hstream_ui"]["stitching_calibration"].remove("rink_mask_status");
    Write(settings, silent);
    Expect(!compared("no state of the mask"), "a game that names no state of its mask plays");
    Write(settings, saved);
  }

  // What the launcher decides after its loader, and what the one application does not do yet.
  {
    // A mask saved for the output of another rotation.
    const auto output =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 0., 2048, 1024);
    Expect(output.ok(), "an output's name: " + output.status().ToString());
    YAML::Node turned = YAML::Clone(saved);
    turned["rink"]["stitched_output_generation"] = output.ok() ? *output : std::string();
    Write(settings, turned);
    compared("a saved output of the launch's rotation");
    const auto same = amd::ResolveProgramLaunch(Launch("game"));
    const auto said_same = same.ok() ? amd::ProgramLaunchNotPlayed(*same) : std::optional<std::string>("unresolved");
    const auto other = amd::ResolveProgramLaunch(Launch("game", {"stitching.post_stitch_rotate_degrees=5"}));
    const auto said_other = other.ok() ? amd::ProgramLaunchNotPlayed(*other) : std::optional<std::string>("unresolved");
    Expect(
        said_same == plays &&
            said_other == calibrating("the saved rink mask is of another rotation of the stitched output"),
        "a mask of another rotation is named: " + Said(said_same) + " | " + Said(said_other));
    Write(settings, saved);
  }
  const auto said_of = [&](const std::vector<std::string>& options) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? amd::ProgramLaunchNotPlayed(*launch) : std::optional<std::string>(launch.status().ToString());
  };
  // A replay of a recording is played from unit 31a on, and a camera planned over replayed tracks with it:
  // amd_recording_launch_test holds what is refused of either (RecordingLaunch.h).
  for (const char* mode : {"tracks", "detections"}) {
    const auto said = said_of({std::string("telemetry.reuse.mode=") + mode});
    Expect(!said, std::string("a launch that replays a recording's ") + mode + " is played: " + Said(said));
  }
  {
    const auto said = said_of({"telemetry.reuse.mode=tracks", "rink.camera.look_ahead.enabled=true"});
    Expect(!said, "a camera planned over replayed tracks is played: " + Said(said));
    const auto alone = said_of({"rink.camera.look_ahead.enabled=true"});
    Expect(
        Said(alone).rfind("a camera planned over a recording: rink.camera.look_ahead.enabled plans", 0) == 0,
        "a camera planned over nothing is refused before the launcher's admission is asked: " + Said(alone));
  }
  {
    const auto said = said_of({"pipeline.player-analytics.pose.enable=1"});
    Expect(
        said ==
            std::string(
                "what the AMD launcher's admission refuses: AMD Program does not yet support player "
                "analytics; disable pipeline.player-analytics.pose.enable"),
        "what the launcher's admission refuses is refused in its words: " + Said(said));
  }
  // A Program launch with one of the stages that take the panorama switched off by a layer, the cropper
  // among them, is one the launcher's admission refuses: no such launch goes on, so no stage of the one
  // application has a part of Program's stages and not the rest. (The stage that only stitches has none of
  // them, by its line: there the render sink is the stitched monitor, StitchedMonitor.h, unit 29b.)
  for (const char* stage : {"hmplaycropper", "ds-playtracker", "ds-fieldmask", "tracker", "primary-gie"}) {
    const std::string path = std::string("pipeline.") + stage + ".enable";
    const auto said = said_of({path + "=0"});
    Expect(
        said == "what the AMD launcher's admission refuses: AMD Program currently requires " + path + "=1",
        std::string("Program without ") + stage + " is refused in the admission's words: " + Said(said));
  }
  // What the launcher's shared graph plays, the one application plays: the diagnostic drawings since unit 28,
  // a detector's interval and a camera framed by the rink map since unit 31b, and a rotated stitched output
  // since unit 30c, whose row is below. A scoreboard in use is what it does not play yet.
  const std::string yet = "what the one application does not play yet: ";
  // A launch's diagnostic drawings are played (unit 28): each of the three canonical switches, and all of
  // them. What the launcher's own admission refuses of a cropper that draws is refused in its words.
  for (const char* option :
       {"plot.plot_individual_player_tracking=true", "plot.plot_moving_boxes=true", "plot.debug_play_tracker=true"})
    Expect(
        !said_of({option}), std::string(option) + " is a launch the one application plays: " + Said(said_of({option})));
  Expect(
      !said_of(
          {"plot.plot_individual_player_tracking=true", "plot.plot_moving_boxes=true", "plot.debug_play_tracker=true"}),
      "the three drawings together");
  {
    const auto said = said_of(
        {"plot.plot_individual_player_tracking=true",
         "pipeline.hmplaycropper.private-properties.player-drawing-layers=3"});
    Expect(
        said ==
            std::string(
                "what the AMD launcher's admission refuses: Streaming Program does not take "
                "pipeline.hmplaycropper.private-properties.player-drawing-layers at launch; set "
                "pipeline.hmplaycropper.plot-player-tracking"),
        "a mask of the players' layers at the launch is the launcher's admission's to refuse: " + Said(said));
  }
  Expect(!said_of({"pipeline.primary-gie.interval=0"}), "an interval of nought is no interval");
  {
    // A detector that passes frames by is played (unit 31b): the launcher's admission bounds the interval, in
    // its words.
    const std::string admission = "what the AMD launcher's admission refuses: ";
    const auto passed_by = said_of({"pipeline.primary-gie.interval=2"});
    Expect(!passed_by, "a detector that passes two frames by is played: " + Said(passed_by));
    const auto negative = said_of({"pipeline.primary-gie.interval=-1"});
    Expect(
        negative == admission + "pipeline.primary-gie.interval must not be negative",
        "an interval below nought is the admission's to refuse: " + Said(negative));
    const auto lost = said_of({"pipeline.primary-gie.interval=5", "runtime.amd.tracker.keep_lost_frames=5"});
    Expect(
        lost ==
            admission +
                "pipeline.primary-gie.interval=5 waits 6 frames for the next detection, which "
                "runtime.amd.tracker.keep_lost_frames=5 does not let a track that missed one live",
        "an interval of the tracker's budget is the admission's to refuse: " + Said(lost));
    const auto within = said_of({"pipeline.primary-gie.interval=4", "runtime.amd.tracker.keep_lost_frames=5"});
    Expect(!within, "an interval inside the tracker's budget is played: " + Said(within));
    const auto tiled = said_of({"pipeline.primary-gie.interval=1", "pipeline.primary-gie.tiled-inference.enable=1"});
    Expect(
        tiled ==
            admission +
                "pipeline.primary-gie.tiled-inference.enable and a nonzero pipeline.primary-gie.interval cannot "
                "both be set",
        "an interval beside two-tile inference is the admission's to refuse: " + Said(tiled));
  }
  {
    // A camera framed by the rink map is played (unit 31b), for a game that has its map; what the launcher's
    // resolver refuses of the settings is refused in its words, and so is a game without a map
    // (amd_rink_framing_launch_test holds each).
    const std::string framing = "pipeline.ds-playtracker.private-properties.rink-camera-enable=1";
    const std::string launchers = "a Program launch the AMD launcher refuses: ";
    const auto unmapped = said_of({framing});
    Expect(
        unmapped ==
            launchers +
                "Rink-aware framing cannot start: Save a reviewed rink map before using rink-aware framing or the "
                "mini-map. Open Rink map and goals to review and save the map, or turn off rink-aware framing.",
        "a framed launch of a game without a rink map: " + Said(unmapped));
    std::ofstream(settings.parent_path() / "rink-map.yaml") << "a map\n";
    const auto framed = said_of({framing});
    Expect(!framed, "a framed launch of a game that has its map is played: " + Said(framed));
    const auto unadjusted = said_of(
        {framing,
         "pipeline.ds-playtracker.private-properties.rink-camera-anticipate=0",
         "pipeline.ds-playtracker.private-properties.rink-camera-frame-goals=0",
         "pipeline.ds-playtracker.private-properties.rink-camera-adaptive-zoom=0"});
    Expect(
        unadjusted == launchers + "Select a rink-framing adjustment or turn off rink-aware framing",
        "framing with no adjustment: " + Said(unadjusted));
    fs::remove(settings.parent_path() / "rink-map.yaml");
  }
  {
    // A stitched output that is rotated, with its mask saved for that rotation: the launcher plays it on its
    // shared graph, and the one application plays it (unit 30c).
    const auto output =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 5., 2048, 1024);
    YAML::Node turned = YAML::Clone(saved);
    turned["rink"]["stitched_output_generation"] = output.ok() ? *output : std::string();
    Write(settings, turned);
    const auto said = said_of({"stitching.post_stitch_rotate_degrees=5"});
    Expect(!said, "a rotated output whose mask is saved for it is played: " + Said(said));
    Write(settings, saved);
  }
  {
    // The archives of a launch the one application plays (unit 26): written, with the rink map on them too
    // (unit 31b), which each archive's output draws. Settings of the map that the launcher's resolver refuses
    // are refused of every line by the reading before this one, and this one does not read them.
    const std::set<std::string> program{"ENCODE_FILE"}, copy{"ENCODE_PROGRAM_4K_FILE"};
    const std::set<std::string> four{
        "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
    const auto written_of = [&](const std::vector<std::string>& options, const std::set<std::string>& sinks) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      return launch.ok() ? amd::ProgramArchivesNotWritten(*launch, sinks)
                         : std::optional<std::string>(launch.status().ToString());
    };
    Expect(!written_of({}, four), "the archives of a launch that is played are written: " + Said(written_of({}, four)));
    Expect(!written_of({"output.rink-map.enable=false"}, four), "and with the rink map named off");
    const auto mapped = written_of({"output.rink-map.enable=true"}, four);
    Expect(!mapped, "the archives of a launch with the rink map on them are written: " + Said(mapped));
    const auto unsized = written_of({"output.rink-map.size=huge"}, four);
    Expect(!unsized, "the map's settings are not read by the archives' reading: " + Said(unsized));
    // The rink map's settings (`output.rink-map`) in the reading every Program line passes: the launcher
    // resolves them for every launch, whatever its sinks and with the map off too, and what its resolver
    // refuses is refused in the launcher's words.
    const std::string refuses = "a Program launch the AMD launcher refuses: ";
    const std::string invalid = refuses + "Invalid output.rink-map size, position or pool-frames (2..32)";
    const std::string on = "output.rink-map.enable=true";
    for (const auto& [option, what] : std::initializer_list<std::pair<const char*, const char*>>{
             {"output.rink-map.size=huge", "a size"},
             {"output.rink-map.position=centre", "a position"},
             {"output.rink-map.pool-frames=1", "a count of pool frames below two"},
             {"output.rink-map.pool-frames=33", "a count of pool frames above thirty-two"}}) {
      const std::string of = std::string(what) + " the map's resolver does not take";
      Expect(said_of({on, option}) == invalid, of + ": " + Said(said_of({on, option})));
      const auto off = said_of({"output.rink-map.enable=false", option});
      Expect(off == invalid, of + ", with the map off: " + Said(off));
      Expect(said_of({option}) == invalid, of + ", with the map not named: " + Said(said_of({option})));
    }
    const auto unconverted = said_of({"output.rink-map.enable=perhaps"});
    Expect(
        unconverted && unconverted->rfind(refuses + "Missing or invalid output.rink-map settings: ", 0) == 0,
        "a switch of the map that does not convert is the resolver's refusal: " + Said(unconverted));
    for (const char* option :
         {"output.rink-map.size=icon",
          "output.rink-map.size=large",
          "output.rink-map.position=lower-left",
          "output.rink-map.pool-frames=2",
          "output.rink-map.pool-frames=32"})
      Expect(
          !said_of({on, option}),
          std::string("settings the map's resolver takes are played: ") + option + ": " + Said(said_of({on, option})));
    Expect(!said_of({on}), "and the map on with the settings the baseline has: " + Said(said_of({on})));

    // The launcher's own bitrate, `runtime.amd.output.bitrate_kbps` (unit 31b): a line that names it is
    // written, and the number the launcher writes an archive at, where the key decides it, is kept for the
    // sinks' side; what the launcher's resolver refuses of such a line is refused in its words.
    // amd_archive_bitrate_test holds the key's rule against the launcher's resolver.
    const std::string key = "runtime.amd.output.bitrate_kbps=20000";
    const std::string copys_own = "pipeline.sink6.bitrate=30000000";
    Expect(!written_of({key}, four), "the four archives at the launcher's key: " + Said(written_of({key}, four)));
    Expect(
        amd::LaunchersBitratesKept().program == 20000u && amd::LaunchersBitratesKept().copy == 20000u,
        "the key's number is kept for the Program archive and the 4K copy");
    Expect(
        !written_of({key, copys_own}, copy) && !amd::LaunchersBitratesKept().copy,
        "the copy's own bitrate beside the key is the copy's: nothing is kept for it");
    Expect(
        !written_of({}, four) && !amd::LaunchersBitratesKept().program && !amd::LaunchersBitratesKept().copy,
        "a line that names no key keeps nothing");
    const auto not_hevc = written_of({key, "pipeline.sink2.codec=1"}, program);
    Expect(
        not_hevc ==
            std::string(
                "a Program launch the AMD launcher refuses: AMD archives require a nonnegative sink ID and "
                "hardware HEVC"),
        "what the launcher's resolver refuses of a line that names the key: " + Said(not_hevc));
    Expect(
        !written_of({"pipeline.sink2.codec=1"}, program),
        "the same archive without the key is the application's to write: the launcher is not asked");
    // A section named like a sink that names no type, and a key named like one that is no map, are no
    // archive's sink: the line is read past them, for the bitrate and for the container and the profile.
    Expect(
        !written_of({key, copys_own, "pipeline.sink9.enable=0", "pipeline.sinks=1"}, copy),
        "a sink's section without a type and a key that is no map: " +
            Said(written_of({key, copys_own, "pipeline.sink9.enable=0", "pipeline.sinks=1"}, copy)));
    Expect(
        !written_of({"pipeline.sink6.container=1", "pipeline.sink9.enable=0", "pipeline.sinks=1"}, copy),
        "and for a container that is named");

    // A container or a profile that a layer names for the sink of one of the line's archives and that the AMD
    // outputs do not write. The structural file's own values are no layer's (the launches above name none and
    // are written). The sinks are the structural file's: 2 the Program archive's, 5 the stitched archive's, 6
    // the 4K copy's, 7 the mobile copy's.
    const std::set<std::string> stitched{"ENCODE_STITCHED_FILE"}, mobile{"ENCODE_PROGRAM_MOBILE_FILE"};
    const auto in_a_container = [](int sink) {
      return std::string("an archive in a container other than MP4 (pipeline.sink") + std::to_string(sink) +
          ".container)";
    };
    Expect(written_of({"pipeline.sink6.container=2"}, copy) == in_a_container(6), "Matroska for the 4K copy");
    Expect(written_of({"pipeline.sink2.container=2"}, program) == in_a_container(2), "for the Program archive");
    Expect(written_of({"pipeline.sink5.container=2"}, stitched) == in_a_container(5), "for the stitched archive");
    Expect(written_of({"pipeline.sink7.container=2"}, mobile) == in_a_container(7), "and for the mobile copy");
    Expect(!written_of({"pipeline.sink6.container=1"}, copy), "MP4 named for the 4K copy is what is written");
    Expect(
        !written_of({"pipeline.sink6.container=2"}, program),
        "the container of a sink the line does not write into is not the line's");
    const auto of_a_profile = [](int sink) {
      return std::string("an archive's profile that the AMD outputs do not write (pipeline.sink") +
          std::to_string(sink) + ".profile)";
    };
    Expect(written_of({"pipeline.sink6.profile=0"}, copy) == of_a_profile(6), "HEVC Main for the 4K copy");
    Expect(!written_of({"pipeline.sink6.profile=1"}, copy), "Main 10 for an HEVC archive is what is written");
    Expect(written_of({"pipeline.sink6.profile=4"}, copy) == of_a_profile(6), "High for an archive that is HEVC");
    Expect(
        !written_of({"pipeline.sink6.profile=4", "video_out.prefer_h264=true"}, copy),
        "High for an archive of a launch that prefers H.264");
    Expect(
        !written_of({"pipeline.sink6.profile=1", "video_out.prefer_h264=true"}, copy),
        "and Main 10 for it: the configurator settles the codec on the device");
    Expect(
        written_of({"pipeline.sink6.profile=2", "video_out.prefer_h264=true"}, copy) == of_a_profile(6),
        "H.264 Main for it is written by neither");
    Expect(
        !written_of({"pipeline.sink6.profile=4", "pipeline.sink6.codec=1"}, copy),
        "High for an archive whose sink names H.264");
    Expect(
        written_of({"pipeline.sink6.profile=1", "pipeline.sink6.codec=1"}, copy) == of_a_profile(6),
        "Main 10 for an archive whose sink names H.264");
    Expect(written_of({"pipeline.sink2.profile=0"}, program) == of_a_profile(2), "HEVC Main for the Program archive");
    Expect(written_of({"pipeline.sink5.profile=0"}, stitched) == of_a_profile(5), "and for the stitched archive");
    Expect(
        written_of({"pipeline.sink5.profile=4", "video_out.prefer_h264=true"}, stitched) == of_a_profile(5),
        "the stitched archive is HEVC whatever the launch prefers");
    Expect(!written_of({"pipeline.sink5.profile=1"}, stitched), "Main 10 for the stitched archive");
    Expect(!written_of({"pipeline.sink7.profile=0"}, mobile), "no profile is asked of the mobile copy");
    Expect(
        !written_of({"pipeline.sink2.profile=0"}, copy),
        "the profile of a sink the line does not write into is not the line's");
    {
      // In the game's own settings, which are a layer above the baseline too.
      YAML::Node contained = YAML::Clone(saved);
      contained["pipeline"]["sink2"]["container"] = 2;
      contained["pipeline"]["sink6"]["profile"] = 0;
      Write(settings, contained);
      Expect(written_of({}, program) == in_a_container(2), "a container in the game's settings");
      Expect(written_of({}, copy) == of_a_profile(6), "and a profile there");
      Expect(!written_of({}, mobile), "and neither for an archive of another sink");
      Write(settings, saved);
    }
    // A section that is no sink's and names a type that is an archive's number (a camera's source of type 3,
    // the Program archive's number): its keys are no archive's.
    Expect(
        !written_of({"pipeline.source0.container=2", "pipeline.source0.profile=0"}, program),
        "a source's section is no sink's: " +
            Said(written_of({"pipeline.source0.container=2", "pipeline.source0.profile=0"}, program)));
    // The stitched archive is HEVC whatever codec its sink names: Main 10 is what is written, High is not.
    Expect(
        !written_of({"pipeline.sink5.codec=1", "pipeline.sink5.profile=1"}, stitched),
        "Main 10 for a stitched sink that names H.264");
    Expect(
        written_of({"pipeline.sink5.codec=1", "pipeline.sink5.profile=4"}, stitched) == of_a_profile(5),
        "High for a stitched sink that names H.264");
    // A setting that does not read as what it is: the reading's own words.
    const auto unread = written_of({"pipeline.sink6.container=mp4"}, copy);
    Expect(
        unread && unread->rfind("a Program launch whose settings do not read: ", 0) == 0,
        "a container that is no number: " + Said(unread));
  }
  {
    // The preview of a launch the one application plays (unit 28): shown, unless a layer names the size,
    // the clock or the lateness of a render sink by the sink's own section, which the AMD preview has by
    // other rules. The structural file's render sink is sink1, and its own `sync` is no layer's.
    const auto shown_of = [&](const std::vector<std::string>& options) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      return launch.ok() ? amd::ProgramPreviewNotShown(*launch)
                         : std::optional<std::string>(launch.status().ToString());
    };
    const auto its_own = [](const std::string& what, const std::string& path) {
      return "a render sink's " + what + " by its own section (" + path + ")";
    };
    Expect(
        !shown_of({}), "the preview of a launch that names nothing of its render sink is shown: " + Said(shown_of({})));
    const std::vector<std::pair<std::string, std::string>> own{
        {"width", "size"}, {"height", "size"}, {"sync", "clock"}, {"qos", "lateness"}};
    for (const auto& [key, what] : own) {
      const std::string path = "pipeline.sink1." + key;
      // Whatever the value: the structural file's own, or another.
      for (const char* value : {"0", "1", "640"})
        Expect(
            shown_of({path + "=" + value}) == its_own(what, path),
            key + "=" + value + " of the render sink is refused by name: " + Said(shown_of({path + "=" + value})));
    }
    Expect(
        shown_of({"pipeline.sink1.qos=1", "pipeline.sink1.width=640"}) == its_own("size", "pipeline.sink1.width"),
        "two of them: the first in the order of the four is the one named");
    // What names NVIDIA's device, its memory, its display plane or the instance's one source is passed over.
    for (const char* key :
         {"gpu-id",
          "nvbuf-memory-type",
          "color-range",
          "conn-id",
          "plane-id",
          "set-mode",
          "source-id",
          "link-to-demux"})
      Expect(
          !shown_of({std::string("pipeline.sink1.") + key + "=0"}),
          std::string(key) +
              " of the render sink is passed over: " + Said(shown_of({std::string("pipeline.sink1.") + key + "=0"})));
    // The same keys of a sink that is no render sink are that sink's: an archive's, a network sink's.
    Expect(
        !shown_of(
            {"pipeline.sink2.sync=1",
             "pipeline.sink2.width=1280",
             "pipeline.sink2.height=720",
             "pipeline.sink2.qos=1"}),
        "an archive's own size and clock are no render sink's");
    // A section a layer makes a render sink, of either type, is one.
    Expect(
        shown_of({"pipeline.sink9.type=2", "pipeline.sink9.height=360"}) == its_own("size", "pipeline.sink9.height"),
        "a render sink a layer adds: " + Said(shown_of({"pipeline.sink9.type=2", "pipeline.sink9.height=360"})));
    Expect(
        shown_of({"pipeline.sink9.type=5", "pipeline.sink9.qos=1"}) == its_own("lateness", "pipeline.sink9.qos"),
        "and one for a display plane: " + Said(shown_of({"pipeline.sink9.type=5", "pipeline.sink9.qos=1"})));
    Expect(
        !shown_of({"pipeline.sink9.enable=0", "pipeline.sink9.sync=0", "pipeline.sinks=1", "pipeline.source0.sync=0"}),
        "a section without a type, a key that is no map and a source's section are no render sink's");
    {
      // A section that is no sink is none, whatever type it names; and a sink whose type is no number's place
      // is no render sink.
      const std::vector<std::string> screen{
          "pipeline.screen.type=2", "pipeline.screen.sync=0", "pipeline.screen.width=640"};
      Expect(
          !shown_of(screen),
          "a section that is no sink is no render sink, whatever its type: " + Said(shown_of(screen)));
      const std::vector<std::string> placed{"pipeline.sink9.type.of=2", "pipeline.sink9.sync=0"};
      Expect(!shown_of(placed), "a sink whose type is a map is no render sink: " + Said(shown_of(placed)));
    }
    {
      // In the game's own settings, which are a layer above the baseline too.
      YAML::Node sized = YAML::Clone(saved);
      sized["pipeline"]["sink1"]["sync"] = 0;
      Write(settings, sized);
      Expect(shown_of({}) == its_own("clock", "pipeline.sink1.sync"), "the clock in the game's settings");
      Write(settings, saved);
    }
    // A type that does not read as a number: the reading's own words.
    const auto unread = shown_of({"pipeline.sink1.type=egl"});
    Expect(
        unread && unread->rfind("a Program launch whose settings do not read: ", 0) == 0,
        "a sink's type that is no number: " + Said(unread));
  }
  {
    // A launch that draws or reads the scoreboard, in a game nobody has chosen the corners of: the launcher
    // plays it, on the graph that has the selector; the one application has none yet.
    YAML::Node unselected = YAML::Clone(saved);
    unselected["rink"]["scoreboard"].remove("perspective_polygon");
    Write(settings, unselected);
    const auto said = compared("a scoreboard without corners");
    Expect(
        said ==
            std::string(
                "selecting the scoreboard's corners: the launch draws or reads a scoreboard and game has "
                "no saved corners"),
        "a launch that needs the scoreboard's selector is named: " + Said(said));
    // A scoreboard camera whose switch is no boolean, in a launch that draws the board: the launcher's
    // reading of the scoreboard ends the launch, and this one says so in the launcher's words.
    const auto unread = said_of({"rink.scoreboard.camera.enabled=perhaps"});
    Expect(
        unread &&
            unread->rfind("a Program launch the AMD launcher refuses: Invalid Program scoreboard configuration: ", 0) ==
                0,
        "a scoreboard whose settings do not read: " + Said(unread));
    Write(settings, saved);
  }
  // The launch's rotation of the stitched output against the game's saved output, for either playback line:
  // the application's configurator drops the saved output of another rotation once the game is claimed, and
  // the start-up reads that turn before the claim (unit 30c, TurnedLaunch.h), whichever layer names the
  // rotation. `record`: by the game's record of the rotation its mask was made for; `name`: by the saved
  // output's own name; `keeps`: nothing is dropped.
  {
    const auto turned_of = [&](const std::vector<std::string>& options, const fs::path& overlay = {}) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options, overlay));
      if (!launch.ok())
        return launch.status().ToString();
      const auto seen = amd::turned::SeeTurn(*launch);
      if (!seen.ok())
        return "refused: " + std::string(seen.status().message());
      const std::string at = " at " + amd::turned::Degrees(seen->angle.configured);
      switch (seen->turn) {
        case amd::turned::Turn::kKeeps:
          return "keeps" + at;
        case amd::turned::Turn::kDropsByRecord:
          return "record" + at;
        case amd::turned::Turn::kDropsByName:
          return "name" + at + " from " + (seen->saved ? amd::turned::Degrees(*seen->saved) : std::string("none"));
      }
      return std::string("unknown");
    };
    const auto output_of = [](double degrees) {
      const auto name =
          hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", degrees, 2048, 1024);
      return name.ok() ? *name : std::string();
    };
    Expect(turned_of({}) == "keeps at 0", "a launch that names no rotation, on a game that has none: " + turned_of({}));
    // Whichever layer names it: an option, the two options the launcher's parser makes of its own rotation
    // option, an alias, the stitcher's own key, an overlay, the account's settings.
    for (const std::vector<std::string>& options : std::vector<std::vector<std::string>>{
             {"stitching.post_stitch_rotate_degrees=1.5"},
             {"stitching.post_stitch_rotate_degrees=1.5", "pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"},
             {"stitching.stitch_rotate_degrees=1.5"},
             {"pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"}}) {
      const auto said = turned_of(options);
      Expect(said == "record at 1.5", "a rotation by " + options.front() + " turns by the record: " + said);
    }
    const fs::path rotating = root / "rotating.yaml";
    Write(rotating, YAML::Load("stitching: {post_stitch_rotate_degrees: 1.5}"));
    Expect(turned_of({}, rotating) == "record at 1.5", "a rotation by an overlay turns: " + turned_of({}, rotating));
    YAML::Node rotated_account = YAML::Clone(user);
    rotated_account["stitching"]["post_stitch_rotate_degrees"] = 1.5;
    Write(home / ".hstream" / "hstream.yaml", rotated_account);
    Expect(turned_of({}) == "record at 1.5", "a rotation by the account's settings turns: " + turned_of({}));
    Expect(
        turned_of({"stitching.post_stitch_rotate_degrees=0"}) == "keeps at 0",
        "and an option that takes it back plays");
    Write(home / ".hstream" / "hstream.yaml", user);
    // The record: a game whose mask was made for a rotation plays a launch of that rotation and no other.
    YAML::Node recorded = YAML::Clone(saved);
    recorded["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 1.5;
    recorded["rink"]["stitched_output_generation"] = output_of(1.5);
    Write(settings, recorded);
    Expect(
        turned_of({"stitching.post_stitch_rotate_degrees=1.5"}) == "keeps at 1.5",
        "a launch of the rotation the game's record and its saved output are of: " +
            turned_of({"stitching.post_stitch_rotate_degrees=1.5"}));
    Expect(turned_of({}) == "record at 0", "an unrotated launch of that game turns: " + turned_of({}));
    // No record, and the game's own setting is a rotation: a launch that takes the rotation back turns.
    YAML::Node own = YAML::Clone(saved);
    own["stitching"]["post_stitch_rotate_degrees"] = 3;
    Write(settings, own);
    Expect(
        turned_of({"stitching.post_stitch_rotate_degrees=0"}) == "record at 0",
        "a launch without the rotation of a game whose own setting is one: " +
            turned_of({"stitching.post_stitch_rotate_degrees=0"}));
    // A record that agrees and a saved output that does not: the output's own name decides.
    YAML::Node named = YAML::Clone(saved);
    named["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 0;
    named["rink"]["stitched_output_generation"] = output_of(5.);
    Write(settings, named);
    Expect(
        turned_of({}) == "name at 0 from 5", "a saved output of another rotation than its record's: " + turned_of({}));
    named["rink"]["stitched_output_generation"] = output_of(0.);
    Write(settings, named);
    Expect(turned_of({}) == "keeps at 0", "a record and a saved output of the launch's rotation: " + turned_of({}));
    Write(settings, saved);
    // A key of the stitcher's own that names another angle than the launch's: the launcher's resolver ends
    // the launch, and the reading says its words.
    const auto another = turned_of({"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=2"});
    Expect(
        another.rfind("refused: ", 0) == 0 && another.find("asks for another rotation") != std::string::npos,
        "a stitcher's own key of another angle is refused in the launcher's words: " + another);
  }
  // A scoreboard in use on Program's line, by the launcher's own resolvers: refused by its form until a unit
  // plays it. The game's four corners at nought, with no reading layout, are no scoreboard.
  {
    fs::create_directories(configs / "scoreboard-layouts");
    fs::copy_file(
        fs::path(argv[1]).parent_path() / "scoreboard-layouts" / "vallco.json",
        configs / "scoreboard-layouts" / "vallco.json");
    const std::string drawn = yet + "a scoreboard drawn at saved corners (rink.scoreboard.perspective_polygon)";
    const std::string read = yet + "a scoreboard read with a layout (rink.scoreboard.readings.layout)";
    const std::string filmed = yet + "a scoreboard from its own camera (rink.scoreboard.camera.enabled)";
    const std::string layout = "rink.scoreboard.readings.layout=vallco";
    Expect(!said_of({}), "four corners at nought and no layout: no scoreboard: " + Said(said_of({})));
    // A reading layout in use is refused whatever the corners: the application makes its timeline's
    // recorder for it.
    Expect(said_of({layout}) == read, "a layout in use, at corners that are switched off: " + Said(said_of({layout})));
    // Saved corners, with the output they were chosen on.
    const auto chosen_on =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 0., 2048, 1024);
    YAML::Node board = YAML::Clone(saved);
    board["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[100, 50], [400, 50], [400, 150], [100, 150]]");
    board["rink"]["stitched_output_generation"] = chosen_on.ok() ? *chosen_on : std::string();
    Write(settings, board);
    Expect(said_of({}) == drawn, "saved corners at which the board is drawn: " + Said(said_of({})));
    Expect(said_of({layout}) == read, "saved corners read with a layout: " + Said(said_of({layout})));
    Expect(
        said_of({"rink.scoreboard.display=none", layout}) == read,
        "a board that is hidden and read: " + Said(said_of({"rink.scoreboard.display=none", layout})));
    // A board that is neither drawn nor read is none, whatever its corners.
    for (const char* hidden : {"rink.scoreboard.display=none", "pipeline.hmplaycropper.show-scoreboard=0"})
      Expect(!said_of({hidden}), std::string("saved corners with ") + hidden + ": " + Said(said_of({hidden})));
    // Corners that name no output: the launcher's own refusal, in its words.
    board["rink"].remove("stitched_output_generation");
    Write(settings, board);
    Expect(
        said_of({}) ==
            std::string(
                "a Program launch the AMD launcher refuses: Scoreboard requires a saved output-generation "
                "identity"),
        "saved corners without the output they were chosen on: " + Said(said_of({})));
    Write(settings, saved);
    // The scoreboard's own camera, whatever else the settings say of the board.
    for (const std::vector<std::string>& options : std::vector<std::vector<std::string>>{
             {"rink.scoreboard.camera.enabled=true"},
             {"rink.scoreboard.camera.enabled=true", layout},
             {"rink.scoreboard.camera.enabled=true", "rink.scoreboard.display=none"}}) {
      const auto said = said_of(options);
      Expect(said == filmed, "the scoreboard's own camera, with " + options.back() + ": " + Said(said));
    }
    // Reading settings that do not resolve, and a layout that is not there: the launcher's refusals.
    for (const char* option :
         {"rink.scoreboard.readings.per_second=0", "rink.scoreboard.readings.layout=no-such-layout"}) {
      const auto said = said_of({option});
      Expect(
          said && said->rfind("a Program launch the AMD launcher refuses: ", 0) == 0,
          std::string(option) + " is the launcher's own refusal: " + Said(said));
    }
  }
  // A scoreboard in use on a line into archives (unit 26): a reading layout in use and saved corners at which
  // the board is drawn are played there, each and both, and a run with an archive keeps the readings'
  // timeline. Into the sink that discards both stay refused (the rows above), and the board's own camera
  // stays refused on a line into archives too, with what the launcher itself refuses of a scoreboard.
  {
    const auto archived_of = [&](const std::vector<std::string>& options) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      return launch.ok() ? amd::ProgramLaunchNotPlayed(*launch, true)
                         : std::optional<std::string>(launch.status().ToString());
    };
    const std::string layout = "rink.scoreboard.readings.layout=vallco";
    const std::string filmed = yet + "a scoreboard from its own camera (rink.scoreboard.camera.enabled)";
    Expect(!archived_of({}), "no scoreboard, into archives: " + Said(archived_of({})));
    Expect(!archived_of({layout}), "a layout in use, into archives: " + Said(archived_of({layout})));
    Expect(said_of({layout}).has_value(), "and into the sink that discards it is refused");
    const auto chosen_on =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 0., 2048, 1024);
    YAML::Node board = YAML::Clone(saved);
    board["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[100, 50], [400, 50], [400, 150], [100, 150]]");
    board["rink"]["stitched_output_generation"] = chosen_on.ok() ? *chosen_on : std::string();
    Write(settings, board);
    Expect(!archived_of({}), "saved corners at which the board is drawn, into archives: " + Said(archived_of({})));
    Expect(said_of({}).has_value(), "and into the sink that discards they are refused");
    Expect(!archived_of({layout}), "saved corners read with a layout, into archives: " + Said(archived_of({layout})));
    Expect(
        !archived_of({layout, "pipeline.hmplaycropper.show-scoreboard=0"}),
        "a board that is read and not shown, into archives");
    for (const std::vector<std::string>& options : std::vector<std::vector<std::string>>{
             {"rink.scoreboard.camera.enabled=true"}, {"rink.scoreboard.camera.enabled=true", layout}}) {
      const auto said = archived_of(options);
      Expect(said == filmed, "the scoreboard's own camera, into archives, with " + options.back() + ": " + Said(said));
    }
    // What the launcher itself refuses of a scoreboard is refused into archives as into the other sink.
    for (const char* option :
         {"rink.scoreboard.readings.per_second=0", "rink.scoreboard.readings.layout=no-such-layout"}) {
      const auto said = archived_of({option});
      Expect(
          said && said->rfind("a Program launch the AMD launcher refuses: ", 0) == 0,
          std::string(option) + ", into archives, is the launcher's own refusal: " + Said(said));
    }
    board["rink"].remove("stitched_output_generation");
    Write(settings, board);
    Expect(
        archived_of({}) ==
            std::string(
                "a Program launch the AMD launcher refuses: Scoreboard requires a saved output-generation "
                "identity"),
        "saved corners without the output they were chosen on, into archives: " + Said(archived_of({})));
    Write(settings, saved);
  }
  // Program's size: the launcher's, by its own resolver and the launch's layers, against the size the one
  // application's step gives from the resolved document, which has no layers (ProgramSize.h). Where they
  // are one size the line plays; where they are two, or the launcher ends the launch, it is refused by name.
  {
    const auto sizes = [&](const std::vector<std::string>& options) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok())
        return launch.status().ToString();
      const auto theirs = hm::program::ResolveProgramOutputConfig(launch->configuration);
      const auto mine = amd::LauncherProgramBox(launch->configuration.values);
      return (theirs.ok() ? std::to_string(theirs->width) + "x" + std::to_string(theirs->height) : "refused") + " | " +
          (mine.ok() ? std::to_string(mine->width) + "x" + std::to_string(mine->height) : "refused");
    };
    // What the step itself writes for a launch (FitProgramSize, unit 25d): the box of the launch's resolved
    // document in place of the configurator's size, whatever the canvas. Asked with the configurator's own
    // size for a canvas whose Program is over the shipped box and is not 16 by 9 to the pixel (4200 high:
    // 7466 by 4200) and for one under it (2000 high: 3554 by 2000), as `one and other`.
    const auto stepped = [&](const std::vector<std::string>& options) -> std::string {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      if (!launch.ok())
        return launch.status().ToString();
      std::string said;
      for (const char* written :
           {"output-width: \"7466\", output-height: \"4200\"", "output-width: \"3554\", output-height: \"2000\""}) {
        YAML::Node pipeline = YAML::Load(std::string("hmplaycropper: {enable: 1, ") + written + "}");
        const absl::Status status = amd::FitProgramSize(launch->configuration.values, pipeline);
        const YAML::Node cropper = pipeline["hmplaycropper"];
        said += std::string(said.empty() ? "" : " and ") +
            (status.ok() ? cropper["output-width"].Scalar() + "x" + cropper["output-height"].Scalar()
                         : std::string(status.message()));
      }
      return said;
    };
    const auto configured = amd::ResolveProgramLaunch(Launch("game"));
    const YAML::Node output =
        configured.ok() ? configured->configuration.values["runtime"]["amd"]["output"] : YAML::Node();
    const int width = output["width"].as<int>(0), height = output["height"].as<int>(0);
    Expect(width > 0 && height > 0 && width * 9 == height * 16, "the baseline's Program size is 16 by 9");
    const std::string shipped = std::to_string(width) + "x" + std::to_string(height);
    Expect(sizes({}) == shipped + " | " + shipped, "a launch that names no size: " + sizes({}));
    Expect(
        stepped({}) == shipped + " and " + shipped,
        "and the step writes that size on a canvas over the box and on one under it: " + stepped({}));
    struct Sized {
      std::vector<std::string> options;
      const char* size;
    };
    for (const Sized& sized :
         {Sized{{"video_out.output_width=1920,video_out.output_height=1080"}, "1920x1080"},
          Sized{{"video_out.output_width=1280,video_out.output_height=1024"}, "1280x1024"},
          // One of the two alone: the other in the configured shape.
          Sized{{"video_out.output_width=1920"}, "1920x1080"},
          Sized{{"video_out.output_height=1440"}, "2560x1440"},
          Sized{{"video_out.output_width=1000"}, "1000x562"},
          Sized{{"runtime.amd.output.width=1920,runtime.amd.output.height=1080"}, "1920x1080"}}) {
      const std::string both = std::string(sized.size) + " | " + sized.size;
      Expect(
          sizes(sized.options) == both,
          sized.options.front() + ": the launcher's size and the step's: " + sizes(sized.options));
      Expect(!said_of(sized.options), sized.options.front() + ": the line plays: " + Said(said_of(sized.options)));
      // A line that plays is sized by the step as the launcher sizes it, whatever the box's shape and
      // whichever of the box and the canvas's Program is the larger.
      Expect(
          stepped(sized.options) == std::string(sized.size) + " and " + sized.size,
          sized.options.front() + ": the step writes the launcher's size: " + stepped(sized.options));
    }
    // The layers say otherwise: the game's own two numbers under an option that names the configured size.
    // The launcher takes the option's; the document shows two numbers of `video_out`.
    YAML::Node sized_game = YAML::Clone(saved);
    sized_game["video_out"]["output_width"] = 1920;
    sized_game["video_out"]["output_height"] = 1080;
    Write(settings, sized_game);
    Expect(sizes({}) == "1920x1080 | 1920x1080", "a game that names its own size: " + sizes({}));
    Expect(!said_of({}), "plays at it: " + Said(said_of({})));
    const std::vector<std::string> over{"runtime.amd.output.width=2560,runtime.amd.output.height=1440"};
    Expect(sizes(over) == "2560x1440 | 1920x1080", "under an option that names the configured size: " + sizes(over));
    Expect(
        said_of(over) ==
            std::string(
                "sizing Program as the AMD launcher does: the launcher renders inside 2560 by 1440, by the layers "
                "that name video_out.output_width, video_out.output_height and runtime.amd.output, and the one "
                "application's settings give 1920 by 1080"),
        "two sizes are refused by both: " + Said(said_of(over)));
    // One number of the two apart is two sizes; and so is a number of `video_out` that the launcher passes
    // over for its layer and the step cannot take.
    struct Apart {
      const char* width;
      const char* height;
      const char* sizes;
      const char* gives;
    };
    for (const Apart& apart :
         {Apart{"1920", "1440", "2560x1440 | 1920x1440", "1920 by 1440"},
          Apart{"2560", "1080", "2560x1440 | 2560x1080", "2560 by 1080"},
          Apart{"1921", "1440", "2560x1440 | refused", "none (video_out.output_width is not a positive even number)"}}) {
      YAML::Node apart_game = YAML::Clone(saved);
      apart_game["video_out"]["output_width"] = YAML::Load(apart.width);
      apart_game["video_out"]["output_height"] = YAML::Load(apart.height);
      Write(settings, apart_game);
      const std::string named = std::string("the game's ") + apart.width + " by " + apart.height;
      Expect(sizes(over) == apart.sizes, named + " under the option: " + sizes(over));
      Expect(
          said_of(over) ==
              std::string(
                  "sizing Program as the AMD launcher does: the launcher renders inside 2560 by 1440, by the layers "
                  "that name video_out.output_width, video_out.output_height and runtime.amd.output, and the one "
                  "application's settings give ") +
                  apart.gives,
          named + " is refused by both: " + Said(said_of(over)));
    }
    Write(settings, saved);
    // And the two named in one layer: the launcher takes a number of `video_out` only from a layer above the
    // configured size's, so it keeps the configured one.
    const std::vector<std::string> level{
        "runtime.amd.output.width=2560,runtime.amd.output.height=1440", "video_out.output_width=1280"};
    Expect(sizes(level) == "2560x1440 | 1280x720", "both named by options: " + sizes(level));
    Expect(
        said_of(level) ==
            std::string(
                "sizing Program as the AMD launcher does: the launcher renders inside 2560 by 1440, by the layers "
                "that name video_out.output_width, video_out.output_height and runtime.amd.output, and the one "
                "application's settings give 1280 by 720"),
        "and that is refused by both sizes too: " + Said(said_of(level)));
    // What the launcher ends a launch for ends this one, in the launcher's words.
    for (const char* option :
         {"video_out.output_width=1921", "video_out.output_height=-1080", "runtime.amd.output.width=0"}) {
      const auto said = said_of({option});
      Expect(
          said && said->rfind("a Program launch the AMD launcher refuses: ", 0) == 0,
          std::string(option) + " is the launcher's own refusal: " + Said(said));
    }
  }
  // The stitched line's canvas: the saved maps against the width the launch's settings ask for, whichever
  // layer names it, where the maps' record reads.
  {
    const auto canvas_of = [&](const std::vector<std::string>& options = {}) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
      return launch.ok() ? amd::SavedMapsAreOfAnotherCanvas(*launch)
                         : std::optional<std::string>(launch.status().ToString());
    };
    const std::optional<std::string> another(
        "calibrating: the AMD launcher would calibrate game before it plays its stitched panorama (the saved maps are "
        "of another canvas width)");
    Expect(!canvas_of(), "maps of the canvas the launch asks for: " + Said(canvas_of()));
    YAML::Node narrow = YAML::Clone(user);
    narrow["stitching"]["max_output_width"] = 1024;
    Write(home / ".hstream" / "hstream.yaml", narrow);
    Expect(
        canvas_of() == another, "an account that names a narrower canvas than the maps are of: " + Said(canvas_of()));
    write_canvas(true);
    Expect(!canvas_of(), "maps capped at the width the account names: " + Said(canvas_of()));
    Write(home / ".hstream" / "hstream.yaml", user);
    Expect(canvas_of() == another, "maps capped at a width nobody asks for: " + Said(canvas_of()));
    Expect(
        !canvas_of({"stitching.max_output_width=1024"}),
        "the reading takes the width from whichever layer names it: " +
            Said(canvas_of({"stitching.max_output_width=1024"})));
    // A record that does not read, and one that is not there: such a game is the configurator's to take for
    // stale, and is not refused here.
    std::ofstream(provenance) << "not a record\n";
    Expect(!canvas_of(), "maps whose record does not read: " + Said(canvas_of()));
    fs::remove(provenance);
    Expect(!canvas_of(), "maps without a record: " + Said(canvas_of()));
    write_canvas(false);
    Expect(!canvas_of(), "and with the record back");
  }
  // A rotation the game's saved settings hold as authorized while the game played, for either playback line:
  // the application's configurator settles one nobody holds when it loads the game, and the start-up reads
  // it as that settling does (unit 30c, TurnedLaunch.h). `left`: nobody holds it; `live`: its process runs;
  // `none`: the settings hold no authorization.
  {
    const auto authorized_of = [&](const YAML::Node& rink) {
      YAML::Node held = YAML::Clone(saved);
      held["rink"] = rink;
      Write(settings, held);
      const auto launch = amd::ResolveProgramLaunch(Launch("game"));
      std::string said;
      if (!launch.ok()) {
        said = launch.status().ToString();
      } else if (const auto seen = amd::turned::SeeAuthorization(*launch); !seen.ok()) {
        said = "refused: " + std::string(seen.status().message());
      } else {
        said = seen->state == amd::turned::Authorization::kNone
            ? "none"
            : std::string(seen->state == amd::turned::Authorization::kLive ? "live" : "left") + " by " + seen->key;
      }
      Write(settings, saved);
      return said;
    };
    YAML::Node rink = YAML::Clone(saved["rink"]);
    Expect(authorized_of(rink) == "none", "a game whose `rink` holds no authorization: " + authorized_of(rink));
    rink["stitched_output_pending_generation"] = "an-output";
    Expect(
        authorized_of(rink) == "left by rink.stitched_output_pending_generation",
        "a pending output's generation alone is nobody's: " + authorized_of(rink));
    rink["stitched_output_pending_authorization_id"] = "an-authorization";
    Expect(
        authorized_of(rink) == "left by rink.stitched_output_pending_generation",
        "an authorization that names no process is nobody's: " + authorized_of(rink));
    // The corners it set aside are no part of that reading: the configurator gives them back when it settles
    // the authorization, and the start-up reads the settings as they stand.
    rink["stitched_output_pending_completed_scoreboard_polygon"] = YAML::Load("[[1, 2], [3, 4], [5, 6], [7, 8]]");
    Expect(
        authorized_of(rink) == "left by rink.stitched_output_pending_generation",
        "the corners it set aside change nothing of the reading: " + authorized_of(rink));
    rink.remove("stitched_output_pending_completed_scoreboard_polygon");
    // What the settling ends a launch for, in its words: an authorization without its output, and a key
    // that holds nothing.
    rink.remove("stitched_output_pending_generation");
    Expect(
        authorized_of(rink) == "refused: Pending stitched-output generation must be a nonempty scalar",
        "an authorization without its output's generation: " + authorized_of(rink));
    rink["stitched_output_pending_generation"] = "an-output";
    rink["stitched_output_pending_authorization_id"] = YAML::Node(YAML::NodeType::Null);
    Expect(
        authorized_of(rink) == "refused: Pending stitched-output authorization ID must be a nonempty scalar",
        "an authorization that holds nothing: " + authorized_of(rink));
    rink.remove("stitched_output_pending_authorization_id");
    rink.remove("stitched_output_pending_generation");
    // Another key of the same family is no authorization: the record a published rotation leaves.
    rink["stitched_output_pending_scoreboard_polygon_invalidated"] = true;
    Expect(
        authorized_of(rink) == "none",
        "the record of corners a published rotation retired is no authorization: " + authorized_of(rink));
    Expect(
        authorized_of(YAML::Load("[a, list]")) == "refused: Rink config must be a map",
        "a `rink` that is no map: " + authorized_of(YAML::Load("[a, list]")));
    YAML::Node without = YAML::Clone(saved);
    without.remove("rink");
    Write(settings, without);
    const auto none = amd::ResolveProgramLaunch(Launch("game"));
    const auto seen = none.ok() ? amd::turned::SeeAuthorization(*none) : none.status();
    Expect(seen.ok() && seen->state == amd::turned::Authorization::kNone, "a game that has no `rink` holds none");
    Write(settings, saved);
  }
  // What the options and the overlay name, for either playback line: no setting the stitching's calibration
  // is made from. The application's configurator replaces a saved frame plan and deletes the calibration's
  // files for a frame count of the command line's rank, and publishes the game as pending for another view,
  // another calibration choice or another bit depth of the stitcher.
  {
    const auto named_of = [&](const std::vector<std::string>& options, const fs::path& overlay = {}) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options, overlay));
      return launch.ok() ? amd::LaunchNamesTheCalibration(*launch)
                         : std::optional<std::string>(launch.status().ToString());
    };
    const auto naming = [](const std::string& key) {
      return std::optional<std::string>(
          "calibrating: the launch's options or overlay name " + key +
          ", a setting the stitching's calibration of game is made from, and a playback line names none of them");
    };
    Expect(!named_of({}), "a line without an option names none: " + Said(named_of({})));
    for (const char* option :
         {// The frame count, in each spelling the configurator reads at the command line's rank.
          "stitching.calibration_frame_count=3",
          "hstream_ui.stitching_calibration.frame_count=3",
          "pipeline.hmstitcher.calibration_frame_count=3",
          "pipeline.hmstitcher.calibration-frame-count=3",
          // A calibration choice.
          "stitching.control_point_matcher=superpoint-lightglue",
          "stitching.control_point_selection=legacy",
          "stitching.control_point_resolution=1k",
          "stitching.control_point_filtering.epipolar_ransac=true",
          "stitching.control_point_execution_provider=cpu",
          "stitching.mapping_backend=opencv",
          "stitching.run_autooptimizer=false",
          "stitching.camera_config=auto",
          "stitching.camera_fov.horizontal_fov=120",
          "stitching.input_lens.projection=fisheye",
          "stitching.manual_control_points=a-set",
          "stitching.control_point_limit=900",
          "stitching.stitch_frame_time=00:00:05",
          // The view.
          "stitching.projection=cylindrical",
          "stitching.projection_parameters.cylindrical=1",
          "stitching.projection_framing.horizontal_fov=150",
          "stitching.max_output_width=4096",
          "pipeline.hmstitcher.properties.max-output-width=4096",
          "pipeline.hmstitcher.private-properties.stitch_max_output_width=4096",
          "stitching.rink_config=another",
          // The rink mask's frame time: a stitched playback's configurator writes a time the line names
          // into the game's settings.
          "stitching.rink_mask_frame_time=00:01:00",
          "stitching.rink_mask_frame_time=-1",
          // The stitcher's bit depth by the controls' older key; the stitcher's own key is a line of the
          // table (unit 30h).
          "hstream_ui.camera_controls.Use_10_Bit_Grading=0",
          // The calibration's state, and what else the solve is made from.
          "hstream_ui.stitching_calibration.status=pending",
          "hstream_ui.generated_stitching_backend_choices.projection=cylindrical",
          "game.videos.left=other.mp4",
          "game.stitching.frame_offsets.left=2",
          "video_in.projection=fisheye",
          "video_in.rotate_degrees=90",
          // The stitcher's own section: what makes it calibrate, and whether it runs.
          "pipeline.hmstitcher.enable=0",
          "pipeline.hmstitcher.one-pass-mode=0",
          "pipeline.hmstitcher.private-properties.calibrate-field-mask=1"}) {
      const std::string key = std::string(option).substr(0, std::string(option).find('='));
      const auto said = named_of({option});
      Expect(said == naming(key), std::string("a line that names ") + key + " is refused by it: " + Said(said));
    }
    // By what is named, not by what changes: the plan's own count, and a setting given the value it has.
    Expect(
        named_of({"stitching.calibration_frame_count=4"}) == naming("stitching.calibration_frame_count"),
        "a frame count is named whatever it is");
    {
      const auto resolved = amd::ResolveProgramLaunch(Launch("game"));
      const std::string projection =
          resolved.ok() ? resolved->configuration.values["stitching"]["projection"].as<std::string>("") : "";
      Expect(!projection.empty(), "the baseline has a projection");
      Expect(
          named_of({"stitching.projection=" + projection}) == naming("stitching.projection"),
          "a projection named with the value the game resolves to is named all the same");
    }
    // An overlay, and both: the first key in the keys' own order is the one named.
    const fs::path counting = root / "counting.yaml";
    Write(counting, YAML::Load("stitching: {calibration_frame_count: 3}\nplayback: {start_seconds: 60}\n"));
    Expect(
        named_of({}, counting) == naming("stitching.calibration_frame_count"),
        "a frame count by an overlay: " + Said(named_of({}, counting)));
    Expect(
        named_of(
            {"stitching.control_point_matcher=akaze-hamming", "rink.camera.zoom_in_aggressiveness=12"}, counting) ==
            naming("stitching.calibration_frame_count"),
        "an overlay's key and an option's: the first is named");
    Expect(
        named_of({"video_in.projection=fisheye", "stitching.blend_mode=alpha", "game.videos.left=other.mp4"}) ==
            naming("game.videos.left"),
        "of two such keys the first in their order is named");
    // A whole part named at once: an overlay that holds an empty map or nothing for it.
    const fs::path emptied = root / "emptied.yaml";
    Write(emptied, YAML::Load("stitching: {}\n"));
    Expect(named_of({}, emptied) == naming("stitching"), "an overlay that names `stitching` whole");
    Write(emptied, YAML::Load("pipeline: {hmstitcher: {properties: {}}}\n"));
    Expect(
        named_of({}, emptied) == naming("pipeline.hmstitcher.properties"),
        "an overlay that names the stitcher's properties whole");
    // A key that holds the calibration's settings below it names all of them.
    for (const char* above : {"pipeline", "game", "video_in"})
      Expect(!amd::PlaybackMayName(above), std::string("a line may not name `") + above + "` whole");
    // What stays open among the calibration's settings: the table's lines (kOpenPlaybackSettings), each with
    // a row here that names it on a line with a value. A line of the table without a row fails, and a row
    // without a line: a unit that opens a setting adds both, and says which of its launches plays the line.
    const std::map<std::string, std::string> rows{
        {"stitching.blend_mode", "alpha"},
        {"stitching.blend_feather_fraction", "0.1"},
        {"stitching.use_cuda_pano_n", "true"},
        {"stitching.canvas_renderer", "hugin"},
        {"stitching.post_stitch_rotate_degrees", "0"},
        {"stitching.stitch_rotate_degrees", "0"},
        {"stitching.stitch-rotate-degrees", "0"},
        {"game.stitching.post_stitch_rotate_degrees", "0"},
        {"game.stitching.stitch_rotate_degrees", "0"},
        {"game.stitching.stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.post-stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.post_stitch_rotate_degrees", "0"},
        {"pipeline.hmstitcher.properties.post-stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.properties.post_stitch_rotate_degrees", "0"},
        {"pipeline.hmstitcher.properties.stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.properties.stitch_rotate_degrees", "0"},
        {"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.private-properties.post_stitch_rotate_degrees", "0"},
        {"pipeline.hmstitcher.private-properties.stitch-rotate-degrees", "0"},
        {"pipeline.hmstitcher.private-properties.stitch_rotate_degrees", "0"},
        {"pipeline.hmstitcher.gpu-id", "1"},
        {"pipeline.hmstitcher.num-output-buffers", "2"},
        {"hstream_ui.job.capture_telemetry", "false"},
        {"pipeline.hmstitcher.private-properties.emit-frame-pair-meta", "1"},
        // Unit 30h: the two settings the desktop's main window names on every line. This rule opens each for
        // whatever it holds; what its value may be is the start-up's own question (WindowLine.h).
        {"stitching.sync_method", "imu"},
        {"pipeline.hmstitcher.properties.high-bit-depth", "0"}};
    std::set<std::string> opened;
    for (const amd::OpenSetting& open : amd::kOpenPlaybackSettings) {
      const std::string key = open.key;
      Expect(opened.insert(key).second, "the table opens " + key + " once");
      Expect(open.why && *open.why, "the table says why " + key + " is open");
      bool inside = false;
      for (const char* setting : amd::kCalibrationSettings) {
        const std::string root = setting;
        inside = inside || key == root || key.rfind(root + ".", 0) == 0;
      }
      Expect(inside, key + " is a setting of the calibration's: a line of the table that opens nothing is none");
      Expect(amd::PlaybackMayName(key) && amd::PlaybackMayName(key + ".below"), key + " and what is below it are open");
      const auto row = rows.find(key);
      Expect(row != rows.end(), "the table's line for " + key + " has a row here");
      if (row == rows.end())
        continue;
      const auto said = named_of({key + "=" + row->second});
      Expect(!said, "a line may name " + key + "=" + row->second + ": " + Said(said));
    }
    for (const auto& [key, value] : rows)
      Expect(opened.count(key) == 1, "the row for " + key + " has a line in the table");
    // The job's telemetry choice is the one key of `hstream_ui` a line may name (unit 26): the exporter and
    // the desktop put it on every line they write. With either value, beside another option, and beside a
    // key that is refused, which is then the one named. The saved job's other keys, and the job whole, are
    // the desktop's and stay refused.
    Expect(!named_of({"hstream_ui.job.capture_telemetry=true"}), "the job's telemetry choice, on");
    Expect(
        !named_of({"telemetry.enabled=0", "hstream_ui.job.capture_telemetry=0", "playback.start_seconds=60"}),
        "the two telemetry switches of a managed run's line");
    Expect(
        named_of({"hstream_ui.job.capture_telemetry=false", "hstream_ui.stitching_calibration.status=pending"}) ==
            naming("hstream_ui.stitching_calibration.status"),
        "the telemetry choice beside a key of the calibration's state: the state's key is named");
    Expect(
        named_of({"hstream_ui.job.arguments=x"}) == naming("hstream_ui.job.arguments"),
        "the saved job's arguments are no line's to name: " + Said(named_of({"hstream_ui.job.arguments=x"})));
    Expect(
        named_of({"hstream_ui.job.capture_telemetry=false", "hstream_ui.job.arguments=x"}) ==
            naming("hstream_ui.job.arguments"),
        "nor beside the telemetry choice");
    Write(emptied, YAML::Load("hstream_ui: {job: {}}\n"));
    Expect(named_of({}, emptied) == naming("hstream_ui.job"), "an overlay that names the saved job whole");
    Write(emptied, YAML::Load("hstream_ui: {job: {capture_telemetry: false}}\n"));
    Expect(!named_of({}, emptied), "an overlay that names the telemetry choice alone: " + Said(named_of({}, emptied)));
    Expect(!amd::PlaybackMayName("hstream_ui.job"), "a line may not name `hstream_ui.job` whole");
    // The stitcher's word for each frame's two camera frames is the one private property of the stitcher a
    // line may name (unit 28): with either value, beside another option, and beside another private property,
    // which is then the one named. The private properties whole, and every other one, stay refused.
    const std::string pair = "pipeline.hmstitcher.private-properties.emit-frame-pair-meta";
    Expect(!named_of({pair + "=0"}), "the frames' pairs, not asked for");
    Expect(!named_of({pair + "=1", "stitching.blend_mode=gpu-hard-seam"}), "the frames' pairs beside the blend");
    for (const char* other : {"high-bit-depth=0", "calibration-frame-count=3", "emit-frame-pair=1", "show=1"}) {
      const std::string key = std::string("pipeline.hmstitcher.private-properties.") + other;
      const std::string name = key.substr(0, key.find('='));
      Expect(named_of({key}) == naming(name), "another private property of the stitcher: " + Said(named_of({key})));
      Expect(named_of({pair + "=1", key}) == naming(name), "nor beside the frames' pairs: " + name);
    }
    Write(emptied, YAML::Load("pipeline: {hmstitcher: {private-properties: {}}}\n"));
    Expect(
        named_of({}, emptied) == naming("pipeline.hmstitcher.private-properties"),
        "an overlay that names the stitcher's private properties whole");
    Write(emptied, YAML::Load("pipeline: {hmstitcher: {private-properties: {emit-frame-pair-meta: 1}}}\n"));
    Expect(!named_of({}, emptied), "an overlay that names the frames' pairs alone: " + Said(named_of({}, emptied)));
    Expect(
        !amd::PlaybackMayName("pipeline.hmstitcher.private-properties"),
        "a line may not name the stitcher's private properties whole");
    Expect(!amd::PlaybackMayName("hstream_ui"), "nor `hstream_ui`");
    // The settings the calibration is made from, as the header lists them, are each refused whole.
    for (const char* setting : amd::kCalibrationSettings)
      Expect(!amd::PlaybackMayName(setting), std::string("a line may not name `") + setting + "` whole");
    // And everything outside them is open.
    for (const char* option :
         {"rink.camera.zoom_in_aggressiveness=12",
          "playback.start_seconds=60",
          "game.home_is_dark=true",
          "video_in.something_else=1",
          "pipeline.primary-gie.config-file=config_infer_yolov8m_hockey_roles.yaml",
          "pipeline.ds-playtracker.private-properties.telemetry-db-dir=/t",
          "pipeline.hmstitcher0.enable=0",
          "runtime.gpu_memory_profile=standard",
          "stitchingx.calibration_frame_count=3"}) {
      const auto said = named_of({option});
      Expect(!said, std::string("a line may name ") + option + ": " + Said(said));
    }
    // A spelling of the rotation the launcher's resolver does not read is no rotation to this rule.
    for (const char* option :
         {"stitching.post-stitch-rotate-degrees=0",
          "pipeline.hmstitcher.stitch-rotate-degrees=0",
          "pipeline.hmstitcher.properties.rotate-degrees=0"}) {
      const std::string key = std::string(option).substr(0, std::string(option).find('='));
      Expect(named_of({option}) == naming(key), key + " is no spelling of the rotation: " + Said(named_of({option})));
    }
    // What is named is read as the configurator reads it, by the leaves of the command line's rank: a legacy
    // spelling of a playback's setting is that setting, and is no key of `hstream_ui` to this rule.
    for (const char* option :
         {"hstream_ui.playback_start_time=00:01:02",
          "hstream_ui.playback_realtime=1",
          "hstream_ui.camera_controls.Exposure_x100=120",
          "hstream_ui.drivegpt_database.enabled=1"}) {
      const auto said = named_of({option});
      Expect(
          !said, std::string("a legacy spelling of a playback's setting may be named: ") + option + ": " + Said(said));
    }
    // What the account's settings and the game's own name is no part of the line: the rule reads the
    // command line's rank alone.
    YAML::Node choosing = YAML::Clone(user);
    choosing["stitching"]["control_point_matcher"] = "superpoint-lightglue";
    Write(home / ".hstream" / "hstream.yaml", choosing);
    Expect(!named_of({}), "a matcher the account's settings name is not the line's: " + Said(named_of({})));
    Write(home / ".hstream" / "hstream.yaml", user);
    YAML::Node counted = YAML::Clone(saved);
    counted["stitching"]["calibration_frame_count"] = 3;
    Write(settings, counted);
    Expect(!named_of({}), "a frame count the game's own settings name is not the line's: " + Said(named_of({})));
    Write(settings, saved);
  }
  // The rule's reach against the lists the calibration's own code keeps. Everything under `stitching`,
  // `hstream_ui` and the stitcher's section is refused but for the keys PlaybackMayName leaves open, so a
  // key of one of these lists is open only where it is one of those: each is named here and has to be
  // refused. And a key the test cannot place (a new input of the solve, read from a part of the settings
  // the rule does not cover) fails here too.
  {
    const auto refused_keys = [&](const std::vector<std::string>& keys, const std::string& of_what, size_t at_least) {
      Expect(keys.size() >= at_least, of_what + ": found in the source (" + std::to_string(keys.size()) + " keys)");
      for (const std::string& key : keys)
        Expect(!amd::PlaybackMayName(key), of_what + ": a playback line may not name " + key);
    };
    // The calibration's claim: one key for each member of the choices the configurator compares a launch
    // with, as the stitching library writes it into a game's settings. The choices are made up so that every
    // member is written; the library then holds the claim to the settings beside it, which these settings do
    // not have, and its answer to that is not asked: the claim it wrote is what is read.
    YAML::Node claimed = YAML::Load("hstream_ui: {stitching_calibration: {status: pending, invalidation_id: owner}}");
    hm::stitching::StitchingBackendChoices choices;
    choices.control_point_matcher = "akaze-hamming";
    choices.mapping_backend = "nona";
    choices.projection = "cylindrical";
    choices.manual_control_point_fingerprint = std::string(64, 'a');
    choices.calibration_frame_selection_fingerprint = "a-plan";
    choices.camera.input_lens.projection = "full-frame-fisheye";
    choices.camera.input_cameras["left.mp4"].horizontal_fov = 120;
    choices.camera.input_cameras["left.mp4"].vertical_fov = 90;
    choices.camera.input_start_times["left.mp4"] = 1.5;
    const absl::Status reserved =
        hm::stitching::reserve_stitching_backend_generation_in_config(claimed, "owner", choices);
    std::cout << "the library's answer to the made-up claim: " << reserved << std::endl;
    // Where each member of the claim is set: the key of the same name under `stitching`, but for the one
    // the claim holds by a fingerprint.
    const std::map<std::string, std::string> claims{
        {"calibration_frame_selection_fingerprint", "stitching.calibration_frame_selection"}};
    std::vector<std::string> members;
    for (const auto& entry : claimed["hstream_ui"]["stitching_calibration"]["backend_generation"]) {
      const std::string member = entry.first.as<std::string>();
      if (member == "invalidation_id")
        continue;
      const auto placed = claims.find(member);
      members.push_back(placed == claims.end() ? "stitching." + member : placed->second);
    }
    refused_keys(members, "the calibration's claim", 17);

    // The request to frame a saved alignment again: what its snapshot of a configuration reads, and the keys
    // it records as the solve and as the view (StitchingReframe.cpp, snapshot).
    const std::string snapshot =
        Between(reframe_source, "absl::StatusOr<Snapshot> snapshot(", "\nabsl::Status supported(");
    Expect(!snapshot.empty(), "the reframe request's snapshot is found in its source");
    std::vector<std::string> read;
    for (const std::string& key : Matches(snapshot, "[^_a-z]stitching\\[\"([a-z_]+)\"\\]"))
      read.push_back("stitching." + key);
    for (const std::string& path : Matches(snapshot, "node_at\\(config, \\{([^}]*)\\}\\)"))
      read.push_back(Joined(Quoted(path), "."));
    for (const std::string& path : Matches(snapshot, "node_at\\(stitching, \\{([^}]*)\\}\\)"))
      read.push_back("stitching." + Joined(Quoted(path), "."));
    for (const std::string& path : Matches(snapshot, "node_at\\(state, \\{([^}]*)\\}\\)"))
      read.push_back("hstream_ui.stitching_calibration." + Joined(Quoted(path), "."));
    // `stitching` itself is asked for whole, to read its keys from: no setting named.
    read.erase(std::remove(read.begin(), read.end(), std::string("stitching")), read.end());
    refused_keys(read, "what the reframe request's snapshot reads", 14);
    // Its two records, each key placed: where the snapshot reads it from.
    const std::map<std::string, std::vector<std::string>> placed{
        {"control_points", {"hstream_ui.stitching_calibration.control_points"}},
        {"frame_count", {"hstream_ui.stitching_calibration.frame_count"}},
        {"calibration_frame_selection_fingerprint", {"stitching.calibration_frame_selection"}},
        {"videos", {"game.videos"}},
        {"frame_offsets", {"game.stitching.frame_offsets", "stitching.frame_offsets"}},
        {"source_projection", {"video_in.projection"}},
        {"source_rotation", {"video_in.rotate_degrees"}}};
    const std::set<std::string> under_stitching{
        "control_point_matcher",
        "mapping_backend",
        "run_autooptimizer",
        "control_point_selection",
        "control_point_resolution",
        "control_point_filtering",
        "control_point_execution_provider",
        "camera_config",
        "camera_fov",
        "input_lens",
        "input_cameras",
        "input_start_times",
        "manual_control_points",
        "calibration_frame_inputs_fingerprint",
        "stitch_frame_time",
        "offsets",
        "projection",
        "projection_parameters",
        "projection_framing",
        "max_output_width"};
    std::set<std::string> recorded;
    for (const char* record : {"solver", "view"})
      for (const std::string& key : Matches(snapshot, std::string("[^_a-z]") + record + "\\[\"([a-z_]+)\"\\]"))
        recorded.insert(key);
    Expect(
        recorded.size() >= 27, "the snapshot's two records are found (" + std::to_string(recorded.size()) + " keys)");
    for (const std::string& key : recorded) {
      const auto place = placed.find(key);
      const bool known = place != placed.end() || under_stitching.count(key) > 0;
      Expect(
          known,
          "the reframe request records " + key +
              ": say where the snapshot reads it from, and that a playback line may not name that setting");
      if (!known)
        continue;
      for (const std::string& path :
           place != placed.end() ? place->second : std::vector<std::string>{"stitching." + key})
        Expect(!amd::PlaybackMayName(path), "the reframe request's " + key + ": a playback line may not name " + path);
    }

    // The configurator's own lists (configurator.cpp), read where they are written.
    std::vector<std::string> published;
    for (const std::string& key : Quoted(
             Before(configurator_source, "for (const char* key :", "latest[\"stitching\"][key] = YAML::Clone(desired")))
      published.push_back("stitching." + key);
    refused_keys(published, "the keys a view request publishes", 18);
    const std::string counted =
        Between(configurator_source, "absl::Status Configurator::reconcile_selected_frame_count_override(", "\n}\n");
    refused_keys(
        Quoted(Between(counted, "for (const char* path :", "if (explicit_value_rank(path) < 3)")),
        "the frame count's spellings",
        4);
    {
      // The bit depth's two keys, read where the configurator names them. The controls' older key is refused.
      // The stitcher's own is a line of the table since unit 30h, which the desktop's main window names on
      // every line: what it may hold is the start-up's own question (WindowLine.h).
      const std::vector<std::string> depth = Matches(configurator_source, "add_mode_candidate\\(\"([^\"]+)\",");
      Expect(
          depth.size() == 2 && depth[0] == "pipeline.hmstitcher.properties.high-bit-depth",
          "the bit depth's two keys are found in the source, the stitcher's own first");
      if (depth.size() == 2) {
        Expect(amd::PlaybackMayName(depth[0]), "the bit depth's key of the stitcher is a line of the table");
        refused_keys({depth[1]}, "the bit depth's key of the controls", 1);
      }
    }
    const std::string widths =
        Between(configurator_source, "absl::Status Configurator::map_stitch_max_output_width()", "\n}\n");
    std::vector<std::string> width_keys = Matches(widths, "get_node\\(config_, \"([^\"]+)\"\\)");
    const std::vector<std::string> maps =
        Matches(widths, "std::string\\(\"(pipeline\\.hmstitcher\\.[a-z\\-]+\\.)\"\\) \\+ alias");
    const std::vector<std::string> aliases = Quoted(Between(widths, "for (const char* alias :", ") {"));
    for (const std::string& map : maps)
      for (const std::string& alias : aliases)
        width_keys.push_back(map + alias);
    Expect(maps.size() == 2 && aliases.size() >= 4, "the width's maps and spellings are found in the source");
    refused_keys(width_keys, "the width's spellings", 9);
  }
  // Settings that do not read.
  {
    std::ofstream(settings) << "not: [a, map";
    const auto broken = amd::ResolveProgramLaunch(Launch("game"));
    Expect(!broken.ok(), "settings that are no YAML do not resolve: " + broken.status().ToString());
    std::ofstream(settings) << "- a\n- sequence\n";
    const auto sequence = amd::ResolveProgramLaunch(Launch("game"));
    Expect(
        absl::IsInvalidArgument(sequence.status()) &&
            sequence.status().message() == "Saved game configuration must be a map",
        "settings that are no map: " + sequence.status().ToString());
    Write(settings, saved);
  }

  // What the launcher decides after its loader, by its own resolvers: each of their refusals is this one's,
  // in the launcher's words.
  {
    const auto said =
        compared("a rotation named twice", {"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=7"});
    Expect(
        said && said->rfind("a Program launch the AMD launcher refuses: ", 0) == 0,
        "a rotation the launcher's settings do not resolve: " + Said(said));
    const auto mode = said_of({"telemetry.reuse.mode=sideways"});
    Expect(
        mode && mode->rfind("a Program launch the AMD launcher refuses: ", 0) == 0,
        "a replay's mode that is none: " + Said(mode));
  }
  // A file of the alignment that is there and holds nothing: the loader ends the launch, and so does this.
  {
    std::ofstream(state / "seam_file.png", std::ios::trunc);
    const auto said = compared("a seam that holds nothing");
    Expect(
        said ==
            "a Program launch the AMD launcher refuses: Invalid calibration artifact: " +
                (state / "seam_file.png").string(),
        "an artifact that is no artifact: " + Said(said));
    std::ofstream(state / "seam_file.png") << "seam";
  }
  // A play tracker's file that a save generated and that cannot be read goes back to what it was made from,
  // as in the loader: the two configurations are the same.
  {
    YAML::Node generated = YAML::Clone(saved);
    generated["pipeline"]["ds-playtracker"]["config-file"] = "_hockeymon/hstream-ui/play_tracker_config_gone.yaml";
    generated["hstream_ui"]["generated_runtime_keys"].push_back("pipeline.ds-playtracker.config-file");
    Write(settings, generated);
    Expect(!compared("a generated play tracker file that is gone"), "it plays with what the file was made from");
    Write(settings, saved);
  }
  // What does not resolve at all, each with the loader's status: a launch option that is no assignment,
  // settings larger than a game's may be, settings that are no YAML, an account whose settings do not read,
  // a structural file that is not there, a baseline that is not there.
  {
    const auto option = amd::ResolveProgramLaunch(Launch("game", {"no assignment"}));
    const auto theirs = hm::program::LoadProgramLaunchConfig(
        "game", application, {"no assignment"}, {}, LaunchStages::kProgramOrCalibration);
    Expect(
        !option.ok() && !theirs.ok() && option.status().message() == theirs.status().message(),
        "an option that is no assignment: " + option.status().ToString() + " | " + theirs.status().ToString());

    std::ofstream(settings) << std::string(5 << 20, '#') << "\n";
    const auto large = amd::ResolveProgramLaunch(Launch("game"));
    Expect(
        !large.ok() && large.status().message().find("game settings") != std::string_view::npos,
        "settings of five megabytes are not read: " + large.status().ToString());
    std::ofstream(settings) << "not: [a, map";
    const auto broken = amd::ResolveProgramLaunch(Launch("game"));
    Expect(
        absl::IsInvalidArgument(broken.status()) &&
            broken.status().message().rfind("Program startup configuration: ", 0) == 0,
        "settings that are no YAML, in the loader's words: " + broken.status().ToString());
    Write(settings, saved);

    std::ofstream(home / ".hstream" / "hstream.yaml") << "not: [a, map";
    const auto account = amd::ResolveProgramLaunch(Launch("game"));
    Expect(!account.ok(), "an account whose settings do not read: " + account.status().ToString());
    Write(home / ".hstream" / "hstream.yaml", user);

    fs::rename(application, configs / "kept-aside.yaml");
    const auto structural = amd::ResolveProgramLaunch(Launch("game"));
    Expect(
        absl::IsNotFound(structural.status()) && structural.status().message() == "Cannot read " + application.string(),
        "a structural file that is not there: " + structural.status().ToString());
    fs::rename(configs / "kept-aside.yaml", application);
    Expect(amd::ResolveProgramLaunch(Launch("game")).ok(), "and with it back the launch resolves again");

    const fs::path nowhere = root / "no-configs";
    fs::create_directories(nowhere);
    setenv("HM_CONFIG_ROOT", nowhere.c_str(), 1);
    const auto baseline = amd::ResolveProgramLaunch(Launch("game"));
    Expect(!baseline.ok(), "a baseline that is not there: " + baseline.status().ToString());
    setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  }

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
