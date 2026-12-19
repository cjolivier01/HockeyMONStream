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
#include <tuple>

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
  const fs::path root(pattern), game = root / "games" / "ice", state = game / "_hockeymon";
  const fs::path configs = root / "config-root";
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

  // With `capture`, the worker's two streams go to <capture>.out and <capture>.err.
  const auto start = [&](const std::vector<std::string>& flags, const fs::path& capture = {}) {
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
      if (!capture.empty()) {
        const int out = ::open((capture.string() + ".out").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        const int err = ::open((capture.string() + ".err").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out < 0 || err < 0 || ::dup2(out, STDOUT_FILENO) < 0 || ::dup2(err, STDERR_FILENO) < 0)
          _exit(126);
      }
      execv(argv[0], argv.data());
      _exit(127);
    }
    return child;
  };
  const auto stream = [](const fs::path& capture, const char* suffix) {
    std::ifstream in(capture.string() + suffix);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  const auto exit_code = [](pid_t child) {
    int code;
    Check(waitpid(child, &code, 0) == child && WIFEXITED(code), "Clean worker terminated unexpectedly");
    Check(WEXITSTATUS(code) != 127, "Cannot execute clean worker");
    return WEXITSTATUS(code);
  };
  const auto run = [&](const std::vector<std::string>& flags) { return exit_code(start(flags)) == 0; };
  const auto seam = state / "seam_file.png", left = state / "left.png", path = state / "config.yaml";
  // The file write() makes of a document ends in a comment, which a cleaner that wrote the same
  // settings again would not keep: unchanged() holds a refusal to the file's bytes.
  const auto as_saved = [](const YAML::Node& saved) { return YAML::Dump(saved) + "\n# as the test saved it\n"; };
  const auto write = [&](const YAML::Node& saved) {
    std::ofstream(path) << as_saved(saved);
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  };
  const auto load = [&] { return YAML::LoadFile(path.string()); };
  const auto unchanged = [&](const YAML::Node& saved) {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {}) == as_saved(saved);
  };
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
      Check(document || !fs::exists(path), "Cleanup created config.yaml for a game without private settings");
    }
  }
  const auto times = [](const std::string& text, const std::string& what) {
    size_t count = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
      ++count;
    return count;
  };
  // A command line that is no valid cleanup selects its runtime before it reports anything, as it
  // always did, whether or not it names a cleanup. The runtime this test names does not exist, so
  // neither --help nor an unknown option gets further: the one thing printed is that failure, in
  // one line, and nothing is removed.
  for (const std::vector<std::string>& flags : std::vector<std::vector<std::string>>{
           {"--help"},
           {"--no-such-option"},
           {"--clean", "--help"},
           {"--clean", "--no-such-option"},
           // The last game id wins here, and an empty one names no game to clean.
           {"--clean", "--game-id="}}) {
    const std::string line = flags.size() == 1 ? flags[0] : flags[0] + " " + flags[1];
    const fs::path capture = root / "before-runtime";
    write(saved);
    Check(
        exit_code(start(flags, capture)) == 78 && fs::exists(seam) && fs::exists(left),
        "A command line that is no valid cleanup parsed its options before selecting a runtime: " + line);
    const std::string printed = stream(capture, ".err");
    Check(
        stream(capture, ".out").empty() && printed.rfind("hstream-cli runtime setup failed", 0) == 0 &&
            times(printed, "\n") == 1 && printed.back() == '\n',
        "A command line that is no valid cleanup reported something besides the runtime failure: " + line + ": " +
            printed);
  }
  // A valid launch that names no cleanup is none: it selects its runtime and removes nothing.
  write(saved);
  Check(
      exit_code(start({"--enable-sinks=FAKE"})) == 78 && fs::exists(seam) && fs::exists(left),
      "A launch that names no cleanup skipped the runtime selection or cleaned");
  // With no runtime named the same two reach GLib's parser, once each: the usage for one and one
  // refusal for the other.
  unsetenv("HSTREAM_AMD_VA_RUNTIME");
  unsetenv("HSTREAM_AMD_MIGRAPHX_RUNTIME");
  const fs::path help_capture = root / "help", unknown_capture = root / "unknown";
  const int help = exit_code(start({"--help"}, help_capture));
  const int unknown = exit_code(start({"--no-such-option"}, unknown_capture));
  setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
  setenv("HSTREAM_AMD_MIGRAPHX_RUNTIME", "/no-such-migraphx-runtime", 1);
  Check(
      help == 0 && stream(help_capture, ".out").rfind("Usage:", 0) == 0 &&
          times(stream(help_capture, ".err"), "Unknown option") == 0,
      "--help did not print the usage alone and succeed: " + std::to_string(help));
  Check(
      times(stream(help_capture, ".out"), "--clean ") == 1 &&
          times(stream(help_capture, ".out"), "--clean-from-control-points ") == 1,
      "--help does not list the two cleanup flags");
  Check(
      unknown == 1 && stream(unknown_capture, ".out").empty() &&
          times(stream(unknown_capture, ".err"), "Unknown option --no-such-option") == 1,
      "An unknown option was not refused by the parser, once: " + std::to_string(unknown));
  const auto launcher = [&](const std::vector<const char*>& flags) { return run({flags.begin(), flags.end()}); };
  Check(
      hm::cli_test::CheckFlagValues(game, launcher),
      "A flag spelled with a value must name the same cleanup, without a runtime");
  Check(
      hm::cli_test::CheckLiveAuthorization(game, launcher),
      "A live stitched-output authorization must stop every cleanup with the game as it was");
  Check(
      hm::cli_test::CheckInterruptedEdit(game, launcher), "A reference edit that is not published must remove nothing");
  Check(
      hm::cli_test::CheckUnreadableReference(game, launcher),
      "A saved or inherited reference that no parser takes must stop a reference edit");
  Check(
      hm::cli_test::CheckGuardOnFinishedCalibration(game, launcher),
      "A guard on a finished calibration must stop a cleanup that edits no reference");
  Check(
      hm::cli_test::CheckReservedReferenceEdit(game, launcher),
      "A guarded reference edit must not move a reserved capture's reference");
  Check(
      hm::cli_test::CheckSelectedCleanup(game, launcher),
      "Selection replacement must validate the launch sampling before publishing or deleting artifacts");
  Check(
      hm::cli_test::CheckConfigurationMustBeMap(game, launcher),
      "A configuration that is not a map must be refused before anything is removed");
  Check(
      hm::cli_test::CheckFreshSampling(game, launcher),
      "A reference edit must stamp the launch's sampling and refuse what the worker would");
  Check(
      hm::cli_test::CheckNoSettingsCreated(game, launcher),
      "A cleanup must not create settings for a game that has none");
  Check(
      hm::cli_test::CheckBaselineFrameCount(game, launcher),
      "The frame count a stamp leaves out must be the one in the baseline file");
  Check(
      hm::cli_test::CheckInheritedReference(game, launcher),
      "A reference edit must be measured against the reference the game inherits");
  Check(hm::cli_test::CheckEmptyWorkerVariables(game, launcher), "An empty worker variable must be no setting");
  Check(
      hm::cli_test::CheckWorkerGuard(game, launcher),
      "The worker's guard variable must agree with the command line's guard, or be empty");
  Check(
      hm::cli_test::CheckMalformedSampling(game, launcher),
      "A worker variable or a recorded value that is no count must stop a cleanup that reads it");
  Check(
      hm::cli_test::CheckStampOptions(game, launcher),
      "A launch option must not contradict the pending stamp's own keys");
  Check(
      hm::cli_test::CheckReservedPlaybackStart(game, launcher),
      "A reserved capture's playback start must bind only a launch that names one");
  Check(
      hm::cli_test::CheckStageOwnsCleanup(game, launcher),
      "A complete stage with its stitcher on must own the cleanup");
  Check(hm::cli_test::CheckStampKept(game, launcher), "A cleanup must leave a stamp it does not edit as it was");
  const fs::path defaults = root / "home/.config/hstream-ui/defaults.yaml";
  fs::create_directories(defaults.parent_path());

  // A force release is the desktop's Review ownership action: the claim goes and a record of
  // the release stays, which the configuration lock refuses. A plain release leaves no record,
  // so only the check under the locks sees it. Neither is a stop request: the cleaner reports
  // a failure, not a cancellation. So it does when another operation has claimed the game after
  // such a release, and when the game's settings were saved again while it waited with the ones
  // it had loaded.
  enum class StopMethod {
    kSignal,
    kInterrupt,
    kRequestStop,
    kRepresentedRequestStop,
    kForceRelease,
    kRelease,
    kTakenOver,
    kSettingsSaved
  };
  // Each with a reference edit, whose publication is the cleaner's first write, and without one,
  // where the first write is the deletion.
  struct Stop {
    StopMethod method;
    bool edit;
  };
  std::vector<Stop> stops;
  for (auto method :
       {StopMethod::kSignal,
        StopMethod::kInterrupt,
        StopMethod::kRequestStop,
        StopMethod::kRepresentedRequestStop,
        StopMethod::kForceRelease,
        StopMethod::kRelease,
        StopMethod::kTakenOver,
        StopMethod::kSettingsSaved})
    for (const bool edit : {true, false})
      stops.push_back({method, edit});
  for (const auto& [method, edit] : stops) {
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
    std::vector<std::string> stopped{"--clean", guard};
    if (edit)
      stopped.push_back("--stitch-frame-time=00:00:02");
    const pid_t child = start(stopped);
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
        waiting && fs::exists(seam) && fs::exists(left) && unchanged(saved),
        "Cleanup changed files before the stop request");
    fs::path tombstone;
    std::string taken_over;
    YAML::Node expected = YAML::Clone(saved);
    // A termination, or the interrupt a terminal sends: the cleaner handles both.
    const int signal_sent = method == StopMethod::kInterrupt ? SIGINT : SIGTERM;
    if (method == StopMethod::kSignal || method == StopMethod::kInterrupt) {
      Check(kill(child, signal_sent) == 0, "Cannot signal the cleaner");
    } else if (method == StopMethod::kSettingsSaved) {
      expected["rink"]["name"] = "saved while the cleaner waited";
      write(expected);
    } else {
      auto admission = Take(hm::game_operation::Lock::Acquire(game));
      auto owner = Take(admission->Read());
      Check(owner && !owner->cancel_requested, "Expected an active game operation");
      if (method == StopMethod::kForceRelease) {
        Check(
            admission->Recover(owner->token, owner->revision, /*force=*/true, "test").ok(),
            "Cannot force-release the cleaner's claim");
        tombstone = state / ("game-operation-revoked-" + owner->token + ".yaml");
        Check(fs::exists(tombstone), "A force release left no record");
      } else if (method == StopMethod::kRelease || method == StopMethod::kTakenOver) {
        Check(admission->Release(owner->token, owner->revision, true).ok(), "Cannot release the cleaner's claim");
        if (method == StopMethod::kTakenOver) {
          taken_over = Take(hm::game_operation::NewToken());
          auto other = hm::game_operation::LocalOwner("pipeline", "another-run", taken_over);
          Check(admission->Claim(other).ok(), "Cannot claim the game for another operation");
        }
      } else {
        Check(admission->RequestCancel(owner->token, owner->revision).ok(), "Cannot record the desktop stop request");
      }
    }
    close(lock);
    const auto code = exit_code(child);
    const bool refused = method == StopMethod::kForceRelease || method == StopMethod::kRelease ||
        method == StopMethod::kTakenOver || method == StopMethod::kSettingsSaved;
    Check(
        code == (refused ? 1 : 128 + signal_sent) && fs::exists(seam) && fs::exists(left) && unchanged(expected),
        "Cleanup stopped while waiting for the artifact lock changed the game or reported the wrong outcome");
    if (!tombstone.empty())
      fs::remove(tombstone);
    auto admission = Take(hm::game_operation::Lock::Acquire(game));
    auto owner = Take(admission->Read());
    if (method == StopMethod::kRepresentedRequestStop) {
      Check(
          owner && owner->token == represented_token && owner->cancel_requested,
          "Cleaner released or changed the desktop's cancelled claim");
      Check(admission->Release(represented_token, owner->revision, true).ok(), "Cannot release the desktop claim");
      unsetenv("HSTREAM_GAME_OPERATION_GAME");
      unsetenv("HSTREAM_GAME_OPERATION_TOKEN");
    } else if (method == StopMethod::kTakenOver) {
      Check(owner && owner->token == taken_over, "Cleaner released or changed another operation's claim");
      Check(admission->Release(taken_over, owner->revision, true).ok(), "Cannot release the other operation's claim");
    } else {
      Check(!owner, "Stopped standalone cleaner retained or replaced a claim");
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
  // The cleanup reports its time with its scope, as the NVIDIA cleaner does, and says how many
  // files of which scope it removed. One that finds nothing to remove says nothing.
  for (const auto& [mode, scope, removed] :
       {std::tuple{"--clean", " detail=all\n", "Removed 2 stitch artifact file(s) from \""},
        std::tuple{
            "--clean-from-control-points",
            " detail=control-points\n",
            "Removed 1 control-point-dependent stitch artifact file(s) from \""}}) {
    const fs::path capture = root / "scope";
    write(saved);
    Check(exit_code(start({mode}, capture)) == 0, std::string("Cleanup failed while its report was read: ") + mode);
    const std::string printed = stream(capture, ".out");
    Check(
        times(printed, "HSTREAM_TIMING scope=calibration step=invalidate ms=") == 1 && times(printed, scope) == 1,
        std::string("Cleanup did not report its time with its scope: ") + mode);
    Check(times(printed, removed) == 1, std::string("Cleanup did not say what it removed: ") + mode);
    Check(
        exit_code(start({mode}, capture)) == 0 && times(stream(capture, ".out"), "Removed ") == 0,
        std::string("A cleanup with nothing to remove said that it removed files: ") + mode);
  }
  const std::string changed_time = "--stitch-frame-time=-00:00:01.500";
  Check(
      hm::cli_test::CheckPendingSampling(game, launcher),
      "Launch sampling that contradicts a pending solve must leave it as it was");
  Check(
      hm::cli_test::CheckUnrecordedSampling(game, launcher),
      "A cleanup without an owner compares only what a pending solve records, and one with an owner both values");
  const std::string stamp_option = "--options=hstream_ui.stitching_calibration.";
  for (const char* contradiction : {"status=complete", "invalidation_id=other", "artifacts_invalidated=true"}) {
    write(saved);
    Check(
        !run({"--clean", guard, stamp_option + contradiction}) && fs::exists(seam) && fs::exists(left) &&
            unchanged(saved),
        std::string("An explicit cleanup override contradicted the pending game: ") + contradiction);
  }
  write(saved);
  Check(
      run({"--clean", guard, stamp_option + "artifacts_invalidated=0"}) && !fs::exists(seam),
      "An equivalent explicit cleanup mark blocked the pending generation");
  auto precleaned = YAML::Clone(saved);
  precleaned["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  write(precleaned);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && unchanged(precleaned),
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
        !run({"--clean", guard, option}) && fs::exists(seam) && unchanged(reserved),
        "A launch setting conflicted with the reserved reference but cleanup deleted its artifacts");
  }
  auto inconsistent = YAML::Clone(reserved);
  inconsistent["stitching"]["stitch_frame_time"] = "00:00:08";
  write(inconsistent);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && unchanged(inconsistent),
      "Cleanup admitted a private preference that disagreed with its reserved reference");
  write(reserved);
  Check(
      run({"--clean", guard}) && !fs::exists(seam) && !load()["stitching"]["stitch_frame_time"],
      "An inherited default displaced the compact game's reserved reference");
  write(reserved);
  Check(
      run(
          {"--clean",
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
      !run({"--clean", guard, changed_time}) && fs::exists(seam) && unchanged(abandoned),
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
  write(restarted);
  std::ofstream(seam) << "new generation";
  Check(
      !run({"--clean", guard, changed_time}) && fs::exists(seam) && unchanged(restarted),
      "Obsolete owner reentered the restarted calibration");

  auto active = YAML::Clone(saved);
  active["rink"]["stitched_output_pending_generation"] = "active-output";
  active["rink"]["stitched_output_pending_authorization_id"] = "live";
  active["rink"]["stitched_output_pending_owner_process"] = Take(st::current_live_stitched_output_owner_process());
  write(active);
  Check(
      !run({"--clean", changed_time}) && fs::exists(seam) && unchanged(active),
      "A new reference superseded a live output authorization");

  auto legacy = YAML::Clone(saved);
  legacy["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  write(legacy);
  setenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1", 1);
  const bool interrupted = run({"--clean-from-control-points", guard, changed_time});
  unsetenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME");
  Check(
      !interrupted && fs::exists(seam) && unchanged(legacy),
      "An interrupted reference edit deleted artifacts or changed the private generation");
  Check(
      run({"--clean-from-control-points", guard, changed_time}) && !fs::exists(seam) && fs::exists(left) &&
          load()["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
          load()["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
      "Editing a completed unreserved reference must start a new calibration generation");
  const auto successor = load();
  write(successor);
  std::ofstream(seam) << "new seam";
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && unchanged(successor),
      "The previous generation must leave the new seam and the new generation's settings in place");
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
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "other", 1);
  Check(
      !run({"--clean", guard}) && fs::exists(seam) && unchanged(edited),
      "Conflicting environment and CLI guards changed the saved view");
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  Check(
      hm::cli_test::CheckGuardedReframeCleanup(game, launcher),
      "Only the current cleanup generation can cancel a pending view edit");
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
          !run({"--clean", flag("00:00:00"), guard}) && fs::exists(seam) && fs::exists(left) && unchanged(retained),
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
      !run({"--clean", guard, changed_time, count}) && fs::exists(seam) && unchanged(counted),
      "A conflicting worker count replaced a promoted frame selection");
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "2", 1);
  Check(
      !run({"--clean", changed_time, count, "--clean-expected-invalidation-id=stale"}) && fs::exists(seam) &&
          unchanged(counted),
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
  Check(
      !run({"--clean", "-c", incomplete.string()}) && fs::exists(seam) && unchanged(saved),
      "Incomplete config owned cleanup");
  Check(
      run({"--clean", "-c", incomplete.string(), "-c", application.string()}) && !fs::exists(seam),
      "An incomplete stage hid the eligible cleanup stage");
  // Only a YAML file is an application: one with another extension is passed by unread, and the
  // short extension names an application as the long one does.
  const auto other = configs / "inference.txt", short_name = configs / "eligible.yml";
  std::ofstream(other) << "[property]\nnot: [an application\n";
  fs::copy_file(application, short_name);
  write(saved);
  Check(
      run({"--clean", "-c", other.string(), "-c", application.string()}) && !fs::exists(seam),
      "A -c file that is no YAML application stopped the cleanup");
  write(saved);
  Check(run({"--clean", "-c", short_name.string()}) && !fs::exists(seam), "A .yml application did not own cleanup");
  // A complete stage whose stitcher is off owns no cleanup.
  const auto unowned = configs / "stitcher-off.yaml";
  std::ofstream(unowned) << "application: {complete-configuration: 1}\nhmstitcher: {enable: 0}\n";
  write(saved);
  Check(
      !run({"--clean", "-c", unowned.string()}) && fs::exists(seam) && unchanged(saved),
      "A stage whose stitcher is off owned cleanup");

  write(saved);
  const auto token = Take(hm::game_operation::NewToken());
  {
    auto lock = Take(hm::game_operation::Mutation(game));
    auto owner = hm::game_operation::LocalOwner("pipeline", "other-run", token);
    const auto status = lock->Claim(owner);
    Check(status.ok(), status.ToString());
  }
  Check(!run({"--clean", guard}) && fs::exists(seam) && unchanged(saved), "Unrelated game operation admitted cleanup");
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
