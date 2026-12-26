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
recorded as not reached, and the recorder stops the application with an
interrupt and, after `--grace-seconds`, kills what is left of its process
group. The same happens when the recorder itself is told to end.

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
- `environment` adds variables. `lines` adds line rules to the table for this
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
  `LANG` and `LC_ALL` of the caller's, what the recorder sets and what the
  session sets. No other variable of the caller's reaches it.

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
| `browser-seek` | A seek in a browser preview: the command's answer, the seek's phases, its completion with the new topology | 14, 19 |
| `desktop-play` | The desktop's four preview windows: paused as the desktop pauses, with the process stopped and continued; the progress reset; a seek; the channels switched; the layers; every channel off and Program on again; the graph | 17, and the design's session |
| `desktop-stitched`, `desktop-camera` | A desktop Play that opens on the Stitched channel, and one on the second camera's: the first picture of each, and the graph | 17 |

Units 13, 15 and 18 name no scenario of their own. They record every
session.

A session waits for work before it goes on. `HSTREAM_PLAYER_OVERLAY`, for
one, is printed at the end only when a picture was drawn, so a session that
stops the application sooner on one run than on the next would have the
record come and go. The sessions wait for the first progress record that
shows time played. The browser session's status timer reports a layer's
artifact only once a picture of the route has been painted, so
`browser-preview` waits for each report before its next command. In the
first recordings it did not: the next command overtook the report in 13 of
38, and in one a seek came before any report.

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
| `timeline.log` | The same lines with the time each arrived, and the recorder's own lines between them: what it sent and what each step came to |
| `recording.json` | The session and its hash, the application and its hash, the command line and environment, each step's outcome, how the application ended, what the run did to the game's state and what it left in the output directory |

`record` exits 3 when a session did not run to its end, and says so.

## The normal form

`normal RECORDING` prints it. It has these sections:

| Section | Holds |
| --- | --- |
| `session` | The session's name and the hash of its file |
| `steps` | Each step and what it came to: `matched`, `timed out`, `the application ended first`, `sent`, `not reached` |
| `end` | The application's exit status, the signal that ended it, or that the recorder had to stop it |
| `lane main` and one for each other lane | The records and lines the table keeps, in the order they were printed |
| `game` | What the run did to the game's `_hockeymon`, against the fixture: `removed`, `added` and `changed` names |
| `output` | The names of what the run left in its output directory |

### The table

`scripts/session_normal_form.yaml` classifies every `HSTREAM_` record the
application prints in a session. A record keeps all of its text but what a
rule takes out.

- **Progress is dropped.** `HSTREAM_PROGRESS processed_ns=...` records come
  as often as the host is fast. A reset acknowledgement,
  `HSTREAM_PROGRESS status=reset` or `status=stale-reset`, stays.
- **A measured field keeps its place and loses its value**: it reads `*`.
  These are times and counts of work done: `ms` of `HSTREAM_TIMING`,
  `elapsed_ms` of the seek's records, `drain_ms` of a chapter handoff, the
  picture counts of `HSTREAM_PLAYER_OVERLAY`, `HSTREAM_PLAYER_PREVIEW` and
  `HSTREAM_PREVIEW_TRANSPORT`. A record that loses the field itself is
  another record. A number that did not change from run to run is not
  measured: `device-bytes` of `HSTREAM_PLAYER_OVERLAY` stays.
- **A JSON record is compared by value**, whatever order its members are
  printed in.
- **The pipeline's graph is compared element by element.** An
  `HSTREAM_PIPELINE_INSPECTOR` answer that holds the graph becomes one line
  for each element (its path, factory, type and state) and one for each
  link, sorted. The answer lists them in the order the pipeline happens to
  hold them. Inside a camera's `uridecodebin` GStreamer names each element it
  plugs for its factory and a counter the two cameras share, on that
  camera's thread, so such an element reads `factory#`. Without this, nine
  of ten recordings of `keys` differed from the first.
- **One record is dropped besides progress**: `HSTREAM_SEEK_INFERENCE`, which
  the detector's recovery prints only when the detector answered its first
  input after a seek with the result from before the flush. Its own worker
  decides that: six of ten recordings of `seek` had it where the first had
  not.
- **A directory of the run is replaced by its name**: `{game}`, `{output}`,
  `{home}` and the others, so that two runs in two places have one form. So
  are the launch's port and window numbers. In the names of files a run
  left, a run of twelve or more hexadecimal digits reads `*`: such a name is
  a hash of contents or of a path.

A record the table does not name is kept whole, and the comparison fails
with status 2 until it is classified. Nothing is ignored by not being known.

