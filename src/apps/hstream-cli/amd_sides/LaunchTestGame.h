#pragma once

// A game of a test's own for what the AMD start-up reads of a Program launch before the game is claimed
// (ProgramLaunch.h): files that hold nothing, a configuration directory of the files a launch reads, and a
// home with an account's settings. No media is read and no GPU is asked. For the tests of unit 31b's readings
// (RinkFramingLaunch.h, ArchiveBitrate.h, SettingsBesideAPreview.h); the game is the one
// amd_recording_launch_test makes.
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

namespace launch_test {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;

inline int failures = 0;
inline int checked = 0;

inline void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checked << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

inline void Write(const fs::path& path, const YAML::Node& value) {
  std::ofstream output(path);
  output << value << '\n';
}

// Every entry below a directory: its name, its kind, and for a file its size, its time and its bytes. Two
// listings are equal where nothing was made, removed or written.
inline std::string Listing(const fs::path& root) {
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
      uint64_t hash = 1469598103934665603ull;
      std::ifstream input(entry->path(), std::ios::binary);
      char buffer[1 << 16];
      while (input.read(buffer, sizeof buffer) || input.gcount())
        for (std::streamsize index = 0; index < input.gcount(); ++index)
          hash = (hash ^ static_cast<unsigned char>(buffer[index])) * 1099511628211ull;
      line += " " + std::to_string(hash);
    }
    entries[entry->path().lexically_relative(root).string()] = line;
  }
  std::string listing;
  for (const auto& [name, line] : entries)
    listing += name + ": " + line + "\n";
  return listing;
}

inline std::string Text(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("it is opened");
}

// The launcher's reading of a line for the test's game, with these options and this overlay.
inline hm::program::AmdPipelineOptions Launch(
    const std::vector<std::string>& options = {},
    const fs::path& overlay = {}) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = "game";
  launch.options = options;
  launch.settings_overlay = overlay.string();
  return launch;
}

inline amd::ProgramLaunch Resolved(const std::vector<std::string>& options = {}, const fs::path& overlay = {}) {
  const auto launch = amd::ResolveProgramLaunch(Launch(options, overlay));
  if (!launch.ok()) {
    std::cout << "FAILED: the test's game resolves: " << launch.status().ToString() << std::endl;
    std::exit(1);
  }
  return *launch;
}

// The test's tree: the configuration's directory, the games' root with the one game, and a home.
struct Tree {
  fs::path root, configs, games, home, game, state, settings;
  // The game's settings as they were saved.
  YAML::Node saved;
};

// Makes the tree under the test's scratch directory, from the four files a launch reads (the baseline, the
// application's structural file, the camera's file and an inference file), and points the environment at
// it: a calibrated game as the launch reading's own test makes one, and an account that has preferences.
inline Tree MakeTree(const char* name, char** files) {
  Tree tree;
  const char* const scratch = std::getenv("TEST_TMPDIR");
  tree.root = fs::path(scratch && *scratch ? scratch : "/tmp") / (std::string(name) + "-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  tree.configs = tree.root / "configs";
  tree.games = tree.root / "games";
  tree.home = tree.root / "home";
  tree.game = tree.games / "game";
  tree.state = tree.game / "_hockeymon";
  tree.settings = tree.state / "config.yaml";
  for (const fs::path& directory : {tree.configs, tree.state, tree.home / ".hstream"})
    fs::create_directories(directory);
  fs::copy_file(files[0], tree.configs / "baseline.yaml");
  fs::copy_file(files[1], tree.configs / "ds_hockey_app_config.yaml");
  fs::copy_file(files[2], tree.configs / fs::path(files[2]).filename());
  fs::copy_file(files[3], tree.configs / fs::path(files[3]).filename());
  setenv("HOME", tree.home.c_str(), 1);
  setenv("HM_CONFIG_ROOT", tree.configs.c_str(), 1);
  setenv("HM_GAME_DIR", tree.games.c_str(), 1);
  for (const char* variable :
       {"XDG_CONFIG_HOME",
        "XDG_STATE_HOME",
        "XDG_CACHE_HOME",
        "HSTREAM_JOB_MANAGED_RUNTIME",
        "HM_OUTPUT_WORK_DIR",
        "HSTREAM_JOB_MANIFEST",
        "HSTREAM_UI_PARENT_PID",
        "HSTREAM_UI_PREVIEW_OVERLAYS"})
    unsetenv(variable);
  tree.saved = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 1.25, right: 0}}}\n"
      "rink: {mask_frame: {selection: '-00:00:01'},"
      " scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}\n"
      "hstream_ui: {stitching_calibration: {status: complete, rink_mask_status: complete, invalidation_id: solve}}\n");
  for (const auto& artifact : hm::stitching::required_stitch_artifact_names())
    std::ofstream(tree.state / artifact) << "metadata-only fixture";
  std::ofstream(tree.state / "seam_file.png") << "seam";
  std::ofstream(tree.state / hm::stitching::kStitchCanvasProvenanceArtifact)
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\nsource-canvas-height=1024\n"
         "canvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n";
  std::ofstream(tree.state / "rink_mask_0.png") << "a mask";
  Write(tree.settings, tree.saved);
  Write(tree.home / ".hstream" / "hstream.yaml", YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}"));
  return tree;
}

inline std::string Read(const char* file) {
  std::ifstream in(file);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace launch_test
