"""The desktop's main window's line: every word, key and variable of it, and the lines the cases play.

The main window launches its runner with the words HStreamWindow::pipelineArguments makes, the one word
HStreamWindow::startPipeline writes behind them, and the environment startPipeline gives the process
(src/apps/hstream-ui/HStreamWindow.cpp). This is the list of what those two functions and the functions
they call for it write: for each word, each key of `--options` and each variable, the text of the window's
source that makes it, when the window sends it, and what the one application for AMD does with it ON A LINE
THE START-UP SEES PLAY (a calibrated game): `PLAYED` as the AMD launcher plays it, by the unit that plays
it; `OPEN`, a setting of the calibration's that a table's line opens; `REFUSED` by the start-up, with whose
it is to open; `NEVER` on a line that plays, because the window sends it only where it calibrates or runs
another backend.

amd_window_line_statements_test holds the list to the source, in the places it reads, which its head names:
every word those places write has its entry here and every entry stands there, as often as it says, and
every statement a word of pipelineArguments stands under is a statement of the list, with the declarations
those statements read (GOVERNING, DECIDED_BY), so that WHEN a word is sent is the window's own text and not a
reading of it. A word, a key or a variable those places gain, and a condition of pipelineArguments that
changes, fail that test until the list has them. What is made anywhere else is not seen: the value a word or
a variable is given, a statement of a control's function beyond its strings, its fields and the statements
named here, the condition a variable is set under, and the process guard the window starts its runner under
(SupervisedProcess.cpp), which stands between the window and the runner and names itself in the parent's
variable. The cases (AmdWindowLineCases.py) build their lines from the same list (`words`, `started_words`,
`environment`): the desktop is never started for them.
docs/gpu-backend-one-application-plan.md, unit 30h.
"""

from collections import namedtuple

PLAYED, OPEN, REFUSED, NEVER = "played", "open", "refused", "never"

# One word of the line. `literal` is the string of the window's source that makes it, as it stands between
# its quotes there; `count` is how often that string stands in the function; `key` is the setting an option
# names, where the word is one.
Word = namedtuple("Word", "literal count when plays by key", defaults=(None,))