Some of what the application does is printed outside a record. The table's
`lines` keep those lines:

| Line | Why it is kept |
| --- | --- |
| `Pipeline ready`, `running`, `paused`, `stopped` | The pipeline's state as the application saw it. A `p` or an `r` key answers with nothing else. The function and source line the application prints with it are left out, since every change moves them |
| `runtime ...` | What a command answers where it has no record: a property set, a command refused |
| `ERROR: ...`, `ERROR from ...`, `Source file error: ...` | The errors the application reports |
| `Bounded run: the cameras deliver N pairs` | What a bounded run delivers |
| `App run successful` or `failed`, a line that begins with a status code such as `CANCELLED:`, the watchdog's line | How the launch ended |
| `Removed N ... stitch artifact file(s) from ...` | What a clean says it removed |
| `GPU memory profile: ...`, `TensorRT engine ...` | The memory profile, and the detector's engine by its file name, which holds the batch and the precision. Whether the cache had the engine is left out |
| `Enabled bins:` and the names under it | Which bins the configuration enabled |
| `Lowest common ancestor is: ...`, `Successfully linked pad ...` | How the audio branch was linked |
| `hmstitcher: using ...`, `Stitched canvas size: ...` | The stitcher's input, precision and canvas |
| `URI-playlist source N ...` | Where each camera's reader positioned itself, at the start and at every seek |
| `gstnvtracker: Successfully removed stream ...` | NVIDIA's tracker saying that the seek reset its streams |
| `nvstreammux: Successfully handled EOS for source_id=N` | The end of the stream reaching the mux from each camera |
| `WebRTC preview signaling is up` | The browser session's signalling server started |

Every other line is dropped: the SDK's and GStreamer's own output, the
warnings with addresses and times in them.

### Lanes: where order is not compared

The application prints from several threads. Two records from two threads
can come in either order, and a comparison that held them to one order would
fail a run against itself. So a rule can put a record in a lane, and the
order of records is compared **within a lane and never between two**. The
main lane is everything without such a rule: the startup stages, the
stitcher's load, each camera's positioning, the answers to commands, the
seek's phases, the state changes, the end.

A lane gives up the order between its records and all the others, so a
record gets one only where something other than the main loop's own sequence
decides when it is printed: another thread, or a timer. Four lanes were
found by recording: the recordings of one session at master came in both
orders. Two are there by the code alone.

| Lane | Records | What showed it |
| --- | --- | --- |
| `mux N` | The mux's end-of-stream line for camera N | The two cameras' lines in either order in eleven sessions, in 1 to 8 of each one's ten recordings |
| `preview caps NAME` | `HSTREAM_PREVIEW_RESOLUTION` | Each preview branch reports its size on the thread that feeds it: 9 of 10 `desktop-stitched`, 8 of 10 `desktop-play` and 3 of 10 `desktop-camera` differed from the first without it |
| `preview seek accepted` | `HSTREAM_PREVIEW_SEEK` with `"status":"accepted"` | The command's thread answers once it has started the seek's worker, which prints the phases: the answer came after the first phase in 1 of 10 recordings of a browser's seek |
| `first batch` | `HSTREAM_TIMING scope=startup step=first-batch` | A probe on the pipeline's thread prints it, the main loop prints `Pipeline running`: before it in 1 of 30 `source-error`, recorded while the host was out of memory |
| `overlay artifact` | `HSTREAM_PREVIEW_OVERLAY_ARTIFACT` | Nothing in the sessions as they are. The browser session's status timer prints what a painter's thread produced, so a report's place among the main loop's own records is the timer's |
| `preview CHANNEL` | `HSTREAM_PREVIEW ... status=initialized`, `ready` or `failed`, and `HSTREAM_PREVIEW_OVERLAY channel=...` | Nothing yet. `HmGpuPreview.cpp` prints them from the renderer's thread and from the thread that feeds the branch |

The fourth says how rare such an order can be. The first batch came before
`Pipeline running` once in 390 recordings, and a unit that compares a base
with a head records over 300. A renderer's first picture and the status
timer race the main loop in the same way, so their records have a lane
before a recording shows it. The first table also had lanes for the
stitcher's records, each camera's positioning lines and chapter handoff, the
tracker's lines and a renderer's counts. The main thread, or a worker it
waits for, prints all of those in one order, 390 recordings had them in that
order, and they are compared in it.

What a lane gives up is the order between its records and the others'. Where
that order matters, the session waits for it: `desktop-play` waits for a
channel's `activated` and only then for its `ready`, so a renderer that
reported before the command was answered would leave the second wait without
a line to find.

