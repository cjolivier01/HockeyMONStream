#include "src/apps/hstream-ui/StitchingExperimentBackend.h"
#include "src/apps/hstream-ui/StitchingExperimentStore.h"

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

#include <opencv2/imgcodecs.hpp>
#include <sys/syscall.h>
#include <tiffio.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "yaml-cpp/yaml.h"

namespace fs = std::filesystem;

namespace {

std::mutex fsync_probe_mutex;
bool fsync_probe_active = false;
fs::path fsync_failure_path;
int fsync_failures = 0;
std::vector<fs::path> fsync_paths;

} // namespace

// Interpose only in this test executable so the production durability barriers
// experience a real EIO return without adding production failure switches.
extern "C" int fsync(int descriptor) {
  {
    std::lock_guard<std::mutex> lock(fsync_probe_mutex);
    if (fsync_probe_active) {
      char target[4096];
      const auto count = ::readlink(("/proc/self/fd/" + std::to_string(descriptor)).c_str(), target, sizeof(target));
      if (count > 0 && count < static_cast<ssize_t>(sizeof(target))) {
        const fs::path path(std::string(target, static_cast<size_t>(count)));
        fsync_paths.push_back(path);
        if (path == fsync_failure_path && fsync_failures == 0) {
          ++fsync_failures;
          errno = EIO;
          return -1;
        }
      }
    }
  }
  return static_cast<int>(::syscall(SYS_fsync, descriptor));
}

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

bool write(const fs::path& path, const std::string& contents) {
  fs::create_directories(path.parent_path());
  fs::create_directories(path.parent_path());
  std::ofstream output(path);
  output << contents;
  return output.good();
}

bool input_inventory(const fs::path& game, const std::vector<fs::path>& aliases) {
  const auto manifest = YAML::LoadFile((game / "_hockeymon/manifest.json").string());
  std::set<std::string> expected;
  for (const auto& alias : aliases) {
    expected.insert(alias.generic_string());
    for (auto parent = alias.parent_path(); !parent.empty(); parent = parent.parent_path())
      if (parent != "_hockeymon")
        expected.insert(parent.generic_string());
  }
  bool ok = true;
  for (const auto& entry : manifest["files"]) {
    if (entry["role"].as<std::string>() != "input-reference")
      continue;
    const fs::path path(entry["path"].as<std::string>());
    const bool alias = std::find(aliases.begin(), aliases.end(), path) != aliases.end();
    ok &= expect(expected.erase(path.generic_string()) == 1, "inventory must not adopt original input targets");
    ok &= expect(
        entry["kind"].as<std::string>() == (alias ? "symlink" : "directory") && !entry["size_bytes"],
        "input inventory must describe the alias or parent directory without following its target");
    ok &= expect(
        entry["producer"].as<std::string>() == "stitching-experiment",
        "candidate input inventory must identify the workspace producer");
  }
  return expect(expected.empty(), "candidate inventory must include every alias and its parent topology") && ok;
}

bool private_input_inventory(const fs::path& root) {
  const auto game = root / "private-input-game";
  const auto experiments = root / "private-input-experiments";
  if (!write(game / "recordings/left.mp4", "left") || !write(game / "recordings/right.mp4", "right") ||
      !write(game / "profiles/calibration.json", "{}") ||
      !write(
          game / "_hockeymon/config.yaml",
          "game:\n  videos:\n"
          "    left: [_hockeymon/inputs/left.mp4]\n    right: [_hockeymon/inputs/right.mp4]\n"
          "hstream_ui:\n  video_roles:\n"
          "    left: [_hockeymon/inputs/left.mp4]\n    right: [_hockeymon/inputs/right.mp4]\n"))
    return false;
  fs::create_directory(game / "_hockeymon/inputs");
  fs::create_symlink(game / "recordings/left.mp4", game / "_hockeymon/inputs/left.mp4");
  fs::create_symlink(game / "recordings/right.mp4", game / "_hockeymon/inputs/right.mp4");
  fs::create_symlink(game / "profiles/calibration.json", game / "_hockeymon/inputs/left_calibration.json");
  const auto workspace = CreateStitchingExperimentWorkspace(game, experiments, {100, 2, "00:00:00", std::nullopt}, 1);
  if (!expect(workspace.ok(), "private media aliases shared by both role maps must create a candidate")) {
    if (!workspace.ok())
      std::cerr << workspace.status() << '\n';
    return false;
  }
  const std::vector<fs::path> aliases{
      "_hockeymon/inputs/left.mp4", "_hockeymon/inputs/right.mp4", "_hockeymon/inputs/left_calibration.json"};
  bool ok = input_inventory(workspace->game_directory, aliases);
  const auto clone = CreateStitchingExperimentEditableCopy(*workspace, experiments, 2);
  if (!expect(clone.ok(), "a candidate can reuse private media aliases in an editable copy"))
    return false;
  ok &= input_inventory(clone->game_directory, aliases);
  const auto subsequent = CreateStitchingExperimentEditableCopy(*clone, experiments, 3);
  if (!expect(subsequent.ok(), "a clone of a private-input clone must remain usable"))
    return false;
  ok &= input_inventory(subsequent->game_directory, aliases);
  for (const auto& alias : aliases)
    ok &= expect(
        fs::read_symlink(subsequent->game_directory / alias) == fs::canonical(game / alias),
        "clone-of-clone aliases must still reference the original file directly");
  auto snapshot = SnapshotStitchingExperimentWorkspace(*workspace, experiments / "attempt");
  if (!expect(snapshot.ok(), "workflow snapshots must retain admitted private camera and calibration aliases")) {
    if (!snapshot.ok())
      std::cerr << snapshot.status() << '\n';
    return false;
  }
  ok &= input_inventory(snapshot->game_directory, aliases);
  for (const auto& alias : aliases)
    ok &= expect(
        fs::read_symlink(snapshot->game_directory / alias) == fs::canonical(game / alias),
        "workflow private input aliases must reference the original file directly");
  snapshot = SnapshotStitchingExperimentWorkspace(*snapshot, experiments / "next-attempt");
  ok &= expect(snapshot.ok(), "private input aliases must survive successive workflow stages");
  auto historical = *workspace;
  historical.settings.control_point_selection.reset();
  const auto old_path = historical.game_directory / "_hockeymon/config.yaml";
  auto old_config = YAML::LoadFile(old_path.string());
  old_config["stitching"].remove("control_point_selection");
  const auto old_bytes = YAML::Dump(old_config);
  write(old_path, old_bytes);
  const auto old_snapshot = SnapshotStitchingExperimentWorkspace(historical, experiments / "legacy-attempt");
  ok &= expect(
      old_snapshot.ok() && old_snapshot->settings.control_point_selection == "legacy",
      "Historical workflow workspaces must freeze Legacy on resume");
  if (old_snapshot.ok()) {
    const auto frozen = YAML::LoadFile((old_snapshot->game_directory / "_hockeymon/config.yaml").string());
    std::ifstream original(old_path);
    const std::string unchanged((std::istreambuf_iterator<char>(original)), std::istreambuf_iterator<char>());
    ok &= expect(
        frozen["stitching"]["control_point_selection"].as<std::string>() == "legacy" && unchanged == old_bytes,
        "Only the successor pins Legacy; the sealed historical source stays unchanged");
  }
  fs::create_symlink(game / "recordings/left.mp4", workspace->game_directory / "_hockeymon/unowned.mp4");
  ok &= expect(
      !SnapshotStitchingExperimentWorkspace(*workspace, experiments / "unowned-attempt").ok(),
      "workflow snapshots must still reject private links outside admitted inputs");
  return ok;
}

// The main window's Video Sets import leaves a recording where it is and
// links to it from the game: under the private _hockeymon/hstream-ui/<role>/
// for Left, Center and Right, and in a camN directory, registered in the
// inventory, for Auto. A candidate takes those two and nothing else that
// leads out of the selected game.
bool imported_recordings(const fs::path& root) {
  const auto recordings = root / "imported-recordings";
  const auto experiments = root / "imported-experiments";
  if (!write(recordings / "left.mp4", "left") || !write(recordings / "right.mp4", "right") ||
      !write(recordings / "GX010082.MP4", "auto left") || !write(recordings / "GX010100.MP4", "auto right") ||
      !write(recordings / "notes.txt", "not a recording") || !write(recordings / "left_calibration.json", "{}"))
    return false;
  const StitchingExperimentSettings settings{100, 2, "00:00:00", std::nullopt};
  const auto role_config = [](const std::string& left, const std::string& right) {
    return "game:\n  videos:\n    left: [" + left + "]\n    right: [" + right +
        "]\n"
        "hstream_ui:\n  video_roles:\n    left: [" +
        left + "]\n    right: [" + right + "]\n";
  };
  const fs::path left_alias = "_hockeymon/hstream-ui/left/left.mp4";
  const fs::path right_alias = "_hockeymon/hstream-ui/right/right.mp4";
  // A game as two explicit-role imports leave it, with `left` reached by its
  // own path so that a case can put exactly one thing wrong.
  const auto by_role = [&](const std::string& name, const fs::path& left = {}) {
    const auto game = root / name;
    const auto used = left.empty() ? left_alias : left;
    if (!write(game / "_hockeymon/config.yaml", role_config(used.generic_string(), right_alias.generic_string())))
      throw std::runtime_error("cannot write an imported fixture");
    fs::create_directories(game / "_hockeymon/hstream-ui/left");
    fs::create_directories(game / "_hockeymon/hstream-ui/right");
    fs::create_symlink(recordings / "right.mp4", game / right_alias);
    return game;
  };
  // Each refusal is held by its status and by the words it answers with.
  const std::string outside = "must be inside the selected game";
  const auto refused = [&](const fs::path& game, absl::StatusCode code, const std::string& said, const char* message) {
    const auto workspace = CreateStitchingExperimentWorkspace(game, experiments, settings, 1);
    if (workspace.ok() || workspace.status().code() != code ||
        std::string(workspace.status().message()).find(said) == std::string::npos) {
      std::cerr << (workspace.ok() ? "a candidate was created" : workspace.status().ToString()) << '\n';
      return expect(false, message);
    }
    return true;
  };
  bool ok = true;

  const auto game = by_role("imported-by-role");
  fs::create_symlink(recordings / "left.mp4", game / left_alias);
  const auto workspace = CreateStitchingExperimentWorkspace(game, experiments, settings, 1);
  if (!expect(workspace.ok(), "recordings imported under Left and Right must create a candidate")) {
    std::cerr << workspace.status() << '\n';
    return false;
  }
  const std::vector<fs::path> aliases{left_alias, right_alias};
  ok &= input_inventory(workspace->game_directory, aliases);
  ok &= expect(
      fs::read_symlink(workspace->game_directory / left_alias) == fs::canonical(recordings / "left.mp4") &&
          fs::read_symlink(workspace->game_directory / right_alias) == fs::canonical(recordings / "right.mp4"),
      "a candidate links to each recording itself, not to the game's link to it");
  const auto frozen = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
  ok &= expect(
      frozen["game"]["videos"]["left"][0].as<std::string>() == left_alias.generic_string() &&
          frozen["hstream_ui"]["video_roles"]["right"][0].as<std::string>() == right_alias.generic_string(),
      "a candidate keeps the names the import gave the recordings");
  // A candidate is a game too. Its links sit under the same names, and the
  // experiment registered them: they are its inputs, not an import, and it
  // is still no source for a new candidate outside the clone paths.
  ok &= refused(
      workspace->game_directory,
      absl::StatusCode::kInvalidArgument,
      outside,
      "a candidate's links under the import directory are not imports");
  const auto copy = CreateStitchingExperimentEditableCopy(*workspace, experiments, 2);
  ok &= expect(copy.ok(), "a candidate of imported recordings can be copied like any other");
  if (copy.ok())
    ok &= expect(
        fs::read_symlink(copy->game_directory / left_alias) == fs::canonical(recordings / "left.mp4"),
        "the copy links to the recording itself too");
  // The selected game may be reached through a directory alias.
  const auto alias = root / "imported-by-role-alias";
  fs::create_directory_symlink(game, alias);
  ok &= expect(
      CreateStitchingExperimentWorkspace(alias, experiments / "alias", settings, 1).ok(),
      "imported recordings stay usable through an alias of the game directory");
  // An absolute spelling of the same name is the same import.
  if (!write(game / "_hockeymon/config.yaml", role_config((game / left_alias).string(), (game / right_alias).string())))
    return false;
  const auto absolute = CreateStitchingExperimentWorkspace(game, experiments, settings, 3);
  ok &= expect(
      absolute.ok() && fs::is_symlink(absolute->game_directory / left_alias),
      "an imported recording configured by its absolute name keeps its name in the game");

  // Each of these has exactly one thing that the import does not make.
  const fs::path elsewhere = "_hockeymon/inputs/left.mp4";
  auto other = by_role("imported-private-elsewhere", elsewhere);
  fs::create_directories(other / "_hockeymon/inputs");
  fs::create_symlink(recordings / "left.mp4", other / elsewhere);
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      outside + ": _hockeymon/inputs/left.mp4",
      "a link out of the game from private state other than the import directory must be refused");

  other = by_role("imported-unknown-role", "_hockeymon/hstream-ui/top/left.mp4");
  fs::create_directories(other / "_hockeymon/hstream-ui/top");
  fs::create_symlink(recordings / "left.mp4", other / "_hockeymon/hstream-ui/top/left.mp4");
  ok &= refused(
      other, absl::StatusCode::kInvalidArgument, outside, "the import directory has Left, Center and Right only");

  other = by_role("imported-nested", "_hockeymon/hstream-ui/left/more/left.mp4");
  fs::create_directories(other / "_hockeymon/hstream-ui/left/more");
  fs::create_symlink(recordings / "left.mp4", other / "_hockeymon/hstream-ui/left/more/left.mp4");
  ok &= refused(other, absl::StatusCode::kInvalidArgument, outside, "an import is a link directly under its role");

  // The role directory is a link to a directory of links: the recording's
  // own name is as the import makes it, the directory above it is not the game's.
  const auto links = root / "imported-links";
  fs::create_directories(links);
  fs::create_symlink(recordings / "left.mp4", links / "left.mp4");
  other = by_role("imported-linked-role");
  fs::remove(other / "_hockeymon/hstream-ui/left");
  fs::create_directory_symlink(links, other / "_hockeymon/hstream-ui/left");
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      outside,
      "a recording reached through a linked role directory must be refused");

  other = by_role("imported-linked-role-of-files");
  fs::remove(other / "_hockeymon/hstream-ui/left");
  fs::create_directory_symlink(recordings, other / "_hockeymon/hstream-ui/left");
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      outside,
      "a file in a linked role directory is no link the import made");

  other = by_role("imported-not-a-video");
  fs::create_symlink(recordings / "notes.txt", other / left_alias);
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      "resolves to an unsupported file",
      "an import that ends at something other than a video");

  other = by_role("imported-dangling");
  fs::create_symlink(recordings / "removed.mp4", other / left_alias);
  ok &= refused(
      other, absl::StatusCode::kNotFound, "is missing", "an import whose recording is gone is missing, not usable");

  other = by_role("imported-linked-sidecar");
  fs::create_symlink(recordings / "left.mp4", other / left_alias);
  fs::create_symlink(recordings / "left_calibration.json", other / "_hockeymon/hstream-ui/left/left_calibration.json");
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      "calibration asset " + outside,
      "the import links recordings: a calibration sidecar linked out of the game must still be refused");

  // An inventory that cannot be read says nothing about who made a link: no candidate.
  other = by_role("imported-broken-inventory");
  fs::create_symlink(recordings / "left.mp4", other / left_alias);
  if (!write(other / "_hockeymon/manifest.json", "{ not an inventory"))
    return false;
  ok &= refused(
      other,
      absl::StatusCode::kFailedPrecondition,
      "Invalid game manifest",
      "a broken inventory must refuse the game, not pass for one that lists nothing");

  // Auto imports: a link in a camN directory that the import registered.
  const auto automatic = [&](const std::string& name) {
    const auto imported = root / name;
    if (!write(imported / "_hockeymon/config.yaml", "hstream_ui: {}\n"))
      throw std::runtime_error("cannot write an Auto fixture");
    fs::create_directories(imported / "cam1");
    fs::create_directories(imported / "cam2");
    fs::create_symlink(recordings / "GX010082.MP4", imported / "cam1/GX010082.MP4");
    fs::create_symlink(recordings / "GX010100.MP4", imported / "cam2/GX010100.MP4");
    return imported;
  };
  const auto register_import = [](const fs::path& imported, const char* producer, bool both = true) {
    bool registered = true;
    for (const char* path : {"cam1", "cam1/GX010082.MP4", "cam2", "cam2/GX010100.MP4"}) {
      if (!both && std::string(path) == "cam2/GX010100.MP4")
        continue;
      registered &= hm::game_storage::RegisterInput(imported, path, producer).ok();
    }
    return registered;
  };
  auto auto_game = automatic("imported-auto");
  ok &= refused(
      auto_game,
      absl::StatusCode::kInvalidArgument,
      outside,
      "links in camN directories that nothing registered must not leave the game");
  ok &= expect(register_import(auto_game, "hstream-ui"), "the Auto import registers its links");
  const auto auto_workspace = CreateStitchingExperimentWorkspace(auto_game, experiments, settings, 1);
  if (!expect(auto_workspace.ok(), "recordings imported as Auto must create a candidate")) {
    std::cerr << auto_workspace.status() << '\n';
    return false;
  }
  ok &= input_inventory(auto_workspace->game_directory, {"cam1/GX010082.MP4", "cam2/GX010100.MP4"});
  ok &= expect(
      fs::read_symlink(auto_workspace->game_directory / "cam1/GX010082.MP4") ==
              fs::canonical(recordings / "GX010082.MP4") &&
          fs::read_symlink(auto_workspace->game_directory / "cam2/GX010100.MP4") ==
              fs::canonical(recordings / "GX010100.MP4"),
      "an Auto candidate links to each recording itself");
  ok &= refused(
      auto_workspace->game_directory,
      absl::StatusCode::kInvalidArgument,
      outside,
      "a candidate's links to its source's recordings are not imports");

  // In the private import directory too, a link somebody else registered as
  // its input is that producer's.
  other = by_role("imported-registered-elsewhere");
  fs::create_symlink(recordings / "left.mp4", other / left_alias);
  ok &= expect(
      hm::game_storage::RegisterInput(other, left_alias, "someone-else").ok(), "another producer registers the link");
  ok &= refused(
      other,
      absl::StatusCode::kInvalidArgument,
      outside,
      "a link in the import directory that another producer registered is not the import's");

  auto_game = automatic("imported-auto-other-producer");
  ok &= expect(register_import(auto_game, "someone-else"), "another producer registers the same links");
  ok &= refused(
      auto_game,
      absl::StatusCode::kInvalidArgument,
      outside,
      "only the import's own registration lets a camN link leave the game");

  auto_game = automatic("imported-auto-one-registered");
  ok &= expect(register_import(auto_game, "hstream-ui", false), "one of two links is registered");
  ok &= refused(
      auto_game,
      absl::StatusCode::kInvalidArgument,
      outside,
      "every camN link out of the game needs its own registration");

  auto_game = automatic("imported-auto-linked-directory");
  ok &= expect(register_import(auto_game, "hstream-ui"), "the Auto import registers its links");
  fs::remove(auto_game / "cam2/GX010100.MP4");
  fs::remove(auto_game / "cam2");
  fs::create_directory_symlink(recordings, auto_game / "cam2");
  // Auto discovery does not count a linked folder as a camera folder at all.
  ok &= refused(
      auto_game,
      absl::StatusCode::kFailedPrecondition,
      "at least two camera videos",
      "a camN directory that became a link is not a camera directory of the game");

  // Nor does it count a link whose recording is gone as a camera video: the link
  // is passed over, where an explicit role's is answered as missing.
  auto_game = automatic("imported-auto-dangling");
  ok &= expect(register_import(auto_game, "hstream-ui"), "the Auto import registers its links");
  fs::remove(auto_game / "cam2/GX010100.MP4");
  fs::create_symlink(recordings / "removed.mp4", auto_game / "cam2/GX010100.MP4");
  ok &= refused(
      auto_game,
      absl::StatusCode::kFailedPrecondition,
      "at least two camera videos",
      "an Auto import whose recording is gone is passed over, not answered as missing");

  // Named by a configuration, the same folder reaches the experiment's own
  // check: the link below it is registered and ends at a video, and the folder
  // above it is not the game's.
  auto_game = automatic("imported-auto-linked-directory-configured");
  ok &= expect(register_import(auto_game, "hstream-ui"), "the Auto import registers its links");
  const auto camera_links = root / "imported-camera-links";
  fs::create_directories(camera_links);
  fs::create_symlink(recordings / "GX010100.MP4", camera_links / "GX010100.MP4");
  fs::remove(auto_game / "cam2/GX010100.MP4");
  fs::remove(auto_game / "cam2");
  fs::create_directory_symlink(camera_links, auto_game / "cam2");
  if (!write(auto_game / "_hockeymon/config.yaml", role_config("cam1/GX010082.MP4", "cam2/GX010100.MP4")))
    return false;
  ok &= refused(
      auto_game,
      absl::StatusCode::kInvalidArgument,
      outside + ": cam2/GX010100.MP4",
      "a registered link reached through a linked camN directory must be refused");
  return ok;
}

