#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

#include "CleanSelectedFramesTest.h"
#include "yaml-cpp/yaml.h"

namespace fs = std::filesystem;

namespace {
// The part of this test that one process runs. Bazel starts a test that has a shard_count that
// many times and names each process's part in TEST_SHARD_INDEX and TEST_TOTAL_SHARDS; without
// them the process is the whole test. main's own cases are unit 0 and the shared checks follow in
// the order of their list. A unit is the shard's whose index is the remainder of the unit's
// number by the number of shards.
struct Shard {
  size_t index = 0, total = 1;
  bool Runs(size_t unit) const {
    return unit % total == index;
  }
};

// The shard the environment names, or nothing where its two variables do not name one.
std::optional<Shard> ShardOfThisProcess() {
  const char* const index = std::getenv("TEST_SHARD_INDEX");
  const char* const total = std::getenv("TEST_TOTAL_SHARDS");
  if (!index && !total)
    return Shard{};
  const auto number = [](const char* text, size_t& value) {
    if (!text)
      return false;
    const char* const end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
  };
  Shard shard;
  if (!number(index, shard.index) || !number(total, shard.total) || shard.index >= shard.total)
    return std::nullopt;
  return shard;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "FAIL: expected hstream-cli, calibration config, and baseline config paths\n";
    return 1;
  }
  const auto shard = ShardOfThisProcess();
  if (!shard) {
    std::cerr << "FAIL: TEST_SHARD_INDEX and TEST_TOTAL_SHARDS do not name a shard of this test\n";
    return 1;
  }
  // Bazel takes a test for one that ignores its shard unless it touches this file.
  if (const char* const status = std::getenv("TEST_SHARD_STATUS_FILE"))
    std::ofstream(status, std::ios::app);
  // A line as each part of the test starts and one when all of them have passed, with the time so
  // far: which parts this process ran, and how long each took.
  const auto started = std::chrono::steady_clock::now();
  const auto note = [&](const std::string& part) {
    const auto elapsed = std::chrono::steady_clock::now() - started;
    std::cerr << "pipeline_clean_only_test: " << part << " at "
              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms\n";
  };
  std::string pattern = (fs::temp_directory_path() / "hstream-clean-only-test-XXXXXX").string();
  if (::mkdtemp(pattern.data()) == nullptr) {
    std::cerr << "FAIL: unable to create clean-only test directory\n";
    return 1;
  }
  const fs::path root(pattern);
  const fs::path executable = fs::absolute(argv[1]);
  // The shared cases pass this variable on to a launch; none inherited may reach one.
  ::unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  // Where the next run's standard output goes, when a case reads it.
  fs::path output_capture;
  // The last run's exit code, for a case that tells one refusal from another.
  int last_exit_code = -1;
  auto run_clean = [&](const char* game_id,
                       const std::vector<const char*>& clean_flags,
                       const char* runtime_invalidation_id,
                       const fs::path* leading_config = nullptr,
                       bool append_calibration_config = true,
                       bool unrelated_working_directory = false,
                       const std::vector<std::pair<const char*, std::string>>& environment = {}) {
    const pid_t child = ::fork();
    if (child == 0) {
      if (!output_capture.empty() && !std::freopen(output_capture.c_str(), "w", stdout))
        _exit(125);
      if (unrelated_working_directory && ::chdir(root.c_str()) != 0)
        _exit(126);
      for (const auto& [name, value] : environment)
        ::setenv(name, value.c_str(), 1);
      ::setenv("HOME", (root / "home").c_str(), 1);
      ::setenv("HM_GAME_DIR", (root / "games").c_str(), 1);
      ::setenv("HM_CONFIG_ROOT", (root / "config-root").c_str(), 1);
      ::setenv("HTTP_PROXY", "http://127.0.0.1:1", 1);
      ::setenv("HTTPS_PROXY", "http://127.0.0.1:1", 1);
      if (runtime_invalidation_id != nullptr)
        ::setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", runtime_invalidation_id, 1);
      else
        ::unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
      // A null game id leaves -g out.
      std::vector<char*> child_argv = {const_cast<char*>(executable.c_str())};
      if (game_id != nullptr) {
        child_argv.push_back(const_cast<char*>("-g"));
        child_argv.push_back(const_cast<char*>(game_id));
      }
      if (leading_config != nullptr) {
        child_argv.push_back(const_cast<char*>("-c"));
        child_argv.push_back(const_cast<char*>(leading_config->c_str()));
      }
      if (append_calibration_config) {
        child_argv.push_back(const_cast<char*>("-c"));
        child_argv.push_back(argv[2]);
      }
      for (const char* flag : clean_flags)
        child_argv.push_back(const_cast<char*>(flag));
      child_argv.push_back(nullptr);
      ::execv(executable.c_str(), child_argv.data());
      _exit(127);
    }
    int status = 0;
    const bool exited = child > 0 && ::waitpid(child, &status, 0) == child && WIFEXITED(status);
    // A launcher that a signal ended has refused nothing, and neither has a child that never
    // became the launcher (125 to 127 above): no case takes either for an answer.
    if (!exited || (WEXITSTATUS(status) >= 125 && WEXITSTATUS(status) <= 127)) {
      std::cerr << "FAIL: the launcher " << (exited ? "was not started" : "did not exit by itself") << ':';
      if (game_id != nullptr)
        std::cerr << " -g " << game_id;
      if (leading_config != nullptr)
        std::cerr << " -c " << leading_config->string();
      if (append_calibration_config)
        std::cerr << " -c " << argv[2];
      for (const char* flag : clean_flags)
        std::cerr << ' ' << flag;
      std::cerr << '\n';
      fs::remove_all(root);
      std::exit(1);
    }
    last_exit_code = WEXITSTATUS(status);
    return last_exit_code == 0;
  };

