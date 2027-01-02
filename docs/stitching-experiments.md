# Stitching Experiments

The desktop UI's **Stitching experiments…** tool compares multiple stitching calibrations against the same game and
the same moving playback passage. It runs only while the main pipeline is stopped.

For a fresh recording, including one whose `_hockeymon` directory was removed,
open **Stitching experiments…** directly. The desktop checks for two camera
sources and initializes `_hockeymon/config.yaml` from the displayed settings.
The application log records that first save. A prior **Save Preset** click is
unnecessary. Once a preset exists, pending main-window edits still need an
explicit save before opening experiments, so opening the tool cannot silently
replace saved settings or invalidate a previous calibration.

A fresh recording is one whose operator has saved no preset. Adding
recordings in Video Sets is no save: an import under Left, Center or Right
writes the role into `_hockeymon/config.yaml`, both sides together write
their playlists, and an import that had to copy a file writes down what it
copied. A game whose settings file holds only that is still at its first
use, and the first save keeps what the imports wrote. A file that holds
anything else is a preset, also one that cannot be read. The two source
cameras a first use needs are the ones found in the game's folder or the
recordings given to Left and Right, which an import keeps in the game's
private folder.

In the browser the dialog works on the recording, as this one works on the
open game, and offers no source to choose
(https://github.com/cjolivier01/HockeyMONWeb/pull/381). Where the recording's
selected calibration is complete and no saved change of a calibration input
waits for a Play, candidates are made from that calibration and take its
retained inputs: its cameras, its saved leveling and its saved frames. In every
other case they are made from the selected uploads and the main form, without
requiring a previous calibration. Opening the dialog on a recording nobody
saved stores the
displayed controls as its first preset there too, and says so; once a preset
exists the dialog stays closed over unsaved controls until **Save Preset**.
Each admitted candidate freezes its inputs; later main-window or Defaults
edits cannot alter it.

**Map renderer** (`stitching.canvas_renderer`, on the main Stitched tab's
Alignment controls) is not an experiment setting: the dialog neither shows nor
freezes it. A candidate's private game copies the game's saved configuration, so
a candidate solve renders with the game's saved renderer, or with the user's and
the baseline's when the game names none. In the desktop that is the renderer the
main window shows, because the dialog opens on saved settings: while Save Preset
has changes it can save, **Stitching experiments…** asks for them to be saved
first; for a recording without saved settings it saves the displayed ones; and
the dialog is window-modal, so the main window cannot be edited under it. Only
where Save Preset cannot save, as for a game another operation owns, does the
dialog open over unsaved changes, and a choice that was changed and never saved
then reaches no candidate. A browser candidate takes the renderer that Add
froze for it: the saved preset's where the dialog works on the recording's
selected calibration, which the service writes over the candidate's private
copy of that calibration's configuration, whatever renderer the calibration's
own launch recorded, and the main form's choice where the candidate is made
from the current recordings. A preset changed after Add reaches no candidate
that was added before. **Use selected in main Program** republishes
the candidate's maps as they are, without rendering, and leaves the game's own
renderer setting alone. See `docs/dynamic-one-pass-stitching.md`.

In the workflow graph, running nodes show a spinning green fan, completed/reused
nodes a green checkmark, and failed/recovery nodes a bold red X. Cards retain
neutral backgrounds with blue, light green or red state borders. Selection keeps
its existing outline, and status text remains visible. Hidden workflow tabs pause
the fan animation.

A stage that has succeeded, failed or reported itself unavailable adds how long
it ran, as in `succeeded · 3m 08s`. A time
prints in tenths of a second (`7.2 s`), then in minutes and seconds, then in
hours and minutes (`1h 02m`), each rounded to its own unit: 59.96 seconds reads
`1m 00s`. It is the time the stage's worker ran on its computer and leaves out
the wait for Slurm to start it; [distributed workflows](distributed-workflows.md)
says exactly what is counted and which stages show one. The time stays on the
state's line where the card has room, so there a stage that finishes does not
move the graph, and it takes a line of its own on a narrow card. Hovering the
card repeats it with that explanation.

The right side has **Stitched preview** and **Workflow** tabs. Preview holds the
video, passage and blend settings, Play and Stop. Workflow holds execution
profiles, parallelism, the dependency graph, attempt details and runner output.
The candidate matrix and queue remain visible beside either tab. Starting a
batch selects Workflow; selecting a ready candidate selects Stitched preview,
including clicking a row that is already selected. Reopening an active workflow
initially selects Workflow. Polling preserves subsequent tab choices.

Switching tabs preserves playback, inputs and stage/attempt selection. It
restores an expanded preview or workflow to the tab layout without stopping
work. A local sequential batch reports progress and output in Workflow too.

Closing the dialog while a workflow is active offers **Cancel workflow and
close** or **Keep workflow running**. The latter leaves the dialog open.
Cancellation keeps the Workflow tab visible until jobs stop and cleanup releases
their resources, then closes without applying or deleting completed results.
If cancellation fails or cleanup remains uncertain, the dialog stays open;
the error and logs remain available, and Close can retry a failed cancellation.

### What Save Preset stores

For a desktop game, **Save Preset** writes `_hockeymon/config.yaml`: the displayed
processing choices, recording-specific camera metadata and calibration
bookkeeping, plus a standalone export recipe under `hstream_ui.job`. It does
not run calibration. The `arguments` list is read by `hstream-job` when exporting
a script; its `--options` are generated from the controls, rather than being an
independent set of UI defaults.

Shipped defaults belong in `configs/baseline.yaml`. Effective game settings also
inherit the user Defaults overlay, so a value equal to the shipped baseline may
still be a necessary game override when user Defaults differ. Recorded camera
optics, paired calibration frame counts and frozen experiment/run inputs retain
their values even when those values happen to match today's defaults.

Desktop game saving currently retains additional resolved stitching values and
CLI options. Not every duplicate is required for provenance. It is not yet a
pure difference file; removing equal values indiscriminately would change the
export recipe and calibration identities. The Defaults editor and browser
project presets already store differences from their inherited settings;
browser run configs are separate resolved snapshots. A future desktop save
format can separate reusable overrides from calibration state and generate
export arguments at export time, while preserving existing recipes and runs.

Desktop action icons use consistent colors: green for apply/play/add, red for stop/cancel/delete, blue for
navigation and inspection, and distinct colors for camera/stitching tools. Disabled icons retain their hue at
reduced opacity. Standard dialog icons, native navigation/spin arrows, and table/tree indicators follow the same policy.

## Candidate matrix

The batch actions sit below the scrollable matrix, above the candidate queue.
Add, remove, discard, start and cancel stay visible while scrolling the options.

Enter comma-separated values for:

- control-point limits per synchronized frame pair (10–5000);
- calibration frame counts (1–16); and
- first calibration-frame timestamps (`HH:MM:SS` or `HH:MM:SS.mmm`).

**Add options to batch** adds the Cartesian product to a visible queue without starting calibration. Change the
fields and add more combinations, or remove individual queued rows, until the batch is ready. Identical additions
in one dialog are ignored while the main configuration is unchanged; reopening allows another solve. A batch can
contain at most 64 queued candidates. By default every candidate reuses the game's saved
rink-leveling rotation. Clear that option to add pitch/roll variants as comma-separated `pitch/roll` pairs, for
example `0/0,-1.5/0.5`. Explicit variants preserve the game's saved yaw.

**Control-point matcher** offers the same finder/matcher choices as Stitched Controls: **SuperPoint + LightGlue**,
**DeDoDe + LightGlue**, **LoFTR (EfficientLoFTR outdoor)**, and **AKAZE + M-LDB + Hamming**.
Select a matcher and add options, then change it and add more to compare otherwise identical solves.
Each candidate retains its matcher in the **Matcher** column, across reopening and promotion to the game.

**Feature image size** offers the same SuperPoint choices as the main controls: **Native (full size)**,
**1K (1024 px long edge)**, and **2K (2048 × 1152)**. It starts from the saved effective game setting.
Change the size and add options again to compare otherwise identical solves; the **Image size** column records
each candidate's choice, which survives reopening and promotion. Fixed-size matchers display their processing
size with this control disabled. Native preserves source detail at higher memory/computation cost; it is not
guaranteed to produce more useful matches. This setting is independent of inspector zoom and panorama output size.

Adding options prepares each private game directory on a worker and saves the queued configuration in the
persistent experiment cache. Camera chapters and matching
camera-calibration sidecars are input symlinks to the selected game, while generated stitching artifacts and
configuration stay isolated. The dialog remains responsive during preparation; queued rows survive closing it.
Resolved camera playlists retain the workspace-local symlink names when orientation is saved, so a player scan's
frozen chapter paths remain reusable by sibling candidates and after promotion.
In-game media and calibration-file aliases also retain their local names when copied into a workspace, including
the `left_calibration.json` name AKAZE reads for lens calibration. That one file carries both cameras as
`left_uniforms` and `right_uniforms`; a `right_calibration.json` is copied if present but is never read.

A candidate's recordings have to be the selected game's. A recording inside the game folder is, under any name
that resolves to it. So is a recording the main window imported: Video Sets leaves the file where it is and puts
a link to it in the game, under the private `_hockeymon/hstream-ui/left/`, `center/` or `right/` for an explicit
role, and in a `camN` folder, registered in the game's inventory as an input reference of `hstream-ui`, for Auto.
Those two links are taken by their place and, for Auto, by that registration: the folders above the link must be
real folders of the game, the link must end at a video file, and the candidate links to that file itself. Any
other link that leads out of the game is refused with `Experiment input video must be inside the selected game`
and the name: a link elsewhere in private state, one in a `camN` folder that no import registered, one in either
place that another producer registered as its input, and a recording reached through a linked role or `camN`
folder that a configuration names. A calibration sidecar linked out of the game is refused the same way, as a
`calibration asset`. Two cases answer otherwise: an import that ends at something other than a video `resolves
to an unsupported file`, and an import under an explicit role whose recording is gone `is missing`. Under Auto a
link whose recording is gone is no camera video to discovery and is passed over. A `camN` folder that is itself
a link is no camera folder to Auto discovery, as before: nothing in it is searched. In both cases the game is
refused, for want of `at least two camera videos`, only when fewer than two remain. An inventory that cannot be
read refuses the game in the reader's own words, `Invalid game manifest` for a malformed one and for a document
without `schema_version` or `layout`, and `Unsupported game manifest` for an empty file or another schema; it is
never taken for one that lists nothing. A candidate's
own links to its source's recordings are registered by the experiment and are not imports either, so a candidate
is still no source for `CreateStitchingExperimentWorkspace`; copies of a candidate go through the workspace
clone, as before.
`stitching_experiment_backend_test` holds each of those cases with the words of its refusal (of the inventories
that cannot be read, the malformed one; of the linked `camN` folders and of the Auto link whose recording is
gone, the game left with one camera video), and
`stitching_experiment_dialog_test`
(`HSTREAM_TEST_IMPORTED_RECORDINGS_ONLY=1` for that part alone) adds a candidate of imported recordings through
the dialog. With `HSTREAM_TEST_SCREENSHOT_DIR` naming an existing private directory it keeps the dialog as Add
left it in `stitch-imported-recordings.png`.
**Start batch** locks the queue and runs its candidates serially through
`hstream-cli --stitching-calibration-only` with a fake sink, so the batch can be left unattended. This graph omits
Program crop, inference, rink masking, and play tracking. Completed candidates remain available for comparison after
the batch finishes or is cancelled.

**Prefer player-rich frames** is enabled by default and adds an automatic candidate alongside its ordinary baseline
for multi-frame calibrations. Uncheck it to queue only ordinary candidates when no saved frame selection applies. The search starts
at the first calibration frame and defaults to 60 seconds, bounded to 300 seconds. It samples every 500 ms through
the existing detector and Program ice-mask pruning; people surviving that filter include players and referees.
Tracking is not required. The baseline prepares its rink mask before scanning, while the scan requires that exact
existing mask and adds no video readbacks. Selected synchronized pairs are replayed exactly for a separate calibration.
The scan serializes its per-frame mask-authority check with game metadata access,
including cancellation polling. Temporary lock contention waits for that access
to finish; a changed owner or output authorization still fails validation before
the sampled frame is scored.
The first pair remains the anchor, and a one-frame candidate needs no scan. Once a selection is frozen,
changing the control-point limit, matcher, image size, rotation or either advanced geometric filter queues a
new solve using those pairs. For example, two four-frame AKAZE candidates can use the same images with
different CP limits or with Epipolar RANSAC enabled for only one of them. A later batch can reuse the frames
from a completed distributed result, including a sibling that used the original scan.
Add and Start batch refresh the game's saved queue, so a second open dialog can pick up new candidates and
completed frame selections without reopening. Repeating the same options in one dialog skips that combination.
Each frame count has its own selection and first search duration. A different count reuses its own saved
selection if available. An incompatible reference time for an established count is an error.
Baselines count toward the 64-row limit; removing one removes its dependent automatic rows.

An empty passage or insufficient separated people leaves the automatic row unavailable with a reason. Source,
model, inference, or mask failures are errors. The ordinary baseline remains available. Automatic frame selection
does not guarantee improved alignment or that the feature matcher uses player points; compare the moving results.
If preparing a shared selection fails, dependent rows include the selection owner's error in their status and tooltip.

The **Frame selection** column records each row's actual policy: ordinary capture, the ordinary baseline used
for a search, anchor-only capture, or pending/saved player-rich selection. It follows the row's retained inputs
and dependencies, independently of the checkbox's current state.

Candidate solves preserve existing camera synchronization while regenerating control points, maps, panorama, and
rink masks. Missing offsets are still resolved by the runner; independently changed offsets remain a selection error.
A new player scan reuses a baseline only when its reference time and saved source-game configuration revision
match the request. Retrying after a cancelled or unsuccessful scan with changed settings creates a fresh baseline.
Queued rows retain their source revision across reopening; adding variants to an unfrozen queue with changed or
unknown source settings requires running or removing that saved queue first. Already frozen frames retain their
existing reuse rules.

**Remove selected** deletes stopped queued, failed, recovered, or completed experiments and their dependent rows,
including private images, configurations, logs, and any frozen selection owned by a removed experiment. Removing
completed results asks for confirmation and states how many dependent experiments will also be deleted. Cancel
preserves all results and saved selections. The button is disabled during a batch, preview, or shutdown; unconfirmed
process ownership also blocks deletion. Main calibration and unrelated experiments are preserved.
If another dialog completes a row that still appears queued here, removal refreshes the saved results and requires
confirmation before deleting them.
**Discard experiments and cache…** clears the entire history after runners stop.
Older batches with a resynchronized baseline must be discarded and recreated, including that baseline.

Adding, running, cancelling, previewing, or discarding a batch never modifies the selected game's stitching config or
artifacts. Closing retains the complete experiment history, configurations, extracted frames and logs under the game’s
`_hockeymon/stitching-experiments/` directory. Reopening restores it. **Discard experiments** explicitly removes this owned
history after confirming its runners have stopped; the directory can also be removed manually while all experiment
dialogs and runners are closed. There is no automatic eviction. Promoted inputs live separately in the main game and survive
experiment-cache removal.

The history does not yet follow its game. Rows name the game directory in workflow paths, media links, frame
selections and match bundles, so after the game directory is renamed, moved or copied the dialog keeps the saved
history untouched as `_hockeymon/.stitching-experiments-unusable-<UTC>`, starts an empty one and says why. The same
happens when the saved catalog no longer validates. Every kept history is listed beside the cache location on each
open. Nothing deletes one automatically, **Discard experiments** included; remove that folder by hand once nothing is
still running from it. None of this happens while another operation owns the game.

A saved frame selection also names its recordings by the path they had when it was made, so after a rename a
candidate with that same frame count cannot reuse it. Remove the rows that failed or were skipped in that Add, then
use a different frame count, which does not use that selection.

The only operation that changes
the main game's stitching state is the explicit **Use selected in main Program** action described below. If a stopped
runner's isolated process session cannot be confirmed dead, the tool reports and retains its temporary workspace path
instead of risking deletion while a descendant still uses it; that retained directory can be removed after the
process exits. Preview cleanup retains the successful calibration and keeps Play, editing and promotion disabled
until the preview session is confirmed stopped. The open dialog continues checking delayed cleanup and restores
those actions automatically. Closing retains the process identity for reconciliation on reopen. Older preview
failures are recovered only when the owner has stopped and the saved complete configuration still matches the
committed calibration generation; unsuccessful or replaced calibrations remain unavailable.

## Comparing candidates

Select a ready row and choose **Play selected** (or double-click it). The existing GPU-native stitched preview replays
the configured passage start and duration; Loop restarts that exact passage. The candidate matrix and results sit
beside the preview, with passage start and duration on separate labeled rows below it.

When **Passage start** is zero, opening the dialog, finishing an edit to **First calibration frames**, or
choosing **Play selected** fills it from the first time in the list. A zero first entry uses the main Playback
start, including milliseconds.
An end-relative first entry leaves the passage at zero because preview playback takes an absolute time.

**Seam blend** and **Seam feather width** affect preview rendering without recalibrating a
candidate. They start from the effective baseline, user, and game configuration,
including native stitcher overrides. Unsupported modes remain visible until a supported
mode is selected. **Use selected in main Program** saves an edited blend choice with
the promoted calibration and clears conflicting game-level native blend aliases;
an untouched choice preserves the game's existing settings.

Drag a window edge or the bottom-right resize grip to resize the dialog, or use its title-bar maximize button.
Both this dialog and the calibration-frame inspector also have an explicit **Maximize window / Restore window**
icon at the top right. The inspector resizes independently of the experiment window. Each camera image and match
image has independent **Zoom in**, **Zoom out**, **Actual size (1:1)**, and **Fit image** controls. The mouse wheel
zooms at the pointer; dragging pans; double-clicking fits. Manual zoom survives window resizing, while Fit follows
the available space. Actual size refers to saved thumbnail pixels, not the full-resolution matcher input.
These owned dialogs use an ordinary native window type while retaining Qt ownership and modality. This allows
GNOME/Mutter to honor title-bar maximize/restore; its dialog window type can otherwise report a maximized Qt state
without changing the actual geometry.
The maximize icon at the preview's top right (or double-clicking the video) hides
the candidate panel and log to give the moving canvas more space while keeping playback controls available.
The restore icon, another double-click, **Escape**, or **Stop** returns to the previous split without replacing its
native GPU window. The first three keep playback running; **Stop** ends it. Switching candidates starts the same passage against that candidate's maps and
seam. Video surfaces remain GPU-resident.
The preview is renderer-compatible before its first native show, so the first Play does not switch Qt painting modes
while the GPU renderer initializes. While idle, the native surface is black, including newly exposed areas after
resizing. Playback gives the same native window to the GPU renderer; Qt resumes painting after the renderer process
exits and its shutdown cleanup finishes. If helper shutdown cannot be confirmed, the existing cleanup path quarantines the candidate workspace.
Candidate passages play at normal speed. In the main window, Stitching Calibration follows **Play at normal speed**.
Leave it unchecked before pressing Play to measure stitched playback throughput after calibration completes.

**Inspect selected frames** opens the highlighted row’s actual inputs. Ordinary baselines show their captured
camera images and source times, including partial captures when solving fails; they do not borrow a Players row’s
images or display invented people scores. A Players row’s ordered frame list includes the
anchor, exact physical source files and nanosecond timestamps, decoded sequences, eligible-person counts, apparent
far/middle/near counts, and selection quality. It also checks whether the source files still match their recorded
identities. The colored 16×9 grid shows scoring coverage in the **baseline stitched canvas**; it does not overlay
stitched detections onto raw-camera images or imply metric depth.

Reopening the dialog offers the current main calibration and retained experiment rows for inspection. A new
same-count Players variant uses the saved PNGs without another search or selected-frame extraction. Other cached
counts remain available when requested again. Source/reference conflicts and corrupt or deleted required inputs
fail explicitly. Older plans created before input persistence may replay their exact selected timestamps once to
materialize the missing PNG bundle; opening the inspector never does that work.
**View runner log** shows the highlighted row's retained output, including after reopening. The viewer reads at
most the last 1 MiB; the complete log stays with that candidate on disk. Both the live log and retained-output
viewer render terminal colors through the shared `AnsiLogFormat` helper; saved logs keep their original escapes.

A running batch does not lock the candidate list. You can keep moving through the rows, inspect the frames of
candidates that already finished, read their runner logs and see their saved stills while another candidate
calibrates, and the batch never moves your selection — the running row is the one reading `Calibrating…` or
`Scanning players…`. Add options to batch, Start batch, Remove selected, Discard experiments, Play selected and
Use selected in main Program stay disabled, and so does **Edit matches…** inside the desktop inspector.
**View runner log** sits on the Workflow tab, which is also where a running batch opens; selecting a finished
candidate switches to Stitched preview to show its still, so getting back to the log means clicking Workflow
again.

**Inspect calibration frames** reads the candidate's own game directory under that game's config transaction lock,
and that lock waits. So inspection is unavailable for any workspace this dialog may still be writing: the running
candidate, rows still queued, the baseline or selection owner that a queued or running candidate scans and copies
frames in, anything covered by a preparation or publication worker, and every row while a candidate is playing,
because the inspector can start match editing. The main calibration is fenced for the length of a batch too: its
workspace is the selected game, which another `hstream` process can hold. The button says so when the selected row
is one of them. Player-rich selection is on by default, and above one frame per calibration it builds a matrix as
baseline, then selection owner, then variants that name both — so those first two rows stay fenced from the start
of a batch until its last variant retires, while the variants open up as they finish. The saved still reads the same directory, but it takes
only nonblocking locks, never waits on one, and decodes off the UI thread. It follows the same fence anyway, so a
half-written candidate is not shown.

If Hugin rejects an automatic calibration because its control-point RMS is too large, the error suggests enabling
any disabled **Epipolar RANSAC** or **Homography consistency check** controls under **Advanced geometric filtering**.
Add a new candidate with those settings and start the batch. The suggestion does not change settings or promise
a successful solve; it is omitted when both filters are already enabled or the matches were manually edited.
The shared native error reaches desktop and browser experiment status and runner logs.

Each pair has left/right thumbnails from the exact images extracted for matching. They become available when that
pair is extracted and remain inspectable if solving subsequently fails. Thumbnail creation reuses the CPU images
already required by calibration, without another video-surface readback or a separate approximate seek. Each is at
most 1024 pixels on its longest edge. New selected sets retain all full-resolution PNGs and inspection JPEGs under
`player-frame-inputs/<selection fingerprint>/`; the complete set is copied into the main game during promotion.
Ordinary rows retain a bounded source manifest and JPEGs under `calibration-frame-inspection/<invalidation id>/`. Missing thumbnails are shown explicitly rather than replaced with nearby frames.

In **Inspect selected frames**, enable **Show matches** to see the two camera stills with green lines connecting
matched control points. **Points only** hides the lines while retaining the matched endpoints. These are the
matcher-selected correspondences for that individual pair, after its confidence/filtering and control-point cap,
before multi-frame pooling and geometric validation; they are not all raw SuperPoint detections or the final
solver's inliers. Changing the selected pair updates the view, and turning off Show matches restores the original
camera thumbnails. The coverage grid keeps its separate meaning.

The control-point maximum limits retained matches per synchronized frame pair rather than the detector's raw
keypoint count. Selected matches add across pairs without another global cap: 100 CP with 2 frames supplies
up to 200 matches to geometric validation. Pairs with fewer usable matches contribute only what they have;
if the pooled solve is rejected, individual-pair fallback attempts retain the per-pair cap.
Hugin solutions must also retain a finite rectilinear camera FOV within a factor of four of
the configured camera FOV. A collapsed lens can pass the optimizer's RMS check while
producing unusable maps; rejecting it before accepting alignment allows the same per-pair
fallback. Failures after accepted alignment still stop the candidate without retrying
canvas generation or publication. The failed row retains the specific calibration error
instead of replacing it with the runner's final `INTERNAL: App run failed` summary.
Players rows blocked by a failed baseline include that baseline's number and failure reason in their status and tooltip.
Existing saved calibrations keep their original matches; rerun calibration to apply this selection policy.
Capped selection balances occupied height bands before horizontal
cells to preserve available near-side points when the back wall is more textured.
It cannot add lower-image matches that the detector did not find, and a maximum
above the accepted count retains all of them. See [native feature matchers](native-feature-matchers.md)
for the detector limits, selection algorithm, and comparison with HockeyMON.

SuperPoint detects distinctive local features; LightGlue scores confidence in the correspondence. Neither score
identifies people. Within a spatial cell, a higher-confidence background match can displace a player match.
Player-rich frame selection does not alter that ranking. Matching the same body feature in synchronized views can
help inspect player alignment, but motion alone does not make it a stronger calibration constraint: timing error,
occlusion and depth-dependent parallax can make moving people inconsistent with a single panorama alignment.

Calibration saves `points_N.jpg` and `matches_N.jpg` beside the generation's ordinary inspection files, including
for Players rows. Each combined image is at most 2048 × 1024 pixels and uses the CPU stills and matching results
already available during calibration. Calibrated AKAZE coordinates are projected back through the lens model so
the overlays align with the raw cameras. No extra inference, video decode or video-surface readback is needed.
Unlike the reusable selected input bundle, these pictures belong to a specific solve. Retries clear previous
match pictures before matching, and promotion copies them to the main game. Existing experiments and pairs that
failed matching may lack these pictures; the inspector reports that explicitly and never regenerates them.

## Editing matches

Open **Inspect selected frames** and choose **Edit matches…**. The editor opens at about 90% of the available
display, with its own native maximize/restore controls and two large camera views. It loads the clean retained
full-resolution PNGs, including 16-bit inputs, rather than enlarging the match-preview JPEGs. Only the current
pair is decoded, with file-size, dimension and decoder-allocation limits; an unavailable image is an error.
This is offline still-image editing and adds no video-surface readback.

Choose a **Frame pair**, then select a marker in either camera or use the match selector. Both endpoints of the
selected correspondence are highlighted. Drag either endpoint or edit its X/Y fields in original camera-pixel
coordinates; selecting a point does not round its saved floating-point coordinates. Each camera has independent
zoom, pan, **1:1**, **Fit**, and **Find selected** controls. Drag empty space to pan and use the wheel to zoom at the
pointer. **Add match** takes one click in each camera; Escape cancels an unfinished addition. **Delete** removes the
selected correspondence. **Undo/Redo** covers coordinate edits, additions and deletions across pairs, and
**Reset all to automatic** restores the original automatic set for every pair as one undoable operation.

Numeric entry rounds to nine decimal places before conversion to the native
float32 endpoint. The browser uses the same order and displays nine decimal
places. Canvas movement still converts directly to float32; opening, selecting
or displaying an existing point does not rewrite it. Reviewed-workflow tests
preserve the original input bytes and report the exact normalized expected
coordinates separately in `review-expected.yaml` (Qt) or `review-expected.json`
(browser). Saved and reopened endpoints must match those expectations exactly.

**Save & recalibrate** publishes the edit into a new **Manual** candidate and immediately calibrates only that row.
The editor stays open until the candidate is saved. A failed save preserves the points and undo history for retry.
The original candidate remains available, and unrelated queued rows stay queued. The Manual row shows **Edited**
in the control-point column. Compare its moving preview before choosing **Use selected in main Program**.
Cancelling the editor leaves the inspected result unchanged. If its generation or snapshot changed while the
editor was open, saving fails and requires reopening the current matches.

Older results with only preview JPEGs offer **Prepare editable copy…**. This creates and calibrates a private
candidate to retain its original-resolution inputs and numeric matches, then opens the editor. It requires usable
source inputs and preserves the historical result. Merely opening the inspector never starts this preparation.

`src/libs/stitching/CalibrationMatches.*` stores immutable clean PNG bundles under
`calibration-matches/inputs/<input fingerprint>/` and numeric documents under
`calibration-matches/sets/<match fingerprint>.yaml`. Documents retain ordered source identities/times, image
sizes and hashes, matcher/lens metadata, the selected-frame fingerprint, and floating-point endpoints. Manual
documents reference their automatic original and share its input bundle. Experiment persistence and promotion
copy the referenced bundles and automatic original, so promoted matches survive deletion of experiment history.
`hstream_ui.stitching_calibration.match_snapshot` identifies the inspectable automatic or manual set;
`stitching.manual_control_points` activates an authoritative manual set for solving.

A manual solve consumes its retained original images and all edited correspondences across pairs. It bypasses
feature-matcher construction and model lookup, and does not apply the automatic per-pair cap again. It also cannot
silently fall back to a smaller subset of pairs. The existing minimum-count, geometric-consensus, coverage and
canvas checks remain authoritative: adding points does not guarantee a valid or better alignment. Calibrated
AKAZE endpoints are stored in raw camera coordinates and converted through the matching immutable lens calibration
for solving. Changed source bindings, synchronization, anchor, frame count, selected plan, matcher or lens
calibration are rejected rather than causing an automatic rematch. The manual fingerprint participates in worker
generation claims, canvas provenance and saved-alignment reframe binding.

In the main UI, changing Reference frame, Frames, the control-point budget, matcher, feature image size, or camera
configuration/FOV clears the active manual reference and inspection snapshot. Replacing camera inputs also clears
those references. View edits such as projection, crop/framing and leveling preserve them; supported NONA view
changes retain the saved alignment through the existing reframe path. Clearing a reference does not delete its
immutable match documents or input images. Retained player-frame selection has its own lifetime and continues to
follow the selection rules below.

## Selecting the Program calibration

**Use selected in main Program** validates and transactionally republishes the candidate's existing Hugin project,
mapping TIFFs, seam, panorama, source stills, and canvas provenance under a fresh destination generation identity. It
then merges the candidate's stitching-owned settings into the selected game's `_hockeymon/config.yaml` and invalidates dependent
rink-mask/output state. Artifact and config publication share their locks and a durable recovery boundary: an
interruption before the selected config is durable restores the prior artifact generation, while an interruption after
it is durable retains the matching promoted generation.

The main window stops its scoreboard frame check before the dialog reads the game settings. While Stitching
Experiments is open, the main window defers further checks and leaves the still preview to the dialog. Claiming
the game changes the watched directory, so without that pause each click can start a check that locks the main
calibration just before the selection needs it. The window checks the current calibration when the dialog closes.

The desktop and Stream Studio retry a busy main-game lock for one polling interval
(`workflow.poll_interval_ms` in the bundled baseline). This lets a background check finish after the click.
The worker releases the candidate between attempts and checks it again before copying anything.
A busy candidate, a pending candidate transaction or a main game that stays locked still blocks selection.
Once copying starts, the worker never repeats publication automatically.

Validation and durable publication run on a worker so the desktop remains responsive; conflicting experiment actions
and dialog closure wait for that transaction to finish. Successful selection closes the dialog automatically and
returns to the main Program without opening a setup dialog. The next Play reviews optional rink leveling and then
crop framing, according to the automatic-dialog checkboxes. Experiment previews do not count as crop approval.
The shared startup planner keeps the selected camera alignment; accepting unchanged framing preserves the exact
maps and seam. Canceling review leaves the selected artifacts and pending review intact for the next Play.
When review changes framing, publication validates the original owner and backend claim, then commits the
accepted rotation/crop and matching claim with the maps. Rink-inherited rotation remains inherited in the
game settings while the claim records its resolved angles. A conflicting claim still aborts publication.
Direct saved-view callers can reserve the original tuple during that transaction if no claim exists yet.
Failed publication leaves the dialog open with the error.
Closing with unapplied results, including through the window close button or Escape, offers **Use selected**,
**Keep results and close**, and **Cancel**. Cancel is the default; keeping results preserves them for the next visit.
The separate **Discard experiments and cache…** action explicitly deletes the retained history after confirmation.
Failed promotion keeps the results available. Publishing large generations
to network storage can take time because it copies and validates artifacts and prepares durable rollback backups.

A candidate is selected only into the game it was made from, as that game's operator last saved it. The game keeps its
calibration inputs as they were last saved, under `hstream_ui.saved_calibration_inputs` in `_hockeymon/config.yaml`:
the reference frame, synchronization, control-point budget, frame count, matcher with its size, selection and
filtering, mapping backend, the autooptimizer switch, camera profile with the optics an operator typed and each
source's start and flips, projection with its parameters, the framing choices and the canvas width. What a calibration
or its review decides is no input: the crop, automatic crop, the leveling angles, optics the application derived and
the field of view Automatic resolved. The record holds the game's own values: an input left to Defaults is absent from
it, so a change of Defaults changes what such a game calibrates with and not its record. The desktop writes the record
with the game's first preset and with every Save Preset or Play that changes one of the inputs. A selection never
replaces it, although it writes the selected candidate's own frame policy into the same settings, so the record still
says what the operator saved. A candidate carries the record of the game it was made from, and one made from another
candidate carries that one's. A game that keeps no record yet takes one at the desktop's first selection into it: its
own inputs as its settings held them before that selection, which is the record of a candidate made under those
settings.

**Use selected in main Program** compares the two records. When they differ it answers "The selected calibration
belongs to different inputs or geometry" and publishes nothing, whether or not a calibration has completed since: an
operator who saved another Reference frame after the candidate was made keeps it, and the calibration made with it.
Candidates made under the same saved settings can be selected one after another. After a selection the window shows
the selected candidate's frame policy, and a Save Preset that changes an input records the settings as they then are,
that policy with them: an operator who wants candidates made under earlier settings back restores each control the
selection changed, not the Reference frame alone. A game without the record, saved by an earlier build and neither
saved with a changed input nor selected into since, is compared by the inputs its settings hold, as text, while its
calibration is not complete: a saved change then waits for its calibration, and a candidate made before it does not
supply one. Once such a game's calibration is complete it is selected into as before. A candidate without the record
is selected as before: one made by an earlier build, a copy of one, a copy made from the Main calibration's row of a
game that keeps no record, and one staged by Stream Studio's job from settings that carry none. A game that keeps no
record takes its own from such a selection too, so a candidate made before it and one made after it answer to the same
inputs. Where such a game's settings were changed with no record written, by an earlier build or by hand, after a
candidate was made, and its calibration completed, that candidate is still selected as before; the record the game then
takes holds the newer settings, so a candidate made under them is selected afterwards and the older one is refused from
then on. Stream Studio's job writes no record into the game it promotes into: that document is its service's, which
compares a candidate with its project itself. The recordings are compared by the files, as before, while the game's are
newer than its calibration or the candidate turned a camera; that refusal begins with the same sentence and goes on to
say what differs.

Stream Studio answers the same sentence where a promoted candidate's frozen game settings or recordings are no longer
the project's saved ones, and it compares more than the desktop does: every saved native option but the ones that
leave the geometry alone. A saved **Seam feather width** or automatic crop choice, which the desktop does not count
among a calibration's inputs, refuses a candidate there and is adopted here.

Selection does not rerun feature matching, optimization, map generation, or seam generation. The next Program run
therefore loads the chosen artifact generation directly. Discarding the private batch afterward does not affect that
promoted copy; camera videos are never copied or modified.
The selected pairs remain fixed across later stitching changes: control-point count, matcher, resolution, camera
lens/FOV, projection, crop and leveling all reuse the same pairs when recalibrating. A changed **Reference frame**
conflicts with the saved anchor and fails explicitly without discarding the selection. Changing **Frames** explicitly
requests a replacement frame set; the CLI follows the same rules. Missing, changed or unreplayable source frames
are errors, never permission to substitute generic frames. Selecting another candidate explicitly replaces the
calibration with that candidate’s frame policy.

## Focused validation

`//src/apps/hstream-ui:stitching_experiment_backend_test` checks workspace isolation and the selection configuration,
and that a candidate made before the game's operator saved another calibration input is refused while one made under
the same saved settings is selected, also after another candidate.
`//src/apps/hstream-ui:stitching_experiment_dialog_test` normally uses a failing stub runner to check queue
deduplication, serial continuation after failure, source-config isolation, and prompt closure without GPU use. It
also checks non-overlapping preview controls at 1280×820 and 1024×720, dialog maximization, and preview expand/restore
through the button, double-click, and Escape, preserving the splitter sizes and native window identity.
The same test can run with `QT_QPA_PLATFORM=xcb` under Xvfb to check displayed pixels: idle resize/focus changes
remain black, external frame pixels survive Qt invalidation during playback, and normal exit, failure, and Stop
return the preview to black without replacing its native window.
It also checks one scan across control-point variants, same-count selection inheritance, per-row baseline/Players
inspection, dependency removal, the full queue bound, bootstrap failure and cancellation, and the Close confirmation. Backend tests distinguish invalid reports from unavailable coverage and preserve selection
provenance through promotion.
Its seam-blend case also gives the solve and the preview launches it captured to the AMD application's option
parser, in every build: a ROCm desktop starts the same launches, and an option that parser does not take would end
a candidate before it claims its game.

`//src/apps/hstream-ui:match_editor_dialog_test` checks 16-bit image loading, unmodified coordinates on selection,
numeric and dragged endpoint edits, complete two-camera additions, deletion, undo/redo and reset across pairs.
It checks that controls fit a 1280×720 window; under X11 it also verifies modal ownership and actual maximize/restore
geometry. `HSTREAM_TEST_MATCH_EDITOR_SCREENSHOT=/path/to/editor.png` saves its initial editor view.
`//src/libs/stitching:calibration_matches_test` checks immutable storage, input identity and lens-coordinate
validation. Experiment backend tests cover new manual workspace isolation and stale-snapshot rejection.

For a real GPU check, build the dialog test and CLI with the host's CUDA architecture configuration (for example,
`--config=opt --cpu=k8 --config=blackwell` on an RTX 5090). The opt-in mode requires an X11 display and a **disposable
game copy** with local camera inputs and relative `game.videos` paths:

