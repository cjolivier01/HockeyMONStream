# The session comparison

A change that moves code inside the NVIDIA application's own files
(`PipelineApp.cpp`, `configurator.cpp`, `deepstream_app.cpp`, the bin
builders) has to show that the application still behaves as it did. This is
the measure for that: a scripted session of `hstream-cli` is recorded before
the change and after it, and the two are compared in a normal form.

`scripts/session_comparison.py` records and compares.
`scripts/sessions/` holds the sessions, one file a scenario.
`scripts/session_normal_form.yaml` is the table that says what is compared.
[The plan for one application](gpu-backend-one-application-plan.md#unit-8-the-session-comparison)
says which of its units records which session.

It compares what the application prints and leaves behind. It does not look
at a picture or listen to a sound, and it measures no speed:
[the reference run](reference-run.md) does that.
[What it cannot see](#what-it-holds-and-what-it-cannot-see) is a list to read
before a unit takes this for its gate.

## A session

A session is one launch of the application and what is said to it:

```yaml
description: >-
  The three keys, each at its byte.
launch:
  desktop: true
  arguments: ["-g", "{game}", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=60"]
steps:
  - wait: 'Pipeline running$'
    within: 300
  - send: "p"
  - wait: 'Pipeline paused$'
    within: 30
  - send: "q"
  - exit: 120
```

| Step | What the recorder does |
| --- | --- |
| `wait: PATTERN` with `within: SECONDS` | Reads the application's output until a line holds the pattern, and gives up at the deadline. The search begins after the line the wait before it found, so a pattern that names a generation finds that command's answer and no earlier one |
| `send: TEXT` | Writes the text to the application's input, exactly. A key is one byte; a command ends with the `\n` the session writes |
| `signal: INT`, `TERM`, `STOP` or `CONT` | Signals the application's process group, as the desktop does |
| `idle: SECONDS` | Waits. It is for the time a stopped process stays stopped; anything else is waited for by a record |
| `remove: NAME` | Removes the private game's link to a chapter |
| `close: stdin` | Closes the application's input |
| `exit: SECONDS` | The last step of every session: the application has to end within that time |

Every wait has a deadline. A wait that times out, or an application that
ends before the session does, ends the session: the steps after it are
recorded as not reached, and the recorder stops the application. The same
happens when the recorder itself is told to end.

Stopping is an interrupt to the application's process group and, after
`--grace-seconds`, a kill of what is left of the group. A helper that the
application started in a session of its own is not in that group. The
recorder asks the kernel for the orphans of what it starts, as
`common/ProcessGuard` does for the desktop's runner, so such a helper comes
to the recorder when the application ends and is interrupted and killed in
the same way. The limit: a recorder that is itself killed outright ends
nothing.

`launch` says how the application is started.

- `arguments` is the whole command line after the program. `{game}` is the
  private game's name, `{windows}` the preview windows, `{port}` a free port.
- `desktop: true` starts it as the desktop and the web supervisor start it:
  `HSTREAM_UI_PARENT_PID` names the recorder, which is the application's
  parent. That is what makes the application print its startup stages and its
  progress.
- `windows` lists the desktop's preview channels. The recorder makes an X11
  window for each on the caller's display, never maps it, and gives the
  application their numbers. Such a session needs `DISPLAY`, and `XAUTHORITY`
  where the display asks for it.
- `port: true` picks a free port for the launch.
- `environment` sets the launch preferences the desktop exports to its
  runner, and nothing else: `HSTREAM_RENDER_AUDIO_MUTED`,
  `HSTREAM_UI_PREVIEW_OVERLAYS` and `HSTREAM_UI_PREVIEW_RINK_MAP`. Where the
  game, the output, the settings, the caches and the home are is the
  recorder's to say. A session that names any other variable is refused
  before anything is started: one that set `HM_GAME_DIR` would run the
  application on a game outside the work directory.

`lines`, beside `launch` and `steps`, adds line rules to the table for this
session alone, for a launch whose whole output is its answer.

What every recorded application is given, whatever the session:

- A private copy of a saved game: links to the chapters, and the game's
  `_hockeymon` restored from the fixture before every run, so that every run
  opens the same game. Files a run did not change stay in place. The fixture
  is never written.
- Private settings, state, cache, runtime and temporary directories, a
  private runtime cache and output directory, the repository's empty user
  configuration (`scripts/reference_run_user_config.yaml`), and
  `scripts/sessions/silent-sound.conf` as its ALSA configuration, so that it
  plays nothing on the host.
- An environment built from nothing: `HOME`, `PATH`, `USER`, `LOGNAME`,
  `LANG` and `LC_ALL` of the caller's, what the recorder sets and the three
  preferences a session may set. No other variable of the caller's reaches
  it.

The recorder is not the desktop. It starts the application directly, so the
application claims the game itself, as a command-line run does; the desktop
holds the claim and starts its runner through the process guard.

### The sessions

| Session | What it scripts | The plan's unit that asks for it |
| --- | --- | --- |
| `version` | `--version-all`: the versions the application answers with | 12 |
| `runtime-info` | `--tensorrt-runtime-info`: the TensorRT library and the GPU | 12 |
| `backend` | `--benchmark-backend`: the backend's name | 11 |
| `clean` | `--clean`: the stitching artifacts are removed and no pipeline starts | 11 |
| `bounded-run` | The reference run's command for five seconds, under the discard sink. It ends by itself | 11 |
| `archive` | The same five seconds into the 3840x2160 Program archive | 11 |
| `keys` | `p`, `r` and `q`, each at its byte, under the discard sink; a seek, which that sink refuses; the pipeline's graph | 11, 19 |
| `low-memory` | A bounded run under `runtime.gpu_memory_profile=low` | 16 |
| `seek` | Under a render sink without a window: a seek forward, a relative one back to the start, one forward, one into the second chapter, and one while paused, which is refused | 19 |
| `mute` | Under a render sink without a window: mute, a seek, the sound back on, a value the command refuses; the graph after the seek | 21 |
| `source-error` | Program plays to the end of the first chapter, where one camera's second chapter has been taken away | 20 |
| `browser-preview` | `--web-preview-run-id` with no browser connected: the capability, a route change, the layers and their query, each layer's artifact report, the graph | 14 |
| `browser-seek` | A seek in a browser preview: the command's answer, the seek's phases, its completion with the new topology, and progress after it | 14, 19 |
| `desktop-play` | The desktop's four preview windows: paused as the desktop pauses, with the process stopped and continued; the progress reset; a seek; the channels switched; the layers; every channel off and Program on again; the graph | 17, and the design's session |
| `desktop-stitched`, `desktop-camera` | A desktop Play that opens on the Stitched channel, and one on the second camera's: the first picture of each, and the graph | 17 |

Units 13, 15 and 18 name no scenario of their own. They record every
session.

The sinks the sessions use: the discard sink in four (`bounded-run`, `keys`,
`low-memory`, `source-error`), a render sink in five (`seek`, `mute` and the
three desktop sessions), the browser's in two, and the 3840x2160 Program
archive in one. Four launches start no pipeline.

A session waits for work before it goes on. `HSTREAM_PLAYER_OVERLAY`, for
one, is printed at the end only when a picture was drawn, so a session that
stops the application sooner on one run than on the next would have the
record come and go. The sessions wait for the first progress record that
shows time played. The browser session's status timer reports a layer's
artifact only once a picture of the route has been painted, so
`browser-preview` waits for each report before its next command. In the
first recordings it did not: the next command overtook the report in 13 of
38, and in one a seek came before any report.

Two limits of the sessions as they are:

- **A bounded run cannot wait for progress.** On the RTX 4090, 2 of 40
  recordings of `bounded-run` printed no progress record in their five
  seconds. So `bounded-run`, `archive` and `low-memory` hold no progress
  record, and with it no playback horizon. The nine sessions that wait for
  progress hold it.
- **`desktop-play` waits for a channel's `activated` and then for its
  `ready` or `failed`.** The main loop prints the first and the renderer's
  threads the second, so by the code the second can come first, and the
  second wait would then find no line. No recording has that order: the 128
  switches in the 48 recordings of `desktop-play` have `activated` first. A
  recording that has it is set aside by its timed-out wait, as below, and
  not compared. The two waits become one that takes either order when a
  recording shows the need; that takes a host with a desktop session.

## Recording

```sh
scripts/session_comparison.py record \
    --session scripts/sessions/keys.yaml --session scripts/sessions/seek.yaml \
    --cli CLI --state GAME/_hockeymon --chapters GAME/GX*.MP4 \
    --work SCRATCH --out RECORDINGS --runs 10 --tensorrt-cache ENGINES
```

- `CLI` is the `hstream-cli` that was built. A base and a head are each built
  in a checkout of their own, as for the reference run.
- `--state` and `--chapters` are the saved game: the recording and the
  calibration of [the reference run](reference-run.md#inputs).
- `SCRATCH` is a directory on a local disk that the tool makes, or one it
  made before. It refuses any other directory that is not empty.
- `--tensorrt-cache` names an engine cache to use and add to. Without it the
  engines go under `SCRATCH`. The first launch on a cache compiles the
  detector for that GPU, which takes minutes, and that run is then stopped by
  the application's own watchdog: record once before the recordings that
  count. The low-memory profile has an engine of its own.

Each recording is a directory `RECORDINGS/SESSION/N`:

| File | Holds |
| --- | --- |
| `output.log` | Everything the application wrote, standard output and standard error together as the desktop reads them, byte for byte |
| `timeline.log` | The same lines with the time each arrived, and the recorder's own lines between them: what it sent, what each step came to, and how many processes it had to end after the application |
| `recording.json` | The session and its hash, the application and its hash, the command line and environment, each step's outcome and the line a wait found, how the application ended, what the run did to the game's state and what it left in the output directory |

`record` exits 3 when a session did not run to its end, and says so.

## The normal form

`normal RECORDING` prints it. It has these sections:

| Section | Holds |
| --- | --- |
| `session` | The session's name and the hash of its file |
| `steps` | Each step and what it came to: `matched`, `timed out`, `the application ended first`, `sent`, `not reached` |
| `end` | The application's exit status, the signal that ended it, or that the recorder had to stop it |
| `records` | The records and lines the table keeps, in the order they were printed. A [lane](#lanes-where-order-is-given-up-and-how-far)'s records are put at the end of their bounds |
| `game` | What the run did to the game's `_hockeymon`, against the fixture: the names it `removed` and `added`, and the names whose size or time it `changed` |
| `output` | The names of what the run left in its output directory |

`game` and `output` compare names, as they are, and not what a file holds.
A name that the application makes from a hash of what it resolved is a
result: the tracker's settings are written as `play_tracker_config-HASH.yaml`,
the hash is of the document the configurator resolved, and it was one name
in every recording of one build on both hosts. Another tracker document is
another name, and a difference.

### The table

`scripts/session_normal_form.yaml` classifies every `HSTREAM_` record the
application prints in a session. A record keeps all of its text but what a
rule takes out. A record can have several rules, and the first whose
conditions hold applies: `when`, a pattern in the record; `sessions`, the
sessions the rule is for; `found_by_a_wait`, that the record is the line a
wait of the session found.

A field is taken out only where recordings of one session at one commit
differ in it, and the rule says which.

- **A time keeps its place and loses its value**: it reads `*`. These are
  `measured`: `ms` of `HSTREAM_TIMING`, `elapsed_ms` of the seek's records,
  `drain_ms` of a chapter handoff.
- **A count of work reads `*` only in a session that a key ends.** These are
  `counted`: the picture counts of `HSTREAM_PLAYER_OVERLAY`,
  `HSTREAM_PLAYER_PREVIEW` and `HSTREAM_PREVIEW_TRANSPORT`. A session that
  ends its run with a key ends it when the host comes to it, and its
  recordings drew different numbers: in `keys`, each of the nine others
  differs from the first. A run that ends by itself draws the
  same pictures every time: `renders=300` in every recording of
  `bounded-run` and `archive`, 180 in `low-memory`, 826 in `source-error`
  (824 on the Jetson). There the count is compared, and a run that loses a
  picture differs. The rule names its sessions. A count of nothing stays
  where a count is taken out, so a run that drew nothing differs too. A
  session the table does not name has its counts compared until the table
  says otherwise.
- **The progress record that a wait found is kept; progress between two
  waits is dropped.** `HSTREAM_PROGRESS processed_ns=...` records come as
  often as the host is fast. The one a session's wait found is kept with how
  far the run had come and how fast the pictures came taken out
  (`processed_ns`, `remaining_ns`, `fps`, `fps_avg`, `fraction`). What stays
  was one text in every recording of a session on both hosts: the playback
  horizon `total_ns`, the stage, the instances, the generation, the
  topology, and that the first record with time played has no speed yet
  (`speed_x=0.000000 eta_ns=unknown`). A reset acknowledgement,
  `HSTREAM_PROGRESS status=reset` or `status=stale-reset`, stays whole.
- **A JSON record is compared by value**, whatever order its members are
  printed in.
- **The pipeline's graph is compared element by element.** An
  `HSTREAM_PIPELINE_INSPECTOR` answer that holds the graph becomes one line
  for each element (its path, factory, type and state) and one for each
  link, sorted. Two elements that read alike are two lines. The answer lists
  them in the order the pipeline happens to hold them. Inside a camera's
  `uridecodebin` GStreamer names each element it plugs for its factory and a
  counter the two cameras share, on that camera's thread, so such an element
  reads `factory#`. Without this, each of the first recorder's 29 other
  recordings of `keys` differed from the first.
- **One text is dropped besides progress**: `HSTREAM_SEEK_INFERENCE
  element=primary_gie first-buffer-result=ok`, which the detector's recovery
  prints only when the detector answered its first input after a seek with
  the result from before the flush. Its own worker decides that: `seek`
  makes four seeks that succeed, and the ten recordings have the record
  after two, three or four of them. The record with another element or
  another result is kept.
- **A directory of the run is replaced by its name**: `{game}`, `{output}`,
  `{home}` and the others, so that two runs in two places have one form. So
  are the launch's port and window numbers.

What the table does not classify is kept whole, and the comparison fails
with status 2 until it is classified. Nothing is ignored by not being known:

- a record the table does not name;
- a form of a record that none of its rules is for;
- a line that begins as a record does and is not one: the name in another
  case, punctuation glued to it (`HSTREAM_SEEK: ...`, `HSTREAM_SEEK=...`), or
  blanks or an escape sequence before it. A record is `HSTREAM_` and capital
  letters, digits and underscores at the start of a line, and then a blank
  or the line's end. A carriage return begins a line as a line end does.

Some of what the application does is printed outside a record. The table's
`lines` keep those lines:

| Line | Why it is kept |
| --- | --- |
| `Pipeline ready`, `running`, `paused`, `stopped` | The pipeline's state as the application saw it. A `p` or an `r` key answers with nothing else. The function and source line the application prints with it are left out, since every change moves them |
| `runtime ...` | What a command answers where it has no record: a property set, a command refused |
| `ERROR: ...`, `WARN: ...` | An error or a warning the application reports in its own words, without the function and source line |
| `ERROR from ...`, `WARNING from ...`, `Source file error: ...` | What an element posted, as the application reports it |
| `Bounded run: the cameras deliver N pairs` | What a bounded run delivers |
| `App run successful` or `failed`, a line that begins with a status code such as `CANCELLED:`, the watchdog's line | How the launch ended |
| `Removed N ... stitch artifact file(s) from ...` | What a clean says it removed |
| `GPU memory profile: ...`, `TensorRT engine ...` | The memory profile, and the detector's engine by its file name, which holds the batch and the precision. Whether the cache had the engine is left out |
| `Enabled bins:` and the names under it | Which bins the configuration enabled |
| `Lowest common ancestor is: ...`, `Successfully linked pad ...` | How the audio branch was linked |
| `hmstitcher: using ...`, `Stitched canvas size: ...` | The stitcher's input, precision and canvas |
| `URI-playlist source N ...` | Where each camera's reader positioned itself, at the start and at every seek |
| `gstnvtracker: Successfully removed stream ...` | NVIDIA's tracker saying that the seek reset its streams |
| `nvstreammux: Successfully handled EOS for source_id=*` | The end of the stream reaching the mux from a camera. Which camera's came first differs from run to run, so the number reads `*`; that both came, and where among the other records, is compared |
| `WebRTC preview signaling is up` | The browser session's signalling server started |

Every other line is dropped: the SDK's and GStreamer's own output, with
addresses and times in it.

### Lanes: where order is given up, and how far

The application prints from several threads. Two records from two threads
can come in either order, and a comparison that held them to one order would
fail a run against itself. So a rule can put a record in a lane, and a lane
has bounds: the records of the others that its record comes between.

- `from` is the record after which the lane's record may come. A lane
  without one is open from the start.
- `until` is the record it comes before. `past` is a record it may come
  before or right after.

Inside its bounds the record may come anywhere, and it is compared at the
end of them: before the `until` record, or right after the `past` record.
Outside its bounds it stays where it came, so a record that left them
differs. Everything without a lane is compared where it was printed.

A record gets a lane only where recordings of one session at one commit
came in both orders. There are four:

| Lane | Records | Bounds | What showed it |
| --- | --- | --- | --- |
| `preview caps NAME` | `HSTREAM_PREVIEW_RESOLUTION` | From the start of the video stage, or a seek's `sources-create`, to the end of the video stage, or the next `Pipeline running` | Each preview branch reports its size on the thread that feeds it, while the sources are made: 9 of 10 `desktop-stitched`, 8 of 10 `desktop-play` and 3 of 10 `desktop-camera` differed from the first without it |
| `preview seek accepted` | `HSTREAM_PREVIEW_SEEK` with `"status":"accepted"` | Before the `HSTREAM_SEEK_RECREATION status=published` of its seek | The main loop answers once it has started the seek's worker and publishes what the worker made in a later turn, so the code holds that order. The worker prints the seek's phases meanwhile: the answer came before the first phase in 29 recordings of `browser-seek` at the base and after it in 2 |
| `first batch` | `HSTREAM_TIMING scope=startup step=first-batch` | From the start's `decoding` step to right after `Pipeline running` | A probe on the pipeline's thread prints it, the main loop prints `Pipeline running`. It came right after that line in every recording but one of `source-error`, made while the host was out of memory, where it came before `Pipeline ready` |
| `warning` | `WARNING from ...` | From `Pipeline ready`, a seek's publication or a chapter's handoff to the next `Pipeline running` | A camera's reader posts one on its own thread for each chapter it opens. It came before the cameras' positions at every seek but one of the Jetson's twelve, where it came after them |

What had a lane in the first table and has none now:

- The mux's end-of-stream lines. They never moved against the other records
  in any recording. Which camera's comes first does vary, in twelve
  sessions, so the camera's number reads `*` and the line is compared where
  it came.
- A renderer's first picture (`HSTREAM_PREVIEW ... status=ready` or
  `failed`) and the browser session's artifact reports. No recording has
  them in two orders, and the sessions wait for each. They are compared
  where they came.

The first batch says how rare such an order can be: before `Pipeline
running` once in 390 recordings. A unit that meets an order no lane allows
settles it with its base's own recordings, as below.

## Comparing

```sh
scripts/session_comparison.py compare RECORDINGS              # base against base
scripts/session_comparison.py compare BASE-RECORDINGS HEAD-RECORDINGS
```

Every recording of a session that ran to its end is compared with the first
such recording of that session.

| Exit | Means |
| --- | --- |
| 0 | Every recording ran to its session's end, and all of a session's are equal |
| 1 | Two recordings that ran to their end differ, or one side did not record a session |
| 3 | A recording did not run to its session's end and was set aside. The line says how many on each side |
| 2 | A recording cannot be read, or holds a record the table does not classify |

Where two hold, the later in this list is the status: 2 before 3 before 1.

**A recording that did not run to its end is not compared.** A wait timed
out, the application ended before the session did, a signal ended it, or
the recorder had to stop it: such a recording is set aside. `compare` names
it, with its end, the step it stopped at and where it parted from one that
ran to its end, and counts it for its side. Two that stopped alike are not
"equal": nothing of the session was compared. A side with no recording that
ran to its end has nothing to compare, and the command says so.

```text
session browser-seek: set aside, did not run to the session's end: 3 of 20 base, 2 of 20 head
  base/browser-seek/4: signal SIGSEGV; step 5 wait /^HSTREAM_PREVIEW_SEEK .../ within 120 s: the application ended first
    steps:
      5 wait /^HSTREAM_PREVIEW_SEEK .../ within 120 s: matched in base, the application ended first in other
      and 3 of the steps after it not reached on one side
    end: status 0 in base, signal SIGSEGV in other
  ...
session browser-seek: 35 recordings equal (17 base, 18 head)
```

A head's recording that stopped where no base recording did says so: `no
base recording ended this way`.

**Base against base comes first.** Record the base ten times and compare the
recordings with each other. The recordings that ran to their end have to be
equal before a head is compared. A difference there is one of two things:

- Two records came in the other order, or a count differs. If another
  thread than the main loop prints one of the records, that is a lane with
  its bounds; if a key ends the run, the count is that session's to take
  out. The two recordings are the rule's reason, and the table names them.
- A record came and went, or came a different number of times. The session
  went on before the application had done the work the record reports: make
  the session wait for it.

Ten recordings do not show an order that comes once in several hundred runs.
When a later comparison meets one, its base's own recordings settle it in
the same way.

A recording of the base that is set aside is the application's failure or
the host's. Say which, with the recording, and record that session again.
The first recorder met one of each kind: the application's own seek timed
out in one recording while the host was out of memory, and the application
crashed in a browser's seek in others. The second kind does not go away by
recording again, and has a procedure.

### A session that fails at its base

At master the application dies of SIGSEGV in about one seek of a browser
preview in ten ([below](#what-master-does-that-the-recordings-found)).
`browser-seek` sends that seek. It is a gate only under this procedure:

1. **Twenty recordings of the base and twenty of the head**, on one host
   with one recorder. Every other session takes ten of each.
2. **Each side needs ten that ran to the end**, and those are compared as
   any others: the head's have to equal the base's. At one failure in ten,
   fewer than ten of twenty run to the end less than once in a million
   times.
3. **Every recording set aside has to end as a base recording did**: the
   same signal at the same step. A head's that does not is the head's own
   failure, and a difference.
4. **The counts are reported with the comparison**: base N of 20, head M of
   20. A head with five more set aside than its base does not pass. At the
   rate recorded here chance gives that in one comparison of a hundred. The
   unit then records twenty more of each and holds the forty to seven more
   than the base, which chance gives as rarely. A head that fails that too
   fails more often than its base. The unit does not merge until the cause
   is found: it is the unit's change until recordings of the base show the
   same rate.

What the counts can tell: a head that fails four times as often as its base
is found in about seven comparisons of ten at twenty recordings a side, and
in nine of ten at forty. A smaller rise is not found by counting. What holds
a unit there is the third rule and the equality of the recordings that ran
to their end.

Any other session that starts to fail at its base, more than once, comes
under the same procedure, and the page names it here.

### What a difference says

A difference names the section, the record before it and the lines in the
two outputs:

```text
session seek: 2 of 12 recordings differ from base/seek/1 (10 base, 2 head)
  head/seek/1:
    records: 137 in base, 137 in head
      after: Pipeline running
        these two come in the other order:
        base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0 (output.log line 201)
        base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000 (output.log line 203)
```

A record that one side lacks is `only base:` or `only head:`. A command
whose answer never came stops its session at the wait for it, so that
recording is set aside, and the lines under it show the wait and the first
record the other side has:

```text
session desktop-play: set aside, did not run to the session's end: 0 of 10 base, 2 of 2 head
  head/desktop-play/1: stopped by the recorder; step 11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: timed out; no base recording ended this way
    steps:
      11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: matched in base, timed out in head
      and 24 of the steps after it not reached on one side
    end: status 0 in base, stopped by the recorder in head
    records: 314 in base, 75 in head
      after: HSTREAM_PROCESS_PAUSE status=resumed generation=1
        only base: HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1 (output.log line 181)
session desktop-play: no head recording ran to the session's end
```

## What it holds, and what it cannot see

It holds, between two builds:

- which records and kept lines the application prints, with every field the
  table does not take out: statuses, generations, reasons, positions, the
  playback horizon in the progress a wait found;
- their order, but for a lane's records inside its bounds;
- how many pictures a run that ends by itself drew;
- that a key acts at its byte and a command at its line's end, by the waits;
- how the application ended, and whether the session ran to its end;
- which files of the game a run removed, added or changed, and the names of
  what it wrote.

It cannot see:

- **Pictures and sound.** No pixel is read and nothing is played.
- **Time.** Rates and elapsed times are taken out. A change that makes the
  application slower passes here.
- **How many pictures a run drew that a key ended.** The count reads `*` in
  those eight sessions. A unit that changes what is drawn there reads
  `renders` in the two outputs.
- **The playback horizon of a bounded run.** `bounded-run`, `archive` and
  `low-memory` hold no progress record.
- **What the configurator resolved and wrote into the game.** `game` has the
  names of the files and whether each changed. What a changed file holds is
  not compared, but for the tracker's settings, whose name is a hash of
  them. The configurator comparison of
  [the reference run](reference-run.md) and a comparison of the saved
  configuration are the tools for that; units 16 and 18 need them.
- **What an archive holds.** `archive` holds the records of the launch and
  the name of the file it wrote. No frame of the file is counted or read:
  units 11, 18, 20 and 21 probe the archive where they change what goes into
  it.
- **Order against other threads, inside a lane's bounds.** A size report
  that moved within the video stage passes.
- **What is not printed.** A wrong crop with the same records passes. So
  does the detector's recovery after a seek, whose one text is dropped, and
  the accounting of a pause, which has no record.
- **What is printed outside the table's lines.** A change in a line no rule
  keeps passes.
- **A first picture after a switch of channels, on the RTX 4090.** There the
  renderer of the channel a command switches to fails every time under the
  recorder's windows, so a recording holds `activated`, the branch's caps
  and `failed`, and never a first picture. On the Jetson a camera's channel
  and Program show their pictures after a switch, and Stitched fails. A
  switch to Stitched with a picture is recorded on neither host.
- **The desktop and its claim.** The recorder starts the application
  itself. The desktop's process guard, its claim on the game, and Qt are not
  in a session.
- **A browser.** The browser sessions connect no peer: the signalling server
  starts, the routes and layers answer, and nothing is presented.
- **AMD.** The sessions are the NVIDIA application's.
- **What no session does.** Every session plays a saved, calibrated game
  from its two cameras' files. None runs a calibration, a rotation during
  Play, the scoreboard's selector, a recording of telemetry or a managed
  job; none runs a sample feature that unit 13 moves (the broker, cloud
  messages, smart record), or the INT8 sampler of unit 16; none writes an
  archive other than the 3840x2160 Program one; none plays at normal speed;
  none reads a live source. A unit that moves one of those adds a session
  for it.
- **An order that comes once in several hundred runs**, until a recording
  has it, and **a failure that became a little more frequent**, as the
  procedure above says.

## What was recorded

All of it at master `de0d25c2f`, with the reference game, on December 25,
2026. Every comparison here was computed again with the table and the tool
as they are.

### The RTX 4090

Ten recordings of each of the sixteen sessions. 157 of the 160 ran to their
session's end, and each of those is equal to its session's first. The three
others are recordings of `browser-seek` in which the application crashed,
the first finding below; they are set aside.

The thirteen sessions without a window were recorded again with the recorder
as it is now, five times each: 65 recordings, all ran to their session's
end, each equal to its session's first and to the 127 of the ten above that
ran to theirs.

The recorder changed four times that day, and the sessions are as they are
now. Which recorder made what:

| Recorder | What changed | What it recorded |
| --- | --- | --- |
| The first | | 390 base recordings: ten of each of the fifteen sessions of that morning, and twenty more of the twelve without a window, those twenty while the host ran out of memory five times. Two recordings of every session with each of the first four edits below. The Jetson's 81. The thirty recordings of the three desktop sessions among the 160 are from these |
| The second | It waits a moment for the status of an application whose output has closed | The 130 recordings of the thirteen sessions without a window among the 160, and the two browser sessions with each of the first four edits |
| The third | An application that dies of a signal of its own while it is being stopped ended by that signal | Twelve: two of each of six sessions |
| The fourth | A session may set three variables only; the recorder ends what the application left in a session of its own | 26 of the base, two of each of the thirteen sessions without a window, and 104 with the last four edits below |
| The fifth, as it is now | It starts the application with the interrupt and the quit signal as they are by default, whatever the shell that started the recorder left them | 65: five of each of the thirteen sessions without a window |

No change touches what a recording that ran to its session's end holds: the
application's output byte for byte, and each step's outcome. The second
recorder's recordings of the thirteen sessions that ran to their end are
equal to the fourth's and to the fifth's, and the third's to the second's.
The host's desktop session ended at noon, before the desktop sessions could
be recorded again, so those thirty are the first recorder's, and no later
recorder and none of the last four edits has a recording with a window.

Of the first recorder's 390, 360 are of the fourteen sessions that are as
they were. 359 are equal to their session's first. One of `seek` is set
aside: the application's own seek timed out (`first-frame-timeout`) a
minute after the host first ran out of memory. The thirty of the browser
session as it first was, which sent its commands without waiting for the
artifact reports, are not a base for anything: one crashed, and 11 of the
29 others differ from the first by where a report came.

### Edits of the application

Each is one edit of `PipelineApp.cpp` in a scratch build, recorded twice a
session. The first four were compared with the first recorder's base, and
in the browser sessions with the second's. The last four were recorded with
the fourth recorder in the thirteen sessions without a window, and compared
with its base.

| Edit | What the comparison said |
| --- | --- |
| The seek prints its answer before its timing record | `seek`, `mute`, `desktop-play` and `browser-seek` differ: `these two come in the other order`, with both records and their lines, once for each seek |
| `HSTREAM_PROGRESS status=reset` is not printed | `desktop-play`: both recordings set aside, the wait for the reset `matched in base, timed out in head`, `no base recording ended this way`, and the record is the first one `only base` |
| The seek a discard sink refuses answers `local-render-required` where it answered `nonlocal-output-active` | `keys` differs: the base's record `only base`, the head's `only head`, at the same line |
| `p` acts only when a line end follows it | `keys` and `seek`: both recordings of each set aside at the wait for `Pipeline paused`, `no base recording ended this way` |
| A bounded run delivers one picture fewer | `bounded-run`, `archive` and `low-memory` differ: `only base: HSTREAM_PLAYER_OVERLAY renders=300 ...`, `only head: ... renders=299 ...`, and 180 against 179 |
| The tracker's settings are another document | The nine sessions that play differ in `game`: `only base: added hstream-runtime/play_tracker_config-...yaml`, `only head:` the file under another hash |
| Progress reports a playback horizon one second longer | The six sessions that wait for progress differ: the progress record `only base` with `total_ns=5187457837505`, `only head` with `total_ns=5188457837505`. `bounded-run`, `archive` and `low-memory` compare equal, as the limit above says |
| A browser's seek is answered `accepted` after it is completed | `browser-seek` differs: the answer `only base` before the seek's publication, `only head` after its completion |

Every other session compared equal under each edit, with two things that
are not the edits'. Recordings of the edited builds met the crash of a
browser's seek, as the base's did. And in one, the browser session as it
first was sent its seek before any artifact report had come, which is why
that session now waits for them.

The last four have no recording of the three desktop sessions. The test
runs all sixteen session files against a stand-in that can be broken in the
same ways, and lists which sessions see which: by that list the desktop
sessions see another tracker document and a longer horizon as the others do,
and not a lost picture, whose count a key decides there.

### The Jetson

A Jetson Orin, the same master built natively, the first recorder and its
sessions. Thirteen sessions run there: `version`, `runtime-info`, `backend`,
`clean`, `bounded-run`, `keys`, `low-memory`, `seek`, `mute`,
`source-error` and the three desktop sessions. 81 recordings, ten of each
of the six short sessions and three of each of the seven longer ones, each
compared with its session's first: all equal. `desktop-play` switches to a
camera's channel and back to Program there with their first pictures, which
the RTX 4090 host does not show, and recordings of it are kept with the
test.

The other three sessions do not run on that host, each for a reason in the
list below: `archive`, and the two browser sessions, which the application
refuses there before any step. No edit was recorded on the Jetson.

### What master does that the recordings found

None of it is this tool's to change. Each is said as the recordings have
it, and no wider.

- **A browser's seek can crash.** On the RTX 4090 the application died of
  SIGSEGV in a seek of a browser preview in 9 of the 96 recordings of the
  base build that sent one, and in 13 of 128 with the edited builds. Of
  `browser-seek` as it is now: 3 of 34 at the base. The nine, by this
  unit's recordings: `p1-base-monster/browser-preview/21`,
  `t1-monster/browser-preview/3`, `21`, `22`, `28` and `30`, and
  `p2-base-monster/browser-seek/4`, `5` and `6`, three runs in a row. Every
  one of the thirteen printed `*** SIGSEGV received` after the seek's
  `HSTREAM_SEEK_RECREATION status=published` and the `Pipeline running` that
  follows it, and before any `HSTREAM_SEEK_TIMING`. All but one had printed
  the detector's recovery record first (`HSTREAM_SEEK_INFERENCE
  element=primary_gie first-buffer-result=ok`); `t1-monster/browser-preview/21`
  had not. The crash reports of the first twelve were removed from the
  host, so no core of them is kept. The thirteenth's is kept with this
  unit's recordings, with its core: a scratch build whose one edit is a
  number in the progress record. Nobody has read it. No other session died
  of a signal on that host.
- **On the RTX 4090 host, under the recorder's windows, every preview
  renderer after a launch's first fails.** The channel a command switches to
  answers `activated` and then `failed`, `could not make GLX context current
  on the preview window`: 113 of 113 such renderers, with driver 595.112.07,
  while the launch's first channel showed its picture every time. One trial
  logged an X error for a graphics context that no longer exists before each
  failure. Every one of these runs was under windows the recorder made and
  never mapped. No run of the desktop is in the evidence, so whether the
  desktop shows this is not established. `desktop-play` therefore holds the
  route owner's answers and each branch's caps for the later channels on
  that host, and `desktop-stitched` and `desktop-camera` open on those
  channels to hold their first pictures.
- **On the Jetson the Stitched preview failed** in 10 of 10 launches that
  showed it, as the launch's first channel or after a switch: `downstream
  preview flow failed: error`, after `nvbufsurftransform ... Batch sizes
  don't match`. The cameras' channels and Program showed their pictures 20
  of 20 times, also after a switch.
- **On the Jetson the 3840x2160 Program archive failed** in 4 of 4 runs:
  `archive` ended with CUDA errors from the detector
  (`NVDSINFER_CUDA_ERROR`), three times by SIGABRT and once with status 88,
  and with other errors each time. The same five seconds under the discard
  sink, `bounded-run`, ran.
- **On the Jetson the browser preview was refused** in 8 of 8 launches:
  `Could not construct selectable preview: GPU H.264 encoder lacks a
  required low-latency property`, status 9.

The Jetson was shared with builds while it was recorded. The three failures
there came every time, and were not recorded on an idle host.

## Adding a session, a record or a lane

- A new session goes into `scripts/sessions/`. Make every wait name what it
  waits for closely enough to find one line, and wait for work before a step
  that depends on it. A wait looks for its line after the one the wait
  before it found, so two waits are written in the order their lines come.
- A session that ends its run with a key has counts that its recordings do
  not agree on. Until the table names the session in the rules for those
  counts, its base differs from itself; the base's recordings are the
  reason the table gives.
- A record the application prints for the first time fails the comparison
  until `scripts/session_normal_form.yaml` names it. Keep it whole. A field
  is taken out when recordings of one session at one commit differ in it,
  and for the sessions where they do.
- A lane is added for a record that another thread than the main loop
  prints, when a session's recordings at one commit show both orders. It
  gets the narrowest bounds those recordings and the code allow, and its
  `why` names the recordings.
- `//scripts:session_comparison_test` holds every session file against a
  stand-in application: `scripts/session_comparison_testdata/sessions/NAME.txt`
  is what the session says of its launch and what came of its steps. An edit
  of a session file changes that text and fails the test until the text is
  written again, with `SESSION_COMPARISON_REWRITE=1`, and read. The test
  also says which sessions see each of eight ways the stand-in can be
  broken. A new session comes with its text and its line in that list.
- Recordings of the application are kept under
  `scripts/session_comparison_testdata/recordings/`, one of every session
  and the pairs that show why each rule is there. **A recording goes there
  only through `keep`:**

  ```sh
  scripts/session_comparison.py keep RECORDINGS/keys/1 scripts/session_comparison_testdata/recordings/rtx-4090/keys/1
  ```

  The repository is public, and a recording as the recorder leaves it names
  the machine and the person: the account and its home, the host, the
  scratch directories, and the GPU by its identifier, which the application
  prints. `keep` writes `output.log` and `recording.json` with those
  replaced, the same way in both, and the normal form beside them as
  `normal.txt`. It refuses a recording in which it still finds an identifier
  of 32 hexadecimal digits, an identifier in a UUID's form that the session
  did not give itself, a hardware or network address, a home directory, or
  the account's or the host's name, and one whose normal form the rewriting
  would change. The test reads every kept file against the same list. A
  kept recording is not made again when its session file changes: it names
  the file it is of by hash.

`//scripts:session_comparison_test` holds the session and table readers, the
normal form, the comparison's reports, `keep`, the recorder and every
session file against a stand-in application
(`scripts/session_comparison_testdata/stand_in_cli.py`), and the kept
recordings of the application itself: each one's normal form, the pairs of
one build that show why each rule is there, and what the comparison says of
the builds with one edit each. It starts no pipeline.