bool auto_workspace_snapshots(const fs::path& root) {
  bool ok = true;
  for (const bool camera_directories : {false, true}) {
    const auto fixture = root / (camera_directories ? "auto-camera-directories" : "auto-gopro");
    const auto game = fixture / "game";
    const std::vector<fs::path> media = camera_directories
        ? std::vector<fs::path>{"cam1/part1.mp4", "cam1/part2.mp4", "cam2/part1.mp4", "cam2/part2.mp4"}
        : std::vector<fs::path>{"GX010106.MP4", "GX020106.MP4", "GX010107.MP4", "GX020107.MP4"};
    for (const auto& relative : media)
      if (!write(game / relative, relative.string()))
        return false;
    if (!write(game / "_hockeymon/config.yaml", "stitching: {camera_config: auto}\n") ||
        !write(game / "program-output.mp4", "not an input"))
      return false;
    auto current = CreateStitchingExperimentWorkspace(game, fixture / "queued", {1500, 4, "00:00:00"}, 1);
    if (!expect(current.ok(), "fresh Auto candidate must discover camera chapters without saved roles"))
      return false;
    const auto config_path = current->game_directory / "_hockeymon/config.yaml";
    std::ifstream input(config_path);
    const std::string original{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const auto config = YAML::Load(original);
    const auto roles = config["game"] ? config["game"]["videos"] : YAML::Node{};
    ok &= expect(!roles || roles.IsNull(), "Auto snapshot fixture must have no oriented playlist");
    const auto generation = current->invalidation_id;
    for (const char* stage : {"prepare", "baseline"}) {
      current = SnapshotStitchingExperimentWorkspace(*current, fixture / stage);
      if (!expect(current.ok(), "Auto media must survive serial workflow snapshots")) {
        if (!current.ok())
          std::cerr << current.status() << '\n';
        return false;
      }
      std::ifstream copied(current->game_directory / "_hockeymon/config.yaml");
      const std::string bytes{std::istreambuf_iterator<char>(copied), std::istreambuf_iterator<char>()};
      ok &= expect(
          bytes == original && current->invalidation_id == generation,
          "Auto snapshots must preserve exact configuration and generation before orientation");
      for (const auto& relative : media)
        ok &= expect(
            fs::is_symlink(current->game_directory / relative) &&
                fs::read_symlink(current->game_directory / relative) == fs::canonical(game / relative),
            "every Auto chapter must link directly to its original recording");
      ok &= input_inventory(current->game_directory, media);
      ok &= expect(
          !fs::exists(current->game_directory / "program-output.mp4"),
          "snapshot Auto discovery must not adopt published video outputs");
    }
    const auto copy = CreateStitchingExperimentEditableCopy(*current, fixture / "editable", 2);
    ok &= expect(copy.ok(), "a fresh linked Auto workspace must remain copyable before orientation");
    if (copy.ok())
      ok &= input_inventory(copy->game_directory, media);
    for (const auto& relative : media)
      fs::remove(current->game_directory / relative);
    const auto missing = SnapshotStitchingExperimentWorkspace(*current, fixture / "missing");
    ok &= expect(
        !missing.ok() && absl::IsFailedPrecondition(missing.status()) &&
            !fs::exists(fixture / "missing" / current->game_id),
        "input-free Auto snapshots must fail preparation and remove their incomplete successor");
  }
  return ok;
}

struct FsyncProbe {
  explicit FsyncProbe(const fs::path& fail_at = {}) {
    std::lock_guard<std::mutex> lock(fsync_probe_mutex);
    fsync_failure_path = fail_at;
    fsync_failures = 0;
    fsync_paths.clear();
    fsync_probe_active = true;
  }
  ~FsyncProbe() {
    std::lock_guard<std::mutex> lock(fsync_probe_mutex);
    fsync_probe_active = false;
  }
};

bool durable_workspace_publication(const fs::path& root) {
  const fs::path game = root / "durable-game";
  const fs::path left = game / "cam1" / "chapters" / "left.mp4";
  const fs::path right = game / "cam2" / "right.mp4";
  const fs::path sidecar = game / "cam1" / "chapters" / "left-calibration.yaml";
  if (!write(left, "left recording") || !write(right, "right recording") || !write(sidecar, "camera: left") ||
      !write(
          game / "_hockeymon/config.yaml",
          "game:\n  videos:\n    left: [cam1/chapters/left.mp4]\n    right: [cam2/right.mp4]\n"))
    return false;
  auto store = OpenStitchingExperimentStore(game);
  if (!expect(store.ok(), "durable workspace fixture store must open"))
    return false;
  const StitchingExperimentSettings settings{100, 2, "00:00:00", std::nullopt};
  const auto create_queued = [&](const fs::path& session, int sequence) -> absl::Status {
    auto workspace = CreateStitchingExperimentWorkspace(game, session, settings, sequence);
    if (!workspace.ok())
      return workspace.status();
    StoredStitchingExperiment record;
    record.workspace = *workspace;
    record.state = "queued";
    record.sequence = sequence;
    return SaveStitchingExperiment(*store, record);
  };
  bool ok = true;
  for (int stage = 0; stage < 6; ++stage) {
    const fs::path session = store->directory / "sessions" / ("failed-session-" + std::to_string(stage));
    const fs::path candidate = session / ("durable-game-stitch-exp-" + std::to_string(stage + 1));
    const std::vector<fs::path> barriers{
        candidate / "_hockeymon/config.yaml",
        candidate / "cam1" / "chapters",
        candidate,
        session,
        session.parent_path(),
        store->directory};
    absl::Status created;
    {
      FsyncProbe probe(barriers[stage]);
      created = create_queued(session, stage + 1);
      ok &= expect(fsync_failures == 1, "the selected config or directory fsync failure must be exercised");
      ok &= expect(
          std::find(fsync_paths.begin(), fsync_paths.end(), left) == fsync_paths.end() &&
              std::find(fsync_paths.begin(), fsync_paths.end(), right) == fsync_paths.end() &&
              std::find(fsync_paths.begin(), fsync_paths.end(), sidecar) == fsync_paths.end(),
          "workspace durability must never fsync linked source recordings or sidecars");
    }
    ok &= expect(!created.ok(), "a failed workspace durability barrier must abort queued publication");
    const auto catalog = LoadStitchingExperimentStore(*store);
    ok &= expect(
        catalog.ok() && catalog->experiments.empty(),
        "a config, media-directory, candidate, or session sync failure must never advertise a queued row");
    ok &= expect(!fs::exists(candidate), "failed initial workspace creation must remove only its private candidate");
    ok &= expect(
        fs::is_regular_file(left) && fs::is_regular_file(right) && fs::is_regular_file(sidecar),
        "failed workspace cleanup must preserve linked inputs");
  }
  const fs::path session = store->directory / "sessions" / "successful-session";
  const fs::path candidate = session / "durable-game-stitch-exp-10";
  {
    FsyncProbe probe;
    ok &= expect(create_queued(session, 10).ok(), "a completely synced workspace must become a queued row");
    const std::vector<fs::path> required{
        candidate / "_hockeymon/config.yaml",
        candidate / "cam1" / "chapters",
        candidate / "cam1",
        candidate,
        session,
        session.parent_path(),
        store->directory};
    auto previous = fsync_paths.begin();
    for (const auto& path : required) {
      const auto found = std::find(previous, fsync_paths.end(), path);
      ok &= expect(
          found != fsync_paths.end(),
          "config and child-to-parent durability barriers must precede catalog publication");
      if (found == fsync_paths.end())
        break;
      previous = std::next(found);
    }
    ok &= expect(
        std::find_if(
            previous,
            fsync_paths.end(),
            [&](const fs::path& path) {
              return path.parent_path() == store->directory && path.filename().string().find(".write-") == 0;
            }) != fsync_paths.end(),
        "the catalog may be fsynced only after every workspace and session barrier");
  }
  const auto catalog = LoadStitchingExperimentStore(*store);
  ok &=
      expect(catalog.ok() && catalog->experiments.size() == 1, "reopening must retain exactly the durable queued row");
  ok &= input_inventory(candidate, {"cam1/chapters/left.mp4", "cam2/right.mp4", "cam1/chapters/left-calibration.yaml"});
  const auto outer_manifest = YAML::LoadFile((game / "_hockeymon/manifest.json").string());
  const auto nested_alias = (candidate / "cam1/chapters/left.mp4").lexically_relative(game).generic_string();
  bool found_alias = false;
  for (const auto& entry : outer_manifest["files"])
    if (entry["path"].as<std::string>() == nested_alias)
      found_alias = entry["kind"].as<std::string>() == "symlink" && !entry["size_bytes"];
  ok &= expect(found_alias, "outer game inventory must retain the nested candidate alias without following it");
  const auto duplicate = CreateStitchingExperimentWorkspace(game, session, settings, 10);
  ok &= expect(
      !duplicate.ok() && absl::IsAlreadyExists(duplicate.status()), "initial workspace creation must remain exclusive");
  return ok;
}

bool in_game_input_aliases(const fs::path& root) {
  using namespace hm::stitching;
  const fs::path game = root / "alias-game";
  const fs::path experiments = root / "alias-experiments";
  constexpr const char* kCamera =
      R"({"width":7680,"height":4320,"fx":4975.75,"fy":4983.25,"cx":3824.5,"cy":2173.5,"d":[0.217,0.103,0.205,0.112]})";
  if (!write(game / "recordings" / "left-source.mp4", "left recording") ||
      !write(game / "recordings" / "right-source.mp4", "right recording") ||
      !write(
          game / "profiles" / "calibration.json",
          std::string("{\"left_uniforms\":") + kCamera + ",\"right_uniforms\":" + kCamera + "}") ||
      !write(
          game / "_hockeymon/config.yaml",
          "game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\n"
          "  stitching:\n    frame_offsets: {left: 0, right: 0}\n"
          "stitching:\n  stitch_frame_time: '00:00:08'\n"))
    return false;
  fs::create_symlink("recordings/left-source.mp4", game / "left.mp4");
  fs::create_symlink("recordings/right-source.mp4", game / "right.mp4");
  fs::create_symlink("profiles/calibration.json", game / "left_calibration.json");
  const StitchingExperimentSettings settings{100, 2, "00:00:08", std::nullopt};
  const auto ordinary = CreateStitchingExperimentWorkspace(game, experiments, settings, 1);
  if (!expect(ordinary.ok(), "in-game media and calibration aliases must be supported"))
    return false;
  if (!input_inventory(ordinary->game_directory, {"left.mp4", "right.mp4", "left_calibration.json"}))
    return false;
  const auto original_lens = load_akaze_matching_calibration(game);
  const auto candidate_lens = load_akaze_matching_calibration(ordinary->game_directory);
  if (!expect(
          original_lens.ok() && candidate_lens.ok() && candidate_lens->left && candidate_lens->right &&
              original_lens->source_profile_fingerprint == candidate_lens->source_profile_fingerprint,
          "an aliased left_calibration.json must retain the same AKAZE lens model in the candidate") ||
      !expect(
          fs::is_symlink(ordinary->game_directory / "left.mp4") &&
              fs::read_symlink(ordinary->game_directory / "left.mp4") == fs::canonical(game / "left.mp4"),
          "a private media link must preserve its alias name and point directly at the original file"))
    return false;

  YAML::Node config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
  YAML::Node absolute_config = YAML::Clone(config);
  absolute_config["game"]["videos"]["left"][0] = (game / "left.mp4").string();
  absolute_config["game"]["videos"]["right"][0] = (game / "right.mp4").string();
  const fs::path game_alias = root / "alias-game-directory";
  fs::create_directory_symlink(game, game_alias);
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(absolute_config)))
    return false;
  const auto directory_alias = CreateStitchingExperimentWorkspace(game_alias, experiments, settings, 1);
  if (!expect(
          directory_alias.ok() && fs::is_symlink(directory_alias->game_directory / "left.mp4"),
          "physical absolute input names must remain usable when the selected game directory is an alias"))
    return false;
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto context = player_frame_source_context(config, 8 * kPlayerFrameSecond);
  if (!context.ok())
    return false;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 2;
  plan.context = {
      {"source_context", *context},
      {"baseline_generation", "fixture"},
      {"output_generation", "fixture"},
      {"detector_identity", "fixture"},
      {"rink_mask_sha256", "fixture"},
      {"rink_mask_revision", "fixture"},
      {"fieldmask_settings", "fixture"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", "8000000000"}};
  for (const char* filename : {"left.mp4", "right.mp4"}) {
    const auto source = BindPlayerFrameSource(game / filename);
    if (!source.ok())
      return false;
    plan.sources.push_back(*source);
  }
  for (uint64_t index = 0; index < 2; ++index) {
    PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = index * kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      frame.pair.cameras[camera] = {plan.sources[camera].path, (8 + index) * kPlayerFrameSecond};
    frame.coverage = {5};
    frame.eligible_people = 1;
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return false;
  plan.fingerprint = *fingerprint;
  const fs::path png = game / "input.png";
  if (!cv::imwrite(png.string(), cv::Mat(8, 8, CV_8UC3, cv::Scalar(1, 2, 3))) ||
      !PublishPlayerFrameInputs(game, plan, {{{png, png}}, {{png, png}}}).ok())
    return false;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto selected = CreateStitchingExperimentWorkspace(game, experiments, settings, 2);
  if (!expect(selected.ok(), "workspace localization must not change a frozen alias playlist"))
    return false;
  const auto copied_inputs = LoadPlayerFrameInputs(selected->game_directory, plan);
  const auto promoted = BuildStitchingExperimentSelectionConfig(
      selected->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  if (!expect(
          copied_inputs.ok() && copied_inputs->has_value() && promoted.ok() &&
              validate_player_frame_selection_sources(YAML::Load(*promoted)).ok(),
          "alias-bound selected inputs must copy and promote without changing their frozen context"))
    return false;
  // The map renderer is no experiment setting. A candidate copies the game's saved renderer with
  // the rest of its configuration, and promotion leaves the game's own choice alone, also when
  // the game changed it after the candidate was made.
  config["stitching"]["canvas_renderer"] = "hugin";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto rendered = CreateStitchingExperimentWorkspace(game, experiments, settings, 9);
  if (!expect(
          rendered.ok() &&
              YAML::LoadFile(
                  (rendered->game_directory / "_hockeymon/config.yaml").string())["stitching"]["canvas_renderer"]
                      .as<std::string>("") == "hugin",
          "a candidate must solve with the game's saved map renderer"))
    return false;
  config["stitching"]["canvas_renderer"] = "native";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto kept = BuildStitchingExperimentSelectionConfig(
      rendered->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  if (!expect(
          kept.ok() && YAML::Load(*kept)["stitching"]["canvas_renderer"].as<std::string>("") == "native",
          "promotion must leave the game's own map renderer as it is"))
    return false;
  config["stitching"].remove("canvas_renderer");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto clone = CreateStitchingExperimentEditableCopy(*selected, experiments, 3);
  if (!expect(
          clone.ok() && fs::is_symlink(clone->game_directory / "left_calibration.json"),
          "editable copies must keep the localized sidecar alias"))
    return false;
  // The selection names its recordings by the path they had when it was made.
  const fs::path renamed_game = root / "alias-game-renamed";
  fs::rename(game, renamed_game);
  const auto stale = CreateStitchingExperimentWorkspace(renamed_game, experiments, settings, 7);
  const auto reselected = CreateStitchingExperimentWorkspace(renamed_game, experiments, {100, 3, "00:00:08"}, 8);
  fs::rename(renamed_game, game);
  if (!expect(
          !stale.ok() &&
              stale.status().message().find("a candidate with a different frame count does not use it") !=
                  std::string::npos,
          "a selection saved before the game was renamed must say what still works") ||
      !expect(
          reselected.ok() &&
              !YAML::LoadFile((reselected->game_directory / "_hockeymon/config.yaml")
                                  .string())["stitching"]["calibration_frame_selection"]
                   .IsDefined(),
          "another frame count must queue a candidate without the stale selection"))
    return false;
  if (!input_inventory(clone->game_directory, {"left.mp4", "right.mp4", "left_calibration.json"}))
    return false;

  fs::remove(game / "left_calibration.json");
  fs::create_symlink("_hockeymon/config.yaml", game / "left_calibration.json");
  const auto reserved_sidecar = CreateStitchingExperimentWorkspace(game, experiments, settings, 4);
  if (!expect(
          !reserved_sidecar.ok() && absl::IsInvalidArgument(reserved_sidecar.status()),
          "preserving sidecar aliases must not permit targets with reserved names"))
    return false;
  fs::remove(game / "left_calibration.json");
  fs::create_symlink("profiles/calibration.json", game / "left_calibration.json");
  fs::remove(game / "left.mp4");
  fs::create_symlink("_hockeymon/config.yaml", game / "left.mp4");
  const auto nonvideo = CreateStitchingExperimentWorkspace(game, experiments, settings, 5);
  if (!expect(
          !nonvideo.ok() && absl::IsInvalidArgument(nonvideo.status()),
          "preserving media aliases must not permit targets with non-video names"))
    return false;
  fs::remove(game / "left.mp4");
  fs::create_symlink("recordings/left-source.mp4", game / "left.mp4");
  config["game"]["videos"]["left"][0] = "recordings/../left.mp4";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto traversal = CreateStitchingExperimentWorkspace(game, experiments, settings, 6);
  return expect(
      !traversal.ok() && absl::IsInvalidArgument(traversal.status()),
      "input localization must reject traversal rather than change its meaning across directory links");
}

bool ordinary_frame_inspection(const StitchingExperimentWorkspace& workspace) {
  const fs::path config_path = workspace.game_directory / "_hockeymon/config.yaml";
  const YAML::Node original = YAML::LoadFile(config_path.string());
  const fs::path manifest_path =
      workspace.game_directory / "_hockeymon/calibration-frame-inspection" / workspace.invalidation_id / "frames.yaml";
  YAML::Node manifest;
  manifest["version"] = 1;
  manifest["invalidation_id"] = workspace.invalidation_id;
  manifest["expected_pair_count"] = workspace.settings.frame_count;
  for (int index = 0; index < workspace.settings.frame_count; ++index) {
    YAML::Node pair;
    pair["index"] = index;
    pair["left"]["path"] = "left.mp4";
    pair["left"]["source_seconds"] = 62.5 + index;
    pair["right"]["path"] = "";
    pair["right"]["source_seconds"] = 0;
    manifest["pairs"].push_back(pair);
    if (index == 1) {
      if (!write(manifest_path, YAML::Dump(manifest)))
        return false;
      const auto partial = InspectStitchingExperimentFrames(workspace);
      if (!expect(
              partial.ok() && !partial->player_selected && partial->frames.size() == 2 &&
                  partial->source_validation.find("Partial capture") != std::string::npos &&
                  partial->frames.front().camera_paths[1].empty() && partial->frames.front().coverage.empty() &&
                  partial->frames[1].match_images[1] == manifest_path.parent_path() / "matches_1.jpg",
              "ordinary inspection must identify partial captures and never invent player scores or source identity"))
        return false;
      YAML::Node complete = YAML::Clone(original);
      complete["hstream_ui"]["stitching_calibration"]["status"] = "complete";
      if (!write(config_path, YAML::Dump(complete)) ||
          !expect(
              !InspectStitchingExperimentFrames(workspace).ok(),
              "a complete candidate must not present an incomplete inspection manifest"))
        return false;
    }
  }
  if (!write(manifest_path, YAML::Dump(manifest)))
    return false;
  const auto complete = InspectStitchingExperimentFrames(workspace);
  if (!expect(
          complete.ok() && !complete->player_selected && complete->frames.size() == 4 &&
              complete->frames[1].source_seconds[0] == 63.5 &&
              complete->frames[1].thumbnails[0] == manifest_path.parent_path() / "left_1.jpg",
          "ordinary inspection must read the highlighted candidate's captured source time and private stills"))
    return false;
  manifest["invalidation_id"] = "another-owner";
  if (!write(manifest_path, YAML::Dump(manifest)) ||
      !expect(!InspectStitchingExperimentFrames(workspace).ok(), "inspection must reject a stale capture owner"))
    return false;
  return write(config_path, YAML::Dump(original));
}

bool inherited_camera_handoff(const fs::path& root, bool saved_offsets = false) {
  using namespace hm::stitching;
  const fs::path game = root / "inherited-camera-game";
  YAML::Node original;
  if (saved_offsets) {
    original["game"]["stitching"]["frame_offsets"]["left"] = 0;
    original["game"]["stitching"]["frame_offsets"]["right"] = 70.330809;
  }
  for (const auto& section : {std::make_pair("game", "videos"), std::make_pair("hstream_ui", "video_roles")}) {
    original[section.first][section.second]["left"].push_back((game / "cam1" / "left.mp4").string());
    original[section.first][section.second]["right"].push_back((game / "cam2" / "right.mp4").string());
  }
  if (!write(game / "cam1" / "left.mp4", "left") || !write(game / "cam2" / "right.mp4", "right") ||
      !write(game / "_hockeymon/config.yaml", YAML::Dump(original)))
    return false;
  const StitchingExperimentSettings settings{900, 2, "00:00:08", std::nullopt, "2k"};
  const auto baseline = CreateStitchingExperimentWorkspace(game, root / "inherited-camera", settings, 1);
  StitchingExperimentSettings varied = settings;
  varied.control_points = 1200;
  varied.control_point_matcher = "akaze-hamming";
  varied.control_point_filtering = ControlPointFiltering{false, false};
  varied.control_point_resolution = "native";
  varied.rink_rotation_degrees = std::array<double, 3>{0, 1, 2};
  const auto candidate = CreateStitchingExperimentWorkspace(game, root / "inherited-camera", varied, 2);
  if (!baseline.ok() || !candidate.ok())
    return false;
  const fs::path directory = baseline->game_directory;
  if (saved_offsets) {
    if (!write(directory / "_hockeymon/seam_file.png", "stale solve") ||
        !clean_stitching_artifacts_from_control_points(directory.string(), baseline->invalidation_id).ok())
      return false;
    const auto cleaned = YAML::LoadFile((directory / "_hockeymon/config.yaml").string());
    if (!expect(
            !fs::exists(directory / "_hockeymon/seam_file.png") &&
                cleaned["game"]["stitching"]["frame_offsets"]["right"].as<double>() == 70.330809,
            "feature cleanup must remove stale solve artifacts while preserving synchronization"))
      return false;
  }
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    if (!write(directory / "_hockeymon" / name, "fixture"))
      return false;
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    if (!cv::imwrite((directory / "_hockeymon" / name).string(), cv::Mat(8, 8, CV_16UC1, cv::Scalar(1))))
      return false;
  for (const char* name : {"mapping_0000.tif", "mapping_0001.tif"}) {
    TIFF* tiff = TIFFOpen((directory / "_hockeymon" / name).c_str(), "r+");
    if (!tiff)
      return false;
    TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_XPOSITION, 0.0f);
    TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
    const bool written = TIFFRewriteDirectory(tiff);
    TIFFClose(tiff);
    if (!written)
      return false;
  }
  const cv::Mat mask(8, 8, CV_8UC1, cv::Scalar(255));
  if (!cv::imwrite((directory / "_hockeymon/seam_file.png").string(), mask) ||
      !cv::imwrite((directory / "_hockeymon/rink_mask_0.png").string(), mask))
    return false;
  std::string generation;
  {
    auto lock = HuginProject::RecoverAndLock(directory);
    if (!lock.ok())
      return false;
    auto identity = HuginProject::GenerationId(directory, **lock);
    if (!identity.ok())
      return false;
    generation = *identity;
  }
  const auto output_generation = stitched_output_generation_id(generation, 0);
  const auto mask_fingerprint = PlayerFrameMaskFingerprint(mask);
  if (!output_generation.ok() || !mask_fingerprint.ok())
    return false;
  YAML::Node resolved = YAML::LoadFile((directory / "_hockeymon/config.yaml").string());
  // Mimic the baseline runner materializing a user-level camera/FOV override;
  // the sibling candidate still has only the original game's explicit values.
  StitchCameraSelection camera{"custom-user-camera", 112.5, 88.0};
  camera.input_lens.projection = "full-frame-fisheye";
  camera.input_lens.optimization = "fixed";
  camera.input_lens.distortion[1] = 0.0208293582808693;
  write_stitch_camera_selection(resolved, camera);
  // The CLI removes this key when 00:00:08 equals the inherited user setting.
  // Its absence must not conflict with the candidate's explicit reference time.
  resolved["stitching"].remove("stitch_frame_time");
  resolved["game"]["stitching"]["frame_offsets"]["left"] = 0;
  resolved["game"]["stitching"]["frame_offsets"]["right"] = saved_offsets ? 70.330809 : 1;
  resolved["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  // The fixture mask above carries no sampled-frame provenance, so this
  // baseline is an automatic one rather than the configured ice-mask frame.
  resolved["stitching"]["rink_mask_frame_time"] = "auto";
  resolved["rink"]["stitched_output_generation"] = *output_generation;
  if (!write(directory / "_hockeymon/config.yaml", YAML::Dump(resolved)))
    return false;
  const auto context = player_frame_source_context(resolved, 8 * kPlayerFrameSecond);
  if (!context.ok())
    return false;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 2;
  plan.context = {
      {"source_context", *context},
      {"baseline_generation", generation},
      {"output_generation", *output_generation},
      {"detector_identity", "fixture"},
      {"rink_mask_sha256", *mask_fingerprint},
      {"rink_mask_revision", "fixture"},
      {"fieldmask_settings", "fixture"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", "8000000000"}};
  for (const fs::path& path : {game / "cam1" / "left.mp4", game / "cam2" / "right.mp4"}) {
    const auto source = BindPlayerFrameSource(path);
    if (!source.ok())
      return false;
    plan.sources.push_back(*source);
  }
  for (uint64_t index = 0; index < 2; ++index) {
    PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = index * kPlayerFrameSecond;
    for (size_t camera_index = 0; camera_index < 2; ++camera_index)
      frame.pair.cameras[camera_index] = {plan.sources[camera_index].path, (8 + index) * kPlayerFrameSecond};
    frame.coverage = {5};
    frame.eligible_people = 1;
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return false;
  plan.fingerprint = *fingerprint;
  PlayerFrameSelectionReport report;
  report.observation_count = 2;
  report.observed_size_band_counts = {2, 0, 0};
  report.plan = plan;
  const fs::path report_path = root / "inherited-camera-report.yaml";
  if (!write(report_path, YAML::Dump(PlayerFrameSelectionReportYaml(report))))
    return false;
  // A real recording can already have retained player frames. A new scan must
  // replace their selection without inheriting their materialization marker.
  auto previous_plan = plan;
  previous_plan.selected.front().pair.cameras.front().source_pts_ns += kPlayerFrameSecond;
  const auto previous_fingerprint = PlayerFrameSelectionFingerprint(previous_plan);
  if (!previous_fingerprint.ok())
    return false;
  previous_plan.fingerprint = *previous_fingerprint;
  const fs::path previous_image = root / "previous-selected-frame.png";
  if (!cv::imwrite(previous_image.string(), cv::Mat(8, 8, CV_8UC3, cv::Scalar(1, 2, 3))))
    return false;
  const std::vector<std::array<fs::path, 2>> previous_images{
      {previous_image, previous_image}, {previous_image, previous_image}};
  for (const auto& workspace : {*baseline, *candidate}) {
    if (!PublishPlayerFrameInputs(workspace.game_directory, previous_plan, previous_images).ok())
      return false;
    auto prior = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
    prior["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(previous_plan);
    prior["stitching"]["calibration_frame_inputs_fingerprint"] = previous_plan.fingerprint;
    if (!write(workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(prior)))
      return false;
  }
  const auto prepared = PreparePlayerSelectedStitchingExperiment(*baseline, *candidate, report_path);
  if (!prepared.ok()) {
    std::cerr << prepared.status() << '\n';
    return false;
  }
  const YAML::Node frozen = YAML::LoadFile((candidate->game_directory / "_hockeymon/config.yaml").string());
  const auto selected_fingerprint = ReusableStitchingExperimentSelectionFingerprint(candidate->game_directory, varied);
  const auto retained_inputs = LoadPlayerFrameInputs(candidate->game_directory, previous_plan);
  const auto fresh_inputs = LoadPlayerFrameInputs(candidate->game_directory, plan);
  if (!expect(
          !frozen["stitching"]["calibration_frame_inputs_fingerprint"].IsDefined() && selected_fingerprint.ok() &&
              *selected_fingerprint == plan.fingerprint && retained_inputs.ok() && retained_inputs->has_value() &&
              fresh_inputs.ok() && !fresh_inputs->has_value(),
          "a fresh scan must retain old cache files without claiming they materialize its new selection"))
    return false;
  const auto frozen_camera = read_stitch_camera_selection(frozen);
  if (!prepared->available || !frozen_camera.ok() || *frozen_camera != camera ||
      frozen["stitching"]["stitch_frame_time"].IsDefined() ||
      frozen["stitching"]["control_point_resolution"].as<std::string>() != "native" ||
      !validate_player_frame_selection_sources(frozen).ok())
    return false;

  varied.control_points = 1500;
  varied.control_point_filtering = ControlPointFiltering{false, true};
  varied.control_point_resolution = "1k";
  varied.stitch_frame_time = "00:00:08.000";
  varied.rink_rotation_degrees = std::array<double, 3>{0, -2, 3};
  const auto reused = CreateStitchingExperimentWorkspace(game, root / "inherited-camera", varied, 3);
  if (!reused.ok() ||
      !expect(
          ReuseStitchingExperimentPlayerSelection(*candidate, *reused).ok(),
          "a frozen selection must be reusable before its owner's solve completes"))
    return false;
  const YAML::Node reused_config = YAML::LoadFile((reused->game_directory / "_hockeymon/config.yaml").string());
  if (!expect(
          reused_config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>() ==
                  plan.fingerprint &&
              !reused_config["stitching"]["stitch_frame_time"].IsDefined() &&
              reused_config["hstream_ui"]["stitching_calibration"]["control_points"].as<int>() == 1500 &&
              reused_config["stitching"]["control_point_matcher"].as<std::string>() == "akaze-hamming" &&
              read_control_point_filtering(reused_config).value() == *varied.control_point_filtering &&
              reused_config["stitching"]["control_point_resolution"].as<std::string>() == "1k" &&
              reused_config["stitching"]["projection_framing"]["rotation_degrees"][1].as<double>() == -2,
          "reuse must preserve exact frames and reference spelling while changing only solve settings"))
    return false;
  // A later batch can import an adopted sibling solve as its frame owner.
  // It makes a private snapshot of that result and one of its queued variant.
  const auto adopted = SnapshotStitchingExperimentWorkspace(*reused, root / "previous-workflow/result");
  if (!adopted.ok() || !PublishPlayerFrameInputs(adopted->game_directory, plan, previous_images).ok())
    return false;
  const fs::path adopted_path = adopted->game_directory / "_hockeymon/config.yaml";
  auto adopted_config = YAML::LoadFile(adopted_path.string());
  adopted_config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  adopted_config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  const std::string adopted_bytes = YAML::Dump(adopted_config);
  if (!write(adopted_path, adopted_bytes))
    return false;
  const auto imported = SnapshotStitchingExperimentWorkspace(*adopted, root / "next-workflow/retained");
  varied.control_points = 600;
  varied.control_point_filtering = ControlPointFiltering{true, false};
  const auto variant = CreateStitchingExperimentWorkspace(game, root / "next-session", varied, 1);
  if (!imported.ok() || !variant.ok())
    return false;
  const auto working = SnapshotStitchingExperimentWorkspace(*variant, root / "next-workflow/variant");
  if (!working.ok() ||
      !expect(
          ReuseStitchingExperimentPlayerSelection(*imported, *working).ok(),
          "a later workflow must reuse an adopted sibling's materialized frame set"))
    return false;
  const auto working_config = YAML::LoadFile((working->game_directory / "_hockeymon/config.yaml").string());
  const auto original_inputs = LoadPlayerFrameInputs(adopted->game_directory, plan);
  const auto working_inputs = LoadPlayerFrameInputs(working->game_directory, plan);
  if (!expect(
          original_inputs.ok() && original_inputs->has_value() && working_inputs.ok() && working_inputs->has_value() &&
              (**original_inputs).image_digests == (**working_inputs).image_digests &&
              working_config["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>() ==
                  plan.fingerprint &&
              working_config["hstream_ui"]["stitching_calibration"]["control_points"].as<int>() == 600 &&
              read_control_point_filtering(working_config).value() == *varied.control_point_filtering &&
              YAML::Dump(YAML::LoadFile(adopted_path.string())) == adopted_bytes,
          "AKAZE variants must keep independent solve settings and identical retained PNGs across workflows"))
    return false;

  YAML::Node conflicting = YAML::Clone(reused_config);
  conflicting["game"]["stitching"]["frame_offsets"]["left"] = 3;
  if (!write(reused->game_directory / "_hockeymon/config.yaml", YAML::Dump(conflicting)) ||
      !expect(
          !ReuseStitchingExperimentPlayerSelection(*candidate, *reused).ok(),
          "reuse must reject changed synchronization instead of replacing it"))
    return false;
  conflicting = YAML::Clone(reused_config);
  conflicting["game"]["videos"]["left"][0] = "cam2/right.mp4";
  if (!write(reused->game_directory / "_hockeymon/config.yaml", YAML::Dump(conflicting)) ||
      !expect(
          !ReuseStitchingExperimentPlayerSelection(*candidate, *reused).ok(),
          "reuse must reject changed source roles instead of replacing them"))
    return false;
  if (!write(reused->game_directory / "_hockeymon/config.yaml", YAML::Dump(reused_config)))
    return false;

  const auto promote = [&] {
    return BuildStitchingExperimentSelectionConfig(
        candidate->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  };
  const auto validates_after_promotion = [&](const absl::StatusOr<std::string>& promoted) {
    if (!promoted.ok()) {
      std::cerr << promoted.status() << '\n';
      return false;
    }
    const YAML::Node config = YAML::Load(*promoted);
    for (const auto& section : {std::make_pair("game", "videos"), std::make_pair("hstream_ui", "video_roles")}) {
      if (config[section.first][section.second]["left"][0].as<std::string>() != "cam1/left.mp4" ||
          config[section.first][section.second]["right"][0].as<std::string>() != "cam2/right.mp4")
        return false;
    }
    return config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>() == plan.fingerprint &&
        validate_player_frame_selection_sources(config).ok();
  };
  if (!expect(validates_after_promotion(promote()), "absolute roles must replay the same frozen plan after promotion"))
    return false;
  const auto promoted = promote();
  if (!promoted.ok() || !write(game / "_hockeymon/config.yaml", *promoted))
    return false;
  YAML::Node old_baseline = YAML::LoadFile((candidate->game_directory / "_hockeymon/config.yaml").string());
  old_baseline["stitching"].remove("calibration_frame_selection");
  old_baseline["stitching"].remove("calibration_frame_inputs_fingerprint");
  if (!write(candidate->game_directory / "old-baseline.yaml", YAML::Dump(old_baseline)))
    return false;
  const auto replaced_selection = BuildStitchingExperimentSelectionConfig(
      candidate->game_directory / "old-baseline.yaml", game / "_hockeymon/config.yaml");
  if (!expect(
          !replaced_selection.ok() && absl::IsFailedPrecondition(replaced_selection.status()),
          "a same-count ordinary historical baseline must not silently replace Main's selected player frames"))
    return false;
  old_baseline["stitching"]["calibration_frame_count"] = plan.selected.size() + 1;
  old_baseline["hstream_ui"]["stitching_calibration"]["frame_count"] = plan.selected.size() + 1;
  if (!write(candidate->game_directory / "old-baseline.yaml", YAML::Dump(old_baseline)) ||
      !expect(
          BuildStitchingExperimentSelectionConfig(
              candidate->game_directory / "old-baseline.yaml", game / "_hockeymon/config.yaml")
              .ok(),
          "selecting an explicitly different frame count may replace the old selection"))
    return false;
  YAML::Node pending_view = YAML::Load(*promoted);
  pending_view["hstream_ui"]["stitching_calibration"]["reframe"]["source_generation"] = "old-source";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(pending_view)))
    return false;
  const auto over_pending_view = promote();
  if (!expect(
          over_pending_view.ok() &&
              !YAML::Load(*over_pending_view)["hstream_ui"]["stitching_calibration"]["reframe"].IsDefined(),
          "promoting a complete candidate must replace Main's pending view request"))
    return false;
  const auto fresh_candidate = CreateStitchingExperimentWorkspace(game, root / "pending-view-candidate", varied, 1);
  if (!expect(
          fresh_candidate.ok() &&
              !YAML::LoadFile((fresh_candidate->game_directory / "_hockeymon/config.yaml")
                                  .string())["hstream_ui"]["stitching_calibration"]["reframe"]
                   .IsDefined(),
          "new candidates must not inherit a reframe request bound to Main"))
    return false;
  if (!write(game / "_hockeymon/config.yaml", *promoted))
    return false;
  const auto retained = CreateStitchingExperimentWorkspace(game, root / "inherited-camera", varied, 4);
  if (!expect(retained.ok(), "a promoted plan must be retained by later experiment candidates"))
    return false;
  const auto retained_fingerprint = ReusableStitchingExperimentSelectionFingerprint(retained->game_directory, varied);
  if (!expect(
          retained_fingerprint.ok() && *retained_fingerprint == plan.fingerprint,
          "new candidates must retain the promoted fingerprint"))
    return false;
  StitchingExperimentSettings changed_reference = varied;
  changed_reference.stitch_frame_time = "00:00:09";
  if (!expect(
          !CreateStitchingExperimentWorkspace(game, root / "inherited-camera", changed_reference, 5).ok(),
          "same-count candidates must reject a reference conflict"))
    return false;
  StitchingExperimentSettings changed_count = changed_reference;
  changed_count.frame_count = 3;
  const auto replacement = CreateStitchingExperimentWorkspace(game, root / "inherited-camera", changed_count, 6);
  if (!expect(replacement.ok(), "an explicit different count may start a fresh selection"))
    return false;
  const auto replacement_fingerprint =
      ReusableStitchingExperimentSelectionFingerprint(replacement->game_directory, changed_count);
  if (!expect(
          replacement_fingerprint.ok() && replacement_fingerprint->empty(),
          "only an explicit different count clears the inherited plan"))
    return false;
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(original)))
    return false;

  std::error_code error;
  fs::create_symlink(game / "cam1" / "left.mp4", game / "left-alias.mp4", error);
  if (error)
    return false;
  YAML::Node alias = YAML::Clone(original);
  alias["game"]["videos"]["left"][0] = "left-alias.mp4";
  alias["hstream_ui"]["video_roles"]["left"][0] = (game / "left-alias.mp4").string();
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(alias)) ||
      !expect(validates_after_promotion(promote()), "equivalent camera aliases must preserve the frozen plan"))
    return false;

  YAML::Node changed = YAML::Clone(original);
  changed["hstream_ui"]["video_roles"]["left"][0] = (game / "cam2" / "right.mp4").string();
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(changed)))
    return false;
  const auto rejected = promote();
  if (!expect(
          !rejected.ok() && absl::IsAborted(rejected.status()),
          "promotion must not rewrite a different camera input") ||
      !expect(
          rejected.status().message().rfind(kStitchingExperimentBelongsElsewhere, 0) == 0 &&
              rejected.status().message().find("camera input differs") != std::string::npos,
          "other recordings must be refused in the one sentence, with what differs after it"))
    return false;

  YAML::Node ordinary = YAML::Clone(frozen);
  ordinary["stitching"].remove("calibration_frame_selection");
  if (!write(candidate->game_directory / "ordinary.yaml", YAML::Dump(ordinary)))
    return false;
  const auto ordinary_promotion = BuildStitchingExperimentSelectionConfig(
      candidate->game_directory / "ordinary.yaml", game / "_hockeymon/config.yaml");
  if (!expect(
          ordinary_promotion.ok() &&
              YAML::Dump(YAML::Load(*ordinary_promotion)["hstream_ui"]["video_roles"]) ==
                  YAML::Dump(changed["hstream_ui"]["video_roles"]),
          "ordinary promotion must preserve the destination's camera roles"))
    return false;

  // Reversing both cameras can swap the inferred rink sides. The candidate's
  // resolved playlists and frame offsets must travel together on promotion.
  auto reversed_parent = YAML::Clone(original);
  auto parent_videos = reversed_parent["game"]["videos"];
  const auto left_playlist = YAML::Clone(parent_videos["left"]);
  parent_videos["left"] = YAML::Clone(parent_videos["right"]);
  parent_videos["right"] = left_playlist;
  reversed_parent["hstream_ui"].remove("video_roles");
  auto reoriented = YAML::Clone(ordinary);
  // This hand-written candidate stands for the ones solved under each game state it is selected into
  // below. It carries no record of the calibration inputs it was made under, as a candidate made by an
  // earlier build: the record of the fixture game it was copied from would refuse it in those games.
  reoriented["hstream_ui"].remove("saved_calibration_inputs");
  StitchInputCameras input_cameras{{"cam1/left.mp4", {108, 70, {}}}, {"cam2/right.mp4", {108, 70, {}}}};
  for (auto& [name, camera] : input_cameras)
    camera.flip.horizontal = true;
  reoriented["stitching"]["input_cameras"] = WriteStitchInputCameras(input_cameras);
  const auto reoriented_path = candidate->game_directory / "reoriented.yaml";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(reversed_parent)) ||
      !write(reoriented_path, YAML::Dump(reoriented)))
    return false;
  const auto swapped = BuildStitchingExperimentSelectionConfig(reoriented_path, game / "_hockeymon/config.yaml");
  if (!expect(
          swapped.ok() &&
              YAML::Dump(YAML::Load(*swapped)["game"]["videos"]) == YAML::Dump(reoriented["game"]["videos"]),
          "promoting new Auto camera assignments must adopt the candidate's ordered playlists"))
    return false;
  // Save Preset has already persisted the new axes. The input-stage marker
  // still distinguishes the previous solve's generated roles from user roles.
  auto saved_flips = YAML::Clone(reversed_parent);
  saved_flips["stitching"]["input_cameras"] = YAML::Clone(reoriented["stitching"]["input_cameras"]);
  saved_flips["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(saved_flips)))
    return false;
  const auto after_save = CreateStitchingExperimentWorkspace(game, root / "saved-flips", varied, 1);
  if (!expect(after_save.ok(), "a saved flip must allow a new experiment solve"))
    return false;
  const auto pending = YAML::LoadFile((after_save->game_directory / "_hockeymon/config.yaml").string());
  const auto pending_roles = pending["hstream_ui"]["video_roles"];
  if (!expect(
          (!pending_roles || (!pending_roles["left"] && !pending_roles["right"])) &&
              pending["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "input",
          "queued experiments must redetect Auto roles after saving a camera flip"))
    return false;
  const auto promote_saved = [&] {
    return BuildStitchingExperimentSelectionConfig(reoriented_path, game / "_hockeymon/config.yaml");
  };
  const auto saved_promotion = promote_saved();
  if (!expect(
          saved_promotion.ok() &&
              YAML::Dump(YAML::Load(*saved_promotion)["game"]["videos"]) == YAML::Dump(reoriented["game"]["videos"]),
          "saved flip flags must still adopt the newly solved Auto roles"))
    return false;
  saved_flips["game"].remove("videos");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(saved_flips)) ||
      !expect(promote_saved().ok(), "unresolved Auto roles must match both current camera groups"))
    return false;
  // Named root discovery writes absolute candidate-local paths for both roles.
  const auto named_game = root / "named-game";
  const auto named_candidate = root / "named-candidate";
  const auto named_config = named_game / "_hockeymon/config.yaml";
  const auto named_candidate_config = named_candidate / "_hockeymon/config.yaml";
  auto absolute_candidate = YAML::Clone(reoriented);
  YAML::Node named_parent = YAML::Clone(saved_flips);
  named_parent["stitching"].remove("input_cameras");
  auto named_flips = YAML::Node(YAML::NodeType::Map);
  for (const char* role : {"left", "right"}) {
    const auto filename = std::string(role) + ".mp4";
    if (!write(named_game / filename, role))
      return false;
    fs::create_directories(named_candidate);
    fs::create_symlink(named_game / filename, named_candidate / filename);
    absolute_candidate["game"]["videos"][role][0] = (named_candidate / filename).string();
    named_flips[filename] = YAML::Clone(reoriented["stitching"]["input_cameras"][
        std::string(role) == "left" ? "cam1/left.mp4" : "cam2/right.mp4"]);
  }
  absolute_candidate["stitching"]["input_cameras"] = named_flips;
  if (!write(named_config, YAML::Dump(named_parent)) ||
      !write(named_candidate_config, YAML::Dump(absolute_candidate)))
    return false;
  const auto named = BuildStitchingExperimentSelectionConfig(named_candidate_config, named_config);
  if (!expect(
          named.ok() && YAML::Load(*named)["game"]["videos"]["left"][0].as<std::string>() == "left.mp4" &&
              YAML::Load(*named)["game"]["videos"]["right"][0].as<std::string>() == "right.mp4",
          "named root camera chapters must be promoted as game-relative paths"))
    return false;
  absolute_candidate["game"]["videos"]["left"][0] = (root / "another-game" / "left.mp4").string();
  if (!write(named_candidate_config, YAML::Dump(absolute_candidate)) ||
      !expect(
          !BuildStitchingExperimentSelectionConfig(named_candidate_config, named_config).ok(),
          "absolute chapters outside the candidate cannot become game inputs"))
    return false;
  saved_flips["hstream_ui"]["video_roles"]["center"].push_back("panorama.mp4");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(saved_flips)) ||
      !expect(!promote_saved().ok(), "a Center recording cannot adopt historical camera assignments"))
    return false;
  saved_flips["hstream_ui"].remove("video_roles");
  fs::rename(game / "cam2" / "right.mp4", game / "cam2" / "replacement.mp4");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(saved_flips)) ||
      !expect(!promote_saved().ok(), "replaced Auto recordings cannot adopt historical camera assignments"))
    return false;
  fs::rename(game / "cam2" / "replacement.mp4", game / "cam2" / "right.mp4");
  reversed_parent["hstream_ui"]["video_roles"] = YAML::Clone(parent_videos);
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(reversed_parent)) ||
      !expect(
          !BuildStitchingExperimentSelectionConfig(reoriented_path, game / "_hockeymon/config.yaml").ok(),
          "a promoted camera flip cannot reverse the operator's explicit roles"))
    return false;

  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(original)) || !fs::remove(game / "cam1" / "left.mp4") ||
      !fs::remove(game / "cam2" / "right.mp4"))
    return false;
  if (!expect(promote().ok(), "identical destination paths must not require available media for artifact promotion"))
    return false;
  return expect(
      BuildStitchingExperimentSelectionConfig(
          candidate->game_directory / "ordinary.yaml", game / "_hockeymon/config.yaml")
          .ok(),
      "ordinary artifact promotion must not require available media");
}