```bash
QT_QPA_PLATFORM=xcb bazel-bin/src/apps/hstream-ui/stitching_experiment_dialog_test \
  --gpu-smoke /path/to/disposable-game /path/to/hstream /tmp/stitch-experiment-pipeline.log
```

This runs two calibrations and two five-second previews, checks GPU presentation, clock pacing, successful runner
exit, and reuse without recalibration, verifies that the source config/artifacts stay unchanged before selection,
then explicitly promotes a candidate into the disposable game, checks automatic dialog closure, and runs five seconds
of main Program video with scoreboard overlay disabled. It requires unchanged calibration provenance and no new
frame capture or feature matching. It saves the runner log and attempts one bounded
display capture per passage. Desktop captures may be black under Xwayland even when the OpenGL framebuffer contains
video; the existing `@capture-preview-frame stitched /path/to/frame.png` runner command can verify the presented
frame directly. These one-shot diagnostic readbacks are not part of steady-state production playback.

The same modes run against a ROCm build, whose runner is the AMD CLI. Build `//src/apps/hstream-cli:hstream-cli`
and the dialog test with `--config=opt --config=rocm`, and pass a directory that holds that build's `bazel-bin` and
the checkout's `configs` where the command above passes the checkout. The modes read either runner's records: a
run that completed is NVIDIA's `App run successful` or AMD's `HSTREAM_AMD_COMPLETE frames=N`, and the Stitched
channel's first picture is `HSTREAM_PREVIEW channel=stitched status=ready ... message=first GPU frame presented`,
which the AMD runner writes with a capital F. `--gpu-smoke`, `--gpu-browse`, `--gpu-preview-recovery`,
`--gpu-cancel`, `--gpu-player-smoke` and `--gpu-player-cancel` pass on AMD. On a host whose virtual X11 display
takes none of the AMD preview's pictures,
`HSTREAM_AMD_PREVIEW_OFFSCREEN=1` makes the runner draw into no window and keeps the preview's records and pace.
See `docs/amd-gpu.md`, "Stitching Experiments candidates" and "The player frame scan of Stitching Experiments".