  const fs::path full_game = root / "games" / "clean-only-test";
  fs::create_directories(root / "home");
  fs::create_directories(root / "config-root");
  fs::copy_file(argv[3], root / "config-root" / "baseline.yaml");

  // The cases both launchers have to decide alike. Each has a game of its own, so they can run in
  // any order and in any shard.
  using Check = std::function<bool(const fs::path&, const hm::cli_test::Launcher&)>;
  const auto shared = [&](const char* game_id, const Check& check) {
    return check(root / "games" / game_id, [&, game_id](const std::vector<const char*>& flags) {
      // A case that names an application of its own runs with that one alone.
      const bool own_application =
          std::any_of(flags.begin(), flags.end(), [](const char* flag) { return std::string_view(flag) == "-c"; });
      // A shared case sets the worker's guard variable in this process; the launch gets it.
      return run_clean(
          game_id,
          flags,
          std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID"),
          nullptr,
          /*append_calibration_config=*/!own_application);
    });
  };
  // What a cleanup prints: the launch's standard output goes to a file for these.
  const hm::cli_test::Reporter report = [&](const std::vector<std::string>& flags, bool& ok) {
    std::vector<const char*> raw;
    for (const auto& flag : flags)
      raw.push_back(flag.c_str());
    output_capture = root / "report.stdout";
    ok = run_clean("clean-report", raw, nullptr);
    std::ifstream input(output_capture);
    output_capture.clear();
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  };
  const std::vector<std::pair<const char*, Check>> checks{
      {"clean-reframe", hm::cli_test::CheckGuardedReframeCleanup},
      {"clean-not-a-map", hm::cli_test::CheckConfigurationMustBeMap},
      {"clean-pending-sampling", hm::cli_test::CheckPendingSampling},
      {"clean-unrecorded-sampling", hm::cli_test::CheckUnrecordedSampling},
      {"clean-unrecorded-count-selection", hm::cli_test::CheckUnrecordedCountBesideSelection},
      {"clean-fresh-sampling", hm::cli_test::CheckFreshSampling},
      {"clean-no-settings", hm::cli_test::CheckNoSettingsCreated},
      {"clean-baseline-count", hm::cli_test::CheckBaselineFrameCount},
      {"clean-inherited-reference", hm::cli_test::CheckInheritedReference},
      {"clean-empty-variables", hm::cli_test::CheckEmptyWorkerVariables},
      {"clean-worker-guard", hm::cli_test::CheckWorkerGuard},
      {"clean-live-authorization", hm::cli_test::CheckLiveAuthorization},
      {"clean-interrupted-edit", hm::cli_test::CheckInterruptedEdit},
      {"clean-unreadable-reference", hm::cli_test::CheckUnreadableReference},
      {"clean-finished-guard", hm::cli_test::CheckGuardOnFinishedCalibration},
      {"clean-reserved-reference-edit", hm::cli_test::CheckReservedReferenceEdit},
      {"clean-malformed-sampling", hm::cli_test::CheckMalformedSampling},
      {"clean-stamp-options", hm::cli_test::CheckStampOptions},
      {"clean-reserved-start", hm::cli_test::CheckReservedPlaybackStart},
      {"clean-stage-owner", hm::cli_test::CheckStageOwnsCleanup},
      {"clean-stamp-kept", hm::cli_test::CheckStampKept},
      {"clean-flag-values", hm::cli_test::CheckFlagValues},
      {"clean-reference-cleanups", hm::cli_test::CheckReferenceCleanups},
      {"clean-launch-sampling", hm::cli_test::CheckLaunchSampling},
      {"clean-start-spellings", hm::cli_test::CheckReservedStartSpellings},
      {"clean-unreserved-reference", hm::cli_test::CheckUnreservedReference},
      {"clean-view-edit-reference", hm::cli_test::CheckViewEditReference},
      {"clean-active-finished", hm::cli_test::CheckActiveStitcherOnFinished},
      {"clean-report",
       [&](const fs::path& game, const hm::cli_test::Launcher& launcher) {
         return hm::cli_test::CheckCleanupReport(game, launcher, report);
       }},
      {"clean-selected", hm::cli_test::CheckSelectedCleanup},
  };
  // Whatever rule picks them, main's own cases and each check are one shard's and no other's.
  for (size_t unit = 0; unit <= checks.size(); ++unit) {
    size_t owners = 0;
    for (Shard other{0, shard->total}; other.index < other.total; ++other.index)
      owners += other.Runs(unit);
    if (owners != 1) {
      std::cerr << "FAIL: " << owners << " of " << shard->total << " shards run unit " << unit << " of this test\n";
      fs::remove_all(root);
      return 1;
    }
  }
  // This shard's share of the checks, in the order of the list.
  const auto run_checks = [&] {
    for (size_t at = 0; at < checks.size(); ++at) {
      if (!shard->Runs(at + 1))
        continue;
      note(checks[at].first);
      if (!shared(checks[at].first, checks[at].second)) {
        std::cerr << "FAIL: the NVIDIA cleaner decided a shared cleanup case differently: " << checks[at].first << '\n';
        return false;
      }
    }
    return true;
  };
  // main's own cases, which reuse two games in turn, are the first shard's. Another shard runs its
  // checks alone, and prepares no model either.
  if (!shard->Runs(0)) {
    const bool decided_alike = run_checks();
    const bool no_asset_download = !fs::exists(root / "home" / ".hstream" / "models");
    fs::remove_all(root);
    if (!no_asset_download)
      std::cerr << "FAIL: a clean-only mode downloaded a pretrained model\n";
    if (!decided_alike || !no_asset_download)
      return 1;
    note("passed");
    return 0;
  }
  note("own cases");
  fs::create_directories(full_game / "_hockeymon");
  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  output_capture = root / "full-clean.stdout";
  const bool full_clean_ok =
      run_clean("clean-only-test", {"--clean"}, nullptr) && !fs::exists(full_game / "_hockeymon/seam_file.png");
  // The time around the solve is reported by any launch, not only the desktop's:
  // the start of the process, the stage that ends when the cleanup begins, and the cleanup.
  std::ifstream full_clean_input(output_capture);
  const std::string full_clean_output(
      (std::istreambuf_iterator<char>(full_clean_input)), std::istreambuf_iterator<char>());
  output_capture.clear();
  const bool timing_reported =
      full_clean_output.find("HSTREAM_TIMING scope=startup step=process ms=") != std::string::npos &&
      full_clean_output.find("HSTREAM_TIMING scope=startup step=runtime-init ms=") != std::string::npos &&
      full_clean_output.find("HSTREAM_TIMING scope=calibration step=invalidate ms=") != std::string::npos &&
      full_clean_output.find(" detail=all\n") != std::string::npos;
  // The process record is the first record a launch prints, with the first stage's right after it.
  const auto first_record = full_clean_output.find("\nHSTREAM_");
  const auto second_record =
      first_record == std::string::npos ? first_record : full_clean_output.find("\nHSTREAM_", first_record + 1);
  const bool process_first = second_record != std::string::npos &&
      full_clean_output.compare(first_record + 1, 45, "HSTREAM_TIMING scope=startup step=process ms=") == 0 &&
      full_clean_output.compare(second_record + 1, 50, "HSTREAM_TIMING scope=startup step=runtime-init ms=") == 0;
  // A launch that ends in its options prints its own text first and no record: help, an option the parser
  // does not know, and a combination the application refuses once it has parsed.
  const auto output_of = [&](const char* name, const std::vector<const char*>& flags, bool* succeeded) {
    output_capture = root / name;
    *succeeded = run_clean("clean-only-test", flags, nullptr);
    std::ifstream input(output_capture);
    output_capture.clear();
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  };
  bool help_succeeded = false, unknown_succeeded = true, refused_succeeded = true;
  const std::string help_output = output_of("help.stdout", {"--help"}, &help_succeeded);
  const std::string unknown_output = output_of("unknown.stdout", {"--no-such-option"}, &unknown_succeeded);
  const std::string refused_output =
      output_of("refused.stdout", {"--stitching-calibration-with-ice-mask"}, &refused_succeeded);
  const bool options_print_no_record = help_succeeded && help_output.rfind("Usage:", 0) == 0 &&
      help_output.find("HSTREAM_TIMING") == std::string::npos && !unknown_succeeded &&
      unknown_output.find("Unknown option --no-such-option") != std::string::npos &&
      unknown_output.find("HSTREAM_TIMING") == std::string::npos && !refused_succeeded &&
      refused_output.find("HSTREAM_TIMING") == std::string::npos;

  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const bool default_config_from_executable = run_clean(
                                                  "clean-only-test",
                                                  {"--clean"},
                                                  nullptr,
                                                  nullptr,
                                                  /*append_calibration_config=*/false,
                                                  /*unrelated_working_directory=*/true) &&
      !fs::exists(full_game / "_hockeymon/seam_file.png");

