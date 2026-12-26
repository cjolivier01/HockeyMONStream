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
before a unit takes this for its gate, with a table of the plan's units and
what a recording shows of each.

## A session

A session is one launch of the application and what is said to it:

```yaml
description: >-
  The three keys, each at its byte.
launch:
  desktop: true
  game: true
  arguments: ["--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=60"]
steps:
  - wait: 'Pipeline running$'
    within: 300
  - send: "p"
  - wait: 'Pipeline paused$'
    within: 30
  - send: '@inspect-pipeline 9 0 1'
  - wait: '^HSTREAM_PIPELINE_INSPECTOR \{.*"requestId":9[,}]'
    within: 30
  - send: "q"
  - exit: 120
```

| Step | What the recorder does |
| --- | --- |
| `wait: PATTERN` with `within: SECONDS` | Reads the application's output until a line holds the pattern, and gives up at the deadline. The search begins after the line the wait before it found, so a pattern that names a generation finds that command's answer and no earlier one |
| `send: KEY` | Writes one key of the list below to the application's input, as its byte |
| `send: '@COMMAND ...'` | Writes one command of the list below, in its one spelling, and a line end after it: the application reads a command at its line's end |
| `signal: INT`, `TERM`, `STOP` or `CONT` | Signals the application's process group, as the desktop does |
| `idle: SECONDS` | Waits. It is for the time a stopped process stays stopped; anything else is waited for by a record |
| `remove: NAME` | Removes the private game's link to a chapter, once. A name that is not one of the game's chapters is refused before the application is started |
| `close: stdin` | Closes the application's input. No `send` follows it |
| `exit: SECONDS` | The last step of every session: the application has to end within that time |

Every wait has a deadline. A wait that times out, or an application that
ends before the session does, ends the session: the steps after it are
recorded as not reached, and the recorder stops the application.

### The schema: everything a session file may hold

**A session file is held to a schema, key by key, and the tool reads nothing
else.** Each key takes a closed vocabulary: a flag, a name of a list, a
value that a pattern matches whole. A key, a form or a value that is not in
the schema is refused when the file is read, before anything is started. So
"can a session do this" has one place to be answered: this text, which
`scripts/session_comparison.py schema` prints from the lists the reader
uses.

```text
A session file is one YAML mapping of the keys below. A key that is not below is refused, and so is a
key given twice, a value of another form and a value that its pattern does not match whole. A pattern
is read in ASCII: a digit is one of ten.

description  text. It changes nothing.
launch       a mapping:
  desktop      true or false. True: launched as the desktop launches, with the recorder as the parent
               the desktop's protocol names.
  game         true or false. True: the recorder puts its private game, `-g session`, first on the
               command line. No argument names a game.
  port         true or false. True: the recorder chooses a free port for the `{port}` of an argument.
  windows      a list of channel names ([a-z][a-z0-9]{0,31}), each once: the recorder makes a
               window for each, for the `{windows}` of an argument.
  arguments    a list of these options, each at most once:
                 --version-all
                 --tensorrt-runtime-info
                 --benchmark-backend
                 --clean
                 --show
                 --headless-render-video
                 --enable-sources=VALUE                      the kind of source the sessions play, URI-MULTIPLE     URI-MULTIPLE
                 --enable-sinks=VALUE                        sinks of FAKE, RENDER, WEBRTC, ENCODE_PROGRAM_4K_FILE  (?:FAKE|RENDER|WEBRTC|ENCODE_PROGRAM_4K_FILE)(?:,(?:FAKE|RENDER|WEBRTC|ENCODE_PROGRAM_4K_FILE))*
                 --start-time=VALUE                          a time in seconds or as H:MM:SS                        [0-9]+(?:\.[0-9]+)?|[0-9]+:[0-5][0-9](?::[0-5][0-9])?(?:\.[0-9]+)?
                 --ui-preview-windows=VALUE                  the recorder's windows, {windows}                      \{windows\}
                 --ui-preview-active=VALUE                   a channel's name                                       [a-z][a-z0-9]{0,31}
                 --web-preview-run-id=VALUE                  a run's identifier                                     [0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}
                 -t VALUE                                    whole seconds, as the next argument                    [0-9]{1,9}
                 --options=telemetry.enabled=VALUE           0 or 1                                                 [01]
                 --options=pipeline.hmaudio.enable=VALUE     0 or 1                                                 [01]
                 --options=runtime.gpu_memory_profile=VALUE  a memory profile                                       auto|low|standard
                 --options=pipeline.sink4.webrtc-port=VALUE  the recorder's port, {port}                            \{port\}
  environment  a mapping of these names to strings:
                 HSTREAM_RENDER_AUDIO_MUTED   0 or 1                   [01]
                 HSTREAM_UI_PREVIEW_OVERLAYS  layer names, or nothing  (?:[a-z]+(?:,[a-z]+)*)?
                 HSTREAM_UI_PREVIEW_RINK_MAP  0 or 1                   [01]
lines        a list of rules, each `match: PATTERN` and `why: TEXT` and no other key. A line of the
             output that no rule of the table matches and PATTERN is found in is kept, whole, where
             it came. PATTERN names no `{kind}`: nothing is taken out, nothing is dropped, nothing
             moves, and such a line is no bound of a lane.
steps        a list of steps. Each is a mapping of one of these keys:
  wait: PATTERN   with `within: SECONDS`, above 0 and at most 3600. Waits for the next line of the
                  output that PATTERN, a regular expression of Python's, is found in. A pattern reads
                  the output and does nothing else. One that backtracks without end on a line holds
                  the recorder for as long: its deadline and a signal to the recorder wait with it.
  send: KEY       one key, written to the application as its byte:
                    p  pauses the pipeline
                    r  resumes it
                    q  ends the run
                    h  prints the keys
  send: COMMAND   one command, in this one spelling, written to the application with a line end after it.
                  `moves` marks a command that changes where the run is:
                    @seek POSITION-NS GENERATION    moves
                    @seek-relative DELTA-NS GENERATION    moves
                    @process-pause GENERATION
                    @process-resume GENERATION
                    @reset-progress-rate GENERATION
                    @set-render-audio-muted MUTED
                    @set-preview-active CHANNEL GENERATION
                    @set-preview-overlays GENERATION PLAYERS PLAY RINK
                    @set-player-drawing GENERATION LAYERS
                    @inspect-pipeline REQUEST STAGE GENERATION
                    @set-property ELEMENT PROPERTY=VALUE
                    @preview-seek {"version":VERSION,"run":RUN,"stage":STAGE,"topology":DIGITS,"requestId":REQUEST,"positionNs":DIGITS}    moves
                    @preview-route {"version":VERSION,"run":RUN,"stage":STAGE,"topology":DIGITS,"requestId":REQUEST,"operation":DIGITS,"channel":CHANNEL}
                    @preview-overlays {"version":VERSION,"run":RUN,"stage":STAGE,"topology":DIGITS,"requestId":REQUEST,"generation":DIGITS,"players":BOOLEAN,"play":BOOLEAN,"rink":BOOLEAN}
                    @preview-overlays-query {"version":VERSION,"run":RUN,"stage":STAGE,"topology":DIGITS,"requestId":REQUEST}
                  The kinds of an argument:
                    GENERATION, LAYERS, MUTED, PLAY, PLAYERS, POSITION-NS, REQUEST, RINK  a whole number                                [0-9]{1,19}
                    DELTA-NS, STAGE                                                       a whole number, with a minus sign or without  -?[0-9]{1,19}
                    CHANNEL                                                               a channel's name                              [a-z][a-z0-9]{0,31}
                    ELEMENT                                                               an element's name                             [a-z][a-z0-9_]{0,63}
                  PROPERTY=VALUE is one of:
                    exposure=VALUE                         a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    shadow-lift=VALUE                      a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    shadow-lift-black-point=VALUE          a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    fixed-edge-rotation-angle=VALUE        a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    fixed-edge-rotation-angle-left=VALUE   a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    fixed-edge-rotation-angle-right=VALUE  a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    dynamic-acceleration-scaling=VALUE     a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    draw=VALUE                             a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    player-drawing-layers=VALUE            a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    show-player-tracking=VALUE             a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    show-play-tracking=VALUE               a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    show-rink-mask=VALUE                   a decimal number                         -?[0-9]{1,9}(?:\.[0-9]{1,9})?
                    scoreboard-position=VALUE              upper-left, upper-center or upper-right  upper-(?:left|center|right)
                  A JSON object has exactly its fields, in their order, and no blank. The kinds of a field:
                    VERSION  the number 1                           1
                    STAGE    a whole number                         -?[0-9]{1,9}
                    RUN      a run's identifier, in quotes          [0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}
                    DIGITS   a whole number as a string, in quotes  [0-9]{1,19}
                    REQUEST  a request's name, in quotes            [A-Za-z0-9-]{1,32}
                    CHANNEL  a channel's name, in quotes            [a-z][a-z0-9]{0,31}
                    BOOLEAN  true or false
  signal: NAME    one of INT, TERM, STOP, CONT, to the application's process group.
  idle: SECONDS   above 0 and at most 60.
  remove: NAME    the name of one of the game's chapters, with no `/` in it, which is then taken out of the
                  private game. A chapter is removed once.
  close: stdin    closes the application's input. Once, and no send follows it.
  exit: SECONDS   above 0 and at most 3600: the application has that long to end. The last step,
                  and the only exit.
The step after a command that moves is the wait for its answer, in this spelling, with the command's own
argument or field of that name where the braces are:
  @seek           wait: '^HSTREAM_SEEK status=\w+ generation={generation} '
  @seek-relative  wait: '^HSTREAM_SEEK status=\w+ generation={generation} '
  @preview-seek   wait: '^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"{requestId}")(?=.*"status":"(completed|failed)")'
and `wait: '^HSTREAM_PROGRESS processed_ns=[1-9]'` follows before the next command that moves and before the exit.
```