On NVIDIA, with the passages shown in a window, `--gpu-player-smoke` failed three of fifteen runs on an RTX 4090 at
"Preview did not present frames": in one five-second passage of each the runner showed no picture. Run the mode
again when it fails there. `docs/gpu-backend-parity-design.md`, "Seen along the way", has what is known of it.

A passage counts as presented when its runner printed the Stitched channel's first-picture record and its own end
record. A frame rate in a progress record does not count: the AMD runner prints one for every frame its outputs
take, whether or not a window showed it. After promotion the mode compares each stitching artifact the game then
holds, the generation identity apart, with the selected candidate's file. The dialog's log keeps its last 4,000
lines, and a mode that reads the text since a passage began stops with a message of its own once the log is at
that limit, at 3,999 lines and before one is dropped. The AMD runner prints about four lines a frame, so two solves
and two five-second previews use 3,566 of them: a third previewed candidate does not fit, and two six-second
passages would not either.

For the paired candidate browsing check use `--gpu-browse` with the same three arguments, a fresh game copy,
`HSTREAM_TEST_STITCHING_CONTROL_POINTS=1500,1800`, `HSTREAM_TEST_HEADLESS=1` and `QT_QPA_PLATFORM=offscreen`.
Set `HSTREAM_TEST_SCREENSHOT_DIR` to an existing private directory to keep the two widget captures. The test opens
the first saved panorama, captured pair and retained runner log during the second solve. It checks both dialog titles
against that row, compares the image again at idle, and checks that editing becomes available. It closes with both
results retained. A solve that finishes before the inspection does not qualify.