  const fs::path partial_game = root / "games" / "partial-clean-only-test";
  fs::create_directories(partial_game / "_hockeymon");
  std::ofstream(partial_game / "_hockeymon/left.png") << "synchronized left input\n";
  std::ofstream(partial_game / "_hockeymon/right.png") << "synchronized right input\n";
  std::ofstream(partial_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  std::ofstream(partial_game / "_hockeymon/config.yaml")
      << "game:\n  stitching:\n    frame_offsets:\n      left: 3\n      right: 0\n"
      << "hstream_ui:\n  stitching_calibration:\n    control_points: 750\n    status: pending\n"
      << "    stale_from: features\n"
      << "    artifacts_invalidated: false\n    invalidation_id: partial-clean-token\n";
  const bool partial_clean_ok =
      run_clean(
          "partial-clean-only-test",
          {"--clean-from-control-points", "--clean-expected-invalidation-id=partial-clean-token"},
          nullptr) &&
      !fs::exists(partial_game / "_hockeymon/seam_file.png") && fs::exists(partial_game / "_hockeymon/left.png") &&
      fs::exists(partial_game / "_hockeymon/right.png");
  std::ifstream partial_config_input(partial_game / "_hockeymon/config.yaml");
  const std::string partial_config(
      (std::istreambuf_iterator<char>(partial_config_input)), std::istreambuf_iterator<char>());
  const bool synchronization_preserved = partial_config.find("frame_offsets") != std::string::npos;

  if (!run_checks()) {
    fs::remove_all(root);
    return 1;
  }
  note("own cases, continued");
  // A cleanup that names no game is refused, and its reference edit has no game to write into:
  // the games' root gets no state of its own.
  if (run_clean(nullptr, {"--clean", "--stitch-frame-time=00:00:02"}, nullptr) || last_exit_code != 3 ||
      fs::exists(root / "games/_hockeymon")) {
    std::cerr << "FAIL: a reference edit without a game was not refused as a cleanup without one is\n";
    fs::remove_all(root);
    return 1;
  }
  // The application tells a cleanup from a launch in four places: how it loads the game, which
  // options a stage below 0 keeps, how it reconciles --stitch-frame-time, and whether it checks a
  // playback start against a reserved capture. An ordinary launch gets none of the cleanup's
  // handling there, nor in the configurator and the shared reference check behind them. The first
  // four launches here end where one without its calibration model ends, after they have
  // configured and have cleaned their pending generation. The others are refused before that.
  // Every launch that answered otherwise is named, in the order of the launches.
  std::vector<std::string> ordinary_launch_faults;
  const auto fault = [&](const char* what) { ordinary_launch_faults.push_back(what); };
  {
    const fs::path state = root / "games" / "ordinary-launch" / "_hockeymon";
    fs::create_directories(state);
    const fs::path saved_path = state / "config.yaml", generated = state / "seam_file.png";
    const fs::path stage0 = root / "launch-stage0.yaml", below0 = root / "launch-below0.yaml";
    for (const auto& [application, stage] : {std::pair{stage0, "0"}, std::pair{below0, "-1"}})
      std::ofstream(application) << "application: {stage: " << stage << ", complete-configuration: 1}\n"
                                 << "hmstitcher: {enable: 1, one-pass-mode: 1}\n";
    // What a launch left in the game's file. A file that is gone or cannot be read is a fault of
    // the case that reads it, never a crash of this test.
    const auto saved_document = [&]() -> YAML::Node {
      try {
        return YAML::LoadFile(saved_path.string());
      } catch (const YAML::Exception&) {
        return YAML::Node();
      }
    };
    // The saved stamp after a launch that got as far as cleaning its pending generation; a launch
    // that was refused before that has none.
    const auto stamp_after = [&](const char* saved,
                                 const fs::path& application,
                                 std::vector<const char*> flags) -> std::optional<YAML::Node> {
      std::ofstream(saved_path) << saved;
      std::ofstream(generated) << "generated seam\n";
      flags.insert(flags.begin(), {"--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"});
      const bool played =
          run_clean("ordinary-launch", flags, nullptr, &application, /*append_calibration_config=*/false);
      if (played || fs::exists(generated))
        return std::nullopt;
      const YAML::Node document = saved_document();
      const YAML::Node ui = document.IsMap() ? document["hstream_ui"] : YAML::Node();
      const YAML::Node stamp = ui.IsMap() ? ui["stitching_calibration"] : YAML::Node();
      return stamp.IsMap() ? stamp : YAML::Node(YAML::NodeType::Map);
    };
    // Below stage 0 a launch drops an option that names the stamp's limit. Kept, as a cleanup
    // keeps it, the option would contradict the pending solve and stop the launch.
    if (!stamp_after(
            "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input,"
            " control_points: 750, frame_count: 3}}\n",
            below0,
            {"--clean-expected-invalidation-id=solve",
             "--options=hstream_ui.stitching_calibration.control_points=751"}))
      fault("a launch below stage 0 kept an option that only a cleanup keeps there");
    // A launch that changes the reference of a completed calibration under its guard keeps that
    // ID. A cleanup issues the next solve's.
    const auto edited = stamp_after(
        "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: solve, control_points: 750,"
        " frame_count: 3}}\n",
        stage0,
        {"--stitch-frame-time=00:00:02", "--clean-expected-invalidation-id=solve"});
    if (!edited || (*edited)["invalidation_id"].as<std::string>("") != "solve")
      fault("a launch reconciled --stitch-frame-time as a cleanup does");
    // The same launch on a game that records no frame count, with no worker variable: the stamp
    // takes the baseline's count, which master had compiled in.
    const auto inherited_count = stamp_after(
        "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: solve, control_points: 750}}\n",
        stage0,
        {"--stitch-frame-time=00:00:02", "--clean-expected-invalidation-id=solve"});
    if (!inherited_count || (*inherited_count)["frame_count"].as<int>(0) != 4)
      fault("a launch's reference edit did not stamp the baseline's frame count on a game that records none");
    // A forced launch replaces a reserved capture with its own, whatever playback start the old
    // one reserved. A cleanup that names another start is refused.
    const auto forced = stamp_after(
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: clock, frame_count: 4,"
        " control_points: 750, backend_generation: {invalidation_id: clock, playback_start_ns: 8000000000,"
        " stitch_frame_time: '00:00:00'}}}\n",
        stage0,
        {"--force-reconfigure", "--start-time=15"});
    const YAML::Node claim = forced ? (*forced)["backend_generation"] : YAML::Node();
    if (!forced || !claim.IsMap() || claim["playback_start_ns"].as<uint64_t>(0) != 15000000000ULL)
      fault("a forced launch was held to the playback start of the capture it replaces");
    // A launch whose pending solve records no limit is told that, as an invalid argument, before
    // the check of its reference, which would abort it. Only a cleanup takes the limit from the
    // canonical key. The launcher exits with the status code: 3 and 10 for those two.
    const auto unlimited = stamp_after(
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve,"
        " artifacts_invalidated: false}}\n"
        "stitching: {stitch_frame_time: '00:00:00'}\n",
        stage0,
        {"--options=stitching.stitch_frame_time=00:00:05"});
    if (unlimited || last_exit_code != 3)
      fault("a launch whose pending solve records no limit was not told that first");
    // A promoted frame selection, planned at 5 s on a game that inherits 00:00:00. A launch may not
    // move its reference off the inherited one, whatever the plan's is: the plan's 5 s is a failed
    // precondition (9) that leaves the game alone, and the inherited reference goes on to where
    // the launch binds its capture, which aborts (10) on the plan. A cleanup holds its reference
    // to the plan's instead.
    auto selected_game = YAML::Load(
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input,"
        " artifacts_invalidated: false, control_points: 750, frame_count: 1}}");
    selected_game["stitching"]["calibration_frame_selection"] = hm::cli_test::Selected(state.parent_path());
    // The comment shows a file that was written again, even with the same settings.
    const std::string selected_text = YAML::Dump(selected_game) + "\n# as the desktop saved it\n";
    const auto saved_text = [&] {
      std::ifstream input(saved_path);
      return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto moved = stamp_after(selected_text.c_str(), stage0, {"--stitch-frame-time=00:00:05"});
    if (moved || last_exit_code != 9)
      fault("a launch moved its reference to a promoted frame selection's, as only a cleanup does");
    // Loading the game found nothing to repair or retire, so the launch has not written the file.
    if (saved_text() != selected_text)
      fault("a launch that was refused wrote a saved game it had nothing to change in");
    const auto inherited = stamp_after(selected_text.c_str(), stage0, {"--stitch-frame-time=00:00:00"});
    if (inherited || last_exit_code != 10)
      fault("a launch on its inherited reference did not reach the capture binding");
    // A launch compares its guard on a reserved capture or where its reference edit publishes. On
    // this game it meets the selection's rule before either: the same 9 with a guard that names no
    // saved generation, and not the 10 of a superseded guard.
    const auto unguarded = stamp_after(
        selected_text.c_str(), stage0, {"--stitch-frame-time=00:00:05", "--clean-expected-invalidation-id=other"});
    if (unguarded || last_exit_code != 9 || saved_text() != selected_text)
      fault("a launch compared its guard before its frame selection's rule");
    // A launch retires an abandoned pending output in the saved game when it loads it. A cleanup
    // puts that off to the document it publishes. This launch is refused right after it loaded,
    // by a guard that names no saved generation, so the file shows what loading did.
    const auto loaded = stamp_after(
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input,"
        " control_points: 750, frame_count: 3}}\n"
        "rink: {stitched_output_generation: g1, stitched_output_pending_generation: abandoned}\n",
        stage0,
        {"--clean-expected-invalidation-id=stale"});
    const YAML::Node after_load = saved_document();
    const YAML::Node rink = after_load.IsMap() ? after_load["rink"] : YAML::Node();
    if (loaded || !after_load.IsMap() || (rink.IsMap() && rink["stitched_output_pending_generation"]))
      fault("a launch did not retire an abandoned pending output when it loaded the game");
  }
  if (!ordinary_launch_faults.empty()) {
    for (const auto& what : ordinary_launch_faults)
      std::cerr << "FAIL: " << what << '\n';
    fs::remove_all(root);
    return 1;
  }

  const fs::path combined_game = root / "games" / "combined-clean-only-test";
  fs::create_directories(combined_game / "_hockeymon");
  std::ofstream(combined_game / "_hockeymon/left.png") << "synchronized left input\n";
  std::ofstream(combined_game / "_hockeymon/right.png") << "synchronized right input\n";
  std::ofstream(combined_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const bool combined_clean_ok =
      run_clean("combined-clean-only-test", {"--clean", "--clean-from-control-points"}, nullptr) &&
      !fs::exists(combined_game / "_hockeymon/seam_file.png") && !fs::exists(combined_game / "_hockeymon/left.png") &&
      !fs::exists(combined_game / "_hockeymon/right.png");
  const bool mismatched_runtime_token_rejected = !run_clean(
      "clean-only-test", {"--clean", "--clean-expected-invalidation-id=cli-token"}, "different-environment-token");
  // Below stage 0 a cleanup keeps the options that are a cleanup's own and drops the others, as a
  // launch there does. This one would end the configuration if it were read.
  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  if (!run_clean("clean-only-test", {"--clean", "--options=pipeline.hmstitcher.enable=true"}, nullptr) ||
      fs::exists(full_game / "_hockeymon/seam_file.png")) {
    std::cerr << "FAIL: a cleanup below stage 0 read an option that is none of a cleanup's\n";
    fs::remove_all(root);
    return 1;
  }
  const fs::path incomplete_malformed_config = root / "incomplete-malformed.yaml";
  std::ofstream(incomplete_malformed_config) << "application:\n  stage: -1\n  complete-configuration: 0\n"
                                             << "hmstitcher:\n  enable: 1\n  post-stitch-rotate-degrees: malformed\n";
  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const bool incomplete_context_skipped =
      run_clean("clean-only-test", {"--clean"}, nullptr, &incomplete_malformed_config) &&
      !fs::exists(full_game / "_hockeymon/seam_file.png");

  const fs::path incomplete_missing_subconfig = root / "incomplete-missing-subconfig.yaml";
  std::ofstream(incomplete_missing_subconfig) << "application:\n  stage: -1\n  complete-configuration: 0\n"
                                              << "source0:\n  enable: 1\n  config-file: missing-source-sidecar.yaml\n";
  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const bool incomplete_subconfig_skipped =
      run_clean("clean-only-test", {"--clean"}, nullptr, &incomplete_missing_subconfig) &&
      !fs::exists(full_game / "_hockeymon/seam_file.png");

  const fs::path configure_only_game = root / "games" / "configure-only-clean-test";
  fs::create_directories(configure_only_game / "_hockeymon");
  std::ofstream(configure_only_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const fs::path configure_only_config = root / "configure-only-stitching.yaml";
  std::ofstream(configure_only_config) << "application:\n  stage: -1\n  complete-configuration: 1\n"
                                       << "hmstitcher:\n  configure-only: 1\n";
  const bool configure_only_clean_ok = run_clean(
                                           "configure-only-clean-test",
                                           {"--clean"},
                                           nullptr,
                                           &configure_only_config,
                                           /*append_calibration_config=*/false) &&
      !fs::exists(configure_only_game / "_hockeymon/seam_file.png");

  const fs::path one_pass_game = root / "games" / "one-pass-clean-test";
  fs::create_directories(one_pass_game / "_hockeymon");
  std::ofstream(one_pass_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  const fs::path one_pass_config = root / "one-pass-stitching.yaml";
  std::ofstream(one_pass_config) << "application:\n  stage: 0\n  complete-configuration: 1\n"
                                 << "hmstitcher:\n  one-pass-mode: 1\n";
  const bool one_pass_clean_ok = run_clean(
                                     "one-pass-clean-test",
                                     {"--clean"},
                                     nullptr,
                                     &one_pass_config,
                                     /*append_calibration_config=*/false) &&
      !fs::exists(one_pass_game / "_hockeymon/seam_file.png");

  const fs::path malformed_camera_game = root / "games" / "malformed-camera-clean-only-test";
  fs::create_directories(malformed_camera_game / "_hockeymon");
  std::ofstream(malformed_camera_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  std::ofstream(malformed_camera_game / "_hockeymon/config.yaml")
      << "rink:\n  camera:\n    fixed_edge_rotation_angle: malformed\n";
  const bool malformed_camera_ignored = run_clean("malformed-camera-clean-only-test", {"--clean"}, nullptr) &&
      !fs::exists(malformed_camera_game / "_hockeymon/seam_file.png");

  const fs::path missing_tracker_game = root / "games" / "missing-tracker-clean-only-test";
  fs::create_directories(missing_tracker_game / "_hockeymon");
  std::ofstream(missing_tracker_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  std::ofstream(missing_tracker_game / "_hockeymon/config.yaml")
      << "pipeline:\n  ds-playtracker:\n    config-file: missing-playtracker-sidecar.yaml\n";
  const bool missing_tracker_ignored = run_clean("missing-tracker-clean-only-test", {"--clean"}, nullptr) &&
      !fs::exists(missing_tracker_game / "_hockeymon/seam_file.png");

  // A launcher that gives a run its own runtime cache names the directory of
  // the plugin registry to use. The registry is written there, none in the run.
  const fs::path run_cache = root / "run" / "runtime";
  const fs::path named_registry = root / "user" / "gstreamer-1.0";
  std::ofstream(full_game / "_hockeymon/seam_file.png") << "generated artifact\n";
  bool named_registry_used =
      run_clean(
          "clean-only-test",
          {"--clean"},
          nullptr,
          nullptr,
          /*append_calibration_config=*/true,
          /*unrelated_working_directory=*/false,
          {{"HSTREAM_RUNTIME_CACHE_DIR", run_cache.string()}, {"HSTREAM_GST_REGISTRY_DIR", named_registry.string()}}) &&
      !fs::exists(full_game / "_hockeymon/seam_file.png") && fs::is_directory(run_cache) &&
      !fs::exists(run_cache / "gstreamer-1.0") && fs::is_directory(named_registry);
  if (named_registry_used) {
    bool written = false;
    for (const auto& entry : fs::directory_iterator(named_registry)) {
      const std::string name = entry.path().filename().string();
      written |= name.rfind("registry.hstream.", 0) == 0 && entry.path().extension() == ".bin" &&
          entry.is_regular_file() && entry.file_size() > 0;
    }
    named_registry_used = written;
  }
  if (!named_registry_used) {
    std::cerr << "FAIL: hstream-cli must keep its plugin registry in the directory its launcher names\n";
    fs::remove_all(root);
    return 1;
  }

  const bool no_asset_download = !fs::exists(root / "home" / ".hstream" / "models");
  fs::remove_all(root);
  if (!full_clean_ok || !default_config_from_executable || !partial_clean_ok || !synchronization_preserved ||
      !combined_clean_ok || !mismatched_runtime_token_rejected || !incomplete_context_skipped ||
      !incomplete_subconfig_skipped || !configure_only_clean_ok || !one_pass_clean_ok || !malformed_camera_ignored ||
      !missing_tracker_ignored || !no_asset_download) {
    std::cerr << "FAIL: clean-only modes must respect dependency boundaries without downloading pretrained models\n";
    return 1;
  }
  if (!timing_reported || !process_first) {
    std::cerr << "FAIL: a clean-only run must print its startup and invalidation timing records, the process's first\n"
              << full_clean_output;
    return 1;
  }
  if (!options_print_no_record) {
    std::cerr << "FAIL: a launch that ends in its options must print its own text first and no timing record\n"
              << "--help:\n"
              << help_output << "--no-such-option:\n"
              << unknown_output << "--stitching-calibration-with-ice-mask:\n"
              << refused_output;
    return 1;
  }
  note("passed");
  return 0;
}
