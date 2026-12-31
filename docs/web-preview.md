# WebRTC preview lifecycle

Seek admission retires the browser signaling server and preview status sources
on the main context before starting graph reconstruction. Soup's connection and
server sources must not race that context from the reconstruction worker. The
worker still owns native gate and pipeline teardown; its repeated signaling
retirement is inert. A replacement graph publishes a fresh preview generation.

Monitor-only browser seeks with source-linked audio now use the same source
replacement path as Qt. They retain stitching, inference and tracking resources,
close the preview gates, and retire only the exact source bridges after the old
decoders stop. The small preview encoder resets while replacement sources and
audio start their new epoch, and that reset closes the encoder's device
(`WebPreviewTarget::ResetMediaEpoch`, with the target below). A new topology
and observer fence all prior frame receipts. Signaling resumes on the main
context before playback is published.
Unsupported source/audio layouts keep the full reconstruction path. Public-site
latency and audio continuity qualification of this retained path is pending.

The remaining work to share Qt's selectable preview routes and playback controls
with the browser is described in [web-preview-parity-design.md](web-preview-parity-design.md).
The route activation owner is shared native code. An explicit private
`--web-preview-run-id=<UUID>` now installs selectable native routes and the
presentation contract; ordinary `WEBRTC` launches retain the static output.
This opt-in is not full Qt workflow parity: archived replay-mask ownership and
audio/seek timeline qualification remain unfinished.

Completed Stitching Calibration playback shares Program's private browser seek
admission. The native capability still requires one file-based pipeline with only
the owned WebRTC preview; archives, other network outputs, active telemetry and
active calibration work reject seeks. The browser must wait for the native
capability and timeline, and confirm the replacement generation with an exact
decoded frame. The October 28 paired DeepStream 9.1 calibration tests passed
forward/backward seeking, Pause with a queued seek, Resume with advancing
frames, and graceful Stop. This qualifies that saved-calibration workflow;
audio timing and the other playback paths remain separate checks.

Normal-speed selectable preview now binds video headers and the raw Opus input
through the shared `common/PacedPlayback` source-interval mapping. This owner is
also installed when the browser is the only audio consumer; a physical monitor
is optional. A slow completed video interval delays its matching PCM. The
transport inserts bounded chunks of silence for positive presentation gaps,
then emits every original sample once in source order on a continuous encoded
timeline. Source and archive headers remain unchanged, and video stays on the
GPU. Bounds come from `runtime.local_playback`; unpaced playback retains its
existing path. Pipeline pause uses the ordinary system-clock base adjustment
when no physical audio device owns the clock.

Seek preroll reserves one shared playback epoch until the first accepted video
interval. Repeated segments and audio flushes before that interval retain the
reservation. Previously, committing it on SEGMENT could leave the retained Qt
Stitched sink using an old epoch: every new preview frame was dropped while
processing continued. Video and PCM still use their own SEGMENT-bound epoch;
later flushes after recorded video invalidate that epoch normally. Portable
pacing regressions cover both event orderings, rejected intervals and stale PCM.
Paired playback tests must additionally check that displayed frames advance.

Qt retains Render, preview-tab and diagnostic-overlay edits while its native
process pause is preparing, SIGSTOP-paused or waiting for Resume confirmation.
Render off hides the local native windows immediately. After the matching
Resume acknowledgement, Qt sends only the latest audio, route and overlay
choices for that run. Overlay replies sent before Pause still update confirmed
backend state without replacing the retained checkbox draft. Readiness from a
route superseded by an unsent choice cannot remap its hidden native target.
Closing a preview gate before the paced graph resumes
would block its command thread behind a sink's PAUSED preroll. Stop and run
retirement discard retained commands; confirmed cooperative backend pauses
keep their existing command handling. The browser already retains route and
overlay edits until native PLAYING confirmation. CPU tests cover both command
orderings; displayed-frame and A/V qualification remain separate.

Qt also retains its PAUSED state and queued seek until that matching Resume
acknowledgement. Sending SIGCONT or writing the command is not confirmation.
The latest queued seek runs once after confirmation; progress-rate sampling
resets after that seek completes, or immediately when no seek is queued. A
cancelled, unacknowledged Pause does not reset progress when its rollback Resume
is acknowledged. Stop retires pending acknowledgements in both the native and
cooperative backend paths. This matches the browser's existing correlated
PLAYING confirmation without changing its signaling or playback commands.

Program's shared camera-control registry includes the referee and goalie filters
for Qt and browser runtime batches. Reset Controls must publish their explicit
boolean values together with motion changes; missing registry entries previously
rejected the entire reset. Required defaults remain in the baseline. Initial
readback uses the materialized native tracker, preserving a selected tracker's
precedence over canonical settings. Retained live values survive graph
reconstruction. These role
filters stay out of Camera Experiments because its recordings lack role metadata.
Live AMD camera mutations remain a separate gap in `docs/amd-gpu.md`.

External Qt timing diagnostics may read `hm::gpu_preview::presented_frame` from an
exactly identified, unstripped executable. The existing getter returns only the last
presented generation and PTS under the renderer mutex; it reads no pixels and
does no I/O. Its x86 definition is retained through compiler and linker elimination
even when ordinary playback has no direct caller. Diagnostics must still bind
the executable identity and measure polling/lock uncertainty. Symbol retention
adds no sampling or work to normal playback and does not itself qualify timing.

Private PCM queues reject downstream allocation queries before queueing them,
so upstream converters use their ordinary CPU allocator. A serialized query
cannot wait behind a PCM packet whose mapping needs the same producer's next
audio or video input. This does not change buffer/event ordering or mapping
history. The earlier WebRTC tee queue is also nonleaky for private normal-speed
preview, so mapper backpressure cannot discard source samples there.

The CPU transport regression checks steady playback, sustained slow video, a
250 ms stall and cooperative pause/resume. It compares every unique source
sample with the selected frame's exact presentation time, checks original PCM
headers and continuous transport timestamps, and bounds alignment to one audio
sample. Each selection has a separate cancellation token. Route changes and
Stop retire that token and wake its mapper before either native gate barrier,
including when a paused drain has filled the ingress queue. Shared audio keeps
its epoch and pending PCM. The real-isolation-gate regression checks paused
switching, same-route rearm, Render off/on and Stop, rejects stale cancellation,
and verifies fresh frame identity plus pending PCM after retirement. Separate
selector and history tests cover operation fencing and shared cancellation.
The allocation regression issues a real serialized query while PCM waits for a
missing video interval, requires the query to return before that interval, then
checks every retained sample without cancelling or resetting the mapper.
The prior authenticated c5 run measured increasing
audio lead because arrival-time video timestamps advanced faster than unchanged
PCM. Actual decoded browser and independent monitor measurements must be rerun
with the shared mapping before claiming that drift resolved. Restarted playback,
seek epochs, route switching and AMD browser preview remain separate hardware
qualification requirements.

Live Rotation uses `@web-rotation-controls` and its `-query` counterpart, with
the same four integer control IDs, linked-angle rules and NONA leveling
suppression as Qt. Requests bind run, stage, topology and an increasing decimal
request ID. `HSTREAM_WEB_ROTATION_CONTROLS` replies retain mutation ownership
through `authorizing`, `applying`, `committing` and `rolling-back`; only settled
`state`/`applied` replies carry an operation. `fixedEdgeSuppressed` reports the
native enabled state. An ambiguous property or durable commit failure returns
`retire-required` with null controls and operation, then stops the graph before
the process-owned disk authorization is retired.

Qt and this adapter use `LiveRotationConfigOwner`'s serial disk worker. Stop,
pause and supersession cannot let a late authorization overtake rollback or a
new run. Program admission compares the producer's exact stitched authorization
and, after fixed-angle edits, exact crop float metadata. Stitched compares the
authorization; source routes retain their unchanged pixels. The cropper publishes
its applied transform on every owned Program frame, including when all player
drawing and diagnostic overlays are off. The check runs
inside the selected stream's flow mutex before frame identity assignment, so a
frame admitted under an old setting cannot receive the new operation. Video
remains on the GPU. These native ownership/admission tests do not qualify AMD
browser presentation or replace real decoded-frame workflow comparisons.

Timed rink masks retain their original unrotated, ungraded panorama in
`rink-mask-input/<manifest-sha256>/`. The immutable manifest binds the logical
Hugin generation and content fingerprint, selected recording time, original
camera samples and encoded-payload checksum. `rink.mask_frame.input_id` is
adopted with the mask/provenance transaction; the large TIFF stays outside its
rollback snapshot. Private copies preserve manifest bytes and historical source
paths. Failed or cancelled publication preserves the previous reference.
Adopting a reference prunes the bundles it replaces, except any that another
producer or reader still leases. The lease probe takes an exclusive lock, for
which NFS wants a descriptor open for writing, and it is released before the
bundle is removed because NFS keeps an unlinked file in its directory while it
is open; with a read-only probe nothing was ever pruned on NFS, so a game
there holds its earlier inputs until its next mask is published.

The selected-time preparation pass captures one panorama, a band of rows of at
most 64 MiB per GPU copy: RGBA8, or exact half4 encodings before rotation and
tone conversion. The TIFF keeps one Adobe Deflate strip per row, which is what
every build with the store checks and reads; the rows of a band are compressed
at the fastest level on up to eight threads, and the bytes do not depend on
how many.
Live rotation reloads that original and uses the existing GPU rotation and
calibration conversion before inference. Repeated angles never resample an
already rotated mask. This requires one D2H capture per retained input generation
and one bounded H2D reload per mask regeneration; steady-state video stays on
the GPU. The half4 path reuses the completed live frame's blend workspace after
its output conversion; RGBA8 uses a separate calibration canvas. Required
`stitching.rink_mask_input` limits come from the shared baseline. Capture/reload
logs report raw bytes, TIFF bytes and elapsed milliseconds; inference/publication
has a separate timing, and `HSTREAM_TIMING` records split both
(`docs/calibration-wall-time.md`). Legacy timed masks without valid retained input enter
the existing selected-time preparation pass before normal playback. Runs that
do not need a rink mask skip this work. Superseded publication drops output
batches until a valid mask owns the advertised generation. Property acknowledgments
retain their existing transaction timing; browser admission still requires a
fresh matching frame. Full-size paired Qt/browser and hardware qualification
must verify regeneration latency, cancellation and repeated-angle presentation.

A rink mask the stitcher makes for a live rotation is no calibration, and the
stitcher announces none. A stitcher that holds a calibration run generation, or
that configured the stitching in its run, has a calibration of its own until it
has reported that calibration complete. Any other stitcher is playing, and for
a mask it makes for a frame that carries a live rotation's authorization it
prints none of `HSTREAM_CALIBRATION stage=rink-mask status=started`,
`stage=rink-mask status=complete` and `stage=calibration status=complete`, and
posts no `hstream-stitching-calibration-complete` message. Its own lines say
what was made: `Rink-mask input reload:` for a mask of a selected time,
`Rink-mask inference/publication: elapsed-ms=N status=OK` once the mask is
published, and the `HSTREAM_TIMING scope=calibration` records of the steps. A
mask that fails prints `stage=calibration status=failed` wherever it ends,
with no start record before it: at the game's settings, at the artifacts, at
the input a preparation pass kept, at the copy to the GPU and at the
publication. Two returns are left as they were, inside a preparation pass's
capture, which only the pass guards: on NVIDIA an epoch set between a
preparation pass's completion and its teardown would bring a rotation's mask
to them, and a failure there prints neither record. A mask that is cancelled
prints no record, and neither does one
whose publication a newer rotation superseded: the stitcher's own
`Field-mask publication superseded` line says that, and the mask is tried
again. A stitcher with a calibration of its own announces that
calibration's mask as before, also where it is turned during its calibration:
its application waits for that completion. So does a playing stitcher whose
frame carries no authorization. A stitcher that has reported its calibration
complete and plays on, as the one of an unpaced NVIDIA launch at time zero
does, makes a rotation's mask at a later turn like any other.

