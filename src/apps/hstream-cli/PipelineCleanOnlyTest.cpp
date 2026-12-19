#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "FAIL: expected hstream-cli, calibration config, and baseline config paths\n";
    return 1;
  }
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
    if (!exited) {
      // A launcher that a signal ended has refused nothing: no case takes that for an answer.
      std::cerr << "FAIL: the launcher did not exit by itself:";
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

  const fs::path sampling = root / "games/fresh-clean-sampling/_hockeymon";
  fs::create_directories(sampling);
  const auto seam = sampling / "seam_file.png", config = sampling / "config.yaml";
  std::ofstream(seam) << "seam";
  const char* time = "--stitch-frame-time=00:00:02";
  const std::vector<const char*> explicit_sampling{
      "--clean", time, "--options=stitching.calibration_frame_count=7,stitching.control_point_limit=600"};
  if (run_clean(
          "fresh-clean-sampling",
          {"--clean", time, "--options=pipeline.hmstitcher.calibration_frame_count=bad"},
          nullptr) ||
      !fs::exists(seam) || fs::exists(config) || !run_clean("fresh-clean-sampling", explicit_sampling, nullptr) ||
      fs::exists(seam)) {
    std::cerr << "FAIL: fresh cleanup must validate explicit sampling before publication and deletion\n";
    fs::remove_all(root);
    return 1;
  }
  const auto stamp = YAML::LoadFile(config.string())["hstream_ui"]["stitching_calibration"];
  std::ofstream(seam) << "regenerated";
  if (stamp["frame_count"].as<int>() != 7 || stamp["control_points"].as<int>() != 600 ||
      !run_clean("fresh-clean-sampling", explicit_sampling, nullptr) || fs::exists(seam)) {
    std::cerr << "FAIL: repeating the same cleanup must agree with the newly persisted sampling\n";
    fs::remove_all(root);
    return 1;
  }

  std::ofstream(config) << "stitching: {calibration_frame_count: 3}\n"
                        << "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: completed, "
                        << "frame_count: 3, control_points: 750}}\n";
  std::ofstream(seam) << "old seam";
  const std::vector<const char*> successor{
      "--clean",
      time,
      "--options=pipeline.hmstitcher.calibration-frame-count=1,stitching.calibration_frame_count=5,"
      "hstream_ui.stitching_calibration.control_points=600"};
  if (!run_clean("fresh-clean-sampling", successor, nullptr) || fs::exists(seam)) {
    std::cerr << "FAIL: a completed calibration could not accept new launch sampling\n";
    fs::remove_all(root);
    return 1;
  }
  const auto next = YAML::LoadFile(config.string())["hstream_ui"]["stitching_calibration"];
  std::ofstream(seam) << "regenerated";
  if (next["frame_count"].as<int>() != 1 || next["control_points"].as<int>() != 600 ||
      !run_clean("fresh-clean-sampling", successor, nullptr) || fs::exists(seam)) {
    std::cerr << "FAIL: completed cleanup failed to retain or reuse the winning sampling options\n";
    fs::remove_all(root);
    return 1;
  }

  const std::string guard = "--clean-expected-invalidation-id=" + next["invalidation_id"].as<std::string>();
  std::ofstream(seam) << "regenerated";
  if (!run_clean("fresh-clean-sampling", {"--clean", guard.c_str(), successor.back()}, nullptr) || fs::exists(seam)) {
    std::cerr << "FAIL: a guarded resume must use the same winning count as generation creation\n";
    fs::remove_all(root);
    return 1;
  }

  const auto config_bytes = [&] {
    std::ifstream input(config);
    return std::string(std::istreambuf_iterator<char>(input), {});
  };
  const auto pending_bytes = config_bytes();
  std::ofstream(seam) << "regenerated";
  for (const char* field : {"status=complete", "invalidation_id=other", "artifacts_invalidated=true"}) {
    const std::string option = std::string("--options=hstream_ui.stitching_calibration.") + field;
    if (run_clean("fresh-clean-sampling", {"--clean", guard.c_str(), option.c_str()}, nullptr) || !fs::exists(seam) ||
        config_bytes() != pending_bytes) {
      std::cerr << "FAIL: calibration-stage cleanup discarded a contradictory admission setting: " << field << '\n';
      fs::remove_all(root);
      return 1;
    }
  }

  const std::string legacy_sampling =
      "stitching: {calibration_frame_count: 3, control_point_limit: 400}\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input}}\n";
  const char* legacy_guard = "--clean-expected-invalidation-id=solve";
  for (const char* scope : {"--clean", "--clean-from-control-points"}) {
    std::ofstream(config) << legacy_sampling;
    std::ofstream(seam) << "regenerated";
    if (run_clean(
            "fresh-clean-sampling", {scope, legacy_guard, "--options=stitching.control_point_limit=401"}, nullptr) ||
        !fs::exists(seam) || config_bytes() != legacy_sampling ||
        !run_clean("fresh-clean-sampling", {scope, legacy_guard}, nullptr) || fs::exists(seam)) {
      std::cerr << "FAIL: guarded cleanup must match the legacy capture's canonical control-point limit\n";
      fs::remove_all(root);
      return 1;
    }
  }

  auto clock = YAML::Load(R"(
hstream_ui:
  stitching_calibration:
    status: pending
    invalidation_id: clock
    frame_count: 4
    control_points: 750
    backend_generation: {invalidation_id: clock, playback_start_ns: 8000000000}
)");
  auto clock_claim = clock["hstream_ui"]["stitching_calibration"]["backend_generation"];
  for (const auto* reference : {"00:00:00", "-00:00:01"}) {
    clock_claim["stitch_frame_time"] = reference;
    const auto before = YAML::Dump(clock) + "\n# Preserve the reserved capture\n";
    std::ofstream(config) << before;
    std::ofstream(seam) << "old seam";
    for (const auto& flags : std::vector<std::vector<const char*>>{
             {"--clean", "--clean-expected-invalidation-id=clock", "--start-time=15"},
             {"--clean", "--options=playback.start_seconds=15"},
             {"--clean-from-control-points", "--options=runtime.amd.playback_start_seconds=15"},
             {"--clean", "--options=hstream_ui.playback_start_time=00:00:15"}}) {
      if (run_clean("fresh-clean-sampling", flags, nullptr) || !fs::exists(seam) || config_bytes() != before) {
        std::cerr << "FAIL: cleanup changed a capture with a conflicting playback start\n";
        fs::remove_all(root);
        return 1;
      }
    }
    if (!run_clean(
            "fresh-clean-sampling",
            {"--clean", "--start-time=00:00:08", "--options=playback.start_seconds=15"},
            nullptr) ||
        fs::exists(seam)) {
      std::cerr << "FAIL: cleanup refused the capture's matching explicit start\n";
      fs::remove_all(root);
      return 1;
    }
  }
  clock_claim["stitch_frame_time"] = "00:00:07";
  std::ofstream(config) << clock << '\n';
  std::ofstream(seam) << "old seam";
  if (!run_clean("fresh-clean-sampling", {"--clean", "--start-time=15"}, nullptr) || fs::exists(seam)) {
    std::cerr << "FAIL: a forward reference acquired a playback start constraint\n";
    fs::remove_all(root);
    return 1;
  }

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

  if (!hm::cli_test::CheckGuardedReframeCleanup(
          root / "games/clean-reframe",
          [&](const std::vector<const char*>& flags) { return run_clean("clean-reframe", flags, nullptr); })) {
    std::cerr << "FAIL: only the current cleanup generation can cancel a pending view edit\n";
    fs::remove_all(root);
    return 1;
  }
  // The cases both launchers have to decide alike, each on a game of its own.
  const auto shared = [&](const char* game_id, bool (*check)(const fs::path&, const hm::cli_test::Launcher&)) {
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
  if (!shared("clean-not-a-map", hm::cli_test::CheckConfigurationMustBeMap) ||
      !shared("clean-pending-sampling", hm::cli_test::CheckPendingSampling) ||
      !shared("clean-unrecorded-sampling", hm::cli_test::CheckUnrecordedSampling) ||
      !shared("clean-fresh-sampling", hm::cli_test::CheckFreshSampling) ||
      !shared("clean-no-settings", hm::cli_test::CheckNoSettingsCreated) ||
      !shared("clean-baseline-count", hm::cli_test::CheckBaselineFrameCount) ||
      !shared("clean-inherited-reference", hm::cli_test::CheckInheritedReference) ||
      !shared("clean-empty-variables", hm::cli_test::CheckEmptyWorkerVariables) ||
      !shared("clean-worker-guard", hm::cli_test::CheckWorkerGuard) ||
      !shared("clean-live-authorization", hm::cli_test::CheckLiveAuthorization) ||
      !shared("clean-interrupted-edit", hm::cli_test::CheckInterruptedEdit) ||
      !shared("clean-unreadable-reference", hm::cli_test::CheckUnreadableReference) ||
      !shared("clean-finished-guard", hm::cli_test::CheckGuardOnFinishedCalibration) ||
      !shared("clean-reserved-reference-edit", hm::cli_test::CheckReservedReferenceEdit) ||
      !shared("clean-malformed-sampling", hm::cli_test::CheckMalformedSampling) ||
      !shared("clean-stamp-options", hm::cli_test::CheckStampOptions) ||
      !shared("clean-reserved-start", hm::cli_test::CheckReservedPlaybackStart) ||
      !shared("clean-stage-owner", hm::cli_test::CheckStageOwnsCleanup) ||
      !shared("clean-stamp-kept", hm::cli_test::CheckStampKept) ||
      !shared("clean-flag-values", hm::cli_test::CheckFlagValues)) {
    std::cerr << "FAIL: the NVIDIA cleaner decided a shared cleanup case differently\n";
    fs::remove_all(root);
    return 1;
  }
  const bool selection_replaced = hm::cli_test::CheckSelectedCleanup(
      root / "games/clean-selected",
      [&](const std::vector<const char*>& flags) { return run_clean("clean-selected", flags, nullptr); });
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
  // three launches here end where one without its calibration model ends, after they have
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

  const fs::path reference_game = root / "games" / "unreserved-reference" / "_hockeymon";
  fs::create_directories(reference_game);
  const fs::path reference_config = reference_game / "config.yaml", reference_seam = reference_game / "seam_file.png";
  const std::string reference_yaml =
      "# Before the worker reserves its capture\n"
      "stitching: {stitch_frame_time: '00:00:02'}\n"
      "hstream_ui: {stitching_calibration: {control_points: 750, frame_count: 4, status: pending, invalidation_id: one}}\n";
  std::ofstream(reference_config) << reference_yaml;
  std::ofstream(reference_seam) << "generated seam\n";
  const bool changed_reference_refused = !run_clean(
      "unreserved-reference",
      {"--clean", "--clean-expected-invalidation-id=one", "--options=stitching.stitch_frame_time=00:00:08"},
      nullptr);
  std::ifstream reference_input(reference_config);
  const std::string after_reference((std::istreambuf_iterator<char>(reference_input)), {});
  const bool reference_preserved =
      changed_reference_refused && fs::exists(reference_seam) && after_reference == reference_yaml &&
      run_clean(
          "unreserved-reference",
          {"--clean", "--clean-expected-invalidation-id=one", "--options=stitching.stitch_frame_time=00:00:02.000"},
          nullptr) &&
      !fs::exists(reference_seam);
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
      !selection_replaced || !reference_preserved || !combined_clean_ok || !mismatched_runtime_token_rejected ||
      !incomplete_context_skipped || !incomplete_subconfig_skipped || !configure_only_clean_ok || !one_pass_clean_ok ||
      !malformed_camera_ignored || !missing_tracker_ignored || !no_asset_download) {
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
  return 0;
}
