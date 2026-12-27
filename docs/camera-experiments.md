# Camera experiments

Camera experiments replay a short passage from its historical play-tracker state.
Change pan speed, acceleration, braking, zoom, or player filtering and compare the
result with the recorded camera. Every trial starts from the same state immediately
before the first selected sample, including living boxes, motion, and player history.

## Record the inputs

Enable **DriveGPT database** when recording. Each completed run publishes one
`<game-id>_telemetry-N.db` in the game directory. It contains detections, ordered
tracks, camera outputs, timestamps, configuration history, rink masks, exact
native inputs, and periodic checkpoints. No CSV companions or saved stitched MP4
are required. See [telemetry databases](telemetry-database.md) for the shared format.

Keep the **original camera chapters, game `config.yaml`, and stitching maps used
for the recording**. Experiment preview can decode and stitch those sources on
the GPU for just the selected passage, without saving a stitched movie or rerunning
inference. Native SQLite recordings use their archived launch configuration for
camera order, chapter order, source starts, synchronization, blend, rotation,
precision, and tone. The selected maps must also reproduce the recorded
Hugin/rotation/canvas generation. Their own revision is a digest of what was
loaded, carried to the stitcher so the maps cannot change between preparation
and playback; it is not compared against the recording. Preparation reports
a mismatch instead of substituting a newer calibration. A selected segment whose
geometry has no stitched-output identity, including a maskless segment, requires
its uncropped stitched archive rather than launch-time rotation. Preparation does
not recalibrate. AMD launch envelopes are rejected because their pre-materialization
precision and tone semantics differ from this NVIDIA replay path; that refusal
reads the archived envelope rather than the host, so an NVIDIA desktop refuses an
AMD run's database too. [AMD GPU support](amd-gpu.md) records the gap from the
recording side.

For legacy and manually configured sources without an archived launch document,
original-camera preview uses the effective seam blend and feather width from the
baseline, user settings, and selected game's configuration. Native stitcher aliases
take precedence within each layer. Preparation freezes the resolved settings, and
saved trials record them alongside the other stitching settings. Unsupported blend
modes fail preparation before the GPU graph starts.

An **uncropped Stitched archive** is also supported. It may be proportionally
downsized. Geometry validation keeps the two-pixel allowance for uniform-resize
rounding and also accepts independent rounding down to even dimensions when both
axes share one encoder scale. The archive must have no padding or cropping;
matching dimensions alone do not prove its provenance. Camera coordinates remain
in the recorded canvas and the cropper scales them to the archive's resolution.
A Program archive contains only the old camera view and cannot reveal pixels
outside that crop.

## Choose a recording and trajectory

**Recording version** defaults to **Latest unplanned**, meaning the highest
positive numeric publication generation that is unique in the catalog, has one
completed native run across all games in its database and lacks a Lookahead
label. The picker marks `lookahead` and `lookahead_…` as **Lookahead** even
when supplied by the operator. Those generations, duplicate generations and
merged databases remain explicitly selectable.
Each explicit version binds its exact database and native run UUID. Changing
**Recording** reselects the catalog row for that database/run, or **Custom
recording** when no row matches. Preparation freezes that selection. A unique
stitched archive with the same generation is paired as its panorama candidate
when a canonical game database's only completed run belongs to this game and has an
unambiguous stitched candidate. Merged databases, foreign-prefix databases and
duplicate archives stay unbound and require explicit media selection. The two
interfaces part company on how far that goes: the browser refuses such a version
outright, while Qt lists it as an ordinary row and a foreign-prefix file with a
completed run for this game can be the Latest unplanned one there. Manual
database and legacy selections remain available as **Custom recording**.
Versions without a stitched archive can still use compatible original cameras or
metadata-only inspection. A planned recording's Original view is its recorded
planned Program camera; recomputed baselines and trials use the native follower,
as `src/libs/playtracker_replay/README.md` describes.

**Camera trajectory** defaults to **Current code + current config**. Preparation
restores the selected recording's checkpoint and exact ordered player inputs.
After source confirmation, it creates a trial with the current Camera controls
copied from the main window. The recorded original and historical-config
recomputed baseline remain available for comparison. Later trials retain their
independent overrides.