`scripts/session_comparison_testdata/schema.txt` is the same text, and the
test fails when the tool prints another: a change of what a session may say
is a change of that file, and is seen. The test also holds each list by
name, and each key with the forms it refuses.

Three keys are free text, and each can do one thing only:

- `description` changes nothing.
- A `wait`'s pattern and a line rule's are regular expressions. A pattern
  reads lines; it can make the recorder wait, or keep a line, and nothing
  else. One that backtracks without end on a line holds the tool for as
  long, a wait's deadline and a signal to the recorder included: such a
  recorder is ended by SIGKILL, and the kernel then ends the application.
- `why` changes nothing.

**What a session sends is one key or one command, parsed.** A `send` is
never text that is written as it stands. The reader takes it for a key of
the list, or for a command of the list with each argument of its kind, and
the recorder writes what it read in one spelling: the key's byte, or the
command's name and arguments with one blank between them and a line end
after them. A blank or a tab after the `@`, a key or a line end before it,
two commands in one send, half a command, a line end of the session's own:
each is refused, because none is that one spelling. A browser's request is
one JSON object with exactly its fields, in their order and without a
blank, each field of its kind; the same object in another spelling is
refused.

No argument and no field is a path, and none is free text. What the
application's own tables have and the lists do not:

| Not on the lists | Why |
| --- | --- |
| `@capture-preview-frame CHANNEL PATH` | It writes a picture to any path |
| The property `runtime-tuning-config-file` | Its value is a path, which the application reads |
| `@set-render-window WINDOW` | It names a window of the caller's display |
| `@inspect-set-property`, `@inspect-properties` | An element's path, a property and a value as free text |
| The properties `stitched-output-epoch`, `scoreboard-perspective-polygon` | An authorization's text; a list of corners |
| The property `scoreboard-reselect` | It starts the scoreboard's selector: a server and a browser |
| `@set-properties`, `@set-tone-controls`, `@query-tone-controls`, `@scoreboard-presented`, and the browser's `@web-rotation-controls`, `@web-camera-controls`, `@web-scoreboard`, `@web-player-drawing` with their queries | No session sends them yet |
| The keys `c`, `z` and the digits | They choose a tile of a tiled display, which the game's graph has none of |

A unit whose session needs one of the last two rows adds it to the tool's
lists with the kind of each argument, and the kept schema text and the
test's lists change with it. A command or a property whose value is a path
is not added as it is: the path would have to be the recorder's own, a
place the recorder makes under its directories and names for the session,
as it names the game.

**A command that changes where the run is, is followed by the wait for its
answer and then by a wait for progress.** `@seek`, `@seek-relative` and
`@preview-seek` move a run, and the application has no other command that
does. The reader knows them as parsed commands, not by how a text begins.
The step after one is the wait for its answer, in the one spelling the
schema gives, with the command's own generation or request in it. Before
the next such command and before the session's end comes
`wait: '^HSTREAM_PROGRESS processed_ns=[1-9]'`, in that spelling and no
other: the next progress record with time played. That record says where
the run is, in which topology and under which playback horizon, and it is
kept. A wait for progress before the answer does not count: a record from
before the seek would satisfy it. So no session can leave a seek's progress
out of its recordings.

### What a session may say of its launch

- `game: true` gives the launch the recorder's private game. The recorder
  writes `-g session` first on the command line. **A session never names a
  game.** `-g` and `--game-id` in every spelling, with the value in the next
  argument, behind `=` or glued on, are refused by name, and so is `{game}`.
- `arguments` is a list of these options and no others, each at most once
  and with a value of its kind:

  | Option | Value |
  | --- | --- |
  | `--version-all`, `--tensorrt-runtime-info`, `--benchmark-backend`, `--clean`, `--show`, `--headless-render-video` | none |
  | `--enable-sources=` | `URI-MULTIPLE` |
  | `--enable-sinks=` | one or more of `FAKE`, `RENDER`, `WEBRTC`, `ENCODE_PROGRAM_4K_FILE` |
  | `--start-time=` | seconds, or `H:MM:SS` |
  | `-t` and the next argument | whole seconds |
  | `--ui-preview-windows=` | `{windows}`, the recorder's windows |
  | `--ui-preview-active=` | a channel's name |
  | `--web-preview-run-id=` | a run's identifier, in a UUID's form |
  | `--options=telemetry.enabled=`, `--options=pipeline.hmaudio.enable=` | `0` or `1` |
  | `--options=runtime.gpu_memory_profile=` | `auto`, `low` or `standard` |
  | `--options=pipeline.sink4.webrtc-port=` | `{port}`, the recorder's port |

  None takes a path or a URI. Every other option is refused by name before
  anything is started: a configuration file, a settings overlay, an input
  URI, a setting that names a root. So is an option given twice, of which
  the application would take the second. A value is told in ASCII: a digit
  of another script is no digit. A unit whose session needs another option
  adds it to the tool's list, with the kind of value it takes, and the test
  holds the list by name.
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
  runner, and nothing else: `HSTREAM_RENDER_AUDIO_MUTED` (`0` or `1`),
  `HSTREAM_UI_PREVIEW_OVERLAYS` (layer names) and
  `HSTREAM_UI_PREVIEW_RINK_MAP` (`0` or `1`). A session that names any other
  variable, or gives one of these another kind of value, is refused.

`lines`, beside `launch` and `steps`, adds line rules for this session
alone, for a launch whose whole output is its answer. **A session's rule
keeps a line, whole, and does nothing else.** It is a pattern and a reason.
It comes behind the table's rules: a line that a rule of the table matches
is the table's, kept, dropped or with a value taken out as the table says.
A line that no rule of the table matches and the session's pattern is found
in is kept as it was printed and compared where it came; it is no bound of
a lane. A session's rule that says `keep: false`, takes a `{kind}` out or
names a lane is refused, in the file and in a recording: everything that
drops, stars or lets a record move is in the table, where the test asks the
kept recordings for its evidence.

### What the recorder does about the game

Where the game, the output, the settings, the caches and the home are is the
recorder's to say, and a session file has no word for any of them. The
recorder does not rest on that alone:

- Before it starts the application it reads the command line it built and
  refuses to start one that names any game but its own, in any spelling, or
  whose game root does not lead to its private copy.
- The private copy is `SCRATCH/games/session`. The recorder refuses a scratch
  directory in which that path leads out of the directory through a link.
- It lists the fixture before and after the run: every entry of the state
  directory by name, kind, size and modification time, and each chapter's
  file by size and time. A change is recorded as `fixture`, the recording is
  not one to compare, and `record` stops with status 2 and makes no further
  recording. This sees a file that came, went, or has another size or time.
  It does not see a file written back as it was, and it does not look
  outside the fixture.

What every recorded application is given, whatever the session:

- A private copy of a saved game: links to the chapters, and the game's
  `_hockeymon` restored from the fixture before every run, so that every run
  opens the same game. Whatever else a run left in the game's directory, a
  file as a link, is removed before the next. Files of the state a run did
  not change stay in place. The fixture is never written.
- Private settings, state, cache, runtime and temporary directories, new for
  every run; a private runtime cache, engine cache and output directory; the
  repository's empty user configuration
  (`scripts/reference_run_user_config.yaml`); and
  `scripts/sessions/silent-sound.conf` as its ALSA configuration, so that it
  plays nothing on the host.
- An environment built from nothing: `HOME`, `PATH`, `USER`, `LOGNAME`,
  `LANG` and `LC_ALL` of the caller's, what the recorder sets and the three
  preferences a session may set. No other variable of the caller's reaches
  it.

The recorder is not the desktop. It starts the application directly, so the
application claims the game itself, as a command-line run does; the desktop
holds the claim and starts its runner through the process guard.

### How the application is ended

The application runs in a session and a process group of its own. Stopping
it is an interrupt to that group and, after `--grace-seconds`, a kill of
what is left of the group. A helper that the application started in a
session of its own is not in that group. The recorder asks the kernel for
the orphans of what it starts, as `common/ProcessGuard` does for the
desktop's runner, so such a helper comes to the recorder when the
application ends and is interrupted and killed in the same way. What the
recorder had to end after an application that ended by itself is counted in
the recording.

**A recorder that is told to end stops its application first, whenever the
signal comes.** SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGUSR1, SIGUSR2 and
SIGALRM are only noted where they arrive. Nothing is raised there, so the
code that stops the application and writes the recording runs to its end,
and a second signal changes nothing. The recorder looks at the note between
steps, inside every wait and inside an idle, records the steps it did not
come to as not reached, writes `recording.json` with the signal's name,
begins no further recording, and exits with 128 plus the signal's number. A
signal the caller already ignores stays ignored: under `nohup` that is the
hangup.

A recorder that is killed outright runs no code. For that the application is
started with the kernel's parent-death signal: the kernel kills it when the
recorder dies. In a desktop launch the application asks for SIGTERM at its
parent's death itself, which replaces the recorder's request, and it then
ends by that if it takes the signal. What a killed recorder leaves:

- The recording has an `output.log` and no `recording.json`. `compare` reads
  it as a recording that its recorder did not finish, and sets it aside.
- An application that is killed cannot give up its claim on the private
  game. The claim stays in the private game.
- A helper in the application's own process group stays: the signal at the
  recorder's death goes to the application alone.
- A helper in a session of its own that the application started is not the
  recorder's child while the application lives, and nothing ends it when
  both die at once.
- In a desktop launch, an application that refuses SIGTERM stays, and so
  does one that the session had stopped: it has the signal still to take,
  and takes it when something lets it run. Each still holds its claim.

