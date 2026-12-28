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
without the look's time being the loop's. One look more where an exclusive
admission that any thread takes through the program's own copy of the library
begins during a look: that look loses its admission and reports nothing, and
the stop waits for the next. That is new. The loop's timer's look kept its
admission against such a request, which was refused or waited, and answered.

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
And in a stage that reaches its loop in under 0.4 s the watch's first look,
made as the watch starts, comes where the timer's was not yet due. It is new as
well for plugin code that the loop's thread itself runs, since that thread used
to make the look and could not be in both.

Of the admissions a plugin asks for without waiting, the play tracker's check
of its rink map is the one whose refusal can end a run. It asks again when it
is refused. Where a look can meet it, and what the asking again does about
that, is analysed at the end of this document. The watch stays within the
loop's span so that the pause for the models and the teardown, where nothing
looked before, get no look.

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

## The watch's look and the play tracker's rink map: an analysis by reading

What follows was found by reading the code at the commit that moved the look
off the pipeline's main loop, and was brought up to date when the play
tracker's check came to ask again at the lock. It is an analysis and not a
specification. The occasions it names are those that were found, not a bound on
where the thing can happen, and a later change can make a sentence of it
untrue.

**The check.** With rink-aware framing on, the play tracker checks its saved
rink map whenever its caps are set. The check takes the game's exclusive
admission without waiting, twice in one load, through the copy of the library
that the play tracker's plugin links, so a look that holds the shared admission
at that moment refuses it. Refused, the play tracker asks again at the lock
(`LoadPlaybackRinkMapWhenFree`): it makes the load once and repeats the refused
request every few milliseconds, until it has been refused for two seconds in
all, and then the launch ends with "Rink-aware framing cannot start: Game
admission is busy". The field mask's authority monitor and the scoreboard
selector ask again when they are refused, too.

**What the asking again does.** A refused request waits at its lock for the
look to pass, and the load goes on from there. It did not always. The play
tracker first began the whole load again every 20 ms, for two seconds. That was
enough where a load is quick: some sixty refused loads fit into the two seconds
where each file call takes a millisecond, and looks that begin 0.4 s apart
cannot refuse them all. It was not enough on a slow file system, because a load
that was refused had to be made again from its start, and a load is some forty
round trips. A probe ran the real check against a stand-in for the look, with a
delay added to the check's `open`, `openat` and `flock` calls: a load makes 39
of them, eight before its first request for the admission. Of sixty askings of
two seconds each, the form that began the load again was refused to the end in
37 with 40 ms added to each of those calls. With 25 ms it was refused to the
end in one, and that was the first asking of its run, which is of another load:
on a game just made the recoveries write their markers, and that load makes 50
of those calls where a later one makes 39. Of the 59 askings after it, none was
refused to the end. The form that asks again at the lock was refused to the end
in none, with either. The look in those runs is a stand-in with a round trip of
25 ms, and the delays were made, not met. The loop's timer's look refused the
earlier form in the same way where the loop's thread was free, so that failure
did not come with the watch. A holder that stays for two seconds of refusals
still ends the launch.

**When the caps are set.** The pause for the models, in which nothing looks,
waits for the play tracker's caps only in the first graph of a stage that
prerolls. A graph prerolls when it has a sink that waits for a first frame, as
the display of realtime playback and the browser preview's clock do, and no
live source: with a camera or a network stream as a source, GStreamer answers
at once that the pipeline does not preroll, whatever its sinks. That is
GStreamer's rule and was not probed here. A rebuilt graph does not go through
that pause, and on an integrated GPU that is not ARM64 no pause is made.
Everywhere else the caps are set on one of the graph's own threads when the
graph negotiates, which can be in the stage's last steps before its loop and
can be while the loop runs. Found by reading, and no bound:

- the first negotiation of a graph that does not preroll: playback that is not
  realtime, playback from live cameras, a headless render, an encode job unless
  realtime is asked for, and a graph that calibrates are among them;
- a seek that rebuilds the graph, on a worker thread;
- the playback restart after a calibration, which the loop's thread makes
  inside one callback;
- a periodic recreation, made in the same way. Only tests ask for one
  (`pipeline.tests.pipeline-recreate-sec`); neither the desktop nor the web
  service sets it;
- a second setting in a graph that is kept. A stitcher that fixes its canvas at
  run time, as a one-pass calibration without a canvas and a pending reframe
  do, negotiates first with the cameras' size and publishes new caps when it
  has its canvas. The play tracker after it has its caps set twice, the second
  time while the loop runs.

**What the watch adds to the loop's timer here.** Where the loop's thread is
free when the caps are set, the loop's timer's look met the check before, as
the watch's does now. New with the watch is every setting of the caps that
falls while the loop's thread is inside one of its callbacks, where the timer
could not fire and the watch looks. The two rebuilds that the loop's thread
makes are such callbacks, and can wait five seconds for the rebuilt graph to
pause; a first negotiation, or the stitcher's second setting of the caps, can
fall into any other. New as well is the watch's first look in a stage that
reaches its loop in under 0.4 s, where the timer's was not yet due. Not
established: that a launch with rink-aware framing on reaches a calibration's
restart, or the second setting of the caps, with a rink map that still passes
the check.

**How often a load meets a look.** A reckoning. One load makes two requests and
a look comes every 0.4 s, so a load at a random moment meets a look about once
in two hundred where a look takes 1.1 ms, and about once in thirteen where it
takes 15 ms: the two medians measured for a look's file calls, on two pairs of
hosts. One request alone meets a look half as often. That takes the admission
as held for the whole look, and it is held for less than half of one. A stage's
first negotiation is not at a random moment, since the stage's first look is
close to it, and nobody measured how often those two meet.
