// The AMD cleanup that starts no runtime: the game's claim and CleanStitching, as the AMD launcher has
// them. This text is compiled twice, each time inside its includer's private namespace: by the launcher,
// AmdPipelineApp.cpp, where it stood, and by the start-up's AMD side of the one application,
// amd_sides/Startup.cpp, which cleans behind the start-up call. It is one text so that the two programs
// clean alike; it becomes a source of its own when the launcher goes
// (docs/gpu-backend-one-application-plan.md, units 23 and 34).
//
// An includer has, before this line: the headers the text names; `interrupted`, an atomic that holds the
// signal a stop came by, and `Stop`, the handler that sets it; `Failure`, the exception that carries a
// status; and `Status`, `Take` and `Require`, which throw one. The launcher's are at the head of its file.

void ClaimPipelineGame(const std::filesystem::path& game, std::filesystem::path& owned_game, std::string& owned_token) {
  auto admission = Take(hm::game_operation::Mutation(game));
  // Waiting for the game lock can take indefinitely and we own nothing yet.
  // Once it is held, keep cancellation cooperative through main's owner release.
  std::signal(SIGTERM, Stop);
  std::signal(SIGINT, Stop);
  const auto current = Take(admission->Read());
  if (current) {
    Status(admission->Authorize(hm::game_operation::Authorization(game)));
  } else {
    const auto token = Take(hm::game_operation::NewToken());
    auto owner = hm::game_operation::LocalOwner("pipeline", token, token);
    Status(admission->Claim(owner));
    owned_game = game;
    owned_token = token;
    hm::game_operation::RegisterAuthorization(owned_game, owned_token);
    ::setenv("HSTREAM_GAME_OPERATION_GAME", owned_game.c_str(), 1);
    ::setenv("HSTREAM_GAME_OPERATION_TOKEN", owned_token.c_str(), 1);
  }
}