## Comparing

```sh
scripts/session_comparison.py compare RECORDINGS              # base against base
scripts/session_comparison.py compare BASE-RECORDINGS HEAD-RECORDINGS
```

Every recording of a session is compared with that session's first. The
command exits 0 when all are equal, 1 when two differ, and 2 when a recording
cannot be read or holds a record the table does not classify. A session that
only one side recorded is a difference.

**Base against base comes first.** Record the base ten times and compare the
recordings with each other. A difference there is settled before a head is
compared, and it is one of three things:

- Two records came in the other order. If another thread than the main loop
  prints one of them, that is a lane, and the two recordings are its reason.
- A record came and went, or came a different number of times. The session
  went on before the application had done the work the record reports: make
  the session wait for it.
- The application itself failed in one run: it crashed, or a timeout of its
  own ended a seek. That recording differs by its end, and the difference is
  the application's. Say so, and record again.

Ten recordings do not show an order that comes once in several hundred runs.
When a later comparison meets one, its base's own recordings settle it in
the same way.

A difference names the section, the record before it and the lines in the
two outputs:

```text
session seek: 2 of 12 recordings differ from base/seek/1 (10 base, 2 head)
  head/seek/1:
    lane main: 123 in base, 123 in head
      after: Pipeline running
        these two come in the other order:
        base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0 (output.log line 229)
        base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000 (output.log line 231)
```

A record that one side lacks is `only base:` or `only head:`. A command whose
answer never came is told by its wait, and the lanes after it are named and
not listed:

```text
session desktop-play: 2 of 12 recordings differ from base/desktop-play/1 (10 base, 2 head)
  head/desktop-play/1:
    steps:
      11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: matched in base, timed out in head
      and 24 of the steps after it not reached on one side
    end: status 0 in base, stopped by the recorder in head
```

## What it holds, and what it cannot see

It holds, between two builds:

- which records and kept lines the application prints, with every field the
  table does not take out: statuses, generations, reasons, positions;
- their order inside a lane;
- that a key acts at its byte and a command at its line's end, by the waits;
- how the application ended, and whether the session had to stop it;
- which files of the game a run removed, added or changed, and what it wrote.

It cannot see:

- **Pictures and sound.** No pixel is read and nothing is played.
- **Time.** Rates, elapsed times and counts of pictures are taken out. A
  change that makes the application slower passes here.
- **Order between lanes.** A record that moved from before a command's
  answer to after it, in another lane, passes unless the session waits for
  the two in turn.
- **What is printed outside the table's lines.** A change in a line no rule
  keeps passes.
- **What is not printed.** A wrong crop with the same records passes.
- **The desktop and its claim.** The recorder starts the application
  itself. The desktop's process guard, its claim on the game, and Qt are not
  in a session.
- **A browser.** `browser-preview` connects no peer: the signalling server
  starts, the routes and layers answer, and nothing is presented.
- **AMD.** The sessions are the NVIDIA application's.
- **What no session does.** A calibration, a rotation during Play, the
  scoreboard's selector, a recording of telemetry and a managed job are in
  no session: every session plays a saved, calibrated game. A unit that
  moves one of those adds a session for it.
- **An order that comes once in several hundred runs**, until a recording
  has it.

## What was recorded

All of it at master `de0d25c2f`, with the reference game, on December 25,
2026.

### The RTX 4090

Ten recordings of each of the sixteen sessions, each compared with its
session's first: 157 of 160 equal. The three others are recordings of
`browser-seek` in which the application crashed, the first finding below.

The sessions are as they are now. The recorder changed twice that day, both
times in how it tells the end of an application that ends before its
session does: it waits a moment for the status of one whose output has
closed, and one that dies of a signal of its own while it is being stopped
ended by that signal. The three desktop sessions were recorded before the
first change and the thirteen without a window between the two. Neither
change touches a recording that ran to its session's end, and the three that
crashed read `signal SIGSEGV` either way. The host's desktop session ended
before the desktop sessions could be recorded again.

The first recorder made 390 recordings in all: ten of each of the fifteen
sessions of that morning, and twenty more of the twelve without a window,
those twenty while the host ran out of memory five times. 388 are equal to
their session's first. In one the application's own seek timed out
(`first-frame-timeout`), a minute after the first of those five. In one the
application crashed in a browser's seek. A third had the first batch before
`Pipeline running`: it is the reason for that lane, and is equal with it.

### Four edits of the application

Each is one edit of `PipelineApp.cpp` in a scratch build, recorded twice a
session and compared with the base's ten:

| Edit | What the comparison said |
| --- | --- |
| The seek prints its answer before its timing record | `seek`, `mute`, `desktop-play` and the browser's seek differ: `these two come in the other order`, with both records and their lines, once for each seek |
| `HSTREAM_PROGRESS status=reset` is not printed | `desktop-play` differs: its wait for the reset `matched in base, timed out in head`, and the record is the first one `only base` |
| The seek a discard sink refuses answers `local-render-required` where it answered `nonlocal-output-active` | `keys` differs: the base's record `only base`, the head's `only head`, at the same line |
| `p` acts only when a line end follows it | `keys` and `seek` differ: the wait for `Pipeline paused` `matched in base, timed out in head` |

Every other session compared equal under each edit, with two things that
are not the edits'. Three recordings of the edited builds met the crash of a
browser's seek, as the base's did. And in one, the browser session as it
first was sent its seek before any artifact report had come, which is why
that session now waits for them.

### The Jetson

A Jetson Orin, the same master built natively, the first recorder and its
sessions. Thirteen sessions run there: `version`, `runtime-info`, `backend`,
`clean`, `bounded-run`, `keys`, `low-memory`, `seek`, `mute`,
`source-error` and the three desktop sessions. 81 recordings, ten of each
of the six short sessions and three of each of the seven longer ones, each
compared with its session's first: all equal. `desktop-play` switches to a
camera's channel and back to Program there with their first pictures, which
the RTX 4090 host does not show, and a recording of it is kept with the
test.

The other three sessions do not run on that host, each for a reason in the
list below: `archive`, and the two browser sessions, which the application
refuses there before any step. The four edits were not recorded on the
Jetson.

### What master does that the recordings found

None of it is this tool's to change.

- **A browser's seek can crash.** The application died of SIGSEGV in a seek
  of a browser preview, right after the detector's recovery record
  (`HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok`), in
  9 of 85 recordings of such a seek on the RTX 4090, 3 of them among the
  ten of `browser-seek`. The comparison tells such a
  recording by its end, `signal SIGSEGV`, and by the seek's wait.
- **On the RTX 4090 host every preview renderer after a launch's first
  fails.** The channel a command switches to answers `activated` and then
  `failed`, `could not make GLX context current on the preview window`. The
  launch's first channel shows its picture. An X error for a graphics
  context that no longer exists arrives while the second renderer is made,
  and the renderer takes any X error in that window for its own (driver
  595.112.07). `desktop-play` therefore holds the route owner's answers and
  each branch's caps for the later channels on that host, and
  `desktop-stitched` and `desktop-camera` open on those channels to hold
  their first pictures.
- **On the Jetson the Stitched preview fails.** `desktop-stitched` and the
  switch in `desktop-play` answer `failed`, `downstream preview flow failed:
  error`. The cameras' channels and Program show their pictures there, also
  after a switch.
- **On the Jetson the 3840x2160 Program archive fails.** `archive` ends with
  CUDA errors from the detector (`NVDSINFER_CUDA_ERROR`), by SIGABRT or with
  status 88, and with other errors each time. The same five seconds under
  the discard sink, `bounded-run`, run.
- **On the Jetson the browser preview is refused**: `Could not construct
  selectable preview: GPU H.264 encoder lacks a required low-latency
  property`, status 9.

## Adding a session, a record or a lane

- A new session goes into `scripts/sessions/`. Make every wait name what it
  waits for closely enough to find one line, and wait for work before a step
  that depends on it. A wait looks for its line after the one the wait
  before it found, so two waits are written in the order their lines come.
- A record the application prints for the first time fails the comparison
  until `scripts/session_normal_form.yaml` names it. Keep it whole unless a
  field is a time, a count of work or a name of the run.
- A lane is added for a record that another thread than the main loop
  prints. Its `why` names the session whose recordings at one commit showed
  both orders, or the thread and that no recording has shown it.
- `//scripts:session_comparison_test` has a line of the application's for
  every rule, and fails for a rule without one.
- One recording of every session is kept under
  `scripts/session_comparison_testdata/recordings/`, as the recorder left it:
  its `output.log` and `recording.json`, and its normal form beside them as
  `normal.txt`. A new session comes with one. A kept recording is not made
  again when its session file changes: it names the file it is of by hash.

`//scripts:session_comparison_test` holds the session and table readers, the
normal form, the comparison's reports, the recorder against a stand-in
application (`scripts/session_comparison_testdata/stand_in_cli.py`), and the
kept recordings of the application itself: each one's normal form, the pairs
of one build that show why each order rule is there, and what the comparison
says of four builds with one edit each. It starts no pipeline.
