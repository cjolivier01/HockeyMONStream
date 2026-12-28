// What the start-up reads of a Program launch before a game is claimed (ProgramLaunch.h): the launch
// resolved without writing anything, held equal to what the AMD launcher's own loader resolves for it;
// and what the one application does not play, each by its name, held to the loader's own choice of a
// launch's stages where the loader makes that choice.
//
// The game is this test's own, of files that hold nothing, as the loader's own test makes one: no media is
// read and no GPU is asked. Given `--game ID [OPTION...]` and the environment of a launch, the comparison
// is made on that game instead: a private copy of a real one, on a host that has it.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;
using hm::program::LaunchStages;

int failures = 0;
int checked = 0;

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
std::optional<std::string> Compared(
    const std::string& game,
    const fs::path& application,
    const std::vector<std::string>& options,
    const fs::path& overlay,
    const fs::path& watched,
    uintmax_t most,
    const std::string& what) {
  const std::string before = Listing(watched, most);
  const auto mine = amd::ResolveProgramLaunch(Launch(game, options, overlay));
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
  const bool calibrates = loaders->stages != LaunchStages::kProgram;
  const bool says_so = refused && refused->rfind("calibrating: ", 0) == 0;
  Expect(
      calibrates == says_so,
      what + ": the loader " + (calibrates ? "calibrates first" : "plays Program") +
          " and the start-up says: " + (refused ? *refused : "it plays"));
  Expect(mine->game == loaders->game, what + ": the game's directory");
  Expect(YAML::Dump(mine->saved) == YAML::Dump(loaders->saved_game), what + ": the saved settings as they were read");
  if (!calibrates) {
    Expect(
        YAML::Dump(mine->configuration.values) == YAML::Dump(loaders->configuration.values),
        what + ": the resolved configuration is the loader's");
    bool layers = mine->configuration.layers.size() == loaders->configuration.layers.size();
    for (size_t index = 0; layers && index < mine->configuration.layers.size(); ++index)
      layers = YAML::Dump(mine->configuration.layers[index]) == YAML::Dump(loaders->configuration.layers[index]);
    Expect(layers, what + ": its layers are the loader's");
    Expect(mine->configuration.ranks == loaders->configuration.ranks, what + ": and so is each leaf's rank");
  }
  return refused;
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
  std::cout << "the start-up says of the launch: " << Said(said) << std::endl;
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--game")
    return OnAGame(argv[2], {argv + 3, argv + argc});
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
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

  // A game no launch has settings for.
  auto none = amd::ResolveProgramLaunch(Launch("game"));
  Expect(!none.ok(), "a game without saved settings does not resolve: " + none.status().ToString());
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

  // The launch's options and its overlay are layers of the loader's, in the loader's order.
  const fs::path overlay = root / "run,settings=1.yaml";
  Write(overlay, YAML::Load("rink: {camera: {zoom_in_aggressiveness: 77}}\nplayback: {start_seconds: 60}\n"));
  compared("a launch with options", {"hstream_ui.playback_start_time=00:01:02", "video_out.output_width=1920"});
  compared("a launch with an overlay", {}, overlay);
  compared(
      "a launch with both",
      {"rink.camera.zoom_in_aggressiveness=12", "pipeline.ds-playtracker.private-properties.telemetry-db-dir=/t"},
      overlay);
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
  for (const char* mode : {"tracks", "detections"}) {
    const auto said = said_of({std::string("telemetry.reuse.mode=") + mode});
    Expect(
        said == std::string("replaying a recording's detections or tracks"),
        std::string("a launch that replays a recording's ") + mode + " is named: " + Said(said));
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
  // What the launcher's shared graph plays and the one application has not been shown to play yet.
  const std::string yet = "what the one application does not play yet: ";
  for (const auto& [option, words] : std::vector<std::pair<std::string, std::string>>{
           {"pipeline.primary-gie.interval=2", "AMD Program currently requires pipeline.primary-gie.interval=0"},
           {"pipeline.ds-playtracker.private-properties.rink-camera-enable=1",
            "AMD Program does not yet support rink framing; disable "
            "pipeline.ds-playtracker.private-properties.rink-camera-enable"},
           {"plot.plot_moving_boxes=true",
            "AMD Program does not yet support diagnostic drawing: pipeline.hmplaycropper.plot-play-tracking"}}) {
    const auto said = said_of({option});
    Expect(said == yet + words, option + " is named as what the one application does not play yet: " + Said(said));
  }
  Expect(!said_of({"pipeline.primary-gie.interval=0"}), "an interval of nought is no interval");
  {
    // A stitched output that is rotated, with its mask saved for that rotation: the launcher plays it on its
    // shared graph.
    const auto output =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 5., 2048, 1024);
    YAML::Node turned = YAML::Clone(saved);
    turned["rink"]["stitched_output_generation"] = output.ok() ? *output : std::string();
    Write(settings, turned);
    const auto said = said_of({"stitching.post_stitch_rotate_degrees=5"});
    Expect(
        said == yet + "AMD Program currently requires unrotated saved output geometry",
        "a rotated output whose mask is saved for it: " + Said(said));
    Write(settings, saved);
  }
  {
    // The archives of a launch the one application plays (unit 26): written, unless the launch asks for the
    // rink map on them, which the launcher draws in each archive's output; settings of the map that do not
    // resolve are the resolver's own refusal.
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
    Expect(
        mapped == std::string("the rink map on an archive (output.rink-map)"),
        "the rink map on an archive is named: " + Said(mapped));
    const auto unsized = written_of({"output.rink-map.size=huge"}, four);
    Expect(
        unsized ==
            std::string(
                "a Program launch the AMD launcher refuses: Invalid output.rink-map size, position or "
                "pool-frames (2..32)"),
        "a rink map that does not resolve is refused in the resolver's words: " + Said(unsized));

    // The launcher's own bitrate, `runtime.amd.output.bitrate_kbps`: refused where the launcher would write
    // an archive of the line at it, and nowhere else. The launcher reads the key for its Program archive and
    // its 4K copy, where a layer names it and no bitrate of the archive's sink outranks it.
    const std::string by_key = "an archive's bitrate by the AMD launcher's own key (runtime.amd.output.bitrate_kbps)";
    const std::string key = "runtime.amd.output.bitrate_kbps=20000";
    Expect(written_of({key}, copy) == by_key, "the 4K copy at the launcher's key: " + Said(written_of({key}, copy)));
    Expect(written_of({key}, program) == by_key, "the Program archive at it: " + Said(written_of({key}, program)));
    Expect(written_of({key}, four) == by_key, "and the four archives: " + Said(written_of({key}, four)));
    const std::set<std::string> others{"ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
    Expect(
        !written_of({key}, others),
        "the launcher reads the key for neither the mobile copy nor the stitched archive: " +
            Said(written_of({key}, others)));
    // A bitrate of the archive's own sink named at the key's layer outranks it: the launcher writes that one.
    const std::string copys_own = "pipeline.sink6.bitrate=30000000", programs_own = "pipeline.sink2.bitrate=30000000";
    Expect(
        !written_of({key, copys_own}, copy),
        "the 4K copy's own bitrate beside the key: " + Said(written_of({key, copys_own}, copy)));
    Expect(!written_of({key, programs_own}, program), "the Program archive's own beside the key");
    Expect(written_of({key, copys_own}, program) == by_key, "the copy's bitrate is not the Program archive's");
    Expect(written_of({key, programs_own}, copy) == by_key, "nor the Program archive's the copy's");
    Expect(written_of({key, copys_own, programs_own}, others) == std::nullopt, "and neither is asked of the others");
    Expect(
        written_of({key, "pipeline.sink6.bitrate=null"}, copy) == by_key, "a bitrate named as none outranks nothing");
    // The canonical bitrate at the key's own layer does not outrank it, for either archive.
    Expect(
        written_of({key, "video_out.bit_rate=25000000"}, program) == by_key,
        "the canonical bitrate at the key's layer");
    {
      // The key in the game's own settings, below the launch's options. An option that names the sink's bitrate
      // outranks it; the canonical bitrate outranks it for the Program archive and never for the copy; and with
      // neither, the launcher writes at the key.
      YAML::Node keyed = YAML::Clone(saved);
      keyed["runtime"]["amd"]["output"]["bitrate_kbps"] = 20000;
      Write(settings, keyed);
      Expect(written_of({}, copy) == by_key, "the key in the game's settings, the copy: " + Said(written_of({}, copy)));
      Expect(written_of({}, program) == by_key, "and the Program archive");
      Expect(!written_of({}, others), "and not the others");
      Expect(!written_of({copys_own}, copy), "an option's bitrate for the copy outranks the game's key");
      Expect(!written_of({programs_own}, program), "and one for the Program archive");
      const std::string canonical = "video_out.bit_rate=25000000";
      Expect(
          !written_of({canonical}, program),
          "the canonical bitrate above the key is the Program archive's: " + Said(written_of({canonical}, program)));
      Expect(written_of({canonical}, copy) == by_key, "and never the copy's");
      // The other way round: the sink's bitrate in the game's settings and the key in an option above it.
      YAML::Node sunk = YAML::Clone(saved);
      sunk["pipeline"]["sink6"]["bitrate"] = 30000000;
      Write(settings, sunk);
      Expect(!written_of({}, copy), "a sink's bitrate in the game's settings and no key");
      Expect(written_of({key}, copy) == by_key, "the key in an option above the game's bitrate for the sink");
      Write(settings, saved);
    }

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
  // the application's configurator would drop the saved output of another rotation once the game is claimed.
  {
    const auto turned_of = [&](const std::vector<std::string>& options, const fs::path& overlay = {}) {
      const auto launch = amd::ResolveProgramLaunch(Launch("game", options, overlay));
      return launch.ok() ? amd::LaunchTurnsTheSavedOutput(*launch)
                         : std::optional<std::string>(launch.status().ToString());
    };
    const auto turning = [](const std::string& angle, const std::string& why) {
      return std::optional<std::string>(
          "turning the stitched output: the launch's rotation is " + angle +
          " degrees, and the saved rink mask and scoreboard corners of game would be dropped for it (" + why + ")");
    };
    const std::string record = "the game's record of the rotation its mask was made for is not of this rotation";
    const auto output_of = [](double degrees) {
      const auto name =
          hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", degrees, 2048, 1024);
      return name.ok() ? *name : std::string();
    };
    Expect(!turned_of({}), "a launch that names no rotation, on a game that has none: " + Said(turned_of({})));
    // Whichever layer names it: an option, the two options the launcher's parser makes of its own rotation
    // option, an alias, the stitcher's own key, an overlay, the account's settings.
    for (const std::vector<std::string>& options : std::vector<std::vector<std::string>>{
             {"stitching.post_stitch_rotate_degrees=1.5"},
             {"stitching.post_stitch_rotate_degrees=1.5", "pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"},
             {"stitching.stitch_rotate_degrees=1.5"},
             {"pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"}}) {
      const auto said = turned_of(options);
      Expect(said == turning("1.5", record), "a rotation by " + options.front() + " is named: " + Said(said));
    }
    const fs::path rotating = root / "rotating.yaml";
    Write(rotating, YAML::Load("stitching: {post_stitch_rotate_degrees: 1.5}"));
    Expect(
        turned_of({}, rotating) == turning("1.5", record),
        "a rotation by an overlay is named: " + Said(turned_of({}, rotating)));
    YAML::Node rotated_account = YAML::Clone(user);
    rotated_account["stitching"]["post_stitch_rotate_degrees"] = 1.5;
    Write(home / ".hstream" / "hstream.yaml", rotated_account);
    Expect(
        turned_of({}) == turning("1.5", record),
        "a rotation by the account's settings is named: " + Said(turned_of({})));
    Expect(!turned_of({"stitching.post_stitch_rotate_degrees=0"}), "and an option that takes it back plays");
    Write(home / ".hstream" / "hstream.yaml", user);
    // The record: a game whose mask was made for a rotation plays a launch of that rotation and no other.
    YAML::Node recorded = YAML::Clone(saved);
    recorded["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 1.5;
    recorded["rink"]["stitched_output_generation"] = output_of(1.5);
    Write(settings, recorded);
    Expect(
        !turned_of({"stitching.post_stitch_rotate_degrees=1.5"}),
        "a launch of the rotation the game's record and its saved output are of: " +
            Said(turned_of({"stitching.post_stitch_rotate_degrees=1.5"})));
    Expect(turned_of({}) == turning("0", record), "an unrotated launch of that game is named: " + Said(turned_of({})));
    // No record, and the game's own setting is a rotation: a launch that takes the rotation back is turned.
    YAML::Node own = YAML::Clone(saved);
    own["stitching"]["post_stitch_rotate_degrees"] = 3;
    Write(settings, own);
    Expect(
        turned_of({"stitching.post_stitch_rotate_degrees=0"}) == turning("0", record),
        "a launch without the rotation of a game whose own setting is one: " +
            Said(turned_of({"stitching.post_stitch_rotate_degrees=0"})));
    // A record that agrees and a saved output that does not: the output's own name decides.
    YAML::Node named = YAML::Clone(saved);
    named["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 0;
    named["rink"]["stitched_output_generation"] = output_of(5.);
    Write(settings, named);
    Expect(
        turned_of({}) == turning("0", "the saved output is rotated by 5 degrees"),
        "a saved output of another rotation than its record's: " + Said(turned_of({})));
    named["rink"]["stitched_output_generation"] = output_of(0.);
    Write(settings, named);
    Expect(!turned_of({}), "a record and a saved output of the launch's rotation: " + Said(turned_of({})));
    Write(settings, saved);
    // A key of the stitcher's own that names another angle than the launch's: the launcher ends the launch.
    const auto another = turned_of({"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=2"});
    Expect(
        another && another->rfind("a launch the AMD launcher refuses: ", 0) == 0,
        "a stitcher's own key of another angle is refused in the launcher's words: " + Said(another));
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
