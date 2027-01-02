# Shift detection

Shift detection finds when each player is on the ice from a finished run's published files. It reads jersey
numbers out of the run's Program archive and turns them, with a roster, into shifts; `docs/shift-videos.md` is
what is then cut from them.

This page describes what exists. That is the scan, `hstream-shifts scan`, and the three parts it is made of:
the number reader, which looks at one picture of one player and says which number it sees; the evidence
file, which is what a scan of a run writes and what the solver reads; and the play detector, which says
when the puck was in play and where the periods are. And it is the solver, which makes shifts of the
evidence and a roster and is what `hstream-shifts solve` and `detect` run: its front end, its three decoders
and the vote that makes one answer of theirs. `docs/shift-videos.md` has the commands, from a finished run
to a player's video.

## The scan

```
hstream-shifts scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]]
      [--allow-drawn-picture] [--restart] [--work-dir DIR] [--game-start TIME] [--game-id ID]
      [--no-wait] [--follow-stdin]
```

A scan is one pass over what a finished run published: its telemetry database and one Program archive of
the same run. It looks at the archive's key pictures, reads the number on the tracked boxes that are worth a
read, notes the colour of the sweaters it sees, finds the run's play and periods, and writes all of it into
the run's evidence file, `GAME/_hockeymon/shifts/shifts[--label]-N.evidence`. It decides nothing about who
was on the ice: that is the solver's, which reads the evidence ("The solver", below).

`src/libs/shifts/ShiftScan.*`, target `//src/libs/shifts:scan`, with a piece in a file of its own for each
part: `ShiftRun.*` (the pass over the telemetry), `ShiftLooks.*` (where a box lies in the picture, how fast
it moves), `ShiftColour.*` (the colour of a sweater), `ShiftGate.*` (which looks are read), `ShiftOverlays.*`
and `ShiftLaunch.*` (what the run drew into its own picture), `ShiftScanSettings.*` (the baseline's values
and the threads), `ShiftWorkDirectory.*` (where the work is written) and `ShiftNumbersRead.*` (the numbers a
scan lists when it ends). The command is `src/apps/hstream-shifts/Scan.cpp`. None of it uses Qt or a GPU.

A scan needs a software decoder for the archive's codec, and the Jetson's libavcodec has hardware decoders
alone. There `scan` ends with status 69 before its pass over the telemetry, and says that a scan reads
published files and runs on a desktop that holds the game. The tool's commands that scan nothing work there.

### A program of its own

`hstream-shifts scan` does not scan in the tool's own process. A scan decodes pictures and runs the number
reader, and no other command needs the libraries that takes: libavcodec and ONNX Runtime, with what those
load in turn. So the scan is a second program, `hstream-shifts-scan` (`ScanMain.cpp`), built with the tool
and standing beside it, and the tool's `scan` starts it (`ScanProgram.cpp`), as `detect` does for its scan:

- The tool looks for the program beside its own file, which it asks the system for. It does not search
  `PATH` and does not go by the directory it was started in. Where the program is not there, `scan` ends
  with status 69 and names the file it looked for, and so does `detect`; every other command is what it
  was.
- The program gets the command's words, with `--no-wait` and `--follow-stdin` as the command was given
  them, and the tool's standard input, output and error. Every line of a scan is the program's, and it is
  the program that reads the standard input under `--follow-stdin`.
- A stop that reaches the tool, SIGINT or SIGTERM, is sent on to the program: the scan says what it kept
  and ends, and the tool ends with the program's status, as it does however the program ends. A terminal's
  Ctrl-C reaches both by itself.
- A stop that reaches the tool before the program is started starts no program: the tool says `stopped;
  nothing was written` and ends with status 130. The standard input is not asked there: it is the
  program's to read.
- A tool that is killed can send nothing on: the system then stops the program, which ends as a scan that
  is stopped ends, with what it had scanned kept.
- A program that a signal ended fails the command with status 1 and a line that names the signal, and so
  does a file of the program's name that cannot be started. One signal is no failure: a stop that ends the
  program before it watches for one, which is a scan stopped before it wrote anything, status 130.

Started by itself, `hstream-shifts-scan GAME ...` is the command: the same words, the same lines under the
tool's name, the same statuses.

`hstream-shifts detect` is two processes for that reason: its scan is this program, started in the same way,
and its solve runs in the tool, once the program has ended with status 0. Any other end of the program is
the end of `detect`, as it is of `scan`. A stop that was sent on and finds the scan through is the tool's
too: `detect` then ends with status 130 before it suggests or solves (`docs/shift-videos.md`, "Find a run's
shifts"). `solve` and `roster --suggest` read an evidence file and start no program.

On the desktop this page's figures were taken on, the tool names nine shared libraries as needed and the
system's loader maps 18 objects to start it, in 2 ms; for the program it maps 131, in 19 to 21 ms. On the
Jetson the board's libavcodec starts a thread when it is loaded, and a process that may start no thread
ends there before its first line: with the scan in a program of its own, the tool starts in such a process
too.

### Which files

`GAME` is a game directory. The game's id is the directory's name, or what `--game-id` says.

- Without an option the scan takes the game's only telemetry database of a completed run. A game with more
  than one is refused with their numbers.
- `--run N` takes the database of that number.
- The archive is the run's by its name: the database's label and number and one of the kinds
  `shifts.scan.routes` names (the 4K copy, then the master), the first of them that a scan takes. An archive
  that is still being published is not looked at.
- `--database FILE --archive FILE` names both. Where the two do not carry the same label and number, a
  completed receipt of a managed run that names both shows that they are of one run, or `--pairing-asserted`
  takes the person's word. The evidence states which it was (`archive.pairing`: `name`, `receipt`,
  `asserted`). The archive has to be a Program archive: the stitched archive shows the whole canvas, which a
  scan does not map.

Whatever the name says, the pair is then held to its content, which can refute it and cannot prove it:
another run of the same recording passes. The archive lacks at most the run's last eight pictures, and each
picture that is looked at lies as long after the archive's first as its sample lies after the run's first, to
a millisecond and a half. Picture `n` of the archive shows sample `n + 1` of the run.

The run's **origin**, the game time of its first sample, comes from the first source that states it, as for
`import`: the launch configuration the run archived, a receipt, an archive's sidecar. Where none does,
`--game-start TIME` says it; no start is assumed.

### What it takes of a run

- **Instants.** Every key picture of the archive that lies at least `minimum_look_interval_ms` after the
  last one taken. An NVIDIA run's archive has a key picture every half second and, every 256 frames, one
  that comes 267 ms after the last, which gives 2.1 instants a second; an AMD run's has one a second.
- **Looks.** A look is one tracked box at one instant: every box the telemetry has for the instant's sample,
  in its order. The box stays in canvas pixels, as telemetry has it. The scan adds where it lies in the
  picture: the box moved and scaled by the sample's Program camera, and where the Program picture is turned
  (`edge_rotation_left` and `_right` of the sample), its centre turned as the picture is
  (`recording/ProgramView.h`) with the box upright. From that come the box's height in picture pixels, the
  share of it inside the picture, and whether the look lies in the picture, which it does where at least
  half of its torso (15 to 85 % of the width, 15 to 50 % of the height) is inside.
- **Velocity.** From the boxes the same tracker id has up to a quarter of a second before and after the
  instant (15 samples at 59.94 frames a second), the earliest and the latest that are there: the centre's x
  and the feet's y in canvas pixels a second, the time between the two boxes, and the speed in body heights
  a second. An id with one box in that window has none.
- **Colour.** 69 numbers of each look whose box has a part in the picture, from two regions of the box, the
  chest (32 to 68 % of the width, 20 to 45 % of the height) and the upper body (10 to 90 %, 10 to 55 %): for
  each the mean and the median of CIELAB L, the means of a, b, red, green and blue, the shares of black, grey
  and white pixels and of coloured pixels in twelve bins of hue, dark and bright; and the share of the chest
  inside the picture. A region with less than two columns or rows in the picture has no numbers.
  `colour.columns` in the evidence names them.
- **Reads.** For each look the gate keeps, the reader's answer in each band of `shifts.scan.bands`, the torso
  and the narrower band: the number, its confidence and the two raw values. A read is stored whatever its
  confidence; the solver has the floor.
- **The ten-a-second tracks, the play and the periods.** The tracked boxes of the samples on the play
  detector's grid, and what `PlayStretches` makes of them with the model `shifts.play.model` names.

A sample without a Program camera or without a rotation row has no place in the picture: its instant is
stored with its looks, no picture is decoded for it and nothing is read. The run's first samples are such;
the evidence counts them (`instants.before_camera`) and those after the first camera row
(`instants.skipped`), which a warning names.

The looks, the velocities and the colours are computed as the scanner was that the detection was measured
with, operation for operation: the same sums in the same order, single precision where it had single
precision. The colour needs OpenCV's eight-bit conversions to CIELAB and to HSV, which are integer tables;
`ShiftColour.cpp` has them, equal to OpenCV 4.14 on every one of the 16,777,216 colours, so the library
links no OpenCV. The three libraries are compiled with `-ffp-contract=off`.

### Which looks are read

Reading is most of a scan's time, and most looks cannot be read: the player is far away, turned, covered or
fast. The **gate** scores every look from ten numbers that the telemetry alone gives, before a picture is
decoded: the logarithm of the box's height in the picture and its square, the speed and its square, the
vertical speed and its part towards the camera, the speed across, how much of the box another box of the
instant covers, the detection's score, and the share of the torso inside the picture. The score is a
logistic model on those ten, standardised. The model is one file, `src/libs/shifts/models/gate-v1.json`,
built into the library with a note of how it was fitted; `shifts.scan.gate.model` names it, and an id the
build does not hold is refused.

`shifts.scan.gate.share`, 0.5, is the share of a run's looks that is read: the best half by that score. A
scan reads the telemetry before it reads a picture, so it has every look's score before the first read. The
threshold is the score at that quantile of all the run's looks, taken as numpy's `quantile` takes it, between
the two scores nearest the place; a look is read where its score is not below the threshold. Looks whose
scores are equal at the threshold are all read, so a little more than the share can be. The evidence states
the threshold and how many looks were read (`gate.threshold`, `looks.read`).

A look the gate does not keep has no row in `reads`. That is how a look that was not read differs from one
that was read and showed no number, which has its rows with an empty text.

### Digits the run drew

A Program picture holds things that are not players. The scan reads the launch configuration the run
archived in its database for them (`ShiftLaunch.*`).

- **Refused**: a launch that drew boxes on its players (`plot-player-tracking`), the play tracker's marks
  (`plot-play-tracking`), an analytics layer whose feature ran (`player-analytics.draw-pose`, `draw-jerseys`,
  `draw-actions`, `draw-teams`), or burnt a rink map in (`output.rink-map.enable`). Digits drawn there would
  be read as sweater numbers. `--allow-drawn-picture` scans such a run on a person's word, and the evidence
  says so (`allowed.drawn_picture`).
- **Refused**: a run launched without the Program crop (`no-crop`). Its picture is the whole canvas.
- **Marked**: a read whose band meets the brand mark's rectangle or the scoreboard's is stored with
  `overlay = 1`. Each rectangle is an upper bound made from the launch: the brand mark at the lower right,
  always; a real board at its projected size and scale; a generated scoreboard at the largest its zoom
  rule allows for the team names; both side by side where the launch shows both. The evidence states each
  rectangle as shares of the picture with the launch keys it was made from (`overlay.<name>`). A marked
  read does not count in the summary a scan prints, and a solver is to leave it out.
- A run that archived no launch says nothing of all this: the brand mark's place is marked and no other, and
  a warning says that a scoreboard's digits would be read.

### What it refuses, and what it warns of

Refused by name, with status 65, before a picture is read:

- a game with several telemetry databases and no `--run`;
- a database that does not hold exactly one completed run, a run whose samples are not numbered from 1 or
  whose times do not rise, a run that was sought or reset or changed its source or its canvas;
- files named by hand that nothing shows to be of one run;
- a `--work-dir` that is not the full path of a directory that is there, before anything is read;
- an archive that cannot be the run's: too few or too many pictures, a picture whose time is not its
  sample's;
- an archive whose stream may show its pictures in another order than it stores them;
- an archive that gives fewer looks a second than `refuse_below_looks_per_second`, 0.75;
- a run with no origin and no `--game-start`;
- a launch that drew into its picture, a launch without the Program crop, a launch configuration that
  cannot be read;
- a run none of whose instants has a Program camera and a rotation;
- a run whose play cannot be estimated: no tracked box keeps its id for half a second, or nobody moves;
- a run whose list could not be written: a solve copies the game's id as the run recorded it, the file
  names of the database and of the archive and the names of the cameras' chapters into the run's shift list,
  and a list holds text in UTF-8 and file names without a path. The scan asks the list's own rules of those
  names where it starts, before it opens a model, and says `a shift list cannot state this run: ` with the
  rule, as `game_id must be UTF-8`. A game whose directory is named in another encoding is such a run;
- work of the same run that was begun under other conditions (below).

With status 69, as something that is missing: what the game does not hold, which is a telemetry database
of a completed run, the database of the run `--run` names, an archive of the run among the kinds of
`shifts.scan.routes`, and a named file that is not there; a build without a software decoder; a reader's
model that cannot be had; a gate or play model the build does not hold; the program `hstream-shifts-scan`
where it does not stand beside the tool. With status 78: a value of `shifts.scan` or
`shifts.play` that is missing from the baseline or is none, or `workflow.poll_interval_ms`, the time the
owner check before publishing gives a game whose admission is busy; the tool has no fallback for any of
them. With status 1, as a failure: an archive that is no MP4 or cannot be opened.

Warned of, on standard error, and scanned:

- fewer looks a second than `warn_below_looks_per_second`, 1.9. An AMD run's archive, with a key picture a
  second, is such;
- a Program picture that is turned at instants of the run: the boxes are mapped for it, and no reader was
  measured on a turned picture;
- a detector that was a BF16 engine, whose boxes lie on a coarse lattice;
- a frame rate the play model was not fitted on;
- instants without a place in the picture after the run's first camera row;
- a picture the run drew into, scanned on a person's word; a run that archived no launch.

### Where the work is written

A scan writes nothing into the game until it is through. Its work is one file on a local disk that stays:

- `--work-dir DIR` is taken as given, with a warning where it lies on a network file system or in memory.
  It has to be the full path of a directory that is there, and a scan looks at that before it reads a file:
  a mistyped directory is named at once, not after the pass over the telemetry;
- else the first that qualifies of `$HOME/.hstream` and `/var/tmp`: a directory that is there, on a local
  disk (not NFS, SMB, FUSE, tmpfs or ramfs), with room for twice the evidence;
- in it the per-user directory `hstream-shifts-<uid>-<host key>`, which has to be this user's alone;
- where none qualifies the scan stops and asks for `--work-dir`.

The work file is named for the run and for a hash of everything the scan is bound to: the run, the database
and the archive by name and size, the reader's file by its SHA-256, the bands, the gate, the play model, the
look interval, the scanner's version, what the launch drew. Work is committed every 512 instants.

- **A stop** (Ctrl-C, SIGTERM, `q` under `--follow-stdin`) is asked for between two groups of bands, which
  is within a second or two. The scan commits what it has and ends with status 130 and the work file's
  place. Stopped during the pass over the telemetry it has written nothing.
- **`scan` again**, with the same `--work-dir` where one was given, goes on after the last instant that was
  kept, under the same binding. It reads the telemetry again and decodes no picture twice. Work is kept on
  the host that made it: a scan begun on one host is not gone on with on another.
- **Other conditions.** Work of the same run under another binding (another archive, other settings, another
  reader) is not continued and not removed: the scan says where it is and which key differs. `--restart`
  drops the run's work and scans anew.
- **Work that is damaged**, a file of the scan's name that SQLite does not open, is not gone on with and
  not taken away: the scan fails with the file's name, and `--restart` drops it.
- **One scan of a run at a time** works in a work directory. A second ends with status 75; so does one with
  `--restart`, which would take the first one's work away.
- **A work directory that takes no lock file, or that cannot be listed,** fails the scan with status 1 and the
  file's or the directory's name. One that cannot be listed may hold work of the run, so it is not taken for
  an empty one.
- **A game that holds the scan's evidence already** is not scanned again: `scan` says so and ends with
  status 0, before its pass over the telemetry. `--restart` scans anew; the evidence in the game stays as it
  is until the new one is published.

When the last instant is in, the scan publishes: it looks whether an operation owns the game, takes the
shift lock, copies the work file into `_hockeymon/shifts/work/`, syncs it, renames it to its name, syncs the
shift directory and refreshes the game's inventory, where the evidence stands as saved state of the producer
`shifts`. Then it removes the work. Where an operation owns the game, or another shift command holds the
lock under `--no-wait`, the scan ends with status 75 and keeps its finished work; the next `scan` publishes
it without reading a picture.

Two steps of that come after the evidence has its name: the sync of the shift directory, which is what
makes the name itself last through a power cut, and the refresh of the inventory. Where the sync fails, the
evidence stands in the game, whole, and is not taken back. The scan then says so (`... holds the whole
evidence and has its name, but a step after that failed: ...`), refreshes the inventory all the same, prints
what a scan that published prints, keeps its work beside it and ends with status 1. Where the inventory
cannot be refreshed, it says `... is published, but the game's inventory could not be refreshed: ...` and
does the same. Either way the line ends with where the work is kept, and the next `scan` finds that work,
publishes once more without reading a picture, lists the evidence and takes the work away.

### What a scan says

On standard output, a line of progress at most once a second, for the pass over the telemetry and for the
scan, each with a last line when it is through:

```
HSTREAM_SHIFTS stage=telemetry done=139023 total=219532
HSTREAM_SHIFTS stage=scan done=3859 total=7718
```

and, when it has published, how many instants and looks it stored and how many the gate kept, the evidence
file and its size, what this run of the command added and how long each stage took, the peak memory, and
the numbers that were read most with the looks that read each: a look counts for the number its surer band
read, where that read's confidence is at least `summary_confidence`, 0.65, and it is not marked. That list
is what a roster is typed from. Warnings and refusals go to standard error, and so does one line before
the pass over the telemetry, which says what the scan took: the archive, its kind and how it was paired, the
database, the key pictures and the threads. It is said by a scan that goes on to the telemetry. A game that
holds the scan's evidence already is answered in one line on standard output, and a launch that rules the
scan out in one line of refusal: neither says that it scans. A scan also shows lines that the libraries under
it say. The number reader's session says `ONNX CPU inference threads=N` on standard error when the reader is
opened, which is before the look at the game's evidence, so both of those scans say it too; and a reader that
has to fetch its model says `Downloading pretrained asset: ` with the file on standard output before that.

| Exit status | Meaning |
| --- | --- |
| 0 | the evidence is published; or the game holds this scan's evidence already |
| 1 | it failed: a picture that does not decode, a file that cannot be read or written, a step after the evidence had its name; or the program that scans was ended by a signal or cannot be started |
| 64 | the command line is not one the tool takes |
| 65 | refused by name (the list above) |
| 69 | something is missing: the run's database or an archive of it in the game, a named file, a software decoder, the reader's model, a model the baseline names, the program `hstream-shifts-scan` |
| 75 | try again later: an operation owns the game, another shift command holds its lock under `--no-wait`, another scan of the run is at work |
| 78 | a value of the baseline is missing or is none |
| 130 | it was stopped |

### Threads and memory

A scan computes on `cpu_fraction`, half, of the CPUs the process may use, with at most `maximum_threads`,
eight. Under a managed runtime (`HSTREAM_JOB_MANAGED_RUNTIME=1`) the CPUs it may use are its to use in full.
Of that budget the reader gets all but one thread, and one or two threads decode ahead of it: two from a
budget of three on. No thread is kept to particular CPUs.