**Recorded telemetry** instead reads the archived fast/Program camera rectangles
without deserializing checkpoints, stepping the current native policy, or
requiring current-code trajectory parity. It supports video, frame inspection,
recorded player boxes, and the archived rink mask. Replay trials, Save trial,
rink-aware trials, and the computed Play-tracking diagnostic overlay are
unavailable in this mode. This keeps old recordings viewable after native policy
or checkpoint implementation changes. When native replay rows are absent,
recorded-only mode uses the archived camera and track rows directly, with a
full-canvas arena and the launch configuration's fixed-edge rotation. Archived
property and camera-policy events update those angles at their sample boundaries.
Direct NONA camera-space leveling, including an omitted or null mapping backend,
suppresses fixed-edge correction across every frame and event. Missing rotation provenance fails preparation for those frames.

The `role-size-v3` checkpoint implementation identifies largest-person selection
before camera role exclusions. Preparation verifies earlier `rink-units-v2`
recordings with their original role-first ordering, while the recomputed baseline
and new trials use the current rule. Ranking recombines exact eligible inputs with
archived role boxes in the original observation order; excluded roles remain out
of camera subjects. Database and CSV recordings use the same path. Saved trials
carry each frame's effective largest count beside its eligible tracks, so the
original count in persistent tuning never needs to change.

The defaults come from `camera_experiments.recording_version: latest` and
`camera_experiments.trajectory_mode: current` in the shared baseline. The
trajectory default carries further than the two interfaces: a request that
names no mode resolves it, which is how a browser older than this feature is
served, so setting it to `recorded` would give every such request a one-view
catalog that an older browser refuses outright. Change it only together with
the browsers that read it.

Source confirmation is bound to the exact database, native run, source geometry,
panorama and recording kind. Changing any established member clears it. The first
native-run discovery may fill an unknown run for the same confirmed database and
media. A newly published Latest or a changed established run requires fresh
confirmation before a current-config trial can start.

Native launch envelopes require the selected segment's Hugin, rotation and canvas
identity. Direct HockeyMON resolved launch maps do not carry that native identity;
when it is absent, original-camera replay retains the selected or staged game's
calibration fallback. Choose the matching stitched archive when replay must not
depend on that calibration. Native launch entries keep raw paths for empty-authority file URIs when those files
exist, with URI decoding as an encoded-file or `localhost` fallback, and are re-encoded
without allowing a semicolon to split the playlist. An unescaped hash/question
delimiter cannot fall back to a truncated filename; percent-encoded delimiters
decode normally. Direct HockeyMON replay uses
the actual `source_video_paths`; two inputs map to Left/Right, while longer lists
require an exact saved chapter partition. Direct normalized launches preserve
conflicting top-level offsets over nested values; native-envelope fallback keeps
nested precedence. Original-camera replay uses the selected direct geometry's
archived post-stitch rotation when present instead of its launch-time rotation.
Staged playlist aliases do not replace archived synchronization offsets. An
existing launch event over 16 MiB fails preparation instead of falling back to
current configuration.

## Preview tabs and play-tracking controls

**Program** shows the selected trial's camera crop. **Stitched** shows the full
prepared panorama, letterboxed at its original aspect ratio. Both tabs use one
set of Tracking, Motion, Players and Rink framing controls, the same selected
trial and the same timeline and transport. Switching preserves the inspected
sample and Play/Pause state; a brief GPU graph refresh presents the new view.
The panorama's saved calibration is reused. Controls that could recalibrate it
are omitted.

Each parameter is the control the main window builds for the same id, over the
same stored domain: a slider for a range, a check box for an on/off setting, a
whole-number box for the ignored-player count and a decimal box for the
oversized-player percentage. The override check box carries the label; the
widget beside it is the value. `src/libs/tracking/CameraControlSpecs.h` holds
that choice once, with how to read the stored number and a plain-language
description both surfaces show on hover, and `sync_stream_contract.py` carries
it to the browser. A slider reads its position in those units — `1.46x`, `50%`,
`12 frames` — and labels its two ends with bare numbers, the way tick marks
are bare, so a breakaway group share sitting at its 50% minimum reads `50%`
between a `50` and a `100` rather than as half of a 0-100 scale. Labels
therefore carry no `x10`/`x100` suffix.

Units have to fit the narrowest panel. Carrying one at both ends pushed this
dialog's Motion tab into a horizontal scrollbar that hid the reading and the
maximum of 11 of its 13 rows — the very misreading above. `control_rows_fit`
in `camera_experiment_dialog_test` now fails when any tab scrolls sideways or
any reading or maximum lands outside it.