# HStreamWindow::pipelineArguments, in the function's order.
WORDS = [
    Word("--output-label=", 1, "always, also with no text", PLAYED, "unit 24"),
    Word("-g", 1, "always", PLAYED, "unit 24"),
    Word("--enable-sources=URI-MULTIPLE", 1, "always", PLAYED, "unit 24"),
    Word("--render-realtime", 1, "Play at normal speed with Render on", PLAYED, "unit 28"),
    Word("--force-reconfigure", 1, "Restart Stage", NEVER, "a line that calibrates: unit 30i"),
    Word("--clean-expected-invalidation-id=%1", 1, "the window holds a calibration's owner", NEVER,
         "a line that calibrates: unit 30i"),
    Word("--stitching-calibration-only", 1, "Stitching Calibration mode", PLAYED, "units 24, 29b"),
    Word("--stitching-calibration-with-ice-mask", 1, "that mode with the ice mask's review switched on", PLAYED,
         "unit 30a, where the game has its mask; under the stitched monitor since unit 30b; no case sets it"),
    Word("-c", 2, "always: the structural file of the window's configuration", PLAYED,
         "unit 31a, where it is the configuration directory's own file"),
    Word("--enable-sinks=%1", 2, "always", PLAYED, "units 24, 26, 28, 29b, 31e"),
    Word("--show", 2, "Render on, or a window the desktop embeds", PLAYED,
         "unit 30e, with the render sink among the line's sinks"),
    Word("--show-scaled=%1", 1, "Stitching Calibration mode with Render on and no embedded window", PLAYED,
         "unit 31h: the panorama's own window, of the size the configurator writes for the ratio"),
    Word("--options=%1", 1, "Stitching Calibration mode or a pending calibration: the constant group", PLAYED,
         "the mux's five: named, outside the calibration's settings; pipeline.hmstitcher.show: open at the "
         "desktop's value by kOpenCalibrationSettings (unit 30e)"),
    Word("--options=pipeline.hmstitcher.calibration-frame-count=%1", 1, "the same", OPEN,
         "kOpenCalibrationSettings (unit 30a)", "pipeline.hmstitcher.calibration-frame-count"),
    Word("--start-time=%1", 1, "always", PLAYED, "unit 24"),
    Word("--options=playback.realtime=%1", 1, "always", PLAYED, "named: unit 28's pace", "playback.realtime"),
    Word("--options=stitching.sync_method=%1", 1, "always", OPEN,
         "kOpenPlaybackSettings (unit 30h), where it is the method the launch resolves without it",
         "stitching.sync_method"),
    Word("--stitch-frame-time=%1", 1, "a reference that is not the default", PLAYED,
         "unit 30a, where it is the saved calibration's; under the stitched monitor since unit 30b"),
    Word("--ui-preview-windows=%1", 1, "a window the desktop embeds", PLAYED, "units 28, 29b"),
    Word("--ui-preview-active=%1", 1, "the same", PLAYED, "units 28, 29b"),
    Word("--options=pipeline.hmstitcher.properties.high-bit-depth=%1", 1, "always", OPEN,
         "kOpenPlaybackSettings (unit 30h), where its mode is the one the launch resolves without it, or no "
         "kept frame is of another precision than it gives, eight bits as ten (unit 30k)",
         "pipeline.hmstitcher.properties.high-bit-depth"),
    Word("--options=stitching.post_stitch_rotate_degrees=%1", 1, "the Rotation control was moved", OPEN,
         "kOpenPlaybackSettings (unit 25); another angle than the saved output's: unit 30c",
         "stitching.post_stitch_rotate_degrees"),
    Word("--options=stitching.canvas_renderer=%1", 1, "always", OPEN, "kOpenPlaybackSettings (unit 25)",
         "stitching.canvas_renderer"),
    Word("--options=stitching.blend_mode=%1", 1, "always, but for a mode the live path cannot run", OPEN,
         "kOpenPlaybackSettings (unit 25)", "stitching.blend_mode"),
    Word("--options=stitching.blend_feather_fraction=%1", 1, "the alpha blend", OPEN,
         "kOpenPlaybackSettings (unit 25)", "stitching.blend_feather_fraction"),
    Word("--options=runtime.gpu_memory_profile=%1", 1, "the session chose a memory profile", PLAYED,
         "named; the application's own reading, as on NVIDIA (the AMD launcher reads none): listed",
         "runtime.gpu_memory_profile"),
    Word("--options=video_out.tone.shadow_lift_percent=%1", 1, "always", PLAYED, "named: the tone, unit 27",
         "video_out.tone.shadow_lift_percent"),
    Word("--options=video_out.tone.lift_shadow_black_point=%1", 1, "always", PLAYED, "named: the tone, unit 27",
         "video_out.tone.lift_shadow_black_point"),
    Word("--options=video_out.tone.exposure=%1", 1, "always", PLAYED, "named: the tone, unit 27",
         "video_out.tone.exposure"),
    Word("--options=hstream_ui.hockeymon.detector.model=", 1, "the HockeyMON runner", NEVER, "another backend's",
         "hstream_ui.hockeymon.detector.model"),
    Word("--options=hstream_ui.hockeymon.detector.precision=", 1, "the HockeyMON runner", NEVER,
         "another backend's", "hstream_ui.hockeymon.detector.precision"),
    Word("--options=hstream_ui.hockeymon.detector.engine=", 1, "the HockeyMON runner", NEVER, "another backend's",
         "hstream_ui.hockeymon.detector.engine"),
    Word("--options=pipeline.primary-gie.config-file=%1", 1, "Program, a changed detector", PLAYED,
         "named: the detector's file, unit 25", "pipeline.primary-gie.config-file"),
    Word("--options=pipeline.primary-gie.model-engine-file=%1", 1, "Program, a changed detector", PLAYED,
         "named; NVIDIA's engine, which no AMD program reads: listed", "pipeline.primary-gie.model-engine-file"),
    Word("--options=pipeline.primary-gie.tiled-inference.enable=%1", 1, "Program, always", PLAYED, "unit 25",
         "pipeline.primary-gie.tiled-inference.enable"),
    Word("--options=rink.tracking.cam_ignore_referees=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_ignore_referees"),
    Word("--options=rink.tracking.cam_ignore_goalies=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_ignore_goalies"),
    Word("--options=rink.tracking.cam_ignore_largest=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_ignore_largest"),
    Word("--options=rink.tracking.cam_ignore_largest_count=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_ignore_largest_count"),
    Word("--options=rink.tracking.cam_ignore_oversized=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_ignore_oversized"),
    Word("--options=rink.tracking.cam_oversized_percent=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.tracking.cam_oversized_percent"),
    Word("--options=rink.camera.follower_box_scale_width=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.camera.follower_box_scale_width"),
    Word("--options=rink.camera.follower_box_scale_height=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.camera.follower_box_scale_height"),
    Word("--options=rink.camera.zoom_in_aggressiveness=%1", 1, "Program, always", PLAYED, "named: the camera",
         "rink.camera.zoom_in_aggressiveness"),
    Word("--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=%1", 1,
         "Program with the DriveGPT database on", PLAYED, "units 31a, 31e",
         "pipeline.ds-playtracker.private-properties.telemetry-db-dir"),
    Word("--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=%1", 1,
         "Program with the DriveGPT database on", PLAYED, "units 31a, 31e",
         "pipeline.ds-playtracker.private-properties.telemetry-game-id"),
    Word("--options=hstream_ui.job.capture_telemetry=%1", 1, "always", OPEN, "kOpenPlaybackSettings (unit 26)",
         "hstream_ui.job.capture_telemetry"),
    Word("--options=rink.scoreboard.scoreboard_scale=%1", 1, "the scoreboard's scale was moved", PLAYED,
         "named; a board in use: unit 30d", "rink.scoreboard.scoreboard_scale"),
    Word("--options=rink.scoreboard.%1=%2", 1, "a flip of the scoreboard was moved", PLAYED,
         "named; a board in use: unit 30d"),
    Word("--options=rink.scoreboard.position=", 1, "the scoreboard's position is not the saved one", PLAYED,
         "named; a board in use: unit 30d", "rink.scoreboard.position"),
    Word("--options=rink.scoreboard.display=", 1, "the scoreboard's display is not the saved one", PLAYED,
         "named; a board in use: unit 30d", "rink.scoreboard.display"),
    Word("--options=rink.scoreboard.readings.layout=", 1, "the reading layout is not the saved one", PLAYED,
         "named; a board in use: unit 30d", "rink.scoreboard.readings.layout"),
    Word("--options=rink.scoreboard.readings.per_second=%1", 1, "the reading rate is not the saved one", PLAYED,
         "named; a board in use: unit 30d", "rink.scoreboard.readings.per_second"),
    Word("--options=rink.scoreboard.readings.record=%1", 1,
         "Program, where Keep timeline AND an archive on the line is not the saved choice: `false` on every Play "
         "without an archive of a game whose settings keep a timeline", PLAYED,
         "named; unit 26's timeline, which a launch without an archive is told not to keep",
         "rink.scoreboard.readings.record"),
    Word("--options=rink.scoreboard.teams.%1.", 1, "the generated graphic, a side that is not the saved one", PLAYED,
         "named; a board in use: unit 30d"),
    Word("--options=pipeline.hmaudio.enable=1", 1, "always", PLAYED, "units 26, 28", "pipeline.hmaudio.enable"),
]