Measured on the game below, with the budget of eight on a desktop of 16 cores and 32 logical CPUs on
which other work kept six to eleven CPUs busy: the reading thread, with its six helpers, was busy for 995 of
the scan's 997 seconds, and the two decoding threads for 384 seconds together, a fifth of the time each. A
scan waits for the reader. One decoding thread would have kept up at that rate; the second is there for a
reader that is faster, on an idle host or on more threads, and costs nothing while it waits. The reader's own
measurements, under "The number reader" below, say what more threads buy: little past eight.

What a scan holds does not depend on how many pictures a game has: one picture a decoding thread, the bands
of at most 40 instants, the recogniser, and the plan, which is every look and every ten-a-second track row
of the run. The process that scanned that game held 859 MB at its peak, with 98,602 looks and 467,536 track
rows in its plan; a game of an hour and a half has about 160,000 and 750,000.

### What the settings were measured against

`shifts.scan` of `configs/baseline.yaml` holds the values a scan runs with. These are the measurements behind
them, which the baseline's comments give beside each key:

- `routes`, the 4K copy and then the master: the 4K copy holds 94% of the reads the run's stitched archive
  gives, and it is the kind whose whole-game scans were measured. The master is the same picture at four
  times the decoding.
- `minimum_look_interval_ms`, 250: every key picture of an NVIDIA run's archive is taken, also the one that
  comes 267 ms after the last ("What it takes of a run").
- `warn_below_looks_per_second`, 1.9, and `refuse_below_looks_per_second`, 0.75: with every second key
  picture of an NVIDIA run's archive, 1.05 looks a second, a solver's score was 3 to 4 points lower; with
  every fourth, 0.53 looks a second, it was 9 to 11 points lower.
- `bands`: both are read and a solver takes the surer answer. With the torso alone its score was 4 to 7
  points lower, with the narrower band alone about one.
- `gate.share`, 0.5: the better half of the looks holds about nine in ten of the reads that count, 90.7 to
  94% in six games, and cost a solver nothing, at half the reader's work.
- `batch`, 8, the bands that go through the recogniser in one run, and `cpu_fraction` and `maximum_threads`,
  a half and eight ("Threads and memory"): the reader's own timings, under "The number reader" below ("What
  it costs").
- `summary_confidence`, 0.65: the confidence from which a solver was measured to take a read.

`gate.model` and `shifts.play.model` name models that are built into the library: "Which looks are read"
above and "Play and periods" below say what each is.

### What it costs

One recorded game of an hour, scanned on the desktop above, from a local disk, with the shipped settings,
by the tool as it was built while the scan still ran in the tool's own process. The run has 219,532 samples
at 59.94 a second; its telemetry database is 1.8 GB and its 4K Program copy, HEVC, 13.5 GB with 7,718 key
pictures.

| | |
| --- | --- |
| instants, looks | 7,718 and 98,602 |
| looks the gate kept, bands read | 49,301 and 98,602 |
| the pass over the telemetry | 13 s |
| the scan | 997 s: 99 bands a second; 7,717 pictures decoded in 384 s of the two decoding threads |
| publishing | 0.1 s |
| in all | 17 minutes of wall time, 7,321 s of CPU |
| peak memory | 859 MB |
| the evidence | 83 MB |

Two later builds scanned the same game whole and wrote the same evidence, byte for byte. One took 14 minutes
16 s of wall time, 11.4 s of them for the pass over the telemetry, 6,264 s of CPU and 766 MB at its peak. The
other, with the scan in the program the tool starts, took 15 minutes 50 s, 1.0 s of them for that pass,
7,005 s of CPU and 763 MB.

Publishing is a copy of the evidence into the game, with one sync of the copy: 0.1 s onto the local disk
above. Onto a network share, the desktop's home on a file server, over NFS, the same 83 MB were published in
0.6 to 0.7 s, four times in a row, after 1.5 s the first time, into a game directory that had no private
state yet; the copy and its sync alone, by hand, took 0.6 s there. A scan says no line of progress for that
step.

Reading is the cost: ten milliseconds a band on those seven threads beside other work, where the reader
alone on eight threads kept to one cache's cores reads a band in seven. Without the gate the same game has
155,198 bands with a picture to read, so the gate saves a little more than a third of the reading. An
archive with a key picture once a second, an AMD run's, has half the instants to read.

A read that can be stopped half way costs more than it looks: the session's watcher sleeps in slices of ten
milliseconds, and every run of the recogniser then waits for the slice to end. On the graph that stands in
for the model in the tool's test, where the recogniser costs nothing, 5,812 bands took 6.0 to 7.3 s with the
watcher and 0.5 s without; an earlier scan of the game above, with it, read its bands in 1,107 s instead of
995, under a somewhat higher load. So the bands are read without it, and a stop is asked for between two
groups of bands.

### How it was held to the measurements

The detection was measured with a scanner written in Python. The scan is a port of it, and a port can
differ in a way no test of made-up data shows, so one recorded game of an hour was scanned by both and the
two results compared table by table.

- **Instants**: 7,718 in both, the same pictures and samples, the same times to the nanosecond, the same
  camera for each, one of them without a camera in both.
- **Looks**: 98,602 in both. Every box, score, height, share and velocity is the same number, 52 velocities
  that have none included. Of the 6,803,538 colour numbers none differs.
- **The gate**: the same 49,301 looks are read. The two thresholds differ in their seventeenth digit.
- **Reads**: in each band the 49,301 strings are the same. The confidences differ by at most 0.000024 and
  the raw values by at most 0.00015: the Python scanner ran the recogniser on a GPU, the scan runs it on the
  CPU. At a confidence of 0.65 the torso band has 3,695 reads in both and the narrower band 4,863; at 0.8,
  2,458 and 3,415.
- **The ten-a-second tracks**: 467,536 rows, the same.
- **Play and periods**: 50 stretches and three periods, the same as the Python detector's with the model
  that is built in.

Both evidences were then given to the solver the detection was measured with, unchanged, and scored by its
harness against the game's hand-made shifts. With the same play stretches the two predictions are the same
file, byte for byte: 0.809 for all skaters, 0.881 for those with two digits other than 10. With its own play
stretches, those of the built-in model, the scan's evidence scores 0.807 and 0.879, and so does the Python
scanner's evidence with those stretches. The first pair is what the detection's measurements state for this
game: they took its stretches from a model fitted on two other games.

**Reads the run drew over.** 27 of the 98,602 reads carry the overlay mark, on 15 looks: 23 under the
scoreboard's rectangle and 4 under the brand mark's. Seven of them show a number, two at a confidence of
0.65 or more, and none is a two-digit number other than 10 at 0.8. The solver's prediction is the same file
with them and without them.

**A scan that is stopped, and a scan made again.** A scan of that game begun anew with `--restart` was
stopped by a signal when half of its instants were done, and kept 3,881 of the 7,718 in its work file. The
next `scan` went on after instant 3,881, added the other 3,837 and published. Its evidence is the unbroken
scan's in every row of every table; the two files are not the same bytes, because their instants were
committed at other places. Four whole scans of the game gave the same file, byte for byte: by four builds
of the tool, hours apart, with work directories on two paths, the last two begun with `--restart` over the
evidence of the scan before.

### Tests

Made-up data alone: no recording, no model's file.

- `shift_looks_test`, `shift_colour_test`, `shift_gate_test`: the arithmetic, held to a table the measured
  scanner's own functions made (`testdata/shift_scan_cases.inc`): boxes mapped, shares, velocities, numpy's
  sums and quantiles, the gate's ten numbers and its score, the colour of pictures a formula makes, and a
  hash of both colour conversions over every colour. `testdata/shift_scan_cases.py` writes the table; it
  needs numpy 2 and OpenCV and is run by hand, as the play detector's tables are.
  Seventeen of the table's rows were looked for by that script and hold the libraries' `-ffp-contract=off`:
  six boxes whose share inside the picture, six lists of scores whose quantile and five boxes of a turned
  picture whose place come out as another double where a product is fused into the sum after it. The shares
  and the quantiles are the measured scanner's answers. A turned box has no answer in the table: the test
  turns it with the mapping Highlights uses, a product and a sum each, and is compiled with the option
  itself. Built without the option and with `-mfma`, GCC 13.3 for x86-64 fuses twelve products of `looks`
  and two of `gate`, and the two tests fail on fourteen of the seventeen rows; the other three are turned
  boxes that tell products GCC fuses for ARM64, where it fuses seventeen of `looks`, and not for x86-64.
  Seven of the twelve on x86-64 and seven of the seventeen on ARM64 cannot move a result: each adds half a
  width or half a height to an edge, and a half is exact.
- `shift_overlays_test`: the brand mark's rectangle holds everything the product's own drawing code emits
  for it, and the scoreboard's bound everything the generated scoreboard emits, over sizes, scales, names
  and positions; and what a launch configuration is read as.
- `shift_scan_settings_test`, `shift_work_directory_test`: each key of the baseline, missing and wrong; the
  thread budget; which directory qualifies, with made-up answers for what file system a directory is on. The
  place whose per-user directory cannot be made says SKIPPED where the test runs as root, for whom every
  directory takes a new one.
- `shift_run_test`: the pass over a telemetry database written from the recording library's own schema, each
  run it refuses, and how many boxes the pass holds at one time for the velocities: no more than the samples
  within reach of the instants that wait have, which are 32 of the test run's 301. Instants at a sample
  without a tracked box, after the run's last box and nearer to each other than a velocity reaches; a
  database that lacks a table the pass reads.
- `shift_scan_test`: the plan and the scan on a made-up run, with pictures drawn by formula and a reader of
  the pattern: which picture shows which sample, where each box lies, also in a turned picture, which looks
  the gate keeps by scores the test computes itself, what is bound and what is warned of; an unbroken scan
  against one that was stopped and gone on with, and against one with another number of decoding threads; a
  picture that fails; a look outside its picture and a band above its edge; a reader's answer that is no
  number; the commit every 512 instants, seen by a second reader of the work file, and a commit that fails
  beside such a reader; how far the decoders run ahead of a slow reader, which is 24 instants; every instant
  and look of a turned run's evidence against the plan; the game's layout and the publishing, of which the
  shift directory that takes no work directory says SKIPPED under root.
- `shifts_tool_test`: the built tool on a made-up game. A telemetry database written from the schema, an
  archive that the host's ffmpeg encodes from pictures the test draws, and a graph of three nodes that
  stands in for the reader's model: one standing player's sweater shows three stripes that the graph reads
  as 17. Each exit status, the evidence table by table, a scan stopped in its middle and gone on with, an
  owner, another scan at work, a reader's model that cannot be had; which of a run's archives is scanned
  where it has two, and what makes a game's evidence another scan's. Every scan is started through the tool.
  The test reads the built tool's file for the libraries it names as needed and asks the loader for the ones
  those bring: none is the decoder's or ONNX Runtime's, and the program's own list names both. It starts the
  program by itself; copies the tool to a directory without the program, where `scan` ends with 69 by the
  program's name though the program stands on `PATH`; sends a stop to the tool's process alone, which the
  program answers; kills the tool, after which the program ends as a stopped scan; and fails the sync of
  the shift directory after the evidence has its name, with the shim the cuts' cases use. On a host whose
  ffmpeg encodes no H.264
  and on a build without a software decoder the scans that read pictures say SKIPPED, and so does the scan
  without `--work-dir` where the test's own directory is on no local disk, and the scan whose work directory
  lies in memory where `/dev/shm` is no memory file system that takes a file.

## The number reader

`src/libs/shifts/NumberReader.*`. It is a library without Qt and without a GPU, the same code on a CUDA build, a
ROCm build and the Jetson.

### What it reads

