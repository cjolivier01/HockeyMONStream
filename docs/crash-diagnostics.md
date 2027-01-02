# Local crash diagnostics

`hstream-ui` and `hstream-cli` each create a private diagnostic session. This
uses Abseil's native failure handler (already a dependency), not Crashpad or a
minidump service. Nothing is uploaded. Both native Linux and the WSL package use
this path; Jetson's CLI uses the same implementation.

The default root is `${XDG_STATE_HOME:-$HOME/.local/state}/hstream/diagnostics`.
`XDG_STATE_HOME` must be absolute. Set `HSTREAM_DIAGNOSTICS_DIR` to override the
root, or `HSTREAM_DIAGNOSTICS_DISABLE=1` to opt out. Startup prints the session
path. Configuration failures or unavailable storage leave the application running
without diagnostics for that process. A busy retention lock skips pruning;
the new process still receives its own report directory.

Each `run-<timestamp>-<component>-<random>` directory contains:

| File | Contents |
| --- | --- |
| `process.txt` | Component, PID, parent PID, start time, executable path and ELF build ID |
| `events.log`, `.1` | Existing Qt/UI or GLib runner messages, two files of at most 1 MiB each |
| `breadcrumbs.log`, `.1` | Actions/lifecycle transitions, two files of at most 64 KiB each |
| `crash.txt` | Empty normally; fatal signal, fault address, instruction address, recent breadcrumbs and native stack after a crash (at most 64 KiB) |
| `maps.txt` | `/proc/self/maps`, sampled at startup and refreshed on a fatal signal (at most 1 MiB) |
| `owner` | Format marker and process-lifetime lock used by retention |

The root is shared by UI and CLI. On startup, retention keeps the 24 most recent
inactive owned sessions plus the current session and all active sessions. It
never prunes an active session, or a `run-` directory without the owned format
marker. One start takes at most 64 older sessions out, oldest first, so a
backlog is cleared over several starts. A session is renamed to
`.pruning-<name>.<16 hex digits>` before it is removed. A rename would replace
an empty directory at the new name, which need not be retention's. The digits
are 64 random bits, so a directory already there is as unlikely as guessing
them, and where the filesystem can refuse to replace, the rename asks it to.
If the removal cannot finish, for
example because one of its files is open on a network home, later starts retry
it: at most 64 such directories per start, those attempted longest ago first.
A start records an attempt by setting the directory's modification time, to a
time later than every other unfinished removal's, so each one's turn comes
whatever the clock does: a fixed set of N is covered in N/64 starts, rounded
up. It reads the time back. A directory whose time did not end up later, because
it cannot be set or because the filesystem has no later time to store, is
retried at every start and does not count against the 64. The `.pruning-` prefix is retention's own: a
directory of this user with that prefix is removed without a marker check,
because a removal that stopped part-way may already have deleted the marker. A
start still lists every session directory, and probes each one it has to pass
to find the 24 it keeps.
Session directories are mode 0700 and report files 0600. Logs can include local
paths, media URIs and values already present in application output; inspect
reports before sharing them. The collector does not dump the environment or
arguments, or record text typed into controls.

If the pipeline fails its model-initialization PAUSED transition before the bus
watch starts, the CLI includes the queued GStreamer error's source and message
in its returned failure. Qt and browser runs receive that same diagnostic, such
as a prepared engine's SDK/GPU identity mismatch. This reads only an already
queued error with zero timeout; it does not dispatch events or change startup
cancellation. If no error is queued, the generic state-transition failure remains.

## Determining which process failed

Look for nonempty `crash.txt` files, then read the adjacent `process.txt` and the
last breadcrumbs. Use the PID/parent PID and timestamps to correlate a CLI run
with its UI session. The UI additionally records runner start, exit code, and
whether Qt classified the exit as a crash. Multiple experiment workers have
separate CLI sessions too.

A UI crash can terminate its CLI through the existing parent-death `SIGTERM`.
That does **not** mean the CLI crashed. SIGTERM and SIGINT retain their existing
handling and do not generate crash reports. A `process-exit` breadcrumb records
an orderly return from the entry point; a missing marker alone is not proof of
a crash (SIGKILL, system shutdown, an unavailable writer, and parent death can
all omit it).

## Wedged shutdown