For preview ownership use `--gpu-preview-recovery` with the three `--gpu-smoke` arguments, an X11 display,
a fresh game copy and `HSTREAM_TEST_STITCHING_CONTROL_POINTS=1500,1600`. After both solves, the test selects
the second candidate during the first preview. Play must stay disabled and the original process must retain
ownership. After Stop, it plays the other row with a five-second loop, waits for a different process token
and that passage's first picture, and stops the new passage. Both stops must clear candidate process ownership.
Each Stop must also end the runner by its command: after it the runner prints its own end record
(`App run successful`, or `HSTREAM_AMD_COMPLETE` from the AMD runner), in less than the three seconds after
which the dialog kills a runner. The mode stops no runner that is still starting. A command written then is not
lost: it waits in the runner's input, and the runner takes it when its command loop begins. The AMD runner then
ends with `HSTREAM_AMD_COMPLETE frames=0`, which this mode does not count as an end record, and prints
`HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start`, which the dialog does
not read for a preview. The forced stop ends such a runner only when its command loop is more than three seconds
away. The dialog test's CPU cases hold both ends. Its `startup-stop` fixture never reads its input and holds the
forced stop alone. A second fixture sleeps before it reads its command: after a startup of a second and a half it
must end by the command, and after one of eight seconds the dialog must have killed it before it read anything.
The dialog asks for the kill three seconds after Stop, and the process guard, which the request wakes, acts on it
at once. With the eight-second runner the case fails a dialog that has asked for no kill by eight seconds, and no
more than that: one that asks five, six or seven seconds after Stop still passes, and the case's failure message
still says four. Closing the dialog must also release the game operation and leave the main configuration unchanged.

