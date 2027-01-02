# Headless native web workflows

`//src/apps/hstream-ui:hstream-web-job` exposes the libraries used by Highlights,
Stitching Experiments, the match editor, recorded tracks, and camera replay. It
uses Qt's offscreen platform for fonts and creates no desktop window. Run it as:

```sh
hstream-web-job --request /private/run/operation-request.json
```

The authenticated web worker owns admission, input staging, cancellation,
process containment, storage reservations, and publication. This executable is
not an HTTP service and must not accept arbitrary browser-created requests. The
worker creates a fresh private run directory, snapshots authorized inputs, and
generates the request there. A supervisor must stop all descendants before
detaching camera aliases, releasing input references, or publishing artifacts.

## Request and receipt

Workers probe `hstream-web-job --capabilities` before admitting work. This
display-independent command returns protocol `schema`, `request_schema`,
`receipt_schema`, the supported `operations`, `features`, and request/result byte limits.
The operation list also drives request validation, so readiness cannot advertise
operations the request parser rejects. HockeyMONWeb checks its required operations
against this deployed executable in addition to checking the generated startup
catalog. Deploy changes to this contract with the matching web worker.

`hstream-web-job --detector-defaults` resolves both native and HockeyMON detector
selection without a display or GPU query. It uses `DetectorOptions`, canonical
baseline and the read-only user snapshot. The browser readiness check validates
its model catalog before caching the result. The same classifier powers
`detector-controls-read` for owned saved game configs. A familiar inference
filename with a custom engine remains “Use saved detector configuration”; a
prepared INT8 engine explains only the model it was prepared for.
Historical architecture IDs `yolov8m` and `yolov8s` normalize to `default` and
`distilled-s`. `prepared` reports any remembered engine; an unrecognized prepared
model is returned as an empty ID, without echoing its private value. The worker
can reuse this operation for a bounded config-only inheritance check before
cloning/preflight, fenced by the deployment identity captured at INT8 admission.
Only verified owned preparation artifacts authorize engine reuse.

`hstream-web-job --runtime-defaults` is a separate read-only readiness probe
advertised by `runtime-defaults-v1`. It loads the canonical baseline and active
user overlay without creating preferences, and uses Qt's shared `RuntimeOptions`
resolver for the configured GPU. Its bounded JSON contains `version: 1`, the
requested `auto`/`standard`/`low` profile, the resolved `standard`/`low` profile and
the GPU ordinal. Failed automatic device queries fail the probe. The outer service
runs it only during explicit compute validation, then binds the cached result to
that deployment. Browser polling never invokes it. The shipped profile is
`runtime.gpu_memory_profile: auto`; an explicit UI selection lasts for the session
and does not enter presets.

All `hstream-job` exports set `HSTREAM_JOB_MANAGED_RUNTIME=1`, including
unattended encoding, interactive publication, ordinary interactive sessions and
`--runtime-only` sampling. The installed CLI launcher preserves this marker
through the native executable and its managed children. `common/UserConfig`
then reads existing `~/.hstream/hstream.yaml` and
`~/.config/hstream-ui/defaults.yaml` with their usual precedence, but does not
create a missing first-run preferences file or its directory. NVIDIA and AMD
readers use the same policy. Managed jobs own their private runtime scratch;
execution-host preferences remain owned by the operator. The marker also keeps
the private copy that a stitcher load makes of a game on shared storage inside
that scratch or inside the game, never elsewhere on the node; see
`docs/game-storage.md`.

This also keeps a managed sample from changing preference-file identities used
by the web service's validated deployment signature. The readiness probes keep
their existing read-only loader, and signature checks still invalidate actual
operator edits. Baseline values, path resolution and ordinary Qt/CLI first-run
preference creation are unchanged.

```json
{
  "schema": 1,
  "run_id": "example-run-1234",
  "operation": "highlight-preview",
  "root": "/private/run",
  "game_dir": "game",
  "payload": {"plan": {"schema": 2, "intervals": []}}
}
```

`root` must be the request's parent directory. Payload paths are run-relative;
absolute paths, parent traversal, and escaping symlinks are rejected. Requests
are limited to 16 MiB and result documents to 32 MiB. The highlight example
above illustrates the envelope only: rendering requires a complete native
`HighlightPlan` with at least one valid item.

`operation-result.json` is published atomically after output files are synced.
Its fields are `schema`, `state`, `runner_succeeded`, `run_id`, `operation`,
`artifacts`, and, on success, `request_sha256` and `result`. Each artifact gives
`path`, `kind`, `size`, `device`, `inode`, and `mtime_ns`. Identity integers are
decimal **strings** to preserve nanosecond precision. Workers must compare every
identity field against the final regular file before publication. The result is
also retained as an `operation-data.json` metadata artifact.

Repeating the exact completed request returns successfully without modifying
its receipt. Reusing that run for different input fails and preserves its
receipt. A failed or cancelled run needs a new run directory for retry. Failure
receipts publish no artifacts. SIGTERM/SIGINT request cancellation; the outer
supervisor still owns the final descendant-stop and storage checks.

Completed-run retries read receipts using the same 32 MiB bound as publication;
the smaller 16 MiB request bound must not reject a previously successful result.

Saved calibration readers with `saved-calibration-source-geometry-v2` accept
the ordered chapters for each camera in `runtime.calibration_geometry`. Set
`runtime.calibration_geometry_version` to 2. Each entry carries its role, path
and the shared inode, size, mtime and ctime. The compute reader checks these
fields and pins its local device and descriptor. When both calibration PNG
headers exist, the first entry for each camera also carries the saved dimensions.
The reader applies Qt's
display-orientation check to the pinned playlists and private canvas provenance.

Qt/browser comparison coverage and the remaining workflow differences are tracked
in the companion HockeyMONWeb repository's `docs/qt-web-parity.md`. Changes to
desktop UI sources require regenerating and reviewing its Qt control/layout
contract, then testing both interfaces against the same native checkout.

## Operations

| Operation | Payload and behavior |
| --- | --- |
| `highlight-preview`, `highlight-render` | Native schema-2 `plan`, optional `archive_path`, `archive_offset_ms`, and `selected_indices`. The existing GPU reel pipeline encodes cards, clips, overlays and audio to `highlights.mp4`. Preview is bounded to 30 seconds; export to 24 hours. Cards alone need no archive. Asset and recorded-binding paths must be run-relative. |
| `highlight-live-preview` | The same plan/assets/selection, plus required boolean `loop`. Plays the shared native authored reel through hardware H.264/Opus WebRTC, without an MP4 artifact. The supervisor supplies `--preview-port=N`; payloads cannot select ports. Finite completion publishes only `operation-data.json`; Stop/cancellation publishes no artifact. |
| `highlight-card-preview` | One authored card in a native schema-2 `plan`, with no `archive_path` or `selected_indices`. Uses the desktop's `RasterHighlightCard` to publish `highlight-card.png`, fitted to the selected archive's aspect inside the existing 1920×1080 raster bound. Returns `preview`, `width`, `height`, `source_width`, and `source_height`. Requires the frozen metadata probe described below. |
| `calibration-complete` | Trusted setup postprocessor after a successful bounded calibration-only CLI run. Requires nonempty `invalidation_id` matching the persisted owner and optional boolean `require_ice_mask`. Validates the native generation, completes its calibration state, and publishes `game/setup-preview.png` through the shared Qt saved-still reader (2048-pixel maximum). Prefers a current `s.png`, falling back to `panorama.tif`; a missing valid image or generation fails completion. Returns `state`, `invalidation_id`, and `preview`; the receipt retains calibration artifacts for adoption. |
| `detector-controls-read` | Read-only detector metadata (`detector-controls-v1`). Payload is exactly `{"backend":"native"}` or `{"backend":"hockeymon"}`. Reads owned `game/config.yaml` with a 4 MiB regular-file/no-follow bound, then uses the same baseline/user/game classifier as Qt. Publishes only `operation-data.json` with version 1, model IDs/labels, selected model/precision and prepared-model availability. No engine path or calibration mutation is returned. |
| `camera-optics-read` | Read-only source optics (`camera-optics-read-v1`). Public payload contains only `camera` controls. Private `runtime.optics_media` binds each authorized original path, alias, role and dev/ino/size/mtime/ctime; held no-follow descriptors are checked before and after Qt’s bounded MP4 reader. No video copy or decode occurs. Optional `saved_optics` requires a transaction-fenced private config with frozen automatic optics; current manual components overlay it. Returns exact camera values, recording/FOV/lens provenance and source flags in `operation-data.json`; publishes no calibration. |
| `calibration-still-read` | Read-only idle preview (`saved-calibration-still-v1`). Requires a `config` object containing frozen effective settings; optional `expected_generation` binds an exact native generation. Returns `calibration_still_version: 1`, `available`, and `retryable`. Available results also contain `preview: "saved-stitching-preview.png"`, `width`, `height`, `source_image` (`s.png` or `panorama.tif`), and `source_revision` (SHA-256 of the native stat revision). The receipt contains only this run-root PNG and `operation-data.json`; unavailable results publish metadata alone. No calibration adoption, invalidation completion, reframe or source-config write occurs. |
| `matches-read` | Optional `fingerprint`; omission reads the current native match snapshot. Optional trusted `workspace` selects an experiment instead of the main game. Returns original camera images, dimensions and endpoints. |
| `matches-publish` | Existing `fingerprint` and `frames` containing `index` and `matches` (`left`, `right`, optional `score`). Validates original-image endpoints and publishes an immutable manual snapshot. This does not activate new maps; use the candidate edit/solve/promote sequence. |
| `experiment-create` | `settings` with `control_points`, `frame_count`, `stitch_frame_time`, optional matcher/resolution/rotation/camera/filtering, plus optional `sequence`. Creates a native isolated pending candidate. |
| `experiment-edit` | Saved `workspace`, inspected `fingerprint`, replacement `frames`, and optional `sequence`. Creates a new candidate from immutable edited matches without changing the inspected candidate. |
| `experiment-prepare-edit` | Saved `workspace` (or completed main calibration) and `sequence`. Uses the desktop editable-copy primitive, then solves and returns the original-image match editor receipt under one supervisor owner. |
| `experiment-save-matches` | Saved `workspace`, expected `fingerprint`, edited `frames`, and `sequence`. Creates the desktop edited candidate and solves it before releasing ownership. Stale snapshot/generation, cancellation and solve failure publish no successful result. |
| `experiment-recover` | Worker-staged immutable failed-run settings/media and `sequence`. Captures a new private editable snapshot. A failed automatic solve may still return verified original images with zero correspondences; its result is `state: editable`, `calibration_complete: false`, never a solved calibration. |
| `experiment-run` | Saved `workspace` and optional `require_ice_mask`. Runs native calibration through `hstream-job --interactive`, then validates native completion before returning success. |
| `experiment-inspect` | Saved `workspace`. Returns versioned saved-frame inspection, exact source identities, coverage, images and source validation; see below. |
| `experiment-complete` | Saved `workspace`, optional `require_ice_mask`. Validates already-generated native calibration; it does not run a solve. |
| `experiment-promote` | Saved `workspace`. Transactionally promotes the candidate's existing native calibration into the run's main game. The web worker controls adoption into the project. `experiment-promotion-review-v1` retains pending leveling/crop review for the next Play; the shared planner preserves alignment and the existing runtime selectors own the choices. |
| `track-runs` | `database` and optional `game`; omission enumerates the database's game IDs. Returns native telemetry run IDs. |
| `track-choices` | `database`, `run_id`, `route` (`program`, `stitched`, `program-full`), `game_ms`, optional `pts_offset_ms`. Returns native segment-bound track choices. |
| `track-capture` | Track choice fields plus `plan`, `archive_path`, `archive_offset_ms`, `item_index`, `cue_index`, and `choice`. Uses native track capture and returns a portable plan and `tracked-plan.json`. |
| `camera-replay` | `database`, `run_id`, bounded `start_seconds` and `duration_seconds`, native `tuning`, and optional fast/follower target booleans. Returns original, baseline and trial trajectories from `ReplaySession`. This operation does not encode a moving camera-preview video. |
| `camera-experiment` | A completed `database`/`run_id`, `media_kind` (`original-cameras` or `panorama`), bounded `start_seconds`, `duration_seconds` (0.1–120), `playback_start_seconds`, `video_origin_seconds`, and explicit source-confirmation/playback/overlay booleans. Original cameras use the worker-staged game calibration; panoramas use `archive_path` and validated media dimensions when selected. An empty `archive_path` with omitted dimensions prepares trajectories without video (`camera-optional-panorama-v1`). Uses the shared `ReplaySession`, decoder/cropper and preview worker with hardware WebRTC output. The supervisor assigns `--preview-port=N`. |