A GStreamer teardown can hang instead of crashing: the `GST_STATE_NULL`
transition runs synchronously in the caller, so a streaming thread that died
holding a pad lock stalls it forever and no handler runs. The CLI arms a
watchdog before source retirement, EOS delivery, and the final NULL transition,
so a decoder stuck in the first step is covered too. When the stop overruns its budget the process writes
the stalled thread and a collapsed dump of every other thread's name and
`wchan` to stderr and to `events.log`, records a `shutdown-watchdog`
breadcrumb, and exits 70.

An orderly Stop from a GStreamer pause first resumes the graph, after closing
the browser transport and before retiring URI readers. Paused sinks retain
preroll buffers and cannot finish EOS; leaving them paused can also hold decoder
references during source retirement. The resume shares the existing stop
watchdog and does not wait on a separate playback deadline. Already completed
or failed graphs proceed directly to teardown. Qt process pauses are released
by its existing supervisor before Stop, and AMD output clocks already resume
before their EOS drain.

So a `shutdown-watchdog` breadcrumb immediately before `process-exit` with code
70 means the teardown was abandoned, not that it completed. Output being
finalized at the time is lost. The thread dump names where each thread was
parked, which is usually enough to tell a stuck encoder or decoder release
apart from a pad lock left behind by an earlier failure.

A thread named `rink-session` there is the thread that creates the rink
model's session, or one started from it. The creating thread is in the list
while a session is still being created, which the stitcher's destruction waits
for; `docs/calibration-wall-time.md` describes that wait. When it creates the
session on the CPU, the session's worker threads start from it and carry the
name for as long as the session is held. A report from before ONNX Runtime's
event client was switched off (`docs/user-storage.md`) can list one more: the
first session of a process started the client's thread, which took the name of
the thread that made that session and stayed until the process ended, waiting
in a futex whenever it was looked at. HStream's programs no longer start it.

`HM_SHUTDOWN_WATCHDOG_SECONDS` overrides the budget; `0` disables the watchdog
entirely, which is the right setting when attaching a debugger to a hang. The
default fires about 13 s after a stop request. Both supervisors that kill the
CLI — the UI's `kPipelineTerminateGraceMs` and the calibration matrix script's
`PROCESS_GROUP_INTERRUPT_GRACE_SECONDS` — are sized to outlast that, so raising
the budget past 30 s means the process gets SIGKILLed before it can report.

## Wedged playback

A lossless URI playlist can hang while the pipeline is still running. Exact
pairing holds each decoded frame until both cameras have produced the same
sequence number, so a chapter switch whose replacement `decodebin` never
finishes preroll parks its peer in the frame barrier. Nothing crashes and
nothing reaches the bus; the run simply stops producing output.

The signature is a `Still waiting for the matching camera frame` warning that
repeats every 30 s with a growing `waited_seconds` and an unchanging
`peerN_ready`. The two other playlist waits — the audio gate and the committed
delivery wait — log their own variants of the same message.

Each of those waits tracks whether anything in the playlist is still moving,
not how long it has been waiting, because a camera that is merely slow must
still complete its pair. Once no source has advanced a frame, sequence,
timestamp, or chapter for the whole budget, the wait posts a
`no-progress watchdog expired` error and ends the playlist, so the run fails
with a diagnosis instead of freezing. The error names the budget rather than
blaming a camera, because from the barrier's side a wedged branch and decoders
that something deliberately parked for too long look identical. It carries
`stalled_seconds` alongside `waited_seconds`: the first is how long nothing
moved, the second how long that waiter had been blocked, and a large gap
between them means the playlist was making progress for most of the wait.

These durations count active playback time. Native pauses, the bounded
model-initialization preroll, stitching calibration, and operator selections suspend the clock. The
desktop prepares a pause through stdin and waits for
`HSTREAM_PROCESS_PAUSE status=prepared` before sending SIGSTOP; after SIGCONT it
waits for the matching `status=resumed` acknowledgment. Missing resume
acknowledgments stop the run rather than leave stall detection suspended.
Overlapping native and process pauses count once.

Calibration gets no deadline at all. A native-resolution solve followed by
interactive rink leveling and crop review runs for minutes with every decoder
deliberately parked, which no budget could usefully distinguish from a wedge.
The stitcher posts an `hstream-stitching-calibration-phase` element message
around each configuration attempt, reframe, rink-mask calculation, and artifact
reload, including their locks. The synchronous bus handler counts nested phases in the
source bin and holds the budget suspended until the last phase ends, even
before the main loop starts. The reasons are a bitmask, so a pause/resume
cycle during calibration cannot release its suspension. Recreating the source
bin resets both phase ownership and the clock. Model-initialization preroll
also excludes calibration work from its deadline.