// Use selected takes a candidate made under the calibration settings the game's operator last saved, and
// no other: selection writes the candidate's own frame policy over those settings.
bool selection_after_saved_changes(const fs::path& root) {
  using namespace hm::stitching;
  const fs::path game = root / "late-game";
  const fs::path experiments = root / "late-experiments";
  const fs::path config_path = game / "_hockeymon/config.yaml";
  const std::string saved =
      "game:\n"
      "  videos:\n"
      "    left: [left.mp4]\n"
      "    right: [right.mp4]\n"
      "stitching:\n"
      "  mapping_backend: nona\n"
      "  projection: general-panini\n"
      "  calibration_frame_count: 2\n"
      "  sync_method: audio\n"
      "  canvas_renderer: native\n"
      "hstream_ui:\n"
      "  stitching_calibration: {control_points: 100}\n";
  if (!write(game / "left.mp4", "left") || !write(game / "right.mp4", "right") || !write(config_path, saved))
    return false;
  const auto select = [&](const fs::path& candidate_config) {
    return BuildStitchingExperimentSelectionConfig(candidate_config, config_path);
  };
  const auto candidate_config = [](const StitchingExperimentWorkspace& candidate) {
    return candidate.game_directory / "_hockeymon/config.yaml";
  };
  // Refused in the one sentence, and by nothing else.
  const auto refused = [](const absl::StatusOr<std::string>& selected) {
    return !selected.ok() && absl::IsFailedPrecondition(selected.status()) &&
        selected.status().message() == kStitchingExperimentBelongsElsewhere;
  };
  // What the desktop's save writes beside a changed calibration input: the calibration owes a Play.
  const auto owed = [](YAML::Node config) {
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "pending";
    calibration["rink_mask_status"] = "pending";
    calibration["stale_from"] = "input";
    calibration["artifacts_invalidated"] = false;
    calibration["invalidation_id"] = "a-saved-change";
    return config;
  };
  const auto completed = [](YAML::Node config) {
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "complete";
    calibration.remove("stale_from");
    calibration.remove("artifacts_invalidated");
    return config;
  };

  // A game that keeps no record yet, as one saved by an earlier build: the candidate records its inputs
  // as they are, and they are compared while a calibration is owed for them.
  const auto first = CreateStitchingExperimentWorkspace(game, experiments, {100, 2, "00:00:00", std::nullopt}, 1);
  if (!expect(first.ok(), "a candidate of the fixture game must be made"))
    return false;
  const YAML::Node frozen = YAML::LoadFile(candidate_config(*first).string());
  if (!expect(
          RecordedStitchingCalibrationInputs(frozen).IsDefined() &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(frozen), SavedStitchingCalibrationInputs(YAML::Load(saved))),
          "a candidate made from a game without the record must carry the game's inputs as they were") ||
      !expect(select(candidate_config(*first)).ok(), "a candidate of the unchanged game must be selected"))
    return false;
  YAML::Node later_reference = YAML::Load(saved);
  later_reference["stitching"]["stitch_frame_time"] = "00:00:02";
  if (!write(config_path, YAML::Dump(owed(YAML::Clone(later_reference)))) ||
      !expect(
          refused(select(candidate_config(*first))),
          "a Reference frame saved after the candidate was made must refuse it while its calibration is owed"))
    return false;
  // A setting that is no calibration input, and a review's decisions, defeat nothing.
  YAML::Node other_settings = owed(YAML::Load(saved));
  other_settings["stitching"]["canvas_renderer"] = "hugin";
  other_settings["stitching"]["blend_mode"] = "alpha";
  other_settings["stitching"]["projection_framing"]["auto_crop"] = true;
  other_settings["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, -1.5, 0.5]");
  other_settings["video_out"]["tone"]["exposure"] = 0.6;
  if (!write(config_path, YAML::Dump(other_settings)) ||
      !expect(
          select(candidate_config(*first)).ok(),
          "a saved renderer, blend, tone or review decision must not refuse a candidate") ||
      !write(config_path, YAML::Dump(owed(YAML::Load(saved)))) ||
      !expect(select(candidate_config(*first)).ok(), "the earlier Reference frame saved back must select again"))
    return false;
  // Without the record nothing tells the operator's saved value from a selected candidate's once a
  // calibration has completed, and such a game is selected into as before.
  if (!write(config_path, YAML::Dump(completed(YAML::Clone(later_reference)))) ||
      !expect(
          select(candidate_config(*first)).ok(),
          "a game that keeps no record must be compared only while a calibration is owed"))
    return false;

  // The first selection into a game without the record gives it one: its own inputs as its settings
  // held them before the selection, which are this candidate's record. The settings then hold the
  // candidate's frame policy, and a second candidate made under the same settings, or the first again,
  // must still be selected when a review's decision or Clean Stitching leaves the calibration owed.
  if (!write(config_path, saved))
    return false;
  const auto second = CreateStitchingExperimentWorkspace(game, experiments, {150, 2, "00:00:09", std::nullopt}, 5);
  const auto taken = select(candidate_config(*first));
  if (!expect(second.ok() && taken.ok(), "two candidates of the game without the record must be made and one selected"))
    return false;
  const YAML::Node game_after_first = YAML::Load(*taken);
  if (!expect(
          SameStitchingCalibrationInputs(
              RecordedStitchingCalibrationInputs(game_after_first),
              SavedStitchingCalibrationInputs(YAML::Load(saved))) &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(game_after_first), RecordedStitchingCalibrationInputs(frozen)) &&
              !SameStitchingCalibrationInputs(
                  SavedStitchingCalibrationInputs(game_after_first), RecordedStitchingCalibrationInputs(frozen)),
          "a game without the record must take its own inputs as they were before the selection, not the "
          "candidate's frame policy"))
    return false;
  YAML::Node reviewed_after_first = owed(YAML::Load(*taken));
  reviewed_after_first["hstream_ui"]["stitching_calibration"]["stale_from"] = "view";
  reviewed_after_first["stitching"]["projection_framing"]["auto_crop"] = true;
  YAML::Node cleaned_after_first = YAML::Load(*taken);
  cleaned_after_first["hstream_ui"].remove("stitching_calibration");
  for (const auto& [later, message] :
       {std::pair<YAML::Node, const char*>{
            reviewed_after_first,
            "after a first selection into a game without the record, a review's decision must refuse neither a "
            "second candidate nor the first again"},
        {cleaned_after_first,
         "after a first selection into a game without the record, Clean Stitching must refuse neither a second "
         "candidate nor the first again"}}) {
    if (!write(config_path, YAML::Dump(later)) ||
        !expect(select(candidate_config(*second)).ok() && select(candidate_config(*first)).ok(), message))
      return false;
  }
  // Stream Studio's job promotes into a document its service staged, and writes no record into it: the
  // same selection without the record is the same document without that key.
  if (!write(config_path, saved))
    return false;
  const auto staged =
      BuildStitchingExperimentSelectionConfig(candidate_config(*first), config_path, std::nullopt, false);
  YAML::Node taken_without_record = YAML::Load(*taken);
  taken_without_record["hstream_ui"].remove("saved_calibration_inputs");
  if (!expect(
          staged.ok() && !RecordedStitchingCalibrationInputs(YAML::Load(*staged)).IsDefined() &&
              YAML::Dump(YAML::Load(*staged)) == YAML::Dump(taken_without_record),
          "a selection asked to record nothing must leave a game without the record without one, and write "
          "nothing else differently"))
    return false;

  // The first candidate selected can carry no record: one made by an earlier build, or a copy of the Main
  // calibration's row of such a game. The game takes its own inputs all the same, so that a candidate made
  // before that selection, and one made after it, answer to the same inputs, owed or complete.
  YAML::Node unrecorded_first = YAML::LoadFile(candidate_config(*first).string());
  unrecorded_first["hstream_ui"].remove("saved_calibration_inputs");
  const fs::path earlier_first = first->game_directory / "_hockeymon/earlier-build.yaml";
  if (!write(earlier_first, YAML::Dump(unrecorded_first)))
    return false;
  const auto after_earlier = select(earlier_first);
  if (!expect(
          after_earlier.ok() &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(YAML::Load(*after_earlier)),
                  SavedStitchingCalibrationInputs(YAML::Load(saved))),
          "a game without the record must take its own inputs from the selection of a candidate that carries "
          "none") ||
      !write(config_path, *after_earlier))
    return false;
  const auto after_it = CreateStitchingExperimentWorkspace(game, experiments, {120, 2, "00:00:05", std::nullopt}, 7);
  if (!expect(
          after_it.ok() &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(YAML::LoadFile(candidate_config(*after_it).string())),
                  SavedStitchingCalibrationInputs(YAML::Load(saved))),
          "a candidate made after such a selection must carry the game's inputs, not the selected candidate's "
          "frame policy"))
    return false;
  const auto after_later = select(candidate_config(*after_it));
  if (!expect(after_later.ok(), "a candidate made after such a selection must be selected") ||
      !write(config_path, *after_later) ||
      !expect(
          select(candidate_config(*second)).ok(),
          "a candidate made before the selection of one without the record must still be selected after a later "
          "candidate was, with the calibration complete"))
    return false;
  YAML::Node reviewed_after_later = owed(YAML::Load(*after_later));
  reviewed_after_later["hstream_ui"]["stitching_calibration"]["stale_from"] = "view";
  if (!write(config_path, YAML::Dump(reviewed_after_later)) ||
      !expect(
          select(candidate_config(*second)).ok() && select(candidate_config(*after_it)).ok(),
          "a candidate made before the selection of one without the record must still be selected after a later "
          "candidate was, with the calibration owed"))
    return false;

  // A game whose settings changed with no record written, by another build or by hand, after a candidate
  // was made, and whose calibration completed: that candidate is selected as before, and the game takes its
  // own inputs, the newer ones, not the candidate's older record. A candidate made under the newer settings
  // is selected after it, and the older one is refused from then on.
  if (!write(config_path, YAML::Dump(completed(YAML::Clone(later_reference)))))
    return false;
  const auto newer = CreateStitchingExperimentWorkspace(game, experiments, {110, 2, "00:00:03", std::nullopt}, 8);
  const auto over_newer = select(candidate_config(*first));
  if (!expect(
          newer.ok() && over_newer.ok() &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(YAML::Load(*over_newer)),
                  SavedStitchingCalibrationInputs(later_reference)) &&
              !SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(YAML::Load(*over_newer)),
                  RecordedStitchingCalibrationInputs(frozen)),
          "a game without the record must take its own inputs, not the older ones of the candidate selected into "
          "it") ||
      !write(config_path, *over_newer) ||
      !expect(
          select(candidate_config(*newer)).ok() && refused(select(candidate_config(*first))),
          "after such a selection a candidate made under the game's newer settings must be selected and the older "
          "one refused"))
    return false;

  // A game that keeps the record, as the desktop writes it with the first preset and with every save
  // that changes a calibration input.
  YAML::Node recorded = YAML::Load(saved);
  RecordSavedStitchingCalibrationInputs(recorded);
  if (!write(config_path, YAML::Dump(recorded)))
    return false;
  const auto a = CreateStitchingExperimentWorkspace(game, experiments, {150, 2, "00:00:09", std::nullopt}, 2);
  const auto b = CreateStitchingExperimentWorkspace(game, experiments, {100, 2, "00:00:00", std::nullopt}, 3);
  if (!expect(a.ok() && b.ok(), "two candidates of the recorded game must be made"))
    return false;
  const auto carries = [&](const fs::path& path) {
    return SameStitchingCalibrationInputs(
        RecordedStitchingCalibrationInputs(YAML::LoadFile(path.string())),
        RecordedStitchingCalibrationInputs(recorded));
  };
  if (!expect(
          carries(candidate_config(*a)) && carries(candidate_config(*b)) &&
              YAML::LoadFile(candidate_config(*a).string())["stitching"]["stitch_frame_time"].as<std::string>() ==
                  "00:00:09",
          "a candidate must carry the game's record, whatever its own frame policy is"))
    return false;
  YAML::Node saved_later = YAML::Clone(recorded);
  saved_later["stitching"]["stitch_frame_time"] = "00:00:02";
  RecordSavedStitchingCalibrationInputs(saved_later);
  if (!write(config_path, YAML::Dump(owed(YAML::Clone(saved_later)))) ||
      !expect(
          refused(select(candidate_config(*a))) && refused(select(candidate_config(*b))),
          "a saved change must refuse every candidate made before it") ||
      !write(config_path, YAML::Dump(completed(YAML::Clone(saved_later)))) ||
      !expect(
          refused(select(candidate_config(*a))) && refused(select(candidate_config(*b))),
          "a main calibration completed with the newer settings must not let an older candidate replace them"))
    return false;

  // Select A, then B: both were made under the settings the operator saved, and A's own frame policy
  // in the game's settings is no saved change.
  if (!write(config_path, YAML::Dump(recorded)))
    return false;
  const auto after_a = select(candidate_config(*a));
  if (!expect(after_a.ok(), "the settings saved back must select a candidate made under them"))
    return false;
  const YAML::Node game_after_a = YAML::Load(*after_a);
  if (!expect(
          game_after_a["stitching"]["stitch_frame_time"].as<std::string>("") == "00:00:09" &&
              game_after_a["hstream_ui"]["stitching_calibration"]["control_points"].as<int>(0) == 150 &&
              game_after_a["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "complete" &&
              SameStitchingCalibrationInputs(
                  RecordedStitchingCalibrationInputs(game_after_a), RecordedStitchingCalibrationInputs(recorded)),
          "selection must write the candidate's frame policy and leave the operator's record as it was") ||
      !write(config_path, *after_a))
    return false;
  const auto after_b = select(candidate_config(*b));
  if (!expect(after_b.ok(), "a second candidate made under the same saved settings must be selected after the first") ||
      !expect(
          YAML::Load(*after_b)["stitching"]["stitch_frame_time"].as<std::string>("") == "00:00:00",
          "the second selection must replace the first one's frame policy"))
    return false;
  // A calibration owed after the first selection, for a review's decision, refuses nothing either.
  YAML::Node reviewed = owed(YAML::Load(*after_a));
  reviewed["stitching"]["projection_framing"]["auto_crop"] = true;
  if (!write(config_path, YAML::Dump(reviewed)) ||
      !expect(select(candidate_config(*b)).ok(), "a review after the first selection must not refuse the second"))
    return false;
  // A calibration input the operator saves after the first selection does.
  YAML::Node saved_after_a = YAML::Load(*after_a);
  saved_after_a["stitching"]["sync_method"] = "imu";
  RecordSavedStitchingCalibrationInputs(saved_after_a);
  if (!write(config_path, YAML::Dump(completed(YAML::Clone(saved_after_a)))) ||
      !expect(
          refused(select(candidate_config(*b))) && refused(select(candidate_config(*a))),
          "a calibration input saved after the first selection must refuse the candidates made before it"))
    return false;

  // A candidate made from another candidate carries what that one carries, not that one's own settings.
  if (!write(config_path, YAML::Dump(recorded)))
    return false;
  const auto copy = CreateStitchingExperimentEditableCopy(*a, experiments, 4);
  if (!expect(copy.ok(), "an editable copy of a candidate must be made") ||
      !expect(
          carries(candidate_config(*copy)) && select(candidate_config(*copy)).ok(),
          "a candidate made from another candidate must carry and answer to the game's record"))
    return false;
  // A candidate made by an earlier build carries nothing and is selected as before.
  YAML::Node unrecorded_candidate = YAML::LoadFile(candidate_config(*a).string());
  unrecorded_candidate["hstream_ui"].remove("saved_calibration_inputs");
  const fs::path earlier = a->game_directory / "_hockeymon/earlier-build.yaml";
  if (!write(earlier, YAML::Dump(unrecorded_candidate)) ||
      !write(config_path, YAML::Dump(owed(YAML::Clone(saved_later)))) ||
      !expect(select(earlier).ok(), "a candidate without the record must be selected as before"))
    return false;
  // A copy of such a candidate carries nothing either: its source's own settings are not the game's.
  if (!write(candidate_config(*a), YAML::Dump(unrecorded_candidate)))
    return false;
  const auto earlier_copy = CreateStitchingExperimentEditableCopy(*a, experiments, 6);
  return expect(
      earlier_copy.ok() &&
          !RecordedStitchingCalibrationInputs(YAML::LoadFile(candidate_config(*earlier_copy).string())).IsDefined(),
      "a copy of a candidate without the record must carry none");
}