Frame counts and pixel speeds are reference units, not this recording's:
`ScaleCameraMotion` converts them once from the reference rink and frame rate
in `rink.camera.motion_reference`, so a time-to-destination of 12 frames is 24
on a 59.94 fps source. The readout shows the configured number, and each
control's hover text says the runner converts it. Two ratios convert as well,
because they are per-frame: the overshoot speed ratio by `pow(v, 1/f)` and the
breakaway catch-up gain by `1/f`. The fractions that describe a proportion
rather than a rate — group share, edge bias, speed-limit scale, frame scale,
zoom aggressiveness, the oversized percentage and the ignored count — are
dimensionless and are not converted. See `docs/camera-motion-scaling.md`.

The Players tab includes **Ignore referees for play tracking** and **Ignore
goalies for play tracking**, with the main Program controls' values. Enable an
override and tick its value to exclude that role, or untick it to include it. Unchecking the
override retains the recording's original filtering. Apply, trial isolation and
Save behave like the other play-tracking controls. These filters change camera
framing; excluded people remain visible in the diagnostic player drawing.

Role trials read pre-filter observations and the selected detector's role map
from the recording's archived configuration text, never today's detector files.
This lets a trial include people excluded when the recording was made. A
recording with unidentified non-player classes or missing original tracks cannot
support these overrides; preparation still works, and a trial reports that the
two overrides must be unchecked. A person-only recording cannot distinguish
referees or goalies, so these settings cannot reclassify its observations.

## Try a camera change

1. Click **Camera experiments** in the HStream window.
2. Keep **Latest** or select a **Recording version**. For a merged database,
   select the native run in **Recording**. Keep **Current code + current config**
   or select **Recorded telemetry**. Choose **Original cameras ·
   stitch during replay** and the original game directory, or **Saved uncropped
   panorama** and an existing archive.
3. Check **Playback start**, inherited from the main window and editable only in
   this dialog. Set **Start offset** relative to it and **Duration** (normally
   10–30 seconds). All time fields accept seconds (`12.5`), `MM:SS` (`90:23`
   means 90 minutes and 23 seconds), or `HH:MM:SS`, including milliseconds.
   Offsets must be zero or greater. The end is exclusive. Changing this dialog
   never writes Playback start back to the main app configuration.
4. **Video start offset** follows Start offset and can be corrected independently
   for differently aligned media. The archived recording's launch origin maps
   source time to telemetry time; older captures without that provenance assume
   their first sample corresponds to Playback start. Saved panoramas with an
   archive sidecar use its own source-time origin. Confirm the source and geometry
   checkbox after checking identity and alignment; matching dimensions alone
   cannot establish that sources contain the same footage.
5. Click **Prepare historical start**, or click **Play preview** to perform the same
   preparation and then start the recomputed baseline automatically. Play-before-
   Prepare waits for the first actual native camera state and does not also arm a
   current-config trial. Preparation queries the nearest preceding checkpoint and advances through the original
   inputs to the selected boundary. It verifies the recorded camera trajectory
   before making the session available. The **Visual timeline** redraws from the
   prepared trajectories before automatic playback opens.
6. The experiment starts with a snapshot of the main window's current camera
   settings, including player filtering and the selected fast/Program boxes.
   These parameters are enabled for the trial; uncheck any parameter to retain
   its historical value instead. Edits remain pending until **Apply** is clicked; its button lights up while
   changes are pending. Apply calculates one trial from that snapshot. Confirm the video source before edits
   can create a trial. The preview refreshes its current sample through a new
   presentation generation before accepting the new crop. This seeks the saved
   panorama and rebuilds an original-camera graph at that sample; playback may
   briefly refresh but does not restart the range. A paused preview stays on the same frame and
   remains paused. Further edits stay pending for the next Apply, even while
   the previous snapshot is calculating. Source, Save, and
   playback-rate controls retain their pause requirements.
   In the browser, Pause and Stop requested during calculation hide the pending
   preview immediately and run after that calculation finishes.
7. Use **View** to compare the recorded original, recomputed baseline, and named
   trials. **Repeat range**, the timeline, and the frame buttons revisit the same
   passage. A frame step completes when the GPU renderer presents its matching
   video frame. Click the **Visual timeline** to seek directly to a frame and
   inspect it paused, then press **Resume preview** to continue from there.
   Pause retains the current graph and presentation operation; Resume continues
   without seeking or rebuilding it. The timeline compares the original and
   selected Program camera's horizontal position.
