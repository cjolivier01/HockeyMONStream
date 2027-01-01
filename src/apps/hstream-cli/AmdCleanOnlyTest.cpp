#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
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

// `one_application`: the program is the one application built for AMD, whose start-up runs the launcher's
// cleaner, and not the launcher. Every cleanup is held to the same cases. What a command line that is no
// cleanup gets is the application's own, and the places where that differs say so.
void Test(const fs::path& executable, const fs::path& baseline, bool one_application) {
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
  // A file of the operator's own in the game's root: no cleanup of this test may change it, or add
  // anything beside it and the game's private state.
  const fs::path kept_file = game / "notes.txt";
  std::ofstream(kept_file) << "the operator's own";
  const auto kept_time = fs::last_write_time(kept_file);
  // What /proc names as the worker's program once it has become the cleaner.
  const fs::path launcher_binary = fs::canonical(executable);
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
  const fs::path help_capture = root / "help", unknown_capture = root / "unknown", named_capture = root / "named";
  const int help = exit_code(start({"--help"}, help_capture));
  const int unknown = exit_code(start({"--no-such-option"}, unknown_capture));
  // And a third for the one application: a cleanup that the launcher's parser turns down.
  int named = 0;
  if (one_application) {
    write(saved);
    named = exit_code(start({"--clean", "--no-such-option"}, named_capture));
  }
  setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
  setenv("HSTREAM_AMD_MIGRAPHX_RUNTIME", "/no-such-migraphx-runtime", 1);
  if (!one_application) {
    Check(
        help == 0 && stream(help_capture, ".out").rfind("Usage:", 0) == 0 &&
            times(stream(help_capture, ".err"), "Unknown option") == 0,
        "--help did not print the usage alone and succeed: " + std::to_string(help));
    Check(
        times(stream(help_capture, ".out"), "--clean ") == 1 &&
            times(stream(help_capture, ".out"), "--clean-from-control-points ") == 1,
        "--help does not list the two cleanup flags");
  }
  if (one_application) {
    // The one application answers a question only where every word of the command line is a question's:
    // its usage is the application's own option table, which its launch test holds. `-g ice --help` names a
    // game beside the question: the start-up names that form, a question among a launch's words, with what
    // to write instead (amd_sides/LaunchForms.h). A line with an option nobody has is a launch nobody
    // plays, refused by its words. Either is said before any parser of the application's reads the line.
    Check(
        help == 78 && stream(help_capture, ".out").empty() &&
            stream(help_capture, ".err") ==
                "The AMD application does not take a question among a launch's words (--help): ask it alone"
                " (hm::application::StartUp)\n",
        "A question's word beside a game was not refused by its form's name: " + std::to_string(help) + ": " +
            stream(help_capture, ".err"));
    Check(
        unknown == 78 && stream(unknown_capture, ".out").empty() &&
            stream(unknown_capture, ".err") ==
                "The AMD application does not yet support starting a launch: -g ice --no-such-option"
                " (hm::application::StartUp)\n",
        "A launch was not refused by the start-up, once: " + std::to_string(unknown) + ": " +
            stream(unknown_capture, ".err"));
    // One that names a cleanup is the launcher's parser's to refuse, in the launcher's words and with its
    // status, and nothing is removed.
    Check(
        named == 1 && stream(named_capture, ".out").empty() &&
            times(stream(named_capture, ".err"), "hstream-cli: INVALID_ARGUMENT: Unknown option --no-such-option\n") ==
                1 &&
            fs::exists(seam) && fs::exists(left) && unchanged(saved),
        "A cleanup with an unknown option was not refused by the launcher's parser: " + std::to_string(named) + ": " +
            stream(named_capture, ".err"));
    // A word that is another option's value is that option's, whatever it begins with. So a question's
    // word in a line with other words asks no question, and a cleanup's word that the launcher's parser
    // reads as a value makes no cleanup: each such line is placed by the launcher's parser or refused by the
    // start-up, and none reaches the application's own reading. What the game holds from its root down,
    // file by file with its time, and each directory's own time, which a claim's file would change in the
    // private state's, are the same before and after.
    const auto held = [&] {
      std::map<std::string, std::string> files;
      const auto time = [](const fs::path& path) {
        return std::to_string(fs::last_write_time(path).time_since_epoch().count());
      };
      files["."] = time(game);
      for (const auto& entry : fs::recursive_directory_iterator(game)) {
        std::string value = time(entry.path());
        if (entry.is_regular_file()) {
          std::ifstream in(entry.path(), std::ios::binary);
          value += ":" + std::string(std::istreambuf_iterator<char>(in), {});
        }
        files[entry.path().lexically_relative(game).string()] = value;
      }
      return files;
    };
    const fs::path placed = root / "placed";
    const auto left_alone = [&](const std::vector<std::string>& flags, int status, const std::string& words) {
      write(saved);
      const auto before = held();
      const int code = exit_code(start(flags, placed));
      std::string line = "-g ice";
      for (const auto& flag : flags)
        line += " " + flag;
      Check(
          code == status && stream(placed, ".out").empty() && times(stream(placed, ".err"), words) == 1,
          "A command line that is neither a question nor a cleanup was not ended as one: " + line + ": " +
              std::to_string(code) + ": " + stream(placed, ".err"));
      Check(
          held() == before && !fs::exists(state / "game-operation.yaml") && fs::exists(seam) && fs::exists(left),
          "A command line that is neither a question nor a cleanup claimed or changed the game: " + line);
    };
    // A value that begins with a dash as a word of its own is a form the application does not take: the two
    // option tables take the word for the value, and the start-up names it with what to write instead.
    const auto dashed = [](const std::string& option, const std::string& value) {
      return "The AMD application does not take a value that begins with a dash as a word of its own (" + option + " " +
          value + "): write " + option + "=" + value + " (hm::application::StartUp)\n";
    };
    unsetenv("HSTREAM_AMD_VA_RUNTIME");
    unsetenv("HSTREAM_AMD_MIGRAPHX_RUNTIME");
    // A question's word as the label: a launch, refused by that form's name.
    left_alone({"--enable-sinks=FAKE", "--label", "-v"}, 78, dashed("--label", "-v"));
    left_alone({"--options", "--help", "--enable-sinks=FAKE"}, 78, dashed("--options", "--help"));
    // The same beside a cleanup that the launcher's parser turns down: the parser's words, not a cleanup of
    // the application's own, which is what its option table would make of the line.
    left_alone(
        {"--gpu-id", "0", "--clean", "--label", "-v"}, 1, "hstream-cli: INVALID_ARGUMENT: Unknown option --gpu-id\n");
    left_alone({"--clean", "--help"}, 1, "hstream-cli: INVALID_ARGUMENT: Unknown option --help\n");
    // A cleanup's word as the label: no cleanup. A launch is refused by its form's name; a line the parser
    // turns down gets the parser's words.
    left_alone({"--enable-sinks=FAKE", "--label", "--clean"}, 78, dashed("--label", "--clean"));
    left_alone(
        {"--label", "--clean-from-control-points"},
        1,
        "hstream-cli: INVALID_ARGUMENT: Program requires --game-id and --enable-sinks\n");
    setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
    setenv("HSTREAM_AMD_MIGRAPHX_RUNTIME", "/no-such-migraphx-runtime", 1);
    // A valid cleanup whose label is a question's word is a cleanup, the launcher's: it selects no runtime,
    // so the runtime this test names, which does not exist, does not stop it.
    write(saved);
    Check(
        run({"--clean", "--label", "-v"}) && !fs::exists(seam) && !fs::exists(left),
        "A cleanup with a question's word as its label was not the launcher's cleanup");
  } else {
    Check(
        unknown == 1 && stream(unknown_capture, ".out").empty() &&
            times(stream(unknown_capture, ".err"), "Unknown option --no-such-option") == 1,
        "An unknown option was not refused by the parser, once: " + std::to_string(unknown));
  }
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
    // and installing its handlers. The exec closes its inherited copy of our lock, so only a
    // child that has become the cleaner is looked at: the claim alone does not show that, where
    // the desktop's claim is this test's own.
    bool waiting = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const fs::path proc = fs::path("/proc") / std::to_string(child);
    while (!waiting && std::chrono::steady_clock::now() < deadline) {
      std::error_code not_yet;
      if (fs::exists(state / "game-operation.yaml") && fs::read_symlink(proc / "exe", not_yet) == launcher_binary)
        for (const auto& fd : fs::directory_iterator(proc / "fd")) {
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
  // What the cleanup prints is a shared case: the worker's standard output goes to a file for it.
  const hm::cli_test::Reporter report = [&](const std::vector<std::string>& flags, bool& ok) {
    const fs::path capture = root / "scope";
    ok = exit_code(start(flags, capture)) == 0;
    return stream(capture, ".out");
  };
  Check(
      hm::cli_test::CheckCleanupReport(game, launcher, report),
      "A cleanup must report its time with its scope and say what it removed");
  Check(
      hm::cli_test::CheckPendingSampling(game, launcher),
      "Launch sampling that contradicts a pending solve must leave it as it was");
  Check(
      hm::cli_test::CheckUnrecordedSampling(game, launcher),
      "A cleanup without an owner compares only what a pending solve records, and one with an owner both values");
  Check(
      hm::cli_test::CheckUnrecordedCountBesideSelection(game, launcher),
      "A cleanup that owns a solve whose stamp records no frame count must hold the launch to the baseline's, beside"
      " a frame selection too");
  // The cases that were this test's own run in both CLI tests now.
  Check(
      hm::cli_test::CheckReferenceCleanups(game, launcher),
      "A cleanup must hold a reference, a playback start, a stitched output and a frame selection as the other"
      " cleaner does");
  // And the ones that were the NVIDIA CLI test's own.
  Check(
      hm::cli_test::CheckLaunchSampling(game, launcher),
      "A cleanup must take the launch's sampling for the solve it starts or resumes");
  Check(
      hm::cli_test::CheckReservedStartSpellings(game, launcher),
      "A reserved capture's playback start must hold a cleanup however the launch spells another one");
  Check(
      hm::cli_test::CheckUnreservedReference(game, launcher),
      "A pending solve without a reserved capture must hold a guarded cleanup to its saved reference");
  Check(
      hm::cli_test::CheckActiveStitcherOnFinished(game, launcher),
      "An active stitcher's cleanup of a finished calibration must go on without an owner");
  Check(
      hm::cli_test::CheckViewEditReference(game, launcher),
      "A pending view edit's source reference must hold a cleanup as a reserved capture's does");
  Check(
      hm::cli_test::CheckGuardedReframeCleanup(game, launcher),
      "Only the current cleanup generation can cancel a pending view edit");
  // The cases below clean a pending solve that has a promoted frame selection.
  saved["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  saved["stitching"]["calibration_frame_selection"] = hm::cli_test::Selected(game);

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
  // The game's root after every cleanup of this test: the private state, the operator's file, which is as
  // it was written, and the four files the cases of the selected frames put there themselves
  // (CleanSelectedFramesTest.h). No cleanup adds a name to the root or takes one away.
  std::vector<std::string> in_the_root;
  for (const auto& entry : fs::directory_iterator(game))
    in_the_root.push_back(entry.path().filename().string());
  std::sort(in_the_root.begin(), in_the_root.end());
  std::ifstream kept_in(kept_file);
  Check(
      in_the_root ==
              std::vector<std::string>{
                  "_hockeymon", "left.mp4", "notes.txt", "reference.yaml", "right.mp4", "selected.png"} &&
          std::string(std::istreambuf_iterator<char>(kept_in), {}) == "the operator's own" &&
          fs::last_write_time(kept_file) == kept_time,
      "A cleanup changed the game's root: " + [&] {
        std::string listed;
        for (const auto& name : in_the_root)
          listed += name + " ";
        return listed;
      }());
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(
        argc == 3 || (argc == 4 && std::string(argv[3]) == "one"),
        "Expected CLI and baseline, and `one` for the one application");
    Test(fs::absolute(argv[1]), fs::absolute(argv[2]), argc == 4);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