# HStreamWindow::startPipeline, between the arguments pipelineArguments returns and the process they are given
# to: the one word it writes behind them, the statement that word stands under, and every other line of that
# stretch that names the arguments, none of which changes them (the function of the pretrained assets takes
# them as they are: PRETRAINED_ASSETS is its signature).
START_WORDS = [
    Word("--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=%1", 1,
         "a managed run that records: the directory of the run's manifest, behind the word of the same key that "
         "pipelineArguments wrote for the output root's directory of the game; the later one is the launch's",
         PLAYED, "units 31a, 31e", "pipeline.ds-playtracker.private-properties.telemetry-db-dir"),
]
START_FROM = "QStringList args = pipelineArguments(false, false, &telemetry_error);"
START_TO = "pipeline_process_->setArguments(args);"
START_UNDER = ["if (!managed_archive_manifest_.isEmpty() && active_run_telemetry_requested_) {"]
START_READS = [
    "if (!setupPretrainedAssets(args)) {",
    "args.begin(), args.end(), [](const QString& argument) { "
    "return argument.startsWith(\"--ui-preview-windows=\"); });",
]
PRETRAINED_ASSETS = "bool HStreamWindow::setupPretrainedAssets(const QStringList& pipeline_args) {"

# The three controls whose own functions add words to the line, where pipelineArguments calls them
# (`call` stands once in it), with the words each function writes, as the strings of its own source.
Control = namedtuple("Control", "call source function when plays by literals")
CONTROLS = [
    Control("rink_framing_controls_->arguments()", "RinkFramingControls.cpp", "RinkFramingControls::arguments",
            "Program, always: the four switches at 0 or 1", PLAYED, "units 31b, 31e",
            ["--options=pipeline.ds-playtracker.private-properties.%1=%2"]),
    Control("player_analytics_controls_->arguments()", "PlayerAnalyticsControls.cpp",
            "PlayerAnalyticsControls::arguments", "Program, always: every switch, a model of a switch that is on",
            PLAYED, "named at false; true is refused by the AMD launcher's admission, final for the 34 units",
            ["--options="]),
    Control("telemetry_replay_controls_->arguments(&error, validate_telemetry)", "TelemetryReplayControls.cpp",
            "TelemetryReplayControls::arguments", "Program, always: the replay's mode and the planned camera",
            PLAYED, "units 31a, 31e",
            ["--options=rink.camera.look_ahead.enabled=", "--options=telemetry.reuse.mode=",
             "--require-telemetry-replay", "--options=telemetry.reuse.mode=",
             "--options=telemetry.reuse.database=", "--options=telemetry.reuse.run_id="]),
]

# The four switches of the rink framing's control, as its source lists them, and the player analytics'
# switches with the second key each is written under, in the order of the control's fields.
RINK_FRAMING_KEYS = ["rink-camera-enable", "rink-camera-anticipate", "rink-camera-frame-goals",
                     "rink-camera-adaptive-zoom"]
ANALYTICS = "pipeline.player-analytics."
ANALYTICS_SWITCHES = [
    (ANALYTICS + "pose.enable", None),
    (ANALYTICS + "jersey.enable", None),
    (ANALYTICS + "action.enable", None),
    ("team.enabled", ANALYTICS + "team.enable"),
    ("pipeline.tracker.reid-enable", None),
    ("plot.plot_pose", ANALYTICS + "draw-pose"),
    (ANALYTICS + "pose.continuous-drawing", None),
    ("plot.plot_jersey_numbers", ANALYTICS + "draw-jerseys"),
    ("plot.plot_actions", ANALYTICS + "draw-actions"),
    ("plot.plot_teams", ANALYTICS + "draw-teams"),
    ("plot.plot_individual_player_tracking", "pipeline.hmplaycropper.plot-player-tracking"),
]
# The one switch whose words are left out while its box is untouched.
ANALYTICS_UNTOUCHED = "plot.plot_individual_player_tracking"
# The control's fields that are no switch, in its constructor's order, by key, second key and kind. A model,
# a bundle, a rate, a mode and the tracker's file are written only while the switch of their feature is on,
# which the AMD launcher's admission refuses, so no line that plays has one. The side is another matter: its
# two words are on every line of a game whose settings name which sweater is Home's (or whose control the
# operator cleared, as `null`), played as named: the rink map's colours on a preview and an archive (units 28
# and 31b), and no setting of the calibration's.
ANALYTICS_FIELDS = [
    (ANALYTICS + "pose.model", None, "model"),
    (ANALYTICS + "pose.bundle", None, "path"),
    (ANALYTICS + "pose.rate-hz", None, "rate"),
    (ANALYTICS + "jersey.model", None, "model"),
    (ANALYTICS + "jersey.bundle", None, "path"),
    (ANALYTICS + "jersey.roi-mode", None, "roi"),
    (ANALYTICS + "action.model", None, "model"),
    (ANALYTICS + "action.bundle", None, "path"),
    (ANALYTICS + "team.model", None, "model"),
    (ANALYTICS + "team.bundle", None, "path"),
    ("game.home_is_dark", ANALYTICS + "home-is-dark", "side"),
    ("pipeline.tracker.reid-model", None, "model"),
    ("pipeline.tracker.reid-config-file", None, "path"),
]
ANALYTICS_SIDE = ("game.home_is_dark", ANALYTICS + "home-is-dark")
# The switch the side's field stands behind in the control.
ANALYTICS_SIDE_BEHIND = "team.enabled"
# The statements of the control's function that leave a field's words out or write a side's, as they stand.
ANALYTICS_GUARDS = [
    'if (field.key == "plot.plot_individual_player_tracking" && !changed(field))',
    "if (field.kind == Kind::kSide) {",
    "if (side.isEmpty() && !changed(field))",
    'append(field.key, side.isEmpty() ? QString("null") : side);',
    'append(field.native_alias, side.isEmpty() ? QString("null") : side);',
    "if (field.kind == Kind::kFlag) {",
    "if (!enabled)",
]