For a cancelled solve use `--gpu-cancel` with the same three arguments and a fresh game copy; it needs no display
(`QT_QPA_PLATFORM=offscreen`). The test starts two candidates and presses **Cancel batch** once the first runner
has begun its solve. Both rows must read Cancelled and the saved configuration must be unchanged; the test then
requires that no candidate keeps a process owner and that neither the selected game nor a private game stays
claimed, presses **Start batch** again and requires both cancelled candidates to solve. The AMD runner ends that
way, with exit status 130. A runner that outlives the dialog's three seconds is killed, and where the dialog
cannot confirm that its process group stopped the row reads `Process group still active; workspace retained`.
`--gpu-cancel` fails on that outcome and names `--gpu-cancel-accept-retained`, which accepts it and then requires
that no game stays claimed and that the saved configuration is unchanged. The NVIDIA runner on an RTX 4090 ended
either way from one run to the next, in runs made while the process guard acted on the kill within its one-second
poll, mostly after the dialog's one look for the stop; a request now wakes the guard, and those runs have not
been repeated since. A row also reads Cancelled for a runner that ignored the interrupt, was
killed after the dialog's three seconds and was then confirmed stopped. The dialog's line for the candidate tells
the two apart, and `--gpu-cancel` reads it: a runner that ended by the interrupt leaves `Candidate N: Cancelled;
Runner exited 130` (the AMD runner) or `Runner exited 0` (the NVIDIA one). The mode requires the status of the
runner its build has, 130 in a ROCm build and 0 in an NVIDIA one, and any other ending fails it; the test's CPU
cases hold the reader on each kind of line. They treat the two statuses alike, and pass with the two exchanged, so
which status belongs to which build is held by the mode's runs on hardware alone. `--gpu-cancel-accept-retained`
accepts a killed runner whose row reads Cancelled as it accepts a retained row.

