# Recovering game ownership

When a game is locked, the toolbar shows **Review ownership…** and explains why
the controls are unavailable. After an interrupted local run, if the recorded
process cannot be verified, the notice directs the operator to **Force release**
once they have checked that the work has stopped. Review opens **Game is busy**.
If cleanup finishes between display and click, Review still opens the dialog.
The next Play is a separate action.

Ownership and cancellation polls take a shared admission lock. The scoreboard
and saved stitching preview can hold the same lock while reading a calibration
snapshot, so a slow read keeps the toolbar in its current state. Admission
changes and game mutations still take the exclusive lock.

The desktop dialog reports the operation, ID, host, PID, ownership start, record
update, boot ID, process start ticks, workflow directory and cancellation intent.
On the recorded local host it checks the boot and `/proc` process identity and
shows the executable if the PID still matches. It does not SSH to remote hosts.
Unknown facts stay unknown; timestamps are not heartbeats and a process state
is not a progress measurement. Paused playback, quiet logs, missing PIDs and
unreachable hosts do not automatically release ownership.

- **Refresh** rereads the record and available local evidence.
- **Request stop** uses this window's ordinary Stop when it supervises the run,
  or records cancellation for a newer pipeline owner. INT8 and experiments
  use Stop in their owning preparation/workflow dialog. NVIDIA and AMD CLI
  control loops observe cancellation; a paused, hung or legacy process may not.
  The claim remains until the supervisor proves descendant shutdown and cleanup.
  Distributed workflows retain their existing monitor cancellation flow.
- **Release verified owner** is available after a verified reboot of the same
  local host, only for a local operation with no distributed workflow directory.
- **Force release** explicitly abandons the displayed owner without asserting
  shutdown. A separate confirmation defaults to Cancel. A surviving process,
  especially an older binary, can still conflict with later work. Stop first
  where possible. This window cannot force-release a run it still supervises;
  use its Stop and wait for cleanup, or reopen the game in a fresh window for
  explicit recovery if that supervisor cannot complete.

Both release actions compare the exact displayed token and revision under the
admission lock. A changed owner requires a fresh inspection. They first persist
`_hockeymon/game-operation-revoked-<token>.yaml`, including the original owner,
reason, actor and timestamp, then unlink the active claim. An interrupted release
can retry against that same audit. Audit failures retain the claim. Revoked
tokens cannot authorize mutations, claim again, or hand off to a successor.
Delayed child admission and later helper permits check the durable authority.
The desktop's stitching cleanup runs in the desktop's own process and has no
permit. Under an admission the window already held it makes the permit's
check itself, and deletes nothing once cancellation has been requested.
Cancellation cannot mark a partial run successfully encoded. Managed receipts
retain the producer token so a separate finalizer cannot resume a revoked run.
Publication and destructive completion cleanup hold admission authority; long
remux/copy work releases it and checks again before committing. Legacy desktop
archive and telemetry finalizers follow the same rule. If authority was revoked
or cancellation requested, they leave named working files in place.
Ordinary completion still requires exact process-guard/kernel proof; recovery is
a separate operator action. Recovery does not delete or publish existing logs,
configuration or named working outputs. Active AMD encodes keep their final
names unpublished, so a force release never publishes one. Ordinary
cancellation closes and discards the incomplete encode. On a filesystem
without `O_TMPFILE` the discard runs during unwinding, so a release that ends
in a fatal signal instead leaves a readable partial encode under a hidden
`.hstream-program-output-*` name, with its quarantine directory. That residue
never takes the destination name, but it is a named working output:
recovery does not remove it, and it needs manual cleanup. This weakens the
earlier guarantee that force release could retain nothing. Releasing does not
automatically start Play.

The NVIDIA pipeline application does not look for a stop request on its main
loop. A look opens the game's private state, takes the shared admission and
reads the owner record: about a dozen file calls, most of them a round trip
when the game is on a file server, and that loop's thread also sends every
frame's metadata to a page. While a stage's loop runs, `StartCancellationWatch`
makes the look on a thread of the library every 0.4 s, counted from the start
of one look to the start of the next: a look that takes longer is followed at
once by the next and never by two. The loop's timer reads what that thread
observed (`CancellationObserved`). When a look first observes a stop, the
watch's thread attaches the timer's check to the stage's main context and does
nothing else, so that only the thread that runs the stage's loop acts on a
stop. That is within 0.4 s and one look of the stop being recorded, as it was,
without the look's time being the loop's. One look more where a look meets an
exclusive admission that the loop's thread itself takes, which that thread's
own look could not meet: such a look reports nothing, and the stop waits for
the next.