A tracked player is a box in a picture. The reader does not read the whole box: it reads a **band** of it, a
part given as fractions of the box (from 20 % to 80 % of its width and 17 % to 42 % of its height is the band
where a sweater's number is). The caller names the bands; the library has none of its own.

1. **The band's pixels.** The band's left and top edge are rounded down to whole pixels and its right and
   bottom edge up, so the rectangle never loses a pixel of the band. Each edge is `left + fraction * width`,
   one product and then one sum in double precision. Where the rectangle leaves the picture the missing
   pixels are black; a rectangle that lies outside altogether, or holds no pixel, is not read at all.
2. **The resize.** The rectangle is resized to 128 x 32 pixels, to the byte as Pillow 13 does it with
   `Image.resize((128, 32), Image.BICUBIC)`: an antialiased bicubic filter in two passes, one along each axis,
   each rounding its result to eight bits. Pillow 13 runs the vertical pass first when the height shrinks by
   more than twice what the width shrinks by, `(height - 32) > 0 and (height - 32) > 2 * (width - 128)`, and
   the horizontal pass first otherwise. A band is mostly narrower than 128 pixels and higher than 32: of the
   40,188 bands of one recorded game, 38,005 took the vertical pass first.
3. **The scaling.** Each byte becomes `byte / 127.5 - 1` in single precision.
4. **The recogniser** answers for three positions, each over 94 characters and an end mark.
5. **The decode.** At each position the likeliest character is taken. A digit followed by the end mark is a
   one-digit number, two digits followed by the end mark a two-digit number, and anything else is no number:
   the end mark first, a letter, a third digit. A leading zero is kept, so `07`, `7` and `00` are three
   numbers. The **confidence** is the product of the chosen characters' probabilities, the end mark's among
   them, and is 0 where there is no number. The reader has no floor of its own: whether a read with
   confidence 0.6 counts is the decision of whoever uses the reads.

A read also keeps the two largest raw values of the first two positions, and says when the recogniser's
answer held a value that is not a finite number. Such an answer is no read, and it is a fault of the model or
its runtime, not a picture without a number.

**Why the pass order is written out.** Each pass rounds, so the two orders give other bytes. The other order
is the horizontal pass first, always: Pillow 10.2.0 runs it, and so does the live jersey analytics' own kernel
(`SemanticGpu.cu`). On the bands of that game it gives other bytes for 37,858 of the 40,188, and at a
confidence floor of 0.65 between two and three reads in a hundred appear or disappear. Neither order reads
better. The thresholds a solver is tuned with belong to one order, and the reader's is Pillow 13's because the
measurements behind shift detection were made with it. The live analytics keep their kernel; the two are not
interchangeable.

**No fused multiply-add.** The band's edges and the filter's coefficients are computed as separate IEEE
operations (`-ffp-contract=off` on the library). A compiler that fuses a product into the sum after it keeps
digits the separate operations round away, and a band edge that lies exactly on a pixel then lands on the
next one. `number_reader_test` has four such bands. On x86-64 the build has no such instruction to use; on
the Jetson and on ARM64 the option is what keeps the bytes the same.

### The model, and its licence

The recogniser is PARSeq, a scene text recogniser, with the weights its authors published
(`parseq-bb5792a6.pt` of release v1.0.0 of https://github.com/baudm/parseq). Nothing was trained for this: the
weights were made from pictures of text in scenes. It seldom reads a number that is not there, which is why
it is used: over 20,094 looks at tracked players it gave, with a confidence of 0.8 or more, 169 numbers that
are on neither team's roster, where the hockey reader of the player-model catalog gave 1,485. The weights are
converted, unchanged, into one ONNX file of 95.7 MB:

| | |
| --- | --- |
| file | `shift-number-reader-parseq-d7ecb708ab84f93b.onnx` |
| SHA-256 | `d7ecb708ab84f93b7c1227517b1aa15c9b7cfd153b4f01b24a50ea5e1548c62c` |
| input | `image`, float32, `[batch, 3, 32, 128]`: red, green and blue planes, rows from the top |
| output | `logits`, float32, `[batch, 3, 95]`: three positions over the end mark (0), the digits 0 to 9 (1 to 10), letters and marks |

The code is under the Apache License 2.0 and so are the weights, by their author's own statement on the model
card of the same file (https://huggingface.co/baudm/parseq-small). The authors name nine sets of training
data; the terms of four of them and of the pictures two of them use could be read and forbid nothing here,
and the terms of five could not be read (RCTW17, ArT, LSVT, MLT19, ReCTS). `docs/shift-number-reader.json`
records the file's origin, each set's terms as far as they could be read, and how the file was checked against
the original model; the notice is in `third_party/native_model_licenses/NOTICE.txt`.

`scripts/export_shift_number_reader.py` makes the file again from an upstream checkout and the checkpoint. It
writes the same bytes run after run, and did so under two versions of PyTorch. A developer runs it; nothing in
a package does.

The file is not one of the player-analytics models: it is in no model catalog, and the live jersey analytics
do not use it.

### How the model arrives

The reader looks for the file in `~/.hstream/models/`, where the product's other downloaded models are. If it
is not there, or a file of that name there has another SHA-256, the reader fetches it from the project's
release `pretrained-assets-v1` (95.7 MB, once) and checks it. A host without a network says that the download
failed.

`HSTREAM_SHIFT_READER_ONNX=/path/to/file.onnx` makes the reader load that file instead, for a host without a
network or for trying another export. Nothing compares that file's hash with anything: the reader hashes
whatever file it loads and returns the SHA-256 to its caller, so that what was read can be traced to the file
that read it. A file whose tensors are not the two above is refused when it is opened.

### What it costs

The reader runs on the CPU, on every host, through ONNX Runtime. That is on purpose: the CPU provider is the
one every build has, so a read means the same on an NVIDIA desktop, an AMD desktop and in a browser's job.
The reader uses no GPU, so it runs beside a GPU job.

Its caller names two numbers, and the library has no default for either:

- **threads**: how many threads the recogniser computes with. The reader has exactly that many, whatever CPUs
  the process may use.
- **batch**: how many pictures go through the recogniser in one run, from 1 to 64. A picture's answer does not
  depend on the batch it is in or on the batch's size.

Measured with the reader itself on a 16-core desktop whose cores are split over two last-level caches of
eight (32 logical CPUs). A run reads 1,024 stored bands again and again for eight seconds after a warm-up, the
resize included. The runs were made twice: during the first set other work kept three to four CPUs of the host
busy (hardly any during one run, the four threads at a batch of 64), during the second about one.

| threads | batch | kept to one cache's cores, first set | left free, first set | kept, second set | left free, second set |
| --- | --- | --- | --- | --- | --- |
| 1 | 8 | 21.8 | | 23.7 | |
| 2 | 8 | 42.4 | | 44.5 | |
| 4 | 8 | 80.8 to 81.0 | 78.2 to 79.0 | 78.7 to 81.7 | 81.3 to 81.8 |
| 8 | 8 | 141.2 to 142.1 | 87.9 to 91.8 | 137.3 to 137.7 | 98.0 to 130.8 |
| 16, every core of both caches | 8 | 112.5 | 107.1 | 117.0 | 113.4 |
| 4 | 64 | 72.4 | | 71.7 | |
| 8 | 64 | 122.0 | | 121.9 | |
| 4 | 1 | 59.7 | | 61.6 | |
| 8 | 1 | 79.3 | | 91.2 | |

Pictures a second; a range is three runs. A whole set of 40,188 bands read at 140 to 141 a second on eight
threads and at 81 on four. The process held 262 to 272 MB at a batch of 8, 569 to 577 MB at a batch of 64 and
231 to 233 MB at a batch of 1.

What follows:

- Of the three batches tried, 8 is the fastest.
- Eight threads kept to the cores of one cache read 137 to 142 pictures a second in each of their six runs.
  Left free they read 88 to 131, fewer in each of theirs, and more than a third fewer while the host was busy:
  nothing keeps free threads on cores that share a cache.
- Four threads read 78 to 82 a second kept or free. Where four threads run did not matter.
- Sixteen threads, on every core of both caches, read fewer than eight kept together.

`src/libs/shifts/ReaderCpus.*` chooses the CPUs for a number of threads:

- as many cores as threads out of one last-level cache domain, one logical CPU of each, and of the domains
  that hold that many cores the last one;
- where no domain holds that many cores, whole domains and then part of one;
- where there are fewer cores than threads, every core and then second threads;
- nothing, where the threads take every CPU the process may use or where the kernel does not describe them.

It answers with the CPUs and one line that says what it chose and why, for a log:
`8 reader threads on CPUs 8-15: 8 cores of one cache domain`. The choice is the caller's to apply
(`PinCallingThread`), before it opens the reader and before it starts threads of its own: the reader never
changes where a thread may run. Three things to know. The thread that asks for a read computes a share of it,
so it has to be kept to the same CPUs. Two readers on one host choose the same CPUs: a second scan beside the
first should be given the other half by hand, or left free. And a thread that is kept to CPUs stays on them
whatever else runs there.

Keeping threads together has paid on one host so far, which is why it is the caller's choice and not the
reader's habit:

- the desktop above, at eight threads, where threads left free may run on cores of both caches;
- on the Jetson (twelve cores in three caches of four, no second threads) kept threads read a little less
  than free ones in every run beside which other work used at most one and a half CPUs: 16.9 to 17.0 pictures
  a second against 17.5 to 17.7 on four threads, and 31.6 to 31.9 against 32.3 to 32.6 on eight, where eight
  threads span two caches either way. The process held 266 to 270 MB. The board's clocks were left to its
  governor: a first look, not a measurement;
- on an AMD host of eight cores under one cache, in a ROCm build, other work disturbed the runs too much to
  say: 40 to 72 pictures a second on four threads and 40 to 106 on eight, kept or free.

**The same reads everywhere.** The reader was held to the Python run its thresholds come from, on the 40,188
bands of one recorded game: cut and resized by the reader, each band is byte for byte the input that run was
given, and at the same thread count every text, every confidence and both kept values are the same to the bit.
Between four and eight threads the recogniser's raw values differ in their last digits, the confidences by
less than 0.000001, and no text differs. A ROCm build on another x86 processor, with the same ONNX Runtime
1.30.0, read the first 4,096 of those bands at four threads to the bit as the Python run had. On the Jetson,
whose ONNX Runtime is 1.32.0, the same 4,096 bands gave the same 4,096 texts, with confidences within 0.00001.
So two hosts give the same reads, and not always the same bits: reads are compared as texts, and confidences
to within 0.0001.

### Tests, and making their tables again

`//src/libs/shifts:number_reader_test` holds every step without a model and without a picture of anything:

- the band's rounding, with the four bands that tell a fused product;
- the resize against Pillow itself: 152 pictures made from four formulas at 38 sizes, each with the hash of
  what Pillow 13.0.0 made of it and of what Pillow 10.2.0 made of it; the reader has to give the first, and in
  the 55 cases where the two differ, not the second; each pass again by hand from the coefficients, with sums
  that leave 0 to 255 on both sides; the coefficients of every size up to 8192 added up, and hashed for the
  ranges the table holds; the 256 scaled values;
- the decode on 24 made-up answers, with the confidence to the bit;
- the session, batches, the thread count, stopping, a picture the reader cannot take, a graph with other
  tensors, the file and its hash from the cache and from the variable, and a cached file with another hash,
  through graphs of three nodes that stand in for the model.

The tables are `src/libs/shifts/testdata/shift_reader_*.inc`, and `scripts/shift_reader_fixtures.py` writes
them; it is the reader's arithmetic in Python and says in its head what each table needs.
`//scripts:shift_reader_fixtures_test` holds the tables in the repository to that script byte for byte, and
where a Pillow is installed it holds the column that Pillow makes to Pillow itself.

With the model's file at hand, `number_reader_smoke_test` draws eight numbers in a block font and reads them:

```
HSTREAM_SHIFT_READER_ONNX=/path/to/shift-number-reader-parseq-d7ecb708ab84f93b.onnx \
  HM_REQUIRE_ONNX_MODEL_TESTS=1 \
  bazelisk test --config=opt //src/libs/shifts:number_reader_smoke_test --test_output=all --nocache_test_results
```

Without the variable the test says that it has no file and passes; `HM_REQUIRE_ONNX_MODEL_TESTS=1` makes that a
failure. Each number is printed with what was read and how sure, so the same lines from two hosts can be laid
side by side.

## The evidence file

`src/libs/shifts/ShiftEvidence.*`, target `//src/libs/shifts:evidence`. No Qt and no GPU: the same code on a
CUDA build, a ROCm build and the Jetson.

A scan looks at a run twice: at its telemetry database, for the tracked boxes, and at the key frames of its
Program archive, for what stands on each tracked sweater. What it finds goes into one file, the run's
evidence. The solver reads that file and nothing else, so shifts can be solved again, with another roster or a
better solver, without the archive and without the database, which is 2 to 3 GB.

### It is no telemetry database

The file is an SQLite database of a kind of its own:

- its application id is 1213416790 (the letters `HSEV`) where a telemetry database has 1213027156, and its
  `user_version` is 1;
- its name ends in `.evidence`, which is none of the suffixes a recording is found by (`.db`, `.sqlite`,
  `.sqlite3`);
- a scan puts it at `<game>/_hockeymon/shifts/shifts[--label]-N.evidence`, named for the run's database,
  and not in the game's root, where recordings are looked for;
- nothing publishes it as a run's output, and `recording::Database::Validate` refuses it.

The library itself knows no game directory. Its callers name every path: the work file, the staging name and
the destination.

### What it holds

Times are the run's clock in nanoseconds. Boxes are pixels of the stitched canvas, as telemetry has them.

| table | a row is | columns |
| --- | --- | --- |
| `meta` | a key and its text | `key`, `value` |
| `instants` | a key frame of the archive that the scan looked at | `k` (0, 1, 2 … in time order), `frame` (the archive's picture), `sample_id` (the telemetry sample it shows), `pts_ns`, `archive_pts_ns` (the picture's own time in the archive), `camera_left`, `camera_top`, `camera_width`, `camera_height` (the sample's Program camera), `angle_deg` (the picture's rotation), `looks` (the tracked boxes at this instant) |
| `looks` | a tracked box at an instant | `k`, `ordinal` (its place among the instant's boxes), `track_id`, `class_id`, `left`, `top`, `width`, `height`, `score`, `source_height` (its height in pixels of the picture), `in_source` (it lies inside the picture), `inside_box` (the share of it that does), `velocity_x`, `velocity_y` (canvas pixels a second), `velocity_dt` (seconds between the two boxes the velocity is from), `speed_heights` (body heights a second), `colour` |
| `reads` | what one reader read in one band of a look | `k`, `ordinal` (the look), `reader`, `band`, `inside` (the share of the band inside the picture), `overlay` (the band meets something the run drew into its own picture), `text` (one or two digits, or nothing), `confidence`, `logit1`, `logit2` (the largest raw value of the first two positions) |
| `tracks10` | a tracked box of the ten-a-second grid | `sample_id`, `ordinal`, `pts_ns`, `track_id`, `class_id`, `left`, `top`, `width`, `height`, `score` |
| `play` | a stretch of play | `start_ns`, `end_ns` |
| `periods` | a period | `number` (from 1), `start_ns`, `end_ns` |

Four things about the values:

- **A value the run does not give is NULL** in the file and NaN in the structs: the Program camera of an
  instant that has none, the velocity and the speed of a look whose id has no box before and after, the two
  logits of a band that had no input. Every other number has to be one: a writer that is handed NaN for it
  refuses the instant.
- **A tracker's id keeps its 64 bits.** Telemetry writes it as the decimal text of an unsigned number; here it
  is SQLite's signed integer with the same bits, and `uint64_t` again in the structs. An id is compared for
  equality and nothing else.
- **`colour`** is the 69 single-precision numbers of the sweater's colour descriptor as one blob of 276
  bytes, least significant byte first. It comes back bit for bit, the NaN of a region outside the picture
  included.
- **A negative zero comes back as zero** in every other real column: SQLite stores a real without a fraction
  as an integer.

### The meta rows

Three rows are the file's own, and a caller cannot set them: `binding` (the keys the scan was bound to, a line
each), `tracks` (`1` once the ten-a-second tracks, the play and the periods are in) and `complete` (`1` in a
file whose scan finished).

The rest are named in `ShiftEvidence.h` (`evidence_key`), in two groups. **What a scan is bound to**: the
run (`run.id`, `game.id`, `database.name`, `database.size`, `run.samples`, `run.frame_period_ns`), the canvas,
the detector's label file and its count of classes as the run's launch states them (`detector.labels`,
`detector.classes`), the archive (`archive.name`, `.size`, `.frames`, `.route`, `.width`, `.height`,
`.pairing`), the run's origin and its source, the stitcher's two offsets, the cameras' starts and first
chapters, each reader's file by its SHA-256 (`reader.<id>`), the bands (`band.<name>`), the gate's model and
share (`gate.model`, `gate.share`), the settings' hash, the scanner's version, the rectangles the run drew
into (`overlay.<name>`), the play model's id and the names of a look's colour numbers (`colour.columns`).
**What a scan found and what a person allowed**: instants before the first camera row and instants skipped
after it, the largest rotation, the looks a second the archive gave, the gate's threshold and how many looks
it kept (`gate.threshold`, `looks.read`), a BF16 detector, a frame rate the play model was not fitted on, a
picture scanned on a person's word. The keys exist so that the scan and the solver name the same rows. A
launch archives the label file's path and not its lines, so no row names a class; `class.<id>` stays
declared for a scan that can. An evidence file holds no time of day, no host and no path: the same run,
archive, reader and settings give the same rows.

### How it is written

`EvidenceWriter` builds the file as a work file, which its caller places on a local disk.

- **Rollback journal, from the first byte.** The writer asks SQLite for it before the first page is written
  and refuses a work file that is in any other mode. A file left in write-ahead mode and copied alone would
  make every later reader create a `-wal` and a `-shm` file beside it, in a directory the web service
  compares file by file.
- **The unit of resumption is the instant.** `AppendInstant` adds an instant with all its looks and reads, or
  nothing of it. `Commit` makes everything added since the last commit durable in one transaction. A scan
  that commits every so many instants loses at most those when it is interrupted, whether its process was
  killed or it stopped by itself: the next `Open` of the same file answers how many instants are in, and the
  scan goes on with the instant of that number. The ten-a-second tracks, the play and the periods are one
  such unit together (`WriteTracks`). A meta row set with `SetMeta` is committed with the instants it was set
  among.
- **What SQLite refuses.** An addition SQLite refuses is undone alone, the status carries SQLite's words, and
  the writer stands where it stood: a row a table rules out, a file another writer has locked, a directory
  in which no journal can be made. A write that fails is another matter: with it SQLite can give up the
  whole transaction, whichever call the statement was of (an instant, the tracks, a meta row, the file's
  mark), and what was added since the last commit is then gone. Before it adds, sets, commits or completes
  anything, the writer asks SQLite whether the transaction it began still stands. Where it does not, or
  where a commit could not be finished, the writer no longer knows what is in the file: every later call
  that adds, sets, commits or completes says so and does nothing (`...; open the work file again`), and the
  next `Open` answers what SQLite kept.
- **The binding.** `Open` takes what the scan is bound to as meta rows. A new file records them. A file that
  is there is continued only under the same ones, key for key and value for value; otherwise `Open` names the
  first key that differs, and never a value, and changes nothing.
- **Complete.** `Complete` marks the file, commits and closes it. Nothing is added afterwards.

### How it is published and read

`PublishEvidence(work file, staging name, destination)` copies a complete work file to the staging name, syncs
the copy, renames it to the destination and syncs the directory. A destination that exists is replaced whole.
A work file that is not complete, that has a transaction left open beside it or that is no evidence is not
published, and nothing is written for it. A copy that cannot be written, synced or renamed is removed, the
destination is left as it was, and the status says which of the three failed. The work file stays; removing
it is its owner's.

`ReadEvidence` opens a file read-only and returns every table. It needs no write to the file or to its
directory and leaves nothing beside it. Before SQLite opens the file, the reader looks at its first hundred
bytes, so that a file in write-ahead mode is turned away before anything is created for it. It refuses, each
by name:

- a file that is not there, that is no SQLite database, or that has another application id;
- evidence of another version;
- a file in SQLite's write-ahead mode, and one with a journal beside it (a scan's work that was interrupted);
- a file its scan did not complete;
- a file that holds more than the reader takes (below);
- what the tables rule out: instants not numbered from 0 on, an instant that states another number of looks
  than it has, a look of an instant the file lacks, a read of a look the file lacks, a colour of another
  size, a stretch of play that is empty or begins before the one before it ends, periods not numbered from 1
  on.

`ReadEvidenceMeta` returns the meta rows alone, under those of these refusals that need no other table: a
file that is not there, its kind, its version, its journal mode, a journal beside it, a scan that did not
complete it, and the limits on meta rows.

| at most | a writer puts in, a reader takes |
| --- | --- |
| instants | 131,072 |
| looks an instant | 1,024 |
| looks | 2,097,152 |
| reads | 8,388,608 |
| rows of the ten-a-second tracks | 8,388,608 |
| stretches of play | 4,096 |
| periods | 16 |
| meta rows, the file's own three among them; a key's bytes; a value's bytes | 4,096; 128; 65,536 |
| a reader's id and a band's name; a read's text | 32 bytes; 8 bytes |

A game of an hour and a half has about 11,000 instants, 160,000 looks and 750,000 rows of the ten-a-second
tracks. `EvidenceLimits` holds the numbers; a caller that names none gets these.

The file's own three rows are meta rows like a scan's: a reader counts them and measures them. So a scan's
rows, the keys of its binding and what it sets with `SetMeta`, are at most 4,093, and the keys of a binding,
which the row `binding` lists a line each, are at most 65,536 bytes together. Before it makes a file, `Open`
refuses a binding that is more, and limits without room for the file's own rows (three rows, a key of 8
bytes, a value of 1 byte). `SetMeta` sets a row that is in again and refuses a new one past the scan's 4,093.
A work file that holds more rows of its scan than the limits it is opened under take is not continued.

### What it costs

Measured with the looks, reads and tracks of two recorded games, written through the writer with a commit
every 512 instants and read back whole, on a local disk with the files in memory:

| | a game of an hour | a game of an hour and a half |
| --- | --- | --- |
| instants | 7,718 | 11,227 |
| looks | 98,602 | 156,795 |
| reads: two readers in two bands, a row for every look | 394,408 | 627,180 |
| rows of the ten-a-second tracks | 467,536 | 742,960 |
| the file | 98 MB | 156 MB |
| written | 1.0 s | 1.7 s |
| read | 0.4 s | 0.7 s |

With one reader, and a row only where a band had an input, the first game's file is 86 MB: the looks, with
276 bytes of colour each, and the track rows are most of it. What a scan writes for that game, one reader's
rows for the half of the looks the gate keeps, is 83 MB. The file is one entry under `_hockeymon`, whatever
its size.

### Tests

`//src/libs/shifts:shift_evidence_test`, on made-up numbers: what goes in comes out, tracker ids above 2^63
and a colour's NaN among it; a writer that is destroyed, and a process that is killed in the middle of a
transaction of several megabytes, each lose what was not committed and no more, and the scan that goes on
writes the file an uninterrupted one writes; a changed binding is refused by its key; a file is published
only when complete; a published file is read with the file and its directory made unwritable, and nothing
appears beside it; a file switched to write-ahead mode is refused with nothing created; and each refusal
above, of the reader and of the writer, by its words. The test keeps a list of the library's sentences, with
a `*` where a name, a number or SQLite's own words stand, and a refusal has to be one of them from its first
letter to its last.

Its corners are files changed by SQL behind the library's back and a disk that does less than it is asked: an
instant that states another number of looks than it has; a read of a look that is not in the file, where the
next look has the read's number in another instant, another number in the read's instant, or is not there; a
journal beside a finished file, empty and not; either byte of the header's journal mode by itself; a file cut
at its header's last byte and one byte before it; a work file that is no SQLite file, one without a table, one
whose binding names a row it lacks; a copy that a limit on a file's size cuts short, which is removed while
the destination stays as it was; a destination that is a directory; a directory that takes the file and cannot
be opened to be synced. A disk that refuses is made of a directory that takes no change and of a limit on a
file's size: an instant, the tracks, a meta row and the file's mark that SQLite cannot journal are not added
and the writer goes on afterwards; a commit whose journal cannot be removed, and an instant whose journal
cannot be written, leave a writer that takes nothing more, and the next writer finds what was committed
before. So do a meta row and the file's mark whose journal cannot be written while two instants stand added
and not committed. After the row the writer takes no instant, no tracks, no row, no commit and no mark;
after the mark it does not complete the file when it is asked again, and the file is neither read nor
published. Either way the next writer finds the last commit. Those cases need a user other than root and
are not run for root. A writer under small limits fills a file to their counts of instants, looks, reads,
track rows, stretches, periods and meta rows, and the next writer and a reader under the same limits take
it. A binding of as many keys as the limits have room for beside the file's own three rows, whose keys are
together as long as a value may be, is taken, and one key or one byte more is not; limits without room for
those three rows make no file. Two writers of one file: the second
is told that the file is locked. A staging name that is a pipe with a slow reader, under a signal every
millisecond: the copy's writes are interrupted and go on with what is left, the reader gets the work file's
bytes, and the pipe, which cannot be synced, is removed and nothing is published. The test also counts the
descriptors the process holds before and after two rounds of writing, publishing, reading and being refused,
and the two counts are the same.

## Play and periods

`src/libs/shifts/PlayStretches.*`, target `//src/libs/shifts:play`. Pure: tracked boxes in, stretches and
periods out, no file and no database.

A **stretch of play** runs from a puck drop to the whistle after it. The **periods** are the game's blocks of
play. Both are estimated from the tracked boxes of a run alone: no scoreboard, no picture, no sound. A shift
list carries them so that a player's video can begin at a puck drop and end at a whistle, and so that a
chapter can say which period it is in. They are estimates, and everything that prints a period should say so.

### What they are estimated from

The detector looks at a run ten times a second (below: the grid). For each such sample it makes eight
numbers of the tracked boxes:

- the **speed** of each box, in body heights a second: how far its bottom centre moved in five samples
  (half a second) under one tracker id, over the mean of its two heights and the time between. Of those
  speeds the quartile, the median and the ninth decile; the share that is **still** (below 0.35) and the share
  that is **fast** (above 1.0); and the **polarization**, the length of the mean velocity over the mean speed,
  which is 1 when everybody moves the same way;
- the **number** of tracked boxes;
- the **mean x** of the boxes' bottom centres, in canvas widths.

Speeds over box heights need no calibration: nothing here is in pixels, and the count is taken against the
run's own median.

From those signals come the model's 48 inputs. 43 of them are means, differences of two means and extremes
over windows of 1 to 45 seconds. Four belong to the set-up and reach further: the time to the next set-up is
counted up to 90 s and the time since the last one up to 150 s, and the largest 3 s speed up to the next
set-up and since the last one is taken over no more than that, or over 60 s where no set-up is in reach. One
is a flag. The inputs look both ways, about a minute and a half ahead at the most, so the detector is a pass
over a finished run:

| group | inputs | what they are |
| --- | --- | --- |
| speed | 10 | the median speed over 1, 3, 7 and 15 s; its rise over 3 and 8 s; its largest 3 s value in the next and the last 10 and 25 s |
| spread | 15 | the quartile, the ninth decile, the still share, the fast share and the polarization, each over 1, 3 and 7 s |
| set-up | 17 | the lowest 2 s speed in the next and the last 6, 12, 25 and 45 s; the largest 2 s still share in the next and the last 12 and 25 s; the time to the next **set-up** and since the last one; the largest 3 s speed up to the next set-up and since the last; whether the sample is itself that quiet |
| count | 6 | the number of boxes against the run's usual number over 3 and 10 s, its rise over 8 s, against 20 s before and after, its largest value in the last 15 s |

A **set-up** is the still moment before a puck drop: at least 1.5 s in which the median speed, averaged over
a second, stays below 0.25 body heights a second and more than 0.6 of the people stand still. It carries most
of the estimate: what leads up to a set-up without play-level speed in between is the stoppage. That is why a
puck drop is placed well and a whistle is not.

Then:

1. **The fit.** The inputs, each less its mean and over its scale, times 48 coefficients, plus an intercept:
   the log-odds of play, held between those of 0.0001 and 0.9999.
2. **The path.** The sequence of play and stoppage with the largest sum of log-odds, where a change between
   the two costs 9.
3. **Short pieces.** A stoppage of under 8 s between two stretches of play becomes play; then a stretch of
   under 3 s becomes none.
4. **The count guard.** A stretch whose median number of boxes is below 0.6 of the median over all play is
   taken out: play needs people on the ice.
5. **The stretches.** From a stretch's first sample to one grid period after its last, each end rounded to a
   hundredth of a second.
6. **The periods.** A gap of the play of 45 s or more may be a break. For each of two windows, 22 to 45 % and
   55 to 80 % of the run's play before the gap, the longest such gap is taken, and one that ends with a
   faceoff at centre ice goes before a longer one that does not. Centre ice is where the mean x over the
   gap's last 3 s lies within 0.08 canvas widths of its median over the play. The periods run from the
   first puck drop to the last whistle, cut at the breaks.

### The model

Of the numbers above, the model's are the grid's period, the fit, the set-up's three thresholds (1.5 s, 0.25
and 0.6) and every number of steps 2, 3, 4 and 6: `src/libs/shifts/models/play-v1.json`. What defines a
signal, an input or a stretch is code: the half second of a speed, 0.35 and 1.0, the inputs' windows and how
far the set-up's inputs reach, the second over which a set-up's speed and still share are averaged, the two
probabilities of step 1 and the hundredth of a second of step 5. The model's file
holds the grid's period, the 48 input names, the fit (48 means, 48 scales, 48 coefficients, an intercept),
the decoding numbers, the set-up's three thresholds, the period picker's numbers, and a note of how it was
fitted. The file is embedded when the library is built; nothing is read from disk when it runs.
`LoadPlayModel("play-v1")` answers it, and an id the build does not hold is refused by name.
`shifts.play.model` of the baseline names the model, and the scan is its reader.