For selection after saved changes use `--gpu-late-selection` with a fresh game copy and the checkout, and no log
argument; it needs no display. It runs the sequence the test's default run holds with a stand-in runner, with real
solves: two candidates are made under the saved settings, another Reference frame is saved and **Use selected in main
Program** on the first is refused in the one sentence with nothing written; a candidate made under the newer settings
is selected; the second older candidate is refused again and the published calibration keeps its identity; the earlier
settings are saved again and the two older candidates are selected one after the other, each leaving the record. The
saves are written by the test, because this program has no main window: each writes the operator's whole earlier
settings with one Reference frame, and the record through the routine the window's saves call. `hstream_ui_test`
holds what **Save Preset** and Play record.

Use `--gpu-player-smoke` instead of `--gpu-smoke` to exercise a baseline with rink-mask preparation, a ten-second
player scan, exact selected-pair replay, frame inspection with thumbnails, moving comparison and final promotion.
It then reopens the dialog, inspects Main without a runner, and solves another same-count option from retained PNGs,
checking every input digest and requiring no new player search or frame capture.
Set `QT_QPA_PLATFORM=offscreen HSTREAM_TEST_HEADLESS=1` to skip X11 video presentation while retaining real GPU
calibration, scanning, inspection, promotion, Program playback through a fake sink, and saved-frame reuse checks.
`HSTREAM_TEST_PLAYBACK_START=HH:MM:SS[.mmm]` freezes the wrap destination.
`HSTREAM_TEST_PLAYER_ANCHOR=[-]HH:MM:SS[.mmm]` selects the action passage for that mode. The input must contain enough
on-ice people for the requested pair count; unavailable coverage is intentionally a failed smoke test.

For a cancelled player scan use `--gpu-player-cancel` with the same three arguments, a fresh game copy and a
search long enough to be interrupted (`HSTREAM_TEST_PLAYER_SCAN_SECONDS=120`); it needs no display. The test
waits for the Players row to read **Scanning players…**, for the stitcher's `HSTREAM_STITCHER class=` record
after that, which is when the scan's graph has loaded the baseline's maps, and two seconds more, so that the
graph is past its preroll; then it presses **Cancel batch**. The
runner must print no `HSTREAM_PLAYER_FRAME_SCAN` record and leave no `player-scan-*` file, the baseline row must
still read Ready, the Players row that was queued must read Cancelled, and nothing may stay claimed. The test
then presses **Start batch** again and requires all three rows to solve from one scan and its one report.
`--gpu-player-cancel-accept-retained` accepts a runner that outlived the dialog's three seconds, as
`--gpu-cancel-accept-retained` does for a solve.

Re-leveling remains available for completed calibration, including version-10 automatic and version-11 manual-match
metadata. Saving revised angles retains the selected frame plan, input bundle, and optimized NONA alignment. Rebuilding the view runs only
projection, maps, seam, panorama, and dependent rink work. Cancel/retry keeps that source alignment; it cannot fall
back to matching. Legacy projects require AUTO canvas for this operation. Changing a solve input, such as the
control-point budget, requests a new solve using the retained frames. Selecting an ordinary historical candidate
at the same frame count cannot silently remove Main's player selection.

See [the alignment preservation design](preserve-stitching-alignment-design.md) for ownership and retry behavior.

For the real-media/GPU editor test on the desktop development machine:

```sh
DISPLAY=:0 scripts/test_stitching_match_editor_e2e.sh "$HOME/Videos/tv-14-1-p1"
```

The test creates an isolated game under a new `~/Videos/hstream-match-editor-e2e-*`
folder, using read-only video hard links and private config, sidecar and image
copies. The source and test folder must share a filesystem. It runs automatic
matching, edits/deletes points through the actual Qt controls, recalibrates a
new candidate, and verifies its exact saved manual points and original PNGs.
The edit itself is held against the set the editor opened: one endpoint is
1.25 pixels further along x, the last match of each pair is gone, and nothing
else changed. Save is enabled without a change, so an editor whose controls
did nothing would otherwise pass.
Preview must show different nonblack pixel samples from the same current
candidate generation, process token, renderer generation and native window:
three by the default screen capture, each different from the one before and
at least half a second after it, and two by `native-gl-front`, whose
presentation times must advance. Two pictures are not enough for a capture
that names no time: a renderer that drops late pictures can show its first
picture and one more, seconds later, and then stand still.
The test uses ordinary Stop, promotes into the isolated game, opens a second
Stitching Experiments dialog, and inspects/edits the promoted Main through its
ordinary controls. It also loads both rink-leveling images and renders a native
leveling preview. The promoted Hugin point count must equal the saved count.

Coordinate spin boxes add quarter-pixel steps to the current value. Their
refresh changes bounds only when image dimensions change, preserving Qt's
held-button repeat timer. The CPU dialog test covers keyboard modifiers,
pending text with undo/redo, range changes and pointer press/release; the
browser counterpart uses the same additive behavior and colored arrow icons.

