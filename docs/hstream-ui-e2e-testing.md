# HStream UI end-to-end acceptance test

The Game panel shows the current **Game root** (the folder containing game
directories). **Change root…** chooses another folder and reloads its games;
it is disabled during this window's playback, archive finalization and unresolved
local shutdown. A game owned by another pipeline or workflow keeps Game selection,
Refresh and Change root available, while Play, Save, Create / Load, the editable
game ID and video import remain fenced. Navigation never releases that owner.
`shared_backend_window_test` covers both native and HockeyMON windows, actual
selector input, return to the owned game, and retained local admission/proof.

The UI remembers the selection in `~/.config/hstream-ui/settings.ini`, or
`$XDG_CONFIG_HOME/hstream-ui/settings.ini` when set. At startup, `HM_GAME_DIR`
takes precedence over this preference, followed by `paths.game-root` in the
shared `~/.hstream/hstream.yaml` configuration and finally `~/Videos`.
An explicit choice in the UI applies immediately to that window and its runner.

The **Existing** dropdown also contains **Defaults**. Selecting it loads the
bundled `configs/baseline.yaml` overlaid by `~/.config/hstream-ui/defaults.yaml`,
without a game's settings or recording metadata. **Save Preset** writes that
user defaults file; selecting a game keeps saving to its `_hockeymon/config.yaml`.
The application never writes the bundled baseline. The defaults path is fixed
under `HOME`, independently of the `XDG_CONFIG_HOME` UI preference location.

The recorded-game E2E workflow accepts `HSTREAM_UI_E2E_SCOREBOARD_SCALE=0.75`
to edit the visible scale before Play. Its report records the selected scale and
checks that the control is disabled while frames are processed and enabled after
Stop. This archive workflow explicitly chooses **Publish partial outputs** in
the Stop dialog, then verifies publication and the encoded frame geometry.

Program → Color and Stitched → Color & Precision share the three-state
**10-bit / FP16 mode** checkbox. Click or Space cycles Auto, Force on, Force off,
then Auto. Its default comes from `pipeline.hmstitcher.properties.high-bit-depth`
in `configs/baseline.yaml`; account and game settings retain their usual
precedence. Saving Auto over a forced default preserves an explicit Auto
override. Precision changes apply to the next run; Reset Controls during live
playback preserves that selection. `defaults_preset_test` checks mirrored
cycling, custom baseline modes, saving/reloading Auto and Reset to Baseline;
`tone_controls_window_test` checks live Reset preserves next-run precision.

**Reset to Baseline** appears only for Defaults. It loads the baseline into the
controls without changing files. Save Preset then writes an empty YAML map (`{}`)
if no further edits were made; edits after Reset are saved as new overrides.
Playback and game-specific actions require selecting a game.

Both NVIDIA and AMD loaders apply baseline, UI defaults, and game configuration
in that order, followed by explicit launch overrides. Until defaults.yaml exists,
legacy tuning in `~/.hstream/hstream.yaml` remains supported. Saving Defaults
opts into the new tuning file, including when Reset writes `{}`; legacy tuning
is then ignored so it cannot override new settings through native aliases or
reappear after Reset. Legacy `paths` preferences remain supported and the legacy
file is never modified. Relative native references resolve beside the active
user tuning file. The Defaults editor always shows baseline plus defaults. Invalid defaults fail with their source path
instead of silently falling back. Native tracker tuning uses immutable generated
tracker files alongside the defaults, referenced by absolute path so it works
for every game; these are never written into the bundled configuration.

Focused checks: `bazelisk test //src/apps/hstream-ui:defaults_preset_test
//src/apps/hstream-cli:configurator_persistence_test
//src/libs/program:launch_config_test` covers selection, save/reopen, game
precedence, color and calibration controls, reset/save, baseline preservation,
and the shared NVIDIA/AMD configuration paths.

In Video Sets, **Browse** selects one or more files for the chosen camera role.
**Add** imports that selection (or a typed path); with no selection it opens the
same multi-file browser. Successful imports clear the selection. Both buttons
reopen the last selected video folder, which is also remembered across UI runs.
Cancel leaves the selection and remembered folder unchanged. Failed imports
remain selected for retry; successfully imported files are retained.

**Remove** acts on the highlighted row of the list. A click or an arrow key
highlights a row and makes it the current one at once. An assistive tool
selects a row through the list's accessibility interface, which highlights it
and leaves the current row where it was; Remove used to read the current row
only, logged "select a video set before removing" and removed nothing. With
nothing highlighted the current row answers, as after a Tab into the list.
The keyboard alone reaches it too: arrow keys in the list, then Space on
Remove. `HSTREAM_UI_TEST_GAME_SETUP_ONLY=1` removes one video set each way.
A combo box is moved with the keyboard as in any Qt application (arrow keys
or a typed letter on the focused box, F4 for its list). Through the
accessibility bus alone it cannot be: Qt's own accessible combo box offers
ShowMenu and Press, and selecting an item of its list there selects it
without choosing it. Changing that means replacing Qt's accessible class for
every combo box or hooking each one's popup, so it is left as it is; a driver
that cannot send keys starts the window in the mode it needs.

Auto keeps recognized GoPro, Insta360 and left/right chapters together. Each
otherwise unnumbered filename, such as `one.mp4` or `two.mp4`, becomes its own
`camN` input; the native rink inspection still determines Left/Right. Unknown
names ending in digits require an explicit role. Arbitrary videos at the game
root remain excluded so published outputs cannot become camera inputs.
`HSTREAM_UI_TEST_GAME_SETUP_ONLY=1` covers these imports, re-add and refresh;
`//src/libs/stitching:video_discovery_test` checks their native discovery.

Focused checks: `QT_QPA_PLATFORM=offscreen HSTREAM_UI_TEST_PATHS_ONLY=1
bazel-bin/src/apps/hstream-ui/hstream_ui_test` covers root switching and
persistence, environment precedence, and multi-file selection/import/reopening.

`HSTREAM_UI_TEST_RUNTIME_LOG_ONLY=1` ends the same test after
`test_runtime_log_sideways_position`. A window whose last line before `show()`
is wider than the runtime log has to open at the log's left edge with the
newest line in view, stay there when more output arrives, keep a sideways
position the reader chose, and be back at the left edge after Clear Log.

`HSTREAM_UI_TEST_CALIBRATION_EDITORS_ONLY=1` runs
`test_calibration_editors_follow_saved_calibration` alone. **Adjust crop…**,
**Level rink…**, **Rink map and goals…** and **Check map again** are enabled
only for a game whose saved calibration is complete or lacks only its rink
mask; a game that was never calibrated, one that holds calibration settings
alone and one whose calibration is pending each disable them with the tooltip
that says what to do first; a status written to the game's settings is read at
the next refresh without a reload; another mapping backend keeps the editors
unavailable with their ordinary help. The **File** and **Tools** menu entries
for **Save Preset**, **Level rink…** and **Adjust crop…** are enabled exactly
when their buttons are, before any menu has been opened.

`HSTREAM_UI_TEST_SHIFT_VIDEOS_ONLY=1` runs `test_shift_videos_button` alone.
**Shift videos…** stands after **Highlights…** in the **Tools** menu, with
the button's words and icon. For a game without a published archive the
button and its entry are off, the tooltip says to publish one, the open
menu says the same when the pointer rests on the entry while the entry
beside it says nothing, and a click opens nothing; for a game with one they
are on, with the button's ordinary help. The window fits 1440 pixels with
the button; at its least width the button is hidden exactly where the
action bar has less room between **Highlights…** and **Playback start**
than the button's width, and in a window with room it stands there, in
their row, of their height and the bar's spacing after **Highlights…**. A click opens the dialog of the selected
game, not modal, and leaves Play and the window's buttons as they were; a
second click and the menu's entry raise that dialog and open no second
one; selecting another game closes it; and a dialog a person closed is not
shown again by the next click, which opens one anew.
`HSTREAM_UI_SHIFT_VIDEOS_SCREENSHOT=FILE.png` writes three pictures of the
game with an archive: `FILE.png` of the window 1680 pixels wide, where the
button shows, `FILE-narrow.png` of the window at its least width and
`FILE-menu.png` of the open **Tools** menu.
The dialog itself has two tests of its own, which need
no display: `//src/apps/hstream-ui:shift_videos_model_test` for what it
shows, on games made in a temporary directory, and
`//src/apps/hstream-ui:shift_videos_dialog_test` for the window, offscreen,
which writes a picture of each state into the directory
`HSTREAM_TEST_SHIFT_VIDEOS_SCREENSHOTS` names. See `docs/shift-videos.md`,
"The Shift videos dialog".