void CleanStitching(
    const hm::program::AmdPipelineOptions& args,
    std::filesystem::path& owned_game,
    std::string& owned_token) {
  using namespace hm::stitching;
  const char* runtime_owner = std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  Require(
      !args.expected_invalidation || !runtime_owner || !*runtime_owner || *args.expected_invalidation == runtime_owner,
      "--clean-expected-invalidation-id conflicts with HSTREAM_CALIBRATION_INVALIDATION_ID");
  auto applications = args.applications;
  if (applications.empty()) {
    const auto runtime = hm::pipeline_internal::select_runtime_paths("/proc/self/exe", std::filesystem::current_path());
    applications.push_back((runtime.root / "configs/ds_hockey_app_config.yaml").string());
  }
  for (const std::filesystem::path application : applications) {
    if (application.extension() != ".yaml" && application.extension() != ".yml")
      continue;
    const auto launch = Take(
        hm::program::LoadProgramLaunchConfig(
            args.game, application, args.options, args.settings_overlay, hm::program::LaunchStages::kCleanStitching));
    const auto& config = launch.configuration.values;
    const auto flag = [&](const char* key) {
      return hm::parse_one_pass_bool(hm::get_node(config, key).value_or(YAML::Node()), false);
    };
    if (!flag("pipeline.application.complete-configuration") || !hm::StitcherOwnsCleanup(config))
      continue;
    ClaimPipelineGame(launch.game, owned_game, owned_token);
    // The desktop may own this recording on the cleaner's behalf. That claim
    // remains the authority through every edit and the final deletion.
    const auto operation_token = hm::game_operation::Authorization(launch.game);
    if (interrupted.load(std::memory_order_relaxed))
      throw Failure(absl::CancelledError("Stitching cleanup cancelled"));
    auto saved = YAML::Clone(launch.saved_game);
    std::string owner = args.expected_invalidation.value_or("");
    const bool active = flag("pipeline.hmstitcher.enable");
    // One hold of the artifact and configuration locks covers the checks, an explicit
    // reference edit, the cancellation of a pending view edit and the deletion. Admission
    // can wait behind another game owner, so the eligible stage's snapshot is compared
    // with the file first.
    const auto artifacts = Take(HuginProject::RecoverAndLock(launch.game));
    const auto lock = Take(GameConfigTransactionLock::Acquire(launch.game));
    const auto path = hm::game_storage::StatePath(launch.game, "config.yaml");
    const bool has_config = std::filesystem::exists(path);
    const auto latest = has_config ? YAML::LoadFile(path.string()) : YAML::Node(YAML::NodeType::Map);
    if (YAML::Dump(latest) != YAML::Dump(saved))
      throw Failure(absl::AbortedError("Game settings changed before stitching cleanup"));
    Status(recover_player_frame_selection(launch.game, saved).status());
    Status(ValidatePendingStitchingCleanup(
        saved,
        config,
        launch.configuration.ranks,
        args.saved_stitch_time.has_value(),
        /*owned=*/args.expected_invalidation.has_value()));
    // A reserved capture overrides inherited defaults. Only settings supplied
    // for this launch can disagree with it. The dedicated edit is reconciled below.
    const auto requested = args.saved_stitch_time
        ? std::nullopt
        : hm::get_node(launch.configuration.layers.back(), "stitching.stitch_frame_time");
    const auto& layers = launch.configuration.layers;
    const auto lower = requested || args.saved_stitch_time
        ? hm::config::MergeNodes(YAML::Clone(layers.at(0)), YAML::Clone(layers.at(1)), false)
        : YAML::Node();
    Status(ValidateStitchingCleanupReference(saved, lower, requested));
    // A completed capture edit checks the live output owner. An abandoned legacy
    // generation is retired in this document, which a refusal below never publishes.
    Status(reconcile_stitching_cleanup_output_locked(launch.game, saved));
    StitchFrameTimeEdit edit;
    if (args.saved_stitch_time) {
      edit = Take(ReconcileStitchingCleanupReference(
          saved,
          lower,
          config,
          hm::stitch_frame_time_to_nanoseconds(*args.saved_stitch_time),
          owner,
          launch.configuration.ranks));
      if (edit.changed)
        owner = saved["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>();
    }
    if (args.start || hm::get_node(layers.back(), "playback.start_seconds")) {
      const auto start =
          args.start ? *args.start : Take(hm::program::ResolveProgramPlaybackStart(launch.configuration));
      Status(ValidateStitchingCleanupPlaybackStart(saved, start));
    }
    owner = Take(ResolveStitchingCleanupOwner(saved, owner, active));
    // A stage whose stitcher is active resumes the pending generation it finds, as a guard
    // would, and the worker then wants that generation's whole stamp. An edit that started a
    // generation has stamped it with the launch's sampling and checked the stamp; one that only
    // dropped a redundant reference has not.
    if (!edit.changed && !owner.empty() && !args.expected_invalidation)
      Status(ValidatePendingStitchingCleanup(
          saved, config, launch.configuration.ranks, /*edit_reference=*/false, /*owned=*/true));
    const bool from_points = args.clean == hm::program::AmdCleanMode::kControlPoints ||
        !Take(player_frame_selection_fingerprint(saved)).empty() ||
        (active && !owner.empty() &&
         hm::get_node_value(saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "features");
    // An explicit clean supersedes a pending view edit. The other cleaners cancel it in a
    // transaction of its own; this one, in the document it publishes below.
    const bool view_edit = HasStitchingReframeIntent(saved);
    if (view_edit)
      CancelStitchingReframeIntentLocked(saved);
    // The last look for a stop, before the first write. A stop that arrives earlier
    // leaves the game as it was, and a cleanup that has started writing finishes.
    const auto active_operation = lock->RequireActiveOperation(operation_token);
    if (absl::IsCancelled(active_operation))
      Stop(SIGTERM);
    Status(active_operation);
    if (interrupted.load(std::memory_order_relaxed))
      throw Failure(absl::CancelledError("Stitching cleanup cancelled"));
    // The edit is durable before an artifact goes, so a failed publication removes nothing.
    if (edit.publish || view_edit)
      Status(publish_game_config(launch.game, YAML::Dump(saved) + "\n"));
    hm::ScopedStepTimer timer("calibration", "invalidate", from_points ? "control-points" : "all");
    Status(clean_stitching_artifacts_locked(
        launch.game, saved, has_config || edit.publish || view_edit, /*preserve_synchronized_inputs=*/from_points));
    return;
  }
  throw Failure(absl::FailedPreconditionError("No active hmstitcher configuration is eligible for cleaning"));
}