The leveling and crop dialogs wait until the operator responds or cancels;
they have no review deadline. An EOS completion watchdog also waits while any
calibration phase remains active, then still detects a missing completion
notification after the work has finished.

`HM_URI_PLAYLIST_BARRIER_STALL_SECONDS` overrides the budget, which defaults to
300 s; `0` disables the check and restores the old wait-forever behavior, which
is what you want when attaching a debugger to a live hang.

Chapter replacement also waits for the previous decoder capture pools to finish
destruction before opening the next URI. This prevents transient decoder-memory
overlap; see `docs/native-canvas-memory.md`. A retained borrower has the same
pause-aware stall budget. Synchronous reader retirement and pool finalization
use independent 30 s guards, overridden by `HM_SHUTDOWN_WATCHDOG_SECONDS`.
`HSTREAM_URI_PLAYLIST_HANDOFF` reports the successful drain duration.

## Cost and failure behavior

There are no new frame probes, video readbacks, GPU transfers, frame images,
per-frame diagnostic calls, or global optimization changes. Existing logging
hooks and selected control/UI transitions enqueue preformatted bounded records.
A fixed-capacity queue uses a try-only atomic guard: producers drop records
rather than wait on contention, a full queue, or disk writes. A single background
thread performs file writes/rotation outside that guard. Logging, errors, and
breadcrumbs have separate 100-record/second quotas; dropped-record counts are
reported when the writer can run. UI logging reuses the existing encoded console
message. The queue consumes about 1.1 MiB per process; the thread sleeps while
idle. `Finish` waits at most 100 ms for queued writes, never joins a stuck writer.

The last 32 accepted breadcrumbs also remain in a fixed memory ring. The fatal
handler attempts to copy them into `crash.txt` without waiting on an interrupted
producer, before writing the stack. This preserves a recent action even if
normal disk logging is behind or blocked. It records a minimal fault marker
before Abseil writes stderr, since a dead parent or full stderr pipe can prevent
Abseil's persistent callback from running. Watchdogs bound best-effort reporting;
a hung report can ultimately terminate as SIGABRT. Ordinary reports preserve
the original fatal signal. Fork-only helpers cannot log to the parent's session;
all diagnostic descriptors are close-on-exec.

## Native report limitations

This is a stack report, not a core dump: it does not retain heap contents,
all-thread stacks, or arbitrary variables for later inspection. Reporting is
best effort after memory corruption, stack exhaustion or filesystem failure.
An interrupted producer can prevent the emergency breadcrumb snapshot. A blocked
stderr can leave only the initial fault/breadcrumb/maps report. SIGKILL and
kernel OOM kills cannot be intercepted. Abseil's alternate signal stack applies
to the initializing thread; no worker-thread stack-overflow guarantee is made.

Keep the executable and relevant shared libraries matching the crash. Compare
its ELF build ID with `readelf -n /path/to/hstream-ui` (or `hstream-cli`). Symbols
and frame depth depend on the toolchain, vendor-library unwind information and
optimization. The current x86 Bazel toolchain already preserves frame pointers;
this change does not change application optimization flags. The pinned Abseil
has a narrow ARM64 patch in `third_party/patches/abseil_aarch64_signal_stack.patch`:
it recognizes alternate-stack bounds from the signal context, so valid
signal-to-application stack transitions are not rejected as oversized frames.
This preserves alternate-stack protection. Vendor stacks may still be shorter. `maps.txt` identifies the libraries and load addresses
for unresolved PCs; after subtracting the module's ELF load bias, use
`addr2line -Cf -e /path/to/module <relative-address>`. Source lines require the
matching debug symbols. Preserve report directories before rebuilding if a
crash needs investigation.

## Validation

`//src/libs/common:process_diagnostics_test` runs actual subprocess faults on the
main thread and a worker, aborts, normal signals, fork isolation, blocked stderr,
blocked log-writer I/O, contended retention, unwritable storage, rotation and
active-session retention. It verifies bounded producers/shutdown and emergency
breadcrumbs when the writer is stalled. `//src/apps/hstream-ui:ui_diagnostics_test`
checks button/window breadcrumbs and Qt warnings without logging typed input.

The test writes under `/tmp` unless `HSTREAM_DIAGNOSTICS_TEST_ROOT` names another
directory. Run it once with that on the home filesystem when retention changes:
NFS locks and unlinks differently from a local disk. It emulates `flock` with
byte-range locks, so an exclusive lock needs a descriptor opened for writing;
retention reads the marker through a read-only one and therefore asks for a
shared lock. And it renames a file that is unlinked while open instead of
deleting it, so the directory cannot be removed until that descriptor is
closed.

