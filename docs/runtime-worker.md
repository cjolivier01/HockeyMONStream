# Generic runtime worker

Direct task stdout/stderr use synchronous data writes. Live protocol readers on
another NFS client must receive each readiness or acknowledgment record while
the producer is still running; a visible size with buffered, zero-filled data
would otherwise make their incremental readers skip those records permanently.
This applies to direct task logs, not the standalone batch rotation pipe.

Mailbox readers also force directory metadata revalidation before checking for
remote publications. NFS negative lookup caching can otherwise hide a newly
created command, reply or cancellation marker for tens of seconds. The native
worker uses descriptor-bound `statx(AT_STATX_FORCE_SYNC)` on its private protocol
directories, at most once per configured polling interval per directory.
Controllers need the same refresh before waiting for state, replies and terminal
receipts. Existing sequence/token checks, bounded reads and retirement proofs
remain authoritative. HockeyMONWeb's opt-in two-client NFS regression is
`tests/test_webapp_stream_runtime_worker.py::should_exchange_commands_across_independent_nfs_clients`.

`hstream-runtime-worker` is a C++17 execution owner for private shared-storage
jobs. Build it with `make hstream-runtime-worker`; the desktop and Jetson Debian
packages install it under `/opt/hstream/bin` and expose a `/usr/bin` symlink.
It has no Qt, GPU or web-application dependency. Its native children retain their
normal runtime dependencies and allocated GPU environment.

`--capabilities` reports protocol `hstream-runtime-worker-v1` and supported
operations. `--request FILE` consumes an explicit session request. The request
specifies `schema`, opaque `id`, a random hex `token`, an absolute `workspace`,
runtime `files` mapped to SHA-256 hashes, and required `limits`: `poll_ms`,
`retire_ms`, `timeout_ms`, `client_timeout_ms`, `max_bytes`, `max_log_bytes` and
`max_tasks`. Optional `architecture` and `nodes` constrain allocation identity.
Optional `tcp_port` supplies an owned `lease_root` and a half-open port range.
With `local_scratch` set to true the worker tries to create a private
`/var/tmp/hstream-worker-XXXXXX` directory on its host. If creation
fails there, it tries the same pattern under `/tmp`. It sets
`HSTREAM_WORKER_SCRATCH_DIR` for its tasks to that path, or to the empty
string when it has no directory. The controller supplies no path. A task
checks the filesystem and available space before use. The directory gives
no grant to read files through the protocol. The worker pins the directory
and removes it after proving its descendants stopped, including on
cancellation. If the worker itself is killed or cannot prove retirement,
the directory can remain on that host.

Optional `read_files` grants bounded inspection of exact external files, for
example a controller's explicit compute readiness check. It never grants execute
permission; launch still requires the pinned `files` map.
Optional `tools` lists explicit utility aliases to resolve from the allocated
host's absolute PATH entries. The worker records their canonical paths in state,
pins their bytes before becoming ready, and checks those bytes again at launch.
An existing qualified file pin must agree. This supports compute-only native
dependencies without requiring the controller to install them.
There are no implicit processing defaults in the worker.

`compute-files-v1` in `--capabilities` permits an explicit `resolve_files` list
of absolute installed paths. The worker resolves configured symlinks on its own
host, pins the canonical regular files before readiness, and reports the exact
hashes in `state.json`'s `files` map and the path aliases in `tools`. Existing
qualified hashes always win: discovery cannot replace a conflicting pin.
Controllers use this for explicit deployment qualification across different OS
builds, verify the native contract and recheck the captured bytes before adopting
the result. Frozen deployment profiles send the qualified `files` hashes and node and
architecture constraints. Explicit `installation: deployed` standalone profiles
resolve their named executables/configuration per attempt instead, so deployment
updates take effect without copying an installation or rebuilding the registry.
An `architecture: native` profile uses the native worker on the Slurm-selected
computer; the request still restricts eligible nodes and pins all job inputs.
The web service's ordinary jobs have no profile and send no qualified hashes,
node or architecture: each session lists the installed paths in `resolve_files`,
Slurm places the job, and the worker pins what is installed on the computer it
starts on. The request's `files` then hold only pins the service made itself:
the calibration baseline digest it admitted, which stays an exact pin on that
computer; an executable it generated inside the job's directory, when the
request names one; and, for a source tree, which ships no contract, its control
sources as the service host reads them. Before it launches any of the job's
work, the controller reads the contract that computer's package ships, where it
ships one, and asks its exporter, finalizer and adapter for their protocols.
Artifact inspection still rejects leaf symlinks. Executables still run through
their verified descriptors and are checked again before each launch.