# The names HStreamWindow::enabledSinkNames gives the line's sinks, and what each is on a line that plays.
SINKS = {
    "RENDER": (PLAYED, "units 28, 29b"),
    "FAKE": (PLAYED, "units 24, 25"),
    "ENCODE_FILE": (PLAYED, "unit 26"),
    "ENCODE_PROGRAM_4K_FILE": (PLAYED, "unit 26"),
    "ENCODE_PROGRAM_MOBILE_FILE": (PLAYED, "unit 26"),
    "ENCODE_STITCHED_FILE": (PLAYED, "unit 26 on Program's line; on the stitched line refused by both programs"),
    "RTMP": (REFUSED, "final: the AMD launcher refuses a network sink too"),
    "RTSP": (REFUSED, "final: the AMD launcher refuses a network sink too"),
}
# The window's archives in the order its line names them: the order of its toggles' names.
ARCHIVES = ["ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"]

# The window's constants, at their literal values.
CONSTANT_GROUP = ("pipeline.streammux.batch-size=2,pipeline.streammux.sync-inputs=0,"
                  "pipeline.streammux.batched-push-timeout=2147483647,"
                  "pipeline.streammux.frame-num-reset-on-stream-reset=0,"
                  "pipeline.streammux.frame-num-reset-on-eos=0,pipeline.hmstitcher.show=0")
CONSTANTS = {
    "kStitchedPreviewPipelineOptions": CONSTANT_GROUP,
    "kExternalStitchedPreviewRenderScale": "0.3012048193",
    "kDefaultStitchCalibrationFrameCount": "4",
}
# The one key of the group that is a setting of the calibration's: another unit's line of the playback's table.
GROUPS_CALIBRATION_KEY = "pipeline.hmstitcher.show=0"

# Statements of pipelineArguments that the lines below follow: which words a state of the window gives.
GUARDS = [
    ("if (!standalone && render_video && realtime_playback_toggle_ && realtime_playback_toggle_->isChecked())", 1),
    ("if (calibration_only) {", 2),
    ("if (embed_render_window && !sinks.contains(\"RENDER\")) {", 1),
    ("if (render_video || embed_render_window) {", 2),
    ("if (render_video && !embed_render_window) {", 1),
    ("if (calibration_only || (!standalone && calibration_pending_)) {", 1),
    ("if (!frame_time.isEmpty() && frame_time != default_stitch_frame_time_) {", 1),
    ("if (embed_render_window) {", 2),
    ("const bool have_required_windows = add_window(\"stitched\", stitched_render_target_) &&", 1),
    ("(calibration_only || add_window(\"program\", preview_render_target_));", 1),
    ("add_window(QString(\"source%1\").arg(camera_index), camera_preview_render_targets_[camera_index]);", 1),
    (".arg(render_video ? (initial_channel.isEmpty() ? \"program\" : initial_channel) : \"none\");", 1),
    ("if (!calibration_only) {", 1),
    ("if (capture_telemetry) {", 1),
    ("if (!job_export) {", 1),
]

