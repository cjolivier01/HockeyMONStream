#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

namespace {

namespace fs = std::filesystem;

int run_and_get_exit_code(
    const char* executable,
    const std::vector<std::string>& arguments,
    const fs::path& game_root = {},
    const std::string& control_points_environment = {}) {
  const pid_t child = ::fork();
  if (child == 0) {
    if (!game_root.empty()) {
      ::setenv("HM_GAME_DIR", game_root.c_str(), 1);
    } else {
      ::unsetenv("HM_GAME_DIR");
    }
    if (!control_points_environment.empty()) {
      ::setenv("HM_MAX_CONTROL_POINTS", control_points_environment.c_str(), 1);
    } else {
      ::unsetenv("HM_MAX_CONTROL_POINTS");
    }
    std::vector<char*> args{const_cast<char*>(executable)};
    for (const std::string& argument : arguments) {
      args.push_back(const_cast<char*>(argument.c_str()));
    }
    args.push_back(nullptr);
    ::execv(executable, args.data());
    _exit(127);
  }
  int status = 0;
  if (child <= 0 || ::waitpid(child, &status, 0) != child || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}

bool exits_with_argument_error(
    const char* executable,
    const std::vector<std::string>& arguments,
    const fs::path& game_root = {},
    const std::string& control_points_environment = {}) {
  return run_and_get_exit_code(executable, arguments, game_root, control_points_environment) == 3;
}

// Several options are refused with the same code, so check the reason too.
std::pair<int, std::string> run_and_capture(
    const char* executable,
    const std::vector<std::string>& arguments,
    const fs::path& game_root = {}) {
  std::string pattern = (fs::temp_directory_path() / "hstream-cli-arguments-XXXXXX").string();
  const int output = ::mkstemp(pattern.data());
  if (output < 0)
    return {-1, {}};
  const pid_t child = ::fork();
  if (child == 0) {
    if (game_root.empty())
      ::unsetenv("HM_GAME_DIR");
    else
      ::setenv("HM_GAME_DIR", game_root.c_str(), 1);
    ::dup2(output, STDOUT_FILENO);
    ::dup2(output, STDERR_FILENO);
    std::vector<char*> args{const_cast<char*>(executable)};
    for (const std::string& argument : arguments)
      args.push_back(const_cast<char*>(argument.c_str()));
    args.push_back(nullptr);
    ::execv(executable, args.data());
    _exit(127);
  }
  ::close(output);
  int status = 0;
  const bool exited = child > 0 && ::waitpid(child, &status, 0) == child && WIFEXITED(status);
  std::ifstream stream(pattern);
  std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  std::error_code ignored;
  fs::remove(pattern, ignored);
  return {exited ? WEXITSTATUS(status) : -1, text};
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "FAIL: expected hstream-cli path\n";
    return 1;
  }
  for (const char* value : {
           "--stitch-frame-time=bogus",
           "--stitch-frame-time=00:00:07junk",
           "--stitch-frame-time=-1",
           "--stitch-frame-time=00:60:00",
           "--stitch-frame-time=inf",
       }) {
    if (!exits_with_argument_error(argv[1], {value})) {
      std::cerr << "FAIL: malformed stitch-frame time did not produce an invalid-argument exit: " << value << '\n';
      return 1;
    }
  }

  for (const std::vector<std::string>& arguments : std::vector<std::vector<std::string>>{
           {"--benchmark-stitching-only"},
           {"--benchmark-stitching-only", "-t", "5", "--render-realtime"},
           {"--benchmark-stitching-only", "-t", "5", "--stitching-calibration-only"},
           {"--benchmark-stitching-only", "-t", "5", "--encode-job"},
           {"--benchmark-stitching-only", "-t", "5", "--benchmark-detection"},
       }) {
    const auto [code, text] = run_and_capture(argv[1], arguments);
    if (code != 3 || text.find("benchmark needs a time limit") == std::string::npos) {
      std::cerr << "FAIL: the stitching benchmark accepted an incompatible launch: " << arguments.back() << '\n';
      return 1;
    }
  }
  // The detection benchmark is a bounded measurement of a saved calibration:
  // it is refused before any game is opened when a launch asks for more.
  const std::string benchmark_refusal = "The detection benchmark needs a time limit";
  for (const std::vector<std::string>& arguments : std::vector<std::vector<std::string>>{
           {"--benchmark-detection"},
           {"--benchmark-detection", "-t", "5", "--stitching-calibration-only"},
           {"--benchmark-detection", "-t", "5", "--render-realtime"},
           {"--benchmark-detection", "-t", "5", "--show"},
           {"--benchmark-detection", "-t", "5", "--show-stitching=0.5"},
           {"--benchmark-detection", "-t", "5", "--headless-render-video"},
           {"--benchmark-detection", "-t", "5", "--encode-job"},
           {"--benchmark-detection", "-t", "5", "--stitch-frame-time=00:00:07"},
           {"--benchmark-detection", "-t", "5", "--int8-sample-output=/tmp/hstream-benchmark-detection-samples"},
       }) {
    const auto [code, text] = run_and_capture(argv[1], arguments);
    if (code != 3 || text.find(benchmark_refusal) == std::string::npos) {
      std::cerr << "FAIL: the detection benchmark accepted an incompatible launch: " << arguments.back() << '\n';
      return 1;
    }
  }
  // The option itself is known to the parser, which lists it without refusing anything.
  const auto [help_code, help_text] = run_and_capture(argv[1], {"--benchmark-detection", "--help"});
  if (help_code != 0 || help_text.find("--benchmark-detection") == std::string::npos ||
      help_text.find(benchmark_refusal) != std::string::npos) {
    std::cerr << "FAIL: the detection benchmark option is not listed by --help\n";
    return 1;
  }

  std::string pattern = (fs::temp_directory_path() / "hstream-stitch-frame-cli-test-XXXXXX").string();
  if (::mkdtemp(pattern.data()) == nullptr) {
    std::cerr << "FAIL: unable to create stitch-frame CLI test directory\n";
    return 1;
  }
  const fs::path root(pattern);
  const fs::path game_root = root / "games";
  const fs::path game_dir = game_root / "malformed-config";
  const fs::path conflict_game_dir = game_root / "control-point-conflict";
  const fs::path configured_game_dir = game_root / "configured-game";
  const fs::path canonical_zero_game_dir = game_root / "canonical-zero-game";
  const fs::path pipeline_config = root / "pipeline.yaml";
  const fs::path nonstitch_pipeline_config = root / "nonstitch-pipeline.yaml";
  const fs::path disabled_stitch_pipeline_config = root / "disabled-stitch-pipeline.yaml";
  const fs::path configured_pipeline_config = root / "configured-pipeline.yaml";
  const fs::path incomplete_bad_rotation_config = root / "incomplete-bad-rotation.yaml";
  const fs::path unusable_trailing_config = root / "unusable-trailing.yaml";
  const fs::path rotation_zero_config = root / "rotation-zero.yaml";
  const fs::path rotation_ten_config = root / "rotation-ten.yaml";
  const fs::path legacy_config = root / "legacy.txt";
  std::ofstream(legacy_config) << "[application]\nenable-perf-measurement=0\n";
  if (!exits_with_argument_error(argv[1], {"--encode-job", "--cfg-file=" + legacy_config.string()})) {
    std::cerr << "FAIL: an encoding job must reject legacy text configs before pipeline setup\n";
    fs::remove_all(root);
    return 1;
  }
  fs::create_directories(game_dir / "_hockeymon");
  fs::create_directories(conflict_game_dir / "_hockeymon");
  fs::create_directories(configured_game_dir / "_hockeymon");
  fs::create_directories(canonical_zero_game_dir / "_hockeymon");
  std::ofstream(game_dir / "_hockeymon/config.yaml") << "stitching:\n  stitch_frame_time:\n    - 00:00:07\n";
  std::ofstream(pipeline_config) << "application:\n  stage: 0\n";
  std::ofstream(nonstitch_pipeline_config) << "application:\n"
                                           << "  stage: 0\n"
                                           << "  complete-configuration: 1\n"
                                           << "primary-gie:\n"
                                           << "  enable: 1\n"
                                           << "  config-file: deliberately-missing-model-config.txt\n"
                                           << "hmstitcher: {enable: 0}\n";
  std::ofstream(disabled_stitch_pipeline_config) << "application:\n"
                                                 << "  stage: 0\n"
                                                 << "  complete-configuration: 1\n"
                                                 << "hmstitcher:\n"
                                                 << "  enable: 0\n";
  std::ofstream(configured_pipeline_config) << "application:\n"
                                            << "  stage: 0\n"
                                            << "  complete-configuration: 1\n"
                                            << "hmstitcher:\n"
                                            << "  enable: 1\n";
  std::ofstream(incomplete_bad_rotation_config) << "application:\n"
                                                << "  stage: 0\n"
                                                << "  complete-configuration: 0\n"
                                                << "hmstitcher:\n"
                                                << "  enable: 1\n"
                                                << "  post-stitch-rotate-degrees: definitely-invalid\n";
  std::ofstream(unusable_trailing_config) << "application:\n"
                                          << "  stage: 0\n"
                                          << "source0:\n"
                                          << "  enable: 1\n"
                                          << "  config-file: deliberately-missing-subconfig.yaml\n";
  const auto overlay = root / "benchmark-overlay.yaml";
  std::ofstream(overlay) << "stitching: {calibration_frame_count: 6}\n";
  for (const auto& option : std::vector<std::string>{
           "--stitch-rotate-degrees=10",
           "--options=pipeline.hmstitcher.calibration-frame-count=6",
           "--settings-overlay=" + overlay.string(),
       }) {
    const auto [code, text] = run_and_capture(
        argv[1],
        {"--game-id=configured-game",
         "--cfg-file=" + configured_pipeline_config.string(),
         "--enable-sinks=FAKE",
         "--benchmark-stitching-only",
         "-t",
         "5",
         option},
        game_root);
    if (code != 3 || text.find("cannot override a calibration setting") == std::string::npos) {
      std::cerr << "FAIL: a benchmark could change the calibration through " << option << ": " << text << '\n';
      fs::remove_all(root);
      return 1;
    }
  }
  // A pending solve normally cleans up its old artifacts when it resumes.
  // A measurement must refuse the launch before touching those files.
  const auto pending = game_root / "pending" / "_hockeymon";
  fs::create_directories(pending);
  std::ofstream(pending / "config.yaml") << "hstream_ui:\n  stitching_calibration:\n    status: pending\n"
                                            "    invalidation_id: pending-owner\n    artifacts_invalidated: false\n";
  std::ofstream(pending / "seam_file.png") << "preserve";
  const auto [pending_code, pending_text] = run_and_capture(
      argv[1],
      {"--game-id=pending",
       "--cfg-file=" + configured_pipeline_config.string(),
       "--enable-sinks=FAKE",
       "--benchmark-stitching-only",
       "-t",
       "5"},
      game_root);
  if (!pending_code ||
      pending_text.find("Complete stitching calibration before the stitching benchmark") == std::string::npos ||
      !fs::exists(pending / "seam_file.png") || fs::file_size(pending / "seam_file.png") != 8 ||
      YAML::LoadFile((pending / "config.yaml").string())["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"]
          .as<bool>()) {
    std::cerr << "FAIL: the benchmark must leave a pending calibration untouched: " << pending_text << '\n';
    fs::remove_all(root);
    return 1;
  }
  const auto lost = game_root / "lost-maps" / "_hockeymon";
  fs::create_directories(lost);
  const std::string saved =
      "hstream_ui:\n  stitching_calibration:\n    status: complete\n    invalidation_id: saved-owner\n";
  std::ofstream(lost / "config.yaml") << saved;
  std::ofstream(lost / "rink_mask_0.png") << "preserve";
  const auto one_pass = root / "one-pass.yaml";
  std::ofstream(one_pass) << "application: {stage: 0, complete-configuration: 1}\n"
                             "hmstitcher: {enable: 1, one-pass-mode: 1}\n";
  const auto [lost_code, lost_text] = run_and_capture(
      argv[1],
      {"--game-id=lost-maps",
       "--cfg-file=" + one_pass.string(),
       "--enable-sinks=FAKE",
       "--benchmark-stitching-only",
       "-t",
       "5"},
      game_root);
  std::ifstream settings(lost / "config.yaml");
  const std::string after((std::istreambuf_iterator<char>(settings)), {});
  if (!lost_code || lost_text.find("requires reusable saved maps") == std::string::npos || after != saved ||
      !fs::exists(lost / "rink_mask_0.png")) {
    std::cerr << "FAIL: missing maps must not let the benchmark claim a calibration: " << lost_text << '\n';
    fs::remove_all(root);
    return 1;
  }
  const bool malformed_config_rejected = exits_with_argument_error(
      argv[1], {"--game-id=malformed-config", "--cfg-file=" + pipeline_config.string()}, game_root);
  if (!malformed_config_rejected) {
    std::cerr << "FAIL: a non-scalar config-file stitch-frame time did not produce an invalid-argument exit\n";
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(game_dir / "_hockeymon/config.yaml") << "stitching:\n  stitch_frame_time: \"\"\n";
  if (!exits_with_argument_error(
          argv[1], {"--game-id=malformed-config", "--cfg-file=" + pipeline_config.string()}, game_root)) {
    std::cerr << "FAIL: an explicitly empty config-file stitch-frame time did not produce an invalid-argument exit\n";
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(configured_game_dir / "_hockeymon/config.yaml") << "stitching:\n"
                                                                << "  stitch_frame_time: 00:00:03\n"
                                                                << "hstream_ui:\n"
                                                                << "  stitching_calibration:\n"
                                                                << "    control_points: 750\n"
                                                                << "    status: complete\n"
                                                                << "    invalidation_id: configured-owner\n";
  const int configured_nonzero_exit = run_and_get_exit_code(
      argv[1],
      {"--game-id=configured-game",
       "--cfg-file=" + incomplete_bad_rotation_config.string(),
       "--cfg-file=" + nonstitch_pipeline_config.string(),
       "--cfg-file=" + disabled_stitch_pipeline_config.string(),
       "--cfg-file=" + configured_pipeline_config.string(),
       "--cfg-file=" + unusable_trailing_config.string(),
       "--stitch-frame-time=00:00:07",
       "--clean"},
      game_root);
  if (configured_nonzero_exit != 0) {
    std::cerr
        << "FAIL: clean-only setup did not skip an incomplete bad rotation or globally short-circuit trailing YAML\n";
    fs::remove_all(root);
    return 1;
  }
  YAML::Node configured_after_nonzero = YAML::LoadFile((configured_game_dir / "_hockeymon/config.yaml").string());
  const YAML::Node nonzero_calibration = configured_after_nonzero["hstream_ui"]["stitching_calibration"];
  const std::string nonzero_owner = nonzero_calibration["invalidation_id"].as<std::string>("");
  if (configured_after_nonzero["stitching"]["stitch_frame_time"].as<std::string>("") != "00:00:07" ||
      nonzero_calibration["status"].as<std::string>("") != "pending" ||
      nonzero_calibration["stale_from"].as<std::string>("") != "input" ||
      nonzero_calibration["artifacts_invalidated"].as<bool>(true) || nonzero_owner.empty() ||
      nonzero_owner == "configured-owner") {
    std::cerr << "FAIL: configured-game nonzero CLI override was not persisted and invalidated from input\n"
              << YAML::Dump(configured_after_nonzero) << '\n';
    fs::remove_all(root);
    return 1;
  }
  const int configured_zero_exit = run_and_get_exit_code(
      argv[1],
      {"--game-id=configured-game",
       "--cfg-file=" + configured_pipeline_config.string(),
       "--cfg-file=" + nonstitch_pipeline_config.string(),
       "--cfg-file=" + disabled_stitch_pipeline_config.string(),
       "--cfg-file=" + configured_pipeline_config.string(),
       "--stitch-frame-time=00:00:00",
       "--clean"},
      game_root);
  if (configured_zero_exit != 0) {
    std::cerr << "FAIL: configured-game zero stitch-frame override did not complete clean-only setup\n";
    fs::remove_all(root);
    return 1;
  }
  YAML::Node configured_after_zero = YAML::LoadFile((configured_game_dir / "_hockeymon/config.yaml").string());
  const YAML::Node zero_calibration = configured_after_zero["hstream_ui"]["stitching_calibration"];
  const std::string zero_owner = zero_calibration["invalidation_id"].as<std::string>("");
  if (configured_after_zero["stitching"]["stitch_frame_time"] ||
      zero_calibration["status"].as<std::string>("") != "pending" ||
      zero_calibration["stale_from"].as<std::string>("") != "input" ||
      zero_calibration["artifacts_invalidated"].as<bool>(true) || zero_owner.empty() || zero_owner == nonzero_owner) {
    std::cerr << "FAIL: configured-game zero CLI override was not removed and invalidated from input\n"
              << YAML::Dump(configured_after_zero) << '\n';
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(canonical_zero_game_dir / "_hockeymon/config.yaml") << "stitching:\n"
                                                                    << "  stitch_frame_time: 00:00:00.000\n"
                                                                    << "hstream_ui:\n"
                                                                    << "  stitching_calibration:\n"
                                                                    << "    control_points: 750\n"
                                                                    << "    status: complete\n"
                                                                    << "    invalidation_id: canonical-zero-owner\n";
  const int canonical_zero_exit = run_and_get_exit_code(
      argv[1],
      {"--game-id=canonical-zero-game",
       "--cfg-file=" + configured_pipeline_config.string(),
       "--stitch-frame-time=00:00:00",
       "--clean"},
      game_root);
  if (canonical_zero_exit != 0) {
    std::cerr << "FAIL: explicit default stitch-frame time was not canonicalized successfully\n";
    fs::remove_all(root);
    return 1;
  }
  const YAML::Node canonical_zero_after = YAML::LoadFile((canonical_zero_game_dir / "_hockeymon/config.yaml").string());
  const YAML::Node canonical_zero_stitching = canonical_zero_after["stitching"];
  const YAML::Node canonical_zero_calibration = canonical_zero_after["hstream_ui"]["stitching_calibration"];
  if ((canonical_zero_stitching && canonical_zero_stitching["stitch_frame_time"]) ||
      canonical_zero_calibration["status"].as<std::string>("") != "complete" ||
      canonical_zero_calibration["invalidation_id"].as<std::string>("") != "canonical-zero-owner") {
    std::cerr << "FAIL: explicit default stitch-frame time was not removed without invalidating calibration\n"
              << YAML::Dump(canonical_zero_after) << '\n';
    fs::remove_all(root);
    return 1;
  }
  const int no_eligible_exit = run_and_get_exit_code(
      argv[1],
      {"--game-id=configured-game",
       "--cfg-file=" + nonstitch_pipeline_config.string(),
       "--cfg-file=" + disabled_stitch_pipeline_config.string(),
       "--clean"},
      game_root);
  if (no_eligible_exit == 0 || no_eligible_exit == 127) {
    std::cerr << "FAIL: clean-only setup without an active eligible stitcher was not rejected\n";
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(configured_game_dir / "_hockeymon/config.yaml") << "stitching:\n"
                                                                << "  stitch_frame_time: 00:00:03\n"
                                                                << "hstream_ui:\n"
                                                                << "  stitching_calibration:\n"
                                                                << "    control_points: 750\n"
                                                                << "    status: pending\n"
                                                                << "    stale_from: input\n"
                                                                << "    artifacts_invalidated: false\n"
                                                                << "    invalidation_id: current-owner\n";
  const int superseded_exit = run_and_get_exit_code(
      argv[1],
      {"--game-id=configured-game",
       "--cfg-file=" + nonstitch_pipeline_config.string(),
       "--cfg-file=" + configured_pipeline_config.string(),
       "--stitch-frame-time=00:00:07",
       "--clean",
       "--clean-expected-invalidation-id=stale-owner"},
      game_root);
  if (superseded_exit <= 0 || superseded_exit == 127) {
    std::cerr << "FAIL: a superseded guarded stitch-frame override was not rejected\n";
    fs::remove_all(root);
    return 1;
  }
  const YAML::Node configured_after_superseded =
      YAML::LoadFile((configured_game_dir / "_hockeymon/config.yaml").string());
  const YAML::Node superseded_calibration = configured_after_superseded["hstream_ui"]["stitching_calibration"];
  if (configured_after_superseded["stitching"]["stitch_frame_time"].as<std::string>("") != "00:00:03" ||
      superseded_calibration["status"].as<std::string>("") != "pending" ||
      superseded_calibration["invalidation_id"].as<std::string>("") != "current-owner") {
    std::cerr << "FAIL: a superseded guarded override mutated game-private stitch-frame state\n"
              << YAML::Dump(configured_after_superseded) << '\n';
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(conflict_game_dir / "_hockeymon/config.yaml") << "pipeline:\n"
                                                              << "  application:\n"
                                                              << "    complete-configuration: 1\n"
                                                              << "  hmstitcher:\n"
                                                              << "    enable: 1\n"
                                                              << "hstream_ui:\n"
                                                              << "  stitching_calibration:\n"
                                                              << "    control_points: 750\n"
                                                              << "    status: pending\n"
                                                              << "    stale_from: input\n"
                                                              << "    artifacts_invalidated: true\n"
                                                              << "    invalidation_id: saved-control-points\n";
  if (!exits_with_argument_error(
          argv[1],
          {"--game-id=control-point-conflict", "--cfg-file=" + pipeline_config.string()},
          game_root,
          /*control_points_environment=*/"1500")) {
    std::cerr << "FAIL: a runtime control-point limit conflicting with the pending saved generation was not rejected\n";
    fs::remove_all(root);
    return 1;
  }
  std::ofstream(rotation_zero_config)
      << "application:\n  stage: 0\nprimary-gie: {enable: 0}\n"
         "hmstitcher:\n  enable: 1\n  post-stitch-rotate-degrees: 0\n";
  std::ofstream(rotation_ten_config)
      << "application:\n  stage: 0\nprimary-gie: {enable: 0}\n"
         "hmstitcher:\n  enable: 1\n  post-stitch-rotate-degrees: 10\n";
  if (!exits_with_argument_error(
          argv[1],
          {"--cfg-file=" + rotation_zero_config.string(), "--cfg-file=" + rotation_ten_config.string()},
          game_root)) {
    std::cerr << "FAIL: same-stage stitchers with incompatible output rotations were not rejected\n";
    fs::remove_all(root);
    return 1;
  }
  fs::remove_all(root);
  return 0;
}