The request lives one directory below the workspace. That directory must be
private to the service account. Before accepting commands, the worker validates
the runtime file hashes and allocation identity and takes an exclusive session
lock. Existing session state cannot be replayed.

Controllers atomically publish `commands/00000000000000000001.json` and increasing
sequence numbers. Commands carry the schema, token, sequence, operation and its
arguments. The same filename in `replies/` contains the correlated outcome;
controllers remove consumed replies. Requests and responses are bounded to 4 MiB.
`client.json` contains the session token and an increasing heartbeat sequence.
The `cancel` marker, a signal, expired controller lease or expired session causes
bounded descendant retirement. The heartbeat is an execution lease, not user
authentication. Controllers own user authorization and must keep these directories
inaccessible to other accounts.
Lease reads consume a stable opened snapshot across atomic replacement; token
and increasing-sequence checks still apply. Immutable protocol documents retain
strict pathname and inode checks.

Operations:

- `launch`: unique 32-hex task ID, absolute pinned executable argv, confined cwd,
  stdout/stderr paths, environment overrides and explicit timeout. An explicitly
  admitted compute utility alias may replace the absolute executable name.
- `stdin`, `stdin-close`: bounded base64 input and end-of-input. `accepted` is the
  number of bytes queued, not a native application acknowledgment.
- `signal`, `poll`, `retire-task`: task control and exact retirement state.
- `retire`, `finish`: retire all tasks; Finish also closes the session.
- `forget`: discard a completed task handle; its consumed permit remains.
- `stat` checks a bounded regular file confined to the workspace. It refreshes
  the open descriptor's attributes, checks that the name still agrees and
  compares the expected identity fields on this host. It reads no contents
  and returns no digest. A controller may use this for an input consumed
  only on compute. A shared read still requires a content check. Workers
  supporting the operation set `workspace_stat` to true in `state.json`.
- `inspect`: hash a confined regular file and compare optional expected identity
  fields on the producing host. Pinned runtime files and exact `read_files` grants
  are also eligible. It returns both content and host-local stat data.
- `read`: the same identity check plus at most 1 MiB of base64 content, read through
  the hashing descriptor. Used for readiness configuration, never preview media.
- `http`: bounded GET/POST to an explicit loopback port/path. Proxy settings and
  redirects cannot forward requests off-node.

Each native task has a dedicated `ProcessGuard` subreaper. The executable is
hashed through a pinned descriptor and executed with `fexecve`; original argv
semantics remain available to native resource discovery. The execution child
keeps that descriptor available for shebang interpreters. Forked guards close
other tasks' pipe ends and the outer lock. Guard completion requires root status
and kernel `ECHILD`, so new sessions and detached descendants do not escape
ownership. Missing task evidence triggers outer containment and fails the session.
A request to a task's guard (`signal`, `retire-task`, an expired deadline, and
the session's retirement at `retire`, `finish`, a cancellation or an error) is
a byte in the task's receipt and a wake of that guard, the worker's own child:
the guard acts at once and not at its next reading, up to `poll_ms` later. A
request that is repeated wakes it once.
Task deadline expiry remains distinguishable from ordinary process exit.
Hashing and loopback HTTP continue task supervision between their steps.

Storage accounting (`max_bytes`) reads every directory of the workspace, and on
shared storage each of those reads can wait on the file server. A pass is
therefore taken in slices. Each iteration of the session loop gives it one
polling interval (`poll_ms`) of work, at least one entry, and between two slices
the loop does everything it does between two passes: the deadlines, the lease
and the cancellation watches, task supervision, the look for a command, the
state document. The pass keeps its directories open from one slice to the next,
each opened beneath its parent without following a symlink. The pass counts
every regular file beneath the workspace and any worker scratch directory
in the same pass and ends the session when the combined count
passes `max_bytes`. The next pass begins one second after the last one ended.