Stitchers before that one announced a rotation's mask with the records of a
launch's calibration: `stage=rink-mask status=started`, then, for the first
mask a stitcher made, `stage=rink-mask status=complete` and
`stage=calibration status=complete`. A later rotation that the same stitcher
took printed the start alone, because a stitcher reports one completion; a
seek that rebuilt the pipeline brought a new stitcher, which reported its
first mask's completion again. Neither application restarted playback for
such a mask, so no `stage=playback-restart` record followed: the NVIDIA
application dropped the completion of a stitcher that holds no calibration
run generation as stale. A reader that keeps a dialog up for a started stage,
or waits for a restart after `calibration complete`, must not do so for a
rotation of its own, and a browser can be served by a native build from before
the change. Three readers take these records, and two have a rule for them,
which stays.

The two rules do two things today. They are the guard against a runner built
before the change, whose stitcher announces the mask. And they are what leaves
the stitching library's notice to the rotation under a runner built after it:
on an NVIDIA GPU without room for the rink model that notice is a
`stage=rink-mask status=started` record inside a rotation's mask (below).
Either rule can go only when both are gone: no native build from before the
change can be that reader's runner any more (the desktop launches the CLI of
its own build; the browser is served by whatever native is deployed), and the
library's notice no longer prints a record of a calibration's stage during a
rotation's mask.

The desktop leaves a `started` or `complete` record of the two stages to the
rotation it sent, and claims a `failed` one at the rink-mask stage, whether a
start came before it or not (`docs/hstream-ui-e2e-testing.md`). With what the
stitcher prints now it has nothing to leave: nothing is claimed, no progress
window opens and Stop offers publication. It also writes nothing: its line
`the pipeline is making the turned output's rink mask` was written at the
start record, so with this stitcher the operator is told nothing while the
picture stands for the mask. From the window's line that the stitcher has its
epoch to the stitcher's line that the mask is made, that was 3.7 to 4.0 s on
the RTX 4090, 12.8 s on the Jetson Orin, 8.4 to 9.9 s on the Radeon 780M and
15.2 to 15.7 s on the RX 9060 XT in the desktop case's runs of December 24,
2026. The runtime log has the stitcher's own lines. A record of the rotation's own, under another name than
a calibration's, would bring a line back in both interfaces; none is built.

HockeyMONWeb's supervisor reads the records itself, in
`stream/interactive.py`, and turned an earlier stitcher's into calibration
progress: a first rotation in a run that had not restarted before left the
page's dialog at "Restarting playback", and a second one left it at the ice
surface, until the run ended. https://github.com/cjolivier01/HockeyMONWeb/pull/252 gave the
supervisor the desktop's rule for a rotation of the page's
(`rotation_applied`): it opens no progress for them and reads a `failed` one
as the rink-mask stage's. With what the stitcher prints now only the last has
a record to read.

The failure analyzer (`stitching/CalibrationFailure`) has no rule and cannot
have one: only the stitcher knows which start belongs to a rotation. It keeps
a `rink-mask started` that no completion follows. In an earlier stitcher's log
that is every mask after a stitcher's first and a first one that is cut short,
so a run that ended failed after such a record, whatever made it fail, was a
failed calibration at "Find the ice surface" to the analyzer. The window
reports a calibration's failure only for one it has claimed; the web
supervisor runs the analyzer over the whole log of an interactive run that
ends failed and was not cancelled, and the page reported that verdict. With
what the stitcher prints now a run that was turned, once or more, has no such
record: the analyzer reads no calibration in it, and a later failure of the
run is reported with none, by both interfaces. A rotation's mask that fails is
a failed calibration to the analyzer under either stitcher, because the
stitcher prints the failure wherever such a mask ends. What each reader then
shows differs in one word. The window marks its "Find the ice surface" row
failed and the supervisor marks the same stage. The analyzer's text, which
the window shows beside that row and the page shows as its verdict, begins
`Failed stage: calibration`: without a start record the analyzer has no stage
to name, and the context of a launch that plays names none. The window hands
the analyzer its own stage only for a runner that sent no launch context, and
then the text names the rink mask too.

One record of the rink-mask stage can still come during a rotation's mask on
an NVIDIA GPU. Where the GPU has no room for the rink model, the stitching
library says that the model runs on the CPU with `HSTREAM_CALIBRATION
stage=rink-mask status=started message=GPU memory exhausted; finding the ice
surface on CPU (may take longer)`, from inside the mask's inference
(`create_field_mask`). The stitcher does not print it and cannot withhold it.
The window's and the supervisor's rules leave it to the rotation, and the
analyzer keeps it as it kept an earlier stitcher's start. A ROCm build runs
the rink model on the CPU from the start and prints no such notice.

`PreviewRouteOwner` owns logical route selection and its operation generation.
The desktop CLI registers its existing gates and renderer callbacks, retaining
the legacy `HSTREAM_PREVIEW` acknowledgments. Selection closes ingress before
waiting at the drain barrier, quiesces the old consumer, enables immutable
metadata, then opens the new drain and ingress. Same-channel recovery only
re-arms readiness; it must not wait behind first-frame negotiation. Retiring a
graph forgets borrowed route callbacks before destroying their native objects.

The owner is independent of XIDs and GPU APIs. Its typed request additionally
binds a run, stage, topology, request ID and operation generation, with validation
before mutation. Qt uses `--ui-preview-windows`; the private browser path uses
the same native taps and gates without XIDs. `preview_route_owner_test`
exercises the owner without a display, including an in-flight drain barrier;
`hm_gpu_preview_test` retains the actual GStreamer gate/failure tests.

`hstream-cli/WebPreviewSession.*` prepares one target before graph construction.
The selected WEBRTC sink slot adopts its bin and stable endpoint, so audio can
attach its existing Opus/RTP track before signaling starts. The sink builder
does not create the old video encoder, a duplicate Program branch, or a fake
fallback for that slot. After graph construction, the session attaches Program,
Stitched and available source branches, chooses the initial route and starts
signaling. Teardown retires signaling, closes every route gate, stops/disposes
the native graph, then releases the target. Calibration reconstruction creates
a fresh target and topology; local seeking remains rejected for WEBRTC outputs.

The launch requires exactly one untiled native context and one non-demux
WEBRTC sink on source 0, with an explicit signaling port. It cannot share Qt
window targets or offline sampling. `configs/baseline.yaml` owns every new
`web_preview` budget and initial selection. Shared `preview_reference` dimensions
size the Qt GPU rendering surfaces and browser overlay coordinate extent; neither
interface supplies independent geometry defaults. The hardware encoder requires
at least eight conversion-pool buffers to avoid startup starvation; the native
configuration rejects smaller pools and bounds total surface memory.
The resolved browser receipt limits
are sent with the capability; the outer service must not supply independent
defaults or enable this launch before its own deployment qualification.

After the matching inspector session has been published, stdout emits:

```text
HSTREAM_PREVIEW_PRESENTATION {"version":1,"run":"UUID","stage":0,"topology":"1","operation":"1","channel":"program","channels":["program","stitched","source0","source1"],"overlays":{"generation":"0","players":false,"play":false,"rink":false},"width":1600,"height":900,"seek":false,"receiptLimits":{"maxFrames":512,"maxAgeMs":3000}}
```

`channels` contains only installed routes. Width/height are even and bounded
by 3840×2160; source indices are 0..127. The supervisor sends:

```text
@preview-route {"version":1,"run":"UUID","stage":0,"topology":"1","requestId":"1234","operation":"2","channel":"stitched"}
```

The `HSTREAM_PREVIEW_ROUTE` JSON reply echoes the request identity, operation
and channel, with `status` (`activated`, `deactivated`, `unavailable`, `stale`
or `failed`) and `reason`. Topology/operation are exact decimal strings;
request IDs contain at most 64 ASCII token characters. No route changes on a
wrong run/stage/topology or an older operation. An activation acknowledgment
does not establish browser presentation: the existing `preview-frames` /
`preview-presented` exchange must match an actual decoded callback and receiver
RTP timestamp/SSRC before uncovering the video.

An authenticated local HockeyMONWeb run qualified this path against native
`9b43282a` and web `292ed06`: Program, Stitched, both source routes, Render
off/on, rapid tab changes, peer replacement and normal Stop passed. Native
counters reported 102 presented frames, zero rejected presentations and zero
probe failures. This used the production browser, authenticated signaling
gateway, Slurm supervisor and original camera media. Calibration inputs/maps
were reused after a precision change; their bytes and timestamps stayed the
same and no dependency invalidation ran. Audio synchronization, seek, calibration
reconstruction remain separate qualifications. Live diagnostics have their own
comparison described below; the earlier authenticated route run did not test them.

`RouteAttachment` in `PreviewRouteGraph.*` separates graph attachment from the
consumer. The current Qt path uses its existing Program output tee, inserts a
tracked Stitched tee after the selected tracking/analytics producer, uses the
calibration stitcher's output tee, and replaces each source's original fake
sink while retaining its queue and tee request pad. It does not add a second
Program tee or move processing, archive or overlay-producer stages.

Attachment is a transaction while the tap's parent is stopped: new nodes,
links, requested pads and any cross-bin ghost pads remain provisional until
configuration and route-callback publication succeed. Failure restores the
original tracked/source links and source queue settings, then removes partial
nodes/pads. Committed objects belong to their graph parents; owners still
retire borrowed route callbacks before destroying/replacing those parents.
The same factory accepts an external shared-target sink pad and bridges only
the necessary ancestors. Calibration uses runtime-only `preview_tap_only` to
request the existing stitcher output tee without allocating a Qt sink there;
legacy standalone YAML `ui-preview` continues to construct its own renderer.
CPU tests cover commit, rejected publication, broken consumer links, source
queue/pad identity, archive preservation and nested shared-target rollback.
Moving the final source drain also refreshes ancestor sink flags: already-parented
GStreamer bins otherwise retain a phantom EOS sink. A CPU graph test requires
actual pipeline EOS after that nested source replacement.
The NVIDIA hardware fixture exercises the same factory with shared-target
Program/source switches and natural EOF. Real Qt checks cover Program,
paused Stitched selection, source-only seek, Render off during seek, restart
and Program reactivation. The calibration-only tap still needs its own runtime
check; these attachment tests do not qualify AMD consumers.

`SelectedPreviewStream` isolates inactive route events, preserves original NVMM
memory and source-buffer pool ownership, and assigns a monotonic presentation
clock without changing source PTS. It admits frames only while its current and
target states are PLAYING. Non-live preroll can arrive between clock assignment
and playback base-time assignment; accepting that clock would seed the timeline
with absolute uptime and leave subsequent frames in one GPU sampling slot.
Paused inputs likewise cannot advance the timeline. The CPU regression covers
that startup interval, pause/resume and a paused route replacement with backwards
source PTS. `PreviewGpuSurface` bounds cadence and pool
ownership, fits differing source shapes into one GPU RGBA canvas, and lends only
that owned surface to a painter. After fitting, `OpaqueVideoCanvas` clears bars
and forces alpha255 in one shared CUDA/HIP pass, replacing the preceding memset.
Qt displays RGB video without source transparency; preserving alpha0 panorama
corners would make a later translucent watermark incorrectly become full red.
Only the owned canvas changes, and source/archive alpha remains untouched.
All dimensions, rates and pool sizes must be
passed explicitly; no new default set is defined by these APIs. Its GPU fixture
uses CPU patterns only at source creation, then keeps raw frames on the GPU
through conversion and hardware encoding. It verifies route changes, Render off,
native metadata, source PTS, owned surface separation and pool exhaustion without
stalling source progress. Bounded test-only readbacks check cleared bars, opaque
owned pixels and unchanged alpha0 source pixels. `opaque_video_canvas_test` also
checks partial-alpha inputs, RGB/pitch preservation, invalid geometry and the
transparent-corner overlay blend. Its 100-frame 1080p GPU timing on 2026-10-25
was 0.0045 ms/frame on NVIDIA and 0.0400 ms/frame on AMD; these are primitive
measurements, not end-to-end browser latency.
`PreviewTransportFrames` separately bounds frame/encoded/RTP identity and fences
route and peer epochs. The opt-in session connects them to native headless
routes; authenticated gateway and browser deployment require their separate
behavior gate. Shared overlay preparation alone does not implement every Qt layer.

