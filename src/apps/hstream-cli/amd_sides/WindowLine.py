"""The desktop's main window's line: every word, key and variable of it, and the lines the cases play.

The main window launches its runner with the words HStreamWindow::pipelineArguments makes and the environment
HStreamWindow::startPipeline gives the process (src/apps/hstream-ui/HStreamWindow.cpp). This is the list of all
of it: for each word, each key of `--options` and each variable, the text of the window's source that makes
it, when the window sends it, and what the one application for AMD does with it ON A LINE THE START-UP SEES
PLAY (a calibrated game): `PLAYED` as the AMD launcher plays it, by the unit that plays it; `OPEN`, a setting
of the calibration's that a table's line opens; `REFUSED` by the start-up, with whose it is to open; `NEVER`
on a line that plays, because the window sends it only where it calibrates or runs another backend.

amd_window_line_statements_test holds the list to the source: every word the window's function writes has its
entry here and every entry stands in the source, as often as it says. So a word, a key or a variable the
window gains fails that test until it is listed and classed here. The cases (AmdWindowLineCases.py) build
their lines from the same list (`words`, `environment`): the desktop is never started for them.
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
    Word("--force-reconfigure", 1, "Restart Stage", NEVER, "a line that calibrates: units 30b, 30i"),
    Word("--clean-expected-invalidation-id=%1", 1, "the window holds a calibration's owner", NEVER,
         "a line that calibrates: units 30b, 30i"),
    Word("--stitching-calibration-only", 1, "Stitching Calibration mode", PLAYED, "units 24, 29b"),
    Word("--stitching-calibration-with-ice-mask", 1, "that mode with the ice mask's review switched on", REFUSED,
         "under the stitched monitor: unit 30b"),
    Word("-c", 2, "always: the structural file of the window's configuration", PLAYED,
         "unit 31a, where it is the configuration directory's own file"),
    Word("--enable-sinks=%1", 2, "always", PLAYED, "units 24, 26, 28, 29b, 31e"),
    Word("--show", 2, "Render on, or a window the desktop embeds", REFUSED, "unit 30e"),
    Word("--show-scaled=%1", 1, "Stitching Calibration mode with Render on and no embedded window", REFUSED,
         "unit 31h"),
    Word("--options=%1", 1, "Stitching Calibration mode or a pending calibration: the constant group", PLAYED,
         "the mux's five: named, outside the calibration's settings; pipeline.hmstitcher.show: unit 30e"),
    Word("--options=pipeline.hmstitcher.calibration-frame-count=%1", 1, "the same", OPEN,
         "kOpenCalibrationSettings (unit 30a)", "pipeline.hmstitcher.calibration-frame-count"),
    Word("--start-time=%1", 1, "always", PLAYED, "unit 24"),
    Word("--options=playback.realtime=%1", 1, "always", PLAYED, "named: unit 28's pace", "playback.realtime"),
    Word("--options=stitching.sync_method=%1", 1, "always", OPEN,
         "kOpenPlaybackSettings (unit 30h), where it is the method the launch resolves without it",
         "stitching.sync_method"),
    Word("--stitch-frame-time=%1", 1, "a reference that is not the default", PLAYED,
         "unit 30a, where it is the saved calibration's; under the stitched monitor refused: unit 30b"),
    Word("--ui-preview-windows=%1", 1, "a window the desktop embeds", PLAYED, "units 28, 29b"),
    Word("--ui-preview-active=%1", 1, "the same", PLAYED, "units 28, 29b"),
    Word("--options=pipeline.hmstitcher.properties.high-bit-depth=%1", 1, "always", OPEN,
         "kOpenPlaybackSettings (unit 30h), where its mode is the one the launch resolves without it, or its "
         "precision the one of the frame the rink mask keeps", "pipeline.hmstitcher.properties.high-bit-depth"),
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
         "named; a board in use is refused beside a preview and into the sink that discards: unit 30d",
         "rink.scoreboard.scoreboard_scale"),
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
    Word("--options=rink.scoreboard.readings.record=%1", 1, "Keep timeline is not the saved choice", PLAYED,
         "named; unit 26's timeline", "rink.scoreboard.readings.record"),
    Word("--options=rink.scoreboard.teams.%1.", 1, "the generated graphic, a side that is not the saved one", PLAYED,
         "named; a board in use: unit 30d"),
    Word("--options=pipeline.hmaudio.enable=1", 1, "always", PLAYED, "units 26, 28", "pipeline.hmaudio.enable"),
]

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

# One variable of the launch's environment: how often the window's function sets it and takes it out.
Variable = namedtuple("Variable", "name inserted removed when plays by")

# HStreamWindow::startPipeline, from the process's environment to the launch.
VARIABLES = [
    Variable("hm::stitching::failure::kBindingEnvironment", 1, 1, "always: the failure analysis' binding", PLAYED,
             "the shared configurator's context record"),
    Variable("HM_GAME_DIR", 1, 0, "always", PLAYED, "unit 24"),
    Variable("HM_CONFIG_ROOT", 1, 0, "where the window has a configuration root", PLAYED,
             "unit 24, where it gives the program's own structural file"),
    Variable("HM_OUTPUT_WORK_DIR", 2, 0, "an archive or the DriveGPT database is asked for", PLAYED,
             "a managed run: units 26, 31a, 31e"),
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
    Variable("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", 1, 1, "every launch of the native runner", REFUSED,
             "unit 30d"),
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

# What the cases leave out of a line until its unit is on master, and whose it is: the line is then played
# whole. Each is a word, a key of the constant group, or a variable.
HELD_BACK = {
    "--show": "unit 30e",
    GROUPS_CALIBRATION_KEY: "unit 30e",
    "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": "unit 30d",
}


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


def words(play, baseline, held_back=HELD_BACK):
    """The words of the window's line for `play`, in the window's order, with every control at the value the
    `baseline` document gives it: the window loads its controls from the launch's settings, so an untouched
    control names what the launch resolves without it. What `held_back` names is left out."""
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
        group = [item for item in CONSTANT_GROUP.split(",") if item not in held_back]
        args.append("--options=" + ",".join(group))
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
    args.append("--options=pipeline.hmaudio.enable=1")
    return [word for word in args if word not in held_back]


def environment(play, games, configuration, parent, run=1, held_back=HELD_BACK):
    """What the window gives the launch's process beside what it inherits, for `play`: the games' root, the
    window's configuration root, the launching process's number and the window's count of its runs. A managed
    run's four variables are its supervisor's to give, and the desktop's claim of the game is no case's."""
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
    env.update(INHERITED)
    return {name: value for name, value in env.items() if name not in held_back}
