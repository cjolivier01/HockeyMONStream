#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace {
namespace fs = std::filesystem;
namespace st = hm::stitching;

void Check(bool ok, const std::string& error) {
  if (!ok)
    throw std::runtime_error(error);
}

template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

YAML::Node Selected(const fs::path& game) {
  st::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  for (const auto* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  st::PlayerFrameObservation pair;
  for (size_t i = 0; i < 2; ++i) {
    auto chapter = game / (i ? "right.mp4" : "left.mp4");
    std::ofstream(chapter) << "camera";
    plan.sources.push_back(Take(st::BindPlayerFrameSource(chapter)));
    pair.pair.cameras[i] = {chapter.string(), 0};
  }
  plan.selected.push_back(pair);
  plan.fingerprint = Take(st::PlayerFrameSelectionFingerprint(plan));
  return st::PlayerFrameSelectionPlanYaml(plan);
}

void Test(const fs::path& executable, const fs::path& baseline) {
  std::string pattern = (fs::temp_directory_path() / "amd-clean-XXXXXX").string();
  Check(::mkdtemp(pattern.data()), "Cannot create private game root");
  const fs::path root(pattern), game = root / "games" / "ice", state = game / "_hockeymon", configs = root / "configs";
  auto cleanup = absl::MakeCleanup([&] { fs::remove_all(root); });
  fs::create_directories(state);
  fs::create_directories(configs);
  fs::create_directories(root / "home");
  fs::copy_file(baseline, configs / "baseline.yaml");
  const auto application = configs / "ds_hockey_app_config.yaml";
  std::ofstream(application) << "application: {complete-configuration: true}\nhmstitcher: {enable: true, one-pass-mode: 1}\n";
  setenv("HOME", (root / "home").c_str(), 1);
  setenv("HM_GAME_DIR", (root / "games").c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
  setenv("HSTREAM_AMD_MIGRAPHX_RUNTIME", "/no-such-migraphx-runtime", 1);
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");

  const auto run = [&](std::vector<std::string> flags) {
    std::vector<std::string> args{executable.string(), "-g", "ice"};
    args.insert(args.end(), flags.begin(), flags.end());
    std::vector<char*> argv;
    for (auto& arg : args)
      argv.push_back(arg.data());
    argv.push_back(nullptr);
    const pid_t child = fork();
    Check(child >= 0, "Cannot fork clean worker");
    if (child == 0) {
      execv(argv[0], argv.data());
      _exit(127);
    }
    int code;
    Check(waitpid(child, &code, 0) == child && WIFEXITED(code), "Clean worker terminated unexpectedly");
    Check(WEXITSTATUS(code) != 127, "Cannot execute clean worker");
    return WEXITSTATUS(code) == 0;
  };
  const auto seam = state / "seam_file.png", left = state / "left.png", path = state / "config.yaml";
  const auto write = [&](const YAML::Node& saved) {
    std::ofstream(path) << saved << '\n';
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  };
  const auto load = [&] { return YAML::LoadFile(path.string()); };
  YAML::Node saved = YAML::Load(
      "game: {stitching: {frame_offsets: {left: 3, right: 0}}}\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input}}\n"
      "stitching: {camera_fov: broken-for-playback}\n");
  const std::string guard = "--clean-expected-invalidation-id=solve";
  std::ofstream(seam) << "stale seam on a game without config.yaml";
  Check(run({"--clean"}) && !fs::exists(seam), "Clean required an existing calibration");
  for (bool guarded : {false, true}) {
    for (bool partial : {false, true}) {
      write(saved);
      std::vector<std::string> flags{partial ? "--clean-from-control-points" : "--clean"};
      if (guarded)
        flags.push_back(guard);
      Check(run(flags) && !fs::exists(seam) && fs::exists(left) == partial, "Wrong cleanup scope");
      Check(bool(load()["game"]["stitching"]["frame_offsets"]["left"]) == partial, "Wrong saved synchronization");
    }
  }

  write(saved);
  Check(
      run({"--clean", "--clean-from-control-points"}) && !fs::exists(left),
      "Full clean must win when both cleanup modes are named");
  auto precleaned = YAML::Clone(saved);
  precleaned["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  write(precleaned);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(precleaned),
      "Repeated guarded cleanup deleted an artifact produced after invalidation");

  auto edited = YAML::Clone(saved);
  auto calibration = edited["hstream_ui"]["stitching_calibration"];
  calibration["reframe"]["desired_owner"] = "solve";
  calibration["artifacts_invalidated"] = true;
  write(edited);
  Check(
      !run({"--clean", "--clean-expected-invalidation-id=stale"}) && fs::exists(seam) &&
          YAML::Dump(load()) == YAML::Dump(edited),
      "A stale guard cancelled the saved view");
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "other", 1);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(edited),
      "Conflicting environment and CLI guards changed the saved view");
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  Check(
      run({"--clean", guard}) && !fs::exists(seam) && !load()["hstream_ui"]["stitching_calibration"]["reframe"],
      "Explicit clean did not supersede the matching saved view");
  saved["stitching"]["calibration_frame_selection"] = Selected(game);
  write(saved);
  Check(
      run({"--clean", "--clean-from-control-points", guard}) && !fs::exists(seam) && fs::exists(left) &&
          load()["stitching"]["calibration_frame_selection"],
      "Full clean discarded selected frame inputs");

  const auto incomplete = configs / "incomplete.yaml";
  std::ofstream(incomplete) << "application: {complete-configuration: 0}\nsource0: {config-file: missing.yaml}\n";
  write(saved);
  Check(!run({"--clean", "-c", incomplete.string()}) && fs::exists(seam), "Incomplete config owned cleanup");
  Check(
      run({"--clean", "-c", incomplete.string(), "-c", application.string()}) && !fs::exists(seam),
      "An incomplete stage hid the eligible cleanup stage");

  write(saved);
  const auto token = Take(hm::game_operation::NewToken());
  {
    auto lock = Take(hm::game_operation::Mutation(game));
    auto owner = hm::game_operation::LocalOwner("pipeline", "other-run", token);
    const auto status = lock->Claim(owner);
    Check(status.ok(), status.ToString());
  }
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(saved),
      "Unrelated game operation admitted cleanup");
  Check(!fs::exists(root / "home/.hstream/models"), "Offline clean prepared a model");
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected CLI and baseline");
    Test(fs::absolute(argv[1]), fs::absolute(argv[2]));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