8. **Save trial** writes a YAML descriptor with the starting checkpoint, selected
   inputs, overrides, camera trajectory, and media/time binding. Original-camera
   bindings include the prepared config, chapter identities, synchronization
   offsets and stitching revision. **Screenshot**
   captures the displayed frame and experiment controls.

The frame status begins with the selected video's time as `MM:SS.xx`, extending
to `HH:MM:SS.xx` after an hour. It uses the same media/time binding as preview;
the following sample time remains elapsed telemetry time within the selected
range. The native browser catalog carries `video_origin_pts_ns` so the browser
label uses that identical binding.

Saving runs on a background worker. **Cancel saving** requests cancellation and
retains the prepared trial; closing the dialog cancels and waits for the worker
to retire. Cancellation observed at the serializer's prepublication checks
aborts the save. A request racing the final check and atomic commit can still
finish successfully; that file remains saved.

The browser uses `camera-save-cancel-v1` for the same operation-only cancellation.
Each Save freezes its selected trial and a random token before admission. A
separate token-bound cancellation lane remains readable during serialization;
it does not advance ordinary command sequencing or admit other mutations. Its
acknowledgment only accepts the request. The original Save acknowledgment reports
the committed receipt, failure or cancellation after worker retirement. Native
retains up to 256 token bindings and outcomes for the session without eviction;
the outer supervisor durably retains admission, early-cancel tombstones and
results so delayed or repeated requests cannot start a second Save. A cancelled
Save leaves the prepared comparisons usable for another attempt. Whole-session
Close, lost-owner and lease-expiry cleanup remain supervised separately.

Original means the camera trajectory in the CSV. Recomputed baseline means the
historical starting configuration held constant across this passage. A candidate
holds that configuration plus its overrides. Recorded control changes after the
selected start therefore remain visible in Original, but do not overwrite a trial.
Experiments use their own controls and tracker instances, independent of live
Program controls and presets. Changes in an open experiment do not change the
main window, and later main-window changes do not overwrite the experiment.

Every parameter opens at the camera's current configuration. Qt passes the
main window's live control values into the dialog, which widens a slider whose
saved value is outside its presentation range and ticks that parameter's box;
the browser does the same by reading the rendered Program Controls form by
`data-qt-control-id` when the dialog opens. Untick a parameter to leave it at
its recorded value.

Camera Experiments has no parameter defaults of its own. Where there is no
such form to read — the published contract default, the browser's pre-open
state, and a dialog opened with no main window — each control resolves from
the canonical `rink.camera` or `rink.tracking` key it maps to, scaled into the
units its slider shows. The baseline has no `camera_experiments.controls`
block to restate them, and the control list comes from `CameraControlSpecs.h`.
`ReadCameraExperimentControlDefaults` resolves this for Qt and
`sync_stream_contract.py` for the browser; both reject a canonical value that
is missing or outside the control's slider range rather than clamping it into
one.

## Rink-aware framing experiment

With **Original cameras** selected, prepare a recording whose calibration matches
a saved, reviewed rink map. The **Rink framing** tab enables an optional framing
adjustment with independent controls for anticipating play, including the nearby
goal, and widening during rushes or tightening during settled play. It defaults
off. Partial, missing or stale maps leave this option unavailable with a reason;
ordinary camera experiments remain available.

An edit creates two named views, **native** and **rink-aware**, with identical
camera overrides. They differ only in the rink adjustment and replay exactly
the same native player observations and starting state. Switching views while
paused keeps the inspected sample for direct A/B comparison. The
guide estimates collective motion from box feet in rink metres; it has no puck
or home/away classifier. Existing ice-mask filtering and native player exclusions
are preserved. The timeline shows each resulting Program path and crop width;
the frame label reports speed, added lead, width ratio and goal-framing requests.
A goal request is a framing preference, not a guarantee that the goal fits at
every instant while the camera catches up.