Scoreboard corner selection is deferred when one-pass calibration requires replacing the graph. It opens in the
replacement playback graph after the canvas is final. Unrestricted single-context calibration at time zero keeps
its graph and offers selection on its first Program frame. Pipeline stop cancels a pending selector before source
retirement and EOS delivery; its socket waits also observe cancellation, including incomplete HTTP requests.
The 13-second graceful-stop watchdog (5-second stop budget plus 8-second grace) protects shutdown, not operator
selection time. Leaving the selector open during normal playback does not start that watchdog.

With real-time rendering, the first Program frame also completes sink preroll. The cropper exposes
`waiting-for-user-input` without taking its processing mutex, so model-initialization and calibration-restart
budgets exclude scoreboard selection. The timed-run no-progress watchdog also excludes that wait, including
unrestricted sinks that enter PLAYING before receiving their first Program frame. Interrupting preroll cancels
selection before waiting for shutdown.

That watchdog stops a run with a time limit or a clip's end once sixty seconds of wall time pass with no
picture out (`Timed run saw no video-time progress for 60 wall-clock seconds; stopping`). The run then ends
as a stop does: exit 0, and the archive it had written. An ordinary timed run is armed where its stage's loop
is made. A player scan and the detection benchmark are armed by their first observation instead, and a stage
has no such watchdog while it calibrates. The minute is time in which the run could have played. It begins
where the stage's main loop begins, so the pause for the models before that loop, where a missing detector
engine is built for minutes, is none of it. An ordinary timed run that never gets a first picture is stopped
sixty seconds after its loop began.

While the process is paused (`@process-pause`) the minute starts over at every look of the loop's timer, and
once more where a resume ends that pause. A resume that finds no pause to end, as a second `@process-resume`
of the same generation does, leaves the minute as it is. A resume that fails leaves the pause noted and the
watchdog off, and where `resume_pipeline` failed behind its own request to play, the pipeline can play in
that state. Both supervisors end such a run themselves: the desktop five seconds after a resume it does not
see acknowledged, the web service's with `q`.

A pause an operator made by a key is no time without progress either: the key `p` of the application's
input, or the key P of a window the application made for a render sink, whose keys a thread of that window's
takes. Both keys ask one place, `pause_by_key`, which notes a pause where `pause_pipeline` answered that a
pipeline is paused. It answers so for a pipeline that stood paused already, whoever paused it: the key then
notes a pause it did not make, and the watchdog stays off for as long as that pipeline stands paused.
`resume_by_key`, which the keys `r` and R ask, forgets the note, whatever the pipelines make of the key, and
starts the minute over where there was a note to forget; a key `r` that ended no pause leaves the minute as
it is. The start of a stage's pipelines forgets the note too. The look trusts the note only while a pipeline
of the stage does not play: where every pipeline of the stage is in PLAYING with no change of state under
way, it forgets the note and the minute runs. So nothing that plays the pipelines again under the note keeps
the watchdog from a run that then stalls: a pipeline the application makes again, a resume that does not
pass `resume_by_key`, the process's resume of a pipeline the key `p` was pressed on, or the two handlers
meeting, since the window's thread and the loop's call the pause and the resume with no lock between them.
A pipeline that stands paused under neither a process's pause nor a key's note is still a run that makes no
progress.

Two stretches in which a run is kept from playing on purpose are still inside the minute. While the stitcher
makes the rink mask of an output that a rotation during Play turned, no picture leaves, and nothing of a
rotation starts the minute over: a timed run whose mask takes longer than the minute is stopped in its turn.
And after the sample's timed re-creation of the pipeline (`pipeline.tests.pipeline-recreate-sec`) the new
pipeline counts its position from nought while the place of the last recorded progress is kept, so no
progress is recorded until it has passed that place: where that takes longer than a minute, the run is
stopped.

The cropper also posts synchronous `hstream-operator-selection-phase` messages around scoreboard selection.
The source bin counts nested selections separately from calibration and pause ownership, suspending its audio,
frame-pair, and committed-delivery stall budgets even with unrestricted FAKE or RENDER sinks. Accepting,
cancelling, or failing selection releases that ownership; other active reasons keep their suspension, and the
last release restores stall detection. Recreating the source bin clears selection ownership with the other reasons.