The Camera command adapter advertises `camera-save-cancel-v1`. Ordinary `save`
commands include `save_token` (32 lowercase hexadecimal characters) and `view`,
in addition to the run, generation and request sequence. The selected view must
still match when the native adapter admits the operation. Repeating a token with
the same binding returns its retained terminal outcome; another view is rejected.
At most 256 token bindings are retained for one session, without eviction.

The separate `cancel-save` envelope contains only `run`, `generation`, `action`
and `save_token`. It has no ordinary request sequence and cannot advance or release
that command slot. Native reads it while Save runs, including when Save and
cancellation share an input read; other ordinary commands remain queued. The
`save-cancel` event echoes the token and `status: ok/rejected` and only acknowledges
the cancellation request. The ordinary Save `ack` echoes `save_token` and reports
either `saved` plus its `artifact`, `cancelled: true` after worker retirement, or
`status: rejected` with an error. A commit racing cancellation still returns its
saved receipt. The outer supervisor owns durable token admission, cancellation
before delayed admission and recovery independently of the latest command ACK.
Whole-session interruption or command-owner EOF cancels the active worker and
waits for retirement before releasing the session.

The outer Camera selector may bind either a published panorama artifact or one
completed owner-scoped upload. Uploaded bytes are frozen by file identity and
SHA-256, copied through a pinned descriptor within the run storage reservation,
and probed before this adapter receives its private `archive_path`. They remain
normal run inputs for cancellation and cleanup; no archive publication is invented.
With no selected panorama, preparation, full trajectory inspection and trial
computation use the shared CPU replay engine without creating an encoder or
signaling listener. Play reports that video must be selected and prepared; Save
uses the same media-binding validator as Qt. No video presentation is claimed.
Selected media also stays metadata-only until Play or a trial opens playback.
Unconfirmed prepared controls remain available like Qt, with command errors
retained for the user. Revoking confirmation closes the preview; switching
comparison views pauses it. Each command acknowledgment follows a current
worker-state event so the browser can retire and reopen video in order.

Camera Experiments accept sequential typed stdin commands for play/pause, Stop,
frame seek, comparison view, overlays, repeat, real-time playback, source
confirmation, parameter/rink-aware trials, Save and Close. Native events use
`HSTREAM_CAMERA_EXPERIMENT ` and fence run, stage, generation and request. A
deferred browser Play also carries `expected_request` from its automatic Baseline
View acknowledgment. Native rejects that Play if another command has advanced
the session; ordinary Play omits the optional field. The browser presentation
receipt must match the operation and original source PTS before a seek is ready.
Stop retires the source while retaining the browser peer; Close retires the
worker before server ownership is released. A bounded client lease sends
abandoned sessions through the same supervised cleanup.

The native adapter writes a revisioned trajectory catalog separately from its
frequent state messages. Save publishes `camera-trial-N.yaml` with an exact
file-identity receipt, allowing an immediate authenticated download before Close;
final publication rechecks the same artifacts. Distributed requests use schema-2
content receipts for every trajectory chunk, view, history page and saved trial,
bound to the admitted storage namespace (`camera-portable-receipts-v1`). The
browser service verifies those exact bytes across qualified shared mounts; local
legacy requests retain their strict file-identity receipts. A CPU-only trial can also be
saved without a selected panorama: `media.kind: none` retains the recorded canvas
and telemetry origin, with no claimed video path, identity or time mapping.
Partially specified media bindings still fail. Both interfaces resolve defaults
from `camera_experiments` in the bundled baseline and share the archived recording
source-origin calculation and immutable historical mask. Legacy manifest import
is still unavailable in the browser. Scaled-panorama mask rendering, reconnect,
abandonment and authenticated rink-aware paired trials remain
qualification gaps; the presence of this operation does not establish full
Camera workflow parity.

Workspace descriptors returned in `result.workspace` contain `root`,
`game_directory`, `game_id`, `invalidation_id`, and `settings`. Their paths are
relative to the current run. The worker must clone the native snapshot and
reconstruct authorized camera aliases when staging a subsequent operation.
Immutable match/source metadata must never be rewritten to bypass provenance
checks. Camera aliases should resolve to stable authorized upload identities;
per-run hardlink paths change the native canonical-path fingerprint.

The `match-editor-v1` feature adds `match_editor_version: 1`, `automatic`,
`automatic_compatible`, and `editor_limits` to `matches-read` and editable-copy
results. Current and automatic frames retain native image dimensions, exact
source times, opaque source-path identities, and original PNG artifact references.
The browser displays only the selected pair and edits original-camera coordinates.
Inspection reports `editable_snapshot` and `editable`; match JPEGs alone do not
establish editability. The current snapshot and workspace generation are checked
again by `CreateEditedStitchingExperimentWorkspace` before saving. Reset uses the
same input/frame compatibility checks as the desktop editor.

The web server permits recovery only from an owned terminal run after cleanup
has released it. Nothing in the page asks for it since
https://github.com/cjolivier01/HockeyMONWeb/pull/360, which took out the
picker of failed runs: a failed candidate's row is inspected and copied
instead. The service keeps the operation whole. It freezes the original
settings, source order and upload IDs,
then verifies their digest again at staging. A cleaned failure is regenerated
from those uploads; no deleted intermediate is assumed to remain available.
The failed source stays failed. Recovery evidence and any subsequent read/inspect
results cannot be promoted, completed or automatically solved through the old
candidate commands; Save and recalibrate must produce a successful new candidate.
The ordinary workflow quota, time limit, process containment and cancellation
rules apply to the complete copy/capture/edit/solve operation.

Experiment settings use the desktop's canonical camera map: `camera` contains
`camera_config`, `camera_fov`, `input_lens`, `camera_automation`, and the
source-bound `input_cameras` map described in `auto-input-lens.md`.
`control_point_filtering` contains `epipolar_ransac` and
`homography_consistency`. Both accept partial overrides at creation. Omitted
values inherit the selected source config over the bundled baseline; choosing a
camera profile resets inherited FOV/lens values to that profile before applying
explicit optics. Native `GameConfig` and `InputLens` readers validate these
values and preserve legacy manual selections. After source aliases and playlists
are validated and linked into the private candidate, `ReadAutoInputLensForGame`
imports metadata for automatic components, matching the Qt experiment dialog.
Its camera-profile catalog merges the bundled baseline with game overrides, so
sparse game configs retain the same fallback optics and verified recording-mode
profiles as Qt. This merge never replaces the validated private playlists.
Unedited frozen sources retain their snapshot; explicit profile, optics or policy
edits refresh automatic components. Unavailable metadata uses the selected
profile's fallback. Reopening a saved descriptor never rereads MP4 metadata.
The returned workspace stores the complete camera selection, including
nullable automation policies, and both filtering choices. Subsequent workers
retain those frozen settings through inspection, solve, edit and promotion.
`experiment-inspect` returns `inspection_version: 1`, `player_selected`,
`expected_pair_count`, `anchor_ns`, `fingerprint`, `source_validation`, and
`coverage_grid` (columns, rows, and the same three band colors as Qt). Each frame
retains two positional `thumbnails` and two `match_images` (points then lines);
missing files are JSON null, so a missing left image never shifts the right image.
The two `sources` contain `available`, filename-only `name`, `source_seconds`,
`source_pts_ns` and `decoded_sequence`. Nanosecond timestamps and sequence IDs
are decimal strings to preserve 64-bit values in JavaScript. Frame `coverage`,
`size_band_counts`, `eligible_people`, `quality` and `timeline_ns` come directly
from the shared inspector. Coverage is in baseline stitched scoring cells,
not raw-camera coordinates. Inspection reads saved artifacts without launching
decoding, inference or calibration. Browser artifact IDs replace native paths
at the existing authenticated result boundary.