The adjustment uses at most 256 observations and 512 motion histories, rejects
implausible motion jumps, waits for three consistent tracks, and resets across
time gaps and seeks. Pan/zoom changes are bounded and smoothed. Without reliable
motion it returns toward the native camera. Experiment choices affect the trial
only. **Program → Rink framing** separately enables the same guide for playback
and Program archives. Both switches default off; anticipation is preselected,
while goal framing and adaptive zoom default off to preserve native zoom.
Save trial retains the exact map evidence, settings, calibration identity and
per-frame diagnostics alongside its camera trajectory.
The **Play tracking** overlay continues to show the native policy's boxes and
movement thresholds before the adjustment; the visual timeline and frame label
show the selected trial's final Program rectangle.

`RinkCameraGuide.*` performs this metadata-only computation in trial replay and
the native Program path. Its independent Bazel target does not depend on replay.
`PlaybackRinkMap::Project` prepares the two goal anchors with a bounded inverse
projection; it does not run for every player/frame. Original-camera preparation
retains the published maps' width cap, including capped historical canvases.

## Program playback and archives

Select **Program → Rink framing → Enable rink-aware framing** for the next run.
The current choices apply to desktop playback, Program archive encoders and
saved job scripts. They are independent of the mini-map display toggle.
Anticipation preserves the native crop dimensions. Goal framing and adaptive
zoom can widen the view and must be selected separately. Saving a preset retains
the choices; the active run keeps the choices it started with.

The checkbox is disabled until the selected game has a saved, reviewed map
matching its calibration. An unavailable saved selection stays checked and shows
why it cannot run; **Turn off rink-aware framing** explicitly clears it. The
background readiness check follows map/calibration file changes and pauses during
playback. **Check map again** retries after external repairs. It is disabled
until the game has a completed stitching calibration to check a map against,
with the tooltip "Complete and save stitching calibration before checking its
rink map."; the browser disables its button for the same reason.

Play and Program job export reject an enabled option without a usable map.
Stage restart retains readiness for unchanged files; if a check is pending, the
restart waits for its result and reports an invalid map instead of losing the request.
Export also rejects pending settings that would invalidate the calibration before
publishing those settings or creating a script. Calibration, player-frame scans
and model/mask preparation clear the Program-only framing request.
The runner checks again before building the graph, including on the execution
host of an exported job. Missing, partial, inconsistent or stale maps are errors.
The tracker also rejects map-loading failures and mismatched live output, even
before detections arrive. It never silently switches an enabled guide to native
framing. Calibration-only runs remain available to repair the map. Disabled
framing does not load a map in the runner. Frame processing uses metadata only, applies the
guide after the native policy and before Program crop metadata/drawing, and
leaves native state and exclusions intact. Seeks and source/geometry changes
reset motion history; it warms up again from current tracks.

For CLI jobs the settings are numeric flags under
`pipeline.ds-playtracker.private-properties`:

```yaml
pipeline:
  ds-playtracker:
    private-properties:
      rink-camera-enable: 0
      rink-camera-anticipate: 1
      rink-camera-frame-goals: 0
      rink-camera-adaptive-zoom: 0
```

Use `--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1`
to enable anticipation with the defaults. The execution host resolves the game
directory; exported options contain no local map path. Stitched-only jobs omit
the Program policy entirely.

For a numerical comparison without video decoding:

```sh
bazelisk build --config=opt //src/libs/playtracker_replay:rink_camera_comparison
bazel-bin/src/libs/playtracker_replay/rink_camera_comparison \
  /path/game_telemetry-1.db /path/game 600 20 /tmp/comparison.csv
```

Offsets are relative to the recording's first PTS. The output aligns baseline
and trial rectangles to the same sample and reports guide diagnostics. Existing
output files are refused. For matched GPU screenshots and a moving A/B playback
check, the dialog test accepts `--rink-comparison RECORDING.db GAME_DIRECTORY
ARTIFACT_DIR OFFSET DURATION PLAYBACK_START [anticipate|goals|zoom|combined]`.
PLAYBACK_START is the original source-time launch origin in seconds. The
optional mode selects anticipation (default), goal framing, adaptive zoom
or all three together. Use a separate artifact directory for each mode.
Use a long enough clip for two moving
passes of more than 60 frames each with looping disabled. The Blackhawks
check uses 120 seconds. The test compares three
quarter points. After seeking back to the beginning it captures samples
one, eight and nine from both views. Keep images outside the repository.

## Preview controls and drawings