bool experiment_generated_backend_choices(const fs::path& root) {
  const fs::path game = root / "generated-backend-game";
  YAML::Node source = YAML::Load(R"(
stitching:
  control_point_matcher: loftr
  mapping_backend: opencv-magsac
  projection: rectilinear
  run_autooptimizer: false
hstream_ui:
  generated_stitching_backend_choices:
    control_point_matcher: loftr
    mapping_backend: opencv-magsac
    projection: rectilinear
    run_autooptimizer: false
    previous_control_point_matcher: superpoint-lightglue
    previous_mapping_backend: nona
    previous_projection: cylindrical
    previous_run_autooptimizer: true
)");
  if (!write(game / "cam1" / "left.mp4", "left") || !write(game / "cam2" / "right.mp4", "right") ||
      !write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  StitchingExperimentSettings settings{100, 1, "00:00:00", std::nullopt};
  settings.control_point_matcher = "dedode-lightglue";
  const auto workspace = CreateStitchingExperimentWorkspace(game, root / "generated-session", settings, 1);
  if (!expect(workspace.ok(), "candidate must restore generated backend choices before applying its matcher"))
    return false;
  const YAML::Node config = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
  bool ok = expect(
      config["stitching"]["control_point_matcher"].as<std::string>() == "dedode-lightglue" &&
          config["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          config["stitching"]["projection"].as<std::string>() == "cylindrical" &&
          config["stitching"]["run_autooptimizer"].as<bool>() &&
          !config["hstream_ui"]["generated_stitching_backend_choices"].IsDefined(),
      "choosing a matcher must not freeze transient backend, projection or optimizer overrides");
  const auto promoted = BuildStitchingExperimentSelectionConfig(
      workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  if (!expect(promoted.ok(), "restored backend and chosen matcher must be promotable"))
    return false;
  const YAML::Node selected = YAML::Load(*promoted);
  ok &= expect(
      selected["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          selected["stitching"]["control_point_matcher"].as<std::string>() == "dedode-lightglue",
      "promotion must retain the restored backend and explicit matcher");
  settings.control_point_matcher.reset();
  const auto inherited = CreateStitchingExperimentWorkspace(game, root / "generated-session", settings, 2);
  ok &= expect(
      inherited.ok() && inherited->settings.control_point_matcher == "superpoint-lightglue",
      "inherited matcher must freeze saved intent instead of a transient generated choice");
  source["stitching"]["control_point_matcher"] = "akaze-hamming";
  const auto before = YAML::Dump(source);
  ok &= expect(
      !hm::stitching::restore_generated_stitching_backend_choices(source) && YAML::Dump(source) == before,
      "an explicit edit must keep stale restoration metadata from changing other tuple members");
  return ok;
}

bool experiment_resolutions(const fs::path& root) {
  const fs::path game = root / "resolution-game";
  YAML::Node source;
  source["stitching"]["control_point_resolution"] = "1k";
  source["hstream_ui"]["generated_control_point_resolution"]["generated"] = "1k";
  source["hstream_ui"]["generated_control_point_resolution"]["previous"] = "2k";
  auto calibration = source["hstream_ui"]["stitching_calibration"];
  calibration["status"] = "complete";
  calibration["invalidation_id"] = "saved-main";
  calibration["backend_generation"]["invalidation_id"] = "saved-main";
  calibration["backend_generation"]["control_point_resolution"] = "native";
  calibration["backend_generation"]["control_point_matcher"] = "loftr";
  if (!write(game / "cam1" / "left.mp4", "left") || !write(game / "cam2" / "right.mp4", "right") ||
      !write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  StitchingExperimentSettings settings{100, 2, "00:00:00", std::nullopt, "2k"};
  settings.control_point_matcher = "akaze-hamming";
  auto main = MainStitchingExperimentWorkspace(game, settings);
  bool ok = expect(
      main.ok() && main->has_value() && (**main).settings.control_point_resolution == "native" &&
          (**main).settings.control_point_matcher == "loftr",
      "Main reports its saved generation's Native size instead of the displayed experiment size");
  int sequence = 0;
  for (const std::string size : {"native", "1k", "2k"}) {
    settings.control_point_resolution = size;
    const auto workspace = CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence);
    if (!expect(workspace.ok(), "explicit resolution candidate must be created"))
      return false;
    const YAML::Node config = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
    ok &= expect(
        workspace->settings.control_point_resolution == size &&
            config["stitching"]["control_point_resolution"].as<std::string>() == size &&
            !config["hstream_ui"]["generated_control_point_resolution"].IsDefined(),
        "candidate size must override copied generated values and remain in its settings");
    const auto promoted = BuildStitchingExperimentSelectionConfig(
        workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
    if (!expect(promoted.ok(), "candidate size must be promotable"))
      return false;
    YAML::Node selected = YAML::Load(*promoted);
    ok &= expect(
        !hm::stitching::restore_generated_control_point_resolution(selected) &&
            selected["stitching"]["control_point_resolution"].as<std::string>() == size,
        "Main's previous generated marker must not undo the promoted size");
  }
  for (const std::string matcher : {"superpoint-lightglue", "dedode-lightglue", "loftr", "akaze-hamming"}) {
    settings.control_point_matcher = matcher;
    const auto workspace = CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence);
    if (!expect(workspace.ok(), "explicit matcher candidate must be created"))
      return false;
    const auto promoted = BuildStitchingExperimentSelectionConfig(
        workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
    if (!expect(promoted.ok(), "candidate matcher must be promotable"))
      return false;
    const YAML::Node selected = YAML::Load(*promoted);
    ok &= expect(
        workspace->settings.control_point_matcher == matcher &&
            selected["stitching"]["control_point_matcher"].as<std::string>() == matcher &&
            !selected["hstream_ui"]["generated_stitching_backend_choices"].IsDefined(),
        "promotion must retain the candidate matcher without an older generated UI choice");
  }
  for (const auto filtering :
       {hm::stitching::ControlPointFiltering{false, true}, hm::stitching::ControlPointFiltering{true, false}}) {
    settings.control_point_filtering = filtering;
    const auto workspace = CreateStitchingExperimentWorkspace(game, root / "filtering-session", settings, ++sequence);
    if (!expect(workspace.ok(), "Explicit geometric filtering candidate must be created"))
      return false;
    const auto promoted = BuildStitchingExperimentSelectionConfig(
        workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
    if (!expect(promoted.ok(), "Filtering candidate must be promotable"))
      return false;
    YAML::Node selected = YAML::Load(*promoted);
    ok &= expect(
        workspace->settings.control_point_filtering == filtering &&
            hm::stitching::read_control_point_filtering(selected).value() == filtering &&
            !hm::stitching::restore_generated_control_point_filtering(selected),
        "Promotion must preserve both filter choices without an obsolete generated marker");
  }
  settings.control_point_filtering.reset();
  settings.control_point_matcher = "invalid-matcher";
  ok &= expect(
      !CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence).ok(),
      "invalid matcher must be rejected before creating a workspace");
  settings.control_point_matcher.reset();
  settings.control_point_resolution.reset();
  const auto inherited = CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence);
  ok &= expect(
      inherited.ok() && inherited->settings.control_point_resolution == "1k",
      "an inherited size already materialized in the source config is frozen when queued");
  calibration.remove("backend_generation");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  main = MainStitchingExperimentWorkspace(game, settings);
  ok &= expect(
      main.ok() && main->has_value() && (**main).settings.control_point_resolution == "1k",
      "Main without a generation claim reports its saved canonical size");
  source["stitching"].remove("control_point_resolution");
  source["hstream_ui"].remove("generated_control_point_resolution");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  const auto legacy = CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence);
  ok &= expect(
      legacy.ok() && !legacy->settings.control_point_resolution,
      "missing source size keeps inheritance instead of guessing a user-level default");
  settings.control_point_resolution = "native";
  main = MainStitchingExperimentWorkspace(game, settings);
  ok &= expect(
      main.ok() && main->has_value() && !(**main).settings.control_point_resolution,
      "legacy Main without saved size must not copy the current experiment selector");
  // A game that hstream-cli calibrated by itself has no size of its own: the worker writes one into
  // the game only where it differs from the game's, and the claim records the size the solve used.
  calibration["backend_generation"]["invalidation_id"] = "saved-main";
  calibration["backend_generation"]["control_point_resolution"] = "2k";
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  main = MainStitchingExperimentWorkspace(game, settings);
  ok &= expect(
      main.ok() && main->has_value() && (**main).settings.control_point_resolution == "2k",
      "Main without a size of its own reports the size its generation claim records");
  calibration.remove("backend_generation");
  if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
    return false;
  settings.control_point_resolution = "invalid";
  ok &= expect(
      !CreateStitchingExperimentWorkspace(game, root / "resolution-session", settings, ++sequence).ok(),
      "invalid experiment image sizes are rejected");
  // The main calibration row describes the saved solve, so its rink rotation comes from the saved
  // projection_framing instead of the dialog controls' current Rotation choice.
  {
    const YAML::Node persisted_stitching = YAML::Clone(source["stitching"]);
    StitchingExperimentSettings rotation_settings{100, 2};
    rotation_settings.control_point_resolution = "native";
    source["stitching"]["projection_framing"]["rotation_degrees"] = std::vector<double>{7.0, -2.0, 1.0};
    if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
      return false;
    main = MainStitchingExperimentWorkspace(game, rotation_settings);
    ok &= expect(
        main.ok() && main->has_value() && (**main).settings.rink_rotation_degrees &&
            (**main).settings.rink_rotation_degrees->at(0) == 7.0 &&
            (**main).settings.rink_rotation_degrees->at(1) == -2.0 &&
            (**main).settings.rink_rotation_degrees->at(2) == 1.0,
        "Main restores its saved explicit rink rotation");
    rotation_settings.rink_rotation_degrees = std::array<double, 3>{0.0, 40.0, 41.0};
    main = MainStitchingExperimentWorkspace(game, rotation_settings);
    ok &= expect(
        main.ok() && main->has_value() && (**main).settings.rink_rotation_degrees &&
            (**main).settings.rink_rotation_degrees->at(1) == -2.0,
        "Main keeps its saved rotation instead of the current experiment override");
    source["stitching"]["projection_framing"].remove("rotation_degrees");
    if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
      return false;
    main = MainStitchingExperimentWorkspace(game, rotation_settings);
    ok &= expect(
        main.ok() && main->has_value() && !(**main).settings.rink_rotation_degrees,
        "Main without a saved rotation override reports the inherited setting and keeps no control value");
    rotation_settings.rink_rotation_degrees.reset();
    main = MainStitchingExperimentWorkspace(game, rotation_settings);
    ok &= expect(
        main.ok() && main->has_value() && !(**main).settings.rink_rotation_degrees,
        "Main without a saved rotation override stays inherited");
    source["stitching"] = persisted_stitching;
    if (!write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
      return false;
  }
  return ok;
}

bool edited_match_workspace(const fs::path& root) {
  using namespace hm::stitching;
  const fs::path original_game = root / "edited-original";
  if (!write(original_game / "left.mp4", "left") || !write(original_game / "right.mp4", "right") ||
      !write(original_game / "left_calibration.json", "{}"))
    return false;
  YAML::Node config = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}}\n"
      "stitching: {control_point_matcher: superpoint-lightglue, calibration_frame_count: 1}\n"
      "hstream_ui: {stitching_calibration: {invalidation_id: source-owner, status: complete, control_points: 100, frame_count: 1}}\n");
  if (!write(original_game / "_hockeymon/config.yaml", YAML::Dump(config)))
    return false;
  const auto candidate =
      CreateStitchingExperimentWorkspace(original_game, root / "source-session", {100, 1, "00:00:00", std::nullopt}, 1);
  if (!candidate.ok())
    std::cerr << candidate.status() << '\n';
  if (!expect(candidate.ok(), "editable fixture starts with a real linked-media workspace"))
    return false;
  const fs::path game = candidate->game_directory;
  config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
  fs::create_symlink(original_game / "right.mp4", game / "right-99.mp4");
  CalibrationMatchSet automatic;
  const auto context = CalibrationMatchSourceContext(config, game);
  if (!context.ok()) {
    std::cerr << "Cannot identify edited fixture sources: " << context.status() << '\n';
    return false;
  }
  automatic.source_context = *context;
  CalibrationMatchFrame frame;
  for (size_t camera = 0; camera < 2; ++camera) {
    frame.images[camera] = game / "_hockeymon" / (camera ? "right.png" : "left.png");
    frame.sizes[camera] = {80, 60};
    frame.source_paths[camera] = (game / (camera ? "right.mp4" : "left.mp4")).string();
    if (!cv::imwrite(frame.images[camera].string(), cv::Mat(60, 80, CV_8UC3, cv::Scalar(20, 40, 60))))
      return false;
  }
  for (int i = 0; i < 12; ++i)
    frame.matches.push_back({{float(i + 10), 20}, {float(i + 12), 22}, 0.9f});
  automatic.frames.push_back(frame);
  const auto published = PublishCalibrationMatches(game, automatic);
  if (!expect(published.ok(), "automatic editable fixture must publish"))
    return false;
  config["hstream_ui"]["stitching_calibration"]["match_snapshot"] = *published;
  const std::string original_config = YAML::Dump(config);
  if (!write(game / "_hockeymon/config.yaml", original_config))
    return false;
  auto source_matches = LoadCalibrationMatches(game, *published);
  if (!source_matches.ok()) {
    std::cerr << "Cannot load edited fixture matches: " << source_matches.status() << '\n';
    return false;
  }
  auto edited = *source_matches;
  edited.frames[0].matches[0].left.x += 2;
  edited.frames[0].matches.erase(edited.frames[0].matches.begin() + 1);
  StitchingExperimentWorkspace source = *candidate;
  const auto workspace =
      CreateEditedStitchingExperimentWorkspace(source, root / "edited-session", *published, edited, 1);
  if (!expect(workspace.ok(), "edited matches must create an isolated replacement candidate")) {
    if (!workspace.ok())
      std::cerr << workspace.status() << '\n';
    return false;
  }
  const auto saved = LoadCalibrationMatches(workspace->game_directory, *workspace->settings.manual_control_points);
  bool ok = expect(
      saved.ok() && saved->manual && saved->automatic_fingerprint == *published &&
          saved->frames[0].matches.size() == 11 && saved->frames[0].matches[0].left.x == 12,
      "replacement preserves edits and original automatic provenance");
  ok &= expect(
      fs::read_symlink(workspace->game_directory / "left.mp4") == fs::canonical(original_game / "left.mp4") &&
          fs::read_symlink(workspace->game_directory / "left_calibration.json") ==
              fs::canonical(original_game / "left_calibration.json"),
      "cloned media and calibration sidecars point directly to the original regular files");
  ok &= expect(
      !fs::exists(workspace->game_directory / "right-99.mp4"),
      "workspace clones only carry explicitly configured camera videos");
  ok &= input_inventory(workspace->game_directory, {"left.mp4", "right.mp4", "left_calibration.json"});
  if (saved.ok()) {
    auto again = *saved;
    again.frames[0].matches[0].right.y += 1;
    const auto subsequent =
        CreateEditedStitchingExperimentWorkspace(*workspace, root / "edited-session", saved->fingerprint, again, 5);
    ok &= expect(subsequent.ok(), "a manual replacement can be edited again");
    if (subsequent.ok()) {
      ok &= input_inventory(subsequent->game_directory, {"left.mp4", "right.mp4", "left_calibration.json"});
      const auto matches =
          LoadCalibrationMatches(subsequent->game_directory, *subsequent->settings.manual_control_points);
      ok &= expect(
          matches.ok() && matches->automatic_fingerprint == *published,
          "successive edits retain the original automatic match set");
    }
  }
  const auto selected = BuildStitchingExperimentSelectionConfig(
      workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  ok &= expect(
      selected.ok() &&
          YAML::Load(*selected)["stitching"]["manual_control_points"].as<std::string>() ==
              *workspace->settings.manual_control_points,
      "promotion configuration retains the selected manual replacement identity");
  std::ifstream original(game / "_hockeymon/config.yaml");
  const std::string after((std::istreambuf_iterator<char>(original)), std::istreambuf_iterator<char>());
  ok &= expect(after == original_config, "editing preserves the original candidate configuration");
  ok &= expect(
      !CreateEditedStitchingExperimentWorkspace(source, root / "edited-session", std::string(64, 'a'), edited, 2).ok(),
      "stale editor snapshot must fail instead of replacing another solve");
  edited.frames[0].source_seconds[0] += 1;
  ok &= expect(
      !CreateEditedStitchingExperimentWorkspace(source, root / "edited-session", *published, edited, 3).ok(),
      "edited input identities cannot change the inspected frame pair");
  ok &= expect(
      !CreateStitchingExperimentWorkspace(workspace->game_directory, root / "edited-session", source.settings, 6).ok(),
      "general workspace creation must still reject linked inputs outside the selected game");
  const auto plain = CreateStitchingExperimentEditableCopy(*workspace, root / "edited-session", 4);
  if (!expect(plain.ok(), "a fresh automatic candidate can be derived from an edited candidate"))
    return false;
  const YAML::Node plain_config = YAML::LoadFile((plain->game_directory / "_hockeymon/config.yaml").string());
  ok &= expect(
      !plain_config["stitching"]["manual_control_points"] &&
          !plain_config["hstream_ui"]["stitching_calibration"]["match_snapshot"],
      "fresh automatic candidates must clear inherited manual and inspection references");
  auto stale = *workspace;
  stale.invalidation_id = "stale-owner";
  ok &= expect(
      !CreateStitchingExperimentEditableCopy(stale, root / "edited-session", 7).ok(),
      "automatic copies must reject a stale source generation");
  YAML::Node invalid = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
  invalid["game"]["videos"]["left"][0] = (original_game / "left.mp4").string();
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(invalid)))
    return false;
  ok &= expect(
      !CreateStitchingExperimentEditableCopy(*workspace, root / "edited-session", 8).ok(),
      "clones must reject configured media names outside their workspace");
  invalid["game"]["videos"]["left"][0] = "nested/../left.mp4";
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(invalid)))
    return false;
  ok &= expect(
      !CreateStitchingExperimentEditableCopy(*workspace, root / "edited-session", 9).ok(),
      "clones must reject parent traversal even when it resolves to an owned media link");
  fs::create_directory_symlink(original_game, workspace->game_directory / "linked-directory");
  invalid["game"]["videos"]["left"][0] = "linked-directory/left.mp4";
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(invalid)))
    return false;
  ok &= expect(
      !CreateStitchingExperimentEditableCopy(*workspace, root / "edited-session", 10).ok(),
      "clones must reject configured videos reached through a directory symlink");
  return ok;
}

} // namespace