The `experiment-optics-filtering-v1` capability is required by the web worker so
an older adapter cannot silently discard those settings. The browser offers no
source to choose: a filter box nobody edited follows what the dialog works on,
the recording's selected calibration or the current recordings, and the frozen
settings are displayed for comparison.

For `experiment-create`, the worker also supplies a top-level `authorized_media`
array of absolute canonical upload paths. The native staged-workspace API
rejects every source symlink whose target is absent from that list and rejects
directory links. Storage objects may have opaque UUID filenames; their trusted
local camera aliases retain the video extension. Ordinary desktop workspace
creation continues to require sources inside its selected game.

Calibration operations retain nonempty native files in the main game and
experiment directories, excluding media aliases and lock files. These files
include the native provenance needed for a later inspection or promotion.

## Authored card preview

The browser submits an owned published archive UUID and the current unsaved
card fields. Admission snapshots the archive's file identity and each immutable
logo asset; it does not save the accepted reel or the modal draft. Worker staging
copies only the bounded logos and supplies exactly one `authorized_media` path,
plus `runtime.archive_probe` containing that same path and an `identity` object.
The five identity values (`dev`, `ino`, `size`, `mtime_ns`, `ctime_ns`) are decimal
strings. These paths and identities are worker-only, never browser inputs.

Native inspection opens every path component without following symbolic links
and pins the regular archive's read-only descriptor. It verifies the identity
before and after `ffprobe`, which reads `/proc/<native-pid>/fd/<descriptor>` with
the MOV demuxer, only the file protocol, and external data references disabled.
Inspection retains the existing 30-second deadline, 1 MiB combined output bound,
and cancellation handling. No multi-GB archive copy, hardlink, or symlink is
retained in the preview run. Static card rasterization is the same CPU operation
as Qt; it neither decodes archive video nor reads GPU frames back.

The web worker verifies the exact PNG/metadata artifact pair, the native raster
bounds and image dimensions before publication. The browser starts an initial
preview when the card editor opens with an archive selected, and Preview card
renders the current unsaved fields. Stop/close retire that modal's generation
and cancel its pending run, including admission that returns after close.
Late result and image-load callbacks cannot repopulate a retired preview.
The reel's Preview/Loop actions use `highlight-live-preview` for moving video and
authored cues. The item editor's held-frame inspection, in-frame positioning and
recorded-track picking remain separate work.

## Live authored reel

`HighlightWebPreview` adapts `HighlightReelPipeline` to the shared
`WebPreviewTarget` and `WebRtcSignaling`; Qt and web use the same archive decoder,
card raster, cue compositor, audio timeline and loop implementation. The target
converts only GPU-owned output surfaces and uses hardware H.264 encoding. Static
artwork remains the existing bounded CPU raster; video is never read back.

The first authored frame repeats with silence until an exact native/browser
presentation receipt is accepted. Source audio/video then start at one common
timestamp offset, so short reels cannot finish during negotiation. Browser
replacement fences receipts by peer generation. Signaling retires before graph
EOS/NULL, including cancellation without a connected peer.

The canonical `web_preview.authored_connect_timeout_ms` and
`authored_disconnect_timeout_ms` bound initial browser absence and lost current-peer
frame-batch acknowledgments. Playback still requires an exact first presentation;
after that, accepted metadata acknowledgments prove receiver liveness independently
of video-frame callbacks, which browsers may suspend in background tabs. These
acknowledgments never uncover pixels or count as presented frames. The outer
supervisor still owns descendant cleanup and keeps the
recording reserved until it confirms termination. Closing the dialog/page asks
that supervisor to cancel; a lost request cannot leave an endless loop running.

The job tells its supervisor the session once, and its playback state at every
pass of its loop (50 ms and the time a pass takes), as `HSTREAM_HIGHLIGHT_PREVIEW`
records in the run's log. `hm::web::WriteRecord` (`WebJobSpec`) writes each one
through `WriteRuntimeRecord` of `common/RuntimeConsole`: behind a line end of
its own, with both streams locked for the whole record. `hstream-web-job` has
none of `hstream-cli`'s stream set-up, and the SDK's video plugin prints
`Opening in BLOCKING MODE` on stdout with `puts` each time one of its decoders
or encoders opens. The reel opens the preview's encoder once and a decoder
twice for every clip, when `uridecodebin` plugs it on a streaming thread and
when the reel's worker restarts it: at every pass of a looping reel, and never
on the thread that publishes. A state inserted into `std::cout` as name, JSON
and line end can take that line behind its name, and the web service, which
parses every line that begins with the name, ends the run as failed on one it
cannot parse.

Two tests hold this without a race. `runtime_console_test` pins the helper's
calls: the five a record goes out through (`flockfile`, `funlockfile`, `fputs`,
`fputc`, `fflush`) are wrapped at link time and noted in order, and at each
write and flush a second thread tries both streams' locks. A writer of another
form fails the pin without being judged. `web_job_record_test` pins the same
calls for `WriteRecord`, holds by its exact bytes that a record begins a line
of its own, and reads `WebJobMain.cpp` as text, because the sessions need a
GPU: wherever the file holds `HSTREAM_`, `WriteRecord("` stands directly before
it, white space aside. Its records written beside a thread that prints are a
race: they show the failure as a run met it and hold nothing by themselves.

Run `scripts/test_hstream_highlight_preview.py --native-root PATH --web-root PATH
--artifacts /tmp/highlight-preview-check` with NVIDIA hardware, Chromium and
Playwright. It uses the production browser player and verifies decoded card/clip
and cue pixels, non-silent source audio, exact receipts, looping, reconnect,
finite completion, cancellation and abandoned-client cleanup. Its fixture
redirects state/ticket/signaling addresses; it does not qualify the authenticated
gateway. Compare with `highlight_reel_pipeline_test` on a GPU-backed X11 display;
Xvfb cannot provide its CUDA/OpenGL preview interop. Use Xvfb for
`highlight_item_editor_interaction_test`, and the offscreen platform for
`highlights_dialog_test`.

Add `--headed --liveness-only` on a desktop to attempt a real tab/window background
transition, suspend frame callbacks longer than the configured deadline, restore
fresh presentations, and then verify timeout when batch acknowledgments stop
despite an open peer. The result records `document.hidden`; Chromium 155 on the
current desktop keeps it false even after tab switching/minimizing, so that run
qualifies suspended callbacks, not an actual hidden-tab transition. The Qt reel
test hides its native preview while the timeline continues.

## Trusted runtime for candidate solves

`experiment-run` additionally requires a top-level `runtime` object containing
absolute operator-configured `exporter`, `cli`, `root` (working directory), and
`config` (pipeline YAML) paths. The browser must never supply these values. The
adapter saves bounded calibration-only arguments into the private candidate,
uses a private runtime cache and output directory, and forwards logs to the
outer supervisor. `--interactive` preserves the candidate invalidation
environment and leaves cleanup and publication with the web worker.

## Validation and platforms

```sh
bazelisk test --config=opt --cpu=k8 \
  //src/apps/hstream-ui:web_job_spec_test \
  //src/apps/hstream-ui:web_job_record_test \
  //src/apps/hstream-ui:web_job_test \
  //src/apps/hstream-ui:web_card_preview_test \
  //src/apps/hstream-ui:web_card_probe_test
python src/apps/hstream-ui/WebJobTest.py \
  bazel-bin/src/apps/hstream-ui/hstream-web-job --gpu
```

The CPU tests cover confinement, exact identities, invalid request failure,
telemetry game discovery, native experiment creation, and failed-runner
handling. The opt-in GPU test additionally checks real card and archive
encoding, audio duration, receipt idempotency, conflicting reuse, and
cancellation. Native renderer tests require a working NVIDIA/GStreamer stack.
The target follows the existing Qt desktop-library platform policy: x86 and
native ARM64/SBSA are supported build configurations; Jetson is excluded by
`QT_UI_COMPATIBILITY`. The CLI/exporter continue to have their own Jetson path.

The CPU card preview test compares actual adapter pixels to direct Qt rasters
for title/matchup cards, landscape/panorama/portrait archives and PNG/JPEG/WebP
logos. The probe test covers authorization, parent/final symlinks, replacement
after opening, helper failure, output bounds, cancellation and the real timeout.

Desktop Debian builds install the adapter at `/opt/hstream/bin/hstream-web-job`
and provide `/usr/bin/hstream-web-job`. They include the three existing INT8
preparation helpers under `/opt/hstream/scripts`. INT8 preparation requires the
worker's optional ONNX, ONNX Runtime, NumPy and OpenCV Python environment; these
Python modules are not installed by the native binary package. Playback and
calibration remain native.

## Calibration prompts during managed renders

Export with `hstream-job --calibration-prompts` when the supervisor services
calibration requests during a managed render. This preserves explicitly supplied
`HSTREAM_RINK_LEVELING_FLOW` and `HSTREAM_PROJECTION_CROP_FLOW` values at execution
time; it does not enable either flow by itself. Managed jobs still clear stale
pending calibration, start-stage and invalidation identity variables. Without
this flag managed exports clear both flow variables, preserving unattended
behavior. The managed finalizer and publication protocol remain active.