# WHEN A WORD IS SENT, as the window's own text. Every statement of pipelineArguments that a word stands under,
# in the function's order: each `if`, `else` and `for` around a statement that writes the arguments, and
# around a `continue` or a `return` that leaves a word out (an `else` with the condition it is the other side
# of; the lambda that adds a window with its two ways out).
GOVERNING = [
    "if (!standalone && render_video && realtime_playback_toggle_ && realtime_playback_toggle_->isChecked())",
    "if (!standalone && active_force_reconfigure_)",
    "if (!standalone && !active_calibration_invalidation_id_.isEmpty())",
    "if (calibration_only) {",
    "if (!standalone && stitchingIterationSettings().paint_rink_mask)",
    "if (render_video || embed_render_window) {",
    "if (render_video && !embed_render_window) {",
    "if (calibration_only) { ... } else {",
    "if (render_video || embed_render_window) {",
    "if (calibration_only || (!standalone && calibration_pending_)) {",
    "if (!frame_time.isEmpty() && frame_time != default_stitch_frame_time_) {",
    "if (embed_render_window) {",
    "auto add_window = [&preview_windows](const QString& channel, QWidget* target) {",
    "if (!target)",
    "if (window_id == 0)",
    "if (have_required_windows) {",
    "if (!job_export && stitch_rotation.has_value()) {",
    "if (blendMode() != kUnrepresentableBlendData) {",
    'if (blendMode() == "alpha") {',
    "if (!gpu_memory_profile.isEmpty())",
    "if (!calibration_only) {",
    "if (rink_framing_controls_)",
    "if (player_analytics_controls_)",
    "if (backend_.isHockeyMon() && !detectorPrecision().isEmpty()) {",
    'if (detectorPrecision() == "int8" && prepared_int8_model_ == detectorModel() && '
    "!prepared_int8_engine_.isEmpty())",
    "if (backend_.isHockeyMon() && !detectorPrecision().isEmpty()) { ... } else if "
    "(!detectorPrecision().isEmpty() && detectorSelectionChanged()) {",
    "if (!backend_.isHockeyMon() && tiled_detection_check_)",
    "if (!backend_.isHockeyMon() && telemetry_replay_controls_) {",
    "if (validate_telemetry && !error.isEmpty()) {",
    "if (capture_telemetry) {",
    "if (!job_export) {",
    "if (!isCalibrationRun() && scoreboard_scale_spin_ && scoreboard_scale_spin_->value() != "
    "saved_scoreboard_scale_)",
    "for (const auto& flip : scoreboard_flips_) {",
    "if (!isCalibrationRun() && flip.check && flip.check->isChecked() != flip.saved)",
    "if (!isCalibrationRun() && scoreboard_position_combo_ && "
    "scoreboard_position_combo_->currentData().toString() != saved_scoreboard_position_)",
    "if (!calibration_only && !backend_.isHockeyMon() && scoreboard_display_combo_) {",
    "if (export_graphic || mode != saved_scoreboard_display_)",
    "if (export_graphic || layout != saved_scoreboard_layout_) {",
    "if (scoreboard_reading_rate_spin_->value() != saved_scoreboard_reading_rate_)",
    "if (keeps_timeline != saved_scoreboard_timeline_)",
    "if (scoreboardGraphicSelected()) {",
    "for (size_t i = 0; i < scoreboard_teams_.size(); ++i) {",
    "if (!job_export && scoreboard_teams_[i] == saved_scoreboard_teams_[i])",
]
# The declarations of pipelineArguments those statements read, and the ones these read in turn: a word's
# condition is these with the statements over it. So Keep timeline's word is sent where the box AND an
# archive on the line is not the saved choice, which is every Play without an archive of a game that keeps a
# timeline.
DECIDED_BY = [
    "const bool render_video = !job_export && (!render_video_toggle_ || render_video_toggle_->isChecked());",
    "const bool calibration_only = isCalibrationRun() || (job_export && enabledSinkNames(true) == "
    'QStringList{"ENCODE_STITCHED_FILE"});',
    "const bool embed_render_window = !standalone && (hockeyMonProgram() || "
    "hm::ui_internal::supports_x11_embedding(QGuiApplication::platformName()) || test_embedded_preview);",
    "const QString frame_time = standalone ? stitchFrameTime() : active_stitch_frame_time_;",
    'const bool have_required_windows = add_window("stitched", stitched_render_target_) && '
    '(calibration_only || add_window("program", preview_render_target_));',
    "const auto stitch_rotation = !standalone && !active_run_game_id_.isEmpty() ? "
    "active_stitch_rotation_override_ : stitchRotationOverride();",
    "const QString gpu_memory_profile = !standalone && !active_run_game_id_.isEmpty() ? "
    "active_gpu_memory_profile_ : (gpu_memory_profile_user_selected_ && gpu_memory_profile_combo_ ? "
    "gpu_memory_profile_combo_->currentData().toString() : QString());",
    "const bool capture_telemetry = !calibration_only && (!standalone && !active_run_game_id_.isEmpty() ? "
    "active_run_telemetry_requested_ : drivegpt_csv_toggle_ && drivegpt_csv_toggle_->isChecked());",
    "const bool export_graphic = job_export && scoreboardGraphicSelected();",
    "const QString mode = scoreboard_display_combo_->currentData().toString();",
    "const QString layout = export_graphic ? resolvedScoreboardLayout(scoreboardLayout()) : scoreboardLayout();",
    "const bool keeps_timeline = scoreboard_timeline_check_->isChecked() && archives;",
    'const bool test_embedded_preview = !qgetenv("HSTREAM_UI_TEST_RUNNER").isEmpty() && '
    'qEnvironmentVariableIsSet("HSTREAM_UI_TEST_FORCE_EMBEDDED_PREVIEW");',
    "const bool archives = std::any_of(routes.begin(), routes.end(), [](const QString& sink) { return "
    'sink.startsWith("ENCODE_"); });',
    "const QStringList routes = enabledSinkNames(job_export);",
]
# How many statements of pipelineArguments write the arguments: each stands under GOVERNING's alone.
STATEMENTS_OF_ARGS = 57

# One variable of the launch's environment: how often the window's function sets it and takes it out.
Variable = namedtuple("Variable", "name inserted removed when plays by")