bool resolved_seam_blend() {
  using hm::stitching::ResolveBlendSettings;
  const auto baseline = YAML::Load("stitching: {blend_mode: laplacian, blend_feather_fraction: 0.05}");
  const auto user = YAML::Load("pipeline: {hmstitcher: {blend-mode: alpha, blend-feather-fraction: 0.2}}");
  const std::string before = YAML::Dump(user);
  const auto inherited = ResolveBlendSettings(baseline, user);
  if (!expect(
          inherited.ok() && inherited->mode == "alpha" && inherited->feather_fraction == 0.2,
          "Native user settings must override canonical defaults"))
    return false;
  const auto canonical_game = YAML::Load("stitching: {blend_mode: hard-seam, blend_feather_fraction: 0.3}");
  const auto overridden = ResolveBlendSettings(baseline, user, canonical_game);
  if (!expect(
          overridden.ok() && overridden->mode == "gpu-hard-seam" && overridden->feather_fraction == 0.3,
          "A game canonical choice must override inherited native settings and normalize aliases"))
    return false;
  const auto private_game = YAML::Load(
      "stitching: {blend_mode: laplacian}\n"
      "pipeline: {hmstitcher: {private-properties: {blend_mode: Alpha, blend_feather_fraction: 0.4}}}");
  const auto private_blend = ResolveBlendSettings(baseline, user, private_game);
  if (!expect(
          private_blend.ok() && private_blend->mode == "alpha" && private_blend->feather_fraction == 0.4,
          "Private native properties must win over canonical settings at the same layer"))
    return false;
  auto native_game = YAML::Clone(private_game);
  native_game["pipeline"]["hmstitcher"]["blend-mode"] = "hard";
  native_game["pipeline"]["hmstitcher"]["blend_mode"] = "alpha";
  const auto native = ResolveBlendSettings(baseline, user, native_game);
  if (!expect(native.ok() && native->mode == "gpu-hard-seam", "Dashed top-level native values must win ties"))
    return false;
  const auto null_game = YAML::Load("stitching: {blend_mode: null, blend_feather_fraction: null}");
  const auto null_blend = ResolveBlendSettings(baseline, user, null_game);
  if (!expect(
          null_blend.ok() && null_blend->mode == "alpha" && null_blend->feather_fraction == 0.2,
          "Null settings must inherit the lower layer"))
    return false;
  const auto unsupported = ResolveBlendSettings(baseline, user, YAML::Load("stitching: {blend_mode: multiblend}"));
  if (!expect(unsupported.ok() && unsupported->mode == "multiblend", "Unsupported modes must remain visible"))
    return false;
  for (const char* invalid : {".nan", "2", "bad", "[0.2]"}) {
    const auto rejected = ResolveBlendSettings(
        baseline, user, YAML::Load(std::string("stitching: {blend_feather_fraction: ") + invalid + "}"));
    if (!expect(!rejected.ok(), "Invalid feather widths must not silently become defaults"))
      return false;
  }
  return expect(YAML::Dump(user) == before, "Reading blend settings must not mutate the source layer");
}

