# Shared desktop backends

`hstream-ui` is the operator desktop for both HockeyMONStream and HockeyMON.
Its game browser, calibration and rink editors, experiment dialogs, highlights,
camera controls and pipeline inspector have one implementation. The default
Program runner remains `hstream-cli`. HockeyMON selects its Python pipeline with:

```sh
hstream-ui --backend=hockeymon --backend-runner=/absolute/path/to/hm-cli \
  --game-id=example --play
```

`hm-ui` in HockeyMON supplies that selection. `--backend-launch` accepts a private
initial-launch document so `hmtrack --camera-ui=1` can preserve explicit Python
arguments. It applies once, to the game selected at startup, and is not copied
into exported jobs. A later Play uses the current saved and unsaved UI choices.
An edited Stitched Rotation is frozen at Play and passed as a per-run
`stitching.post_stitch_rotate_degrees` override. Native startup invalidates
rotation-dependent masks and scoreboard geometry for that output without saving
the draft as a preference. Stop retains the draft; reopening the game reloads
the saved value. Untouched null and fractional settings keep their configuration
semantics. Save job script first saves the preset; exported jobs resolve
rotation from that saved configuration, including inherited fractional values.
The browser stages the same edit in its private calibration copy before launch.
AMD Program plays that override through the shared graph. Where it is not the
rotation the game's rink mask was saved for, the AMD launch invalidates the mask
and the scoreboard geometry at startup as the NVIDIA launcher does, and makes
the mask again with the alignment kept. Where it draws or reads the board and
has no scoreboard camera, the Program that follows asks for the scoreboard's
corners again at its first picture, and the launch says so where it drops
them. A rotation saved
with Save Preset plays the same way, the desktop having invalidated them
itself. A hardware test holds that with the same edit made by hand; the
desktop's Save Preset was not run on a rotated game.
[Saved rotation on AMD](amd-gpu.md#saved-post-stitch-rotation)
During an AMD Play on the shared graph the Rotation control applies as it does
on NVIDIA; the default AMD runner refuses it and the control goes back.
[Rotation during Play on AMD](amd-gpu.md#rotation-during-play)
Initial Program envelopes include source ownership resolved by the Python
adapter before Qt opens, bound to the same game, arguments and working directory.
Qt checks it before calibration cleanup or crop admission. A single-source CLI
override therefore preserves the saved Left/Right calibration even when the
selected game's normal inputs are a camera pair. Unresolved initial envelopes
are rejected before changing calibration; recreate them through the matching
`hmtrack --camera-ui=1` launcher.
`--stitching-calibration-only` selects the native calibration workflow. When an
initial `hmstitch` envelope is present, `hm-cli` first translates those original
arguments and then executes the matching native runner, retaining native preview
ownership. Later calibration runs use the native runner directly.
`--help` does not require a display server.

The desktop remembers the last valid game separately for each game root in
`$XDG_CONFIG_HOME/hstream-ui/settings.ini` (normally
`~/.config/hstream-ui/settings.ini`). Root identities use canonical paths, so
aliases of the same directory share a selection. Startup and Change root restore
that game when it still exists; otherwise the existing game-list fallback applies.
An explicit `--game-id` takes precedence and becomes the remembered selection.
Selecting Defaults does not erase it. This navigation state does not write a
game preset or start playback; automatic playback still requires `--play`.

The shared launcher uses `~/.config/hstream-ui/defaults.yaml` when present.
Only storage paths survive from the legacy user file; an empty defaults document
resets tuning to the baseline. Game settings override this user layer. Python
Players drawing changes apply on the next run; native Program drawing can also
change during playback. The five breakaway detection controls on the Motion tab
are live on the native runner; HockeyMON takes them at its next run. HockeyMON offers the supported standard analytics and
custom contracts; hockey pose/action models remain native-only. Its appearance
menu retains both DeepStream and NVIDIA ReIdentificationNet selections. Encoded
rink mini-maps currently require native Program processing; Python launch rejects
`output.rink-map.enable` instead of silently omitting the requested overlay.

Calibration prompt preferences are required baseline keys:
`hstream_ui.show_crop_dialog` and `hstream_ui.show_leveling_dialog`, both shipped
as `true`. Qt and browser Defaults permit editing these preferences and the
`stitching.stitch_frame_time` reference time. Save Preset stores their overrides;
Reset to Baseline stages the baseline values until Save Preset. Explicit game
`false` prompt selections and a zero reference time retain precedence. The
Python baseline carries the same keys; native calibration owns the dialogs.

Automatic missing-scoreboard selection reads the required
`hstream_ui.show_scoreboard_dialog` baseline and private/game overrides without
adding a checkbox. Qt supplies that resolved policy to either Program runner
unless `HM_NO_SCOREBOARD` is explicitly present in its environment. Browser
startup uses the same generated default and retains explicit saved false values.
The live Select scoreboard action remains independent of automatic prompts.

## Native normal-speed audio

With `--render-realtime`, native NVIDIA and AMD Program playback use
`common/PacedPlayback` when a source-correlated local audio monitor is enabled.
One bounded epoch maps original video intervals to a common presentation
clock. Processing stalls delay both video and matching PCM; archive headers,
PCM and original timestamps stay unchanged. The private audio branch shares
PCM memory and splits only its headers at video/sample boundaries. Its sample
positions use one consistent nanosecond rounding rule, so a rounded AAC packet
PTS cannot move a boundary sample under the previous video's stall offset. Video
buffers are neither mapped nor read back.

The sole monitor provides the physical clock. The upstream latency reply retains
producer requirements and includes negotiated device lead for both sinks.
`runtime.local_playback` supplies required device requests, queue/history bounds,
preview retention, mapping deadline and pause-quiescence deadline. Device lead
that cannot fit retained video buffers, unknown source durations and missing
epoch mappings fail explicitly. Program's and Stitched's preview queues retain
scaled images after conversion within the existing image budget; a camera
view's queue stands before its conversion and retains decoded camera frames
(below).

Every paced video sink shows a late picture late and asks no element before it
to skip one: `max-lateness=-1` and `qos=false`, on the NVIDIA render
terminator, its desktop preview sinks and its playback clock sink, and on the
renderer inside the AMD `VaProgramSink` preview. A picture that reaches its
sink after its mapped time is drawn at once. When processing is slower than
the recording, the mapping's offset grows with every stall: the operator sees
every picture, later than the recording's pace by as much as processing has
fallen behind, and hears each picture's PCM beside it with nothing between.
Nothing bounds how far that presentation trails the recording. What is bounded
is the mapping itself: `history_frames` video intervals, and
`mapping_timeout_ms` for a picture or PCM that waits for one, after which the
run fails by name. A paced preview therefore holds its run to what it can
draw. That much is the mapping as `common/PacedPlayback` has it for both
backends. The pictures were counted on two Radeons that are slower than the
recording, on a device nobody listened to; no NVIDIA run's processing was
slower than its recording. A sound device that keeps no time, ALSA's null
device for one, runs the clock ahead of every picture, and both backends then
show each picture as it comes: the run plays at the pace of its processing.
That was seen in the three paced AMD previews and in one NVIDIA run, of the
calibration-only Stitched playback.

An NVIDIA camera view held its run below the recording's rate without being
slow, and that is why its queue holds `preview_frames` decoded frames. Its
branch leaves the graph at the camera's own tee, behind the decoder and the
barrier that pairs the two cameras and before the Program path, and it does
not leak at normal speed. So it holds its decoder back: the cameras are paired
as far ahead of the picture being drawn as the branch has room, for its sink's
picture, its queue's frames and one more that the tee waits with, and no
further. The source lets audio out only up to the newest pair
(`gate_uri_playlist_audio_buffer`), and the mapping gives a picture its time
once the audio through the picture's end has been admitted. The recording that
was measured has AAC packets of 1,024 samples at 48 kHz, 21.3 ms, and pictures
of 16.7 ms, 59.94 a second: for 21.8 % of its pictures the packet that reaches
the picture's end reaches past the next picture too, and leaves the source
only with the pair two ahead. Behind a queue of one frame that pair formed
when the picture before had been drawn, and the picture was shown a device
lead, one draw and the audio's way to the monitor after it, not a frame time
after it. In the steady state the draw and the audio's way were under a
millisecond together on a window the GPU draws. The sound device of these
runs, a null sink that keeps time, answered the bundled request with a lead of
20.8 ms. A Program run then played at 0.94 of a 59.94 recording while a camera
view was shown, 56.4 frames a second by its own line, on two hosts of one GPU
model and with both detector precisions, and at 1.00 with Program or Stitched
shown. With a lead of 10.4 ms it kept time, and with one of 29.2 ms it played
at 0.85. The mapping's log (`GST_DEBUG=paced-playback:6`) had the offset grow
at every one of those pictures of the view before the seek, by as much as the
lead, the draw and the audio's way exceed one frame time, and at no other
picture of it. With the bundled `preview_frames` of two the pair two ahead
forms a frame time earlier. The same run then played at 1.00 with a camera
view shown, 60.0 frames a second by its own line, with both precisions, and at
the lead of 29.2 ms too; in its log the pictures are at the Program output
before their audio as before, and the offset does not grow while the view is
shown.

A camera view keeps the recording's rate while two sums fit. `T` is one frame
time, `N` is `preview_frames`, and `m` is how many pairs ahead a picture's
audio can need: the length of an audio packet in frame times, rounded up.

```text
lead + one draw + the audio's way to the monitor <= (N + 2 - m) x T
lead + the Program path                          <= (N + 2) x T
```

The first is the paragraph above: the pair `m` ahead forms when the picture
`N` + 2 - `m` before has been drawn. With audio at 48 kHz `m` is 2 for packets
of 1,024 samples at 59.94, the case that was measured, and the sum is then
`N x T`, 33.4 ms with the bundled two. `m` is 3 for packets of 2,048 samples
at 59.94 and for packets of 1,024 samples at 119.88, and the bundled two then
leave the lead one frame time. After a seek the view's first pictures can
raise the offset once, by this sum's draw term: the sink keeps its first
picture past that picture's time. The second holds because the cameras are
paired only `N` + 2 pictures ahead of the picture drawn, and a picture's time
is never earlier than its record at the Program output plus the lead. The
Program path is from a pair of camera frames to its record at the Program
output, about 11 ms in the runs above: the record came 10.6 ms after the
camera view's sink was handed its picture and 11.4 ms after the render
terminator was handed the same one. So the path has about 45 ms at the lead of
20.8 ms and about 37 ms at a lead of 29.2 ms, where a queue of one left it one
frame time less. A Program path slower than that slows a run with a camera
view shown and not with Program shown, where the path runs ahead of the
picture drawn. No run showed it, and both hosts had one GPU model: that the
rate does not follow the GPU is this arithmetic's and was not seen. A lead
above `N x T` fails the run by name, as for every paced sink. Just under that
bound a device can report a lead that the first sum does not cover: eight
periods of 200 frames are 33.333 ms. A run with that lead passed the check and
played at 0.99 of the recording's rate: each picture whose audio needs the
pair two ahead came under a millisecond late, and the others on time.

The queue's frames are the decoder's own surfaces, or the flip's where a
camera has a display transform, and outside the preview's image budget. By the
source nothing is allocated for them: the queue keeps `preview_frames` of them
out of their pool where it kept one. A decoder that has none to give would, by
the source, leave the pairing three pictures ahead and the view no faster than
behind a queue of one, with no word; no run had such a decoder. With
`num-extra-surfaces: 0` on both decoders the run's process held 192 MiB less
GPU memory, the decoders still gave the queue its second frame and the run
kept its rate; the low-memory profile sets `low-latency-mode=1` as well, which
that run left alone. When a camera view is switched to, its first picture
reaches the sink 11 or 12 pictures ahead of the Program output and waits about
a quarter of a second for its time; the offset does not grow there.

One recording pair was measured: 59.94 a second, AAC packets of 1,024 samples
at 48 kHz, eleven seconds of the first camera's view, on a window the GPU
draws and a null sink that keeps time. Not measured: a physical display, a
sound card, the Jetson, `preview_frames` above two, and a 29.97 recording,
where a packet is shorter than a picture, `m` is 1 and a frame time is
33.4 ms. Nor a case where `m` is 3: by the first sum the lead then has one
frame time with `preview_frames` of two, the slowdown above again, and none
behind a queue of one, where the pair formed only after the picture itself and
the wait could end only at `mapping_timeout_ms`.

On AMD a Stitched or camera preview's branch has a queue of one that does not
leak either, but its sink is not paced and plays no sound, its bridge takes a
pair and lets it go rather than wait for a surface (`docs/amd-gpu.md`), and
AMD's sources have no audio gate of this kind: no picture's time waits on that
branch. An AMD camera view at normal speed was not measured. The browser's
camera view takes the same tee and the same queue, which its session sets to
leak, and its consumer waits for no clock: it never held a run. It was not run
on the changed build; its routes do not meet the change.

PCM admission retains one actual video interval plus the configured
`audio_queue_buffers`/`audio_queue_bytes` headroom. Both finite queue limits derive
from that interval and the negotiated sample format, so low-rate video cannot
wait for PCM blocked behind its own queue. Admission uses the same ceiling
sample cells as monitor splitting; audio EOS releases a genuinely shorter tail.

Before native desktop SIGSTOP or CLI/X11 pause, the runner finishes any active private PCM push,
holds pending PCM and pauses the GStreamer graph and device. Resume starts the
preserved physical cursor before releasing those pushes. The pipeline keeps its
base time through that physical-clock pause: a device period published after
the pause snapshot must not move video behind PCM retained by the device.
Resume and cancellation restore ordinary start-time bookkeeping. Seek/READY
cancels old waits and the next serialized source segment creates a fresh history.
A cancellation that keeps its reserved epoch for the stream that follows still
ends every mapping wait that was there for it: the next segment can arrive
before such a wait has run again, and the wait must not go on into that stream
and take its mapping. These
changes do not qualify the independent HockeyMON Python Program backend or
browser audio transport. CPU sample-conservation tests and backend compilation
are prerequisites; sustained source-correlated hardware playback, native frame
receipts, pause, seek and graceful Stop still require qualification.

One effect at the start is known from the CPU test and was not looked for on a
device. PCM that reaches the sound sink while the pipeline is still on its way
to PLAYING takes that sink to PLAYING by itself and writes its first burst
under the sink's preroll lock. The pipeline's own change of that sink waits
for the lock, and the video sink, changed after it, starts late: in
`paced_playback_test`'s device model the first picture of a 10 fps stream came
11 or 31 ms after its sound. The test starts each case once the PCM has
prerolled, so no test holds that start.

Same-stage calibration restarts preserve a surviving peer's PCM and clock through
the shared asynchronous pause/resume requests. The GLib restart loop polls PCM
quiescence under its existing deadline; it never waits for a device push to finish
inside that callback. A failed restart cancels peer mappings before retirement.

## Ownership

The backend selection changes Program processing. Calibration, leveling, rink
mapping, stitching experiments, camera experiments and highlights continue to
use the shared native workflow libraries and matching native tools. There is no
second set of Rust widgets or Python copies of the desktop editors. The Python
adapter receives `HSTREAM_NATIVE_RUNNER` and `HM_HSTREAM_CALIBRATION_EXPORT` from
the matching installation or Bazel build. Native calibration artifacts are
validated and copied by `hstream-calibration-export` before Python consumes them.
The exporter holds HStream's calibration/configuration locks, checks the completed
owner and native provenance, preserves fractional synchronization offsets, and
copies the maps and validated rink mask into a private per-run directory. Its
versioned manifest binds source recordings and checksums each copied artifact.
HockeyMON verifies that manifest before loading maps and keeps renderer caches
and replacement masks out of the native game's calibration files.

`hstream-cli --settings-overlay FILE` applies a root YAML mapping for one run
after the saved configuration and structural application file. It preserves
ordered chapters and array-valued settings, including paths containing commas
or equals signs. Explicit `--options` replace matching keys. Blend settings
use the same launch rank for the overlay and explicit options, so native
spellings win when both occur. The overlay must be a regular
file of at most 16 MiB and does not save ordinary preferences to the game.
`-c` continues to mean an application pipeline, not a settings overlay.

The same helper exposes bounded scoreboard snapshot/save operations and live
rotation authorization validation. HockeyMON single-source runs keep their reference
canvas in the private backend session. The Qt selector uses the session's pinned
PNG and corners, never a saved pair's `s.png`. Native save verifies the source
playlist under the game config lock before persisting to a saved single-source
game. Temporary source overrides retain their selection only for the current run,
including seeks. Save requests may carry an absolute `CLOCK_MONOTONIC` deadline;
native canvas validation and transaction lock acquisition poll that deadline,
then check it under ownership immediately before publication. Expiry before
mutation returns an explicit `unchanged` result. Once publication starts, only
its result determines whether the selection changed. Callers must retain timed-out
requests and prevent Cancel from claiming no change while the outcome is pending,
unknown or already committed.
Once Python's frame-owner mailbox is ready, its pause receipt
includes `mode=cooperative` only after the frame owner stops advancement. Qt keeps
the supervisor alive to serve selection and other runtime requests; resume also
waits for the frame-owner receipt. Startup and native pauses retain SIGSTOP and
require resume before selection. An accepted rotation is applied with its
scoreboard epoch; each produced frame carries its exact native output generation
for telemetry and replay. Native rink maps are loaded and fitted through
`LoadPlaybackRinkMap`; Python receives the fitted plane and bounded viewing-ray
grid, without refitting the operator's evidence. Missing, stale or partial maps
fail when rink-aware framing or the mini-map requests them.


HockeyMON detector choices and prepared ONNX assets live under
`hstream_ui.hockeymon.detector` (`model`, `precision`, `engine`, `manifest`). They
do not replace native TensorRT paths in `pipeline.primary-gie` or
`hstream_ui.detector_int8`. The shared INT8 preparation dialog calls
`hm-cli --prepare-detector` for HockeyMON and retains the native preparer for
HockeyMONStream. Model preparation succeeds only after the returned model and
manifest exist; cancellation leaves the previous detector selected.

## Process protocol, version 1

Before opening the HockeyMON desktop, the UI invokes
`hm-cli --ui-backend-info`. It requires one JSON object:

```json
{"protocol":"hstream-ui","version":1,"backend":"hockeymon","preview":"jpeg-files"}
```

The CLI adapter accepts the same launch arguments generated by the desktop and
translates the existing stdin commands and output records. In particular,
runtime property batches, process pause/resume and seeks retain their existing
acknowledgments and generation checks. A successful write to stdin does not
mean the operation was applied. Pipeline inspection uses the shared inspector
protocol described in [pipeline-inspector.md](pipeline-inspector.md).

`src/libs/program/ToneControls.*` is the shared, Qt-free specification and
property builder for shadow lift, black-point lift and exposure. Qt reads its
labels/ranges and uses its validated presentation-unit conversion when building
the existing property batch. The active run's resolved precision chooses the
stitcher or Program cropper; changing next-run precision does not retarget a
running batch. The shared specification carries no default values and leaves
Qt's initialization and saved-setting resolution unchanged.
Eligibility, debounce, seek blocking and acknowledgments stay with the runtime
owner. The builder neither applies changes nor saves presets.

The outer web service may enable these three live controls only after a native
capability announcement and successful correlated readback. Browsers never
supply raw property commands or native filesystem paths. Legacy property
acknowledgments alone do not establish the required identity. `ProgramRuntimeControl` continues to own AMD command dispatch;
the shared builder does not make unsupported commands available there.

The native CLI additionally accepts a correlated tone transaction:

```text
@set-tone-controls 42 0 7 Bring_Up_Shadows=35 Lift_Shadow_Black_Point=1 Exposure_x100=61
```

The header is request ID, stage and inspector topology generation. IDs must be
positive signed-64-bit integers and increase within this process, including
after rejection; duplicate or older IDs are rejected. The supervisor must bind
that process to the owning run. Use the current `HSTREAM_PIPELINE_INSPECTOR`
session record for stage/generation; values from an earlier process cannot
identify the new run. The command accepts one to three unique canonical tone
IDs in integral slider units, with a 1024-byte protocol bound. Exposure `61`
means the existing native setting `0.61`, not exposure stops.

The session record advertises `toneControlsVersion: 1` only in this native
implementation. `@query-tone-controls REQUEST STAGE GENERATION` shares the
monotonic request sequence and the transaction's graph lock and eligibility
checks. Its `HSTREAM_TONE_CONTROLS` `descriptor` reply supplies the resolved
precision/element and each shared ID, label, bounds, step, divisor and current
integer slider value. A nonfinite or fractional runtime value fails readback
with `unrepresentable-value`; only floating-point storage roundoff is tolerated.
Queries do not mutate properties or replay overrides. An old/AMD/HockeyMON
runner without the advertised version must remain unavailable to the browser.

The synchronized baseline owns `video_out.tone` in native units for all three
tone defaults; the shared presentation contract applies integer slider scaling and `hstream_ui.runtime_controls.debounce_ms` and
`ack_timeout_ms` for Qt/browser scheduling. Qt resolves these through its normal
baseline/user layers. The web contract derives the shipped values from the same
baseline; live edits never rewrite an admitted run or its staged configuration.

Admission rechecks stage/generation under the pipeline access lock at mutation
time. Reconstruction, active seek/frame recovery, INT8 capture and stages with
anything other than one active pipeline reject the transaction. The actual
stitcher property determines precision. Calibration admits tone changes only
for high-bit-depth stitching. All properties are prepared before any setter;
plugin rejection uses the existing property batch rollback, and only successful
batches enter the existing in-memory reconstruction replay. Nothing saves a
preset or modifies the admitted launch settings.

The runner emits `HSTREAM_TONE_CONTROLS` followed by a version-1 JSON object with
`kind: "set-result"`, `requestId`, `stage`, `generation` and `status: "ok"` or
`"error"`. Success includes the actual target `element` and the accepted
`controls` (`id`/integer `value` pairs). Failure includes `reason` and `message`;
an unparseable request ID is zero. Success is emitted after the setters and
replay commit finish. Typed transactions emit no legacy per-property success
lines, and reconstruction replay emits no new typed acknowledgment. A transport
write or an unrelated property log is never completion of a typed request.

This endpoint has no browser admission/compiler or AMD/HockeyMON adapter yet;
no capability is advertised and Qt continues to use its legacy wire protocol.
`//src/apps/hstream-cli:pipeline_tone_controls_test` exercises the real native
handler, mutex fence, GObject transaction/rollback and replay with CPU-only
elements. Its library build excludes only the CLI entry point; it does not add
a runtime test mode or bypass production validation.

Each Program launch receives a fresh private directory in
`HSTREAM_UI_BACKEND_SESSION`. `HM_UI_INITIAL_LAUNCH`, when present, names the
one-use launch document. The selected runner owns its Python workers within the
UI's existing process group; stopping or closing the desktop also stops those
workers. Native workflow runners retain the existing runtime environment and
GPU preview path.

Before processing, `HM_BACKEND_LAUNCH` reports the resolved sinks and telemetry
request. For the original Python CLI launch, these replace the UI's initial
route choices and its frozen publication requirements; ordinary launches must
match the desktop request. The desktop uses the backend's cooperative `q` Stop
command for Python Program, with process-group termination reserved for timeout.
Cancellation during native preparation carries `status: cancelled` and
`stage: preparing`; it is accepted only after operator Stop and reports no files.

## Python preview transport

Python publishes atomic JPEG replacements in the private session:

| Channel | File |
| --- | --- |
| Program | `preview-final.jpg` |
| Stitched | `preview-stitched.jpg` |
| Camera 1 (single source or left camera) | `preview-camera-1.jpg` |
| Camera 2 (right camera) | `preview-camera-2.jpg` |

The UI polls only the selected channel, at most ten times per second, and does
not decode unchanged files. Python publishes only that selected channel, at
most fifteen times per second. Camera tabs retain a bounded copy of decoded
pixels before grading or overlays; single-source games publish Camera 1.
Render-off and the Pipeline inspector select no
image channel. Files must be regular JPEGs, not symlinks, of at most 8 MiB, no
dimension over 4096 pixels and at most 4,194,304 pixels. These are protocol
allocation bounds; the producer normally sends smaller previews. Decode failures
appear in the runtime log and preview status. The last frame remains available
after Stop, while the ordinary window layout is restored. The next run discards
the old session, and closing the desktop removes it.

This compatibility transport retains HockeyMON's existing bounded preview
readback. Python resizes GPU tensors before the host transfer and publishes
outside its processing worker. There is no shared CUDA/EGL allocation contract
between the Python pipeline and the Qt process. HStream's native path continues
to render GPU frames directly into X11 windows; it does not use this transport.
`NativePreviewSurface` explicitly switches pixel ownership when entering and
leaving Python image mode, including across calibration/Program runs.

## Publication and job export

HockeyMON owns publication of its recordings and telemetry. The UI does not
create a native publication manifest or run the native finalizer for Python
Program outputs. After publication the adapter emits:

```text
HM_BACKEND_PUBLICATION {"version":1,"status":"complete","game_id":"example","artifacts":[{"kind":"program","path":"/games/example/example_program-1.mp4"}]}
```

Artifact kinds are `program`, `stitched`, `program-4k` and `telemetry`. Paths must
name existing, nonempty regular files using absolute paths. Explicit output or
deployment destinations may be outside the game directory; the desktop only
displays these receipts and never performs native cleanup on their paths.
Requested recordings and telemetry must be present. A display-only run with
telemetry disabled may return an empty list. A failure receipt uses
`"status":"failed"` and an `error` message. A normal process exit without a
valid completed receipt is an error, not a successful recording.

For HockeyMON Program exports the existing Save job script flow calls
`hm-cli --export-job --game-dir DIR --output PATH --force`, with each SBATCH
directive passed as a separate `--sbatch` argument. The current choices are saved
before export. The generated job resolves `hm-cli` on the execution host and
does not retain a private UI session. Both exporters request one node, one task
and one GPU before operator SBATCH directives, and preserve the selected working
output root. Stitched-only exports and native Program
exports continue through `hstream-job`.

Focused validation targets are `//src/apps/hstream-ui:backend_options_test` and
`//src/apps/hstream-ui:shared_backend_window_test`; the existing native desktop
and X11 interaction suites remain regression coverage for the default backend.

## Shared model preparation

`hstream-model-prepare` exposes the same `PlayerModelCache` used by native
playback. The HockeyMON supervisor merges structural nodes from the native
application configuration into its resolved `pipeline` and launches this helper
under its process guard before starting Python inference:

```sh
hstream-model-prepare --config /private/session/model-input.yaml \
  --config-directory /opt/hstream/configs \
  --output /private/session/model-resolved.yaml \
  --receipt /private/session/model-receipt.json
```

The input may be a full configuration containing `pipeline`, or that pipeline
mapping alone. Output always contains `pipeline`; unrelated full-config fields
are preserved. Existing output and receipt paths are refused. A version-1 JSON
receipt has `status: complete`, the absolute `output` path and a `prepared` array.
Each entry identifies `feature`, `model`, `bundle`, `manifest`, `engine`, and the
available `onnx` or `etlt` source plus `tracker_config` for ReID. The immutable
bundle manifest remains authoritative for preprocessing, source identity and
engine bindings. Disabled and custom selections retain their configured paths
and produce no prepared entry.

Enabled analytics and ReID materialize `pipeline.player-analytics.gpu-id` and
`pipeline.tracker.gpu-id`, respectively, including custom selections. Resolution
uses the cache's existing per-group/application inheritance. Python retains
those accepted devices with the assets across seek rebuilds, carrying them to
pose, jersey, action, team and ReID ONNX CUDA providers or native inference.
Pose binds both CUDA inputs and outputs to the accepted device; only bounded
crops move if preprocessing uses a different GPU. Existing explicit CPU
execution and diagnosed automatic CPU fallback remain available.

HockeyMON's supervisor freezes the accepted bindings in a private, versioned
`accepted-models.json` tied to its session and game. Its worker reapplies those
bindings after original YAML/CLI overrides, checking model/custom-path identity
and retaining captured relative custom-path spellings. Other Python model and
control choices remain outside that snapshot; seeks reuse it without persisting
it into user configuration.

This prepares the selected model exactly. In particular, native default ReID is
DeepStream's pinned `resnet50_market1501.etlt` model and its SDK preprocessing
profile; the separately selectable ONNX ReIdentificationNet is not a substitute.
The existing native cache owns SHA verification, GPU/runtime identity, locking,
engine generation and cancellation. Both files publish only after preparation
succeeds. SIGINT, SIGTERM, stdin `q`/`quit`, or a bound direct parent's death
cancel preparation; stdin EOF allows batch jobs to continue. The optional
`--parent-pid` or `HSTREAM_UI_PARENT_PID` must identify the helper's direct parent.
The enclosing process guard still owns abrupt-exit descendant cleanup.

Bazel CLI/UI runtime data and desktop, Jetson and native ARM64/SBSA packages
include this helper and `player-model-builder`. The shared desktop supplies
`HM_HSTREAM_MODEL_PREPARE`; installed helpers are adjacent to `hstream-cli`, and
development builds use `src/apps/hstream-model-prepare/hstream-model-prepare`
under the selected Bazel output tree.

## Exact native appearance inference

Python and the native SDK may ship incompatible TensorRT serialization versions.
`hstream-model-infer` keeps the accepted engine in a persistent native process;
it never rebuilds or substitutes the model. The worker selects the matching
helper through `HM_HSTREAM_MODEL_INFER` and starts it with `--engine PATH`,
`--gpu-id N` and its direct `--parent-pid`. The same helper ships beside the other
native binaries on desktop, Jetson and ARM64/SBSA.

The Python graph and helper retain preparation's accepted tracker device across
seek rebuilds; the selected portable ONNX ReID model passes it to its CUDA
provider as well.

Requests contain a little-endian uint32 crop count from 1 through 32 followed by
float32 `[N,3,256,128]` preprocessed pixels. Responses contain that same count and
float32 `[N,256]` raw features; the model's configured output normalization remains
owned by the Python adapter. A zero count or clean stdin EOF ends the session.
Partial records, unsupported engine bindings, nonfinite values and oversized
batches fail visibly on stderr and close the transport. Stdout contains binary
responses only; `--describe` is a separate JSON inspection invocation. Requests
are split or zero-padded to the engine's exact fixed/dynamic batch profile, and
padding outputs are discarded.

The Python owner enforces read/write deadlines, validates response sizes and
stops/reaps the helper during worker teardown. The helper additionally monitors
a Linux pidfd for the owning process and sends itself SIGTERM when that process
exits, including while blocked on input or CUDA. The session survives its
creating Python worker thread exiting; `PR_SET_PDEATHSIG` would incorrectly end
it at that point. The helper creates no descendants. Its GPU buffers and
execution context are reused across requests. The ABI boundary requires a
bounded host transfer of preprocessed appearance crops: at most 12 MiB of input
and 32 KiB of output per request, never a full video frame. This is confined to
the optional exact DeepStream ReID path; it avoids loading conflicting TensorRT
runtimes into one Python process.

On an RTX 5090, 20 warm requests through the production Python transport and
native helper measured median latency of 0.93 ms for one crop, 3.34 ms for eight
and 22.83 ms for 32. These measurements start with preprocessed CPU crops; they
exclude extraction/normalization and any Python GPU-to-host crop copy. The
opt-in `//src/apps/hstream-model-infer:model_infer_gpu_test`, with
`HSTREAM_REID_ENGINE` naming an existing native engine, checks real persistent
batches, invalid records, EOF, creator-thread exit and parent-process-death
cleanup without preparing a new model.

Canonical camera and launch configuration is documented in [canonical-runtime-controls.md](canonical-runtime-controls.md).