# HStreamWindow::startPipeline, from the process's environment to the launch.
VARIABLES = [
    Variable("hm::stitching::failure::kBindingEnvironment", 1, 1, "always: the failure analysis' binding", PLAYED,
             "the shared configurator's context record; no case sets it"),
    Variable("HM_GAME_DIR", 1, 0, "always", PLAYED, "unit 24"),
    Variable("HM_CONFIG_ROOT", 1, 0, "where the window has a configuration root", PLAYED,
             "unit 24, where it gives the program's own structural file"),
    Variable("HM_OUTPUT_WORK_DIR", 2, 0, "an archive or the DriveGPT database is asked for", PLAYED,
             "a managed run: units 26, 31a, 31e; a case's supervisor, the finalizer, does not give it, and no "
             "case sets it"),
    Variable("HSTREAM_ARCHIVE_RUN_ID", 1, 1, "the same", PLAYED, "a managed run: units 26, 31a, 31e"),
    Variable("HSTREAM_JOB_MANIFEST", 1, 1, "the same", PLAYED,
             "a managed run: units 26, 31a, 31e; on the stitched line refused by both programs"),
    Variable("HSTREAM_RUNTIME_CACHE_DIR", 1, 0, "the same", PLAYED, "a managed run: units 26, 31a, 31e"),
    Variable("HSTREAM_RINK_LEVELING_FLOW", 1, 1, "a pending calibration with the leveling dialog", NEVER,
             "a line that calibrates: units 30f, 30i"),
    Variable("HSTREAM_RINK_MASK_PAINT_FLOW", 1, 1, "the ice mask's review is switched on", PLAYED,
             "passed on a line that plays, where the saved mask is marked reviewed; a calibration under it: unit 30f"),
    Variable("HSTREAM_PROJECTION_CROP_FLOW", 1, 1, "the crop dialog is switched on, as the baseline has it", PLAYED,
             "passed on a line that plays: nothing asks it there; a calibration under it: unit 30f"),
    Variable("HM_MAX_CONTROL_POINTS", 1, 0, "a pending calibration", NEVER, "a line that calibrates: unit 30i"),
    Variable("HM_STITCH_CALIBRATION_FRAME_COUNT", 1, 0, "a pending calibration", NEVER,
             "a line that calibrates: unit 30i"),
    Variable("HSTREAM_CALIBRATION_PENDING", 1, 0, "a pending calibration", NEVER,
             "a line that calibrates: unit 30i"),
    Variable("HSTREAM_CALIBRATION_START_STAGE", 1, 0, "a pending calibration", NEVER,
             "a line that calibrates: unit 30i"),
    Variable("HSTREAM_CALIBRATION_INVALIDATION_ID", 1, 0, "the window holds a calibration's owner", NEVER,
             "a line that calibrates: unit 30i"),
    Variable("HSTREAM_RENDER_AUDIO_MUTED", 1, 0, "always", PLAYED, "unit 28"),
    Variable("HSTREAM_UI_PREVIEW_OVERLAYS", 1, 0, "always", PLAYED, "unit 28"),
    Variable("HSTREAM_UI_PREVIEW_RINK_MAP", 1, 0, "always", PLAYED, "unit 28; not drawn on the stitched line"),
    Variable("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", 1, 0, "always", PLAYED, "unit 28"),
    Variable("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", 1, 0, "always", PLAYED, "unit 28"),
    Variable("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", 1, 0, "always", PLAYED, "unit 28"),
    Variable("HSTREAM_UI_PARENT_PID", 1, 0, "always", PLAYED, "units 22, 31a"),
    Variable("HSTREAM_GAME_OPERATION_GAME", 1, 0, "always: the desktop's own claim of the game", PLAYED,
             "unit 24; no case is a desktop, and none sets it"),
    Variable("HSTREAM_GAME_OPERATION_TOKEN", 1, 0, "always: the desktop's own claim of the game", PLAYED,
             "unit 24; no case is a desktop, and none sets it"),
    Variable("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", 1, 1, "every launch of the native runner", PLAYED,
             "unit 30d, where its value is an absolute path of a directory, as the window's is: a pause of the "
             "process then pauses the pipeline and keeps the picture for the layout's editor"),
]
# What two more functions of the window do to that environment for the native runner, and what the desktop's
# own main gives every process it starts.
OTHER_VARIABLES = [
    ("applyScoreboardPromptEnvironment", "HM_NO_SCOREBOARD", "always: 0, or 1 where the selector is switched off",
     PLAYED, "the shared selector's and the cropper's own; a board in use: unit 30d"),
    ("prepareBackendPreview", "HSTREAM_UI_BACKEND_SESSION", "taken out for the native runner", NEVER,
     "another backend's"),
    ("prepareBackendPreview", "HM_UI_INITIAL_LAUNCH", "taken out for the native runner", NEVER, "another backend's"),
]
INHERITED = {"GST_GL_WINDOW": "x11"}
# Every statement of startPipeline that hands the launch's environment to a function, in the function's order:
# the two above, the output root's directory (which reads it, twice), the runtime's function and the process.
ENVIRONMENT_HANDED = [
    "applyScoreboardPromptEnvironment(env);",
    "const QString output_work_dir = archive_output_work_dir(env, working_dir);",
    "const QString runtime_error = configure_pipeline_runtime_environment(env, working_dir, "
    "development_bazel_bin_);",
    "prepareBackendPreview(env);",
    "env.insert(\"HM_OUTPUT_WORK_DIR\", archive_output_work_dir(env, working_dir));",
    "pipeline_process_->setProcessEnvironment(env);",
]
# What configure_pipeline_runtime_environment gives every launch in a ROCm build of the desktop (what stands
# under `#ifndef HSTREAM_USE_HIP` is NVIDIA's): a runtime cache, which is the run's own for a managed run and
# otherwise the first of the test's, the account's store and the working directory's that can be written, and
# the working directory's two directories at the head of the plugins' and the libraries' search paths. By the
# one application as by the launcher: under the cache the runtime's selection keeps GStreamer's registry
# where the launch names none (gpu/AmdRuntime), and the stitching library puts a load's private copy of a
# game that lies on a file system it does not trust (stitching/LoadSnapshotScratch); the search paths are the
# loader's and GStreamer's. A case gives a launch that is no managed run a cache of its own; its harness
# finds the libraries and the plugins. (The play tracker's runtime file of a launch that is no managed run
# goes into the game's state whatever this variable holds: the shared configurator's, as on NVIDIA.)
# Three more statements of startPipeline stand between the window and its runner, and no case follows them.
# The window starts its runner in its runtime root (the development root, the installation's, or the desktop's
# own directory), where a case starts its program in the test's directory, and one case in an empty directory
# of its own. And the process the window starts is not the runner: PrepareSupervisedProcess
# (SupervisedProcess.cpp) puts `setsid`, the process guard and a permit's arguments in the program's place,
# with the runner and its words behind them as the guard's command. The runner's words are the window's; its
# parent is the guard, which checks the parent's variable against the desktop and names itself in it for the
# runner (ProcessGuard.cpp); and the claim's two variables become the permit's game and token. The start-up
# reads neither of those two: the claim behind it is the shared application's. A launch under the guard, with
# the desktop itself, is the cutover's to show.
NOT_FOLLOWED = [
    "const QString working_dir = pipelineWorkingDirectory();",
    "pipeline_process_->setWorkingDirectory(working_dir);",
    "const auto supervised = hm::ui::PrepareSupervisedProcess(",
]
RUNTIME_FUNCTION = "QString configure_pipeline_runtime_environment("
RUNTIME_SETS = ['env.insert("HSTREAM_RUNTIME_CACHE_DIR", cache_root);']
RUNTIME_PREPENDS = ["GST_PLUGIN_PATH", "LD_LIBRARY_PATH", "LD_LIBRARY_PATH"]
RUNTIME_CACHE = "HSTREAM_RUNTIME_CACHE_DIR"

# The variable the window names its own directory for the scoreboard layout's picture by.
LAYOUT_FRAMES = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"