Interactive Program sessions that select an archive use
`hstream-job --interactive-publication`. The exporter preserves WebRTC, network
and file sinks, pacing, and inherited stdin without adding `--encode-job`.
Its frozen finalizer run ID owns the existing manifest, runtime directory and
publication transaction. Supervisor arguments, including the reserved signaling
port and private preview run ID, pass through to the CLI unchanged. The bridge
reads `work/game/runs/<native-id>/pipeline.log` while the finalizer owns stdout.
The finalizer looks at that log every twentieth of a second while its job runs
and synchronizes it when it has grown. The bridge can be on another NFS
client, and what the pipeline writes is on the file server only once something
has made the compute host write the file out; left to the storage pass of
a runtime worker that asked for everything a stat holds, that came a second
and more later. The size it compares is the
one the compute host holds (`statx` with `AT_STATX_DONT_SYNC`): the pipeline
writes through that host, so that is the size written, and no question goes
to the file server for it. A log that has not grown is left alone because of
local disks, where every synchronization flushes the device's cache (a median
4.7 ms a call for an unchanged file on an ext4 disk at that cadence, 0.008 ms
on NFS). A log that grows is still synchronized at each such look there. The
pipeline's own writes stay buffered.

Measured on two hosts. In a Program session with twelve Pauses and Resumes an
acknowledgment was readable on the service host a median 41 ms after the
pipeline printed it and 64 ms at the longest; with a finalizer that
synchronizes nothing, in the same arrangement, 0.68 s and 1.05 s, the log
then coming with the runtime worker's storage passes. A Pause's
acknowledgment was readable a median 0.76 s after its click and a Resume's
0.91 s, against 1.15 s and 1.10 s. In a traced session the finalizer made 20
looks a second and, from the first picture to Stop, 0.9 synchronizations a
second, none without a write before it, 0.03 s of them in 97 s; a write to
the log cost the pipeline 0.01 ms. With the built finalizer and a stand-in
for the pipeline that printed ten lines a second, and no worker beside it, a
line was readable on the other computer a median 36 ms after it was printed
and 0.25 s at the longest of six hundred (one look that came late served
three lines); with the finalizer that synchronizes nothing, only when the job
ended.

Opened with `O_DSYNC`, as the worker opens a task's log, the log reached the
other computer within milliseconds, but every write then waited on the thread
that printed it, and a pipeline prints from its main thread: the 512 writes
of a Program session with twelve Pauses and Resumes took that thread 2.1 s
over NFS, up to 95 ms each, and 1 to 60 s when they were made again on a
local disk that other programs were writing to.
Stop asks whether to publish partial video/telemetry. The default and Escape
cancel publication; only an explicit Publish choice drains completed files into
exact native receipts. Qt sends cancellation for internal Stop/restart too, and
the browser uses durable run cancellation. Both browser command endpoints require
literal `publish_partial: true` before accepting a publishing Stop. Cancellation
or failed encoding cannot publish files. Preview-only sessions continue to use
`--interactive` and require no archive receipt.

The baseline's `hstream_ui.archive_routes` initializes both interfaces; the
shipped empty list permits preview-only Play. A separate
`hstream_ui.export_archive_routes` supplies the explicit file-export fallback.
Calibration may record Archive Stitched while retaining disabled Program route
choices for a later Program session. Its worker verifies both the native
archive receipt and the subsequent `calibration-complete` receipt before
adopting either output set. Shared sidecars must agree in both receipts and are
retained once.

### Validation on 2026-10-15

After rebasing onto `cfca9029`, the x86 optimized CLI build passed, along with
`job_script_test`, `web_job_spec_test`, `web_job_test`, `publication_test`,
`cleanup_test`, and `remux_stdin_test`. The libsoup repository unit suite passed
six tests. Bazel ran in `--batch` mode because the restricted environment could
not start its server socket. Local validation supplied matching extracted
libsoup3 headers and a local checkout of the exact pinned jetson-utils revision
with the committed compatibility patch applied; production builds obtain that
same revision and patch through `MODULE.bazel`.

ARM64 and Jetson build attempts could not fetch `rules_cuda` because outbound
DNS was unavailable. The validation host is x86; these attempts do not establish
ARM64 or Jetson compatibility. No GPU processing was launched outside Slurm.
A complete stitched render, live browser media, and deployment on the intended
Slurm target remain required acceptance checks.

### Setup-first completion

Before starting a fresh calibration-only CLI, the worker writes a pending
`hstream_ui.stitching_calibration` owner with `invalidation_id`, positive
`control_points` (native default 1500), `frame_count` (1–64), `status: pending`,
`rink_mask_status: pending`, `stale_from: features`, and
`artifacts_invalidated: false`. Fresh runs remove inherited `reframe` and
`backend_generation`. The worker sets `HSTREAM_CALIBRATION_PENDING=1`,
`HSTREAM_CALIBRATION_START_STAGE=features`,
`HSTREAM_STITCH_CALIBRATION_INSPECTION=1` (retains editable control-point snapshots), and
`HSTREAM_CALIBRATION_INVALIDATION_ID` to that owner, passing the matching
`--clean-expected-invalidation-id`. Use `--stitching-calibration-only`, a FAKE
sink, and a bounded duration such as `-t=1`; this does not launch Program
inference. The forced recipe must follow user overrides.

After clean CLI exit and descendant cleanup, `calibration-complete` performs
the native completion validation. Only its successful, fresh identity receipt
allows the web worker to publish and adopt calibration. The preview is a
single bounded decode of the saved panorama; no video frame is read back from
the GPU. The outer worker must retain its Slurm reservation, timeout, disk
quota, and cancellation enforcement through this postprocessing step.

### Live rink leveling and crop editing

The private `hstream-web-job --rink-editor REQUEST.json` CPU helper advertises
`rink-editor-v1`. It validates the same original camera PTO and image geometry
as Qt and runs the shared point formatting, ray parsing and corner/post
estimators. The supervisor supplies the bounded JSON and runs `pano_trafo` in
its owned child process group; the helper does not publish calibration files.
Live browser prompts expose the original left/right images and preserve
rectangle mismatch confirmation, exact preview-angle acceptance and optional
seam blending. Crop previews cover the full projection and report advisory
automatic bounds. Skip leveling and Use crop retire any pending preview before
writing the generation-bound native response. These still-image tools do not
read video frames back from the GPU.

`web_rink_editor_test` checks real Hugin transforms with nonzero camera rotation,
absolute leveling recovery, original-image bounds and escaped image references.
The web rink-editor tests also run the actual helper and Hugin tools through
the supervisor bridge when `HSTREAM_WORKFLOW_TEST_BIN` is set.

### Saved rink-map editing