Cleanup can remove a temporary directory while the worker has it open.
On NFS the next read can then fail with `ESTALE`. The worker checks the name
through the open parent without following symlinks. If the parent is stale
too, it checks one level higher on the next iteration, within the same slice
budget. Only a missing name (`ENOENT`) lets the walk resume, with the bytes
already counted. The same check applies to a stale entry during lookup or
open, including `fdopendir`. A stale workspace root, a name that still exists
or any other read error ends the session. If a batch or Finish ends the loop
with a check pending, the worker settles that check before reporting success.

What a pass adds, in polling intervals. Between two deadline checks, and between
two looks for a command, a pass in progress adds one slice: a polling interval
of work and the calls for the entry that was under way when it ran out (one
read of the directory, one question about the entry, the opening of a
directory). Everything else between two checks is the loop's own: its wait, its
calls for the cancellation watches, the lease, the directory refresh and the
state document, and whatever a command takes. Those are as long as the file
server makes them: with the pass in slices, two looks were 0.6 to 1.9 s apart
in the seconds of a session in which the server answered slowly. A lease that
runs out during a pass is noticed by the loop's own check: the pass makes none.
A session over its bound is ended by the first pass that reaches the file, the
one under way or the next, so within one second and two passes; and a pass is
as long as its slices and the loop's iterations between them.

The pass asks for an entry's type and size and nothing else (`statx` with
`STATX_TYPE | STATX_SIZE`): they are all it uses. Asked for a file's times as
well, as `fstatat` asks, an NFS client first writes out what a task has written
to the file and waits for all of it, to the end of the file. Where the file
server takes the bytes as fast as the task writes them the wait is short: a
median 136 ms and up to 322 ms for a file a task wrote at 10 MB a second, and
a median 0.6 s for one written at 68 MB a second (236 answers in the 245 s of
the write and its close, the longest 10.1 s). Where the task wrote faster than
the server took them, the answer came when the task had stopped. These were
measured on one compute host (kernel 7.0, the workspace on NFS 4.2), with no
GPU and no pipeline:

- A job that copied 10.2 GiB from its file cache into its workspace had
  written them in a second, and the one `stat` of that file begun in that
  second returned 193.6 s later, when the file was on the server.
- With that host's unwritten data held to 512 MB (`vm.dirty_bytes`, 128 MB
  for the background) the same copy ran at 59 MB a second, and the one `stat`
  returned after 190.0 s, at the end of the copy: with those values the wait
  was as long as the write.