# A typed word of the line that both option tables turn into a setting, with the statement of each parser that
# does: the label's, which the window writes on every line, also with no text. A line names that setting as it
# names an option's, and it is no setting of the calibration's: a line that plays is asked nothing of it.
# (The rotation's word is the other such word; the window writes the rotation as an option.)
TYPED_KEYS = {"--output-label=": "output.label"}
TYPED_STATEMENTS = {
    "AmdPipelineOptions.cpp":
        'result.options.emplace_back("output.label=" + hm::output_label::Normalize(raw.output_label));',
    "PipelineApp.cpp":
        'pipeline_options_.push_back({{"output.label", hm::output_label::Normalize(output_label)}});',
}
# The start-up's own lists of the words a line may hold (amd_sides/Startup.cpp, IsAPlaybackLine, with the
# recording's two of amd_sides/RecordingLaunch.h): the options that take a value, the flags that stand bare,
# and the two letters the window writes, each with the option it is. A typed word the list calls played or
# open on a line that plays is a word of these, and one it calls refused is a word of none.
STARTUP_VALUES = ["kPlaybackValues", "kPreviewValues", "kCalibrationValues", "kRecordingValues", "kScaledWindow"]
STARTUP_FLAGS = ["kPlaybackStage", "kPreviewPace", "kPreviewShow", "kCalibrationFlags", "kRecordingFlags"]
STARTUP_LETTERS = {"-g": "game-id", "-c": "cfg-file"}


class Play:
    """One state of the main window at Play, for the native runner on a calibrated game: what the operator
    has switched, with the window's defaults. Every field is a control of the window or a path it holds."""

    def __init__(self, game, structural, **switched):
        self.game = game
        # The structural file of the window's configuration, as pipelineConfigPath gives it.
        self.structural = structural
        self.label = ""
        # Stitching Calibration mode, on a game whose calibration is complete.
        self.calibration_mode = False
        # The desktop embeds its preview windows (an X11 session), and their window ids by channel.
        self.embedded = True
        self.windows = {"stitched": 1001, "program": 1002, "source0": 1003, "source1": 1004}
        self.active = None
        self.render = True
        self.realtime = False
        self.archives = []
        self.drivegpt = True
        # Where the DriveGPT database is written: the output root's directory of the game.
        self.telemetry_directory = None
        self.start = "00:00:00"
        self.frame_count = int(CONSTANTS["kDefaultStitchCalibrationFrameCount"])
        self.sync_method = None
        self.precision = None
        self.crop_dialog = True
        self.paint = False
        self.overlays = []
        self.rink_map = True
        # Keep timeline: as the window loaded it from the launch's settings, unless the operator set it.
        self.keep_timeline = None
        for name, value in switched.items():
            assert hasattr(self, name), name
            setattr(self, name, value)

    def capture_telemetry(self):
        return self.drivegpt and not self.calibration_mode

    def managed(self):
        """Whether the window makes the launch a managed run: an archive, or the database, is asked for."""
        return bool(self.archives) or self.capture_telemetry()


def text(value):
    """A setting's value as the window writes it on its line."""
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, float):
        return "%.17g" % value
    return str(value)


def setting(document, key, default=None):
    """The value a document holds at a dotted key; `default` where it holds none and one is given."""
    for part in key.split("."):
        if default is not None and (not isinstance(document, dict) or part not in document):
            return default
        document = document[part]
    return document


def side_of(document):
    """Which sweater is Home's as a launch's settings name it and as the control writes it, `true` (dark) or
    `false` (light); nothing where they name none. The control reads the canonical key and then the second."""
    for key in ANALYTICS_SIDE:
        named = setting(document, key, "")
        if named is None or named == "":
            continue
        spelled = {True: "true", False: "false"}.get(named, str(named))
        if spelled in ("1", "true", "yes", "on", "True"):
            return "true"
        if spelled in ("0", "false", "no", "off", "False"):
            return "false"
    return None


def sinks(play):
    """HStreamWindow::enabledSinkNames for a launch, then what pipelineArguments makes of it."""
    named = [sink for sink in ARCHIVES if sink in play.archives
             and (not play.calibration_mode or sink == "ENCODE_STITCHED_FILE")]
    if play.render and "RENDER" not in named:
        named.insert(0, "RENDER")
    if not named:
        named.append("FAKE")
    if play.embedded:
        named = [sink for sink in named if sink != "FAKE"]
        if "RENDER" not in named:
            named.insert(0, "RENDER")
    return named