`PreviewOverlayPainter` now consumes that immutable scene on an owned RGBA
video subimage. It maps analytics/glyphs from their source coordinate extent,
draws native diagnostic paths through the shared Qt GL pass, samples a
generation/canvas-bound rink mask using the native inverse Program transform,
and draws the Stitched watermark last with the desktop converter's negotiated
dimensions. Optional overlay capacity cannot suppress the required watermark.
Static masks upload once per immutable asset; video never returns to the CPU.
The CUDA/HIP mask kernel uses bilinear sampling and a transparent border, with
work confined to the destination video rectangle. Test-only readback compares
these passes against Qt's unchanged OpenGL rendering (maximum channel error 2
for analytics and 1 for mask RGB), including rotated/cropped masks and extreme
panorama coordinate extents.

The opt-in route painter draws analytics and the Stitched watermark on the
owned subimage, using the actual source CAPS and desktop reference dimensions.
Player boxes, Play tracking and Rink mask use the same immutable scene builder
and producer-selection transaction as Qt. The three startup values come from
required `preview_overlays.players/play/rink` settings. The explicit launcher
environment `HSTREAM_UI_PREVIEW_OVERLAYS=players,play,rink` replaces that selection;
an empty value disables all three, while an absent value preserves the resolved
baseline. Qt's top status bar reads the same settings and sends its explicit
selection on launch. AMD reads the same required settings; its default runner
still rejects the Play and Rink diagnostics, and the shared graph draws them,
except in a launch that plays there for the scoreboard's selector alone
([Desktop Program preview](amd-gpu.md#desktop-program-preview)).

Qt defers an overlay change made during startup, including Render-on, until
`HSTREAM_PREVIEW_RUNTIME status=ready`. It preserves the latest checkbox choices
without claiming success or starting an acknowledgment timeout early; readiness
starts the ordinary native transaction and timeout.

The private browser supervisor changes all three selections atomically:

```text
@preview-overlays {"version":1,"run":"UUID","stage":0,"topology":"1","requestId":"overlay-1","generation":"1","players":true,"play":false,"rink":true}
HSTREAM_PREVIEW_OVERLAY_STATE {"version":1,"run":"UUID","stage":0,"topology":"1","requestId":"overlay-1","generation":"1","status":"applied","reason":"","state":{"generation":"1","players":true,"play":false,"rink":true}}
@preview-overlays-query {"version":1,"run":"UUID","stage":0,"topology":"1","requestId":"query-1"}
HSTREAM_PREVIEW_OVERLAY_STATE {"version":1,"run":"UUID","stage":0,"topology":"1","requestId":"query-1","status":"state","reason":"","state":{"generation":"1","players":true,"play":false,"rink":true}}
```

Both commands require the exact run/stage/topology and a bounded request token.
Mutation generations are positive decimal uint64 strings, independent of route
operations; initial committed generation is `"0"`. The parser rejects extra,
missing, duplicate or mistyped fields. A stale session/generation returns
`stale`; an absent/stopped session returns `unavailable`; producer/readback
failure returns `failed`. Every correlated reply contains the complete last
committed `state`; failures never advance it. Queries do not mutate or replay
anything. Malformed commands have no correlated reply. The legacy unscoped
`set-preview-overlays` command is rejected in opted-in browser sessions.

Mask availability is a separate frame-derived event, independent of the selected
checkbox state:

```text
HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"version":1,"run":"UUID","stage":0,"topology":"1","operation":"2","channel":"stitched","generation":"1","artifact":"rink-mask","status":"unavailable","reason":"Rink mask overlay unavailable"}
```

The status is `ready` (empty reason) or `unavailable` (bounded display text).
Run/stage/topology, route operation/channel and overlay generation must all match
the current selection, with Rink mask enabled. Source/Render-off routes do not
carry this status. It describes the validated mask's availability to the painter;
it does not establish browser presentation. The native painter enqueues only
status transitions, retaining one pending event. A main-context timer drains it
after command acknowledgments and discards retired route/selection epochs.
Stop removes that timer before retiring the graph. Missing assets fail closed
and bounded retries can publish recovery without changing checkbox selection.
A matching readback query republishes the latest status after its full-state
reply, including while paused; this recovers a status discarded when the prior
mutation acknowledgment was lost. Replayed status keeps the same route and
selection fences and cannot revive a retired or disabled mask.

Qt and the browser register the same dsplaytracker producer or bounded fallback
snapshot probe. Route selection reconciles producer flags before opening gates;
source/Render-off routes stop optional snapshot production while retaining the
operator's selected flags. Only a successful producer transaction publishes the
browser painter's atomic three-flag snapshot. An applied selection acknowledges
configuration, not a displayed frame: masks still require the live frame's valid
crop, stitched canvas and calibration generation. The bounded saved PNG loader
runs under the same artifact ownership checks as Qt and retains immutable alpha
bytes per identity; retries use the existing bounded backoff. It reads only the
static mask, never video. The GPU painter validates that identity on every frame
and writes only the owned preview surface. Archived replay masks remain separate.

`PreviewOverlayGlPaths` is the unchanged desktop `GL_POLYGON`/`GL_LINE_*`
drawing pass. `GpuGlSurface` runs it in a private headless EGL compatibility
context on the selected CUDA/HIP device, preserving mixed fill/stroke order and
display-pixel line widths. Two RGBA textures flip GL/video row orientation with
GPU blits; two D2D transfers move only the owned preview subimage. No source or
archive surface is writable through this API. The textures total at most
64 MiB (8,388,608 pixels); a route-size change replaces the owner after the
caller completes the previous stream. Serialized producer threads may migrate;
concurrent/reentrant access is rejected, and the prior EGL/GLX context is restored.
Interop capability is checked before mask, analytics or watermark writes.
Unavailable interop returns `kInteropUnavailable`, with unchanged video and no
software fallback. Other GPU/GL failures retire the owner; its caller discards
the unpublished preview and completes the stream before destruction.

The NVIDIA GLX-versus-EGL oracle compares 3,720 paths across 60 scenes, including
clipped strokes of widths 1–8, filled paths, alpha/order, extreme panorama
coordinates and offset letterbox viewports: RGB matches byte-for-byte. A 1080p
100-frame measurement took 356 microseconds per shared-GL pass versus 33 for
the portable rounded-line compositor; the exact native path uses 16,588,800
texture bytes and copies that many device bytes per frame. These timings include
stream synchronization and no video readback. AMD compilation succeeds, but
`ripper`'s ROCm/Mesa stack rejects `hipGraphicsGLRegisterImage`; the expected
unavailable regression checks that video and every other overlay stay unchanged.
See `docs/amd-gpu.md` for this explicit runtime gap.

Live NVIDIA qualification compared Player boxes → Player boxes + Play tracking →
all three layers → all off on both Program and Stitched. Qt required complete live
acknowledgments and bounded framebuffer captures; Chromium required matching set
and query state plus new decoded-frame receipts before each capture. The browser
run also rejected stale topology/generation and the unscoped legacy command,
then switched source/off/on routes, replaced its peer and stopped cleanly:
153 native presented receipts, zero rejected receipts and zero probe failures.
The shared GPU painter oracle passed its native GL path, immutable-mask identity,
crop mapping and letterbox guard checks. The media captures are different source
frames, so they demonstrate live behavior and geometry, not frame-aligned lossy
encode equivalence. CPU protocol tests run on NVIDIA and AMD configurations;
x86/AMD CLI and Jetson CLI cross-builds pass. No Jetson runtime or AMD browser
consumer is qualified by these checks.

Archived replay-mask ownership and exhaustive encoded-browser overlay comparisons
remain unfinished. Live control/capture checks do not establish frame-aligned
lossy-encoder equality for arbitrary media. These pixel
and generation-fencing tests do not establish full browser preview parity.

`WebPreviewTarget` assembles those primitives into an independently owned bin:
one selected stream, bounded CUDA-device RGBA surfaces, GPU NV12 conversion,
hardware H.264 with B frames disabled, Annex-B access units, RTP, and a stable
`WebRtcEndpoint`. All dimensions, cadence, pools, metadata budgets, bitrate,
profile, tuning, payload and STUN settings are explicit constructor inputs.
Missing hardware elements fail construction; there is no software fallback.
The endpoint is borrowed through the target for the audio owner's later track
attachment. Its initial drain must exist before parenting the endpoint so the
target participates in its parent's EOS aggregation.

`PreviewTransportMonitor` owns bounded sender events and counters. Route off,
active-route removal and peer replacement retire delayed output immediately.
Events distinguish encoded access units from completed RTP frames; neither is a
browser presentation receipt. Streaming probes only queue metadata for polling,
with observable overflow; they do not call signaling or schedule work per frame.
The caller closes ingress/drain gates around route mutations and stops the
parent pipeline before destroying the target. A different active channel needs
a newer operation generation. The private opt-in session creates its signaling
adapter only after every native route is attached.

`WebPreviewTarget::ReplacePeer` and `DetachPeer` own compressed-output retirement;
callers must not reset or detach its borrowed endpoint directly. `PreviewRtpGate`
holds a barrier from RTP identity admission through the complete downstream
push. Replacement first closes that gate without waiting, then detaches/NULLs
the old endpoint to release downstream waits. Receipt history and the peer
generation retire before touching the endpoint. After accepted pushes return,
it also discards work admitted during teardown and constructs the new peer
under the barrier. Closing
raw ingress or clearing the identity ledger alone cannot protect a packet that
already passed admission but has not reached its destination.

The target opts into managed endpoint readiness: connection notifications close
the endpoint valves and request one coalesced readiness worker. That worker
drains the output barrier, retires every frame encoded before readiness, then
opens the endpoint and target together. A newly admitted IDR is required. This
also prevents a delta accepted before a same-peer disconnect from crossing a
reopened valve. Deferred requests carry both the peer identity and endpoint
connection revision; stale requests cannot reopen either gate. Legacy static
WebRTC outputs retain their automatic connection gating.

The target asks for that IDR through the encoder's one-shot `force-idr`
property, and refuses to build on an encoder without it. `nvv4l2h264enc` drops
GStreamer's force-key-unit events in both directions on x86 DeepStream 9.1.1
and 9.2, so a route or peer change used to wait for the periodic IDR: up to
`web_preview.idr_interval` frames, one second as shipped. The element declares
the property changeable only in NULL or READY and honours it while playing on
both versions; GStreamer does not enforce that flag, so a release that started
to would put the preview back to waiting for the periodic IDR, and the
hardware test below is what would show it.

The property does not key the submission it is set before. The encoder takes
the request when the next access unit leaves it, clears the property when it
has, and keys what is submitted after that; this is read from the timing
below and the property, not from the encoder's source. With the
encoder alone on an RTX 5090, twelve requests a case on each version, with
frames flowing and for the first frame after a pause: the property read back
false 0.9 to 1.3 ms after a submission (2.6 ms once); a second submission of
the same surface made as soon as it did was the IDR 48 times of 48, and 48 of
48 half a millisecond later; made back to back with the first it was a delta
48 of 48 and the frame after it was the IDR; made one millisecond after the
first by the clock alone it was the IDR 25 times of 48. A request therefore
used to cost the frame it was made with: that frame came out as a delta, which
a new peer or route cannot start from, and was dropped.

So the frame that needs the IDR is submitted twice (`TransportFrames::Carry`).
First ahead of itself, as its carrier: a second buffer header over the same
surface, by reference, one millisecond earlier in time, which the admission
probe chains into the encoder's pad. Then as itself, once the carrier's access
unit has come back and the property reads back false; that submission is the
IDR, about two milliseconds later than the frame would have gone in. The wait
is bounded by one frame interval and ends when the target stops. The ledger
judges both access units by the rules it had, so nothing depends on which of
the two the encoder keys. A carrier that comes back as a delta is dropped and
counted as nothing. A carrier that is kept while its frame is still held back
is the frame from then on, which is every stream's first frame, since an
encoder's first submission is a keyframe whatever it was asked. It is counted,
reported and presented under the frame's identity and under the RTP timestamp
of the access unit that was sent, which is how a page finds a frame's picture,
and the frame is not submitted again, so the encoder never predicts from a
picture nobody was sent. Where neither is keyed nothing is sent and the
recovery stands: the next frame may be the late IDR, and the second frame that
still needs one asks again. A recovery asks once. Every way of needing a
keyframe anew (a peer, a route, a closed endpoint, an overflow, a lost access
unit) has a number, and a request is made for a number, not for a frame. While
the endpoint is closed nothing asks, where every frame used to; the first
frame after it opens does. A carrier whose access unit comes back kept after
its frame was released, which takes an encoder slower than a frame interval,
is sent ahead of the frame and reported to nobody (`carriers_unlisted`). A
frame the ledger still lists that comes back as a delta after its keyframe was
asked for is a frame the request cost (`keyframe_misses`): one a request
before the carrier, none with it, and the count an encoder that stopped
answering in time would show. One order more counts there since requests are
not made twice: a recovery served by a request whose keyframe a newer peer or
route then retires loses its first frame (the spent request, below). A frame
that was in the encoder when its peer or
route went is rejected as it always was and is not one of them, since a
recovery clears the ledger.

Readiness retires what was admitted before it, so a frame admitted while a new
peer has not connected is lost when the peer does. At a page's Resume the gate
opens for the new peer 3 to 5 ms after the pipeline plays again (in the traced
sessions, where part of that is the trace's own printing) and the first frame
is admitted anywhere in the first frame interval. The admission probe
therefore waits for the gate before it admits (`rtp_gate_wait_open`): once for
each time the gate closes or the pipeline starts playing, for at most one
frame interval, beyond which a leaky route (the Program route's queue,
Camera's source) lets a source frame go and waiting saves nothing; a
Highlights reel's queue is not leaky, and there the wait holds the reel back
and drops nothing. A wait that ran out is not repeated until the gate has
been open, so a peer that never connects holds one frame and not each one. The
gate ends the wait when it stops or leaves PAUSED for READY: the encoder in
front of it is stopped after it and waits for the thread that admits.

A process pause, which a page's Pause sends, pauses the pipeline, and its
acknowledgment is what the page freezes its picture on. A frame's packets wait
in the peer's transport for the frame's time: webrtcbin puts a `clocksync` in
front of each track, and a frame is admitted about one interval before it is
due. A transport that is PAUSED does not send what it holds: the packet leaves
the `clocksync` at its time and stops at the sink behind it, which takes
nothing while it is PAUSED, and the packets after it wait in the `clocksync`
itself. The page renews its peer at Resume, so what the old peer's transport
held at the pause was never sent, and neither was a frame still in the encoder
behind it.
`WebPreviewTarget::BeginPause` and `FinishPause` bracket the pipeline's state
change (`PipelineApplication::pause_web_preview_transport`). `BeginPause`
locks the endpoint's state, so the pipeline pauses without it: the transport
goes on at the time it had and sends what was admitted, which the paused
encoder and payloader still deliver, and nothing new is admitted, because the
pipeline's own sinks have stopped the frames before the target. `FinishPause`
waits until no packet is being pushed and the ledger holds nothing that was
admitted (`rtp_gate_drain`), at most `kRtpGatePauseBound`, 250 ms, holds
whatever comes later through resume as before, and lets the endpoint follow
its pipeline to PAUSED. It then returns the bound after it began, or the bound
after the peer was last sent a packet where that is sooner, so a peer that was
sent nothing lately waits for nothing, as before. The acknowledgment follows
it, and what the peer was just sent is still in the receiver's playout delay;
250 ms after the pause is what the acknowledgment took before while frames
flowed, when `rtp_gate_pause_presented` waited that long for a push that could
not return. A Pause that caught no push in the transport was acknowledged at
once before (2 Pauses of 12 in one session without trace lines) and waits the
bound now, because its peer was sent a packet a moment earlier; at those two
the page had paused its element one status read sooner, about a quarter of a
second. The last packet leaves within a frame interval of the pause, so
the acknowledgment follows it by most of the bound: by 219 to 251 ms in the
sessions below. Measured once with the acknowledgment given as soon as the
transport had drained, 10 to 35 ms after the pause: the last picture was shown
71 to 94 ms after the acknowledgment, and the page lost nothing, because it
read the acknowledgment only 145 to 224 ms after it was given. The bound is
for a page that freezes sooner than that playout delay; shortening it belongs
with the page's confirmation. The endpoint's running time goes on for as long
as the drain takes and is set back to the pipeline's when it follows. A peer
that stays through the pause has then been sent a frame up to one interval
ahead of the paused position, at that frame's own time, and its sender
reports' relative clock repeats that interval when the pipeline plays again;
the mapping between RTP time and that clock does not change. That is read from
the endpoint's clock handling: the staying peer of
`web_preview_target_resume_test` is sent its next frame, and no test reads a
sender report across a pause that leaves the endpoint out
(`webrtc_sender_clock_test` pauses the endpoint with its pipeline). The page's
next peer starts its own.

A pause that took the endpoint along had one more effect. The push it left in
the paused transport held the gate's flow for as long as the pause lasted, so
nothing could be read past it: `rtp_gate_pause_presented` waited its bound and
named no frame, at the pause (12 pauses of 12 in the session before the
change) and for every exact request after it. That request is
`scoreboard-presented`, with which the browser's scoreboard layout editor asks
for the frame its page shows; the web service repeats it every quarter of a
second, and each attempt then waited 250 ms and failed. So the editor, opened
during a Pause that frames had been flowing into, had no frame: in two
sessions before the change native answered `status=failed` six and seven times
in the service's three seconds and the editor said that the displayed
scoreboard frame is unavailable. With the transport drained the gate names the
frame at once: in the same sequence after the change native answered once,
`status=ready`, 326 and 332 ms after the click, with the frame the page had
frozen on, the editor showed that frame, and a layout was chosen over it. The
desktop's editor reads the frame the pause itself publishes, which names no
receiver frame, and was not affected. A push that does stall through the whole
drain has had its bound by then, and `rtp_gate_pause_presented` does not give
it a second one.

Measured with Chrome on the sender's host, in sessions of twelve Pause/Resume
cycles of a Program preview (59.94 source frames a second, every second one
previewed: a preview frame is 33.4 ms; three shorter sessions have one, three
and three cycles). Before, the first frame the new peer
was sent was 100.1 ms of source after the last frame the old peer was sent in
eleven cycles and 116.8 ms in one, where the next preview frame is 33.4 ms
after it: two frames lost, one of them encoded before the Pause and never
packetized, and each Resume made two requests and two IDRs. That session's
build printed trace lines on the streaming thread, which is what gave the
second request its chance: without them the receiver decoded a second keyframe
among a new peer's first frames at 4 Resumes of 24. After, it is
33.4 ms, the next preview frame, in every one of 91 cycles in ten sessions,
one of them on DeepStream 9.2 and one with Pauses of five seconds, which are
long enough for the browser's picture-loss report to reach the paused target
(every paused peer sent one; that build's target did not answer it, and the
Resume was the same). In the 49 of those cycles that were traced,
each pause's transport went on for 2 to 34 ms after the pipeline had paused
and sent the last frame's packets, the acknowledgment came 251 to 256 ms after
the pause as it had in the traced session before, and each Resume made one
request and one IDR, the frame itself.

Camera Experiments and the authored Highlights preview are built on the same
target, and a stream's start, a peer and a route selection go the same way
there: one request, and the frame it is made with is sent as an IDR. Neither
is paused by the process pause, so the bracket is not theirs. A Camera tab or
Play command selects twice, the first time for a frame or two, and the first
of those is the one the request is made with. It used to be encoded as a delta
and not sent (it was sent for 1 of 11 such commands in two sessions), so the
page was told of operations 2, 4, 6; it is sent now (for 9 of 11; for the
other two no frame was admitted between the two selections), and the page is
told of 2, 3, 4. In one session of ten Pause/Resume cycles across both tabs
the frame numbers the page was never told were sent at those selections went
from 12 to 2 and the receiver's freezes from 8 (2.1 s in all) to 2 (0.5 s);
traced, the same session made 17 recoveries with one request each, and none
cost a frame. A change of peer or of selection drops the reports the page has
not read yet, before the change and after it, so those counts are a little
above the frames that were not sent.

A peer that is given a playing stream takes tens of milliseconds to connect
(34 to 86 ms in the traced sessions, and 475 ms once), so the first admission
behind it waits for the gate for as long as its frame interval, once, and goes
on with the endpoint closed if the gate is still closed then. That is so for
every preview's first peer, the Program preview's included: the wait ran out
in three of five traced Program sessions and took 21 and 24 ms in the other
two, where the frame then spent 9 and 5 ms behind its carrier. One admission
can take both waits, so the selected stream's lock, which every route's chain
and the route commands wait on, can be held for two frame intervals. At a
Resume the page's new peer has been given the stream before the pipeline plays
again (50 to 130 ms before, on the sender's own host) and is reported
connected 1 to 3 ms after it does, and the wait is 1 to 4 ms. A receiver away
from the sender's host may take longer over that last step: past a frame
interval the wait runs out and the frames admitted until the peer connects are
not sent, as before the change. That was not run. In a
Highlights preview whose peer was replaced while the reel played, the traced
session did not send one frame across the replacement, the one whose request
the replacement overtook, and the new peer's first frame was an IDR.

One request could make two IDRs, and at the encoder's period still can. Where
the encoder keys the carrier itself, the request made with that carrier is
still pending and keys a frame after it as well: two IDRs for one request, and
no frame lost or left without its reference. They were in a row while the frame
still went in behind its keyed carrier. Since a keyed carrier is taken as the
frame, the request keys the next submission after the carrier's push has
returned: the frame after it, or the one after that where the next frame goes
in while the keyed carrier's packets are still leaving. The encoder keys the
carrier when it
would have keyed that submission anyway. That was a stream's first submission;
there, by the way the encoder takes a request, the frame after the first was a
second IDR before the change too, and a second selection within a frame of the
first made it three (its carrier is keyed by the first request and its own
request keys the frame after; seen once, at a Camera stream's start). It is the
encoder's periodic IDR, every thirtieth submission, when a carrier falls on it:
about one recovery in thirty, a Resume included, and none in the sessions here,
whose traced Pauses came 7 to 27 frames into the period by the clock. A Program
page's first peer is likelier to meet it, since it comes about a second after
the stream's first frame and the period is a second: in two of the follow-up's
sessions (below) that peer's one request found nothing outstanding and its
carrier came back keyed, the next frame went in while the carrier's packets
were leaving and was a delta, and the frame after it was the second IDR. That
the keyed carrier was the periodic IDR is by the frames' numbering there, those
two streams' first second not being traced: in one it is the thirtieth
submission after the stream's first, and in the other the thirty-third, which
is the period's if that start made a second IDR at its third unit, as a traced
start on the same code did. And it
was a carrier that follows a request left over, which is what the Highlights
renewal above was: the new peer's replacement cleared the ledger while an
admission's carrier was in the encoder, the admission had nothing left to wait
for and sent its frame in right behind the carrier, both came back as deltas
nobody was sent, the encoder took the request as the carrier's unit left, and
the next recovery's carrier was keyed by it. The receiver decoded two keyframes
among the new peer's first frames in both sessions of the change, where it
decoded one before it. So a peer replaced while frames flow (a preview's Retry
connection, the Program page's reconnect while playing, a Resume whose new peer
reaches the sender only after the pipeline plays again) could cost one extra
IDR, 97 kB in that session: when the replacement came between an asking frame's
admission and its carrier's unit leaving the encoder, and the new peer was
ready before another frame went in. A frame that goes in at the closed gate
first takes the request and is sent to nobody, and the new peer then gets one
IDR. Where the carrier came back as a delta the frame was the IDR and nothing
followed it: at every route selection, at each stream's first peer and when a
peer left in the traced Camera and Highlights sessions (22 recoveries of 22)
and, by the receiver's count of keyframes among a new peer's first frames, at
every Resume measured (84 of 84). A receiver's picture-loss report leaves a
request in the same way whenever an access unit is still on its way out of the
encoder: the encoder alone, asked while its last access unit's push was held
and asked again once it was released, keyed the next two submissions.

So an IDR that is owed is not asked for again. The monitor holds a request
outstanding from the moment the property is set until an IDR access unit comes
back, kept or not (`TransportMonitor::AskKeyframe`, `AskPictureKeyframe`). A
recovery that asks meanwhile still sends its carrier first, is counted as a
request and recorded as asked, and sets nothing: its carrier is keyed by the
request left over and is the frame, and the frame after it is a delta. A report
that comes meanwhile sets and counts nothing, and its answer is that request's
IDR; this also keeps a report from holding a frame behind its carrier, since a
property set again between an admission's request and its read-back would read
as pending for the frame's whole interval. A request can also be spent before
the recovery it serves gets anything: taken, its keyframe still in the encoder
when a newer peer clears the ledger and the new peer's first frame is admitted.
That keyframe comes back as nobody's and the frame is lost, where a request
made with every recovery had keyed it: the rule costs that order one frame. The
next frame asks again at once, since nothing is outstanding and no keyframe was
kept for the recovery. Behind a request the property was set for, the second
frame that still needs the keyframe sets the property again whatever is
outstanding, for an encoder that lost the request. Behind a kept keyframe the
count starts again, and behind an opened encoder's first submission no frame
asks: both below.

An encoder that has just been opened owes an IDR in the same way: the first
access unit of a stream is an IDR whatever is asked, so its first submission,
at a stream's start and after `ResetMediaEpoch`, counts as a request that is
outstanding and no property is set with it. The carrier is then that keyed
first submission and is the frame, and the frame after it is a delta, where it
used to be a second IDR. A first frame whose time leaves no room for a carrier
ahead of it, a Program stream's at time zero, at its start and after a seek,
goes in as itself and is that IDR. That is a start whose first frame is
admitted with the endpoint open, so that it asks, and whose route is selected
once: a first frame admitted at a closed endpoint goes in unasked and the frame
that asks behind it sets the property, and a second selection before the first
frame is sent retires that IDR and makes a recovery of its own. The frames
behind an opening's first submission wait for its first access unit, however
many they are (below). Should an encoder ever start on a delta, the claim
ends with that access unit: the first frame is lost without waiting for a
request nobody made, and the second sets the property. A request the encoder
had not taken when it was closed, a receiver's report made after the last frame
for one, does not go with the device. On the encoder alone the property still
read back after NULL and READY, and the request was taken behind the first
access unit of the next start and keyed the second; written false at READY, the
start made one IDR. A property pending at a start did not key the second access
unit in every run: with the hardware test built without the opening's claim, or
without the reset's write, the start made two IDRs in twenty of this change's
twenty-four runs and one in four (three of fourteen on 9.1.1, one of ten on
9.2.0), and why is not known. That test notices such a property in most runs;
the tests on stand-ins notice it in every one. `ResetMediaEpoch` writes it so
once the encoder is open
again. The period's pair stays: ending it would mean counting submissions
against the configured interval inside the monitor, where a miscount costs a
frame and the pair costs one IDR. Held on stand-ins, by what the encoder alone
does with a second request and with one it keeps through its closing, and at a
start and a reset by the hardware restart test; the sessions on a build of both
changes follow.

A start in a burst asked twice, in two orders, and no longer does in either.
The admission gives the frame behind a request one wait and lets the second
frame that still needs the keyframe ask again, and it counts frames, not time.
In the first order the third frame comes behind the kept IDR. After a seek
while the preview played, three frames were admitted within 6.1 ms: the first
asked for nothing, being the opened encoder's first submission; the second
waited; the third came after the IDR had left the encoder and 2.5 ms before its
last packet left the target, asked 1.1 ms later, and, counted as the second
frame that still needed
the keyframe, set the property: a second IDR three access units after the first
(`request recovery=258 ask=served`, `encoded seq=3025 idr=1`, `request
recovery=258 ask=set` 6.8 ms after the first request, then `encoded seq=3029
idr=1`): what a criterion written after that attempt, one IDR and one request
after a seek while playing, did not hold there. Before the rule above the same
burst made three, by reading. The count now starts again when the recovery's
keyframe is kept (`TransportMonitor::Encoded`): one frame may wait for the
keyframe to come back from the encoder and one more while its packets leave. In
the second order the third frame comes before the IDR is back. A Program
stream's own first frames come back to back, before any peer, and the opened
encoder's first IDR took 3.3 to 9.3 ms to come back: in one traced session of
three on a build of the count's restart, three frames were admitted within 7.9
ms, the third 1.4 ms before the IDR was back, and it set the property (`request
recovery=7 ask=served`, `keyframe on its way`, `request recovery=7 ask=set`,
`encoded seq=1 idr=1`, then `encoded seq=5 idr=1`). Behind an opened encoder's
first submission every frame now waits until an access unit is back
(`TransportMonitor::AskKeyframe`, while the claim outstanding is the opening's
own). The second frame asks again for an encoder that lost the request, and an
opened encoder has none to lose: its first access unit is an IDR whatever is
asked. The frames that wait there are not counted, so at an opening this wait
ends the first order as well; the count's restart is what ends it behind a
request the property was set for or one that a left-over request serves, as
when a new peer or route comes while frames arrive in a burst. What ends that
wait is the first access unit the monitor can read, IDR
or not. A frame that waits is submitted all the same: the answer decides what
is asked of the encoder and whether a carrier goes first, never whether the
frame goes in. So a unit follows unless the encoder returns none, and then
there is no stream for a request to mend: nothing times the wait and no new
state records it. Nobody received the second IDR in either session: after the
seek the page had closed its peer and made the next one 0.86 s after the click,
and at a Program stream's start no peer exists yet. The two conditions are
there because an IDR that is owed is not asked for again, not because a picture
was seen to suffer.

What stays. Behind a request the property was set for, the second frame asks
again before its IDR is back. Behind a kept keyframe the second frame asks
again before its last packet has left, so two frames admitted behind a kept
keyframe, an opening's included, still make a second IDR. A keyed carrier that
comes back after its frame was released, which takes an encoder slower than a
frame interval, is sent ahead of that frame and is not noted as the recovery's
kept keyframe: a frame admitted while its packets leave asks at once. That is
by reading: the stand-in burst makes such a carrier, and nothing admits a frame
while its packets leave. An access unit the
monitor cannot read ends nothing: it discards what was admitted, and an
opening's claim then waits for the next unit that can be read. And a unit that
never reached the monitor, dropped between the encoder and the parser's output
where the monitor reads, would leave an opening's claim to the next unit that
does arrive, at worst the encoder's periodic IDR thirty frames later, where the
second frame's request used to bring one two frames later: no way into that is
known, the opened encoder's first unit carrying its parameter sets, and no test
makes it. `preview_transport_monitor_test` holds each wait and each second
frame, the claim's end at a delta and the unit that cannot be read;
`web_preview_target_resume_test` holds on the stand-ins that the frames which
wait behind an opening are submitted and that none of them, nor a report, sets
the property.
One monitor case holds the count's restart, the burst behind a recovery's own
request. The stand-in case is not the traced order: its first frame has a
carrier and its wait runs out, so its IDR is a carrier kept after its frame was
released, and no stand-in case starts at time zero without a carrier, as a
Program stream does. A change that broke the restart, or the wait at such a
start, would show in the monitor's test alone.

Sessions on builds of it, December 27 (the lines that date the preview's steps
on `b46d75eb2` and on `4ec6e9f98`; DeepStream 9.1.1, Chrome on the sender's
host, no relay): twelve Program sessions, each with Pause and Resume cycles and
one seek while the preview played. Three of twelve cycles and three of two on
the count's restart, the last three with the lines armed across the stream's
own first frames, which no Program session had traced; six of two cycles on the
commit that adds the wait behind an opening, armed the same way. The stream's
start, traced in nine, was of the first kind in all nine: the first frame asked
for nothing, was the opened encoder's IDR and was packetized for nobody, with a
delta after it; the IDR was back 3.3 to 9.3 ms after the first admission and
its last packet left the target 7.7 to 13.7 ms after it. One frame was admitted
behind the first before the IDR was back in eight of the nine, and waited; in
the ninth, before the wait behind an opening, two were, and the second set the
property, as told above. By the frames' numbering one of the three starts that
were not traced, on that same code, did as the ninth did (above). So on the
commit that ends both orders neither came,
in six starts: both rest on the tests. In one session the page's first peer
came 1.10 s after the stream's first frame and the encoder's periodic IDR, its
thirtieth submission after the first, came before it: two IDRs before any peer,
with one request, the first frame's.

The seek's start was of the second kind in eleven of the twelve: the page's new
peer was given the stream 0.20 to 0.36 s after the reset and the first frame
came 0.39 to 0.71 s after it, so the first frames went in unasked at the closed
endpoint, the opened encoder's IDR among them unsent, and the new peer's own
recovery made one request and one IDR. In the session that showed the burst the
first frame came 0.50 s after the reset and the new peer 0.61 s after it. One
seek's start was of the first kind, on the count's restart: the first frame,
0.35 s after the reset, asked for nothing, the frame 1.8 ms behind it waited,
the IDR left the encoder 3.1 ms after the first admission, and the page's new
peer came 94 ms later and got an IDR of its own request: one IDR and one
request by the start's recovery, where the session that showed the burst had
two of each. Two frames only were inside that IDR's way out, so the count's
restart was not exercised. The reset found no request to withdraw in any of the
twelve.

At 52 of the 54 Resumes the page's new peer was sent one IDR among its first
frames: the Pause's report had set the property, the Resume's frame was served
by it, the carrier came back a delta and the frame was the IDR. At one the
Pause had come 29.4 frames into the encoder's period, the Resume's carrier was
its periodic IDR and was the frame, the next frame was a delta and the one
after it the request's IDR: the period's pair, as at two sessions' first peers
(above). At one the Resume's command came 164.5 ms after the page's new peer
was given the stream (45 to 136 ms at the other 53) and the new peer's IDR left
the target 218.8 ms after the peer was given the stream; 4.9 ms earlier that
peer's picture-loss report
had arrived. Nothing was outstanding by the rule, the IDR being back from the
encoder, so the property was set and the second frame after it was a second
IDR. A report that arrives while a recovery's keyframe is kept and has not left
is answered with a second IDR: seen once, and left as it is. By the receiver,
64 of the 66 peers made at a Resume or a seek decoded one keyframe at their
first reading and those two decoded two; ten of the twelve first peers decoded
one, and the two whose carrier came back keyed two.

Sessions on a build of both changes, December 27 (`9733f0048` with lines that
date the preview's steps; Chrome on the sender's host, no relay). The
Highlights preview's renewal, traced in three sessions: at every renewal one
request, the carrier a delta, the frame the IDR and a delta after it, and the
new peer decoded one keyframe at its first reading and still one at 29 frames.
No renewal overtook an admission in any of the three, which is the order that
made two IDRs before, so the rule's case for it was not shown live:
`web_preview_target_resume_test` holds it on stand-ins, and no hardware test
makes that order. Two Program sessions of twelve Pause and Resume cycles, with
Pauses of about three seconds and of six: Chrome's report reached the target in
9 of 12 and in 12 of 12 Pauses, 3.07 to 3.12 s after the pause command, and the
target set the property once for each. At all 24 Resumes the new peer was
connected before the first frame; the recovery set nothing where a report's
request was waiting (21 of them) and set the property once where none was (3);
the carrier came back a delta, the frame was the one IDR among the first five
sent, and the new peer decoded one keyframe at its first reading. A start asks
for nothing where its first frame is admitted with the endpoint open: one
Highlights start of three, whose first access unit was the keyed carrier, sent,
with a delta after it. In the other two the first frame was admitted with the
endpoint closed and went in unasked, and the frame that asked behind it set the
property, as before. So did, in both Program sessions, the first frame after
the page's first peer was given the stream, 15 to 17 s after the route: that
was half a second to a second into the stream, and not its start. The stream's
own first frames are not in those traces, whose lines are armed for three
seconds by a peer or route event; the follow-up's sessions trace them (above):
no peer exists then, the gate is ready for the drain, and the first frame asks
for nothing and is the opened encoder's IDR. A Camera Experiments start
selected its route twice 33 ms
apart: the first selection's IDR was made with no property set and retired by
the second selection 1.9 ms after it left the encoder, the second selection
asked once, and its IDR was the first frame sent: two IDRs for two selections,
each selection's own, where pull request 745's sessions show three. The
criterion written before the runs (the first access unit an IDR, sent first, a
delta after it) did not hold there as written. One for a start with two
selections was written after that attempt and has had no run: run again, the
Camera start had one selection, and held the first (the keyed carrier with no
property set, sent, a delta after it). A seek made in a Pause, which would
leave the reset a report's request to withdraw, was not shown: the page takes
the click while paused and sends the seek after the Resume. The reset's write
is held by `web_preview_target_restart_gpu_test` on both SDKs, by the stand-in
case of a start after a reset with a request pending, and by the encoder alone.
Seen in these sessions and not this change's: when a page leaves, the sender
recovers for the disconnected drain and asks for an IDR that no peer receives
(1.2 s after each Highlights renewal, when the driver stopped the preview).

Through a relay that holds each packet 20 ms each way and drops none, twelve
cycles with Pauses of six seconds, the page's new peer connects only after the
pipeline plays again: the first admission that asks came 106 to 156 ms after
the Resume's command, and before it three or four frames were admitted with the
endpoint closed, unasked and unsent. The Pause's request is taken there. The
first admission waits its frame interval for the gate, the first two frames go
in together and come back deltas, and the third is an IDR that nobody is sent,
in 12 of 12: the encoder takes the request when the first access unit leaves,
and two submissions are inside it by then. From the frame the endpoint opens
with it is the ordinary recovery: the property set once, the carrier a delta,
the frame the one IDR among the first five sent, and one keyframe decoded at
the new peer's first reading, in 12 of 12. Under loss through the same relay,
the peer made at a Resume observed for 35 s after one Pause of seven seconds:
at 0.5 % it decoded 1,052 of 1,056 frames with no freeze, 136 packets lost and
136 received again; at 2 %, 1,048 of 1,056, frozen for 0.69 s in three freezes
of at most 0.23 s, 543 lost and 543 received again; at 5 %, 1,035 of 1,055,
frozen for 2.7 s in eleven freezes of at most 0.27 s, 1,420 lost and 1,411
received again. None of those peers reported picture loss. One report that loss
made a browser send reached the target, from the first peer of the 2 % session,
86 ms after its first frame's request: the property was set once and the IDR
was the second access unit after it, 48.8 ms later. Twelve cycles at 2 %: 1,385
of 1,403 frames decoded over thirteen peers, one freeze of 0.25 s, 691 packets
lost and 682 received again, no report while playing, and every Resume as at no
loss. In that session the page froze in 5 of 12 Pauses on a frame one or two
before the last one sent, and so it did in the one Pause at 2 % and the one at
5 % of the other sessions; at no loss and at 0.5 % it froze on the last one
sent in every Pause. A packet of the last frames before a Pause that is lost is
not sent again, the endpoint following into PAUSED within a frame of the drain:
about 40 % of Pauses at 2 % by that reading, written down before the runs. It
is the Pause's and not the loss recovery's, and is left for the follow-up to
the sender work.

`selected_preview_stream_gpu_test` sets the periodic interval longer than its
fixture: on an RTX 5090 it makes five requests across its route and peer
changes, each with its carrier, and none of them costs its frame
(`keyframe_misses` is 0), where every request but the first used to. A sixth
request is made in some runs, for a frame that is admitted between a peer's
connection and the route change the test makes right behind it. The test's
switches follow a source frame closely, so in some runs a frame is in the
encoder when its route or peer goes and is rejected as it always was, twice
in a few: the test bounds that and does not forbid it. Its switches, its
checks and the ends of its two sources count from the source frame at which
the target first packetized. The first run in a home directory without a
CUDA compute cache takes two to three and a half seconds to start the encoder
(59 to 101 source frames, the longest with every processor of the host busy,
where a later run takes 5 to 9), and the test as it was failed its first
check on such a run and passed on the next. Without the carrier it fails with
four misses. With no request answered it fails with 84 misses and 43 requests:
every frame behind the first recovery, and every second one of them asks
again.

Loss is answered in two ways. Each peer's video transceiver has `do-nack`
(`webrtc_endpoint_reset_peer`): an offer that binds a retransmission format to
the format the video is answered with gets that format in the answer, with
`a=rtcp-fb:<payload> nack`, the sender's own offer to a client of the earlier
protocol binds one, and the peer sends again, from the last 500 packets
webrtcbin has it keep, each packet the receiver reports missing. Chrome's offer
binds one to each of its video formats, so the answer decides and a page asks
for nothing; GStreamer 1.24.2 and 1.28.2 answer that offer alike. That is the
endpoint's, so the WEBRTC output sink, which shares it, sends lost packets
again too. Audio is left without, also for a receiver that offers a
retransmission format for it: a receiver conceals a lost Opus packet, and
Chrome offers none. A receiver that cannot have a picture again reports that
instead (PLI or FIR), which reaches the target as an upstream key-unit event;
the encoder drops it, so the target takes it on the RTP gate's source pad and
sets `force-idr` itself, without a carrier, at most once in 300 ms, so that
reports which come together or are repeated get one IDR: the IDR is what is
submitted after the next access unit has left. Every browser preview is one of
these
targets, the pipeline's, the Highlights reel's and Camera Experiments'; the
WEBRTC output sink's encoder is left with the event as before.

A report also comes while the target is paused. Chrome sends one three seconds
after a peer's packets stop, with loss or without, so in every Pause of three
seconds or more, and the target answers it as at any time: the property set,
one request counted. Nothing is encoded in a Pause, and the encoder takes a
request only when an access unit next leaves it. With the push of its last
access unit held and the property set meanwhile, the property read back true
until the push was released and false 0.3 ms after, and the next frame was the
IDR; set while the encoder was idle, playing or paused, it read back true for
the 4.5 s it was watched, and the frames after were a delta and then the IDR. A
bracketed Pause leaves nothing on its way out of the encoder, so the request
waits there for the Resume's carrier, whose access unit takes it, and the frame
behind that carrier is the IDR: the Resume is as without a report. That is with
the new peer connected before the first frame; where it connects later, the
frames admitted at the closed endpoint take the request first and one of them
is an IDR that nobody is sent, as in the relayed sessions above. Before the
bracket the last frame's push was held through the Pause and returned when the
page's new peer replaced the old one: in one Program session of this change
without the bracket the report's request was taken then, and the first frame
after the Resume was encoded as an IDR where the unchanged sender's is a delta.
The page saw no difference there: its new peer connected 135 ms after the
pipeline played again, by when four frames had been encoded as IDRs and none
sent, and it was sent what the unchanged sender's peer was. The encoder alone,
with its last push held through a report, keys the frame after the push
returns, and the one after that too where an admission asks with the first
submission.

Before this a lost packet cost the picture until an IDR arrived whole. With
Chrome 159 on the CPU test server's viewer page and every packet crossing a
relay that dropped a share of them and held the rest 20 ms each way, the
receiver decoded 0.91 and 0.92 of 600 frames at 0.5 % loss, 0.73 and 0.80 at
2 % and 0.41 and 0.42 at 5 %, with the picture frozen for 9 to 10 %, 22 to
27 % and 54 to 60 % of 40 s. With retransmission, in two runs, it decoded 600
and 599 at 0.5 % and 600 twice at 2 % without a freeze, and 595 and 598 at 5 %
with one freeze of 0.3 s and three of 0.9 s together, having received 10 and
12, 20 and 20, and 66 and 67 retransmitted packets for 10 and 12, 20 and 20,
and 69 and 68 lost. That fixture is the endpoint without a target, so its
runs measure the retransmission alone, and it sends about two packets a frame
where the preview sends some 25, which is why 0.5 % froze the preview for
most of a session on December 23. The sessions through the preview's own
encoder, before and after, are in the web repository's
`docs/qt-web-parity.md`, under "The sender under packet loss".

`webrtc_endpoint_test` holds the answer to a browser's offer with a bound
format and without, the audio answered with its format alone also when the
offer has a retransmission format for it, this side's own offer, one packet
repeated on a report, and a receiving peer's picture-loss report up to the
endpoint's input, where the target takes it. `web_preview_target_resume_test`
holds the bound on stand-ins: a report sets the encoder's property once and
counts one request, two more inside 300 ms make none, one sent 300 ms after the
answered report makes the second, and one after that makes none while the
second is unanswered. `selected_preview_stream_gpu_test` sends the target three
such reports after its last change of route, two at once and one when the IDR
is back, and requires one more request, one IDR among
the access units after it, still one four frames later, and no frame rejected.

`web_preview_target_resume_test` holds the rest without a GPU, on the target's
own probes, ledger, gate and endpoint. Stand-ins take the names the target
asks the registry for; the encoder's takes a request as the real one was
measured to, a little after an access unit has left it, and reads it back.
Its cases are an encoder that keys the submission it is asked with, the
measured one, one that takes the request an access unit too late and one that
never does, each with what is submitted, sent, reported and counted; two
recoveries one behind the other; a frame held once for a peer that has not
connected; a stop during that hold and during the wait for an encoder that
does not answer; an encoder whose request cannot be read back, on which no
target is built; the endpoint left out of a bracketed pause; a request that a
newer peer overtook and a picture-loss report made while an access unit was
leaving, after each of which the next recovery's carrier is the one IDR and
nothing is asked again; a request already spent when the recovery it serves
asks, which costs that one frame and no more; a stream's first frame behind a
peer change and after the encoder was opened again, each sent as its keyed
carrier with nothing set and followed by a delta; the same after a reset that
found a report's request in the encoder, which the reset withdraws; an encoder
whose first submission is a delta, whose second frame sets the property; a
report in a bracketed pause, which leaves the Resume as without one; a report
between an admission's request and its frame, which holds nothing up; the
reports of 300 ms, which make one request; and a pause with
a connected peer, GStreamer's `webrtcbin` on the other side of a loopback: the
frame that is waiting in the transport is sent in the pause, the pause is
finished its bound after it began and not when that frame has left, the same
peer is sent the next frame when the pipeline plays again, and a peer that was
sent nothing lately waits for nothing. `preview_rtp_gate_test` holds the
drain with the one bound of a push that stalls through it, the two waits and,
with GStreamer's own `clocksync` and a sink as the transport, both pauses:
taken along, the packet is not sent, the drain cannot finish and the gate can
name no frame; left out, the packet is sent at its time, the transport follows
and the gate names the frame its receiver acknowledged at once.
`preview_transport_frames_test` and `preview_transport_monitor_test` hold the
ledger's and the monitor's side of a carried frame and each kind of rejected
access unit. The tests' peer is not a browser: what a page shows of a pause is
in the sessions above.

A target that was stopped has `ResetMediaEpoch` called on it before it is
started again, and that call closes the encoder's device: it takes the
`nvv4l2h264enc` to NULL and back to READY while the bin is at READY. An
encoder that has encoded must never be restarted from READY. Its device stays
open there, and `libcuvidv4l2.so` goes on with the same NVENC context for it
(DeepStream 9.2.0, x86). What follows is what two preload tracers showed on an
RTX 4090, one on two functions the library exports and one on the public NVENC
API. The context was the same one across READY in 73 restarts of 73, and
another one after NULL in 40 of 40. After every start the library's own
per-stream thread calls `cuvidv4l2_reconfig_enc` once, and from then on the
context's `encodeConfig` points into that thread's stack. Turning the stream
off ends the thread and keeps the device. The next start's
`cuvidv4l2_init_enc_context` writes through that pointer, into whatever the
address is by then. A browser seek used to do exactly that, because it only
took the target to READY: every seek wrote into the ended thread's stack.
glibc keeps such stacks mapped and hands them to new threads, so the write had
three outcomes. In a stack whose new thread was not using that part, nothing
showed; that was the usual one. In a stack another thread was using, a thread
other than the one starting the encoder died. Where glibc had unmapped the
stack, the starting thread died of SIGSEGV in that call. The application died
in about one seek in ten in the recordings that found the crash, each time
after the seek's `HSTREAM_SEEK_RECREATION status=published`, and in every seek
once glibc's stack cache is turned off. Only NULL closes the device, and the
next start then gets a context of its own. Closing and opening the device
takes 10 to 15 ms on an RTX 4090. The first frame after the seek then opens a
new NVENC session on its route's thread: opening and initialising it took
about 78 ms where initialising the kept one had taken about 40 ms, a rough
figure from five seeks a side.

`web_preview_target_restart_gpu_test` is the hardware case: one route encodes
on the real encoder, is closed, the target goes to READY, is reset, comes back
and encodes again, as `WebPreviewSession::DetachSeekSources` and
`AttachSeekSources` do it. Its Bazel rule sets
`GLIBC_TUNABLES=glibc.pthread.stack_cache_size=0`, which makes glibc unmap an
ended thread's stack when the thread is joined, so the write is a SIGSEGV and
not a silent one. It also requires the encoder's own READY to NULL to READY
during the reset, so that a run without the tunable fails too. On an RTX
4090, without the reset's NULL, it ended by SIGSEGV ten times of ten, at the
place of the application's crash, and failed on the state check five times
of five where the tunable was not set; with the NULL it passed fifteen of
fifteen.
It also measures what a start relies on. The first access unit of each of its
two starts is an IDR, and the only one among that start's first ten: the second
start's although a picture-loss report, made with the route closed and the
encoder at rest, had left the encoder a request that read back until the reset.
`web_preview_target_reset_test` holds the rule in the ordinary suite, without
a GPU: stand-ins take the two NVIDIA factory names the target asks for, and
the encoder's records its own state changes across a reset, a second reset and
a device that does not open again. It also holds what the call refuses with
the encoder left alone, which is a target that is not at READY, a route still
open, signaling that was not retired and a state change another thread has not
finished, and the other half of the call: the transport's clock starts again,
so that a frame earlier than the last one before the reset is admitted after
it. Neither test links `WebPreviewSession`: no test of the repository holds
the session's call of the reset.

Connection callbacks never wait on the output barrier, since transport teardown
may be joining them. After the parent reaches NULL, target destruction retires
readiness requests and joins the bounded worker; deferred endpoint/peer bindings
are weak and refuse reopening during teardown. CPU regressions hold admitted
packets across replacement and same-peer readiness changes, and negotiate real
in-process WebRTC peers to check legacy/managed valve behavior. The GPU fixture
also replaces a peer during active output. These checks do not establish browser
presentation parity.

The GPU fixture now uses this target directly. It covers live source-binding
replacement, Render off, natural main-output EOF, incomplete peer teardown,
surface-pool exhaustion and event-queue overflow alongside native metadata and
exact source/presentation/RTP identity. CPU monitor tests exercise compressed
reference loss, delayed RTP markers, route/peer retirement and bounded events.
A real Chromium run against the opt-in native CLI additionally checks Program →
Stitched → source0 → source1 → none → Program, rejects a stale topology, replaces
the peer, and requires exact decoded presentation receipts plus clean EOS/Stop.
The x86 NVIDIA run on 2026-10-25 produced 31 accepted presentation receipts, zero
rejected receipts and zero probe failures. It observed the shared Opus track,
but does not establish audio synchronization, paced playback, calibration
reconstruction, Jetson runtime, authenticated gateway behavior or full Qt parity.

The optional `WebPreviewTarget::Signaling` adapter delegates peer changes through
those lifecycle methods. `start_webrtc_signaling_for_preview` uses the existing
Soup server and one periodic source attached to its signaling context. The
source drains bounded `PreviewTransportMonitor` events; no streaming thread
creates per-frame idle callbacks. `WebPreviewObserver` bounds unacknowledged
metadata by the monitor's configured event capacity across all outstanding
batches. Once that window fills, subsequent sender events are discarded with a
counter, bounding the outgoing metadata backlog as well as the native queue.
Poll cadence and event budget are explicit
constructor inputs resolved from the opt-in session baseline.

`PreviewPresentationHistory` retains completed RTP identities independently of
the pending encoder/RTP ledger. Its explicit capacity evicts oldest entries.
A presentation receipt must match the current run, stage, topology, peer,
channel, operation, sequence, RTP timestamp and SSRC. Run/topology/peer fencing
is checked on the signaling context; the monitor atomically checks history and
route/recovery retirement. Duplicate and backward receipts are rejected. A
single latest accepted observation can be consumed through `TakePresented`;
route off, replacement and recovery also clear this pending observation. An
accepted receipt is a client's claim matched to a packetized frame, not an
independent measurement of displayed pixels.

The version-1 optional metadata protocol is:

- Server `preview-frames`: `version`, `run`, `stage`, `topology`, `peer`, `batch`,
  and a bounded `events` array. Each event has `boundary` (`encoded` or
  `packetized`), `channel`, `operation`, `sequence`, `sourcePts` and
  `presentationPts`. Packetized events additionally carry `rtpTimestamp` and
  `ssrc`.
- Client `preview-frames-ack`: exactly `type`, `version`, `run`, `stage`,
  `topology`, `peer` and `batch`. This returns one batch of signaling credit;
  it does not report video presentation.
- Client `preview-presented`: exactly `type`, `version`, `run`, `stage`,
  `topology`, `peer`, `channel`, `operation`, `sequence`, `rtpTimestamp`, `ssrc`
  and `observation: "video-frame-callback"`. The browser must first match
  `requestVideoFrameCallback` RTP metadata to a signaled packetized identity.
  `ontrack`, `playing`, or a successful credit acknowledgment are insufficient.
- Server `playback-ack`: exactly `type`, `version`, `run`, `stage`, `topology`,
  `kind`, `requestId` and `generation`, the last two as decimal strings. `kind`
  is `resume`, the one kind there is. It is sent only for a command that asked
  for it: see the acknowledgment of a Resume below.

**The acknowledgment of a Resume.** `@process-resume N` may name the request
that asked for it: `@process-resume N R`, R a decimal of at most twenty digits
that is not zero. `hstream-cli` then tells the browser that is connected to
the signaling socket, once the paused pipelines play again and before it
prints `HSTREAM_PROCESS_PAUSE status=resumed generation=N`:

    {"type":"playback-ack","version":1,"run":"…","stage":0,"topology":"…",
     "kind":"resume","requestId":"R","generation":"N"}

with the session its frame reports name. It is the acknowledgment the printed
line is, by a shorter way. The line reaches a page through the run's log, its
supervisor and a status read. In the sessions of HockeyMONWeb's
`docs/qt-web-parity.md` (December 26), with every part on one host, the page
started its media element 52 to 203 ms after the line was printed, and the
new peer's first frame had its callback before that in 23 Resumes of 24. With
the supervisor on another host than the sender, in that document's fourteen
Resumes of the same day, the line was readable on the supervisor's host within
10 ms of being printed; by the medians the state a page reads had it 5.2 s
later and the page read it 5.6 s later. The 1.4 s between the click and the
print there is the command's way to native, which this message does not
shorten. Those fourteen ran before the two changes that shortened the
supervisor's calls to the worker and the worker's storage pass, both merged
on December 27 before this message was added. With them, in the two sessions
of the description of https://github.com/cjolivier01/HockeyMONWeb/pull/290,
the line was readable 407 and 390 ms after the click and the first picture
came 1.76 and 1.46 s after it at the medians, against 7.6 s in the fourteen:
about 1.1 to 1.4 s lay between the readable line and the picture, on a page
that still waited for a graph after the acknowledgment, where the fourteen
have 6.2 s. So the message can pass by about a second of a Resume there at
most, and what today's page waits there has not been measured. No session of
the message has run on two hosts. A page keeps a frame covered until it has
the acknowledgment. The message goes out from the thread that took the
command, on the signaling context, at once and outside the frame reports'
batches (`hm::webrtc::Send`, through `BrowserSession::AcknowledgeResume`);
nothing waits for it.

- Whatever prints the resumed line for a command that named R sends the
  message, the repeated resume of a generation included. A resume that is
  stale or fails prints no such line and sends nothing.
- With no client connected, during a source seek and after `Stop` nothing is
  sent. A text handed over from another thread than the one that runs the
  signaling context goes to whoever is connected when that context next runs;
  the application sends from the thread that runs it.
- A pause names nobody (`@process-pause N R` is refused as it always was), the
  desktop sends the one-token forms, and the lines are printed as before.
- A reader that does not know the type may end the socket on it, as the web
  service's gateway from before this message does. So it is never sent
  unasked, and a controller names R only where the adapter lists
  `preview-playback-ack-v1` (`hstream-web-job --capabilities`). Nothing
  requires that feature: a controller that does not name R, and a sender that
  does not list it, go on as before, so either side can be deployed first.
- The adapter is built for the NVIDIA backend alone. The Program runner of the
  other backend (`ProgramRuntimeControl`) has no browser session; it takes
  `@process-resume N` as before, refuses a second token, and is sent none.
- There is no kind for a pause or for a seek. The web service confirms a
  Pause by a graph it asks for, and reads from `HSTREAM_PREVIEW_SEEK` that a
  seek's new pipeline plays: a seek is completed only once it does.

Held by `browser_session_application_test` (what a command asks of the
session and when, the malformed and the stale forms), `web_preview_options_test`
(the message's text) and `web_preview_signaling_test` (a connected client is
sent a text whole and once, at once from the context's thread and at the
context's next turn from another: a text another thread hands over while the
test's thread owns the context arrives after one that the owning thread
sends next; a server without a client, another endpoint and a stopped server
send nothing). `browser_session_test` calls a session
that has no signaling yet and one that is stopped: both take the call. That
neither sends is the signaling test's, since a session has no server then,
and the application does not call a session while its pipelines are rebuilt.

Outstanding batches share the transport monitor's `web_preview.pending_events`
budget. Each batch reserves its full `events_per_batch` capacity even when it
contains fewer events; the defaults permit eight outstanding batches. This also
bounds envelopes and the acknowledgment burst after a stalled reader resumes.
Each accepted acknowledgment releases only the oldest exact batch's reserved
capacity. A network round trip therefore does not suppress intervening frame
receipts while credit remains. Exhaustion discards bounded metadata until credit
returns; peer retirement clears all credit. This queue contains metadata only
and does not retain video frames or establish presentation.

Unsigned 64-bit identities/timestamps use decimal strings to avoid JavaScript
number truncation; 32-bit RTP fields and the signed stage use JSON integers.
Receipts are bounded to 4096 bytes; the optional connection's overall incoming
limit is 256 KiB for SDP. Unknown receipt fields/types and stale identities fail
admission. Native admission tests do not implement the browser matcher or its
covered-preview behavior. The authenticated outer gateway admits this optional
protocol and has passed the Program/Stitched/source/off/reconnect comparison
recorded above. Audio synchronization, seek, replay masks and complete Qt workflow
parity remain separate gates; preserve their explicit limits.

`web_preview_observer_test` checks history after marker retirement, loss/overflow,
RTP wrap, exact 64-bit identities, strict receipts, Render off, peer retirement
and reconnect recovery. `web_preview_signaling_test` connects real Soup
WebSocket clients to the production handlers, checks a bounded outstanding
event window, ordered credit, delegated replacement ordering and removal of the single drain source
on stop. Its frame identities and receipts are synthetic; it is a signaling
ownership test, not browser decoding qualification.

`WebRtcEndpoint` exposes stable RTP ghost pads for the video and audio branches.
Each browser WebSocket receives a new inner `webrtcbin`, including fresh SDP,
ICE and DTLS state. Reusing a previous transport after a browser reload is not
supported. Disconnected inputs drain to nonblocking sinks; connecting inputs
remain gated until the new transport reports connected. This does not copy or
map video frames: the endpoint only handles already-encoded RTP.

Each fresh peer configures its shared `rtpbin` with
`ntp-time-source=running-time` before creating its audio/video sessions. Sender
reports then use the same pipeline presentation clock as the RTP timestamps.
With wall-clock NTP, Pause stopped RTP time while NTP kept advancing; Resume
changed both streams' RTP/NTP mapping even though their packet timestamps and
source identities remained correct. Independently fitted receiver histories can
turn that common change into unequal audio/video delay. The relative clock keeps
the sender mapping stable across Pause without rewriting RTP, presentation
receipts, source PTS, audio pacing or archive timestamps. Unsupported clock
configuration fails peer creation instead of silently retaining wall-clock NTP.

These NTP values describe relative presentation time, not UTC capture time.
Receiver reports spanning Pause cannot establish wall elapsed round-trip delay;
fresh sender reports are required after Resume. A pipeline clock-origin reset
must retire its peer: browser seeks already stop the old preview and recreate
the complete pipeline/peer, while route changes retain their existing clock.
Authored Highlights uses this same endpoint on its continuous reel timeline and
retires signaling before EOS/NULL. The CPU `webrtc_sender_clock_test` negotiates
two successive loopback peers, checks actual audio/video sender-report mappings
across a paused base-time adjustment, and verifies unchanged RTP identities and
presentation headers. It uses encoded test packets with no decoder or audio
device. This checks the sender contract; browser PCM/display timing still needs
an independent repeat of the previously failing capture.

Which side makes the SDP offer is the client's choice, made in the address it
connects to. A browser that connects to `ws?offer=browser` sends
`{"type":"offer","sdp":"..."}`, to receive video and audio, and the sender
returns `{"type":"answer","sdp":"..."}`. The web service's pages and the viewer
page this sender serves do that. A client that connects to `ws` alone is sent
the sender's offer and answers it, as every client did before
`preview-browser-offer-v1`; that is kept for a web service that predates the
feature, so the sender can be deployed before it. ICE messages retain
`type: candidate`, `candidate`, and `sdpMLineIndex`. Both sides queue candidates
until the remote description is installed. A browser connecting during
calibration waits for real caps before negotiation, whichever side offers: the
sender looks for those caps when it can begin, that is when the peer connects
or when the browser's offer arrives, and then every 200 ms.

The offering side is the ICE controlling agent, and the browser is the one
that should be. libnice, controlling with regular nomination, nominates a
pair that is not host to host only when a second pair is valid or nothing is
left to check, and to it a browser that hides its address behind an mDNS
name is not a host candidate until the name resolves. Where that took ten
seconds and the host's other addresses left pairs that could not complete,
a peer waited ten seconds to connect. Chrome 159, controlling, nominated with
its first check in every peer captured, and no peer waited (HockeyMONWeb's
`docs/qt-web-parity.md`, December 23 and 24).

A browser that offers numbers the payload types itself, and offers one number
for each spelling of each H.264 profile and packetization mode it will
receive. `webrtc_endpoint_accept_offer` binds every track, before the peer
reads the offer, to the format the offer names for what the track carries: the
same codec, clock rate, channels, packetization mode and H.264 profile, where
two spellings of `profile_idc` and `profile-iop` that RFC 6184 (table 5) gives
one profile are one profile. The preview's payloaders are fed byte-stream and
publish the parameter sets without a `profile-level-id`, so the profile is
read from the SPS there, and a track whose caps say neither yet is waited
for like one without caps. The level is not compared: Chrome 159 offered
level 3.1 for every profile it offered, and decoded the 1600x900 preview of
the December 24 sessions, a larger picture than that level allows. The
track then reaches that peer through a stage that renumbers its
packets and its caps; the payloaders, RTP timestamps, sequence numbers and
SSRCs are as they were, so frame receipts are unaffected, and nothing the
peer prefers reaches a payloader. A kind of media the browser offers
and the sender has no track for is answered inactive. The answer the peer
makes is checked before it is set: a track it left out would fill its pad
once the peer connected, so such an answer is refused.

The offer's profile and packetization mode are read from its `a=fmtp` lines,
not from the caps GStreamer makes of a media section. GStreamer 1.24.2, which
Ubuntu 24.04 has, leaves the `profile-level-id` out of those caps for a format
that allows level asymmetry, as each H.264 format Chrome 159 offers does; read
from them, each of its formats was Baseline, and its offer was refused on such
a host. GStreamer 1.28.2 keeps the field. Both versions also give such a
format a `profile` field, their own name for the profile, as a payloader fed
avc gives its caps one; the endpoint leaves that field out of what it
compares and out of the caps it gives the peer, having chosen the format by
the profile itself. The endpoint's test and a Chrome 159 that offers to it
pass on both versions.

An H.264 track whose profile the offer does not name is sent under the
offer's first H.264 format of the track's packetization mode, however its
payloader is fed, and the sender says so once on its error output, when the
tracks are bound. Until the browser made the offer the preview's payloaders
named no profile in the sender's offer, the browser answered with a format of
its own, and the stream was sent whatever its profile; refusing such an offer
would have ended previews that worked. The Chrome 159 measured offers
Baseline, Constrained Baseline, Main and High 4:4:4 Predictive and no High.
Sent the stream openh264 makes when asked for High (`640c0c`), it decoded it
under its Baseline format when it offered, as it had under the sender's own
number when the sender did. An offer with no H.264 format of the track's
packetization mode, or none of the track's codec, is refused with an error, as
is a second offer.

A peer's offer or answer is set through the endpoint
(`webrtc_endpoint_set_local_description`), and a peer is not retired while
that is being applied. The last thing a peer does with its local description
is start gathering candidates; closed in the middle of that, libnice 0.1.23
returns credentials it did not fill and webrtcbin frees them. Before the
endpoint waited, a client that left the moment it had its answer aborted the
CPU test server in six runs of six, and one that left on the sender's offer
had done so in one run of 120 on December 23; with the wait, none of 200 of
each did.

The wait ends when the peer has applied or refused the description, and also
when the peer never reaches it. A pipeline that stops under a peer whose own
thread is busy closes it with the description still queued, and webrtcbin
1.28.2 drops a queued request without answering its promise. The endpoint
therefore gives the peer the only reference to that promise and takes the
promise's end, answered or not, as the peer being done; retiring such a peer
afterwards returns at once. GStreamer logs the unanswered promise itself
(`gst_promise_free: runtime check failed`), once.

A peer that the endpoint has begun to retire posts to a bus of its own, and
nothing it says there reaches the pipeline. On the pipeline's bus an ERROR is
the run's failure, whoever reads it. At one page's Stop on GStreamer 1.28.2
with libnice 0.1.23 the source of the browser's peer (`nicesrc`) posted
`Internal data stream error.` (`streaming stopped, reason not-negotiated
(-4)`). The application retires the browser's peer before it retires the
sources and sends the end of stream, nothing reads the bus in between, and the
graceful stop's wait takes the first ERROR it finds: `Pipeline failed while
finalizing EOS; encoded output may be incomplete`, exit status 13, and with an
archive nothing published. The message stood on the bus when that wait began,
and its path still named the endpoint above the peer, so it was posted before
the peer was removed; the records do not say whether before or after
`remove_peer` began. GStreamer's receive bin keeps the transport's source
playing until everything that source feeds has gone to NULL, so the source's
task outlives its downstream for the whole of the peer's teardown.

The same function retires a peer wherever one goes. By the code, every reader
of the bus takes such an error for a failure, though only the stop was seen.
The main loop's `bus_callback` ends the run at once: when a viewer leaves,
connects again or a second one comes, when a Resume brings a new peer, and
when the endpoint retires the peer itself because every track has ended
(`drain_eos`, on a pool thread while the loop still waits for the pipeline's
end of stream). There a run that had played to its end fails, and the stop
that follows no longer waits for the archive's end. The playback restart after
a solve reads the bus at its boundaries
(`dispatch_pending_pipeline_bus_messages`) and gives up on an error, a
periodic recreation stops its pipeline through the same wait as a Stop, and
the authored Highlights reel reads its bus as it plays and while it waits for
its end. The Camera session and source-camera playback keep their peer in a
pipeline of their own (`camera-preview-transport`) whose bus nobody reads, so
nothing failed there.

So `remove_peer` gives the old peer a bus without a queue as the first thing
it does to it. Every message of that peer is dropped there, and an ERROR among
them is said on the error output, `WebRTC preview: the peer webrtcbin0 was
being retired; the error it reported is dropped: ...`, with the error's own
text and where it came from: one line as long as the error's text is one (the
line breaks of the debug text are taken out, the text's own are not). The bus
is the peer's alone: `gst_bin_remove()` takes it from the element, so it goes
with the peer. GStreamer documents `gst_element_set_bus` as internal; what
this rests on is that a bin sets a child's bus when it adds the child and when
it removes it, and at no other time. A peer that is not being retired, the
endpoint's own valves, maps and drains, and every other element post to the
pipeline as before, and the stop's wait is unchanged: an error that a peer
posts before the endpoint has begun to retire it still fails the run.

Nothing above the peer is left waiting for what it would have said (`gstbin.c`
of GStreamer 1.24.2 and 1.28.2). A bin acts on a child's ERROR (it marks its
own last state change failed and forwards the message: that is what stops), on
EOS, STREAM_START, SEGMENT, CLOCK, ASYNC, STRUCTURE_CHANGE and CONTEXT
messages, drops the deprecated STATE_DIRTY, and only forwards the rest,
STATE_CHANGED and LATENCY among them. What a removed child left open the bin
settles itself in `gst_bin_remove_func`: it forgets the child's messages, ends
a wait for the child's ASYNC_DONE unless its own last state change failed
(which the peer's ERROR used to cause), looks again whether every remaining
sink has reached its end of stream, and posts CLOCK_LOST itself where the
child provided its clock. The peer's sink, the transport's `nicesink`, is made
with `async` off and posts no ASYNC message, and the peer's account of its own
children runs over its own child bus, which is untouched. A sink posts LATENCY
as it starts and not as it stops; a peer retired while it still applies its
description can post one, and that one is dropped with the recalculation the
application would have made for a peer about to go. An ERROR on the pipeline's
bus also cancels the paired sources' frame barrier on the posting thread
(`pipeline_bus_sync_handler`); a retiring peer's no longer does.

Which element of the transport answers `not-negotiated` rather than `flushing`
there is not established. A stand-in, two of GStreamer's own peers over the
loopback with the sender's retired as the endpoint retires one, produced no
error in 250 retirements on GStreamer 1.24.2 and none in 250 on 1.28.2, with
400 audio packets a second sent to the retiring peer and with the receiver
closing within milliseconds of the retirement. The failure was seen once, in
one of the 36 runs of a day's testing whose log has the application's end
line, and no run has shown it since, with this change or without.

Signaling and explicit peer replacement run on the signaling main context.
Promise and ICE callbacks retain their origin and dispatch back to that context;
callbacks from a retired generation cannot answer or send candidates to its
replacement. The existing runtime-seek worker accepts local render sinks only.
`prepare_webrtc_sinks_for_stop(pipeline)` retires the matching signaling servers
before source retirement or EOS. Natural EOF is handled by the endpoint's
serialized asynchronous drain transition, retaining ended-track state when audio
and video finish at different times.

The CPU regression test exercises stable pads, repeated replacement, video/audio
codec preferences, detached EOS, EOF during incomplete negotiation, an
offering peer whose payload numbers and H.264 spellings differ from the
sender's, connected and sent to, and a hundred peers that each post an error
while they are retired, which reaches nobody:

```bash
bazelisk test --config=opt //src/apps/apps-common:webrtc_endpoint_test
```

For real browser decoding and reconnect acceptance without allocating a GPU:

```bash
bazelisk run --config=opt //src/apps/apps-common:webrtc_preview_test_server -- 18080
```

Open `http://127.0.0.1:18080/`, verify moving video and audio, then reload or open a
new browser session and verify playback again. The page makes the offer. The
fixture generates CPU-only
H.264 and Opus test media and uses the production signaling handlers. It requires
the GStreamer OpenH264, Opus, WebRTC, DTLS/SRTP and libnice plugins. A missing
`libsrtp2.so` can leave the WebRTC plugin discoverable while negotiation fails;
verify `gst-inspect-1.0 srtpenc` and `gst-inspect-1.0 srtpdec` on the compute host.
After repairing a missing library, an old plugin registry may still blacklist
SRTP. Use a fresh private `GST_REGISTRY` for verification; Bazel tests accept it
through `--test_env=GST_REGISTRY=/tmp/hstream-webrtc-test-registry.bin`.
Press Enter in the server
terminal to exercise graceful stop. This fixture is test-only and is not part of
the installed runtime.

For exact browser frame matching, add
`--presentation --run RUN_UUID --stage 0 --topology 1` after the fixture port.
This mode sends video only, admits identities from the actual raw encoder-input
PTS, and monitors the actual H.264 access units and RTP packets. It uses the
managed peer/readiness barrier and optional observer protocol described above.
Match browser `requestVideoFrameCallback` RTP timestamps with receiver
`getSynchronizationSources()` RTP timestamp/SSRC and the packetized event;
accepted native receipts appear as `WEBRTC_TEST_PRESENTED` JSON on stdout.

The fixture's stdin accepts `route program`, `route stitched`, `off`, `recover`
and `quit`. Route commands change the identity attached to this one test-pattern
stream and increment its operation; they do not implement native Program or
Stitched processing. Use this mode to qualify browser decoding, identity
matching, stale-frame rejection and peer replacement. Production route ordering,
overlay composition, audio and Qt workflow parity require their own tests.