- A session of the worker itself, with HockeyMONWeb's own client on another
  computer, a run directory shaped like a kept Program run and the
  finalizer's remux of an 11 GB recording as its task (`ffmpeg -c copy
  -movflags +faststart`; that host had read the recording minutes before):
  the worker gave no reply to a `poll` begun 2.1 s into the remux, and the
  client gave up after its 30 seconds ("Native command response timed out").

The worker looks for no command during such a call, and the web's supervisor
gives a command 30 seconds. A Program run of a full game ended with that
error after its pipeline had succeeded: 82.8 minutes of game encoded in about
72, then the finalizer's remux of an archive of about 15 GB, which had run
five minutes at about 48 MB a second where the run's record ends, then the
supervisor's report of a command without a reply, sent three minutes or more
into that remux, and nothing published. Its files were removed with it and
its worker was not traced, so what that worker waited on is not known. The
pass's question is the call that the measurements above show waiting that
long, and the session above ends with the same error.

Asked for the type and the size alone, about a file of that size during such
a copy (closed in 77 s that time), an answer took a median 49 ms and 69 ms at
the longest, and the calls of one iteration of a loop made as the worker's
(that question, the folder's opening and reading, the lease, a published
document) took a median 0.5 s together and 0.9 s at the longest. The session
above, with the worker that asks for the type and the size: all 108 calls
answered, a median 1.3 s and 1.8 s at the longest, and the remux ended after
150 s. A call's time there is the client's whole call, with its own
publication of the command and the probe's look at the archive's size, and it
is as long as the file server makes those: in a second such session, in which
the remux took 373 s, 116 calls took a median 3.2 s and 9.3 s at the longest.

What is counted does not change. For a file written on the worker's computer
the size is what its tasks have written, synchronized or not: every answer of
a traced session lay between what the task had written just before and just
after the question, and the last equalled a full `stat` taken after the file
was synchronized. For a file another NFS client writes it is what the file
server has, as a full `stat` gives it: in the runs that measured it, 2.0 s
behind the other computer's synchronized appends at most, 6.0 s where the
file had been quiet for two and a half minutes first, and for appends that
computer had not synchronized as late as it sent them (up to 42 s), with
either question.

A pass therefore writes nothing out, and nothing may rely on one to put a file
on the file server. While it asked for everything a pass did, once for every
file, and a reader on another computer that follows a file its writer never
synchronizes saw the file sooner for it. With one appended to every quarter
second, what the other computer read was a median 0.4 s old and 1.2 s at the
longest in one run, and 0.6 s and 4.9 s in another beside other work on the
writer's computer; with a pass that asked for the size alone, a median 15 s
and 32 to 33 s at the longest in both. What was found of such files, by
reading both repositories: only a session with a storage bound takes passes,
and the sessions of `scripts/hstream_workflow` ask for none; in HockeyMONWeb's
sessions, which do, the files it follows while their writer still has them
open are a run's logs, and whoever opens one synchronizes it. The worker opens
a task's log with `O_DSYNC`. A rotating log the worker writes itself, and it
synchronizes one at each heartbeat when it reports a cursor
(`report_log_cursor`), which is how another computer follows such a log;
HockeyMONWeb asks for none. The finalizer synchronizes the job log it opens
while its job runs, at a look every twentieth of a second when the log has
grown (`docs/web-workflows.md`): the web's supervisor reads a managed run's
session record and every acknowledgment from it against deadlines of 3 and 8
seconds. The one log nobody synchronizes is the Slurm job's own output, which
the web reads for a status text and against no deadline. Nothing else was
found that the web reads from a run before its writer has closed the file,
and a file that was closed without a write delegation is on the file server:
the close waits for it. A file that another computer is to read while its
writer still has it open needs its own synchronization where it is opened. Asking the file system to start the
write-out without waiting for it (`sync_file_range`) is no way to keep a pass
writing files out: it needs the file opened, the close of that descriptor
waits for the write-out as the stat does, and a file that is open cannot be
removed cleanly on NFS, which a task's cleanup would then meet.

Until it was taken in slices a pass ran to its end in one call and made the
deadline check, with its read of the lease, at every directory entry. A local disk
answers those in microseconds. On NFS each read of the lease is an open and a
close that ask the server. A pass over the 170 entries of a Program run made
310 of them: it took 1.1 s on a compute host with no pipeline, a median 2.4 to
3.6 s and up to 16 s beside a running pipeline, and no command was looked for
until it ended, which was 72 to 81 % of two traced runs. The walk itself was a
tenth of a pass. In slices the same workspace takes a median 0.23 s a pass
(0.7 s at the longest seen) and the looks for a command stay a median 32 ms
apart; a workspace ten times that size takes 3.6 s a pass where it took 17 s,
with looks a median 50 ms apart. These are the worker's own calls under
`strace`, with a controller made as HockeyMONWeb's is and a task that sleeps.
In Program sessions on two hosts a pass took a median 0.25 to 0.45 s during
playback where it took 1.6 s. The longest pass of a whole run is no shorter:
5.8 to 15.1 s in six sessions with the change and 7.7 to 11.2 s in three
without it, all but one of them before the first picture, while the run
prepared and its pipeline started, with the worker waiting on a file call in
most of its samples. A pass in slices lasts as long as its own calls and the
commands answered between them: the controller made 25 calls during the pass
of 15.1 s, and at most one during each of the long passes without the change.
So a pass that no longer keeps a command waiting is not thereby short. Those
sessions' passes asked for everything a stat holds. The narrower question is
not there to make such passes shorter, and the sessions do not show that it
does: the longest pass of a session was 3.7 and 4.0 s in the two sessions
whose pass asked for the size alone, and 3.3 to 17.3 s in thirteen with the
full question.
`WorkerStorageTest.py` runs sessions over a directory that a preloaded shim
makes slow to read: commands go on being answered while one pass reads it, a
lease that runs out during a pass ends the session, and the storage bound
holds across the slices of a pass. The answers are counted between the first
name and the last that the pass reads, and none is timed: on a busy computer a
single answer is a second late now and then. The shim notes every name read
beneath the workspace, which is how one pass is told from the next; it notes
no other, since every process that inherits the preload reads directories and
the process guard reads `/proc`. The test also checks that no pass asks for
a file's times, that a file a task is writing counts for what was written,
and what the check of a stale directory above does: a name that is gone lets
the walk go on, and a stale name that is still there, a stale workspace or
another read error ends the session. Its own tests ask for a retirement
limit of five seconds, which gives a retirement ten seconds in all where the
harness's 150 ms gives 0.4 s, for two minutes of session where the harness
gives twenty seconds, and for a minute for a session to end where it gives
five: each of those ran out now and then on the ARM64 build host, and none of
these tests is about them.

`state.json` includes host, boot, PID/start identity, architecture, allocated node,
tasks and optional leased port. `result.json` binds terminal success/error and
retirement proof to the admitted session. Its `elapsed_ms` is how long the
session ran, from the worker process starting to this result, on a steady clock:
the worker starts after any scheduler has placed it, so the number holds no
queue time. Every result carries it, whatever the outcome, and it is for display; a
controller must not make adoption or cleanup depend on it. A scheduler's state alone cannot
authorize artifact adoption; controllers must verify their native/application
receipts after descendant retirement. Loss of proof must retain reservations.

HockeyMONWeb uses the protocol from a service-side coordinator. The worker knows
no Django models, browser commands or camera concepts. It sends no video bytes
through these control documents: native WebRTC owns streaming. Standalone `hstream-workflow` uses the same worker in batch mode. Its Python
controller remains on the service/controller host; compute needs only the native
package and the task's own dependencies.

Optional `batch` admits exactly one task using the ordinary launch `spec` and a
bounded `artifacts` list of `{path, maximum}` declarations. Set `max_tasks` to one
and `client_timeout_ms` to zero: the frozen task runs to completion without a
live controller. Mailbox commands are disabled in this mode. The worker closes
stdin, supervises the same process guards, and hashes declared result files only
after all descendants retire successfully. Task errors, deadlines and cancellation
never publish successful artifact receipts. `--capabilities` advertises
`batch: native-batch-v1`; qualify this version before enabling standalone batches.

Optional `cancel_files` declares exact paths and scalar `match` fields. A matching
document cancels execution; a stale epoch does not. Paths outside the workspace
require an explicit `read_files` grant. Checks continue during startup hashing,
execution and artifact hashing. `cancelled` in the result distinguishes this from
other failures. Every state/result binds `request_sha256` to the exact request
bytes consumed at startup, in addition to the session ID and token.

A launch spec can set `rotate_log: true` with a single combined stdout/stderr path.
The native owner drains a pipe into the current log and one previous `.1` segment,
each bounded by `max_log_bytes`. The child never opens those log paths. Capture
continues during retirement and must reach EOF before completion. A task with
`report_log_cursor: true` publishes its stream ID, segment generation, segment
capacity, current and previous inode, and committed byte count in
`tasks/<task-id>/log.json`. The worker flushes the active segment at heartbeat
and close, and its predecessor before rotation. Each full segment advances the
stream by `max_log_bytes`. A shared reader can join the two retained ranges
before decoding a character that crosses the boundary.
Explicit `unset_environment` names clear inherited settings before applying frozen overrides.

Run `bazelisk test --config=opt //src/libs/runtime_worker:runtime_worker_test`
for the Linux process/protocol integration tests. These tests use CPU helpers;
GPU playback qualification still belongs to the Slurm deployment checks.

Standalone admission validates the worker's translated time limits before
reserving a task: shutdown allowance is at most 600 seconds, and task time plus
both retirement phases and the command allowance must fit within 30 days.
The shared process guard passes absolute phase deadlines through repeated reap
and process-signaling passes. Interrupted waits and continuously exiting children
cannot starve cancellation; an expired proof pass makes one nonretrying kernel
observation and never infers shutdown from an empty process scan.