// Seam blend is a render setting the operator chose while comparing candidates, so it is applied
// on top of the selection config rather than reconciled with it.
bool selected_seam_blend(const fs::path& root) {
  const std::string selection =
      "stitching:\n"
      "  control_point_matcher: dedode-lightglue\n"
      "  blend_mode: laplacian\n"
      "pipeline:\n"
      "  hmstitcher:\n"
      "    blend-mode: gpu-hard-seam\n"
      "    blend_feather_fraction: 0.8\n"
      "    private-properties: {blend_mode: laplacian, blend-feather-fraction: 0.9, unrelated: keep}\n"
      "game:\n"
      "  videos:\n"
      "    left: [cam1/left.mp4]\n";
  const fs::path experiment_config = root / "selected-blend" / "candidate.yaml";
  const fs::path game_config = root / "selected-blend" / "_hockeymon/config.yaml";
  if (!write(experiment_config, selection) || !write(game_config, selection))
    return false;

  StitchingExperimentBlend alpha;
  alpha.mode = "alpha";
  alpha.feather_fraction = 0.2;
  const auto with_alpha = BuildStitchingExperimentSelectionConfig(experiment_config, game_config, alpha);
  if (!expect(with_alpha.ok(), "Applying an alpha blend must succeed"))
    return false;
  const YAML::Node alpha_config = YAML::Load(*with_alpha);
  if (!expect(
          alpha_config["stitching"]["control_point_selection"].as<std::string>() == "legacy" &&
              !alpha_config["hstream_ui"]["generated_control_point_selection"],
          "Promoting a pre-switch candidate must explicitly retain Legacy"))
    return false;
  if (!expect(
          alpha_config["stitching"]["blend_mode"].as<std::string>() == "alpha" &&
              alpha_config["stitching"]["blend_feather_fraction"].as<double>() == 0.2,
          "Alpha must write both the mode and its width"))
    return false;
  if (!expect(
          alpha_config["stitching"]["control_point_matcher"].as<std::string>() == "dedode-lightglue" &&
              alpha_config["game"]["videos"]["left"][0].as<std::string>() == "cam1/left.mp4",
          "Applying a blend must leave the rest of the selection config alone"))
    return false;

  const auto effective = hm::stitching::ResolveBlendSettings(YAML::Node(), YAML::Node(), alpha_config);
  if (!expect(
          effective.ok() && effective->mode == "alpha" && effective->feather_fraction == 0.2,
          "Promotion must retire native properties that would override the selected blend") ||
      !expect(
          alpha_config["pipeline"]["hmstitcher"]["private-properties"]["unrelated"].as<std::string>() == "keep",
          "Promotion must preserve unrelated private properties"))
    return false;

  // A mode without a width must not leave one behind for a later alpha to pick up.
  StitchingExperimentBlend hard;
  hard.mode = "gpu-hard-seam";
  if (!write(game_config, *with_alpha))
    return false;
  const auto with_hard = BuildStitchingExperimentSelectionConfig(experiment_config, game_config, hard);
  if (!expect(with_hard.ok(), "Applying a hard seam must succeed"))
    return false;
  const YAML::Node hard_config = YAML::Load(*with_hard);
  if (!expect(
          hard_config["stitching"]["blend_mode"].as<std::string>() == "gpu-hard-seam" &&
              !hard_config["stitching"]["blend_feather_fraction"],
          "A mode without a width must clear the stored width"))
    return false;

  if (!write(experiment_config, "stitching: [unbalanced"))
    return false;
  return expect(
      !BuildStitchingExperimentSelectionConfig(experiment_config, game_config, alpha).ok(),
      "Malformed input must be rejected rather than silently dropped");
}