For a genuinely fresh Calibration workflow, run the built `hstream_ui_test`
directly with `HSTREAM_UI_E2E_CALIBRATION_COMPLETION_ONLY=1`,
`HSTREAM_UI_E2E_FRESH_CALIBRATION=1` and
`HSTREAM_UI_E2E_RUN_MODE=stitch-calibration`. Supply a new game ID through
`HSTREAM_UI_E2E_GAME_ID`, a private game root through `HM_GAME_DIR`, original
recording paths through `HSTREAM_UI_E2E_FRESH_LEFT` and
`HSTREAM_UI_E2E_FRESH_RIGHT`, an explicit `HSTREAM_UI_E2E_REFERENCE_MS` and a new
`HSTREAM_UI_E2E_ARTIFACT_DIR`. The test imports through the Left/Right controls,
retains baseline sampling, performs Skip leveling and Full canvas/Use crop,
checks the native rendered preview and requires ordinary Stop with process
retirement. It records controls, rendered dialogs, configuration and logs.
Optionally set `HSTREAM_UI_E2E_CAMERA_PROFILE` to an exact native profile ID.
The fresh test selects that existing camera control after importing both sources,
records its resolved optics, and requires the completed calibration to retain
those exact values and Auto policies. Unknown IDs fail instead of falling back;
omitting the variable preserves the ordinary default-selection case. Use the
same source bytes and profile in the browser's `HM_STREAM_FRESH_CAMERA_PROFILE`
case. For excerpts without vendor metadata, verify the profile against the
original recordings before choosing it; a successful solve does not establish
physical rink-map accuracy.