def words(play, baseline):
    """The words of the window's line for `play`, in the window's order, with every control at the value the
    `baseline` document gives it: the window loads its controls from the launch's settings, so an untouched
    control names what the launch resolves without it."""
    args = ["--output-label=" + play.label, "-g", play.game, "--enable-sources=URI-MULTIPLE"]
    if play.render and play.realtime:
        args.append("--render-realtime")
    if play.calibration_mode:
        args.append("--stitching-calibration-only")
    args += ["-c", play.structural, "--enable-sinks=" + ",".join(sinks(play))]
    if play.render or play.embedded:
        args.append("--show")
    if play.calibration_mode and play.render and not play.embedded:
        args.append("--show-scaled=" + CONSTANTS["kExternalStitchedPreviewRenderScale"])
    if play.calibration_mode:
        args.append("--options=" + CONSTANT_GROUP)
        args.append("--options=pipeline.hmstitcher.calibration-frame-count=%d" % play.frame_count)
    args.append("--start-time=" + play.start)
    args.append("--options=playback.realtime=" + text(play.render and play.realtime))
    args.append("--options=stitching.sync_method=" + (play.sync_method or setting(baseline, "stitching.sync_method")))
    if play.embedded:
        channels = ["stitched"] + ([] if play.calibration_mode else ["program"])
        channels += sorted(channel for channel in play.windows if channel.startswith("source"))
        args.append("--ui-preview-windows=" + ",".join("%s:%d" % (name, play.windows[name]) for name in channels))
        first = play.active or ("stitched" if play.calibration_mode else "program")
        args.append("--ui-preview-active=" + (first if play.render else "none"))
    precision = play.precision or text(setting(baseline, "pipeline.hmstitcher.properties.high-bit-depth"))
    args.append("--options=pipeline.hmstitcher.properties.high-bit-depth=" + precision)
    for key in ("stitching.canvas_renderer", "stitching.blend_mode"):
        args.append("--options=%s=%s" % (key, text(setting(baseline, key))))
    for key in ("shadow_lift_percent", "lift_shadow_black_point", "exposure"):
        args.append("--options=video_out.tone.%s=%s" % (key, text(setting(baseline, "video_out.tone." + key))))
    if not play.calibration_mode:
        framing = setting(baseline, "pipeline.ds-playtracker.private-properties")
        for key in RINK_FRAMING_KEYS:
            args.append("--options=pipeline.ds-playtracker.private-properties.%s=%d" % (key, int(framing[key])))
        for key, second in ANALYTICS_SWITCHES:
            if key == ANALYTICS_UNTOUCHED:
                continue
            # A switch the baseline does not name is off, but for the one the control has on.
            value = text(bool(setting(baseline, key, key == ANALYTICS + "pose.continuous-drawing")))
            args.append("--options=%s=%s" % (key, value))
            if second:
                args.append("--options=%s=%s" % (second, value))
            if key == ANALYTICS_SIDE_BEHIND:
                # The side's two words, where the launch's settings name which sweater is Home's.
                side = side_of(baseline)
                if side is not None:
                    args += ["--options=%s=%s" % (name, side) for name in ANALYTICS_SIDE]
        tiled = setting(baseline, "pipeline.primary-gie.tiled-inference.enable", 0)
        args.append("--options=pipeline.primary-gie.tiled-inference.enable=%d" % int(tiled))
        args.append("--options=telemetry.reuse.mode=" + setting(baseline, "telemetry.reuse.mode"))
        args.append("--options=rink.camera.look_ahead.enabled=false")
        for key in ("cam_ignore_referees", "cam_ignore_goalies", "cam_ignore_largest", "cam_ignore_largest_count",
                    "cam_ignore_oversized", "cam_oversized_percent"):
            args.append("--options=rink.tracking.%s=%s" % (key, text(setting(baseline, "rink.tracking." + key))))
        for key in ("follower_box_scale_width", "follower_box_scale_height", "zoom_in_aggressiveness"):
            args.append("--options=rink.camera.%s=%s" % (key, text(setting(baseline, "rink.camera." + key))))
        if play.capture_telemetry():
            private = "--options=pipeline.ds-playtracker.private-properties."
            args.append(private + "telemetry-db-dir=" + str(play.telemetry_directory))
            args.append(private + "telemetry-game-id=" + play.game)
    args.append("--options=hstream_ui.job.capture_telemetry=" + text(play.capture_telemetry()))
    if not play.calibration_mode:
        # Keep timeline (DECIDED_BY: keeps_timeline, archives): a timeline is kept with a run's archives, so the
        # word is `false` on every Play without one of a game whose settings keep a timeline.
        saved = bool(setting(baseline, "rink.scoreboard.readings.record", False))
        box = saved if play.keep_timeline is None else play.keep_timeline
        keeps = box and any(sink.startswith("ENCODE_") for sink in sinks(play))
        if keeps != saved:
            args.append("--options=rink.scoreboard.readings.record=" + text(keeps))
    args.append("--options=pipeline.hmaudio.enable=1")
    return args


def started_words(play, run_directory):
    """What startPipeline writes behind the words of `play` (START_WORDS): for a managed run that records, the
    database's directory a second time, as the directory of the run's manifest. The later word is the
    launch's: the run records into its own directory."""
    if play.managed() and play.capture_telemetry():
        return ["--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + str(run_directory)]
    return []


def environment(play, games, configuration, parent, run=1, runtime_cache=None, layout_frames=None):
    """What the window gives the launch's process beside what it inherits, for `play`: the games' root, the
    window's configuration root, the launching process's number, the window's count of its runs, the directory
    of the window's own that a paused run keeps the scoreboard layout's picture in (`layout_frames`) and, for a
    launch that is no managed run, a runtime cache (`runtime_cache`, a directory). Of a managed run's four
    variables its supervisor gives three, the manifest, the run's number and the runtime cache: a case's
    supervisor is the finalizer, which does not give the output root's (HM_OUTPUT_WORK_DIR), and neither does
    this. Nor does this give the failure analysis' binding, which the window sets for every launch, or the
    calibration's owner, which the window reserves in the game's settings before every Play and names in a
    variable and by a word; and the desktop's claim of the game is no case's."""
    env = {
        "HM_GAME_DIR": str(games),
        "HM_CONFIG_ROOT": str(configuration),
        "HM_NO_SCOREBOARD": "0",
        "HSTREAM_RENDER_AUDIO_MUTED": "0" if play.render else "1",
        "HSTREAM_UI_PREVIEW_OVERLAYS": ",".join(play.overlays if play.render and not play.calibration_mode else []),
        "HSTREAM_UI_PREVIEW_RINK_MAP": "1" if play.embedded and not play.calibration_mode and play.rink_map else "0",
        "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE": "standard",
        "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION": "upper-right",
        "HSTREAM_UI_PREVIEW_RINK_MAP_RUN": str(run),
        "HSTREAM_UI_PARENT_PID": str(parent),
    }
    if play.paint:
        env["HSTREAM_RINK_MASK_PAINT_FLOW"] = "1"
    if play.crop_dialog:
        env["HSTREAM_PROJECTION_CROP_FLOW"] = "1"
    if runtime_cache is not None and not play.managed():
        env[RUNTIME_CACHE] = str(runtime_cache)
    if layout_frames is not None:
        env[LAYOUT_FRAMES] = str(layout_frames)
    env.update(INHERITED)
    return env