The watch runs from just before the loop runs until the loop returns
(`start_stop_watch` in `playPipelines`). Nothing looks in the pause for the
models or while a stage is taken down, as nothing did. A stop recorded then is
found by the watch's first look, which is made as the watch starts, just before
the loop runs, and is acted on when that look returns: at the loop's first
turn, or as soon after it as the look takes. The loop's timer, which made the
look before, is made before the pause and counts from then. Where a stage took
0.4 s or more to reach its loop, the timer was due at the loop's first turn and
made the look there, and the stop is acted on no sooner now. Where the stage
was quicker, the timer was due later, and the stop is acted on sooner now, by
what was left of the 0.4 s. The pause itself ends early only for an interrupt
signal, as it did. A check that no loop made is removed with its stage.

The watch's look holds the shared admission while it waits on the file system.
An exclusive transaction (a claim, a mutation, a completion) that is taken
through the same copy of the library and begins during a look takes the look's
admission away instead of waiting for it, and while that copy is taking an
exclusive admission the watch does not ask for the shared one; a look that lost
its admission reports nothing, as a busy admission does. Under an exclusive
admission that the copy already holds the watch does ask, every period, and the
lock refuses it. Each request is one `flock` call made under a mutex of the
library that every admission takes for a moment when it is taken exclusively
and when it is released, so a thread that begins or ends a transaction can wait
for one such call to return.

That is the state of one copy of the library, and the pipeline process holds
more than one: the program's, in which the watch runs, and one in each plugin
that uses the library, today the stitcher's, the play tracker's and the field
mask's. Each plugin links its own, and the program exports none of its own to
them. An exclusive admission taken through a plugin's copy meets a look as
another process's would: it waits until the look ends, at most one look, or,
asked for without waiting, is refused as busy. For a plugin's own threads that
is what it was when the loop's timer made the look, with two differences. The
timer could not fire while the loop's thread was inside another callback, the
destruction and rebuilding of a graph among them, and the watch looks then too.
And the watch makes its first look as it starts, where the timer made its first
0.4 s after it was made. It is new as well for plugin code that the loop's
thread itself runs, since that thread used to make the look and could not be in
both.

Of the admissions a plugin asks for without waiting, one ends the run when it
stays refused: the play tracker's check of its rink map, which is asked again
every 20 ms for two seconds (`LoadPlaybackRinkMapWhenFree`) before the launch
ends with "Rink-aware framing cannot start: Game admission is busy". That is
what keeps a look from ending a launch: a look holds the admission for
milliseconds, and outlasts two seconds only where the file system holds it that
long. The field mask's authority monitor and the scoreboard selector ask again
when they are refused, too.

With rink-aware framing on, the play tracker makes that check whenever its caps
are set. The pause for the models, in which nothing looks, waits for them only
in the first graph of a stage that prerolls: one with a sink that waits for a
first frame, as the display of realtime playback and the browser preview's
clock do. A rebuilt graph does not go through that pause. Everywhere else the
caps are set when the first frames reach the play tracker: that can be in the
stage's last steps before its loop, and it can be while the loop runs. The
occasions below were found by reading and are no bound on where that can be.
One is the first negotiation of a graph that does not preroll: playback that is
not realtime, a headless render, an encode job unless realtime is asked for and
a graph that calibrates are among them. The others are the rebuilds of the
graph while the loop runs. A seek that rebuilds the graph does so on a worker
thread. The playback restart after a calibration and a periodic recreation are
made by the loop's thread, inside one callback.

While the loop runs a look can meet the check, and the check then asks again.
Where the loop's thread is free at that moment, the loop's timer's look met the
check before, as the watch's does now. At the two rebuilds that the loop's
thread makes, the timer could not fire until the callback returned, which can
wait five seconds for the rebuilt graph to pause; the watch looks in that time,
and its look is new there. So is the watch's first look in a stage whose timer
was not yet due. Whether a launch with rink-aware framing on reaches a
calibration's restart with a rink map that still passes the check was not
established.

How often a look meets the check is a reckoning. The check makes two requests
and a look comes every 0.4 s, so a check at a random moment meets one about
once in two hundred where a look takes 1.1 ms, and about once in thirteen where
it takes 15 ms: the two medians measured for a look's file calls, on two pairs
of hosts. A stage's first negotiation is not at a random moment, since the
stage's first look is close to it, and nobody measured how often those two
meet.

The watch stays within the loop's span so that the pause for the models and the
teardown, where nothing looked before, get no look.

The thread exists only while the program's copy of the library has an
authorization to watch, one registered through it or one that the process
inherited: forgetting an authorization, releasing the admission and the
process's exit end it and wait for it first. Where no watch has a thread, the
read is the look itself on the caller's thread, as before. The AMD
application's control loop and the desktop window make the look themselves.

New owner records use schema 2, adding `started_unix_ms` and
`process_start_ticks`. Schema 1 remains readable, with unknown start identity.
Older readers reject schema 2; update cooperating binaries together.

The browser has the same Review ownership entry, recorded details, Refresh and Request stop.
Its supervisor stores host, PID, boot, process start and start time where known;
HTTP reads do not probe hosts or infer liveness. Stop targets the displayed run
or exact experiment-session revision and preserves backend admission until
verified cleanup. Browser force release is intentionally outside this change:
Slurm capacity, session ownership and late publication remain supervised.