Run `HSTREAM_UI_E2E_CALIBRATION_SEEKS_ONLY=1` against the genuinely completed
game to check forward/backward seeking and two queued +10-second clicks during
Pause, followed by one seek on Resume and normal Stop. A recreated source graph
restarts its local frame PTS at zero: check direction on the acknowledged global
playback position, and advancing presented frames within each local epoch.
The check asks the runner for each displayed frame with `@capture-preview-frame`,
which the AMD runners answer too
([AMD capture](amd-gpu.md#diagnostic-preview-frame-capture)). It looks at the
runner's captures and not at the screen, so on a host without an accelerated
X11 display it runs with `HSTREAM_AMD_PREVIEW_OFFSCREEN=1`, where the AMD runner
draws into no window. It plays at normal speed with sound. With PipeWire's
dummy output as ALSA's `default`, a device that keeps time, it passes on the
RX 9060 XT and on the Radeon 780M. With ALSA's null device, which keeps none,
it finished on neither in the runs made when the AMD runners first answered
the command ([what it did there](amd-gpu.md#amd-stitching-calibration-graph)).
Two other changes ended that (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/690, Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/693), and with them and
the audio that covers each picture (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/695) the check passed on
that device on both GPUs, 4 of 4 runs on each. It clicks
Play once the game's admission is free: loading a game on a shared filesystem
holds it for seconds, and a click during that opens the ownership dialog.
Both cases reject `HSTREAM_UI_E2E_PREPARE_GAME`; the archive wrapper's synthetic
fixture preparation cannot establish calibration workflow behavior. Keep the
CLI, UI and plugins from the same build and route test audio to an explicitly
owned virtual sink. HockeyMONWeb's matching fresh and saved Calibration tests
check authenticated adoption and actual decoded browser frames.

`HSTREAM_UI_E2E_CALIBRATION_COMPLETION_ONLY=1` with
`HSTREAM_UI_E2E_CLEAN_CALIBRATION=1` recalibrates a copy of a calibrated game:
it clicks Clean Stitching, then Play, skips leveling and types the saved crop
into the crop dialog. By default it uses one frame at 00:01:24.
`HSTREAM_UI_E2E_CLEAN_FRAME_COUNT` and `HSTREAM_UI_E2E_CLEAN_REFERENCE_MS`
replace those, and `HSTREAM_UI_E2E_CLEAN_LEVELING_ANGLES=yaw,pitch,roll` makes
it switch the leveling dialog to posts, type the angles, wait for the dialog's
own preview and accept it. With the angles set it answers the crop dialog as
soon as that dialog has loaded its snapshot, as an operator can: a solve's Use
crop waits for neither the preview nor the estimate. The case passes only if
the saved framing holds the angles, which it
prints as `clean-leveling-applied=1`. A variable that is set but unusable
fails the case. `HSTREAM_UI_E2E_TIMEOUT_MS` can raise this case's 300 s limit.
In Stitching Calibration mode the case accepts a pending Program mask, as the
fresh case does: a clean run solves again and calibration mode leaves the mask
for the next Program run. Clean Stitching runs in the desktop's own process:
the log holds `stitching calibration invalidation manual`, then the
`HSTREAM_TIMING scope=calibration step=invalidate` record with what it took
and how many files it removed. After the Clean click the run log must report
`stitching calibration clean complete`, or the case fails at once and prints
what the log holds instead: a busy admission or a failed cleanup only writes a
line there, and a disabled button ignores the click. Where the click was
ignored, or the game's own operations never retired before it, the failure
names the window's state, which is `BUSY: game locked` for a game another
operation owns. Only Play opens the ownership dialog when the game's
admission is busy; the case closes it and fails. With the game's own values
this is the run
`docs/calibration-wall-time.md` times; `scripts/calibration_timeline.py` reads
the printed log.

Most of the unit suite's clicks go through `activate()`. The window polls the
game's admission every `workflow.poll_interval_ms` and does not wait for its
lock, and the window's own work holds that lock for moments at a time: a load
starts background readers that take it, and a save restarts them. Neither
claims an owner; the window claims one only for camera playback, Clean
Stitching and Play. Readers share the lock with the poll's own inspection. A
poll that lands during an exclusive transaction, or before an owner has
released its claim, shows the game as locked until the next poll: `BUSY: game
locked`, Review ownership where Play was, and Create / Load, Save and most
controls disabled. A click made then does nothing, or opens the ownership
dialog. So where the window shows the game locked, and the admission can be
inspected and has no owner, `activate()` waits for the next poll before it
clicks, for up to 10 s, and prints a line when it has waited.

The Play clicks of `test_nonzero_user_stitch_frame_default`, where the
cleanup cases live, the three Plays that follow a save in
`test_projection_parameter_persistence`, and the Play of the opt-in AMD
Program check go through `play()` as well. Play
inspects the admission and then claims it, and waits for the lock neither
time. So `play()` waits,
for up to 30 s, until the window shows Play and the admission can be
inspected and has no owner, and only then clicks. A reader can still take
the lock after the wait. Play then queues its start, which a later poll
launches, and `play()` leaves that click alone. Where the inspection found
an owner instead, Play opens the ownership dialog, which `play()` closes.
That click started nothing, and `play()` waits and clicks again, five clicks
at most. An admission that stays busy fails with "The game's
admission stayed busy when Play was clicked" instead of blocking in the
dialog until the suite's time limit. The suite's other Play clicks have
`activate()`'s waits only: the one before the click, and after a Play click
one for a start that Play queued, behind a reader or behind the rink map's
check that runs after a save. The window launches it or answers by itself.
The cases that hold a reader or that check on purpose click the button
themselves.

For the focused Drawing/source-seek regression, use
`HSTREAM_UI_E2E_EFFECTS_OBSERVE_ONLY=1` and an explicit
`HSTREAM_UI_E2E_EFFECTS_PRECISION=0` (Standard) or `1` (FP16). This mode disables
framing, mini-map and diagnostic overlays, opens the visible Players controls,
records the five Drawing controls and their acknowledged request generations,
applies masks 0 then 31, and verifies that a paused Pose edit remains a draft
until Resume applies mask 29. The Players page is wider than the pane the
Program Controls drawer leaves it: on the test's display, with the window
1480 px wide, the page is 571 px in a pane of 305 by 373 px. The form gives
each Drawing box a whole row of the page, 529 px, so the end of the row, which
is empty, lies beyond the pane's edge and the page scrolls sideways. This mode
used to require a box's whole rectangle in view, which no scroll position
gives, and stopped at the first box. It now judges what an operator reads and
presses of a box, its indicator and its label (`checkbox_face` in
`ScrollAreaReveal.h`): it brings that into view with the pane's own scroll
bars, down the page and across it, a line at a time, requires the box enabled,
clicks the indicator, and reports the pane's and the page's sizes and the key
presses it took as `drawing-pane`. Idle, the same pane is 126 px high and
shows the five boxes a few at a time. `player_analytics_controls_test` reaches
the five boxes in panes of both sizes without a GPU, and from the far side of
the page. It returns from a source-only seek to Stitched
and requires two advancing, different images, then ordinary Stop and process
retirement. It rejects synthetic fixture preparation and the unrelated live
camera-tuning/Reset mode. It does not qualify tone effects by itself.

The separate strict frame-pair comparison additionally sets
`HSTREAM_UI_E2E_DRAWING_FRAME_WINDOWS=1`. It requires a 1800×1200 client window
at device pixel ratio 1, `HSTREAM_PREVIEW_CAPTURE_METADATA=1` and an explicitly
supplied metadata observer writing `$HM_AV_DIRECTORY/qt-presented-<cli-pid>.jsonl`.
That observer is external diagnostic tooling, not part of the ordinary regression
or deployed runtime. Bind its source, binary and the observed CLI getter to the
exact build before using it. It must read only the renderer's metadata, without
changing playback or reading pixels. Each complete JSON line carries `sink`,
`valid`, `generation`, `pts_ns`, and monotonic `before_ns`/`after_ns`; the driver
accepts only fresh records for its current Program renderer. It uses those
records to schedule one capture in each source interval [10,12), [20,22) and
[30,32) seconds. The capture's own receipt must prove the actual source pair,
renderer generation and baked Drawing mask. Missing or late evidence fails;
the observer never establishes displayed pixel identity by itself. The ordinary
Drawing regression does not require this observer or claim exact frame pairing.

Physical-frame comparisons can opt into `HSTREAM_PREVIEW_CAPTURE_METADATA=1`
for Qt's existing explicit capture command. Enable
`pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1` only in the
disposable evidence configuration. `HSTREAM_PREVIEW_CAPTURE` records both
original chapter URIs/PTS and the frame's complete Program crop transform,
latched with the rendered generation. No video readback occurs outside the
explicit capture. Browser native captures instead use a literal JSON
`HSTREAM_PREVIEW_CAPTURE_PLAN` with version 1 and 1–8 requests. Each request
contains `id`, `channel` (`program` or `stitched`), `leftUri`, `rightUri`, exact
decimal-string `leftPtsNs`/`rightPtsNs`, and `count` (1–3). Its process-wide
budget survives preview reconstruction; malformed plans fail before runtime
initialization, and omitted plans add no metadata sampling.

A browser native receipt proves a prepared frame. Join its exact run, stage,
topology, operation, channel, sequence and transport PTS to verified browser
presentation and an explicitly captured image before claiming displayed pixels.
Compare bound source file hashes and original physical PTS across interfaces;
staging URI strings and local playback PTS can differ. Tone comparisons also
require equal finite crop geometry, actual native descriptors/acknowledgments,
and repeated-neutral images to measure capture noise. Missing or mismatched
frames remain incomplete evidence. Qt's capture command and its receipt are
answered by both backends; on AMD the image is the GL texture a draw presents
([AMD capture](amd-gpu.md#diagnostic-preview-frame-capture)). The strict
frame-pair comparison's observer and the browser plan use the NVIDIA preview
implementation. None of these establishes compositor scanout parity.

For preview-only mini-map qualification, use `HSTREAM_UI_E2E_RINK_MAP_ONLY=1`
and `HSTREAM_UI_E2E_RINK_MAP_EXPECTED=ready` or `unavailable`, with a genuinely
completed game and a new evidence directory. This also rejects
`HSTREAM_UI_E2E_PREPARE_GAME`. Optional `HSTREAM_UI_E2E_RINK_MAP_SIZE` and
`HSTREAM_UI_E2E_RINK_MAP_POSITION` select the ordinary next-Play controls.
The test disables archives, telemetry, encoded maps and rink-aware framing,
leaves Player boxes/Play tracking/Rink mask off, and requires current-run
availability plus advancing nonblank, changing Program and Stitched captures.
It checks locked preferences, reopens the Stitched Rink drawer to verify the
visible availability explanation, and checks the source-view explanation and
normal Stop with process retirement. Inspect the ready captures for player dots and `LOCATED`
counts while Player boxes remain off: a matching map can report ready while
waiting for tracks, so readiness alone cannot qualify the snapshot producer.
Keep unavailable-map evidence separate; its video must continue normally.

`HSTREAM_UI_E2E_AV_TIMING_ONLY=1` uses the same genuine saved-game and isolated
evidence requirements for a Program audio/video timing schedule. It enables
Render and normal speed, starts at zero, disables mini-maps/framing and file or
telemetry outputs, and restores the required baseline diagnostic-overlay choices.
After two advancing, changing startup captures, it plays eight seconds, then
performs three three-second pauses with resume windows of eight, eight and twelve
seconds. No seeks, route changes or diagnostic captures occur within those
measured windows. `av-timing-events.jsonl` records Linux `CLOCK_MONOTONIC`
nanoseconds at clicks, matching state acknowledgments and window boundaries,
plus the QProcess PID/arguments and renderer identity. Initial capture intervals
are explicitly marked so external timing analysis can exclude their overhead.
The test requires normal Stop and process retirement; source-correlated audio
and actual presentation timing require a separate owned-sink/metadata collector.

Add `HSTREAM_UI_E2E_AV_MATCHED_LONG_WINDOW=1` to that timing mode for a
single longer comparison within the 60-second qualification fixture. It pauses
at the first acknowledged source position at or above 10 seconds, holds the
confirmed pause for seven seconds, then requires both 35 wall seconds and
32 seconds of acknowledged source progress after Resume. Startup must finish
before the Pause target; EOF, ownership changes and a 45-second resumed-window
timeout fail the case. The ordinary three-pause schedule remains the default.
The external presentation collector must still verify actual displayed source
coverage and align Qt/browser measurements; acknowledged position alone does
not qualify A/V timing.

The acknowledged pipeline position can lead actual presented frames. The earlier
Pause target reserves room for the next progress receipt and both resumed minima
before EOS. Bind the paired browser Pause threshold to the Qt collector's measured
frozen-source interval, record actual Pause positions and uncertainty, and compare
at least 30 seconds of common actual source content. Ordinary Stop, non-silent
source-correlated audio, current frame identities and contained retirement remain
required.

The UI acceptance test exercises the same Qt button handlers as an operator:

1. load the selected game;
2. configure display rendering and select the requested archive checkboxes;
3. click **Play**;
4. observe the private native scoreboard-selector URL and submit **No scoreboard**;
5. wait for positive pipeline FPS while recording several seconds;
6. click **Stop**, or wait for natural completion, and require every selected archive to publish as MP4;
7. compare sampled encoded frames with `panorama.tif` using SIFT features and a RANSAC homography.

Positive FPS alone is deliberately insufficient. The visual check requires square pixels and at
least 20 geometrically consistent feature matches and a 35% inlier fraction,
so a healthy pipeline processing the wrong game fails.

Set `HSTREAM_UI_E2E_CANCEL_INITIAL_SCOREBOARD=1` on a private fixture to exercise
Cancel instead of No scoreboard. With `HSTREAM_UI_E2E_PREPARE_GAME=1`, preparation
clears canonical and legacy scoreboard geometry. Allow at least 12 seconds of
recording: the check requires distinct processed-video positions after Cancel,
no replacement selector, an unchanged empty polygon, and normal process teardown,
in addition to the ordinary rendered-output checks. Initial Cancel continues
playback without a scoreboard; it does not save the No scoreboard sentinel.
Run `HSTREAM_UI_E2E_SCOREBOARD_CONTROLS=1` separately for cancellation/reselection
of an already saved polygon and acknowledged placement changes. A ROCm build
runs that check inside its AMD Program case, with `HSTREAM_UI_E2E_AMD_PROGRAM=1`
and `HSTREAM_UI_E2E_AMD_TELEMETRY=1`: a run that records plays on the shared
graph, whose cropper takes the footer's commands.
`HSTREAM_UI_E2E_AMD_FIRST_SCOREBOARD=1` is a ROCm build's check of a game
nobody has chosen corners for, on a private copy whose saved corners are null:
Clean Stitching, Play in Program with DriveGPT off, the calibration, and the
selector at the first Program picture, answered in the dialog. It prints each
change of what is on screen as `AMD_UI_FIRST_SCOREBOARD t=SECONDS EVENT`,
saves pictures of the dialog, the window and the screen in
`HSTREAM_UI_E2E_ARTIFACT_DIR`, and requires that the restart is acknowledged
and the calibration dialog closed before the scoreboard dialog opens, that no
pair is completed while the operator looks at it, and that the answer is saved
and the run then plays on. Clean Stitching waits one admission poll for a
reader of the game's admission, the window's own among them, and does nothing
behind one that stays longer, so the check clicks it again until the cleanup
has run. Against a build that does not ask, the check fails and saves
pictures of what the operator is left with.

The **Play at normal speed** checkbox beside **Render video** is an opt-in,
session-only playback choice. Select it before Play; it is disabled when rendering
is off or a run is active. The runner's `--render-realtime` option clocks local
video and audio from their timestamps and disables preview frame sampling/leaky
queues. Both runners' paced sinks retain late video frames (`max-lateness=-1`,
`qos=false`): the NVIDIA runner's, and the AMD preview's `glimagesink`
(`docs/amd-gpu.md`, Program audio on AMD). The render
terminator prerolls before the playback clock starts. Calibration runs with the
unrestricted monitor policy so collecting frame pairs and crossing URI chapters
cannot wait on output preroll. The unpaced ALSA monitor does not supply the
pipeline clock. The stitched preview can advance while the device waits for its
first paired audio samples. After calibration, playback recreates the graph at
the requested start (including zero) and enables pacing when requested. Hidden previews remain gated.
Slow processing can make playback stutter; with the NVIDIA runner it does not
trigger frame skipping.

The setting does not alter archive frames, timestamps, audio samples, encoding
settings, or exported jobs. Backpressure does limit encoding throughput to playback
speed. Pacing stays fixed for the run, including while Render video temporarily
hides/mutes the monitor; Stop allows choosing unrestricted processing again.
Playback uses the negotiated media timeline and does not select or convert mixed
camera frame rates.

Focused checks: run `uri_multiple_pipeline_test --render-realtime-only` for clock
pacing, calibration preroll, slow processing, unchanged output timestamps and
monitor-audio policy; `stitch_frame_time_plan_test` covers calibration restart at zero;
run `hstream_ui_test` with `HSTREAM_UI_TEST_REALTIME_ONLY=1` for checkbox gating
and launch/export arguments.

For a fast UI-only regression run, the X11 interaction test uses real Qt mouse
events against native XCB widgets under a window manager. It verifies native
parent, geometry, and map state while exercising stopped double-click, live
focus/restore, resize, render-off while focused or paused, missing render-off
acknowledgement recovery, active and unrelated preview failures,
stop-while-focused, and live render off/on. It also
saves composed X11 screenshots for inspection:

```bash
scripts/test_hstream_ui_x11_interactions.sh
```

## Exported encoding jobs

**Save job script** invokes `hstream-job`. Jobs disable display and network sinks and
encode the checked Program, Stitched, and/or 4K Program outputs. With no file output
checked, they encode the 4K Program copy. Stitched-only exports use the stitching-only
pipeline, skipping detection, rink filtering, player analytics, play tracking, Program
cropping and DriveGPT capture, even when Program mode is selected. Any Program archive
uses the full Program pipeline. In Stitching Calibration mode, only Archive Stitched is
valid: Program selections (including the no-selection 4K default) show an error in
hstream-ui before the save dialogs or any settings are written. Switch to Program mode
to change the disabled Program archive checkboxes. The Render video checkbox still
controls local Play.

The generated script invokes `hstream-finalize`, which supervises `hstream-cli --encode-job`,
requires its completed run manifest, publishes faststart MP4s and telemetry in the game
directory, and removes owned working files only after all required outputs are saved.
Both commands come from the execution host's `PATH`, including for scripts exported
from a development UI. The UI does not export its local CLI, config, working directory
or baseline override. Ordinary scripts locate the game relative to the script (or
execution-time `HM_GAME_DIR`) and resolve working storage on the execution host.
Each invocation requests `--new-run`, including after earlier scratch was deleted.
Explicit `--run-id` exports and managed interactive publication retain fixed identities
and resume finalization/cleanup without encoding again. Custom working output paths
remain supported. Stitched jobs retain their independent output path and bitrate. Direct
`hstream-cli --encode-job` without the managed wrapper still writes MP4 in working storage
without publication or faststart. See [the lifecycle](../LIFECYCLE.md) for staging, receipts,
failure recovery and cleanup.

DriveGPT capture defaults on for Program jobs. Export freezes the current checkbox choice in the script,
including an explicit off choice, so later UI saves do not change it. Old recipes without
that field use the configured DriveGPT default.
Standalone `hstream-job --game-dir DIR` also defaults to 4K when the recipe has no file
encoder; `--enable-sinks ENCODE_FILE,ENCODE_STITCHED_FILE` overrides its archive selection.
Stitched-only selections use the same short pipeline for standalone exports; calibration-only
recipes that request Program archives are rejected.
Encoding jobs require a YAML pipeline config; legacy DeepStream `.txt` configs are rejected.

Quick export checks:

```bash
bazelisk test --config=opt --cpu=k8 //src/apps/hstream-job:job_script_test
bazelisk build --config=opt --cpu=k8 //src/apps/hstream-ui:hstream_ui_test
QT_QPA_PLATFORM=offscreen HSTREAM_UI_TEST_JOB_EXPORT_ONLY=1 \
  bazel-bin/src/apps/hstream-ui/hstream_ui_test
QT_QPA_PLATFORM=offscreen HSTREAM_UI_TEST_LATEST_RECORDING_ONLY=1 \
  bazel-bin/src/apps/hstream-ui/hstream_ui_test
```

The Latest recording check rejects malformed and nil run UUIDs through Play and
job export, including the preset write. Replacing Latest between Play's two checks
also leaves a dismissible calibration failure. A valid exported job then carries
the exact resolved run UUID.

`bazel-bin` follows the last build, and a ROCm build has its own output
directory. Build the UI test with the same flags as the line before it, adding
`--config=rocm` to both for the AMD desktop.

The UI check covers all eight archive checkbox combinations in both run modes, exporting
valid scripts through the real tool and checking that invalid combinations show a popup
without writing settings or a script. It also checks pipeline selection, rendering left
selected, and telemetry capture.
The script test executes generated jobs against a recording runner and checks sink
selection, argument quoting, exit status and failure without overwriting an existing job.

## Run it

```bash
scripts/test_hstream_ui_e2e.sh short
```

On an x86_64 workstation with an active NVIDIA X11 display, add
`--x11-preview` to keep live rendering enabled. This variant clicks the
**Program**, **Stitched**, and **Camera 1** tabs, requires native render-target
acknowledgements, captures the Qt-painted preview surfaces, and fails if the
Program or Stitched surface is blank:

```bash
DISPLAY=:0 scripts/test_hstream_ui_e2e.sh --x11-preview short
```

For timestamp-qualified comparisons, the explicit runner command
`@capture-preview-frame program /absolute/path/frame.png` also logs a
`runtime preview frame identity` line with the renderer generation and
`pipeline-pts-ns`. This is the rendered buffer's PTS after native playlist/seek
rebasing, not a raw chapter-local timestamp. The image and identity are captured
under the same render lock. The AMD runners answer the same command, for the
channels each can show; there the image and the identity come from the one
draw that presents the picture.
The identity is omitted if the current window, generation or size differs from
the last render, or while the window is hidden. Native WebRTC's accepted
`sourcePts` is also the buffer PTS before transport rebasing. Compare these only
after verifying identical source identities, chapter order, synchronization and
playback start/seek epochs. The alternate HockeyMON decoder's chapter-local PTS
needs an explicit timeline mapping; numeric equality alone cannot identify the
same media frame. An ordinary screenshot has no timestamp evidence.
This uses the existing bounded, one-shot diagnostic readback and adds no video
readback to normal playback. A window that Qt cleared still needs a newly
presented frame before comparison.

`HM_GAME_DIR` selects the source game root, as it does for the application. An
optional second argument selects the artifact directory:

```bash
HM_GAME_DIR=/mnt/games scripts/test_hstream_ui_e2e.sh game-42 /tmp/hstream-ui-game-42
```

The script builds the x86_64 optimized UI, real CLI backend, and visual
verifier. It creates a sandbox game directory whose video inputs are symlinks
to the source game. Configured stitching artifacts are reflinked (or copied
when reflinks are not available), while `config.yaml`, UI state, locks, and
encoded output remain isolated. The source game is not modified.

The separate opt-in GPU tone check runs real Program processing with video
rendering and archive outputs disabled. It compares native typed readbacks
with Qt edits: coalesced shadows/black-point/exposure updates, a newer edit
queued behind genuine delayed acknowledgments, mirrored keyboard changes,
wheel protection, retained disabled black-point state, and Save Preset during
playback. Changing the next-run precision checkbox must preserve the active
native owner and precision before and after Save.

Build `//src/apps/hstream-ui:tone_controls_gpu_test` and the native CLI/plugins
first. Run this command inside the machine's GPU allocation, once with
`standard` and once with `high-bit`, using a different artifact directory:

```bash
python3 scripts/test_hstream_tone_controls_gpu.py \
  --source-game /mnt/games/game-42 --native-root "$PWD" \
  --artifacts /tmp/tone-standard --precision standard
```

The wrapper requires a recorded game with saved calibration (`_hockeymon/panorama.tif`),
copies configuration/calibration into the new artifact directory, and symlinks
untouched video inputs. It disables optional calibration dialogs
and telemetry in that copy and isolates Qt preferences. Model caches remain
available from the normal user environment. Logs, native runner SHA-256, and
screenshots stay outside the Git tree. This test verifies tone-control behavior;
it does not establish preview pixel, calibration, or complete workflow parity.

Set `HSTREAM_UI_E2E_SKIP_OPTIONAL_REVIEW=1` for preview-only acceptance when an
older fixture may need calibration regeneration. This disables optional crop
and leveling review in the copied game's settings; it does not change the
source game or skip native calibration. Scoreboard selection remains automated.

`HSTREAM_UI_E2E_PREVIEW_TRANSITIONS_ONLY=1` selects a separate live X11 check:
Program → paused Stitched → Camera 1, a source-only seek, Render off immediately
after starting a backward seek, restart with rendering still off, then Program
reactivation. It preserves Qt's rule that Render off disables new seek requests.
It turns archive routes and telemetry off so native local seeking is available,
uses normal-speed playback, and requires generation-matched readiness plus
nonblank native diagnostic captures. It writes `preview-transitions-report.txt`
and `pipeline.log` in the artifact directory. Run this with `--x11-preview` and
the same copied-game setup; it replaces the archive/visual-matching check, so
run the ordinary archive check separately. A new-process restart is covered;
this does not force the same-process full-reconstruction seek fallback.

The focused CPU regression `HSTREAM_UI_TEST_PREVIEW_OVERLAY_STARTUP_ONLY=1`
checks that overlay changes and Render-on before runtime readiness retain the
latest choices, send no early command, and start acknowledgment timing only
after the native readiness handshake.

With `HSTREAM_UI_E2E_PREVIEW_OVERLAY_CONTROLS=1`, the transition check also
changes Player boxes, Play tracking and Rink mask on Program and Stitched,
requires complete live acknowledgments and captures each combined selection.
It ends each route with all three off. These are diagnostic framebuffer captures;
ordinary playback does not read video back to the CPU.

With `HSTREAM_UI_E2E_LIVE_CAMERA_CONTROLS=1`, the transition check also changes
all five Players drawing layers, pauses before editing tracker controls, and
holds those drafts beyond the runtime acknowledgment timeout. Resume must
confirm the queued controls with their native units before capturing another
frame. Live Reset restores the camera defaults while preserving Drawing.
The focused `tone_controls_window_test` covers the same pause/resume deferral
without a GPU.

On X11, the backend renders NVMM video through CUDA/OpenGL into the native
preview windows. The acceptance test requests bounded diagnostic captures of
the presented GPU framebuffer; ordinary playback performs no CPU frame readback.
The test requires distinct channel acknowledgements and non-blank images, then
requires all selected outputs to finish MP4 publication after Stop. With
`HSTREAM_UI_E2E_WAIT_FOR_EOS=1`, it waits for natural completion before the same
publication checks. Ready playback finishes through the native `q` command;
Stop during startup, pending calibration or seek reconstruction still cancels.
It selects the CLI
and plugins from the same Bazel build as the test executable.

`HSTREAM_UI_E2E_OUTPUTS` selects comma-separated `archive-file`,
`archive-stitched`, and `archive-program-4k` checkboxes (default: `archive-file`).
`HSTREAM_UI_E2E_RUN_MODE=stitch-calibration` exercises stitched-only playback
with `HSTREAM_UI_E2E_OUTPUTS=archive-stitched`; the omitted Program preview is
excluded from that mode's checks. Set `HSTREAM_UI_E2E_STANDALONE_TELEMETRY=1`
with 4K-only output and `HSTREAM_UI_E2E_WAIT_FOR_EOS=1` to enable DriveGPT
and require its independent database publication after video completion.
For telemetry without a video archive, set `HSTREAM_UI_E2E_OUTPUTS=''`,
`HSTREAM_UI_E2E_STANDALONE_TELEMETRY=1` and
`HSTREAM_UI_E2E_VERIFY_X11_PREVIEW=1` in Program mode. This case requires two
changing, nonblank native Program captures with advancing current-generation
timestamps, alongside the Stitched and Camera 1 captures. The archive comparison
is explicitly omitted; its absence cannot substitute for a completed telemetry
receipt. Other archive cases retain the encoded-video checks.
The test captures the current managed run's receipt identity immediately after
Play. Stop and EOS both require that exact receipt to reach `complete` and its
published telemetry database to match the recorded file identity; log messages
and pending receipts do not satisfy publication.
`HSTREAM_UI_TEST_TELEMETRY_RECEIPT_ONLY=1` runs the CPU acceptance fixtures without
launching a window or pipeline.

### The Rotation control during Play

Turning the Rotation control during Play gives the stitcher a new output
epoch, and the stitcher makes the turned output's rink mask in the running
graph. No frame leaves it meanwhile. How long that is depends on where the
game is stored, because the mask's input is read from the game and the mask is
published there: on an RTX 4090, 3 to 4 s with the game on local disk and 7 to
13 s with it on an NFS home. No runner restarts playback for it.

The stitcher announces nothing of a calibration for that mask. A stitcher that
holds a calibration run generation, or that configured the stitching in its
run, has a calibration of its own until it has reported that calibration
complete. Any other stitcher is playing, and the mask it makes for a frame that
carries a live rotation's authorization is the rotation's: it prints none of
`HSTREAM_CALIBRATION stage=rink-mask status=started`, `stage=rink-mask
status=complete` and `stage=calibration status=complete`, and posts no
completion message. What the runtime log has is the stitcher's own: the
`HSTREAM_TIMING scope=calibration` records of the mask's steps, of which
`step=mask-readback` comes in every mask, just before the rink model is given
the frame, `Rink-mask input reload:` for a mask of a selected time, and
`Rink-mask inference/publication: elapsed-ms=N status=OK` once the mask is
published. A mask that fails prints `stage=calibration status=failed`
wherever it ends, with no start record before it; one that is cancelled, or
whose publication a newer rotation superseded, prints no record. Two returns
inside a preparation pass's capture are left as they were, which only the
pass guards: on NVIDIA an epoch set between a preparation pass's completion
and its teardown would bring a rotation's mask to them, and a failure there
prints neither a start nor a failure record. A stitcher
with a calibration of its own
announces that calibration's mask as before, also where the control is turned
during it, and so does a playing stitcher whose frame carries no authorization.
An unpaced NVIDIA launch at time zero that calibrates keeps its stitcher for
playback: once that stitcher has reported its calibration complete, a turn's
mask is a rotation's there too.

Stitchers before that one announced a rotation's mask with the records of a
launch's calibration: the start, then, for the first mask a stitcher made,
`stage=rink-mask status=complete` and `stage=calibration status=complete`,
and for a later turn of the same stitcher the start alone; the NVIDIA
application dropped that stitcher's completion as stale. The window keeps the
rule it was given for those records. It needs it for a runner built before the
change, and for the stitching library's notice below, which is a start record
under a later runner too; it can go when neither can reach the window
(`docs/web-preview.md` has the two conditions).
Once the runner has acknowledged a `stitched-output-epoch` the window sent,
and while one is written and not yet answered, a `started` or `complete`
record of the stages `rink-mask` and `calibration` claims no calibration,
opens no progress window and waits for no restart. That holds until the next
launch. At such a start record the window writes `the pipeline is making the
turned output's rink mask; playback goes on when the mask is made, with no
restart` to the runtime log; a stitcher that prints no start record gets no
such line. With this stitcher the window tells the operator nothing while the
picture stands for the mask, and the stitcher's own lines in the runtime log
are the only sign of why. A record of the rotation's own, which is not built,
would bring the line back. Stop asks about publication as during any Play and finishes
the runner with `q`, and a run left to its end is published.

A `failed` record is claimed and reported in the progress window, at the
rink-mask stage, whether a start record came before it or not. This stitcher
prints the record for every failure of a rotation's mask: at the game's
settings, at the artifacts, at the input a preparation pass kept, at the copy
to the GPU and at the publication. The report's text is the failure analyzer's
and begins `Failed stage: calibration` beside the failed "Find the ice
surface" row, because no record names the stage to the analyzer. A mask that
ends without the record has not failed: it was cancelled, or a newer rotation
superseded its publication and it is made again. A runner that crashes prints
no record either: nothing is pending when such a runner ends, and the operator
has the transport's error state and the log. `docs/web-preview.md` says what the
browser shows there, and what the failure analyzer makes of either stitcher's
output.

One record of the rink-mask stage can still come during a rotation's mask on
an NVIDIA GPU. Where the GPU has no room for the rink model, the stitching
library says that the model runs on the CPU with `HSTREAM_CALIBRATION
stage=rink-mask status=started message=GPU memory exhausted; finding the ice
surface on CPU (may take longer)`, from inside the mask's inference. The
window's rule leaves that record to the rotation, as it left an earlier
stitcher's start.

Everything else is read as before: records of other stages, the same records
in a run whose Rotation control was not turned or whose turn the runner
rejected, and every record while a calibration is pending. Those are claimed,
at the stage the record names, shown in the progress window and held until
`stage=playback-restart status=complete`.

`HSTREAM_UI_TEST_ROTATION_MASK_ONLY=1` runs the CPU regression alone. The fake
runner prints a stitcher's records around its acknowledgment of the epoch
(`@test-stitcher-records`). With the records of a stitcher from before the
change the case covers a first and a second turn, a record printed before the
acknowledgment, Stop with publication while the mask is being made, a run left
to its end, a failing mask, the same records with no turn and after a rejected
turn, a stage other than the mask after a turn and the stage at which it is
claimed, a turn made while a launch's calibration waits for its restart, a
turn the runner acknowledges while a claimed calibration waits for its
restart, and a calibration the run finds after an acknowledged turn, with the
mask that follows its restart. With what this stitcher prints it covers a
first and a second turn whose masks print the stitcher's own lines alone
(nothing claimed, no progress window, no line of the window's, Stop with
publication), a mask that fails with no start record (claimed and reported
at the rink-mask stage) and one that fails before the rink model runs, with
the timing record and the failure alone (the same, with its cause in the
report). At a Stop with publication it holds the request
itself: the window writes `q` to the runner. It cannot tell whether the window
then gives the runner its stop time, because the fake runner exits on `q` at
once; `=mask` of the hardware case holds that.
`HSTREAM_UI_TEST_ROTATION_MASK_SCREENSHOT` names a PNG file for a picture of
what the operator has before them once an earlier stitcher's first rotation
mask is announced: the screen under `xcb`, otherwise the window, with the
progress window beside it if that is up.

`HSTREAM_UI_E2E_LIVE_ROTATION=1` is the hardware case, with whichever runner
the build launches. `HSTREAM_UI_E2E_GAME_ID` names a private copy of a
calibrated game and `HM_GAME_DIR` its root; Qt's offscreen platform is enough,
because the case plays with DriveGPT capture, no video output and Render video
off. Once frames flow it turns the control by two degrees and requires the
control applied, the turned output's mask (the stitcher's `Rink-mask
inference/publication: ... status=OK`), playback after it, and no pending
calibration, no wait for a restart and no progress window at each of those
points. It also requires that the runner printed no `started` or `complete`
record of the stages `rink-mask` and `calibration` from the turn on: a runner
whose stitcher still announces a rotation's mask fails it, and so does a mask
on a GPU without room for the rink model, whose notice is such a record. At
Stop it requires the window's question about publication shown and
answered, no interrupt line from the runner (the NVIDIA application prints
`User Interrupted` when it is interrupted; the AMD runners print no such
line), the runner's exit 0 and the exact telemetry receipt complete. `=twice`
turns a second time once the first mask is made. `=0` is the same Play and
Stop without the turn. `=mask` clicks Stop while the mask is being made, which
it reads from the timing record `HSTREAM_TIMING
scope=calibration step=mask-readback`: the stitched frame has been read back
for the rink model, and the model's session, its inference and the
publication are ahead. It requires three things: the question shown and
answered; no interrupt line; and
a runner the window did not have to kill, that is one that ended within the
window's stop time (`hstream_ui.runtime_controls.stop_timeout_ms`, thirty
seconds in the baseline). A runner that is told nothing it acts on plays on,
whichever runner it is, until that time runs out; the window then kills it and
logs `pipeline did not exit after terminate; killing`, and the mode fails on
that line. The mode does not hold that the runner was asked to finish: a
window that ends the runner with a signal passes it. A hardware run cannot see
what the window wrote to the runner; the CPU regression can, and holds the `q`.
Whether that run is then published is the runner's. The NVIDIA application
gives the end of the stream five seconds (`PipelineApplication::stopPipeline`):
a mask that ends within them is drained and the run is published, and one that
outlasts them ends the run as failed, with exit 13 and its working files and
manifest retained. Each `LIVE_ROTATION` line the case prints says what the
window had at that point.

## Evidence retained

The artifact directory contains:

- `pipeline.log`: the complete, untruncated UI/backend log;
- `log-issues.txt`: warning/error/critical lines extracted for quick triage;
- `ui-running.png` and `ui-stopped.png`: Qt window screenshots;
- `program-preview-surface.png`, `stitched-preview-surface.png`,
  `camera1-preview-surface.png`, and `preview-report.txt`: live X11 evidence
  when `--x11-preview` is used;
- `encoded-output/`: working archives; finalized MP4s are published in the sandbox game directory;
- `encoded-frame.jpg`: the best sampled output frame;
- `panorama-reference.jpg`: a review-sized panorama;
- `panorama-feature-matches.jpg`: inlier feature links between output and panorama;
- `report.txt`, `visual-report.txt`, and `visual-verifier.log`: machine-readable pass/fail evidence and match counts.

The displayed Qt preview cannot be embedded when the test uses the offscreen
platform, so the encoded archive is the visual ground truth. Scoreboard
selection uses a modal Qt dialog in hstream-ui; the E2E test exercises its
native **No Scoreboard** action when scoreboard configuration is required.

For unusually sparse footage, `HSTREAM_UI_E2E_MIN_VISUAL_INLIERS` can adjust
the default of 20. Lowering it should be accompanied by inspection of
`panorama-feature-matches.jpg`; the 35% inlier-fraction requirement remains.
`HSTREAM_UI_E2E_RECORD_MS` can extend the post-FPS recording interval; the
default is 6000 ms.

The complete fake-runner main-window comparison uses a screen large enough for
its resize and composed native-control checks:

```sh
QT_QPA_PLATFORM=xcb xvfb-run -a -s '-screen 0 2560x1600x24' \
  bazel-bin/src/apps/hstream-ui/hstream_ui_test
```

The default 1280×1024 Xvfb screen clips the test's 1500-pixel-wide focused
preview, so its top-right icon cannot appear in the captured image. The Bazel
test uses `QT_QPA_PLATFORM=offscreen` for the non-X11 behavior checks. Set
`HSTREAM_UI_TEST_DESTRUCTION_ONLY=1` to isolate active pipeline/finalizer and
transient-process destruction; it verifies safe signal teardown and process reaping on either
platform. Normal window closing still waits for the pipeline and publication.

The focused native background regression runs with
`QT_QPA_PLATFORM=xcb xvfb-run -a bazel-bin/src/apps/hstream-ui/native_preview_surface_test`.
It paints stale native pixels, grows and shrinks the preview without new video,
and verifies a black background after resize/remap. It also checks that ordinary
Qt updates preserve renderer pixels and resize does not deliver posted events.
A resized process-paused preview remains black until playback resumes; the
runner cannot redraw while SIGSTOP-paused.

The hidden-target sizing regression runs with
`QT_QPA_PLATFORM=xcb HSTREAM_UI_TEST_PREVIEW_GEOMETRY_ONLY=1 xvfb-run -a bazel-bin/src/apps/hstream-ui/hstream_ui_test`.
It resizes a hidden native target, simulates a delayed configure event restoring
its initial size, and checks that showing Program fills the letterboxed surface
without resizing the main window or draining posted events. Live X11 captures
also check the selected target's Qt and native geometry before reading the
diagnostic image.

### Reviewed rink mini-map

With a saved fitted `rink-map.yaml` in an isolated game, set
`HSTREAM_UI_E2E_RINK_MAP=1` and run `scripts/test_hstream_ui_e2e.sh --x11-preview`.
This enables the next-playback mini-map, disables player boxes, and requires
`HSTREAM_RINK_MAP status=ready` from the real runner. Inspect the Program and
Stitched preview captures for the rink and player circles matching detection-box colours.
`HSTREAM_UI_E2E_RINK_MAP_SIZE=large` and
`HSTREAM_UI_E2E_RINK_MAP_POSITION=upper-left` exercise the next-playback display
preferences (also accepts `compact`/`standard` and `lower-left`). The fixture
must match the copied game's calibration; partial/stale maps fail preparation.
The ordinary archive geometry check still runs, since the map is preview-only.

### Rink map editor's mask assistance

On a private copy of a game with a completed, leveled NONA calibration whose
`_hockeymon/rink_mask_0.png` was removed or replaced by one of another size,
`HSTREAM_UI_E2E_RINK_MAP_MASK=1` with `HSTREAM_UI_E2E_GAME_ID` opens the game
in the real window, clicks **Rink map and goals…** and then **Use rink mask**
in the editor. The editor starts the matching build's `hstream-cli`, NVIDIA or
AMD, and the check requires a board suggestion from the mask that run
published and a game no run owns afterwards. `HSTREAM_UI_E2E_RINK_MAP_MASK=stop`
presses the progress dialog's **Stop** when the runner reports its mask stage
and requires the marks as they were; in a ROCm build it also requires the game
without an owner, which the NVIDIA runner does not give back. The window's own
readers hold the calibration's lock for moments after a game is loaded, and a
click on **Rink map and goals…** in one of those is answered with "Calibration
is changing"; the check clicks again, as an operator would. It saves no map,
and prints on stderr the progress texts it reads from the dialog every 20 ms,
the editor's last status and the game's owner. It opens no preview, so it
runs under Xvfb or, as checked on NVIDIA, with `QT_QPA_PLATFORM=offscreen`.

Interactive Program playback with only DriveGPT telemetry must use the same managed
publication lifecycle as a run with video archives. `hstream-job
--interactive-publication` accepts this case only when the saved recipe explicitly
sets `hstream_ui.job.capture_telemetry: true`; it preserves the selected live sinks
and does not add an encoder. Stop must publish a completed telemetry database and
its native receipt before releasing the run. Calibration-only and experiment
preview sessions remain excluded from telemetry capture.

A real saved-leveling follow-up can use `HSTREAM_UI_E2E_SAVED_LEVELING_POINTS`
with an existing genuinely completed `HSTREAM_UI_E2E_GAME_ID`, a new artifact
directory, and a YAML file containing two pairs of reviewed original-image
coordinates (`[[[left_near_x, left_near_y], [left_far_x, left_far_y]],
[[right_near_x, right_near_y], [right_far_x, right_far_y]]]`). It opens the
ordinary Level rink dialog, places corners with mouse clicks, requires the native
rectangle estimate and rendered Preview, selects Use angles, and saves through
Save Preset. It then runs actual Calibration regeneration, captures Stitched,
stops normally, and reloads the saved controls. Use only independently reviewed
landmarks; the hook does not establish their physical accuracy. It rejects
`HSTREAM_UI_E2E_PREPARE_GAME` and must not be combined with fresh-import flags.
Pin `HM_CONFIG_ROOT` to the exact product configuration and include all tracked
configs when freezing a Bazel-shaped runtime; a test binary alone can otherwise
resolve installed configuration.

`HSTREAM_UI_E2E_VIEW_EDIT=<plan.yaml>` makes one saved-view edit on a completed
game and plays it, with the real runner of either GPU backend
(`SavedViewEditE2E.h`). The plan names the edit, and the case makes it through
the Stitched controls an operator uses: the projection, its parameters, Fit
panorama to camera coverage and the fixed field of view, Auto projection canvas,
Auto crop, Adjust crop (Auto, Full canvas, or Manual with four trims), Max
stitched width, the rink, its pitch and roll, Reset to rink defaults, Level rink
(posts, the three angles typed, the dialog's own Preview, Use angles), the ice
mask frame and Reset Controls. A control that is disabled or not shown fails the
case. It then presses Save Preset, selects the plan's run mode with no archive,
no DriveGPT database and Render video unchecked unless the plan says `render:
true`, presses Play, lets `play_ms` of the recording go by once any calibration
the run needed has completed, and presses Stop. `stop_at` names a text of the
run's log at which the case presses Stop calibration instead, and
`expect_status: pending` starts from a saved request, for the Play after a
stopped or failed one. The header lists the plan's keys.

The case needs `HSTREAM_UI_E2E_GAME_ID`, a private `HM_GAME_DIR` and a new
`HSTREAM_UI_E2E_ARTIFACT_DIR`. It refuses an unset `HM_GAME_DIR`, with which the
window would open the account's own game of that name, and
`HSTREAM_UI_E2E_PREPARE_GAME`, which rewrites the game's metadata. Both are
refused before a window exists. The plan is read once the window has started,
so a malformed one leaves in the root's game what any start of the desktop
leaves there, the window's own empty lock files. Into the
artifact directory it writes the game's configuration before the edit, after
Save and after Play, the window's run log and `result.json`: what each control
held after the edit, what Save did, how the run ended, the files the game held
after Save and every dialog the window opened that the plan did not ask for.

Save is one of `reframe` (an edited view of the saved alignment was staged),
`saved` (saved without one), `refused` (the window's reason is in `save_log`),
`not-saved` (Save Preset was pressed and the window logged nothing),
`nothing-to-save` (Save Preset was not offered) and `not-requested`. Play is one
of `played`, `calibration-failed`, `stopped-in-calibration`,
`stop-reported-as-failure` (a stop the window then logged as a failed
calibration: the runner reported its operator's Stop as a failure), `ended` (the
run ended by itself before it had played `play_ms`), `no-progress` (two minutes
after the calibration the run needed, or after Play where it needed none, it had
not played `play_ms`; a position that still advances does not renew the two
minutes), `timeout` (the plan's `timeout_ms`), `not-started` and
`not-requested`. A problem of the plan or of the window, a malformed plan
included, fails the case and is listed in `problems`.

The case runs with `QT_QPA_PLATFORM=offscreen`, where the runner gets a fake
sink and no host needs a display. Give it a private `XDG_CONFIG_HOME` and
`XDG_STATE_HOME`: the window writes its settings under the first, and its
runner opens a diagnostics session under the second, where retention keeps
the newest 24. Give an NVIDIA run a private `HSTREAM_RUNTIME_CACHE_DIR` as
well: a run by hand without one stages `launch-*` directories of links under
the account's `~/.hstream`, one for the window and one for its runner in each
of `gst-plugin-path` and `runtime-lib-path`, and rewrites the plugin registry
there. It does not judge the calibration:
compare the game's projects, maps, seam and panorama before and after. A saved
view that is kept reuses the alignment only while the game's solve settings are
the saved ones, so the case changes nothing else before Save.
[Saved-view edits on AMD](amd-gpu.md#saved-view-edits-on-amd) is the table it
was written for.

### Saved-map readiness and Play ownership

An optional saved-map readiness check can hold the calibration artifact lock even
when rink-aware framing is off. Cancellation does not release that ownership;
Play and Restart wait asynchronously for the worker to finish before admission.
Idle scoreboard and rink-map checks share read-only game admission. An inconclusive
rink-map snapshot is retried. An interrupted map transaction can be recovered
on explicit Play under the game claim. Stop cancels that launch and releases
the claim after the worker finishes. A chapter warning accepted for a pending
launch remains acknowledged through retries for that same game and warning.
The idle scoreboard layout check also holds a read snapshot. Play interrupts
that check and retries busy game admission or stitching artifacts on the
admission poll. It reserves its calibration lock before opening a managed run.
Repeated Play cannot create another launch, and Stop, closing the window, a game
change or a newer pipeline generation cancels the pending request.

Clean Stitching and a camera tab's Play are one click with no queue behind
it. Their claim asks the scoreboard check to stop and tries the admission
again for up to one `workflow.poll_interval_ms`, so a reader that holds the
lock for a moment does not drop the click. A reader that stays longer is
logged as `Game admission is busy`, and the click does nothing.
`test_clean_stitching_calibration` holds a reader for a quarter of that
interval and for all of it. It then makes the window's own scoreboard check
the reader: with `HSTREAM_UI_TEST_SCOREBOARD_CHECK_HOLD_MS` set, the check's
thread keeps a snapshot of the game before it checks, until it is asked to
stop and for that many milliseconds at most, and the click has to clean
without a busy admission.

`rink_framing_controls_test` holds a real temporary artifact lock past cancellation
and checks that readiness retains ownership while the GUI continues processing
timers. The full `hstream_ui_test` uses the same lock with a fake runner to check
one deferred launch, repeated Play, Stop, game changes and generation fencing.
The focused case also holds a scoreboard snapshot and the stitching lock separately,
toggles telemetry, and checks that releasing the reader starts Program with
the completed calibration. It has the window's own scoreboard check keep its
snapshot through the same switch, where Play has to be playing within five
seconds and not after the two minutes the check would keep it, and it takes
the admission's lock as a transaction does for one Play click, which has to
queue its start and open no ownership dialog.
`test_window_close_stops_pipeline` closes the window on a Play queued behind
a reader and checks that nothing starts once the reader has left.
Players settings remain editable while Play waits. If those edits fail validation
after readiness retires, the waiting message and control lock must retire too.
Correcting the settings must permit one new Play without an intervening Stop.
`HSTREAM_UI_TEST_DEFERRED_PLAY_VALIDATION_ONLY=1` runs that focused fake-runner
regression; it also runs in the ordinary pipeline-buttons suite.
These CPU checks do not qualify actual GPU playback. The failed native scoreboard
startup remains retained; rerun it against the newly frozen runtime before
claiming that live case passes. The browser already uses supervised native
admission and retirement; no browser-side lock or readiness bypass is added.

### Independent source-camera playback

Each source-camera tab has Play/Pause, Stop, a click/drag seek bar and an elapsed /
total clock. The timeline is the original ordered recording chapters, before
Input trim, synchronization or Playback start. Only one camera decoder exists.
Leaving its tab pauses both video and audio; playing or seeking another camera
retires the previous graph and restores that camera's session position.
Program/Calibration Play, workflow dialogs, INT8 preparation, source replacement,
game changes and window close destroy the source graph before admitting other
work. The retained camera graph holds the ordinary game operation claim, including
while paused; another window cannot claim the same recording. Stop releases it.

`SourceCameraPlayer` uses local MP4/Matroska/AVI demuxing, a hardware video decoder and native
GPU renderer, plus local audio when the recording contains it. It creates no
calibration, inference, output archive or intermediate video file. Polling uses the
existing UI runtime-control interval; opening/seeking uses the configured pipeline
stop timeout. Qt's global wheel guard also protects the camera seek bars.
Recognized chapter names use the same recording/chapter ordering as Program.
Unknown explicit names retain their selected order. Video-track duration excludes
audio tails, including during playback and end-of-recording handling.

Unchanged status polls never remap or clear the native target. Pausing retains the
last presented frame. After a tab return or an actual geometry change, the camera
player redraws its retained GPU sample without decoding, seeking or CPU readback.
Left/Right seeks backward/forward 10 seconds while the preview or its transport
has focus, preserving paused or playing state. Input and optics fields retain
their normal keyboard editing.
This is separate from a SIGSTOP-paused external pipeline, which still cannot
redraw a cleared resized surface until it resumes.

Run the GPU/Qt regression with an X11 display:

```sh
bazelisk build --config=opt --cpu=k8 //src/apps/hstream-ui:source_camera_playback_test
QT_QPA_PLATFORM=xcb bazel-bin/src/apps/hstream-ui/source_camera_playback_test
```

The test also starts and cancels a local stitching experiment in a disposable game, then plays the right camera
with its saved vertical flip and changes the flip while paused. To repeat that handoff on original chapters, pass
a left and right file to the same binary and set `TEST_TMPDIR` to a writable directory on their filesystem.
The fixture hard-links the recordings and writes its settings and ownership records to the temporary game.
Desktop playback and seeks run in the Qt process. On NVIDIA, chapter and flip changes retire the decoder and
GL resources while retaining the X11 connection to the camera window. Stop also releases that connection.

The test generates short chapters in temporary storage and exercises actual GPU
playback, paused cross-chapter seeking, tab departure, independent positions,
mutually exclusive decoders and retirement before Program admission. Browser
counterparts are `test_webapp_stream_source_camera_browser.py` in HockeyMONWeb,
using original MP4 byte-range responses and the same lifecycle. Browser decoding
uses the client's media support; an unsupported recording reports an error.
The native test checks actual X11 front-buffer pixels across pause and tab return,
and rejects repeated remapping during playback. The browser counterpart checks
the decoded paused frame and retained pixels. Both readbacks are bounded test
assertions only. `source_camera_container_test` separately covers H.264 MKV/AVI,
paused seek/redraw, video duration, audio-tail clipping and decoder retirement.
Offset MP4/Matroska recordings also verify normalized positions and final-frame
coverage. The native player translates through the demuxer's actual stream-time
segment; physical source timestamps remain attached to presented frames.

Desktop camera Play and Seek run in the Qt process. During an NVIDIA HEVC seek, a temporary GStreamer pad probe
keeps compressed pictures out of NVDEC until the final seek segment reaches the decoder. A superseding seek
updates the awaited segment. The probe removes itself before steady-state playback resumes.

NVIDIA HEVC camera seeks restart the hardware decoder between two identical accurate
seeks, matching the recorded-source and Highlights workaround. Without that
restart, 8K Main 10 HEVC can retain older pixels in the right side of the picture
even while its PTS and left side advance. This is decoder state, not stitching
or selection of another camera. AMD retains its VA seek path; the browser uses
its own media decoder. No CPU video transfer is added to playback.

The restart keeps the renderer flushing while the decoder changes state
(`SourceCameraDecoderRestart.h`). The probe stops the first seek's pictures, so
where little of a chapter is left the demuxer reaches its end at once, and the
end of stream goes through the idle decoder into the renderer. In a PAUSED graph
it stands there until PLAYING or a flush, and the thread that brought it holds
the stream lock of the decoder's sink pad meanwhile. A decoder set to NULL at
that moment waits for that lock for good, in the thread that polls the player:
the window would stop answering, as the seek test did beside other work. A
flush-start to the renderer's sink pad sends away what stands in it and lets
nothing wait there. A flush-stop opens the pad again once the decoder is back:
a flushing sink pad passes no seek upstream, and a recording without an audio
track has no other sink to carry the second seek to the demuxer. The Jetson step
ahead of the first seek sends the flush-start alone, so that seek reaches the
demuxer through the audio branch only (read from GStreamer's source, not run on
a Jetson).

`source_camera_decoder_restart_test` holds this without a GPU. It builds the
graph from core elements, with and without an audio branch, and seeks it as the
player does. With the first seek's end of stream, and then with a frame,
standing in the paused renderer it shows that the decoder alone does not leave
PAUSED, that the restart takes the decoder to NULL behind a flushing renderer
and back, and that the graph then takes the next seek and prerolls again:

```sh
bazelisk test --config=opt --cpu=k8 //src/apps/hstream-ui:source_camera_decoder_restart_test
```

`source_camera_seek_pixels_test` compares eight vertical strips of the actual
640×360 X11 preview against a software-decoded reference after repeated paused
seeks, chapter replacement and retained-frame redraw. Smooth reference regions
exclude edges where GL and FFmpeg scaling filters differ. It also checks that
a playing seek preserves Play, then verifies another paused seek. Its default
fixture is a temporary 8K Main 10 HEVC clip with changing colors. Both GPU
backends run the same comparison. Readback and software decoding exist only in
the test. An original recording and chapter-local time can also be supplied:

```sh
bazelisk build --config=opt --cpu=k8 //src/apps/hstream-ui:source_camera_seek_pixels_test
QT_QPA_PLATFORM=xcb bazel-bin/src/apps/hstream-ui/source_camera_seek_pixels_test
# 00:14:16 is 87.232 seconds into the second 768.768-second chapter.
QT_QPA_PLATFORM=xcb bazel-bin/src/apps/hstream-ui/source_camera_seek_pixels_test \
  "$HOME/Videos/ccmwi-humber-valley-sharks/GX020116.MP4" 87.232
```

Local validation passed the full optimized x86_64 build, NVIDIA camera playback
test, camera-tab preflight and the browser source-camera regressions against the
generated contract. ARM64/SBSA validation needs a native ARM64 host; this machine
is x86_64. Jetson validation was unavailable because its local sysroot is absent
and `stubby` did not respond to SSH. AMD compile and hardware limits are recorded
in `docs/amd-gpu.md`.