The inputs are code, not model: a model whose 48 names are not the library's, in the library's order, is
refused when it is read.

play-v1 was fitted on three recorded games, as a standardised logistic regression on every fifth sample,
against play lists made by hand; the decoding numbers were chosen on predictions made for each of the three by
a fit on the other two.

### The grid

The model was fitted on one sample every 1001/10000 s. `SelectPlayGrid` takes that grid by time, not by
count: after each sample taken, the sample nearest to one period later. In a run of 59.94 frames a second
that is every sixth sample, and in a run of 29.97 every third, each exactly on its place. The same holds at
any rate of which a whole number of frames is one period: in a run of 119.88 it is every twelfth sample.
At a rate whose frames do not fall on the grid the nearest samples are taken, and the answer says so
(`exact` is false, with how far the worst sample is off): 60.00 frames a second miss by a tenth of a
millisecond a period, 25 by 19.9 ms.

The model was fitted and measured on runs of 59.94 frames a second only. The answer's `step` is how many
samples lie between two of the grid, and the model's `fitted_step` is 6: a run whose grid is exact by that
step is of the rate that was measured. A run of 29.97 has the same instants and half the tracker's frames
between them, which nobody has scored; at a rate off the grid the play is an estimate of unknown quality. The
scan warns of both and notes it in the evidence, and a list solved from that evidence says so.

### How good it was measured to be

Against play lists made by hand, on five recorded games the model was not fitted on, by the Python program
this library is a port of:

- 94.8 % of the time inside the periods is right. A detector that always says "play" would be right 57 to
  72 %.
- A puck drop is 0.5 s off at the median, and within 1.6 s nine times in ten.
- A whistle is 1.6 s off at the median, and within 4.3 s nine times in ten.
- Of a period's 17 stoppages 0.6 are missed and 0.2 are false, counted over twelve games.

On four more games, held to the scoreboard's running clock instead of a hand-made list, it was right 95.9,
95.4 and 92.8 % of the time in three and 89.4 % in the fourth, whose board was read badly.

The periods: over twelve games with 24 breaks, the windows alone find 23, and with the centre-ice cue all 24;
the cue was written after seeing the one that was missed, so that last figure is not a test. Where a break is
found, the period's end is within 1.2 s at the median and the next period's start within 0.7 s; one start of
the 24 was 44 s early.

### What it gets wrong

- **A whistle after a goal comes late**, by 3 to 16 s: the celebration looks like play.
- **A short play between two stoppages is lost**: about one piece of 4 to 12 s a period. A faceoff, a whistle
  and another faceoff within seconds are found as one stoppage.
- **A stoppage without a still set-up is missed**, and a long stoppage can hold a few seconds that look like
  play.
- **The picker is written for three periods.** It looks for two breaks and finds at most two. In a game of
  another shape (two halves, an overtime, a break to resurface the ice in the middle of a period) the period
  numbers are not the game's. Where it finds one break or none it answers two periods or one.
- **A period's boundary can sit a minute off**: a blip of "play" inside a break moves it.
- **The run has to be trimmed to the game.** No measured run held a warm-up, which has skating and no
  set-ups; what the detector makes of one is not known.
- **Other footage.** Every measured game was filmed from between the benches or from across the ice, had
  three stop-time periods and was tracked by the NVIDIA tracker at 59.94 frames a second. A running clock, a
  game without a faceoff after every whistle, another frame rate and another tracker are unmeasured.

### The port

The detector is a port of a Python program written with numpy, and it is held to that program, not to a
description of it:

- It keeps the program's arithmetic: numpy's pairwise sums, its quantiles, its interpolation, the running
  sums of the moving means, the single-precision rounding of the eight signals, Python's compensated `sum`,
  and Python's `round(x, 2)` for a stretch's two ends, which rounds the number the double really is (2.675 is
  2.67, 0.125 is 0.12).
- The target is compiled with `-ffp-contract=off`, as the number reader is: a product fused into the sum
  after it keeps digits the Python rounds away. On x86-64 this build has no such instruction to use. For
  ARM64, GCC 13.3 at `-O3` fuses eight products of the detector without the option, the gap's line and the
  quantiles' interpolations among them, and none with it. Four rows of the arithmetic table (below) come out
  otherwise where those products are fused: an x86-64 build of the target without the option and with
  `-mfma` fuses eight products in the same two functions, and the test fails on those four rows. No build
  without the option was run on ARM64.
- So the eight signals and the 48 inputs are the program's **bit for bit**. The log-odds are not: numpy
  multiplies through a linear algebra library whose order of summing is its own, and has exponentials and
  logarithms of its own. They differed by at most 0.000000000002 on eight recorded games, and no stretch
  differed.

What the program would answer nonsense for is refused instead: a run in which no tracked box keeps its id for
half a second, so that nothing has a speed, a run in which nobody moves, and a model whose period is less
than a millisecond.

On one thread the detector takes under 0.2 s for a game of an hour and a half (53,000 samples, 743,000
boxes): 0.04 s for the signals and 0.14 s for the rest.

### Tests, and making the table again

`//src/libs/shifts:play_stretches_test`:

- **the model**: each number of play-v1 by its value, the fit by a digest of its 145 numbers, an id the
  build lacks, and each member a model's text can lack or hold wrongly, by its name;
- **the grid**: 59.94, 29.97, 119.88, 60.00 and 25 frames a second, a tie, the run's last period, a hole;
- **the signals** of made-up boxes: the quantiles numpy gives for four speeds, what is still and what is
  fast, the five samples between the two boxes of a speed, the time they may lie apart;
- **the inputs** of made-up signals: on a ramp each input says which signal it is made from, how long its
  window is and which way it looks; the set-up's three thresholds and how far its inputs reach;
- **the decoding**: for each number of the model a pair of cases that come out otherwise on either side of
  it: evidence of 18.4 changes the path and 17.6 does not, a stoppage of 7.9 s is bridged and one of 8.008 s
  is not, a play of 2.9 s goes and one of 3.003 s stays, a stretch at 0.59 of the usual count goes and one
  at 0.61 stays; and each length exactly, on a grid of an eighth of a second, where lengths are exact;
- **the picker**: the gap of 45 s, both edges of both windows, the longer of two gaps, the centre-ice cue at
  0.079 and 0.081 and over 3 s, its own count guard;
- **the measured detector**: a made-up game of 13,340 samples and 158,417 boxes goes through the library and
  has to give the table the Python program wrote for it: 15 stretches and three periods to the hundredth of
  a second, and the digest of every signal and of every input of every sample;
- **the arithmetic**: numbers with numpy's and Python's answers. On all but four of the rows a simpler sum,
  interpolation of a quantile, total or filling of a gap answers otherwise, and on four a product fused into
  the sum after it does (below);
- **corners and boundaries**: a run's first sample in the path, in the usual number of boxes and in a break's
  last seconds; a mean over one sample; a set-up near the run's start; a comparison at its own number (a
  speed of exactly 0.35 and of exactly 1, a set-up at its two thresholds, a stretch at exactly the guard's
  share, a break exactly the limit from the centre, a sample exactly 3 s before a break's end); times below
  zero and times no clock has; and each refusal by its whole message.

The made-up game is twelve bodies on a canvas of 9600 by 2000 pixels: three periods of five plays, a still
set-up before each drop, a walk to the next faceoff in each stoppage, two breaks that end at centre ice and
one stoppage inside the second period that is longer than the first break and ends at a faceoff dot, which is
what makes the centre-ice cue decide. `src/libs/shifts/testdata/play_stretches_cases.py` makes it by formula;
`testdata/PlayStretchesCases.h` makes the same game in C++ with the same integers; and
`testdata/play_stretches_cases.inc` is what the Python program answered. `//src/libs/shifts:play_stretches_cases_test`
holds the table to the script: the script still makes the game the table was written from.

The Python program is not part of the repository, so the table cannot be made by a test. To make it again,
with that program at hand:

```
python3 src/libs/shifts/testdata/play_stretches_cases.py rows /tmp/run.db
# the program's feature pass on /tmp/run.db, its detector on the features, and the 48 inputs of its
# feature builder saved with numpy: features.npz, result.json, inputs.npy
python3 src/libs/shifts/testdata/play_stretches_cases.py table features.npz result.json inputs.npy \
  > src/libs/shifts/testdata/play_stretches_cases.inc
```

A changed game needs the same change in `PlayStretchesCases.h`; the digest of the rows says whether the two
agree.

The made-up game does not tell the program's arithmetic from a simpler one: its signals are rounded to single
precision, and a sum that is off in its last place rounds to the same number nearly always.
`testdata/play_arithmetic_cases.py` looks for the numbers that do tell, and writes them with what numpy and
Python answer into `testdata/play_arithmetic_cases.inc`, 35 rows:

- 22 lists of numbers with their mean. On 18 of them another way to add that the script names gives another
  mean than numpy's: one after the other, or numpy's eight running sums and its halves cut otherwise. The
  four lists of fewer than eight numbers tell none of those ways apart: each adds so few one after the
  other, as numpy does.
- Eight pairs of speeds with their quartile, median and ninth decile. In six a quantile depends on which end
  numpy interpolates from. In the last two the ninth decile is another single-precision number when the
  interpolation's product is fused into the difference after it.
- Three runs whose number of periods depends on the last place of Python's compensated sum of the stretches'
  lengths.
- Two gaps of a signal, each with one of the samples numpy's `interp` fills it with: the slope, then the slope
  times the place, then the value before the gap added. Four other forms of that line, and the same line
  with its product fused into the sum, give the sample another number in its last place.

The script names the simpler ways it tells apart and stops if one of them is told apart by no row. It needs
numpy and Python 3.12 or later, which is why no test runs it:

```
python3 src/libs/shifts/testdata/play_arithmetic_cases.py > src/libs/shifts/testdata/play_arithmetic_cases.inc
```

## The solver

`src/libs/shifts/Solver*.{h,cpp}` and `ShiftSolver.{h,cpp}`, targets `//src/libs/shifts:solver_ground`,
`:solver_model`, `:solver_settings`, `:solver_front`, `:solver_paths`, `:solver_presence`, `:solver_lineup`,
`:solver_vote`, `:solver_suggest` and `:solver`. No Qt and no GPU.

The solver turns a run's evidence and a roster into shifts: for each skater, from when to when he was on the
ice. It is three decoders that look at the same evidence in three ways, over one front end, and a skater is
shown in a second when two of the three show him. No decoder refines another; their wrong seconds are
different seconds, which is why the majority is better than any one of them.

- **Decoder T, "paths"**, asks who each tracked body is. It is described below.
- **Decoder P, "presence"**, asks, for each skater and second, how probably he is on.
- **Decoder L, "lineup"**, asks which five skaters of a team are on.

The sections below go through it in the order it runs: the ground all three decoders stand on and the front
end, decoder T with the two roster repairs that rest on it, decoders P and L, the vote, a roster from the
evidence alone for a side nobody typed, and the list a solve writes. Then what the whole was measured to be,
what it gets wrong, and how it is held to the program it was measured as. No decoder alone is an answer:
decoder T has nothing to name a player by whose number is not read, and the other two guess where it sees.

### What it takes

- **The evidence**, as `ReadEvidence` returns it. `MakeSolverEvidence` turns it into the arrays the decoders
  walk: the instants' times, each look with its tracker id, its 69 colour numbers and whether its box lies in
  the picture, the reads by reader and band, the ten-a-second tracks, the play and the periods. Times become
  seconds. **A read the scan marked as meeting something the run drew into its own picture is left out**: a
  digit of a scoreboard is no number on a sweater.
- **A roster**: two teams, each with the numbers its skaters and its goalies wear, 0 to 99
  (`SolverRoster`). The teams are called A and B, and nothing says which sweater is which: the solver finds
  that out. A number named twice counts once, and a goalie's number is no skater's of the same team. Goalies
  are listed so that their numbers are not taken for a skater's; no decoder gives a goalie a shift. The
  document that holds a game's roster is `roster.json` (`docs/shift-videos.md`); the solver takes numbers.
- **Settings**: `shifts.solver` of the baseline (below).
- **A model**: the numbers that were fitted on games whose shifts somebody had written down (below).

A read's text keeps its characters: `07` is not `7`, and a roster's 7 is read only as `7`.

### The front end

The front end decides two things for all three decoders.

**What a read is.** A reader gives a text and a confidence for each band of a look. For each reader in use
(`front.readers`) and each look, the bands are taken in the order `front.rules` names them, and the surer
band's text is the reader's; of two equally sure, the first band's. A band without a text has no
confidence. The text is a **read** when its confidence reaches the reader's floor (`front.min_confidence`).
With the shipped settings that is the stock reader alone, its `torso` and `band` crops, from confidence
0.65.

**Whose sweater a look shows.** Nothing is configured about colours. The solver learns them inside each
game from the reads themselves: a look whose read is a two-digit number other than 10 that one team lists
and the other does not is labelled with that team. From the labelled looks' 69 colour numbers it fits a linear
discriminant between the two teams, and a look whose colour is whole then gets one number, the log-odds
that its sweater is team A's, scaled by `front.colour_temper` and kept inside `front.colour_look_cap`. A
look read both ways by two readers labels nothing. A look whose colour is not whole labels nothing either,
and its number is 0: it says nothing.

A team needs `front.colour_min_labels` labelled looks, 20. Where one has fewer, or every number is on both
rosters, **no colour model is fitted** and colour says nothing: the teams are told apart by the roster
alone, and a number both teams wear cannot be placed. The front end reports how many looks labelled each
team, whether a model was fitted, and how many of the labelled looks the model puts on their own label's
side.

The colour's labels depend on who is listed, so the front end is made again whenever the list of players
changes.

### Decoder T: bodies and stays

A tracker id is not a person: when two players pass, the tracker may hand one's id to the other. Decoder T
therefore does not trust an id across a contact.

1. **Segments.** Two boxes of one ten-a-second sample that overlap by `paths.iou_cut` of their union, 0.3,
   are in contact. An id's contact samples that lie `paths.contact_merge_s` or less apart are one contact,
   with the samples between them. Every id is cut wherever it goes into or out of a contact. A piece is a
   **segment**: one body, as far as the tracks can say.
2. **Chains.** An id's next segment is probably the same body: at `paths.p_stay_into`, 0.95, going into a
   contact and at `paths.p_stay_out`, 0.9, coming out of one.
3. **Standing still.** A body whose centre and feet stay inside 0.6 of its height for ten seconds, most of
   them in play, is standing: a goalie, a player in the penalty box, a bench in view. A segment that stands
   through its play is no skater, whatever number is read on it (`paths.park_*`).
4. **Looks.** A look belongs to the segment of its id that holds its time.
5. **What a look says.** A read of a two-digit number other than 10 weighs for the player who wears it: more
   when the reader is sure (`paths.conf_hi`, 0.95), and, for the stock reader, a little even under its floor
   (`paths.conf_min_stock`, `paths.w2_stock_min`). All reads of one number on one segment weigh at most
   `paths.w_segment_cap`. A one-digit number and a 10 are weak: readers give them where only half a number
   shows. They are weighed by how often the reader gives them, in this game, on bodies that are surely
   somebody whose number shares no digit with them (`paths.hit_rate`, `paths.w1_*`, `paths.sure_body`).
6. **Colour.** The log-odds of a segment's looks are summed, kept inside `paths.colour_segment_cap`, and
   count for the players of that team and against the other's.
7. **Who each segment is.** Each segment is one of the listed players, or nobody of the roster (an official,
   a player the roster lacks), which is `paths.p_other`, 0.3, before anything is read. Reads, colour and
   standing still are weighed, and what is read on one segment counts for the segments chained to it. The
   result is a probability for each segment and player, exact for the chain model.
8. **Stays.** A skater's segments at probability `paths.node_min`, 0.5, or more are sightings of him. In
   time order they are joined into a stay when they overlap, when both lie in one stoppage, or when both lie
   in one play stretch and are probably one stay: the further apart, the less probably
   (`paths.same_stay_g50_s`, `paths.same_stay_slope_s`, `paths.bridge_min`).
9. **Where a stay begins and ends.** A stay first seen within `paths.snap_start_s`, 22 s, of a faceoff began
   at the faceoff; one first seen later in play began there, as a change on the fly. A stay last seen in
   play lasts to the whistle, unless a team-mate came on on the fly more than `paths.exit_entry_after_s`
   after it was last seen: then it ends `paths.exit_lag_s`, 3.5 s, after he came. A stay seen in a stoppage
   begins or ends where it was seen. A stay under probability `paths.extend_min`, 0.7, is not moved.
10. **Shifts.** Stays shorter than `paths.min_shift_s` are dropped; stays that touch, or that only a stoppage
    separates, are one shift.

### Numbers the roster lacks, and the numbers they replace

A scoresheet is typed before the game. It can print a number nobody wears where another is worn. Decoder
T's first result is used to repair that, before any decoder gives its answer:

- **A number is discovered** when the stock reader keeps giving a two-digit number other than 10 that a team
  does not list, on bodies of that team's colour, and no listed number explains it: at least
  `paths.discover_min_looks` looks at confidence `paths.discover_confidence` or more, on at least
  `paths.discover_min_segments` bodies with two such looks each, each body's colour at
  `paths.discover_colour` for that team; at most `paths.discover_max_explained` of the looks on bodies that
  are already a listed player; no listed one-digit team-mate whose digit it holds read on those bodies too
  often; and, where the other team lists the number, enough looks beside those on the other team's colour.
  Numbers are added one at a time, the most read first, at most `paths.discover_rounds`; after each the
  front end and the decoder are run again, because the next candidate may have been this one misread. A
  discovered number is added at the end of the list, as a skater.
- **A listed number is replaced** for each number discovered on a team: among that team's listed skaters with
  a two-digit number other than 10 whose stays by decoder T last `paths.replace_max_stay_s`, 60 s, or less in
  all, the one seen least is taken off the roster (the shortest stays first, then the fewest instants that
  read him, then the smaller number).

Both are reported: the numbers discovered, with how many looks and bodies spoke for each, and the numbers
taken off. A person should confirm them. Setting `paths.discover_min_looks` to 0 switches discovery off, and
nothing is replaced then.

### The settings and the model

Each number that was tuned or fitted is in one of two places. Numbers that are part of the method itself
and were not tuned stand in the code: for example a look's 0.051 s of slack and 0.26 s of reach around a
segment, the 0.8 of a window that its rows have to span and the fifth row at which a window is tried, the
half second by which a stay is moved past a faceoff and a whistle, and the 0.1001 s between two samples of
the tracks.

**Set by hand or by a sweep: `shifts.solver` of `configs/baseline.yaml`.** The keys are named as the
measured program named its parameters, a block a part: `shifts.solver.front`, `shifts.solver.paths`,
`shifts.solver.presence`, `shifts.solver.lineup`, `shifts.solver.vote` and `shifts.solver.suggest`, but for
three keys of `suggest`, which the program has as literals: `min_looks`, `rounds` and `contest_margin_s`.
`ResolveSolverFrontSettings`, `ResolveSolverPathsSettings`, `ResolveSolverPresenceSettings`,
`ResolveSolverLineupSettings`, `ResolveSolverVoteSettings` and `ResolveSolverSuggestSettings` read them, and
`ResolveSolverModelId` reads `shifts.solver.model`; `ResolveSolverSettings` reads all of it at once for a
solve, and gives the settings as text, a line a key in the keys' order, whose hash a list records. Nothing
has a value of its own in the code: a key that
is missing is refused by its name, and so is one that is not what it has to be, with what it has to be. A
number is written in digits, with a point where it has a fraction, and in no other way: no sign, no
exponent, no zero before another digit. Where a key's numbers may carry a minus sign, its decoder's section
below says so. The baseline says in a line or two what each key is.

| block | keys | what they are |
| --- | --- | --- |
| `front` | `readers`, `rules`, `min_confidence.<reader>` | which readers and bands are used, and from which confidence a text is a read |
| `front` | `colour_ridge`, `colour_min_labels`, `colour_temper`, `colour_look_cap` | the colour model: the ridge of its discriminant, the labels a team needs, the scale and the bound of a look's log-odds |
| `paths` | `iou_cut`, `contact_merge_s` | where an id is cut |
| `paths` | `p_stay_into`, `p_stay_out`, `p_other` | the chains, and how probably a body is nobody of the roster |
| `paths` | `park_window_s`, `park_range_bh`, `park_play_share`, `park_penalty` | what standing still is, and what it counts against a skater |
| `paths` | `conf_hi`, `w_segment_cap`, `conf_min_stock`, `w2_stock_min` | reads of two-digit numbers other than 10 |
| `paths` | `hit_rate.<reader>`, `invented_floor`, `rate_prior_looks`, `w1_scale`, `w1_cap`, `w1_hi_bonus`, `sure_body` | reads of one-digit numbers and of 10 |
| `paths` | `colour_segment_cap` | a segment's colour |
| `paths` | `discover_confidence`, `discover_min_looks`, `discover_min_segments`, `discover_colour`, `discover_max_explained`, `discover_digit_ratio`, `discover_other_team_share`, `discover_rounds` | numbers the roster lacks |
| `paths` | `replace_max_stay_s` | listed numbers a discovered one replaces |
| `paths` | `node_min`, `same_stay_g50_s`, `same_stay_slope_s`, `bridge_min`, `extend_min`, `snap_start_s`, `exit_lag_s`, `exit_entry_after_s`, `min_shift_s` | from a player's segments to his stays and shifts |
| `vote` | `votes_needed`, `merge_gap_s`, `min_shift_s`, `unnamed_min_s` | how many decoders must show a skater, the clean-up of what is shown, and from when a stretch nobody is named for is listed |
| `suggest` | `confidence`, `chain_gap_s`, `min_reads`, `contest_margin_s`, `min_looks`, `rounds`, `side_share`, `min_sightings`, `min_minutes`, `weak_min_sightings`, `weak_min_minutes`, `max_shared` | a roster from the evidence alone ("Without a roster") |

The solver knows two readers by name, `stock` and `pinned`: the stock reader is the one the product scans
with, and the names are the ones the evidence's reads carry. A reader or a band in use that the evidence
neither declares in its meta rows (`reader.<name>`, `band.<name>`) nor has a read of is refused by name. The
second reader's keys and weights are there because the solver was measured with one reader and with two; the
shipped list of readers is the stock reader alone.

**Fitted on labelled games: the model, `src/libs/shifts/models/solver-v1.json`.** It holds, for all three
decoders, what was measured on games whose shifts had been written down by hand: decoder T's weights of a
read of 11 to 99 (`w2_stock`, `w2_pinned`, `w2_agree`), decoder P's table of sighting rates, decoder L's four
tables by age, and the weights of a shift's and a candidate's confidence. Each block says where its numbers
come from, and the file says which games by their role: three development games and three validation games,
with two more kept apart and scored once after every number was fixed. The file is embedded when the
library is built. `LoadSolverModel("solver-v1")` answers it, an id the build does not hold is refused by
name, and a member that is missing or is not what it has to be is refused by its name: a table by age that
does not ascend or holds no probability, a rate that is not above 0, a weight of a read that is below 0
(a read counts for its number, and is counted where it weighs more than nothing). The rate table and
the confidence weights are for about two looks a second of the stock reader: another look rate or another
reader needs them fitted again.

### What they get wrong

Decoder T is one of three, and these are its own limits; the vote exists because of them.

- **A player whose number is not read is not named by it.** A bare back, a number hidden by a fold, a
  one-digit number on a dark sweater: decoder T has no sighting of him, and the other two decoders have to
  place him from who else is on.
- **Two numbers read often on one body leave it unnamed.** The reads of one number on one segment count up
  to a cap; a body on which a second number is misread often reaches the cap for both, and neither player
  is probable enough to be a sighting.
- **A change on the fly is found late.** The leaving player is hardly read in his last seconds, and his
  stay is ended when the player who came for him is first seen, not when he left.
- **A roster line for somebody who is not there** stays, unless a discovered number takes its place. And a
  discovered number is a suggestion: a misread that passes every test above would be added.
- **A number worn on both teams** is placed by colour alone; the few looks of a body that get the other
  team's colour go to the other team's player.
- **Without a colour model**, where both teams list the same numbers, decoder T names nobody whose number
  both teams list.
- **A detector that boxes one body twice** makes contacts everywhere, so segments are short and reads are
  spread thin.
- **The play detector's mistakes are inherited**: a stay is moved to a faceoff and a whistle that the play
  detector found.
- **Five skaters a team are not assumed here**: decoder T is content with three or seven players of a team
  at once. The other two decoders know better.

### The port

The front end and decoder T are a port of a Python program written with numpy, and they are held to that
program, not to a description of it.

- The rules that order and round are the program's: halves go to the even number, a tie goes to the first
  of equals, a sort keeps the order of equals, an interval `[start, end)` covers second `s` when
  `start <= s + 0.5 < end`, a stretch of play is play from its rounded start up to its rounded end, a time
  in a stoppage belongs to the stretch before it. `SolverGround.h` holds the ones that are functions, each
  with its test.
- `solver_ground`, `solver_front` and `solver_paths` are compiled with `-ffp-contract=off`, as the play
  detector is. `solver_front_test` and `solver_paths_test` hold it for the front end and for the decoder; in
  `solver_ground` GCC fuses nothing without it, for either processor below, so no test can tell its option.
  Each of the two tests works a small case out once more in the test, a product and a sum each
  and in the library's order: a colour model of three numbers, a parent and its child in the chain, a body
  that stands in part of its rows. The library's values have to be those to the bit, and a product fused
  into the sum after it gives others. Without the option GCC 13.3 has 65 fused instructions in the front
  end and 22 in the decoder for x86-64 with `-mfma`, and 16 and 18 for ARM64, where it fuses on three more
  lines of the front end (the two substitutions and a look's score). Each line's product was fused alone,
  with `std::fma`, and the tests fail for each line but two, whose products are exact: half a box's width,
  and the area of a box whose sides are single-precision numbers, which is how a scan stores them.
- So the segments and each look's segment are the program's **bit for bit**. The colour values and the
  probabilities are not: the program solves the discriminant's 69 equations and multiplies through a linear
  algebra library, and has exponentials and logarithms of its own; here the equations are solved by a
  Cholesky factor and sums are taken in order. A look's colour value differed by at most 0.0000000001 and
  a probability by at most 0.000000000003 on three recorded games, and no decision differed. The count of
  reads on a segment and a shift's two bounds have no such arithmetic in them (a bound is a sum or a
  difference of the tracks' times and the play's): they are the program's bit for bit wherever the
  probabilities fall on the same side of the method's thresholds, as they did in each comparison made.
- Three things are done otherwise than the program does them, on purpose. Tracker ids are ordered as the
  unsigned numbers they are, which is the program's order for every id below 2^63. A look is matched to a
  segment by comparing its id and its time, where the program compares one number made of both, which loses
  the time's last microsecond. And the seconds a listed skater's shifts last in all, which say who makes
  room for a discovered number, are added in the shifts' order. The program's own sum corrects the rounding
  of some of its additions and not of others, by a rule that is an accident of how it holds its numbers. The
  two totals differ in their last place at most, which decides something only where a total equals the
  limit, or another total, to that place.

Held against the program outside the repository, on three recorded games, each with the roster of numbers
worn and with a scoresheet's roster, with one reader and with two: twelve comparisons. Decoder T's seconds
for every skater were the program's in every one of them, 1,546,196 cells of skater and second in all, and
so were the numbers discovered and replaced, the labelled looks and the agreement of the colour model.

On one thread the front end and decoder T take between a tenth and half of a second for a game of an hour
to an hour and a half, with 27,000 to 47,000 segments; reading the evidence file and making the arrays
takes under a second, and the process holds up to 350 MB at its largest, most of it the evidence as it is
read.

### Tests, and making the table again

All on made-up numbers.

- `//src/libs/shifts:solver_ground_test`: the rounding, the first of equals, the seconds an interval
  covers, the play clock at a faceoff's and a whistle's own time, the roster's order, what is taken of an
  evidence and each thing it refuses.
- `//src/libs/shifts:solver_model_test`: each number of solver-v1 by its value, an id the build lacks, and
  each member a model's text can lack or hold wrongly, by its name; a weight of a read below 0, and at 0.
- `//src/libs/shifts:solver_settings_test`: the baseline resolves to the numbers the measured program ran
  with; each key missing, written as a list, a map, a signed number, an exponent, with a zero in front, and
  at and beyond both ends of what it may be, by its whole message.
- `//src/libs/shifts:solver_front_test`: which band's text is a read, a tie included; which looks label a
  team; a colour model of one colour number against its arithmetic done by hand; how many labels are
  enough; a colour number that never varies, the last of the 69 too, with a ridge and without; whose reads
  are a player's with and without a colour model.
- `//src/libs/shifts:solver_paths_test`: each rule of decoder T at the number where it turns, on tracks,
  looks and beliefs made by hand: a contact at exactly the cut and a little under it, contacts five and six
  steps apart, a body that drifts by exactly 0.6 of its height, a look 0.248 s and 0.258 s into a cut, a
  read at each confidence where its weight changes, the chain's probabilities against counting every
  assignment, chains of 400 and of 1,200 segments whose numbers would run out if what a segment says were
  not brought to a sum of 1, a weak number's weight against its formula, each test of a discovery at its
  number and one short of it, who makes room for a discovered number and who never does, sightings 36 and
  37 s apart, a stay first seen 22.0 and 22.1 s after a faceoff, an entry a second and just over a second
  after a stay was last seen, a stay of 3 s and of 2.999 s. Where a rule turns on two numbers being equal
  (a window's rows spanning exactly 0.8 of it, a look exactly between two segments, a posterior exactly at
  what is asked for) the case says so and checks that they are equal to the bit.

`solver_front_test` and `solver_paths_test` also hold the port to the program on made-up games.
`src/libs/shifts/testdata/solver_cases.py` makes 20 games by formula: two teams of ten skaters in two lines
that take turns, tracked ten times a second and looked at twice a second, read in bursts. Each game is one
thing the solver has to get right: a number worn by both teams, a change on the fly, a roster line nobody
wears, a number the roster lacks, two of them, a listed number that is read now and then and never worn, a
player who is never read, a goalie in his crease, a standing body that reads a skater's number, a
team-mate who is misread, a one-digit number and a 10, few reads, two teams with the same numbers, an empty
roster, no play, a short bench, a second reader that reads nothing and one that reads, sweaters that are
nearly alike. `testdata/SolverCases.h` makes the same games in C++ with the same integers, and
`testdata/solver_cases.inc` is what the Python program answered for 22 runs of them: the labelled looks,
the agreement and the summed colour values; the segments and each look's segment by digest; the counted
reads by digest and the probabilities by a weighted sum; the numbers discovered and replaced; and for every
skater the instants that read him and decoder T's shifts, their bounds by digest. `solver_paths_test` then
checks, on the same games, what each was made for: the claims of the Python program's own test, as far as
they are decoder T's. `//src/libs/shifts:solver_cases_test` holds the table to the script: the script still
makes the games the table was written from.

The Python program is not part of the repository, so the table cannot be made by a test. To make it again,
with that program at hand: `python3 src/libs/shifts/testdata/solver_cases.py games` prints the runs, their
games and their rosters; the program's front end and first decoder are run on each, with its discovery and
replacement; and `python3 src/libs/shifts/testdata/solver_cases.py table RESULTS.json` writes the table
from what it answered. A changed game needs the same change in `SolverCases.h`; the digest of each game
says whether the two agree.

### Decoder P: presence

`src/libs/shifts/SolverPresence.{h,cpp}`, target `//src/libs/shifts:solver_presence`. No Qt and no GPU.

Decoder P follows no body. It asks of each skater, second by second, how probably he is on the ice, from
four things it knows about hockey: a number read on a body is a sighting of its player; a stay on the ice and
a rest last about so long; five skaters of a team are on; and team-mates change together, in lines that
stay together. It starts from the front end and the list of skaters that decoder T's roster repairs left
(`SolvePaths`), so all three decoders speak of the same players.

1. **Sightings.** A read counts here whether its number is on the roster or not, as long as it reaches its
   reader's floor: a number nobody wears still says that the body shows another number. Reads of one number
   on one tracker id that lie `presence.chain_gap_s`, 5 s, or less apart are one **sighting**. It has its
   reads, how many of them the stock reader gave, and a colour: the colour values of its looks summed and
   kept inside `presence.colour_sighting_cap`. `07` and `7` are one number here: a sighting is of what the
   text is worth.
2. **A contested sighting is dropped.** Where another number is read on the same id from
   `presence.contest_margin_s`, 5 s, before the sighting to 5 s after it, and one such number has more reads
   there than the sighting has, the sighting is a misread and counts for nobody. Only the reads that can be
   trusted contest: those of a two-digit number other than 10, and those the stock reader gave.
3. **What a sighting says.** A skater's sightings are those of his number. Each weighs by how probably its
   sweater is his team's: the logistic of its colour; without a colour model, 1 for a number only his team
   lists and a half for a number both list. A sighting has a **mark**: its reads (1, 2, 3 or more) and how
   many of them were the stock reader's (0, 1, 2 or more). The model holds, for each mark and for three
   classes of number (two digits other than 10; 10; one digit), how many such sightings a second come of a
   player who is on, and of one who is off. A sighting speaks for its skater by the ratio of the two, spread
   over its seconds; a second of a period that no sighting covers speaks a little against him, by the
   difference of all the rates. A sighting of three reads or more of a two-digit number other than 10, two of
   them the stock reader's, comes a hundred times as often of a player who is on as of one who is off; a
   single read of a one-digit number by the stock reader 1.6 times as often, and one by the other reader as
   often of either.
4. **Periods.** A period counts from `presence.period_lead_s`, 30 s, before its detected start to
   `presence.period_tail_s`, 10 s, after its end. Outside the periods no absence counts against anybody,
   and nobody is shown. Where no period was detected every second counts.
5. **Stays and rests.** A skater is a chain that is on or off. A stay lasts `presence.shift_mean_s`, 82 s,
   on average, and a rest as much longer as he is more often off than on, which follows from how many
   skaters his team lists against the `presence.skaters_on`, five, it has on. A stay passes through
   `presence.shift_phases` phases and a rest through `presence.rest_phases`, so that neither ends as soon
   as it began. Changes are made cheap where they happen: `presence.boundary_at_stoppage`, four in five,
   fall into a stoppage. No change is more probable than `presence.switch_cap` in one second. The
   probabilities are exact for this chain.
6. **Five on the ice.** Each team has a price in each second of play. After each pass over the skaters it
   rises where the team's expected count is over five and falls where it is under (`presence.price_step`,
   `presence.price_step_halves_after`, inside `presence.price_bounds`), and a skater pays his team's price
   for being on in that second, divided by the seconds of the play stretch around it, so that the price is
   what a whole stretch costs; a stretch shorter than `presence.price_min_stretch_s` divides as one of that
   length. That is how a skater nobody reads gets ice time: his team is one short without him.
7. **Team-mates change together.** A skater's change is made more probable in the seconds in which
   changes of his team-mates are expected within `presence.sync_window_s`, 6 s, either way
   (`presence.sync_beta`, `presence.sync_damping`).
8. **A skater's own rates.** After the first round each skater's rates are scaled by what was seen of him:
   his sightings in play against what the model expected in the seconds without one
   (`presence.player_prior_sightings`, `presence.player_multiplier_bounds`). A player whose number the
   readers like is expected to be sighted more often, and his silence then says more.
9. **Lines.** In the last rounds the team-mates the readers know well tell about the others: a skater
   with a two-digit number other than 10 and sightings of two reads or more that weigh
   `presence.mate_source_min_sightings` in all. From the round before, the decoder measures how often such
   a team-mate is on while a skater is on and while he is off, and then counts the team-mate's being on,
   or off, for or against the skater (`presence.mate_weight`, `presence.mate_clip`,
   `presence.mate_smoothing_s`, `presence.mate_damping`).
10. **Rounds.** Two rounds, and `presence.mate_rounds` more in which team-mates count, of
    `presence.price_iterations` passes each: 120 passes with the shipped settings.