Logs, original PNGs, screenshots, `workflow-report.yaml` and `result.txt` stay in
the test folder. The default `qscreen` capture method requires changing desktop
pixels. Under Xwayland, an explicitly selected
`HSTREAM_MATCH_EDITOR_PREVIEW_CAPTURE=native-gl-front` can instead use two
bounded `capture-preview-frame` requests. Each must belong to the same live
runner, candidate, viewable Qt window and renderer generation, with increasing
presentation timestamps and different nonblack pixels. The report retains the
desktop capture attempts and records the capture method. This alternative
qualifies renderer-window presentation; desktop compositor visibility remains
unqualified. A first-frame acknowledgment alone cannot pass either method.
The AMD runners answer `capture-preview-frame` as well
([AMD capture](amd-gpu.md#diagnostic-preview-frame-capture)), but this option
cannot use their answer as the code stands. Its reader requires the image to
have the Qt preview window's own size, which is what the NVIDIA capture
writes. The AMD capture writes the preview's texture, or a level of its
pyramid, at the picture's size. The option's size check or the AMD image's
size has to change first, and the option has not been run on AMD. An AMD
image of the window's size would still be the texture a draw presents and
not the window's front buffer, which the option's report says it read.
Success and failure
both use ordinary dialog cancellation/close, wait for native process ownership
to retire, and retain cleanup failures in the report. The test preserves
unapplied results when closing. The source game is unchanged. This opt-in script
builds for the host's GPU; run it only in an allocated GPU lane.

`GPU_TYPE=nvidia` or `GPU_TYPE=amd` names the build; without the variable it is
the one for the GPU the host has, by the benchmark scripts' rule: a Jetson and
a host with an NVIDIA display device are NVIDIA's, and a host whose display
devices are AMD's alone is AMD's. NVIDIA's build is the Blackwell desktop
configuration, as before. For AMD the script prepares the private VA runtime
as `make perf-rocm` does, builds `--config=opt --config=rocm` and gives the
test the AMD CLI as its runner. `//scripts:stitching_match_editor_e2e_script_test`
holds the selection, both build lines and what the script starts, with
stand-ins for Bazel, make and the two programs.

The test reads either runner's records. The Stitched channel's first picture
is `HSTREAM_PREVIEW channel=stitched status=ready generation=N message=first
GPU frame presented`, which the AMD runner writes with a capital F; both add
the picture's size. A runner can report it under one renderer generation, be
re-armed for the dialog's window and report it again under the next; the NVIDIA
runner did in every run whose source was Main. The generation is the last one
reported: a front-buffer sample already accepted under an earlier one ends the
test, and a screen capture, which names no generation, begins its sampling
again. After Stop the preview's runner must have printed its own end record,
`App run successful` or `HSTREAM_AMD_COMPLETE frames=N`: a runner the dialog
had to kill prints neither, and the dialog retires the preview all the same.

The dialog starts a preview through `hstream-process-guard`, in a session of
the guard's own, so the process the experiment store records is that guard. The
test requires it, the runner as the command it was given, and one child of it
that runs the runner's executable. The test opens the experiment store once and
then only loads the catalog: every open rewrites the game's `manifest.json`
beside the saved calibration, and a promotion aborts (`Transaction recovery
root changed while synchronizing its protocol marker`) when that directory
changes while its transaction verifies it. A promotion that fails ends the
test with the dialog's reason.

`native-gl-front` is the NVIDIA runner's: the option cannot use the AMD
runners' answer to `@capture-preview-frame` as the code stands (above), so an
AMD run uses the default capture, and a ROCm build of the test refuses
`native-gl-front` at its start: its message says that the AMD capture does
not write an image of the window's size. The default capture asks the X
server for the root window's pixels at the dialog's window, so an unattended
AMD run needs two things of its display.
It must hold in its root window what clients draw, and its GL must
take the preview's pictures: Xvfb does both where the software GL imports
DMA-BUF pictures, and a rootless Xwayland keeps nothing in its root, where an
Xwayland started without `-rootless` does. Its sound device need not keep
time. A candidate's passage runs on that device's clock, and the AMD preview
keeps a late picture, as the NVIDIA sinks do. Before it did, a preview on
ALSA's null device, on the one host where one played on it, with GStreamer
1.28.2, drew its first picture and one more, seconds later, and stood still
while the clock ran hours ahead. A preview that ends
before the pictures its capture asks for were read fails the test at
whichever of its ownership checks first sees the runner gone: `Preview
retired before changing pixels were captured`, `Preview PID no longer has its
exact native process token` or `Preview runner retired or changed under its
process guard`.
`docs/amd-gpu.md`, under Match editing, has the hosts and the runs.

For independently reviewed foreground matches or recovery after a genuine
automatic failure, first capture all original pairs:

```sh
HSTREAM_MATCH_EDITOR_SOURCE_MODE=automatic-failed \
HSTREAM_MATCH_EDITOR_FRAME_COUNT=4 \
HSTREAM_MATCH_EDITOR_CONTROL_POINTS=1500 \
HSTREAM_MATCH_EDITOR_CAPTURE_ONLY=1 \
HSTREAM_MATCH_EDITOR_PREVIEW_START=00:00:05 \
DISPLAY=:0 scripts/test_stitching_match_editor_e2e.sh \
  /absolute/isolated-source-game /absolute/new-capture-evidence 00:00:05
```

Use `automatic` for an expected successful automatic source. `automatic-failed`
requires an actual native failure plus an inspectable failed candidate; it never
changes a status or manufactures editable evidence. This is **failed-candidate
recovery**. It does not establish access to an ordinary failed Main without a
saved player selection. `main` is available only when the selected isolated
Main is genuinely complete and its ordinary frame inspector is enabled. A
completed game with only root `left.png`/`right.png` does not establish retained
multi-pair diagnostics; use Add candidate to capture them. The shell wrapper
copies inputs for a new candidate, not a complete retained-Main workspace.
`HSTREAM_MATCH_EDITOR_CONTROL_POINTS` sets the positive automatic control-point
budget (100 when omitted); match the budget of the browser's candidate when
comparing captures. This is independent of the reviewed manual point count.

Capture mode writes each actual `pair-N-camera-M.png` and `review-template.yaml`.
Its empty match arrays are deliberately not runnable. Review each captured pair
independently, keep the exact image hashes, dimensions and source times, fill
`review_notes`, and populate every frame's `matches` with maps containing
`feature` (a reviewed static-feature description), `left: [x, y]`, and
`right: [x, y]` in original pixels. The test accepts 4–100 points per pair;
this bound does not establish geometric quality. Use noncollinear features
across foreground/ice and distant structures. Never repeat coordinates across
distinct frames without independently reviewing those images.

Rerun in a new evidence directory with `HSTREAM_MATCH_EDITOR_REVIEWED_MATCHES`
set to that YAML/JSON file and without `HSTREAM_MATCH_EDITOR_CAPTURE_ONLY`.
The test checks every original PNG hash before any edit, enters matches with
actual canvas clicks/numeric controls, and saves a new native Manual candidate.
It stops after changing-pixel preview and ordinary Stop by default. After
independent physical review, add a nonempty `promotion_review` to the input and
set `HSTREAM_MATCH_EDITOR_PROMOTE_REVIEWED=1` to include promotion/reopen. A
successful workflow does not establish physical map accuracy or a ready rink
map. `workflow_qualified` is true only after the full promoted/reopened scenario
and cleanup pass; capture and candidate-only reports remain explicitly partial.

The browser counterpart is HockeyMOMWeb's
`tests/test_webapp_stream_native_manual_matches_browser.py`. Its `failed` route
follows the desktop's entry route
(https://github.com/cjolivier01/HockeyMONWeb/pull/360): it adds one candidate,
starts the batch, waits for its genuine failure, inspects the failed row and
prepares an editable copy (Add candidate → failure → Inspect → Prepare editable
copy…). The page has no picker of failed runs. That route is written from the
sources and has not been run on hardware. Use the
same frozen native products, full configuration root, camera bytes/order,
synchronization, sampling time and pair count. Compare the ordered original PNG
hashes and source times before sharing reviewed coordinates. Hash differences
require separate review; filenames or path-based source identities do not prove
that captured pixels match. The browser test can compare this directory directly
with `HM_STREAM_MANUAL_QT_EVIDENCE`; retain the common frozen-build provenance
alongside both reports.

### Words the web contract carries

The generated web contract carries this dialog's sentences, as
`stitching_experiment_text`: the status line's sentences and refusals, the
candidate table's cell words and their help, the questions before a removal, a
discard and a close, the frames window's title and edit button, the match
editor's status line and image errors, the Workflow tab's sentences and stage
names, what the main window answers to the Stitching experiments button and
logs for the dialog, and the camera group's tab names, status texts and notes.
The browser's dialog says them from the contract, each under the rule its
statement has here and only where the page has that occasion: the main dialog
(https://github.com/cjolivier01/HockeyMONWeb/pull/367), its Workflow tab
(https://github.com/cjolivier01/HockeyMONWeb/pull/370), the calibration frames
window and the match editor
(https://github.com/cjolivier01/HockeyMONWeb/pull/383), the rows of a manual
solve (https://github.com/cjolivier01/HockeyMONWeb/pull/381) and the camera
group (https://github.com/cjolivier01/HockeyMONWeb/pull/375). A sentence
reworded here is therefore reworded in the browser once HockeyMONWeb's
contract is regenerated, and the service compares contracts before it admits
a run: the native package and the web service are deployed together. Two kinds
of words are the web service's own, equal to the ones here and written there:
the names of the Workflow tab's stages (`experiment_workflows.stage_label`,
sealed into each plan) and the row word Cancelled. A rewording of one of those
here moves the contract and not what the browser shows, until the service's
word is changed with it.

`scripts/sync_stream_contract.py` reads each sentence from the statement that
says it, together with the test written in that statement, and stops when the
statement moves or its test changes. Reword a sentence in the source and
regenerate the contract; when a rule changes, change the generator's form in
the same change. A value's place is written `{}`: `%1`, `%2`… have to stand
in the order they are given, and a sentence put together around a value is
joined as its statement writes it.

A sentence said through `show_status` is named `refusal` where the call passes
the error flag and `status` where it does not, and changing the flag stops the
generator. The refusals of Add's four fields are written by the field readers
and shown by one call; the generator holds that call for its flag, and
`show_status` for its two colours. The line's first text (`status.idle`) is
the label's own: no call says it, and the label has no colour of its own
until the first message.

The fixed label, help or name of a control that has an object name goes to the
contract's sections for such words, under that name, from the same readers:
the camera group's titles, the buttons of the questions before a removal, a
discard and a close, the fixed label of every other named control of the
dialog, of its Workflow tab, of the calibration frames window and of the
match editor, the lens group's help, a match editor view's help, the fixed
help of the setup button, of Retry failed and of the stage graph, the help
of the frames window's pictures and of the four buttons over each with
those buttons' names, the Seam blend selector's name and the saved image's
name and help,
and, by state, the help of Inspect calibration frames and of the frames
window's edit button. A question's title and texts stay with the dialog's
sentences, as does a button without an object name. A fixed label that the
sections which go by object name do not carry stays there too, under a
group that says what it is: `dialog` the dialog's own title (a window's
title is the dialog's own text though the window is named, and its form
holds the name), `table.header` the candidate table's
headers, `tab` its two view tabs, `group` the title over controls that has
no object name, `choice` a selector's own entry; the calibration frames
window, the match editor and the camera group keep theirs under `frames`,
`editor` and `camera`. These words are read as
strictly as the sections read their own: a label or a group's title by the
sections' reader where it sees the control built, a label as Qt draws it
(`&` marks a mnemonic), no name
twice, and a title, a label, a name or a help that a second statement sets
stops the generator. Give such a control its words in one statement.
The count is of the name the code gives the widget (`EXPERIMENT_SET_TIMES`
in the generator): the same control under another name, an alias or the
variable of a loop over several, is not counted, and another variable of
that name anywhere in the file is, which stops the generator though the
control did not change.

A list is closed. Its form names the statement that follows the last entry,
and the same table counts the statements that give it entries: a new view
tab, entry of Match selection or of a lens selector, button over a picture
of the frames window or under a view of the match editor, caller of
`add_image_navigation` or message of a picture stops the generator until a
form reads it.

The dialog's own runner has one kind of row the browser shares. The row that
Save & recalibrate or Prepare editable copy makes always runs through that
runner, alone, and the browser has that solve; what such a row can say is
carried: the status line from the batch's start to its end, the bar's
percentage, Preparing saved frames…, Calibrating… and Cancelled in the Status
cell, and Calibration failed, the word a run's end keeps for a failure without
a reason. Such a row has no baseline and follows no frame owner, so the player
scan's two texts and the failures of a baseline and of a shared frame
selection are what only a batch of candidates says.
The browser's batches of candidates are workflows, and those texts are not
carried; the generator holds the rules that keep them from a one-row batch.
Since https://github.com/cjolivier01/HockeyMONWeb/pull/381 the browser runs
such rows as its session's own batch: the one new row, and at a Start batch
the failed ones again, one after another. That batch can hold several rows,
each still without a baseline and a frame owner, and the page says the carried
sentences for it with the table's counts.

Not carried either: what only this application has an occasion for (the local
experiment store, process ownership and cleanup receipts, the file dialogs,
the workflow controller's command failures), and the first words of an
error whose text is a status object's or an exception's where the browser
has no occasion for them.

The generator holds statements, not the program: a rule one step from the
statement (a function its test calls, the branch that chooses a batch's
runner), an `else` put before a held `if`, an `#ifdef` put around a statement
and a second place that says the same sentence pass unseen unless a reader
names them.

HockeyMONWeb's `docs/stitching-experiment-sentences.md` lists every key with
its sentence, the line it stands on here, the rule it is said under and the
browser's occasion for it, then what was left out and why.

### Saved calibration preview

While playback is stopped, selecting a completed candidate shows its saved
`s.png` in the Stitched preview area, falling back to `panorama.tif` when the
PNG is missing or unreadable. The main window's Stitched tab uses the same
preview for the selected game's current calibration. Unsaved stitching edits,
pending calibration, or a changed candidate generation clear it. Play clears
it immediately; Stop restores the current selection's still when available.

This is the saved calibration frame, so live color and seam-blend choices may
look different during playback. No new frame is captured. `StitchingStillPreview`
checks publication state on a worker and reads a display image bounded to 2048
pixels per side, using the shared `CalibrationImage` PNG row decoder and a TIFF
row decoder. The image fits the preview as soon as it appears and stays
centered at its original aspect ratio as the dialog resizes. A completed
reframe can show its panorama while its downstream rink-mask/PNG snapshot
still needs rebuilding.

Clearing the source cancels queued reads and drains only the still reader's
metadata section, preventing that reader from rejecting an immediate Play as
writer-busy. Publication locks are released before image decoding; clearing or
destroying the widget never joins decoding or pumps Qt events. Optional reads
use the native advisory lock path and decline pending stitch/rink recovery,
leaving journals and rollback images untouched for explicit startup or writers.
Legacy or changed directories are inspected without following journal entries,
with a fixed 4096-entry bound; an active external writer still prevents reuse.
Generation checks read only the identity and inode/timestamp bindings; an older
identity or changed binding waits for explicit validation instead of hashing
calibration maps or publishing an upgraded identity from the preview reader.

Calibration snapshots convert GPU RGBA pixels to OpenCV's BGRA order before PNG
encoding. Older `s.png` files made by the 8-bit snapshot path may have red and
blue swapped; regenerating the snapshot with the corrected writer fixes both
this preview and the scoreboard selector. Image readers do not swap existing
files, since correctly encoded PNGs and 10-bit snapshots already use RGB order.

### Input lens correction

Stitched Controls → Projection groups the camera selection, source FOV, and
Input lens controls together. Input lens models the original camera images;
Stitched Controls → Projection → Output projection shapes the panorama. General
Panini can therefore be used with full-frame fisheye input. The camera horizontal
FOV belongs to the input lens, not the output panorama.

New games enable **Auto camera FOV** and **Auto lens correction** by default.
Selecting a camera preset enables both controls in either window; **Manual**
turns both off. Either control can also be switched off independently.
Stitching Experiments inherits both choices from the main UI's saved configuration,
including explicit manual or mixed automatic/manual settings. Save main UI edits
before opening experiments. The dialog shows the same Input lens controls below
its camera selection and horizontal FOV field. Each added candidate freezes
these settings, shows them in the Input lens column tooltip, and restores them
when history is reopened. Add another candidate after changing the values to
compare corrections. Promotion carries its input optics into the game. A lens
change requires a new alignment; output projection/crop changes may reuse an
alignment with unchanged optics.

The optional `stitching.input_lens` map accepts `projection` (`rectilinear` or
`full-frame-fisheye`), `optimization` (`auto`, `refine`, or `fixed`), `distortion`
(Hugin a/b/c), and `center_offset` (Hugin d/source-width, e/source-height). The UI
displays center offsets as percentages. Both cameras share the correction and
must have equal image dimensions. These are Hugin coefficients, not OpenCV or
GoPro KB4 coefficients; do not copy values between those models.

Absent game settings inherit the selected camera profile. A profile without lens
settings uses automatic rectilinear fitting. `refine` fits
FOV, b, and center while retaining a/c; `fixed` holds the input FOV and all lens
values while still aligning camera poses. Non-default lens correction requires
NONA and cannot be combined with rectified AKAZE calibration profiles. It affects
calibration maps; live video still uses the existing GPU remap path. Values must
be fitted to the recording's camera mode, resolution, and crop, rather than
assumed from the GoPro model name.

Camera input-lens defaults live alongside the FOV in `stitching.camera_configs` in `configs/baseline.yaml`
(or the user configuration). Selecting a camera in either dialog loads its FOV and lens defaults. The game can
override individual fields under `stitching.input_lens`; saved candidates freeze all resolved values. Define
separate profiles for different recording modes, since Wide/Linear, aspect ratio and stabilization crop can change
the source optics. Mission 1 defaults to the saved `vegas-kings-1` input optics:
108° horizontal / 90° vertical FOV, full-frame fisheye, fixed correction,
distortion `[0, 0.0208293582808693, 0]`, and normalized center offsets
`[-0.0013154349398449218, 0.14355981616751806]`.
The separate **GoPro Mission 1 Factory (8K Wide, HyperSmooth On)** preset derives
its fixed input optics from the camera metadata in the original Vegas recordings.
It applies to MISSION 1 PRO 7680×4320 at 59.94 fps, Wide, HyperSmooth On, zoom 1,
and horizon control Off. See [factory lens provenance and conversion](gopro-mission-1-factory-lens.md).
Hero 11 and Insta Ace Pro 2 retain neutral automatic fitting.
For example, a calibrated profile may contain:

```yaml
stitching:
  camera_configs:
    gopro-wide-calibrated:
      display_name: "GoPro Wide (calibrated mode)"
      horizontal_fov: 121.4
      vertical_fov: 90
      input_lens:
        projection: full-frame-fisheye
        optimization: fixed
        distortion: [0, 0.02, 0]
        center_offset: [0, 0]
  camera_config: gopro-wide-calibrated
```

These example coefficients illustrate the schema; use values calibrated for the recording mode. Input lens
projection describes the original images; `stitching.projection: general-panini` still controls the output panorama.

Auto (video metadata) is the default camera selection for new games. Opening the
main Projection controls or this dialog fills one shared input-lens prescription
from the selected original recordings when every camera/chapter agrees. The
input-lens status explains missing metadata, unsupported stabilization/warping,
or a mismatch. Auto's numbers are read-only; choose a named preset or Manual
lens settings to edit them. Candidate creation freezes the displayed numbers,
including an automatic-fit fallback, and promotion preserves that snapshot.
Selecting another camera profile and then Auto requests a fresh import.
See [automatic input lens](auto-input-lens.md) for camera-specific support.

Preview completion retains admission ownership after QProcess reaches
NotRunning, until its queued completion and process-group shutdown release the
durable session fence. Play, Apply, candidate edits and inspection remain
disabled through this interval. Apply uses the same admission predicate as the
close guard, so opening Close cannot capture a transiently unavailable promotion.

Game-owned experiment stores are under `_hockeymon/stitching-experiments/`.
Candidate games use the same private-state layout. The game inventory indexes
retained candidates; it does not authorize eviction or replace the store's
owner/index records. See [game storage](game-storage.md).
