# Reuse historical observations

Program → Detection has an **Observation source (next run)** selector:

* **Run detection and tracking** uses the configured models.
* **Historical detections; run tracking** replaces detection with saved boxes,
  scores and classes. The current player tracker runs, including ReID when enabled.
* **Historical detections and tracks** also replaces the player tracker. Saved
  player IDs and tracked boxes go directly to the downstream Program stages.

**Recording version** defaults to **Latest unplanned**, the highest positive
publication generation that is unique in the catalog and has exactly one
completed run across all games in its database. That run must belong to the
selected game. A label of `lookahead` or `lookahead_…` marks the version
**Lookahead** and excludes it from Latest, even when the operator entered the
label by hand. Duplicate generations and merged databases also require an
explicit choice. A version selection binds its exact database and native run
UUID for the launch. Switching to either historical source refreshes Latest,
so a recording made since opening the game is available immediately. An
explicit selection stays in place. Latest resolves again at launch, so a
newer unplanned publication takes effect without another manual selection.
An empty saved database selection keeps Latest dynamic. An explicitly saved
version keeps that database and UUID. Play, Program submission and job
export each validate the final database/run pair while constructing arguments;
a malformed, nil or unavailable candidate stops the launch or preset write.
If that final Play check fails after calibration setup started, the calibration
dialog shows a dismissible failure instead of remaining busy. The browser keeps
a malformed newest candidate for that same rejection rather than silently
admitting an older generation. **Custom recording** allows browsing to another
database and entering a run UUID to disambiguate a multi-run database.
The browser freezes the exact project artifact and completed run at admission.
With a single completed run it reads the UUID from the selected database.
For a merged database enter the UUID of the run for this game.
Save Preset retains the selection. Reset restores the baseline. The
selection is locked during playback. Seeking is disabled: choose Playback start
before launching a new run.
Replay selections belong to a game and are unavailable in the global Defaults editor.

The browser freezes the artifact, camera selection and file identity at admission,
charges the private copy to the run's storage reservation, and verifies the copy
when staging. Source cleanup waits for dependent runs to stop. Browser input never
supplies a server filesystem path. Both interfaces delegate database and
calibration compatibility to the native reader.

Both interfaces include `--require-telemetry-replay` in reuse launches. An older
CLI rejects that argument instead of ignoring the settings and running models.
Legacy publication's generation scan and dispatch accept `.db`, `.sqlite` and
`.sqlite3`, so an existing `.sqlite3` reserves its generation and reaches native
database publication.

## Contents and performance

Native SQLite telemetry stores detector boxes before the rink filter, with scores
and class IDs, and the player track boxes and IDs after tracking. It also stores
the frame clock, geometry, mask and launch configuration. It does not store raw
model tensors or ReID embeddings. Reusing tracks does not need the embeddings;
running fresh ReID still uses the decoded video.

Video decoding, stitching, Program camera decisions, rendering and encoding still
run. Reuse removes detector work, and optionally tracker/ReID work. Optional player
analytics still consume recorded IDs and remain separate model work. Camera
Experiments retains its separate metadata replay workflow.

## Look-ahead camera

**Historical detections and tracks** also enables the row below the selector,
**Look-ahead camera (next run)**. With **Plan the camera over this recording**
checked, the run plans its Program camera over the selected recording before its
first frame and shows that frame instead of the follower's. The reader makes the
plan from the recording's camera rows; the replacement tracking element attaches
each frame's planned box, and the play tracker shows it. The desktop sends
`--options=rink.camera.look_ahead.enabled=` with every Program launch of the
native runner: true only for that source with the box checked. It saves the
key the same way: with another source the choice is sent and saved as off,
also where settings written by hand had it on, and the box keeps its state on
the screen until the game is saved. Settings the desktop saved then do not ask
for a planned camera without a recording, which the runner refuses. A calibration launch is sent
no such option and plans nothing. The desktop refuses a Play, a job export
and a Program submission that plan a camera beside rink-aware framing before
they start. HockeyMONWeb's companion change gives the browser the same
control, from the generated contract's `look_ahead_camera` entry: it states
the key in every launch's game configuration by the same rule and refuses
the same launches. See [look-ahead camera](look-ahead-camera.md) for the
plan, its settings and what it needs of a recording.

## Compatibility

The reader opens one read-only SQLite transaction over a completed native run.
It checks the ordered canonical source files, synchronization offsets, camera
starts/flips, stitching generation, canvas, rational frame clock and requested
range. The replacement element checks the actual producer's stitching generation
on each frame. Track reuse also requires the original mask bytes and rink-filter
settings. Detection reuse permits a different completed mask/filter configuration.
Private game directory names and playlist aliases may differ between runs when
they resolve to the same ordered immutable files.
Equal-rate cameras retain their fractional synchronization when mapping playback
starts and ends; mixed-rate cameras use the rebased slower frame clock.

New captures archive canonical camera paths, file sizes and nanosecond change and
modification times, plus the detector's class configuration and label text. Inputs
are treated as immutable recording files. Moving, replacing or touching them can
require a new capture. Older recordings are accepted only while their original
saved paths still resolve to the same unchanged files and their playback origin
is unambiguous. Missing provenance is a rejection, not permission to guess.

The supported recording is a single continuous stitched source with every frame
present, one geometry and no seek/reset discontinuities. Detector intervals retain
their recorded phase, including an empty skipped-inference frame. Recapturing a
replay carries its original detector origin and class configuration forward.
The requested end/duration must fit inside the capture. With no end limit, the
capture must cover the remaining synchronized source video. Coverage is checked
when the actual frame clock is negotiated, before observations enter Program.
Queued video stops at that exclusive end before requesting another observation.

There is no fallback to another recording or to live models. A missing frame,
changed file, incompatible calibration, unknown observed class, incomplete
database or missing object row produces a specific error. A database can therefore
be listed in the selector but rejected at startup. Capture a new normal run when
the old database cannot establish compatibility.

## Native implementation

`recording/TelemetryReplay` owns compatibility and indexed metadata reads.
`gst-telemetry-replay` replaces inference or tracking in the NVIDIA and AMD
streaming graphs. Two instances share one reader and one cached sample. It changes
batch metadata without mapping, allocating or copying video frames. The legacy
AMD Program graph has separate `hmreplaydetect` and `hmreplaytrack` component
factories using the same reader. Existing inference/tracker elements retain
their normal implementations.

Track replacement verifies the immutable CPU calibration mask once per mask
instance. Encoding that existing mask for its database hash does not read video
back from the GPU. Detector metadata remains available to telemetry capture even
after the current rink filter removes objects.

An active preset with both the database and run ID empty requests Latest.
Qt resolves it when building the launch arguments. Direct native launches use
the same catalog when opening replay on either backend. Calibration can read
the preset without opening a recording. A run ID alone is invalid.

The defaults live in `configs/baseline.yaml`:

```yaml
telemetry:
  reuse:
    mode: "off"  # off, detections, tracks
    database: "" # absolute path or path relative to the game
    run_id: ""   # automatic only for one matching completed run
```

For example, add these options to a calibrated Program invocation:

```sh
--require-telemetry-replay --options=telemetry.reuse.mode=tracks \
--options=telemetry.reuse.database=game_telemetry-1.db
```

`telemetry_replay_test`, `telemetry_replay_element_test` and
`telemetry_replay_controls_test` cover admission, clock alignment, metadata
replacement, masks, IDs, the planned camera, persistence, launch options and
wheel scrolling. The element tests run against both NVIDIA and AMD batch
metadata implementations.