11. **Its answer.** A skater is shown in a second where his probability reaches `presence.on_threshold`,
    0.45, inside a period. The vote takes those seconds after its own clean-up (`CleanedMask`: a hole of a
    few seconds between two shown pieces is closed, then a piece of a few seconds is dropped; the two
    numbers are the vote's, `vote.merge_gap_s` and `vote.min_shift_s`), and the probabilities themselves
    for a shift's confidence.

`SolvePresence` is the decoder; `PresenceMask` gives a skater's seconds as the vote takes them. Each step is
a function of its own with its test (`PresenceSightings`, `SkaterSightings`, `SkaterLogOdds`,
`PresencePosteriors`, `MovePresencePrice`, `PresenceSync`, `SkaterMultipliers`, `IsMateSource`, `MateSays`
and the smaller ones beside them). It can be stopped between two passes. It holds five numbers for each
skater and second, its answer among them: about 6 MB for thirty skaters and an hour and a half.

**Its settings** are `shifts.solver.presence` of the baseline, named as the measured program named them,
read by `ResolveSolverPresenceSettings` with the rules of the other blocks. Two keys hold a pair of bounds,
written as a list of two numbers, the lower first; `price_bounds` is the one key of the block whose
numbers may carry a minus sign. One parameter of the measured program is no key: its `support_min_lr` fed a
list that nothing read. **Its fitted numbers** are the model's `presence.rate_init`: the table of sighting
rates, 48 numbers.

| keys | what they are |
| --- | --- |
| `chain_gap_s`, `contest_margin_s`, `colour_sighting_cap` | what a sighting is, what contests one, the bound of its colour |
| `shift_mean_s`, `shift_phases`, `rest_phases`, `skaters_on` | how long a stay lasts, the phases of a stay and of a rest, the skaters a team has on |
| `boundary_at_stoppage`, `switch_cap` | where changes fall, and the most probable a change is in one second |
| `period_lead_s`, `period_tail_s` | the seconds before and after a detected period that belong to it |
| `price_iterations`, `price_step`, `price_step_halves_after`, `price_min_stretch_s`, `price_bounds` | the passes of a round, and the price that holds a team's count |
| `sync_beta`, `sync_window_s`, `sync_damping` | team-mates changing together |
| `player_prior_sightings`, `player_multiplier_bounds` | a skater's own rates |
| `mate_weight`, `mate_clip`, `mate_smoothing_s`, `mate_source_min_sightings`, `mate_rounds`, `mate_damping` | what well-read team-mates tell |
| `on_threshold` | the probability from which a skater is shown |

**What the decoder refuses**, by name: a model whose table holds a rate that is not above 0; settings with
no phase for a stay or a rest; and phases that would pass more than once a second, which is more phases of
a stay than its mean seconds, or more phases of a rest than a team's mean rest has seconds. The last depends
on the roster: a team that lists few skaters rests briefly.

**What it gets wrong.**

- **A change on the fly.** The chain prefers changes at stoppages, and a leaving player is hardly read in
  his last seconds. In the made-up game with one change on the fly, decoder P keeps the player who left
  on for 26 of the 27 s that are left of that play stretch, and shows the one who came for him in the
  last of them alone. Decoder T is the one that sees an entry on the fly.
- **It does not know standing from skating.** A goalie whose number is read as a skater's, a player in the
  penalty box: their sightings count like any other. Decoder T refuses them.
- **Five are always assumed.** In a penalty kill one of the shown skaters is wrong, and with a sixth
  skater on the ice one is missing.
- **A roster line for somebody who is not there** can be given ice time where his team is short, because
  the price fills the count with whoever is listed.
- **A sighting is of a tracker id.** Reads of a number on one id five seconds apart are one sighting, also
  where the id passed to another body in between.
- **A number worn on both teams** is placed by colour; without a colour model its sightings count half for
  each team's player, and both are shown alike.
- **A period found wrongly** moves what counts: a minute outside the detected periods has no absence and
  nobody shown.
- **The rate table is for one look rate and one reader**: about two looks a second of the stock reader.

**The port.** Decoder P is held to the Python program as the front end and decoder T are, with the same
rules of rounding and order and with `-ffp-contract=off`. One expectation of `solver_presence_test` holds
the option: a skater's own rates from a probability of 1e-20 a second come out otherwise where a product is
fused into the sum after it. The decoder's other products were not gone through one by one.

- The sightings are the program's **bit for bit**: which reads are one, their times, their counts and what
  contests them. So are the seconds a sighting covers.
- A sighting's colour is taken as the program takes it, as the difference of two running sums over all
  reads, and a skater's share of a sighting, where his own rates are scaled, likewise. The sums' rounding
  decides something there: a sighting whose looks' colours cancel is his team's or not by it.
- Every other sum is taken in order, where the program's are taken in pairs or by a linear algebra
  library, and the exponentials and logarithms are the platform's. The probabilities therefore differ in
  their last digits: by at most 1.2e-15 on the made-up games and by at most 3.2e-13 on three recorded
  games.
- Done otherwise than the program does, on purpose: tracker ids are ordered as the unsigned numbers they
  are; a text of nothing is no read whatever the floor, where the program stops with an error once a
  floor of 0 lets one through; a grid shorter than the window of the sync is solved, where the program
  stops; and the refusals above, where the program computes on with probabilities over 1.

Held against the program outside the repository, on three recorded games of 61 to 84 minutes, each with
the roster of numbers worn and with a scoresheet's roster, with one reader and with two: twelve
comparisons, of 26 to 31 skaters and of 109,920 to 144,043 cells of a skater and a second, 1,546,196 cells
in all. In each of the twelve the program was run beside the port. The sightings, 4,162 to 18,415 of them,
were the program's bit for bit; the seconds shown were the program's in every cell, before the vote's
clean-up and after it; and the nearest that a probability of the program came to the threshold was 4.5e-7,
over a million times what the two differ by. For the six comparisons with the roster of numbers worn the
program's answers are kept: the kept seconds were the port's in every cell, and so were the kept
probabilities, which are in single precision, with the port's rounded to it.

On one thread decoder P takes about a second for a game of an hour to an hour and a half with 26 to 31
skaters, where the program takes 11 to 16 s. The process's largest size is unchanged by it: the evidence
as it is read is larger than anything the decoder holds.

**Tests, and making the table again.** All on made-up numbers.

- `//src/libs/shifts:solver_presence_test`: each rule at the number where it turns, on looks, reads and
  probabilities made by hand: reads exactly 5 s apart and one step of a double more; a contesting read
  exactly at the window's ends and one step outside; which reads contest; the marks; a sighting's weight for
  each team, at exactly a half, and without a colour model; what a second with and without a sighting says,
  inside a period and outside; the chain's probabilities against counting every way a chain of up to eight
  phases can pass through its seconds, a chain of twenty thousand seconds, chains whose numbers run to the
  ends of what a double holds, and the bound of 40 at one step of a double either side; a team's share on
  the ice at both of its bounds; where changes fall at one second in a thousand and in a thousand and one;
  the price at and beyond its bounds; the sync's window at the grid's ends; who is a source at exactly ten
  sightings; what a team-mate tells at its bounds; a skater's own rates at both bounds; the clean-up of a
  mask hole by hole; the decoder stopped at a chosen pass; and each thing it cannot run with, by its whole
  message.
- The same test holds the port to the program on the made-up games of `solver_cases.py`.
  `src/libs/shifts/testdata/solver_presence_cases.py` names 31 runs: the 22 of `solver_cases.py` with the
  baseline's settings, one whose play begins in the grid's first second, and 8 that change decoder P's
  settings (no mates, no sync, no source, a chain of one phase each and of eleven, periods that leave
  seconds out, and two that move 26 of the 28 keys each, so that each of the 28 is at another value in
  one run at least). The decoder runs in 30 of them; the one with an empty roster has nobody to solve for.
  `testdata/solver_presence_cases.inc` is what the Python program's decoder P answered for each: the
  sightings by digest; for every skater his sightings, his covered seconds, his own multipliers, the sum of
  his probabilities, plain and weighted by the second, and the seconds he is shown, before and after the
  vote's clean-up, by digest. The table also says how near a probability came to the threshold, and the
  test refuses a table in which one came nearer than two programs may differ. It then checks what the
  cases were made for, as far as that is decoder P's: every skater of two lines shown exactly as he plays;
  a number worn by both teams shown for each in its own stretches; a listed number nobody wears shown in
  no second; a player who is never read shown all the same, from the count and his line; a second reader
  that reads nothing changing nothing.
- `//src/libs/shifts:solver_presence_cases_test` holds the table to the script: its runs and the settings
  each changes.
- `//src/libs/shifts:solver_settings_test` has the block's rows: each key against the number the measured
  program ran with, missing, malformed and at both ends of what it may be, and the two pairs of bounds.

To make the table again, with the Python program at hand: `python3
src/libs/shifts/testdata/solver_presence_cases.py runs` prints the runs with the settings each changes;
for each, the program's front end, first decoder, discovery and replacement are run on the game of
`solver_cases.py`, then its decoder P with those settings and its clean-up; and `python3
src/libs/shifts/testdata/solver_presence_cases.py table RESULTS.json` writes the table from what it
answered.

### Decoder L: the set of five

`src/libs/shifts/SolverLineup.{h,cpp}`, target `//src/libs/shifts:solver_lineup`. `SolveLineup` takes the
front end `SolvePaths` returns and answers, for each skater, his stays on the ice.

Decoder L does not ask who a body is or whether one player is on. It asks **which five skaters of a team
are on**, and answers for the five together. A state is a set of five of the team's skaters, and the
decoder finds the best sequence of sets through the game among all of them: 1,287 sets for a team of 13,
15,504 for a team of 20.

1. **Steps.** A period is taken from `lineup.pre_period_s`, 20 s, before its first faceoff, where the line
   that starts stands waiting, to its last whistle. It is cut into steps of `lineup.step_seconds`, 1.9 s:
   four instants at two looks a second. A step never crosses a faceoff or a whistle.
2. **What may change the set.** Inside a play stretch the set changes by one player leaving and one
   entering, on the fly, before any step but the stretch's first. In a stoppage it may change freely,
   once: before the first step that begins `lineup.stop_change_after_s`, 1 s, or more after the whistle.
   Free means up to five swaps in a row, which is any other set. What is read in the rest of the
   stoppage then counts for the line of the next faceoff. A period begins with any set, at no cost.
3. **What a change costs.** The model's four tables by age say how likely a player who has been on for so
   long leaves at a stoppage, how likely one who has rested for so long enters at one, and the same two
   for a second of play. A long shift makes leaving cheap and a long rest makes entering cheap. A step in
   which nobody changes counts for every player staying where he is. A swap on the fly costs
   `lineup.fly_extra_cost` more (it is below 0: less), and less still within `lineup.fly_burst_window_s`
   of the last one, because changes on the fly come in bursts (`lineup.fly_burst_bonus`). Leaving on the
   fly costs more for a player whose number was read a moment ago (`lineup.fly_exit_recent_s`,
   `lineup.fly_exit_recent_cost`): a player who leaves is hardly read in his last seconds.
4. **What speaks for a set.** An event is a look, inside a step, whose read is a skater's number of either
   team. It counts for a team by how probably the look's sweater is that team's. A player on the ice is
   read as his own number at a rate of his own, as a number that differs from his in one of two digits at
   a small share of it (`lineup.confuse_sub`), and as one digit of his two (`lineup.confuse_trunc`).
   Every number also has a background rate, whoever is on. A read of a number speaks for the sets that
   hold its wearer by how much more often it is read while he is on. As far as the look is the other
   team's, the read is explained by the other team's set instead.
5. **Silence.** A player on the ice who is not read costs his set a part of his rate, an instant
   (`lineup.silence_weight`), and less the longer he has gone unread (`lineup.silence_shape`), so that a
   player who is hard to read is not dropped for it.
6. **Three decodes.** The rates are not known beforehand. The first guess takes a fixed share of a
   number's reads for background (`lineup.bg_share_two_digit`, `lineup.bg_share_weak`, never under
   `lineup.bg_floor`) and gives the rest to its wearer. After a decode a number's background is its rate
   while its wearer is decoded off the ice, and his own rate is what it has more while he is decoded on,
   pulled to the first guess with the weight of `lineup.rate_prior_instants` instants. The decoder decodes,
   measures, decodes, measures and decodes; the third decode is its answer. Team A is decoded before team
   B each time, each with the other's latest sets; the first time, team A with nothing known of team B's.
   With two readers a reader's rates are measured on a
   decode made with the other reader alone, so that what a reader invents cannot confirm itself, and the
   third decode uses both. A reader that reads nothing in the game is left out.
7. **Lines.** From the second decode on, two players who were decoded on the ice together more often than
   chance count for each other: for each second of play, `lineup.line_weight` times the logarithm of how
   much more often, smoothed by `lineup.line_smooth_s` seconds and kept inside `lineup.line_clip`. Only
   stays whose own reads are worth `lineup.line_min_evidence` count for it. This is how a player whose
   number is never read is placed: with the line he is on with.
8. **The answer.** A player's stay runs from the start of the first step that has him in his team's set to
   the end of the last, inside one period.

A team with fewer than five skaters is filled with placeholders nobody can read; they are never part of
the answer. A team with more than `lineup.max_skaters`, 20, keeps those whose number is read at the most
instants on looks of its colour, the earlier in the roster of equals; the others are named in
`SolverLineup::left_out` and get no stay from this decoder. The decoder has an answer whenever there is a
skater and an instant (`SolverLineup::ran`); where it then finds no period with play, its answer is that
nobody is on, and that counts in the vote.

`shifts.solver.lineup` holds its 23 keys, read by `ResolveSolverLineupSettings` as the other blocks are.
One of them has a sign, `fly_extra_cost`, and is written with a minus where it is below 0; no other key
of the block takes one. Two are lists of two numbers, `fly_exit_recent_s` and `fly_exit_recent_cost`.
`max_skaters` is 5 to 25: a team of 25 has 53,130 sets, and the decoder keeps where each set came from
in sixteen bits. The four tables by age are fitted and are the model's (`lineup` of `solver-v1.json`), and
`SolveLineup` refuses by name a table or a setting it cannot run with: a table without a knot, with knots
that do not ascend or with a value that is no probability between 0 and 1, a divisor at 0
(`fly_enter_ref`, `line_smooth_s`, `bg_floor`, `rate_prior_instants`, `silence_shape`), a `max_skaters`
outside 5 to 25.

| keys | what they are |
| --- | --- |
| `step_seconds`, `pre_period_s`, `stop_change_after_s` | the steps, where a period begins, and when a stoppage's free change comes |
| `fly_enter_ref`, `fly_extra_cost`, `fly_burst_bonus`, `fly_burst_window_s`, `fly_exit_recent_s`, `fly_exit_recent_cost` | what a swap on the fly costs beside the tables |
| `rest_at_period_start_s` | the rest everybody is taken to have had when a period begins |
| `line_weight`, `line_smooth_s`, `line_clip`, `line_min_evidence` | the line prior |
| `confuse_sub.<reader>`, `confuse_trunc.<reader>` | how often a player is read as a number that looks like his |
| `bg_share_two_digit`, `bg_share_weak`, `bg_floor`, `rate_prior_instants` | the first guess of the rates, and how far a measured rate is pulled to it |
| `silence_weight`, `silence_shape` | what an instant without a read costs |
| `max_skaters` | the most skaters of a team the decoder takes |

### What decoder L gets wrong

- **It always shows five.** During a penalty one shown player is not on, and with an empty net one who is
  on is not shown. Team strength is not in the evidence.
- **A player who is never read is placed by his line.** That is right where lines are steady. Where two
  such players of a team could each fill a place, nothing that is read tells them apart: how long each
  has been on or off decides, and between two who are level in that too, the order of the sets.
- **A change on the fly is found late.** The set changes when the reads of the player who came on begin to
  outweigh the silence of the one who left, a burst of reads later.
- **It does not know standing from skating.** A body that stands still all game and reads a skater's number,
  a goalie whose 1 is read as 11, is that skater to this decoder for as long as it is read.
- **A roster line for somebody who is not there** can be given a place nobody else is read into. He is
  never read, so only this decoder and decoder P can show him, and the vote shows him where both do.
- **Too long a roster** loses the skaters read least: they get nothing from this decoder, and only the
  other two can show them.
- **It answers only inside periods**, from twenty seconds before a period's first faceoff to its last
  whistle, and its steps hang on the faceoffs and whistles the play detector found.
- **A look whose colour is wrong** hands its read to the other team's set. With a number both teams wear
  that is a read of the other team's player.
- **A few reads of a number can be taken for a team-mate's.** A player is read as a number one digit away
  from his at a small share of his own rate. Where a team-mate with such a number is read much, that share
  explains a few reads of the first number, and its wearer is not shown for them.

### Decoder L: the port

Decoder L is a port of the measured program's decoder, as the front end and decoder T are, and is held to
that program.

- **Ties.** A period begins with every set at the same score, and two sets that differ in players nobody
  reads stay level. The first of equals is then taken in fixed orders: the sets of five and of four in the
  order of their members, a set of four's supersets in the order the sets of five lose their first member
  to it, then their second, and so on, and a swap replaces a set's score only where it is larger.
  `SolverLineupLattice` holds these, each with its test.
- **A stoppage's swaps.** A swap can take a set's member out and put him back. The set is then its own
  source and has not moved, but its score is higher wherever, at his age, the chance of leaving and the
  chance of entering add up to more than 1: by the model's tables, for a player who has been on from 69
  to 347 s. The program lets that count, and ends a stoppage's five swaps at the first that gives no set
  another source, whatever that swap did to the scores. The port does both: without that end a team of
  one set would gain five times in a stoppage what the program lets it gain once.
- **Sums.** Which of two sets is better can hang on a sum's last place, so the decoder adds what that
  program adds in that program's order. A row of values is added the way its array library adds one
  (`LineupSum`: under eight values in order; up to 128 in eight interleaved partial sums that are added
  in pairs, then the rest in order; more by halves). A column, a count with weights and the affinities
  of a set's pairs are added one after the other. The seconds since a player came on are added step by
  step, because his age is their whole part; the instants since his last read are whole numbers and are
  kept as a count.
- **Two products** are done in a plain order: the rate of each number from each set, and the play time
  two players have together. The program multiplies them through a linear algebra library, whose order
  depends on the machine and on the sizes. Where it is another order, a value differs from the program's
  in its last place.
- **Exponentials and logarithms** are the C library's. The program's array library has vector versions
  of its own, which differ from the C library's in the last place for a few values in a hundred. Run both
  ways, the program gave the same sets for every step of the made-up games here, and the same seconds for
  every skater of the recorded games it was compared on.
- What the decoder reads from the front end, each look's colour value, is not the program's to the bit
  (above), so the rates it measures differ from the program's in their last places. No decoded set did.

Held against the program outside the repository, on three recorded games, each with the roster of numbers
worn and with a scoresheet's roster, with one reader and with two: twelve comparisons, each made against
the program run with the C library's exponentials and logarithms and again with its array library's own.
In every one the steps were the program's to the bit, the events were its events, and the set of every
step of each of the three decodes of both teams was its set: 166,848 sets in the twelve. So decoder L's
seconds for every skater were the program's, 1,546,196 cells of skater and second, and its 4,852 stays
the program's bound for bound. The scores each decoded period ends with, the best set's and all sets'
added, were the program's to within 3 parts in 10^15 in each of the 216 periods. With the rosters of
numbers worn, the seconds are also those the program stored when it was measured: 769,434 cells.

On one thread decoder L takes 2 to 7 s for a game of 61 to 84 minutes with 26 to 31 skaters; the
program's takes 5 to 16 s on the same machine. It holds, for the team it is decoding, about 60 bytes for
each set and player with one reader in use and 75 with two, and, for the period it is walking, two bytes
for each set and each step a change stands before: by those sizes about 16 MB for a team of 17 in a
period of 900 steps, and about 90 MB for a team of 20 whose whole game of 2,600 steps is one period. In
the comparisons above the process's peak, 220 to 340 MB while the evidence is read, was the same with
decoder L as without it.