**The next recording says what it found, and does not record beside it.**
Before it touches the private game, the recorder looks for processes of an
earlier recording that still run on that game: those whose environment
names this scratch directory's game root, as the application's does and
that of everything the application starts. It refuses to record while one
is there, and names each by its number, its program and whether it is
stopped; they are ended by their numbers. With none there, a claim that an
earlier run left in the private game goes as the state is restored, and the
recorder says on its standard error that it found one.

The signals that are noted are the seven a person, a shell, a terminal, a
scheduler or a timer sends: TERM, HUP, INT, QUIT, USR1, USR2 and ALRM. Any
other signal that ends a process is a KILL to the recorder: the kernel's
own for an error, the profiling and resource-limit timers, the real-time
signals.

### The sessions

| Session | What it scripts | The plan's unit that asks for it |
| --- | --- | --- |
| `version` | `--version-all`: the versions the application answers with | 12 |
| `runtime-info` | `--tensorrt-runtime-info`: the TensorRT library and the GPU | 12 |
| `backend` | `--benchmark-backend`: the backend's name | 11 |
| `clean` | `--clean`: the stitching artifacts are removed and no pipeline starts | 11 |
| `bounded-run` | The reference run's command for five seconds, under the discard sink. It ends by itself | 11 |
| `archive` | The same five seconds into the 3840x2160 Program archive | 11 |
| `keys` | `p`, `r` and `q`, each at its byte, under the discard sink; a seek, which that sink refuses, and progress after it; the pipeline's graph | 11, 19 |
| `low-memory` | A bounded run under `runtime.gpu_memory_profile=low` | 16 |
| `seek` | Under a render sink without a window: a seek forward, a relative one back to the start, one forward, one into the second chapter, each with the progress that follows it; and one while paused, which is refused, with progress after the resume | 19 |
| `mute` | Under a render sink without a window: mute, a seek and progress after it, the sound back on, a value the command refuses; the graph after the seek | 21 |
| `source-error` | Program plays to the end of the first chapter, where one camera's second chapter has been taken away | 20 |
| `browser-preview` | `--web-preview-run-id` with no browser connected: the capability, a route change, the layers and their query, each layer's artifact report, the graph | 14 |
| `browser-seek` | A seek in a browser preview: the command's answer, the seek's phases, its completion with the new topology, and progress after it | 14, 19 |
| `desktop-play` | The desktop's four preview windows: paused as the desktop pauses, with the process stopped and continued; the progress reset; a seek and progress after it; the channels switched; the layers; every channel off and Program on again; the graph | 17, and the design's session |
| `desktop-stitched`, `desktop-camera` | A desktop Play that opens on the Stitched channel, and one on the second camera's: the first picture of each, and the graph. Neither switches channels | 17 |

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
  switches in the 48 recordings of `desktop-play` of round 1 have
  `activated` first. A recording that has it is set aside by its timed-out
  wait, as below, and not compared. The two waits become one that takes
  either order when a recording shows the need; that takes a host with a
  desktop session.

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
  calibration of [the reference run](reference-run.md#inputs). They are only
  read.
- `SCRATCH` is a directory on a local disk that the tool makes, or one it
  made before. It refuses any other directory that is not empty.
- `--tensorrt-cache` names an engine cache to use and add to. Without it the
  engines go under `SCRATCH`. The first launch on a cache compiles the
  detector for that GPU, which takes minutes, and that run is then stopped by
  the application's own watchdog: record once before the recordings that
  count. The low-memory profile has an engine of its own.
- **The first recording in a new `SCRATCH` is equal to the ones after it**,
  with an engine cache that has the engines. Its launch is the first to
  build GStreamer's registry of plugins there, and the scanner that builds
  it, a process of GStreamer's own, complains of the plugins of the host's
  SDK that do not load: twice on the RTX 4090 host, `(gst-plugin-scanner:
  ...): GStreamer-WARNING ...: Failed to load plugin
  '...libnvdsgst_inferserver.so'`. The table drops what the scanner says by
  name, and keeps a complaint only where the application's own process
  makes it. So no recording has to be made first and thrown away for a new
  directory; one has to be for a new engine cache. The recorder makes no
  launch of its own to build the registry first: such a launch would be the
  application's all the same, with nobody reading it, and GStreamer builds
  the registry again whenever it finds its plugins changed, in a directory
  that is not new too.

Each recording is a directory `RECORDINGS/SESSION/N`:

| File | Holds |
| --- | --- |
| `output.log` | Everything the application wrote, standard output and standard error together as the desktop reads them, byte for byte |
| `timeline.log` | The same lines with the time each arrived, and the recorder's own lines between them: what it sent, what each step came to, and how many processes it had to end after the application |
| `recording.json` | The session and its file's hash, the application and its hash, the command line and environment, each step's outcome and the line a wait found, how the application ended, what told the recorder to end if anything did, what the run did to the game's state and beside it, what it left in the output directory and in its settings, cache and runtime directories, how many processes the recorder had to end, and what changed in the fixture |

| `record` exits | When |
| --- | --- |
| 0 | Every session ran to its end |
| 3 | A session did not run to its end. The line says so |
| 2 | The tool refused: a session file, a scratch directory, a claimed fixture, a process that an earlier recording left running on the private game, a run that changed the fixture |
| 128 plus a signal's number | The recorder was told to end |

## The normal form

`normal RECORDING` prints it. It has these sections:

| Section | Holds |
| --- | --- |
| `session` | The session by what it is: its name, whether it was launched as the desktop launches, each argument of the command line after the program, the channels it asked windows for, the preferences it set, and its own line rules. The session file itself is no part of the form: `compare` holds it by its hash, and does not compare recordings of two session files |
| `steps` | Each step and what it came to: `matched`, `sent`, `done`, `ended`, or what stopped the session: `timed out`, `the application ended first`, `the recorder was told to end`, `not reached` |
| `end` | The application's exit status, the signal that ended it, or that the recorder had to stop it; and how many processes the recorder had to end after an application that ended by itself |
| `records` | The records and lines the table keeps, in the order they were printed. A [lane](#lanes-where-order-is-given-up-and-how-far)'s records are put at the end of their bounds |
| `game` | What the run did to the game's `_hockeymon`, against the fixture: the names it `removed` and `added`, and the names whose size or time it `changed`. And what it did beside the state: a file it left in the game's directory, a chapter's link it removed |
| `output` | The names of what the run left in its output directory |
| `left` | The names of what the run left in its settings, cache and runtime directories, two levels deep |
| `fixture` | What changed in the fixture. A run with this section is not compared |

`game`, `output` and `left` compare names, as they are, and not what a file
holds. A name that the application makes from a hash of what it resolved is
a result: the tracker's settings are written as
`play_tracker_config-HASH.yaml`, the hash is of the document the
configurator resolved, and it was one name in every recording of one build
on both hosts. Another tracker document is another name, and a difference.

A recording whose two files do not agree is refused: each wait's line is
read in `output.log`, and the wait's pattern has to be found there.

### The table

`scripts/session_normal_form.yaml` classifies every `HSTREAM_` record the
application prints in a session. A record keeps all of its text but what a
rule takes out. A record can have several rules, and the first whose
conditions hold applies: `when`, a pattern in the record;
`found_by_a_wait`, that the record is the line a wait of the session found;
`ended_by_the_session`, that the session's last step before the exit is the
key `q` or the signal INT or TERM, so that the run ends when the host comes
to it. A run whose last step is anything else, a command that ends nothing
among them, ends by itself.

**Whatever the table lets through has a reason of one of two kinds, and the
test holds each to it.**

- **A kind of value that cannot be the same in two runs**, told by its form:
  a duration, a time of day, a process's number, the name of the directory
  the application makes for a run's diagnostics. `measured` names a field
  and its kind; a line rule names the kind in its pattern, as `{duration}`,
  `{time}`, `{pid}` or `{run}`. A value that has not the kind's form stays,
  and is compared.
- **Seen to differ.** For a field that `varies`, a count that is `counted`,
  a position, a lane, and neighbours whose order is left open, the test
  finds two kept recordings of one build and one session that are equal
  with the rule and differ without it. For a record or a line that a rule
  drops, it finds two such recordings that hold a different number of it:
  the line comes and goes. It fails when it finds none. So a field that the
  kept recordings show constant cannot be taken out, and a line that always
  comes cannot be dropped. The test looks for the two recordings for the
  values of the first kind too, and finds them.

One thing is taken out for neither reason, and the table says so: the
function and line of the source that print one of the application's own log
lines, `<bus_callback:509>`, written `{source}` in a rule. Recordings of one
build cannot differ in it. A cut moves it, and the plan's cuts are what the
comparison is for. So `** INFO: <...>: Pipeline running` is the same line
whatever function prints it, and what the line says is compared.

Some values are one of a small set that depends on the host: the GPU's name
in the engine's file and directory, its identifier in
`HSTREAM_TENSORRT_RUNTIME`. They are kept, and compared within one host's
recordings. A base and its head are recorded on one host.

What the rules take out, each with its evidence in the kept recordings:

- **A time keeps its place and loses its value**: it reads `*`. `ms` of
  `HSTREAM_TIMING`, `elapsed_ms` of the seek's records, `drain_ms` of a
  chapter handoff.
- **A count of work reads `*` only in a run that the session ends.** The
  picture counts of `HSTREAM_PLAYER_OVERLAY`, `HSTREAM_PLAYER_PREVIEW` and
  `HSTREAM_PREVIEW_TRANSPORT`. A session that ends its run with the `q` key
  or a signal ends it when the host comes to it, and its recordings drew
  different numbers. A
  run that ends by itself draws the same pictures every time: `renders=300`
  in every recording of `bounded-run` and `archive`, 180 in `low-memory`,
  826 in `source-error` (824 on the Jetson). There the count is compared,
  and a run that loses a picture differs. Which rule holds follows from what
  the session does, not from its name: a bounded run recorded from a file
  called `keys.yaml` has its count compared, and so has a bounded run whose
  session sends a command that ends nothing as its last step: 299 against
  300 differs there. A count of nothing stays where a count is taken out, so
  a run that drew nothing differs too.
- **The progress record that a wait found is kept; progress between two
  waits is dropped.** `HSTREAM_PROGRESS processed_ns=...` records come as
  often as the host is fast. The table knows the record in two forms, and a
  record in any other form is not classified: a run without a playback
  horizon prints one, and no session here is such a run.
  - *The run has no speed to give yet* (`eta_ns=unknown speed_x=0.000000`):
    the first record with time played at a start and after a seek. Where the
    run says it is reads `*` while it is no further than twenty seconds past
    where the run landed, the start or the seek's `position_ns`. Before the
    landing, or further on, the position stays and differs. The 223 such
    records of round 2's base recordings on both hosts and round 3's on the
    RTX 4090, 90 at a start and 133 after a seek, came 0.17 to 5.8 s past
    the landing, so twenty seconds is about three times the furthest. Twenty
    and no more: the seek back to the start in `seek` comes from more than
    twenty seconds in, and a run that stayed there would say so.
  - *The run has a speed*: the record a wait finds where the run went on as
    it was, after a seek that was refused and after a resume. How far the
    run has come by then follows how long the session's steps took, 0.7 to
    12.7 s in the 52 such records of the same recordings, so the position
    reads `*` within forty seconds past the landing: about three times the
    furthest again. The bound says which of two things happened in both
    sessions that have such a record. In `keys` the sink refuses a seek to
    five minutes in, and a run that took it all the same would be at five
    minutes, not within forty seconds of its start. In `seek` the paused run
    refuses a seek to ten seconds while it stands at twelve minutes, and a
    run that took it would be before where it landed. The speed and the time
    left are the host's.

  What is left of the horizon and the fraction read `*` when the position
  does and they follow from it, by subtraction and by division to the six
  places printed: half a second played and `fraction=0.999999` differs. The
  rates `fps` and `fps_avg` are the host's. What stays was one text in every
  recording of a session on both hosts: the playback horizon `total_ns`, the
  stage, the instances, the generation, the topology, and which of the two
  forms the record has. A reset acknowledgement, `HSTREAM_PROGRESS
  status=reset` or `status=stale-reset`, stays whole.
- **A JSON record is compared by value**, whatever order its members are
  printed in.
- **The pipeline's graph is compared element by element.** An
  `HSTREAM_PIPELINE_INSPECTOR` answer that holds the graph becomes one line
  for each element (its path, factory, type and state) and one for each
  link, sorted. Two elements that read alike are two lines. The answer lists
  them in the order the pipeline happens to hold them. Inside a camera's
  `uridecodebin` GStreamer names each element it plugs for its factory and a
  counter the two cameras share, on that camera's thread, so such an element
  reads `factory#`.
- **One text of a record is dropped besides progress**:
  `HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok`, which
  the detector's recovery prints only when the detector answered its first
  input after a seek with the result from before the flush. Its own worker
  decides that: `seek` makes four seeks that succeed, and its recordings
  have the record after two, three or four of them. The record with another
  element or another result is kept.
- **A directory of the run is replaced by its name**: `{game}`, `{output}`,
  `{home}`, `{tensorrt}` and the others, so that two runs in two places have
  one form. So are the launch's port and window numbers. The recorder knows
  these values because it made them.

What the table does not classify is kept whole, and the comparison fails
with status 2 until it is classified. Nothing is ignored by not being known:

- a record the table does not name;
- a form of a record that none of its rules is for, a new form of the
  progress record among them;
- a line that begins as a record does and is not one: the name in another
  case, punctuation glued to it (`HSTREAM_SEEK: ...`, `HSTREAM_SEEK=...`), or
  blanks or an escape sequence before it. A record is `HSTREAM_` and capital
  letters, digits and underscores at the start of a line, and then a blank
  or the line's end. A carriage return begins a line as a line end does.

### The lines outside a record

Some of what the application does is printed outside a record. **Of those
lines only the kinds the table names are kept. Every other line is dropped,
the application's own among them.** A kept line keeps all of its text but
the values its rule names by kind.

| Line | Why it is kept |
| --- | --- |
| `HStream diagnostics: {state}/hstream/diagnostics/*` | Where the run's diagnostics went. The directory's own name, the time and a random word, reads `*` |
| `** INFO: <*>: Pipeline ready`, `running`, `paused`, `stopped` | The pipeline's state as the application saw it, whatever function prints it. A `p` or an `r` key answers with nothing else |
| `** ERROR: <*>: ...`, `** WARN: <*>: ...` | An error or a warning the application reports in its own words. The place in the source is what `__func__` gives: a function's name, a destructor's, or `operator()` for the body of a lambda |
| `ERROR from ...`, `WARNING from ...`, `Source file error: ...` | What an element posted, as the application reports it |
| `(hstream-cli:*): ...-CRITICAL **: *: ...` and `-WARNING` | What GLib and GStreamer complain of in the application's process, which they name `hstream-cli`: a programming error there, or a property an element does not have. The process's number and the time of day read `*`. A complaint under another process's name is not the application's, and no rule keeps it |
| `runtime ...` | What a command answers where it has no record: a property set, a command refused |
| `Bounded run: the cameras deliver N pairs` | What a bounded run delivers |
| `App run successful` or `failed`, a line that begins with a status code such as `CANCELLED:`, the watchdog's line | How the launch ended |
| `Removed N ... stitch artifact file(s) from ...` | What a clean says it removed |
| `GPU memory profile: ...` | The memory profile the launch resolved |
| `TensorRT engine cache hit: ...` or `miss` | The detector's engine, whole: whether the cache had it, and its directory and file name, which hold a digest of the model, a digest of what the configurator resolved for the detector, the GPU's name, the batch and the precision |
| `Enabled bins:` and the names under it | Which bins the configuration enabled |
| `Lowest common ancestor is: ...`, `Successfully linked pad ...` | How the audio branch was linked |
| `hmstitcher: using ...`, `Stitched canvas size: ...` | The stitcher's input, precision and canvas |
| `URI-playlist source N ...` | Where each camera's reader positioned itself, at the start and at every seek |
| `gstnvtracker: Successfully removed stream ...` | NVIDIA's tracker saying that the seek reset its streams |
| `nvstreammux: Successfully handled EOS for source_id=N` | The end of the stream reaching the mux from a camera, with the camera's number. The two cameras' lines come one right after the other, in either order, so neighbours of this rule are compared in the order of their texts. The end of one camera twice is not the end of both |
| ` *** HStream: WebRTC preview signaling on http://0.0.0.0:{port}/ ***` | The browser session's signalling server started, and where it listens |

Three lines are dropped by name, each because it comes a different number
of times in recordings of one build:

- the terminal's `**PERF:` progress display, which comes with each progress
  record;
- one complaint of GStreamer's in the application's process,
  `gst_segment_clip: assertion 'segment->format == format' failed`, which
  came in 45 of the 1,517 recordings made, each counted once, in eight of
  the sixteen sessions and one trial session. It comes and goes within one
  build's recordings: in four of round 2's ten of `seek` and none of round
  3's ten, in none of round 2's ten of `mute` and one of round 3's. **It
  is dropped however often it comes**:
  a head that prints it at every seek against a base that never does is
  equal. Any other complaint of the application's process is kept;
- what GStreamer's plugin scanner complains of, under its own name
  `gst-plugin-scanner`. The scanner runs when GStreamer builds its registry
  of plugins, which the first launch in a new scratch directory does: that
  recording has the two lines and the next has none.

What no rule keeps includes lines of the application's own that no record
repeats: `Auto: using the saved experiment optics snapshot.`, `Scoreboard
overlay disabled by config reload`, the `Runtime commands:` list, the names
the audio linker prints, and the SDK's and GStreamer's output. **A unit that
changes such a line compares equal.** So that the change is seen all the
same, `compare` with two directories lists, after each session's verdict and
without a change of status, the lines that are not compared and that every
recording of one side prints and no recording of the other. Those are the
lines no rule matches and the lines a rule drops, so a complaint that is
dropped by name is listed too when one side alone has it:

```text
session seek: 4 recordings equal (2 base, 2 head)
session seek: lines that no rule keeps and only one side prints, which are not compared
  only base: Auto: using the saved experiment optics snapshot.
  only head: Auto: using other optics.
```

Numbers, long runs of hexadecimal digits and the run's own directories are
taken out of a line first, so that the same line of two runs is one line. At
most twelve lines of a side are shown for a session, and the rest are
counted. A line that only some recordings of a side print is not listed: it
comes and goes there. With one or two recordings a side, a line that comes
and goes by chance can be in every recording of one side and in none of the
other, and is then listed; with ten a side it is not. A unit explains each
line listed for it: a line its cut removed or reworded, or a line that
should become a record.

### Lanes: where order is given up, and how far

The application prints from several threads. Two records from two threads
can come in either order, and a comparison that held them to one order would
fail a run against itself. So a rule can put a record in a lane, and a lane
has bounds: the records of the others that its record comes between.

- `from` is the record after which the lane's record may come. Every lane
  has one: a record that comes before it stays where it came.
- `until` is the record it comes before. `past` is a record it may come
  before or right after.

Inside its bounds the record may come anywhere, and it is compared at the
end of them: before the `until` record, or right after the `past` record.
Outside its bounds it stays where it came, so a record that left them
differs. Everything without a lane is compared where it was printed.

A record gets a lane only where recordings of one session at one commit
came in both orders, and the test finds two such recordings among the kept
ones for each. There are four:

| Lane | Records | Bounds | What showed it |
| --- | --- | --- | --- |
| `preview caps NAME` | `HSTREAM_PREVIEW_RESOLUTION` | From the start of the video stage, or a seek's `sources-create`, to the end of the video stage, or the next `Pipeline running` | Each preview branch reports its size on the thread that feeds it, while the sources are made: 9 of 10 `desktop-stitched`, 8 of 10 `desktop-play` and 3 of 10 `desktop-camera` differed from the first without it |
| `preview seek accepted` | `HSTREAM_PREVIEW_SEEK` with `"status":"accepted"` | From a `Pipeline running` to the `HSTREAM_SEEK_RECREATION status=published` of its seek | The main loop answers once it has started the seek's worker and publishes what the worker made in a later turn, so the answer comes while the pipeline runs and before the publication. The worker prints the seek's phases meanwhile: the answer came before the first phase in 29 recordings of `browser-seek` at the base and after it in 2. An answer before the launch has played stays where it came |
| `first batch` | `HSTREAM_TIMING scope=startup step=first-batch` | From the start's `decoding` step to right after `Pipeline running` | A probe on the pipeline's thread prints it, the main loop prints `Pipeline running`. It came right after that line in every recording but one of `source-error`, made while the host was out of memory, where it came before `Pipeline ready` |
| `warning` | `WARNING from ...` | From `Pipeline ready`, a seek's publication or a chapter's handoff to the next `Pipeline running` | A camera's reader posts one on its own thread for each chapter it opens. It came before the cameras' positions at every seek but one of the Jetson's twelve, where it came after them |

The bounds end at the state lines by their text, so a handler under another
name still ends them.

What has no lane:

- The mux's end-of-stream lines. They never moved against the other records
  in any recording. Which camera's comes first does vary, so two of them
  that are neighbours are compared in the order of their texts, each with
  its camera's number.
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
such recording of that session. The last line counts what was read:

```text
160 recordings of 16 sessions: 157 ran to their end and are equal, 0 differ, 3 set aside, 3 of them a known failure
```

| Exit | Means |
| --- | --- |
| 0 | Every recording ran to its session's end, and all of a session's are equal |
| 3 | The recordings that ran to their end are equal, and one or more were set aside. With a base and a head, each of a head's is a known failure or ended as a base recording of the comparison did |
| 1 | Different: two recordings that ran to their end differ; a head's recording stopped in a way of its own; a side has no recording of a session that ran to its end; or one side did not record a session |
| 2 | A recording cannot be read, its two files do not agree, it holds what the table does not classify, or a session's recordings were made under more than one session file |

Where two hold, the later in this list is the status: 2 before 1 before 3.
So 3 says "equal but for the recordings set aside", and never "different".

**One session file makes every recording that is compared.** Each recording
names the session file that made it, by the file's hash. Where the
recordings of a session name two files, on the two sides or on one, that
session is not compared: `compare` says under which files how many
recordings were made, and its status is 2. A file that says something else
is another session under the same name; what it says of the launch and the
steps would show in the form, what it says in other words would not, so the
file itself is held. Record every side again under one file.

**A recording that did not run to its end is not compared.** A wait timed
out, the application ended before the session did, a signal ended it, the
recorder had to stop it or was told to end, a step has an outcome no
recorder writes, the run changed its fixture, or the recorder did not finish
the recording: such a recording is set aside. `compare` names it, with its
end, the step it stopped at and where it parted from one that ran to its
end, and counts it for its side. Two that stopped alike are not "equal":
nothing of the session was compared. A side with no recording that ran to
its end has nothing to compare, which is status 1.

Each recording set aside is one of three things, and the line says which:

```text
session browser-seek: set aside, did not run to the session's end: 1 of 20 base, 2 of 20 head
  base/browser-seek/4: signal SIGSEGV; step 5 wait /^HSTREAM_PREVIEW_SEEK .../ within 120 s: the application ended first; known: the crash of a browser's seek at master (since 2026-12-25)
    steps:
      5 wait /^HSTREAM_PREVIEW_SEEK .../ within 120 s: matched in base, the application ended first in other
      and 3 of the steps after it not reached on one side
    end: status 0 in base, signal SIGSEGV in other
  ...
session browser-seek: 37 recordings equal (19 base, 18 head)
```

- `known: NAME (since DATE)`: it shows a failure the table knows, by that
  failure's signature. That is so in a base and in a head alike, whatever
  the other side held.
- `no known failure`: it shows none, and a base recording of this comparison
  ended the same way: the same end at the same step with the same outcome.
- `no known failure, and no base recording ended this way`: the head stopped
  in a way of its own. That is the head's failure, and status 1.

**Base against base comes first.** Record the base ten times and compare the
recordings with each other. The recordings that ran to their end have to be
equal before a head is compared. A difference there is one of two things:

- Two records came in the other order, or a value differs. If another thread
  than the main loop prints one of the records, that is a lane with its
  bounds; if the value is a time, a count of a run the session ends or a
  rate, the rule names the field. The two recordings are the rule's reason:
  they are kept with the test, which finds them.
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
recording again.

### The failure the table knows: the crash of a browser's seek

At master the application dies of SIGSEGV in about one seek of a browser
preview in ten ([below](#what-master-does-that-the-recordings-found)).
`browser-seek` sends that seek. The table names the failure under
`known_failures`, with the day it was first recorded and its signature:

- the application ended by SIGSEGV;
- the session stopped at its wait for the seek's completion, with `the
  application ended first`;
- the output holds the seek's `HSTREAM_SEEK_RECREATION status=published`,
  then a `Pipeline running`, and no `HSTREAM_SEEK_TIMING` after that
  publication.

A recording with that signature is set aside as that failure. A crash with
another signal, at another step, before the publication or after the seek's
timing is not that failure.

What the comparison of `browser-seek` holds, with twenty recordings a side:

1. **The recordings that ran to their end are equal**, the head's to the
   base's. At one failure in ten, fewer than ten of twenty run to the end
   less than once in a million times.
2. **Every recording set aside shows the known failure**, or ended as a base
   recording of the comparison did. Anything else is status 1.

What it does not hold: **how often the known crash comes.** No count of
twenty or forty recordings separates a head from its base there. A head
that crashes twice as often as its base passes nine comparisons in ten that
are held to five more crashes than the base; one that crashes three times as
often passes six in ten; and the crashes come in runs, three in a row at the
base once, so the counts are not independent draws. **Until the crash is
fixed at master, the comparison is no gate against more crashes of this kind
in a browser's seek, and against another crash that has the same
signature.** A separate change is being started to find and fix that crash;
the exception goes when it lands, and from then on any crash in the session
is the head's.

Units 14 and 19 change that path. Until then each of them says so in its
pull request, reports its counts beside its base's without a threshold, and
shows what the comparison does hold: the equal recordings and the signature
of every crash, each with the last records before it. A unit that has a
crash report reads its stack beside the base's.

Any other session that starts to fail at its base, more than once, gets an
entry of its own in the table, with its signature and its date, and this
page names it here.

### What a difference says

A difference names the section, the record before it and the lines in the
two outputs:

```text
session seek: 2 of 12 recordings differ from base/seek/1 (10 base, 2 head)
  head/seek/1:
    records: 143 in base, 143 in head
      after: ** INFO: <*>: Pipeline running
        these two come in the other order:
        base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0 (output.log line 201)
        base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000 (output.log line 203)
```

A record that one side lacks is `only base:` or `only head:`. A command
whose answer never came stops its session at the wait for it, so that
recording is set aside, and the lines under it show the wait and the first
record the other side has:

```text
session keys: set aside, did not run to the session's end: 0 of 10 base, 2 of 2 head
  head/keys/1: stopped by the recorder; step 4 wait /Pipeline paused$/ within 30 s: timed out; no known failure, and no base recording ended this way
    steps:
      4 wait /Pipeline paused$/ within 30 s: matched in base, timed out in head
      and 9 of the steps after it not reached on one side
    end: status 0 in base, stopped by the recorder in head
    records: 222 in base, 64 in head
      after: HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* ...
        only base: ** INFO: <*>: Pipeline paused (output.log line 161)
session keys: no head recording ran to the session's end
```

## What it holds, and what it cannot see

It holds, between two builds:

- which records and kept lines the application prints, with every value the
  table does not take out: statuses, generations, reasons, positions, which
  cameras ended, the detector's engine with its digests, and in each
  progress record a wait found the playback horizon, the topology and
  whether the run has a speed;
- where the run says it is at its start and after every seek: not before
  where it landed and no further than twenty seconds past it, or forty where
  the run went on after a refused seek or a resume, with what is left and
  the fraction following from it;
- their order, but for a lane's records inside its bounds and the two
  cameras' ends next to each other;
- how many pictures a run that ends by itself drew;
- that a key acts at its byte and a command at its line's end, by the waits:
  the recorder writes a key as one byte and a command with its line end;
- how the application ended, and whether the session ran to its end;
- which files of the game a run removed, added or changed, what it left
  beside the state, the names of what it wrote, what it left in its
  settings, cache and runtime directories, and how many processes it left
  for the recorder to end;
- any complaint of GLib's or GStreamer's in the application's process, but
  for the one that comes and goes.

It cannot see the things below. Where a unit can show one of them another
way, the item says how.

- **Pictures and sound.** No pixel is read and nothing is played. A unit
  that changes what is drawn compares frames of an archive or a capture, as
  [the reference run](reference-run.md) and the hardware tests do.
- **Time.** Rates and elapsed times are taken out. A change that makes the
  application slower passes here; the reference run measures it.
- **How many pictures a run drew that its session ended.** The count reads
  `*` there. A unit that changes what is drawn in such a run reads `renders`
  in the two outputs, or records `bounded-run`, where the count is compared.
- **The playback horizon of a bounded run.** `bounded-run`, `archive` and
  `low-memory` hold no progress record. The nine other sessions that play
  hold the horizon.
- **Where a run is, closer than twenty seconds past its landing**, and
  closer than forty seconds where it went on after a refused seek or a
  resume. The seek's own `position_ns` and the cameras' reader positions are
  compared exactly.
- **Progress between two waits.** How many such records come is the host's.
  Each seek's first progress record is waited for and kept.
- **What the configurator resolved and wrote into the game.** `game` has the
  names of the files and whether each changed. What a changed file holds is
  not compared, but for the tracker's settings, whose name is a hash of
  them, and the detector's, whose digest is in the engine's line. The
  configurator comparison of [the reference run](reference-run.md) and a
  comparison of the saved configuration are the tools for that; units 16 and
  18 need them.
- **What an archive holds.** `archive` holds the records of the launch and
  the name of the file it wrote. No frame of the file is counted or read:
  units 11, 18, 20 and 21 probe the archive where they change what goes into
  it.
- **Order against other threads, inside a lane's bounds**, and which
  camera's end reached the mux first. A size report that moved within the
  video stage passes. A unit that moves the code which prints a lane's
  record reads that record's place in its two outputs, by the line numbers
  `normal` and `compare` give.
- **What is not printed.** A wrong crop with the same records passes. So
  does the detector's recovery after a seek, whose one text is dropped, and
  the accounting of a pause, which has no record. What a change does that
  nothing prints is shown by a test of that code, or by a record the unit
  adds and classifies.
- **A line no rule keeps.** It is not compared. `compare` lists the ones
  that every recording of one side prints and no recording of the other,
  and the unit explains each.
- **How often the one complaint that comes and goes comes.**
  `gst_segment_clip: assertion 'segment->format == format' failed` is
  dropped by name, at every seek or at none. `compare` lists it when every
  recording of one side has it and none of the other; a unit that changes a
  seek counts it in its two sets of outputs.
- **What another process complains of.** The plugin scanner's complaints are
  dropped by name; a helper's are kept by no rule. Each is listed as above.
- **What a run leaves in the places the recorder does not read**: the
  runtime cache and the engine cache, which are kept from one run to the
  next as an installation keeps them; the diagnostics directory and the
  temporary directory, whose names are the run's own; anything deeper than
  two levels in the settings, cache and runtime directories, where the names
  are their owner's, as the driver's shader cache; and anything outside the
  directories the recorder gave the application. What a file holds is never
  read. A unit that adds a file the application writes names where, and
  reads that place in its two runs.
- **What a recorder that is killed outright leaves behind**: a helper in a
  session of its own or in the application's process group, and in a desktop
  launch an application that refuses SIGTERM or was stopped. The recorder
  counts what it ends itself; the next recording names what an earlier one
  left running on its game, and refuses to record beside it.
- **A first picture after a switch of channels, on the RTX 4090.** There the
  renderer of the channel a command switches to fails every time under the
  recorder's windows, so a recording holds `activated`, the branch's caps
  and `failed`, and never a first picture. On the Jetson a camera's channel
  and Program show their pictures after a switch, and Stitched fails. A
  switch to Stitched with a picture is recorded on neither host. Unit 17
  shows a switch with a picture in the desktop's own test on a host with a
  display.
- **The desktop and its claim.** The recorder starts the application
  itself. The desktop's process guard, its claim on the game, and Qt are not
  in a session; `hstream_ui_test` and its hardware cases hold those.
- **A browser.** The browser sessions connect no peer: the signalling server
  starts, the routes and layers answer, and nothing is presented. The web
  repository's presentation tests hold a peer.
- **More crashes of the kind the table knows**, as the section above says.
- **AMD.** The sessions are the NVIDIA application's. The AMD launcher has
  its own lifecycle tests.
- **What no session does.** Every session plays a saved, calibrated game
  from its two cameras' files. None runs a calibration, a rotation during
  Play, the scoreboard's selector, a recording of telemetry or a managed
  job; none runs a sample feature that unit 13 moves (the broker, cloud
  messages, smart record), or the INT8 sampler of unit 16; none writes an
  archive other than the 3840x2160 Program one; none plays at normal speed;
  none reads a live source; none gives the application an option it
  refuses. A unit that moves one of those adds a session for it.
- **An order that comes once in several hundred runs**, until a recording
  has it.

### What is not settled, and what that means for a unit

- **The desktop sessions on the RTX 4090.** That host's desktop session
  ended at noon on December 25, 2026. Its thirty recordings of the three
  desktop sessions are round 1's: made by the first recorder, of
  `desktop-play` as it was before it waited for progress after its seek. No
  edit of the application recorded since has a recording with a window
  there. `desktop-stitched` and `desktop-camera` compared equal under each
  of the four edits that were recorded with a window, so no edit has yet
  been caught by either of the two.
- **The recorder as it is has run under a window on the Jetson only**: four
  recordings, of the three desktop sessions as they are.
- **Units 13, 15, 17 and 18 record the desktop sessions.** Each of them
  records its base under a window first, on a host with a desktop session,
  with the recorder as it is, and compares base against base before it
  compares a head. Until one of them has done that on the RTX 4090, what
  this page says of that host's desktop sessions rests on round 1.
- **Unit 14 has no Jetson session.** The application refuses the browser
  preview there, as below. Its sessions are recorded on the RTX 4090 alone.

### The plan's units, and what a recording shows of each

| Unit | What its cut most likely changes | What a recording shows of it | What it does not |
| --- | --- | --- | --- |
| 11, start-up | The order of the start's steps, a key at its byte, the mux chosen, what a refused command line answers, what a start writes | The start's steps in order, the keys, `clean`, `backend`, the graph, what a run leaves beside the state and in its settings, cache and runtime directories | A refused option, another form of `-t`, the exit for a missing artifact: no session |
| 12, identity | The GPU's name and tag, the versions | `version` and `runtime-info` whole; the engine's line whole, with its directory's digests and whether the cache had it | Across hosts: the values are one host's |
| 13, sample features | A feature's bin or option lost | Only that the default graph stands | The features: no session runs one |
| 14, browser session | An answer's field or order, teardown, more crashes in the seek | Answers by value and order; `accepted` between `Pipeline running` and the publication, and nowhere else | The encoder's counts, which the session's end decides; more crashes of the known kind |
| 15, factory table | Another factory for the demux, the mask, the encoder, the 3D sink | The graph's factories in the six sessions that ask for the graph | The encoder (`archive` asks for no graph), the 3D sink off the Jetson, analytics (off), properties |
| 16, model preparation | The profile's precision and batch, what preparation resolves, its helpers | The engine's file, its directory's digests, hit or miss, the profile's line, 180 pictures, a helper left running | What the saved configuration holds, the sampler |
| 17, preview sinks | A route's branch, the order of activation, a first picture after a switch | The route's records, the caps, the graph, with a display | A first picture after a switch on the RTX 4090; anything on that host since noon of December 25 |
| 18, sources and counts | A bounded run's pairs, the horizon, progress | The pairs, 300, 180, 826; the horizon and the topology in every progress record a wait found, after each seek too | Progress between two waits, a bounded run's horizon, where a run is closer than twenty seconds past its landing, or forty where it went on |
| 19, seek | The order of a seek's steps, admission, landing, state after it | The order, the reasons, the positions, the graph after, the progress after each seek with where the run is, any other complaint of the libraries' in the application's process | The detector's recovery record; `gst_segment_clip`, however often; more crashes of the known kind; a position closer than twenty seconds, or forty where the run went on |
| 20, errors and teardown | Which camera errs or ends, the status, teardown's order | The error lines, status 13, 826, which cameras ended, a complaint at teardown, what is left beside the state and in the settings, cache and runtime directories, a process left for the recorder to end | Which camera's end came first; what is left in the temporary directory, which the recorder does not read |
| 21, sinks and audio | The audio's linking, the mute's branches, an archive's encoder | The linked pads, the branches, the bitrate records, the file's name | The archive branch's elements and frames, properties, sound |

## What was recorded

All of it at master `de0d25c2f`, with the reference game, on December 25,
2026. Every comparison here was computed again with the table and the tool
as they are.

### The RTX 4090

**Round 1's gate.** Ten recordings of each of the sixteen sessions as they
were then. 157 of the 160 ran to their session's end, and each of those is
equal to its session's first. The three others are recordings of
`browser-seek` in which the application crashed; each has the known
failure's signature and is set aside as it. Status 3.

**Round 2.** Four sessions got a wait for progress after each seek: `keys`,
`seek`, `mute` and `desktop-play`. With the recorder and the sessions of
that round: ten recordings of each of the first three, and two of each of
the ten other sessions without a window. All 50 ran to their session's end,
and each is equal to its session's first. Status 0.

**Round 3.** What a session sends became one key or one parsed command,
which the recorder writes in one spelling. The bytes the application is sent
are round 2's in fifteen of the sixteen sessions: the text kept for each
session against the stand-in did not change. `keys` changed in one number:
its seek, which the discard sink refuses, asks for five minutes in where it
asked for ten seconds. With the recorder and the sessions as they are: ten
recordings of each of `keys`, `seek` and `mute`, and two of each of the ten
other sessions without a window. All 50 ran to their session's end, and
each is equal to its session's first. Status 0.

**A new scratch directory.** Two directories that the recorder made new,
with the engine cache of the others: `seek` twice and then `keys` in the
first, `seek` and then `keys` in the second. The first recording in each
has the plugin scanner's two complaints, and no later one has them. The
five are equal to each other, each directory's to the other's, and the
three of `seek` and the two of `keys` are equal to the ten of each in the
old directory.

**At the merged head.** Master has changed what one session answers since
`de0d25c2f`: with unit 2 of the plan, `--version-all` says `deepstream-app
version 9.2.0` where the base said 7.1.0. `version`, `runtime-info` and
`backend` were recorded again, twice each, with the build of this branch's
head after it merged master with units 1 to 7 and 10. The comparison says
of `version`: status 1, one line `only base: deepstream-app version 7.1.0`
and `only head: deepstream-app version 9.2.0`. That is what a difference a
unit means to make looks like: the unit states it and explains it. The
other two are equal to the base's. The recordings kept beside the test are
the base's.

The recorder changed five times that day. Which recorder made what:

| Recorder | What changed | What it recorded |
| --- | --- | --- |
| The first | | 390 base recordings: ten of each of the fifteen sessions of that morning, and twenty more of the twelve without a window, those twenty while the host ran out of memory five times. Two recordings of every session with each of the first four edits below. The Jetson's 81 of round 1. The thirty recordings of the three desktop sessions among the 160 are from these |
| The second | It waits a moment for the status of an application whose output has closed | The 130 recordings of the thirteen sessions without a window among the 160, and the two browser sessions with each of the first four edits |
| The third | An application that dies of a signal of its own while it is being stopped ended by that signal | Twelve: two of each of six sessions |
| The fourth | A session may set three variables only; the recorder ends what the application left in a session of its own | 26 of the base, two of each of the thirteen sessions without a window, and 104 with the edits e to h below |
| The fifth | It starts the application with the interrupt and the quit signal as they are by default | 65: five of each of the thirteen sessions without a window |
| The sixth | It names the game itself and takes a session's arguments from a list; it notes a signal and ends its application before it ends; it reads the fixture after the run, what a run left beside the state and in its directories | Round 2's 50 on the RTX 4090 and 21 on the Jetson, 26 with edit i, 24 with edits a, c, d and g again, and the recorder's own demonstrations of that round below |
| The seventh, as it is now | It reads what a session sends as one key or one command and writes it in one spelling; it notes three more signals, looks inside an idle, and names a step it cannot do; it refuses to record beside a process an earlier recording left and says a claim it found | Round 3's 50 and the 5 in two new directories on the RTX 4090, 21 with the edits a and c to i again, 9 on the Jetson, and this round's demonstrations below. These were recorded by the recorder as it was when the round's recordings began; what changed in it afterwards is how it looks for a leftover process, reads a process's stat line and finds a key given twice, and what a refusal says, none of which is in a recording |

No change touches what a recording that ran to its session's end holds of
the application: its output byte for byte, and each step's outcome. The
second recorder's recordings of the thirteen sessions that ran to their end
are equal to the fourth's and to the fifth's, and the third's to the
second's. The fifth's and the sixth's are equal in the nine sessions whose
steps did not change and that leave nothing in their cache directory.
`browser-preview` differs between the two in one thing: the sixth reads the
cache directory, where the driver leaves its shader cache, and the fifth did
not read it. The sixth's and the seventh's are not compared by the tool,
which does not compare recordings of two session files; their normal forms
are the same text in the twelve sessions without a window other than
`keys`, and in `keys` but for the one step whose number changed.

Of the first recorder's 390, 360 are of the fourteen sessions that were then
as they stayed through round 1. 359 are equal to their session's first. One
of `seek` is set aside: the application's own seek timed out
(`first-frame-timeout`) a minute after the host first ran out of memory.
The thirty of the browser session as it first was, which sent its commands
without waiting for the artifact reports, are not a base for anything: one
crashed, and 11 of the 29 others differ from the first by where a report
came.

### Edits of the application

Each is one edit of `PipelineApp.cpp` in a scratch build, recorded twice a
session.

| | Edit | What the comparison said |
| --- | --- | --- |
| a | The seek prints its answer before its timing record | `seek`, `mute`, `desktop-play` and `browser-seek` differ: `these two come in the other order`, with both records and their lines, once for each seek |
| b | `HSTREAM_PROGRESS status=reset` is not printed | `desktop-play`: both recordings set aside, the wait for the reset `matched in base, timed out in head`, `no known failure, and no base recording ended this way`, and the record is the first one `only base`. Status 1 |
| c | The seek a discard sink refuses answers `local-render-required` where it answered `nonlocal-output-active` | `keys` differs: the base's record `only base`, the head's `only head`, at the same line |
| d | `p` acts only when a line end follows it | `keys` and `seek`: both recordings of each set aside at the wait for `Pipeline paused`, the head's own failure. Status 1 |
| e | A bounded run delivers one picture fewer | `bounded-run`, `archive` and `low-memory` differ: `only base: HSTREAM_PLAYER_OVERLAY renders=300 ...`, `only head: ... renders=299 ...`, and 180 against 179 |
| f | The tracker's settings are another document | The nine sessions that play differ in `game`: `only base: added hstream-runtime/play_tracker_config-...yaml`, `only head:` the file under another hash |
| g | Progress reports a playback horizon one second longer | The six sessions that wait for progress differ: the progress record `only base` with `total_ns=5187457837505`, `only head` with `total_ns=5188457837505` and what is left of it no longer `*`. `bounded-run`, `archive` and `low-memory` compare equal, as the limit above says |
| h | A browser's seek is answered `accepted` after it is completed | `browser-seek` differs: the answer `only base` before the seek's publication, `only head` after its completion |
| i | After a seek, progress names the topology the run had before it, and a horizon one second longer | `seek`, `mute` and `browser-seek` differ at the progress record after each seek: `topology=2` in the base, `topology=1` in the head. `keys` is equal: its seek is refused, and the run has no new topology |

a to d were recorded with the first recorder in every session, and in the
browser sessions with the second; e to h with the fourth in the thirteen
sessions without a window; i with the sixth in the same thirteen. a, c, d
and g were recorded again with the sixth under `keys`, `seek` and `mute` as
they were in round 2: a differs in `seek` and `mute`, c in `keys`, d sets
`keys` and `seek` aside, g differs in all three, and each of the other
pairings is equal.

**In round 3 every edit but b was recorded again**, with the recorder and
the sessions as they are, in the sessions the table above names for it: a
in `seek`, c, d and g in `keys`, e and f in `bounded-run`, h in
`browser-seek`, and i in `seek`, `mute` and `browser-seek`: two recordings
of each, three of h. Each comparison with the base's recordings of that
session says what the table says: a, c, e, f, g, h and i differ, with the
lines above, and d sets both of its recordings aside as the head's own
failure. All 21 recordings of the edited builds but d's two ran to their
session's end. b needs a window, and its recordings are round 1's.

Every other session compared equal under each edit, with two things that
are not the edits'. Recordings of the edited builds met the crash of a
browser's seek, as the base's did: under b both recordings of
`browser-seek` did, so that session was not compared under b. And in one,
the browser session as it
first was sent its seek before any artifact report had come, which is why
that session now waits for them. Under an edit, as between any two sets of
one or two recordings, `compare` can list a line that comes and goes as
printed by one side only: the complaint that is dropped by name, or the
detector's recovery record.

Edits e to i have no recording of the three desktop sessions. The test runs
all sixteen session files against a stand-in that can be broken in the same
ways, and lists which sessions see which: by that list `desktop-play` sees a
stale topology after its seek, and the three desktop sessions see another
tracker document and a longer horizon as the others do, and not a lost
picture, whose count the session's end decides there.

### The recorder itself, on the RTX 4090

**Sessions that name a game.** Ten session files, each a clean with one
way of naming a game or a path: `-g` with an absolute path, with a relative
one out of the recorder's directory, `--game-id=`, `--game-id` and its
value, `-g` glued to its value, `-g=`, `{game}`, a setting that names the
game root, a configuration file, an input URI. The game named was a made-up
copy of the fixture outside the recorder's directory. Each file was refused
when it was read, with status 2 and the option's name. Nothing was started,
no recording was made, and the made-up game's listing of 53 entries was the
same after each as before.

**Sessions that send a path, or a seek in another spelling (round 3).** A
reviewer's session sent `@set-property dsplaytracker0
runtime-tuning-config-file=` with files of a made-up game outside the
recorder's directories, and `@capture-preview-frame` with files there to
write; the tool of round 2 read it, and the application read the files.
Ten session files of that kind were given to the recorder as it is, with
the kept base build and a made-up tree under this unit's scratch: the two
commands as the reviewer sent them and in the one spelling a send has now,
a seek after a blank, after a key, after another command in one send and
in two sends, and a session with a line rule of its own that drops the
errors. Each was refused when it was read, with status 2 and what in the
file is no key, no command of the list or no rule a session may have.
Nothing was started: no scratch directory was made, no recording, and the
made-up tree's listing was the same after the ten as before. The
reviewer's own file was refused in the same way, and the reviewer's
made-up tree was not touched.

**A recorder told to end, with the real application.** A session whose last
wait never comes. The recorder was signalled mid-session by SIGTERM, SIGHUP
and SIGINT; while it was stopping the application, by each of those and by
SIGQUIT; and twice by SIGTERM during the stop. Every time: the recorder
exited with 128 plus the signal's number, nothing was left in the
application's session, no claim was left on the private game, and the
recording was written with the signal's name and the steps it did not come
to. Killed outright mid-session: the application was gone, there was no
`recording.json`, and the application's claim stayed in the private game,
as the limit above says.

### The Jetson

A Jetson Orin, the same master built natively. Thirteen sessions run there:
`version`, `runtime-info`, `backend`, `clean`, `bounded-run`, `keys`,
`low-memory`, `seek`, `mute`, `source-error` and the three desktop sessions.

**Round 1**, the first recorder and its sessions: 81 recordings, ten of
each of the six short sessions and three of each of the seven longer ones,
each compared with its session's first: all equal. `desktop-play` switches
to a camera's channel and back to Program there with their first pictures,
which the RTX 4090 host does not show.

**Round 2**, the recorder and the sessions of that round, under the
Jetson's own display: three recordings each of `keys`, `seek`, `mute` and
`desktop-play`, and one of each of the nine others. 20 of the 21 ran to
their session's end and are equal to their session's first. The third of
`desktop-play` was told to end by the batch's ten-minute limit: the recorder
stopped the application and wrote the recording with the signal's name, the
wait it was in and the four steps after it not reached.

**Round 3**, the recorder and the sessions as they are, under the Jetson's
own display: two recordings each of `keys`, `seek` and `desktop-play`, and
one each of `mute`, `desktop-stitched` and `desktop-camera`. All 9 ran to
their session's end, and each is equal to its session's first. They are the
first recordings of the three desktop sessions by the recorder as it is,
and the Jetson's first of `keys` with its seek to five minutes in. Their
normal forms are round 2's in five of the six sessions, and in `keys` but
for the one step whose number changed. Their 24 progress records came 0.28
to 0.65 s past the landing where the run had no speed yet and 1.08 to 1.20 s
where it had one, inside what the table's two rules say of the records they
count, which were counted before these. The other seven sessions the Jetson
runs were not recorded there in round 3: the recorder writes them the bytes
it wrote in round 2.

The other three sessions do not run on that host, each for a reason in the
list below: `archive`, and the two browser sessions, which the application
refuses there before any step. A comparison of a directory that holds them
is status 1 for those sessions: no recording of them ran to its end. No
edit was recorded on the Jetson.

### What master does that the recordings found

None of it is this tool's to change. Each is said as the recordings have
it, and no wider.

- **A browser's seek can crash.** On the RTX 4090 the application died of
  SIGSEGV in a seek of a browser preview in 9 of the 100 recordings of the
  base build that sent one, in 4 of the 39 of the builds with one edit, and
  so in 13 of 139 together, each recording counted once. All thirteen were
  in round 1: 9 of its 96 at the base and 4 of its 32 with the edits a to
  h. Of `browser-seek` as it has been since it waits for the artifact
  reports: 3 of 34 at the base in round 1, and none of the four of rounds 2
  and 3 or of the seven with an edit since. The nine, by this unit's
  recordings: `p1-base-monster/browser-preview/21`,
  `t1-monster/browser-preview/3`, `21`, `22`, `28` and `30`, and
  `p2-base-monster/browser-seek/4`, `5` and `6`, three runs in a row. Every
  one of the thirteen printed `*** SIGSEGV received` after the seek's
  `HSTREAM_SEEK_RECREATION status=published` and the `Pipeline running` that
  follows it, and before any `HSTREAM_SEEK_TIMING`: the signature the table
  holds. All but one had printed the detector's recovery record first
  (`HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok`);
  `t1-monster/browser-preview/21` had not. The crash reports of the first
  twelve were removed from the host, so no core of them is kept. The
  thirteenth's is kept with this unit's recordings, with its core: a scratch
  build whose one edit is a number in the progress record. Nobody has read
  it. No other session died of a signal on that host.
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
- **On the Jetson the Stitched preview failed** in 10 of 10 launches of
  round 1 that showed it, as the launch's first channel or after a switch:
  `downstream preview flow failed: error`, after `nvbufsurftransform ...
  Batch sizes don't match`. The cameras' channels and Program showed their
  pictures 20 of 20 times, also after a switch.
- **On the Jetson the 3840x2160 Program archive failed** in 4 of 4 runs:
  `archive` ended with CUDA errors from the detector
  (`NVDSINFER_CUDA_ERROR`), three times by SIGABRT and once with status 88,
  and with other errors each time. The same five seconds under the discard
  sink, `bounded-run`, ran.
- **On the Jetson the browser preview was refused** in 8 of 8 launches:
  `Could not construct selectable preview: GPU H.264 encoder lacks a
  required low-latency property`, status 9.
- **The application leaves a file in its temporary directory**,
  `tempfile-NUMBER-NUMBER.tmp`: seen on the Jetson after a run that played
  had ended. The recorder does not read that directory.

The Jetson was shared with builds while it was recorded. The three failures
there came every time, and were not recorded on an idle host.

## Adding a session, a record or a lane

- A new session goes into `scripts/sessions/`, and holds what
  [the schema](#the-schema-everything-a-session-file-may-hold) has and
  nothing else. It says `game: true` and never names the game. Make every
  wait name what it waits for closely enough to find one line, and wait for
  work before a step that depends on it. A wait looks for its line after
  the one the wait before it found, so two waits are written in the order
  their lines come. After a seek comes the wait for the seek's answer, in
  the schema's spelling, and then the wait for the next progress record: the
  tool refuses the file otherwise.
- A `send` is a key of the list, or a command of the list in its one
  spelling, without a line end: the recorder writes the line end. `scripts/
  session_comparison.py schema` prints both lists.
- An option, a key, a command or a property that a session needs and that
  is not on the tool's lists is added there, with the kind of each value it
  takes, and the kept schema text and the test's lists by name change with
  it. One whose value is a path is not added as it is: the recorder gives
  the application its directories.
- A session that ends its run with the `q` key or a signal has counts that
  its recordings do not agree on. The table's rules for those counts hold
  for it without naming it.
- A session file and its recordings go together: every recording names its
  session file by the file's hash, and `compare` does not compare recordings
  of two files. After any edit of a session file, a comment's too, record
  the base and the head again.
- A record the application prints for the first time fails the comparison
  until `scripts/session_normal_form.yaml` names it. Keep it whole. A value
  is taken out only for one of the two reasons above: a `measured` field of
  a kind the tool knows, or a field that two kept recordings of one build
  and one session differ in. Keep those two recordings with the test, which
  fails until it finds them.
- A rule that drops a record or a line says in its pattern which form it
  drops, and the kept recordings show the form coming and going. Another
  form stays unclassified, or kept.
- A lane is added for a record that another thread than the main loop
  prints, when a session's recordings at one commit show both orders. It
  gets the narrowest bounds those recordings and the code allow, a lower one
  and an upper one, and its `why` names the recordings.
- A failure the application has at its base, more than once, gets an entry
  under `known_failures`: its end, the step and the outcome the session
  stops with, the records that come before it and the record that never
  does, the day it was first recorded and why. The entry goes when the
  failure is fixed.
- `//scripts:session_comparison_test` holds every session file against a
  stand-in application: `scripts/session_comparison_testdata/sessions/NAME.txt`
  is the normal form of what came of the session there, its launch and its
  steps. An edit of what a session file does changes that text and fails
  the test until the text is written again, with
  `SESSION_COMPARISON_REWRITE=1`, and read. The test also says which
  sessions see each of ten ways the stand-in can be broken, at which step a
  session stops for three more, and what the comparison says of each of
  twenty-two ways against one session. A new session comes with its text
  and its line in those lists.
- Recordings of the application are kept under
  `scripts/session_comparison_testdata/recordings/`: one of every session,
  the pairs that show why each rule is there, and the builds with one edit
  each. `rtx-4090` holds recordings of the sessions as they are, by the
  recorder as it is, and the builds with one edit are recorded under the
  same session files, but for b, which needs a window; `jetson` holds the
  Jetson's recordings of six sessions as they are, the three desktop
  sessions among them; `rtx-4090-round-1` and `jetson-round-1` hold round 1's, by the recorder
  as it was then, the three desktop sessions among them. A directory holds
  the recordings of one build, by the hash of the binary each names: the
  test fails a directory with two, and takes the two recordings that show
  why a rule is there from one build and one session file only. **A
  recording goes there only through `keep`:**

  ```sh
  scripts/session_comparison.py keep RECORDINGS/keys/1 scripts/session_comparison_testdata/recordings/rtx-4090/keys/1
  ```

  The repository is public, and a recording as the recorder leaves it names
  the machine and the person. `keep` writes `output.log` and
  `recording.json` with these replaced, the same way in both, and the normal
  form beside them as `normal.txt`:

  | Replaced | By |
  | --- | --- |
  | The recorder's directories and the build's | `/work`, `/build`, `/tensorrt`, `/scripts` |
  | The account's home, `USER` and `LOGNAME`, the host's name | `/home/user`, `user`, `host` |
  | `gpu_uuid=...`, a `GPU-` identifier | values that name no device |
  | A hardware address, with colons or dashes | `02:00:00:00:00:00` |
  | A session's directory `/run/user/NUMBER` | `/run/user/0` |

  It then refuses a recording in which it still finds one of these forms,
  and names it: 32 hexadecimal digits; an identifier in a UUID's form, bare
  or as a GPU's or a MIG device's, that the session did not give itself; a
  hardware address; an IPv4 address that is not loopback or the unspecified
  one; an IPv6 address, in full or shortened with `::`; a PCI address with
  its domain, of four digits or of NVML's eight; a
  home under `/home`, `/Users` or `/root`; a path under `/var/tmp`; a
  session's directory; a mail address; a password in a URL; the account's
  or the host's name as a word. It also refuses a recording whose normal
  form the rewriting would change. What a run left in its directories is
  kept two levels deep, as it is compared. The test reads every kept file
  against the same list.

  **The list is of forms, and the rest passes**: a serial number, a disk's
  name, a monitor's name, a kernel's or a driver's version string, a name
  written in another case, another machine's name; a PCI address without
  its domain (`01:00.0`), which has the form of a time; and the account's or
  the host's name where a dash joins it to another word or a digit follows
  it, because the names are short words and `rink-mini-map` holds one. Read
  `output.log` before it is committed.

`//scripts:session_comparison_test` holds the session and table readers, the
normal form, each rule of the table with a line it is for, the comparison's
reports and statuses, `keep`, the recorder against a stand-in application
(`scripts/session_comparison_testdata/stand_in_cli.py`), with what it gives
the application, how it ends it at each moment it can be told to end, and
what it does about the game; every session file against that stand-in; and
the kept recordings of the application itself: each one's normal form, the
two recordings that show why for everything the table lets through, what
the comparison says of the builds with one edit each, and what it says of a
kept recording changed as a reviewer changed one. It starts no pipeline.