// A game's file can hold the number a YAML 1.1 writer left of its reference (the web service writes a game's
// file again). The Main row holds the time as it is spelled, a candidate copied from it is made at that
// spelling, and a number handed to a candidate directly is refused as it was.
bool rewritten_reference(const fs::path& root) {
  bool ok = true;
  const auto expect = [&ok](bool condition, const std::string& message) {
    if (!condition) {
      std::cerr << message << '\n';
      ok = false;
    }
    return condition;
  };
  struct Row {
    const char* left;
    const char* spelled;
  };
  int index = 0;
  for (const Row& row :
       {Row{"00:01:01.029", "00:01:01.029"},
        Row{"61.028999999999996", "00:01:01.029"},
        Row{"5.5", "00:00:05.500"},
        Row{"8.0", "00:00:08.000"},
        Row{"36000", "10:00:00"}}) {
    const fs::path game = root / ("rewritten-reference-" + std::to_string(++index));
    YAML::Node source;
    source["stitching"]["stitch_frame_time"] = YAML::Load(row.left);
    auto calibration = source["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "complete";
    calibration["invalidation_id"] = "saved-main";
    calibration["backend_generation"]["invalidation_id"] = "saved-main";
    calibration["backend_generation"]["control_point_resolution"] = "native";
    calibration["backend_generation"]["control_point_matcher"] = "loftr";
    if (!write(game / "cam1" / "left.mp4", "left") || !write(game / "cam2" / "right.mp4", "right") ||
        !write(game / "_hockeymon/config.yaml", YAML::Dump(source)))
      return false;
    StitchingExperimentSettings displayed{100, 2, "00:00:00", std::nullopt, "2k"};
    displayed.control_point_matcher = "akaze-hamming";
    const auto main_row = MainStitchingExperimentWorkspace(game, displayed);
    if (!expect(
            main_row.ok() && main_row->has_value(),
            std::string("The Main row of a game at ") + row.left + " is absent"))
      continue;
    expect(
        (**main_row).settings.stitch_frame_time == row.spelled,
        std::string("The Main row of a game whose file holds ") + row.left + " must hold the reference as " +
            row.spelled + ", not as " + (**main_row).settings.stitch_frame_time);
    auto copied = displayed;
    copied.stitch_frame_time = (**main_row).settings.stitch_frame_time;
    const auto candidate =
        CreateStitchingExperimentWorkspace(game, root / ("rewritten-session-" + std::to_string(index)), copied, 1);
    expect(
        candidate.ok() && candidate->settings.stitch_frame_time == row.spelled,
        std::string("A candidate at the Main row's reference must be made at ") + row.spelled + ": " +
            candidate.status().ToString());
    if (std::string(row.left) == row.spelled)
      continue;
    copied.stitch_frame_time = row.left;
    const auto refused =
        CreateStitchingExperimentWorkspace(game, root / ("rewritten-number-" + std::to_string(index)), copied, 1);
    expect(
        !refused.ok() &&
            std::string(refused.status().message()).find("Expected HH:MM:SS or HH:MM:SS.mmm") != std::string::npos,
        std::string("A candidate whose settings hold the number ") + row.left +
            " must be refused: " + refused.status().ToString());
  }
  return ok;
}

int main() {
  char root_template[] = "/tmp/hstream-stitch-experiment-backend-XXXXXX";
  const char* created = ::mkdtemp(root_template);
  if (!created)
    return 1;
  const fs::path root(created);
  struct Cleanup {
    fs::path root;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(root, ignored);
    }
  } cleanup{root};

  if (!rewritten_reference(root))
    return 97;

  if (!edited_match_workspace(root))
    return 24;

  if (!selection_after_saved_changes(root))
    return 26;

  if (!resolved_seam_blend() || !selected_seam_blend(root))
    return 25;

  const fs::path game = root / "game";
  const fs::path experiments = root / "experiments";
  if (!write(game / "cam1" / "left.mp4", "left") || !write(game / "cam2" / "right.mp4", "right") ||
      !write(game / "program-output.mp4", "not a camera input") || !write(game / "left_calibration.json", "{}") ||
      !write(game / "cam2" / "right-calibration.yaml", "camera: right") ||
      !write(
          game / "_hockeymon/config.yaml",
          "game:\n"
          "  videos:\n"
          "    left: [cam1/left.mp4]\n"
          "    right: [cam2/right.mp4]\n"
          "  stitching:\n"
          "    control_points: [old-game-cache]\n"
          "hstream_ui:\n"
          "  projection_crop_geometry: inherited-old-alignment\n"
          "stitching:\n"
          "  control_points: [old-cache]\n"
          "  mapping_backend: nona\n"
          "  projection: general-panini\n"
          "  projection_framing:\n"
          "    rotation_degrees: [7, -2, 1]\n"
          "rink:\n"
          "  scoreboard:\n"
          "    perspective_polygon: [[1, 2], [3, 4]]\n"
          "  ice_contours_mask_count: 2\n"
          "  ice_contours_mask_centroid: [10, 20]\n"
          "  ice_contours_combined_bbox: [0, 0, 100, 50]\n"
          "  stitched_output_pending_previous_generation: old\n"
          "  stitched_output_pending_previous_authorization_id: auth\n"
          "  stitched_output_pending_previous_owner_process: 123\n"
          "  stitched_output_pending_completed_scoreboard_polygon: [[5, 6], [7, 8]]\n")) {
    return 2;
  }

  StitchingExperimentSettings settings{
      .control_points = 900,
      .frame_count = 4,
      .stitch_frame_time = "00:01:02.500",
      .rink_rotation_degrees = std::array<double, 3>{0.0, -1.5, 0.5},
  };
  const auto workspace = CreateStitchingExperimentWorkspace(game, experiments, settings, 1);
  if (!expect(workspace.ok(), "candidate workspace must be created")) {
    if (!workspace.ok())
      std::cerr << workspace.status() << '\n';
    return 3;
  }

  bool ok = true;
  {
    auto absolute = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
    const auto previous = YAML::Dump(absolute);
    for (const char* role : {"left", "right"}) {
      auto chapters = absolute["game"]["videos"][role];
      for (size_t index = 0; index < chapters.size(); ++index)
        chapters[index] = (workspace->game_directory / chapters[index].as<std::string>()).string();
    }
    const auto original = YAML::Dump(absolute);
    ok &= expect(
        write(workspace->game_directory / "_hockeymon/config.yaml", original), "write absolute playlist fixture");
    auto first = SnapshotStitchingExperimentWorkspace(*workspace, root / "absolute-first");
    ok &= expect(first.ok(), "first snapshot accepts admitted absolute playlist");
    if (first.ok()) {
      auto second = SnapshotStitchingExperimentWorkspace(*first, root / "absolute-second");
      ok &= expect(second.ok(), "second snapshot resolves frozen absolute playlist through source aliases");
      if (second.ok()) {
        std::ifstream file(second->game_directory / "_hockeymon/config.yaml");
        const std::string copied{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        ok &= expect(
            copied == original &&
                fs::canonical(second->game_directory / "cam1/left.mp4") == fs::canonical(game / "cam1/left.mp4"),
            "serial snapshot preserves exact frozen config and physical media identity");
      }
      fs::create_symlink(fs::canonical(game / "cam1/left.mp4"), first->game_directory / "duplicate.mp4");
      ok &= expect(
          !SnapshotStitchingExperimentWorkspace(*first, root / "absolute-ambiguous").ok(),
          "snapshot rejects ambiguous aliases for a frozen absolute playlist");
      fs::remove(first->game_directory / "duplicate.mp4");
      ok &= expect(write(root / "unadmitted.mp4", "unadmitted source"), "write external source fixture");
      absolute["game"]["videos"]["left"][0] = (root / "unadmitted.mp4").string();
      ok &= expect(
          write(first->game_directory / "_hockeymon/config.yaml", YAML::Dump(absolute)), "write unadmitted playlist");
      ok &= expect(
          !SnapshotStitchingExperimentWorkspace(*first, root / "absolute-unadmitted").ok(),
          "snapshot rejects external files without an existing admitted source alias");
    }
    ok &= expect(
        write(workspace->game_directory / "_hockeymon/config.yaml", previous), "restore relative playlist fixture");
  }
  const auto successor = SnapshotStitchingExperimentWorkspace(*workspace, root / "workflow-successor");
  ok &= expect(successor.ok(), "workflow attempt must snapshot the pending candidate into a private successor");
  if (!successor.ok())
    std::cerr << successor.status() << '\n';
  else {
    ok &= expect(
        successor->invalidation_id == workspace->invalidation_id &&
            successor->game_directory != workspace->game_directory,
        "workflow successor must preserve generation without sharing writable workspace");
    ok &= expect(
        fs::is_symlink(successor->game_directory / "cam1/left.mp4"), "successor source must stay linked read-only");
    ok &= expect(
        write(successor->game_directory / "_hockeymon/config.yaml", "private: successor\n"),
        "successor config edit failed");
    const auto original = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
    ok &= expect(
        original["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
            workspace->invalidation_id,
        "editing successor must not mutate predecessor configuration");
  }

  ok &= private_input_inventory(root);
  ok &= expect(imported_recordings(root), "experiments must accept what the main window's import made, and only that");
  ok &= auto_workspace_snapshots(root);
  ok &= expect(experiment_generated_backend_choices(root), "experiment generated choices must restore saved intent");
  ok &= expect(experiment_resolutions(root), "experiment image sizes must persist and promote independently");
  ok &= expect(durable_workspace_publication(root), "queued workspaces must be durable before catalog publication");
  ok &= expect(in_game_input_aliases(root), "in-game input aliases must preserve calibration and selected frames");
  ok &= expect(ordinary_frame_inspection(*workspace), "ordinary calibration inspection must remain bound to its row");
  ok &= expect(inherited_camera_handoff(root), "candidate handoff must freeze inherited baseline camera and FOV");
  ok &= expect(
      inherited_camera_handoff(root / "saved-offsets", true),
      "selection freeze and sibling reuse must accept preserved fractional synchronization");
  ok &= expect(fs::is_symlink(workspace->game_directory / "cam1" / "left.mp4"), "left video must be linked");
  ok &= expect(fs::is_symlink(workspace->game_directory / "cam2" / "right.mp4"), "right video must be linked");
  ok &= expect(
      !fs::exists(workspace->game_directory / "program-output.mp4"),
      "unconfigured Program output must not become an experiment camera input");
  ok &= expect(
      fs::is_symlink(workspace->game_directory / "left_calibration.json"), "root camera calibration must be linked");
  ok &= expect(
      fs::is_symlink(workspace->game_directory / "cam2" / "right-calibration.yaml"),
      "camera-directory calibration must be linked");
  ok &= input_inventory(
      workspace->game_directory,
      {"cam1/left.mp4", "cam2/right.mp4", "left_calibration.json", "cam2/right-calibration.yaml"});

  auto trimmed_settings = settings;
  trimmed_settings.camera = *hm::stitching::read_stitch_camera_selection(
      YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string()));
  trimmed_settings.camera->input_start_times = {{"cam1/left.mp4", 5}, {"cam2/right.mp4", 108}};
  const auto trimmed = CreateStitchingExperimentWorkspace(game, experiments, trimmed_settings, 51);
  ok &= expect(trimmed.ok(), "A candidate must accept independent camera starts");
  if (trimmed.ok()) {
    const auto trimmed_config = YAML::LoadFile((trimmed->game_directory / "_hockeymon/config.yaml").string());
    ok &= expect(
        trimmed_config["stitching"]["input_start_times"]["cam2/right.mp4"].as<double>() == 108 &&
            trimmed_config["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "input" &&
            !trimmed_config["game"]["stitching"]["frame_offsets"],
        "Changed starts must survive the candidate snapshot and retire old synchronization");
    ok &= expect(
        trimmed->settings.camera->input_start_times == trimmed_settings.camera->input_start_times,
        "An experiment must freeze its independent starts");
  }

  const fs::path outside = root / "outside.mp4";
  if (!write(outside, "outside"))
    return 4;
  std::error_code symlink_error;
  fs::create_symlink(outside, game / "cam1" / "escaped.mp4", symlink_error);
  const auto escaped_workspace = CreateStitchingExperimentWorkspace(game, experiments, settings, 2);
  ok &= expect(
      !escaped_workspace.ok() && absl::IsInvalidArgument(escaped_workspace.status()),
      "auto-discovered video symlinks must not escape the selected game");

  const YAML::Node config = YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string());
  const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
  const YAML::Node rotation = config["stitching"]["projection_framing"]["rotation_degrees"];
  ok &= expect(calibration["control_points"].as<int>() == 900, "candidate control-point count must be saved");
  ok &= expect(calibration["frame_count"].as<int>() == 4, "candidate frame count must be saved");
  ok &= expect(calibration["status"].as<std::string>() == "pending", "candidate calibration must be pending");
  ok &= expect(
      !config["stitching"]["calibration_frame_selection"].IsDefined(),
      "ordinary workspaces without a saved selection must remain ordinary");
  ok &= expect(
      config["stitching"]["stitch_frame_time"].as<std::string>() == "00:01:02.500",
      "candidate first frame must be saved");
  ok &= expect(
      rotation.size() == 3 && rotation[0].as<double>() == 7.0 && rotation[1].as<double>() == -1.5 &&
          rotation[2].as<double>() == 0.5,
      "candidate rink pitch and roll must override the saved setting while preserving yaw");
  ok &= expect(
      calibration["invalidation_id"].as<std::string>() == workspace->invalidation_id &&
          !calibration["backend_generation"].IsDefined(),
      "candidate must leave backend reservation to the runner after inherited settings resolve");
  std::string selected_pto = "p f19 v180\ni w3840 h2160 f0 v108 y-25\ni w3840 h2160 f0 v108 y25\n";
  for (size_t i = 0; i < 16 * 2000; ++i)
    selected_pto += "c n0 N1 x123.456789 y234.567891 X345.678912 Y456.789123 t0\n";
  ok &= expect(selected_pto.size() > 1024 * 1024, "multi-frame promotion fixture must exceed the old PTO read cap");
  ok &= expect(
      write(workspace->game_directory / "_hockeymon/autooptimiser_out.pto", selected_pto),
      "selected candidate geometry fixture must publish");
  const auto selected_config = BuildStitchingExperimentSelectionConfig(
      workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  ok &= expect(selected_config.ok(), "selected candidate config must be mergeable");
  if (selected_config.ok()) {
    const YAML::Node selected = YAML::Load(*selected_config);
    const YAML::Node selected_rink = selected["rink"];
    const YAML::Node selected_pipeline = selected["pipeline"];
    const auto selected_framing = hm::stitching::read_stitch_projection_framing(selected);
    ok &= expect(
        selected_framing.ok() && selected["hstream_ui"]["stitching_calibration"]["review_pending"].as<bool>() &&
            !hm::stitching::projection_crop_reviewed(
                selected, hm::stitching::projection_crop_geometry(selected_pto, *selected_framing)),
        "candidate selection must leave its crop unreviewed for the next Play");
    ok &= expect(
        !selected["stitching"]["calibration_frame_selection"].IsDefined(),
        "promoting an ordinary candidate must remove the previous player plan");
    ok &= expect(
        !selected["stitching"]["control_points"].IsDefined() &&
            !selected["game"]["stitching"]["control_points"].IsDefined() &&
            selected_rink["scoreboard"]["perspective_polygon"].IsNull() &&
            (!selected_pipeline || !selected_pipeline["hmplaycropper"] ||
             !selected_pipeline["hmplaycropper"]["scoreboard-perspective-polygon"].IsDefined()) &&
            !selected_rink["ice_contours_mask_count"].IsDefined() &&
            !selected_rink["ice_contours_mask_centroid"].IsDefined() &&
            !selected_rink["ice_contours_combined_bbox"].IsDefined() &&
            !selected_rink["stitched_output_pending_previous_generation"].IsDefined() &&
            !selected_rink["stitched_output_pending_previous_authorization_id"].IsDefined() &&
            !selected_rink["stitched_output_pending_previous_owner_process"].IsDefined() &&
            !selected_rink["stitched_output_pending_completed_scoreboard_polygon"].IsDefined(),
        "selection must remove every geometry-dependent rink cache and pending recovery field");
  }

  const fs::path report = root / "player-report.yaml";
  const auto missing_report = PreparePlayerSelectedStitchingExperiment(*workspace, *workspace, report);
  ok &= expect(!missing_report.ok(), "a missing player report must be an error");
  if (!write(report, "schema_version: 999\nobservation_count: 0\n"))
    return 6;
  const auto unknown_report = PreparePlayerSelectedStitchingExperiment(*workspace, *workspace, report);
  ok &= expect(!unknown_report.ok(), "unknown player report versions must not become ordinary fallback candidates");
  ok &= expect(
      YAML::Dump(YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string())) == YAML::Dump(config),
      "invalid reports must leave the pending candidate unchanged");
  hm::stitching::PlayerFrameSelectionReport empty_scan;
  empty_scan.observation_count = 4;
  empty_scan.unavailable_reason = "No separated on-ice people in the searched passage";
  if (!write(report, YAML::Dump(hm::stitching::PlayerFrameSelectionReportYaml(empty_scan))))
    return 7;
  const auto unavailable = PreparePlayerSelectedStitchingExperiment(*workspace, *workspace, report);
  ok &= expect(
      unavailable.ok() && !unavailable->available && unavailable->diagnostic == empty_scan.unavailable_reason,
      "clean insufficient coverage must retain its diagnostic as a quality outcome");
  ok &= expect(
      YAML::Dump(YAML::LoadFile((workspace->game_directory / "_hockeymon/config.yaml").string())) == YAML::Dump(config),
      "insufficient coverage must not freeze a plan or change pending calibration");

  YAML::Node selected_with_plan = YAML::Clone(config);
  hm::stitching::PlayerFrameSelectionPlan plan;
  plan.context = {
      {"source_context", "fixture"},
      {"baseline_generation", "fixture"},
      {"output_generation", "fixture"},
      {"detector_identity", "fixture"},
      {"rink_mask_sha256", "fixture"},
      {"rink_mask_revision", "fixture"},
      {"fieldmask_settings", "fixture"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", "62500000000"}};
  for (const fs::path& camera : {game / "cam1" / "left.mp4", game / "cam2" / "right.mp4"}) {
    auto source = hm::stitching::BindPlayerFrameSource(camera);
    if (!source.ok())
      return 8;
    plan.sources.push_back(*source);
  }
  for (uint64_t index = 0; index < 4; ++index) {
    hm::stitching::PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = index * hm::stitching::kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      frame.pair.cameras[camera] = {
          plan.sources[camera].path, frame.pair.timeline_pts_ns, static_cast<uint32_t>(camera), index * 30};
    frame.coverage = {5, 388};
    frame.eligible_people = 2;
    frame.size_band_counts = {1, 0, 1};
    frame.quality = 1.25;
    plan.selected.push_back(frame);
  }
  auto fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return 9;
  plan.fingerprint = *fingerprint;
  selected_with_plan["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(selected_with_plan)))
    return 7;
  const auto selected_plan_config = BuildStitchingExperimentSelectionConfig(
      workspace->game_directory / "_hockeymon/config.yaml", game / "_hockeymon/config.yaml");
  ok &= expect(selected_plan_config.ok(), "selection provenance must be included in the promotion merge");
  if (selected_plan_config.ok())
    ok &= expect(
        YAML::Load(*selected_plan_config)["stitching"]["calibration_frame_selection"]["fingerprint"]
                .as<std::string>() == plan.fingerprint,
        "selected inline player provenance must replace the old game's plan");
  const auto inspected = InspectStitchingExperimentFrames(*workspace);
  ok &= expect(inspected.ok(), "frozen frame choices must remain inspectable before a successful solve");
  if (inspected.ok()) {
    ok &= expect(
        inspected->frames.size() == 4 && inspected->anchor_ns == 62500000000ULL &&
            inspected->frames[1].source_pts_ns[0] == hm::stitching::kPlayerFrameSecond &&
            inspected->frames[1].decoded_sequences[1] == 30 &&
            inspected->frames[1].coverage == plan.selected[1].coverage,
        "inspection must preserve exact raw identities and scoring coverage");
    ok &= expect(
        inspected->frames[1].thumbnails[0] ==
                workspace->game_directory / "_hockeymon/player-frame-inspection" / plan.fingerprint / "left_1.jpg" &&
            inspected->frames[1].match_images[0] ==
                workspace->game_directory / "_hockeymon/calibration-frame-inspection" / workspace->invalidation_id /
                    "points_1.jpg",
        "inspection thumbnail paths must belong to the selected fingerprint");
  }
  if (!write(game / "cam2" / "right.mp4", "changed-source"))
    return 10;
  const auto changed_source = InspectStitchingExperimentFrames(*workspace);
  ok &= expect(
      changed_source.ok() && changed_source->source_validation.find("Source validation:") == 0,
      "inspection must expose changed sources while retaining the recorded choices");
  selected_with_plan["hstream_ui"]["stitching_calibration"]["status"] = "failed";
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(selected_with_plan)))
    return 11;
  ok &=
      expect(InspectStitchingExperimentFrames(*workspace).ok(), "failed solves must retain inspectable frozen choices");
  selected_with_plan["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "superseding-generation";
  if (!write(workspace->game_directory / "_hockeymon/config.yaml", YAML::Dump(selected_with_plan)))
    return 12;
  const auto superseded = InspectStitchingExperimentFrames(*workspace);
  ok &= expect(
      !superseded.ok() && absl::IsAborted(superseded.status()),
      "inspection must reject a workspace replaced by another generation");
  return ok ? 0 : 5;
}