`//src/libs/shifts:solver_lineup_test` holds, on games made by hand: how a period is cut into steps, each
rule at the number where it turns (a step of 2.5 instants and of 3.5, a stretch that starts a millionth
and two millionths outside its period, the free change before the step that begins exactly as late as
asked and a little later); the order of a sum against the array library's own answers; a table by age at
and between its knots; the sets of five and of four and a set of four's supersets against sets counted
out; a swap with ties in both of its stages; a whole line changing at a stoppage; periods of one step in
which every set scores alike, a period whose score does not reach the next, and a period inside another;
what an event is, at the floor and below it; what a player is read as beside his own number; the first
guess of the rates and each measured rate against its arithmetic, a player decoded off for one instant
among them; which decode reads which reader; the affinity of two players over half a second of play, at
the clip and under the evidence it asks for; who is left out of a roster too long, ties included; each
refusal by its whole message; and that a stop is asked for once a step of every decode.

The test holds the target's `-ffp-contract=off` as well. It works the score of a team of five out once
more from what a decode started from and what its trace holds, each product and each sum by itself and in
the decoder's order (a team of five is one set at every step, so nothing is chosen), and the decoder's
score has to be that to the bit, in all three decodes of eight games: two made by hand, four that a
sequence makes, and two in which nobody is read in the period. It holds three ages of the model's first
table and two measured rates to their arithmetic the same way, and what a stay's reads are worth: asked
for exactly the worth worked out by hand, the stay counts for the affinities, and asked for a last place
more it does not. The sequence's games, the two silent ones, the ages and the rates' numbers were looked
for: in each, one product fused alone into the sum after it gives another double. Without the option GCC
13.3 fuses products on fourteen lines of the decoder (30 fused instructions for x86-64 with `-mfma`, 28
for ARM64). With one line's product fused alone, by `std::fma`, the test fails for each of the fourteen.

It also holds the port to the program on the made-up games of `solver_cases.py`.
`testdata/solver_lineup_cases.inc` is what the program's decoder L answered for 39 runs: the 22 of
`solver_cases.py`, and 17 of them with settings of the decoder, its tables by age or the game's periods
set otherwise (room for seven and for eight of a roster of ten, no line prior, a step of one instant,
steps of 4.2 s and of a minute, two and three periods, periods that overlap, a rest of 880 s at a
period's start, a burst window of a minute and of a second and a half, the evidence a stay needs for the
line prior at 40 and at 0, a clip of 0.3, a silence weight of a hundredth, and tables that turn at 0, 1,
2 and 3 s where the model's are level, walked a second at a time). For each run it has the steps and the
events by digest, the set of every step of each decode by digest, who is left out, every skater's stays
bound for bound, the summed rates, backgrounds and affinities, and what the sets were chosen by: for each
decode, the score the best set ends each period with and the sum of every set's, which the test holds to
a billionth of themselves. A digest says that a choice is the program's; the scores say so of the
arithmetic behind choices these games do not turn on. And the test checks what each game was made for, as
far as that is this decoder's: the claims of the program's own test.

The table is made by a tool beside the program, as `solver_cases.inc` is: for each run the program's
front end and its first decoder's repairs of the roster, then its decoder L with its parts wrapped so that
what passes through them is written down. A period's last scores never leave the program's decode, so
the tool runs a copy of that one function in which the two lines that close a period also keep the
scores, and takes them only where the copy decodes as the function itself does. The table was made with
the C library's exponentials and logarithms (the program's array library takes a setting of its
environment for that); made with the library's own, it has the same digests and the same scores, and one
sum of rates differs in its sixteenth digit.

### The vote

`src/libs/shifts/SolverVote.{h,cpp}`, target `//src/libs/shifts:solver_vote`. No Qt and no GPU.

The vote makes one answer of the three decoders' answers, on a grid of whole seconds of the run: second `s` is
the time from `s` up to `s + 1`. `SolveShifts` is the solver whole. From an evidence and a roster it runs the
front end and decoder T once, with decoder T's two repairs of the roster, then decoder P and decoder L once
each on the front end decoder T ends with, then the vote. It can be stopped between its four steps and inside
each decoder, and says how far it is before each step and after the last.

**Masks.** For each skater and each decoder, the seconds the decoder shows him in. Decoder T's shifts and
decoder L's stays are intervals, and an interval `[start, end)` covers second `s` when `start <= s + 0.5 <
end`. Decoder P answers a second at a time, and its seconds are cleaned up as the vote's own are, below. A
decoder that could not run has no mask and no say: decoder T needs tracks, play, looks and somebody on the
roster, decoders P and L a skater and an instant. A decoder that ran and shows nobody, as decoder L does in a
run without play, has a say: it shows nobody.

**Shown.** A skater's votes in a second are the decoders that show him. He is shown where at least
`vote.votes_needed` of them do, two. Where fewer decoders had a say than that, all that had one have to show
him, and one at least. Then the seconds are cleaned up: a hole of `vote.merge_gap_s` seconds or less between
two shown pieces is closed, 3, each hole judged on the seconds as they are before any is closed; then a piece
shorter than `vote.min_shift_s` seconds is dropped, 5.

**Shifts.** Each piece of what is shown is a shift, from its first second up to the second after its last. A
shift is a stay on the ice as the majority sees it: it runs into the stoppages beside it and holds those
inside it. For each shift the vote says:

- `reads`: the instants inside the shift at which a look of his side's colour reads his number, at its
  reader's floor. Without a colour model every such read counts. A shift without a read is **inferred**: the
  decoders placed him by the count of five and by his line-mates, and nothing in the picture says it is he.
- `votes`: the mean number of decoders that show him over the shift's seconds of play, or over all its
  seconds where it has none: from about 2 to 3 with three decoders. The seconds of a hole the clean-up
  closed count too, with the votes they have, so a mean can lie a little under 2: of 5,228 shifts of
  twelve solves of recorded games 8 did, the least at 1.889.
- `posterior`: decoder P's mean probability that he is on over the same seconds; 0.5 where decoder P had no
  say.
- `confidence`: how probably he is on the ice for more than half of the shift's seconds of play. It is the
  logistic of a weighted sum: the model's bias, its weight for the votes times the votes above 2, its weight
  for the posterior times the posterior, its weight for the reads times the logarithm of one more than the
  reads, of which 20 stand for any more, and its weight for a weak number where his is one, a one-digit number
  or 10. With the model's weights a shift all three decoders show at a posterior of 0.9 with seven reads has
  0.981, and 0.965 where the number is weak; a shift two decoders show at a posterior of 0.5 without a read
  has 0.562. The weights are the model's (`vote.confidence_weights`), fitted on shifts whose truth was known;
  the figures are under "How good the solver was measured to be".

**Candidates.** What exactly one decoder shows of a skater, where he is not shown, is no shift: the vote
dropped it. It is kept as a candidate, a decoder at a time: the seconds that decoder alone shows, with no hole
closed and pieces under `vote.min_shift_s` dropped. A candidate has its decoder's name, its reads and its
posterior as a shift has, and a confidence of its own from three weights (`vote.candidate_weights`): the bias,
the posterior's, and one for decoder P, whose answers alone were right less often than the other two's. A
skater's candidates are in the order they begin. About a third of the candidates are right, and they are
where the time on the ice that nobody is named for mostly lies, so a person is shown them beside the shifts
(`docs/shift-videos.md`, "What to look at first").

**Unnamed.** A team has five skaters on, and the solver always assumes five. For each team with a skater, a
run of seconds of play in which fewer than five of its skaters are shown is listed where it lasts
`vote.unnamed_min_s` seconds or more, 5, with the mean number of empty places as a whole number, a half going
to the even one.

**Never read.** A skater for whom no instant of the whole run has a look of his side's colour that reads his
number. He can have shifts, all inferred.

### Without a roster

`src/libs/shifts/SolverSuggest.{h,cpp}`, target `//src/libs/shifts:solver_suggest`.

The solver needs to know which numbers were worn. For a side nobody typed, `SuggestRoster` reads them off the
evidence: the numbers each of two sweater colours shows again and again. It is no part of the solver; it
writes down a roster the solver then takes. It uses the stock reader alone, from `suggest.confidence` on, 0.8,
whatever the solver's own floor is.

1. **Sightings.** A sighting is a number read on one tracker id at instants `suggest.chain_gap_s` apart or
   less, 5 s, as decoder P chains them. It counts when it holds `suggest.min_reads` reads or more, 2, and no
   other number is read more often on that id within `suggest.contest_margin_s` of it, 5 s.
2. **Two sides.** The looks of the counting sightings of two-digit numbers other than 10 whose colour is whole
   are split in two groups by their 69 colour numbers, each number brought to a mean of 0 and a spread of 1
   over those looks: first by the side of the mean each look lies on along the direction the looks vary most
   in, as the port finds that direction ("The vote: the port"), then each look to the nearer of the two
   groups' means, until no look changes its group, for `suggest.rounds` rounds at most, 50. With fewer such
   looks than `suggest.min_looks`, 40, nothing is suggested.
3. **Whose a sighting is.** Every look with a whole colour goes to the nearer group's mean, and a sighting
   belongs to a side when `suggest.side_share` of its looks do, 0.7. A sighting whose looks are divided belongs
   to neither.
4. **A side's numbers.** A side's numbers are taken by falling count of its counting sightings. A two-digit
   number other than 10 is suggested with `suggest.min_sightings` sightings that begin in `suggest.min_minutes`
   different minutes, 5 and 4; a one-digit number or 10 needs `suggest.weak_min_sightings` and
   `suggest.weak_min_minutes`, 10 and 6, because a reader also makes them of a number that is half hidden. A
   number is not suggested where another number the side shows more often stands on the tracker ids of
   `suggest.max_shared` of its sightings or more, 0.4: it is that number misread, a 15 beside a 5.
5. **Which side is which.** Nothing in the evidence says which of the two sides is at home. Where one side's
   numbers are known, the side that holds more of them is that side. Where both hold as many, none among
   that, the known numbers say nothing of the two, and `SuggestRoster` says so (`known_first`): a typed side
   of one or two numbers can be so, since the suggestion misses about one number in eight that was worn.
   `roster --suggest` then prints the two sides as it does for a game without a roster, and a solve takes no
   number for the side nobody typed ("The list a solve writes").

A goalie cannot be told from a skater by his number: a goalie's number is suggested as a skater's.

Measured by the program on six of its recorded games: the suggestion found 148 of the 168 skater numbers that
were worn, 88%. It missed 20, one-digit numbers of sides the reader cannot read and two bare backs, and added
9 that no skater wore, the goalies' numbers not counted. It split the two sides rightly in all six. Solved
with the owner's side typed and the other side suggested, the two sets of three games scored 0.841 and 0.877
where the numbers worn give 0.865 and 0.900; with both sides suggested, 0.817 and 0.858.

### The list a solve writes

`src/libs/shifts/ShiftSolver.{h,cpp}`, target `//src/libs/shifts:solver`.

The solver knows two teams, A and B, numbers from 0 to 99 and seconds of the run's clock. A shift list knows
the roster's two sides, numbers as the roster spells them and game time (`docs/shift-videos.md`, "The
document"). `SolveToList` is where the one becomes the other. It knows nothing of a game's layout: a caller
names the evidence and the roster and places the list.

- **Sides.** The roster's `home` is the solver's team A and `away` its team B. The names say nothing of which
  sweater is which; the solver finds that out.
- **Who is solved.** The dressed players of the roster who wear a number, by its value: a skater is given to
  the solver as a skater, a goalie as a goalie. Two dressed players of one side whose numbers are one value,
  as `7` and `07` are, are refused by name: a read cannot tell them apart. A player marked as not dressed is
  not given to the solver. He is in the list only where decoder T finds his number worn all the same, which it
  does as for any number its roster lacks: he is then listed with the shifts found, as a number found beyond
  the roster, with the listed number that was taken off for it where one was; `solve` says of him `worn, and
  on the roster as not dressed`, and `list` asks about him. A side the roster lists nobody of is solved with
  the numbers `SuggestRoster` finds for it, the other side's numbers known, and the list says so in a
  warning. They are the numbers of the side that is not the typed one, and the typed one is the side that
  holds more of the typed skaters' numbers. Where the two hold as many of them and either holds a number at
  all, a number of either side may be a team-mate's of the typed players: no number is taken, the side nobody
  typed has no player, and the warning says that the evidence does not say which sweaters are the typed
  side's. A roster that lists nobody at all is refused: there is nobody to find shifts for.
- **Who is listed.** For each side: its skaters as the solver has them, which is the roster's order, with
  their shifts and candidates, a number the solver found beyond the roster last; then its goalies, with the
  role `goalie` and no shift, because no decoder gives a goalie one; then the dressed players whose sweaters
  show no number a reader reads (`u1` to `u9`), without a shift. A listed number that the solver took off for
  a discovered one is in the side's report alone. A number keeps the roster's spelling: a roster's `07` is
  `07` in the list.
- **Times.** Game time is the game time of the run's first sample, which the evidence states (`origin.ns`),
  plus the time since that sample on the run's clock, to the nearest millisecond. The first sample is what
  the archive's first picture shows; where the scan's first instant is a later picture, its time is that
  instant's less its pictures' periods. A shift from second `a` up to second `b` of the grid runs from the
  game time of the run's second `a` to that of second `b`. No shift begins before the run's first sample.
- **Numbers.** A confidence, the mean votes and the mean posterior are kept to three decimals.
- **`best_look`.** Of the looks that count for a shift's reads, the one the reader is surest of, the first of
  those that are as sure: its instant's game time and sample, its text and confidence, its box on the
  stitched canvas and in the archive's picture, in whole pixels. It is what a person is to be shown to see why
  the shift is his; no command shows it yet. A look of an instant that has no Program camera has no place in
  the picture and is passed over,
  and no shift has a look where the evidence does not state the picture's size. An inferred shift has none.
- **A side's report** (`teams.home`, `teams.away`): what told the side's sweaters from the other's (the
  colour learnt in this game, or the roster alone), how many of its numbers were read at all, the mean chest
  colour of the looks the colour model puts on its side, the numbers found beyond the roster with the looks
  and bodies that showed them, the listed numbers taken off for them, and the numbers never read.
- **The play and the periods** are the evidence's, in game time, each end to the nearest millisecond, and
  `play_source` is `telemetry`. A stretch and a period whose two ends are one millisecond then are left out,
  as a shift of which nothing is left is, and the solver is not given them: the decoders see the play and
  the periods the list states. A scan writes none that short (a stretch of play is about a tenth of a
  second at the least, and a period holds one); a game time can cut one ("Between two game times", below).
- **What binds it.** `source` names the run (`database`, `run_id`, `sample_count`), the archive the scan read
  with what the evidence states of it and the game time of its first picture, the evidence by its name, the
  SHA-256 of its bytes and its looks, and what made the list (`generator`): the solver's version (`solve-1`),
  the model's id, the play model and the scanner's number as the evidence states them, the SHA-256 of the
  solver's settings as text, a line a key in the keys' order, and the hash of the roster's numbers, which
  `list` compares with the game's roster of today. `clock` states the origin and where it was read, and what
  the run's synchronization was as far as the evidence has it: the frame rate, the two offsets, the cameras'
  starts and first chapters.
- **Warnings**, each one line, where they apply: a side nobody typed and what it was solved with, its
  numbers from the evidence, no number, or none because nothing says which sweaters are the typed side's; no
  colour model; players whose sweaters show no number; fewer than three decoders with a say, which, and why;
  a run that drew into its own picture and was scanned on a person's word; a frame rate the play model was
  not fitted on; a detector that boxes bodies twice; a solve between two game times. Why a decoder had no
  say is one of two things or both ("The vote", "Masks"), and the warning says which. The roster gives the
  solver no skater: every player it lists is a goalie, a sweater without a number or not dressed, no
  number was taken for a side nobody typed, and decoder T found none. Decoders P and L then have nobody to
  find, and decoder T has a say only beside a goalie, so the sentence is `the roster gives the solver no
  skater`, or `no skater and no goalie`; such a list has no shift, whatever play it states. Or the evidence
  holds no play, no tracked box or no look.

**Between two game times.** A request can name a game time before which and one after which nothing is
solved. The evidence is cut to them first, its play and its periods too, so the decoders see a shorter run;
then no shift, candidate or unnamed stretch reaches outside them. Two times between which the evidence
holds no instant are refused, with the game times the run lies between. The cut is made on the run's clock,
to the nanosecond, and the list states milliseconds: where the run's origin is no whole millisecond, as the
time of a launch's first pair mostly is not, the game time the list states for a whistle or a puck drop lies
up to half a millisecond beside it, and a solve from that whistle on, or up to that puck drop, can cut a
piece that short off the play there. The piece's two ends are one millisecond, and so are those of a period
that is cut so. Neither is in the list, and neither is given to the decoders, which would take the piece for
play and for a period of its own: decoder P counts the seconds around a period as the period's, and decoder
L answers from before a period's first faceoff on. What the decoders see of the play and the periods is
what the list states of them; an instant or a tracked box that lies in the piece stays with the cut. A
period that goes on beyond a game time is cut there and begins, or ends, at the cut. So a solve at a game
time does not depend on the piece; it can still differ between two runs whose origins differ in their part
of a millisecond, because the same game time lies at another place on each run's clock and the decoders
count in whole seconds of that clock. The two options are for an archive that begins before the game does
or ends after it: the decoders were measured on archives that begin within 25 s of the opening faceoff and
end at the final whistle, and what they make of a warm-up was not measured.

What the list does not hold: the solver's `review` mark, which `list --review` and `video` decide from the
confidence, the reads and the baseline's `shifts.review` and `shifts.video` keys, where a person's
corrections count too; a goalie's shifts; numbers that were read often and are on no roster as rows of their
own (`off_roster`), beyond those the solver discovered and solved.

### How good the solver was measured to be

The figures here are the measured program's, on eight recorded games whose shifts somebody had written down
by hand: three development games it was built on, three validation games its settings were chosen on, and two
test games that were scored once, after every number was fixed. The port gives that program's answers
("The vote: the port"), so they are this solver's too, for evidence like the evidence of those games: one
camera pair above the benches, about two looks a second, the stock reader.

A cell is one skater in one second of play; a cell is right where the list and the hand record agree on
whether he is on. Three seconds on each side of a player's own true changes are not scored for him. The
score is the F1 of the recall and the precision of the cells in which he is on.

| numbers worn as the roster, stock reader | development | validation | test |
| --- | --- | --- | --- |
| F1 | 0.865 | 0.900 | 0.899 |
| precision / recall | 0.902 / 0.831 | 0.931 / 0.871 | 0.927 / 0.873 |
| F1 of each game | 0.783, 0.880, 0.911 | 0.901, 0.942, 0.860 | 0.892, 0.905 |
| F1 of two-digit numbers other than 10 | 0.905 | 0.910 | 0.905 |
| F1 of one-digit numbers and 10 | 0.748 | 0.865 | 0.897 |
| of the true time on the ice: nobody named / a team-mate named | 10.3% / 6.6% | 8.4% / 4.6% | 8.3% / 4.4% |
| of the shown time: wrong | 9.8% | 6.9% | 7.3% |
| shifts in which the player is on for most of the play | 90.5% | 94.5% | 93.9% |

With a scoresheet's roster, which lists scratches and prints some numbers that were not the ones worn, the
scores were 0.866 on the development games, 0.920 on the two validation games that have a sheet (the numbers
worn give 0.920 there) and 0.894 on the test games. The vote was chosen because it scored above each decoder
alone: in that measurement, made with two readers, by 2.7 and 1.7 points above the best of them on the two
sets.