`rink-map-read`, `rink-map-update` and `rink-map-save` share `RinkMapBackend`
with the desktop. Each request owns a cloned completed calibration. Updates
and saves require the exact native generation, calibration revision and saved
map digest returned by Read. Drafts contain original-image pixels; supplied
rays or matrices are rejected. The native backend recomputes every ray, fits
all enabled observations, and returns the shared feature catalog, projected
layout, detection contours, mask assistance and partial/inconsistent/ready
state. Automatic suggestions must be reviewed before a separate Save.
The canonical baseline supplies rink dimensions to both interfaces.
Mask assistance (`use_mask`) starts the same `hstream-cli` mask run as the
desktop editor, on the request's clone, through the same `RinkMaskPreparer`,
and a cancelled request stops it as the desktop does: by an interrupt, again
every second, for `workflow.shutdown_timeout_seconds`, then by a termination
and, that time later, a kill ("Rink map editor's mask run" in
`docs/amd-gpu.md`). The adapter is cancelled by a termination or an interrupt
of its own process, and that is all its supervisor sends: the service's
supervisor signals its direct children alone, as the process guard of a job
under the native worker does, and the mask run is the adapter's child in a
group of its own. So the run of a stopped job is interrupted first, through
the adapter. It ends in order and gives the clone back where it does so
inside the time its supervisor gives. The service's own supervisor
terminates its children for ten seconds and then kills them
(`stop_descendants` in HockeyMONWeb's `stream/process_ownership.py`). Under
a native worker the task's process guard does the same for the `retire_ms`
of the worker's request, which the service sets to ten seconds
(`stream/runtime_worker.py`) and the desktop's cluster executor to
`workflow.shutdown_timeout_seconds` (`scripts/hstream_workflow/executor.py`).
Past that time the supervisor kills the adapter while the adapter still
repeats the interrupt, the run becomes the supervisor's own child and is
killed at its next pass, and its claim stays on the clone, which is that
request's alone and which nothing else reads. The supervisor's containment
of every descendant is unchanged. A Stop of such a job takes as long as the
run takes to end by an interrupt; a termination ended NVIDIA's runner at
once, with its claim. The browser's editor says "Stopping rink analysis…
Waiting for supervised cleanup." meanwhile. `web_rink_map_test` cancels such
a request whose run is a stand-in: it starts the adapter with `use_mask`,
terminates the adapter alone once the stand-in has claimed, and holds that
the stand-in was started with the interrupt ignored, was sent an interrupt
first and no termination and ended in order, and that the adapter ended by
itself with the answer of a cancelled operation. No test starts the
adapter's mask run with a real runner.

Only a successful `rink-map-save` receipt can become the selected calibration;
Read and Update retain drafts without replacing the original source. Empty
and partial maps can be saved, matching Qt. Playback readiness is checked
separately for a fitted saved map. `web_rink_map_test` uses actual Hugin ray
transforms and covers read/fit/save, baseline precision, stale saved-map and
calibration revisions, rejection of browser-provided rays, and the cancelled
`use_mask` request above.

`rink-map-check` (feature `rink-map-check-v1`) accepts an empty payload and
runs the same `LoadPlaybackRinkMap` used by Qt and Program startup in a private
CPU workspace. It returns `rink_map_check_version: 1`, a boolean `ready`, and a
bounded `message`. Only `operation-data.json` is published; calibration inputs
are deliberately excluded from retained artifacts. The outer service binds and
caches this result by source, calibration file identities and native deployment,
then removes the cloned inputs after contained completion and receipt verification.
It is advisory: enabled Program framing is checked again by native startup.

### Saved leveling and projection crop

`calibration-view-read`, `calibration-view-estimate`,
`calibration-view-landmarks`, `calibration-view-preview` and
`calibration-view-save` edit a cloned completed calibration. They use the same
camera/projection compatibility check as Qt, original-image dimensions and
native generation/revision fences. Point estimates share `RinkEditor`; saved
landmark estimates share `UpdateRinkMap` and `RinkLandmarkLeveling`, including
readonly reference marks. Previewing uses the published rotation delta and
original stills. Crop previews show the full canvas and advisory automatic
bounds from the same ice and scoreboard estimator as Qt. Preview bounds are
advisory until calibration completes and includes any requested paint edits.

Leveling Save requires a completed preview for the exact snapshot and angles.
The server freezes that receipt and checks it again at dispatch. Native Save
prepares the shared `StitchingReframeIntent` and calls `reframe_stitching`,
retaining the optimized camera alignment. Cancellation or a stale snapshot
cannot publish over the source run. The completed child is staged by the
browser; Save Preset adopts it atomically with the form, matching the desktop
accept/save boundary. Only an accepted crop's `auto_crop` control changes the
child's browser geometry snapshot.

That reframe renders in the adapter's own process, so the service tells it
which renderer to use: `canvas_renderer` in the `calibration-view-save` payload,
`native` or `hugin`, the form's Map renderer when the operator pressed Use. The
cloned calibration's own configuration holds the choice of that calibration's
last launch; the adapter reads it, over the baseline, only for a request without
the field, as a service older than the setting sends. A value that names no
renderer, in either place, fails the operation before the view is marked
pending. The other saved-view operations publish no maps and take no renderer:
their previews keep using `nona`. Play carries the form's current choice into
the launched game's configuration, where the configurator maps it for the
stitcher's solve or reframe.

`calibration-view-reset` stages the main window's Reset Controls in another
private descendant. Admission validates the ordinary settings form and freezes
the account defaults separately. The adapter reads default framing from the
bundled baseline plus that overlay, including null/inherited rink rotation; the
browser never supplies hidden angles or an invented full-canvas crop. It uses
`PrepareStitchingReframeIntentLocked` to retain alignment for a view change or
marks changed solve inputs for ordinary calibration. Output geometry changes
retire masks and scoreboard coordinates through the native transaction.

The adapter decides as the desktop's Save Preset does after Reset Controls. A
Reset whose controls are the settings the calibration already has changes
nothing: the receipt says `changed: false`, nothing is published and nothing is
pending. A Reset that changes the view alone, such as the framing or an
inherited rink's angles, keeps the alignment: the receipt says `pending` with
`alignment_reused: true`, and the configuration is pending from `canvas` with
its reframe request. Only a changed input of the solve stages a solve from
`input`: what the shared planner compares (among them the frame count, the
reference time, the matcher and its settings, the mapping backend, the cameras'
optics and sources), the synchronization method, which the adapter compares
itself, and a request that says its sources changed. The planner is given the
match selection the calibration was saved with
(`read_saved_control_point_selection`), as the desktop and Play's staging give
it. A calibration older than that setting names none and was matched by the
legacy policy: a Reset to today's default selection is a solve for it, and one
that keeps the legacy selection can keep the alignment.

A Reset can be refused, with nothing written, where the desktop's Save Preset
refuses the same. Two refusals follow from what the page asks for. One asks for
another reference time while a selected-frame plan stays ("Restore the saved
reference time or change the frame count before resetting selected frames").
The page's Reset asks for the account's default reference time, so a game that
keeps frames selected at another time is refused until its frame count changes.
The other changes the view in a way the planner cannot make from the saved
alignment, and carries the planner's sentence: the default framing has Auto
canvas off ("Reframing this saved alignment requires
projection_framing.auto_canvas=true"), or the calibration has no optimized NONA
alignment and the request keeps its backend ("Reframing requires an optimized
NONA alignment; explicitly recalibrate to change the solver"). A view-changing
Reset also gets the planner's refusals that follow from the state of the saved
calibration, as on the desktop: no saved control-point budget or frame count,
missing stills or provenance, a changed lens calibration file, a missing
retained bundle.

The adapter compares those two settings of its own as values: the method's
text, and the reference time as a time. `YAML::Dump` is no such comparison:
yaml-cpp as this build patches it
(`third_party/patches/yaml_cpp_preserve_quoted_scalars.patch`) dumps a scalar
that was parsed from a quoted string in quotes. A request's JSON string is such
a scalar. A game's file holds the method as a plain scalar, and the reference
time too unless it has a fraction of a second or is ten hours or more, which
the service's writer quotes. Compared by `YAML::Dump`, every Reset of a game the
service had made staged a solve, and a Reset that kept the frame count of a game
with selected frames and a plain reference time was refused whatever time it
asked for. A setting that is no such value, on one side or on both, counts as
changed: a method that is no scalar, a time that does not parse.

A Reset that keeps the alignment leaves its request in the staged
configuration, and the service writes that file again, with PyYAML, before Play
or Restart Stage reads it: once when it clones the calibration for the run
(`interactive.stage_calibration` and `calibration_staging.prepare` in the web
repository), and once more before the launch (`prepare_launch`). The planner
therefore compares a request's solver snapshot as values wherever that writer
changes a text (`StitchingReframe.cpp`, `solver_text`). A number comes back in its shortest
spelling: a source start of 3.2 s is `3.2000000000000002` from yaml-cpp and
`3.2` afterwards. The request's own copy of the reference time is plain, and
YAML 1.1 reads a plain time with a fraction of a second as a number in base 60:
`00:00:05.500` comes back as `5.5`. The planner reads both as the time they
are, where it compares a saved request with the game it was saved for. Two
forms that were never saved keep the reference's text there: written another
way it is a changed solve input, as it always was, and the desktop's Save
Preset depends on that. A reference that comes back with more than three
decimals (`61.028999999999996` for `00:01:01.029`) is float noise around the
millisecond it was. The frame time grammar reads it as that millisecond
(`common/RewrittenTime.*`, `docs/rink-mask-frame-time-design.md`), and the
planner reads such a request through the grammar, so it is the same request.
In a build without that reading no native reader took such a number, and the
request was refused like every other use of that reference.

Reset keeps the crop review record (`hstream_ui.projection_crop_geometry`)
whatever it leaves pending, as the desktop does: only Clean Stitching and the
promotion of an experiment's candidate remove it. The record is the text of the
geometry that was reviewed. A solve that follows asks for the crop again unless
its own geometry has that text; the reframe of a kept alignment asks nothing
and records the geometry it makes
([projection-crop-selection.md](projection-crop-selection.md)). A Reset that
keeps the alignment also keeps its inspected matches and manual control points;
one that stages a solve releases them.

The `saved-calibration-reset-v1` receipt binds the staged config by SHA-256 and
states whether regeneration is pending. Reset does not render or run matching.
Save Preset adopts the receipt and matching form controls atomically; changed
defaults, selected source, inputs or geometry reject adoption. Playback alone
consumes its native reframe or solve invalidation. Its supervisor retires every
pipeline descendant before invoking `calibration-complete`; publication verifies
that exact receipt alongside any selected archives. The completed successor
becomes the selected calibration only while the saved source and preset revision
still match. Cancellation and newer settings retain the previous selection.
Pending Reset results cannot open editors that require completed images. Cancel waits for supervised cleanup
and restores the previous draft; a no-op retains the current calibration.

The dialog's `view-preview.png` remains separate from `game/setup-preview.png`.
The latter is regenerated from the final panorama after view saves and
experiment promotion, with final file identities captured after native
publication. Its bounded still decode is independent of live GPU video.

`web_saved_calibration_test` exercises installed Hugin tools, native absolute
rotation recovery, saved-view preview acceptance, preserved-alignment saves,
manual crop publication and stale snapshots. Its synthetic uniform stills
explicitly allow the native hard-seam fallback because Enblend may reject
featureless overlap; real media still require separate seam qualification.
It also verifies inherited nonzero Reset defaults, unchanged source bytes,
no-op behavior, pending reframe and changed-solver invalidation. Its
`reset_service_requests` asks the same of a game file as the product writes
one, with plain scalars, through requests as the service states them, with
every control a JSON value: nothing changed, a reframe that keeps the crop
review record, a solve for a changed synchronization method or reference time
that keeps it too, the reference-time rule of a selected-frame plan both ways
and for a time written another way, a setting that is no value, and a view the
planner refuses. The fixture of the other cases is a dump of the bundled
baseline, which keeps the baseline's own quotes, and their requests name
neither setting. `reset_of_an_older_calibration` resets a calibration that
names no match selection, and `reset_request_after_the_service_rewrite` reads
a Reset's request again, for Play and for Restart Stage, with a source start
and a reference time spelled as the service's writer leaves them;
`stitching_reframe_test` holds the same of the planner alone. The Qt window
test clicks Reset and Save Preset and verifies the same staged framing and
inheritance boundary.

The Highlights source description uses `highlight-archive-info` and the
`highlight-archive-info-v1` capability. Its only browser input is a recording-owned
archive artifact ID. The supervisor freezes its exact file identity; the native
adapter shares the card preview's pinned read-only descriptor and bounded
metadata-only probe (30 seconds, 1 MiB probe output). It returns measured codec,
audio presence, frame rate, duration and dimensions, publishing only checked
completion metadata. No video is copied, decoded or mapped to the CPU for this
description. Active readers retain the source's cleanup exclusion until the
supervisor retires them.

`highlight-scoreboard-goals` (`highlight-scoreboard-goals-v1`) returns the
desktop's clips for the goals of a run's scoreboard timeline, for the browser's
Highlights to merge. Its payload names the timeline, which the service stages
inside the request's workspace from the run's published `scoreboard` artifact,
the archive's game and, where the service knows it, its start, and the earliest
time a clip may begin. It shares `HighlightEvents` with Qt: a file whose header
names another game or another start is refused, the lengths come from
`hstream_ui.highlights`, and the team names from the request's game or else
from the baseline, whose missing names fail the operation. A timeline outside
the request's workspace is refused. It reads that file and the game's
configuration, and no archive. Each clip carries its event's id, for a page to
merge by and to remember a removed clip with, as the desktop does; HockeyMONWeb's
companion change is that page. The receipt of a managed run names the timeline with kind `scoreboard`:
it is none of the run's videos and has no sidecar.

`calibration-view-rotation-stage` is an internal prelaunch operation advertised
by `calibration-view-rotation-stage-v1`. Its payload contains the private copy's
exact `source_generation` and finite `post_stitch_rotate_degrees`. It locks the
Hugin artifacts and config, requires a completed matching output/Hugin
generation, and rejects every pending live authorization. It retains alignment
and mapping bytes while writing canonical rotation and retiring the dependent
output marker, panorama snapshot, rink masks and scoreboard geometry through
the same recoverable transaction used by Qt Save Preset. The selected immutable
calibration is never modified. An unchanged rotation preserves config bytes,
including inherited null values. Its result returns `source_generation`,
`desired_generation`, `hugin_generation` and `changed`, with final artifact
identity receipts. `desired_generation` describes the source dimensions with
the requested rotation; startup owns publication of the actual output geometry
and regenerated downstream artifacts.

This operation goes on refusing every `stitched_output_pending_*` key of the
game it stages ("Saved rotation cannot adopt a pending live authorization"),
and with them `stitched_output_pending_scoreboard_polygon_invalidated`, the
record that a rotation during Play retired saved scoreboard corners, which
`calibration-controls-stage` admits (below). It decides whether the rotation
changed by the saved output's rotation, while the launch plays the angle in its
config. A game that holds the record is a turned one: its saved output is of
the turned rotation, and its config still has the angle from before the turn. A
request for the turned angle would be taken as unchanged, nothing would be
written, and the launch would play the old angle. Only a launch without
controls staging reaches this operation.

`calibration-controls-stage`, which the web runs for a launch that reuses a
calibration it names, asks `refuse_pending_stitched_output_key`
(`LiveStitchingGeneration.*`) about each `rink` key of the game it stages. A
live rotation's authorization belongs to the process that wrote it, and each of
its seven keys is refused by name: `stitched_output_pending_generation`,
`stitched_output_pending_authorization_id`, `stitched_output_pending_owner_process`,
the three `stitched_output_pending_previous_*` keys of the same names and
`stitched_output_pending_completed_scoreboard_polygon`. The publication of the
turned output's rink mask removes exactly those seven and leaves the record of
the retired corners. No process owns that record and the game is complete with
it, so the controls staging admits it. What becomes of it depends on the
rotation the launch asks for, because the staging compares the launch's
controls with those of the calibration's own run, which never held the live
turn:

- A launch that asks for the turned rotation, as the page does that the stopped
  run left, is a changed rotation. The staging retires the output and the
  record with it before the run, although the saved output is already of that
  rotation, and the run makes the rink mask again.
- A launch that asks for the saved rotation, as a page loaded again does,
  changes nothing for the staging: its receipt says that nothing is pending,
  and the turned output and the record stay in the staged copy. The launcher
  then drops the saved rink mask and the record in the run ("Dropping the saved
  rink mask: it is of another rotation of the stitched output than this
  launch's", `Configurator::invalidate_rotation_dependent_cache_if_needed`),
  makes the mask of its own output and restarts playback.

Either way the scoreboard corners are asked for again, as the desktop's next
Play asks. While the controls staging refused every key with that prefix, every
later launch of a recording whose scoreboard corners a rotation during Play had
retired ended with "Calibration staging cannot adopt a pending live
authorization". Any other `stitched_output_pending_*` key is refused as unknown
until it is named with the authorization or beside that record.

`calibration-clean` (`calibration-clean-v1`) runs the desktop Clean Stitching
policy in a private successor. Its payload contains the exact `config_sha256`
and, when saved controls changed since the selected source, paired
`before_controls` and `desired_controls` objects using the controls-stage schema.
It calls native artifact cleanup and the same config-pruning function used by
Qt. A view edit that is still pending in the successor, such as a staged Reset,
is cancelled first through `CancelStitchingReframeIntent`, as the desktop's
Clean and the NVIDIA `hstream-cli --clean` do (the ROCm one makes the same edit
in the configuration it publishes); the cleanup alone refuses to delete the
alignment such an edit would reuse, and this operation used to fail there.
Sampling, iteration settings, selected frame plans and frozen optics survive;
the solved geometry, crop/leveling review, output identities and scoreboard
corners do not. Directory/calibration aliases are rejected before deletion;
only explicitly authorized recording-file aliases may remain. The result binds
`calibration_clean_version: 1`, `cleaned: true`, the removed-key count and final
config hash to the ordinary file-identity receipt.

The outer service adopts this successor only after supervised cleanup and
verified publication, while the source/settings admission fences still match.
Cancellation or newer source/settings choices keep the previous selection.
Next Play passes `source.cleaned: true` to controls staging only after verifying
that Clean receipt. Native staging requires absent retired state and solve
artifacts, then owns a fresh pending input solve. The record
`game.stitching.source_identity` is left out of that comparison and dropped
from the staged config where Clean would have removed it, so a source that an
older adapter cleaned still stages (`docs/camera-source-starts.md`). An incomplete source without
this explicit receipt-backed marker is still rejected. Historical published
calibrations are never deleted by cleaning a successor.

For `calibration-controls-stage`, a host-local artifact receipt includes
`ctime_ns` as a decimal string from the synchronized descriptor. A supervisor
can ask the worker to check the full identity of retained compute inputs
without fetching their bytes. The portable workflow receipt still contains
the SHA-256 digest.

`calibration-controls-stage` (`calibration-controls-stage-v2`) stages ordinary
unsaved Play controls in a private copy of a completed calibration. Qt Play and
this adapter call `StitchingCalibrationControls` for the dependency stage,
selected-frame/manual-match retention, reframe capture and cleanup owner. This
operation does not reset framing or release optics merely because a form omitted
hidden saved values. The outer service must validate and freeze its form before
dispatch and supply these payload fields:

```json
{
  "version": 1,
  "source": {"generation": null, "config_sha256": "64 lowercase hex characters"},
  "before_controls": {},
  "desired_controls": {},
  "defaults": {},
  "sources": []
}
```

`calibration-controls-restart-v1` adds optional strict boolean
`force_reconfigure`. Omission and `false` retain ordinary Play behavior; `true`
uses Qt Restart's shared forced planner even when every control is unchanged.
Restart begins at `input`, releases manual matches and clears any retained
reframe. An unchanged selected-frame plan survives, so native cleanup retires
control points while preserving its synchronized inputs. Without that selection,
Restart performs full cleanup. Sampling, source roles and accepted framing keep
their existing shared-planner rules. Null, numbers, strings and containers fail
before changing config or artifacts. The outer service must require this exact
capability before dispatching Restart to a native deployment.

Restart can also consume an adopted pending Reset. The outer service first
verifies its Reset receipt and source/settings fences, then adds
`source.pending_reset` with the exact Reset `invalidation_id` and `start_stage`
(`input` or `canvas`) to the ordinary source object. This variant requires
`force_reconfigure: true`, null `generation`, the exact config hash, matching
pending owner/stage, and no backend claim. Input Reset requires no reframe and
unfinished cleanup; canvas Reset requires completed invalidation and the existing
owner-bound native reframe, whose source artifacts and frozen controls are
validated before replacement. Pending live output authorizations are rejected.
The forced planner then reserves a new owner and completes its native cleanup;
it does not complete or publish the Reset calibration. Ordinary pending Reset
Play retains its existing launch path. A generic pending source without this
receipt-backed marker remains inadmissible.

`calibration-controls-fresh-v1` adds an explicit `source.fresh: true` variant
for first manual Play/Prepare. `generation` must be null and `before_controls`
empty. The exact hashed initial config contains only `game.videos` and
`hstream_ui.video_roles`; every admitted source has an unchanged identity/role/alias
binding. The adapter rejects prior calibration state, artifacts and indirect
directories before acquiring native transaction locks. It validates again under
those locks, allowing only the known journal files they create. The regular, empty
`_hockeymon/.game-operation.lock` created by native ownership checks is also allowed
before and after locking; a symlink or nonempty file at that path remains invalid.
Explicit Center metadata is retained; Auto aliases keep native discovery and orientation instead
of acquiring Left/Right roles from upload order. Automatic optics and input-stage
planning use the existing native implementations. The ordinary stage receipt
owns the new invalidation; it does not claim a completed calibration.

The outer manual-Play persistence barrier follows verified staging, retired
descendants and sealed native script export. It saves Qt's calibration subset
under the original project/default/source fences and durably acknowledges that
exact launch binding before the supervisor starts playback. Ordinary Program
drafts and account Defaults remain independent. Completion still requires the
existing native validator and owned artifact receipts after playback has stopped.

`source.generation` is the exact nonempty saved `rink.stitched_output_generation`
string, or explicit JSON null only when that field is absent or YAML null. Saved
crop/leveling reframes can legitimately complete while retiring that rendered
output identity. Empty strings, omitted request keys and mismatched presence
fail; the caller must never synthesize a generation. Version 2 advertises this
nullable identity contract; payload/result version 1 and the existing string
contract remain compatible, so the adapter also advertises the v1 capability.

The adapter applies only changed leaves between the two control snapshots over
the actual saved private config. Ordinary completed-source staging verifies the
exact source hash, completed nonstale state without a reframe or pending live
authorization, and mandatory Hugin preflight identity under artifact/config
locks. A saved output generation must additionally match that Hugin identity.
Existing backend claims must match
their original owner and frozen resolved controls; supported legacy completed
sources without a claim do not acquire one merely for admission. The returned
source preserves the exact nullable identity, and every accepted stage still
claims a fresh invalidation owner. The old tuple resolves from bundled baseline,
source-owned `before_controls`, then the original private config. That last layer
preserves hidden framing and saved optics. New account Defaults cannot change
the claim being authenticated. Desired controls resolve against the bundled
baseline plus the supplied current frozen calibration overlay; staging never
reloads the process user's defaults. Legacy private width aliases retain precedence over baseline
values. `defaults`, `before_controls` and `desired_controls` accept these canonical
calibration roots:

- `stitching`: `control_point_limit`, `calibration_frame_count`, `stitch_frame_time`,
  `sync_method`, `control_point_matcher`, `control_point_resolution`,
  `control_point_filtering`, `control_point_execution_provider`, `mapping_backend`,
  `camera_config`, `camera_fov`, `camera_automation`, `input_lens`, `input_cameras`,
  `auto_input_lens_frozen`, `run_autooptimizer`, `projection`,
  `projection_parameters`, `projection_framing`, `max_output_width`,
  `post_stitch_rotate_degrees`, `rink_config`, `rink_mask_frame_time`, `rink_mask_frame_time_default`,
  `blend_mode`, `blend_feather_fraction`, `dtype`.
- `rink.camera.fixed_edge_rotation_angle`, as one number or `[left, right]`.
- `hstream_ui.stitching_calibration.control_points`, `frame_count`,
  `hstream_ui.show_crop_dialog` and `hstream_ui.show_leveling_dialog`.

Map controls accept their native fields only. Projection parameter keys must be
native projection names. Arbitrary pipeline settings, paths, commands and custom
camera/rink catalogs are excluded; any required custom catalog must already be
frozen in the verified private config.

`stitching.rink_mask_frame_time` is the native mask-time control; the adapter
rejects `rink.mask_frame.time` and split canonical fixed-edge keys. Rink/time
edits restore generated mask-time bookkeeping before applying the new choice,
so an inherited old rink time does not override the newly selected rink. Each
blend edit retires only that field's aliases. Unchanged blend controls keep their
effective native values.

The supplied defaults are frozen for this staging comparison. The outer launch
must also preserve that snapshot: its effective calibration values must resolve
from the same baseline/defaults with the staged private config taking precedence.
It must disable or override mutable process-user defaults and must not merge the
entire desired form over the staged config again, which would erase hidden saved
leveling/crop values. A staging receipt alone does not prove that runner
configuration equality; the outer integration must verify it before playback.
The shared native reframe consumer compares finite numeric settings by their
exact resolved double values, so Python's shorter YAML float spellings survive
the stage-to-launch boundary. It uses no numeric tolerance; changed values,
source paths, fingerprints, owners and artifact identities remain fenced.
Auto camera discovery may fill initially unresolved Left/Right playlists during
launch. New reframe requests freeze both complete discovered camera sets; the
consumer accepts only those complete playlists in chapter order, with no
explicit UI role override. Older requests can recover this transition when the
saved optics identify exactly the two discovered cameras. They did not record
historical chapter membership or side assignments, so recovery checks current
complete discovery against those camera identities. Already-bound playlists
still require exact side/order identity. This shared check applies to Qt, CLI
and native web jobs without decoding source video.

Managed publication can reserve its archive identity before staging and export
afterward with `hstream-job --run-id ID`. The exporter and finalizer share the
same ID validation; ordinary exports still generate a fresh ID when it is
omitted. Plain `--interactive` and `--runtime-only` sessions reject this option
because they have no publication receipt. This archive identity is separate from
the calibration invalidation owner returned by the staging operation.

An empty `sources` retains the admitted playlists. A nonempty list supplies every
ordered chapter from both roles as `{id, before_role, after_role, before_alias,
after_alias}`. Roles are `left` or `right`; aliases are private relative paths.
Both aliases must exist and resolve to the same regular recording listed in the
request's `authorized_media`. Same-role entries retain the same alias. Source
changes release selected/manual input references, synchronization and the active
mask-input reference; immutable historical bundles remain intact. Automatic
optics resolve only through those validated private playlists before freezing.

Every successful stage reserves a new `invalidation_id`, including unchanged
Play. Matching/budget/provider changes restart `features`; compatible view edits
reuse alignment at `canvas`; source/time/count changes restart `input`. A retained
selected-frame plan rejects a changed reference time until its count is explicitly
changed. Native cleanup preserves synchronized inputs when the retained plan or
manual matches owns them. Cleanup completion checks the owner, pending stage and
unchanged controls/selection, allowing only the cache removals that cleanup owns.
Legacy completed frame counts remain authoritative when the canonical count is
absent and the form count is unchanged. Synchronization edits always restart
input alignment, including when the same request changes crop/projection.

The result includes `calibration_controls_stage_version: 1`, `staged`, the exact
original `source`, `invalidation_id`, `pending`, `start_stage`, `cleanup`
(`none`, `all` or `control-points`), `cleanup_completed`, `alignment_reused`,
`retained_selected_frames`, `retained_manual_matches`, `output_changed` and final
`config_sha256`, alongside the standard exact file-identity receipts. Cancellation
before publication preserves the clone; cancellation afterward leaves a private
incomplete workspace without a completion receipt. The supervisor must verify
staging, bind the launch to that owner, retire all descendants and then run
`calibration-complete`. A staging receipt alone never proves a completed solve or
authorizes changing the project's saved preset or selected calibration.

`stitching_calibration_controls_test` covers the shared dependency/retention
matrix and stale cleanup owners. `web_saved_calibration_test` adds actual native
cleanup and Hugin reframe fixtures, exact receipts, hidden leveling preservation,
source roles and cancellation around publication/cleanup. The Qt window test
exercises source replacement through its real actions. These regressions do not
replace paired Qt/authenticated-browser workflow tests against one native build;
retain the web parity limitations until those comparisons pass.

## Prepared model imports

The browser imports account-owned Pose, Jersey, Activity, Team and Appearance
assets with `hstream-prepared-model-validate --request FILE`. This CPU-only
validator shares `PreparedModelValidation` with the Qt Custom chooser. It parses
the existing prepared manifest or ReID configuration, checks readable nonempty
model files, and retains runtime SDK/GPU compatibility checks in inference.
Its `prepared-model-validation-v1` request admits at most 64 files, streams SHA256
checks, rejects symlinks and escaping paths, and publishes an exclusive
`model-validation.yaml` only after the exact input set validates. Metadata reads
are bounded to 1 MiB. The outer web supervisor owns timeout, cancellation and
descendant retirement. A dispatcher therefore needs the matching CPU validator
but does not need Qt, CUDA or a GPU allocation to validate an import.

The web registry stores UUID selections and frozen identities. Each admitted run
owns checked private copies, charged to its run allowance. A successful import
receipt proves file/manifest validation; it does not qualify an engine against a
different TensorRT release or GPU. Run the selected custom model on the intended
compute host before claiming execution parity.

Clean applies saved sampling edits through the same native input transition as Play.
It resolves historical native frame-count aliases before applying edits, synchronizes
the next-run count, and releases selected frames and affected manual matches when
that count changes. A reference-time edit with an unchanged retained selection
fails before cleanup; restore its time or explicitly select a different frame count.

Camera optics reads return `source_metadata` keyed by the same first-chapter
identities as `camera.input_cameras`, plus a `panorama` boolean. A fenced saved
source can supply orientation independently of frozen optics. The private
`saved_orientation` flag permits reading its saved playlist names; only exact
admitted relative aliases may label a side. `saved_optics` separately authorizes
frozen values, preserving source/policy validation and explicit refresh intent.

The same pinned read returns `source_timing` for every admitted chapter alias.
Each entry contains decimal-string `start_ns` and `duration_ns` for the video
track, or a bounded advisory error. `SourceCameraTrack` reads headers and bounded
compressed packet timestamps without decoding video; all timing reads share the
baseline runtime stop deadline and cancellation signal. The outer service checks
the exact alias set against the immutable source layout and supplies the
upload-to-alias mapping. Idle browser camera playback waits for this verified
metadata, seeks physical video timestamps, and ends chapters before audio tails.
Missing timing from an older native deployment leaves camera playback unavailable
with an explicit error; optics controls still work.

## Native failure diagnosis

`calibration-failure-diagnose` is an internal CPU postmortem operation, advertised
by `calibration-failure-diagnosis-v1`. It shares `stitching/CalibrationFailure`
with Qt. The library keeps CUDA allocation and first-watchdog evidence across
bounded log trimming, distinguishes the pre-stitch input pool from the live
blender, and retires recovered inference OOM evidence on the exact native CPU
fallback marker. Native configuration and diagnostic text are interpreted once;
the browser displays the verified native result as text.

Qt merges the main runner's stdout and stderr before reading either descriptor,
matching the web supervisor's ordered log. The same stream carries native scope
records, failure evidence and CPU-fallback resets. Buffered GUI delivery cannot
attach a failure to a preceding or subsequent configuration generation. Merged
entries use the neutral `runner-output` diagnostic source; their original
descriptor is unavailable. Error, warning and success colors still come from
message text, while unmarked lines retain the ordinary color. Trailing fragments
and the runtime log's following/scroll-position rules remain unchanged.

The supervisor issues `HSTREAM_FAILURE_BINDING`, a 64-character lowercase hex
correlation token, only to the admitted main invocation. Qt issues the same kind
of token to its native process. The NVIDIA CLI writes two bounded JSON records:

- `HSTREAM_FAILURE_SCOPE` carries `version: 1`, `binding`, native `invocation`
  (32 lowercase hex characters), increasing `generation`, `native_stage`, and
  `instances: 1`. A new scope starts at each `configureInstances` entry.
- `HSTREAM_FAILURE_CONTEXT` carries the same version, binding, invocation and
  generation, plus `context`. Configurator emits it after configuration and
  `accept_prepared_rink_mask`, immediately before matcher provisioning. It uses
  the already-resolved configuration and frozen lower-layer defaults. The
  context records selected matcher/backend/projection, frame and point counts,
  actual mapped maximum width, bounded camera display values, default point and
  camera values, the native full-camera inequality boolean, and calibration
  required/start-stage/mode. It contains no source paths or complete-config hash.

The shared standard-C++ analyzer and JSON-GLib protocol have no Qt or GPU
initialization dependency. Qt converts native strings at its boundary. Native
width aliases and layer ranks resolve before context emission. Reading context
never reloads a current preference file, replays configuration, changes settings,
or provisions a model. Multiple simultaneous application instances are outside
this first diagnosis protocol; malformed, ambiguous or missing context leaves the
original processing failure available without a synthesized replacement.

One invocation retains evidence and solve/restart outcome across preparation
passes. Each cause retains its context generation; evidence from different
generations cannot combine into a pre-stitch input-pool OOM. Evidence preceding
its context remains unbound even if a context arrives later; its result uses
cause generation zero without configuration-specific advice. `calibration`
completion means the solve is ready. Native `playback-restart` completion and
failure are separate outcomes: a failed restart still needs diagnosis after a
successful solve. Successful solve and restart prevent an unrelated later output
failure from reopening the calibration failure dialog. The returned
`applicability` is `calibration`, `playback-restart`, `runtime`, or `none`.

Qt uses that scoped verdict before synthesizing a calibration failure at process
exit. A completed solve with an unconfirmed restart closes progress without
marking the saved calibration failed or inferring that playback restarted. The
pending restart still fences successful completion and output publication.
Explicit native solve/restart failures and already-reported local save/ownership
errors remain failures; cancellation closes progress and retains saved state.

An invocation can end with no verdict of its own: before its context record, as
when the cameras of a recording cannot be synchronized and configuration fails,
or after a record the session rejected. `Session::has_verdict()` says which, and
`TerminalApplicability()` in `stitching/CalibrationFailureProtocol` is the one
rule for it: the analysis stands when there is a verdict; without one, a launch
whose owner had a calibration still to finish has failed that calibration, and
any other launch keeps the analysis, which names none. Qt gives the rule its
pending state. The helper gives it the supervisor's launch statement (below),
less a calibration whose solve and playback restart the log shows complete,
which is when Qt drops its pending state. The text is the same analysis on
both: no context, so "Native launch context unavailable", and the cause the
runner printed. Qt marks the stage its launch started at as failed; the web
marks the first stage.

The desktop's dialog shows the analysis below its headline in a view that
scrolls, with the stage rows and the buttons outside it. A layout gives a
word-wrapped label one line for each of its line breaks and the label draws no
further: the analysis of a real failed solve, 1,261 characters in 24 lines, had
a label of 458 by 408 pixels and lost its end. The window now gives the view
the height the wrapped text needs at its width, up to what the screen's
available area leaves beside the rest of the dialog, and sizes the dialog to
its content: exactly for a failure, only ever larger while a running
calibration's captions change. A failed dialog that would leave the screen
where it is, is hidden before it grows and shown again, because a compositor
places windows itself and ignores a program's move; where a move works, the
dialog is brought back inside the available area. The browser's dialog has the
same shape: only its text scrolls, and its rows and OK stay in view.

Failure stage recognition covers native substeps as well as the visible progress
rows, including Hugin's `projection` and selected-frame `materialize`. An emitted
projection failure therefore names projection even after optimizer completion;
the main progress row layout is unchanged.

Only after the original descendants, bridge helpers and log writers stop may the
supervisor copy the pinned complete original log into a fresh private diagnosis
root. Managed runs' original log is `work/game/runs/<native_run_id>/pipeline.log`;
`native.log` is a tail and cannot establish evidence ordering. The helper root
contains an empty `game` directory, its own request/receipts, and `pipeline.log`.
It must never be the original run's operation root or game directory.

The exact operation payload has `version: 1`, `binding`, `terminal`, and `log`,
and may have `launch`. `launch` is `{"calibration_pending": <boolean>}`: the
supervisor's record of whether the launch it admitted still had a calibration
to make, which is what the desktop keeps as its pending state. A helper that
accepts it advertises `calibration-failure-launch-v1`. With it the helper reads
a log to its end after a rejected record, as Qt does, and answers for a launch
without a verdict by the rule above; such an answer has cause generation zero,
no context-record hash and, when the runner ended before its scope record, an
empty invocation. Without a pending calibration, or without `launch`, a log
that has no verdict still has no diagnosis.
Binding contains `parent_run_id`, `native_run_id`, `binding_token`,
`deployment_digest`, `supervisor_request_sha256`, `admission_digest`, and
`workflow` (null for the initial main-Studio integration). Terminal contains the
original `returncode`, `message`, and `cancelled: false`. The supervisor's
`returncode` is its runner's exit status, the signal that ended the runner,
negated, or -1 when it observed neither; `message` is empty unless the
supervisor itself has a cause to name. The runner is the process guard, in
the window and under the runtime worker alike, and the guard's exit status
carries a signal that ended the pipeline as 128 plus its number; the negated
form reaches the helper from a local run only. For a calibration that was still owed
(a verdict of `calibration` or `playback-restart`) and an empty message, the
helper tells the analysis how the runner ended, in the sentence the desktop
window uses for its own process (`failure::EndedBeforeFinished`): "The
calibration process ended before it finished (exit 137, normal exit)." for an
exit status from 1 to 255, "(exit 9, crashed)" for a signal. It makes no
sentence of -1 or of any other number, and the analysis keeps the sentence as
the reported cause only where the output names nothing better. Log contains
`path: "pipeline.log"`, `size`, `sha256`, `complete: true`, and
`original_identity` with decimal-string device/inode/size/mtime_ns/ctime_ns.
The ordinary operation receipt binds the request hash and one
`operation-data.json` artifact. Its result echoes the binding/log and returns
native invocation, cause generation, context-record hash, separate solve/restart
outcomes, applicability, category, stage, configuration, reported cause,
explanation, action, six recent diagnostics, rejection counts and rendered text.

The helper rejects linked/nonregular/replaced inputs, incomplete logs, logs above
16 MiB, protocol records above 4 KiB, and more than 32 configuration
generations. A line above 64 KiB that is no protocol record and holds no NUL is
passed over, by the session the desktop window gives the same output to
(`failure::Session::Record`): it is neither a record nor evidence, and the log
is diagnosed as it is without that line. Such a line is compared with the two
records' prefixes and searched for a NUL; it is not copied, parsed or kept. The
pipeline answers its operator on the output the analysis reads, and those
answers can be such lines: the reply to a graph read, which the browser page
and the desktop's Pipeline tab ask for by themselves in every session, is one
line. In a web run it is 76,461 bytes for a Program pipeline with a preview
peer (53,796 without the peer, 26,779 for a calibration stage), and it grows
with the pipeline; the reply of a desktop launch's own pipeline was not
measured. No line the analysis acts on is that long. Until December 28, 2026
the helper refused the whole log for such a line, so a Program run that failed
once its graph had been read had no diagnosis, and the service, which keeps a
solved calibration on the verdict, kept none; a window whose session was given
such a line had no verdict for the rest of the launch.

The session still refuses, for good, a NUL in a line of any length and a
record's prefix on a line above the record's bound, whatever the line's length.
The line it refuses is copied before it is judged, also when it is above
64 KiB; after a refusal a line above 64 KiB is neither copied nor read. What
the helper makes of a refused line is its rule for any log without a verdict,
whatever the line's length: for a launch that is not stated to have had a
calibration to make the operation fails, with a receipt that says so and no
result; for one that had, the log is read to its end and answered without a
verdict. Two logs are therefore answered that the helper's own length check
refused whole. One is the log of a launch that had a calibration to make, in
which a line the session refuses is also above 64 KiB: where its solve
completed the answer says so, with no context, and the service asks its
completion validator on that answer, as it does when the refused line is
short. The other is a log with a line of exactly 65,536 bytes that ends with a
carriage return and a line feed: the helper's check counted the return, the
session does not, and the line is read.
The supervisor additionally bounds runtime and
output, verifies the exact deployed helper and receipt, and proves helper
retirement. Helper failure preserves the original failure; uncertain retirement
retains recovery ownership. The service commits a redacted diagnosis, including
an authoritative non-applicable verdict, in its locked terminal transaction
before cleanup. Cancellation wins. HTTP reads are cache-only and never invoke
native work. Distributed experiment diagnosis and AMD context emission remain
outside this initial NVIDIA main-Studio qualification.

Retained experiment materialization checks the exact pending or completed
invalidation owner and native selected-frame bundle before reuse. This lets a
completed serial candidate feed a later distributed batch without rerunning a
pending-only calibration transaction. Missing or changed inputs still fail;
ordinary solves continue to require pending invalidation ownership.


### Standalone source camera playback

`source-camera-preview-v1` exposes `SourceCameraPlayer` without a native window,
stitching, calibration, inference or a Program graph. The outer web service owns
one Slurm allocation and one selected camera playlist. Runtime inputs bind owned
immutable uploads by their authorized absolute names and portable inode/size/time
metadata; the adapter pins every descriptor and adds the compute-local device
identity before decoding. Shared mounts must preserve those inode/time semantics.
No full-file copy or hash is needed on every Play.

The optional headless output keeps video in NVMM, converts/scales it on the GPU,
and sends the baseline H.264 preview plus Opus audio through the existing exact
frame receipt transport. Source and transport graphs use the same system clock;
PCM timestamps translate their base times. Bounded silence keeps actual Opus caps
available for SDP during paused opens. This does not advance source time.
The default Qt renderer/audio path remains selected when no output is supplied.

`HSTREAM_SOURCE_CAMERA` session/state events identify run, topology and operation.
One typed stdin command at a time supports play, pause and seek. State precedes
its matching acknowledgment, after the graph settles. Chapter changes and HEVC
decoder resets advance presentation operations; browser peer renewal discards
queued media before Resume/Seek. The supervisor owns client expiry, Stop,
process retirement and signaling leases. Browser closure alone is not stop proof.
The events go through the same `hm::web::WriteRecord` as the authored reel's
records ("Live authored reel" above), for another reason. The player has no
thread of its own and opens its decoder inside calls of the thread that
publishes, and the session's signaling thread prints its one line while that
thread waits for it, before the first event: the SDK's lines and the signaling
line stand between events and not inside one. But an event that starts no
line of its own can begin inside a diagnostic that another thread is writing;
the supervisor passes over a line that does not begin with the name, and a
lost acknowledgment is a command that times out. That is read from the
sources; no run has shown it.

This browser transport uses the existing NVIDIA encoder/preview implementation.
AMD browser output and Jetson web-adapter builds remain unqualified; a profile
must advertise this operation only on nodes tested with its exact runtime.