**Player boxes**, **Play tracking**, and **Rink mask** above the preview can change
while playing or paused. Player boxes use the recorded observations, with stable
colors and gray `IGNORED` labels for the selected camera policy's exclusions.
Play tracking uses the same camera boxes, thresholds, clusters, and movement
geometry as the live preview, computed for Original, Baseline, or the selected
trial. [Play tracking overlay](play-tracking-overlay.md) explains each mark.
These drawing choices stay in this dialog and do not change camera policy.

The rink mask comes from the selected database's archived geometry, not the
current game's calibration. Missing, invalid, or unsupported archived masks disable
that toggle with an explanation. Legacy CSV recordings can draw players and
tracking but do not contain a historical rink mask. Scaled panoramas and camera
rotation use the production cropper's coordinate transform for every layer.
Changing drawings on a paused frame reuses one retained GPU output buffer; it does
not seek, rerun inference, or reconstruct the source graph.
Pausing keeps the image visible. Resizing or maximizing a paused preview redraws
that same retained GPU frame without advancing playback. Pause and Resume keep
the transport and preview geometry unchanged: Play reserves its widest label,
and the progress and activity rows retain their space, so repeated clicks at one position do
not resize or wrap the controls. Pause also freezes the original-camera graph's
running time, so Resume continues the queued frames at their normal rate without
adding a catch-up burst. A paused original-camera seek finishes presenting its
exact target before the graph enters `PAUSED`; preroll does not leave its clock
running behind the retained image.

Preparation and preview startup, seeks, loops, and teardown run in the background.
Playcropper shutdown is idempotent across GStreamer's stop and finalization, so
repeated preview replacement cannot synchronize a destroyed stream.
**Play at normal speed** is checked by default, preserving timestamp-paced playback.
Uncheck it to process the preview as fast as possible. It is grayed out while
playing or loading; pause or stop first, then press **Play preview** to apply the
choice. Both modes retain late video frames, and the setting does not change trial
trajectories or saved recordings. Camera Experiments has no audio playback branch.

An animated progress bar identifies pending work. Source and camera settings are
disabled during preparation and playback; pause the preview to edit them.
The dialog can resize and maximize, and the icon at the Program preview's top right expands or restores the preview
layout. A wider dialog shares its width between the preview and the controls by one rule from the moment it opens:
each keeps the share the dialog opens with, 1,024 px to 390 px, so the controls have 390 / 1,414 of the two panes and
never less than their 390 px; dragging the handle between them changes the shares. Restoring the preview from its
maximized layout returns the widths the panes had, with their shares: the same shares, unless the dialog was then
narrower than it opens and the controls at their minimum, after which a wider dialog gives the controls more. The same
shares are the rule for Stream Studio's dialog, which computes them from its width alone and so has no handle and none
of that history; the web repository's parity record says which of its revisions carries the rule and what the two
dialogs measure. `camera_experiment_dialog_test` holds the rule for a newly opened dialog and after the preview was
maximized and restored (`--wider-dialog` runs that check alone). **Stop** closes the preview and
restores the normal layout. Cancel stops pending work, and closing the dialog keeps the window responsive while the
renderer finishes using its native video window. Cancellation can take time while
a decoder operation finishes.

Changing recording, range, or media invalidates the prepared session. A range must
stay within one source, seek/reset epoch, and canvas/arena geometry. Preparation
reports missing or inconsistent artifacts instead of substituting default state.

## Older CSV recordings

The **Legacy recording** controls accept the historical arena as
`left, top, right, bottom` in recorded canvas pixels, and the original policy file
if its archived copy is unavailable. Reconstruction replays the recorded player
tracks and configuration events from the actual initialization boundary. Both
camera trajectories must match the recording within the stated tolerance.

SQLite recordings keep their historical arena and policy in the database. Their
Legacy controls are disabled and do not affect preparation. Switching back to a
legacy manifest restores the retained arena and policy drafts.

This mode is labeled trajectory-verified reconstruction. It cannot promise an
exact historical internal state from camera boxes alone, and refuses recordings
whose missing inputs or mismatched trajectory prevent verification. Do not supply
today's arena or policy unless it is also the one used for that recording.

The browser's **Legacy** tab imports the manifest and its `.csv`, `.jsonl`,
`.yaml`/`.yml`, and mask `.png` companions together. Select **Use an imported
legacy recording**, choose the files, then select the historical arena and an
optional imported policy. The service preserves their original filenames in an
immutable private bundle and stages the same files for native reconstruction;
the browser never sends server paths. Empty optional CSV/replay companions are
preserved. Imports use the existing private asset size/quota limits, and do not
start a replay until **Prepare historical start** or **Play preview** is clicked.

