#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

#include "CleanSelectedFramesTest.h"
#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/GameConfig.h"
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

void Test(const fs::path& executable, const fs::path& baseline) {
  std::string pattern = (fs::temp_directory_path() / "amd-clean-XXXXXX").string();
  Check(::mkdtemp(pattern.data()), "Cannot create private game root");
  const fs::path root(pattern), game = root / "games" / "ice", state = game / "_hockeymon", configs = root / "configs";
  auto cleanup = absl::MakeCleanup([&] { fs::remove_all(root); });
  fs::create_directories(state);
  fs::create_directories(configs);
  fs::create_directories(root / "home");
  fs::copy_file(baseline, configs / "baseline.yaml");
  const auto application = configs / "eligible-custom.yaml";
  std::ofstream(application)
      << "application: {complete-configuration: true}\nhmstitcher: {enable: true, one-pass-mode: 1}\n";
  setenv("HOME", (root / "home").c_str(), 1);
  setenv("HM_GAME_DIR", (root / "games").c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
  setenv("HSTREAM_AMD_MIGRAPHX_RUNTIME", "/no-such-migraphx-runtime", 1);
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");

  const auto start = [&](const std::vector<std::string>& flags) {
    std::vector<std::string> args{executable.string(), "-g", "ice"};
    args.insert(args.end(), flags.begin(), flags.end());
    std::vector<char*> argv;
    for (auto& arg : args)
      argv.push_back(arg.data());
    argv.push_back(nullptr);
    const pid_t child = fork();
    Check(child >= 0, "Cannot fork clean worker");
    if (child == 0) {
      fs::current_path(root / "home");
      execv(argv[0], argv.data());
      _exit(127);
    }
    return child;
  };
  const auto exit_code = [](pid_t child) {
    int code;
    Check(waitpid(child, &code, 0) == child && WIFEXITED(code), "Clean worker terminated unexpectedly");
    Check(WEXITSTATUS(code) != 127, "Cannot execute clean worker");
    return WEXITSTATUS(code);
  };
  const auto run = [&](const std::vector<std::string>& flags) { return exit_code(start(flags)) == 0; };
  const auto seam = state / "seam_file.png", left = state / "left.png", path = state / "config.yaml";
  const auto write = [&](const YAML::Node& saved) {
    std::ofstream(path) << saved << '\n';
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  };
  const auto load = [&] { return YAML::LoadFile(path.string()); };
  YAML::Node saved = YAML::Load(
      "game: {stitching: {frame_offsets: {left: 3, right: 0}}}\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input, control_points: 750, frame_count: 3}}\n"
      "stitching: {camera_fov: broken-for-playback}\n");
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const char* const empty_documents[] = {nullptr, "", "# No game overrides\n"};
  for (const std::string mode : {"--clean", "--clean-from-control-points"}) {
    for (const char* document : empty_documents) {
      fs::remove(path);
      if (document)
        std::ofstream(path) << document;
      std::ofstream(seam) << "generated seam";
      std::ofstream(left) << "synchronized input";
      Check(!run({mode, guard}) && fs::exists(seam) && fs::exists(left), "A stale guard admitted cleanup");
      if (document) {
        std::ifstream after(path);
        Check(std::string(std::istreambuf_iterator<char>(after), {}) == document, "Stale guard rewrote config.yaml");
      } else {
        Check(!fs::exists(path), "Stale guard created config.yaml");
      }
      Check(
          run({mode}) && !fs::exists(seam) && fs::exists(left) == (mode == "--clean-from-control-points"),
          "Bundled cleanup failed on a game without private settings: " + mode);
    }
    for (const std::string document : {"settings\n", "[broken]\n", "settings: [\n"}) {
      std::ofstream(path) << document;
      std::ofstream(seam) << "generated seam";
      std::ofstream(left) << "synchronized input";
      Check(!run({mode}) && fs::exists(seam) && fs::exists(left), "Invalid game configuration admitted cleanup");
      std::ifstream after(path);
      Check(std::string(std::istreambuf_iterator<char>(after), {}) == document, "Rejected cleanup rewrote config.yaml");
    }
  }
  Check(hm::cli_test::CheckSelectedCleanup(game, [&](const std::vector<const char*>& flags) {
          return run({flags.begin(), flags.end()});
        }), "Selection replacement must validate the launch sampling before publishing or deleting artifacts");
  const auto empty = YAML::Load("{}");
  auto finished = YAML::Clone(saved);
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["stitching"]["calibration_frame_count"] = 3;
  const std::string new_time = "--stitch-frame-time=00:00:02";
  for (const auto& original : {empty, finished}) {
    for (const auto& option :
         {"pipeline.hmstitcher.calibration_frame_count=bad",
          "hstream_ui.stitching_calibration.control_points=invalid"}) {
      write(original);
      Check(
          !run({"--clean", new_time, "--options=" + std::string(option)}) && fs::exists(seam) && fs::exists(left) &&
              YAML::Dump(load()) == YAML::Dump(original),
          "Invalid sampling setting changed a fresh calibration: " + std::string(option));
    }
    const std::vector<std::string> flags{
        "--clean",
        new_time,
        "--options=pipeline.hmstitcher.calibration-frame-count=7,"
        "stitching.calibration_frame_count=5,hstream_ui.stitching_calibration.control_points=600"};
    for (const auto& [key, value] :
         {std::pair{"HM_MAX_CONTROL_POINTS", "601"}, std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", "5"}}) {
      write(original);
      setenv(key, value, 1);
      Check(
          !run(flags) && fs::exists(seam) && fs::exists(left) && YAML::Dump(load()) == YAML::Dump(original),
          "Conflicting worker sampling changed a fresh calibration: " + std::string(key));
      unsetenv(key);
    }
    write(original);
    Check(run(flags) && !fs::exists(seam), "Fresh calibration could not use explicit launch sampling");
    const auto stamp = load()["hstream_ui"]["stitching_calibration"];
    Check(
        stamp["frame_count"].as<int>() == 7 && stamp["control_points"].as<int>() == 600,
        "Fresh calibration discarded the launch sampling settings");
    std::ofstream(seam) << "regenerated";
    Check(run(flags) && !fs::exists(seam), "The same launch rejected the new generation's saved sampling");
  }
  write(empty);
  setenv("HM_MAX_CONTROL_POINTS", "630", 1);
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "6", 1);
  Check(run({"--clean", new_time}) && !fs::exists(seam), "Fresh calibration could not use environment sampling");
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  const auto environment_stamp = load()["hstream_ui"]["stitching_calibration"];
  Check(
      environment_stamp["frame_count"].as<int>() == 6 && environment_stamp["control_points"].as<int>() == 630,
      "Fresh calibration lost its environment sampling settings");

  const fs::path defaults = root / "home/.config/hstream-ui/defaults.yaml";
  fs::create_directories(defaults.parent_path());
  std::ofstream(defaults) << "stitching: {calibration_frame_count: 8, control_point_limit: 640}\n";
  write(empty);
  Check(run({"--clean", new_time}) && !fs::exists(seam), "Fresh calibration could not inherit capture defaults");
  const auto inherited = load()["hstream_ui"]["stitching_calibration"];
  Check(
      inherited["frame_count"].as<int>() == 8 && inherited["control_points"].as<int>() == 640,
      "Fresh calibration lost its inherited capture defaults");
  fs::remove(defaults);

  enum class StopMethod { kSignal, kRequestStop, kRepresentedRequestStop };
  for (auto method : {StopMethod::kSignal, StopMethod::kRequestStop, StopMethod::kRepresentedRequestStop}) {
    write(saved);
    std::string represented_token;
    if (method == StopMethod::kRepresentedRequestStop) {
      represented_token = Take(hm::game_operation::NewToken());
      auto owner = hm::game_operation::LocalOwner("pipeline", "desktop", represented_token);
      auto admission = Take(hm::game_operation::Mutation(game));
      Check(admission->Claim(owner).ok(), "Cannot claim the recording for the desktop");
      setenv("HSTREAM_GAME_OPERATION_GAME", game.c_str(), 1);
      setenv("HSTREAM_GAME_OPERATION_TOKEN", represented_token.c_str(), 1);
    }
    const auto lock_path = state / ".hstream-stitch.lock";
    const int lock = open(lock_path.c_str(), O_RDWR | O_CLOEXEC);
    Check(lock >= 0 && flock(lock, LOCK_EX) == 0, "Cannot hold the artifact lock");
    const pid_t child = start({"--clean", guard, "--stitch-frame-time=00:00:02"});
    // Wait until the cleaner has opened this exact inode, after claiming the game
    // and installing its handlers. The exec closes its inherited copy of our lock.
    bool waiting = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!waiting && std::chrono::steady_clock::now() < deadline) {
      if (fs::exists(state / "game-operation.yaml"))
        for (const auto& fd : fs::directory_iterator(fs::path("/proc") / std::to_string(child) / "fd")) {
          std::error_code error;
          if (fs::read_symlink(fd.path(), error) == lock_path)
            waiting = true;
        }
      if (!waiting)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    Check(
        waiting && fs::exists(seam) && fs::exists(left) && YAML::Dump(load()) == YAML::Dump(saved),
        "Cleanup changed files before the stop request");
    if (method == StopMethod::kSignal) {
      Check(kill(child, SIGTERM) == 0, "Cannot signal the cleaner");
    } else {
      auto admission = Take(hm::game_operation::Lock::Acquire(game));
      auto owner = Take(admission->Read());
      Check(owner && !owner->cancel_requested, "Expected an active game operation");
      Check(admission->RequestCancel(owner->token, owner->revision).ok(), "Cannot record the desktop stop request");
    }
    close(lock);
    const auto code = exit_code(child);
    Check(
        code == 128 + SIGTERM && fs::exists(seam) && fs::exists(left) && YAML::Dump(load()) == YAML::Dump(saved),
        "Cleanup interrupted while waiting for the artifact lock changed the game or failed to report cancellation");
    auto admission = Take(hm::game_operation::Lock::Acquire(game));
    auto owner = Take(admission->Read());
    if (method == StopMethod::kRepresentedRequestStop) {
      Check(
          owner && owner->token == represented_token && owner->cancel_requested,
          "Cleaner released or changed the desktop's cancelled claim");
      Check(admission->Release(represented_token, owner->revision, true).ok(), "Cannot release the desktop claim");
      unsetenv("HSTREAM_GAME_OPERATION_GAME");
      unsetenv("HSTREAM_GAME_OPERATION_TOKEN");
    } else {
      Check(!owner, "Cancelled standalone cleaner retained its own claim");
    }
  }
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
  auto sampling = YAML::Clone(saved);
  const std::string changed_time = "--stitch-frame-time=-00:00:01.500";
  for (const auto& [name, conflicting] :
       {std::pair{"HM_MAX_CONTROL_POINTS", "751"}, std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", "1"}}) {
    setenv(name, conflicting, 1);
    write(sampling);
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard}, {"--clean-from-control-points"}, {"--clean", guard, changed_time}}) {
      Check(
          !run(flags) && fs::exists(seam) && fs::exists(left) && YAML::Dump(load()) == YAML::Dump(sampling),
          std::string(name) + " conflicted with the pending solve but its state or artifacts changed");
    }
    unsetenv(name);
  }
  setenv("HM_MAX_CONTROL_POINTS", "750", 1);
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
  write(sampling);
  Check(run({"--clean-from-control-points", guard}) && !fs::exists(seam) && fs::exists(left),
        "A matching pending calibration environment blocked clean");
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  for (const char* option : {"--options=hstream_ui.stitching_calibration.control_points=751",
                             "--options=stitching.calibration_frame_count=4"}) {
    write(sampling);
    Check(!run({"--clean", guard, option}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(sampling),
          "A launch sampling override displaced the pending solve");
  }
  const std::string dashed = "pipeline.hmstitcher.calibration-frame-count=";
  const std::string underscored = "pipeline.hmstitcher.calibration_frame_count=";
  const std::string canonical = "stitching.calibration_frame_count=";
  for (const auto& option : {dashed + "4", underscored + "bad", canonical + "3," + dashed + "4",
                             dashed + "bad," + underscored + "3"}) {
    write(sampling);
    Check(!run({"--clean", guard, "--options=" + option}) && fs::exists(seam) && fs::exists(left) &&
              YAML::Dump(load()) == YAML::Dump(sampling),
          "The worker's frame count would reject this pending solve: " + option);
  }
  for (const auto& option : {dashed + "3", underscored + "3", canonical + "4," + underscored + "3",
                             underscored + "bad," + dashed + "3",
                             canonical + "4,hstream_ui.stitching_calibration.frame_count=3",
                             std::string("stitching.control_point_limit=999")}) {
    write(sampling);
    Check(run({"--clean-from-control-points", guard, "--options=" + option}) && !fs::exists(seam) && fs::exists(left),
          "Cleanup rejected an effective worker setting that matches the pending solve: " + option);
  }
  auto canonical_game = YAML::Clone(sampling);
  canonical_game["stitching"]["calibration_frame_count"] = 3;
  canonical_game["hstream_ui"]["stitching_calibration"].remove("frame_count");
  std::ofstream(defaults) << "hstream_ui: {stitching_calibration: {frame_count: 4}}\n"
                          << "pipeline: {hmstitcher: {calibration-frame-count: 5}}\n";
  write(canonical_game);
  Check(run({"--clean", guard}) && !fs::exists(seam),
        "Lower-layer aliases displaced the worker's canonical saved frame count");
  fs::remove(defaults);
  auto legacy_sampling = YAML::Clone(canonical_game);
  legacy_sampling["stitching"]["control_point_limit"] = 400;
  legacy_sampling["hstream_ui"]["stitching_calibration"].remove("control_points");
  for (const char* scope : {"--clean", "--clean-from-control-points"}) {
    write(legacy_sampling);
    const auto before = YAML::Dump(load());
    Check(!run({scope, guard, "--options=stitching.control_point_limit=401"}) && fs::exists(seam) &&
              YAML::Dump(load()) == before,
          "Cleanup displaced a legacy capture's canonical control-point limit");
    setenv("HM_MAX_CONTROL_POINTS", "401", 1);
    Check(!run({scope, guard}) && fs::exists(seam) && YAML::Dump(load()) == before,
          "Cleanup allowed the worker environment to displace a legacy capture's control-point limit");
    unsetenv("HM_MAX_CONTROL_POINTS");
    Check(run({scope, guard}) && !fs::exists(seam), "Cleanup rejected a matching legacy control-point limit");
  }
  legacy_sampling["hstream_ui"]["stitching_calibration"]["control_points"] = "invalid";
  write(legacy_sampling);
  Check(!run({"--clean", guard}) && fs::exists(seam), "A canonical limit hid an invalid saved control-point stamp");
  auto unrepresentable = YAML::Clone(sampling);
  unrepresentable["hstream_ui"]["stitching_calibration"]["control_points"] = "2147483648";
  write(unrepresentable);
  Check(!run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(unrepresentable),
        "Cleanup accepted a control-point limit beyond the worker's integer range");
  auto malformed = YAML::Clone(sampling);
  malformed["hstream_ui"]["stitching_calibration"].remove("control_points");
  write(malformed);
  Check(!run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(malformed),
        "Cleanup admitted a pending generation without its saved control-point limit");
  const std::string stamp_option = "--options=hstream_ui.stitching_calibration.";
  for (const char* contradiction : {"status=complete", "invalidation_id=other", "artifacts_invalidated=true"}) {
    write(saved);
    Check(
        !run({"--clean", guard, stamp_option + contradiction}) && fs::exists(seam) && fs::exists(left) &&
            YAML::Dump(load()) == YAML::Dump(saved),
        std::string("An explicit cleanup override contradicted the pending game: ") + contradiction);
  }
  write(saved);
  Check(run({"--clean", guard, stamp_option + "artifacts_invalidated=0"}) && !fs::exists(seam),
        "An equivalent explicit cleanup mark blocked the pending generation");
  auto precleaned = YAML::Clone(saved);
  precleaned["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  write(precleaned);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(precleaned),
      "Repeated guarded cleanup deleted an artifact produced after invalidation");

  auto reserved = YAML::Clone(saved);
  auto reservation = reserved["hstream_ui"]["stitching_calibration"];
  reservation["control_points"] = 750;
  reservation["frame_count"] = 4;
  auto claim = reservation["backend_generation"];
  claim["invalidation_id"] = "solve";
  claim["stitch_frame_time"] = "00:00:07";
  const auto overlay = configs / "runtime-settings.yaml";
  auto clock = YAML::Clone(reserved);
  auto clock_claim = clock["hstream_ui"]["stitching_calibration"]["backend_generation"];
  clock_claim["stitch_frame_time"] = "00:00:00";
  clock_claim["playback_start_ns"] = 8000000000ULL;
  std::ofstream(overlay) << "playback: {start_seconds: 15}\n";
  const std::string start_overlay = "--settings-overlay=" + overlay.string();
  const std::string wrong_start = "--start-time=15";
  const std::string start_option = "--options=playback.start_seconds=15";
  for (const auto& reference : {"00:00:00", "-00:00:01"}) {
    clock_claim["stitch_frame_time"] = reference;
    write(clock);
    const auto before = YAML::Dump(clock) + "\n# Preserve the capture and its artifacts\n";
    std::ofstream(path) << before;
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard, wrong_start},
             {"--clean", guard, start_option},
             {"--clean", start_overlay},
             {"--clean-from-control-points", wrong_start}}) {
      Check(!run(flags) && fs::exists(seam) && fs::exists(left), "A conflicting playback start deleted capture inputs");
      std::ifstream input(path);
      Check(
          std::string(std::istreambuf_iterator<char>(input), {}) == before,
          "Refused playback start changed the capture");
    }
    Check(
        run({"--clean", guard, start_option, "--start-time=00:00:08.000"}) && !fs::exists(seam),
        "Dedicated playback start did not take precedence over its options setting");
  }
  write(clock);
  Check(
      run({"--clean", guard, "--options=playback.start_seconds=8.0"}) && !fs::exists(seam),
      "Equivalent playback start did not resume the reserved capture");
  write(clock);
  std::ofstream(defaults) << "playback: {start_seconds: 15}\n";
  Check(run({"--clean", guard}) && !fs::exists(seam), "Inherited playback start displaced the capture clock");
  fs::remove(defaults);
  write(clock);
  Check(
      run({"--clean", "--stitch-frame-time=00:00:09", wrong_start}) && !fs::exists(seam),
      "A successor capture could not select a new playback start");
  clock["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  write(clock);
  Check(run({"--clean", guard, wrong_start}) && !fs::exists(seam), "A single end-relative frame used playback start");
  clock["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
  clock_claim["stitch_frame_time"] = "00:00:07";
  write(clock);
  Check(run({"--clean", guard, start_option}) && !fs::exists(seam), "Forward reference used playback start");
  clock_claim["stitch_frame_time"] = "00:00:00";
  clock_claim.remove("playback_start_ns");
  write(clock);
  Check(run({"--clean", guard, wrong_start}) && !fs::exists(seam), "Cleanup required a legacy capture to bind a start");
  // A pending solve may have no backend reservation yet. Its original reference still controls cleanup.
  std::ofstream(defaults) << "stitching: {stitch_frame_time: '00:00:06'}\n";
  for (bool private_time : {false, true}) {
    auto unbound = YAML::Clone(saved);
    if (private_time)
      unbound["stitching"]["stitch_frame_time"] = "00:00:02";
    const std::string equivalent = private_time ? "00:00:02.000" : "00:00:06.000";
    for (bool use_overlay : {false, true}) {
      const auto option = [&](const std::string& time) {
        if (!use_overlay)
          return "--options=stitching.stitch_frame_time=" + time;
        std::ofstream(overlay) << "stitching: {stitch_frame_time: '" << time << "'}\n";
        return "--settings-overlay=" + overlay.string();
      };
      write(unbound);
      const auto before = YAML::Dump(unbound) + "\n# Preserve the pending capture on refusal\n";
      std::ofstream(path) << before;
      Check(
          !run({"--clean", guard, option("00:00:08")}) && fs::exists(seam) && fs::exists(left),
          "Cleanup admitted a different launch reference before capture reservation");
      std::ifstream after(path);
      Check(
          std::string(std::istreambuf_iterator<char>(after), {}) == before,
          "Refusing an unreserved reference override changed the private document");
      Check(
          run({"--clean", guard, option(equivalent)}) && !fs::exists(seam),
          "Cleanup refused the pending capture's equivalent private or inherited reference");
      auto saved_time = load()["stitching"]["stitch_frame_time"];
      Check(
          private_time ? saved_time.as<std::string>() == "00:00:02" : !saved_time,
          "An equivalent launch reference changed the pending capture's saved preference");
    }
  }
  fs::remove(defaults);
  std::ofstream(overlay) << "stitching: {stitch_frame_time: '00:00:08'}\n";
  for (const std::string& option :
       {std::string("--options=stitching.stitch_frame_time=00:00:08"), "--settings-overlay=" + overlay.string()}) {
    write(reserved);
    Check(
        !run({"--clean", guard, option}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(reserved),
        "A launch setting conflicted with the reserved reference but cleanup deleted its artifacts");
  }
  auto inconsistent = YAML::Clone(reserved);
  inconsistent["stitching"]["stitch_frame_time"] = "00:00:08";
  write(inconsistent);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(inconsistent),
      "Cleanup admitted a private preference that disagreed with its reserved reference");
  write(reserved);
  Check(
      run({"--clean", guard}) && !fs::exists(seam) && !load()["stitching"]["stitch_frame_time"],
      "An inherited default displaced the compact game's reserved reference");
  write(reserved);
  Check(
      run({"--clean",
           guard,
           "--settings-overlay=" + overlay.string(),
           "--options=stitching.stitch_frame_time=00:00:07.000"}) &&
          !fs::exists(seam) && !load()["stitching"]["stitch_frame_time"],
      "Cleanup rejected an equivalent reference supplied above the settings overlay");

  auto abandoned = YAML::Clone(precleaned);
  abandoned["rink"]["stitched_output_pending_generation"] = "old-interrupted-output";
  abandoned["stitching"]["stitch_frame_time"] = "00:00:02";
  auto previous = abandoned["hstream_ui"]["stitching_calibration"];
  previous["backend_generation"]["invalidation_id"] = "solve";
  previous["backend_generation"]["stitch_frame_time"] = "00:00:02";
  previous["stale_from"] = "features";
  previous["control_points"] = 734;
  previous["frame_count"] = 3;
  write(abandoned);
  Check(
      !run({"--clean", guard, changed_time}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(abandoned),
      "A guarded command moved a reserved calibration reference");
  Check(
      run({"--clean", changed_time}) && !fs::exists(seam) && !fs::exists(left),
      "Deliberate reference change failed to restart after the interrupted solve");
  const auto restarted = load();
  const auto stamp = restarted["hstream_ui"]["stitching_calibration"];
  Check(
      restarted["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500" &&
          !restarted["rink"]["stitched_output_pending_generation"] &&
          !stamp["invalidation_id"].as<std::string>().empty() &&
          stamp["invalidation_id"].as<std::string>() != "solve" && stamp["status"].as<std::string>() == "pending" &&
          stamp["rink_mask_status"].as<std::string>() == "pending" &&
          stamp["stale_from"].as<std::string>() == "input" && stamp["frame_count"].as<int>() == 3 &&
          stamp["control_points"].as<int>() == 734,
      "Restart lost its signed reference, sampling controls or new owner");
  std::ofstream(seam) << "new generation";
  Check(
      !run({"--clean", guard, changed_time}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(restarted),
      "Obsolete owner reentered the restarted calibration");

  auto active = YAML::Clone(saved);
  active["rink"]["stitched_output_pending_generation"] = "active-output";
  active["rink"]["stitched_output_pending_authorization_id"] = "live";
  active["rink"]["stitched_output_pending_owner_process"] = Take(st::current_live_stitched_output_owner_process());
  write(active);
  Check(
      !run({"--clean", changed_time}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(active),
      "A new reference superseded a live output authorization");

  auto legacy = YAML::Clone(saved);
  legacy["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  write(legacy);
  setenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1", 1);
  const bool interrupted = run({"--clean-from-control-points", guard, changed_time});
  unsetenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME");
  Check(
      !interrupted && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(legacy),
      "An interrupted reference edit deleted artifacts or changed the private generation");
  Check(
      run({"--clean-from-control-points", guard, changed_time}) && !fs::exists(seam) && fs::exists(left) &&
          load()["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
          load()["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
      "Editing a completed unreserved reference must start a new calibration generation");
  std::ofstream(seam) << "new seam";
  Check(!run({"--clean", guard}) && fs::exists(seam), "The previous generation must leave the new seam in place");
  Check(
      run({"--clean", "--stitch-frame-time=00:00:00.000"}) && !load()["stitching"]["stitch_frame_time"],
      "A reference equal to the baseline was left in game preferences");

  auto completed = YAML::Clone(legacy);
  completed["stitching"]["stitch_frame_time"] = "00:00:02";
  auto capture = completed["hstream_ui"]["stitching_calibration"]["backend_generation"];
  capture["invalidation_id"] = "solve";
  capture["stitch_frame_time"] = "00:00:02";
  write(completed);
  Check(run({"--clean", guard, changed_time}) && !fs::exists(seam), "Completed capture edit failed");
  const auto next = load();
  Check(
      next["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
          next["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
      "Editing a completed capture reused its source generation");

  auto interrupted_output = YAML::Clone(completed);
  interrupted_output["rink"]["stitched_output_pending_generation"] = "interrupted";
  const auto verify_refusal = [&](const YAML::Node& fixture, const std::string& guard_flag) {
    write(fixture);
    std::ofstream(path, std::ios::app) << "# Preserve the private document on rejection\n";
    const auto bytes = [&] {
      std::ifstream in(path);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto before = bytes();
    return !run({"--clean", guard_flag, changed_time}) && fs::exists(seam) && fs::exists(left) && bytes() == before;
  };
  Check(
      verify_refusal(interrupted_output, "--clean-expected-invalidation-id=stale"),
      "Stale reference edit published legacy output recovery");
  auto live_output = YAML::Clone(interrupted_output);
  live_output["rink"]["stitched_output_pending_authorization_id"] = "live";
  live_output["rink"]["stitched_output_pending_owner_process"] = Take(st::current_live_stitched_output_owner_process());
  Check(verify_refusal(live_output, guard), "Completed capture edit superseded a live output authorization");
  write(interrupted_output);
  Check(
      run({"--clean", guard, changed_time}) && !fs::exists(seam),
      "Guarded completed capture edit could not recover an interrupted legacy output");
  const auto recovered = load();
  Check(
      !recovered["rink"]["stitched_output_pending_generation"] &&
          recovered["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
          recovered["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
      "Legacy output recovery lost the reference edit or its successor");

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
  saved["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  saved["stitching"]["calibration_frame_selection"] = hm::cli_test::Selected(game);
  write(saved);
  Check(
      run({"--clean", "--clean-from-control-points", guard}) && !fs::exists(seam) && fs::exists(left) &&
          load()["stitching"]["calibration_frame_selection"],
      "Full clean discarded selected frame inputs");

  for (const bool wrapped : {false, true}) {
    auto retained = YAML::Clone(saved);
    retained["stitching"]["calibration_frame_selection"] = hm::cli_test::Selected(game, wrapped);
    const std::string original = wrapped ? "-00:00:01.000" : "00:00:05.000";
    write(retained);
    Check(
        run({"--clean", guard}) && !fs::exists(seam) && fs::exists(left) && !load()["stitching"]["stitch_frame_time"],
        "An inherited default displaced the promoted scan reference");
    for (const std::string option :
         {"--stitch-frame-time=", "--options=stitching.stitch_frame_time=", "--settings-overlay="}) {
      const auto flag = [&](const std::string& time) {
        if (option != "--settings-overlay=")
          return option + time;
        std::ofstream(overlay) << "stitching: {stitch_frame_time: '" << time << "'}\n";
        return option + overlay.string();
      };
      write(retained);
      Check(
          !run({"--clean", flag("00:00:00"), guard}) && fs::exists(seam) && fs::exists(left) &&
              YAML::Dump(load()) == YAML::Dump(retained),
          option + " displaced the frozen scan reference");
      Check(run({"--clean", flag(original), guard}), option + " rejected the equivalent scan reference");
      const auto after = load();
      Check(!fs::exists(seam) && fs::exists(left), "Equivalent scan reference cleaned its synchronized inputs");
      Check(!after["stitching"]["stitch_frame_time"], "Equivalent scan reference created a private preference");
      Check(
          Take(st::player_frame_selection_fingerprint(after)) == Take(st::player_frame_selection_fingerprint(retained)),
          "Equivalent scan reference changed the contents of the retained plan");
    }
  }
  auto counted = YAML::Clone(saved);
  counted["stitching"]["manual_control_points"] = "saved-edits";
  counted["hstream_ui"]["stitching_calibration"]["match_snapshot"] = "saved-match";
  write(counted);
  const std::string count = "--options=pipeline.hmstitcher.calibration-frame-count=2";
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
  Check(
      !run({"--clean", guard, changed_time, count}) && fs::exists(seam) && YAML::Dump(load()) == YAML::Dump(counted),
      "A conflicting worker count replaced a promoted frame selection");
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "2", 1);
  Check(
      !run({"--clean", changed_time, count, "--clean-expected-invalidation-id=stale"}) && fs::exists(seam) &&
          YAML::Dump(load()) == YAML::Dump(counted),
      "A stale count and reference edit released retained frames or matches");
  Check(
      run({"--clean", guard, changed_time, count}) && !fs::exists(left) && !fs::exists(seam),
      "Explicit count and reference changes did not release selected frames");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  const auto replaced = load();
  Check(
      !replaced["stitching"]["calibration_frame_selection"] && !replaced["stitching"]["manual_control_points"] &&
          !replaced["hstream_ui"]["stitching_calibration"]["match_snapshot"] &&
          replaced["stitching"]["calibration_frame_count"].as<int>() == 2 &&
          replaced["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500" &&
          replaced["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() == "solve",
      "Count replacement split the retained edits, reference and invalidation owner");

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