**Confidence.** Of the test games' 776 shifts, the player was on for most of the play in 98.4% of those at a
confidence over 0.95, in 92% from 0.9 to 0.95, in 90% from 0.8 to 0.9, in 81% from 0.7 to 0.8, in 58% from 0.5
to 0.7 and in 56% under 0.5, which were 9 shifts. A shift under 0.5 is right about half the time, which is why
a video takes shifts from 0.5 on. A higher bar buys little, because most of the wrong time lies inside sure
shifts, at a change on the fly, and not in whole wrong shifts: keeping only the shifts at 0.8 or more keeps
88% of the validation games' shifts and lowers the score from 0.900 to 0.878. Inferred shifts were right 72
to 80% of the time, 59 of them in the eight games.

**Review.** The shifts under 0.8 together with the inferred ones are about one shift in eight and hold 55 to
62% of the wrong shifts. Correcting shifts one by one has a limit: where a person corrects the hundred least
sure shifts of a game, a quarter of what is wrong is repaired, and correcting every shift repairs at most 60%,
because the rest is time on the ice that nobody is named for. That time is in the candidates: about 300 a
game, a third of them right. So what a person says should reach the solver and not only the list: a number
that did not play and a number that is worn and not listed are roster edits the solver takes, and it is
solved again.

### What the solver gets wrong, and what a person is told

- **A number the reader cannot read on that sweater** is the worst case by far: a side in dark sweaters with
  one-digit numbers, or a 3 that is mostly other players' hidden digits. The lowest scores of single players
  are almost all of this kind, and one such side lowers a whole game (the 0.783 above). `solve` says for each
  side in how much of the play fewer than five of its skaters are named, and names the numbers never read.
- **A back without a readable number.** Decoder T never names such a player; decoders P and L place him by
  the count and his line-mates, and the vote shows him only where both agree. His time is unnamed and in the
  candidates, and his shifts are inferred, which a video leaves out until a person confirms them. He is among
  the never read only where no read at all is his.
- **A change on the fly is found late.** A number is read in bursts every ten to twenty seconds, and the
  player who leaves is hardly read in his last seconds. An end at a whistle was within three seconds far more
  often than an end during play. This is where most of the wrong seconds of sure shifts are, and no review of
  unsure shifts finds them.
- **A roster line for somebody who is not there** gets time where decoders P and L both have a place nobody
  is read into. All his shifts are inferred or low in confidence. Where the solver discovers a number the
  roster lacks, the listed number it saw least is taken off for it; a scratch on a side with nothing
  discovered stays. Three scratches on a test game's scoresheet were shown for 73 s in all. A person has to
  say that he did not play: `roster --set` with `x` before his number, and `solve` again. The mark keeps him
  from the solver. It does not keep the solver from a number the reads show worn: such a number is found
  again as one its roster lacks and is listed with the shifts found, and `solve` and `list` say that the
  roster marks it.
- **What the solver changed in the roster** is to be confirmed by a person: `solve` names the numbers it
  found worn and not listed, and the listed numbers it took off for them, and `list` names them after it.
- **Penalties.** Five skaters are always assumed. During a penalty one shown player of the short side is
  not on, 4 to 13% of a side's play in the games measured. Team strength is not in the evidence.
- **A body that stands still and reads as a skater's number**, a goalie whose 1 is read as 11. Decoder T
  refuses a body that stands; the other two do not know standing from skating, so the vote can still show
  that skater while the goalie is read.
- **A number both sides wear, with a colour mistake.** A few looks in a hundred get the other side's colour,
  and with a number both sides wear their reads are the other side's player's: short false shifts at low
  confidence.
- **The play and the periods.** Shifts lie inside the periods the play detector found, with a margin, and a
  period's boundary can lie a minute off. A warm-up before the game and the handshakes after it were not in
  the games measured: `solve --from` and `--to` leave them out.
- **A detector that boxes bodies twice.** In a run whose detector was a BF16 engine, 16% of the looks had a
  twin, decoder T's bodies are short there, and that game scored lowest of its set. The scan notes it and the
  list warns of it.
- **No colour model.** Where fewer than 20 looks label a side, or every number is on both rosters, the sides
  are told apart by the roster alone and a number both wear cannot be placed. The list warns of it.
- **A number is not a person.** Two players who swap sweaters, or a number worn by somebody else than the
  roster's owner thinks, are followed by number.
- **A side nobody typed** is solved with suggested numbers: nine in ten of the numbers worn, some that nobody
  wore, and the goalie's as a skater's. The list warns of it and `solve` prints the numbers it took. Which of
  the two sweater colours is the typed side's is read off the typed numbers, so a typed side whose numbers
  are not among the suggested ones, or are as many on either colour, says nothing of it: the other side is
  then solved without a player, and the list warns of that.

Not settled: the confidence weights and decoder P's rates are for about two looks a second of the stock
reader, and another look rate or reader needs them fitted again. Every game measured had one owner's side and
the benches beside the cameras. A person's confirmed shift is not an input of the solver yet: a correction
changes the list a person sees, not what the solver makes of the next solve.

### The vote: the port

The vote and the roster suggestion are ports of the measured program's, as the decoders are, and are held to
that program.

- **Rounding.** A confidence, the mean votes and the mean posterior are rounded to three decimals as that
  program rounds them: by the number's exact value, and a value exactly between two to the even one. The
  empty places of an unnamed stretch are a mean rounded to a whole number, a half to the even one.
- **Sums.** A shift's mean posterior is added the way the program's array library adds a row (`LineupSum`)
  and then divided; the mean votes are a sum of whole numbers. In the suggestion, a colour number's mean over
  the looks is added look by look, and a look's squared distance from a group's mean the way a row is.
- **Exponentials and logarithms** are the C library's, so a confidence can differ from the program's in its
  last place before it is rounded. On the made-up games the value that came nearest to a boundary of the
  three decimals lay 0.00009 of a thousandth from it, far more than two libraries differ by.
- **The direction looks vary most in.** The program takes it from a decomposition of the looks' colours by
  its linear algebra library. Here the looks' scatter is multiplied into a vector again and again, begun from
  its widest column, until no part of the vector moves by 10^-13, for 10,000 turns at most. Multiplying turns
  the vector towards the direction the looks vary most in, the faster the more that direction stands out. It
  does not get there where the widest column stands across that direction, or so nearly that the turns end
  first. That takes a coincidence which colours measured from pictures are not expected to have: the plainest
  is a widest colour number that varies with no other, whose column the multiplying never leaves. A made-up
  game can be so; its first guess is then not the program's, and its two groups need not be (`TheTwoGroups`
  of `shift_solver_test` has such a game). Only the side of the mean a look lies on along the direction is
  used, and only as the first guess of the two groups. The direction's sign is free, and with it which group
  is called the first: here the direction's largest part is above 0. Where one side's numbers are known and
  one of the two groups holds more of them, the order does not hang on it. On the table's made-up cases below
  the two groups came out in the program's order every time.
- **A sighting's minute** is its first read's time divided by 60 and rounded down as the program's language
  divides, by the remainder and not by the quotient's rounding.

Held against the program outside the repository on three recorded games, each with the roster of numbers
worn and with a scoresheet's roster, with one reader and with two: twelve solves by the built command
`solve --evidence FILE --roster FILE --out FILE`, each compared with the program run on the same evidence and
roster. In all twelve the list held the program's answer: 5,228 shifts bound for bound, each with its
confidence, votes, posterior, reads and whether it is inferred; 5,745 candidates; 892 unnamed stretches; the
play and the periods; the numbers discovered, taken off and never read. With the numbers worn the seconds
each skater is shown in were also those the program stored when it was measured, 769,434 cells of skater and
second. Scored against the hand records, each list had the program's score to four decimals. One thing
differs by design: with two readers the program's stored answers were made with confidence weights fitted
for two readers, and the model file holds the stock reader's alone, so those confidences differ; against the
program run with the model file's weights they are equal.

The command takes 4 to 8 s on one thread for a game of 61 to 84 minutes with 26 to 31 skaters, 0.6 to 1.0 s
of it reading the evidence, and holds 240 to 370 MB at its largest by its own count; the program takes 19
to 28 s for the solve alone on the same machine.

And the commands whole, on a private copy of one of those games: `detect` scanned the run and, for want of a
roster, printed the numbers to type, 21 of the 30 that skaters wore and none that nobody wore; the numbers
worn were typed with `roster`; `detect` again found the scan done and solved. The list held the program's
answer on that evidence, 344 shifts and 405 candidates with every number, and scored what the program scores
on it, 0.807, and 0.879 for two-digit numbers other than 10. The solve of that evidence, which is the gated
half of the looks, took 5.4 s and 214 MB; `list`, `list --review` and `video` read the list as they read an
imported one.

Solved again by the ROCm build on a second machine, sixteen lists were the first machine's byte for byte,
but for the second each was made: those twelve and four from a scan's own evidence, one of them with a side
nobody typed and one between two game times.

### The vote's tests, and making the table again

All on made-up numbers.

- `//src/libs/shifts:solver_vote_test` holds each rule of the vote on masks written by hand, at the number
  where it turns: three, two and one decoders with a say and none; a vote of one and of three; a hole of
  exactly the gap and a second more; two short pieces a short hole apart, which are one shift; a piece of
  exactly the shortest shift and a second less; a shift's seconds of play, a shift with one and a shift
  without any; the reads inside a shift, at its first second and at the second after its last; twenty reads
  and more; a weak number; each part of the confidence against its arithmetic; candidates of five seconds
  and of four, a hole that is not closed, what one decoder shows beyond a shift and inside a hole the
  clean-up closed; unnamed stretches at the least length, a mean of two and a half and of three and a half
  empty places, a team without a skater. A shift's and a candidate's confidence are also held to the bit
  at weights that were looked for, the bias and then each weight's product added by itself: that holds the
  target's `-ffp-contract=off`. Of the six products GCC 13.3 fuses in the vote without the option, the
  test fails for four when that product is fused alone, with `std::fma`; the other two are a weight by
  one or by nothing, which is exact.
- `//src/libs/shifts:shift_solver_test` holds the port to the program on the made-up games of
  `solver_cases.py`. `testdata/solver_vote_cases.inc` is what the program, whole, answered for 33 runs: the
  22 of `solver_cases.py` and eleven that change the vote's settings or leave decoders out (a vote of one
  and of three, a clean-up that closes nothing and one that closes much, each decoder alone and each pair).
  For each run it says which decoders had a say, how many skaters, shifts, candidates and unnamed stretches
  there are, and the unnamed stretches by digest; and for each skater whether he is never read, his shifts'
  bounds and reads by digest, their confidences, votes and posteriors to the three decimals a list keeps by
  digest, the sums of the three before rounding, which the test holds to a billionth, and the same for his
  candidates. It has 27 cases of the roster suggestion too: twenty of the games as they are, two with one
  side's numbers known, and five with the suggestion's settings changed, each with whether two sides were
  found and both sides' numbers with their sightings and minutes, the two sides in the table's order. Each
  case is suggested a second time with two readers in use and other floors, which has to change nothing,
  and an evidence the stock reader did not read is refused. The test then checks what each game was made
  for: the 17 cases of the program's own test, one for one. The two groups are also held on colours set by
  hand, ten bodies in two sweaters: a body just on each side of the middle between the two groups' means,
  and two that are nearer one group as the colour numbers stand and nearer the other once every number has
  one spread; as many looks as are asked for, and one fewer; a colour number that varies widely and says
  little of the sweater, which must not decide which side stands first; a body whose colour lacks a
  number, which is on no side; and a body that is dark at one of a minute's two instants and light at the
  other, which is on no side either. A number that is read on the tracker ids of a number its side shows
  more often is that number misread and is not suggested, and is a number like another once the rule is set
  aside; and of two numbers seen in nine minutes each, the two-digit one is suggested and the one-digit one,
  under its own thresholds, is not.
- The same test holds the list writer's `-ffp-contract=off`. The writer computes one thing, a look's box in
  a turned picture, and rounds it to whole pixels, so a fused product shows only where an edge of the box
  lies on half a pixel to the last place. The test works the box out once more by hand, a product and a sum
  each, at five cameras, and the list's box is that to the pixel. Three of the cameras were looked for: each
  puts one look's box on half a pixel to the last place (a top of 510.5, a left edge of 44.5, a left edge
  two last places below 880.5), and the test counts the boxes that lie so at each camera. Of the ten
  products GCC 13.3 fuses there without the option (for x86-64 with `-mfma` and for ARM64), four are a
  half, which is exact; the test fails for each of the other six when that product is fused alone, with
  `std::fma`. The place takes the C library's sine and cosine: on a host whose library gives another last
  place for ten degrees the three boxes still lie within a million-millionth of half a pixel, which is
  what the test counts, and the test passes, but a fused product may no longer give the other pixel there.
- The same test holds the roster suggestion's `-ffp-contract=off`, with three cases of hand-made bodies
  that were looked for (`TheTwoGroups`), each at the number where one of the suggestion's two rules turns
  and with the answer exact arithmetic gives. A body whose colour is exactly the middle of the two
  sweaters' is not nearer the second side's mean, so it is the first side's; with the product of the
  spread's sum fused it comes out nearer the second. Two bodies that lie exactly across the direction the
  colours vary most in (two colour numbers vary together, and each of the two bodies is as far above the
  looks' mean in one as below it in the other) are not beyond the middle, so both are the first side's,
  twice with other sweaters; with a product of the scatter, of the direction's length, of the direction or
  of a look's place along it fused, the direction's two parts come out unequal or a place comes out beyond
  the middle, and one of the two bodies or both go to the second side. Without the option GCC 13.3 fuses
  products on five lines there (42 fused instructions for x86-64 with `-mfma`, 9 for ARM64), and the test
  fails for each of the five when that line's product is fused alone, with `std::fma`. Built without the
  option and with `-mfma` for x86-64 it fails in two of the three cases: in three of the loops the compiler
  there multiplies four colour numbers at a time, adds the products in order and fuses the last colour
  number's alone, which is nothing in these cases; for ARM64 it fuses every product of those loops.
- The same test holds the list: the sides and the numbers' spelling, a `7` beside a `07`, a player who is
  not dressed, a sweater without a number, a goalie; the clock, with a first instant that is not the
  archive's first picture; every member of the list of one game against the evidence and the roster it was
  made from, and that it is a list `ValidateShiftList` takes and prints; a side nobody typed, whichever side
  that is and whichever sweaters the typed side wears, with ten numbers to suggest, with one and with none;
  what a solve
  refuses, each by its message, a model a decoder cannot run with and a stop at the solve's last question
  among them; a solve between two game times; a look in a picture that is turned; and a file's hash. For
  six whole games, with one reader and with two, one of them a game without a colour model, it works out
  every shift's look apart from the solver and holds the list to it; then it hides the instant of a shift's
  surest look in each way an instant can have no place in the picture, moves a box a long way off the
  canvas, puts a player's reads under the reader's floor and writes a number with a zero before it. It holds
  a side's colour to the mean it takes itself, beyond 0 and 255 too, and to the colours of forty looks of
  one side and twenty of the other set by hand; a solve between two game times to the solve of the evidence
  it cuts by hand, seven times; a run of two periods solved up to a game time between them, which keeps the
  first whole and nothing of the second, and from a game time inside the second, which keeps that period and
  its play from the game time on; two game times with nothing between them to their refusal; a roster's
  numbers that are none; and what an evidence states of its frame period, its scanner, its archive's frames
  and its picture's size, at the edges of each. On a run whose origin is a frame's time it solves from a
  whistle on and up to a puck drop, each at the game time the whole run's list states for it, with an origin
  a sixth of a millisecond above a millisecond and one a sixth below: the piece of play, and the period,
  whose two ends are one millisecond then are in no list, and the solver is not given them. The whistle
  ends a period there and the puck drop begins one, and each of the four solves is the list of the run's
  twin, the same evidence at the whole millisecond its game times round to, but for the origin. Where one
  period holds all the play and the origin lies a sixth below, a solve up to a puck drop cuts that period
  and leaves the piece of play inside it, where decoder L would take it for a stretch of the period: the
  solve up to each puck drop but the first is the list of the twin too. Evidence
  cut by hand that ends with such a piece of play, which is all of its second period, is solved whole as the
  same evidence without the two, and so with the piece of play alone and with the period alone; and the
  same cut of the evidence with one period over all its play, which ends with the piece inside that
  period, as the same evidence without the piece
  (`WhatNoListStates`). It holds the list of a roster that marks a worn
  number as not dressed to the list of the roster without that number, but for the roster's hash. And it
  holds a typed side whose numbers do not say which sweaters are its: a typed number of each team that is
  read in two minutes alone, and a number of each team together, for which no number is taken and the list
  says why, beside two numbers of one colour and one of the other, which tell.
- The edges that single edits of the sources showed open are held one by one in the same test. For the
  list: a Program camera that is not the whole canvas and that pans from instant to instant, in a straight
  picture and in a turned one; a look at the run's first sample and under a camera one pixel wide or high,
  which is shown; the surest look of a shift in the shift's first second, and the evidence's first look as
  a shift's look, on an evidence that begins in the play; a very sure read of a number nobody wears, which
  is nobody's look; a look whose colour lacks a number, which is no shift's look and whose chest is in
  neither side's colour; a number as away's own roster spells it; a run that begins at 0 of the game, whose
  first shifts begin at 0; votes with more than three decimals; an evidence without an instant, in which no
  decoder has a say, and one without a tracked box and one without a look, in which decoder T has none; a
  roster that gives the solver no skater, with a goalie and without, on evidence that lacks nothing, where
  the list says that of its decoders and not a want of the evidence, and on evidence without play and
  without an instant, where it says both; a solve up to the very game time a period begins at, which holds
  nothing of it, and up
  to an instant's own game time, which holds the instant; one game time alone, which the list warns of as
  of two; the warnings of a scan's notes, of the decoders that had a say and of a typed side that told
  nothing, and the refusals of two game times, by their whole sentences; and
  what cannot be hashed, each by its words, with a file whose last piece is one byte. For the suggestion: a
  sighting with exactly the share of a side's looks that is asked for; a number all of whose sightings
  share an id, where all is the share asked for; two numbers a side shows equally often on one id, which
  are both suggested; known numbers that neither side holds, and known numbers of which each side holds as
  many, which leave the sides in their order and of which the suggestion says that they told nothing, beside
  known numbers of which one side holds more, the first as it stood or the second; a widest colour number
  that varies with no other, where the direction is not found and no number is suggested, beside the same
  bodies with that number a hundredth apart between the sweaters, where it is found; a colour that lacks its
  first number or its last; and the evidence's first look and first read, which count for their sighting
  like every other.
- `//src/libs/shifts:solver_settings_test` has the two blocks' keys, each missing and malformed by its whole
  message, and the text the settings hash is taken of.
- `//src/libs/shifts:solver_vote_cases_test` holds the table to the script that names its runs.

The table is made by a tool beside the program, as the decoders' tables are: for each run the program is run
whole, once as it is and once with its rounding switched off, so that the table has the rounded values a
list keeps and the sums of the values before rounding; and its roster suggestion is run on each case, with
the three of its numbers that stand in its own text replaced there for the cases that change them.
`python3 src/libs/shifts/testdata/solver_vote_cases.py runs` prints the runs and the cases, and `python3
src/libs/shifts/testdata/solver_vote_cases.py table RESULTS.json` writes the table from what the program
answered.

`//src/apps/hstream-shifts:shifts_solve_tool_test` runs the built commands (`docs/shift-videos.md`, "For
developers").