Browser **Screenshot** captures the dialog controls, timeline, and one frozen
displayed frame into a PNG. This explicit action performs one browser video
readback, bounded to 16 megapixels; ordinary preview still uses hardware WebRTC.
The browser requires `camera-view-catalog-v3`. Its constant-size catalog head
anchors immutable 64-view history pages through native file-identity receipts.
Each view has an immutable manifest of frame chunks, bounded to 4 MiB and 1,024
records. A dense frame's player list can span records and chunks; no points or
frames are dropped. The browser fetches only Recorded and the selected trajectory,
retains their exact values, and uses the native frame count for seeking while data
loads. Automatic Play binds its automatic Baseline View acknowledgment through a
native request fence, so another tab's newer command rejects the stale Play.
Preview and acknowledgment reads share response ordering, and cancellation or
source-confirmation revocation retires the deferred intent. Plot columns retain
Qt's integer bucketing, extrema, gaps and first available player sample. Adding
trials never rewrites earlier trajectories, and
there is no separate 128-trial cap or cumulative trajectory/catalog byte ceiling.
A failed publication removes its new files and retains the prior selectable
history. Saved YAML downloads use bounded reads of the exact native receipt's
pinned descriptor, including trials larger than 32 MiB.

Both interfaces still share native replay bounds: 120 seconds, 18,000 samples,
1,000,000 tracks and 128 MiB of drawing storage per overlay builder. CPU validation
of a synthetic native-admitted 18,000-sample/989,792-track passage published both
36,982,032-byte trajectories in 18 chunks each and streamed its 109,843,925-byte
trial. This establishes dense transport coverage, not full-game replay support
or new GPU/browser workflow qualification.

Camera preview loads `libnvdsgst_videoprep.so` from its executable's Bazel
runfiles or installed bundle before accepting cached GStreamer factories. The
preview library carries that data dependency into `hstream-web-job`; a copied
executable must retain its adjacent runfiles. Loader checks compare both
`videoprep` and `playcropper` factory provenance with the selected plugin.

When an archive has a lower frame rate than the recording, Repeat and end pause
use the actual last decoded image after its presentation receipt. They do not
invent a receipt for a telemetry-only sample. An explicit seek still requires
its selected timestamp and reports an error within the existing seek deadline
when no matching image is available. GPU comparison of this boundary handling
remains required; matching control data alone does not qualify it.

## Implementation and validation

`src/libs/playtracker_replay` provides CPU preparation and trial computation using
the same native tracker and runtime tuning code as production. The native snapshot
schema is versioned and bounded. Compatibility is checked before restoring a fresh
tracker; deterministic continuation is tested on the same build/platform.

The Qt preview reuses GPU decoding, the production playcropper, and the existing
GPU renderer. It renders 1280x720 from the replayed camera's own follower
box, so its reduction tracks the recorded zoom: a box taller than about
1260 px crosses the cropper's 1.75x threshold and is area averaged, with 2
taps to 1440 px, 3 to 2160 px and 4 above that. Crossing the threshold
mid-playback steps the filter width within one frame, so a zoom sweeping
through it shows a sharpness change the Program encode of the same
trajectory does not. The coordinate
transform is the same as Program's; the filtering need not be, because
Program renders a far larger output from the same box and so usually stays
on the single bilinear tap. Original-camera replay also reuses production chapter selection,
exact source pairing and GPU stitching. Raw seeks and loops rebuild this small
source graph on a worker; chapter positioning seeks to a nearby keyframe and trims
to the selected time. Maps are validated again against the prepared revision at
load, so changes require preparation again. Archive loops reuse their decoder
graph. Video stays GPU-resident during playback; an explicit screenshot performs one bounded readback of the displayed
preview. Qt preview requires the existing x86_64/X11 GPU environment. Native replay,
capture, and backend tests also run on ARM64/Jetson. Experiment preparation opts
into bounded, immutable drawing snapshots through the shared native drawing
routine. Ordinary playback seek preparation leaves this work disabled. Archived
mask PNGs use the existing bounded decoder once during background preparation;
this is static recording data, not video readback.

The GPU preview accepts source frame rates above 120 fps, as the browser replay
does. This is input compatibility, not a guarantee of display throughput;
normal-speed playback follows source timestamps and paused seeks show one frame.

Relevant test targets:

```sh
bazelisk test --config=opt --cpu=k8 \
  //src/libs/playtracker_replay:playtracker_replay_test \
  //src/gst-plugins/gst-videoprep/playtracker:playtracker_telemetry_csv_test \
  //src/gst-plugins/gst-videoprep/playcropper:playcropper_player_overlay_test \
  //src/apps/hstream-ui:telemetry_csv_publisher_test \
  //src/apps/hstream-ui:camera_experiment_dialog_test
```

The source-confirmation regression check accepts a completed recording and runs
without video playback or an X11 display:

```sh
QT_QPA_PLATFORM=offscreen bazel-bin/src/apps/hstream-ui/camera_experiment_dialog_test \
  --confirmation /path/my-game_telemetry-1.db
```

The opt-in `--save-trial MANIFEST ARTIFACT_DIR DURATION ARENA CONFIG` case
prepares a real recording without video and checks file-chooser cancellation,
active Save cancellation, complete YAML export and Close during Save. Use a
dense range to exercise the serializer; the test requires the UI heartbeat to
stay below one second. For database recordings, pass empty `ARENA` and `CONFIG`
arguments. It does not qualify GPU presentation or browser cancellation.

`web_camera_metadata_test` drives the actual native adapter with GPU visibility
disabled. It covers frozen-view and token-rebinding rejection, Save/Cancel in one
stdin read, queued ordinary commands, cancellation during dense serialization,
another Save of the retained trial, committed receipt recovery, the token bound
and command-owner disconnect while saving. Its dense input has 18,000 samples at
150 fps with twelve observations per sample and stays within current drawing
bounds. The replay test utility creates that continuous fixture with
`--make-fixture DIRECTORY 3840 2160 150 18000`; omitting the final count retains
the existing short fixture with its tuning and seek/reset events. These CPU
checks do not qualify GPU presentation or authenticated browser workflows.

The dialog test also has an opt-in real GPU exercise. Supply a completed recording,
the corresponding game directory or panorama, output directory, recording offset, duration, and the
first selected video's timestamp:

```sh
QT_QPA_PLATFORM=xcb bazel-bin/src/apps/hstream-ui/camera_experiment_dialog_test \
  --e2e /path/hstream_telemetry.json /path/panorama.mp4 /tmp/experiment-ui \
  10 20 609.892
```

The example timestamp is recording-specific; determine the correct mapping for
your own media. See [telemetry format](playtracker-telemetry-csv.md) and the
[accepted design](camera-experiments-design.md) for persistence and replay details.

The repeat check requires several increasing native presented-frame labels near
the end, an end-to-start transition, and several increasing wrapped frames.
It then pauses, captures the held frame, disables repeat and verifies the exact
final frame. A Play action that immediately restarts at zero cannot satisfy this
check. This samples actual presentation; it does not assert that every source
frame was displayed or establish the separate browser workflow result.

## Source throughput comparison

The manual `//src/apps/hstream-ui:camera_experiment_source_benchmark` target compares
GPU decode/stitch with a bounded FFV1 CPU cache. Run it separately from preview:

```sh
camera_experiment_source_benchmark GAME WIDTH HEIGHT START_SECONDS FRAMES /tmp/clip.mkv direct
camera_experiment_source_benchmark GAME WIDTH HEIGHT START_SECONDS FRAMES /tmp/clip.mkv cache
camera_experiment_source_benchmark GAME WIDTH HEIGHT START_SECONDS FRAMES /tmp/clip.mkv decode
```

The cache comparison deliberately downloads full stitched frames to CPU I420 for
FFV1 encoding; decoding uploads them back to the GPU. This is an explicit bounded
benchmark, not a preview path. The frame count must be positive. Throughput excludes
crop/render; total time includes graph startup and shutdown.

On the local RTX 5090, two moving 7680×4320 HEVC Main10 camera sources produced a
6626×2467 canvas at about 188 fps over 120 output frames. Seeking to ten minutes and
processing those frames took 2.48 seconds overall. A 120-frame FFV1 cache encoded
at about 36 fps with automatic threading (5.85 seconds overall), and software
playback including GPU upload measured about 53 fps on the same passage. These
short measurements favor direct replay on this machine; they do not establish
throughput for other codecs, canvas sizes, hardware, or simultaneous live pipelines.
